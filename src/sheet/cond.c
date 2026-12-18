#include "cond.h"
#include <math.h>
#include <string.h>

typedef struct {
  const ShCond *c;
  ShRange box;
  int or_, oc;
  ShExpr *f[2];
  ShExpr *v[5];
  gboolean ready;
  double *nums;
  int n;
  double avg, sd;
  double th[5];
  gboolean th_ok[5];
  GHashTable *count;
} Rule;

struct ShCondEval {
  ShBook *book;
  ShSheet *sheet;
  GArray *rules;
  GHashTable *cache;
};

static int by_priority(gconstpointer a, gconstpointer b) {
  const Rule *x = a, *y = b;
  return x->c->priority - y->c->priority;
}

ShCondEval *sh_cond_eval_new(ShBook *book, ShSheet *sheet) {
  ShCondEval *e = g_new0(ShCondEval, 1);
  e->book = book;
  e->sheet = sheet;
  e->rules = g_array_new(FALSE, TRUE, sizeof(Rule));
  e->cache = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
  for (guint i = 0; i < sheet->x->conds->len; i++) {
    Rule r = {.c = sheet->x->conds->pdata[i]};
    if (!r.c->ranges->len) continue;
    r.box = g_array_index(r.c->ranges, ShRange, 0);
    for (guint k = 1; k < r.c->ranges->len; k++) {
      const ShRange *g = &g_array_index(r.c->ranges, ShRange, k);
      r.box.r1 = MIN(r.box.r1, g->r1); r.box.c1 = MIN(r.box.c1, g->c1);
      r.box.r2 = MAX(r.box.r2, g->r2); r.box.c2 = MAX(r.box.c2, g->c2);
    }
    sh_ranges_origin(r.c->ranges, &r.or_, &r.oc);
    g_array_append_val(e->rules, r);
  }
  g_array_sort(e->rules, by_priority);
  return e;
}

void sh_cond_eval_free(ShCondEval *e) {
  if (!e) return;
  for (guint i = 0; i < e->rules->len; i++) {
    Rule *r = &g_array_index(e->rules, Rule, i);
    for (int k = 0; k < 2; k++) sh_expr_free(r->f[k]);
    for (int k = 0; k < 5; k++) sh_expr_free(r->v[k]);
    g_free(r->nums);
    if (r->count) g_hash_table_destroy(r->count);
  }
  g_array_free(e->rules, TRUE);
  g_hash_table_destroy(e->cache);
  g_free(e);
}

static char *value_key(const ShCell *c) {
  if (c->type == SH_NUM) return g_strdup_printf("n%.15g", c->v.num);
  if (c->type == SH_BOOL) return g_strdup(c->v.num ? "b1" : "b0");
  char *f = g_utf8_casefold(c->v.str, -1), *k = g_strconcat("s", f, NULL);
  g_free(f);
  return k;
}

static int dbl_cmp(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }

static double percentile(const Rule *r, double p) {
  if (!r->n) return NAN;
  double k = CLAMP(p, 0, 1) * (r->n - 1);
  int i = (int)k;
  return i + 1 < r->n ? r->nums[i] + (k - i) * (r->nums[i + 1] - r->nums[i]) : r->nums[i];
}

static gboolean eval_num(ShCondEval *e, ShExpr *x, int r, int c, double *out) {
  ShValue v = {0};
  if (!x || !sh_expr_eval(x, e->book, e->sheet, r, c, 0, 0, &v)) return FALSE;
  gboolean ok = v.type == SH_NUM || v.type == SH_BOOL || v.type == SH_EMPTY;
  *out = v.type == SH_EMPTY ? 0 : v.num;
  sh_value_clear(&v);
  return ok;
}

static void prepare(ShCondEval *e, Rule *r) {
  const ShCond *c = r->c;
  r->ready = TRUE;
  for (int k = 0; k < 2; k++) if (c->f[k]) r->f[k] = sh_expr_new(c->f[k]);
  gboolean stats = c->type == SH_CF_COLOR_SCALE || c->type == SH_CF_DATA_BAR || c->type == SH_CF_ICON_SET || c->type == SH_CF_TOP10 || c->type == SH_CF_ABOVE_AVERAGE;
  gboolean dups = c->type == SH_CF_DUPLICATE || c->type == SH_CF_UNIQUE;
  if (!stats && !dups) return;
  GArray *nums = g_array_new(FALSE, FALSE, sizeof(double));
  if (dups) r->count = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  double sum = 0;
  for (guint i = 0; i < c->ranges->len; i++) {
    const ShRange *g = &g_array_index(c->ranges, ShRange, i);
    for (int rr = g->r1; rr <= MIN(g->r2, (int)e->sheet->rows->len - 1); rr++) {
      const ShRow *row = sh_row(e->sheet, rr);
      for (guint k = 0; k < row->n; k++) {
        const ShCell *cell = &row->cells[k];
        if (cell->col < g->c1 || cell->type == SH_EMPTY) continue;
        if (cell->col > g->c2) break;
        if (stats && cell->type == SH_NUM) { g_array_append_val(nums, cell->v.num); sum += cell->v.num; }
        if (dups && cell->type != SH_ERR) {
          char *key = value_key(cell);
          int n = GPOINTER_TO_INT(g_hash_table_lookup(r->count, key));
          g_hash_table_replace(r->count, key, GINT_TO_POINTER(n + 1));
        }
      }
    }
  }
  r->n = nums->len;
  r->nums = (double *)(void *)g_array_free(nums, FALSE);
  if (r->n) {
    qsort(r->nums, r->n, sizeof(double), dbl_cmp);
    r->avg = sum / r->n;
    double s2 = 0;
    for (int i = 0; i < r->n; i++) s2 += (r->nums[i] - r->avg) * (r->nums[i] - r->avg);
    r->sd = r->n > 1 ? sqrt(s2 / (r->n - 1)) : 0;
  }
  double lo = r->n ? r->nums[0] : 0, hi = r->n ? r->nums[r->n - 1] : 0;
  for (int i = 0; i < c->n_cfvo; i++) {
    const ShCfvo *v = &c->cfvo[i];
    double x = 0;
    gboolean ok = TRUE;
    if (v->type != SH_V_MIN && v->type != SH_V_MAX && v->type != SH_V_AUTO_MIN && v->type != SH_V_AUTO_MAX) {
      r->v[i] = v->val ? sh_expr_new(v->val) : NULL;
      ok = eval_num(e, r->v[i], r->or_, r->oc, &x);
    }
    switch (v->type) {
    case SH_V_MIN: x = lo; break;
    case SH_V_MAX: x = hi; break;
    case SH_V_AUTO_MIN: x = MIN(lo, 0); break;
    case SH_V_AUTO_MAX: x = MAX(hi, 0); break;
    case SH_V_PERCENT: x = lo + x / 100 * (hi - lo); break;
    case SH_V_PERCENTILE: x = percentile(r, x / 100); break;
    default: break;
    }
    r->th[i] = x;
    r->th_ok[i] = ok && isfinite(x);
  }
}

static int cmp_values(const ShCell *c, const ShValue *v, gboolean *ok) {
  *ok = TRUE;
  ShType t = c ? c->type : SH_EMPTY;
  if (t == SH_ERR || v->type == SH_ERR) { *ok = FALSE; return 0; }
  if (t == SH_EMPTY) {
    if (v->type == SH_STR) return *v->str ? -1 : 0;
    if (v->type == SH_BOOL) return -1;
    return 0 < v->num ? -1 : 0 > v->num;
  }
  int a = t == SH_NUM ? 0 : t == SH_STR ? 1 : 2;
  int b = v->type == SH_NUM || v->type == SH_EMPTY ? 0 : v->type == SH_STR ? 1 : 2;
  if (v->type == SH_EMPTY && t == SH_STR) return *c->v.str ? 1 : 0;
  if (a != b) return a - b;
  if (t == SH_STR) {
    char *x = g_utf8_casefold(c->v.str, -1), *y = g_utf8_casefold(v->str, -1);
    int r = g_utf8_collate(x, y);
    if (r == 0) r = strcmp(x, y);
    g_free(x); g_free(y);
    return r;
  }
  return c->v.num < v->num ? -1 : c->v.num > v->num;
}

static gboolean op_holds(ShOp op, int c1, int c2) {
  switch (op) {
  case SH_OP_EQ: return c1 == 0;
  case SH_OP_NE: return c1 != 0;
  case SH_OP_GT: return c1 > 0;
  case SH_OP_LT: return c1 < 0;
  case SH_OP_GE: return c1 >= 0;
  case SH_OP_LE: return c1 <= 0;
  case SH_OP_BETWEEN: return c1 >= 0 && c2 <= 0;
  default: return c1 < 0 || c2 > 0;
  }
}

static gboolean cell_is(ShCondEval *e, Rule *r, const ShCell *cell, int row, int col) {
  int cmp[2] = {0, 0};
  gboolean two = r->c->op == SH_OP_BETWEEN || r->c->op == SH_OP_NOT_BETWEEN;
  ShValue v[2] = {{0}, {0}};
  gboolean ok = TRUE;
  for (int i = 0; i < (two ? 2 : 1) && ok; i++)
    ok = r->f[i] && sh_expr_eval(r->f[i], e->book, e->sheet, row, col, row - r->or_, col - r->oc, &v[i]);
  if (ok && two && v[0].type == SH_NUM && v[1].type == SH_NUM && v[0].num > v[1].num) { ShValue t = v[0]; v[0] = v[1]; v[1] = t; }
  for (int i = 0; i < (two ? 2 : 1) && ok; i++) cmp[i] = cmp_values(cell, &v[i], &ok);
  sh_value_clear(&v[0]);
  sh_value_clear(&v[1]);
  return ok && op_holds(r->c->op, cmp[0], cmp[1]);
}

static gboolean truthy(ShCondEval *e, Rule *r, int row, int col) {
  ShValue v = {0};
  if (!r->f[0] || !sh_expr_eval(r->f[0], e->book, e->sheet, row, col, row - r->or_, col - r->oc, &v)) return FALSE;
  gboolean t = (v.type == SH_NUM || v.type == SH_BOOL) && v.num != 0;
  sh_value_clear(&v);
  return t;
}

static gboolean text_rule(ShCondEval *e, const ShCond *c, const ShCell *cell) {
  if (!c->text) return FALSE;
  char *t = cell && cell->type != SH_EMPTY ? sh_cell_display(e->book, cell, NULL) : g_strdup("");
  char *hay = g_utf8_casefold(t, -1), *nd = g_utf8_casefold(c->text, -1);
  gboolean r = c->type == SH_CF_BEGINS ? g_str_has_prefix(hay, nd) : c->type == SH_CF_ENDS ? g_str_has_suffix(hay, nd) : strstr(hay, nd) != NULL;
  if (c->type == SH_CF_NOT_CONTAINS) r = !r;
  g_free(t); g_free(hay); g_free(nd);
  return r;
}

static gboolean blank_text(const ShCell *c) {
  if (!c || c->type == SH_EMPTY) return TRUE;
  if (c->type != SH_STR) return FALSE;
  for (const char *p = c->v.str; *p; p++) if (*p != ' ') return FALSE;
  return TRUE;
}

static gboolean in_period(ShCondEval *e, const char *p, double v) {
  if (!p) return FALSE;
  GDateTime *now = g_date_time_new_now_local();
  int y, m, d;
  g_date_time_get_ymd(now, &y, &m, &d);
  int wd = g_date_time_get_day_of_week(now) % 7;
  g_date_time_unref(now);
  gboolean b04 = e->book->date1904;
  double t = sh_ymd_to_serial(y, m, d, b04), day = floor(v), a = t, b = t, wk = t - wd;
  #define MONTH(k) sh_ymd_to_serial(y + (m - 1 + (k) + 12) / 12 - 1, (m - 1 + (k) + 12) % 12 + 1, 1, b04)
  if (!strcmp(p, "yesterday")) a = b = t - 1;
  else if (!strcmp(p, "tomorrow")) a = b = t + 1;
  else if (!strcmp(p, "last7Days")) a = t - 6;
  else if (!strcmp(p, "thisWeek")) { a = wk; b = wk + 6; }
  else if (!strcmp(p, "lastWeek")) { a = wk - 7; b = wk - 1; }
  else if (!strcmp(p, "nextWeek")) { a = wk + 7; b = wk + 13; }
  else if (!strcmp(p, "thisMonth")) { a = MONTH(0); b = MONTH(1) - 1; }
  else if (!strcmp(p, "lastMonth")) { a = MONTH(-1); b = MONTH(0) - 1; }
  else if (!strcmp(p, "nextMonth")) { a = MONTH(1); b = MONTH(2) - 1; }
  return day >= a && day <= b;
}

static gboolean matches(ShCondEval *e, Rule *r, const ShCell *cell, int row, int col) {
  const ShCond *c = r->c;
  gboolean num = cell && cell->type == SH_NUM;
  switch (c->type) {
  case SH_CF_CELL_IS: return cell_is(e, r, cell, row, col);
  case SH_CF_EXPRESSION: return truthy(e, r, row, col);
  case SH_CF_CONTAINS: case SH_CF_NOT_CONTAINS: case SH_CF_BEGINS: case SH_CF_ENDS:
    return c->f[0] ? truthy(e, r, row, col) : text_rule(e, c, cell);
  case SH_CF_BLANKS: return blank_text(cell);
  case SH_CF_NOT_BLANKS: return !blank_text(cell);
  case SH_CF_ERRORS: return cell && cell->type == SH_ERR;
  case SH_CF_NOT_ERRORS: return !cell || cell->type != SH_ERR;
  case SH_CF_TIME_PERIOD: return num && in_period(e, c->text, cell->v.num);
  case SH_CF_TOP10: {
    if (!num || !r->n) return FALSE;
    int k = c->percent ? MAX(1, (int)floor(r->n * (double)c->rank / 100)) : c->rank;
    if (k <= 0) return FALSE;
    k = MIN(k, r->n);
    return c->bottom ? cell->v.num <= r->nums[k - 1] : cell->v.num >= r->nums[r->n - k];
  }
  case SH_CF_ABOVE_AVERAGE: {
    if (!num) return FALSE;
    double lim = r->avg + (c->below ? -1 : 1) * c->stddev * r->sd;
    if (c->equal && cell->v.num == lim) return TRUE;
    return c->below ? cell->v.num < lim : cell->v.num > lim;
  }
  case SH_CF_DUPLICATE: case SH_CF_UNIQUE: {
    if (!cell || cell->type == SH_EMPTY || cell->type == SH_ERR) return FALSE;
    char *k = value_key(cell);
    int n = GPOINTER_TO_INT(g_hash_table_lookup(r->count, k));
    g_free(k);
    return (n > 1) == (c->type == SH_CF_DUPLICATE);
  }
  default: return FALSE;
  }
}

static guint32 mix(guint32 a, guint32 b, double t) {
  guint32 o = 0;
  for (int s = 0; s < 24; s += 8) o |= (guint32)lround(((a >> s) & 255) * (1 - t) + ((b >> s) & 255) * t) << s;
  return SH_RGB(o);
}

static void color_scale(const Rule *r, double v, ShCondFx *fx) {
  int n = r->c->n_cfvo;
  if (n < 2 || (fx->dxf.mask & SH_DX_FILL)) return;
  for (int i = 0; i < n; i++) if (!r->th_ok[i]) return;
  guint32 col;
  if (v <= r->th[0]) col = r->c->colors[0];
  else if (v >= r->th[n - 1]) col = r->c->colors[n - 1];
  else {
    int i = 0;
    while (i < n - 2 && v > r->th[i + 1]) i++;
    double w = r->th[i + 1] - r->th[i];
    col = mix(r->c->colors[i], r->c->colors[i + 1], w > 0 ? CLAMP((v - r->th[i]) / w, 0, 1) : 1);
  }
  fx->dxf.mask |= SH_DX_FILL;
  fx->dxf.fill = SH_RGB(col);
}

static void data_bar(const Rule *r, double v, ShCondFx *fx) {
  const ShCond *c = r->c;
  if (fx->bar || c->n_cfvo < 2 || !r->th_ok[0] || !r->th_ok[1]) return;
  double lo = r->th[0], hi = r->th[1];
  double mn = c->bar_min_len / 100.0, mx = c->bar_max_len / 100.0;
  fx->bar = TRUE;
  fx->axis = -1;
  fx->bar_solid = c->bar_solid;
  fx->bar_border = c->bar_border ? (c->bar_border_color ? c->bar_border_color : c->colors[0]) : 0;
  fx->bar_color = c->colors[0];
  fx->hide_value |= c->hide_value;
  if (hi <= lo) { fx->bar_to = v >= hi ? mx : mn; return; }
  v = CLAMP(v, lo, hi);
  if (!c->colors[1] || c->bar_no_axis || lo >= 0) {
    fx->bar_to = mn + (v - lo) / (hi - lo) * (mx - mn);
    if (v < 0 && c->colors[1]) fx->bar_color = c->colors[1];
    return;
  }
  double axis = c->bar_axis_mid ? 0.5 : hi <= 0 ? 1 : -lo / (hi - lo);
  fx->axis = axis;
  if (v >= 0) { fx->bar_from = axis; fx->bar_to = axis + (hi > 0 ? v / hi : 0) * (1 - axis) * mx; }
  else {
    fx->bar_from = axis - v / lo * axis * mx;
    fx->bar_to = axis;
    fx->bar_color = c->colors[1];
    if (c->bar_border) fx->bar_border = c->colors[1];
  }
}

static void icon_set(const Rule *r, double v, ShCondFx *fx) {
  const ShCond *c = r->c;
  int n = c->n_cfvo;
  if (fx->icons || n < 3) return;
  int k = 0;
  for (int i = n - 1; i > 0; i--)
    if (r->th_ok[i] && (c->cfvo[i].gt ? v > r->th[i] : v >= r->th[i])) { k = i; break; }
  fx->icons = c->icons ? c->icons : "3TrafficLights1";
  fx->n_icons = n;
  fx->icon = c->reverse ? n - 1 - k : k;
  fx->hide_value |= c->hide_value;
}

static void merge_dxf(ShDxf *o, const ShDxf *d) {
  guint add = d->mask & ~o->mask;
  if (add & SH_DX_COLOR) o->color = d->color;
  if (add & SH_DX_FILL) o->fill = d->fill;
  if (add & SH_DX_BOLD) o->bold = d->bold;
  if (add & SH_DX_ITALIC) o->italic = d->italic;
  if (add & SH_DX_UNDERLINE) o->underline = d->underline;
  if (add & SH_DX_STRIKE) o->strike = d->strike;
  if (add & SH_DX_NUMFMT) o->numfmt = d->numfmt;
  if (add & SH_DX_BORDER) { memcpy(o->border, d->border, sizeof o->border); memcpy(o->bcolor, d->bcolor, sizeof o->bcolor); }
  o->mask |= add;
}

const ShCondFx *sh_cond_at(ShCondEval *e, int row, int col) {
  if (!e || !e->rules->len) return NULL;
  guint64 key = sh_key(row, col);
  gpointer hit;
  if (g_hash_table_lookup_extended(e->cache, &key, NULL, &hit)) return hit;
  ShCondFx fx = {.axis = -1};
  const ShCell *cell = NULL;
  gboolean got = FALSE, any = FALSE;
  for (guint i = 0; i < e->rules->len; i++) {
    Rule *r = &g_array_index(e->rules, Rule, i);
    if (row < r->box.r1 || row > r->box.r2 || col < r->box.c1 || col > r->box.c2 || !sh_ranges_contain(r->c->ranges, row, col)) continue;
    if (!got) { cell = sh_cell(e->sheet, row, col); got = TRUE; }
    if (!r->ready) prepare(e, r);
    if (r->c->type == SH_CF_COLOR_SCALE || r->c->type == SH_CF_DATA_BAR || r->c->type == SH_CF_ICON_SET) {
      if (!cell || cell->type != SH_NUM) continue;
      if (r->c->type == SH_CF_COLOR_SCALE) color_scale(r, cell->v.num, &fx);
      else if (r->c->type == SH_CF_DATA_BAR) data_bar(r, cell->v.num, &fx);
      else icon_set(r, cell->v.num, &fx);
      any = TRUE;
    } else if (matches(e, r, cell, row, col)) {
      merge_dxf(&fx.dxf, &r->c->dxf);
      any = TRUE;
      if (r->c->stop) break;
    }
  }
  ShCondFx *res = any ? g_memdup2(&fx, sizeof fx) : NULL;
  if (g_hash_table_size(e->cache) > 200000) g_hash_table_remove_all(e->cache);
  g_hash_table_insert(e->cache, g_memdup2(&key, sizeof key), res);
  return res;
}

static void rgb(cairo_t *cr, guint32 c) { cairo_set_source_rgb(cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0); }

void sh_cond_draw_bar(cairo_t *cr, const ShCondFx *fx, double x, double y, double w, double h) {
  double a = x + 2 + fx->bar_from * (w - 5), b = x + 2 + fx->bar_to * (w - 5), t = y + 1.5, bh = h - 4;
  if (b - a >= 0.5) {
    if (fx->bar_solid) rgb(cr, fx->bar_color);
    else {
      gboolean left = fx->axis >= 0 && fx->bar_to <= fx->axis + 1e-9;
      cairo_pattern_t *p = cairo_pattern_create_linear(left ? b : a, 0, left ? a : b, 0);
      double R = ((fx->bar_color >> 16) & 255) / 255.0, G = ((fx->bar_color >> 8) & 255) / 255.0, B = (fx->bar_color & 255) / 255.0;
      cairo_pattern_add_color_stop_rgb(p, 0, R, G, B);
      cairo_pattern_add_color_stop_rgb(p, 1, R + (1 - R) * .85, G + (1 - G) * .85, B + (1 - B) * .85);
      cairo_set_source(cr, p);
      cairo_pattern_destroy(p);
    }
    cairo_rectangle(cr, a, t, b - a, bh);
    cairo_fill(cr);
    if (fx->bar_border) {
      rgb(cr, fx->bar_border);
      cairo_set_line_width(cr, 1);
      cairo_rectangle(cr, floor(a) + .5, floor(t) + .5, MAX(1, round(b - a) - 1), round(bh) - 1);
      cairo_stroke(cr);
    }
  }
  if (fx->axis > 0 && fx->axis < 1) {
    double ax = floor(x + 2 + fx->axis * (w - 5)) + .5, dash[] = {2, 2};
    cairo_set_source_rgb(cr, .25, .25, .25);
    cairo_set_line_width(cr, 1);
    cairo_set_dash(cr, dash, 2, 0);
    cairo_move_to(cr, ax, y);
    cairo_line_to(cr, ax, y + h - 1);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0);
  }
}

#define GREEN 0x57A64A
#define YELLOW 0xF2B91D
#define RED 0xD9443A
#define GREY 0x8A8A8A

static void arrow(cairo_t *cr, double deg) {
  cairo_save(cr);
  cairo_rotate(cr, deg * G_PI / 180);
  static const double p[][2] = {{0, -.46}, {.4, -.02}, {.15, -.02}, {.15, .44}, {-.15, .44}, {-.15, -.02}, {-.4, -.02}};
  for (guint i = 0; i < G_N_ELEMENTS(p); i++) cairo_line_to(cr, p[i][0], p[i][1]);
  cairo_close_path(cr);
  cairo_fill(cr);
  cairo_restore(cr);
}

static void disc(cairo_t *cr, double r) { cairo_new_sub_path(cr); cairo_arc(cr, 0, 0, r, 0, 2 * G_PI); cairo_fill(cr); }

static void mark(cairo_t *cr, int kind) {
  cairo_set_line_width(cr, .13);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  if (kind == 0) { cairo_move_to(cr, -.18, -.18); cairo_line_to(cr, .18, .18); cairo_move_to(cr, .18, -.18); cairo_line_to(cr, -.18, .18); }
  else if (kind == 1) { cairo_move_to(cr, 0, -.24); cairo_line_to(cr, 0, .06); cairo_move_to(cr, 0, .24); cairo_line_to(cr, 0, .245); }
  else { cairo_move_to(cr, -.22, .02); cairo_line_to(cr, -.05, .2); cairo_line_to(cr, .24, -.18); }
  cairo_stroke(cr);
}

static void star(cairo_t *cr, double full) {
  cairo_new_path(cr);
  for (int i = 0; i < 10; i++) {
    double a = -G_PI / 2 + i * G_PI / 5, r = i % 2 ? .2 : .47;
    cairo_line_to(cr, r * cos(a), r * sin(a) + .03);
  }
  cairo_close_path(cr);
  cairo_path_t *p = cairo_copy_path(cr);
  cairo_set_source_rgb(cr, .88, .88, .88);
  cairo_fill(cr);
  cairo_save(cr);
  cairo_rectangle(cr, -.5, -.5, full, 1);
  cairo_clip(cr);
  cairo_append_path(cr, p);
  rgb(cr, YELLOW);
  cairo_fill(cr);
  cairo_restore(cr);
  cairo_append_path(cr, p);
  rgb(cr, 0xC8960F);
  cairo_set_line_width(cr, .05);
  cairo_stroke(cr);
  cairo_path_destroy(p);
}

void sh_cond_draw_icon(cairo_t *cr, const ShCondFx *fx, double x, double y, double size) {
  const char *s = fx->icons;
  int n = fx->n_icons, i = CLAMP(fx->icon, 0, n - 1);
  guint32 col3 = i == 0 ? RED : i == n - 1 ? GREEN : YELLOW;
  gboolean gray = strstr(s, "Gray") != NULL;
  cairo_save(cr);
  cairo_new_path(cr);
  cairo_translate(cr, x + size / 2, y + size / 2);
  cairo_scale(cr, size, size);
  if (strstr(s, "Arrows")) {
    double d = n == 3 ? (2 - i) * 90.0 : n == 4 ? (const double[]){180, 135, 45, 0}[i] : (4 - i) * 45.0;
    rgb(cr, gray ? GREY : col3);
    arrow(cr, d);
  } else if (strstr(s, "Triangles")) {
    rgb(cr, col3);
    if (i == 1) cairo_rectangle(cr, -.38, -.1, .76, .2);
    else {
      double d = i == 2 ? 1 : -1;
      cairo_move_to(cr, 0, -.32 * d); cairo_line_to(cr, .42, .3 * d); cairo_line_to(cr, -.42, .3 * d);
      cairo_close_path(cr);
    }
    cairo_fill(cr);
  } else if (strstr(s, "Flags")) {
    rgb(cr, 0x6B6B6B);
    cairo_rectangle(cr, -.32, -.44, .09, .9);
    cairo_fill(cr);
    rgb(cr, col3);
    cairo_move_to(cr, -.23, -.42); cairo_line_to(cr, .4, -.14); cairo_line_to(cr, -.23, .14);
    cairo_close_path(cr);
    cairo_fill(cr);
  } else if (strstr(s, "Signs")) {
    rgb(cr, col3);
    if (i == 0) { cairo_move_to(cr, 0, -.46); cairo_line_to(cr, .46, 0); cairo_line_to(cr, 0, .46); cairo_line_to(cr, -.46, 0); cairo_close_path(cr); cairo_fill(cr); }
    else if (i == 1) { cairo_move_to(cr, 0, -.42); cairo_line_to(cr, .47, .4); cairo_line_to(cr, -.47, .4); cairo_close_path(cr); cairo_fill(cr); }
    else disc(cr, .42);
  } else if (strstr(s, "Symbols2")) { rgb(cr, col3); cairo_scale(cr, 1.6, 1.6); mark(cr, i); }
  else if (strstr(s, "Symbols")) { rgb(cr, col3); disc(cr, .45); cairo_set_source_rgb(cr, 1, 1, 1); mark(cr, i); }
  else if (strstr(s, "Stars")) star(cr, i * .5);
  else if (strstr(s, "Rating")) {
    for (int k = 0; k < 4; k++) {
      double h = .25 + k * .22;
      rgb(cr, k < i + (n == 4) ? 0x4A7EBB : 0xD4D4D4);
      cairo_rectangle(cr, -.46 + k * .24, .46 - h, .19, h);
      cairo_fill(cr);
    }
  } else if (strstr(s, "Quarters")) {
    cairo_set_source_rgb(cr, 1, 1, 1);
    disc(cr, .42);
    rgb(cr, 0x4D4D4D);
    cairo_move_to(cr, 0, 0);
    cairo_arc(cr, 0, 0, .42, -G_PI / 2, -G_PI / 2 + i * G_PI / 2 + (i == 4 ? -1e-6 : 0));
    cairo_fill(cr);
    cairo_set_line_width(cr, .06);
    cairo_arc(cr, 0, 0, .42, 0, 2 * G_PI);
    cairo_stroke(cr);
  } else if (strstr(s, "Boxes")) {
    for (int k = 0; k < 4; k++) {
      static const double p[][2] = {{-.44, .04}, {.04, .04}, {-.44, -.44}, {.04, -.44}};
      rgb(cr, k < i ? 0x4A7EBB : 0xD4D4D4);
      cairo_rectangle(cr, p[k][0], p[k][1], .4, .4);
      cairo_fill(cr);
    }
  } else {
    if (strstr(s, "RedToBlack")) rgb(cr, (const guint32[]){0x3F3F3F, 0x9E9E9E, 0xF2A7A0, RED}[MIN(i, 3)]);
    else if (n == 4) rgb(cr, (const guint32[]){0x3F3F3F, RED, YELLOW, GREEN}[i]);
    else rgb(cr, col3);
    if (strstr(s, "Lights2")) {
      cairo_save(cr);
      rgb(cr, 0x3F3F3F);
      cairo_rectangle(cr, -.48, -.48, .96, .96);
      cairo_fill(cr);
      cairo_restore(cr);
      rgb(cr, col3);
      disc(cr, .36);
    } else disc(cr, .42);
  }
  cairo_restore(cr);
}

static guint32 tint(guint32 c, double t) { return mix(c, 0xFFFFFF, t); }

gboolean sh_table_look(ShSheet *sh, const guint32 theme[12], int r, int c, ShTableLook *o) {
  for (guint i = 0; i < sh->x->tables->len; i++) {
    const ShTable *t = sh->x->tables->pdata[i];
    const ShRange *g = &t->range;
    if (r < g->r1 || r > g->r2 || c < g->c1 || c > g->c2) continue;
    memset(o, 0, sizeof *o);
    const char *s = t->style && g_str_has_prefix(t->style, "TableStyle") ? t->style + 10 : NULL;
    if (!s) return FALSE;
    int kind = g_str_has_prefix(s, "Light") ? 0 : g_str_has_prefix(s, "Medium") ? 1 : g_str_has_prefix(s, "Dark") ? 2 : -1;
    if (kind < 0) return FALSE;
    int n = atoi(s + (const int[]){5, 6, 4}[kind]);
    if (n < 1) return FALSE;
    int hue = kind == 2 && n > 7 ? (n - 8) * 2 % 6 + 1 : (n - 1) % 7, var = (n - 1) / 7;
    guint32 base = hue ? theme[3 + hue] : theme[1], dk = SH_RGB(theme[1]), lt = SH_RGB(theme[0]);
    gboolean hdr = t->header_rows && r == g->r1, tot = t->totals_rows && r == g->r2;
    gboolean band = t->row_stripes && !hdr && !tot && (r - g->r1 - t->header_rows) % 2 == 0;
    gboolean cband = t->col_stripes && !hdr && !tot && (c - g->c1) % 2 == 0;
    gboolean edge = (t->first_col && c == g->c1) || (t->last_col && c == g->c2);
    o->bold = hdr || tot || edge;
    if (kind == 0) {
      if (var == 1) {
        if (hdr) { o->fill = SH_RGB(base); o->color = lt; }
        else o->line_t = band || tot ? SH_RGB(base) : 0;
      } else {
        if (band || cband) o->fill = hue ? tint(base, .8) : SH_RGB(0xD9D9D9);
        if (hue && var == 0) o->color = mix(base, 0, .25);
        if (hdr) { o->line_b = SH_RGB(base); o->line_t = SH_RGB(base); }
        if (tot) o->line_t = SH_RGB(base);
      }
      if (r == g->r2) o->line_b = SH_RGB(base);
    } else if (kind == 1) {
      if (hdr) { o->fill = SH_RGB(var == 3 ? tint(base, .8) : var == 2 ? theme[1] == 0 && !hue ? 0 : base : base); o->color = var == 3 ? dk : lt; }
      else if (var == 1 || var == 3) {
        o->fill = hue ? tint(base, band || cband ? .6 : .8) : SH_RGB(band || cband ? 0xBFBFBF : 0xD9D9D9);
        if (var == 1 && (tot || edge)) { o->fill = SH_RGB(base); o->color = lt; }
      } else if (band || cband) o->fill = var == 2 || !hue ? SH_RGB(0xD9D9D9) : tint(base, .8);
      if (var == 0 && !hdr) o->line_b = hue ? tint(base, .4) : SH_RGB(base);
      if (tot && var != 1) o->line_t = SH_RGB(base);
    } else {
      if (n <= 7) {
        o->color = lt;
        o->fill = hdr ? SH_RGB(0x000000) : hue ? mix(base, 0, band || cband ? .25 : 0) : SH_RGB(band || cband ? 0x404040 : 0x737373);
      } else if (hdr) { o->fill = SH_RGB(hue ? theme[3 + MIN(hue + 1, 6)] : 0); o->color = lt; }
      else o->fill = tint(base, band || cband ? .6 : .8);
    }
    return TRUE;
  }
  return FALSE;
}

GPtrArray *sh_valid_items(ShBook *book, ShSheet *sh, const ShValid *v, int r, int c) {
  if (v->type != SH_DV_LIST || !v->f[0]) return NULL;
  GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
  const char *f = v->f[0];
  gsize len = strlen(f);
  if (*f == '"' && len >= 2 && f[len - 1] == '"') {
    char *t = g_strndup(f + 1, len - 2), **p = g_strsplit(t, ",", -1);
    for (int i = 0; p[i]; i++) { g_strstrip(p[i]); if (*p[i]) g_ptr_array_add(out, g_strdup(p[i])); }
    g_strfreev(p);
    g_free(t);
    return out;
  }
  int orow, ocol;
  sh_ranges_origin(v->ranges, &orow, &ocol);
  char *ref = sh_formula_offset(f, r - orow, c - ocol);
  GArray *areas = g_array_new(FALSE, FALSE, sizeof(ShArea));
  if (sh_ref_areas(book, sh, ref, areas))
    for (guint i = 0; i < areas->len; i++) {
      ShArea *a = &g_array_index(areas, ShArea, i);
      sh_book_ensure_loaded(book, a->sheet, NULL);
      for (int rr = a->range.r1; rr <= MIN(a->range.r2, (int)a->sheet->rows->len - 1); rr++)
        for (int cc = a->range.c1; cc <= a->range.c2; cc++) {
          const ShCell *cell = sh_cell(a->sheet, rr, cc);
          if (cell && cell->type != SH_EMPTY && out->len < 5000) g_ptr_array_add(out, sh_cell_display(book, cell, NULL));
        }
    }
  g_array_free(areas, TRUE);
  g_free(ref);
  return out;
}

gboolean sh_valid_ok(ShBook *book, ShSheet *sh, const ShValid *v, int r, int c) {
  const ShCell *cell = sh_cell(sh, r, c);
  if (!cell || cell->type == SH_EMPTY) return TRUE;
  if (v->type == SH_DV_ANY) return TRUE;
  int orow, ocol;
  sh_ranges_origin(v->ranges, &orow, &ocol);
  if (v->type == SH_DV_LIST) {
    GPtrArray *items = sh_valid_items(book, sh, v, r, c);
    char *t = sh_cell_display(book, cell, NULL);
    gboolean ok = !items || !items->len;
    for (guint i = 0; items && i < items->len && !ok; i++) ok = !g_utf8_collate(items->pdata[i], t);
    g_free(t);
    if (items) g_ptr_array_unref(items);
    return ok;
  }
  ShValue a[2] = {{0}, {0}};
  gboolean ok = TRUE;
  int nf = v->type == SH_DV_CUSTOM ? 1 : v->op <= SH_OP_NOT_BETWEEN ? 2 : 1;
  for (int i = 0; i < nf && ok; i++) {
    ShExpr *e = v->f[i] ? sh_expr_new(v->f[i]) : NULL;
    ok = e && sh_expr_eval(e, book, sh, r, c, r - orow, c - ocol, &a[i]);
    sh_expr_free(e);
  }
  gboolean res = TRUE;
  if (ok && v->type == SH_DV_CUSTOM) res = (a[0].type == SH_NUM || a[0].type == SH_BOOL) && a[0].num != 0;
  else if (ok) {
    double x;
    if (v->type == SH_DV_LENGTH) { char *t = sh_cell_display(book, cell, NULL); x = g_utf8_strlen(t, -1); g_free(t); }
    else if (cell->type != SH_NUM) { res = FALSE; x = 0; }
    else x = cell->v.num;
    if (res && v->type == SH_DV_WHOLE && x != floor(x)) res = FALSE;
    if (res) res = op_holds(v->op, x < a[0].num ? -1 : x > a[0].num, x < a[1].num ? -1 : x > a[1].num);
  }
  sh_value_clear(&a[0]);
  sh_value_clear(&a[1]);
  return res;
}

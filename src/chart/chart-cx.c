#include "chart-priv.h"
#include "i18n.h"
#include <string.h>

enum { MAX_ROWS = 20000, MAX_LEVELS = 8, MAX_BINS = 400 };

void ch_cx_free(ChCx *x) {
  if (!x) return;
  g_slist_free_full(x->arena, g_free);
  if (x->geo) g_ptr_array_unref(x->geo);
  g_free(x->projection);
  g_free(x->attribution);
  g_free(x);
}

int ch_cx_levels(const ChData *d, int n) {
  if (!d || !d->n) return 0;
  return CLAMP(d->n_outer ? d->n_outer + 1 : n > 0 ? d->n / n : 1, 1, MAX_LEVELS);
}

const char *ch_cx_level(const ChData *d, int n, int i, int k) {
  int lv = ch_cx_levels(d, n);
  if (!lv || i < 0 || k < 0 || k >= lv) return NULL;
  const char *s;
  if (d->n_outer) {
    if (k == lv - 1) s = i < d->n ? d->s[i] : NULL;
    else { const ChLevel *l = &d->outer[lv - 2 - k]; s = i < l->n ? l->s[i] : NULL; }
  } else {
    int at = d->by_row ? k * n + i : i * lv + k;
    s = at < d->n ? d->s[at] : NULL;
  }
  return s && *s ? s : NULL;
}

static ChSer *new_ser(OdChart *c, const ChCxSer *from, const char *name, int idx, ChData *cat, ChData *val) {
  ChSer *s = ch_alloc(c, sizeof *s);
  s->idx = s->order = idx;
  s->name = ch_data_new(c, 1);
  s->name->s[0] = g_strdup(name ? name : "");
  s->cat = cat;
  s->val = val;
  s->smooth = -1;
  if (from) s->lbl = from->lbl;
  else {
    ch_tx_init(&s->lbl.tx);
    s->lbl.val = s->lbl.cat = s->lbl.ser = s->lbl.pct = s->lbl.bubble = s->lbl.key = s->lbl.leader = -1;
  }
  return s;
}

static void use_style(ChSer *s, const ChCxSer *x) {
  s->sp = x->sp;
  s->pts = x->pts;
  s->n_pts = x->n_pts;
}

static ChGroup *new_group(OdChart *c, ChType t, int n) {
  ChGroup *g = ch_alloc(c, sizeof *g);
  g->type = t;
  g->gap = .5;
  ch_tx_init(&g->lbl.tx);
  g->lbl.val = g->lbl.cat = g->lbl.ser = g->lbl.pct = g->lbl.bubble = g->lbl.key = g->lbl.leader = -1;
  g->ser = ch_alloc(c, MAX(n, 1) * sizeof(ChSer *));
  c->groups[c->n_groups++] = g;
  return g;
}

static void set_axes(OdChart *c, ChGroup *g, ChAxis *x, ChAxis *y) {
  g->x = x;
  g->y = y;
  x->used = y->used = TRUE;
  x->horiz = !g->horizontal;
  y->horiz = g->horizontal;
  x->pos = g->horizontal ? 'l' : 'b';
  y->pos = g->horizontal ? 'b' : y == c->cx->y2 ? 'r' : 'l';
  x->cross = y;
  y->cross = x;
  y->crosses = y == c->cx->y2 ? CH_CR_MAX : CH_CR_AUTO;
}

static const char *name_of(const ChCxSer *s) { return s->name && s->name->n ? s->name->s[0] : NULL; }

static const char *leaf_of(const ChData *d, int n, int i) {
  for (int k = ch_cx_levels(d, n) - 1; k >= 0; k--) { const char *s = ch_cx_level(d, n, i, k); if (s) return s; }
  return NULL;
}

static ChData *flat_cats(OdChart *c, const ChData *d, int n) {
  if (!d || !d->n) return NULL;
  ChData *r = ch_data_new(c, n);
  for (int i = 0; i < n; i++) r->s[i] = g_strdup(leaf_of(d, n, i));
  return r;
}

static void build_waterfall(OdChart *c, ChCxSer *s, int n) {
  ChCx *x = c->cx;
  ChGroup *g = new_group(c, CH_BAR, 3);
  g->overlap = 1;
  g->gap = x->gap >= 0 ? x->gap : .5;
  if (s->connectors) { g->level = ch_alloc(c, (n + 1) * sizeof(double)); g->n_level = n; }
  const char *names[] = {_("Увеличение"), _("Уменьшение"), _("Итог")};
  ChData *cat = flat_cats(c, s->cat, n), *from = ch_data_new(c, n);
  ChData *val[3];
  for (int k = 0; k < 3; k++) {
    val[k] = ch_data_new(c, n);
    val[k]->fmt = g_strdup(s->val->fmt);
    ChSer *q = new_ser(c, s, names[k], k, cat, val[k]);
    q->from = from;
    q->shown = s->val;
    q->sp = s->sp;
    q->pts = s->pts;
    q->n_pts = s->n_pts;
    q->lbl.pos = s->lbl.pos ? s->lbl.pos : CH_LP_OUT_END;
    g->ser[g->n_ser++] = q;
  }
  double sum = 0;
  for (int i = 0; i < n; i++) {
    double v = ch_val(s->val, i);
    gboolean total = FALSE;
    for (int k = 0; k < s->n_subs; k++) total |= s->subs[k] == i;
    if (isnan(v)) v = 0;
    from->v[i] = total ? 0 : sum;
    sum = total ? v : sum + v;
    val[total ? 2 : v < 0 ? 1 : 0]->v[i] = sum;
    if (g->level) g->level[i] = sum;
    if (g->level && i && total && fabs(g->level[i - 1] - sum) > 1e-9 * fabs(sum)) g->level[i - 1] = NAN;
  }
  if (x->x->lblpos == CH_TL_NEXT) x->x->lblpos = CH_TL_LOW;
  set_axes(c, g, x->x, x->y);
}

static void build_funnel(OdChart *c, ChCxSer *s, int n) {
  ChCx *x = c->cx;
  ChGroup *g = new_group(c, CH_BAR, 1);
  g->horizontal = g->funnel = TRUE;
  g->gap = x->gap >= 0 ? x->gap : .06;
  ChSer *q = g->ser[g->n_ser++] = new_ser(c, s, name_of(s), 0, flat_cats(c, s->cat, n), s->val);
  use_style(q, s);
  set_axes(c, g, x->x, x->y);
  x->x->reversed = TRUE;
  x->y->deleted = TRUE;
  x->y->has_major_grid = FALSE;
}

static int cmp_dbl(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }

static double *sorted_values(const ChData *d, int *n) {
  double *v = g_new(double, d->n + 1);
  *n = 0;
  for (int i = 0; i < d->n; i++) if (isfinite(d->v[i])) v[(*n)++] = d->v[i];
  qsort(v, *n, sizeof *v, cmp_dbl);
  return v;
}

typedef struct { double v; char *s; } Bin;
static int cmp_bin(const void *a, const void *b) { double x = ((const Bin *)a)->v, y = ((const Bin *)b)->v; return (x < y) - (x > y); }

static char *bin_num(double v, const char *fmt) {
  double m = v ? pow(10, 5 - floor(log10(fabs(v)))) : 1;
  if (isfinite(m) && m > 0) v = round(v * m) / m;
  return ch_format(v, fmt, FALSE);
}

static GArray *bins_of(const ChCxSer *s) {
  GArray *r = g_array_new(FALSE, TRUE, sizeof(Bin));
  int n;
  double *v = sorted_values(s->val, &n);
  if (!n) { g_free(v); return r; }
  double mean = 0, sd = 0, lo = v[0], hi = v[n - 1];
  for (int i = 0; i < n; i++) mean += v[i] / n;
  for (int i = 0; i < n; i++) sd += (v[i] - mean) * (v[i] - mean);
  sd = n > 1 ? sqrt(sd / (n - 1)) : 0;
  double under = s->under_auto ? mean - 3 * sd : s->under, over = s->over_auto ? mean + 3 * sd : s->over;
  if (!isnan(under) && !isnan(over) && over < under) over = under;
  gboolean has_u = !isnan(under), has_o = !isnan(over);
  if (has_u) lo = under;
  if (has_o) hi = over;
  if (hi < lo) hi = lo;
  double w = s->bin_size;
  if (!(w > 0) && s->bins > 0) w = (hi - lo) / MAX(s->bins - has_u - has_o, 1);
  if (!(w > 0)) {
    w = 3.5 * sd / cbrt(n);
    if (w > 0) { double p = pow(10, floor(log10(w)) - 1); w = ceil(w / p - 1e-9) * p; }
  }
  if (!(w > 0) || !isfinite(w)) w = 1;
  double q = ceil((hi - lo) / w - 1e-9);
  int k = q >= 1 ? (int)MIN(q, MAX_BINS) : 1;
  if (q > MAX_BINS) w = (hi - lo) / MAX_BINS;
  if (hi == lo && (has_u || has_o)) k = 0;
  g_array_set_size(r, k + has_u + has_o);
  for (int i = 0; i < n; i++) {
    int b;
    if (has_u && (s->closed_left ? v[i] < under : v[i] <= under)) b = 0;
    else if (has_o && (s->closed_left ? v[i] >= over : v[i] > over)) b = k + has_u;
    else {
      double t = (v[i] - lo) / w;
      b = s->closed_left ? (int)floor(t + 1e-9) : (int)ceil(t - 1e-9) - 1;
      b = CLAMP(b, 0, MAX(k - 1, 0)) + has_u;
    }
    if (b < (int)r->len) g_array_index(r, Bin, b).v++;
  }
  g_free(v);
  const char *f = s->val->fmt;
  for (int i = 0; i < k; i++) {
    char *a = bin_num(lo + i * w, f), *b = bin_num(has_o ? MIN(lo + (i + 1) * w, hi) : lo + (i + 1) * w, f);
    g_array_index(r, Bin, i + has_u).s = s->closed_left ? g_strdup_printf("[%s, %s%c", a, b, i == k - 1 && !has_o ? ']' : ')')
                                                        : g_strdup_printf("%c%s, %s]", i || has_u ? '(' : '[', a, b);
    g_free(a);
    g_free(b);
  }
  if (has_u) { char *a = bin_num(under, f); g_array_index(r, Bin, 0).s = g_strdup_printf("%s %s", s->closed_left ? "<" : "≤", a); g_free(a); }
  if (has_o) { char *a = bin_num(over, f); g_array_index(r, Bin, r->len - 1).s = g_strdup_printf("%s %s", s->closed_left ? "≥" : ">", a); g_free(a); }
  return r;
}

static GArray *sums_of(const ChCxSer *s, int n) {
  GArray *r = g_array_new(FALSE, TRUE, sizeof(Bin));
  GHashTable *h = g_hash_table_new(g_str_hash, g_str_equal);
  for (int i = 0; i < n; i++) {
    const char *t = leaf_of(s->cat, n, i);
    double v = ch_val(s->val, i);
    if (isnan(v)) continue;
    guint at = GPOINTER_TO_UINT(g_hash_table_lookup(h, t ? t : ""));
    if (!at) {
      Bin b = {0, g_strdup(t ? t : "")};
      g_array_append_val(r, b);
      at = r->len;
      g_hash_table_insert(h, (gpointer)(t ? t : ""), GUINT_TO_POINTER(at));
    }
    g_array_index(r, Bin, at - 1).v += v;
  }
  g_hash_table_unref(h);
  return r;
}

static void build_hist(OdChart *c, ChCxSer *s, int n) {
  ChCx *x = c->cx;
  GArray *b = s->aggregate && s->cat && s->cat->n ? sums_of(s, n) : bins_of(s);
  if (s->pareto) g_array_sort(b, cmp_bin);
  ChData *cat = ch_data_new(c, b->len), *val = ch_data_new(c, b->len);
  double all = 0, run = 0;
  for (guint i = 0; i < b->len; i++) {
    cat->s[i] = g_array_index(b, Bin, i).s;
    val->v[i] = g_array_index(b, Bin, i).v;
    all += MAX(val->v[i], 0);
  }
  if (s->aggregate) val->fmt = g_strdup(s->val->fmt);
  double most = 0;
  for (int i = 0; i < val->n; i++) most = MAX(most, val->v[i]);
  if (!s->aggregate && (x->y->major == 0 || x->y->major == 1)) x->y->major = most <= 5;
  ChGroup *g = new_group(c, CH_BAR, 1);
  g->gap = x->gap >= 0 ? x->gap : 0;
  ChSer *q = g->ser[g->n_ser++] = new_ser(c, s, name_of(s), 0, cat, val);
  use_style(q, s);
  if (q->sp.line.type == CH_FILL_AUTO) { q->sp.line.type = CH_FILL_SOLID; q->sp.line.c = c->lt1; q->sp.line.w = .75; }
  set_axes(c, g, x->x, x->y);
  if (s->pareto) {
    ChData *pct = ch_data_new(c, b->len);
    for (guint i = 0; i < b->len; i++) { run += MAX(val->v[i], 0); pct->v[i] = all > 0 ? run / all : 0; }
    ChGroup *l = new_group(c, CH_LINE, 1);
    ChSer *p = l->ser[l->n_ser++] = new_ser(c, NULL, _("Накопленный процент"), 1, cat, pct);
    p->sp = s->pareto_sp;
    p->marker.sym = CH_SYM_NONE;
    set_axes(c, l, x->x, x->y2);
    if (!x->y2->fmt) x->y2->fmt = "0%";
    x->y2->linked = FALSE;
    x->y2->min = 0;
    x->y2->max = 1;
    x->x->cross = x->y;
  }
  g_array_unref(b);
}

static double quartile(const double *v, int n, double p, gboolean inclusive) {
  double at = inclusive ? (n - 1) * p : CLAMP((n + 1) * p - 1, 0, n - 1);
  int i = (int)floor(at);
  return i + 1 < n ? v[i] + (at - i) * (v[i + 1] - v[i]) : v[n - 1];
}

static void build_box(OdChart *c) {
  ChCx *x = c->cx;
  GHashTable *h = g_hash_table_new(g_str_hash, g_str_equal);
  GPtrArray *names = g_ptr_array_new();
  int **at = g_new0(int *, x->n_ser);
  for (int si = 0; si < x->n_ser; si++) {
    ChCxSer *s = x->ser[si];
    int n = s->val ? MIN(s->val->n, 1 << 20) : 0;
    at[si] = g_new(int, n + 1);
    for (int i = 0; i < n; i++) {
      const char *t = leaf_of(s->cat, n, i);
      if (!t) t = s->cat && s->cat->n ? "" : "1";
      guint k = GPOINTER_TO_UINT(g_hash_table_lookup(h, t));
      if (!k && names->len < 1000) {
        g_ptr_array_add(names, (gpointer)t);
        k = names->len;
        g_hash_table_insert(h, (gpointer)t, GUINT_TO_POINTER(k));
      }
      at[si][i] = (int)k - 1;
    }
  }
  int nc = x->n_cat = names->len;
  x->box = ch_alloc(c, MAX(nc, 1) * x->n_ser * sizeof(ChBox));
  ChData *cat = ch_data_new(c, nc);
  for (int i = 0; i < nc; i++) cat->s[i] = g_strdup(names->pdata[i]);
  ChGroup *g = new_group(c, CH_BOX, x->n_ser);
  g->gap = x->gap >= 0 ? x->gap : 1;
  for (int si = 0; si < x->n_ser; si++) {
    ChCxSer *s = x->ser[si];
    ChBox *b = x->box + si * nc;
    int n = s->val ? MIN(s->val->n, 1 << 20) : 0;
    for (int i = 0; i < n; i++) if (at[si][i] >= 0 && isfinite(s->val->v[i])) b[at[si][i]].n++;
    for (int k = 0; k < nc; k++) { b[k].v = ch_alloc(c, (b[k].n + 1) * sizeof(double)); b[k].n = 0; }
    for (int i = 0; i < n; i++) if (at[si][i] >= 0 && isfinite(s->val->v[i])) { ChBox *q = &b[at[si][i]]; q->v[q->n++] = s->val->v[i]; }
    ChData *val = ch_data_new(c, nc);
    val->fmt = g_strdup(s->val ? s->val->fmt : NULL);
    for (int k = 0; k < nc; k++) {
      ChBox *q = &b[k];
      if (!q->n) continue;
      qsort(q->v, q->n, sizeof(double), cmp_dbl);
      q->q1 = quartile(q->v, q->n, .25, s->inclusive);
      q->med = quartile(q->v, q->n, .5, TRUE);
      q->q3 = quartile(q->v, q->n, .75, s->inclusive);
      double r = 1.5 * (q->q3 - q->q1);
      q->lo = q->q1;
      q->hi = q->q3;
      for (int i = 0; i < q->n; i++) {
        q->mean += q->v[i] / q->n;
        if (q->v[i] >= q->q1 - r) q->lo = MIN(q->lo, q->v[i]);
        if (q->v[i] <= q->q3 + r) q->hi = MAX(q->hi, q->v[i]);
      }
      val->v[k] = q->med;
    }
    g->ser[g->n_ser++] = new_ser(c, s, name_of(s), si, cat, val);
    use_style(g->ser[si], s);
    g_free(at[si]);
  }
  set_axes(c, g, x->x, x->y);
  g_free(at);
  g_ptr_array_unref(names);
  g_hash_table_unref(h);
}

static double sum_node(ChNode *p) {
  if (!p->child) return p->val = MAX(p->val, 0);
  p->val = 0;
  for (ChNode *q = p->child; q; q = q->next) p->val += sum_node(q);
  return p->val;
}

static int cmp_node(gconstpointer a, gconstpointer b) { double x = (*(ChNode *const *)a)->val, y = (*(ChNode *const *)b)->val; return (x < y) - (x > y); }

static void sort_nodes(ChNode *p) {
  GPtrArray *v = g_ptr_array_new();
  for (ChNode *q = p->child; q; q = q->next) g_ptr_array_add(v, q);
  for (guint i = 0; i < v->len / 2; i++) { gpointer t = v->pdata[i]; v->pdata[i] = v->pdata[v->len - 1 - i]; v->pdata[v->len - 1 - i] = t; }
  g_ptr_array_sort(v, cmp_node);
  p->child = v->len ? v->pdata[0] : NULL;
  for (guint i = 0; i < v->len; i++) {
    ChNode *q = v->pdata[i];
    q->next = i + 1 < v->len ? v->pdata[i + 1] : NULL;
    sort_nodes(q);
  }
  g_ptr_array_unref(v);
}

static void build_tree(OdChart *c, ChCxSer *s, int n, ChType type) {
  ChCx *x = c->cx;
  n = MIN(n, MAX_ROWS);
  int total = s->val->n, lv = ch_cx_levels(s->cat, total);
  x->root = ch_alloc(c, sizeof(ChNode));
  x->root->row = x->root->branch = -1;
  x->depth = 0;
  GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  const char *prev[MAX_LEVELS] = {NULL};
  int nb = 0;
  for (int i = 0; i < n; i++) {
    const char *path[MAX_LEVELS];
    int deep = 0;
    for (int k = 0; k < lv; k++) if ((path[k] = ch_cx_level(s->cat, total, i, k))) deep = k + 1;
    if (!deep) { if (!(ch_val(s->val, i) > 0)) continue; path[0] = ""; deep = 1; }
    for (int k = 0; k < deep; k++) {
      if (!path[k]) path[k] = prev[k] ? prev[k] : "";
      else if (g_strcmp0(path[k], prev[k])) for (int m = k + 1; m < lv; m++) prev[m] = NULL;
      prev[k] = path[k];
    }
    ChNode *p = x->root;
    GString *key = g_string_new(NULL);
    for (int k = 0; k < deep; k++) {
      g_string_append_printf(key, "%s\x1f", path[k]);
      ChNode *q = k == deep - 1 ? NULL : g_hash_table_lookup(h, key->str);
      if (!q) {
        q = ch_alloc(c, sizeof *q);
        q->name = ch_strdup(c, path[k]);
        q->row = i;
        q->depth = k + 1;
        q->branch = k ? p->branch : nb++;
        q->next = p->child;
        p->child = q;
        if (k < deep - 1) g_hash_table_insert(h, g_strdup(key->str), q);
      }
      p = q;
    }
    g_string_free(key, TRUE);
    double v = ch_val(s->val, i);
    p->val = isnan(v) ? 0 : v;
    x->depth = MAX(x->depth, deep);
  }
  g_hash_table_unref(h);
  ChGroup *g = new_group(c, type, nb);
  g->lbl = s->lbl;
  g->n_ser = nb;
  for (ChNode *q = x->root->child; q; q = q->next) {
    ChData *v = ch_data_new(c, 1);
    ChSer *b = new_ser(c, s, q->name, q->branch, NULL, v);
    b->sp = s->sp;
    for (int k = 0; k < s->n_pts; k++) if (s->pts[k].idx == q->row && s->pts[k].sp.fill.type) b->sp = s->pts[k].sp;
    g->ser[q->branch] = b;
  }
  sum_node(x->root);
  for (ChNode *q = x->root->child; q; q = q->next) g->ser[q->branch]->val->v[0] = q->val;
  sort_nodes(x->root);
}

static void build_map(OdChart *c, ChCxSer *s, int n) {
  ChCx *x = c->cx;
  ChGroup *g = new_group(c, CH_MAP, 1);
  g->ser[g->n_ser++] = new_ser(c, s, name_of(s), 0, flat_cats(c, s->cat, n), s->val);
  g->lbl = s->lbl;
  x->n_cats = 0;
  if (!s->colour || !s->colour->n || ch_cx_levels(s->colour, n) != 1) return;
  x->cats = ch_alloc(c, (MIN(s->colour->n, 200) + 1) * sizeof(char *));
  for (int i = 0; i < s->colour->n && x->n_cats < 200; i++) {
    const char *t = s->colour->s[i];
    gboolean old = !t || !*t;
    for (int k = 0; k < x->n_cats && !old; k++) old = !strcmp(x->cats[k], t);
    if (!old) x->cats[x->n_cats++] = ch_strdup(c, t);
  }
}

void ch_cx_build(OdChart *c) {
  ChCx *x = c->cx;
  c->n_groups = 0;
  c->note = NULL;
  g_ptr_array_set_size(c->datas, x->n_datas);
  g_slist_free_full(g_steal_pointer(&x->arena), g_free);
  x->box = NULL;
  x->n_cat = 0;
  x->root = NULL;
  x->cats = NULL;
  x->n_cats = 0;
  GSList *own = c->arena;
  c->arena = NULL;
  c->groups = ch_alloc(c, 4 * sizeof(ChGroup *));
  ChCxSer *s = x->n_ser ? x->ser[0] : NULL;
  int n = s && s->val ? s->val->n : 0;
  if (!n && s && s->cat && x->kind == CX_MAP) n = s->cat->n;
  gboolean any = n > 0;
  if (x->kind == CX_BOX) for (int i = 0; i < x->n_ser; i++) any |= x->ser[i]->val && x->ser[i]->val->n;
  if (!any) c->note = _("Нет данных для диаграммы");
  else switch (x->kind) {
    case CX_WATERFALL: build_waterfall(c, s, n); break;
    case CX_FUNNEL: build_funnel(c, s, n); break;
    case CX_HIST: build_hist(c, s, n); break;
    case CX_BOX: build_box(c); break;
    case CX_TREEMAP: build_tree(c, s, n, CH_TREEMAP); break;
    case CX_SUNBURST: build_tree(c, s, n, CH_SUNBURST); break;
    case CX_MAP: build_map(c, s, n); break;
    default: c->note = _("Этот вид диаграммы не поддерживается");
  }
  x->arena = c->arena;
  c->arena = own;
}

static GdkRGBA ink(const OdChart *c) {
  GdkRGBA k = c->tx.color, b = c->lt1;
  return (GdkRGBA){k.red * .65 + b.red * .35, k.green * .65 + b.green * .35, k.blue * .65 + b.blue * .35, 1};
}

void ch_draw_box(ChDraw *d, ChGroup *g) {
  const OdChart *c = d->c;
  const ChCx *x = c->cx;
  cairo_t *cr = d->cr;
  int nc = x->n_cat, ns = g->n_ser;
  double slot = ch_axis_slot(g->x), bw = slot / (ns + g->gap), r = CLAMP(bw * .08, 1.5, 3);
  GdkRGBA line = ink(c);
  ChLine none = {0};
  cairo_save(cr);
  cairo_rectangle(cr, d->plot.x, d->plot.y - 3, d->plot.w, d->plot.h + 6);
  cairo_clip(cr);
  for (int si = 0; si < ns; si++) {
    const ChSer *s = g->ser[si];
    const ChCxSer *o = x->ser[si];
    ChFill f;
    ChLine ln;
    GdkRGBA ac;
    ch_point_style(c, g, s, -1, &f, &ln, &ac);
    if (!ln.type) { ln.type = CH_FILL_SOLID; ln.c = line; }
    double w = bw * (ns > 1 ? .88 : 1), px = NAN, py = NAN;
    for (int k = 0; k < nc; k++) {
      const ChBox *b = &x->box[si * nc + k];
      if (!b->n) continue;
      double cx = ch_axis_pos(g->x, k) + (si - (ns - 1) / 2.) * bw, hw = w / 2;
#define Y(v) ch_axis_pos(g->y, v)
      cairo_new_path(cr);
      for (int t = 0; t < 2; t++) {
        double a = Y(t ? b->q3 : b->q1), e = Y(t ? b->hi : b->lo);
        cairo_move_to(cr, cx, a); cairo_line_to(cr, cx, e);
        cairo_move_to(cr, cx - hw / 2, e); cairo_line_to(cr, cx + hw / 2, e);
      }
      ch_stroke(d, &ln, &line, .75);
      ChRect q = {cx - hw, MIN(Y(b->q1), Y(b->q3)), 2 * hw, fabs(Y(b->q1) - Y(b->q3))};
      cairo_rectangle(cr, q.x, q.y, q.w, q.h);
      ch_fill_path(d, &f, &ac, q);
      ch_stroke(d, &ln, &line, .75);
      cairo_move_to(cr, cx - hw, Y(b->med)); cairo_line_to(cr, cx + hw, Y(b->med));
      ch_stroke(d, &ln, &line, .75);
      gdk_cairo_set_source_rgba(cr, &ac);
      for (int i = 0; i < b->n; i++) {
        gboolean out = b->v[i] < b->lo || b->v[i] > b->hi;
        if (out ? !o->outliers : !o->inner) continue;
        if (i && b->v[i] == b->v[i - 1]) continue;
        cairo_new_path(cr);
        cairo_arc(cr, cx, Y(b->v[i]), r, 0, 2 * G_PI);
        cairo_fill(cr);
      }
      double my = Y(b->mean);
      if (o->mean_marker) {
        cairo_new_path(cr);
        cairo_move_to(cr, cx - r, my - r); cairo_line_to(cr, cx + r, my + r);
        cairo_move_to(cr, cx - r, my + r); cairo_line_to(cr, cx + r, my - r);
        ch_stroke(d, &none, &line, .9);
      }
      if (o->mean_line && !isnan(px)) {
        cairo_new_path(cr);
        cairo_move_to(cr, px, py); cairo_line_to(cr, cx, my);
        ch_stroke(d, &none, &ac, 1);
      }
      px = cx;
      py = my;
      ChLabel l;
      ChLblPos pos;
      if (ch_make_label(d, g, s, k, &l, &pos)) ch_put_label(d, &l, cx + hw + 2, Y(b->med), 0, -.5);
#undef Y
    }
  }
  cairo_restore(cr);
}

static GdkRGBA on_colour(const OdChart *c, const GdkRGBA *bg) {
  return .299 * bg->red + .587 * bg->green + .114 * bg->blue > .72 ? c->dk1 : c->lt1;
}

typedef struct { ChDraw *d; const ChGroup *g; const ChCxSer *s; ChTx tx; gboolean own_col, banner, top; double cx, cy, r0, dr; } Tree;

static const char *node_text(Tree *t, const ChNode *n) {
  const ChDLbls *l = &t->s->lbl;
  if (!l->present || l->deleted) return NULL;
  GString *o = g_string_new(l->cat != 0 ? n->name : "");
  if (l->val == 1) {
    char *v = ch_format(n->val, l->fmt ? l->fmt : t->s->val->fmt, t->d->c->date1904);
    if (o->len) g_string_append(o, l->sep ? l->sep : ", ");
    g_string_append(o, v);
    g_free(v);
  }
  return ch_keep(t->d, g_string_free(o, FALSE));
}

static void node_fill(Tree *t, const ChNode *n, ChRect r, GdkRGBA *col) {
  ChFill f;
  ChLine ln;
  ch_point_style(t->d->c, t->g, t->g->ser[n->branch], -1, &f, &ln, col);
  for (int k = 0; k < t->s->n_pts && n->depth > 1; k++)
    if (t->s->pts[k].idx == n->row && !n->child && t->s->pts[k].sp.fill.type) f = t->s->pts[k].sp.fill;
  ch_fill_path(t->d, &f, col, r);
  if (f.type == CH_FILL_SOLID) *col = f.c;
  if (!ln.type) { ln.type = CH_FILL_SOLID; ln.c = t->d->c->lt1; ln.w = 1; }
  ch_stroke(t->d, &ln, NULL, 1);
}

static void text_in(Tree *t, const char *s, const ChTx *tx, ChRect r, gboolean middle) {
  double w, h;
  if (!s || !*s) return;
  ch_text_size(t->d, s, tx, 0, &w, &h);
  if (r.h < h || r.w < MIN(w, tx->size * 1.6)) return;
  PangoLayout *l = ch_text(t->d, s, tx, 0);
  pango_layout_set_width(l, (int)(r.w * PANGO_SCALE));
  pango_layout_set_wrap(l, PANGO_WRAP_WORD);
  pango_layout_set_height(l, (int)(r.h * PANGO_SCALE));
  pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
  if (middle) pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
  int pw, ph;
  pango_layout_get_size(l, &pw, &ph);
  ch_show(t->d, l, tx, middle ? r.x + (r.w - (double)pw / PANGO_SCALE) / 2 : r.x, middle ? r.y + (r.h - (double)ph / PANGO_SCALE) / 2 : r.y);
  g_object_unref(l);
}

static void map_node(Tree *t, const ChNode *n, ChRect r);

static void squarify(Tree *t, const ChNode *first, double total, ChRect r) {
  while (first && total > 0 && r.w > .3 && r.h > .3) {
    double side = MIN(r.w, r.h), scale = r.w * r.h / total, sum = 0, worst = INFINITY;
    const ChNode *end = first;
    for (; end && end->val > 0; end = end->next) {
      double s2 = sum + end->val, a = s2 * scale / side, hi = first->val * scale / a, lo = end->val * scale / a;
      double ratio = MAX(hi / a, a / lo);
      if (ratio > worst) break;
      worst = ratio;
      sum = s2;
    }
    if (end == first) return;
    double thick = sum * scale / side, at = 0;
    for (const ChNode *q = first; q != end; q = q->next) {
      double len = q->val / sum * side;
      map_node(t, q, r.w >= r.h ? (ChRect){r.x, r.y + at, thick, len} : (ChRect){r.x + at, r.y, len, thick});
      at += len;
    }
    if (r.w >= r.h) { r.x += thick; r.w -= thick; } else { r.y += thick; r.h -= thick; }
    total -= sum;
    first = end;
  }
}

static void map_node(Tree *t, const ChNode *n, ChRect r) {
  cairo_t *cr = t->d->cr;
  GdkRGBA col;
  if (!n->child || (n->depth == 1 && t->banner)) {
    cairo_new_path(cr);
    cairo_rectangle(cr, r.x, r.y, r.w, r.h);
    node_fill(t, n, r, &col);
    ChTx tx = t->tx;
    if (!t->own_col) tx.color = on_colour(t->d->c, &col);
    if (!n->child) { text_in(t, node_text(t, n), &tx, (ChRect){r.x + 4, r.y + 3, r.w - 8, r.h - 5}, FALSE); return; }
    double h = tx.size * 1.7;
    tx.bold = TRUE;
    if (r.h > h * 2) { text_in(t, n->name, &tx, (ChRect){r.x + 4, r.y + 2, r.w - 8, h}, FALSE); r.y += h; r.h -= h; }
  }
  squarify(t, n->child, n->val, r);
  if (n->depth == 1 && t->top && t->s->lbl.present && !t->s->lbl.deleted) {
    ChTx tx = t->tx;
    tx.size *= 1.5;
    tx.bold = TRUE;
    ChFill f;
    ChLine ln;
    ch_point_style(t->d->c, t->g, t->g->ser[n->branch], -1, &f, &ln, &col);
    if (!t->own_col) tx.color = on_colour(t->d->c, &col);
    text_in(t, n->name, &tx, (ChRect){r.x + 4, r.y + 3, r.w - 8, r.h - 6}, TRUE);
  }
}

static void ring_node(Tree *t, const ChNode *n, double a0, double a1) {
  cairo_t *cr = t->d->cr;
  if (a1 - a0 < .0015) return;
  if (n->depth > 0) {
    double r0 = t->r0 + (n->depth - 1) * t->dr, r1 = r0 + t->dr, mid = (a0 + a1) / 2, rm = (r0 + r1) / 2;
    gboolean full = a1 - a0 > 2 * G_PI - 1e-6;
    cairo_new_path(cr);
    cairo_arc(cr, t->cx, t->cy, r1, a0, a1);
    if (full) cairo_close_path(cr);
    if (full) cairo_new_sub_path(cr);
    cairo_arc_negative(cr, t->cx, t->cy, r0, a1, a0);
    cairo_close_path(cr);
    GdkRGBA col;
    node_fill(t, n, (ChRect){t->cx - r1, t->cy - r1, 2 * r1, 2 * r1}, &col);
    const char *s = node_text(t, n);
    if (s && *s) {
      ChTx tx = t->tx;
      if (!t->own_col) tx.color = on_colour(t->d->c, &col);
      double w, h, arc = (a1 - a0) * rm, chord = full ? 2 * rm : 2 * rm * sin(MIN((a1 - a0) / 2, G_PI / 2));
      ch_text_size(t->d, s, &tx, 0, &w, &h);
      gboolean along = h * 1.1 < t->dr && w < chord * .85, radial = !along && h < arc * .95;
      if (along || radial) {
        double rot = mid + (along ? G_PI / 2 : 0), room = along ? w + 1 : t->dr - 5;
        rot = remainder(rot, 2 * G_PI);
        if (rot > G_PI / 2 + 1e-9) rot -= G_PI;
        if (rot < -G_PI / 2 - 1e-9) rot += G_PI;
        cairo_save(cr);
        cairo_translate(cr, t->cx + cos(mid) * rm, t->cy + sin(mid) * rm);
        cairo_rotate(cr, rot);
        text_in(t, s, &tx, (ChRect){-room / 2, -h / 2 - .5, room, h + 1}, TRUE);
        cairo_restore(cr);
      }
    }
  }
  double a = a0;
  if (n->val > 0) for (const ChNode *q = n->child; q; q = q->next) { double e = a + (a1 - a0) * q->val / n->val; ring_node(t, q, a, e); a = e; }
}

void ch_draw_tree(ChDraw *d, ChGroup *g, ChRect r) {
  ChCx *x = d->c->cx;
  Tree t = {.d = d, .g = g, .s = x->ser[0]};
  if (!x->root || !(x->root->val > 0)) return;
  t.tx = ch_tx_merge(d->c->tx, &t.s->lbl.tx);
  if (t.tx.size <= 0) t.tx.size = 9;
  t.own_col = t.s->lbl.tx.has_color;
  t.banner = t.s->parents == 1 && x->depth > 1;
  t.top = t.s->parents == 2 && x->depth > 1;
  cairo_save(d->cr);
  if (g->type == CH_TREEMAP) squarify(&t, x->root->child, x->root->val, r);
  else {
    double R = MIN(r.w, r.h) / 2 - 1;
    t.cx = r.x + r.w / 2;
    t.cy = r.y + r.h / 2;
    t.dr = R / (x->depth + .6);
    t.r0 = R - t.dr * x->depth;
    ring_node(&t, x->root, -G_PI / 2, 1.5 * G_PI);
  }
  cairo_restore(d->cr);
}

static double mercator(double lat) { return asinh(tan(CLAMP(lat, -84, 84) * G_PI / 180)) * 180 / G_PI; }
static double miller(double lat) { return 1.25 * asinh(tan(.8 * lat * G_PI / 180)) * 180 / G_PI; }

typedef struct { int kind; double n, C, r0, lon0, x0, y0, k, ox, oy; } Proj;

static void project(const Proj *p, double lon, double lat, double *x, double *y) {
  if (p->kind == 2) {
    double r = sqrt(MAX(p->C - 2 * p->n * sin(lat * G_PI / 180), 0)) / p->n, a = p->n * (lon - p->lon0) * G_PI / 180;
    *x = r * sin(a) * 180 / G_PI;
    *y = (r * cos(a) - p->r0) * 180 / G_PI;
  } else {
    *x = lon;
    *y = -(p->kind ? miller(lat) : mercator(lat));
  }
  *x = p->ox + (*x - p->x0) * p->k;
  *y = p->oy + (*y - p->y0) * p->k;
}

static GdkRGBA mix(const GdkRGBA *a, const GdkRGBA *b, double t) {
  return (GdkRGBA){a->red + (b->red - a->red) * t, a->green + (b->green - a->green) * t, a->blue + (b->blue - a->blue) * t, 1};
}

static GdkRGBA scale_colour(const ChCx *x, const double *at, double v) {
  for (int i = 1; i < x->n_col; i++)
    if (v <= at[i] || i == x->n_col - 1) {
      double s = at[i] - at[i - 1];
      return mix(&x->col[i - 1], &x->col[i], s > 0 ? CLAMP((v - at[i - 1]) / s, 0, 1) : 1);
    }
  return x->col[0];
}

static void region_path(cairo_t *cr, const Proj *p, const ChRegion *r) {
  int i = 0;
  cairo_new_path(cr);
  for (int k = 0; k < r->n_ring; k++) {
    double lx = 1e9, ly = 1e9;
    gboolean open = FALSE;
    for (; i < r->ring[k]; i++) {
      double x, y;
      project(p, r->xy[2 * i], r->xy[2 * i + 1], &x, &y);
      x = CLAMP(x, -20000, 20000);
      y = CLAMP(y, -20000, 20000);
      if (open && fabs(x - lx) + fabs(y - ly) < .35) continue;
      if (open) cairo_line_to(cr, x, y); else cairo_move_to(cr, x, y);
      open = TRUE;
      lx = x;
      ly = y;
    }
    if (open) cairo_close_path(cr);
  }
}

void ch_draw_map(ChDraw *d, ChGroup *g, ChRect area) {
  OdChart *c = d->c;
  ChCx *x = c->cx;
  ChCxSer *s = x->ser[0];
  cairo_t *cr = d->cr;
  int n = s->val ? s->val->n : s->cat ? s->cat->n : 0, hits = 0;
  GPtrArray *geo = x->geo;
  for (int pass = geo ? 0 : 1; pass < 2; pass++) {
    if (pass) geo = ch_geo_world();
    ch_geo_assign(c, geo, s, n);
    hits = 0;
    for (guint i = 0; i < geo->len; i++) hits += ((ChRegion *)geo->pdata[i])->row >= 0;
    if (hits) break;
  }
  ChTx tx = ch_tx_merge(c->tx, &c->legend_tx);
  if (tx.size <= 0) tx.size = 9;
  if (!hits) {
    PangoLayout *l = ch_text(d, _("Названия регионов не найдены на карте"), &tx, area.w);
    pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
    ch_show(d, l, &tx, area.x, area.y + area.h / 2 - tx.size);
    g_object_unref(l);
    return;
  }
  double lo = INFINITY, hi = -INFINITY, x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
  for (guint i = 0; i < geo->len; i++) {
    const ChRegion *r = geo->pdata[i];
    if (!isnan(r->value)) { lo = MIN(lo, r->value); hi = MAX(hi, r->value); }
    if ((geo != x->geo && r->row < 0) || r->n_ring == 0) continue;
    x0 = MIN(x0, r->x0); x1 = MAX(x1, r->x1);
    y0 = MIN(y0, r->y0); y1 = MAX(y1, r->y1);
  }
  if (x->world || !(x1 > x0) || x1 - x0 > 150) { x0 = -180; x1 = 180; y0 = -57; y1 = 84; }
  double at[3];
  for (int i = 0; i < x->n_col; i++) at[i] = !isnan(x->pos[i]) ? x->pos[i] : lo + (hi - lo) * i / MAX(x->n_col - 1, 1);

  gboolean cats = x->n_cats > 0;
  if (c->has_legend && (cats || hi >= lo)) {
    double w = 0, tw, th;
    char *t[3] = {NULL};
    if (!cats) for (int i = 0; i < x->n_col; i++) { t[i] = (char *)ch_keep(d, ch_format(at[i], s->val->fmt, c->date1904)); ch_text_size(d, t[i], &tx, 0, &tw, NULL); w = MAX(w, tw); }
    for (int i = 0; i < x->n_cats; i++) { ch_text_size(d, x->cats[i], &tx, 0, &tw, NULL); w = MAX(w, tw); }
    ch_text_size(d, "0", &tx, 0, NULL, &th);
    w = MIN(w, area.w * .3);
    double bx = c->legend_pos == 'l' ? area.x : area.x + area.w - w - 16, y = area.y + 2;
    if (!cats) {
      double bh = MIN(area.h * .5, 90);
      cairo_pattern_t *p = cairo_pattern_create_linear(0, y, 0, y + bh);
      for (int i = 0; i < x->n_col; i++) {
        double o = at[x->n_col - 1] > at[0] ? (at[i] - at[0]) / (at[x->n_col - 1] - at[0]) : i / MAX(x->n_col - 1., 1);
        cairo_pattern_add_color_stop_rgb(p, CLAMP(1 - o, 0, 1), x->col[i].red, x->col[i].green, x->col[i].blue);
      }
      cairo_rectangle(cr, bx, y, 11, bh);
      cairo_set_source(cr, p);
      cairo_fill(cr);
      cairo_pattern_destroy(p);
      for (int i = 0; i < x->n_col; i += x->n_col - 1) {
        PangoLayout *l = ch_text(d, t[i], &tx, 0);
        ch_show(d, l, &tx, bx + 15, i ? y : y + bh - th);
        g_object_unref(l);
      }
    } else for (int i = 0; i < x->n_cats && y + th < area.y + area.h; i++, y += th * 1.2) {
      GdkRGBA k = ch_auto_color(c, i, x->n_cats);
      gdk_cairo_set_source_rgba(cr, &k);
      cairo_rectangle(cr, bx + 2, y + th / 2 - 3, 6, 6);
      cairo_fill(cr);
      text_in(&(Tree){.d = d}, x->cats[i], &tx, (ChRect){bx + 13, y, w + 2, th + .5}, FALSE);
    }
    area.w -= w + 22;
    if (c->legend_pos == 'l') area.x += w + 22;
  }
  if (area.w < 10 || area.h < 10) return;

  Proj p = {.k = 1};
  p.kind = !g_strcmp0(x->projection, "albers") && x1 - x0 < 120 && y0 * y1 > 0 ? 2 : !g_strcmp0(x->projection, "mercator") ? 0 : x1 - x0 > 100 ? 1 : 0;
  if (p.kind == 2) {
    double a = (y0 + (y1 - y0) / 6) * G_PI / 180, b = (y1 - (y1 - y0) / 6) * G_PI / 180;
    p.n = (sin(a) + sin(b)) / 2;
    p.C = cos(a) * cos(a) + 2 * p.n * sin(a);
    p.lon0 = (x0 + x1) / 2;
    if (fabs(p.n) < .05) p.kind = 0;
    else p.r0 = sqrt(MAX(p.C - 2 * p.n * sin((y0 + y1) / 2 * G_PI / 180), 0)) / p.n;
  }
  double ax = INFINITY, ay = INFINITY, bx = -INFINITY, by = -INFINITY;
  for (int i = 0; i <= 40; i++) {
    double u = x0 + (x1 - x0) * (i % 11) / 10., v = y0 + (y1 - y0) * (i / 11) / 3., px, py;
    project(&p, u, v, &px, &py);
    ax = MIN(ax, px); bx = MAX(bx, px);
    ay = MIN(ay, py); by = MAX(by, py);
  }
  double k = MIN(area.w / MAX(bx - ax, 1e-3), area.h / MAX(by - ay, 1e-3)) * (geo == x->geo || x1 - x0 > 300 ? 1 : .9);
  p.x0 = ax;
  p.y0 = ay;
  p.k = k;
  p.ox = area.x + (area.w - (bx - ax) * k) / 2;
  p.oy = area.y + (area.h - (by - ay) * k) / 2;

  GdkRGBA white = c->lt1, dark = c->tx.color, land = mix(&white, &dark, .13);
  ChTx lt = ch_tx_merge(c->tx, &s->lbl.tx);
  if (lt.size <= 0) lt.size = 9;
  cairo_save(cr);
  cairo_rectangle(cr, area.x, area.y, area.w, area.h);
  cairo_clip(cr);
  cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
  for (guint i = 0; i < geo->len; i++) {
    const ChRegion *r = geo->pdata[i];
    GdkRGBA col = land;
    if (r->row >= 0 && cats) {
      const char *t = r->row < s->colour->n ? s->colour->s[r->row] : NULL;
      for (int m = 0; t && m < x->n_cats; m++) if (!strcmp(t, x->cats[m])) col = ch_auto_color(c, m, x->n_cats);
    } else if (!isnan(r->value)) col = scale_colour(x, at, r->value);
    for (int m = 0; m < s->n_pts && r->row >= 0; m++) if (s->pts[m].idx == r->row && s->pts[m].sp.fill.type == CH_FILL_SOLID) col = s->pts[m].sp.fill.c;
    region_path(cr, &p, r);
    gdk_cairo_set_source_rgba(cr, &col);
    cairo_fill_preserve(cr);
    gdk_cairo_set_source_rgba(cr, &white);
    cairo_set_line_width(cr, .5);
    cairo_stroke(cr);
  }
  for (guint i = 0; i < geo->len && s->lbl.present && !s->lbl.deleted; i++) {
    const ChRegion *r = geo->pdata[i];
    ChLabel l;
    ChLblPos pos;
    if (r->row < 0 || !ch_make_label(d, g, g->ser[0], r->row, &l, &pos)) continue;
    double best = -1, mx = 0, my = 0, ww = 0, tw;
    int j = 0;
    for (int m = 0; m < r->n_ring; m++) {
      double a0 = INFINITY, a1 = -INFINITY, b0 = INFINITY, b1 = -INFINITY;
      for (; j < r->ring[m]; j++) {
        double px, py;
        project(&p, r->xy[2 * j], r->xy[2 * j + 1], &px, &py);
        a0 = MIN(a0, px); a1 = MAX(a1, px); b0 = MIN(b0, py); b1 = MAX(b1, py);
      }
      if ((a1 - a0) * (b1 - b0) > best) { best = (a1 - a0) * (b1 - b0); mx = (a0 + a1) / 2; my = (b0 + b1) / 2; ww = a1 - a0; }
    }
    ch_text_size(d, l.rich.n ? l.rich.runs[0].text : "", &lt, 0, &tw, NULL);
    if (tw < ww) ch_put_label(d, &l, mx, my, -.5, -.5);
  }
  cairo_restore(cr);
  if (geo == x->geo && x->attribution && *x->attribution) {
    ChTx a = tx;
    a.size = 6;
    a.color = ch_line_gray(c);
    PangoLayout *l = ch_text(d, x->attribution, &a, 0);
    int w, h;
    pango_layout_get_size(l, &w, &h);
    ch_show(d, l, &a, area.x + area.w - (double)w / PANGO_SCALE, area.y + area.h - (double)h / PANGO_SCALE);
    g_object_unref(l);
  }
}

#include "chart-priv.h"
#include <string.h>

typedef struct { double x, y; gboolean ok; int i; } Pt;

GdkRGBA ch_auto_color(const OdChart *c, int i, int n) {
  int s = (c->style - 1) % 8;
  i = MAX(i, 0);
  if (s == 1) {
    static const double var[][2] = {{1, 0}, {.6, 0}, {.8, .2}, {.8, 0}, {.6, .4}, {.5, 0}, {.7, .3}, {.7, 0}, {.5, .5}};
    GdkRGBA a = c->accent[i % 6];
    int r = i / 6 % (int)G_N_ELEMENTS(var);
    if (r) ch_tint(&a, var[r][0], var[r][1]);
    return a;
  }
  GdkRGBA a = s == 0 ? (GdkRGBA){.5, .5, .5, 1} : c->accent[s - 2];
  double t = n > 1 ? (double)(i % n) / (n - 1) : .5;
  if (t < .5) ch_tint(&a, .55 + .9 * t, 0);
  else ch_tint(&a, 1 - (t - .5), t - .5);
  return a;
}

gboolean ch_group_varied(const OdChart *c, const ChGroup *g) {
  if (g->type == CH_PIE || g->type == CH_DOUGHNUT) return g->vary != 0 && g->n_ser > 0;
  if (g->type != CH_BAR && g->type != CH_BUBBLE) return FALSE;
  return g->vary == 1 && g->n_ser == 1 && c->n_groups == 1 && g->ser[0]->sp.fill.type == CH_FILL_AUTO;
}

static int total_series(const OdChart *c) {
  int n = 0;
  for (int i = 0; i < c->n_groups; i++) n += c->groups[i]->n_ser;
  return n;
}

static const ChPoint *find_point(const ChSer *s, int pt) {
  for (int i = 0; pt >= 0 && i < s->n_pts; i++) if (s->pts[i].idx == pt) return &s->pts[i];
  return NULL;
}

static void over_line(ChLine *l, const ChLine *o) {
  if (o->type) { l->type = o->type; l->c = o->c; }
  if (o->w > 0) l->w = o->w;
  if (o->dash) l->dash = o->dash;
}

void ch_point_style(const OdChart *c, const ChGroup *g, const ChSer *s, int pt, ChFill *fill, ChLine *line, GdkRGBA *autoc) {
  gboolean var = pt >= 0 && ch_group_varied(c, g);
  *fill = s->sp.fill;
  *line = s->sp.line;
  *autoc = var ? ch_auto_color(c, pt, ch_ser_points(s)) : ch_auto_color(c, s->idx, total_series(c));
  const ChPoint *p = find_point(s, pt);
  if (p) {
    if (p->sp.fill.type) *fill = p->sp.fill;
    over_line(line, &p->sp.line);
  }
}

gboolean ch_marker_style(const OdChart *c, const ChGroup *g, const ChSer *s, int pt, ChMarker *out, GdkRGBA *autoc) {
  static const ChSymbol cycle[] = {CH_SYM_DIAMOND, CH_SYM_SQUARE, CH_SYM_TRIANGLE, CH_SYM_X, CH_SYM_STAR, CH_SYM_CIRCLE,
                                   CH_SYM_PLUS, CH_SYM_DOT, CH_SYM_DASH};
  *out = s->marker;
  *autoc = ch_auto_color(c, s->idx, total_series(c));
  const ChPoint *p = find_point(s, pt);
  if (p && p->has_marker) {
    if (p->marker.sym) out->sym = p->marker.sym;
    if (p->marker.size > 0) out->size = p->marker.size;
    if (p->marker.sp.fill.type) out->sp.fill = p->marker.sp.fill;
    over_line(&out->sp.line, &p->marker.sp.line);
  }
  if (out->sym == CH_SYM_NONE || (out->sym == CH_SYM_AUTO && !g->markers)) return FALSE;
  if (out->sym == CH_SYM_AUTO) {
    out->sym = cycle[MAX(s->idx, 0) % G_N_ELEMENTS(cycle)];
    if (out->size <= 0) out->size = 7;
  }
  if (out->size <= 0) out->size = 5;
  return TRUE;
}

void ch_draw_marker(ChDraw *d, const ChMarker *m, const GdkRGBA *autoc, double x, double y) {
  cairo_t *cr = d->cr;
  double r = m->size / 2;
  ChRect b = {x - r, y - r, 2 * r, 2 * r};
  gboolean open = FALSE;
  cairo_new_path(cr);
  switch (m->sym) {
    case CH_SYM_SQUARE: cairo_rectangle(cr, b.x, b.y, b.w, b.h); break;
    case CH_SYM_DIAMOND:
      cairo_move_to(cr, x, y - r); cairo_line_to(cr, x + r, y); cairo_line_to(cr, x, y + r); cairo_line_to(cr, x - r, y);
      cairo_close_path(cr);
      break;
    case CH_SYM_TRIANGLE:
      cairo_move_to(cr, x, y - r); cairo_line_to(cr, x + r, y + r); cairo_line_to(cr, x - r, y + r);
      cairo_close_path(cr);
      break;
    case CH_SYM_DASH: cairo_rectangle(cr, x - r, y - r * .25, 2 * r, r * .5); break;
    case CH_SYM_DOT: cairo_rectangle(cr, x - r * .25, y - r * .25, r * 1.25, r * .5); break;
    case CH_SYM_X: case CH_SYM_STAR: case CH_SYM_PLUS:
      open = TRUE;
      if (m->sym != CH_SYM_PLUS) {
        cairo_move_to(cr, x - r, y - r); cairo_line_to(cr, x + r, y + r);
        cairo_move_to(cr, x + r, y - r); cairo_line_to(cr, x - r, y + r);
      }
      if (m->sym != CH_SYM_X) { cairo_move_to(cr, x, y - r); cairo_line_to(cr, x, y + r); }
      if (m->sym == CH_SYM_PLUS) { cairo_move_to(cr, x - r, y); cairo_line_to(cr, x + r, y); }
      break;
    default: cairo_arc(cr, x, y, r, 0, 2 * G_PI);
  }
  if (!open) ch_fill_path(d, &m->sp.fill, autoc, b);
  if (open || m->sp.line.type == CH_FILL_SOLID) ch_stroke(d, &m->sp.line, autoc, 1);
  cairo_new_path(cr);
}

double ch_stack(const ChGroup *g, int ser, int i, double *base) {
  double v = ch_val(g->ser[ser]->val, i), b = 0, total = 0;
  if (isnan(v)) v = 0;
  if (!g->grouping) { if (base) *base = 0; return v; }
  for (int s = 0; s < (g->grouping == CH_GROUP_PERCENT ? g->n_ser : ser); s++) {
    double o = ch_val(g->ser[s]->val, i);
    if (isnan(o)) continue;
    total += fabs(o);
    if (s < ser && (g->type != CH_BAR || (o < 0) == (v < 0))) b += o;
  }
  if (g->grouping == CH_GROUP_PERCENT) {
    if (total <= 0) { if (base) *base = 0; return 0; }
    b /= total;
    v /= total;
  }
  if (base) *base = b;
  return b + v;
}

static const ChDLbls *lbl_point(const ChSer *s, int i) {
  for (int k = 0; k < s->lbl.n_pts; k++) if (s->lbl.pts[k].idx == i) return &s->lbl.pts[k];
  return NULL;
}

static const char *num_text(ChDraw *d, double v, const char *fmt) { return ch_keep(d, ch_format(v, fmt, d->c->date1904)); }

static gboolean make_label(ChDraw *d, const ChGroup *g, const ChSer *s, int i, double pct, ChLabel *out, ChLblPos *pos) {
  const ChDLbls *base = s->lbl.present ? &s->lbl : &g->lbl, *p = lbl_point(s, i);
  if (p ? p->deleted : !base->present || base->deleted) return FALSE;
#define FLAG(f) (p && p->f >= 0 ? p->f : base->f >= 0 ? base->f : 0)
  gboolean val = FLAG(val), cat = FLAG(cat), ser = FLAG(ser), per = FLAG(pct), bub = FLAG(bubble);
#undef FLAG
  memset(out, 0, sizeof *out);
  *pos = p && p->pos ? p->pos : base->pos;
  out->tx = ch_tx_merge(d->c->tx, &base->tx);
  out->sp = base->sp;
  if (p) {
    out->tx = ch_tx_merge(out->tx, &p->tx);
    if (p->sp.fill.type) out->sp.fill = p->sp.fill;
    if (p->sp.line.type) out->sp.line = p->sp.line;
    if (p->layout.set) {
      if (!isnan(p->layout.x)) out->dx = p->layout.x * d->full.w;
      if (!isnan(p->layout.y)) out->dy = p->layout.y * d->full.h;
      out->leader = base->leader == 1;
    }
  }
  if (out->tx.size <= 0) out->tx.size = 10;
  gboolean pie = g->type == CH_PIE || g->type == CH_DOUGHNUT, xy = g->type == CH_SCATTER || g->type == CH_BUBBLE;
  const char *fmt = p && p->fmt ? p->fmt : base->fmt;
  const char *vfmt = fmt && g_ascii_strcasecmp(fmt, "general") ? fmt : s->val ? s->val->fmt : NULL;
  double v = ch_val(s->shown ? s->shown : s->val, i);
  const char *vt = isnan(v) ? "" : num_text(d, v, vfmt);
  const char *pt = isnan(pct) ? "" : num_text(d, pct, fmt && strchr(fmt, '%') ? fmt : "0%");
  const char *ct = xy ? (s->cat && !isnan(ch_val(s->cat, i)) ? num_text(d, ch_val(s->cat, i), fmt ? fmt : s->cat->fmt) : ch_keep(d, g_strdup_printf("%d", i + 1)))
                      : ch_cat_text(d, s->cat, i, NULL);
  const char *st = s->name && s->name->n && s->name->s[0] ? s->name->s[0] : "";
  ChRun *runs;
  if (p && p->rich.n) {
    runs = g_new0(ChRun, p->rich.n);
    ch_keep(d, (char *)runs);
    for (int k = 0; k < p->rich.n; k++) {
      runs[k] = p->rich.runs[k];
      const char *f = runs[k].field;
      if (!f) continue;
      if (!strcmp(f, "VALUE") || !strcmp(f, "YVALUE")) runs[k].text = vt;
      else if (!strcmp(f, "CATEGORYNAME") || !strcmp(f, "XVALUE")) runs[k].text = ct;
      else if (!strcmp(f, "SERIESNAME")) runs[k].text = st;
      else if (!strcmp(f, "PERCENTAGE")) runs[k].text = pt;
      else if (!strcmp(f, "CELLRANGE")) runs[k].text = s->lblrange && i < s->lblrange->n && s->lblrange->s[i] ? s->lblrange->s[i] : "";
    }
    out->rich = (ChRich){runs, p->rich.n};
    return TRUE;
  }
  const char *sep = p && p->sep ? p->sep : base->sep;
  if (!sep) sep = pie && cat && per && !val && !ser ? "\n" : "; ";
  GString *t = g_string_new(NULL);
  const char *parts[] = {ser ? st : NULL, cat ? ct : NULL, val ? vt : NULL, per && pie ? pt : NULL,
                         bub && !isnan(ch_val(s->size, i)) ? num_text(d, ch_val(s->size, i), fmt ? fmt : s->size->fmt) : NULL};
  for (guint k = 0; k < G_N_ELEMENTS(parts); k++) {
    if (!parts[k] || !*parts[k]) continue;
    if (t->len) g_string_append(t, sep);
    g_string_append(t, parts[k]);
  }
  if (!t->len) { g_string_free(t, TRUE); return FALSE; }
  runs = g_new0(ChRun, 1);
  ch_keep(d, (char *)runs);
  runs->text = ch_keep(d, g_string_free(t, FALSE));
  ch_tx_init(&runs->tx);
  out->rich = (ChRich){runs, 1};
  return TRUE;
}

static void put_label(ChDraw *d, ChLabel *l, double x, double y, double ax, double ay) {
  l->x = l->lx = x;
  l->y = l->ly = y;
  l->ax = ax;
  l->ay = ay;
  g_array_append_val(d->labels, *l);
}

gboolean ch_make_label(ChDraw *d, const ChGroup *g, const ChSer *s, int i, ChLabel *out, ChLblPos *pos) { return make_label(d, g, s, i, NAN, out, pos); }
void ch_put_label(ChDraw *d, ChLabel *l, double x, double y, double ax, double ay) { put_label(d, l, x, y, ax, ay); }

static void put_around(ChDraw *d, ChLabel *l, ChLblPos pos, ChLblPos def, double x, double y, double r) {
  if (!pos) pos = def;
  r += 2;
  switch (pos) {
    case CH_LP_T: case CH_LP_OUT_END: put_label(d, l, x, y - r, -.5, -1); break;
    case CH_LP_B: put_label(d, l, x, y + r, -.5, 0); break;
    case CH_LP_L: put_label(d, l, x - r - 1, y, -1, -.5); break;
    case CH_LP_CTR: put_label(d, l, x, y, -.5, -.5); break;
    default: put_label(d, l, x + r + 1, y, 0, -.5);
  }
}

static void clip_plot(ChDraw *d, double m) {
  cairo_rectangle(d->cr, d->plot.x - m, d->plot.y - m, d->plot.w + 2 * m, d->plot.h + 2 * m);
  cairo_clip(d->cr);
}

static gboolean in_plot(const ChDraw *d, double x, double y) {
  return x >= d->plot.x - .6 && x <= d->plot.x + d->plot.w + .6 && y >= d->plot.y - .6 && y <= d->plot.y + d->plot.h + .6;
}

static void to_xy(const ChAxis *x, double cp, double vp, double *px, double *py) {
  *px = x->horiz ? cp : vp;
  *py = x->horiz ? vp : cp;
}

static double err_amount(const ChErr *e, const ChData *v, int i, gboolean plus) {
  double x = ch_val(v, i);
  switch (e->type) {
    case CH_ERR_PERCENT: return fabs(x) * e->val / 100;
    case CH_ERR_CUSTOM: { const ChData *s = plus ? e->p : e->m; double r = ch_val(s, s && s->n == 1 ? 0 : i); return isnan(r) ? 0 : r; }
    case CH_ERR_STDDEV: case CH_ERR_STDERR: {
      double m = 0, q = 0;
      int n = 0;
      for (int k = 0; k < v->n; k++) if (!isnan(v->v[k])) { m += v->v[k]; n++; }
      if (n < 2) return 0;
      m /= n;
      for (int k = 0; k < v->n; k++) if (!isnan(v->v[k])) q += (v->v[k] - m) * (v->v[k] - m);
      q = sqrt(q / (n - 1));
      return e->type == CH_ERR_STDDEV ? q * e->val : q / sqrt(n);
    }
    default: return e->val;
  }
}

static void draw_errbars(ChDraw *d, const ChErr *e, const ChAxis *a, const ChData *src, int n, const double *vals, const double *other) {
  if (!e->present || !src) return;
  cairo_t *cr = d->cr;
  double dev = 0;
  if (e->type == CH_ERR_STDDEV || e->type == CH_ERR_STDERR) dev = err_amount(e, src, 0, TRUE);
  cairo_new_path(cr);
  for (int i = 0; i < n; i++) {
    if (isnan(vals[i]) || isnan(other[i])) continue;
    double up = e->plus ? (dev ? dev : err_amount(e, src, i, TRUE)) : 0, dn = e->minus ? (dev ? dev : err_amount(e, src, i, FALSE)) : 0;
    double p0 = ch_axis_pos(a, vals[i] - dn), p1 = ch_axis_pos(a, vals[i] + up), o = other[i], cap = e->no_cap ? 0 : 3;
#define XY(c, v, f) (a->horiz ? f(cr, v, c) : f(cr, c, v))
    XY(o, p0, cairo_move_to); XY(o, p1, cairo_line_to);
    if (cap && e->minus) { XY(o - cap, p0, cairo_move_to); XY(o + cap, p0, cairo_line_to); }
    if (cap && e->plus) { XY(o - cap, p1, cairo_move_to); XY(o + cap, p1, cairo_line_to); }
#undef XY
  }
  GdkRGBA c = d->c->tx.color;
  ch_stroke(d, &e->sp.line, &c, .75);
}

static gboolean poly_fit(const double *x, const double *y, int n, int order, double *co) {
  int m = order + 1;
  double a[8][9] = {{0}};
  for (int k = 0; k < n; k++) {
    double p[16] = {1};
    for (int i = 1; i <= 2 * order; i++) p[i] = p[i - 1] * x[k];
    for (int i = 0; i < m; i++) { for (int j = 0; j < m; j++) a[i][j] += p[i + j]; a[i][m] += p[i] * y[k]; }
  }
  for (int i = 0; i < m; i++) {
    int pv = i;
    for (int r = i + 1; r < m; r++) if (fabs(a[r][i]) > fabs(a[pv][i])) pv = r;
    if (fabs(a[pv][i]) < 1e-12) return FALSE;
    for (int j = 0; j <= m; j++) { double t = a[i][j]; a[i][j] = a[pv][j]; a[pv][j] = t; }
    for (int r = 0; r < m; r++) {
      if (r == i) continue;
      double f = a[r][i] / a[i][i];
      for (int j = i; j <= m; j++) a[r][j] -= f * a[i][j];
    }
  }
  for (int i = 0; i < m; i++) co[i] = a[i][m] / a[i][i];
  return TRUE;
}

static double eval_trend(const ChTrend *t, const double *co, double x0, double sc, double x) {
  if (t->type == CH_TR_LOG || t->type == CH_TR_POWER) { if (x <= 0) return NAN; x = log(x); }
  double u = (x - x0) / sc, r = 0;
  int ord = t->type == CH_TR_POLY ? t->order : 1;
  for (int i = ord; i >= 0; i--) r = r * u + co[i];
  return t->type == CH_TR_EXP || t->type == CH_TR_POWER ? exp(r) : r;
}

static void draw_trends(ChDraw *d, const ChGroup *g, const ChSer *s) {
  gboolean xy = g->type == CH_SCATTER || g->type == CH_BUBBLE;
  int n = ch_ser_points(s), m = 0;
  if (!s->n_trends || n < 2) return;
  double *x = g_new(double, n), *y = g_new(double, n), *fx = g_new(double, n), *fy = g_new(double, n);
  for (int i = 0; i < n; i++) {
    double v = ch_val(s->val, i), u = xy && s->cat && !isnan(ch_val(s->cat, i)) ? ch_val(s->cat, i) : i + 1;
    if (!isnan(v)) { x[m] = u; y[m++] = v; }
  }
  for (int k = 0; k < s->n_trends; k++) {
    const ChTrend *t = &s->trends[k];
    GdkRGBA c = d->c->tx.color;
    cairo_new_path(d->cr);
    gboolean pen = FALSE;
#define PLOT(U, V) do { \
      double cp = ch_axis_pos(g->x, xy ? (U) : (U) - 1), vp = ch_axis_pos(g->y, V), px, py; \
      to_xy(g->x, cp, vp, &px, &py); \
      if (pen) cairo_line_to(d->cr, px, py); else cairo_move_to(d->cr, px, py); \
      pen = TRUE; } while (0)
    if (t->type == CH_TR_MOVING) {
      for (int i = t->period - 1; i < m; i++) {
        double sum = 0;
        for (int j = 0; j < t->period; j++) sum += y[i - j];
        PLOT(x[i], sum / t->period);
      }
    } else {
      int q = 0;
      double lo = INFINITY, hi = -INFINITY, co[8] = {0};
      gboolean lx = t->type == CH_TR_LOG || t->type == CH_TR_POWER, ly = t->type == CH_TR_EXP || t->type == CH_TR_POWER;
      for (int i = 0; i < m; i++) {
        lo = MIN(lo, x[i]);
        hi = MAX(hi, x[i]);
        if ((lx && x[i] <= 0) || (ly && y[i] <= 0)) continue;
        fx[q] = lx ? log(x[i]) : x[i];
        fy[q++] = ly ? log(y[i]) : y[i];
      }
      double a = INFINITY, b = -INFINITY;
      for (int i = 0; i < q; i++) { a = MIN(a, fx[i]); b = MAX(b, fx[i]); }
      double x0 = (a + b) / 2, sc = b > a ? (b - a) / 2 : 1;
      for (int i = 0; i < q; i++) fx[i] = (fx[i] - x0) / sc;
      if (q >= 2 && poly_fit(fx, fy, q, t->type == CH_TR_POLY ? MIN(t->order, q - 1) : 1, co)) {
        lo -= t->back;
        hi += t->fwd;
        for (int i = 0; i <= 64; i++) {
          double u = lo + (hi - lo) * i / 64, v = eval_trend(t, co, x0, sc, u);
          if (isfinite(v)) PLOT(u, v);
        }
      }
    }
#undef PLOT
    ch_stroke(d, &t->sp.line, &c, 1.5);
  }
  g_free(x); g_free(y); g_free(fx); g_free(fy);
}

static void draw_bars(ChDraw *d, const ChGroup *g) {
  const ChAxis *x = g->x, *y = g->y;
  double slot = ch_axis_slot(x), dirn = x->px1 >= x->px0 ? 1 : -1;
  int n = g->grouping ? 1 : MAX(g->n_ser, 1);
  double bw = slot / (n - (n - 1) * g->overlap + g->gap);
  double total = bw * (n - (n - 1) * g->overlap);
  double cross = ch_cross_value(x), fmax = 0;
  GdkRGBA white = d->c->lt1;
  if (g->funnel) for (int i = 0; i < ch_ser_points(g->ser[0]); i++) if (!isnan(ch_val(g->ser[0]->val, i))) fmax = MAX(fmax, fabs(ch_val(g->ser[0]->val, i)));
  for (int si = 0; si < g->n_ser; si++) {
    const ChSer *s = g->ser[si];
    int np = ch_ser_points(s);
    double *tops = g_new(double, np + 1), *mids = g_new(double, np + 1);
    cairo_save(d->cr);
    clip_plot(d, 0);
    for (int i = 0; i < np; i++) {
      double v = ch_val(s->val, i), c = ch_cat_pos(x, s, i), base = cross;
      tops[i] = mids[i] = NAN;
      if (isnan(v) || isnan(c)) continue;
      double off = g->grouping ? 0 : si * bw * (1 - g->overlap);
      double c0 = c + dirn * (-total / 2 + off), c1 = c0 + dirn * bw;
      double top = v;
      if (g->grouping) top = ch_stack(g, si, i, &base);
      if (s->from) base = ch_val(s->from, i);
      double p0 = y->log_base && base <= 0 ? y->px0 : ch_axis_pos(y, base), p1 = ch_axis_pos(y, top);
      if (g->funnel) {
        double half = fmax > 0 ? fabs(v) / fmax * d->plot.w * .48 : 0, mid = d->plot.x + d->plot.w / 2;
        p0 = mid - half;
        p1 = mid + half;
      }
      tops[i] = top;
      mids[i] = (c0 + c1) / 2;
      ChRect r = x->horiz ? (ChRect){MIN(c0, c1), MIN(p0, p1), fabs(c1 - c0), fabs(p1 - p0)}
                          : (ChRect){MIN(p0, p1), MIN(c0, c1), fabs(p1 - p0), fabs(c1 - c0)};
      ChFill f;
      ChLine ln;
      GdkRGBA ac;
      ch_point_style(d->c, g, s, i, &f, &ln, &ac);
      if (v < 0 && s->invert_neg && f.type != CH_FILL_NONE && !ch_group_varied(d->c, g)) {
        if (!ln.type) { ln.type = CH_FILL_SOLID; ln.c = f.type == CH_FILL_SOLID ? f.c : ac; }
        f.type = CH_FILL_SOLID;
        f.c = white;
      }
      cairo_new_path(d->cr);
      cairo_rectangle(d->cr, r.x, r.y, r.w, r.h);
      ch_fill_path(d, &f, &ac, r);
      if (ln.type == CH_FILL_SOLID) ch_stroke(d, &ln, NULL, .75);
      cairo_new_path(d->cr);
      ChLabel l;
      ChLblPos pos;
      if (s->sp.fill.type == CH_FILL_NONE && s->lbl.deleted) continue;
      if (!make_label(d, g, s, i, NAN, &l, &pos)) continue;
      if (!pos) pos = g->funnel || g->grouping ? CH_LP_CTR : CH_LP_OUT_END;
      gboolean vert = x->horiz;
      double lo = vert ? d->plot.y : d->plot.x, hi = lo + (vert ? d->plot.h : d->plot.w);
      double a = CLAMP(p0, lo, hi), b = CLAMP(p1, lo, hi), sg = p1 < p0 || (p1 == p0 && vert) ? -1 : 1, at, al;
      if (pos == CH_LP_IN_END) { at = b - sg * 2; al = sg < 0 ? 0 : -1; }
      else if (pos == CH_LP_IN_BASE) { at = a + sg * 2; al = sg < 0 ? -1 : 0; }
      else if (pos == CH_LP_CTR) { at = (a + b) / 2; al = -.5; }
      else { at = b + sg * 2; al = sg < 0 ? -1 : 0; }
      if (vert) put_label(d, &l, mids[i], at, -.5, al);
      else put_label(d, &l, at, mids[i], al, -.5);
    }
    if (si == 0 && g->level && np > 1) {
      GdkRGBA gray = ch_line_gray(d->c);
      ChLine none = {0};
      cairo_new_path(d->cr);
      for (int i = 0; i + 1 < MIN(np, g->n_level); i++) {
        if (isnan(g->level[i])) continue;
        double ly = ch_axis_pos(y, g->level[i]), x0 = ch_cat_pos(x, s, i), x1 = ch_cat_pos(x, s, i + 1);
        cairo_move_to(d->cr, x0 + dirn * total / 2, ly);
        cairo_line_to(d->cr, x1 - dirn * total / 2, ly);
      }
      ch_stroke(d, &none, &gray, .75);
    }
    if (g->has_serlines && g->grouping) {
      GdkRGBA gray = ch_line_gray(d->c);
      cairo_new_path(d->cr);
      for (int i = 0; i + 1 < np; i++) {
        if (isnan(tops[i]) || isnan(tops[i + 1])) continue;
        double ax, ay, bx, by;
        to_xy(x, mids[i] + dirn * bw / 2, ch_axis_pos(y, tops[i]), &ax, &ay);
        to_xy(x, mids[i + 1] - dirn * bw / 2, ch_axis_pos(y, tops[i + 1]), &bx, &by);
        cairo_move_to(d->cr, ax, ay);
        cairo_line_to(d->cr, bx, by);
      }
      ch_stroke(d, &g->serlines, &gray, .75);
    }
    draw_errbars(d, &s->err[0], y, s->val, np, tops, mids);
    if (!g->grouping) draw_trends(d, g, s);
    cairo_restore(d->cr);
    g_free(tops);
    g_free(mids);
  }
}

static void curve(cairo_t *cr, const Pt *p, int n, int i) {
  const Pt *a = &p[i - 1], *b = &p[i], *z = i > 1 && p[i - 2].ok ? &p[i - 2] : a, *e = i + 1 < n && p[i + 1].ok ? &p[i + 1] : b;
  cairo_curve_to(cr, a->x + (b->x - z->x) / 6, a->y + (b->y - z->y) / 6, b->x - (e->x - a->x) / 6, b->y - (e->y - a->y) / 6, b->x, b->y);
}

static void draw_polyline(ChDraw *d, const ChGroup *g, const ChSer *s, const Pt *src, int n, gboolean closed) {
  Pt *p = g_memdup2(src, (n + 1) * sizeof *p);
  ChFill f;
  ChLine ln;
  GdkRGBA ac;
  ch_point_style(d->c, g, s, -1, &f, &ln, &ac);
  if (d->c->blanks == CH_BLANK_SPAN) {
    int k = 0;
    for (int i = 0; i < n; i++) if (p[i].ok) p[k++] = p[i];
    n = k;
  }
  gboolean own = FALSE;
  for (int i = 0; i < s->n_pts; i++) if (s->pts[i].sp.line.type || s->pts[i].sp.line.w > 0) own = TRUE;
  gboolean smooth = s->smooth == 1;
  cairo_new_path(d->cr);
  for (int i = 1; i < n; i++) {
    if (!p[i].ok || !p[i - 1].ok) continue;
    if (own || i == 1 || !p[i - 2].ok) cairo_move_to(d->cr, p[i - 1].x, p[i - 1].y);
    if (smooth) curve(d->cr, p, n, i);
    else cairo_line_to(d->cr, p[i].x, p[i].y);
    if (own) {
      ChLine pl;
      ch_point_style(d->c, g, s, p[i].i, &f, &pl, &ac);
      ch_stroke(d, &pl, &ac, 2.25);
    }
  }
  if (closed && n > 2 && p[0].ok && p[n - 1].ok) {
    cairo_move_to(d->cr, p[n - 1].x, p[n - 1].y);
    cairo_line_to(d->cr, p[0].x, p[0].y);
  }
  ch_stroke(d, &ln, &ac, 2.25);
  g_free(p);
}

static void draw_points(ChDraw *d, const ChGroup *g, const ChSer *s, const Pt *p, int n, ChLblPos def, gboolean check) {
  for (int i = 0; i < n; i++) {
    if (!p[i].ok || (check && !in_plot(d, p[i].x, p[i].y))) continue;
    ChMarker m;
    GdkRGBA ac;
    double r = 1;
    if (ch_marker_style(d->c, g, s, p[i].i, &m, &ac)) {
      ch_draw_marker(d, &m, &ac, p[i].x, p[i].y);
      r = m.size / 2;
    }
    ChLabel l;
    ChLblPos pos;
    if (make_label(d, g, s, p[i].i, NAN, &l, &pos)) put_around(d, &l, pos, def, p[i].x, p[i].y, r);
  }
}

static void draw_lines(ChDraw *d, const ChGroup *g) {
  const ChAxis *x = g->x, *y = g->y;
  int nmax = 0;
  for (int k = 0; k < g->n_ser; k++) nmax = MAX(nmax, ch_ser_points(g->ser[k]));
  cairo_save(d->cr);
  clip_plot(d, 1);
  GdkRGBA gray = ch_line_gray(d->c);
  if ((g->has_hilow || g->has_drop) && g->n_ser) {
    cairo_new_path(d->cr);
    for (int i = 0; i < nmax; i++) {
      double lo = INFINITY, hi = -INFINITY, c = ch_cat_pos(x, g->ser[0], i), ax, ay, bx, by;
      for (int k = 0; k < g->n_ser; k++) if (!isnan(ch_val(g->ser[k]->val, i))) { double v = ch_stack(g, k, i, NULL); lo = MIN(lo, v); hi = MAX(hi, v); }
      if (lo > hi || isnan(c)) continue;
      to_xy(x, c, ch_axis_pos(y, hi), &ax, &ay);
      to_xy(x, c, g->has_hilow ? ch_axis_pos(y, lo) : ch_axis_pos(y, ch_cross_value(x)), &bx, &by);
      cairo_move_to(d->cr, ax, ay);
      cairo_line_to(d->cr, bx, by);
    }
    ch_stroke(d, g->has_hilow ? &g->hilow : &g->drop, &gray, .75);
  }
  if (g->has_updown && g->n_ser > 1) {
    double w = ch_axis_slot(x) / (1 + g->updown_gap);
    const ChSer *a = g->ser[0], *b = g->ser[g->n_ser - 1];
    GdkRGBA up = d->c->lt1, down = d->c->tx.color;
    ch_tint(&down, .75, .25);
    for (int i = 0; i < nmax; i++) {
      double v0 = ch_val(a->val, i), v1 = ch_val(b->val, i), c = ch_cat_pos(x, a, i);
      if (isnan(v0) || isnan(v1) || isnan(c)) continue;
      double p0 = ch_axis_pos(y, v0), p1 = ch_axis_pos(y, v1);
      ChRect r = x->horiz ? (ChRect){c - w / 2, MIN(p0, p1), w, fabs(p1 - p0)} : (ChRect){MIN(p0, p1), c - w / 2, fabs(p1 - p0), w};
      const ChSp *sp = v1 >= v0 ? &g->up : &g->down;
      cairo_new_path(d->cr);
      cairo_rectangle(d->cr, r.x, r.y, r.w, r.h);
      ch_fill_path(d, &sp->fill, v1 >= v0 ? &up : &down, r);
      ch_stroke(d, &sp->line, &gray, .75);
    }
  }
  cairo_restore(d->cr);
  for (int k = 0; k < g->n_ser; k++) {
    const ChSer *s = g->ser[k];
    int n = ch_ser_points(s);
    Pt *p = g_new0(Pt, n + 1);
    double *vals = g_new(double, n + 1), *cs = g_new(double, n + 1);
    for (int i = 0; i < n; i++) {
      double v = ch_val(s->val, i), c = ch_cat_pos(x, s, i);
      vals[i] = cs[i] = NAN;
      p[i].i = i;
      if (isnan(v) && d->c->blanks == CH_BLANK_ZERO) v = 0;
      if (isnan(v) || isnan(c) || (y->log_base && v <= 0)) continue;
      if (g->grouping) v = ch_stack(g, k, i, NULL);
      vals[i] = v;
      cs[i] = c;
      to_xy(x, c, ch_axis_pos(y, v), &p[i].x, &p[i].y);
      p[i].ok = TRUE;
    }
    cairo_save(d->cr);
    clip_plot(d, 1.5);
    draw_errbars(d, &s->err[0], y, s->val, n, vals, cs);
    draw_polyline(d, g, s, p, n, FALSE);
    if (!g->grouping) draw_trends(d, g, s);
    cairo_restore(d->cr);
    draw_points(d, g, s, p, n, CH_LP_R, TRUE);
    g_free(p);
    g_free(vals);
    g_free(cs);
  }
}

static void draw_areas(ChDraw *d, const ChGroup *g) {
  const ChAxis *x = g->x, *y = g->y;
  cairo_t *cr = d->cr;
  cairo_save(cr);
  clip_plot(d, 0);
  for (int k = 0; k < g->n_ser; k++) {
    const ChSer *s = g->ser[k];
    int n = 0, all = ch_ser_points(s);
    double *c = g_new(double, all + 1), *t = g_new(double, all + 1), *b = g_new(double, all + 1);
    for (int i = 0; i < all; i++) {
      double v = ch_val(s->val, i), cp = ch_cat_pos(x, s, i), base = ch_cross_value(x);
      if (isnan(cp)) continue;
      if (g->grouping) v = ch_stack(g, k, i, &base);
      else if (isnan(v)) v = base;
      c[n] = cp;
      t[n] = ch_axis_pos(y, v);
      b[n++] = y->log_base && base <= 0 ? y->px0 : ch_axis_pos(y, base);
    }
    if (n) {
      double px, py;
      ChFill f;
      ChLine ln;
      GdkRGBA ac;
      ch_point_style(d->c, g, s, -1, &f, &ln, &ac);
      if (n == 1) { c[1] = c[0] + 1; t[1] = t[0]; b[1] = b[0]; n = 2; }
      cairo_new_path(cr);
      for (int i = 0; i < n; i++) { to_xy(x, c[i], t[i], &px, &py); cairo_line_to(cr, px, py); }
      for (int i = n - 1; i >= 0; i--) { to_xy(x, c[i], b[i], &px, &py); cairo_line_to(cr, px, py); }
      cairo_close_path(cr);
      ch_fill_path(d, &f, &ac, d->plot);
      if (ln.type == CH_FILL_SOLID) ch_stroke(d, &ln, NULL, .75);
      cairo_new_path(cr);
      for (int i = 0; i < all; i++) {
        ChLabel l;
        ChLblPos pos;
        double base = ch_cross_value(x), v = ch_val(s->val, i), cp = ch_cat_pos(x, s, i);
        if (isnan(v) || isnan(cp) || !make_label(d, g, s, i, NAN, &l, &pos)) continue;
        if (g->grouping) v = ch_stack(g, k, i, &base);
        to_xy(x, cp, (ch_axis_pos(y, v) + ch_axis_pos(y, base)) / 2, &px, &py);
        put_label(d, &l, px, py, -.5, -.5);
      }
    }
    g_free(c); g_free(t); g_free(b);
  }
  if (g->has_drop && g->n_ser) {
    GdkRGBA gray = ch_line_gray(d->c);
    cairo_new_path(cr);
    for (int i = 0; i < ch_ser_points(g->ser[0]); i++) {
      double hi = -INFINITY, c = ch_cat_pos(x, g->ser[0], i), ax, ay, bx, by;
      for (int k = 0; k < g->n_ser; k++) hi = MAX(hi, ch_stack(g, k, i, NULL));
      if (isnan(c) || !isfinite(hi)) continue;
      to_xy(x, c, ch_axis_pos(y, hi), &ax, &ay);
      to_xy(x, c, ch_axis_pos(y, ch_cross_value(x)), &bx, &by);
      cairo_move_to(cr, ax, ay);
      cairo_line_to(cr, bx, by);
    }
    ch_stroke(d, &g->drop, &gray, .75);
  }
  cairo_restore(cr);
}

static void draw_scatter(ChDraw *d, const ChGroup *g) {
  const ChAxis *x = g->x, *y = g->y;
  double smax = 0;
  for (int k = 0; g->type == CH_BUBBLE && k < g->n_ser; k++)
    for (int i = 0; i < ch_ser_points(g->ser[k]); i++) {
      double v = g->ser[k]->size ? ch_val(g->ser[k]->size, i) : 1;
      if (!isnan(v)) smax = MAX(smax, fabs(v));
    }
  for (int k = 0; k < g->n_ser; k++) {
    const ChSer *s = g->ser[k];
    int n = ch_ser_points(s);
    Pt *p = g_new0(Pt, n + 1);
    double *xv = g_new(double, n + 1), *yv = g_new(double, n + 1), *xp = g_new(double, n + 1), *yp = g_new(double, n + 1);
    for (int i = 0; i < n; i++) {
      double v = ch_val(s->val, i), u = s->cat && !isnan(ch_val(s->cat, i)) ? ch_val(s->cat, i) : s->cat && s->cat->num ? NAN : i + 1;
      xv[i] = yv[i] = xp[i] = yp[i] = NAN;
      p[i].i = i;
      if (isnan(v) || isnan(u) || (x->log_base && u <= 0) || (y->log_base && v <= 0)) continue;
      xv[i] = u;
      yv[i] = v;
      xp[i] = p[i].x = ch_axis_pos(x, u);
      yp[i] = p[i].y = ch_axis_pos(y, v);
      p[i].ok = TRUE;
    }
    cairo_save(d->cr);
    clip_plot(d, 1.5);
    for (int e = 0; e < 2; e++) {
      const ChErr *er = &s->err[e];
      if (er->present) draw_errbars(d, er, er->x_dir ? x : y, er->x_dir ? s->cat : s->val, n, er->x_dir ? xv : yv, er->x_dir ? yp : xp);
    }
    if (g->type == CH_SCATTER && g->scatter_line) draw_polyline(d, g, s, p, n, FALSE);
    draw_trends(d, g, s);
    if (g->type == CH_BUBBLE) {
      double full = MIN(d->plot.w, d->plot.h) * .125 * g->bubble_scale;
      for (int i = 0; i < n; i++) {
        double v = s->size ? ch_val(s->size, i) : 1;
        if (!p[i].ok || isnan(v) || v == 0 || (v < 0 && !g->bubble_neg) || smax <= 0) continue;
        double q = fabs(v) / smax, r = full * (g->size_width ? q : sqrt(q));
        ChFill f;
        ChLine ln;
        GdkRGBA ac;
        ch_point_style(d->c, g, s, i, &f, &ln, &ac);
        if (f.type == CH_FILL_AUTO) ac.alpha = .85;
        cairo_new_path(d->cr);
        cairo_arc(d->cr, p[i].x, p[i].y, r, 0, 2 * G_PI);
        ch_fill_path(d, &f, &ac, (ChRect){p[i].x - r, p[i].y - r, 2 * r, 2 * r});
        if (ln.type == CH_FILL_SOLID) ch_stroke(d, &ln, NULL, .75);
        cairo_new_path(d->cr);
        ChLabel l;
        ChLblPos pos;
        if (in_plot(d, p[i].x, p[i].y) && make_label(d, g, s, i, NAN, &l, &pos)) put_around(d, &l, pos, CH_LP_R, p[i].x, p[i].y, r);
      }
    }
    cairo_restore(d->cr);
    if (g->type == CH_SCATTER) draw_points(d, g, s, p, n, CH_LP_R, TRUE);
    g_free(p); g_free(xv); g_free(yv); g_free(xp); g_free(yp);
  }
}

void ch_draw_group(ChDraw *d, ChGroup *g) {
  switch (g->type) {
    case CH_BAR: draw_bars(d, g); break;
    case CH_LINE: draw_lines(d, g); break;
    case CH_AREA: draw_areas(d, g); break;
    case CH_SCATTER: case CH_BUBBLE: draw_scatter(d, g); break;
    case CH_BOX: ch_draw_box(d, g); break;
    default: break;
  }
}

static void label_box(ChDraw *d, const ChLabel *l, double *w, double *h) {
  GString *s = g_string_new(NULL);
  ChTx t = l->tx;
  for (int i = 0; i < l->rich.n; i++) {
    g_string_append(s, l->rich.runs[i].text);
    t.size = MAX(t.size, l->rich.runs[i].tx.size);
  }
  ch_text_size(d, s->str, &t, 0, w, h);
  double maxw = d->full.w * .4;
  if (*w > maxw) ch_text_size(d, s->str, &t, maxw, w, h);
  g_string_free(s, TRUE);
}

void ch_draw_pie(ChDraw *d, ChGroup *g, ChRect a) {
  gboolean ring = g->type == CH_DOUGHNUT;
  int rings = ring ? g->n_ser : MIN(g->n_ser, 1);
  if (!rings) return;
  double full = MIN(a.w, a.h) / 2, cx = a.x + a.w / 2, cy = a.y + a.h / 2, shrink_w = 0, shrink_h = 0, expl = 0;
  const ChSer *s0 = g->ser[0];
  double total = 0;
  for (int i = 0; i < ch_ser_points(s0); i++) if (!isnan(ch_val(s0->val, i))) total += fabs(ch_val(s0->val, i));
  for (int i = 0; i < s0->n_pts; i++) expl = MAX(expl, s0->pts[i].explosion);
  expl = MAX(expl, s0->explosion) / 100;
  if (!ring && total > 0 && !d->c->plot_layout.inner) {
    for (int i = 0; i < ch_ser_points(s0); i++) {
      ChLabel l;
      ChLblPos pos;
      double v = ch_val(s0->val, i), w, h;
      if (isnan(v) || !make_label(d, g, s0, i, fabs(v) / total, &l, &pos)) continue;
      label_box(d, &l, &w, &h);
      double half = fabs(v) / total * G_PI;
      gboolean fits = half > G_PI / 2 || 2 * full * .62 * sin(half) > hypot(w, h) * .95;
      if (pos == CH_LP_OUT_END || ((!pos || pos == CH_LP_BEST) && !fits)) { shrink_w = MAX(shrink_w, w + 6); shrink_h = MAX(shrink_h, h + 5); }
    }
  }
  double R = MAX(MIN(a.w / 2 - MIN(shrink_w, a.w * .3), a.h / 2 - MIN(shrink_h, a.h * .3)), full * .25) * .97 / (1 + expl);
  double hole = ring ? R * g->hole : 0, band = (R - hole) / rings;
  for (int k = 0; k < rings; k++) {
    const ChSer *s = g->ser[k];
    int n = ch_ser_points(s);
    total = 0;
    for (int i = 0; i < n; i++) if (!isnan(ch_val(s->val, i))) total += fabs(ch_val(s->val, i));
    if (total <= 0) continue;
    double ang = (g->first_angle - 90) * G_PI / 180, r0 = hole + band * k, r1 = r0 + band;
    for (int i = 0; i < n; i++) {
      double v = fabs(ch_val(s->val, i));
      if (isnan(v) || v == 0) continue;
      double sweep = v / total * 2 * G_PI, mid = ang + sweep / 2, ex = s->explosion;
      const ChPoint *pt = find_point(s, i);
      if (pt && pt->explosion >= 0) ex = pt->explosion;
      double ox = cx, oy = cy;
      if (ex > 0 && (!ring || k == rings - 1)) { ox += cos(mid) * R * ex / 100; oy += sin(mid) * R * ex / 100; }
      ChFill f;
      ChLine ln;
      GdkRGBA ac;
      ch_point_style(d->c, g, s, i, &f, &ln, &ac);
      cairo_new_path(d->cr);
      if (sweep > 2 * G_PI - 1e-6) {
        cairo_arc(d->cr, ox, oy, r1, 0, 2 * G_PI);
        if (r0 > 0) { cairo_new_sub_path(d->cr); cairo_arc_negative(d->cr, ox, oy, r0, 2 * G_PI, 0); }
      } else {
        if (r0 <= 0) cairo_move_to(d->cr, ox, oy);
        cairo_arc(d->cr, ox, oy, r1, ang, ang + sweep);
        if (r0 > 0) cairo_arc_negative(d->cr, ox, oy, r0, ang + sweep, ang);
        cairo_close_path(d->cr);
      }
      ch_fill_path(d, &f, &ac, (ChRect){ox - r1, oy - r1, 2 * r1, 2 * r1});
      ch_stroke(d, &ln, NULL, .75);
      ang += sweep;
      ChLabel l;
      ChLblPos pos;
      if (!make_label(d, g, s, i, v / total, &l, &pos)) continue;
      double w, h, rad;
      label_box(d, &l, &w, &h);
      double ext = fabs(cos(mid)) * w / 2 + fabs(sin(mid)) * h / 2;
      if (ring) rad = (r0 + r1) / 2;
      else {
        gboolean fits = sweep > G_PI || 2 * r1 * .62 * sin(sweep / 2) > hypot(w, h) * .95;
        if (!pos || pos == CH_LP_BEST) pos = fits ? CH_LP_IN_END : CH_LP_OUT_END;
        rad = pos == CH_LP_OUT_END ? r1 + ext + 4 : pos == CH_LP_CTR ? r1 * .6 : MAX(r1 - ext - 5, r1 * .45);
      }
      put_label(d, &l, ox + cos(mid) * rad, oy + sin(mid) * rad, -.5, -.5);
      ChLabel *last = &g_array_index(d->labels, ChLabel, d->labels->len - 1);
      last->lx = ox + cos(mid) * r1;
      last->ly = oy + sin(mid) * r1;
    }
  }
}

void ch_draw_radar(ChDraw *d, ChGroup **gs, int ng, ChRect a) {
  ChGroup *g0 = gs[0];
  ChAxis *x = g0->x, *y = g0->y;
  int n = CLAMP(x->ncat, 1, 1000);
  cairo_t *cr = d->cr;
  ChTx tx = ch_tx_merge(d->c->tx, &x->tx);
  double cx = a.x + a.w / 2, cy = a.y + a.h / 2, lw = 0, lh = 0;
  gboolean names = !x->deleted && x->lblpos != CH_TL_NONE;
  for (int i = 0; names && i < n; i++) {
    double w, h;
    ch_text_size(d, ch_cat_text(d, x->cats, i, NULL), &tx, a.w * .25, &w, &h);
    lw = MAX(lw, w);
    lh = MAX(lh, h);
  }
  double R = MAX(MIN(a.w / 2 - lw - 5, a.h / 2 - lh - 5), MIN(a.w, a.h) * .15);
  y->px0 = cy;
  y->px1 = cy - R;
  if (y->reversed) { y->px0 = cy - R; y->px1 = cy; }
  GdkRGBA gray = ch_line_gray(d->c), grid = gray;
  grid.alpha = .45;
  int nt = y->step > 0 ? MIN((int)floor((y->hi - y->lo) / y->step + 1e-6), 100) : 0;
#define SPOKE(i) (2 * G_PI * (i) / n - G_PI / 2)
  if (y->has_major_grid) {
    cairo_new_path(cr);
    for (int t = 1; t <= nt; t++) {
      double r = R * t * y->step / (y->hi - y->lo);
      for (int i = 0; i < n; i++) {
        if (i) cairo_line_to(cr, cx + cos(SPOKE(i)) * r, cy + sin(SPOKE(i)) * r);
        else cairo_move_to(cr, cx + cos(SPOKE(i)) * r, cy + sin(SPOKE(i)) * r);
      }
      cairo_close_path(cr);
    }
    ch_stroke(d, &y->major_grid, &grid, .75);
  }
  if (!y->deleted) {
    cairo_new_path(cr);
    for (int i = 0; i < n; i++) { cairo_move_to(cr, cx, cy); cairo_line_to(cr, cx + cos(SPOKE(i)) * R, cy + sin(SPOKE(i)) * R); }
    ch_stroke(d, &y->sp.line, &grid, .75);
  }
  for (int pass = 0; pass < 2; pass++)
    for (int q = 0; q < ng; q++) {
      const ChGroup *g = gs[q];
      if (g->filled == (pass == 1)) continue;
      for (int k = 0; k < g->n_ser; k++) {
        const ChSer *s = g->ser[k];
        int m = ch_ser_points(s);
        Pt *p = g_new0(Pt, n + 1);
        for (int i = 0; i < n; i++) {
          double v = i < m ? ch_val(s->val, i) : NAN;
          p[i].i = i;
          if (isnan(v)) { if (g->filled || d->c->blanks == CH_BLANK_ZERO) v = y->lo > 0 ? y->lo : 0; else continue; }
          double r = CLAMP(cy - ch_axis_pos(y, v), 0, R);
          p[i].x = cx + cos(SPOKE(i)) * r;
          p[i].y = cy + sin(SPOKE(i)) * r;
          p[i].ok = TRUE;
        }
        if (g->filled) {
          ChFill f;
          ChLine ln;
          GdkRGBA ac;
          ch_point_style(d->c, g, s, -1, &f, &ln, &ac);
          cairo_new_path(cr);
          for (int i = 0; i < n; i++) cairo_line_to(cr, p[i].x, p[i].y);
          cairo_close_path(cr);
          ch_fill_path(d, &f, &ac, (ChRect){cx - R, cy - R, 2 * R, 2 * R});
          if (ln.type == CH_FILL_SOLID) ch_stroke(d, &ln, NULL, .75);
          cairo_new_path(cr);
        } else draw_polyline(d, g, s, p, n, TRUE);
        draw_points(d, g, s, p, n, CH_LP_OUT_END, FALSE);
        g_free(p);
      }
    }
  for (int i = 0; names && i < n; i++) {
    double w, h, c = cos(SPOKE(i)), s = sin(SPOKE(i));
    const char *t = ch_cat_text(d, x->cats, i, NULL);
    PangoLayout *l = ch_text(d, t, &tx, 0);
    ch_text_size(d, t, &tx, a.w * .25, &w, &h);
    g_object_unref(l);
    l = ch_text(d, t, &tx, a.w * .25 + .5);
    double px = cx + c * (R + 4), py = cy + s * (R + 4);
    ch_show(d, l, &tx, px - w / 2 + (fabs(c) < .02 ? 0 : c > 0 ? w / 2 : -w / 2), py - h / 2 + s * h / 2);
    g_object_unref(l);
  }
  if (!y->deleted && y->lblpos != CH_TL_NONE) {
    ChTx vt = ch_tx_merge(d->c->tx, &y->tx);
    const char *fmt = y->fmt && !y->linked && g_ascii_strcasecmp(y->fmt, "general") ? y->fmt : y->auto_fmt ? y->auto_fmt : y->fmt;
    for (int t = 0; t <= nt; t++) {
      double v = y->lo + t * y->step, w, h;
      char *txt = ch_format(fabs(v) < y->step * 1e-9 ? 0 : v / y->unit, fmt, d->c->date1904);
      PangoLayout *l = ch_text(d, txt, &vt, 0);
      ch_text_size(d, txt, &vt, 0, &w, &h);
      ch_show(d, l, &vt, cx - w - 3, cy - R * t * y->step / (y->hi - y->lo) - h / 2);
      g_object_unref(l);
      g_free(txt);
    }
  }
#undef SPOKE
}

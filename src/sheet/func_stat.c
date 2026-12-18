#include "func.h"

static int cmp_d(const void *a, const void *b) {
  double p = *(const double *)a, q = *(const double *)b;
  return (p > q) - (p < q);
}
static void sort_nums(Nums *l) { if (l->n) qsort(l->v, l->n, sizeof(double), cmp_d); }

static double mean(const Nums *l) {
  long double s = 0;
  for (int i = 0; i < l->n; i++) s += l->v[i];
  return (double)(s / l->n);
}
static double moment(const Nums *l, int k) {
  double m = mean(l);
  long double s = 0;
  for (int i = 0; i < l->n; i++) { double d = l->v[i] - m; s += k == 1 ? fabs(d) : k == 2 ? d * d : k == 3 ? d * d * d : d * d * d * d; }
  return (double)s;
}

static V quantile(const Nums *l, double k, gboolean exc) {
  if (!l->n) return v_e(E_NUM);
  double p;
  if (exc) {
    p = k * (l->n + 1) - 1;
    if (!(k > 0 && k < 1) || p < -1e-12 || p > l->n - 1 + 1e-12) return v_e(E_NUM);
    p = CLAMP(p, 0, l->n - 1);
  } else {
    if (!(k >= 0 && k <= 1)) return v_e(E_NUM);
    p = k * (l->n - 1);
  }
  int i = (int)floor(p);
  double f = p - i;
  if (f < 1e-12 || i + 1 >= l->n) return v_n(l->v[i]);
  return v_n(l->v[i] + f * (l->v[i + 1] - l->v[i]));
}

static V mode_of(const Nums *l) {
  Nums s = {g_memdup2(l->v, l->n * sizeof(double)), l->n, l->n};
  sort_nums(&s);
  int best = 1;
  for (int i = 0, run = 0; i < s.n; i++) { run = i && s.v[i] == s.v[i - 1] ? run + 1 : 1; best = MAX(best, run); }
  V r = v_e(E_NA);
  for (int i = 0; i < l->n && best > 1 && r.t == SH_ERR; i++) {
    int lo = 0, hi = s.n;
    while (lo < hi) { int m = (lo + hi) / 2; if (s.v[m] < l->v[i]) lo = m + 1; else hi = m; }
    if (lo + best <= s.n && s.v[lo + best - 1] == l->v[i]) r = v_n(l->v[i]);
  }
  g_free(s.v);
  return r;
}

gboolean fx_agg(Ctx *x, int fn, Nums *l, double k, V *o) {
  int n = l->n;
  double r = 0;
  if (fn == 12 || fn >= 14) sort_nums(l);
  switch (fn) {
  case 1: *o = n ? v_n(mean(l)) : v_e(E_DIV0); break;
  case 2: *o = v_n(n); break;
  case 4: for (int i = 0; i < n; i++) if (!i || l->v[i] > r) r = l->v[i]; *o = v_n(r); break;
  case 5: for (int i = 0; i < n; i++) if (!i || l->v[i] < r) r = l->v[i]; *o = v_n(r); break;
  case 6: r = n ? 1 : 0; for (int i = 0; i < n; i++) r *= l->v[i]; *o = v_n(r); break;
  case 7: *o = n > 1 ? v_n(sqrt(moment(l, 2) / (n - 1))) : v_e(E_DIV0); break;
  case 8: *o = n ? v_n(sqrt(moment(l, 2) / n)) : v_e(E_DIV0); break;
  case 9: { long double s = 0; for (int i = 0; i < n; i++) s += l->v[i]; *o = v_n((double)s); } break;
  case 10: *o = n > 1 ? v_n(moment(l, 2) / (n - 1)) : v_e(E_DIV0); break;
  case 11: *o = n ? v_n(moment(l, 2) / n) : v_e(E_DIV0); break;
  case 12: *o = quantile(l, 0.5, FALSE); break;
  case 13: *o = mode_of(l); break;
  case 14: case 15: {
    double q = fn == 14 ? ceil(k) : trunc(k);
    *o = q >= 1 && q <= n ? v_n(l->v[fn == 14 ? n - (int)q : (int)q - 1]) : v_e(E_NUM);
    break;
  }
  case 16: *o = quantile(l, k, FALSE); break;
  case 17: *o = quantile(l, trunc(k) / 4, FALSE); break;
  case 18: *o = quantile(l, k, TRUE); break;
  case 19: *o = quantile(l, trunc(k) / 4, TRUE); break;
  default: *o = v_e(E_VALUE);
  }
  return o->t != SH_ERR;
}

#define AGG(name, code) FN(name) { Nums l = {0}; if (x_nums(x, n, a, &l, o)) fx_agg(x, code, &l, 0, o); }
AGG(f_average, 1) AGG(f_max, 4) AGG(f_min, 5) AGG(f_stdev, 7) AGG(f_stdevp, 8) AGG(f_var, 10) AGG(f_varp, 11)
AGG(f_median, 12) AGG(f_mode, 13)
#define AGGK(name, code) FN(name) { Nums l = {0}; NUM(1, k); if (x_nums(x, 1, a, &l, o)) fx_agg(x, code, &l, k, o); }
AGGK(f_large, 14) AGGK(f_small, 15) AGGK(f_percentile, 16) AGGK(f_quartile, 17) AGGK(f_percentile_exc, 18) AGGK(f_quartile_exc, 19)

typedef struct { Nums *l; const char *err; } NumsA;
static gboolean nums_a_each(Ctx *x, const V *v, int from, gpointer data) {
  NumsA *k = data;
  if (v->t == SH_ERR) { k->err = v->s; return FALSE; }
  if (v->t == SH_STR && from == FROM_ARG) {
    double d;
    if ((k->err = to_num(v, x->book->date1904, &d))) return FALSE;
    nums_add(x, k->l, d);
  } else nums_add(x, k->l, v->t == SH_STR || v->t == SH_EMPTY ? 0 : v->n);
  return TRUE;
}
static void agg_a(Ctx *x, int n, V *a, V *o, int code) {
  Nums l = {0};
  NumsA k = {&l, NULL};
  for (int i = 0; i < n && !k.err; i++) x_each(x, &a[i], nums_a_each, &k);
  if (k.err) RET(v_e(k.err));
  fx_agg(x, code, &l, 0, o);
}
FN(f_averagea) { agg_a(x, n, a, o, 1); }
FN(f_maxa) { agg_a(x, n, a, o, 4); }
FN(f_mina) { agg_a(x, n, a, o, 5); }
FN(f_stdeva) { agg_a(x, n, a, o, 7); }
FN(f_stdevpa) { agg_a(x, n, a, o, 8); }
FN(f_vara) { agg_a(x, n, a, o, 10); }
FN(f_varpa) { agg_a(x, n, a, o, 11); }

static gboolean count_each(Ctx *x, const V *v, int from, gpointer data) {
  double d;
  if (v->t == SH_NUM || (from == FROM_ARG && v->t != SH_ERR && !to_num(v, x->book->date1904, &d))) ++*(double *)data;
  return TRUE;
}
static gboolean counta_each(Ctx *x, const V *v, int from, gpointer data) { ++*(double *)data; return TRUE; }
static gboolean filled_each(Ctx *x, const V *v, int from, gpointer data) {
  if (v->t != SH_STR || *v->s) ++*(double *)data;
  return TRUE;
}
FN(f_count) { double c = 0; for (int i = 0; i < n; i++) { if (a[i].t == V_MISS) c++; x_each(x, &a[i], count_each, &c); } *o = v_n(c); }
FN(f_counta) { double c = 0; for (int i = 0; i < n; i++) { if (a[i].t == V_MISS) c++; x_each(x, &a[i], counta_each, &c); } *o = v_n(c); }
FN(f_countblank) {
  double c = 0;
  FAIL_IF(a[0].t != V_REF, a[0].t == SH_ERR ? a[0].s : E_VALUE);
  x_each(x, &a[0], filled_each, &c);
  *o = v_n(v_count(&a[0]) - c);
}

static void rank(Ctx *x, int n, V *a, V *o, gboolean avg) {
  NUM(0, v); OPT(2, asc, 0);
  Nums l = {0};
  FAIL_IF(a[1].t != V_REF, a[1].t == SH_ERR ? a[1].s : E_VALUE);
  if (!x_nums(x, 1, &a[1], &l, o)) return;
  int before = 0, same = 0;
  for (int i = 0; i < l.n; i++) { if (l.v[i] == v) same++; else if ((l.v[i] < v) == (asc != 0)) before++; }
  *o = same ? v_n(before + 1 + (avg ? (same - 1) / 2.0 : 0)) : v_e(E_NA);
}
FN(f_rank) { rank(x, n, a, o, FALSE); }
FN(f_rank_avg) { rank(x, n, a, o, TRUE); }

static void percentrank(Ctx *x, int n, V *a, V *o, gboolean exc) {
  Nums l = {0};
  NUM(1, v); OPT(2, sig, 3);
  if (!x_nums(x, 1, a, &l, o)) return;
  FAIL_IF(!l.n || sig < 1, E_NUM);
  sort_nums(&l);
  FAIL_IF(v < l.v[0] || v > l.v[l.n - 1], E_NA);
  int i = 0;
  while (i < l.n && l.v[i] < v) i++;
  double pos = l.v[i] == v ? i : i - 1 + (v - l.v[i - 1]) / (l.v[i] - l.v[i - 1]);
  double p = exc ? (pos + 1) / (l.n + 1) : l.n == 1 ? 1 : pos / (l.n - 1);
  *o = v_n(fx_round(p, (int)MIN(sig, 15), 2));
}
FN(f_percentrank) { percentrank(x, n, a, o, FALSE); }
FN(f_percentrank_exc) { percentrank(x, n, a, o, TRUE); }

FN(f_geomean) {
  Nums l = {0};
  if (!x_nums(x, n, a, &l, o)) return;
  double s = 0;
  for (int i = 0; i < l.n; i++) { FAIL_IF(l.v[i] <= 0, E_NUM); s += log(l.v[i]); }
  *o = l.n ? v_n(exp(s / l.n)) : v_e(E_NUM);
}
FN(f_harmean) {
  Nums l = {0};
  if (!x_nums(x, n, a, &l, o)) return;
  double s = 0;
  for (int i = 0; i < l.n; i++) { FAIL_IF(l.v[i] <= 0, E_NUM); s += 1 / l.v[i]; }
  *o = l.n ? v_n(l.n / s) : v_e(E_NUM);
}
FN(f_trimmean) {
  Nums l = {0};
  NUM(1, p);
  if (!x_nums(x, 1, a, &l, o)) return;
  FAIL_IF(p < 0 || p >= 1 || !l.n, E_NUM);
  sort_nums(&l);
  int cut = (int)floor(l.n * p / 2 + 1e-12);
  Nums m = {l.v + cut, l.n - 2 * cut, 0};
  *o = v_n(mean(&m));
}
FN(f_avedev) { Nums l = {0}; if (!x_nums(x, n, a, &l, o)) return; *o = l.n ? v_n(moment(&l, 1) / l.n) : v_e(E_NUM); }
FN(f_devsq) { Nums l = {0}; if (!x_nums(x, n, a, &l, o)) return; *o = l.n ? v_n(moment(&l, 2)) : v_e(E_NUM); }
static void skew(Ctx *x, int n, V *a, V *o, gboolean pop) {
  Nums l = {0};
  if (!x_nums(x, n, a, &l, o)) return;
  double m = l.n, s = l.n > 2 ? sqrt(moment(&l, 2) / (pop ? m : m - 1)) : 0;
  FAIL_IF(s == 0, E_DIV0);
  double t = moment(&l, 3) / (s * s * s);
  *o = v_n(pop ? t / m : t * m / ((m - 1) * (m - 2)));
}
FN(f_skew) { skew(x, n, a, o, FALSE); }
FN(f_skewp) { skew(x, n, a, o, TRUE); }
FN(f_kurt) {
  Nums l = {0};
  if (!x_nums(x, n, a, &l, o)) return;
  double m = l.n, v = l.n > 3 ? moment(&l, 2) / (m - 1) : 0;
  FAIL_IF(v == 0, E_DIV0);
  *o = v_n(moment(&l, 4) / (v * v) * m * (m + 1) / ((m - 1) * (m - 2) * (m - 3)) - 3 * (m - 1) * (m - 1) / ((m - 2) * (m - 3)));
}
FN(f_frequency) {
  Nums l = {0}, b = {0};
  if (!x_nums(x, 1, a, &l, o) || !x_nums(x, 1, a + 1, &b, o)) return;
  Arr *m = x_arr(x, b.n + 1, 1);
  for (int i = 0; i <= b.n; i++) m->v[i] = v_n(0);
  for (int i = 0; i < l.n; i++) {
    int best = b.n;
    for (int k = 0; k < b.n; k++) if (l.v[i] <= b.v[k] && (best == b.n || b.v[k] < b.v[best])) best = k;
    m->v[best].n++;
  }
  *o = v_arr(m);
}
FN(f_modemult) {
  Nums l = {0};
  if (!x_nums(x, n, a, &l, o)) return;
  int best = 1, cnt = 0;
  int *c = X_NEW(x, int, l.n);
  for (int i = 0; i < l.n; i++) {
    for (int k = 0; k < l.n; k++) if (l.v[k] == l.v[i]) { if (k < i) { c[i] = 0; break; } c[i]++; }
    best = MAX(best, c[i]);
  }
  FAIL_IF(best < 2, E_NA);
  Arr *m = x_arr(x, l.n, 1);
  for (int i = 0; i < l.n; i++) if (c[i] == best) m->v[cnt++] = v_n(l.v[i]);
  m->rows = cnt;
  *o = v_arr(m);
}
FN(f_standardize) { NUM(0, v); NUM(1, m); NUM(2, s); FAIL_IF(s <= 0, E_NUM); *o = v_n((v - m) / s); }

typedef struct { int n; double mx, my, sxx, syy, sxy; Nums p, q; } Pair;

static gboolean pair(Ctx *x, const V *u, const V *v, Pair *k, V *o) {
  memset(k, 0, sizeof *k);
  Arr *p = x_matrix(x, u, o), *q = p ? x_matrix(x, v, o) : NULL;
  if (!q) return FALSE;
  gsize cnt = (gsize)p->rows * p->cols;
  if (cnt != (gsize)q->rows * q->cols) { *o = v_e(E_NA); return FALSE; }
  for (gsize i = 0; i < cnt; i++) {
    if (p->v[i].t == SH_ERR) { *o = p->v[i]; return FALSE; }
    if (q->v[i].t == SH_ERR) { *o = q->v[i]; return FALSE; }
    if (p->v[i].t != SH_NUM || q->v[i].t != SH_NUM) continue;
    nums_add(x, &k->p, p->v[i].n);
    nums_add(x, &k->q, q->v[i].n);
  }
  k->n = k->p.n;
  if (!k->n) { *o = v_e(E_DIV0); return FALSE; }
  k->mx = mean(&k->p);
  k->my = mean(&k->q);
  for (int i = 0; i < k->n; i++) {
    double dx = k->p.v[i] - k->mx, dy = k->q.v[i] - k->my;
    k->sxx += dx * dx; k->syy += dy * dy; k->sxy += dx * dy;
  }
  return TRUE;
}
FN(f_correl) { Pair k; if (!pair(x, &a[0], &a[1], &k, o)) return; FAIL_IF(!k.sxx || !k.syy, E_DIV0); *o = v_n(k.sxy / sqrt(k.sxx * k.syy)); }
FN(f_rsq) { Pair k; if (!pair(x, &a[0], &a[1], &k, o)) return; FAIL_IF(!k.sxx || !k.syy, E_DIV0); *o = v_n(k.sxy * k.sxy / (k.sxx * k.syy)); }
FN(f_covar_p) { Pair k; if (pair(x, &a[0], &a[1], &k, o)) *o = v_n(k.sxy / k.n); }
FN(f_covar_s) { Pair k; if (!pair(x, &a[0], &a[1], &k, o)) return; FAIL_IF(k.n < 2, E_DIV0); *o = v_n(k.sxy / (k.n - 1)); }
FN(f_slope) { Pair k; if (!pair(x, &a[1], &a[0], &k, o)) return; FAIL_IF(!k.sxx, E_DIV0); *o = v_n(k.sxy / k.sxx); }
FN(f_intercept) { Pair k; if (!pair(x, &a[1], &a[0], &k, o)) return; FAIL_IF(!k.sxx, E_DIV0); *o = v_n(k.my - k.sxy / k.sxx * k.mx); }
FN(f_steyx) {
  Pair k;
  if (!pair(x, &a[1], &a[0], &k, o)) return;
  FAIL_IF(!k.sxx || k.n < 3, E_DIV0);
  *o = v_n(sqrt((k.syy - k.sxy * k.sxy / k.sxx) / (k.n - 2)));
}
FN(f_forecast) {
  NUM(0, v);
  Pair k;
  if (!pair(x, &a[2], &a[1], &k, o)) return;
  FAIL_IF(!k.sxx, E_DIV0);
  *o = v_n(k.my + k.sxy / k.sxx * (v - k.mx));
}

typedef struct { int n, k; gboolean vert; double *y, *X, b[33]; double *inv; } Fit;

static double *all_nums(Ctx *x, const V *v, Arr **m, V *o) {
  if (!(*m = x_matrix(x, v, o))) return NULL;
  gsize cnt = (gsize)(*m)->rows * (*m)->cols;
  double *d = X_NEW(x, double, cnt);
  for (gsize i = 0; i < cnt; i++) {
    if ((*m)->v[i].t != SH_NUM) { *o = v_e((*m)->v[i].t == SH_ERR ? (*m)->v[i].s : E_VALUE); return NULL; }
    d[i] = (*m)->v[i].n;
  }
  return d;
}

#define XV(m, d, vert, i, j) ((vert) ? (d)[(gsize)(i) * (m)->cols + (j)] : (d)[(gsize)(j) * (m)->cols + (i)])

static gboolean fit(Ctx *x, const V *yv, const V *xv, gboolean konst, gboolean logy, Fit *f, V *o) {
  Arr *ym, *xm = NULL;
  memset(f, 0, sizeof *f);
  f->y = all_nums(x, yv, &ym, o);
  if (!f->y) return FALSE;
  int n = f->n = ym->rows * ym->cols;
  f->vert = ym->cols == 1 || ym->rows != 1;
  f->k = 1;
  const double *xd = NULL;
  if (xv && xv->t != V_MISS) {
    if (!(xd = all_nums(x, xv, &xm, o))) return FALSE;
    if (xm->rows * xm->cols == n) { f->k = 1; }
    else if (ym->cols == 1 && xm->rows == n) f->k = xm->cols;
    else if (ym->rows == 1 && xm->cols == n) { f->k = xm->rows; f->vert = FALSE; }
    else { *o = v_e(E_REF); return FALSE; }
  }
  int k = f->k, w = k + 1;
  if (k > 32) { x->unsupported = TRUE; return FALSE; }
  if (logy) for (int i = 0; i < n; i++) { if (f->y[i] <= 0) { *o = v_e(E_NUM); return FALSE; } f->y[i] = log(f->y[i]); }
  f->X = X_NEW(x, double, (gsize)n * w);
  double mx[33] = {0};
  for (int i = 0; i < n; i++)
    for (int j = 0; j < k; j++) {
      f->X[i * w + j] = !xd ? i + 1 : k == 1 ? xd[i] : XV(xm, xd, f->vert, i, j);
      if (konst) mx[j] += f->X[i * w + j] / n;
    }
  double my = 0;
  if (konst) for (int i = 0; i < n; i++) my += f->y[i] / n;
  double *A = X_NEW(x, double, k * k), *I = X_NEW(x, double, k * k), v[33] = {0};
  for (int i = 0; i < n; i++)
    for (int p = 0; p < k; p++) {
      double xp = f->X[i * w + p] - mx[p];
      v[p] += xp * (f->y[i] - my);
      for (int q = 0; q < k; q++) A[p * k + q] += xp * (f->X[i * w + q] - mx[q]);
    }
  for (int p = 0; p < k; p++) I[p * k + p] = 1;
  for (int c = 0; c < k; c++) {
    int p = c;
    for (int r = c + 1; r < k; r++) if (fabs(A[r * k + c]) > fabs(A[p * k + c])) p = r;
    if (fabs(A[p * k + c]) < 1e-280) { if (k == 1) break; x->unsupported = TRUE; return FALSE; }
    for (int q = 0; q < k && p != c; q++) {
      double t = A[p * k + q]; A[p * k + q] = A[c * k + q]; A[c * k + q] = t;
      t = I[p * k + q]; I[p * k + q] = I[c * k + q]; I[c * k + q] = t;
    }
    double d = A[c * k + c];
    for (int q = 0; q < k; q++) { A[c * k + q] /= d; I[c * k + q] /= d; }
    for (int r = 0; r < k; r++) {
      double g = A[r * k + c];
      if (r == c || g == 0) continue;
      for (int q = 0; q < k; q++) { A[r * k + q] -= g * A[c * k + q]; I[r * k + q] -= g * I[c * k + q]; }
    }
  }
  f->b[k] = my;
  for (int p = 0; p < k; p++) {
    for (int q = 0; q < k; q++) f->b[p] += I[p * k + q] * v[q];
    f->b[k] -= f->b[p] * mx[p];
  }
  if (!konst) f->b[k] = 0;
  f->inv = X_NEW(x, double, k * k + k);
  memcpy(f->inv, I, k * k * sizeof(double));
  memcpy(f->inv + k * k, mx, k * sizeof(double));
  return TRUE;
}

static void trend(Ctx *x, int n, V *a, V *o, gboolean growth) {
  FLAG(3, konst, TRUE);
  Fit f;
  if (!fit(x, &a[0], n > 1 ? &a[1] : NULL, konst, growth, &f, o)) return;
  Arr *m = NULL, *out;
  const double *d = NULL;
  if (GIVEN(2)) {
    if (!(d = all_nums(x, &a[2], &m, o))) return;
  } else if (GIVEN(1)) d = all_nums(x, &a[1], &m, o);
  if (d && f.k > 1) {
    int cnt = f.vert ? m->rows : m->cols;
    FAIL_IF((f.vert ? m->cols : m->rows) != f.k, E_REF);
    out = x_arr(x, f.vert ? cnt : 1, f.vert ? 1 : cnt);
    for (int i = 0; i < cnt; i++) {
      double y = f.b[f.k];
      for (int j = 0; j < f.k; j++) y += f.b[j] * XV(m, d, f.vert, i, j);
      out->v[i] = v_n(growth ? exp(y) : y);
    }
  } else {
    if (d) out = x_arr(x, m->rows, m->cols);
    else out = x_arr(x, f.vert ? f.n : 1, f.vert ? 1 : f.n);
    for (int i = 0; i < out->rows * out->cols; i++) {
      double y = f.b[1] + f.b[0] * (d ? d[i] : i + 1);
      out->v[i] = v_n(growth ? exp(y) : y);
    }
  }
  *o = v_arr(out);
}
FN(f_trend) { trend(x, n, a, o, FALSE); }
FN(f_growth) { trend(x, n, a, o, TRUE); }

static void linest(Ctx *x, int n, V *a, V *o, gboolean growth) {
  FLAG(2, konst, TRUE); FLAG(3, stats, FALSE);
  Fit f;
  if (!fit(x, &a[0], n > 1 ? &a[1] : NULL, konst, growth, &f, o)) return;
  int k = f.k, w = k + 1;
  Arr *m = x_arr(x, stats ? 5 : 1, w);
  for (int j = 0; j <= k; j++) { double b = j < k ? f.b[k - 1 - j] : f.b[k]; m->v[j] = v_n(growth ? exp(b) : b); }
  if (stats) {
    double my = 0, sse = 0, sst = 0, df = f.n - k - (konst ? 1 : 0);
    if (konst) for (int i = 0; i < f.n; i++) my += f.y[i] / f.n;
    for (int i = 0; i < f.n; i++) {
      double e = f.y[i] - f.b[k];
      for (int j = 0; j < k; j++) e -= f.b[j] * f.X[i * w + j];
      sse += e * e;
      sst += (f.y[i] - my) * (f.y[i] - my);
    }
    double s2 = df > 0 ? sse / df : 0, q = konst ? 1.0 / f.n : 0;
    const double *mx = f.inv + k * k;
    for (int p = 0; p < k; p++) for (int r = 0; r < k; r++) q += mx[p] * mx[r] * f.inv[p * k + r];
    for (int j = 0; j <= k; j++) {
      int p = k - 1 - j;
      m->v[w + j] = j < k ? v_n(sqrt(s2 * f.inv[p * k + p])) : konst ? v_n(sqrt(s2 * q)) : v_e(E_NA);
      for (int r = 2; r < 5; r++) m->v[r * w + j] = v_e(E_NA);
    }
    m->v[2 * w] = v_n(sst ? 1 - sse / sst : 1);
    m->v[2 * w + 1] = v_n(sqrt(s2));
    m->v[3 * w] = s2 > 0 ? v_n((sst - sse) / k / s2) : v_e(E_NUM);
    m->v[3 * w + 1] = v_n(df);
    m->v[4 * w] = v_n(sst - sse);
    m->v[4 * w + 1] = v_n(sse);
  }
  *o = v_arr(m);
}
FN(f_linest) { linest(x, n, a, o, FALSE); }
FN(f_logest) { linest(x, n, a, o, TRUE); }

static double gamma_series(double a, double x) {
  double s = 1 / a, t = s;
  for (int n = 1; n < 100000; n++) { t *= x / (a + n); s += t; if (fabs(t) < fabs(s) * 1e-17) break; }
  return s * exp(-x + a * log(x) - lgamma(a));
}
static double gamma_fraction(double a, double x) {
  double tiny = 1e-300, b = x + 1 - a, c = 1 / tiny, d = 1 / b, h = d;
  for (int i = 1; i < 100000; i++) {
    double an = -i * (i - a);
    b += 2;
    d = an * d + b; if (fabs(d) < tiny) d = tiny;
    c = b + an / c; if (fabs(c) < tiny) c = tiny;
    d = 1 / d;
    double del = d * c;
    h *= del;
    if (fabs(del - 1) < 1e-16) break;
  }
  return exp(-x + a * log(x) - lgamma(a)) * h;
}
static double gamma_p(double a, double x) { return x <= 0 ? 0 : x < a + 1 ? gamma_series(a, x) : 1 - gamma_fraction(a, x); }
static double gamma_q(double a, double x) { return x <= 0 ? 1 : x < a + 1 ? 1 - gamma_series(a, x) : gamma_fraction(a, x); }

static double beta_fraction(double a, double b, double x) {
  double tiny = 1e-300, c = 1, d = 1 - (a + b) * x / (a + 1);
  if (fabs(d) < tiny) d = tiny;
  d = 1 / d;
  double h = d;
  for (int m = 1; m < 100000; m++) {
    double t = m * (b - m) * x / ((a + 2 * m - 1) * (a + 2 * m));
    d = 1 + t * d; if (fabs(d) < tiny) d = tiny;
    c = 1 + t / c; if (fabs(c) < tiny) c = tiny;
    d = 1 / d;
    h *= d * c;
    t = -(a + m) * (a + b + m) * x / ((a + 2 * m) * (a + 2 * m + 1));
    d = 1 + t * d; if (fabs(d) < tiny) d = tiny;
    c = 1 + t / c; if (fabs(c) < tiny) c = tiny;
    d = 1 / d;
    h *= d * c;
    if (fabs(d * c - 1) < 1e-16) break;
  }
  return h;
}
static double beta_i(double a, double b, double x, double y) {
  if (x <= 0) return 0;
  if (y <= 0) return 1;
  double f = exp(lgamma(a + b) - lgamma(a) - lgamma(b) + a * log(x) + b * log(y));
  return x < (a + 1) / (a + b + 2) ? f * beta_fraction(a, b, x) / a : 1 - f * beta_fraction(b, a, y) / b;
}

typedef double (*Cdf)(double v, const double *p, gboolean upper);
static double cdf_norm(double v, const double *p, gboolean up) { return erfc((up ? v : -v) / G_SQRT2) / 2; }
static double cdf_t(double v, const double *p, gboolean up) {
  double df = p[0], t = beta_i(df / 2, 0.5, df / (df + v * v), v * v / (df + v * v)) / 2;
  return (v > 0) == up ? t : 1 - t;
}
static double cdf_chi(double v, const double *p, gboolean up) { return up ? gamma_q(p[0] / 2, v / 2) : gamma_p(p[0] / 2, v / 2); }
static double cdf_f(double v, const double *p, gboolean up) {
  if (v <= 0) return up;
  double d = p[0] * v + p[1];
  return up ? beta_i(p[1] / 2, p[0] / 2, p[1] / d, p[0] * v / d) : beta_i(p[0] / 2, p[1] / 2, p[0] * v / d, p[1] / d);
}
static double cdf_gamma(double v, const double *p, gboolean up) { return up ? gamma_q(p[0], v / p[1]) : gamma_p(p[0], v / p[1]); }
static double cdf_beta(double v, const double *p, gboolean up) { return beta_i(p[0], p[1], v, 1 - v); }

static double invert(Cdf f, double prob, const double *p, gboolean up, double lo, double hi) {
  if (!isfinite(lo)) for (lo = -1; (f(lo, p, up) > prob) != up && lo > -1e300; lo *= 2) ;
  if (!isfinite(hi)) for (hi = 1; (f(hi, p, up) < prob) != up && hi < 1e300; hi *= 2) ;
  for (int i = 0; i < 2000; i++) {
    double m = (lo + hi) / 2;
    if (m == lo || m == hi || hi - lo <= fabs(m) * 1e-16) break;
    if ((f(m, p, up) < prob) != up) lo = m;
    else hi = m;
  }
  return (lo + hi) / 2;
}

static double norm_pdf(double z) { return exp(-z * z / 2) / sqrt(2 * G_PI); }
static double norm_inv(double p) { return p == 0.5 ? 0 : p < 0.5 ? -invert(cdf_norm, p, NULL, TRUE, 0, 40) : invert(cdf_norm, 1 - p, NULL, TRUE, 0, 40); }
static double t_pdf(double v, double df) {
  return exp(lgamma((df + 1) / 2) - lgamma(df / 2)) / sqrt(df * G_PI) * pow(1 + v * v / df, -(df + 1) / 2);
}
static double t_inv2(double p, double df) { return p >= 1 ? 0 : invert(cdf_t, p / 2, &df, TRUE, 0, INFINITY); }

static const double none[1];

FN(f_norm_dist) {
  NUM(0, v); NUM(1, m); NUM(2, s); FLAG(3, cum, TRUE);
  FAIL_IF(s <= 0, E_NUM);
  double z = (v - m) / s;
  *o = v_n(cum ? cdf_norm(z, none, FALSE) : norm_pdf(z) / s);
}
FN(f_norm_s_dist) { NUM(0, z); FLAG(1, cum, TRUE); *o = v_n(cum ? cdf_norm(z, none, FALSE) : norm_pdf(z)); }
FN(f_norm_inv) { NUM(0, p); NUM(1, m); NUM(2, s); FAIL_IF(p <= 0 || p >= 1 || s <= 0, E_NUM); *o = v_n(m + s * norm_inv(p)); }
FN(f_norm_s_inv) { NUM(0, p); FAIL_IF(p <= 0 || p >= 1, E_NUM); *o = v_n(norm_inv(p)); }
FN(f_phi) { NUM(0, z); *o = v_n(norm_pdf(z)); }
FN(f_gauss) { NUM(0, z); *o = v_n(erf(z / G_SQRT2) / 2); }
FN(f_erf) { NUM(0, v); if (GIVEN(1)) { NUM(1, w); RET(v_n(erf(w) - erf(v))); } *o = v_n(erf(v)); }
FN(f_erfc) { NUM(0, v); *o = v_n(erfc(v)); }
FN(f_fisher) { NUM(0, v); FAIL_IF(fabs(v) >= 1, E_NUM); *o = v_n(atanh(v)); }
FN(f_fisherinv) { NUM(0, v); *o = v_n(tanh(v)); }

#define DF(i, var) NUM(i, var); var = trunc(var); FAIL_IF(var < 1, E_NUM)
#define PROB(i, var) NUM(i, var); FAIL_IF(var < 0 || var > 1, E_NUM)
FN(f_t_dist) { NUM(0, v); DF(1, df); FLAG(2, cum, TRUE); *o = v_n(cum ? cdf_t(v, &df, FALSE) : t_pdf(v, df)); }
FN(f_t_dist_2t) { NUM(0, v); DF(1, df); FAIL_IF(v < 0, E_NUM); *o = v_n(v == 0 ? 1 : 2 * cdf_t(v, &df, TRUE)); }
FN(f_t_dist_rt) { NUM(0, v); DF(1, df); *o = v_n(cdf_t(v, &df, TRUE)); }
FN(f_tdist) {
  NUM(0, v); DF(1, df); NUM(2, tails);
  FAIL_IF(v < 0 || (trunc(tails) != 1 && trunc(tails) != 2), E_NUM);
  *o = v_n(v == 0 ? trunc(tails) / 2 : trunc(tails) * cdf_t(v, &df, TRUE));
}
FN(f_t_inv) { NUM(0, p); DF(1, df); FAIL_IF(p <= 0 || p >= 1, E_NUM); *o = v_n(p < 0.5 ? -t_inv2(2 * p, df) : t_inv2(2 * (1 - p), df)); }
FN(f_t_inv_2t) { NUM(0, p); DF(1, df); FAIL_IF(p <= 0 || p > 1, E_NUM); *o = v_n(t_inv2(p, df)); }

FN(f_chi_dist) {
  NUM(0, v); DF(1, df); FLAG(2, cum, TRUE);
  FAIL_IF(v < 0, E_NUM);
  if (cum) RET(v_n(cdf_chi(v, &df, FALSE)));
  if (v == 0) RET(df < 2 ? v_e(E_NUM) : v_n(df == 2 ? 0.5 : 0));
  *o = v_n(exp((df / 2 - 1) * log(v) - v / 2 - df / 2 * G_LN2 - lgamma(df / 2)));
}
FN(f_chi_dist_rt) { NUM(0, v); DF(1, df); FAIL_IF(v < 0, E_NUM); *o = v_n(cdf_chi(v, &df, TRUE)); }
FN(f_chi_inv) { PROB(0, p); DF(1, df); FAIL_IF(p >= 1, E_NUM); *o = v_n(p == 0 ? 0 : invert(cdf_chi, p, &df, FALSE, 0, INFINITY)); }
FN(f_chi_inv_rt) { PROB(0, p); DF(1, df); FAIL_IF(p == 0, E_NUM); *o = v_n(p == 1 ? 0 : invert(cdf_chi, p, &df, TRUE, 0, INFINITY)); }
FN(f_chi_test) {
  Arr *p = x_matrix(x, &a[0], o), *q = p ? x_matrix(x, &a[1], o) : NULL;
  if (!q) return;
  FAIL_IF(p->rows != q->rows || p->cols != q->cols || p->rows * p->cols < 2, E_NA);
  double s = 0, df = p->rows == 1 || p->cols == 1 ? p->rows * p->cols - 1 : (p->rows - 1.0) * (p->cols - 1);
  for (int i = 0; i < p->rows * p->cols; i++) {
    if (p->v[i].t == SH_ERR) RET(p->v[i]);
    if (q->v[i].t == SH_ERR) RET(q->v[i]);
    if (p->v[i].t != SH_NUM || q->v[i].t != SH_NUM) continue;
    FAIL_IF(q->v[i].n == 0, E_DIV0);
    s += (p->v[i].n - q->v[i].n) * (p->v[i].n - q->v[i].n) / q->v[i].n;
  }
  *o = v_n(cdf_chi(s, &df, TRUE));
}

FN(f_f_dist) {
  NUM(0, v); DF(1, d1); DF(2, d2); FLAG(3, cum, TRUE);
  FAIL_IF(v < 0, E_NUM);
  double p[2] = {d1, d2};
  if (cum) RET(v_n(cdf_f(v, p, FALSE)));
  if (v == 0) RET(d1 < 2 ? v_e(E_NUM) : v_n(d1 == 2 ? 1 : 0));
  *o = v_n(exp(lgamma((d1 + d2) / 2) - lgamma(d1 / 2) - lgamma(d2 / 2) + d1 / 2 * log(d1 / d2) + (d1 / 2 - 1) * log(v) -
               (d1 + d2) / 2 * log1p(d1 * v / d2)));
}
FN(f_f_dist_rt) { NUM(0, v); DF(1, d1); DF(2, d2); FAIL_IF(v < 0, E_NUM); double p[2] = {d1, d2}; *o = v_n(cdf_f(v, p, TRUE)); }
FN(f_f_inv) { PROB(0, q); DF(1, d1); DF(2, d2); FAIL_IF(q >= 1, E_NUM); double p[2] = {d1, d2}; *o = v_n(q == 0 ? 0 : invert(cdf_f, q, p, FALSE, 0, INFINITY)); }
FN(f_f_inv_rt) { PROB(0, q); DF(1, d1); DF(2, d2); FAIL_IF(q == 0, E_NUM); double p[2] = {d1, d2}; *o = v_n(q == 1 ? 0 : invert(cdf_f, q, p, TRUE, 0, INFINITY)); }
FN(f_f_test) {
  Nums p = {0}, q = {0};
  if (!x_nums(x, 1, &a[0], &p, o) || !x_nums(x, 1, &a[1], &q, o)) return;
  FAIL_IF(p.n < 2 || q.n < 2, E_DIV0);
  double u = moment(&p, 2) / (p.n - 1), v = moment(&q, 2) / (q.n - 1), d[2] = {p.n - 1, q.n - 1};
  FAIL_IF(!u || !v, E_DIV0);
  double t = cdf_f(u / v, d, TRUE);
  *o = v_n(2 * MIN(t, 1 - t));
}

static double lchoose(double n, double k) { return lgamma(n + 1) - lgamma(k + 1) - lgamma(n - k + 1); }
static double binom(double k, double n, double p) {
  if (p == 0) return k == 0;
  if (p == 1) return k == n;
  if (n <= 1000) {
    double r = 1, m = MIN(k, n - k);
    for (int i = 1; i <= m; i++) r *= (n - m + i) / i;
    r *= pow(p, k) * pow(1 - p, n - k);
    if (isfinite(r) && r > 1e-290) return r;
  }
  return exp(lchoose(n, k) + k * log(p) + (n - k) * log1p(-p));
}
static double binom_cdf(double k, double n, double p) {
  if (k >= n) return 1;
  if (k < 0) return 0;
  if (n > 1000) return beta_i(n - k, k + 1, 1 - p, p);
  double s = 0;
  for (int i = 0; i <= k; i++) s += binom(i, n, p);
  return MIN(s, 1);
}
FN(f_binom_dist) {
  NUM(0, k); NUM(1, t); NUM(2, p); FLAG(3, cum, FALSE);
  k = trunc(k); t = trunc(t);
  FAIL_IF(k < 0 || k > t || p < 0 || p > 1, E_NUM);
  *o = v_n(cum ? binom_cdf(k, t, p) : binom(k, t, p));
}
FN(f_binom_range) {
  NUM(0, t); NUM(1, p); NUM(2, k); OPT(3, k2, k);
  t = trunc(t); k = trunc(k); k2 = trunc(k2);
  FAIL_IF(t < 0 || p < 0 || p > 1 || k < 0 || k > t || k2 < k || k2 > t, E_NUM);
  if (k2 - k > 1e6) { x->unsupported = TRUE; return; }
  double s = 0;
  for (double i = k; i <= k2; i++) s += binom(i, t, p);
  *o = v_n(s);
}
FN(f_binom_inv) {
  NUM(0, t); NUM(1, p); NUM(2, alpha);
  t = trunc(t);
  FAIL_IF(t < 0 || p < 0 || p > 1 || alpha < 0 || alpha > 1, E_NUM);
  double lo = 0, hi = t;
  while (lo < hi) { double m = floor((lo + hi) / 2); if (binom_cdf(m, t, p) >= alpha) hi = m; else lo = m + 1; }
  *o = v_n(lo);
}
FN(f_negbinom) {
  NUM(0, f); NUM(1, s); NUM(2, p); FLAG(3, cum, FALSE);
  f = trunc(f); s = trunc(s);
  FAIL_IF(f < 0 || s < 1 || p <= 0 || p >= 1, E_NUM);
  *o = v_n(cum ? beta_i(s, f + 1, p, 1 - p) : exp(lchoose(f + s - 1, s - 1) + s * log(p) + f * log1p(-p)));
}
FN(f_hypgeom) {
  NUM(0, k); NUM(1, s); NUM(2, ks); NUM(3, N); FLAG(4, cum, FALSE);
  k = trunc(k); s = trunc(s); ks = trunc(ks); N = trunc(N);
  FAIL_IF(k < 0 || s <= 0 || s > N || ks <= 0 || ks > N || N <= 0 || k > MIN(s, ks) || (!cum && k < MAX(0, s - N + ks)), E_NUM);
  double r = 0;
  for (double i = cum ? MAX(0, s - N + ks) : k; i <= k; i++) r += exp(lchoose(ks, i) + lchoose(N - ks, s - i) - lchoose(N, s));
  *o = v_n(r);
}
FN(f_poisson) {
  NUM(0, k); NUM(1, m); FLAG(2, cum, FALSE);
  k = trunc(k);
  FAIL_IF(k < 0 || m < 0, E_NUM);
  if (cum) RET(v_n(gamma_q(k + 1, m)));
  *o = v_n(m == 0 ? k == 0 : exp(k * log(m) - m - lgamma(k + 1)));
}

FN(f_expon) { NUM(0, v); NUM(1, l); FLAG(2, cum, TRUE); FAIL_IF(v < 0 || l <= 0, E_NUM); *o = v_n(cum ? -expm1(-l * v) : l * exp(-l * v)); }
FN(f_weibull) {
  NUM(0, v); NUM(1, k); NUM(2, l); FLAG(3, cum, TRUE);
  FAIL_IF(v < 0 || k <= 0 || l <= 0, E_NUM);
  double t = pow(v / l, k);
  *o = v_n(cum ? -expm1(-t) : k / l * pow(v / l, k - 1) * exp(-t));
}
static void lognorm(Ctx *x, int n, V *a, V *o, gboolean cum) {
  NUM(0, v); NUM(1, m); NUM(2, s);
  FAIL_IF(v <= 0 || s <= 0, E_NUM);
  double z = (log(v) - m) / s;
  *o = v_n(cum ? cdf_norm(z, none, FALSE) : norm_pdf(z) / (s * v));
}
FN(f_lognorm_dist) { FLAG(3, cum, TRUE); lognorm(x, n, a, o, cum); }
FN(f_lognormdist) { lognorm(x, n, a, o, TRUE); }
FN(f_lognorm_inv) { NUM(0, p); NUM(1, m); NUM(2, s); FAIL_IF(p <= 0 || p >= 1 || s <= 0, E_NUM); *o = v_n(exp(m + s * norm_inv(p))); }
FN(f_gamma_dist) {
  NUM(0, v); NUM(1, al); NUM(2, be); FLAG(3, cum, TRUE);
  FAIL_IF(v < 0 || al <= 0 || be <= 0, E_NUM);
  double p[2] = {al, be};
  if (cum) RET(v_n(cdf_gamma(v, p, FALSE)));
  if (v == 0) RET(al < 1 ? v_e(E_NUM) : v_n(al == 1 ? 1 / be : 0));
  *o = v_n(exp((al - 1) * log(v) - v / be - al * log(be) - lgamma(al)));
}
FN(f_gamma_inv) {
  PROB(0, q); NUM(1, al); NUM(2, be);
  FAIL_IF(al <= 0 || be <= 0 || q >= 1, E_NUM);
  double p[2] = {al, be};
  *o = v_n(q == 0 ? 0 : invert(cdf_gamma, q, p, FALSE, 0, INFINITY));
}
FN(f_gamma) { NUM(0, v); FAIL_IF(v == 0 || (v < 0 && v == floor(v)), E_NUM); *o = v_n(tgamma(v)); }
FN(f_gammaln) { NUM(0, v); FAIL_IF(v <= 0, E_NUM); *o = v_n(lgamma(v)); }
static void beta_dist(Ctx *x, int n, V *a, V *o, gboolean cum, int k) {
  NUM(0, v); NUM(1, al); NUM(2, be); OPT(k, lo, 0); OPT(k + 1, hi, 1);
  FAIL_IF(al <= 0 || be <= 0 || v < lo || v > hi || lo == hi, E_NUM);
  double z = (v - lo) / (hi - lo);
  if (cum) RET(v_n(beta_i(al, be, z, (hi - v) / (hi - lo))));
  FAIL_IF((z == 0 && al < 1) || (z == 1 && be < 1), E_NUM);
  *o = v_n(exp(lgamma(al + be) - lgamma(al) - lgamma(be)) * pow(z, al - 1) * pow(1 - z, be - 1) / (hi - lo));
}
FN(f_beta_dist) { FLAG(3, cum, TRUE); beta_dist(x, n, a, o, cum, 4); }
FN(f_betadist) { beta_dist(x, n, a, o, TRUE, 3); }
FN(f_beta_inv) {
  PROB(0, q); NUM(1, al); NUM(2, be); OPT(3, lo, 0); OPT(4, hi, 1);
  FAIL_IF(al <= 0 || be <= 0 || q == 0 || lo >= hi, E_NUM);
  double p[2] = {al, be};
  *o = v_n(lo + (hi - lo) * invert(cdf_beta, q, p, FALSE, 0, 1));
}

FN(f_confidence) { NUM(0, al); NUM(1, s); NUM(2, k); k = trunc(k); FAIL_IF(al <= 0 || al >= 1 || s <= 0 || k < 1, E_NUM); *o = v_n(-norm_inv(al / 2) * s / sqrt(k)); }
FN(f_confidence_t) {
  NUM(0, al); NUM(1, s); NUM(2, k);
  k = trunc(k);
  FAIL_IF(al <= 0 || al >= 1 || s <= 0 || k < 1, E_NUM);
  FAIL_IF(k == 1, E_DIV0);
  *o = v_n(t_inv2(al, k - 1) * s / sqrt(k));
}
FN(f_t_test) {
  NUM(2, tails); NUM(3, type);
  tails = trunc(tails); type = trunc(type);
  FAIL_IF((tails != 1 && tails != 2) || type < 1 || type > 3, E_NUM);
  double t, df;
  if (type == 1) {
    Pair k;
    if (!pair(x, &a[0], &a[1], &k, o)) return;
    FAIL_IF(k.n < 2, E_DIV0);
    double v = (k.sxx + k.syy - 2 * k.sxy) / (k.n - 1);
    df = k.n - 1;
    FAIL_IF(v <= 0, E_DIV0);
    t = (k.mx - k.my) / sqrt(v / k.n);
  } else {
    Nums p = {0}, q = {0};
    if (!x_nums(x, 1, &a[0], &p, o) || !x_nums(x, 1, &a[1], &q, o)) return;
    FAIL_IF(p.n < 2 || q.n < 2, E_DIV0);
    double sp = moment(&p, 2), sq = moment(&q, 2), n1 = p.n, n2 = q.n, se;
    if (type == 2) { df = n1 + n2 - 2; se = (sp + sq) / df * (1 / n1 + 1 / n2); }
    else {
      double u = sp / (n1 - 1) / n1, v = sq / (n2 - 1) / n2;
      se = u + v;
      df = se * se / (u * u / (n1 - 1) + v * v / (n2 - 1));
    }
    FAIL_IF(se <= 0, E_DIV0);
    t = (mean(&p) - mean(&q)) / sqrt(se);
  }
  *o = v_n(tails * cdf_t(fabs(t), &df, TRUE));
}
FN(f_z_test) {
  Nums l = {0};
  NUM(1, mu);
  if (!x_nums(x, 1, a, &l, o)) return;
  FAIL_IF(!l.n, E_NA);
  OPT(2, s, l.n > 1 ? sqrt(moment(&l, 2) / (l.n - 1)) : 0);
  FAIL_IF(s <= 0, GIVEN(2) ? E_NUM : E_DIV0);
  *o = v_n(cdf_norm((mean(&l) - mu) / (s / sqrt(l.n)), none, TRUE));
}
FN(f_prob) {
  Arr *p = x_matrix(x, &a[0], o), *q = p ? x_matrix(x, &a[1], o) : NULL;
  if (!q) return;
  NUM(2, lo); OPT(3, hi, lo);
  FAIL_IF(p->rows * p->cols != q->rows * q->cols, E_NA);
  double s = 0, total = 0;
  for (int i = 0; i < p->rows * p->cols; i++) {
    if (p->v[i].t != SH_NUM || q->v[i].t != SH_NUM) continue;
    FAIL_IF(q->v[i].n <= 0 || q->v[i].n > 1, E_NUM);
    total += q->v[i].n;
    if (p->v[i].n >= lo && p->v[i].n <= hi) s += q->v[i].n;
  }
  FAIL_IF(fabs(total - 1) > 1e-9, E_NUM);
  *o = v_n(s);
}

#define R(name, fn, lo, hi) {name, fn, lo, hi, "r", 0}
#define RX(name, fn, lo, hi) {name, fn, lo, hi, "r", FX_XLFN}
#define RS(name, fn) {name, fn, 2, 2, "rs", 0}
#define RSX(name, fn) {name, fn, 2, 2, "rs", FX_XLFN}
#define A2(name, fn) {name, fn, 2, 2, "a", 0}
#define S(name, fn, lo, hi) {name, fn, lo, hi, "s", 0}
#define X(name, fn, lo, hi) {name, fn, lo, hi, "s", FX_XLFN}
const FnDef fx_stat[] = {
  R("AVERAGE", f_average, 1, 255), R("AVERAGEA", f_averagea, 1, 255), R("MAX", f_max, 1, 255), R("MAXA", f_maxa, 1, 255),
  R("MIN", f_min, 1, 255), R("MINA", f_mina, 1, 255), R("COUNT", f_count, 1, 255), R("COUNTA", f_counta, 1, 255),
  R("COUNTBLANK", f_countblank, 1, 1), R("MEDIAN", f_median, 1, 255), R("MODE", f_mode, 1, 255), RX("MODE.SNGL", f_mode, 1, 255),
  {"MODE.MULT", f_modemult, 1, 254, "r", FX_XLFN | FX_DYN},
  R("STDEV", f_stdev, 1, 255), RX("STDEV.S", f_stdev, 1, 255), R("STDEVP", f_stdevp, 1, 255), RX("STDEV.P", f_stdevp, 1, 255),
  R("STDEVA", f_stdeva, 1, 255), R("STDEVPA", f_stdevpa, 1, 255), R("VAR", f_var, 1, 255), RX("VAR.S", f_var, 1, 255),
  R("VARP", f_varp, 1, 255), RX("VAR.P", f_varp, 1, 255), R("VARA", f_vara, 1, 255), R("VARPA", f_varpa, 1, 255),
  RS("LARGE", f_large), RS("SMALL", f_small), RS("PERCENTILE", f_percentile), RSX("PERCENTILE.INC", f_percentile),
  RSX("PERCENTILE.EXC", f_percentile_exc), RS("QUARTILE", f_quartile), RSX("QUARTILE.INC", f_quartile),
  RSX("QUARTILE.EXC", f_quartile_exc), {"PERCENTRANK", f_percentrank, 2, 3, "rss", 0},
  {"PERCENTRANK.INC", f_percentrank, 2, 3, "rss", FX_XLFN}, {"PERCENTRANK.EXC", f_percentrank_exc, 2, 3, "rss", FX_XLFN},
  {"RANK", f_rank, 2, 3, "srs", 0}, {"RANK.EQ", f_rank, 2, 3, "srs", FX_XLFN}, {"RANK.AVG", f_rank_avg, 2, 3, "srs", FX_XLFN},
  R("GEOMEAN", f_geomean, 1, 255), R("HARMEAN", f_harmean, 1, 255), RS("TRIMMEAN", f_trimmean), R("AVEDEV", f_avedev, 1, 255),
  R("DEVSQ", f_devsq, 1, 255), R("SKEW", f_skew, 1, 255), RX("SKEW.P", f_skewp, 1, 255), R("KURT", f_kurt, 1, 255),
  {"FREQUENCY", f_frequency, 2, 2, "a", 0}, S("STANDARDIZE", f_standardize, 3, 3),
  A2("CORREL", f_correl), A2("PEARSON", f_correl), A2("RSQ", f_rsq), A2("COVAR", f_covar_p),
  {"COVARIANCE.P", f_covar_p, 2, 2, "a", FX_XLFN}, {"COVARIANCE.S", f_covar_s, 2, 2, "a", FX_XLFN},
  A2("SLOPE", f_slope), A2("INTERCEPT", f_intercept), A2("STEYX", f_steyx), {"FORECAST", f_forecast, 3, 3, "saa", 0},
  {"FORECAST.LINEAR", f_forecast, 3, 3, "saa", FX_XLFN}, {"TREND", f_trend, 1, 4, "aaas", 0}, {"GROWTH", f_growth, 1, 4, "aaas", 0},
  {"LINEST", f_linest, 1, 4, "aass", 0}, {"LOGEST", f_logest, 1, 4, "aass", 0},
  X("NORM.DIST", f_norm_dist, 4, 4), S("NORMDIST", f_norm_dist, 4, 4), X("NORM.S.DIST", f_norm_s_dist, 2, 2),
  S("NORMSDIST", f_norm_s_dist, 1, 1), X("NORM.INV", f_norm_inv, 3, 3), S("NORMINV", f_norm_inv, 3, 3),
  X("NORM.S.INV", f_norm_s_inv, 1, 1), S("NORMSINV", f_norm_s_inv, 1, 1), X("PHI", f_phi, 1, 1), X("GAUSS", f_gauss, 1, 1),
  S("ERF", f_erf, 1, 2), X("ERF.PRECISE", f_erf, 1, 1), S("ERFC", f_erfc, 1, 1), X("ERFC.PRECISE", f_erfc, 1, 1),
  S("FISHER", f_fisher, 1, 1), S("FISHERINV", f_fisherinv, 1, 1),
  X("T.DIST", f_t_dist, 3, 3), X("T.DIST.2T", f_t_dist_2t, 2, 2), X("T.DIST.RT", f_t_dist_rt, 2, 2), S("TDIST", f_tdist, 3, 3),
  X("T.INV", f_t_inv, 2, 2), X("T.INV.2T", f_t_inv_2t, 2, 2), S("TINV", f_t_inv_2t, 2, 2),
  X("CHISQ.DIST", f_chi_dist, 3, 3), X("CHISQ.DIST.RT", f_chi_dist_rt, 2, 2), S("CHIDIST", f_chi_dist_rt, 2, 2),
  X("CHISQ.INV", f_chi_inv, 2, 2), X("CHISQ.INV.RT", f_chi_inv_rt, 2, 2), S("CHIINV", f_chi_inv_rt, 2, 2),
  {"CHISQ.TEST", f_chi_test, 2, 2, "a", FX_XLFN}, A2("CHITEST", f_chi_test),
  X("F.DIST", f_f_dist, 4, 4), X("F.DIST.RT", f_f_dist_rt, 3, 3), S("FDIST", f_f_dist_rt, 3, 3), X("F.INV", f_f_inv, 3, 3),
  X("F.INV.RT", f_f_inv_rt, 3, 3), S("FINV", f_f_inv_rt, 3, 3), {"F.TEST", f_f_test, 2, 2, "a", FX_XLFN}, A2("FTEST", f_f_test),
  X("BINOM.DIST", f_binom_dist, 4, 4), S("BINOMDIST", f_binom_dist, 4, 4), X("BINOM.DIST.RANGE", f_binom_range, 3, 4),
  X("BINOM.INV", f_binom_inv, 3, 3), S("CRITBINOM", f_binom_inv, 3, 3), X("NEGBINOM.DIST", f_negbinom, 4, 4),
  S("NEGBINOMDIST", f_negbinom, 3, 3), X("HYPGEOM.DIST", f_hypgeom, 5, 5), S("HYPGEOMDIST", f_hypgeom, 4, 4),
  X("POISSON.DIST", f_poisson, 3, 3), S("POISSON", f_poisson, 3, 3), X("EXPON.DIST", f_expon, 3, 3), S("EXPONDIST", f_expon, 3, 3),
  X("WEIBULL.DIST", f_weibull, 4, 4), S("WEIBULL", f_weibull, 4, 4), X("LOGNORM.DIST", f_lognorm_dist, 4, 4),
  S("LOGNORMDIST", f_lognormdist, 3, 3), X("LOGNORM.INV", f_lognorm_inv, 3, 3), S("LOGINV", f_lognorm_inv, 3, 3),
  X("GAMMA.DIST", f_gamma_dist, 4, 4), S("GAMMADIST", f_gamma_dist, 4, 4), X("GAMMA.INV", f_gamma_inv, 3, 3),
  S("GAMMAINV", f_gamma_inv, 3, 3), X("GAMMA", f_gamma, 1, 1), S("GAMMALN", f_gammaln, 1, 1), X("GAMMALN.PRECISE", f_gammaln, 1, 1),
  X("BETA.DIST", f_beta_dist, 4, 6), S("BETADIST", f_betadist, 3, 5), X("BETA.INV", f_beta_inv, 3, 5), S("BETAINV", f_beta_inv, 3, 5),
  S("CONFIDENCE", f_confidence, 3, 3), X("CONFIDENCE.NORM", f_confidence, 3, 3), X("CONFIDENCE.T", f_confidence_t, 3, 3),
  {"T.TEST", f_t_test, 4, 4, "aass", FX_XLFN}, {"TTEST", f_t_test, 4, 4, "aass", 0}, {"Z.TEST", f_z_test, 2, 3, "rss", FX_XLFN},
  {"ZTEST", f_z_test, 2, 3, "rss", 0}, {"PROB", f_prob, 3, 4, "aass", 0},
  {NULL}};

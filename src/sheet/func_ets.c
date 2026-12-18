#include "func.h"

typedef struct {
  double t0, step;
  double *y; int n, m;
  double al, be, ga;
  double level, trend, *season;
  double sse;
  double *s;
} Ets;

static double run(Ets *e, double al, double be, double ga, gboolean keep) {
  int m = e->m, n = e->n;
  double *y = e->y, *s = e->s, l, b, sse = 0;
  if (m > 1) {
    double a1 = 0, a2 = 0;
    for (int i = 0; i < m; i++) { a1 += y[i]; a2 += y[i + m]; }
    a1 /= m; a2 /= m;
    b = (a2 - a1) / m;
    l = a1 - b * (m + 1) / 2;
    for (int i = 0; i < m; i++) s[i] = ((y[i] - (l + b * (i + 1))) + (y[i + m] - (l + b * (i + 1 + m)))) / 2;
  } else { l = y[0]; b = n > 1 ? y[1] - y[0] : 0; l -= b; s[0] = 0; }
  for (int i = 0; i < n; i++) {
    double f = l + b + (m > 1 ? s[i % m] : 0), err = y[i] - f, old = l;
    sse += err * err;
    l = al * (y[i] - (m > 1 ? s[i % m] : 0)) + (1 - al) * (l + b);
    b = be * (l - old) + (1 - be) * b;
    if (m > 1) s[i % m] = ga * (y[i] - l) + (1 - ga) * s[i % m];
  }
  if (keep) {
    e->level = l; e->trend = b; e->sse = sse; e->al = al; e->be = be; e->ga = ga;
    for (int i = 0; i < m; i++) e->season[i] = s[(n + i) % m];
  }
  return isfinite(sse) ? sse : INFINITY;
}

static void fit(Ets *e) {
  double p[3] = {0.5, 0.1, 0.1}, best = INFINITY;
  int k = e->m > 1 ? 3 : 2;
  for (int i = 0; i < 5; i++) for (int j = 0; j < 5; j++) for (int g = 0; g < (k == 3 ? 5 : 1); g++) {
    double q[3] = {0.001 + i * 0.249, 0.001 + j * 0.249, 0.001 + g * 0.249}, v = run(e, q[0], q[1], q[2], FALSE);
    if (v < best) { best = v; memcpy(p, q, sizeof p); }
  }
  for (double d = 0.12; d > 1e-5;) {
    gboolean better = FALSE;
    for (int i = 0; i < k; i++)
      for (int sg = -1; sg <= 1; sg += 2) {
        double q[3] = {p[0], p[1], p[2]};
        q[i] = CLAMP(q[i] + sg * d, 0, 1);
        double v = run(e, q[0], q[1], q[2], FALSE);
        if (v < best * (1 - 1e-12)) { best = v; memcpy(p, q, sizeof p); better = TRUE; }
      }
    if (!better) d /= 2;
  }
  run(e, p[0], p[1], p[2], TRUE);
}

static double forecast(const Ets *e, double h) {
  int k = (int)floor(h);
  double f = h - k, a[2];
  for (int i = 0; i < 2; i++) a[i] = e->level + e->trend * (k + i) + (e->m > 1 && k + i > 0 ? e->season[(k + i - 1) % e->m] : 0);
  return f ? a[0] + f * (a[1] - a[0]) : a[0];
}

static int detect(const double *y, int n) {
  if (n < 6) return 1;
  double mx = (n - 1) / 2.0, my = 0, sxy = 0, sxx = 0, v0 = 0;
  for (int i = 0; i < n; i++) my += y[i] / n;
  for (int i = 0; i < n; i++) { sxy += (i - mx) * (y[i] - my); sxx += (i - mx) * (i - mx); }
  double b = sxy / sxx, *d = g_new(double, n), best = 0.4;
  for (int i = 0; i < n; i++) { d[i] = y[i] - my - b * (i - mx); v0 += d[i] * d[i]; }
  int m = 1;
  for (int k = 2; k <= n / 2 && k <= 8760 && v0 > 1e-12 * n; k++) {
    double c = 0;
    for (int i = k; i < n; i++) c += d[i] * d[i - k];
    c = c / v0 * n / (n - k);
    if (c > best * 1.05) { best = c; m = k; }
  }
  g_free(d);
  return m;
}

typedef struct { double t, y; } Pt;
static int cmp_pt(const void *a, const void *b) { double p = ((const Pt *)a)->t, q = ((const Pt *)b)->t; return (p > q) - (p < q); }

static gboolean prepare(Ctx *x, int n, V *a, Ets *e, V *o) {
  Arr *v = x_matrix(x, &a[0], o), *t = v ? x_matrix(x, &a[1], o) : NULL;
  if (!t || x->abort) return FALSE;
  int cnt = v->rows * v->cols, k = 0;
#define BAD(c, err) do { if (c) { *o = v_e(err); return FALSE; } } while (0)
  BAD(cnt != t->rows * t->cols || cnt < 2, E_NA);
  Pt *p = X_NEW(x, Pt, cnt);
  for (int i = 0; i < cnt; i++) {
    if (!fx_num(x, &t->v[i], &p[k].t, o)) return FALSE;
    if (v->v[i].t == SH_ERR) { *o = v->v[i]; return FALSE; }
    if (v->v[i].t != SH_NUM) continue;
    p[k++].y = v->v[i].n;
  }
  double season = 1, fill = 1, agg = 1;
  if (GIVEN(2) && !fx_num(x, &a[2], &season, o)) return FALSE;
  if (GIVEN(3) && !fx_num(x, &a[3], &fill, o)) return FALSE;
  if (GIVEN(4) && !fx_num(x, &a[4], &agg, o)) return FALSE;
  BAD(season < 0 || season > 8760 || season != floor(season) || (fill != 0 && fill != 1) || agg < 1 || agg > 7, E_NUM);
  BAD(k < 2, E_NUM);
  qsort(p, k, sizeof *p, cmp_pt);
  static const int code[] = {0, 1, 3, 2, 12, 5, 4, 9};
  int w = 0;
  for (int i = 0, j; i < k; i = j) {
    Nums l = {0};
    for (j = i; j < k && p[j].t == p[i].t; j++) nums_add(x, &l, p[j].y);
    V r = v_n(l.v[0]);
    if (l.n > 1) fx_agg(x, agg == 2 || agg == 3 ? 2 : agg == 4 ? 4 : code[(int)agg], &l, 0, &r);
    p[w++] = (Pt){p[i].t, r.t == SH_NUM ? r.n : 0};
  }
  k = w;
  BAD(k < 2, E_NUM);
  double step = INFINITY;
  for (int i = 1; i < k; i++) step = MIN(step, p[i].t - p[i - 1].t);
  double steps = (p[k - 1].t - p[0].t) / step;
  gboolean monthly = step >= 28 && step <= 31;
  if (monthly) steps = fx_round((p[k - 1].t - p[0].t) / 30.4375, 0, 0);
  BAD(steps > 1e5 || steps < 1, E_NUM);
  e->n = (int)fx_round(steps, 0, 0) + 1;
  e->t0 = p[0].t;
  e->step = monthly ? (p[k - 1].t - p[0].t) / steps : step;
  e->y = X_NEW(x, double, e->n);
  gboolean *has = X_NEW(x, gboolean, e->n);
  int got = 0;
  for (int i = 0; i < k; i++) {
    double at = (p[i].t - e->t0) / e->step, r = fx_round(at, 0, 0);
    BAD(!monthly && fabs(at - r) > 0.01, E_NUM);
    int q = CLAMP((int)r, 0, e->n - 1);
    if (!has[q]) got++;
    has[q] = TRUE;
    e->y[q] = p[i].y;
  }
  BAD(got < e->n * 0.7 && !monthly, E_NUM);
  for (int i = 0; i < e->n; i++) {
    if (has[i] || fill == 0) continue;
    int l = i - 1, r = i + 1;
    while (r < e->n && !has[r]) r++;
    e->y[i] = l < 0 ? e->y[r] : r >= e->n ? e->y[l] : e->y[l] + (e->y[r] - e->y[l]) / (r - l);
    has[i] = TRUE;
  }
  e->m = season == 1 && GIVEN(2) ? 1 : season > 1 ? (int)season : detect(e->y, e->n);
  if (e->n < 2 * e->m) { BAD(season > 1, E_NUM); e->m = 1; }
  e->season = X_NEW(x, double, e->m);
  e->s = X_NEW(x, double, e->m);
  return TRUE;
#undef BAD
}

static double sigma(const Ets *e, double h) {
  double v = e->sse / MAX(1, e->n - (e->m > 1 ? 3 : 2)), c = 1;
  for (int j = 1; j < (int)ceil(h); j++) { double k = e->al + e->al * e->be * j + (e->m > 1 && j % e->m == 0 ? e->ga * (1 - e->al) : 0); c += k * k; }
  return sqrt(v * c);
}

FN(f_ets) {
  NUM(0, t);
  Ets e = {0};
  if (!prepare(x, n - 1, a + 1, &e, o)) return;
  double h = (t - e.t0) / e.step - (e.n - 1);
  FAIL_IF(h < 0 || h > 1e6, E_NUM);
  fit(&e);
  *o = v_n(forecast(&e, h));
}
FN(f_ets_confint) {
  NUM(0, t); OPT(3, lvl, 0.95);
  FAIL_IF(lvl <= 0 || lvl >= 1, E_NUM);
  V b[5] = {a[1], a[2], {.t = V_MISS}, {.t = V_MISS}, {.t = V_MISS}};
  for (int i = 4; i < n; i++) b[i - 2] = a[i];
  Ets e = {0};
  if (!prepare(x, 5, b, &e, o)) return;
  double h = (t - e.t0) / e.step - (e.n - 1);
  FAIL_IF(h < 0 || h > 1e5, E_NUM);
  fit(&e);
  V p = v_n((1 + lvl) / 2), z = {0};
  fx_find("NORM.S.INV")->fn(x, 1, &p, &z);
  *o = v_n(z.n * sigma(&e, h));
}
FN(f_ets_seasonality) {
  V b[5] = {a[0], a[1], {.t = V_MISS}, {.t = V_MISS}, {.t = V_MISS}};
  for (int i = 2; i < n; i++) b[i + 1] = a[i];
  Ets e = {0};
  if (prepare(x, 5, b, &e, o)) *o = v_n(e.m > 1 ? e.m : 0);
}
FN(f_ets_stat) {
  NUM(2, what);
  FAIL_IF(what < 1 || what > 8, E_NUM);
  V b[5] = {a[0], a[1], {.t = V_MISS}, {.t = V_MISS}, {.t = V_MISS}};
  for (int i = 3; i < n; i++) b[i - 1] = a[i];
  Ets e = {0};
  if (!prepare(x, 5, b, &e, o)) return;
  fit(&e);
  double abs_e = 0, smape = 0, naive = 0;
  int m = e.m;
  Ets k = e;
  for (int i = 1; i < e.n; i++) naive += fabs(e.y[i] - e.y[i - 1]) / (e.n - 1);
  double *y = e.y;
  for (int i = 0; i < e.n; i++) {
    k.n = i;
    double f;
    if (i < 2 * m) continue;
    run(&k, e.al, e.be, e.ga, TRUE);
    f = forecast(&k, 1);
    abs_e += fabs(y[i] - f);
    if (fabs(y[i]) + fabs(f) > 0) smape += 2 * fabs(y[i] - f) / (fabs(y[i]) + fabs(f));
    if (e.n > 3000 && i > 3000) break;
  }
  int cnt = MAX(1, MIN(e.n, 3001) - 2 * m);
  double mae = abs_e / cnt;
  double v[] = {e.al, e.be, e.m > 1 ? e.ga : 0, naive > 0 ? mae / naive : 0, smape / cnt, mae, sqrt(e.sse / e.n), e.step};
  *o = v_n(v[(int)what - 1]);
}

const FnDef fx_ets[] = {
  {"FORECAST.ETS", f_ets, 3, 6, "saasss", FX_XLFN}, {"FORECAST.ETS.CONFINT", f_ets_confint, 3, 7, "saassss", FX_XLFN},
  {"FORECAST.ETS.SEASONALITY", f_ets_seasonality, 2, 4, "aass", FX_XLFN}, {"FORECAST.ETS.STAT", f_ets_stat, 3, 6, "aassss", FX_XLFN}, {NULL}};

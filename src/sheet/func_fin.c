#include "func.h"

static double f_fv(double rate, double nper, double pmt, double pv, int type) {
  if (rate == 0) return -(pv + pmt * nper);
  double q = pow(1 + rate, nper);
  return -(pv * q + pmt * (1 + rate * type) * (q - 1) / rate);
}
static double f_pmt(double rate, double nper, double pv, double fv, int type) {
  if (rate == 0) return -(pv + fv) / nper;
  double q = pow(1 + rate, nper);
  return -(pv * q + fv) * rate / ((q - 1) * (1 + rate * type));
}
static double f_ipmt(double rate, double per, double nper, double pv, double fv, int type) {
  double pmt = f_pmt(rate, nper, pv, fv, type);
  if (type && per == 1) return 0;
  double before = f_fv(rate, per - 1 - type, pmt, pv, type);
  if (type) return (before - pmt) * rate;
  return before * rate;
}

FN(fn_pmt) {
  NUM(0, r); NUM(1, k); NUM(2, pv); OPT(3, fv, 0); OPT(4, t, 0);
  FAIL_IF(k == 0, E_NUM);
  *o = v_n(f_pmt(r, k, pv, fv, t != 0));
}
static void part(Ctx *x, int n, V *a, V *o, gboolean principal) {
  NUM(0, r); NUM(1, per); NUM(2, k); NUM(3, pv); OPT(4, fv, 0); OPT(5, t, 0);
  FAIL_IF(per < 1 || per >= k + 1 || k <= 0, E_NUM);
  double i = f_ipmt(r, per, k, pv, fv, t != 0);
  *o = v_n(principal ? f_pmt(r, k, pv, fv, t != 0) - i : i);
}
FN(fn_ipmt) { part(x, n, a, o, FALSE); }
FN(fn_ppmt) { part(x, n, a, o, TRUE); }
FN(fn_pv) {
  NUM(0, r); NUM(1, k); NUM(2, pmt); OPT(3, fv, 0); OPT(4, t, 0);
  if (r == 0) RET(v_n(-(fv + pmt * k)));
  double q = pow(1 + r, k);
  *o = v_n(-(fv + pmt * (1 + r * (t != 0)) * (q - 1) / r) / q);
}
FN(fn_fv) { NUM(0, r); NUM(1, k); NUM(2, pmt); OPT(3, pv, 0); OPT(4, t, 0); *o = v_n(f_fv(r, k, pmt, pv, t != 0)); }
FN(fn_nper) {
  NUM(0, r); NUM(1, pmt); NUM(2, pv); OPT(3, fv, 0); OPT(4, t, 0);
  if (r == 0) { FAIL_IF(pmt == 0, E_NUM); RET(v_n(-(pv + fv) / pmt)); }
  double z = pmt * (1 + r * (t != 0)) / r, q = (z - fv) / (z + pv);
  FAIL_IF(!(q > 0) || r <= -1, E_NUM);
  *o = v_n(log(q) / log1p(r));
}

typedef double (*Func)(double r, gconstpointer p);

static gboolean solve(Func f, gconstpointer p, double guess, double *out) {
  double r = guess;
  for (int i = 0; i < 60; i++) {
    double y = f(r, p), h = MAX(fabs(r), 1e-3) * 1e-6, d = (f(r + h, p) - f(r - h, p)) / (2 * h);
    if (!isfinite(y) || !isfinite(d) || d == 0) break;
    double s = r - y / d;
    if (s <= -1) s = (r - 1) / 2;
    if (fabs(s - r) < 1e-13 * MAX(1, fabs(s))) { *out = s; return TRUE; }
    r = s;
  }
  static const double grid[] = {-0.9999, -0.99, -0.9, -0.8, -0.65, -0.5, -0.35, -0.2, -0.1, -0.05, -0.02, 0, 0.02, 0.05, 0.1,
                                0.2, 0.35, 0.5, 0.75, 1, 1.5, 2, 3, 5, 10, 30, 100, 1000, 1e5};
  double lo = 0, hi = 0, best = INFINITY;
  for (guint i = 0; i + 1 < G_N_ELEMENTS(grid); i++) {
    double u = f(grid[i], p), v = f(grid[i + 1], p), dist = fabs((grid[i] + grid[i + 1]) / 2 - guess);
    if (isfinite(u) && isfinite(v) && (u <= 0) != (v <= 0) && dist < best) { best = dist; lo = grid[i]; hi = grid[i + 1]; }
  }
  if (!isfinite(best)) return FALSE;
  gboolean neg = f(lo, p) <= 0;
  for (int i = 0; i < 200; i++) {
    double mid = (lo + hi) / 2;
    if ((f(mid, p) <= 0) == neg) lo = mid;
    else hi = mid;
  }
  *out = (lo + hi) / 2;
  return TRUE;
}

typedef struct { double nper, pmt, pv, fv; int type; } RateP;
static double rate_f(double r, gconstpointer q) {
  const RateP *p = q;
  if (fabs(r) < 1e-11) return p->pv + p->pmt * p->nper + p->fv;
  double k = pow(1 + r, p->nper);
  return p->pv * k + p->pmt * (1 + r * p->type) * (k - 1) / r + p->fv;
}
FN(fn_rate) {
  NUM(0, k); NUM(1, pmt); NUM(2, pv); OPT(3, fv, 0); OPT(4, t, 0); OPT(5, guess, 0.1);
  FAIL_IF(k <= 0, E_NUM);
  RateP p = {k, pmt, pv, fv, t != 0};
  double r;
  *o = solve(rate_f, &p, guess, &r) ? v_n(r) : v_e(E_NUM);
}

static double npv(double r, gconstpointer q) {
  const Nums *l = q;
  double s = 0, d = 1;
  for (int i = 0; i < l->n; i++, d *= 1 + r) s += l->v[i] / d;
  return s;
}
FN(fn_npv) {
  NUM(0, r);
  Nums l = {0};
  if (!x_nums(x, n - 1, a + 1, &l, o)) return;
  FAIL_IF(r == -1, E_DIV0);
  *o = v_n(npv(r, &l) / (1 + r));
}
static gboolean both_signs(const Nums *l) {
  gboolean pos = FALSE, neg = FALSE;
  for (int i = 0; i < l->n; i++) { if (l->v[i] > 0) pos = TRUE; if (l->v[i] < 0) neg = TRUE; }
  return pos && neg;
}
FN(fn_irr) {
  Nums l = {0};
  OPT(1, guess, 0.1);
  if (!x_nums(x, 1, a, &l, o)) return;
  double r;
  *o = both_signs(&l) && solve(npv, &l, guess, &r) ? v_n(r) : v_e(E_NUM);
}
FN(fn_mirr) {
  Nums l = {0};
  NUM(1, fin); NUM(2, re);
  if (!x_nums(x, 1, a, &l, o)) return;
  FAIL_IF(!both_signs(&l) || fin == -1 || re == -1, E_DIV0);
  double pos = 0, neg = 0;
  int m = l.n;
  for (int i = 0; i < m; i++) {
    if (l.v[i] > 0) pos += l.v[i] * pow(1 + re, m - 1 - i);
    else neg += l.v[i] / pow(1 + fin, i);
  }
  *o = v_n(pow(-pos / neg, 1.0 / (m - 1)) - 1);
}

typedef struct { Nums v, d; } Flow;
static double xnpv(double r, gconstpointer q) {
  const Flow *f = q;
  double s = 0;
  for (int i = 0; i < f->v.n; i++) s += f->v.v[i] / pow(1 + r, (f->d.v[i] - f->d.v[0]) / 365);
  return s;
}
static gboolean flow(Ctx *x, const V *values, const V *dates, Flow *f, V *o) {
  memset(f, 0, sizeof *f);
  if (!x_nums(x, 1, values, &f->v, o) || !x_nums(x, 1, dates, &f->d, o)) return FALSE;
  const char *e = f->v.n != f->d.n || !f->v.n ? E_NUM : NULL;
  for (int i = 0; i < f->d.n && !e; i++) {
    f->d.v[i] = floor(f->d.v[i]);
    if (f->d.v[i] < f->d.v[0]) e = E_NUM;
  }
  if (e) *o = v_e(e);
  return !e;
}
FN(fn_xnpv) {
  NUM(0, r);
  Flow f;
  if (!flow(x, &a[1], &a[2], &f, o)) return;
  FAIL_IF(r <= -1, E_NUM);
  *o = v_n(xnpv(r, &f));
}
FN(fn_xirr) {
  Flow f;
  OPT(2, guess, 0.1);
  if (!flow(x, &a[0], &a[1], &f, o)) return;
  double r;
  *o = both_signs(&f.v) && solve(xnpv, &f, guess, &r) ? v_n(r) : v_e(E_NUM);
}

FN(fn_sln) { NUM(0, c); NUM(1, s); NUM(2, l); FAIL_IF(l == 0, E_DIV0); *o = v_n((c - s) / l); }
FN(fn_syd) {
  NUM(0, c); NUM(1, s); NUM(2, l); NUM(3, p);
  FAIL_IF(l <= 0 || p < 1 || p > l, E_NUM);
  *o = v_n((c - s) * (l - p + 1) * 2 / (l * (l + 1)));
}
FN(fn_db) {
  NUM(0, c); NUM(1, s); NUM(2, l); NUM(3, p); OPT(4, m, 12);
  p = trunc(p); m = trunc(m);
  FAIL_IF(c < 0 || s < 0 || l <= 0 || p < 1 || m < 1 || m > 12 || p > l + (m < 12), E_NUM);
  if (c == 0) RET(v_n(0));
  double r = fx_round(1 - pow(s / c, 1 / l), 3, 0), total = 0, d = 0;
  for (int i = 1; i <= p; i++) {
    d = i == 1 ? c * r * m / 12 : i > l ? (c - total) * r * (12 - m) / 12 : (c - total) * r;
    total += d;
  }
  *o = v_n(d);
}
static double ddb(double c, double s, double l, double p, double f) {
  double r = MIN(f / l, 1), old = p <= 1 && r == 1 ? c : c * pow(1 - r, p - 1), now = MAX(c * pow(1 - r, p), s);
  return MAX(old - now, 0);
}
FN(fn_ddb) {
  NUM(0, c); NUM(1, s); NUM(2, l); NUM(3, p); OPT(4, f, 2);
  FAIL_IF(c < 0 || s < 0 || l <= 0 || p < 1 || p > l || f <= 0, E_NUM);
  *o = v_n(ddb(c, s, l, p, f));
}
static double vdb_upto(double c, double s, double l, double end, double f, gboolean no_switch) {
  double total = 0, sln = 0;
  gboolean linear = FALSE;
  for (int i = 1; i <= ceil(end); i++) {
    double d;
    if (linear) d = sln;
    else {
      d = ddb(c, s, l, i, f);
      double rest = c - total - s;
      sln = l > i - 1 ? rest / (l - i + 1) : 0;
      if (!no_switch && sln > d) { d = sln; linear = TRUE; }
    }
    total += i > end ? d * (end - (i - 1)) : d;
  }
  return total;
}
FN(fn_vdb) {
  NUM(0, c); NUM(1, s); NUM(2, l); NUM(3, from); NUM(4, to); OPT(5, f, 2); FLAG(6, no_switch, FALSE);
  FAIL_IF(c < 0 || s < 0 || l <= 0 || from < 0 || to < from || to > l || f <= 0 || l > 1e5, E_NUM);
  *o = v_n(vdb_upto(c, s, l, to, f, no_switch) - vdb_upto(c, s, l, from, f, no_switch));
}

static void cumulative(Ctx *x, V *a, V *o, gboolean principal) {
  NUM(0, r); NUM(1, k); NUM(2, pv); NUM(3, s); NUM(4, e); NUM(5, t);
  k = trunc(k); s = trunc(s); e = trunc(e);
  FAIL_IF(r <= 0 || k <= 0 || pv <= 0 || s < 1 || e < s || e > k || (t != 0 && t != 1) || k > 1e6, E_NUM);
  double sum = 0, pmt = f_pmt(r, k, pv, 0, (int)t);
  for (int i = (int)s; i <= e; i++) {
    double q = f_ipmt(r, i, k, pv, 0, (int)t);
    sum += principal ? pmt - q : q;
  }
  *o = v_n(sum);
}
FN(fn_cumipmt) { cumulative(x, a, o, FALSE); }
FN(fn_cumprinc) { cumulative(x, a, o, TRUE); }
FN(fn_ispmt) { NUM(0, r); NUM(1, per); NUM(2, k); NUM(3, pv); FAIL_IF(k == 0, E_DIV0); *o = v_n(pv * r * (per / k - 1)); }
FN(fn_effect) { NUM(0, r); NUM(1, k); k = trunc(k); FAIL_IF(r <= 0 || k < 1, E_NUM); *o = v_n(pow(1 + r / k, k) - 1); }
FN(fn_nominal) { NUM(0, r); NUM(1, k); k = trunc(k); FAIL_IF(r <= 0 || k < 1, E_NUM); *o = v_n(k * (pow(1 + r, 1 / k) - 1)); }
FN(fn_rri) { NUM(0, k); NUM(1, pv); NUM(2, fv); FAIL_IF(k <= 0 || pv == 0, E_NUM); *o = v_n(pow(fv / pv, 1 / k) - 1); }
FN(fn_pduration) { NUM(0, r); NUM(1, pv); NUM(2, fv); FAIL_IF(r <= 0 || pv <= 0 || fv <= 0, E_NUM); *o = v_n((log(fv) - log(pv)) / log1p(r)); }
FN(fn_fvschedule) {
  NUM(0, p);
  Nums l = {0};
  if (!x_nums(x, 1, &a[1], &l, o)) return;
  for (int i = 0; i < l.n; i++) p *= 1 + l.v[i];
  *o = v_n(p);
}
static void dollar(Ctx *x, V *a, V *o, gboolean to_decimal) {
  NUM(0, v); NUM(1, f);
  f = trunc(f);
  FAIL_IF(f < 0, E_NUM);
  FAIL_IF(f < 1, E_DIV0);
  double i = trunc(v), p = pow(10, ceil(log10(f)));
  *o = v_n(to_decimal ? i + (v - i) * p / f : i + (v - i) * f / p);
}
FN(fn_dollarde) { dollar(x, a, o, TRUE); }
FN(fn_dollarfr) { dollar(x, a, o, FALSE); }

const FnDef fx_fin[] = {
  {"PMT", fn_pmt, 3, 5, "s", 0}, {"IPMT", fn_ipmt, 4, 6, "s", 0}, {"PPMT", fn_ppmt, 4, 6, "s", 0}, {"PV", fn_pv, 3, 5, "s", 0},
  {"FV", fn_fv, 3, 5, "s", 0}, {"NPER", fn_nper, 3, 5, "s", 0}, {"RATE", fn_rate, 3, 6, "s", 0}, {"NPV", fn_npv, 2, 255, "sr", 0},
  {"IRR", fn_irr, 1, 2, "rs", 0}, {"MIRR", fn_mirr, 3, 3, "rss", 0}, {"XNPV", fn_xnpv, 3, 3, "srr", 0},
  {"XIRR", fn_xirr, 2, 3, "rrs", 0}, {"SLN", fn_sln, 3, 3, "s", 0}, {"DB", fn_db, 4, 5, "s", 0}, {"DDB", fn_ddb, 4, 5, "s", 0},
  {"VDB", fn_vdb, 5, 7, "s", 0}, {"SYD", fn_syd, 4, 4, "s", 0}, {"CUMIPMT", fn_cumipmt, 6, 6, "s", 0},
  {"CUMPRINC", fn_cumprinc, 6, 6, "s", 0}, {"ISPMT", fn_ispmt, 4, 4, "s", 0}, {"EFFECT", fn_effect, 2, 2, "s", 0},
  {"NOMINAL", fn_nominal, 2, 2, "s", 0}, {"RRI", fn_rri, 3, 3, "s", FX_XLFN}, {"PDURATION", fn_pduration, 3, 3, "s", FX_XLFN},
  {"FVSCHEDULE", fn_fvschedule, 2, 2, "sr", 0}, {"DOLLARDE", fn_dollarde, 2, 2, "s", 0}, {"DOLLARFR", fn_dollarfr, 2, 2, "s", 0},
  {NULL}};

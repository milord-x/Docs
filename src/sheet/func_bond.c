#include "func.h"

typedef struct { int y, m, d; } Ymd;
static Ymd ymd(Ctx *x, double s) { Ymd k; sh_serial_to_ymd(floor(s), x->book->date1904, &k.y, &k.m, &k.d, NULL, NULL, NULL); return k; }
static int mdays(int y, int m) { static const int n[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}; return m == 2 && ((!(y % 4) && y % 100) || !(y % 400)) ? 29 : n[m - 1]; }
static double serial(Ctx *x, int y, int m, int d) { return sh_ymd_to_serial(y, m, d, x->book->date1904); }
static double shift(Ctx *x, double base, int months) {
  Ymd k = ymd(x, base);
  gboolean end = k.d == mdays(k.y, k.m);
  int t = k.y * 12 + k.m - 1 + months, y = t / 12, m = t % 12 + 1;
  return serial(x, y, m, end ? mdays(y, m) : MIN(k.d, mdays(y, m)));
}
static double d360(Ctx *x, double s, double e, gboolean eu) {
  Ymd a = ymd(x, s), b = ymd(x, e);
  if (eu) { a.d = MIN(a.d, 30); b.d = MIN(b.d, 30); }
  else {
    gboolean feb1 = a.m == 2 && a.d == mdays(a.y, 2), feb2 = b.m == 2 && b.d == mdays(b.y, 2);
    if (feb1 && feb2) b.d = 30;
    if (feb1) a.d = 30;
    if (b.d == 31 && a.d >= 30) b.d = 30;
    if (a.d == 31) a.d = 30;
  }
  return (b.y - a.y) * 360.0 + (b.m - a.m) * 30.0 + (b.d - a.d);
}
static double days(Ctx *x, double s, double e, int basis) { return basis == 0 || basis == 4 ? d360(x, s, e, basis == 4) : e - s; }
static double yearfrac(Ctx *x, double s, double e, int basis) {
  V a[3] = {v_n(s), v_n(e), v_n(basis)}, o = {0};
  fx_find("YEARFRAC")->fn(x, 3, a, &o);
  return o.t == SH_NUM ? o.n : NAN;
}

#define DATE(i, var) NUM(i, var); var = floor(var); FAIL_IF(var < 0 || var > 2958465, E_NUM)
#define BASIS(i) OPT(i, basis_, 0); int basis = (int)basis_; FAIL_IF(basis_ < 0 || basis_ >= 5, E_NUM)
#define FREQ(i) NUM(i, freq_); int freq = (int)freq_; FAIL_IF(freq != 1 && freq != 2 && freq != 4, E_NUM)

typedef struct { double pcd, ncd, a, e, dsc; int n; } Coup;
static void coupons(Ctx *x, double s, double m, int freq, int basis, Coup *c) {
  int step = 12 / freq;
  Ymd p = ymd(x, s), q = ymd(x, m);
  int k = MAX(0, ((q.y - p.y) * 12 + q.m - p.m) / step - 1);
  while (shift(x, m, -k * step) > s) k++;
  c->n = k;
  c->pcd = shift(x, m, -k * step);
  c->ncd = shift(x, m, -(k - 1) * step);
  c->a = days(x, c->pcd, s, basis);
  c->e = basis == 1 ? c->ncd - c->pcd : (basis == 3 ? 365.0 : 360.0) / freq;
  c->dsc = basis == 0 || basis == 4 ? c->e - c->a : c->ncd - s;
}
#define COUP_ARGS DATE(0, s); DATE(1, m); FREQ(2); BASIS(3); FAIL_IF(s >= m, E_NUM); Coup c; coupons(x, s, m, freq, basis, &c)
FN(f_coupdaybs) { COUP_ARGS; *o = v_n(c.a); }
FN(f_coupdays) { COUP_ARGS; *o = v_n(c.e); }
FN(f_coupdaysnc) { COUP_ARGS; *o = v_n(c.dsc); }
FN(f_coupncd) { COUP_ARGS; *o = v_n(c.ncd); }
FN(f_coupnum) { COUP_ARGS; *o = v_n(c.n); }
FN(f_couppcd) { COUP_ARGS; *o = v_n(c.pcd); }

static double price(const Coup *c, double rate, double yld, double red, int freq) {
  double cp = 100 * rate / freq, t = c->dsc / c->e, acc = cp * c->a / c->e;
  if (c->n == 1) return (red + cp) / (1 + t * yld / freq) - acc;
  double q = 1 + yld / freq, p = red / pow(q, c->n - 1 + t);
  for (int k = 0; k < c->n; k++) p += cp / pow(q, k + t);
  return p - acc;
}
FN(f_price) {
  DATE(0, s); DATE(1, m); NUM(2, rate); NUM(3, yld); NUM(4, red); FREQ(5); BASIS(6);
  FAIL_IF(s >= m || rate < 0 || yld < 0 || red <= 0, E_NUM);
  Coup c;
  coupons(x, s, m, freq, basis, &c);
  *o = v_n(price(&c, rate, yld, red, freq));
}
typedef double (*PriceFn)(const void *d, double yld);
static gboolean solve(PriceFn f, const void *d, double target, double lo, double *out) {
  double hi = 1;
  while (f(d, hi) > target && hi < 1e8) hi *= 4;
  if (!(f(d, lo) >= target) || !(f(d, hi) <= target)) return FALSE;
  for (int i = 0; i < 200 && hi - lo > 1e-16 * MAX(1, fabs(hi)); i++) { double k = (lo + hi) / 2; if (f(d, k) > target) lo = k; else hi = k; }
  *out = (lo + hi) / 2;
  return TRUE;
}
typedef struct { Coup c; double rate, red; int freq; } PriceArgs;
static double price_at(const void *d, double y) { const PriceArgs *p = d; return price(&p->c, p->rate, y, p->red, p->freq); }
FN(f_yield) {
  DATE(0, s); DATE(1, m); NUM(2, rate); NUM(3, pr); NUM(4, red); FREQ(5); BASIS(6);
  FAIL_IF(s >= m || rate < 0 || pr <= 0 || red <= 0, E_NUM);
  PriceArgs p = {.rate = rate, .red = red, .freq = freq};
  coupons(x, s, m, freq, basis, &p.c);
  if (p.c.n == 1) {
    double cp = rate / freq, a = p.c.a / p.c.e, base = pr / 100 + a * cp;
    RET(v_n((red / 100 + cp - base) / base * freq * p.c.e / p.c.dsc));
  }
  double y;
  FAIL_IF(!solve(price_at, &p, pr, -freq + 1e-6, &y), E_NUM);
  *o = v_n(y);
}
static void duration(Ctx *x, int n, V *a, V *o, gboolean mod) {
  DATE(0, s); DATE(1, m); NUM(2, rate); NUM(3, yld); FREQ(4); BASIS(5);
  FAIL_IF(s >= m || rate < 0 || yld < 0, E_NUM);
  Coup c;
  coupons(x, s, m, freq, basis, &c);
  double q = 1 + yld / freq, cp = 100 * rate / freq, t = c.dsc / c.e, p = 0, w = 0;
  for (int k = 0; k < c.n; k++) {
    double f = (cp + (k == c.n - 1 ? 100 : 0)) / pow(q, k + t);
    p += f;
    w += f * (k + t);
  }
  *o = v_n(w / p / freq / (mod ? q : 1));
}
FN(f_duration) { duration(x, n, a, o, FALSE); }
FN(f_mduration) { duration(x, n, a, o, TRUE); }

FN(f_accrint) {
  DATE(0, issue); DATE(1, first); DATE(2, s); NUM(3, rate); OPT(4, par, 1000); FREQ(5); BASIS(6); FLAG(7, whole, TRUE);
  FAIL_IF(rate <= 0 || par <= 0 || issue >= s, E_NUM);
  int step = 12 / freq;
  double from = whole || s <= first ? issue : first, sum = 0;
  int k = 0;
  while (shift(x, first, k * step) < s) k++;
  for (; k > -5000; k--) {
    double e = shift(x, first, k * step), b = shift(x, first, (k - 1) * step);
    if (e <= from) break;
    double len = basis == 1 ? e - b : (basis == 3 ? 365.0 : 360.0) / freq;
    gboolean all = b >= from && e <= s;
    sum += all ? 1 : days(x, MAX(b, from), MIN(e, s), basis) / len;
  }
  *o = v_n(par * rate / freq * sum);
}
FN(f_accrintm) {
  DATE(0, issue); DATE(1, s); NUM(2, rate); OPT(3, par, 1000); BASIS(4);
  FAIL_IF(rate <= 0 || par <= 0 || issue >= s, E_NUM);
  *o = v_n(par * rate * yearfrac(x, issue, s, basis));
}

#define DISC_ARGS DATE(0, s); DATE(1, m); NUM(2, p); NUM(3, q); BASIS(4); FAIL_IF(s >= m || p <= 0 || q <= 0, E_NUM); double t = yearfrac(x, s, m, basis)
FN(f_disc) { DISC_ARGS; *o = v_n((1 - p / q) / t); }
FN(f_intrate) { DISC_ARGS; *o = v_n((q / p - 1) / t); }
FN(f_received) { DISC_ARGS; FAIL_IF(1 - q * t <= 0, E_NUM); *o = v_n(p / (1 - q * t)); }
FN(f_pricedisc) { DISC_ARGS; *o = v_n(q * (1 - p * t)); }
FN(f_yielddisc) { DISC_ARGS; *o = v_n((q / p - 1) / t); }
#define MAT_ARGS DATE(0, s); DATE(1, m); DATE(2, issue); NUM(3, rate); NUM(4, k); BASIS(5); FAIL_IF(s >= m || rate < 0 || k < 0, E_NUM); \
  double im = yearfrac(x, issue, m, basis), is = yearfrac(x, issue, s, basis), sm = yearfrac(x, s, m, basis)
FN(f_pricemat) { MAT_ARGS; *o = v_n((100 + im * rate * 100) / (1 + sm * k) - is * rate * 100); }
FN(f_yieldmat) { MAT_ARGS; *o = v_n(((1 + im * rate) / (k / 100 + is * rate) - 1) / sm); }

#define TB_ARGS DATE(0, s); DATE(1, m); NUM(2, p); FAIL_IF(s >= m || m > shift(x, s, 12) || p <= 0, E_NUM); double t = m - s
FN(f_tbillprice) { TB_ARGS; double r = 100 * (1 - p * t / 360); FAIL_IF(r < 0, E_NUM); *o = v_n(r); }
FN(f_tbillyield) { TB_ARGS; *o = v_n((100 - p) / p * 360 / t); }
FN(f_tbilleq) {
  TB_ARGS;
  FAIL_IF(360 - p * t <= 0, E_NUM);
  if (t <= 182) RET(v_n(365 * p / (360 - p * t)));
  double pr = (100 - p * 100 * t / 360) / 100, k = t / (t == 366 ? 366 : 365);
  *o = v_n((-2 * k + 2 * sqrt(k * k - (2 * k - 1) * (1 - 1 / pr))) / (2 * k - 1));
}

typedef struct { double dcnl, anl, dscnl; } Odd;
static Odd odd_period(Ctx *x, double from, double to, double s, double anchor, int step, int basis, int freq) {
  Odd r = {0};
  for (int k = 0; k < 2000; k++) {
    double e = shift(x, anchor, -k * step), b = shift(x, anchor, -(k + 1) * step);
    if (e <= from) break;
    double len = basis == 1 ? e - b : (basis == 3 ? 365.0 : 360.0) / freq;
    double lo = MAX(b, from), hi = MIN(e, to);
    if (hi > lo) r.dcnl += lo == b && hi == e ? 1 : days(x, lo, hi, basis) / len;
    if (s > lo) r.anl += (s >= e && lo == b ? 1 : days(x, lo, MIN(s, e), basis) / len);
    if (s < hi) r.dscnl += s <= lo && lo == b && hi == e ? 1 : days(x, MAX(s, lo), hi, basis) / len;
  }
  return r;
}
typedef struct { Odd o; double rate, red; int freq, n; } OddArgs;
static double oddf_at(const void *d, double yld) {
  const OddArgs *p = d;
  double q = 1 + yld / p->freq, cp = 100 * p->rate / p->freq, t = p->o.dscnl;
  double v = p->red / pow(q, p->n + t) + cp * p->o.dcnl / pow(q, t);
  for (int k = 1; k <= p->n; k++) v += cp / pow(q, k + t);
  return v - cp * p->o.anl;
}
static void oddf(Ctx *x, int n, V *a, V *o, gboolean yield) {
  DATE(0, s); DATE(1, m); DATE(2, issue); DATE(3, first); NUM(4, rate); NUM(5, k); NUM(6, red); FREQ(7); BASIS(8);
  FAIL_IF(!(m > first && first > s && s > issue) || rate < 0 || red <= 0 || (yield ? k <= 0 : k < 0), E_NUM);
  int step = 12 / freq;
  OddArgs p = {.o = odd_period(x, issue, first, s, first, step, basis, freq), .rate = rate, .red = red, .freq = freq};
  while (shift(x, m, -p.n * step) > first) p.n++;
  FAIL_IF(shift(x, m, -p.n * step) != first, E_NUM);
  if (!yield) RET(v_n(oddf_at(&p, k)));
  double y;
  FAIL_IF(!solve(oddf_at, &p, k, -freq + 1e-6, &y), E_NUM);
  *o = v_n(y);
}
FN(f_oddfprice) { oddf(x, n, a, o, FALSE); }
FN(f_oddfyield) { oddf(x, n, a, o, TRUE); }
static void oddl(Ctx *x, int n, V *a, V *o, gboolean yield) {
  DATE(0, s); DATE(1, m); DATE(2, last); NUM(3, rate); NUM(4, k); NUM(5, red); FREQ(6); BASIS(7);
  FAIL_IF(!(m > s && s > last) || rate < 0 || red <= 0 || (yield ? k <= 0 : k < 0), E_NUM);
  int step = 12 / freq, q = 0;
  Odd r = {0};
  for (; q < 2000; q++) {
    double b = shift(x, last, q * step), e = shift(x, last, (q + 1) * step), len = basis == 1 ? e - b : (basis == 3 ? 365.0 : 360.0) / freq;
    if (b >= m) break;
    double hi = MIN(e, m);
    r.dcnl += hi == e ? 1 : days(x, b, hi, basis) / len;
    if (s > b) r.anl += s >= e ? 1 : days(x, b, s, basis) / len;
    if (s < hi) r.dscnl += s <= b && hi == e ? 1 : days(x, MAX(b, s), hi, basis) / len;
  }
  double cp = 100 * rate / freq;
  if (!yield) RET(v_n((red + r.dcnl * cp) / (r.dscnl * k / freq + 1) - r.anl * cp));
  *o = v_n(((red + r.dcnl * cp) / (k + r.anl * cp) - 1) * freq / r.dscnl);
}
FN(f_oddlprice) { oddl(x, n, a, o, FALSE); }
FN(f_oddlyield) { oddl(x, n, a, o, TRUE); }

#define AMOR_ARGS NUM(0, cost); DATE(1, buy); DATE(2, end); NUM(3, salvage); NUM(4, per); NUM(5, rate); BASIS(6); \
  FAIL_IF(buy > end || cost < salvage || cost < 0 || salvage < 0 || per < 0 || rate <= 0 || basis == 2, E_NUM); per = trunc(per)
FN(f_amorlinc) {
  AMOR_ARGS;
  double one = cost * rate, delta = cost - salvage, first = yearfrac(x, buy, end, basis) * rate * cost;
  int full = (int)((delta - first) / one);
  if (per == 0) RET(v_n(first));
  *o = v_n(per <= full ? one : per == full + 1 ? delta - one * full - first : 0);
}
FN(f_amordegrc) {
  AMOR_ARGS;
  double life = 1 / rate, coef = life < 3 ? 1 : life < 5 ? 1.5 : life <= 6 ? 2 : 2.5;
  FAIL_IF(life < 3 && life != 2 && life != 1 && life <= 0, E_NUM);
  rate *= coef;
  double nrate = fx_round(yearfrac(x, buy, end, basis) * rate * cost, 0, 0), rest = cost - nrate - salvage;
  cost -= nrate;
  for (int i = 0; i < per && i < 100000; i++) {
    nrate = fx_round(rate * cost, 0, 0);
    rest -= nrate;
    if (rest < 0) { *o = v_n(per - i <= 1 ? fx_round(cost * 0.5, 0, 0) : 0); return; }
    cost -= nrate;
  }
  *o = v_n(nrate);
}

#define B(name, fn, lo, hi) {name, fn, lo, hi, "s"}
const FnDef fx_bond[] = {
  B("COUPDAYBS", f_coupdaybs, 3, 4), B("COUPDAYS", f_coupdays, 3, 4), B("COUPDAYSNC", f_coupdaysnc, 3, 4), B("COUPNCD", f_coupncd, 3, 4),
  B("COUPNUM", f_coupnum, 3, 4), B("COUPPCD", f_couppcd, 3, 4), B("PRICE", f_price, 6, 7), B("YIELD", f_yield, 6, 7), B("DURATION", f_duration, 5, 6),
  B("MDURATION", f_mduration, 5, 6), B("ACCRINT", f_accrint, 6, 8), B("ACCRINTM", f_accrintm, 4, 5), B("DISC", f_disc, 4, 5), B("INTRATE", f_intrate, 4, 5),
  B("RECEIVED", f_received, 4, 5), B("PRICEDISC", f_pricedisc, 4, 5), B("YIELDDISC", f_yielddisc, 4, 5), B("PRICEMAT", f_pricemat, 5, 6),
  B("YIELDMAT", f_yieldmat, 5, 6), B("TBILLPRICE", f_tbillprice, 3, 3), B("TBILLYIELD", f_tbillyield, 3, 3), B("TBILLEQ", f_tbilleq, 3, 3),
  B("ODDFPRICE", f_oddfprice, 8, 9), B("ODDFYIELD", f_oddfyield, 8, 9), B("ODDLPRICE", f_oddlprice, 7, 8), B("ODDLYIELD", f_oddlyield, 7, 8),
  B("AMORLINC", f_amorlinc, 6, 7), B("AMORDEGRC", f_amordegrc, 6, 7), {NULL}};

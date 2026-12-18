#include "func.h"

double fx_round(double v, int digits, int mode) {
  digits = CLAMP(digits, -300, 300);
  double p = pow(10, abs(digits));
  double y = digits >= 0 ? v * p : v / p;
  if (!isfinite(y) || fabs(y) >= 1e15) return v;
  char buf[40];
  g_snprintf(buf, sizeof buf, "%.14e", y);
  y = g_ascii_strtod(buf, NULL);
  double m = fabs(y);
  m = mode == 0 ? floor(m + 0.5) : mode == 1 ? ceil(m) : floor(m);
  y = copysign(m, y);
  return (digits >= 0 ? y / p : y * p) + 0.0;
}

static double snap(double v) {
  double r = nearbyint(v);
  return fabs(v - r) < 1e-9 * MAX(1, fabs(r) * 1e-5) && num_eq(v, r) ? r : v;
}

typedef struct { long double sum; double prod; long n; const char *err; } Sum;

static gboolean sum_each(Ctx *x, const V *v, int from, gpointer data) {
  Sum *s = data;
  double d = v->n;
  if (v->t == SH_ERR) { s->err = v->s; return FALSE; }
  if (v->t != SH_NUM) {
    if (from != FROM_ARG) return TRUE;
    if ((s->err = to_num(v, x->book->date1904, &d))) return FALSE;
  }
  s->sum += d;
  s->prod *= d;
  s->n++;
  return TRUE;
}

static gboolean sum(Ctx *x, int n, V *a, V *o, Sum *s) {
  *s = (Sum){.prod = 1};
  for (int i = 0; i < n && !s->err && !x->abort; i++) x_each(x, &a[i], sum_each, s);
  if (s->err) *o = v_e(s->err);
  return !s->err;
}
FN(f_sum) { Sum s; if (sum(x, n, a, o, &s)) *o = v_n((double)s.sum); }
FN(f_product) { Sum s; if (sum(x, n, a, o, &s)) *o = v_n(s.n ? s.prod : 0); }
FN(f_sumsq) {
  Nums l = {0};
  if (!x_nums(x, n, a, &l, o)) return;
  long double t = 0;
  for (int i = 0; i < l.n; i++) t += (long double)l.v[i] * l.v[i];
  *o = v_n((double)t);
}

static void pairs(Ctx *x, V *a, V *o, int mode) {
  Arr *p = x_matrix(x, &a[0], o), *q = p ? x_matrix(x, &a[1], o) : NULL;
  if (!q) return;
  FAIL_IF((gsize)p->rows * p->cols != (gsize)q->rows * q->cols, E_NA);
  long double t = 0;
  for (gsize i = 0; i < (gsize)p->rows * p->cols; i++) {
    const V *u = &p->v[i], *v = &q->v[i];
    if (u->t == SH_ERR) RET(*u);
    if (v->t == SH_ERR) RET(*v);
    if (u->t != SH_NUM || v->t != SH_NUM) continue;
    t += mode == 0 ? u->n * u->n - v->n * v->n : mode == 1 ? u->n * u->n + v->n * v->n : (u->n - v->n) * (u->n - v->n);
  }
  *o = v_n((double)t);
}
FN(f_sumx2my2) { pairs(x, a, o, 0); }
FN(f_sumx2py2) { pairs(x, a, o, 1); }
FN(f_sumxmy2) { pairs(x, a, o, 2); }

#define F1(name, expr) FN(name) { NUM(0, v); *o = v_n(expr); }
F1(f_abs, fabs(v))
F1(f_sign, v > 0 ? 1 : v < 0 ? -1 : 0)
F1(f_int, floor(v))
F1(f_even, copysign(ceil(snap(fabs(v)) / 2) * 2, v) + 0.0)
F1(f_odd, v == 0 ? 1 : copysign(MAX(1, ceil((snap(fabs(v)) - 1) / 2) * 2 + 1), v))
FN(f_trunc) { NUM(0, v); OPT(1, d, 0); *o = v_n(trunc(d) == 0 ? trunc(v) + 0.0 : fx_round(v, (int)CLAMP(d, -300, 300), 2)); }
FN(f_round) { NUM(0, v); OPT(1, d, 0); *o = v_n(fx_round(v, (int)CLAMP(d, -300, 300), 0)); }
FN(f_roundup) { NUM(0, v); OPT(1, d, 0); *o = v_n(fx_round(v, (int)CLAMP(d, -300, 300), 1)); }
FN(f_rounddown) { NUM(0, v); OPT(1, d, 0); *o = v_n(fx_round(v, (int)CLAMP(d, -300, 300), 2)); }
FN(f_mround) {
  NUM(0, v); NUM(1, m);
  if (v == 0 || m == 0) RET(v_n(0));
  FAIL_IF(v * m < 0, E_NUM);
  *o = v_n(floor(snap(v / m) + 0.5) * m);
}
FN(f_ceiling) {
  NUM(0, v); NUM(1, s);
  if (v == 0 || s == 0) RET(v_n(0));
  FAIL_IF(v > 0 && s < 0, E_NUM);
  *o = v_n(ceil(snap(v / s)) * s);
}
FN(f_floor) {
  NUM(0, v); NUM(1, s);
  if (v == 0) RET(v_n(0));
  FAIL_IF(s == 0, E_DIV0);
  FAIL_IF(v > 0 && s < 0, E_NUM);
  *o = v_n(floor(snap(v / s)) * s);
}
static void math_step(Ctx *x, int n, V *a, V *o, gboolean up, gboolean moded) {
  NUM(0, v);
  OPT(1, s, 1);
  double mode = 0;
  if (moded && GIVEN(2) && !fx_num(x, &a[2], &mode, o)) return;
  s = fabs(s);
  if (v == 0 || s == 0) RET(v_n(0));
  double q = snap(v / s);
  if (mode != 0 && v < 0) up = !up;
  *o = v_n((up ? ceil(q) : floor(q)) * s + 0.0);
}
FN(f_ceiling_math) { math_step(x, n, a, o, TRUE, TRUE); }
FN(f_floor_math) { math_step(x, n, a, o, FALSE, TRUE); }
FN(f_ceiling_precise) { math_step(x, n, a, o, TRUE, FALSE); }
FN(f_floor_precise) { math_step(x, n, a, o, FALSE, FALSE); }

FN(f_mod) {
  NUM(0, p); NUM(1, q);
  FAIL_IF(q == 0, E_DIV0);
  double t = snap(p / q);
  *o = v_n(t == floor(t) && t == nearbyint(p / q) ? 0 : p - q * floor(t));
}
FN(f_quotient) { NUM(0, p); NUM(1, q); FAIL_IF(q == 0, E_DIV0); *o = v_n(trunc(p / q) + 0.0); }

FN(f_power) { NUM(0, p); NUM(1, q); FAIL_IF(p == 0 && q <= 0, q == 0 ? E_NUM : E_DIV0); *o = v_n(pow(p, q)); }
F1(f_sqrt, sqrt(v))
F1(f_sqrtpi, sqrt(v * G_PI))
F1(f_exp, exp(v))
FN(f_ln) { NUM(0, v); FAIL_IF(v <= 0, E_NUM); *o = v_n(log(v)); }
FN(f_log10) { NUM(0, v); FAIL_IF(v <= 0, E_NUM); *o = v_n(log10(v)); }
FN(f_log) {
  NUM(0, v);
  OPT(1, b, 10);
  FAIL_IF(v <= 0 || b <= 0, E_NUM);
  FAIL_IF(b == 1, E_DIV0);
  *o = v_n(b == 10 ? log10(v) : b == 2 ? log2(v) : snap(log(v) / log(b)));
}
FN(f_pi) { *o = v_n(G_PI); }

#define BIG 134217728.0
#define TRIG(name, expr) FN(name) { NUM(0, v); FAIL_IF(fabs(v) >= BIG, E_NUM); *o = v_n(expr); }
#define TRIG_INV(name, den) FN(name) { NUM(0, v); FAIL_IF(fabs(v) >= BIG, E_NUM); FAIL_IF((den) == 0, E_DIV0); *o = v_n(1 / (den)); }
TRIG(f_sin, sin(v)) TRIG(f_cos, cos(v)) TRIG(f_tan, tan(v))
TRIG_INV(f_cot, tan(v)) TRIG_INV(f_sec, cos(v)) TRIG_INV(f_csc, sin(v))
TRIG_INV(f_coth, tanh(v)) TRIG_INV(f_sech, cosh(v)) TRIG_INV(f_csch, sinh(v))
F1(f_asin, asin(v)) F1(f_acos, acos(v)) F1(f_atan, atan(v)) F1(f_acot, G_PI_2 - atan(v))
F1(f_sinh, sinh(v)) F1(f_cosh, cosh(v)) F1(f_tanh, tanh(v))
F1(f_asinh, asinh(v)) F1(f_acosh, acosh(v)) F1(f_atanh, atanh(v)) F1(f_acoth, fabs(v) <= 1 ? NAN : atanh(1 / v))
F1(f_degrees, v * 180 / G_PI) F1(f_radians, v * G_PI / 180)
FN(f_atan2) { NUM(0, p); NUM(1, q); FAIL_IF(p == 0 && q == 0, E_DIV0); *o = v_n(atan2(q, p)); }

static double fact(double n) { double f = 1; for (int i = 2; i <= n; i++) f *= i; return f; }
static double combin(double n, double k) {
  double r = 1;
  if (k > n - k) k = n - k;
  if (k > 5000) return round(exp(lgamma(n + 1) - lgamma(k + 1) - lgamma(n - k + 1)));
  for (int i = 1; i <= k && isfinite(r); i++) r = round(r * (n - k + i) / i);
  return r;
}
FN(f_fact) { NUM(0, v); v = trunc(v); FAIL_IF(v < 0 || v > 170, E_NUM); *o = v_n(fact(v)); }
FN(f_factdouble) {
  NUM(0, v);
  v = trunc(v);
  FAIL_IF(v < -1 || v > 300, E_NUM);
  double f = 1;
  for (; v > 1; v -= 2) f *= v;
  *o = v_n(f);
}
FN(f_combin) { NUM(0, p); NUM(1, k); p = trunc(p); k = trunc(k); FAIL_IF(p < 0 || k < 0 || k > p, E_NUM); *o = v_n(combin(p, k)); }
FN(f_combina) {
  NUM(0, p); NUM(1, k);
  p = trunc(p); k = trunc(k);
  FAIL_IF(p < 0 || k < 0 || (p == 0 && k > 0), E_NUM);
  *o = v_n(p == 0 ? 1 : combin(p + k - 1, k));
}
FN(f_permut) {
  NUM(0, p); NUM(1, k);
  p = trunc(p); k = trunc(k);
  FAIL_IF(p < 0 || k < 0 || k > p, E_NUM);
  double r = 1;
  for (int i = 0; i < k && isfinite(r); i++) r *= p - i;
  *o = v_n(r);
}
FN(f_permutationa) { NUM(0, p); NUM(1, k); p = trunc(p); k = trunc(k); FAIL_IF(p < 0 || k < 0, E_NUM); *o = v_n(pow(p, k)); }
FN(f_multinomial) {
  Nums l = {0};
  if (!x_nums(x, n, a, &l, o)) return;
  double s = 0, r = 1;
  for (int i = 0; i < l.n; i++) {
    double k = trunc(l.v[i]);
    FAIL_IF(k < 0, E_NUM);
    s += k;
    r *= combin(s, k);
  }
  *o = v_n(r);
}

static double gcd(double a, double b) { while (b > 0) { double t = fmod(a, b); a = b; b = t; } return a; }
static void gcd_lcm(Ctx *x, int n, V *a, V *o, gboolean lcm) {
  Nums l = {0};
  if (!x_nums(x, n, a, &l, o)) return;
  double r = lcm ? 1 : 0;
  for (int i = 0; i < l.n; i++) {
    double v = trunc(l.v[i]);
    FAIL_IF(v < 0 || v >= 9007199254740992.0, E_NUM);
    if (lcm) { if (v == 0) RET(v_n(0)); r = r / gcd(r, v) * v; }
    else r = gcd(r, v);
    FAIL_IF(r >= 9007199254740992.0, E_NUM);
  }
  *o = v_n(r);
}
FN(f_gcd) { gcd_lcm(x, n, a, o, FALSE); }
FN(f_lcm) { gcd_lcm(x, n, a, o, TRUE); }

FN(f_rand) { *o = v_n(g_random_double()); }
FN(f_randbetween) {
  NUM(0, lo); NUM(1, hi);
  lo = ceil(lo); hi = floor(hi);
  FAIL_IF(lo > hi, E_NUM);
  *o = v_n(MIN(hi, lo + floor(g_random_double() * (hi - lo + 1))));
}

static double *numbers(Ctx *x, const V *v, int *rows, int *cols, V *o) {
  Arr *m = x_matrix(x, v, o);
  if (!m) return NULL;
  double *d = X_NEW(x, double, (gsize)m->rows * m->cols);
  for (gsize i = 0; i < (gsize)m->rows * m->cols; i++) {
    if (m->v[i].t != SH_NUM) { *o = v_e(m->v[i].t == SH_ERR ? m->v[i].s : E_VALUE); return NULL; }
    d[i] = m->v[i].n;
  }
  *rows = m->rows;
  *cols = m->cols;
  return d;
}
FN(f_mmult) {
  int r1, c1, r2, c2;
  double *p = numbers(x, &a[0], &r1, &c1, o), *q = p ? numbers(x, &a[1], &r2, &c2, o) : NULL;
  if (!q) return;
  FAIL_IF(c1 != r2, E_VALUE);
  if ((double)r1 * c2 * c1 > 2e9) { x->unsupported = TRUE; return; }
  Arr *m = x_arr(x, r1, c2);
  for (int i = 0; i < r1; i++)
    for (int j = 0; j < c2; j++) {
      double s = 0;
      for (int k = 0; k < c1; k++) s += p[i * c1 + k] * q[k * c2 + j];
      m->v[i * c2 + j] = v_n(s);
    }
  *o = v_arr(m);
}
static double eliminate(double *m, double *inv, int n) {
  double det = 1;
  for (int c = 0; c < n; c++) {
    int p = c;
    for (int r = c + 1; r < n; r++) if (fabs(m[r * n + c]) > fabs(m[p * n + c])) p = r;
    if (m[p * n + c] == 0) return 0;
    if (p != c) {
      det = -det;
      for (int k = 0; k < n; k++) {
        double t = m[p * n + k]; m[p * n + k] = m[c * n + k]; m[c * n + k] = t;
        if (inv) { t = inv[p * n + k]; inv[p * n + k] = inv[c * n + k]; inv[c * n + k] = t; }
      }
    }
    double d = m[c * n + c];
    det *= d;
    for (int r = inv ? 0 : c + 1; r < n; r++) {
      if (r == c) continue;
      double f = m[r * n + c] / d;
      if (f == 0) continue;
      for (int k = 0; k < n; k++) { m[r * n + k] -= f * m[c * n + k]; if (inv) inv[r * n + k] -= f * inv[c * n + k]; }
    }
    if (inv) for (int k = 0; k < n; k++) { m[c * n + k] /= d; inv[c * n + k] /= d; }
  }
  return det;
}
FN(f_mdeterm) {
  int r, c;
  double *m = numbers(x, &a[0], &r, &c, o);
  if (!m) return;
  FAIL_IF(r != c, E_VALUE);
  if (r > 400) { x->unsupported = TRUE; return; }
  *o = v_n(eliminate(m, NULL, r));
}
static Arr *identity(Ctx *x, int n) {
  Arr *m = x_arr(x, n, n);
  for (int i = 0; i < n * n; i++) m->v[i] = v_n(i % (n + 1) == 0);
  return m;
}
FN(f_minverse) {
  int r, c;
  double *m = numbers(x, &a[0], &r, &c, o);
  if (!m) return;
  FAIL_IF(r != c, E_VALUE);
  if (r > 400) { x->unsupported = TRUE; return; }
  Arr *out = identity(x, r);
  double *inv = X_NEW(x, double, r * r);
  for (int i = 0; i < r * r; i++) inv[i] = out->v[i].n;
  FAIL_IF(eliminate(m, inv, r) == 0, E_NUM);
  for (int i = 0; i < r * r; i++) out->v[i] = v_n(inv[i] + 0.0);
  *o = v_arr(out);
}
FN(f_munit) { NUM(0, d); FAIL_IF(d < 1, E_VALUE); if (d > 2000) { x->unsupported = TRUE; return; } *o = v_arr(identity(x, (int)d)); }

FN(f_seriessum) {
  NUM(0, v); NUM(1, p); NUM(2, m);
  Nums l = {0};
  if (!x_nums(x, 1, &a[3], &l, o)) return;
  double s = 0;
  for (int i = 0; i < l.n; i++) s += l.v[i] * pow(v, p + i * m);
  *o = v_n(s);
}

static const char digits36[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";

static const char *in_base(Ctx *x, double v, int base, int width) {
  char b[340];
  int i = sizeof b;
  b[--i] = 0;
  do { b[--i] = digits36[(int)fmod(v, base)]; v = floor(v / base); } while (v > 0 && i > 1);
  while ((int)sizeof b - 1 - i < width && i > 0) b[--i] = '0';
  return x_printf(x, "%s", b + i);
}
static gboolean from_base(const char *s, int base, double *v) {
  *v = 0;
  while (*s == ' ') s++;
  for (; *s; s++) {
    const char *p = strchr(digits36, g_ascii_toupper(*s));
    if (!p || p - digits36 >= base) return FALSE;
    *v = *v * base + (p - digits36);
  }
  return TRUE;
}
FN(f_base) {
  NUM(0, v); NUM(1, b); OPT(2, w, 0);
  v = trunc(v); b = trunc(b);
  FAIL_IF(v < 0 || v >= 9007199254740992.0 || b < 2 || b > 36 || w < 0 || w > 255, E_NUM);
  *o = v_s(in_base(x, v, (int)b, (int)w));
}
FN(f_decimal) {
  STR(0, s); NUM(1, b);
  double v;
  b = trunc(b);
  FAIL_IF(b < 2 || b > 36, E_NUM);
  if (b == 16 && (g_ascii_strncasecmp(s, "0x", 2) == 0)) s += 2;
  FAIL_IF(!from_base(s, (int)b, &v), E_NUM);
  *o = v_n(v);
}
static gboolean two_in(Ctx *x, V *v, int base, double *d, V *o) {
  if (v->t == SH_BOOL) { *o = v_e(E_VALUE); return FALSE; }
  const char *s = v->t == SH_NUM ? x_printf(x, "%.0f", v->n) : fx_str(x, v, o);
  if (!s) return FALSE;
  if (strlen(s) > 10 || !from_base(s, base, d)) { *o = v_e(E_NUM); return FALSE; }
  double full = pow(base, 10);
  if (strlen(s) == 10 && *d >= full / 2) *d -= full;
  return TRUE;
}
static void two_out(Ctx *x, int n, V *a, V *o, double d, int base) {
  if (!base) RET(v_n(d));
  double full = pow(base, 10);
  d = trunc(d);
  FAIL_IF(d < -full / 2 || d >= full / 2, E_NUM);
  if (d < 0) RET(v_s(in_base(x, d + full, base, 10)));
  OPT(1, w, 0);
  const char *s = in_base(x, d, base, 0);
  FAIL_IF(GIVEN(1) && (trunc(w) < (double)strlen(s) || w >= 11), E_NUM);
  *o = v_s(in_base(x, d, base, (int)w));
}
#define CONV(name, from, to) FN(name) { double d; \
  if (from == 10 ? !fx_num(x, &a[0], &d, o) : !two_in(x, &a[0], from, &d, o)) return; \
  two_out(x, n, a, o, d, to); }
CONV(f_bin2dec, 2, 0) CONV(f_bin2hex, 2, 16) CONV(f_bin2oct, 2, 8)
CONV(f_oct2dec, 8, 0) CONV(f_oct2bin, 8, 2) CONV(f_oct2hex, 8, 16)
CONV(f_hex2dec, 16, 0) CONV(f_hex2bin, 16, 2) CONV(f_hex2oct, 16, 8)
CONV(f_dec2bin, 10, 2) CONV(f_dec2oct, 10, 8) CONV(f_dec2hex, 10, 16)

static void bits(Ctx *x, V *a, V *o, char op) {
  NUM(0, p); NUM(1, q);
  double top = 281474976710656.0;
  FAIL_IF(p < 0 || p >= top || p != floor(p), E_NUM);
  if (op == '<' || op == '>') {
    q = trunc(q);
    FAIL_IF(fabs(q) > 53, E_NUM);
    double r = floor(ldexp(p, op == '<' ? (int)q : -(int)q));
    FAIL_IF(r >= top, E_NUM);
    RET(v_n(r));
  }
  FAIL_IF(q < 0 || q >= top || q != floor(q), E_NUM);
  guint64 u = (guint64)p, w = (guint64)q;
  *o = v_n((double)(op == '&' ? u & w : op == '|' ? u | w : u ^ w));
}
FN(f_bitand) { bits(x, a, o, '&'); }
FN(f_bitor) { bits(x, a, o, '|'); }
FN(f_bitxor) { bits(x, a, o, '^'); }
FN(f_bitlshift) { bits(x, a, o, '<'); }
FN(f_bitrshift) { bits(x, a, o, '>'); }
FN(f_delta) { NUM(0, p); OPT(1, q, 0); *o = v_n(p == q); }
FN(f_gestep) { NUM(0, p); OPT(1, q, 0); *o = v_n(p >= q); }

FN(f_roman) {
  static const int val[] = {1000, 500, 100, 50, 10, 5, 1};
  static const char sym[] = "MDCLXVI";
  NUM(0, d);
  double form = 0;
  if (GIVEN(1) && a[1].t == SH_BOOL) form = a[1].n ? 0 : 4;
  else if (GIVEN(1) && !fx_num(x, &a[1], &form, o)) return;
  int v = (int)CLAMP(d, -1, 4000), f = (int)form;
  FAIL_IF(v < 0 || v > 3999 || f < 0 || f > 4, E_VALUE);
  GString *g = g_string_new(NULL);
  while (v > 0) {
    int best = 0, bi = 0, bj = -1;
    for (int i = 0; i < 7; i++) {
      if (val[i] <= v && val[i] > best) { best = val[i]; bi = i; bj = -1; }
      for (int j = i + 1; j <= MIN(6, i + (i % 2 ? 1 : 2) + f); j++) {
        if (2 * val[j] >= val[i] || (!f && j % 2)) continue;
        if (val[i] - val[j] <= v && val[i] - val[j] > best) { best = val[i] - val[j]; bi = i; bj = j; }
      }
    }
    if (bj >= 0) g_string_append_c(g, sym[bj]);
    g_string_append_c(g, sym[bi]);
    v -= best;
  }
  *o = v_s(x_take(x, g));
}
FN(f_arabic) {
  STR(0, s);
  double t = 0, sign = 1, prev = 0;
  while (*s == ' ') s++;
  if (*s == '-') { sign = -1; s++; }
  for (int i = (int)strlen(s) - 1; i >= 0; i--) {
    static const char sym[] = "IVXLCDM";
    static const double val[] = {1, 5, 10, 50, 100, 500, 1000};
    if (s[i] == ' ' && !prev) continue;
    const char *p = strchr(sym, g_ascii_toupper(s[i]));
    FAIL_IF(!p, E_VALUE);
    double k = val[p - sym];
    if (k < prev) t -= k;
    else { t += k; prev = k; }
  }
  *o = v_n(sign * t);
}

#define S(name, fn, lo, hi) {name, fn, lo, hi, "s", 0}
#define X(name, fn, lo, hi) {name, fn, lo, hi, "s", FX_XLFN}
const FnDef fx_math[] = {
  {"SUM", f_sum, 0, 255, "r", 0}, {"PRODUCT", f_product, 1, 255, "r", 0}, {"SUMSQ", f_sumsq, 1, 255, "r", 0},
  {"SUMX2MY2", f_sumx2my2, 2, 2, "a", 0}, {"SUMX2PY2", f_sumx2py2, 2, 2, "a", 0}, {"SUMXMY2", f_sumxmy2, 2, 2, "a", 0},
  S("ABS", f_abs, 1, 1), S("SIGN", f_sign, 1, 1), S("INT", f_int, 1, 1), S("TRUNC", f_trunc, 1, 2),
  S("ROUND", f_round, 1, 2), S("ROUNDUP", f_roundup, 1, 2), S("ROUNDDOWN", f_rounddown, 1, 2), S("MROUND", f_mround, 2, 2),
  S("CEILING", f_ceiling, 2, 2), S("FLOOR", f_floor, 2, 2), X("CEILING.MATH", f_ceiling_math, 1, 3),
  X("FLOOR.MATH", f_floor_math, 1, 3), X("CEILING.PRECISE", f_ceiling_precise, 1, 2), X("FLOOR.PRECISE", f_floor_precise, 1, 2),
  S("ISO.CEILING", f_ceiling_precise, 1, 2), S("EVEN", f_even, 1, 1), S("ODD", f_odd, 1, 1), S("MOD", f_mod, 2, 2),
  S("QUOTIENT", f_quotient, 2, 2), S("POWER", f_power, 2, 2), S("SQRT", f_sqrt, 1, 1), S("SQRTPI", f_sqrtpi, 1, 1),
  S("EXP", f_exp, 1, 1), S("LN", f_ln, 1, 1), S("LOG", f_log, 1, 2), S("LOG10", f_log10, 1, 1), S("PI", f_pi, 0, 0),
  S("SIN", f_sin, 1, 1), S("COS", f_cos, 1, 1), S("TAN", f_tan, 1, 1), X("COT", f_cot, 1, 1), X("SEC", f_sec, 1, 1),
  X("CSC", f_csc, 1, 1), S("ASIN", f_asin, 1, 1), S("ACOS", f_acos, 1, 1), S("ATAN", f_atan, 1, 1), S("ATAN2", f_atan2, 2, 2),
  X("ACOT", f_acot, 1, 1), S("SINH", f_sinh, 1, 1), S("COSH", f_cosh, 1, 1), S("TANH", f_tanh, 1, 1), X("COTH", f_coth, 1, 1),
  X("SECH", f_sech, 1, 1), X("CSCH", f_csch, 1, 1), S("ASINH", f_asinh, 1, 1), S("ACOSH", f_acosh, 1, 1),
  S("ATANH", f_atanh, 1, 1), X("ACOTH", f_acoth, 1, 1), S("DEGREES", f_degrees, 1, 1), S("RADIANS", f_radians, 1, 1),
  S("FACT", f_fact, 1, 1), S("FACTDOUBLE", f_factdouble, 1, 1), S("COMBIN", f_combin, 2, 2), X("COMBINA", f_combina, 2, 2),
  S("PERMUT", f_permut, 2, 2), X("PERMUTATIONA", f_permutationa, 2, 2), {"MULTINOMIAL", f_multinomial, 1, 255, "r", 0},
  {"GCD", f_gcd, 1, 255, "r", 0}, {"LCM", f_lcm, 1, 255, "r", 0}, S("RAND", f_rand, 0, 0), S("RANDBETWEEN", f_randbetween, 2, 2),
  {"MMULT", f_mmult, 2, 2, "a", 0}, {"MDETERM", f_mdeterm, 1, 1, "a", 0}, {"MINVERSE", f_minverse, 1, 1, "a", 0},
  X("MUNIT", f_munit, 1, 1), {"SERIESSUM", f_seriessum, 4, 4, "sssr", 0}, X("BASE", f_base, 2, 3), X("DECIMAL", f_decimal, 2, 2),
  S("BIN2DEC", f_bin2dec, 1, 1), S("BIN2HEX", f_bin2hex, 1, 2), S("BIN2OCT", f_bin2oct, 1, 2), S("OCT2DEC", f_oct2dec, 1, 1),
  S("OCT2BIN", f_oct2bin, 1, 2), S("OCT2HEX", f_oct2hex, 1, 2), S("HEX2DEC", f_hex2dec, 1, 1), S("HEX2BIN", f_hex2bin, 1, 2),
  S("HEX2OCT", f_hex2oct, 1, 2), S("DEC2BIN", f_dec2bin, 1, 2), S("DEC2OCT", f_dec2oct, 1, 2), S("DEC2HEX", f_dec2hex, 1, 2),
  X("BITAND", f_bitand, 2, 2), X("BITOR", f_bitor, 2, 2), X("BITXOR", f_bitxor, 2, 2), X("BITLSHIFT", f_bitlshift, 2, 2),
  X("BITRSHIFT", f_bitrshift, 2, 2), S("DELTA", f_delta, 1, 2), S("GESTEP", f_gestep, 1, 2),
  S("ROMAN", f_roman, 1, 2), X("ARABIC", f_arabic, 1, 1),
  {NULL}};

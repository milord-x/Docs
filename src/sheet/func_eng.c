#include "func.h"
#include <complex.h>
#undef I

typedef double complex Cx;
typedef struct { Cx z; char unit;  } Cnum;

static gboolean cx_parse(const char *s, Cnum *o) {
  double part[2] = {0, 0};
  gboolean seen[2] = {FALSE, FALSE};
  o->unit = 0;
  if (!*s) { o->z = 0; return TRUE; }
  for (int k = 0; *s; k++) {
    double sign = 1, v = 1;
    char *e = (char *)s;
    if (k && *s != '+' && *s != '-') return FALSE;
    if (*s == '+' || *s == '-') { sign = *s == '-' ? -1 : 1; s++; }
    if (g_ascii_isdigit(*s) || *s == '.' || *s == ',') {
      char buf[64];
      gsize n = 0;
      for (const char *p = s; *p && n < sizeof buf - 1; p++) {
        if (!(g_ascii_isdigit(*p) || *p == '.' || *p == ',' || *p == 'e' || *p == 'E' || ((*p == '+' || *p == '-') && (p[-1] == 'e' || p[-1] == 'E')))) break;
        buf[n++] = *p == ',' ? '.' : *p;
      }
      buf[n] = 0;
      v = g_ascii_strtod(buf, &e);
      if (e == buf) return FALSE;
      s += e - buf;
    } else if (*s != 'i' && *s != 'j') return FALSE;
    int im = *s == 'i' || *s == 'j';
    if (im) { if (o->unit && o->unit != *s) return FALSE; o->unit = *s++; }
    if (seen[im]) return FALSE;
    seen[im] = TRUE;
    part[im] = sign * v;
  }
  o->z = CMPLX(part[0], part[1]);
  return TRUE;
}
static gboolean cx_arg(Ctx *x, const V *v, Cnum *c, V *o) {
  if (v->t == SH_ERR) { *o = *v; return FALSE; }
  if (v->t == SH_BOOL) { *o = v_e(E_VALUE); return FALSE; }
  if (v->t == SH_NUM || v->t == SH_EMPTY || v->t == V_MISS) { c->z = v->t == SH_NUM ? v->n : 0; c->unit = 0; return TRUE; }
  const char *e = NULL, *s = to_str(x, v, &e);
  if (!cx_parse(s, c)) { *o = v_e(E_NUM); return FALSE; }
  return TRUE;
}
static V cx_text(Ctx *x, Cx z, char unit) {
  double re = creal(z), im = cimag(z);
  if (!isfinite(re) || !isfinite(im)) return v_e(E_NUM);
  char a[40], b[40];
  num_to_str(re, a);
  num_to_str(fabs(im), b);
  if (im == 0) return v_s(x_strndup(x, a, strlen(a)));
  gboolean one = !strcmp(b, "1");
  return v_s(x_printf(x, "%s%s%s%c", re == 0 ? "" : a, im < 0 ? "-" : re == 0 ? "" : "+", one ? "" : b, unit ? unit : 'i'));
}
FN(f_complex) {
  NUM(0, re); NUM(1, im); OPTS(2, u, "i");
  FAIL_IF(strcmp(u, "i") && strcmp(u, "j") && *u, E_VALUE);
  *o = cx_text(x, CMPLX(re, im), *u);
}

enum { C_ABS, C_IM, C_ARG, C_RE };
static void cx_part(Ctx *x, V *a, V *o, int what) {
  Cnum c;
  if (!cx_arg(x, a, &c, o)) return;
  FAIL_IF(what == C_ARG && c.z == 0, E_DIV0);
  *o = v_n(what == C_ABS ? cabs(c.z) : what == C_IM ? cimag(c.z) : what == C_RE ? creal(c.z) : carg(c.z));
}
FN(f_imabs) { cx_part(x, a, o, C_ABS); }
FN(f_imaginary) { cx_part(x, a, o, C_IM); }
FN(f_imargument) { cx_part(x, a, o, C_ARG); }
FN(f_imreal) { cx_part(x, a, o, C_RE); }

static Cx z_cos(Cx z) { return ccos(z); }
static Cx z_cot(Cx z) { return ccos(z) / csin(z); }
static Cx z_csc(Cx z) { return 1 / csin(z); }
static Cx z_csch(Cx z) { return 1 / csinh(z); }
static Cx z_sec(Cx z) { return 1 / ccos(z); }
static Cx z_sech(Cx z) { return 1 / ccosh(z); }
static Cx z_log10(Cx z) { return clog(z) / M_LN10; }
static Cx z_log2(Cx z) { return clog(z) / M_LN2; }
static void cx_map(Ctx *x, V *a, V *o, Cx (*f)(Cx), gboolean no_zero) {
  Cnum c;
  if (!cx_arg(x, a, &c, o)) return;
  FAIL_IF(no_zero && c.z == 0, E_NUM);
  *o = cx_text(x, f(c.z), c.unit);
}
#define CX(name, fn, nz) FN(name) { cx_map(x, a, o, fn, nz); }
CX(f_imconjugate, conj, 0) CX(f_imcos, z_cos, 0) CX(f_imcosh, ccosh, 0) CX(f_imcot, z_cot, 1) CX(f_imcsc, z_csc, 1) CX(f_imcsch, z_csch, 1)
CX(f_imexp, cexp, 0) CX(f_imln, clog, 1) CX(f_imlog10, z_log10, 1) CX(f_imlog2, z_log2, 1) CX(f_imsec, z_sec, 0) CX(f_imsech, z_sech, 0)
CX(f_imsin, csin, 0) CX(f_imsinh, csinh, 0) CX(f_imsqrt, csqrt, 0) CX(f_imtan, ctan, 0)

static void cx_two(Ctx *x, V *a, V *o, gboolean div) {
  Cnum p, q;
  if (!cx_arg(x, &a[0], &p, o) || !cx_arg(x, &a[1], &q, o)) return;
  FAIL_IF(p.unit && q.unit && p.unit != q.unit, E_VALUE);
  FAIL_IF(div && q.z == 0, E_NUM);
  *o = cx_text(x, div ? p.z / q.z : p.z - q.z, p.unit ? p.unit : q.unit);
}
FN(f_imdiv) { cx_two(x, a, o, TRUE); }
FN(f_imsub) { cx_two(x, a, o, FALSE); }
FN(f_impower) {
  Cnum c;
  if (!cx_arg(x, &a[0], &c, o)) return;
  NUM(1, p);
  FAIL_IF(c.z == 0 && p <= 0, E_NUM);
  if (c.z == 0) RET(v_s("0"));
  double r = pow(cabs(c.z), p), t = p * carg(c.z);
  *o = cx_text(x, CMPLX(r * cos(t), r * sin(t)), c.unit);
}
typedef struct { Cx z; char unit; gboolean mul; V err; int n; } Fold;
static gboolean cx_each(Ctx *x, const V *v, int from, gpointer data) {
  Fold *f = data;
  Cnum c;
  V e = {0};
  if (!cx_arg(x, v, &c, &e)) { f->err = e; return FALSE; }
  if (c.unit && f->unit && c.unit != f->unit) { f->err = v_e(E_VALUE); return FALSE; }
  if (c.unit) f->unit = c.unit;
  f->z = f->mul ? f->z * c.z : f->z + c.z;
  f->n++;
  return TRUE;
}
static void cx_fold(Ctx *x, int n, V *a, V *o, gboolean mul) {
  Fold f = {.z = mul ? 1 : 0, .mul = mul};
  for (int i = 0; i < n && f.err.t != SH_ERR && !x->abort; i++) x_each(x, &a[i], cx_each, &f);
  *o = f.err.t == SH_ERR ? f.err : cx_text(x, f.n ? f.z : 0, f.unit);
}
FN(f_improduct) { cx_fold(x, n, a, o, TRUE); }
FN(f_imsum) { cx_fold(x, n, a, o, FALSE); }

static double bessel_i(double v, int k) {
  double h = v / 2, t = 1, s;
  for (int i = 1; i <= k; i++) t *= h / i;
  s = t;
  for (int i = 1; i < 2000; i++) { t *= h * h / ((double)i * (i + k)); s += t; if (fabs(t) < fabs(s) * 1e-17) break; }
  return s;
}
static double bessel_k(double v, int k) {
  double s = 0.5 * exp(-v), h = 0.0625;
  for (int i = 1; i < 2000; i++) {
    double t = i * h, e = -v * cosh(t);
    double q = 0.5 * (exp(e + k * t) + exp(e - k * t));
    s += q;
    if (e + k * t < -745 && v * sinh(t) > k) break;
  }
  return s * h;
}
static void bessel(Ctx *x, V *a, V *o, char kind) {
  NUM(0, v); NUM(1, k);
  k = trunc(k);
  FAIL_IF(k < 0 || k > 1e6 || ((kind == 'K' || kind == 'Y') && v <= 0), E_NUM);
  int q = (int)k;
  FAIL_IF((kind == 'I' || kind == 'K') && q > 5000, E_NUM);
  *o = v_n(kind == 'J' ? jn(q, v) : kind == 'Y' ? yn(q, v) : kind == 'I' ? bessel_i(v, q) : bessel_k(v, q));
}
FN(f_besseli) { bessel(x, a, o, 'I'); }
FN(f_besselj) { bessel(x, a, o, 'J'); }
FN(f_besselk) { bessel(x, a, o, 'K'); }
FN(f_bessely) { bessel(x, a, o, 'Y'); }

typedef struct { const char *name; char group; double f; int si; } Unit;
#define IN 0.0254
#define FT 0.3048
#define YD 0.9144
#define MI 1609.344
#define NMI 1852.0
#define LY 9.4607304725808e15
#define PICA (0.0254 / 72)
#define GAL 3.785411784e-3
#define UKGAL 4.54609e-3
static const Unit units[] = {
  {"g", 'm', 1, 1}, {"sg", 'm', 14593.902937206364, 0}, {"lbm", 'm', 453.59237, 0}, {"u", 'm', 1.66053906660e-24, 1}, {"ozm", 'm', 28.349523125, 0},
  {"grain", 'm', 0.06479891, 0}, {"cwt", 'm', 45359.237, 0}, {"shweight", 'm', 45359.237, 0}, {"uk_cwt", 'm', 50802.34544, 0}, {"lcwt", 'm', 50802.34544, 0},
  {"hweight", 'm', 50802.34544, 0}, {"stone", 'm', 6350.29318, 0}, {"ton", 'm', 907184.74, 0}, {"uk_ton", 'm', 1016046.9088, 0}, {"LTON", 'm', 1016046.9088, 0}, {"brton", 'm', 1016046.9088, 0},
  {"m", 'd', 1, 1}, {"mi", 'd', MI, 0}, {"Nmi", 'd', NMI, 0}, {"in", 'd', IN, 0}, {"ft", 'd', FT, 0}, {"yd", 'd', YD, 0}, {"ang", 'd', 1e-10, 1}, {"ell", 'd', 1.143, 0},
  {"ly", 'd', LY, 1}, {"parsec", 'd', 3.0856775814913673e16, 1}, {"pc", 'd', 3.0856775814913673e16, 1}, {"Picapt", 'd', PICA, 0}, {"Pica", 'd', PICA, 0}, {"pica", 'd', IN / 6, 0}, {"survey_mi", 'd', 6336000.0 / 3937, 0},
  {"yr", 't', 31557600, 0}, {"day", 't', 86400, 0}, {"d", 't', 86400, 0}, {"hr", 't', 3600, 0}, {"mn", 't', 60, 0}, {"min", 't', 60, 0}, {"sec", 't', 1, 1}, {"s", 't', 1, 1},
  {"Pa", 'p', 1, 1}, {"p", 'p', 1, 1}, {"atm", 'p', 101325, 1}, {"at", 'p', 101325, 1}, {"mmHg", 'p', 133.322, 1}, {"psi", 'p', 6894.757293168361, 0}, {"Torr", 'p', 101325.0 / 760, 0},
  {"N", 'f', 1, 1}, {"dyn", 'f', 1e-5, 1}, {"dy", 'f', 1e-5, 1}, {"lbf", 'f', 4.4482216152605, 0}, {"pond", 'f', 9.80665e-3, 1},
  {"J", 'e', 1, 1}, {"e", 'e', 1e-7, 1}, {"c", 'e', 4.184, 1}, {"cal", 'e', 4.1868, 1}, {"eV", 'e', 1.602176634e-19, 1}, {"ev", 'e', 1.602176634e-19, 1}, {"HPh", 'e', 2684519.537696173, 0},
  {"hh", 'e', 2684519.537696173, 0}, {"Wh", 'e', 3600, 1}, {"wh", 'e', 3600, 1}, {"flb", 'e', 1.3558179483314004, 0}, {"BTU", 'e', 1055.05585262, 0}, {"btu", 'e', 1055.05585262, 0},
  {"HP", 'w', 745.6998715822702, 0}, {"h", 'w', 745.6998715822702, 0}, {"PS", 'w', 735.49875, 0}, {"W", 'w', 1, 1}, {"w", 'w', 1, 1},
  {"T", 'g', 1, 1}, {"ga", 'g', 1e-4, 1},
  {"C", 'T', 0, 0}, {"cel", 'T', 0, 0}, {"F", 'T', 1, 0}, {"fah", 'T', 1, 0}, {"K", 'T', 2, 1}, {"kel", 'T', 2, 1}, {"Rank", 'T', 3, 0}, {"Reau", 'T', 4, 0},
  {"tsp", 'v', GAL / 768, 0}, {"tspm", 'v', 5e-6, 0}, {"tbs", 'v', GAL / 256, 0}, {"oz", 'v', GAL / 128, 0}, {"cup", 'v', GAL / 16, 0}, {"pt", 'v', GAL / 8, 0}, {"us_pt", 'v', GAL / 8, 0},
  {"uk_pt", 'v', UKGAL / 8, 0}, {"qt", 'v', GAL / 4, 0}, {"uk_qt", 'v', UKGAL / 4, 0}, {"gal", 'v', GAL, 0}, {"uk_gal", 'v', UKGAL, 0}, {"l", 'v', 1e-3, 1}, {"L", 'v', 1e-3, 1}, {"lt", 'v', 1e-3, 1},
  {"ang3", 'v', 1e-30, 3}, {"ang^3", 'v', 1e-30, 3}, {"barrel", 'v', 42 * GAL, 0}, {"bushel", 'v', 0.03523907016688, 0}, {"ft3", 'v', FT * FT * FT, 0}, {"ft^3", 'v', FT * FT * FT, 0},
  {"in3", 'v', IN * IN * IN, 0}, {"in^3", 'v', IN * IN * IN, 0}, {"ly3", 'v', LY * LY * LY, 0}, {"ly^3", 'v', LY * LY * LY, 0}, {"m3", 'v', 1, 3}, {"m^3", 'v', 1, 3}, {"mi3", 'v', MI * MI * MI, 0}, {"mi^3", 'v', MI * MI * MI, 0},
  {"yd3", 'v', YD * YD * YD, 0}, {"yd^3", 'v', YD * YD * YD, 0}, {"Nmi3", 'v', NMI * NMI * NMI, 0}, {"Nmi^3", 'v', NMI * NMI * NMI, 0}, {"Picapt3", 'v', PICA * PICA * PICA, 0}, {"Picapt^3", 'v', PICA * PICA * PICA, 0},
  {"Pica3", 'v', PICA * PICA * PICA, 0}, {"Pica^3", 'v', PICA * PICA * PICA, 0}, {"GRT", 'v', 100 * FT * FT * FT, 0}, {"regton", 'v', 100 * FT * FT * FT, 0}, {"MTON", 'v', 40 * FT * FT * FT, 0},
  {"uk_acre", 'a', 4046.8564224, 0}, {"us_acre", 'a', 4046.872609874252, 0}, {"ang2", 'a', 1e-20, 2}, {"ang^2", 'a', 1e-20, 2}, {"ar", 'a', 100, 1}, {"ft2", 'a', FT * FT, 0}, {"ft^2", 'a', FT * FT, 0},
  {"ha", 'a', 1e4, 0}, {"in2", 'a', IN * IN, 0}, {"in^2", 'a', IN * IN, 0}, {"ly2", 'a', LY * LY, 0}, {"ly^2", 'a', LY * LY, 0}, {"m2", 'a', 1, 2}, {"m^2", 'a', 1, 2}, {"Morgen", 'a', 2500, 0},
  {"mi2", 'a', MI * MI, 0}, {"mi^2", 'a', MI * MI, 0}, {"Nmi2", 'a', NMI * NMI, 0}, {"Nmi^2", 'a', NMI * NMI, 0}, {"Picapt2", 'a', PICA * PICA, 0}, {"Picapt^2", 'a', PICA * PICA, 0},
  {"Pica2", 'a', PICA * PICA, 0}, {"Pica^2", 'a', PICA * PICA, 0}, {"yd2", 'a', YD * YD, 0}, {"yd^2", 'a', YD * YD, 0},
  {"bit", 'b', 1, 4}, {"byte", 'b', 8, 4},
  {"admkn", 's', 1853.184 / 3600, 0}, {"kn", 's', NMI / 3600, 0}, {"m/h", 's', 1.0 / 3600, 1}, {"m/hr", 's', 1.0 / 3600, 1}, {"m/s", 's', 1, 1}, {"m/sec", 's', 1, 1}, {"mph", 's', MI / 3600, 0}};

static const Unit *find_unit(const char *s, double *f) {
  *f = 1;
  for (guint i = 0; i < G_N_ELEMENTS(units); i++) if (!strcmp(units[i].name, s)) return &units[i];
  static const struct { const char *p; double f; gboolean bin; } pre[] = {
    {"Yi", 0x1p80, 1}, {"Zi", 0x1p70, 1}, {"Ei", 0x1p60, 1}, {"Pi", 0x1p50, 1}, {"Ti", 0x1p40, 1}, {"Gi", 0x1p30, 1}, {"Mi", 0x1p20, 1}, {"ki", 0x1p10, 1},
    {"da", 1e1, 0}, {"Y", 1e24, 0}, {"Z", 1e21, 0}, {"E", 1e18, 0}, {"P", 1e15, 0}, {"T", 1e12, 0}, {"G", 1e9, 0}, {"M", 1e6, 0}, {"k", 1e3, 0}, {"h", 1e2, 0}, {"e", 1e1, 0},
    {"d", 1e-1, 0}, {"c", 1e-2, 0}, {"m", 1e-3, 0}, {"u", 1e-6, 0}, {"n", 1e-9, 0}, {"p", 1e-12, 0}, {"f", 1e-15, 0}, {"a", 1e-18, 0}, {"z", 1e-21, 0}, {"y", 1e-24, 0}};
  for (guint k = 0; k < G_N_ELEMENTS(pre); k++) {
    if (!g_str_has_prefix(s, pre[k].p)) continue;
    const char *rest = s + strlen(pre[k].p);
    for (guint i = 0; i < G_N_ELEMENTS(units); i++) {
      const Unit *u = &units[i];
      if (!u->si || strcmp(u->name, rest) || (pre[k].bin && u->si != 4)) continue;
      *f = u->si == 2 ? pre[k].f * pre[k].f : u->si == 3 ? pre[k].f * pre[k].f * pre[k].f : pre[k].f;
      return u;
    }
  }
  return NULL;
}
static double to_kelvin(double v, int u) { return u == 0 ? v + 273.15 : u == 1 ? (v + 459.67) / 1.8 : u == 3 ? v / 1.8 : u == 4 ? v * 1.25 + 273.15 : v; }
static double from_kelvin(double v, int u) { return u == 0 ? v - 273.15 : u == 1 ? v * 1.8 - 459.67 : u == 3 ? v * 1.8 : u == 4 ? (v - 273.15) / 1.25 : v; }
FN(f_convert) {
  NUM(0, v); STR(1, from); STR(2, to);
  double p, q;
  const Unit *f = find_unit(from, &p), *t = find_unit(to, &q);
  FAIL_IF(!f || !t || f->group != t->group, E_NA);
  if (f->group == 'T') { if (f == t && p == q) RET(v_n(v)); RET(v_n(fx_round(from_kelvin(to_kelvin(v * p, (int)f->f), (int)t->f) / q, 12, 0))); }
  *o = v_n(f->f * p == t->f * q ? v : v * (f->f * p) / (t->f * q));
}

#define C(name, fn) {name, fn, 1, 1, "s"}
const FnDef fx_complex[] = {
  {"COMPLEX", f_complex, 2, 3, "s"}, C("IMABS", f_imabs), C("IMAGINARY", f_imaginary), C("IMARGUMENT", f_imargument), C("IMREAL", f_imreal),
  C("IMCONJUGATE", f_imconjugate), C("IMCOS", f_imcos), C("IMEXP", f_imexp), C("IMLN", f_imln), C("IMLOG10", f_imlog10), C("IMLOG2", f_imlog2),
  C("IMSIN", f_imsin), C("IMSQRT", f_imsqrt), {"IMDIV", f_imdiv, 2, 2, "s"}, {"IMSUB", f_imsub, 2, 2, "s"}, {"IMPOWER", f_impower, 2, 2, "s"},
  {"IMPRODUCT", f_improduct, 1, 255, "r"}, {"IMSUM", f_imsum, 1, 255, "r"},
#define CN(name, fn) {name, fn, 1, 1, "s", FX_XLFN}
  CN("IMCOSH", f_imcosh), CN("IMCOT", f_imcot), CN("IMCSC", f_imcsc), CN("IMCSCH", f_imcsch), CN("IMSEC", f_imsec), CN("IMSECH", f_imsech),
  CN("IMSINH", f_imsinh), CN("IMTAN", f_imtan),
  {"BESSELI", f_besseli, 2, 2, "s"}, {"BESSELJ", f_besselj, 2, 2, "s"}, {"BESSELK", f_besselk, 2, 2, "s"}, {"BESSELY", f_bessely, 2, 2, "s"},
  {"CONVERT", f_convert, 3, 3, "s"}, {NULL}};

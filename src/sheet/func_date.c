#include "func.h"

#define D1904 (x->book->date1904)
#define MAX_SERIAL (2958465 - (D1904 ? 1462 : 0))

static int month_word(const char *s) {
  static const char *const en[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
  static const char *const ru[] = {"янв", "фев", "мар", "апр", "ма", "июн", "июл", "авг", "сен", "окт", "ноя", "дек"};
  for (int i = 0; i < 12; i++) if (g_str_has_prefix(s, en[i]) || (g_str_has_prefix(s, ru[i]) && (i != 4 || g_str_has_prefix(s, "май") || g_str_has_prefix(s, "мая")))) return i + 1;
  return 0;
}

static gboolean parse_clock(char *s, double *frac) {
  char *colon = strchr(s, ':');
  *frac = 0;
  if (!colon) return TRUE;
  char *b = colon, *e;
  while (b > s && g_ascii_isdigit(b[-1])) b--;
  long h = strtol(b, &e, 10), m = 0;
  double sec = 0;
  if (b == colon || e != colon || !g_ascii_isdigit(colon[1])) return FALSE;
  m = strtol(colon + 1, &e, 10);
  if (*e == ':') { if (!g_ascii_isdigit(e[1])) return FALSE; sec = g_ascii_strtod(e + 1, &e); }
  while (*e == ' ') e++;
  if (!g_ascii_strcasecmp(e, "am") || !g_ascii_strcasecmp(e, "pm")) {
    if (h < 1 || h > 12) return FALSE;
    h = h % 12 + (g_ascii_tolower(*e) == 'p' ? 12 : 0);
  } else if (*e) return FALSE;
  if (h > 9999 || m > 59 || sec >= 60) return FALSE;
  *frac = (h * 3600 + m * 60 + sec) / 86400;
  *b = 0;
  g_strchomp(s);
  return TRUE;
}

static int month_days(int y, int m) {
  static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0) ? 29 : d[m - 1];
}

gboolean fx_parse_date(const char *s, gboolean d1904, double *out) {
  char *low = g_utf8_strdown(s, -1), *t = g_strstrip(low);
  double frac;
  long num[3];
  int nn = 0, month = 0, at = 0;
  gboolean colon = strchr(t, ':') != NULL, ok = parse_clock(t, &frac), clock = ok && colon, word = FALSE;
  char sep[2] = {0}, prev = 0;
  for (char *p = t; ok && *p;) {
    if (g_ascii_isdigit(*p)) {
      if (nn == 3) ok = FALSE;
      else {
        if (nn) sep[nn - 1] = prev;
        num[nn++] = strtol(p, &p, 10);
        prev = 0;
      }
    } else if (g_ascii_isalpha(*p) || (*p & 0x80)) {
      int m = month_word(p);
      if (m) { if (month) ok = FALSE; month = m; at = nn; }
      else if (!(month && g_str_has_prefix(p, "г"))) ok = FALSE;
      word = TRUE;
      while (g_ascii_isalpha(*p) || (*p & 0x80)) p++;
    } else if (strchr(" -/.,", *p)) prev = prev ? '?' : *p, p++;
    else ok = FALSE;
  }
  int y = 0, d = 0;
  if (ok && !*t && clock) { g_free(low); *out = frac; return TRUE; }
  if (ok && month) {
    GDateTime *now = g_date_time_new_now_local();
    int year = g_date_time_get_year(now);
    g_date_time_unref(now);
    if (nn == 2 && at == 1 && num[0] > 31) { y = num[0]; d = num[1]; }
    else if (nn == 2) { d = num[0]; y = num[1]; }
    else if (nn == 1 && num[0] > 31) { y = num[0]; d = 1; }
    else if (nn == 1) { d = num[0]; y = year; }
    else ok = FALSE;
  } else if (ok && nn == 3 && !word && sep[0] == sep[1] && strchr("-/.", sep[0])) {
    gboolean mdy = num[1] > 12 || (od_lang() == OD_LANG_EN && sep[0] != '.' && num[0] <= 12);
    if (num[0] > 31) { y = num[0]; month = num[1]; d = num[2]; }
    else if (mdy) { month = num[0]; d = num[1]; y = num[2]; }
    else { d = num[0]; month = num[1]; y = num[2]; }
  } else ok = FALSE;
  g_free(low);
  if (y < 30) y += 2000;
  else if (y < 100) y += 1900;
  if (!ok || y < 1900 || y > 9999 || month < 1 || month > 12 || d < 1 || d > month_days(y, month)) return FALSE;
  *out = sh_ymd_to_serial(y, month, d, d1904) + frac;
  return TRUE;
}

static gboolean serial(Ctx *x, const V *v, double *d, V *o) {
  if (!fx_num(x, v, d, o)) return FALSE;
  if (*d < 0 || *d >= MAX_SERIAL + 1) { *o = v_e(E_NUM); return FALSE; }
  return TRUE;
}
#define DATE(i, var) double var; if (!serial(x, &a[i], &var, o)) return; var = floor(var)
static void ymd(Ctx *x, double s, int *y, int *m, int *d) { sh_serial_to_ymd(floor(s), D1904, y, m, d, NULL, NULL, NULL); }

static double make_date(Ctx *x, double y, double m, double d) {
  double k = y * 12 + m - 1, yy = floor(k / 12);
  if (yy < 1900 - 1 || yy > 10000) return -1;
  return sh_ymd_to_serial((int)yy, (int)(k - yy * 12) + 1, 1, D1904) + d - 1;
}
static V date_value(Ctx *x, double s) { return s < 0 || s > MAX_SERIAL ? v_e(E_NUM) : v_n(s); }

FN(f_date) {
  NUM(0, y); NUM(1, m); NUM(2, d);
  y = trunc(y); m = trunc(m); d = trunc(d);
  FAIL_IF(y < 0 || y > 9999 || fabs(m) > 1e6 || fabs(d) > 1e7, E_NUM);
  if (y < (D1904 ? 1904 : 1900)) y += 1900;
  *o = date_value(x, make_date(x, y, m, d));
}
FN(f_year) { DATE(0, s); int y; ymd(x, s, &y, NULL, NULL); *o = v_n(y); }
FN(f_month) { DATE(0, s); int m; ymd(x, s, NULL, &m, NULL); *o = v_n(m); }
FN(f_day) { DATE(0, s); int d; ymd(x, s, NULL, NULL, &d); *o = v_n(d); }
static void clock_part(Ctx *x, V *a, V *o, int div, int mod) {
  double s;
  if (!serial(x, &a[0], &s, o)) return;
  long t = (long)floor((s - floor(s)) * 86400 + 0.5) % 86400;
  *o = v_n(t / div % mod);
}
FN(f_hour) { clock_part(x, a, o, 3600, 24); }
FN(f_minute) { clock_part(x, a, o, 60, 60); }
FN(f_second) { clock_part(x, a, o, 1, 60); }
FN(f_time) {
  NUM(0, h); NUM(1, m); NUM(2, s);
  FAIL_IF(fabs(h) > 32767 || fabs(m) > 32767 || fabs(s) > 32767, E_NUM);
  double t = trunc(h) * 3600 + trunc(m) * 60 + trunc(s);
  FAIL_IF(t < 0, E_NUM);
  *o = v_n(fmod(t, 86400) / 86400);
}
FN(f_today) { *o = v_n(floor(x_now(x))); }
FN(f_now) { *o = v_n(x_now(x)); }
FN(f_datevalue) {
  FAIL_IF(a[0].t != SH_STR, a[0].t == SH_ERR ? a[0].s : E_VALUE);
  double d;
  FAIL_IF(!fx_parse_date(a[0].s, D1904, &d), E_VALUE);
  *o = v_n(floor(d));
}
FN(f_timevalue) {
  FAIL_IF(a[0].t != SH_STR, a[0].t == SH_ERR ? a[0].s : E_VALUE);
  double d;
  FAIL_IF(!fx_parse_date(a[0].s, D1904, &d), E_VALUE);
  *o = v_n(d - floor(d));
}

static int wday(Ctx *x, double s) { return (int)fmod(floor(s) + (D1904 ? 1462 : 0) + 6, 7); }
FN(f_weekday) {
  DATE(0, s); OPT(1, t, 1);
  int w = wday(x, s), k = (int)t;
  if (k == 1) *o = v_n(w + 1);
  else if (k == 2) *o = v_n((w + 6) % 7 + 1);
  else if (k == 3) *o = v_n((w + 6) % 7);
  else if (k >= 11 && k <= 17) *o = v_n((w - (k - 10) + 7) % 7 + 1);
  else *o = v_e(E_NUM);
}
static int iso_week(Ctx *x, double s) {
  double thu = s - (wday(x, s) + 6) % 7 + 3;
  int y;
  if (thu < 1) return 52;
  ymd(x, thu, &y, NULL, NULL);
  return (int)((thu - make_date(x, y, 1, 1)) / 7) + 1;
}
FN(f_isoweeknum) { DATE(0, s); *o = v_n(iso_week(x, s)); }
FN(f_weeknum) {
  DATE(0, s); OPT(1, t, 1);
  int k = (int)t, first, y;
  if (k == 21) RET(v_n(iso_week(x, s)));
  if (k == 1 || k == 17) first = 0;
  else if (k == 2) first = 1;
  else if (k >= 11 && k <= 16) first = k - 10;
  else RET(v_e(E_NUM));
  ymd(x, s, &y, NULL, NULL);
  double jan = make_date(x, y, 1, 1);
  *o = v_n((int)((s - jan + (wday(x, jan) - first + 7) % 7) / 7) + 1);
}

static void add_months(Ctx *x, V *a, V *o, gboolean end) {
  DATE(0, s); NUM(1, k);
  FAIL_IF(fabs(k) > 1e6, E_NUM);
  int y, m, d;
  ymd(x, s, &y, &m, &d);
  double first = make_date(x, y, m + trunc(k), 1), next = make_date(x, y, m + trunc(k) + 1, 1);
  FAIL_IF(first < 0 || next < 0, E_NUM);
  *o = date_value(x, end ? next - 1 : MIN(first + d - 1, next - 1));
}
FN(f_edate) { add_months(x, a, o, FALSE); }
FN(f_eomonth) { add_months(x, a, o, TRUE); }

FN(f_days) { NUM(0, e); NUM(1, s); FAIL_IF(s < 0 || e < 0 || s > MAX_SERIAL + 1 || e > MAX_SERIAL + 1, E_NUM); *o = v_n(floor(e) - floor(s)); }

FN(f_datedif) {
  DATE(0, s); DATE(1, e); STR(2, u);
  FAIL_IF(s > e, E_NUM);
  int y1, m1, d1, y2, m2, d2;
  ymd(x, s, &y1, &m1, &d1);
  ymd(x, e, &y2, &m2, &d2);
  int months = (y2 - y1) * 12 + m2 - m1 - (d2 < d1);
  if (text_eq(u, "d")) *o = v_n(e - s);
  else if (text_eq(u, "m")) *o = v_n(months);
  else if (text_eq(u, "y")) *o = v_n(months / 12);
  else if (text_eq(u, "ym")) *o = v_n(months % 12);
  else if (text_eq(u, "md")) *o = v_n(d2 >= d1 ? d2 - d1 : e - make_date(x, y2, m2 - 1, d1));
  else if (text_eq(u, "yd")) {
    double k = make_date(x, y1, m2, d2);
    *o = v_n((k >= s ? k : make_date(x, y1 + 1, m2, d2)) - s);
  } else *o = v_e(E_NUM);
}

static double days360(Ctx *x, double s, double e, gboolean eu, gboolean feb) {
  int y1, m1, d1, y2, m2, d2;
  ymd(x, s, &y1, &m1, &d1);
  ymd(x, e, &y2, &m2, &d2);
  if (eu) { d1 = MIN(d1, 30); d2 = MIN(d2, 30); }
  else {
    gboolean last = m1 == 2 && d1 == month_days(y1, 2);
    if (feb && last && m2 == 2 && d2 == month_days(y2, 2)) d2 = 30;
    if (last) d1 = 30;
    if (d2 == 31 && d1 >= 30) d2 = 30;
    d1 = MIN(d1, 30);
  }
  return (y2 - y1) * 360 + (m2 - m1) * 30 + d2 - d1;
}
FN(f_days360) { DATE(0, s); DATE(1, e); FLAG(2, eu, FALSE); *o = v_n(days360(x, s, e, eu, FALSE)); }
FN(f_yearfrac) {
  DATE(0, s); DATE(1, e); OPT(2, b, 0);
  b = trunc(b);
  FAIL_IF(b < 0 || b > 4, E_NUM);
  if (s > e) { double t = s; s = e; e = t; }
  if (b == 0 || b == 4) RET(v_n(days360(x, s, e, b == 4, TRUE) / 360));
  if (b != 1) RET(v_n((e - s) / (b == 2 ? 360 : 365)));
  int y1, m1, d1, y2, m2, d2;
  ymd(x, s, &y1, &m1, &d1);
  ymd(x, e, &y2, &m2, &d2);
  double len;
  if (y1 == y2 || (y2 == y1 + 1 && (m1 > m2 || (m1 == m2 && d1 >= d2)))) {
    gboolean leap;
    if (y1 == y2) leap = month_days(y1, 2) == 29;
    else leap = (month_days(y1, 2) == 29 && (m1 < 3)) || (month_days(y2, 2) == 29 && (m2 > 2 || (m2 == 2 && d2 == 29)));
    len = leap ? 366 : 365;
  } else len = (make_date(x, y2 + 1, 1, 1) - make_date(x, y1, 1, 1)) / (y2 - y1 + 1);
  *o = v_n((e - s) / len);
}

static gboolean holiday_each(Ctx *x, const V *v, int from, gpointer data) {
  double d;
  if (!to_num(v, D1904, &d)) nums_add(x, data, floor(d));
  return TRUE;
}
static int cmp_d(const void *a, const void *b) {
  double p = *(const double *)a, q = *(const double *)b;
  return (p > q) - (p < q);
}
typedef struct { gboolean off[7];  int work; Nums h; } Week;

static gboolean week(Ctx *x, int n, V *a, int iw, int ih, Week *w, V *o) {
  memset(w, 0, sizeof *w);
  w->off[0] = w->off[6] = TRUE;
  if (iw && GIVEN(iw)) {
    V v = a[iw];
    if (v.t == SH_ERR) { *o = v; return FALSE; }
    memset(w->off, 0, sizeof w->off);
    if (v.t == SH_STR) {
      if (strlen(v.s) != 7 || strspn(v.s, "01") != 7) { *o = v_e(E_VALUE); return FALSE; }
      for (int i = 0; i < 7; i++) w->off[(i + 1) % 7] = v.s[i] == '1';
    } else {
      int k = v.t == SH_EMPTY ? 1 : (int)v.n;
      if (k >= 1 && k <= 7) w->off[(k + 5) % 7] = w->off[(k + 6) % 7] = TRUE;
      else if (k >= 11 && k <= 17) w->off[k - 11] = TRUE;
      else { *o = v_e(E_NUM); return FALSE; }
    }
  }
  for (int i = 0; i < 7; i++) w->work += !w->off[i];
  if (ih < n && a[ih].t == SH_ERR) { *o = a[ih]; return FALSE; }
  if (GIVEN(ih)) x_each(x, &a[ih], holiday_each, &w->h);
  if (w->h.n) {
    qsort(w->h.v, w->h.n, sizeof(double), cmp_d);
    int k = 0;
    for (int i = 0; i < w->h.n; i++)
      if (!w->off[wday(x, w->h.v[i])] && (!k || w->h.v[k - 1] != w->h.v[i])) w->h.v[k++] = w->h.v[i];
    w->h.n = k;
  }
  return TRUE;
}
static void networkdays(Ctx *x, int n, V *a, V *o, int iw, int ih) {
  DATE(0, s); DATE(1, e);
  Week w;
  if (!week(x, n, a, iw, ih, &w, o)) return;
  double sign = 1;
  if (s > e) { double t = s; s = e; e = t; sign = -1; }
  double weeks = floor((e - s + 1) / 7), cnt = weeks * w.work;
  for (double d = s + weeks * 7; d <= e; d++) cnt += !w.off[wday(x, d)];
  for (int i = 0; i < w.h.n; i++) cnt -= w.h.v[i] >= s && w.h.v[i] <= e;
  *o = v_n(sign * cnt);
}
FN(f_networkdays) { networkdays(x, n, a, o, 0, 2); }
FN(f_networkdays_intl) { networkdays(x, n, a, o, 2, 3); }
static void workday(Ctx *x, int n, V *a, V *o, int iw, int ih) {
  DATE(0, s); NUM(1, k);
  Week w;
  if (!week(x, n, a, iw, ih, &w, o)) return;
  k = trunc(k);
  FAIL_IF(!w.work, E_VALUE);
  FAIL_IF(fabs(k) > 3e6, E_NUM);
  int step = k < 0 ? -1 : 1, i = step > 0 ? 0 : w.h.n - 1;
  while (k != 0) {
    s += step;
    FAIL_IF(s < 0 || s > MAX_SERIAL, E_NUM);
    if (w.off[wday(x, s)]) continue;
    while (i >= 0 && i < w.h.n && (w.h.v[i] - s) * step < 0) i += step;
    if (i >= 0 && i < w.h.n && w.h.v[i] == s) continue;
    k -= step;
  }
  *o = v_n(s);
}
FN(f_workday) { workday(x, n, a, o, 0, 2); }
FN(f_workday_intl) { workday(x, n, a, o, 2, 3); }

#define S(name, fn, lo, hi) {name, fn, lo, hi, "s", 0}
const FnDef fx_date[] = {
  S("DATE", f_date, 3, 3), S("DATEVALUE", f_datevalue, 1, 1), S("TIME", f_time, 3, 3), S("TIMEVALUE", f_timevalue, 1, 1),
  S("YEAR", f_year, 1, 1), S("MONTH", f_month, 1, 1), S("DAY", f_day, 1, 1), S("HOUR", f_hour, 1, 1), S("MINUTE", f_minute, 1, 1),
  S("SECOND", f_second, 1, 1), S("TODAY", f_today, 0, 0), S("NOW", f_now, 0, 0), S("WEEKDAY", f_weekday, 1, 2),
  S("WEEKNUM", f_weeknum, 1, 2), {"ISOWEEKNUM", f_isoweeknum, 1, 1, "s", FX_XLFN}, S("EDATE", f_edate, 2, 2),
  S("EOMONTH", f_eomonth, 2, 2), {"DAYS", f_days, 2, 2, "s", FX_XLFN}, S("DAYS360", f_days360, 2, 3), S("YEARFRAC", f_yearfrac, 2, 3),
  S("DATEDIF", f_datedif, 3, 3), {"NETWORKDAYS", f_networkdays, 2, 3, "ssr", 0},
  {"NETWORKDAYS.INTL", f_networkdays_intl, 2, 4, "sssr", 0}, {"WORKDAY", f_workday, 2, 3, "ssr", 0},
  {"WORKDAY.INTL", f_workday_intl, 2, 4, "sssr", 0},
  {NULL}};

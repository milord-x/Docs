#include "chart-priv.h"
#include "i18n.h"
#include <stdlib.h>
#include <string.h>

static long civil_days(int y, int m, int d) {
  y -= m <= 2;
  long era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = (unsigned)(y - era * 400), doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + (long)(yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
}

void ch_date_parts(double serial, gboolean d1904, int *y, int *m, int *d) {
  long z = (long)floor(CLAMP(serial, -700000.0, 2958465.0)) - (d1904 ? 24107 : 25569);
  if (!d1904 && serial < 60) z++;
  z += 719468;
  long era = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
  *d = doy - (153 * mp + 2) / 5 + 1;
  *m = mp < 10 ? mp + 3 : mp - 9;
  *y = (int)(yoe + era * 400) + (*m <= 2);
}

double ch_date_serial(int y, int m, int d, gboolean d1904) {
  y += (m - 1) / 12;
  m = (m - 1) % 12 + 1;
  return civil_days(y, m, d) + (d1904 ? 24107 : 25569);
}

static const char *const months[] = {N_("январь"), N_("февраль"), N_("март"), N_("апрель"), N_("май"), N_("июнь"), N_("июль"),
                                     N_("август"), N_("сентябрь"), N_("октябрь"), N_("ноябрь"), N_("декабрь")};
static const char *const months_gen[] = {N_("января"), N_("февраля"), N_("марта"), N_("апреля"), N_("мая"), N_("июня"), N_("июля"),
                                         N_("августа"), N_("сентября"), N_("октября"), N_("ноября"), N_("декабря")};
static const char *const mon3[] = {N_("янв"), N_("фев"), N_("мар"), N_("апр"), N_("май"), N_("июн"), N_("июл"), N_("авг"), N_("сен"), N_("окт"), N_("ноя"), N_("дек")};
static const char *const days[] = {N_("воскресенье"), N_("понедельник"), N_("вторник"), N_("среда"), N_("четверг"), N_("пятница"), N_("суббота")};
static const char *const day2[] = {N_("Вс"), N_("Пн"), N_("Вт"), N_("Ср"), N_("Чт"), N_("Пт"), N_("Сб")};

static const char *skip_literal(const char *p) {
  if (*p == '"') {
    const char *e = strchr(p + 1, '"');
    return e ? e + 1 : p + strlen(p);
  }
  if ((*p == '\\' || *p == '_' || *p == '*') && p[1]) return g_utf8_next_char(p + 1);
  if (*p == '[') {
    const char *e = strchr(p, ']');
    return e ? e + 1 : p + 1;
  }
  return NULL;
}

static void put_literal(GString *s, const char *p, const char *end) {
  if (*p == '"') g_string_append_len(s, p + 1, MAX(0, end - p - 1 - (end[-1] == '"' && end - p > 1)));
  else if (*p == '\\') g_string_append_len(s, p + 1, end - p - 1);
  else if (*p == '_') g_string_append_c(s, ' ');
  else if (*p == '[' && p[1] == '$') {
    const char *e = p + 2;
    while (e < end && *e != '-' && *e != ']') e++;
    g_string_append_len(s, p + 2, e - p - 2);
  }
}

static gboolean section_is_date(const char *p, const char *end) {
  if (g_ascii_strncasecmp(p, "general", 7) == 0) return FALSE;
  while (p < end && *p) {
    if (*p == '[' && strchr("hHmMsS", p[1]) && p[1]) return TRUE;
    const char *n = skip_literal(p);
    if (n) { p = n; continue; }
    if (strchr("yYmMdDhHsS", *p)) return TRUE;
    p++;
  }
  return FALSE;
}

gboolean ch_fmt_is_date(const char *code) { return code && section_is_date(code, code + strcspn(code, ";")); }

static char *general(double v) {
  char buf[64];
  if (v == 0 || fabs(v) < 1e-300) return g_strdup("0");
  double a = fabs(v);
  if (a >= 1e11 || a < 1e-9) g_snprintf(buf, sizeof buf, "%.5g", v);
  else g_snprintf(buf, sizeof buf, "%.10g", v);
  for (char *p = buf; *p; p++) if (*p == '.') *p = od_decimal_point();
  return g_strdup(buf);
}

static char *format_date(double v, const char *p, const char *end, gboolean d1904) {
  static const char *const us[] = {"m/d/yyyy", "mm/dd/yyyy", "m/d/yy", "mm/dd/yy", "mm-dd-yy", "m/d/yyyy;@", NULL};
  for (int i = 0; us[i] && od_lang() != OD_LANG_EN; i++)
    if ((gsize)(end - p) == strlen(us[i]) && !g_ascii_strncasecmp(p, us[i], end - p)) { p = od_lang_info(od_lang())->date == 4 ? "dd/mm/yyyy" : od_lang_info(od_lang())->date == 3 ? "yyyy-mm-dd" : od_lang_info(od_lang())->date == 5 ? "yyyy/mm/dd" : "dd.mm.yyyy"; end = p + 10; break; }
  double day = floor(v), frac = v - day;
  long secs = lround(frac * 86400);
  if (secs >= 86400) { secs -= 86400; day++; }
  int y, mo, d;
  ch_date_parts(day, d1904, &y, &mo, &d);
  int wd = (int)(((long)day + (d1904 ? 1462 : 0) + 6) % 7);
  if (wd < 0) wd += 7;
  gboolean ampm = FALSE, has_day = FALSE;
  for (const char *q = p; q < end; ) {
    const char *n = skip_literal(q);
    if (n) { q = n; continue; }
    if (!g_ascii_strncasecmp(q, "am/pm", 5) || !g_ascii_strncasecmp(q, "a/p", 3)) ampm = TRUE;
    if (*q == 'd' || *q == 'D') has_day = TRUE;
    q++;
  }
  GString *s = g_string_new(NULL);
  gboolean after_h = FALSE;
  while (p < end) {
    if (*p == '[' && strchr("hHmMsS", p[1]) && p[1]) {
      double t = v * 86400;
      char k = g_ascii_tolower(p[1]);
      g_string_append_printf(s, "%ld", (long)floor((k == 'h' ? t / 3600 : k == 'm' ? t / 60 : t) + 1e-6));
      after_h = k == 'h';
      p = strchr(p, ']');
      if (!p) break;
      p++;
      continue;
    }
    const char *n = skip_literal(p);
    if (n) { put_literal(s, p, n); p = n; continue; }
    if (!g_ascii_strncasecmp(p, "am/pm", 5)) { g_string_append(s, secs < 43200 ? "AM" : "PM"); p += 5; continue; }
    if (!g_ascii_strncasecmp(p, "a/p", 3)) { g_string_append(s, secs < 43200 ? "A" : "P"); p += 3; continue; }
    char k = g_ascii_tolower(*p);
    int len = 1;
    while (p + len < end && g_ascii_tolower(p[len]) == k) len++;
    int h = secs / 3600, mi = secs / 60 % 60;
    if (k == 'y') g_string_append_printf(s, len <= 2 ? "%02d" : "%04d", len <= 2 ? y % 100 : y);
    else if (k == 'd') {
      if (len <= 2) g_string_append_printf(s, len == 2 ? "%02d" : "%d", d);
      else g_string_append(s, _(len == 3 ? day2[wd] : days[wd]));
    } else if (k == 'h') {
      int hh = ampm ? (h % 12 ? h % 12 : 12) : h;
      g_string_append_printf(s, len >= 2 ? "%02d" : "%d", hh);
      after_h = TRUE;
    } else if (k == 's') {
      g_string_append_printf(s, len >= 2 ? "%02d" : "%d", (int)(secs % 60));
      after_h = FALSE;
    } else if (k == 'm') {
      const char *q = p + len;
      while (q < end && (*q == ':' || *q == '.' || *q == ' ')) q++;
      if (after_h || (q < end && g_ascii_tolower(*q) == 's')) {
        g_string_append_printf(s, len >= 2 ? "%02d" : "%d", mi);
        after_h = FALSE;
      } else if (len <= 2) g_string_append_printf(s, len == 2 ? "%02d" : "%d", mo);
      else if (len == 3) g_string_append(s, _(mon3[mo - 1]));
      else if (len == 5) {
        const char *name = _(months[mo - 1]);
        g_string_append_len(s, name, g_utf8_next_char(name) - name);
      }
      else g_string_append(s, _(has_day ? months_gen[mo - 1] : months[mo - 1]));
    } else if (k == '@') {  }
    else g_string_append_len(s, p, len);
    p += len;
  }
  return g_string_free(s, FALSE);
}

static char *format_number(double v, const char *p, const char *end, gboolean neg_sign) {
  int int_min = 0, int_n = 0, dec_min = 0, dec_max = 0, exp_min = 0, scale = 0, pct = 0;
  gboolean dot = FALSE, group = FALSE, exp = FALSE, exp_plus = FALSE, slash = FALSE, any = FALSE;
  const char *last_digit = NULL;
  for (const char *q = p; q < end; ) {
    const char *n = skip_literal(q);
    if (n) { q = n; continue; }
    if (strchr("0#?", *q)) {
      any = TRUE;
      last_digit = q;
      if (exp) exp_min += *q == '0';
      else if (dot) { dec_max++; if (*q != '#') dec_min = dec_max; }
      else { int_n++; if (*q == '0') int_min++; }
    } else if (*q == '.') dot = TRUE;
    else if (*q == '%') pct++;
    else if (*q == '/') slash = TRUE;
    else if ((*q == 'E' || *q == 'e') && (q[1] == '+' || q[1] == '-')) { exp = TRUE; exp_plus = q[1] == '+'; q++; }
    q++;
  }
  for (const char *q = p; q < end; ) {
    const char *n = skip_literal(q);
    if (n) { q = n; continue; }
    if (*q == ',' && any) {
      const char *r = q;
      while (r < end && *r == ',') r++;
      if (last_digit && q > last_digit) scale += r - q;
      else if (*r == '.' || r >= end) scale += r - q;
      else group = TRUE;
      q = r;
      continue;
    }
    q++;
  }
  for (int i = 0; i < pct; i++) v *= 100;
  for (int i = 0; i < scale; i++) v /= 1000;
  char *num = NULL, *frac = NULL;
  int e10 = 0;
  double a = fabs(v);
  GString *digits = g_string_new(NULL);
  if (slash) {
    double ip = floor(a), f = a - ip, best = 1;
    int bn = 0, bd = 1;
    for (int d = 1; d <= 99; d++) {
      int k = (int)lround(f * d);
      double err = fabs(f - (double)k / d);
      if (err < best - 1e-9) { best = err; bn = k; bd = d; }
    }
    if (bn == bd) { ip++; bn = 0; }
    if (bn && ip > 0) g_string_printf(digits, "%.0f %d/%d", ip, bn, bd);
    else if (bn) g_string_printf(digits, "%d/%d", bn, bd);
    else g_string_printf(digits, "%.0f", ip);
  } else {
    if (exp && a > 0) {
      e10 = (int)floor(log10(a));
      if (int_n > 1) e10 -= ((e10 % int_n) + int_n) % int_n;
      a /= pow(10, e10);
      if (int_n <= 1 && strtod(num = g_strdup_printf("%.*f", MIN(dec_max, 15), a), NULL) >= 10) { a /= 10; e10++; }
      g_free(num);
    }
    num = g_strdup_printf("%.*f", MIN(dec_max, 15), a);
    char *pt = strchr(num, '.');
    if (pt) { *pt = 0; frac = pt + 1; }
    int ilen = strlen(num);
    if (!strcmp(num, "0") && int_min == 0 && int_n > 0 && dec_max > 0) ilen = 0;
    if (frac) {
      int fl = strlen(frac);
      while (fl > dec_min && frac[fl - 1] == '0') frac[--fl] = 0;
    }
    for (int i = ilen; i < int_min; i++) g_string_append_c(digits, '0');
    char *lead = g_strndup(num, ilen);
    g_string_append(digits, lead);
    g_free(lead);
    if (group)
      for (int i = (int)digits->len - 3; i > 0; i -= 3) g_string_insert(digits, i, od_thousands_sep());
    if (frac && *frac) { g_string_append_c(digits, od_decimal_point()); g_string_append(digits, frac); }
    if (exp) g_string_append_printf(digits, "E%s%0*d", e10 < 0 ? "-" : exp_plus ? "+" : "", MAX(exp_min, 1), abs(e10));
  }
  g_free(num);
  gboolean zero = any ? strpbrk(digits->str, "123456789") == NULL : v == 0;
  GString *s = g_string_new(NULL);
  if (neg_sign && v < 0 && !zero) g_string_append_c(s, '-');
  gboolean put = FALSE;
  for (const char *q = p; q < end; ) {
    const char *n = skip_literal(q);
    if (n) { put_literal(s, q, n); q = n; continue; }
    if (strchr("0#?.,", *q) || (slash && *q == '/')) {
      if (!put && any) { g_string_append(s, digits->str); put = TRUE; }
      q++;
      continue;
    }
    if ((*q == 'E' || *q == 'e') && (q[1] == '+' || q[1] == '-')) { q += 2; continue; }
    if (slash && *q == ' ') { q++; continue; }
    if (slash && g_ascii_isdigit(*q)) { q++; continue; }
    const char *nx = g_utf8_next_char(q);
    if (!g_ascii_strncasecmp(q, "general", 7)) {
      char *g = general(fabs(v));
      g_string_append(s, g);
      g_free(g);
      q += 7;
      continue;
    }
    if (*q != '@') g_string_append_len(s, q, nx - q);
    q = nx;
  }
  g_string_free(digits, TRUE);
  return g_string_free(s, FALSE);
}

char *ch_format(double v, const char *code, gboolean d1904) {
  if (!isfinite(v)) return g_strdup(isnan(v) ? "" : od_lang() == OD_LANG_RU ? "#Н/Д" : "#N/A");
  if (!code || !*code || !g_ascii_strcasecmp(code, "general") || !strcmp(code, "@")) return general(v);
  const char *sec[4], *secend[4];
  int n = 0;
  const char *p = code, *start = code;
  while (n < 4) {
    if (!*p || *p == ';') {
      sec[n] = start;
      secend[n++] = p;
      if (!*p) break;
      start = ++p;
      continue;
    }
    const char *nx = skip_literal(p);
    p = nx ? nx : p + 1;
  }
  int k = 0;
  gboolean cond = FALSE;
  for (int i = 0; i < MIN(n, 2); i++) {
    const char *b = sec[i];
    while (*b == '[' && b < secend[i]) {
      if (strchr("<>=", b[1]) && b[1]) {
        cond = TRUE;
        const char *q = b + 1;
        char op[3] = {*q++, 0, 0};
        if (strchr("<>=", *q) && *q) op[1] = *q++;
        double t = g_ascii_strtod(q, NULL);
        gboolean hit = !strcmp(op, ">") ? v > t : !strcmp(op, ">=") ? v >= t : !strcmp(op, "<") ? v < t :
                       !strcmp(op, "<=") ? v <= t : !strcmp(op, "=") ? v == t : v != t;
        if (hit) { k = i; goto chosen; }
        k = MIN(i + 1, n - 1);
      }
      b = strchr(b, ']');
      if (!b) break;
      b++;
    }
  }
  if (!cond) {
    if (v < 0 && n >= 2) k = 1;
    else if (v == 0 && n >= 3) k = 2;
  }
chosen:
  if (sec[k] == secend[k]) return g_strdup("");
  if (section_is_date(sec[k], secend[k])) return v < 0 ? general(v) : format_date(v, sec[k], secend[k], d1904);
  return format_number(v, sec[k], secend[k], k == 0 || cond);
}

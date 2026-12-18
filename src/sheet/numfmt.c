#include "model.h"
#include "func.h"
#include "i18n.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#define DEC od_decimal_point()
#define THOUSANDS od_thousands_sep()

#define EN (od_lang() == OD_LANG_EN)

static const char *money(const char *before, const char *after) {
  const OdLangInfo *l = od_lang_info(od_lang());
  char **p = g_strsplit(l->before ? before : after, l->before ? "$" : "₽", -1), *t = g_strjoinv(l->currency, p);
  const char *r = g_intern_string(t);
  g_strfreev(p); g_free(t);
  return r;
}
static const char *date_code(void) {
  int kind = od_lang_info(od_lang())->date;
  return kind == 2 ? "M/D/YYYY" : kind == 3 ? "YYYY-MM-DD" : kind == 4 ? "DD/MM/YYYY" : kind == 5 ? "YYYY/M/D" : "DD.MM.YYYY";
}
const char *sh_currency_code(void) { return money("\"$\"#,##0.00", "#,##0.00\\ \"₽\""); }
const char *sh_currency_text(void) { return od_lang() == OD_LANG_EN ? "$" : money("\\ \"$\"", "\\ \"₽\""); }
const char *sh_date_time_code(void) { char *t = g_strconcat(date_code(), EN ? " h:mm:ss" : " hh:mm:ss", NULL); const char *r = g_intern_string(t); g_free(t); return r; }

const char *sh_builtin_numfmt(int id) {
  switch (id) {
  case 0: return "General";
  case 1: return "0";
  case 2: return "0.00";
  case 3: return "#,##0";
  case 4: return "#,##0.00";
  case 5: return money("\"$\"#,##0_);\\(\"$\"#,##0\\)", "#,##0\\ \"₽\";\\-#,##0\\ \"₽\"");
  case 6: return money("\"$\"#,##0_);[Red]\\(\"$\"#,##0\\)", "#,##0\\ \"₽\";[Red]\\-#,##0\\ \"₽\"");
  case 7: return money("\"$\"#,##0.00_);\\(\"$\"#,##0.00\\)", "#,##0.00\\ \"₽\";\\-#,##0.00\\ \"₽\"");
  case 8: return money("\"$\"#,##0.00_);[Red]\\(\"$\"#,##0.00\\)", "#,##0.00\\ \"₽\";[Red]\\-#,##0.00\\ \"₽\"");
  case 9: return "0%";
  case 10: return "0.00%";
  case 11: return "0.00E+00";
  case 12: return "# ?/?";
  case 13: return "# ?" "?/?" "?";
  case 14: return date_code();
  case 15: return "D-MMM-YY";
  case 16: return "D-MMM";
  case 17: return "MMM-YY";
  case 18: return "h:mm AM/PM";
  case 19: return "h:mm:ss AM/PM";
  case 20: return "h:mm";
  case 21: return "h:mm:ss";
  case 22: { char *t = g_strconcat(date_code(), " h:mm", NULL); const char *r = g_intern_string(t); g_free(t); return r; }
  case 37: return "#,##0 ;(#,##0)";
  case 38: return "#,##0 ;[Red](#,##0)";
  case 39: return "#,##0.00;(#,##0.00)";
  case 40: return "#,##0.00;[Red](#,##0.00)";
  case 41: return "_-* #,##0_-;\\-* #,##0_-;_-* \"-\"_-;_-@_-";
  case 42: return money("_(\"$\"* #,##0_);_(\"$\"* \\(#,##0\\);_(\"$\"* \"-\"_);_(@_)", "_-* #,##0\\ \"₽\"_-;\\-* #,##0\\ \"₽\"_-;_-* \"-\"\\ \"₽\"_-;_-@_-");
  case 43: return "_-* #,##0.00_-;\\-* #,##0.00_-;_-* \"-\"??_-;_-@_-";
  case 44: return money("_(\"$\"* #,##0.00_);_(\"$\"* \\(#,##0.00\\);_(\"$\"* \"-\"??_);_(@_)", "_-* #,##0.00\\ \"₽\"_-;\\-* #,##0.00\\ \"₽\"_-;_-* \"-\"??\\ \"₽\"_-;_-@_-");
  case 45: return "mm:ss";
  case 46: return "[h]:mm:ss";
  case 47: return "mm:ss.0";
  case 48: return "##0.0E+0";
  case 49: return "@";
  default: return NULL;
  }
}

static long days_from_civil(int y, int m, int d) {
  y -= m <= 2;
  long era = (y >= 0 ? y : y - 399) / 400;
  long yoe = y - era * 400;
  long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

void sh_serial_to_ymd(double serial, gboolean date1904, int *y, int *m, int *d, int *hh, int *mm, double *ss) {
  if (!(fabs(serial) < 1e9)) serial = 0;
  double day = floor(serial);
  double frac = serial - day;
  double secs = floor(frac * 86400.0 * 1000.0 + 0.5) / 1000.0;
  if (secs >= 86400) { secs -= 86400; day += 1; }
  long n = (long)day;
  if (date1904) n += 1462;
  int yy, mo, dd;
  if (n == 60) { yy = 1900; mo = 2; dd = 29; }
  else if (n == 0) { yy = 1900; mo = 1; dd = 0; }
  else {
    if (n > 60) n -= 1;
    long z = n + days_from_civil(1899, 12, 31) + 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    long doe = z - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long yr = yoe + era * 400;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long mp = (5 * doy + 2) / 153;
    dd = (int)(doy - (153 * mp + 2) / 5 + 1);
    mo = (int)(mp < 10 ? mp + 3 : mp - 9);
    yy = (int)(yr + (mo <= 2));
  }
  if (y) *y = yy;
  if (m) *m = mo;
  if (d) *d = dd;
  if (hh) *hh = (int)(secs / 3600);
  if (mm) *mm = (int)(fmod(secs, 3600) / 60);
  if (ss) *ss = fmod(secs, 60);
}

double sh_ymd_to_serial(int y, int m, int d, gboolean date1904) {
  long days = days_from_civil(y, m, d) - days_from_civil(1899, 12, 31);
  if (date1904) return days - 1462 + 1;
  if (days >= 60) days += 1;
  return days;
}

static void put_dec(GString *s, const char *num) {
  for (const char *p = num; *p; p++) {
    if (*p == '.') g_string_append_c(s, DEC);
    else g_string_append_c(s, *p);
  }
}

static void general(GString *out, double v) {
  if (!isfinite(v)) { g_string_append(out, "#NUM!"); return; }
  char buf[64];
  double a = fabs(v);
  if (a == 0) { g_string_append_c(out, '0'); return; }
  if (a >= 1e11 || a < 1e-9) {
    g_snprintf(buf, sizeof buf, "%.5E", v);
    char *e = strchr(buf, 'E');
    char *t = e;
    while (t > buf && t[-1] == '0') t--;
    if (t > buf && t[-1] == '.') t--;
    memmove(t, e, strlen(e) + 1);
    put_dec(out, buf);
    return;
  }
  int intd = a >= 1 ? (int)floor(log10(a)) + 1 : 0;
  int decs = CLAMP(10 - intd, 0, 10);
  g_snprintf(buf, sizeof buf, "%.*f", decs, v);
  if (strchr(buf, '.')) {
    char *t = buf + strlen(buf);
    while (t[-1] == '0') t--;
    if (t[-1] == '.') t--;
    *t = 0;
  }
  if (!strcmp(buf, "-0")) strcpy(buf, "0");
  put_dec(out, buf);
}

char *sh_format_general(double v, int decs, gboolean sci) {
  char buf[64];
  GString *out = g_string_new(NULL);
  if (sci) {
    g_snprintf(buf, sizeof buf, "%.*E", decs, v);
    char *e = strchr(buf, 'E'), *t = e;
    while (t > buf && t[-1] == '0' && strchr(buf, '.') && strchr(buf, '.') < t) t--;
    if (t > buf && t[-1] == '.') t--;
    memmove(t, e, strlen(e) + 1);
  } else {
    g_snprintf(buf, sizeof buf, "%.*f", decs, v);
    if (strchr(buf, '.')) {
      char *t = buf + strlen(buf);
      while (t[-1] == '0') t--;
      if (t[-1] == '.') t--;
      *t = 0;
    }
    if (!strcmp(buf, "-0")) strcpy(buf, "0");
  }
  put_dec(out, buf);
  return g_string_free(out, FALSE);
}

typedef struct {
  const char *s; int len;
  guint32 color;
  int cond_op;
  double cond_val;
  int lcid;
} Section;

static int split_sections(const char *code, Section *sec, int max) {
  int n = 0;
  const char *start = code, *p = code;
  while (*p && n < max) {
    if (*p == '"') { p++; while (*p && *p != '"') p++; if (*p) p++; continue; }
    if (*p == '\\' && p[1]) { p += 1 + g_utf8_skip[(guchar)p[1]]; continue; }
    if (*p == '[') { while (*p && *p != ']') p++; if (*p) p++; continue; }
    if (*p == ';') {
      sec[n].s = start; sec[n].len = p - start; n++;
      start = p + 1;
    }
    p++;
  }
  if (n < max) { sec[n].s = start; sec[n].len = p - start; n++; }
  return n;
}

static guint32 named_color(const char *name, int len) {
  static const struct { const char *n; guint32 c; } colors[] = {
    {"black", 0x000000}, {"blue", 0x0000FF}, {"cyan", 0x00FFFF}, {"green", 0x00A000},
    {"magenta", 0xFF00FF}, {"red", 0xD93025}, {"white", 0xFFFFFF}, {"yellow", 0xFFD600},
  };
  for (guint i = 0; i < G_N_ELEMENTS(colors); i++)
    if ((int)strlen(colors[i].n) == len && !g_ascii_strncasecmp(name, colors[i].n, len)) return SH_RGB(colors[i].c);
  return 0;
}

static void section_meta(Section *s, GString *body, gboolean *elapsed) {
  const char *p = s->s, *end = s->s + s->len;
  *elapsed = FALSE;
  while (p < end) {
    if (*p == '[') {
      const char *q = p + 1;
      while (q < end && *q != ']') q++;
      int len = q - p - 1;
      const char *in = p + 1;
      if (len > 0 && (*in == '<' || *in == '>' || *in == '=')) {
        int op = 0, k = 1;
        if (in[0] == '<' && len > 1 && in[1] == '=') { op = 2; k = 2; }
        else if (in[0] == '<' && len > 1 && in[1] == '>') { op = 6; k = 2; }
        else if (in[0] == '>' && len > 1 && in[1] == '=') { op = 4; k = 2; }
        else if (in[0] == '<') op = 1;
        else if (in[0] == '>') op = 3;
        else op = 5;
        char tmp[32];
        g_strlcpy(tmp, in + k, MIN((int)sizeof tmp, len - k + 1));
        s->cond_op = op;
        s->cond_val = g_ascii_strtod(tmp, NULL);
      } else if (len > 0 && *in == '$') {
        const char *dash = memchr(in, '-', len);
        const char *sym_end = dash ? dash : in + len;
        if (sym_end > in + 1) {
          g_string_append_c(body, '"');
          g_string_append_len(body, in + 1, sym_end - in - 1);
          g_string_append_c(body, '"');
        }
        if (dash) s->lcid = (int)strtol(dash + 1, NULL, 16) & 0xFFFF;
      } else if (len > 0 && (g_ascii_tolower(*in) == 'h' || g_ascii_tolower(*in) == 'm' || g_ascii_tolower(*in) == 's')) {
        *elapsed = TRUE;
        g_string_append_len(body, p, q - p + 1);
      } else if (len > 5 && !g_ascii_strncasecmp(in, "color", 5)) {
        static const guint32 pal[] = {0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF};
        int idx = atoi(in + 5) - 1;
        if (idx >= 0 && idx < 8) s->color = SH_RGB(pal[idx]);
      } else {
        guint32 c = named_color(in, len);
        if (c) s->color = c;
      }
      p = q < end ? q + 1 : end;
      continue;
    }
    g_string_append_c(body, *p);
    p++;
  }
}

static gboolean cond_match(int op, double a, double b) {
  switch (op) {
  case 1: return a < b;
  case 2: return a <= b;
  case 3: return a > b;
  case 4: return a >= b;
  case 5: return a == b;
  case 6: return a != b;
  default: return TRUE;
  }
}

static const char *mon_short[] = {"янв", "фев", "мар", "апр", "мая", "июн", "июл", "авг", "сен", "окт", "ноя", "дек"};
static const char *mon_short_nom[] = {"янв", "фев", "мар", "апр", "май", "июн", "июл", "авг", "сен", "окт", "ноя", "дек"};
static const char *mon_nom[] = {"Январь", "Февраль", "Март", "Апрель", "Май", "Июнь",
                                "Июль", "Август", "Сентябрь", "Октябрь", "Ноябрь", "Декабрь"};
static const char *mon_gen[] = {"января", "февраля", "марта", "апреля", "мая", "июня",
                                "июля", "августа", "сентября", "октября", "ноября", "декабря"};
static const char *mon_en[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September",
                               "October", "November", "December"};
static const char *dow_short[] = {"Вс", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"};
static const char *dow_long[] = {"воскресенье", "понедельник", "вторник", "среда", "четверг", "пятница", "суббота"};
static const char *dow_en[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

static int run_len(const char *p, char c) {
  int n = 0;
  while (g_ascii_tolower(p[n]) == c) n++;
  return n;
}

static gboolean is_date_letter(char c) {
  c = g_ascii_tolower(c);
  return c == 'y' || c == 'm' || c == 'd' || c == 'h' || c == 's' || c == 'e' || c == 'b';
}

static void render_date(GString *out, const char *body, double v, gboolean date1904, int lcid) {
  if (v < 0 || v > 2958465) { g_string_append(out, "########"); return; }
  int y, mo, d, hh, mi;
  double ss;
  gboolean english = lcid == 0x409 || lcid == 0x809 || (lcid != 0x419 && EN), own = lcid != 0x419 && od_lang() > OD_LANG_RU;
  gboolean ampm = strstr(body, "AM/PM") || strstr(body, "am/pm") || strstr(body, "A/P") || strstr(body, "a/p");
  int sec_decs = 0;
  for (const char *p = body; *p; p++)
    if ((*p == 's' || *p == 'S') && p[run_len(p, 's')] == '.') {
      const char *q = p + run_len(p, 's') + 1;
      while (*q == '0') { sec_decs++; q++; }
      break;
    }
  double vv = v;
  if (!sec_decs) vv = floor(v * 86400 + 0.5) / 86400;
  sh_serial_to_ymd(vv, date1904, &y, &mo, &d, &hh, &mi, &ss);
  if (sec_decs == 0) ss = floor(ss + 1e-6);
  gboolean has_day = FALSE;
  for (const char *p = body; *p; p++) if (*p == 'd' || *p == 'D') has_day = TRUE;
  long serial = (long)floor(v) + (date1904 ? 1462 : 0);
  int dow = (int)(((serial + 6) % 7 + 7) % 7);
  gboolean last_was_hour = FALSE;
  const char *p = body;
  while (*p) {
    char c = g_ascii_tolower(*p);
    if (*p == '"') {
      p++;
      while (*p && *p != '"') g_string_append_c(out, *p++);
      if (*p) p++;
      continue;
    }
    if (*p == '\\' && p[1]) { int k = g_utf8_skip[(guchar)p[1]]; g_string_append_len(out, p + 1, k); p += 1 + k; continue; }
    if (*p == '_' && p[1]) { g_string_append_c(out, ' '); p += 1 + g_utf8_skip[(guchar)p[1]]; continue; }
    if (*p == '*' && p[1]) { p += 1 + g_utf8_skip[(guchar)p[1]]; continue; }
    if (*p == '[') {
      const char *q = strchr(p, ']');
      if (!q) break;
      char t = g_ascii_tolower(p[1]);
      double total = v * 24;
      if (t == 'h') g_string_append_printf(out, "%ld", (long)floor(total + 1e-9));
      else if (t == 'm') g_string_append_printf(out, "%02ld", (long)floor(v * 1440 + 1e-9));
      else if (t == 's') g_string_append_printf(out, "%02ld", (long)floor(v * 86400 + 0.5));
      last_was_hour = t == 'h';
      p = q + 1;
      continue;
    }
    if (!g_ascii_strncasecmp(p, "AM/PM", 5)) {
      g_string_append(out, hh < 12 ? "AM" : "PM"); p += 5; continue;
    }
    if (!g_ascii_strncasecmp(p, "A/P", 3)) {
      g_string_append(out, hh < 12 ? "A" : "P"); p += 3; continue;
    }
    if (c == 'y' || c == 'e') {
      int n = run_len(p, c);
      if (n <= 2 && c == 'y') g_string_append_printf(out, "%02d", y % 100);
      else g_string_append_printf(out, "%04d", y);
      p += n; last_was_hour = FALSE; continue;
    }
    if (c == 'd') {
      int n = run_len(p, 'd');
      if (n == 1) g_string_append_printf(out, "%d", d);
      else if (n == 2) g_string_append_printf(out, "%02d", d);
      else if (own && !english) g_string_append(out, od_calendar_name(n == 3 ? "day" : "days", dow));
      else if (n == 3) g_string_append(out, english ? dow_en[dow] : dow_short[dow]);
      else g_string_append(out, english ? dow_en[dow] : dow_long[dow]);
      if (n == 3 && english) g_string_truncate(out, out->len - strlen(dow_en[dow]) + 3);
      p += n; last_was_hour = FALSE; continue;
    }
    if (c == 'h') {
      int n = run_len(p, 'h');
      int h = hh;
      if (ampm) { h = hh % 12; if (!h) h = 12; }
      g_string_append_printf(out, n >= 2 ? "%02d" : "%d", h);
      p += n; last_was_hour = TRUE; continue;
    }
    if (c == 'm') {
      int n = run_len(p, 'm');
      const char *q = p + n;
      while (*q && !is_date_letter(*q) && *q != '"') q++;
      gboolean minutes = n <= 2 && (last_was_hour || g_ascii_tolower(*q) == 's');
      if (minutes) g_string_append_printf(out, n == 2 ? "%02d" : "%d", mi);
      else if (n == 1) g_string_append_printf(out, "%d", mo);
      else if (n == 2) g_string_append_printf(out, "%02d", mo);
      else if (n == 3) {
        if (english) g_string_append_len(out, mon_en[mo - 1], 3);
        else if (own) g_string_append(out, od_calendar_name("mon", mo - 1));
        else g_string_append(out, has_day ? mon_short[mo - 1] : mon_short_nom[mo - 1]);
      } else if (own && !english && n == 5) g_string_append_unichar(out, g_utf8_get_char(od_calendar_name("months", mo - 1)));
      else if (own && !english) g_string_append(out, od_calendar_name(has_day ? "months-of" : "months", mo - 1));
      else if (n == 5) g_string_append_len(out, english ? mon_en[mo - 1] : mon_nom[mo - 1], english ? 1 : 2);
      else g_string_append(out, english ? mon_en[mo - 1] : has_day ? mon_gen[mo - 1] : mon_nom[mo - 1]);
      p += n; last_was_hour = FALSE; continue;
    }
    if (c == 's') {
      int n = run_len(p, 's');
      if (sec_decs) {
        double whole = floor(ss);
        g_string_append_printf(out, n >= 2 ? "%02d" : "%d", (int)whole);
        p += n;
        if (*p == '.') {
          p++;
          int k = 0;
          while (*p == '0') { p++; k++; }
          char buf[32];
          g_snprintf(buf, sizeof buf, "%.*f", k, ss - whole);
          g_string_append_c(out, DEC);
          g_string_append(out, buf + 2);
        }
      } else {
        g_string_append_printf(out, n >= 2 ? "%02d" : "%d", (int)ss);
        p += n;
      }
      last_was_hour = FALSE;
      continue;
    }
    int k = g_utf8_skip[(guchar)*p];
    g_string_append_len(out, p, k);
    p += k;
  }
}

typedef struct { char kind; const char *lit; int len; } Tok;

static int tokenize(const char *body, Tok *t, int max) {
  int n = 0;
  const char *p = body;
  while (*p && n < max) {
    if (*p == '"') {
      const char *q = p + 1;
      while (*q && *q != '"') q++;
      t[n++] = (Tok){'L', p + 1, q - p - 1};
      p = *q ? q + 1 : q;
    } else if (*p == '\\' && p[1]) {
      int k = g_utf8_skip[(guchar)p[1]];
      t[n++] = (Tok){'L', p + 1, k};
      p += 1 + k;
    } else if (*p == '_' && p[1]) {
      t[n++] = (Tok){'L', " ", 1};
      p += 1 + g_utf8_skip[(guchar)p[1]];
    } else if (*p == '*' && p[1]) {
      p += 1 + g_utf8_skip[(guchar)p[1]];
    } else if (strchr("0#?.,%@/", *p)) {
      t[n++] = (Tok){*p, p, 1};
      p++;
    } else if ((*p == 'E' || *p == 'e') && (p[1] == '+' || p[1] == '-')) {
      t[n++] = (Tok){'E', p + 1, 1};
      p += 2;
    } else {
      int k = g_utf8_skip[(guchar)*p];
      t[n++] = (Tok){'L', p, k};
      p += k;
    }
  }
  return n;
}

static void group_digits(GString *out, const char *digits) {
  int n = strlen(digits);
  for (int i = 0; i < n; i++) {
    g_string_append_c(out, digits[i]);
    int left = n - i - 1;
    if (left > 0 && left % 3 == 0) g_string_append(out, THOUSANDS);
  }
}

static void render_fraction(GString *out, Tok *t, int nt, double v) {
  int den_digits = 0, slash = -1;
  gboolean whole = FALSE;
  for (int i = 0; i < nt; i++) if (t[i].kind == '/') { slash = i; break; }
  for (int i = slash + 1; i < nt; i++) if (strchr("0#?", t[i].kind)) den_digits++; else if (t[i].kind == 'L' && g_ascii_isdigit(*t[i].lit)) break;
  for (int i = 0; i < slash; i++) if (t[i].kind == 'L' && t[i].lit[0] == ' ') whole = TRUE;
  double a = fabs(v);
  long w = whole ? (long)floor(a) : 0;
  double f = a - w;
  int maxden = den_digits >= 3 ? 999 : den_digits == 2 ? 99 : 9;
  long bn = 0, bd = 1;
  double best = 2;
  for (long dd = 1; dd <= maxden; dd++) {
    long nn = lround(f * dd);
    double e = fabs(f - (double)nn / dd);
    if (e < best - 1e-12) { best = e; bn = nn; bd = dd; }
  }
  if (bn == bd && whole) { w++; bn = 0; }
  if (v < 0) g_string_append_c(out, '-');
  if (whole && w) g_string_append_printf(out, "%ld", w);
  if (bn) g_string_append_printf(out, "%s%ld/%ld", whole && w ? " " : "", bn, bd);
  else if (!w) g_string_append_c(out, '0');
}

static void render_number(GString *out, const char *body, double v, gboolean show_minus) {
  Tok t[128];
  int nt = tokenize(body, t, G_N_ELEMENTS(t));
  for (int i = 0; i < nt; i++) if (t[i].kind == '/') {
    GString *tmp = g_string_new(NULL);
    render_fraction(tmp, t, nt, show_minus ? v : fabs(v));
    for (int j = 0; j < nt && t[j].kind == 'L'; j++) g_string_append_len(out, t[j].lit, t[j].len);
    g_string_append(out, tmp->str);
    g_string_free(tmp, TRUE);
    return;
  }
  int dot = -1, exp_at = -1, first_ph = -1, last_ph = -1, pct = 0;
  gboolean grouping = FALSE;
  for (int i = 0; i < nt; i++) {
    char k = t[i].kind;
    if (k == '%') pct++;
    if (k == 'E' && exp_at < 0) exp_at = i;
    if (k == '.' && dot < 0 && exp_at < 0) dot = i;
    if (strchr("0#?", k) && exp_at < 0) { if (first_ph < 0) first_ph = i; last_ph = i; }
  }
  int scale = 0;
  for (int i = 0; i < nt; i++) {
    if (t[i].kind != ',') continue;
    gboolean before_digit = FALSE, after_digit = FALSE;
    for (int j = i + 1; j < nt && j != dot && t[j].kind != 'E'; j++) if (strchr("0#?", t[j].kind)) { after_digit = TRUE; break; }
    for (int j = i - 1; j >= 0; j--) if (strchr("0#?", t[j].kind)) { before_digit = TRUE; break; }
    if (before_digit && after_digit && (dot < 0 || i < dot)) grouping = TRUE;
    else if (before_digit && !after_digit) scale++;
  }
  if (first_ph < 0 && dot < 0) {
    if (show_minus && v < 0) g_string_append_c(out, '-');
    for (int i = 0; i < nt; i++) {
      if (t[i].kind == 'L') g_string_append_len(out, t[i].lit, t[i].len);
      else if (t[i].kind == '%') g_string_append_c(out, '%');
    }
    return;
  }
  double a = fabs(v);
  for (int i = 0; i < pct; i++) a *= 100;
  for (int i = 0; i < scale; i++) a /= 1000;
  int ndec = 0, int_min = 0, int_q = 0, n_int_ph = 0;
  for (int i = 0; i < nt; i++) {
    if (exp_at >= 0 && i >= exp_at) break;
    if (!strchr("0#?", t[i].kind)) continue;
    if (dot >= 0 && i > dot) ndec++;
    else { n_int_ph++; if (t[i].kind == '0') int_min++; if (t[i].kind == '?') int_q++; }
  }
  int exponent = 0;
  if (exp_at >= 0 && a != 0) {
    int step = n_int_ph > 1 && n_int_ph <= 3 ? n_int_ph : 1;
    exponent = (int)floor(log10(a));
    if (step > 1) exponent = (int)floor((double)exponent / step) * step;
    else exponent -= MAX(int_min, 1) - 1;
    a /= pow(10, exponent);
  }
  char buf[400];
  if (a >= 1e300) { g_string_append(out, "#NUM!"); return; }
  g_snprintf(buf, sizeof buf, "%.*f", ndec, a);
  if (exp_at >= 0 && a != 0) {
    double m = g_ascii_strtod(buf, NULL);
    if (m >= 10 && n_int_ph <= 1) { a /= 10; exponent++; g_snprintf(buf, sizeof buf, "%.*f", ndec, a); }
  }
  char *dp = strchr(buf, '.');
  char *ip = buf, *fp = dp ? dp + 1 : (char *)"";
  if (dp) *dp = 0;
  if (!strcmp(ip, "0")) ip = (char *)"";
  GString *ints = g_string_new(ip);
  while ((int)ints->len < int_min) g_string_prepend_c(ints, '0');
  gboolean negative = show_minus && v < 0 && (atof(buf) != 0 || (fp && strspn(fp, "0") != strlen(fp)));
  gboolean interleaved = FALSE;
  for (int i = first_ph + 1; i < (dot >= 0 ? dot : last_ph); i++)
    if (t[i].kind == 'L') { interleaved = TRUE; break; }

  gboolean emitted_minus = FALSE;
  int fi = 0, flen = strlen(fp);
  int keep = flen;
  {
    int ph_index = 0;
    char kinds[400];
    for (int i = dot + 1; dot >= 0 && i < nt && (exp_at < 0 || i < exp_at); i++)
      if (strchr("0#?", t[i].kind) && ph_index < (int)sizeof kinds) kinds[ph_index++] = t[i].kind;
    while (keep > 0 && fp[keep - 1] == '0' && kinds[keep - 1] != '0') keep--;
  }
  int int_digits_left = ints->len;
  int int_ph_seen = 0;
  for (int i = 0; i < nt; i++) {
    Tok *tk = &t[i];
    gboolean in_exp = exp_at >= 0 && i > exp_at;
    if (!emitted_minus && negative && (strchr("0#?.", tk->kind) || i == first_ph)) {
      g_string_append_c(out, '-');
      emitted_minus = TRUE;
    }
    switch (tk->kind) {
    case 'L': g_string_append_len(out, tk->lit, tk->len); break;
    case '%': g_string_append_c(out, '%'); break;
    case ',': break;
    case '@': break;
    case '.':
      if (i == dot && keep > 0) g_string_append_c(out, DEC);
      break;
    case 'E':
      if (i == exp_at) {
        int ed = 0;
        for (int j = i + 1; j < nt && strchr("0#?", t[j].kind); j++) ed++;
        g_string_append_c(out, 'E');
        if (exponent < 0) g_string_append_c(out, '-');
        else if (*tk->lit == '+') g_string_append_c(out, '+');
        g_string_append_printf(out, "%0*d", MAX(ed, 1), abs(exponent));
        while (i + 1 < nt && strchr("0#?", t[i + 1].kind)) i++;
      }
      break;
    default:
      if (in_exp) break;
      if (dot >= 0 && i > dot) {
        if (fi < keep) g_string_append_c(out, fp[fi]);
        else if (tk->kind == '?') g_string_append_c(out, ' ');
        else if (tk->kind == '0') g_string_append_c(out, '0');
        fi++;
      } else if (!interleaved) {
        if (i == first_ph) {
          if (grouping) group_digits(out, ints->str);
          else g_string_append(out, ints->str);
          for (int q = ints->len; q < int_min + int_q; q++) g_string_append_c(out, ' ');
        }
      } else {
        int from_right = n_int_ph - 1 - int_ph_seen;
        int_ph_seen++;
        if (from_right == n_int_ph - 1 && int_digits_left > n_int_ph) {
          g_string_append_len(out, ints->str, int_digits_left - from_right);
        } else {
          int idx = (int)ints->len - 1 - from_right;
          if (idx >= 0) g_string_append_c(out, ints->str[idx]);
          else if (tk->kind == '0') g_string_append_c(out, '0');
          else if (tk->kind == '?') g_string_append_c(out, ' ');
        }
      }
    }
  }
  g_string_free(ints, TRUE);
}

static gboolean body_is_date(const char *body) {
  const char *p = body;
  while (*p) {
    if (*p == '"') { p++; while (*p && *p != '"') p++; if (*p) p++; continue; }
    if (*p == '\\' && p[1]) { p += 2; continue; }
    if ((*p == '_' || *p == '*') && p[1]) { p += 2; continue; }
    if (*p == '[') {
      char c = g_ascii_tolower(p[1]);
      if (c == 'h' || c == 'm' || c == 's') return TRUE;
      while (*p && *p != ']') p++;
      if (*p) p++;
      continue;
    }
    char c = g_ascii_tolower(*p);
    if (c == 'y' || c == 'd' || c == 'h' || c == 's' || c == 'm') return TRUE;
    if ((c == 'e' && p[1] != '+' && p[1] != '-') || (c == 'b' && (p[1] == '1' || p[1] == '2'))) return TRUE;
    if (c == 'e') p++;
    p++;
  }
  return FALSE;
}

gboolean sh_numfmt_is_date(const char *code) {
  if (!code || !g_ascii_strcasecmp(code, "General")) return FALSE;
  Section sec[4];
  int n = split_sections(code, sec, 4);
  GString *b = g_string_new(NULL);
  gboolean el;
  Section s0 = sec[0];
  (void)n;
  section_meta(&s0, b, &el);
  gboolean r = body_is_date(b->str);
  g_string_free(b, TRUE);
  return r;
}

gboolean sh_numfmt_is_text(const char *code) { return code && !strcmp(code, "@"); }

char *sh_format_number(const char *code, double v, gboolean date1904, guint32 *color_out) {
  GString *out = g_string_new(NULL);
  if (color_out) *color_out = 0;
  if (!code || !*code || !g_ascii_strcasecmp(code, "General") || !strcmp(code, "@")) {
    general(out, v);
    return g_string_free(out, FALSE);
  }
  Section sec[4];
  memset(sec, 0, sizeof sec);
  int n = split_sections(code, sec, 4);
  GString *bodies[4];
  gboolean elapsed[4];
  for (int i = 0; i < n; i++) {
    bodies[i] = g_string_new(NULL);
    section_meta(&sec[i], bodies[i], &elapsed[i]);
  }
  int pick = 0;
  gboolean show_minus = TRUE;
  if (sec[0].cond_op || (n > 1 && sec[1].cond_op)) {
    if (cond_match(sec[0].cond_op, v, sec[0].cond_val)) pick = 0;
    else if (n > 1 && sec[1].cond_op && cond_match(sec[1].cond_op, v, sec[1].cond_val)) pick = 1;
    else pick = n > 2 ? 2 : (n > 1 ? 1 : 0);
    show_minus = !sec[pick].cond_op || sec[pick].cond_val >= 0;
    if (pick == 1 && sec[1].cond_op == 0) show_minus = FALSE;
  } else if (n >= 3 && v == 0) pick = 2;
  else if (n >= 2 && v < 0) { pick = 1; show_minus = FALSE; }
  if (pick >= n) pick = 0;
  if (strchr(bodies[pick]->str, '@') && !strpbrk(bodies[pick]->str, "0#?")) pick = 0;
  const char *body = bodies[pick]->str;
  if (color_out) *color_out = sec[pick].color;
  if (body_is_date(body)) {
    if (v < 0 && show_minus) g_string_append(out, "########");
    else render_date(out, body, fabs(v), date1904, sec[pick].lcid);
  } else if (!g_ascii_strcasecmp(body, "General")) {
    general(out, show_minus ? v : fabs(v));
  } else if (!strncmp(body, "General", 7) || strstr(body, "General")) {
    const char *g = strstr(body, "General");
    g_string_append_len(out, body, g - body);
    general(out, show_minus ? v : fabs(v));
    g_string_append(out, g + 7);
  } else {
    render_number(out, body, v, show_minus);
  }
  for (int i = 0; i < n; i++) g_string_free(bodies[i], TRUE);
  return g_string_free(out, FALSE);
}

static char *format_text(const char *code, const char *text) {
  Section sec[4];
  int n = split_sections(code, sec, 4);
  if (n < 4 && !(n == 1 && memchr(sec[0].s, '@', sec[0].len))) return g_strdup(text);
  Section s = n >= 4 ? sec[3] : sec[0];
  GString *body = g_string_new(NULL), *out = g_string_new(NULL);
  gboolean el;
  section_meta(&s, body, &el);
  Tok t[64];
  int nt = tokenize(body->str, t, 64);
  for (int i = 0; i < nt; i++) {
    if (t[i].kind == '@') g_string_append(out, text);
    else if (t[i].kind == 'L') g_string_append_len(out, t[i].lit, t[i].len);
  }
  g_string_free(body, TRUE);
  return g_string_free(out, FALSE);
}

const char *sh_bool_text(gboolean on) { return on ? _("ИСТИНА") : _("ЛОЖЬ"); }

char *sh_cell_display(ShBook *book, const ShCell *cell, guint32 *color_out) {
  if (color_out) *color_out = 0;
  if (!cell) return g_strdup("");
  const ShStyle *st = sh_book_get_style(book, cell->style);
  switch (cell->type) {
  case SH_NUM: return sh_format_number(st->numfmt, cell->v.num, book->date1904, color_out);
  case SH_STR:
    if (st->numfmt && strchr(st->numfmt, '@') && strcmp(st->numfmt, "@")) return format_text(st->numfmt, cell->v.str);
    return g_strdup(cell->v.str);
  case SH_BOOL: return g_strdup(sh_bool_text(cell->v.num != 0));
  case SH_ERR: return g_strdup(cell->v.str ? cell->v.str : "#ERR");
  default: return g_strdup("");
  }
}

static char *plain_number(double v) {
  char buf[64];
  if (v == floor(v) && fabs(v) < 1e15) g_snprintf(buf, sizeof buf, "%.0f", v);
  else {
    g_snprintf(buf, sizeof buf, "%.15g", v);
  }
  for (char *p = buf; *p; p++) if (*p == '.') *p = DEC;
  return g_strdup(buf);
}

char *sh_cell_edit_text(ShBook *book, ShSheet *sh, int r, int c) {
  ShCell *cell = sh_cell(sh, r, c);
  if (!cell) return g_strdup("");
  if (cell->flags & SH_CELL_FORMULA) {
    const char *f = sh_formula(sh, r, c);
    if (f) { char *n = sh_ext_spell(book, f, TRUE), *t = g_strconcat("=", n, NULL); g_free(n); return t; }
  }
  const ShStyle *st = sh_book_get_style(book, cell->style);
  switch (cell->type) {
  case SH_NUM:
    if (sh_numfmt_is_date(st->numfmt)) {
      int y, m, d, hh, mm; double ss;
      sh_serial_to_ymd(cell->v.num, book->date1904, &y, &m, &d, &hh, &mm, &ss);
      gboolean has_time = cell->v.num != floor(cell->v.num);
      if (cell->v.num < 1 && has_time) return g_strdup_printf("%d:%02d:%02d", hh, mm, (int)floor(ss + 0.5));
      if (od_lang() > OD_LANG_RU) {
        int k = od_lang_info(od_lang())->date;
        char *day = k == 3 ? g_strdup_printf("%04d-%02d-%02d", y, m, d) : k == 4 ? g_strdup_printf("%02d/%02d/%04d", d, m, y) : k == 5 ? g_strdup_printf("%04d/%d/%d", y, m, d) : g_strdup_printf("%02d.%02d.%04d", d, m, y);
        if (!has_time) return day;
        char *all = g_strdup_printf("%s %d:%02d:%02d", day, hh, mm, (int)floor(ss + 0.5));
        g_free(day);
        return all;
      }
      if (EN) return has_time ? g_strdup_printf("%d/%d/%04d %d:%02d:%02d", m, d, y, hh, mm, (int)floor(ss + 0.5)) : g_strdup_printf("%d/%d/%04d", m, d, y);
      if (has_time) return g_strdup_printf("%02d.%02d.%04d %d:%02d:%02d", d, m, y, hh, mm, (int)floor(ss + 0.5));
      return g_strdup_printf("%02d.%02d.%04d", d, m, y);
    }
    if (st->numfmt && strchr(st->numfmt, '%') && !strchr(st->numfmt, '"')) {
      char *n = plain_number(cell->v.num * 100);
      char *r2 = g_strconcat(n, "%", NULL);
      g_free(n);
      return r2;
    }
    return plain_number(cell->v.num);
  case SH_STR: return g_strdup(cell->v.str);
  case SH_BOOL: return g_strdup(sh_bool_text(cell->v.num != 0));
  case SH_ERR: return g_strdup(cell->v.str);
  default: return g_strdup("");
  }
}

static gboolean us_grouping(const char *s) {
  if (*s == '+' || *s == '-') s++;
  const char *c = strchr(s, ','), *dot = strchr(s, '.');
  if (!c) return TRUE;
  if (c == s || c - s > 3 || (dot && strrchr(s, ',') > dot)) return FALSE;
  while (*c == ',') {
    if (!g_ascii_isdigit(c[1]) || !g_ascii_isdigit(c[2]) || !g_ascii_isdigit(c[3]) || g_ascii_isdigit(c[4])) return FALSE;
    c += 4;
  }
  return TRUE;
}

static gboolean parse_plain_number(const char *s, gboolean us, double *out) {
  if (us && !us_grouping(s)) return FALSE;
  GString *b = g_string_new(NULL);
  const char *p = s;
  if (*p == '+' || *p == '-') g_string_append_c(b, *p++);
  int seps = 0, commas = 0, dots = 0, digits = 0;
  const char *last_sep = NULL;
  for (const char *q = p; *q; q++) {
    if (*q == ',') { commas++; last_sep = q; }
    else if (*q == '.') { dots++; last_sep = q; }
  }
  seps = commas + dots;
  char dec = 0;
  if (us) { last_sep = strrchr(p, '.'); dec = last_sep && dots == 1 ? '.' : 0; if (dots > 1) { g_string_free(b, TRUE); return FALSE; } }
  else if (last_sep && ((*last_sep == ',' && commas == 1) || (*last_sep == '.' && dots == 1))) dec = *last_sep;
  for (; *p; p++) {
    if (g_ascii_isdigit(*p)) { g_string_append_c(b, *p); digits++; }
    else if (*p == ' ' || *p == '\'') continue;
    else if ((guchar)p[0] == 0xC2 && (guchar)p[1] == 0xA0) { p++; continue; }
    else if ((guchar)p[0] == 0xE2 && (guchar)p[1] == 0x80 && (guchar)p[2] == 0xAF) { p += 2; continue; }
    else if (*p == dec && p == last_sep) g_string_append_c(b, '.');
    else if ((*p == ',' || *p == '.') && (seps > 1 || us) && *p != dec) continue;
    else if ((*p == 'e' || *p == 'E') && digits && (g_ascii_isdigit(p[1]) || ((p[1] == '-' || p[1] == '+') && g_ascii_isdigit(p[2])))) {
      g_string_append_c(b, 'e');
      if (p[1] == '-' || p[1] == '+') g_string_append_c(b, *++p);
    } else { g_string_free(b, TRUE); return FALSE; }
  }
  if (!digits) { g_string_free(b, TRUE); return FALSE; }
  char *end;
  double v = g_ascii_strtod(b->str, &end);
  gboolean ok = *end == 0 && isfinite(v);
  g_string_free(b, TRUE);
  if (ok) *out = v;
  return ok;
}

static gboolean parse_time(const char *s, double *frac) {
  int h, m, sec = 0;
  char tail[8] = "";
  int n = sscanf(s, "%d:%d:%d%7s", &h, &m, &sec, tail);
  if (n < 2) return FALSE;
  if (n == 2) {
    const char *q = strchr(s, ':') + 1;
    while (g_ascii_isdigit(*q)) q++;
    if (*q && *q != ' ') return FALSE;
  }
  if (h < 0 || h > 9999 || m < 0 || m > 59 || sec < 0 || sec > 59) return FALSE;
  *frac = (h * 3600 + m * 60 + sec) / 86400.0;
  return TRUE;
}

static gboolean named_date(const char *t, gboolean d1904, double *v) {
  gboolean month = FALSE, digit = FALSE;
  char *low = g_utf8_strdown(t, -1);
  for (const char *p = low; *p;) {
    if (g_ascii_isdigit(*p)) { digit = TRUE; p++; continue; }
    if (!g_unichar_isalpha(g_utf8_get_char(p))) {
      if (!strchr(" ,.-/:", *p)) goto no;
      p++;
      continue;
    }
    const char *q = p;
    while (g_unichar_isalpha(g_utf8_get_char(q))) q = g_utf8_next_char(q);
    char *w = g_strndup(p, q - p);
    gboolean hit = FALSE;
    for (int i = 0; i < 12 && !hit; i++) {
      const char *forms[] = {mon_en[i], mon_nom[i], mon_gen[i], mon_short[i], mon_short_nom[i], od_calendar_name("months", i), od_calendar_name("months-of", i), od_calendar_name("mon", i)};
      for (int k = 0; k < 8 && !hit; k++) {
        char *f = g_utf8_strdown(forms[k], -1);
        hit = !strcmp(f, w) || (!k && !strncmp(f, w, 3) && (!w[3] || !strcmp(w, "sept")));
        g_free(f);
      }
    }
    if (hit && month) hit = FALSE;
    else if (hit) month = TRUE;
    else hit = month && (!strcmp(w, "г") || !strcmp(w, "am") || !strcmp(w, "pm"));
    g_free(w);
    if (!hit) goto no;
    p = q;
  }
  g_free(low);
  return month && digit && fx_parse_date(t, d1904, v);
no:
  g_free(low);
  return FALSE;
}

static ShInputKind parse_input(const char *text, gboolean date1904, gboolean us, gboolean names, double *value) {
  char *t = g_strstrip(g_strdup(text ? text : ""));
  ShInputKind kind = SH_IN_TEXT;
  double v = 0;
  int len = strlen(t);
  if (!len) goto done;
  if (!g_ascii_strcasecmp(t, "TRUE") || !strcmp(t, "ИСТИНА") || !strcmp(t, "истина")) { v = 1; kind = SH_IN_BOOL; goto done; }
  if (!g_ascii_strcasecmp(t, "FALSE") || !strcmp(t, "ЛОЖЬ") || !strcmp(t, "ложь")) { v = 0; kind = SH_IN_BOOL; goto done; }
  if (t[len - 1] == '%') {
    t[len - 1] = 0;
    g_strchomp(t);
    if (parse_plain_number(t, us, &v)) { v /= 100; kind = SH_IN_PERCENT; }
    goto done;
  }
  {
    int a, b, c, consumed = 0;
    char s1, s2;
    if (sscanf(t, "%d%c%d%c%d%n", &a, &s1, &b, &s2, &c, &consumed) == 5 && s1 == s2 && (s1 == '-' || s1 == '.' || s1 == '/')) {
      int y, m, d;
      if (a > 31) { y = a; m = b; d = c; }
      else { d = a; m = b; y = c < 100 ? (c < 50 ? 2000 + c : 1900 + c) : c; }
      if (s1 == '/' && a <= 12 && us && od_lang() == OD_LANG_EN) { d = b; m = a; }
      if (m >= 1 && m <= 12 && d >= 1 && d <= 31 && y >= 1900 && y <= 9999) {
        double frac = 0;
        const char *rest = t + consumed;
        while (*rest == ' ' || *rest == 'T') rest++;
        if (*rest && !parse_time(rest, &frac)) goto done;
        v = sh_ymd_to_serial(y, m, d, date1904) + frac;
        kind = SH_IN_DATE;
        goto done;
      }
    }
    double frac;
    if (strchr(t, ':') && parse_time(t, &frac)) { v = frac; kind = SH_IN_DATE; goto done; }
  }
  if (parse_plain_number(t, us, &v)) { kind = SH_IN_NUMBER; goto done; }
  if (names && named_date(t, date1904, &v)) { kind = SH_IN_DATE; goto done; }
  static const char *cur[] = {"₽", "руб.", "руб", "р.", "$", "€", "₸", "£", "₴", "₺", "R$", "zł", "¥", "₩", "soʻm"};
  for (guint i = 0; i < G_N_ELEMENTS(cur); i++) {
    int cl = strlen(cur[i]);
    char *num = NULL;
    if (g_str_has_prefix(t, cur[i])) num = g_strdup(t + cl);
    else if (len > cl && g_str_has_suffix(t, cur[i])) num = g_strndup(t, len - cl);
    if (num) {
      g_strstrip(num);
      gboolean ok = parse_plain_number(num, us, &v);
      g_free(num);
      if (ok) { kind = SH_IN_CURRENCY; goto done; }
    }
  }
done:
  g_free(t);
  if (value) *value = v;
  return kind;
}

ShInputKind sh_parse_input(const char *text, gboolean date1904, double *value) {
  return parse_input(text, date1904, od_decimal_point() == '.', TRUE, value);
}
ShInputKind sh_parse_neutral(const char *text, gboolean date1904, double *value) {
  return parse_input(text, date1904, FALSE, FALSE, value);
}

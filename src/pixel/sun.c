#include "sun.h"
#include "mode.h"
#include "settings.h"
#include <math.h>
#include <string.h>

static double angle(const char *s, int deg) {
  char b[16] = "";
  int n = 1 + strspn(s + 1, "0123456789");
  g_strlcpy(b, s, MIN((int)sizeof b, n + 1));
  int digits = n - 1;
  double v = 0;
  for (int i = 1; i <= deg && i < n; i++) v = v * 10 + (b[i] - '0');
  if (digits >= deg + 2) v += ((b[deg + 1] - '0') * 10 + (b[deg + 2] - '0')) / 60.0;
  return *s == '-' ? -v : v;
}

static gboolean place(double *lat, double *lon) {
  static int known;
  static double la, lo;
  if (!known) {
    known = 2;
    GTimeZone *z = g_time_zone_new_local();
    const char *name = g_time_zone_get_identifier(z);
    char *table = NULL;
    static const char *const files[] = {"/usr/share/zoneinfo/zone.tab", "/usr/share/zoneinfo/zone1970.tab"};
    for (int f = 0; f < 2 && known == 2; f++) {
      if (!g_file_get_contents(files[f], &table, NULL, NULL)) continue;
      char **l = g_strsplit(table, "\n", -1);
      for (char **p = l; *p; p++) {
        if (**p == '#') continue;
        char **c = g_strsplit(*p, "\t", 4);
        if (g_strv_length(c) >= 3 && !strcmp(c[2], name) && strlen(c[1]) >= 10 && strchr("+-", c[1][0])) {
          const char *second = strpbrk(c[1] + 1, "+-");
          if (second) { la = angle(c[1], 2); lo = angle(second, 3); known = 1; }
        }
        g_strfreev(c);
      }
      g_strfreev(l);
      g_free(table);
    }
    g_time_zone_unref(z);
  }
  *lat = la; *lon = lo;
  return known == 1;
}

gboolean sky_here(double *lat, double *lon, char **city) {
  if (!place(lat, lon)) return FALSE;
  GTimeZone *z = g_time_zone_new_local();
  const char *name = g_time_zone_get_identifier(z), *cut = strrchr(name, '/');
  *city = g_strdelimit(g_strdup(cut ? cut + 1 : name), "_", ' ');
  g_time_zone_unref(z);
  return TRUE;
}

void sky_now(Sky *s, double t) { sky_at(s, t, NULL); }

void sky_at(Sky *s, double t, const SkyPlace *at) {
  GTimeZone *zone = at && at->zone ? g_time_zone_new_identifier(at->zone) : NULL;
  if (!zone) zone = g_time_zone_new_local();
  GDateTime *d = g_date_time_new_from_unix_utc((gint64)t), *there = d ? g_date_time_to_timezone(d, zone) : NULL;
  if (d) g_date_time_unref(d);
  d = there ? there : g_date_time_new_now(zone);
  g_time_zone_unref(zone);
  int day = g_date_time_get_day_of_year(d);
  double lat = 45, lon = 0, off = g_date_time_get_utc_offset(d) / 3.6e9, noon = 12.3;
  s->hour = g_date_time_get_hour(d) + g_date_time_get_minute(d) / 60.0 + g_date_time_get_second(d) / 3600.0;
  s->day = day + 366 * g_date_time_get_year(d);
  if (at) { lat = at->lat; lon = at->lon; noon = 12 + off - lon / 15; }
  else if (place(&lat, &lon)) noon = 12 + off - lon / 15;
  double b = 2 * G_PI * (day - 81) / 365, eq = (9.87 * sin(2 * b) - 7.53 * cos(b) - 1.5 * sin(b)) / 60;
  double dec = -23.44 * G_PI / 180 * cos(2 * G_PI * (day + 10) / 365), la = lat * G_PI / 180;
  double c = (sin(-.833 * G_PI / 180) - sin(la) * sin(dec)) / (cos(la) * cos(dec));
  double half = CLAMP(acos(CLAMP(c, -1, 1)) * 12 / G_PI, 2.5, 9.5);
  noon = CLAMP(noon - eq, 10.5, 14.5);
  s->rise = noon - half;
  s->set = noon + half;
  s->south = lat < 0;
  int m = g_date_time_get_month(d);
  s->season = (m % 12 / 3 + (s->south ? 2 : 0)) % 4;
  int md = m * 100 + g_date_time_get_day_of_month(d);
  s->shower = (md >= 811 && md <= 814) || (md >= 1212 && md <= 1215) || md == 103 || md == 104 || (md >= 421 && md <= 423);
  s->winter = fabs(lat) > 33 && (s->south ? m >= 6 && m <= 8 : m == 12 || m <= 2);
  s->moon = fmod((t - 947182440) / 86400 / 29.530589, 1);
  if (s->moon < 0) s->moon += 1;
  g_date_time_unref(d);
  d = g_date_time_new_from_unix_local((gint64)t);
  if (!d) d = g_date_time_new_now_local();
  m = g_date_time_get_month(d);
  int dd = g_date_time_get_day_of_month(d), y = g_date_time_get_year(d);
  s->feast = !od_pixels_on() || !od_setting_bool("holidays", TRUE) ? 0 : m == 12 && dd >= 15 ? y + 1 : m == 1 && dd <= 14 ? y : 0;
  s->spook = od_pixels_on() && od_setting_bool("holidays", TRUE) && ((m == 10 && dd >= 24) || (m == 11 && dd <= 2));
  s->nauryz = od_pixels_on() && od_setting_bool("holidays", TRUE) && m == 3 && dd >= 14 && dd <= 25 ? 1 + (od_setting_int("nauryz", 0) == y) : 0;
  s->to_new = 0;
  if (s->feast) {
    GDateTime *n = g_date_time_new_local(s->feast, 1, 1, 0, 0, 0);
    s->to_new = g_date_time_to_unix(n) - t;
    g_date_time_unref(n);
  }
  g_date_time_unref(d);
}

double sky_clock(void) {
  static double shift;
  static gboolean known;
  if (!known) { const char *h = g_getenv("OD_CLOCK"); shift = h ? g_ascii_strtod(h, NULL) : 0; known = TRUE; }
  return g_get_real_time() / 1e6 + shift;
}

SkyDress sky_dress(void) {
  Sky s;
  sky_now(&s, sky_clock());
  return s.feast ? SKY_NEW_YEAR : s.spook ? SKY_HALLOWEEN : s.nauryz == 2 ? SKY_NAURYZ : SKY_PLAIN;
}

gboolean sky_nauryz_days(void) {
  Sky s;
  sky_now(&s, sky_clock());
  return s.nauryz > 0;
}

void sky_nauryz_welcome(gboolean on) {
  GDateTime *d = g_date_time_new_from_unix_local((gint64)sky_clock());
  od_setting_set_int("nauryz", on && d ? g_date_time_get_year(d) : 0);
  if (d) g_date_time_unref(d);
}

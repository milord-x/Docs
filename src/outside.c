#include "outside.h"
#include "ai/net.h"
#include "i18n.h"
#include "mode.h"
#include <json-glib/json-glib.h>
#include <math.h>
#include <string.h>

#define FRESH (15 * 60)
#define STALE (3 * 3600)
#define MEMORY (7 * 86400)

static struct {
  gboolean read;
  SkyPlace at; gboolean placed;
  char *zone, *city;
  OdWeather now; gint64 when;
  OdWeather last; gboolean had;
  gboolean watching;
  gint64 next; int failed; gboolean busy;
  guint age, asked;
} O;

static gint64 clock_s(void) { return g_get_real_time() / G_USEC_PER_SEC; }

static void load(void) {
  if (O.read) return;
  O.read = TRUE;
  O.placed = FALSE;
  g_clear_pointer(&O.zone, g_free);
  g_clear_pointer(&O.city, g_free);
  char *v = od_setting_string("outside_place", ""), **p = g_strsplit(v, ";", 4);
  if (g_strv_length(p) == 4) {
    double lat = g_ascii_strtod(p[0], NULL), lon = g_ascii_strtod(p[1], NULL);
    if (isfinite(lat) && isfinite(lon) && fabs(lat) <= 90 && fabs(lon) <= 180) {
      O.zone = g_strdup(p[2]);
      O.city = g_strdup(p[3]);
      O.at = (SkyPlace){lat, lon, *O.zone ? O.zone : NULL};
      O.placed = TRUE;
    }
  }
  g_strfreev(p);
  g_free(v);
  O.had = FALSE;
  v = od_setting_string("outside_last", "");
  p = g_strsplit(v, ";", 4);
  if (O.placed && g_strv_length(p) == 4 && fabs(g_ascii_strtod(p[2], NULL) - O.at.lat) < .02 && fabs(g_ascii_strtod(p[3], NULL) - O.at.lon) < .02) {
    gint64 at = g_ascii_strtoll(p[1], NULL, 10), age = clock_s() - at;
    char **f = g_strsplit(p[0], ",", 6);
    if (g_strv_length(f) == 6 && age >= 0 && age < MEMORY) {
      double v5[6];
      for (int i = 0; i < 6; i++) v5[i] = g_ascii_strtod(f[i], NULL);
      if (v5[0] >= 0 && v5[0] <= 99 && v5[1] <= 100 && v5[2] >= 0 && v5[2] <= 120 && v5[3] >= 0 && v5[3] <= 360 && v5[4] >= 0 && v5[4] <= 50 && v5[5] >= -100 && v5[5] <= 70) {
        O.last = (OdWeather){(int)v5[0], v5[5], v5[1], v5[2], v5[3], v5[4]};
        O.had = TRUE;
        O.age++;
      }
    }
    g_strfreev(f);
  }
  g_strfreev(p);
  g_free(v);
}

static void remember(const OdWeather *w) {
  char n[6][G_ASCII_DTOSTR_BUF_SIZE], a[G_ASCII_DTOSTR_BUF_SIZE], b[G_ASCII_DTOSTR_BUF_SIZE];
  double v[6] = {w->code, w->cloud, w->wind, w->from, w->depth, w->degrees};
  for (int i = 0; i < 6; i++) g_ascii_formatd(n[i], sizeof n[i], "%.1f", v[i]);
  char *s = g_strdup_printf("%s,%s,%s,%s,%s,%s;%" G_GINT64_FORMAT ";%s;%s", n[0], n[1], n[2], n[3], n[4], n[5], clock_s(),
                            g_ascii_formatd(a, sizeof a, "%.2f", O.at.lat), g_ascii_formatd(b, sizeof b, "%.2f", O.at.lon));
  od_setting_set_string("outside_last", s);
  g_free(s);
  O.last = *w;
  O.had = TRUE;
}

gboolean od_outside_on(void) { load(); return O.placed && od_pixels_on() && od_setting_bool("outside", FALSE); }
const SkyPlace *od_outside_place(void) { return od_outside_on() ? &O.at : NULL; }
char *od_outside_city(void) { load(); return g_strdup(O.city ? O.city : ""); }
guint od_outside_age(void) { return O.age; }

static void forget(void) { O.when = O.next = 0; O.failed = 0; O.busy = FALSE; O.asked++; }

void od_outside_changed(void) { if (!od_outside_on()) forget(); O.age++; }

void od_outside_set_city(const char *name, double lat, double lon, const char *zone) {
  char a[G_ASCII_DTOSTR_BUF_SIZE], b[G_ASCII_DTOSTR_BUF_SIZE];
  char *clean = g_strdelimit(g_strdup(name), "\n\r", ' '), *z = g_strdelimit(g_strdup(zone ? zone : ""), ";\n\r", ' ');
  char *v = g_strconcat(g_ascii_formatd(a, sizeof a, "%.2f", lat), ";", g_ascii_formatd(b, sizeof b, "%.2f", lon), ";", z, ";", clean, NULL);
  od_setting_set_string("outside_place", v);
  g_free(v); g_free(clean); g_free(z);
  O.read = FALSE;
  forget();
  O.age++;
}

static gboolean fresh(void) { return od_outside_on() && O.when && clock_s() - O.when < STALE; }

const OdWeather *od_outside_weather(void) {
  if (fresh()) return &O.now;
  return od_outside_on() && O.had ? &O.last : NULL;
}

gboolean od_outside_remembered(void) { return !fresh() && od_outside_weather() != NULL; }

gboolean od_outside_degrees(int *degrees) {
  int unit = od_setting_int("outside_degrees", 0);
  const OdWeather *w = unit && fresh() ? &O.now : NULL;
  if (!w) return FALSE;
  *degrees = (int)lround(unit == 2 ? w->degrees * 9 / 5 + 32 : w->degrees);
  return TRUE;
}

static JsonObject *object_of(GBytes *body, int status, JsonParser **keep) {
  gsize n;
  const char *d = body ? g_bytes_get_data(body, &n) : NULL;
  *keep = NULL;
  if (!d || status != 200) return NULL;
  JsonParser *p = json_parser_new();
  JsonNode *r = json_parser_load_from_data(p, d, n, NULL) ? json_parser_get_root(p) : NULL;
  if (!r || !JSON_NODE_HOLDS_OBJECT(r)) { g_object_unref(p); return NULL; }
  *keep = p;
  return json_node_get_object(r);
}

static gboolean number(JsonObject *o, const char *k, double lo, double hi, double *out) {
  JsonNode *n = json_object_get_member(o, k);
  if (!n || !JSON_NODE_HOLDS_VALUE(n)) return FALSE;
  GType t = json_node_get_value_type(n);
  if (t != G_TYPE_INT64 && t != G_TYPE_DOUBLE) return FALSE;
  double v = json_node_get_double(n);
  if (!isfinite(v) || v < lo || v > hi) return FALSE;
  *out = v;
  return TRUE;
}
static const char *words(JsonObject *o, const char *k) {
  JsonNode *n = json_object_get_member(o, k);
  return n && JSON_NODE_HOLDS_VALUE(n) && json_node_get_value_type(n) == G_TYPE_STRING ? json_node_get_string(n) : NULL;
}

static void weather_got(GBytes *body, const char *type, int status, gpointer data) {
  if (GPOINTER_TO_UINT(data) != O.asked) return;
  JsonParser *keep;
  JsonObject *o = object_of(body, status, &keep);
  JsonNode *c = o ? json_object_get_member(o, "current") : NULL;
  OdWeather w = {.cloud = -1, .from = 270, .wind = 3};
  double code;
  O.busy = FALSE;
  if (c && JSON_NODE_HOLDS_OBJECT(c) && number(json_node_get_object(c), "weather_code", 0, 99, &code) && number(json_node_get_object(c), "temperature_2m", -100, 70, &w.degrees)) {
    o = json_node_get_object(c);
    w.code = code;
    number(o, "cloud_cover", 0, 100, &w.cloud);
    number(o, "wind_speed_10m", 0, 120, &w.wind);
    number(o, "wind_direction_10m", 0, 360, &w.from);
    number(o, "snow_depth", 0, 50, &w.depth);
    O.now = w;
    O.when = clock_s();
    O.next = O.when + FRESH;
    O.failed = 0;
    O.age++;
    remember(&w);
  } else {
    static const int wait[] = {15, 60, 180, 600};
    O.next = clock_s() + wait[MIN(O.failed, 3)];
    O.failed++;
  }
  if (keep) g_object_unref(keep);
}

static gboolean pretend(void) {
  const char *e = g_getenv("OD_WEATHER");
  static gint64 from;
  if (!e) return FALSE;
  if (!from) from = g_get_monotonic_time();
  if (O.when && O.next > clock_s()) return TRUE;
  if (g_get_monotonic_time() - from < g_ascii_strtod(e, NULL) * 1e6) return TRUE;
  const char *l = strchr(e, ';');
  char **p = g_strsplit(l ? l + 1 : e, ",", 6);
  double v[6] = {0, -1, 10, 3, 270, 0};
  for (int i = 0; i < 6 && p[i]; i++) v[i] = g_ascii_strtod(p[i], NULL);
  g_strfreev(p);
  O.now = (OdWeather){v[0], v[2], v[1], v[3], v[4], v[5]};
  O.when = clock_s();
  O.next = O.when + 86400;
  O.age++;
  return TRUE;
}

static void network_back(GNetworkMonitor *m, gboolean up, gpointer d) {
  if (up && !od_net_offline() && !O.busy && !fresh()) { O.next = 0; O.failed = 0; }
}

void od_outside_want(void) {
  if (!O.watching) { O.watching = TRUE; g_signal_connect(g_network_monitor_get_default(), "network-changed", G_CALLBACK(network_back), NULL); }
  if (O.busy || !od_outside_on() || pretend()) return;
  if (od_net_offline() && !fresh()) { O.next = clock_s() + 60; return; }
  gint64 t = clock_s();
  if (t < O.next && O.next - t <= FRESH) return;
  if (O.when && t - O.when >= STALE) { O.when = 0; O.age++; }
  char a[G_ASCII_DTOSTR_BUF_SIZE], b[G_ASCII_DTOSTR_BUF_SIZE];
  char *url = g_strdup_printf("https://api.open-meteo.com/v1/forecast?latitude=%s&longitude=%s&current=weather_code,temperature_2m,cloud_cover,wind_speed_10m,wind_direction_10m,snow_depth&wind_speed_unit=ms",
                              g_ascii_formatd(a, sizeof a, "%.1f", O.at.lat), g_ascii_formatd(b, sizeof b, "%.1f", O.at.lon));
  O.busy = TRUE;
  od_http_get(url, 1 << 16, NULL, weather_got, GUINT_TO_POINTER(O.asked));
  g_free(url);
}

typedef struct { OdCitiesCb cb; gpointer data; } Find;

static void city_free(gpointer p) { OdCity *c = p; g_free(c->name); g_free(c->where); g_free(c->zone); g_free(c); }

static void cities_got(GBytes *body, const char *type, int status, gpointer data) {
  Find *f = data;
  JsonParser *keep;
  JsonObject *o = object_of(body, status, &keep);
  GPtrArray *a = o ? g_ptr_array_new_with_free_func(city_free) : NULL;
  JsonNode *l = o ? json_object_get_member(o, "results") : NULL;
  JsonArray *r = l && JSON_NODE_HOLDS_ARRAY(l) ? json_node_get_array(l) : NULL;
  for (guint i = 0; r && i < json_array_get_length(r) && a->len < 8; i++) {
    JsonNode *n = json_array_get_element(r, i);
    if (!JSON_NODE_HOLDS_OBJECT(n)) continue;
    JsonObject *q = json_node_get_object(n);
    OdCity c = {0};
    const char *name = words(q, "name"), *land = words(q, "country"), *part = words(q, "admin1");
    if (!name || !number(q, "latitude", -90, 90, &c.lat) || !number(q, "longitude", -180, 180, &c.lon)) continue;
    if (part && !strcmp(part, name)) part = NULL;
    c.name = g_strdup(name);
    c.where = g_strconcat(part ? part : "", part && land ? ", " : "", land ? land : "", NULL);
    c.zone = g_strdup(words(q, "timezone"));
    g_ptr_array_add(a, g_memdup2(&c, sizeof c));
  }
  f->cb(a, f->data);
  if (a) g_ptr_array_unref(a);
  if (keep) g_object_unref(keep);
  g_free(f);
}

void od_outside_find(const char *text, OdCitiesCb cb, gpointer data) {
  Find *f = g_new0(Find, 1);
  *f = (Find){cb, data};
  char *q = g_uri_escape_string(text, NULL, FALSE);
  char *url = g_strdup_printf("https://geocoding-api.open-meteo.com/v1/search?name=%s&count=8&format=json&language=%s", q, od_lang_info(od_lang())->code);
  od_http_get(url, 1 << 18, NULL, cities_got, f);
  g_free(url);
  g_free(q);
}

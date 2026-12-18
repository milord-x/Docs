#include "chart-priv.h"
#include "util.h"
#include <string.h>

enum { MAX_XML = 64 << 20, MAX_PTS = 4000000 };

static int digit(char ch) {
  return ch >= 'A' && ch <= 'Z' ? ch - 'A' : ch >= 'a' && ch <= 'z' ? ch - 'a' + 26 : ch >= '0' && ch <= '9' ? ch - '0' + 52 : ch == '_' ? 62 : ch == '-' ? 63 : -1;
}

static void decode_ring(const char *s, gsize len, double unit, GArray *xy, GArray *ends) {
  guint64 n = 0;
  int k = 0;
  gint64 x = 0, y = 0;
  guint start = xy->len;
  for (gsize i = 0; i < len && xy->len < MAX_PTS; i++) {
    int b = digit(s[i]);
    if (b < 0 || k > 55) break;
    n |= (guint64)(b & 31) << k;
    k += 5;
    if (b >= 32) continue;
    guint64 dg = (guint64)((sqrt(8. * (double)n + 5) - 1) / 2);
    while (dg * (dg + 1) / 2 > n) dg--;
    guint64 ny = n - dg * (dg + 1) / 2, nx = dg - ny;
    x += (gint64)(nx >> 1) ^ -(gint64)(nx & 1);
    y += (gint64)(ny >> 1) ^ -(gint64)(ny & 1);
    n = 0;
    k = 0;
    double p[2] = {x * unit, y * unit};
    if (!(fabs(p[0]) <= 400 && fabs(p[1]) <= 90.1)) break;
    g_array_append_vals(xy, p, 2);
  }
  if (xy->len - start < 6) { g_array_set_size(xy, start); return; }
  int e = xy->len / 2;
  g_array_append_val(ends, e);
}

static void region_free(gpointer p) {
  ChRegion *r = p;
  g_free(r->id);
  g_strfreev(r->names);
  g_free(r->xy);
  g_free(r->ring);
  g_free(r);
}

static ChRegion *region_take(char *id, GPtrArray *names, const char *title, GArray *xy, GArray *ends) {
  ChRegion *r = g_new0(ChRegion, 1);
  r->id = id;
  g_ptr_array_add(names, NULL);
  r->names = (char **)g_ptr_array_free(names, FALSE);
  r->title = g_intern_string(title);
  r->n_ring = ends->len;
  r->x0 = r->y0 = INFINITY;
  r->x1 = r->y1 = -INFINITY;
  for (guint i = 0; i + 1 < xy->len; i += 2) {
    double x = g_array_index(xy, double, i), y = g_array_index(xy, double, i + 1);
    r->x0 = MIN(r->x0, x); r->x1 = MAX(r->x1, x);
    r->y0 = MIN(r->y0, y); r->y1 = MAX(r->y1, y);
  }
  r->xy = (double *)g_array_free(xy, FALSE);
  r->ring = (int *)g_array_free(ends, FALSE);
  r->value = NAN;
  r->row = -1;
  return r;
}

char *ch_geo_norm(const char *name) {
  char *d = g_utf8_normalize(name ? name : "", -1, G_NORMALIZE_NFD), *l = g_utf8_strdown(d ? d : "", -1);
  GString *o = g_string_new(NULL);
  for (const char *p = l; *p; p = g_utf8_next_char(p)) {
    gunichar u = g_utf8_get_char(p);
    if (g_unichar_isalnum(u)) g_string_append_unichar(o, u);
  }
  g_free(d);
  g_free(l);
  if (g_str_has_prefix(o->str, "the") && o->len > 6) g_string_erase(o, 0, 3);
  return g_string_free(o, FALSE);
}

GPtrArray *ch_geo_world(void) {
  static GPtrArray *world;
  if (world) return world;
  world = g_ptr_array_new();
  GBytes *b = g_resources_lookup_data("/docs/map/world.txt", 0, NULL);
  if (!b) return world;
  gsize n;
  const char *t = g_bytes_get_data(b, &n);
  char *s = g_strndup(t, n);
  char **lines = g_strsplit(s, "\n", -1);
  for (char **l = lines; *l; l++) {
    char **f = g_strsplit(*l, ";", 4);
    if (g_strv_length(f) == 4) {
      GArray *xy = g_array_new(FALSE, FALSE, sizeof(double)), *ends = g_array_new(FALSE, FALSE, sizeof(int));
      GPtrArray *names = g_ptr_array_new();
      for (int i = 0; i < 2; i++) if (*f[i]) g_ptr_array_add(names, ch_geo_norm(f[i]));
      char **nm = g_strsplit(f[2], "|", -1), **rg = g_strsplit(f[3], ",", -1);
      for (char **p = nm; *p; p++) g_ptr_array_add(names, ch_geo_norm(*p));
      for (char **p = rg; *p; p++) decode_ring(*p, strlen(*p), .01, xy, ends);
      g_ptr_array_add(world, region_take(g_strdup(f[0]), names, nm[0] ? nm[0] : "", xy, ends));
      g_strfreev(nm);
      g_strfreev(rg);
    }
    g_strfreev(f);
  }
  g_strfreev(lines);
  g_free(s);
  g_bytes_unref(b);
  return world;
}

static GBytes *inflate(const char *base64) {
  gsize n;
  guchar *raw = g_base64_decode(base64, &n);
  GZlibDecompressor *z = g_zlib_decompressor_new(G_ZLIB_COMPRESSOR_FORMAT_RAW);
  GByteArray *out = g_byte_array_new();
  gsize at = 0;
  char *buf = g_malloc(65536);
  gboolean ok = FALSE;
  while (out->len < MAX_XML) {
    gsize rd = 0, wr = 0;
    GConverterResult r = g_converter_convert(G_CONVERTER(z), raw + at, n - at, buf, 65536, G_CONVERTER_INPUT_AT_END, &rd, &wr, NULL);
    if (r == G_CONVERTER_ERROR) { ok = out->len > 0; break; }
    g_byte_array_append(out, (guint8 *)buf, wr);
    at += rd;
    if (r == G_CONVERTER_FINISHED) { ok = TRUE; break; }
    if (!rd && !wr) break;
  }
  g_free(buf);
  g_free(raw);
  g_object_unref(z);
  if (ok) return g_byte_array_free_to_bytes(out);
  g_byte_array_unref(out);
  return NULL;
}

static char *geo_key(xmlNodePtr n) {
  char *a = od_xml_attr(n, "latitude"), *b = od_xml_attr(n, "longitude"), *k = g_strdup_printf("%s %s", a ? a : "", b ? b : "");
  g_free(a);
  g_free(b);
  return k;
}

static void add_name(GPtrArray *names, char *s) {
  if (s && *s) {
    char *n = ch_geo_norm(s);
    if (*n && names->len < 64) g_ptr_array_add(names, n); else g_free(n);
  }
  g_free(s);
}

void ch_geo_cache(OdChart *c, const char *base64) {
  GBytes *b = base64 ? inflate(base64) : NULL;
  xmlDocPtr doc = b ? od_xml_parse(b) : NULL;
  if (b) g_bytes_unref(b);
  xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL;
  if (!root) { if (doc) xmlFreeDoc(doc); return; }
  GHashTable *ent = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  GHashTable *asked = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
  GHashTable *types = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  OD_XML_FOREACH(q, od_xml_child(root, "geoDataPointToEntityQueryResults")) {
    xmlNodePtr e = od_xml_child(q, "geoDataPointToEntityQuery"), p = od_xml_child(q, "geoDataPointQuery");
    char *id = od_xml_attr(e, "entityId"), *ty = od_xml_attr(e, "entityType");
    if (p && id) {
      g_hash_table_insert(ent, geo_key(p), g_strdup(id));
      if (ty) g_hash_table_add(types, g_strdup(ty));
    }
    g_free(ty);
    g_free(id);
  }
  OD_XML_FOREACH(q, od_xml_child(root, "geoLocationQueryResults")) {
    xmlNodePtr qu = od_xml_child(q, "geoLocationQuery"), loc = od_xml_child(od_xml_child(q, "geoLocations"), "geoLocation");
    char *k = loc ? geo_key(loc) : NULL, *id = k ? g_hash_table_lookup(ent, k) : NULL, *ty = qu ? od_xml_attr(qu, "entityType") : NULL;
    if (id && ty) {
      GPtrArray *nm = g_hash_table_lookup(asked, id);
      if (!nm) g_hash_table_insert(asked, g_strdup(id), nm = g_ptr_array_new_with_free_func(g_free));
      g_ptr_array_add(nm, od_xml_attr(qu, ty));
    }
    g_free(ty);
    g_free(k);
  }
  GPtrArray *geo = g_ptr_array_new_with_free_func(region_free);
  OD_XML_FOREACH(q, od_xml_child(root, "geoDataEntityQueryResults")) {
    xmlNodePtr e = od_xml_child(q, "geoDataEntityQuery"), g = od_xml_child(q, "geoData");
    char *ty = e ? od_xml_attr(e, "entityType") : NULL;
    if (!g || !ty || !g_hash_table_contains(types, ty)) { g_free(ty); continue; }
    g_free(ty);
    GArray *xy = g_array_new(FALSE, FALSE, sizeof(double)), *ends = g_array_new(FALSE, FALSE, sizeof(int));
    OD_XML_FOREACH(p, od_xml_child(g, "geoPolygons")) {
      char *rings = od_xml_attr(p, "pcaRings");
      char **v = rings ? g_strsplit(rings, ",", -1) : NULL;
      for (int i = 1; v && v[0] && v[i]; i++) decode_ring(v[i], strlen(v[i]), 1e-5, xy, ends);
      g_strfreev(v);
      g_free(rings);
    }
    char *id = od_xml_attr(g, "entityId"), *title = od_xml_attr(g, "entityName");
    GPtrArray *names = g_ptr_array_new(), *nm = id ? g_hash_table_lookup(asked, id) : NULL;
    for (guint i = 0; nm && i < nm->len; i++) add_name(names, g_strdup(nm->pdata[i]));
    add_name(names, g_strdup(title));
    g_ptr_array_add(geo, region_take(id ? id : g_strdup(""), names, title ? title : "", xy, ends));
    g_free(title);
  }
  g_hash_table_unref(ent);
  g_hash_table_unref(asked);
  g_hash_table_unref(types);
  xmlFreeDoc(doc);
  if (geo->len) c->cx->geo = geo; else g_ptr_array_unref(geo);
}

void ch_geo_assign(OdChart *c, GPtrArray *regions, ChCxSer *s, int n) {
  GHashTable *h = g_hash_table_new(g_str_hash, g_str_equal);
  for (guint i = 0; i < regions->len; i++) {
    ChRegion *r = regions->pdata[i];
    r->row = -1;
    r->value = NAN;
    for (char **p = r->names; *p; p++) if (!g_hash_table_contains(h, *p)) g_hash_table_insert(h, *p, r);
  }
  int lv = ch_cx_levels(s->cat, n);
  for (int i = 0; i < n; i++) {
    const char *leaf = NULL;
    for (int k = lv - 1; k >= 0 && !leaf; k--) leaf = ch_cx_level(s->cat, n, i, k);
    char *key = ch_geo_norm(leaf);
    ChRegion *r = *key ? g_hash_table_lookup(h, key) : NULL;
    g_free(key);
    if (!r) continue;
    double v = ch_val(s->val, i);
    r->row = i;
    if (!isnan(v)) r->value = isnan(r->value) ? v : r->value + v;
  }
  g_hash_table_unref(h);
}

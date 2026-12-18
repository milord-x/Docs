#include "ods_priv.h"
#include "util.h"
#include <archive.h>
#include <archive_entry.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>

OdsPkg *ods_pkg_new(void) {
  OdsPkg *p = g_new0(OdsPkg, 1);
  p->names = g_ptr_array_new_with_free_func(g_free);
  p->data = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_bytes_unref);
  return p;
}

void ods_pkg_free(OdsPkg *p) {
  if (!p) return;
  g_ptr_array_unref(p->names);
  g_hash_table_unref(p->data);
  g_free(p);
}

static gboolean str_eq(gconstpointer a, gconstpointer b) { return !strcmp(a, b); }

void ods_pkg_put(OdsPkg *p, const char *name, GBytes *b) {
  guint i;
  gboolean had = g_ptr_array_find_with_equal_func(p->names, name, str_eq, &i);
  if (!b) {
    if (had) g_ptr_array_remove_index(p->names, i);
    g_hash_table_remove(p->data, name);
    return;
  }
  if (!had) g_ptr_array_add(p->names, g_strdup(name));
  g_hash_table_replace(p->data, g_strdup(name), b);
}

GBytes *ods_pkg_get(OdsPkg *p, const char *name) { return g_hash_table_lookup(p->data, name); }

static void flat_split(OdsPkg *p, xmlDocPtr doc, const char *dir);

static void set_href(xmlNodePtr n, const char *to) {
  static const xmlChar *const xl = (const xmlChar *)"http://www.w3.org/1999/xlink";
  xmlNsPtr ns = xmlSearchNsByHref(n->doc, n, xl);
  if (!ns) ns = xmlNewNs(n, xl, (const xmlChar *)"xlink");
  xmlSetNsProp(n, ns, (const xmlChar *)"href", (const xmlChar *)to);
}

static void take_parts(OdsPkg *p, xmlNodePtr n, int *count, int depth, GString *man) {
  for (xmlNodePtr c = n->children, next; c && depth < 200; c = next) {
    next = c->next;
    if (c->type != XML_ELEMENT_NODE) continue;
    gboolean pic = od_xml_is(c, "binary-data") && od_xml_is(n, "image"), obj = od_xml_is(c, "document") && od_xml_is(n, "object");
    if (!pic && !obj) { take_parts(p, c, count, depth + 1, man); continue; }
    if (obj) {
      char *mt = od_xml_attr(c, "mimetype"), *dir = g_strdup_printf("Object flat%d/", ++*count), *to = g_strdup_printf("./Object flat%d", *count);
      xmlDocPtr d = xmlNewDoc((const xmlChar *)"1.0");
      xmlNodePtr r = xmlDocCopyNode(c, d, 1);
      if (r) {
        xmlDocSetRootElement(d, r);
        flat_split(p, d, dir);
        char *esc = g_markup_escape_text(mt ? mt : "", -1);
        g_string_append_printf(man, "<manifest:file-entry manifest:full-path=\"%s\" manifest:media-type=\"%s\"/>", dir, esc);
        g_free(esc);
        set_href(n, to);
      }
      xmlFreeDoc(d);
      g_free(mt);
      g_free(dir);
      g_free(to);
    } else {
      xmlChar *t = xmlNodeGetContent(c);
      gsize len = 0;
      guchar *d = t ? g_base64_decode((const char *)t, &len) : NULL;
      xmlFree(t);
      if (len) {
        const char *ext = len > 4 && !memcmp(d, "\x89PNG", 4) ? "png" : len > 2 && d[0] == 0xFF && d[1] == 0xD8 ? "jpg" : len > 3 && !memcmp(d, "GIF", 3) ? "gif"
                          : memchr(d, '<', MIN(len, 64)) ? "svg" : len > 4 && d[0] == 1 && !d[1] && !d[2] ? "emf" : "wmf";
        char *name = g_strdup_printf("Pictures/flat%d.%s", ++*count, ext);
        ods_pkg_put(p, name, g_bytes_new(d, len));
        set_href(n, name);
        g_free(name);
      }
      g_free(d);
    }
    xmlUnlinkNode(c);
    xmlFreeNode(c);
  }
}

static void flat_split(OdsPkg *p, xmlDocPtr doc, const char *dir) {
  static const struct { const char *part, *root, *keep; } parts[] = {
    {"content.xml", "document-content", " font-face-decls automatic-styles body scripts "},
    {"styles.xml", "document-styles", " font-face-decls styles automatic-styles master-styles "},
    {"settings.xml", "document-settings", " settings "}, {"meta.xml", "document-meta", " meta "}};
  for (guint i = 0; i < G_N_ELEMENTS(parts); i++) {
    xmlDocPtr d = xmlCopyDoc(doc, 1);
    xmlNodePtr r = d ? xmlDocGetRootElement(d) : NULL;
    if (!r) continue;
    xmlNodeSetName(r, (const xmlChar *)parts[i].root);
    for (xmlAttrPtr a = r->properties; a; a = a->next) if (!strcmp((const char *)a->name, "mimetype")) { xmlRemoveProp(a); break; }
    for (xmlNodePtr c = r->children, next; c; c = next) {
      next = c->next;
      char *key = g_strdup_printf(" %s ", c->type == XML_ELEMENT_NODE ? (const char *)c->name : "#");
      if (!strstr(parts[i].keep, key)) { xmlUnlinkNode(c); xmlFreeNode(c); }
      g_free(key);
    }
    char *name = g_strconcat(dir, parts[i].part, NULL);
    ods_pkg_put(p, name, od_xml_dump(d));
    g_free(name);
    xmlFreeDoc(d);
  }
}

static OdsPkg *flat_read(GBytes *file) {
  xmlDocPtr doc = od_xml_parse(file);
  xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL;
  if (!root || !od_xml_is(root, "document")) { if (doc) xmlFreeDoc(doc); return NULL; }
  OdsPkg *p = ods_pkg_new();
  ods_pkg_put(p, "mimetype", g_bytes_new_static(MIME_ODS, strlen(MIME_ODS)));
  int count = 0;
  char *ver = od_xml_attr(root, "version");
  char *v = g_markup_escape_text(ver && *ver ? ver : "1.3", -1);
  GString *man = g_string_new(NULL);
  g_string_append_printf(man, "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"%s\">"
                              "<manifest:file-entry manifest:full-path=\"/\" manifest:version=\"%s\" manifest:media-type=\"" MIME_ODS "\"/>", v, v);
  g_free(ver);
  g_free(v);
  take_parts(p, root, &count, 0, man);
  flat_split(p, doc, "");
  g_string_append(man, "</manifest:manifest>");
  ods_pkg_put(p, "META-INF/manifest.xml", g_string_free_to_bytes(man));
  xmlFreeDoc(doc);
  return p;
}

OdsPkg *ods_pkg_read(GBytes *file) {
  gsize len;
  const void *d = g_bytes_get_data(file, &len);
  if (len > 5 && memcmp(d, "PK", 2)) {
    const char *t = d;
    if (!memcmp(t, "\xEF\xBB\xBF", 3)) t += 3;
    if (*t == '<') return flat_read(file);
  }
  struct archive *a = archive_read_new();
  archive_read_support_format_zip(a);
  if (archive_read_open_memory(a, d, len) != ARCHIVE_OK) { archive_read_free(a); return NULL; }
  OdsPkg *p = ods_pkg_new();
  struct archive_entry *e;
  guint64 room = od_unpack_limit(len);
  while (archive_read_next_header(a, &e) == ARCHIVE_OK) {
    const char *name = archive_entry_pathname(e);
    if (!name || archive_entry_filetype(e) == AE_IFDIR) { archive_read_data_skip(a); continue; }
    while (*name == '/') name++;
    GByteArray *buf = g_byte_array_new();
    char *key = g_strdup(name), chunk[65536];
    la_ssize_t n;
    while ((n = archive_read_data(a, chunk, sizeof chunk)) > 0 && (guint64)n <= room) { room -= n; g_byte_array_append(buf, (guint8 *)chunk, n); }
    if (n > 0) { g_byte_array_unref(buf); g_free(key); archive_read_free(a); ods_pkg_free(p); return NULL; }
    GBytes *b = g_byte_array_free_to_bytes(buf);
    if (*key && g_utf8_validate(key, -1, NULL)) {
      if (!g_hash_table_contains(p->data, key)) g_ptr_array_add(p->names, g_strdup(key));
      g_hash_table_replace(p->data, g_strdup(key), b);
    } else g_bytes_unref(b);
    g_free(key);
  }
  archive_read_free(a);
  if (!p->names->len) { ods_pkg_free(p); return NULL; }
  return p;
}

static guint32 crc32_of(const guint8 *d, gsize n) {
  static guint32 t[256];
  if (!t[1])
    for (guint32 i = 0; i < 256; i++) {
      guint32 c = i;
      for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
  guint32 c = 0xFFFFFFFFu;
  for (gsize i = 0; i < n; i++) c = t[(c ^ d[i]) & 0xFF] ^ (c >> 8);
  return ~c;
}

static GByteArray *deflate(const guint8 *d, gsize n) {
  GZlibCompressor *z = g_zlib_compressor_new(G_ZLIB_COMPRESSOR_FORMAT_RAW, 6);
  GByteArray *o = g_byte_array_new();
  guint8 *buf = g_malloc(1 << 16);
  gsize pos = 0;
  GConverterResult r = G_CONVERTER_CONVERTED;
  while (r != G_CONVERTER_FINISHED) {
    gsize rd = 0, wr = 0;
    r = g_converter_convert(G_CONVERTER(z), d + pos, n - pos, buf, 1 << 16, G_CONVERTER_INPUT_AT_END, &rd, &wr, NULL);
    if (r == G_CONVERTER_ERROR) { g_byte_array_unref(o); o = NULL; break; }
    g_byte_array_append(o, buf, wr);
    pos += rd;
  }
  g_free(buf);
  g_object_unref(z);
  return o;
}

static void p16(GByteArray *b, guint v) { guint8 x[2] = {v & 255, (v >> 8) & 255}; g_byte_array_append(b, x, 2); }
static void p32(GByteArray *b, guint32 v) { p16(b, v & 0xFFFF); p16(b, v >> 16); }

gboolean ods_pkg_write(OdsPkg *p, const char *path, GError **error) {
  guint i;
  if (g_ptr_array_find_with_equal_func(p->names, "mimetype", str_eq, &i) && i) {
    char *m = g_ptr_array_steal_index(p->names, i);
    g_ptr_array_insert(p->names, 0, m);
  }
  time_t now = time(NULL);
  struct tm tm;
  localtime_r(&now, &tm);
  guint dt = (tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2);
  guint dd = (MAX(tm.tm_year - 80, 0) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday;
  GByteArray *o = g_byte_array_new(), *dir = g_byte_array_new();
  gboolean ok = TRUE;
  guint count = 0;
  for (i = 0; ok && i < p->names->len; i++) {
    const char *name = p->names->pdata[i];
    GBytes *b = ods_pkg_get(p, name);
    if (!b) continue;
    gsize n, nl = strlen(name);
    const guint8 *d = g_bytes_get_data(b, &n);
    GByteArray *z = i && n ? deflate(d, n) : NULL;
    if (z && z->len >= n) g_clear_pointer(&z, g_byte_array_unref);
    gsize zn = z ? z->len : n;
    if ((guint64)o->len + zn + nl + 64 > G_MAXINT32 || count >= 65535) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Файл слишком большой для формата ODS"));
      ok = FALSE;
    } else {
      guint32 crc = crc32_of(d, n), off = o->len;
      for (int k = 0; k < 2; k++) {
        GByteArray *t = k ? dir : o;
        p32(t, k ? 0x02014B50 : 0x04034B50);
        if (k) p16(t, 20);
        p16(t, 20); p16(t, 0x0800); p16(t, z ? 8 : 0);
        p16(t, dt); p16(t, dd); p32(t, crc); p32(t, zn); p32(t, n); p16(t, nl); p16(t, 0);
        if (k) { p16(t, 0); p16(t, 0); p16(t, 0); p32(t, 0); p32(t, off); }
        g_byte_array_append(t, (const guint8 *)name, nl);
      }
      if (zn) g_byte_array_append(o, z ? z->data : d, zn);
      count++;
    }
    if (z) g_byte_array_unref(z);
  }
  if (ok) {
    guint32 off = o->len;
    g_byte_array_append(o, dir->data, dir->len);
    p32(o, 0x06054B50); p16(o, 0); p16(o, 0); p16(o, count); p16(o, count); p32(o, dir->len); p32(o, off); p16(o, 0);
    ok = od_write_file_atomic(path, o->data, o->len, error);
  }
  g_byte_array_unref(o);
  g_byte_array_unref(dir);
  return ok;
}

void ods_esc(GString *o, const char *s) {
  for (const char *p = s ? s : ""; *p;) {
    guchar c = *p;
    if (c >= 0x80) {
      gunichar u = g_utf8_get_char_validated(p, -1);
      if (u == (gunichar)-1 || u == (gunichar)-2) { g_string_append(o, "\xEF\xBF\xBD"); p++; continue; }
      const char *e = g_utf8_next_char(p);
      if (u != 0xFFFE && u != 0xFFFF) g_string_append_len(o, p, e - p);
      p = e;
      continue;
    }
    switch (c) {
    case '&': g_string_append(o, "&amp;"); break;
    case '<': g_string_append(o, "&lt;"); break;
    case '>': g_string_append(o, "&gt;"); break;
    case '"': g_string_append(o, "&quot;"); break;
    case '\t': g_string_append(o, "&#9;"); break;
    case '\n': g_string_append(o, "&#10;"); break;
    case '\r': g_string_append(o, "&#13;"); break;
    default: if (c >= 0x20) g_string_append_c(o, c);
    }
    p++;
  }
}

const char *ods_attr_ns(xmlNodePtr n, const char *name, const char *ns) {
  for (xmlAttrPtr a = n ? n->properties : NULL; a; a = a->next) {
    if (strcmp((const char *)a->name, name)) continue;
    if (ns && (!a->ns || !a->ns->href || strcmp((const char *)a->ns->href, ns))) continue;
    xmlNodePtr t = a->children;
    return t && t->type == XML_TEXT_NODE && !t->next && t->content ? (const char *)t->content : "";
  }
  return NULL;
}

const char *ods_attr(xmlNodePtr n, const char *name) { return ods_attr_ns(n, name, NULL); }

void ods_dump(GString *o, xmlNodePtr n, OdsAttrHook hook, gpointer data) {
  if (n->type == XML_TEXT_NODE || n->type == XML_CDATA_SECTION_NODE) {
    char *t = g_markup_escape_text(n->content ? (const char *)n->content : "", -1);
    g_string_append(o, t);
    g_free(t);
    return;
  }
  if (n->type != XML_ELEMENT_NODE) return;
  const char *pre = n->ns && n->ns->prefix ? (const char *)n->ns->prefix : NULL;
  g_string_append_printf(o, "<%s%s%s", pre ? pre : "", pre ? ":" : "", (const char *)n->name);
  for (xmlNsPtr ns = n->nsDef; ns; ns = ns->next) {
    g_string_append_printf(o, " xmlns%s%s=\"", ns->prefix ? ":" : "", ns->prefix ? (const char *)ns->prefix : "");
    ods_esc(o, (const char *)ns->href);
    g_string_append_c(o, '"');
  }
  for (xmlAttrPtr a = n->properties; a; a = a->next) {
    xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
    char *out = NULL;
    if (!hook || hook(n, a, v ? (const char *)v : "", &out, data)) {
      const char *ap = a->ns && a->ns->prefix ? (const char *)a->ns->prefix : NULL;
      g_string_append_printf(o, " %s%s%s=\"", ap ? ap : "", ap ? ":" : "", (const char *)a->name);
      ods_esc(o, out ? out : (const char *)v);
      g_string_append_c(o, '"');
    }
    g_free(out);
    xmlFree(v);
  }
  if (!n->children) { g_string_append(o, "/>"); return; }
  g_string_append_c(o, '>');
  for (xmlNodePtr c = n->children; c; c = c->next) ods_dump(o, c, hook, data);
  g_string_append_printf(o, "</%s%s%s>", pre ? pre : "", pre ? ":" : "", (const char *)n->name);
}

gboolean ods_external_name(const char *t) { return t && *t == '\'' && strstr(t, "'#"); }

void ods_num(GString *o, double v) {
  char b[G_ASCII_DTOSTR_BUF_SIZE];
  if (!isfinite(v)) v = 0;
  g_ascii_formatd(b, sizeof b, "%.15g", v);
  if (g_ascii_strtod(b, NULL) != v) g_ascii_formatd(b, sizeof b, "%.17g", v);
  g_string_append(o, b);
}

double ods_length_signed(const char *s) {
  if (!s) return 0;
  char *end;
  double v = g_ascii_strtod(s, &end);
  if (end == s || !isfinite(v)) return 0;
  while (*end == ' ') end++;
  if (!strncmp(end, "cm", 2)) v *= 96 / 2.54;
  else if (!strncmp(end, "mm", 2)) v *= 96 / 25.4;
  else if (!strncmp(end, "in", 2)) v *= 96;
  else if (!strncmp(end, "pt", 2)) v *= 96 / 72.0;
  else if (!strncmp(end, "pc", 2)) v *= 16;
  return fabs(v) < 1e7 ? v : 0;
}

float ods_length_px(const char *s) {
  double v = ods_length_signed(s);
  return v > 0 && v < 100000 ? (float)v : 0;
}

static gboolean name_needs_quotes(const char *s) {
  if (!*s || g_ascii_isdigit(*s)) return TRUE;
  for (const char *p = s; *p; p = g_utf8_next_char(p)) {
    gunichar u = g_utf8_get_char(p);
    if (!g_unichar_isalnum(u) && u != '_') return TRUE;
  }
  int r, c;
  return sh_parse_ref(s, &r, &c) == (int)strlen(s);
}

static void quote(GString *o, const char *name) {
  g_string_append_c(o, '\'');
  for (const char *p = name; *p; p++) {
    if (*p == '\'') g_string_append_c(o, '\'');
    g_string_append_c(o, *p);
  }
  g_string_append_c(o, '\'');
}

void ods_sheet_name(GString *o, const char *name) {
  if (name_needs_quotes(name)) quote(o, name);
  else g_string_append(o, name);
}

void ods_ref_clear(OdsRef *r) {
  g_clear_pointer(&r->sheet[0], g_free);
  g_clear_pointer(&r->sheet[1], g_free);
}

static const char *ref_part(const char *s, const char *e, OdsRef *o, int k) {
  const char *dot = NULL;
  gboolean q = FALSE;
  for (const char *p = s; p < e; p++) {
    if (*p == '\'') q = !q;
    else if (q) continue;
    else if (*p == '#') return NULL;
    else if (*p == ':') break;
    else if (*p == '.') dot = p;
  }
  const char *p = s;
  if (dot) {
    if (dot > s) {
      if (*p == '$') { o->sabs[k] = TRUE; p++; }
      GString *n = g_string_new(NULL);
      if (p < dot && *p == '\'') {
        for (p++; p < dot; p++) {
          if (*p == '\'') { if (p + 1 < dot && p[1] == '\'') p++; else break; }
          g_string_append_c(n, *p);
        }
      } else g_string_append_len(n, p, dot - p);
      o->sheet[k] = g_string_free(n, FALSE);
      if (!*o->sheet[k]) return NULL;
    }
    p = dot + 1;
  }
  o->r[k] = o->c[k] = -1;
  const char *a = p;
  if (a < e && *a == '$') { a++; o->cabs[k] = TRUE; }
  int col = 0, nl = 0;
  while (a < e && g_ascii_isalpha(*a) && nl < 4) { col = col * 26 + g_ascii_toupper(*a) - 'A' + 1; a++; nl++; }
  if (nl) {
    if (col > SH_MAX_COLS) return NULL;
    o->c[k] = col - 1;
    if (a < e && *a == '$') { a++; o->rabs[k] = TRUE; }
  } else { o->rabs[k] = o->cabs[k]; o->cabs[k] = FALSE; }
  long row = 0;
  int nd = 0;
  while (a < e && g_ascii_isdigit(*a) && nd < 8) { row = row * 10 + *a - '0'; a++; nd++; }
  if (nd) {
    if (row < 1 || row > SH_MAX_ROWS) return NULL;
    o->r[k] = (int)row - 1;
  }
  return nl || nd ? a : NULL;
}

gboolean ods_ref_parse(const char *s, gssize len, OdsRef *o) {
  memset(o, 0, sizeof *o);
  const char *e = s + (len < 0 ? (gssize)strlen(s) : len);
  const char *p = ref_part(s, e, o, 0);
  o->parts = 1;
  if (p && p < e && *p == ':') { p = ref_part(p + 1, e, o, 1); o->parts = 2; }
  if (p != e || (o->parts == 1 && (o->r[0] < 0 || o->c[0] < 0)) ||
      (o->parts == 2 && ((o->r[0] < 0) != (o->r[1] < 0) || (o->c[0] < 0) != (o->c[1] < 0)))) {
    ods_ref_clear(o);
    return FALSE;
  }
  return TRUE;
}

static void put_cell(GString *o, int r, int c, gboolean rabs, gboolean cabs) {
  char b[8];
  if (c >= 0) { sh_col_name(c, b); g_string_append_printf(o, "%s%s", cabs ? "$" : "", b); }
  if (r >= 0) g_string_append_printf(o, "%s%d", rabs ? "$" : "", r + 1);
}

void ods_ref_print(GString *o, const OdsRef *r) {
  for (int k = 0; k < r->parts; k++) {
    if (k) g_string_append_c(o, ':');
    if (r->sheet[k]) { if (r->sabs[k]) g_string_append_c(o, '$'); ods_sheet_name(o, r->sheet[k]); }
    g_string_append_c(o, '.');
    put_cell(o, r->r[k], r->c[k], r->rabs[k], r->cabs[k]);
  }
}

ShRange ods_ref_range(const OdsRef *r) {
  int b = r->parts == 2;
  ShRange o = {r->r[0] < 0 ? 0 : r->r[0], r->c[0] < 0 ? 0 : r->c[0],
               r->r[b] < 0 ? SH_MAX_ROWS - 1 : r->r[b], r->c[b] < 0 ? SH_MAX_COLS - 1 : r->c[b]};
  if (o.r2 < o.r1) { int t = o.r1; o.r1 = o.r2; o.r2 = t; }
  if (o.c2 < o.c1) { int t = o.c1; o.c1 = o.c2; o.c2 = t; }
  return o;
}

void ods_put_range(GString *o, const char *sheet, ShRange r, gboolean abs) {
  OdsRef f = {.parts = r.r1 == r.r2 && r.c1 == r.c2 ? 1 : 2, .sheet = {(char *)sheet, (char *)sheet}, .sabs = {abs, abs},
              .rabs = {abs, abs}, .cabs = {abs, abs}, .r = {r.r1, r.r2}, .c = {r.c1, r.c2}};
  ods_ref_print(o, &f);
}

char **ods_addr_split(const char *list) {
  GPtrArray *a = g_ptr_array_new();
  const char *s = NULL;
  gboolean q = FALSE;
  for (const char *p = list ? list : "";; p++) {
    if (*p == '\'') q = !q;
    if (!*p || (!q && g_ascii_isspace(*p))) {
      if (s) g_ptr_array_add(a, g_strndup(s, p - s));
      s = NULL;
      if (!*p) break;
    } else if (!s) s = p;
  }
  g_ptr_array_add(a, NULL);
  return (char **)g_ptr_array_free(a, FALSE);
}

static gboolean op_sheet_alive(ShBook *b, const ShSheet *s) { return g_ptr_array_find(b->sheets, s, NULL); }

gboolean ods_range_shift(const OdsShift *sx, const ShSheet *sheet, ShRange *r) {
  for (guint i = 0; i < sx->book->ops->len; i++) {
    const ShShift *op = &g_array_index(sx->book->ops, ShShift, i);
    if (op->sheet == sheet && !sh_range_shift(r, op->rows, op->at, op->n)) return FALSE;
  }
  return TRUE;
}

static gboolean ref_shift(const OdsShift *sx, OdsRef *r, const char *home) {
  for (int k = 0; k < r->parts; k++) {
    const char *nn = r->sheet[k] ? g_hash_table_lookup(sx->rename, r->sheet[k]) : NULL;
    if (nn && !*nn) return FALSE;
    if (nn) { g_free(r->sheet[k]); r->sheet[k] = g_strdup(nn); }
  }
  if (!sx->book->ops->len) return TRUE;
  const char *on = r->sheet[0];
  if (!on && home) { on = g_hash_table_lookup(sx->rename, home); if (!on) on = home; }
  if (!on) return TRUE;
  const char *on2 = r->parts == 2 && r->sheet[1] ? r->sheet[1] : on;
  if (strcmp(on, on2)) return TRUE;
  gboolean swap_r = r->parts == 2 && r->r[0] > r->r[1], swap_c = r->parts == 2 && r->c[0] > r->c[1];
  ShRange g = ods_ref_range(r);
  for (guint i = 0; i < sx->book->ops->len; i++) {
    const ShShift *op = &g_array_index(sx->book->ops, ShShift, i);
    if (!op_sheet_alive(sx->book, op->sheet) || strcmp(op->sheet->name, on)) continue;
    if (!sh_range_shift(&g, op->rows, op->at, op->n)) return FALSE;
  }
  int b = r->parts == 2;
  if (r->r[0] >= 0) { r->r[swap_r] = g.r1; r->r[swap_r ? 0 : b] = g.r2; }
  if (r->c[0] >= 0) { r->c[swap_c] = g.c1; r->c[swap_c ? 0 : b] = g.c2; }
  return TRUE;
}

char *ods_addr_shift(const OdsShift *sx, const char *list, const char *home) {
  char **v = ods_addr_split(list);
  GString *o = g_string_new(NULL);
  for (char **p = v; *p; p++) {
    OdsRef r;
    gboolean parsed = ods_ref_parse(*p, -1, &r);
    if (parsed && !ref_shift(sx, &r, home)) { ods_ref_clear(&r); continue; }
    if (o->len) g_string_append_c(o, ' ');
    if (parsed) { ods_ref_print(o, &r); ods_ref_clear(&r); }
    else g_string_append(o, *p);
  }
  g_strfreev(v);
  if (!o->len) { g_string_free(o, TRUE); return NULL; }
  return g_string_free(o, FALSE);
}

static const char *bracket_end(const char *p) {
  gboolean q = FALSE;
  while (*p && (q || *p != ']')) { if (*p == '\'') q = !q; p++; }
  return p;
}

static const char *string_end(const char *p) {
  char c = *p++;
  while (*p) {
    if (*p == c) { if (p[1] == c) { p += 2; continue; } return p + 1; }
    p++;
  }
  return p;
}

char *ods_formula_shift(const OdsShift *sx, const char *f, const char *home) {
  GString *o = g_string_new(NULL);
  for (const char *p = f; *p;) {
    if (*p == '"') { const char *e = string_end(p); g_string_append_len(o, p, e - p); p = e; continue; }
    if (*p != '[') { g_string_append_c(o, *p++); continue; }
    const char *e = bracket_end(p + 1);
    OdsRef r;
    if (*e && ods_ref_parse(p + 1, e - p - 1, &r)) {
      if (ref_shift(sx, &r, home)) { g_string_append_c(o, '['); ods_ref_print(o, &r); g_string_append_c(o, ']'); }
      else g_string_append(o, "#REF!");
      ods_ref_clear(&r);
      p = e + 1;
    } else { g_string_append_len(o, p, e - p + (*e ? 1 : 0)); p = *e ? e + 1 : e; }
  }
  return g_string_free(o, FALSE);
}

static const char *const fn_map[][2] = {
  {"FDIST", "LEGACY.FDIST"}, {"FINV", "LEGACY.FINV"}, {"CHIDIST", "LEGACY.CHIDIST"}, {"CHIINV", "LEGACY.CHIINV"},
  {"CHITEST", "LEGACY.CHITEST"}, {"NORMSDIST", "LEGACY.NORMSDIST"}, {"NORMSINV", "LEGACY.NORMSINV"},
  {"TDIST", "LEGACY.TDIST"}, {"FORMULATEXT", "FORMULA"}, {"SKEW.P", "SKEWP"}, {"BINOM.DIST.RANGE", "B"},
  {"USDOLLAR", "DOLLAR"},
};
static const char *const fn_in[][2] = {
  {"CHISQDIST", "CHISQ.DIST"}, {"CHISQINV", "CHISQ.INV"}, {"FDIST", "F.DIST"}, {"FINV", "F.INV"},
};
static const char *const fn_ms[] = {
  "CEILING", "FLOOR", "AGGREGATE", "BAHTTEXT", "ENCODEURL", "WEBSERVICE", "FILTERXML", "CONCAT", "TEXTJOIN", "IFS",
  "SWITCH", "MINIFS", "MAXIFS", "XLOOKUP", "XMATCH", "FILTER", "SORT", "SORTBY", "UNIQUE", "SEQUENCE", "RANDARRAY",
  "LET", "LAMBDA", "CHOOSECOLS", "CHOOSEROWS", "DROP", "EXPAND", "HSTACK", "VSTACK", "TAKE", "TEXTAFTER",
  "TEXTBEFORE", "TEXTSPLIT", "TOCOL", "TOROW", "WRAPCOLS", "WRAPROWS", "MAP", "REDUCE", "SCAN", "MAKEARRAY", "BYROW", "BYCOL",
};

static void fn_name_out(GString *o, const char *name) {
  for (guint i = 0; i < G_N_ELEMENTS(fn_map); i++)
    if (!g_ascii_strcasecmp(name, fn_map[i][0])) { g_string_append(o, fn_map[i][1]); return; }
  gboolean ms = strchr(name, '.') && g_ascii_strcasecmp(name, "ERROR.TYPE") && g_ascii_strncasecmp(name, "ORG.", 4) &&
                g_ascii_strncasecmp(name, "COM.", 4);
  for (guint i = 0; !ms && i < G_N_ELEMENTS(fn_ms); i++) ms = !g_ascii_strcasecmp(name, fn_ms[i]);
  if (ms) g_string_append(o, "COM.MICROSOFT.");
  g_string_append(o, name);
}

static void fn_name_in(GString *o, const char *name) {
  if (!g_ascii_strncasecmp(name, "COM.MICROSOFT.", 14)) { g_string_append(o, name + 14); return; }
  for (guint i = 0; i < G_N_ELEMENTS(fn_map); i++)
    if (!g_ascii_strcasecmp(name, fn_map[i][1]) && strcmp(fn_map[i][1], "DOLLAR")) { g_string_append(o, fn_map[i][0]); return; }
  for (guint i = 0; i < G_N_ELEMENTS(fn_in); i++)
    if (!g_ascii_strcasecmp(name, fn_in[i][0])) { g_string_append(o, fn_in[i][1]); return; }
  g_string_append(o, name);
}

static gboolean ident_start(gunichar u) { return g_unichar_isalpha(u) || u == '_' || u == '\\'; }
static gboolean ident_char(gunichar u) { return g_unichar_isalnum(u) || u == '_' || u == '.' || u == '\\' || u == '?'; }

static const char *ident_end(const char *p) {
  while (*p && ident_char(g_utf8_get_char(p))) p = g_utf8_next_char(p);
  return p;
}

char *ods_formula_in(const char *f, gboolean prefixed) {
  const char *p = f;
  while (*p == ' ') p++;
  if (prefixed) {
    const char *colon = strchr(p, ':'), *eq = strchr(p, '=');
    if (colon && (!eq || colon < eq)) {
      gboolean ns = colon > p;
      for (const char *q = p; q < colon; q++) if (!g_ascii_isalnum(*q) && *q != '_') ns = FALSE;
      if (ns) p = colon + 1;
    }
    while (*p == ' ') p++;
  }
  if (*p == '=') p++;
  GString *o = g_string_new(NULL), *stack = g_string_new(NULL);
  gboolean ok = TRUE;
  while (*p && ok) {
    if (*p == '"') { const char *e = string_end(p); g_string_append_len(o, p, e - p); p = e; continue; }
    if (*p == '[') {
      const char *e = bracket_end(p + 1);
      OdsRef r;
      if (!*e) { ok = FALSE; break; }
      if (ods_ref_parse(p + 1, e - p - 1, &r)) {
        if (r.sheet[0]) {
          gboolean span = r.parts == 2 && r.sheet[1] && strcmp(r.sheet[0], r.sheet[1]);
          if (span && (name_needs_quotes(r.sheet[0]) || name_needs_quotes(r.sheet[1]))) {
            char *both = g_strconcat(r.sheet[0], ":", r.sheet[1], NULL);
            quote(o, both);
            g_free(both);
          } else {
            ods_sheet_name(o, r.sheet[0]);
            if (span) { g_string_append_c(o, ':'); g_string_append(o, r.sheet[1]); }
          }
          g_string_append_c(o, '!');
        }
        put_cell(o, r.r[0], r.c[0], r.rabs[0], r.cabs[0]);
        if (r.parts == 2 && !(r.sheet[0] && r.sheet[1] && strcmp(r.sheet[0], r.sheet[1]) && r.r[0] == r.r[1] && r.c[0] == r.c[1])) {
          g_string_append_c(o, ':');
          put_cell(o, r.r[1], r.c[1], r.rabs[1], r.cabs[1]);
        }
        ods_ref_clear(&r);
      } else if (g_strstr_len(p, e - p, "#REF!")) g_string_append(o, "#REF!");
      else ok = FALSE;
      p = e + 1;
      continue;
    }
    if (*p == '#') {
      const char *e = p + 1;
      while (g_ascii_isalnum(*e) || *e == '/') e++;
      if (*e == '!' || *e == '?') e++;
      g_string_append_len(o, p, e - p);
      p = e;
      continue;
    }
    gunichar u = g_utf8_get_char(p);
    if (ident_start(u)) {
      const char *e = ident_end(p);
      char *name = g_strndup(p, e - p);
      const char *q = e;
      while (*q == ' ') q++;
      if (*q == '(') { fn_name_in(o, name); e = q; }
      else g_string_append(o, name);
      g_free(name);
      p = e;
      continue;
    }
    if (g_ascii_isdigit(*p) || (*p == '.' && g_ascii_isdigit(p[1]))) {
      char *e;
      g_ascii_strtod(p, &e);
      if (e == p) e++;
      g_string_append_len(o, p, e - p);
      p = e;
      continue;
    }
    char c = *p++;
    switch (c) {
    case '(': case '{': g_string_append_c(stack, c); g_string_append_c(o, c); break;
    case ')': case '}': if (stack->len) g_string_truncate(stack, stack->len - 1); g_string_append_c(o, c); break;
    case ';': g_string_append_c(o, ','); break;
    case '|': g_string_append_c(o, ';'); break;
    case '~': g_string_append_c(o, ','); break;
    case '!': g_string_append_c(o, ' '); break;
    case '$': if (*p == '$') { p++; break; } g_string_append_c(o, c); break;
    case '\'': ok = FALSE; break;
    case '\n': case '\r': case '\t': g_string_append_c(o, ' '); break;
    default: g_string_append_c(o, c);
    }
  }
  g_string_free(stack, TRUE);
  if (!ok || !o->len) { g_string_free(o, TRUE); return NULL; }
  return g_string_free(o, FALSE);
}

typedef struct { int r1, c1, r2, c2; gboolean ra1, ca1, ra2, ca2, area; } CRef;

static int canon_ref(const char *s, CRef *o) {
  memset(o, 0, sizeof *o);
  const char *p = s;
  int n = sh_parse_ref(p, &o->r1, &o->c1);
  if (n) {
    o->ca1 = *p == '$';
    o->ra1 = memchr(p + 1, '$', n - 1) != NULL;
    p += n;
    if (*p == ':') {
      int m = sh_parse_ref(p + 1, &o->r2, &o->c2);
      if (m && !ident_char(g_utf8_get_char(p + 1 + m)) && p[1 + m] != '(') {
        o->area = TRUE;
        o->ca2 = p[1] == '$';
        o->ra2 = memchr(p + 2, '$', m - 1) != NULL;
        p += 1 + m;
      }
    }
    gunichar u = g_utf8_get_char(p);
    return (*p && ident_char(u)) || *p == '(' || *p == '!' || *p == '[' ? 0 : (int)(p - s);
  }
  int v[2];
  gboolean ab[2], col = FALSE;
  for (int k = 0; k < 2; k++) {
    if (k) { if (*p != ':') return 0; p++; }
    ab[k] = *p == '$';
    if (ab[k]) p++;
    int x = 0, nd = 0;
    gboolean isc = g_ascii_isalpha(*p);
    if (k && isc != col) return 0;
    col = isc;
    if (isc) while (g_ascii_isalpha(*p) && nd < 4) { x = x * 26 + g_ascii_toupper(*p) - 'A' + 1; p++; nd++; }
    else while (g_ascii_isdigit(*p) && nd < 8) { x = x * 10 + *p - '0'; p++; nd++; }
    if (!nd || x < 1 || x > (col ? SH_MAX_COLS : SH_MAX_ROWS)) return 0;
    v[k] = x - 1;
  }
  if ((*p && ident_char(g_utf8_get_char(p))) || *p == '(' || *p == '!') return 0;
  o->area = TRUE;
  if (col) { o->r1 = o->r2 = -1; o->c1 = v[0]; o->c2 = v[1]; o->ca1 = ab[0]; o->ca2 = ab[1]; }
  else { o->c1 = o->c2 = -1; o->r1 = v[0]; o->r2 = v[1]; o->ra1 = ab[0]; o->ra2 = ab[1]; }
  return (int)(p - s);
}

static void put_cref(GString *o, const char *sheet, const char *sheet2, const CRef *r) {
  OdsRef f = {.parts = r->area || sheet2 ? 2 : 1, .sheet = {(char *)sheet, (char *)sheet2}, .sabs = {sheet != NULL, sheet2 != NULL},
              .rabs = {r->ra1, r->area ? r->ra2 : r->ra1}, .cabs = {r->ca1, r->area ? r->ca2 : r->ca1},
              .r = {r->r1, r->area ? r->r2 : r->r1}, .c = {r->c1, r->area ? r->c2 : r->c1}};
  g_string_append_c(o, '[');
  ods_ref_print(o, &f);
  g_string_append_c(o, ']');
}

static gboolean casefold_eq(const char *a, const char *b) {
  char *x = g_utf8_casefold(a, -1), *y = g_utf8_casefold(b, -1);
  gboolean r = !strcmp(x, y);
  g_free(x); g_free(y);
  return r;
}

static int table_col(const ShTable *t, const char *name) {
  for (guint i = 0; i < t->cols->len; i++) if (casefold_eq(t->cols->pdata[i], name)) return i;
  return -1;
}

static const char *table_ref(ShBook *book, ShSheet *home, int row, const char *name, const char *s, GString *o) {
  const ShTable *t = NULL;
  ShSheet *ts = NULL;
  for (guint i = 0; i < book->sheets->len && !t; i++) {
    ShSheet *sh = book->sheets->pdata[i];
    for (guint k = 0; k < sh->x->tables->len; k++) {
      const ShTable *c = sh->x->tables->pdata[k];
      if (*name ? casefold_eq(c->name, name)
                : sh == home && row >= c->range.r1 && row <= c->range.r2) { t = c; ts = sh; break; }
    }
  }
  if (!t) return NULL;
  GPtrArray *items = g_ptr_array_new_with_free_func(g_free);
  gboolean this_row = FALSE, span = FALSE, bad = FALSE;
  const char *p = s + 1;
  int depth = 1;
  GString *cur = g_string_new(NULL);
  while (*p && depth) {
    if (*p == '\'' && p[1]) { g_string_append_c(cur, p[1]); p += 2; continue; }
    if (*p == '[') { depth++; g_string_truncate(cur, 0); }
    else if (*p == ']') {
      depth--;
      if (cur->len && (depth || !items->len)) g_ptr_array_add(items, g_strdup(cur->str));
      g_string_truncate(cur, 0);
    } else if (depth == 1 && *p == '@') this_row = TRUE;
    else if (depth == 1 && *p == ':' && items->len) span = TRUE;
    else if (depth == 1 && (*p == ',' || *p == ' ') && items->len) {}
    else g_string_append_c(cur, *p);
    p++;
  }
  g_string_free(cur, TRUE);
  ShRange a = t->range;
  int top = a.r1, bot = a.r2, hdr = t->header_rows, tot = t->totals_rows;
  gboolean h = FALSE, d = FALSE, f = FALSE, all = FALSE;
  int c1 = -1, c2 = -1;
  for (guint i = 0; i < items->len; i++) {
    const char *it = items->pdata[i];
    if (!g_ascii_strcasecmp(it, "#All")) all = TRUE;
    else if (!g_ascii_strcasecmp(it, "#Headers")) h = TRUE;
    else if (!g_ascii_strcasecmp(it, "#Data")) d = TRUE;
    else if (!g_ascii_strcasecmp(it, "#Totals")) f = TRUE;
    else if (!g_ascii_strcasecmp(it, "#This Row")) this_row = TRUE;
    else {
      int c = table_col(t, it);
      if (c < 0) bad = TRUE;
      else if (c1 < 0) c1 = c2 = c;
      else if (span) c2 = c;
      else bad = TRUE;
    }
  }
  g_ptr_array_free(items, TRUE);
  if (bad || depth) return NULL;
  if (c1 >= 0) { a.c2 = a.c1 + MAX(c1, c2); a.c1 += MIN(c1, c2); }
  if (this_row) { if (row < top || row > bot) return NULL; a.r1 = a.r2 = row; }
  else if (!all) {
    if (!h && !d && !f) d = TRUE;
    a.r1 = h ? top : d ? top + hdr : bot - tot + 1;
    a.r2 = f ? bot : d ? bot - tot : top + hdr - 1;
    if (a.r2 < a.r1) return NULL;
  }
  g_string_append_c(o, '[');
  ods_put_range(o, ts == home ? NULL : ts->name, a, TRUE);
  g_string_append_c(o, ']');
  return p;
}

char *ods_formula_out(ShBook *book, ShSheet *home, int row, const char *f) {
  GString *o = g_string_new(NULL), *stack = g_string_new(NULL);
  gboolean ok = TRUE, operand = FALSE;
  const char *p = f;
  if (*p == '=') p++;
  while (*p && ok) {
    gboolean op_now = FALSE;
    if (*p == '"') { const char *e = string_end(p); g_string_append_len(o, p, e - p); p = e; operand = FALSE; continue; }
    if (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') {
      const char *e = p;
      while (*e == ' ' || *e == '\n' || *e == '\r' || *e == '\t') e++;
      gunichar u = g_utf8_get_char(e);
      if (operand && (*e == '$' || *e == '\'' || *e == '(' || ident_start(u))) g_string_append_c(o, '!');
      else { g_string_append_c(o, ' '); op_now = operand; }
      p = e;
      operand = op_now;
      continue;
    }
    char *sheet = NULL, *sheet2 = NULL;
    if (*p == '\'') {
      const char *e = string_end(p);
      if (*e != '!') { ok = FALSE; break; }
      GString *n = g_string_new(NULL);
      for (const char *q = p + 1; q < e - 1; q++) { if (*q == '\'') q++; g_string_append_c(n, *q); }
      sheet = g_string_free(n, FALSE);
      p = e + 1;
      char *colon = strchr(sheet, ':');
      if (colon) { sheet2 = g_strdup(colon + 1); *colon = 0; }
    } else if (ident_start(g_utf8_get_char(p)) || g_ascii_isdigit(*p)) {
      const char *e = ident_end(p), *e2 = NULL;
      if (*e == ':' && e[1]) { e2 = ident_end(e + 1); if (*e2 != '!' || e2 == e + 1) e2 = NULL; }
      if (*e == '!' || e2) {
        sheet = g_strndup(p, e - p);
        if (e2) sheet2 = g_strndup(e + 1, e2 - e - 1);
        p = (e2 ? e2 : e) + 1;
      }
    }
    if (sheet && strchr(sheet, '[')) ok = FALSE;
    CRef r;
    int n = ok && (*p == '$' || g_ascii_isalnum(*p)) ? canon_ref(p, &r) : 0;
    if (n) {
      if (p[n] == '#') ok = FALSE;
      put_cref(o, sheet, sheet2, &r);
      p += n;
      op_now = TRUE;
    } else if (sheet) {
      if (g_str_has_prefix(p, "#REF!")) { g_string_append(o, "#REF!"); p += 5; }
      else {
        const char *e = ident_end(p);
        if (e == p) ok = FALSE;
        else { g_string_append_len(o, p, e - p); p = e; op_now = TRUE; }
      }
    } else if (g_ascii_isdigit(*p) || (*p == '.' && g_ascii_isdigit(p[1]))) {
      char *e;
      g_ascii_strtod(p, &e);
      if (e == p) e++;
      g_string_append_len(o, p, e - p);
      p = e;
    } else if (*p == '#') {
      const char *e = p + 1;
      while (g_ascii_isalnum(*e) || *e == '/') e++;
      if (*e == '!' || *e == '?') e++;
      g_string_append_len(o, p, e - p);
      p = e;
    } else if (*p == '[') {
      const char *e = g_ascii_isdigit(p[1]) ? NULL : table_ref(book, home, row, "", p, o);
      if (e) { p = e; op_now = TRUE; } else ok = FALSE;
    } else if (ident_start(g_utf8_get_char(p))) {
      const char *e = ident_end(p), *q = e;
      char *name = g_strndup(p, e - p);
      while (*q == ' ') q++;
      if (*q == '(') {
        fn_name_out(o, name);
        g_string_append_c(o, '(');
        g_string_append_c(stack, 'f');
        e = q + 1;
      } else if (*e == '[') {
        const char *t = table_ref(book, home, row, name, e, o);
        if (t) { e = t; op_now = TRUE; } else ok = FALSE;
      } else if (!g_ascii_strcasecmp(name, "TRUE") || !g_ascii_strcasecmp(name, "FALSE"))
        g_string_append(o, g_ascii_toupper(*name) == 'T' ? "TRUE()" : "FALSE()");
      else { g_string_append(o, name); op_now = TRUE; }
      g_free(name);
      p = e;
    } else {
      char c = *p++, top = stack->len ? stack->str[stack->len - 1] : 0;
      switch (c) {
      case '(': g_string_append_c(stack, 'p'); g_string_append_c(o, c); break;
      case '{': g_string_append_c(stack, 'b'); g_string_append_c(o, c); break;
      case ')': case '}':
        if (!stack->len) { ok = FALSE; break; }
        g_string_truncate(stack, stack->len - 1);
        g_string_append_c(o, c);
        op_now = c == ')';
        break;
      case ',': g_string_append_c(o, top == 'f' || top == 'b' ? ';' : '~'); break;
      case ';': g_string_append_c(o, top == 'b' ? '|' : ';'); break;
      case '@': break;
      default: if ((guchar)c < 0x20) ok = FALSE; else g_string_append_c(o, c);
      }
    }
    g_free(sheet);
    g_free(sheet2);
    operand = op_now;
  }
  if (stack->len || !o->len) ok = FALSE;
  g_string_free(stack, TRUE);
  if (!ok) { g_string_free(o, TRUE); return NULL; }
  return g_string_free(o, FALSE);
}

typedef struct { const char *sym, *iso; } Cur;
static const Cur currencies[] = {
  {"₽", "RUB"}, {"руб.", "RUB"}, {"р.", "RUB"}, {"₸", "KZT"}, {"€", "EUR"}, {"£", "GBP"}, {"¥", "JPY"}, {"₴", "UAH"}, {"₹", "INR"}, {"$", "USD"},
};

static const char *const color_names[][2] = {
  {"black", "#000000"}, {"red", "#ff0000"}, {"green", "#00ff00"}, {"blue", "#0000ff"},
  {"cyan", "#00ffff"}, {"magenta", "#ff00ff"}, {"yellow", "#ffff00"}, {"white", "#ffffff"},
};

typedef enum { S_NUMBER, S_PERCENT, S_CURRENCY, S_DATE, S_TIME, S_TEXT } SecKind;

typedef struct { char t; char *s; } Tok;
typedef struct {
  GArray *tok;
  const char *color;
  char cond[40];
  SecKind kind;
} Sec;

static void tok_free(gpointer p) { g_free(((Tok *)p)->s); }

static void tok_add(Sec *s, char t, const char *str, gssize n) {
  Tok *last = s->tok->len ? &g_array_index(s->tok, Tok, s->tok->len - 1) : NULL;
  if (t == 'L' && last && last->t == 'L') {
    char *a = g_strndup(str, n < 0 ? strlen(str) : (gsize)n), *j = g_strconcat(last->s, a, NULL);
    g_free(a); g_free(last->s);
    last->s = j;
    return;
  }
  Tok k = {t, g_strndup(str, n < 0 ? strlen(str) : (gsize)n)};
  g_array_append_val(s->tok, k);
}

static void tok_literal(Sec *s, const char *str, gsize n, gboolean cur) {
  char *t = g_strndup(str, n);
  gboolean have = FALSE;
  for (guint i = 0; i < s->tok->len; i++) have |= g_array_index(s->tok, Tok, i).t == '$';
  if (cur && !have)
    for (guint i = 0; i < G_N_ELEMENTS(currencies); i++) {
      char *at = strstr(t, currencies[i].sym);
      if (!at) continue;
      if (at > t) tok_add(s, 'L', t, at - t);
      tok_add(s, '$', currencies[i].sym, -1);
      at += strlen(currencies[i].sym);
      if (*at) tok_add(s, 'L', at, -1);
      g_free(t);
      return;
    }
  if (*t) tok_add(s, 'L', t, -1);
  g_free(t);
}

static const char *utf8_step(const char *p) { return *p ? g_utf8_next_char(p) : p; }

static const char *parse_section(const char *p, Sec *s) {
  s->tok = g_array_new(FALSE, FALSE, sizeof(Tok));
  g_array_set_clear_func(s->tok, tok_free);
  GString *lit = g_string_new(NULL);
  while (*p && *p != ';') {
    if (*p == '"' || *p == '\\' || *p == '_') {
      while (*p == '"' || *p == '\\' || *p == '_') {
        if (*p == '"') { p++; while (*p && *p != '"') g_string_append_c(lit, *p++); if (*p) p++; }
        else if (*p == '\\') { const char *e = utf8_step(p + 1); g_string_append_len(lit, p + 1, e - p - 1); p = e; }
        else { p = utf8_step(p + 1); g_string_append_c(lit, ' '); }
      }
      tok_literal(s, lit->str, lit->len, TRUE);
      g_string_truncate(lit, 0);
      continue;
    }
    if (*p == '*') { const char *e = utf8_step(p + 1); tok_add(s, '*', p + 1, e - p - 1); p = e; continue; }
    if (*p == '[') {
      const char *e = strchr(p, ']');
      if (!e) { p++; continue; }
      char *in = g_strndup(p + 1, e - p - 1);
      char *low = g_ascii_strdown(in, -1);
      if (*in == '$') {
        char *dash = strrchr(in, '-');
        if (dash) *dash = 0;
        if (in[1]) tok_add(s, '$', in + 1, -1);
      } else if (strchr("<>=", *in) && *in) {
        char *end;
        const char *op = in;
        while (*in && strchr("<>=", *op) && *op) op++;
        double v = g_ascii_strtod(op, &end);
        char num[G_ASCII_DTOSTR_BUF_SIZE];
        g_ascii_formatd(num, sizeof num, "%.15g", fabs(v) > 1.79769313486231e308 ? copysign(1.79769313486231e308, v) : v);
        char *oper = g_strndup(in, op - in);
        g_snprintf(s->cond, sizeof s->cond, "value()%.2s%s", !strcmp(oper, "<>") ? "!=" : oper, num);
        g_free(oper);
      } else if (*low && strspn(low, "hms") == strlen(low)) tok_add(s, '[', low, -1);
      else for (guint i = 0; i < G_N_ELEMENTS(color_names); i++) if (!strcmp(low, color_names[i][0])) s->color = color_names[i][1];
      g_free(in); g_free(low);
      p = e + 1;
      continue;
    }
    if (!g_ascii_strncasecmp(p, "General", 7)) { tok_add(s, 'G', "", 0); p += 7; continue; }
    if (!g_ascii_strncasecmp(p, "AM/PM", 5)) { tok_add(s, 'A', "", 0); p += 5; continue; }
    if (!g_ascii_strncasecmp(p, "A/P", 3)) { tok_add(s, 'A', "", 0); p += 3; continue; }
    if ((*p == 'E' || *p == 'e') && (p[1] == '+' || p[1] == '-')) {
      const char *e = p + 2;
      while (*e == '0' || *e == '#' || *e == '?') e++;
      tok_add(s, 'E', p + 1, e - p - 1);
      p = e;
      continue;
    }
    if (strchr("0#?", *p)) {
      const char *e = p;
      while (*e && strchr("0#?,.", *e)) e++;
      tok_add(s, 'N', p, e - p);
      p = e;
      continue;
    }
    if (*p == '.' && (p[1] == '0' || p[1] == '#')) {
      const char *e = p + 1;
      while (*e == '0' || *e == '#' || *e == '?') e++;
      tok_add(s, 'N', p, e - p);
      p = e;
      continue;
    }
    if (strchr("dmyhsDMYHS", *p)) {
      const char *e = p;
      while (g_ascii_tolower(*e) == g_ascii_tolower(*p)) e++;
      char *t = g_ascii_strdown(p, e - p);
      tok_add(s, 'D', t, -1);
      g_free(t);
      p = e;
      continue;
    }
    if (*p == '%') { tok_add(s, '%', "", 0); p++; continue; }
    if (*p == '@') { tok_add(s, '@', "", 0); p++; continue; }
    if (*p == '/') { tok_add(s, '/', "/", 1); p++; continue; }
    const char *e = utf8_step(p);
    tok_literal(s, p, e - p, TRUE);
    p = e;
  }
  g_string_free(lit, TRUE);
  gboolean date = FALSE, time = FALSE, pct = FALSE, cur = FALSE, txt = FALSE, num = FALSE;
  for (guint i = 0; i < s->tok->len; i++) {
    Tok *k = &g_array_index(s->tok, Tok, i);
    if (k->t == 'D') { if (strchr("dy", *k->s)) date = TRUE; else if (strchr("hs", *k->s)) time = TRUE; }
    else if (k->t == '[' || k->t == 'A') time = TRUE;
    else if (k->t == '%') pct = TRUE;
    else if (k->t == '$') cur = TRUE;
    else if (k->t == '@') txt = TRUE;
    else if (k->t == 'N' || k->t == 'G') num = TRUE;
    else if (k->t == 'E' || k->t == '/') num = num || k->t == 'E';
  }
  gboolean m = FALSE;
  for (guint i = 0; i < s->tok->len; i++) { Tok *k = &g_array_index(s->tok, Tok, i); m |= k->t == 'D' && *k->s == 'm'; }
  if (m && !time) date = TRUE;
  s->kind = date ? S_DATE : time ? S_TIME : txt ? S_TEXT : pct ? S_PERCENT : cur && num ? S_CURRENCY : S_NUMBER;
  return *p == ';' ? p + 1 : p;
}

static gboolean is_minutes(const Sec *s, guint i) {
  for (int k = (int)i - 1; k >= 0; k--) {
    const Tok *t = &g_array_index(s->tok, Tok, k);
    if (t->t == 'D' || t->t == '[') { if (*t->s == 'h') return TRUE; break; }
  }
  for (guint k = i + 1; k < s->tok->len; k++) {
    const Tok *t = &g_array_index(s->tok, Tok, k);
    if (t->t == 'D' || t->t == '[') return *t->s == 's';
  }
  return FALSE;
}

OdsValueKind ods_numfmt_kind(const char *code) {
  if (!code || !*code) return ODS_V_FLOAT;
  Sec s = {0};
  parse_section(code, &s);
  SecKind k = s.kind;
  g_array_free(s.tok, TRUE);
  return k == S_DATE ? ODS_V_DATE : k == S_TIME ? ODS_V_TIME : k == S_PERCENT ? ODS_V_PERCENT : k == S_CURRENCY ? ODS_V_CURRENCY : ODS_V_FLOAT;
}

const char *ods_numfmt_currency(const char *code) {
  for (guint i = 0; code && i < G_N_ELEMENTS(currencies); i++)
    if (currencies[i].sym[0] != '$' && strstr(code, currencies[i].sym)) return currencies[i].iso;
  return code && (strstr(code, "\"$\"") || strstr(code, "[$$") || strstr(code, "\\$")) ? "USD" : NULL;
}

typedef struct { GString *o, *a, *b; char *fill; } Gap;

static void gap_text(Gap *g, const char *s) { g_string_append(g->fill ? g->b : g->a, s); }

static void gap_flush(Gap *g) {
  if (g->a->len) { g_string_append(g->o, "<number:text>"); ods_esc(g->o, g->a->str); g_string_append(g->o, "</number:text>"); }
  if (g->fill) { g_string_append(g->o, "<number:fill-character>"); ods_esc(g->o, g->fill); g_string_append(g->o, "</number:fill-character>"); }
  if (g->b->len) { g_string_append(g->o, "<number:text>"); ods_esc(g->o, g->b->str); g_string_append(g->o, "</number:text>"); }
  g_string_truncate(g->a, 0);
  g_string_truncate(g->b, 0);
  g_clear_pointer(&g->fill, g_free);
}

static int count_digits(const char *s, const char *set) { int n = 0; for (; *s; s++) if (strchr(set, *s)) n++; return n; }

static void number_element(GString *o, const Sec *s, guint first, guint last, const char *denom) {
  GString *digits = g_string_new(NULL);
  GPtrArray *lits = g_ptr_array_new();
  const char *expo = NULL;
  int slash = -1;
  for (guint i = first; i <= last; i++) {
    const Tok *t = &g_array_index(s->tok, Tok, i);
    if (t->t == 'N') g_string_append(digits, t->s);
    else if (t->t == 'E') expo = t->s;
    else if (t->t == '/' && i > first && i < last) slash = digits->len;
    else if (t->t == 'L' || t->t == '/') { g_string_append_c(digits, 1); g_ptr_array_add(lits, t->s); }
  }
  if (denom) slash = digits->len;
  if (slash >= 0) {
    char *num = g_strndup(digits->str, slash), *den = digits->str + slash;
    char *sep = strrchr(num, 1);
    const char *nm = sep ? sep + 1 : num;
    g_string_append(o, "<number:fraction");
    if (sep) g_string_append_printf(o, " number:min-integer-digits=\"%d\"", memchr(num, '0', sep - num) ? 1 : 0);
    g_string_append_printf(o, " number:min-numerator-digits=\"%d\"", MAX(count_digits(nm, "0#?"), 1));
    if (denom) g_string_append_printf(o, " number:denominator-value=\"%d\"/>", MAX(atoi(denom), 1));
    else g_string_append_printf(o, " number:min-denominator-digits=\"%d\"/>", MAX(count_digits(den, "0#?"), 1));
    g_free(num);
  } else {
    char *dot = strchr(digits->str, '.');
    char *ip = dot ? g_strndup(digits->str, dot - digits->str) : g_strdup(digits->str);
    const char *dp = dot ? dot + 1 : "";
    int mi = count_digits(ip, "0"), dec = count_digits(dp, "0#?"), md = count_digits(dp, "0");
    int scale = 0;
    gboolean group = FALSE;
    const char *tail = dot && strpbrk(dp, "0#?") ? dp : ip;
    for (int k = (int)strlen(tail) - 1; k >= 0 && tail[k] == ','; k--) scale++;
    for (int k = 0; ip[k]; k++) if (ip[k] == ',' && strpbrk(ip + k, "0#?") && k) group = TRUE;
    g_string_append_printf(o, "<number:%s number:decimal-places=\"%d\"", expo ? "scientific-number" : "number", dec);
    if (!expo || md != dec) g_string_append_printf(o, " number:min-decimal-places=\"%d\"", md);
    g_string_append_printf(o, " number:min-integer-digits=\"%d\"", mi);
    if (group) g_string_append(o, " number:grouping=\"true\"");
    if (expo) g_string_append_printf(o, " number:min-exponent-digits=\"%d\"", MAX(count_digits(expo, "0#?"), 1));
    else if (scale) g_string_append_printf(o, " number:display-factor=\"%s\"", scale == 1 ? "1000" : scale == 2 ? "1000000" : "1000000000");
    if (lits->len && !expo) {
      g_string_append_c(o, '>');
      guint li = 0;
      for (const char *q = ip; *q; q++)
        if (*q == 1 && li < lits->len) {
          g_string_append_printf(o, "<number:embedded-text number:position=\"%d\">", count_digits(q, "0#?"));
          ods_esc(o, lits->pdata[li++]);
          g_string_append(o, "</number:embedded-text>");
        }
      g_string_append(o, "</number:number>");
    } else g_string_append(o, "/>");
    g_free(ip);
  }
  g_ptr_array_free(lits, TRUE);
  g_string_free(digits, TRUE);
}

static void section_out(GString *o, const char *name, const Sec *s, gboolean vol, const char *maps) {
  static const char *const el[] = {"number-style", "percentage-style", "currency-style", "date-style", "time-style", "text-style"};
  g_string_append_printf(o, "<number:%s style:name=\"%s\"", el[s->kind], name);
  if (vol) g_string_append(o, " style:volatile=\"true\"");
  gboolean elapsed = FALSE;
  for (guint i = 0; i < s->tok->len; i++) elapsed |= g_array_index(s->tok, Tok, i).t == '[';
  if (s->kind == S_TIME && elapsed) g_string_append(o, " number:truncate-on-overflow=\"false\"");
  g_string_append_c(o, '>');
  if (s->color) g_string_append_printf(o, "<style:text-properties fo:color=\"%s\"/>", s->color);
  Gap g = {o, g_string_new(NULL), g_string_new(NULL), NULL};
  guint n = s->tok->len, before = o->len, first = n, last = n;
  for (guint i = 0; i < n; i++) {
    char t = g_array_index(s->tok, Tok, i).t;
    if (t == 'N' || t == 'E') { if (first == n) first = i; last = i; }
  }
  const char *denom = NULL;
  if (last + 2 < n && g_array_index(s->tok, Tok, last + 1).t == '/' && g_ascii_isdigit(*g_array_index(s->tok, Tok, last + 2).s) &&
      g_array_index(s->tok, Tok, last + 2).t == 'L') denom = g_array_index(s->tok, Tok, last + 2).s;
  gboolean num_done = FALSE, cur_done = FALSE;
  for (guint i = 0; i < n; i++) {
    const Tok *t = &g_array_index(s->tok, Tok, i);
    if (s->kind == S_DATE || s->kind == S_TIME) {
      if (t->t == 'D' || t->t == '[') {
        int len = strlen(t->s);
        gboolean lng = len > 1;
        gap_flush(&g);
        switch (*t->s) {
        case 'd':
          if (len <= 2) g_string_append_printf(o, "<number:day%s/>", lng ? " number:style=\"long\"" : "");
          else g_string_append_printf(o, "<number:day-of-week%s/>", len > 3 ? " number:style=\"long\"" : "");
          break;
        case 'y': g_string_append_printf(o, "<number:year%s/>", len > 2 ? " number:style=\"long\"" : ""); break;
        case 'h': g_string_append_printf(o, "<number:hours%s/>", lng ? " number:style=\"long\"" : ""); break;
        case 's': {
          g_string_append_printf(o, "<number:seconds%s", lng ? " number:style=\"long\"" : "");
          const Tok *nx = i + 1 < n ? &g_array_index(s->tok, Tok, i + 1) : NULL;
          if (nx && nx->t == 'N' && *nx->s == '.') { g_string_append_printf(o, " number:decimal-places=\"%d\"", count_digits(nx->s, "0")); i++; }
          g_string_append(o, "/>");
          break;
        }
        default:
          if (s->kind == S_TIME || t->t == '[' || is_minutes(s, i)) g_string_append_printf(o, "<number:minutes%s/>", lng ? " number:style=\"long\"" : "");
          else g_string_append_printf(o, "<number:month%s%s/>", len > 2 ? " number:textual=\"true\"" : "", len == 2 || len == 4 ? " number:style=\"long\"" : "");
        }
      } else if (t->t == 'A') { gap_flush(&g); g_string_append(o, "<number:am-pm/>"); }
      else if (t->t == '*') { if (!g.fill) g.fill = g_strdup(t->s); }
      else gap_text(&g, t->s);
      continue;
    }
    if (t->t == '@') { if (s->kind == S_TEXT) { gap_flush(&g); g_string_append(o, "<number:text-content/>"); } }
    else if (t->t == 'G') {
      if (!num_done) { gap_flush(&g); g_string_append(o, "<number:number number:min-integer-digits=\"1\"/>"); num_done = TRUE; }
    } else if (i == first && !num_done && s->kind != S_TEXT) {
      gap_flush(&g);
      number_element(o, s, first, last, denom);
      num_done = TRUE;
      i = denom ? last + 2 : last;
    } else if (t->t == '%') gap_text(&g, "%");
    else if (t->t == '$') {
      if (s->kind == S_CURRENCY && !cur_done) {
        gap_flush(&g);
        g_string_append(o, "<number:currency-symbol>");
        ods_esc(o, t->s);
        g_string_append(o, "</number:currency-symbol>");
        cur_done = TRUE;
      } else gap_text(&g, t->s);
    } else if (t->t == '*') { if (!g.fill) g.fill = g_strdup(t->s); }
    else if (t->t == 'L' || t->t == '/') gap_text(&g, t->s);
  }
  gap_flush(&g);
  if (o->len == before) g_string_append(o, "<number:text/>");
  g_string_free(g.a, TRUE);
  g_string_free(g.b, TRUE);
  g_string_append(o, maps);
  g_string_append_printf(o, "</number:%s>", el[s->kind]);
}

void ods_numfmt_out(GString *o, const char *name, const char *code) {
  Sec s[4] = {0};
  int n = 0;
  const char *p = code;
  do {
    s[n].tok = NULL;
    const char *e = parse_section(p, &s[n]);
    n++;
    if (e > p && e[-1] == ';' && n < 4) { p = e; if (!*e) { parse_section(e, &s[n]); n++; break; } }
    else break;
  } while (n < 4);
  int main_ix = n == 4 ? 3 : n - 1;
  gboolean all_numbers = n == 2 && s[0].kind != S_TEXT && s[1].kind == S_TEXT && !s[0].cond[0];
  GString *maps = g_string_new(NULL);
  for (int i = 0; i < n; i++) {
    if (i == main_ix) continue;
    const char *cond = s[i].cond[0] ? s[i].cond
                     : n == 2 ? "value()>=0"
                     : i == 0 ? "value()>0" : i == 1 ? (s[0].cond[0] ? NULL : "value()<0") : "value()=0";
    if (!cond) cond = "value()<0";
    char *sub = g_strdup_printf("%sP%d", name, i);
    section_out(o, sub, &s[i], TRUE, "");
    g_string_append(maps, "<style:map style:condition=\"");
    ods_esc(maps, cond);
    g_string_append_printf(maps, "\" style:apply-style-name=\"%s\"/>", sub);
    if (all_numbers) g_string_append_printf(maps, "<style:map style:condition=\"value()&lt;0\" style:apply-style-name=\"%s\"/>", sub);
    g_free(sub);
  }
  section_out(o, name, &s[main_ix], FALSE, maps->str);
  g_string_free(maps, TRUE);
  for (int i = 0; i < n; i++) g_array_free(s[i].tok, TRUE);
}

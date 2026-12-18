#include "func.h"
#include "util.h"
#include <sys/stat.h>

#define MAX_FILE (200 << 20)

void sh_ext_add(ShBook *b, const char *target, GBytes *cache) {
  ShExt *e = g_new0(ShExt, 1);
  char *t = target ? g_uri_unescape_string(target, NULL) : NULL;
  if (!t) t = g_strdup(target ? target : "");
  const char *name = t;
  for (const char *p = t; *p; p++) if (*p == '/' || *p == '\\' || *p == ':') name = p + 1;
  e->name = g_utf8_make_valid(name, -1);
  e->cache = cache ? g_bytes_ref(cache) : NULL;
  g_free(t);
  if (!b->exts) b->exts = g_ptr_array_new();
  g_ptr_array_add(b->exts, e);
}

void sh_exts_free(GPtrArray *exts) {
  for (guint i = 0; exts && i < exts->len; i++) {
    ShExt *e = exts->pdata[i];
    g_free(e->name);
    if (e->cache) g_bytes_unref(e->cache);
    sh_book_free(e->book);
    g_free(e);
  }
  if (exts) g_ptr_array_free(exts, TRUE);
}

static ShBook *from_cache(GBytes *xml) {
  xmlDocPtr doc = xml ? od_xml_parse(xml) : NULL;
  xmlNodePtr eb = doc ? od_xml_child(xmlDocGetRootElement(doc), "externalBook") : NULL;
  ShBook *b = eb ? sh_book_new(SH_FMT_XLSX) : NULL;
  if (b) {
    OD_XML_FOREACH(n, od_xml_child(eb, "sheetNames")) {
      char *v = od_xml_attr(n, "val");
      if (od_xml_is(n, "sheetName")) sh_book_add_sheet(b, v ? v : "")->loaded = FALSE;
      g_free(v);
    }
    OD_XML_FOREACH(n, od_xml_child(eb, "definedNames")) {
      char *name = od_xml_attr(n, "name"), *ref = od_xml_attr(n, "refersTo");
      if (name && ref) sh_name_add(b->names, name, *ref == '=' ? ref + 1 : ref, -1);
      g_free(name); g_free(ref);
    }
    OD_XML_FOREACH(n, od_xml_child(eb, "sheetDataSet")) {
      char *id = od_xml_attr(n, "sheetId");
      ShSheet *sh = id ? sh_book_sheet(b, atoi(id)) : NULL;
      g_free(id);
      if (!sh) continue;
      OD_XML_FOREACH(row, n) OD_XML_FOREACH(c, row) {
        char *at = od_xml_attr(c, "r"), *t = od_xml_attr(c, "t"), *v = od_xml_text(od_xml_child(c, "v"));
        int r, k;
        if (at && v && sh_parse_ref(at, &r, &k)) {
          sh->loaded = TRUE;
          if (!g_strcmp0(t, "str") || !g_strcmp0(t, "s")) sh_set_str(b, sh, r, k, v, 0);
          else if (!g_strcmp0(t, "b")) sh_set_bool(sh, r, k, *v == '1', 0);
          else if (!g_strcmp0(t, "e")) sh_set_err(b, sh, r, k, v, 0);
          else sh_set_num(sh, r, k, g_ascii_strtod(v, NULL), 0);
        }
        g_free(at); g_free(t); g_free(v);
      }
    }
  }
  if (doc) xmlFreeDoc(doc);
  return b;
}

static ShBook *load_any(const char *path) {
  char *ext = od_ext(path);
  ShBook *b = !strcmp(ext, "xlsx") || !strcmp(ext, "xlsm") || !strcmp(ext, "xltx") || !strcmp(ext, "xltm") ? sh_xlsx_load(path, NULL) :
    !strcmp(ext, "xls") ? sh_xls_load(path, NULL) : !strcmp(ext, "ods") ? sh_ods_load(path, NULL) : !strcmp(ext, "csv") ? sh_csv_load(path, NULL) : NULL;
  g_free(ext);
  return b;
}

static ShExt *ext_at(ShBook *b, int i) {
  ShExt *e = b->exts && i >= 1 && i <= (int)b->exts->len ? b->exts->pdata[i - 1] : NULL;
  if (!e || e->tried) return e;
  e->tried = TRUE;
  if (b->path && *e->name && e->name[0] != '.') {
    char *dir = g_path_get_dirname(b->path), *p = g_build_filename(dir, e->name, NULL);
    struct stat st, own;
    if (!stat(p, &st) && S_ISREG(st.st_mode) && st.st_size < MAX_FILE && (stat(b->path, &own) || st.st_ino != own.st_ino || st.st_dev != own.st_dev))
      e->book = load_any(p);
    e->live = e->book != NULL;
    g_free(p); g_free(dir);
  }
  if (!e->book) e->book = from_cache(e->cache);
  return e;
}

static int split(ShBook *b, const char *s, const char **rest) {
  const char *open = strchr(s, '['), *end = open ? strchr(open, ']') : NULL;
  if (!end) return 0;
  *rest = end + 1;
  char *in = g_strndup(open + 1, end - open - 1), *stop;
  long n = strtol(in, &stop, 10);
  if (*stop || !*in) {
    n = 0;
    for (guint i = 0; b->exts && i < b->exts->len && !n; i++) if (text_eq(((ShExt *)b->exts->pdata[i])->name, in)) n = i + 1;
  }
  g_free(in);
  return (int)n;
}

static gboolean known(ShBook *b, int k) { return b->exts && k >= 1 && k <= (int)b->exts->len; }
gboolean sh_ext_linked(ShBook *b, const char *sheet) { const char *rest; return known(b, split(b, sheet, &rest)); }

ShSheet *sh_ext_sheet(ShBook *b, const char *name, ShBook **from) {
  const char *rest;
  ShExt *e = ext_at(b, split(b, name, &rest));
  int ix = e && e->book ? sh_book_sheet_index(e->book, rest) : -1;
  if (ix < 0) return NULL;
  ShSheet *sh = e->book->sheets->pdata[ix];
  if (!sh->loaded && (!e->live || !sh_book_ensure_loaded(e->book, sh, NULL))) return NULL;
  if (g_hash_table_size(sh->formulas)) {
    g_hash_table_remove_all(sh->formulas);
    g_hash_table_remove_all(sh->arrays);
    for (guint r = 0; r < sh->rows->len; r++) {
      ShRow *row = &g_array_index(sh->rows, ShRow, r);
      for (guint i = 0; i < row->n; i++) row->cells[i].flags = 0;
    }
  }
  if (from) *from = e->book;
  return sh;
}

gboolean sh_ext_name(ShBook *b, const char *sheet, const char *name, ShArea *out) {
  const char *rest;
  ShExt *e = ext_at(b, split(b, sheet, &rest));
  for (guint i = 0; e && e->book && i < e->book->names->len; i++) {
    const ShName *n = e->book->names->pdata[i];
    if (!text_eq(n->name, name) || !n->formula) continue;
    GArray *a = g_array_new(FALSE, FALSE, sizeof(ShArea));
    gboolean ok = sh_ref_areas(e->book, NULL, n->formula, a) && a->len == 1;
    if (ok) {
      *out = g_array_index(a, ShArea, 0);
      char *full = g_strdup_printf("[%d]%s", split(b, sheet, &rest), out->sheet->name);
      ok = (out->sheet = sh_ext_sheet(b, full, NULL)) != NULL;
      g_free(full);
    }
    g_array_free(a, TRUE);
    return ok;
  }
  return FALSE;
}

char *sh_ext_spell(ShBook *b, const char *formula, gboolean names) {
  if (!formula || (names && !b->exts) || !strchr(formula, '[')) return g_strdup(formula);
  Arena ar = {0};
  int n, pos = 0;
  FxTok *t = fx_tokens(&ar, formula, &n);
  GString *g = g_string_new(NULL);
  for (int i = 0; i < n; i++) {
    const char *rest;
    if (!t[i].ref.ext || !t[i].ref.sheet || t[i].body <= t[i].start) continue;
    int k = split(b, t[i].ref.sheet, &rest);
    if (!known(b, k)) {
      if (names) continue;
      g_string_append_len(g, formula + pos, t[i].start - pos);
      g_string_append(g, "#REF!");
      pos = t[i].end;
      continue;
    }
    const char *file = ((ShExt *)b->exts->pdata[k - 1])->name;
    char *num = g_strdup_printf("%d", k);
    gboolean q = *rest && fx_sheet_needs_quotes(rest);
    for (const char *p = names ? file : ""; *p; p = g_utf8_next_char(p)) { gunichar u = g_utf8_get_char(p); if (!g_unichar_isalnum(u) && u != '_' && u != '.') q = TRUE; }
    g_string_append_len(g, formula + pos, t[i].start - pos);
    if (q) g_string_append_c(g, '\'');
    g_string_append_printf(g, "[%s]", names ? file : num);
    for (const char *p = rest; *p; p++) { if (*p == '\'') g_string_append_c(g, '\''); g_string_append_c(g, *p); }
    g_string_append(g, q ? "'!" : "!");
    pos = t[i].body;
    g_free(num);
  }
  g_string_append(g, formula + pos);
  ar_free(&ar);
  return g_string_free(g, FALSE);
}

#define _GNU_SOURCE
#include "platform/platform.h"
#include "xlsb_priv.h"
#include "xlsb.h"
#include "crypt/crypt.h"
#include "../i18n.h"
#include <archive.h>
#include <archive_entry.h>
#include <libxml/xmlreader.h>
#include <unistd.h>
#include <math.h>
#include <string.h>

#define XML_HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
#define NS_MAIN "xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\""

guint8 rd_8(Rd *r) { if (r->p >= r->e) { r->bad = TRUE; return 0; } return *r->p++; }
guint16 rd_16(Rd *r) { guint16 a = rd_8(r); return a | rd_8(r) << 8; }
guint32 rd_32(Rd *r) { guint32 a = rd_16(r); return a | (guint32)rd_16(r) << 16; }
double rd_f(Rd *r) {
  guint64 v = rd_32(r);
  v |= (guint64)rd_32(r) << 32;
  double d;
  memcpy(&d, &v, 8);
  return isfinite(d) ? d : 0;
}

char *rd_utf16(Rd *r, gsize n) {
  if (n > (gsize)(r->e - r->p) / 2) { r->bad = TRUE; n = (r->e - r->p) / 2; }
  GString *s = g_string_sized_new(n + 1);
  for (gsize i = 0; i < n; i++) {
    gunichar u = r->p[0] | r->p[1] << 8;
    r->p += 2;
    if (u >= 0xD800 && u < 0xDC00 && i + 1 < n && (r->p[1] & 0xFC) == 0xDC) {
      u = 0x10000 + ((u & 0x3FF) << 10) + ((r->p[0] | r->p[1] << 8) & 0x3FF);
      r->p += 2;
      i++;
    } else if ((u >= 0xD800 && u < 0xE000) || u >= 0xFFFE) u = 0xFFFD;
    if (u) g_string_append_unichar(s, u);
  }
  return g_string_free(s, FALSE);
}
char *rd_nstr(Rd *r) {
  guint32 n = rd_32(r);
  return r->bad || n == G_MAXUINT32 ? NULL : rd_utf16(r, n);
}
char *rd_str(Rd *r) { char *s = rd_nstr(r); return s ? s : g_strdup(""); }

gboolean rd_range(Rd *r, ShRange *o) {
  guint32 r1 = rd_32(r), r2 = rd_32(r), c1 = rd_32(r), c2 = rd_32(r);
  if (r->bad || r1 > r2 || c1 > c2 || r2 >= XB_ROWS || c2 >= XB_COLS) return FALSE;
  *o = (ShRange){.r1 = r1, .c1 = c1, .r2 = r2, .c2 = c2};
  return TRUE;
}

static void put_range(GString *o, const ShRange *g) { char *t = xl_range_text(g); g_string_append(o, t); g_free(t); }

char *rd_sqref(Rd *r, ShRange *first) {
  guint32 n = rd_32(r);
  if (r->bad || n > (gsize)(r->e - r->p) / 16) { r->bad = TRUE; return NULL; }
  GString *s = g_string_new(NULL);
  for (guint32 i = 0; i < n; i++) {
    ShRange g;
    if (!rd_range(r, &g)) continue;
    if (s->len) g_string_append_c(s, ' '); else if (first) *first = g;
    put_range(s, &g);
  }
  if (!s->len) { g_string_free(s, TRUE); return NULL; }
  return g_string_free(s, FALSE);
}

gboolean rd_next(Rd *f, int *type, Rd *rec) {
  if (f->p >= f->e) return FALSE;
  int t = rd_8(f);
  if (t & 0x80) t = (t & 0x7F) | (rd_8(f) & 0x7F) << 7;
  guint32 size = 0;
  for (int i = 0; i < 4; i++) {
    guint8 c = rd_8(f);
    size |= (guint32)(c & 0x7F) << (7 * i);
    if (!(c & 0x80)) break;
  }
  if (f->bad) return FALSE;
  if (size > (gsize)(f->e - f->p)) { f->p = f->e; return FALSE; }
  *rec = (Rd){f->p, f->p + size};
  f->p += size;
  *type = t;
  return TRUE;
}

static Rd part_rd(GBytes *b) {
  gsize n = 0;
  const guint8 *p = b ? g_bytes_get_data(b, &n) : NULL;
  return (Rd){p, p ? p + n : NULL};
}

typedef struct {
  Xb b;
  struct archive *w;
  int fd;
  gboolean failed;
  GHashTable *done;
  GQueue todo;
  GString *types;
  GHashTable *old_types;
  GString *defaults;
} Conv;

typedef enum { P_COPY, P_BOOK, P_SHEET, P_CHARTSHEET, P_MACRO, P_STYLES, P_SST, P_NOTES, P_TABLE, P_EXT, P_META } Kind;
typedef struct { char *from, *to; Kind kind; } Job;

static const struct { const char *rel; Kind kind; const char *type; } kinds[] = {
  {"officeDocument", P_BOOK, XL_CT "sheet.main+xml"}, {"worksheet", P_SHEET, XL_CT "worksheet+xml"}, {"chartsheet", P_CHARTSHEET, XL_CT "chartsheet+xml"},
  {"xlMacrosheet", P_MACRO, XL_CT "worksheet+xml"}, {"xlIntlMacrosheet", P_MACRO, XL_CT "worksheet+xml"}, {"styles", P_STYLES, XL_CT "styles+xml"},
  {"sharedStrings", P_SST, XL_CT "sharedStrings+xml"}, {"comments", P_NOTES, XL_CT "comments+xml"}, {"table", P_TABLE, XL_CT "table+xml"},
  {"externalLink", P_EXT, XL_CT "externalLink+xml"}, {"sheetMetadata", P_META, XL_CT "sheetMetadata+xml"},
};

static void put_raw(Conv *c, const char *s, gsize n) {
  while (n && !c->failed) {
    la_ssize_t k = archive_write_data(c->w, s, n);
    if (k <= 0) c->failed = TRUE; else { s += k; n -= k; }
  }
}
static void put_begin(Conv *c, const char *name) {
  struct archive_entry *e = archive_entry_new();
  archive_entry_set_pathname(e, name);
  archive_entry_set_filetype(e, AE_IFREG);
  archive_entry_set_perm(e, 0644);
  if (archive_write_header(c->w, e) < ARCHIVE_WARN) c->failed = TRUE;
  archive_entry_free(e);
}
static void put_part(Conv *c, const char *name, const char *data, gsize n) { put_begin(c, name); put_raw(c, data, n); }
static void drain(Conv *c, GString *o, gsize above) {
  if (o->len <= above) return;
  put_raw(c, o->str, o->len);
  g_string_truncate(o, 0);
}

static const char *rel_kind(const char *type) { const char *p = type ? strrchr(type, '/') : NULL; return p ? p + 1 : ""; }

static void write_rels(Conv *c, const char *from, const char *to) {
  char *path = xl_rels_path(from), *dir = g_path_get_dirname(from);
  GBytes *b = od_zip_get(c->b.zip, path);
  xmlDocPtr doc = b ? od_xml_parse(b) : NULL;
  GString *o = g_string_new(XML_HEAD "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
  int n = 0;
  OD_XML_FOREACH(r, doc ? xmlDocGetRootElement(doc) : NULL) {
    if (!od_xml_is(r, "Relationship")) continue;
    char *id = od_xml_attr(r, "Id"), *type = od_xml_attr(r, "Type"), *target = od_xml_attr(r, "Target"), *mode = od_xml_attr(r, "TargetMode");
    const char *kind = rel_kind(type);
    char *out = NULL;
    if (id && type && target && !g_strcmp0(mode, "External")) out = g_strdup(target);
    else if (id && type && target) {
      char *part = xl_resolve(dir, target);
      GPtrArray *all = od_zip_has(c->b.zip, part) ? NULL : od_zip_names(c->b.zip);
      for (guint i = 0; all && i < all->len; i++) if (!g_ascii_strcasecmp(all->pdata[i], part)) { g_free(part); part = g_strdup(all->pdata[i]); break; }
      const char *known = g_hash_table_lookup(c->done, part);
      if (!known && od_zip_has(c->b.zip, part)) {
        Job *j = g_new0(Job, 1);
        gboolean bin = g_str_has_suffix(part, ".bin") || g_str_has_suffix(part, ".BIN");
        guint k = 0;
        while (k < G_N_ELEMENTS(kinds) && strcmp(kinds[k].rel, kind)) k++;
        if (k < G_N_ELEMENTS(kinds) && bin) {
          j->kind = kinds[k].kind;
          j->to = g_strdup_printf("%.*sxml", (int)strlen(part) - 3, part);
          g_string_append_printf(c->types, "<Override PartName=\"/%s\" ContentType=\"%s\"/>", j->to, kinds[k].type);
        } else if (!bin) {
          j->to = g_strdup(part);
          char *key = g_strconcat("/", part, NULL);
          const char *t = g_hash_table_lookup(c->old_types, key);
          if (t) { g_string_append(c->types, "<Override"); xb_attr(c->types, "PartName", key); xb_attr(c->types, "ContentType", t); g_string_append(c->types, "/>"); }
          g_free(key);
        } else {
          if (!strcmp(kind, "vbaProject")) c->b.loss |= XB_L_VBA;
          else if (strstr(kind, "pivot")) c->b.loss |= XB_L_PIVOT;
          else if (strcmp(kind, "calcChain") && strcmp(kind, "xlBinaryIndex") && strcmp(kind, "printerSettings")) c->b.loss |= XB_L_OTHER;
        }
        j->from = g_strdup(part);
        g_hash_table_insert(c->done, g_strdup(part), g_strdup(j->to ? j->to : ""));
        if (j->to) g_queue_push_tail(&c->todo, j); else { g_free(j->from); g_free(j); }
        known = g_hash_table_lookup(c->done, part);
      }
      if (known && *known) out = g_strconcat("/", known, NULL);
      g_free(part);
    }
    if (out) {
      gboolean macro = !strcmp(kind, "xlMacrosheet") || !strcmp(kind, "xlIntlMacrosheet");
      g_string_append(o, "<Relationship");
      xb_attr(o, "Id", id);
      xb_attr(o, "Type", macro ? XL_REL "worksheet" : type);
      xb_attr(o, "Target", out);
      xb_attr(o, "TargetMode", mode);
      g_string_append(o, "/>");
      n++;
    }
    g_free(out); g_free(id); g_free(type); g_free(target); g_free(mode);
  }
  g_string_append(o, "</Relationships>");
  char *name = xl_rels_path(to);
  if (n) put_part(c, name, o->str, o->len);
  g_string_free(o, TRUE);
  g_free(name); g_free(path); g_free(dir);
  if (doc) xmlFreeDoc(doc);
  if (b) g_bytes_unref(b);
}

static void sheet_free(gpointer p) { XbSheet *s = p; g_free(s->name); g_free(s->rid); g_free(s); }
static void sup_free(gpointer p) { XbSup *s = p; g_ptr_array_unref(s->sheets); g_ptr_array_unref(s->names); g_free(s); }
static void table_free(gpointer p) { XbTable *t = p; g_free(t->name); g_ptr_array_unref(t->cols); g_free(t); }

static XbSup *add_sup(Xb *b, int kind) {
  XbSup *s = g_new0(XbSup, 1);
  s->kind = kind;
  s->sheets = g_ptr_array_new_with_free_func(g_free);
  s->names = g_ptr_array_new_with_free_func(g_free);
  g_ptr_array_add(b->sups, s);
  return s;
}

static void read_ext(Conv *c, XbSup *s, const char *part) {
  GBytes *b = part ? od_zip_get(c->b.zip, part) : NULL;
  Rd f = part_rd(b), r;
  int type;
  while (rd_next(&f, &type, &r)) {
    if (type == 359) for (guint32 n = rd_32(&r); n && !r.bad; n--) { char *t = rd_str(&r); if (r.bad) g_free(t); else g_ptr_array_add(s->sheets, t); }
    else if (type == 577) g_ptr_array_add(s->names, rd_str(&r));
  }
  if (b) g_bytes_unref(b);
}

static void read_tables(Conv *c, const char *sheet) {
  Rels rels;
  xl_rels_load(c->b.zip, sheet, &rels);
  GHashTableIter it;
  gpointer v;
  g_hash_table_iter_init(&it, rels.by_id);
  while (g_hash_table_iter_next(&it, NULL, &v)) {
    if (!strstr(v, "tables/") && !strstr(v, "table")) continue;
    GBytes *b = od_zip_get(c->b.zip, v);
    Rd f = part_rd(b), r;
    int type;
    XbTable *t = NULL;
    while (g_str_has_suffix(v, ".bin") && rd_next(&f, &type, &r)) {
      if (type == 343 && !t) {
        ShRange g;
        rd_range(&r, &g);
        rd_32(&r);
        guint32 id = rd_32(&r);
        for (int i = 0; i < 10; i++) rd_32(&r);
        char *name = rd_nstr(&r), *shown = rd_nstr(&r);
        if (shown || name) {
          t = g_new0(XbTable, 1);
          t->name = shown && *shown ? g_strdup(shown) : g_strdup(name ? name : "");
          t->cols = g_ptr_array_new_with_free_func(g_free);
          g_hash_table_replace(c->b.tables, GUINT_TO_POINTER(id), t);
        }
        g_free(name); g_free(shown);
      } else if (type == 347 && t) {
        for (int i = 0; i < 6; i++) rd_32(&r);
        char *name = rd_nstr(&r), *cap = rd_nstr(&r);
        g_ptr_array_add(t->cols, g_strdup(cap && *cap ? cap : name ? name : ""));
        g_free(name); g_free(cap);
      }
    }
    if (b) g_bytes_unref(b);
  }
  xl_rels_free(&rels);
}

static void put_hash(GString *o, Rd *r, guint32 spin, const char *pre) {
  char *b64[2] = {NULL, NULL};
  for (int i = 0; i < 2; i++) {
    guint32 n = rd_32(r);
    if (r->bad || n > (gsize)(r->e - r->p) || n > 1024) { r->bad = TRUE; break; }
    if (n) b64[i] = g_base64_encode(r->p, n);
    r->p += n;
  }
  char *alg = r->bad ? NULL : rd_nstr(r);
  if (alg && *alg && b64[0]) {
    char name[40];
#define ATTR(x) (g_snprintf(name, sizeof name, "%s" x, pre), *pre ? name : (name[0] = g_ascii_tolower(name[0]), name))
    xb_attr(o, ATTR("AlgorithmName"), alg);
    xb_attr(o, ATTR("HashValue"), b64[0]);
    xb_attr(o, ATTR("SaltValue"), b64[1]);
    g_string_append_printf(o, " %s=\"%u\"", ATTR("SpinCount"), spin);
#undef ATTR
  }
  g_free(alg); g_free(b64[0]); g_free(b64[1]);
}

typedef struct { guint32 flags; gint32 tab; char *name, *note; Rd f; } Name;
static void name_clear(gpointer p) { Name *n = p; g_free(n->name); g_free(n->note); }

static void conv_book(Conv *c, GBytes *part, const char *from, const char *to) {
  Xb *b = &c->b;
  Rels rels;
  xl_rels_load(b->zip, from, &rels);
  Rd f = part_rd(part), r;
  int type;
  GString *pr = g_string_new(NULL), *views = g_string_new(NULL), *calc = g_string_new(NULL), *exts = g_string_new(NULL), *prot = g_string_new(NULL), *hash = g_string_new(NULL);
  GArray *names = g_array_new(FALSE, TRUE, sizeof(Name));
  g_array_set_clear_func(names, name_clear);
  int n_ext = 0;
  while (rd_next(&f, &type, &r)) switch (type) {
    case 153: {
      guint32 fl = rd_32(&r), theme = rd_32(&r);
      char *code = rd_nstr(&r);
      g_string_truncate(pr, 0);
      if (fl & 1) g_string_append(pr, " date1904=\"1\"");
      if (fl & 4) g_string_append(pr, " showBorderUnselectedTables=\"0\"");
      if (code && *code) xb_attr(pr, "codeName", code);
      if (theme) g_string_append_printf(pr, " defaultThemeVersion=\"%u\"", theme);
      g_free(code);
      break;
    }
    case 677: {
      guint32 spin = rd_32(&r), rev = rd_32(&r);
      rd_16(&r);
      g_string_truncate(hash, 0);
      put_hash(hash, &r, spin, "workbook");
      put_hash(hash, &r, rev, "revisions");
      break;
    }
    case 534: {
      int pw = rd_16(&r), rv = rd_16(&r), fl = rd_16(&r);
      g_string_truncate(prot, 0);
      if (pw) g_string_append_printf(prot, " workbookPassword=\"%04X\"", pw);
      if (rv) g_string_append_printf(prot, " revisionsPassword=\"%04X\"", rv);
      g_string_append_printf(prot, "%s%s%s%s", hash->str, fl & 1 ? " lockStructure=\"1\"" : "", fl & 2 ? " lockWindows=\"1\"" : "", fl & 4 ? " lockRevision=\"1\"" : "");
      break;
    }
    case 158: {
      int v[4];
      for (int i = 0; i < 4; i++) v[i] = rd_32(&r);
      guint32 ratio = rd_32(&r), first = rd_32(&r), cur = rd_32(&r);
      int fl = rd_8(&r);
      g_string_append_printf(views, "<workbookView xWindow=\"%d\" yWindow=\"%d\" windowWidth=\"%u\" windowHeight=\"%u\" tabRatio=\"%u\" firstSheet=\"%u\" activeTab=\"%u\"%s%s%s/>",
                             v[0], v[1], (guint)v[2], (guint)v[3], ratio, first, cur, fl & 8 ? "" : " showHorizontalScroll=\"0\"", fl & 16 ? "" : " showVerticalScroll=\"0\"",
                             fl & 32 ? "" : " showSheetTabs=\"0\"");
      break;
    }
    case 156: {
      XbSheet *s = g_new0(XbSheet, 1);
      s->state = rd_32(&r);
      rd_32(&r);
      Rd t = r;
      s->rid = rd_str(&r);
      s->name = rd_str(&r);
      if (r.bad || r.p != r.e) {
        g_free(s->rid); g_free(s->name);
        rd_32(&t);
        s->rid = rd_str(&t);
        s->name = rd_str(&t);
      }
      g_ptr_array_add(b->sheets, s);
      break;
    }
    case 157: {
      rd_32(&r);
      guint32 mode = rd_32(&r), count = rd_32(&r);
      double delta = rd_f(&r);
      rd_32(&r);
      int fl = rd_16(&r);
      g_string_truncate(calc, 0);
      if (mode == 0) g_string_append(calc, " calcMode=\"manual\""); else if (mode == 2) g_string_append(calc, " calcMode=\"autoNoTable\"");
      if (!(fl & 2)) g_string_append(calc, " refMode=\"R1C1\"");
      if (fl & 4) { g_string_append_printf(calc, " iterate=\"1\" iterateCount=\"%u\" iterateDelta=\"", count); xl_number(calc, delta); g_string_append_c(calc, '"'); }
      if (!(fl & 8)) g_string_append(calc, " fullPrecision=\"0\"");
      break;
    }
    case 355: {
      XbSup *s = add_sup(b, SUP_BOOK);
      char *id = rd_str(&r);
      s->ext = ++n_ext;
      g_string_append(exts, "<externalReference");
      xb_attr(exts, "r:id", id);
      g_string_append(exts, "/>");
      read_ext(c, s, g_hash_table_lookup(rels.by_id, id));
      g_free(id);
      break;
    }
    case 357: case 358: add_sup(b, SUP_SELF); break;
    case 667: add_sup(b, SUP_ADD); break;
    case 361: if (b->sups->len) g_ptr_array_add(((XbSup *)b->sups->pdata[b->sups->len - 1])->names, rd_str(&r)); break;
    case 362: {
      guint32 n = rd_32(&r);
      for (guint32 i = 0; i < n && r.p + 12 <= r.e; i++) { XbXti t; t.sup = rd_32(&r); t.first = rd_32(&r); t.last = rd_32(&r); g_array_append_val(b->xti, t); }
      break;
    }
    case 39: {
      Name n = {.flags = rd_32(&r)};
      rd_8(&r);
      n.tab = rd_32(&r);
      n.name = rd_str(&r);
      n.f = r;
      Rd skip = r;
      guint32 a = rd_32(&skip);
      if (a <= (gsize)(skip.e - skip.p)) { skip.p += a; a = rd_32(&skip); if (!skip.bad && a <= (gsize)(skip.e - skip.p)) { skip.p += a; n.note = rd_nstr(&skip); } }
      if ((n.flags & 32) && !g_str_has_prefix(n.name, "_xlnm.")) { char *t = g_strconcat("_xlnm.", n.name, NULL); g_free(n.name); n.name = t; }
      g_array_append_val(names, n);
      g_ptr_array_add(b->names, g_strdup(n.name));
      break;
    }
  }
  for (guint i = 0; i < b->sheets->len; i++) {
    const char *p = g_hash_table_lookup(rels.by_id, ((XbSheet *)b->sheets->pdata[i])->rid);
    if (p) read_tables(c, p);
  }
  const char *meta = g_hash_table_lookup(rels.by_type, "sheetMetadata");
  GBytes *mb = meta ? od_zip_get(b->zip, meta) : NULL;
  if (mb) {
    static const char tag[] = "X\0L\0D\0A\0P\0R";
    gsize n;
    const void *p = g_bytes_get_data(mb, &n);
    b->dyn = memmem(p, n, tag, 11) != NULL;
    g_bytes_unref(mb);
  }

  static const char *const states[] = {NULL, "hidden", "veryHidden"};
  GString *o = g_string_new(XML_HEAD "<workbook " NS_MAIN ">");
  g_string_append_printf(o, "<workbookPr%s/>", pr->str);
  if (prot->len) g_string_append_printf(o, "<workbookProtection%s/>", prot->str);
  if (views->len) g_string_append_printf(o, "<bookViews>%s</bookViews>", views->str);
  g_string_append(o, "<sheets>");
  for (guint i = 0; i < b->sheets->len; i++) {
    XbSheet *s = b->sheets->pdata[i];
    g_string_append(o, "<sheet");
    xb_attr(o, "name", s->name);
    g_string_append_printf(o, " sheetId=\"%u\"", i + 1);
    if (s->state == 1 || s->state == 2) xb_attr(o, "state", states[s->state]);
    xb_attr(o, "r:id", s->rid);
    g_string_append(o, "/>");
  }
  g_string_append(o, "</sheets>");
  if (exts->len) g_string_append_printf(o, "<externalReferences>%s</externalReferences>", exts->str);
  GString *dn = g_string_new(NULL);
  for (guint i = 0; i < names->len; i++) {
    Name *n = &g_array_index(names, Name, i);
    if ((n->flags & 0x20002) || (n->tab >= 0 && (guint)n->tab >= b->sheets->len)) continue;
    char *t = xb_parsed(b, &n->f, 0, 0, TRUE);
    if (!t) continue;
    g_string_append(dn, "<definedName");
    xb_attr(dn, "name", n->name);
    if (n->note && *n->note) xb_attr(dn, "comment", n->note);
    if (n->tab >= 0) g_string_append_printf(dn, " localSheetId=\"%d\"", n->tab);
    if (n->flags & 1) g_string_append(dn, " hidden=\"1\"");
    g_string_append_c(dn, '>');
    xb_text(dn, t, FALSE);
    g_string_append(dn, "</definedName>");
    g_free(t);
  }
  if (dn->len) g_string_append_printf(o, "<definedNames>%s</definedNames>", dn->str);
  g_string_append_printf(o, "<calcPr calcId=\"191029\"%s/></workbook>", calc->str);
  put_part(c, to, o->str, o->len);
  g_string_free(o, TRUE); g_string_free(dn, TRUE); g_string_free(pr, TRUE); g_string_free(views, TRUE); g_string_free(calc, TRUE); g_string_free(exts, TRUE); g_string_free(prot, TRUE); g_string_free(hash, TRUE);
  g_array_free(names, TRUE);
  xl_rels_free(&rels);
}

typedef struct {
  gboolean on;
  int r, c;
  guint32 style;
  int type;
  gboolean fmla, exp, meta;
  guint32 er, ec;
  Rd tokens, value;
  char *f;
} Cell;

typedef struct {
  Conv *c;
  GString *o;
  gboolean data, macro;
  Cell cell;
  int row, col;
  GHashTable *shared;
  guint n_shared;
} Sheet;

static guint64 cell_key(guint32 r, guint32 c) { return (guint64)r << 14 | (c & 0x3FFF); }
static void shared_put(Sheet *s, guint32 r, guint32 c, int v) {
  guint64 *k = g_new(guint64, 1);
  *k = cell_key(r, c);
  g_hash_table_replace(s->shared, k, GINT_TO_POINTER(v));
}

static void flush_cell(Sheet *s) {
  Cell *k = &s->cell;
  GString *o = s->o;
  if (!k->on) return;
  k->on = FALSE;
  char ref[8];
  sh_col_name(k->c, ref);
  g_string_append_printf(o, "<c r=\"%s%d\"", ref, k->r + 1);
  if (k->style) g_string_append_printf(o, " s=\"%u\"", k->style);
  Rd v = k->value;
  const char *t = NULL;
  switch (k->type) {
  case 3: case 11: t = "e"; break;
  case 4: case 10: t = "b"; break;
  case 6: case 62: t = "inlineStr"; break;
  case 8: t = "str"; break;
  case 7: t = "s"; break;
  }
  if (t) g_string_append_printf(o, " t=\"%s\"", t);
  if (k->type == 1 && !k->f) { g_string_append(o, "/>"); return; }
  if (k->meta && s->c->b.dyn && k->f && strstr(k->f, "t=\"array\"")) g_string_append(o, " cm=\"1\"");
  g_string_append_c(o, '>');
  if (k->f) g_string_append(o, k->f);
  else if (k->fmla && k->exp) {
    guint64 key = cell_key(k->er, k->ec);
    int si = GPOINTER_TO_INT(g_hash_table_lookup(s->shared, &key));
    if (si > 0) g_string_append_printf(o, "<f t=\"shared\" si=\"%d\"/>", si - 1);
    else if (!g_hash_table_contains(s->shared, &key) && !s->macro) s->c->b.loss |= XB_L_FORMULA;
  } else if (k->fmla && !s->macro) {
    char *f = xb_parsed(&s->c->b, &k->tokens, k->r, k->c, FALSE);
    if (f) { g_string_append(o, "<f>"); xb_text(o, f, FALSE); g_string_append(o, "</f>"); }
    g_free(f);
  }
  g_clear_pointer(&k->f, g_free);
  switch (k->type) {
  case 2: {
    guint32 x = rd_32(&v);
    double d;
    if (x & 2) d = (gint32)x >> 2;
    else { guint64 u = (guint64)(x & 0xFFFFFFFC) << 32; memcpy(&d, &u, 8); if (!isfinite(d)) d = 0; }
    g_string_append(o, "<v>"); xl_number(o, x & 1 ? d / 100 : d); g_string_append(o, "</v>");
    break;
  }
  case 5: case 9: g_string_append(o, "<v>"); xl_number(o, rd_f(&v)); g_string_append(o, "</v>"); break;
  case 3: case 11: { int e = rd_8(&v); g_string_append_printf(o, "<v>%s</v>", e == 0x2B ? "#GETTING_DATA" : xls_error_text(e)); break; }
  case 4: case 10: g_string_append_printf(o, "<v>%d</v>", rd_8(&v) != 0); break;
  case 7: g_string_append_printf(o, "<v>%u</v>", rd_32(&v)); break;
  case 6: case 8: {
    char *x = rd_str(&v);
    g_string_append(o, k->type == 6 ? "<is><t xml:space=\"preserve\">" : "<v>");
    xb_text(o, x, FALSE);
    g_string_append(o, k->type == 6 ? "</t></is>" : "</v>");
    g_free(x);
    break;
  }
  case 62: g_string_append(o, "<is>"); xb_rich(&s->c->b, o, &v); g_string_append(o, "</is>"); break;
  }
  g_string_append(o, "</c>");
  drain(s->c, o, 1 << 16);
}

static void cell_begin(Sheet *s, int type, Rd *r, gboolean meta) {
  flush_cell(s);
  gboolean brief = type >= 12 && type <= 18;
  guint32 col = brief ? (guint32)s->col + 1 : rd_32(r), st = rd_32(r) & 0xFFFFFF;
  if (brief) type -= 11;
  if (r->bad || col >= XB_COLS || s->row < 0) return;
  s->col = col;
  Cell *k = &s->cell;
  *k = (Cell){.on = TRUE, .r = s->row, .c = col, .style = st, .type = type, .meta = meta, .value = *r};
  if (type < 8 || type > 11) return;
  k->fmla = TRUE;
  if (type == 8) g_free(rd_str(r)); else if (type == 9) rd_f(r); else rd_8(r);
  rd_16(r);
  k->tokens = *r;
  Rd t = *r;
  guint32 cce = rd_32(&t);
  if (!t.bad && cce == 5 && rd_8(&t) == 1) {
    k->exp = TRUE;
    k->er = rd_32(&t);
    k->ec = rd_32(&t) >= 4 ? rd_32(&t) : col;
  }
}

static void cell_formula(Sheet *s, int type, Rd *r) {
  Cell *k = &s->cell;
  ShRange g;
  if (!rd_range(r, &g) || !k->on || s->macro) return;
  GString *o = g_string_new(NULL);
  char *range = xl_range_text(&g);
  if (type == 428) {
    guint32 r1 = rd_32(r), c1 = rd_32(r), r2 = rd_32(r), c2 = rd_32(r);
    int fl = rd_8(r);
    ShRange a = {.r1 = r1 % XB_ROWS, .c1 = c1 % XB_COLS, .r2 = r1 % XB_ROWS, .c2 = c1 % XB_COLS}, z = {.r1 = r2 % XB_ROWS, .c1 = c2 % XB_COLS, .r2 = r2 % XB_ROWS, .c2 = c2 % XB_COLS};
    char *ta = xl_range_text(&a), *tz = xl_range_text(&z);
    g_string_append_printf(o, "<f t=\"dataTable\" ref=\"%s\" dt2D=\"%d\" dtr=\"%d\" r1=\"%s\"", range, (fl >> 1) & 1, fl & 1, ta);
    if (fl & 2) g_string_append_printf(o, " r2=\"%s\"", tz);
    g_string_append(o, "/>");
    g_free(ta); g_free(tz);
    k->f = g_string_free(o, FALSE);
    shared_put(s, k->er, k->ec, 0);
  } else {
    if (type == 426) rd_8(r);
    char *f = xb_parsed(&s->c->b, r, k->r, k->c, type == 427);
    if (f) {
      if (type == 427) g_string_append_printf(o, "<f t=\"shared\" ref=\"%s\" si=\"%u\">", range, s->n_shared);
      else g_string_append_printf(o, "<f t=\"array\" ref=\"%s\">", range);
      xb_text(o, f, FALSE);
      g_string_append(o, "</f>");
      g_free(k->f);
      k->f = g_strdup(o->str);
      shared_put(s, k->er, k->ec, type == 427 ? (int)++s->n_shared : 0);
    }
    g_free(f);
    g_string_free(o, TRUE);
  }
  g_free(range);
}

static void row_begin(Sheet *s, Rd *r) {
  flush_cell(s);
  if (s->row >= 0) g_string_append(s->o, "</row>");
  guint32 row = rd_32(r), st = rd_32(r);
  int ht = rd_16(r), a = rd_8(r), f = rd_8(r);
  s->row = -1;
  if (r->bad || row >= XB_ROWS) return;
  s->row = row;
  s->col = -1;
  GString *o = s->o;
  g_string_append_printf(o, "<row r=\"%u\"", row + 1);
  if (f & 0x40) g_string_append_printf(o, " s=\"%u\" customFormat=\"1\"", st);
  if (ht) { g_string_append(o, " ht=\""); xl_number(o, ht / 20.0); g_string_append_c(o, '"'); }
  if (f & 0x10) g_string_append(o, " hidden=\"1\"");
  if (f & 0x20) g_string_append(o, " customHeight=\"1\"");
  if (f & 7) g_string_append_printf(o, " outlineLevel=\"%d\"", f & 7);
  if (f & 8) g_string_append(o, " collapsed=\"1\"");
  if (a & 1) g_string_append(o, " thickTop=\"1\"");
  if (a & 2) g_string_append(o, " thickBot=\"1\"");
  g_string_append_c(o, '>');
}

enum { X_PR, X_DIM, X_VIEWS, X_FMT, X_COLS, X_PROT, X_FILTER, X_MERGE, X_CF, X_DV, X_LINKS, X_PRINT, X_MARGINS, X_PAGE, X_HEAD, X_RBRK, X_CBRK, X_DRAW, X_VML,
       X_VMLHF, X_TABLES, X_N };

static const char *const operators[] = {"between", "notBetween", "equal", "notEqual", "greaterThan", "lessThan", "greaterThanOrEqual", "lessThanOrEqual"};
static const char *const icons[] = {"3Arrows", "3ArrowsGray", "3Flags", "3TrafficLights1", "3TrafficLights2", "3Signs", "3Symbols", "3Symbols2", "4Arrows",
  "4ArrowsGray", "4RedToBlack", "4Rating", "4TrafficLights", "5Arrows", "5ArrowsGray", "5Rating", "5Quarters"};

static void tag_text(GString *o, const char *tag, char *take) {
  if (!take) return;
  g_string_append_printf(o, "<%s>", tag);
  xb_text(o, take, FALSE);
  g_string_append_printf(o, "</%s>", tag);
  g_free(take);
}

typedef struct { int open; } Filter;
static gboolean filter_record(GString *o, Filter *f, int type, Rd *r) {
  switch (type) {
  case 161: {
    ShRange g;
    f->open = rd_range(r, &g);
    if (f->open) { g_string_append(o, "<autoFilter ref=\""); put_range(o, &g); g_string_append(o, "\">"); }
    return TRUE;
  }
  case 162: if (f->open) g_string_append(o, "</autoFilter>"); f->open = 0; return TRUE;
  }
  if (type < 163 || type > 175) return FALSE;
  if (!f->open) return TRUE;
  switch (type) {
  case 163: {
    guint32 col = rd_32(r);
    int fl = rd_16(r);
    g_string_append_printf(o, "<filterColumn colId=\"%u\"%s%s>", col, fl & 1 ? " hiddenButton=\"1\"" : "", fl & 2 ? " showButton=\"0\"" : "");
    break;
  }
  case 164: g_string_append(o, "</filterColumn>"); break;
  case 165: g_string_append_printf(o, "<filters%s>", rd_32(r) ? " blank=\"1\"" : ""); break;
  case 166: g_string_append(o, "</filters>"); break;
  case 167: { char *v = rd_str(r); g_string_append(o, "<filter"); xb_attr(o, "val", v); g_string_append(o, "/>"); g_free(v); break; }
  case 168: { guint32 id = rd_32(r); g_string_append_printf(o, "<colorFilter dxfId=\"%u\"%s/>", id, rd_32(r) ? "" : " cellColor=\"0\""); break; }
  case 169: { guint32 set = rd_32(r), i = rd_32(r); if (set < G_N_ELEMENTS(icons)) g_string_append_printf(o, "<iconFilter iconSet=\"%s\" iconId=\"%u\"/>", icons[set], i); break; }
  case 170: {
    int fl = rd_8(r);
    double v = rd_f(r), at = rd_f(r);
    g_string_append_printf(o, "<top10%s%s val=\"", fl & 1 ? "" : " top=\"0\"", fl & 2 ? " percent=\"1\"" : "");
    xl_number(o, v);
    if (fl & 4) { g_string_append(o, "\" filterVal=\""); xl_number(o, at); }
    g_string_append(o, "\"/>");
    break;
  }
  case 171: {
    static const char *const t[] = {"null", "aboveAverage", "belowAverage", NULL, NULL, NULL, NULL, NULL, "tomorrow", "today", "yesterday", "nextWeek", "thisWeek", "lastWeek",
      "nextMonth", "thisMonth", "lastMonth", "nextQuarter", "thisQuarter", "lastQuarter", "nextYear", "thisYear", "lastYear", "yearToDate", "Q1", "Q2", "Q3", "Q4",
      "M1", "M2", "M3", "M4", "M5", "M6", "M7", "M8", "M9", "M10", "M11", "M12"};
    guint32 k = rd_32(r);
    rd_8(r);
    double v = rd_f(r), m = rd_f(r);
    if (k >= G_N_ELEMENTS(t) || !t[k]) break;
    g_string_append_printf(o, "<dynamicFilter type=\"%s\"", t[k]);
    if (v != 0) { g_string_append(o, " val=\""); xl_number(o, v); g_string_append_c(o, '"'); }
    if (m != 0) { g_string_append(o, " maxVal=\""); xl_number(o, m); g_string_append_c(o, '"'); }
    g_string_append(o, "/>");
    break;
  }
  case 172: g_string_append_printf(o, "<customFilters%s>", rd_32(r) ? "" : " and=\"1\""); break;
  case 173: g_string_append(o, "</customFilters>"); break;
  case 174: {
    static const char *const op[] = {NULL, "lessThan", "equal", "lessThanOrEqual", "greaterThan", "notEqual", "greaterThanOrEqual"};
    int vt = rd_8(r), sg = rd_8(r);
    Rd u = *r;
    double v = rd_f(r);
    g_string_append(o, "<customFilter");
    if (sg < (int)G_N_ELEMENTS(op) && op[sg] && sg != 2) xb_attr(o, "operator", op[sg]);
    if (vt == 4) { g_string_append(o, " val=\""); xl_number(o, v); g_string_append_c(o, '"'); }
    else if (vt == 8) xb_attr(o, "val", rd_8(&u) ? "TRUE" : "FALSE");
    else { char *t = vt == 6 ? rd_str(r) : g_strdup(""); xb_attr(o, "val", t); g_free(t); }
    g_string_append(o, "/>");
    break;
  }
  case 175: {
    static const char *const g[] = {"year", "month", "day", "hour", "minute", "second"};
    guint v[6];
    for (int i = 0; i < 6; i++) v[i] = i == 2 ? rd_32(r) : rd_16(r);
    rd_16(r); rd_32(r);
    guint32 k = MIN(rd_32(r), 5);
    g_string_append(o, "<dateGroupItem");
    for (guint32 i = 0; i <= k; i++) g_string_append_printf(o, " %s=\"%u\"", g[i], v[i]);
    g_string_append_printf(o, " dateTimeGrouping=\"%s\"/>", g[k]);
    break;
  }
  }
  return TRUE;
}

static void put_valid(Xb *b, GString *o, Rd *r, gboolean future, char **list) {
  static const char *const types[] = {NULL, "whole", "decimal", "list", "date", "time", "textLength", "custom"};
  ShRange at = {0};
  char *sq = NULL, *f[2] = {NULL, NULL};
  if (future) {
    guint32 h = rd_32(r);
    if (h & 1) return;
    if ((h & 2) && rd_32(r)) { rd_32(r); sq = rd_sqref(r, &at); }
    guint32 n = h & 4 ? rd_32(r) : 0;
    for (guint32 i = 0; i < n && i < 2 && !r->bad; i++) {
      rd_32(r);
      guint32 cce = rd_32(r), cb = rd_32(r);
      if (r->bad || cce > (gsize)(r->e - r->p) || cb > (gsize)(r->e - r->p) - cce) { r->bad = TRUE; break; }
      f[i] = xb_formula(b, r->p, cce, r->p + cce, cb, at.r1, at.c1, TRUE);
      r->p += cce + cb;
    }
  }
  guint32 fl = rd_32(r);
  if (!future) sq = rd_sqref(r, &at);
  char *s[4];
  for (int i = 0; i < 4; i++) s[i] = rd_nstr(r);
  if (!future) for (int i = 0; i < 2; i++) f[i] = xb_parsed(b, r, at.r1, at.c1, TRUE);
  if (*list) { g_free(f[0]); f[0] = g_steal_pointer(list); }
  int type = fl & 15, err = (fl >> 4) & 7, op = (fl >> 20) & 15;
  if (sq && type < (int)G_N_ELEMENTS(types)) {
    static const char *const a[] = {"errorTitle", "error", "promptTitle", "prompt"};
    g_string_append(o, "<dataValidation");
    xb_attr(o, "type", types[type]);
    xb_attr(o, "errorStyle", err == 1 ? "warning" : err == 2 ? "information" : NULL);
    if (op && op < (int)G_N_ELEMENTS(operators)) xb_attr(o, "operator", operators[op]);
    if (fl & 0x100) g_string_append(o, " allowBlank=\"1\"");
    if (fl & 0x200) g_string_append(o, " showDropDown=\"1\"");
    if (fl & 0x40000) g_string_append(o, " showInputMessage=\"1\"");
    if (fl & 0x80000) g_string_append(o, " showErrorMessage=\"1\"");
    for (int i = 0; i < 4; i++) if (s[i] && *s[i]) xb_attr(o, a[i], s[i]);
    xb_attr(o, "sqref", sq);
    g_string_append_c(o, '>');
    tag_text(o, "formula1", f[0]);
    tag_text(o, "formula2", f[1]);
    f[0] = f[1] = NULL;
    g_string_append(o, "</dataValidation>");
  }
  for (int i = 0; i < 4; i++) g_free(s[i]);
  g_free(f[0]); g_free(f[1]); g_free(sq);
}

static void put_cfrule(Xb *b, GString *o, Rd *r, const ShRange *at) {
  static const char *const types[] = {"cellIs", "expression", "colorScale", "dataBar", "iconSet", "top10", NULL, "uniqueValues", NULL, "containsBlanks", "notContainsBlanks",
    "containsErrors", "notContainsErrors", NULL, NULL, "timePeriod", "timePeriod", "timePeriod", "timePeriod", "timePeriod", "timePeriod", "timePeriod", "timePeriod",
    "timePeriod", "timePeriod", "aboveAverage", "aboveAverage", "duplicateValues", NULL, "aboveAverage", "aboveAverage"};
  static const char *const texts[][2] = {{"containsText", "containsText"}, {"notContainsText", "notContains"}, {"beginsWith", "beginsWith"}, {"endsWith", "endsWith"}};
  static const char *const periods[] = {"today", "tomorrow", "yesterday", "last7Days", "lastMonth", "nextMonth", "thisWeek", "nextWeek", "lastWeek", "thisMonth"};
  guint32 v[9];
  for (int i = 0; i < 7; i++) v[i] = rd_32(r);
  guint32 tmpl = v[1], dxf = v[2], param = v[4];
  int fl = rd_16(r);
  guint32 cb[3];
  for (int i = 0; i < 3; i++) cb[i] = rd_32(r);
  char *text = rd_nstr(r);
  const char *type = tmpl == 8 && param < 4 ? texts[param][0] : tmpl < G_N_ELEMENTS(types) ? types[tmpl] : NULL;
  g_string_append(o, "<cfRule");
  xb_attr(o, "type", type ? type : "expression");
  if (dxf != G_MAXUINT32) g_string_append_printf(o, " dxfId=\"%u\"", dxf);
  g_string_append_printf(o, " priority=\"%u\"", v[3]);
  if (fl & 2) g_string_append(o, " stopIfTrue=\"1\"");
  if (tmpl == 0 && param >= 1 && param <= 8) xb_attr(o, "operator", operators[param - 1]);
  if (tmpl == 8 && param < 4) { xb_attr(o, "operator", texts[param][1]); xb_attr(o, "text", text); }
  if (tmpl >= 15 && tmpl <= 24) xb_attr(o, "timePeriod", periods[tmpl - 15]);
  if (tmpl == 5) g_string_append_printf(o, " rank=\"%u\"%s%s", param, fl & 16 ? " percent=\"1\"" : "", fl & 8 ? " bottom=\"1\"" : "");
  if (tmpl == 0x1A || tmpl == 0x1E) g_string_append(o, " aboveAverage=\"0\"");
  if (tmpl == 0x1D || tmpl == 0x1E) g_string_append(o, " equalAverage=\"1\"");
  if ((tmpl == 0x19 || tmpl == 0x1A) && param) g_string_append_printf(o, " stdDev=\"%u\"", param);
  g_string_append_c(o, '>');
  for (int i = 0; i < 3; i++) if (cb[i] && !r->bad) tag_text(o, "formula", xb_parsed(b, r, at->r1, at->c1, TRUE));
  g_free(text);
}

static void put_breaks(GString *o, int type, Rd *r) {
  if (type == 392 || type == 394) {
    guint32 n = rd_32(r), man = rd_32(r);
    g_string_append_printf(o, "<%s count=\"%u\" manualBreakCount=\"%u\">", type == 392 ? "rowBreaks" : "colBreaks", n, man);
  } else if (type == 396) {
    guint32 id = rd_32(r), a = rd_32(r), z = rd_32(r), man = rd_32(r);
    g_string_append_printf(o, "<brk id=\"%u\" min=\"%u\" max=\"%u\"%s/>", id, a, z, man ? " man=\"1\"" : "");
  } else g_string_append(o, type == 393 ? "</rowBreaks>" : "</colBreaks>");
}

static void rid_tag(GString *o, const char *tag, Rd *r) {
  char *id = rd_nstr(r);
  if (id) { g_string_append_printf(o, "<%s", tag); xb_attr(o, "r:id", id); g_string_append(o, "/>"); }
  g_free(id);
}

static void conv_sheet(Conv *c, GBytes *part, const char *to, Kind kind) {
  Xb *b = &c->b;
  GString *x[X_N];
  for (int i = 0; i < X_N; i++) x[i] = g_string_new(NULL);
  Sheet s = {.c = c, .o = g_string_new(NULL), .row = -1, .macro = kind == P_MACRO};
  if (s.macro) b->loss |= XB_L_MACRO;
  s.shared = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
  static const char *const panes[] = {"bottomRight", "topRight", "bottomLeft", "topLeft"};
  Filter flt = {0};
  ShRange at = {0};
  gboolean meta = FALSE, done = FALSE, cf = FALSE, rule = FALSE, view = FALSE;
  int brk = X_RBRK, n_merge = 0;
  char *list = NULL;
  GString *hash = g_string_new(NULL);
  Rd f = part_rd(part), r;
  int type;
  const char *root = kind == P_CHARTSHEET ? "chartsheet" : "worksheet";
  put_begin(c, to);
  while (rd_next(&f, &type, &r)) {
    if (s.data) {
      if (type == 0) row_begin(&s, &r);
      else if (type <= 18 || type == 62) { cell_begin(&s, type, &r, meta); meta = FALSE; }
      else if (type == 49) meta = TRUE;
      else if (type == 50) b->loss |= XB_L_OTHER;
      else if (type >= 426 && type <= 428) cell_formula(&s, type, &r);
      else if (type == 146) {
        flush_cell(&s);
        if (s.row >= 0) g_string_append(s.o, "</row>");
        g_string_append(s.o, "</sheetData>");
        s.data = FALSE;
      }
      continue;
    }
    if (filter_record(x[X_FILTER], &flt, type, &r)) continue;
    switch (type) {
    case 145:
      if (done) break;
      done = s.data = TRUE;
      g_string_append_printf(s.o, XML_HEAD "<%s " NS_MAIN ">", root);
      for (int i = X_PR; i <= X_COLS; i++) g_string_append_len(s.o, x[i]->str, x[i]->len);
      g_string_append(s.o, "<sheetData>");
      break;
    case 147: {
      guint32 fl = rd_16(&r) | (guint32)rd_8(&r) << 16;
      GString *t = g_string_new(NULL);
      xb_color(t, "tabColor", &r);
      rd_32(&r); rd_32(&r);
      char *code = rd_nstr(&r);
      g_string_append(x[X_PR], "<sheetPr");
      if (code && *code) xb_attr(x[X_PR], "codeName", code);
      if (fl & 0x10000) g_string_append(x[X_PR], " filterMode=\"1\"");
      g_string_append_c(x[X_PR], '>');
      if (!strstr(t->str, "auto")) g_string_append(x[X_PR], t->str);
      if ((fl & 0xC0) != 0xC0) g_string_append_printf(x[X_PR], "<outlinePr summaryBelow=\"%d\" summaryRight=\"%d\"/>", (fl >> 6) & 1, (fl >> 7) & 1);
      if (fl & 0x100) g_string_append(x[X_PR], "<pageSetUpPr fitToPage=\"1\"/>");
      g_string_append(x[X_PR], "</sheetPr>");
      g_string_free(t, TRUE);
      g_free(code);
      break;
    }
    case 148: {
      ShRange g;
      if (rd_range(&r, &g)) { g_string_append(x[X_DIM], "<dimension ref=\""); put_range(x[X_DIM], &g); g_string_append(x[X_DIM], "\"/>"); }
      break;
    }
    case 133: g_string_append(x[X_VIEWS], "<sheetViews>"); view = TRUE; break;
    case 134: if (view) g_string_append(x[X_VIEWS], "</sheetViews>"); view = FALSE; break;
    case 137: {
      int fl = rd_16(&r);
      guint32 kind_ = rd_32(&r), top = rd_32(&r), left = rd_32(&r);
      rd_32(&r);
      int zoom = rd_16(&r), zn = rd_16(&r), zs = rd_16(&r), zp = rd_16(&r);
      guint32 wb = rd_32(&r);
      GString *o = x[X_VIEWS];
      g_string_append(o, "<sheetView");
      if (fl & 2) g_string_append(o, " showFormulas=\"1\"");
      if (!(fl & 4)) g_string_append(o, " showGridLines=\"0\"");
      if (!(fl & 8)) g_string_append(o, " showRowColHeaders=\"0\"");
      if (!(fl & 16)) g_string_append(o, " showZeros=\"0\"");
      if (fl & 32) g_string_append(o, " rightToLeft=\"1\"");
      if (fl & 64) g_string_append(o, " tabSelected=\"1\"");
      if (!(fl & 256)) g_string_append(o, " showOutlineSymbols=\"0\"");
      if (kind_ == 1 || kind_ == 2) xb_attr(o, "view", kind_ == 1 ? "pageBreakPreview" : "pageLayout");
      if ((top || left) && top < XB_ROWS && left < XB_COLS) { ShRange g = {.r1 = top, .c1 = left, .r2 = top, .c2 = left}; g_string_append(o, " topLeftCell=\""); put_range(o, &g); g_string_append_c(o, '"'); }
      if (zoom >= 10 && zoom <= 400 && zoom != 100) g_string_append_printf(o, " zoomScale=\"%d\"", zoom);
      if (zn >= 10 && zn <= 400) g_string_append_printf(o, " zoomScaleNormal=\"%d\"", zn);
      if (zs >= 10 && zs <= 400) g_string_append_printf(o, " zoomScaleSheetLayoutView=\"%d\"", zs);
      if (zp >= 10 && zp <= 400) g_string_append_printf(o, " zoomScalePageLayoutView=\"%d\"", zp);
      g_string_append_printf(o, " workbookViewId=\"%u\">", wb);
      break;
    }
    case 138: if (view) g_string_append(x[X_VIEWS], "</sheetView>"); break;
    case 151: {
      double xs = rd_f(&r), ys = rd_f(&r);
      guint32 top = rd_32(&r), left = rd_32(&r), act = rd_32(&r);
      int fl = rd_8(&r);
      GString *o = x[X_VIEWS];
      if (!view || r.bad) break;
      g_string_append(o, "<pane");
      if (xs > 0) { g_string_append(o, " xSplit=\""); xl_number(o, xs); g_string_append_c(o, '"'); }
      if (ys > 0) { g_string_append(o, " ySplit=\""); xl_number(o, ys); g_string_append_c(o, '"'); }
      if (top < XB_ROWS && left < XB_COLS) { ShRange g = {.r1 = top, .c1 = left, .r2 = top, .c2 = left}; g_string_append(o, " topLeftCell=\""); put_range(o, &g); g_string_append_c(o, '"'); }
      if (act < 4) xb_attr(o, "activePane", panes[act]);
      if (fl & 1) xb_attr(o, "state", fl & 2 ? "frozen" : "frozenSplit");
      g_string_append(o, "/>");
      break;
    }
    case 152: {
      guint32 pane = rd_32(&r), row = rd_32(&r), col = rd_32(&r);
      rd_32(&r);
      char *sq = rd_sqref(&r, NULL);
      GString *o = x[X_VIEWS];
      if (view && row < XB_ROWS && col < XB_COLS) {
        ShRange g = {.r1 = row, .c1 = col, .r2 = row, .c2 = col};
        g_string_append(o, "<selection");
        if (pane < 3) xb_attr(o, "pane", panes[pane]);
        g_string_append(o, " activeCell=\"");
        put_range(o, &g);
        g_string_append_c(o, '"');
        xb_attr(o, "sqref", sq);
        g_string_append(o, "/>");
      }
      g_free(sq);
      break;
    }
    case 485: {
      guint32 w = rd_32(&r);
      int cch = rd_16(&r), h = rd_16(&r), fl = rd_16(&r), rl = rd_8(&r), cl = rd_8(&r);
      GString *o = x[X_FMT];
      g_string_append_printf(o, "<sheetFormatPr baseColWidth=\"%d\"", cch ? cch : 8);
      if (w != G_MAXUINT32) { g_string_append(o, " defaultColWidth=\""); xl_number(o, w / 256.0); g_string_append_c(o, '"'); }
      g_string_append(o, " defaultRowHeight=\"");
      xl_number(o, h / 20.0);
      g_string_append_c(o, '"');
      if (fl & 1) g_string_append(o, " customHeight=\"1\"");
      if (fl & 2) g_string_append(o, " zeroHeight=\"1\"");
      if (rl) g_string_append_printf(o, " outlineLevelRow=\"%d\"", rl);
      if (cl) g_string_append_printf(o, " outlineLevelCol=\"%d\"", cl);
      g_string_append(o, "/>");
      break;
    }
    case 390: g_string_append(x[X_COLS], "<cols>"); break;
    case 391: g_string_append(x[X_COLS], "</cols>"); break;
    case 60: {
      guint32 a = rd_32(&r), z = rd_32(&r), w = rd_32(&r), st = rd_32(&r);
      int fl = rd_16(&r);
      GString *o = x[X_COLS];
      if (a > z || a >= XB_COLS || r.bad || !o->len) break;
      g_string_append_printf(o, "<col min=\"%u\" max=\"%u\" width=\"", a + 1, MIN(z, XB_COLS - 1) + 1);
      xl_number(o, w / 256.0);
      g_string_append_c(o, '"');
      if (st) g_string_append_printf(o, " style=\"%u\"", st);
      if (fl & 1) g_string_append(o, " hidden=\"1\"");
      if (fl & 2) g_string_append(o, " customWidth=\"1\"");
      if (fl & 4) g_string_append(o, " bestFit=\"1\"");
      if ((fl >> 8) & 7) g_string_append_printf(o, " outlineLevel=\"%d\"", (fl >> 8) & 7);
      if (fl & 0x1000) g_string_append(o, " collapsed=\"1\"");
      g_string_append(o, "/>");
      break;
    }
    case 678: {
      guint32 spin = rd_32(&r);
      for (int i = 0; i < 16; i++) rd_32(&r);
      g_string_truncate(hash, 0);
      put_hash(hash, &r, spin, "");
      break;
    }
    case 535: {
      static const char *const a[] = {"sheet", "objects", "scenarios", "formatCells", "formatColumns", "formatRows", "insertColumns", "insertRows", "insertHyperlinks",
        "deleteColumns", "deleteRows", "selectLockedCells", "sort", "autoFilter", "pivotTables", "selectUnlockedCells"};
      int pw = rd_16(&r);
      GString *o = x[X_PROT];
      g_string_truncate(o, 0);
      g_string_append(o, "<sheetProtection");
      if (pw) g_string_append_printf(o, " password=\"%04X\"", pw);
      g_string_append(o, hash->str);
      for (guint i = 0; i < G_N_ELEMENTS(a); i++) {
        gboolean on = rd_32(&r) != 0;
        if (!r.bad) g_string_append_printf(o, " %s=\"%d\"", a[i], i ? !on : on);
      }
      g_string_append(o, "/>");
      break;
    }
    case 669: {
      int pw = rd_16(&r);
      gboolean all = rd_32(&r) != 0, obj = rd_32(&r) != 0;
      g_string_truncate(x[X_PROT], 0);
      g_string_append(x[X_PROT], "<sheetProtection");
      if (pw) g_string_append_printf(x[X_PROT], " password=\"%04X\"", pw);
      g_string_append_printf(x[X_PROT], "%s content=\"%d\" objects=\"%d\"/>", hash->str, all, obj);
      break;
    }
    case 176: {
      ShRange g;
      if (!rd_range(&r, &g)) break;
      g_string_append(x[X_MERGE], "<mergeCell ref=\"");
      put_range(x[X_MERGE], &g);
      g_string_append(x[X_MERGE], "\"/>");
      n_merge++;
      break;
    }
    case 461: {
      rd_32(&r);
      gboolean pivot = rd_32(&r) != 0;
      at = (ShRange){0};
      char *sq = rd_sqref(&r, &at);
      cf = sq != NULL;
      if (cf) { g_string_append(x[X_CF], "<conditionalFormatting"); if (pivot) g_string_append(x[X_CF], " pivot=\"1\""); xb_attr(x[X_CF], "sqref", sq); g_string_append_c(x[X_CF], '>'); }
      g_free(sq);
      break;
    }
    case 462: if (rule) g_string_append(x[X_CF], "</cfRule>"); if (cf) g_string_append(x[X_CF], "</conditionalFormatting>"); cf = rule = FALSE; break;
    case 463: if (cf) { if (rule) g_string_append(x[X_CF], "</cfRule>"); put_cfrule(b, x[X_CF], &r, &at); rule = TRUE; } break;
    case 464: if (rule) g_string_append(x[X_CF], "</cfRule>"); rule = FALSE; break;
    case 469: if (rule) g_string_append(x[X_CF], "<colorScale>"); break;
    case 470: if (rule) g_string_append(x[X_CF], "</colorScale>"); break;
    case 467: if (rule) { int lo = rd_8(&r), hi = rd_8(&r); g_string_append_printf(x[X_CF], "<dataBar minLength=\"%d\" maxLength=\"%d\"%s>", lo, hi, rd_8(&r) ? "" : " showValue=\"0\""); } break;
    case 468: if (rule) g_string_append(x[X_CF], "</dataBar>"); break;
    case 465: if (rule) {
      guint32 set = rd_32(&r);
      int fl = rd_16(&r);
      g_string_append_printf(x[X_CF], "<iconSet iconSet=\"%s\"%s%s>", set < G_N_ELEMENTS(icons) ? icons[set] : "3TrafficLights1", fl & 2 ? " showValue=\"0\"" : "", fl & 4 ? " reverse=\"1\"" : "");
    } break;
    case 466: if (rule) g_string_append(x[X_CF], "</iconSet>"); break;
    case 471: if (rule) {
      static const char *const t[] = {"num", "num", "min", "max", "percent", "percentile", "num", "formula"};
      guint32 k = rd_32(&r);
      double v = rd_f(&r);
      gboolean save = rd_32(&r), ge = rd_32(&r);
      guint32 cb = rd_32(&r);
      char *fm = cb ? xb_parsed(b, &r, at.r1, at.c1, TRUE) : NULL;
      g_string_append_printf(x[X_CF], "<cfvo type=\"%s\"", k < G_N_ELEMENTS(t) ? t[k] : "num");
      if (fm) xb_attr(x[X_CF], "val", fm);
      else if (k != 2 && k != 3) { g_string_append(x[X_CF], " val=\""); xl_number(x[X_CF], v); g_string_append_c(x[X_CF], '"'); }
      if (save && !ge) g_string_append(x[X_CF], " gte=\"0\"");
      g_string_append(x[X_CF], "/>");
      g_free(fm);
    } break;
    case 564: if (rule) xb_color(x[X_CF], "color", &r); break;
    case 681: g_free(list); list = rd_nstr(&r); break;
    case 64: put_valid(b, x[X_DV], &r, FALSE, &list); break;
    case 1053: put_valid(b, x[X_DV], &r, TRUE, &list); break;
    case 494: {
      ShRange g;
      if (!rd_range(&r, &g)) break;
      char *t[4];
      for (int i = 0; i < 4; i++) t[i] = rd_nstr(&r);
      static const char *const a[] = {"r:id", "location", "tooltip", "display"};
      g_string_append(x[X_LINKS], "<hyperlink ref=\"");
      put_range(x[X_LINKS], &g);
      g_string_append_c(x[X_LINKS], '"');
      for (int i = 0; i < 4; i++) { if (t[i] && *t[i]) xb_attr(x[X_LINKS], a[i], t[i]); g_free(t[i]); }
      g_string_append(x[X_LINKS], "/>");
      break;
    }
    case 477: {
      int fl = rd_16(&r);
      g_string_append_printf(x[X_PRINT], "<printOptions%s%s%s%s/>", fl & 1 ? " horizontalCentered=\"1\"" : "", fl & 2 ? " verticalCentered=\"1\"" : "",
                             fl & 4 ? " headings=\"1\"" : "", fl & 8 ? " gridLines=\"1\"" : "");
      break;
    }
    case 476: {
      static const char *const a[] = {"left", "right", "top", "bottom", "header", "footer"};
      g_string_truncate(x[X_MARGINS], 0);
      g_string_append(x[X_MARGINS], "<pageMargins");
      for (int i = 0; i < 6; i++) { g_string_append_printf(x[X_MARGINS], " %s=\"", a[i]); xl_number(x[X_MARGINS], rd_f(&r)); g_string_append_c(x[X_MARGINS], '"'); }
      g_string_append(x[X_MARGINS], "/>");
      break;
    }
    case 478: {
      guint32 v[8];
      for (int i = 0; i < 8; i++) v[i] = rd_32(&r);
      int fl = rd_16(&r);
      GString *o = x[X_PAGE];
      g_string_truncate(o, 0);
      g_string_append(o, "<pageSetup");
      if (v[0]) g_string_append_printf(o, " paperSize=\"%u\"", v[0]);
      if (v[1] >= 10 && v[1] <= 400 && v[1] != 100) g_string_append_printf(o, " scale=\"%u\"", v[1]);
      if (fl & 0x80) g_string_append_printf(o, " firstPageNumber=\"%d\" useFirstPageNumber=\"1\"", (int)v[5]);
      if (v[6] != 1) g_string_append_printf(o, " fitToWidth=\"%u\"", v[6]);
      if (v[7] != 1) g_string_append_printf(o, " fitToHeight=\"%u\"", v[7]);
      if (fl & 1) g_string_append(o, " pageOrder=\"overThenDown\"");
      if (!(fl & 0x40)) xb_attr(o, "orientation", fl & 2 ? "landscape" : "portrait");
      if (fl & 8) g_string_append(o, " blackAndWhite=\"1\"");
      if (fl & 16) g_string_append(o, " draft=\"1\"");
      if (v[4] > 1 && v[4] <= 32767) g_string_append_printf(o, " copies=\"%u\"", v[4]);
      g_string_append(o, "/>");
      break;
    }
    case 479: {
      static const char *const a[] = {"oddHeader", "oddFooter", "evenHeader", "evenFooter", "firstHeader", "firstFooter"};
      int fl = rd_16(&r);
      GString *o = x[X_HEAD];
      g_string_append_printf(o, "<headerFooter%s%s%s%s>", fl & 1 ? " differentOddEven=\"1\"" : "", fl & 2 ? " differentFirst=\"1\"" : "", fl & 4 ? "" : " scaleWithDoc=\"0\"",
                             fl & 8 ? "" : " alignWithMargins=\"0\"");
      for (int i = 0; i < 6; i++) { char *t = rd_nstr(&r); if (t && *t) tag_text(o, a[i], t); else g_free(t); }
      g_string_append(o, "</headerFooter>");
      break;
    }
    case 392: brk = X_RBRK; put_breaks(x[brk], type, &r); break;
    case 394: brk = X_CBRK; put_breaks(x[brk], type, &r); break;
    case 396: case 393: case 395: if (x[brk]->len) put_breaks(x[brk], type, &r); break;
    case 550: g_string_truncate(x[X_DRAW], 0); rid_tag(x[X_DRAW], "drawing", &r); break;
    case 551: g_string_truncate(x[X_VML], 0); rid_tag(x[X_VML], "legacyDrawing", &r); break;
    case 552: g_string_truncate(x[X_VMLHF], 0); rid_tag(x[X_VMLHF], "legacyDrawingHF", &r); break;
    case 661: rid_tag(x[X_TABLES], "tablePart", &r); break;
    case 307: case 638: case 643: case 1058: case 1135: case 1046: b->loss |= XB_L_OTHER; break;
    }
  }
  if (s.data) { flush_cell(&s); if (s.row >= 0) g_string_append(s.o, "</row>"); g_string_append(s.o, "</sheetData>"); }
  if (!done) {
    g_string_append_printf(s.o, XML_HEAD "<%s " NS_MAIN ">", root);
    if (kind == P_CHARTSHEET) g_string_append_printf(s.o, "%s%s", x[X_PR]->str, x[X_VIEWS]->len ? x[X_VIEWS]->str : "<sheetViews><sheetView workbookViewId=\"0\"/></sheetViews>");
    else g_string_append(s.o, "<sheetData/>");
  }
  if (flt.open) g_string_append(x[X_FILTER], "</autoFilter>");
  if (rule) g_string_append(x[X_CF], "</cfRule>");
  if (cf) g_string_append(x[X_CF], "</conditionalFormatting>");
  for (int i = X_PROT; i < X_N; i++) {
    if (!x[i]->len || (kind == P_CHARTSHEET && i != X_PROT && i != X_MARGINS && i != X_PAGE && i != X_HEAD && i != X_DRAW && i != X_VML && i != X_VMLHF)) continue;
    if (i == X_MERGE) g_string_append_printf(s.o, "<mergeCells count=\"%d\">", n_merge);
    if (i == X_DV) g_string_append(s.o, "<dataValidations>");
    if (i == X_LINKS) g_string_append(s.o, "<hyperlinks>");
    if (i == X_TABLES) g_string_append(s.o, "<tableParts>");
    g_string_append_len(s.o, x[i]->str, x[i]->len);
    if (i == X_MERGE) g_string_append(s.o, "</mergeCells>");
    if (i == X_DV) g_string_append(s.o, "</dataValidations>");
    if (i == X_LINKS) g_string_append(s.o, "</hyperlinks>");
    if (i == X_TABLES) g_string_append(s.o, "</tableParts>");
  }
  g_string_append_printf(s.o, "</%s>", root);
  drain(c, s.o, 0);
  for (int i = 0; i < X_N; i++) g_string_free(x[i], TRUE);
  g_string_free(s.o, TRUE);
  g_hash_table_destroy(s.shared);
  g_string_free(hash, TRUE);
  g_free(list);
  g_free(s.cell.f);
}

static void conv_sst(Conv *c, GBytes *part, const char *to) {
  Rd f = part_rd(part), r;
  int type;
  GString *o = g_string_new(XML_HEAD "<sst " NS_MAIN ">");
  put_begin(c, to);
  while (rd_next(&f, &type, &r)) if (type == 19) {
    g_string_append(o, "<si>");
    xb_rich(&c->b, o, &r);
    g_string_append(o, "</si>");
    drain(c, o, 1 << 16);
  }
  g_string_append(o, "</sst>");
  drain(c, o, 0);
  g_string_free(o, TRUE);
}

static void conv_notes(Conv *c, GBytes *part, const char *to) {
  Rd f = part_rd(part), r;
  int type;
  GString *who = g_string_new(NULL), *o = g_string_new(NULL);
  while (rd_next(&f, &type, &r)) {
    if (type == 632) tag_text(who, "author", rd_str(&r));
    else if (type == 635) {
      guint32 a = rd_32(&r);
      ShRange g = {0};
      rd_range(&r, &g);
      g.r2 = g.r1; g.c2 = g.c1;
      g_string_append(o, "<comment ref=\"");
      put_range(o, &g);
      g_string_append_printf(o, "\" authorId=\"%u\">", a);
    } else if (type == 637) { g_string_append(o, "<text>"); xb_rich(&c->b, o, &r); g_string_append(o, "</text>"); }
    else if (type == 636) g_string_append(o, "</comment>");
  }
  char *t = g_strdup_printf(XML_HEAD "<comments " NS_MAIN "><authors>%s</authors><commentList>%s</commentList></comments>", who->str, o->str);
  put_part(c, to, t, strlen(t));
  g_free(t);
  g_string_free(who, TRUE); g_string_free(o, TRUE);
}

static void dxf_attr(GString *o, const char *name, guint32 id) { if (id != G_MAXUINT32) g_string_append_printf(o, " %s=\"%u\"", name, id); }

static void conv_table(Conv *c, GBytes *part, const char *to) {
  static const char *const totals[] = {NULL, "average", "count", "countNums", "max", "min", "sum", "stdDev", "var", "custom"};
  Rd f = part_rd(part), r;
  int type, n = 0;
  GString *o = g_string_new(XML_HEAD "<table " NS_MAIN), *cols = g_string_new(NULL), *flt = g_string_new(NULL), *style = g_string_new(NULL);
  ShRange at = {0};
  Filter fs = {0};
  gboolean open = FALSE, seen = FALSE;
  while (rd_next(&f, &type, &r)) {
    if (filter_record(flt, &fs, type, &r)) continue;
    switch (type) {
    case 343: {
      if (seen) break;
      seen = TRUE;
      rd_range(&r, &at);
      guint32 v[12];
      for (int i = 0; i < 12; i++) v[i] = rd_32(&r);
      char *name = rd_nstr(&r), *shown = rd_nstr(&r), *note = rd_nstr(&r);
      g_string_append_printf(o, " id=\"%u\"", v[1]);
      xb_attr(o, "name", name ? name : shown);
      xb_attr(o, "displayName", shown ? shown : name);
      if (note && *note) xb_attr(o, "comment", note);
      g_string_append(o, " ref=\"");
      put_range(o, &at);
      g_string_append_c(o, '"');
      if (!v[2]) g_string_append(o, " headerRowCount=\"0\"");
      if (v[3]) g_string_append(o, " totalsRowCount=\"1\""); else if (!(v[4] & 1)) g_string_append(o, " totalsRowShown=\"0\"");
      static const char *const d[] = {"headerRowDxfId", "dataDxfId", "totalsRowDxfId", "tableBorderDxfId", "headerRowBorderDxfId", "totalsRowBorderDxfId"};
      for (int i = 0; i < 6; i++) dxf_attr(o, d[i], v[5 + i]);
      g_string_append_c(o, '>');
      g_free(name); g_free(shown); g_free(note);
      break;
    }
    case 347: {
      guint32 id = rd_32(&r), fn = rd_32(&r), dh = rd_32(&r), dd = rd_32(&r), dt = rd_32(&r);
      rd_32(&r);
      char *name = rd_nstr(&r), *cap = rd_nstr(&r), *tot = rd_nstr(&r);
      if (open) g_string_append(cols, "</tableColumn>");
      open = TRUE;
      n++;
      g_string_append_printf(cols, "<tableColumn id=\"%u\"", id);
      xb_attr(cols, "name", cap && *cap ? cap : name ? name : "");
      if (fn < G_N_ELEMENTS(totals)) xb_attr(cols, "totalsRowFunction", totals[fn]);
      if (tot && *tot) xb_attr(cols, "totalsRowLabel", tot);
      dxf_attr(cols, "headerRowDxfId", dh);
      dxf_attr(cols, "dataDxfId", dd);
      dxf_attr(cols, "totalsRowDxfId", dt);
      g_string_append_c(cols, '>');
      g_free(name); g_free(cap); g_free(tot);
      break;
    }
    case 348: if (open) g_string_append(cols, "</tableColumn>"); open = FALSE; break;
    case 351: case 352: {
      int arr = rd_8(&r) & 2;
      char *t = open ? xb_parsed(&c->b, &r, at.r1 + 1, at.c1 + MAX(n - 1, 0), TRUE) : NULL;
      const char *tag = type == 351 ? "calculatedColumnFormula" : "totalsRowFormula";
      if (t) { g_string_append_printf(cols, "<%s%s>", tag, arr ? " array=\"1\"" : ""); xb_text(cols, t, FALSE); g_string_append_printf(cols, "</%s>", tag); }
      g_free(t);
      break;
    }
    case 513: {
      int fl = rd_16(&r);
      char *name = rd_nstr(&r);
      g_string_append(style, "<tableStyleInfo");
      if (name && *name) xb_attr(style, "name", name);
      g_string_append_printf(style, " showFirstColumn=\"%d\" showLastColumn=\"%d\" showRowStripes=\"%d\" showColumnStripes=\"%d\"/>", fl & 1, (fl >> 1) & 1, (fl >> 2) & 1, (fl >> 3) & 1);
      g_free(name);
      break;
    }
    }
  }
  if (!seen) g_string_append_c(o, '>');
  if (open) g_string_append(cols, "</tableColumn>");
  if (fs.open) g_string_append(flt, "</autoFilter>");
  g_string_append_printf(o, "%s<tableColumns count=\"%d\">%s</tableColumns>%s</table>", flt->str, n, cols->str, style->str);
  put_part(c, to, o->str, o->len);
  g_string_free(o, TRUE); g_string_free(cols, TRUE); g_string_free(flt, TRUE); g_string_free(style, TRUE);
}

static void conv_ext(Conv *c, GBytes *part, const char *to) {
  Rd f = part_rd(part), r;
  int type;
  GString *sheets = g_string_new(NULL), *names = g_string_new(NULL), *data = g_string_new(NULL);
  GPtrArray *tabs = g_ptr_array_new_with_free_func(g_free);
  char *id = NULL, *name = NULL;
  gboolean row = FALSE, open = FALSE;
  guint32 at = 0;
  while (rd_next(&f, &type, &r)) switch (type) {
    case 360: if (rd_16(&r) == 0) { g_free(id); id = rd_nstr(&r); } break;
    case 359:
      for (guint32 n = rd_32(&r); n && !r.bad; n--) {
        char *t = rd_str(&r);
        if (r.bad) { g_free(t); break; }
        g_ptr_array_add(tabs, t);
        g_string_append(sheets, "<sheetName");
        xb_attr(sheets, "val", t);
        g_string_append(sheets, "/>");
      }
      break;
    case 577: g_free(name); name = rd_str(&r); break;
    case 585: if (name) {
      guint32 cb = rd_32(&r);
      int ptg = cb ? rd_8(&r) : 0;
      g_string_append(names, "<definedName");
      xb_attr(names, "name", name);
      if (ptg == 0x3A || ptg == 0x3B) {
        int s1 = rd_16(&r), s2 = rd_16(&r), r1 = rd_16(&r), r2 = ptg == 0x3B ? rd_16(&r) : r1, c1 = rd_16(&r), c2 = ptg == 0x3B ? rd_16(&r) : c1;
        if (!r.bad && s1 == s2 && s1 < (int)tabs->len) {
          char a[8], z[8], **q = g_strsplit(tabs->pdata[s1], "'", -1), *safe = g_strjoinv("''", q);
          sh_col_name(c1 & 0xFF, a);
          sh_col_name(c2 & 0xFF, z);
          char *ref = ptg == 0x3A ? g_strdup_printf("='%s'!$%s$%d", safe, a, r1 + 1) : g_strdup_printf("='%s'!$%s$%d:$%s$%d", safe, a, r1 + 1, z, r2 + 1);
          xb_attr(names, "refersTo", ref);
          g_free(ref); g_free(safe); g_strfreev(q);
        }
      }
      g_string_append(names, "/>");
    } break;
    case 363: { guint32 tab = rd_32(&r); open = !r.bad; if (open) g_string_append_printf(data, "<sheetData sheetId=\"%u\"%s>", tab, rd_8(&r) & 1 ? " refreshError=\"1\"" : ""); break; }
    case 364: if (row) g_string_append(data, "</row>"); if (open) g_string_append(data, "</sheetData>"); row = open = FALSE; break;
    case 366: if (row) g_string_append(data, "</row>"); at = rd_32(&r); row = open && at < XB_ROWS; if (row) g_string_append_printf(data, "<row r=\"%u\">", at + 1); break;
    case 367: case 368: case 369: case 370: case 371: {
      guint32 col = rd_32(&r);
      if (!row || col >= XB_COLS || type == 367) break;
      char ref[8];
      sh_col_name(col, ref);
      g_string_append_printf(data, "<cell r=\"%s%u\"%s><v>", ref, at + 1, type == 369 ? " t=\"b\"" : type == 370 ? " t=\"e\"" : type == 371 ? " t=\"str\"" : "");
      if (type == 368) xl_number(data, rd_f(&r));
      else if (type == 369) g_string_append_c(data, rd_8(&r) ? '1' : '0');
      else if (type == 370) g_string_append(data, xls_error_text(rd_8(&r)));
      else { char *t = rd_str(&r); xb_text(data, t, FALSE); g_free(t); }
      g_string_append(data, "</v></cell>");
      break;
    }
  }
  if (row) g_string_append(data, "</row>");
  if (open) g_string_append(data, "</sheetData>");
  GString *o = g_string_new(XML_HEAD "<externalLink " NS_MAIN ">");
  if (id) {
    g_string_append(o, "<externalBook");
    xb_attr(o, "r:id", id);
    g_string_append_c(o, '>');
    if (sheets->len) g_string_append_printf(o, "<sheetNames>%s</sheetNames>", sheets->str);
    if (names->len) g_string_append_printf(o, "<definedNames>%s</definedNames>", names->str);
    if (data->len) { g_string_append(o, "<sheetDataSet>"); g_string_append_len(o, data->str, data->len); g_string_append(o, "</sheetDataSet>"); }
    g_string_append(o, "</externalBook>");
  }
  g_string_append(o, "</externalLink>");
  put_part(c, to, o->str, o->len);
  g_string_free(o, TRUE); g_string_free(sheets, TRUE); g_string_free(names, TRUE); g_string_free(data, TRUE);
  g_ptr_array_unref(tabs);
  g_free(id); g_free(name);
}

static void conv_meta(Conv *c, const char *to) {
  static const char xml[] = XML_HEAD "<metadata xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:xda=\"http://schemas.microsoft.com/office/spreadsheetml/2017/dynamicarray\">"
    "<metadataTypes count=\"1\"><metadataType name=\"XLDAPR\" minSupportedVersion=\"120000\" copy=\"1\" pasteAll=\"1\" pasteValues=\"1\" merge=\"1\" splitFirst=\"1\" rowColShift=\"1\" clearFormats=\"1\" clearComments=\"1\" assign=\"1\" coerce=\"1\" cellMeta=\"1\"/></metadataTypes>"
    "<futureMetadata name=\"XLDAPR\" count=\"1\"><bk><extLst><ext uri=\"{bdbb8cdc-fa1e-496e-a857-3c3f30c029c3}\"><xda:dynamicArrayProperties fDynamic=\"1\" fCollapsed=\"0\"/></ext></extLst></bk></futureMetadata>"
    "<cellMetadata count=\"1\"><bk><rc t=\"1\" v=\"0\"/></bk></cellMetadata></metadata>",
    none[] = XML_HEAD "<metadata xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"/>";
  if (c->b.dyn) put_part(c, to, xml, sizeof xml - 1); else put_part(c, to, none, sizeof none - 1);
}

static void read_types(Conv *c) {
  GBytes *b = od_zip_get(c->b.zip, "[Content_Types].xml");
  xmlDocPtr doc = b ? od_xml_parse(b) : NULL;
  OD_XML_FOREACH(n, doc ? xmlDocGetRootElement(doc) : NULL) {
    char *t = od_xml_attr(n, "ContentType"), *p = od_xml_attr(n, "PartName"), *e = od_xml_attr(n, "Extension");
    if (t && p && od_xml_is(n, "Override")) g_hash_table_replace(c->old_types, g_strdup(p), g_strdup(t));
    if (t && e && od_xml_is(n, "Default") && g_ascii_strcasecmp(e, "bin") && g_ascii_strcasecmp(e, "xml") && g_ascii_strcasecmp(e, "rels")) {
      g_string_append(c->defaults, "<Default");
      xb_attr(c->defaults, "Extension", e);
      xb_attr(c->defaults, "ContentType", t);
      g_string_append(c->defaults, "/>");
    }
    g_free(t); g_free(p); g_free(e);
  }
  if (doc) xmlFreeDoc(doc);
  if (b) g_bytes_unref(b);
}

static int job_order(gconstpointer a, gconstpointer b, gpointer u) {
  static const int at[] = {[P_COPY] = 5, [P_BOOK] = 0, [P_SHEET] = 3, [P_CHARTSHEET] = 3, [P_MACRO] = 3, [P_STYLES] = 1, [P_SST] = 2, [P_NOTES] = 4, [P_TABLE] = 4, [P_EXT] = 4, [P_META] = 4};
  return at[((const Job *)a)->kind] - at[((const Job *)b)->kind];
}

static ssize_t to_fd(struct archive *a, void *u, const void *p, size_t n) { return write(((Conv *)u)->fd, p, n); }

static int convert(const char *path, guint *loss, GError **error) {
  OdZip *zip = od_zip_open(path, error);
  if (!zip) return -1;
  Rels root;
  xl_rels_load(zip, "", &root);
  const char *book = g_hash_table_lookup(root.by_type, "officeDocument");
  if (!book || !g_str_has_suffix(book, ".bin") || !od_zip_has(zip, book)) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Это не таблица Excel или файл повреждён"));
    xl_rels_free(&root);
    od_zip_free(zip);
    return -1;
  }
  Conv c = {.b = {.zip = zip, .work = (gint64)1 << 31}, .fd = od_mem_new("od-xlsb")};
  Xb *b = &c.b;
  b->sheets = g_ptr_array_new_with_free_func(sheet_free);
  b->sups = g_ptr_array_new_with_free_func(sup_free);
  b->xti = g_array_new(FALSE, FALSE, sizeof(XbXti));
  b->names = g_ptr_array_new_with_free_func(g_free);
  b->fonts = g_ptr_array_new_with_free_func(g_free);
  b->tables = g_hash_table_new_full(NULL, NULL, NULL, table_free);
  c.done = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  c.old_types = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  c.types = g_string_new(NULL);
  c.defaults = g_string_new(NULL);
  g_queue_init(&c.todo);
  c.w = archive_write_new();
  archive_write_set_format_zip(c.w);
  archive_write_set_options(c.w, "compression-level=1");
  archive_write_set_bytes_in_last_block(c.w, 1);
  c.failed = c.fd < 0 || archive_write_open(c.w, &c, NULL, to_fd, NULL) != ARCHIVE_OK;
  read_types(&c);
  write_rels(&c, "", "");
  Job *j;
  while (!c.failed && (j = g_queue_pop_head(&c.todo))) {
    GBytes *part = od_zip_get(zip, j->from);
    switch (j->kind) {
    case P_COPY: { gsize n; const char *p = g_bytes_get_data(part, &n); put_part(&c, j->to, p, n); break; }
    case P_BOOK: conv_book(&c, part, j->from, j->to); break;
    case P_STYLES: { GBytes *x = xb_styles(b, part); gsize n; const char *p = g_bytes_get_data(x, &n); put_part(&c, j->to, p, n); g_bytes_unref(x); break; }
    case P_SST: conv_sst(&c, part, j->to); break;
    case P_NOTES: conv_notes(&c, part, j->to); break;
    case P_TABLE: conv_table(&c, part, j->to); break;
    case P_EXT: conv_ext(&c, part, j->to); break;
    case P_META: conv_meta(&c, j->to); break;
    default: conv_sheet(&c, part, j->to, j->kind);
    }
    g_bytes_unref(part);
    write_rels(&c, j->from, j->to);
    g_queue_sort(&c.todo, job_order, NULL);
    g_free(j->from); g_free(j->to); g_free(j);
  }
  while ((j = g_queue_pop_head(&c.todo))) { g_free(j->from); g_free(j->to); g_free(j); }
  char *t = g_strdup_printf(XML_HEAD "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                            "<Default Extension=\"xml\" ContentType=\"application/xml\"/>%s%s</Types>", c.defaults->str, c.types->str);
  put_part(&c, "[Content_Types].xml", t, strlen(t));
  g_free(t);
  if (archive_write_close(c.w) != ARCHIVE_OK) c.failed = TRUE;
  archive_write_free(c.w);
  *loss = b->loss;
  if (c.failed) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Не хватает памяти, чтобы открыть книгу"));
    od_mem_close(c.fd);
    c.fd = -1;
  }
  g_ptr_array_unref(b->sheets); g_ptr_array_unref(b->sups); g_array_free(b->xti, TRUE); g_ptr_array_unref(b->names); g_ptr_array_unref(b->fonts);
  g_hash_table_destroy(b->tables); g_hash_table_destroy(c.done); g_hash_table_destroy(c.old_types);
  g_string_free(c.types, TRUE); g_string_free(c.defaults, TRUE);
  xl_rels_free(&root);
  od_zip_free(zip);
  return c.fd;
}

ShBook *sh_xlsb_load(const char *path, char **note, GError **error) {
  guint loss = 0;
  int fd = convert(path, &loss, error);
  if (fd < 0) return NULL;
  char *mem = od_mem_path(fd);
  ShBook *book = sh_xlsx_load(mem, error);
  od_mem_close(fd);
  g_free(mem);
  *note = NULL;
  if (!book || !loss) return book;
  static const struct { guint bit; const char *text; } what[] = {
    {XB_L_VBA, N_("макросы")}, {XB_L_MACRO, N_("листы макросов (останутся значения)")}, {XB_L_PIVOT, N_("сводные таблицы (останутся значения)")},
    {XB_L_FORMULA, N_("часть формул (останутся значения)")}, {XB_L_OTHER, N_("спарклайны, срезы, элементы управления и подключения к данным")},
  };
  GString *s = g_string_new(NULL);
  for (guint i = 0, n = 0; i < G_N_ELEMENTS(what); i++) if (loss & what[i].bit) g_string_append_printf(s, "%s%s", n++ ? ", " : "", _(what[i].text));
  *note = g_strdup_printf(_("В файл .xlsx не попадут: %s. Исходная книга .xlsb останется как есть."), s->str);
  g_string_free(s, TRUE);
  return book;
}

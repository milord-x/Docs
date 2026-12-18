#include "ods_out.h"
#include "newchart.h"
#include "formula.h"
#include <libxml/xmlreader.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define NS_TEXT  "urn:oasis:names:tc:opendocument:xmlns:text:1.0"
#define XML_DECL "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"

static const char *const ns_list[][2] = {
  {"office", NS_OFFICE}, {"table", NS_TABLE}, {"text", NS_TEXT}, {"calcext", NS_CALCEXT},
  {"style", "urn:oasis:names:tc:opendocument:xmlns:style:1.0"},
  {"draw", "urn:oasis:names:tc:opendocument:xmlns:drawing:1.0"},
  {"fo", "urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0"},
  {"svg", "urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0"},
  {"number", "urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0"},
  {"xlink", "http://www.w3.org/1999/xlink"}, {"dc", "http://purl.org/dc/elements/1.1/"},
  {"of", "urn:oasis:names:tc:opendocument:xmlns:of:1.2"},
};

typedef struct { gsize a, b; gboolean external; } Span;
typedef struct {
  GBytes *xml;
  gsize root_a, root_b;
  GArray *tables;
} Content;

static const char *tag_end(const char *p, const char *e) {
  char q = 0;
  for (; p < e; p++) {
    if (q) { if (*p == q) q = 0; }
    else if (*p == '"' || *p == '\'') q = *p;
    else if (*p == '>') return p + 1;
  }
  return NULL;
}

static gboolean starts(const char *p, const char *e, const char *s) {
  gsize n = strlen(s);
  return (gsize)(e - p) >= n && !memcmp(p, s, n);
}

static gboolean scan(Content *c) {
  gsize n;
  const char *d = g_bytes_get_data(c->xml, &n), *p = d, *e = d + n;
  int depth = 0, at = 0;
  gsize start = 0;
  gboolean open = FALSE;
  c->root_b = 0;
  g_array_set_size(c->tables, 0);
  while (p < e && (p = memchr(p, '<', e - p))) {
    if (starts(p, e, "<!--")) { p = g_strstr_len(p, e - p, "-->"); if (!p) return FALSE; p += 3; continue; }
    if (starts(p, e, "<![CDATA[")) { p = g_strstr_len(p, e - p, "]]>"); if (!p) return FALSE; p += 3; continue; }
    if (starts(p, e, "<?")) { p = g_strstr_len(p, e - p, "?>"); if (!p) return FALSE; p += 2; continue; }
    if (starts(p, e, "<!")) return FALSE;
    const char *z = tag_end(p, e);
    if (!z) return FALSE;
    if (p[1] == '/') {
      depth--;
      if (open && depth == at) {
        Span s = {start, z - d, FALSE};
        const char *nm = g_strstr_len(d + s.a, tag_end(d + s.a, e) - (d + s.a), "table:name=");
        s.external = nm && (starts(nm + 11, z, "\"'") || starts(nm + 11, z, "\"&apos;")) && g_strstr_len(nm, tag_end(d + s.a, e) - nm, "#");
        g_array_append_val(c->tables, s);
        open = FALSE;
      }
      if (at && depth < at) at = 0;
    } else {
      gboolean empty = z[-2] == '/';
      if (!c->root_b) { c->root_a = p - d; c->root_b = z - d; }
      if (at && depth == at && !open && starts(p, e, "<table:table") && strchr(" \t\r\n/>", p[12])) {
        start = p - d;
        if (empty) { Span s = {start, z - d, FALSE}; g_array_append_val(c->tables, s); }
        else open = TRUE;
      }
      if (!empty) {
        depth++;
        if (!at && depth == 3 && starts(p, e, "<office:spreadsheet") && strchr(" \t\r\n>", p[19])) at = depth;
      }
    }
    p = z;
  }
  return depth == 0 && c->root_b > 0;
}

static void rename_ns(xmlNodePtr n, int *made) {
  for (xmlNsPtr s = n->nsDef; s; s = s->next) {
    const char *want = NULL;
    gboolean taken = FALSE;
    for (guint i = 0; i < G_N_ELEMENTS(ns_list); i++) {
      if (s->href && !strcmp((const char *)s->href, ns_list[i][1])) want = ns_list[i][0];
      if (s->prefix && !strcmp((const char *)s->prefix, ns_list[i][0])) taken = TRUE;
    }
    if (want ? !g_strcmp0((const char *)s->prefix, want) : !taken) continue;
    char *t = want ? g_strdup(want) : g_strdup_printf("ns%d", ++*made);
    if (s->prefix) xmlFree((xmlChar *)s->prefix);
    s->prefix = xmlStrdup(BAD_CAST t);
    g_free(t);
  }
  for (xmlNodePtr c = n->children; c; c = c->next) if (c->type == XML_ELEMENT_NODE) rename_ns(c, made);
}

static GBytes *dump_doc(xmlNodePtr root) {
  GString *o = g_string_new(XML_DECL);
  ods_dump(o, root, NULL, NULL);
  return g_string_free_to_bytes(o);
}

static gboolean check_ns(const char *tag, gsize len, GString *add) {
  char *t = g_strndup(tag, len);
  gsize n = strlen(t);
  GString *s = g_string_new_len(t, n - (t[n - 2] == '/' ? 2 : 1));
  g_string_append(s, "/>");
  GBytes *b = g_string_free_to_bytes(s);
  xmlDocPtr doc = od_xml_parse(b);
  g_bytes_unref(b);
  g_free(t);
  if (!doc) return FALSE;
  gboolean ok = TRUE;
  for (guint i = 0; i < G_N_ELEMENTS(ns_list); i++) {
    gboolean have = FALSE;
    for (xmlNsPtr d = xmlDocGetRootElement(doc)->nsDef; d; d = d->next) {
      gboolean p = !g_strcmp0((const char *)d->prefix, ns_list[i][0]), u = !g_strcmp0((const char *)d->href, ns_list[i][1]);
      if (p && u) have = TRUE;
      else if ((p || u) && strcmp(ns_list[i][0], "of")) ok = FALSE;
      else if (p) have = TRUE;
    }
    if (!have) g_string_append_printf(add, " xmlns:%s=\"%s\"", ns_list[i][0], ns_list[i][1]);
  }
  xmlFreeDoc(doc);
  return ok;
}

static gboolean content_open(Content *c, GBytes *xml) {
  c->xml = g_bytes_ref(xml);
  c->tables = g_array_new(FALSE, FALSE, sizeof(Span));
  for (int pass = 0; pass < 2; pass++) {
    gsize n;
    const char *d = g_bytes_get_data(c->xml, &n);
    const char *decl = g_strstr_len(d, MIN(n, (gsize)200), "encoding=");
    gboolean utf8 = g_utf8_validate(d, n, NULL) && (!decl || !g_ascii_strncasecmp(decl + 10, "utf-8", 5));
    if (utf8 && scan(c)) {
      GString *add = g_string_new(NULL);
      gboolean ok = check_ns(d + c->root_a, c->root_b - c->root_a, add);
      if (ok && !add->len) { g_string_free(add, TRUE); return TRUE; }
      if (ok) {
        GString *o = g_string_sized_new(n + add->len);
        g_string_append_len(o, d, c->root_b - 1);
        g_string_append_len(o, add->str, add->len);
        g_string_append_len(o, d + c->root_b - 1, n - c->root_b + 1);
        g_string_free(add, TRUE);
        g_bytes_unref(c->xml);
        c->xml = g_string_free_to_bytes(o);
        return scan(c);
      }
      g_string_free(add, TRUE);
    }
    xmlDocPtr doc = pass ? NULL : od_xml_parse(c->xml);
    if (!doc) return FALSE;
    int made = 0;
    rename_ns(xmlDocGetRootElement(doc), &made);
    g_bytes_unref(c->xml);
    c->xml = dump_doc(xmlDocGetRootElement(doc));
    xmlFreeDoc(doc);
  }
  return FALSE;
}

static void content_close(Content *c) {
  g_clear_pointer(&c->xml, g_bytes_unref);
  if (c->tables) g_array_free(c->tables, TRUE);
}

static int shift_at(int i, int at, int n) { return i < at ? i : n > 0 ? i + n : i < at - n ? -1 : i + n; }

static GHashTable *shift_keys(GHashTable *t, gboolean rows, int at, int n, gboolean ranges) {
  GHashTable *nt = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, t);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    int r = (int)(*(guint64 *)k >> 16), c = (int)(*(guint64 *)k & 0xFFFF);
    if (rows) r = shift_at(r, at, n); else c = shift_at(c, at, n);
    gboolean keep = r >= 0 && c >= 0 && r < SH_MAX_ROWS && c < SH_MAX_COLS && (!ranges || sh_range_shift(v, rows, at, n));
    g_hash_table_iter_steal(&it);
    if (keep) { *(guint64 *)k = sh_key(r, c); g_hash_table_replace(nt, k, v); }
    else { g_free(k); g_free(v); }
  }
  g_hash_table_destroy(t);
  return nt;
}

static void shift_book(ShBook *b, ShSheet *sh, gboolean rows, int at, int n) {
  for (guint i = 0; i < b->sheets->len; i++) {
    ShSheet *s = b->sheets->pdata[i];
    GHashTableIter it;
    gpointer v;
    g_hash_table_iter_init(&it, s->formulas);
    while (g_hash_table_iter_next(&it, NULL, &v)) {
      char *f = sh_formula_adjust(v, sh->name, s == sh, rows, at, n);
      if (f) g_hash_table_iter_replace(&it, f);
    }
    sh_extras_shift(s->x, sh->name, s == sh, rows, at, n);
  }
  sh_names_shift(b->names, sh->name, rows, at, n);
  sh->formulas = shift_keys(sh->formulas, rows, at, n, FALSE);
  sh->arrays = shift_keys(sh->arrays, rows, at, n, TRUE);
  GArray *a = rows ? sh->rows : sh->cols;
  int len = a->len, max = rows ? SH_MAX_ROWS : SH_MAX_COLS;
  if (at < len) {
    if (n > 0) {
      gpointer blank = g_malloc0_n(n, g_array_get_element_size(a));
      g_array_insert_vals(a, at, blank, n);
      g_free(blank);
      if (rows) for (int i = max; i < (int)a->len; i++) g_free(g_array_index(a, ShRow, i).cells);
      if ((int)a->len > max) g_array_set_size(a, max);
    } else {
      int cnt = MIN(-n, len - at);
      if (rows) for (int i = 0; i < cnt; i++) g_free(g_array_index(a, ShRow, at + i).cells);
      g_array_remove_range(a, at, cnt);
    }
  }
  if (!rows)
    for (guint r = 0; r < sh->rows->len; r++) {
      ShRow *row = &g_array_index(sh->rows, ShRow, r);
      guint w = 0;
      for (guint i = 0; i < row->n; i++) {
        ShCell c = row->cells[i];
        int k = shift_at(c.col, at, n);
        if (k < 0 || k >= SH_MAX_COLS) continue;
        c.col = k;
        row->cells[w++] = c;
      }
      row->n = w;
    }
}

typedef struct { int at, count, old;  } Seg;

static void seg_cut(GArray *a, int at) {
  for (guint i = 0; i < a->len; i++) {
    Seg *s = &g_array_index(a, Seg, i);
    if (at <= s->at || at >= s->at + s->count) continue;
    int d = at - s->at;
    Seg t = {at, s->count - d, s->old < 0 ? -1 : s->old + d};
    s->count = d;
    g_array_insert_val(a, i + 1, t);
    return;
  }
}

static GArray *seg_map(ShBook *b, const ShSheet *sh, gboolean rows) {
  int max = rows ? SH_MAX_ROWS : SH_MAX_COLS;
  GArray *a = g_array_new(FALSE, FALSE, sizeof(Seg));
  Seg all = {0, max, 0};
  g_array_append_val(a, all);
  for (guint i = 0; i < b->ops->len; i++) {
    const ShShift *op = &g_array_index(b->ops, ShShift, i);
    if (op->sheet != sh || !op->rows != !rows || !op->n || op->at < 0 || op->at >= max) continue;
    seg_cut(a, op->at);
    if (op->n < 0) seg_cut(a, MIN(op->at - op->n, max));
    guint k = 0;
    while (k < a->len && g_array_index(a, Seg, k).at < op->at) k++;
    if (op->n > 0) {
      Seg ins = {op->at, MIN(op->n, max - op->at), -1};
      g_array_insert_val(a, k, ins);
    } else while (k < a->len && g_array_index(a, Seg, k).at < op->at - op->n) g_array_remove_index(a, k);
    int at = 0;
    for (guint j = 0; j < a->len; j++) {
      Seg *s = &g_array_index(a, Seg, j);
      s->at = at;
      if (at + s->count > max) s->count = max - at;
      at += s->count;
      if (s->count <= 0) { g_array_set_size(a, j); break; }
    }
  }
  return a;
}

static gboolean str0(const char *a, const char *b) { return !g_strcmp0(a && *a ? a : NULL, b && *b ? b : NULL); }

static gboolean rich_equal(const ShRich *a, const ShRich *b) {
  if (!a || !b) return a == b;
  if (a->n != b->n) return FALSE;
  for (guint i = 0; i < a->n; i++) {
    const ShRun *p = &a->runs[i], *q = &b->runs[i];
    if (p->start != q->start || p->len != q->len || p->plain != q->plain) return FALSE;
    if (!p->plain && (p->bold != q->bold || p->italic != q->italic || p->underline != q->underline || p->strike != q->strike ||
                      p->script != q->script || p->size != q->size || p->color != q->color || !str0(p->font, q->font))) return FALSE;
  }
  return TRUE;
}

static gboolean value_equal(ShBook *ba, const ShCell *a, ShBook *bb, const ShCell *b) {
  ShType ta = a ? a->type : SH_EMPTY, tb = b ? b->type : SH_EMPTY;
  if (ta != tb) return FALSE;
  if (ta == SH_EMPTY) return TRUE;
  if (ta == SH_NUM || ta == SH_BOOL) return a->v.num == b->v.num;
  return !strcmp(a->v.str, b->v.str) && (ta != SH_STR || rich_equal(sh_rich(ba, a->v.str), sh_rich(bb, b->v.str)));
}

static gboolean ranges_equal(const GArray *a, const GArray *b) {
  return a->len == b->len && !memcmp(a->data, b->data, a->len * sizeof(ShRange));
}

static gboolean cond_equal(const ShCond *a, const ShCond *b) {
  if (a->type != b->type || !ranges_equal(a->ranges, b->ranges) || a->stop != b->stop || !str0(a->f[0], b->f[0]) || !str0(a->f[1], b->f[1]) ||
      !str0(a->text, b->text) || (a->type == SH_CF_CELL_IS && a->op != b->op) || a->rank != b->rank || a->percent != b->percent || a->bottom != b->bottom ||
      a->below != b->below || a->equal != b->equal || a->stddev != b->stddev || a->n_cfvo != b->n_cfvo || !str0(a->icons, b->icons) ||
      a->reverse != b->reverse || a->hide_value != b->hide_value || a->bar_solid != b->bar_solid || a->bar_axis_mid != b->bar_axis_mid ||
      a->bar_no_axis != b->bar_no_axis || a->bar_min_len != b->bar_min_len || a->bar_max_len != b->bar_max_len || memcmp(a->colors, b->colors, sizeof a->colors))
    return FALSE;
  for (int i = 0; i < a->n_cfvo; i++) if (a->cfvo[i].type != b->cfvo[i].type || !str0(a->cfvo[i].val, b->cfvo[i].val)) return FALSE;
  const ShDxf *p = &a->dxf, *q = &b->dxf;
  return p->mask == q->mask && p->color == q->color && p->fill == q->fill && p->bold == q->bold && p->italic == q->italic && p->underline == q->underline &&
         p->strike == q->strike && !memcmp(p->border, q->border, 4) && !memcmp(p->bcolor, q->bcolor, sizeof p->bcolor) && str0(p->numfmt, q->numfmt);
}

static gboolean valid_equal(const ShValid *a, const ShValid *b) {
  return a->type == b->type && a->op == b->op && ranges_equal(a->ranges, b->ranges) && str0(a->f[0], b->f[0]) && str0(a->f[1], b->f[1]) &&
         !a->allow_blank == !b->allow_blank && !a->no_dropdown == !b->no_dropdown && a->error_style == b->error_style && !a->show_error == !b->show_error &&
         !a->show_prompt == !b->show_prompt && str0(a->error, b->error) && str0(a->error_title, b->error_title) && str0(a->prompt, b->prompt) &&
         str0(a->prompt_title, b->prompt_title);
}

static gboolean valid_msgs_equal(const ShValid *a, const ShValid *b) {
  return a->error_style == b->error_style && !a->show_error == !b->show_error && !a->show_prompt == !b->show_prompt && str0(a->error, b->error) &&
         str0(a->error_title, b->error_title) && str0(a->prompt, b->prompt) && str0(a->prompt_title, b->prompt_title);
}

static gboolean set_equal(GHashTable *a, GHashTable *b) {
  if (!a || !b) return a == b;
  if (g_hash_table_size(a) != g_hash_table_size(b)) return FALSE;
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init(&it, a);
  while (g_hash_table_iter_next(&it, &k, NULL)) if (!g_hash_table_contains(b, k)) return FALSE;
  return TRUE;
}

static gboolean filter_equal(const ShFilter *a, const ShFilter *b) {
  if (!a || !b) return a == b;
  if (memcmp(&a->range, &b->range, sizeof a->range) || a->cols->len != b->cols->len) return FALSE;
  for (guint i = 0; i < a->cols->len; i++) {
    const ShFilterCol *p = a->cols->pdata[i], *q = b->cols->pdata[i];
    if (p->col != q->col || p->blanks != q->blanks || p->n_custom != q->n_custom || p->and_ != q->and_ || !set_equal(p->values, q->values)) return FALSE;
    for (int k = 0; k < p->n_custom; k++) if (p->op[k] != q->op[k] || !str0(p->val[k], q->val[k])) return FALSE;
  }
  return TRUE;
}

static gboolean same_px(double a, double b) { return fabs(a - b) < 0.05; }

static gboolean object_equal(const ShObject *a, const ShObject *b) {
  return a->kind == b->kind && a->anchor == b->anchor && a->r1 == b->r1 && a->c1 == b->c1 && a->r2 == b->r2 && a->c2 == b->c2 && same_px(a->dx1, b->dx1) &&
         same_px(a->dy1, b->dy1) && same_px(a->dx2, b->dx2) && same_px(a->dy2, b->dy2) && same_px(a->w, b->w) && same_px(a->h, b->h);
}

static gboolean row_equal(const ShRow *a, const ShRow *b) {
  static const ShRow none;
  if (!a) a = &none;
  if (!b) b = &none;
  return a->height == b->height && !a->custom == !b->custom && !a->hidden == !b->hidden && !a->filtered == !b->filtered && a->style == b->style;
}

static gboolean col_equal(const ShCol *a, const ShCol *b) {
  static const ShCol none;
  if (!a) a = &none;
  if (!b) b = &none;
  return a->width == b->width && !a->hidden == !b->hidden && a->style == b->style;
}

static const ShCol *col_of(ShSheet *sh, int c) { return c < (int)sh->cols->len ? &g_array_index(sh->cols, ShCol, c) : NULL; }

static gboolean values_same(ShBook *a, ShSheet *p, ShBook *b, ShSheet *q) {
  guint n = MAX(p->rows->len, q->rows->len);
  for (guint r = 0; r < n; r++) {
    static const ShRow none;
    const ShRow *x = r < p->rows->len ? &g_array_index(p->rows, ShRow, r) : &none, *y = r < q->rows->len ? &g_array_index(q->rows, ShRow, r) : &none;
    guint i = 0, k = 0;
    while (i < x->n || k < y->n) {
      const ShCell *c = i < x->n ? &x->cells[i] : NULL, *d = k < y->n ? &y->cells[k] : NULL;
      if (c && d && c->col != d->col) { if (c->col < d->col) d = NULL; else c = NULL; }
      if (!value_equal(a, c, b, d)) return FALSE;
      i += c != NULL;
      k += d != NULL;
    }
  }
  return TRUE;
}

typedef struct Grp { struct Grp *parent; const char *elem; char *attrs; int depth; } Grp;

typedef struct {
  Out *x;
  ShSheet *sh, *old;
  OdsSheetKeep *sk;
  GArray *rows, *cols;
  GPtrArray *grps;
  const char **col_name;
  gint64 *col_id;
  GHashTable *notes, *old_notes, *links, *old_links;
  GHashTable *shapes;
  GHashTable *col_shapes;
  gboolean regen_valid;
  const char **valid_name;
  GArray *row_breaks;
  GPtrArray *merges;
  guint merge_next;
  GArray *active;
  int lim;
  GString *cell, *last_cell, *line;
  gboolean cell_cov, last_cov;
  int last_count;
  GString *row_attrs, *last_attrs, *last_line;
  int row_count;
  Grp *row_grp, *open_grp;
  int col_used;
} Tab;

static Grp *grp_new(Tab *t, Grp *parent, const char *elem, char *attrs) {
  Grp *g = g_new0(Grp, 1);
  g->parent = parent; g->elem = elem; g->attrs = attrs;
  g->depth = parent ? parent->depth + 1 : 1;
  g_ptr_array_add(t->grps, g);
  return g;
}

static void grp_free(gpointer p) { g_free(((Grp *)p)->attrs); g_free(p); }

static Grp *grp_common(Grp *a, Grp *b) {
  while (a != b) {
    int da = a ? a->depth : 0, db = b ? b->depth : 0;
    if (da >= db) a = a ? a->parent : NULL;
    if (db >= da) b = b ? b->parent : NULL;
  }
  return a;
}

static int grp_level(const Grp *g) {
  int n = 0;
  for (; g; g = g->parent) n += g_str_has_suffix(g->elem, "-group");
  return n;
}

static void grp_open(GString *o, Grp *g, Grp *until) {
  if (g == until) return;
  grp_open(o, g->parent, until);
  g_string_append_printf(o, "<table:%s%s>", g->elem, g->attrs ? g->attrs : "");
}

static void grp_switch(GString *o, Grp **cur, Grp *to) {
  Grp *c = grp_common(*cur, to);
  for (Grp *g = *cur; g != c; g = g->parent) g_string_append_printf(o, "</table:%s>", g->elem);
  grp_open(o, to, c);
  *cur = to;
}

static const char *grp_elem(const char *ln) {
  static const char *const n[] = {"table-row-group", "table-header-rows", "table-rows", "table-column-group", "table-header-columns", "table-columns"};
  for (guint i = 0; i < G_N_ELEMENTS(n); i++) if (!strcmp(ln, n[i])) return n[i];
  return NULL;
}

static char *reader_attrs(xmlTextReaderPtr rd) {
  GString *o = g_string_new(NULL);
  if (xmlTextReaderMoveToFirstAttribute(rd) == 1) {
    do {
      if (xmlTextReaderIsNamespaceDecl(rd)) continue;
      g_string_append_printf(o, " %s=\"", (const char *)xmlTextReaderConstName(rd));
      ods_esc(o, (const char *)xmlTextReaderConstValue(rd));
      g_string_append_c(o, '"');
    } while (xmlTextReaderMoveToNextAttribute(rd) == 1);
    xmlTextReaderMoveToElement(rd);
  }
  return g_string_free(o, FALSE);
}

static Grp **grp_levels(Tab *t, gboolean rows, int n, int h1, int h2) {
  Grp **res = g_new0(Grp *, n + 1), *cur = NULL;
  int prev = 0;
  for (int i = 0; i < n; i++) {
    const ShRow *r = rows ? sh_row(t->sh, i) : NULL;
    const ShCol *c = rows ? NULL : col_of(t->sh, i);
    int lv = (rows ? (r ? r->outline : 0) : c ? c->outline : 0) & 7;
    while (prev > lv) { cur = cur->parent; prev--; }
    while (prev < lv) {
      gboolean shown = FALSE;
      for (int k = i; k < n && !shown; k++) {
        const ShRow *r2 = rows ? sh_row(t->sh, k) : NULL;
        const ShCol *c2 = rows ? NULL : col_of(t->sh, k);
        if (((rows ? (r2 ? r2->outline : 0) : c2 ? c2->outline : 0) & 7) <= prev) break;
        shown = !(rows ? r2 && r2->hidden : c2 && c2->hidden);
      }
      cur = grp_new(t, cur, rows ? "table-row-group" : "table-column-group", shown ? NULL : g_strdup(" table:display=\"false\""));
      prev++;
    }
    res[i] = cur;
  }
  if (h1 >= 0) {
    Grp *in = NULL, *made = NULL;
    for (int i = h1; i <= h2 && i < n; i++) {
      if (!made || in != res[i]) { in = res[i]; made = grp_new(t, in, rows ? "table-header-rows" : "table-header-columns", NULL); }
      res[i] = made;
    }
  }
  return res;
}

static void cell_flush(Tab *t) {
  if (!t->last_count) return;
  const char *e = t->last_cov ? "covered-table-cell" : "table-cell";
  g_string_append_printf(t->line, "<table:%s", e);
  if (t->last_count > 1) g_string_append_printf(t->line, " table:number-columns-repeated=\"%d\"", t->last_count);
  const char *kids = t->last_cell->str + strlen(t->last_cell->str) + 1;
  g_string_append(t->line, t->last_cell->str);
  if (kids < t->last_cell->str + t->last_cell->len && *kids) g_string_append_printf(t->line, ">%s</table:%s>", kids, e);
  else g_string_append(t->line, "/>");
  t->last_count = 0;
}

static void cell_push(Tab *t, int count) {
  if (count <= 0) return;
  if (t->last_count && t->cell_cov == t->last_cov && t->cell->len == t->last_cell->len && !memcmp(t->cell->str, t->last_cell->str, t->cell->len) &&
      !strstr(t->cell->str, "-spanned=\"")) {
    t->last_count += count;
    return;
  }
  cell_flush(t);
  GString *s = t->last_cell; t->last_cell = t->cell; t->cell = s;
  t->last_cov = t->cell_cov;
  t->last_count = count;
}

static void put_attr(GString *o, const char *name, const char *v) {
  if (!v) return;
  g_string_append_printf(o, " %s=\"", name);
  ods_esc(o, v);
  g_string_append_c(o, '"');
}

static gboolean is_one_of(const char *s, const char *const *l, guint n) {
  for (guint i = 0; i < n; i++) if (!strcmp(s, l[i])) return TRUE;
  return FALSE;
}

static gboolean is_drawing(xmlNodePtr n) {
  return n->ns && (strstr((const char *)n->ns->href, ":drawing:") || strstr((const char *)n->ns->href, ":dr3d:"));
}

static void copy_attr(Tab *t, GString *o, xmlNodePtr n, xmlAttrPtr a) {
  xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
  char *out = NULL;
  OdsAttrHook h = out_hook(t->x);
  if (!h || h(n, a, v ? (const char *)v : "", &out, t->x)) {
    if (a->ns && a->ns->prefix) g_string_append_printf(o, " %s:%s=\"", (const char *)a->ns->prefix, (const char *)a->name);
    else g_string_append_printf(o, " %s=\"", (const char *)a->name);
    ods_esc(o, out ? out : (const char *)v);
    g_string_append_c(o, '"');
  }
  g_free(out);
  xmlFree(v);
}

static const ShRange *merge_at(Tab *t, int r, int c) {
  for (guint i = 0; i < t->active->len; i++) {
    const ShRange *m = g_array_index(t->active, ShRange *, i);
    if (c >= m->c1 && c <= m->c2 && r >= m->r1 && r <= m->r2) return m;
  }
  return NULL;
}

static const char *valid_at(Tab *t, int r, int c) {
  GPtrArray *v = t->sh->x->valids;
  for (guint i = 0; i < v->len; i++) if (sh_ranges_contain(((ShValid *)v->pdata[i])->ranges, r, c)) return t->valid_name[i];
  return NULL;
}

static gboolean link_equal(ShBook *b, const ShLink *a, const ShLink *c) {
  return a == c || (a && c && str0(a->url, c->url) && str0(a->location, c->location));
}

static void cell_build(Tab *t, xmlNodePtr node, int r, int c, gboolean look, gint64 row_id) {
  static const char *const value_attrs[] = {"value-type", "value", "date-value", "time-value", "boolean-value", "string-value", "currency"};
  static const char *const own[] = {"style-name", "content-validation-name", "number-columns-repeated", "number-columns-spanned", "number-rows-spanned",
                                    "number-matrix-columns-spanned", "number-matrix-rows-spanned", "formula"};
  Out *x = t->x;
  GString *o = t->cell;
  guint64 key = sh_key(r, c);
  const ShCell *cur = look ? sh_cell(t->sh, r, c) : NULL, *old = look && t->old ? sh_cell(t->old, r, c) : NULL;
  const ShRange *m = merge_at(t, r, c);
  g_string_truncate(o, 0);
  t->cell_cov = m && (m->r1 != r || m->c1 != c);
  gboolean vsame = value_equal(x->book, cur, x->old, old);
  const char *fc = cur && (cur->flags & SH_CELL_FORMULA) ? sh_formula(t->sh, r, c) : NULL;
  const char *fo = old && (old->flags & SH_CELL_FORMULA) ? sh_formula(t->old, r, c) : NULL;
  gboolean fsame = str0(fc, fo), ssame = (cur && old && cur->style == old->style) || (!cur && !old);
  if (ssame && cur && !vsame && node) {
    const char *vt = ods_attr(node, "value-type");
    if (vt && strcmp(vt, "float") && strcmp(vt, "string")) ssame = FALSE;
  }
  const ShNote *nc = look ? g_hash_table_lookup(t->notes, &key) : NULL, *no = look ? g_hash_table_lookup(t->old_notes, &key) : NULL;
  const ShLink *lc = look ? g_hash_table_lookup(t->links, &key) : NULL, *lo = look ? g_hash_table_lookup(t->old_links, &key) : NULL;
  const char *style = node ? ods_attr(node, "style-name") : NULL;

  if (!node || !ssame) {
    guint32 want = cur ? cur->style : row_id > 0 ? (guint32)row_id : t->col_id[c] > 0 ? (guint32)t->col_id[c] : 0;
    gint64 inherited = row_id ? row_id : t->col_id[c];
    if (!node && !cur) style = NULL;
    else if (want == inherited && (!old || !node || !style)) style = NULL;
    else style = out_cell_style(x, want, style ? style : node && !row_id ? t->col_name[c] : NULL);
  }
  put_attr(o, "table:style-name", style);
  const char *vn = node ? ods_attr(node, "content-validation-name") : NULL;
  if (t->regen_valid) {
    gboolean known = FALSE;
    for (guint i = 0; vn && t->sk && i < t->sk->valid_names->len; i++) known |= !strcmp(t->sk->valid_names->pdata[i], vn);
    const char *nv = valid_at(t, r, c);
    if (nv || known) vn = nv;
  }
  put_attr(o, "table:content-validation-name", vn);

  gboolean keep_value = node && vsame && fsame;
  if (node)
    for (xmlAttrPtr a = node->properties; a; a = a->next) {
      const char *k = (const char *)a->name;
      if (is_one_of(k, own, G_N_ELEMENTS(own))) { if (strcmp(k, "formula") || !fsame) continue; }
      else if (!keep_value && is_one_of(k, value_attrs, G_N_ELEMENTS(value_attrs))) continue;
      copy_attr(t, o, node, a);
    }
  if (fc && !(node && fsame)) {
    char *f = ods_formula_out(x->book, t->sh, r, fc);
    if (f) { g_string_append(o, " table:formula=\"of:="); ods_esc(o, f); g_string_append_c(o, '"'); }
    g_free(f);
  } else if (!fc && cur && cur->type == SH_ERR && !keep_value) {
    g_string_append(o, " table:formula=\"of:=");
    ods_esc(o, cur->v.str);
    g_string_append_c(o, '"');
  }
  const ShRange *ar = fc ? sh_array_ref(t->sh, r, c) : NULL;
  if (ar && ar->r1 == r && ar->c1 == c)
    g_string_append_printf(o, " table:number-matrix-columns-spanned=\"%d\" table:number-matrix-rows-spanned=\"%d\"", ar->c2 - c + 1, ar->r2 - r + 1);
  if (m && !t->cell_cov)
    g_string_append_printf(o, " table:number-columns-spanned=\"%d\" table:number-rows-spanned=\"%d\"", m->c2 - c + 1, m->r2 - r + 1);
  if (!keep_value) out_value_attrs(x, o, cur, fc != NULL);

  g_string_append_c(o, 0);
  gsize kids = o->len;
  OdsAttrHook hook = out_hook(x);
  if (node && !x->moved) OD_XML_FOREACH(k, node) if (od_xml_is(k, "cell-range-source")) ods_dump(o, k, hook, x);
  gboolean nsame = nc == no || (nc && no && str0(nc->text, no->text) && str0(nc->author, no->author));
  if (node && nsame) { OD_XML_FOREACH(k, node) if (od_xml_is(k, "annotation")) ods_dump(o, k, hook, x); }
  else if (nc) out_note(x, o, nc);
  if (node) OD_XML_FOREACH(k, node) if (od_xml_is(k, "detective")) ods_dump(o, k, hook, x);
  gboolean lsame = link_equal(x->book, lc, lo), number = cur && cur->type != SH_STR;
  if (node && vsame && lsame && (ssame || !number)) {
    for (xmlNodePtr k = node->children; k; k = k->next)
      if (k->type == XML_ELEMENT_NODE && !od_xml_is(k, "cell-range-source") && !od_xml_is(k, "annotation") && !od_xml_is(k, "detective") && !is_drawing(k))
        ods_dump(o, k, hook, x);
  } else if (cur && cur->type != SH_EMPTY) {
    char *href = lc ? out_href(x->book, lc) : NULL;
    if (cur->type == SH_STR) out_text(x, o, cur->v.str, sh_rich(x->book, cur->v.str), href);
    else {
      char *d = cur->type == SH_ERR ? g_strdup(cur->v.str) : sh_cell_display(x->book, cur, NULL);
      out_text(x, o, d, NULL, href);
      g_free(d);
    }
    g_free(href);
  }
  GString *sp = look ? g_hash_table_lookup(t->shapes, &key) : NULL;
  if (sp) g_string_append_len(o, sp->str, sp->len);
  if (o->len == kids) g_string_truncate(o, kids - 1);
}

typedef struct { int at, count; xmlNodePtr node; } Piece;

static int int_cmp(gconstpointer a, gconstpointer b) { return *(const int *)a - *(const int *)b; }

static void add_int(GArray *a, int v) { g_array_append_val(a, v); }

static void row_cells(Tab *t, GArray *pieces, int r, GArray *hot, gint64 row_id) {
  g_string_truncate(t->line, 0);
  t->last_count = 0;
  for (guint i = t->active->len; i > 0; i--) if (g_array_index(t->active, ShRange *, i - 1)->r2 < r) g_array_remove_index_fast(t->active, i - 1);
  for (; t->merge_next < t->merges->len && ((ShRange *)t->merges->pdata[t->merge_next])->r1 <= r; t->merge_next++)
    if (((ShRange *)t->merges->pdata[t->merge_next])->r2 >= r) g_array_append_val(t->active, t->merges->pdata[t->merge_next]);
  g_array_set_size(hot, 0);
  const ShRow *a = sh_row(t->sh, r), *b = t->old ? sh_row(t->old, r) : NULL;
  for (guint i = 0; a && i < a->n; i++) add_int(hot, a->cells[i].col);
  for (guint i = 0; b && i < b->n; i++) add_int(hot, b->cells[i].col);
  GArray *sc = g_hash_table_lookup(t->col_shapes, GINT_TO_POINTER(r + 1));
  if (sc) g_array_append_vals(hot, sc->data, sc->len);
  for (guint i = 0; i < t->active->len; i++) {
    const ShRange *m = g_array_index(t->active, ShRange *, i);
    for (int c = m->c1; c <= m->c2; c++) add_int(hot, c);
  }
  GArray *cuts = NULL;
  if (t->regen_valid) {
    cuts = g_array_new(FALSE, FALSE, sizeof(int));
    for (guint i = 0; i < t->sh->x->valids->len; i++) {
      const GArray *rg = ((ShValid *)t->sh->x->valids->pdata[i])->ranges;
      for (guint k = 0; k < rg->len; k++) {
        const ShRange *g = &g_array_index(rg, ShRange, k);
        if (r < g->r1 || r > g->r2) continue;
        add_int(cuts, g->c1);
        add_int(cuts, g->c2 + 1);
      }
    }
    g_array_sort(cuts, int_cmp);
  }
  g_array_sort(hot, int_cmp);
  int c = 0;
  guint h = 0, cu = 0;
  for (guint p = 0; p <= pieces->len; p++) {
    Piece pc = {c, SH_MAX_COLS - c, NULL};
    gboolean tail = p == pieces->len;
    if (!tail) pc = g_array_index(pieces, Piece, p);
    int end = pc.at + pc.count;
    while (c < end) {
      while (h < hot->len && g_array_index(hot, int, h) < c) h++;
      int next = h < hot->len ? g_array_index(hot, int, h) : SH_MAX_COLS;
      if (next == c) {
        cell_build(t, pc.node, r, c, TRUE, row_id);
        cell_push(t, 1);
        c++;
        continue;
      }
      int stop = MIN(end, next);
      while (cuts && cu < cuts->len && g_array_index(cuts, int, cu) <= c) cu++;
      if (cuts && cu < cuts->len) stop = MIN(stop, g_array_index(cuts, int, cu));
      else if (tail && next == SH_MAX_COLS) break;
      cell_build(t, pc.node, r, c, FALSE, row_id);
      cell_push(t, stop - c);
      c = stop;
    }
  }
  if (cuts) g_array_free(cuts, TRUE);
  cell_flush(t);
  if (!t->line->len) g_string_append(t->line, "<table:table-cell/>");
}

static void row_flush(Tab *t, GString *o) {
  if (!t->row_count) return;
  grp_switch(o, &t->open_grp, t->row_grp);
  g_string_append(o, "<table:table-row");
  if (t->row_count > 1) g_string_append_printf(o, " table:number-rows-repeated=\"%d\"", t->row_count);
  g_string_append_printf(o, "%s>", t->last_attrs->str);
  g_string_append_len(o, t->last_line->str, t->last_line->len);
  g_string_append(o, "</table:table-row>");
  t->row_count = 0;
}

static void row_push(Tab *t, GString *o, Grp *g, int count) {
  if (t->row_count && g == t->row_grp && g_string_equal(t->row_attrs, t->last_attrs) && g_string_equal(t->line, t->last_line) &&
      !strstr(t->line->str, "-spanned=\"")) {
    t->row_count += count;
    return;
  }
  row_flush(t, o);
  GString *s = t->last_attrs; t->last_attrs = t->row_attrs; t->row_attrs = s;
  s = t->last_line; t->last_line = t->line; t->line = s;
  t->row_grp = g;
  t->row_count = count;
}

static const char *visibility(gboolean hidden, gboolean filtered) { return filtered ? "filter" : hidden ? "collapse" : NULL; }

static gint64 row_attributes(Tab *t, xmlNodePtr node, int r) {
  static const char *const own[] = {"number-rows-repeated", "style-name", "visibility", "default-cell-style-name"};
  GString *o = t->row_attrs;
  const ShRow *cur = r < t->lim ? sh_row(t->sh, r) : NULL, *old = r < t->lim && t->old ? sh_row(t->old, r) : NULL;
  const char *style = node ? ods_attr(node, "style-name") : NULL, *vis = node ? ods_attr(node, "visibility") : NULL;
  const char *def = node ? ods_attr(node, "default-cell-style-name") : NULL;
  gint64 id = 0;
  gboolean same = node && row_equal(cur, old);
  g_string_truncate(o, 0);
  if (!same) {
    static const ShRow none;
    if (!cur) cur = &none;
    if (!node || !old || cur->height != old->height || !cur->custom != !old->custom) {
      float h = cur->height > 0 ? cur->height : cur->auto_h > 0 ? cur->auto_h : t->sh->def_row_h;
      style = out_len_style(t->x, TRUE, style, h, !cur->custom);
    }
    vis = visibility(cur->hidden, cur->filtered);
    if (!node || !old || cur->style != old->style) def = cur->style ? out_cell_style(t->x, cur->style, def) : NULL;
  }
  put_attr(o, "table:style-name", style);
  put_attr(o, "table:visibility", vis);
  put_attr(o, "table:default-cell-style-name", def);
  if (def && *def) {
    guint32 sid;
    gboolean maps;
    if (cur && !same) id = cur->style;
    else id = t->x->keep && ods_keep_style(t->x->keep, def, &sid, &maps) ? (gint64)sid : -1;
    if (!id) id = -1;
  }
  if (node) for (xmlAttrPtr a = node->properties; a; a = a->next) if (!is_one_of((const char *)a->name, own, G_N_ELEMENTS(own))) copy_attr(t, o, node, a);
  return id;
}

typedef struct { xmlTextReaderPtr rd; xmlNodePtr node; int start, count; Grp *grp; gboolean eof; } Src;

static gboolean in_table_ns(xmlTextReaderPtr rd) { return !g_strcmp0((const char *)xmlTextReaderConstNamespaceUri(rd), NS_TABLE); }

static int attr_int(xmlNodePtr n, const char *name, int def) {
  const char *v = ods_attr(n, name);
  return v ? atoi(v) : def;
}

static void src_next(Tab *t, Src *s) {
  if (s->eof) return;
  int next = s->start + s->count, ret = 1;
  if (s->node) ret = xmlTextReaderNext(s->rd);
  s->node = NULL;
  while (ret == 1) {
    int type = xmlTextReaderNodeType(s->rd);
    const char *ln = (const char *)xmlTextReaderConstLocalName(s->rd), *g;
    if (type == XML_READER_TYPE_ELEMENT) {
      if (in_table_ns(s->rd) && !strcmp(ln, "table-row")) {
        s->node = xmlTextReaderExpand(s->rd);
        if (!s->node || next >= SH_MAX_ROWS) { s->node = NULL; ret = xmlTextReaderNext(s->rd); continue; }
        s->start = next;
        s->count = CLAMP(attr_int(s->node, "number-rows-repeated", 1), 1, SH_MAX_ROWS - next);
        return;
      }
      if (in_table_ns(s->rd) && (g = grp_elem(ln))) {
        if (!xmlTextReaderIsEmptyElement(s->rd)) s->grp = grp_new(t, s->grp, g, reader_attrs(s->rd));
      } else if (strcmp(ln, "soft-page-break")) break;
    } else if (type == XML_READER_TYPE_END_ELEMENT) {
      if (in_table_ns(s->rd) && grp_elem(ln)) { if (s->grp) s->grp = s->grp->parent; }
      else if (!strcmp(ln, "table")) break;
    }
    ret = xmlTextReaderRead(s->rd);
  }
  s->eof = TRUE;
  s->start = next;
  s->count = 0;
}

static void get_pieces(Tab *t, xmlNodePtr row, GArray *out) {
  g_array_set_size(out, 0);
  if (!row) return;
  GArray *src = g_array_new(FALSE, FALSE, sizeof(Piece));
  int c = 0;
  OD_XML_FOREACH(n, row) {
    if (!od_xml_is(n, "table-cell") && !od_xml_is(n, "covered-table-cell")) continue;
    if (c >= SH_MAX_COLS) break;
    Piece p = {c, CLAMP(attr_int(n, "number-columns-repeated", 1), 1, SH_MAX_COLS - c), n};
    g_array_append_val(src, p);
    c += p.count;
  }
  for (guint i = 0, k = 0; i < t->cols->len; i++) {
    const Seg *s = &g_array_index(t->cols, Seg, i);
    if (s->old < 0) {
      Piece p = {s->at, s->count, NULL};
      g_array_append_val(out, p);
      continue;
    }
    int a = s->old, z = s->old + s->count;
    while (k < src->len && g_array_index(src, Piece, k).at + g_array_index(src, Piece, k).count <= a) k++;
    for (guint j = k; j < src->len && g_array_index(src, Piece, j).at < z; j++) {
      Piece q = g_array_index(src, Piece, j);
      int lo = MAX(q.at, a), hi = MIN(q.at + q.count, z);
      Piece p = {lo - a + s->at, hi - lo, q.node};
      g_array_append_val(out, p);
    }
  }
  g_array_free(src, TRUE);
  int at = 0;
  for (guint i = 0; i < out->len; i++) {
    Piece p = g_array_index(out, Piece, i);
    if (p.at > at) { Piece gap = {at, p.at - at, NULL}; g_array_insert_val(out, i, gap); i++; }
    at = p.at + p.count;
  }
  while (out->len && !g_array_index(out, Piece, out->len - 1).node) g_array_set_size(out, out->len - 1);
}

static int next_break(Tab *t, int r) {
  for (guint i = 0; i < t->row_breaks->len; i++) if (g_array_index(t->row_breaks, int, i) > r) return g_array_index(t->row_breaks, int, i);
  return SH_MAX_ROWS;
}

static void write_rows(Tab *t, GString *o, Src *src, Grp **fresh) {
  GArray *pieces = g_array_new(FALSE, FALSE, sizeof(Piece)), *hot = g_array_new(FALSE, FALSE, sizeof(int));
  int have = -1;
  Grp *prev = NULL;
  int need = t->lim;
  for (guint i = 0; i < t->row_breaks->len; i++) if (t->regen_valid) need = MAX(need, g_array_index(t->row_breaks, int, i));
  need = MIN(need, SH_MAX_ROWS);
  if (src) src_next(t, src);
  int done = 0;
  for (guint i = 0; i < t->rows->len; i++) {
    Seg s = g_array_index(t->rows, Seg, i);
    int r = s.at, end = s.at + s.count;
    while (r < end) {
      xmlNodePtr node = NULL;
      int n = end - r;
      Grp *g = prev;
      if (s.old >= 0 && src) {
        int orow = s.old + r - s.at;
        while (!src->eof && src->start + src->count <= orow) src_next(t, src);
        if (!src->eof) { node = src->node; n = MIN(n, src->start + src->count - orow); g = src->grp; }
      } else if (s.old < 0 && src) {
        guint k = i + 1;
        while (k < t->rows->len && g_array_index(t->rows, Seg, k).old < 0) k++;
        int orow = k < t->rows->len ? g_array_index(t->rows, Seg, k).old : -1;
        while (orow >= 0 && !src->eof && src->start + src->count <= orow) src_next(t, src);
        Grp *nx = src->eof || orow < 0 ? NULL : src->grp;
        const ShRow *mr = sh_row(t->sh, r);
        int lv = mr ? mr->outline & 7 : 0;
        g = grp_common(prev, nx);
        if (grp_level(g) != lv) g = grp_level(nx) == lv ? nx : grp_level(prev) == lv ? prev : g;
      }
      if (!node && (!src || src->eof)) {
        if (r >= need) goto out;
        if (s.old >= 0) g = NULL;
        n = MIN(n, need - r);
      }
      if (!node || src->start != have) { get_pieces(t, node, pieces); have = node ? src->start : -1; }
      for (int z = r + n; r < z;) {
        int cnt = r < t->lim ? 1 : MIN(z, next_break(t, r)) - r;
        gint64 id = row_attributes(t, node, r);
        row_cells(t, pieces, r, hot, id);
        Grp *gg = fresh ? r < t->lim ? fresh[r] : NULL : g;
        row_push(t, o, gg, cnt);
        prev = gg;
        r += cnt;
      }
      done = r;
    }
  }
out:
  if (!t->x->old && done < SH_MAX_ROWS) {
    g_string_assign(t->line, "<table:table-cell/>");
    row_attributes(t, NULL, SH_MAX_ROWS - 1);
    row_push(t, o, NULL, SH_MAX_ROWS - done);
    done = SH_MAX_ROWS;
  }
  if (!done) g_string_append(o, "<table:table-row><table:table-cell/></table:table-row>");
  row_flush(t, o);
  grp_switch(o, &t->open_grp, NULL);
  g_array_free(pieces, TRUE);
  g_array_free(hot, TRUE);
}

typedef struct { char *style, *vis, *def, *rest; Grp *grp; int count; } OCol;

static void ocol_clear(gpointer p) { OCol *c = p; g_free(c->style); g_free(c->vis); g_free(c->def); g_free(c->rest); }

static void write_columns(Tab *t, GString *o, GArray *ocols, Grp **fresh, int nfresh) {
  int rows, used;
  sh_sheet_used(t->sh, &rows, &used);
  used = MAX(used, t->col_used);
  for (guint i = 0; i < t->sh->merges->len; i++) used = MAX(used, g_array_index(t->sh->merges, ShRange, i).c2 + 1);
  used = CLAMP(MAX(used, (int)t->sh->cols->len), 1, SH_MAX_COLS);
  Grp *open = NULL, *last_grp = NULL, *prev = NULL;
  GString *cur = g_string_new(NULL), *last = g_string_new(NULL);
  int count = 0;
  #define FLUSH() do { if (count) { \
      grp_switch(o, &open, last_grp); \
      g_string_append(o, "<table:table-column"); \
      if (count > 1) g_string_append_printf(o, " table:number-columns-repeated=\"%d\"", count); \
      g_string_append_printf(o, "%s/>", last->str); } count = 0; } while (0)
  for (guint i = 0; i < t->cols->len; i++) {
    Seg s = g_array_index(t->cols, Seg, i);
    guint k = 0;
    int kb = 0;
    for (int c = s.at; c < s.at + s.count; c++) {
      OCol *oc = NULL;
      Grp *g = prev;
      if (s.old >= 0) {
        int w = s.old + c - s.at;
        while (k < ocols->len && kb + g_array_index(ocols, OCol, k).count <= w) kb += g_array_index(ocols, OCol, k++).count;
        oc = k < ocols->len ? &g_array_index(ocols, OCol, k) : NULL;
        g = oc ? oc->grp : NULL;
      } else {
        guint z = i + 1;
        while (z < t->cols->len && g_array_index(t->cols, Seg, z).old < 0) z++;
        int w = z < t->cols->len ? g_array_index(t->cols, Seg, z).old : -1, b = 0;
        Grp *nx = NULL;
        for (guint j = 0; w >= 0 && j < ocols->len; j++) {
          b += g_array_index(ocols, OCol, j).count;
          if (b > w) { nx = g_array_index(ocols, OCol, j).grp; break; }
        }
        const ShCol *mc = col_of(t->sh, c);
        int lv = mc ? mc->outline & 7 : 0;
        g = grp_common(prev, nx);
        if (grp_level(g) != lv) g = grp_level(nx) == lv ? nx : grp_level(prev) == lv ? prev : g;
      }
      if (!oc && c >= used && t->x->old) break;
      if (fresh) g = c < nfresh ? fresh[c] : NULL;
      const ShCol *m = col_of(t->sh, c), *q = t->old ? col_of(t->old, c) : NULL;
      static const ShCol none;
      const char *style = oc ? oc->style : NULL, *vis = oc ? oc->vis : NULL, *def = oc ? oc->def : NULL;
      gint64 id = 0;
      if (!oc || !col_equal(m, q)) {
        if (!m) m = &none;
        if (!q) q = &none;
        if (!oc || m->width != q->width) style = out_len_style(t->x, FALSE, style, m->width > 0 ? m->width : t->sh->def_col_w, FALSE);
        if (!oc || !m->hidden != !q->hidden) vis = m->hidden ? "collapse" : NULL;
        if (!oc || m->style != q->style) { def = out_cell_style(t->x, m->style, def); id = m->style; }
      }
      if (oc && def == oc->def && def && *def) {
        guint32 sid;
        gboolean maps;
        id = t->x->keep && ods_keep_style(t->x->keep, def, &sid, &maps) ? (gint64)sid : -1;
      }
      t->col_name[c] = def && *def ? g_intern_string(def) : NULL;
      t->col_id[c] = id;
      g_string_truncate(cur, 0);
      put_attr(cur, "table:style-name", style);
      put_attr(cur, "table:visibility", vis);
      put_attr(cur, "table:default-cell-style-name", def);
      if (oc && oc->rest) g_string_append(cur, oc->rest);
      if (count && g == last_grp && g_string_equal(cur, last)) count++;
      else {
        FLUSH();
        GString *sw = last; last = cur; cur = sw;
        last_grp = g;
        count = 1;
      }
      prev = g;
    }
  }
  FLUSH();
  #undef FLUSH
  grp_switch(o, &open, NULL);
  g_string_free(cur, TRUE);
  g_string_free(last, TRUE);
}

static void read_column(GArray *a, xmlNodePtr n, Grp *g) {
  static const char *const own[] = {"number-columns-repeated", "style-name", "visibility", "default-cell-style-name"};
  OCol c = {g_strdup(ods_attr(n, "style-name")), g_strdup(ods_attr(n, "visibility")), g_strdup(ods_attr(n, "default-cell-style-name")), NULL, g,
            CLAMP(attr_int(n, "number-columns-repeated", 1), 1, SH_MAX_COLS)};
  GString *r = g_string_new(NULL);
  for (xmlAttrPtr p = n->properties; p; p = p->next) {
    if (is_one_of((const char *)p->name, own, G_N_ELEMENTS(own))) continue;
    xmlChar *v = xmlNodeListGetString(n->doc, p->children, 1);
    g_string_append_printf(r, " %s%s%s", p->ns && p->ns->prefix ? (const char *)p->ns->prefix : "", p->ns && p->ns->prefix ? ":" : "", (const char *)p->name);
    g_string_append(r, "=\"");
    ods_esc(r, (const char *)v);
    g_string_append_c(r, '"');
    xmlFree(v);
  }
  c.rest = g_string_free(r, FALSE);
  g_array_append_val(a, c);
}

static void key_put(GHashTable *h, int r, int c, gpointer v) {
  guint64 k = sh_key(r, c);
  if (!g_hash_table_contains(h, &k)) g_hash_table_insert(h, g_memdup2(&k, sizeof k), v);
}

static void mark(Tab *t, int r, int c) {
  GArray *a = g_hash_table_lookup(t->col_shapes, GINT_TO_POINTER(r + 1));
  if (!a) { a = g_array_new(FALSE, FALSE, sizeof(int)); g_hash_table_insert(t->col_shapes, GINT_TO_POINTER(r + 1), a); }
  add_int(a, c);
  t->lim = MAX(t->lim, r + 1);
  t->col_used = MAX(t->col_used, c + 1);
}

static void index_extras(Tab *t, ShSheet *sh, GHashTable *notes, GHashTable *links) {
  for (guint i = 0; i < sh->x->notes->len; i++) {
    ShNote *n = sh->x->notes->pdata[i];
    key_put(notes, n->r, n->c, n);
    mark(t, n->r, n->c);
  }
  for (guint i = 0; i < sh->x->links->len; i++) {
    ShLink *l = sh->x->links->pdata[i];
    for (int r = l->range.r1; r <= MIN(l->range.r2, l->range.r1 + 9999); r++)
      for (int c = l->range.c1; c <= MIN(l->range.c2, l->range.c1 + 255); c++) {
        if (!sh_cell(sh, r, c)) continue;
        key_put(links, r, c, l);
        mark(t, r, c);
      }
  }
}

static void shape_put(Tab *t, GString *loose, char *xml, int r, int c) {
  if (!xml) return;
  if (r < 0) g_string_append(loose, xml);
  else {
    guint64 k = sh_key(r, c);
    GString *s = g_hash_table_lookup(t->shapes, &k);
    if (!s) { s = g_string_new(NULL); g_hash_table_insert(t->shapes, g_memdup2(&k, sizeof k), s); }
    g_string_append(s, xml);
    mark(t, r, c);
  }
  g_free(xml);
}

typedef struct { GHashTable *objects; GPtrArray *valids, *conds; } Links;

static void drop_object(Out *x, const char *xml) {
  const char *h = strstr(xml, "<draw:object "), *q = h ? strstr(h, "xlink:href=\"") : NULL, *e = q ? strchr(q + 12, '"') : NULL;
  if (!e) return;
  q += 12;
  if (g_str_has_prefix(q, "./")) q += 2;
  char *dir = g_strndup(q, e - q), *under = g_strconcat(dir, "/", NULL), *pic = g_strconcat("ObjectReplacements/", dir, NULL);
  GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
  for (guint i = 0; i < x->pkg->names->len; i++) {
    const char *n = x->pkg->names->pdata[i];
    if (*dir && (g_str_has_prefix(n, under) || !strcmp(n, pic))) g_ptr_array_add(names, g_strdup(n));
  }
  for (guint i = 0; i < names->len; i++) ods_pkg_put(x->pkg, names->pdata[i], NULL);
  g_ptr_array_free(names, TRUE);
  g_free(dir); g_free(under); g_free(pic);
}

static void write_shapes(Tab *t, GString *loose, Links *ln) {
  Out *x = t->x;
  GPtrArray *objs = t->sh->x->objects;
  for (guint i = 0; t->sk && i < t->sk->shapes->len; i++) {
    const OdsShape *s = t->sk->shapes->pdata[i];
    int r = s->r, c = s->c;
    char *xml = NULL;
    if (s->obj >= 0) {
      const ShObject *cur = NULL, *old = g_hash_table_lookup(ln->objects, s);
      for (guint k = 0; k < objs->len; k++) if (((ShObject *)objs->pdata[k])->index == (int)i) cur = objs->pdata[k];
      if (!cur) continue;
      if (cur->kind == SH_OBJ_CHART && cur->media && cur->media->edited) {
        drop_object(x, s->xml);
        shape_put(t, loose, out_object(x, t->sh, cur, &r, &c), r, c);
        continue;
      }
      gboolean same = old && object_equal(cur, old), here = cur->anchor == SH_ANCHOR_ABS || (cur->r1 == s->r && cur->c1 == s->c);
      if (same && !x->moved) xml = g_strdup(s->xml);
      else xml = out_object_moved(x, t->sh, cur, s->xml, !same || !here, &r, &c);
    } else if (x->moved) {
      double off = 0;
      for (guint k = 0; r >= 0 && k < x->book->ops->len; k++) {
        const ShShift *op = &g_array_index(x->book->ops, ShShift, k);
        if (op->sheet == t->sh) sh_anchor_shift(op->rows ? &r : &c, &off, op->at, op->n);
      }
      xmlDocPtr doc;
      xmlNodePtr n = out_parse(x, s->xml, &doc);
      if (n) { GString *g = g_string_new(NULL); OUT_DUMP(x, g, n); xml = g_string_free(g, FALSE); xmlFreeDoc(doc); }
    } else xml = g_strdup(s->xml);
    if (r >= 0) { r = MIN(r, SH_MAX_ROWS - 1); c = CLAMP(c, 0, SH_MAX_COLS - 1); }
    shape_put(t, loose, xml, r, c);
  }
  for (guint i = 0; i < objs->len; i++) {
    const ShObject *o = objs->pdata[i];
    if (t->sk && o->index >= 0 && o->index < (int)t->sk->shapes->len) continue;
    int r, c;
    char *xml = out_object(x, t->sh, o, &r, &c);
    shape_put(t, loose, xml, r, c);
  }
}

static void write_conds(Tab *t, GString *o, xmlNodePtr box, Links *ln) {
  Out *x = t->x;
  GPtrArray *cur = t->sh->x->conds, *rest = g_ptr_array_new();
  gboolean *used = g_new0(gboolean, cur->len + 1);
  GString *b = g_string_new(NULL);
  int elem = -1;
  gboolean maps = FALSE;
  OD_XML_FOREACH(cf, box) {
    if (!od_xml_is(cf, "conditional-format")) continue;
    elem++;
    guint first = G_MAXUINT, n = 0, kids = 0;
    GPtrArray *match = g_ptr_array_new();
    OD_XML_FOREACH(k, cf) kids++;
    gboolean intact = TRUE;
    for (guint i = 0; i < t->sk->cond_elem->len && i < ln->conds->len; i++) {
      if (g_array_index(t->sk->cond_elem, int, i) != elem) continue;
      if (first == G_MAXUINT) first = i;
      n++;
      const ShCond *p = ln->conds->pdata[i];
      gint at = -1;
      for (guint k = 0; p && k < cur->len; k++) if (!used[k] && cond_equal(cur->pdata[k], p)) { at = k; break; }
      if (at < 0) intact = FALSE;
      else { used[at] = TRUE; g_ptr_array_add(match, GINT_TO_POINTER(at)); }
    }
    if (!n) OUT_DUMP(x, b, cf);
    else if (intact && !x->moved) ods_dump(b, cf, NULL, NULL);
    else if (intact && n == kids) {
      const ShCond *c0 = cur->pdata[GPOINTER_TO_INT(match->pdata[0])];
      g_string_append(b, "<calcext:conditional-format calcext:target-range-address=\"");
      for (guint i = 0; i < c0->ranges->len; i++) {
        GString *a = g_string_new(i ? " " : "");
        ods_put_range(a, t->sh->name, g_array_index(c0->ranges, ShRange, i), FALSE);
        ods_esc(b, a->str);
        g_string_free(a, TRUE);
      }
      g_string_append(b, "\">");
      guint i = 0;
      OD_XML_FOREACH(k, cf) {
        const ShCond *c = cur->pdata[GPOINTER_TO_INT(match->pdata[i++])];
        char *v = od_xml_is(k, "condition") ? out_cond_value(x, t->sh, c) : NULL;
        if (v) {
          int r0, c0;
          sh_ranges_origin(c->ranges, &r0, &c0);
          GString *a = g_string_new(NULL);
          ods_put_range(a, t->sh->name, (ShRange){r0, c0, r0, c0}, FALSE);
          g_string_append(b, "<calcext:condition");
          put_attr(b, "calcext:apply-style-name", ods_attr(k, "apply-style-name"));
          put_attr(b, "calcext:value", v);
          put_attr(b, "calcext:base-cell-address", a->str);
          g_string_append(b, "/>");
          g_string_free(a, TRUE);
          g_free(v);
        } else OUT_DUMP(x, b, k);
      }
      g_string_append(b, "</calcext:conditional-format>");
    } else
      for (guint i = 0; i < match->len; i++) used[GPOINTER_TO_INT(match->pdata[i])] = FALSE;
    g_ptr_array_free(match, TRUE);
  }
  for (guint i = 0; i < cur->len; i++) if (!used[i]) g_ptr_array_add(rest, cur->pdata[i]);
  for (guint i = 0; t->sk && i < t->sk->cond_elem->len; i++) maps |= g_array_index(t->sk->cond_elem, int, i) < 0;
  out_conds(x, b, t->sh, rest);
  if (b->len || maps || box) g_string_append_printf(o, "<calcext:conditional-formats>%s</calcext:conditional-formats>", b->str);
  g_string_free(b, TRUE);
  g_ptr_array_free(rest, TRUE);
  g_free(used);
}

static gboolean special_name(const char *n) { return !g_ascii_strncasecmp(n, "_xlnm.", 6); }

static const ShName *find_name(ShBook *b, const char *name, int sheet) {
  for (guint i = 0; i < b->names->len; i++) {
    const ShName *n = b->names->pdata[i];
    if (n->sheet == sheet && !g_ascii_strcasecmp(n->name, name)) return n;
  }
  return NULL;
}

static void write_names(Out *x, GString *o, xmlNodePtr box, int sheet, const char *table) {
  GString *b = g_string_new(NULL);
  GHashTable *done = g_hash_table_new(g_direct_hash, g_direct_equal);
  ShSheet *home = sh_book_sheet(x->book, MAX(sheet, 0));
  int elem = -1;
  OD_XML_FOREACH(n, box) {
    if (!od_xml_is(n, "named-range") && !od_xml_is(n, "named-expression")) { OUT_DUMP(x, b, n); continue; }
    elem++;
    const ShName *old = NULL, *cur = NULL;
    for (guint i = 0; x->keep && i < x->keep->names->len && i < x->old->names->len; i++) {
      const OdsNameKeep *k = x->keep->names->pdata[i];
      if (k->elem == elem && !g_strcmp0(k->table, table)) old = x->old->names->pdata[i];
    }
    if (!old) { OUT_DUMP(x, b, n); continue; }
    cur = find_name(x->book, old->name, sheet);
    if (!cur) continue;
    g_hash_table_add(done, (gpointer)cur);
    if (str0(cur->formula, old->formula) && !x->moved) ods_dump(b, n, NULL, NULL);
    else out_name(x, b, cur, home->name);
  }
  for (guint i = 0; i < x->book->names->len; i++) {
    const ShName *n = x->book->names->pdata[i];
    if (n->sheet == sheet && !special_name(n->name) && !g_hash_table_contains(done, n) && n->formula && *n->formula) out_name(x, b, n, home->name);
  }
  g_hash_table_destroy(done);
  if (b->len) g_string_append_printf(o, "<table:named-expressions>%s</table:named-expressions>", b->str);
  g_string_free(b, TRUE);
}

static char *print_ranges(const char *f) {
  GString *o = g_string_new(NULL);
  const char *p = f;
  while (*p) {
    const char *e = p;
    gboolean q = FALSE;
    for (; *e && (q || *e != ','); e++) if (*e == '\'') q = !q;
    char *one = g_strndup(p, e - p), *sheet;
    ShRange r;
    if (out_abs_range(one, &sheet, &r)) {
      if (o->len) g_string_append_c(o, ' ');
      ods_put_range(o, sheet, r, FALSE);
      g_free(sheet);
    }
    g_free(one);
    p = *e ? e + 1 : e;
  }
  return g_string_free(o, !o->len);
}

static void print_titles(ShBook *b, int sheet, int hr[2], int hc[2]) {
  const ShName *n = find_name(b, "_xlnm.Print_Titles", sheet);
  hr[0] = hc[0] = -1;
  for (const char *p = n ? n->formula : NULL; p && (p = strchr(p, '!'));) {
    int a, z;
    char c1[8], c2[8];
    p++;
    if (sscanf(p, "$%d:$%d", &a, &z) == 2 && a > 0 && z >= a && z <= SH_MAX_ROWS) { hr[0] = a - 1; hr[1] = z - 1; }
    else if (sscanf(p, "$%7[A-Za-z]:$%7[A-Za-z]", c1, c2) == 2) {
      ShRange r;
      char *t = g_strdup_printf("%s1:%s1", c1, c2);
      if (sh_parse_range(t, &r)) { hc[0] = r.c1; hc[1] = r.c2; }
      g_free(t);
    }
  }
}

static gboolean paper_same(const ShPaper *a, const ShPaper *b) {
  if (a->size != b->size || a->orient != b->orient || a->fit != b->fit || a->grid != b->grid || a->hcenter != b->hcenter || a->vcenter != b->vcenter) return FALSE;
  if (a->fit ? a->fit_w != b->fit_w || a->fit_h != b->fit_h : fabs((a->scale > 0 ? a->scale : 1) - (b->scale > 0 ? b->scale : 1)) > .005) return FALSE;
  if (a->has_margins != b->has_margins) return FALSE;
  for (int i = 0; a->has_margins && i < 4; i++) if (fabs(a->margin[i] - b->margin[i]) > .005) return FALSE;
  return TRUE;
}

static void put_cm(GString *o, const char *name, double inches) {
  char t[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(t, sizeof t, "%.3f", MAX(inches, 0) * 2.54);
  g_string_append_printf(o, " %s=\"%scm\"", name, t);
}

static xmlNodePtr page_node(xmlNodePtr root, const char *elem, const char *name) {
  static const char *const boxes[] = {"automatic-styles", "styles", "master-styles"};
  for (guint i = 0; i < G_N_ELEMENTS(boxes); i++)
    OD_XML_FOREACH(n, od_xml_child(root, boxes[i]))
      if (od_xml_is(n, elem) && (!name || !g_strcmp0(ods_attr(n, "name"), name))) return n;
  return NULL;
}

static void put_attrs(GString *o, xmlNodePtr n, const char *const *skip) {
  for (xmlAttrPtr a = n->properties; a; a = a->next) {
    gboolean drop = FALSE;
    for (int i = 0; skip && skip[i] && !drop; i++) drop = !strcmp((const char *)a->name, skip[i]);
    if (drop) continue;
    xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
    g_string_append_printf(o, " %s%s%s=\"", a->ns && a->ns->prefix ? (const char *)a->ns->prefix : "", a->ns && a->ns->prefix ? ":" : "", (const char *)a->name);
    ods_esc(o, v ? (const char *)v : "");
    g_string_append_c(o, '"');
    xmlFree(v);
  }
}

static double hf_room(xmlNodePtr master, xmlNodePtr layout, gboolean top) {
  xmlNodePtr shown = od_xml_child(master, top ? "header" : "footer");
  if (!shown || !g_strcmp0(ods_attr(shown, "display"), "false")) return 0;
  xmlNodePtr hf = od_xml_child(od_xml_child(layout, top ? "header-style" : "footer-style"), "header-footer-properties");
  if (!hf || !g_strcmp0(ods_attr(hf, "display"), "false")) return 0;
  const char *h = ods_attr(hf, "min-height"), *m = ods_attr(hf, top ? "margin-bottom" : "margin-top");
  return ((h ? ods_length_px(h) : 0) + (m ? ods_length_px(m) : 0)) / 96.0;
}

static const char *page_master(Out *x, ShSheet *sh, ShSheet *old, const char *style) {
  const ShPaper *p = &sh->paper;
  if (!p->changed || (old && paper_same(p, &old->paper))) return NULL;
  if (!x->sdoc) {
    Content c = {0};
    if (content_open(&c, ods_pkg_get(x->pkg, "styles.xml"))) x->sdoc = od_xml_parse(c.xml);
    content_close(&c);
    if (!x->sdoc) return NULL;
  }
  xmlNodePtr root = xmlDocGetRootElement(x->sdoc);
  const char *was = out_table_master(x, style);
  xmlNodePtr mp = page_node(root, "master-page", was ? was : "Default");
  if (!mp) mp = page_node(root, "master-page", NULL);
  xmlNodePtr pl = mp ? page_node(root, "page-layout", ods_attr(mp, "page-layout-name")) : NULL, pp = od_xml_child(pl, "page-layout-properties");
  char *key = g_strdup_printf("mp|%s|%d|%d|%d|%d|%d|%d|%d|%d|%g|%d|%g|%g|%g|%g", mp ? ods_attr(mp, "name") : "", p->size, p->orient, p->fit, p->fit_w, p->fit_h,
                              p->grid, p->hcenter, p->vcenter, p->scale, p->has_margins, p->margin[0], p->margin[1], p->margin[2], p->margin[3]);
  const char *name = g_hash_table_lookup(x->made, key);
  if (name) { g_free(key); return name; }
  if (!x->pages_auto) { x->pages_auto = g_string_new(NULL); x->pages_master = g_string_new(NULL); }
  x->n_page++;
  char *ln = g_strdup_printf("%spm%d", x->prefix, x->n_page), *mn = g_strdup_printf("%smp%d", x->prefix, x->n_page);
  GString *o = x->pages_auto;
  g_string_append(o, "<style:page-layout style:name=\"");
  ods_esc(o, ln);
  g_string_append_c(o, '"');
  if (pl) put_attrs(o, pl, (const char *const[]){"name", NULL});
  g_string_append(o, "><style:page-layout-properties");
  static const char *const ours[] = {"page-width", "page-height", "print-orientation", "margin", "margin-left", "margin-right", "margin-top", "margin-bottom",
                                     "print", "scale-to", "scale-to-X", "scale-to-Y", "scale-to-pages", "table-centering", NULL};
  if (pp) put_attrs(o, pp, ours);
  double w = 0, h = 0;
  const char *ow = pp ? ods_attr(pp, "page-width") : NULL, *oh = pp ? ods_attr(pp, "page-height") : NULL;
  if (sh_paper_mm(p->size, &w, &h)) { w /= 25.4; h /= 25.4; }
  else if (ow && oh) { w = ods_length_px(ow) / 96.0; h = ods_length_px(oh) / 96.0; }
  if (w > 0 && h > 0) {
    if (p->orient && (p->orient == SH_ORIENT_LANDSCAPE) != (w > h)) { double t = w; w = h; h = t; }
    put_cm(o, "fo:page-width", w);
    put_cm(o, "fo:page-height", h);
  }
  if (p->orient) g_string_append_printf(o, " style:print-orientation=\"%s\"", p->orient == SH_ORIENT_LANDSCAPE ? "landscape" : "portrait");
  double m[6];
  if (p->has_margins) memcpy(m, p->margin, sizeof m); else sh_paper_margins(0, m);
  put_cm(o, "fo:margin-left", m[SH_M_LEFT]);
  put_cm(o, "fo:margin-right", m[SH_M_RIGHT]);
  put_cm(o, "fo:margin-top", MAX(m[SH_M_TOP] - (pl ? hf_room(mp, pl, TRUE) : 0), 0));
  put_cm(o, "fo:margin-bottom", MAX(m[SH_M_BOTTOM] - (pl ? hf_room(mp, pl, FALSE) : 0), 0));
  const char *pr = pp ? ods_attr(pp, "print") : NULL;
  GString *what = g_string_new(NULL);
  char **tok = g_strsplit(pr ? pr : "charts drawings objects zero-values", " ", -1);
  for (char **t = tok; *t; t++) if (**t && strcmp(*t, "grid")) g_string_append_printf(what, "%s%s", what->len ? " " : "", *t);
  g_strfreev(tok);
  if (p->grid) g_string_append_printf(what, "%sgrid", what->len ? " " : "");
  g_string_append(o, " style:print=\"");
  ods_esc(o, what->str);
  g_string_append_c(o, '"');
  g_string_free(what, TRUE);
  if (p->fit) {
    if (p->fit_w == 1 && p->fit_h == 1) g_string_append(o, " style:scale-to-pages=\"1\"");
    else {
      if (p->fit_w > 0) g_string_append_printf(o, " style:scale-to-X=\"%d\"", p->fit_w);
      if (p->fit_h > 0) g_string_append_printf(o, " style:scale-to-Y=\"%d\"", p->fit_h);
      if (p->fit_w <= 0 && p->fit_h <= 0) g_string_append(o, " style:scale-to-pages=\"1\"");
    }
  } else if (p->scale > 0 && fabs(p->scale - 1) > .005) g_string_append_printf(o, " style:scale-to=\"%d%%\"", (int)lround(p->scale * 100));
  if (p->hcenter || p->vcenter) g_string_append_printf(o, " style:table-centering=\"%s\"", p->hcenter && p->vcenter ? "both" : p->hcenter ? "horizontal" : "vertical");
  g_string_append_c(o, '>');
  if (pp) OD_XML_FOREACH(k, pp) ods_dump(o, k, NULL, NULL);
  g_string_append(o, "</style:page-layout-properties>");
  if (pl) OD_XML_FOREACH(k, pl) if (k != pp) ods_dump(o, k, NULL, NULL);
  g_string_append(o, "</style:page-layout>");
  o = x->pages_master;
  g_string_append(o, "<style:master-page style:name=\"");
  ods_esc(o, mn);
  g_string_append(o, "\" style:page-layout-name=\"");
  ods_esc(o, ln);
  g_string_append_c(o, '"');
  if (mp) put_attrs(o, mp, (const char *const[]){"name", "display-name", "page-layout-name", "next-style-name", NULL});
  g_string_append_c(o, '>');
  if (mp) OD_XML_FOREACH(k, mp) ods_dump(o, k, NULL, NULL);
  g_string_append(o, "</style:master-page>");
  g_free(ln);
  g_hash_table_insert(x->made, key, mn);
  return mn;
}

static gint merge_cmp(gconstpointer a, gconstpointer b) { return (*(ShRange *const *)a)->r1 - (*(ShRange *const *)b)->r1; }

static void str_free(gpointer p) { g_string_free(p, TRUE); }
static void arr_free(gpointer p) { g_array_free(p, TRUE); }

static gboolean write_table(Out *x, GString *o, int index, ShSheet *old, OdsSheetKeep *sk, Links *ln, GHashTable *valid_xml, const char *xml, gsize len) {
  Tab tb = {0}, *t = &tb;
  ShSheet *sh = x->book->sheets->pdata[index];
  t->x = x; t->sh = sh; t->old = old; t->sk = sk;
  t->rows = seg_map(x->book, sh, TRUE);
  t->cols = seg_map(x->book, sh, FALSE);
  t->grps = g_ptr_array_new_with_free_func(grp_free);
  t->col_name = g_new0(const char *, SH_MAX_COLS);
  t->col_id = g_new0(gint64, SH_MAX_COLS);
  GHashTable **hs[] = {&t->notes, &t->old_notes, &t->links, &t->old_links};
  for (int i = 0; i < 4; i++) *hs[i] = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
  t->shapes = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, str_free);
  t->col_shapes = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, arr_free);
  t->row_breaks = g_array_new(FALSE, FALSE, sizeof(int));
  t->merges = g_ptr_array_new();
  t->active = g_array_new(FALSE, FALSE, sizeof(ShRange *));
  GString **ss[] = {&t->cell, &t->last_cell, &t->line, &t->row_attrs, &t->last_attrs, &t->last_line};
  for (guint i = 0; i < G_N_ELEMENTS(ss); i++) *ss[i] = g_string_new(NULL);
  t->lim = MAX(sh->rows->len, old ? old->rows->len : 0);
  index_extras(t, sh, t->notes, t->links);
  if (old) index_extras(t, old, t->old_notes, t->old_links);
  for (guint i = 0; i < sh->merges->len; i++) {
    ShRange *m = &g_array_index(sh->merges, ShRange, i);
    if (m->r1 == m->r2 && m->c1 == m->c2) continue;
    g_ptr_array_add(t->merges, m);
    t->lim = MAX(t->lim, m->r2 + 1);
  }
  g_ptr_array_sort(t->merges, merge_cmp);

  GPtrArray *va = sh->x->valids;
  t->valid_name = g_new0(const char *, va->len + 1);
  t->regen_valid = !old || x->moved || va->len != old->x->valids->len;
  for (guint i = 0; !t->regen_valid && i < va->len; i++) t->regen_valid = !valid_equal(va->pdata[i], old->x->valids->pdata[i]);
  if (t->regen_valid) {
    for (guint i = 0; i < va->len; i++) {
      ShValid *v = va->pdata[i];
      const char *orig = NULL;
      for (guint k = 0; ln && k < ln->valids->len && !orig; k++)
        if (ln->valids->pdata[k] && valid_msgs_equal(v, ln->valids->pdata[k]) && v->type == ((ShValid *)ln->valids->pdata[k])->type && (valid_equal(v, ln->valids->pdata[k])))
          orig = g_hash_table_lookup(valid_xml, sk->valid_names->pdata[k]);
      if (v->ranges->len) t->valid_name[i] = out_valid(x, sh, v, orig);
      for (guint k = 0; k < v->ranges->len; k++) {
        const ShRange *g = &g_array_index(v->ranges, ShRange, k);
        add_int(t->row_breaks, g->r1);
        add_int(t->row_breaks, g->r2 + 1);
        t->col_used = MAX(t->col_used, g->c2 + 1);
      }
    }
    g_array_sort(t->row_breaks, int_cmp);
  }

  GString *loose = g_string_new(NULL), *tail = g_string_new(NULL), *names = g_string_new(NULL), *conds = g_string_new(NULL);
  write_shapes(t, loose, ln);

  xmlTextReaderPtr rd = NULL;
  GBytes *buf = NULL;
  gboolean ok = TRUE;
  if (xml) {
    GString *b = g_string_sized_new(len + strlen(x->root_tag) + 100);
    g_string_append(b, x->root_tag);
    g_string_append(b, "<office:body><office:spreadsheet>");
    g_string_append_len(b, xml, len);
    g_string_append(b, "</office:spreadsheet></office:body></office:document-content>");
    buf = g_string_free_to_bytes(b);
    gsize n;
    const char *d = g_bytes_get_data(buf, &n);
    rd = n < G_MAXINT32 ? xmlReaderForMemory(d, (int)n, NULL, "UTF-8", XML_PARSE_NONET | XML_PARSE_HUGE | XML_PARSE_NOWARNING | XML_PARSE_NOERROR) : NULL;
    ok = rd != NULL;
    while (ok && (ok = xmlTextReaderRead(rd) == 1))
      if (xmlTextReaderNodeType(rd) == XML_READER_TYPE_ELEMENT && !strcmp((const char *)xmlTextReaderConstLocalName(rd), "table")) break;
  }
  if (!ok) goto done;

  static const char *const own[] = {"name", "style-name", "print-ranges"};
  g_string_append(o, "<table:table");
  put_attr(o, "table:name", sh->name);
  char *style = NULL, *pr = NULL;
  const ShName *pa = find_name(x->book, "_xlnm.Print_Area", index), *po = NULL;
  gboolean empty = FALSE;
  if (rd) {
    xmlNodePtr n = xmlTextReaderCurrentNode(rd);
    style = g_strdup(ods_attr(n, "style-name"));
    empty = xmlTextReaderIsEmptyElement(rd) == 1;
    const char *op = ods_attr(n, "print-ranges");
    int oi = -1;
    for (guint i = 0; i < x->old->sheets->len; i++) if (x->old->sheets->pdata[i] == old) oi = i;
    po = find_name(x->old, "_xlnm.Print_Area", oi);
    if (op && !po) pr = g_strdup(op);
    else if (op && pa && str0(pa->formula, po->formula) && !x->moved) pr = g_strdup(op);
    for (xmlAttrPtr a = n->properties; a; a = a->next) if (!is_one_of((const char *)a->name, own, G_N_ELEMENTS(own))) copy_attr(t, o, n, a);
  }
  const char *master = page_master(x, sh, old, style);
  if (!old || sh->hidden != old->hidden || sh->tab_color != old->tab_color || master) {
    const char *s = out_table_style(x, style, sh->hidden, sh->tab_color, master);
    g_free(style);
    style = g_strdup(s);
  }
  put_attr(o, "table:style-name", style);
  if (!pr && pa) pr = print_ranges(pa->formula);
  put_attr(o, "table:print-ranges", pr);
  g_string_append_c(o, '>');
  g_free(style);
  g_free(pr);

  GArray *ocols = g_array_new(FALSE, FALSE, sizeof(OCol));
  g_array_set_clear_func(ocols, ocol_clear);
  Grp **fr = NULL, **fc = NULL;
  Src src = {rd, NULL, 0, 0, NULL, FALSE};
  int nf = 0;
  if (rd) {
    Grp *g = NULL;
    int ret = empty ? 0 : xmlTextReaderRead(rd);
    while (ret == 1) {
      int type = xmlTextReaderNodeType(rd);
      const char *ln2 = (const char *)xmlTextReaderConstLocalName(rd), *ge;
      if (type == XML_READER_TYPE_ELEMENT) {
        gboolean tn = in_table_ns(rd);
        if (tn && (!strcmp(ln2, "table-row") || !strcmp(ln2, "table-row-group") || !strcmp(ln2, "table-header-rows") || !strcmp(ln2, "table-rows"))) break;
        if (tn && (ge = grp_elem(ln2))) { if (!xmlTextReaderIsEmptyElement(rd)) g = grp_new(t, g, ge, reader_attrs(rd)); }
        else {
          xmlNodePtr n = xmlTextReaderExpand(rd);
          if (!n) break;
          if (tn && !strcmp(ln2, "table-column")) read_column(ocols, n, g);
          else if (tn && (!strcmp(ln2, "named-expressions") || !strcmp(ln2, "shapes"))) { if (*ln2 == 'n') break; }
          else if (!strcmp(ln2, "conditional-formats")) break;
          else if (!ocols->len) OUT_DUMP(x, o, n);
          ret = xmlTextReaderNext(rd);
          continue;
        }
      } else if (type == XML_READER_TYPE_END_ELEMENT) {
        if (!strcmp(ln2, "table")) break;
        if (in_table_ns(rd) && grp_elem(ln2) && g) g = g->parent;
      }
      ret = xmlTextReaderRead(rd);
    }
  } else {
    int hr[2] = {0, 0}, hc[2] = {0, 0}, rr, cc;
    print_titles(x->book, index, hr, hc);
    sh_sheet_used(sh, &rr, &cc);
    nf = MAX(cc, (int)sh->cols->len);
    nf = MIN(MAX(nf, hc[0] >= 0 ? hc[1] + 1 : 0), SH_MAX_COLS);
    if (hr[0] >= 0) t->lim = MIN(MAX(t->lim, hr[1] + 1), SH_MAX_ROWS);
    fc = grp_levels(t, FALSE, nf, hc[0], hc[1]);
    fr = grp_levels(t, TRUE, t->lim, hr[0], hr[1]);
  }
  if (loose->len) g_string_append_printf(o, "<table:shapes>%s</table:shapes>", loose->str);
  write_columns(t, o, ocols, fc, nf);
  write_rows(t, o, rd && !empty ? &src : NULL, fr);
  g_array_free(ocols, TRUE);

  gboolean got_names = FALSE, got_conds = FALSE;
  if (rd && !empty) {
    while (!src.eof) src_next(t, &src);
    int ret = 1;
    while (ret == 1) {
      int type = xmlTextReaderNodeType(rd);
      const char *ln2 = (const char *)xmlTextReaderConstLocalName(rd);
      if (type == XML_READER_TYPE_END_ELEMENT && !strcmp(ln2, "table")) break;
      if (type != XML_READER_TYPE_ELEMENT) { ret = xmlTextReaderRead(rd); continue; }
      xmlNodePtr n = xmlTextReaderExpand(rd);
      if (!n) break;
      if (!strcmp(ln2, "named-expressions")) { if (!got_names) write_names(x, names, n, index, x->home); got_names = TRUE; }
      else if (!strcmp(ln2, "conditional-formats")) { if (!got_conds) write_conds(t, conds, n, ln); got_conds = TRUE; }
      else OUT_DUMP(x, tail, n);
      ret = xmlTextReaderNext(rd);
    }
    ok = ret == 1;
  }
  if (!got_names) write_names(x, names, NULL, index, x->home);
  if (!got_conds) write_conds(t, conds, NULL, ln);
  g_string_append_printf(o, "%s%s%s</table:table>", names->str, conds->str, tail->str);
  g_free(fr);
  g_free(fc);

done:
  if (rd) xmlFreeTextReader(rd);
  if (buf) g_bytes_unref(buf);
  g_string_free(loose, TRUE); g_string_free(tail, TRUE); g_string_free(names, TRUE); g_string_free(conds, TRUE);
  for (guint i = 0; i < G_N_ELEMENTS(ss); i++) g_string_free(*ss[i], TRUE);
  for (int i = 0; i < 4; i++) g_hash_table_destroy(*hs[i]);
  g_hash_table_destroy(t->shapes);
  g_hash_table_destroy(t->col_shapes);
  g_array_free(t->row_breaks, TRUE);
  g_array_free(t->active, TRUE);
  g_ptr_array_free(t->merges, TRUE);
  g_ptr_array_free(t->grps, TRUE);
  g_array_free(t->rows, TRUE);
  g_array_free(t->cols, TRUE);
  g_free(t->valid_name);
  g_free(t->col_name);
  g_free(t->col_id);
  return ok;
}

static void write_databases(Out *x, GString *o, xmlNodePtr box) {
  GString *b = g_string_new(NULL);
  const OdsData *d = x->book->fmt_data;
  GHashTable *names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  gboolean *done = g_new0(gboolean, x->book->sheets->len + 1);
  int elem = -1;
  OD_XML_FOREACH(n, box) {
    if (!od_xml_is(n, "database-range")) { OUT_DUMP(x, b, n); continue; }
    elem++;
    const char *nm = ods_attr(n, "name"), *ta = ods_attr(n, "target-range-address");
    if (nm) g_hash_table_add(names, g_strdup(nm));
    int owner = -1;
    for (guint i = 0; x->keep && i < x->keep->sheets->len && i < d->sheets->len; i++)
      if (((OdsSheetKeep *)x->keep->sheets->pdata[i])->filter_elem == elem) owner = i;
    if (owner >= 0) {
      const ShFilter *was = ((ShSheet *)x->old->sheets->pdata[owner])->x->filter;
      for (guint i = 0; i < x->book->sheets->len; i++) {
        ShSheet *s = x->book->sheets->pdata[i];
        if (s != d->sheets->pdata[owner]) continue;
        done[i] = TRUE;
        if (!s->x->filter) break;
        if (filter_equal(s->x->filter, was) && !x->moved) ods_dump(b, n, NULL, NULL);
        else out_filter(x, b, nm ? nm : "Filter1", s->name, s->x->filter);
        break;
      }
      continue;
    }
    if (x->moved && ta) {
      char *t = ods_addr_shift(&x->sx, ta, NULL);
      OdsRef p, q;
      gboolean gone = !t, resized = FALSE;
      if (t && ods_ref_parse(ta, -1, &p)) {
        if (ods_ref_parse(t, -1, &q)) {
          ShRange a = ods_ref_range(&p), z = ods_ref_range(&q);
          resized = a.c2 - a.c1 != z.c2 - z.c1;
          ods_ref_clear(&q);
        }
        ods_ref_clear(&p);
      }
      g_free(t);
      if (gone) continue;
      if (resized)
        for (xmlNodePtr k = n->children, nx; k; k = nx) { nx = k->next; if (k->type == XML_ELEMENT_NODE) { xmlUnlinkNode(k); xmlFreeNode(k); } }
    }
    OUT_DUMP(x, b, n);
  }
  int num = 0;
  for (guint i = 0; i < x->book->sheets->len; i++) {
    ShSheet *s = x->book->sheets->pdata[i];
    if (s->x->filter && !done[i]) {
      char *nm = NULL;
      do { g_free(nm); nm = g_strdup_printf("__Anonymous_Sheet_DB__%d", num++); } while (g_hash_table_contains(names, nm));
      out_filter(x, b, nm, s->name, s->x->filter);
      g_free(nm);
    }
    for (guint k = 0; !x->old && k < s->x->tables->len; k++) {
      const ShTable *t = s->x->tables->pdata[k];
      if (t->filter && t->name) out_filter(x, b, t->name, s->name, t->filter);
    }
  }
  g_free(done);
  g_hash_table_destroy(names);
  if (b->len) g_string_append_printf(o, "<table:database-ranges>%s</table:database-ranges>", b->str);
  g_string_free(b, TRUE);
}

static const char settings_fresh[] = XML_DECL
  "<office:document-settings xmlns:office=\"" NS_OFFICE "\" xmlns:config=\"urn:oasis:names:tc:opendocument:xmlns:config:1.0\" "
  "xmlns:ooo=\"http://openoffice.org/2004/office\" office:version=\"1.3\"><office:settings>"
  "<config:config-item-set config:name=\"ooo:view-settings\"><config:config-item-map-indexed config:name=\"Views\"><config:config-item-map-entry>"
  "<config:config-item config:name=\"ViewId\" config:type=\"string\">view1</config:config-item><config:config-item-map-named config:name=\"Tables\"/>"
  "</config:config-item-map-entry></config:config-item-map-indexed></config:config-item-set></office:settings></office:document-settings>";

static xmlNodePtr find_item(xmlNodePtr n, const char *elem, const char *name) {
  OD_XML_FOREACH(c, n) {
    if (od_xml_is(c, elem) && !g_strcmp0(ods_attr(c, "name"), name)) return c;
    xmlNodePtr r = find_item(c, elem, name);
    if (r) return r;
  }
  return NULL;
}

static void set_item(xmlNodePtr box, const char *name, const char *type, const char *val) {
  xmlNodePtr it = NULL;
  OD_XML_FOREACH(c, box) if (od_xml_is(c, "config-item") && !g_strcmp0(ods_attr(c, "name"), name)) it = c;
  if (!it) {
    it = xmlNewChild(box, box->ns, BAD_CAST "config-item", NULL);
    xmlSetNsProp(it, box->ns, BAD_CAST "name", BAD_CAST name);
    xmlSetNsProp(it, box->ns, BAD_CAST "type", BAD_CAST type);
  }
  xmlNodeSetContent(it, NULL);
  xmlNodeAddContent(it, BAD_CAST val);
}

static void set_int(xmlNodePtr box, const char *name, const char *type, int v) {
  char b[16];
  g_snprintf(b, sizeof b, "%d", v);
  set_item(box, name, type, b);
}

static int old_index(const OdsData *d, const ShSheet *s) {
  for (guint i = 0; d && i < d->sheets->len; i++) if (d->sheets->pdata[i] == s) return i;
  return -1;
}

static void write_settings(Out *x, ShBook *was) {
  const OdsData *d = x->old ? x->book->fmt_data : NULL;
  ShBook *b = x->book;
  GBytes *raw = x->old ? ods_pkg_get(x->pkg, "settings.xml") : NULL;
  ShSheet *act = sh_book_sheet(b, b->active);
  gboolean change = !x->old || (act && old_index(d, act) != was->active);
  for (guint i = 0; i < b->sheets->len; i++) {
    ShSheet *s = b->sheets->pdata[i], *o = old_index(d, s) >= 0 ? was->sheets->pdata[old_index(d, s)] : NULL;
    change |= !o || s->freeze_rows != o->freeze_rows || s->freeze_cols != o->freeze_cols || s->show_grid != o->show_grid || strcmp(s->name, o->name);
  }
  if (!change) return;
  xmlDocPtr doc = raw ? od_xml_parse(raw) : NULL;
  xmlNodePtr views = doc ? find_item(xmlDocGetRootElement(doc), "config-item-map-indexed", "Views") : NULL, view = od_xml_child(views, "config-item-map-entry");
  if (!view) {
    if (doc) xmlFreeDoc(doc);
    GBytes *f = g_bytes_new_static(settings_fresh, sizeof settings_fresh - 1);
    doc = od_xml_parse(f);
    g_bytes_unref(f);
    views = find_item(xmlDocGetRootElement(doc), "config-item-map-indexed", "Views");
    view = od_xml_child(views, "config-item-map-entry");
  }
  xmlNodePtr tabs = find_item(view, "config-item-map-named", "Tables");
  if (!tabs) {
    tabs = xmlNewChild(view, view->ns, BAD_CAST "config-item-map-named", NULL);
    xmlSetNsProp(tabs, view->ns, BAD_CAST "name", BAD_CAST "Tables");
  }
  for (guint i = 0; i < b->sheets->len; i++) {
    ShSheet *s = b->sheets->pdata[i], *o = old_index(d, s) >= 0 ? was->sheets->pdata[old_index(d, s)] : NULL;
    xmlNodePtr e = NULL;
    OD_XML_FOREACH(c, tabs) if (!g_strcmp0(ods_attr(c, "name"), o ? o->name : s->name)) e = c;
    gboolean fz = !o || s->freeze_rows != o->freeze_rows || s->freeze_cols != o->freeze_cols;
    if (!e) {
      e = xmlNewChild(tabs, tabs->ns, BAD_CAST "config-item-map-entry", NULL);
      fz = TRUE;
    }
    xmlSetNsProp(e, tabs->ns, BAD_CAST "name", BAD_CAST s->name);
    if (!o) { set_int(e, "CursorPositionX", "int", s->sel_c); set_int(e, "CursorPositionY", "int", s->sel_r); }
    if (fz) {
      set_int(e, "HorizontalSplitMode", "short", s->freeze_cols > 0 ? 2 : 0);
      set_int(e, "VerticalSplitMode", "short", s->freeze_rows > 0 ? 2 : 0);
      set_int(e, "HorizontalSplitPosition", "int", s->freeze_cols);
      set_int(e, "VerticalSplitPosition", "int", s->freeze_rows);
      set_int(e, "ActiveSplitRange", "short", s->freeze_cols > 0 ? (s->freeze_rows > 0 ? 3 : 1) : 2);
      set_int(e, "PositionLeft", "int", 0);
      set_int(e, "PositionRight", "int", s->freeze_cols);
      set_int(e, "PositionTop", "int", 0);
      set_int(e, "PositionBottom", "int", s->freeze_rows);
    }
    if (!o || s->show_grid != o->show_grid) set_item(e, "ShowGrid", "boolean", s->show_grid ? "true" : "false");
  }
  if (act) set_item(view, "ActiveTable", "string", act->name);
  ods_pkg_put(x->pkg, "settings.xml", dump_doc(xmlDocGetRootElement(doc)));
  xmlFreeDoc(doc);
}

static const char *media_type(const char *name) {
  static const char *const t[][2] = {{".png", "image/png"}, {".jpg", "image/jpeg"}, {".gif", "image/gif"}, {".svg", "image/svg+xml"}, {".bmp", "image/bmp"},
    {".tif", "image/tiff"}, {".webp", "image/webp"}, {".emf", "image/x-emf"}, {".wmf", "image/x-wmf"}, {".xml", "text/xml"}, {".rdf", "application/rdf+xml"}};
  for (guint i = 0; i < G_N_ELEMENTS(t); i++) if (g_str_has_suffix(name, t[i][0])) return t[i][1];
  return "";
}

static gboolean has_under(OdsPkg *p, const char *dir) {
  for (guint i = 0; i < p->names->len; i++) if (g_str_has_prefix(p->names->pdata[i], dir) && ods_pkg_get(p, p->names->pdata[i])) return TRUE;
  return FALSE;
}

static void write_manifest(Out *x) {
  GBytes *raw = ods_pkg_get(x->pkg, "META-INF/manifest.xml");
  xmlDocPtr doc = raw ? od_xml_parse(raw) : NULL;
  GString *o = g_string_new(XML_DECL);
  GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  char *ver = NULL;
  if (doc) {
    xmlNodePtr root = xmlDocGetRootElement(doc);
    ver = g_strdup(ods_attr(root, "version"));
    GString *b = g_string_new(NULL);
    g_string_append(b, "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\"");
    put_attr(b, "manifest:version", ver ? ver : "1.2");
    g_string_append(b, ">\n");
    g_string_append_len(o, b->str, b->len);
    g_string_free(b, TRUE);
    OD_XML_FOREACH(n, root) {
      const char *p = ods_attr(n, "full-path"), *mt = ods_attr(n, "media-type"), *v = ods_attr(n, "version");
      if (!od_xml_is(n, "file-entry") || !p || g_hash_table_contains(seen, p)) continue;
      gsize l = strlen(p);
      if (strcmp(p, "/") && l && (p[l - 1] != '/' ? !ods_pkg_get(x->pkg, p) : g_str_has_prefix(p, "Object ") && !has_under(x->pkg, p))) continue;
      g_hash_table_add(seen, g_strdup(p));
      g_string_append(o, " <manifest:file-entry");
      put_attr(o, "manifest:full-path", p);
      put_attr(o, "manifest:version", v);
      put_attr(o, "manifest:media-type", !strcmp(p, "/") ? MIME_ODS : mt ? mt : "");
      g_string_append(o, "/>\n");
    }
    xmlFreeDoc(doc);
  } else g_string_append(o, "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.3\">\n");
  if (!g_hash_table_contains(seen, "/")) g_string_append(o, " <manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.3\" manifest:media-type=\"" MIME_ODS "\"/>\n");
  GHashTableIter it;
  gpointer key;
  g_hash_table_iter_init(&it, x->charts);
  while (g_hash_table_iter_next(&it, &key, NULL)) {
    char *dir = g_strndup(key, strrchr(key, '/') - (char *)key + 1);
    if (!g_hash_table_contains(seen, dir)) g_string_append_printf(o, " <manifest:file-entry manifest:full-path=\"%s\" manifest:media-type=\"application/vnd.oasis.opendocument.chart\"/>\n", dir);
    g_free(dir);
  }
  for (guint i = 0; i < x->pkg->names->len; i++) {
    const char *p = x->pkg->names->pdata[i];
    if (!strcmp(p, "mimetype") || g_str_has_prefix(p, "META-INF/") || g_hash_table_contains(seen, p) || !ods_pkg_get(x->pkg, p)) continue;
    g_string_append(o, " <manifest:file-entry");
    put_attr(o, "manifest:full-path", p);
    put_attr(o, "manifest:media-type", media_type(p));
    g_string_append(o, "/>\n");
  }
  g_string_append(o, "</manifest:manifest>\n");
  g_hash_table_destroy(seen);
  g_free(ver);
  ods_pkg_put(x->pkg, "META-INF/manifest.xml", g_string_free_to_bytes(o));
  if (ods_pkg_get(x->pkg, "mimetype")) ods_pkg_put(x->pkg, "mimetype", g_bytes_new_static(MIME_ODS, strlen(MIME_ODS)));
}

static void fresh_package(Out *x) {
  ShBook *b = x->book;
  GString *o = g_string_new(XML_DECL "<office:document-content");
  for (guint i = 0; i < G_N_ELEMENTS(ns_list); i++) g_string_append_printf(o, " xmlns:%s=\"%s\"", ns_list[i][0], ns_list[i][1]);
  g_string_append(o, " office:version=\"1.3\"><office:automatic-styles/><office:body><office:spreadsheet>"
                     "<table:calculation-settings table:automatic-find-labels=\"false\" table:case-sensitive=\"false\" table:use-regular-expressions=\"false\" table:use-wildcards=\"true\"");
  g_string_append(o, b->date1904 ? "><table:null-date table:date-value=\"1904-01-01\"/></table:calculation-settings>" : "/>");
  g_string_append(o, "</office:spreadsheet></office:body></office:document-content>");
  ods_pkg_put(x->pkg, "mimetype", g_bytes_new_static(MIME_ODS, strlen(MIME_ODS)));
  ods_pkg_put(x->pkg, "content.xml", g_string_free_to_bytes(o));

  const ShStyle *s = sh_book_get_style(b, 0);
  const char *font = s->font ? s->font : b->def_font ? b->def_font : SH_DEF_FONT;
  float size = s->size > 0 ? s->size : b->def_size > 0 ? b->def_size : SH_DEF_SIZE;
  char pt[16];
  g_ascii_formatd(pt, sizeof pt, "%.4g", size);
  o = g_string_new(XML_DECL "<office:document-styles");
  for (guint i = 0; i < G_N_ELEMENTS(ns_list); i++) g_string_append_printf(o, " xmlns:%s=\"%s\"", ns_list[i][0], ns_list[i][1]);
  g_string_append(o, " office:version=\"1.3\"><office:font-face-decls><style:font-face");
  put_attr(o, "style:name", font);
  char *fam = strchr(font, ' ') ? g_strdup_printf("'%s'", font) : g_strdup(font);
  put_attr(o, "svg:font-family", fam);
  g_free(fam);
  g_string_append(o, "/></office:font-face-decls><office:styles><style:default-style style:family=\"table-cell\"><style:paragraph-properties style:tab-stop-distance=\"1.25cm\"/>"
                     "<style:text-properties");
  put_attr(o, "style:font-name", font);
  g_string_append_printf(o, " fo:font-size=\"%spt\" style:font-size-asian=\"%spt\" style:font-size-complex=\"%spt\"/></style:default-style>", pt, pt, pt);
  g_string_append(o, "</office:styles>"
                     "<office:automatic-styles><style:page-layout style:name=\"pm1\"><style:page-layout-properties fo:margin-top=\"1.9cm\" fo:margin-bottom=\"1.9cm\" "
                     "fo:margin-left=\"1.8cm\" fo:margin-right=\"1.8cm\"/></style:page-layout></office:automatic-styles>"
                     "<office:master-styles><style:master-page style:name=\"Default\" style:page-layout-name=\"pm1\"/></office:master-styles></office:document-styles>");
  ods_pkg_put(x->pkg, "styles.xml", g_string_free_to_bytes(o));
  static const char meta[] = XML_DECL "<office:document-meta xmlns:office=\"" NS_OFFICE "\" xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\" "
    "office:version=\"1.3\"><office:meta/></office:document-meta>";
  ods_pkg_put(x->pkg, "meta.xml", g_bytes_new_static(meta, strlen(meta)));
}

static GHashTable *style_nodes(xmlNodePtr root) {
  static const char *const fam[][2] = {{"table-cell", "c"}, {"table-row", "r"}, {"table-column", "k"}, {"table", "t"}};
  GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  OD_XML_FOREACH(s, od_xml_child(root, "automatic-styles")) {
    const char *f = ods_attr(s, "family"), *n = ods_attr(s, "name");
    for (guint i = 0; f && n && i < G_N_ELEMENTS(fam); i++) if (!strcmp(f, fam[i][0])) g_hash_table_replace(h, g_strdup_printf("%s:%s", fam[i][1], n), s);
  }
  return h;
}

static gboolean contains(GBytes *b, const char *s) {
  gsize n;
  const char *d = b ? g_bytes_get_data(b, &n) : NULL;
  return d && g_strstr_len(d, n, s);
}

static void open_tag(GString *o, xmlNodePtr n, Out *x) {
  xmlNodePtr kids = n->children;
  n->children = NULL;
  OUT_DUMP(x, o, n);
  n->children = kids;
  g_string_truncate(o, o->len - 2);
  g_string_append_c(o, '>');
}

static void shift_charts(Out *x) {
  const char *keep = x->home;
  x->home = NULL;
  for (guint i = 0; i < x->pkg->names->len; i++) {
    const char *p = x->pkg->names->pdata[i];
    if (!g_str_has_suffix(p, "/content.xml") || g_hash_table_contains(x->charts, p)) continue;
    GBytes *b = ods_pkg_get(x->pkg, p);
    if (!contains(b, "chart:chart")) continue;
    xmlDocPtr doc = od_xml_parse(b);
    if (!doc) continue;
    GString *o = g_string_new(XML_DECL);
    OUT_DUMP(x, o, xmlDocGetRootElement(doc));
    xmlFreeDoc(doc);
    ods_pkg_put(x->pkg, p, g_string_free_to_bytes(o));
  }
  x->home = keep;
}

static GBytes *assemble(Out *x, xmlNodePtr root, const GString *tables) {
  static const char *const after[] = {"named-expressions", "database-ranges", "data-pilot-tables", "consolidation", "dde-links"};
  xmlNodePtr body = od_xml_child(root, "body"), ss = od_xml_child(body, "spreadsheet");
  GString *o = g_string_sized_new(tables->len + x->autos->len + 4096);
  GString *db = g_string_new(NULL), *nm = g_string_new(NULL);
  xmlNodePtr epi[G_N_ELEMENTS(after)] = {NULL};
  x->home = NULL;
  OD_XML_FOREACH(c, ss) for (guint i = 0; i < G_N_ELEMENTS(after); i++) if (od_xml_is(c, after[i]) && !epi[i]) epi[i] = c;
  write_names(x, nm, epi[0], -1, NULL);
  write_databases(x, db, epi[1]);
  g_string_append(o, XML_DECL);
  g_string_append(o, x->root_tag);
  gboolean autos = FALSE;
  OD_XML_FOREACH(c, root) {
    gboolean is_auto = od_xml_is(c, "automatic-styles");
    if (!autos && (is_auto || c == body)) {
      autos = TRUE;
      g_string_append(o, "<office:automatic-styles>");
      if (is_auto) OD_XML_FOREACH(s, c) OUT_DUMP(x, o, s);
      g_string_append_len(o, x->data->str, x->data->len);
      g_string_append_len(o, x->autos->str, x->autos->len);
      g_string_append(o, "</office:automatic-styles>");
      if (is_auto) continue;
    }
    if (c != body) { OUT_DUMP(x, o, c); continue; }
    open_tag(o, body, x);
    OD_XML_FOREACH(b, body) {
      if (b != ss) { OUT_DUMP(x, o, b); continue; }
      open_tag(o, ss, x);
      gboolean valids = !x->valids->len;
      static const char *const before[] = {"tracked-changes", "variable-decls", "sequence-decls", "user-field-decls", "dde-connection-decls", "alphabetical-index-auto-mark-file", "calculation-settings"};
      OD_XML_FOREACH(k, ss) {
        const char *e = (const char *)k->name;
        if (is_one_of(e, after, G_N_ELEMENTS(after))) continue;
        if (x->moved && !strcmp(e, "tracked-changes")) continue;
        if (!strcmp(e, "content-validations")) {
          g_string_append(o, "<table:content-validations>");
          OD_XML_FOREACH(v, k) OUT_DUMP(x, o, v);
          if (!valids) g_string_append_len(o, x->valids->str, x->valids->len);
          valids = TRUE;
          g_string_append(o, "</table:content-validations>");
          continue;
        }
        if (!valids && !is_one_of(e, before, G_N_ELEMENTS(before))) {
          g_string_append_printf(o, "<table:content-validations>%s</table:content-validations>", x->valids->str);
          valids = TRUE;
        }
        OUT_DUMP(x, o, k);
      }
      if (!valids) g_string_append_printf(o, "<table:content-validations>%s</table:content-validations>", x->valids->str);
      g_string_append_len(o, tables->str, tables->len);
      g_string_append_len(o, nm->str, nm->len);
      g_string_append_len(o, db->str, db->len);
      for (guint i = 2; i < G_N_ELEMENTS(after); i++) if (epi[i]) OUT_DUMP(x, o, epi[i]);
      g_string_append_printf(o, "</%s:%s>", ss->ns ? (const char *)ss->ns->prefix : "office", (const char *)ss->name);
    }
    g_string_append(o, "</office:body>");
  }
  g_string_append(o, "</office:document-content>");
  g_string_free(db, TRUE);
  g_string_free(nm, TRUE);
  return g_string_free_to_bytes(o);
}

static gboolean add_pages(Out *x) {
  if (!x->pages_auto || !x->pages_auto->len) return TRUE;
  Content c = {0};
  xmlDocPtr doc = content_open(&c, ods_pkg_get(x->pkg, "styles.xml")) ? od_xml_parse(c.xml) : NULL;
  content_close(&c);
  if (!doc) return FALSE;
  xmlNodePtr root = xmlDocGetRootElement(doc);
  GString *o = g_string_new(XML_DECL);
  gboolean autos = od_xml_child(root, "automatic-styles") != NULL, masters = od_xml_child(root, "master-styles") != NULL;
  open_tag(o, root, x);
  for (xmlNodePtr k = root->children; k; k = k->next) {
    if (k->type != XML_ELEMENT_NODE) continue;
    if (!autos && od_xml_is(k, "master-styles")) { g_string_append_printf(o, "<office:automatic-styles>%s</office:automatic-styles>", x->pages_auto->str); autos = TRUE; }
    if (od_xml_is(k, "automatic-styles") || od_xml_is(k, "master-styles")) {
      gboolean a = od_xml_is(k, "automatic-styles");
      g_string_append_printf(o, "<office:%s>", a ? "automatic-styles" : "master-styles");
      OD_XML_FOREACH(s, k) ods_dump(o, s, NULL, NULL);
      g_string_append_printf(o, "%s</office:%s>", a ? x->pages_auto->str : x->pages_master->str, a ? "automatic-styles" : "master-styles");
      continue;
    }
    ods_dump(o, k, NULL, NULL);
  }
  if (!autos) g_string_append_printf(o, "<office:automatic-styles>%s</office:automatic-styles>", x->pages_auto->str);
  if (!masters) g_string_append_printf(o, "<office:master-styles>%s</office:master-styles>", x->pages_master->str);
  g_string_append_printf(o, "</%s:%s>", root->ns && root->ns->prefix ? (const char *)root->ns->prefix : "office", (const char *)root->name);
  xmlFreeDoc(doc);
  ods_pkg_put(x->pkg, "styles.xml", g_string_free_to_bytes(o));
  return TRUE;
}

static gboolean add_commons(Out *x) {
  if (!x->commons->len) return TRUE;
  GBytes *raw = ods_pkg_get(x->pkg, "styles.xml");
  Content c = {0};
  xmlDocPtr doc = raw && content_open(&c, raw) ? od_xml_parse(c.xml) : NULL;
  content_close(&c);
  if (!doc) return FALSE;
  xmlNodePtr root = xmlDocGetRootElement(doc);
  GString *o = g_string_new(XML_DECL);
  xmlNodePtr st = od_xml_child(root, "styles");
  open_tag(o, root, x);
  for (xmlNodePtr k = root->children; k; k = k->next) {
    if (k->type != XML_ELEMENT_NODE) continue;
    if (!st && !od_xml_is(k, "font-face-decls")) { g_string_append_printf(o, "<office:styles>%s</office:styles>", x->commons->str); st = root; }
    if (k != st) { ods_dump(o, k, NULL, NULL); continue; }
    g_string_append(o, "<office:styles>");
    OD_XML_FOREACH(s, k) ods_dump(o, s, NULL, NULL);
    g_string_append_printf(o, "%s</office:styles>", x->commons->str);
  }
  g_string_append_printf(o, "</%s:%s>", root->ns && root->ns->prefix ? (const char *)root->ns->prefix : "office", (const char *)root->name);
  xmlFreeDoc(doc);
  ods_pkg_put(x->pkg, "styles.xml", g_string_free_to_bytes(o));
  return TRUE;
}

static gboolean has_maps(const OdsSheetKeep *k) {
  for (guint i = 0; i < k->cond_elem->len; i++) if (g_array_index(k->cond_elem, int, i) < 0) return TRUE;
  return FALSE;
}

static gboolean names_equal(ShBook *a, ShBook *b) {
  if (a->names->len != b->names->len) return FALSE;
  for (guint i = 0; i < a->names->len; i++) {
    const ShName *p = a->names->pdata[i], *q = b->names->pdata[i];
    if (p->sheet != q->sheet || !str0(p->name, q->name) || !str0(p->formula, q->formula)) return FALSE;
  }
  return TRUE;
}

static void links_free(gpointer p) {
  Links *l = p;
  g_hash_table_destroy(l->objects);
  g_ptr_array_unref(l->valids);
  g_ptr_array_unref(l->conds);
  g_free(l);
}

static void forget(GPtrArray *was, GPtrArray *now) {
  for (guint i = 0; i < was->len; i++) {
    gboolean alive = FALSE;
    for (guint k = 0; k < now->len && !alive; k++) alive = now->pdata[k] == was->pdata[i];
    if (!alive) was->pdata[i] = NULL;
  }
}

gboolean sh_ods_save(ShBook *book, const char *src_path, const char *path, GError **error) {
  for (guint i = 0; i < book->sheets->len; i++) if (!sh_book_ensure_loaded(book, book->sheets->pdata[i], error)) return FALSE;
  OdsData *data = book->format == SH_FMT_ODS ? book->fmt_data : NULL;
  Out x = {0};
  Content c = {0};
  xmlDocPtr doc = NULL;
  gboolean ok = FALSE, same = FALSE;
  GPtrArray *links = g_ptr_array_new_with_free_func(links_free);
  GHashTable *valid_xml = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  GString *tables = g_string_new(NULL);
  gboolean *regen = g_new0(gboolean, book->sheets->len + 1);
  ShBook *old = NULL;
  x.book = book;
  x.autos = g_string_new(NULL); x.data = g_string_new(NULL); x.commons = g_string_new(NULL); x.valids = g_string_new(NULL);
  x.made = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  x.media = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
  x.charts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  x.sx.book = book;
  x.sx.rename = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  if (data) {
    old = ods_load_bytes(data->file, TRUE, error);
    if (!old) goto out;
    x.old = old;
    x.keep = ((OdsData *)old->fmt_data)->keep;
    x.pkg = ods_pkg_read(data->file);
    for (guint i = 0; i < data->sheets->len && i < old->sheets->len; i++) {
      ShSheet *o = old->sheets->pdata[i], *s = NULL;
      for (guint k = 0; k < book->sheets->len; k++) if (book->sheets->pdata[k] == data->sheets->pdata[i]) s = book->sheets->pdata[k];
      if (!s || strcmp(s->name, o->name)) g_hash_table_insert(x.sx.rename, g_strdup(o->name), g_strdup(s ? s->name : ""));
    }
  } else {
    x.pkg = ods_pkg_new();
    fresh_package(&x);
  }
  for (guint i = 0; i < book->ops->len; i++) x.moved |= old_index(data, g_array_index(book->ops, ShShift, i).sheet) >= 0;
  x.moved |= g_hash_table_size(x.sx.rename) > 0;

  if (!content_open(&c, ods_pkg_get(x.pkg, "content.xml"))) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Не удалось разобрать исходный файл"));
    goto out;
  }
  gsize len;
  const char *d = g_bytes_get_data(c.xml, &len);
  x.root_tag = g_strndup(d + c.root_a, c.root_b - c.root_a);
  GPtrArray *own = g_ptr_array_new();
  for (guint i = 0; i < c.tables->len; i++) if (!g_array_index(c.tables, Span, i).external) g_ptr_array_add(own, &g_array_index(c.tables, Span, i));

  for (guint i = 0; old && i < x.keep->sheets->len; i++) {
    ShSheet *o = old->sheets->pdata[i];
    Links *l = g_new0(Links, 1);
    l->objects = g_hash_table_new(g_direct_hash, g_direct_equal);
    const GPtrArray *sp = ((OdsSheetKeep *)x.keep->sheets->pdata[i])->shapes;
    for (guint k = 0; k < sp->len; k++) if (((OdsShape *)sp->pdata[k])->obj >= 0) g_hash_table_insert(l->objects, sp->pdata[k], o->x->objects->pdata[((OdsShape *)sp->pdata[k])->obj]);
    l->valids = g_ptr_array_copy(o->x->valids, NULL, NULL);
    l->conds = g_ptr_array_copy(o->x->conds, NULL, NULL);
    g_ptr_array_set_free_func(l->valids, NULL);
    g_ptr_array_set_free_func(l->conds, NULL);
    g_ptr_array_add(links, l);
  }
  for (guint i = 0; old && i < book->ops->len; i++) {
    const ShShift *op = &g_array_index(book->ops, ShShift, i);
    int k = old_index(data, op->sheet);
    if (k >= 0 && k < (int)old->sheets->len && op->n) shift_book(old, old->sheets->pdata[k], op->rows, op->at, op->n);
  }
  for (guint i = 0; old && i < links->len; i++) {
    Links *l = links->pdata[i];
    ShSheet *o = old->sheets->pdata[i];
    forget(l->valids, o->x->valids);
    forget(l->conds, o->x->conds);
  }

  gboolean any = FALSE;
  for (guint i = 0; i < book->sheets->len; i++) {
    ShSheet *s = book->sheets->pdata[i];
    int k = old_index(data, s);
    if (k < 0 || k >= (int)own->len || k >= (int)links->len) { regen[i] = TRUE; any = TRUE; continue; }
    regen[i] = x.moved || s->dirty || !values_same(book, s, old, old->sheets->pdata[k]);
    any |= regen[i];
  }
  gboolean names = !data || !names_equal(book, old);
  for (guint i = 0; i < book->sheets->len; i++) {
    int k = old_index(data, book->sheets->pdata[i]);
    if (names) regen[i] = TRUE;
    if (any && k >= 0 && k < (int)links->len && has_maps(x.keep->sheets->pdata[k])) regen[i] = TRUE;
  }
  ShSheet *act = sh_book_sheet(book, book->active);
  if (data && !any && !names && act && old_index(data, act) == old->active && book->sheets->len == old->sheets->len) same = TRUE;

  if (same) {
    gsize n;
    const void *raw = g_bytes_get_data(data->file, &n);
    ok = od_write_file_atomic(path, raw, n, error);
    g_ptr_array_free(own, TRUE);
    goto out;
  }

  do g_snprintf(x.prefix, sizeof x.prefix, "od%d_", ++x.n_valid);
  while (contains(c.xml, x.prefix) || contains(ods_pkg_get(x.pkg, "styles.xml"), x.prefix));
  x.n_valid = 0;
  x.has_default = contains(ods_pkg_get(x.pkg, "styles.xml"), "style:name=\"Default\" style:family=\"table-cell\"");
  if (!x.has_default && data) {
    xmlDocPtr sd = od_xml_parse(ods_pkg_get(x.pkg, "styles.xml"));
    OD_XML_FOREACH(s, od_xml_child(sd ? xmlDocGetRootElement(sd) : NULL, "styles"))
      if (od_xml_is(s, "style") && !g_strcmp0(ods_attr(s, "name"), "Default") && !g_strcmp0(ods_attr(s, "family"), "table-cell")) x.has_default = TRUE;
    if (sd) xmlFreeDoc(sd);
  }

  GString *sk = g_string_new(NULL);
  gsize at = 0;
  for (guint i = 0; i < c.tables->len; i++) {
    Span *s = &g_array_index(c.tables, Span, i);
    g_string_append_len(sk, d + at, s->a - at);
    at = s->b;
  }
  g_string_append_len(sk, d + at, len - at);
  GBytes *sb = g_string_free_to_bytes(sk);
  doc = od_xml_parse(sb);
  g_bytes_unref(sb);
  xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL, ss = od_xml_child(od_xml_child(root, "body"), "spreadsheet");
  ok = ss != NULL;
  if (ok) {
    x.nodes = style_nodes(root);
    OD_XML_FOREACH(v, od_xml_child(ss, "content-validations")) {
      const char *n = ods_attr(v, "name");
      if (!n) continue;
      GString *t = g_string_new(NULL);
      ods_dump(t, v, NULL, NULL);
      g_hash_table_replace(valid_xml, g_strdup(n), g_string_free(t, FALSE));
    }
    if (!data) { out_default_style(&x); x.has_default = TRUE; }
    for (guint i = 0; ok && i < book->sheets->len; i++) {
      int k = old_index(data, book->sheets->pdata[i]);
      const Span *s = k >= 0 && k < (int)own->len && k < (int)links->len ? own->pdata[k] : NULL;
      if (!regen[i]) { g_string_append_len(tables, d + s->a, s->b - s->a); continue; }
      x.home = s ? ((ShSheet *)((OdsData *)old->fmt_data)->sheets->pdata[k])->name : NULL;
      ok = write_table(&x, tables, i, s ? old->sheets->pdata[k] : NULL, s ? x.keep->sheets->pdata[k] : NULL, s ? links->pdata[k] : NULL, valid_xml,
                       s ? d + s->a : NULL, s ? s->b - s->a : 0);
    }
    for (guint i = 0; i < c.tables->len; i++) {
      Span *s = &g_array_index(c.tables, Span, i);
      if (s->external) g_string_append_len(tables, d + s->a, s->b - s->a);
    }
  }
  g_ptr_array_free(own, TRUE);
  if (ok) {
    GBytes *content = assemble(&x, root, tables);
    ods_pkg_put(x.pkg, "content.xml", content);
    if (x.moved) shift_charts(&x);
    ok = add_pages(&x) && add_commons(&x);
    write_settings(&x, old);
    ods_pkg_put(x.pkg, "META-INF/documentsignatures.xml", NULL);
    ods_pkg_put(x.pkg, "META-INF/macrosignatures.xml", NULL);
    write_manifest(&x);
  }
  if (!ok) g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Не удалось собрать файл ODS из исходного"));
  else ok = ods_pkg_write(x.pkg, path, error);

out:
  if (doc) xmlFreeDoc(doc);
  if (x.sdoc) xmlFreeDoc(x.sdoc);
  if (x.pages_auto) { g_string_free(x.pages_auto, TRUE); g_string_free(x.pages_master, TRUE); }
  content_close(&c);
  if (x.nodes) g_hash_table_destroy(x.nodes);
  if (x.pkg) ods_pkg_free(x.pkg);
  if (old) sh_book_free(old);
  g_ptr_array_free(links, TRUE);
  g_hash_table_destroy(valid_xml);
  g_hash_table_destroy(x.made);
  g_hash_table_destroy(x.media);
  g_hash_table_destroy(x.charts);
  g_hash_table_destroy(x.sx.rename);
  g_string_free(x.autos, TRUE); g_string_free(x.data, TRUE); g_string_free(x.commons, TRUE); g_string_free(x.valids, TRUE);
  g_string_free(tables, TRUE);
  g_free(x.root_tag);
  g_free(regen);
  return ok;
}

static void add_loss(GString *o, const char *what) { g_string_append_printf(o, "%s%s", o->len ? ", " : "", what); }

gboolean sh_ods_lossy(ShBook *book, const char **what) {
  GString *o = g_string_new(NULL);
  if (book->format == SH_FMT_ODS && book->fmt_data) {
    OdsPkg *p = ods_pkg_read(((OdsData *)book->fmt_data)->file);
    if (p && (ods_pkg_get(p, "META-INF/documentsignatures.xml") || ods_pkg_get(p, "META-INF/macrosignatures.xml"))) add_loss(o, _("цифровая подпись"));
    if (p && book->ops->len && contains(ods_pkg_get(p, "content.xml"), "<table:tracked-changes")) add_loss(o, _("журнал изменений"));
    if (p) ods_pkg_free(p);
  } else {
    gboolean charts = FALSE, tables = FALSE, filters = FALSE;
    for (guint i = 0; i < book->sheets->len; i++) {
      const ShExtras *x = ((ShSheet *)book->sheets->pdata[i])->x;
      tables |= x->tables->len > 0;
      for (guint k = 0; k < x->objects->len; k++) {
        const ShObject *ob = x->objects->pdata[k];
        ShChartSpec *c = ob->kind == SH_OBJ_CHART && ob->media ? sh_chart_spec(book, book->sheets->pdata[i], ob->media->bytes) : NULL;
        charts |= ob->kind == SH_OBJ_CHART && !c;
        sh_chart_spec_free(c);
      }
      for (guint k = 0; x->filter && k < x->filter->cols->len; k++) filters |= ((ShFilterCol *)x->filter->cols->pdata[k])->raw != NULL;
    }
    if (charts) add_loss(o, _("сложные диаграммы (станут картинками)"));
    if (tables) add_loss(o, _("оформление таблиц"));
    if (filters) add_loss(o, _("часть условий фильтра"));
    if (sh_book_has_cell_pictures(book)) add_loss(o, _("рисунки внутри ячеек"));
    if (sh_book_has_data_tables(book)) add_loss(o, _("таблицы данных «что если» (останутся значения)"));
  }
  gboolean lossy = o->len > 0;
  if (what) *what = lossy ? g_intern_string(o->str) : NULL;
  g_string_free(o, TRUE);
  return lossy;
}

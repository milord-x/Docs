#include "xlsx-priv.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

void xl_escape(GString *o, const char *s, gboolean attr) {
  for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
    switch (*p) {
    case '&': g_string_append(o, "&amp;"); break;
    case '<': g_string_append(o, "&lt;"); break;
    case '>': g_string_append(o, "&gt;"); break;
    case '"': if (attr) g_string_append(o, "&quot;"); else g_string_append_c(o, '"'); break;
    case '\r': g_string_append(o, "_x000D_"); break;
    case '\n': if (attr) g_string_append(o, "&#10;"); else g_string_append_c(o, '\n'); break;
    case '\t': g_string_append_c(o, '\t'); break;
    default:
      if (*p < 0x20) g_string_append_printf(o, "_x%04X_", *p);
      else g_string_append_c(o, *p);
    }
  }
}

void xl_number(GString *o, double v) {
  char buf[40];
  if (!isfinite(v)) v = 0;
  g_ascii_formatd(buf, sizeof buf, "%.15g", v);
  if (g_ascii_strtod(buf, NULL) != v) g_ascii_formatd(buf, sizeof buf, "%.17g", v);
  g_string_append(o, buf);
}

typedef struct {
  GHashTable *sst_ix;
  GPtrArray *sst_new;
  int sst_base;
} SstWriter;

static int sst_index(SstWriter *w, const char *s) {
  gpointer v = g_hash_table_lookup(w->sst_ix, s);
  if (v) return GPOINTER_TO_INT(v) - 1;
  int idx = w->sst_base + w->sst_new->len;
  g_ptr_array_add(w->sst_new, (gpointer)s);
  g_hash_table_insert(w->sst_ix, (gpointer)s, GINT_TO_POINTER(idx + 1));
  return idx;
}

static const ShDataTable *dtable_at(ShSheet *sh, int r, int c) {
  for (guint i = 0; sh->x->dtables && i < sh->x->dtables->len; i++) {
    const ShDataTable *t = &g_array_index(sh->x->dtables, ShDataTable, i);
    if (t->ref.r1 == r && t->ref.c1 == c) return t;
  }
  return NULL;
}

static void dtable_xml(GString *o, const ShDataTable *t) {
  char *ref = xl_range_text(&t->ref), *a = sh_ref_name(t->r1, t->c1), *b = t->r2 >= 0 ? sh_ref_name(t->r2, t->c2) : NULL;
  g_string_append_printf(o, "<f t=\"dataTable\" ref=\"%s\" dt2D=\"%d\" dtr=\"%d\"%s%s r1=\"%s\"", ref, t->two, t->row,
                         t->del1 ? " del1=\"1\"" : "", t->del2 ? " del2=\"1\"" : "", a);
  if (b) g_string_append_printf(o, " r2=\"%s\"", b);
  g_string_append(o, "/>");
  g_free(ref); g_free(a); g_free(b);
}

static void write_sheet_data(GString *o, ShBook *book, ShSheet *sh, SstWriter *sst, int dyn_cm) {
  char colname[8];
  gboolean keep_values = sh->part != NULL;
  for (guint r = 0; r < sh->rows->len; r++) {
    ShRow *row = &g_array_index(sh->rows, ShRow, r);
    float h = row->height > 0 ? row->height : row->auto_h;
    if (!row->n && !row->hidden && h <= 0 && !row->outline && !row->style) continue;
    g_string_append_printf(o, "<row r=\"%u\"", r + 1);
    if (row->style) g_string_append_printf(o, " s=\"%u\" customFormat=\"1\"", row->style);
    if (h > 0) {
      g_string_append(o, " ht=\"");
      xl_number(o, round(h * 72.0 / 96.0 * 4) / 4);
      g_string_append(o, "\"");
      if (row->custom) g_string_append(o, " customHeight=\"1\"");
    }
    if (row->hidden) g_string_append(o, " hidden=\"1\"");
    if (row->outline & 7) g_string_append_printf(o, " outlineLevel=\"%d\"", row->outline & 7);
    if (row->outline & 0x80) g_string_append(o, " collapsed=\"1\"");
    if (!row->n) { g_string_append(o, "/>"); continue; }
    g_string_append_c(o, '>');
    for (guint i = 0; i < row->n; i++) {
      ShCell *c = &row->cells[i];
      sh_col_name(c->col, colname);
      const char *f = (c->flags & SH_CELL_FORMULA) ? sh_formula(sh, r, c->col) : NULL;
      const ShDataTable *dt = sh->x->dtables ? dtable_at(sh, r, c->col) : NULL;
      if (c->type == SH_EMPTY && !f && !dt) {
        guint32 around = row->style ? row->style : c->col < sh->cols->len ? g_array_index(sh->cols, ShCol, c->col).style : 0;
        if (c->style) g_string_append_printf(o, "<c r=\"%s%u\" s=\"%u\"/>", colname, r + 1, c->style);
        else if (around) g_string_append_printf(o, "<c r=\"%s%u\"/>", colname, r + 1);
        continue;
      }
      g_string_append_printf(o, "<c r=\"%s%u\"", colname, r + 1);
      if (c->style) g_string_append_printf(o, " s=\"%u\"", c->style);
      switch (c->type) {
      case SH_STR: g_string_append(o, f ? " t=\"str\"" : " t=\"s\""); break;
      case SH_BOOL: g_string_append(o, " t=\"b\""); break;
      case SH_ERR: g_string_append(o, " t=\"e\""); break;
      default: break;
      }
      const ShRichValue *rv = keep_values && (c->type == SH_STR || c->type == SH_ERR) ? sh_rich_value(book, c->v.str) : NULL;
      if (rv) g_string_append_printf(o, " vm=\"%d\"", rv->vm);
      if (dyn_cm && f && (c->flags & SH_CELL_ARRAY) && (c->flags & SH_CELL_DYN)) g_string_append_printf(o, " cm=\"%d\"", dyn_cm);
      g_string_append_c(o, '>');
      if (dt && !f) dtable_xml(o, dt);
      if (f) {
        const ShRange *ref = sh_array_ref(sh, r, c->col);
        if (ref) {
          ShRange a = {r, c->col, MAX(ref->r2, (int)r), MAX(ref->c2, c->col)};
          char *t = xl_range_text(&a);
          g_string_append_printf(o, "<f t=\"array\" ref=\"%s\">", t);
          g_free(t);
        } else g_string_append(o, "<f>");
        char *xf = sh_formula_to_xlsx(f);
        xl_escape(o, xf, FALSE);
        g_free(xf);
        g_string_append(o, "</f>");
      }
      switch (c->type) {
      case SH_NUM: g_string_append(o, "<v>"); xl_number(o, c->v.num); g_string_append(o, "</v>"); break;
      case SH_BOOL: g_string_append_printf(o, "<v>%d</v>", c->v.num != 0); break;
      case SH_ERR: g_string_append(o, "<v>"); xl_escape(o, c->v.str, FALSE); g_string_append(o, "</v>"); break;
      case SH_STR:
        if (f) { g_string_append(o, "<v>"); xl_escape(o, c->v.str, FALSE); g_string_append(o, "</v>"); }
        else g_string_append_printf(o, "<v>%d</v>", sst_index(sst, c->v.str));
        break;
      default: break;
      }
      g_string_append(o, "</c>");
    }
    g_string_append(o, "</row>");
  }
}

static void write_cols(GString *o, ShSheet *sh) {
  gboolean any = FALSE;
  for (guint c = 0; c < sh->cols->len;) {
    ShCol *cl = &g_array_index(sh->cols, ShCol, c);
    guint e = c;
    while (e + 1 < sh->cols->len) {
      ShCol *n = &g_array_index(sh->cols, ShCol, e + 1);
      if (n->width != cl->width || n->hidden != cl->hidden || n->style != cl->style || n->outline != cl->outline) break;
      e++;
    }
    if (cl->width > 0 || cl->hidden || cl->style || cl->outline) {
      if (!any) g_string_append(o, "<cols>");
      any = TRUE;
      double w = (cl->width > 0 ? cl->width : sh->def_col_w) / 7.0;
      g_string_append_printf(o, "<col min=\"%u\" max=\"%u\" width=\"", c + 1, e + 1);
      xl_number(o, round(w * 256) / 256);
      g_string_append(o, "\"");
      if (cl->width > 0) g_string_append(o, " customWidth=\"1\"");
      if (cl->hidden) g_string_append(o, " hidden=\"1\"");
      if (cl->style) g_string_append_printf(o, " style=\"%u\"", cl->style);
      if (cl->outline & 7) g_string_append_printf(o, " outlineLevel=\"%d\"", cl->outline & 7);
      if (cl->outline & 0x80) g_string_append(o, " collapsed=\"1\"");
      g_string_append(o, "/>");
    }
    c = e + 1;
  }
  if (any && sh->tail_max > (int)sh->cols->len) {
    const ShCol *t = &sh->tail;
    g_string_append_printf(o, "<col min=\"%u\" max=\"%d\" width=\"", sh->cols->len + 1, sh->tail_max);
    xl_number(o, round((t->width > 0 ? t->width : sh->def_col_w) / 7.0 * 256) / 256);
    g_string_append_printf(o, "\"%s%s", t->width > 0 ? " customWidth=\"1\"" : "", t->hidden ? " hidden=\"1\"" : "");
    if (t->style) g_string_append_printf(o, " style=\"%u\"", t->style);
    g_string_append(o, "/>");
  }
  if (any) g_string_append(o, "</cols>");
}

static void write_merges(GString *o, ShSheet *sh) {
  if (!sh->merges->len) return;
  g_string_append_printf(o, "<mergeCells count=\"%u\">", sh->merges->len);
  for (guint i = 0; i < sh->merges->len; i++) {
    ShRange *m = &g_array_index(sh->merges, ShRange, i);
    char a[8], b[8];
    sh_col_name(m->c1, a);
    sh_col_name(m->c2, b);
    g_string_append_printf(o, "<mergeCell ref=\"%s%d:%s%d\"/>", a, m->r1 + 1, b, m->r2 + 1);
  }
  g_string_append(o, "</mergeCells>");
}

static char *dimension_ref(ShSheet *sh) {
  int rows, cols;
  sh_sheet_used(sh, &rows, &cols);
  if (!rows || !cols) return g_strdup("A1");
  char b[8];
  sh_col_name(cols - 1, b);
  return g_strdup_printf("A1:%s%d", b, rows);
}

static void color_attr(GString *o, const char *tag, guint32 c) {
  g_string_append_printf(o, "<%s rgb=\"FF%06X\"/>", tag, c & 0xFFFFFF);
}

static void font_xml(GString *o, ShBook *book, const ShStyle *st) {
  g_string_append(o, "<font>");
  if (st->bold) g_string_append(o, "<b/>");
  if (st->italic) g_string_append(o, "<i/>");
  if (st->strike) g_string_append(o, "<strike/>");
  if (st->underline) g_string_append(o, "<u/>");
  g_string_append(o, "<sz val=\"");
  xl_number(o, st->size > 0 ? st->size : book->def_size);
  g_string_append(o, "\"/>");
  if (st->color) color_attr(o, "color", st->color);
  g_string_append(o, "<name val=\"");
  xl_escape(o, st->font ? st->font : book->def_font, TRUE);
  g_string_append(o, "\"/><family val=\"2\"/></font>");
}

static void fill_xml(GString *o, guint32 fill) {
  g_string_append(o, "<fill><patternFill patternType=\"solid\">");
  color_attr(o, "fgColor", fill);
  g_string_append(o, "<bgColor indexed=\"64\"/></patternFill></fill>");
}

static const char *border_name(int b) {
  static const char *n[] = {NULL, "thin", "medium", "thick", "dashed", "dotted", "double", "hair"};
  return b > 0 && b < 8 ? n[b] : NULL;
}

static void border_xml(GString *o, const ShStyle *st) {
  static const char *sides[] = {"left", "right", "top", "bottom"};
  static const int map[] = {SH_SIDE_L, SH_SIDE_R, SH_SIDE_T, SH_SIDE_B};
  g_string_append(o, "<border>");
  for (int i = 0; i < 4; i++) {
    int s = map[i];
    const char *bn = border_name(st->border[s]);
    if (!bn) { g_string_append_printf(o, "<%s/>", sides[i]); continue; }
    g_string_append_printf(o, "<%s style=\"%s\">", sides[i], bn);
    if (st->bcolor[s]) color_attr(o, "color", st->bcolor[s]);
    else g_string_append(o, "<color indexed=\"64\"/>");
    g_string_append_printf(o, "</%s>", sides[i]);
  }
  g_string_append(o, "<diagonal/></border>");
}

static const char *halign_name(int h) {
  switch (h) {
  case SH_HA_LEFT: return "left";
  case SH_HA_CENTER: return "center";
  case SH_HA_RIGHT: return "right";
  case SH_HA_FILL: return "fill";
  case SH_HA_JUSTIFY: return "justify";
  case SH_HA_CENTER_SEL: return "centerContinuous";
  default: return NULL;
  }
}

static void xf_xml(GString *o, const ShStyle *st, int numfmt, int font, int fill, int border) {
  g_string_append_printf(o, "<xf numFmtId=\"%d\" fontId=\"%d\" fillId=\"%d\" borderId=\"%d\" xfId=\"0\"", numfmt, font, fill, border);
  if (numfmt) g_string_append(o, " applyNumberFormat=\"1\"");
  if (font) g_string_append(o, " applyFont=\"1\"");
  if (fill) g_string_append(o, " applyFill=\"1\"");
  if (border) g_string_append(o, " applyBorder=\"1\"");
  gboolean al = st->halign || st->valign || st->wrap || st->indent || st->rotation;
  if (!al) { g_string_append(o, "/>"); return; }
  g_string_append(o, " applyAlignment=\"1\"><alignment");
  const char *h = halign_name(st->halign);
  if (h) g_string_append_printf(o, " horizontal=\"%s\"", h);
  if (st->valign == SH_VA_CENTER) g_string_append(o, " vertical=\"center\"");
  else if (st->valign == SH_VA_TOP) g_string_append(o, " vertical=\"top\"");
  if (st->wrap) g_string_append(o, " wrapText=\"1\"");
  if (st->indent) g_string_append_printf(o, " indent=\"%d\"", st->indent);
  if (st->rotation) g_string_append_printf(o, " textRotation=\"%d\"", st->rotation);
  g_string_append(o, "/></xf>");
}

static int numfmt_id(GHashTable *code_ids, GString *new_fmts, int *next_id, const char *code) {
  if (!code || !g_ascii_strcasecmp(code, "General")) return 0;
  gpointer v = g_hash_table_lookup(code_ids, code);
  if (v) return GPOINTER_TO_INT(v);
  for (int i = 1; i < 50; i++) {
    const char *b = sh_builtin_numfmt(i);
    if (b && !strcmp(b, code)) {
      g_hash_table_insert(code_ids, (gpointer)code, GINT_TO_POINTER(i));
      return i;
    }
  }
  int id = (*next_id)++;
  g_hash_table_insert(code_ids, (gpointer)code, GINT_TO_POINTER(id));
  g_string_append_printf(new_fmts, "<numFmt numFmtId=\"%d\" formatCode=\"", id);
  xl_escape(new_fmts, code, TRUE);
  g_string_append(new_fmts, "\"/>");
  return id;
}

static GBytes *fresh_styles(ShBook *book, const char *dxfs, int n_dxfs) {
  GHashTable *code_ids = g_hash_table_new(g_str_hash, g_str_equal);
  GString *fmts = g_string_new(NULL), *fonts = g_string_new(NULL), *fills = g_string_new(NULL),
          *borders = g_string_new(NULL), *xfs = g_string_new(NULL);
  GHashTable *font_ix = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  GHashTable *fill_ix = g_hash_table_new(g_direct_hash, g_direct_equal);
  GHashTable *border_ix = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  int next_fmt = 164, nfonts = 0, nfills = 2, nborders = 0;
  g_string_append(fills, "<fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill>");
  for (guint i = 0; i < book->styles->len; i++) {
    const ShStyle *st = sh_book_get_style(book, i);
    int nf = numfmt_id(code_ids, fmts, &next_fmt, st->numfmt);
    GString *f = g_string_new(NULL);
    font_xml(f, book, st);
    gpointer v;
    int fid;
    if (g_hash_table_lookup_extended(font_ix, f->str, NULL, &v)) fid = GPOINTER_TO_INT(v);
    else { fid = nfonts++; g_string_append(fonts, f->str); g_hash_table_insert(font_ix, g_strdup(f->str), GINT_TO_POINTER(fid)); }
    g_string_free(f, TRUE);
    int flid = 0;
    if (st->fill) {
      if (g_hash_table_lookup_extended(fill_ix, GUINT_TO_POINTER(st->fill), NULL, &v)) flid = GPOINTER_TO_INT(v);
      else { flid = nfills++; fill_xml(fills, st->fill); g_hash_table_insert(fill_ix, GUINT_TO_POINTER(st->fill), GINT_TO_POINTER(flid)); }
    }
    GString *b = g_string_new(NULL);
    border_xml(b, st);
    int bid;
    if (g_hash_table_lookup_extended(border_ix, b->str, NULL, &v)) bid = GPOINTER_TO_INT(v);
    else { bid = nborders++; g_string_append(borders, b->str); g_hash_table_insert(border_ix, g_strdup(b->str), GINT_TO_POINTER(bid)); }
    g_string_free(b, TRUE);
    xf_xml(xfs, st, nf, fid, flid, bid);
  }
  GString *o = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                            "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">");
  if (fmts->len) {
    g_string_append_printf(o, "<numFmts count=\"%u\">%s</numFmts>", g_hash_table_size(code_ids), fmts->str);
  }
  g_string_append_printf(o, "<fonts count=\"%d\">%s</fonts>", nfonts, fonts->str);
  g_string_append_printf(o, "<fills count=\"%d\">%s</fills>", nfills, fills->str);
  g_string_append_printf(o, "<borders count=\"%d\">%s</borders>", nborders, borders->str);
  g_string_append(o, "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>");
  g_string_append_printf(o, "<cellXfs count=\"%u\">%s</cellXfs>", book->styles->len, xfs->str);
  g_string_append(o, "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>");
  g_string_append_printf(o, "<dxfs count=\"%d\">%s</dxfs><tableStyles count=\"0\"/></styleSheet>", n_dxfs, dxfs);
  if (fmts->len) {
    int custom = 0;
    for (const char *p = fmts->str; (p = strstr(p, "<numFmt ")); p++) custom++;
    char *tag = g_strdup_printf("<numFmts count=\"%u\">", g_hash_table_size(code_ids));
    char *rep = g_strdup_printf("<numFmts count=\"%d\">", custom);
    char *at = strstr(o->str, tag);
    if (at) {
      gsize pos = at - o->str;
      g_string_erase(o, pos, strlen(tag));
      g_string_insert(o, pos, rep);
    }
    g_free(tag); g_free(rep);
  }
  g_hash_table_destroy(code_ids);
  g_hash_table_destroy(font_ix);
  g_hash_table_destroy(fill_ix);
  g_hash_table_destroy(border_ix);
  g_string_free(fmts, TRUE); g_string_free(fonts, TRUE); g_string_free(fills, TRUE);
  g_string_free(borders, TRUE); g_string_free(xfs, TRUE);
  return g_string_free_to_bytes(o);
}

static const char *const font_order[] = {"b", "i", "strike", "condense", "extend", "outline", "shadow", "u", "vertAlign", "sz", "color", "name", "family", "charset", "scheme", NULL};

static xmlNodePtr font_child(xmlNodePtr font, const char *name, gboolean on) {
  xmlNodePtr n = od_xml_child(font, name);
  if (!on) { if (n) { xmlUnlinkNode(n); xmlFreeNode(n); } return NULL; }
  if (n) { while (n->properties) xmlRemoveProp(n->properties); return n; }
  n = xmlNewNode(font->ns, (const xmlChar *)name);
  int at = 0;
  while (font_order[at] && strcmp(font_order[at], name)) at++;
  for (xmlNodePtr c = font->children; c; c = c->next)
    for (int i = at + 1; c->type == XML_ELEMENT_NODE && font_order[i]; i++)
      if (!strcmp((const char *)c->name, font_order[i])) return xmlAddPrevSibling(c, n);
  return xmlAddChild(font, n);
}

static xmlNodePtr nth(xmlNodePtr list, int i) {
  OD_XML_FOREACH(n, list) if (i-- == 0) return n;
  return NULL;
}

static void set_num(xmlNodePtr n, const char *name, double v) {
  char t[40];
  g_ascii_formatd(t, sizeof t, "%.10g", v);
  xmlSetProp(n, (const xmlChar *)name, (const xmlChar *)t);
}

static int add_unique(xmlNodePtr list, xmlNodePtr n, GHashTable *ix) {
  xmlBufferPtr b = xmlBufferCreate();
  xmlNodeDump(b, list->doc, n, 0, 0);
  char *key = g_strdup((const char *)xmlBufferContent(b));
  xmlBufferFree(b);
  gpointer v;
  if (g_hash_table_lookup_extended(ix, key, NULL, &v)) { g_free(key); xmlFreeNode(n); return GPOINTER_TO_INT(v); }
  int id = (int)xmlChildElementCount(list);
  xmlAddChild(list, n);
  g_hash_table_insert(ix, key, GINT_TO_POINTER(id));
  return id;
}

static int add_xml(xmlNodePtr list, GString *xml, GHashTable *ix) {
  xmlNodePtr n = NULL;
  int id = 0;
  if (xmlParseInNodeContext(list, xml->str, xml->len, 0, &n) == XML_ERR_OK && n) {
    if (ix) id = add_unique(list, n, ix);
    else xmlAddChild(list, n);
  }
  g_string_truncate(xml, 0);
  return id;
}

static gboolean derived_xf(ShBook *book, const ShStyle *st, int numfmt, xmlNodePtr nodes[6], GHashTable *fonts, GHashTable *fills) {
  if (st->x_xf < 0 || st->x_xf >= book->n_file_styles || st->x_border < 0) return FALSE;
  const ShStyle *was = sh_book_get_style(book, st->x_xf);
  if (memcmp(st->border, was->border, sizeof st->border) || memcmp(st->bcolor, was->bcolor, sizeof st->bcolor)) return FALSE;
  xmlNodePtr base = nth(nodes[5], st->x_xf), bf = nth(nodes[1], MAX(was->x_font, 0));
  if (!base || !bf) return FALSE;
  xmlNodePtr xf = xmlCopyNode(base, 1);
  if (g_strcmp0(st->numfmt, was->numfmt)) { set_num(xf, "numFmtId", numfmt); set_num(xf, "applyNumberFormat", 1); }
  if (st->bold != was->bold || st->italic != was->italic || st->strike != was->strike || st->underline != was->underline ||
      st->size != was->size || st->color != was->color || st->font != was->font) {
    xmlNodePtr f = xmlCopyNode(bf, 1), n;
    if (st->bold != was->bold) font_child(f, "b", st->bold);
    if (st->italic != was->italic) font_child(f, "i", st->italic);
    if (st->strike != was->strike) font_child(f, "strike", st->strike);
    if (st->underline != was->underline) font_child(f, "u", st->underline);
    if (st->size != was->size) set_num(font_child(f, "sz", TRUE), "val", st->size > 0 ? st->size : book->def_size);
    if (st->color != was->color) {
      char t[12];
      g_snprintf(t, sizeof t, "FF%06X", st->color & 0xFFFFFF);
      n = font_child(f, "color", st->color != 0);
      if (n) xmlSetProp(n, (const xmlChar *)"rgb", (const xmlChar *)t);
    }
    if (st->font != was->font) {
      font_child(f, "scheme", FALSE);
      xmlSetProp(font_child(f, "name", TRUE), (const xmlChar *)"val", (const xmlChar *)(st->font ? st->font : book->def_font));
    }
    set_num(xf, "fontId", add_unique(nodes[1], f, fonts));
    set_num(xf, "applyFont", 1);
  }
  if (st->fill != was->fill) {
    int id = 0;
    if (st->fill) {
      GString *t = g_string_new(NULL);
      fill_xml(t, st->fill);
      id = add_xml(nodes[2], t, fills);
      g_string_free(t, TRUE);
    }
    set_num(xf, "fillId", id);
    set_num(xf, "applyFill", 1);
  }
  if (st->halign != was->halign || st->wrap != was->wrap || st->valign != was->valign || st->indent != was->indent || st->rotation != was->rotation) {
    xmlNodePtr al = od_xml_child(xf, "alignment");
    if (!al) {
      al = xmlNewNode(xf->ns, (const xmlChar *)"alignment");
      if (xf->children) xmlAddPrevSibling(xf->children, al); else xmlAddChild(xf, al);
    }
    if (st->halign != was->halign) {
      const char *h = halign_name(st->halign);
      if (h) xmlSetProp(al, (const xmlChar *)"horizontal", (const xmlChar *)h); else xmlUnsetProp(al, (const xmlChar *)"horizontal");
    }
    if (st->valign != was->valign) xmlSetProp(al, (const xmlChar *)"vertical", (const xmlChar *)(st->valign == SH_VA_TOP ? "top" : st->valign == SH_VA_CENTER ? "center" : "bottom"));
    if (st->wrap != was->wrap) set_num(al, "wrapText", st->wrap);
    if (st->indent != was->indent) set_num(al, "indent", st->indent);
    if (st->rotation != was->rotation) set_num(al, "textRotation", st->rotation);
    set_num(xf, "applyAlignment", 1);
  }
  xmlAddChild(nodes[5], xf);
  return TRUE;
}

static GBytes *patch_styles(ShBook *book, GBytes *orig) {
  xmlDocPtr doc = xl_xml_parse(orig);
  if (!doc) return NULL;
  xmlNodePtr root = xmlDocGetRootElement(doc);
  xmlNsPtr ns = root->ns;
  static const char *order[] = {"numFmts", "fonts", "fills", "borders", "cellStyleXfs", "cellXfs"};
  xmlNodePtr nodes[6];
  for (int i = 0; i < 6; i++) {
    nodes[i] = od_xml_child(root, order[i]);
    if (!nodes[i]) {
      xmlNodePtr n = xmlNewNode(ns, (const xmlChar *)order[i]);
      xmlNodePtr after = NULL;
      for (int j = i - 1; j >= 0 && !after; j--) after = nodes[j];
      if (after) xmlAddNextSibling(after, n);
      else if (root->children) xmlAddPrevSibling(root->children, n);
      else xmlAddChild(root, n);
      nodes[i] = n;
    }
  }
  GHashTable *code_ids = g_hash_table_new(g_str_hash, g_str_equal);
  int next_fmt = 164;
  OD_XML_FOREACH(n, nodes[0]) {
    char *id = od_xml_attr(n, "numFmtId"), *code = od_xml_attr(n, "formatCode");
    if (id && code) {
      int i = atoi(id);
      if (i >= next_fmt) next_fmt = i + 1;
      g_hash_table_insert(code_ids, (gpointer)sh_intern(book, code), GINT_TO_POINTER(i));
    }
    g_free(id); g_free(code);
  }
  GString *fmts = g_string_new(NULL);
  GHashTable *ix[3];
  for (int i = 0; i < 3; i++) ix[i] = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  for (guint i = book->n_file_styles; i < book->styles->len; i++) {
    const ShStyle *st = sh_book_get_style(book, i);
    int nf = numfmt_id(code_ids, fmts, &next_fmt, st->numfmt);
    if (derived_xf(book, st, nf, nodes, ix[0], ix[1])) continue;
    GString *t = g_string_new(NULL);
    font_xml(t, book, st);
    int fid = add_xml(nodes[1], t, ix[0]), flid = 0, bid = st->x_border;
    if (st->fill) { fill_xml(t, st->fill); flid = add_xml(nodes[2], t, ix[1]); }
    if (bid < 0 || bid >= (int)xmlChildElementCount(nodes[3])) { border_xml(t, st); bid = add_xml(nodes[3], t, ix[2]); }
    xf_xml(t, st, nf, fid, flid, bid);
    add_xml(nodes[5], t, NULL);
    g_string_free(t, TRUE);
  }
  if (fmts->len) {
    xmlNodePtr list = NULL;
    if (xmlParseInNodeContext(nodes[0], fmts->str, fmts->len, 0, &list) == XML_ERR_OK && list) xmlAddChildList(nodes[0], list);
  }
  for (int i = 0; i < 6; i++) {
    char cnt[16];
    g_snprintf(cnt, sizeof cnt, "%lu", xmlChildElementCount(nodes[i]));
    xmlSetProp(nodes[i], (const xmlChar *)"count", (const xmlChar *)cnt);
  }
  if (!xmlChildElementCount(nodes[0])) { xmlUnlinkNode(nodes[0]); xmlFreeNode(nodes[0]); }
  GBytes *out = od_xml_dump(doc);
  xmlFreeDoc(doc);
  g_hash_table_destroy(code_ids);
  for (int i = 0; i < 3; i++) g_hash_table_destroy(ix[i]);
  g_string_free(fmts, TRUE);
  return out;
}

static xmlNodePtr first_of(xmlNodePtr root, const char *const *names) {
  for (xmlNodePtr c = root->children; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE) continue;
    for (int i = 0; names[i]; i++) if (!strcmp((const char *)c->name, names[i])) return c;
  }
  return NULL;
}

static void insert_ordered(xmlNodePtr root, xmlNodePtr node, const char *const *before) {
  xmlNodePtr at = first_of(root, before);
  if (at) xmlAddPrevSibling(at, node);
  else xmlAddChild(root, node);
}

static void replace_with_fragment(xmlNodePtr root, const char *name, const char *xml, const char *const *before) {
  xmlNodePtr old = od_xml_child(root, name);
  xmlNodePtr list = NULL;
  if (xml && *xml) {
    if (xmlParseInNodeContext(root, xml, strlen(xml), 0, &list) != XML_ERR_OK) list = NULL;
  }
  if (old) {
    if (list) xmlAddPrevSibling(old, list);
    xmlUnlinkNode(old);
    xmlFreeNode(old);
  } else if (list) insert_ordered(root, list, before);
}

#define SHEETDATA_MARK "OD-SHEETDATA-MARK"

static const char *const order_tail[] = {"sheetData", "sheetCalcPr", "sheetProtection", "protectedRanges", "scenarios", "autoFilter",
  "sortState", "dataConsolidate", "customSheetViews", "mergeCells", "phoneticPr", "conditionalFormatting", "dataValidations",
  "hyperlinks", "printOptions", "pageMargins", "pageSetup", "headerFooter", "rowBreaks", "colBreaks", "customProperties",
  "cellWatches", "ignoredErrors", "smartTags", "drawing", "legacyDrawing", "legacyDrawingHF", "picture", "oleObjects", "controls",
  "webPublishItems", "tableParts", "extLst", NULL};

static const char *const *after(const char *name) {
  for (int i = 0; order_tail[i]; i++) if (!strcmp(order_tail[i], name)) return order_tail + i + 1;
  return order_tail;
}

static void sync_pane(xmlNodePtr root, ShSheet *sh) {
  xmlNodePtr views = od_xml_child(root, "sheetViews"), view = od_xml_child(views, "sheetView"), pane = od_xml_child(view, "pane");
  char *st = pane ? od_xml_attr(pane, "state") : NULL;
  gboolean frozen = st && g_str_has_prefix(st, "frozen"), want = sh->freeze_rows || sh->freeze_cols;
  g_free(st);
  if (!want && !frozen) return;
  if (want && frozen && (int)xl_attr_num(pane, "xSplit", 0) == sh->freeze_cols && (int)xl_attr_num(pane, "ySplit", 0) == sh->freeze_rows) return;
  if (!view) {
    if (!views) {
      views = xmlNewNode(root->ns, (const xmlChar *)"sheetViews");
      xmlNodePtr at = od_xml_child(root, "dimension");
      if (!at) at = od_xml_child(root, "sheetPr");
      if (at) xmlAddNextSibling(at, views);
      else if (root->children) xmlAddPrevSibling(root->children, views);
      else xmlAddChild(root, views);
    }
    view = xmlNewChild(views, views->ns, (const xmlChar *)"sheetView", NULL);
    xmlSetProp(view, (const xmlChar *)"workbookViewId", (const xmlChar *)"0");
  }
  if (pane) { xmlUnlinkNode(pane); xmlFreeNode(pane); }
  for (xmlNodePtr n = view->children, next; n; n = next) {
    next = n->next;
    if (od_xml_is(n, "selection")) { xmlUnlinkNode(n); xmlFreeNode(n); }
  }
  const char *active = sh->freeze_rows && sh->freeze_cols ? "bottomRight" : sh->freeze_rows ? "bottomLeft" : "topRight";
  char t[16], *cur = sh_ref_name(MAX(sh->sel_r, 0), MAX(sh->sel_c, 0));
  xmlNodePtr sel = xmlNewNode(view->ns, (const xmlChar *)"selection");
  if (view->children) xmlAddPrevSibling(view->children, sel); else xmlAddChild(view, sel);
  if (want) xmlSetProp(sel, (const xmlChar *)"pane", (const xmlChar *)active);
  xmlSetProp(sel, (const xmlChar *)"activeCell", (const xmlChar *)cur);
  xmlSetProp(sel, (const xmlChar *)"sqref", (const xmlChar *)cur);
  g_free(cur);
  xmlUnsetProp(view, (const xmlChar *)"topLeftCell");
  if (!want) return;
  char *mode = od_xml_attr(view, "view");
  if (!g_strcmp0(mode, "pageLayout")) xmlUnsetProp(view, (const xmlChar *)"view");
  g_free(mode);
  pane = xmlNewNode(view->ns, (const xmlChar *)"pane");
  xmlAddPrevSibling(sel, pane);
  char *tl = sh_ref_name(sh->freeze_rows, sh->freeze_cols);
  if (sh->freeze_cols) { g_snprintf(t, sizeof t, "%d", sh->freeze_cols); xmlSetProp(pane, (const xmlChar *)"xSplit", (const xmlChar *)t); }
  if (sh->freeze_rows) { g_snprintf(t, sizeof t, "%d", sh->freeze_rows); xmlSetProp(pane, (const xmlChar *)"ySplit", (const xmlChar *)t); }
  xmlSetProp(pane, (const xmlChar *)"topLeftCell", (const xmlChar *)tl);
  xmlSetProp(pane, (const xmlChar *)"activePane", (const xmlChar *)active);
  xmlSetProp(pane, (const xmlChar *)"state", (const xmlChar *)"frozen");
  g_free(tl);
}

static void paper_number(GString *o, const char *name, double v) {
  g_string_append_printf(o, " %s=\"", name);
  xl_number(o, round(v * 10000) / 10000);
  g_string_append_c(o, '"');
}

static void margins_xml(GString *o, const ShPaper *p) {
  static const char *const side[6] = {"left", "right", "top", "bottom", "header", "footer"};
  double m[6];
  if (p->has_margins) memcpy(m, p->margin, sizeof m); else sh_paper_margins(0, m);
  g_string_append(o, "<pageMargins");
  for (int i = 0; i < 6; i++) paper_number(o, side[i], m[i]);
  g_string_append(o, "/>");
}

static void set_attr_int(xmlNodePtr n, const char *name, int v, gboolean keep) {
  char t[16];
  g_snprintf(t, sizeof t, "%d", v);
  if (keep) xmlSetProp(n, (const xmlChar *)name, (const xmlChar *)t);
  else xmlUnsetProp(n, (const xmlChar *)name);
}

static xmlNodePtr sheet_pr(xmlNodePtr root) {
  xmlNodePtr pr = od_xml_child(root, "sheetPr");
  if (pr) return pr;
  pr = xmlNewNode(root->ns, (const xmlChar *)"sheetPr");
  if (root->children) xmlAddPrevSibling(root->children, pr); else xmlAddChild(root, pr);
  return pr;
}

static xmlNodePtr pr_child(xmlNodePtr pr, const char *name) {
  static const char *const order[] = {"tabColor", "outlinePr", "pageSetUpPr", NULL};
  xmlNodePtr n = od_xml_child(pr, name);
  if (n) return n;
  n = xmlNewNode(pr->ns, (const xmlChar *)name);
  int at = 0;
  while (order[at] && strcmp(order[at], name)) at++;
  for (xmlNodePtr c = pr->children; c; c = c->next)
    for (int i = at + 1; c->type == XML_ELEMENT_NODE && order[i]; i++)
      if (!strcmp((const char *)c->name, order[i])) return xmlAddPrevSibling(c, n);
  return xmlAddChild(pr, n);
}

static void sync_paper(xmlNodePtr root, ShSheet *sh) {
  const ShPaper *p = &sh->paper;
  if (sh->tab_changed) {
    xmlNodePtr pr = sheet_pr(root), tc = od_xml_child(pr, "tabColor");
    if (tc) { xmlUnlinkNode(tc); xmlFreeNode(tc); }
    if (sh->tab_color) {
      char t[12];
      g_snprintf(t, sizeof t, "FF%06X", sh->tab_color & 0xFFFFFF);
      xmlSetProp(pr_child(pr, "tabColor"), (const xmlChar *)"rgb", (const xmlChar *)t);
    }
  }
  if (!p->changed) return;
  xmlNodePtr pr = p->fit || od_xml_child(root, "sheetPr") ? sheet_pr(root) : NULL;
  if (pr) {
    xmlNodePtr ps = pr_child(pr, "pageSetUpPr");
    set_attr_int(ps, "fitToPage", 1, p->fit);
    if (!ps->properties) { xmlUnlinkNode(ps); xmlFreeNode(ps); }
  }
  xmlNodePtr po = od_xml_child(root, "printOptions");
  if (!po && (p->grid || p->hcenter || p->vcenter)) {
    po = xmlNewNode(root->ns, (const xmlChar *)"printOptions");
    insert_ordered(root, po, after("printOptions"));
  }
  if (po) {
    set_attr_int(po, "gridLines", 1, p->grid);
    set_attr_int(po, "horizontalCentered", 1, p->hcenter);
    set_attr_int(po, "verticalCentered", 1, p->vcenter);
    if (!po->properties) { xmlUnlinkNode(po); xmlFreeNode(po); }
  }
  GString *m = g_string_new(NULL);
  margins_xml(m, p);
  replace_with_fragment(root, "pageMargins", m->str, after("pageMargins"));
  g_string_free(m, TRUE);
  xmlNodePtr ps = od_xml_child(root, "pageSetup");
  if (!ps) {
    ps = xmlNewNode(root->ns, (const xmlChar *)"pageSetup");
    insert_ordered(root, ps, after("pageSetup"));
  }
  set_attr_int(ps, "paperSize", p->size, p->size > 0);
  set_attr_int(ps, "scale", (int)lround(p->scale * 100), p->scale > 0 && fabs(p->scale - 1) > .005);
  set_attr_int(ps, "fitToWidth", p->fit_w, p->fit && p->fit_w != 1);
  set_attr_int(ps, "fitToHeight", p->fit_h, p->fit && p->fit_h != 1);
  if (p->orient) xmlSetProp(ps, (const xmlChar *)"orientation", (const xmlChar *)(p->orient == SH_ORIENT_LANDSCAPE ? "landscape" : "portrait"));
  else xmlUnsetProp(ps, (const xmlChar *)"orientation");
}

static void paper_xml(GString *o, const ShPaper *p) {
  if (p->grid || p->hcenter || p->vcenter)
    g_string_append_printf(o, "<printOptions%s%s%s/>", p->hcenter ? " horizontalCentered=\"1\"" : "", p->vcenter ? " verticalCentered=\"1\"" : "",
                           p->grid ? " gridLines=\"1\"" : "");
  margins_xml(o, p);
  GString *a = g_string_new(NULL);
  if (p->size > 0) g_string_append_printf(a, " paperSize=\"%d\"", p->size);
  if (p->scale > 0 && fabs(p->scale - 1) > .005) g_string_append_printf(a, " scale=\"%d\"", (int)lround(p->scale * 100));
  if (p->fit && p->fit_w != 1) g_string_append_printf(a, " fitToWidth=\"%d\"", p->fit_w);
  if (p->fit && p->fit_h != 1) g_string_append_printf(a, " fitToHeight=\"%d\"", p->fit_h);
  if (p->orient) g_string_append_printf(a, " orientation=\"%s\"", p->orient == SH_ORIENT_LANDSCAPE ? "landscape" : "portrait");
  if (a->len) g_string_append_printf(o, "<pageSetup%s/>", a->str);
  g_string_free(a, TRUE);
}

static void drop_dead_tables(XlPkg *p, ShSheet *sh, xmlNodePtr root) {
  xmlNodePtr tp = od_xml_child(root, "tableParts");
  if (!tp) return;
  Rels rels;
  xl_rels_load(p->zip, sh->part, &rels);
  for (xmlNodePtr t = tp->children, next; t; t = next) {
    next = t->next;
    char *id = od_xml_attr(t, "id");
    const char *part = id ? g_hash_table_lookup(rels.by_id, id) : NULL;
    if (part && g_hash_table_contains(p->parts, part) && !g_hash_table_lookup(p->parts, part)) {
      xl_pkg_unrelate(p, sh->part, "/table", part);
      xl_pkg_drop(p, part);
      xmlUnlinkNode(t);
      xmlFreeNode(t);
    }
    g_free(id);
  }
  char n[16];
  g_snprintf(n, sizeof n, "%lu", xmlChildElementCount(tp));
  xmlSetProp(tp, (const xmlChar *)"count", (const xmlChar *)n);
  if (!xmlChildElementCount(tp)) { xmlUnlinkNode(tp); xmlFreeNode(tp); }
  xl_rels_free(&rels);
}

static void sync_tables(XlPkg *p, ShSheet *sh) {
  for (guint i = 0; i < sh->x->tables->len; i++) {
    const ShTable *t = sh->x->tables->pdata[i];
    GBytes *b = t->part ? xl_pkg_get(p, t->part) : NULL;
    xmlDocPtr doc = xl_xml_parse(b);
    if (b) g_bytes_unref(b);
    if (!doc) continue;
    xmlNodePtr root = xmlDocGetRootElement(doc), cols = od_xml_child(root, "tableColumns");
    gboolean changed = FALSE;
    if (xmlChildElementCount(cols) == t->cols->len) {
      guint k = 0;
      OD_XML_FOREACH(c, cols) {
        const char *want = t->cols->pdata[k++];
        char *have = od_xml_attr(c, "name");
        if (g_strcmp0(have, want)) { xmlSetProp(c, (const xmlChar *)"name", (const xmlChar *)want); changed = TRUE; }
        g_free(have);
      }
    }
    if (t->filter_changed) {
      static const char *const next[] = {"sortState", "tableColumns", NULL};
      char *fx = t->filter ? xl_filter_xml(t->filter) : NULL;
      replace_with_fragment(root, "autoFilter", fx, next);
      g_free(fx);
      changed = TRUE;
    }
    if (changed) xl_pkg_put(p, t->part, od_xml_dump(doc));
    xmlFreeDoc(doc);
  }
}

static void edit_part(XlPkg *p, const char *part, void (*fn)(xmlNodePtr root, gpointer data), gpointer data) {
  GBytes *b = part ? xl_pkg_get(p, part) : NULL;
  xmlDocPtr doc = xl_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!doc) return;
  fn(xmlDocGetRootElement(doc), data);
  xl_pkg_put(p, part, od_xml_dump(doc));
  xmlFreeDoc(doc);
}

typedef struct { const GPtrArray *notes; GHashTable *moved;  } NoteMove;

static void move_comments(xmlNodePtr root, gpointer data) {
  NoteMove *m = data;
  xmlNodePtr list = od_xml_child(root, "commentList");
  if (xmlChildElementCount(list) != m->notes->len) return;
  guint i = 0;
  OD_XML_FOREACH(c, list) {
    const ShNote *n = m->notes->pdata[i++];
    char *ref = sh_ref_name(n->r, n->c), *old = od_xml_attr(c, "ref");
    if (old) g_hash_table_replace(m->moved, old, ref);
    else g_free(ref);
    xmlSetProp(c, (const xmlChar *)"ref", (const xmlChar *)ref);
  }
}

static void move_threads(xmlNodePtr root, gpointer data) {
  NoteMove *m = data;
  OD_XML_FOREACH(c, root) {
    char *old = od_xml_attr(c, "ref");
    const char *ref = old ? g_hash_table_lookup(m->moved, old) : NULL;
    if (ref) xmlSetProp(c, (const xmlChar *)"ref", (const xmlChar *)ref);
    g_free(old);
  }
}

static void move_note_shapes(xmlNodePtr root, gpointer data) {
  NoteMove *m = data;
  OD_XML_FOREACH(s, root) {
    xmlNodePtr cd = od_xml_is(s, "shape") ? od_xml_child(s, "ClientData") : NULL, rn = od_xml_child(cd, "Row"), cn = od_xml_child(cd, "Column");
    if (!rn || !cn) continue;
    char *rt = od_xml_text(rn), *ct = od_xml_text(cn), *old = sh_ref_name(atoi(rt), atoi(ct));
    const char *ref = g_hash_table_lookup(m->moved, old);
    int r, c;
    if (ref && sh_parse_ref(ref, &r, &c)) {
      char t[16];
      g_snprintf(t, sizeof t, "%d", r);
      xmlNodeSetContent(rn, (const xmlChar *)t);
    }
    g_free(rt); g_free(ct); g_free(old);
  }
}

static void move_notes(XlPkg *p, ShSheet *sh) {
  Rels rels;
  xl_rels_load(p->zip, sh->part, &rels);
  NoteMove m = {sh->x->notes, g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free)};
  edit_part(p, g_hash_table_lookup(rels.by_type, "comments"), move_comments, &m);
  edit_part(p, g_hash_table_lookup(rels.by_type, "threadedComment"), move_threads, &m);
  edit_part(p, g_hash_table_lookup(rels.by_type, "vmlDrawing"), move_note_shapes, &m);
  g_hash_table_destroy(m.moved);
  xl_rels_free(&rels);
}

static GBytes *splice_data(xmlDocPtr doc, GString *data) {
  GBytes *b = od_xml_dump(doc);
  gsize n;
  const char *s = g_bytes_get_data(b, &n), *m = "<!--" SHEETDATA_MARK "-->";
  GString *out = g_string_sized_new(n + data->len);
  const char *mark = g_strstr_len(s, n, m);
  if (mark) {
    g_string_append_len(out, s, mark - s);
    g_string_append_len(out, data->str, data->len);
    mark += strlen(m);
    g_string_append_len(out, mark, s + n - mark);
  } else g_string_append_len(out, s, n);
  g_bytes_unref(b);
  return g_string_free_to_bytes(out);
}

static void patch_sheet(XlPkg *p, ShBook *book, ShSheet *sh, SstWriter *sst, int dyn_cm) {
  GBytes *orig = od_zip_get(p->zip, sh->part);
  xmlDocPtr doc = xl_xml_parse(orig);
  if (orig) g_bytes_unref(orig);
  if (!doc) return;
  xmlNodePtr root = xmlDocGetRootElement(doc);
  xmlNodePtr sd = od_xml_child(root, "sheetData");
  if (sd) {
    xmlNodePtr nsd = xmlNewNode(root->ns, (const xmlChar *)"sheetData");
    xmlAddChild(nsd, xmlNewComment((const xmlChar *)SHEETDATA_MARK));
    xmlReplaceNode(sd, nsd);
    xmlFreeNode(sd);
  }
  xl_shift_sheet(book, sh, root);
  drop_dead_tables(p, sh, root);
  sync_tables(p, sh);
  if (sh->x->notes_changed) move_notes(p, sh);
  gboolean drawn = xl_patch_objects(p, sh->part, book, sh);
  sync_pane(root, sh);
  sync_paper(root, sh);
  GString *data = g_string_sized_new(1 << 16), *cols = g_string_new(NULL), *merges = g_string_new(NULL);
  write_sheet_data(data, book, sh, sst, dyn_cm);
  write_cols(cols, sh);
  write_merges(merges, sh);
  replace_with_fragment(root, "cols", cols->str, order_tail);
  replace_with_fragment(root, "mergeCells", merges->str, after("mergeCells"));
  if (sh->x->filter_changed) {
    char *fx = sh->x->filter ? xl_filter_xml(sh->x->filter) : NULL;
    replace_with_fragment(root, "autoFilter", fx, after("autoFilter"));
    g_free(fx);
  }
  if (sh->x->links_changed) {
    xl_pkg_unrelate(p, sh->part, "/hyperlink", NULL);
    if (!xmlSearchNs(doc, root, (const xmlChar *)"r")) xmlNewNs(root, (const xmlChar *)"http://schemas.openxmlformats.org/officeDocument/2006/relationships", (const xmlChar *)"r");
    char *lx = xl_links_xml(p, sh->part, sh->x);
    replace_with_fragment(root, "hyperlinks", lx, after("hyperlinks"));
    g_free(lx);
  }
  if (!drawn) {
    GString *d = g_string_new(NULL);
    if (!xmlSearchNs(doc, root, (const xmlChar *)"r")) xmlNewNs(root, (const xmlChar *)"http://schemas.openxmlformats.org/officeDocument/2006/relationships", (const xmlChar *)"r");
    xl_objects_xml(d, p, sh->part, book, sh);
    if (d->len) replace_with_fragment(root, "drawing", d->str, after("drawing"));
    g_string_free(d, TRUE);
  }
  xmlNodePtr dn = od_xml_child(root, "dimension");
  char *dim = dimension_ref(sh);
  if (dn) xmlSetProp(dn, (const xmlChar *)"ref", (const xmlChar *)dim);
  g_free(dim);
  xl_pkg_put(p, sh->part, splice_data(doc, data));
  g_string_free(data, TRUE);
  g_string_free(cols, TRUE);
  g_string_free(merges, TRUE);
  xmlFreeDoc(doc);
}

static void patch_references(XlPkg *p, ShBook *book, ShSheet *sh) {
  GBytes *orig = od_zip_get(p->zip, sh->part);
  gsize n = 0;
  const char *s = orig ? g_bytes_get_data(orig, &n) : NULL;
  const char *tail = s ? g_strrstr_len(s, n, "sheetData>") : NULL;
  if (tail && memchr(tail, '!', s + n - tail)) {
    xmlDocPtr doc = xl_xml_parse(orig);
    if (doc && xl_shift_sheet(book, sh, xmlDocGetRootElement(doc))) xl_pkg_put(p, sh->part, od_xml_dump(doc));
    if (doc) xmlFreeDoc(doc);
  }
  if (orig) g_bytes_unref(orig);
}

static GBytes *fresh_sheet(XlPkg *p, ShBook *book, ShSheet *sh, const char *part, SstWriter *sst, GString *dxfs, int *n_dxfs) {
  GString *out = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                              "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
                              "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">");
  if (sh->tab_color || sh->paper.fit) {
    g_string_append(out, "<sheetPr>");
    if (sh->tab_color) g_string_append_printf(out, "<tabColor rgb=\"FF%06X\"/>", sh->tab_color & 0xFFFFFF);
    if (sh->paper.fit) g_string_append(out, "<pageSetUpPr fitToPage=\"1\"/>");
    g_string_append(out, "</sheetPr>");
  }
  char *dim = dimension_ref(sh);
  g_string_append_printf(out, "<dimension ref=\"%s\"/>", dim);
  g_free(dim);
  g_string_append(out, "<sheetViews><sheetView workbookViewId=\"0\"");
  if (!sh->show_grid) g_string_append(out, " showGridLines=\"0\"");
  if (!p->zip && sh == sh_book_sheet(book, book->active)) g_string_append(out, " tabSelected=\"1\"");
  if (sh->freeze_rows || sh->freeze_cols) {
    char *tl = sh_ref_name(sh->freeze_rows, sh->freeze_cols);
    const char *pane = sh->freeze_rows && sh->freeze_cols ? "bottomRight" : sh->freeze_rows ? "bottomLeft" : "topRight";
    g_string_append(out, "><pane");
    if (sh->freeze_cols) g_string_append_printf(out, " xSplit=\"%d\"", sh->freeze_cols);
    if (sh->freeze_rows) g_string_append_printf(out, " ySplit=\"%d\"", sh->freeze_rows);
    g_string_append_printf(out, " topLeftCell=\"%s\" activePane=\"%s\" state=\"frozen\"/></sheetView>", tl, pane);
    g_free(tl);
  } else g_string_append(out, "/>");
  g_string_append(out, "</sheetViews><sheetFormatPr defaultRowHeight=\"");
  xl_number(out, round(sh->def_row_h * 72.0 / 96.0 * 4) / 4);
  g_string_append(out, "\"");
  if (sh->def_col_w != SH_DEF_COL_W) {
    g_string_append(out, " defaultColWidth=\"");
    xl_number(out, round(sh->def_col_w / 7.0 * 256) / 256);
    g_string_append(out, "\"");
  }
  int lr = 0, lc = 0;
  for (guint i = 0; i < sh->rows->len; i++) lr = MAX(lr, g_array_index(sh->rows, ShRow, i).outline & 7);
  for (guint i = 0; i < sh->cols->len; i++) lc = MAX(lc, g_array_index(sh->cols, ShCol, i).outline & 7);
  if (lr) g_string_append_printf(out, " outlineLevelRow=\"%d\"", lr);
  if (lc) g_string_append_printf(out, " outlineLevelCol=\"%d\"", lc);
  g_string_append(out, "/>");
  write_cols(out, sh);
  g_string_append(out, "<sheetData>");
  write_sheet_data(out, book, sh, sst, 0);
  g_string_append(out, "</sheetData>");
  if (sh->x->filter) { char *f = xl_filter_xml(sh->x->filter); g_string_append(out, f); g_free(f); }
  write_merges(out, sh);
  xl_conds_xml(out, sh->x, dxfs, n_dxfs);
  xl_valids_xml(out, sh->x);
  char *links = xl_links_xml(p, part, sh->x);
  if (links) g_string_append(out, links);
  g_free(links);
  paper_xml(out, &sh->paper);
  xl_objects_xml(out, p, part, book, sh);
  xl_notes_xml(out, p, part, sh->x);
  g_string_append(out, "</worksheet>");
  return g_string_free_to_bytes(out);
}

static void text_el(GString *o, const char *s, gsize len) {
  g_string_append(o, "<t");
  if (len && (g_ascii_isspace(s[0]) || g_ascii_isspace(s[len - 1]) || memchr(s, '\n', len))) g_string_append(o, " xml:space=\"preserve\"");
  g_string_append_c(o, '>');
  char *t = g_strndup(s, len);
  xl_escape(o, t, FALSE);
  g_free(t);
  g_string_append(o, "</t>");
}

static void sst_xml_append(GString *o, ShBook *book, const char *s) {
  const ShRich *rich = sh_rich(book, s);
  g_string_append(o, "<si>");
  gsize len = strlen(s);
  for (guint i = 0; rich && i < rich->n; i++) {
    const ShRun *r = &rich->runs[i];
    if (r->start >= len) break;
    g_string_append(o, "<r>");
    if (!r->plain) {
      g_string_append(o, "<rPr>");
      if (r->bold) g_string_append(o, "<b/>");
      if (r->italic) g_string_append(o, "<i/>");
      if (r->strike) g_string_append(o, "<strike/>");
      g_string_append(o, "<sz val=\"");
      xl_number(o, r->size > 0 ? r->size : book->def_size);
      g_string_append(o, "\"/>");
      if (r->color) g_string_append_printf(o, "<color rgb=\"FF%06X\"/>", r->color & 0xFFFFFF);
      g_string_append(o, "<rFont val=\"");
      xl_escape(o, r->font ? r->font : book->def_font, TRUE);
      g_string_append(o, "\"/>");
      if (r->underline) g_string_append(o, "<u/>");
      if (r->script) g_string_append_printf(o, "<vertAlign val=\"%s\"/>", r->script > 0 ? "superscript" : "subscript");
      g_string_append(o, "</rPr>");
    }
    text_el(o, s + r->start, MIN(r->len, len - r->start));
    g_string_append(o, "</r>");
  }
  if (!rich) text_el(o, s, len);
  g_string_append(o, "</si>");
}

static GBytes *sst_bytes(ShBook *book, SstWriter *w, GBytes *orig) {
  GString *o = g_string_new(NULL);
  for (guint i = 0; i < w->sst_new->len; i++) sst_xml_append(o, book, w->sst_new->pdata[i]);
  guint total = w->sst_base + w->sst_new->len;
  gsize n = 0;
  const char *s = orig ? g_bytes_get_data(orig, &n) : NULL;
  const char *end = s ? g_strrstr_len(s, n, "</") : NULL;
  GString *f;
  if (end && g_strstr_len(end, s + n - end, "sst>") && !strncmp(end, "</sst>", 6)) {
    f = g_string_sized_new(n + o->len);
    g_string_append_len(f, s, end - s);
    char *open = strstr(f->str, "<sst"), *gt = open ? strchr(open, '>') : NULL;
    if (gt) {
      char *tag = g_strndup(open, gt - open);
      GRegex *re = g_regex_new("\\s(count|uniqueCount)=\"[0-9]*\"", 0, 0, NULL);
      char *clean = g_regex_replace_literal(re, tag, -1, 0, "", 0, NULL);
      char *nt = g_strdup_printf("%s count=\"%u\" uniqueCount=\"%u\"", clean, total, total);
      gsize pos = open - f->str;
      g_string_erase(f, pos, gt - open);
      g_string_insert(f, pos, nt);
      g_regex_unref(re);
      g_free(tag); g_free(clean); g_free(nt);
    }
  } else if (s) {
    xmlDocPtr doc = xl_xml_parse(orig);
    xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL, list = NULL;
    if (root && o->len && xmlParseInNodeContext(root, o->str, o->len, 0, &list) == XML_ERR_OK && list) xmlAddChildList(root, list);
    GBytes *res = doc ? od_xml_dump(doc) : NULL;
    if (doc) xmlFreeDoc(doc);
    g_string_free(o, TRUE);
    return res;
  } else {
    f = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n");
    g_string_append_printf(f, "<sst xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" count=\"%u\" uniqueCount=\"%u\">", total, total);
  }
  g_string_append_len(f, o->str, o->len);
  g_string_append(f, "</sst>");
  g_string_free(o, TRUE);
  return g_string_free_to_bytes(f);
}

static void name_xml(GString *o, const ShName *n, int file_ix) {
  g_string_append(o, "<definedName name=\"");
  xl_escape(o, n->name, TRUE);
  g_string_append_c(o, '"');
  if (n->sheet >= 0) g_string_append_printf(o, " localSheetId=\"%d\"", file_ix);
  if (n->hidden) g_string_append(o, " hidden=\"1\"");
  g_string_append_c(o, '>');
  char *f = sh_formula_to_xlsx(n->formula);
  xl_escape(o, f, FALSE);
  g_free(f);
  g_string_append(o, "</definedName>");
}

#define FILTER_NAME "_xlnm._FilterDatabase"

static char *filter_name_formula(ShSheet *sh) {
  const ShRange *r = &sh->x->filter->range;
  char a[8], b[8], **q = g_strsplit(sh->name, "'", -1), *nm = g_strjoinv("''", q);
  sh_col_name(r->c1, a);
  sh_col_name(r->c2, b);
  char *f = g_strdup_printf("'%s'!$%s$%d:$%s$%d", nm, a, r->r1 + 1, b, r->r2 + 1);
  g_strfreev(q);
  g_free(nm);
  return f;
}

static void patch_workbook(XlPkg *p, ShBook *book, Xlsx *x, const char *wbp) {
  GBytes *b = xl_pkg_get(p, wbp);
  xmlDocPtr doc = xl_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!doc) return;
  xmlNodePtr root = xmlDocGetRootElement(doc), names = od_xml_child(root, "definedNames");
  static const char *const after_names[] = {"calcPr", "oleSize", "customWorkbookViews", "pivotCaches", "smartTagPr", "smartTagTypes",
                                            "webPublishing", "fileRecoveryPr", "webPublishObjects", "extLst", NULL};
  if (names) xl_shift_names(book, names);
  int at = 0;
  OD_XML_FOREACH(s, od_xml_child(root, "sheets")) {
    const ShSheet *sh = at < (int)x->sheet_ix->len ? sh_book_sheet(book, g_array_index(x->sheet_ix, int, at)) : NULL;
    if (sh && sh->file_name) xmlSetProp(s, (const xmlChar *)"name", (const xmlChar *)sh->name);
    at++;
  }
  for (guint i = 0; i < x->sheet_ix->len; i++) {
    ShSheet *sh = sh_book_sheet(book, g_array_index(x->sheet_ix, int, i));
    if (!sh || !sh->x->filter_changed) continue;
    for (xmlNodePtr n = names ? names->children : NULL, next; n; n = next) {
      next = n->next;
      char *nm = n->type == XML_ELEMENT_NODE ? od_xml_attr(n, "name") : NULL;
      if (nm && !strcmp(nm, FILTER_NAME) && (int)xl_attr_num(n, "localSheetId", -1) == (int)i) { xmlUnlinkNode(n); xmlFreeNode(n); }
      g_free(nm);
    }
    if (!sh->x->filter) continue;
    if (!names) { names = xmlNewNode(root->ns, (const xmlChar *)"definedNames"); insert_ordered(root, names, after_names); }
    GString *o = g_string_new(NULL);
    char *f = filter_name_formula(sh);
    ShName nm = {(char *)FILTER_NAME, f, 0, TRUE};
    name_xml(o, &nm, i);
    xmlNodePtr list = NULL;
    if (xmlParseInNodeContext(names, o->str, o->len, 0, &list) == XML_ERR_OK && list) xmlAddChildList(names, list);
    g_free(f);
    g_string_free(o, TRUE);
  }
  for (guint i = 0; i < x->sheet_ix->len; i++) {
    int bi = g_array_index(x->sheet_ix, int, i);
    ShSheet *sh = sh_book_sheet(book, bi);
    if (!sh || !sh->paper.titles_changed) continue;
    for (xmlNodePtr n = names ? names->children : NULL, next; n; n = next) {
      next = n->next;
      char *nm = n->type == XML_ELEMENT_NODE ? od_xml_attr(n, "name") : NULL;
      if (nm && !g_ascii_strcasecmp(nm, "_xlnm.Print_Titles") && (int)xl_attr_num(n, "localSheetId", -1) == (int)i) { xmlUnlinkNode(n); xmlFreeNode(n); }
      g_free(nm);
    }
    for (guint k = 0; k < book->names->len; k++) {
      const ShName *nm = book->names->pdata[k];
      if (nm->sheet != bi || g_ascii_strcasecmp(nm->name, "_xlnm.Print_Titles")) continue;
      if (!names) { names = xmlNewNode(root->ns, (const xmlChar *)"definedNames"); insert_ordered(root, names, after_names); }
      GString *o = g_string_new(NULL);
      name_xml(o, nm, i);
      xmlNodePtr list = NULL;
      if (xmlParseInNodeContext(names, o->str, o->len, 0, &list) == XML_ERR_OK && list) xmlAddChildList(names, list);
      g_string_free(o, TRUE);
    }
  }
  if (names && !xmlChildElementCount(names)) { xmlUnlinkNode(names); xmlFreeNode(names); }
  xmlNodePtr calc = od_xml_child(root, "calcPr");
  if (!calc) {
    calc = xmlNewNode(root->ns, (const xmlChar *)"calcPr");
    insert_ordered(root, calc, after_names + 1);
  }
  xmlSetProp(calc, (const xmlChar *)"fullCalcOnLoad", (const xmlChar *)"1");
  xl_pkg_put(p, wbp, od_xml_dump(doc));
  xmlFreeDoc(doc);
}

static void sync_package_type(XlPkg *p, const char *wbp, const char *dst) {
  char *ext = od_ext(dst);
  gboolean macro_ext = !strcmp(ext, "xlsm");
  g_free(ext);
  char *pn = g_strconcat("/", wbp, NULL);
  gboolean macro_type = FALSE, template = FALSE;
  OD_XML_FOREACH(n, xmlDocGetRootElement(p->types)) {
    char *part = od_xml_attr(n, "PartName"), *t = od_xml_attr(n, "ContentType");
    if (part && t && !g_ascii_strcasecmp(part, pn)) { macro_type = strstr(t, "macroEnabled") != NULL; template = strstr(t, "template") != NULL; }
    g_free(part); g_free(t);
  }
  g_free(pn);
  if (macro_ext == macro_type && !template) return;
  xl_pkg_type(p, wbp, macro_ext ? "application/vnd.ms-excel.sheet.macroEnabled.main+xml" : XL_CT "sheet.main+xml");
  if (!macro_ext) {
    Rels r;
    xl_rels_load(p->zip, wbp, &r);
    const char *vba = g_hash_table_lookup(r.by_type, "vbaProject");
    if (vba) { xl_pkg_drop(p, vba); xl_pkg_unrelate(p, wbp, "/vbaProject", NULL); }
    xl_rels_free(&r);
  }
}

static void sst_begin(SstWriter *w, Xlsx *x) {
  w->sst_ix = g_hash_table_new(g_direct_hash, g_direct_equal);
  w->sst_new = g_ptr_array_new();
  w->sst_base = x && x->sst ? (int)x->sst->len : 0;
  for (int i = w->sst_base; i > 0; i--) g_hash_table_insert(w->sst_ix, x->sst->pdata[i - 1], GINT_TO_POINTER(i));
}

static void sst_end(SstWriter *w) {
  g_hash_table_destroy(w->sst_ix);
  g_ptr_array_free(w->sst_new, TRUE);
}

static void drop_signature(XlPkg *p) {
  GPtrArray *names = od_zip_names(p->zip);
  for (guint i = 0; i < names->len; i++) if (g_str_has_prefix(names->pdata[i], "_xmlsignatures/")) xl_pkg_drop(p, names->pdata[i]);
  GBytes *b = xl_pkg_get(p, "_rels/.rels");
  xmlDocPtr doc = xl_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!doc) return;
  for (xmlNodePtr n = xmlDocGetRootElement(doc)->children, next; n; n = next) {
    next = n->next;
    char *t = n->type == XML_ELEMENT_NODE ? od_xml_attr(n, "Type") : NULL;
    if (t && g_str_has_suffix(t, "/digital-signature/origin")) { xmlUnlinkNode(n); xmlFreeNode(n); }
    g_free(t);
  }
  xl_pkg_put(p, "_rels/.rels", od_xml_dump(doc));
  xmlFreeDoc(doc);
}

static gboolean is_signed(OdZip *zip) {
  GPtrArray *names = od_zip_names(zip);
  for (guint i = 0; i < names->len; i++) if (g_str_has_prefix(names->pdata[i], "_xmlsignatures/")) return TRUE;
  return FALSE;
}

gboolean sh_xlsx_lossy(ShBook *book, gboolean macros, const char **what) {
  Xlsx *x = book->format == SH_FMT_XLSX ? book->fmt_data : NULL;
  OdZip *zip = x ? xl_base_zip(x, NULL) : NULL;
  GString *o = g_string_new(NULL);
  if (zip) {
    if (is_signed(zip)) g_string_append(o, _("цифровая подпись"));
    if (!macros && od_zip_has(zip, "xl/vbaProject.bin")) g_string_append_printf(o, "%s%s", o->len ? ", " : "", _("макросы"));
    if (x->lost_meta) g_string_append_printf(o, "%s%s", o->len ? ", " : "", _("связанные типы данных в ячейках"));
    od_zip_free(zip);
  }
  gboolean lossy = o->len > 0;
  if (what) *what = lossy ? g_intern_string(o->str) : NULL;
  g_string_free(o, TRUE);
  return lossy;
}

static gboolean add_sheets(XlPkg *p, ShBook *book, SstWriter *sst, const char *wbp) {
  GBytes *b = NULL;
  xmlDocPtr doc = NULL;
  xmlNodePtr list = NULL;
  int id = 0;
  GString *dxfs = g_string_new(NULL);
  int n_dxfs = 0;
  for (guint i = 0; i < book->sheets->len; i++) {
    ShSheet *sh = book->sheets->pdata[i];
    if (sh->part) continue;
    if (!doc) {
      b = xl_pkg_get(p, wbp);
      doc = xl_xml_parse(b);
      if (b) g_bytes_unref(b);
      list = doc ? od_xml_child(xmlDocGetRootElement(doc), "sheets") : NULL;
      if (!list) break;
      OD_XML_FOREACH(s, list) id = MAX(id, (int)xl_attr_num(s, "sheetId", 0));
    }
    char *part = xl_pkg_new_part(p, "xl/worksheets/sheet%d.xml"), num[16];
    xl_pkg_put(p, part, fresh_sheet(p, book, sh, part, sst, dxfs, &n_dxfs));
    xl_pkg_type(p, part, XL_CT "worksheet+xml");
    char *rid = xl_pkg_relate(p, wbp, XL_REL "worksheet", part, FALSE);
    xmlNodePtr n = xmlNewChild(list, list->ns, (const xmlChar *)"sheet", NULL);
    xmlSetProp(n, (const xmlChar *)"name", (const xmlChar *)sh->name);
    g_snprintf(num, sizeof num, "%d", ++id);
    xmlSetProp(n, (const xmlChar *)"sheetId", (const xmlChar *)num);
    xmlNsPtr ns = xmlSearchNsByHref(doc, n, (const xmlChar *)"http://schemas.openxmlformats.org/officeDocument/2006/relationships");
    if (!ns) ns = xmlNewNs(xmlDocGetRootElement(doc), (const xmlChar *)"http://schemas.openxmlformats.org/officeDocument/2006/relationships", (const xmlChar *)"r");
    xmlSetNsProp(n, ns, (const xmlChar *)"id", (const xmlChar *)rid);
    g_free(rid);
    g_free(part);
  }
  gboolean any = list != NULL;
  if (any) xl_pkg_put(p, wbp, od_xml_dump(doc));
  if (doc) xmlFreeDoc(doc);
  g_string_free(dxfs, TRUE);
  return any;
}

static gboolean save_patch(ShBook *book, const char *dst, GError **error) {
  Xlsx *x = book->fmt_data;
  OdZip *zip = xl_base_zip(x, error);
  if (!zip) return FALSE;
  XlPkg p;
  xl_pkg_open(&p, zip);
  char *wbp = xl_workbook_part(zip);
  Rels rels;
  xl_rels_load(zip, wbp, &rels);
  const char *sst_part = g_hash_table_lookup(rels.by_type, "sharedStrings");
  const char *styles_part = g_hash_table_lookup(rels.by_type, "styles");
  const char *calc_part = g_hash_table_lookup(rels.by_type, "calcChain");
  SstWriter w;
  sst_begin(&w, x);
  gboolean any = FALSE;
  xl_shift_parts(book, zip, p.parts);
  for (guint i = 0; i < book->sheets->len; i++) {
    ShSheet *sh = book->sheets->pdata[i];
    if (!sh->part) continue;
    if (sh->dirty && sh->loaded) { patch_sheet(&p, book, sh, &w, x->dyn_cm); any = TRUE; }
    else if (xl_moved(book)) { patch_references(&p, book, sh); any = TRUE; }
  }
  any |= add_sheets(&p, book, &w, wbp);
  if (w.sst_new->len) {
    const char *part = sst_part ? sst_part : "xl/sharedStrings.xml";
    GBytes *orig = sst_part ? od_zip_get(zip, sst_part) : NULL;
    xl_pkg_put(&p, part, sst_bytes(book, &w, orig));
    if (orig) g_bytes_unref(orig);
    if (!sst_part) {
      g_free(xl_pkg_relate(&p, wbp, XL_REL "sharedStrings", part, FALSE));
      xl_pkg_type(&p, part, XL_CT "sharedStrings+xml");
    }
  }
  if (!styles_part && book->styles->len > 1) {
    xl_pkg_put(&p, "xl/styles.xml", fresh_styles(book, "", 0));
    xl_pkg_type(&p, "xl/styles.xml", XL_CT "styles+xml");
    g_free(xl_pkg_relate(&p, wbp, XL_REL "styles", "xl/styles.xml", FALSE));
  }
  if ((int)book->styles->len > book->n_file_styles && styles_part) {
    GBytes *orig = od_zip_get(zip, styles_part);
    xl_pkg_put(&p, styles_part, patch_styles(book, orig));
    if (orig) g_bytes_unref(orig);
  }
  if (any) {
    patch_workbook(&p, book, x, wbp);
    if (calc_part) { xl_pkg_drop(&p, calc_part); xl_pkg_unrelate(&p, wbp, "/calcChain", NULL); }
  }
  if (is_signed(zip)) drop_signature(&p);
  sync_package_type(&p, wbp, dst);
  gboolean ok = xl_pkg_write(&p, dst, error);
  sst_end(&w);
  xl_rels_free(&rels);
  g_free(wbp);
  xl_pkg_close(&p);
  return ok;
}

static char *valid_sheet_name(const char *name, guint i, GHashTable *used) {
  GString *nm = g_string_new(NULL);
  for (const char *c = name; *c && g_utf8_strlen(nm->str, -1) < 31; c = g_utf8_next_char(c))
    if (!strchr("[]:*?/\\", *c)) g_string_append_len(nm, c, g_utf8_next_char(c) - c);
  if (!nm->len) g_string_printf(nm, _("Лист%u"), i + 1);
  char *fold = g_utf8_casefold(nm->str, -1);
  if (g_hash_table_contains(used, fold)) {
    char *suffix = g_strdup_printf(" (%u)", i + 1);
    long keep = 31 - (long)strlen(suffix);
    if (g_utf8_strlen(nm->str, -1) > keep) g_string_truncate(nm, g_utf8_offset_to_pointer(nm->str, keep) - nm->str);
    g_string_append(nm, suffix);
    g_free(suffix);
    g_free(fold);
    fold = g_utf8_casefold(nm->str, -1);
  }
  g_hash_table_add(used, fold);
  return g_string_free(nm, FALSE);
}

static gboolean save_fresh(ShBook *book, const char *dst, GError **error) {
  static const char wbp[] = "xl/workbook.xml", styles[] = "xl/styles.xml", sst[] = "xl/sharedStrings.xml";
  XlPkg p;
  xl_pkg_open(&p, NULL);
  SstWriter w;
  sst_begin(&w, NULL);
  char *ext = od_ext(dst);
  xl_pkg_type(&p, wbp, strcmp(ext, "xlsm") ? XL_CT "sheet.main+xml" : "application/vnd.ms-excel.sheet.macroEnabled.main+xml");
  g_free(ext);
  xl_pkg_type(&p, styles, XL_CT "styles+xml");
  xl_pkg_type(&p, sst, XL_CT "sharedStrings+xml");
  g_free(xl_pkg_relate(&p, "", XL_REL "officeDocument", wbp, FALSE));
  GString *wb = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                             "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
                             "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">");
  g_string_append_printf(wb, "<workbookPr%s/><bookViews><workbookView activeTab=\"%d\"/></bookViews><sheets>",
                         book->date1904 ? " date1904=\"1\"" : "", MAX(book->active, 0));
  GHashTable *used = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  GString *dxfs = g_string_new(NULL), *names = g_string_new(NULL);
  int n_dxfs = 0;
  for (guint i = 0; i < book->sheets->len; i++) sh_book_ensure_loaded(book, book->sheets->pdata[i], NULL);
  for (guint i = 0; i < book->sheets->len; i++) {
    ShSheet *sh = book->sheets->pdata[i];
    char *part = g_strdup_printf("xl/worksheets/sheet%u.xml", i + 1);
    xl_pkg_put(&p, part, fresh_sheet(&p, book, sh, part, &w, dxfs, &n_dxfs));
    xl_pkg_type(&p, part, XL_CT "worksheet+xml");
    char *rid = xl_pkg_relate(&p, wbp, XL_REL "worksheet", part, FALSE), *nm = valid_sheet_name(sh->name, i, used);
    g_string_append(wb, "<sheet name=\"");
    xl_escape(wb, nm, TRUE);
    g_string_append_printf(wb, "\" sheetId=\"%u\"%s r:id=\"%s\"/>", i + 1, sh->hidden ? " state=\"hidden\"" : "", rid);
    if (sh->x->filter) {
      char *f = filter_name_formula(sh);
      ShName n = {(char *)FILTER_NAME, f, i, TRUE};
      name_xml(names, &n, i);
      g_free(f);
    }
    g_free(rid); g_free(nm); g_free(part);
  }
  g_hash_table_destroy(used);
  for (guint i = 0; i < book->names->len; i++) {
    const ShName *n = book->names->pdata[i];
    if (g_ascii_strcasecmp(n->name, FILTER_NAME) && *n->formula) name_xml(names, n, n->sheet);
  }
  g_string_append(wb, "</sheets>");
  if (names->len) g_string_append_printf(wb, "<definedNames>%s</definedNames>", names->str);
  g_string_append(wb, "<calcPr fullCalcOnLoad=\"1\"/></workbook>");
  g_free(xl_pkg_relate(&p, wbp, XL_REL "styles", styles, FALSE));
  g_free(xl_pkg_relate(&p, wbp, XL_REL "sharedStrings", sst, FALSE));
  xl_pkg_put(&p, wbp, g_string_free_to_bytes(wb));
  xl_pkg_put(&p, styles, fresh_styles(book, dxfs->str, n_dxfs));
  xl_pkg_put(&p, sst, sst_bytes(book, &w, NULL));
  g_string_free(dxfs, TRUE);
  g_string_free(names, TRUE);
  gboolean ok = xl_pkg_write(&p, dst, error);
  sst_end(&w);
  xl_pkg_close(&p);
  return ok;
}

gboolean sh_xlsx_save(ShBook *book, const char *path, GError **error) {
  Xlsx *x = book->format == SH_FMT_XLSX ? book->fmt_data : NULL;
  return x && x->src_fd >= 0 ? save_patch(book, path, error) : save_fresh(book, path, error);
}

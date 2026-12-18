#include "xlsx-priv.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>

#define EMU_PX 9525.0

void xl_parse_ranges(const char *sqref, GArray *out) {
  if (!sqref) return;
  char **parts = g_strsplit_set(sqref, " \n\t", -1);
  for (int i = 0; parts[i]; i++) {
    ShRange r;
    int a, b;
    char x[4], y[4];
    if (!*parts[i]) continue;
    if (sh_parse_range(parts[i], &r)) g_array_append_val(out, r);
    else if (sscanf(parts[i], "%3[A-Z]:%3[A-Z]", x, y) == 2) {
      char t[16];
      g_snprintf(t, sizeof t, "%s1:%s1", x, y);
      if (sh_parse_range(t, &r)) { r.r2 = SH_MAX_ROWS - 1; g_array_append_val(out, r); }
    } else if (sscanf(parts[i], "%d:%d", &a, &b) == 2 && a >= 1 && b >= a && b <= SH_MAX_ROWS) {
      r = (ShRange){a - 1, 0, b - 1, SH_MAX_COLS - 1};
      g_array_append_val(out, r);
    }
  }
  g_strfreev(parts);
}

char *xl_range_text(const ShRange *r) {
  char a[8], b[8];
  sh_col_name(r->c1, a);
  sh_col_name(r->c2, b);
  if (r->r1 == r->r2 && r->c1 == r->c2) return g_strdup_printf("%s%d", a, r->r1 + 1);
  return g_strdup_printf("%s%d:%s%d", a, r->r1 + 1, b, r->r2 + 1);
}

char *xl_ranges_text(const GArray *ranges) {
  GString *o = g_string_new(NULL);
  for (guint i = 0; i < ranges->len; i++) {
    char *t = xl_range_text(&g_array_index(ranges, ShRange, i));
    if (i) g_string_append_c(o, ' ');
    g_string_append(o, t);
    g_free(t);
  }
  return g_string_free(o, FALSE);
}

static gboolean attr_range(xmlNodePtr n, const char *name, ShRange *out) {
  char *v = od_xml_attr(n, name);
  GArray *a = g_array_new(FALSE, FALSE, sizeof(ShRange));
  xl_parse_ranges(v, a);
  gboolean ok = a->len > 0;
  if (ok) *out = g_array_index(a, ShRange, 0);
  g_array_free(a, TRUE);
  g_free(v);
  return ok;
}

static char *node_formula(xmlNodePtr n) {
  char *t = n ? od_xml_text(n) : NULL;
  char *f = NULL;
  if (t && *g_strstrip(t)) f = sh_formula_from_xlsx(*t == '=' ? t + 1 : t);
  g_free(t);
  return f;
}

static void parse_dxf(ShBook *book, Xlsx *x, xmlNodePtr n, ShDxf *d) {
  memset(d, 0, sizeof *d);
  xmlNodePtr font = od_xml_child(n, "font"), c;
  static const struct { const char *name; guint bit; gsize off; } flags[] = {
    {"b", SH_DX_BOLD, offsetof(ShDxf, bold)}, {"i", SH_DX_ITALIC, offsetof(ShDxf, italic)},
    {"u", SH_DX_UNDERLINE, offsetof(ShDxf, underline)}, {"strike", SH_DX_STRIKE, offsetof(ShDxf, strike)},
  };
  for (guint i = 0; i < G_N_ELEMENTS(flags); i++) {
    if (!(c = od_xml_child(font, flags[i].name))) continue;
    char *v = od_xml_attr(c, "val");
    d->mask |= flags[i].bit;
    *((guint8 *)d + flags[i].off) = !v || (strcmp(v, "0") && strcmp(v, "false") && strcmp(v, "none"));
    g_free(v);
  }
  if ((c = od_xml_child(font, "color"))) { d->mask |= SH_DX_COLOR; d->color = xl_color(x, c); }
  xmlNodePtr pf = od_xml_child(od_xml_child(n, "fill"), "patternFill");
  if (pf) {
    char *pt = od_xml_attr(pf, "patternType");
    guint32 bg = xl_color(x, od_xml_child(pf, "bgColor")), fg = xl_color(x, od_xml_child(pf, "fgColor"));
    d->mask |= SH_DX_FILL;
    d->fill = !g_strcmp0(pt, "none") ? 0 : bg ? bg : fg;
    g_free(pt);
  }
  if ((c = od_xml_child(n, "numFmt"))) {
    char *code = od_xml_attr(c, "formatCode");
    if (code) { d->mask |= SH_DX_NUMFMT; d->numfmt = (char *)sh_intern(book, code); }
    g_free(code);
  }
  if ((c = od_xml_child(n, "border"))) {
    static const char *sides[4] = {"left", "top", "right", "bottom"};
    for (int s = 0; s < 4; s++) {
      xmlNodePtr e = od_xml_child(c, sides[s]);
      char *st = od_xml_attr(e, "style");
      d->border[s] = xl_border_style(st);
      d->bcolor[s] = xl_color(x, od_xml_child(e, "color"));
      if (d->border[s]) d->mask |= SH_DX_BORDER;
      g_free(st);
    }
  }
}

void xl_load_dxfs(ShBook *book, Xlsx *x, xmlNodePtr dxfs) {
  x->dxfs = g_array_new(FALSE, TRUE, sizeof(ShDxf));
  OD_XML_FOREACH(n, dxfs) {
    ShDxf d;
    parse_dxf(book, x, n, &d);
    g_array_append_val(x->dxfs, d);
  }
}

static void use_dxf(ShCond *c, const ShDxf *d) {
  c->dxf = *d;
  c->dxf.numfmt = g_strdup(d->numfmt);
}

static const struct { const char *name; ShCondType type; } cf_types[] = {
  {"cellIs", SH_CF_CELL_IS}, {"expression", SH_CF_EXPRESSION}, {"colorScale", SH_CF_COLOR_SCALE},
  {"dataBar", SH_CF_DATA_BAR}, {"iconSet", SH_CF_ICON_SET}, {"top10", SH_CF_TOP10},
  {"aboveAverage", SH_CF_ABOVE_AVERAGE}, {"duplicateValues", SH_CF_DUPLICATE}, {"uniqueValues", SH_CF_UNIQUE},
  {"containsText", SH_CF_CONTAINS}, {"notContainsText", SH_CF_NOT_CONTAINS}, {"beginsWith", SH_CF_BEGINS},
  {"endsWith", SH_CF_ENDS}, {"containsBlanks", SH_CF_BLANKS}, {"notContainsBlanks", SH_CF_NOT_BLANKS},
  {"containsErrors", SH_CF_ERRORS}, {"notContainsErrors", SH_CF_NOT_ERRORS}, {"timePeriod", SH_CF_TIME_PERIOD},
};

static ShOp parse_op(const char *s) {
  static const struct { const char *n; ShOp op; } t[] = {
    {"between", SH_OP_BETWEEN}, {"notBetween", SH_OP_NOT_BETWEEN}, {"equal", SH_OP_EQ}, {"notEqual", SH_OP_NE},
    {"greaterThan", SH_OP_GT}, {"lessThan", SH_OP_LT}, {"greaterThanOrEqual", SH_OP_GE}, {"lessThanOrEqual", SH_OP_LE},
  };
  for (guint i = 0; s && i < G_N_ELEMENTS(t); i++) if (!strcmp(s, t[i].n)) return t[i].op;
  return SH_OP_BETWEEN;
}

static void parse_cfvo(xmlNodePtr n, ShCfvo *v) {
  char *t = od_xml_attr(n, "type");
  v->type = !g_strcmp0(t, "min") ? SH_V_MIN : !g_strcmp0(t, "max") ? SH_V_MAX : !g_strcmp0(t, "percent") ? SH_V_PERCENT :
            !g_strcmp0(t, "percentile") ? SH_V_PERCENTILE : !g_strcmp0(t, "formula") ? SH_V_FORMULA :
            !g_strcmp0(t, "autoMin") ? SH_V_AUTO_MIN : !g_strcmp0(t, "autoMax") ? SH_V_AUTO_MAX : SH_V_NUM;
  g_free(t);
  g_free(v->val);
  v->val = od_xml_attr(n, "val");
  if (!v->val) v->val = node_formula(od_xml_child(n, "f"));
  else if (v->type == SH_V_FORMULA) { char *f = sh_formula_from_xlsx(v->val); g_free(v->val); v->val = f; }
  v->gt = !xl_attr_bool(n, "gte", TRUE);
}

static void parse_visual(Xlsx *x, ShCond *c, xmlNodePtr n) {
  int nv = 0, nc = 0;
  OD_XML_FOREACH(k, n) {
    if (od_xml_is(k, "cfvo") && nv < 5) parse_cfvo(k, &c->cfvo[nv++]);
    else if ((od_xml_is(k, "color") || od_xml_is(k, "fillColor")) && nc < 5) c->colors[nc++] = xl_color(x, k);
    else if (od_xml_is(k, "negativeFillColor")) c->colors[1] = xl_color(x, k);
    else if (od_xml_is(k, "borderColor")) c->bar_border_color = xl_color(x, k);
  }
  if (nv) c->n_cfvo = nv;
  if (c->type == SH_CF_DATA_BAR) {
    c->bar_min_len = CLAMP(xl_attr_num(n, "minLength", c->bar_min_len), 0, 100);
    c->bar_max_len = CLAMP(xl_attr_num(n, "maxLength", c->bar_max_len), 0, 100);
    c->bar_solid = !xl_attr_bool(n, "gradient", !c->bar_solid);
    c->bar_border = xl_attr_bool(n, "border", c->bar_border);
    if (xl_attr_bool(n, "negativeBarColorSameAsPositive", FALSE)) c->colors[1] = c->colors[0];
    char *ax = od_xml_attr(n, "axisPosition");
    c->bar_axis_mid = !g_strcmp0(ax, "middle");
    c->bar_no_axis = !g_strcmp0(ax, "none");
    g_free(ax);
  }
  if (c->type == SH_CF_ICON_SET) {
    g_free(c->icons);
    c->icons = od_xml_attr(n, "iconSet");
    if (!c->icons) c->icons = g_strdup("3TrafficLights1");
    c->reverse = xl_attr_bool(n, "reverse", FALSE);
  }
  c->hide_value = !xl_attr_bool(n, "showValue", TRUE);
}

static char *ext_rule_id(xmlNodePtr rule) {
  OD_XML_FOREACH(e, od_xml_child(rule, "extLst")) {
    xmlNodePtr id = od_xml_child(e, "id");
    if (id) return od_xml_text(id);
  }
  return NULL;
}

static ShCond *parse_rule(ShBook *book, Xlsx *x, ShSheet *sh, xmlNodePtr n, const char *sqref) {
  char *type = od_xml_attr(n, "type");
  int t = -1;
  for (guint i = 0; type && i < G_N_ELEMENTS(cf_types); i++) if (!strcmp(type, cf_types[i].name)) t = cf_types[i].type;
  g_free(type);
  if (t < 0) return NULL;
  ShCond *c = sh_cond_new(sh->x, t);
  xl_parse_ranges(sqref, c->ranges);
  char *op = od_xml_attr(n, "operator");
  c->op = parse_op(op);
  g_free(op);
  c->priority = (int)xl_attr_num(n, "priority", 0);
  c->stop = xl_attr_bool(n, "stopIfTrue", FALSE);
  c->rank = (int)xl_attr_num(n, "rank", 10);
  c->percent = xl_attr_bool(n, "percent", FALSE);
  c->bottom = xl_attr_bool(n, "bottom", FALSE);
  c->below = !xl_attr_bool(n, "aboveAverage", TRUE);
  c->equal = xl_attr_bool(n, "equalAverage", FALSE);
  c->stddev = (int)xl_attr_num(n, "stdDev", 0);
  c->text = od_xml_attr(n, t == SH_CF_TIME_PERIOD ? "timePeriod" : "text");
  if (t == SH_CF_DATA_BAR) { c->bar_min_len = 10; c->bar_max_len = 90; }
  int id = (int)xl_attr_num(n, "dxfId", -1);
  if (id >= 0 && id < (int)x->dxfs->len) use_dxf(c, &g_array_index(x->dxfs, ShDxf, id));
  int nf = 0;
  OD_XML_FOREACH(k, n) {
    if ((od_xml_is(k, "formula") || od_xml_is(k, "f")) && nf < 2) c->f[nf++] = node_formula(k);
    else if (od_xml_is(k, "colorScale") || od_xml_is(k, "dataBar") || od_xml_is(k, "iconSet")) parse_visual(x, c, k);
    else if (od_xml_is(k, "dxf")) { ShDxf d; parse_dxf(book, x, k, &d); use_dxf(c, &d); }
  }
  return c;
}

static void parse_cond(ShBook *book, Xlsx *x, ShSheet *sh, xmlNodePtr n) {
  char *sqref = od_xml_attr(n, "sqref");
  if (!sqref && od_xml_child(n, "sqref")) sqref = od_xml_text(od_xml_child(n, "sqref"));
  OD_XML_FOREACH(r, n) {
    if (!od_xml_is(r, "cfRule")) continue;
    char *id = od_xml_attr(r, "id");
    ShCond *base = NULL;
    for (guint i = 0; id && i < sh->x->conds->len; i++) {
      ShCond *o = sh->x->conds->pdata[i];
      if (o->text && o->type == SH_CF_DATA_BAR && !g_ascii_strcasecmp(o->text, id)) base = o;
    }
    if (base) {
      xmlNodePtr bar = od_xml_child(r, "dataBar");
      guint32 fill = base->colors[0];
      base->bar_min_len = 0; base->bar_max_len = 100;
      if (bar) parse_visual(x, base, bar);
      if (!base->colors[0]) base->colors[0] = fill;
      if (!od_xml_child(bar, "negativeFillColor") && !base->colors[1]) base->colors[1] = SH_RGB(0xFF0000);
    } else {
      ShCond *c = parse_rule(book, x, sh, r, sqref);
      if (c && c->type == SH_CF_DATA_BAR) { g_free(c->text); c->text = ext_rule_id(r); }
    }
    g_free(id);
  }
  g_free(sqref);
}

static void parse_valid(ShSheet *sh, xmlNodePtr n) {
  static const char *types[] = {"none", "whole", "decimal", "list", "date", "time", "textLength", "custom"};
  char *t = od_xml_attr(n, "type"), *op = od_xml_attr(n, "operator"), *sq = od_xml_attr(n, "sqref"),
       *es = od_xml_attr(n, "errorStyle");
  if (!sq && od_xml_child(n, "sqref")) sq = od_xml_text(od_xml_child(n, "sqref"));
  int type = 0;
  for (int i = 0; t && i < 8; i++) if (!strcmp(t, types[i])) type = i;
  ShValid *v = sh_valid_new(sh->x, type);
  v->op = parse_op(op);
  xl_parse_ranges(sq, v->ranges);
  v->allow_blank = xl_attr_bool(n, "allowBlank", FALSE);
  v->no_dropdown = xl_attr_bool(n, "showDropDown", FALSE);
  v->error_style = !g_strcmp0(es, "warning") ? 1 : !g_strcmp0(es, "information") ? 2 : 0;
  v->show_error = xl_attr_bool(n, "showErrorMessage", FALSE);
  v->show_prompt = xl_attr_bool(n, "showInputMessage", FALSE);
  v->error_title = od_xml_attr(n, "errorTitle");
  v->error = od_xml_attr(n, "error");
  v->prompt_title = od_xml_attr(n, "promptTitle");
  v->prompt = od_xml_attr(n, "prompt");
  v->f[0] = node_formula(od_xml_child(n, "formula1"));
  v->f[1] = node_formula(od_xml_child(n, "formula2"));
  g_free(t); g_free(op); g_free(sq); g_free(es);
}

static ShFilter *parse_filter(xmlNodePtr n) {
  ShRange rg;
  if (!attr_range(n, "ref", &rg)) return NULL;
  ShFilter *f = sh_filter_new(rg);
  OD_XML_FOREACH(fc, n) {
    if (!od_xml_is(fc, "filterColumn")) continue;
    ShFilterCol *c = sh_filter_col(f, rg.c1 + (int)xl_attr_num(fc, "colId", 0), TRUE);
    xmlNodePtr k = od_xml_child(fc, NULL);
    if (!k) { sh_filter_col_remove(f, c->col); continue; }
    gboolean simple = FALSE;
    if (od_xml_is(k, "filters") && !od_xml_child(k, "dateGroupItem")) {
      simple = TRUE;
      c->values = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
      c->blanks = xl_attr_bool(k, "blank", FALSE);
      OD_XML_FOREACH(it, k) { char *v = od_xml_attr(it, "val"); if (v) g_hash_table_add(c->values, v); }
    } else if (od_xml_is(k, "customFilters")) {
      simple = TRUE;
      c->and_ = xl_attr_bool(k, "and", FALSE);
      OD_XML_FOREACH(it, k) {
        if (c->n_custom >= 2) break;
        char *op = od_xml_attr(it, "operator");
        c->op[c->n_custom] = op ? parse_op(op) : SH_OP_EQ;
        c->val[c->n_custom++] = od_xml_attr(it, "val");
        g_free(op);
      }
    }
    if (!simple) {
      xmlBufferPtr b = xmlBufferCreate();
      xmlNodeDump(b, n->doc, k, 0, 0);
      c->raw = g_strdup((const char *)xmlBufferContent(b));
      xmlBufferFree(b);
    }
  }
  return f;
}

static void parse_table(Xlsx *x, ShSheet *sh, const char *part) {
  GBytes *b = od_zip_get(x->zip, part);
  xmlDocPtr doc = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!doc) return;
  xmlNodePtr n = xmlDocGetRootElement(doc);
  ShRange rg;
  if (attr_range(n, "ref", &rg)) {
    char *name = od_xml_attr(n, "displayName");
    if (!name) name = od_xml_attr(n, "name");
    ShTable *t = sh_table_new(sh->x, name, rg);
    g_free(name);
    t->part = g_strdup(part);
    t->header_rows = (int)xl_attr_num(n, "headerRowCount", 1);
    t->totals_rows = (int)xl_attr_num(n, "totalsRowCount", 0);
    if (od_xml_child(n, "autoFilter")) t->filter = parse_filter(od_xml_child(n, "autoFilter"));
    OD_XML_FOREACH(c, od_xml_child(n, "tableColumns")) {
      char *nm = od_xml_attr(c, "name");
      g_ptr_array_add(t->cols, nm ? nm : g_strdup(""));
    }
    xmlNodePtr si = od_xml_child(n, "tableStyleInfo");
    if (si) {
      t->style = od_xml_attr(si, "name");
      t->row_stripes = xl_attr_bool(si, "showRowStripes", FALSE);
      t->col_stripes = xl_attr_bool(si, "showColumnStripes", FALSE);
      t->first_col = xl_attr_bool(si, "showFirstColumn", FALSE);
      t->last_col = xl_attr_bool(si, "showLastColumn", FALSE);
    }
  }
  xmlFreeDoc(doc);
}

static void parse_comments(Xlsx *x, ShSheet *sh, const char *part) {
  GBytes *b = od_zip_get(x->zip, part);
  xmlDocPtr doc = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!doc) return;
  xmlNodePtr root = xmlDocGetRootElement(doc);
  GPtrArray *authors = g_ptr_array_new_with_free_func(g_free);
  OD_XML_FOREACH(a, od_xml_child(root, "authors")) g_ptr_array_add(authors, od_xml_text(a));
  OD_XML_FOREACH(c, od_xml_child(root, "commentList")) {
    ShRange rg;
    if (!attr_range(c, "ref", &rg)) continue;
    int ai = (int)xl_attr_num(c, "authorId", -1);
    GString *t = g_string_new(NULL);
    xmlNodePtr tx = od_xml_child(c, "text");
    OD_XML_FOREACH(r, tx) {
      if (od_xml_is(r, "rPh")) continue;
      char *s = od_xml_text(od_xml_is(r, "r") ? od_xml_child(r, "t") : r);
      if (s) g_string_append(t, s);
      g_free(s);
    }
    const char *author = ai >= 0 && ai < (int)authors->len ? authors->pdata[ai] : NULL;
    if (author && *author && g_str_has_prefix(t->str, author) && t->str[strlen(author)] == ':') {
      g_string_erase(t, 0, strlen(author) + 1);
      while (t->len && g_ascii_isspace(t->str[0])) g_string_erase(t, 0, 1);
    }
    sh_note_new(sh->x, rg.r1, rg.c1, author && !g_str_has_prefix(author, "tc=") ? author : NULL, t->str);
    g_string_free(t, TRUE);
  }
  g_ptr_array_unref(authors);
  xmlFreeDoc(doc);
}

static void parse_threaded(Xlsx *x, ShSheet *sh, const char *part) {
  GBytes *b = od_zip_get(x->zip, part);
  xmlDocPtr doc = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!doc) return;
  GHashTable *seen = g_hash_table_new(g_direct_hash, g_direct_equal);
  OD_XML_FOREACH(c, xmlDocGetRootElement(doc)) {
    ShRange rg;
    char *t = od_xml_is(c, "threadedComment") ? od_xml_text(od_xml_child(c, "text")) : NULL;
    if (t && attr_range(c, "ref", &rg)) {
      ShNote *n = (ShNote *)sh_note_at(sh->x, rg.r1, rg.c1);
      if (!n) n = sh_note_new(sh->x, rg.r1, rg.c1, NULL, "");
      char *s = g_hash_table_contains(seen, n) ? g_strconcat(n->text, "\n— ", t, NULL) : g_strdup(t);
      g_hash_table_add(seen, n);
      g_free(n->text);
      n->text = s;
    }
    g_free(t);
  }
  g_hash_table_destroy(seen);
  xmlFreeDoc(doc);
}

typedef struct { ShBook *book; Xlsx *x; ShSheet *sh; Rels rels; GHashTable *media; } Drw;

static const char *mime_of(const char *part) {
  char *e = od_ext(part);
  const char *m = !strcmp(e, "png") ? "image/png" : !strcmp(e, "jpg") || !strcmp(e, "jpeg") ? "image/jpeg" :
                  !strcmp(e, "gif") ? "image/gif" : !strcmp(e, "bmp") ? "image/bmp" : !strcmp(e, "svg") ? "image/svg+xml" :
                  !strcmp(e, "emf") ? "image/x-emf" : !strcmp(e, "wmf") ? "image/x-wmf" : !strcmp(e, "tif") || !strcmp(e, "tiff") ? "image/tiff" :
                  "application/octet-stream";
  g_free(e);
  return m;
}

static ShMedia *drw_media(Drw *d, const char *rid, const char *mime) {
  const char *part = rid ? g_hash_table_lookup(d->rels.by_id, rid) : NULL;
  if (!part) return NULL;
  ShMedia *m = g_hash_table_lookup(d->media, part);
  if (m) return sh_media_ref(m);
  GBytes *b = od_zip_get(d->x->zip, part);
  if (!b) return NULL;
  m = sh_media_new(b, mime ? mime : mime_of(part));
  g_bytes_unref(b);
  m->part = g_strdup(part);
  g_hash_table_insert(d->media, g_strdup(part), sh_media_ref(m));
  return m;
}

static guint32 dml_color(Xlsx *x, xmlNodePtr fill) {
  xmlNodePtr c = od_xml_child(fill, NULL);
  if (!c) return 0;
  static const char *names[] = {"lt1", "dk1", "lt2", "dk2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "hlink", "folHlink"};
  guint32 rgb = 0;
  char *v = od_xml_attr(c, od_xml_is(c, "sysClr") ? "lastClr" : "val");
  if (od_xml_is(c, "schemeClr")) {
    const char *s = !g_strcmp0(v, "bg1") ? "lt1" : !g_strcmp0(v, "tx1") ? "dk1" : !g_strcmp0(v, "bg2") ? "lt2" : !g_strcmp0(v, "tx2") ? "dk2" : v;
    for (int i = 0; s && i < 12; i++) if (!strcmp(s, names[i])) rgb = x->theme[i];
  } else if (od_xml_is(c, "prstClr")) {
    GdkRGBA p;
    if (v && gdk_rgba_parse(&p, v)) rgb = (guint32)(p.red * 255) << 16 | (guint32)(p.green * 255) << 8 | (guint32)(p.blue * 255);
  } else rgb = v ? strtoul(v, NULL, 16) : 0;
  g_free(v);
  double mod = 1, off = 0, shade = 1, tint = 1;
  OD_XML_FOREACH(k, c) {
    double val = xl_attr_num(k, "val", 100000) / 100000;
    if (od_xml_is(k, "lumMod")) mod = val;
    else if (od_xml_is(k, "lumOff")) off = val;
    else if (od_xml_is(k, "shade")) shade = val;
    else if (od_xml_is(k, "tint")) tint = val;
    else if (od_xml_is(k, "alpha") && val < 0.02) return 0;
  }
  if (mod != 1) rgb = xl_tint(rgb, mod - 1);
  if (off > 0) rgb = xl_tint(rgb, mod > 0 && mod < 1 ? CLAMP(off / MAX(off + mod * 0.5, 0.01), 0, 1) : off);
  if (shade != 1) rgb = xl_tint(rgb, shade - 1);
  if (tint != 1) rgb = xl_tint(rgb, 1 - tint);
  return SH_RGB(rgb);
}

typedef struct { double ox, oy, sx, sy; } Map;

static void parse_xfrm(ShObject *o, xmlNodePtr xf, const Map *map) {
  if (!xf) return;
  o->rotation = xl_attr_num(xf, "rot", 0) / 60000.0;
  o->flip_h = xl_attr_bool(xf, "flipH", FALSE);
  o->flip_v = xl_attr_bool(xf, "flipV", FALSE);
  xmlNodePtr off = od_xml_child(xf, "off"), ext = od_xml_child(xf, "ext");
  if (map && off && ext) {
    o->sub[0] = (xl_attr_num(off, "x", 0) - map->ox) * map->sx;
    o->sub[1] = (xl_attr_num(off, "y", 0) - map->oy) * map->sy;
    o->sub[2] = xl_attr_num(ext, "cx", 0) * map->sx;
    o->sub[3] = xl_attr_num(ext, "cy", 0) * map->sy;
  }
}

static ShObject *new_object(Drw *d, ShObjKind kind, const ShObject *anchor) {
  ShObject *o = sh_object_new(d->sh->x, kind);
  *o = *anchor;
  o->kind = kind;
  return o;
}

static void parse_shape(Drw *d, xmlNodePtr sp, const ShObject *anchor, const Map *map) {
  xmlNodePtr pr = od_xml_child(sp, "spPr"), style = od_xml_child(sp, "style"), c;
  ShObject *o = new_object(d, SH_OBJ_SHAPE, anchor);
  parse_xfrm(o, od_xml_child(pr, "xfrm"), map);
  o->geom = od_xml_attr(od_xml_child(pr, "prstGeom"), "prst");
  if (!o->geom) o->geom = g_strdup("rect");
  if ((c = od_xml_child(pr, "solidFill"))) o->fill = dml_color(d->x, c);
  else if ((c = od_xml_child(pr, "gradFill"))) o->fill = dml_color(d->x, od_xml_child(od_xml_child(c, "gsLst"), "gs"));
  else if (!od_xml_child(pr, "noFill") && (c = od_xml_child(style, "fillRef")) && xl_attr_num(c, "idx", 0) > 0) o->fill = dml_color(d->x, c);
  xmlNodePtr ln = od_xml_child(pr, "ln");
  o->line_w = xl_attr_num(ln, "w", EMU_PX) / EMU_PX;
  if ((c = od_xml_child(ln, "solidFill"))) o->line = dml_color(d->x, c);
  else if (!od_xml_child(ln, "noFill") && (c = od_xml_child(style, "lnRef")) && xl_attr_num(c, "idx", 0) > 0) o->line = dml_color(d->x, c);
  xmlNodePtr body = od_xml_child(sp, "txBody");
  if (body) {
    GString *t = g_string_new(NULL);
    gboolean first = TRUE;
    OD_XML_FOREACH(p, body) {
      if (!od_xml_is(p, "p")) continue;
      if (!first) g_string_append_c(t, '\n');
      first = FALSE;
      char *al = od_xml_attr(od_xml_child(p, "pPr"), "algn");
      if (!g_strcmp0(al, "ctr")) o->text_center = TRUE;
      g_free(al);
      OD_XML_FOREACH(r, p) {
        if (od_xml_is(r, "br")) g_string_append_c(t, '\n');
        xmlNodePtr tt = od_xml_child(r, "t");
        if (!tt || od_xml_is(r, "pPr")) continue;
        char *s = od_xml_text(tt);
        g_string_append(t, s ? s : "");
        g_free(s);
        xmlNodePtr rp = od_xml_child(r, "rPr");
        if (!o->text_size) o->text_size = xl_attr_num(rp, "sz", 0) / 100;
        if (xl_attr_bool(rp, "b", FALSE)) o->text_bold = TRUE;
        if (!o->text_color && (c = od_xml_child(rp, "solidFill"))) o->text_color = dml_color(d->x, c);
      }
    }
    if (!o->text_color && (c = od_xml_child(style, "fontRef"))) o->text_color = dml_color(d->x, c);
    if (t->len) o->text = g_string_free(t, FALSE);
    else g_string_free(t, TRUE);
  }
}

static gboolean parse_drawable(Drw *d, xmlNodePtr n, const ShObject *anchor, const Map *map) {
  if (od_xml_is(n, "pic")) {
    xmlNodePtr bf = od_xml_child(n, "blipFill"), blip = od_xml_child(bf, "blip");
    char *rid = od_xml_attr(blip, "embed");
    ShObject *o = new_object(d, SH_OBJ_IMAGE, anchor);
    o->media = drw_media(d, rid, NULL);
    g_free(rid);
    parse_xfrm(o, od_xml_child(od_xml_child(n, "spPr"), "xfrm"), map);
    xmlNodePtr sr = od_xml_child(bf, "srcRect");
    static const char *side[] = {"l", "t", "r", "b"};
    for (int i = 0; i < 4; i++) o->crop[i] = xl_attr_num(sr, side[i], 0) / 100000;
  } else if (od_xml_is(n, "graphicFrame")) {
    xmlNodePtr ch = od_xml_find(od_xml_child(n, "graphic"), "chart");
    char *rid = od_xml_attr(ch, "id");
    ShMedia *m = drw_media(d, rid, "application/vnd.openxmlformats-officedocument.drawingml.chart+xml");
    g_free(rid);
    if (!m) return FALSE;
    ShObject *o = new_object(d, SH_OBJ_CHART, anchor);
    o->media = m;
    parse_xfrm(o, od_xml_child(n, "xfrm"), map);
  } else if (od_xml_is(n, "sp") || od_xml_is(n, "cxnSp")) parse_shape(d, n, anchor, map);
  else if (od_xml_is(n, "grpSp")) {
    xmlNodePtr xf = od_xml_child(od_xml_child(n, "grpSpPr"), "xfrm");
    xmlNodePtr off = od_xml_child(xf, "chOff"), ext = od_xml_child(xf, "chExt");
    double cx = xl_attr_num(ext, "cx", 0), cy = xl_attr_num(ext, "cy", 0);
    if (cx <= 0 || cy <= 0) return FALSE;
    Map m = {xl_attr_num(off, "x", 0), xl_attr_num(off, "y", 0), 1 / cx, 1 / cy};
    if (map) {
      xmlNodePtr o2 = od_xml_child(xf, "off"), e2 = od_xml_child(xf, "ext");
      double gx = xl_attr_num(e2, "cx", 0), gy = xl_attr_num(e2, "cy", 0);
      if (gx <= 0 || gy <= 0) return FALSE;
      m.sx = gx / cx * map->sx; m.sy = gy / cy * map->sy;
      m.ox -= (xl_attr_num(o2, "x", 0) - map->ox) * map->sx / m.sx;
      m.oy -= (xl_attr_num(o2, "y", 0) - map->oy) * map->sy / m.sy;
    }
    OD_XML_FOREACH(k, n) parse_drawable(d, k, anchor, &m);
  } else if (od_xml_is(n, "AlternateContent")) {
    xmlNodePtr order[] = {od_xml_child(n, "Choice"), od_xml_child(n, "Fallback")};
    for (int i = 0; i < 2; i++) {
      gboolean any = FALSE;
      OD_XML_FOREACH(k, order[i]) any |= parse_drawable(d, k, anchor, map);
      if (any) return TRUE;
    }
    return FALSE;
  } else return FALSE;
  return TRUE;
}

static void anchor_corner(xmlNodePtr n, int *r, int *c, double *dx, double *dy) {
  const char *names[] = {"col", "colOff", "row", "rowOff"};
  double v[4] = {0};
  for (int i = 0; i < 4; i++) {
    char *t = n ? od_xml_text(od_xml_child(n, names[i])) : NULL;
    if (t) v[i] = g_ascii_strtod(t, NULL);
    g_free(t);
  }
  *c = (int)CLAMP(v[0], 0, SH_MAX_COLS - 1); *dx = v[1] / EMU_PX;
  *r = (int)CLAMP(v[2], 0, SH_MAX_ROWS - 1); *dy = v[3] / EMU_PX;
}

static void parse_drawing(ShBook *book, Xlsx *x, ShSheet *sh, const char *part) {
  GBytes *b = od_zip_get(x->zip, part);
  xmlDocPtr doc = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!doc) return;
  Drw d = {book, x, sh, {0}, g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)sh_media_unref)};
  xl_rels_load(x->zip, part, &d.rels);
  int index = 0;
  OD_XML_FOREACH(a, xmlDocGetRootElement(doc)) {
    ShObject o = {0};
    o.index = index++;
    if (od_xml_is(a, "twoCellAnchor")) {
      char *ea = od_xml_attr(a, "editAs");
      o.anchor = SH_ANCHOR_TWO;
      o.edit_as = !g_strcmp0(ea, "oneCell") ? 1 : !g_strcmp0(ea, "absolute") ? 2 : 0;
      g_free(ea);
      anchor_corner(od_xml_child(a, "from"), &o.r1, &o.c1, &o.dx1, &o.dy1);
      anchor_corner(od_xml_child(a, "to"), &o.r2, &o.c2, &o.dx2, &o.dy2);
    } else if (od_xml_is(a, "oneCellAnchor") || od_xml_is(a, "absoluteAnchor")) {
      o.anchor = od_xml_is(a, "oneCellAnchor") ? SH_ANCHOR_ONE : SH_ANCHOR_ABS;
      if (o.anchor == SH_ANCHOR_ONE) anchor_corner(od_xml_child(a, "from"), &o.r1, &o.c1, &o.dx1, &o.dy1);
      else {
        o.dx1 = xl_attr_num(od_xml_child(a, "pos"), "x", 0) / EMU_PX;
        o.dy1 = xl_attr_num(od_xml_child(a, "pos"), "y", 0) / EMU_PX;
      }
      o.w = xl_attr_num(od_xml_child(a, "ext"), "cx", 0) / EMU_PX;
      o.h = xl_attr_num(od_xml_child(a, "ext"), "cy", 0) / EMU_PX;
    } else continue;
    OD_XML_FOREACH(n, a) if (parse_drawable(&d, n, &o, NULL)) break;
  }
  g_hash_table_destroy(d.media);
  xl_rels_free(&d.rels);
  xmlFreeDoc(doc);
}

static const char *const extra_names[] = {"autoFilter", "conditionalFormatting", "dataValidations", "hyperlinks",
                                          "drawing", "legacyDrawing", "tableParts", "extLst", NULL};

gboolean xl_is_extra(const char *element) { return g_strv_contains(extra_names, element); }

static const char *rel_part(Rels *rels, xmlNodePtr n) {
  char *rid = od_xml_attr(n, "id");
  const char *part = rid ? g_hash_table_lookup(rels->by_id, rid) : NULL;
  g_free(rid);
  return part;
}

void xl_parse_extra(ShBook *book, Xlsx *x, ShSheet *sh, Rels *rels, xmlNodePtr n) {
  if (od_xml_is(n, "autoFilter")) {
    sh_filter_free(sh->x->filter);
    sh->x->filter = parse_filter(n);
  } else if (od_xml_is(n, "conditionalFormatting")) parse_cond(book, x, sh, n);
  else if (od_xml_is(n, "dataValidations")) { OD_XML_FOREACH(v, n) parse_valid(sh, v); }
  else if (od_xml_is(n, "hyperlinks")) {
    OD_XML_FOREACH(h, n) {
      ShRange rg;
      if (!attr_range(h, "ref", &rg)) continue;
      char *rid = od_xml_attr(h, "id"), *loc = od_xml_attr(h, "location");
      const char *url = rid ? g_hash_table_lookup(rels->external, rid) : NULL;
      char *full = url && loc ? g_strconcat(url, "#", loc, NULL) : g_strdup(url);
      ShLink *l = sh_link_new(sh->x, rg, full, url ? NULL : loc);
      l->tip = od_xml_attr(h, "tooltip");
      g_free(rid); g_free(loc); g_free(full);
    }
  } else if (od_xml_is(n, "drawing")) {
    const char *part = rel_part(rels, n);
    if (part) parse_drawing(book, x, sh, part);
  } else if (od_xml_is(n, "legacyDrawing")) {
    const char *c = g_hash_table_lookup(rels->by_type, "comments"), *t = g_hash_table_lookup(rels->by_type, "threadedComment");
    if (c) parse_comments(x, sh, c);
    if (t) parse_threaded(x, sh, t);
  } else if (od_xml_is(n, "tableParts")) {
    OD_XML_FOREACH(t, n) {
      const char *part = rel_part(rels, t);
      if (part) parse_table(x, sh, part);
    }
  } else if (od_xml_is(n, "extLst")) {
    OD_XML_FOREACH(e, n) {
      xmlNodePtr list = od_xml_child(e, "conditionalFormattings");
      OD_XML_FOREACH(c, list) parse_cond(book, x, sh, c);
      list = od_xml_child(e, "dataValidations");
      OD_XML_FOREACH(v, list) parse_valid(sh, v);
    }
  }
}

void xl_parse_names(ShBook *book, Xlsx *x, xmlNodePtr names) {
  OD_XML_FOREACH(n, names) {
    char *name = od_xml_attr(n, "name"), *f = node_formula(n);
    int file_ix = (int)xl_attr_num(n, "localSheetId", -1), ix = -1;
    if (file_ix >= 0 && file_ix < (int)x->sheet_ix->len) ix = g_array_index(x->sheet_ix, int, file_ix);
    if (name && f && (file_ix < 0 || ix >= 0)) sh_name_add(book->names, name, f, ix)->hidden = xl_attr_bool(n, "hidden", FALSE);
    g_free(name); g_free(f);
  }
}

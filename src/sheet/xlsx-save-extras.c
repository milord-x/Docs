#include "xlsx-priv.h"
#include "newchart.h"
#include <string.h>
#include <math.h>

#define EMU_PX 9525.0

static void attr(GString *o, const char *name, const char *v) {
  if (!v) return;
  g_string_append_printf(o, " %s=\"", name);
  xl_escape(o, v, TRUE);
  g_string_append_c(o, '"');
}

static void formula_el(GString *o, const char *tag, const char *f) {
  if (!f) return;
  char *x = sh_formula_to_xlsx(f);
  g_string_append_printf(o, "<%s>", tag);
  xl_escape(o, x, FALSE);
  g_string_append_printf(o, "</%s>", tag);
  g_free(x);
}

static const char *const op_names[] = {"between", "notBetween", "equal", "notEqual", "greaterThan", "lessThan",
                                       "greaterThanOrEqual", "lessThanOrEqual"};

static int str_cmp(gconstpointer a, gconstpointer b) { return strcmp(*(char *const *)a, *(char *const *)b); }

char *xl_filter_xml(const ShFilter *f) {
  GString *o = g_string_new("<autoFilter ref=\"");
  char *t = xl_range_text(&f->range);
  g_string_append_printf(o, "%s\">", t);
  g_free(t);
  for (int col = f->range.c1; col <= f->range.c2; col++) {
    const ShFilterCol *c = sh_filter_col((ShFilter *)f, col, FALSE);
    if (!c) continue;
    g_string_append_printf(o, "<filterColumn colId=\"%d\">", col - f->range.c1);
    if (c->raw) g_string_append(o, c->raw);
    else if (c->n_custom) {
      g_string_append_printf(o, "<customFilters%s>", c->and_ ? " and=\"1\"" : "");
      for (int i = 0; i < c->n_custom; i++) {
        g_string_append(o, "<customFilter");
        if (c->op[i] != SH_OP_EQ) attr(o, "operator", op_names[c->op[i]]);
        attr(o, "val", c->val[i] ? c->val[i] : "");
        g_string_append(o, "/>");
      }
      g_string_append(o, "</customFilters>");
    } else {
      g_string_append_printf(o, "<filters%s>", c->blanks ? " blank=\"1\"" : "");
      guint n = 0;
      gpointer *keys = c->values ? g_hash_table_get_keys_as_array(c->values, &n) : NULL;
      if (n) qsort(keys, n, sizeof *keys, str_cmp);
      for (guint i = 0; i < n; i++) { g_string_append(o, "<filter"); attr(o, "val", keys[i]); g_string_append(o, "/>"); }
      g_free(keys);
      g_string_append(o, "</filters>");
    }
    g_string_append(o, "</filterColumn>");
  }
  g_string_append(o, "</autoFilter>");
  return g_string_free(o, FALSE);
}

char *xl_links_xml(XlPkg *p, const char *part, const ShExtras *x) {
  if (!x->links->len) return NULL;
  GString *o = g_string_new("<hyperlinks>");
  for (guint i = 0; i < x->links->len; i++) {
    const ShLink *l = x->links->pdata[i];
    char *t = xl_range_text(&l->range);
    g_string_append_printf(o, "<hyperlink ref=\"%s\"", t);
    g_free(t);
    if (l->url) {
      char *hash = strchr(l->url, '#'), *url = hash ? g_strndup(l->url, hash - l->url) : g_strdup(l->url);
      char *id = xl_pkg_relate(p, part, XL_REL "hyperlink", *url ? url : l->url, TRUE);
      g_string_append_printf(o, " r:id=\"%s\"", id);
      if (hash && *url) attr(o, "location", hash + 1);
      g_free(id); g_free(url);
    } else attr(o, "location", l->location);
    attr(o, "tooltip", l->tip);
    g_string_append(o, "/>");
  }
  g_string_append(o, "</hyperlinks>");
  return g_string_free(o, FALSE);
}

static void rgb(GString *o, const char *tag, guint32 c) { g_string_append_printf(o, "<%s rgb=\"FF%06X\"/>", tag, c & 0xFFFFFF); }

static int add_dxf(GString *o, int *n, const ShDxf *d) {
  if (!d->mask) return -1;
  g_string_append(o, "<dxf>");
  if (d->mask & (SH_DX_BOLD | SH_DX_ITALIC | SH_DX_UNDERLINE | SH_DX_STRIKE | SH_DX_COLOR)) {
    g_string_append(o, "<font>");
    if (d->mask & SH_DX_BOLD) g_string_append_printf(o, "<b val=\"%d\"/>", d->bold);
    if (d->mask & SH_DX_ITALIC) g_string_append_printf(o, "<i val=\"%d\"/>", d->italic);
    if (d->mask & SH_DX_STRIKE) g_string_append_printf(o, "<strike val=\"%d\"/>", d->strike);
    if ((d->mask & SH_DX_COLOR) && d->color) rgb(o, "color", d->color);
    if (d->mask & SH_DX_UNDERLINE) g_string_append(o, d->underline ? "<u/>" : "<u val=\"none\"/>");
    g_string_append(o, "</font>");
  }
  if ((d->mask & SH_DX_NUMFMT) && d->numfmt) {
    g_string_append_printf(o, "<numFmt numFmtId=\"%d\"", 400 + *n);
    attr(o, "formatCode", d->numfmt);
    g_string_append(o, "/>");
  }
  if ((d->mask & SH_DX_FILL) && d->fill) {
    g_string_append(o, "<fill><patternFill patternType=\"solid\">");
    rgb(o, "fgColor", d->fill);
    rgb(o, "bgColor", d->fill);
    g_string_append(o, "</patternFill></fill>");
  }
  if (d->mask & SH_DX_BORDER) {
    static const char *const side[] = {"left", "right", "top", "bottom"};
    static const int map[] = {SH_SIDE_L, SH_SIDE_R, SH_SIDE_T, SH_SIDE_B};
    static const char *const style[] = {NULL, "thin", "medium", "thick", "dashed", "dotted", "double", "hair"};
    g_string_append(o, "<border>");
    for (int i = 0; i < 4; i++) {
      int s = map[i], b = d->border[s];
      if (!b || b > 7) continue;
      g_string_append_printf(o, "<%s style=\"%s\">", side[i], style[b]);
      rgb(o, "color", d->bcolor[s]);
      g_string_append_printf(o, "</%s>", side[i]);
    }
    g_string_append(o, "</border>");
  }
  g_string_append(o, "</dxf>");
  return (*n)++;
}

static char *rule_formula(const ShCond *c, const char *cell) {
  char *q = NULL;
  if (c->text) { char **v = g_strsplit(c->text, "\"", -1); q = g_strjoinv("\"\"", v); g_strfreev(v); }
  char *f = NULL;
  switch (c->type) {
  case SH_CF_CONTAINS: f = g_strdup_printf("NOT(ISERROR(SEARCH(\"%s\",%s)))", q ? q : "", cell); break;
  case SH_CF_NOT_CONTAINS: f = g_strdup_printf("ISERROR(SEARCH(\"%s\",%s))", q ? q : "", cell); break;
  case SH_CF_BEGINS: f = g_strdup_printf("LEFT(%s,LEN(\"%s\"))=\"%s\"", cell, q ? q : "", q ? q : ""); break;
  case SH_CF_ENDS: f = g_strdup_printf("RIGHT(%s,LEN(\"%s\"))=\"%s\"", cell, q ? q : "", q ? q : ""); break;
  case SH_CF_BLANKS: f = g_strdup_printf("LEN(TRIM(%s))=0", cell); break;
  case SH_CF_NOT_BLANKS: f = g_strdup_printf("LEN(TRIM(%s))>0", cell); break;
  case SH_CF_ERRORS: f = g_strdup_printf("ISERROR(%s)", cell); break;
  case SH_CF_NOT_ERRORS: f = g_strdup_printf("NOT(ISERROR(%s))", cell); break;
  default: break;
  }
  g_free(q);
  return f;
}

static void cfvo(GString *o, const ShCfvo *v) {
  static const char *const t[] = {"min", "max", "num", "percent", "percentile", "formula", "min", "max"};
  g_string_append_printf(o, "<cfvo type=\"%s\"", t[v->type]);
  attr(o, "val", v->val);
  if (v->gt) g_string_append(o, " gte=\"0\"");
  g_string_append(o, "/>");
}

void xl_conds_xml(GString *o, const ShExtras *x, GString *dxfs, int *n_dxfs) {
  static const char *const names[] = {"cellIs", "expression", "colorScale", "dataBar", "iconSet", "top10", "aboveAverage",
    "duplicateValues", "uniqueValues", "containsText", "notContainsText", "beginsWith", "endsWith", "containsBlanks",
    "notContainsBlanks", "containsErrors", "notContainsErrors", "timePeriod"};
  static const char *const text_ops[] = {"containsText", "notContains", "beginsWith", "endsWith"};
  for (guint i = 0; i < x->conds->len; i++) {
    const ShCond *c = x->conds->pdata[i];
    if (!c->ranges->len) continue;
    char *sq = xl_ranges_text(c->ranges);
    g_string_append_printf(o, "<conditionalFormatting sqref=\"%s\"><cfRule type=\"%s\"", sq, names[c->type]);
    g_free(sq);
    int dx = add_dxf(dxfs, n_dxfs, &c->dxf);
    if (dx >= 0) g_string_append_printf(o, " dxfId=\"%d\"", dx);
    g_string_append_printf(o, " priority=\"%d\"", c->priority > 0 ? c->priority : (int)i + 1);
    if (c->stop) g_string_append(o, " stopIfTrue=\"1\"");
    if (c->type == SH_CF_CELL_IS) attr(o, "operator", op_names[c->op]);
    if (c->type >= SH_CF_CONTAINS && c->type <= SH_CF_ENDS) { attr(o, "operator", text_ops[c->type - SH_CF_CONTAINS]); attr(o, "text", c->text ? c->text : ""); }
    if (c->type == SH_CF_TIME_PERIOD) attr(o, "timePeriod", c->text);
    if (c->type == SH_CF_TOP10) g_string_append_printf(o, "%s%s rank=\"%d\"", c->percent ? " percent=\"1\"" : "", c->bottom ? " bottom=\"1\"" : "", c->rank);
    if (c->type == SH_CF_ABOVE_AVERAGE) {
      g_string_append_printf(o, "%s%s", c->below ? " aboveAverage=\"0\"" : "", c->equal ? " equalAverage=\"1\"" : "");
      if (c->stddev) g_string_append_printf(o, " stdDev=\"%d\"", c->stddev);
    }
    g_string_append_c(o, '>');
    if (c->f[0]) { formula_el(o, "formula", c->f[0]); formula_el(o, "formula", c->f[1]); }
    else {
      int r, col;
      sh_ranges_origin(c->ranges, &r, &col);
      char *cell = sh_ref_name(r, col), *f = rule_formula(c, cell);
      formula_el(o, "formula", f);
      g_free(cell); g_free(f);
    }
    if (c->type == SH_CF_COLOR_SCALE || c->type == SH_CF_DATA_BAR || c->type == SH_CF_ICON_SET) {
      const char *el = names[c->type];
      g_string_append_printf(o, "<%s", el);
      if (c->type == SH_CF_ICON_SET) { attr(o, "iconSet", c->icons); if (c->reverse) g_string_append(o, " reverse=\"1\""); }
      if (c->type == SH_CF_DATA_BAR && (c->bar_min_len || c->bar_max_len != 100))
        g_string_append_printf(o, " minLength=\"%d\" maxLength=\"%d\"", c->bar_min_len, c->bar_max_len);
      if (c->hide_value && c->type != SH_CF_COLOR_SCALE) g_string_append(o, " showValue=\"0\"");
      g_string_append_c(o, '>');
      for (int k = 0; k < c->n_cfvo; k++) cfvo(o, &c->cfvo[k]);
      int nc = c->type == SH_CF_COLOR_SCALE ? c->n_cfvo : c->type == SH_CF_DATA_BAR ? 1 : 0;
      for (int k = 0; k < nc; k++) rgb(o, "color", c->colors[k]);
      g_string_append_printf(o, "</%s>", el);
    }
    g_string_append(o, "</cfRule></conditionalFormatting>");
  }
}

void xl_valids_xml(GString *o, const ShExtras *x) {
  static const char *const types[] = {"none", "whole", "decimal", "list", "date", "time", "textLength", "custom"};
  int n = 0;
  for (guint i = 0; i < x->valids->len; i++) n += ((ShValid *)x->valids->pdata[i])->ranges->len > 0;
  if (!n) return;
  g_string_append_printf(o, "<dataValidations count=\"%d\">", n);
  for (guint i = 0; i < x->valids->len; i++) {
    const ShValid *v = x->valids->pdata[i];
    if (!v->ranges->len) continue;
    g_string_append_printf(o, "<dataValidation type=\"%s\"", types[v->type]);
    if (v->error_style) attr(o, "errorStyle", v->error_style == 1 ? "warning" : "information");
    if (v->op && v->type != SH_DV_LIST && v->type != SH_DV_CUSTOM) attr(o, "operator", op_names[v->op]);
    if (v->allow_blank) g_string_append(o, " allowBlank=\"1\"");
    if (v->no_dropdown) g_string_append(o, " showDropDown=\"1\"");
    if (v->show_prompt) g_string_append(o, " showInputMessage=\"1\"");
    if (v->show_error) g_string_append(o, " showErrorMessage=\"1\"");
    attr(o, "errorTitle", v->error_title); attr(o, "error", v->error);
    attr(o, "promptTitle", v->prompt_title); attr(o, "prompt", v->prompt);
    char *sq = xl_ranges_text(v->ranges);
    attr(o, "sqref", sq);
    g_free(sq);
    g_string_append_c(o, '>');
    formula_el(o, "formula1", v->f[0]);
    formula_el(o, "formula2", v->f[1]);
    g_string_append(o, "</dataValidation>");
  }
  g_string_append(o, "</dataValidations>");
}

static void corner(GString *o, const char *tag, int r, int c, double dx, double dy) {
  g_string_append_printf(o, "<xdr:%s><xdr:col>%d</xdr:col><xdr:colOff>%.0f</xdr:colOff><xdr:row>%d</xdr:row><xdr:rowOff>%.0f</xdr:rowOff></xdr:%s>",
                         tag, c, MAX(dx, 0) * EMU_PX, r, MAX(dy, 0) * EMU_PX, tag);
}

static const char *image_ext(const char *mime) {
  static const char *const m[][2] = {{"image/png", "png"}, {"image/jpeg", "jpeg"}, {"image/gif", "gif"}, {"image/bmp", "bmp"},
    {"image/tiff", "tiff"}, {"image/x-emf", "emf"}, {"image/x-wmf", "wmf"}};
  for (guint i = 0; mime && i < G_N_ELEMENTS(m); i++) if (!strcmp(mime, m[i][0])) return m[i][1];
  return NULL;
}

static void drop_links(xmlNodePtr n) {
  for (xmlNodePtr c = n->children, next; c; c = next) {
    next = c->next;
    if (c->type != XML_ELEMENT_NODE) continue;
    if (od_xml_is(c, "externalData") || od_xml_is(c, "userShapes") || od_xml_is(c, "blipFill") || od_xml_is(c, "extLst") || od_xml_is(c, "legacyDrawingHF")) { xmlUnlinkNode(c); xmlFreeNode(c); }
    else drop_links(c);
  }
}

static GBytes *chart_part(ShBook *book, ShSheet *sh, const ShMedia *m) {
  ShChartSpec *c = sh_chart_spec(book, sh, m->bytes);
  if (c) {
    GBytes *b = sh_chart_xml(book, sh, c);
    sh_chart_spec_free(c);
    return b;
  }
  xmlDocPtr doc = od_xml_parse(m->bytes);
  if (!doc) return NULL;
  drop_links(xmlDocGetRootElement(doc));
  GBytes *b = od_xml_dump(doc);
  xmlFreeDoc(doc);
  return b;
}

#define CHART_CT "application/vnd.openxmlformats-officedocument.drawingml.chart+xml"
#define CHART_NS "http://schemas.openxmlformats.org/drawingml/2006/chart"

static gboolean put_object(GString *o, XlPkg *p, const char *drawing, ShBook *book, ShSheet *sh, const ShObject *ob, int id) {
  gboolean chart = ob->kind == SH_OBJ_CHART;
  if (!ob->media || !ob->media->bytes || (!chart && ob->kind != SH_OBJ_IMAGE)) return FALSE;
  const char *ext = chart ? NULL : image_ext(ob->media->mime);
  GBytes *bytes = chart ? chart_part(book, sh, ob->media) : ext ? g_bytes_ref(ob->media->bytes) : NULL;
  if (!bytes) return FALSE;
  char *pat = chart ? g_strdup("xl/charts/chart%d.xml") : g_strdup_printf("xl/media/image%%d.%s", ext), *part = xl_pkg_new_part(p, pat);
  xl_pkg_put(p, part, bytes);
  if (chart) xl_pkg_type(p, part, CHART_CT);
  else xl_pkg_default(p, ext, ob->media->mime);
  char *rid = xl_pkg_relate(p, drawing, chart ? XL_REL "chart" : XL_REL "image", part, FALSE);
  const char *tag = ob->anchor == SH_ANCHOR_TWO ? "twoCellAnchor" : ob->anchor == SH_ANCHOR_ONE ? "oneCellAnchor" : "absoluteAnchor";
  g_string_append_printf(o, "<xdr:%s%s>", tag, ob->anchor != SH_ANCHOR_TWO ? "" : ob->edit_as == 2 ? " editAs=\"absolute\"" : ob->edit_as == 1 ? " editAs=\"oneCell\"" : "");
  if (ob->anchor == SH_ANCHOR_ABS) g_string_append_printf(o, "<xdr:pos x=\"%.0f\" y=\"%.0f\"/>", ob->dx1 * EMU_PX, ob->dy1 * EMU_PX);
  else corner(o, "from", ob->r1, ob->c1, ob->dx1, ob->dy1);
  if (ob->anchor == SH_ANCHOR_TWO) corner(o, "to", ob->r2, ob->c2, ob->dx2, ob->dy2);
  else g_string_append_printf(o, "<xdr:ext cx=\"%.0f\" cy=\"%.0f\"/>", ob->w * EMU_PX, ob->h * EMU_PX);
  char *name = g_strdup_printf(chart ? _("Диаграмма %d") : _("Рисунок %d"), id);
  if (chart)
    g_string_append_printf(o, "<xdr:graphicFrame macro=\"\"><xdr:nvGraphicFramePr><xdr:cNvPr id=\"%d\" name=\"%s\"/><xdr:cNvGraphicFramePr/></xdr:nvGraphicFramePr>"
                              "<xdr:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/></xdr:xfrm><a:graphic><a:graphicData uri=\"" CHART_NS "\">"
                              "<c:chart xmlns:c=\"" CHART_NS "\" r:id=\"%s\"/></a:graphicData></a:graphic></xdr:graphicFrame>", id + 1, name, rid);
  else {
    g_string_append_printf(o, "<xdr:pic><xdr:nvPicPr><xdr:cNvPr id=\"%d\" name=\"%s\"/><xdr:cNvPicPr><a:picLocks noChangeAspect=\"1\"/></xdr:cNvPicPr></xdr:nvPicPr>"
                              "<xdr:blipFill><a:blip r:embed=\"%s\"/>", id + 1, name, rid);
    if (ob->crop[0] || ob->crop[1] || ob->crop[2] || ob->crop[3])
      g_string_append_printf(o, "<a:srcRect l=\"%.0f\" t=\"%.0f\" r=\"%.0f\" b=\"%.0f\"/>", ob->crop[0] * 1e5, ob->crop[1] * 1e5, ob->crop[2] * 1e5, ob->crop[3] * 1e5);
    g_string_append(o, "<a:stretch><a:fillRect/></a:stretch></xdr:blipFill><xdr:spPr><a:xfrm");
    if (ob->rotation) g_string_append_printf(o, " rot=\"%.0f\"", ob->rotation * 60000);
    g_string_append_printf(o, "%s%s><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%.0f\" cy=\"%.0f\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></xdr:spPr></xdr:pic>",
                           ob->flip_h ? " flipH=\"1\"" : "", ob->flip_v ? " flipV=\"1\"" : "", MAX(ob->w, 1) * EMU_PX, MAX(ob->h, 1) * EMU_PX);
  }
  g_string_append_printf(o, "<xdr:clientData/></xdr:%s>", tag);
  g_free(name); g_free(rid); g_free(part); g_free(pat);
  return TRUE;
}

#define DRAWING_OPEN "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n" \
  "<xdr:wsDr xmlns:xdr=\"http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing\" " \
  "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" " \
  "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"

void xl_objects_xml(GString *out, XlPkg *p, const char *sheet_part, ShBook *book, ShSheet *sh) {
  char *part = xl_pkg_new_part(p, "xl/drawings/drawing%d.xml");
  g_hash_table_replace(p->parts, g_strdup(part), NULL);
  GString *o = g_string_new(DRAWING_OPEN);
  int id = 1;
  for (guint i = 0; i < sh->x->objects->len; i++) id += put_object(o, p, part, book, sh, sh->x->objects->pdata[i], id);
  if (id > 1) {
    g_string_append(o, "</xdr:wsDr>");
    xl_pkg_put(p, part, g_string_free_to_bytes(o));
    xl_pkg_type(p, part, "application/vnd.openxmlformats-officedocument.drawing+xml");
    char *rid = xl_pkg_relate(p, sheet_part, XL_REL "drawing", part, FALSE);
    g_string_append_printf(out, "<drawing r:id=\"%s\"/>", rid);
    g_free(rid);
  } else {
    g_hash_table_remove(p->parts, part);
    g_string_free(o, TRUE);
  }
  g_free(part);
}

static void set_int(xmlNodePtr parent, const char *name, double v) {
  xmlNodePtr n = od_xml_child(parent, name);
  char t[32];
  g_snprintf(t, sizeof t, "%.0f", v);
  if (n) xmlNodeSetContent(n, (const xmlChar *)t);
}

static void set_corner(xmlNodePtr n, int r, int c, double dx, double dy) {
  set_int(n, "col", c); set_int(n, "colOff", MAX(dx, 0) * EMU_PX);
  set_int(n, "row", r); set_int(n, "rowOff", MAX(dy, 0) * EMU_PX);
}

static void set_pair(xmlNodePtr n, const char *a, double x, const char *b, double y) {
  char t[32];
  if (!n) return;
  g_snprintf(t, sizeof t, "%.0f", x); xmlSetProp(n, (const xmlChar *)a, (const xmlChar *)t);
  g_snprintf(t, sizeof t, "%.0f", y); xmlSetProp(n, (const xmlChar *)b, (const xmlChar *)t);
}

static void set_xfrm(xmlNodePtr parent, const ShObject *o) {
  OD_XML_FOREACH(n, parent) {
    if (od_xml_is(n, "AlternateContent") || od_xml_is(n, "Choice") || od_xml_is(n, "Fallback")) { set_xfrm(n, o); continue; }
    xmlNodePtr xf = od_xml_is(n, "graphicFrame") ? od_xml_child(n, "xfrm") :
                    od_xml_child(od_xml_child(n, od_xml_is(n, "grpSp") ? "grpSpPr" : "spPr"), "xfrm");
    if (!xf) continue;
    double x = o->box[0], y = o->box[1], w = o->box[2] - x, h = o->box[3] - y;
    set_pair(od_xml_child(xf, "off"), "x", x * EMU_PX, "y", y * EMU_PX);
    set_pair(od_xml_child(xf, "ext"), "cx", w * EMU_PX, "cy", h * EMU_PX);
  }
}

static void collect_ids(xmlNodePtr n, GHashTable *ids) {
  for (xmlAttrPtr a = n->properties; a; a = a->next)
    if (a->ns && strstr((const char *)a->ns->href, "/relationships")) {
      xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
      if (v) g_hash_table_add(ids, g_strdup((const char *)v));
      xmlFree(v);
    }
  OD_XML_FOREACH(c, n) collect_ids(c, ids);
}

static gboolean part_used(XlPkg *p, const char *part) {
  GPtrArray *names = od_zip_names(p->zip);
  gboolean used = FALSE;
  for (guint i = 0; i < names->len && !used; i++) {
    const char *n = names->pdata[i];
    if (!g_str_has_suffix(n, ".rels")) continue;
    char *dir = g_path_get_dirname(n), *home = g_path_get_dirname(dir), *base = g_path_get_basename(n);
    base[strlen(base) - 5] = 0;
    char *owner = !strcmp(home, ".") ? g_strdup(base) : g_build_filename(home, base, NULL);
    gboolean gone = g_hash_table_contains(p->parts, owner) && !g_hash_table_lookup(p->parts, owner);
    xmlDocPtr own = gone ? NULL : g_hash_table_lookup(p->rels, owner), doc = own;
    if (!gone && !own) {
      GBytes *b = od_zip_get(p->zip, n);
      doc = od_xml_parse(b);
      if (b) g_bytes_unref(b);
    }
    OD_XML_FOREACH(r, doc ? xmlDocGetRootElement(doc) : NULL) {
      char *t = od_xml_attr(r, "Target"), *full = xl_resolve(home, t);
      used |= !g_strcmp0(full, part);
      g_free(t); g_free(full);
    }
    if (doc && doc != own) xmlFreeDoc(doc);
    g_free(dir); g_free(home); g_free(base); g_free(owner);
  }
  return used;
}

static void drop_unused(XlPkg *p, const char *part, int depth) {
  if (depth > 4 || !od_zip_has(p->zip, part) || part_used(p, part)) return;
  Rels r;
  xl_rels_load(p->zip, part, &r);
  xl_pkg_drop(p, part);
  GHashTableIter it;
  gpointer v;
  if (r.by_id) {
    g_hash_table_iter_init(&it, r.by_id);
    while (g_hash_table_iter_next(&it, NULL, &v)) if (v) drop_unused(p, v, depth + 1);
    char *rp = xl_rels_path(part);
    if (od_zip_has(p->zip, rp)) g_hash_table_replace(p->parts, g_strdup(rp), NULL);
    g_free(rp);
  }
  xl_rels_free(&r);
}

static gboolean is_gone(const ShExtras *x, int index) {
  for (guint i = 0; x->gone && i < x->gone->len; i++) if (g_array_index(x->gone, int, i) == index) return TRUE;
  return FALSE;
}

static void top_id(xmlNodePtr n, int *id) {
  OD_XML_FOREACH(c, n) {
    if (od_xml_is(c, "cNvPr")) *id = MAX(*id, (int)xl_attr_num(c, "id", 0));
    else top_id(c, id);
  }
}

gboolean xl_patch_objects(XlPkg *p, const char *sheet_part, ShBook *book, ShSheet *sh) {
  const ShExtras *x = sh->x;
  gboolean any = x->gone && x->gone->len, fresh = FALSE;
  for (guint i = 0; i < x->objects->len; i++) {
    const ShObject *o = x->objects->pdata[i];
    any |= o->moved;
    fresh |= o->index < 0;
    if (o->index >= 0 && o->kind == SH_OBJ_CHART && o->media && o->media->edited && o->media->part) {
      GBytes *b = sh_chart_fresh(book, sh, o->media->bytes);
      xl_pkg_put(p, o->media->part, b);
    }
  }
  if (!any && !fresh) return TRUE;
  Rels sr, dr;
  xl_rels_load(p->zip, sheet_part, &sr);
  const char *part = sr.by_type ? g_hash_table_lookup(sr.by_type, "drawing") : NULL;
  GBytes *b = part ? xl_pkg_get(p, part) : NULL;
  xmlDocPtr doc = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!doc) { xl_rels_free(&sr); return !fresh; }
  GHashTable *dead = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL), *live = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  int index = 0;
  for (xmlNodePtr a = xmlDocGetRootElement(doc)->children, next; a; a = next) {
    next = a->next;
    if (a->type != XML_ELEMENT_NODE) continue;
    int ix = index++;
    if (is_gone(x, ix)) { collect_ids(a, dead); xmlUnlinkNode(a); xmlFreeNode(a); continue; }
    for (guint i = 0; i < x->objects->len; i++) {
      const ShObject *o = x->objects->pdata[i];
      if (o->index != ix || !o->moved) continue;
      if (o->anchor == SH_ANCHOR_ABS) set_pair(od_xml_child(a, "pos"), "x", o->dx1 * EMU_PX, "y", o->dy1 * EMU_PX);
      else set_corner(od_xml_child(a, "from"), o->r1, o->c1, o->dx1, o->dy1);
      if (o->anchor == SH_ANCHOR_TWO) set_corner(od_xml_child(a, "to"), o->r2, o->c2, o->dx2, o->dy2);
      else set_pair(od_xml_child(a, "ext"), "cx", o->w * EMU_PX, "cy", o->h * EMU_PX);
      set_xfrm(a, o);
      break;
    }
  }
  collect_ids(xmlDocGetRootElement(doc), live);
  xl_rels_load(p->zip, part, &dr);
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init(&it, dead);
  while (g_hash_table_iter_next(&it, &k, NULL)) {
    const char *target = dr.by_id && !g_hash_table_contains(live, k) ? g_hash_table_lookup(dr.by_id, k) : NULL;
    if (!target) continue;
    gboolean shared = FALSE;
    GHashTableIter i2;
    gpointer k2;
    g_hash_table_iter_init(&i2, live);
    while (g_hash_table_iter_next(&i2, &k2, NULL)) shared |= !g_strcmp0(g_hash_table_lookup(dr.by_id, k2), target);
    if (shared) continue;
    xl_pkg_unrelate(p, part, NULL, target);
    drop_unused(p, target, 0);
  }
  if (fresh) {
    xmlNodePtr root = xmlDocGetRootElement(doc);
    GString *o = g_string_new(DRAWING_OPEN);
    int id = 1;
    top_id(root, &id);
    for (guint i = 0; i < x->objects->len; i++) if (((ShObject *)x->objects->pdata[i])->index < 0) id += put_object(o, p, part, book, sh, x->objects->pdata[i], id);
    g_string_append(o, "</xdr:wsDr>");
    xmlDocPtr add = xmlReadMemory(o->str, o->len, NULL, NULL, XML_PARSE_NONET | XML_PARSE_NOBLANKS);
    OD_XML_FOREACH(n, add ? xmlDocGetRootElement(add) : NULL) if (n->type == XML_ELEMENT_NODE) {
      xmlNodePtr c = xmlDocCopyNode(n, doc, 1);
      xmlAddChild(root, c);
      xmlReconciliateNs(doc, c);
    }
    if (add) xmlFreeDoc(add);
    g_string_free(o, TRUE);
  }
  xl_pkg_put(p, part, od_xml_dump(doc));
  xl_rels_free(&dr);
  xl_rels_free(&sr);
  xmlFreeDoc(doc);
  g_hash_table_destroy(dead);
  g_hash_table_destroy(live);
  return TRUE;
}

void xl_notes_xml(GString *out, XlPkg *p, const char *sheet_part, const ShExtras *x) {
  if (!x->notes->len) return;
  GPtrArray *authors = g_ptr_array_new();
  GString *list = g_string_new(NULL);
  GString *v = g_string_new("<xml xmlns:v=\"urn:schemas-microsoft-com:vml\" xmlns:o=\"urn:schemas-microsoft-com:office:office\" xmlns:x=\"urn:schemas-microsoft-com:office:excel\">"
    "<o:shapelayout v:ext=\"edit\"><o:idmap v:ext=\"edit\" data=\"1\"/></o:shapelayout>"
    "<v:shapetype id=\"_x0000_t202\" coordsize=\"21600,21600\" o:spt=\"202\" path=\"m,l,21600r21600,l21600,xe\"><v:stroke joinstyle=\"miter\"/>"
    "<v:path gradientshapeok=\"t\" o:connecttype=\"rect\"/></v:shapetype>");
  for (guint i = 0; i < x->notes->len; i++) {
    const ShNote *n = x->notes->pdata[i];
    const char *a = n->author ? n->author : "";
    guint ai = 0;
    while (ai < authors->len && strcmp(authors->pdata[ai], a)) ai++;
    if (ai == authors->len) g_ptr_array_add(authors, (gpointer)a);
    char *ref = sh_ref_name(n->r, n->c);
    g_string_append_printf(list, "<comment ref=\"%s\" authorId=\"%u\"><text><t xml:space=\"preserve\">", ref, ai);
    xl_escape(list, n->text, FALSE);
    g_string_append(list, "</t></text></comment>");
    g_free(ref);
    g_string_append_printf(v, "<v:shape id=\"_x0000_s%u\" type=\"#_x0000_t202\" style=\"position:absolute;width:108pt;height:60pt;visibility:hidden\" fillcolor=\"#ffffe1\" o:insetmode=\"auto\">"
      "<v:fill color2=\"#ffffe1\"/><v:shadow color=\"black\" obscured=\"t\"/><v:path o:connecttype=\"none\"/><v:textbox/><x:ClientData ObjectType=\"Note\"><x:MoveWithCells/><x:SizeWithCells/>"
      "<x:Anchor>%d, 15, %d, 2, %d, 31, %d, 1</x:Anchor><x:AutoFill>False</x:AutoFill><x:Row>%d</x:Row><x:Column>%d</x:Column></x:ClientData></v:shape>",
      1025 + i, n->c + 1, MAX(n->r - 1, 0), n->c + 3, n->r + 4, n->r, n->c);
  }
  g_string_append(v, "</xml>");
  GString *c = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                            "<comments xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><authors>");
  for (guint i = 0; i < authors->len; i++) { g_string_append(c, "<author>"); xl_escape(c, authors->pdata[i], FALSE); g_string_append(c, "</author>"); }
  g_string_append_printf(c, "</authors><commentList>%s</commentList></comments>", list->str);
  g_string_free(list, TRUE);
  g_ptr_array_unref(authors);
  char *cp = xl_pkg_new_part(p, "xl/comments%d.xml"), *vp = xl_pkg_new_part(p, "xl/drawings/vmlDrawing%d.vml");
  xl_pkg_put(p, cp, g_string_free_to_bytes(c));
  xl_pkg_put(p, vp, g_string_free_to_bytes(v));
  xl_pkg_type(p, cp, XL_CT "comments+xml");
  xl_pkg_default(p, "vml", "application/vnd.openxmlformats-officedocument.vmlDrawing");
  g_free(xl_pkg_relate(p, sheet_part, XL_REL "comments", cp, FALSE));
  char *rid = xl_pkg_relate(p, sheet_part, XL_REL "vmlDrawing", vp, FALSE);
  g_string_append_printf(out, "<legacyDrawing r:id=\"%s\"/>", rid);
  g_free(rid); g_free(cp); g_free(vp);
}

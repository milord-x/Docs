#include "ods_priv.h"
#include "newchart.h"
#include <string.h>
#include <stdlib.h>

typedef struct { gboolean vertical, stacked, percent, no_line, no_symbol, lines, labels, share, smooth, down, outside; guint32 fill, stroke, ink; gboolean fill_none, ticks, no_ticks; int size, alpha;  } CStyle;

typedef struct {
  GHashTable *styles;
  GPtrArray *cells;
} Ch;

static void styles_read(Ch *h, xmlNodePtr box) {
  OD_XML_FOREACH(s, box) {
    const char *name = ods_attr(s, "name"), *v;
    if (!od_xml_is(s, "style") || !name) continue;
    CStyle *c = g_new0(CStyle, 1);
    OD_XML_FOREACH(p, s) {
      if (od_xml_is(p, "chart-properties")) {
        c->vertical |= !g_strcmp0(ods_attr(p, "vertical"), "true");
        c->stacked |= !g_strcmp0(ods_attr(p, "stacked"), "true");
        c->percent |= !g_strcmp0(ods_attr(p, "percentage"), "true");
        c->no_symbol |= !g_strcmp0(ods_attr(p, "symbol-type"), "none");
        c->lines |= !g_strcmp0(ods_attr(p, "lines"), "true");
        c->labels |= (v = ods_attr(p, "data-label-number")) && strcmp(v, "none");
        c->outside |= !g_strcmp0(ods_attr(p, "label-position"), "outside");
        c->share |= v && strstr(v, "percentage");
        c->smooth |= (v = ods_attr(p, "interpolation")) && g_str_has_prefix(v, "cubic");
        c->down |= !g_strcmp0(ods_attr(p, "reverse-direction"), "true");
        if ((v = ods_attr(p, "tick-marks-major-outer"))) { c->ticks = !strcmp(v, "true"); c->no_ticks = !c->ticks; }
      } else if (od_xml_is(p, "text-properties")) {
        if ((v = ods_attr(p, "color")) && *v == '#') c->ink = SH_RGB(strtoul(v + 1, NULL, 16));
        if ((v = ods_attr(p, "font-size")) && strstr(v, "pt")) c->size = (int)(g_ascii_strtod(v, NULL) * 100 + .5);
      } else if (od_xml_is(p, "graphic-properties")) {
        if ((v = ods_attr(p, "fill-color")) && *v == '#') c->fill = SH_RGB(strtoul(v + 1, NULL, 16));
        if ((v = ods_attr(p, "stroke-color")) && *v == '#') c->stroke = SH_RGB(strtoul(v + 1, NULL, 16));
        c->no_line |= !g_strcmp0(ods_attr(p, "stroke"), "none");
        if ((v = ods_attr(p, "opacity"))) c->alpha = CLAMP(atoi(v), 1, 100);
        c->fill_none |= !g_strcmp0(ods_attr(p, "fill"), "none");
      }
    }
    g_hash_table_replace(h->styles, g_strdup(name), c);
  }
}

static const CStyle *style_of(Ch *h, xmlNodePtr n) {
  static const CStyle none;
  const char *s = n ? ods_attr(n, "style-name") : NULL;
  const CStyle *c = s ? g_hash_table_lookup(h->styles, s) : NULL;
  return c ? c : &none;
}

static void rows_read(Ch *h, xmlNodePtr box) {
  OD_XML_FOREACH(r, box) {
    if (od_xml_is(r, "table-header-rows") || od_xml_is(r, "table-rows")) { rows_read(h, r); continue; }
    if (!od_xml_is(r, "table-row") || h->cells->len > 20000) continue;
    GPtrArray *row = g_ptr_array_new_with_free_func(g_free);
    OD_XML_FOREACH(c, r) {
      const char *v = ods_attr(c, "value");
      if (!od_xml_is(c, "table-cell") || row->len > 500) continue;
      g_ptr_array_add(row, v ? g_strdup(v) : od_xml_text(od_xml_child(c, "p")));
    }
    g_ptr_array_add(h->cells, row);
  }
}

static const char *cell(Ch *h, guint r, guint c) {
  if (r >= h->cells->len) return NULL;
  GPtrArray *row = h->cells->pdata[r];
  return c < row->len ? row->pdata[c] : NULL;
}

static char *ref_out(const char *addr) {
  char **v = ods_addr_split(addr);
  GString *o = g_string_new(NULL);
  for (char **p = v; *p; p++) {
    OdsRef r;
    if (!ods_ref_parse(*p, -1, &r)) continue;
    ShRange g = ods_ref_range(&r);
    char a[8], b[8];
    sh_col_name(g.c1, a); sh_col_name(g.c2, b);
    if (o->len) g_string_append_c(o, ',');
    if (r.sheet[0]) { ods_sheet_name(o, r.sheet[0]); g_string_append_c(o, '!'); }
    g_string_append_printf(o, "$%s$%d", a, g.r1 + 1);
    if (g.r1 != g.r2 || g.c1 != g.c2) g_string_append_printf(o, ":$%s$%d", b, g.r2 + 1);
    ods_ref_clear(&r);
  }
  gboolean many = v[0] && v[1];
  g_strfreev(v);
  if (many && o->len) { g_string_prepend_c(o, '('); g_string_append_c(o, ')'); }
  return g_string_free(o, FALSE);
}

static void put_ref(Ch *h, GString *o, const char *addr, gboolean num, int col, gboolean header) {
  char *f = ref_out(addr);
  g_string_append(o, num ? "<c:numRef><c:f>" : "<c:strRef><c:f>");
  ods_esc(o, f);
  g_string_append(o, num ? "</c:f><c:numCache><c:formatCode>General</c:formatCode>" : "</c:f><c:strCache>");
  guint first = header ? 0 : 1, end = header ? 1 : h->cells->len;
  g_string_append_printf(o, "<c:ptCount val=\"%u\"/>", end > first ? end - first : 0);
  for (guint r = first; r < end; r++) {
    const char *t = cell(h, r, col);
    if (!t || !*t || (num && !(g_ascii_isdigit(*t) || *t == '-' || *t == '.'))) continue;
    g_string_append_printf(o, "<c:pt idx=\"%u\"><c:v>", r - first);
    ods_esc(o, t);
    g_string_append(o, "</c:v></c:pt>");
  }
  g_string_append(o, num ? "</c:numCache></c:numRef>" : "</c:strCache></c:strRef>");
  g_free(f);
}

static void put_title(GString *o, xmlNodePtr title) {
  char *t = title ? od_xml_text(od_xml_child(title, "p")) : NULL;
  if (t && *t) {
    g_string_append(o, "<c:title><c:tx><c:rich><a:bodyPr/><a:lstStyle/><a:p><a:r><a:rPr lang=\"en-US\"/><a:t>");
    ods_esc(o, t);
    g_string_append(o, "</a:t></a:r></a:p></c:rich></c:tx><c:overlay val=\"0\"/></c:title>");
  }
  g_free(t);
}

static void put_color(GString *o, const char *tag, guint32 rgb) {
  if (tag) g_string_append_printf(o, "<%s>", tag);
  g_string_append_printf(o, "<a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill>", rgb & 0xFFFFFF);
  if (tag) g_string_append_printf(o, "</%s>", tag);
}

static void put_line(GString *o, const CStyle *c) {
  if (c->no_line) g_string_append(o, "<c:spPr><a:ln><a:noFill/></a:ln></c:spPr>");
  else if (c->stroke) { g_string_append(o, "<c:spPr><a:ln w=\"9525\">"); put_color(o, NULL, c->stroke); g_string_append(o, "</a:ln></c:spPr>"); }
}

static void put_letters(GString *o, const CStyle *c) {
  if (!c->ink && !c->size) return;
  g_string_append(o, "<c:txPr><a:bodyPr/><a:lstStyle/><a:p><a:pPr><a:defRPr");
  if (c->size) g_string_append_printf(o, " sz=\"%d\"", c->size);
  g_string_append_c(o, '>');
  if (c->ink) put_color(o, NULL, c->ink);
  g_string_append(o, "</a:defRPr></a:pPr><a:endParaRPr lang=\"en-US\"/></a:p></c:txPr>");
}

enum { K_BAR, K_LINE, K_AREA, K_PIE, K_RING, K_XY, K_RADAR, K_FRADAR, K_N };
static const char *const klass[K_N] = {"bar", "line", "area", "circle", "ring", "scatter", "radar", "filled-radar"};

static int kind_of(const char *c) {
  if (!c) return -1;
  const char *p = strchr(c, ':');
  for (int i = 0; i < K_N; i++) if (!strcmp(p ? p + 1 : c, klass[i])) return i;
  return -1;
}

GBytes *ods_chart_to_drawingml(OdsPkg *pkg, const char *dir) {
  char *part = g_strconcat(dir, "/content.xml", NULL);
  GBytes *raw = ods_pkg_get(pkg, part);
  g_free(part);
  xmlDocPtr doc = od_xml_parse(raw);
  if (!doc) return NULL;
  xmlNodePtr root = xmlDocGetRootElement(doc);
  xmlNodePtr chart = od_xml_child(od_xml_child(od_xml_child(root, "body"), "chart"), "chart");
  xmlNodePtr plot = od_xml_child(chart, "plot-area");
  int main_kind = kind_of(ods_attr(chart, "class"));
  if (!plot || main_kind < 0) { xmlFreeDoc(doc); return NULL; }
  Ch h = {g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free), g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref)};
  styles_read(&h, od_xml_child(root, "automatic-styles"));
  rows_read(&h, od_xml_child(chart, "table"));
  const CStyle *ps = style_of(&h, plot);
  const char *cats = NULL;
  gboolean down = FALSE;
  xmlNodePtr xt = NULL, yt = NULL, ax[2] = {NULL};
  OD_XML_FOREACH(a, plot) {
    if (!od_xml_is(a, "axis")) continue;
    gboolean x = !g_strcmp0(ods_attr(a, "dimension"), "x");
    if (!ax[!x]) ax[!x] = a;
    if (x) {
      xmlNodePtr c = od_xml_child(a, "categories");
      if (c && !cats) cats = ods_attr(c, "cell-range-address");
      down |= style_of(&h, a)->down;
      if (!xt) xt = od_xml_child(a, "title");
    } else if (!yt) yt = od_xml_child(a, "title");
  }
  GString *o = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
    "<c:chartSpace xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" "
    "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
    "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><c:roundedCorners val=\"0\"/><c:chart>");
  put_title(o, od_xml_child(chart, "title"));
  g_string_append_printf(o, "<c:autoTitleDeleted val=\"%d\"/><c:plotArea><c:layout/>", od_xml_child(chart, "title") ? 0 : 1);
  int n_ser = 0;
  gboolean axes = FALSE;
  for (int k = 0; k < K_N; k++) {
    int idx = 0, col = 1;
    const char *domain = NULL;
    int domain_col = 1;
    gboolean open = FALSE, markers = FALSE;
    OD_XML_FOREACH(s, plot) {
      if (!od_xml_is(s, "series")) continue;
      int sk = kind_of(ods_attr(s, "class"));
      if (sk < 0 || (main_kind == K_RING && sk == K_PIE)) sk = main_kind;
      xmlNodePtr dm = od_xml_child(s, "domain");
      if (dm) { domain = ods_attr(dm, "cell-range-address"); domain_col = col++; }
      int my = idx++, my_col = col++;
      if (sk != k || idx > 250) continue;
      const CStyle *st = style_of(&h, s);
      const char *grouping = ps->percent ? "percentStacked" : ps->stacked ? "stacked" : NULL;
      if (!open) {
        open = TRUE;
        switch (k) {
        case K_BAR: g_string_append_printf(o, "<c:barChart><c:barDir val=\"%s\"/><c:grouping val=\"%s\"/><c:varyColors val=\"0\"/>", ps->vertical ? "bar" : "col", grouping ? grouping : "clustered"); break;
        case K_LINE: g_string_append_printf(o, "<c:lineChart><c:grouping val=\"%s\"/><c:varyColors val=\"0\"/>", grouping && main_kind == K_LINE ? grouping : "standard"); break;
        case K_AREA: g_string_append_printf(o, "<c:areaChart><c:grouping val=\"%s\"/><c:varyColors val=\"0\"/>", grouping ? grouping : "standard"); break;
        case K_PIE: g_string_append(o, "<c:pieChart><c:varyColors val=\"1\"/>"); break;
        case K_RING: g_string_append(o, "<c:doughnutChart><c:varyColors val=\"1\"/>"); break;
        case K_XY: g_string_append_printf(o, "<c:scatterChart><c:scatterStyle val=\"%s\"/><c:varyColors val=\"0\"/>", "lineMarker"); break;
        default: g_string_append_printf(o, "<c:radarChart><c:radarStyle val=\"%s\"/><c:varyColors val=\"0\"/>", k == K_FRADAR ? "filled" : "marker");
        }
      }
      n_ser++;
      g_string_append_printf(o, "<c:ser><c:idx val=\"%d\"/><c:order val=\"%d\"/>", my, my);
      const char *lab = ods_attr(s, "label-cell-address"), *vals = ods_attr(s, "values-cell-range-address");
      if (lab) { g_string_append(o, "<c:tx>"); put_ref(&h, o, lab, FALSE, my_col, TRUE); g_string_append(o, "</c:tx>"); }
      gboolean linear = k == K_LINE || k == K_XY || k == K_RADAR;
      if (linear) {
        guint32 c = st->stroke ? st->stroke : st->fill;
        g_string_append(o, "<c:spPr><a:ln w=\"28575\">");
        if (st->no_line || (k == K_XY && ps->no_line)) g_string_append(o, "<a:noFill/>");
        else if (c) put_color(o, NULL, c);
        g_string_append(o, "</a:ln></c:spPr>");
        gboolean none = st->no_symbol || (ps->no_symbol && k != K_XY);
        if (none) g_string_append(o, "<c:marker><c:symbol val=\"none\"/></c:marker>");
        else if (k == K_XY && st->fill) {
          markers = TRUE;
          g_string_append(o, "<c:marker><c:symbol val=\"circle\"/><c:size val=\"7\"/>");
          put_color(o, "c:spPr", st->fill);
          g_string_append(o, "</c:marker>");
        } else markers = TRUE;
      } else if (st->fill && k != K_PIE && k != K_RING) {
        if (st->alpha && st->alpha < 100) g_string_append_printf(o, "<c:spPr><a:solidFill><a:srgbClr val=\"%06X\"><a:alpha val=\"%d000\"/></a:srgbClr></a:solidFill></c:spPr>", st->fill & 0xFFFFFF, st->alpha);
        else put_color(o, "c:spPr", st->fill);
      }
      if (k == K_PIE || k == K_RING || k == K_BAR) {
        int pt = 0;
        OD_XML_FOREACH(p, s) {
          if (!od_xml_is(p, "data-point")) continue;
          const char *rp = ods_attr(p, "repeated");
          const CStyle *c = style_of(&h, p);
          if (c->fill && ods_attr(p, "style-name") && pt < 1000) {
            g_string_append_printf(o, "<c:dPt><c:idx val=\"%d\"/>%s", pt, k == K_BAR ? "<c:invertIfNegative val=\"0\"/>" : "");
            put_color(o, "c:spPr", c->fill);
            g_string_append(o, "</c:dPt>");
          }
          pt += rp ? CLAMP(atoi(rp), 1, 100000) : 1;
        }
      }
      if (st->labels || ps->labels) {
        g_string_append(o, "<c:dLbls>");
        int pt = 0;
        if (st->ink && (k == K_PIE || k == K_RING))
          OD_XML_FOREACH(p, s) {
            if (!od_xml_is(p, "data-point")) continue;
            const CStyle *c = style_of(&h, p);
            const char *rp = ods_attr(p, "repeated");
            if (c->ink && c->ink != st->ink && pt < 1000) {
              CStyle t = {.ink = c->ink, .size = st->size};
              g_string_append_printf(o, "<c:dLbl><c:idx val=\"%d\"/>", pt);
              put_letters(o, &t);
              g_string_append_printf(o, "<c:showLegendKey val=\"0\"/><c:showVal val=\"%d\"/><c:showCatName val=\"0\"/><c:showSerName val=\"0\"/><c:showPercent val=\"%d\"/><c:showBubbleSize val=\"0\"/></c:dLbl>", !(st->share || ps->share), st->share || ps->share);
            }
            pt += rp ? CLAMP(atoi(rp), 1, 100000) : 1;
          }
        put_letters(o, st);
        if (k == K_PIE && st->outside) g_string_append(o, "<c:dLblPos val=\"outEnd\"/>");
        g_string_append_printf(o, "<c:showLegendKey val=\"0\"/><c:showVal val=\"%d\"/><c:showCatName val=\"0\"/><c:showSerName val=\"0\"/><c:showPercent val=\"%d\"/><c:showBubbleSize val=\"0\"/></c:dLbls>", !(st->share || ps->share), st->share || ps->share);
      }
      const char *xs = k == K_XY ? (domain ? domain : cats) : cats;
      if (xs) {
        g_string_append(o, k == K_XY ? "<c:xVal>" : "<c:cat>");
        put_ref(&h, o, xs, k == K_XY, k == K_XY && domain ? domain_col : 0, FALSE);
        g_string_append(o, k == K_XY ? "</c:xVal>" : "</c:cat>");
      }
      if (vals) {
        g_string_append(o, k == K_XY ? "<c:yVal>" : "<c:val>");
        put_ref(&h, o, vals, TRUE, my_col, FALSE);
        g_string_append(o, k == K_XY ? "</c:yVal>" : "</c:val>");
      }
      if (k == K_LINE || k == K_XY) g_string_append_printf(o, "<c:smooth val=\"%d\"/>", st->smooth || ps->smooth);
      g_string_append(o, "</c:ser>");
    }
    if (!open) continue;
    static const char *const close[K_N] = {"barChart", "lineChart", "areaChart", "pieChart", "doughnutChart", "scatterChart", "radarChart", "radarChart"};
    if (k == K_BAR) g_string_append_printf(o, "<c:gapWidth val=\"100\"/>%s", ps->stacked || ps->percent ? "<c:overlap val=\"100\"/>" : "");
    if (k == K_LINE && markers) g_string_append(o, "<c:marker val=\"1\"/>");
    if (k == K_PIE || k == K_RING) g_string_append(o, "<c:firstSliceAng val=\"0\"/>");
    if (k == K_RING) g_string_append(o, "<c:holeSize val=\"50\"/>");
    if (k != K_PIE && k != K_RING) { g_string_append(o, "<c:axId val=\"111\"/><c:axId val=\"222\"/>"); axes = TRUE; }
    g_string_append_printf(o, "</c:%s>", close[k]);
  }
  if (axes) {
    gboolean xy = main_kind == K_XY, hor = main_kind == K_BAR && ps->vertical;
    g_string_append_printf(o, "<c:%s><c:axId val=\"111\"/><c:scaling><c:orientation val=\"%s\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"%s\"/>", xy ? "valAx" : "catAx", down ? "maxMin" : "minMax", hor ? "l" : "b");
    put_title(o, xt);
    #define TICKS "<c:numFmt formatCode=\"%s\" sourceLinked=\"%d\"/><c:majorTickMark val=\"%s\"/><c:minorTickMark val=\"none\"/><c:tickLblPos val=\"nextTo\"/>"
    const CStyle *sx = style_of(&h, ax[0]), *sy = style_of(&h, ax[1]);
    g_string_append_printf(o, TICKS, "General", 1, sx->no_ticks ? "none" : "out");
    put_line(o, sx);
    put_letters(o, sx);
    g_string_append_printf(o, "<c:crossAx val=\"222\"/><c:crosses val=\"autoZero\"/>%s</c:%s>", xy ? "<c:crossBetween val=\"midCat\"/>" : "", xy ? "valAx" : "catAx");
    g_string_append_printf(o, "<c:valAx><c:axId val=\"222\"/><c:scaling><c:orientation val=\"minMax\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"%s\"/>", hor ? "b" : "l");
    xmlNodePtr grid = od_xml_child(ax[1], "grid");
    if (grid) { g_string_append(o, "<c:majorGridlines>"); put_line(o, style_of(&h, grid)); g_string_append(o, "</c:majorGridlines>"); }
    put_title(o, yt);
    g_string_append_printf(o, TICKS, ps->percent ? "0%" : "General", !ps->percent, sy->no_ticks ? "none" : "out");
    put_line(o, sy);
    put_letters(o, sy);
    g_string_append_printf(o, "<c:crossAx val=\"111\"/><c:crosses val=\"%s\"/><c:crossBetween val=\"%s\"/></c:valAx>", down && hor ? "max" : "autoZero", xy || main_kind == K_AREA ? "midCat" : "between");
  }
  g_string_append(o, "</c:plotArea>");
  xmlNodePtr leg = od_xml_child(chart, "legend");
  if (leg) {
    const char *p = ods_attr(leg, "legend-position");
    g_string_append_printf(o, "<c:legend><c:legendPos val=\"%s\"/><c:overlay val=\"0\"/>",
                           p && strstr(p, "bottom") ? "b" : p && strstr(p, "top") ? "t" : p && strstr(p, "start") ? "l" : "r");
    put_letters(o, style_of(&h, leg));
    g_string_append(o, "</c:legend>");
  }
  g_string_append(o, "<c:plotVisOnly val=\"1\"/><c:dispBlanksAs val=\"gap\"/></c:chart>");
  const CStyle *sc = style_of(&h, chart);
  if (sc->stroke || sc->no_line) {
    g_string_append_printf(o, "<c:spPr><a:solidFill><a:srgbClr val=\"%06X\"/></a:solidFill>", (sc->fill ? sc->fill : 0xFFFFFF) & 0xFFFFFF);
    if (sc->no_line) g_string_append(o, "<a:ln><a:noFill/></a:ln>");
    else { g_string_append(o, "<a:ln w=\"9525\">"); put_color(o, NULL, sc->stroke); g_string_append(o, "</a:ln>"); }
    g_string_append(o, "</c:spPr>");
  }
  g_string_append(o, "</c:chartSpace>");
  g_hash_table_destroy(h.styles);
  g_ptr_array_unref(h.cells);
  xmlFreeDoc(doc);
  if (!n_ser) { g_string_free(o, TRUE); return NULL; }
  return g_string_free_to_bytes(o);
}

#define NS_ODF "urn:oasis:names:tc:opendocument:xmlns:"

static gboolean area_of(ShBook *b, ShSheet *home, const char *ref, ShArea *out) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(ShArea));
  gboolean ok = ref && sh_ref_areas(b, home, ref, a) && a->len == 1;
  if (ok) *out = g_array_index(a, ShArea, 0);
  g_array_free(a, TRUE);
  return ok;
}

static void put_addr(GString *o, const char *name, const ShArea *a) {
  GString *t = g_string_new(NULL);
  ods_put_range(t, a->sheet->name, a->range, TRUE);
  g_string_append_printf(o, " %s=\"", name);
  ods_esc(o, t->str);
  g_string_append_c(o, '"');
  g_string_free(t, TRUE);
}

static int cells_in(const ShArea *a) { return (int)MIN((gint64)(a->range.r2 - a->range.r1 + 1) * (a->range.c2 - a->range.c1 + 1), 100000); }

static void put_cell(GString *o, ShBook *b, const ShArea *a, int i, gboolean num) {
  int w = a->range.c2 - a->range.c1 + 1;
  const ShCell *c = i < cells_in(a) ? sh_cell(a->sheet, a->range.r1 + i / w, a->range.c1 + i % w) : NULL;
  if (num && c && c->type == SH_NUM) {
    char t[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_dtostr(t, sizeof t, c->v.num);
    g_string_append_printf(o, "<table:table-cell office:value-type=\"float\" office:value=\"%s\"><text:p>%s</text:p></table:table-cell>", t, t);
    return;
  }
  char *t = c && !num ? sh_cell_display(b, c, NULL) : NULL;
  g_string_append(o, t && *t ? "<table:table-cell office:value-type=\"string\"><text:p>" : "<table:table-cell><text:p>");
  if (t) ods_esc(o, t);
  g_string_append(o, "</text:p></table:table-cell>");
  g_free(t);
}

GBytes *ods_chart_content(ShBook *b, ShSheet *home, GBytes *xml, double w, double h) {
  ShChartSpec *c = sh_chart_spec(b, home, xml);
  if (!c) return NULL;
  static const char *const cls[SH_CH_N] = {"bar", "bar", "line", "area", "circle", "ring", "scatter"};
  gboolean pie = c->kind == SH_CH_PIE || c->kind == SH_CH_DOUGHNUT, xy = c->kind == SH_CH_SCATTER, line = c->kind == SH_CH_LINE;
  guint n = c->ser->len;
  struct { ShArea val, name; gboolean named; } *s = g_malloc0_n(n, sizeof *s);
  ShArea cat = {0};
  gboolean has_cat = area_of(b, home, ((ShChartSer *)c->ser->pdata[0])->cat, &cat), ok = TRUE;
  int rows = 0;
  for (guint i = 0; i < n && ok; i++) {
    const ShChartSer *q = c->ser->pdata[i];
    ok = area_of(b, home, q->val, &s[i].val) && sh_book_ensure_loaded(b, s[i].val.sheet, NULL);
    s[i].named = area_of(b, home, q->name, &s[i].name);
    rows = MAX(rows, cells_in(&s[i].val));
  }
  if (!ok) { g_free(s); sh_chart_spec_free(c); return NULL; }
  GString *o = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-content xmlns:office=\"" NS_ODF "office:1.0\" xmlns:style=\"" NS_ODF "style:1.0\" "
    "xmlns:text=\"" NS_ODF "text:1.0\" xmlns:table=\"" NS_ODF "table:1.0\" xmlns:draw=\"" NS_ODF "drawing:1.0\" xmlns:fo=\"" NS_ODF "xsl-fo-compatible:1.0\" "
    "xmlns:svg=\"" NS_ODF "svg-compatible:1.0\" xmlns:chart=\"" NS_ODF "chart:1.0\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" xmlns:number=\"" NS_ODF "datastyle:1.0\" office:version=\"1.3\"><office:automatic-styles>"
    "<number:percentage-style style:name=\"pc\"><number:number number:decimal-places=\"0\" number:min-integer-digits=\"1\"/><number:text>%</number:text></number:percentage-style>"
    "<style:style style:name=\"ch1\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"solid\" svg:stroke-color=\"#d9dce0\" draw:fill=\"solid\" draw:fill-color=\"#ffffff\"/></style:style>"
    "<style:style style:name=\"ch2\" style:family=\"chart\"><style:text-properties fo:color=\"#404040\" fo:font-size=\"14pt\"/></style:style>"
    "<style:style style:name=\"ch3\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"/><style:text-properties fo:color=\"#595959\" fo:font-size=\"9pt\"/></style:style>");
  g_string_append_printf(o, "<style:style style:name=\"ch4\" style:family=\"chart\"><style:chart-properties chart:auto-position=\"true\" chart:auto-size=\"true\" chart:treat-empty-cells=\"leave-gap\"%s%s%s%s%s/></style:style>",
    c->kind == SH_CH_BAR ? " chart:vertical=\"true\"" : "", c->stack == SH_STACK_FULL ? " chart:percentage=\"true\"" : c->stack ? " chart:stacked=\"true\"" : "",
    line ? " chart:symbol-type=\"none\"" : xy ? " chart:symbol-type=\"automatic\"" : "", c->smooth ? " chart:interpolation=\"cubic-spline\"" : "", xy ? " chart:lines=\"false\"" : "");
  g_string_append_printf(o, "<style:style style:name=\"ch5\" style:family=\"chart\"><style:chart-properties chart:display-label=\"true\" chart:tick-marks-major-inner=\"false\" chart:tick-marks-major-outer=\"false\" "
    "chart:axis-position=\"0\" chart:axis-label-position=\"outside-start\" chart:link-data-style-to-source=\"true\"%s/><style:graphic-properties draw:stroke=\"solid\" svg:stroke-color=\"#bfc3c9\"/>"
    "<style:text-properties fo:color=\"#595959\" fo:font-size=\"9pt\"/></style:style>", c->kind == SH_CH_BAR && !c->upward ? " chart:reverse-direction=\"true\"" : "");
  g_string_append_printf(o, "<style:style style:name=\"ch6\" style:family=\"chart\"%s><style:chart-properties chart:display-label=\"true\" chart:tick-marks-major-inner=\"false\" chart:tick-marks-major-outer=\"false\" "
    "chart:axis-position=\"%s\"%s chart:link-data-style-to-source=\"%s\" chart:gap-width=\"%d\" chart:overlap=\"%d\"/><style:graphic-properties draw:stroke=\"none\"/><style:text-properties fo:color=\"#595959\" fo:font-size=\"9pt\"/></style:style>",
    c->stack == SH_STACK_FULL ? " style:data-style-name=\"pc\"" : "", c->kind == SH_CH_BAR && !c->upward ? "end" : "0", pie ? " chart:reverse-direction=\"true\"" : "" , c->stack == SH_STACK_FULL ? "false" : "true", c->stack || n == 1 ? 60 : 80, c->stack ? 100 : 0);
  g_string_append(o, "<style:style style:name=\"ch7\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"solid\" svg:stroke-color=\"#e3e5e8\"/></style:style>"
    "<style:style style:name=\"ch8\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"none\" draw:fill=\"none\"/></style:style>");
  for (guint i = 0; i < n; i++) {
    guint32 col = ((ShChartSer *)c->ser->pdata[i])->color & 0xFFFFFF;
    g_string_append_printf(o, "<style:style style:name=\"se%u\" style:family=\"chart\"><style:chart-properties%s%s%s/>", i,
      !c->labels ? "" : c->kind == SH_CH_PIE ? " chart:data-label-number=\"percentage\" chart:label-position=\"outside\"" : pie ? " chart:data-label-number=\"percentage\"" : " chart:data-label-number=\"value\"", line ? " chart:symbol-type=\"none\"" : "",
      xy ? " chart:symbol-type=\"named-symbol\" chart:symbol-name=\"circle\" chart:symbol-width=\"0.18cm\" chart:symbol-height=\"0.18cm\"" : "");
    if (line) g_string_append_printf(o, "<style:graphic-properties draw:stroke=\"solid\" svg:stroke-width=\"0.08cm\" svg:stroke-color=\"#%06x\" draw:fill-color=\"#%06x\" svg:stroke-linecap=\"round\"/>", col, col);
    else g_string_append_printf(o, "<style:graphic-properties draw:stroke=\"none\" draw:fill=\"solid\" draw:fill-color=\"#%06x\"%s/>", col, c->kind == SH_CH_AREA && !c->stack && n > 1 ? " draw:opacity=\"60%\"" : "");
    gboolean on = c->kind == SH_CH_AREA || (c->stack && c->kind <= SH_CH_BAR);
    if (c->labels) g_string_append_printf(o, "<style:text-properties fo:color=\"#%s\" fo:font-size=\"9pt\"/>", on ? sh_chart_ink(col) : "595959");
    g_string_append(o, "</style:style>");
  }
  int pts = pie ? MIN(rows, 60) : 0;
  for (int i = 0; i < pts; i++)
    g_string_append_printf(o, "<style:style style:name=\"pt%d\" style:family=\"chart\"><style:graphic-properties draw:stroke=\"solid\" svg:stroke-width=\"0.05cm\" svg:stroke-color=\"#ffffff\" draw:fill=\"solid\" draw:fill-color=\"#%06x\"/><style:text-properties fo:color=\"#%s\"/></style:style>",
                           i, sh_chart_color(b, MAX(c->palette, 0), i) & 0xFFFFFF, c->kind == SH_CH_PIE ? "595959" : sh_chart_ink(sh_chart_color(b, MAX(c->palette, 0), i)));
  char cw[32], ch[32];
  g_ascii_formatd(cw, sizeof cw, "%.3f", w * 2.54 / 96);
  g_ascii_formatd(ch, sizeof ch, "%.3f", h * 2.54 / 96);
  g_string_append_printf(o, "</office:automatic-styles><office:body><office:chart><chart:chart svg:width=\"%scm\" svg:height=\"%scm\" xlink:href=\"..\" xlink:type=\"simple\" chart:class=\"chart:%s\" chart:style-name=\"ch1\">", cw, ch, cls[c->kind]);
  if (c->title && *c->title) { g_string_append(o, "<chart:title chart:style-name=\"ch2\"><text:p>"); ods_esc(o, c->title); g_string_append(o, "</text:p></chart:title>"); }
  if (c->legend) g_string_append_printf(o, "<chart:legend chart:legend-position=\"%s\" chart:style-name=\"ch3\"/>", c->legend == 'b' ? "bottom" : c->legend == 't' ? "top" : c->legend == 'l' ? "start" : "end");
  g_string_append_printf(o, "<chart:plot-area chart:style-name=\"ch4\" chart:data-source-has-labels=\"%s\">", has_cat && s[0].named ? "both" : has_cat ? "column" : s[0].named ? "row" : "none");
  g_string_append(o, "<chart:axis chart:dimension=\"x\" chart:name=\"primary-x\" chart:style-name=\"ch5\">");
  if (xy) g_string_append(o, "<chart:grid chart:style-name=\"ch7\" chart:class=\"major\"/>");
  else if (has_cat) { g_string_append(o, "<chart:categories"); put_addr(o, "table:cell-range-address", &cat); g_string_append(o, "/>"); }
  g_string_append(o, "</chart:axis><chart:axis chart:dimension=\"y\" chart:name=\"primary-y\" chart:style-name=\"ch6\">");
  if (!pie) g_string_append(o, "<chart:grid chart:style-name=\"ch7\" chart:class=\"major\"/>");
  g_string_append(o, "</chart:axis>");
  for (guint i = 0; i < n; i++) {
    g_string_append_printf(o, "<chart:series chart:style-name=\"se%u\"", i);
    put_addr(o, "chart:values-cell-range-address", &s[i].val);
    if (s[i].named) put_addr(o, "chart:label-cell-address", &s[i].name);
    g_string_append_printf(o, " chart:class=\"chart:%s\" chart:attached-axis=\"primary-y\">", pie ? "circle" : cls[c->kind]);
    if (xy && has_cat && !i) { g_string_append(o, "<chart:domain"); put_addr(o, "table:cell-range-address", &cat); g_string_append(o, "/>"); }
    for (int k = 0; k < pts; k++) g_string_append_printf(o, "<chart:data-point chart:style-name=\"pt%d\"/>", k);
    if (pts < cells_in(&s[i].val)) g_string_append_printf(o, "<chart:data-point chart:repeated=\"%d\"/>", cells_in(&s[i].val) - pts);
    g_string_append(o, "</chart:series>");
  }
  g_string_append_printf(o, "<chart:wall chart:style-name=\"ch8\"/><chart:floor chart:style-name=\"ch8\"/></chart:plot-area>"
    "<table:table table:name=\"local-table\"><table:table-header-columns><table:table-column/></table:table-header-columns><table:table-columns><table:table-column table:number-columns-repeated=\"%u\"/></table:table-columns>"
    "<table:table-header-rows><table:table-row><table:table-cell><text:p/></table:table-cell>", n + (xy && has_cat));
  if (xy && has_cat) g_string_append(o, "<table:table-cell><text:p/></table:table-cell>");
  for (guint i = 0; i < n; i++) {
    if (s[i].named) put_cell(o, b, &s[i].name, 0, FALSE);
    else g_string_append(o, "<table:table-cell><text:p/></table:table-cell>");
  }
  g_string_append(o, "</table:table-row></table:table-header-rows><table:table-rows>");
  for (int r = 0; r < MIN(rows, 20000); r++) {
    g_string_append(o, "<table:table-row>");
    if (has_cat && !xy) put_cell(o, b, &cat, r, FALSE);
    else g_string_append_printf(o, "<table:table-cell office:value-type=\"string\"><text:p>%d</text:p></table:table-cell>", r + 1);
    if (xy && has_cat) put_cell(o, b, &cat, r, TRUE);
    for (guint i = 0; i < n; i++) put_cell(o, b, &s[i].val, r, TRUE);
    g_string_append(o, "</table:table-row>");
  }
  g_string_append(o, "</table:table-rows></table:table></chart:chart></office:chart></office:body></office:document-content>");
  g_free(s);
  sh_chart_spec_free(c);
  return g_string_free_to_bytes(o);
}

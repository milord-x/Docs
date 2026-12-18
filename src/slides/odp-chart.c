#include "odf.h"
#include "util.h"
#include <math.h>
#include <string.h>

typedef struct {
  GHashTable *styles;
  char ***text;
  double **num;
  int rows, cols;
  GString *x;
} Oc;

#define MAX_COLS 512
#define MAX_ROWS 20000

static char *style_attr(Oc *o, xmlNodePtr el, const char *props, const char *attr) {
  char *name = od_xml_attr(el, "style-name"), *v = NULL;
  for (int depth = 0; name && !v && depth < 8; depth++) {
    xmlNodePtr st = g_hash_table_lookup(o->styles, name);
    v = st ? od_xml_attr(od_xml_child(st, props), attr) : NULL;
    char *up = st ? od_xml_attr(st, "parent-style-name") : NULL;
    g_free(name);
    name = up;
  }
  g_free(name);
  return v;
}

static char *cprop(Oc *o, xmlNodePtr el, const char *attr) { return style_attr(o, el, "chart-properties", attr); }

static gboolean cprop_is(Oc *o, xmlNodePtr el, const char *attr, const char *val) {
  char *v = cprop(o, el, attr);
  gboolean r = v && !strcmp(v, val);
  g_free(v);
  return r;
}

static double cprop_num(Oc *o, xmlNodePtr el, const char *attr, double def) {
  char *v = cprop(o, el, attr), *e = v;
  double d = v ? g_ascii_strtod(v, &e) : def;
  if (v && e == v) d = def;
  g_free(v);
  return d;
}

static double len_pt(const char *s, double def) {
  if (!s) return def;
  char *e;
  double d = g_ascii_strtod(s, &e);
  if (e == s) return def;
  if (!strncmp(e, "cm", 2)) return d * 72 / 2.54;
  if (!strncmp(e, "mm", 2)) return d * 72 / 25.4;
  if (!strncmp(e, "in", 2)) return d * 72;
  return d;
}

static void esc(GString *x, const char *s) {
  char *e = g_markup_escape_text(s ? s : "", -1);
  g_string_append(x, e);
  g_free(e);
}

static void put_color(GString *x, const char *hex, double alpha) {
  SlColor c;
  if (!sl_color_parse(hex, &c)) { g_string_append(x, "<a:noFill/>"); return; }
  g_string_append_printf(x, "<a:solidFill><a:srgbClr val=\"%.6s\">", hex + (*hex == '#'));
  if (alpha < 0.999) g_string_append_printf(x, "<a:alpha val=\"%d\"/>", (int)(alpha * 100000));
  g_string_append(x, "</a:srgbClr></a:solidFill>");
}

static void put_sppr(Oc *o, xmlNodePtr el, gboolean line) {
  const char *G = "graphic-properties";
  char *fill = style_attr(o, el, G, "fill"), *fc = style_attr(o, el, G, "fill-color"), *op = style_attr(o, el, G, "opacity");
  char *st = style_attr(o, el, G, "stroke"), *sc = style_attr(o, el, G, "stroke-color"), *sw = style_attr(o, el, G, "stroke-width");
  GString *x = o->x;
  double alpha = op ? CLAMP(g_ascii_strtod(op, NULL) / 100, 0, 1) : 1;
  g_string_append(x, "<c:spPr>");
  if (!line) {
    if (fill && !strcmp(fill, "none")) g_string_append(x, "<a:noFill/>");
    else if (fc) put_color(x, fc, alpha);
  }
  if (st && !strcmp(st, "none")) g_string_append(x, "<a:ln><a:noFill/></a:ln>");
  else if (sc && (st || line)) {
    g_string_append_printf(x, "<a:ln w=\"%d\">", (int)(MAX(len_pt(sw, 0), line ? 1.0 : 0.5) * SL_EMU_PER_PT));
    put_color(x, sc, 1);
    if (st && !strcmp(st, "dash")) g_string_append(x, "<a:prstDash val=\"dash\"/>");
    g_string_append(x, "</a:ln>");
  }
  g_string_append(x, "</c:spPr>");
  g_free(fill); g_free(fc); g_free(op); g_free(st); g_free(sc); g_free(sw);
}

static void put_rpr(Oc *o, xmlNodePtr el, const char *tag, gboolean bold_def) {
  const char *T = "text-properties";
  char *size = style_attr(o, el, T, "font-size"), *col = style_attr(o, el, T, "color"), *w = style_attr(o, el, T, "font-weight"),
       *fam = style_attr(o, el, T, "font-family");
  g_string_append_printf(o->x, "<a:%s sz=\"%d\" b=\"%d\">", tag, (int)(CLAMP(len_pt(size, 10), 1, 400) * 100),
                         w ? !strcmp(w, "bold") : bold_def);
  SlColor c;
  if (sl_color_parse(col, &c)) put_color(o->x, col, 1);
  if (fam && *fam) {
    g_strdelimit(fam, "'\"", ' ');
    g_string_append(o->x, "<a:latin typeface=\"");
    esc(o->x, g_strstrip(fam));
    g_string_append(o->x, "\"/>");
  }
  g_string_append_printf(o->x, "</a:%s>", tag);
  g_free(size); g_free(col); g_free(w); g_free(fam);
}

static void put_txpr(Oc *o, xmlNodePtr el) {
  g_string_append(o->x, "<c:txPr><a:bodyPr/><a:p><a:pPr>");
  put_rpr(o, el, "defRPr", FALSE);
  g_string_append(o->x, "</a:pPr></a:p></c:txPr>");
}

static void put_title(Oc *o, xmlNodePtr title) {
  if (!title) return;
  g_string_append(o->x, "<c:title><c:tx><c:rich><a:bodyPr/>");
  OD_XML_FOREACH(p, title) {
    if (!od_xml_is(p, "p")) continue;
    char *t = od_xml_text(p);
    g_string_append(o->x, "<a:p><a:r>");
    put_rpr(o, title, "rPr", FALSE);
    g_string_append(o->x, "<a:t>");
    esc(o->x, t);
    g_string_append(o->x, "</a:t></a:r></a:p>");
    g_free(t);
  }
  g_string_append(o->x, "</c:rich></c:tx><c:overlay val=\"0\"/></c:title>");
}

static void read_rows(Oc *o, xmlNodePtr parent, GPtrArray *rows, GPtrArray *nums) {
  OD_XML_FOREACH(r, parent) {
    if (od_xml_is(r, "table-header-rows") || od_xml_is(r, "table-rows") || od_xml_is(r, "table-row-group")) {
      read_rows(o, r, rows, nums);
      continue;
    }
    if (!od_xml_is(r, "table-row") || rows->len >= MAX_ROWS) continue;
    char **t = g_new0(char *, MAX_COLS + 1);
    double *n = g_new(double, MAX_COLS);
    for (int i = 0; i < MAX_COLS; i++) n[i] = NAN;
    int c = 0;
    OD_XML_FOREACH(cell, r) {
      if (!od_xml_is(cell, "table-cell") && !od_xml_is(cell, "covered-table-cell")) continue;
      char *rep = od_xml_attr(cell, "number-columns-repeated"), *val = od_xml_attr(cell, "value"), *txt = NULL;
      xmlNodePtr p = od_xml_child(cell, "p");
      if (p) txt = od_xml_text(p);
      int k = rep ? CLAMP(atoi(rep), 1, MAX_COLS) : 1;
      for (; k > 0 && c < MAX_COLS; k--, c++) {
        t[c] = g_strdup(txt ? txt : val ? val : "");
        if (val) n[c] = g_ascii_strtod(val, NULL);
      }
      g_free(rep); g_free(val); g_free(txt);
    }
    o->cols = MAX(o->cols, c);
    for (; c < MAX_COLS; c++) t[c] = g_strdup("");
    g_ptr_array_add(rows, t);
    g_ptr_array_add(nums, n);
  }
}

static const char *cell_ref(const char *s, int *r, int *c) {
  *r = *c = -1;
  if (*s == '$') s++;
  int col = 0;
  while (g_ascii_isalpha(*s) && col < 100000) col = col * 26 + g_ascii_toupper(*s++) - 'A' + 1;
  if (*s == '$') s++;
  char *e;
  long row = strtol(s, &e, 10);
  if (col && e != s) { *c = col - 1; *r = (int)CLAMP(row, 1, 1 << 20) - 1; }
  return e;
}

typedef struct { int r, c; } Pos;

static GArray *cells(Oc *o, const char *ref) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(Pos));
  if (!ref) return a;
  const char *s = ref;
  gboolean q = FALSE;
  const char *dot = NULL;
  for (; *s && (q || (*s != ':' && *s != ' ')); s++) {
    if (*s == '\'') q = !q;
    if (*s == '.' && !q) dot = s;
  }
  int r0, c0, r1, c1;
  cell_ref(dot ? dot + 1 : ref, &r0, &c0);
  if (r0 < 0) return a;
  r1 = r0;
  c1 = c0;
  if (*s == ':') {
    const char *t = strrchr(s, '.');
    cell_ref(t ? t + 1 : s + 1, &r1, &c1);
    if (r1 < 0) { r1 = r0; c1 = c0; }
  }
  for (int r = r0; r <= r1 && r < o->rows; r++)
    for (int c = c0; c <= c1 && c < o->cols; c++) {
      Pos p = {r, c};
      g_array_append_val(a, p);
    }
  return a;
}

static void put_pts(Oc *o, GArray *a, gboolean num) {
  g_string_append_printf(o->x, num ? "<c:numCache><c:formatCode>General</c:formatCode><c:ptCount val=\"%u\"/>"
                                   : "<c:strCache><c:ptCount val=\"%u\"/>", a->len);
  for (guint i = 0; i < a->len; i++) {
    Pos p = g_array_index(a, Pos, i);
    double v = o->num[p.r][p.c];
    if (num && !isfinite(v)) continue;
    g_string_append_printf(o->x, "<c:pt idx=\"%u\"><c:v>", i);
    char buf[G_ASCII_DTOSTR_BUF_SIZE];
    if (num) g_string_append(o->x, g_ascii_dtostr(buf, sizeof buf, v));
    else esc(o->x, o->text[p.r][p.c]);
    g_string_append(o->x, "</c:v></c:pt>");
  }
  g_string_append(o->x, num ? "</c:numCache>" : "</c:strCache>");
}

typedef enum { T_BAR, T_LINE, T_AREA, T_PIE, T_RING, T_SCATTER, T_BUBBLE, T_RADAR, T_RADAR_FILL, T_N } Type;

static Type type_of(const char *cls, Type def) {
  static const struct { const char *name; Type t; } map[] = {
    {"bar", T_BAR}, {"gantt", T_BAR}, {"line", T_LINE}, {"stock", T_LINE}, {"area", T_AREA}, {"surface", T_AREA}, {"circle", T_PIE},
    {"ring", T_RING}, {"scatter", T_SCATTER}, {"bubble", T_BUBBLE}, {"radar", T_RADAR}, {"filled-radar", T_RADAR_FILL},
  };
  const char *c = cls ? strrchr(cls, ':') : NULL;
  c = c ? c + 1 : cls;
  for (guint i = 0; c && i < G_N_ELEMENTS(map); i++) if (!strcmp(c, map[i].name)) return map[i].t;
  return def;
}

static void put_labels(Oc *o, xmlNodePtr el) {
  char *n = cprop(o, el, "data-label-number");
  gboolean val = n && (!strcmp(n, "value") || !strcmp(n, "value-and-percentage"));
  gboolean pct = n && strstr(n, "percentage"), cat = cprop_is(o, el, "data-label-text", "true");
  g_free(n);
  if (!val && !pct && !cat) return;
  g_string_append(o->x, "<c:dLbls>");
  put_txpr(o, el);
  g_string_append_printf(o->x, "<c:showLegendKey val=\"0\"/><c:showVal val=\"%d\"/><c:showCatName val=\"%d\"/><c:showSerName val=\"0\"/>"
                               "<c:showPercent val=\"%d\"/><c:showBubbleSize val=\"0\"/></c:dLbls>", val, cat, pct);
}

static void put_series(Oc *o, xmlNodePtr ser, int idx, Type t, xmlNodePtr plot, const char *cats) {
  GString *x = o->x;
  gboolean line = t == T_LINE || t == T_SCATTER || t == T_RADAR;
  g_string_append_printf(x, "<c:ser><c:idx val=\"%d\"/><c:order val=\"%d\"/>", idx, idx);
  char *label = od_xml_attr(ser, "label-cell-address"), *vals = od_xml_attr(ser, "values-cell-range-address");
  GArray *la = cells(o, label);
  if (la->len) {
    g_string_append(x, "<c:tx><c:strRef>");
    put_pts(o, la, FALSE);
    g_string_append(x, "</c:strRef></c:tx>");
  }
  g_array_free(la, TRUE);
  if (t == T_SCATTER && !cprop_is(o, plot, "lines", "true") && !cprop_is(o, ser, "lines", "true"))
    g_string_append(x, "<c:spPr><a:ln><a:noFill/></a:ln></c:spPr>");
  else put_sppr(o, ser, line);
  if (line) {
    char *sym = cprop(o, ser, "symbol-type");
    if (!sym) sym = cprop(o, plot, "symbol-type");
    if (!sym || !strcmp(sym, "none")) g_string_append(x, "<c:marker><c:symbol val=\"none\"/></c:marker>");
    else {
      static const char *const shapes[] = {"square", "diamond", "triangle", "circle", "star", "x", "plus"};
      char *col = style_attr(o, ser, "graphic-properties", "fill-color");
      if (!col) col = style_attr(o, ser, "graphic-properties", "stroke-color");
      g_string_append_printf(x, "<c:marker><c:symbol val=\"%s\"/><c:size val=\"7\"/>", shapes[idx % (int)G_N_ELEMENTS(shapes)]);
      if (col) {
        g_string_append(x, "<c:spPr>");
        put_color(x, col, 1);
        g_string_append(x, "</c:spPr>");
      }
      g_free(col);
      g_string_append(x, "</c:marker>");
    }
    g_free(sym);
  }
  int pi = 0;
  OD_XML_FOREACH(pt, ser) {
    if (!od_xml_is(pt, "data-point")) continue;
    char *rep = od_xml_attr(pt, "repeated"), *sn = od_xml_attr(pt, "style-name");
    int n = rep ? CLAMP(atoi(rep), 1, MAX_ROWS) : 1;
    for (int k = 0; sn && k < MIN(n, 1000); k++) {
      double off = cprop_num(o, pt, "pie-offset", 0);
      g_string_append_printf(x, "<c:dPt><c:idx val=\"%d\"/>", pi + k);
      if (off > 0) g_string_append_printf(x, "<c:explosion val=\"%d\"/>", (int)CLAMP(off, 0, 400));
      if (!line) put_sppr(o, pt, FALSE);
      g_string_append(x, "</c:dPt>");
    }
    pi += n;
    g_free(rep);
    g_free(sn);
  }
  xmlNodePtr lbl = ser;
  char *own = cprop(o, ser, "data-label-number");
  if (!own) lbl = plot;
  g_free(own);
  put_labels(o, lbl);
  GArray *v = cells(o, vals);
  if (t == T_SCATTER || t == T_BUBBLE) {
    char *d[2] = {NULL, NULL};
    int nd = 0;
    OD_XML_FOREACH(c, ser) if (od_xml_is(c, "domain") && nd < 2) d[nd++] = od_xml_attr(c, "cell-range-address");
    const char *xr = t == T_BUBBLE && nd > 1 ? d[1] : nd ? d[0] : cats;
    GArray *xa = cells(o, xr);
    if (xa->len) {
      g_string_append(x, "<c:xVal><c:numRef>");
      put_pts(o, xa, TRUE);
      g_string_append(x, "</c:numRef></c:xVal>");
    }
    g_array_free(xa, TRUE);
    GArray *ya = t == T_BUBBLE && nd > 1 ? cells(o, d[0]) : v;
    g_string_append(x, "<c:yVal><c:numRef>");
    put_pts(o, ya, TRUE);
    g_string_append(x, "</c:numRef></c:yVal>");
    if (t == T_BUBBLE) {
      g_string_append(x, "<c:bubbleSize><c:numRef>");
      put_pts(o, v, TRUE);
      g_string_append(x, "</c:numRef></c:bubbleSize>");
    }
    if (ya != v) g_array_free(ya, TRUE);
    g_free(d[0]);
    g_free(d[1]);
  } else {
    GArray *ca = cells(o, cats);
    if (ca->len) {
      g_string_append(x, "<c:cat><c:strRef>");
      put_pts(o, ca, FALSE);
      g_string_append(x, "</c:strRef></c:cat>");
    }
    g_array_free(ca, TRUE);
    g_string_append(x, "<c:val><c:numRef>");
    put_pts(o, v, TRUE);
    g_string_append(x, "</c:numRef></c:val>");
  }
  if (t == T_LINE || t == T_SCATTER) {
    char *in = cprop(o, plot, "interpolation");
    g_string_append_printf(x, "<c:smooth val=\"%d\"/>", in && strstr(in, "spline") ? 1 : 0);
    g_free(in);
  }
  g_string_append(x, "</c:ser>");
  g_array_free(v, TRUE);
  g_free(label);
  g_free(vals);
}

static void put_axis(Oc *o, xmlNodePtr ax, const char *tag, int id, int cross, const char *pos, gboolean hidden, gboolean second, gboolean pct) {
  GString *x = o->x;
  g_string_append_printf(x, "<c:%s><c:axId val=\"%d\"/><c:scaling>", tag, id);
  if (cprop_is(o, ax, "logarithmic", "true")) g_string_append(x, "<c:logBase val=\"10\"/>");
  g_string_append_printf(x, "<c:orientation val=\"%s\"/>", cprop_is(o, ax, "reverse-direction", "true") ? "maxMin" : "minMax");
  double mx = cprop_num(o, ax, "maximum", NAN), mn = cprop_num(o, ax, "minimum", NAN), step = cprop_num(o, ax, "interval-major", NAN);
  char b[G_ASCII_DTOSTR_BUF_SIZE];
  if (isfinite(mx)) g_string_append_printf(x, "<c:max val=\"%s\"/>", g_ascii_dtostr(b, sizeof b, mx));
  if (isfinite(mn)) g_string_append_printf(x, "<c:min val=\"%s\"/>", g_ascii_dtostr(b, sizeof b, mn));
  g_string_append_printf(x, "</c:scaling><c:delete val=\"%d\"/><c:axPos val=\"%s\"/>", hidden || !ax || cprop_is(o, ax, "visible", "false"), pos);
  OD_XML_FOREACH(g, ax) {
    if (!od_xml_is(g, "grid")) continue;
    char *cls = od_xml_attr(g, "class");
    const char *el = cls && !strcmp(cls, "minor") ? "minorGridlines" : "majorGridlines";
    g_free(cls);
    g_string_append_printf(x, "<c:%s>", el);
    put_sppr(o, g, TRUE);
    g_string_append_printf(x, "</c:%s>", el);
  }
  if (!hidden) put_title(o, od_xml_child(ax, "title"));
  g_string_append_printf(x, "<c:numFmt formatCode=\"%s\" sourceLinked=\"0\"/>", pct ? "0%" : "General");
  g_string_append_printf(x, "<c:majorTickMark val=\"out\"/><c:tickLblPos val=\"%s\"/>",
                         cprop_is(o, ax, "display-label", "false") ? "none" : "nextTo");
  if (ax) { put_sppr(o, ax, TRUE); put_txpr(o, ax); }
  g_string_append_printf(x, "<c:crossAx val=\"%d\"/><c:crosses val=\"%s\"/>", cross, second ? "max" : "autoZero");
  if (isfinite(step) && step > 0 && strcmp(tag, "catAx")) g_string_append_printf(x, "<c:majorUnit val=\"%s\"/>", g_ascii_dtostr(b, sizeof b, step));
  g_string_append_printf(x, "</c:%s>", tag);
}

GBytes *sl_odf_chart(xmlDocPtr doc) {
  xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL;
  xmlNodePtr body = od_xml_child(od_xml_child(root, "body"), "chart"), ch = od_xml_child(body, "chart");
  xmlNodePtr plot = od_xml_child(ch, "plot-area"), table = od_xml_child(ch, "table");
  if (!plot || !table) return NULL;
  Oc oc = {0}, *o = &oc;
  o->styles = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  OD_XML_FOREACH(group, root)
    OD_XML_FOREACH(st, group) {
      char *n = od_xml_is(st, "style") ? od_xml_attr(st, "name") : NULL;
      if (n) g_hash_table_replace(o->styles, n, st);
    }
  GPtrArray *rows = g_ptr_array_new_with_free_func((GDestroyNotify)g_strfreev), *nums = g_ptr_array_new_with_free_func(g_free);
  read_rows(o, table, rows, nums);
  o->rows = rows->len;
  o->text = (char ***)rows->pdata;
  o->num = (double **)nums->pdata;
  GString *x = o->x = g_string_new("<c:chartSpace xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" "
                                   "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"><c:chart>");
  char *cls = od_xml_attr(ch, "class");
  Type base = type_of(cls, T_BAR);
  g_free(cls);
  xmlNodePtr title = od_xml_child(ch, "title");
  put_title(o, title);
  g_string_append_printf(x, "<c:autoTitleDeleted val=\"%d\"/><c:plotArea>", title == NULL);

  xmlNodePtr ax_x = NULL, ax_y = NULL, ax_y2 = NULL;
  char *cats = NULL;
  OD_XML_FOREACH(a, plot) {
    if (!od_xml_is(a, "axis")) continue;
    char *dim = od_xml_attr(a, "dimension"), *name = od_xml_attr(a, "name");
    if (dim && !strcmp(dim, "x")) {
      if (!ax_x) ax_x = a;
      xmlNodePtr c = od_xml_child(a, "categories");
      if (c && !cats) cats = od_xml_attr(c, "cell-range-address");
    } else if (dim && !strcmp(dim, "y")) {
      if (name && strstr(name, "secondary")) ax_y2 = a;
      else if (!ax_y) ax_y = a;
    }
    g_free(dim);
    g_free(name);
  }
  char *shared = NULL;
  if (base == T_SCATTER)
    OD_XML_FOREACH(s, plot) {
      xmlNodePtr d = shared ? NULL : od_xml_child(s, "domain");
      if (d) shared = od_xml_attr(d, "cell-range-address");
    }
  gboolean horiz = cprop_is(o, plot, "vertical", "true"), pct = cprop_is(o, plot, "percentage", "true");
  gboolean stacked = pct || cprop_is(o, plot, "stacked", "true");
  gboolean round_ = base == T_PIE || base == T_RING, used2 = FALSE;
  for (int sec = 0; sec < 2; sec++)
    for (Type t = 0; t < T_N; t++) {
      static const char *const el[T_N] = {"barChart", "lineChart", "areaChart", "pieChart", "doughnutChart", "scatterChart",
                                          "bubbleChart", "radarChart", "radarChart"};
      int idx = 0;
      gboolean open = FALSE;
      OD_XML_FOREACH(s, plot) {
        if (!od_xml_is(s, "series")) continue;
        char *sc = od_xml_attr(s, "class"), *at = od_xml_attr(s, "attached-axis");
        Type st = round_ ? base : type_of(sc, base);
        gboolean on2 = !round_ && at && strstr(at, "secondary") && ax_y2;
        g_free(sc);
        g_free(at);
        int i = idx++;
        if (st != t || on2 != sec) continue;
        if (!open) {
          open = TRUE;
          g_string_append_printf(x, "<c:%s>", el[t]);
          if (t == T_BAR) g_string_append_printf(x, "<c:barDir val=\"%s\"/>", horiz ? "bar" : "col");
          if (t == T_SCATTER) g_string_append(x, "<c:scatterStyle val=\"lineMarker\"/>");
          if (t == T_RADAR || t == T_RADAR_FILL) g_string_append_printf(x, "<c:radarStyle val=\"%s\"/>", t == T_RADAR ? "marker" : "filled");
          if (t <= T_AREA) g_string_append_printf(x, "<c:grouping val=\"%s\"/>", pct ? "percentStacked" : stacked ? "stacked" : t == T_BAR ? "clustered" : "standard");
          g_string_append_printf(x, "<c:varyColors val=\"%d\"/>", round_);
        }
        put_series(o, s, i, t, plot, t == T_SCATTER && shared ? shared : cats);
      }
      if (!open) continue;
      if (sec) used2 = TRUE;
      if (t == T_BAR)
        g_string_append_printf(x, "<c:gapWidth val=\"%d\"/><c:overlap val=\"%d\"/>", (int)CLAMP(cprop_num(o, ax_y, "gap-width", 100), 0, 500),
                               stacked ? 100 : (int)CLAMP(cprop_num(o, ax_y, "overlap", 0), -100, 100));
      if (t == T_LINE) g_string_append(x, "<c:marker val=\"1\"/>");
      if (t == T_PIE || t == T_RING) {
        double off = cprop_num(o, plot, "angle-offset", 90);
        g_string_append_printf(x, "<c:firstSliceAng val=\"%d\"/>", (int)fmod(90 - off + 720, 360));
      }
      if (t == T_RING) g_string_append(x, "<c:holeSize val=\"50\"/>");
      if (!round_) g_string_append_printf(x, "<c:axId val=\"%d\"/><c:axId val=\"%d\"/>", sec ? 3 : 1, sec ? 4 : 2);
      g_string_append_printf(x, "</c:%s>", el[t]);
    }
  if (!round_) {
    const char *cat = base == T_SCATTER || base == T_BUBBLE ? "valAx" : "catAx";
    put_axis(o, ax_x, cat, 1, 2, horiz ? "l" : "b", FALSE, FALSE, FALSE);
    put_axis(o, ax_y, "valAx", 2, 1, horiz ? "b" : "l", FALSE, FALSE, pct);
    if (used2) {
      put_axis(o, ax_x, cat, 3, 4, horiz ? "l" : "b", TRUE, FALSE, FALSE);
      put_axis(o, ax_y2, "valAx", 4, 3, horiz ? "t" : "r", FALSE, TRUE, pct);
    }
  }
  xmlNodePtr wall = od_xml_child(plot, "wall");
  if (wall && !round_) put_sppr(o, wall, FALSE);
  g_string_append(x, "</c:plotArea>");
  xmlNodePtr leg = od_xml_child(ch, "legend");
  if (leg) {
    char *pos = od_xml_attr(leg, "legend-position");
    g_string_append_printf(x, "<c:legend><c:legendPos val=\"%s\"/><c:overlay val=\"0\"/>",
                           !pos ? "r" : !strcmp(pos, "start") ? "l" : !strcmp(pos, "top") ? "t" : !strcmp(pos, "bottom") ? "b" : "r");
    g_free(pos);
    put_txpr(o, leg);
    g_string_append(x, "</c:legend>");
  }
  g_string_append(x, "<c:plotVisOnly val=\"1\"/></c:chart>");
  put_sppr(o, ch, FALSE);
  g_string_append(x, "</c:chartSpace>");
  g_free(cats);
  g_free(shared);
  g_ptr_array_unref(rows);
  g_ptr_array_unref(nums);
  g_hash_table_unref(o->styles);
  return g_string_free_to_bytes(x);
}

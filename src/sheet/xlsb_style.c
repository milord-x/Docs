#include "xlsb_priv.h"
#include <math.h>
#include <string.h>

void xb_text(GString *o, const char *s, gboolean attr) {
  const char *from = s;
  for (const char *p = s; (p = strstr(p, "_x")); p += 2)
    if (g_ascii_isxdigit(p[2]) && g_ascii_isxdigit(p[3]) && g_ascii_isxdigit(p[4]) && g_ascii_isxdigit(p[5]) && p[6] == '_') {
      char *head = g_strndup(from, p - from);
      xl_escape(o, head, attr);
      g_free(head);
      g_string_append(o, "_x005F_");
      from = p + 1;
    }
  xl_escape(o, from, attr);
}

void xb_attr(GString *o, const char *name, const char *value) {
  if (!value) return;
  g_string_append_printf(o, " %s=\"", name);
  xb_text(o, value, TRUE);
  g_string_append_c(o, '"');
}

static void color_tag(GString *o, const char *tag, int type, guint ix, int tint, const guint8 *rgba) {
  if (type == 4) return;
  g_string_append_printf(o, "<%s", tag);
  if (type == 1) g_string_append_printf(o, " indexed=\"%u\"", ix);
  else if (type == 2) g_string_append_printf(o, " rgb=\"%02X%02X%02X%02X\"", rgba[3], rgba[0], rgba[1], rgba[2]);
  else if (type == 3) g_string_append_printf(o, " theme=\"%u\"", ix);
  else g_string_append(o, " auto=\"1\"");
  if (tint) { g_string_append(o, " tint=\""); xl_number(o, CLAMP(tint / 32767.0, -1, 1)); g_string_append_c(o, '"'); }
  g_string_append(o, "/>");
}

void xb_color(GString *o, const char *tag, Rd *r) {
  guint8 t = rd_8(r), ix = rd_8(r), c[4];
  gint16 tint = rd_16(r);
  for (int i = 0; i < 4; i++) c[i] = rd_8(r);
  if (!r->bad) color_tag(o, tag, t >> 1, ix, tint, c);
}

static const char *const fills[] = {"none", "solid", "mediumGray", "darkGray", "lightGray", "darkHorizontal", "darkVertical", "darkDown", "darkUp",
  "darkGrid", "darkTrellis", "lightHorizontal", "lightVertical", "lightDown", "lightUp", "lightGrid", "lightTrellis", "gray125", "gray0625"};
static const char *const lines[] = {NULL, "thin", "medium", "dashed", "dotted", "thick", "double", "hair", "mediumDashed", "dashDot",
  "mediumDashDot", "dashDotDot", "mediumDashDotDot", "slantDashDot"};
static const char *const haligns[] = {"general", "left", "center", "right", "fill", "justify", "centerContinuous", "distributed"};
static const char *const valigns[] = {"top", "center", "bottom", "justify", "distributed"};
static const char *pick(const char *const *list, guint n, guint i) { return i < n ? list[i] : NULL; }
#define PICK(list, i) pick(list, G_N_ELEMENTS(list), i)

static void underline(GString *o, int u) {
  if (u) g_string_append(o, u == 2 ? "<u val=\"double\"/>" : u == 0x21 ? "<u val=\"singleAccounting\"/>" : u == 0x22 ? "<u val=\"doubleAccounting\"/>" : "<u/>");
}

static void font(GString *o, GString *run, Rd *r) {
  double size = rd_16(r) / 20.0;
  int flags = rd_16(r), bold = rd_16(r), script = rd_16(r), ul = rd_8(r), family = rd_8(r), charset = rd_8(r);
  rd_8(r);
  GString *s = g_string_new(NULL), *color = g_string_new(NULL);
  xb_color(color, "color", r);
  int scheme = rd_8(r);
  char *name = rd_str(r);
  if (bold >= 600) g_string_append(s, "<b/>");
  if (flags & 0x02) g_string_append(s, "<i/>");
  if (flags & 0x08) g_string_append(s, "<strike/>");
  if (flags & 0x40) g_string_append(s, "<condense/>");
  if (flags & 0x80) g_string_append(s, "<extend/>");
  if (flags & 0x10) g_string_append(s, "<outline/>");
  if (flags & 0x20) g_string_append(s, "<shadow/>");
  underline(s, ul);
  if (script == 1 || script == 2) g_string_append_printf(s, "<vertAlign val=\"%s\"/>", script == 1 ? "superscript" : "subscript");
  if (size > 0) { g_string_append(s, "<sz val=\""); xl_number(s, size); g_string_append(s, "\"/>"); }
  g_string_append(s, color->str);
  for (int k = 0; k < 2; k++) {
    GString *t = k ? run : o;
    g_string_append(t, s->str);
    if (*name) { g_string_append(t, k ? "<rFont" : "<name"); xb_attr(t, "val", name); g_string_append(t, "/>"); }
    if (family) g_string_append_printf(t, "<family val=\"%d\"/>", family);
    if (charset) g_string_append_printf(t, "<charset val=\"%d\"/>", charset);
    if (scheme == 1 || scheme == 2) g_string_append_printf(t, "<scheme val=\"%s\"/>", scheme == 1 ? "major" : "minor");
  }
  g_string_free(s, TRUE);
  g_string_free(color, TRUE);
  g_free(name);
}

static void number(GString *o, const char *name, double v) {
  if (v == 0) return;
  g_string_append_printf(o, " %s=\"", name);
  xl_number(o, v);
  g_string_append_c(o, '"');
}

static void gradient_open(GString *o, int type, const double *v) {
  static const char *const names[] = {"degree", "left", "right", "top", "bottom"};
  g_string_append(o, type ? "<gradientFill type=\"path\"" : "<gradientFill");
  for (int i = type ? 1 : 0; i < (type ? 5 : 1); i++) number(o, names[i], v[i]);
  g_string_append_c(o, '>');
}

static void fill(GString *o, Rd *r) {
  guint32 type = rd_32(r);
  g_string_append(o, "<fill>");
  if (type == 0x28) {
    double v[5];
    Rd skip = *r;
    for (int i = 0; i < 4; i++) rd_32(&skip);
    int kind = rd_32(&skip);
    for (int i = 0; i < 5; i++) v[i] = rd_f(&skip);
    guint32 n = rd_32(&skip);
    gradient_open(o, kind, v);
    for (guint32 i = 0; i < n && !skip.bad && skip.p < skip.e; i++) {
      GString *c = g_string_new(NULL);
      xb_color(c, "color", &skip);
      double at = rd_f(&skip);
      g_string_append(o, "<stop position=\"");
      xl_number(o, at);
      g_string_append_printf(o, "\">%s</stop>", c->len ? c->str : "<color auto=\"1\"/>");
      g_string_free(c, TRUE);
    }
    g_string_append(o, "</gradientFill>");
  } else {
    const char *t = PICK(fills, type);
    g_string_append_printf(o, "<patternFill patternType=\"%s\">", t ? t : "none");
    if (type) { xb_color(o, "fgColor", r); xb_color(o, "bgColor", r); }
    g_string_append(o, "</patternFill>");
  }
  g_string_append(o, "</fill>");
}

static void border(GString *o, Rd *r) {
  static const int order[] = {2, 3, 0, 1, 4};
  static const char *const tags[] = {"top", "bottom", "left", "right", "diagonal"};
  guint8 f = rd_8(r);
  GString *side[5];
  for (int i = 0; i < 5; i++) {
    const char *style = PICK(lines, rd_8(r));
    rd_8(r);
    GString *s = side[i] = g_string_new(NULL);
    g_string_append_printf(s, "<%s", tags[i]);
    if (style) g_string_append_printf(s, " style=\"%s\">", style); else g_string_append_c(s, '>');
    GString *c = g_string_new(NULL);
    xb_color(c, "color", r);
    if (style) g_string_append(s, c->str);
    g_string_free(c, TRUE);
    g_string_append_printf(s, "</%s>", tags[i]);
  }
  g_string_append_printf(o, "<border%s%s>", f & 2 ? " diagonalUp=\"1\"" : "", f & 1 ? " diagonalDown=\"1\"" : "");
  for (int i = 0; i < 5; i++) g_string_append(o, side[order[i]]->str);
  for (int i = 0; i < 5; i++) g_string_free(side[i], TRUE);
  g_string_append(o, "</border>");
}

static void alignment(GString *o, int h, int v, int rot, int indent, int wrap, int last, int shrink, int order) {
  GString *a = g_string_new(NULL);
  const char *t;
  if (h > 0 && (t = PICK(haligns, h))) xb_attr(a, "horizontal", t);
  if (v >= 0 && v != 2 && (t = PICK(valigns, v))) xb_attr(a, "vertical", t);
  if (rot) g_string_append_printf(a, " textRotation=\"%d\"", rot);
  if (wrap) g_string_append(a, " wrapText=\"1\"");
  if (indent) g_string_append_printf(a, " indent=\"%d\"", indent);
  if (last) g_string_append(a, " justifyLastLine=\"1\"");
  if (shrink) g_string_append(a, " shrinkToFit=\"1\"");
  if (order) g_string_append_printf(a, " readingOrder=\"%d\"", order);
  if (a->len) g_string_append_printf(o, "<alignment%s/>", a->str);
  g_string_free(a, TRUE);
}

static void xf(GString *o, Rd *r, gboolean style) {
  static const char *const apply[] = {"NumberFormat", "Font", "Alignment", "Border", "Fill", "Protection"};
  int parent = rd_16(r), fmt = rd_16(r), fn = rd_16(r), fl = rd_16(r), bd = rd_16(r), rot = rd_8(r), indent = rd_8(r);
  guint f = rd_16(r), own = rd_8(r);
  g_string_append_printf(o, "<xf numFmtId=\"%d\" fontId=\"%d\" fillId=\"%d\" borderId=\"%d\"", fmt, fn, fl, bd);
  if (!style) g_string_append_printf(o, " xfId=\"%d\"", parent == 0xFFFF ? 0 : parent);
  if (f & 0x8000) g_string_append(o, " quotePrefix=\"1\"");
  if (f & 0x4000) g_string_append(o, " pivotButton=\"1\"");
  for (int i = 0; i < 6; i++) if (((own >> i) & 1)) g_string_append_printf(o, " apply%s=\"%d\"", apply[i], !style);
  g_string_append_c(o, '>');
  alignment(o, f & 7, (f >> 3) & 7, rot, indent, f & 0x40, f & 0x80, f & 0x100, (f >> 10) & 3);
  if (!(f & 0x1000) || (f & 0x2000)) g_string_append_printf(o, "<protection locked=\"%d\" hidden=\"%d\"/>", (f >> 12) & 1, (f >> 13) & 1);
  g_string_append(o, "</xf>");
}

static void dxf(GString *o, Rd *r) {
  rd_16(r); rd_16(r);
  int n = rd_16(r), pattern = -1, up = 0, down = 0, h = 0, v = -1, rot = 0, indent = 0, wrap = 0, last = 0, shrink = 0, order = 0, locked = -1, hidden = -1, scheme = 0;
  gboolean grad = FALSE;
  GString *fn = g_string_new(NULL), *name = g_string_new(NULL), *fmt = g_string_new(NULL), *fg = g_string_new(NULL), *bg = g_string_new(NULL), *gr = g_string_new(NULL),
          *side[7];
  static const char *const tags[] = {"top", "bottom", "left", "right", "diagonal", "vertical", "horizontal"};
  static const int so[] = {2, 3, 0, 1, 4, 5, 6};
  for (int i = 0; i < 7; i++) side[i] = g_string_new(NULL);
  char *code = NULL;
  int fid = -1;
  for (int i = 0; i < n && !r->bad; i++) {
    int type = rd_16(r), cb = rd_16(r);
    if (cb < 4 || cb - 4 > r->e - r->p) break;
    Rd d = {r->p, r->p + cb - 4};
    r->p = d.e;
    switch (type) {
    case 0x00: pattern = rd_8(&d); break;
    case 0x01: xb_color(fg, "fgColor", &d); break;
    case 0x02: xb_color(bg, "bgColor", &d); break;
    case 0x03: { double x[5]; int t = rd_32(&d); for (int k = 0; k < 5; k++) x[k] = rd_f(&d); gradient_open(gr, t, x); grad = TRUE; break; }
    case 0x04:
      if (!grad) break;
      rd_16(&d);
      g_string_append(gr, "<stop position=\"");
      xl_number(gr, rd_f(&d));
      g_string_append(gr, "\">");
      xb_color(gr, "color", &d);
      g_string_append(gr, "</stop>");
      break;
    case 0x05: xb_color(fn, "color", &d); break;
    case 0x06: case 0x07: case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: {
      GString *s = side[type - 6], *c = g_string_new(NULL);
      xb_color(c, "color", &d);
      const char *line = PICK(lines, rd_16(&d));
      g_string_truncate(s, 0);
      if (line) g_string_append_printf(s, "<%s style=\"%s\">%s</%s>", tags[type - 6], line, c->str, tags[type - 6]);
      else g_string_append_printf(s, "<%s/>", tags[type - 6]);
      g_string_free(c, TRUE);
      break;
    }
    case 0x0D: up = rd_8(&d); break;
    case 0x0E: down = rd_8(&d); break;
    case 0x0F: h = rd_8(&d); break;
    case 0x10: v = rd_8(&d); break;
    case 0x11: rot = rd_8(&d); break;
    case 0x12: indent = MIN(rd_16(&d), 250); break;
    case 0x13: order = rd_8(&d) & 3; break;
    case 0x14: wrap = rd_8(&d); break;
    case 0x15: last = rd_8(&d); break;
    case 0x16: shrink = rd_8(&d); break;
    case 0x18: {
      char *t = rd_utf16(&d, rd_16(&d));
      g_string_append(name, "<name");
      xb_attr(name, "val", t);
      g_string_append(name, "/>");
      g_free(t);
      break;
    }
    case 0x19: g_string_prepend(fn, rd_16(&d) >= 600 ? "<b/>" : "<b val=\"0\"/>"); break;
    case 0x1A: { int u = rd_16(&d); if (u) underline(fn, u); else g_string_append(fn, "<u val=\"none\"/>"); break; }
    case 0x1B: { int t = rd_16(&d); g_string_append_printf(fn, "<vertAlign val=\"%s\"/>", t == 1 ? "superscript" : t == 2 ? "subscript" : "baseline"); break; }
    case 0x1C: g_string_append(fn, rd_8(&d) ? "<i/>" : "<i val=\"0\"/>"); break;
    case 0x1D: g_string_append(fn, rd_8(&d) ? "<strike/>" : "<strike val=\"0\"/>"); break;
    case 0x24: g_string_append(fn, "<sz val=\""); xl_number(fn, rd_32(&d) / 20.0); g_string_append(fn, "\"/>"); break;
    case 0x25: scheme = rd_8(&d); break;
    case 0x26: {
      fid = rd_16(&d);
      int len = rd_16(&d);
      g_free(code);
      if (d.e - d.p == 2 * len) code = rd_utf16(&d, len);
      else if (rd_8(&d) & 1) code = rd_utf16(&d, len);
      else { GString *t = g_string_new(NULL); for (int k = 0; k < len && d.p < d.e; k++) g_string_append_unichar(t, rd_8(&d)); code = g_string_free(t, FALSE); }
      break;
    }
    case 0x29: if (fid < 0) fid = rd_16(&d); break;
    case 0x2B: locked = rd_8(&d); break;
    case 0x2C: hidden = rd_8(&d); break;
    }
  }
  g_string_append(o, "<dxf>");
  if (scheme == 1 || scheme == 2) g_string_append_printf(name, "<scheme val=\"%s\"/>", scheme == 1 ? "major" : "minor");
  if (fn->len || name->len) g_string_append_printf(o, "<font>%s%s</font>", fn->str, name->str);
  if (fid >= 0 && code) { g_string_append_printf(o, "<numFmt numFmtId=\"%d\"", fid); xb_attr(o, "formatCode", code); g_string_append(o, "/>"); }
  if (grad) g_string_append_printf(o, "<fill>%s</gradientFill></fill>", gr->str);
  else if (pattern >= 0 || fg->len || bg->len) {
    const char *t = pattern >= 0 ? PICK(fills, pattern) : NULL;
    g_string_append(o, "<fill><patternFill");
    xb_attr(o, "patternType", t);
    g_string_append_printf(o, ">%s%s</patternFill></fill>", fg->str, bg->str);
  }
  if (h > 0 || v >= 0 || rot || indent || wrap || last || shrink || order) alignment(o, h == 0xFF ? 0 : h, v, rot, indent, wrap, last, shrink, order);
  gboolean any = FALSE;
  for (int i = 0; i < 7; i++) any |= side[i]->len > 0;
  if (any) {
    g_string_append_printf(o, "<border%s%s>", up ? " diagonalUp=\"1\"" : "", down ? " diagonalDown=\"1\"" : "");
    for (int i = 0; i < 7; i++) g_string_append(o, side[so[i]]->str);
    g_string_append(o, "</border>");
  }
  if (locked >= 0 || hidden >= 0) g_string_append_printf(o, "<protection locked=\"%d\" hidden=\"%d\"/>", locked != 0, hidden > 0);
  g_string_append(o, "</dxf>");
  for (int i = 0; i < 7; i++) g_string_free(side[i], TRUE);
  g_string_free(fn, TRUE); g_string_free(name, TRUE); g_string_free(fmt, TRUE); g_string_free(fg, TRUE); g_string_free(bg, TRUE); g_string_free(gr, TRUE);
  g_free(code);
}

GBytes *xb_styles(Xb *b, GBytes *part) {
  static const char *const areas[] = {"wholeTable", "headerRow", "totalRow", "firstColumn", "lastColumn", "firstRowStripe", "secondRowStripe",
    "firstColumnStripe", "secondColumnStripe", "firstHeaderCell", "lastHeaderCell", "firstTotalCell", "lastTotalCell", "firstSubtotalColumn",
    "secondSubtotalColumn", "thirdSubtotalColumn", "firstSubtotalRow", "secondSubtotalRow", "thirdSubtotalRow", "blankRow", "firstColumnSubheading",
    "secondColumnSubheading", "thirdColumnSubheading", "firstRowSubheading", "secondRowSubheading", "thirdRowSubheading", "pageFieldLabels",
    "pageFieldValues"};
  enum { FMTS, FONTS, FILLS, BORDERS, STYLE_XFS, XFS, STYLES, DXFS, TABLES, INDEXED, MRU, N };
  GString *s[N];
  int n[N] = {0}, xfs = XFS, type;
  for (int i = 0; i < N; i++) s[i] = g_string_new(NULL);
  char *table_attrs = NULL;
  gsize size;
  const guint8 *p = part ? g_bytes_get_data(part, &size) : NULL;
  Rd f = {p, p ? p + size : NULL}, r;
  gboolean in_table = FALSE;
  while (rd_next(&f, &type, &r)) switch (type) {
    case 44: {
      int id = rd_16(&r);
      char *code = rd_str(&r);
      g_string_append_printf(s[FMTS], "<numFmt numFmtId=\"%d\"", id);
      xb_attr(s[FMTS], "formatCode", code);
      g_string_append(s[FMTS], "/>");
      n[FMTS]++;
      g_free(code);
      break;
    }
    case 43: {
      GString *run = g_string_new(NULL);
      g_string_append(s[FONTS], "<font>");
      font(s[FONTS], run, &r);
      g_string_append(s[FONTS], "</font>");
      g_ptr_array_add(b->fonts, g_string_free(run, FALSE));
      n[FONTS]++;
      break;
    }
    case 45: fill(s[FILLS], &r); n[FILLS]++; break;
    case 46: border(s[BORDERS], &r); n[BORDERS]++; break;
    case 626: xfs = STYLE_XFS; break;
    case 617: xfs = XFS; break;
    case 47: xf(s[xfs], &r, xfs == STYLE_XFS); n[xfs]++; break;
    case 48: {
      guint32 ix = rd_32(&r);
      int fl = rd_16(&r), id = rd_8(&r), level = rd_8(&r);
      char *name = rd_str(&r);
      g_string_append(s[STYLES], "<cellStyle");
      xb_attr(s[STYLES], "name", name);
      g_string_append_printf(s[STYLES], " xfId=\"%u\"", ix);
      if (fl & 1) g_string_append_printf(s[STYLES], " builtinId=\"%d\"", id);
      if ((fl & 1) && (id == 1 || id == 2)) g_string_append_printf(s[STYLES], " iLevel=\"%d\"", level);
      if (fl & 2) g_string_append(s[STYLES], " hidden=\"1\"");
      if ((fl & 5) == 5) g_string_append(s[STYLES], " customBuiltin=\"1\"");
      g_string_append(s[STYLES], "/>");
      n[STYLES]++;
      g_free(name);
      break;
    }
    case 507: dxf(s[DXFS], &r); n[DXFS]++; break;
    case 508: {
      GString *a = g_string_new(NULL);
      rd_32(&r);
      char *t = rd_nstr(&r), *pv = rd_nstr(&r);
      xb_attr(a, "defaultTableStyle", t);
      xb_attr(a, "defaultPivotStyle", pv);
      g_free(t); g_free(pv);
      g_free(table_attrs);
      table_attrs = g_string_free(a, FALSE);
      break;
    }
    case 510: {
      int fl = rd_16(&r);
      rd_32(&r);
      char *name = rd_str(&r);
      g_string_append(s[TABLES], in_table ? "</tableStyle><tableStyle" : "<tableStyle");
      xb_attr(s[TABLES], "name", name);
      g_string_append_printf(s[TABLES], " pivot=\"%d\" table=\"%d\">", (fl >> 1) & 1, (fl >> 2) & 1);
      in_table = TRUE;
      n[TABLES]++;
      g_free(name);
      break;
    }
    case 512: {
      guint32 area = rd_32(&r), sz = rd_32(&r), id = rd_32(&r);
      const char *t = PICK(areas, area);
      if (in_table && t && id != G_MAXUINT32) g_string_append_printf(s[TABLES], "<tableStyleElement type=\"%s\" size=\"%u\" dxfId=\"%u\"/>", t, MAX(sz, 1), id);
      break;
    }
    case 475: { guint8 c[3]; for (int i = 0; i < 3; i++) c[i] = rd_8(&r); g_string_append_printf(s[INDEXED], "<rgbColor rgb=\"00%02X%02X%02X\"/>", c[0], c[1], c[2]); n[INDEXED]++; break; }
    case 572: xb_color(s[MRU], "color", &r); n[MRU]++; break;
  }
  if (in_table) g_string_append(s[TABLES], "</tableStyle>");
  if (!n[FONTS]) { g_string_append(s[FONTS], "<font><sz val=\"11\"/><name val=\"Calibri\"/></font>"); n[FONTS]++; }
  if (!n[FILLS]) { g_string_append(s[FILLS], "<fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill>"); n[FILLS] = 2; }
  if (!n[BORDERS]) { g_string_append(s[BORDERS], "<border><left/><right/><top/><bottom/><diagonal/></border>"); n[BORDERS]++; }
  if (!n[STYLE_XFS]) { g_string_append(s[STYLE_XFS], "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/>"); n[STYLE_XFS]++; }
  if (!n[XFS]) { g_string_append(s[XFS], "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"); n[XFS]++; }
  static const char *const tags[] = {"numFmts", "fonts", "fills", "borders", "cellStyleXfs", "cellXfs", "cellStyles", "dxfs"};
  GString *o = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">");
  for (int i = FMTS; i <= DXFS; i++) if (n[i]) g_string_append_printf(o, "<%s count=\"%d\">", tags[i], n[i]), g_string_append_len(o, s[i]->str, s[i]->len), g_string_append_printf(o, "</%s>", tags[i]);
  if (n[TABLES] || table_attrs) g_string_append_printf(o, "<tableStyles count=\"%d\"%s>%s</tableStyles>", n[TABLES], table_attrs ? table_attrs : "", s[TABLES]->str);
  if (n[INDEXED] || n[MRU]) {
    g_string_append(o, "<colors>");
    if (n[INDEXED]) g_string_append_printf(o, "<indexedColors>%s</indexedColors>", s[INDEXED]->str);
    if (n[MRU]) g_string_append_printf(o, "<mruColors>%s</mruColors>", s[MRU]->str);
    g_string_append(o, "</colors>");
  }
  g_string_append(o, "</styleSheet>");
  for (int i = 0; i < N; i++) g_string_free(s[i], TRUE);
  g_free(table_attrs);
  return g_string_free_to_bytes(o);
}

static void text_run(GString *o, const char *t) { g_string_append(o, "<t xml:space=\"preserve\">"); xb_text(o, t, FALSE); g_string_append(o, "</t>"); }

void xb_rich(Xb *b, GString *o, Rd *r) {
  guint8 flags = rd_8(r);
  guint32 n = rd_32(r);
  if (n == G_MAXUINT32) n = 0;
  if (r->bad || n > (gsize)(r->e - r->p) / 2) { r->bad = TRUE; text_run(o, ""); return; }
  Rd t = {r->p, r->p + 2 * (gsize)n};
  r->p = t.e;
  guint32 runs = flags & 1 ? rd_32(r) : 0;
  if (r->bad || !runs || runs > (gsize)(r->e - r->p) / 4) { char *s = rd_utf16(&t, n); text_run(o, s); g_free(s); return; }
  guint32 at = 0;
  int fn = -1;
  for (guint32 i = 0; i <= runs; i++) {
    guint32 to = i < runs ? rd_16(r) : n, next = i < runs ? rd_16(r) : 0;
    to = CLAMP(to, at, n);
    if (to > at) {
      char *s = rd_utf16(&t, to - at);
      g_string_append(o, "<r>");
      if (fn >= 0 && fn < (int)b->fonts->len) g_string_append_printf(o, "<rPr>%s</rPr>", (char *)b->fonts->pdata[fn]);
      text_run(o, s);
      g_string_append(o, "</r>");
      g_free(s);
      at = to;
    }
    fn = next;
  }
}

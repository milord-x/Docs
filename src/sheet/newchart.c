#include "newchart.h"
#include "util.h"
#include "xlsx-priv.h"
#include <math.h>
#include <string.h>

#define MAX_SER 100
#define INK "404040"
#define GREY "595959"

static const guint32 palettes[SH_PALETTES][6] = {
  {0x2F6FED, 0x14B8A6, 0xF5A524, 0xE5484D, 0x8E4EC6, 0x7CB342},
  {0},
  {0xD9480F, 0xF08C00, 0xA61E4D, 0xF2C230, 0xC2703D, 0x7A2E3A},
  {0x0B6E4F, 0x2FA77B, 0x8CCB5E, 0x0F8B8D, 0x5E9CA0, 0xC5D86D},
  {0x1B4F9C, 0x4C8DF0, 0x9CC2FA, 0x0E2F5E, 0x2E9CCA, 0x7A8FB8},
  {0x262626, 0x6B6B6B, 0xA6A6A6, 0x454545, 0x8A8A8A, 0xC9C9C9},
};

guint32 sh_chart_color(ShBook *b, int palette, int i) {
  guint32 c;
  if (palette == SH_PALETTE_THEME) {
    guint32 t[12];
    sh_xlsx_theme(b, t, NULL, NULL);
    c = t[4 + i % 6];
  } else c = palettes[CLAMP(palette, 0, SH_PALETTES - 1)][i % 6];
  int turn = i / 6 % 3;
  if (turn) c = xl_tint(c, turn == 1 ? .45 : -.35);
  return SH_RGB(c);
}

static void ser_free(gpointer p) { ShChartSer *s = p; g_free(s->name); g_free(s->cat); g_free(s->val); g_free(s); }

static ShChartSpec *spec_new(void) {
  ShChartSpec *c = g_new0(ShChartSpec, 1);
  c->ser = g_ptr_array_new_with_free_func(ser_free);
  return c;
}

void sh_chart_spec_free(ShChartSpec *c) {
  if (!c) return;
  g_ptr_array_free(c->ser, TRUE);
  g_free(c->title);
  g_free(c);
}

static const ShCell *at(ShSheet *sh, int r, int c) { const ShCell *x = sh_cell(sh, r, c); return x && x->type != SH_EMPTY ? x : NULL; }
static gboolean is_date(ShBook *b, const ShCell *x) { return x->type == SH_NUM && sh_numfmt_is_date(sh_book_get_style(b, x->style)->numfmt); }
static gboolean is_year(const ShCell *x) { return x->type == SH_NUM && x->v.num >= 1900 && x->v.num <= 2100 && x->v.num == floor(x->v.num); }

static ShRange around(ShSheet *sh, ShRange o) {
  for (gboolean again = TRUE; again;) {
    again = FALSE;
    #define ANY(r0, r1, c0, c1) ({ gboolean f_ = FALSE; for (int r_ = (r0); r_ <= (r1) && !f_; r_++) for (int c_ = (c0); c_ <= (c1) && !f_; c_++) f_ = at(sh, r_, c_) != NULL; f_; })
    int a = MAX(o.c1 - 1, 0), z = MIN(o.c2 + 1, SH_MAX_COLS - 1), t = MAX(o.r1 - 1, 0), u = MIN(o.r2 + 1, SH_MAX_ROWS - 1);
    if (u > o.r2 && ANY(u, u, a, z)) { o.r2 = u; again = TRUE; }
    if (t < o.r1 && ANY(t, t, a, z)) { o.r1 = t; again = TRUE; }
    if (z > o.c2 && o.c2 - o.c1 < 250 && ANY(o.r1, o.r2, z, z)) { o.c2 = z; again = TRUE; }
    if (a < o.c1 && ANY(o.r1, o.r2, a, a)) { o.c1 = a; again = TRUE; }
  }
  return o;
}

static gboolean trim(ShSheet *sh, ShRange *o) {
  int ur, uc;
  sh_sheet_used(sh, &ur, &uc);
  o->r2 = MIN(o->r2, ur - 1); o->c2 = MIN(o->c2, uc - 1);
  while (o->r1 <= o->r2 && !ANY(o->r1, o->r1, o->c1, o->c2)) o->r1++;
  while (o->r2 >= o->r1 && !ANY(o->r2, o->r2, o->c1, o->c2)) o->r2--;
  while (o->c1 <= o->c2 && !ANY(o->r1, o->r2, o->c1, o->c1)) o->c1++;
  while (o->c2 >= o->c1 && !ANY(o->r1, o->r2, o->c2, o->c2)) o->c2--;
  return o->r1 <= o->r2 && o->c1 <= o->c2;
}

typedef struct { int text, date, num, n; } Kinds;
static Kinds kinds(ShBook *b, ShSheet *sh, int r0, int r1, int c0, int c1) {
  Kinds k = {0};
  for (int r = r0; r <= r1 && k.n < 2000; r++)
    for (int c = c0; c <= c1; c++) {
      const ShCell *x = at(sh, r, c);
      if (!x) continue;
      k.n++;
      if (x->type == SH_STR) k.text++;
      else if (x->type == SH_NUM && is_date(b, x)) k.date++;
      else if (x->type == SH_NUM) k.num++;
    }
  return k;
}

static void headings(ShBook *b, ShChartSpec *c) {
  ShSheet *sh = c->sheet;
  ShRange r = c->range;
  gboolean corner = !at(sh, r.r1, r.c1);
  c->head_row = c->head_col = FALSE;
  if (r.r2 > r.r1) {
    Kinds top = kinds(b, sh, r.r1, r.r1, MIN(r.c1 + 1, r.c2), r.c2), rest = kinds(b, sh, r.r1 + 1, r.r2, MIN(r.c1 + 1, r.c2), r.c2);
    gboolean years = top.num > 1;
    for (int k = MIN(r.c1 + 1, r.c2); k <= r.c2; k++) { const ShCell *x = at(sh, r.r1, k); if (x && x->type == SH_NUM && !is_date(b, x) && !is_year(x)) years = FALSE; }
    c->head_row = top.n && rest.num && ((top.text > top.num && !top.date) || (top.date && !top.num && !rest.date) || (years && (corner || at(sh, r.r1, r.c1)->type == SH_STR) && r.c2 > r.c1));
  }
  if (r.c2 > r.c1) {
    int r0 = c->head_row ? r.r1 + 1 : r.r1;
    Kinds left = kinds(b, sh, r0, r.r2, r.c1, r.c1), rest = kinds(b, sh, r0, r.r2, r.c1 + 1, r.c2);
    gboolean years = left.num > 1;
    for (int k = r0; k <= r.r2; k++) { const ShCell *x = at(sh, k, r.c1); if (x && x->type == SH_NUM && !is_year(x)) { years = FALSE; break; } }
    const ShCell *name = c->head_row ? at(sh, r.r1, r.c1) : NULL;
    if (name && name->type == SH_NUM) years = FALSE;
    c->head_col = rest.num && (left.text > left.num + left.date || left.date > left.num || years || (corner && c->head_row));
  }
}

static char *ref(ShSheet *sh, int r1, int c1, int r2, int c2) {
  char a[8], z[8], *q = sh_sheet_quoted(sh->name), *t;
  sh_col_name(c1, a); sh_col_name(c2, z);
  if (r1 == r2 && c1 == c2) t = g_strdup_printf("%s!$%s$%d", q, a, r1 + 1);
  else t = g_strdup_printf("%s!$%s$%d:$%s$%d", q, a, r1 + 1, z, r2 + 1);
  g_free(q);
  return t;
}

gboolean sh_chart_series(ShBook *b, ShChartSpec *c) {
  ShSheet *sh = c->sheet;
  ShRange r = c->range;
  int top = r.r1 + (c->head_row && r.r2 > r.r1), left = r.c1 + (c->head_col && r.c2 > r.c1);
  GPtrArray *list = g_ptr_array_new_with_free_func(ser_free);
  gboolean rows = c->by_rows, x_col = FALSE;
  int from = rows ? top : left, to = rows ? r.r2 : r.c2, cat = rows ? (top > r.r1 ? r.r1 : -1) : left > r.c1 ? r.c1 : -1;
  if (c->kind == SH_CH_SCATTER && cat < 0 && to > from) { cat = from++; x_col = TRUE; }
  for (int i = from; i <= to && list->len < MAX_SER; i++) {
    Kinds k = rows ? kinds(b, sh, i, i, left, r.c2) : kinds(b, sh, top, r.r2, i, i);
    if (!k.num && (!k.date || !x_col)) continue;
    ShChartSer *s = g_new0(ShChartSer, 1);
    s->val = rows ? ref(sh, i, left, i, r.c2) : ref(sh, top, i, r.r2, i);
    if (rows ? left > r.c1 : top > r.r1) s->name = rows ? ref(sh, i, r.c1, i, r.c1) : ref(sh, r.r1, i, r.r1, i);
    if (cat >= 0) s->cat = rows ? ref(sh, cat, left, cat, r.c2) : ref(sh, top, cat, r.r2, cat);
    s->color = sh_chart_color(b, MAX(c->palette, 0), list->len);
    g_ptr_array_add(list, s);
    if (c->kind == SH_CH_PIE || c->kind == SH_CH_DOUGHNUT) break;
  }
  if (!list->len) { g_ptr_array_free(list, TRUE); return FALSE; }
  g_ptr_array_free(c->ser, TRUE);
  c->ser = list;
  return TRUE;
}

gboolean sh_chart_use(ShBook *b, ShChartSpec *c, ShSheet *sh, ShRange r) {
  ShChartSpec was = *c;
  if (!trim(sh, &r)) return FALSE;
  c->sheet = sh; c->range = r;
  headings(b, c);
  int h = r.r2 - r.r1 + !c->head_row, w = r.c2 - r.c1 + !c->head_col;
  c->by_rows = w > h;
  c->has_range = TRUE;
  if (sh_chart_series(b, c)) return TRUE;
  *c = was;
  return FALSE;
}

static char *cell_text(ShBook *b, const char *r) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(ShArea));
  char *t = NULL;
  if (r && sh_ref_areas(b, NULL, r, a) && a->len) {
    const ShArea *q = &g_array_index(a, ShArea, 0);
    const ShCell *x = at(q->sheet, q->range.r1, q->range.c1);
    if (x) t = sh_cell_display(b, x, NULL);
  }
  g_array_free(a, TRUE);
  if (t && !*g_strstrip(t)) g_clear_pointer(&t, g_free);
  return t;
}

ShChartSpec *sh_chart_guess(ShBook *b, ShSheet *sh, ShRange sel) {
  ShChartSpec *c = spec_new();
  const ShRange *m = sh_merge_at(sh, sel.r1, sel.c1);
  gboolean one = (sel.r1 == sel.r2 && sel.c1 == sel.c2) || (m && !memcmp(m, &sel, sizeof sel));
  if (one) {
    sel = around(sh, sel);
    while (sel.r2 - sel.r1 > 1 && sel.c2 > sel.c1) {
      Kinds k = kinds(b, sh, sel.r1, sel.r1, sel.c1, sel.c2);
      if (k.n != 1 || !k.text) break;
      sel.r1++;
    }
    if (sel.r2 - sel.r1 > 2 && sh_total_row(sh, sel.r2, sel.c1)) sel.r2--;
  }
  if (!sh_chart_use(b, c, sh, sel)) { sh_chart_spec_free(c); return NULL; }
  c->legend = c->ser->len > 1 ? 'b' : 0;
  if (c->ser->len == 1) c->title = cell_text(b, ((ShChartSer *)c->ser->pdata[0])->name);
  return c;
}

static void esc(GString *o, const char *s) { xl_escape(o, s, FALSE); }

static void put_data(GString *o, ShBook *b, ShSheet *home, const char *tag, const char *r, gboolean num) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(ShArea));
  gboolean ok = sh_ref_areas(b, home, r, a) && a->len == 1;
  ShArea q = ok ? g_array_index(a, ShArea, 0) : (ShArea){0};
  g_array_free(a, TRUE);
  if (ok && !sh_book_ensure_loaded(b, q.sheet, NULL)) ok = FALSE;
  const char *code = NULL;
  gboolean all_num = ok;
  int n = 0;
  if (ok)
    for (int i = q.range.r1; i <= q.range.r2; i++)
      for (int c = q.range.c1; c <= q.range.c2; c++, n++) {
        const ShCell *x = at(q.sheet, i, c);
        if (!x) continue;
        if (x->type != SH_NUM) all_num = FALSE;
        else if (!code) code = sh_book_get_style(b, x->style)->numfmt;
        if (n > 200000) { ok = FALSE; i = q.range.r2; break; }
      }
  gboolean as_num = num || (all_num && n && g_strcmp0(tag, "tx"));
  char *f = sh_formula_to_xlsx(r);
  if (tag) g_string_append_printf(o, "<c:%s>", tag);
  g_string_append(o, as_num ? "<c:numRef><c:f>" : "<c:strRef><c:f>");
  esc(o, f);
  g_free(f);
  g_string_append(o, "</c:f>");
  if (ok) {
    g_string_append(o, as_num ? "<c:numCache><c:formatCode>" : "<c:strCache>");
    if (as_num) { esc(o, code ? code : "General"); g_string_append(o, "</c:formatCode>"); }
    g_string_append_printf(o, "<c:ptCount val=\"%d\"/>", n);
    int k = 0;
    for (int i = q.range.r1; i <= q.range.r2; i++)
      for (int c = q.range.c1; c <= q.range.c2; c++, k++) {
        const ShCell *x = at(q.sheet, i, c);
        if (!x || (as_num && (x->type != SH_NUM || !isfinite(x->v.num)))) continue;
        g_string_append_printf(o, "<c:pt idx=\"%d\"><c:v>", k);
        if (as_num) xl_number(o, x->v.num);
        else { char *t = sh_cell_display(b, x, NULL); esc(o, t); g_free(t); }
        g_string_append(o, "</c:v></c:pt>");
      }
    g_string_append(o, as_num ? "</c:numCache>" : "</c:strCache>");
  }
  g_string_append(o, as_num ? "</c:numRef>" : "</c:strRef>");
  if (tag) g_string_append_printf(o, "</c:%s>", tag);
}

static void put_fill(GString *o, guint32 c, int scheme, int alpha) {
  if (scheme >= 0) g_string_append_printf(o, "<a:solidFill><a:schemeClr val=\"accent%d\">", scheme + 1);
  else g_string_append_printf(o, "<a:solidFill><a:srgbClr val=\"%06X\">", c & 0xFFFFFF);
  if (alpha < 100) g_string_append_printf(o, "<a:alpha val=\"%d000\"/>", alpha);
  g_string_append_printf(o, "</a:%s></a:solidFill>", scheme >= 0 ? "schemeClr" : "srgbClr");
}

static void put_text(GString *o, int size, const char *color, gboolean rot) {
  g_string_append_printf(o, "<c:txPr><a:bodyPr%s/><a:lstStyle/><a:p><a:pPr><a:defRPr sz=\"%d\" b=\"0\"><a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill></a:defRPr></a:pPr><a:endParaRPr lang=\"en-US\"/></a:p></c:txPr>",
                         rot ? " rot=\"-60000000\" vert=\"horz\"" : "", size, color);
}

const char *sh_chart_ink(guint32 c) {
  double y = .299 * ((c >> 16) & 255) + .587 * ((c >> 8) & 255) + .114 * (c & 255);
  return y < 150 ? "FFFFFF" : INK;
}

static int points(ShBook *b, ShSheet *home, const char *r) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(ShArea));
  int n = 0;
  if (sh_ref_areas(b, home, r, a) && a->len) { const ShRange *q = &g_array_index(a, ShArea, 0).range; n = MIN((gint64)(q->r2 - q->r1 + 1) * (q->c2 - q->c1 + 1), 100000); }
  g_array_free(a, TRUE);
  return n;
}

GBytes *sh_chart_xml(ShBook *b, ShSheet *home, const ShChartSpec *c) {
  static const char *const tag[SH_CH_N] = {"barChart", "barChart", "lineChart", "areaChart", "pieChart", "doughnutChart", "scatterChart"};
  gboolean pie = c->kind == SH_CH_PIE || c->kind == SH_CH_DOUGHNUT, bars = c->kind <= SH_CH_BAR, xy = c->kind == SH_CH_SCATTER, line = c->kind == SH_CH_LINE;
  GString *o = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
    "<c:chartSpace xmlns:c=\"http://schemas.openxmlformats.org/drawingml/2006/chart\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
    "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">");
  if (b->date1904) g_string_append(o, "<c:date1904 val=\"1\"/>");
  g_string_append(o, "<c:roundedCorners val=\"0\"/><c:chart>");
  if (c->title && *c->title) {
    g_string_append(o, "<c:title><c:tx><c:rich><a:bodyPr/><a:lstStyle/><a:p><a:pPr><a:defRPr sz=\"1400\" b=\"0\"/></a:pPr><a:r><a:rPr lang=\"en-US\" sz=\"1400\" b=\"0\">"
                       "<a:solidFill><a:srgbClr val=\"" INK "\"/></a:solidFill></a:rPr><a:t>");
    esc(o, c->title);
    g_string_append(o, "</a:t></a:r></a:p></c:rich></c:tx><c:overlay val=\"0\"/></c:title>");
  }
  g_string_append_printf(o, "<c:autoTitleDeleted val=\"%d\"/><c:plotArea><c:layout/><c:%s>", !(c->title && *c->title), tag[c->kind]);
  const char *group = c->stack == SH_STACK_FULL ? "percentStacked" : c->stack ? "stacked" : bars ? "clustered" : "standard";
  if (bars) g_string_append_printf(o, "<c:barDir val=\"%s\"/>", c->kind == SH_CH_BAR ? "bar" : "col");
  if (bars || line || c->kind == SH_CH_AREA) g_string_append_printf(o, "<c:grouping val=\"%s\"/>", group);
  if (xy) g_string_append(o, "<c:scatterStyle val=\"lineMarker\"/>");
  g_string_append_printf(o, "<c:varyColors val=\"%d\"/>", pie);
  for (guint i = 0; i < c->ser->len; i++) {
    const ShChartSer *s = c->ser->pdata[i];
    int scheme = c->palette == SH_PALETTE_THEME && i < 6 ? (int)i : -1;
    g_string_append_printf(o, "<c:ser><c:idx val=\"%u\"/><c:order val=\"%u\"/>", i, i);
    if (s->name) put_data(o, b, home, "tx", s->name, FALSE);
    if (!pie) {
      g_string_append(o, "<c:spPr>");
      if (line) { g_string_append(o, "<a:ln w=\"28575\" cap=\"rnd\">"); put_fill(o, s->color, scheme, 100); g_string_append(o, "<a:round/></a:ln>"); }
      else if (xy) g_string_append(o, "<a:ln w=\"19050\"><a:noFill/></a:ln>");
      else put_fill(o, s->color, scheme, c->kind == SH_CH_AREA && !c->stack && c->ser->len > 1 ? 60 : 100);
      g_string_append(o, "</c:spPr>");
    }
    if (bars) g_string_append(o, "<c:invertIfNegative val=\"0\"/>");
    if (line) g_string_append(o, "<c:marker><c:symbol val=\"none\"/></c:marker>");
    if (xy) { g_string_append(o, "<c:marker><c:symbol val=\"circle\"/><c:size val=\"7\"/><c:spPr>"); put_fill(o, s->color, scheme, 100); g_string_append(o, "<a:ln w=\"9525\"><a:noFill/></a:ln></c:spPr></c:marker>"); }
    if (pie)
      for (int k = 0, n = MIN(points(b, home, s->val), 60); k < n; k++) {
        g_string_append_printf(o, "<c:dPt><c:idx val=\"%d\"/><c:bubble3D val=\"0\"/><c:spPr>", k);
        put_fill(o, sh_chart_color(b, MAX(c->palette, 0), k), c->palette == SH_PALETTE_THEME && k < 6 ? k : -1, 100);
        g_string_append(o, "<a:ln w=\"19050\"><a:solidFill><a:srgbClr val=\"FFFFFF\"/></a:solidFill></a:ln></c:spPr></c:dPt>");
      }
    if (c->labels) {
      g_string_append(o, "<c:dLbls>");
      gboolean inside = c->kind == SH_CH_DOUGHNUT || (c->stack && bars) || c->kind == SH_CH_AREA;
      if (c->kind == SH_CH_DOUGHNUT)
        for (int k = 0, n = MIN(points(b, home, s->val), 60); k < n; k++) {
          g_string_append_printf(o, "<c:dLbl><c:idx val=\"%d\"/>", k);
          put_text(o, 900, sh_chart_ink(sh_chart_color(b, MAX(c->palette, 0), k)), FALSE);
          g_string_append(o, "<c:showLegendKey val=\"0\"/><c:showVal val=\"0\"/><c:showCatName val=\"0\"/><c:showSerName val=\"0\"/><c:showPercent val=\"1\"/><c:showBubbleSize val=\"0\"/></c:dLbl>");
        }
      put_text(o, 900, inside ? sh_chart_ink(s->color) : GREY, FALSE);
      const char *pos = c->kind == SH_CH_PIE || (bars && !c->stack) ? "outEnd" : line || xy ? "t" : NULL;
      if (pos) g_string_append_printf(o, "<c:dLblPos val=\"%s\"/>", pos);
      g_string_append_printf(o, "<c:showLegendKey val=\"0\"/><c:showVal val=\"%d\"/><c:showCatName val=\"0\"/><c:showSerName val=\"0\"/><c:showPercent val=\"%d\"/><c:showBubbleSize val=\"0\"/></c:dLbls>", !pie, pie);
    }
    if (s->cat) put_data(o, b, home, xy ? "xVal" : "cat", s->cat, FALSE);
    put_data(o, b, home, xy ? "yVal" : "val", s->val, TRUE);
    if (line || xy) g_string_append_printf(o, "<c:smooth val=\"%d\"/>", line && c->smooth);
    g_string_append(o, "</c:ser>");
  }
  if (bars) g_string_append_printf(o, "<c:gapWidth val=\"%d\"/><c:overlap val=\"%d\"/>", c->stack || c->ser->len == 1 ? 60 : 80, c->stack ? 100 : 0);
  if (line) g_string_append(o, "<c:marker val=\"1\"/>");
  if (pie) g_string_append(o, "<c:firstSliceAng val=\"0\"/>");
  if (c->kind == SH_CH_DOUGHNUT) g_string_append(o, "<c:holeSize val=\"58\"/>");
  if (!pie) g_string_append(o, "<c:axId val=\"111111111\"/><c:axId val=\"222222222\"/>");
  g_string_append_printf(o, "</c:%s>", tag[c->kind]);
  #define LINE(c) "<a:ln w=\"9525\"><a:solidFill><a:srgbClr val=\"" c "\"/></a:solidFill></a:ln>"
  #define GRID "<c:majorGridlines><c:spPr>" LINE("E3E5E8") "</c:spPr></c:majorGridlines>"
  if (!pie) {
    gboolean side = c->kind == SH_CH_BAR;
    const char *x = xy ? "valAx" : "catAx";
    g_string_append_printf(o, "<c:%s><c:axId val=\"111111111\"/><c:scaling><c:orientation val=\"%s\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"%s\"/>%s"
      "<c:numFmt formatCode=\"General\" sourceLinked=\"1\"/><c:majorTickMark val=\"none\"/><c:minorTickMark val=\"none\"/><c:tickLblPos val=\"low\"/><c:spPr>" LINE("BFC3C9") "</c:spPr>",
      x, side && !c->upward ? "maxMin" : "minMax", side ? "l" : "b", xy ? GRID : "");
    put_text(o, 900, GREY, TRUE);
    g_string_append(o, "<c:crossAx val=\"222222222\"/><c:crosses val=\"autoZero\"/>");
    if (xy) g_string_append(o, "<c:crossBetween val=\"midCat\"/></c:valAx>");
    else g_string_append(o, "<c:auto val=\"1\"/><c:lblAlgn val=\"ctr\"/><c:lblOffset val=\"100\"/><c:noMultiLvlLbl val=\"0\"/></c:catAx>");
    g_string_append_printf(o, "<c:valAx><c:axId val=\"222222222\"/><c:scaling><c:orientation val=\"minMax\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"%s\"/>" GRID
      "<c:numFmt formatCode=\"%s\" sourceLinked=\"%d\"/><c:majorTickMark val=\"none\"/><c:minorTickMark val=\"none\"/><c:tickLblPos val=\"nextTo\"/><c:spPr><a:ln><a:noFill/></a:ln></c:spPr>",
      side ? "b" : "l", c->stack == SH_STACK_FULL ? "0%" : "General", c->stack != SH_STACK_FULL);
    put_text(o, 900, GREY, TRUE);
    g_string_append_printf(o, "<c:crossAx val=\"111111111\"/><c:crosses val=\"%s\"/><c:crossBetween val=\"%s\"/></c:valAx>", side && !c->upward ? "max" : "autoZero", bars || line ? "between" : "midCat");
  }
  g_string_append(o, "</c:plotArea>");
  if (c->legend) {
    g_string_append_printf(o, "<c:legend><c:legendPos val=\"%c\"/><c:overlay val=\"0\"/>", c->legend);
    put_text(o, 900, GREY, FALSE);
    g_string_append(o, "</c:legend>");
  }
  g_string_append(o, "<c:plotVisOnly val=\"1\"/><c:dispBlanksAs val=\"gap\"/></c:chart>"
    "<c:spPr><a:solidFill><a:srgbClr val=\"FFFFFF\"/></a:solidFill>" LINE("D9DCE0") "</c:spPr></c:chartSpace>");
  return g_string_free_to_bytes(o);
}

static const char *const known[] = {"chartSpace", "date1904", "roundedCorners", "chart", "title", "tx", "rich", "bodyPr", "lstStyle", "p", "pPr", "defRPr", "r", "rPr", "t",
  "endParaRPr", "overlay", "autoTitleDeleted", "plotArea", "layout", "barChart", "lineChart", "areaChart", "pieChart", "doughnutChart", "scatterChart", "barDir", "grouping",
  "varyColors", "ser", "idx", "order", "strRef", "numRef", "f", "strCache", "numCache", "ptCount", "pt", "v", "formatCode", "spPr", "ln", "solidFill", "srgbClr", "schemeClr",
  "noFill", "alpha", "round", "invertIfNegative", "dPt", "bubble3D", "cat", "val", "xVal", "yVal", "smooth", "marker", "symbol", "size", "dLbls", "dLbl", "dLblPos", "showLegendKey",
  "showVal", "showCatName", "showSerName", "showPercent", "showBubbleSize", "gapWidth", "overlap", "axId", "firstSliceAng", "holeSize", "scatterStyle", "catAx", "valAx", "scaling",
  "orientation", "delete", "axPos", "majorGridlines", "numFmt", "majorTickMark", "minorTickMark", "tickLblPos", "crossAx", "crosses", "auto", "lblAlgn", "lblOffset",
  "noMultiLvlLbl", "crossBetween", "legend", "legendPos", "plotVisOnly", "dispBlanksAs", "txPr", "printSettings", "headerFooter", "pageMargins", "pageSetup", "lumMod", "lumOff", "latin", "ea", "cs", NULL};

static const char *const minor[] = {"AlternateContent", "extLst", "effectLst", "style", "lang", "prstDash", "miter", "headEnd", "tailEnd", "printSettings", "pivotFmts", "baseTimeUnit", "leaderLines", "showLeaderLines", NULL};

static gboolean simple(xmlNodePtr n, int depth) {
  if (depth > 40) return FALSE;
  OD_XML_FOREACH(c, n) {
    if (c->type != XML_ELEMENT_NODE) continue;
    if (g_strv_contains(minor, (const char *)c->name)) continue;
    if (!g_strv_contains(known, (const char *)c->name)) return FALSE;
    gboolean font = od_xml_is(c, "defRPr") || od_xml_is(c, "rPr");
    if (font) {
      char *face = od_xml_attr(od_xml_child(c, "latin"), "typeface");
      gboolean own = face && *face != '+';
      g_free(face);
      if (own) return FALSE;
      char *sz = od_xml_attr(c, "sz"), *b = od_xml_attr(c, "b"), *i = od_xml_attr(c, "i"), *u = od_xml_attr(c, "u"), *col = od_xml_attr(od_xml_child(od_xml_child(c, "solidFill"), "srgbClr"), "val");
      double pt = sz ? atof(sz) / 100 : 10;
      guint32 q = col ? strtoul(col, NULL, 16) : 0;
      int hi = MAX(MAX((q >> 16) & 255, (q >> 8) & 255), q & 255), lo = MIN(MIN((q >> 16) & 255, (q >> 8) & 255), q & 255);
      gboolean ours = pt >= 7 && pt <= 18 && !(b && *b == '1') && !(i && *i == '1') && (!u || !strcmp(u, "none")) && hi - lo < 40;
      g_free(sz); g_free(b); g_free(i); g_free(u); g_free(col);
      if (!ours) return FALSE;
    }
    if (!simple(c, depth + 1)) return FALSE;
  }
  return TRUE;
}

static char *val_of(xmlNodePtr n, const char *child) { return od_xml_attr(od_xml_child(n, child), "val"); }
static char *ref_of(xmlNodePtr box) {
  xmlNodePtr r = od_xml_child(box, "strRef");
  if (!r) r = od_xml_child(box, "numRef");
  char *t = r ? od_xml_text(od_xml_child(r, "f")) : NULL, *f = t && *t ? sh_formula_from_xlsx(t) : NULL;
  g_free(t);
  return f;
}

static gboolean one_area(ShBook *b, ShSheet *home, const char *r, ShArea *out) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(ShArea));
  gboolean ok = r && sh_ref_areas(b, home, r, a) && a->len == 1;
  if (ok) *out = g_array_index(a, ShArea, 0);
  g_array_free(a, TRUE);
  return ok;
}

static void find_range(ShBook *b, ShSheet *home, ShChartSpec *c) {
  ShArea v0, a, cat = {0};
  const ShChartSer *s0 = c->ser->pdata[0];
  if (!one_area(b, home, s0->val, &v0)) return;
  gboolean has_cat = one_area(b, home, s0->cat, &cat), has_name = FALSE;
  ShRange r = v0.range;
  for (guint i = 0; i < c->ser->len; i++) {
    const ShChartSer *s = c->ser->pdata[i];
    ShArea x[3] = {v0, v0, v0};
    if (!one_area(b, home, s->val, &x[0]) || (s->name && !one_area(b, home, s->name, &x[1])) || (s->cat && !one_area(b, home, s->cat, &x[2]))) return;
    if (s->name) has_name = TRUE;
    for (int k = 0; k < 3; k++) {
      if (x[k].sheet != v0.sheet) return;
      a = x[k];
      r = (ShRange){MIN(r.r1, a.range.r1), MIN(r.c1, a.range.c1), MAX(r.r2, a.range.r2), MAX(r.c2, a.range.c2)};
    }
  }
  if (!sh_book_ensure_loaded(b, v0.sheet, NULL)) return;
  for (int rows = 0; rows < 2; rows++)
    for (int x_head = has_cat; x_head >= 0; x_head--) {
      ShChartSpec t = *c;
      t.ser = g_ptr_array_new_with_free_func(ser_free);
      t.sheet = v0.sheet; t.range = r; t.by_rows = rows;
      t.head_row = rows ? x_head : has_name; t.head_col = rows ? has_name : x_head;
      gboolean same = sh_chart_series(b, &t) && t.ser->len == c->ser->len;
      for (guint i = 0; same && i < c->ser->len; i++) {
        const ShChartSer *p = c->ser->pdata[i], *q = t.ser->pdata[i];
        const char *u[3][2] = {{p->val, q->val}, {p->name, q->name}, {p->cat, q->cat}};
        for (int k = 0; k < 3 && same; k++) {
          ShArea f, g;
          same = !u[k][0] == !u[k][1] && (!u[k][0] || (one_area(b, home, u[k][0], &f) && one_area(b, home, u[k][1], &g) && f.sheet == g.sheet && !memcmp(&f.range, &g.range, sizeof f.range)));
        }
      }
      g_ptr_array_free(t.ser, TRUE);
      if (!same) continue;
      c->has_range = TRUE;
      c->sheet = t.sheet; c->range = r; c->by_rows = rows; c->head_row = t.head_row; c->head_col = t.head_col;
      return;
    }
}

static guint32 color_of(ShBook *b, xmlNodePtr pr, int *scheme) {
  xmlNodePtr f = od_xml_child(pr, "solidFill"), c;
  if (!f) f = od_xml_child(od_xml_child(pr, "ln"), "solidFill");
  guint32 v = 0;
  if ((c = od_xml_child(f, "srgbClr"))) { char *t = od_xml_attr(c, "val"); if (t) v = SH_RGB(strtoul(t, NULL, 16)); g_free(t); }
  else if ((c = od_xml_child(f, "schemeClr"))) {
    char *t = od_xml_attr(c, "val");
    if (t && g_str_has_prefix(t, "accent") && t[6] >= '1' && t[6] <= '6') { *scheme = 1; v = sh_chart_color(b, SH_PALETTE_THEME, t[6] - '1'); }
    g_free(t);
  }
  return v;
}

ShChartSpec *sh_chart_spec(ShBook *b, ShSheet *home, GBytes *xml) {
  xmlDocPtr doc = xml ? od_xml_parse(xml) : NULL;
  xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL, chart = od_xml_child(root, "chart"), plot = od_xml_child(chart, "plotArea"), g = NULL;
  static const char *const tags[] = {"barChart", "lineChart", "areaChart", "pieChart", "doughnutChart", "scatterChart"};
  static const ShChartKind kinds_[] = {SH_CH_COLUMN, SH_CH_LINE, SH_CH_AREA, SH_CH_PIE, SH_CH_DOUGHNUT, SH_CH_SCATTER};
  int n = 0, axes = 0;
  ShChartSpec *c = spec_new();
  OD_XML_FOREACH(k, plot) {
    for (guint i = 0; i < G_N_ELEMENTS(tags); i++) if (od_xml_is(k, tags[i])) { g = k; n++; c->kind = kinds_[i]; }
    if (od_xml_is(k, "catAx") || od_xml_is(k, "valAx")) { axes++; if (od_xml_child(k, "title")) n = 9; }
  }
  if (!plot || n != 1 || axes > 2 || !simple(root, 0)) goto no;
  char *t = val_of(g, "barDir");
  if (!g_strcmp0(t, "bar")) c->kind = SH_CH_BAR;
  g_free(t);
  if (c->kind == SH_CH_BAR) {
    OD_XML_FOREACH(ax, plot) if (od_xml_is(ax, "catAx")) { char *q = val_of(od_xml_child(ax, "scaling"), "orientation"); c->upward = g_strcmp0(q, "maxMin") != 0; g_free(q); }
  }
  t = val_of(g, "grouping");
  c->stack = !g_strcmp0(t, "percentStacked") ? SH_STACK_FULL : !g_strcmp0(t, "stacked") ? SH_STACK_YES : SH_STACK_NO;
  g_free(t);
  c->palette = -1;
  int scheme = 0;
  guint32 point[2] = {0};
  OD_XML_FOREACH(s, g) {
    if (!od_xml_is(s, "ser")) continue;
    char *val = ref_of(od_xml_child(s, "val"));
    if (!val) val = ref_of(od_xml_child(s, "yVal"));
    if (!val) goto no;
    ShChartSer *x = g_new0(ShChartSer, 1);
    g_ptr_array_add(c->ser, x);
    x->val = val;
    x->name = ref_of(od_xml_child(s, "tx"));
    x->cat = ref_of(od_xml_child(s, c->kind == SH_CH_SCATTER ? "xVal" : "cat"));
    if (od_xml_child(s, "tx") && !x->name) goto no;
    xmlNodePtr pr = od_xml_child(s, "spPr");
    if (c->kind == SH_CH_SCATTER && !color_of(b, pr, &scheme)) pr = od_xml_child(od_xml_child(s, "marker"), "spPr");
    x->color = color_of(b, pr, &scheme);
    int k = 0;
    OD_XML_FOREACH(d, s) if (od_xml_is(d, "dPt")) {
      if (c->kind != SH_CH_PIE && c->kind != SH_CH_DOUGHNUT) goto no;
      if (k < 2 && c->ser->len == 1) point[k] = color_of(b, od_xml_child(d, "spPr"), &scheme);
      k++;
    }
    xmlNodePtr l = od_xml_child(s, "dLbls");
    char *v = val_of(l, "showVal"), *p = val_of(l, "showPercent"), *m = val_of(s, "smooth");
    c->labels |= !g_strcmp0(v, "1") || !g_strcmp0(p, "1");
    c->smooth |= !g_strcmp0(m, "1");
    g_free(v); g_free(p); g_free(m);
  }
  if (!c->ser->len || c->ser->len > MAX_SER) goto no;
  gboolean pie = c->kind == SH_CH_PIE || c->kind == SH_CH_DOUGHNUT;
  guint32 first = pie ? point[0] : ((ShChartSer *)c->ser->pdata[0])->color, second = pie ? point[1] : c->ser->len > 1 ? ((ShChartSer *)c->ser->pdata[1])->color : 0;
  for (int i = 0; i < SH_PALETTES && c->palette < 0; i++)
    if ((first == sh_chart_color(b, i, 0) || (scheme && i == SH_PALETTE_THEME)) && (!second || second == sh_chart_color(b, i, 1))) c->palette = i;
  for (guint i = 0; i < c->ser->len; i++) { ShChartSer *x = c->ser->pdata[i]; if (!x->color) x->color = sh_chart_color(b, MAX(c->palette, SH_PALETTE_THEME), i); }
  xmlNodePtr title = od_xml_child(chart, "title"), leg = od_xml_child(chart, "legend");
  if (title) {
    GString *o = g_string_new(NULL);
    OD_XML_FOREACH(p, od_xml_child(od_xml_child(title, "tx"), "rich")) {
      if (!od_xml_is(p, "p")) continue;
      if (o->len) g_string_append_c(o, ' ');
      OD_XML_FOREACH(r, p) { char *u = od_xml_is(r, "r") ? od_xml_text(od_xml_child(r, "t")) : NULL; if (u) g_string_append(o, u); g_free(u); }
    }
    if (!o->len) { g_string_free(o, TRUE); goto no; }
    c->title = g_string_free(o, FALSE);
  }
  if (leg) { t = val_of(leg, "legendPos"); c->legend = t && strchr("rbtl", *t) && *t ? *t : 'r'; g_free(t); }
  xmlFreeDoc(doc);
  find_range(b, home, c);
  return c;
no:
  if (doc) xmlFreeDoc(doc);
  sh_chart_spec_free(c);
  return NULL;
}

GBytes *sh_chart_fresh(ShBook *b, ShSheet *home, GBytes *xml) {
  ShChartSpec *c = sh_chart_spec(b, home, xml);
  if (!c) return g_bytes_ref(xml);
  GBytes *n = sh_chart_xml(b, home, c);
  sh_chart_spec_free(c);
  return n;
}

#include "ai_priv.h"
#include "func.h"
#include "print.h"
#include <math.h>
#include <string.h>

#define MAX_CELLS 100000
#define MAX_CHANGES 200

const char sh_ai_help[] =
  "Each operation is an object with \"op\" and \"at\". Addresses: \"Sales!B7\", \"Sales!B7:D9\", \"Sales!5:7\" (rows), \"Sales!C:D\" (columns), \"'My sheet'!A1\".\n"
  "All addresses and formulas mean the sheet as it is now, before this batch; rows move only after everything else is written.\n"
  "Formulas are English with commas: \"=IF(C2>1.5,\\\"yes\\\",\\\"no\\\")\". Dates: \"2026-03-01\". Numbers without units or thousands separators. Calculate with formulas, not in your head.\n"
  "- set: write cells. value for one cell (or the same in every cell; a formula is adapted to each cell), values for a block, row by row. null keeps a cell, \"\" empties it.\n"
  "  {\"op\":\"set\",\"at\":\"Sales!B7\",\"value\":125.5}\n"
  "  {\"op\":\"set\",\"at\":\"Sales!E2:E40\",\"value\":\"=C2*D2\"}\n"
  "  {\"op\":\"set\",\"at\":\"Sales!A41\",\"values\":[[\"2026-03-01\",\"North\",12],[\"2026-03-02\",\"South\",7]]}\n"
  "- fill: copy the first row of the range down over the rest (direction \"right\": the first column to the right). series:true continues 1, 2, 3 or dates.\n"
  "  {\"op\":\"fill\",\"at\":\"Sales!E2:E40\"}\n"
  "- format: any of bold, italic, underline, strike, wrap (true/false), size (points), color, fill (\"#RRGGBB\" or \"none\"), align (left, center, right, general), width (column width in characters or \"auto\"), number_format (general, integer, number, percent, currency, date, datetime, time, text or an Excel code such as \"#,##0.00\").\n"
  "  {\"op\":\"format\",\"at\":\"Sales!A1:E1\",\"bold\":true,\"fill\":\"#FFF2CC\"}\n"
  "- insert_rows / insert_cols: new ones before that row or column, count of them; values fills them.\n"
  "  {\"op\":\"insert_rows\",\"at\":\"Sales!5\",\"count\":1,\"values\":[[\"2026-03-01\",\"North\",12]]}\n"
  "- delete_rows / delete_cols: {\"op\":\"delete_rows\",\"at\":\"Sales!5:7\"}\n"
  "- sort: whole rows of the range by a column letter or header name; several: [\"Region\",\"Total desc\"].\n"
  "  {\"op\":\"sort\",\"at\":\"Sales\",\"by\":\"C\",\"order\":\"desc\"}\n"
  "- clear: {\"op\":\"clear\",\"at\":\"Sales!B2:B9\",\"what\":\"values\"} what: values, format or all.\n"
  "- add_sheet: {\"op\":\"add_sheet\",\"name\":\"Summary\"}; later operations of the same batch can write to it.\n"
  "- rename_sheet: {\"op\":\"rename_sheet\",\"at\":\"Sheet1\",\"name\":\"Costs\"}\n"
  "- format also takes valign (top, middle, bottom), rotation (degrees -90 to 90, or \"vertical\" for stacked letters, 0 = none) and height (row height in points or \"auto\", for the rows of the range).\n"
  "  {\"op\":\"format\",\"at\":\"Sales!A1:E1\",\"valign\":\"middle\",\"rotation\":45,\"height\":30}\n"
  "- borders: lines of a range. where: all, outer, inner, horizontal, vertical, left, top, right, bottom or none (removes them); style: thin, medium, thick, dashed, dotted, double; color \"#RRGGBB\".\n"
  "  {\"op\":\"borders\",\"at\":\"Sales!A1:E20\",\"where\":\"all\",\"style\":\"thin\",\"color\":\"#999999\"}\n"
  "- merge / unmerge: one cell of the range; merge keeps only the top left value. {\"op\":\"merge\",\"at\":\"Sales!A1:E1\"}\n"
  "- hide_rows, hide_cols, show_rows, show_cols: {\"op\":\"hide_cols\",\"at\":\"Sales!C:D\"}\n"
  "- freeze: rows and columns that stay in view while scrolling, counted from the top left; 0 unfreezes. {\"op\":\"freeze\",\"at\":\"Sales\",\"rows\":1,\"cols\":0}\n"
  "- tab_color: {\"op\":\"tab_color\",\"at\":\"Sales\",\"color\":\"#34A853\"} (\"none\" removes it)\n"
  "- page_setup: how the sheet is printed and saved as PDF, stored in the file; give only what changes. orientation: portrait or landscape; paper: A4, A3, A5, B5, Letter, Legal, Tabloid, Executive;\n"
  "  margins: normal, narrow, wide or {\"top\":2,\"bottom\":2,\"left\":1.5,\"right\":1.5} in cm; fit: width, height, page or none; scale: 10 to 400 percent (without fit);\n"
  "  gridlines: true/false; center: true/false (horizontally on the page); repeat_rows: rows printed on every page, \"1\" or \"1:2\" (0 = none); repeat_cols: \"A\" or \"A:B\" (0 = none).\n"
  "  {\"op\":\"page_setup\",\"at\":\"Sales\",\"orientation\":\"landscape\",\"paper\":\"A4\",\"margins\":\"narrow\",\"fit\":\"width\",\"repeat_rows\":\"1\"}\n";

typedef enum { OP_SET, OP_FILL, OP_FORMAT, OP_INSERT, OP_DELETE, OP_SORT, OP_CLEAR, OP_ADD, OP_RENAME,
               OP_BORDERS, OP_MERGE, OP_UNMERGE, OP_HIDE, OP_SHOW, OP_FREEZE, OP_TAB, OP_PAGE } OpKind;
typedef struct { ShStyleProp prop; ShStyleVal val; } Prop;
typedef struct { int col; gboolean desc; } Key;
typedef struct {
  OpKind kind;
  int no;
  At at;
  char **v;
  int rows, cols;
  gboolean same;
  GArray *props;
  char *numfmt;
  double width;
  gboolean by_row;
  gboolean series;
  int count;
  GArray *keys;
  int clear;
  char *name;
  char *words;
  double height;
  int where, line;
  guint32 color;
  int frz_r, frz_c;
  ShPaper paper;
  int titles[4];
  gboolean set_titles;
} Op;

typedef struct {
  Sheet *s;
  GPtrArray *ops;
  AtNames names;
} Batch;

static void op_free(gpointer p) {
  Op *o = p;
  for (int i = 0; o->v && i < o->rows * o->cols; i++) g_free(o->v[i]);
  g_free(o->v);
  if (o->props) g_array_free(o->props, TRUE);
  if (o->keys) g_array_free(o->keys, TRUE);
  g_free(o->numfmt); g_free(o->name); g_free(o->words);
  g_free(o);
}

static void batch_free(Batch *b) {
  if (b->ops) g_ptr_array_unref(b->ops);
  if (b->names.added) g_ptr_array_unref(b->names.added);
  if (b->names.renamed) g_ptr_array_unref(b->names.renamed);
}

static char *first_text(JsonObject *j, const char *const *names) {
  for (int i = 0; names[i]; i++) { char *t = od_js_text(j, names[i]); if (t) return t; }
  return NULL;
}

static char *cell_input(JsonNode *n) {
  if (!n || JSON_NODE_HOLDS_NULL(n) || !JSON_NODE_HOLDS_VALUE(n)) return NULL;
  GType t = json_node_get_value_type(n);
  if (t == G_TYPE_BOOLEAN) return g_strdup(json_node_get_boolean(n) ? "TRUE" : "FALSE");
  if (t == G_TYPE_INT64) return g_strdup_printf("%" G_GINT64_FORMAT, json_node_get_int(n));
  if (t == G_TYPE_DOUBLE) {
    char b[G_ASCII_DTOSTR_BUF_SIZE];
    double v = json_node_get_double(n);
    if (!isfinite(v)) return g_strdup("");
    g_ascii_formatd(b, sizeof b, "%.15g", v);
    if (g_ascii_strtod(b, NULL) != v) g_ascii_dtostr(b, sizeof b, v);
    return g_strdup(b);
  }
  const char *s = json_node_get_string(n);
  if (!g_utf8_validate(s, -1, NULL)) return g_utf8_make_valid(s, -1);
  if (*s == '=' || *s == '\'') return g_strdup(s);
  gsize len = strlen(s), digits = strspn(s, "0123456789");
  if ((digits == len && ((len > 1 && *s == '0') || len > 15)) || (*s == '+' && g_ascii_isdigit(s[1]))) return g_strconcat("'", s, NULL);
  const char *p = s + (*s == '-');
  gsize k = strspn(p, "0123456789");
  if (k >= 1 && k <= 3 && p[k] == ',') {
    const char *q = p + k;
    while (*q == ',' && g_ascii_isdigit(q[1]) && g_ascii_isdigit(q[2]) && g_ascii_isdigit(q[3])) q += 4;
    if ((!*q || (*q == '.' && strspn(q + 1, "0123456789") == strlen(q + 1))) && *q != ',') {
      GString *o = g_string_new(NULL);
      for (; *s; s++) if (*s != ',') g_string_append_c(o, *s);
      return g_string_free(o, FALSE);
    }
  }
  return g_strdup(s);
}

static gboolean take_values(Op *o, JsonNode *n, gboolean column, GError **error) {
  if (!JSON_NODE_HOLDS_ARRAY(n)) {
    o->rows = o->cols = 1;
    o->v = g_new0(char *, 1);
    o->v[0] = cell_input(n);
    if (!o->v[0] && !JSON_NODE_HOLDS_NULL(n)) FAIL("values must be texts, numbers, true, false or null");
    return TRUE;
  }
  JsonArray *a = json_node_get_array(n);
  guint len = json_array_get_length(a), wide = 0, deep = 0;
  if (!len) FAIL("values is empty");
  for (guint i = 0; i < len; i++) {
    JsonNode *k = json_array_get_element(a, i);
    if (JSON_NODE_HOLDS_ARRAY(k)) { deep++; wide = MAX(wide, json_array_get_length(json_node_get_array(k))); }
    else if (JSON_NODE_HOLDS_OBJECT(k)) FAIL("values must be rows of plain values: [[\"a\",1],[\"b\",2]]");
  }
  if (deep && deep != len) FAIL("values mixes rows and single values; write [[\"a\",1],[\"b\",2]]");
  if (deep && !wide) FAIL("values is empty");
  o->rows = deep ? len : column ? len : 1;
  o->cols = deep ? wide : column ? 1 : len;
  if ((double)o->rows * o->cols > MAX_CELLS) FAIL("too many cells in one operation, at most %d", MAX_CELLS);
  o->v = g_new0(char *, o->rows * o->cols);
  for (guint i = 0; i < len; i++) {
    JsonNode *k = json_array_get_element(a, i);
    if (!deep) { o->v[i] = cell_input(k); continue; }
    JsonArray *row = json_node_get_array(k);
    for (guint j = 0; j < json_array_get_length(row); j++) {
      JsonNode *e = json_array_get_element(row, j);
      if (JSON_NODE_HOLDS_ARRAY(e) || JSON_NODE_HOLDS_OBJECT(e)) FAIL("row %u, value %u is not a plain value", i + 1, j + 1);
      o->v[i * wide + j] = cell_input(e);
    }
  }
  return TRUE;
}

static void say(Op *o, const char *t) {
  char *n = o->words ? g_strdup_printf("%s, %s", o->words, t) : g_strdup(t);
  g_free(o->words);
  o->words = n;
}

static gboolean color(Op *o, JsonObject *j, const char *name, ShStyleProp prop, const char *word, GError **error) {
  if (!json_object_has_member(j, name)) return TRUE;
  char *t = od_js_text(j, name);
  Prop p = {.prop = prop};
  GdkRGBA c;
  gboolean none = !t || !*t || !g_ascii_strcasecmp(t, "none") || !g_ascii_strcasecmp(t, "auto") || !g_ascii_strcasecmp(t, "automatic") || !g_ascii_strcasecmp(t, "false");
  if (!none) {
    char *hash = strlen(t) == 6 && strspn(t, "0123456789abcdefABCDEF") == 6 ? g_strconcat("#", t, NULL) : g_strdup(t);
    gboolean ok = gdk_rgba_parse(&c, hash);
    g_free(hash);
    if (!ok) {
      g_set_error(error, OD_AI_ERROR, 0, "%s: \"%s\" is not a colour, write \"#RRGGBB\" or \"none\"", name, t);
      g_free(t);
      return FALSE;
    }
    p.val.uval = SH_RGB(((guint32)lround(c.red * 255) << 16) | ((guint32)lround(c.green * 255) << 8) | (guint32)lround(c.blue * 255));
  }
  char *d = none ? g_strdup_printf("%s: %s", word, _("нет")) : g_strdup_printf("%s #%06X", word, p.val.uval & 0xFFFFFF);
  say(o, d);
  g_free(d); g_free(t);
  g_array_append_val(o->props, p);
  return TRUE;
}

static gboolean take_format(Op *o, JsonObject *j, GError **error) {
  static const struct { const char *name; ShStyleProp prop; const char *on, *off; } flags[] = {
    {"bold", SH_SET_BOLD, N_("жирный"), N_("не жирный")}, {"italic", SH_SET_ITALIC, N_("курсив"), N_("без курсива")},
    {"underline", SH_SET_UNDERLINE, N_("подчёркнутый"), N_("без подчёркивания")}, {"strike", SH_SET_STRIKE, N_("зачёркнутый"), N_("без зачёркивания")},
    {"wrap", SH_SET_WRAP, N_("перенос по словам"), N_("без переноса")}};
  o->props = g_array_new(FALSE, TRUE, sizeof(Prop));
  for (guint i = 0; i < G_N_ELEMENTS(flags); i++) {
    if (!json_object_has_member(j, flags[i].name)) continue;
    Prop p = {.prop = flags[i].prop, .val = {.ival = od_js_bool(j, flags[i].name, FALSE)}};
    g_array_append_val(o->props, p);
    say(o, p.val.ival ? _(flags[i].on) : _(flags[i].off));
  }
  if (json_object_has_member(j, "size")) {
    double v = od_js_num(j, "size", 0);
    if (v < 4 || v > 200) FAIL("size must be between 4 and 200 points");
    Prop p = {.prop = SH_SET_SIZE, .val = {.dval = v}};
    g_array_append_val(o->props, p);
    char *t = g_strdup_printf(_("размер %g"), v);
    say(o, t);
    g_free(t);
  }
  if (!color(o, j, "color", SH_SET_COLOR, _("цвет текста"), error) || !color(o, j, "fill", SH_SET_FILL, _("заливка"), error)) return FALSE;
  char *t = od_js_text(j, "align");
  if (t) {
    static const struct { const char *name; int ha; const char *word; } al[] = {
      {"left", SH_HA_LEFT, N_("по левому краю")}, {"center", SH_HA_CENTER, N_("по центру")}, {"centre", SH_HA_CENTER, N_("по центру")},
      {"right", SH_HA_RIGHT, N_("по правому краю")}, {"justify", SH_HA_JUSTIFY, N_("по ширине")}, {"general", SH_HA_GENERAL, N_("обычное выравнивание")}};
    int k = -1;
    for (guint i = 0; i < G_N_ELEMENTS(al); i++) if (!g_ascii_strcasecmp(t, al[i].name)) k = i;
    g_free(t);
    if (k < 0) FAIL("align must be left, center, right, justify or general");
    Prop p = {.prop = SH_SET_HALIGN, .val = {.ival = al[k].ha}};
    g_array_append_val(o->props, p);
    say(o, _(al[k].word));
  }
  if ((t = od_js_text(j, "number_format"))) {
    static const struct { const char *name, *code; } nf[] = {
      {"general", NULL}, {"auto", NULL}, {"integer", "0"}, {"number", "#,##0.00"}, {"percent", "0.00%"}, {"currency", ""}, {"date", "14"},
      {"datetime", "yyyy\\-mm\\-dd hh:mm"}, {"time", "hh:mm"}, {"text", "@"}};
    Prop p = {.prop = SH_SET_NUMFMT};
    guint i = 0;
    while (i < G_N_ELEMENTS(nf) && g_ascii_strcasecmp(t, nf[i].name)) i++;
    const char *code = t;
    if (i < G_N_ELEMENTS(nf)) {
      code = nf[i].code;
      if (!g_strcmp0(code, "")) code = sh_currency_code();
      else if (!g_strcmp0(code, "14")) code = sh_builtin_numfmt(14);
    } else if (!g_utf8_validate(t, -1, NULL) || strlen(t) > 250 || !strpbrk(t, "0#?@yYmMdDhHsS")) {
      g_set_error(error, OD_AI_ERROR, 0, "number_format \"%.40s\" is not known; write general, integer, number, percent, currency, date, datetime, time, text or an Excel code such as \"#,##0.00\"", t);
      g_free(t);
      return FALSE;
    }
    o->numfmt = g_strdup(code);
    p.val.sval = o->numfmt;
    g_array_append_val(o->props, p);
    char *d = g_strdup_printf(_("формат %s"), code ? code : _("обычный"));
    say(o, d);
    g_free(d); g_free(t);
  }
  if ((t = od_js_text(j, "width"))) {
    o->width = !g_ascii_strcasecmp(t, "auto") ? -1 : od_js_num(j, "width", 0);
    g_free(t);
    if (o->width != -1 && !(o->width >= 1 && o->width <= 255)) FAIL("width must be \"auto\" or 1 to 255 characters");
    char *d = o->width < 0 ? g_strdup(_("ширина по содержимому")) : g_strdup_printf(_("ширина %g"), o->width);
    say(o, d);
    g_free(d);
  }
  if ((t = od_js_text(j, "valign")) || (t = od_js_text(j, "vertical_align"))) {
    static const struct { const char *name; int va; const char *word; } va[] = {
      {"top", SH_VA_TOP, N_("по верхнему краю")}, {"middle", SH_VA_CENTER, N_("по середине")}, {"center", SH_VA_CENTER, N_("по середине")},
      {"centre", SH_VA_CENTER, N_("по середине")}, {"bottom", SH_VA_BOTTOM, N_("по нижнему краю")}};
    int k = -1;
    for (guint i = 0; i < G_N_ELEMENTS(va); i++) if (!g_ascii_strcasecmp(t, va[i].name)) k = i;
    g_free(t);
    if (k < 0) FAIL("valign must be top, middle or bottom");
    Prop p = {.prop = SH_SET_VALIGN, .val = {.ival = va[k].va}};
    g_array_append_val(o->props, p);
    say(o, _(va[k].word));
  }
  if ((t = od_js_text(j, "rotation"))) {
    Prop p = {.prop = SH_SET_ROTATION};
    if (!g_ascii_strcasecmp(t, "vertical") || !g_ascii_strcasecmp(t, "stacked")) p.val.ival = 255;
    else {
      double d = od_js_num(j, "rotation", 0);
      if (!(d >= -90 && d <= 90)) { g_free(t); FAIL("rotation must be -90 to 90 degrees or \"vertical\""); }
      int v = (int)lround(d);
      p.val.ival = v >= 0 ? v : 90 - v;
    }
    g_free(t);
    g_array_append_val(o->props, p);
    char *d = p.val.ival == 255 ? g_strdup(_("текст вертикально")) : g_strdup_printf(_("поворот %d°"), p.val.ival <= 90 ? p.val.ival : 90 - p.val.ival);
    say(o, d);
    g_free(d);
  }
  if ((t = od_js_text(j, "height")) || (t = od_js_text(j, "row_height"))) {
    gboolean auto_ = !g_ascii_strcasecmp(t, "auto");
    o->height = auto_ ? -1 : od_js_num(j, json_object_has_member(j, "height") ? "height" : "row_height", 0);
    g_free(t);
    if (!auto_ && !(o->height >= 2 && o->height <= 409)) FAIL("height must be \"auto\" or 2 to 409 points");
    char *d = o->height < 0 ? g_strdup(_("высота строк по содержимому")) : g_strdup_printf(_("высота строк %g"), o->height);
    say(o, d);
    g_free(d);
  }
  if (!o->props->len && !o->width && !o->height) FAIL("nothing to format: give bold, fill, number_format, align, valign, rotation, width, height …");
  return TRUE;
}

static gboolean color_of(JsonObject *j, const char *name, guint32 *out, GError **error) {
  char *t = od_js_text(j, name);
  *out = 0;
  if (!t || !*t || !g_ascii_strcasecmp(t, "none") || !g_ascii_strcasecmp(t, "auto") || !g_ascii_strcasecmp(t, "automatic")) { g_free(t); return TRUE; }
  char *hash = strlen(t) == 6 && strspn(t, "0123456789abcdefABCDEF") == 6 ? g_strconcat("#", t, NULL) : g_strdup(t);
  GdkRGBA c;
  gboolean ok = gdk_rgba_parse(&c, hash);
  g_free(hash);
  if (!ok) { g_set_error(error, OD_AI_ERROR, 0, "%s: \"%s\" is not a colour, write \"#RRGGBB\" or \"none\"", name, t); g_free(t); return FALSE; }
  g_free(t);
  *out = SH_RGB(((guint32)lround(c.red * 255) << 16) | ((guint32)lround(c.green * 255) << 8) | (guint32)lround(c.blue * 255));
  return TRUE;
}

static gboolean take_borders(Op *o, JsonObject *j, GError **error) {
  static const struct { const char *name; int where; const char *word; } wh[] = {
    {"all", SH_BORDER_ALL, N_("все границы")}, {"outer", SH_BORDER_OUTER, N_("внешние границы")}, {"outside", SH_BORDER_OUTER, N_("внешние границы")},
    {"inner", SH_BORDER_INNER, N_("внутренние границы")}, {"inside", SH_BORDER_INNER, N_("внутренние границы")},
    {"horizontal", SH_BORDER_HORIZONTAL, N_("горизонтальные границы")}, {"vertical", SH_BORDER_VERTICAL, N_("вертикальные границы")},
    {"left", SH_BORDER_LEFT, N_("граница слева")}, {"top", SH_BORDER_TOP, N_("граница сверху")}, {"right", SH_BORDER_RIGHT, N_("граница справа")},
    {"bottom", SH_BORDER_BOTTOM, N_("граница снизу")}, {"none", SH_BORDER_CLEAR, N_("без границ")}, {"clear", SH_BORDER_CLEAR, N_("без границ")}};
  static const struct { const char *name; int line; } ln[] = {
    {"thin", SH_B_THIN}, {"medium", SH_B_MEDIUM}, {"thick", SH_B_THICK}, {"dashed", SH_B_DASHED}, {"dotted", SH_B_DOTTED}, {"double", SH_B_DOUBLE}, {"hair", SH_B_HAIR}};
  char *t = od_js_text(j, "where");
  int k = -1;
  for (guint i = 0; t && i < G_N_ELEMENTS(wh); i++) if (!g_ascii_strcasecmp(t, wh[i].name)) k = i;
  g_free(t);
  if (k < 0) FAIL("where must be all, outer, inner, horizontal, vertical, left, top, right, bottom or none");
  o->where = wh[k].where;
  say(o, _(wh[k].word));
  o->line = SH_B_THIN;
  if ((t = od_js_text(j, "style"))) {
    int l = -1;
    for (guint i = 0; i < G_N_ELEMENTS(ln); i++) if (!g_ascii_strcasecmp(t, ln[i].name)) l = i;
    g_free(t);
    if (l < 0) FAIL("style must be thin, medium, thick, dashed, dotted or double");
    o->line = ln[l].line;
  }
  return color_of(j, "color", &o->color, error);
}

static gboolean take_titles(JsonObject *j, const char *name, gboolean rows, int out[2], GError **error) {
  out[0] = out[1] = -1;
  JsonNode *n = json_object_get_member(j, name);
  if (!n || JSON_NODE_HOLDS_NULL(n)) return TRUE;
  if (JSON_NODE_HOLDS_VALUE(n) && json_node_get_value_type(n) != G_TYPE_STRING) {
    gint64 v = json_node_get_int(n);
    if (json_node_get_value_type(n) == G_TYPE_BOOLEAN) v = json_node_get_boolean(n);
    if (v < 0 || v > 100) FAIL("%s: a count of the first %s from 0 to 100, or a range like %s", name, rows ? "rows" : "columns", rows ? "\"1:2\"" : "\"A:B\"");
    if (v > 0) { out[0] = 0; out[1] = (int)v - 1; }
    return TRUE;
  }
  char *t = od_js_text(j, name);
  g_strstrip(t);
  gboolean ok = TRUE;
  if (!*t || !strcmp(t, "0") || !g_ascii_strcasecmp(t, "none")) { g_free(t); return TRUE; }
  char *colon = strchr(t, ':'), *a = t, *z = colon ? colon + 1 : t;
  if (colon) *colon = 0;
  if (rows) {
    char *e1, *e2;
    long p = strtol(a, &e1, 10), q = strtol(z, &e2, 10);
    ok = e1 != a && !*e1 && e2 != z && !*e2 && p >= 1 && q >= p && q <= 1000;
    if (ok) { out[0] = p - 1; out[1] = q - 1; }
  } else {
    ShRange r1, r2;
    char *x = g_strconcat(a, "1", NULL), *y = g_strconcat(z, "1", NULL);
    ok = sh_parse_range(x, &r1) && sh_parse_range(y, &r2) && r2.c1 >= r1.c1 && r2.c1 - r1.c1 < 100;
    if (ok) { out[0] = r1.c1; out[1] = r2.c1; }
    g_free(x); g_free(y);
  }
  g_free(t);
  if (!ok) FAIL("%s: write %s", name, rows ? "\"1\" or \"1:2\" (rows), or 0 for none" : "\"A\" or \"A:B\" (columns), or 0 for none");
  return TRUE;
}

static gboolean take_page(Sheet *s, Op *o, JsonObject *j, GError **error) {
  ShSheet *sh = o->at.sh;
  ShPaper *p = &o->paper;
  *p = sh->paper;
  p->breaks[0] = p->breaks[1] = NULL;
  if (!p->orient) p->orient = SH_ORIENT_PORTRAIT;
  if (!p->has_margins) { sh_paper_margins(0, p->margin); p->has_margins = TRUE; }
  if (p->scale <= 0) p->scale = 1;
  gboolean any = FALSE;
  char *t;
  if ((t = od_js_text(j, "orientation"))) {
    any = TRUE;
    gboolean land = !g_ascii_strcasecmp(t, "landscape") || !g_ascii_strcasecmp(t, "horizontal"), port = !g_ascii_strcasecmp(t, "portrait") || !g_ascii_strcasecmp(t, "vertical");
    g_free(t);
    if (!land && !port) FAIL("orientation must be portrait or landscape");
    p->orient = land ? SH_ORIENT_LANDSCAPE : SH_ORIENT_PORTRAIT;
  }
  if ((t = od_js_text(j, "paper")) || (t = od_js_text(j, "paper_size"))) {
    any = TRUE;
    static const int sizes[] = {SH_PAPER_A4, SH_PAPER_A3, SH_PAPER_A5, SH_PAPER_B5, SH_PAPER_LETTER, SH_PAPER_LEGAL, SH_PAPER_TABLOID, SH_PAPER_EXECUTIVE};
    int k = -1;
    for (guint i = 0; i < G_N_ELEMENTS(sizes); i++) if (!g_ascii_strcasecmp(t, sh_paper_name(sizes[i]))) k = sizes[i];
    g_free(t);
    if (k < 0) FAIL("paper must be A4, A3, A5, B5, Letter, Legal, Tabloid or Executive");
    p->size = k;
  }
  JsonNode *m = json_object_get_member(j, "margins");
  if (m && JSON_NODE_HOLDS_OBJECT(m)) {
    any = TRUE;
    JsonObject *mo = json_node_get_object(m);
    static const char *const side[] = {"left", "right", "top", "bottom"};
    for (int i = 0; i < 4; i++) {
      if (!json_object_has_member(mo, side[i])) continue;
      double cm = od_js_num(mo, side[i], -1);
      if (!(cm >= 0 && cm <= 10)) FAIL("margins: %s must be 0 to 10 cm", side[i]);
      p->margin[i] = round(cm / 2.54 * 1000) / 1000;
    }
  } else if (m) {
    any = TRUE;
    t = od_js_text(j, "margins");
    int k = !t ? -1 : !g_ascii_strcasecmp(t, "normal") ? 0 : !g_ascii_strcasecmp(t, "narrow") ? 1 : !g_ascii_strcasecmp(t, "wide") ? 2 : -1;
    g_free(t);
    if (k < 0) FAIL("margins must be normal, narrow, wide or {\"top\":2,\"bottom\":2,\"left\":1.5,\"right\":1.5} in cm");
    sh_paper_margins(k, p->margin);
  }
  if ((t = od_js_text(j, "fit"))) {
    any = TRUE;
    int k = !g_ascii_strcasecmp(t, "width") ? 1 : !g_ascii_strcasecmp(t, "height") ? 2 : !g_ascii_strcasecmp(t, "page") ? 3 : !g_ascii_strcasecmp(t, "none") || !g_ascii_strcasecmp(t, "false") ? 0 : -1;
    g_free(t);
    if (k < 0) FAIL("fit must be width, height, page or none");
    p->fit = k > 0; p->fit_w = k == 1 || k == 3; p->fit_h = k == 2 || k == 3;
    if (!k) p->scale = 1;
  }
  if (json_object_has_member(j, "scale")) {
    any = TRUE;
    double v = od_js_num(j, "scale", 0);
    if (!(v >= 10 && v <= 400)) FAIL("scale must be 10 to 400 (percent)");
    p->scale = v / 100;
    p->fit = FALSE;
  }
  if (json_object_has_member(j, "gridlines")) { any = TRUE; p->grid = od_js_bool(j, "gridlines", FALSE); }
  if (json_object_has_member(j, "center")) { any = TRUE; p->hcenter = od_js_bool(j, "center", FALSE); }
  o->titles[0] = o->titles[1] = o->titles[2] = o->titles[3] = -1;
  if (json_object_has_member(j, "repeat_rows") || json_object_has_member(j, "repeat_cols")) {
    any = TRUE;
    o->set_titles = TRUE;
    int tr[2], tc[2];
    sh_print_titles(s->book, sh, tr, tc);
    if (json_object_has_member(j, "repeat_rows") && !take_titles(j, "repeat_rows", TRUE, tr, error)) return FALSE;
    if (json_object_has_member(j, "repeat_cols") && !take_titles(j, "repeat_cols", FALSE, tc, error)) return FALSE;
    o->titles[0] = tr[0]; o->titles[1] = tr[1]; o->titles[2] = tc[0]; o->titles[3] = tc[1];
  }
  if (!any) FAIL("page_setup needs orientation, paper, margins, fit, scale, gridlines, center, repeat_rows or repeat_cols");
  return TRUE;
}

static void trim_to_data(Sheet *s, Op *o, gboolean skip_header) {
  Region g;
  sh_ai_region(s->book, o->at.sh, &g);
  if (g.r1 < 0) return;
  ShRange *r = &o->at.r;
  if (o->at.kind != AT_CELLS) {
    if (o->at.kind != AT_ROWS) { r->r1 = skip_header ? g.first : g.r1; r->r2 = skip_header ? g.last : g.r2; }
    if (o->at.kind != AT_COLS || skip_header) { r->c1 = g.c1; r->c2 = g.c2; }
    o->at.kind = AT_CELLS;
  } else if (skip_header) {
    if (r->c1 == r->c2) { r->c1 = g.c1; r->c2 = g.c2; }
    if (g.header >= r->r1 && g.header < r->r2) r->r1 = g.first;
    if (g.total >= 0 && r->r2 >= g.total && r->r1 < g.total) r->r2 = g.last;
    r->r2 = MIN(r->r2, g.r2);
  }
}

static gboolean take_key(Sheet *s, Op *o, const char *text, gboolean desc, GError **error) {
  char *t = g_strstrip(g_strdup(text));
  gsize n = strlen(t);
  Key k = {-1, desc};
  if (n > 5 && !g_ascii_strcasecmp(t + n - 5, " desc")) { k.desc = TRUE; t[n - 5] = 0; }
  else if (n > 4 && !g_ascii_strcasecmp(t + n - 4, " asc")) { k.desc = FALSE; t[n - 4] = 0; }
  g_strstrip(t);
  Region g;
  sh_ai_region(s->book, o->at.sh, &g);
  char *want = g_utf8_casefold(t, -1);
  for (int c = o->at.r.c1; g.header >= 0 && c <= o->at.r.c2 && k.col < 0; c++) {
    const ShCell *cell = sh_cell(o->at.sh, g.header, c);
    char *v = sh_ai_value(s->book, cell), *f = g_utf8_casefold(v, -1);
    if (*f && !strcmp(f, want)) k.col = c;
    g_free(v); g_free(f);
  }
  if (k.col < 0) {
    At a;
    if (sh_ai_parse_at(s, t, NULL, &a, NULL) && a.kind != AT_ROWS && a.kind != AT_SHEET) k.col = a.r.c1;
  }
  gboolean ok = k.col >= o->at.r.c1 && k.col <= o->at.r.c2;
  if (!ok) {
    GString *l = g_string_new(NULL);
    for (int c = o->at.r.c1; c <= MIN(o->at.r.c2, o->at.r.c1 + 25); c++) {
      char nm[8];
      sh_col_name(c, nm);
      char *v = g.header >= 0 ? sh_ai_value(s->book, sh_cell(o->at.sh, g.header, c)) : g_strdup("");
      g_string_append_printf(l, "%s%s%s%s", l->len ? ", " : "", nm, *v ? " " : "", v);
      g_free(v);
    }
    g_set_error(error, OD_AI_ERROR, 0, "no column \"%s\" to sort by; columns: %s", t, l->str);
    g_string_free(l, TRUE);
  } else {
    g_array_append_val(o->keys, k);
    char nm[8];
    sh_col_name(k.col, nm);
    char *d = g_strdup_printf("%s %s", nm, k.desc ? "↓" : "↑");
    say(o, d);
    g_free(d);
  }
  g_free(t); g_free(want);
  return ok;
}

static gboolean take_op(Batch *b, Op *o, JsonObject *j, GError **error) {
  static const struct { const char *name; OpKind kind; gboolean rows; } kinds[] = {
    {"set", OP_SET, 0}, {"write", OP_SET, 0}, {"fill", OP_FILL, 0}, {"format", OP_FORMAT, 0}, {"insert_rows", OP_INSERT, 1}, {"insert_row", OP_INSERT, 1},
    {"insert_cols", OP_INSERT, 0}, {"insert_columns", OP_INSERT, 0}, {"insert_column", OP_INSERT, 0}, {"insert_col", OP_INSERT, 0},
    {"delete_rows", OP_DELETE, 1}, {"delete_row", OP_DELETE, 1}, {"delete_cols", OP_DELETE, 0}, {"delete_columns", OP_DELETE, 0}, {"delete_column", OP_DELETE, 0},
    {"delete_col", OP_DELETE, 0}, {"sort", OP_SORT, 0}, {"clear", OP_CLEAR, 0}, {"add_sheet", OP_ADD, 0}, {"rename_sheet", OP_RENAME, 0},
    {"borders", OP_BORDERS, 0}, {"border", OP_BORDERS, 0}, {"merge", OP_MERGE, 0}, {"merge_cells", OP_MERGE, 0}, {"unmerge", OP_UNMERGE, 0},
    {"hide_rows", OP_HIDE, 1}, {"hide_row", OP_HIDE, 1}, {"hide_cols", OP_HIDE, 0}, {"hide_columns", OP_HIDE, 0}, {"hide_col", OP_HIDE, 0},
    {"show_rows", OP_SHOW, 1}, {"show_row", OP_SHOW, 1}, {"unhide_rows", OP_SHOW, 1}, {"show_cols", OP_SHOW, 0}, {"show_columns", OP_SHOW, 0},
    {"show_col", OP_SHOW, 0}, {"unhide_cols", OP_SHOW, 0}, {"freeze", OP_FREEZE, 0}, {"tab_color", OP_TAB, 0}, {"tab_colour", OP_TAB, 0},
    {"page_setup", OP_PAGE, 0}, {"page", OP_PAGE, 0}, {"print_setup", OP_PAGE, 0}};
  static const char *const at_names[] = {"at", "range", "cell", "cells", "sheet", NULL}, *const name_names[] = {"name", "new_name", "title", NULL};
  Sheet *s = b->s;
  const char *kind = od_js_str(j, "op", "");
  guint k = 0;
  while (k < G_N_ELEMENTS(kinds) && g_ascii_strcasecmp(kind, kinds[k].name)) k++;
  if (k == G_N_ELEMENTS(kinds))
    FAIL("unknown op \"%.40s\"; use set, fill, format, insert_rows, insert_cols, delete_rows, delete_cols, sort, clear, borders, merge, unmerge, "
         "hide_rows, hide_cols, show_rows, show_cols, freeze, page_setup, tab_color, add_sheet or rename_sheet", kind);
  o->kind = kinds[k].kind;
  o->by_row = kinds[k].rows;
  if (o->kind == OP_ADD || o->kind == OP_RENAME) {
    o->name = o->kind == OP_ADD ? first_text(j, (const char *const[]){"name", "title", "at", "sheet", NULL}) : first_text(j, name_names);
    if (o->name) g_strstrip(o->name);
    if (s->book->format == SH_FMT_CSV) FAIL("a CSV file has exactly one sheet without a name; the user has to save it as xlsx first");
  }
  if (o->kind == OP_ADD) {
    if (!o->name || !*o->name) FAIL("add_sheet needs a name");
    for (guint i = 0; i < b->names.added->len; i++) if (text_eq(b->names.added->pdata[i], o->name)) FAIL("the sheet \"%s\" is added twice", o->name);
    if (!sh_sheet_name_ok(s->book, o->name, NULL)) {
      if (sh_book_sheet_index(s->book, o->name) >= 0) FAIL("there already is a sheet \"%s\"", o->name);
      FAIL("\"%.60s\" cannot be a sheet name: 1 to 31 characters, without []:*?/\\", o->name);
    }
    g_ptr_array_add(b->names.added, g_strdup(o->name));
    return TRUE;
  }
  char *at = first_text(j, at_names);
  if (!at) FAIL("\"at\" is missing, for example \"at\":\"Sales!B7\"");
  gboolean ok = sh_ai_parse_at(s, at, &b->names, &o->at, error);
  g_free(at);
  if (!ok) return FALSE;
  gboolean one = o->at.kind == AT_CELLS && o->at.r.r1 == o->at.r.r2 && o->at.r.c1 == o->at.r.c2;
  ShRange *r = &o->at.r;
  if (!o->at.sh && o->kind != OP_SET && o->kind != OP_FORMAT && o->kind != OP_FILL && o->kind != OP_BORDERS) FAIL("that sheet is still empty, only set, fill and format work on it in this batch");
  switch (o->kind) {
  case OP_RENAME:
    if (o->at.kind != AT_SHEET) FAIL("rename_sheet: \"at\" is the present sheet name alone");
    if (!o->name || !*o->name) FAIL("rename_sheet needs the new name in \"name\"");
    if (!sh_sheet_name_ok(s->book, o->name, o->at.sh)) {
      if (sh_book_sheet_index(s->book, o->name) >= 0) FAIL("there already is a sheet \"%s\"", o->name);
      FAIL("\"%.60s\" cannot be a sheet name: 1 to 31 characters, without []:*?/\\", o->name);
    }
    for (guint i = 0; i < b->names.added->len; i++) if (text_eq(b->names.added->pdata[i], o->name)) FAIL("the sheet \"%s\" is added by the same batch", o->name);
    for (guint i = 0; i + 1 < b->names.renamed->len; i += 2)
      if (b->names.renamed->pdata[i] == o->at.sh || text_eq(b->names.renamed->pdata[i + 1], o->name)) FAIL("two renames get in each other's way");
    g_ptr_array_add(b->names.renamed, o->at.sh);
    g_ptr_array_add(b->names.renamed, g_strdup(o->name));
    return TRUE;
  case OP_SET: {
    JsonNode *v = json_object_get_member(j, "values");
    if (!v) v = json_object_get_member(j, "value");
    if (!v) v = json_object_get_member(j, "formula");
    if (!v) FAIL("set needs \"value\" for one cell or \"values\" for a block");
    if (o->at.kind != AT_CELLS) FAIL("set needs cells, for example the top left one: \"at\":\"Sales!B7\"");
    gboolean column = r->c1 == r->c2 && r->r1 != r->r2;
    if (!take_values(o, v, column, error)) return FALSE;
    if (one) { r->r2 = r->r1 + o->rows - 1; r->c2 = r->c1 + o->cols - 1; }
    else if (o->rows == 1 && o->cols == 1) o->same = TRUE;
    else if (o->rows != r->r2 - r->r1 + 1 || o->cols != r->c2 - r->c1 + 1) {
      FAIL("values is %d rows by %d columns, but the range is %d by %d; give only the top left cell in \"at\" or make them match", o->rows, o->cols, r->r2 - r->r1 + 1, r->c2 - r->c1 + 1);
    }
    if (r->r2 >= SH_MAX_ROWS || r->c2 >= SH_MAX_COLS) FAIL("the values reach over the edge of the sheet");
    if ((double)(r->r2 - r->r1 + 1) * (r->c2 - r->c1 + 1) > MAX_CELLS) FAIL("too many cells in one operation, at most %d", MAX_CELLS);
    return TRUE;
  }
  case OP_FILL: {
    char *d = od_js_text(j, "direction");
    o->by_row = d ? g_ascii_strcasecmp(d, "right") != 0 : r->r1 != r->r2;
    g_free(d);
    o->series = od_js_bool(j, "series", FALSE);
    if (o->at.kind != AT_CELLS) FAIL("fill needs a range of cells such as \"Sales!E2:E40\"");
    if (o->by_row ? r->r1 == r->r2 : r->c1 == r->c2) FAIL("nothing to fill: the range starts with the cell to copy and goes on to the last one, \"Sales!E2:E40\"");
    if ((double)(r->r2 - r->r1 + 1) * (r->c2 - r->c1 + 1) > MAX_CELLS) FAIL("too many cells in one operation, at most %d", MAX_CELLS);
    return TRUE;
  }
  case OP_FORMAT:
    if (!take_format(o, j, error)) return FALSE;
    if (o->at.sh && o->at.kind != AT_CELLS && o->props->len) {
      AtKind was = o->at.kind;
      ShRange keep = *r;
      trim_to_data(s, o, FALSE);
      o->at.kind = was;
      if (was == AT_COLS) { r->c1 = keep.c1; r->c2 = keep.c2; }
      if (was == AT_ROWS) { r->r1 = keep.r1; r->r2 = keep.r2; }
    }
    if ((double)(r->r2 - r->r1 + 1) * (r->c2 - r->c1 + 1) > 1e6 && o->props->len) FAIL("the range is too large to format");
    if (o->height && r->r2 - r->r1 > 100000) FAIL("height: name at most 100000 rows");
    return TRUE;
  case OP_INSERT: case OP_DELETE: {
    if (o->at.kind == AT_SHEET || (o->by_row ? o->at.kind == AT_COLS : o->at.kind == AT_ROWS))
      FAIL(o->by_row ? "\"at\" must name rows, for example \"Sales!5\" or \"Sales!5:7\"" : "\"at\" must name columns, for example \"Sales!C\" or \"Sales!C:D\"");
    int a = o->by_row ? r->r1 : r->c1, z = o->by_row ? r->r2 : r->c2;
    o->count = z - a + 1;
    if (json_object_has_member(j, "count")) {
      gint64 n = od_js_int(j, "count", 0);
      if (n < 1 || n > 10000) FAIL("count must be 1 to 10000");
      if (o->count > 1 && o->count != n) FAIL("count %d does not match the range in \"at\"", (int)n);
      o->count = (int)n;
    }
    JsonNode *v = json_object_get_member(j, "values");
    if (o->kind == OP_INSERT && v && !JSON_NODE_HOLDS_NULL(v)) {
      if (!take_values(o, v, !o->by_row, error)) return FALSE;
      int n = o->by_row ? o->rows : o->cols;
      if (!json_object_has_member(j, "count")) o->count = MAX(o->count, n);
      if (n > o->count) FAIL("values has %d %s, but count is %d", n, o->by_row ? "rows" : "columns", o->count);
    }
    if (o->count > 10000 && o->kind == OP_INSERT) FAIL("count must be 1 to 10000");
    if (a + o->count > (o->by_row ? SH_MAX_ROWS : SH_MAX_COLS)) FAIL("that reaches over the edge of the sheet");
    if (!sh_edit_whole(o->at.sh, o->by_row, a, o->kind == OP_DELETE ? -o->count : o->count)) FAIL("that would cut a data table in two");
    o->at.kind = o->by_row ? AT_ROWS : AT_COLS;
    *r = o->by_row ? (ShRange){a, 0, a + o->count - 1, SH_MAX_COLS - 1} : (ShRange){0, a, SH_MAX_ROWS - 1, a + o->count - 1};
    return TRUE;
  }
  case OP_SORT: {
    trim_to_data(s, o, !od_js_bool(j, "header", TRUE) && o->at.kind == AT_CELLS ? FALSE : TRUE);
    if (o->at.kind != AT_CELLS || r->r1 >= r->r2) FAIL("there are no rows to sort there");
    o->keys = g_array_new(FALSE, FALSE, sizeof(Key));
    gboolean desc = g_ascii_strncasecmp(od_js_str(j, "order", "asc"), "desc", 4) == 0 || od_js_bool(j, "desc", FALSE);
    JsonArray *by = od_js_arr(j, "by");
    for (guint i = 0; by && i < MIN(json_array_get_length(by), 8u); i++) {
      JsonNode *n = json_array_get_element(by, i);
      char *t = JSON_NODE_HOLDS_VALUE(n) ? cell_input(n) : NULL;
      gboolean good = t && take_key(s, o, t, desc, error);
      if (!t) g_set_error(error, OD_AI_ERROR, 0, "by must be a column letter, a header name or a list of them");
      g_free(t);
      if (!good) return FALSE;
    }
    if (!by) {
      char *t = od_js_text(j, "by");
      if (!t) FAIL("sort needs \"by\", a column letter or header name");
      gboolean good = take_key(s, o, t, desc, error);
      g_free(t);
      if (!good) return FALSE;
    }
    if (!o->keys->len) FAIL("sort needs \"by\", a column letter or header name");
    if (!sh_edit_allowed(o->at.sh, *r)) FAIL("part of an array formula or data table is in the range");
    for (guint i = 0; i < o->at.sh->merges->len; i++) {
      const ShRange *m = &g_array_index(o->at.sh->merges, ShRange, i);
      if (m->r2 < r->r1 || m->r1 > r->r2 || m->c2 < r->c1 || m->c1 > r->c2) continue;
      char *t = sh_ai_at(o->at.sh->name, AT_CELLS, *m);
      g_set_error(error, OD_AI_ERROR, 0, "merged cells %s are in the way, sort a range without them", t);
      g_free(t);
      return FALSE;
    }
    return TRUE;
  }
  case OP_BORDERS:
    if (!take_borders(o, j, error)) return FALSE;
    if (o->at.kind != AT_CELLS) trim_to_data(s, o, FALSE);
    if (o->at.kind != AT_CELLS) FAIL("that sheet is empty, give cells such as \"Sales!A1:E20\"");
    if ((double)(r->r2 - r->r1 + 1) * (r->c2 - r->c1 + 1) > 1e6) FAIL("the range is too large for borders");
    return TRUE;
  case OP_MERGE: case OP_UNMERGE:
    if (o->at.kind != AT_CELLS) FAIL("%s needs cells such as \"Sales!A1:E1\"", o->kind == OP_MERGE ? "merge" : "unmerge");
    if (o->kind == OP_MERGE) {
      if (one) FAIL("merge needs at least two cells, for example \"Sales!A1:E1\"");
      if ((double)(r->r2 - r->r1 + 1) * (r->c2 - r->c1 + 1) > 1e6) FAIL("the range is too large to merge");
      if (!sh_edit_allowed(o->at.sh, *r)) FAIL("part of an array formula or data table is in the range");
      for (guint i = 0; i < o->at.sh->x->tables->len; i++) {
        const ShRange *t = &((const ShTable *)o->at.sh->x->tables->pdata[i])->range;
        if (!(t->r2 < r->r1 || t->r1 > r->r2 || t->c2 < r->c1 || t->c1 > r->c2)) FAIL("cells of a table (list object) cannot be merged");
      }
    }
    return TRUE;
  case OP_HIDE: case OP_SHOW:
    if (o->at.kind == AT_SHEET || (o->by_row ? o->at.kind == AT_COLS : o->at.kind == AT_ROWS))
      FAIL(o->by_row ? "\"at\" must name rows, for example \"Sales!5\" or \"Sales!5:7\"" : "\"at\" must name columns, for example \"Sales!C\" or \"Sales!C:D\"");
    if (o->kind == OP_HIDE && (o->by_row ? r->r1 == 0 && r->r2 >= SH_MAX_ROWS - 1 : r->c1 == 0 && r->c2 >= SH_MAX_COLS - 1)) FAIL("not all of them: something has to stay visible");
    return TRUE;
  case OP_FREEZE: {
    if (o->at.kind != AT_SHEET) FAIL("freeze: \"at\" is the sheet name, the counts go into \"rows\" and \"cols\"");
    o->frz_r = (int)od_js_int(j, "rows", o->at.sh->freeze_rows);
    o->frz_c = (int)od_js_int(j, json_object_has_member(j, "columns") ? "columns" : "cols", o->at.sh->freeze_cols);
    if (o->frz_r < 0 || o->frz_r > 1000 || o->frz_c < 0 || o->frz_c > 200) FAIL("rows must be 0 to 1000 and cols 0 to 200");
    char *d = !o->frz_r && !o->frz_c ? g_strdup(_("ничего не закреплено")) : g_strdup_printf(_("закрепить: строк %d, столбцов %d"), o->frz_r, o->frz_c);
    say(o, d);
    g_free(d);
    return TRUE;
  }
  case OP_TAB:
    if (o->at.kind != AT_SHEET) FAIL("tab_color: \"at\" is the sheet name");
    if (!color_of(j, "color", &o->color, error)) return FALSE;
    return TRUE;
  case OP_PAGE:
    if (o->at.kind != AT_SHEET) FAIL("page_setup: \"at\" is the sheet name");
    return take_page(s, o, j, error);
  case OP_CLEAR: {
    char *w = od_js_text(j, "what");
    o->clear = !w || !g_ascii_strncasecmp(w, "value", 5) || !g_ascii_strncasecmp(w, "content", 7) ? 1 : !g_ascii_strncasecmp(w, "format", 6) ? 2 : !g_ascii_strcasecmp(w, "all") ? 3 : 0;
    g_free(w);
    if (!o->clear) FAIL("what must be values, format or all");
    int ur, uc;
    sh_sheet_used(o->at.sh, &ur, &uc);
    r->r2 = MAX(r->r1, MIN(r->r2, ur - 1));
    r->c2 = MAX(r->c1, MIN(r->c2, uc - 1));
    o->at.kind = AT_CELLS;
    if (!sh_edit_allowed(o->at.sh, *r)) FAIL("only a part of an array formula or data table is in the range");
    return TRUE;
  }
  default: return TRUE;
  }
}

static gboolean touches(const Op *a, const Op *ins) {
  int x = ins->by_row ? a->at.r.r1 : a->at.r.c1, y = ins->by_row ? a->at.r.r2 : a->at.r.c2;
  int p = ins->by_row ? ins->at.r.r1 : ins->at.r.c1, q = ins->by_row ? ins->at.r.r2 : ins->at.r.c2;
  return x >= p && y <= q;
}

static gboolean batch_parse(Batch *b, Sheet *s, JsonArray *ops, GError **error) {
  *b = (Batch){s, g_ptr_array_new_with_free_func(op_free), {g_ptr_array_new_with_free_func(g_free), g_ptr_array_new()}};
  guint n = ops ? json_array_get_length(ops) : 0;
  if (!n) FAIL("no operations");
  if (n > 500) FAIL("too many operations, at most 500 in one batch");
  double cells = 0;
  for (int pass = 0; pass < 2; pass++)
    for (guint i = 0; i < n; i++) {
      JsonObject *j = od_js_at(ops, i);
      GError *e = NULL;
      const char *kind = od_js_str(j, "op", "");
      gboolean naming = !g_ascii_strcasecmp(kind, "add_sheet") || !g_ascii_strcasecmp(kind, "rename_sheet");
      if (j && naming != !pass) continue;
      Op *o = g_new0(Op, 1);
      o->no = i + 1;
      g_ptr_array_add(b->ops, o);
      if (!j) g_set_error(&e, OD_AI_ERROR, 0, "not an object; an operation looks like {\"op\":\"set\",\"at\":\"Sales!B7\",\"value\":5}");
      else take_op(b, o, j, &e);
      if (e) { g_set_error(error, OD_AI_ERROR, 0, "op %u: %s", i + 1, e->message); g_error_free(e); return FALSE; }
      if (o->kind == OP_SET || o->kind == OP_FILL) cells += (double)(o->at.r.r2 - o->at.r.r1 + 1) * (o->at.r.c2 - o->at.r.c1 + 1);
    }
  if (cells > 3 * MAX_CELLS) FAIL("too many cells in one batch, at most %d", 3 * MAX_CELLS);
  for (guint i = 0; i < b->ops->len; i++) {
    const Op *p = b->ops->pdata[i];
    if (p->kind != OP_INSERT && p->kind != OP_DELETE) continue;
    for (guint k = 0; k < b->ops->len; k++) {
      const Op *q = b->ops->pdata[k];
      if (k == i || q->at.sh != p->at.sh) continue;
      const char *rows = p->by_row ? "rows" : "columns";
      if (p->kind == OP_INSERT && !p->v && (q->kind == OP_SET || q->kind == OP_FILL) && touches(q, p))
        FAIL("op %d writes to %s that op %d pushes away, not to the new ones. To fill the new %s give op %d \"values\", or write to them in a second batch", q->no, rows, p->no, rows, p->no);
      if (q->by_row != p->by_row || p->kind != OP_DELETE) continue;
      if (q->kind == OP_DELETE ? k > i && !(q->at.r.r2 < p->at.r.r1 || q->at.r.r1 > p->at.r.r2 || q->at.r.c2 < p->at.r.c1 || q->at.r.c1 > p->at.r.c2)
                               : q->kind == OP_INSERT && (p->by_row ? q->at.r.r1 > p->at.r.r1 && q->at.r.r1 <= p->at.r.r2 : q->at.r.c1 > p->at.r.c1 && q->at.r.c1 <= p->at.r.c2))
        FAIL("op %d and op %d change the same %s", p->no, q->no, rows);
    }
  }
  return TRUE;
}

typedef struct { ShSheet *sh; int r, c; int at_r, at_c; char *before; } Seen;
typedef struct { ShSheet *sh; ShRange r; const Op *op; AtKind kind; } Mark;
typedef struct {
  Batch *b;
  ShHistory *h;
  GArray *marks;
  GArray *seen;
  GHashTable *seen_ix;
  int more;
  gboolean stale;
} Run;

static char *shown(ShBook *b, ShSheet *sh, int r, int c, gboolean result) {
  const ShCell *cell = sh_cell(sh, r, c);
  if (!cell) return g_strdup("");
  const char *f = cell->flags & SH_CELL_FORMULA ? sh_formula(sh, r, c) : NULL;
  char *d = cell->type == SH_EMPTY ? g_strdup("") : sh_cell_display(b, cell, NULL);
  if (!f) return d;
  char *in = sh_formula_to_input(f), *t = result && *d ? g_strdup_printf("=%s → %s", in, d) : g_strdup_printf("=%s", in);
  g_free(in); g_free(d);
  return t;
}

static void note(Run *x, ShSheet *sh, int r, int c) {
  if (!x->seen) return;
  char key[64];
  g_snprintf(key, sizeof key, "%p:%d:%d", (void *)sh, r, c);
  if (g_hash_table_contains(x->seen_ix, key)) return;
  if (x->seen->len >= MAX_CHANGES - 20) { x->more++; return; }
  g_hash_table_add(x->seen_ix, g_strdup(key));
  Seen n = {sh, r, c, r, c, shown(x->b->s->book, sh, r, c, TRUE)};
  g_array_append_val(x->seen, n);
}

static void mark(Run *x, const Op *o, AtKind kind, ShRange r) {
  Mark m = {o->at.sh, r, o, kind};
  g_array_append_val(x->marks, m);
}

static void fresh(Run *x) { if (x->stale) { sh_recalc(x->b->s->book); x->stale = FALSE; } }

static gboolean put(Run *x, const Op *o, int r, int c, const char *text, GError **error) {
  Sheet *s = x->b->s;
  ShSheet *sh = o->at.sh;
  const ShRange *m = sh_merge_at(sh, r, c);
  if (m && (m->r1 != r || m->c1 != c)) {
    if (!*text) return TRUE;
    char *a = sh_ref_name(r, c), *b = sh_ref_name(m->r1, m->c1);
    g_set_error(error, OD_AI_ERROR, 0, "%s lies inside a merged cell, write to %s", a, b);
    g_free(a); g_free(b);
    return FALSE;
  }
  if (*text == '=' && text[1]) {
    char *f = sh_formula_from_neutral(text + 1);
    for (guint i = 0; i + 1 < x->b->names.renamed->len; i += 2) {
      char *n = sh_formula_rename(f, x->b->names.renamed->pdata[i + 1], ((ShSheet *)x->b->names.renamed->pdata[i])->name);
      g_free(f);
      f = n;
    }
    char *q = sh_formula_qualify(sh, r, c, f), *bad = sh_formula_problem(s->book, sh, r, c, q);
    g_free(f);
    if (bad) {
      char *a = sh_ref_name(r, c);
      g_set_error(error, OD_AI_ERROR, 0, "%s: %s in %.200s", a, bad, text);
      g_free(a); g_free(bad); g_free(q);
      return FALSE;
    }
    char *in = g_strconcat("=", q, NULL);
    sh_edit_neutral(x->h, sh, r, c, in);
    g_free(in); g_free(q);
  } else sh_edit_neutral(x->h, sh, r, c, text);
  x->stale = TRUE;
  return TRUE;
}

static gboolean do_set(Run *x, const Op *o, ShRange r, GError **error) {
  ShSheet *sh = o->at.sh;
  if (!sh_edit_allowed(sh, r)) FAIL("a part of an array formula or data table is in the range; change it as a whole");
  sh_edit_drop_tables(x->h, sh, r);
  char *base = o->same && o->v[0] && *o->v[0] == '=' && o->v[0][1] ? sh_formula_from_neutral(o->v[0] + 1) : NULL;
  gboolean ok = TRUE;
  for (int i = r.r1; i <= r.r2 && ok; i++)
    for (int c = r.c1; c <= r.c2 && ok; c++) {
      const char *t = o->same ? o->v[0] : i - r.r1 < o->rows && c - r.c1 < o->cols ? o->v[(i - r.r1) * o->cols + c - r.c1] : NULL;
      if (!t) continue;
      if (o->kind == OP_SET) note(x, sh, i, c);
      if (base) {
        char *f = sh_formula_offset(base, i - r.r1, c - r.c1), *in = g_strconcat("=", f, NULL);
        ok = put(x, o, i, c, in, error);
        g_free(f); g_free(in);
      } else ok = put(x, o, i, c, t, error);
    }
  g_free(base);
  return ok;
}

static gboolean do_fill(Run *x, const Op *o, GError **error) {
  ShRange src = o->at.r, dst = src;
  ShSheet *sh = o->at.sh;
  if (o->by_row) { src.r2 = src.r1; dst.r1++; } else { src.c2 = src.c1; dst.c1++; }
  if (!sh_edit_allowed(sh, dst)) FAIL("a part of an array formula or data table is in the range");
  gboolean any = FALSE;
  for (int i = src.r1; i <= src.r2; i++) for (int c = src.c1; c <= src.c2; c++) { const ShCell *k = sh_cell(sh, i, c); any |= k && (k->type != SH_EMPTY || (k->flags & SH_CELL_FORMULA)); }
  if (!any) FAIL("the first %s of the range is empty, there is nothing to copy", o->by_row ? "row" : "column");
  for (int i = dst.r1; i <= dst.r2; i++) for (int c = dst.c1; c <= dst.c2; c++) note(x, sh, i, c);
  sh_edit_fill(x->h, sh, src, dst, o->series ? SH_FILL_SERIES : SH_FILL_COPY);
  x->stale = TRUE;
  return TRUE;
}

static float text_width(Sheet *s, ShSheet *sh, int c, int r1, int r2) {
  double best = 0;
  for (int r = r1; r <= MIN(r2, (int)sh->rows->len - 1); r++) {
    const ShCell *cell = sh_cell(sh, r, c);
    if (!cell || cell->type == SH_EMPTY || sh_merge_at(sh, r, c)) continue;
    char *t = sh_cell_display(s->book, cell, NULL);
    const ShStyle *st = sh_book_get_style(s->book, cell->style);
    double w = 0, line = 0;
    for (const char *p = t; *p; p = g_utf8_next_char(p)) {
      gunichar u = g_utf8_get_char(p);
      if (u == '\n') { w = MAX(w, line); line = 0; continue; }
      line += g_unichar_iswide(u) ? 14 : g_unichar_isupper(u) || strchr("%@mwMW", u < 128 ? (int)u : ' ') ? 8.6 : 7.1;
    }
    w = MAX(w, line) * (st->size > 0 ? st->size / 11 : 1) * (st->bold ? 1.08 : 1);
    best = MAX(best, w);
    g_free(t);
  }
  return (float)CLAMP(best + 12, 40, 460);
}

static void do_format(Run *x, const Op *o) {
  Sheet *s = x->b->s;
  ShRange r = o->at.r;
  for (guint i = 0; i < o->props->len; i++) {
    const Prop *p = &g_array_index(o->props, Prop, i);
    sh_edit_style(x->h, o->at.sh, r, p->prop, p->val);
  }
  if (o->height) sh_edit_row_height(x->h, o->at.sh, r.r1, MIN(r.r2, r.r1 + 100000), o->height > 0 ? (float)(o->height * 4 / 3) : 0);
  if (!o->width) return;
  fresh(x);
  Region g;
  sh_ai_region(s->book, o->at.sh, &g);
  int above = g.header >= 0 ? g.header : 0;
  for (int c = r.c1; c <= MIN(r.c2, r.c1 + 500); c++) {
    sh_undo_col(x->h, o->at.sh, c);
    sh_set_col_width(o->at.sh, c, o->width > 0 ? (float)(o->width * 7 + 5) : text_width(s, o->at.sh, c, above, SH_MAX_ROWS));
  }
}

static void do_clear(Run *x, const Op *o) {
  ShSheet *sh = o->at.sh;
  ShRange r = o->at.r;
  if (o->clear & 1) {
    for (int i = r.r1; i <= r.r2; i++) {
      const ShRow *row = sh_row(sh, i);
      for (guint k = 0; row && k < row->n; k++) if (row->cells[k].col >= r.c1 && row->cells[k].col <= r.c2 && row->cells[k].type != SH_EMPTY) note(x, sh, i, row->cells[k].col);
    }
    sh_edit_clear(x->h, sh, r);
    x->stale = TRUE;
  }
  if (o->clear & 2)
    for (int i = r.r1; i <= r.r2; i++)
      for (int c = r.c1; c <= r.c2; c++) {
        if (!sh_style_at(sh, i, c)) continue;
        sh_undo_cell(x->h, sh, i, c);
        sh_cell_ensure(sh, i, c)->style = 0;
        sh_edit_touched(x->h, sh, i, c);
      }
}

static int structure_cmp(gconstpointer a, gconstpointer b) {
  const Op *p = *(Op *const *)a, *q = *(Op *const *)b;
  int i = p->by_row ? p->at.r.r1 : p->at.r.c1, j = q->by_row ? q->at.r.r1 : q->at.r.c1;
  if (i != j) return j - i;
  if (p->kind != q->kind) return p->kind == OP_DELETE ? -1 : 1;
  return q->no - p->no;
}

static gboolean carry_out(Run *x, GError **error) {
  Batch *b = x->b;
  Sheet *s = b->s;
  GPtrArray *moves = g_ptr_array_new();
  GError *e = NULL;
  const Op *now = NULL;
  for (guint i = 0; i < b->ops->len; i++) {
    Op *o = b->ops->pdata[i];
    if (o->kind == OP_ADD) o->at.sh = sh_edit_add_sheet(x->h, o->name);
    o->at.r.c2 = MAX(o->at.r.c2, o->at.r.c1);
  }
  for (guint i = 0; i < b->ops->len; i++) {
    Op *o = b->ops->pdata[i];
    if (!o->at.added || o->at.sh) continue;
    int k = 0;
    for (guint j = 0; j < b->ops->len; j++) { const Op *a = b->ops->pdata[j]; if (a->kind == OP_ADD && ++k == o->at.added) o->at.sh = a->at.sh; }
  }
  for (guint i = 0; i < b->ops->len && !e; i++) {
    const Op *o = now = b->ops->pdata[i];
    switch (o->kind) {
    case OP_SET: do_set(x, o, o->at.r, &e); break;
    case OP_FILL: do_fill(x, o, &e); break;
    case OP_FORMAT: do_format(x, o); break;
    case OP_CLEAR: do_clear(x, o); break;
    case OP_SORT:
      fresh(x);
      for (guint k = o->keys->len; k > 0 && !e; k--) {
        const Key *key = &g_array_index(o->keys, Key, k - 1);
        if (!sh_edit_sort(x->h, o->at.sh, o->at.r, key->col, key->desc)) g_set_error(&e, OD_AI_ERROR, 0, "merged cells are in the way");
      }
      sh_edit_drop_tables(x->h, o->at.sh, o->at.r);
      x->stale = TRUE;
      break;
    case OP_INSERT: case OP_DELETE: g_ptr_array_add(moves, (gpointer)o); continue;
    case OP_ADD: case OP_RENAME: continue;
    case OP_BORDERS: sh_edit_borders(x->h, o->at.sh, o->at.r, o->where, o->line, o->color); break;
    case OP_MERGE: case OP_UNMERGE:
      if (!sh_edit_merge(x->h, o->at.sh, o->at.r, o->kind == OP_MERGE) && o->kind == OP_MERGE) g_set_error(&e, OD_AI_ERROR, 0, "these cells cannot be merged");
      x->stale = TRUE;
      break;
    case OP_HIDE: case OP_SHOW:
      sh_edit_hide(x->h, o->at.sh, o->by_row, o->by_row ? o->at.r.r1 : o->at.r.c1, o->by_row ? o->at.r.r2 : o->at.r.c2, o->kind == OP_HIDE);
      x->stale = TRUE;
      break;
    case OP_FREEZE: sh_edit_freeze(x->h, o->at.sh, o->frz_r, o->frz_c); continue;
    case OP_TAB: sh_edit_tab_color(x->h, o->at.sh, o->color); continue;
    case OP_PAGE: {
      ShPaper p = o->paper;
      p.breaks[0] = o->at.sh->paper.breaks[0]; p.breaks[1] = o->at.sh->paper.breaks[1];
      sh_edit_paper(x->h, o->at.sh, &p);
      if (o->set_titles) sh_edit_titles(x->h, o->at.sh, o->titles[0], o->titles[1], o->titles[2], o->titles[3]);
      continue;
    }
    }
    if (o->kind != OP_INSERT) mark(x, o, AT_CELLS, o->at.r);
  }
  g_ptr_array_sort(moves, structure_cmp);
  for (guint i = 0; i < moves->len && !e; i++) {
    const Op *o = now = moves->pdata[i];
    int at = o->by_row ? o->at.r.r1 : o->at.r.c1, n = o->kind == OP_DELETE ? -o->count : o->count;
    if (n > 0) sh_edit_insert(x->h, o->at.sh, o->by_row, at, n);
    else sh_edit_delete(x->h, o->at.sh, o->by_row, at, -n);
    x->stale = TRUE;
    for (guint k = x->marks->len; k > 0; k--) {
      Mark *m = &g_array_index(x->marks, Mark, k - 1);
      if (m->sh == o->at.sh && !sh_range_shift(&m->r, o->by_row, at, n)) g_array_remove_index(x->marks, k - 1);
    }
    for (guint k = 0; x->seen && k < x->seen->len; k++) {
      Seen *c = &g_array_index(x->seen, Seen, k);
      ShRange r = {c->r, c->c, c->r, c->c};
      if (c->sh != o->at.sh || c->r < 0) continue;
      if (sh_range_shift(&r, o->by_row, at, n)) { c->r = r.r1; c->c = r.c1; } else c->r = -1;
    }
    if (n > 0) mark(x, o, o->by_row ? AT_ROWS : AT_COLS, o->at.r);
    else {
      ShRange r = o->by_row ? (ShRange){MAX(at - 1, 0), 0, MAX(at - 1, 0), SH_MAX_COLS - 1} : (ShRange){0, MAX(at - 1, 0), SH_MAX_ROWS - 1, MAX(at - 1, 0)};
      mark(x, o, o->by_row ? AT_ROWS : AT_COLS, r);
    }
  }
  for (guint i = 0; i < x->marks->len && !e; i++) {
    const Mark m = g_array_index(x->marks, Mark, i);
    if (m.op->kind != OP_INSERT || !m.op->v) continue;
    now = m.op;
    Region g;
    sh_ai_region(s->book, m.sh, &g);
    int c0 = m.op->by_row ? MAX(g.c1, 0) : m.r.c1, r0 = m.op->by_row ? m.r.r1 : MAX(g.r1, 0);
    if (!m.op->by_row && g.header > g.r1) r0 = g.header;
    do_set(x, m.op, (ShRange){r0, c0, r0 + m.op->rows - 1, MIN(c0 + m.op->cols, SH_MAX_COLS) - 1}, &e);
  }
  for (guint i = 0; i < b->ops->len && !e; i++) {
    const Op *o = b->ops->pdata[i];
    if (o->kind == OP_RENAME) { sh_edit_rename_sheet(x->h, o->at.sh, o->name); x->stale = TRUE; }
  }
  g_ptr_array_unref(moves);
  if (e) { g_set_error(error, OD_AI_ERROR, 0, "op %d: %s", now->no, e->message); g_error_free(e); return FALSE; }
  fresh(x);
  return TRUE;
}

static void run_clear(Run *x) {
  g_array_free(x->marks, TRUE);
  for (guint i = 0; x->seen && i < x->seen->len; i++) g_free(g_array_index(x->seen, Seen, i).before);
  if (x->seen) { g_array_free(x->seen, TRUE); g_hash_table_destroy(x->seen_ix); }
}

typedef struct { int r, c; ShCell cell; } Saved;
typedef struct { float height, auto_h; } RowSize;
typedef struct { ShSheet *sh; gboolean dirty; GArray *cells, *sizes; } SheetKeep;

static GArray *keep_state(ShBook *b) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(SheetKeep));
  for (guint i = 0; i < b->sheets->len; i++) {
    ShSheet *sh = b->sheets->pdata[i];
    SheetKeep k = {sh, sh->dirty, NULL, NULL};
    k.cells = g_array_new(FALSE, FALSE, sizeof(Saved));
    k.sizes = g_array_sized_new(FALSE, FALSE, sizeof(RowSize), sh->rows->len);
    gboolean calc = g_hash_table_size(sh->formulas) > 0;
    for (guint r = 0; r < sh->rows->len; r++) {
      const ShRow *row = &g_array_index(sh->rows, ShRow, r);
      RowSize z = {row->height, row->auto_h};
      g_array_append_val(k.sizes, z);
      for (guint j = 0; calc && j < row->n; j++)
        if (row->cells[j].flags & (SH_CELL_FORMULA | SH_CELL_SPILL)) { Saved v = {r, row->cells[j].col, row->cells[j]}; g_array_append_val(k.cells, v); }
    }
    for (guint t = 0; sh->x->dtables && t < sh->x->dtables->len; t++) {
      const ShRange *g = &g_array_index(sh->x->dtables, ShDataTable, t).ref;
      for (int r = g->r1; r <= g->r2; r++)
        for (int c = g->c1; c <= g->c2; c++) { const ShCell *cell = sh_cell(sh, r, c); if (cell) { Saved v = {r, c, *cell}; g_array_append_val(k.cells, v); } }
    }
    g_array_append_val(a, k);
  }
  return a;
}

static void restore_state(ShBook *b, GArray *a) {
  gboolean arrays = FALSE;
  for (guint i = 0; i < b->sheets->len; i++) arrays |= g_hash_table_size(((ShSheet *)b->sheets->pdata[i])->arrays) > 0;
  if (arrays) sh_recalc(b);
  for (guint i = 0; i < a->len; i++) {
    SheetKeep *k = &g_array_index(a, SheetKeep, i);
    for (guint j = 0; j < k->cells->len; j++) {
      const Saved *v = &g_array_index(k->cells, Saved, j);
      ShCell *cell = sh_cell(k->sh, v->r, v->c);
      if (cell) { cell->type = v->cell.type; cell->v = v->cell.v; }
    }
    for (guint r = 0; r < MIN(k->sizes->len, k->sh->rows->len); r++) {
      const RowSize *z = &g_array_index(k->sizes, RowSize, r);
      ShRow *row = &g_array_index(k->sh->rows, ShRow, r);
      row->height = z->height;
      row->auto_h = z->auto_h;
    }
    k->sh->dirty = k->dirty;
    g_array_free(k->cells, TRUE);
    g_array_free(k->sizes, TRUE);
  }
  g_array_free(a, TRUE);
}

static char *row_words(ShBook *b, ShSheet *sh, const Op *o) {
  GString *t = g_string_new(NULL);
  int n = 0;
  for (int r = o->at.r.r1; r <= MIN(o->at.r.r2, (int)sh->rows->len - 1) && n < 12; r++) {
    const ShRow *row = sh_row(sh, r);
    if (n && o->by_row) g_string_append(t, " / ");
    for (guint i = 0; i < row->n && n < 12; i++) {
      if (row->cells[i].col < o->at.r.c1 || row->cells[i].col > o->at.r.c2 || row->cells[i].type == SH_EMPTY) continue;
      char *v = sh_cell_display(b, &row->cells[i], NULL);
      g_string_append_printf(t, "%s%.80s", t->len ? " | " : "", v);
      g_free(v);
      n++;
    }
  }
  if (n >= 12) g_string_append(t, " …");
  char *v = g_utf8_make_valid(t->str, -1);
  g_string_free(t, TRUE);
  return v;
}

JsonArray *sh_ai_preview(OdDoc *doc, JsonArray *ops, GError **error) {
  Sheet *s = doc->priv;
  Batch b;
  if (!batch_parse(&b, s, ops, error)) { batch_free(&b); return NULL; }
  for (guint i = 0; i < s->book->sheets->len; i++) sh_book_ensure_loaded(s->book, s->book->sheets->pdata[i], NULL);
  Run x = {.b = &b, .h = s->hist, .marks = g_array_new(FALSE, FALSE, sizeof(Mark)), .seen = g_array_new(FALSE, FALSE, sizeof(Seen)),
           .seen_ix = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL)};
  JsonArray *out = json_array_new();
  GArray *state = keep_state(s->book);
  for (guint i = 0; i < b.ops->len; i++) {
    const Op *o = b.ops->pdata[i];
    char *at = o->at.sh ? sh_ai_at(o->at.sh->name, o->at.kind, o->at.r) : NULL, *t = NULL, *before = NULL;
    switch (o->kind) {
    case OP_ADD: at = sh_sheet_quoted(o->name); t = g_strdup(_("новый лист")); break;
    case OP_RENAME: before = g_strdup(o->at.sh->name); t = g_strdup(o->name); break;
    case OP_FORMAT:
      if (!at) at = sh_ai_at(b.names.added->pdata[o->at.added - 1], o->at.kind, o->at.r);
      t = g_strdup(o->words);
      break;
    case OP_SORT: t = g_strdup_printf(_("сортировка: %s"), o->words); break;
    case OP_INSERT: t = g_strdup_printf(o->by_row ? _("вставить строк: %d") : _("вставить столбцов: %d"), o->count); break;
    case OP_DELETE: before = row_words(s->book, o->at.sh, o); t = g_strdup_printf(o->by_row ? _("удалить строк: %d") : _("удалить столбцов: %d"), o->count); break;
    case OP_CLEAR: if (o->clear & 2) t = g_strdup(_("обычное оформление")); break;
    case OP_BORDERS: t = g_strdup(o->words); break;
    case OP_MERGE: t = g_strdup(_("объединить ячейки")); break;
    case OP_UNMERGE: t = g_strdup(_("разъединить ячейки")); break;
    case OP_HIDE: t = g_strdup(o->by_row ? _("скрыть строки") : _("скрыть столбцы")); break;
    case OP_SHOW: t = g_strdup(o->by_row ? _("показать строки") : _("показать столбцы")); break;
    case OP_FREEZE: t = g_strdup(o->words); break;
    case OP_TAB: t = o->color ? g_strdup_printf(_("цвет ярлыка #%06X"), o->color & 0xFFFFFF) : g_strdup(_("ярлык без цвета")); break;
    case OP_PAGE:
      g_free(((Op *)o)->words);
      ((Op *)o)->words = sh_ai_page(s->book, o->at.sh);
      break;
    default: break;
    }
    if (t && json_array_get_length(out) < MAX_CHANGES) od_ai_change(out, at, before, t);
    g_free(at); g_free(t); g_free(before);
  }
  sh_undo_begin(x.h, s->sheet, sh_grid_get_range(sh_doc_grid(s)));
  gboolean ok = carry_out(&x, error);
  for (guint i = 0; ok && i < b.ops->len; i++) {
    const Op *o = b.ops->pdata[i];
    if (o->kind != OP_PAGE || json_array_get_length(out) >= MAX_CHANGES - 1) continue;
    char *at = sh_ai_at(o->at.sh->name, AT_SHEET, o->at.r), *after = sh_ai_page(s->book, o->at.sh);
    char *t = g_strdup_printf(_("страница: %s"), after);
    od_ai_change(out, at, o->words, t);
    g_free(at); g_free(after); g_free(t);
  }
  for (guint i = 0; ok && i < x.seen->len; i++) {
    const Seen *c = &g_array_index(x.seen, Seen, i);
    if (c->r < 0 || json_array_get_length(out) >= MAX_CHANGES - 1) continue;
    char *after = shown(s->book, c->sh, c->r, c->c, TRUE);
    if (strcmp(after, c->before)) {
      char *at = sh_ai_at(c->sh->name, AT_CELLS, (ShRange){c->at_r, c->at_c, c->at_r, c->at_c});
      od_ai_change(out, at, c->before, after);
      g_free(at);
    }
    g_free(after);
  }
  for (guint i = 0; ok && i < x.marks->len; i++) {
    const Mark *m = &g_array_index(x.marks, Mark, i);
    if (m->op->kind != OP_INSERT || !m->op->v) continue;
    for (int k = 0; k < (m->op->by_row ? m->op->rows : m->op->cols) && json_array_get_length(out) < MAX_CHANGES - 1; k++) {
      GString *t = g_string_new(NULL);
      for (int j = 0; j < (int)m->sh->rows->len + 1; j++) {
        if (!m->op->by_row && j >= (int)m->sh->rows->len) break;
        if (m->op->by_row) {
          const ShRow *row = sh_row(m->sh, m->r.r1 + k);
          for (guint q = 0; row && q < row->n; q++) if (row->cells[q].type != SH_EMPTY) { char *v = shown(s->book, m->sh, m->r.r1 + k, row->cells[q].col, TRUE); g_string_append_printf(t, "%s%s", t->len ? " | " : "", v); g_free(v); }
          break;
        }
        char *v = shown(s->book, m->sh, j, m->r.c1 + k, TRUE);
        if (*v && t->len < 400) g_string_append_printf(t, "%s%s", t->len ? " | " : "", v);
        g_free(v);
      }
      ShRange one = m->op->by_row ? (ShRange){m->r.r1 + k, 0, m->r.r1 + k, 0} : (ShRange){0, m->r.c1 + k, 0, m->r.c1 + k};
      char *at = sh_ai_at(m->sh->name, m->op->by_row ? AT_ROWS : AT_COLS, one);
      od_ai_change(out, at, "", t->str);
      g_free(at);
      g_string_free(t, TRUE);
    }
  }
  if (ok && x.more) {
    char *t = g_strdup_printf(_("… и ещё ячеек: %d"), x.more);
    od_ai_change(out, "", "", t);
    g_free(t);
  }
  sh_undo_cancel(x.h);
  restore_state(s->book, state);
  run_clear(&x);
  batch_free(&b);
  if (!ok) { json_array_unref(out); return NULL; }
  return out;
}

gboolean sh_ai_apply(OdDoc *doc, JsonArray *ops, GError **error) {
  Sheet *s = doc->priv;
  sh_doc_commit(s);
  Batch b;
  if (!batch_parse(&b, s, ops, error)) { batch_free(&b); return FALSE; }
  for (guint i = 0; i < s->book->sheets->len; i++) sh_book_ensure_loaded(s->book, s->book->sheets->pdata[i], NULL);
  Run x = {.b = &b, .h = s->hist, .marks = g_array_new(FALSE, FALSE, sizeof(Mark))};
  GArray *state = keep_state(s->book);
  gboolean was = doc->modified;
  sh_undo_begin(x.h, s->sheet, sh_grid_get_range(sh_doc_grid(s)));
  gboolean ok = carry_out(&x, error);
  if (!ok) {
    sh_undo_cancel(x.h);
    restore_state(s->book, state);
  } else {
    for (guint i = 0; i < state->len; i++) { g_array_free(g_array_index(state, SheetKeep, i).cells, TRUE); g_array_free(g_array_index(state, SheetKeep, i).sizes, TRUE); }
    g_array_free(state, TRUE);
  }
  if (ok && sh_undo_end(x.h)) {
    s->ai_top = sh_history_top(x.h);
    s->ai_was_modified = was;
    s->ai_busy = TRUE;
    sh_doc_sync_tabs(s);
    sh_grid_remeasure(sh_doc_grid(s));
    sh_doc_changed(s);
    s->ai_busy = FALSE;
    ShSheet *sh = NULL;
    for (guint i = 0; i < x.marks->len; i++) { const Mark *m = &g_array_index(x.marks, Mark, i); if (!sh || (m->sh == s->sheet && sh != s->sheet)) sh = m->sh; }
    for (guint i = 0; i < b.ops->len && !sh; i++) if (((Op *)b.ops->pdata[i])->kind == OP_ADD) sh = ((Op *)b.ops->pdata[i])->at.sh;
    GArray *r = g_array_new(FALSE, FALSE, sizeof(ShRange));
    Region g;
    if (sh) sh_ai_region(s->book, sh, &g);
    for (guint i = 0; i < x.marks->len && r->len < 200; i++) {
      const Mark *m = &g_array_index(x.marks, Mark, i);
      if (m->sh != sh) continue;
      ShRange k = m->r;
      if (m->kind != AT_CELLS || k.c2 - k.c1 > 300 || k.r2 - k.r1 > 100000) {
        if (k.c2 > g.c2) k.c2 = MAX(k.c1, g.c2);
        if (k.r2 > g.r2) k.r2 = MAX(k.r1, g.r2);
      }
      g_array_append_val(r, k);
    }
    if (sh && !r->len) g_array_append_val(r, ((ShRange){0, 0, 0, 0}));
    if (sh) sh_ai_mark(s, sh, (const ShRange *)(void *)r->data, r->len);
    g_array_free(r, TRUE);
  } else if (ok) {
    g_set_error(error, OD_AI_ERROR, 0, "nothing changed: the document already is like that");
    ok = FALSE;
  }
  run_clear(&x);
  batch_free(&b);
  return ok;
}

gboolean sh_ai_undo(OdDoc *doc) {
  Sheet *s = doc->priv;
  if (!s->ai_top || sh_history_top(s->hist) != s->ai_top) return FALSE;
  gboolean clean = !s->ai_was_modified;
  s->ai_top = 0;
  sh_doc_undo(s, FALSE);
  if (clean) od_doc_set_modified(doc, FALSE);
  return TRUE;
}

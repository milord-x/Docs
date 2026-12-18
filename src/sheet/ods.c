#include "ods_priv.h"
#include "crypt/crypt.h"
#include "emf.h"
#include "formula.h"
#include <libxml/xmlreader.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#define STYLE_CELL_BUDGET 2000000
#define BOUNDED_ROWS 5000
#define BOUNDED_COLS 256
#define BOUNDED_AREA 50000
#define MAX_CONTENT_REPEAT 100000

#define attr_ns ods_attr_ns
#define attr ods_attr
#define length_px ods_length_px

enum {
  M_FONT = 1 << 0, M_SIZE = 1 << 1, M_COLOR = 1 << 2, M_FILL = 1 << 3, M_BOLD = 1 << 4,
  M_ITALIC = 1 << 5, M_UNDER = 1 << 6, M_STRIKE = 1 << 7, M_HALIGN = 1 << 8, M_VALIGN = 1 << 9,
  M_WRAP = 1 << 10, M_ROT = 1 << 11, M_BORDER = 1 << 12 ,
  M_INDENT = 1 << 16, M_SCRIPT = 1 << 17, M_GFILL = 1 << 18, M_GLINE = 1 << 19,
};

typedef struct {
  char *parent, *data_style;
  guint32 mask;
  ShStyle st;
  float len;
  gboolean optimal;
  gboolean hidden;
  guint32 tab;
  gint8 script;
  GPtrArray *maps;
  guint32 gfill, gline;
  double gline_w;
  char *master;
} Raw;

typedef struct {
  char *code;
  GPtrArray *maps;
  GPtrArray *conds;
  const char *final;
  gboolean done, busy;
} NumStyle;

typedef struct {
  int freeze_rows, freeze_cols, cur_r, cur_c;
  int grid;
} TableSettings;

typedef struct { int start, count; float h; gboolean hidden, custom, filtered; guint8 outline; guint32 style; } RowBlk;
typedef struct { int start, count; float w; gboolean hidden; guint8 outline; guint32 style; const char *maps; } ColBlk;
typedef struct { int r1, r2, c1, c2; guint32 style; gboolean visible; } Run;
typedef struct { guint32 id; gboolean visible; const char *maps;  } Resolved;

typedef struct {
  ShValidType type;
  ShOp op;
  char *f[2];
  int br, bc;
  gboolean allow_blank, no_dropdown, show_error, show_prompt;
  int error_style;
  char *error_title, *error, *prompt_title, *prompt;
} Valid;

typedef struct { int header, group; gboolean display[8]; int hdr1, hdr2; } Nest;

typedef struct {
  ShBook *book;
  OdsPkg *pkg;
  OdsKeep *keep;
  GHashTable *raws;
  GHashTable *nums;
  GHashTable *fonts;
  GHashTable *resolved;
  GHashTable *derived;
  GHashTable *settings;
  GHashTable *valids;
  GHashTable *media;
  GHashTable *pages;
  char *first_page;
  char *active_name;
  int grid_default;
  ShSheet *sh;
  int row;
  GArray *rowblk, *colblk, *runs;
  GArray *row_marks, *col_marks;
  Nest rn, cn;
  GHashTable *valid_use;
  GHashTable *map_use;
  GPtrArray *use_order;
  GPtrArray *map_order;
  gboolean new_conds;
  int cond_prio;
  int obj_index;
  OdsSheetKeep *sk;
  int max_r, max_c;
  int smax_r, smax_c;
  gsize budget;
} Ctx;

static void raw_free(gpointer p) {
  Raw *r = p;
  g_free(r->parent);
  g_free(r->data_style);
  g_free(r->master);
  if (r->maps) g_ptr_array_unref(r->maps);
  g_free(r);
}

static void num_free(gpointer p) {
  NumStyle *n = p;
  g_free(n->code);
  if (n->maps) { g_ptr_array_unref(n->maps); g_ptr_array_unref(n->conds); }
  g_free(n);
}

static void valid_free(gpointer p) {
  Valid *v = p;
  g_free(v->f[0]); g_free(v->f[1]);
  g_free(v->error_title); g_free(v->error); g_free(v->prompt_title); g_free(v->prompt);
  g_free(v);
}

static gboolean streq(const char *a, const char *b) { return a && b && !strcmp(a, b); }

static guint32 parse_color(const char *s) {
  if (!s || *s != '#' || strlen(s) < 7) return 0;
  return SH_RGB(strtoul(s + 1, NULL, 16));
}

static void parse_border(const char *s, guint8 *style, guint32 *color) {
  *style = SH_B_NONE;
  *color = 0;
  if (!s) return;
  char **tok = g_strsplit_set(s, " \t", -1);
  double w = 0.75;
  const char *kind = NULL;
  for (char **t = tok; *t; t++) {
    if (!**t) continue;
    if (**t == '#') *color = parse_color(*t);
    else if (g_ascii_isdigit(**t) || **t == '.') w = length_px(*t) * 72 / 96.0;
    else kind = *t;
  }
  if (kind && strcmp(kind, "none") && strcmp(kind, "hidden")) {
    if (!strcmp(kind, "double")) *style = SH_B_DOUBLE;
    else if (!strcmp(kind, "dotted")) *style = w < 0.1 ? SH_B_HAIR : SH_B_DOTTED;
    else if (strstr(kind, "dash")) *style = SH_B_DASHED;
    else *style = w <= 1.0 ? SH_B_THIN : w <= 2.0 ? SH_B_MEDIUM : SH_B_THICK;
  }
  if (*color == SH_RGB(0) || !*style) *color = 0;
  g_strfreev(tok);
}

static char *unquote_font(const char *f) {
  char *s = g_strstrip(g_strdup(f));
  gsize n = strlen(s);
  if (n >= 2 && (s[0] == '\'' || s[0] == '"') && s[n - 1] == s[0]) {
    memmove(s, s + 1, n - 2);
    s[n - 2] = 0;
  }
  return s;
}

static void parse_props(Ctx *x, Raw *r, xmlNodePtr st) {
  gboolean align_by_value = FALSE;
  gboolean repeat = FALSE;
  char *talign = NULL;
  OD_XML_FOREACH(p, st) {
    char *v;
    if (od_xml_is(p, "text-properties")) {
      if ((v = od_xml_attr(p, "font-weight"))) {
        r->st.bold = !strcmp(v, "bold") || atoi(v) >= 600;
        r->mask |= M_BOLD;
        g_free(v);
      }
      if ((v = od_xml_attr(p, "font-style"))) {
        r->st.italic = !strcmp(v, "italic") || !strcmp(v, "oblique");
        r->mask |= M_ITALIC;
        g_free(v);
      }
      if ((v = od_xml_attr(p, "text-underline-style"))) {
        r->st.underline = strcmp(v, "none") != 0;
        r->mask |= M_UNDER;
        g_free(v);
      }
      if ((v = od_xml_attr(p, "text-line-through-style"))) {
        r->st.strike = strcmp(v, "none") != 0;
        r->mask |= M_STRIKE;
        g_free(v);
      }
      if ((v = od_xml_attr(p, "color"))) {
        r->st.color = parse_color(v);
        if (r->st.color == SH_RGB(0)) r->st.color = 0;
        r->mask |= M_COLOR;
        g_free(v);
      }
      else if ((v = od_xml_attr(p, "use-window-font-color"))) {
        if (!strcmp(v, "true")) { r->st.color = 0; r->mask |= M_COLOR; }
        g_free(v);
      }
      if ((v = od_xml_attr(p, "font-size"))) {
        if (!strchr(v, '%')) {
          float pt = length_px(v) * 72 / 96.0f;
          if (pt > 0) { r->st.size = roundf(pt * 10) / 10; r->mask |= M_SIZE; }
        }
        g_free(v);
      }
      if ((v = od_xml_attr(p, "text-position"))) {
        r->script = !strncmp(v, "super", 5) || (g_ascii_isdigit(*v) && atoi(v) > 0) ? 1 : !strncmp(v, "sub", 3) || *v == '-' ? -1 : 0;
        r->mask |= M_SCRIPT;
        g_free(v);
      }
      const char *fam = NULL;
      char *fn = od_xml_attr(p, "font-name");
      if (fn) fam = g_hash_table_lookup(x->fonts, fn);
      char *ff = !fam ? od_xml_attr(p, "font-family") : NULL;
      char *clean = fam ? unquote_font(fam) : ff ? unquote_font(ff) : fn ? unquote_font(fn) : NULL;
      if (clean && *clean) { r->st.font = sh_intern(x->book, clean); r->mask |= M_FONT; }
      g_free(clean); g_free(ff); g_free(fn);
    } else if (od_xml_is(p, "table-cell-properties")) {
      if ((v = od_xml_attr(p, "background-color"))) {
        r->st.fill = parse_color(v);
        r->mask |= M_FILL;
        g_free(v);
      }
      if ((v = od_xml_attr(p, "border"))) {
        for (int i = 0; i < 4; i++) parse_border(v, &r->st.border[i], &r->st.bcolor[i]);
        r->mask |= 0xF * M_BORDER;
        g_free(v);
      }
      static const char *sides[4] = {"border-left", "border-top", "border-right", "border-bottom"};
      for (int i = 0; i < 4; i++)
        if ((v = od_xml_attr(p, sides[i]))) {
          parse_border(v, &r->st.border[i], &r->st.bcolor[i]);
          r->mask |= M_BORDER << i;
          g_free(v);
        }
      if ((v = od_xml_attr(p, "vertical-align"))) {
        r->st.valign = !strcmp(v, "top") ? SH_VA_TOP : !strcmp(v, "middle") ? SH_VA_CENTER : SH_VA_BOTTOM;
        r->mask |= M_VALIGN;
        g_free(v);
      }
      if ((v = od_xml_attr(p, "wrap-option"))) {
        r->st.wrap = !strcmp(v, "wrap");
        r->mask |= M_WRAP;
        g_free(v);
      }
      if ((v = od_xml_attr(p, "rotation-angle"))) {
        int a = ((atoi(v) % 360) + 360) % 360;
        r->st.rotation = a <= 90 ? a : a >= 270 ? 90 + 360 - a : 0;
        r->mask |= M_ROT;
        g_free(v);
      }
      if ((v = od_xml_attr(p, "direction"))) {
        if (!strcmp(v, "ttb")) { r->st.rotation = 255; r->mask |= M_ROT; }
        g_free(v);
      }
      if ((v = od_xml_attr(p, "repeat-content"))) {
        repeat = !strcmp(v, "true");
        g_free(v);
      }
      if ((v = od_xml_attr(p, "text-align-source"))) {
        align_by_value = !strcmp(v, "value-type");
        g_free(v);
      }
    } else if (od_xml_is(p, "paragraph-properties")) {
      g_free(talign);
      talign = od_xml_attr(p, "text-align");
      if ((v = od_xml_attr(p, "margin-left"))) {
        r->st.indent = (guint8)CLAMP(lround(ods_length_signed(v) * 0.75 / 10), 0, 15);
        r->mask |= M_INDENT;
        g_free(v);
      }
    } else if (od_xml_is(p, "table-column-properties")) {
      r->len = length_px(v = od_xml_attr(p, "column-width"));
      g_free(v);
    } else if (od_xml_is(p, "table-row-properties")) {
      r->len = length_px(v = od_xml_attr(p, "row-height"));
      g_free(v);
      v = od_xml_attr(p, "use-optimal-row-height");
      r->optimal = streq(v, "true");
      g_free(v);
    } else if (od_xml_is(p, "table-properties")) {
      v = od_xml_attr(p, "display");
      r->hidden = streq(v, "false");
      g_free(v);
      r->tab = parse_color(v = od_xml_attr(p, "tab-color"));
      g_free(v);
    } else if (od_xml_is(p, "graphic-properties")) {
      const char *fl = attr(p, "fill"), *stk = attr(p, "stroke"), *g;
      if (fl || attr(p, "fill-color")) {
        r->gfill = streq(fl, "none") ? 0 : (g = attr(p, "fill-color")) ? parse_color(g) : SH_RGB(0x729FCF);
        r->mask |= M_GFILL;
      }
      if (stk || attr(p, "stroke-color")) {
        r->gline = streq(stk, "none") ? 0 : (g = attr(p, "stroke-color")) ? parse_color(g) : SH_RGB(0x3465A4);
        r->gline_w = length_px(attr(p, "stroke-width"));
        r->mask |= M_GLINE;
      }
      if ((g = attr(p, "mirror")) && strcmp(g, "none")) { g_free(r->data_style); r->data_style = g_strdup(g); }
    } else if (od_xml_is(p, "map")) {
      const char *cnd = attr(p, "condition"), *ap = attr(p, "apply-style-name"), *bc = attr(p, "base-cell-address");
      if (cnd && ap) {
        if (!r->maps) r->maps = g_ptr_array_new_with_free_func(g_free);
        g_ptr_array_add(r->maps, g_strdup(cnd));
        g_ptr_array_add(r->maps, g_strdup(ap));
        g_ptr_array_add(r->maps, g_strdup(bc ? bc : ""));
      }
    }
  }
  if (repeat) {
    r->st.halign = SH_HA_FILL;
    r->mask |= M_HALIGN;
    g_free(talign);
  } else if (talign) {
    if (!align_by_value) {
      int a = -1;
      if (!strcmp(talign, "start") || !strcmp(talign, "left")) a = SH_HA_LEFT;
      else if (!strcmp(talign, "center")) a = SH_HA_CENTER;
      else if (!strcmp(talign, "end") || !strcmp(talign, "right")) a = SH_HA_RIGHT;
      else if (!strcmp(talign, "justify")) a = SH_HA_JUSTIFY;
      if (a >= 0) { r->st.halign = a; r->mask |= M_HALIGN; }
    }
    g_free(talign);
  } else if (align_by_value) {
    r->st.halign = SH_HA_GENERAL;
    r->mask |= M_HALIGN;
  }
}

static void literal(GString *g, const char *t, const char *safe) {
  if (!t || !*t) return;
  gboolean plain = TRUE;
  for (const char *p = t; *p; p++)
    if (!strchr(safe, *p)) { plain = FALSE; break; }
  if (plain) { g_string_append(g, t); return; }
  g_string_append_c(g, '"');
  for (const char *p = t; *p; p++)
    if (*p != '"') g_string_append_c(g, *p);
  g_string_append_c(g, '"');
}

static int attr_int(xmlNodePtr n, const char *name, int def) {
  const char *v = attr(n, name);
  return v && *v ? atoi(v) : def;
}

static gboolean attr_is(xmlNodePtr n, const char *name, const char *val) { return streq(attr(n, name), val); }

static void number_part(GString *g, xmlNodePtr n) {
  char *dp = od_xml_attr(n, "decimal-places"), *mi = od_xml_attr(n, "min-integer-digits");
  gboolean embed = od_xml_child(n, "embedded-text") != NULL;
  if (!dp && (!mi || atoi(mi) <= 1) && !attr_is(n, "grouping", "true") && !embed) {
    g_string_append(g, "General");
    g_free(dp); g_free(mi);
    return;
  }
  int d = CLAMP(dp ? atoi(dp) : 0, 0, 20), i = CLAMP(mi ? atoi(mi) : 1, 0, 20);
  int md = CLAMP(attr_int(n, "min-decimal-places", d), 0, d);
  g_free(dp); g_free(mi);
  gsize at = g->len;
  if (attr_is(n, "grouping", "true")) g_string_append(g, i ? "#,##0" : "#,###");
  else if (!i) g_string_append_c(g, '#');
  else for (int k = 0; k < i; k++) g_string_append_c(g, '0');
  if (embed) {
    GString *t = g_string_new(NULL);
    OD_XML_FOREACH(e, n) {
      int pos = CLAMP(attr_int(e, "position", 0), 0, 30);
      char *s = od_xml_text(e);
      g_string_truncate(t, 0);
      literal(t, s, " -()/:");
      g_free(s);
      int seen = 0;
      gsize k = g->len;
      while (k > at && seen < pos) { k--; if (g->str[k] == '0' || g->str[k] == '#') seen++; }
      while (seen < pos) { g_string_insert_c(g, k, '#'); seen++; }
      g_string_insert(g, k, t->str);
    }
    g_string_free(t, TRUE);
  }
  if (d > 0) {
    g_string_append_c(g, '.');
    for (int k = 0; k < d; k++) g_string_append_c(g, k < md ? '0' : '#');
  }
  double f = attr(n, "display-factor") ? g_ascii_strtod(attr(n, "display-factor"), NULL) : 1;
  for (int k = 0; k < 4 && f >= 999; k++, f /= 1000) g_string_append_c(g, ',');
}

static void parse_numstyle(Ctx *x, xmlNodePtr ns) {
  char *name = od_xml_attr(ns, "name");
  if (!name) return;
  const char *kind = (const char *)ns->name;
  gboolean date = !strcmp(kind, "date-style") || !strcmp(kind, "time-style");
  gboolean dur = !strcmp(kind, "time-style") && attr_is(ns, "truncate-on-overflow", "false");
  const char *safe = date ? " -/:.," : !strcmp(kind, "percentage-style") ? " -()/:+$%" : " -()/:+$";
  NumStyle *st = g_new0(NumStyle, 1);
  gboolean first_time = TRUE;
  GString *g = g_string_new(NULL);
  if (!strcmp(kind, "boolean-style")) goto out;
  OD_XML_FOREACH(c, ns) {
    const char *e = (const char *)c->name;
    gboolean lng = attr_is(c, "style", "long");
    if (!strcmp(e, "number")) number_part(g, c);
    else if (!strcmp(e, "scientific-number")) {
      int d = CLAMP(attr_int(c, "decimal-places", 2), 0, 20), ex = CLAMP(attr_int(c, "min-exponent-digits", 2), 1, 5);
      for (int k = CLAMP(attr_int(c, "min-integer-digits", 1), 1, 5); k > 0; k--) g_string_append_c(g, '0');
      if (d) { g_string_append_c(g, '.'); for (int k = 0; k < d; k++) g_string_append_c(g, '0'); }
      g_string_append(g, "E+");
      for (int k = 0; k < ex; k++) g_string_append_c(g, '0');
    } else if (!strcmp(e, "fraction")) {
      int nd = CLAMP(attr_int(c, "min-numerator-digits", 1), 1, 5);
      int dv = attr_int(c, "denominator-value", 0), dd = CLAMP(attr_int(c, "min-denominator-digits", 1), 1, 5);
      if (attr(c, "min-integer-digits")) g_string_append(g, attr_int(c, "min-integer-digits", 0) > 0 ? "0 " : "# ");
      for (int k = 0; k < nd; k++) g_string_append_c(g, '?');
      g_string_append_c(g, '/');
      if (dv > 0) g_string_append_printf(g, "%d", dv);
      else for (int k = 0; k < dd; k++) g_string_append_c(g, '?');
    } else if (!strcmp(e, "text") || !strcmp(e, "currency-symbol")) {
      char *t = od_xml_text(c);
      literal(g, t, safe);
      g_free(t);
    } else if (!strcmp(e, "fill-character")) {
      char *t = od_xml_text(c);
      if (t && *t) { g_string_append_c(g, '*'); g_string_append_len(g, t, g_utf8_next_char(t) - t); }
      g_free(t);
    } else if (!strcmp(e, "text-content")) g_string_append_c(g, '@');
    else if (!strcmp(e, "day")) g_string_append(g, lng ? "DD" : "D");
    else if (!strcmp(e, "month")) {
      if (attr_is(c, "textual", "true")) g_string_append(g, lng ? "MMMM" : "MMM");
      else g_string_append(g, lng ? "MM" : "M");
    } else if (!strcmp(e, "year")) g_string_append(g, lng ? "YYYY" : "YY");
    else if (!strcmp(e, "day-of-week")) g_string_append(g, lng ? "DDDD" : "DDD");
    else if (!strcmp(e, "hours")) { g_string_append(g, dur && first_time ? (lng ? "[HH]" : "[H]") : (lng ? "HH" : "H")); first_time = FALSE; }
    else if (!strcmp(e, "minutes")) { g_string_append(g, dur && first_time ? (lng ? "[MM]" : "[M]") : (lng ? "MM" : "M")); first_time = FALSE; }
    else if (!strcmp(e, "seconds")) {
      g_string_append(g, dur && first_time ? (lng ? "[SS]" : "[S]") : (lng ? "SS" : "S"));
      first_time = FALSE;
      int d = CLAMP(attr_int(c, "decimal-places", 0), 0, 6);
      if (d) { g_string_append_c(g, '.'); for (int k = 0; k < d; k++) g_string_append_c(g, '0'); }
    } else if (!strcmp(e, "am-pm")) g_string_append(g, "AM/PM");
    else if (!strcmp(e, "text-properties")) {
      static const struct { guint32 rgb; const char *tag; } tags[] = {
        {0x000000, "[Black]"}, {0xFF0000, "[Red]"}, {0x00FF00, "[Green]"}, {0x0000FF, "[Blue]"},
        {0x00FFFF, "[Cyan]"}, {0xFF00FF, "[Magenta]"}, {0xFFFF00, "[Yellow]"}, {0xFFFFFF, "[White]"}};
      guint32 col = parse_color(attr(c, "color"));
      for (guint k = 0; col && k < G_N_ELEMENTS(tags); k++) if (SH_RGB(tags[k].rgb) == col) g_string_prepend(g, tags[k].tag);
    } else if (!strcmp(e, "map")) {
      char *a = od_xml_attr(c, "apply-style-name");
      if (a) {
        if (!st->maps) { st->maps = g_ptr_array_new_with_free_func(g_free); st->conds = g_ptr_array_new_with_free_func(g_free); }
        g_ptr_array_add(st->maps, a);
        char *cond = od_xml_attr(c, "condition");
        g_ptr_array_add(st->conds, cond ? cond : g_strdup(""));
      }
    }
  }
  if (!strcmp(kind, "text-style") && !strchr(g->str, '@')) g_string_append_c(g, '@');
out:
  st->code = g_string_free(g, FALSE);
  g_hash_table_replace(x->nums, name, st);
}

static char *map_condition(const char *c) {
  const char *p = strstr(c, "value()");
  if (!p) return g_strdup("");
  p += 7;
  while (*p == ' ') p++;
  const char *op = p;
  while (*p && strchr("<>=!", *p)) p++;
  char *o = g_strndup(op, p - op);
  char *v = g_strstrip(g_strdup(p)), *r = g_strdup_printf("[%s%s]", !strcmp(o, "!=") ? "<>" : o, v);
  g_free(o); g_free(v);
  return r;
}

static const char *numfmt_get(Ctx *x, const char *name) {
  NumStyle *n = name ? g_hash_table_lookup(x->nums, name) : NULL;
  if (!n || n->busy) return NULL;
  if (n->done) return n->final;
  n->busy = TRUE;
  GString *g = g_string_new(NULL);
  guint nm = n->maps ? n->maps->len : 0;
  gboolean text = strchr(n->code, '@') != NULL;
  static const char *const std1[] = {"[>=0]"}, *const std2[] = {"[>0]", "[<0]"}, *const std3[] = {"[>0]", "[<0]", "[=0]"};
  const char *const *std = nm == 1 ? std1 : nm == 2 ? std2 : nm == 3 && text ? std3 : NULL;
  gboolean implied = std != NULL;
  for (guint i = 0; implied && i < nm; i++) {
    char *c = map_condition(n->conds->pdata[i]);
    implied = !strcmp(c, std[i]);
    g_free(c);
  }
  for (guint i = 0; i < MIN(nm, 3u); i++) {
    const char *m = numfmt_get(x, n->maps->pdata[i]);
    if (m && strchr(m, ';')) continue;
    if (!implied) { char *c = map_condition(n->conds->pdata[i]); g_string_append(g, c); g_free(c); }
    g_string_append(g, m ? m : "General");
    g_string_append_c(g, ';');
  }
  g_string_append(g, n->code);
  if (g->len && strcmp(g->str, "General")) n->final = sh_intern(x->book, g->str);
  g_string_free(g, TRUE);
  n->busy = FALSE;
  n->done = TRUE;
  return n->final;
}

static void parse_container(Ctx *x, xmlNodePtr box) {
  OD_XML_FOREACH(n, box) {
    const char *e = (const char *)n->name;
    if (!strcmp(e, "font-face")) {
      char *name = od_xml_attr(n, "name"), *fam = od_xml_attr(n, "font-family");
      if (name && fam) g_hash_table_replace(x->fonts, name, fam);
      else { g_free(name); g_free(fam); }
    } else if (!strcmp(e, "style") || !strcmp(e, "default-style")) {
      char *family = od_xml_attr(n, "family");
      char f = streq(family, "table-cell") ? 'c' : streq(family, "table-row") ? 'r'
             : streq(family, "table-column") ? 'k' : streq(family, "table") ? 't'
             : streq(family, "text") ? 'x' : streq(family, "paragraph") ? 'p' : streq(family, "graphic") ? 'g' : 0;
      g_free(family);
      if (!f) continue;
      char *name = !strcmp(e, "default-style") ? g_strdup("\x01") : od_xml_attr(n, "name");
      if (!name) continue;
      Raw *r = g_new0(Raw, 1);
      sh_style_init(&r->st);
      r->parent = od_xml_attr(n, "parent-style-name");
      r->data_style = od_xml_attr(n, "data-style-name");
      if (f == 't') r->master = od_xml_attr(n, "master-page-name");
      parse_props(x, r, n);
      if (!strcmp(e, "default-style")) r->mask &= ~M_WRAP;
      g_hash_table_replace(x->raws, g_strdup_printf("%c:%s", f, name), r);
      g_free(name);
    } else if (g_str_has_suffix(e, "-style") && n->ns && n->ns->href &&
               strstr((const char *)n->ns->href, "datastyle"))
      parse_numstyle(x, n);
  }
}

static const Raw *raw_get(Ctx *x, char family, const char *name) {
  if (!name) return NULL;
  char *k = g_strdup_printf("%c:%s", family, name);
  const Raw *r = g_hash_table_lookup(x->raws, k);
  g_free(k);
  return r;
}

static void raw_apply(ShStyle *d, const Raw *r) {
  const ShStyle *s = &r->st;
  guint32 m = r->mask;
  if (m & M_FONT) d->font = s->font;
  if (m & M_SIZE) d->size = s->size;
  if (m & M_COLOR) d->color = s->color;
  if (m & M_FILL) d->fill = s->fill;
  if (m & M_BOLD) d->bold = s->bold;
  if (m & M_ITALIC) d->italic = s->italic;
  if (m & M_UNDER) d->underline = s->underline;
  if (m & M_STRIKE) d->strike = s->strike;
  if (m & M_HALIGN) d->halign = s->halign;
  if (m & M_VALIGN) d->valign = s->valign;
  if (m & M_WRAP) d->wrap = s->wrap;
  if (m & M_ROT) d->rotation = s->rotation;
  if (m & M_INDENT) d->indent = s->indent;
  for (int i = 0; i < 4; i++)
    if (m & (M_BORDER << i)) { d->border[i] = s->border[i]; d->bcolor[i] = s->bcolor[i]; }
}

static const char *style_build(Ctx *x, const char *name, ShStyle *st) {
  const Raw *chain[16];
  int n = 0;
  for (const char *nm = name; nm && n < 16;) {
    const Raw *r = raw_get(x, 'c', nm);
    if (!r) break;
    chain[n++] = r;
    nm = r->parent;
  }
  sh_style_init(st);
  const Raw *def = raw_get(x, 'c', "\x01");
  if (def) raw_apply(st, def);
  const Raw *dflt = raw_get(x, 'c', "Default");
  if (dflt && (!n || chain[n - 1] != dflt)) raw_apply(st, dflt);
  const char *data = NULL;
  for (int i = n - 1; i >= 0; i--) raw_apply(st, chain[i]);
  for (int i = 0; i < n && !data; i++) data = chain[i]->data_style;
  return data;
}

static Resolved *resolve(Ctx *x, const char *name) {
  Resolved *res = g_hash_table_lookup(x->resolved, name ? name : "");
  if (res) return res;
  ShStyle st;
  const char *data = style_build(x, name, &st);
  if (st.font == x->book->def_font) st.font = NULL;
  if (st.size == x->book->def_size) st.size = 0;
  st.numfmt = numfmt_get(x, data);
  res = g_new0(Resolved, 1);
  res->id = sh_book_style(x->book, &st);
  res->visible = st.fill || st.border[0] || st.border[1] || st.border[2] || st.border[3];
  char *key = g_strdup(name ? name : "");
  const Raw *own = raw_get(x, 'c', name);
  res->maps = own && own->maps ? key : NULL;
  g_hash_table_insert(x->resolved, key, res);
  if (x->keep && raw_get(x, 'c', name)) {
    GPtrArray *a = x->keep->style_names;
    while (a->len <= res->id) g_ptr_array_add(a, NULL);
    if (!a->pdata[res->id]) a->pdata[res->id] = key;
  }
  return res;
}

static guint32 with_numfmt(Ctx *x, guint32 id, int kind) {
  static const char *codes[] = {NULL, "DD.MM.YYYY", "DD.MM.YYYY HH:MM", "HH:MM:SS", "0%", "#,##0.00"};
  const ShStyle *s = sh_book_get_style(x->book, id);
  if (s->numfmt || !kind) return id;
  guint64 key = ((guint64)id << 3) | kind;
  gpointer v;
  if (g_hash_table_lookup_extended(x->derived, &key, NULL, &v)) return GPOINTER_TO_UINT(v);
  ShStyle st;
  memcpy(&st, s, sizeof st);
  st.numfmt = sh_intern(x->book, codes[kind]);
  guint32 nid = sh_book_style(x->book, &st);
  g_hash_table_insert(x->derived, g_memdup2(&key, sizeof key), GUINT_TO_POINTER(nid));
  return nid;
}

static gboolean parse_date(const char *s, gboolean d1904, double *out) {
  int y, m, d, hh = 0, mm = 0;
  double ss = 0;
  if (!s || sscanf(s, "%d-%d-%d", &y, &m, &d) != 3 || y < 1 || y > 65535 || m < 1 || m > 12 || d < 1 || d > 31 || !g_date_valid_dmy(d, m, y)) return FALSE;
  const char *t = strchr(s, 'T');
  if (t) {
    sscanf(t + 1, "%d:%d", &hh, &mm);
    const char *sec = strchr(t + 1, ':');
    if (sec && (sec = strchr(sec + 1, ':'))) ss = g_ascii_strtod(sec + 1, NULL);
  }
  GDate a, b;
  g_date_clear(&a, 1);
  g_date_clear(&b, 1);
  g_date_set_dmy(&a, d, m, y);
  if (d1904) g_date_set_dmy(&b, 1, 1, 1904);
  else g_date_set_dmy(&b, 30, 12, 1899);
  *out = (double)g_date_days_between(&b, &a) + (hh * 3600 + mm * 60 + ss) / 86400.0;
  return TRUE;
}

static gboolean parse_duration(const char *s, double *out) {
  if (!s) return FALSE;
  double sign = 1, days = 0;
  if (*s == '-') { sign = -1; s++; }
  if (*s++ != 'P') return FALSE;
  gboolean time = FALSE;
  while (*s) {
    if (*s == 'T') { time = TRUE; s++; continue; }
    char *end;
    double v = g_ascii_strtod(s, &end);
    if (end == s) return FALSE;
    switch (*end) {
      case 'D': days += v; break;
      case 'H': days += v / 24; break;
      case 'M': days += time ? v / 1440 : v * 30; break;
      case 'S': days += v / 86400; break;
      case 'Y': days += v * 365; break;
      case 'W': days += v * 7; break;
      default: return FALSE;
    }
    s = end + 1;
  }
  *out = sign * days;
  return TRUE;
}

typedef struct {
  Ctx *x;
  GString *g;
  gboolean ws;
  ShRun base;
  GArray *runs;
  const char *href;
} TextAcc;

static void run_base(ShRun *r, const ShStyle *st) {
  memset(r, 0, sizeof *r);
  r->bold = st->bold; r->italic = st->italic; r->underline = st->underline; r->strike = st->strike;
  r->color = st->color;
}

static void run_overlay(Ctx *x, ShRun *r, char family, const char *name) {
  const Raw *chain[16];
  int n = 0;
  for (const char *nm = name; nm && *nm && n < 16;) {
    const Raw *w = raw_get(x, family, nm);
    if (!w) break;
    chain[n++] = w;
    nm = w->parent;
  }
  for (int i = n - 1; i >= 0; i--) {
    guint32 m = chain[i]->mask;
    const ShStyle *s = &chain[i]->st;
    if (m & M_BOLD) r->bold = s->bold;
    if (m & M_ITALIC) r->italic = s->italic;
    if (m & M_UNDER) r->underline = s->underline;
    if (m & M_STRIKE) r->strike = s->strike;
    if (m & M_COLOR) r->color = s->color;
    if (m & M_SIZE) r->size = s->size;
    if (m & M_FONT) r->font = s->font;
    if (m & M_SCRIPT) r->script = chain[i]->script;
  }
}

static void acc_add(TextAcc *t, const ShRun *cur, const char *s, gsize n) {
  if (!n) return;
  ShRun r = *cur;
  r.start = t->g->len;
  r.len = n;
  g_string_append_len(t->g, s, n);
  ShRun *last = t->runs->len ? &g_array_index(t->runs, ShRun, t->runs->len - 1) : NULL;
  if (last) {
    ShRun a = *last;
    a.start = r.start; a.len = r.len;
    if (a.bold == r.bold && a.italic == r.italic && a.underline == r.underline && a.strike == r.strike &&
        a.script == r.script && a.size == r.size && a.color == r.color && a.font == r.font) { last->len += n; return; }
  }
  g_array_append_val(t->runs, r);
}

static void acc_chars(TextAcc *t, const ShRun *cur, const char *s) {
  while (*s) {
    if (strchr(" \t\r\n", *s)) {
      if (!t->ws) acc_add(t, cur, " ", 1);
      t->ws = TRUE;
      s++;
      continue;
    }
    gsize n = strcspn(s, " \t\r\n");
    acc_add(t, cur, s, n);
    t->ws = FALSE;
    s += n;
  }
}

static void collect_text(TextAcc *t, xmlNodePtr n, const ShRun *cur, int depth) {
  if (depth > 32) return;
  for (xmlNodePtr c = n->children; c; c = c->next) {
    if (c->type == XML_TEXT_NODE || c->type == XML_CDATA_SECTION_NODE) {
      if (c->content) acc_chars(t, cur, (const char *)c->content);
    } else if (c->type == XML_ELEMENT_NODE) {
      const char *e = (const char *)c->name;
      if (!strcmp(e, "s")) {
        int k = CLAMP(attr_int(c, "c", 1), 1, 1000);
        while (k--) acc_add(t, cur, " ", 1);
        t->ws = FALSE;
      } else if (!strcmp(e, "tab")) { acc_add(t, cur, "\t", 1); t->ws = FALSE; }
      else if (!strcmp(e, "line-break")) { acc_add(t, cur, "\n", 1); t->ws = TRUE; }
      else if (!strcmp(e, "span")) {
        ShRun r = *cur;
        run_overlay(t->x, &r, 'x', attr(c, "style-name"));
        collect_text(t, c, &r, depth + 1);
      } else if (!strcmp(e, "a")) {
        if (!t->href) t->href = attr(c, "href");
        collect_text(t, c, cur, depth + 1);
      } else if (strcmp(e, "annotation") && strcmp(e, "note") && strcmp(e, "frame")) collect_text(t, c, cur, depth + 1);
    }
  }
}

static gboolean cell_text(TextAcc *t, xmlNodePtr cell) {
  gboolean any = FALSE;
  OD_XML_FOREACH(p, cell) {
    if (!od_xml_is(p, "p") && !od_xml_is(p, "h")) continue;
    if (any) acc_add(t, &t->base, "\n", 1);
    any = TRUE;
    ShRun r = t->base;
    run_overlay(t->x, &r, 'p', attr(p, "style-name"));
    t->ws = TRUE;
    gsize at = t->g->len;
    collect_text(t, p, &r, 0);
    if (t->ws && t->g->len > at && t->g->str[t->g->len - 1] == ' ') {
      ShRun *last = &g_array_index(t->runs, ShRun, t->runs->len - 1);
      g_string_truncate(t->g, t->g->len - 1);
      if (!--last->len) g_array_set_size(t->runs, t->runs->len - 1);
    }
  }
  return any;
}

static char *plain_text(Ctx *x, xmlNodePtr box) {
  TextAcc t = {x, g_string_new(NULL), TRUE, {0}, g_array_new(FALSE, FALSE, sizeof(ShRun)), NULL};
  cell_text(&t, box);
  OD_XML_FOREACH(c, box)
    if (od_xml_is(c, "list")) {
      char *s = od_xml_text(c);
      if (t.g->len) g_string_append_c(t.g, '\n');
      g_string_append(t.g, g_strstrip(s));
      g_free(s);
    }
  g_array_free(t.runs, TRUE);
  return g_string_free(t.g, FALSE);
}

static void use_add(GHashTable *t, GPtrArray *order, const char *key, int r1, int r2, int c1, int c2) {
  GArray *a = g_hash_table_lookup(t, key);
  if (!a) {
    a = g_array_new(FALSE, FALSE, sizeof(ShRange));
    char *k = g_strdup(key);
    g_hash_table_insert(t, k, a);
    g_ptr_array_add(order, k);
  }
  ShRange *last = a->len ? &g_array_index(a, ShRange, a->len - 1) : NULL;
  if (last && last->r1 == r1 && last->r2 == r2 && last->c2 + 1 == c1) { last->c2 = c2; return; }
  if (last && last->c1 == c1 && last->c2 == c2 && last->r2 + 1 == r1) { last->r2 = r2; return; }
  ShRange r = {r1, c1, r2, c2};
  g_array_append_val(a, r);
}

static int range_cmp(gconstpointer a, gconstpointer b) {
  const ShRange *x = a, *y = b;
  if (x->c1 != y->c1) return x->c1 - y->c1;
  if (x->c2 != y->c2) return x->c2 - y->c2;
  return x->r1 - y->r1;
}

static void ranges_join(GArray *a) {
  if (a->len < 2) return;
  g_array_sort(a, range_cmp);
  guint w = 0;
  for (guint i = 1; i < a->len; i++) {
    ShRange *d = &g_array_index(a, ShRange, w), *s = &g_array_index(a, ShRange, i);
    if (s->c1 == d->c1 && s->c2 == d->c2 && s->r1 <= d->r2 + 1) d->r2 = MAX(d->r2, s->r2);
    else g_array_index(a, ShRange, ++w) = *s;
  }
  g_array_set_size(a, w + 1);
}

static int call_args(const char *s, const char *name, char sep, char **out, int max) {
  gsize l = strlen(name);
  if (strncmp(s, name, l) || s[l] != '(') return -1;
  const char *p = s + l + 1, *a = p;
  int depth = 0, n = 0;
  gboolean q = FALSE, sq = FALSE;
  for (;; p++) {
    if (*p == '"' && !sq) q = !q;
    else if (*p == '\'' && !q) sq = !sq;
    if (*p && (q || sq)) continue;
    if (*p == '(' || *p == '{' || *p == '[') depth++;
    gboolean end = !*p || (*p == ')' && !depth);
    if (end || (*p == sep && !depth)) {
      if (n < max && (p > a || n || !end)) out[n++] = g_strstrip(g_strndup(a, p - a));
      a = p + 1;
      if (end) return n;
    }
    if ((*p == ')' || *p == '}' || *p == ']') && depth) depth--;
  }
}

static gboolean comparison(const char *s, ShOp *op, const char **rest) {
  static const struct { const char *t; ShOp op; } ops[] = {
    {"<=", SH_OP_LE}, {">=", SH_OP_GE}, {"!=", SH_OP_NE}, {"<>", SH_OP_NE}, {"=", SH_OP_EQ}, {"<", SH_OP_LT}, {">", SH_OP_GT}};
  for (guint i = 0; i < G_N_ELEMENTS(ops); i++)
    if (g_str_has_prefix(s, ops[i].t)) { *op = ops[i].op; *rest = s + strlen(ops[i].t); return TRUE; }
  return FALSE;
}

static char *expr_in(const char *s) { return s && *s ? ods_formula_in(s, TRUE) : NULL; }

static gboolean content_test(const char *s, const char *fn, ShOp *op, char **f) {
  char *a[2] = {NULL, NULL};
  char buf[64];
  gsize l = strlen(fn);
  const char *rest;
  for (int neg = 0; neg < 2; neg++) {
    g_snprintf(buf, sizeof buf, "%s-is-%sbetween", fn, neg ? "not-" : "");
    int n = call_args(s, buf, ',', a, 2);
    if (n < 0) continue;
    if (n < 2 && !a[1]) { g_free(a[0]); a[0] = NULL; n = call_args(s, buf, ';', a, 2); }
    *op = neg ? SH_OP_NOT_BETWEEN : SH_OP_BETWEEN;
    f[0] = expr_in(a[0]); f[1] = n > 1 ? expr_in(a[1]) : NULL;
    g_free(a[0]); g_free(a[1]);
    return f[0] && f[1];
  }
  if (strncmp(s, fn, l) || strncmp(s + l, "()", 2)) return FALSE;
  s += l + 2;
  while (*s == ' ') s++;
  if (!comparison(s, op, &rest)) return FALSE;
  f[0] = expr_in(rest);
  return f[0] != NULL;
}

static const char *skip_ns(const char *s) {
  const char *p = s;
  while (g_ascii_isalnum(*p) || *p == '_') p++;
  return *p == ':' ? p + 1 : s;
}

static gboolean bool_attr(xmlNodePtr n, const char *name, gboolean def) {
  const char *v = attr(n, name);
  return v ? !strcmp(v, "true") : def;
}

static void parse_validation(Ctx *x, xmlNodePtr n) {
  const char *name = attr(n, "name"), *cond = attr(n, "condition");
  if (!name) return;
  Valid *v = g_new0(Valid, 1);
  OdsRef base;
  const char *ba = attr(n, "base-cell-address");
  if (ba && ods_ref_parse(ba, -1, &base)) { v->br = MAX(base.r[0], 0); v->bc = MAX(base.c[0], 0); ods_ref_clear(&base); }
  v->allow_blank = bool_attr(n, "allow-empty-cell", TRUE);
  v->no_dropdown = attr_is(n, "display-list", "none");
  if (cond) {
    const char *s = skip_ns(cond), *and = strstr(s, " and ");
    static const struct { const char *t; ShValidType v; } kinds[] = {
      {"cell-content-is-whole-number()", SH_DV_WHOLE}, {"cell-content-is-decimal-number()", SH_DV_DECIMAL},
      {"cell-content-is-date()", SH_DV_DATE}, {"cell-content-is-time()", SH_DV_TIME}};
    for (guint i = 0; i < G_N_ELEMENTS(kinds); i++)
      if (g_str_has_prefix(s, kinds[i].t)) {
        v->type = kinds[i].v;
        const char *t = s + strlen(kinds[i].t);
        while (*t == ' ') t++;
        if (and && t == and + 1) { t += 3; while (*t == ' ') t++; }
        if (!content_test(t, "cell-content", &v->op, v->f)) {
          g_free(v->f[0]); g_free(v->f[1]);
          v->op = SH_OP_GE;
          v->f[0] = g_strdup(v->type == SH_DV_WHOLE || v->type == SH_DV_DECIMAL ? "-1E+300" : "0");
          v->f[1] = NULL;
        }
        break;
      }
    char *a[1] = {NULL}, *items[512];
    if (v->type == SH_DV_ANY && content_test(s, "cell-content-text-length", &v->op, v->f)) v->type = SH_DV_LENGTH;
    else if (v->type == SH_DV_ANY && g_str_has_prefix(s, "cell-content-is-in-list(")) {
      v->type = SH_DV_LIST;
      int k = call_args(s, "cell-content-is-in-list", ';', items, G_N_ELEMENTS(items));
      if (k == 1 && items[0][0] != '"' && !g_ascii_isdigit(items[0][0])) v->f[0] = expr_in(items[0]);
      else {
        GString *g = g_string_new("\"");
        for (int i = 0; i < k; i++) {
          char *t = items[i];
          gsize l = strlen(t);
          if (i) g_string_append_c(g, ',');
          if (l >= 2 && *t == '"' && t[l - 1] == '"') { t[l - 1] = 0; t++; }
          g_string_append(g, t);
        }
        g_string_append_c(g, '"');
        v->f[0] = g_string_free(g, FALSE);
      }
      for (int i = 0; i < k; i++) g_free(items[i]);
    } else if (v->type == SH_DV_ANY && call_args(s, "is-true-formula", '\0', a, 1) == 1) {
      v->type = SH_DV_CUSTOM;
      v->f[0] = expr_in(a[0]);
      g_free(a[0]);
    }
  }
  OD_XML_FOREACH(m, n) {
    if (od_xml_is(m, "error-message")) {
      v->show_error = bool_attr(m, "display", FALSE);
      v->error_title = g_strdup(attr(m, "title"));
      v->error = plain_text(x, m);
      v->error_style = attr_is(m, "message-type", "warning") ? 1 : attr_is(m, "message-type", "information") ? 2 : 0;
    } else if (od_xml_is(m, "help-message")) {
      v->show_prompt = bool_attr(m, "display", FALSE);
      v->prompt_title = g_strdup(attr(m, "title"));
      v->prompt = plain_text(x, m);
    }
  }
  g_hash_table_replace(x->valids, g_strdup(name), v);
}

static void style_dxf(Ctx *x, const char *name, ShDxf *d) {
  const Raw *chain[16];
  int n = 0;
  for (const char *nm = name; nm && strcmp(nm, "Default") && n < 16;) {
    const Raw *r = raw_get(x, 'c', nm);
    if (!r) break;
    chain[n++] = r;
    nm = r->parent;
  }
  const char *data = NULL;
  for (int i = n - 1; i >= 0; i--) {
    const Raw *r = chain[i];
    guint32 m = r->mask;
    if (m & M_COLOR) { d->color = r->st.color; d->mask |= SH_DX_COLOR; }
    if (m & M_FILL) { d->fill = r->st.fill; d->mask |= SH_DX_FILL; }
    if (m & M_BOLD) { d->bold = r->st.bold; d->mask |= SH_DX_BOLD; }
    if (m & M_ITALIC) { d->italic = r->st.italic; d->mask |= SH_DX_ITALIC; }
    if (m & M_UNDER) { d->underline = r->st.underline; d->mask |= SH_DX_UNDERLINE; }
    if (m & M_STRIKE) { d->strike = r->st.strike; d->mask |= SH_DX_STRIKE; }
    for (int k = 0; k < 4; k++)
      if (m & (M_BORDER << k)) { d->border[k] = r->st.border[k]; d->bcolor[k] = r->st.bcolor[k]; d->mask |= SH_DX_BORDER; }
    if (r->data_style) data = r->data_style;
  }
  if (data) {
    d->numfmt = g_strdup(numfmt_get(x, data));
    if (d->numfmt) d->mask |= SH_DX_NUMFMT;
  }
}

static void offset_formulas(char **f, int n, const GArray *ranges, int br, int bc) {
  int r0, c0;
  sh_ranges_origin(ranges, &r0, &c0);
  if (r0 == br && c0 == bc) return;
  for (int i = 0; i < n; i++)
    if (f[i] && *f[i] != '"') {
      char *t = sh_formula_offset(f[i], r0 - br, c0 - bc);
      if (t) { g_free(f[i]); f[i] = t; }
    }
}

static gboolean string_is_single(const char *s) {
  for (const char *p = s + 1; *p; p++)
    if (*p == '"') { if (p[1] != '"') return !p[1]; p++; }
  return FALSE;
}

static void text_rule(ShCond *c, const char *arg, int r0, int c0) {
  gsize l = strlen(arg);
  if (l >= 2 && *arg == '"' && arg[l - 1] == '"' && string_is_single(arg)) {
    GString *g = g_string_new(NULL);
    for (const char *p = arg + 1; p < arg + l - 1; p++) { if (*p == '"' && p[1] == '"') p++; g_string_append_c(g, *p); }
    c->text = g_string_free(g, FALSE);
    return;
  }
  char *e = expr_in(arg), *cell = sh_ref_name(r0, c0);
  if (e) {
    switch (c->type) {
    case SH_CF_BEGINS: c->f[0] = g_strdup_printf("LEFT(%s,LEN(%s))=%s", cell, e, e); break;
    case SH_CF_ENDS: c->f[0] = g_strdup_printf("RIGHT(%s,LEN(%s))=%s", cell, e, e); break;
    case SH_CF_NOT_CONTAINS: c->f[0] = g_strdup_printf("ISERROR(SEARCH(%s,%s))", e, cell); break;
    default: c->f[0] = g_strdup_printf("NOT(ISERROR(SEARCH(%s,%s)))", e, cell);
    }
    c->type = SH_CF_EXPRESSION;
  }
  g_free(e); g_free(cell);
}

static gboolean cond_value(ShCond *c, const char *v, int br, int bc) {
  static const struct { const char *t; ShCondType type; gboolean pct, bottom, below, equal; } words[] = {
    {"duplicate", SH_CF_DUPLICATE}, {"unique", SH_CF_UNIQUE},
    {"above-average", SH_CF_ABOVE_AVERAGE}, {"below-average", SH_CF_ABOVE_AVERAGE, 0, 0, 1, 0},
    {"above-equal-average", SH_CF_ABOVE_AVERAGE, 0, 0, 0, 1}, {"below-equal-average", SH_CF_ABOVE_AVERAGE, 0, 0, 1, 1},
    {"is-error", SH_CF_ERRORS}, {"is-no-error", SH_CF_NOT_ERRORS},
    {"top-elements(", SH_CF_TOP10}, {"bottom-elements(", SH_CF_TOP10, 0, 1},
    {"top-percent(", SH_CF_TOP10, 1, 0}, {"bottom-percent(", SH_CF_TOP10, 1, 1},
    {"begins-with(", SH_CF_BEGINS}, {"ends-with(", SH_CF_ENDS}, {"contains-text(", SH_CF_CONTAINS}, {"not-contains-text(", SH_CF_NOT_CONTAINS},
  };
  while (*v == ' ') v++;
  char *a[2] = {NULL, NULL};
  int r0, c0;
  sh_ranges_origin(c->ranges, &r0, &c0);
  if (call_args(v, "between", ',', a, 2) == 2 || call_args(v, "not-between", ',', a, 2) == 2) {
    c->type = SH_CF_CELL_IS;
    c->op = *v == 'n' ? SH_OP_NOT_BETWEEN : SH_OP_BETWEEN;
    c->f[0] = expr_in(a[0]); c->f[1] = expr_in(a[1]);
    g_free(a[0]); g_free(a[1]);
    offset_formulas(c->f, 2, c->ranges, br, bc);
    return c->f[0] && c->f[1];
  }
  g_free(a[0]);
  if (call_args(v, "formula-is", '\0', a, 1) == 1) {
    c->type = SH_CF_EXPRESSION;
    c->f[0] = expr_in(a[0]);
    g_free(a[0]);
    offset_formulas(c->f, 1, c->ranges, br, bc);
    return c->f[0] != NULL;
  }
  const char *rest;
  if (comparison(v, &c->op, &rest)) {
    c->type = SH_CF_CELL_IS;
    c->f[0] = expr_in(rest);
    offset_formulas(c->f, 1, c->ranges, br, bc);
    return c->f[0] != NULL;
  }
  for (guint i = 0; i < G_N_ELEMENTS(words); i++) {
    gsize l = strlen(words[i].t);
    if (strncmp(v, words[i].t, l)) continue;
    c->type = words[i].type;
    c->percent = words[i].pct; c->bottom = words[i].bottom; c->below = words[i].below; c->equal = words[i].equal;
    if (c->type == SH_CF_TOP10) c->rank = CLAMP(atoi(v + l), 1, 1000000);
    if (words[i].t[l - 1] == '(' && c->type != SH_CF_TOP10) {
      char *name = g_strndup(words[i].t, l - 1);
      if (call_args(v, name, '\0', a, 1) == 1) { text_rule(c, a[0], br, bc); offset_formulas(c->f, 1, c->ranges, br, bc); g_free(a[0]); }
      g_free(name);
      return c->text || c->f[0];
    }
    return TRUE;
  }
  return FALSE;
}

static const struct { const char *ods, *ooxml; } periods[] = {
  {"today", "today"}, {"yesterday", "yesterday"}, {"tomorrow", "tomorrow"}, {"last-7-days", "last7Days"},
  {"this-week", "thisWeek"}, {"last-week", "lastWeek"}, {"next-week", "nextWeek"}, {"this-month", "thisMonth"},
  {"last-month", "lastMonth"}, {"next-month", "nextMonth"}, {"this-year", "thisYear"}, {"last-year", "lastYear"}, {"next-year", "nextYear"},
};

static void cfvo_in(ShCfvo *o, xmlNodePtr n) {
  static const char *const types[] = {"minimum", "maximum", "number", "percent", "percentile", "formula", "auto-minimum", "auto-maximum"};
  const char *t = attr(n, "type"), *v = attr(n, "value");
  o->type = SH_V_NUM;
  for (guint i = 0; t && i < G_N_ELEMENTS(types); i++) if (!strcmp(t, types[i])) o->type = (ShCfvoType)i;
  if (o->type == SH_V_FORMULA) o->val = expr_in(v);
  else if (o->type != SH_V_MIN && o->type != SH_V_MAX && o->type != SH_V_AUTO_MIN && o->type != SH_V_AUTO_MAX) o->val = g_strdup(v ? v : "0");
}

static void parse_conds(Ctx *x, xmlNodePtr box) {
  int elem = -1;
  x->new_conds = TRUE;
  OD_XML_FOREACH(cf, box) {
    if (!od_xml_is(cf, "conditional-format")) continue;
    elem++;
    GArray *ranges = g_array_new(FALSE, FALSE, sizeof(ShRange));
    char **list = ods_addr_split(attr(cf, "target-range-address"));
    for (char **p = list; *p; p++) {
      OdsRef r;
      if (!ods_ref_parse(*p, -1, &r)) continue;
      ShRange g = ods_ref_range(&r);
      g_array_append_val(ranges, g);
      ods_ref_clear(&r);
    }
    g_strfreev(list);
    OD_XML_FOREACH(e, cf) {
      if (!ranges->len) break;
      ShCond *c = sh_cond_new(x->sh->x, SH_CF_EXPRESSION);
      g_array_append_vals(c->ranges, ranges->data, ranges->len);
      gboolean ok = FALSE;
      if (od_xml_is(e, "condition")) {
        int br, bc;
        OdsRef b;
        sh_ranges_origin(ranges, &br, &bc);
        const char *ba = attr(e, "base-cell-address"), *v = attr(e, "value");
        if (ba && ods_ref_parse(ba, -1, &b)) { br = MAX(b.r[0], 0); bc = MAX(b.c[0], 0); ods_ref_clear(&b); }
        ok = v && cond_value(c, v, br, bc);
        style_dxf(x, attr(e, "apply-style-name"), &c->dxf);
        for (xmlNodePtr nx = od_xml_next(e, NULL); nx; nx = od_xml_next(nx, NULL)) if (od_xml_is(nx, "condition")) c->stop = TRUE;
      } else if (od_xml_is(e, "date-is")) {
        const char *d = attr(e, "date");
        c->type = SH_CF_TIME_PERIOD;
        for (guint i = 0; d && i < G_N_ELEMENTS(periods); i++) if (!strcmp(d, periods[i].ods)) c->text = g_strdup(periods[i].ooxml);
        style_dxf(x, attr(e, "style"), &c->dxf);
        ok = c->text != NULL;
      } else if (od_xml_is(e, "color-scale") || od_xml_is(e, "data-bar") || od_xml_is(e, "icon-set")) {
        c->type = od_xml_is(e, "color-scale") ? SH_CF_COLOR_SCALE : od_xml_is(e, "data-bar") ? SH_CF_DATA_BAR : SH_CF_ICON_SET;
        OD_XML_FOREACH(n, e) {
          if (c->n_cfvo >= 5 || (!od_xml_is(n, "color-scale-entry") && !od_xml_is(n, "formatting-entry"))) continue;
          if (c->type == SH_CF_COLOR_SCALE) c->colors[c->n_cfvo] = parse_color(attr(n, "color"));
          cfvo_in(&c->cfvo[c->n_cfvo++], n);
        }
        ok = c->n_cfvo >= 2;
        if (c->type == SH_CF_DATA_BAR) {
          c->colors[0] = parse_color(attr(e, "positive-color"));
          c->colors[1] = parse_color(attr(e, "negative-color"));
          c->bar_solid = attr_is(e, "gradient", "false");
          c->bar_axis_mid = attr_is(e, "axis-position", "middle");
          c->bar_no_axis = attr_is(e, "axis-position", "none");
          c->bar_min_len = CLAMP(attr_int(e, "min-length", 0), 0, 100);
          c->bar_max_len = CLAMP(attr_int(e, "max-length", 100), 0, 100);
        } else if (c->type == SH_CF_ICON_SET) {
          c->icons = g_strdup(attr(e, "icon-set-type"));
          c->reverse = attr_is(e, "reverse", "true");
          ok = ok && c->icons;
        }
        c->hide_value = attr_is(e, "show-value", "false");
      }
      if (!ok) { g_ptr_array_set_size(x->sh->x->conds, x->sh->x->conds->len - 1); continue; }
      c->priority = ++x->cond_prio;
      if (x->sk) g_array_append_val(x->sk->cond_elem, elem);
    }
    g_array_free(ranges, TRUE);
  }
}

static void map_conds(Ctx *x) {
  for (guint i = 0; i < x->map_order->len; i++) {
    const char *name = x->map_order->pdata[i];
    GArray *ranges = g_hash_table_lookup(x->map_use, name);
    const Raw *raw = raw_get(x, 'c', name);
    if (!raw || !raw->maps) continue;
    ranges_join(ranges);
    for (guint k = 0; k + 2 < raw->maps->len; k += 3) {
      const char *cond = skip_ns(raw->maps->pdata[k]);
      ShCond *c = sh_cond_new(x->sh->x, SH_CF_CELL_IS);
      g_array_append_vals(c->ranges, ranges->data, ranges->len);
      int br, bc;
      sh_ranges_origin(ranges, &br, &bc);
      OdsRef b;
      if (ods_ref_parse(raw->maps->pdata[k + 2], -1, &b)) { br = MAX(b.r[0], 0); bc = MAX(b.c[0], 0); ods_ref_clear(&b); }
      char *a[1] = {NULL};
      gboolean ok = content_test(cond, "cell-content", &c->op, c->f);
      if (!ok && call_args(cond, "is-true-formula", '\0', a, 1) == 1) {
        c->type = SH_CF_EXPRESSION;
        c->f[0] = expr_in(a[0]);
        g_free(a[0]);
        ok = c->f[0] != NULL;
      }
      if (!ok) { g_ptr_array_set_size(x->sh->x->conds, x->sh->x->conds->len - 1); continue; }
      offset_formulas(c->f, 2, c->ranges, br, bc);
      style_dxf(x, raw->maps->pdata[k + 1], &c->dxf);
      c->stop = TRUE;
      c->priority = ++x->cond_prio;
      int e = -1;
      if (x->sk) g_array_append_val(x->sk->cond_elem, e);
    }
  }
}

static const char *sniff_mime(GBytes *b) {
  gsize n;
  const guint8 *d = g_bytes_get_data(b, &n);
  if (n > 8 && !memcmp(d, "\x89PNG", 4)) return "image/png";
  if (n > 3 && !memcmp(d, "\xFF\xD8\xFF", 3)) return "image/jpeg";
  if (n > 6 && !memcmp(d, "GIF8", 4)) return "image/gif";
  if (n > 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4)) return "image/webp";
  if (n > 2 && !memcmp(d, "BM", 2)) return "image/bmp";
  if (n > 4 && (!memcmp(d, "II*\0", 4) || !memcmp(d, "MM\0*", 4))) return "image/tiff";
  if (od_emf_is(d, n)) return n > 44 && !memcmp(d + 40, " EMF", 4) ? "image/x-emf" : "image/x-wmf";
  char *head = g_strndup((const char *)d, MIN(n, (gsize)512));
  gboolean svg = strstr(head, "<svg") != NULL;
  g_free(head);
  return svg ? "image/svg+xml" : NULL;
}

static ShMedia *media_get(Ctx *x, const char *href) {
  if (!href) return NULL;
  if (!strncmp(href, "./", 2)) href += 2;
  ShMedia *m = g_hash_table_lookup(x->media, href);
  if (m) return m;
  GBytes *b = ods_pkg_get(x->pkg, href);
  const char *mime = b ? sniff_mime(b) : NULL;
  if (!mime) return NULL;
  m = sh_media_new(b, mime);
  g_hash_table_insert(x->media, g_strdup(href), m);
  return m;
}

static const char *const shape_names[][2] = {
  {"rectangle", "rect"}, {"ellipse", "ellipse"}, {"round-rectangle", "roundRect"}, {"isosceles-triangle", "triangle"},
  {"diamond", "diamond"}, {"right-arrow", "rightArrow"}, {"left-arrow", "leftArrow"}, {"up-arrow", "upArrow"}, {"down-arrow", "downArrow"},
  {"hexagon", "hexagon"}, {"parallelogram", "parallelogram"}, {"right-triangle", "rtTriangle"}, {"line", "line"},
};

static void load_shape(Ctx *x, xmlNodePtr n, int r, int c) {
  const char *e = (const char *)n->name;
  if (!strcmp(e, "a") && od_xml_child(n, NULL)) n = od_xml_child(n, NULL);
  ShObject ob = {0};
  ShMedia *chart = NULL;
  char *text = NULL;
  xmlNodePtr tb = n;
  e = (const char *)n->name;
  if (!strcmp(e, "frame")) {
    xmlNodePtr img = od_xml_child(n, "image"), obj = od_xml_child(n, "object"), box = od_xml_child(n, "text-box");
    if (obj) {
      const char *href = attr(obj, "href");
      if (href) {
        char *dir = g_strdup(g_str_has_prefix(href, "./") ? href + 2 : href);
        gsize l = strlen(dir);
        if (l && dir[l - 1] == '/') dir[l - 1] = 0;
        GBytes *xml = ods_chart_to_drawingml(x->pkg, dir);
        if (xml) { chart = sh_media_new(xml, "application/vnd.openxmlformats-officedocument.drawingml.chart+xml"); g_bytes_unref(xml); }
        g_free(dir);
      }
      if (chart) { ob.kind = SH_OBJ_CHART; ob.media = chart; }
    }
    if (!ob.media && (ob.media = media_get(x, img ? attr(img, "href") : NULL))) ob.kind = SH_OBJ_IMAGE;
    if (!ob.media && !obj && box) { ob.kind = SH_OBJ_SHAPE; ob.geom = "rect"; tb = box; }
  } else if (!strcmp(e, "rect")) { ob.kind = SH_OBJ_SHAPE; ob.geom = attr(n, "corner-radius") ? "roundRect" : "rect"; }
  else if (!strcmp(e, "ellipse") || !strcmp(e, "circle")) { ob.kind = SH_OBJ_SHAPE; ob.geom = "ellipse"; }
  else if (!strcmp(e, "line")) { ob.kind = SH_OBJ_SHAPE; ob.geom = "line"; }
  else if (!strcmp(e, "custom-shape")) {
    const char *t = attr(od_xml_child(n, "enhanced-geometry"), "type");
    for (guint i = 0; t && i < G_N_ELEMENTS(shape_names); i++)
      if (!strcmp(t, shape_names[i][0]) || (g_str_has_prefix(t, "ooxml-") && !strcmp(t + 6, shape_names[i][1]))) ob.geom = (char *)shape_names[i][1];
    if (ob.geom) ob.kind = SH_OBJ_SHAPE;
  }
  gboolean known = ob.media || ob.geom;
  double px = ods_length_signed(attr(n, "x")), py = ods_length_signed(attr(n, "y"));
  ob.w = length_px(attr(n, "width"));
  ob.h = length_px(attr(n, "height"));
  if (!strcmp(e, "line")) {
    double x1 = ods_length_signed(attr(n, "x1")), y1 = ods_length_signed(attr(n, "y1"));
    double x2 = ods_length_signed(attr(n, "x2")), y2 = ods_length_signed(attr(n, "y2"));
    px = MIN(x1, x2); py = MIN(y1, y2);
    ob.w = fabs(x2 - x1); ob.h = fabs(y2 - y1);
    ob.flip_h = x2 < x1; ob.flip_v = y2 < y1;
  }
  const char *tr = attr(n, "transform");
  if (tr && !strstr(tr, "matrix") && !strstr(tr, "skew") && !strstr(tr, "scale")) {
    double a = 0, tx = 0, ty = 0;
    const char *p = strstr(tr, "rotate"), *t = strstr(tr, "translate");
    if (p && (p = strchr(p, '('))) a = g_ascii_strtod(p + 1, NULL);
    if (t && (t = strchr(t, '('))) {
      t++;
      while (*t == ' ') t++;
      tx = ods_length_signed(t);
      const char *s = t + strcspn(t, " ,)");
      while (*s == ' ' || *s == ',') s++;
      ty = ods_length_signed(s);
    }
    double cx = ob.w / 2 * cos(a) + ob.h / 2 * sin(a) + tx, cy = -ob.w / 2 * sin(a) + ob.h / 2 * cos(a) + ty;
    px = cx - ob.w / 2; py = cy - ob.h / 2;
    ob.rotation = -a * 180 / G_PI;
    if (ob.rotation < 0) ob.rotation += 360;
    if (ob.rotation < 0.01 || ob.rotation > 359.99) ob.rotation = 0;
  } else if (tr) known = FALSE;
  if (ob.w <= 0 && ob.h <= 0) known = FALSE;
  OdsShape *sp = NULL;
  OdsRef to;
  const char *ea = attr_ns(n, "end-cell-address", NS_TABLE);
  gboolean two = ea && r >= 0 && !ob.rotation && ods_ref_parse(ea, -1, &to);
  if (x->sk) {
    sp = g_new0(OdsShape, 1);
    sp->r = r; sp->c = c; sp->obj = -1;
    GString *g = g_string_new(NULL);
    ods_dump(g, !strcmp((const char *)n->parent->name, "a") ? n->parent : n, NULL, NULL);
    sp->xml = g_string_free(g, FALSE);
    g_ptr_array_add(x->sk->shapes, sp);
  }
  if (known) {
    ShObject *o = sh_object_new(x->sh->x, ob.kind);
    if (sp) sp->obj = x->sh->x->objects->len - 1;
    o->media = ob.kind == SH_OBJ_CHART ? chart : sh_media_ref(ob.media);
    chart = NULL;
    o->w = ob.w; o->h = ob.h;
    o->rotation = ob.rotation; o->flip_h = ob.flip_h; o->flip_v = ob.flip_v;
    if (r < 0) { o->anchor = SH_ANCHOR_ABS; o->edit_as = 2; }
    else {
      o->anchor = two ? SH_ANCHOR_TWO : SH_ANCHOR_ONE;
      o->edit_as = two ? 0 : 1;
      o->r1 = r; o->c1 = c;
      if (two) {
        o->r2 = MAX(to.r[0], 0); o->c2 = MAX(to.c[0], 0);
        o->dx2 = MAX(ods_length_signed(attr(n, "end-x")), 0); o->dy2 = MAX(ods_length_signed(attr(n, "end-y")), 0);
      }
    }
    o->dx1 = px; o->dy1 = py;
    o->index = x->obj_index;
    const char *gs = attr(n, "style-name");
    const Raw *chain = raw_get(x, 'g', gs);
    const char *mirror = NULL;
    for (int k = 0; chain && k < 16 && !mirror; k++) { mirror = chain->data_style; chain = raw_get(x, 'g', chain->parent); }
    if (mirror && o->kind == SH_OBJ_IMAGE) { o->flip_h = strstr(mirror, "horizontal") != NULL; o->flip_v = strstr(mirror, "vertical") != NULL; }
    if (o->kind == SH_OBJ_SHAPE) {
      o->geom = g_strdup(ob.geom);
      gboolean box = tb != n;
      gboolean hf = FALSE, hl = FALSE;
      o->fill = box || !strcmp(o->geom, "line") ? 0 : SH_RGB(0x729FCF);
      o->line = box ? 0 : SH_RGB(0x3465A4);
      o->line_w = 1;
      for (const char *nm = gs; nm;) {
        const Raw *w = raw_get(x, 'g', nm);
        if (!w) break;
        if (!hf && (w->mask & M_GFILL)) { o->fill = w->gfill; hf = TRUE; }
        if (!hl && (w->mask & M_GLINE)) { o->line = w->gline; if (w->gline_w > 0) o->line_w = w->gline_w; hl = TRUE; }
        nm = streq(w->parent, nm) ? NULL : w->parent;
      }
      text = plain_text(x, tb);
      if (text && *text) {
        ShRun run = {0};
        xmlNodePtr p = od_xml_child(tb, "p");
        run_overlay(x, &run, 'g', gs);
        run_overlay(x, &run, 'p', attr(n, "text-style-name"));
        run_overlay(x, &run, 'p', attr(p, "style-name"));
        run_overlay(x, &run, 'x', attr(od_xml_child(p, "span"), "style-name"));
        o->text = text;
        text = NULL;
        o->text_color = run.color;
        o->text_size = run.size;
        o->text_bold = run.bold;
        const Raw *pr = raw_get(x, 'p', attr(p, "style-name"));
        o->text_center = pr && (pr->mask & M_HALIGN) && pr->st.halign == SH_HA_CENTER;
      }
    }
  }
  x->obj_index++;
  if (two) ods_ref_clear(&to);
  if (chart) sh_media_unref(chart);
  g_free(text);
}

static gboolean is_shape(xmlNodePtr n) {
  return n->ns && n->ns->href && (strstr((const char *)n->ns->href, ":drawing:") || strstr((const char *)n->ns->href, ":dr3d:"));
}

static void normalize_anchor(ShSheet *sh, int *idx, double *off, gboolean rows) {
  int max = (rows ? SH_MAX_ROWS : SH_MAX_COLS) - 1;
  for (int guard = 0; guard < 20000; guard++) {
    double sz = rows ? sh_row_height(sh, *idx) : sh_col_width(sh, *idx);
    if (*off < 0 && *idx > 0) { (*idx)--; *off += rows ? sh_row_height(sh, *idx) : sh_col_width(sh, *idx); }
    else if (*off >= sz && *idx < max) { *off -= sz; (*idx)++; }
    else break;
  }
  if (*off < 0) *off = 0;
}

static const ColBlk *col_at(Ctx *x, int c) {
  GArray *a = x->colblk;
  int lo = 0, hi = (int)a->len - 1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    const ColBlk *b = &g_array_index(a, ColBlk, mid);
    if (c < b->start) hi = mid - 1;
    else if (c >= b->start + b->count) lo = mid + 1;
    else return b;
  }
  return NULL;
}

static void fill_style(Ctx *x, int r1, int r2, int c1, int c2, guint32 id) {
  for (int r = r1; r <= r2; r++)
    for (int c = c1; c <= c2; c++) {
      if (!x->budget) return;
      if (sh_cell(x->sh, r, c)) continue;
      sh_cell_ensure(x->sh, r, c)->style = id;
      x->budget--;
    }
}

static gboolean bounded(int r1, int r2, int c1, int c2) {
  return r2 - r1 < BOUNDED_ROWS && c2 - c1 < BOUNDED_COLS && (r2 - r1 + 1) * (c2 - c1 + 1) <= BOUNDED_AREA;
}

static void add_run(Ctx *x, int r1, int r2, int c1, int c2, guint32 id, gboolean visible) {
  if (visible && bounded(r1, r2, c1, c2)) {
    fill_style(x, r1, r2, c1, c2, id);
    x->smax_r = MAX(x->smax_r, r2 + 1);
    x->smax_c = MAX(x->smax_c, c2 + 1);
  } else {
    Run run = {r1, r2, c1, c2, id, visible};
    g_array_append_val(x->runs, run);
  }
}

static gboolean style_visible(Ctx *x, guint32 id) {
  const ShStyle *s = sh_book_get_style(x->book, id);
  return s->fill || s->border[0] || s->border[1] || s->border[2] || s->border[3];
}

static void empty_run(Ctx *x, int r1, int r2, int c1, int c2, guint32 id, guint32 row_id) {
  for (int k = c1; k <= c2;) {
    const ColBlk *cb = row_id ? NULL : col_at(x, k);
    int end = cb ? MIN(c2, cb->start + cb->count - 1) : c2;
    guint32 inherited = row_id ? row_id : cb ? cb->style : 0;
    if (id != inherited) add_run(x, r1, r2, k, end, id, style_visible(x, id) || style_visible(x, inherited));
    k = end + 1;
  }
}

static void use_free(gpointer a) { g_array_free(a, TRUE); }

static void sheet_begin(Ctx *x, xmlTextReaderPtr rd) {
  xmlChar *name = xmlTextReaderGetAttributeNs(rd, BAD_CAST "name", BAD_CAST NS_TABLE);
  xmlChar *style = xmlTextReaderGetAttributeNs(rd, BAD_CAST "style-name", BAD_CAST NS_TABLE);
  xmlChar *print = xmlTextReaderGetAttributeNs(rd, BAD_CAST "print-ranges", BAD_CAST NS_TABLE);
  char *fallback = g_strdup_printf(_("Лист%u"), x->book->sheets->len + 1);
  x->sh = sh_book_add_sheet(x->book, name && *name ? (const char *)name : fallback);
  const Raw *ts = raw_get(x, 't', (const char *)style);
  if (ts) { x->sh->hidden = ts->hidden; x->sh->tab_color = ts->tab; }
  const ShPaper *pg = g_hash_table_lookup(x->pages, ts && ts->master ? ts->master : "Default");
  if (!pg && x->first_page) pg = g_hash_table_lookup(x->pages, x->first_page);
  if (pg) {
    ShPaper *d = &x->sh->paper;
    d->scale = pg->scale; d->fit = pg->fit; d->fit_w = pg->fit_w; d->fit_h = pg->fit_h;
    d->grid = pg->grid; d->hcenter = pg->hcenter; d->vcenter = pg->vcenter;
    d->size = pg->size; d->orient = pg->orient; d->has_margins = pg->has_margins;
    memcpy(d->margin, pg->margin, sizeof d->margin);
  }
  if (print && *print) {
    GString *g = g_string_new(NULL);
    char **v = ods_addr_split((const char *)print);
    for (char **p = v; *p; p++) {
      char *b = g_strdup_printf("[%s]", *p), *f = ods_formula_in(b, FALSE);
      if (f) {
        if (g->len) g_string_append_c(g, ',');
        char **ab = g_strsplit(f, "!", 2);
        ShRange r;
        if (ab[0] && ab[1] && sh_parse_range(ab[1], &r)) {
          char c1[8], c2[8];
          sh_col_name(r.c1, c1); sh_col_name(r.c2, c2);
          g_string_append_printf(g, "%s!$%s$%d:$%s$%d", ab[0], c1, r.r1 + 1, c2, r.r2 + 1);
        } else g_string_append(g, f);
        g_strfreev(ab);
      }
      g_free(b); g_free(f);
    }
    g_strfreev(v);
    if (g->len) sh_name_add(x->book->names, "_xlnm.Print_Area", g->str, x->book->sheets->len - 1);
    g_string_free(g, TRUE);
  }
  g_free(fallback);
  xmlFree(name);
  xmlFree(style);
  xmlFree(print);
  x->row = 0;
  x->max_r = x->max_c = x->smax_r = x->smax_c = 0;
  x->obj_index = 0;
  x->new_conds = FALSE;
  memset(&x->rn, 0, sizeof x->rn);
  memset(&x->cn, 0, sizeof x->cn);
  x->rn.hdr1 = x->cn.hdr1 = -1;
  g_array_set_size(x->rowblk, 0);
  g_array_set_size(x->colblk, 0);
  g_array_set_size(x->runs, 0);
  g_array_set_size(x->row_marks, 0);
  g_array_set_size(x->col_marks, 0);
  x->valid_use = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, use_free);
  x->map_use = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, use_free);
  x->use_order = g_ptr_array_new();
  x->map_order = g_ptr_array_new();
  if (x->keep) {
    x->sk = g_new0(OdsSheetKeep, 1);
    x->sk->shapes = g_ptr_array_new();
    x->sk->cond_elem = g_array_new(FALSE, FALSE, sizeof(int));
    x->sk->valid_names = g_ptr_array_new_with_free_func(g_free);
    x->sk->filter_elem = -1;
    g_ptr_array_add(x->keep->sheets, x->sk);
  }
}

static void nest_header(Nest *n, int at, int count) {
  if (!n->header) return;
  if (n->hdr1 < 0) n->hdr1 = at;
  n->hdr2 = at + count - 1;
}

static void column(Ctx *x, xmlTextReaderPtr rd) {
  xmlChar *rep = xmlTextReaderGetAttributeNs(rd, BAD_CAST "number-columns-repeated", BAD_CAST NS_TABLE);
  xmlChar *style = xmlTextReaderGetAttributeNs(rd, BAD_CAST "style-name", BAD_CAST NS_TABLE);
  xmlChar *def = xmlTextReaderGetAttributeNs(rd, BAD_CAST "default-cell-style-name", BAD_CAST NS_TABLE);
  xmlChar *vis = xmlTextReaderGetAttributeNs(rd, BAD_CAST "visibility", BAD_CAST NS_TABLE);
  int start = x->colblk->len ? g_array_index(x->colblk, ColBlk, x->colblk->len - 1).start +
                               g_array_index(x->colblk, ColBlk, x->colblk->len - 1).count : 0;
  int n = rep ? atoi((char *)rep) : 1;
  n = CLAMP(n, 1, SH_MAX_COLS - start);
  if (n > 0) {
    const Raw *cs = raw_get(x, 'k', (const char *)style);
    ColBlk b = {start, n, cs ? cs->len : 0, vis && strcmp((char *)vis, "visible"), MIN(x->cn.group, 7), 0, NULL};
    if (def && strcmp((char *)def, "Default")) {
      const Resolved *res = resolve(x, (const char *)def);
      b.style = res->id;
      b.maps = res->maps;
    }
    g_array_append_val(x->colblk, b);
    nest_header(&x->cn, start, n);
  }
  xmlFree(rep); xmlFree(style); xmlFree(def); xmlFree(vis);
}

static void add_link(Ctx *x, const char *href, int r1, int r2, int c1, int c2) {
  ShRange rg = {r1, c1, r2, c2};
  if (*href == '#') {
    char *t = g_uri_unescape_string(href + 1, NULL);
    const char *s = t ? t : href + 1;
    char *b = g_strdup_printf("[%s]", s), *loc = strchr(s, '.') ? ods_formula_in(b, FALSE) : NULL;
    sh_link_new(x->sh->x, rg, NULL, loc ? loc : s);
    g_free(b); g_free(loc); g_free(t);
    return;
  }
  if (g_str_has_prefix(href, "../")) href += 3;
  if (*href) sh_link_new(x->sh->x, rg, href, NULL);
}

static gboolean is_error_text(const char *s) {
  static const char *const e[] = {"#N/A", "#DIV/0!", "#VALUE!", "#REF!", "#NAME?", "#NUM!", "#NULL!"};
  for (guint i = 0; s && i < G_N_ELEMENTS(e); i++) if (!strcmp(s, e[i])) return TRUE;
  return FALSE;
}

static gboolean put_value(Ctx *x, xmlNodePtr cell, int r1, int r2, int c1, int c2, guint32 id) {
  const char *t = attr_ns(cell, "value-type", NS_OFFICE), *ct = attr_ns(cell, "value-type", NS_CALCEXT);
  const char *formula = attr(cell, "formula"), *v = NULL;
  enum { V_NONE, V_NUM, V_STR, V_BOOL, V_ERR } kind = V_NONE;
  double num = 0;
  int fmt = 0;
  static char none = 0;
  TextAcc acc = {x, NULL, TRUE, {0}, NULL, NULL};
  gboolean text = FALSE, filled = FALSE;
  xmlNodePtr p = od_xml_child(cell, "p");
  gboolean simple = p && !od_xml_next(p, "p") && p->children && !p->children->next && p->children->type == XML_TEXT_NODE;
  char *err = NULL, *plain = NULL;
  if (streq(ct, "error")) kind = V_ERR;
  else if (streq(t, "float") || streq(t, "percentage") || streq(t, "currency")) {
    v = attr(cell, "value");
    if (v) { num = g_ascii_strtod(v, NULL); if (isfinite(num)) kind = V_NUM; }
    fmt = streq(t, "percentage") ? 4 : streq(t, "currency") ? 5 : 0;
  } else if (streq(t, "date")) {
    v = attr(cell, "date-value");
    if (parse_date(v, x->book->date1904, &num)) { kind = V_NUM; fmt = num != floor(num) ? 2 : 1; }
  } else if (streq(t, "time")) {
    v = attr(cell, "time-value");
    if (parse_duration(v, &num) && isfinite(num)) { kind = V_NUM; fmt = 3; }
  } else if (streq(t, "boolean")) {
    v = attr(cell, "boolean-value");
    kind = V_BOOL;
    num = streq(v, "true") || streq(v, "1");
  }
  if (kind == V_NONE || kind == V_ERR || (p && !simple)) {
    acc.g = g_string_new(NULL);
    acc.runs = g_array_new(FALSE, FALSE, sizeof(ShRun));
    run_base(&acc.base, sh_book_get_style(x->book, id));
    text = cell_text(&acc, cell);
  }
  const char *str = text ? acc.g->str : NULL;
  if (kind == V_NONE) {
    const char *sv = attr(cell, "string-value");
    if (sv && (!str || !*str || formula)) { plain = g_strdup(sv); str = plain; }
    if (str && *str) kind = V_STR;
  }
  if (kind == V_NONE && !formula) goto out;
  if (kind == V_NONE && t) kind = V_STR;
  id = with_numfmt(x, id, fmt);
  char *f = formula ? ods_formula_in(formula, TRUE) : NULL;
  if (kind == V_ERR) {
    err = g_strdup(is_error_text(str) ? str : str && strstr(str, "508") ? "#NAME?" : str && strstr(str, "52") ? "#NUM!" : "#VALUE!");
    if (f && is_error_text(f)) g_clear_pointer(&f, g_free);
  }
  const char *pooled = NULL;
  if (kind == V_STR) {
    gboolean rich = FALSE;
    if (str && !plain)
      for (guint i = 0; i < acc.runs->len; i++) {
        ShRun *r = &g_array_index(acc.runs, ShRun, i);
        const ShRun *b = &acc.base;
        r->plain = r->bold == b->bold && r->italic == b->italic && r->underline == b->underline && r->strike == b->strike &&
                   !r->script && !r->size && r->color == b->color && !r->font;
        if (!r->plain) rich = TRUE;
      }
    if (!str) str = &none;
    if (rich && g_utf8_validate(str, -1, NULL)) pooled = sh_intern_rich(x->book, str, (ShRun *)acc.runs->data, acc.runs->len);
    else pooled = sh_intern(x->book, str);
  }
  for (int r = r1; r <= r2; r++)
    for (int c = c1; c <= c2; c++) {
      switch (kind) {
        case V_NUM: sh_set_num(x->sh, r, c, num, id); break;
        case V_BOOL: sh_set_bool(x->sh, r, c, num != 0, id); break;
        case V_ERR: sh_set_err(x->book, x->sh, r, c, err, id); break;
        case V_NONE: sh_cell_ensure(x->sh, r, c)->style = id; break;
        default: {
          ShCell *d = sh_cell_ensure(x->sh, r, c);
          d->type = SH_STR;
          d->v.str = pooled;
          d->style = id;
        }
      }
      if (f && *f) sh_set_formula(x->sh, r, c, f);
    }
  int mr = attr_int(cell, "number-matrix-rows-spanned", 0), mc = attr_int(cell, "number-matrix-columns-spanned", 0);
  if (f && mr > 0 && mc > 0) {
    ShRange ref = {r1, c1, MIN(r1 + (gint64)mr - 1, SH_MAX_ROWS - 1), MIN(c1 + (gint64)mc - 1, SH_MAX_COLS - 1)};
    if (mr == 1 && mc == 1)
      for (int r = r1; r <= r2; r++) for (int c = c1; c <= c2; c++) sh_set_array(x->sh, r, c, (ShRange){r, c, r, c});
    else sh_set_array(x->sh, r1, c1, ref);
  }
  g_free(f);
  if (acc.href && *acc.href) add_link(x, acc.href, r1, r2, c1, c2);
  x->max_r = MAX(x->max_r, r2 + 1);
  x->max_c = MAX(x->max_c, c2 + 1);
  filled = TRUE;
out:
  g_free(err);
  g_free(plain);
  if (acc.g) g_string_free(acc.g, TRUE);
  if (acc.runs) g_array_free(acc.runs, TRUE);
  return filled;
}

static gboolean has_content(xmlNodePtr cell) {
  if (xmlHasProp(cell, BAD_CAST "value-type") || xmlHasProp(cell, BAD_CAST "formula")) return TRUE;
  OD_XML_FOREACH(p, cell)
    if (od_xml_is(p, "p") || od_xml_is(p, "h")) return TRUE;
  return FALSE;
}

static void use_maps(Ctx *x, const char *maps, int r1, int r2, int c1, int c2) {
  if (maps) use_add(x->map_use, x->map_order, maps, r1, r2, c1, c2);
}

static void do_row(Ctx *x, xmlNodePtr row) {
  if (x->row >= SH_MAX_ROWS) return;
  int rep = CLAMP(attr_int(row, "number-rows-repeated", 1), 1, SH_MAX_ROWS - x->row);
  int r1 = x->row, r2 = r1 + rep - 1;
  const char *rs = attr(row, "style-name"), *vis = attr(row, "visibility");
  const char *rdef = attr(row, "default-cell-style-name");
  const Raw *raw = raw_get(x, 'r', rs);
  const Resolved *rres = rdef && *rdef ? resolve(x, rdef) : NULL;
  guint32 row_id = rres ? rres->id : 0;
  RowBlk b = {r1, rep, raw ? raw->len : 0, vis && strcmp(vis, "visible"), raw && !raw->optimal, streq(vis, "filter"),
              MIN(x->rn.group, 7), row_id};
  RowBlk *last = x->rowblk->len ? &g_array_index(x->rowblk, RowBlk, x->rowblk->len - 1) : NULL;
  if (last && last->h == b.h && last->hidden == b.hidden && last->custom == b.custom && last->filtered == b.filtered &&
      last->outline == b.outline && last->style == b.style) last->count += rep;
  else g_array_append_val(x->rowblk, b);
  nest_header(&x->rn, r1, rep);

  int c = 0;
  OD_XML_FOREACH(cell, row) {
    gboolean covered = od_xml_is(cell, "covered-table-cell");
    if (!covered && !od_xml_is(cell, "table-cell")) continue;
    if (c >= SH_MAX_COLS) break;
    int crep = CLAMP(attr_int(cell, "number-columns-repeated", 1), 1, SH_MAX_COLS - c);
    int c2 = c + crep - 1;
    const char *cs = attr(cell, "style-name"), *valid = attr(cell, "content-validation-name");
    const Resolved *res = cs && *cs ? resolve(x, cs) : rres;
    if (valid && *valid) use_add(x->valid_use, x->use_order, valid, r1, r2, c, c2);
    if (res) use_maps(x, res->maps, r1, r2, c, c2);
    else for (int k = c; k <= c2;) {
      const ColBlk *cb = col_at(x, k);
      if (!cb) break;
      int end = MIN(c2, cb->start + cb->count - 1);
      use_maps(x, cb->maps, r1, r2, k, end);
      k = end + 1;
    }
    if (has_content(cell)) {
      int cl = MIN(c2, c + 4095);
      for (int k = c; k <= cl;) {
        const ColBlk *cb = res ? NULL : col_at(x, k);
        int end = cb ? MIN(cl, cb->start + cb->count - 1) : cl;
        if (!put_value(x, cell, r1, MIN(r2, r1 + MAX_CONTENT_REPEAT - 1), k, end, res ? res->id : cb ? cb->style : 0) && cs && *cs)
          empty_run(x, r1, r2, k, end, res->id, row_id);
        k = end + 1;
      }
    } else if (cs && *cs) empty_run(x, r1, r2, c, c2, res->id, row_id);
    for (xmlNodePtr n = cell->children; n; n = n->next) {
      if (n->type != XML_ELEMENT_NODE) continue;
      if (od_xml_is(n, "annotation")) {
        if (sh_note_at(x->sh->x, r1, c)) continue;
        char *t = plain_text(x, n), *a = od_xml_text(od_xml_child(n, "creator"));
        sh_note_new(x->sh->x, r1, c, a && *a ? a : NULL, t);
        g_free(t); g_free(a);
      } else if (is_shape(n)) load_shape(x, n, r1, c);
    }
    int span_c = covered ? 1 : attr_int(cell, "number-columns-spanned", 1), span_r = covered ? 1 : attr_int(cell, "number-rows-spanned", 1);
    if (span_c > 1 || span_r > 1) {
      for (int r = r1; r <= MIN(r2, r1 + 999); r++)
        for (int k = c; k <= MIN(c2, c + 255); k++) {
          ShRange m = {r, k, (int)MIN(r + (gint64)MAX(span_r, 1) - 1, SH_MAX_ROWS - 1), (int)MIN(k + (gint64)MAX(span_c, 1) - 1, SH_MAX_COLS - 1)};
          g_array_append_val(x->sh->merges, m);
          x->max_r = MAX(x->max_r, m.r2 + 1);
          x->max_c = MAX(x->max_c, m.c2 + 1);
        }
    }
    c += crep;
  }
  x->row = r2 + 1;
}

static void valids_finish(Ctx *x) {
  for (guint i = 0; i < x->use_order->len; i++) {
    const char *name = x->use_order->pdata[i];
    GArray *ranges = g_hash_table_lookup(x->valid_use, name);
    const Valid *v = g_hash_table_lookup(x->valids, name);
    if (!v) continue;
    ranges_join(ranges);
    ShValid *d = sh_valid_new(x->sh->x, v->type);
    g_array_append_vals(d->ranges, ranges->data, ranges->len);
    d->op = v->op;
    d->f[0] = g_strdup(v->f[0]); d->f[1] = g_strdup(v->f[1]);
    offset_formulas(d->f, 2, d->ranges, v->br, v->bc);
    d->allow_blank = v->allow_blank; d->no_dropdown = v->no_dropdown;
    d->show_error = v->show_error; d->show_prompt = v->show_prompt;
    d->error_style = v->error_style;
    d->error_title = g_strdup(v->error_title); d->error = g_strdup(v->error);
    d->prompt_title = g_strdup(v->prompt_title); d->prompt = g_strdup(v->prompt);
    if (x->sk) g_ptr_array_add(x->sk->valid_names, g_strdup(name));
  }
}

static void spills_mark(ShSheet *sh) {
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, sh->arrays);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    const ShRange *a = v;
    int ar = (int)(*(guint64 *)k >> 16), ac = (int)(*(guint64 *)k & 0xFFFF);
    for (int r = a->r1; r <= a->r2 && r < (int)sh->rows->len; r++) {
      ShRow *row = &g_array_index(sh->rows, ShRow, r);
      for (guint i = 0; i < row->n; i++)
        if (row->cells[i].col >= a->c1 && row->cells[i].col <= a->c2 && !(r == ar && row->cells[i].col == ac) &&
            !(row->cells[i].flags & SH_CELL_FORMULA)) row->cells[i].flags |= SH_CELL_SPILL;
    }
  }
}

static void print_titles(Ctx *x) {
  if (x->rn.hdr1 < 0 && x->cn.hdr1 < 0) return;
  GString *g = g_string_new(NULL), *n = g_string_new(NULL);
  ods_sheet_name(n, x->sh->name);
  if (x->cn.hdr1 >= 0) {
    char a[8], b[8];
    sh_col_name(x->cn.hdr1, a); sh_col_name(x->cn.hdr2, b);
    g_string_append_printf(g, "%s!$%s:$%s", n->str, a, b);
  }
  if (x->rn.hdr1 >= 0) g_string_append_printf(g, "%s%s!$%d:$%d", g->len ? "," : "", n->str, x->rn.hdr1 + 1, x->rn.hdr2 + 1);
  sh_name_add(x->book->names, "_xlnm.Print_Titles", g->str, x->book->sheets->len - 1);
  g_string_free(g, TRUE);
  g_string_free(n, TRUE);
}

static void sheet_end(Ctx *x) {
  ShSheet *sh = x->sh;
  if (!sh) return;
  int ur = MAX(x->max_r, x->smax_r), uc = MAX(x->max_c, x->smax_c);
  for (guint i = 0; i < x->runs->len; i++) {
    Run *r = &g_array_index(x->runs, Run, i);
    int lr = r->visible ? ur : x->max_r, lc = r->visible ? uc : x->max_c;
    if (!r->visible && bounded(r->r1, r->r2, r->c1, r->c2) && r->r1 <= ur + 1000 && r->c1 <= uc + 256)
      fill_style(x, r->r1, r->r2, r->c1, r->c2, r->style);
    else if (r->r1 < lr && r->c1 < lc) fill_style(x, r->r1, MIN(r->r2, lr - 1), r->c1, MIN(r->c2, lc - 1), r->style);
  }
  int best = -1;
  for (guint i = 0; i < x->rowblk->len; i++) {
    RowBlk *b = &g_array_index(x->rowblk, RowBlk, i);
    if (!b->hidden && b->h > 0 && b->count >= 32 && (best < 0 || b->count > g_array_index(x->rowblk, RowBlk, best).count)) best = i;
  }
  if (best >= 0) sh->def_row_h = g_array_index(x->rowblk, RowBlk, best).h;
  for (guint i = 0; i < x->rowblk->len; i++) {
    RowBlk *b = &g_array_index(x->rowblk, RowBlk, i);
    gboolean differs = b->h > 0 && fabsf(b->h - sh->def_row_h) > 0.5f;
    if (!differs && !b->hidden && !b->outline && !b->style) continue;
    int lim = b->count <= 1000 && b->start <= ur + 1000 ? b->start + b->count : MIN(b->start + b->count, ur);
    for (int r = b->start; r < lim; r++) {
      ShRow *row = sh_row_ensure(sh, r);
      if (differs) { row->height = b->h; row->custom = b->custom; }
      row->hidden = b->hidden;
      row->filtered = b->filtered;
      row->outline = b->outline;
      row->style = b->style;
    }
  }
  for (guint i = 0; i < x->row_marks->len; i++) {
    int r = g_array_index(x->row_marks, int, i);
    if (r < SH_MAX_ROWS) sh_row_ensure(sh, r)->outline |= 0x80;
  }
  best = -1;
  for (guint i = 0; i < x->colblk->len; i++) {
    ColBlk *b = &g_array_index(x->colblk, ColBlk, i);
    if (!b->hidden && b->w > 0 && b->count >= 32 && (best < 0 || b->count > g_array_index(x->colblk, ColBlk, best).count)) best = i;
  }
  if (best >= 0) sh->def_col_w = g_array_index(x->colblk, ColBlk, best).w;
  int climit = MIN(SH_MAX_COLS, MAX(uc + 32, 64));
  for (guint i = 0; i < x->colblk->len; i++) {
    ColBlk *b = &g_array_index(x->colblk, ColBlk, i);
    gboolean differs = b->w > 0 && fabsf(b->w - sh->def_col_w) > 0.5f;
    if (!differs && !b->hidden && !b->style && !b->outline) continue;
    gboolean near = b->count <= 256 && b->start <= climit;
    for (int c = b->start; c < (near ? b->start + b->count : MIN(b->start + b->count, climit)); c++) {
      ShCol *col = sh_col_ensure(sh, c);
      if (differs) col->width = b->w;
      col->hidden = b->hidden && (c < uc || near);
      col->style = b->style;
      col->outline = b->outline;
    }
  }
  for (guint i = 0; i < x->col_marks->len; i++) {
    int c = g_array_index(x->col_marks, int, i);
    if (c < SH_MAX_COLS) sh_col_ensure(sh, c)->outline |= 0x80;
  }
  TableSettings *ts = g_hash_table_lookup(x->settings, sh->name);
  if (ts) {
    sh->freeze_rows = CLAMP(ts->freeze_rows, 0, 1000);
    sh->freeze_cols = CLAMP(ts->freeze_cols, 0, 1000);
    sh->sel_r = CLAMP(ts->cur_r, 0, SH_MAX_ROWS - 1);
    sh->sel_c = CLAMP(ts->cur_c, 0, SH_MAX_COLS - 1);
    if (ts->grid >= 0) sh->show_grid = ts->grid;
    else if (x->grid_default >= 0) sh->show_grid = x->grid_default;
  } else if (x->grid_default >= 0) sh->show_grid = x->grid_default;
  if (x->active_name && !strcmp(x->active_name, sh->name)) x->book->active = x->book->sheets->len - 1;
  valids_finish(x);
  if (!x->new_conds) map_conds(x);
  print_titles(x);
  spills_mark(sh);
  for (guint i = 0; i < sh->x->objects->len; i++) {
    ShObject *o = sh->x->objects->pdata[i];
    if (o->anchor == SH_ANCHOR_ABS) continue;
    normalize_anchor(sh, &o->r1, &o->dy1, TRUE);
    normalize_anchor(sh, &o->c1, &o->dx1, FALSE);
    if (o->anchor != SH_ANCHOR_TWO) continue;
    if (o->r2 < o->r1 || o->c2 < o->c1) { o->anchor = SH_ANCHOR_ONE; o->edit_as = 1; }
  }
  g_hash_table_destroy(x->valid_use);
  g_hash_table_destroy(x->map_use);
  g_ptr_array_free(x->use_order, TRUE);
  g_ptr_array_free(x->map_order, TRUE);
  sh_sheet_compact(sh);
  x->sh = NULL;
  x->sk = NULL;
}

static int sheet_exact(ShBook *b, const char *name) {
  for (guint i = 0; name && i < b->sheets->len; i++) if (!strcmp(((ShSheet *)b->sheets->pdata[i])->name, name)) return i;
  return -1;
}

static void name_keep_pad(Ctx *x) {
  OdsNameKeep *s = g_new0(OdsNameKeep, 1);
  s->elem = -1;
  g_ptr_array_add(x->keep->names, s);
}

static void name_keep(Ctx *x, const char *table, int elem) {
  if (!x->keep) return;
  while (x->keep->names->len + 1 < x->book->names->len) name_keep_pad(x);
  OdsNameKeep *k = g_new(OdsNameKeep, 1);
  k->table = g_strdup(table);
  k->elem = elem;
  g_ptr_array_add(x->keep->names, k);
}

static void parse_names(Ctx *x, xmlNodePtr box, int scope) {
  int elem = -1;
  OD_XML_FOREACH(n, box) {
    gboolean range = od_xml_is(n, "named-range");
    if (!range && !od_xml_is(n, "named-expression")) continue;
    elem++;
    const char *name = attr(n, "name"), *e = attr(n, range ? "cell-range-address" : "expression"), *ba = attr(n, "base-cell-address");
    if (!name || !e) continue;
    if (g_str_has_prefix(name, "_xlnm.") && scope >= 0) {
      gboolean have = FALSE;
      for (guint i = 0; i < x->book->names->len; i++) have |= ((ShName *)x->book->names->pdata[i])->sheet == scope && !strcmp(((ShName *)x->book->names->pdata[i])->name, name);
      if (have) continue;
    }
    char *t = range ? g_strdup_printf("[%s]", e) : NULL;
    char *f = ods_formula_in(t ? t : e, !range);
    g_free(t);
    if (!f) continue;
    OdsRef b;
    if (ba && ods_ref_parse(ba, -1, &b)) {
      if (b.r[0] > 0 || b.c[0] > 0) {
        char *o = sh_formula_offset(f, -MAX(b.r[0], 0), -MAX(b.c[0], 0));
        if (o && !strstr(o, "#REF!")) { g_free(f); f = o; } else g_free(o);
      }
      ods_ref_clear(&b);
    }
    ShName *d = sh_name_add(x->book->names, name, f, scope);
    d->hidden = bool_attr(n, "hidden", FALSE);
    name_keep(x, scope >= 0 ? ((ShSheet *)x->book->sheets->pdata[scope])->name : NULL, elem);
    g_free(f);
  }
}

static gboolean filter_cond(ShFilter *f, xmlNodePtr n, gboolean or_) {
  const char *op = attr(n, "operator"), *v = attr(n, "value"), *dt = attr(n, "data-type");
  int col = f->range.c1 + attr_int(n, "field-number", -1);
  if (!op || col < f->range.c1 || col > f->range.c2 || (dt && strstr(dt, "color"))) return FALSE;
  if (!v) v = "";
  ShFilterCol *c = sh_filter_col(f, col, FALSE);
  if (od_xml_child(n, "filter-set-item") || !strcmp(op, "empty") || (or_ && !strcmp(op, "="))) {
    if (c && c->n_custom) return FALSE;
    c = sh_filter_col(f, col, TRUE);
    if (!c->values) c->values = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    if (!strcmp(op, "empty")) { c->blanks = TRUE; return TRUE; }
    gboolean any = FALSE;
    OD_XML_FOREACH(i, n) {
      const char *iv = attr(i, "value");
      if (!od_xml_is(i, "filter-set-item")) continue;
      any = TRUE;
      if (!iv || !*iv) c->blanks = TRUE;
      else g_hash_table_add(c->values, g_strdup(iv));
    }
    if (!any) { if (*v) g_hash_table_add(c->values, g_strdup(v)); else c->blanks = TRUE; }
    return TRUE;
  }
  static const struct { const char *t; ShOp op; const char *pre, *post; } ops[] = {
    {"=", SH_OP_EQ, "", ""}, {"!=", SH_OP_NE, "", ""}, {"<", SH_OP_LT, "", ""}, {">", SH_OP_GT, "", ""}, {"<=", SH_OP_LE, "", ""},
    {">=", SH_OP_GE, "", ""}, {"contains", SH_OP_EQ, "*", "*"}, {"!contains", SH_OP_NE, "*", "*"}, {"begins", SH_OP_EQ, "", "*"},
    {"begins-with", SH_OP_EQ, "", "*"}, {"!begins", SH_OP_NE, "", "*"}, {"does-not-begin-with", SH_OP_NE, "", "*"},
    {"ends", SH_OP_EQ, "*", ""}, {"ends-with", SH_OP_EQ, "*", ""}, {"!ends", SH_OP_NE, "*", ""}, {"does-not-end-with", SH_OP_NE, "*", ""},
    {"does-not-contain", SH_OP_NE, "*", "*"}, {"!empty", SH_OP_NE, "", ""},
  };
  for (guint i = 0; i < G_N_ELEMENTS(ops); i++) {
    if (strcmp(op, ops[i].t)) continue;
    if (c && (c->values || c->n_custom >= 2)) return FALSE;
    c = sh_filter_col(f, col, TRUE);
    c->and_ = c->n_custom ? !or_ : FALSE;
    c->op[c->n_custom] = ops[i].op;
    c->val[c->n_custom++] = g_strconcat(ops[i].pre, !strcmp(op, "!empty") ? "" : v, ops[i].post, NULL);
    return TRUE;
  }
  return FALSE;
}

static void filter_in(ShFilter *f, xmlNodePtr n, gboolean or_, int depth) {
  OD_XML_FOREACH(c, n) {
    if (od_xml_is(c, "filter-condition")) {
      int col = f->range.c1 + attr_int(c, "field-number", -1);
      if (!filter_cond(f, c, or_)) sh_filter_col_remove(f, col);
    } else if (depth < 4 && od_xml_is(c, "filter-or")) {
      int col = -2;
      gboolean one = TRUE;
      OD_XML_FOREACH(k, c) {
        xmlNodePtr k2 = od_xml_is(k, "filter-and") ? od_xml_child(k, "filter-condition") : k;
        int kc = attr_int(k2, "field-number", -1);
        if (od_xml_is(k, "filter-and") && od_xml_next(k2, NULL)) one = FALSE;
        if (col == -2) col = kc;
        else if (col != kc) one = FALSE;
      }
      if (one || !od_xml_next(od_xml_child(c, NULL), NULL)) filter_in(f, c, od_xml_next(od_xml_child(c, NULL), NULL) != NULL, depth + 1);
    } else if (depth < 4 && od_xml_is(c, "filter-and")) filter_in(f, c, or_ && !od_xml_next(od_xml_child(c, NULL), NULL), depth + 1);
  }
}

static void parse_databases(Ctx *x, xmlNodePtr box) {
  int elem = -1;
  OD_XML_FOREACH(n, box) {
    if (!od_xml_is(n, "database-range")) continue;
    elem++;
    OdsRef r;
    const char *a = attr(n, "target-range-address");
    if (!bool_attr(n, "display-filter-buttons", FALSE) || !a || !ods_ref_parse(a, -1, &r)) continue;
    int s = sheet_exact(x->book, r.sheet[0]);
    ShSheet *sh = sh_book_sheet(x->book, s);
    if (sh && !sh->x->filter) {
      sh->x->filter = sh_filter_new(ods_ref_range(&r));
      xmlNodePtr f = od_xml_child(n, "filter");
      if (f) filter_in(sh->x->filter, f, FALSE, 0);
      if (x->keep) ((OdsSheetKeep *)x->keep->sheets->pdata[s])->filter_elem = elem;
    }
    ods_ref_clear(&r);
  }
}

static void settings_walk(Ctx *x, xmlNodePtr n, gboolean top) {
  OD_XML_FOREACH(c, n) {
    char *name = od_xml_attr(c, "name");
    if (od_xml_is(c, "config-item-map-named") && streq(name, "Tables")) {
      OD_XML_FOREACH(e, c) {
        char *tn = od_xml_attr(e, "name");
        if (!tn) continue;
        TableSettings *ts = g_new0(TableSettings, 1);
        ts->grid = -1;
        int hmode = 0, vmode = 0, hpos = 0, vpos = 0;
        OD_XML_FOREACH(it, e) {
          char *in = od_xml_attr(it, "name"), *v = od_xml_text(it);
          int iv = v ? atoi(v) : 0;
          if (streq(in, "HorizontalSplitMode")) hmode = iv;
          else if (streq(in, "VerticalSplitMode")) vmode = iv;
          else if (streq(in, "HorizontalSplitPosition")) hpos = iv;
          else if (streq(in, "VerticalSplitPosition")) vpos = iv;
          else if (streq(in, "CursorPositionX")) ts->cur_c = iv;
          else if (streq(in, "CursorPositionY")) ts->cur_r = iv;
          else if (streq(in, "ShowGrid")) ts->grid = streq(v, "true");
          g_free(in); g_free(v);
        }
        if (hmode == 2) ts->freeze_cols = hpos;
        if (vmode == 2) ts->freeze_rows = vpos;
        g_hash_table_replace(x->settings, tn, ts);
      }
    } else if (od_xml_is(c, "config-item")) {
      if (streq(name, "ActiveTable") && !x->active_name) x->active_name = od_xml_text(c);
      else if (streq(name, "ShowGrid") && x->grid_default < 0) {
        char *v = od_xml_text(c);
        x->grid_default = streq(v, "true");
        g_free(v);
      }
    } else settings_walk(x, c, FALSE);
    g_free(name);
  }
}

static double inch(const char *v) { return v ? length_px(v) / 96.0 : 0; }

static void page_layout(xmlNodePtr master, xmlNodePtr n, ShPaper *p) {
  xmlNodePtr pp = od_xml_child(n, "page-layout-properties"), hs = od_xml_child(n, "header-style"), fs = od_xml_child(n, "footer-style");
  if (!pp) return;
  const char *w = attr(pp, "page-width"), *h = attr(pp, "page-height"), *o = attr(pp, "print-orientation"), *v;
  if (w && h) p->size = sh_paper_size(length_px(w) * 25.4 / 96, length_px(h) * 25.4 / 96);
  p->orient = streq(o, "landscape") ? SH_ORIENT_LANDSCAPE : streq(o, "portrait") ? SH_ORIENT_PORTRAIT : SH_ORIENT_NONE;
  if (!p->orient && w && h && length_px(w) > length_px(h) + 1) p->orient = SH_ORIENT_LANDSCAPE;
  static const char *const side[4] = {"margin-left", "margin-right", "margin-top", "margin-bottom"};
  sh_paper_margins(0, p->margin);
  if ((v = attr(pp, "margin"))) { for (int i = 0; i < 4; i++) p->margin[i] = CLAMP(inch(v), 0, 20); p->has_margins = TRUE; }
  for (int i = 0; i < 4; i++) if ((v = attr(pp, side[i]))) { p->margin[i] = CLAMP(inch(v), 0, 20); p->has_margins = TRUE; }
  for (int k = 0; k < 2; k++) {
    xmlNodePtr hf = od_xml_child(k ? fs : hs, "header-footer-properties"), shown = od_xml_child(master, k ? "footer" : "header");
    if (!hf || streq(attr(hf, "display"), "false") || !shown || streq(attr(shown, "display"), "false")) continue;
    double room = inch(attr(hf, "min-height")) + inch(attr(hf, k ? "margin-top" : "margin-bottom"));
    p->margin[SH_M_HEADER + k] = p->margin[SH_M_TOP + k];
    p->margin[SH_M_TOP + k] = CLAMP(p->margin[SH_M_TOP + k] + room, 0, 20);
  }
  if ((v = attr(pp, "print"))) p->grid = strstr(v, "grid") != NULL;
  if ((v = attr(pp, "scale-to"))) { double sc = g_ascii_strtod(v, NULL) / 100; if (sc > 0) p->scale = CLAMP(sc, .1, 4); }
  const char *sx = attr(pp, "scale-to-X"), *sy = attr(pp, "scale-to-Y");
  if (sx || sy) { p->fit = TRUE; p->fit_w = sx ? CLAMP(atoi(sx), 0, 999) : 0; p->fit_h = sy ? CLAMP(atoi(sy), 0, 999) : 0; }
  if ((v = attr(pp, "scale-to-pages")) && atoi(v) == 1) { p->fit = TRUE; p->fit_w = p->fit_h = 1; }
  if ((v = attr(pp, "table-centering"))) { p->hcenter = streq(v, "horizontal") || streq(v, "both"); p->vcenter = streq(v, "vertical") || streq(v, "both"); }
}

static void parse_pages(Ctx *x, xmlNodePtr root) {
  GHashTable *layouts = g_hash_table_new(g_str_hash, g_str_equal);
  OD_XML_FOREACH(c, root)
    if (od_xml_is(c, "automatic-styles") || od_xml_is(c, "styles"))
      OD_XML_FOREACH(n, c) if (od_xml_is(n, "page-layout") && attr(n, "name")) g_hash_table_insert(layouts, (gpointer)attr(n, "name"), n);
  OD_XML_FOREACH(m, od_xml_child(root, "master-styles")) {
    const char *name = attr(m, "name"), *pl = attr(m, "page-layout-name");
    xmlNodePtr n = pl ? g_hash_table_lookup(layouts, pl) : NULL;
    if (!od_xml_is(m, "master-page") || !name || g_hash_table_contains(x->pages, name)) continue;
    ShPaper *p = g_new0(ShPaper, 1);
    if (n) page_layout(m, n, p);
    g_hash_table_insert(x->pages, g_strdup(name), p);
    if (!x->first_page) x->first_page = g_strdup(name);
  }
  g_hash_table_destroy(layouts);
}

static void parse_dom(Ctx *x, const char *part, gboolean settings) {
  xmlDocPtr doc = od_xml_parse(ods_pkg_get(x->pkg, part));
  if (!doc) return;
  xmlNodePtr root = xmlDocGetRootElement(doc);
  if (!settings) parse_pages(x, root);
  if (settings) settings_walk(x, root, TRUE);
  else
    OD_XML_FOREACH(c, root)
      if (od_xml_is(c, "font-face-decls") || od_xml_is(c, "styles") || od_xml_is(c, "automatic-styles"))
        parse_container(x, c);
  xmlFreeDoc(doc);
}

static void nest_event(Ctx *x, const char *ln, gboolean start, xmlTextReaderPtr rd) {
  gboolean rows = strstr(ln, "row") != NULL;
  Nest *n = rows ? &x->rn : &x->cn;
  if (strstr(ln, "header")) { n->header = MAX(n->header + (start ? 1 : -1), 0); return; }
  if (start) {
    xmlChar *d = xmlTextReaderGetAttributeNs(rd, BAD_CAST "display", BAD_CAST NS_TABLE);
    if (n->group < 8) n->display[n->group] = !(d && !strcmp((char *)d, "false"));
    n->group++;
    xmlFree(d);
  } else if (n->group > 0) {
    n->group--;
    if (n->group < 8 && !n->display[n->group]) {
      const ColBlk *l = x->colblk->len ? &g_array_index(x->colblk, ColBlk, x->colblk->len - 1) : NULL;
      int at = rows ? x->row : l ? l->start + l->count : 0;
      g_array_append_val(rows ? x->row_marks : x->col_marks, at);
    }
  }
}

static gboolean external_table(xmlTextReaderPtr rd) {
  xmlChar *n = xmlTextReaderGetAttributeNs(rd, BAD_CAST "name", BAD_CAST NS_TABLE);
  gboolean r = ods_external_name((const char *)n);
  xmlFree(n);
  return r;
}

static gboolean parse_content(Ctx *x, GBytes *content) {
  gsize len;
  const char *data = g_bytes_get_data(content, &len);
  if (len > G_MAXINT32) return FALSE;
  xmlTextReaderPtr rd = xmlReaderForMemory(data, (int)len, NULL, NULL,
                                           XML_PARSE_NONET | XML_PARSE_HUGE | XML_PARSE_NOWARNING | XML_PARSE_NOERROR);
  if (!rd) return FALSE;
  int ret = xmlTextReaderRead(rd);
  while (ret == 1) {
    int type = xmlTextReaderNodeType(rd);
    const char *ln = (const char *)xmlTextReaderConstLocalName(rd);
    const char *ns = (const char *)xmlTextReaderConstNamespaceUri(rd);
    gboolean ours = ns && ln && !strcmp(ns, NS_TABLE);
    if (type == XML_READER_TYPE_ELEMENT && ns && ln) {
      if (!strcmp(ns, NS_OFFICE) && (!strcmp(ln, "automatic-styles") || !strcmp(ln, "font-face-decls"))) {
        xmlNodePtr n = xmlTextReaderExpand(rd);
        if (n) parse_container(x, n);
        ret = xmlTextReaderNext(rd);
        continue;
      }
      if (ours && !x->sh && !strcmp(ln, "table") && !external_table(rd)) {
        sheet_begin(x, rd);
        if (xmlTextReaderIsEmptyElement(rd)) sheet_end(x);
      } else if (ours && x->sh && !strcmp(ln, "table-column")) column(x, rd);
      else if (ours && x->sh && (!strcmp(ln, "table-row-group") || !strcmp(ln, "table-column-group") ||
                                 !strcmp(ln, "table-header-rows") || !strcmp(ln, "table-header-columns"))) {
        nest_event(x, ln, TRUE, rd);
        if (xmlTextReaderIsEmptyElement(rd)) nest_event(x, ln, FALSE, rd);
      } else {
        gboolean skip = FALSE, calc = !strcmp(ns, NS_CALCEXT);
        if (ours && x->sh && !strcmp(ln, "table-row")) {
          xmlNodePtr n = xmlTextReaderExpand(rd);
          if (n) do_row(x, n);
          skip = TRUE;
        } else if (x->sh && ours && !strcmp(ln, "shapes")) {
          xmlNodePtr n = xmlTextReaderExpand(rd);
          OD_XML_FOREACH(c, n) if (is_shape(c)) load_shape(x, c, -1, -1);
          skip = TRUE;
        } else if (x->sh && calc && !strcmp(ln, "conditional-formats")) {
          xmlNodePtr n = xmlTextReaderExpand(rd);
          if (n) parse_conds(x, n);
          skip = TRUE;
        } else if (ours && !strcmp(ln, "named-expressions")) {
          xmlNodePtr n = xmlTextReaderExpand(rd);
          if (n) parse_names(x, n, x->sh ? (int)x->book->sheets->len - 1 : -1);
          skip = TRUE;
        } else if (ours && !strcmp(ln, "database-ranges")) {
          xmlNodePtr n = xmlTextReaderExpand(rd);
          if (n) parse_databases(x, n);
          skip = TRUE;
        } else if (ours && !x->sh && !strcmp(ln, "content-validations")) {
          xmlNodePtr n = xmlTextReaderExpand(rd);
          OD_XML_FOREACH(c, n) if (od_xml_is(c, "content-validation")) parse_validation(x, c);
          skip = TRUE;
        } else if (ours && !strcmp(ln, "null-date")) {
          xmlChar *d = xmlTextReaderGetAttributeNs(rd, BAD_CAST "date-value", BAD_CAST NS_TABLE);
          if (d && g_str_has_prefix((char *)d, "1904-01-01")) x->book->date1904 = TRUE;
          xmlFree(d);
        } else if (ours && (!strcmp(ln, "table") || !strcmp(ln, "tracked-changes") || !strcmp(ln, "data-pilot-tables"))) skip = TRUE;
        else if (!strcmp(ns, NS_OFFICE) && !strcmp(ln, "forms")) skip = TRUE;
        if (skip) { ret = xmlTextReaderNext(rd); continue; }
      }
    } else if (type == XML_READER_TYPE_END_ELEMENT && x->sh && ours) {
      if (!strcmp(ln, "table")) sheet_end(x);
      else if (!strcmp(ln, "table-row-group") || !strcmp(ln, "table-column-group") ||
               !strcmp(ln, "table-header-rows") || !strcmp(ln, "table-header-columns")) nest_event(x, ln, FALSE, rd);
    }
    ret = xmlTextReaderRead(rd);
  }
  sheet_end(x);
  xmlFreeTextReader(rd);
  return ret == 0 || x->book->sheets->len > 0;
}

static void keep_free(OdsKeep *k) {
  if (!k) return;
  for (guint i = 0; i < k->sheets->len; i++) {
    OdsSheetKeep *s = k->sheets->pdata[i];
    for (guint j = 0; j < s->shapes->len; j++) { OdsShape *p = s->shapes->pdata[j]; g_free(p->xml); g_free(p); }
    g_ptr_array_free(s->shapes, TRUE);
    g_array_free(s->cond_elem, TRUE);
    g_ptr_array_unref(s->valid_names);
    g_free(s);
  }
  g_ptr_array_free(k->sheets, TRUE);
  for (guint i = 0; i < k->names->len; i++) { OdsNameKeep *n = k->names->pdata[i]; g_free(n->table); g_free(n); }
  g_ptr_array_free(k->names, TRUE);
  g_ptr_array_free(k->style_names, TRUE);
  if (k->resolved) g_hash_table_destroy(k->resolved);
  g_free(k);
}

static void ods_free(gpointer p) {
  OdsData *d = p;
  g_bytes_unref(d->file);
  g_ptr_array_free(d->sheets, TRUE);
  keep_free(d->keep);
  g_free(d);
}

gboolean ods_keep_style(const OdsKeep *k, const char *name, guint32 *id, gboolean *maps) {
  const Resolved *r = g_hash_table_lookup(k->resolved, name);
  if (!r) return FALSE;
  *id = r->id;
  *maps = r->maps != NULL;
  return TRUE;
}

static gboolean encrypted(OdsPkg *p) {
  GBytes *m = ods_pkg_get(p, "META-INF/manifest.xml");
  if (ods_pkg_get(p, "encrypted-package")) return TRUE;
  gsize n;
  const char *d = m ? g_bytes_get_data(m, &n) : NULL;
  return d && g_strstr_len(d, n, "encryption-data");
}

ShBook *ods_load_bytes(GBytes *file, gboolean keep, GError **error) {
  OdsPkg *pkg = ods_pkg_read(file);
  if (!pkg) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Файл повреждён или это не документ"));
    return NULL;
  }
  GBytes *content = ods_pkg_get(pkg, "content.xml");
  if (!content || encrypted(pkg)) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                content || encrypted(pkg) ? _("Файл защищён паролем") : _("Файл повреждён: в нём нет таблиц (content.xml)"));
    ods_pkg_free(pkg);
    return NULL;
  }
  Ctx x = {0};
  x.book = sh_book_new(SH_FMT_ODS);
  x.pkg = pkg;
  x.raws = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, raw_free);
  x.nums = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, num_free);
  x.fonts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  x.resolved = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  x.derived = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
  x.settings = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  x.valids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, valid_free);
  x.media = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)sh_media_unref);
  x.rowblk = g_array_new(FALSE, FALSE, sizeof(RowBlk));
  x.colblk = g_array_new(FALSE, FALSE, sizeof(ColBlk));
  x.runs = g_array_new(FALSE, FALSE, sizeof(Run));
  x.row_marks = g_array_new(FALSE, FALSE, sizeof(int));
  x.col_marks = g_array_new(FALSE, FALSE, sizeof(int));
  x.budget = STYLE_CELL_BUDGET;
  x.grid_default = -1;
  x.pages = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  if (keep) {
    x.keep = g_new0(OdsKeep, 1);
    x.keep->sheets = g_ptr_array_new();
    x.keep->names = g_ptr_array_new();
    x.keep->style_names = g_ptr_array_new();
  }

  parse_dom(&x, "styles.xml", FALSE);
  parse_dom(&x, "settings.xml", TRUE);
  ShStyle base;
  const char *data = style_build(&x, NULL, &base);
  const Raw *dflt = raw_get(&x, 'c', "Default");
  if (base.font) x.book->def_font = base.font;
  if (base.size > 0) x.book->def_size = base.size;
  base.font = NULL;
  base.size = 0;
  base.numfmt = numfmt_get(&x, data ? data : dflt ? dflt->data_style : NULL);
  g_hash_table_remove_all(x.book->style_ix);
  g_array_index(x.book->styles, ShStyle, 0) = base;
  g_hash_table_insert(x.book->style_ix, &g_array_index(x.book->styles, ShStyle, 0), GUINT_TO_POINTER(0));

  gboolean ok = parse_content(&x, content);
  if (ok && x.keep) while (x.keep->names->len < x.book->names->len) name_keep_pad(&x);

  g_hash_table_destroy(x.raws);
  g_hash_table_destroy(x.nums);
  g_hash_table_destroy(x.fonts);
  if (x.keep) x.keep->resolved = x.resolved;
  else g_hash_table_destroy(x.resolved);
  g_hash_table_destroy(x.derived);
  g_hash_table_destroy(x.settings);
  g_hash_table_destroy(x.valids);
  g_hash_table_destroy(x.media);
  g_hash_table_destroy(x.pages);
  g_free(x.first_page);
  g_array_free(x.rowblk, TRUE);
  g_array_free(x.colblk, TRUE);
  g_array_free(x.runs, TRUE);
  g_array_free(x.row_marks, TRUE);
  g_array_free(x.col_marks, TRUE);
  g_free(x.active_name);
  ods_pkg_free(pkg);

  if (!ok) {
    keep_free(x.keep);
    sh_book_free(x.book);
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Файл повреждён: не удалось прочитать таблицы"));
    return NULL;
  }
  OdsData *d = g_new0(OdsData, 1);
  d->file = g_bytes_ref(file);
  d->sheets = g_ptr_array_new();
  d->keep = x.keep;
  for (guint i = 0; i < x.book->sheets->len; i++) g_ptr_array_add(d->sheets, x.book->sheets->pdata[i]);
  x.book->fmt_data = d;
  x.book->fmt_free = ods_free;
  x.book->n_file_styles = x.book->styles->len;
  if (!x.book->sheets->len) sh_book_add_sheet(x.book, _("Лист1"));
  x.book->active = CLAMP(x.book->active, 0, (int)x.book->sheets->len - 1);
  return x.book;
}

ShBook *sh_ods_load(const char *path, GError **error) {
  char *data;
  gsize len;
  if (!g_file_get_contents(od_plain_path(path), &data, &len, error)) return NULL;
  GBytes *b = g_bytes_new_take(data, len);
  ShBook *book = ods_load_bytes(b, FALSE, error);
  g_bytes_unref(b);
  return book;
}

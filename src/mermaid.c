#include "mermaid-int.h"
#include "word/textprint.h"
#include <glib/gi18n.h>
#include <math.h>
#include <string.h>

static PangoContext *measure_ctx(void) {
  static PangoContext *c;
  if (!c) {
    c = pango_font_map_create_context(pango_cairo_font_map_get_default());
    cairo_font_options_t *o = cairo_font_options_create();
    cairo_font_options_set_hint_metrics(o, CAIRO_HINT_METRICS_OFF);
    cairo_font_options_set_hint_style(o, CAIRO_HINT_STYLE_NONE);
    pango_cairo_context_set_font_options(c, o);
    cairo_font_options_destroy(o);
  }
  return c;
}

static PangoFontDescription *font(double size) {
  PangoFontDescription *f = pango_font_description_from_string("Noto Sans,DejaVu Sans,Sans");
  pango_font_description_set_absolute_size(f, size * PANGO_SCALE);
  return f;
}

typedef struct { const char *html, *pango; } Tag;
static const Tag tags[] = {{"b", "b"}, {"strong", "b"}, {"i", "i"}, {"em", "i"}, {"u", "u"}, {"s", "s"}, {"del", "s"},
                           {"strike", "s"}, {"sub", "sub"}, {"sup", "sup"}, {"small", "small"}, {"code", "tt"}, {"big", "big"}};

static void open_tag(GString *o, GArray *st, int k) { g_string_append_printf(o, "<%s>", tags[k].pango); g_array_append_val(st, k); }
static void close_tag(GString *o, GArray *st, int k) {
  int at = -1;
  for (int i = st->len - 1; i >= 0; i--) if (g_array_index(st, int, i) == k) { at = i; break; }
  if (at < 0) return;
  for (int i = st->len - 1; i >= at; i--) g_string_append_printf(o, "</%s>", tags[g_array_index(st, int, i)].pango);
  int n = st->len;
  GArray *again = g_array_new(FALSE, FALSE, sizeof(int));
  for (int i = at + 1; i < n; i++) g_array_append_val(again, g_array_index(st, int, i));
  g_array_set_size(st, at);
  for (guint i = 0; i < again->len; i++) open_tag(o, st, g_array_index(again, int, i));
  g_array_unref(again);
}
static gboolean tag_open(GArray *st, int k) { for (guint i = 0; i < st->len; i++) if (g_array_index(st, int, i) == k) return TRUE; return FALSE; }

static void put_char(GString *o, gunichar c) {
  if (c == '<') g_string_append(o, "&lt;");
  else if (c == '>') g_string_append(o, "&gt;");
  else if (c == '&') g_string_append(o, "&amp;");
  else if (c == '\n' || c >= 0x20) g_string_append_unichar(o, c);
}

static int entity(const char *p, const char *end, gunichar *out) {
  const char *q = p + 1;
  int n = 0;
  while (q + n < end && n < 10 && (g_ascii_isalnum(q[n]) || q[n] == '#')) n++;
  if (q + n >= end || q[n] != ';' || !n) return 0;
  char name[16];
  memcpy(name, q, n);
  name[n] = 0;
  const char *nm = name;
  if (*p == '&' && *nm == '#') nm++;
  else if (*p == '#' && *nm == '#') return 0;
  if (*nm == 'x' || *nm == 'X' ? g_ascii_isxdigit(nm[1]) : g_ascii_isdigit(*nm)) {
    gboolean hex = *nm == 'x' || *nm == 'X';
    guint64 v = g_ascii_strtoull(nm + hex, NULL, hex ? 16 : 10);
    if (v == 0 || v > 0x10ffff || (v >= 0xd800 && v < 0xe000)) return 0;
    *out = (gunichar)v;
    return n + 2;
  }
  static const struct { const char *n; gunichar c; } named[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''},
    {"nbsp", 0xa0}, {"semi", ';'}, {"colon", ':'}, {"num", '#'}, {"hellip", 0x2026}, {"mdash", 0x2014}, {"ndash", 0x2013},
    {"rarr", 0x2192}, {"larr", 0x2190}, {"harr", 0x2194}, {"copy", 0xa9}, {"deg", 0xb0}, {"times", 0xd7}, {"middot", 0xb7}};
  for (guint i = 0; i < G_N_ELEMENTS(named); i++) if (!strcmp(nm, named[i].n)) { *out = named[i].c; return n + 2; }
  return 0;
}

static char *to_markup(const char *s, int len, gboolean md) {
  GString *o = g_string_new(NULL);
  GArray *st = g_array_new(FALSE, FALSE, sizeof(int));
  const char *p = s, *end = s + len;
  int bold = -1, ital = -1;
  for (guint i = 0; i < G_N_ELEMENTS(tags); i++) { if (!strcmp(tags[i].html, "b")) bold = i; if (!strcmp(tags[i].html, "i")) ital = i; }
  while (p < end && o->len < 4 * MM_MAX_LABEL) {
    if (*p == '<') {
      const char *q = p + 1;
      gboolean close = q < end && *q == '/';
      if (close) q++;
      const char *w = q;
      while (q < end && g_ascii_isalpha(*q)) q++;
      int wl = q - w;
      const char *gt = memchr(q, '>', end - q);
      if (wl && gt && gt - p < 200) {
        if (wl == 2 && !g_ascii_strncasecmp(w, "br", 2)) g_string_append_c(o, '\n');
        else for (guint i = 0; i < G_N_ELEMENTS(tags); i++)
          if (strlen(tags[i].html) == (size_t)wl && !g_ascii_strncasecmp(w, tags[i].html, wl)) {
            if (close) close_tag(o, st, i);
            else if (st->len < 8) open_tag(o, st, i);
            break;
          }
        p = gt + 1;
        continue;
      }
    }
    if (*p == '&' || *p == '#') {
      gunichar c;
      int n = entity(p, end, &c);
      if (n) { put_char(o, c); p += n; continue; }
    }
    if (md && *p == '*' && p + 1 < end && p[1] == '*') {
      if (tag_open(st, bold)) close_tag(o, st, bold); else if (st->len < 8) open_tag(o, st, bold);
      p += 2;
      continue;
    }
    if (md && (*p == '*' || *p == '_') && (p == s || p[-1] == ' ' || tag_open(st, ital))) {
      if (tag_open(st, ital)) close_tag(o, st, ital); else if (st->len < 8) open_tag(o, st, ital);
      p++;
      continue;
    }
    if (!strncmp(p, "fa:fa-", 6) || !strncmp(p, "fab:fa-", 7)) {
      while (p < end && *p != ' ') p++;
      if (p < end) p++;
      continue;
    }
    if (md && *p == '\\' && p + 1 < end && p[1] == 'n') { g_string_append_c(o, '\n'); p += 2; continue; }
    gunichar c = g_utf8_get_char_validated(p, end - p);
    if (c == (gunichar)-1 || c == (gunichar)-2) { p++; continue; }
    put_char(o, c);
    p = g_utf8_next_char(p);
  }
  for (int i = st->len - 1; i >= 0; i--) g_string_append_printf(o, "</%s>", tags[g_array_index(st, int, i)].pango);
  g_array_unref(st);
  while (o->len && (o->str[o->len - 1] == ' ' || o->str[o->len - 1] == '\n')) g_string_truncate(o, o->len - 1);
  int lead = 0;
  while (lead < (int)o->len && (o->str[lead] == ' ' || o->str[lead] == '\n')) lead++;
  g_string_erase(o, 0, lead);
  return g_string_free(o, FALSE);
}

static void measure(MmText *t, double size) {
  PangoLayout *l = pango_layout_new(measure_ctx());
  PangoFontDescription *f = font(size);
  pango_layout_set_font_description(l, f);
  pango_font_description_free(f);
  pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
  if (!pango_parse_markup(t->markup, -1, 0, NULL, NULL, NULL, NULL)) {
    char *plain = g_markup_escape_text(t->markup, -1);
    g_free(t->markup);
    t->markup = plain;
  }
  pango_layout_set_markup(l, t->markup, -1);
  PangoRectangle r;
  pango_layout_get_extents(l, NULL, &r);
  if (r.width > 40 * size * PANGO_SCALE) {
    pango_layout_set_width(l, (int)(40 * size * PANGO_SCALE));
    pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
    pango_layout_get_extents(l, NULL, &r);
    r.width = (int)(40 * size * PANGO_SCALE);
  }
  t->w = *t->markup ? r.width / (double)PANGO_SCALE : 0;
  t->h = r.height / (double)PANGO_SCALE;
  g_object_unref(l);
}

MmText *mm_text_markup(const char *markup, double size) {
  MmText *t = g_new0(MmText, 1);
  t->markup = g_strdup(markup ? markup : "");
  t->size = size;
  measure(t, size);
  return t;
}

MmText *mm_text(const char *raw, int len, gboolean md, double size) {
  if (len < 0) len = raw ? strlen(raw) : 0;
  if (len > MM_MAX_LABEL) {
    len = MM_MAX_LABEL;
    while (len > 0 && ((guchar)raw[len] & 0xc0) == 0x80) len--;
  }
  char *m = to_markup(raw ? raw : "", len, md);
  MmText *t = mm_text_markup(m, size);
  g_free(m);
  return t;
}

void mm_text_free(MmText *t) {
  if (!t) return;
  g_free(t->markup);
  g_free(t);
}

void mm_text_draw_at(cairo_t *cr, const MmText *t, double x, double y, guint32 rgb, int align) {
  if (!t || !*t->markup) return;
  PangoLayout *l = pango_cairo_create_layout(cr);
  PangoContext *c = pango_layout_get_context(l);
  pango_cairo_context_set_font_options(c, pango_cairo_context_get_font_options(measure_ctx()));
  pango_layout_context_changed(l);
  PangoFontDescription *f = font(t->size > 0 ? t->size : MM_BASE);
  pango_layout_set_font_description(l, f);
  pango_font_description_free(f);
  pango_layout_set_alignment(l, align == 0 ? PANGO_ALIGN_LEFT : align == 2 ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_CENTER);
  pango_layout_set_width(l, (int)ceil((t->w + .5) * PANGO_SCALE));
  pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_markup(l, t->markup, -1);
  mm_set(cr, rgb, 1);
  cairo_move_to(cr, x, y);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
}

void mm_text_draw(cairo_t *cr, const MmText *t, double cx, double cy, guint32 rgb) {
  if (t) mm_text_draw_at(cr, t, cx - t->w / 2, cy - t->h / 2, rgb, 1);
}

char *mm_unquote(const char *s, int len, gboolean *md) {
  if (md) *md = FALSE;
  while (len > 0 && g_ascii_isspace(*s)) { s++; len--; }
  while (len > 0 && g_ascii_isspace(s[len - 1])) len--;
  if (len >= 2 && s[0] == '"' && s[len - 1] == '"') { s++; len -= 2; }
  if (len >= 2 && s[0] == '`' && s[len - 1] == '`') { s++; len -= 2; if (md) *md = TRUE; }
  return g_strndup(s, MAX(len, 0));
}

guint32 mm_c(const MmInk *k, guint32 design) { return od_theme_hex_in(k->t, design); }

void mm_set(cairo_t *cr, guint32 c, double a) { cairo_set_source_rgba(cr, (c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255., a); }

static double lin(double v) { return v <= .04045 ? v / 12.92 : pow((v + .055) / 1.055, 2.4); }
static double luma(guint32 c) { return .2126 * lin((c >> 16 & 255) / 255.) + .7152 * lin((c >> 8 & 255) / 255.) + .0722 * lin((c & 255) / 255.); }
guint32 mm_on(guint32 fill) { return luma(fill) > .26 ? 0x141414 : 0xf6f6f6; }

gboolean mm_color(const char *s, guint32 *out) {
  while (*s == ' ') s++;
  if (*s == '#') {
    s++;
    int n = 0;
    while (g_ascii_isxdigit(s[n])) n++;
    if (n == 3 || n == 4) {
      guint32 v = 0;
      for (int i = 0; i < 3; i++) { int d = g_ascii_xdigit_value(s[i]); v = v << 8 | (d * 17); }
      *out = v;
      return TRUE;
    }
    if (n == 6 || n == 8) {
      char b[7];
      memcpy(b, s, 6);
      b[6] = 0;
      *out = (guint32)strtoul(b, NULL, 16);
      return TRUE;
    }
    return FALSE;
  }
  if (!g_ascii_strncasecmp(s, "rgb", 3)) {
    const char *p = strchr(s, '(');
    if (!p) return FALSE;
    double v[3] = {0};
    for (int i = 0; i < 3; i++) {
      p++;
      char *e;
      v[i] = g_ascii_strtod(p, &e);
      if (e == p) return FALSE;
      p = e;
      while (*p == ' ' || *p == '%') p++;
      if (i < 2 && *p != ',' && *p != ' ') return FALSE;
    }
    *out = (guint32)CLAMP(v[0], 0, 255) << 16 | (guint32)CLAMP(v[1], 0, 255) << 8 | (guint32)CLAMP(v[2], 0, 255);
    return TRUE;
  }
  static const struct { const char *n; guint32 c; } names[] = {{"black", 0}, {"white", 0xffffff}, {"red", 0xff0000}, {"green", 0x008000},
    {"blue", 0x0000ff}, {"yellow", 0xffff00}, {"orange", 0xffa500}, {"purple", 0x800080}, {"pink", 0xffc0cb}, {"gray", 0x808080},
    {"grey", 0x808080}, {"lightgray", 0xd3d3d3}, {"lightgrey", 0xd3d3d3}, {"darkgray", 0xa9a9a9}, {"lightblue", 0xadd8e6},
    {"lightgreen", 0x90ee90}, {"lightyellow", 0xffffe0}, {"cyan", 0x00ffff}, {"magenta", 0xff00ff}, {"brown", 0xa52a2a},
    {"navy", 0x000080}, {"teal", 0x008080}, {"lime", 0x00ff00}, {"gold", 0xffd700}, {"violet", 0xee82ee}, {"aqua", 0x00ffff},
    {"darkblue", 0x00008b}, {"darkgreen", 0x006400}, {"darkred", 0x8b0000}, {"lavender", 0xe6e6fa}, {"salmon", 0xfa8072},
    {"coral", 0xff7f50}, {"tomato", 0xff6347}, {"khaki", 0xf0e68c}, {"beige", 0xf5f5dc}, {"silver", 0xc0c0c0}, {"maroon", 0x800000},
    {"olive", 0x808000}, {"indigo", 0x4b0082}, {"crimson", 0xdc143c}, {"skyblue", 0x87ceeb}, {"steelblue", 0x4682b4}};
  for (guint i = 0; i < G_N_ELEMENTS(names); i++) {
    size_t n = strlen(names[i].n);
    if (!g_ascii_strncasecmp(s, names[i].n, n) && !g_ascii_isalnum(s[n])) { *out = names[i].c; return TRUE; }
  }
  return FALSE;
}

const guint32 *mm_series(int *n) {
  static const guint32 c[] = {0x4f8ef7, 0xf2a43b, 0x45c08a, 0xe5626f, 0x9b7cf0, 0x3bbcc6, 0xee7ab4, 0xa8b84a,
                              0xd9894e, 0x7f95ad, 0x6f6ce8, 0xc9a43a};
  *n = G_N_ELEMENTS(c);
  return c;
}

void mm_round_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
  r = MIN(r, MIN(w, h) / 2);
  if (r <= 0) { cairo_rectangle(cr, x, y, w, h); return; }
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
}

void mm_arrow_head(cairo_t *cr, double x, double y, double dx, double dy, double s, int kind) {
  double l = hypot(dx, dy);
  if (l < 1e-9) { dx = 0; dy = 1; l = 1; }
  dx /= l;
  dy /= l;
  double nx = -dy, ny = dx;
  cairo_save(cr);
  cairo_set_dash(cr, NULL, 0, 0);
  if (kind == 1 || kind == 4) {
    cairo_move_to(cr, x, y);
    cairo_line_to(cr, x - dx * s + nx * s * .42, y - dy * s + ny * s * .42);
    if (kind == 1) cairo_line_to(cr, x - dx * s * .78, y - dy * s * .78);
    cairo_line_to(cr, x - dx * s - nx * s * .42, y - dy * s - ny * s * .42);
    if (kind == 1) { cairo_close_path(cr); cairo_fill(cr); }
    else { cairo_set_line_width(cr, MAX(1.2, cairo_get_line_width(cr))); cairo_stroke(cr); }
  } else if (kind == 2) {
    double r = s * .32;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x - dx * r, y - dy * r, r, 0, 2 * G_PI);
    cairo_fill(cr);
  } else if (kind == 3) {
    double r = s * .36, cx = x - dx * r * 1.4, cy = y - dy * r * 1.4;
    cairo_set_line_width(cr, MAX(1.5, cairo_get_line_width(cr)));
    cairo_move_to(cr, cx - r * (dx + nx), cy - r * (dy + ny));
    cairo_line_to(cr, cx + r * (dx + nx), cy + r * (dy + ny));
    cairo_move_to(cr, cx - r * (dx - nx), cy - r * (dy - ny));
    cairo_line_to(cr, cx + r * (dx - nx), cy + r * (dy - ny));
    cairo_stroke(cr);
  }
  cairo_restore(cr);
}

int mm_kind_of(const char *s) {
  static const struct { const char *w; int k; } words[] = {
    {"graph", MM_FLOW}, {"flowchart", MM_FLOW}, {"flowchart-elk", MM_FLOW}, {"sequenceDiagram", MM_SEQ}, {"pie", MM_PIE},
    {"stateDiagram", MM_STATE}, {"stateDiagram-v2", MM_STATE}, {"classDiagram", MM_CLASS}, {"classDiagram-v2", MM_CLASS},
    {"erDiagram", MM_ER}, {"gantt", MM_GANTT}, {"journey", MM_JOURNEY}, {"mindmap", MM_MINDMAP}, {"timeline", MM_GANTT},
    {"gitGraph", MM_GIT}, {"sankey-beta", MM_SANKEY}, {"sankey", MM_SANKEY}, {"C4Context", MM_C4}, {"C4Container", MM_C4},
    {"C4Component", MM_C4}, {"C4Dynamic", MM_C4}, {"C4Deployment", MM_C4}};
  size_t n = 0;
  while (s[n] && !g_ascii_isspace(s[n]) && s[n] != ';' && s[n] != ':') n++;
  for (guint i = 0; i < G_N_ELEMENTS(words); i++)
    if (strlen(words[i].w) == n && !strncmp(s, words[i].w, n)) return words[i].k;
  return MM_UNKNOWN;
}

static void add_line(MmSrc *s, const char *p, int len, int line) {
  int indent = 0;
  while (len > 0 && (*p == ' ' || *p == '\t')) { indent += *p == '\t' ? 4 : 1; p++; len--; }
  while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t' || p[len - 1] == '\r')) len--;
  if (len <= 0) return;
  MmLine *l = g_new(MmLine, 1);
  l->s = g_strndup(p, len);
  for (char *c = l->s; *c; c++) if (*c == '\t') *c = ' ';
  l->line = line;
  l->indent = indent;
  g_ptr_array_add(s->lines, l);
}

static void line_free(gpointer p) { MmLine *l = p; g_free(l->s); g_free(l); }

MmSrc *mm_src_split(const char *src, int len, gboolean semicolons) {
  MmSrc *s = g_new0(MmSrc, 1);
  s->lines = g_ptr_array_new_with_free_func(line_free);
  char *text = g_utf8_make_valid(src, len);
  char **lines = g_strsplit(text, "\n", -1);
  g_free(text);
  int i = 0;
  while (lines[i] && !*g_strstrip(lines[i])) i++;
  if (lines[i] && !strcmp(lines[i], "---")) {
    int j = i + 1;
    while (lines[j] && strcmp(g_strstrip(lines[j]), "---")) j++;
    if (lines[j]) {
      for (int k = i + 1; k < j; k++)
        if (g_str_has_prefix(lines[k], "title:")) { g_free(s->title); s->title = mm_unquote(lines[k] + 6, strlen(lines[k] + 6), NULL); }
      i = j + 1;
    }
  }
  gboolean first = TRUE;
  for (; lines[i]; i++) {
    char *l = lines[i];
    char *t = l;
    while (*t == ' ' || *t == '\t') t++;
    if (t[0] == '%' && t[1] == '%') continue;
    if (first) {
      if (!*g_strstrip(t)) continue;
      s->kind = mm_kind_of(t);
      first = FALSE;
      semicolons = semicolons && (s->kind == MM_FLOW);
      if (s->kind != MM_FLOW && s->kind != MM_PIE) { add_line(s, t, strlen(t), i + 1); continue; }
    }
    if (!semicolons) { add_line(s, l, strlen(l), i + 1); continue; }
    int depth = 0, from = 0;
    gboolean q = FALSE;
    for (int k = 0; l[k]; k++) {
      char c = l[k];
      if (c == '"') q = !q;
      else if (!q && (c == '[' || c == '(' || c == '{')) depth++;
      else if (!q && (c == ']' || c == ')' || c == '}')) depth = MAX(0, depth - 1);
      else if (c == ';' && !q && !depth) {
        int b = k - 1;
        while (b >= from && (g_ascii_isalnum(l[b]) || l[b] == '#')) b--;
        if (b >= from && (l[b] == '&' || l[b] == '#') && b < k - 1) continue;
        add_line(s, l + from, k - from, i + 1);
        from = k + 1;
      }
    }
    add_line(s, l + from, strlen(l + from), i + 1);
    if (s->lines->len > 20000) break;
  }
  g_strfreev(lines);
  if (first) s->kind = MM_NONE;
  return s;
}

void mm_src_free(MmSrc *s) {
  if (!s) return;
  g_ptr_array_unref(s->lines);
  g_free(s->title);
  g_free(s);
}

typedef struct { MmText *label, *legend; double v; } Slice;
struct MmPie {
  GPtrArray *slices;
  double total, r, legend_w, legend_h, top;
  MmText *title;
};

static void slice_free(gpointer p) { Slice *s = p; mm_text_free(s->label); mm_text_free(s->legend); g_free(s); }

MmPie *mm_pie_parse(MmSrc *s, MmErr *err) {
  MmPie *p = g_new0(MmPie, 1);
  p->slices = g_ptr_array_new_with_free_func(slice_free);
  gboolean show = FALSE;
  char *title = s->title ? g_strdup(s->title) : NULL;
  for (guint i = 0; i < s->lines->len; i++) {
    MmLine *l = s->lines->pdata[i];
    const char *t = l->s;
    if (i == 0) {
      t += 3;
      while (*t == ' ') t++;
      if (g_str_has_prefix(t, "showData")) { show = TRUE; t += 8; while (*t == ' ') t++; }
      if (!*t) continue;
    }
    if (g_str_has_prefix(t, "showData")) { show = TRUE; continue; }
    if (g_str_has_prefix(t, "title") && (t[5] == ' ' || !t[5])) { g_free(title); title = mm_unquote(t + 5, strlen(t + 5), NULL); continue; }
    if (g_str_has_prefix(t, "accTitle") || g_str_has_prefix(t, "accDescr")) continue;
    const char *colon = strrchr(t, ':');
    if (!colon || *t != '"') { err->line = l->line; err->why = OD_MERMAID_SYNTAX; goto bad; }
    char *e;
    double v = g_ascii_strtod(colon + 1, &e);
    while (*e == ' ') e++;
    if (e == colon + 1 || *e || !isfinite(v) || v < 0) { err->line = l->line; err->why = OD_MERMAID_SYNTAX; goto bad; }
    if (p->slices->len >= MM_MAX_ITEMS) { err->why = OD_MERMAID_TOO_BIG; goto bad; }
    char *name = mm_unquote(t, colon - t, NULL);
    Slice *sl = g_new0(Slice, 1);
    sl->v = v;
    char *ln = show ? g_strdup_printf("%s [%g]", name, v) : g_strdup(name);
    sl->legend = mm_text(ln, -1, FALSE, MM_BASE);
    g_free(ln);
    g_free(name);
    g_ptr_array_add(p->slices, sl);
    p->total += v;
  }
  if (!p->slices->len || p->total <= 0) { err->why = OD_MERMAID_EMPTY; goto bad; }
  p->r = 120;
  double lh = 0;
  for (guint i = 0; i < p->slices->len; i++) {
    Slice *sl = p->slices->pdata[i];
    char pc[32];
    g_snprintf(pc, sizeof pc, "%.0f%%", 100 * sl->v / p->total);
    sl->label = mm_text(pc, -1, FALSE, MM_BASE * .92);
    p->legend_w = MAX(p->legend_w, sl->legend->w + 26);
    lh += MAX(sl->legend->h, 16) + 6;
  }
  p->legend_h = lh;
  if (title) {
    char *b = g_markup_printf_escaped("<b>%s</b>", title);
    p->title = mm_text_markup(b, MM_BASE * 1.15);
    g_free(b);
    p->top = p->title->h + 14;
  }
  g_free(title);
  return p;
bad:
  g_free(title);
  mm_pie_free(p);
  return NULL;
}

void mm_pie_size(MmPie *p, double *w, double *h) {
  double body = 2 * p->r + 36 + p->legend_w;
  *w = MAX(body, p->title ? p->title->w : 0) + 8;
  *h = p->top + MAX(2 * p->r, p->legend_h) + 8;
}

void mm_pie_draw(MmPie *p, cairo_t *cr, const MmInk *k) {
  double w, h;
  mm_pie_size(p, &w, &h);
  if (p->title) mm_text_draw(cr, p->title, w / 2, p->title->h / 2, mm_c(k, MM_INK));
  double cx = 4 + p->r, cy = p->top + MAX(p->r, p->legend_h / 2), a = -G_PI / 2;
  int nc;
  const guint32 *col = mm_series(&nc);
  for (guint i = 0; i < p->slices->len; i++) {
    Slice *sl = p->slices->pdata[i];
    double da = 2 * G_PI * sl->v / p->total;
    guint32 c = mm_c(k, col[i % nc]);
    if (p->slices->len == 1) cairo_arc(cr, cx, cy, p->r, 0, 2 * G_PI);
    else { cairo_move_to(cr, cx, cy); cairo_arc(cr, cx, cy, p->r, a, a + da); cairo_close_path(cr); }
    mm_set(cr, c, 1);
    cairo_fill_preserve(cr);
    mm_set(cr, k->ground, 1);
    cairo_set_line_width(cr, p->slices->len > 1 ? 2 : 0);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    if (p->slices->len > 1) cairo_stroke(cr); else cairo_new_path(cr);
    if (da > .28 && da * p->r * .64 > sl->label->w + 10) {
      double m = a + da / 2, rr = p->r * (p->slices->len == 1 ? 0 : .64);
      mm_text_draw(cr, sl->label, cx + rr * cos(m), cy + rr * sin(m), mm_on(c));
    }
    a += da;
  }
  double lx = cx + p->r + 36, ly = cy - p->legend_h / 2;
  for (guint i = 0; i < p->slices->len; i++) {
    Slice *sl = p->slices->pdata[i];
    double rh = MAX(sl->legend->h, 16);
    mm_round_rect(cr, lx, ly + (rh - 14) / 2, 14, 14, 3);
    mm_set(cr, mm_c(k, col[i % nc]), 1);
    cairo_fill(cr);
    mm_text_draw_at(cr, sl->legend, lx + 24, ly + (rh - sl->legend->h) / 2, mm_c(k, MM_INK), 0);
    ly += rh + 6;
  }
}

void mm_pie_free(MmPie *p) {
  if (!p) return;
  g_ptr_array_unref(p->slices);
  mm_text_free(p->title);
  g_free(p);
}

OdMermaid *od_mermaid_new(const char *src, int len, int *why, int *line) {
  int w0 = 0, l0 = 0;
  if (!why) why = &w0;
  if (!line) line = &l0;
  *why = OD_MERMAID_OK;
  *line = 0;
  if (!src) { *why = OD_MERMAID_EMPTY; return NULL; }
  if (len < 0) len = strlen(src);
  if (len > MM_MAX_SRC) { *why = OD_MERMAID_TOO_BIG; return NULL; }
  MmSrc *s = mm_src_split(src, len, TRUE);
  if (s->kind == MM_NONE) { *why = OD_MERMAID_EMPTY; mm_src_free(s); return NULL; }
  if (s->kind == MM_UNKNOWN) { *why = OD_MERMAID_UNKNOWN; mm_src_free(s); return NULL; }
  if (s->lines->len > 20000) { *why = OD_MERMAID_TOO_BIG; mm_src_free(s); return NULL; }
  OdMermaid *d = g_new0(OdMermaid, 1);
  d->kind = s->kind;
  MmErr err = {0, OD_MERMAID_SYNTAX};
  gboolean ok = FALSE;
  switch (s->kind) {
  case MM_FLOW: case MM_STATE: case MM_CLASS: case MM_ER: case MM_C4:
    ok = (d->g = mm_graph_parse(s, s->kind, &err)) != NULL;
    if (ok) mm_graph_size(d->g, &d->w, &d->h);
    break;
  case MM_SEQ:
    ok = (d->seq = mm_seq_parse(s, &err)) != NULL;
    if (ok) mm_seq_size(d->seq, &d->w, &d->h);
    break;
  case MM_PIE:
    ok = (d->pie = mm_pie_parse(s, &err)) != NULL;
    if (ok) mm_pie_size(d->pie, &d->w, &d->h);
    break;
  case MM_GANTT: case MM_JOURNEY:
    ok = (d->gantt = mm_gantt_parse(s, s->kind, &err)) != NULL;
    if (ok) mm_gantt_size(d->gantt, &d->w, &d->h);
    break;
  case MM_MINDMAP:
    ok = (d->mind = mm_mind_parse(s, &err)) != NULL;
    if (ok) mm_mind_size(d->mind, &d->w, &d->h);
    break;
  case MM_GIT:
    ok = (d->git = mm_git_parse(s, &err)) != NULL;
    if (ok) mm_git_size(d->git, &d->w, &d->h);
    break;
  case MM_SANKEY:
    ok = (d->sankey = mm_sankey_parse(s, &err)) != NULL;
    if (ok) mm_sankey_size(d->sankey, &d->w, &d->h);
    break;
  }
  if (ok && s->title && *s->title && (d->g || d->seq || d->mind || d->git || d->sankey)) {
    char *b = g_markup_printf_escaped("<b>%s</b>", s->title);
    d->title = mm_text_markup(b, MM_BASE * 1.15);
    g_free(b);
  }
  mm_src_free(s);
  if (!ok) {
    *why = err.why ? err.why : OD_MERMAID_SYNTAX;
    *line = err.line;
    od_mermaid_free(d);
    return NULL;
  }
  if (d->title) {
    d->w = MAX(d->w, d->title->w);
    d->h += d->title->h + 12;
  }
  if (!(d->w > 0 && d->h > 0 && d->w < 1e6 && d->h < 1e6)) { *why = OD_MERMAID_TOO_BIG; od_mermaid_free(d); return NULL; }
  return d;
}

void od_mermaid_free(OdMermaid *d) {
  if (!d) return;
  mm_graph_free(d->g);
  mm_seq_free(d->seq);
  mm_pie_free(d->pie);
  mm_gantt_free(d->gantt);
  mm_mind_free(d->mind);
  mm_git_free(d->git);
  mm_sankey_free(d->sankey);
  mm_text_free(d->title);
  g_free(d);
}

void od_mermaid_size(const OdMermaid *d, double px, double *w, double *h) {
  double s = px / MM_BASE;
  if (w) *w = d ? d->w * s : 0;
  if (h) *h = d ? d->h * s : 0;
}

void od_mermaid_draw(const OdMermaid *d, cairo_t *cr, double x, double y, double px, const OdTheme *theme, guint32 ground) {
  if (!d) return;
  MmInk k = {theme ? theme : od_theme(), ground};
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, px / MM_BASE, px / MM_BASE);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  if (d->title) {
    mm_text_draw(cr, d->title, d->w / 2, d->title->h / 2, mm_c(&k, MM_INK));
    cairo_translate(cr, 0, d->title->h + 12);
  }
  if (d->g) {
    double gw, gh;
    mm_graph_size(d->g, &gw, &gh);
    cairo_translate(cr, (d->w - gw) / 2, 0);
    mm_graph_draw(d->g, cr, &k);
  } else if (d->seq) {
    double sw, sh;
    mm_seq_size(d->seq, &sw, &sh);
    cairo_translate(cr, (d->w - sw) / 2, 0);
    mm_seq_draw(d->seq, cr, &k);
  } else if (d->pie) mm_pie_draw(d->pie, cr, &k);
  else if (d->gantt) mm_gantt_draw(d->gantt, cr, &k);
  else if (d->mind) {
    double mw, mh;
    mm_mind_size(d->mind, &mw, &mh);
    cairo_translate(cr, (d->w - mw) / 2, 0);
    mm_mind_draw(d->mind, cr, &k);
  } else if (d->git) {
    double gw, gh;
    mm_git_size(d->git, &gw, &gh);
    cairo_translate(cr, (d->w - gw) / 2, 0);
    mm_git_draw(d->git, cr, &k);
  } else if (d->sankey) {
    double sw, sh;
    mm_sankey_size(d->sankey, &sw, &sh);
    cairo_translate(cr, (d->w - sw) / 2, 0);
    mm_sankey_draw(d->sankey, cr, &k);
  }
  cairo_restore(cr);
}

char *od_mermaid_why(int why, int line) {
  switch (why) {
  case OD_MERMAID_UNKNOWN: return g_strdup(_("Схема Mermaid этого вида не показывается, виден её текст"));
  case OD_MERMAID_TOO_BIG: return g_strdup(_("Схема Mermaid слишком большая, виден её текст"));
  case OD_MERMAID_EMPTY: return g_strdup(_("Схема Mermaid пустая"));
  default:
    if (line > 0) return g_strdup_printf(_("В схеме Mermaid ошибка в строке %d, виден её текст"), line);
    return g_strdup(_("В схеме Mermaid ошибка, виден её текст"));
  }
}

typedef struct {
  OdMermaid *d;
  double px;
  int max_w;
} View;

static void view_free(gpointer p) {
  View *v = p;
  od_mermaid_free(v->d);
  g_free(v);
}

static double view_pad(View *v) { return ceil(v->px * .5); }

static void view_request(GtkWidget *w, View *v) {
  double nw, nh;
  od_mermaid_size(v->d, v->px, &nw, &nh);
  double s = 1;
  if (v->max_w > 0 && nw > v->max_w) s = MAX(.2, v->max_w / nw);
  gtk_widget_set_size_request(w, (int)ceil(nw * s) + 2, (int)ceil(nh * s + 2 * view_pad(v)));
}

static gboolean view_draw(GtkWidget *w, cairo_t *cr, View *v) {
  double nw, nh;
  od_mermaid_size(v->d, v->px, &nw, &nh);
  int aw = gtk_widget_get_allocated_width(w);
  double s = nw > aw - 2 && nw > 0 ? MAX(.2, (aw - 2) / nw) : 1;
  od_mermaid_draw(v->d, cr, MAX(1, (aw - nw * s) / 2), view_pad(v), v->px * s, od_theme(), od_theme_hex(0x000000));
  return FALSE;
}

GtkWidget *od_mermaid_view_new(const char *src, int len, double px, int *why, int *line) {
  OdMermaid *d = od_mermaid_new(src, len, why, line);
  if (!d) return NULL;
  GtkWidget *w = gtk_drawing_area_new();
  View *v = g_new0(View, 1);
  v->d = d;
  v->px = px;
  g_object_set_data_full(G_OBJECT(w), "od-mermaid", v, view_free);
  g_signal_connect(w, "draw", G_CALLBACK(view_draw), v);
  view_request(w, v);
  return w;
}

void od_mermaid_view_set_px(GtkWidget *w, double px) {
  View *v = w ? g_object_get_data(G_OBJECT(w), "od-mermaid") : NULL;
  if (!v || fabs(v->px - px) < .01) return;
  v->px = px;
  view_request(w, v);
  gtk_widget_queue_resize(w);
}

gboolean od_mermaid_view_fit(GtkWidget *w, int max_w) {
  View *v = w ? g_object_get_data(G_OBJECT(w), "od-mermaid") : NULL;
  if (!v) return FALSE;
  if (v->max_w != max_w) {
    v->max_w = max_w;
    view_request(w, v);
  }
  return TRUE;
}

typedef struct { OdMermaid *d; double px; } Paper;

static void paper_draw(TprDrawn *t, cairo_t *cr, double x, double baseline) {
  Paper *p = t->data;
  od_mermaid_draw(p->d, cr, x, baseline - t->ascent, p->px, od_theme_find("light"), 0xffffff);
}

static void paper_free(TprDrawn *t) {
  Paper *p = t->data;
  od_mermaid_free(p->d);
  g_free(p);
}

TprDrawn *od_mermaid_tpr_fence(const char *lang, const char *body, gsize len, double width, double size) {
  OdMermaid *d = od_mermaid_new(body, (int)MIN(len, (gsize)G_MAXINT), NULL, NULL);
  if (!d) return NULL;
  Paper *p = g_new0(Paper, 1);
  p->d = d;
  p->px = size > 0 ? size : 10.5;
  TprDrawn *t = tpr_drawn_new();
  od_mermaid_size(d, p->px, &t->w, &t->ascent);
  t->descent = 0;
  t->data = p;
  t->draw = paper_draw;
  t->free = paper_free;
  return t;
}

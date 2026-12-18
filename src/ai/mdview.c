#include "theme.h"
#include "ai/mdview.h"
#include "i18n.h"
#include "mode.h"
#include "ui.h"
#include "mathtex.h"
#include "mdmath.h"
#include "mermaid.h"
#include <librsvg/rsvg.h>
#include <math.h>
#include <md4c.h>
#include <string.h>

typedef enum { SP_BOLD, SP_ITALIC, SP_STRIKE, SP_CODE, SP_LINK, SP_DOC, SP_ICON, SP_MATH } SpanKind;
typedef struct { SpanKind kind; int a, b; char *ref; } Span;

static void span_clear(gpointer p) { g_free(((Span *)p)->ref); }

#define OD_TYPE_RICH (od_rich_get_type())
G_DECLARE_FINAL_TYPE(OdRich, od_rich, OD, RICH, GtkDrawingArea)

struct _OdRich {
  GtkDrawingArea parent;
  PangoLayout *layout;
  char *text;
  GArray *spans;
  gboolean wrap;
  int sel_a, sel_b;
  gboolean selecting;
  double scale;
  gboolean bold;
  int fade;
  double fade_shift;
  void (*link)(OdRich *self, const char *href);
  GtkWidget *view;
  char *marker;
};
G_DEFINE_TYPE(OdRich, od_rich, GTK_TYPE_DRAWING_AREA)

#define LIST_STEP 28
#define LIST_GAP 7

static OdMath *chat_math(const char *tex, double px) {
  static GHashTable *cache;
  if (!cache) cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)od_math_free);
  if (g_hash_table_size(cache) > 400) g_hash_table_remove_all(cache);
  char *key = g_strdup_printf("%.2f|%s", px, tex);
  OdMath *m = g_hash_table_lookup(cache, key);
  if (!m) { m = od_math_new(tex, -1, FALSE, px); g_hash_table_insert(cache, key, m); }
  else g_free(key);
  return m;
}

static double layout_px(PangoLayout *l) {
  const PangoFontDescription *fd = pango_context_get_font_description(pango_layout_get_context(l));
  double size = fd ? pango_font_description_get_size(fd) / (double)PANGO_SCALE : 11;
  if (fd && !pango_font_description_get_size_is_absolute(fd)) {
    double dpi = pango_cairo_context_get_resolution(pango_layout_get_context(l));
    size *= (dpi > 0 ? dpi : 96) / 72.;
  }
  return CLAMP(size, 6, 60);
}

static void shape_icon(cairo_t *cr, PangoAttrShape *a, gboolean path, gpointer data) {
  OdRich *self = data;
  const char *name = a->data;
  if (path || !name) return;
  if (name[0] == '\1') {
    double x, y;
    cairo_get_current_point(cr, &x, &y);
    od_math_draw(chat_math(name + 1, layout_px(self->layout)), cr, x, y);
    return;
  }
  char *res = g_strdup_printf("/docs/icons/%s.svg", name);
  GBytes *b = g_resources_lookup_data(res, 0, NULL);
  g_free(res);
  if (!b) return;
  RsvgHandle *h = rsvg_handle_new_from_data(g_bytes_get_data(b, NULL), g_bytes_get_size(b), NULL);
  g_bytes_unref(b);
  if (!h) return;
  char css[32];
  g_snprintf(css, sizeof css, "svg{color:#%06x}", od_theme_hex(0xf2f2f2) & 0xffffff);
  rsvg_handle_set_stylesheet(h, (const guint8 *)css, strlen(css), NULL);
  double x, y, s = PANGO_PIXELS(a->ink_rect.height), w = PANGO_PIXELS(a->ink_rect.width);
  cairo_get_current_point(cr, &x, &y);
  y += PANGO_PIXELS(a->ink_rect.y);
  x += 2;
  w -= 4;
  double r = 5;
  cairo_new_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + s - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + s - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
  od_src(cr, .145, 1);
  cairo_fill_preserve(cr);
  od_src(cr, .23, 1);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  RsvgRectangle vp = {x + 3, y + 3, w - 6, s - 6};
  rsvg_handle_render_document(h, cr, &vp, NULL);
  g_object_unref(h);
  (void)self;
}

static gpointer copy_name(gconstpointer p) { return g_strdup(p); }

static void add(PangoAttrList *l, PangoAttribute *a, int from, int to) {
  a->start_index = from;
  a->end_index = to;
  pango_attr_list_insert(l, a);
}

static void restyle(OdRich *self) {
  PangoAttrList *l = pango_attr_list_new();
  int n = strlen(self->text);
  GdkRGBA link = od_theme_rgba(0x8fc2ff), ink = od_theme_rgba(0xffffff), box = od_theme_rgba(0x2a2a2a), ground = od_theme_rgba(0);
  if (self->scale != 1) add(l, pango_attr_scale_new(self->scale), 0, n);
  if (self->bold) add(l, pango_attr_weight_new(PANGO_WEIGHT_BOLD), 0, n);
  for (guint i = 0; i < self->spans->len; i++) {
    Span *s = &g_array_index(self->spans, Span, i);
    switch (s->kind) {
    case SP_BOLD: add(l, pango_attr_weight_new(PANGO_WEIGHT_BOLD), s->a, s->b); break;
    case SP_ITALIC: add(l, pango_attr_style_new(PANGO_STYLE_ITALIC), s->a, s->b); break;
    case SP_STRIKE: add(l, pango_attr_strikethrough_new(TRUE), s->a, s->b); break;
    case SP_CODE:
      add(l, pango_attr_family_new("JetBrains Mono, Noto Sans Mono, monospace"), s->a, s->b);
      add(l, pango_attr_scale_new(.9 * self->scale), s->a, s->b);
      add(l, pango_attr_background_new(box.red * 65535, box.green * 65535, box.blue * 65535), s->a, s->b);
      break;
    case SP_DOC:
      add(l, pango_attr_foreground_new(link.red * 65535, link.green * 65535, link.blue * 65535), s->a, s->b);
      add(l, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE), s->a, s->b);
      add(l, pango_attr_underline_color_new(link.red * 40000, link.green * 40000, link.blue * 40000), s->a, s->b);
      add(l, pango_attr_weight_new(PANGO_WEIGHT_SEMIBOLD), s->a, s->b);
      break;
    case SP_LINK:
      add(l, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE), s->a, s->b);
      add(l, pango_attr_foreground_new(ink.red * 65535, ink.green * 65535, ink.blue * 65535), s->a, s->b);
      break;
    case SP_MATH: {
      double w, as, de;
      od_math_extents(chat_math(s->ref + 1, layout_px(self->layout)), &w, &as, &de);
      PangoRectangle r = {0, -(int)ceil(as + 1) * PANGO_SCALE, (int)ceil(w + 2) * PANGO_SCALE, (int)ceil(as + de + 2) * PANGO_SCALE};
      add(l, pango_attr_shape_new_with_data(&r, &r, g_strdup(s->ref), copy_name, g_free), s->a, s->b);
      break;
    }
    case SP_ICON: {
      PangoRectangle r = {0, -15 * PANGO_SCALE, 24 * PANGO_SCALE, 20 * PANGO_SCALE};
      add(l, pango_attr_shape_new_with_data(&r, &r, g_strdup(s->ref), copy_name, g_free), s->a, s->b);
      break;
    }
    }
  }
  if (self->sel_a != self->sel_b) {
    int a = MIN(self->sel_a, self->sel_b), b = MAX(self->sel_a, self->sel_b);
    add(l, pango_attr_background_new(ink.red * 65535, ink.green * 65535, ink.blue * 65535), a, b);
    add(l, pango_attr_foreground_new(ground.red * 65535, ground.green * 65535, ground.blue * 65535), a, b);
  }
  if (self->fade > 0) {
    const char *end = self->text + n, *p = end;
    for (int i = 0; i < self->fade && p > self->text; i++) {
      const char *q = g_utf8_prev_char(p);
      double a = CLAMP((i + self->fade_shift) / self->fade, 0, 1);
      add(l, pango_attr_foreground_alpha_new(MAX(1, (int)(a * a * 65535))), q - self->text, p - self->text);
      p = q;
    }
  }
  pango_layout_set_attributes(self->layout, l);
  pango_attr_list_unref(l);
}

static void rich_update(OdRich *self) {
  pango_layout_set_text(self->layout, self->text, -1);
  restyle(self);
  gtk_widget_queue_resize(GTK_WIDGET(self));
}

static void rich_style(GtkWidget *w) {
  GTK_WIDGET_CLASS(od_rich_parent_class)->style_updated(w);
  pango_layout_context_changed(OD_RICH(w)->layout);
  gtk_widget_queue_resize(w);
}

static GtkSizeRequestMode rich_mode(GtkWidget *w) { return OD_RICH(w)->wrap ? GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH : GTK_SIZE_REQUEST_CONSTANT_SIZE; }

static GtkBorder inset(GtkWidget *w) {
  GtkStyleContext *c = gtk_widget_get_style_context(w);
  GtkBorder p, b;
  gtk_style_context_get_padding(c, gtk_widget_get_state_flags(w), &p);
  gtk_style_context_get_border(c, gtk_widget_get_state_flags(w), &b);
  return (GtkBorder){p.left + b.left + (OD_RICH(w)->marker ? LIST_STEP : 0), p.right + b.right, p.top + b.top, p.bottom + b.bottom};
}

static void rich_pref_w(GtkWidget *w, int *min, int *nat) {
  OdRich *self = OD_RICH(w);
  int pw, old = pango_layout_get_width(self->layout);
  pango_layout_set_width(self->layout, -1);
  pango_layout_get_pixel_size(self->layout, &pw, NULL);
  pango_layout_set_width(self->layout, old);
  GtkBorder i = inset(w);
  pw += 1 + i.left + i.right;
  *nat = pw;
  *min = self->wrap ? MIN(pw, 24 + i.left + i.right) : pw;
}
static void rich_pref_hw(GtkWidget *w, int width, int *min, int *nat) {
  GtkBorder i = inset(w);
  width -= i.left + i.right;
  OdRich *self = OD_RICH(w);
  int h, old = pango_layout_get_width(self->layout);
  pango_layout_set_width(self->layout, self->wrap ? MAX(width, 1) * PANGO_SCALE : -1);
  pango_layout_get_pixel_size(self->layout, NULL, &h);
  pango_layout_set_width(self->layout, old);
  *min = *nat = h + i.top + i.bottom;
}
static void rich_pref_h(GtkWidget *w, int *min, int *nat) { rich_pref_hw(w, 320, min, nat); }

static void rich_alloc(GtkWidget *w, GtkAllocation *a) {
  GTK_WIDGET_CLASS(od_rich_parent_class)->size_allocate(w, a);
  GtkBorder i = inset(w);
  gboolean fixed = OD_RICH(w)->wrap || pango_layout_get_alignment(OD_RICH(w)->layout) != PANGO_ALIGN_LEFT;
  pango_layout_set_width(OD_RICH(w)->layout, fixed ? MAX(1, a->width - i.left - i.right) * PANGO_SCALE : -1);
}

static void draw_marker(OdRich *self, cairo_t *cr, GtkBorder in) {
  double base = in.top + pango_layout_get_baseline(self->layout) / (double)PANGO_SCALE, right = in.left - LIST_GAP;
  od_src(cr, .62, 1);
  if (!strcmp(self->marker, "☐") || !strcmp(self->marker, "☑")) {
    double s = 12, x = right - s, y = base - s + 1.5;
    cairo_set_line_width(cr, 1.5);
    cairo_rectangle(cr, x, y, s, s);
    cairo_stroke(cr);
    if (!strcmp(self->marker, "☑")) {
      od_src(cr, 1, 1);
      cairo_move_to(cr, x + 2.5, y + 6.2); cairo_line_to(cr, x + 5.1, y + 8.8); cairo_line_to(cr, x + 9.6, y + 3.4);
      cairo_stroke(cr);
    }
    return;
  }
  PangoLayout *l = gtk_widget_create_pango_layout(GTK_WIDGET(self), self->marker);
  PangoAttrList *a = pango_attr_list_new();
  pango_attr_list_insert(a, pango_attr_font_features_new("tnum"));
  if (self->scale != 1) pango_attr_list_insert(a, pango_attr_scale_new(self->scale));
  pango_layout_set_attributes(l, a);
  pango_attr_list_unref(a);
  int lw;
  pango_layout_get_pixel_size(l, &lw, NULL);
  double k = lw > right ? right / lw : 1;
  cairo_save(cr);
  cairo_translate(cr, right - lw * k, base - pango_layout_get_baseline(l) / (double)PANGO_SCALE * k);
  cairo_scale(cr, k, k);
  cairo_move_to(cr, 0, 0);
  pango_cairo_show_layout(cr, l);
  cairo_restore(cr);
  g_object_unref(l);
}

static gboolean rich_draw(GtkWidget *w, cairo_t *cr) {
  OdRich *self = OD_RICH(w);
  GdkRGBA c;
  GtkBorder in = inset(w);
  int aw = gtk_widget_get_allocated_width(w), ah = gtk_widget_get_allocated_height(w);
  gtk_render_background(gtk_widget_get_style_context(w), cr, 0, 0, aw, ah);
  gtk_render_frame(gtk_widget_get_style_context(w), cr, 0, 0, aw, ah);
  gtk_style_context_get_color(gtk_widget_get_style_context(w), gtk_widget_get_state_flags(w), &c);
  if (self->marker) draw_marker(self, cr, in);
  gdk_cairo_set_source_rgba(cr, &c);
  pango_cairo_context_set_shape_renderer(pango_layout_get_context(self->layout), shape_icon, self, NULL);
  cairo_move_to(cr, in.left, in.top);
  pango_cairo_show_layout(cr, self->layout);
  return FALSE;
}

static int index_at(OdRich *self, double x, double y, gboolean *inside) {
  GtkBorder b = inset(GTK_WIDGET(self));
  x -= b.left;
  y -= b.top;
  int i, trail;
  gboolean in = pango_layout_xy_to_index(self->layout, x * PANGO_SCALE, y * PANGO_SCALE, &i, &trail);
  if (inside) *inside = in;
  const char *p = self->text + i;
  if (!inside) while (trail-- > 0 && *p) p = g_utf8_next_char(p);
  return p - self->text;
}

static Span *link_at(OdRich *self, double x, double y) {
  gboolean in;
  int i = index_at(self, x, y, &in);
  for (guint k = 0; in && k < self->spans->len; k++) {
    Span *s = &g_array_index(self->spans, Span, k);
    if ((s->kind == SP_LINK || s->kind == SP_DOC) && i >= s->a && i < s->b) return s;
  }
  return NULL;
}

static char *selected(OdRich *self) {
  int a = MIN(self->sel_a, self->sel_b), b = MAX(self->sel_a, self->sel_b);
  if (a == b) return NULL;
  char *raw = g_strndup(self->text + a, b - a), **p = g_strsplit(raw, "\xef\xbf\xbc", -1), *t = g_strjoinv("", p);
  g_free(raw); g_strfreev(p);
  return t;
}

static void select_range(OdRich *self, int a, int b) {
  self->sel_a = a;
  self->sel_b = b;
  restyle(self);
  gtk_widget_queue_draw(GTK_WIDGET(self));
}

static gboolean rich_focus_out(GtkWidget *w, GdkEventFocus *e) {
  if (OD_RICH(w)->sel_a != OD_RICH(w)->sel_b) select_range(OD_RICH(w), 0, 0);
  return FALSE;
}

static gboolean rich_press(GtkWidget *w, GdkEventButton *e) {
  OdRich *self = OD_RICH(w);
  if (e->button != 1) return FALSE;
  int i = index_at(self, e->x, e->y, NULL);
  gtk_widget_grab_focus(w);
  if (e->type == GDK_2BUTTON_PRESS) {
    int n;
    const PangoLogAttr *la = pango_layout_get_log_attrs_readonly(self->layout, &n);
    int c = g_utf8_pointer_to_offset(self->text, self->text + i), a = c, b = c;
    while (a > 0 && !la[a].is_word_start) a--;
    while (b < n - 1 && !la[b].is_word_end) b++;
    select_range(self, g_utf8_offset_to_pointer(self->text, a) - self->text, g_utf8_offset_to_pointer(self->text, b) - self->text);
  } else if (e->type == GDK_3BUTTON_PRESS) select_range(self, 0, strlen(self->text));
  else if (e->type == GDK_BUTTON_PRESS) {
    self->selecting = TRUE;
    select_range(self, i, i);
  }
  return TRUE;
}

static gboolean rich_motion(GtkWidget *w, GdkEventMotion *e) {
  OdRich *self = OD_RICH(w);
  if (self->selecting) select_range(self, self->sel_a, index_at(self, e->x, e->y, NULL));
  GdkCursor *c = gdk_cursor_new_from_name(gtk_widget_get_display(w), link_at(self, e->x, e->y) ? "pointer" : "text");
  gdk_window_set_cursor(gtk_widget_get_window(w), c);
  g_clear_object(&c);
  return FALSE;
}

static gboolean rich_release(GtkWidget *w, GdkEventButton *e) {
  OdRich *self = OD_RICH(w);
  gboolean was = self->selecting;
  self->selecting = FALSE;
  if (e->button != 1 || !was) return FALSE;
  char *t = selected(self);
  if (t) gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_PRIMARY), t, -1);
  else {
    Span *s = link_at(self, e->x, e->y);
    if (s && self->link) { char *ref = g_strdup(s->ref); self->link(self, ref); g_free(ref); }
  }
  g_free(t);
  return TRUE;
}

static gboolean rich_key(GtkWidget *w, GdkEventKey *e) {
  OdRich *self = OD_RICH(w);
  if (!(e->state & GDK_CONTROL_MASK)) return FALSE;
  guint k = gdk_keyval_to_lower(e->keyval);
  if (k == GDK_KEY_a) { select_range(self, 0, strlen(self->text)); return TRUE; }
  if (k == GDK_KEY_c || k == GDK_KEY_Insert) {
    char *t = selected(self);
    if (t) gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), t, -1);
    g_free(t);
    return t != NULL;
  }
  return FALSE;
}

static void rich_finalize(GObject *o) {
  OdRich *self = OD_RICH(o);
  g_object_unref(self->layout);
  g_free(self->text);
  g_free(self->marker);
  g_array_unref(self->spans);
  G_OBJECT_CLASS(od_rich_parent_class)->finalize(o);
}

static void od_rich_class_init(OdRichClass *k) {
  GtkWidgetClass *w = GTK_WIDGET_CLASS(k);
  G_OBJECT_CLASS(k)->finalize = rich_finalize;
  w->draw = rich_draw;
  w->style_updated = rich_style;
  w->get_request_mode = rich_mode;
  w->get_preferred_width = rich_pref_w;
  w->get_preferred_height = rich_pref_h;
  w->get_preferred_height_for_width = rich_pref_hw;
  w->size_allocate = rich_alloc;
  w->button_press_event = rich_press;
  w->button_release_event = rich_release;
  w->motion_notify_event = rich_motion;
  w->key_press_event = rich_key;
  w->focus_out_event = rich_focus_out;
  gtk_widget_class_set_css_name(w, "odrich");
}

static GArray *spans_new(void) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(Span));
  g_array_set_clear_func(a, span_clear);
  return a;
}

static void od_rich_init(OdRich *self) {
  self->layout = gtk_widget_create_pango_layout(GTK_WIDGET(self), "");
  pango_layout_set_wrap(self->layout, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_line_spacing(self->layout, 1.22);
  self->text = g_strdup("");
  self->spans = spans_new();
  self->wrap = TRUE;
  self->scale = 1;
  gtk_widget_set_can_focus(GTK_WIDGET(self), TRUE);
  gtk_widget_add_events(GTK_WIDGET(self), GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_KEY_PRESS_MASK);
}

static gboolean same_spans(GArray *a, GArray *b) {
  if (a->len != b->len) return FALSE;
  for (guint i = 0; i < a->len; i++) {
    Span *x = &g_array_index(a, Span, i), *y = &g_array_index(b, Span, i);
    if (x->kind != y->kind || x->a != y->a || x->b != y->b || g_strcmp0(x->ref, y->ref)) return FALSE;
  }
  return TRUE;
}

static void rich_set(OdRich *self, const char *text, GArray *spans, int fade, double shift) {
  gboolean same = !strcmp(self->text, text) && same_spans(self->spans, spans);
  if (same && fade == self->fade && shift == self->fade_shift) return;
  self->fade = fade;
  self->fade_shift = shift;
  if (same) { restyle(self); gtk_widget_queue_draw(GTK_WIDGET(self)); return; }
  g_free(self->text);
  self->text = g_strdup(text);
  g_array_unref(self->spans);
  self->spans = g_array_ref(spans);
  int n = strlen(text);
  self->sel_a = MIN(self->sel_a, n);
  self->sel_b = MIN(self->sel_b, n);
  rich_update(self);
}

GtkWidget *od_rich_new_plain(const char *text) {
  OdRich *self = g_object_new(OD_TYPE_RICH, NULL);
  od_rich_set_plain(GTK_WIDGET(self), text);
  return GTK_WIDGET(self);
}

void od_rich_set_plain(GtkWidget *w, const char *text) {
  GArray *none = spans_new();
  char *ok = g_utf8_make_valid(text ? text : "", -1);
  rich_set(OD_RICH(w), ok, none, 0, 0);
  g_free(ok);
  g_array_unref(none);
}

typedef enum { B_TEXT, B_HEAD, B_CODE, B_TABLE, B_RULE, B_MATH } BlockKind;
typedef struct { GString *s; GArray *spans; } Run;
typedef struct {
  BlockKind kind;
  int level, indent, quote;
  char *marker;
  char *lang;
  Run run;
  GPtrArray *cells;
  int cols;
  gboolean gap;
} Block;

static void run_init(Run *r) { r->s = g_string_new(NULL); r->spans = spans_new(); }
static void run_clear(Run *r) { g_string_free(r->s, TRUE); g_array_unref(r->spans); }
static void run_free(gpointer p) { run_clear(p); g_free(p); }

static void block_free(gpointer p) {
  Block *b = p;
  g_free(b->marker); g_free(b->lang);
  run_clear(&b->run);
  if (b->cells) g_ptr_array_unref(b->cells);
  g_free(b);
}

typedef struct {
  GPtrArray *blocks;
  Block *cur;
  Run *run;
  struct { gboolean ordered; int n; } list[16];
  int lists, quote;
  char *marker;
  struct { SpanKind k; int a; char *ref; } open[32];
  int opens;
  int image;
  GPtrArray *maths;
} Parse;

static Block *block_open(Parse *p, BlockKind k) {
  Block *b = g_new0(Block, 1);
  b->kind = k;
  b->indent = p->lists;
  b->quote = p->quote;
  b->marker = g_steal_pointer(&p->marker);
  run_init(&b->run);
  g_ptr_array_add(p->blocks, b);
  p->cur = b;
  p->run = &b->run;
  return b;
}

static int enter_block(MD_BLOCKTYPE t, void *detail, void *u) {
  Parse *p = u;
  switch (t) {
  case MD_BLOCK_QUOTE: p->quote++; break;
  case MD_BLOCK_UL: case MD_BLOCK_OL:
    if (p->lists < 15) {
      p->lists++;
      p->list[p->lists].ordered = t == MD_BLOCK_OL;
      p->list[p->lists].n = t == MD_BLOCK_OL ? (int)MIN(((MD_BLOCK_OL_DETAIL *)detail)->start, 99999999) : 0;
    }
    p->cur = NULL; p->run = NULL;
    break;
  case MD_BLOCK_LI: {
    MD_BLOCK_LI_DETAIL *d = detail;
    g_free(p->marker);
    p->marker = d->is_task ? g_strdup(d->task_mark == ' ' ? "☐" : "☑")
              : p->list[p->lists].ordered ? g_strdup_printf("%d.", p->list[p->lists].n++) : g_strdup("•");
    p->cur = NULL; p->run = NULL;
    break;
  }
  case MD_BLOCK_HR: block_open(p, B_RULE); p->run = NULL; break;
  case MD_BLOCK_H: block_open(p, B_HEAD)->level = ((MD_BLOCK_H_DETAIL *)detail)->level; break;
  case MD_BLOCK_CODE: {
    MD_BLOCK_CODE_DETAIL *d = detail;
    block_open(p, B_CODE)->lang = g_strndup(d->lang.text ? d->lang.text : "", MIN(d->lang.size, 24));
    break;
  }
  case MD_BLOCK_P: block_open(p, B_TEXT); break;
  case MD_BLOCK_TABLE: {
    Block *b = block_open(p, B_TABLE);
    b->cells = g_ptr_array_new_with_free_func(run_free);
    b->cols = MAX(1, (int)((MD_BLOCK_TABLE_DETAIL *)detail)->col_count);
    p->run = NULL;
    break;
  }
  case MD_BLOCK_TH: case MD_BLOCK_TD: {
    Run *r = g_new0(Run, 1);
    run_init(r);
    g_ptr_array_add(p->cur->cells, r);
    p->run = r;
    break;
  }
  default: break;
  }
  return 0;
}

static int leave_block(MD_BLOCKTYPE t, void *detail, void *u) {
  Parse *p = u;
  if (t == MD_BLOCK_QUOTE) p->quote--;
  else if (t == MD_BLOCK_UL || t == MD_BLOCK_OL) p->lists = MAX(0, p->lists - 1);
  else if (t == MD_BLOCK_TH || t == MD_BLOCK_TD) p->run = NULL;
  if (t == MD_BLOCK_P || t == MD_BLOCK_H || t == MD_BLOCK_CODE || t == MD_BLOCK_TABLE || t == MD_BLOCK_LI) { p->run = NULL; if (t != MD_BLOCK_LI) p->cur = NULL; }
  return 0;
}

static Run *run_for_text(Parse *p) {
  if (!p->run) block_open(p, B_TEXT);
  return p->run;
}

static int enter_span(MD_SPANTYPE t, void *detail, void *u) {
  Parse *p = u;
  Run *r = run_for_text(p);
  SpanKind k = SP_BOLD;
  char *ref = NULL;
  if (t == MD_SPAN_IMG) p->image++;
  if (t == MD_SPAN_EM) k = SP_ITALIC;
  else if (t == MD_SPAN_DEL) k = SP_STRIKE;
  else if (t == MD_SPAN_CODE) k = SP_CODE;
  else if (t == MD_SPAN_A || t == MD_SPAN_IMG) {
    MD_ATTRIBUTE *h = t == MD_SPAN_A ? &((MD_SPAN_A_DETAIL *)detail)->href : &((MD_SPAN_IMG_DETAIL *)detail)->src;
    ref = g_uri_unescape_segment(h->text, h->text + h->size, NULL);
    if (!ref) ref = g_strndup(h->text ? h->text : "", h->size);
    k = g_str_has_prefix(ref, "doc:") || g_str_has_prefix(ref, "file:") ? SP_DOC : SP_LINK;
  }
  if (p->opens < 32) { p->open[p->opens].k = k; p->open[p->opens].a = r->s->len; p->open[p->opens].ref = ref; }
  else g_free(ref);
  p->opens++;
  return 0;
}

static int leave_span(MD_SPANTYPE t, void *detail, void *u) {
  Parse *p = u;
  if (t == MD_SPAN_IMG) p->image--;
  if (--p->opens >= 32) return 0;
  Run *r = run_for_text(p);
  Span s = {p->open[p->opens].k, p->open[p->opens].a, r->s->len, p->open[p->opens].ref};
  if (s.b > s.a) g_array_append_val(r->spans, s);
  else g_free(s.ref);
  return 0;
}

static gboolean known_icon(const char *name) {
  for (const char *c = name; *c; c++) if (!g_ascii_isalnum(*c) && *c != '-') return FALSE;
  char *res = g_strdup_printf("/docs/icons/%s.svg", name);
  gboolean ok = g_resources_get_info(res, 0, NULL, NULL, NULL);
  g_free(res);
  return ok;
}

static void put_words(Parse *p, const char *s, gsize n) {
  gsize from = 0;
  for (gsize i = 0; i < n; i++) {
    int bytes, kind, v;
    if ((guchar)s[i] != 0xEE || (v = od_md_mark_at(s + i, n - i, &bytes, &kind)) < 0 || kind != 'm' || !p->maths || v >= (int)p->maths->len) continue;
    Run *r = run_for_text(p);
    g_string_append_len(r->s, s + from, i - from);
    OdMdMath *x = p->maths->pdata[v];
    if (x->display) {
      Block *b = p->cur && p->cur->kind == B_TEXT && !p->cur->run.s->len && &p->cur->run == p->run ? p->cur : block_open(p, B_MATH);
      b->kind = B_MATH;
      b->lang = g_strdup(x->tex);
      p->run = NULL;
    } else {
      Span sp = {SP_MATH, r->s->len, r->s->len + 3, g_strconcat("\1", x->tex, NULL)};
      g_string_append(r->s, "\xef\xbf\xbc");
      g_array_append_val(r->spans, sp);
    }
    i += bytes - 1;
    from = i + 1;
  }
  if (n > from) g_string_append_len(run_for_text(p)->s, s + from, n - from);
}

static int on_text(MD_TEXTTYPE t, const MD_CHAR *s, MD_SIZE n, void *u) {
  Parse *p = u;
  Run *r = run_for_text(p);
  if (t == MD_TEXT_BR) { g_string_append(r->s, "\xe2\x80\xa8"); return 0; }
  if (t == MD_TEXT_SOFTBR) { g_string_append_c(r->s, ' '); return 0; }
  if (t == MD_TEXT_NULLCHAR) return 0;
  if (t == MD_TEXT_ENTITY) {
    static const struct { const char *e, *c; } ent[] = {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&nbsp;", "\xc2\xa0"}, {"&#39;", "'"}, {"&mdash;", "—"}, {"&ndash;", "–"}};
    for (guint i = 0; i < G_N_ELEMENTS(ent); i++) if (n == strlen(ent[i].e) && !strncmp(s, ent[i].e, n)) { g_string_append(r->s, ent[i].c); return 0; }
    g_string_append_len(r->s, s, n);
    return 0;
  }
  if (t != MD_TEXT_NORMAL) { g_string_append_len(r->s, s, n); return 0; }
  const char *end = s + n;
  while (s < end) {
    const char *a = g_strstr_len(s, end - s, "{{"), *b = a ? g_strstr_len(a, end - a, "}}") : NULL;
    if (!b || b - a > 48) { put_words(p, s, end - s); break; }
    put_words(p, s, a - s);
    r = run_for_text(p);
    char *name = g_strstrip(g_strndup(a + 2, b - a - 2));
    if (!od_pixels_on() && !strcmp(name, "mascot")) { g_free(name); name = g_strdup("sparkles"); }
    if (known_icon(name)) {
      Span sp = {SP_ICON, r->s->len, r->s->len + 3, g_strdup(name)};
      g_string_append(r->s, "\xef\xbf\xbc");
      g_array_append_val(r->spans, sp);
    } else g_string_append(r->s, name);
    g_free(name);
    s = b + 2;
  }
  return 0;
}

static char *link_words(const char *md, gsize len) {
  GString *o = g_string_sized_new(len + 64);
  for (const char *s = md, *end = md + len; s < end;) {
    gsize left = end - s;
    if (left < 6 || s[0] != ']' || s[1] != '(' || (strncmp(s + 2, "doc:", 4) && (left < 7 || strncmp(s + 2, "file:", 5)))) { g_string_append_c(o, *s++); continue; }
    const char *e = s + 2;
    int deep = 0;
    while (e < end && *e != '\n' && (deep || *e != ')')) { if (*e == '(') deep++; else if (*e == ')') deep--; e++; }
    if (e >= end || *e != ')') { g_string_append_c(o, *s++); continue; }
    g_string_append(o, "](");
    for (s += 2; s < e; s++) {
      if (strchr(" ()<>\"\\", *s)) g_string_append_printf(o, "%%%02X", (guchar)*s);
      else if (*s == '%' && !(e - s > 2 && g_ascii_isxdigit(s[1]) && g_ascii_isxdigit(s[2]))) g_string_append(o, "%25");
      else g_string_append_c(o, *s);
    }
  }
  return g_string_free(o, FALSE);
}

static GPtrArray *parse(const char *text, gsize n) {
  char *md = link_words(text, n);
  gsize len = strlen(md);
  Parse p = {0};
  p.blocks = g_ptr_array_new_with_free_func(block_free);
  MD_PARSER cb = {0, MD_FLAG_TABLES | MD_FLAG_TASKLISTS | MD_FLAG_STRIKETHROUGH | MD_FLAG_PERMISSIVEURLAUTOLINKS | MD_FLAG_NOHTML,
                  enter_block, leave_block, enter_span, leave_span, on_text, NULL, NULL};
  char *prepared = od_md_math_prepare(md, &p.maths);
  if (prepared) { g_free(md); md = prepared; len = strlen(md); }
  md_parse(md, len, &cb, &p);
  g_free(md);
  if (p.maths) g_ptr_array_unref(p.maths);
  while (p.opens > 0) if (--p.opens < 32) g_free(p.open[p.opens].ref);
  g_free(p.marker);
  for (guint i = 0; i < p.blocks->len; i++) {
    Block *b = p.blocks->pdata[i], *a = i ? p.blocks->pdata[i - 1] : NULL;
    b->gap = a && !(b->marker && a->indent && b->kind == B_TEXT);
    if (b->kind == B_CODE) while (b->run.s->len && b->run.s->str[b->run.s->len - 1] == '\n') g_string_truncate(b->run.s, b->run.s->len - 1);
  }
  return p.blocks;
}

typedef struct {
  GtkWidget *box;
  OdMdLink link;
  gpointer data;
  void (*grow)(gpointer);
  gpointer grow_data;
  char *text;
  gsize len;
  double shown;
  long total;
  double settle;
  gint64 last;
  guint tick;
  GPtrArray *keys;
} View;

static void on_rich_link(OdRich *r, const char *href) {
  View *v = g_object_get_data(G_OBJECT(r->view), "od-md");
  if (v && v->link) v->link(v->box, href, v->data);
}

static GtkWidget *rich_child(View *v) {
  OdRich *r = g_object_new(OD_TYPE_RICH, NULL);
  r->link = on_rich_link;
  r->view = v->box;
  return GTK_WIDGET(r);
}

static void cls(GtkWidget *w, const char *c) { gtk_style_context_add_class(gtk_widget_get_style_context(w), c); }

static gboolean copied_back(gpointer icon) { od_icon_set_name(icon, "copy"); return G_SOURCE_REMOVE; }

static void on_copy_code(GtkWidget *b, OdRich *r) {
  gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), r->text, -1);
  od_icon_set_name(od_button_get_icon(b), "check");
  g_timeout_add_full(G_PRIORITY_DEFAULT, 1400, copied_back, g_object_ref(od_button_get_icon(b)), g_object_unref);
}

static GtkWidget *hscroll(GtkWidget *child) {
  GtkWidget *s = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(s), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(s), TRUE);
  cls(s, "od-ai-hscroll");
  gtk_container_add(GTK_CONTAINER(s), child);
  return s;
}

static gboolean rule_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
  od_src(cr, .17, 1);
  cairo_rectangle(cr, 0, gtk_widget_get_allocated_height(w) / 2, gtk_widget_get_allocated_width(w), 1);
  cairo_fill(cr);
  return FALSE;
}

static GtkWidget *block_widget(View *v, Block *b) {
  GtkWidget *w;
  GtkWidget *mm = b->kind == B_CODE && b->lang && !g_ascii_strcasecmp(b->lang, "mermaid") && b->cols == -1
                      ? od_mermaid_view_new(b->run.s->str, b->run.s->len, 16, NULL, NULL) : NULL;
  if (mm) {
    w = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_halign(mm, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(w), hscroll(mm), TRUE, TRUE, 0);
    g_object_set_data(G_OBJECT(w), "od-mermaid-block", mm);
  } else if (b->kind == B_MATH) {
    w = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *m = od_math_view_new(b->lang, -1, TRUE, 16, 0xf2f2f2);
    gtk_widget_set_halign(m, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(w), hscroll(m), TRUE, TRUE, 0);
  } else if (b->kind == B_RULE) {
    w = gtk_drawing_area_new();
    gtk_widget_set_size_request(w, -1, 9);
    g_signal_connect(w, "draw", G_CALLBACK(rule_draw), NULL);
  } else if (b->kind == B_CODE) {
    w = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    cls(w, "od-ai-code");
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *l = gtk_label_new(b->lang), *c = od_button_new("copy", 16), *r = rich_child(v);
    OD_RICH(r)->wrap = FALSE;
    cls(r, "od-ai-mono");
    cls(head, "od-ai-codehead");
    g_signal_connect(c, "clicked", G_CALLBACK(on_copy_code), r);
    gtk_box_pack_start(GTK_BOX(head), l, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(head), c, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(w), head, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(w), hscroll(r), FALSE, FALSE, 0);
    g_object_set_data(G_OBJECT(w), "od-rich", r);
  } else if (b->kind == B_TABLE) {
    GtkWidget *g = gtk_grid_new();
    cls(g, "od-ai-table");
    w = hscroll(g);
    g_object_set_data(G_OBJECT(w), "od-grid", g);
  } else {
    w = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *r = rich_child(v);
    if (b->marker) OD_RICH(r)->marker = g_strdup(b->marker);
    if (b->kind == B_HEAD) {
      OD_RICH(r)->bold = TRUE;
      OD_RICH(r)->scale = b->level == 1 ? 1.28 : b->level == 2 ? 1.16 : 1.05;
    }
    gtk_box_pack_start(GTK_BOX(w), r, TRUE, TRUE, 0);
    g_object_set_data(G_OBJECT(w), "od-rich", r);
  }
  if (b->quote) cls(w, "od-ai-quote");
  gtk_widget_set_margin_top(w, b->gap ? (b->kind == B_HEAD ? 14 : 9) : b->marker ? 4 : 0);
  gtk_widget_set_margin_start(w, (b->marker ? MAX(0, b->indent - 1) : b->indent) * LIST_STEP);
  gtk_widget_show_all(w);
  return w;
}

static void fill_table(View *v, GtkWidget *w, Block *b, int fade, double shift) {
  GtkWidget *g = g_object_get_data(G_OBJECT(w), "od-grid");
  for (guint i = 0; i < b->cells->len; i++) {
    int c = i % b->cols, r = i / b->cols;
    GtkWidget *cell = gtk_grid_get_child_at(GTK_GRID(g), c, r);
    if (!cell) {
      cell = rich_child(v);
      OD_RICH(cell)->bold = r == 0;
      cls(cell, "od-ai-cell");
      gtk_grid_attach(GTK_GRID(g), cell, c, r, 1, 1);
      gtk_widget_show(cell);
    }
    Run *run = b->cells->pdata[i];
    const char *t = run->s->str;
    gboolean number = r && c && strpbrk(t, "0123456789") && strspn(t, "0123456789.,+-%€$₽₸ \xc2\xa0\xe2\x80\xaf\x92") == strlen(t);
    pango_layout_set_alignment(OD_RICH(cell)->layout, number ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
    rich_set(OD_RICH(cell), run->s->str, run->spans, i == b->cells->len - 1 ? fade : 0, shift);
    int min, nat;
    rich_pref_w(cell, &min, &nat);
    gtk_widget_set_size_request(cell, CLAMP(nat, 24, 190), -1);
  }
}

static gboolean table_lines(GtkWidget *g, cairo_t *cr, gpointer d) {
  od_src(cr, .16, 1);
  for (int r = 1;; r++) {
    GtkWidget *c = gtk_grid_get_child_at(GTK_GRID(g), 0, r);
    if (!c) break;
    GtkAllocation a, ga;
    gtk_widget_get_allocation(c, &a);
    gtk_widget_get_allocation(g, &ga);
    cairo_rectangle(cr, 0, a.y - ga.y, gtk_widget_get_allocated_width(g), 1);
  }
  cairo_fill(cr);
  return FALSE;
}

static gsize visible_prefix(const char *s, gsize n, GString *close) {
  gsize line = n;
  while (line > 0 && !(s[line - 1] == '\n' && line >= 2 && s[line - 2] == '\n')) line--;
  const char *p = s + line, *end = s + n;
  int ticks = 0, stars = 0;
  const char *open_icon = NULL, *open_link = NULL;
  int fences = 0;
  for (const char *q = s; (q = g_strstr_len(q, end - q, "```")); q += 3) fences++;
  if (fences & 1) return n;
  for (const char *q = p; q < end; q++) {
    if (*q == '`') { ticks++; continue; }
    if (ticks & 1) continue;
    if (*q == '*' && q + 1 < end && q[1] == '*') { stars++; q++; }
    else if (*q == '{' && q + 1 < end && q[1] == '{') open_icon = q;
    else if (*q == '}' && open_icon) open_icon = NULL;
    else if (*q == '[') open_link = q;
    else if (*q == ']' && open_link && (q + 1 >= end || q[1] != '(')) open_link = q + 1 >= end ? open_link : NULL;
    else if (*q == ')' && open_link) open_link = NULL;
  }
  const char *cut = end;
  if (open_icon && end - open_icon < 48) cut = open_icon;
  if (open_link && end - open_link < 400 && open_link < cut) cut = open_link;
  if (end > p && end[-1] == '{') cut = MIN(cut, end - 1);
  if (cut == end && end > p && end[-1] == '*') while (cut > p && cut[-1] == '*') cut--;
  if (cut < end) {
    ticks = stars = 0;
    for (const char *q = p; q < cut; q++) {
      if (*q == '`') ticks++;
      else if (!(ticks & 1) && *q == '*' && q + 1 < cut && q[1] == '*') { stars++; q++; }
    }
  }
  if (p < cut && *p == '|') {
    const char *nl = memchr(p, '\n', cut - p), *nl2 = nl ? memchr(nl + 1, '\n', cut - nl - 1) : NULL;
    if (!nl2) return p - s;
  }
  if (ticks & 1) g_string_append_c(close, '`');
  else if (stars & 1) g_string_append(close, "**");
  return cut - s;
}

static void render(View *v, gboolean all) {
  const char *end = all ? v->text + v->len : g_utf8_offset_to_pointer(v->text, (long)v->shown);
  GString *md = g_string_new(NULL), *close = g_string_new(NULL);
  gsize n = end - v->text;
  gboolean partial = n < v->len;
  if (partial) n = visible_prefix(v->text, n, close);
  g_string_append_len(md, v->text, n);
  g_string_append(md, close->str);
  GPtrArray *blocks = parse(md->str, md->len);
  GList *kids = gtk_container_get_children(GTK_CONTAINER(v->box)), *k = kids;
  int fade = v->tick ? 16 : 0;
  double shift = v->settle;
  for (guint i = 0; i < blocks->len; i++) {
    Block *b = blocks->pdata[i];
    gboolean mermaid = b->kind == B_CODE && b->lang && !g_ascii_strcasecmp(b->lang, "mermaid") && (!partial || i + 1 < blocks->len);
    if (mermaid) b->cols = -1;
    char *key = g_strdup_printf("%d/%d/%d/%d/%s/%s/%d/%d/%u", b->kind, b->level, b->indent, b->quote, b->marker ? b->marker : "", b->lang ? b->lang : "", b->cols, b->gap,
                                mermaid ? g_str_hash(b->run.s->str) : 0);
    GtkWidget *w = k ? k->data : NULL;
    if (w && strcmp(key, g_object_get_data(G_OBJECT(w), "od-key"))) {
      for (GList *d = k; d; d = d->next) gtk_widget_destroy(d->data);
      k = NULL;
      w = NULL;
    }
    if (!w) {
      w = block_widget(v, b);
      if (b->kind == B_TABLE) g_signal_connect(g_object_get_data(G_OBJECT(w), "od-grid"), "draw", G_CALLBACK(table_lines), NULL);
      g_object_set_data_full(G_OBJECT(w), "od-key", g_strdup(key), g_free);
      gtk_box_pack_start(GTK_BOX(v->box), w, FALSE, FALSE, 0);
    }
    g_free(key);
    int f = i == blocks->len - 1 ? fade : 0;
    if (b->kind == B_TABLE) fill_table(v, w, b, f, shift);
    else if (g_object_get_data(G_OBJECT(w), "od-mermaid-block")) ;
    else if (b->kind != B_RULE && b->kind != B_MATH) rich_set(g_object_get_data(G_OBJECT(w), "od-rich"), b->run.s->str, b->run.spans, f, shift);
    if (k) k = k->next;
  }
  for (; k; k = k->next) gtk_widget_destroy(k->data);
  g_list_free(kids);
  g_ptr_array_unref(blocks);
  g_string_free(md, TRUE);
  g_string_free(close, TRUE);
}

static gboolean view_tick(GtkWidget *w, GdkFrameClock *c, gpointer data) {
  View *v = data;
  gint64 now = gdk_frame_clock_get_frame_time(c);
  double dt = v->last ? MIN((now - v->last) / 1e6, .05) : .016;
  v->last = now;
  double left = v->total - v->shown;
  if (left > 0) {
    double speed = 70 + left * 3.2;
    v->shown = MIN(v->total, v->shown + speed * dt);
    v->settle = 0;
  } else v->settle += dt * 60;
  gboolean done = left <= 0 && v->settle > 18;
  if (done) v->tick = 0;
  render(v, left <= 0);
  if (v->grow) v->grow(v->grow_data);
  return done ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
}

void od_md_set(GtkWidget *w, const char *md, gboolean animate) {
  View *v = g_object_get_data(G_OBJECT(w), "od-md");
  char *t = g_utf8_make_valid(md ? md : "", -1);
  gboolean grows = v->text && g_str_has_prefix(t, v->text);
  g_free(v->text);
  v->text = t;
  v->len = strlen(t);
  v->total = g_utf8_strlen(t, -1);
  if (!grows) v->shown = MIN(v->shown, v->total);
  if (!animate || !od_animations_enabled(w)) { od_md_finish(w); return; }
  if (!v->tick && v->shown < v->total) { v->last = 0; v->tick = gtk_widget_add_tick_callback(w, view_tick, v, NULL); }
}

void od_md_finish(GtkWidget *w) {
  View *v = g_object_get_data(G_OBJECT(w), "od-md");
  if (v->tick) gtk_widget_remove_tick_callback(w, v->tick);
  v->tick = 0;
  v->shown = v->total;
  if (v->text) render(v, TRUE);
  if (v->grow) v->grow(v->grow_data);
}

gboolean od_md_busy(GtkWidget *w) { return ((View *)g_object_get_data(G_OBJECT(w), "od-md"))->tick != 0; }

void od_md_on_grow(GtkWidget *w, void (*cb)(gpointer), gpointer data) {
  View *v = g_object_get_data(G_OBJECT(w), "od-md");
  v->grow = cb;
  v->grow_data = data;
}

static void view_free(gpointer p) { View *v = p; g_free(v->text); g_free(v); }

GtkWidget *od_md_new(OdMdLink link, gpointer data) {
  View *v = g_new0(View, 1);
  v->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  v->link = link;
  v->data = data;
  cls(v->box, "od-ai-md");
  g_object_set_data_full(G_OBJECT(v->box), "od-md", v, view_free);
  return v->box;
}

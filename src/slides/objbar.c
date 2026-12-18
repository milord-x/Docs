#include "slides.h"
#include "pptx.h"
#include "corners.h"
#include "spelling.h"
#include "settings.h"
#include "hint.h"
#include "theme.h"
#include "ui.h"
#include "i18n.h"
#include <librsvg/rsvg.h>
#include <math.h>
#include <string.h>

typedef struct SlObjBar SlObjBar;
struct SlObjBar {
  GtkWidget *cut, *restore;
  GtkWidget *bar, *replace, *frame, *crop, *fill, *line, *looks, *row, *col, *group, *arrange, *lock, *dup, *trash, *done, *reset, *ratios, *sep1, *sep2;
  gboolean filling;
  SlShape *orig;
  double full[4];
  int handle;
  int ratio;
  double ratio_from[4], ratio_cut[4];
  double menu_x, menu_y;
  SlShape *placed;
};

static SlShape *selected(Sl *sl) { return sl_editor_selected(sl); }
static gboolean is_picture(const SlShape *sh) { return sh->kind == SL_SHAPE_PIC && !sh->locked && !sh->media && sh->image; }
static gboolean is_box(const SlShape *sh) { return sh->kind == SL_SHAPE_SP && !sh->locked && !sh->is_line; }
static gboolean has_shadow(const SlShape *sh) { return is_box(sh) || is_picture(sh); }
static gboolean has_alpha(const SlShape *sh) { return !sh->locked && !sh->smart && (sh->kind == SL_SHAPE_SP || is_picture(sh)); }
static gboolean has_corners(const SlShape *sh) { return (is_box(sh) || is_picture(sh)) && sl_corners_count(sh) > 0; }

static void css(void) {
  od_css_add(".od-objbar { background: #141414; border: 1px solid #333333; border-radius: 9px; padding: 2px; }"
             ".od-objbar button.od-btn { min-height: 28px; min-width: 28px; border-radius: 6px; padding: 0 2px; }"
             ".od-objbar separator.od-sep { margin: 6px 3px; }"
             ".sl-shapes button.od-btn { min-height: 34px; min-width: 34px; border-radius: 7px; padding: 0; }"
             "popover.od-popover label.od-ins-cap { font-size: 12px; font-weight: 600; color: #8a8a8a; margin: 2px 10px 4px 10px; }"
             ".sl-pop { padding: 8px 12px 12px 12px; }"
             ".sl-pop .sl-cap { color: #8a8a8a; font-size: 12px; margin-top: 4px; }"
             ".sl-pop .od-segment button { padding: 3px 9px; }");
}

static GtkWidget *pop_new(GtkWidget *at, GtkWidget **box) {
  css();
  GtkWidget *pop = od_popover_new(at);
  od_popover_once(pop);
  *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  od_css(*box, "sl-pop");
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), *box, FALSE, FALSE, 0);
  return pop;
}

static void pop_show(GtkWidget *pop) {
  gtk_widget_show_all(pop);
  gtk_popover_popup(GTK_POPOVER(pop));
}

static void caption(GtkWidget *box, const char *text) {
  GtkWidget *l = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  od_css(l, "sl-cap");
  gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
}

static void close_pop(GtkWidget *w) {
  GtkWidget *pop = gtk_widget_get_ancestor(w, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
}

#define RECENT "pdf_colors"

static char **recent(void) {
  char *s = od_setting_string(RECENT, ""), **v = g_strsplit(s, " ", 11);
  g_free(s);
  return v;
}

static void remember(const GdkRGBA *c) {
  char hex[8], **v = recent();
  g_snprintf(hex, sizeof hex, "#%02x%02x%02x", (int)round(c->red * 255), (int)round(c->green * 255), (int)round(c->blue * 255));
  GString *s = g_string_new(hex);
  for (int i = 0, n = 1; v[i] && n < 10; i++) if (strlen(v[i]) == 7 && strcmp(v[i], hex)) { g_string_append_printf(s, " %s", v[i]); n++; }
  od_setting_set_string(RECENT, s->str);
  g_string_free(s, TRUE);
  g_strfreev(v);
}

typedef struct { Sl *sl; GtkWidget *button, *box; OdColorCb cb; gpointer data; } Extras;

static void use_color(Extras *x, const GdkRGBA *c, gboolean keep) {
  if (keep) remember(c);
  od_color_button_set(x->button, c);
  x->cb(x->button, c, x->data);
}

static gboolean swatch_draw(GtkWidget *w, cairo_t *cr, gpointer data) {
  guint32 c = GPOINTER_TO_UINT(data);
  int s = gtk_widget_get_allocated_width(w);
  gboolean over = (gtk_widget_get_state_flags(w) & GTK_STATE_FLAG_PRELIGHT) != 0;
  cairo_set_source_rgb(cr, (c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255.);
  cairo_arc(cr, s / 2., s / 2., s / 2. - 1.5, 0, 2 * G_PI);
  cairo_fill_preserve(cr);
  od_src(cr, 1, over ? .9 : .14);
  cairo_set_line_width(cr, over ? 2 : 1);
  cairo_stroke(cr);
  return TRUE;
}

static void swatch_clicked(GtkWidget *b, Extras *x) {
  guint32 c = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "sl-v"));
  GdkRGBA k = {(c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255., 1};
  close_pop(b);
  use_color(x, &k, FALSE);
}

static GtkWidget *swatch_row(Extras *x, const char *title) {
  GtkWidget *cap = gtk_label_new(title), *grid = gtk_grid_new();
  gtk_label_set_xalign(GTK_LABEL(cap), 0);
  od_css(cap, "od-ins-cap");
  gtk_grid_set_column_spacing(GTK_GRID(grid), 3);
  gtk_widget_set_margin_start(grid, 4);
  gtk_widget_set_margin_end(grid, 4);
  gtk_widget_set_margin_bottom(grid, 4);
  gtk_box_pack_start(GTK_BOX(x->box), cap, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(x->box), grid, FALSE, FALSE, 0);
  return grid;
}

static void swatch_add(Extras *x, GtkWidget *grid, int n, guint32 c) {
  GtkWidget *b = gtk_button_new(), *da = gtk_drawing_area_new();
  gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
  gtk_widget_set_can_focus(b, FALSE);
  od_css(b, "od-swatch");
  gtk_widget_set_size_request(da, 25, 25);
  g_signal_connect(da, "draw", G_CALLBACK(swatch_draw), GUINT_TO_POINTER(c));
  g_signal_connect_swapped(b, "state-flags-changed", G_CALLBACK(gtk_widget_queue_draw), da);
  gtk_container_add(GTK_CONTAINER(b), da);
  g_object_set_data(G_OBJECT(b), "sl-v", GUINT_TO_POINTER(c));
  g_signal_connect(b, "clicked", G_CALLBACK(swatch_clicked), x);
  gtk_grid_attach(GTK_GRID(grid), b, n, 0, 1, 1);
}

static void count(GHashTable *t, SlColor c) {
  if (c.a < .05) return;
  gpointer k = GUINT_TO_POINTER(((guint32)round(c.r * 255) << 16 | (guint32)round(c.g * 255) << 8 | (guint32)round(c.b * 255)) + 1);
  g_hash_table_insert(t, k, GINT_TO_POINTER(GPOINTER_TO_INT(g_hash_table_lookup(t, k)) + 1));
}

static void count_fill(GHashTable *t, const SlFill *f) {
  if (f->type == SL_FILL_SOLID) count(t, f->color);
  for (int i = 0; f->type == SL_FILL_GRAD && i < f->n_stops; i++) count(t, f->stops[i].c);
}

static void count_text(GHashTable *t, const SlText *x) {
  for (int p = 0; x && p < x->n_paras; p++) for (int r = 0; r < x->paras[p].n_runs; r++) count(t, x->paras[p].runs[r].color);
}

static void count_shape(GHashTable *t, const SlShape *sh, int depth) {
  count_fill(t, &sh->fill);
  if (sh->line.width > 0) count_fill(t, &sh->line.fill);
  count_text(t, sh->text);
  for (int i = 0; sh->table && i < sh->table->rows * sh->table->cols; i++) { count_fill(t, &sh->table->cells[i].fill); count_text(t, sh->table->cells[i].text); }
  for (int i = 0; i < sh->n_children && depth < 20; i++) count_shape(t, sh->children[i], depth + 1);
}

static void drop(GtkWidget *w, gpointer unused) { gtk_widget_destroy(w); }

static void extras_shown(GtkWidget *pop, Extras *x) {
  gtk_container_foreach(GTK_CONTAINER(x->box), drop, NULL);
  char **v = recent();
  GtkWidget *grid = NULL;
  for (int i = 0, n = 0; v[i] && n < 10; i++) {
    GdkRGBA c;
    if (strlen(v[i]) != 7 || !gdk_rgba_parse(&c, v[i])) continue;
    if (!grid) grid = swatch_row(x, _("Недавние"));
    swatch_add(x, grid, n++, (guint32)strtoul(v[i] + 1, NULL, 16));
  }
  g_strfreev(v);
  GHashTable *t = g_hash_table_new(NULL, NULL);
  GPtrArray *s = x->sl->pres->slides;
  for (guint i = 0; i < s->len && i < 60; i++) {
    const SlSlide *q = s->pdata[i];
    count_fill(t, &q->bg);
    for (int k = 0; k < q->n_shapes; k++) count_shape(t, q->shapes[k], 0);
  }
  grid = NULL;
  for (int n = 0; n < 10; n++) {
    GHashTableIter it;
    gpointer key, val;
    guint32 best = 0;
    int most = 0;
    g_hash_table_iter_init(&it, t);
    while (g_hash_table_iter_next(&it, &key, &val))
      if (GPOINTER_TO_INT(val) > most || (GPOINTER_TO_INT(val) == most && GPOINTER_TO_UINT(key) < best)) { most = GPOINTER_TO_INT(val); best = GPOINTER_TO_UINT(key); }
    if (!most) break;
    g_hash_table_remove(t, GUINT_TO_POINTER(best));
    if (!grid) grid = swatch_row(x, _("Цвета документа"));
    swatch_add(x, grid, n, best - 1);
  }
  g_hash_table_unref(t);
  gtk_widget_show_all(x->box);
}

static void other_color(GtkWidget *row, Extras *x) {
  close_pop(row);
  GtkWidget *button = g_object_ref(x->button), *top = gtk_widget_get_toplevel(button);
  GtkWidget *d = gtk_color_chooser_dialog_new(_("Другой цвет"), GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL);
  gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(d), FALSE);
  gtk_button_set_label(GTK_BUTTON(gtk_dialog_get_widget_for_response(GTK_DIALOG(d), GTK_RESPONSE_OK)), _("Выбрать"));
  gtk_button_set_label(GTK_BUTTON(gtk_dialog_get_widget_for_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL)), _("Отмена"));
  if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK && g_object_get_data(G_OBJECT(button), "sl-extras") == x) {
    GdkRGBA c;
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(d), &c);
    use_color(x, &c, TRUE);
  }
  gtk_widget_destroy(d);
  g_object_unref(button);
}

static void palette_picked(GtkWidget *b, Extras *x) {
  const char *hex = g_object_get_data(G_OBJECT(b), "od-hex");
  GdkRGBA c;
  if (hex && gdk_rgba_parse(&c, hex)) remember(&c);
}

static void hook_palette(GtkWidget *w, gpointer x) {
  if (g_object_get_data(G_OBJECT(w), "od-hex")) g_signal_connect(w, "clicked", G_CALLBACK(palette_picked), x);
  else if (GTK_IS_CONTAINER(w)) gtk_container_foreach(GTK_CONTAINER(w), hook_palette, x);
}

void sl_color_extras(Sl *sl, GtkWidget *button, OdColorCb cb, gpointer data) {
  GtkWidget *pop = g_object_get_data(G_OBJECT(button), "od-popover");
  if (!pop) return;
  css();
  Extras *x = g_new0(Extras, 1);
  *x = (Extras){sl, button, gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), cb, data};
  g_object_set_data_full(G_OBJECT(button), "sl-extras", x, g_free);
  gtk_container_foreach(GTK_CONTAINER(od_popover_box(pop)), hook_palette, x);
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), x->box, FALSE, FALSE, 0);
  GtkWidget *row = od_menu_row_new("palette", _("Другой цвет…"), NULL);
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), row, FALSE, FALSE, 0);
  g_signal_connect(row, "clicked", G_CALLBACK(other_color), x);
  gtk_widget_show(x->box);
  gtk_widget_show_all(row);
  g_signal_connect(pop, "show", G_CALLBACK(extras_shown), x);
}

static const char *const gallery[] = {
  "rect", "roundRect", "ellipse", "triangle", "rtTriangle", "diamond", "parallelogram", "trapezoid",
  "pentagon", "hexagon", "octagon", "star5", "star8", "heart", "cloud", "sun",
  "rightArrow", "leftArrow", "upArrow", "downArrow", "leftRightArrow", "chevron", "homePlate", "curvedRightArrow",
  "wedgeRoundRectCallout", "wedgeEllipseCallout", "cloudCallout", "donut", "plus", "mathMultiply", "leftBrace", "rightBrace",
};

double sl_preset_ratio(const char *prst) {
  if (!strcmp(prst, "rect") || !strcmp(prst, "roundRect") || !strcmp(prst, "parallelogram") || !strcmp(prst, "trapezoid") || !strcmp(prst, "wedgeRoundRectCallout")) return 1.5;
  if (!strcmp(prst, "rightArrow") || !strcmp(prst, "leftArrow") || !strcmp(prst, "leftRightArrow") || !strcmp(prst, "homePlate")) return 1.7;
  if (!strcmp(prst, "upArrow") || !strcmp(prst, "downArrow")) return .6;
  if (strstr(prst, "Brace")) return .25;
  if (!strcmp(prst, "ellipse") || !strcmp(prst, "triangle") || !strcmp(prst, "wedgeEllipseCallout") || !strcmp(prst, "cloud") || !strcmp(prst, "cloudCallout")) return 1.25;
  return 1;
}

gboolean sl_shape_hollow;

static gboolean shape_icon(GtkWidget *w, cairo_t *cr, const char *prst) {
  double W = gtk_widget_get_allocated_width(w), k = sl_preset_ratio(prst), side = W - 4, sw = k >= 1 ? side : side * k, sh = k >= 1 ? side / k : side;
  SlShape *s = sl_shape_new(SL_SHAPE_SP);
  s->prst = g_strdup(prst);
  GdkRGBA c;
  gtk_style_context_get_color(gtk_widget_get_style_context(w), gtk_widget_get_state_flags(w), &c);
  cairo_translate(cr, (W - sw) / 2, (gtk_widget_get_allocated_height(w) - sh) / 2);
  cairo_new_path(cr);
  sl_shape_path(cr, s, sw, sh);
  if (g_object_get_data(G_OBJECT(w), "sl-new") && !sl_shape_hollow) {
    gdk_cairo_set_source_rgba(cr, &(GdkRGBA){c.red, c.green, c.blue, c.alpha * .45});
    cairo_fill_preserve(cr);
  }
  gdk_cairo_set_source_rgba(cr, &c);
  cairo_set_line_width(cr, 1.5);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_stroke(cr);
  sl_shape_free(s);
  return TRUE;
}

static GtkWidget *shape_grid(GtkWidget *box, GCallback cb, gpointer data, gboolean fresh) {
  css();
  GtkWidget *grid = gtk_grid_new();
  od_css(grid, "sl-shapes");
  for (guint i = 0; i < G_N_ELEMENTS(gallery); i++) {
    GtkWidget *b = gtk_button_new(), *da = gtk_drawing_area_new();
    od_css(b, "od-btn");
    gtk_widget_set_can_focus(b, FALSE);
    int px = (int)(22 * od_ui(1));
    gtk_widget_set_size_request(da, px, px);
    gtk_widget_set_halign(da, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(da, GTK_ALIGN_CENTER);
    if (fresh) g_object_set_data(G_OBJECT(da), "sl-new", GINT_TO_POINTER(1));
    g_signal_connect(da, "draw", G_CALLBACK(shape_icon), (gpointer)gallery[i]);
    gtk_container_add(GTK_CONTAINER(b), da);
    g_object_set_data(G_OBJECT(b), "sl-prst", (gpointer)gallery[i]);
    g_signal_connect(b, "clicked", cb, data);
    g_signal_connect(b, "clicked", G_CALLBACK(close_pop), NULL);
    gtk_grid_attach(GTK_GRID(grid), b, i % 8, i / 8, 1, 1);
  }
  gtk_widget_show_all(grid);
  gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
  return grid;
}

void sl_shape_grid(GtkWidget *box, GCallback cb, gpointer data) { shape_grid(box, cb, data, FALSE); }

static void hollow_picked(int i, gpointer grid) {
  sl_shape_hollow = i == 1;
  gtk_widget_queue_draw(grid);
}

void sl_shape_grid_insert(GtkWidget *box, GCallback cb, gpointer data) {
  const char *const kinds[] = {_("С заливкой"), _("Только контур")};
  GtkWidget *seg = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_pack_start(GTK_BOX(box), seg, FALSE, FALSE, 2);
  GtkWidget *grid = shape_grid(box, cb, data, TRUE), *s = od_segment_new(kinds, 2, sl_shape_hollow, hollow_picked, grid);
  gtk_widget_set_halign(s, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(seg), s, FALSE, FALSE, 0);
  gtk_widget_show_all(seg);
}

static void set_outline(Sl *sl, const char *prst) {
  GPtrArray *a = sl_sel_leaves(sl, has_shadow);
  for (guint i = 0; i < a->len; i++) {
    SlShape *sh = a->pdata[i];
    g_free(sh->prst);
    sh->prst = g_strdup(prst);
    g_clear_pointer(&sh->geom_src, g_free);
    for (int k = 0; k < 8; k++) sh->adj[k] = NAN;
    sh->dirty |= SL_DIRTY_GEOM;
  }
  if (a->len) sl_editor_end(sl);
  g_ptr_array_unref(a);
}

static void outline_picked(GtkWidget *b, Sl *sl) { set_outline(sl, g_object_get_data(G_OBJECT(b), "sl-prst")); }

static void frame_row_do(GtkWidget *row, Sl *sl) {
  const char *a = g_object_get_data(G_OBJECT(row), "sl-action");
  GtkWidget *pop = gtk_widget_get_ancestor(row, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  if (!strcmp(a, "none")) set_outline(sl, "rect");
  else if (!strcmp(a, "out")) sl_pic_out(sl);
  else sl_pic_into(sl);
}

static void frame_rows(GtkWidget *pop, GtkWidget *box, Sl *sl, const SlShape *sh) {
  static const struct { const char *icon, *label, *action; } rows[] = {
    {"square", N_("Без рамки"), "none"}, {"photo", N_("Вынуть картинку из фигуры"), "out"}, {"photo-plus", N_("Поместить картинку в фигуру"), "into"}};
  gboolean want[] = {sh && sl_pic_framed(sh), sh && sl_pic_framed(sh) && sl_sel_count(sl) == 1, sh && sl_pic_holds(sh) && sl_sel_count(sl) == 1};
  gboolean any = FALSE;
  for (guint i = 0; i < G_N_ELEMENTS(rows); i++) {
    if (!want[i]) continue;
    if (!any) gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 4);
    any = TRUE;
    GtkWidget *row = od_menu_row_new(rows[i].icon, _(rows[i].label), NULL);
    g_object_set_data(G_OBJECT(row), "sl-action", (gpointer)rows[i].action);
    g_signal_connect(row, "clicked", G_CALLBACK(frame_row_do), sl);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
  }
  gtk_widget_show_all(box);
  (void)pop;
}

static void on_cut(GtkWidget *b, Sl *sl) { sl_pic_cutout(sl); }
static void on_restore(GtkWidget *b, Sl *sl) { sl_pic_restore(sl); }

static void on_frame(GtkWidget *b, Sl *sl) {
  GtkWidget *box, *pop = pop_new(b, &box);
  const SlShape *sh = selected(sl);
  caption(box, sh && sh->kind == SL_SHAPE_PIC ? _("Рамка картинки") : _("Другая фигура"));
  sl_shape_grid(box, G_CALLBACK(outline_picked), sl);
  frame_rows(pop, box, sl, sh);
  pop_show(pop);
}

#define ICON_INK "#30353d"

static void icon_insert(Sl *sl, const char *name) {
  char *path = g_strdup_printf("/docs/elements/%s.svg", name);
  GBytes *b = g_resources_lookup_data(path, 0, NULL);
  g_free(path);
  if (!b) return;
  char *t = g_strndup(g_bytes_get_data(b, NULL), g_bytes_get_size(b)), **p = g_strsplit(t, "currentColor", -1), *one = g_strjoinv(ICON_INK, p);
  char **q = g_strsplit(one, "width=\"24\" height=\"24\"", 2), *svg = g_strjoinv("width=\"96\" height=\"96\" data-docs-icon=\"1\"", q);
  g_bytes_unref(b);
  b = g_bytes_new(svg, strlen(svg));
  sl_editor_insert_image(sl, b, "svg", _("Значок"), 96, 96);
  g_bytes_unref(b);
  g_free(t); g_free(one); g_free(svg);
  g_strfreev(p);
  g_strfreev(q);
}

static GBytes *icon_source(Sl *sl, const SlShape *sh) {
  if (!sh || sh->kind != SL_SHAPE_PIC) return NULL;
  const char *part = sh->image_svg ? sh->image_svg : sh->image;
  GBytes *b = part && g_str_has_suffix(part, ".svg") ? sl_pres_media(sl->pres, part) : NULL;
  return b && g_bytes_get_size(b) < 100000 && g_strstr_len(g_bytes_get_data(b, NULL), g_bytes_get_size(b), "data-docs-icon") ? b : NULL;
}

static void icon_color(Sl *sl, const GdkRGBA *c) {
  GBytes *b = icon_source(sl, selected(sl));
  if (!b) return;
  char hex[8], *t = g_strndup(g_bytes_get_data(b, NULL), g_bytes_get_size(b));
  g_snprintf(hex, sizeof hex, "#%02x%02x%02x", (int)round(c->red * 255), (int)round(c->green * 255), (int)round(c->blue * 255));
  for (char *p = t; (p = strchr(p, '#')); p++) if (strspn(p + 1, "0123456789abcdefABCDEF") >= 6) memcpy(p, hex, 7);
  char *part = g_strdup_printf("ppt/media/od%08x.svg", g_random_int());
  b = g_bytes_new_take(t, strlen(t));
  sl_pres_add_media(sl->pres, part, b);
  g_bytes_unref(b);
  sl_editor_push(sl);
  SlShape *sh = sl_editor_mut(sl, sl->cur)->shapes[sl->sel];
  g_free(sh->image);
  sh->image = part;
  g_clear_pointer(&sh->image_svg, g_free);
  sh->dirty |= SL_DIRTY_IMAGE;
  sl_editor_end(sl);
}

static gboolean icon_draw(GtkWidget *da, cairo_t *cr, RsvgHandle *h) {
  GdkRGBA c;
  gtk_style_context_get_color(gtk_widget_get_style_context(da), gtk_widget_get_state_flags(da), &c);
  char style[64];
  g_snprintf(style, sizeof style, "svg{color:#%02x%02x%02x}", (int)(c.red * 255), (int)(c.green * 255), (int)(c.blue * 255));
  rsvg_handle_set_stylesheet(h, (const guint8 *)style, strlen(style), NULL);
  RsvgRectangle vp = {0, 0, gtk_widget_get_allocated_width(da), gtk_widget_get_allocated_height(da)};
  rsvg_handle_render_document(h, cr, &vp, NULL);
  return FALSE;
}

static void icon_clicked(GtkWidget *b, Sl *sl) {
  close_pop(b);
  icon_insert(sl, g_object_get_data(G_OBJECT(b), "sl-icon"));
}

void sl_icon_gallery(Sl *sl, GtkWidget *at) {
  sl_editor_commit_text(sl);
  GtkWidget *box, *pop = pop_new(at, &box);
  caption(box, _("Значки"));
  GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL), *grid = gtk_grid_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request(sw, -1, (int)(300 * od_ui(1)));
  od_css(grid, "sl-shapes");
  gtk_widget_set_margin_end(grid, 12);
  GBytes *list = g_resources_lookup_data("/docs/elements/order.txt", 0, NULL);
  char *text = list ? g_strndup(g_bytes_get_data(list, NULL), g_bytes_get_size(list)) : g_strdup("");
  char **names = g_strsplit(text, "\n", -1);
  int px = (int)(22 * od_ui(1));
  for (int i = 0, n = 0; names[i]; i++) {
    char *path = g_strdup_printf("/docs/elements/%s.svg", names[i]);
    GBytes *b = *names[i] ? g_resources_lookup_data(path, 0, NULL) : NULL;
    RsvgHandle *h = b ? rsvg_handle_new_from_data(g_bytes_get_data(b, NULL), g_bytes_get_size(b), NULL) : NULL;
    if (b) g_bytes_unref(b);
    g_free(path);
    if (!h) continue;
    GtkWidget *bt = gtk_button_new(), *da = gtk_drawing_area_new();
    od_css(bt, "od-btn");
    gtk_widget_set_can_focus(bt, FALSE);
    gtk_widget_set_size_request(da, px, px);
    gtk_widget_set_halign(da, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(da, GTK_ALIGN_CENTER);
    g_signal_connect_data(da, "draw", G_CALLBACK(icon_draw), h, (GClosureNotify)(void (*)(void))g_object_unref, 0);
    gtk_container_add(GTK_CONTAINER(bt), da);
    g_object_set_data_full(G_OBJECT(bt), "sl-icon", g_strdup(names[i]), g_free);
    g_signal_connect(bt, "clicked", G_CALLBACK(icon_clicked), sl);
    gtk_grid_attach(GTK_GRID(grid), bt, n % 8, n / 8, 1, 1);
    n++;
  }
  g_strfreev(names);
  g_free(text);
  if (list) g_bytes_unref(list);
  gtk_container_add(GTK_CONTAINER(sw), grid);
  gtk_box_pack_start(GTK_BOX(box), sw, FALSE, FALSE, 0);
  pop_show(pop);
}

static void fill_alpha(SlFill *f, double a) {
  if (f->type == SL_FILL_SOLID) f->color.a = a;
  for (int i = 0; f->type == SL_FILL_GRAD && i < f->n_stops; i++) f->stops[i].c.a = a;
}

void sl_alpha_each(SlShape *sh, double a) {
  if (sh->kind == SL_SHAPE_PIC) { sh->image_alpha = a; sh->dirty |= SL_DIRTY_PICTURE; }
  gboolean seen = sh->kind == SL_SHAPE_PIC;
  if (sh->fill.type == SL_FILL_SOLID || sh->fill.type == SL_FILL_GRAD) { fill_alpha(&sh->fill, a); sh->dirty |= SL_DIRTY_FILL; seen = TRUE; }
  if (sh->line.fill.type != SL_FILL_NONE && sh->line.width > 0) { fill_alpha(&sh->line.fill, a); sh->dirty |= SL_DIRTY_LINE; seen = TRUE; }
  for (int p = 0; !seen && sh->text && p < sh->text->n_paras; p++)
    for (int r = 0; r < sh->text->paras[p].n_runs; r++) {
      SlRun *run = &sh->text->paras[p].runs[r];
      run->color.a = a;
      run->dirty |= SL_RUN_COLOR;
      sh->dirty |= SL_DIRTY_TEXT;
    }
}

static double alpha_of(const SlShape *sh) {
  if (sh->kind == SL_SHAPE_PIC) return sh->image_alpha;
  if (sh->fill.type == SL_FILL_SOLID) return sh->fill.color.a;
  if (sh->fill.type == SL_FILL_GRAD && sh->fill.n_stops) return sh->fill.stops[0].c.a;
  if (sh->line.fill.type == SL_FILL_SOLID) return sh->line.fill.color.a;
  return sh->text && sh->text->n_paras && sh->text->paras[0].n_runs ? sh->text->paras[0].runs[0].color.a : 1;
}

static const double clear[] = {0, .25, .5, .75, .9};

static void set_alpha(Sl *sl, double a) {
  GPtrArray *l = sl_sel_leaves(sl, has_alpha);
  for (guint i = 0; i < l->len; i++) sl_alpha_each(l->pdata[i], a);
  if (l->len) sl_editor_end(sl);
  g_ptr_array_unref(l);
}

static void alpha_picked(int i, gpointer sl) { set_alpha(sl, 1 - clear[i]); }

static void set_shadow(Sl *sl, int kind) {
  static const SlShadow kinds[] = {
    {0}, {TRUE, {0, 0, 0, .3f}, 10, 3, 90, 1, 1, FALSE}, {TRUE, {0, 0, 0, .35f}, 28, 12, 90, 1, 1, FALSE}, {TRUE, {0, 0, 0, .35f}, 0, 6, 45, 1, 1, FALSE}};
  GPtrArray *a = sl_sel_leaves(sl, has_shadow);
  for (guint i = 0; i < a->len; i++) {
    SlShape *sh = a->pdata[i];
    sh->shadow = kinds[CLAMP(kind, 0, 3)];
    sh->dirty |= SL_DIRTY_SHADOW;
  }
  if (a->len) sl_editor_end(sl);
  g_ptr_array_unref(a);
}

static int shadow_kind(const SlShadow *s) {
  if (!s->on) return 0;
  return s->blur < 1 ? 3 : s->blur > 18 ? 2 : 1;
}

static GtkWidget *segment(const char *const *names, int n, int active, OdSegCb cb, gpointer data);

typedef struct { Sl *sl; GtkWidget *rows, *color, *blur, *dist, *dial; double angle; gboolean turning; } Tune;

static void tune(Sl *sl, char what, double v, const GdkRGBA *c, gboolean more) {
  GPtrArray *a = more ? sl_sel_leaves_more(sl, has_shadow) : sl_sel_leaves(sl, has_shadow);
  for (guint i = 0; i < a->len; i++) {
    SlShape *sh = a->pdata[i];
    if (!sh->shadow.on) continue;
    if (what == 'b') sh->shadow.blur = v;
    else if (what == 'd') sh->shadow.dist = v;
    else if (what == 'a') sh->shadow.dir = v;
    else { double o = sh->shadow.color.a; sh->shadow.color = (SlColor){c->red, c->green, c->blue, o > 0 ? o : .35f}; }
    sh->dirty |= SL_DIRTY_SHADOW;
  }
  if (a->len) sl_editor_end(sl);
  g_ptr_array_unref(a);
}

static void tune_blur(GtkWidget *st, double v, Sl *sl) { tune(sl, 'b', v, NULL, FALSE); }
static void tune_dist(GtkWidget *st, double v, Sl *sl) { tune(sl, 'd', v, NULL, FALSE); }
static void tune_color(GtkWidget *b, const GdkRGBA *c, Sl *sl) { if (c) tune(sl, 'c', 0, c, FALSE); }

static gboolean dial_draw(GtkWidget *w, cairo_t *cr, Tune *t) {
  double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), r = H / 2 - 2, cx = W - H / 2, cy = H / 2, a = t->angle * G_PI / 180;
  char s[16];
  g_snprintf(s, sizeof s, "%.0f°", t->angle);
  PangoLayout *l = gtk_widget_create_pango_layout(w, s);
  int lw, lh;
  pango_layout_get_pixel_size(l, &lw, &lh);
  od_src(cr, 1, 1);
  cairo_move_to(cr, W - H - lw - 10, (H - lh) / 2);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
  cairo_new_path(cr);
  cairo_arc(cr, cx, cy, r, 0, 2 * G_PI);
  od_src(cr, 1, gtk_widget_has_visible_focus(w) ? .9 : .35);
  cairo_set_line_width(cr, 1.5);
  cairo_stroke(cr);
  cairo_move_to(cr, cx, cy);
  cairo_line_to(cr, cx + cos(a) * (r - 6), cy + sin(a) * (r - 6));
  od_src(cr, 1, .5);
  cairo_stroke(cr);
  cairo_arc(cr, cx + cos(a) * (r - 6), cy + sin(a) * (r - 6), 4, 0, 2 * G_PI);
  od_src(cr, 1, 1);
  cairo_fill(cr);
  return TRUE;
}

static void dial_set(Tune *t, double a, gboolean more) {
  a = fmod(a + 720, 360);
  if (fabs(a - t->angle) < .5) return;
  t->angle = a;
  tune(t->sl, 'a', a, NULL, more);
  gtk_widget_queue_draw(t->dial);
}

static gboolean dial_to(GtkWidget *w, double x, double y, guint state, Tune *t) {
  double H = gtk_widget_get_allocated_height(w), dx = x - (gtk_widget_get_allocated_width(w) - H / 2), dy = y - H / 2;
  if (hypot(dx, dy) < 2) return TRUE;
  double step = state & GDK_MOD1_MASK ? 1 : 15, was = t->angle;
  dial_set(t, round(atan2(dy, dx) * 180 / G_PI / step) * step, t->turning);
  if (was != t->angle) t->turning = TRUE;
  return TRUE;
}

static gboolean dial_press(GtkWidget *w, GdkEventButton *e, Tune *t) {
  if (e->button != 1 || e->type != GDK_BUTTON_PRESS) return e->type != GDK_BUTTON_PRESS;
  gtk_widget_grab_focus(w);
  t->turning = FALSE;
  return dial_to(w, e->x, e->y, e->state, t);
}

static gboolean dial_motion(GtkWidget *w, GdkEventMotion *e, Tune *t) { return e->state & GDK_BUTTON1_MASK ? dial_to(w, e->x, e->y, e->state, t) : FALSE; }

static gboolean dial_key(GtkWidget *w, GdkEventKey *e, Tune *t) {
  int d = e->keyval == GDK_KEY_Right || e->keyval == GDK_KEY_Up ? 1 : e->keyval == GDK_KEY_Left || e->keyval == GDK_KEY_Down ? -1 : 0;
  if (!d) return FALSE;
  dial_set(t, t->angle + d * (e->state & GDK_MOD1_MASK ? 1 : 15), FALSE);
  return TRUE;
}

static void tune_show(Tune *t) {
  const SlShape *s = sl_sel_first(t->sl, has_shadow);
  gtk_widget_set_visible(t->rows, s && s->shadow.on);
  if (!s || !s->shadow.on) return;
  GdkRGBA c = {s->shadow.color.r, s->shadow.color.g, s->shadow.color.b, 1};
  od_color_button_set(t->color, &c);
  od_stepper_set_value(t->blur, round(s->shadow.blur));
  od_stepper_set_value(t->dist, round(s->shadow.dist));
  t->angle = fmod(s->shadow.dir + 360, 360);
  gtk_widget_queue_draw(t->dial);
}

static void shadow_picked(int i, gpointer data) {
  Tune *t = data;
  set_shadow(t->sl, i);
  tune_show(t);
}

static void tune_row(Tune *t, int y, const char *name, GtkWidget *w) {
  GtkWidget *l = gtk_label_new(name);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_widget_set_hexpand(l, TRUE);
  gtk_widget_set_halign(w, GTK_ALIGN_END);
  gtk_grid_attach(GTK_GRID(t->rows), l, 0, y, 1, 1);
  gtk_grid_attach(GTK_GRID(t->rows), w, 1, y, 1, 1);
}

static void shadow_rows(Sl *sl, GtkWidget *box, const SlShape *s) {
  Tune *t = g_new0(Tune, 1);
  t->sl = sl;
  const char *kinds[] = {_("Нет"), _("Мягкая"), _("Глубокая"), _("Резкая")};
  gtk_box_pack_start(GTK_BOX(box), segment(kinds, 4, shadow_kind(&s->shadow), shadow_picked, t), FALSE, FALSE, 0);
  t->rows = gtk_grid_new();
  g_object_set_data_full(G_OBJECT(t->rows), "sl-tune", t, g_free);
  gtk_grid_set_row_spacing(GTK_GRID(t->rows), 4);
  GdkRGBA c = {0, 0, 0, 1};
  t->color = od_color_button_new("shadow", &c, FALSE, (OdColorCb)tune_color, sl);
  sl_color_extras(sl, t->color, (OdColorCb)tune_color, sl);
  t->blur = od_stepper_new(0, 0, 100, (OdStepperCb)tune_blur, sl);
  t->dist = od_stepper_new(0, 0, 100, (OdStepperCb)tune_dist, sl);
  t->dial = gtk_drawing_area_new();
  gtk_widget_set_size_request(t->dial, 92, 38);
  gtk_widget_set_can_focus(t->dial, TRUE);
  gtk_widget_add_events(t->dial, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_KEY_PRESS_MASK);
  g_signal_connect(t->dial, "draw", G_CALLBACK(dial_draw), t);
  g_signal_connect(t->dial, "button-press-event", G_CALLBACK(dial_press), t);
  g_signal_connect(t->dial, "motion-notify-event", G_CALLBACK(dial_motion), t);
  g_signal_connect(t->dial, "key-press-event", G_CALLBACK(dial_key), t);
  od_hint_set(t->dial, _("Направление"), NULL, _("Куда падает тень. Alt — поворот без шага"));
  tune_row(t, 0, _("Цвет"), t->color);
  tune_row(t, 1, _("Размытие, пт"), t->blur);
  tune_row(t, 2, _("Расстояние, пт"), t->dist);
  tune_row(t, 3, _("Направление"), t->dial);
  gtk_widget_show_all(t->rows);
  gtk_widget_set_no_show_all(t->rows, TRUE);
  gtk_box_pack_start(GTK_BOX(box), t->rows, FALSE, FALSE, 2);
  tune_show(t);
}

static double radius_of(const SlShape *sh, int k) {
  SlCorner c[SL_CORNERS_MAX];
  int n = sl_corners_get(sh, c);
  double r = 0;
  for (int i = 0; i < n; i++) if (k < 0 || i == k) r = MAX(r, c[i].r);
  return r;
}

static void set_radius_at(Sl *sl, int k, double pt) {
  GPtrArray *a = sl_sel_leaves(sl, has_corners);
  for (guint i = 0; i < a->len; i++) sl_corners_put(a->pdata[i], k, pt);
  if (a->len) sl_editor_end(sl);
  g_ptr_array_unref(a);
}

static void set_radius(Sl *sl, double pt) { set_radius_at(sl, -1, pt); }

typedef struct { SlCornerCb cb; gpointer data; } CornerTo;

static void radius_set(GtkWidget *st, double v, CornerTo *to) {
  to->cb(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(st), "sl-corner")) - 1, v, to->data);
}

static void each_picked(int i, gpointer grid) {
  sl_corners_each = i == 1;
  gtk_widget_set_visible(grid, sl_corners_each);
}

void sl_corner_rows(GtkWidget *box, const SlShape *c, SlCornerCb cb, gpointer data) {
  CornerTo *to = g_new(CornerTo, 1);
  *to = (CornerTo){cb, data};
  g_object_set_data_full(G_OBJECT(box), "sl-corner-to", to, g_free);
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *l = gtk_label_new(_("Скругление углов, пт"));
  od_css(l, "sl-cap");
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_box_pack_start(GTK_BOX(h), l, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(h), od_stepper_new(round(radius_of(c, -1)), 0, 1000, (OdStepperCb)radius_set, to), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 4);
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
  gtk_widget_set_halign(grid, GTK_ALIGN_CENTER);
  if (sl_corners_count(c) == 4) {
    static const int at[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (int k = 0; k < 4; k++) {
      GtkWidget *st = od_stepper_new(round(radius_of(c, k)), 0, 1000, (OdStepperCb)radius_set, to);
      g_object_set_data(G_OBJECT(st), "sl-corner", GINT_TO_POINTER(k + 1));
      gtk_grid_attach(GTK_GRID(grid), st, at[k][0], at[k][1], 1, 1);
    }
  }
  const char *const ways[] = {_("Все углы"), _("Каждый угол")};
  GtkWidget *seg = od_segment_new(ways, 2, sl_corners_each, each_picked, grid);
  od_hint_set(seg, _("Каждый угол"), NULL, _("Точка у угла скругляет только его. То же даёт Alt"));
  gtk_box_pack_start(GTK_BOX(box), seg, FALSE, FALSE, 2);
  gtk_widget_show_all(grid);
  gtk_widget_set_no_show_all(grid, TRUE);
  gtk_widget_set_visible(grid, sl_corners_each);
  gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 4);
}

static void corner_picked(int k, double pt, gpointer sl) { set_radius_at(sl, k, pt); }

static GtkWidget *segment(const char *const *names, int n, int active, OdSegCb cb, gpointer data) {
  GtkWidget *seg = od_segment_new(names, n, active, cb, data);
  if (active >= 0) return seg;
  GList *kids = gtk_container_get_children(GTK_CONTAINER(seg));
  if (kids && GTK_IS_RADIO_BUTTON(kids->data)) {
    GtkWidget *none = gtk_radio_button_new_from_widget(GTK_RADIO_BUTTON(kids->data));
    gtk_box_pack_start(GTK_BOX(seg), none, FALSE, FALSE, 0);
    gtk_widget_set_no_show_all(none, TRUE);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(none), TRUE);
  }
  g_list_free(kids);
  return seg;
}

static void on_looks(GtkWidget *b, Sl *sl) {
  const SlShape *a = sl_sel_first(sl, has_alpha), *s = sl_sel_first(sl, has_shadow), *c = sl_sel_first(sl, has_corners);
  if (!a) return;
  GtkWidget *box, *pop = pop_new(sl->objbar->bar, &box);
  gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_RIGHT);
  caption(box, _("Прозрачность"));
  static const char *const pct[] = {"0 %", "25 %", "50 %", "75 %", "90 %"};
  int at = -1;
  for (int i = 0; i < 5; i++) if (fabs(1 - alpha_of(a) - clear[i]) < .02) at = i;
  gtk_box_pack_start(GTK_BOX(box), segment(pct, 5, at, alpha_picked, sl), FALSE, FALSE, 0);
  if (s) {
    caption(box, _("Тень"));
    shadow_rows(sl, box, s);
  }
  if (c) sl_corner_rows(box, c, corner_picked, sl);
  pop_show(pop);
}

static char *ask_picture(Sl *sl) {
  GtkWidget *top = gtk_widget_get_toplevel(sl->root);
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Заменить картинку"), GTK_WINDOW(top), GTK_FILE_CHOOSER_ACTION_OPEN, _("Выбрать"), _("Отмена"));
  GtkFileFilter *f = gtk_file_filter_new();
  gtk_file_filter_set_name(f, _("Изображения"));
  gtk_file_filter_add_pixbuf_formats(f);
  gtk_file_filter_add_mime_type(f, "image/svg+xml");
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(n), f);
  char *file = gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT ? gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n)) : NULL;
  g_object_unref(n);
  return file;
}

void sl_replace_picture(Sl *sl, const char *file) {
  if (!selected(sl) || !is_picture(selected(sl))) return;
  char *asked = file ? NULL : ask_picture(sl);
  if (!file) file = asked;
  if (!file) return;
  int iw = 0, ih = 0;
  char *part = sl_add_picture(sl, file, &iw, &ih);
  if (!part) od_toast(sl->root, _("Не удалось открыть изображение"));
  else if (selected(sl) && is_picture(selected(sl))) {
    sl_editor_push(sl);
    SlShape *sh = sl_editor_mut(sl, sl->cur)->shapes[sl->sel];
    g_free(sh->image);
    sh->image = g_strdup(part);
    g_clear_pointer(&sh->image_orig, g_free);
    g_clear_pointer(&sh->image_svg, g_free);
    g_clear_pointer(&sh->image_fx, g_free);
    sh->crop_l = sh->crop_r = sh->crop_t = sh->crop_b = 0;
    if (iw > 0 && ih > 0 && sh->w > 0 && sh->h > 0) {
      double k = ((double)iw / ih) / (sh->w / sh->h);
      if (k > 1) sh->crop_l = sh->crop_r = (1 - 1 / k) / 2;
      else sh->crop_t = sh->crop_b = (1 - k) / 2;
    }
    sh->dirty |= SL_DIRTY_IMAGE | SL_DIRTY_PICTURE;
    sl_editor_end(sl);
  }
  g_free(part);
  g_free(asked);
}

static SlObjBar *state(Sl *sl) { if (!sl->objbar) sl->objbar = g_new0(SlObjBar, 1); return sl->objbar; }

static void turned(const SlShape *sh, double dir, double dx, double dy, double *x, double *y) {
  double a = dir * sh->rot * G_PI / 180;
  *x = dx * cos(a) - dy * sin(a);
  *y = dx * sin(a) + dy * cos(a);
}

static void full_of(const SlShape *sh, double f[4]) {
  double l = sh->flip_h ? sh->crop_r : sh->crop_l, r = sh->flip_h ? sh->crop_l : sh->crop_r;
  double t = sh->flip_v ? sh->crop_b : sh->crop_t, b = sh->flip_v ? sh->crop_t : sh->crop_b;
  f[2] = sh->w / MAX(1 - l - r, .01);
  f[3] = sh->h / MAX(1 - t - b, .01);
  f[0] = -l * f[2];
  f[1] = -t * f[3];
}

static void ratio_show(Sl *sl, int active);

static int member_at(const SlShape *g, double x, double y, gboolean point, int *path, int depth) {
  int found = 0;
  if (depth >= 8) return 0;
  for (int i = g->n_children - 1; i >= 0; i--) {
    const SlShape *c = g->children[i];
    if (c->hidden) continue;
    SlShape at = *c;
    sl_member_place(g, &at);
    double lx, ly;
    turned(&at, -1, x - at.x - at.w / 2, y - at.y - at.h / 2, &lx, &ly);
    gboolean in = fabs(lx) <= at.w / 2 && fabs(ly) <= at.h / 2;
    if (point && !in) continue;
    int sub[8], n = 0;
    if (sl_shape_is_group(c)) {
      n = member_at(&at, x, y, point, sub, depth + 1);
      if (n < 0) return n;
    } else if (is_picture(c)) n = 1;
    else if (point) return -1;
    if (!n) continue;
    if (found) return -1;
    path[0] = i;
    if (sl_shape_is_group(c)) memcpy(path + 1, sub, sizeof(int) * n++);
    found = MIN(n, 8 - depth);
    if (point) return found;
  }
  return found;
}

gboolean sl_crop_in_group(const SlShape *g, double x, double y) { int path[8]; return member_at(g, x, y, TRUE, path, 0) > 0; }
static gboolean only_picture(const SlShape *g) { int path[8]; return sl_shape_is_group(g) && member_at(g, 0, 0, FALSE, path, 0) > 0; }

static void crop_begin(Sl *sl, int idx, int depth) {
  sl->crop = idx;
  sl->crop_depth = depth;
  state(sl)->ratio = 0;
  memset(sl->objbar->ratio_cut, 0, sizeof sl->objbar->ratio_cut);
  if (sl->objbar->bar) ratio_show(sl, 0);
  sl_editor_update(sl);
}

void sl_crop_start_at(Sl *sl, int idx, double x, double y) {
  SlSlide *s = sl_cur_slide(sl);
  int n = member_at(s->shapes[idx], x, y, TRUE, sl->crop_path, 0);
  if (n > 0) crop_begin(sl, idx, n);
}

void sl_crop_start(Sl *sl, int idx) {
  SlSlide *s = sl_cur_slide(sl);
  if (!s || idx < 0 || idx >= s->n_shapes || s->shapes[idx]->pinned) return;
  int n = sl_shape_is_group(s->shapes[idx]) ? member_at(s->shapes[idx], 0, 0, FALSE, sl->crop_path, 0) : 0;
  if (n > 0 || is_picture(s->shapes[idx])) crop_begin(sl, idx, MAX(n, 0));
}

SlShape *sl_crop_shape(Sl *sl) {
  SlShape *sh = selected(sl);
  if (!sh || sl->sel != sl->crop || !sl->crop_depth) return sh;
  SlShape *chain[8], *m = sh;
  for (int i = 0; i < sl->crop_depth; i++) {
    if (!sl_shape_is_group(m) || sl->crop_path[i] >= m->n_children) return NULL;
    chain[i] = m;
    m = m->children[sl->crop_path[i]];
  }
  SlObjBar *o = state(sl);
  sl_shape_free(o->placed);
  o->placed = sl_shape_copy(m);
  for (int i = sl->crop_depth - 1; i >= 0; i--) sl_member_place(chain[i], o->placed);
  return o->placed;
}

static void crop_put(Sl *sl) {
  if (!sl->crop_depth) return;
  SlShape *chain[9] = {selected(sl)}, *p = state(sl)->placed;
  for (int i = 0; i < sl->crop_depth; i++) chain[i + 1] = chain[i]->children[sl->crop_path[i]];
  SlShape *m = chain[sl->crop_depth], at = *p;
  for (int i = 0; i < sl->crop_depth; i++) {
    SlRect r = {at.x, at.y, at.w, at.h};
    sl_member_unplace(chain[i], &r, &at);
    at.x = r.x;
    at.y = r.y;
    at.w = r.w;
    at.h = r.h;
  }
  m->x = at.x;
  m->y = at.y;
  m->w = at.w;
  m->h = at.h;
  m->crop_l = p->crop_l;
  m->crop_r = p->crop_r;
  m->crop_t = p->crop_t;
  m->crop_b = p->crop_b;
  m->dirty |= SL_DIRTY_XFRM | SL_DIRTY_PICTURE;
  for (int i = sl->crop_depth - 1; i >= 0; i--) sl_group_refit(chain[i]);
}

static void crop_window(SlShape *sh, const SlShape *o, const double f[4], double l, double t, double w, double h) {
  double cx, cy, ow = o->w, oh = o->h, x = o->x, y = o->y;
  turned(o, 1, l + w / 2 - ow / 2, t + h / 2 - oh / 2, &cx, &cy);
  sh->x = x + ow / 2 + cx - w / 2;
  sh->y = y + oh / 2 + cy - h / 2;
  sh->w = w;
  sh->h = h;
  float cl = MAX((l - f[0]) / f[2], 0), cr = MAX(1 - (l + w - f[0]) / f[2], 0), ct = MAX((t - f[1]) / f[3], 0), cb = MAX(1 - (t + h - f[1]) / f[3], 0);
  if (cl < 1e-5) cl = 0;
  if (cr < 1e-5) cr = 0;
  if (ct < 1e-5) ct = 0;
  if (cb < 1e-5) cb = 0;
  sh->crop_l = sh->flip_h ? cr : cl;
  sh->crop_r = sh->flip_h ? cl : cr;
  sh->crop_t = sh->flip_v ? cb : ct;
  sh->crop_b = sh->flip_v ? ct : cb;
  sh->dirty |= SL_DIRTY_XFRM | SL_DIRTY_PICTURE;
}

static void set_ratio(Sl *sl, int i) {
  SlObjBar *o = state(sl);
  o->ratio = i;
  const SlShape *now = sl->crop >= 0 ? sl_crop_shape(sl) : NULL;
  if (!now || !i) return;
  double f[4];
  full_of(now, f);
  double want = i == 1 ? 1 : i == 2 ? 4 / 3. : i == 3 ? 16 / 9. : f[2] / f[3];
  double win[4] = {-f[0] / f[2], -f[1] / f[3], now->w / f[2], now->h / f[3]};
  gboolean mine = TRUE;
  for (int j = 0; j < 4; j++) mine &= fabs(win[j] - o->ratio_cut[j]) < 1e-4;
  if (!mine) memcpy(o->ratio_from, win, sizeof win);
  const double *from = o->ratio_from;
  double bw = from[2] * f[2], bh = from[3] * f[3], w = MIN(bw, bh * want), h = w / want;
  double l = f[0] + from[0] * f[2] + (bw - w) / 2, t = f[1] + from[1] * f[3] + (bh - h) / 2;
  double cut[4] = {(l - f[0]) / f[2], (t - f[1]) / f[3], w / f[2], h / f[3]};
  memcpy(o->ratio_cut, cut, sizeof cut);
  if (fabs(w - now->w) < .05 && fabs(h - now->h) < .05) return;
  sl_editor_push(sl);
  sl_editor_mut(sl, sl->cur);
  SlShape *sh = sl_crop_shape(sl), *was = sl_shape_copy(sh);
  crop_window(sh, was, f, l, t, w, h);
  sl_shape_free(was);
  crop_put(sl);
  sl_editor_end(sl);
}

static void ratio_picked(int i, gpointer sl) { set_ratio(sl, i); gtk_widget_grab_focus(((Sl *)sl)->canvas); }

static void ratio_show(Sl *sl, int active) {
  SlObjBar *o = sl->objbar;
  const char *names[] = {_("Свободно"), "1:1", "4:3", "16:9", _("Как у картинки")};
  GList *kids = gtk_container_get_children(GTK_CONTAINER(o->ratios));
  if (kids) gtk_widget_destroy(kids->data);
  g_list_free(kids);
  GtkWidget *seg = od_segment_new(names, 5, active, ratio_picked, sl);
  gtk_container_add(GTK_CONTAINER(o->ratios), seg);
  gtk_widget_show_all(seg);
}

void sl_crop_end(Sl *sl) {
  if (sl->crop < 0) return;
  sl->crop = -1;
  sl_editor_update(sl);
}

gboolean sl_crop_press(Sl *sl, double x, double y, int handle) {
  SlObjBar *o = state(sl);
  const SlShape *sh = sl_crop_shape(sl);
  if (!sh || sl->sel != sl->crop) return FALSE;
  double lx, ly, f[4];
  full_of(sh, f);
  turned(sh, -1, x - sh->x - sh->w / 2, y - sh->y - sh->h / 2, &lx, &ly);
  lx += sh->w / 2;
  ly += sh->h / 2;
  if (handle < 0 && (lx < f[0] || ly < f[1] || lx > f[0] + f[2] || ly > f[1] + f[3])) return FALSE;
  sl_shape_free(o->orig);
  o->orig = sl_shape_copy(sh);
  memcpy(o->full, f, sizeof f);
  o->handle = handle;
  sl->drag_handle = MAX(handle, 0);
  sl->orig_x = sh->x;
  sl->orig_y = sh->y;
  sl->orig_w = sh->w;
  sl->orig_h = sh->h;
  return TRUE;
}

void sl_crop_drag(Sl *sl, double x, double y, gboolean keep) {
  SlObjBar *b = state(sl);
  const SlShape *o = b->orig;
  SlShape *sh = sl_crop_shape(sl);
  if (!o || !sh) return;
  double *f = b->full, l, t, w, h, g[4] = {f[0], f[1], f[2], f[3]};
  if (b->handle < 0) {
    double dx, dy;
    turned(o, -1, x - sl->press_x, y - sl->press_y, &dx, &dy);
    g[0] = CLAMP(f[0] + dx, MIN(o->w - f[2], 0), 0);
    g[1] = CLAMP(f[1] + dy, MIN(o->h - f[3], 0), 0);
    l = t = 0;
    w = o->w;
    h = o->h;
  } else {
    static const int dir[8][2] = {{-1, -1}, {0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}};
    keep |= b->ratio > 0;
    sl_editor_resize(sl, sh, x, y, keep);
    double cx, cy;
    turned(o, -1, sh->x + sh->w / 2 - o->x - o->w / 2, sh->y + sh->h / 2 - o->y - o->h / 2, &cx, &cy);
    l = MAX(cx + o->w / 2 - sh->w / 2, f[0]);
    t = MAX(cy + o->h / 2 - sh->h / 2, f[1]);
    w = MIN(cx + o->w / 2 + sh->w / 2, f[0] + f[2]) - l;
    h = MIN(cy + o->h / 2 + sh->h / 2, f[1] + f[3]) - t;
    if (keep && w > 0 && h > 0) {
      double r = o->w / o->h, w2 = MIN(w, h * r), h2 = w2 / r;
      int hx = dir[b->handle][0], hy = dir[b->handle][1];
      l += hx < 0 ? w - w2 : hx ? 0 : (w - w2) / 2;
      t += hy < 0 ? h - h2 : hy ? 0 : (h - h2) / 2;
      w = w2;
      h = h2;
    }
    if (w < 2 || h < 2) { sh->x = o->x; sh->y = o->y; sh->w = o->w; sh->h = o->h; return; }
  }
  crop_window(sh, o, g, l, t, w, h);
  crop_put(sl);
}

void sl_crop_draw(Sl *sl, cairo_t *cr, double ox, double oy, double sc) {
  const SlShape *sh = sl_crop_shape(sl);
  if (!sh || sl->sel != sl->crop) return;
  double f[4], dx, dy;
  full_of(sh, f);
  SlShape *all = sl_shape_copy(sh);
  g_free(all->prst);
  all->prst = g_strdup("rect");
  all->crop_l = all->crop_r = all->crop_t = all->crop_b = 0;
  all->shadow.on = FALSE;
  sl_fill_clear(&all->line.fill);
  turned(sh, 1, f[0] + f[2] / 2 - sh->w / 2, f[1] + f[3] / 2 - sh->h / 2, &dx, &dy);
  all->w = f[2];
  all->h = f[3];
  all->x = sh->x + sh->w / 2 + dx - f[2] / 2;
  all->y = sh->y + sh->h / 2 + dy - f[3] / 2;
  cairo_save(cr);
  cairo_matrix_t m;
  cairo_get_matrix(cr, &m);
  cairo_rectangle(cr, 0, 0, gtk_widget_get_allocated_width(sl->canvas), gtk_widget_get_allocated_height(sl->canvas));
  cairo_translate(cr, ox + (sh->x + sh->w / 2) * sc, oy + (sh->y + sh->h / 2) * sc);
  cairo_rotate(cr, sh->rot * G_PI / 180);
  cairo_rectangle(cr, -sh->w / 2 * sc, -sh->h / 2 * sc, sh->w * sc, sh->h * sc);
  cairo_set_matrix(cr, &m);
  cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
  cairo_clip(cr);
  cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
  cairo_push_group(cr);
  cairo_translate(cr, ox, oy);
  SlRenderOpts opts = {.slide_number = sl->cur + 1};
  sl_render_shape(cr, sl->pres, sl_cur_slide(sl), all, sc, &opts);
  cairo_pop_group_to_source(cr);
  cairo_paint_with_alpha(cr, .4);
  cairo_restore(cr);
  sl_shape_free(all);
  cairo_save(cr);
  cairo_translate(cr, ox + (sh->x + sh->w / 2) * sc, oy + (sh->y + sh->h / 2) * sc);
  cairo_rotate(cr, sh->rot * G_PI / 180);
  for (int i = 1; i < 3; i++) {
    double u = (i / 3. - .5) * sh->w * sc, v = (i / 3. - .5) * sh->h * sc;
    cairo_move_to(cr, u, -sh->h / 2 * sc); cairo_line_to(cr, u, sh->h / 2 * sc);
    cairo_move_to(cr, -sh->w / 2 * sc, v); cairo_line_to(cr, sh->w / 2 * sc, v);
  }
  cairo_set_source_rgba(cr, 0, 0, 0, .35);
  cairo_set_line_width(cr, 2);
  cairo_stroke_preserve(cr);
  cairo_set_source_rgba(cr, 1, 1, 1, .7);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  cairo_restore(cr);
}

static void crop_reset(Sl *sl) {
  const SlShape *now = sl->crop >= 0 ? sl_crop_shape(sl) : NULL;
  if (!now || !is_picture(now) || (!now->crop_l && !now->crop_r && !now->crop_t && !now->crop_b)) return;
  double f[4];
  full_of(now, f);
  sl_editor_push(sl);
  sl_editor_mut(sl, sl->cur);
  SlShape *sh = sl_crop_shape(sl), *was = sl_shape_copy(sh);
  crop_window(sh, was, f, f[0], f[1], f[2], f[3]);
  sl_shape_free(was);
  crop_put(sl);
  state(sl)->ratio = 0;
  if (sl->objbar->bar) ratio_show(sl, 0);
  sl_editor_end(sl);
}

static void on_replace(GtkWidget *b, Sl *sl) { sl_replace_picture(sl, NULL); }
static void on_crop(GtkWidget *b, Sl *sl) { sl_crop_start(sl, sl->sel); gtk_widget_grab_focus(sl->canvas); }
static void on_done(GtkWidget *b, Sl *sl) { sl_crop_end(sl); gtk_widget_grab_focus(sl->canvas); }
static void on_reset(GtkWidget *b, Sl *sl) { crop_reset(sl); }
static void on_row(GtkWidget *b, Sl *sl) { sl_editor_table_action(sl, "row-below"); }
static void on_col(GtkWidget *b, Sl *sl) { sl_editor_table_action(sl, "col-right"); }
static void on_group(GtkWidget *b, Sl *sl) { if (sl_obj_can_group(sl)) sl_obj_group(sl); else sl_obj_ungroup(sl); }
static void on_lock(GtkWidget *b, Sl *sl) { sl_obj_lock(sl); }
static void on_dup(GtkWidget *b, Sl *sl) { sl_obj_duplicate(sl); }
static void on_trash(GtkWidget *b, Sl *sl) { sl_obj_delete(sl); }

static void fill_set(GtkWidget *b, const GdkRGBA *c, Sl *sl) {
  if (icon_source(sl, selected(sl))) { if (c) icon_color(sl, c); return; }
  sl_editor_fill(sl, c);
}

static gboolean place(GtkOverlay *ov, GtkWidget *w, GdkRectangle *r, Sl *sl) {
  if (!sl->objbar || w != sl->objbar->bar) return FALSE;
  SlRect b = {0};
  const SlShape *cut = sl->crop >= 0 ? sl_crop_shape(sl) : NULL;
  if (cut) b = sl_shape_bounds(cut);
  else sl_sel_box(sl, &b);
  GtkRequisition q;
  gtk_widget_get_preferred_size(w, NULL, &q);
  int W = gtk_widget_get_allocated_width(sl->canvas) - sl->inset, H = gtk_widget_get_allocated_height(sl->canvas);
  double ox, oy, sc;
  sl_view_geometry(sl, &ox, &oy, &sc);
  int top = (int)(oy + b.y * sc) - q.height - 14, below = (int)(oy + (b.y + b.h) * sc) + 44;
  r->width = MIN(q.width, W);
  r->height = q.height;
  r->x = CLAMP((int)(ox + (b.x + b.w / 2) * sc - q.width / 2), 4, MAX(4, W - q.width - 4));
  r->y = top >= 4 ? top : below + q.height + 4 <= H ? below : 4;
  return TRUE;
}

static GtkWidget *add(Sl *sl, const char *icon, GCallback cb, const char *name, const char *keys, const char *more) {
  GtkWidget *b = od_button_new(icon, 18);
  od_hint_set(b, name, keys, more);
  gtk_widget_set_can_focus(b, FALSE);
  g_signal_connect(b, "clicked", cb, sl);
  gtk_box_pack_start(GTK_BOX(sl->objbar->bar), b, FALSE, FALSE, 0);
  return b;
}

static GtkWidget *add_sep(SlObjBar *o) {
  GtkWidget *s = od_separator_new();
  gtk_box_pack_start(GTK_BOX(o->bar), s, FALSE, FALSE, 0);
  return s;
}

static void build(Sl *sl) {
  SlObjBar *o = state(sl);
  css();
  o->bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 1);
  od_css(o->bar, "od-objbar");
  o->done = add(sl, "check", G_CALLBACK(on_done), _("Готово"), "Enter", NULL);
  o->reset = add(sl, "refresh", G_CALLBACK(on_reset), _("Показать всю картинку"), NULL, NULL);
  o->ratios = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_valign(o->ratios, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_start(o->ratios, 4);
  gtk_box_pack_start(GTK_BOX(o->bar), o->ratios, FALSE, FALSE, 0);
  ratio_show(sl, 0);
  o->replace = add(sl, "replace", G_CALLBACK(on_replace), _("Заменить картинку"), NULL, _("Другая картинка встанет на место этой, в тех же границах"));
  o->crop = add(sl, "crop", G_CALLBACK(on_crop), _("Обрезать"), NULL, _("Двойной щелчок по картинке. Тяните края, а саму картинку двигайте внутри рамки"));
  o->frame = add(sl, "shape", G_CALLBACK(on_frame), _("Форма"), NULL, _("Другая фигура или рамка картинки"));
  o->cut = add(sl, "wand", G_CALLBACK(on_cut), _("Убрать фон"), NULL, _("На этом компьютере, без сети. Щелчками по картинке можно поправить"));
  o->restore = add(sl, "arrow-back-up", G_CALLBACK(on_restore), _("Восстановить фон"), NULL, NULL);
  o->fill = od_color_button_new("bucket-droplet", NULL, TRUE, (OdColorCb)fill_set, sl);
  sl_color_extras(sl, o->fill, (OdColorCb)fill_set, sl);
  gtk_box_pack_start(GTK_BOX(o->bar), o->fill, FALSE, FALSE, 0);
  od_hint_set(o->fill, _("Заливка"), NULL, NULL);
  o->line = add(sl, "border-style-2", G_CALLBACK(sl_format_line), _("Контур"), NULL, _("Цвет, толщина, штрих и концы линии"));
  o->row = add(sl, "row-insert-bottom", G_CALLBACK(on_row), _("Вставить строку ниже"), NULL, NULL);
  o->col = add(sl, "column-insert-right", G_CALLBACK(on_col), _("Вставить столбец справа"), NULL, NULL);
  o->looks = add(sl, "shadow", G_CALLBACK(on_looks), _("Внешний вид"), NULL, _("Прозрачность, тень и скругление углов"));
  o->sep1 = add_sep(o);
  o->group = add(sl, "box-multiple", G_CALLBACK(on_group), _("Сгруппировать"), "Ctrl+G", _("Выбранное двигается вместе. Ctrl+Shift+G — разгруппировать"));
  o->arrange = add(sl, "stack-2", G_CALLBACK(sl_format_arrange), _("Порядок, выравнивание, размер"), NULL, _("Выше или ниже других объектов, по краю или по центру, точные числа"));
  o->lock = add(sl, "lock-open", G_CALLBACK(on_lock), _("Заблокировать"), "Ctrl+Shift+L", _("Объект не сдвинется и не изменится случайно"));
  o->sep2 = add_sep(o);
  o->dup = add(sl, "copy", G_CALLBACK(on_dup), _("Дублировать"), "Ctrl+D", _("Ещё раз Ctrl+D повторит и сдвиг"));
  o->trash = add(sl, "trash", G_CALLBACK(on_trash), _("Удалить"), "Delete", NULL);
  g_signal_connect(sl->overlay, "get-child-position", G_CALLBACK(place), sl);
  gtk_widget_show_all(o->bar);
  gtk_widget_set_no_show_all(o->bar, TRUE);
  gtk_overlay_add_overlay(GTK_OVERLAY(sl->overlay), o->bar);
}

static void icon_set(GtkWidget *b, const char *name) {
  GtkWidget *i = od_button_get_icon(b);
  if (i && g_strcmp0(od_icon_get_name(i), name)) od_icon_set_name(i, name);
}

void sl_objbar_sync(Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  int n = 0;
  const int *idx = s ? sl_sel_list(sl, &n) : NULL;
  const SlShape *sh = n ? selected(sl) : NULL;
  gboolean show = sh && sl->doc->editing && !sl->presenting && !sl->text_view && !sl->drag_started && !(n == 1 && sh->smart);
  if (!show) { if (sl->objbar && sl->objbar->bar) gtk_widget_hide(sl->objbar->bar); return; }
  if (!state(sl)->bar) build(sl);
  SlObjBar *o = sl->objbar;
  gboolean one = n == 1, crop = sl->crop >= 0, pic = one && is_picture(sh), locked = TRUE, table = one && sh->kind == SL_SHAPE_TABLE && !sh->locked;
  for (int i = 0; i < n; i++) locked &= s->shapes[idx[i]]->pinned;
  gboolean free = !crop && !locked, icon = one && icon_source(sl, sh) != NULL;
  const SlShape *box = sl_sel_first(sl, is_box), *edge = sl_sel_first(sl, has_alpha);
  gtk_widget_set_visible(o->done, crop);
  gtk_widget_set_visible(o->reset, crop);
  gtk_widget_set_visible(o->ratios, crop);
  gtk_widget_set_visible(o->replace, free && pic && !icon);
  gtk_widget_set_visible(o->crop, free && ((pic && !icon) || (one && only_picture(sh))));
  gtk_widget_set_visible(o->frame, free && one && !icon && (pic || is_box(sh)));
  gtk_widget_set_visible(o->cut, free && pic && !icon);
  gtk_widget_set_visible(o->restore, free && pic && !icon && sh->image_orig);
  gtk_widget_set_visible(o->fill, free && (box || icon || table));
  gtk_widget_set_visible(o->line, free && edge && !icon);
  gtk_widget_set_visible(o->looks, free && edge);
  gtk_widget_set_visible(o->row, free && table);
  gtk_widget_set_visible(o->col, free && table);
  gtk_widget_set_visible(o->sep1, free && (edge || table));
  gboolean join = sl_obj_can_group(sl);
  gtk_widget_set_visible(o->group, free && (join || sl_obj_can_ungroup(sl)));
  od_hint_set(o->group, join ? _("Сгруппировать") : _("Разгруппировать"), join ? "Ctrl+G" : "Ctrl+Shift+G", NULL);
  gtk_widget_set_visible(o->arrange, free);
  gtk_widget_set_visible(o->lock, !crop);
  icon_set(o->lock, locked ? "lock" : "lock-open");
  od_hint_set(o->lock, locked ? _("Разблокировать") : _("Заблокировать"), "Ctrl+Shift+L", locked ? NULL : _("Объект не сдвинется и не изменится случайно"));
  gtk_widget_set_visible(o->sep2, free);
  gtk_widget_set_visible(o->dup, free);
  gtk_widget_set_visible(o->trash, free);
  if (box || table) {
    const SlFill *f = table ? &sh->table->cells[MAX(sl->cell_r, 0) * sh->table->cols + MAX(sl->cell_c, 0)].fill : &box->fill;
    GdkRGBA c = {f->color.r, f->color.g, f->color.b, 1};
    od_color_button_set(o->fill, f->type == SL_FILL_SOLID ? &c : NULL);
  } else if (icon) od_color_button_set(o->fill, NULL);
  gtk_widget_show(o->bar);
  gtk_widget_queue_resize(o->bar);
}

void sl_objbar_free(Sl *sl) {
  if (!sl->objbar) return;
  sl_shape_free(sl->objbar->orig);
  sl_shape_free(sl->objbar->placed);
  g_clear_pointer(&sl->objbar, g_free);
}

static gboolean later_arrange(gpointer sl) { sl_format_arrange(((Sl *)sl)->b_arrange, sl); return G_SOURCE_REMOVE; }
static gboolean later_bg(gpointer sl) { sl_format_bg(((Sl *)sl)->b_bg, sl); return G_SOURCE_REMOVE; }

static void run(GtkWidget *row, Sl *sl) {
  const char *a = g_object_get_data(G_OBJECT(row), "sl-action");
  if (!strcmp(a, "edit")) sl_editor_edit(sl, sl->sel, -1, -1);
  else if (!strcmp(a, "cut")) { sl_clip_copy(sl); sl_obj_delete(sl); }
  else if (!strcmp(a, "copy")) sl_clip_copy(sl);
  else if (!strcmp(a, "paste")) sl_clip_paste(sl);
  else if (!strcmp(a, "dup")) sl_obj_duplicate(sl);
  else if (!strcmp(a, "front") || !strcmp(a, "back")) sl_obj_order(sl, a);
  else if (!strcmp(a, "del")) sl_obj_delete(sl);
  else if (!strcmp(a, "group")) sl_obj_group(sl);
  else if (!strcmp(a, "ungroup")) sl_obj_ungroup(sl);
  else if (!strcmp(a, "lock")) sl_obj_lock(sl);
  else if (!strcmp(a, "style-copy")) sl_style_copy(sl);
  else if (!strcmp(a, "style-paste")) sl_style_paste(sl);
  else if (!strcmp(a, "crop")) sl_crop_start(sl, sl->sel);
  else if (!strcmp(a, "crop-in")) sl_crop_start_at(sl, sl->sel, state(sl)->menu_x, state(sl)->menu_y);
  else if (!strcmp(a, "replace")) sl_replace_picture(sl, NULL);
  else if (!strcmp(a, "cutout")) sl_pic_cutout(sl);
  else if (!strcmp(a, "restore")) sl_pic_restore(sl);
  else if (!strcmp(a, "pic-out")) sl_pic_out(sl);
  else if (!strcmp(a, "pic-into")) sl_pic_into(sl);
  else if (!strcmp(a, "arrange")) g_idle_add(later_arrange, sl);
  else if (!strcmp(a, "bg")) g_idle_add(later_bg, sl);
  else if (!strcmp(a, "all")) sl_sel_all(sl);
  else if (!strcmp(a, "slide-new")) sl_editor_slide_action(sl, "new", sl->cur);
  else if (!strcmp(a, "slide-dup")) sl_editor_slide_action(sl, "dup", sl->cur);
  else sl_editor_table_action(sl, a);
}

static void item(GtkWidget *pop, Sl *sl, const char *icon, const char *label, const char *accel, const char *action) {
  GtkWidget *row = od_menu_row_new(icon, label, accel);
  g_object_set_data(G_OBJECT(row), "sl-action", (gpointer)action);
  od_popover_add_row(pop, row, G_CALLBACK(run), sl);
}

static GtkWidget *menu_at(Sl *sl, double wx, double wy) {
  GtkWidget *pop = od_popover_new(sl->canvas);
  GdkRectangle r = {(int)wx, (int)wy, 1, 1};
  gtk_popover_set_pointing_to(GTK_POPOVER(pop), &r);
  gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_BOTTOM);
  g_signal_connect(pop, "closed", G_CALLBACK(sl_popover_closed), NULL);
  return pop;
}

void sl_canvas_menu(Sl *sl, double wx, double wy) {
  GtkWidget *pop = menu_at(sl, wx, wy);
  item(pop, sl, "clipboard", _("Вставить"), "Ctrl+V", "paste");
  item(pop, sl, "box-multiple", _("Выделить всё"), "Ctrl+A", "all");
  od_popover_add_separator(pop);
  item(pop, sl, "square-plus", _("Новый слайд"), "Ctrl+M", "slide-new");
  item(pop, sl, "copy-plus", _("Дублировать слайд"), NULL, "slide-dup");
  item(pop, sl, "background", _("Фон слайда"), NULL, "bg");
  gtk_popover_popup(GTK_POPOVER(pop));
}

void sl_object_menu(Sl *sl, double wx, double wy) {
  SlShape *sh = selected(sl);
  if (!sh) return;
  GtkWidget *pop = menu_at(sl, wx, wy);
  gboolean one = sl_sel_count(sl) == 1, table = one && sh->kind == SL_SHAPE_TABLE && sh->table && !sh->locked;
  double ox, oy, sc;
  sl_view_geometry(sl, &ox, &oy, &sc);
  if (one) sl_spell_menu_at(sl, pop, (wx - ox) / sc, (wy - oy) / sc);
  if (table) {
    static const struct { const char *icon, *label, *action; } rows[] = {
      {"row-insert-top", N_("Вставить строку выше"), "row-above"}, {"row-insert-bottom", N_("Вставить строку ниже"), "row-below"},
      {"column-insert-left", N_("Вставить столбец слева"), "col-left"}, {"column-insert-right", N_("Вставить столбец справа"), "col-right"},
      {"row-remove", N_("Удалить строку"), "row-del"}, {"column-remove", N_("Удалить столбец"), "col-del"},
    };
    for (guint i = 0; i < G_N_ELEMENTS(rows); i++)
      if (!(!strcmp(rows[i].action, "row-del") && sh->table->rows < 2) && !(!strcmp(rows[i].action, "col-del") && sh->table->cols < 2))
        item(pop, sl, rows[i].icon, _(rows[i].label), NULL, rows[i].action);
    od_popover_add_separator(pop);
  }
  sl_smart_menu(sl, pop);
  gboolean node = one && sh->smart && sl_smart_node(sl);
  if (one && sl_editor_can_type(sl) && (!sh->smart || sl_smart_editable(sl, sh))) item(pop, sl, "cursor-text", _("Изменить текст"), node ? "F2" : "Enter", "edit");
  if (one && is_picture(sh) && !sh->pinned) {
    item(pop, sl, "crop", _("Обрезать"), NULL, "crop");
    item(pop, sl, "replace", _("Заменить картинку"), NULL, "replace");
    if (!icon_source(sl, sh)) item(pop, sl, "wand", _("Убрать фон"), NULL, "cutout");
    if (sh->image_orig) item(pop, sl, "arrow-back-up", _("Восстановить фон"), NULL, "restore");
    if (sl_pic_framed(sh)) item(pop, sl, "photo", _("Вынуть картинку из фигуры"), NULL, "pic-out");
    od_popover_add_separator(pop);
  }
  if (one && sl_pic_holds(sh)) {
    item(pop, sl, "photo-plus", _("Поместить картинку в фигуру"), NULL, "pic-into");
    od_popover_add_separator(pop);
  }
  state(sl)->menu_x = (wx - ox) / sc;
  state(sl)->menu_y = (wy - oy) / sc;
  if (one && sl_shape_is_group(sh) && !sh->pinned && sl_crop_in_group(sh, sl->objbar->menu_x, sl->objbar->menu_y)) {
    item(pop, sl, "crop", _("Обрезать картинку"), NULL, "crop-in");
    od_popover_add_separator(pop);
  }
  item(pop, sl, "cut", _("Вырезать"), "Ctrl+X", "cut");
  item(pop, sl, "copy", _("Копировать"), "Ctrl+C", "copy");
  item(pop, sl, "clipboard", _("Вставить"), "Ctrl+V", "paste");
  item(pop, sl, "copy-plus", _("Дублировать"), "Ctrl+D", "dup");
  if (!sh->smart) {
    item(pop, sl, "brush", _("Копировать стиль"), "Ctrl+Alt+C", "style-copy");
    if (sl_style_has()) item(pop, sl, "paint", _("Вставить стиль"), "Ctrl+Alt+V", "style-paste");
  }
  od_popover_add_separator(pop);
  if (sl_obj_can_group(sl)) item(pop, sl, "box-multiple", _("Сгруппировать"), "Ctrl+G", "group");
  if (sl_obj_can_ungroup(sl)) item(pop, sl, "box-multiple", _("Разгруппировать"), "Ctrl+Shift+G", "ungroup");
  item(pop, sl, "stack-front", _("На передний план"), "Ctrl+Shift+]", "front");
  item(pop, sl, "stack-back", _("На задний план"), "Ctrl+Shift+[", "back");
  item(pop, sl, "stack-2", _("Порядок, выравнивание, размер"), NULL, "arrange");
  item(pop, sl, sh->pinned ? "lock-open" : "lock", sh->pinned ? _("Разблокировать") : _("Заблокировать"), "Ctrl+Shift+L", "lock");
  od_popover_add_separator(pop);
  item(pop, sl, "trash", _("Удалить"), node ? NULL : "Del", "del");
  gtk_popover_popup(GTK_POPOVER(pop));
}

gboolean sl_objbar_debug(Sl *sl, const char *cmd, const char *arg) {
  double a = 0, b = 0, c = 0, d = 0;
  SlColor col;
  if (!strcmp(cmd, "all")) sl_sel_all(sl);
  else if (!strcmp(cmd, "group")) sl_obj_group(sl);
  else if (!strcmp(cmd, "ungroup")) sl_obj_ungroup(sl);
  else if (!strcmp(cmd, "dist") && arg) sl_obj_distribute(sl, *arg == 'v');
  else if (!strcmp(cmd, "lock")) sl_obj_lock(sl);
  else if (!strcmp(cmd, "stylecopy")) sl_style_copy(sl);
  else if (!strcmp(cmd, "stylepaste")) sl_style_paste(sl);
  else if (!strcmp(cmd, "clone") && arg && sscanf(arg, "%lf,%lf", &a, &b) == 2) { sl_editor_push(sl); sl_obj_clone(sl, a, b); sl_editor_end(sl); }
  else if (!strcmp(cmd, "alpha") && arg) set_alpha(sl, g_ascii_strtod(arg, NULL));
  else if (!strcmp(cmd, "shadow") && arg) set_shadow(sl, atoi(arg));
  else if (!strcmp(cmd, "shadowtune") && arg && sscanf(arg, "%lf,%lf,%lf", &a, &b, &c) == 3) {
    GdkRGBA k = {.9, .2, .1, 1};
    tune(sl, 'b', a, NULL, FALSE);
    tune(sl, 'd', b, NULL, TRUE);
    tune(sl, 'a', c, NULL, TRUE);
    tune(sl, 'c', 0, &k, TRUE);
  } else if (!strcmp(cmd, "radius") && arg) set_radius(sl, g_ascii_strtod(arg, NULL));
  else if (!strcmp(cmd, "corner") && arg && sscanf(arg, "%lf,%lf", &a, &b) == 2) set_radius_at(sl, (int)a, b);
  else if (!strcmp(cmd, "shape") && arg) set_outline(sl, arg);
  else if (!strcmp(cmd, "replace") && arg) sl_replace_picture(sl, arg);
  else if (!strcmp(cmd, "icon") && arg) icon_insert(sl, arg);
  else if (!strcmp(cmd, "iconcolor") && arg && sl_color_parse(arg, &col)) { GdkRGBA k = {col.r, col.g, col.b, 1}; icon_color(sl, &k); }
  else if (!strcmp(cmd, "ratio") && arg) { sl_crop_start(sl, sl->sel); set_ratio(sl, atoi(arg)); sl_crop_end(sl); }
  else if (!strcmp(cmd, "cropstart")) sl_crop_start(sl, sl->sel);
  else if (!strcmp(cmd, "crop") && arg && sscanf(arg, "%lf,%lf,%lf,%lf", &a, &b, &c, &d) == 4 && selected(sl) && is_picture(selected(sl))) {
    sl_editor_push(sl);
    SlShape *sh = sl_editor_mut(sl, sl->cur)->shapes[sl->sel];
    double f[4];
    full_of(sh, f);
    sh->x += f[0] + a * f[2];
    sh->y += f[1] + b * f[3];
    sh->w = f[2] * (1 - a - c);
    sh->h = f[3] * (1 - b - d);
    sh->crop_l = a; sh->crop_t = b; sh->crop_r = c; sh->crop_b = d;
    sh->dirty |= SL_DIRTY_XFRM | SL_DIRTY_PICTURE;
    sl_editor_end(sl);
  } else return FALSE;
  return TRUE;
}

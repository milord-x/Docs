#include "shell.h"
#include "../theme.h"
#include "slides.h"
#include "show.h"
#include "presenter.h"
#include "spelling.h"
#include "ui.h"
#include "i18n.h"
#include <math.h>
#include <string.h>

#define THUMB_W 164
#define SIDE_PAD_L 34
#define SIDE_GAP 14

SlSlide *sl_cur_slide(Sl *sl) {
  if (!sl->pres->slides->len) return NULL;
  return sl->pres->slides->pdata[CLAMP(sl->cur, 0, (int)sl->pres->slides->len - 1)];
}

static int n_slides(Sl *sl) { return sl->pres->slides->len; }

void sl_view_geometry(Sl *sl, double *ox, double *oy, double *scale) {
  int W = gtk_widget_get_allocated_width(sl->canvas) - (sl->presenting ? 0 : sl->inset), H = gtk_widget_get_allocated_height(sl->canvas);
  double pad = sl->presenting ? 0 : (W > 900 ? 36 : W > 500 ? 22 : 10);
  double s = MIN((W - 2 * pad) / sl->pres->width, (H - 2 * pad) / sl->pres->height);
  if (s <= 0) s = 0.01;
  *scale = s;
  *ox = floor((W - sl->pres->width * s) / 2);
  *oy = floor((H - sl->pres->height * s) / 2);
}

typedef struct {
  cairo_surface_t *surface;
  int px;
} CacheEntry;

static gboolean popover_destroy_idle(gpointer pop) {
  gtk_widget_destroy(pop);
  return G_SOURCE_REMOVE;
}

void sl_popover_closed(GtkWidget *pop, gpointer unused) {
  g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, popover_destroy_idle, g_object_ref(pop), g_object_unref);
}

static void cache_entry_free(gpointer p) {
  CacheEntry *e = p;
  cairo_surface_destroy(e->surface);
  g_free(e);
}

static guint64 main_key(Sl *sl, SlSlide *s, int idx) {
  guint flags = 0;
  if (sl->doc->editing && !sl->presenting) flags |= 1;
  if (sl->find_text && sl->hl_slide == idx && sl->hl_len > 0) flags |= 2;
  if (sl_editor_hidden_text(sl) && idx == sl->cur) flags |= 4;
  return ((guint64)s->stamp << 3) | flags;
}

static void render_opts(Sl *sl, int idx, SlRenderOpts *o) {
  memset(o, 0, sizeof *o);
  o->slide_number = idx + 1;
  o->edit_hints = sl->doc->editing && !sl->presenting;
  if (sl->find_text && sl->hl_slide == idx && sl->hl_len > 0) {
    o->hl_text = sl_slide_text(sl->pres->slides->pdata[idx], sl->hl_shape, NULL);
    o->hl_para = sl->hl_para;
    o->hl_start = sl->hl_start;
    o->hl_len = sl->hl_len;
  }
  if (idx == sl->cur) o->hide_text = sl_editor_hidden_text(sl);
}

static void prune_main_cache(Sl *sl) {
  if (g_hash_table_size(sl->main_cache) <= 4) return;
  GHashTable *keep = g_hash_table_new(g_int64_hash, g_int64_equal);
  for (int d = -1; d <= 1; d++) {
    int i = sl->cur + d;
    if (i < 0 || i >= n_slides(sl)) continue;
    SlSlide *s = sl->pres->slides->pdata[i];
    guint64 *k = g_new(guint64, 1);
    *k = main_key(sl, s, i);
    g_hash_table_add(keep, k);
  }
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, sl->main_cache);
  while (g_hash_table_iter_next(&it, &k, &v))
    if (!g_hash_table_contains(keep, k)) g_hash_table_iter_remove(&it);
  GList *keys = g_hash_table_get_keys(keep);
  g_list_free_full(keys, g_free);
  g_hash_table_unref(keep);
}

static int target_px(Sl *sl) {
  double ox, oy, s;
  sl_view_geometry(sl, &ox, &oy, &s);
  return MAX(1, (int)ceil(sl->pres->width * s * gtk_widget_get_scale_factor(sl->canvas)));
}

static CacheEntry *render_main(Sl *sl, int idx, int px) {
  SlSlide *s = sl->pres->slides->pdata[idx];
  SlRenderOpts o;
  render_opts(sl, idx, &o);
  CacheEntry *e = g_new0(CacheEntry, 1);
  e->surface = sl_render_surface(sl->pres, s, px, &o);
  e->px = px;
  guint64 *k = g_new(guint64, 1);
  *k = main_key(sl, s, idx);
  g_hash_table_replace(sl->main_cache, k, e);
  return e;
}

static gboolean prerender_idle(gpointer data) {
  Sl *sl = data;
  sl->prerender_id = 0;
  int px = target_px(sl);
  for (int d = 1; d >= -1; d -= 2) {
    int i = sl->cur + d;
    if (i < 0 || i >= n_slides(sl)) continue;
    SlSlide *s = sl->pres->slides->pdata[i];
    guint64 k = main_key(sl, s, i);
    CacheEntry *e = g_hash_table_lookup(sl->main_cache, &k);
    if (!e || e->px != px) {
      render_main(sl, i, px);
      sl->prerender_id = g_idle_add_full(G_PRIORITY_LOW, prerender_idle, sl, NULL);
      return G_SOURCE_REMOVE;
    }
  }
  prune_main_cache(sl);
  return G_SOURCE_REMOVE;
}

static void schedule_prerender(Sl *sl) {
  if (!sl->prerender_id) sl->prerender_id = g_idle_add_full(G_PRIORITY_LOW, prerender_idle, sl, NULL);
}

static gboolean rerender_timeout(gpointer data) {
  Sl *sl = data;
  sl->rerender_id = 0;
  gtk_widget_queue_draw(sl->canvas);
  sl->main_px = target_px(sl);
  return G_SOURCE_REMOVE;
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
}

static void paint_surface(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double h, double alpha) {
  int sw = cairo_image_surface_get_width(s);
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, w / sw, w / sw);
  cairo_set_source_surface(cr, s, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), fabs(w - sw) < 0.5 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_GOOD);
  cairo_rectangle(cr, 0, 0, sw, cairo_image_surface_get_height(s));
  cairo_clip(cr);
  cairo_paint_with_alpha(cr, alpha);
  cairo_restore(cr);
  (void)h;
}

static cairo_surface_t *current_surface(Sl *sl, gboolean *exact) {
  SlSlide *s = sl_cur_slide(sl);
  if (!s) return NULL;
  int px = target_px(sl);
  guint64 k = main_key(sl, s, sl->cur);
  CacheEntry *e = g_hash_table_lookup(sl->main_cache, &k);
  if (e && e->px != px) {
    if (!sl->rerender_id) sl->rerender_id = g_timeout_add(90, rerender_timeout, sl);
    if (sl->main_px == px) e = render_main(sl, sl->cur, px);
  }
  if (!e) e = render_main(sl, sl->cur, px);
  *exact = e->px == px;
  return e->surface;
}

static gboolean canvas_draw(GtkWidget *w, cairo_t *cr, Sl *sl) {
  if (sl->show) { sl_show_draw(sl->show, cr); return TRUE; }
  od_src_canvas(cr);
  cairo_paint(cr);
  SlSlide *s = sl_cur_slide(sl);
  if (!s) return TRUE;
  double ox, oy, scale;
  sl_view_geometry(sl, &ox, &oy, &scale);
  double sw = sl->pres->width * scale, sh = sl->pres->height * scale;
  gboolean exact = FALSE;
  cairo_surface_t *surf = current_surface(sl, &exact);
  for (int i = 6; i >= 1; i--) {
    rounded(cr, ox - i, oy - i, sw + 2 * i, sh + 2 * i, 6 + i);
    od_src(cr, 1, 0.006 * (7 - i));
    cairo_fill(cr);
  }
  rounded(cr, ox - 0.5, oy - 0.5, sw + 1, sh + 1, 6.5);
  od_src(cr, 1, 0.14);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  rounded(cr, ox, oy, sw, sh, 6);
  cairo_clip(cr);
  if (sl_anim_draw(sl, cr, ox, oy, scale)) return TRUE;
  paint_surface(cr, surf, ox, oy, sw, sh, 1);
  sl_inplace_draw(sl, cr, ox, oy, scale);
  cairo_reset_clip(cr);
  sl_ai_draw(sl, cr, surf, ox, oy, scale);
  if (sl->doc->editing && !sl->drag_started) sl_spell_draw(sl, cr, ox, oy, scale);
  if (sl->doc->editing) sl_editor_draw(sl, cr, ox, oy, scale);
  sl_inplace_draw_bar(sl, cr, ox, oy, scale);
  if (exact) schedule_prerender(sl);
  return TRUE;
}

void sl_view_set_presenting(Sl *sl, gboolean on) {
  if (sl->presenting == on) return;
  if (on) sl_editor_commit_text(sl);
  sl_inplace_stop(sl);
  sl->presenting = on;
  if (on) sl->show = sl_show_new(sl);
  else g_clear_pointer(&sl->show, sl_show_free);
  gtk_revealer_set_transition_type(GTK_REVEALER(sl->side_rev), GTK_REVEALER_TRANSITION_TYPE_NONE);
  gtk_revealer_set_reveal_child(GTK_REVEALER(sl->side_rev), !on && sl->sidebar_wanted);
  gtk_revealer_set_transition_type(GTK_REVEALER(sl->side_rev), GTK_REVEALER_TRANSITION_TYPE_SLIDE_RIGHT);
  sl_view_changed(sl);
  sl_anim_changed(sl);
  gtk_widget_grab_focus(sl->canvas);
  if (on) sl_presenter_begin(sl);
  else sl_presenter_end(sl);
}

#define LINE_SEP "\342\200\250"

static char *notes_get(GtkTextBuffer *buf) {
  GtkTextIter a, b;
  gtk_text_buffer_get_bounds(buf, &a, &b);
  char *t = gtk_text_buffer_get_text(buf, &a, &b, FALSE), **p = g_strsplit(t, LINE_SEP, -1), *r = g_strjoinv("\v", p);
  g_strfreev(p);
  g_free(t);
  return r;
}

static void notes_show(Sl *sl, gboolean on) {
  if (gtk_revealer_get_reveal_child(GTK_REVEALER(sl->notes_rev)) == on) return;
  gtk_revealer_set_reveal_child(GTK_REVEALER(sl->notes_rev), on);
  od_icon_set_name(od_button_get_icon(sl->notes_btn), on ? "chevron-down" : "chevron-up");
}

static void update_notes(Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  gboolean edit = sl->doc->editing && (sl->doc->caps & OD_CAP_EDIT), any = edit;
  for (int i = 0; i < n_slides(sl) && !any; i++) any = ((SlSlide *)sl->pres->slides->pdata[i])->notes != NULL;
  gtk_widget_set_visible(sl->notes_box, any && s && !sl->presenting);
  if (!any || !s) return;
  gtk_text_view_set_editable(GTK_TEXT_VIEW(sl->notes_view), edit);
  gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(sl->notes_view), edit);
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->notes_view));
  char *cur = notes_get(buf);
  if (g_strcmp0(cur, s->notes ? s->notes : "")) {
    char **p = g_strsplit(s->notes ? s->notes : "", "\v", -1), *t = g_strjoinv(LINE_SEP, p);
    sl->notes_loading = TRUE;
    gtk_text_buffer_set_text(buf, t, -1);
    sl->notes_loading = FALSE;
    GtkTextIter it;
    gtk_text_buffer_get_start_iter(buf, &it);
    gtk_text_buffer_place_cursor(buf, &it);
    g_free(t);
    g_strfreev(p);
  }
  g_free(cur);
  notes_show(sl, sl->notes_open < 0 ? gtk_widget_get_allocated_height(sl->root) >= 520 || gtk_widget_get_allocated_height(sl->root) <= 1 : sl->notes_open);
}

static void notes_toggle(GtkWidget *b, Sl *sl) {
  sl->notes_open = !gtk_revealer_get_reveal_child(GTK_REVEALER(sl->notes_rev));
  notes_show(sl, sl->notes_open);
  if (!sl->notes_open && gtk_widget_has_focus(sl->notes_view)) gtk_widget_grab_focus(sl->canvas);
}

void sl_notes_reveal(Sl *sl) {
  sl->notes_open = TRUE;
  update_notes(sl);
}

char *sl_notes_selection(Sl *sl) {
  GtkTextIter a, b;
  if (!gtk_widget_has_focus(sl->notes_view) ||
      !gtk_text_buffer_get_selection_bounds(gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->notes_view)), &a, &b)) return NULL;
  return gtk_text_iter_get_text(&a, &b);
}

static void notes_changed(GtkTextBuffer *buf, Sl *sl) {
  if (sl->notes_loading) return;
  char *t = notes_get(buf);
  sl_editor_notes_typed(sl, t);
  g_free(t);
}

static gboolean notes_focus(GtkWidget *w, GdkEventFocus *e, Sl *sl) {
  if (e->in) sl_editor_commit_text(sl);
  sl->notes_typing = FALSE;
  gtk_widget_queue_draw(w);
  return FALSE;
}

static gboolean notes_hint(GtkWidget *w, cairo_t *cr, Sl *sl) {
  if (gtk_text_buffer_get_char_count(gtk_text_view_get_buffer(GTK_TEXT_VIEW(w))) || gtk_widget_has_focus(w)) return FALSE;
  PangoLayout *l = gtk_widget_create_pango_layout(w, sl->doc->editing ? _("Нажмите, чтобы добавить заметки") : _("У этого слайда нет заметок"));
  od_src(cr, .54, 1);
  cairo_move_to(cr, gtk_text_view_get_left_margin(GTK_TEXT_VIEW(w)), gtk_text_view_get_top_margin(GTK_TEXT_VIEW(w)));
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
  return FALSE;
}

static int thumb_h(Sl *sl) { return (int)round(THUMB_W * sl->pres->height / sl->pres->width); }
static int item_h(Sl *sl) { return thumb_h(sl) + SIDE_GAP; }

static void side_resize(Sl *sl) {
  gtk_widget_set_size_request(sl->side_area, THUMB_W + SIDE_PAD_L + 16, n_slides(sl) * item_h(sl) + SIDE_GAP);
}

static gboolean thumb_idle(gpointer data) {
  Sl *sl = data;
  GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sl->side_scroll));
  double top = gtk_adjustment_get_value(adj), page = gtk_adjustment_get_page_size(adj);
  int ih = item_h(sl), n = n_slides(sl);
  int first = MAX(0, (int)(top / ih) - 1), last = MIN(n - 1, (int)((top + page) / ih) + 1);
  if (!gtk_widget_get_mapped(sl->side_area)) last = first - 1;
  int px = THUMB_W * gtk_widget_get_scale_factor(sl->side_area);
  for (int pass = 0; pass < 2; pass++) {
    int a = pass ? 0 : first, b = pass ? n - 1 : last;
    for (int i = a; i <= b; i++) {
      SlSlide *s = sl->pres->slides->pdata[i];
      guint key = s->stamp;
      if (g_hash_table_contains(sl->thumbs, GUINT_TO_POINTER(key))) continue;
      SlRenderOpts o = {.slide_number = i + 1};
      cairo_surface_t *surf = sl_render_surface(sl->pres, s, px, &o);
      g_hash_table_insert(sl->thumbs, GUINT_TO_POINTER(key), surf);
      gtk_widget_queue_draw(sl->side_area);
      return G_SOURCE_CONTINUE;
    }
    if (n > 60) break;
  }
  sl->thumb_idle = 0;
  return G_SOURCE_REMOVE;
}

static void queue_thumbs(Sl *sl) {
  if (!sl->thumb_idle) sl->thumb_idle = g_idle_add_full(G_PRIORITY_LOW + 10, thumb_idle, sl, NULL);
}

static void prune_thumbs(Sl *sl) {
  GHashTable *live = g_hash_table_new(g_direct_hash, g_direct_equal);
  for (int i = 0; i < n_slides(sl); i++)
    g_hash_table_add(live, GUINT_TO_POINTER(((SlSlide *)sl->pres->slides->pdata[i])->stamp));
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, sl->thumbs);
  while (g_hash_table_iter_next(&it, &k, &v))
    if (!g_hash_table_contains(live, k)) g_hash_table_iter_remove(&it);
  g_hash_table_unref(live);
}

static gboolean picked(Sl *sl, int i) {
  for (guint k = 0; sl->picked && k < sl->picked->len; k++) if (g_array_index(sl->picked, int, k) == i) return TRUE;
  return FALSE;
}

const int *sl_side_list(Sl *sl, int *n) {
  *n = 1;
  if (!sl->picked || sl->picked->len < 2 || !picked(sl, sl->cur) || g_array_index(sl->picked, int, sl->picked->len - 1) >= n_slides(sl)) return &sl->cur;
  *n = sl->picked->len;
  return (int *)sl->picked->data;
}

static int by_number(gconstpointer a, gconstpointer b) { return *(const int *)a - *(const int *)b; }

void sl_side_pick(Sl *sl, const int *idx, int n, int cur) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(int));
  if (n > 1) g_array_append_vals(a, idx, n);
  g_array_sort(a, by_number);
  if (sl->picked) g_array_unref(sl->picked);
  sl->picked = a;
  if (n < 2) sl->pick_anchor = cur;
  if (sl->side_area) gtk_widget_queue_draw(sl->side_area);
}

static void pick_range(Sl *sl, int to) {
  int from = CLAMP(sl->pick_anchor, 0, n_slides(sl) - 1), a = MIN(from, to), b = MAX(from, to), *all = g_new(int, b - a + 1);
  for (int i = a; i <= b; i++) all[i - a] = i;
  sl_view_goto(sl, to, FALSE);
  sl_side_pick(sl, all, b - a + 1, from);
  sl->pick_anchor = from;
  g_free(all);
}

static void pick_toggle(Sl *sl, int i) {
  int n;
  const int *idx = sl_side_list(sl, &n);
  gboolean had = FALSE;
  GArray *a = g_array_new(FALSE, FALSE, sizeof(int));
  for (int k = 0; k < n; k++) if (idx[k] == i) had = TRUE; else g_array_append_val(a, idx[k]);
  if (!had) g_array_append_val(a, i);
  if (a->len) {
    int cur = had && i == sl->cur ? g_array_index(a, int, 0) : had ? sl->cur : i;
    sl_view_goto(sl, cur, FALSE);
    sl_side_pick(sl, (int *)a->data, a->len, cur);
  }
  g_array_unref(a);
}

static gboolean side_draw(GtkWidget *w, cairo_t *cr, Sl *sl) {
  int n_picked;
  sl_side_list(sl, &n_picked);
  double x1, y1, x2, y2;
  cairo_clip_extents(cr, &x1, &y1, &x2, &y2);
  int ih = item_h(sl), th = thumb_h(sl), n = n_slides(sl);
  int first = MAX(0, (int)(y1 / ih) - 1), last = MIN(n - 1, (int)(y2 / ih) + 1);
  gboolean missing = FALSE;
  PangoLayout *lay = gtk_widget_create_pango_layout(w, NULL);
  PangoFontDescription *fd = pango_font_description_from_string("600 11px");
  pango_layout_set_font_description(lay, fd);
  pango_font_description_free(fd);
  for (int i = first; i <= last; i++) {
    SlSlide *s = sl->pres->slides->pdata[i];
    double x = SIDE_PAD_L, y = SIDE_GAP + i * ih;
    gboolean cur = i == sl->cur, in = n_picked > 1 && picked(sl, i), moves = sl->dragging && (i == sl->drag_from || in);
    if (moves) cairo_push_group(cr);
    if (in) {
      rounded(cr, 4, y - SIDE_GAP / 2. + 1, SIDE_PAD_L + THUMB_W + 6, ih - 2, 9);
      od_src(cr, 1, .13);
      cairo_fill(cr);
    }
    char num[16];
    g_snprintf(num, sizeof num, "%d", i + 1);
    pango_layout_set_text(lay, num, -1);
    int lw, lh;
    pango_layout_get_pixel_size(lay, &lw, &lh);
    cairo_move_to(cr, SIDE_PAD_L - 9 - lw, y + 1);
    od_src(cr, cur || in ? 1 : .56, 1);
    pango_cairo_show_layout(cr, lay);
    if (s->skip) {
      cairo_move_to(cr, SIDE_PAD_L - 12 - lw, y + lh + 1);
      cairo_line_to(cr, SIDE_PAD_L - 6, y + 1);
      cairo_set_line_width(cr, 1.5);
      cairo_stroke(cr);
    }
    cairo_surface_t *surf = g_hash_table_lookup(sl->thumbs, GUINT_TO_POINTER(s->stamp));
    cairo_save(cr);
    rounded(cr, x, y, THUMB_W, th, 4);
    cairo_clip(cr);
    if (surf) paint_surface(cr, surf, x, y, THUMB_W, th, 1);
    else {
      SlColor c = s->bg.type == SL_FILL_SOLID ? s->bg.color : s->bg.type == SL_FILL_GRAD && s->bg.n_stops ? s->bg.stops[0].c : sl_rgb(0xffffff);
      cairo_set_source_rgb(cr, c.r, c.g, c.b);
      cairo_paint(cr);
      missing = TRUE;
    }
    cairo_restore(cr);
    if (cur) {
      rounded(cr, x - 3.5, y - 3.5, THUMB_W + 7, th + 7, 4 + 3.5);
      od_src(cr, 1, 1);
      cairo_set_line_width(cr, 2);
      cairo_stroke(cr);
    } else {
      rounded(cr, x - 0.5, y - 0.5, THUMB_W + 1, th + 1, 4.5);
      od_src(cr, 1, i == sl->hover_thumb ? 0.45 : 0.14);
      cairo_set_line_width(cr, 1);
      cairo_stroke(cr);
    }
    if (moves) {
      cairo_pop_group_to_source(cr);
      cairo_paint_with_alpha(cr, 0.35);
    }
  }
  if (sl->dragging && sl->drag_to >= 0) {
    double y = SIDE_GAP + sl->drag_to * ih - SIDE_GAP / 2.0;
    od_src(cr, 1, 1);
    rounded(cr, SIDE_PAD_L - 4, y - 1.5, THUMB_W + 8, 3, 1.5);
    cairo_fill(cr);
  }
  g_object_unref(lay);
  if (missing) queue_thumbs(sl);
  return TRUE;
}

static int side_index_at(Sl *sl, double y) {
  int i = (int)((y - SIDE_GAP / 2.0) / item_h(sl));
  return i >= 0 && i < n_slides(sl) ? i : -1;
}

static void scroll_side_to(Sl *sl, int i) {
  GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sl->side_scroll));
  double top = gtk_adjustment_get_value(adj), page = gtk_adjustment_get_page_size(adj);
  double y0 = i * item_h(sl), y1 = y0 + item_h(sl) + SIDE_GAP;
  if (y0 < top) gtk_adjustment_set_value(adj, y0);
  else if (y1 > top + page) gtk_adjustment_set_value(adj, y1 - page);
}

static void menu_action(GtkWidget *row, Sl *sl) {
  const char *action = g_object_get_data(G_OBJECT(row), "sl-action");
  int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "sl-index"));
  int n;
  const int *list = sl_side_list(sl, &n);
  if (!strcmp(action, "copy")) sl_clip_copy_slides(sl, list, n);
  else if (!strcmp(action, "paste")) sl_clip_paste(sl);
  else if (n > 1 && (!strcmp(action, "dup") || !strcmp(action, "del") || !strcmp(action, "skip"))) sl_editor_slides(sl, action, list, n);
  else if (n > 1 && (!strcmp(action, "up") || !strcmp(action, "down"))) sl_editor_slides_move(sl, list, n, *action == 'u' ? MAX(list[0] - 1, 0) : MIN(list[n - 1] + 2, n_slides(sl)));
  else sl_editor_slide_action(sl, action, idx);
}

static void side_menu(Sl *sl, int idx, double y) {
  GtkWidget *pop = od_popover_new(sl->side_area);
  GdkRectangle r = {SIDE_PAD_L + THUMB_W / 2, (int)y, 1, 1};
  gtk_popover_set_pointing_to(GTK_POPOVER(pop), &r);
  gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_RIGHT);
  static const struct { const char *icon, *label, *action, *keys; } rows[] = {
    {"square-plus", N_("Новый слайд"), "new", "Enter"}, {"copy-plus", N_("Дублировать"), "dup", "Ctrl+D"}, {NULL},
    {"copy", N_("Копировать"), "copy", "Ctrl+C"}, {"clipboard", N_("Вставить"), "paste", "Ctrl+V"}, {NULL},
    {"arrow-up", N_("Переместить вверх"), "up", "Ctrl+↑"}, {"arrow-down", N_("Переместить вниз"), "down", "Ctrl+↓"}, {"eye-off", N_("Скрыть при показе"), "skip"}, {NULL},
    {"trash", N_("Удалить слайд"), "del", "Del"},
  };
  int n;
  const int *list = sl_side_list(sl, &n);
  int top = n > 1 ? list[0] : idx, end = n > 1 ? list[n - 1] : idx;
  for (guint i = 0; i < G_N_ELEMENTS(rows); i++) {
    if (!rows[i].icon) { od_popover_add_separator(pop); continue; }
    gboolean back = !strcmp(rows[i].action, "skip") && ((SlSlide *)sl->pres->slides->pdata[idx])->skip;
    GtkWidget *row = od_menu_row_new(back ? "eye" : rows[i].icon, back ? _("Вернуть в показ") : n > 1 && !strcmp(rows[i].action, "del") ? _("Удалить слайды") : _(rows[i].label), rows[i].keys);
    g_object_set_data(G_OBJECT(row), "sl-action", (gpointer)rows[i].action);
    g_object_set_data(G_OBJECT(row), "sl-index", GINT_TO_POINTER(idx));
    if ((!strcmp(rows[i].action, "up") && top == 0) || (!strcmp(rows[i].action, "down") && end == n_slides(sl) - 1) ||
        (!strcmp(rows[i].action, "del") && n_slides(sl) <= 1))
      gtk_widget_set_sensitive(row, FALSE);
    od_popover_add_row(pop, row, G_CALLBACK(menu_action), sl);
  }
  g_signal_connect(pop, "closed", G_CALLBACK(sl_popover_closed), NULL);
  gtk_popover_popup(GTK_POPOVER(pop));
}

static gboolean side_press(GtkWidget *w, GdkEventButton *e, Sl *sl) {
  if (e->type != GDK_BUTTON_PRESS) return TRUE;
  int i = side_index_at(sl, e->y);
  if (i < 0) return TRUE;
  gboolean edit = sl->doc->editing, shift = (e->state & GDK_SHIFT_MASK) != 0, ctrl = (e->state & GDK_CONTROL_MASK) != 0;
  sl->pick_alone = FALSE;
  if (edit) {
    sl_editor_commit_text(sl);
    gtk_widget_grab_focus(w);
    sl_crop_end(sl);
    if (sl->sel >= 0) sl_sel_set(sl, NULL, 0, -1);
  }
  if (edit && e->button == 1 && shift) { pick_range(sl, i); return TRUE; }
  if (edit && e->button == 1 && ctrl) { pick_toggle(sl, i); return TRUE; }
  int n;
  sl_side_list(sl, &n);
  if (edit && n > 1 && picked(sl, i)) sl->pick_alone = TRUE;
  else {
    sl_view_goto(sl, i, FALSE);
    sl_side_pick(sl, NULL, 0, i);
  }
  if (e->button == 3 && sl->doc->editing) side_menu(sl, i, e->y);
  if (e->button == 1 && sl->doc->editing) {
    sl->drag_from = i;
    sl->drag_y0 = e->y;
    sl->drag_to = -1;
  }
  return TRUE;
}

static gboolean side_motion(GtkWidget *w, GdkEventMotion *e, Sl *sl) {
  int i = side_index_at(sl, e->y);
  if (i != sl->hover_thumb) {
    sl->hover_thumb = i;
    gtk_widget_queue_draw(w);
  }
  if (sl->drag_from >= 0 && (e->state & GDK_BUTTON1_MASK)) {
    if (!sl->dragging && fabs(e->y - sl->drag_y0) > 6) sl->dragging = TRUE;
    if (sl->dragging) {
      int to = (int)((e->y + item_h(sl) / 2.0 - SIDE_GAP) / item_h(sl));
      to = CLAMP(to, 0, n_slides(sl));
      if (to != sl->drag_to) {
        sl->drag_to = to;
        gtk_widget_queue_draw(w);
      }
      GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sl->side_scroll));
      double top = gtk_adjustment_get_value(adj), page = gtk_adjustment_get_page_size(adj);
      if (e->y < top + 30) gtk_adjustment_set_value(adj, top - 12);
      else if (e->y > top + page - 30) gtk_adjustment_set_value(adj, top + 12);
    }
  }
  return TRUE;
}

static gboolean side_release(GtkWidget *w, GdkEventButton *e, Sl *sl) {
  if (sl->dragging && sl->drag_to >= 0) {
    int from = sl->drag_from, to = sl->drag_to, n;
    const int *idx = sl_side_list(sl, &n);
    sl->dragging = FALSE;
    sl->drag_from = -1;
    if (n > 1) sl_editor_slides_move(sl, idx, n, to);
    else sl_editor_slides_move(sl, &from, 1, to);
  } else if (sl->pick_alone && e->button == 1 && sl->drag_from >= 0) {
    int i = sl->drag_from;
    sl_view_goto(sl, i, FALSE);
    sl_side_pick(sl, NULL, 0, i);
  }
  sl->pick_alone = FALSE;
  sl->dragging = FALSE;
  sl->drag_from = -1;
  sl->drag_to = -1;
  gtk_widget_queue_draw(w);
  return TRUE;
}

static gboolean side_key(Sl *sl, GdkEventKey *e, guint mods) {
  gboolean ctrl = (mods & GDK_CONTROL_MASK) != 0, shift = (mods & GDK_SHIFT_MASK) != 0;
  guint k = gdk_keyval_to_lower(e->keyval);
  int n, total = n_slides(sl);
  const int *idx = sl_side_list(sl, &n);
  if (mods & GDK_MOD1_MASK) return FALSE;
  if (sl->dragging) {
    if (k == GDK_KEY_Escape) { sl->dragging = FALSE; sl->drag_from = sl->drag_to = -1; gtk_widget_queue_draw(sl->side_area); }
    return TRUE;
  }
  if (ctrl && k == GDK_KEY_a) {
    sl->pick_anchor = 0;
    int cur = sl->cur, *all = g_new(int, total);
    for (int i = 0; i < total; i++) all[i] = i;
    sl_side_pick(sl, all, total, cur);
    g_free(all);
    return TRUE;
  }
  if (ctrl && k == GDK_KEY_d) { sl_editor_slides(sl, "dup", idx, n); return TRUE; }
  if (ctrl && (k == GDK_KEY_c || k == GDK_KEY_x)) {
    sl_clip_copy_slides(sl, idx, n);
    if (k == GDK_KEY_x) sl_editor_slides(sl, "del", idx, n);
    return TRUE;
  }
  if (ctrl && k == GDK_KEY_v) { sl_clip_paste(sl); return TRUE; }
  int dir = 0;
  switch (e->keyval) {
    case GDK_KEY_Up: case GDK_KEY_KP_Up: case GDK_KEY_Left: dir = -1; break;
    case GDK_KEY_Down: case GDK_KEY_KP_Down: case GDK_KEY_Right: dir = 1; break;
    case GDK_KEY_Home: if (shift) { pick_range(sl, 0); return TRUE; } break;
    case GDK_KEY_End: if (shift) { pick_range(sl, total - 1); return TRUE; } break;
    case GDK_KEY_Delete: case GDK_KEY_KP_Delete: case GDK_KEY_BackSpace: if (!ctrl) { sl_editor_slides(sl, "del", idx, n); return TRUE; } break;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: if (!ctrl) { sl_editor_slide_action(sl, "new", idx[n - 1]); return TRUE; } break;
    case GDK_KEY_Escape: if (n > 1) { sl_side_pick(sl, NULL, 0, sl->cur); return TRUE; } gtk_widget_grab_focus(sl->canvas); return TRUE;
  }
  if (!dir) return FALSE;
  if (ctrl) { if (dir < 0 ? idx[0] > 0 : idx[n - 1] < total - 1) sl_editor_slides_move(sl, idx, n, dir < 0 ? idx[0] - 1 : idx[n - 1] + 2); }
  else if (shift) pick_range(sl, CLAMP(sl->cur + dir, 0, total - 1));
  else { int to = CLAMP(sl->cur + dir, 0, total - 1); sl_view_goto(sl, to, FALSE); sl_side_pick(sl, NULL, 0, to); }
  return TRUE;
}

static gboolean side_leave(GtkWidget *w, GdkEventCrossing *e, Sl *sl) {
  sl->hover_thumb = -1;
  gtk_widget_queue_draw(w);
  return FALSE;
}

static void side_scrolled(GtkAdjustment *adj, Sl *sl) { queue_thumbs(sl); }

void sl_view_set_sidebar(Sl *sl, gboolean shown) {
  sl->sidebar_wanted = shown;
  gtk_revealer_set_reveal_child(GTK_REVEALER(sl->side_rev), shown && !sl->presenting);
  if (shown) {
    queue_thumbs(sl);
    scroll_side_to(sl, sl->cur);
  }
}

void sl_update_status(Sl *sl) {
  int n = n_slides(sl);
  double W = sl->pres->width, H = sl->pres->height;
  const SlSizePreset *ps = sl_size_preset_of(W, H);
  char ratio[64];
  const char *colon = ps ? strchr(ps->id, ':') : NULL;
  if (colon && H > W) g_snprintf(ratio, sizeof ratio, "%s:%.*s", colon + 1, (int)(colon - ps->id), ps->id);
  else if (ps) g_strlcpy(ratio, ps->id, sizeof ratio);
  else if (fabs(W - H) < 0.5) g_strlcpy(ratio, "1:1", sizeof ratio);
  else g_snprintf(ratio, sizeof ratio, _("%.1f × %.1f см"), W / 72 * 2.54, H / 72 * 2.54);
  char *extra = NULL;
  SlRect all;
  if (sl->doc->editing && sl_sel_count(sl) > 1 && sl_sel_box(sl, &all))
    extra = g_strdup_printf(_(" · выделено: %d, %.0f × %.0f пт"), sl_sel_count(sl), all.w, all.h);
  else if (sl->sel >= 0 && sl->doc->editing) {
    SlSlide *s = sl_cur_slide(sl);
    if (s && sl->sel < s->n_shapes) {
      SlShape *sh = s->shapes[sl->sel];
      extra = g_strdup_printf(_(" · %s %.0f × %.0f пт"), sh->kind == SL_SHAPE_PIC ? _("Изображение")
                              : sh->kind == SL_SHAPE_TABLE ? _("Таблица на слайде") : sh->kind == SL_SHAPE_CHART ? _("Диаграмма")
                              : sh->smart ? _("Схема") : sh->kind == SL_SHAPE_GROUP ? _("Группа") : sh->text ? _("Фигура с текстом") : _("Фигура"),
                              sh->w, sh->h);
    }
  }
  od_doc_set_status(sl->doc, _("Слайд %d из %d · %s%s"), n ? sl->cur + 1 : 0, n, ratio, extra ? extra : "");
  g_free(extra);
}

void sl_view_goto(Sl *sl, int index, gboolean animate) {
  int n = n_slides(sl);
  if (!n) return;
  index = CLAMP(index, 0, n - 1);
  if (index == sl->cur) return;
  sl_editor_commit_text(sl);
  sl_inplace_stop(sl);
  int from = sl->cur;
  sl->cur = index;
  sl_side_pick(sl, NULL, 0, index);
  sl_editor_slide_changed(sl);
  update_notes(sl);
  sl_update_status(sl);
  scroll_side_to(sl, index);
  gtk_widget_queue_draw(sl->side_area);
  gtk_widget_queue_draw(sl->canvas);
  if (sl->show) sl_show_arrive(sl->show, from, animate);
  od_doc_changed(sl->doc);
}

void sl_view_show_current(Sl *sl) { scroll_side_to(sl, sl->cur); }

void sl_view_redraw(Sl *sl) { gtk_widget_queue_draw(sl->canvas); }

void sl_view_changed(Sl *sl) {
  if (sl->cur >= n_slides(sl)) sl->cur = MAX(0, n_slides(sl) - 1);
  prune_thumbs(sl);
  side_resize(sl);
  queue_thumbs(sl);
  update_notes(sl);
  sl_update_status(sl);
  gtk_widget_queue_draw(sl->side_area);
  gtk_widget_queue_draw(sl->canvas);
  if (sl->show) sl_show_changed(sl->show);
  od_doc_changed(sl->doc);
}

static void start_show(Sl *sl, gboolean here) {
  GtkWidget *w = gtk_widget_get_toplevel(sl->root);
  if (!GTK_IS_WINDOW(w) || !n_slides(sl)) return;
  sl_editor_commit_text(sl);
  if (!here) {
    int a = sl->pres->show_from > 0 ? MIN(sl->pres->show_from, n_slides(sl)) - 1 : 0, i = a;
    while (i < n_slides(sl) && ((SlSlide *)sl->pres->slides->pdata[i])->skip) i++;
    sl_view_goto(sl, i < n_slides(sl) ? i : a, FALSE);
  }
  od_shell_fullscreen(w, TRUE);
}

gboolean sl_view_key(Sl *sl, GdkEventKey *e) {
  guint mods = e->state & gtk_accelerator_get_default_mod_mask();
  if (sl->show) return sl_show_key(sl->show, e);
  if (e->keyval == GDK_KEY_F5 && !(mods & (GDK_CONTROL_MASK | GDK_MOD1_MASK))) { start_show(sl, (mods & GDK_SHIFT_MASK) != 0); return TRUE; }
  GtkWidget *top = gtk_widget_get_toplevel(sl->root), *focus = GTK_IS_WINDOW(top) ? gtk_window_get_focus(GTK_WINDOW(top)) : NULL;
  if (sl->doc->editing && GTK_IS_ENTRY(focus)) {
    guint k = gdk_keyval_to_lower(e->keyval);
    if (!((mods & GDK_CONTROL_MASK) && (k == GDK_KEY_z || k == GDK_KEY_y))) return FALSE;
  }
  if (sl_inplace_key(sl, e)) return TRUE;
  if (gtk_widget_has_focus(sl->notes_view) && sl->doc->editing) {
    guint k = gdk_keyval_to_lower(e->keyval);
    if (e->keyval == GDK_KEY_Escape) { gtk_widget_grab_focus(sl->canvas); return TRUE; }
    if ((mods & GDK_CONTROL_MASK) && (k == GDK_KEY_z || k == GDK_KEY_y)) return sl_editor_key(sl, e);
    return FALSE;
  }
  if (sl_smart_pane_focus(sl)) return FALSE;
  if (sl->doc->editing && gtk_widget_has_focus(sl->side_area) && side_key(sl, e, mods)) return TRUE;
  if (sl->doc->editing && sl_editor_key(sl, e)) return TRUE;
  if (sl->text_view) return FALSE;
  if (mods & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) return FALSE;
  if (sl->doc->editing && e->keyval == GDK_KEY_space) return TRUE;
  switch (e->keyval) {
    case GDK_KEY_Right: case GDK_KEY_Down: case GDK_KEY_Page_Down: case GDK_KEY_space: case GDK_KEY_KP_Page_Down:
      sl_view_goto(sl, sl->cur + 1, TRUE);
      return TRUE;
    case GDK_KEY_Left: case GDK_KEY_Up: case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up:
      sl_view_goto(sl, sl->cur - 1, TRUE);
      return TRUE;
    case GDK_KEY_Home: case GDK_KEY_KP_Home:
      sl_view_goto(sl, 0, TRUE);
      return TRUE;
    case GDK_KEY_End: case GDK_KEY_KP_End:
      sl_view_goto(sl, n_slides(sl) - 1, TRUE);
      return TRUE;
  }
  return FALSE;
}

static gboolean canvas_press(GtkWidget *w, GdkEventButton *e, Sl *sl) {
  gtk_widget_grab_focus(w);
  if (sl->show) return sl_show_press(sl->show, e);
  if (sl->picked && sl->picked->len) sl_side_pick(sl, NULL, 0, sl->cur);
  sl_anim_stop(sl);
  if (sl_inplace_press(sl, e)) return TRUE;
  if (sl->doc->editing) return sl_editor_press(sl, e);
  return FALSE;
}

static gboolean canvas_motion(GtkWidget *w, GdkEventMotion *e, Sl *sl) {
  if (sl->show) return sl_show_motion(sl->show, e);
  if (sl_inplace_motion(sl, e)) return TRUE;
  if (sl->doc->editing) return sl_editor_motion(sl, e);
  return FALSE;
}

static gboolean canvas_release(GtkWidget *w, GdkEventButton *e, Sl *sl) {
  if (sl->show) return sl_show_release(sl->show, e);
  if (sl_inplace_release(sl, e)) return TRUE;
  if (sl->doc->editing) return sl_editor_release(sl, e);
  return FALSE;
}

static gboolean canvas_scroll(GtkWidget *w, GdkEventScroll *e, Sl *sl) {
  static double acc;
  if (e->state & GDK_CONTROL_MASK) return FALSE;
  if (sl->drag_started) return TRUE;
  double dy = 0;
  if (e->direction == GDK_SCROLL_DOWN) dy = 1;
  else if (e->direction == GDK_SCROLL_UP) dy = -1;
  else if (e->direction == GDK_SCROLL_SMOOTH) {
    double dx;
    gdk_event_get_scroll_deltas((GdkEvent *)e, &dx, &dy);
  }
  acc += dy;
  if (fabs(acc) >= 1) {
    int step = acc > 0 ? 1 : -1;
    acc = 0;
    if (sl->show) sl_show_step(sl->show, step);
    else sl_view_goto(sl, sl->cur + step, TRUE);
  }
  return TRUE;
}

static void canvas_size(GtkWidget *w, GdkRectangle *a, Sl *sl) {
  int *last = g_object_get_data(G_OBJECT(w), "sl-size");
  if (!last) {
    last = g_new0(int, 2);
    g_object_set_data_full(G_OBJECT(w), "sl-size", last, g_free);
  }
  if (last[0] && (last[0] != a->width || last[1] != a->height)) sl_editor_commit_text(sl);
  last[0] = a->width;
  last[1] = a->height;
}

static const char *module_css =
  ".sl-notes { background: #0a0a0a; border-top: 1px solid #1c1c1c; }"
  ".sl-notes textview, .sl-notes textview text { background: #0a0a0a; color: #d6d6d6; font-size: 14px; }"
  ".sl-notes button.od-btn label { font-weight: 600; color: #a8a8a8; }"
  "textview.sl-textedit, textview.sl-textedit text { background: transparent; background-color: transparent; }"
  "textview.sl-textedit text selection { background: rgba(66,133,244,0.35); }"
  ".sl-canvas { background: @canvas; }"
  ".sl-strip { background: #000; border: 1px solid #2a2a2a; border-radius: 12px; padding: 4px; }"
  ".sl-strip label { color: #d6d6d6; font-weight: 600; font-size: 13px; }";

static void ensure_css(void) {
  static gboolean done;
  if (done) return;
  done = TRUE;
  od_css_add(module_css);
}

void sl_view_build(Sl *sl) {
  ensure_css();
  sl->main_cache = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, cache_entry_free);
  sl->thumbs = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, (GDestroyNotify)cairo_surface_destroy);
  sl->hover_thumb = -1;
  sl->drag_from = sl->drag_to = -1;
  sl->hl_slide = -1;

  sl->root = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  sl->side_rev = gtk_revealer_new();
  gtk_revealer_set_transition_type(GTK_REVEALER(sl->side_rev), GTK_REVEALER_TRANSITION_TYPE_SLIDE_RIGHT);
  gtk_revealer_set_transition_duration(GTK_REVEALER(sl->side_rev), 160);
  sl->side_scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sl->side_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_style_context_add_class(gtk_widget_get_style_context(sl->side_scroll), "od-sidebar");
  gtk_style_context_add_class(gtk_widget_get_style_context(sl->side_scroll), "od-scroll");
  sl->side_area = gtk_drawing_area_new();
  gtk_widget_set_can_focus(sl->side_area, TRUE);
  gtk_widget_add_events(sl->side_area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
                                           GDK_LEAVE_NOTIFY_MASK);
  g_signal_connect(sl->side_area, "draw", G_CALLBACK(side_draw), sl);
  g_signal_connect(sl->side_area, "button-press-event", G_CALLBACK(side_press), sl);
  g_signal_connect(sl->side_area, "motion-notify-event", G_CALLBACK(side_motion), sl);
  g_signal_connect(sl->side_area, "button-release-event", G_CALLBACK(side_release), sl);
  g_signal_connect(sl->side_area, "leave-notify-event", G_CALLBACK(side_leave), sl);
  gtk_container_add(GTK_CONTAINER(sl->side_scroll), sl->side_area);
  g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sl->side_scroll)), "value-changed",
                   G_CALLBACK(side_scrolled), sl);
  gtk_container_add(GTK_CONTAINER(sl->side_rev), od_fog_wrap(sl->side_scroll, 0x0c0c0c, OD_FOG_TOP | OD_FOG_BOTTOM));
  gtk_box_pack_start(GTK_BOX(sl->root), sl->side_rev, FALSE, FALSE, 0);
  side_resize(sl);

  GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  sl->overlay = gtk_overlay_new();
  sl->canvas = gtk_drawing_area_new();
  gtk_style_context_add_class(gtk_widget_get_style_context(sl->canvas), "sl-canvas");
  gtk_widget_set_can_focus(sl->canvas, TRUE);
  gtk_widget_add_events(sl->canvas, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
                                        GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_KEY_PRESS_MASK);
  g_signal_connect(sl->canvas, "draw", G_CALLBACK(canvas_draw), sl);
  g_signal_connect(sl->canvas, "button-press-event", G_CALLBACK(canvas_press), sl);
  g_signal_connect(sl->canvas, "motion-notify-event", G_CALLBACK(canvas_motion), sl);
  g_signal_connect(sl->canvas, "button-release-event", G_CALLBACK(canvas_release), sl);
  g_signal_connect(sl->canvas, "scroll-event", G_CALLBACK(canvas_scroll), sl);
  g_signal_connect(sl->canvas, "size-allocate", G_CALLBACK(canvas_size), sl);
  gtk_container_add(GTK_CONTAINER(sl->overlay), sl->canvas);
  gtk_box_pack_start(GTK_BOX(col), sl->overlay, TRUE, TRUE, 0);

  sl->notes_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(sl->notes_box), "sl-notes");
  GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_margin_start(head, 8);
  gtk_widget_set_margin_top(head, 2);
  gtk_widget_set_margin_bottom(head, 2);
  sl->notes_btn = od_button_new_with_label("chevron-up", _("Заметки докладчика"));
  g_signal_connect(sl->notes_btn, "clicked", G_CALLBACK(notes_toggle), sl);
  gtk_box_pack_start(GTK_BOX(head), sl->notes_btn, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(sl->notes_box), head, FALSE, FALSE, 0);
  sl->notes_rev = gtk_revealer_new();
  gtk_revealer_set_transition_duration(GTK_REVEALER(sl->notes_rev), 140);
  GtkWidget *ns = gtk_scrolled_window_new(NULL, NULL);
  gtk_style_context_add_class(gtk_widget_get_style_context(ns), "od-scroll");
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(ns), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request(ns, -1, 92);
  sl->notes_view = gtk_text_view_new();
  sl->notes_open = -1;
  GtkTextView *nv = GTK_TEXT_VIEW(sl->notes_view);
  gtk_text_view_set_wrap_mode(nv, GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin(nv, 16);
  gtk_text_view_set_right_margin(nv, 16);
  gtk_text_view_set_top_margin(nv, 4);
  gtk_text_view_set_bottom_margin(nv, 12);
  gtk_text_view_set_pixels_below_lines(nv, 2);
  gtk_text_view_set_accepts_tab(nv, FALSE);
  g_signal_connect(gtk_text_view_get_buffer(nv), "changed", G_CALLBACK(notes_changed), sl);
  g_signal_connect(nv, "focus-in-event", G_CALLBACK(notes_focus), sl);
  g_signal_connect(nv, "focus-out-event", G_CALLBACK(notes_focus), sl);
  g_signal_connect_after(nv, "draw", G_CALLBACK(notes_hint), sl);
  sl_spell_attach(sl, sl->notes_view);
  sl_ai_hook_notes(sl);
  gtk_container_add(GTK_CONTAINER(ns), sl->notes_view);
  gtk_container_add(GTK_CONTAINER(sl->notes_rev), ns);
  gtk_box_pack_start(GTK_BOX(sl->notes_box), sl->notes_rev, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(col), sl->notes_box, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(sl->root), col, TRUE, TRUE, 0);
  gtk_widget_show_all(sl->root);
  gtk_widget_set_no_show_all(sl->notes_box, TRUE);
  update_notes(sl);
  sl_update_status(sl);
}

void sl_view_free(Sl *sl) {
  sl_pic_cut_stop(sl);
  if (sl->rerender_id) g_source_remove(sl->rerender_id);
  if (sl->prerender_id) g_source_remove(sl->prerender_id);
  if (sl->thumb_idle) g_source_remove(sl->thumb_idle);
  sl_inplace_stop(sl);
  g_idle_remove_by_data(sl);
  g_free(sl->inplace);
  sl_presenter_end(sl);
  g_clear_pointer(&sl->show, sl_show_free);
  g_hash_table_unref(sl->main_cache);
  g_hash_table_unref(sl->thumbs);
}

void sl_view_flush(Sl *sl) {
  g_hash_table_remove_all(sl->main_cache);
  gtk_widget_queue_draw(sl->canvas);
}

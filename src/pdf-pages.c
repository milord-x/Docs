#include "mode.h"
#include "pixel/figure.h"
#include "pdf-pages.h"
#include "crypt/crypt.h"
#include "i18n.h"
#include "pdf-merge.h"
#include "pdf-out.h"
#include "pdf-sign.h"
#include "settings.h"
#include "theme.h"
#include "ui.h"
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>

#define BOX_W 124
#define BOX_H 158
#define CELL_W (BOX_W + 22)
#define CELL_H (BOX_H + 42)
#define EDGE 10
#define KEEP_LOOKS 260

typedef struct {
  PSrc *src;
  char *name, *path, *password;
  char *pdf;
  gboolean picture, temp, temp_pdf;
} File;

typedef struct { int file, page, rot; guint id; } Item;

typedef struct {
  PageView *pv;
  GtkWidget *dialog, *area, *scroll, *tools, *say, *bar, *undo, *redo, *rl, *rr, *del, *take, *split;
  GPtrArray *files;
  GArray *items;
  GPtrArray *past, *future;
  GHashTable *sel;
  GHashTable *looks;
  GHashTable *asked;
  GThreadPool *pool;
  GAsyncQueue *ready;
  guint looks_id;
  gint alive;
  guint next_id;
  int cols, cursor, anchor, hover;
  gboolean pressed, drag;
  double px, py, mx, my;
  int drop;
  guint scroll_id;
  gboolean toggled;
  GMainLoop *loop;
  gint stop, done, all;
  gboolean working;
} Pages;

static void file_free(gpointer p) {
  File *f = p;
  if (f->src && f->path) f->src->free(f->src);
  if (f->temp) g_unlink(f->path);
  if (f->temp_pdf) g_unlink(f->pdf);
  g_free(f->name); g_free(f->path); g_free(f->pdf);
  od_secret_free(f->password);
  g_free(f);
}

typedef struct { const char *path; PSrc *src; char *password; } Try;
static gboolean try_open(const char *password, gpointer data) {
  Try *t = data;
  t->src = psrc_mupdf_open(t->path, password, NULL);
  if (t->src) t->password = od_secret_dup(password);
  return t->src != NULL;
}

static File *file_open(Pages *p, const char *path, GError **error) {
  File *f = g_new0(File, 1);
  char *low = g_ascii_strdown(path, -1);
  f->name = g_path_get_basename(path);
  f->path = g_strdup(path);
  if (g_str_has_suffix(low, ".djvu") || g_str_has_suffix(low, ".djv")) f->src = psrc_djvu_open(path, error);
  else {
    GError *e = NULL;
    f->src = psrc_mupdf_open(path, NULL, &e);
    if (!f->src && g_error_matches(e, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)) {
      Try t = {path};
      od_secret_free(od_ask_password(p->dialog, path, try_open, &t));
      f->src = t.src;
      f->password = t.password;
      if (!f->src) { g_clear_error(&e); g_set_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "%s", _("Отменено")); }
    } else if (!f->src) {
      GdkPixbuf *raw = gdk_pixbuf_new_from_file(path, NULL), *pic = raw ? gdk_pixbuf_apply_embedded_orientation(raw) : NULL;
      char *t = pic ? pdf_temp_path() : NULL;
      if (t) {
        char *png = g_strconcat(t, ".png", NULL);
        if (!g_rename(t, png) && gdk_pixbuf_save(pic, png, "png", NULL, NULL)) f->src = psrc_mupdf_open(png, NULL, NULL);
        g_free(f->path);
        f->path = png;
        f->temp = TRUE;
      }
      g_free(t);
      g_clear_object(&pic);
      g_clear_object(&raw);
    }
    if (e && !f->src && error && !*error) g_propagate_error(error, e); else g_clear_error(&e);
  }
  g_free(low);
  if (!f->src) { file_free(f); return NULL; }
  f->picture = !psrc_is_pdf(f->src) && f->src->scan && f->src->n == 1;
  if (f->src->measure && f->src->measured < f->src->n) f->src->measure(f->src, 0, f->src->n);
  return f;
}

typedef struct { Pages *p; PSrc *src; int file, page; double scale; cairo_surface_t *look; } Look;

static char *look_key(int file, int page) { return g_strdup_printf("%d %d", file, page); }

static gboolean looks_poll(gpointer data) {
  Pages *p = data;
  Look *l;
  while ((l = g_async_queue_try_pop(p->ready))) {
    char *key = look_key(l->file, l->page);
    g_hash_table_remove(p->asked, key);
    if (l->look) g_hash_table_insert(p->looks, key, l->look); else g_free(key);
    gtk_widget_queue_draw(p->area);
    g_free(l);
  }
  if (g_hash_table_size(p->asked)) return G_SOURCE_CONTINUE;
  p->looks_id = 0;
  return G_SOURCE_REMOVE;
}

static void look_work(gpointer data, gpointer user) {
  Look *l = data;
  if (g_atomic_int_get(&l->p->alive)) l->look = l->src->render(l->src, l->page, l->scale);
  g_async_queue_push(l->p->ready, l);
}

static double fit(Pages *p, const Item *it, double *w, double *h) {
  File *f = p->files->pdata[it->file];
  double pw = MAX(1, f->src->w[it->page]), ph = MAX(1, f->src->h[it->page]);
  double k = it->rot % 180 ? MIN(BOX_W / ph, BOX_H / pw) : MIN(BOX_W / pw, BOX_H / ph);
  *w = pw * k;
  *h = ph * k;
  return k;
}

static cairo_surface_t *look_of(Pages *p, const Item *it, double k) {
  char *key = look_key(it->file, it->page);
  cairo_surface_t *s = g_hash_table_lookup(p->looks, key);
  if (!s && !g_hash_table_contains(p->asked, key)) {
    Look *l = g_new0(Look, 1);
    *l = (Look){p, ((File *)p->files->pdata[it->file])->src, it->file, it->page, k * gtk_widget_get_scale_factor(p->area)};
    g_hash_table_add(p->asked, g_strdup(key));
    g_thread_pool_push(p->pool, l, NULL);
    if (!p->looks_id) p->looks_id = g_timeout_add(30, looks_poll, p);
  }
  g_free(key);
  return s;
}

#define ITEM(p, i) (&g_array_index((p)->items, Item, i))

static gboolean chosen(Pages *p, int i) { return g_hash_table_contains(p->sel, GUINT_TO_POINTER(ITEM(p, i)->id)); }
static void choose(Pages *p, int i, gboolean on) {
  if (on) g_hash_table_add(p->sel, GUINT_TO_POINTER(ITEM(p, i)->id)); else g_hash_table_remove(p->sel, GUINT_TO_POINTER(ITEM(p, i)->id));
}

static void refresh(Pages *p) {
  int n = p->items->len, s = g_hash_table_size(p->sel);
  char *all = g_strdup_printf(od_plural(n, "%d страница", "%d страницы", "%d страниц", "%d page", "%d pages"), n);
  char *some = s ? g_strdup_printf(_("%s, выбрано %d"), all, s) : NULL;
  if (!p->working) gtk_label_set_text(GTK_LABEL(p->say), some ? some : all);
  g_free(all);
  g_free(some);
  gtk_widget_set_sensitive(p->undo, p->past->len > 0);
  gtk_widget_set_sensitive(p->redo, p->future->len > 0);
  gtk_widget_set_sensitive(p->rl, s > 0);
  gtk_widget_set_sensitive(p->rr, s > 0);
  gtk_widget_set_sensitive(p->del, s > 0 && s < n);
  gtk_widget_set_sensitive(p->take, s > 0);
  gtk_widget_set_sensitive(p->split, n > 1);
  GtkWidget *ok = pdf_dialog_button(p->dialog, 0);
  if (ok) gtk_widget_set_sensitive(ok, p->past->len > 0);
  int rows = (n + MAX(1, p->cols) - 1) / MAX(1, p->cols);
  gtk_widget_set_size_request(p->area, -1, rows * CELL_H + 2 * EDGE);
  gtk_widget_queue_draw(p->area);
}

static void remember(Pages *p) {
  g_ptr_array_add(p->past, g_array_copy(p->items));
  if (p->past->len > 60) g_ptr_array_remove_index(p->past, 0);
  g_ptr_array_set_size(p->future, 0);
}

static void step(Pages *p, GPtrArray *from, GPtrArray *to) {
  if (!from->len) return;
  g_ptr_array_add(to, p->items);
  p->items = g_ptr_array_steal_index(from, from->len - 1);
  GHashTable *live = g_hash_table_new(NULL, NULL);
  for (guint i = 0; i < p->items->len; i++) if (chosen(p, i)) g_hash_table_add(live, GUINT_TO_POINTER(ITEM(p, i)->id));
  g_hash_table_unref(p->sel);
  p->sel = live;
  p->cursor = MIN(p->cursor, (int)p->items->len - 1);
  refresh(p);
}
static void undo(GtkWidget *b, Pages *p) { step(p, p->past, p->future); }
static void redo(GtkWidget *b, Pages *p) { step(p, p->future, p->past); }

static void turn(Pages *p, int by) {
  if (!g_hash_table_size(p->sel)) return;
  remember(p);
  for (guint i = 0; i < p->items->len; i++) if (chosen(p, i)) ITEM(p, i)->rot = (ITEM(p, i)->rot + by + 360) % 360;
  refresh(p);
}
static void turn_left(GtkWidget *b, Pages *p) { turn(p, -90); }
static void turn_right(GtkWidget *b, Pages *p) { turn(p, 90); }

static void drop_chosen(GtkWidget *b, Pages *p) {
  int s = g_hash_table_size(p->sel);
  if (!s || s >= (int)p->items->len) return;
  remember(p);
  int first = -1;
  for (int i = p->items->len - 1; i >= 0; i--) if (chosen(p, i)) { g_array_remove_index(p->items, i); first = i; }
  g_hash_table_remove_all(p->sel);
  p->cursor = MIN(first, (int)p->items->len - 1);
  choose(p, p->cursor, TRUE);
  refresh(p);
}

static void move_chosen(Pages *p, int at) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(Item));
  int before = 0;
  for (int i = 0; i < (int)p->items->len; i++) {
    if (chosen(p, i)) { g_array_append_val(a, *ITEM(p, i)); before += i < at; }
  }
  int to = at - before, k = 0;
  GArray *b = g_array_new(FALSE, FALSE, sizeof(Item));
  for (int i = 0; i < (int)p->items->len; i++) if (!chosen(p, i)) { if (k++ == to) g_array_append_vals(b, a->data, a->len); g_array_append_val(b, *ITEM(p, i)); }
  if (k <= to) g_array_append_vals(b, a->data, a->len);
  gboolean same = TRUE;
  for (guint i = 0; i < b->len; i++) same &= g_array_index(b, Item, i).id == ITEM(p, i)->id;
  g_array_unref(a);
  if (same) { g_array_unref(b); gtk_widget_queue_draw(p->area); return; }
  remember(p);
  g_array_unref(p->items);
  p->items = b;
  p->cursor = to;
  refresh(p);
}

static void cell(Pages *p, int i, double *x, double *y) {
  int W = gtk_widget_get_allocated_width(p->area);
  double left = (W - p->cols * CELL_W) / 2.0;
  *x = left + i % p->cols * CELL_W;
  *y = EDGE + i / p->cols * CELL_H;
}

static int item_at(Pages *p, double mx, double my) {
  double x, y;
  if (!p->items->len) return -1;
  cell(p, 0, &x, &y);
  int c = floor((mx - x) / CELL_W), r = floor((my - y) / CELL_H), i = r * p->cols + c;
  return c >= 0 && c < p->cols && r >= 0 && i < (int)p->items->len ? i : -1;
}

static int place_at(Pages *p, double mx, double my) {
  double x, y;
  cell(p, 0, &x, &y);
  int c = CLAMP((int)floor((mx - x) / CELL_W + .5), 0, p->cols), r = MAX(0, (int)floor((my - y) / CELL_H));
  return CLAMP(r * p->cols + c, 0, (int)p->items->len);
}

static void draw_page(Pages *p, cairo_t *cr, const Item *it, double cx, double cy) {
  double w, h, k = fit(p, it, &w, &h);
  cairo_surface_t *s = look_of(p, it, k);
  cairo_save(cr);
  cairo_translate(cr, cx, cy);
  cairo_rotate(cr, it->rot * G_PI / 180);
  cairo_rectangle(cr, -w / 2, -h / 2, w, h);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);
  if (s) {
    cairo_save(cr);
    cairo_clip_preserve(cr);
    cairo_translate(cr, -w / 2, -h / 2);
    cairo_scale(cr, w / cairo_image_surface_get_width(s), h / cairo_image_surface_get_height(s));
    cairo_set_source_surface(cr, s, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
  }
  if (od_theme_light()) { cairo_set_source_rgba(cr, 0, 0, 0, .18); cairo_set_line_width(cr, 1); cairo_stroke(cr); } else cairo_new_path(cr);
  cairo_restore(cr);
}

static void badge(GtkWidget *w, cairo_t *cr, double cx, double cy, const char *text) {
  PangoLayout *l = gtk_widget_create_pango_layout(w, text);
  int tw, th;
  pango_layout_get_pixel_size(l, &tw, &th);
  double r = MAX(tw, th) / 2.0 + 5;
  cairo_arc(cr, cx, cy, r, 0, 2 * G_PI);
  cairo_set_source_rgb(cr, 0, .478, 1);
  cairo_fill(cr);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_move_to(cr, cx - tw / 2.0, cy - th / 2.0);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
}

static gboolean area_draw(GtkWidget *w, cairo_t *cr, Pages *p) {
  GdkRectangle clip;
  if (!gdk_cairo_get_clip_rectangle(cr, &clip)) return TRUE;
  od_clip_inside(cr, w, p->scroll);
  if (g_hash_table_size(p->looks) > KEEP_LOOKS) g_hash_table_remove_all(p->looks);
  for (int i = 0; i < (int)p->items->len; i++) {
    double x, y;
    cell(p, i, &x, &y);
    if (y + CELL_H < clip.y || y > clip.y + clip.height) continue;
    Item *it = ITEM(p, i);
    gboolean on = chosen(p, i);
    double cx = x + CELL_W / 2.0, cy = y + 8 + BOX_H / 2.0;
    if (on || i == p->hover) {
      cairo_rectangle(cr, x + 3, y, CELL_W - 6, CELL_H - 6);
      if (on) cairo_set_source_rgba(cr, 0, .478, 1, .26); else od_src(cr, 1, .07);
      cairo_fill(cr);
    }
    if (p->drag && on) cairo_push_group(cr);
    draw_page(p, cr, it, cx, cy);
    if (p->drag && on) { cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, .35); }
    if (i == p->cursor && gtk_widget_has_focus(w)) {
      cairo_rectangle(cr, x + 4, y + 1, CELL_W - 8, CELL_H - 8);
      cairo_set_source_rgb(cr, 0, .478, 1);
      cairo_set_line_width(cr, 2);
      cairo_stroke(cr);
    }
    File *f = p->files->pdata[it->file];
    char *num = g_strdup_printf("%d", i + 1), *t = it->file ? g_strdup_printf("%s · %s", num, f->name) : g_strdup(num);
    PangoLayout *l = gtk_widget_create_pango_layout(w, t);
    int tw, th;
    pango_layout_set_width(l, (CELL_W - 14) * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_MIDDLE);
    pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
    pango_layout_get_pixel_size(l, &tw, &th);
    od_src(cr, on ? 1 : .62, 1);
    cairo_move_to(cr, x + 7, y + 8 + BOX_H + 5);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
    g_free(num);
    g_free(t);
  }
  if (p->drop >= 0) {
    double x, y;
    int at = p->drop, end = at && (at == (int)p->items->len || (at % p->cols == 0 && p->my < EDGE + at / p->cols * CELL_H));
    cell(p, at - (end ? 1 : 0), &x, &y);
    if (end) x += CELL_W;
    cairo_set_source_rgb(cr, 0, .478, 1);
    cairo_rectangle(cr, x - 1.5, y + 4, 3, CELL_H - 14);
    cairo_fill(cr);
  }
  if (p->drag) {
    int n = g_hash_table_size(p->sel), shown = 0;
    for (int i = 0; i < (int)p->items->len && shown < 3; i++) if (chosen(p, i)) {
      cairo_push_group(cr);
      draw_page(p, cr, ITEM(p, i), p->mx + 12 + shown * 7, p->my + 18 + shown * 7);
      cairo_pop_group_to_source(cr);
      cairo_paint_with_alpha(cr, .82);
      shown++;
    }
    if (n > 1) { char *t = g_strdup_printf("%d", n); badge(w, cr, p->mx + 12, p->my + 18, t); g_free(t); }
  }
  return TRUE;
}

static void area_size(GtkWidget *w, GdkRectangle *a, Pages *p) {
  int cols = MAX(1, a->width / CELL_W);
  if (cols == p->cols) return;
  p->cols = cols;
  int rows = (p->items->len + cols - 1) / cols;
  g_object_set(w, "height-request", rows * CELL_H + 2 * EDGE, NULL);
  g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, od_resize_once, g_object_ref(w), g_object_unref);
}

static void show_cursor(Pages *p) {
  GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p->scroll));
  double x, y;
  cell(p, MAX(0, p->cursor), &x, &y);
  gtk_adjustment_clamp_page(a, y - EDGE, y + CELL_H);
}

static void range(Pages *p, int a, int b) {
  g_hash_table_remove_all(p->sel);
  for (int i = MIN(a, b); i <= MAX(a, b); i++) choose(p, i, TRUE);
}

static gboolean drag_scroll(gpointer data) {
  Pages *p = data;
  GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p->scroll));
  double v = gtk_adjustment_get_value(a), h = gtk_adjustment_get_page_size(a), at = p->my - v, by = at < 44 ? at - 44 : at > h - 44 ? at - h + 44 : 0;
  if (by) {
    by = CLAMP(by, -60, 60) * .4;
    gtk_adjustment_set_value(a, v + by);
    p->my += gtk_adjustment_get_value(a) - v;
    p->drop = place_at(p, p->mx, p->my);
    gtk_widget_queue_draw(p->area);
  }
  return G_SOURCE_CONTINUE;
}

static void drag_end(Pages *p) {
  p->pressed = p->drag = FALSE;
  p->drop = -1;
  if (p->scroll_id) g_source_remove(p->scroll_id);
  p->scroll_id = 0;
  gtk_widget_queue_draw(p->area);
}

static gboolean area_press(GtkWidget *w, GdkEventButton *e, Pages *p) {
  if (e->button != 1 || e->type != GDK_BUTTON_PRESS || p->working) return FALSE;
  gtk_widget_grab_focus(w);
  int i = item_at(p, e->x, e->y);
  p->toggled = FALSE;
  if (i < 0) { if (!(e->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK))) g_hash_table_remove_all(p->sel); refresh(p); return TRUE; }
  if (e->state & GDK_SHIFT_MASK) range(p, MAX(0, p->anchor), i);
  else {
    if (e->state & GDK_CONTROL_MASK) { choose(p, i, !chosen(p, i)); p->toggled = TRUE; }
    else if (!chosen(p, i)) range(p, i, i);
    p->anchor = i;
  }
  p->cursor = i;
  p->pressed = chosen(p, i);
  p->px = e->x;
  p->py = e->y;
  refresh(p);
  return TRUE;
}

static gboolean area_motion(GtkWidget *w, GdkEventMotion *e, Pages *p) {
  p->mx = e->x;
  p->my = e->y;
  if (p->pressed && !p->drag && hypot(e->x - p->px, e->y - p->py) > 6 && g_hash_table_size(p->sel) < p->items->len) {
    p->drag = TRUE;
    p->scroll_id = g_timeout_add(16, drag_scroll, p);
  }
  if (p->drag) { p->drop = place_at(p, e->x, e->y); p->hover = -1; gtk_widget_queue_draw(w); return TRUE; }
  int h = item_at(p, e->x, e->y);
  if (h != p->hover) { p->hover = h; gtk_widget_queue_draw(w); }
  return TRUE;
}

static gboolean area_leave(GtkWidget *w, GdkEventCrossing *e, Pages *p) { if (p->hover >= 0) { p->hover = -1; gtk_widget_queue_draw(w); } return FALSE; }

static gboolean area_release(GtkWidget *w, GdkEventButton *e, Pages *p) {
  if (e->button != 1) return FALSE;
  int at = p->drop;
  gboolean moved = p->drag, click = p->pressed && !p->drag;
  drag_end(p);
  if (moved && at >= 0) move_chosen(p, at);
  else if (click && !p->toggled && !(e->state & GDK_SHIFT_MASK)) { range(p, p->cursor, p->cursor); refresh(p); }
  return TRUE;
}

static gboolean area_key(GtkWidget *w, GdkEventKey *e, Pages *p) {
  guint k = gdk_keyval_to_lower(e->keyval), mods = e->state & gtk_accelerator_get_default_mod_mask();
  int n = p->items->len, to = p->cursor;
  if (p->working || !n) return FALSE;
  if (p->drag && k == GDK_KEY_Escape) { drag_end(p); return TRUE; }
  if (mods == GDK_CONTROL_MASK && k == GDK_KEY_a) { range(p, 0, n - 1); refresh(p); return TRUE; }
  if (mods == GDK_CONTROL_MASK && k == GDK_KEY_z) { undo(NULL, p); return TRUE; }
  if ((mods == GDK_CONTROL_MASK && k == GDK_KEY_y) || (mods == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && k == GDK_KEY_z)) { redo(NULL, p); return TRUE; }
  if (k == GDK_KEY_Delete || k == GDK_KEY_BackSpace) { drop_chosen(NULL, p); return TRUE; }
  if (k == GDK_KEY_space && p->cursor >= 0) { choose(p, p->cursor, !chosen(p, p->cursor)); p->anchor = p->cursor; refresh(p); return TRUE; }
  if (k == GDK_KEY_Left) to--;
  else if (k == GDK_KEY_Right) to++;
  else if (k == GDK_KEY_Up) to -= p->cols;
  else if (k == GDK_KEY_Down) to += p->cols;
  else if (k == GDK_KEY_Home) to = 0;
  else if (k == GDK_KEY_End) to = n - 1;
  else return FALSE;
  if (to < 0 || to >= n) return TRUE;
  if (mods == GDK_CONTROL_MASK) {
    if (!g_hash_table_size(p->sel)) choose(p, p->cursor, TRUE);
    int first = -1, last = -1;
    for (int i = 0; i < n; i++) if (chosen(p, i)) { if (first < 0) first = i; last = i; }
    int by = to - p->cursor, at = by < 0 ? first + by : last + 1 + by;
    if (at >= 0 && at <= n) { move_chosen(p, at); for (int i = 0; i < n; i++) if (chosen(p, i)) { p->cursor = p->anchor = i; break; } }
  } else {
    p->cursor = to;
    if (mods == GDK_SHIFT_MASK) range(p, MAX(0, p->anchor), to); else { range(p, to, to); p->anchor = to; }
    refresh(p);
  }
  show_cursor(p);
  return TRUE;
}

static gboolean tick(gpointer data, int done, int all) {
  Pages *p = data;
  g_atomic_int_set(&p->done, done);
  g_atomic_int_set(&p->all, all);
  return !g_atomic_int_get(&p->stop);
}

static void fit_paper(fz_context *ctx, pdf_document *doc) {
  for (int i = 0; i < pdf_count_pages(ctx, doc); i++) {
    pdf_obj *page = pdf_lookup_page_obj(ctx, doc, i), *c = pdf_dict_get(ctx, page, PDF_NAME(Contents));
    fz_rect r = pdf_dict_get_inheritable_rect(ctx, page, PDF_NAME(MediaBox));
    double w = r.x1 - r.x0, h = r.y1 - r.y0, k = MIN(595 / MAX(1, MIN(w, h)), 842 / MAX(1, MAX(w, h)));
    if (k >= 1 || MAX(w, h) <= 1200) continue;
    fz_buffer *b = NULL;
    pdf_obj *a = NULL;
    fz_var(b); fz_var(a);
    fz_try(ctx) {
      b = fz_new_buffer(ctx, 64);
      fz_append_printf(ctx, b, "q %g 0 0 %g %g %g cm\n", k, k, -r.x0 * k, -r.y0 * k);
      a = pdf_new_array(ctx, doc, 3);
      pdf_array_push_drop(ctx, a, pdf_add_stream(ctx, doc, b, NULL, 0));
      if (pdf_is_array(ctx, c)) for (int j = 0; j < pdf_array_len(ctx, c); j++) pdf_array_push(ctx, a, pdf_array_get(ctx, c, j));
      else if (c) pdf_array_push(ctx, a, c);
      fz_clear_buffer(ctx, b);
      fz_append_string(ctx, b, "\nQ");
      pdf_array_push_drop(ctx, a, pdf_add_stream(ctx, doc, b, NULL, 0));
      pdf_dict_put(ctx, page, PDF_NAME(Contents), a);
      pdf_dict_del(ctx, page, PDF_NAME(CropBox));
      pdf_dict_put_rect(ctx, page, PDF_NAME(MediaBox), fz_make_rect(0, 0, w * k, h * k));
    }
    fz_always(ctx) { fz_drop_buffer(ctx, b); pdf_drop_obj(ctx, a); }
    fz_catch(ctx) fz_rethrow(ctx);
  }
}

static gboolean prepare(Pages *p, GArray *items, gboolean live, GError **error) {
  for (guint i = 0; i < items->len; i++) {
    Item *it = &g_array_index(items, Item, i);
    File *f = p->files->pdata[it->file];
    if (f->pdf || (!it->file && !live)) continue;
    if (it->file && psrc_is_pdf(f->src)) { f->pdf = g_strdup(f->path); continue; }
    f->pdf = pdf_temp_of(f->src, NULL, 0, tick, p, error);
    if (!f->pdf) return FALSE;
    f->temp_pdf = TRUE;
  }
  return TRUE;
}

static void arrange(Pages *p, fz_context *ctx, pdf_document *doc, GArray *items) {
  int n = items->len, *order = g_new0(int, n + 1);
  pdf_document *from = NULL;
  fz_stream *st = NULL;
  int *pages = NULL;
  fz_var(from); fz_var(st); fz_var(pages);
  fz_try(ctx) {
    for (int i = 0; i < n; i++) if (!g_array_index(items, Item, i).file) order[i] = g_array_index(items, Item, i).page;
    for (guint f = 1; f < p->files->len; f++) {
      File *file = p->files->pdata[f];
      int all = file->src->n, used = 0, base = pdf_count_pages(ctx, doc);
      int *place = g_new(int, all);
      pages = g_new(int, all);
      for (int i = 0; i < all; i++) place[i] = -1;
      for (int i = 0; i < n; i++) { Item *it = &g_array_index(items, Item, i); if (it->file == (int)f) place[it->page] = 0; }
      for (int i = 0; i < all; i++) if (place[i] == 0) { place[i] = base + used; pages[used++] = i; }
      for (int i = 0; i < n; i++) { Item *it = &g_array_index(items, Item, i); if (it->file == (int)f) order[i] = place[it->page]; }
      g_free(place);
      if (used) {
        st = fz_open_file(ctx, file->pdf);
        from = pdf_open_document_with_stream(ctx, st);
        if (pdf_needs_password(ctx, from) && !pdf_authenticate_password(ctx, from, file->password ? file->password : "")) fz_throw(ctx, FZ_ERROR_ARGUMENT, "password");
        if (pages[used - 1] >= pdf_count_pages(ctx, from)) fz_throw(ctx, FZ_ERROR_FORMAT, "the file has changed");
        if (file->picture) fit_paper(ctx, from);
        pdf_import_pages(ctx, doc, from, pages, used);
        if (used == all) {
          char *dot = strrchr(file->name, '.'), *title = dot && dot != file->name ? g_strndup(file->name, dot - file->name) : g_strdup(file->name);
          fz_try(ctx) pdf_import_outline(ctx, doc, from, title, base);
          fz_always(ctx) g_free(title);
          fz_catch(ctx) fz_rethrow(ctx);
        }
        pdf_drop_document(ctx, from);
        from = NULL;
        fz_drop_stream(ctx, st);
        st = NULL;
      }
      g_clear_pointer(&pages, g_free);
    }
    gboolean same = n == pdf_count_pages(ctx, doc);
    for (int i = 0; i < n; i++) same &= order[i] == i;
    if (!same) pdf_order_pages(ctx, doc, order, n);
    for (int i = 0; i < n; i++) {
      int r = g_array_index(items, Item, i).rot;
      if (!r) continue;
      pdf_obj *o = pdf_lookup_page_obj(ctx, doc, i);
      pdf_dict_put_int(ctx, o, PDF_NAME(Rotate), ((pdf_to_int(ctx, pdf_dict_get_inheritable(ctx, o, PDF_NAME(Rotate))) + r) % 360 + 360) % 360);
    }
  }
  fz_always(ctx) {
    g_free(order);
    g_free(pages);
    pdf_drop_document(ctx, from);
    fz_drop_stream(ctx, st);
  }
  fz_catch(ctx) fz_rethrow(ctx);
}

static gboolean write_items(Pages *p, GArray *items, const char *path, GError **error) {
  File *f = p->files->pdata[0];
  if (!f->pdf) {
    f->pdf = pdf_temp_of(f->src, NULL, 0, tick, p, error);
    if (!f->pdf) return FALSE;
    f->temp_pdf = TRUE;
  }
  if (!prepare(p, items, TRUE, error)) return FALSE;
  PdfCopy *c = pdfcopy_open(f->pdf, mu_impl(f->src)->password, error);
  if (!c) return FALSE;
  char *msg = NULL;
  fz_try(c->ctx) {
    arrange(p, c->ctx, c->doc, items);
    pdf_prune(c->ctx, c->doc);
  }
  fz_catch(c->ctx) msg = g_strdup(fz_caught_message(c->ctx));
  gboolean ok = !msg && pdfcopy_save(c, path, error);
  if (msg) g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", msg);
  g_free(msg);
  pdfcopy_free(c);
  return ok;
}

typedef struct { Pages *p; gboolean (*run)(Pages *p, gpointer data, GError **error); gpointer data; gboolean ok; GError *error; } Work;

static gboolean work_end(gpointer loop) { g_main_loop_quit(loop); return G_SOURCE_REMOVE; }
static gpointer work_thread(gpointer data) {
  Work *w = data;
  w->ok = w->run(w->p, w->data, &w->error);
  g_idle_add(work_end, w->p->loop);
  return NULL;
}
static gboolean work_say(gpointer data) {
  Pages *p = data;
  int all = g_atomic_int_get(&p->all), done = g_atomic_int_get(&p->done);
  char *t = all > 1 ? g_strdup_printf(_("Готовлю… %d из %d"), MIN(done + 1, all), all) : g_strdup(_("Готовлю…"));
  gtk_label_set_text(GTK_LABEL(p->say), t);
  g_free(t);
  return G_SOURCE_CONTINUE;
}
static gboolean work_key(GtkWidget *d, GdkEventKey *e, Pages *p) {
  if (!p->working) return FALSE;
  if (e->keyval == GDK_KEY_Escape) g_atomic_int_set(&p->stop, 1);
  return TRUE;
}
static void work_stop(GtkWidget *b, Pages *p) { if (p->working) g_atomic_int_set(&p->stop, 1); }
static gboolean work_close(GtkWidget *d, GdkEvent *e, Pages *p) { if (p->working) g_atomic_int_set(&p->stop, 1); return p->working; }

static gboolean work(Pages *p, gboolean (*run)(Pages *, gpointer, GError **), gpointer data) {
  Work w = {p, run, data};
  p->working = TRUE;
  p->stop = p->done = p->all = 0;
  p->loop = g_main_loop_new(NULL, FALSE);
  gtk_widget_set_sensitive(p->tools, FALSE);
  gtk_widget_set_sensitive(p->area, FALSE);
  gtk_widget_set_sensitive(pdf_dialog_button(p->dialog, 0), FALSE);
  guint id = g_timeout_add(150, work_say, p);
  GThread *t = g_thread_new("od-pages", work_thread, &w);
  g_main_loop_run(p->loop);
  g_thread_join(t);
  g_source_remove(id);
  g_main_loop_unref(p->loop);
  p->working = FALSE;
  gtk_widget_set_sensitive(p->tools, TRUE);
  gtk_widget_set_sensitive(p->area, TRUE);
  refresh(p);
  if (!w.ok && !g_error_matches(w.error, G_IO_ERROR, G_IO_ERROR_CANCELLED) && !g_atomic_int_get(&p->stop)) {
    const char *ok[] = {_("Понятно")};
    od_confirm(p->dialog, _("Не получилось"), w.error ? w.error->message : "", ok, 1);
  }
  g_clear_error(&w.error);
  return w.ok;
}

static char *base_name(Pages *p) {
  char *b = g_path_get_basename(pv_doc(p->pv)->path), *dot = strrchr(b, '.');
  if (dot && dot != b) *dot = 0;
  return b;
}

typedef struct { GArray *items; const char *path; } One;
static gboolean run_one(Pages *p, gpointer data, GError **error) { return write_items(p, ((One *)data)->items, ((One *)data)->path, error); }

static gboolean is_input(Pages *p, const char *path) {
  GStatBuf a, b;
  if (g_stat(path, &a)) return FALSE;
  if (!g_stat(pv_doc(p->pv)->path, &b) && a.st_ino == b.st_ino && a.st_dev == b.st_dev) return TRUE;
  for (guint i = 1; i < p->files->len; i++) if (!g_stat(((File *)p->files->pdata[i])->path, &b) && a.st_ino == b.st_ino && a.st_dev == b.st_dev) return TRUE;
  return FALSE;
}

static void take_out(GtkWidget *b, Pages *p) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(Item));
  for (guint i = 0; i < p->items->len; i++) if (chosen(p, i)) g_array_append_val(a, *ITEM(p, i));
  if (a->len) {
    char *base = base_name(p), *name = g_strdup_printf(_("%s (страницы)"), base), *path = pv_ask_new_file(p->pv, p->dialog, _("Сохранить выбранные страницы"), name);
    if (path && is_input(p, path)) {
      const char *ok[] = {_("Понятно")};
      od_confirm(p->dialog, _("Этот файл сейчас открыт"), _("Выберите другое имя: страницы берутся из него."), ok, 1);
    } else if (path) {
      One one = {a, path};
      if (work(p, run_one, &one)) {
        char *n = g_path_get_basename(path), *t = g_strdup_printf(_("Сохранено: %s"), n);
        gtk_label_set_text(GTK_LABEL(p->say), t);
        g_free(n);
        g_free(t);
      }
    }
    g_free(base); g_free(name); g_free(path);
  }
  g_array_unref(a);
}

static gboolean add_path(Pages *p, const char *path, int *at) {
  GError *e = NULL;
  File *f = file_open(p, path, &e);
  if (!f) {
    if (!g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
      const char *ok[] = {_("Понятно")};
      char *n = g_path_get_basename(path), *t = g_strdup_printf(_("Не удалось открыть «%s»"), n);
      od_confirm(p->dialog, t, e ? e->message : "", ok, 1);
      g_free(n);
      g_free(t);
    }
    g_clear_error(&e);
    return FALSE;
  }
  g_ptr_array_add(p->files, f);
  for (int i = 0; i < f->src->n; i++) {
    Item it = {(int)p->files->len - 1, i, 0, ++p->next_id};
    g_array_insert_val(p->items, *at, it);
    choose(p, *at, TRUE);
    (*at)++;
  }
  return TRUE;
}

static int by_name(gconstpointer a, gconstpointer b) {
  char *x = g_utf8_collate_key_for_filename(*(char **)a, -1), *y = g_utf8_collate_key_for_filename(*(char **)b, -1);
  int r = strcmp(x, y);
  g_free(x);
  g_free(y);
  return r;
}

static void add_paths(Pages *p, GPtrArray *paths, int at) {
  GArray *old = g_array_copy(p->items);
  gboolean any = FALSE;
  g_ptr_array_sort(paths, by_name);
  g_hash_table_remove_all(p->sel);
  p->cursor = p->anchor = at;
  for (guint i = 0; i < paths->len; i++) any |= add_path(p, paths->pdata[i], &at);
  if (any) { g_ptr_array_add(p->past, old); g_ptr_array_set_size(p->future, 0); } else g_array_unref(old);
  p->cursor = p->anchor = MIN(p->cursor, (int)p->items->len - 1);
  refresh(p);
  show_cursor(p);
}

static void add_files(GtkWidget *b, Pages *p) {
  GtkFileChooserNative *c = gtk_file_chooser_native_new(_("Добавить страницы из файлов"), GTK_WINDOW(p->dialog), GTK_FILE_CHOOSER_ACTION_OPEN, _("Добавить"), _("Отмена"));
  GtkFileFilter *f = gtk_file_filter_new(), *any = gtk_file_filter_new();
  gtk_file_filter_set_name(f, _("PDF и картинки"));
  gtk_file_filter_add_mime_type(f, "application/pdf");
  gtk_file_filter_add_pattern(f, "*.pdf");
  gtk_file_filter_add_pixbuf_formats(f);
  gtk_file_filter_add_mime_type(f, "image/*");
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(c), f);
  gtk_file_filter_set_name(any, _("Все файлы"));
  gtk_file_filter_add_pattern(any, "*");
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(c), any);
  gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(c), TRUE);
  char *dir = g_path_get_dirname(pv_doc(p->pv)->path);
  gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(c), dir);
  g_free(dir);
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(c)) == GTK_RESPONSE_ACCEPT) {
    GSList *l = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(c));
    GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
    for (GSList *i = l; i; i = i->next) g_ptr_array_add(a, i->data);
    g_slist_free(l);
    int at = p->items->len;
    for (int i = p->items->len - 1; i >= 0; i--) if (chosen(p, i)) { at = i + 1; break; }
    add_paths(p, a, at);
    g_ptr_array_unref(a);
  }
  g_object_unref(c);
}

static void add_blank(GtkWidget *b, Pages *p) {
  int at = p->items->len, like = CLAMP(p->cursor, 0, (int)p->items->len - 1);
  for (int i = p->items->len - 1; i >= 0; i--) if (chosen(p, i)) { at = i + 1; like = i; break; }
  Item *it = ITEM(p, like);
  File *of = p->files->pdata[it->file];
  double w = of->src->w[it->page], h = of->src->h[it->page];
  if (it->rot % 180) { double x = w; w = h; h = x; }
  char *tmp = pdf_temp_path(), *path = tmp ? g_strconcat(tmp, ".pdf", NULL) : NULL;
  gboolean made = FALSE;
  if (path && !g_rename(tmp, path)) {
    fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
    pdf_document *doc = NULL;
    pdf_obj *res = NULL, *page = NULL;
    fz_buffer *body = NULL;
    fz_var(doc); fz_var(res); fz_var(page); fz_var(body);
    if (ctx) {
      fz_try(ctx) {
        doc = pdf_create_document(ctx);
        res = pdf_new_dict(ctx, doc, 1);
        body = fz_new_buffer(ctx, 1);
        page = pdf_add_page(ctx, doc, fz_make_rect(0, 0, w, h), 0, res, body);
        pdf_insert_page(ctx, doc, -1, page);
        pdf_save_document(ctx, doc, path, NULL);
        made = TRUE;
      }
      fz_always(ctx) { pdf_drop_obj(ctx, page); pdf_drop_obj(ctx, res); fz_drop_buffer(ctx, body); pdf_drop_document(ctx, doc); }
      fz_catch(ctx) {}
      fz_drop_context(ctx);
    }
  }
  File *f = made ? file_open(p, path, NULL) : NULL;
  if (path) { if (!f) g_unlink(path); }
  if (tmp) g_unlink(tmp);
  g_free(tmp);
  g_free(path);
  if (!f) { od_toast(p->dialog, _("Не получилось")); return; }
  f->temp = TRUE;
  g_free(f->name);
  f->name = g_strdup(_("Пустая страница"));
  remember(p);
  g_ptr_array_add(p->files, f);
  Item n = {(int)p->files->len - 1, 0, 0, ++p->next_id};
  g_array_insert_val(p->items, at, n);
  g_hash_table_remove_all(p->sel);
  choose(p, at, TRUE);
  p->cursor = p->anchor = at;
  refresh(p);
  show_cursor(p);
}

static gboolean dnd_motion(GtkWidget *w, GdkDragContext *c, int x, int y, guint t, Pages *p) { p->my = y; p->drop = place_at(p, x, y); gtk_widget_queue_draw(w); return FALSE; }
static void dnd_leave(GtkWidget *w, GdkDragContext *c, guint t, Pages *p) { p->drop = -1; gtk_widget_queue_draw(w); }
static void dnd_got(GtkWidget *w, GdkDragContext *c, int x, int y, GtkSelectionData *d, guint info, guint t, Pages *p) {
  char **uris = gtk_selection_data_get_uris(d);
  GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
  for (int i = 0; uris && uris[i]; i++) { char *f = g_filename_from_uri(uris[i], NULL, NULL); if (f) g_ptr_array_add(a, f); }
  int at = place_at(p, x, y);
  gtk_drag_finish(c, a->len > 0, FALSE, t);
  if (a->len && !p->working) add_paths(p, a, at);
  g_ptr_array_unref(a);
  g_strfreev(uris);
}

typedef struct { int from, to; char *title; } Part;
static void part_clear(gpointer x) { g_free(((Part *)x)->title); }
static GArray *parts_new(void) { GArray *a = g_array_new(FALSE, FALSE, sizeof(Part)); g_array_set_clear_func(a, part_clear); return a; }

typedef struct {
  Pages *p;
  int kind;
  int every;
  GtkWidget *dialog, *stack, *entry, *say;
  GArray *marks;
} Split;

static GArray *by_ranges(const char *t, int n) {
  GArray *a = parts_new();
  char **v = g_strsplit_set(t, ",;", -1);
  gboolean ok = TRUE;
  for (int i = 0; v[i] && ok; i++) {
    char *s = g_strstrip(v[i]), *e = s;
    if (!*s) continue;
    long from = 1, to = n;
    if (g_ascii_isdigit(*e)) from = to = strtol(e, &e, 10); else if (*e != '-') ok = FALSE;
    while (*e == ' ') e++;
    if (g_str_has_prefix(e, "–")) { e += strlen("–") - 1; *e = '-'; }
    if (*e == '-') {
      e++;
      while (*e == ' ') e++;
      to = g_ascii_isdigit(*e) ? strtol(e, &e, 10) : n;
    }
    if (*e || from < 1 || from > to || from > n || a->len > 5000) ok = FALSE;
    Part part = {from - 1, MIN(to, n), NULL};
    if (ok) g_array_append_val(a, part);
  }
  g_strfreev(v);
  if (!ok) g_array_set_size(a, 0);
  return a;
}

static GArray *by_number(int every, int n) {
  GArray *a = parts_new();
  for (int i = 0; i < n; i += MAX(1, every)) { Part part = {i, MIN(n, i + MAX(1, every)), NULL}; g_array_append_val(a, part); }
  return a;
}

static int part_cmp(gconstpointer a, gconstpointer b) { return ((const Part *)a)->from - ((const Part *)b)->from; }

static GArray *by_marks(Pages *p) {
  GArray *a = parts_new();
  int n = p->items->len;
  for (guint f = 0; f < p->files->len; f++) {
    PSrc *s = ((File *)p->files->pdata[f])->src;
    GPtrArray *o = s->outline ? s->outline(s) : NULL;
    for (guint i = 0; o && i < o->len; i++) {
      POutline *m = o->pdata[i];
      if (m->depth || m->page < 0) continue;
      for (int k = 0; k < n; k++) if (ITEM(p, k)->file == (int)f && ITEM(p, k)->page == m->page) { Part part = {k, n, g_strdup(m->title)}; g_array_append_val(a, part); break; }
    }
    if (o) psrc_outline_free(o);
  }
  g_array_sort(a, part_cmp);
  for (guint i = 1; i < a->len;) if (g_array_index(a, Part, i).from == g_array_index(a, Part, i - 1).from) g_array_remove_index(a, i); else i++;
  if (a->len && g_array_index(a, Part, 0).from > 0) { Part part = {0, 0, NULL}; g_array_prepend_val(a, part); }
  for (guint i = 0; i + 1 < a->len; i++) g_array_index(a, Part, i).to = g_array_index(a, Part, i + 1).from;
  return a;
}

static GArray *split_parts(Split *s) {
  int n = s->p->items->len;
  return s->kind == 0 ? by_number(s->every, n) : s->kind == 1 ? by_ranges(gtk_entry_get_text(GTK_ENTRY(s->entry)), n) : g_array_ref(s->marks);
}

static void split_say(Split *s) {
  GArray *a = split_parts(s);
  char *t = a->len ? g_strdup_printf(_("Получится файлов: %d"), a->len) : g_strdup_printf(_("Напишите номера так: 1-3, 5, 8-"));
  gtk_label_set_text(GTK_LABEL(s->say), t);
  gtk_widget_set_sensitive(pdf_dialog_button(s->dialog, 0), a->len > 0);
  g_free(t);
  g_array_unref(a);
}

static void split_kind(int i, gpointer data) {
  Split *s = data;
  s->kind = i;
  gtk_stack_set_visible_child_name(GTK_STACK(s->stack), i == 0 ? "0" : i == 1 ? "1" : "2");
  if (i == 1) gtk_widget_grab_focus(s->entry);
  split_say(s);
}
static void split_every(GtkWidget *w, double v, gpointer data) { ((Split *)data)->every = MAX(1, (int)v); split_say(data); }
static void split_typed(GtkWidget *w, Split *s) { split_say(s); }
static void split_enter(GtkWidget *w, Split *s) { if (gtk_widget_get_sensitive(pdf_dialog_button(s->dialog, 0))) pdf_dialog_end(s->dialog, 0); }

typedef struct { GArray *parts; const char *dir; char *base; int made; } Many;

static char *part_path(const Many *m, int i) {
  Part *part = &g_array_index(m->parts, Part, i);
  int digits = 1;
  for (int n = m->parts->len; n >= 10; n /= 10) digits++;
  GString *name = g_string_new(NULL);
  g_string_printf(name, "%s - %0*d", m->base, digits, i + 1);
  if (part->title && *part->title) {
    char *t = g_utf8_make_valid(part->title, -1), *cut = g_utf8_strlen(t, -1) > 50 ? g_utf8_substring(t, 0, 50) : g_strdup(t);
    for (char *c = cut; *c; c++) if (strchr("/\\:*?\"<>|", *c) || (guchar)*c < 32) *c = '_';
    g_string_append_printf(name, " %s", g_strstrip(cut));
    g_free(t);
    g_free(cut);
  }
  char *path = NULL;
  for (int k = 0; k < 10000; k++) {
    char *f = k ? g_strdup_printf("%s (%d).pdf", name->str, k + 1) : g_strdup_printf("%s.pdf", name->str);
    g_free(path);
    path = g_build_filename(m->dir, f, NULL);
    g_free(f);
    if (!g_file_test(path, G_FILE_TEST_EXISTS)) break;
  }
  g_string_free(name, TRUE);
  return path;
}

static gboolean run_many(Pages *p, gpointer data, GError **error) {
  Many *m = data;
  for (guint i = 0; i < m->parts->len; i++) {
    Part *part = &g_array_index(m->parts, Part, i);
    if (!tick(p, i, m->parts->len)) { g_set_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "%s", _("Отменено")); return FALSE; }
    GArray *a = g_array_new(FALSE, FALSE, sizeof(Item));
    g_array_append_vals(a, ITEM(p, part->from), part->to - part->from);
    char *path = part_path(m, i);
    gboolean ok = write_items(p, a, path, error);
    g_free(path);
    g_array_unref(a);
    if (!ok) return FALSE;
    m->made++;
  }
  return TRUE;
}

static GtkWidget *words(const char *text, const char *css) {
  GtkWidget *l = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(l), 46);
  if (css) gtk_style_context_add_class(gtk_widget_get_style_context(l), css);
  return l;
}

static void split_up(GtkWidget *b, Pages *p) {
  Split s = {p, 0, 1};
  GtkWidget *v;
  const char *labels[] = {_("Выбрать папку…"), _("Отмена")}, *kinds[] = {_("Поровну"), _("По номерам"), _("По закладкам")};
  s.marks = by_marks(p);
  s.dialog = od_dialog_open(p->dialog, _("Разделить на файлы"), _("Открытый документ останется как есть."), &v, labels, 2);
  od_dialog_figure(v, OD_FIG_MASCOT);
  GtkWidget *seg = od_segment_new(kinds, s.marks->len > 1 ? 3 : 2, 0, split_kind, &s), *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_set_halign(seg, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(v), seg, FALSE, FALSE, 4);
  s.stack = gtk_stack_new();
  gtk_box_pack_start(GTK_BOX(row), words(_("Страниц в каждом файле"), NULL), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(row), od_stepper_new(1, 1, p->items->len, split_every, &s), FALSE, FALSE, 0);
  gtk_stack_add_named(GTK_STACK(s.stack), row, "0");
  s.entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(s.entry), "1-3, 5, 8-");
  gtk_widget_set_valign(s.entry, GTK_ALIGN_CENTER);
  g_signal_connect(s.entry, "changed", G_CALLBACK(split_typed), &s);
  g_signal_connect(s.entry, "activate", G_CALLBACK(split_enter), &s);
  gtk_stack_add_named(GTK_STACK(s.stack), s.entry, "1");
  gtk_stack_add_named(GTK_STACK(s.stack), words(_("Каждая глава верхнего уровня станет файлом со своим названием."), NULL), "2");
  gtk_box_pack_start(GTK_BOX(v), s.stack, FALSE, FALSE, 4);
  s.say = words("", "od-dialog-body");
  gtk_box_pack_start(GTK_BOX(v), s.say, FALSE, FALSE, 2);
  gtk_widget_show_all(s.dialog);
  split_say(&s);
  if (pdf_dialog_run(s.dialog) == 0) {
    GArray *parts = split_parts(&s);
    GtkFileChooserNative *c = gtk_file_chooser_native_new(_("Куда сложить файлы"), GTK_WINDOW(s.dialog), GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, _("Разделить"), _("Отмена"));
    char *dir = g_path_get_dirname(pv_doc(p->pv)->path);
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(c), dir);
    g_free(dir);
    dir = gtk_native_dialog_run(GTK_NATIVE_DIALOG(c)) == GTK_RESPONSE_ACCEPT ? gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(c)) : NULL;
    g_object_unref(c);
    gtk_widget_hide(s.dialog);
    if (dir && parts->len) {
      Many m = {parts, dir, base_name(p), 0};
      work(p, run_many, &m);
      char *t = g_strdup_printf(_("Готово, файлов: %d"), m.made);
      gtk_label_set_text(GTK_LABEL(p->say), t);
      g_free(t);
      g_free(m.base);
    }
    g_free(dir);
    g_array_unref(parts);
  }
  gtk_widget_destroy(s.dialog);
  g_array_unref(s.marks);
}

static gboolean run_prepare(Pages *p, gpointer data, GError **error) { return prepare(p, p->items, FALSE, error); }

static gboolean apply(Pages *p) {
  File *f = p->files->pdata[0];
  MuSrc *m = mu_impl(f->src);
  if (!work(p, run_prepare, NULL)) return FALSE;
  char *msg = NULL;
  gboolean began = FALSE;
  fz_var(began);
  g_mutex_lock(&f->src->lock);
  fz_context *ctx = m->ctx;
  fz_try(ctx) {
    pdf_begin_operation(ctx, m->pdf, _("Страницы"));
    began = TRUE;
    m->cut = TRUE;
    arrange(p, ctx, m->pdf, p->items);
    pdf_prune_outline(ctx, m->pdf);
    pdf_end_operation(ctx, m->pdf);
    began = FALSE;
  }
  fz_catch(ctx) {
    msg = g_strdup(fz_caught_message(ctx));
    if (began) {
      fz_try(ctx) pdf_abandon_operation(ctx, m->pdf);
      fz_catch(ctx) {}
    }
    pdf_drop_page_tree(ctx, m->pdf);
  }
  mu_invalidate(f->src, -1);
  g_mutex_unlock(&f->src->lock);
  if (msg) {
    const char *ok[] = {_("Понятно")};
    od_confirm(p->dialog, _("Не получилось"), msg, ok, 1);
    g_free(msg);
    return FALSE;
  }
  return TRUE;
}

static GtkWidget *tool(Pages *p, const char *icon, const char *label, GCallback cb) {
  GtkWidget *b = label ? od_button_new_with_label(icon, label) : od_button_new(icon, OD_ICON_EDIT);
  g_signal_connect(b, "clicked", cb, p);
  gtk_flow_box_insert(GTK_FLOW_BOX(p->tools), b, -1);
  gtk_widget_set_can_focus(gtk_widget_get_parent(b), FALSE);
  return b;
}

void pdfpages_show(PageView *pv) {
  PSrc *src = pv_src(pv);
  GtkWidget *top = gtk_widget_get_toplevel(pv_canvas(pv)), *v;
  if (!psrc_is_pdf(src) || src->n < 1 || od_quiet) return;
  od_css_add("dialog.od-dialog .od-pages-tools flowboxchild { padding: 0; background: transparent; border: 0; }"
             "dialog.od-dialog .od-pages { background: #050505; border: 1px solid #1c1c1c; border-radius: 8px; }"
             "dialog.od-dialog .od-pages viewport { background: transparent; }");
  if (src->measure && src->measured < src->n) src->measure(src, 0, src->n);
  Pages *p = g_new0(Pages, 1);
  p->pv = pv;
  p->alive = 1;
  p->cols = 1;
  p->hover = p->drop = -1;
  p->files = g_ptr_array_new_with_free_func(file_free);
  p->items = g_array_new(FALSE, FALSE, sizeof(Item));
  p->past = g_ptr_array_new_with_free_func((GDestroyNotify)g_array_unref);
  p->future = g_ptr_array_new_with_free_func((GDestroyNotify)g_array_unref);
  p->sel = g_hash_table_new(NULL, NULL);
  p->looks = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)cairo_surface_destroy);
  p->asked = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  p->ready = g_async_queue_new();
  p->pool = g_thread_pool_new(look_work, p, 1, FALSE, NULL);
  File *f = g_new0(File, 1);
  f->src = src;
  f->name = g_path_get_basename(pv_doc(pv)->path);
  g_ptr_array_add(p->files, f);
  for (int i = 0; i < src->n; i++) { Item it = {0, i, 0, ++p->next_id}; g_array_append_val(p->items, it); }

  const char *labels[] = {_("Применить"), _("Отмена")};
  p->dialog = od_dialog_open(top, _("Страницы"), NULL, &v, labels, 2);
  od_dialog_figure(v, OD_FIG_WALK);
  p->tools = gtk_flow_box_new();
  gtk_style_context_add_class(gtk_widget_get_style_context(p->tools), "od-pages-tools");
  gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(p->tools), GTK_SELECTION_NONE);
  gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(p->tools), 12);
  gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(p->tools), 4);
  gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(p->tools), FALSE);
  gtk_widget_set_halign(p->tools, GTK_ALIGN_FILL);
  p->undo = tool(p, "arrow-back-up", NULL, G_CALLBACK(undo));
  p->redo = tool(p, "arrow-forward-up", NULL, G_CALLBACK(redo));
  tool(p, "file-plus", _("Добавить"), G_CALLBACK(add_files));
  tool(p, "file", _("Пустая страница"), G_CALLBACK(add_blank));
  p->rl = tool(p, "rotate", NULL, G_CALLBACK(turn_left));
  p->rr = tool(p, "rotate-clockwise", NULL, G_CALLBACK(turn_right));
  p->del = tool(p, "trash", _("Удалить"), G_CALLBACK(drop_chosen));
  p->take = tool(p, "file-export", _("В новый файл"), G_CALLBACK(take_out));
  p->split = tool(p, "scissors", _("Разделить"), G_CALLBACK(split_up));
  gtk_box_pack_start(GTK_BOX(v), p->tools, FALSE, FALSE, 4);

  int W, H;
  gtk_window_get_size(GTK_WINDOW(top), &W, &H);
  p->area = gtk_drawing_area_new();
  gtk_widget_set_can_focus(p->area, TRUE);
  gtk_widget_add_events(p->area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_KEY_PRESS_MASK);
  g_signal_connect(p->area, "draw", G_CALLBACK(area_draw), p);
  g_signal_connect(p->area, "size-allocate", G_CALLBACK(area_size), p);
  g_signal_connect(p->area, "button-press-event", G_CALLBACK(area_press), p);
  g_signal_connect(p->area, "button-release-event", G_CALLBACK(area_release), p);
  g_signal_connect(p->area, "motion-notify-event", G_CALLBACK(area_motion), p);
  g_signal_connect(p->area, "leave-notify-event", G_CALLBACK(area_leave), p);
  g_signal_connect(p->area, "key-press-event", G_CALLBACK(area_key), p);
  gtk_drag_dest_set(p->area, GTK_DEST_DEFAULT_ALL, NULL, 0, GDK_ACTION_COPY);
  gtk_drag_dest_add_uri_targets(p->area);
  g_signal_connect(p->area, "drag-motion", G_CALLBACK(dnd_motion), p);
  g_signal_connect(p->area, "drag-leave", G_CALLBACK(dnd_leave), p);
  g_signal_connect(p->area, "drag-data-received", G_CALLBACK(dnd_got), p);
  p->scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_style_context_add_class(gtk_widget_get_style_context(p->scroll), "od-pages");
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(p->scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request(p->scroll, CLAMP(W - 130, CELL_W + 20, 6 * CELL_W + 24), CLAMP(H - (od_pixels_on() ? 330 : 230), CELL_H + 20, 3 * CELL_H + 20));
  gtk_container_add(GTK_CONTAINER(p->scroll), p->area);
  gtk_box_pack_start(GTK_BOX(v), p->scroll, TRUE, TRUE, 4);
  p->say = words("", "od-dialog-body");
  gtk_box_pack_start(GTK_BOX(v), p->say, FALSE, FALSE, 0);
  p->cursor = p->anchor = CLAMP(pv_doc(pv)->ops->get_page(pv_doc(pv)), 0, src->n - 1);
  choose(p, p->cursor, TRUE);
  g_signal_connect(p->dialog, "key-press-event", G_CALLBACK(work_key), p);
  g_signal_connect(p->dialog, "delete-event", G_CALLBACK(work_close), p);
  g_signal_connect(pdf_dialog_button(p->dialog, 1), "clicked", G_CALLBACK(work_stop), p);
  gtk_widget_show_all(p->dialog);
  gtk_widget_grab_focus(p->area);
  refresh(p);

  gboolean changed = FALSE;
  while (!changed) {
    int r = pdf_dialog_run(p->dialog);
    if (r == 0) { changed = apply(p); continue; }
    if (p->past->len && r < 0) {
      const char *ask[] = {_("Не применять"), _("Вернуться")};
      if (od_confirm(p->dialog, _("Закрыть без изменений?"), _("То, что вы сделали со страницами, не попадёт в документ."), ask, 2) != 0) continue;
    }
    break;
  }
  g_atomic_int_set(&p->alive, 0);
  drag_end(p);
  gtk_widget_destroy(p->dialog);
  g_thread_pool_free(p->pool, FALSE, TRUE);
  if (p->looks_id) g_source_remove(p->looks_id);
  Look *l;
  while ((l = g_async_queue_try_pop(p->ready))) { if (l->look) cairo_surface_destroy(l->look); g_free(l); }
  g_async_queue_unref(p->ready);
  g_ptr_array_unref(p->files);
  g_array_unref(p->items);
  g_ptr_array_unref(p->past);
  g_ptr_array_unref(p->future);
  g_hash_table_unref(p->sel);
  g_hash_table_unref(p->looks);
  g_hash_table_unref(p->asked);
  g_free(p);
  if (changed) pdfedit_changed(pv_edit(pv), -1, TRUE);
}

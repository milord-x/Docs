#include "theme.h"
#include "i18n.h"
#include "home.h"
#include "cover.h"
#include "pixel/backdrop.h"
#include "logo.h"
#include "ui.h"
#include "pixel/figure.h"
#include "pixel/nauryz.h"
#include "util.h"
#include "mode.h"
#include "shell.h"
#include "slides/new.h"
#include <math.h>
#include <glib/gstdio.h>
#include <string.h>

#define PREVIEW_W 232
#define PREVIEW_H 146

typedef struct {
  OdHomeOps ops;
  GtkWidget *root, *logo, *flow, *recent_head, *recent_box, *col, *lost_box;
  Backdrop *back;
  int inset;
  GtkWidget *nauryz;
  GtkWidget *brand;
  gboolean nz_wall;
  guint days;
} Home;

static char *preview_path(const char *path) {
  char *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, path, -1);
  char *f = g_strdup_printf("%s.png", sum);
  char *r = g_build_filename(g_get_user_cache_dir(), "docs", "previews", f, NULL);
  g_free(sum); g_free(f);
  return r;
}

void od_preview_forget(const char *path) { char *f = preview_path(path); g_unlink(f); g_free(f); }

static void cut_ground(cairo_surface_t *s) {
  cairo_surface_flush(s);
  int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), st = cairo_image_surface_get_stride(s) / 4;
  guint32 *d = (guint32 *)cairo_image_surface_get_data(s), ground = 0xff000000u | od_theme()->canvas;
  GArray *todo = g_array_new(FALSE, FALSE, sizeof(int));
#define PUT(X, Y) do { int q = (Y) * st + (X); if (d[q] == ground) { d[q] = 0; g_array_append_val(todo, q); } } while (0)
  for (int x = 0; x < w; x++) { PUT(x, 0); PUT(x, h - 1); }
  for (int y = 0; y < h; y++) { PUT(0, y); PUT(w - 1, y); }
  while (todo->len) {
    int p = g_array_index(todo, int, todo->len - 1), x = p % st, y = p / st;
    g_array_set_size(todo, todo->len - 1);
    if (x) PUT(x - 1, y);
    if (x < w - 1) PUT(x + 1, y);
    if (y) PUT(x, y - 1);
    if (y < h - 1) PUT(x, y + 1);
  }
#undef PUT
  g_array_free(todo, TRUE);
  cairo_surface_mark_dirty(s);
}

void od_preview_store(const char *path, GtkWidget *view, const GdkRectangle *area, gboolean pages) {
  int w = area->width, h = area->height;
  if (!gtk_widget_get_mapped(view) || w < 200 || h < 120) return;
  GtkWidget *top = gtk_widget_get_toplevel(view);
  if (GTK_IS_CONTAINER(top)) gtk_container_check_resize(GTK_CONTAINER(top));
  GtkAllocation full;
  int base;
  gtk_widget_get_allocated_size(view, &full, &base);
  gtk_widget_get_preferred_size(view, NULL, NULL);
  gtk_widget_size_allocate_with_baseline(view, &full, base);
  int ow = PREVIEW_W * 2, oh = OD_COVER_H;
  double cw = MIN(w, h * (double)ow / oh), s = ow / cw;
  cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ow, oh);
  cairo_t *cr = cairo_create(surf);
  cairo_scale(cr, s, s);
  cairo_translate(cr, -area->x - (area->x ? 0 : (w - cw) / 2), -area->y);
  od_src_canvas(cr);
  cairo_paint(cr);
  gtk_widget_draw(view, cr);
  cairo_destroy(cr);
  if (pages) cut_ground(surf);
  char *f = preview_path(path), *dir = g_path_get_dirname(f), *tmp = g_strconcat(f, ".tmp", NULL);
  g_mkdir_with_parents(dir, 0700);
  if (cairo_surface_write_to_png(surf, tmp) == CAIRO_STATUS_SUCCESS) { g_chmod(tmp, 0600); g_rename(tmp, f); }
  cairo_surface_destroy(surf);
  g_free(f); g_free(dir); g_free(tmp);
}

static char *memory_file(void) { return g_build_filename(g_get_user_state_dir(), "docs", "pages.ini", NULL); }

int od_memory_get_page(const char *path) {
  GKeyFile *k = g_key_file_new();
  char *f = memory_file(), *key = g_compute_checksum_for_string(G_CHECKSUM_SHA256, path, -1);
  int p = 0;
  if (g_key_file_load_from_file(k, f, 0, NULL)) p = g_key_file_get_integer(k, "pages", key, NULL);
  g_key_file_free(k); g_free(f); g_free(key);
  return p;
}

void od_memory_set_page(const char *path, int page) {
  GKeyFile *k = g_key_file_new();
  char *f = memory_file(), *key = g_compute_checksum_for_string(G_CHECKSUM_SHA256, path, -1);
  g_key_file_load_from_file(k, f, 0, NULL);
  int old = g_key_file_get_integer(k, "pages", key, NULL);
  if (old != page) {
    g_key_file_remove_key(k, "pages", key, NULL);
    if (page > 0) g_key_file_set_integer(k, "pages", key, page);
    char **keys = g_key_file_get_keys(k, "pages", NULL, NULL);
    int n = keys ? g_strv_length(keys) : 0;
    for (int i = 0; i < n - 300; i++) g_key_file_remove_key(k, "pages", keys[i], NULL);
    g_strfreev(keys);
    char *dir = g_path_get_dirname(f);
    g_mkdir_with_parents(dir, 0700);
    g_key_file_save_to_file(k, f, NULL);
    g_free(dir);
  }
  g_key_file_free(k); g_free(f); g_free(key);
}

static void add_class(GtkWidget *w, const char *c) { gtk_style_context_add_class(gtk_widget_get_style_context(w), c); }

static GtkWidget *label(const char *text, const char *cls) {
  GtkWidget *l = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  add_class(l, cls);
  return l;
}

static char *when_text(gint64 t) {
  gint64 d = g_get_real_time() / G_USEC_PER_SEC - t;
  if (d < 60) return g_strdup(_("только что"));
  if (d < 3600) return g_strdup_printf(_("%d мин назад"), (int)(d / 60));
  GDateTime *dt = g_date_time_new_from_unix_local(t), *now = g_date_time_new_now_local();
  int days = g_date_time_get_year(dt) == g_date_time_get_year(now)
                 ? g_date_time_get_day_of_year(now) - g_date_time_get_day_of_year(dt) : 99;
  char *clock = od_format_clock(dt);
  char *r = days == 0 ? g_strdup_printf(_("сегодня, %s"), clock) : days == 1 ? g_strdup_printf(_("вчера, %s"), clock) : od_format_date(t, FALSE);
  g_free(clock);
  g_date_time_unref(dt); g_date_time_unref(now);
  return r;
}

typedef struct { char *path; cairo_surface_t *img, *cover; guint age; int cw, ch, ck; GIcon *icon; } Card;

static void card_free(gpointer p) {
  Card *c = p;
  if (c->img) cairo_surface_destroy(c->img);
  if (c->cover) cairo_surface_destroy(c->cover);
  if (c->icon) g_object_unref(c->icon);
  g_free(c->path); g_free(c);
}

static gboolean card_draw(GtkWidget *w, cairo_t *cr, Card *c) {
  double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), r = 9;
  GtkWidget *card = gtk_widget_get_ancestor(w, GTK_TYPE_BUTTON);
  if (card) {
    GtkStyleContext *sc = gtk_widget_get_style_context(card);
    GtkBorder b;
    int radius = 0;
    gtk_style_context_get(sc, gtk_style_context_get_state(sc), GTK_STYLE_PROPERTY_BORDER_RADIUS, &radius, NULL);
    gtk_style_context_get_border(sc, gtk_style_context_get_state(sc), &b);
    if (radius > 0) r = MAX(1, radius - MAX(b.top, b.left));
  }
  cairo_new_sub_path(cr);
  cairo_arc(cr, W - r, r, r, -G_PI / 2, 0);
  cairo_line_to(cr, W, H);
  cairo_line_to(cr, 0, H);
  cairo_arc(cr, r, r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
  cairo_clip(cr);
  od_src_canvas(cr);
  cairo_paint(cr);
  if (c->img) {
    int k = gtk_widget_get_scale_factor(w);
    if (!c->cover || c->age != od_theme_age() || c->cw != (int)W || c->ch != (int)H || c->ck != k) {
      if (c->cover) cairo_surface_destroy(c->cover);
      c->cover = od_cover_make(c->img, c->path, W, H, k);
      c->age = od_theme_age(); c->cw = W; c->ch = H; c->ck = k;
    }
    cairo_set_source_surface(cr, c->cover, 0, 0);
    cairo_paint(cr);
  } else if (c->icon) {
    int k = gtk_widget_get_scale_factor(w);
    GtkIconInfo *info = gtk_icon_theme_lookup_by_gicon_for_scale(gtk_icon_theme_get_default(), c->icon, 64, k, GTK_ICON_LOOKUP_FORCE_SIZE);
    cairo_surface_t *s = info ? gtk_icon_info_load_surface(info, gtk_widget_get_window(w), NULL) : NULL;
    if (s) {
      od_icon_edge(cr, s, floor((W - 64) / 2), floor((H - 64) / 2));
      cairo_set_source_surface(cr, s, floor((W - 64) / 2), floor((H - 64) / 2));
      cairo_paint(cr);
      cairo_surface_destroy(s);
    }
    if (info) g_object_unref(info);
  }
  return FALSE;
}

static void card_clicked(GtkWidget *b, Home *h) {
  Card *c = g_object_get_data(G_OBJECT(b), "od-card");
  char *p = g_strdup(c->path);
  h->ops.open(p, h->ops.data);
  g_free(p);
}

static void card_forget(GtkWidget *row, GtkWidget *b) {
  Card *c = g_object_get_data(G_OBJECT(b), "od-card");
  Home *h = g_object_get_data(G_OBJECT(b), "od-home");
  char *uri = g_filename_to_uri(c->path, NULL, NULL), *f = preview_path(c->path);
  gtk_recent_manager_remove_item(gtk_recent_manager_get_default(), uri, NULL);
  g_unlink(f);
  g_free(uri); g_free(f);
  gtk_widget_destroy(gtk_widget_get_parent(b));
  GList *left = gtk_container_get_children(GTK_CONTAINER(h->flow));
  if (!left) gtk_widget_hide(h->recent_box);
  g_list_free(left);
}

static gboolean card_press(GtkWidget *b, GdkEventButton *e, Home *h) {
  if (e->button != 3) return FALSE;
  GtkWidget *p = od_popover_new(b);
  od_popover_add_row(p, od_menu_row_new("x", _("Убрать из недавних"), NULL), G_CALLBACK(card_forget), b);
  gtk_popover_popup(GTK_POPOVER(p));
  return TRUE;
}

static cairo_surface_t *system_thumbnail(const char *path) {
  static const char *const size[] = {"x-large", "large", "xx-large", "normal"};
  char *uri = g_filename_to_uri(path, NULL, NULL), *sum = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
  char *file = g_strconcat(sum, ".png", NULL);
  cairo_surface_t *out = NULL;
  for (guint i = 0; i < G_N_ELEMENTS(size) && !out; i++) {
    char *f = g_build_filename(g_get_user_cache_dir(), "thumbnails", size[i], file, NULL);
    if (g_file_test(f, G_FILE_TEST_EXISTS)) {
      out = cairo_image_surface_create_from_png(f);
      if (cairo_surface_status(out)) { cairo_surface_destroy(out); out = NULL; }
    }
    g_free(f);
  }
  g_free(uri); g_free(sum); g_free(file);
  return out;
}

static GtkWidget *recent_card(Home *h, const char *path, gint64 when) {
  GtkWidget *b = gtk_button_new();
  add_class(b, "od-card");
  gtk_widget_set_can_focus(b, TRUE);
  Card *c = g_new0(Card, 1);
  c->path = g_strdup(path);
  char *pf = preview_path(path);
  if (g_file_test(pf, G_FILE_TEST_EXISTS)) {
    c->img = cairo_image_surface_create_from_png(pf);
    if (cairo_surface_status(c->img)) { cairo_surface_destroy(c->img); c->img = NULL; }
  }
  g_free(pf);
  if (!c->img) c->img = system_thumbnail(path);
  g_object_set_data_full(G_OBJECT(b), "od-card", c, card_free);
  g_object_set_data(G_OBJECT(b), "od-home", h);

  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  GIcon *gi = od_file_gicon(path);
  GtkWidget *da = gtk_drawing_area_new();
  gtk_widget_set_size_request(da, PREVIEW_W, PREVIEW_H);
  g_signal_connect(da, "draw", G_CALLBACK(card_draw), c);
  if (!c->img) c->icon = g_object_ref(gi);
  gtk_box_pack_start(GTK_BOX(v), da, FALSE, FALSE, 0);

  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
  add_class(row, "od-card-foot");
  GtkWidget *img = gtk_image_new_from_gicon(gi, GTK_ICON_SIZE_LARGE_TOOLBAR);
  gtk_image_set_pixel_size(GTK_IMAGE(img), 24);
  od_file_image_edge(img);
  g_object_unref(gi);
  GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  char *base = g_path_get_basename(path), *dir = g_path_get_dirname(path), *folder = g_path_get_basename(dir);
  char *wt = when_text(when), *sub = g_strdup_printf("%s  ·  %s", wt, folder);
  GtkWidget *nl = label(base, "od-recent-name"), *sl = label(sub, "od-recent-dir");
  gtk_label_set_ellipsize(GTK_LABEL(nl), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_ellipsize(GTK_LABEL(sl), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(nl), 1);
  gtk_label_set_max_width_chars(GTK_LABEL(sl), 1);
  gtk_widget_set_hexpand(nl, TRUE);
  gtk_box_pack_start(GTK_BOX(col), nl, FALSE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(col), sl, FALSE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(row), img, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(row), col, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(v), row, FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(b), v);
  g_free(base); g_free(dir); g_free(folder); g_free(wt); g_free(sub);
  g_signal_connect(b, "clicked", G_CALLBACK(card_clicked), h);
  g_signal_connect(b, "button-press-event", G_CALLBACK(card_press), h);
  return b;
}

static gint recent_cmp(gconstpointer a, gconstpointer b) {
  gint64 x = gtk_recent_info_get_modified((GtkRecentInfo *)a), y = gtk_recent_info_get_modified((GtkRecentInfo *)b);
  return x < y ? 1 : x > y ? -1 : 0;
}

static void rescue_clicked(GtkWidget *b, Home *h) {
  OdLost *l = g_object_steal_data(G_OBJECT(b), "od-lost");
  if (l) h->ops.rescue(l, h->ops.data);
}
static void forget_clicked(GtkWidget *b, Home *h) {
  GtkWidget *keep = g_object_get_data(G_OBJECT(b), "od-keep");
  OdLost *l = g_object_get_data(G_OBJECT(keep), "od-lost");
  const char *labels[] = {_("Удалить"), _("Отмена")};
  if (!l || od_confirm(b, _("Удалить черновик?"), _("Несохранённые изменения пропадут, сам документ останется как был."), labels, 2) != 0) return;
  if (od_lost_take(l)) od_lost_delete(l);
  od_home_refresh(h->root);
}
static void lost_free(gpointer l) { od_lost_free(l); }

static void show_lost(Home *h) {
  GList *old = gtk_container_get_children(GTK_CONTAINER(h->lost_box));
  for (GList *l = old; l; l = l->next) gtk_widget_destroy(l->data);
  g_list_free(old);
  GPtrArray *a = od_drafts_lost();
  GtkWidget *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  if (a->len) {
    GtkWidget *side = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 18);
    gtk_box_pack_start(GTK_BOX(list), label(_("Не сохранено в прошлый раз"), "od-section"), FALSE, FALSE, 0);
    if (od_pixels_on()) {
      GtkWidget *fig = od_figure_new(OD_FIG_RESCUE);
      gtk_widget_set_valign(fig, GTK_ALIGN_END);
      gtk_box_pack_start(GTK_BOX(side), fig, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(side), list, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(h->lost_box), side, FALSE, FALSE, 0);
  } else g_object_unref(g_object_ref_sink(list));
  while (a->len) {
    OdLost *l = g_ptr_array_steal_index(a, 0);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *words = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1), *go = od_primary_button_new(_("Восстановить")), *no = od_button_new("trash", OD_ICON_EDIT), *img;
    char *base = g_path_get_basename(l->path), *when = when_text(l->time), *dir = g_path_get_dirname(l->path), *folder = g_path_get_basename(dir);
    char *sub = l->untitled ? g_strdup_printf("%s  ·  %s", when, _("новый документ")) : g_strdup_printf("%s  ·  %s", when, folder);
    GIcon *gi = od_file_gicon(l->path);
    GtkWidget *nl = label(base, "od-create-name"), *sl = label(sub, "od-recent-dir");
    add_class(row, "od-lost");
    img = gtk_image_new_from_gicon(gi, GTK_ICON_SIZE_DND);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 34);
    od_file_image_edge(img);
    gtk_label_set_ellipsize(GTK_LABEL(nl), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_ellipsize(GTK_LABEL(sl), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(words), nl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(words), sl, FALSE, FALSE, 0);
    gtk_widget_set_valign(words, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(go, GTK_ALIGN_CENTER); gtk_widget_set_valign(no, GTK_ALIGN_CENTER);
    g_object_set_data_full(G_OBJECT(go), "od-lost", l, lost_free);
    g_object_set_data(G_OBJECT(no), "od-keep", go);
    g_signal_connect(go, "clicked", G_CALLBACK(rescue_clicked), h);
    g_signal_connect(no, "clicked", G_CALLBACK(forget_clicked), h);
    gtk_box_pack_start(GTK_BOX(row), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), words, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(row), go, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(row), no, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(list), row, FALSE, FALSE, 0);
    g_object_unref(gi);
    g_free(base); g_free(when); g_free(dir); g_free(folder); g_free(sub);
  }
  g_ptr_array_unref(a);
  gtk_widget_show_all(h->lost_box);
}

static void forget_beyond(GHashTable *kept) {
  char *dir = g_build_filename(g_get_user_cache_dir(), "docs", "previews", NULL);
  GDir *d = g_dir_open(dir, 0, NULL);
  const char *n;
  while (d && (n = g_dir_read_name(d)))
    if (g_str_has_suffix(n, ".png") && strlen(n) == 64 + 4 && !g_hash_table_contains(kept, n)) {
      char *f = g_build_filename(dir, n, NULL);
      g_unlink(f);
      g_free(f);
    }
  if (d) g_dir_close(d);
  g_free(dir);
}

void od_home_refresh(GtkWidget *home) {
  Home *h = g_object_get_data(G_OBJECT(home), "od-home");
  show_lost(h);
  GList *old = gtk_container_get_children(GTK_CONTAINER(h->flow));
  for (GList *l = old; l; l = l->next) gtk_widget_destroy(l->data);
  g_list_free(old);
  int most = CLAMP(od_setting_int("recents_count", 8), 4, 16);
  GHashTable *kept = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  GList *items = g_list_sort(gtk_recent_manager_get_items(gtk_recent_manager_get_default()), recent_cmp);
  int n = 0;
  for (GList *l = od_setting_bool("recents", TRUE) ? items : NULL; l && n < most; l = l->next) {
    char *path = g_filename_from_uri(gtk_recent_info_get_uri(l->data), NULL, NULL);
    if (path && h->ops.known(path) && g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
      GtkWidget *c = recent_card(h, path, gtk_recent_info_get_modified(l->data));
      char *pf = preview_path(path), *base = g_path_get_basename(pf);
      g_hash_table_add(kept, base);
      g_free(pf);
      gtk_container_add(GTK_CONTAINER(h->flow), c);
      gtk_widget_set_can_focus(gtk_widget_get_parent(c), FALSE);
      n++;
    }
    g_free(path);
  }
  g_list_free_full(items, (GDestroyNotify)gtk_recent_info_unref);
  forget_beyond(kept);
  g_hash_table_unref(kept);
  gtk_widget_show_all(h->flow);
  gtk_widget_set_visible(h->recent_box, n > 0);
}

static void create_clicked(GtkWidget *b, Home *h) {
  if (!strcmp(g_object_get_data(G_OBJECT(b), "od-ext"), "pptx")) {
    char *path = sl_new_ask(b);
    if (path) od_shell_open_new(gtk_widget_get_toplevel(b), path);
    g_free(path);
    return;
  }
  h->ops.create(g_object_get_data(G_OBJECT(b), "od-ext"), h->ops.data);
}
static void choose_clicked(GtkWidget *b, Home *h) { h->ops.choose(h->ops.data); }

static GtkWidget *create_card(Home *h, const char *icon, const char *name, const char *ext) {
  GtkWidget *b = gtk_button_new();
  add_class(b, "od-create");
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *img;
#if defined(G_OS_WIN32) || defined(__APPLE__)
  char *fake = g_strconcat("new.", ext, NULL);
  GIcon *own = od_file_gicon(fake);
  g_free(fake);
  img = gtk_image_new_from_gicon(own, GTK_ICON_SIZE_DND);
  g_object_unref(own);
#else
  if (strchr(icon, '/')) {
    GIcon *gi = g_content_type_get_icon(icon);
    img = gtk_image_new_from_gicon(gi, GTK_ICON_SIZE_DND);
    g_object_unref(gi);
  } else img = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_DND);
#endif
  gtk_image_set_pixel_size(GTK_IMAGE(img), 34);
  od_file_image_edge(img);
  gtk_box_pack_start(GTK_BOX(v), img, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), label(name, "od-create-name"), FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(b), v);
  g_object_set_data(G_OBJECT(b), "od-ext", (gpointer)ext);
  g_signal_connect(b, "clicked", G_CALLBACK(create_clicked), h);
  return b;
}

static GtkWidget *flow_new(int max) {
  GtkWidget *f = gtk_flow_box_new();
  gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(f), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(f), TRUE);
  gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(f), 14);
  gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(f), 14);
  gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(f), 1);
  gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(f), max);
  gtk_widget_set_valign(f, GTK_ALIGN_START);
  return f;
}

static gboolean resize_later(gpointer col) { gtk_widget_queue_resize(col); return G_SOURCE_REMOVE; }

static void place(Home *h, int width, int height) {
  int w = width - h->inset, side = MAX(24, (w - 1010) / 2), top = od_backdrop_hero(h->root, height) + 4;
  od_backdrop_middle(h->back, w / 2);
  if (gtk_widget_get_margin_start(h->col) == side && gtk_widget_get_margin_end(h->col) == side + h->inset && gtk_widget_get_margin_top(h->col) == top) return;
  gtk_widget_set_margin_start(h->col, side);
  gtk_widget_set_margin_end(h->col, side + h->inset);
  gtk_widget_set_margin_top(h->col, top);
  g_idle_add_full(G_PRIORITY_HIGH_IDLE, resize_later, g_object_ref(h->col), g_object_unref);
}
static void on_alloc(GtkWidget *sw, GdkRectangle *a, Home *h) { place(h, a->width, a->height); }

void od_home_set_inset(GtkWidget *home, int room) {
  Home *h = g_object_get_data(G_OBJECT(home), "od-home");
  if (h->inset == room) return;
  h->inset = room;
  if (gtk_widget_get_allocated_width(home) > 1) place(h, gtk_widget_get_allocated_width(home), gtk_widget_get_allocated_height(home));
}

static void nauryz_fit(Home *h) {
  nz_button_update(h->nauryz);
  gboolean corner = gtk_widget_get_visible(h->nauryz) && !h->nz_wall;
  gtk_widget_set_margin_bottom(h->col, corner ? 34 + 96 : 34);
}

#define NZ_GAP 14
static gboolean nauryz_where(GtkOverlay *o, GtkWidget *w, GdkRectangle *r, Home *h) {
  if (w != h->nauryz) return FALSE;
  GtkRequisition q;
  gtk_widget_get_preferred_size(w, &q, NULL);
  int W = gtk_widget_get_allocated_width(GTK_WIDGET(o)), H = gtk_widget_get_allocated_height(GTK_WIDGET(o)), x = 0, y = 0;
  GtkAllocation col;
  gtk_widget_get_allocation(h->col, &col);
  gboolean wall = col.x < q.width + 2 * NZ_GAP;
  if (wall != h->nz_wall) { h->nz_wall = wall; nauryz_fit(h); }
  *r = (GdkRectangle){NZ_GAP, H - NZ_GAP - q.height, q.width, q.height};
  if (wall && gtk_widget_translate_coordinates(h->brand, GTK_WIDGET(o), 0, 0, &x, &y)) r->y = y - q.height - 6;
  r->x = MIN(r->x, MAX(0, W - q.width));
  return TRUE;
}
static void nauryz_scrolled(GtkAdjustment *a, GtkWidget *over) {
  Home *h = g_object_get_data(G_OBJECT(over), "od-home");
  if (h->nz_wall && gtk_widget_get_visible(h->nauryz)) gtk_widget_queue_allocate(over);
}
static gboolean nauryz_days(gpointer d) { nauryz_fit(d); return G_SOURCE_CONTINUE; }
static void nauryz_mapped(GtkWidget *w, Home *h) { nauryz_fit(h); if (!h->days) h->days = g_timeout_add_seconds(30, nauryz_days, h); }
static void nauryz_unmapped(GtkWidget *w, Home *h) { if (h->days) g_source_remove(h->days); h->days = 0; }

static gboolean nauryz_gone(gpointer d) { nauryz_fit(d); return G_SOURCE_REMOVE; }

static void nauryz_clicked(GtkWidget *b, Home *h) {
  int x = 0, y = 0;
  gtk_widget_translate_coordinates(b, h->root, gtk_widget_get_allocated_width(b) / 2, gtk_widget_get_allocated_height(b) / 2, &x, &y);
  if (sky_dress() == SKY_NAURYZ) return;
  od_backdrop_nauryz(h->back, x, y, TRUE);
  gtk_widget_set_sensitive(b, FALSE);
  g_timeout_add(1000, nauryz_gone, h);
}

GtkWidget *od_home_new(const OdHomeOps *ops) {
  Home *h = g_new0(Home, 1);
  h->ops = *ops;
  GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
  add_class(sw, "od-scroll");
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
  g_object_set_data_full(G_OBJECT(sw), "od-home", h, g_free);
  h->root = sw;
  GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  h->col = col;
  add_class(sw, "od-home");
  gtk_widget_set_margin_bottom(col, 34);
  gtk_container_add(GTK_CONTAINER(sw), col);
  h->back = od_backdrop_new(sw);
  g_signal_connect(sw, "size-allocate", G_CALLBACK(on_alloc), h);

  GtkWidget *brand = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  h->logo = od_logo_new(64);
  GtkWidget *words = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
  gtk_widget_set_valign(words, GTK_ALIGN_CENTER);
  GtkWidget *t = label("", "od-brand");
  gtk_label_set_markup(GTK_LABEL(t), "<b>Docs</b>");
  gtk_box_pack_start(GTK_BOX(words), t, FALSE, FALSE, 0);
  GtkWidget *sub = label(_("Документы, таблицы, презентации и книги"), "od-welcome-sub");
  gtk_label_set_ellipsize(GTK_LABEL(sub), PANGO_ELLIPSIZE_END);
  gtk_box_pack_start(GTK_BOX(words), sub, FALSE, FALSE, 0);
  GtkWidget *open = od_primary_button_new(_("Открыть файл"));
  g_signal_connect(open, "clicked", G_CALLBACK(choose_clicked), h);
  add_class(brand, "od-brand-row");
  h->brand = brand;
  gtk_box_pack_start(GTK_BOX(brand), h->logo, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(brand), words, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(brand), open, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(col), brand, FALSE, FALSE, 0);

  h->lost_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_box_pack_start(GTK_BOX(col), h->lost_box, FALSE, FALSE, 0);

  GtkWidget *ch = label(_("Создать"), "od-section");
  gtk_box_pack_start(GTK_BOX(col), ch, FALSE, FALSE, 0);
  GtkWidget *cf = flow_new(5);
  gtk_container_add(GTK_CONTAINER(cf), create_card(h, "x-office-document", _("Документ"), "docx"));
  gtk_container_add(GTK_CONTAINER(cf), create_card(h, "x-office-spreadsheet", _("Таблица"), "xlsx"));
  gtk_container_add(GTK_CONTAINER(cf), create_card(h, "x-office-presentation", _("Презентация"), "pptx"));
  gtk_container_add(GTK_CONTAINER(cf), create_card(h, "text-x-generic", _("Заметка"), "md"));
  gtk_container_add(GTK_CONTAINER(cf), create_card(h, "application/pdf", "PDF", "pdf"));
  gtk_box_pack_start(GTK_BOX(col), cf, FALSE, FALSE, 0);

  h->recent_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_no_show_all(h->recent_box, TRUE);
  h->recent_head = label(_("Недавние"), "od-section");
  gtk_widget_show(h->recent_head);
  h->flow = flow_new(4);
  gtk_box_pack_start(GTK_BOX(h->recent_box), h->recent_head, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h->recent_box), h->flow, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(col), h->recent_box, FALSE, FALSE, 0);
  od_home_refresh(sw);
  if (!h->back) return sw;
  GtkWidget *over = gtk_overlay_new();
  gtk_container_add(GTK_CONTAINER(over), sw);
  g_object_set_data(G_OBJECT(over), "od-home", h);
  h->nauryz = nz_button_new();
  gtk_overlay_add_overlay(GTK_OVERLAY(over), h->nauryz);
  g_signal_connect(over, "get-child-position", G_CALLBACK(nauryz_where), h);
  g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw)), "value-changed", G_CALLBACK(nauryz_scrolled), over);
  g_signal_connect(h->nauryz, "clicked", G_CALLBACK(nauryz_clicked), h);
  g_signal_connect(over, "map", G_CALLBACK(nauryz_mapped), h);
  g_signal_connect(over, "unmap", G_CALLBACK(nauryz_unmapped), h);
  nauryz_fit(h);
  return over;
}

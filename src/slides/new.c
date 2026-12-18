#include "new.h"
#include "model.h"
#include "render.h"
#include "templates.h"
#include "../pdf-sign.h"
#include "i18n.h"
#include "theme.h"
#include "ui.h"
#include "settings.h"
#include <glib/gstdio.h>
#include <math.h>

#define COLS 4
#define SLIDES 8

typedef struct { SlPres *pres; cairo_surface_t *big, *small[SLIDES]; } Deck;

typedef struct {
  GtkWidget *dialog, *strip;
  GPtrArray *cards;
  Deck *decks[2];
  int chosen, format, tw, th;
} Ask;

static const double width_of[] = {960, 720};

static Deck *deck(Ask *a, int i) {
  Deck *d = &a->decks[a->format][i];
  if (d->pres) return d;
  char *path = NULL;
  int fd = g_file_open_tmp("docs-XXXXXX.pptx", &path, NULL);
  if (fd < 0) return d;
  g_close(fd, NULL);
  if (sl_template_write(i, width_of[a->format], path, NULL)) d->pres = sl_pptx_read(path, NULL);
  g_unlink(path);
  g_free(path);
  return d;
}

static cairo_surface_t *picture(Ask *a, Deck *d, int slide, int w, int scale) {
  SlRenderOpts o = {.slide_number = slide + 1};
  cairo_surface_t *s = sl_render_surface(d->pres, d->pres->slides->pdata[slide], w * scale, &o);
  cairo_surface_set_device_scale(s, scale, scale);
  return s;
}

static void paint(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double h) {
  cairo_save(cr);
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  cairo_set_source_surface(cr, s, x, y);
  cairo_paint(cr);
  cairo_restore(cr);
  cairo_rectangle(cr, x + .5, y + .5, w - 1, h - 1);
  od_src(cr, .55, od_theme_light() ? .9 : .5);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
}

static int index_of(gpointer w) { return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "sl-index")); }

static gboolean card_draw(GtkWidget *da, cairo_t *cr, Ask *a) {
  Deck *d = deck(a, index_of(da));
  if (!d->pres || !d->pres->slides->len) return FALSE;
  int h = a->th, w = (int)round(h * width_of[a->format] / 540);
  if (!d->big) d->big = picture(a, d, 0, w, gtk_widget_get_scale_factor(da));
  paint(cr, d->big, (gtk_widget_get_allocated_width(da) - w) / 2, 0, w, h);
  return FALSE;
}

static gboolean strip_draw(GtkWidget *da, cairo_t *cr, Ask *a) {
  Deck *d = deck(a, a->chosen);
  int n = d->pres ? MIN((int)d->pres->slides->len, SLIDES) : 0, h = gtk_widget_get_allocated_height(da), w = (int)round(h * width_of[a->format] / 540);
  for (int i = 0; i < n; i++) {
    if (!d->small[i]) d->small[i] = picture(a, d, i, w, gtk_widget_get_scale_factor(da));
    paint(cr, d->small[i], i * (w + 8), 0, w, h);
  }
  return FALSE;
}

static void choose(Ask *a, int i) {
  a->chosen = i;
  for (guint k = 0; k < a->cards->len; k++) {
    g_signal_handlers_block_matched(a->cards->pdata[k], G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, a);
    gtk_toggle_button_set_active(a->cards->pdata[k], (int)k == i);
    g_signal_handlers_unblock_matched(a->cards->pdata[k], G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, a);
  }
  gtk_widget_queue_draw(a->strip);
}

static void card_toggled(GtkToggleButton *b, Ask *a) { choose(a, index_of(b)); }

static gboolean card_pressed(GtkWidget *b, GdkEventButton *e, Ask *a) {
  if (e->type != GDK_2BUTTON_PRESS || e->button != 1) return FALSE;
  choose(a, index_of(b));
  pdf_dialog_end(a->dialog, 0);
  return TRUE;
}

static gboolean on_key(GtkWidget *d, GdkEventKey *e, Ask *a) {
  int n = (int)a->cards->len, to = a->chosen;
  switch (e->keyval) {
    case GDK_KEY_Left: to--; break;
    case GDK_KEY_Right: to++; break;
    case GDK_KEY_Up: to -= COLS; break;
    case GDK_KEY_Down: to += COLS; break;
    default: return FALSE;
  }
  if (to >= 0 && to < n) choose(a, to);
  return TRUE;
}

static void format_picked(int i, gpointer data) {
  Ask *a = data;
  a->format = i;
  gtk_widget_queue_draw(a->dialog);
}

static GtkWidget *label(const char *text, const char *cls) {
  GtkWidget *l = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(l), cls);
  return l;
}

static GtkWidget *card(Ask *a, int i) {
  GtkWidget *b = gtk_toggle_button_new();
  gtk_widget_set_can_focus(b, FALSE);
  gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-size-card");
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7), *da = gtk_drawing_area_new();
  gtk_widget_set_size_request(da, a->tw, a->th);
  g_object_set_data(G_OBJECT(da), "sl-index", GINT_TO_POINTER(i));
  g_signal_connect(da, "draw", G_CALLBACK(card_draw), a);
  gtk_box_pack_start(GTK_BOX(v), da, FALSE, FALSE, 0);
  GtkWidget *n = label(sl_template_name(i), "od-size-name");
  gtk_label_set_xalign(GTK_LABEL(n), .5);
  gtk_label_set_ellipsize(GTK_LABEL(n), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(n), 1);
  gtk_box_pack_start(GTK_BOX(v), n, FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(b), v);
  g_object_set_data(G_OBJECT(b), "sl-index", GINT_TO_POINTER(i));
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), i == a->chosen);
  g_signal_connect(b, "toggled", G_CALLBACK(card_toggled), a);
  g_signal_connect(b, "button-press-event", G_CALLBACK(card_pressed), a);
  return b;
}

static char *make_file(GtkWidget *parent, Ask *a) {
  char *uuid = g_uuid_string_random(), *dir = g_build_filename(g_get_user_cache_dir(), "docs", "new", uuid, NULL);
  char *file = g_strdup_printf("%s.pptx", _("Новая презентация")), *path = g_build_filename(dir, file, NULL);
  GError *error = NULL;
  g_mkdir_with_parents(dir, 0700);
  if (!sl_template_write(a->chosen, width_of[a->format], path, &error)) {
    od_toast(parent, error ? error->message : _("Не удалось сохранить"));
    g_clear_error(&error);
    g_clear_pointer(&path, g_free);
  }
  g_free(uuid); g_free(dir); g_free(file);
  return path;
}

char *sl_new_ask(GtkWidget *parent) {
  od_css_add("dialog.od-dialog button.od-size-card { background: #141414; background-image: none; border: 1px solid #2a2a2a; border-radius: 12px;"
             " padding: 9px 7px 8px 7px; box-shadow: none; min-width: 104px; }"
             "dialog.od-dialog button.od-size-card:hover { background: #1b1b1b; border-color: #3a3a3a; }"
             "dialog.od-dialog button.od-size-card:checked { background: rgba(30,144,255,.14); border-color: #2e9bff; }"
             "dialog.od-dialog button.od-size-card label.od-size-name { font-size: 13px; font-weight: 700; }"
             "dialog.od-dialog label.od-pn-cap { font-size: 13px; font-weight: 700; color: #bdbdbd; }");
  int n = sl_template_count();
  Ask a = {.tw = 152, .th = 84, .cards = g_ptr_array_new()};
  for (int f = 0; f < 2; f++) a.decks[f] = g_new0(Deck, n);
  const char *labels[] = {_("Создать"), _("Отмена")};
  GtkWidget *v;
  a.dialog = od_dialog_open(parent, _("Новая презентация"), _("Выберите формат слайдов и оформление. Текст, фигуры и картинки потом можно менять как угодно."), &v, labels, 2);
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  const char *formats[] = {"16:9", "4:3"};
  gtk_box_pack_start(GTK_BOX(row), label(_("Формат слайда"), "od-pn-cap"), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(row), od_segment_new(formats, 2, 0, format_picked, &a), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), row, FALSE, FALSE, 8);
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
  gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
  gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
  for (int i = 0; i < n; i++) {
    GtkWidget *c = card(&a, i);
    g_ptr_array_add(a.cards, c);
    gtk_grid_attach(GTK_GRID(grid), c, i % COLS, i / COLS, 1, 1);
  }
  gtk_box_pack_start(GTK_BOX(v), grid, FALSE, FALSE, 2);
  gtk_box_pack_start(GTK_BOX(v), label(_("Слайды внутри"), "od-pn-cap"), FALSE, FALSE, 8);
  a.strip = gtk_drawing_area_new();
  gtk_widget_set_size_request(a.strip, -1, 50);
  g_signal_connect(a.strip, "draw", G_CALLBACK(strip_draw), &a);
  gtk_box_pack_start(GTK_BOX(v), a.strip, FALSE, FALSE, 2);
  g_signal_connect(a.dialog, "key-press-event", G_CALLBACK(on_key), &a);
  gtk_widget_show_all(a.dialog);
  char *path = pdf_dialog_run(a.dialog) == 0 ? make_file(parent, &a) : NULL;
  gtk_widget_destroy(a.dialog);
  for (int f = 0; f < 2; f++) {
    for (int i = 0; i < n; i++) {
      Deck *d = &a.decks[f][i];
      if (d->big) cairo_surface_destroy(d->big);
      for (int k = 0; k < SLIDES; k++) if (d->small[k]) cairo_surface_destroy(d->small[k]);
      if (d->pres) sl_pres_free(d->pres);
    }
    g_free(a.decks[f]);
  }
  g_ptr_array_unref(a.cards);
  return path;
}

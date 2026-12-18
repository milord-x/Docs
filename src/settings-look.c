#include "settings.h"
#include "mode.h"
#include "outside.h"
#include "ai/net.h"
#include "pixel/figure.h"
#include "theme.h"
#include "ui.h"
#include <fontconfig/fontconfig.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  OdSettingsOps ops;
  GtkWidget *page, *flow, *swatches;
  GtkWidget *more, *city;
} Look;

static void said(Look *k, const char *key) { if (k->ops.apply) k->ops.apply(key, k->ops.data); }

typedef struct { Look *k; const char *key; const int *values; } Bind;

static void seg_set(int i, gpointer d) { Bind *b = d; od_setting_set_int(b->key, b->values[i]); said(b->k, b->key); }
static void drop_set(GtkWidget *w, int i, gpointer d) { seg_set(i, d); }
static void bool_set(GtkWidget *w, gboolean on, gpointer d) { Bind *b = d; od_setting_set_bool(b->key, on); said(b->k, b->key); }

static Bind *bind(Look *k, const char *key, const int *values) {
  Bind *b = g_new0(Bind, 1);
  *b = (Bind){k, key, values};
  return b;
}
static int index_of(const char *key, int def, const int *values, int n) {
  int v = od_setting_int(key, def), a = 0;
  for (int i = 0; i < n; i++) if (abs(values[i] - v) < abs(values[a] - v)) a = i;
  return a;
}

static GtkWidget *row_seg(Look *k, GtkWidget *g, const char *icon, const char *key, int def, const char *const *names, const int *values, int n, const char *title, const char *sub) {
  Bind *b = bind(k, key, values);
  GtkWidget *w = od_segment_new(names, n, index_of(key, def, values, n), seg_set, b);
  g_object_set_data_full(G_OBJECT(w), "od-bind", b, g_free);
  return od_set_row(g, od_icon_new(icon, 22), title, sub, w);
}

static void row_drop(Look *k, GtkWidget *g, const char *icon, const char *key, const int *percent, int n, const char *title, const char *sub) {
  Bind *b = bind(k, key, percent);
  char name[16][12];
  const char *names[16];
  for (int i = 0; i < n; i++) { g_snprintf(name[i], sizeof name[i], "%d%%", percent[i]); names[i] = name[i]; }
  GtkWidget *w = od_dropdown_new(names, n, index_of(key, 100, percent, n), drop_set, b);
  od_css(w, "od-soft");
  g_object_set_data_full(G_OBJECT(w), "od-bind", b, g_free);
  od_set_row(g, od_icon_new(icon, 22), title, sub, w);
}

static void row_bool(Look *k, GtkWidget *g, const char *icon, const char *key, gboolean def, const char *title, const char *sub) {
  Bind *b = bind(k, key, NULL);
  GtkWidget *w = od_switch_new(od_setting_bool(key, def), bool_set, b);
  g_object_set_data_full(G_OBJECT(w), "od-bind", b, g_free);
  od_set_row(g, od_icon_new(icon, 22), title, sub, w);
}

static void rgb(cairo_t *cr, guint32 c) { cairo_set_source_rgb(cr, (c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255.); }
static void slab(cairo_t *cr, double x, double y, double w, double h, double r, guint32 c) {
  r = MIN(r, MIN(w, h) / 2);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
  rgb(cr, c);
  cairo_fill(cr);
}

static gboolean mini_draw(GtkWidget *w, cairo_t *cr, gpointer data) {
  const OdTheme *t = data;
  double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), bar = 15, side = W * .2, ai = W * .27;
  guint32 accent = od_accent();
  slab(cr, 0, 0, W, H, 8, t->ramp[3]);
  cairo_save(cr);
  cairo_new_sub_path(cr);
  cairo_arc(cr, W - 8, 8, 7, -G_PI / 2, 0);
  cairo_arc(cr, W - 8, H - 8, 7, 0, G_PI / 2);
  cairo_arc(cr, 8, H - 8, 7, G_PI / 2, G_PI);
  cairo_arc(cr, 8, 8, 7, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
  cairo_clip(cr);
  slab(cr, 1, 1, W - 2, H - 2, 7, t->canvas);
  slab(cr, 1, 1, W - 2, bar, 7, t->ramp[0]);
  cairo_rectangle(cr, 1, 9, W - 2, bar - 8); rgb(cr, t->ramp[0]); cairo_fill(cr);
  for (int i = 0; i < 3; i++) slab(cr, 7 + i * 8, 6, 5, 5, 2, t->ramp[5]);
  slab(cr, W * .36, 5, W * .3, 7, 3, t->ramp[2]);
  slab(cr, W - 12, 6, 5, 5, 2, accent ? accent : t->ramp[8]);
  cairo_rectangle(cr, 1, bar + 1, side, H - bar - 8); rgb(cr, t->ramp[1]); cairo_fill(cr);
  for (int i = 0; i < 3; i++) slab(cr, 6, bar + 7 + i * 17, side - 10, 12, 2, i ? t->ramp[3] : t->ramp[5]);
  double px = side + 8, pw = W - side - ai - 20;
  cairo_rectangle(cr, px, bar + 8, pw, H - bar - 8); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
  slab(cr, px + 6, bar + 15, pw * .55, 4, 2, 0x23262b);
  for (int i = 0; i < 4; i++) slab(cr, px + 6, bar + 25 + i * 8, (pw - 12) * (i == 3 ? .6 : 1), 2.5, 1, 0xb4b8bf);
  slab(cr, W - ai - 5, bar + 6, ai, H - bar - 12, 5, t->ramp[1]);
  slab(cr, W - ai * .75, bar + 12, ai * .55, 7, 3, t->ramp[2]);
  for (int i = 0; i < 2; i++) slab(cr, W - ai, bar + 25 + i * 7, ai * (i ? .45 : .7), 2.5, 1, t->ramp[6]);
  slab(cr, W - 16, H - 17, 7, 7, 4, accent ? accent : t->ramp[8]);
  cairo_restore(cr);
  return FALSE;
}

static void mark_themes(Look *k) {
  int mode = od_setting_int("theme_mode", 0);
  char *day = od_setting_string("theme_light", "light"), *night = od_setting_string("theme_dark", "dark");
  GList *kids = gtk_container_get_children(GTK_CONTAINER(k->flow));
  for (GList *l = kids; l; l = l->next) {
    GtkWidget *b = gtk_bin_get_child(GTK_BIN(l->data)), *sign = g_object_get_data(G_OBJECT(b), "od-sign");
    const OdTheme *t = g_object_get_data(G_OBJECT(b), "od-theme");
    gboolean on = mode ? t == od_theme_find(t->light ? day : night) : t == od_theme();
    GtkStyleContext *c = gtk_widget_get_style_context(b);
    if (on) gtk_style_context_add_class(c, "od-on"); else gtk_style_context_remove_class(c, "od-on");
    od_icon_set_name(sign, mode ? t->light ? "sun" : "moon" : "check");
    gtk_widget_set_opacity(sign, on ? 1 : 0);
  }
  g_list_free(kids);
  g_free(day); g_free(night);
}

static void theme_pick(GtkWidget *b, Look *k) {
  const OdTheme *t = g_object_get_data(G_OBJECT(b), "od-theme");
  const char *key = od_setting_int("theme_mode", 0) ? t->light ? "theme_light" : "theme_dark" : "theme";
  od_setting_set_string(key, t->id);
  if (strcmp(key, "theme") == 0) od_setting_set_string(t->light ? "theme_light" : "theme_dark", t->id);
  said(k, key);
  mark_themes(k);
}

static void mode_set(int i, gpointer d) {
  Look *k = d;
  if (!i) od_setting_set_string("theme", od_theme()->id);
  od_setting_set_int("theme_mode", i);
  said(k, "theme_mode");
  mark_themes(k);
}

static void themes(Look *k) {
  int n;
  const OdTheme *t = od_themes(&n);
  k->flow = gtk_flow_box_new();
  gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(k->flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(k->flow), TRUE);
  gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(k->flow), 1);
  gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(k->flow), 4);
  gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(k->flow), 10);
  gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(k->flow), 10);
  for (int i = 0; i < n; i++) {
    GtkWidget *b = gtk_button_new(), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7), *da = gtk_drawing_area_new(), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    od_css(b, "od-theme");
    gtk_widget_set_size_request(da, 140, 88);
    g_signal_connect(da, "draw", G_CALLBACK(mini_draw), (gpointer)&t[i]);
    GtkWidget *l = gtk_label_new(_(t[i].name)), *sign = od_icon_new("check", 16);
    od_css(l, "od-set-name");
    gtk_box_pack_start(GTK_BOX(h), l, FALSE, FALSE, 2);
    gtk_box_pack_end(GTK_BOX(h), sign, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(v), da, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), h, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(b), v);
    g_object_set_data(G_OBJECT(b), "od-theme", (gpointer)&t[i]);
    g_object_set_data(G_OBJECT(b), "od-sign", sign);
    g_signal_connect(b, "clicked", G_CALLBACK(theme_pick), k);
    gtk_container_add(GTK_CONTAINER(k->flow), b);
  }
  gtk_box_pack_start(GTK_BOX(k->page), k->flow, FALSE, FALSE, 0);
  mark_themes(k);
}

static gboolean accent_draw(GtkWidget *w, cairo_t *cr, gpointer p) {
  int i = GPOINTER_TO_INT(p), on = od_setting_int("accent", 0) == i;
  double s = gtk_widget_get_allocated_width(w), m = s / 2;
  guint32 c = i ? od_accents[i] : od_theme_hex(0xffffff);
  gboolean hover = (gtk_widget_get_state_flags(gtk_widget_get_parent(w)) & GTK_STATE_FLAG_PRELIGHT) != 0;
  cairo_arc(cr, m, m, m - 5, 0, 2 * G_PI);
  rgb(cr, c);
  cairo_fill(cr);
  if (on || hover) {
    cairo_arc(cr, m, m, m - 1.5, 0, 2 * G_PI);
    od_src(cr, 1, on ? 1 : .35);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
  }
  return FALSE;
}

static void accent_pick(GtkWidget *b, Look *k) {
  od_setting_set_int("accent", GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "od-i")));
  said(k, "accent");
  gtk_widget_queue_draw(k->page);
}

static GtkWidget *accents(Look *k) {
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  for (int i = 0; od_accents[i] != G_MAXUINT32; i++) {
    GtkWidget *b = gtk_button_new(), *da = gtk_drawing_area_new();
    od_css(b, "od-bare");
    gtk_widget_set_size_request(da, 30, 30);
    g_signal_connect(da, "draw", G_CALLBACK(accent_draw), GINT_TO_POINTER(i));
    gtk_container_add(GTK_CONTAINER(b), da);
    g_object_set_data(G_OBJECT(b), "od-i", GINT_TO_POINTER(i));
    g_signal_connect(b, "clicked", G_CALLBACK(accent_pick), k);
    gtk_box_pack_start(GTK_BOX(h), b, FALSE, FALSE, 0);
  }
  return h;
}

typedef struct { Look *k; const char *key, *usual; gboolean mono; GtkWidget *button, *label, *pop, *list, *entry; guint idle; GList *todo; } Font;

static int by_name(gconstpointer a, gconstpointer b) { return g_utf8_collate(*(char **)a, *(char **)b); }

static GPtrArray *families(gboolean mono) {
  GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
  FcPattern *p = FcPatternCreate();
  FcLangSet *ls = FcLangSetCreate();
  FcLangSetAdd(ls, (const FcChar8 *)"ru");
  FcLangSetAdd(ls, (const FcChar8 *)"en");
  FcPatternAddLangSet(p, FC_LANG, ls);
  if (mono) FcPatternAddInteger(p, FC_SPACING, FC_MONO);
  FcObjectSet *o = FcObjectSetBuild(FC_FAMILY, NULL);
  FcFontSet *f = FcFontList(NULL, p, o);
  GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
  for (int i = 0; f && i < f->nfont; i++) {
    FcChar8 *n;
    if (FcPatternGetString(f->fonts[i], FC_FAMILY, 0, &n) != FcResultMatch || *n == '.' || strpbrk((char *)n, "\"\\;{}") || g_hash_table_contains(seen, n)) continue;
    char *s = g_strdup((char *)n);
    g_ptr_array_add(a, s);
    g_hash_table_add(seen, s);
  }
  g_hash_table_destroy(seen);
  if (f) FcFontSetDestroy(f);
  FcObjectSetDestroy(o);
  FcLangSetDestroy(ls);
  FcPatternDestroy(p);
  g_ptr_array_sort(a, by_name);
  return a;
}

static void own_face(GtkWidget *label, const char *family) {
  PangoAttrList *l = pango_attr_list_new();
  pango_attr_list_insert(l, pango_attr_family_new(family));
  gtk_label_set_attributes(GTK_LABEL(label), l);
  pango_attr_list_unref(l);
}

static void font_show(Font *f) {
  char *v = od_setting_string(f->key, "");
  gtk_label_set_text(GTK_LABEL(f->label), *v ? v : f->usual);
  if (*v) own_face(f->label, v); else gtk_label_set_attributes(GTK_LABEL(f->label), NULL);
  g_free(v);
}

static void font_pick(GtkWidget *row, Font *f) {
  const char *n = g_object_get_data(G_OBJECT(row), "od-family");
  od_setting_set_string(f->key, n ? n : "");
  font_show(f);
  said(f->k, f->key);
  gtk_popover_popdown(GTK_POPOVER(f->pop));
}

static gboolean font_more(gpointer d) {
  Font *f = d;
  for (int i = 0; i < 4 && f->todo; i++) {
    GtkWidget *l = f->todo->data;
    own_face(l, gtk_label_get_text(GTK_LABEL(l)));
    f->todo = g_list_delete_link(f->todo, f->todo);
  }
  if (f->todo) return G_SOURCE_CONTINUE;
  f->idle = 0;
  return G_SOURCE_REMOVE;
}

static void font_filter(GtkWidget *e, Font *f) {
  char *q = g_utf8_casefold(gtk_entry_get_text(GTK_ENTRY(e)), -1);
  GList *rows = gtk_container_get_children(GTK_CONTAINER(f->list));
  for (GList *l = rows; l; l = l->next) {
    const char *n = g_object_get_data(G_OBJECT(l->data), "od-family");
    char *c = g_utf8_casefold(n ? n : "", -1);
    gtk_widget_set_visible(l->data, !*q || strstr(c, q));
    g_free(c);
  }
  g_list_free(rows);
  g_free(q);
}

static void font_enter(GtkWidget *e, Font *f) {
  GList *rows = gtk_container_get_children(GTK_CONTAINER(f->list)), *l = rows;
  while (l && !gtk_widget_get_visible(l->data)) l = l->next;
  if (l) gtk_button_clicked(l->data);
  g_list_free(rows);
}

static void font_closed(GtkWidget *p, Font *f) {
  if (f->idle) g_source_remove(f->idle);
  f->idle = 0;
  g_clear_pointer(&f->todo, g_list_free);
  f->pop = NULL;
}

static GtkWidget *font_row(Font *f, const char *family, const char *now) {
  GtkWidget *b = gtk_button_new(), *l = gtk_label_new(family ? family : f->usual);
  od_css(b, "od-row");
  if (!strcmp(now, family ? family : "")) od_css(b, "od-current");
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
  gtk_container_add(GTK_CONTAINER(b), l);
  g_object_set_data_full(G_OBJECT(b), "od-family", g_strdup(family), g_free);
  g_signal_connect(b, "clicked", G_CALLBACK(font_pick), f);
  gtk_box_pack_start(GTK_BOX(f->list), b, FALSE, FALSE, 0);
  if (family) f->todo = g_list_append(f->todo, l);
  return b;
}

static void font_open(GtkWidget *b, Font *f) {
  char *now = od_setting_string(f->key, "");
  f->pop = od_popover_new(b);
  GtkWidget *box = od_popover_box(f->pop), *sw = gtk_scrolled_window_new(NULL, NULL);
  f->entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(f->entry), _("Найти шрифт"));
  g_signal_connect(f->entry, "changed", G_CALLBACK(font_filter), f);
  g_signal_connect(f->entry, "activate", G_CALLBACK(font_enter), f);
  gtk_widget_set_margin_bottom(f->entry, 4);
  gtk_box_pack_start(GTK_BOX(box), f->entry, FALSE, FALSE, 0);
  f->list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  font_row(f, NULL, now);
  GPtrArray *a = families(f->mono);
  for (guint i = 0; i < a->len; i++) font_row(f, a->pdata[i], now);
  g_ptr_array_unref(a);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request(sw, od_ui(260), od_ui(290));
  od_css(sw, "od-menu-scroll");
  gtk_container_add(GTK_CONTAINER(sw), f->list);
  gtk_box_pack_start(GTK_BOX(box), od_fog_wrap(sw, 0x101010, OD_FOG_TOP | OD_FOG_BOTTOM), TRUE, TRUE, 0);
  gtk_widget_show_all(box);
  g_signal_connect(f->pop, "closed", G_CALLBACK(font_closed), f);
  od_popover_once(f->pop);
  f->idle = g_idle_add_full(G_PRIORITY_LOW, font_more, f, NULL);
  gtk_popover_popup(GTK_POPOVER(f->pop));
  gtk_widget_grab_focus(f->entry);
  g_free(now);
}

static void font_free(gpointer p) { Font *f = p; if (f->idle) g_source_remove(f->idle); g_list_free(f->todo); g_free(f); }

static void row_font(Look *k, GtkWidget *g, const char *icon, const char *key, const char *usual, gboolean mono, const char *title, const char *sub) {
  Font *f = g_new0(Font, 1);
  *f = (Font){.k = k, .key = key, .usual = usual, .mono = mono};
  f->button = od_button_new(NULL, 0);
  od_css(f->button, "od-soft");
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  f->label = gtk_label_new(NULL);
  gtk_label_set_ellipsize(GTK_LABEL(f->label), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(f->label), 22);
  gtk_box_pack_start(GTK_BOX(h), f->label, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(h), od_icon_new("chevron-down", 14), FALSE, FALSE, 0);
  GtkWidget *old = gtk_bin_get_child(GTK_BIN(f->button));
  if (old) gtk_container_remove(GTK_CONTAINER(f->button), old);
  gtk_container_add(GTK_CONTAINER(f->button), h);
  g_object_set_data_full(G_OBJECT(f->button), "od-font", f, font_free);
  g_signal_connect(f->button, "clicked", G_CALLBACK(font_open), f);
  font_show(f);
  od_set_row(g, od_icon_new(icon, 22), title, sub, f->button);
}

static void pixels_switched(GtkWidget *sw, gboolean on, gpointer data) {
  od_setting_set_bool("pixels", on);
  if (on != od_pixels_on()) od_restart_ask(sw, "pixels", od_pixels_on);
}

static void city_show(Look *k) {
  char *c = od_outside_city();
  gtk_label_set_text(GTK_LABEL(k->city), *c ? c : _("Выбрать"));
  g_free(c);
}

static void outside_switched(GtkWidget *sw, gboolean on, gpointer data) {
  Look *k = data;
  char *c = od_outside_city();
  if (on && !*c && !od_settings_city(sw)) { od_switch_set(sw, FALSE); on = FALSE; }
  g_free(c);
  od_setting_set_bool("outside", on);
  if (on && od_net_offline())
    od_toast(sw, od_outside_remembered() ? _("Нет сети. За окном погода из прошлого раза, свежая придёт с интернетом.")
                                         : _("Нет сети. Погода появится, когда компьютер подключится к интернету."));
  city_show(k);
  gtk_revealer_set_reveal_child(GTK_REVEALER(k->more), on);
  said(k, "outside");
}

static void city_clicked(GtkWidget *b, Look *k) { if (od_settings_city(b)) { city_show(k); said(k, "outside_place"); } }

static void outside(Look *k, GtkWidget *g) {
  static const int units[] = {0, 1, 2};
  gboolean on = od_outside_on();
  od_set_row(g, od_icon_new("cloud-rain", 22), _("Погода и время за окном"), _("Настоящая погода и свет вашего города. Раз в 15 минут Docs узнаёт погоду у Open-Meteo: передаётся только примерное место города."), od_switch_new(on, outside_switched, k));
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *b = od_button_new(NULL, 0), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *old = gtk_bin_get_child(GTK_BIN(b));
  od_css(box, "od-set-rows");
  od_css(box, "od-set-sub");
  od_css(b, "od-soft");
  k->city = gtk_label_new(NULL);
  gtk_label_set_ellipsize(GTK_LABEL(k->city), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(k->city), 22);
  gtk_box_pack_start(GTK_BOX(h), k->city, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(h), od_icon_new("pencil", 14), FALSE, FALSE, 0);
  if (old) gtk_container_remove(GTK_CONTAINER(b), old);
  gtk_container_add(GTK_CONTAINER(b), h);
  g_signal_connect(b, "clicked", G_CALLBACK(city_clicked), k);
  city_show(k);
  od_set_row(box, od_icon_new("map-pin", 22), _("Город"), _("По нему идут рассвет, закат и погода"), b);
  const char *names[] = {_("Нет"), "°C", "°F"};
  row_seg(k, box, "temperature", "outside_degrees", 0, names, units, 3, _("Температура"), _("Маленькие цифры в углу окна"));
  k->more = gtk_revealer_new();
  gtk_revealer_set_transition_type(GTK_REVEALER(k->more), GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
  gtk_revealer_set_transition_duration(GTK_REVEALER(k->more), 220);
  gtk_container_add(GTK_CONTAINER(k->more), box);
  gtk_revealer_set_reveal_child(GTK_REVEALER(k->more), on);
  gtk_box_pack_start(GTK_BOX(g), k->more, FALSE, FALSE, 0);
}

static gboolean rebuilt(gpointer page) {
  Look *k = g_object_get_data(G_OBJECT(page), "od-look");
  if (k) od_settings_rebuild(page, "look");
  return G_SOURCE_REMOVE;
}

static void reset(GtkWidget *b, Look *k) {
  static const char *const num[][2] = {{"accent", "0"}, {"theme_mode", "0"}, {"ui_scale", "100"}, {"text_size", "100"}, {"density", "100"}, {"doc_size", "100"}, {"doc_lines", "1"}, {"doc_width", "1"}, {"page_tint", "0"}, {"night", "0"}};
  const char *const str[][2] = {{"theme", od_theme_default()}, {"theme_light", "light"}, {"theme_dark", "dark"}, {"ui_font", ""}, {"doc_font", ""}, {"mono_font", ""}};
  for (guint i = 0; i < G_N_ELEMENTS(num); i++) od_setting_set_int(num[i][0], atoi(num[i][1]));
  for (guint i = 0; i < G_N_ELEMENTS(str); i++) od_setting_set_string(str[i][0], str[i][1]);
  said(k, "theme");
  g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, rebuilt, g_object_ref(k->page), g_object_unref);
}

GtkWidget *od_settings_look_new(const OdSettingsOps *ops) {
  static const int size[] = {60, 70, 80, 90, 100, 110, 125, 150, 175, 200}, text[] = {70, 80, 90, 100, 110, 120, 135, 150}, read[] = {80, 90, 100, 115, 130, 150, 175, 200};
  static const int air[] = {85, 100, 120}, three[] = {0, 1, 2}, four[] = {0, 1, 2, 3};
  Look *k = g_new0(Look, 1);
  k->ops = *ops;
  GtkWidget *p = k->page = od_set_page(NULL, NULL), *g;
  g_object_set_data_full(G_OBJECT(p), "od-look", k, g_free);
  gtk_box_pack_start(GTK_BOX(p), od_set_headline(_("Внешний вид"), _("Всё меняется сразу. Документы при сохранении остаются прежними."), OD_FIG_PALETTE), FALSE, FALSE, 0);

  od_set_head(p, _("Тема"));
  themes(k);
  g = od_set_group(p, NULL);
  const char *modes[] = {_("Одна"), _("Как в системе"), _("День и ночь")};
  od_set_row(g, od_icon_new("sun", 22), _("Когда менять"), _("«Как в системе» и «День и ночь» берут одну светлую и одну тёмную тему: отметьте обе. Ночь наступает с заходом солнца."), od_segment_new(modes, 3, CLAMP(od_setting_int("theme_mode", 0), 0, 2), mode_set, k));
  od_set_row(g, od_icon_new("bucket-droplet", 22), _("Акцент"), _("Кнопки, переключатели и выбранное"), accents(k));

  g = od_set_group(p, _("Размер и шрифт"));
  row_drop(k, g, "zoom-in", "ui_scale", size, 10, _("Масштаб интерфейса"), _("Кнопки, значки и текст вместе"));
  row_drop(k, g, "text-size", "text_size", text, 8, _("Размер текста"), _("Только надписи меню, панелей и настроек"));
  row_font(k, g, "typography", "ui_font", _("Как в системе"), FALSE, _("Шрифт интерфейса"), _("Показаны шрифты, где есть русские и английские буквы"));
  const char *airs[] = {_("Плотно"), _("Обычно"), _("Просторно")};
  row_seg(k, g, "line-height", "density", 100, airs, air, 3, _("Плотность"), _("Отступы вокруг кнопок и строк"));

  g = od_set_group(p, _("Чтение"));
  const char *tints[] = {_("Белые"), _("Тёплые"), _("Сепия")};
  row_seg(k, g, "file-text", "page_tint", 0, tints, three, 3, _("Цвет страниц"), _("Для PDF, DjVu и книг. Файл не меняется."));
  const char *ni[] = {_("Выкл."), _("Книги"), _("Все страницы")};
  row_seg(k, g, "moon", "night", 0, ni, three, 3, _("Тёмные страницы"), _("Светлый текст на тёмном для PDF, DjVu и книг. Файл не меняется."));
  row_font(k, g, "letter-t", "doc_font", "Noto Sans", FALSE, _("Шрифт заметок"), _("Markdown и простой текст"));
  row_font(k, g, "code", "mono_font", "JetBrains Mono", TRUE, _("Шрифт кода"), _("Исходный текст и блоки кода"));
  row_drop(k, g, "text-size", "doc_size", read, 8, _("Размер текста заметок"), NULL);
  const char *lines[] = {_("Плотно"), _("Обычно"), _("Просторно")}, *widths[] = {_("Узкая"), _("Обычная"), _("Широкая"), _("Во всё окно")};
  row_seg(k, g, "line-height", "doc_lines", 1, lines, three, 3, _("Расстояние между строками"), NULL);
  row_seg(k, g, "arrows-horizontal", "doc_width", 1, widths, four, 4, _("Ширина колонки"), NULL);

  g = od_set_group(p, _("Окно"));
  row_bool(k, g, "sparkles", "animations", TRUE, _("Анимации"), _("Плавная прокрутка, движение иконок и появление текста"));
  row_bool(k, g, "message-circle", "hints", TRUE, _("Подсказки у кнопок"), _("Название, клавиша и пара слов, когда курсор задержался на кнопке"));
  row_bool(k, g, "separator-horizontal", "statusbar", TRUE, _("Строка состояния"), _("Размер файла, слова и выделение внизу окна"));

  g = od_set_group(p, _("Косметика"));
  od_set_row(g, od_icon_new("palette", 22), _("Пиксельное оформление"), _("Офис на главной, Листик, заставка и фигурки. Если выключить, останется строгий вид, а у ИИ будет звезда."), od_switch_new(od_setting_bool("pixels", TRUE), pixels_switched, k));
  if (od_pixels_on()) {
    outside(k, g);
    row_bool(k, g, "snowflake", "holidays", TRUE, _("Праздничное настроение"), _("Новогоднее, хеллоуинское и Наурыз: в его дни внизу главной появится шанырак"));
    row_bool(k, g, "plane", "passing", TRUE, _("Жизнь за окном"), _("Самолёты, воздушные шары, птицы на подоконнике, листопад и светлячки"));
    static const int busy[] = {0, 1, 2};
    const char *moods[] = {_("Спокойный"), _("Обычный"), _("Непоседа")};
    row_seg(k, g, "run", "listik", 1, moods, busy, 3, _("Характер Листика"), _("Как часто он находит себе занятие"));
    row_bool(k, g, "mood-smile", "reactions", TRUE, _("Реакции Листика"), _("Выглядывает и радуется, когда документ сохранён"));
  }

  g = od_set_group(p, NULL);
  GtkWidget *b = od_button_new_with_label("rotate", _("Вернуть"));
  od_css(b, "od-soft");
  g_signal_connect(b, "clicked", G_CALLBACK(reset), k);
  od_set_row(g, od_icon_new("history", 22), _("Исходный вид"), _("Светлая или тёмная тема, как в системе, обычный размер и шрифты. Косметика останется как есть."), b);
  return p;
}

#include "platform/platform.h"
#include "theme.h"
#include "i18n.h"
#include "ui.h"
#include "hint.h"
#include "pixel/figure.h"
#include "pixel/px.h"
#include "iconmotion.h"
#include <librsvg/rsvg.h>
#include <math.h>
#include <string.h>

double od_ease_out_cubic(double t) { t = CLAMP(t, 0, 1); t = 1 - t; return 1 - t * t * t; }
double od_ease_in_out(double t) { t = CLAMP(t, 0, 1); return t * t * (3 - 2 * t); }

gboolean od_animations_enabled(GtkWidget *widget) {
  gboolean enabled = TRUE;
  g_object_get(widget ? gtk_widget_get_settings(widget) : gtk_settings_get_default(),
               "gtk-enable-animations", &enabled, NULL);
  return enabled;
}

static GHashTable *svg_cache;

static RsvgHandle *icon_handle(const char *name, const GdkRGBA *c) {
  if (!svg_cache) svg_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
  char key[160];
  g_snprintf(key, sizeof key, "%s|%02x%02x%02x", name, (int)(c->red * 255), (int)(c->green * 255), (int)(c->blue * 255));
  RsvgHandle *h = g_hash_table_lookup(svg_cache, key);
  if (h) return h;
  char *path = g_strdup_printf("/docs/icons/%s.svg", name);
  GBytes *bytes = g_resources_lookup_data(path, 0, NULL);
  g_free(path);
  if (!bytes) {
    bytes = g_resources_lookup_data("/docs/icons/file.svg", 0, NULL);
    if (!bytes) return NULL;
  }
  h = rsvg_handle_new_from_data(g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes), NULL);
  g_bytes_unref(bytes);
  if (!h) return NULL;
  char css[96];
  g_snprintf(css, sizeof css, "svg{color:#%02x%02x%02x}", (int)(c->red * 255), (int)(c->green * 255), (int)(c->blue * 255));
  rsvg_handle_set_stylesheet(h, (const guint8 *)css, strlen(css), NULL);
  g_hash_table_insert(svg_cache, g_strdup(key), h);
  return h;
}

#define OD_TYPE_ICON (od_icon_get_type())
G_DECLARE_FINAL_TYPE(OdIcon, od_icon, OD, ICON, GtkWidget)

struct _OdIcon {
  GtkWidget parent;
  char *name;
  int size;
  OdArt *art;
  OdArtPlay play;
  double press, press_target;
  gint64 last;
  guint tick;
  GtkWidget *owner;
};

G_DEFINE_TYPE(OdIcon, od_icon, GTK_TYPE_WIDGET)

static void icon_get_pref(GtkWidget *w, GtkOrientation o, int *min, int *nat, int *mb, int *nb) {
  OdIcon *self = OD_ICON(w);
  *min = *nat = od_ui(self->size);
  if (mb) *mb = -1;
  if (nb) *nb = -1;
}
static void icon_pref_w(GtkWidget *w, int *a, int *b) { icon_get_pref(w, GTK_ORIENTATION_HORIZONTAL, a, b, NULL, NULL); }
static void icon_pref_h(GtkWidget *w, int *a, int *b) { icon_get_pref(w, GTK_ORIENTATION_VERTICAL, a, b, NULL, NULL); }

static gboolean icon_draw(GtkWidget *w, cairo_t *cr) {
  OdIcon *self = OD_ICON(w);
  GtkStyleContext *sc = gtk_widget_get_style_context(w);
  GdkRGBA fg;
  gtk_style_context_get_color(sc, gtk_widget_get_state_flags(w), &fg);
  RsvgHandle *h = icon_handle(self->name, &fg);
  if (!h) return FALSE;
  int aw = gtk_widget_get_allocated_width(w), ah = gtk_widget_get_allocated_height(w);
  double s = od_ui(self->size);
  double v[OD_ART_TRACKS];
  gboolean rest = !self->art || od_art_pose(self->art, &self->play, g_get_monotonic_time(), v);
  cairo_save(cr);
  cairo_translate(cr, aw / 2.0 - s / 2, ah / 2.0 - s / 2);
  if (rest && self->press <= 0) {
    RsvgRectangle vp = {0, 0, s, s};
    rsvg_handle_render_document(h, cr, &vp, NULL);
  } else if (self->art) {
    od_art_render(self->art, cr, s, &fg, v, self->press, h);
  }
  cairo_restore(cr);
  return FALSE;
}

static gboolean icon_tick(GtkWidget *w, GdkFrameClock *clock, gpointer data) {
  OdIcon *self = OD_ICON(w);
  gint64 now = gdk_frame_clock_get_frame_time(clock);
  double dt = self->last ? (now - self->last) / 1e6 : 0.016;
  self->last = now;
  if (self->press < self->press_target) self->press = MIN(self->press_target, self->press + dt / 0.10);
  else self->press = MAX(self->press_target, self->press - dt / 0.16);
  gtk_widget_queue_draw(w);
  gboolean busy = self->press != self->press_target || (self->art && od_art_busy(self->art, &self->play, g_get_monotonic_time()));
  if (!busy) { self->tick = 0; self->last = 0; return G_SOURCE_REMOVE; }
  return G_SOURCE_CONTINUE;
}

static void icon_kick(OdIcon *self) {
  if (!od_animations_enabled(GTK_WIDGET(self))) {
    od_art_reset(&self->play);
    self->press = self->press_target = 0;
    gtk_widget_queue_draw(GTK_WIDGET(self));
    return;
  }
  if (!self->tick && gtk_widget_get_mapped(GTK_WIDGET(self)))
    self->tick = gtk_widget_add_tick_callback(GTK_WIDGET(self), icon_tick, NULL, NULL);
}

static void owner_state(GtkWidget *owner, GtkStateFlags old, OdIcon *self) {
  GtkStateFlags st = gtk_widget_get_state_flags(owner);
  gboolean hov = (st & GTK_STATE_FLAG_PRELIGHT) && gtk_widget_is_sensitive(owner);
  gboolean act = (st & GTK_STATE_FLAG_ACTIVE) != 0 && !(GTK_IS_TOGGLE_BUTTON(owner) && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(owner)) && !(old & GTK_STATE_FLAG_PRELIGHT));
  if (self->art && gtk_widget_get_mapped(GTK_WIDGET(self))) od_art_hover(self->art, &self->play, hov, g_get_monotonic_time());
  self->press_target = (act && hov) ? 1 : 0;
  icon_kick(self);
}

static void owner_clicked(GtkWidget *owner, OdIcon *self) { od_icon_play(GTK_WIDGET(self)); }

static void icon_unmap(GtkWidget *w) {
  OdIcon *self = OD_ICON(w);
  if (self->tick) { gtk_widget_remove_tick_callback(w, self->tick); self->tick = 0; }
  self->press = self->press_target = 0;
  self->last = 0;
  od_art_reset(&self->play);
  GTK_WIDGET_CLASS(od_icon_parent_class)->unmap(w);
}

static void icon_finalize(GObject *o) {
  g_free(OD_ICON(o)->name);
  G_OBJECT_CLASS(od_icon_parent_class)->finalize(o);
}

static void od_icon_class_init(OdIconClass *k) {
  GtkWidgetClass *wc = GTK_WIDGET_CLASS(k);
  wc->draw = icon_draw;
  wc->get_preferred_width = icon_pref_w;
  wc->get_preferred_height = icon_pref_h;
  wc->unmap = icon_unmap;
  G_OBJECT_CLASS(k)->finalize = icon_finalize;
  gtk_widget_class_set_css_name(wc, "odicon");
}
static void icon_hue(GtkWidget *w, const char *n) {
  static const struct { const char *css, *names; } hue[] = {
    {"od-blue", " link external-link photo photo-plus movie text-plus arrows-split arrow-merge filter eye layout-columns file-export "},
    {"od-green", " table table-plus row-insert-top row-insert-bottom column-insert-left column-insert-right chart-bar list-check checks square-plus copy-plus template file-plus player-play "},
    {"od-yellow", " highlight note notes message-circle math-function shape sitemap wand bulb percentage sort-ascending sort-descending sort-ascending-letters sort-descending-letters "},
    {"od-red", " trash row-remove column-remove clear-formatting eraser page-break x "}};
  GtkStyleContext *c = gtk_widget_get_style_context(w);
  char key[64];
  g_snprintf(key, sizeof key, " %s ", n);
  for (guint i = 0; i < G_N_ELEMENTS(hue); i++)
    if (strstr(hue[i].names, key)) gtk_style_context_add_class(c, hue[i].css); else gtk_style_context_remove_class(c, hue[i].css);
}

static void od_icon_init(OdIcon *self) { gtk_widget_set_has_window(GTK_WIDGET(self), FALSE); }

GtkWidget *od_icon_new(const char *name, int size) {
  OdIcon *self = g_object_new(OD_TYPE_ICON, NULL);
  self->name = g_strdup(name);
  self->size = size;
  self->art = od_art_get(name);
  icon_hue(GTK_WIDGET(self), name);
  gtk_widget_set_halign(GTK_WIDGET(self), GTK_ALIGN_CENTER);
  gtk_widget_set_valign(GTK_WIDGET(self), GTK_ALIGN_CENTER);
  return GTK_WIDGET(self);
}

void od_icon_set_name(GtkWidget *icon, const char *name) {
  OdIcon *self = OD_ICON(icon);
  if (!g_strcmp0(self->name, name)) return;
  g_free(self->name);
  self->name = g_strdup(name);
  self->art = od_art_get(name);
  od_art_reset(&self->play);
  icon_hue(icon, name);
  gtk_widget_queue_draw(icon);
}

void od_icon_play(GtkWidget *icon) {
  OdIcon *self = OD_ICON(icon);
  if (self->art && gtk_widget_get_mapped(icon) && od_animations_enabled(icon)) od_art_play(self->art, &self->play, g_get_monotonic_time());
  icon_kick(self);
}

static void icon_attach(GtkWidget *button, GtkWidget *icon) {
  OdIcon *self = OD_ICON(icon);
  self->owner = button;
  g_signal_connect_object(button, "state-flags-changed", G_CALLBACK(owner_state), icon, 0);
  g_signal_connect_object(button, "clicked", G_CALLBACK(owner_clicked), icon, 0);
  g_object_set_data(G_OBJECT(button), "od-icon", icon);
}

static GtkWidget *button_setup(GtkWidget *b, const char *icon, int size) {
  gtk_widget_set_can_focus(b, FALSE);
  gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
  gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-btn");
  if (icon) {
    GtkWidget *i = od_icon_new(icon, size);
    gtk_container_add(GTK_CONTAINER(b), i);
    icon_attach(b, i);
  }
  gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
  return b;
}

static GtkWidget *hinted(GtkWidget *b, const char *icon, const char *file) { if (icon) od_hint_auto(b, icon, file); return b; }
GtkWidget *od_button_new_at(const char *icon, int size, const char *file) { return hinted(button_setup(gtk_button_new(), icon, size), icon, file); }
GtkWidget *od_toggle_new_at(const char *icon, int size, const char *file) { return hinted(button_setup(gtk_toggle_button_new(), icon, size), icon, file); }
const char *od_icon_get_name(GtkWidget *icon) { return OD_IS_ICON(icon) ? OD_ICON(icon)->name : NULL; }

GtkWidget *od_button_get_icon(GtkWidget *button) { return g_object_get_data(G_OBJECT(button), "od-icon"); }

static GtkWidget *labeled(GtkWidget *b, const char *icon, const char *label);

GtkWidget *od_toggle_new_with_label(const char *icon, const char *label) {
  return labeled(button_setup(gtk_toggle_button_new(), NULL, 0), icon, label);
}

GtkWidget *od_button_new_with_label(const char *icon, const char *label) {
  return labeled(button_setup(gtk_button_new(), NULL, 0), icon, label);
}

static GtkWidget *labeled(GtkWidget *b, const char *icon, const char *label) {
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
  if (icon) {
    GtkWidget *i = od_icon_new(icon, OD_ICON_EDIT);
    gtk_box_pack_start(GTK_BOX(box), i, FALSE, FALSE, 0);
    icon_attach(b, i);
  }
  GtkWidget *l = gtk_label_new(label);
  gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(b), box);
  gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-labeled");
  return b;
}

GtkWidget *od_primary_button_new(const char *label) {
  GtkWidget *b = gtk_button_new_with_label(label);
  gtk_widget_set_can_focus(b, FALSE);
  gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-primary");
  gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
  return b;
}

GtkWidget *od_separator_new(void) {
  GtkWidget *s = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
  gtk_style_context_add_class(gtk_widget_get_style_context(s), "od-sep");
  return s;
}

static void popover_gone(GtkWidget *p, GtkWidget *b) {
  if (g_object_get_data(G_OBJECT(b), "od-popover") == p) g_object_set_data(G_OBJECT(b), "od-popover", NULL);
  g_object_unref(b);
}

GtkWidget *od_popover_new(GtkWidget *relative_to) {
  GtkWidget *p = gtk_popover_new(relative_to);
  if (relative_to) {
    g_object_set_data(G_OBJECT(relative_to), "od-popover", p);
    g_signal_connect(p, "destroy", G_CALLBACK(popover_gone), g_object_ref(relative_to));
  }
  gtk_style_context_add_class(gtk_widget_get_style_context(p), "od-popover");
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_container_add(GTK_CONTAINER(p), box);
  gtk_widget_show(box);
  g_object_set_data(G_OBJECT(p), "od-box", box);
  return p;
}

GtkWidget *od_popover_box(GtkWidget *popover) { return g_object_get_data(G_OBJECT(popover), "od-box"); }

static gboolean popover_end(gpointer p) { gtk_widget_destroy(p); return G_SOURCE_REMOVE; }
static void popover_over(GtkWidget *p, gpointer d) { g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, popover_end, g_object_ref(p), g_object_unref); }
void od_popover_once(GtkWidget *p) { g_signal_connect(p, "closed", G_CALLBACK(popover_over), NULL); }

GtkWidget *od_menu_row_new(const char *icon, const char *label, const char *accel) {
  GtkWidget *b = gtk_button_new();
  gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
  gtk_widget_set_can_focus(b, FALSE);
  gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-row");
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  if (icon) {
    GtkWidget *i = od_icon_new(icon, 18);
    gtk_box_pack_start(GTK_BOX(box), i, FALSE, FALSE, 0);
    icon_attach(b, i);
  }
  GtkWidget *l = gtk_label_new(label);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_box_pack_start(GTK_BOX(box), l, TRUE, TRUE, 0);
  if (accel) {
    char *shown = od_keys_text(accel);
    GtkWidget *a = gtk_label_new(shown);
    g_free(shown);
    gtk_style_context_add_class(gtk_widget_get_style_context(a), "od-accel");
    gtk_box_pack_end(GTK_BOX(box), a, FALSE, FALSE, 0);
  }
  gtk_container_add(GTK_CONTAINER(b), box);
  gtk_widget_show_all(b);
  return b;
}

static void row_close(GtkWidget *row, GtkWidget *popover) { gtk_popover_popdown(GTK_POPOVER(popover)); }

void od_popover_add_row(GtkWidget *popover, GtkWidget *row, GCallback cb, gpointer data) {
  gtk_box_pack_start(GTK_BOX(od_popover_box(popover)), row, FALSE, FALSE, 0);
  g_signal_connect(row, "clicked", G_CALLBACK(row_close), popover);
  if (cb) g_signal_connect(row, "clicked", cb, data);
  gtk_widget_show(row);
}

void od_popover_add_separator(GtkWidget *popover) {
  GtkWidget *s = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_box_pack_start(GTK_BOX(od_popover_box(popover)), s, FALSE, FALSE, 0);
  gtk_widget_show(s);
}

static void menu_button_clicked(GtkWidget *b, GtkWidget *popover) { gtk_popover_popup(GTK_POPOVER(popover)); }

GtkWidget *od_menu_button_new(const char *icon, const char *label, GtkWidget **popover_out) {
  GtkWidget *b = label ? od_button_new_with_label(icon, label) : od_button_new(icon, OD_ICON_TOOLBAR);
  GtkWidget *p = od_popover_new(b);
  g_signal_connect(b, "clicked", G_CALLBACK(menu_button_clicked), p);
  if (popover_out) *popover_out = p;
  return b;
}

typedef struct {
  GtkWidget *button, *label, *popover;
  char **items;
  int n, active;
  OdDropdownCb cb;
  gpointer data;
} Dropdown;

static void dropdown_free(gpointer p) {
  Dropdown *d = p;
  g_strfreev(d->items);
  g_free(d);
}

static void dropdown_pick(GtkWidget *row, Dropdown *d) {
  int i = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "od-index"));
  od_dropdown_set_active(d->button, i);
  if (d->cb) d->cb(d->button, i, d->data);
}

static void dropdown_open(GtkWidget *b, Dropdown *d) {
  GList *rows = gtk_container_get_children(GTK_CONTAINER(od_popover_box(d->popover)));
  for (GList *l = rows; l; l = l->next) {
    int i = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(l->data), "od-index"));
    GtkStyleContext *sc = gtk_widget_get_style_context(l->data);
    if (i == d->active) gtk_style_context_add_class(sc, "od-current");
    else gtk_style_context_remove_class(sc, "od-current");
  }
  g_list_free(rows);
  gtk_popover_popup(GTK_POPOVER(d->popover));
}

GtkWidget *od_dropdown_new(const char *const *items, int n_items, int active, OdDropdownCb cb, gpointer data) {
  Dropdown *d = g_new0(Dropdown, 1);
  d->n = n_items;
  d->items = g_new0(char *, n_items + 1);
  for (int i = 0; i < n_items; i++) d->items[i] = g_strdup(items[i]);
  d->cb = cb;
  d->data = data;
  d->button = button_setup(gtk_button_new(), NULL, 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(d->button), "od-dropdown");
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  d->label = gtk_label_new("");
  gtk_label_set_xalign(GTK_LABEL(d->label), 0);
  gtk_label_set_ellipsize(GTK_LABEL(d->label), PANGO_ELLIPSIZE_END);
  gtk_box_pack_start(GTK_BOX(box), d->label, TRUE, TRUE, 0);
  GtkWidget *chev = od_icon_new("chevron-down", 14);
  gtk_box_pack_end(GTK_BOX(box), chev, FALSE, FALSE, 0);
  icon_attach(d->button, chev);
  gtk_container_add(GTK_CONTAINER(d->button), box);
  d->popover = od_popover_new(d->button);
  for (int i = 0; i < n_items; i++) {
    GtkWidget *row = od_menu_row_new(NULL, items[i], NULL);
    g_object_set_data(G_OBJECT(row), "od-index", GINT_TO_POINTER(i));
    od_popover_add_row(d->popover, row, G_CALLBACK(dropdown_pick), d);
  }
  g_signal_connect(d->button, "clicked", G_CALLBACK(dropdown_open), d);
  g_object_set_data_full(G_OBJECT(d->button), "od-dropdown", d, dropdown_free);
  od_dropdown_set_active(d->button, active);
  gtk_widget_show_all(d->button);
  return d->button;
}

void od_dropdown_set_active(GtkWidget *dropdown, int index) {
  Dropdown *d = g_object_get_data(G_OBJECT(dropdown), "od-dropdown");
  if (!d) return;
  d->active = index;
  gtk_label_set_text(GTK_LABEL(d->label), index >= 0 && index < d->n ? d->items[index] : "");
}

int od_dropdown_get_active(GtkWidget *dropdown) {
  Dropdown *d = g_object_get_data(G_OBJECT(dropdown), "od-dropdown");
  return d ? d->active : -1;
}

void od_dropdown_set_text(GtkWidget *dropdown, const char *text) {
  Dropdown *d = g_object_get_data(G_OBJECT(dropdown), "od-dropdown");
  if (!d) return;
  d->active = -1;
  gtk_label_set_text(GTK_LABEL(d->label), text);
}

typedef struct {
  GtkWidget *box, *entry;
  double value, min, max;
  OdStepperCb cb;
  gpointer data;
} Stepper;

static void stepper_show(Stepper *s) {
  char buf[32];
  if (fabs(s->value - round(s->value)) < 0.01) g_snprintf(buf, sizeof buf, "%d", (int)round(s->value));
  else g_snprintf(buf, sizeof buf, "%.1f", s->value);
  gtk_entry_set_text(GTK_ENTRY(s->entry), buf);
}

static void stepper_emit(Stepper *s, double v) {
  s->value = CLAMP(v, s->min, s->max);
  stepper_show(s);
  if (s->cb) s->cb(s->box, s->value, s->data);
}

static void stepper_minus(GtkWidget *b, Stepper *s) { stepper_emit(s, s->value - 1); }
static void stepper_plus(GtkWidget *b, Stepper *s) { stepper_emit(s, s->value + 1); }
static void stepper_activate(GtkWidget *e, Stepper *s) {
  double v = g_ascii_strtod(gtk_entry_get_text(GTK_ENTRY(e)), NULL);
  if (v > 0) stepper_emit(s, v); else stepper_show(s);
}

GtkWidget *od_stepper_new(double value, double min, double max, OdStepperCb cb, gpointer data) {
  Stepper *s = g_new0(Stepper, 1);
  s->value = value; s->min = min; s->max = max; s->cb = cb; s->data = data;
  s->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->box), "od-stepper");
  gtk_widget_set_valign(s->box, GTK_ALIGN_CENTER);
  GtkWidget *minus = od_button_new("minus", 16);
  GtkWidget *plus = od_button_new("plus", 16);
  s->entry = gtk_entry_new();
  gtk_entry_set_width_chars(GTK_ENTRY(s->entry), 3);
  gtk_entry_set_max_width_chars(GTK_ENTRY(s->entry), 4);
  gtk_entry_set_alignment(GTK_ENTRY(s->entry), 0.5);
  gtk_widget_set_valign(s->entry, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(s->box), minus, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(s->box), s->entry, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(s->box), plus, FALSE, FALSE, 0);
  g_signal_connect(minus, "clicked", G_CALLBACK(stepper_minus), s);
  g_signal_connect(plus, "clicked", G_CALLBACK(stepper_plus), s);
  g_signal_connect(s->entry, "activate", G_CALLBACK(stepper_activate), s);
  g_object_set_data_full(G_OBJECT(s->box), "od-stepper", s, g_free);
  stepper_show(s);
  gtk_widget_show_all(s->box);
  return s->box;
}

void od_stepper_set_value(GtkWidget *stepper, double value) {
  Stepper *s = g_object_get_data(G_OBJECT(stepper), "od-stepper");
  if (!s || gtk_widget_has_focus(s->entry)) return;
  s->value = value;
  stepper_show(s);
}

double od_stepper_get_value(GtkWidget *stepper) {
  Stepper *s = g_object_get_data(G_OBJECT(stepper), "od-stepper");
  return s ? s->value : 0;
}

static const char *palette[] = {
  "#000000", "#333842", "#5b6270", "#8b93a1", "#aeb5c0", "#c8cdd6", "#dde1e7", "#eceef2", "#f6f7f9", "#ffffff",
  "#ff1f3d", "#ff6a00", "#ffb300", "#ffe600", "#00d84a", "#00d6c9", "#1e90ff", "#2b4bff", "#9b30ff", "#ff2bb5",
  "#ffd2d8", "#ffe1cc", "#fff0cc", "#fffacc", "#ccf7db", "#ccf7f4", "#d2e9ff", "#d5dbff", "#ebd6ff", "#ffd5f0",
  "#ffa1ae", "#ffc094", "#ffdf94", "#fff494", "#94efb3", "#94eee8", "#a0d0ff", "#a6b3ff", "#d5a8ff", "#ffa6e0",
  "#ff677b", "#ff9a52", "#ffcb52", "#ffee52", "#52e484", "#52e3da", "#66b4ff", "#6f85ff", "#bb72ff", "#ff6fcd",
  "#bd172d", "#bd4e00", "#bd8400", "#bdaa00", "#00a037", "#009e95", "#166bbd", "#2038bd", "#7324bd", "#bd2086",
  "#750e1c", "#753100", "#755200", "#756a00", "#006322", "#00625c", "#0e4275", "#142275", "#471675", "#751453",
};

typedef struct {
  GtkWidget *button, *bar, *popover;
  GdkRGBA color;
  gboolean has_color;
  OdColorCb cb;
  gpointer data;
} ColorButton;

static gboolean color_bar_draw(GtkWidget *w, cairo_t *cr, ColorButton *c) {
  int wd = gtk_widget_get_allocated_width(w), ht = gtk_widget_get_allocated_height(w);
  if (c->has_color) gdk_cairo_set_source_rgba(cr, &c->color);
  else od_src(cr, 1, .25);
  double r = ht / 2.0;
  cairo_new_sub_path(cr);
  cairo_arc(cr, r, r, r, G_PI / 2, 3 * G_PI / 2);
  cairo_arc(cr, wd - r, r, r, -G_PI / 2, G_PI / 2);
  cairo_close_path(cr);
  cairo_fill_preserve(cr);
  double bright = c->color.red * .3 + c->color.green * .59 + c->color.blue * .11;
  if (c->has_color && (od_theme_light() ? bright > .8 : bright < .28)) {
    cairo_clip_preserve(cr);
    od_src(cr, 1, .6);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
  }
  return FALSE;
}

static gboolean swatch_draw(GtkWidget *w, cairo_t *cr, gpointer hex) {
  GdkRGBA c;
  int s = gtk_widget_get_allocated_width(w);
  gdk_rgba_parse(&c, hex);
  gdk_cairo_set_source_rgba(cr, &c);
  cairo_arc(cr, s / 2.0, s / 2.0, s / 2.0 - 1.5, 0, 2 * G_PI);
  cairo_fill_preserve(cr);
  od_src(cr, 1, (gtk_widget_get_state_flags(w) & GTK_STATE_FLAG_PRELIGHT) ? 0.9 : 0.14);
  cairo_set_line_width(cr, (gtk_widget_get_state_flags(w) & GTK_STATE_FLAG_PRELIGHT) ? 2 : 1);
  cairo_stroke(cr);
  return TRUE;
}

static void color_pick(GtkWidget *sw, ColorButton *c) {
  const char *hex = g_object_get_data(G_OBJECT(sw), "od-hex");
  gtk_popover_popdown(GTK_POPOVER(c->popover));
  if (hex) {
    gdk_rgba_parse(&c->color, hex);
    c->has_color = TRUE;
  } else c->has_color = FALSE;
  gtk_widget_queue_draw(c->bar);
  if (c->cb) c->cb(c->button, c->has_color ? &c->color : NULL, c->data);
}

static void color_open(GtkWidget *b, ColorButton *c) { gtk_popover_popup(GTK_POPOVER(c->popover)); }

GtkWidget *od_color_button_new(const char *icon, const GdkRGBA *initial, gboolean allow_none, OdColorCb cb, gpointer data) {
  ColorButton *c = g_new0(ColorButton, 1);
  c->cb = cb; c->data = data;
  if (initial) { c->color = *initial; c->has_color = TRUE; }
  c->button = button_setup(gtk_button_new(), NULL, 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(c->button), "od-color-btn");
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
  gtk_widget_set_valign(v, GTK_ALIGN_CENTER);
  GtkWidget *i = od_icon_new(icon, 18);
  icon_attach(c->button, i);
  c->bar = gtk_drawing_area_new();
  gtk_widget_set_size_request(c->bar, 20, 4);
  gtk_widget_set_halign(c->bar, GTK_ALIGN_CENTER);
  g_signal_connect(c->bar, "draw", G_CALLBACK(color_bar_draw), c);
  gtk_box_pack_start(GTK_BOX(v), i, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), c->bar, FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(c->button), v);

  c->popover = od_popover_new(c->button);
  GtkWidget *box = od_popover_box(c->popover);
  if (allow_none) {
    GtkWidget *none = od_menu_row_new("x", _("Нет цвета"), NULL);
    gtk_box_pack_start(GTK_BOX(box), none, FALSE, FALSE, 0);
    g_signal_connect(none, "clicked", G_CALLBACK(color_pick), c);
  }
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 3);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 3);
  gtk_widget_set_margin_start(grid, 4); gtk_widget_set_margin_end(grid, 4);
  gtk_widget_set_margin_top(grid, 4); gtk_widget_set_margin_bottom(grid, 4);
  for (guint k = 0; k < G_N_ELEMENTS(palette); k++) {
    GtkWidget *eb = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(eb), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus(eb, FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(eb), "od-swatch");
    GtkWidget *da = gtk_drawing_area_new();
    gtk_widget_set_size_request(da, 25, 25);
    g_signal_connect(da, "draw", G_CALLBACK(swatch_draw), (gpointer)palette[k]);
    gtk_container_add(GTK_CONTAINER(eb), da);
    g_object_set_data(G_OBJECT(eb), "od-hex", (gpointer)palette[k]);
    g_signal_connect(eb, "clicked", G_CALLBACK(color_pick), c);
    g_signal_connect_swapped(eb, "state-flags-changed", G_CALLBACK(gtk_widget_queue_draw), da);
    gtk_grid_attach(GTK_GRID(grid), eb, k % 10, k / 10 + (k >= 10 ? 1 : 0), 1, 1);
  }
  GtkWidget *gap = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_size_request(gap, -1, 4);
  gtk_grid_attach(GTK_GRID(grid), gap, 0, 1, 10, 1);
  gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
  gtk_widget_show_all(box);
  g_signal_connect(c->button, "clicked", G_CALLBACK(color_open), c);
  g_object_set_data_full(G_OBJECT(c->button), "od-color", c, g_free);
  gtk_widget_show_all(c->button);
  return c->button;
}

void od_color_button_set(GtkWidget *button, const GdkRGBA *color) {
  ColorButton *c = g_object_get_data(G_OBJECT(button), "od-color");
  if (!c) return;
  if (color) { c->color = *color; c->has_color = TRUE; } else c->has_color = FALSE;
  gtk_widget_queue_draw(c->bar);
}

typedef struct { GtkWidget *revealer; guint timer; } Toast;

static gboolean toast_hide(gpointer p) {
  Toast *t = p;
  gtk_revealer_set_reveal_child(GTK_REVEALER(t->revealer), FALSE);
  t->timer = 0;
  return G_SOURCE_REMOVE;
}

static void toast_gone(GtkWidget *w, Toast *t) {
  if (t->timer) g_source_remove(t->timer);
  t->timer = 0;
}

void od_toast(GtkWidget *any, const char *message) { od_toast_show(any, message); }
GtkWidget *od_toast_show(GtkWidget *any, const char *message) {
  GtkWidget *top = gtk_widget_get_toplevel(any);
  GtkWidget *overlay = top ? g_object_get_data(G_OBJECT(top), "od-overlay") : NULL;
  if (!overlay) return NULL;
  Toast *t = g_object_get_data(G_OBJECT(overlay), "od-toast");
  if (!t) {
    t = g_new0(Toast, 1);
    t->revealer = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(t->revealer), GTK_REVEALER_TRANSITION_TYPE_CROSSFADE);
    gtk_revealer_set_transition_duration(GTK_REVEALER(t->revealer), 180);
    gtk_widget_set_halign(t->revealer, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(t->revealer, GTK_ALIGN_END);
    gtk_widget_set_margin_bottom(t->revealer, 28);
    GtkWidget *l = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "od-toast");
    gtk_container_add(GTK_CONTAINER(t->revealer), l);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), t->revealer);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), t->revealer, TRUE);
    gtk_widget_show_all(t->revealer);
    g_signal_connect(t->revealer, "destroy", G_CALLBACK(toast_gone), t);
    g_object_set_data_full(G_OBJECT(overlay), "od-toast", t, g_free);
  }
  gtk_label_set_text(GTK_LABEL(gtk_bin_get_child(GTK_BIN(t->revealer))), message);
  gtk_revealer_set_reveal_child(GTK_REVEALER(t->revealer), TRUE);
  if (t->timer) g_source_remove(t->timer);
  t->timer = g_timeout_add(1800, toast_hide, t);
  return t->revealer;
}

static GtkWidget *dialog_base(GtkWidget *parent, const char *title, const char *body, GtkWidget **content) {
  GtkWidget *top = parent ? gtk_widget_get_toplevel(parent) : NULL;
  GApplication *app = g_application_get_default();
  if (!top && GTK_IS_APPLICATION(app)) top = GTK_WIDGET(gtk_application_get_active_window(GTK_APPLICATION(app)));
  GtkWidget *d = gtk_dialog_new();
  gtk_window_set_decorated(GTK_WINDOW(d), FALSE);
  gtk_window_set_modal(GTK_WINDOW(d), TRUE);
  if (GTK_IS_WINDOW(top)) gtk_window_set_transient_for(GTK_WINDOW(d), GTK_WINDOW(top));
  gtk_window_set_title(GTK_WINDOW(d), title);
  gtk_window_set_resizable(GTK_WINDOW(d), FALSE);
  gtk_style_context_add_class(gtk_widget_get_style_context(d), "od-dialog");
  GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d));
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_margin_start(v, 22); gtk_widget_set_margin_end(v, 22);
  gtk_widget_set_margin_top(v, 20); gtk_widget_set_margin_bottom(v, 6);
  GtkWidget *t = gtk_label_new(title);
  gtk_label_set_xalign(GTK_LABEL(t), 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(t), "od-dialog-title");
  gtk_box_pack_start(GTK_BOX(v), t, FALSE, FALSE, 0);
  if (body) {
    GtkWidget *b = gtk_label_new(body);
    gtk_label_set_xalign(GTK_LABEL(b), 0);
    gtk_label_set_line_wrap(GTK_LABEL(b), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(b), 46);
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-dialog-body");
    gtk_box_pack_start(GTK_BOX(v), b, FALSE, FALSE, 0);
  }
  gtk_box_pack_start(GTK_BOX(area), v, TRUE, TRUE, 0);
  if (content) *content = v;
  return d;
}

static void dialog_buttons(GtkWidget *d, const char *const *labels, int n) {
  GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_halign(bar, GTK_ALIGN_END);
  gtk_widget_set_margin_start(bar, 22); gtk_widget_set_margin_end(bar, 22);
  gtk_widget_set_margin_top(bar, 14); gtk_widget_set_margin_bottom(bar, 18);
  for (int i = n - 1; i >= 0; i--) {
    GtkWidget *b = i == 0 ? od_primary_button_new(labels[i]) : gtk_button_new_with_label(labels[i]);
    gtk_widget_set_can_focus(b, FALSE);
    if (i) gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-secondary");
    g_signal_connect_swapped(b, "clicked", G_CALLBACK(gtk_dialog_response), d);
    g_object_set_data(G_OBJECT(b), "od-resp", GINT_TO_POINTER(i));
    gtk_box_pack_start(GTK_BOX(bar), b, FALSE, FALSE, 0);
  }
  gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(d))), bar, FALSE, FALSE, 0);
  g_object_set_data(G_OBJECT(d), "od-bar", bar);
}

typedef struct { GMainLoop *loop; int result; } RunState;

static void run_button(GtkWidget *b, RunState *rs) {
  rs->result = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "od-resp"));
  g_main_loop_quit(rs->loop);
}
static gboolean run_delete(GtkWidget *w, GdkEvent *e, RunState *rs) { g_main_loop_quit(rs->loop); return TRUE; }
static gboolean run_key(GtkWidget *w, GdkEventKey *e, RunState *rs) {
  if (e->keyval == GDK_KEY_Escape) { rs->result = -1; g_main_loop_quit(rs->loop); return TRUE; }
  if (e->keyval == GDK_KEY_Return || e->keyval == GDK_KEY_KP_Enter) {
    if (!g_object_get_data(G_OBJECT(w), "od-entry")) { rs->result = 0; g_main_loop_quit(rs->loop); return TRUE; }
  }
  return FALSE;
}

gboolean od_quiet;

static int run_modal(GtkWidget *d) {
  if (od_quiet) return -1;
  RunState rs = {g_main_loop_new(NULL, FALSE), -1};
  GtkWidget *bar = g_object_get_data(G_OBJECT(d), "od-bar");
  GList *buttons = gtk_container_get_children(GTK_CONTAINER(bar));
  for (GList *l = buttons; l; l = l->next) {
    g_signal_handlers_disconnect_matched(l->data, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, d);
    g_signal_connect(l->data, "clicked", G_CALLBACK(run_button), &rs);
  }
  g_list_free(buttons);
  g_signal_connect(d, "delete-event", G_CALLBACK(run_delete), &rs);
  g_signal_connect(d, "key-press-event", G_CALLBACK(run_key), &rs);
  gtk_widget_show_all(d);
  g_main_loop_run(rs.loop);
  g_main_loop_unref(rs.loop);
  return rs.result;
}

int od_confirm(GtkWidget *parent, const char *title, const char *body, const char *const *labels, int n_labels) {
  return od_confirm_with(parent, n_labels == 1 ? OD_FIG_SAD : OD_FIG_MASCOT, title, body, labels, n_labels);
}

int od_confirm_with(GtkWidget *parent, int figure, const char *title, const char *body, const char *const *labels, int n_labels) {
  GtkWidget *words, *d = dialog_base(parent, title, body, &words), *area = gtk_widget_get_parent(words), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), *fig = od_figure_new(figure);
  g_object_ref(words);
  gtk_container_remove(GTK_CONTAINER(area), words);
  gtk_widget_set_valign(fig, GTK_ALIGN_START);
  gtk_widget_set_margin_start(fig, 14);
  gtk_widget_set_margin_top(fig, 4);
  gtk_widget_set_margin_start(words, 12);
  gtk_widget_set_valign(words, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(h), fig, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), words, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(area), h, TRUE, TRUE, 0);
  g_object_unref(words);
  dialog_buttons(d, labels, n_labels);
  int r = run_modal(d);
  gtk_widget_destroy(d);
  return r;
}

GtkWidget *od_dialog_open(GtkWidget *parent, const char *title, const char *body, GtkWidget **content, const char *const *labels, int n_labels) {
  GtkWidget *d = dialog_base(parent, title, body, content);
  dialog_buttons(d, labels, n_labels);
  return d;
}

void od_dialog_figure(GtkWidget *content, int figure) {
  GList *l = gtk_container_get_children(GTK_CONTAINER(content));
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 18), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *f = od_figure_new(figure);
  for (GList *i = l; i; i = i->next) {
    if (i != l && (i != l->next || !GTK_IS_LABEL(i->data))) break;
    g_object_ref(i->data);
    gtk_container_remove(GTK_CONTAINER(content), i->data);
    gtk_box_pack_start(GTK_BOX(v), i->data, FALSE, FALSE, 0);
    g_object_unref(i->data);
  }
  g_list_free(l);
  gtk_widget_set_valign(f, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(h), v, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(h), f, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(content), h, FALSE, FALSE, 0);
  gtk_box_reorder_child(GTK_BOX(content), h, 0);
}

int od_dialog(GtkWidget *parent, const char *title, GtkWidget *widget, const char *const *labels, int n_labels) {
  GtkWidget *content;
  GtkWidget *d = dialog_base(parent, title, NULL, &content);
  gtk_box_pack_start(GTK_BOX(content), widget, TRUE, TRUE, 6);
  dialog_buttons(d, labels, n_labels);
  int r = run_modal(d);
  gtk_widget_destroy(d);
  return r;
}

static void prompt_activate(GtkWidget *e, GtkWidget *d) {
  GtkWidget *bar = g_object_get_data(G_OBJECT(d), "od-bar");
  GList *b = gtk_container_get_children(GTK_CONTAINER(bar));
  GtkWidget *primary = g_list_last(b)->data;
  g_list_free(b);
  gtk_button_clicked(GTK_BUTTON(primary));
}

static char *prompt(GtkWidget *parent, const char *title, const char *initial) {
  GtkWidget *content;
  GtkWidget *d = dialog_base(parent, title, NULL, &content);
  GtkWidget *e = gtk_entry_new();
  gtk_entry_set_text(GTK_ENTRY(e), initial ? initial : "");
  gtk_entry_set_width_chars(GTK_ENTRY(e), 36);
  gtk_box_pack_start(GTK_BOX(content), e, FALSE, FALSE, 4);
  g_object_set_data(G_OBJECT(d), "od-entry", e);
  const char *labels[] = {"OK", _("Отмена")};
  dialog_buttons(d, labels, 2);
  g_signal_connect(e, "activate", G_CALLBACK(prompt_activate), d);
  int r = run_modal(d);
  char *text = r == 0 ? g_strdup(gtk_entry_get_text(GTK_ENTRY(e))) : NULL;
  gtk_widget_destroy(d);
  return text;
}

char *od_prompt(GtkWidget *parent, const char *title, const char *initial) { return prompt(parent, title, initial); }

void od_open_link(GtkWidget *w, const char *uri) {
  char *scheme = uri ? g_uri_parse_scheme(uri) : NULL;
  gboolean web = scheme && (!g_ascii_strcasecmp(scheme, "http") || !g_ascii_strcasecmp(scheme, "https")), mail = scheme && !g_ascii_strcasecmp(scheme, "mailto");
  g_free(scheme);
  if (!web && !mail) { od_toast(w, _("Такую ссылку Docs не открывает")); return; }
  GtkWidget *top = gtk_widget_get_toplevel(w);
  if (od_setting_bool("confirm_links", TRUE)) {
    const char *labels[] = {_("Открыть"), _("Отмена")};
    char *shown = g_utf8_strlen(uri, -1) > 300 ? g_utf8_substring(uri, 0, 300) : g_strdup(uri);
    int r = od_confirm(w, _("Открыть ссылку?"), shown, labels, 2);
    g_free(shown);
    if (r != 0) return;
  }
  gtk_show_uri_on_window(GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, uri, GDK_CURRENT_TIME, NULL);
}

gboolean od_resize_once(gpointer w) { gtk_widget_queue_resize(w); return G_SOURCE_REMOVE; }

static gboolean scroll_overlay(GtkWidget *sw) {
  gboolean on = TRUE;
  g_object_get(gtk_widget_get_settings(sw), "gtk-overlay-scrolling", &on, NULL);
  return on && gtk_scrolled_window_get_overlay_scrolling(GTK_SCROLLED_WINDOW(sw)) && g_strcmp0(g_getenv("GTK_OVERLAY_SCROLLING"), "0");
}

#define QUICK_HOLD .6
#define QUICK_FADE .18
typedef struct { GtkWidget *bar; gint64 last; guint timer; } Quick;
static double quick_alpha(Quick *q) {
  GtkStyleContext *sc = gtk_widget_get_style_context(q->bar);
  if (!gtk_style_context_has_class(sc, "overlay-indicator") || gtk_style_context_has_class(sc, "hovering") || gtk_style_context_has_class(sc, "dragging")) {
    q->last = g_get_monotonic_time();
    return 1;
  }
  double age = (g_get_monotonic_time() - q->last) / 1e6 - QUICK_HOLD;
  if (age <= 0) return 1;
  double a = CLAMP(1 - age / QUICK_FADE, 0, 1);
  return a * a * (3 - 2 * a);
}
static gboolean quick_tick(gpointer d) {
  Quick *q = d;
  gtk_widget_queue_draw(q->bar);
  if ((g_get_monotonic_time() - q->last) / 1e6 > QUICK_HOLD + QUICK_FADE + .05) { q->timer = 0; return G_SOURCE_REMOVE; }
  return G_SOURCE_CONTINUE;
}
static void quick_poke(GtkWidget *bar) {
  Quick *q = g_object_get_data(G_OBJECT(bar), "od-quick");
  if (!q) return;
  q->last = g_get_monotonic_time();
  if (!q->timer) q->timer = g_timeout_add(40, quick_tick, q);
}
static gboolean quick_moved(GtkWidget *bar, GdkEvent *e, GtkWidget *sw) { quick_poke(bar); return FALSE; }
static gboolean scroll_glass(GtkWidget *w, cairo_t *cr);
static gboolean quick_draw(GtkWidget *w, cairo_t *cr, Quick *q) {
  double a = quick_alpha(q);
  if (a >= 1) { scroll_glass(w, cr); return FALSE; }
  if (a > 0) {
    cairo_push_group(cr);
    GTK_WIDGET_GET_CLASS(w)->draw(w, cr);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, a);
  }
  return TRUE;
}
static void quick_free(gpointer d) {
  Quick *q = d;
  if (q->timer) g_source_remove(q->timer);
  g_free(q);
}
static void quick_watch(GtkWidget *bar) {
  if (g_object_get_data(G_OBJECT(bar), "od-quick")) return;
  Quick *q = g_new0(Quick, 1);
  q->bar = bar;
  q->last = g_get_monotonic_time();
  g_object_set_data_full(G_OBJECT(bar), "od-quick", q, quick_free);
  g_signal_connect(bar, "draw", G_CALLBACK(quick_draw), q);
  g_signal_connect(bar, "value-changed", G_CALLBACK(quick_poke), NULL);
  GtkWidget *sw = gtk_widget_get_parent(bar);
  if (sw) g_signal_connect_object(sw, "motion-notify-event", G_CALLBACK(quick_moved), bar, G_CONNECT_SWAPPED);
  q->timer = g_timeout_add(40, quick_tick, q);
}

static gboolean scroll_glass(GtkWidget *w, cairo_t *cr) {
  GtkStyleContext *sc = gtk_widget_get_style_context(w);
  if (gtk_style_context_has_class(sc, "overlay-indicator") && !gtk_style_context_has_class(sc, "hovering") && !gtk_style_context_has_class(sc, "dragging")) return TRUE;
  cairo_surface_t *target = cr ? cairo_get_target(cr) : NULL;
  GtkBorder m;
  gtk_style_context_get_margin(sc, gtk_style_context_get_state(sc), &m);
  double x = m.left, y = m.top, bw = gtk_widget_get_allocated_width(w) - m.left - m.right, bh = gtk_widget_get_allocated_height(w) - m.top - m.bottom;
  if (!target || bw < 4 || bh < 4 || bw * bh > 4e6) return TRUE;
  double sx = 1, sy = 1, dx = x, dy = y;
  cairo_surface_get_device_scale(target, &sx, &sy);
  cairo_user_to_device(cr, &dx, &dy);
  int pw = (int)ceil(bw * sx), ph = (int)ceil(bh * sy);
  cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
  cairo_t *t = cairo_create(img);
  cairo_scale(t, sx, sy);
  cairo_set_source_surface(t, target, -dx / sx, -dy / sy);
  cairo_set_operator(t, CAIRO_OPERATOR_SOURCE);
  cairo_paint(t);
  cairo_destroy(t);
  cairo_surface_flush(img);
  if (cairo_image_surface_get_stride(img) == pw * 4) {
    guint32 *px = (guint32 *)cairo_image_surface_get_data(img), *tmp = g_new(guint32, (gsize)pw * ph);
    for (int i = 0; i < 2; i++) px_soften(px, pw, ph, MAX(2, (int)(4 * sx)), tmp);
    g_free(tmp);
    cairo_surface_mark_dirty(img);
    double r = MIN(bw, bh) / 2;
    cairo_save(cr);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + bw - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + bw - r, y + bh - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + bh - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 1.5 * G_PI);
    cairo_close_path(cr);
    cairo_clip(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, 1 / sx, 1 / sy);
    cairo_set_source_surface(cr, img, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
  }
  cairo_surface_destroy(img);
  return TRUE;
}

typedef struct { GtkWidget *sw; GtkPositionType edge; guint32 ground; } Fog;
static gboolean fog_draw(GtkWidget *w, cairo_t *cr, Fog *f) {
  GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(f->sw));
  double beyond = f->edge == GTK_POS_TOP ? gtk_adjustment_get_value(a) : gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a) - gtk_adjustment_get_value(a);
  double k = CLAMP(beyond / od_ui(OD_FOG), 0, 1), h = gtk_widget_get_allocated_height(w);
  if (k <= 0 || !gtk_widget_is_drawable(f->sw)) return FALSE;
  guint32 c = od_theme_hex(f->ground);
  double r = (c >> 16 & 255) / 255., g = (c >> 8 & 255) / 255., b = (c & 255) / 255.;
  cairo_pattern_t *p = cairo_pattern_create_linear(0, f->edge == GTK_POS_TOP ? 0 : h, 0, f->edge == GTK_POS_TOP ? h : 0);
  for (int i = 0; i <= 8; i++) { double t = i / 8.0, e = 1 - t; cairo_pattern_add_color_stop_rgba(p, t, r, g, b, k * e * e * (3 - 2 * e)); }
  cairo_set_source(cr, p);
  cairo_paint(cr);
  cairo_pattern_destroy(p);
  return FALSE;
}
static void fog_moved(GtkAdjustment *a, GtkWidget *w) { gtk_widget_queue_draw(w); }
GtkWidget *od_fog_add(GtkWidget *overlay, GtkWidget *sw, GtkPositionType edge, guint32 ground) {
  Fog *f = g_new0(Fog, 1);
  f->sw = sw; f->edge = edge; f->ground = ground;
  GtkWidget *w = gtk_drawing_area_new();
  g_object_set_data_full(G_OBJECT(w), "od-fog", f, g_free);
  gtk_widget_set_size_request(w, -1, od_ui(OD_FOG));
  gtk_widget_set_valign(w, edge == GTK_POS_TOP ? GTK_ALIGN_START : GTK_ALIGN_END);
  gtk_widget_set_margin_end(w, od_ui(12));
  g_signal_connect(w, "draw", G_CALLBACK(fog_draw), f);
  GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw));
  g_signal_connect_object(a, "value-changed", G_CALLBACK(fog_moved), w, 0);
  g_signal_connect_object(a, "changed", G_CALLBACK(fog_moved), w, 0);
  gtk_overlay_add_overlay(GTK_OVERLAY(overlay), w);
  gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), w, TRUE);
  gtk_widget_show(w);
  return w;
}

void od_clip_inside(cairo_t *cr, GtkWidget *w, GtkWidget *frame) {
  int x, y, rad = 0;
  if (!frame || !gtk_widget_translate_coordinates(frame, w, 0, 0, &x, &y)) return;
  GtkStyleContext *sc = gtk_widget_get_style_context(frame);
  GtkBorder b;
  gtk_style_context_get(sc, gtk_style_context_get_state(sc), GTK_STYLE_PROPERTY_BORDER_RADIUS, &rad, NULL);
  gtk_style_context_get_border(sc, gtk_style_context_get_state(sc), &b);
  double l = x + b.left, t = y + b.top, wd = gtk_widget_get_allocated_width(frame) - b.left - b.right, ht = gtk_widget_get_allocated_height(frame) - b.top - b.bottom;
  double r = CLAMP(rad - MAX(b.top, b.left), 0, MIN(wd, ht) / 2);
  cairo_new_sub_path(cr);
  cairo_arc(cr, l + wd - r, t + r, r, -G_PI / 2, 0);
  cairo_arc(cr, l + wd - r, t + ht - r, r, 0, G_PI / 2);
  cairo_arc(cr, l + r, t + ht - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, l + r, t + r, r, G_PI, 1.5 * G_PI);
  cairo_close_path(cr);
  cairo_clip(cr);
}

GtkWidget *od_fog_wrap(GtkWidget *sw, guint32 ground, int edges) {
  GtkWidget *o = gtk_overlay_new();
  gtk_container_add(GTK_CONTAINER(o), sw);
  if (edges & OD_FOG_TOP) od_fog_add(o, sw, GTK_POS_TOP, ground);
  if (edges & OD_FOG_BOTTOM) od_fog_add(o, sw, GTK_POS_BOTTOM, ground);
  gtk_widget_set_vexpand(o, gtk_widget_get_vexpand(sw));
  return o;
}

static gboolean scroll_found(GSignalInvocationHint *h, guint n, const GValue *v, gpointer d) {
  GObject *o = g_value_get_object(&v[0]);
  if (GTK_IS_SCROLLBAR(o)) quick_watch(GTK_WIDGET(o));
  return TRUE;
}

void od_scroll_start(void) {
  static gboolean hooked;
  if (!hooked) { hooked = TRUE; g_signal_add_emission_hook(g_signal_lookup("map", GTK_TYPE_WIDGET), 0, scroll_found, NULL, NULL); }
  if (g_object_class_find_property(G_OBJECT_GET_CLASS(gtk_settings_get_default()), "gtk-overlay-scrolling"))
    g_object_set(gtk_settings_get_default(), "gtk-overlay-scrolling", TRUE, NULL);
}

typedef struct { GtkWidget *sw; int end; } ScrollSet;

static gboolean scroll_set_idle(gpointer data) {
  ScrollSet *z = data;
  GtkScrolledWindow *sw = GTK_SCROLLED_WINDOW(z->sw);
  g_object_set_data(G_OBJECT(z->sw), "od-scroll-idle", NULL);
  GtkWidget *bars[] = {gtk_scrolled_window_get_vscrollbar(sw), gtk_scrolled_window_get_hscrollbar(sw)};
  for (int i = 0; i < 2; i++)
    if (bars[i] && gtk_widget_get_margin_end(bars[i]) != z->end) gtk_widget_set_margin_end(bars[i], z->end);
  g_object_unref(z->sw);
  g_free(z);
  return G_SOURCE_REMOVE;
}

static int scroll_covered(GtkWidget *area) {
  GtkWidget *cover = g_object_get_data(G_OBJECT(area), "od-scroll-cover");
  int aw = gtk_widget_get_allocated_width(area), x = 0, y = 0;
  if (!cover || aw <= 1 || !gtk_widget_get_mapped(cover) || gtk_widget_get_allocated_width(cover) <= 1 ||
      !gtk_widget_translate_coordinates(cover, area, 0, 0, &x, &y))
    return 0;
  return x < aw && x >= od_ui(120) ? aw - x : 0;
}

static void scroll_place(GtkWidget *sw, GtkWidget *area) {
  int end = scroll_covered(area), x = 0, y = 0;
  if (end > 0) {
    int aw = gtk_widget_get_allocated_width(area);
    gboolean edge = gtk_widget_is_ancestor(sw, area) && gtk_widget_get_mapped(sw) &&
                    gtk_widget_translate_coordinates(sw, area, gtk_widget_get_allocated_width(sw), 0, &x, &y) && x >= aw - 2;
    if (!edge || !scroll_overlay(sw)) end = 0;
  }
  GtkWidget *v = gtk_scrolled_window_get_vscrollbar(GTK_SCROLLED_WINDOW(sw)), *h = gtk_scrolled_window_get_hscrollbar(GTK_SCROLLED_WINDOW(sw));
  if ((!v || gtk_widget_get_margin_end(v) == end) && (!h || gtk_widget_get_margin_end(h) == end)) return;
  ScrollSet *z = g_object_get_data(G_OBJECT(sw), "od-scroll-idle");
  if (z) { z->end = end; return; }
  z = g_new0(ScrollSet, 1);
  z->sw = g_object_ref(sw);
  z->end = end;
  g_object_set_data(G_OBJECT(sw), "od-scroll-idle", z);
  g_idle_add_full(G_PRIORITY_HIGH_IDLE, scroll_set_idle, z, NULL);
}

static void scroll_alloc(GtkWidget *sw, GdkRectangle *a, GtkWidget *area) { scroll_place(sw, area); }

static void scroll_walk(GtkWidget *w, gpointer area) {
  if (GTK_IS_SCROLLED_WINDOW(w)) {
    if (g_object_get_data(G_OBJECT(w), "od-scroll-area") != area) {
      g_object_set_data(G_OBJECT(w), "od-scroll-area", area);
      g_signal_connect_object(w, "size-allocate", G_CALLBACK(scroll_alloc), area, G_CONNECT_AFTER);
    }
    scroll_place(w, area);
  }
  if (GTK_IS_CONTAINER(w)) gtk_container_forall(GTK_CONTAINER(w), scroll_walk, area);
}

static void scroll_rewalk(GtkWidget *area) {
  if (g_object_get_data(G_OBJECT(area), "od-scroll-cover") || g_object_get_data(G_OBJECT(area), "od-scroll-was"))
    gtk_container_forall(GTK_CONTAINER(area), scroll_walk, area);
  g_object_set_data(G_OBJECT(area), "od-scroll-was", g_object_get_data(G_OBJECT(area), "od-scroll-cover"));
}

static void area_alloc(GtkWidget *area, GdkRectangle *a, gpointer unused) { scroll_rewalk(area); }

static void cover_alloc(GtkWidget *cover, GdkRectangle *a, GtkWidget *area) {
  if (g_object_get_data(G_OBJECT(area), "od-scroll-cover") == cover) scroll_rewalk(area);
}

void od_scroll_inset(GtkWidget *area, GtkWidget *cover) {
  if (!g_object_get_data(G_OBJECT(area), "od-scroll-hooked")) {
    g_object_set_data(G_OBJECT(area), "od-scroll-hooked", area);
    g_signal_connect_after(area, "size-allocate", G_CALLBACK(area_alloc), NULL);
  }
  if (cover && !g_object_get_data(G_OBJECT(cover), "od-scroll-covers")) {
    g_object_set_data(G_OBJECT(cover), "od-scroll-covers", area);
    g_signal_connect_object(cover, "size-allocate", G_CALLBACK(cover_alloc), area, G_CONNECT_AFTER);
  }
  g_object_set_data(G_OBJECT(area), "od-scroll-cover", cover);
  scroll_rewalk(area);
}

void od_icon_edge(cairo_t *cr, cairo_surface_t *icon, double x, double y) {
  if (!od_theme_light()) return;
  od_src(cr, .62, .8);
  for (int i = 0; i < 4; i++) cairo_mask_surface(cr, icon, x + (i == 0) - (i == 1), y + (i == 2) - (i == 3));
}

static gboolean file_icon_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
  GIcon *icon = NULL;
  if (!od_theme_light()) return FALSE;
  GtkImageType type = gtk_image_get_storage_type(GTK_IMAGE(w));
  if (type == GTK_IMAGE_GICON) { gtk_image_get_gicon(GTK_IMAGE(w), &icon, NULL); if (icon) g_object_ref(icon); }
  else if (type == GTK_IMAGE_ICON_NAME) { const char *name = NULL; gtk_image_get_icon_name(GTK_IMAGE(w), &name, NULL); if (name) icon = g_themed_icon_new(name); }
  int size = gtk_image_get_pixel_size(GTK_IMAGE(w));
  GtkIconInfo *info = icon && size > 0 ? gtk_icon_theme_lookup_by_gicon_for_scale(gtk_icon_theme_get_default(), icon, size, gtk_widget_get_scale_factor(w), GTK_ICON_LOOKUP_FORCE_SIZE) : NULL;
  cairo_surface_t *s = info ? gtk_icon_info_load_surface(info, gtk_widget_get_window(w), NULL) : NULL;
  if (s) {
    od_icon_edge(cr, s, (gtk_widget_get_allocated_width(w) - size) / 2, (gtk_widget_get_allocated_height(w) - size) / 2);
    cairo_surface_destroy(s);
  }
  if (info) g_object_unref(info);
  g_clear_object(&icon);
  return FALSE;
}

void od_file_image_edge(GtkWidget *image) { g_signal_connect(image, "draw", G_CALLBACK(file_icon_draw), NULL); }

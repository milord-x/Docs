#include "outside.h"
#include "ai/net.h"
#include "settings.h"
#include "theme.h"
#include "ui.h"
#include <math.h>
#include <string.h>

typedef struct {
  int refs;
  gboolean gone, done;
  guint wait, turn;
  GtkWidget *box, *entry, *list, *say;
  double lat, lon; char *home;
} Ask;
typedef struct { Ask *a; guint turn; gboolean first; } Query;

static void unref(Ask *a) { if (--a->refs) return; g_free(a->home); g_free(a); }
static void drop(GtkWidget *w, gpointer d) { gtk_widget_destroy(w); }

static GtkWidget *words(const char *s, const char *css) {
  GtkWidget *l = gtk_label_new(s);
  od_css(l, css);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
  return l;
}

static void pick(GtkWidget *b, Ask *a) {
  const double *at = g_object_get_data(G_OBJECT(b), "od-at");
  od_outside_set_city(g_object_get_data(G_OBJECT(b), "od-city"), at[0], at[1], g_object_get_data(G_OBJECT(b), "od-zone"));
  a->done = TRUE;
  GList *k = gtk_container_get_children(GTK_CONTAINER(g_object_get_data(G_OBJECT(gtk_widget_get_toplevel(b)), "od-bar")));
  gtk_button_clicked(k->data);
  g_list_free(k);
}

static void row(Ask *a, const char *icon, const char *name, const char *where, double lat, double lon, const char *zone) {
  GtkWidget *b = gtk_button_new(), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
  double at[2] = {lat, lon};
  od_css(b, "od-row");
  gtk_box_pack_start(GTK_BOX(h), od_icon_new(icon, 20), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), words(name, "od-set-name"), FALSE, FALSE, 0);
  if (where && *where) gtk_box_pack_start(GTK_BOX(v), words(where, "od-set-desc"), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), v, TRUE, TRUE, 0);
  gtk_container_add(GTK_CONTAINER(b), h);
  g_object_set_data_full(G_OBJECT(b), "od-city", g_strdup(name), g_free);
  g_object_set_data_full(G_OBJECT(b), "od-zone", g_strdup(zone), g_free);
  g_object_set_data_full(G_OBJECT(b), "od-at", g_memdup2(at, sizeof at), g_free);
  g_signal_connect(b, "clicked", G_CALLBACK(pick), a);
  gtk_box_pack_start(GTK_BOX(a->list), b, FALSE, FALSE, 0);
  gtk_widget_show_all(b);
}

static void home_row(Ask *a) { if (a->home) row(a, "target", a->home, _("По часовому поясу компьютера"), a->lat, a->lon, NULL); }

static void found(GPtrArray *l, gpointer data) {
  Query *q = data;
  Ask *a = q->a;
  if (!a->gone && q->turn == a->turn) {
    if (q->first) {
      for (guint i = 0; l && i < l->len; i++) {
        OdCity *c = l->pdata[i];
        if (fabs(c->lat - a->lat) > 1 || fabs(c->lon - a->lon) > 1.5) continue;
        g_free(a->home);
        a->home = g_strdup(c->name);
        gtk_container_foreach(GTK_CONTAINER(a->list), drop, NULL);
        home_row(a);
        break;
      }
    } else {
      gtk_container_foreach(GTK_CONTAINER(a->list), drop, NULL);
      for (guint i = 0; l && i < l->len; i++) { OdCity *c = l->pdata[i]; row(a, "map-pin", c->name, c->where, c->lat, c->lon, c->zone); }
      gtk_label_set_text(GTK_LABEL(a->say), !l ? _("Нет связи. Проверьте интернет и попробуйте ещё раз.") : !l->len ? _("Такого города не нашлось. Проверьте, как он написан.") : "");
    }
  }
  unref(a);
  g_free(q);
}

static void ask(Ask *a, const char *text, gboolean first) {
  Query *q = g_new0(Query, 1);
  a->refs++;
  *q = (Query){a, ++a->turn, first};
  od_outside_find(text, found, q);
}

static gboolean look(gpointer d) {
  Ask *a = d;
  char *t = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(a->entry))));
  a->wait = 0;
  if (od_net_offline()) gtk_label_set_text(GTK_LABEL(a->say), _("Нет сети. Город можно найти, когда компьютер подключится к интернету."));
  else { gtk_label_set_text(GTK_LABEL(a->say), _("Ищу…")); ask(a, t, FALSE); }
  g_free(t);
  return G_SOURCE_REMOVE;
}

static void typed(GtkWidget *e, Ask *a) {
  char *t = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(e))));
  if (a->wait) g_source_remove(a->wait);
  a->wait = 0;
  a->turn++;
  gtk_label_set_text(GTK_LABEL(a->say), "");
  if (g_utf8_strlen(t, -1) >= 2) a->wait = g_timeout_add(350, look, a);
  else { gtk_container_foreach(GTK_CONTAINER(a->list), drop, NULL); home_row(a); }
  g_free(t);
}

static void enter(GtkWidget *e, Ask *a) {
  if (a->wait) { g_source_remove(a->wait); look(a); return; }
  GList *k = gtk_container_get_children(GTK_CONTAINER(a->list));
  if (k && !*gtk_label_get_text(GTK_LABEL(a->say))) gtk_button_clicked(k->data);
  g_list_free(k);
}

static void shown(GtkWidget *w, Ask *a) { g_object_set_data(G_OBJECT(gtk_widget_get_toplevel(w)), "od-entry", a->entry); gtk_widget_grab_focus(a->entry); }

gboolean od_settings_city(GtkWidget *any) {
  Ask *a = g_new0(Ask, 1);
  a->refs = 1;
  a->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  a->entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(a->entry), _("Название города"));
  gtk_entry_set_width_chars(GTK_ENTRY(a->entry), 40);
  gtk_entry_set_max_length(GTK_ENTRY(a->entry), 80);
  a->say = words("", "od-set-desc");
  a->list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
  od_css(sw, "od-menu-scroll");
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request(sw, -1, od_ui(250));
  gtk_container_add(GTK_CONTAINER(sw), a->list);
  gtk_box_pack_start(GTK_BOX(a->box), a->entry, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(a->box), a->say, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(a->box), sw, TRUE, TRUE, 0);
  if (sky_here(&a->lat, &a->lon, &a->home)) { home_row(a); ask(a, a->home, TRUE); }
  g_signal_connect(a->entry, "changed", G_CALLBACK(typed), a);
  g_signal_connect(a->entry, "activate", G_CALLBACK(enter), a);
  g_signal_connect(a->box, "map", G_CALLBACK(shown), a);
  const char *labels[] = {_("Отмена")};
  od_dialog(any, _("Какой город за окном?"), a->box, labels, 1);
  gboolean done = a->done;
  if (a->wait) g_source_remove(a->wait);
  a->gone = TRUE;
  unref(a);
  return done;
}

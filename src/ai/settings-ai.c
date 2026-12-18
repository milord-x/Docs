#include "ai/cli.h"
#include "i18n.h"
#include "pixel/figure.h"
#include "mode.h"
#include "settings.h"
#include "ui.h"
#include <glib/gstdio.h>
#include <string.h>

typedef struct {
  GtkWidget *stack, *list_box, *add_box, *edit_box;
  GtkWidget *found, *found_head;
  GCancellable *scan;
  GPtrArray *near;
  gboolean scanning;
  OdService *s;
  gboolean draft, dirty, has_typed_key, from_list;
  GCancellable *test;
  guint test_id, back_id;
  GtkWidget *e_folder, *extras, *access_text;
  GtkWidget *e_name, *e_url, *e_key, *e_model, *status, *status_icon, *status_text, *status_box, *go, *title, *logo, *warn, *trust, *e_head, *e_keyhead, *e_instr, *busy;
  char *seen_cert;
  gboolean filling;
} Ai;

typedef struct { char *preset, *url; gboolean key; } Found;
static void found_free(gpointer p) { Found *f = p; g_free(f->preset); g_free(f->url); g_free(f); }

static void fill_list(Ai *a);
static void set_str(char **dst, const char *v);
static gboolean list_visible(Ai *a);
static void open_edit(Ai *a, OdService *s, gboolean draft);
static void test_soon(Ai *a, int ms);

static void empty(GtkWidget *box) { gtk_container_foreach(GTK_CONTAINER(box), (GtkCallback)gtk_widget_destroy, NULL); }

static GtkWidget *label(const char *s, const char *css) {
  GtkWidget *l = gtk_label_new(s);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  od_css(l, css);
  return l;
}

static GtkWidget *soft(const char *icon, const char *text, GCallback cb, gpointer data) {
  GtkWidget *b = od_button_new_with_label(icon, text);
  od_css(b, "od-soft");
  g_signal_connect(b, "clicked", cb, data);
  return b;
}

static GtkWidget *place_chip(const char *url) {
  OdPlace p = od_place(url);
  GtkWidget *l = gtk_label_new(p == OD_PLACE_DEVICE ? _("На устройстве") : p == OD_PLACE_LAN ? _("Своя сеть") : _("Интернет"));
  od_css(l, "od-chip");
  od_css(l, p == OD_PLACE_DEVICE ? "od-good" : p == OD_PLACE_LAN ? "od-warn" : "od-danger");
  return l;
}

static gboolean cloud_model(OdService *s) {
  return s->model && od_place(s->url) != OD_PLACE_INTERNET && (g_str_has_suffix(s->model, ":cloud") || g_str_has_suffix(s->model, "-cloud"));
}

static GtkWidget *add_page(Ai *a, const char *name) {
  GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL), *c = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
  od_css(sw, "od-scroll");
  od_css(page, "od-set-page");
  gtk_box_set_center_widget(GTK_BOX(c), page);
  gtk_container_add(GTK_CONTAINER(sw), c);
  g_signal_connect(sw, "size-allocate", G_CALLBACK(od_set_fit), page);
  GtkWidget *fog = od_fog_wrap(sw, 0x000000, OD_FOG_TOP);
  gtk_widget_show_all(fog);
  gtk_stack_add_named(GTK_STACK(a->stack), fog, name);
  g_object_set_data(G_OBJECT(page), "od-scroll", sw);
  return page;
}

static void show(Ai *a, GtkWidget *box, const char *name) {
  gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(g_object_get_data(G_OBJECT(box), "od-scroll")), 0);
  gtk_stack_set_visible_child_name(GTK_STACK(a->stack), name);
}

static void on_back(GtkWidget *b, Ai *a) { od_settings_ai_back(a->stack); }

static GtkWidget *sub_head(Ai *a, GtkWidget *logo, const char *title) {
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *b = od_button_new("arrow-left", 22);
  od_css(h, "od-set-subhead");
  g_signal_connect(b, "clicked", G_CALLBACK(on_back), a);
  gtk_box_pack_start(GTK_BOX(h), b, FALSE, FALSE, 0);
  if (logo) gtk_box_pack_start(GTK_BOX(h), logo, FALSE, FALSE, 0);
  GtkWidget *t = label(title, "od-set-title");
  gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_END);
  gtk_box_pack_start(GTK_BOX(h), t, TRUE, TRUE, 0);
  g_object_set_data(G_OBJECT(h), "od-title", t);
  return h;
}

static gboolean known(const char *url) {
  for (guint i = 0; i < od_services()->len; i++) {
    OdService *s = od_services()->pdata[i];
    char *x = od_url_host(s->url), *y = od_url_host(url);
    gboolean same = !strcmp(x, y) || (g_str_has_prefix(x, "localhost:") && g_str_has_prefix(y, "127.0.0.1:") && !strcmp(x + 9, y + 9));
    g_free(x); g_free(y);
    if (same) return TRUE;
  }
  return FALSE;
}

static void on_take(GtkWidget *b, Ai *a) {
  Found *f = g_object_get_data(G_OBJECT(b), "od-found");
  OdService *s = od_service_new(f->preset);
  g_free(s->url);
  s->url = g_strdup(f->url);
  open_edit(a, s, TRUE);
}

static void scan(Ai *a);
static void on_scan(GtkWidget *b, Ai *a) { scan(a); }

static void fill_found(Ai *a) {
  if (!a->found) return;
  empty(a->found);
  int n = 0;
  for (guint i = 0; i < a->near->len; i++) {
    Found *f = a->near->pdata[i];
    if (known(f->url)) continue;
    const OdPreset *p = od_preset(f->preset);
    GtkWidget *b = od_primary_button_new(_("Подключить"));
    Found *c = g_new0(Found, 1);
    *c = (Found){g_strdup(f->preset), g_strdup(f->url), f->key};
    g_object_set_data_full(G_OBJECT(b), "od-found", c, found_free);
    g_signal_connect(b, "clicked", G_CALLBACK(on_take), a);
    char *h = od_url_host(f->url);
    od_set_row(a->found, od_logo_image_new(p ? p->logo : NULL, 30), p ? p->name : _("ИИ-сервер"), h, b);
    g_free(h);
    n++;
  }
  if (a->scanning) {
    GtkWidget *i = od_icon_new("search", 22);
    od_set_row(a->found, i, _("Ищу локальный ИИ…"), NULL, NULL);
  } else if (!n) {
    GtkWidget *b = od_button_new("refresh", 20);
    g_signal_connect(b, "clicked", G_CALLBACK(on_scan), a);
    od_set_row(a->found, od_icon_new("device-desktop", 22), a->near->len ? _("Все найденные локальные ИИ уже подключены") : _("Локальный ИИ не запущен"),
               _("Запустите на этом компьютере Ollama, LM Studio, Jan или другую программу для локальных моделей — Docs найдёт её сам. В LM Studio и Jan включите локальный сервер."), b);
  } else {
    GtkWidget *b = od_button_new("refresh", 20);
    g_signal_connect(b, "clicked", G_CALLBACK(on_scan), a);
    od_css(od_set_row(a->found, NULL, _("Искать снова"), NULL, b), "od-set-tight");
  }
  gtk_widget_show_all(a->found);
}

static void scan_got(const char *preset, const char *url, gboolean key, const char *error, gpointer data) {
  Ai *a = data;
  if (!preset) a->scanning = FALSE;
  else {
    Found *f = g_new0(Found, 1);
    *f = (Found){g_strdup(preset), g_strdup(url), key};
    g_ptr_array_add(a->near, f);
  }
  fill_found(a);
}

static void scan(Ai *a) {
  if (a->scan) { g_cancellable_cancel(a->scan); g_object_unref(a->scan); }
  a->scan = g_cancellable_new();
  g_ptr_array_set_size(a->near, 0);
  a->scanning = TRUE;
  fill_found(a);
  od_probe_local(a->scan, scan_got, a);
}

static void on_current(GtkWidget *b, Ai *a) {
  OdService *s = od_service_by_id(g_object_get_data(G_OBJECT(b), "od-id"));
  if (s && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)) && s != od_service_current()) od_service_set_current(s);
}

static void on_details(GtkWidget *b, Ai *a) {
  OdService *s = od_service_by_id(g_object_get_data(G_OBJECT(b), "od-id"));
  if (s) open_edit(a, s, FALSE);
}

static void on_add(GtkWidget *b, Ai *a) { od_settings_ai_add(a->stack); }
static void on_confirm(GtkWidget *w, gboolean on, gpointer d) { od_setting_set_bool("ai_confirm", on); }
static void on_history(GtkWidget *w, gboolean on, gpointer d) { od_setting_set_bool("ai_history", on); }

static void on_program(GtkWidget *b, Ai *a) {
  const char *id = g_object_get_data(G_OBJECT(b), "od-preset");
  OdService *s = od_service_new(id);
  if (!od_preset(id)) { s->proto = OD_PROTO_ACP; set_str(&s->url, "cli:"); set_str(&s->name, _("Своя программа")); set_str(&s->model, "default"); }
  open_edit(a, s, TRUE);
}

static void programs(Ai *a, GtkWidget *p) {
  int n;
  const OdPreset *all = od_presets(&n);
  GtkWidget *g = od_set_group(p, _("Программы с агентами"));
  for (int i = 0; i < n; i++) {
    if (all[i].proto < OD_PROTO_ACP) continue;
    gboolean have = FALSE;
    for (guint k = 0; k < od_services()->len; k++) have |= !strcmp(((OdService *)od_services()->pdata[k])->preset, all[i].id);
    char *f = have ? NULL : od_cli_find(all[i].url + 4);
    if (!f) continue;
    GtkWidget *b = od_primary_button_new(_("Подключить"));
    g_object_set_data(G_OBJECT(b), "od-preset", (gpointer)all[i].id);
    g_signal_connect(b, "clicked", G_CALLBACK(on_program), a);
    od_set_row(g, od_logo_image_new(all[i].logo, 30), all[i].name, _("Установлен на этом компьютере"), b);
    g_free(f);
  }
  GtkWidget *b = soft("plus", _("Добавить"), G_CALLBACK(on_program), a);
  g_object_set_data(G_OBJECT(b), "od-preset", (gpointer)"custom");
  GtkWidget *i = od_icon_new("code", 22);
  gtk_widget_set_size_request(i, 30, -1);
  od_set_row(g, i, _("Другая программа"), _("opencode, Codex, Claude Code и другие: сеанс откроется в корне проекта, а общаться вы будете здесь"), b);
  od_set_note(p, "alert-triangle", _("Запускаются у вас, но текст отправляют на сервер своей модели."), "od-danger");
}

static void ai_switched(GtkWidget *sw, gboolean on, gpointer data) {
  od_setting_set_bool("ai", on);
  if (on != od_ai_on()) od_restart_ask(sw, "ai", od_ai_on);
}

static void fill_list(Ai *a) {
  GtkWidget *p = a->list_box;
  a->found = NULL;
  empty(p);
  gtk_box_pack_start(GTK_BOX(p), od_set_headline(_("ИИ-помощник"), _("Docs не содержит своего ИИ. Подключите тот, что уже работает у вас: он будет искать по документам, объяснять и править их."), OD_FIG_ROBOT), FALSE, FALSE, 0);
  od_set_row(od_set_group(p, NULL), od_icon_new("power", 22), _("ИИ в программе"), _("Если выключить, из Docs исчезнут чат и все кнопки ИИ. Подключения сохранятся."), od_switch_new(od_setting_bool("ai", TRUE), ai_switched, a));
  if (!od_ai_on()) { gtk_widget_show_all(p); return; }

  GPtrArray *all = od_services();
  if (all->len) {
    GtkWidget *g = od_set_group(p, _("Подключено")), *first = NULL;
    OdService *cur = od_service_current();
    for (guint i = 0; i < all->len; i++) {
      OdService *s = all->pdata[i];
      OdModel *m = od_service_model(s);
      GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *r = all->len > 1 ? gtk_radio_button_new_from_widget(GTK_RADIO_BUTTON(first)) : NULL, *d = od_button_new("adjustments", 20), *chip = place_chip(cloud_model(s) ? "https://cloud" : s->url);
      if (!first) first = r;
      gtk_widget_set_valign(chip, GTK_ALIGN_CENTER);
      if (r) {
        od_css(r, "od-radio");
        gtk_widget_set_can_focus(r, FALSE);
        gtk_widget_set_valign(r, GTK_ALIGN_CENTER);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(r), s == cur);
        g_object_set_data_full(G_OBJECT(r), "od-id", g_strdup(s->id), g_free);
        g_signal_connect(r, "toggled", G_CALLBACK(on_current), a);
      }
      g_object_set_data_full(G_OBJECT(d), "od-id", g_strdup(s->id), g_free);
      g_signal_connect(d, "clicked", G_CALLBACK(on_details), a);
      gtk_box_pack_start(GTK_BOX(h), chip, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(h), d, FALSE, FALSE, 0);
      if (r) gtk_box_pack_start(GTK_BOX(h), r, FALSE, FALSE, 0);
      char *host = od_url_host(s->url), *t = g_strdup_printf("%s  ·  %s", s->model ? m && m->name ? m->name : s->model : _("модель не выбрана"), host);
      od_set_row(g, od_service_logo_new(s, 30), s->name, t, h);
      g_free(host); g_free(t);
    }
  }
  GtkWidget *nb = od_set_group(p, _("На этом устройстве"));
  a->found = nb;
  od_set_note(p, "lock", _("Так безопаснее всего: документы не покидают компьютер."), "od-good");
  fill_found(a);

  programs(a, p);

  GtkWidget *api = od_set_group(p, _("Через интернет или по сети"));
  od_css(api, "od-danger");
  od_set_row(api, od_icon_new("cloud", 22), _("Подключить по API"), _("Текст документов уходит на чужой сервер и может утечь"), soft("plus", _("Добавить"), G_CALLBACK(on_add), a));

  GtkWidget *b = od_set_group(p, _("Поведение"));
  od_set_row(b, od_icon_new("pencil", 22), _("Спрашивать перед правкой"), _("Показывать, что изменится, и ждать вашего согласия"), od_switch_new(od_setting_bool("ai_confirm", TRUE), on_confirm, a));
  od_set_row(b, od_icon_new("history", 22), _("Помнить чаты"), _("Хранится только на этом устройстве, не дольше 30 дней"), od_switch_new(od_setting_bool("ai_history", TRUE), on_history, a));
  gtk_widget_show_all(p);
}

static gboolean list_visible(Ai *a) { return !g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(a->stack)), "list"); }

static gboolean refill_idle(gpointer data) {
  Ai *a = data;
  a->back_id = 0;
  fill_list(a);
  return G_SOURCE_REMOVE;
}
static void on_services(gpointer data) { Ai *a = data; if (list_visible(a) && !a->back_id) a->back_id = g_idle_add(refill_idle, a); }

static void on_preset(GtkWidget *b, Ai *a) { open_edit(a, od_service_new(g_object_get_data(G_OBJECT(b), "od-preset")), TRUE); }

static void on_paste_changed(GtkWidget *e, Ai *a) {
  OdPasted p;
  const char *t = gtk_entry_get_text(GTK_ENTRY(e));
  GtkWidget *go = g_object_get_data(G_OBJECT(e), "od-go");
  gboolean ok = od_paste_parse(t, &p);
  od_pasted_clear(&p);
  gtk_widget_set_sensitive(go, ok);
}

static OdService *from_paste(const char *t, char **key) {
  OdPasted p;
  if (!od_paste_parse(t, &p)) return NULL;
  OdService *s = od_service_new(p.preset);
  g_free(s->url);
  s->url = g_strdup(p.url);
  if (p.model) s->model = g_strdup(p.model);
  *key = p.key ? g_strdup(p.key) : NULL;
  od_pasted_clear(&p);
  return s;
}

static void use_text(Ai *a, GtkWidget *w, const char *t) {
  char *key = NULL;
  OdService *s = t ? from_paste(t, &key) : NULL;
  if (!s) { od_toast(w, _("Не вижу здесь адреса сервера или ключа")); return; }
  open_edit(a, s, TRUE);
  if (key) {
    gtk_entry_set_text(GTK_ENTRY(a->e_key), key);
    memset(key, 0, strlen(key));
    g_free(key);
  }
  test_soon(a, 50);
}

static void on_paste_go(GtkWidget *b, GtkWidget *entry) {
  Ai *a = g_object_get_data(G_OBJECT(entry), "od-ai");
  char *t = g_strdup(gtk_entry_get_text(GTK_ENTRY(entry)));
  gtk_entry_set_text(GTK_ENTRY(entry), "");
  use_text(a, entry, t);
  g_free(t);
}

static void on_file(GtkWidget *b, Ai *a) {
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Файл с настройками"), GTK_WINDOW(gtk_widget_get_toplevel(b)), GTK_FILE_CHOOSER_ACTION_OPEN, _("Открыть"), _("Отмена"));
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) {
    char *f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n)), *t = NULL;
    GStatBuf st;
    if (f && g_stat(f, &st) == 0 && S_ISREG(st.st_mode) && st.st_size < 64 * 1024) g_file_get_contents(f, &t, NULL, NULL);
    use_text(a, b, t);
    if (t) memset(t, 0, strlen(t));
    g_free(t); g_free(f);
  }
  g_object_unref(n);
}

static GtkWidget *tiles(Ai *a, gboolean local) {
  GtkWidget *f = gtk_flow_box_new();
  gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(f), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(f), TRUE);
  gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(f), 2);
  gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(f), 4);
  gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(f), 8);
  gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(f), 8);
  int n;
  const OdPreset *p = od_presets(&n);
  for (int i = 0; i <= n; i++) {
    if (i < n && (p[i].local != local || p[i].proto >= OD_PROTO_ACP)) continue;
    GtkWidget *b = gtk_button_new(), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10), *l = label(i < n ? p[i].name : _("Другой адрес"), "od-set-name");
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    od_css(b, "od-tile");
    gtk_widget_set_can_focus(b, FALSE);
    gtk_box_pack_start(GTK_BOX(h), i < n ? od_logo_image_new(p[i].logo, 22) : od_icon_new("server", 22), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), l, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(b), h);
    g_object_set_data(G_OBJECT(b), "od-preset", (gpointer)(i < n ? p[i].id : "custom"));
    g_signal_connect(b, "clicked", G_CALLBACK(on_preset), a);
    gtk_container_add(GTK_CONTAINER(f), b);
  }
  GList *k = gtk_container_get_children(GTK_CONTAINER(f));
  for (GList *l = k; l; l = l->next) gtk_widget_set_can_focus(l->data, FALSE);
  g_list_free(k);
  return f;
}

static void fill_add(Ai *a) {
  GtkWidget *p = a->add_box;
  empty(p);
  GtkWidget *hd = sub_head(a, NULL, _("Подключить ИИ"));
  gtk_box_pack_end(GTK_BOX(hd), od_figure_new(OD_FIG_PLUG), FALSE, FALSE, 4);
  gtk_box_pack_start(GTK_BOX(p), hd, FALSE, FALSE, 0);
  GtkWidget *g = od_set_group(p, _("Вставьте что есть")), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *e = gtk_entry_new(), *go = od_primary_button_new(_("Дальше"));
  od_css(v, "od-set-row");
  gtk_entry_set_placeholder_text(GTK_ENTRY(e), _("Адрес, ключ, строки из .env или команда curl"));
  gtk_widget_set_sensitive(go, FALSE);
  g_object_set_data(G_OBJECT(e), "od-go", go);
  g_object_set_data(G_OBJECT(e), "od-ai", a);
  g_signal_connect(e, "changed", G_CALLBACK(on_paste_changed), a);
  g_signal_connect(e, "activate", G_CALLBACK(on_paste_go), e);
  g_signal_connect(go, "clicked", G_CALLBACK(on_paste_go), e);
  gtk_box_pack_start(GTK_BOX(h), e, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(h), soft("file-text", _("Из файла"), G_CALLBACK(on_file), a), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), go, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), h, FALSE, FALSE, 0);
  GtkWidget *d = label(_("Docs сам найдёт адрес, ключ и модель и узнает сервис"), "od-set-desc");
  gtk_label_set_line_wrap(GTK_LABEL(d), TRUE);
  gtk_box_pack_start(GTK_BOX(v), d, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(g), v, FALSE, FALSE, 0);

  gtk_box_pack_start(GTK_BOX(p), label(_("Своя программа или домашний сервер"), "od-set-head"), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(p), tiles(a, TRUE), FALSE, FALSE, 0);
  GtkWidget *red = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12), *w = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
  od_css(red, "od-redzone");
  GtkWidget *t = label(_("Сервисы в интернете получают текст ваших документов. Данные могут утечь."), "od-set-desc");
  gtk_label_set_line_wrap(GTK_LABEL(t), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(t), 30);
  gtk_box_pack_start(GTK_BOX(w), od_icon_new("alert-triangle", 18), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(w), t, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(red), w, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(red), tiles(a, FALSE), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(p), red, FALSE, FALSE, 0);
  gtk_widget_show_all(p);
}

void od_settings_ai_add(GtkWidget *section) {
  Ai *a = g_object_get_data(G_OBJECT(section), "od-ai");
  if (a->s) od_settings_ai_back(section);
  fill_add(a);
  show(a, a->add_box, "add");
}

static void set_status(Ai *a, const char *icon, const char *text, const char *css) {
  GtkStyleContext *c = gtk_widget_get_style_context(a->status);
  gtk_style_context_remove_class(c, "od-good");
  gtk_style_context_remove_class(c, "od-danger");
  if (css) gtk_style_context_add_class(c, css);
  if (icon) od_icon_set_name(a->status_icon, icon);
  gtk_label_set_text(GTK_LABEL(a->status_text), text ? text : "");
  gtk_widget_set_visible(a->status, text != NULL);
  gtk_widget_hide(a->trust);
}

static void update_warn(Ai *a) {
  if (od_service_is_cli(a->s)) {
    gtk_label_set_text(GTK_LABEL(g_object_get_data(G_OBJECT(a->warn), "od-text")), a->s->access == OD_CLI_FULL
      ? _("Программа сможет без спроса менять файлы проекта и выполнять команды. Текст документов уйдёт на сервер выбранной в ней модели.")
      : _("Программа работает на этом компьютере, но текст документов отправляет на сервер выбранной в ней модели."));
    gtk_widget_show(a->warn);
    return;
  }
  OdPlace p = od_place(a->s->url);
  const char *t = NULL;
  a->s->has_key = a->s->has_key || *gtk_entry_get_text(GTK_ENTRY(a->e_key));
  if (!a->s->url || !*a->s->url) t = NULL;
  else if (od_place_exposed_key(a->s)) t = _("Ключ пойдёт по открытому соединению, его могут перехватить. Используйте адрес с https.");
  else if (p == OD_PLACE_INTERNET) t = _("Текст документов будет уходить на этот сервер. Данные могут утечь.");
  else if (cloud_model(a->s)) t = _("Эта модель работает не на вашем компьютере, а в облаке её владельца.");
  else if (p == OD_PLACE_LAN && !g_ascii_strncasecmp(a->s->url, "http:", 5)) t = _("Данные идут по домашней сети без шифрования. Подключайте только свой сервер.");
  gtk_label_set_text(GTK_LABEL(g_object_get_data(G_OBJECT(a->warn), "od-text")), t ? t : "");
  gtk_widget_set_visible(a->warn, t != NULL);
}

static void set_str(char **dst, const char *v) {
  char *t = g_strstrip(g_strdup(v ? v : ""));
  g_free(*dst);
  *dst = t;
}

static char *buffer_text(GtkWidget *view) {
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
  GtkTextIter x, y;
  gtk_text_buffer_get_bounds(b, &x, &y);
  return gtk_text_buffer_get_text(b, &x, &y, FALSE);
}

static void key_kept(gboolean ok, gpointer entry) {
  if (!ok) gtk_entry_set_placeholder_text(GTK_ENTRY(entry), _("Ключ действует, пока Docs открыт: хранилища паролей нет"));
  g_object_unref(entry);
}

static void take_fields(Ai *a) {
  OdService *s = a->s;
  if (od_service_is_cli(s)) {
    char *old = g_strdup(s->url), *cmd = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(a->e_url)))), *url = g_strconcat("cli:", cmd, NULL), *t = buffer_text(a->e_instr);
    set_str(&s->name, gtk_entry_get_text(GTK_ENTRY(a->e_name)));
    if (!*s->name) set_str(&s->name, cmd);
    set_str(&s->url, url);
    if (g_strcmp0(old, s->url)) s->consent = FALSE;
    set_str(&s->model, gtk_entry_get_text(GTK_ENTRY(a->e_model)));
    if (!*s->model) set_str(&s->model, "default");
    set_str(&s->instructions, t);
    g_free(old); g_free(cmd); g_free(url); g_free(t);
    return;
  }
  char *old = od_url_host(s->url), *t;
  set_str(&s->name, gtk_entry_get_text(GTK_ENTRY(a->e_name)));
  if (!*s->name) set_str(&s->name, _("Мой сервер"));
  set_str(&s->url, gtk_entry_get_text(GTK_ENTRY(a->e_url)));
  while (*s->url && s->url[strlen(s->url) - 1] == '/') s->url[strlen(s->url) - 1] = 0;
  char *now = od_url_host(s->url);
  if (strcmp(old, now)) { s->consent = s->insecure = FALSE; g_clear_pointer(&s->cert, g_free); }
  g_free(old); g_free(now);
  char *model = g_strdup(gtk_entry_get_text(GTK_ENTRY(a->e_model)));
  if (g_strcmp0(g_strstrip(model), s->model)) s->text_tools = FALSE;
  set_str(&s->model, model);
  g_free(model);
  set_str(&s->key_header, gtk_entry_get_text(GTK_ENTRY(a->e_keyhead)));
  if (!*s->key_header) g_clear_pointer(&s->key_header, g_free);
  t = buffer_text(a->e_head); set_str(&s->headers, t); g_free(t);
  t = buffer_text(a->e_instr); set_str(&s->instructions, t); g_free(t);
  const char *k = gtk_entry_get_text(GTK_ENTRY(a->e_key));
  if (*k && a->has_typed_key) {
    od_service_set_key(s, k, key_kept, g_object_ref(a->e_key));
    a->has_typed_key = FALSE;
    a->filling = TRUE;
    gtk_entry_set_text(GTK_ENTRY(a->e_key), "");
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->e_key), _("Ключ сохранён в хранилище паролей"));
    a->filling = FALSE;
  }
  s->drop = 0;
}

static void update_go(Ai *a) {
  if (od_service_is_cli(a->s)) { if (a->go) gtk_widget_set_sensitive(a->go, *gtk_entry_get_text(GTK_ENTRY(a->e_url)) != 0); return; }
  if (a->go) gtk_widget_set_sensitive(a->go, *gtk_entry_get_text(GTK_ENTRY(a->e_url)) && *gtk_entry_get_text(GTK_ENTRY(a->e_model)));
}

static void set_model(Ai *a, const char *m) {
  a->filling = TRUE;
  gtk_entry_set_text(GTK_ENTRY(a->e_model), m && !(od_service_is_cli(a->s) && !strcmp(m, "default")) ? m : "");
  a->filling = FALSE;
  set_str(&a->s->model, m);
  a->s->text_tools = FALSE;
  a->dirty = TRUE;
  update_warn(a);
  update_go(a);
}

static void busy(Ai *a, gboolean on) {
  if (on) od_icon_play(od_button_get_icon(a->busy));
  gtk_widget_set_sensitive(a->busy, !on);
}

static void fill_extras(Ai *a);

static const char *pick_model(OdService *s) {
  static const char *const bad[] = {"vision-only", "base", "guard", "coder-base", "ocr"};
  for (guint i = 0; i < s->models->len; i++) {
    OdModel *m = s->models->pdata[i];
    gboolean ok = m->tools != 0;
    for (guint k = 0; k < G_N_ELEMENTS(bad) && ok; k++) ok = !strstr(m->id, bad[k]);
    if (ok) return m->id;
  }
  return ((OdModel *)s->models->pdata[0])->id;
}

static void models_got(const char *error, OdFail fail, const char *cert, gpointer data) {
  Ai *a = data;
  busy(a, FALSE);
  if (error) {
    set_status(a, "alert-triangle", error, "od-danger");
    if (fail == OD_FAIL_TLS && cert) {
      g_free(a->seen_cert);
      a->seen_cert = g_strdup(cert);
      gtk_widget_show(a->trust);
    }
    return;
  }
  if (od_service_is_cli(a->s)) {
    char *dir = od_cli_find(od_cli_command(a->s)), *t = g_strdup_printf(_("Готово к работе: %s"), dir ? dir : "");
    set_status(a, "plug-connected", t, "od-good");
    g_free(t); g_free(dir);
    fill_extras(a);
    if (!a->draft) od_services_save();
    update_go(a);
    return;
  }
  int n = a->s->models->len;
  if ((!a->s->model || !*a->s->model) && n) set_model(a, pick_model(a->s));
  char *t = g_strdup_printf(_("Работает. Найдено: %d %s"), n, od_plural(n, "модель", "модели", "моделей", "model", "models"));
  set_status(a, "plug-connected", t, "od-good");
  g_free(t);
  od_service_logo_refresh(a->s);
  if (!a->draft) od_services_save();
  update_go(a);
}

static void set_logo(Ai *a) {
  const OdPreset *p = od_preset(a->s->preset);
  empty(a->logo);
  gtk_container_add(GTK_CONTAINER(a->logo), a->draft ? od_logo_image_new(p ? p->logo : NULL, 34) : od_service_logo_new(a->s, 34));
  gtk_widget_show_all(a->logo);
}

static void fetch(Ai *a) {
  od_fetch_models(a->s, a->test, models_got, a);
}

static void probe_got(const char *preset, const char *url, gboolean key, const char *error, gpointer data) {
  Ai *a = data;
  if (!preset) {
    char *host = od_url_host(url);
    gboolean silent = error && strstr(error, host);
    g_free(host);
    if (!silent) { fetch(a); return; }
    busy(a, FALSE);
    set_status(a, "alert-triangle", error, "od-danger");
    return;
  }
  const OdPreset *p = od_preset(preset);
  if (strcmp(preset, "custom") || !strcmp(a->s->preset, "custom")) set_str(&a->s->preset, preset);
  if (p) {
    a->s->proto = p->proto;
    if (a->draft && !strcmp(a->s->name, _("Мой сервер"))) {
      set_str(&a->s->name, p->name);
      a->filling = TRUE;
      gtk_entry_set_text(GTK_ENTRY(a->e_name), p->name);
      a->filling = FALSE;
    }
  }
  set_str(&a->s->url, url);
  a->filling = TRUE;
  gtk_entry_set_text(GTK_ENTRY(a->e_url), url);
  a->filling = FALSE;
  set_logo(a);
  if (key && !a->s->has_key) {
    busy(a, FALSE);
    set_status(a, "key", _("Сервер найден. Ему нужен ключ."), NULL);
    gtk_widget_grab_focus(a->e_key);
    return;
  }
  fetch(a);
}

static void test(Ai *a) {
  if (a->test) { g_cancellable_cancel(a->test); g_object_unref(a->test); }
  a->test = g_cancellable_new();
  take_fields(a);
  update_warn(a);
  if (!*a->s->url) { set_status(a, NULL, NULL, NULL); return; }
  if (od_service_is_cli(a->s)) {
    if (!*od_cli_command(a->s)) { set_status(a, NULL, NULL, NULL); return; }
    busy(a, TRUE);
    set_status(a, "plug", _("Запускаю и спрашиваю, что она умеет…"), NULL);
    fetch(a);
    return;
  }
  const OdPreset *p = od_preset(a->s->preset);
  if (p && !p->local && !a->s->has_key) { set_status(a, "key", _("Введите ключ, чтобы проверить связь"), NULL); return; }
  busy(a, TRUE);
  set_status(a, "plug", _("Проверяю связь…"), NULL);
  if (p && !p->local && !strcmp(p->url, a->s->url)) fetch(a);
  else if (a->s->proto == OD_PROTO_ANTHROPIC || a->s->proto == OD_PROTO_GEMINI) fetch(a);
  else od_probe(a->s->url, a->test, probe_got, a);
}

static gboolean test_cb(gpointer data) { Ai *a = data; a->test_id = 0; test(a); return G_SOURCE_REMOVE; }
static void test_soon(Ai *a, int ms) { if (a->test_id) g_source_remove(a->test_id); a->test_id = g_timeout_add(ms, test_cb, a); }
static void on_test(GtkWidget *b, Ai *a) { test(a); }

static void on_field(GtkWidget *e, Ai *a) {
  if (a->filling) return;
  a->dirty = TRUE;
  if (e == a->e_key) a->has_typed_key = TRUE;
  if (od_service_is_cli(a->s)) { if (e == a->e_url) test_soon(a, 1200); update_go(a); return; }
  if (e == a->e_url) { set_str(&a->s->url, gtk_entry_get_text(GTK_ENTRY(e))); update_warn(a); }
  if (e == a->e_url || e == a->e_key) test_soon(a, 900);
  if (e == a->e_model) { set_str(&a->s->model, gtk_entry_get_text(GTK_ENTRY(e))); update_warn(a); }
  update_go(a);
}

static void on_trust(GtkWidget *b, Ai *a) {
  a->s->insecure = TRUE;
  set_str(&a->s->cert, a->seen_cert);
  test(a);
}

static void on_eye(GtkWidget *b, Ai *a) {
  gboolean v = !gtk_entry_get_visibility(GTK_ENTRY(a->e_key));
  gtk_entry_set_visibility(GTK_ENTRY(a->e_key), v);
}
static void on_key_page(GtkWidget *b, const char *url) { od_open_link(b, url); }

static void on_model(GtkWidget *row, Ai *a) { set_model(a, g_object_get_data(G_OBJECT(row), "od-model")); if (!a->draft) od_services_save(); }

static void filter(GtkEntry *e, GtkWidget *box) {
  char *q = g_utf8_casefold(gtk_entry_get_text(e), -1);
  GList *k = gtk_container_get_children(GTK_CONTAINER(box));
  for (GList *l = k; l; l = l->next) {
    char *f = g_utf8_casefold(g_object_get_data(G_OBJECT(l->data), "od-find"), -1);
    gtk_widget_set_visible(l->data, !*q || strstr(f, q));
    g_free(f);
  }
  g_list_free(k);
  g_free(q);
}

static char *tokens(int n) { return n >= 1000000 ? g_strdup_printf("%.3gM", n / 1e6) : g_strdup_printf("%dK", (n + 512) / 1024); }

static void on_models(GtkWidget *b, Ai *a) {
  GPtrArray *m = a->s->models;
  if (!m->len) { test(a); return; }
  GtkWidget *p = od_popover_new(b), *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *sw = gtk_scrolled_window_new(NULL, NULL);
  if (m->len > 10) {
    GtkWidget *e = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(e), _("Найти модель"));
    g_signal_connect(e, "changed", G_CALLBACK(filter), list);
    gtk_widget_set_margin_bottom(e, 4);
    gtk_box_pack_start(GTK_BOX(od_popover_box(p)), e, FALSE, FALSE, 0);
  }
  for (guint i = 0; i < m->len; i++) {
    OdModel *x = m->pdata[i];
    char *ctx = x->context ? tokens(x->context) : NULL;
    GtkWidget *r = od_menu_row_new(NULL, x->name ? x->name : x->id, ctx);
    g_free(ctx);
    if (!g_strcmp0(x->id, a->s->model)) od_css(r, "od-current");
    g_object_set_data_full(G_OBJECT(r), "od-model", g_strdup(x->id), g_free);
    g_object_set_data_full(G_OBJECT(r), "od-find", g_strconcat(x->id, " ", x->name, NULL), g_free);
    g_signal_connect(r, "clicked", G_CALLBACK(on_model), a);
    g_signal_connect_swapped(r, "clicked", G_CALLBACK(gtk_popover_popdown), p);
    gtk_box_pack_start(GTK_BOX(list), r, FALSE, FALSE, 0);
  }
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
  gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(sw), TRUE);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 340);
  od_css(sw, "od-ai-hscroll");
  gtk_container_add(GTK_CONTAINER(sw), list);
  gtk_box_pack_start(GTK_BOX(od_popover_box(p)), od_fog_wrap(sw, 0x101010, OD_FOG_TOP | OD_FOG_BOTTOM), FALSE, FALSE, 0);
  gtk_widget_show_all(od_popover_box(p));
  od_popover_once(p);
  gtk_popover_popup(GTK_POPOVER(p));
}

static const double temps[] = {-1, 0.2, 0.7, 1};
static void seg_temp(int i, gpointer d) { ((Ai *)d)->s->temperature = temps[i]; ((Ai *)d)->dirty = TRUE; }
static void seg_think(int i, gpointer d) { ((Ai *)d)->s->think = i; ((Ai *)d)->dirty = TRUE; }
static void seg_tools(int i, gpointer d) { ((Ai *)d)->s->tools = i; ((Ai *)d)->s->text_tools = FALSE; ((Ai *)d)->dirty = TRUE; }
static void pick_proto(GtkWidget *w, int i, gpointer d) { Ai *a = d; a->s->proto = i; a->dirty = TRUE; test_soon(a, 50); }
static const int ctxs[] = {0, 4096, 8192, 16384, 32768, 65536, 131072, 262144, 1000000};
static void pick_ctx(GtkWidget *w, int i, gpointer d) { ((Ai *)d)->s->context = ctxs[i]; ((Ai *)d)->dirty = TRUE; }
static const int outs[] = {0, 1024, 2048, 4096, 8192, 16384, 32768};
static void pick_out(GtkWidget *w, int i, gpointer d) { ((Ai *)d)->s->max_tokens = outs[i]; ((Ai *)d)->dirty = TRUE; }
static const int waits[] = {60, 180, 600, 1800};
static void seg_wait(int i, gpointer d) { ((Ai *)d)->s->timeout = waits[i]; ((Ai *)d)->dirty = TRUE; }

static int near_i(const int *v, int n, int x) { int b = 0; for (int i = 0; i < n; i++) if (ABS(v[i] - x) < ABS(v[b] - x)) b = i; return b; }

static gboolean area_focus(GtkWidget *v, GdkEventFocus *e, GtkWidget *sw) {
  GtkStyleContext *c = gtk_widget_get_style_context(sw);
  if (e->in) gtk_style_context_add_class(c, "od-on"); else gtk_style_context_remove_class(c, "od-on");
  return FALSE;
}

static GtkWidget *area(Ai *a, const char *text, const char *hint, int height) {
  GtkWidget *v = gtk_text_view_new(), *sw = gtk_scrolled_window_new(NULL, NULL);
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(v), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(v), FALSE);
  gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(v)), text ? text : "", -1);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request(sw, -1, height);
  od_css(sw, "od-area");
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(v), 11); gtk_text_view_set_right_margin(GTK_TEXT_VIEW(v), 11);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(v), 9); gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(v), 9);
  g_signal_connect(v, "focus-in-event", G_CALLBACK(area_focus), sw);
  g_signal_connect(v, "focus-out-event", G_CALLBACK(area_focus), sw);
  gtk_container_add(GTK_CONTAINER(sw), v);
  g_object_set_data(G_OBJECT(v), "od-sw", sw);
  return v;
}

static GtkWidget *stacked(GtkWidget *group, const char *title, const char *sub, GtkWidget *w) {
  GtkWidget *r = od_set_row(group, NULL, title, sub, NULL), *v = gtk_widget_get_parent(g_object_get_data(G_OBJECT(r), "od-title"));
  gtk_widget_set_margin_top(w, 7);
  gtk_box_pack_start(GTK_BOX(v), w, FALSE, FALSE, 0);
  return r;
}

static void toggle_more(GtkWidget *b, GtkWidget *rev) {
  gboolean on = !gtk_revealer_get_reveal_child(GTK_REVEALER(rev));
  gtk_revealer_set_reveal_child(GTK_REVEALER(rev), on);
  od_icon_set_name(od_button_get_icon(b), on ? "chevron-down" : "chevron-right");
}

static void on_connect(GtkWidget *b, Ai *a) {
  take_fields(a);
  OdService *s = a->s;
  a->s = NULL;
  if (a->test) g_cancellable_cancel(a->test);
  if (a->test_id) { g_source_remove(a->test_id); a->test_id = 0; }
  od_service_add(s);
  od_service_set_current(s);
  od_service_logo_refresh(s);
  fill_list(a);
  show(a, a->list_box, "list");
  od_toast(a->stack, od_pixels_on() ? _("Подключено. Помощник открывается листком в верхней панели или Alt+A.") : _("Подключено. Помощник открывается звездой в верхней панели или Alt+A."));
}

static void on_remove(GtkWidget *b, Ai *a) {
  const char *labels[] = {_("Отключить"), _("Отмена")};
  char *t = g_strdup_printf(_("Отключить «%s»?"), a->s->name);
  int r = od_confirm(b, t, _("Адрес, настройки и ключ будут удалены из Docs. Сам сервис не изменится."), labels, 2);
  g_free(t);
  if (r != 0) return;
  if (a->test) g_cancellable_cancel(a->test);
  if (a->test_id) { g_source_remove(a->test_id); a->test_id = 0; }
  OdService *s = a->s;
  a->s = NULL;
  od_service_remove(s);
  fill_list(a);
  show(a, a->list_box, "list");
}

static GtkWidget *entry(Ai *a, const char *text, const char *hint) {
  GtkWidget *e = gtk_entry_new();
  gtk_entry_set_text(GTK_ENTRY(e), text ? text : "");
  gtk_entry_set_placeholder_text(GTK_ENTRY(e), hint);
  gtk_entry_set_width_chars(GTK_ENTRY(e), 8);
  g_signal_connect(e, "changed", G_CALLBACK(on_field), a);
  return e;
}

static void pick_item(Ai *a, char **to, GPtrArray *l, int i) { set_str(to, i > 0 ? ((OdModel *)l->pdata[i - 1])->id : ""); a->dirty = TRUE; }
static void pick_agent(GtkWidget *w, int i, gpointer d) { Ai *a = d; pick_item(a, &a->s->agent, a->s->agents, i); }
static void pick_effort(GtkWidget *w, int i, gpointer d) { Ai *a = d; pick_item(a, &a->s->effort, a->s->efforts, i); }

static GtkWidget *item_dropdown(Ai *a, GPtrArray *l, const char *now, OdDropdownCb cb) {
  const char **n = g_new0(const char *, l->len + 1);
  int at = 0;
  n[0] = _("Как в программе");
  for (guint i = 0; i < l->len; i++) { OdModel *m = l->pdata[i]; n[i + 1] = m->name ? m->name : m->id; if (!g_strcmp0(m->id, now)) at = i + 1; }
  GtkWidget *d = od_dropdown_new(n, l->len + 1, at, cb, a);
  g_free(n);
  return d;
}

static void fill_extras(Ai *a) {
  OdService *s = a->s;
  empty(a->extras);
  if (s->agents->len) od_set_row(a->extras, od_icon_new("brain", 22), _("Агент"), _("Кем программа работает: сборка, план или ваши агенты"), item_dropdown(a, s->agents, s->agent, pick_agent));
  if (s->efforts->len) od_set_row(a->extras, od_icon_new("bolt", 22), _("Усилие"), _("Больше усилий, лучше ответ и дольше ждать"), item_dropdown(a, s->efforts, s->effort, pick_effort));
  gtk_widget_show_all(a->extras);
}

static const char *access_note(int v) {
  return v == OD_CLI_READ ? _("Только читает файлы проекта. Команды и изменения запрещены.") : v == OD_CLI_ASK ? _("Читает сама, остальное спрашивает в чате.") : _("Меняет файлы проекта и выполняет команды без вопросов.");
}
static void seg_access(int i, gpointer d) { Ai *a = d; a->s->access = i; a->dirty = TRUE; gtk_label_set_text(GTK_LABEL(a->access_text), access_note(i)); update_warn(a); }
static void on_keep(GtkWidget *w, gboolean on, gpointer d) { ((Ai *)d)->s->keep = on; ((Ai *)d)->dirty = TRUE; }
static void on_others(GtkWidget *w, gboolean on, gpointer d) { ((Ai *)d)->s->others = on; ((Ai *)d)->dirty = TRUE; }

static void show_folder(Ai *a) {
  const char *f = a->s->folder;
  GtkWidget *l = g_object_get_data(G_OBJECT(a->e_folder), "od-text"), *x = g_object_get_data(G_OBJECT(a->e_folder), "od-clear");
  gtk_label_set_text(GTK_LABEL(l), f && *f ? f : _("Корень проекта, в котором лежит документ"));
  gtk_widget_set_visible(x, f && *f);
}
static void on_folder(GtkWidget *b, Ai *a) {
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Рабочая папка"), GTK_WINDOW(gtk_widget_get_toplevel(b)), GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, _("Выбрать"), _("Отмена"));
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) {
    char *f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
    if (f) { set_str(&a->s->folder, f); a->dirty = TRUE; show_folder(a); }
    g_free(f);
  }
  g_object_unref(n);
}
static void on_folder_clear(GtkWidget *b, Ai *a) { set_str(&a->s->folder, ""); a->dirty = TRUE; show_folder(a); }

static void status_box(Ai *a, GtkWidget *p);
static void buttons(Ai *a, GtkWidget *p);
static GtkWidget *more_box(GtkWidget *p);

static void open_program(Ai *a) {
  GtkWidget *p = a->edit_box;
  OdService *s = a->s;
  a->e_key = a->e_keyhead = a->e_head = NULL;
  gtk_box_pack_start(GTK_BOX(p), sub_head(a, a->logo, s->name), FALSE, FALSE, 0);
  GtkWidget *g = od_set_group(p, NULL), *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gboolean custom = !od_preset(s->preset);
  a->e_url = entry(a, od_cli_command(s), "my-agent --acp");
  if (custom) stacked(g, _("Команда запуска"), _("Подойдёт любая программа, которая понимает Agent Client Protocol (ACP)"), a->e_url);
  a->e_model = entry(a, !g_strcmp0(s->model, "default") ? "" : s->model, _("Как в программе"));
  gtk_box_pack_start(GTK_BOX(row), a->e_model, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(row), soft("chevron-down", _("Список"), G_CALLBACK(on_models), a), FALSE, FALSE, 0);
  stacked(g, _("Модель"), NULL, row);
  a->extras = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  od_css(a->extras, "od-set-rows");
  gtk_box_pack_start(GTK_BOX(g), a->extras, FALSE, FALSE, 0);
  fill_extras(a);
  status_box(a, p);

  g = od_set_group(p, _("Что ей можно"));
  const char *an[] = {_("Читать"), _("Спрашивать"), _("Всё самой")};
  row = od_set_row(g, od_icon_new("shield-lock", 22), _("Доступ к проекту"), access_note(s->access), od_segment_new(an, 3, s->access, seg_access, a));
  a->access_text = g_object_get_data(G_OBJECT(row), "od-sub");
  a->e_folder = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *clear = od_button_new("x", 18);
  g_signal_connect(clear, "clicked", G_CALLBACK(on_folder_clear), a);
  gtk_box_pack_start(GTK_BOX(a->e_folder), clear, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(a->e_folder), soft("folder-open", _("Выбрать"), G_CALLBACK(on_folder), a), FALSE, FALSE, 0);
  row = od_set_row(g, od_icon_new("folder", 22), _("Где открывать сеанс"), "-", a->e_folder);
  g_object_set_data(G_OBJECT(a->e_folder), "od-text", g_object_get_data(G_OBJECT(row), "od-sub"));
  g_object_set_data(G_OBJECT(a->e_folder), "od-clear", clear);
  if (s->proto != OD_PROTO_ACP)
    od_set_row(g, od_icon_new("plug", 22), _("Её другие подключения"), _("Почта, мессенджеры, GitHub и всё, что к ней подключено. Документ с чужим текстом мог бы ими воспользоваться."), od_switch_new(s->others, on_others, a));
  od_set_row(g, od_icon_new("history", 22), _("Оставлять чаты в её истории"), _("Иначе сеанс удаляется вместе с чатом"), od_switch_new(s->keep, on_keep, a));
  buttons(a, p);

  GtkWidget *v = more_box(p);
  g = od_set_group(v, NULL);
  a->e_name = entry(a, s->name, _("Программа"));
  stacked(g, _("Название"), NULL, a->e_name);
  if (!custom) stacked(g, _("Команда запуска"), NULL, a->e_url);
  a->e_instr = area(a, s->instructions, NULL, 76);
  stacked(g, _("Ваши пожелания"), _("Например: отвечай коротко, обращайся на «ты»"), g_object_get_data(G_OBJECT(a->e_instr), "od-sw"));

  gtk_widget_show_all(p);
  show_folder(a);
  a->filling = FALSE;
  set_status(a, NULL, NULL, NULL);
  update_warn(a);
  update_go(a);
  show(a, a->edit_box, "edit");
  if (*od_cli_command(s)) { test_soon(a, 250); gtk_window_set_focus(GTK_WINDOW(gtk_widget_get_toplevel(p)), NULL); }
}

static void status_box(Ai *a, GtkWidget *p) {
  a->status = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  od_css(a->status, "od-set-note");
  a->status_icon = od_icon_new("plug", 18);
  a->status_text = label("", "od-set-desc");
  gtk_label_set_line_wrap(GTK_LABEL(a->status_text), TRUE);
  gtk_label_set_line_wrap_mode(GTK_LABEL(a->status_text), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_max_width_chars(GTK_LABEL(a->status_text), 30);
  a->trust = soft("shield-check", _("Доверять серверу"), G_CALLBACK(on_trust), a);
  gtk_box_pack_start(GTK_BOX(a->status), a->status_icon, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(a->status), a->status_text, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(a->status), a->trust, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(p), a->status, FALSE, FALSE, 0);
  a->warn = od_set_note(p, "alert-triangle", "", "od-danger");
  GList *k = gtk_container_get_children(GTK_CONTAINER(a->warn));
  g_object_set_data(G_OBJECT(a->warn), "od-text", g_list_last(k)->data);
  g_list_free(k);
}

static void buttons(Ai *a, GtkWidget *p) {
  GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_margin_top(bar, 16);
  a->busy = soft("plug-connected", _("Проверить связь"), G_CALLBACK(on_test), a);
  if (a->draft) {
    a->go = od_primary_button_new(_("Подключить"));
    g_signal_connect(a->go, "clicked", G_CALLBACK(on_connect), a);
    gtk_box_pack_start(GTK_BOX(bar), a->go, FALSE, FALSE, 0);
  }
  gtk_box_pack_start(GTK_BOX(bar), a->busy, FALSE, FALSE, 0);
  if (!a->draft) {
    GtkWidget *rm = soft("trash", _("Отключить"), G_CALLBACK(on_remove), a);
    od_css(rm, "od-danger");
    gtk_box_pack_end(GTK_BOX(bar), rm, FALSE, FALSE, 0);
  }
  gtk_box_pack_start(GTK_BOX(p), bar, FALSE, FALSE, 0);
}

static GtkWidget *more_box(GtkWidget *p) {
  GtkWidget *more = od_button_new_with_label("chevron-right", _("Подробные настройки")), *rev = gtk_revealer_new(), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_halign(more, GTK_ALIGN_START);
  gtk_widget_set_margin_top(more, 18);
  gtk_revealer_set_transition_duration(GTK_REVEALER(rev), 220);
  g_signal_connect(more, "clicked", G_CALLBACK(toggle_more), rev);
  gtk_container_add(GTK_CONTAINER(rev), v);
  gtk_box_pack_start(GTK_BOX(p), more, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(p), rev, FALSE, FALSE, 0);
  return v;
}

static void open_edit(Ai *a, OdService *s, gboolean draft) {
  GtkWidget *p = a->edit_box;
  const OdPreset *pr = od_preset(s->preset);
  a->filling = TRUE;
  empty(p);
  a->s = s;
  a->draft = draft;
  a->from_list = list_visible(a);
  a->dirty = a->has_typed_key = FALSE;
  a->go = NULL;
  a->logo = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  set_logo(a);
  if (od_service_is_cli(s)) { open_program(a); return; }
  GtkWidget *h = sub_head(a, a->logo, draft && !pr ? _("Свой сервер") : s->name);
  gtk_box_pack_start(GTK_BOX(p), h, FALSE, FALSE, 0);

  GtkWidget *g = od_set_group(p, NULL), *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  a->e_url = entry(a, s->url, "http://192.168.1.10:11434");
  gtk_entry_set_input_purpose(GTK_ENTRY(a->e_url), GTK_INPUT_PURPOSE_URL);
  stacked(g, _("Адрес"), NULL, a->e_url);
  a->e_key = entry(a, "", s->has_key ? _("Ключ сохранён в хранилище паролей") : pr && pr->local ? _("Обычно не нужен") : _("Вставьте ключ"));
  gtk_entry_set_visibility(GTK_ENTRY(a->e_key), FALSE);
  gtk_entry_set_input_purpose(GTK_ENTRY(a->e_key), GTK_INPUT_PURPOSE_PASSWORD);
  GtkWidget *eye = od_button_new("eye", 20);
  g_signal_connect(eye, "clicked", G_CALLBACK(on_eye), a);
  gtk_box_pack_start(GTK_BOX(row), a->e_key, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(row), eye, FALSE, FALSE, 0);
  if (pr && pr->key_page) gtk_box_pack_start(GTK_BOX(row), soft("external-link", _("Получить ключ"), G_CALLBACK(on_key_page), (gpointer)pr->key_page), FALSE, FALSE, 0);
  stacked(g, _("Ключ"), NULL, row);
  row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  a->e_model = entry(a, s->model, _("Выберите из списка или впишите"));
  gtk_box_pack_start(GTK_BOX(row), a->e_model, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(row), soft("chevron-down", _("Список"), G_CALLBACK(on_models), a), FALSE, FALSE, 0);
  stacked(g, _("Модель"), NULL, row);

  status_box(a, p);
  buttons(a, p);
  GtkWidget *v = more_box(p);
  g = od_set_group(v, _("Ответы"));
  const char *tn[] = {_("Авто"), _("Точнее"), _("Обычно"), _("Свободнее")};
  od_set_row(g, od_icon_new("adjustments", 22), _("Характер"), _("Температура модели"), od_segment_new(tn, 4, s->temperature < 0 ? 0 : s->temperature < .45 ? 1 : s->temperature < .85 ? 2 : 3, seg_temp, a));
  const char *th[] = {_("Авто"), _("Выкл."), _("Вкл.")};
  od_set_row(g, od_icon_new("brain", 22), _("Размышления"), _("Медленнее, но лучше на сложных вопросах"), od_segment_new(th, 3, s->think, seg_think, a));
  const char *cn[] = {_("Авто"), "4K", "8K", "16K", "32K", "64K", "128K", "256K", "1M"}, *on[] = {_("Авто"), "1K", "2K", "4K", "8K", "16K", "32K"};
  od_set_row(g, od_icon_new("cpu", 22), _("Память на разговор"), _("Сколько текста помещается за раз. Больше нужно для длинных документов."), od_dropdown_new(cn, 9, near_i(ctxs, 9, s->context), pick_ctx, a));
  od_set_row(g, od_icon_new("text-size", 22), _("Длина ответа"), _("Предел в токенах"), od_dropdown_new(on, 7, near_i(outs, 7, s->max_tokens), pick_out, a));
  a->e_instr = area(a, s->instructions, NULL, 76);
  stacked(g, _("Ваши пожелания"), _("Например: отвечай коротко, обращайся на «ты»"), g_object_get_data(G_OBJECT(a->e_instr), "od-sw"));
  g = od_set_group(v, _("Соединение"));
  a->e_name = entry(a, s->name, _("Мой сервер"));
  stacked(g, _("Название"), NULL, a->e_name);
  const char *pn[] = {"OpenAI", "Ollama", "Anthropic", "Gemini"};
  od_set_row(g, od_icon_new("plug", 22), _("Протокол"), _("Docs определяет его сам"), od_dropdown_new(pn, 4, s->proto, pick_proto, a));
  const char *to[] = {_("Авто"), _("Родные"), _("Текстом")};
  od_set_row(g, od_icon_new("tools", 22), _("Вызов инструментов"), _("Как модель ищет и правит. «Текстом» подходит простым моделям."), od_segment_new(to, 3, s->tools, seg_tools, a));
  const char *wn[] = {_("1 мин"), _("3 мин"), _("10 мин"), _("30 мин")};
  od_set_row(g, od_icon_new("clock", 22), _("Ждать ответа"), _("Большие модели долго загружаются"), od_segment_new(wn, 4, near_i(waits, 4, s->timeout), seg_wait, a));
  a->e_keyhead = entry(a, s->key_header, "Authorization");
  stacked(g, _("Заголовок для ключа"), _("Если сервер ждёт ключ не в обычном месте"), a->e_keyhead);
  a->e_head = area(a, s->headers, NULL, 60);
  stacked(g, _("Дополнительные заголовки"), _("По одному в строке, «Имя: значение». Секреты сюда не пишите."), g_object_get_data(G_OBJECT(a->e_head), "od-sw"));

  gtk_widget_show_all(p);
  a->filling = FALSE;
  set_status(a, NULL, NULL, NULL);
  update_warn(a);
  update_go(a);
  show(a, a->edit_box, "edit");
  if (*s->url) test_soon(a, 250);
}

gboolean od_settings_ai_back(GtkWidget *section) {
  Ai *a = g_object_get_data(G_OBJECT(section), "od-ai");
  if (list_visible(a)) return FALSE;
  if (a->test) { g_cancellable_cancel(a->test); g_clear_object(&a->test); }
  if (a->test_id) { g_source_remove(a->test_id); a->test_id = 0; }
  if (a->s) {
    if (a->draft) {
      od_service_set_key(a->s, NULL, NULL, NULL);
      od_service_logo_forget(a->s);
      od_service_free(a->s);
      a->s = NULL;
      if (a->from_list) { fill_list(a); show(a, a->list_box, "list"); return TRUE; }
      fill_add(a);
      show(a, a->add_box, "add");
      return TRUE;
    }
    take_fields(a);
    a->s = NULL;
    od_services_save();
    od_services_changed();
  }
  fill_list(a);
  show(a, a->list_box, "list");
  return TRUE;
}

static void ai_free(gpointer p) {
  Ai *a = p;
  if (a->scan) { g_cancellable_cancel(a->scan); g_object_unref(a->scan); }
  if (a->test) { g_cancellable_cancel(a->test); g_object_unref(a->test); }
  if (a->test_id) g_source_remove(a->test_id);
  if (a->back_id) g_source_remove(a->back_id);
  if (a->s && a->draft) { od_service_set_key(a->s, NULL, NULL, NULL); od_service_free(a->s); }
  g_ptr_array_unref(a->near);
  g_free(a->seen_cert);
  g_free(a);
}

static void on_unmap(GtkWidget *w, Ai *a) {
  if (a->s && !a->draft && a->dirty) { take_fields(a); od_services_save(); a->dirty = FALSE; }
}

GtkWidget *od_settings_ai_new(void) {
  Ai *a = g_new0(Ai, 1);
  a->stack = gtk_stack_new();
  a->near = g_ptr_array_new_with_free_func(found_free);
  gtk_stack_set_transition_type(GTK_STACK(a->stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_stack_set_transition_duration(GTK_STACK(a->stack), 140);
  g_object_set_data_full(G_OBJECT(a->stack), "od-ai", a, ai_free);
  a->list_box = add_page(a, "list");
  a->add_box = add_page(a, "add");
  a->edit_box = add_page(a, "edit");
  od_services_watch(a->stack, on_services, a);
  g_signal_connect(a->stack, "unmap", G_CALLBACK(on_unmap), a);
  fill_list(a);
  if (od_ai_on()) scan(a);
  return a->stack;
}

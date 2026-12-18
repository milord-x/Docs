#include "platform/platform.h"
#include "theme.h"
#include "settings.h"
#include "outside.h"
#include "pixel/figure.h"
#include "pixel/leap.h"
#include "pixel/shelf.h"
#include "pixel/workshop.h"
#include "ai/service.h"
#include "doc.h"
#include "logo.h"
#include "mode.h"
#include "shell.h"
#include "store.h"
#include "spell.h"
#include "ui.h"
#include "util.h"
#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#endif
#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/gdkwayland.h>
#endif
#include <glib/gstdio.h>
#if defined(OD_HAVE_GIO_UNIX) && !defined(__APPLE__)
#define OD_FREEDESKTOP 1
#include <gio/gdesktopappinfo.h>
#endif
#include <string.h>

typedef struct {
  OdSettingsOps ops;
  GtkWidget *root, *nav, *stack, *ai;
  GtkWidget *btn[8], *shop, *shelf;
  gboolean compact, busy;
} Set;

static const struct { const char *id, *icon, *name; } sections[] = {
  {"general", "adjustments", N_("Основное")}, {"look", "palette", N_("Внешний вид")},
  {"docs", "file-text", N_("Документы")},     {"apps", "apps", N_("Открытие файлов")},
  {"ai", "brain", N_("ИИ-помощник")},      {"privacy", "shield-lock", N_("Приватность")},
  {"keys", "keyboard", N_("Горячие клавиши")}, {"about", "info-circle", N_("О программе")},
};

static void go(Set *s, const char *id);

void od_css(GtkWidget *w, const char *c) { gtk_style_context_add_class(gtk_widget_get_style_context(w), c); }

static GtkWidget *text(const char *s, const char *css, gboolean wrap) {
  GtkWidget *l = gtk_label_new(s);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  if (wrap) {
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 30);
    gtk_label_set_width_chars(GTK_LABEL(l), 8);
  }
  od_css(l, css);
  return l;
}

GtkWidget *od_set_headline(const char *title, const char *subtitle, int figure) {
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16), *w = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(w), text(title, "od-set-title", FALSE), FALSE, FALSE, 0);
  if (subtitle) gtk_box_pack_start(GTK_BOX(w), text(subtitle, "od-set-sub", TRUE), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), w, TRUE, TRUE, 0);
  if (figure >= 0) gtk_box_pack_end(GTK_BOX(h), od_figure_new(figure), FALSE, FALSE, 4);
  return h;
}

GtkWidget *od_set_page(const char *title, const char *subtitle) {
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  od_css(v, "od-set-page");
  if (title) gtk_box_pack_start(GTK_BOX(v), od_set_headline(title, subtitle, -1), FALSE, FALSE, 0);
  return v;
}

static GtkWidget *figure_page(const char *title, const char *subtitle, OdFigure kind) {
  GtkWidget *v = od_set_page(NULL, NULL);
  gtk_box_pack_start(GTK_BOX(v), od_set_headline(title, subtitle, kind), FALSE, FALSE, 0);
  return v;
}

void od_set_head(GtkWidget *page, const char *title) { gtk_box_pack_start(GTK_BOX(page), text(title, "od-set-head", TRUE), FALSE, FALSE, 0); }

GtkWidget *od_set_group(GtkWidget *page, const char *title) {
  if (title) od_set_head(page, title);
  GtkWidget *g = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  od_css(g, "od-set-group");
  if (!title) gtk_widget_set_margin_top(g, 14);
  gtk_box_pack_start(GTK_BOX(page), g, FALSE, FALSE, 0);
  return g;
}

GtkWidget *od_set_row(GtkWidget *group, GtkWidget *icon, const char *title, const char *sub, GtkWidget *control) {
  GtkWidget *r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
  od_css(r, "od-set-row");
  GList *kids = gtk_container_get_children(GTK_CONTAINER(group));
  if (kids) od_css(r, "od-set-next");
  g_list_free(kids);
  if (icon) { gtk_widget_set_valign(icon, GTK_ALIGN_CENTER); gtk_box_pack_start(GTK_BOX(r), icon, FALSE, FALSE, 0); }
  gtk_widget_set_valign(v, GTK_ALIGN_CENTER);
  GtkWidget *t = text(title, "od-set-name", TRUE);
  gtk_box_pack_start(GTK_BOX(v), t, FALSE, FALSE, 0);
  g_object_set_data(G_OBJECT(r), "od-title", t);
  if (sub) {
    GtkWidget *s = text(sub, "od-set-desc", TRUE);
    gtk_box_pack_start(GTK_BOX(v), s, FALSE, FALSE, 0);
    g_object_set_data(G_OBJECT(r), "od-sub", s);
  }
  gtk_box_pack_start(GTK_BOX(r), v, TRUE, TRUE, 0);
  if (control) { gtk_widget_set_valign(control, GTK_ALIGN_CENTER); gtk_box_pack_end(GTK_BOX(r), control, FALSE, FALSE, 0); }
  if (control && !GTK_IS_SWITCH(control)) {
    g_object_set_data(G_OBJECT(r), "od-control", control);
    g_object_set_data(G_OBJECT(r), "od-words", v);
  }
  gtk_box_pack_start(GTK_BOX(group), r, FALSE, FALSE, 0);
  return r;
}

GtkWidget *od_set_note(GtkWidget *page, const char *icon, const char *s, const char *css) {
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10), *i = od_icon_new(icon, 18);
  od_css(h, "od-set-note");
  if (css) od_css(h, css);
  gtk_widget_set_valign(i, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(h), i, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), text(s, "od-set-desc", TRUE), TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(page), h, FALSE, FALSE, 0);
  return h;
}

typedef struct { void (*cb)(GtkWidget *, gboolean, gpointer); gpointer data; gboolean busy; } Sw;

static void sw_changed(GtkSwitch *w, GParamSpec *p, Sw *s) { if (!s->busy && s->cb) s->cb(GTK_WIDGET(w), gtk_switch_get_active(w), s->data); }

GtkWidget *od_switch_new(gboolean on, void (*cb)(GtkWidget *, gboolean, gpointer), gpointer data) {
  GtkWidget *w = gtk_switch_new();
  Sw *s = g_new0(Sw, 1);
  s->cb = cb;
  s->data = data;
  od_css(w, "od-switch");
  gtk_switch_set_active(GTK_SWITCH(w), on);
  g_object_set_data_full(G_OBJECT(w), "od-sw", s, g_free);
  g_signal_connect(w, "notify::active", G_CALLBACK(sw_changed), s);
  return w;
}

void od_switch_set(GtkWidget *w, gboolean on) {
  Sw *s = g_object_get_data(G_OBJECT(w), "od-sw");
  s->busy = TRUE;
  gtk_switch_set_active(GTK_SWITCH(w), on);
  s->busy = FALSE;
}

typedef struct { OdSegCb cb; gpointer data; } Seg;

static void seg_toggled(GtkToggleButton *b, Seg *s) {
  if (gtk_toggle_button_get_active(b)) s->cb(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "od-i")), s->data);
}

GtkWidget *od_segment_new(const char *const *names, int n, int active, OdSegCb cb, gpointer data) {
  GtkWidget *seg = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2), *first = NULL;
  Seg *s = g_new0(Seg, 1);
  s->cb = cb;
  s->data = data;
  od_css(seg, "od-segment");
  g_object_set_data_full(G_OBJECT(seg), "od-seg", s, g_free);
  for (int i = 0; i < n; i++) {
    GtkWidget *b = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(first), names[i]);
    gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(b), FALSE);
    if (!first) first = b;
    if (i == active) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE);
    g_object_set_data(G_OBJECT(b), "od-i", GINT_TO_POINTER(i));
    gtk_box_pack_start(GTK_BOX(seg), b, FALSE, FALSE, 0);
  }
  GList *kids = gtk_container_get_children(GTK_CONTAINER(seg));
  for (GList *l = kids; l; l = l->next) g_signal_connect(l->data, "toggled", G_CALLBACK(seg_toggled), s);
  g_list_free(kids);
  return seg;
}

typedef struct { Set *set; const char *key; const int *values; } Bind;

static void bool_set(GtkWidget *sw, gboolean on, gpointer data) {
  Bind *b = data;
  od_setting_set_bool(b->key, on);
  if (b->set->ops.apply) b->set->ops.apply(b->key, b->set->ops.data);
}

static void row_bool(Set *s, GtkWidget *g, const char *icon, const char *key, gboolean def, const char *title, const char *sub) {
  Bind *b = g_new0(Bind, 1);
  b->set = s;
  b->key = key;
  GtkWidget *sw = od_switch_new(od_setting_bool(key, def), bool_set, b);
  g_object_set_data_full(G_OBJECT(sw), "od-bind", b, g_free);
  od_set_row(g, icon ? od_icon_new(icon, 22) : NULL, title, sub, sw);
}

static void int_set(int i, gpointer data) {
  Bind *b = data;
  od_setting_set_int(b->key, b->values[i]);
  if (b->set->ops.apply) b->set->ops.apply(b->key, b->set->ops.data);
}

static void row_int(Set *s, GtkWidget *g, const char *icon, const char *key, int def, const char *const *names, const int *values, int n, const char *title, const char *sub) {
  Bind *b = g_new0(Bind, 1);
  b->set = s;
  b->key = key;
  b->values = values;
  int v = od_setting_int(key, def), a = 0;
  for (int i = 0; i < n; i++) if (values[i] == v) a = i;
  GtkWidget *seg = od_segment_new(names, n, a, int_set, b);
  g_object_set_data_full(G_OBJECT(seg), "od-bind", b, g_free);
  od_set_row(g, icon ? od_icon_new(icon, 22) : NULL, title, sub, seg);
}

static gboolean lang_idle(gpointer data) {
  gpointer *a = data;
  Set *s = a[0];
  s->ops.language(GPOINTER_TO_INT(a[1]), s->ops.data);
  g_free(a);
  return G_SOURCE_REMOVE;
}
static void lang_set(int i, gpointer data) {
  if (i < 0 ? od_lang_auto() : !od_lang_auto() && i == (int)od_lang()) return;
  gpointer *a = g_new(gpointer, 2);
  a[0] = data;
  a[1] = GINT_TO_POINTER(i);
  g_idle_add(lang_idle, a);
}

static const char *const hello[OD_LANG_N] = {"Hello!", "Привет!", "Сәлем!", "Привіт!", "Salom!", "Merhaba!", "Hallo!", "Bonjour !", "¡Hola!", "Olá!", "Ciao!", "Cześć!", "你好！", "こんにちは！", "안녕하세요!"};
static void hello_to(GtkWidget *l, int i) { gtk_label_set_text(GTK_LABEL(l), hello[i < 0 ? od_lang_of_system() : (OdLang)i]); }
static gboolean lang_over(GtkWidget *b, GdkEvent *e, GtkWidget *l) { hello_to(l, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "od-lang")) - 1); return FALSE; }
static gboolean lang_out(GtkWidget *b, GdkEvent *e, GtkWidget *l) { hello_to(l, od_lang()); return FALSE; }
static void lang_clicked(GtkWidget *b, GtkWidget *d) { g_object_set_data(G_OBJECT(d), "od-chosen", g_object_get_data(G_OBJECT(b), "od-lang")); gtk_dialog_response(GTK_DIALOG(d), 100); }

static void lang_pick(GtkWidget *from, Set *s) {
  od_css_add("dialog.od-dialog button.od-lang { background: #141414; border: 1px solid #262626; border-radius: 10px; padding: 9px 14px; }"
             "dialog.od-dialog button.od-lang:hover { background: #1f1f1f; border-color: #4a4a4a; }"
             "dialog.od-dialog button.od-lang.od-now { border-color: #fff; background: #1b1b1b; }"
             "dialog.od-dialog .od-lang-name { color: #fff; font-size: 15px; font-weight: 600; }"
             "dialog.od-dialog .od-lang-sub { color: #8f8f8f; font-size: 12px; }"
             "dialog.od-dialog .od-lang-hello { color: #fff; font-size: 20px; font-weight: 700; }");
  const char *labels[] = {_("Отмена")};
  GtkWidget *v, *d = od_dialog_open(from, _("Язык программы"), NULL, &v, labels, 1), *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14), *say = gtk_label_new(NULL), *grid = gtk_grid_new(), *sw = gtk_scrolled_window_new(NULL, NULL);
  gtk_box_pack_start(GTK_BOX(top), od_figure_new(OD_FIG_HELLO), FALSE, FALSE, 0);
  od_css(say, "od-lang-hello");
  hello_to(say, od_lang());
  gtk_box_pack_start(GTK_BOX(top), say, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), top, FALSE, FALSE, 4);
  gtk_grid_set_row_spacing(GTK_GRID(grid), 8); gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
  gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
  int wide = gtk_widget_get_allocated_width(gtk_widget_get_toplevel(from)) > 760 ? 3 : 2;
  for (int i = -1; i < OD_LANG_N; i++) {
    const OdLangInfo *l = od_lang_info(i < 0 ? od_lang_of_system() : (OdLang)i);
    GtkWidget *b = gtk_button_new(), *t = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *n = gtk_label_new(i < 0 ? _("Как в системе") : l->name), *e = gtk_label_new(i < 0 ? l->name : l->english);
    od_css(b, "od-lang"); od_css(n, "od-lang-name"); od_css(e, "od-lang-sub");
    if (i < 0 ? od_lang_auto() : !od_lang_auto() && i == (int)od_lang()) od_css(b, "od-now");
    gtk_label_set_xalign(GTK_LABEL(n), 0); gtk_label_set_xalign(GTK_LABEL(e), 0);
    gtk_box_pack_start(GTK_BOX(t), n, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(t), e, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(b), t);
    g_object_set_data(G_OBJECT(b), "od-lang", GINT_TO_POINTER(i + 1));
    g_signal_connect(b, "clicked", G_CALLBACK(lang_clicked), d);
    g_signal_connect(b, "enter-notify-event", G_CALLBACK(lang_over), say);
    g_signal_connect(b, "leave-notify-event", G_CALLBACK(lang_out), say);
    gtk_grid_attach(GTK_GRID(grid), b, (i + 1) % wide, (i + 1) / wide, 1, 1);
  }
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), MAX(200, gtk_widget_get_allocated_height(gtk_widget_get_toplevel(from)) - 230));
  gtk_widget_set_size_request(sw, wide * 190, -1);
  gtk_container_add(GTK_CONTAINER(sw), grid);
  gtk_box_pack_start(GTK_BOX(v), sw, TRUE, TRUE, 6);
  gtk_widget_show_all(d);
  int r = gtk_dialog_run(GTK_DIALOG(d)), chosen = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(d), "od-chosen")) - 1;
  gtk_widget_destroy(d);
  if (r == 100) lang_set(chosen, s);
}

static void open_backups(GtkWidget *b, gpointer d) {
  char *dir = od_backup_dir(), *uri = g_filename_to_uri(dir, NULL, NULL);
  g_mkdir_with_parents(dir, 0700);
  gtk_show_uri_on_window(GTK_WINDOW(gtk_widget_get_toplevel(b)), uri, GDK_CURRENT_TIME, NULL);
  g_free(dir); g_free(uri);
}

static GtkWidget *small_button(const char *icon, const char *label, GCallback cb, gpointer data) {
  GtkWidget *b = od_button_new_with_label(icon, label);
  od_css(b, "od-soft");
  g_signal_connect(b, "clicked", cb, data);
  return b;
}

static GtkWidget *page_general(Set *s) {
  static const int start[] = {0, 1}, save[] = {0, 1, 5, 10};
  GtkWidget *p = figure_page(_("Основное"), _("Язык, запуск и сохранение"), OD_FIG_SLIDERS), *g = od_set_group(p, NULL);
  od_set_row(g, od_icon_new("language", 22), _("Язык"), _("Меню, подсказки и ответы программы"), small_button(NULL, od_lang_info(od_lang())->name, G_CALLBACK(lang_pick), s));
  const char *starts[] = {_("Главная"), _("Последний документ")};
  row_int(s, g, "home", "start", 0, starts, start, 2, _("При запуске"), _("Что показать, если файл не выбран"));
  row_bool(s, g, "player-play", "splash", TRUE, _("Заставка при запуске"), od_pixels_on() ? _("Листик складывается из пикселей. Открытие файла это не задерживает") : _("Короткая анимация логотипа, она не задерживает открытие"));
  g = od_set_group(p, _("Форматы"));
  static const int two[] = {0, 1}, four[] = {0, 1, 2, 3};
  const char *clocks[] = {_("24 часа"), _("12 часов")}, *dates[] = {_("По языку"), "16.12.2026", "12/16/2026", "2026-12-16"}, *sizes[] = {_("Миллиметры"), _("Дюймы")};
  row_int(s, g, "clock", "clock12", 0, clocks, two, 2, _("Время"), _("20:41 или 8:41 PM"));
  row_int(s, g, "calendar", "date_format", 0, dates, four, 4, _("Дата"), _("В списке недавних, строке состояния и правках"));
  row_int(s, g, "ruler-2", "inches", 0, sizes, two, 2, _("Размер страниц"), _("Для страниц не из ряда A3, A4, A5, Letter, Legal"));
  g = od_set_group(p, _("Сохранение"));
  const char *saves[] = {_("Выкл."), _("1 мин"), _("5 мин"), _("10 мин")};
  row_int(s, g, "clock", "autosave", 0, saves, save, 4, _("Автосохранение"), _("Только для уже сохранённых файлов и только без потери данных"));
  row_bool(s, g, "copy-plus", "backup", TRUE, _("Копия оригинала"), _("Перед первой записью Docs откладывает исходный файл и хранит его 30 дней"));
  row_bool(s, g, "lifebuoy", "drafts", TRUE, _("Восстановление после сбоя"), _("Несохранённое каждые несколько секунд откладывается в черновик и ждёт вас на главной"));
  od_set_row(g, od_icon_new("folder", 22), _("Отложенные оригиналы"), _("Если правка не удалась, исходный файл лежит здесь"), small_button("folder-open", _("Открыть папку"), G_CALLBACK(open_backups), s));
  return p;
}

static void author_set(GtkWidget *e, gpointer data) { char *t = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(e)))); od_setting_set_string("author", t); g_free(t); }

static void row_author(GtkWidget *g) {
  GtkWidget *e = gtk_entry_new();
  char *was = od_setting_string("author", "");
  const char *sys = g_get_real_name();
  gtk_entry_set_text(GTK_ENTRY(e), was);
  gtk_entry_set_placeholder_text(GTK_ENTRY(e), sys && *sys && strcmp(sys, "Unknown") ? sys : g_get_user_name());
  gtk_entry_set_width_chars(GTK_ENTRY(e), 20);
  gtk_entry_set_max_length(GTK_ENTRY(e), 100);
  g_signal_connect(e, "changed", G_CALLBACK(author_set), NULL);
  od_set_row(g, od_icon_new("writing", 22), _("Ваше имя"), _("Подпись у предложенных правок и комментариев"), e);
  g_free(was);
}

static char *language_name(const char *tag) {
  static const struct { const char *code, *name; } names[] = {
    {"af", "Afrikaans"}, {"an", "Aragonés"}, {"ar", "العربية"}, {"be", "Беларуская"}, {"bg", "Български"}, {"bn", "বাংলা"}, {"br", "Brezhoneg"}, {"bs", "Bosanski"}, {"ca", "Català"},
    {"cs", "Čeština"}, {"cy", "Cymraeg"}, {"da", "Dansk"}, {"de", "Deutsch"}, {"el", "Ελληνικά"}, {"en", "English"}, {"eo", "Esperanto"}, {"es", "Español"}, {"et", "Eesti"}, {"eu", "Euskara"},
    {"fa", "فارسی"}, {"fi", "Suomi"}, {"fo", "Føroyskt"}, {"fr", "Français"}, {"ga", "Gaeilge"}, {"gd", "Gàidhlig"}, {"gl", "Galego"}, {"gu", "ગુજરાતી"}, {"he", "עברית"}, {"hi", "हिन्दी"}, {"hr", "Hrvatski"},
    {"hu", "Magyar"}, {"hy", "Հայերեն"}, {"id", "Bahasa Indonesia"}, {"is", "Íslenska"}, {"it", "Italiano"}, {"ka", "ქართული"}, {"kk", "Қазақша"}, {"ko", "한국어"}, {"ky", "Кыргызча"}, {"la", "Latina"},
    {"lb", "Lëtzebuergesch"}, {"lt", "Lietuvių"}, {"lv", "Latviešu"}, {"mk", "Македонски"}, {"mn", "Монгол"}, {"mr", "मराठी"}, {"ms", "Bahasa Melayu"}, {"nb", "Norsk bokmål"}, {"ne", "नेपाली"}, {"nl", "Nederlands"},
    {"nn", "Norsk nynorsk"}, {"oc", "Occitan"}, {"pl", "Polski"}, {"pt", "Português"}, {"ro", "Română"}, {"ru", "Русский"}, {"sk", "Slovenčina"}, {"sl", "Slovenščina"}, {"sq", "Shqip"}, {"sr", "Српски"}, {"sv", "Svenska"},
    {"sw", "Kiswahili"}, {"ta", "தமிழ்"}, {"te", "తెలుగు"}, {"tg", "Тоҷикӣ"}, {"tr", "Türkçe"}, {"tt", "Татарча"}, {"uk", "Українська"}, {"ur", "اردو"}, {"uz", "Oʻzbekcha"}, {"vi", "Tiếng Việt"}, {"zu", "isiZulu"}};
  char *code = g_strndup(tag, strcspn(tag, "_"));
  const char *land = strchr(tag, '_'), *name = NULL;
  for (guint i = 0; i < G_N_ELEMENTS(names); i++) if (!strcmp(names[i].code, code)) name = names[i].name;
  int same = 0;
  for (const char *const *t = od_spell_installed(); *t; t++) if (!strncmp(*t, code, strlen(code)) && (!(*t)[strlen(code)] || (*t)[strlen(code)] == '_')) same++;
  char *r = !name ? g_strdup(tag) : same > 1 && land ? g_strdup_printf("%s (%s)", name, land + 1) : g_strdup(name);
  g_free(code);
  return r;
}

static char *languages_text(void) {
  char **c = od_spell_chosen();
  for (char **t = c; *t; t++) { char *n = language_name(*t); g_free(*t); *t = n; }
  char *r = *c ? g_strjoinv(", ", c) : g_strdup(*od_spell_installed() ? _("Ни один язык не выбран") : _("Словари не найдены. Docs берёт словари Hunspell, установленные в системе"));
  g_strfreev(c);
  return r;
}

static void language_switched(GtkWidget *sw, gboolean on, gpointer data) {
  char **c = od_spell_chosen();
  const char *tag = g_object_get_data(G_OBJECT(sw), "od-tag");
  GString *s = g_string_new("");
  for (const char *const *t = od_spell_installed(); *t; t++)
    if (!strcmp(*t, tag) ? on : g_strv_contains((const char *const *)c, *t)) g_string_append_printf(s, "%s%s", s->len ? ";" : "", *t);
  od_setting_set_string("spell_languages", s->len ? s->str : "-");
  g_string_free(s, TRUE);
  g_strfreev(c);
}

static void choose_languages(GtkWidget *b, Set *s) {
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2), *sw = gtk_scrolled_window_new(NULL, NULL);
  char **c = od_spell_chosen();
  int n = 0;
  for (const char *const *t = od_spell_installed(); *t; t++, n++) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *l, *w = od_switch_new(g_strv_contains((const char *const *)c, *t), language_switched, NULL);
    char *name = language_name(*t);
    l = gtk_label_new(name);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    g_object_set_data_full(G_OBJECT(w), "od-tag", g_strdup(*t), g_free);
    gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(row), l, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(row), w, FALSE, FALSE, 0);
    gtk_widget_set_size_request(row, 320, 38);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
    g_free(name);
  }
  g_strfreev(c);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 380);
  GtkWidget *pen = od_figure_new(OD_FIG_PEN);
  gtk_widget_set_halign(pen, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(box), pen, FALSE, FALSE, 4);
  gtk_box_reorder_child(GTK_BOX(box), pen, 0);
  gtk_container_add(GTK_CONTAINER(sw), box);
  const char *labels[] = {_("Готово")};
  od_dialog(b, _("Языки проверки"), od_fog_wrap(sw, 0x0d0d0d, OD_FOG_TOP | OD_FOG_BOTTOM), labels, 1);
  char *text = languages_text();
  gtk_label_set_text(GTK_LABEL(g_object_get_data(G_OBJECT(b), "od-say")), text);
  g_free(text);
  if (s->ops.apply) s->ops.apply("spell", s->ops.data);
}

static void find_label(GtkWidget *w, gpointer data) {
  if (GTK_IS_LABEL(w) && gtk_style_context_has_class(gtk_widget_get_style_context(w), "od-set-desc")) *(GtkWidget **)data = w;
  else if (GTK_IS_CONTAINER(w)) gtk_container_foreach(GTK_CONTAINER(w), find_label, data);
}

static void spelling(Set *s, GtkWidget *p) {
  GtkWidget *g = od_set_group(p, _("Правописание"));
  row_bool(s, g, "text-spellcheck", "spell", TRUE, _("Проверять при правке"), _("Волнистая линия под ошибкой, варианты по правому клику. Всё на этом компьютере"));
  char *text = languages_text();
  GtkWidget *b = small_button("language", _("Выбрать…"), G_CALLBACK(choose_languages), s), *row = od_set_row(g, od_icon_new("language", 22), _("Языки проверки"), text, b), *say = NULL;
  find_label(row, &say);
  g_object_set_data(G_OBJECT(b), "od-say", say);
  gtk_widget_set_sensitive(b, *od_spell_installed() != NULL);
  g_free(text);
}

static GtkWidget *page_docs(Set *s) {
  static const int zoom[] = {0, 1, 2, 3}, mode[] = {0, 1};
  GtkWidget *p = figure_page(_("Документы"), _("Как открываются файлы и с какого места"), OD_FIG_BOOK), *g = od_set_group(p, _("Открытие"));
  const char *modes[] = {_("Просмотра"), _("Правки")};
  row_int(s, g, "eye", "open_mode", 0, modes, mode, 2, _("Открывать для"), _("PDF и книги всегда открываются для просмотра"));
  row_bool(s, g, "book", "remember_page", TRUE, _("Продолжать с места"), _("Возвращаться на страницу, где вы остановились"));
  row_bool(s, g, "layout-sidebar", "sidebar", FALSE, _("Боковая панель"), _("Сразу показывать страницы, слайды и оглавление"));
  g = od_set_group(p, _("Правки и комментарии"));
  row_author(g);
  spelling(s, p);
  g = od_set_group(p, _("Презентации"));
  row_bool(s, g, "presentation-analytics", "presenter", TRUE, _("Экран докладчика"), _("Если подключён второй экран: показ идёт на нём, а у вас заметки, время и следующий слайд"));
  g = od_set_group(p, _("PDF и книги"));
  const char *zooms[] = {_("Удобный"), _("По ширине"), _("Страница"), "100%"};
  row_int(s, g, "zoom-in", "page_zoom", 0, zooms, zoom, 4, _("Начальный масштаб"), NULL);
  return p;
}

#define APP "io.github.milord_x.Docs.desktop"
static const struct { const char *name, *exts, *icon; const char *types[12]; } families[] = {
  {N_("Документы"), "docx  doc  odt  rtf  dotx  ott", "x-office-document", {"application/vnd.openxmlformats-officedocument.wordprocessingml.document", "application/vnd.ms-word.document.macroEnabled.12", "application/msword", "application/vnd.oasis.opendocument.text", "application/rtf", "text/rtf", "application/vnd.openxmlformats-officedocument.wordprocessingml.template", "application/vnd.ms-word.template.macroEnabled.12", "application/msword-template", "application/vnd.oasis.opendocument.text-template", "application/vnd.oasis.opendocument.text-flat-xml"}},
  {N_("Таблицы"), "xlsx  xls  ods  csv  tsv", "x-office-spreadsheet", {"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", "application/vnd.ms-excel.sheet.macroEnabled.12", "application/vnd.ms-excel", "application/vnd.oasis.opendocument.spreadsheet", "text/csv", "text/tab-separated-values", "application/vnd.openxmlformats-officedocument.spreadsheetml.template", "application/vnd.ms-excel.template.macroEnabled.12", "application/vnd.oasis.opendocument.spreadsheet-template", "application/vnd.oasis.opendocument.spreadsheet-flat-xml"}},
  {N_("Презентации"), "pptx  ppt  odp  ppsx  potx", "x-office-presentation", {"application/vnd.openxmlformats-officedocument.presentationml.presentation", "application/vnd.ms-powerpoint.presentation.macroEnabled.12", "application/vnd.ms-powerpoint", "application/vnd.oasis.opendocument.presentation", "application/vnd.openxmlformats-officedocument.presentationml.slideshow", "application/vnd.ms-powerpoint.slideshow.macroEnabled.12", "application/vnd.openxmlformats-officedocument.presentationml.template", "application/vnd.ms-powerpoint.template.macroEnabled.12", "application/vnd.oasis.opendocument.presentation-template", "application/vnd.oasis.opendocument.presentation-flat-xml"}},
  {N_("PDF и страницы"), "pdf  djvu  xps", "application-pdf", {"application/pdf", "image/vnd.djvu", "image/vnd.djvu+multipage", "application/oxps", "application/vnd.ms-xpsdocument"}},
  {N_("Книги"), "epub  fb2  mobi  azw3", "application-epub+zip", {"application/epub+zip", "application/x-fictionbook+xml", "application/x-zip-compressed-fb2", "application/x-mobipocket-ebook", "application/vnd.amazon.mobi8-ebook"}},
  {N_("Комиксы"), "cbz  cbr  cb7  cbt", "application-x-cbr", {"application/vnd.comicbook+zip", "application/vnd.comicbook-rar", "application/x-cb7", "application/x-cbt"}},
  {"Markdown", "md  markdown", "text-markdown", {"text/markdown"}},
  {N_("Обычный текст"), "txt  nfo  rst  org", "text-plain", {"text/plain", "text/x-nfo", "text/x-rst", "text/org"}},
  {N_("Письма и блокноты"), "eml  ipynb", "message-rfc822", {"message/rfc822", "application/x-ipynb+json"}},
  {N_("Веб-страницы"), "html  xhtml", "text-html", {"text/html", "application/xhtml+xml"}},
  {N_("Изображения"), "png  jpg  tiff  webp  svg", "image-x-generic", {"image/png", "image/jpeg", "image/tiff", "image/webp", "image/svg+xml", "image/gif", "image/bmp"}},
};

#ifdef OD_FREEDESKTOP
static gboolean family_on(int f) {
  for (int i = 0; i < 12 && families[f].types[i]; i++) {
    GAppInfo *a = g_app_info_get_default_for_type(families[f].types[i], FALSE);
    gboolean ours = a && !g_strcmp0(g_app_info_get_id(a), APP);
    g_clear_object(&a);
    if (!ours) return FALSE;
  }
  return TRUE;
}

static void family_apply(int f, gboolean on) {
  GDesktopAppInfo *us = g_desktop_app_info_new(APP);
  for (int i = 0; i < 12 && families[f].types[i]; i++) {
    const char *t = families[f].types[i];
    if (on) { if (us) g_app_info_set_as_default_for_type(G_APP_INFO(us), t, NULL); continue; }
    GList *l = g_app_info_get_recommended_for_type(t);
    if (!l) l = g_app_info_get_all_for_type(t);
    GAppInfo *other = NULL;
    for (GList *k = l; k && !other; k = k->next) if (g_strcmp0(g_app_info_get_id(k->data), APP)) other = k->data;
    if (other) g_app_info_set_as_default_for_type(other, t, NULL);
    g_list_free_full(l, g_object_unref);
  }
  g_clear_object(&us);
}

static void family_set(GtkWidget *sw, gboolean on, gpointer data) {
  int f = GPOINTER_TO_INT(data);
  family_apply(f, on);
  if (family_on(f) != on) {
    od_switch_set(sw, !on);
    od_toast(sw, on ? _("Сначала установите Docs в систему") : _("Нет другой программы для этих файлов"));
  }
}

static void family_all(GtkWidget *b, GPtrArray *switches) {
  for (guint i = 0; i < switches->len; i++) {
    if (i >= 9) break;
    if (!gtk_switch_get_active(switches->pdata[i])) gtk_switch_set_active(switches->pdata[i], TRUE);
  }
}

static GtkWidget *page_apps(Set *s) {
  GtkWidget *p = figure_page(_("Открытие файлов"), _("Какие файлы система открывает в Docs двойным щелчком"), OD_FIG_FOLDER);
  GtkWidget *g = od_set_group(p, NULL);
  GPtrArray *sw = g_ptr_array_new();
  for (guint i = 0; i < G_N_ELEMENTS(families); i++) {
    GtkWidget *w = od_switch_new(family_on(i), family_set, GINT_TO_POINTER(i));
    char *themed = g_strdup(families[i].icon);
    GtkWidget *img = gtk_image_new_from_icon_name(themed, GTK_ICON_SIZE_DND);
    od_file_image_edge(img);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 28);
    g_free(themed);
    od_set_row(g, img, _(families[i].name), families[i].exts, w);
    g_ptr_array_add(sw, w);
  }
  GtkWidget *b = small_button("checks", _("Включить для всех документов"), G_CALLBACK(family_all), sw);
  g_object_set_data_full(G_OBJECT(b), "od-sw", sw, (GDestroyNotify)g_ptr_array_unref);
  gtk_widget_set_halign(b, GTK_ALIGN_START);
  gtk_widget_set_margin_top(b, 14);
  gtk_box_pack_start(GTK_BOX(p), b, FALSE, FALSE, 0);
  return p;
}

#else
static void open_system_apps(GtkWidget *b, gpointer d) {
#ifdef G_OS_WIN32
  od_open_link(b, "ms-settings:defaultapps");
#else
  od_open_link(b, "x-apple.systempreferences:");
#endif
}

static GtkWidget *page_apps(Set *s) {
  GtkWidget *p = figure_page(_("Открытие файлов"), _("Какие файлы система открывает в Docs двойным щелчком"), OD_FIG_FOLDER);
  GtkWidget *l = text(_("Программы по умолчанию выбираются в настройках системы: Docs уже есть в списке для документов, таблиц, презентаций и PDF."), "od-set-sub", TRUE);
  gtk_box_pack_start(GTK_BOX(p), l, FALSE, FALSE, 0);
  GtkWidget *b = small_button("external-link", _("Открыть настройки системы"), G_CALLBACK(open_system_apps), NULL);
  gtk_widget_set_halign(b, GTK_ALIGN_START);
  gtk_widget_set_margin_top(b, 14);
  gtk_box_pack_start(GTK_BOX(p), b, FALSE, FALSE, 0);
  return p;
}
#endif

static void refresh_size(GtkWidget *row, const char *what) {
  char *t = od_store_describe(what);
  gtk_label_set_text(GTK_LABEL(g_object_get_data(G_OBJECT(row), "od-sub")), t);
  g_free(t);
}

static void on_clear(GtkWidget *b, const char *what) {
  const char *labels[] = {_("Удалить"), _("Отмена")};
  if (od_confirm(b, _("Удалить эти данные?"), _("Сами документы останутся на месте."), labels, 2) != 0) return;
  od_store_clear(what);
  refresh_size(gtk_widget_get_ancestor(gtk_widget_get_parent(b), GTK_TYPE_BOX), what);
  od_toast(b, _("Удалено"));
}

static void row_clear(GtkWidget *g, const char *icon, const char *title, const char *what) {
  char *t = od_store_describe(what);
  od_set_row(g, od_icon_new(icon, 22), title, t, small_button("trash", _("Очистить"), G_CALLBACK(on_clear), (gpointer)what));
  g_free(t);
}

static gboolean kept(const char *what) { char *t = od_store_describe(what); gboolean r = strcmp(t, _("Пусто")) != 0; g_free(t); return r; }

static GtkWidget *page_privacy(Set *s) {
  GtkWidget *p = figure_page(_("Приватность"), _("Что Docs помнит и что покидает компьютер"), OD_FIG_LOCK);
  od_set_note(p, "shield-check", !od_ai_on() ? _("Docs не собирает статистику и никуда не отправляет документы.") : _("Docs не собирает статистику. Документ покидает программу только тогда, когда вы спрашиваете подключённого вами ИИ."), "od-good");
  if (od_outside_on()) od_set_note(p, "cloud-rain", _("Для погоды за окном сервис Open-Meteo получает примерное место выбранного города, раз в 15 минут, пока открыта главная. Выключается в разделе «Внешний вид»."), NULL);
  GtkWidget *g = od_set_group(p, _("Память программы"));
  row_bool(s, g, "history", "recents", TRUE, _("Недавние документы"), _("Список и превью на главной"));
  static const int most[] = {4, 8, 12, 16};
  const char *mosts[] = {"4", "8", "12", "16"};
  if (od_setting_int("recents_count", 8) > 16) od_setting_set_int("recents_count", 16);
  row_int(s, g, "layout-grid", "recents_count", 8, mosts, most, 4, _("Сколько показывать"), _("Новые встают первыми, самые старые уходят"));
  if (od_ai_on()) row_bool(s, g, "message-circle", "ai_history", TRUE, _("История чатов с ИИ"), _("Хранится только на этом устройстве, не дольше 30 дней"));
  row_bool(s, g, "external-link", "confirm_links", TRUE, _("Спрашивать перед открытием ссылок"), _("Показывать адрес, прежде чем открыть его в браузере"));
  row_bool(s, od_set_group(p, _("Защита")), "shield-check", "first_look", TRUE, _("Проверять незнакомые файлы"), _("Новый файл сначала открывается отдельно: без сети и без доступа к вашим документам"));
  g = od_set_group(p, _("Что сохранено на этом устройстве"));
  row_clear(g, "clock", _("Недавние"), "recents");
  row_clear(g, "photo", _("Превью документов"), "previews");
  row_clear(g, "book", _("Места в книгах и PDF"), "pages");
  if (od_ai_on() || kept("chats")) row_clear(g, "message-circle", _("Чаты с ИИ"), "chats");
  if (od_ai_on() || kept("texts")) row_clear(g, "folder", _("Тексты папок для поиска ИИ"), "texts");
  row_clear(g, "copy-plus", _("Копии оригиналов"), "backups");
  row_clear(g, "lifebuoy", _("Черновики после сбоя"), "drafts");
  return p;
}

static GtkWidget *page_keys(Set *s) {
  static const struct { const char *group; const char *rows[12][2]; } k[] = {
    {N_("Файл"), {{N_("Открыть файл"), "Ctrl O"}, {N_("Сохранить"), "Ctrl S"}, {N_("Сохранить как"), "Ctrl Shift S"}, {N_("Печать"), "Ctrl P"}, {N_("Соседний файл"), "Alt ← →"}, {N_("На главную"), "Alt Home"}, {N_("Закрыть окно"), "Ctrl W"}}},
    {N_("Правка"), {{N_("Режим правки"), "Ctrl E"}, {N_("Записывать правки в Word"), "Ctrl Shift E"}, {N_("Отменить"), "Ctrl Z"}, {N_("Повторить"), "Ctrl Y"}, {N_("Жирный"), "Ctrl B"}, {N_("Курсив"), "Ctrl I"}, {N_("Найти"), "Ctrl F"}, {N_("Найти и заменить"), "Ctrl H"}, {N_("Следующее совпадение"), "F3"}}},
    {N_("Вид"), {{N_("Полный экран"), "F11"}, {N_("Показ с первого слайда"), "F5"}, {N_("Показ с текущего слайда"), "Shift F5"}, {N_("Увеличить"), "Ctrl +"}, {N_("Уменьшить"), "Ctrl −"}, {N_("Реальный размер"), "Ctrl 0"}, {N_("По размеру окна"), "Ctrl 9"}}},
    {N_("Показ слайдов"), {{N_("Экран докладчика"), "P"}, {N_("Все слайды"), "G"}, {N_("Перо"), "D"}, {N_("Маркер"), "H"}, {N_("Стереть рисунки"), "E"}, {N_("Указка"), "L"}, {N_("Чёрный экран"), "B"}}},
    {N_("ИИ-помощник"), {{N_("Открыть или закрыть чат"), "Alt A"}, {N_("Отправить"), "Enter"}, {N_("Новая строка"), "Shift Enter"}, {N_("Остановить ответ"), "Esc"}}},
    {N_("Программа"), {{N_("Настройки"), "Ctrl ,"}, {N_("Горячие клавиши"), "F1"}}},
  };
  GtkWidget *p = figure_page(_("Горячие клавиши"), _("Работают в любой раскладке клавиатуры"), OD_FIG_KEYS);
  for (guint i = 0; i < G_N_ELEMENTS(k); i++) {
    if (!od_ai_on() && !strcmp(k[i].rows[0][1], "Alt A")) continue;
    GtkWidget *g = od_set_group(p, _(k[i].group));
    for (int j = 0; j < 12 && k[i].rows[j][0]; j++) {
      GtkWidget *keys = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
      char **parts = g_strsplit(k[i].rows[j][1], " ", -1);
      for (char **c = parts; *c; c++) {
        GtkWidget *l = gtk_label_new(od_key_word(*c));
        od_css(l, "od-key");
        gtk_box_pack_start(GTK_BOX(keys), l, FALSE, FALSE, 0);
      }
      g_strfreev(parts);
      od_css(od_set_row(g, NULL, _(k[i].rows[j][0]), NULL, keys), "od-set-tight");
    }
  }
  return p;
}

static const struct { const char *name, *what, *license, *url; } parts[] = {
  {"MuPDF", N_("PDF, EPUB, FB2, MOBI, XPS"), "AGPL-3.0", "https://mupdf.com"},
  {"DjVuLibre", "DjVu", "GPL-2.0+", "https://djvu.sourceforge.net"},
  {"GTK 3", N_("Окно и элементы управления"), "LGPL-2.1+", "https://gtk.org"},
  {"Pango, Cairo", N_("Текст и рисование"), "LGPL, MPL", "https://pango.org"},
  {"librsvg", N_("Векторные рисунки"), "LGPL-2.1+", "https://gitlab.gnome.org/GNOME/librsvg"},
  {"libxml2, libarchive, libgsf", N_("Чтение офисных форматов"), "MIT, BSD, LGPL", "https://gitlab.gnome.org/GNOME/libxml2"},
  {"MD4C", "Markdown", "MIT", "https://github.com/mity/md4c"},
  {"libsoup, JSON-GLib, libsecret", N_("Связь с ИИ и хранение ключей"), "LGPL-2.1+", "https://libsoup.gnome.org"},
  {"FFmpeg, PulseAudio, miniaudio", N_("Видео и звук"), "LGPL-2.1+, GPL, MIT-0", "https://ffmpeg.org"},
  {"OpenSSL", N_("Файлы с паролем"), "Apache-2.0", "https://openssl.org"},
  {"Natural Earth", N_("Карта мира в диаграммах"), "PD", "https://naturalearthdata.com"},
  {"Apache POI, LibreOffice", N_("Описания фигур и стилей таблиц"), "Apache-2.0, MPL-2.0", "https://poi.apache.org"},
  {"Open-Meteo", N_("Погода и города, по данным GeoNames"), "CC BY 4.0", "https://open-meteo.com"},
  {"Enchant, Hunspell", N_("Правописание"), "LGPL-2.1+, MPL", "https://github.com/rrthomas/enchant"},
  {"hunspell-kk", N_("Казахский словарь"), "GPL-3.0+", "https://github.com/iDynbek/hunspell-kk"},
  {"Carlito, Caladea", N_("Шрифты, совместимые с Office"), "OFL-1.1", "https://github.com/googlefonts/carlito"},
  {"Fusion Pixel, X.Org misc-fixed", N_("Пиксельные буквы"), "OFL-1.1, PD", "https://github.com/TakWolf/fusion-pixel-font"},
  {"Tabler Icons", N_("Иконки"), "MIT", "https://tabler.io/icons"},
  {"Lobe Icons", N_("Логотипы ИИ-сервисов"), "MIT", "https://lobehub.com/icons"},
};

static void on_link(GtkWidget *b, const char *url) { od_open_link(b, url); }

static const char *od_display_kind(GdkDisplay *d) {
#ifdef GDK_WINDOWING_X11
  if (GDK_IS_X11_DISPLAY(d)) return "X11";
#endif
#ifdef GDK_WINDOWING_WAYLAND
  if (GDK_IS_WAYLAND_DISPLAY(d)) return "Wayland";
#endif
#ifdef GDK_WINDOWING_WIN32
  return "Win32";
#elif defined(GDK_WINDOWING_QUARTZ)
  return "Quartz";
#else
  return "?";
#endif
}

static void on_copy_info(GtkWidget *b, gpointer d) {
  char *os = g_get_os_info(G_OS_INFO_KEY_PRETTY_NAME);
  char *t = g_strdup_printf("Docs %s\n%s\nGTK %d.%d.%d, GLib %d.%d.%d\n%s", OD_VERSION, os ? os : "Linux", gtk_get_major_version(), gtk_get_minor_version(),
                            gtk_get_micro_version(), glib_major_version, glib_minor_version, glib_micro_version,
                            od_display_kind(gtk_widget_get_display(b)));
  gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), t, -1);
  g_free(os); g_free(t);
  od_toast(b, _("Скопировано"));
}

static void on_logo(GtkWidget *b, GtkWidget *logo) { od_logo_play(logo); }
static void play_mapped(GtkWidget *logo, gpointer d) { od_logo_play(logo); }

static void on_licence(GtkWidget *b, gpointer d) {
  const char *labels[] = {_("Закрыть")};
  GtkWidget *g = od_dialog_open(b, _("Лицензия"), _("Docs распространяется по лицензии AGPL-3.0: программу можно свободно использовать, изучать и менять. Логотипы сервисов принадлежат их владельцам."), NULL, labels, 1);
  gtk_widget_show_all(g);
  gtk_dialog_run(GTK_DIALOG(g));
  gtk_widget_destroy(g);
}

static void on_parts(GtkWidget *from, gpointer d) {
  const char *labels[] = {_("Закрыть")};
  GtkWidget *v, *w = od_dialog_open(from, _("Из чего сделано"), NULL, &v, labels, 1), *sw = gtk_scrolled_window_new(NULL, NULL), *g = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  GtkAllocation a;
  gtk_widget_get_allocation(gtk_widget_get_toplevel(from), &a);
  for (guint i = 0; i < G_N_ELEMENTS(parts); i++) {
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *l = gtk_label_new(parts[i].license), *b = od_button_new("external-link", 18);
    od_css(l, "od-chip");
    gtk_widget_set_valign(l, GTK_ALIGN_CENTER);
    g_signal_connect(b, "clicked", G_CALLBACK(on_link), (gpointer)parts[i].url);
    gtk_box_pack_start(GTK_BOX(h), l, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), b, FALSE, FALSE, 0);
    od_css(od_set_row(g, NULL, parts[i].name, _(parts[i].what), h), "od-set-tight");
  }
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), MAX(200, a.height - 230));
  gtk_widget_set_size_request(sw, CLAMP(a.width - 120, 260, od_ui(560)), -1);
  od_css(sw, "od-scroll");
  gtk_container_add(GTK_CONTAINER(sw), g);
  gtk_box_pack_start(GTK_BOX(v), sw, TRUE, TRUE, 0);
  gtk_widget_show_all(w);
  gtk_dialog_run(GTK_DIALOG(w));
  gtk_widget_destroy(w);
}

static void on_private(GtkWidget *b, Set *s) { go(s, "privacy"); }

static void link_to(GtkWidget *row, const char *name, GCallback cb, gpointer data) {
  GtkWidget *b = gtk_button_new_with_label(name);
  od_css(b, "od-bare"); od_css(b, "od-textlink");
  gtk_widget_set_halign(b, GTK_ALIGN_CENTER);
  g_signal_connect(b, "clicked", cb, data);
  gtk_container_add(GTK_CONTAINER(row), b);
}

static GtkWidget *page_about(Set *s) {
  GtkWidget *p = od_set_page(NULL, NULL);
  char *v = g_strdup_printf(_("Версия %s"), OD_VERSION);
  od_css(p, "od-about");
  if (od_pixels_on()) {
    static OdShelfFamily f[G_N_ELEMENTS(families)];
    for (guint i = 0; i < G_N_ELEMENTS(families); i++) f[i] = (OdShelfFamily){_(families[i].name), families[i].exts};
    s->shelf = od_shelf_new(f, G_N_ELEMENTS(f), NULL);
    g_object_add_weak_pointer(G_OBJECT(s->shelf), (gpointer *)&s->shelf);
    gtk_box_pack_start(GTK_BOX(p), s->shelf, FALSE, FALSE, 0);
  } else {
    GtkWidget *hero = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4), *logo = od_logo_new(156), *lb = gtk_button_new(), *name = gtk_label_new("Docs"), *ver = gtk_label_new(v);
    od_css(hero, "od-about-hero"); od_css(lb, "od-bare"); od_css(name, "od-about-name"); od_css(ver, "od-about-ver");
    gtk_widget_set_can_focus(lb, FALSE);
    gtk_container_add(GTK_CONTAINER(lb), logo);
    gtk_widget_set_halign(lb, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(ver, GTK_ALIGN_CENTER);
    g_signal_connect(lb, "clicked", G_CALLBACK(on_logo), logo);
    g_signal_connect(logo, "map", G_CALLBACK(play_mapped), NULL);
    gtk_box_pack_start(GTK_BOX(hero), lb, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hero), name, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hero), ver, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(p), hero, FALSE, FALSE, 0);
    GtkWidget *g = od_set_group(p, _("Форматы"));
    for (guint i = 0; i < G_N_ELEMENTS(families); i++) {
      char **e = g_strsplit(families[i].exts, "  ", -1);
      GtkWidget *chips = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
      for (char **c = e; *c; c++) { GtkWidget *l = gtk_label_new(*c); od_css(l, "od-chip"); gtk_box_pack_start(GTK_BOX(chips), l, FALSE, FALSE, 0); }
      g_strfreev(e);
      od_css(od_set_row(g, NULL, _(families[i].name), NULL, chips), "od-set-tight");
    }
  }
  GtkWidget *links = gtk_flow_box_new(), *ver = gtk_label_new(v);
  g_free(v);
  gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(links), GTK_SELECTION_NONE);
  gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(links), 2);
  gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(links), 5);
  gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(links), TRUE);
  gtk_widget_set_margin_top(links, 10);
  od_css(ver, "od-about-version");
  if (od_pixels_on()) gtk_container_add(GTK_CONTAINER(links), ver); else g_object_ref_sink(ver), g_object_unref(ver);
  link_to(links, _("Приватность"), G_CALLBACK(on_private), s);
  link_to(links, _("Лицензия"), G_CALLBACK(on_licence), NULL);
  link_to(links, _("Из чего сделано"), G_CALLBACK(on_parts), NULL);
  link_to(links, _("Сведения о системе"), G_CALLBACK(on_copy_info), NULL);
  GList *kids = gtk_container_get_children(GTK_CONTAINER(links));
  for (GList *l = kids; l; l = l->next) gtk_widget_set_can_focus(l->data, FALSE);
  g_list_free(kids);
  gtk_box_pack_start(GTK_BOX(p), links, FALSE, FALSE, 0);
  return p;
}

static GtkWidget *scrolled(GtkWidget *page) {
  GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL), *c = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
  od_css(sw, "od-scroll");
  gtk_box_set_center_widget(GTK_BOX(c), page);
  gtk_container_add(GTK_CONTAINER(sw), c);
  return od_fog_wrap(sw, 0x000000, OD_FOG_TOP);
}

static void narrow_rows(GtkWidget *w, gpointer on) {
  GtkWidget *c = g_object_get_data(G_OBJECT(w), "od-control"), *v = g_object_get_data(G_OBJECT(w), "od-words");
  if (c && v && gtk_widget_get_parent(c) == (on ? w : v)) {
    g_object_ref(c);
    gtk_container_remove(GTK_CONTAINER(gtk_widget_get_parent(c)), c);
    if (on) gtk_box_pack_start(GTK_BOX(v), c, FALSE, FALSE, 6);
    else gtk_box_pack_end(GTK_BOX(w), c, FALSE, FALSE, 0);
    gtk_widget_set_halign(c, on ? GTK_ALIGN_START : GTK_ALIGN_FILL);
    g_object_unref(c);
  } else if (!c && (GTK_IS_BOX(w) || GTK_IS_REVEALER(w))) gtk_container_foreach(GTK_CONTAINER(w), narrow_rows, on);
}

static gboolean refit(gpointer data) {
  GtkWidget *page = data, *sw = gtk_widget_get_ancestor(page, GTK_TYPE_SCROLLED_WINDOW);
  if (!sw) return G_SOURCE_REMOVE;
  int w = CLAMP(gtk_widget_get_allocated_width(sw) - 40, 180, od_ui(720));
  narrow_rows(page, GINT_TO_POINTER(w < od_ui(560)));
  gtk_widget_set_size_request(page, w, -1);
  gtk_widget_queue_resize(page);
  return G_SOURCE_REMOVE;
}

void od_set_fit(GtkWidget *sw, GdkRectangle *a, GtkWidget *page) {
  int w = CLAMP(a->width - 40, 180, od_ui(720)), old;
  gtk_widget_get_size_request(page, &old, NULL);
  if (old != w) g_idle_add_full(G_PRIORITY_HIGH_IDLE, refit, g_object_ref(page), g_object_unref);
}

static GtkWidget *build(Set *s, const char *id) {
  if (!strcmp(id, "general")) return page_general(s);
  if (!strcmp(id, "look")) return od_settings_look_new(&s->ops);
  if (!strcmp(id, "docs")) return page_docs(s);
  if (!strcmp(id, "apps")) return page_apps(s);
  if (!strcmp(id, "privacy")) return page_privacy(s);
  if (!strcmp(id, "keys")) return page_keys(s);
  return page_about(s);
}

static gboolean on_about(Set *s) { return s->shelf && !g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(s->stack)), "about"); }
static void settle(gpointer data) {
  Set *s = data;
  if (!s->shop) return;
  if (s->shelf) od_shelf_here(s->shelf, s->compact || on_about(s));
  od_workshop_here(s->shop, s->compact || !on_about(s));
}
static void go(Set *s, const char *id) {
  gboolean was = s->shop && on_about(s);
  od_settings_show(s->root, id);
  if (!s->shop || was == on_about(s) || s->compact || !od_animations_enabled(s->root)) { settle(s); return; }
  if (was) od_leap(s->shelf, od_shelf_seat, s->shop, od_workshop_seat, settle, s);
  else od_leap(s->shop, od_workshop_seat, s->shelf, od_shelf_seat, settle, s);
  od_workshop_here(s->shop, FALSE);
  od_shelf_here(s->shelf, FALSE);
}
static void left(GtkWidget *w, Set *s) { od_leap_stop(w); settle(s); }

static void ensure(Set *s, const char *id);
void od_settings_show(GtkWidget *w, const char *id) {
  Set *s = g_object_get_data(G_OBJECT(w), "od-set");
  if (!id) id = od_settings_section(w);
  ensure(s, id);
  gtk_stack_set_visible_child_name(GTK_STACK(s->stack), id);
  s->busy = TRUE;
  for (guint i = 0; i < G_N_ELEMENTS(sections); i++) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->btn[i]), !strcmp(sections[i].id, id));
  s->busy = FALSE;
  if (!od_leaping(w)) settle(s);
}

typedef struct { const char *icon; GtkWidget *hit; GString *out; const char *id; } Rows;
static void rows_walk(GtkWidget *w, gpointer data) {
  Rows *r = data;
  if (r->hit) return;
  if (gtk_style_context_has_class(gtk_widget_get_style_context(w), "od-set-row")) {
    GList *k = gtk_container_get_children(GTK_CONTAINER(w));
    const char *icon = k ? od_icon_get_name(k->data) : NULL;
    GtkWidget *t = g_object_get_data(G_OBJECT(w), "od-title");
    g_list_free(k);
    if (icon && r->icon && !strcmp(icon, r->icon)) r->hit = w;
    else if (icon && r->out) g_string_append_printf(r->out, "settings:%s:%s (%s)\n", r->id, icon, t ? gtk_label_get_text(GTK_LABEL(t)) : "");
  }
  if (GTK_IS_CONTAINER(w)) gtk_container_foreach(GTK_CONTAINER(w), rows_walk, r);
}

char *od_settings_rows(GtkWidget *w) {
  Set *s = g_object_get_data(G_OBJECT(w), "od-set");
  Rows r = {NULL, NULL, g_string_new(NULL), NULL};
  for (guint i = 0; i < G_N_ELEMENTS(sections); i++) {
    if (!strcmp(sections[i].id, "keys") || !strcmp(sections[i].id, "about")) { g_string_append_printf(r.out, "settings:%s (%s)\n", sections[i].id, _(sections[i].name)); continue; }
    ensure(s, sections[i].id);
    r.id = sections[i].id;
    g_string_append_printf(r.out, "settings:%s (%s)\n", sections[i].id, _(sections[i].name));
    rows_walk(gtk_stack_get_child_by_name(GTK_STACK(s->stack), sections[i].id), &r);
  }
  return g_string_free(r.out, FALSE);
}

GtkWidget *od_settings_row(GtkWidget *w, const char *id, const char *icon) {
  Set *s = g_object_get_data(G_OBJECT(w), "od-set");
  gboolean known = FALSE;
  for (guint i = 0; i < G_N_ELEMENTS(sections); i++) known |= !strcmp(sections[i].id, id);
  if (!known) return NULL;
  if (!icon || !*icon) {
    for (guint i = 0; i < G_N_ELEMENTS(sections); i++) if (!strcmp(sections[i].id, id)) return s->btn[i];
  }
  ensure(s, id);
  Rows r = {icon, NULL, NULL, id};
  rows_walk(gtk_stack_get_child_by_name(GTK_STACK(s->stack), id), &r);
  return r.hit;
}

static void ensure(Set *s, const char *id) {
  if (!gtk_stack_get_child_by_name(GTK_STACK(s->stack), id)) {
    GtkWidget *page;
    if (!strcmp(id, "ai")) page = s->ai = od_settings_ai_new();
    else {
      GtkWidget *p = build(s, id);
      page = scrolled(p);
      g_signal_connect(page, "size-allocate", G_CALLBACK(od_set_fit), p);
    }
    gtk_widget_show_all(page);
    gtk_stack_add_named(GTK_STACK(s->stack), page, id);
  }
}

void od_settings_rebuild(GtkWidget *page, const char *id) {
  GtkWidget *sw = gtk_widget_get_ancestor(page, GTK_TYPE_SCROLLED_WINDOW), *top = sw;
  while (top && gtk_widget_get_parent(top) && !GTK_IS_STACK(gtk_widget_get_parent(top))) top = gtk_widget_get_parent(top);
  GtkWidget *root = top && gtk_widget_get_parent(top) ? gtk_widget_get_parent(gtk_widget_get_parent(top)) : NULL;
  if (!root || !g_object_get_data(G_OBJECT(root), "od-set")) return;
  gtk_widget_destroy(top);
  od_settings_show(root, id);
}

void od_settings_connect(GtkWidget *w) {
  od_settings_show(w, "ai");
  od_settings_ai_add(((Set *)g_object_get_data(G_OBJECT(w), "od-set"))->ai);
}

static GtkWidget *first_scroll(GtkWidget *w) {
  if (GTK_IS_SCROLLED_WINDOW(w)) return w;
  GtkWidget *r = NULL;
  if (GTK_IS_CONTAINER(w)) {
    GList *k = gtk_container_get_children(GTK_CONTAINER(w));
    for (GList *l = k; l && !r; l = l->next) r = first_scroll(l->data);
    g_list_free(k);
  }
  return r;
}
static GtkAdjustment *page_adj(GtkWidget *w) {
  Set *s = g_object_get_data(G_OBJECT(w), "od-set");
  GtkWidget *p = gtk_stack_get_visible_child(GTK_STACK(s->stack)), *sw = p ? first_scroll(p) : NULL;
  return sw ? gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw)) : NULL;
}
double od_settings_get_scroll(GtkWidget *w) { GtkAdjustment *a = page_adj(w); return a ? gtk_adjustment_get_value(a) : 0; }
typedef struct { GtkWidget *w; double y; int tries; } Back;
static gboolean scroll_back(gpointer d) {
  Back *b = d;
  GtkAdjustment *a = b->w ? page_adj(b->w) : NULL;
  if (a && gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a) >= b->y - 1) gtk_adjustment_set_value(a, b->y);
  else if (a && ++b->tries < 40) return G_SOURCE_CONTINUE;
  if (b->w) g_object_remove_weak_pointer(G_OBJECT(b->w), (gpointer *)&b->w);
  g_free(b);
  return G_SOURCE_REMOVE;
}
void od_settings_set_scroll(GtkWidget *w, double y) {
  if (y <= 0) return;
  Back *b = g_new0(Back, 1);
  b->w = w; b->y = y;
  g_object_add_weak_pointer(G_OBJECT(w), (gpointer *)&b->w);
  g_timeout_add(10, scroll_back, b);
}

const char *od_settings_section(GtkWidget *w) {
  Set *s = g_object_get_data(G_OBJECT(w), "od-set");
  const char *n = gtk_stack_get_visible_child_name(GTK_STACK(s->stack));
  return n ? n : "general";
}

gboolean od_settings_back(GtkWidget *w) {
  Set *s = g_object_get_data(G_OBJECT(w), "od-set");
  return s->ai && !strcmp(od_settings_section(w), "ai") && od_settings_ai_back(s->ai);
}

static void on_nav(GtkWidget *b, Set *s) { if (!s->busy) go(s, g_object_get_data(G_OBJECT(b), "od-id")); }
static void on_back(GtkWidget *b, Set *s) { s->ops.close(s->ops.data); }

static gboolean compact_idle(gpointer data) {
  GtkWidget *root = data;
  Set *s = g_object_get_data(G_OBJECT(root), "od-set");
  if (!s) return G_SOURCE_REMOVE;
  gboolean c = gtk_widget_get_allocated_width(root) < od_ui(700);
  if (c == s->compact) return G_SOURCE_REMOVE;
  s->compact = c;
  GList *kids = gtk_container_get_children(GTK_CONTAINER(s->nav));
  for (GList *l = kids; l; l = l->next) {
    GtkWidget *lab = g_object_get_data(G_OBJECT(l->data), "od-label");
    if (lab) gtk_widget_set_visible(lab, !c);
  }
  g_list_free(kids);
  if (s->shop) { od_leap_stop(root); gtk_widget_set_visible(s->shop, !c); settle(s); }
  gtk_widget_set_size_request(s->nav, c ? -1 : od_ui(224), -1);
  return G_SOURCE_REMOVE;
}
static void on_size(GtkWidget *w, GdkRectangle *a, Set *s) {
  if ((a->width < od_ui(700)) != s->compact) g_idle_add_full(G_PRIORITY_HIGH_IDLE, compact_idle, g_object_ref(w), g_object_unref);
}

static GtkWidget *nav_button(Set *s, const char *icon, const char *name, gboolean toggle) {
  GtkWidget *b = toggle ? od_toggle_new(icon, 20) : od_button_new(icon, 20), *i = g_object_ref(od_button_get_icon(b));
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *l = gtk_label_new(name);
  gtk_container_remove(GTK_CONTAINER(b), i);
  gtk_box_pack_start(GTK_BOX(h), i, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), l, FALSE, FALSE, 0);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_container_add(GTK_CONTAINER(b), h);
  g_object_unref(i);
  g_object_set_data(G_OBJECT(b), "od-label", l);
  od_css(b, "od-nav");
  gtk_box_pack_start(GTK_BOX(s->nav), b, FALSE, FALSE, 0);
  return b;
}

GtkWidget *od_settings_new(const OdSettingsOps *ops) {
  Set *s = g_new0(Set, 1);
  s->ops = *ops;
  s->root = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  g_object_set_data_full(G_OBJECT(s->root), "od-set", s, g_free);
  s->nav = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
  od_css(s->nav, "od-navbar");
  gtk_widget_set_size_request(s->nav, od_ui(224), -1);
  GtkWidget *back = nav_button(s, "arrow-left", _("Настройки"), FALSE);
  od_css(back, "od-navback");
  g_signal_connect(back, "clicked", G_CALLBACK(on_back), s);
  for (guint i = 0; i < G_N_ELEMENTS(sections); i++) {
    if (i == G_N_ELEMENTS(sections) - 2) {
      GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
      od_css(sep, "od-navsep");
      gtk_box_pack_start(GTK_BOX(s->nav), sep, FALSE, FALSE, 0);
    }
    s->btn[i] = nav_button(s, sections[i].icon, _(sections[i].name), TRUE);
    g_object_set_data(G_OBJECT(s->btn[i]), "od-id", (gpointer)sections[i].id);
    g_signal_connect(s->btn[i], "clicked", G_CALLBACK(on_nav), s);
  }
  s->stack = gtk_stack_new();
  gtk_stack_set_transition_type(GTK_STACK(s->stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_stack_set_transition_duration(GTK_STACK(s->stack), 140);
  GtkWidget *ns = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(ns), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  od_css(ns, "od-scroll");
  GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  od_css(col, "od-navcol");
  gtk_box_pack_start(GTK_BOX(col), s->nav, FALSE, FALSE, 0);
  if (od_pixels_on()) { s->shop = od_workshop_new(); gtk_box_pack_start(GTK_BOX(col), s->shop, TRUE, TRUE, 0); }
  gtk_container_add(GTK_CONTAINER(ns), col);
  gtk_box_pack_start(GTK_BOX(s->root), ns, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(s->root), s->stack, TRUE, TRUE, 0);
  g_signal_connect(s->root, "size-allocate", G_CALLBACK(on_size), s);
  g_signal_connect(s->root, "unmap", G_CALLBACK(left), s);
  gtk_widget_show_all(s->root);
  od_settings_show(s->root, "general");
  return s->root;
}

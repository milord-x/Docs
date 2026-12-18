#include "crypt.h"
#include "i18n.h"
#include "ui.h"
#include "pixel/figure.h"
#include <string.h>

static GtkWidget *cur_window;
static GHashTable *cur_keys;
static gboolean *cur_held;

typedef struct {
  GtkWidget *win, *dlg, *ok, *line, *error;
  GtkWidget *entry[2];
  GMainLoop *loop;
  int result;
  gboolean dead;
  guint slow;
} Ask;

static void finish(Ask *a, int r) { a->result = r; if (a->loop && g_main_loop_is_running(a->loop)) g_main_loop_quit(a->loop); }
static void on_button(GtkWidget *b, Ask *a) { finish(a, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "od-resp"))); }
static gboolean on_delete(GtkWidget *w, GdkEvent *e, Ask *a) { finish(a, -1); return TRUE; }
static void on_gone(GtkWidget *w, Ask *a) { a->dead = TRUE; finish(a, -1); }
static gboolean on_key(GtkWidget *w, GdkEventKey *e, Ask *a) {
  if (e->keyval == GDK_KEY_Tab && a->entry[1] && gtk_widget_has_focus(a->entry[0])) { gtk_widget_grab_focus(a->entry[1]); return TRUE; }
  if (e->keyval != GDK_KEY_Escape) return FALSE;
  finish(a, -1);
  return TRUE;
}
static void on_eye(GtkWidget *b, Ask *a) {
  gboolean on = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b));
  for (int i = 0; i < 2; i++) if (a->entry[i]) gtk_entry_set_visibility(GTK_ENTRY(a->entry[i]), on);
  od_icon_set_name(od_button_get_icon(b), on ? "eye-off" : "eye");
}

static void css(GtkWidget *w, const char *c) { gtk_style_context_add_class(gtk_widget_get_style_context(w), c); }

static GtkWidget *text(const char *t, const char *cls) {
  GtkWidget *l = gtk_label_new(t);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(l), 44);
  css(l, cls);
  return l;
}

static GtkWidget *entry_row(Ask *a, GtkSizeGroup *same, int i, const char *hint) {
  GtkWidget *e = a->entry[i] = gtk_entry_new(), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_entry_set_visibility(GTK_ENTRY(e), FALSE);
  gtk_entry_set_input_purpose(GTK_ENTRY(e), GTK_INPUT_PURPOSE_PASSWORD);
  gtk_entry_set_max_length(GTK_ENTRY(e), 255);
  gtk_entry_set_width_chars(GTK_ENTRY(e), 32);
  if (hint) gtk_entry_set_placeholder_text(GTK_ENTRY(e), hint);
  gtk_box_pack_start(GTK_BOX(h), e, TRUE, TRUE, 0);
  if (!i) {
    GtkWidget *eye = od_toggle_new("eye", OD_ICON_EDIT);
    g_signal_connect(eye, "toggled", G_CALLBACK(on_eye), a);
    gtk_box_pack_start(GTK_BOX(h), eye, FALSE, FALSE, 0);
    if (same) gtk_size_group_add_widget(same, eye);
  } else {
    GtkWidget *gap = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_size_group_add_widget(same, gap);
    gtk_box_pack_start(GTK_BOX(h), gap, FALSE, FALSE, 0);
  }
  return h;
}

static GtkWidget *ask_new(Ask *a, GtkWidget *window, const char *title, const char *body, const char *const *labels, int n) {
  GtkWidget *words, *d = od_dialog_open(window, title, body, &words, labels, n), *area = gtk_widget_get_parent(words), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0),
            *fig = od_figure_new(OD_FIG_LOCK);
  g_object_ref(words);
  gtk_container_remove(GTK_CONTAINER(area), words);
  gtk_widget_set_valign(fig, GTK_ALIGN_START);
  gtk_widget_set_margin_start(fig, 16);
  gtk_widget_set_margin_top(fig, 18);
  gtk_widget_set_margin_start(words, 14);
  gtk_box_pack_start(GTK_BOX(h), fig, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), words, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(area), h, TRUE, TRUE, 0);
  gtk_box_reorder_child(GTK_BOX(area), h, 0);
  g_object_unref(words);
  a->win = gtk_widget_get_toplevel(window);
  a->dlg = g_object_ref_sink(d);
  GList *kids = gtk_container_get_children(GTK_CONTAINER(g_object_get_data(G_OBJECT(d), "od-bar")));
  for (GList *l = kids; l; l = l->next) {
    g_signal_handlers_disconnect_matched(l->data, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, d);
    g_signal_connect(l->data, "clicked", G_CALLBACK(on_button), a);
    if (!GPOINTER_TO_INT(g_object_get_data(G_OBJECT(l->data), "od-resp"))) a->ok = l->data;
  }
  g_list_free(kids);
  g_signal_connect(d, "delete-event", G_CALLBACK(on_delete), a);
  g_signal_connect(d, "key-press-event", G_CALLBACK(on_key), a);
  g_signal_connect(a->win, "destroy", G_CALLBACK(on_gone), a);
  return words;
}

static int ask_run(Ask *a) {
  a->result = -1;
  if (a->dead) return -1;
  a->loop = g_main_loop_new(NULL, FALSE);
  g_main_loop_run(a->loop);
  g_clear_pointer(&a->loop, g_main_loop_unref);
  return a->dead ? -1 : a->result;
}

static void ask_close(Ask *a) {
  if (a->slow) g_source_remove(a->slow);
  if (!a->dead) g_signal_handlers_disconnect_by_data(a->win, a);
  g_signal_handlers_disconnect_by_data(a->dlg, a);
  for (int i = 0; i < 2; i++) if (a->entry[i] && !a->dead) gtk_entry_set_text(GTK_ENTRY(a->entry[i]), "");
  gtk_widget_destroy(a->dlg);
  g_object_unref(a->dlg);
}

static void open_activate(GtkWidget *e, Ask *a) { if (gtk_widget_get_sensitive(a->ok)) finish(a, 0); }
static void open_changed(GtkWidget *e, Ask *a) {
  gtk_widget_set_sensitive(a->ok, *gtk_entry_get_text(GTK_ENTRY(e)) != 0);
  if (*gtk_entry_get_text(GTK_ENTRY(e))) gtk_label_set_text(GTK_LABEL(a->error), "");
}

static void open_dialog(Ask *a, GtkWidget *window, const char *path) {
  const char *labels[] = {_("Открыть"), _("Отмена")};
  char *base = g_path_get_basename(path);
  GtkWidget *v = ask_new(a, window, _("Файл защищён паролем"), NULL, labels, 2), *name = text(base, "od-dialog-body");
  gtk_label_set_line_wrap_mode(GTK_LABEL(name), PANGO_WRAP_WORD_CHAR);
  gtk_box_pack_start(GTK_BOX(v), name, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), entry_row(a, NULL, 0, _("Пароль")), FALSE, FALSE, 4);
  a->error = text("", "od-ask-error");
  gtk_box_pack_start(GTK_BOX(v), a->error, FALSE, FALSE, 0);
  g_signal_connect(a->entry[0], "activate", G_CALLBACK(open_activate), a);
  g_signal_connect(a->entry[0], "changed", G_CALLBACK(open_changed), a);
  gtk_widget_set_sensitive(a->ok, FALSE);
  gtk_widget_show_all(a->dlg);
  gtk_widget_grab_focus(a->entry[0]);
  g_free(base);
}

static void open_wrong(Ask *a) {
  gtk_label_set_text(GTK_LABEL(a->error), _("Пароль не подходит. Проверьте раскладку и Caps Lock."));
  gtk_widget_grab_focus(a->entry[0]);
}

typedef struct {
  int refs, stop;
  char *path, *password;
  OdLock kind;
  GBytes *plain;
  GError *error;
  Ask *ask;
  gboolean done;
} Job;

static void job_unref(Job *j) {
  if (!g_atomic_int_dec_and_test(&j->refs)) return;
  g_free(j->path);
  od_secret_free(j->password);
  if (j->plain) g_bytes_unref(j->plain);
  g_clear_error(&j->error);
  g_free(j);
}

static gboolean job_done(gpointer p) {
  Job *j = p;
  j->done = TRUE;
  if (j->ask) finish(j->ask, 100);
  job_unref(j);
  return G_SOURCE_REMOVE;
}

static gpointer job_run(gpointer p) {
  Job *j = p;
  j->plain = od_lock_open(j->path, j->kind, j->password, &j->stop, &j->error);
  g_idle_add_full(G_PRIORITY_DEFAULT, job_done, j, NULL);
  return NULL;
}

static gboolean show_slow(gpointer p) {
  Ask *a = p;
  a->slow = 0;
  if (a->error) gtk_label_set_text(GTK_LABEL(a->error), _("Проверяю пароль…"));
  return G_SOURCE_REMOVE;
}

static GBytes *try_password(Ask *a, const char *path, OdLock kind, const char *password, GError **error) {
  Job *j = g_new0(Job, 1);
  j->refs = 2;
  j->path = g_strdup(path);
  j->password = od_secret_dup(password);
  j->kind = kind;
  j->ask = a;
  if (a->dlg) {
    gtk_widget_set_sensitive(a->entry[0], FALSE);
    gtk_widget_set_sensitive(a->ok, FALSE);
    a->slow = g_timeout_add(250, show_slow, a);
  }
  g_thread_unref(g_thread_new("od-unlock", job_run, j));
  do ask_run(a); while (!j->done && !a->dead && a->result == 0);
  if (a->slow) { g_source_remove(a->slow); a->slow = 0; }
  GBytes *r = NULL;
  j->ask = NULL;
  if (j->done && !a->dead) {
    r = g_steal_pointer(&j->plain);
    if (!r) { g_propagate_error(error, j->error); j->error = NULL; }
  } else g_atomic_int_set(&j->stop, 1);
  if (a->dlg && !a->dead) {
    gtk_label_set_text(GTK_LABEL(a->error), "");
    gtk_widget_set_sensitive(a->entry[0], TRUE);
    gtk_widget_set_sensitive(a->ok, TRUE);
  }
  job_unref(j);
  return r;
}

static void cancelled(GError **error) {
  g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, _("Без пароля документ не открыть."));
}

gboolean od_unlock(GtkWidget *window, const char *path, GHashTable *keys, gboolean *held, GError **error) {
  cur_window = window;
  cur_keys = keys;
  cur_held = held;
  *held = FALSE;
  OdLock kind = od_lock_kind(path);
  if (kind == OD_LOCK_NONE) return TRUE;
  if (od_quiet) return !od_safe_refuse(path, error);
  const char *known = g_hash_table_lookup(keys, path);
  const char *tries[] = {known, kind == OD_LOCK_OOXML || kind == OD_LOCK_XLS ? "VelvetSweatshop" : NULL, kind == OD_LOCK_PPT || kind == OD_LOCK_OOXML ? "/01Hannes Ruescher/01" : NULL};
  GBytes *plain = NULL;
  GError *e = NULL;
  char *password = NULL;
  Ask a = {.win = window};
  g_signal_connect(window, "destroy", G_CALLBACK(on_gone), &a);
  for (int i = 0; i < 3 && !plain && !a.dead; i++) {
    if (!tries[i]) continue;
    g_clear_error(&e);
    password = od_secret_dup(tries[i]);
    plain = try_password(&a, path, kind, password, &e);
    if (!plain) g_clear_pointer(&password, od_secret_free);
    if (e && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)) break;
  }
  if (!a.dead) g_signal_handlers_disconnect_by_data(window, &a);
  if (!plain && !a.dead && (!e || g_error_matches(e, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED))) {
    g_clear_error(&e);
    Ask d = {0};
    open_dialog(&d, window, path);
    while (!plain && !e && ask_run(&d) == 0) {
      password = od_secret_dup(gtk_entry_get_text(GTK_ENTRY(d.entry[0])));
      plain = try_password(&d, path, kind, password, &e);
      if (plain) break;
      g_clear_pointer(&password, od_secret_free);
      if (!e) break;
      if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)) { g_clear_error(&e); open_wrong(&d); }
    }
    ask_close(&d);
    if (!plain && !e) cancelled(&e);
  }
  gboolean ok = plain && od_safe_put(path, password, plain, &e);
  if (ok) {
    od_keys_set(keys, path, password);
    *held = TRUE;
  } else if (e) g_propagate_error(error, e);
  else cancelled(error);
  if (plain) g_bytes_unref(plain);
  od_secret_free(password);
  return ok;
}

char *od_ask_password(GtkWidget *window, const char *path, gboolean (*try)(const char *password, gpointer data), gpointer data) {
  if (od_quiet) return NULL;
  if (!window) window = cur_window;
  const char *known = cur_keys ? g_hash_table_lookup(cur_keys, path) : NULL;
  char *password = known && try(known, data) ? od_secret_dup(known) : NULL;
  if (!password && window) {
    Ask d = {0};
    open_dialog(&d, window, path);
    while (!password && ask_run(&d) == 0) {
      char *p = od_secret_dup(gtk_entry_get_text(GTK_ENTRY(d.entry[0])));
      if (try(p, data)) password = p;
      else { od_secret_free(p); open_wrong(&d); }
    }
    ask_close(&d);
  }
  if (password && cur_keys) {
    od_keys_set(cur_keys, path, password);
    if (cur_held && !*cur_held && od_safe_put(path, password, NULL, NULL)) *cur_held = TRUE;
  }
  return password;
}

static void set_changed(GtkWidget *e, Ask *a) {
  const char *p = gtk_entry_get_text(GTK_ENTRY(a->entry[0])), *q = gtk_entry_get_text(GTK_ENTRY(a->entry[1]));
  gboolean same = !strcmp(p, q);
  gtk_widget_set_sensitive(a->ok, *p && same);
  gtk_label_set_text(GTK_LABEL(a->error), *q && !same && strncmp(p, q, strlen(q)) ? _("Пароли не совпадают") : "");
}
static void set_next(GtkWidget *e, Ask *a) {
  if (gtk_widget_get_sensitive(a->ok)) finish(a, 0); else gtk_widget_grab_focus(a->entry[e == a->entry[0]]);
}

int od_password_dialog(GtkWidget *window, const char *name, gboolean has, char **out) {
  Ask a = {0};
  const char *labels[3] = {has ? _("Сменить") : _("Установить"), has ? _("Убрать пароль") : _("Отмена"), _("Отмена")};
  char *body = g_strdup_printf(has ? _("«%s» открывается только с паролем. Изменения начнут действовать после сохранения.")
                                   : _("«%s» будет открываться только с паролем. Он начнёт действовать после сохранения."), name);
  GtkWidget *v = ask_new(&a, window, has ? _("Документ защищён паролем") : _("Защитить документ паролем"), body, labels, has ? 3 : 2);
  g_free(body);
  GtkSizeGroup *same = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
  gtk_box_pack_start(GTK_BOX(v), entry_row(&a, same, 0, has ? _("Новый пароль") : _("Пароль")), FALSE, FALSE, 4);
  gtk_box_pack_start(GTK_BOX(v), entry_row(&a, same, 1, _("Пароль ещё раз")), FALSE, FALSE, 0);
  g_object_unref(same);
  a.error = text("", "od-ask-error");
  gtk_box_pack_start(GTK_BOX(v), a.error, FALSE, FALSE, 0);
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9), *i = od_icon_new("alert-triangle", 20);
  css(i, "od-ask-warn");
  gtk_widget_set_valign(i, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(h), i, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), text(_("Запишите пароль в надёжном месте. Если его забыть, документ не откроет никто: восстановить пароль нельзя."), "od-dialog-body"), TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(v), h, FALSE, FALSE, 0);
  for (int k = 0; k < 2; k++) {
    g_signal_connect(a.entry[k], "changed", G_CALLBACK(set_changed), &a);
    g_signal_connect(a.entry[k], "activate", G_CALLBACK(set_next), &a);
  }
  gtk_widget_set_sensitive(a.ok, FALSE);
  gtk_widget_show_all(a.dlg);
  gtk_widget_grab_focus(a.entry[0]);
  int r = ask_run(&a);
  if (r == 0) *out = od_secret_dup(gtk_entry_get_text(GTK_ENTRY(a.entry[0])));
  ask_close(&a);
  return r == 0 ? 1 : has && r == 1 ? 2 : 0;
}

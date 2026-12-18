#include "i18n.h"
#include "shell.h"
#include "pdf-slides.h"
#include "theme.h"
#include "doc.h"
#include "ui.h"
#include "home.h"
#include "pixel/figure.h"
#include "logo.h"
#include "mode.h"
#include "pixel/cheer.h"
#include "pixel/splash.h"
#include "pixel/sun.h"
#include "pixel/px.h"
#include "util.h"
#include "ai/aidoc.h"
#include "ai/aitest.h"
#include "ai/chat.h"
#include "settings.h"
#include "outside.h"
#include "store.h"
#include "print.h"
#include "draft.h"
#include "pdf-new.h"
#include "crash.h"
#include "probe.h"
#include "crypt/crypt.h"
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>

typedef struct {
  GtkWidget *window, *overlay, *toolbar, *edit_revealer, *edit_slot, *search_revealer, *search_entry,
      *search_count, *stack, *statusbar, *status_left, *status_right, *doc_slot;
  GtkWidget *btn_open, *btn_prev, *btn_next, *pill, *pill_icon, *pill_dir, *pill_name, *pill_mod, *pill_folder;
  GtkWidget *page_box, *page_entry, *page_total, *zoom_box, *zoom_label, *btn_sidebar, *btn_search,
      *btn_edit, *btn_save, *btn_full, *btn_menu, *menu_popover;
  GtkWidget *home, *btn_home, *spring, *splash, *drop_hint, *error_title, *error_body, *loading_label;
  gboolean untitled;
  gboolean pending_untitled;
  guint open_id, resp_id, preview_id, restore_id;
  int restore;
  OdDoc *doc;
  gboolean fullscreen, sidebar, updating, reedit;
  gboolean on_screen, own_screen;
  int narrow;
  int last_width;
  gboolean compact_bar;
  GtkWidget *edit_scroll, *toolbar_scroll;
  char *pending;
  char *failed;
  char *last_find;
  const char *page;
  GtkWidget *settings;
  GtkWidget *body, *chat, *chat_rev, *btn_ai, *ai_face;
  gboolean chat_open, chat_before_full, keep_settings;
  GtkWidget *ring, *ring_at, *ring_pop, *ring_next;
  gulong ring_pop_id;
  gboolean chat_guide;
  gint64 ring_start;
  guint autosave_id;
  GtkWidget *replace_rev, *replace_entry, *btn_replace, *btn_case, *btn_word;
  GtkWidget *row_print, *row_pdf;
  OdDraft *draft;
  OdLost *lost, *next_lost, *pending_lost;
  void *look;
  guint count_id;
  GtkWidget *was_focus;
  guint crash_id, draft_id, touched, drafted;
  gint64 draft_next;
  gboolean elsewhere;
  gint64 last_key;
  int body_w;
  GHashTable *keys;
  GPtrArray *held;
  char *lock;
  gboolean lock_changed;
  guint gen;
  GtkWidget *pill_lock, *row_password, *error_retry, *error_other;
  int limits[4];
} Shell;

enum { K_DOC, K_PICTURE, K_CODE };
static void chat_layout(Shell *s);
static const struct { const char *ext; OdOpenFunc open; int kind; } backends[] = {
  {"pdf", od_paged_open}, {"epub", od_paged_open}, {"fb2", od_paged_open}, {"fbz", od_paged_open},
  {"mobi", od_paged_open}, {"azw", od_paged_open}, {"azw3", od_paged_open}, {"prc", od_paged_open},
  {"xps", od_paged_open}, {"oxps", od_paged_open}, {"djvu", od_paged_open}, {"djv", od_paged_open},
  {"cbz", od_paged_open}, {"cbr", od_paged_open}, {"cb7", od_paged_open}, {"cbt", od_paged_open},
  {"txt", od_text_open}, {"md", od_text_open}, {"markdown", od_text_open}, {"mdown", od_text_open},
  {"mkd", od_text_open}, {"text", od_text_open}, {"log", od_text_open}, {"rst", od_text_open},
  {"org", od_text_open}, {"adoc", od_text_open}, {"tex", od_text_open}, {"nfo", od_text_open},
  {"srt", od_text_open}, {"vtt", od_text_open}, {"eml", od_text_open}, {"ipynb", od_text_open},
  {"xlsx", od_sheet_open}, {"xlsm", od_sheet_open}, {"xls", od_sheet_open}, {"ods", od_sheet_open},
  {"xltx", od_sheet_open}, {"xltm", od_sheet_open}, {"xlsb", od_sheet_open}, {"ots", od_sheet_open},
  {"fods", od_sheet_open}, {"csv", od_sheet_open}, {"tsv", od_sheet_open},
  {"docx", od_word_open}, {"docm", od_word_open}, {"doc", od_word_open}, {"odt", od_word_open},
  {"dotx", od_word_open}, {"dotm", od_word_open}, {"dot", od_word_open}, {"ott", od_word_open},
  {"fodt", od_word_open}, {"rtf", od_word_open},
  {"pptx", od_slides_open}, {"pptm", od_slides_open}, {"ppt", od_slides_open}, {"odp", od_slides_open},
  {"ppsx", od_slides_open}, {"ppsm", od_slides_open}, {"potx", od_slides_open}, {"potm", od_slides_open},
  {"pps", od_slides_open}, {"pot", od_slides_open}, {"otp", od_slides_open}, {"fodp", od_slides_open},
  {"png", od_paged_open, K_PICTURE}, {"jpg", od_paged_open, K_PICTURE}, {"jpeg", od_paged_open, K_PICTURE},
  {"gif", od_paged_open, K_PICTURE}, {"bmp", od_paged_open, K_PICTURE}, {"tif", od_paged_open, K_PICTURE},
  {"tiff", od_paged_open, K_PICTURE}, {"webp", od_paged_open, K_PICTURE}, {"svg", od_paged_open, K_PICTURE},
  {"html", od_paged_open, K_CODE}, {"htm", od_paged_open, K_CODE}, {"xhtml", od_paged_open, K_CODE},
  {"json", od_text_open, K_CODE}, {"xml", od_text_open, K_CODE}, {"yaml", od_text_open, K_CODE},
  {"yml", od_text_open, K_CODE}, {"toml", od_text_open, K_CODE}, {"ini", od_text_open, K_CODE}, {"conf", od_text_open, K_CODE},
};

static int kind_of(const char *path) {
  char *ext = od_ext(path);
  int k = -1;
  for (guint i = 0; i < G_N_ELEMENTS(backends) && k < 0; i++) if (!strcmp(ext, backends[i].ext)) k = backends[i].kind;
  g_free(ext);
  return k;
}

OdOpenFunc od_shell_backend_for(const char *path) {
  char *ext = od_ext(path);
  OdOpenFunc f = NULL;
  for (guint i = 0; i < G_N_ELEMENTS(backends) && !f; i++)
    if (!strcmp(ext, backends[i].ext)) f = backends[i].open;
  g_free(ext);
  if (!f) {
    char *ct = g_content_type_guess(path, NULL, 0, NULL);
    if (ct && g_content_type_is_a(ct, "text/plain")) f = od_text_open;
    g_free(ct);
    if (!f && od_text_sniff(path)) f = od_text_open;
  }
  return f;
}

static gboolean focus_is_text(Shell *s) {
  GtkWidget *f = gtk_window_get_focus(GTK_WINDOW(s->window));
  if (!f) return FALSE;
  if (GTK_IS_ENTRY(f)) return TRUE;
  if (GTK_IS_TEXT_VIEW(f)) return gtk_text_view_get_editable(GTK_TEXT_VIEW(f));
  return g_object_get_data(G_OBJECT(f), "od-text-input") != NULL;
}

static void settings_close(Shell *s);
static gboolean settings_on(Shell *s) { return s->settings && gtk_stack_get_visible_child(GTK_STACK(s->stack)) == s->settings; }

static void show_page(Shell *s, const char *name) {
  s->page = name;
  if (s->keep_settings && settings_on(s)) {
    if (strcmp(name, "loading")) s->keep_settings = FALSE;
    return;
  }
  if (s->settings) settings_close(s);
  gtk_stack_set_visible_child_name(GTK_STACK(s->stack), name);
}

static void update_chrome(Shell *s);

static void show_matches(Shell *s, gboolean found);
static gboolean count_again(gpointer data) {
  Shell *s = data;
  s->count_id = 0;
  if (s->doc && gtk_revealer_get_reveal_child(GTK_REVEALER(s->search_revealer)) && *gtk_entry_get_text(GTK_ENTRY(s->search_entry))) show_matches(s, TRUE);
  return G_SOURCE_REMOVE;
}

static void doc_notify(OdDoc *doc, gpointer data) {
  Shell *s = data;
  s->touched++;
  update_chrome(s);
  if (doc->ops->find_count && !s->count_id && gtk_revealer_get_reveal_child(GTK_REVEALER(s->search_revealer))) s->count_id = g_timeout_add(150, count_again, s);
  if (s->chat && s->chat_open) od_chat_doc_changed(s->chat);
}

static void set_visible(GtkWidget *w, gboolean v) { gtk_widget_set_visible(w, v); }

static gboolean dirty(Shell *s) { return s->doc && (s->doc->modified || s->lock_changed); }
static gboolean secret(Shell *s) { return s->lock && strcmp(s->lock, "VelvetSweatshop") && strcmp(s->lock, "/01Hannes Ruescher/01"); }
static gboolean can_lock(OdDoc *d) {
  char *ext = d->save_ext ? g_strdup(d->save_ext) : od_ext(d->path);
  gboolean r = (d->caps & OD_CAP_EDIT) && d->ops->save && od_lock_can_write(ext);
  g_free(ext);
  return r;
}

static void update_chrome(Shell *s) {
  OdDoc *d = s->doc;
  s->updating = TRUE;
  gboolean has = d != NULL;
  guint caps = has ? d->caps : 0;
  set_visible(s->pill, has);
  set_visible(s->spring, !has);
  gboolean over = settings_on(s);
  set_visible(s->toolbar_scroll, !s->fullscreen && !over);
  set_visible(s->btn_home, g_strcmp0(s->page, "welcome") != 0);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->btn_ai), s->chat_open);
  set_visible(s->btn_full, has);
  set_visible(s->statusbar, !s->fullscreen && has && !over && od_setting_bool("statusbar", TRUE));
  set_visible(s->page_box, (caps & OD_CAP_PAGES) && d->ops->get_n_pages && s->narrow < 3);
  set_visible(s->zoom_box, (caps & OD_CAP_ZOOM) != 0 && s->narrow < 2);
  set_visible(s->btn_sidebar, (caps & OD_CAP_SIDEBAR) != 0 && s->narrow < 3);
  set_visible(s->btn_search, (caps & OD_CAP_FIND) != 0);
  set_visible(s->row_print, od_print_can(d));
  set_visible(s->row_pdf, od_print_can(d));
  set_visible(s->btn_replace, has && d->ops->replace && (caps & OD_CAP_EDIT));
  set_visible(s->btn_edit, (caps & OD_CAP_EDIT) != 0);
  set_visible(s->btn_save, has && (d->editing || s->lock_changed));
  set_visible(s->pill_lock, has && secret(s));
  set_visible(s->row_password, has && can_lock(d));
  set_visible(s->btn_prev, (has || s->failed) && !s->untitled && s->narrow < 1);
  set_visible(s->btn_next, (has || s->failed) && !s->untitled && s->narrow < 1);
  set_visible(s->pill_dir, s->narrow < 2 && !s->untitled);
  set_visible(s->pill_folder, !s->untitled);
  if (has) {
    gtk_widget_set_sensitive(s->btn_save, dirty(s) || s->untitled);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->btn_edit), d->editing);
    gtk_revealer_set_reveal_child(GTK_REVEALER(s->edit_revealer), d->editing && d->edit_bar && !s->fullscreen && !over);
    set_visible(s->pill_mod, dirty(s));
    if ((caps & OD_CAP_PAGES) && d->ops->get_n_pages) {
      int n = d->ops->get_n_pages(d), p = d->ops->get_page(d);
      char buf[32];
      if (!gtk_widget_has_focus(s->page_entry)) {
        g_snprintf(buf, sizeof buf, "%d", n ? p + 1 : 0);
        gtk_entry_set_text(GTK_ENTRY(s->page_entry), buf);
      }
      g_snprintf(buf, sizeof buf, "/ %d", n);
      gtk_label_set_text(GTK_LABEL(s->page_total), buf);
      gtk_entry_set_width_chars(GTK_ENTRY(s->page_entry), MAX(2, (int)strlen(buf) - 2));
    }
    if ((caps & OD_CAP_ZOOM) && d->ops->get_zoom) {
      char buf[16];
      g_snprintf(buf, sizeof buf, "%d%%", (int)(d->ops->get_zoom(d) * 100 + 0.5));
      gtk_label_set_text(GTK_LABEL(s->zoom_label), buf);
    }
    gtk_label_set_text(GTK_LABEL(s->status_right), d->status ? d->status : "");
    char *base = g_path_get_basename(d->path);
    char *title = g_strdup_printf("%s%s", dirty(s) ? "• " : "", base);
    gtk_window_set_title(GTK_WINDOW(s->window), title);
    g_free(title);
    g_free(base);
  } else {
    gtk_revealer_set_reveal_child(GTK_REVEALER(s->edit_revealer), FALSE);
    gtk_label_set_text(GTK_LABEL(s->status_right), "");
    gtk_window_set_title(GTK_WINDOW(s->window), "Docs");
  }
  s->updating = FALSE;
}

static void update_file_info(Shell *s) {
  OdDoc *d = s->doc;
  if (!d) { gtk_label_set_text(GTK_LABEL(s->status_left), ""); return; }
  GIcon *icon = od_file_gicon(d->path);
  gtk_image_set_from_gicon(GTK_IMAGE(s->pill_icon), icon, GTK_ICON_SIZE_MENU);
  gtk_image_set_pixel_size(GTK_IMAGE(s->pill_icon), 18);
  g_object_unref(icon);
  char *dir = g_path_get_dirname(d->path), *base = g_path_get_basename(d->path);
  const char *home = g_get_home_dir();
  char *shown = g_str_has_prefix(dir, home) ? g_strdup_printf("~%s", dir + strlen(home)) : g_strdup(dir);
  char *dirtext = g_strdup_printf("%s /", shown);
  gtk_label_set_text(GTK_LABEL(s->pill_dir), dirtext);
  gtk_label_set_text(GTK_LABEL(s->pill_name), base);
  GStatBuf st;
  char *left;
  if (s->untitled) left = g_strdup_printf(_("%s  ·  ещё не сохранён"), d->kind ? d->kind : _("Документ"));
  else if (g_stat(d->path, &st) == 0) {
    char *size = od_human_size(st.st_size);
    char *when = od_format_date(st.st_mtime, TRUE);
    left = g_strdup_printf("%s  ·  %s  ·  %s", d->kind ? d->kind : _("Документ"), size, when);
    g_free(size); g_free(when);
  } else left = g_strdup(d->kind ? d->kind : "");
  gtk_label_set_text(GTK_LABEL(s->status_left), left);
  g_free(left); g_free(shown); g_free(dirtext); g_free(dir); g_free(base);
}

static gboolean save_doc(Shell *s, gboolean as);
static void toggle_edit(Shell *s);
static void go_home(Shell *s);
static gboolean responsive_idle(gpointer data);
static void set_fullscreen(Shell *s, gboolean fs);
static void find_open(Shell *s);
static void show_settings(Shell *s, const char *section);
static void ring_stop(Shell *s);
static void open_dialog(Shell *s);

static gboolean confirm_discard(Shell *s) {
  if (!dirty(s)) return TRUE;
  char *base = g_path_get_basename(s->doc->path);
  char *title = g_strdup_printf(_("Сохранить изменения в «%s»?"), base);
  const char *labels[] = {_("Сохранить"), _("Не сохранять"), _("Отмена")};
  int r = od_confirm(s->window, title, _("Если не сохранить, изменения будут потеряны."), labels, 3);
  g_free(title); g_free(base);
  if (r == 0) return save_doc(s, FALSE);
  return r == 1;
}

static void drop_draft(Shell *s) {
  od_draft_drop(s->draft);
  if (s->lost) { od_lost_delete(s->lost); g_clear_pointer(&s->lost, od_lost_free); }
  s->drafted = s->touched;
}

static void drop_source(guint *id) { if (*id) g_source_remove(*id); *id = 0; }

static void remember(Shell *s) {
  OdDoc *d = s->doc;
  if (d && !s->untitled && od_setting_bool("remember_page", TRUE) && (d->caps & OD_CAP_PAGES) && d->ops->get_page) od_memory_set_page(d->path, d->ops->get_page(d));
}

static void preview_soon(Shell *s);
static gboolean preview_cb(gpointer data) {
  Shell *s = data;
  s->preview_id = 0;
  if (od_ai_marked && g_get_monotonic_time() - od_ai_marked < 3.2 * G_USEC_PER_SEC) { preview_soon(s); return G_SOURCE_REMOVE; }
  if (s->doc && !s->untitled && !s->fullscreen && !secret(s)) {
    GdkRectangle a = {0, 0, gtk_widget_get_allocated_width(s->doc->view), gtk_widget_get_allocated_height(s->doc->view)};
    if (s->doc->ops->cover_area) s->doc->ops->cover_area(s->doc, &a);
    od_preview_store(s->doc->path, s->doc->view, &a, (s->doc->caps & OD_CAP_PAGES) != 0);
  }
  return G_SOURCE_REMOVE;
}

static void preview_soon(Shell *s) {
  drop_source(&s->preview_id);
  if (!od_setting_bool("recents", TRUE)) return;
  s->preview_id = g_timeout_add(1300, preview_cb, s);
}

static void release_lock(Shell *s) {
  for (guint i = 0; i < s->held->len; i++) od_safe_drop(s->held->pdata[i]);
  g_ptr_array_set_size(s->held, 0);
  g_clear_pointer(&s->lock, od_secret_free);
  s->lock_changed = FALSE;
}

static void close_doc(Shell *s) {
  s->gen++;
  od_first_look_cancel(s->look);
  s->look = NULL;
  if (!s->doc) return;
  if (s->chat) od_chat_doc_closing(s->chat);
  ring_stop(s);
  remember(s);
  drop_source(&s->restore_id);
  drop_source(&s->preview_id);
  if (s->doc->edit_bar) gtk_container_remove(GTK_CONTAINER(s->edit_slot), s->doc->edit_bar);
  GtkWidget *child = gtk_bin_get_child(GTK_BIN(s->doc_slot));
  if (child) gtk_container_remove(GTK_CONTAINER(s->doc_slot), child);
  od_doc_free(s->doc);
  s->doc = NULL;
  drop_draft(s);
  s->elsewhere = FALSE;
  release_lock(s);
  if (s->untitled) s->untitled = FALSE;
  gtk_revealer_set_reveal_child(GTK_REVEALER(s->search_revealer), FALSE);
}

static void show_error(Shell *s, const char *title, const char *body) {
  gtk_label_set_text(GTK_LABEL(s->error_title), title);
  gtk_label_set_text(GTK_LABEL(s->error_body), body ? body : "");
  show_page(s, "error");
  update_chrome(s);
  if (s->chat) { od_chat_doc_opened(s->chat); chat_layout(s); }
}

static gboolean restore_cb(gpointer data) {
  Shell *s = data;
  s->restore_id = 0;
  if (s->doc && s->doc->ops->get_page(s->doc) == 0) s->doc->ops->goto_page(s->doc, s->restore);
  return G_SOURCE_REMOVE;
}

static void add_recent(const char *path) {
  if (g_getenv("OD_SNAPSHOT") || !od_setting_bool("recents", TRUE)) return;
  od_setting_set_string("last", path);
  char *uri = g_filename_to_uri(path, NULL, NULL);
  if (uri) gtk_recent_manager_add_item(gtk_recent_manager_get_default(), uri);
  g_free(uri);
}

static void on_splash_gone(GtkWidget *w, Shell *s) { s->splash = NULL; }

static gboolean open_idle(gpointer data) {
  Shell *s = data;
  char *path = s->pending;
  s->pending = NULL;
  s->open_id = 0;
  s->untitled = s->pending_untitled;
  s->pending_untitled = FALSE;
  if (!path) return G_SOURCE_REMOVE;
  OdLost *lost = s->pending_lost;
  s->pending_lost = NULL;
  OdOpenFunc open = od_shell_backend_for(path);
  GError *error = NULL;
  OdDoc *doc = NULL;
  gboolean held = FALSE;
  guint gen = s->gen;
  GtkWidget *window = g_object_ref(s->window);
  if (s->splash && od_lock_kind(path)) od_splash_finish(s->splash);
  if (open && od_unlock(window, path, s->keys, &held, &error) && s->gen == gen) {
    od_safe_opening(od_safe_secret(path));
    doc = open(path, &error);
    od_safe_opening(FALSE);
  }
  if (s->gen != gen) {
    if (doc) od_doc_free(doc);
    od_lost_free(lost);
    if (held) od_safe_drop(path);
    g_clear_error(&error);
    g_free(path);
    g_object_unref(window);
    return G_SOURCE_REMOVE;
  }
  g_object_unref(window);
  if (held) {
    g_ptr_array_add(s->held, g_strdup(path));
    s->lock = od_secret_dup(od_safe_password(path));
    if (secret(s)) od_preview_forget(path);
  }
  if (s->splash) od_splash_finish(s->splash);
  if (!doc) {
    od_lost_free(lost);
    s->untitled = FALSE;
    char *base = g_path_get_basename(path);
    s->failed = g_strdup(path);
    gboolean locked = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    char *t = g_strdup_printf(locked ? _("«%s» защищён паролем") : _("Не удалось открыть «%s»"), base);
    release_lock(s);
    set_visible(s->error_retry, locked);
    set_visible(s->error_other, !locked);
    show_error(s, t, error ? error->message : _("Этот формат не поддерживается."));
    g_free(t); g_free(base);
    g_clear_error(&error);
    g_free(path);
    return G_SOURCE_REMOVE;
  }
  s->doc = doc;
  if (lost) {
    g_free(doc->path);
    doc->path = g_strdup(lost->path);
    doc->modified = TRUE;
    s->untitled = lost->untitled;
    s->elsewhere = od_lost_outdated(lost);
    s->lost = lost;
    g_free(path);
    path = g_strdup(lost->path);
    if (s->lock) od_keys_set(s->keys, path, s->lock);
    char *was = od_ext(lost->path), *now = od_ext(lost->file);
    if (strcmp(was, now)) doc->save_ext = g_intern_string(now);
    g_free(was); g_free(now);
  }
  char *ext = od_ext(doc->path);
  od_crash_kind(ext);
  g_free(ext);
  doc->notify = doc_notify;
  doc->notify_data = s;
  gtk_container_add(GTK_CONTAINER(s->doc_slot), doc->view);
  gtk_widget_show(doc->view);
  if (doc->edit_bar) {
    gtk_container_add(GTK_CONTAINER(s->edit_slot), doc->edit_bar);
    gtk_widget_show(doc->edit_bar);
  }
  show_page(s, "doc");
  chat_layout(s);
  gboolean side = s->sidebar || (s->untitled && open == od_slides_open && doc->ops->get_n_pages(doc) > 1), was_up = s->updating;
  if (doc->ops->set_sidebar && (doc->caps & OD_CAP_SIDEBAR)) doc->ops->set_sidebar(doc, side);
  s->updating = TRUE;
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->btn_sidebar), side);
  s->updating = was_up;
  if (s->fullscreen && doc->ops->set_fullscreen) { doc->fullscreen = TRUE; doc->ops->set_fullscreen(doc, TRUE); }
  update_file_info(s);
  update_chrome(s);
  if (!s->resp_id) s->resp_id = g_idle_add(responsive_idle, s);
  if (!s->untitled && !lost) {
    add_recent(path);
    preview_soon(s);
    int page = (doc->caps & OD_CAP_PAGES) && doc->ops->goto_page && od_setting_bool("remember_page", TRUE) ? od_memory_get_page(path) : 0;
    if (page > 0 && page < doc->ops->get_n_pages(doc)) { s->restore = page; s->restore_id = g_timeout_add(60, restore_cb, s); }
  }
  gtk_widget_grab_focus(doc->view);
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(s->window));
  if (!focus || !gtk_widget_is_ancestor(focus, doc->view)) gtk_widget_child_focus(doc->view, GTK_DIR_TAB_FORWARD);
  if (s->untitled && !doc->editing) toggle_edit(s);
  if ((s->reedit || lost) && !doc->editing) toggle_edit(s);
  if (lost) od_toast(s->window, s->elsewhere ? _("Изменения восстановлены. Исходный файл с тех пор менялся, Docs спросит имя при сохранении") : _("Изменения восстановлены, осталось сохранить"));
  if (!doc->editing && open != od_paged_open && od_setting_int("open_mode", 0) == 1) toggle_edit(s);
  s->reedit = FALSE;
  if (s->chat) { od_chat_doc_opened(s->chat); chat_layout(s); }
  g_free(path);
  if (g_getenv("OD_EDIT") && !doc->editing) toggle_edit(s);
  if (g_getenv("OD_AI_SCRIPT")) od_ai_test_start(s->window, doc);
  if (g_getenv("OD_FULLSCREEN")) set_fullscreen(s, TRUE);
  if (g_getenv("OD_SIDEBAR")) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->btn_sidebar), TRUE);
  if (g_getenv("OD_FIND")) { find_open(s); gtk_entry_set_text(GTK_ENTRY(s->search_entry), g_getenv("OD_FIND")); }
  return G_SOURCE_REMOVE;
}

static void looked(int bad, void *data) {
  Shell *s = data;
  s->look = NULL;
  if (bad) {
    const char *labels[] = {_("Не открывать"), _("Всё равно открыть")};
    if (s->splash) od_splash_finish(s->splash);
    guint gen = s->gen;
    GtkWidget *window = g_object_ref(s->window);
    int r = od_confirm_with(window, OD_FIG_LOCK, _("Этот файл опасно открывать"), _("Docs проверил его отдельно от всего, и проверка сломалась. Так бывает у повреждённых файлов и у тех, что сделаны, чтобы навредить."), labels, 2);
    gboolean same = s->gen == gen && s->window;
    g_object_unref(window);
    if (!same) return;
    if (r != 1) { g_clear_pointer(&s->pending, g_free); go_home(s); return; }
  }
  s->open_id = g_timeout_add(10, open_idle, s);
}

gboolean od_shell_known(const char *path) {
  const char *dot = strrchr(path, '.');
  if (!dot || strchr(dot, '/')) return FALSE;
  char *e = g_ascii_strdown(dot + 1, -1);
  gboolean ok = FALSE;
  for (guint i = 0; i < G_N_ELEMENTS(backends) && !ok; i++) ok = backends[i].kind != K_CODE && !strcmp(backends[i].ext, e);
  g_free(e);
  return ok;
}

void od_shell_open(GtkWidget *window, const char *path) {
  Shell *s = g_object_get_data(G_OBJECT(window), "od-shell");
  if (!s || !path) return;
  if (!confirm_discard(s)) return;
  OdLost *lost = NULL;
  if (s->next_lost) { lost = s->next_lost; s->next_lost = NULL; }
  else {
    char *full = g_canonicalize_filename(path, NULL);
    if ((lost = od_draft_find(full))) {
      const char *labels[] = {_("Восстановить"), _("Удалить черновик"), _("Отмена")};
      char *when = od_format_date(lost->time, TRUE), *body = g_strdup_printf(_("В прошлый раз Docs закрылся раньше, чем вы сохранили этот документ. Изменения остались в черновике: %s."), when);
      int r = od_confirm_with(window, OD_FIG_RESCUE, _("Вернуть несохранённые изменения?"), body, labels, 3);
      g_free(when); g_free(body);
      if (r != 0 && r != 1) { g_free(full); od_lost_free(lost); return; }
      if (r == 1) { od_lost_delete(lost); g_clear_pointer(&lost, od_lost_free); }
    }
    g_free(full);
  }
  if (lost && !od_lost_take(lost)) g_clear_pointer(&lost, od_lost_free);
  close_doc(s);
  g_clear_pointer(&s->failed, g_free);
  g_free(s->pending);
  g_clear_pointer(&s->pending_lost, od_lost_free);
  s->pending_lost = lost;
  s->pending = lost ? g_strdup(lost->file) : g_canonicalize_filename(path, NULL);
  char *base = g_path_get_basename(path);
  gtk_label_set_text(GTK_LABEL(s->loading_label), base);
  g_free(base);
  s->pending_untitled = FALSE;
  show_page(s, "loading");
  update_chrome(s);
  drop_source(&s->open_id);
  s->look = od_first_look(s->pending, looked, s);
  if (!s->look) s->open_id = g_timeout_add(30, open_idle, s);
}

static void go_home(Shell *s) {
  if (!confirm_discard(s)) return;
  drop_source(&s->open_id);
  g_clear_pointer(&s->pending, g_free);
  g_clear_pointer(&s->failed, g_free);
  if (s->fullscreen) set_fullscreen(s, FALSE);
  close_doc(s);
  od_home_refresh(s->home);
  show_page(s, "welcome");
  update_file_info(s);
  update_chrome(s);
  if (s->chat) { od_chat_doc_opened(s->chat); chat_layout(s); }
}

static void purge_drafts(void) {
  char *root = g_build_filename(g_get_user_cache_dir(), "docs", "new", NULL);
  GDir *d = g_dir_open(root, 0, NULL);
  const char *n;
  while (d && (n = g_dir_read_name(d))) {
    char *dir = g_build_filename(root, n, NULL);
    GStatBuf st;
    if (g_uuid_string_is_valid(n) && g_stat(dir, &st) == 0 && time(NULL) - st.st_mtime > 2 * 86400) {
      GDir *in = g_dir_open(dir, 0, NULL);
      const char *f;
      while (in && (f = g_dir_read_name(in))) {
        char *p = g_build_filename(dir, f, NULL);
        g_unlink(p);
        g_free(p);
      }
      if (in) g_dir_close(in);
      g_rmdir(dir);
    }
    g_free(dir);
  }
  if (d) g_dir_close(d);
  g_free(root);
}

static void create_doc(Shell *s, const char *ext) {
  static const struct { const char *ext, *name; } names[] = {
    {"docx", N_("Новый документ")}, {"xlsx", N_("Новая таблица")}, {"pptx", N_("Новая презентация")}, {"md", N_("Новая заметка")}, {"pdf", N_("Новый PDF")}};
  const char *name = "";
  purge_drafts();
  for (guint i = 0; i < G_N_ELEMENTS(names); i++) if (!strcmp(names[i].ext, ext)) name = _(names[i].name);
  GBytes *b = NULL;
  if (!strcmp(ext, "pdf") && !(b = pdfnew_ask(s->window))) return;
  char *res = g_strdup_printf("/docs/templates/blank%s.%s", od_lang() == OD_LANG_RU || od_lang() == OD_LANG_KK || od_lang() == OD_LANG_UK || od_lang() == OD_LANG_UZ ? "-ru" : "", ext);
  if (!b) b = g_resources_lookup_data(res, 0, NULL);
  if (!b) {
    g_free(res);
    res = g_strdup_printf("/docs/templates/blank.%s", ext);
    b = g_resources_lookup_data(res, 0, NULL);
  }
  char *uuid = g_uuid_string_random();
  char *dir = g_build_filename(g_get_user_cache_dir(), "docs", "new", uuid, NULL);
  char *file = g_strdup_printf("%s.%s", name, ext), *path = g_build_filename(dir, file, NULL);
  g_mkdir_with_parents(dir, 0700);
  gsize len = 0;
  const char *data = b ? g_bytes_get_data(b, &len) : "";
  GError *error = NULL;
  if (!g_file_set_contents(path, data, len, &error)) {
    od_toast(s->window, error->message);
    g_clear_error(&error);
  } else if (confirm_discard(s)) {
    close_doc(s);
    od_shell_open(s->window, path);
    s->pending_untitled = TRUE;
  }
  if (b) g_bytes_unref(b);
  g_free(res); g_free(uuid); g_free(dir); g_free(file); g_free(path);
}

gboolean od_shell_open_new(GtkWidget *window, const char *path) {
  Shell *s = g_object_get_data(G_OBJECT(window), "od-shell");
  if (!s || !confirm_discard(s)) return FALSE;
  close_doc(s);
  od_shell_open(s->window, path);
  s->pending_untitled = TRUE;
  return TRUE;
}

void od_shell_create(GtkWidget *window, const char *ext) { create_doc(g_object_get_data(G_OBJECT(window), "od-shell"), ext); }

static void home_open(const char *path, gpointer s) { od_shell_open(((Shell *)s)->window, path); }
static void home_create(const char *ext, gpointer s) { create_doc(s, ext); }
static void home_rescue(OdLost *l, gpointer data) {
  Shell *s = data;
  od_lost_free(s->next_lost);
  s->next_lost = l;
  od_shell_open(s->window, l->path);
}
static void home_choose(gpointer s) { open_dialog(s); }
static gboolean home_known(const char *path) { return kind_of(path) == K_DOC; }

static void add_filters(GtkFileChooser *fc) {
  GtkFileFilter *all = gtk_file_filter_new();
  gtk_file_filter_set_name(all, _("Все документы"));
  for (guint i = 0; i < G_N_ELEMENTS(backends); i++) {
    char *pat = g_strdup_printf("*.%s", backends[i].ext);
    gtk_file_filter_add_pattern(all, pat);
    char *up = g_ascii_strup(pat, -1);
    gtk_file_filter_add_pattern(all, up);
    g_free(pat); g_free(up);
  }
  gtk_file_chooser_add_filter(fc, all);
  GtkFileFilter *any = gtk_file_filter_new();
  gtk_file_filter_set_name(any, _("Все файлы"));
  gtk_file_filter_add_pattern(any, "*");
  gtk_file_chooser_add_filter(fc, any);
}

static void open_dialog(Shell *s) {
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Открыть документ"), GTK_WINDOW(s->window),
                                                        GTK_FILE_CHOOSER_ACTION_OPEN, _("Открыть"), _("Отмена"));
  add_filters(GTK_FILE_CHOOSER(n));
  if (s->doc && !s->untitled) {
    char *dir = g_path_get_dirname(s->doc->path);
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(n), dir);
    g_free(dir);
  }
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) {
    char *f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
    od_shell_open(s->window, f);
    g_free(f);
  }
  g_object_unref(n);
}

static char *ask_save_path(Shell *s, const char *ext) {
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Сохранить как"), GTK_WINDOW(s->window),
                                                        GTK_FILE_CHOOSER_ACTION_SAVE, _("Сохранить"), _("Отмена"));
  gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(n), TRUE);
  char *dir = g_path_get_dirname(s->doc->path), *base = g_path_get_basename(s->doc->path);
  if (s->untitled) {
    const char *docs = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS);
    g_free(dir);
    dir = g_strdup(docs ? docs : g_get_home_dir());
  }
  if (ext) {
    char *dot = strrchr(base, '.');
    if (dot) *dot = 0;
    char *nb = g_strdup_printf("%s.%s", base, ext);
    g_free(base);
    base = nb;
  }
  gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(n), dir);
  gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(n), base);
  g_free(dir); g_free(base);
  GtkFileFilter *pptx = NULL;
  if (!ext && od_paged_slides_can(s->doc) && !secret(s)) {
    GtkFileFilter *pdf = gtk_file_filter_new();
    gtk_file_filter_set_name(pdf, "PDF (.pdf)");
    gtk_file_filter_add_pattern(pdf, "*.[pP][dD][fF]");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(n), pdf);
    pptx = gtk_file_filter_new();
    gtk_file_filter_set_name(pptx, _("Презентация PowerPoint (.pptx)"));
    gtk_file_filter_add_pattern(pptx, "*.[pP][pP][tT][xX]");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(n), g_object_ref(pptx));
  }
  char *f = NULL;
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT)
    f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
  if (f && pptx && gtk_file_chooser_get_filter(GTK_FILE_CHOOSER(n)) == pptx && !g_str_has_suffix(f, ".pptx")) {
    char *dot = strrchr(f, '.'), *slash = strrchr(f, G_DIR_SEPARATOR);
    if (dot && dot > slash && !g_ascii_strcasecmp(dot, ".pdf")) *dot = 0;
    char *nf = g_strconcat(f, ".pptx", NULL);
    g_free(f);
    f = nf;
  }
  if (pptx) g_object_unref(pptx);
  g_object_unref(n);
  return f;
}

static gboolean write_doc(Shell *s, const char *path, GError **error) {
  OdDoc *d = s->doc;
  char *ext = od_ext(path);
  gboolean lock = s->lock && od_lock_can_write(ext), ours = g_ptr_array_find_with_equal_func(s->held, path, g_str_equal, NULL);
  g_free(ext);
  if (lock && !ours) {
    if (!od_safe_put(path, s->lock, NULL, error)) return FALSE;
    g_ptr_array_add(s->held, g_strdup(path));
  }
  od_safe_set_password(path, lock ? s->lock : NULL);
  od_backup_before_save(path);
  if (!d->ops->save(d, path, error)) return FALSE;
  if (lock && secret(s) && s->lock_changed) od_backup_seal(path, s->lock);
  if (lock && secret(s)) od_preview_forget(path);
  od_keys_set(s->keys, path, s->lock);
  s->lock_changed = FALSE;
  d->modified = FALSE;
  return TRUE;
}

static gboolean lock_fits(Shell *s, const char *path) {
  char *ext = od_ext(path);
  gboolean ok = !secret(s) || od_lock_can_write(ext) || !strcmp(ext, "pdf");
  if (!ok) {
    char *body = g_strdup_printf(_("У формата .%s нет защиты паролем: такой файл откроет любой."), ext);
    const char *labels[] = {_("Сохранить без пароля"), _("Отмена")};
    ok = od_confirm(s->window, _("Сохранить без пароля?"), body, labels, 2) == 0;
    g_free(body);
  }
  g_free(ext);
  return ok;
}

static gboolean save_doc(Shell *s, gboolean as) {
  OdDoc *d = s->doc;
  if (!d || !d->ops->save) return FALSE;
  if (d->save_note) {
    const char *labels[] = {_("Сохранить"), _("Отмена")};
    if (od_confirm(s->window, _("Часть оформления не сохранится"), d->save_note, labels, 2) != 0) return FALSE;
  }
  char *path = NULL;
  if (as || d->save_ext || s->untitled || s->elsewhere) {
    path = ask_save_path(s, d->save_ext);
    if (!path) return FALSE;
  } else path = g_strdup(d->path);
  char *as_ext = od_ext(path);
  gboolean slides = as && !strcmp(as_ext, "pptx") && od_paged_slides_can(d) && !secret(s);
  g_free(as_ext);
  if (slides) {
    od_paged_to_slides(d, path);
    g_free(path);
    return FALSE;
  }
  if (!lock_fits(s, path)) { g_free(path); return FALSE; }
  GError *error = NULL;
  gboolean ok = write_doc(s, path, &error);
  if (ok) {
    if (g_strcmp0(path, d->path)) {
      g_free(d->path);
      d->path = g_strdup(path);
      d->save_ext = NULL;
      d->save_note = NULL;
    }
    s->untitled = s->elsewhere = FALSE;
    drop_draft(s);
    add_recent(path);
    preview_soon(s);
    char *ext = od_ext(path);
    if (!od_lock_can_write(ext) && strcmp(ext, "pdf")) g_clear_pointer(&s->lock, od_secret_free);
    g_free(ext);
    update_file_info(s);
    update_chrome(s);
    od_cheer(s->window, OD_CHEER_SAVED, _("Сохранено"));
    od_figure_play(s->ai_face);
  } else {
    const char *labels[] = {"OK"};
    od_confirm(s->window, _("Не удалось сохранить"), error ? error->message : NULL, labels, 1);
    g_clear_error(&error);
  }
  g_free(path);
  return ok;
}

static gboolean autosave_cb(gpointer data) {
  Shell *s = data;
  OdDoc *d = s->doc;
  if (!dirty(s) || s->untitled || s->elsewhere || d->save_note || d->save_ext || !d->ops->save || (s->chat && od_chat_busy(s->chat)) ||
      g_get_monotonic_time() - s->last_key < 3 * G_USEC_PER_SEC || gtk_grab_get_current()) return G_SOURCE_CONTINUE;
  GError *error = NULL;
  if (write_doc(s, d->path, &error)) {
    drop_draft(s);
    update_file_info(s);
    update_chrome(s);
  } else {
    od_cheer(s->window, OD_CHEER_SAD, _("Автосохранение не удалось"));
    g_clear_error(&error);
  }
  return G_SOURCE_CONTINUE;
}

static void autosave_start(Shell *s) {
  drop_source(&s->autosave_id);
  int min = od_setting_int("autosave", 0);
  if (min > 0) s->autosave_id = g_timeout_add_seconds(min * 60, autosave_cb, s);
}

static gboolean crash_cb(gpointer data) {
  Shell *s = data;
  if (s->splash || gtk_grab_get_current() || s->open_id) return G_SOURCE_CONTINUE;
  s->crash_id = 0;
  od_crash_show(s->window);
  return G_SOURCE_REMOVE;
}

static gboolean draft_cb(gpointer data) {
  Shell *s = data;
  gint64 now = g_get_monotonic_time();
  if (!s->doc || !s->doc->ops->draft || !od_setting_bool("drafts", TRUE) || !(s->doc->modified) || s->touched == s->drafted || now < s->draft_next ||
      now - s->last_key < G_USEC_PER_SEC * 3 / 2 || gtk_grab_get_current() || (s->chat && od_chat_busy(s->chat))) return G_SOURCE_CONTINUE;
  guint at = s->touched;
  od_draft_write(s->draft, s->doc, s->untitled, secret(s) ? s->lock : NULL);
  s->drafted = at;
  s->draft_next = g_get_monotonic_time() + (g_get_monotonic_time() - now) * 50;
  return G_SOURCE_CONTINUE;
}

static gint name_cmp(gconstpointer a, gconstpointer b) {
  return g_utf8_collate(*(char **)a, *(char **)b);
}

static void open_sibling(Shell *s, int dir) {
  const char *from = s->doc ? s->doc->path : s->pending ? s->pending : s->failed;
  if (!from) return;
  char *folder = g_path_get_dirname(from), *self = g_path_get_basename(from);
  GDir *gd = g_dir_open(folder, 0, NULL);
  if (!gd) { g_free(folder); g_free(self); return; }
  GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
  int kind = kind_of(from);
  const char *n;
  while ((n = g_dir_read_name(gd))) {
    if (n[0] == '.') continue;
    char *full = g_build_filename(folder, n, NULL);
    if (kind_of(n) == kind && g_file_test(full, G_FILE_TEST_IS_REGULAR)) g_ptr_array_add(names, g_strdup(n));
    g_free(full);
  }
  g_dir_close(gd);
  g_ptr_array_sort(names, name_cmp);
  int idx = -1;
  for (guint i = 0; i < names->len; i++) if (!strcmp(names->pdata[i], self)) idx = i;
  if (names->len > 1 && idx >= 0) {
    int next = (idx + dir + names->len) % names->len;
    char *full = g_build_filename(folder, names->pdata[next], NULL);
    od_shell_open(s->window, full);
    g_free(full);
  }
  g_ptr_array_unref(names);
  g_free(folder); g_free(self);
}

static void chat_show(Shell *s, gboolean on);

static void chat_fullscreen(Shell *s, gboolean fs) {
  if (fs) { s->chat_before_full = s->chat_open; chat_show(s, FALSE); }
  else {
    if (s->chat_before_full) chat_show(s, TRUE);
    s->chat_before_full = FALSE;
  }
}

static void set_fullscreen(Shell *s, gboolean fs) {
  if (s->fullscreen == fs) return;
  s->fullscreen = fs;
  if (fs) {
    s->own_screen = !s->on_screen;
    if (s->own_screen) gtk_window_fullscreen(GTK_WINDOW(s->window));
  } else if (s->own_screen) {
    s->own_screen = FALSE;
    gtk_window_unfullscreen(GTK_WINDOW(s->window));
  }
  chat_fullscreen(s, fs);
  if (fs) gtk_revealer_set_reveal_child(GTK_REVEALER(s->search_revealer), FALSE);
  if (s->doc) {
    s->doc->fullscreen = fs;
    if (s->doc->ops->set_fullscreen) s->doc->ops->set_fullscreen(s->doc, fs);
  }
  update_chrome(s);
}

void od_shell_fullscreen(GtkWidget *window, gboolean on) {
  Shell *s = g_object_get_data(G_OBJECT(window), "od-shell");
  if (s) set_fullscreen(s, on);
}

static void toggle_edit(Shell *s) {
  OdDoc *d = s->doc;
  if (!d || !(d->caps & OD_CAP_EDIT) || !d->ops->set_editing) return;
  gboolean on = !d->editing;
  d->editing = on;
  d->ops->set_editing(d, on);
  update_chrome(s);
}

static void do_zoom(Shell *s, OdZoom how) {
  if (s->doc && (s->doc->caps & OD_CAP_ZOOM) && s->doc->ops->zoom) {
    s->doc->ops->zoom(s->doc, how);
    update_chrome(s);
  }
}

static void find_open(Shell *s) {
  if (!s->doc || !(s->doc->caps & OD_CAP_FIND)) return;
  GtkWidget *now = gtk_window_get_focus(GTK_WINDOW(s->window));
  if (s->doc && now && gtk_widget_is_ancestor(now, s->doc->view)) g_set_weak_pointer(&s->was_focus, now);
  gtk_revealer_set_reveal_child(GTK_REVEALER(s->search_revealer), TRUE);
  if (gtk_widget_get_realized(s->window)) gtk_widget_realize(s->search_entry);
  gtk_widget_grab_focus(s->search_entry);
}

static void find_close(Shell *s) {
  gtk_revealer_set_reveal_child(GTK_REVEALER(s->search_revealer), FALSE);
  gtk_revealer_set_reveal_child(GTK_REVEALER(s->replace_rev), FALSE);
  if (s->doc && s->doc->ops->find) s->doc->ops->find(s->doc, "", FALSE);
  gtk_label_set_text(GTK_LABEL(s->search_count), "");
  if (!s->doc) return;
  if (s->was_focus && gtk_widget_is_ancestor(s->was_focus, s->doc->view) && gtk_widget_get_mapped(s->was_focus)) gtk_widget_grab_focus(s->was_focus);
  else {
    gtk_window_set_focus(GTK_WINDOW(s->window), NULL);
    gtk_widget_grab_focus(s->doc->view);
  }
}

static void show_matches(Shell *s, gboolean found) {
  const char *t = gtk_entry_get_text(GTK_ENTRY(s->search_entry));
  int at = 0, n = *t && s->doc->ops->find_count ? s->doc->ops->find_count(s->doc, t, &at) : 0;
  char *say = n && at ? g_strdup_printf(_("%d из %d"), at, n) : n ? g_strdup_printf("%d", n) : g_strdup(*t && (!found || s->doc->ops->find_count) ? _("Не найдено") : "");
  gtk_label_set_text(GTK_LABEL(s->search_count), say);
  g_free(say);
}

static void find_run(Shell *s, gboolean back) {
  if (!s->doc || !s->doc->ops->find) return;
  const char *t = gtk_entry_get_text(GTK_ENTRY(s->search_entry));
  s->doc->find_case = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(s->btn_case));
  s->doc->find_word = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(s->btn_word));
  gboolean found = s->doc->ops->find(s->doc, t, back);
  show_matches(s, found);
}

static void replace_open(Shell *s) {
  if (!s->doc || !s->doc->ops->replace || !(s->doc->caps & OD_CAP_EDIT)) return;
  if (!s->doc->editing) toggle_edit(s);
  find_open(s);
  gtk_revealer_set_reveal_child(GTK_REVEALER(s->replace_rev), TRUE);
  if (*gtk_entry_get_text(GTK_ENTRY(s->search_entry))) gtk_widget_grab_focus(s->replace_entry);
}

static void replace_run(Shell *s, gboolean all) {
  const char *t = gtk_entry_get_text(GTK_ENTRY(s->search_entry)), *with = gtk_entry_get_text(GTK_ENTRY(s->replace_entry));
  if (!s->doc || !s->doc->ops->replace) return;
  if (!*t) { gtk_widget_grab_focus(s->search_entry); return; }
  if (!s->doc->editing) toggle_edit(s);
  s->doc->find_case = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(s->btn_case));
  s->doc->find_word = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(s->btn_word));
  int n = s->doc->ops->replace(s->doc, t, with, all);
  s->touched++;
  update_chrome(s);
  if (!all) { show_matches(s, TRUE); return; }
  char *say = n ? g_strdup_printf(od_plural(n, "Заменено: %d место", "Заменено: %d места", "Заменено: %d мест", "Replaced in %d place", "Replaced in %d places"), n) : g_strdup(_("Не найдено"));
  gtk_label_set_text(GTK_LABEL(s->search_count), say);
  g_free(say);
}

static void on_open(GtkWidget *b, Shell *s) { open_dialog(s); }
static void on_prev(GtkWidget *b, Shell *s) { open_sibling(s, -1); }
static void on_next(GtkWidget *b, Shell *s) { open_sibling(s, +1); }
static void on_edit(GtkWidget *b, Shell *s) {
  if (s->updating || !s->doc) return;
  if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)) != s->doc->editing) toggle_edit(s);
}
static void on_save(GtkWidget *b, Shell *s) { save_doc(s, FALSE); }
static void on_save_as(GtkWidget *b, Shell *s) { save_doc(s, TRUE); }
static void on_full(GtkWidget *b, Shell *s) { set_fullscreen(s, !s->fullscreen); }
static void on_search(GtkWidget *b, Shell *s) {
  if (gtk_revealer_get_reveal_child(GTK_REVEALER(s->search_revealer))) find_close(s); else find_open(s);
}
static void on_sidebar(GtkWidget *b, Shell *s) {
  if (s->updating) return;
  s->sidebar = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b));
  if (s->doc && s->doc->ops->set_sidebar) s->doc->ops->set_sidebar(s->doc, s->sidebar);
}
static void on_zoom_in(GtkWidget *b, Shell *s) { do_zoom(s, OD_ZOOM_IN); }
static void on_zoom_out(GtkWidget *b, Shell *s) { do_zoom(s, OD_ZOOM_OUT); }
static void on_zoom_fit(GtkWidget *b, Shell *s) { do_zoom(s, OD_ZOOM_FIT); }
static void on_zoom_reset(GtkWidget *b, Shell *s) { do_zoom(s, OD_ZOOM_RESET); }
static void on_page_prev(GtkWidget *b, Shell *s) {
  if (s->doc && s->doc->ops->goto_page) s->doc->ops->goto_page(s->doc, s->doc->ops->get_page(s->doc) - 1);
}
static void on_page_next(GtkWidget *b, Shell *s) {
  if (s->doc && s->doc->ops->goto_page) s->doc->ops->goto_page(s->doc, s->doc->ops->get_page(s->doc) + 1);
}
static void on_page_entry(GtkWidget *e, Shell *s) {
  int p = atoi(gtk_entry_get_text(GTK_ENTRY(e)));
  if (s->doc && s->doc->ops->goto_page && p > 0) s->doc->ops->goto_page(s->doc, p - 1);
  gtk_widget_grab_focus(s->doc->view);
  update_chrome(s);
}
static void on_search_changed(GtkWidget *e, Shell *s) { find_run(s, FALSE); }
static void on_search_activate(GtkWidget *e, Shell *s) { find_run(s, FALSE); }
static void on_search_prev(GtkWidget *b, Shell *s) { find_run(s, TRUE); }
static void on_search_next(GtkWidget *b, Shell *s) { find_run(s, FALSE); }
static void on_search_close(GtkWidget *b, Shell *s) { find_close(s); }
static void on_replace_toggle(GtkWidget *b, Shell *s) {
  if (gtk_revealer_get_reveal_child(GTK_REVEALER(s->replace_rev))) gtk_revealer_set_reveal_child(GTK_REVEALER(s->replace_rev), FALSE); else replace_open(s);
}
static void on_replace_one(GtkWidget *b, Shell *s) { replace_run(s, FALSE); }
static void on_replace_all(GtkWidget *b, Shell *s) { replace_run(s, TRUE); }
static void print_doc(Shell *s, gboolean pdf) {
  if (!od_print_can(s->doc)) return;
  char *base = g_path_get_basename(s->doc->path);
  od_print(s->window, s->doc, base, pdf);
  g_free(base);
}
static void on_print(GtkWidget *b, Shell *s) { print_doc(s, FALSE); }
static void on_pdf(GtkWidget *b, Shell *s) { print_doc(s, TRUE); }
static void on_password(GtkWidget *b, Shell *s) {
  if (!s->doc || !can_lock(s->doc)) return;
  char *base = g_path_get_basename(s->doc->path), *pw = NULL;
  int r = od_password_dialog(s->window, base, secret(s), &pw);
  g_free(base);
  if (!r || !s->doc) { od_secret_free(pw); return; }
  od_secret_free(s->lock);
  s->lock = pw;
  s->lock_changed = TRUE;
  update_chrome(s);
  od_toast(s->window, pw ? _("Пароль начнёт действовать после сохранения") : _("Пароль исчезнет после сохранения"));
}
static void on_retry(GtkWidget *b, Shell *s) {
  char *path = g_strdup(s->failed);
  if (path) od_shell_open(s->window, path);
  g_free(path);
}
static void on_show_folder(GtkWidget *b, Shell *s) {
  if (!s->doc) return;
  char *uri = g_filename_to_uri(s->doc->path, NULL, NULL);
  GDBusProxy *p = g_dbus_proxy_new_for_bus_sync(G_BUS_TYPE_SESSION, G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES, NULL,
                                                "org.freedesktop.FileManager1", "/org/freedesktop/FileManager1",
                                                "org.freedesktop.FileManager1", NULL, NULL);
  if (p) {
    const char *uris[] = {uri, NULL};
    g_dbus_proxy_call(p, "ShowItems", g_variant_new("(^ass)", uris, ""), 0, -1, NULL, NULL, NULL);
    g_object_unref(p);
  }
  g_free(uri);
}
static void on_open_with(GtkWidget *b, Shell *s) {
  if (!s->doc) return;
  GtkWidget *dlg = gtk_app_chooser_dialog_new(GTK_WINDOW(s->window), GTK_DIALOG_MODAL,
                                              g_file_new_for_path(s->doc->path));
  if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK) {
    GAppInfo *app = gtk_app_chooser_get_app_info(GTK_APP_CHOOSER(dlg));
    if (app) {
      GFile *f = g_file_new_for_path(s->doc->path);
      GList *l = g_list_append(NULL, f);
      g_app_info_launch(app, l, NULL, NULL);
      g_list_free(l);
      g_object_unref(f);
      g_object_unref(app);
    }
  }
  gtk_widget_destroy(dlg);
}

static void chat_toggle(Shell *s);
static gboolean on_key(GtkWidget *w, GdkEventKey *e, Shell *s) {
  guint mods = e->state & gtk_accelerator_get_default_mod_mask();
  gboolean ctrl = mods == GDK_CONTROL_MASK, ctrl_shift = mods == (GDK_CONTROL_MASK | GDK_SHIFT_MASK);
  guint k = gdk_keyval_to_lower(e->keyval);
  gboolean text = focus_is_text(s);
  if (s->splash) od_splash_finish(s->splash);
  s->last_key = g_get_monotonic_time();
  if (ctrl && k == GDK_KEY_comma) { if (settings_on(s)) settings_close(s); else show_settings(s, NULL); return TRUE; }
  if (e->keyval == GDK_KEY_F1) { show_settings(s, "keys"); return TRUE; }
  if (settings_on(s)) {
    if (e->keyval == GDK_KEY_Escape) { if (!od_settings_back(s->settings)) settings_close(s); return TRUE; }
    if (e->keyval == GDK_KEY_F11) { set_fullscreen(s, !s->fullscreen); return TRUE; }
    if (ctrl && (k == GDK_KEY_w || k == GDK_KEY_q)) { gtk_window_close(GTK_WINDOW(s->window)); return TRUE; }
    return FALSE;
  }
  if (mods == GDK_MOD1_MASK && k == GDK_KEY_a) { chat_toggle(s); return TRUE; }
  if (mods == GDK_MOD1_MASK && e->keyval == GDK_KEY_Home) { go_home(s); return TRUE; }
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(w));
  if (s->chat && focus && gtk_widget_is_ancestor(focus, s->chat)) {
    if (e->keyval == GDK_KEY_F11) { set_fullscreen(s, !s->fullscreen); return TRUE; }
    if (ctrl && k == GDK_KEY_s) { if (dirty(s) || (s->doc && s->untitled)) save_doc(s, FALSE); return TRUE; }
    if (ctrl && (k == GDK_KEY_w || k == GDK_KEY_q)) { gtk_window_close(GTK_WINDOW(w)); return TRUE; }
    return od_chat_key(s->chat, e);
  }

  if (e->keyval == GDK_KEY_Escape) {
    if (gtk_revealer_get_reveal_child(GTK_REVEALER(s->search_revealer))) { find_close(s); return TRUE; }
  }
  GtkWidget *held = gtk_grab_get_current(), *pop = focus ? gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) : NULL;
  if (!pop && held) pop = gtk_widget_get_ancestor(held, GTK_TYPE_POPOVER);
  if (pop && !(mods & ~GDK_SHIFT_MASK)) {
    if (e->keyval != GDK_KEY_Escape) return FALSE;
    gtk_popover_popdown(GTK_POPOVER(pop));
    return TRUE;
  }
  if (s->doc && s->doc->ops->key_press && !gtk_widget_has_focus(s->search_entry) && !gtk_widget_has_focus(s->replace_entry) &&
      !gtk_widget_has_focus(s->page_entry) && s->doc->ops->key_press(s->doc, e))
    return TRUE;
  if (e->keyval == GDK_KEY_Escape && s->fullscreen) { set_fullscreen(s, FALSE); return TRUE; }
  if (e->keyval == GDK_KEY_F11 || (!text && !mods && k == GDK_KEY_f)) { set_fullscreen(s, !s->fullscreen); return TRUE; }
  if (ctrl && k == GDK_KEY_o) { open_dialog(s); return TRUE; }
  if (ctrl && k == GDK_KEY_p) { print_doc(s, FALSE); return TRUE; }
  if (ctrl && k == GDK_KEY_s) { if (dirty(s) || (s->doc && s->untitled)) save_doc(s, FALSE); return TRUE; }
  if (ctrl_shift && k == GDK_KEY_s) { save_doc(s, TRUE); return TRUE; }
  if (ctrl && k == GDK_KEY_e) { toggle_edit(s); return TRUE; }
  if (ctrl && k == GDK_KEY_f) { find_open(s); return TRUE; }
  if (ctrl && k == GDK_KEY_h) { replace_open(s); return TRUE; }
  if (e->keyval == GDK_KEY_F3 || (ctrl && k == GDK_KEY_g)) { find_open(s); find_run(s, FALSE); return TRUE; }
  if ((e->keyval == GDK_KEY_F3 && mods == GDK_SHIFT_MASK) || (ctrl_shift && k == GDK_KEY_g)) { find_run(s, TRUE); return TRUE; }
  if (ctrl && (k == GDK_KEY_plus || k == GDK_KEY_equal || k == GDK_KEY_KP_Add)) { do_zoom(s, OD_ZOOM_IN); return TRUE; }
  if (ctrl && (k == GDK_KEY_minus || k == GDK_KEY_KP_Subtract)) { do_zoom(s, OD_ZOOM_OUT); return TRUE; }
  if (ctrl && (k == GDK_KEY_0 || k == GDK_KEY_KP_0)) { do_zoom(s, OD_ZOOM_RESET); return TRUE; }
  if (ctrl && k == GDK_KEY_9) { do_zoom(s, OD_ZOOM_FIT); return TRUE; }
  if (mods == GDK_MOD1_MASK && e->keyval == GDK_KEY_Left) { open_sibling(s, -1); return TRUE; }
  if (mods == GDK_MOD1_MASK && e->keyval == GDK_KEY_Right) { open_sibling(s, +1); return TRUE; }
  if (ctrl && (k == GDK_KEY_w || k == GDK_KEY_q)) { gtk_window_close(GTK_WINDOW(s->window)); return TRUE; }
  if (!text && !mods && k == GDK_KEY_e && s->doc && !s->doc->editing) { toggle_edit(s); return TRUE; }
  return FALSE;
}

static gboolean on_delete(GtkWidget *w, GdkEvent *e, Shell *s) {
  if (!confirm_discard(s)) return TRUE;
  remember(s);
  return FALSE;
}

static char **again;
static int again_n;
char **od_restart_files(int *n) { *n = again_n; return again; }

typedef struct { GtkWidget *sw; const char *key; gboolean (*running)(void); } Ask;
static void ask_free(gpointer p) { Ask *a = p; g_object_unref(a->sw); g_free(a); }

static gboolean rebuild_all(gboolean lang_too, OdLang lang);
static gboolean restart_ask(gpointer data) {
  Ask *a = data;
  gboolean want = od_setting_bool(a->key, TRUE);
  if (!gtk_widget_get_mapped(a->sw) || want == a->running()) return G_SOURCE_REMOVE;
  if (!rebuild_all(FALSE, 0)) {
    od_setting_set_bool(a->key, !want);
    od_switch_set(a->sw, !want);
  }
  return G_SOURCE_REMOVE;
}
void od_restart_ask(GtkWidget *sw, const char *key, gboolean (*running)(void)) {
  Ask *a = g_new(Ask, 1);
  *a = (Ask){g_object_ref(sw), key, running};
  g_timeout_add_full(G_PRIORITY_DEFAULT, 220, restart_ask, a, ask_free);
}

static gboolean on_window_state(GtkWidget *w, GdkEventWindowState *e, Shell *s) {
  if (e->changed_mask & GDK_WINDOW_STATE_FULLSCREEN) {
    gboolean fs = (e->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) != 0;
    s->on_screen = fs;
    if (!fs && s->fullscreen) { s->own_screen = FALSE; set_fullscreen(s, FALSE); }
  }
  return FALSE;
}

static void on_drop(GtkWidget *w, GdkDragContext *ctx, int x, int y, GtkSelectionData *data, guint info, guint time, Shell *s) {
  GtkWidget *held = gtk_grab_get_current();
  if (held && GTK_IS_WINDOW(held) && held != w) { gtk_drag_finish(ctx, FALSE, FALSE, time); return; }
  char **uris = gtk_selection_data_get_uris(data);
  if (uris && uris[0]) {
    char *path = g_filename_from_uri(uris[0], NULL, NULL);
    if (path && !(!settings_on(s) && s->doc && od_slides_drop(s->doc, path, w, x, y))) od_shell_open(s->window, path);
    g_free(path);
  }
  g_strfreev(uris);
  gtk_drag_finish(ctx, TRUE, FALSE, time);
}

static void shell_free(gpointer p) {
  Shell *s = p;
  od_first_look_cancel(s->look);
  g_clear_weak_pointer(&s->was_focus);
  drop_source(&s->count_id);
  drop_source(&s->draft_id);
  drop_source(&s->crash_id);
  drop_source(&s->autosave_id);
  drop_source(&s->open_id); drop_source(&s->resp_id); drop_source(&s->preview_id); drop_source(&s->restore_id);
  if (s->splash) g_signal_handlers_disconnect_by_data(s->splash, s);
  if (s->doc) od_doc_free(s->doc);
  drop_draft(s);
  od_draft_free(s->draft);
  od_lost_free(s->next_lost); od_lost_free(s->pending_lost);
  release_lock(s);
  g_ptr_array_unref(s->held);
  g_hash_table_unref(s->keys);
  g_free(s->pending);
  g_free(s->failed);
  g_free(s->last_find);
  g_free(s);
}

static void build_ui(Shell *s);
static gboolean set_language(Shell *self, OdLang lang);
static void apply_animations(void) {
  GtkSettings *g = gtk_settings_get_default();
  if (!g) return;
  if (od_setting_bool("animations", TRUE)) gtk_settings_reset_property(g, "gtk-enable-animations");
  else g_object_set(g, "gtk-enable-animations", FALSE, NULL);
}

static void size_limits(Shell *s) {
  GtkWidget *w = s->window;
  GdkWindow *g = gtk_widget_get_window(w);
  GdkMonitor *m = g ? gdk_display_get_monitor_at_window(gdk_window_get_display(g), g) : NULL;
  GdkRectangle r = {0, 0, 0, 0};
  if (m) gdk_monitor_get_geometry(m, &r);
  GdkGeometry h = {.min_width = od_ui(600), .min_height = od_ui(440)};
  if (r.width > 0) { h.min_width = MIN(h.min_width, r.width); h.min_height = MIN(h.min_height, r.height); }
  h.max_width = r.width > 0 ? r.width : G_MAXSHORT;
  h.max_height = r.height > 0 ? r.height : G_MAXSHORT;
  if (s->limits[0] == h.min_width && s->limits[1] == h.min_height && s->limits[2] == h.max_width && s->limits[3] == h.max_height) return;
  s->limits[0] = h.min_width; s->limits[1] = h.min_height; s->limits[2] = h.max_width; s->limits[3] = h.max_height;
  gtk_window_set_geometry_hints(GTK_WINDOW(w), NULL, &h, GDK_HINT_MIN_SIZE | GDK_HINT_MAX_SIZE);
}
static gboolean on_configure(GtkWidget *w, GdkEventConfigure *e, Shell *s) { size_limits(s); return FALSE; }

static void on_realize_size(GtkWidget *w, Shell *s) {
  size_limits(s);
  if (g_getenv("OD_SIZE")) return;
  GdkDisplay *d = gtk_widget_get_display(w);
  GdkSeat *seat = gdk_display_get_default_seat(d);
  GdkMonitor *m = NULL;
  int px, py;
  if (seat && gdk_seat_get_pointer(seat)) { gdk_device_get_position(gdk_seat_get_pointer(seat), NULL, &px, &py); m = gdk_display_get_monitor_at_point(d, px, py); }
  if (!m) m = gdk_display_get_primary_monitor(d);
  if (!m) return;
  GdkRectangle wa;
  gdk_monitor_get_workarea(m, &wa);
  int ww, wh;
  gtk_window_get_size(GTK_WINDOW(w), &ww, &wh);
  int nw = MIN(ww, wa.width * 92 / 100), nh = MIN(wh, wa.height * 92 / 100);
  if (nw != ww || nh != wh) gtk_window_resize(GTK_WINDOW(w), MAX(nw, s->limits[0]), MAX(nh, s->limits[1]));
}

static void set_close(gpointer data) { settings_close(data); }
static void set_lang(OdLang lang, gpointer data) { set_language(data, lang); }

static void set_apply(const char *key, gpointer data) {
  Shell *s = data;
  static const char *const look[] = {"theme", "theme_mode", "theme_light", "theme_dark", "accent", "ui_scale", "text_size", "density", "ui_font", "doc_font", "mono_font", "doc_size", "doc_lines", "doc_width", NULL};
  if (g_strv_contains(look, key)) od_theme_apply();
  else if (!strcmp(key, "animations")) apply_animations();
  else if (!strcmp(key, "holidays")) px_hat = (int)sky_dress();
  else if (g_str_has_prefix(key, "outside")) od_outside_changed();
  else if (!strcmp(key, "recents") && !od_setting_bool("recents", TRUE)) od_setting_set_string("last", "");
  GList *w = gtk_application_get_windows(gtk_window_get_application(GTK_WINDOW(s->window)));
  for (; w; w = w->next) {
    Shell *o = g_object_get_data(G_OBJECT(w->data), "od-shell");
    if (!o) continue;
    if (!strcmp(key, "autosave")) autosave_start(o);
    if (!strcmp(key, "ui_scale")) size_limits(o);
    if (!strcmp(key, "drafts") && !od_setting_bool("drafts", TRUE)) od_draft_drop(o->draft);
    if (g_str_has_prefix(key, "spell") && o->doc) gtk_widget_queue_draw(o->doc->view);
    if (!strcmp(key, "sidebar")) { o->sidebar = od_setting_bool("sidebar", FALSE); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(o->btn_sidebar), o->sidebar); }
    if ((!strcmp(key, "page_zoom") || !strcmp(key, "inches")) && o->doc) od_paged_setting(o->doc, key);
    if (!strcmp(key, "recents") || !strcmp(key, "recents_count") || !strcmp(key, "clock12") || !strcmp(key, "date_format")) od_home_refresh(o->home);
    if ((!strcmp(key, "clock12") || !strcmp(key, "date_format")) && o->doc) update_file_info(o);
    update_chrome(o);
    gtk_widget_queue_draw(o->window);
  }
}

static void show_settings(Shell *s, const char *section) {
  if (!s->settings) {
    OdSettingsOps ops = {set_close, set_lang, set_apply, s};
    s->settings = od_settings_new(&ops);
    gtk_stack_add_named(GTK_STACK(s->stack), s->settings, "settings");
  }
  if (gtk_revealer_get_reveal_child(GTK_REVEALER(s->search_revealer))) find_close(s);
  ring_stop(s);
  od_settings_show(s->settings, section);
  gtk_stack_set_visible_child(GTK_STACK(s->stack), s->settings);
  gtk_window_set_focus(GTK_WINDOW(s->window), NULL);
  chat_layout(s);
  update_chrome(s);
}

static void settings_close(Shell *s) {
  s->chat_guide = FALSE;
  if (!settings_on(s)) return;
  gtk_stack_set_visible_child_name(GTK_STACK(s->stack), s->page);
  if (!g_strcmp0(s->page, "welcome")) od_home_refresh(s->home);
  chat_layout(s);
  update_chrome(s);
  if (s->chat_open) od_chat_focus(s->chat);
  else if (s->doc) gtk_widget_child_focus(s->doc->view, GTK_DIR_TAB_FORWARD);
}

#define CHAT_W 404
#define CHAT_GAP 12

static void chat_layout(Shell *s) {
  if (!s->chat) return;
  int w = gtk_widget_get_allocated_width(s->body);
  gboolean on = s->chat_open && (!settings_on(s) || s->chat_guide);
  int full = MIN((int)od_ui(CHAT_W), MAX(CHAT_W, w / 2)), cw = w > 1 && w < full + 156 ? MAX(220, w - 2 * CHAT_GAP) : full, old;
  gtk_widget_get_size_request(s->chat, &old, NULL);
  if (old != cw) gtk_widget_set_size_request(s->chat, cw, -1);
  int need = 0;
  gtk_widget_get_preferred_width(s->chat, &need, NULL);
  int room = on && w >= 900 ? MAX(cw, need) + CHAT_GAP : 0;
  gboolean under = s->doc && s->doc->ops->set_inset && !settings_on(s);
  if (under) s->doc->ops->set_inset(s->doc, room);
  if (!g_strcmp0(s->page, "welcome") && !settings_on(s)) { under = TRUE; od_home_set_inset(s->home, room); }
  if (gtk_widget_get_margin_end(s->stack) != (under ? 0 : room)) {
    gtk_widget_set_margin_end(s->stack, under ? 0 : room);
    g_idle_add_full(G_PRIORITY_HIGH_IDLE, od_resize_once, g_object_ref(s->body), g_object_unref);
  }
  od_scroll_inset(s->stack, on ? s->chat : NULL);
  if (on) gtk_widget_show(s->chat_rev);
  gtk_revealer_set_reveal_child(GTK_REVEALER(s->chat_rev), on);
  if (settings_on(s) && !on) gtk_widget_hide(s->chat_rev);
}

static void on_chat_gone(GtkRevealer *r, GParamSpec *p, Shell *s) {
  if (!gtk_revealer_get_child_revealed(r) && !gtk_revealer_get_reveal_child(r)) gtk_widget_hide(GTK_WIDGET(r));
}

static void on_body_size(GtkWidget *w, GdkRectangle *a, Shell *s) {
  if (a->width != s->body_w) { s->body_w = a->width; chat_layout(s); }
}

static OdDoc *chat_doc(gpointer data) { return ((Shell *)data)->doc; }
static void chat_create(const char *ext, gpointer data) { create_doc(data, ext); }
static void chat_settings(gboolean add, gpointer data) {
  Shell *s = data;
  show_settings(s, "ai");
  if (add) od_settings_connect(s->settings);
}
static void chat_open_file(const char *path, gpointer data) { od_shell_open(((Shell *)data)->window, path); }
static void chat_close(gpointer data) { chat_show(data, FALSE); }
static gboolean chat_point(const char *control, gpointer data);
static char *chat_controls(gpointer data);
static char *chat_rows(gpointer data);

static void chat_show(Shell *s, gboolean on) {
  if (on == s->chat_open || (on && !od_ai_on())) return;
  s->chat_open = on;
  if (on && !s->chat) {
    OdChatOps ops = {chat_doc, chat_create, chat_point, chat_controls, chat_rows, chat_settings, chat_close, chat_open_file, s};
    s->chat = od_chat_new(&ops);
    gtk_container_add(GTK_CONTAINER(s->chat_rev), s->chat);
    gtk_widget_show(s->chat);
  }
  chat_layout(s);
  update_chrome(s);
  if (on) {
    if (!s->chat_before_full) od_chat_focus(s->chat);
  }
  else if (s->doc) {
    if (s->doc->ai && s->doc->ai->clear_marks) s->doc->ai->clear_marks(s->doc);
    gtk_widget_child_focus(s->doc->view, GTK_DIR_TAB_FORWARD);
  }
}
static void chat_toggle(Shell *s) {
  if (s->chat_open && s->chat) {
    GtkWidget *f = gtk_window_get_focus(GTK_WINDOW(s->window));
    if (!f || !gtk_widget_is_ancestor(f, s->chat)) { od_chat_focus(s->chat); return; }
  }
  chat_show(s, !s->chat_open);
}
static void on_ai(GtkWidget *b, Shell *s) {
  if (!s->updating) chat_show(s, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)));
}

#define RING_S 8.0

typedef struct { const char *want; GtkWidget *hit, *parent; GString *names; const char *prefix; GtkWidget *prefix_w; } Walk;

static const char *control_name(GtkWidget *w) {
  const char *n = g_object_get_data(G_OBJECT(w), "od-name");
  GtkWidget *i = od_button_get_icon(w);
  if (!n && i) n = od_icon_get_name(i);
  if (!n || !strcmp(n, "chevron-down") || !strcmp(n, "chevron-up") || !strcmp(n, "chevron-right")) return NULL;
  return n;
}

static void walk_buttons(GtkWidget *w, gpointer data);
static void walk_popover(Walk *k, GtkWidget *b, const char *n) {
  GtkWidget *p = g_object_get_data(G_OBJECT(b), "od-popover"), *in = p ? gtk_bin_get_child(GTK_BIN(p)) : NULL;
  if (!in || k->prefix) return;
  k->prefix = n; k->prefix_w = b;
  walk_buttons(in, k);
  k->prefix = NULL; k->prefix_w = NULL;
}

static void walk_buttons(GtkWidget *w, gpointer data) {
  Walk *k = data;
  if (k->hit || !gtk_widget_get_visible(w)) return;
  if (GTK_IS_BUTTON(w)) {
    const char *n = control_name(w);
    if (!n) return;
    if (k->want) {
      const char *gt = strchr(k->want, '>');
      gboolean me = k->prefix ? (gt ? !strncmp(k->want, k->prefix, gt - k->want) && !k->prefix[gt - k->want] && !strcmp(gt + 1, n) : !strcmp(k->want, n))
                              : !gt && !strcmp(k->want, n);
      if (me) { k->hit = w; k->parent = k->prefix_w; return; }
    } else if (k->prefix) g_string_append_printf(k->names, " %s>%s", k->prefix, n);
    else g_string_append_printf(k->names, "%s%s", k->names->len ? " " : "", n);
    walk_popover(k, w, n);
  } else if (GTK_IS_CONTAINER(w)) gtk_container_foreach(GTK_CONTAINER(w), walk_buttons, k);
}

static void walk(Shell *s, Walk *k) {
  walk_buttons(s->toolbar, k);
  if (s->doc && s->doc->editing && s->doc->edit_bar) walk_buttons(s->doc->edit_bar, k);
  if (k->want && !k->hit && !strchr(k->want, '>')) {
    char *was = (char *)k->want;
    k->want = NULL;
    GString *all = g_string_new(NULL);
    GString *keep = k->names;
    k->names = all;
    walk_buttons(s->toolbar, k);
    if (s->doc && s->doc->editing && s->doc->edit_bar) walk_buttons(s->doc->edit_bar, k);
    k->names = keep;
    char **l = g_strsplit(all->str, " ", -1), *full = NULL;
    for (char **i = l; *i && !full; i++) { const char *gt = strchr(*i, '>'); if (gt && !strcmp(gt + 1, was)) full = g_strdup(*i); }
    g_strfreev(l);
    g_string_free(all, TRUE);
    k->want = full ? full : was;
    if (full) { walk_buttons(s->toolbar, k); if (!k->hit && s->doc && s->doc->editing && s->doc->edit_bar) walk_buttons(s->doc->edit_bar, k); g_free(full); }
    k->want = was;
  }
}

static char *chat_controls(gpointer data) {
  Walk k = {NULL, NULL, NULL, g_string_new(NULL), NULL, NULL};
  walk(data, &k);
  return g_string_free(k.names, FALSE);
}

static char *chat_rows(gpointer data) {
  Shell *s = data;
  if (!s->settings) {
    OdSettingsOps ops = {set_close, set_lang, set_apply, s};
    s->settings = od_settings_new(&ops);
    gtk_stack_add_named(GTK_STACK(s->stack), s->settings, "settings");
  }
  return od_settings_rows(s->settings);
}

static gboolean pulse_draw(GtkWidget *w, cairo_t *cr, gpointer data) {
  gint64 *start = g_object_get_data(G_OBJECT(w), "od-pulse");
  if (!start) return FALSE;
  double t = (g_get_monotonic_time() - *start) / 1e6, out = CLAMP((RING_S - t) / .4, 0, 1), in = od_animations_enabled(w) ? od_ease_out_cubic(MIN(1, t / .4)) : 1;
  double bw = gtk_widget_get_allocated_width(w), bh = gtk_widget_get_allocated_height(w), r = MIN(10, bh / 2), g = 1.5;
  GtkWidget *own = w, *up = gtk_widget_get_parent(w);
  int rad = 0, edge = 0;
  GtkStyleContext *sc = gtk_widget_get_style_context(own);
  gtk_style_context_get(sc, gtk_style_context_get_state(sc), GTK_STYLE_PROPERTY_BORDER_RADIUS, &rad, NULL);
  if (up && !gtk_style_context_has_class(gtk_widget_get_style_context(up), "od-set-group")) up = gtk_widget_get_parent(up);
  if (rad <= 0 && up && gtk_style_context_has_class(gtk_widget_get_style_context(up), "od-set-group")) {
    GtkBorder b;
    sc = gtk_widget_get_style_context(up);
    gtk_style_context_get(sc, gtk_style_context_get_state(sc), GTK_STYLE_PROPERTY_BORDER_RADIUS, &rad, NULL);
    gtk_style_context_get_border(sc, gtk_style_context_get_state(sc), &b);
    edge = b.top;
  }
  if (rad > 0) r = CLAMP(rad - edge - g, 2, bh / 2 - g);
  double beat = od_animations_enabled(w) ? .55 + .45 * (.5 + .5 * cos(t * G_PI * 1.6)) : 1;
  cairo_new_sub_path(cr);
  cairo_arc(cr, bw - g - r, g + r, r, -G_PI / 2, 0);
  cairo_arc(cr, bw - g - r, bh - g - r, r, 0, G_PI / 2);
  cairo_arc(cr, g + r, bh - g - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, g + r, g + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
  cairo_set_source_rgba(cr, .36, .62, 1, .10 * in * out * beat);
  cairo_fill_preserve(cr);
  cairo_set_source_rgba(cr, .36, .62, 1, in * out * beat);
  cairo_set_line_width(cr, 2.5);
  cairo_stroke(cr);
  return FALSE;
}
static gboolean pulse_tick(GtkWidget *w, GdkFrameClock *c, gpointer data) {
  gint64 *start = g_object_get_data(G_OBJECT(w), "od-pulse");
  gtk_widget_queue_draw(w);
  if (start && g_get_monotonic_time() - *start < RING_S * 1e6) return G_SOURCE_CONTINUE;
  g_object_set_data(G_OBJECT(w), "od-pulse", NULL);
  g_object_set_data(G_OBJECT(w), "od-pulse-tick", NULL);
  return G_SOURCE_REMOVE;
}
static void pulse(GtkWidget *w) {
  gint64 *start = g_new(gint64, 1);
  *start = g_get_monotonic_time();
  g_object_set_data_full(G_OBJECT(w), "od-pulse", start, g_free);
  if (!g_object_get_data(G_OBJECT(w), "od-pulse-hooked")) { g_signal_connect_after(w, "draw", G_CALLBACK(pulse_draw), NULL); g_object_set_data(G_OBJECT(w), "od-pulse-hooked", GINT_TO_POINTER(1)); }
  if (!g_object_get_data(G_OBJECT(w), "od-pulse-tick")) g_object_set_data(G_OBJECT(w), "od-pulse-tick", GUINT_TO_POINTER(gtk_widget_add_tick_callback(w, pulse_tick, NULL, NULL)));
  gtk_widget_queue_draw(w);
}

static void ring_next_drop(Shell *s) {
  if (s->ring_pop && s->ring_pop_id) g_signal_handler_disconnect(s->ring_pop, s->ring_pop_id);
  if (s->ring_pop) g_object_remove_weak_pointer(G_OBJECT(s->ring_pop), (gpointer *)&s->ring_pop);
  if (s->ring_next) g_object_remove_weak_pointer(G_OBJECT(s->ring_next), (gpointer *)&s->ring_next);
  s->ring_pop = s->ring_next = NULL;
  s->ring_pop_id = 0;
}

static void ring_stop(Shell *s) {
  if (s->ring_at) g_object_remove_weak_pointer(G_OBJECT(s->ring_at), (gpointer *)&s->ring_at);
  s->ring_at = NULL;
  if (s->ring) gtk_widget_destroy(s->ring);
  s->ring = NULL;
}

static gboolean ring_draw(GtkWidget *w, cairo_t *cr, Shell *s) {
  int x, y;
  if (!s->ring_at || !gtk_widget_get_mapped(s->ring_at) || !gtk_widget_translate_coordinates(s->ring_at, w, 0, 0, &x, &y)) return FALSE;
  double t = (g_get_monotonic_time() - s->ring_start) / 1e6, in = od_ease_out_cubic(t / .5), out = CLAMP((RING_S - t) / .35, 0, 1);
  double bw = gtk_widget_get_allocated_width(s->ring_at), bh = gtk_widget_get_allocated_height(s->ring_at);
  gboolean calm = !od_animations_enabled(w);
  for (int k = calm ? 0 : 1; k >= 0; k--) {
    double f = k ? fmod(t, 1.3) / 1.3 : 0, g = 2 + (calm ? 0 : 26 * (1 - in)) + f * 16, a = (k ? (1 - f) * .55 : 1) * out * (calm ? 1 : in);
    double rx = x - g, ry = y - g, rw = bw + 2 * g, rh = bh + 2 * g, r = MIN(8 + g, MIN(rw, rh) / 2);
    cairo_new_sub_path(cr);
    cairo_arc(cr, rx + rw - r, ry + r, r, -G_PI / 2, 0);
    cairo_arc(cr, rx + rw - r, ry + rh - r, r, 0, G_PI / 2);
    cairo_arc(cr, rx + r, ry + rh - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, rx + r, ry + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, .36, .62, 1, a);
    cairo_set_line_width(cr, k ? 1.5 : 2.5);
    cairo_stroke(cr);
  }
  return FALSE;
}

static gboolean ring_tick(GtkWidget *w, GdkFrameClock *c, gpointer data) {
  Shell *s = data;
  if (g_get_monotonic_time() - s->ring_start > RING_S * 1e6 || !s->ring_at) {
    g_idle_add_once((GSourceOnceFunc)gtk_widget_destroy, w);
    if (s->ring == w) { s->ring = NULL; ring_stop(s); ring_next_drop(s); }
    return G_SOURCE_REMOVE;
  }
  gtk_widget_queue_draw(w);
  return G_SOURCE_CONTINUE;
}

static void ring_on(Shell *s, GtkWidget *hit) {
  ring_stop(s);
  GtkWidget *inner = s->doc ? s->doc->edit_bar : NULL;
  int x;
  if (inner && gtk_widget_is_ancestor(hit, inner) && gtk_widget_translate_coordinates(hit, s->edit_slot, 0, 0, &x, NULL)) {
    GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(s->edit_scroll));
    gtk_adjustment_clamp_page(h, x - 30, x + gtk_widget_get_allocated_width(hit) + 30);
  }
  s->ring_at = hit;
  g_object_add_weak_pointer(G_OBJECT(hit), (gpointer *)&s->ring_at);
  s->ring_start = g_get_monotonic_time();
  s->ring = gtk_drawing_area_new();
  gtk_widget_set_has_window(s->ring, FALSE);
  g_signal_connect(s->ring, "draw", G_CALLBACK(ring_draw), s);
  gtk_overlay_add_overlay(GTK_OVERLAY(s->overlay), s->ring);
  gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(s->overlay), s->ring, TRUE);
  gtk_widget_add_tick_callback(s->ring, ring_tick, s, NULL);
  gtk_widget_show(s->ring);
}

static void ring_pop_map(GtkWidget *p, Shell *s) {
  GtkWidget *next = s->ring_next;
  ring_next_drop(s);
  ring_stop(s);
  if (next && gtk_widget_get_mapped(next)) pulse(next);
}

static gboolean settings_point(Shell *s, const char *control) {
  char **p = g_strsplit(control, ":", 3);
  gboolean ok = FALSE;
  if (p[0] && p[1] && !strcmp(p[0], "settings")) {
    if (!s->settings) g_free(chat_rows(s));
    GtkWidget *row = od_settings_row(s->settings, p[1], p[2]);
    if (row) {
      ok = TRUE;
      if (!p[2] || !*p[2]) { s->chat_guide = s->chat_open; if (!settings_on(s)) show_settings(s, NULL); pulse(row); }
      else {
        s->chat_guide = s->chat_open;
        show_settings(s, p[1]);
        GtkWidget *sw = gtk_widget_get_ancestor(row, GTK_TYPE_SCROLLED_WINDOW);
        int y;
        if (sw && gtk_widget_translate_coordinates(row, gtk_bin_get_child(GTK_BIN(sw)), 0, 0, NULL, &y)) {
          GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw));
          gtk_adjustment_clamp_page(v, MAX(0, y - 60), y + gtk_widget_get_allocated_height(row) + 60);
        }
        pulse(row);
      }
    }
  }
  g_strfreev(p);
  return ok;
}

static gboolean chat_point(const char *control, gpointer data) {
  Shell *s = data;
  if (!control || !*control || s->fullscreen) return FALSE;
  if (g_str_has_prefix(control, "settings:")) return settings_point(s, control);
  if (settings_on(s)) return FALSE;
  Walk k = {control, NULL, NULL, NULL, NULL, NULL};
  walk(s, &k);
  if (!k.hit) return FALSE;
  ring_next_drop(s);
  if (!k.parent) { ring_on(s, k.hit); return TRUE; }
  GtkWidget *pop = g_object_get_data(G_OBJECT(k.parent), "od-popover");
  if (pop && gtk_widget_get_mapped(pop)) { ring_stop(s); pulse(k.hit); return TRUE; }
  ring_on(s, k.parent);
  if (pop) {
    s->ring_pop = pop; s->ring_next = k.hit;
    g_object_add_weak_pointer(G_OBJECT(pop), (gpointer *)&s->ring_pop);
    g_object_add_weak_pointer(G_OBJECT(k.hit), (gpointer *)&s->ring_next);
    s->ring_pop_id = g_signal_connect_after(pop, "map", G_CALLBACK(ring_pop_map), s);
  }
  return TRUE;
}

typedef struct { cairo_surface_t *shot; gint64 t0; gboolean soft; } Veil;
#define VEIL_HOLD .10
#define VEIL_FADE .24
static void veil_free(gpointer p) { Veil *v = p; cairo_surface_destroy(v->shot); g_free(v); }
static gboolean veil_draw(GtkWidget *w, cairo_t *cr, Veil *v) {
  double a = 1;
  if (v->t0 && v->soft) {
    double t = CLAMP(((g_get_monotonic_time() - v->t0) / 1e6 - VEIL_HOLD) / VEIL_FADE, 0, 1);
    a = 1 - t * t * (3 - 2 * t);
  }
  cairo_set_source_surface(cr, v->shot, 0, 0);
  cairo_paint_with_alpha(cr, a);
  return FALSE;
}
static gboolean veil_step(GtkWidget *w, GdkFrameClock *fc, gpointer d) {
  Veil *v = d;
  if (!v->t0) v->t0 = g_get_monotonic_time();
  if ((g_get_monotonic_time() - v->t0) / 1e6 >= VEIL_HOLD + (v->soft ? VEIL_FADE : 0)) { gtk_widget_destroy(w); return G_SOURCE_REMOVE; }
  gtk_widget_queue_draw(w);
  return G_SOURCE_CONTINUE;
}
static cairo_surface_t *veil_shot(GtkWidget *w) {
  int k = gtk_widget_get_scale_factor(w), W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
  if (W < 2 || H < 2 || !gtk_widget_get_mapped(w)) return NULL;
  cairo_surface_t *shot = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W * k, H * k);
  cairo_surface_set_device_scale(shot, k, k);
  cairo_t *cr = cairo_create(shot);
  gtk_widget_draw(w, cr);
  cairo_destroy(cr);
  return shot;
}
static void veil_over(GtkWidget *overlay, cairo_surface_t *shot) {
  if (!shot) return;
  Veil *v = g_new0(Veil, 1);
  v->shot = shot;
  v->soft = od_animations_enabled(overlay);
  GtkWidget *d = gtk_drawing_area_new();
  g_object_set_data_full(G_OBJECT(d), "od-veil", v, veil_free);
  g_signal_connect(d, "draw", G_CALLBACK(veil_draw), v);
  gtk_overlay_add_overlay(GTK_OVERLAY(overlay), d);
  gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), d, TRUE);
  gtk_widget_show(d);
  gtk_widget_add_tick_callback(d, veil_step, v, NULL);
}

static gboolean rebuild_all(gboolean lang_too, OdLang lang);
static gboolean set_language(Shell *self, OdLang lang) { return rebuild_all(TRUE, lang); }
static gboolean rebuild_all(gboolean lang_too, OdLang lang) {
  GList *wins = gtk_application_get_windows(GTK_APPLICATION(g_application_get_default()));
  GPtrArray *shells = g_ptr_array_new();
  for (GList *l = wins; l; l = l->next) {
    Shell *s = g_object_get_data(G_OBJECT(l->data), "od-shell");
    if (s) g_ptr_array_add(shells, s);
  }
  gboolean ok = TRUE;
  for (guint i = 0; i < shells->len && ok; i++) ok = confirm_discard(shells->pdata[i]);
  if (ok && lang_too) od_lang_set(lang);
  if (ok && !lang_too) od_mode_reload();
  for (guint i = 0; i < shells->len && ok; i++) {
    Shell *s = shells->pdata[i];
    char *path = g_strdup(s->doc ? s->doc->path : s->pending ? s->pending : s->failed);
    gboolean untitled = s->doc ? s->untitled : s->pending_untitled;
    s->reedit = s->doc && s->doc->editing && !untitled;
    if (s->fullscreen) set_fullscreen(s, FALSE);
    char *section = settings_on(s) ? g_strdup(od_settings_section(s->settings)) : NULL;
    double sy = section ? od_settings_get_scroll(s->settings) : 0;
    gboolean chat = s->chat_open;
    close_doc(s);
    drop_source(&s->open_id);
    g_clear_pointer(&s->pending, g_free);
    s->chat_open = FALSE;
    cairo_surface_t *shot = veil_shot(s->overlay);
    gtk_widget_destroy(s->overlay);
    s->settings = s->chat = s->ring = NULL;
    build_ui(s);
    guint ms = gtk_stack_get_transition_duration(GTK_STACK(s->stack));
    gtk_stack_set_transition_duration(GTK_STACK(s->stack), 0);
    if (chat) chat_show(s, TRUE);
    if (path) { od_shell_open(s->window, path); s->pending_untitled = untitled; }
    if (section) { show_settings(s, section); s->keep_settings = path != NULL; od_settings_set_scroll(s->settings, sy); }
    gtk_stack_set_transition_duration(GTK_STACK(s->stack), ms);
    veil_over(s->overlay, shot);
    g_free(section);
    g_free(path);
  }
  g_ptr_array_unref(shells);
  return ok;
}

static void on_settings(GtkWidget *b, Shell *s) { show_settings(s, NULL); }
static void on_home(GtkWidget *b, Shell *s) { go_home(s); }
static void on_keys(GtkWidget *b, Shell *s) { show_settings(s, "keys"); }
static void on_about(GtkWidget *b, Shell *s) { show_settings(s, "about"); }

static gboolean on_drag_motion(GtkWidget *w, GdkDragContext *c, int x, int y, guint t, Shell *s) {
  gtk_widget_show(s->drop_hint);
  return FALSE;
}
static void on_drag_leave(GtkWidget *w, GdkDragContext *c, guint t, Shell *s) {
  gtk_widget_hide(s->drop_hint);
}

static gboolean on_edit_scroll(GtkWidget *w, GdkEventScroll *e, Shell *s) {
  GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(w));
  double d = 0;
  if (e->direction == GDK_SCROLL_UP || e->direction == GDK_SCROLL_LEFT) d = -60;
  else if (e->direction == GDK_SCROLL_DOWN || e->direction == GDK_SCROLL_RIGHT) d = 60;
  else if (e->direction == GDK_SCROLL_SMOOTH) d = (e->delta_y + e->delta_x) * 40;
  gtk_adjustment_set_value(h, gtk_adjustment_get_value(h) + d);
  return TRUE;
}

static void compact_labels(GtkWidget *w, gpointer compact) {
  if (GTK_IS_BUTTON(w) && gtk_style_context_has_class(gtk_widget_get_style_context(w), "od-labeled")) {
    GtkWidget *box = gtk_bin_get_child(GTK_BIN(w));
    if (GTK_IS_BOX(box)) {
      GList *kids = gtk_container_get_children(GTK_CONTAINER(box));
      gboolean has_icon = g_list_length(kids) > 1;
      for (GList *l = kids; l; l = l->next)
        if (GTK_IS_LABEL(l->data) && has_icon) gtk_widget_set_visible(l->data, !GPOINTER_TO_INT(compact));
      g_list_free(kids);
    }
  } else if (GTK_IS_CONTAINER(w)) gtk_container_foreach(GTK_CONTAINER(w), compact_labels, compact);
}

static gboolean responsive_idle(gpointer data) {
  Shell *s = data;
  s->resp_id = 0;
  int w = s->last_width;
  int level;
  for (level = 0; level < 3; level++) {
    s->narrow = level;
    update_chrome(s);
    int min, nat;
    gtk_widget_get_preferred_width(s->toolbar, &min, &nat);
    if (min + 170 <= w) break;
  }
  gtk_entry_set_width_chars(GTK_ENTRY(s->search_entry), w < 760 ? 12 : 32);
  gtk_entry_set_width_chars(GTK_ENTRY(s->replace_entry), w < 760 ? 12 : 32);
  if (s->doc && s->doc->edit_bar) {
    int min, nat;
    compact_labels(s->doc->edit_bar, GINT_TO_POINTER(FALSE));
    gtk_widget_get_preferred_width(s->doc->edit_bar, &min, &nat);
    gboolean compact = nat + 24 > w;
    compact_labels(s->doc->edit_bar, GINT_TO_POINTER(compact));
  }
  return G_SOURCE_REMOVE;
}

static void on_bar_overflow(GtkAdjustment *h, Shell *s) {
  if (gtk_adjustment_get_upper(h) > gtk_adjustment_get_page_size(h) + 1 && !s->resp_id)
    s->resp_id = g_idle_add(responsive_idle, s);
}

static void on_window_size(GtkWidget *w, GdkRectangle *a, Shell *s) {
  if (a->width == s->last_width) return;
  s->last_width = a->width;
  if (!s->resp_id) s->resp_id = g_idle_add(responsive_idle, s);
}

static GtkWidget *pill_button(const char *icon, GCallback cb, Shell *s) {
  GtkWidget *b = od_button_new(icon, 18);
  g_signal_connect(b, "clicked", cb, s);
  return b;
}

static void zoom_menu(GtkWidget *b, Shell *s) {
  GtkWidget *p = od_popover_new(b);
  od_popover_add_row(p, od_menu_row_new("arrow-autofit-width", _("По размеру окна"), "Ctrl+9"), G_CALLBACK(on_zoom_fit), s);
  od_popover_add_row(p, od_menu_row_new(NULL, _("Реальный размер"), "Ctrl+0"), G_CALLBACK(on_zoom_reset), s);
  gtk_popover_popup(GTK_POPOVER(p));
}

static void build_ui(Shell *s) {
  GtkWidget *w = s->window;
  s->overlay = gtk_overlay_new();
  g_object_set_data(G_OBJECT(w), "od-overlay", s->overlay);
  gtk_container_add(GTK_CONTAINER(w), s->overlay);
  GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_container_add(GTK_CONTAINER(s->overlay), root);

  s->toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->toolbar), "od-toolbar");
  GtkBox *tb = GTK_BOX(s->toolbar);
  s->btn_home = od_button_new(NULL, 0);
  gtk_container_add(GTK_CONTAINER(s->btn_home), od_logo_new(30));
  g_signal_connect(s->btn_home, "clicked", G_CALLBACK(on_home), s);
  gtk_box_pack_start(tb, s->btn_home, FALSE, FALSE, 0);
  s->btn_open = od_button_new("folder-open", OD_ICON_TOOLBAR);
  s->btn_prev = od_button_new("arrow-left", OD_ICON_TOOLBAR);
  s->btn_next = od_button_new("arrow-right", OD_ICON_TOOLBAR);
  g_signal_connect(s->btn_open, "clicked", G_CALLBACK(on_open), s);
  g_signal_connect(s->btn_prev, "clicked", G_CALLBACK(on_prev), s);
  g_signal_connect(s->btn_next, "clicked", G_CALLBACK(on_next), s);
  gtk_box_pack_start(tb, s->btn_open, FALSE, FALSE, 0);
  gtk_box_pack_start(tb, s->btn_prev, FALSE, FALSE, 0);
  gtk_box_pack_start(tb, s->btn_next, FALSE, FALSE, 0);

  s->pill = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->pill), "od-pill");
  gtk_widget_set_margin_start(s->pill, 8);
  gtk_widget_set_margin_end(s->pill, 8);
  gtk_widget_set_valign(s->pill, GTK_ALIGN_CENTER);
  s->pill_icon = gtk_image_new();
  od_file_image_edge(s->pill_icon);
  s->pill_dir = gtk_label_new("");
  s->pill_name = gtk_label_new("");
  s->pill_mod = gtk_label_new("•");
  gtk_label_set_ellipsize(GTK_LABEL(s->pill_dir), PANGO_ELLIPSIZE_START);
  gtk_label_set_ellipsize(GTK_LABEL(s->pill_name), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_xalign(GTK_LABEL(s->pill_name), 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->pill_dir), "od-dirname");
  gtk_style_context_add_class(gtk_widget_get_style_context(s->pill_name), "od-filename");
  gtk_style_context_add_class(gtk_widget_get_style_context(s->pill_mod), "od-modified");
  gtk_box_pack_start(GTK_BOX(s->pill), s->pill_icon, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(s->pill), s->pill_dir, FALSE, TRUE, 0);
  s->pill_lock = od_icon_new("lock", 17);
  gtk_widget_set_no_show_all(s->pill_lock, TRUE);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->pill_lock), "od-lock");
  gtk_box_pack_start(GTK_BOX(s->pill), s->pill_lock, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(s->pill), s->pill_name, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(s->pill), s->pill_mod, FALSE, FALSE, 0);
  s->pill_folder = pill_button("folder", G_CALLBACK(on_show_folder), s);
  gtk_box_pack_end(GTK_BOX(s->pill), s->pill_folder, FALSE, FALSE, 0);
  gtk_box_pack_start(tb, s->pill, TRUE, TRUE, 0);

  s->spring = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_pack_start(tb, s->spring, TRUE, TRUE, 0);
  s->page_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->page_box), "od-pagepill");
  gtk_widget_set_valign(s->page_box, GTK_ALIGN_CENTER);
  s->page_entry = gtk_entry_new();
  gtk_entry_set_alignment(GTK_ENTRY(s->page_entry), 1);
  gtk_entry_set_width_chars(GTK_ENTRY(s->page_entry), 2);
  gtk_widget_set_valign(s->page_entry, GTK_ALIGN_CENTER);
  g_signal_connect(s->page_entry, "activate", G_CALLBACK(on_page_entry), s);
  s->page_total = gtk_label_new("/ 0");
  gtk_widget_set_margin_end(s->page_total, 4);
  gtk_box_pack_start(GTK_BOX(s->page_box), pill_button("chevron-up", G_CALLBACK(on_page_prev), s), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(s->page_box), s->page_entry, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(s->page_box), s->page_total, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(s->page_box), pill_button("chevron-down", G_CALLBACK(on_page_next), s), FALSE, FALSE, 0);
  gtk_widget_set_margin_end(s->page_box, 6);
  gtk_box_pack_start(tb, s->page_box, FALSE, FALSE, 0);

  s->zoom_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *zo = od_button_new("zoom-out", OD_ICON_TOOLBAR), *zi = od_button_new("zoom-in", OD_ICON_TOOLBAR);
  GtkWidget *zl = gtk_button_new();
  gtk_button_set_relief(GTK_BUTTON(zl), GTK_RELIEF_NONE);
  gtk_widget_set_can_focus(zl, FALSE);
  gtk_style_context_add_class(gtk_widget_get_style_context(zl), "od-btn");
  gtk_widget_set_valign(zl, GTK_ALIGN_CENTER);
  s->zoom_label = gtk_label_new("100%");
  gtk_style_context_add_class(gtk_widget_get_style_context(s->zoom_label), "od-zoomlabel");
  gtk_container_add(GTK_CONTAINER(zl), s->zoom_label);
  g_signal_connect(zo, "clicked", G_CALLBACK(on_zoom_out), s);
  g_signal_connect(zi, "clicked", G_CALLBACK(on_zoom_in), s);
  g_signal_connect(zl, "clicked", G_CALLBACK(zoom_menu), s);
  gtk_box_pack_start(GTK_BOX(s->zoom_box), zo, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(s->zoom_box), zl, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(s->zoom_box), zi, FALSE, FALSE, 0);
  gtk_box_pack_start(tb, s->zoom_box, FALSE, FALSE, 0);

  s->btn_sidebar = od_toggle_new("layout-sidebar", OD_ICON_TOOLBAR);
  g_signal_connect(s->btn_sidebar, "toggled", G_CALLBACK(on_sidebar), s);
  s->btn_search = od_button_new("search", OD_ICON_TOOLBAR);
  g_signal_connect(s->btn_search, "clicked", G_CALLBACK(on_search), s);
  s->btn_edit = od_toggle_new("pencil", OD_ICON_TOOLBAR);
  g_signal_connect(s->btn_edit, "toggled", G_CALLBACK(on_edit), s);
  s->btn_full = od_button_new("maximize", OD_ICON_TOOLBAR);
  g_signal_connect(s->btn_full, "clicked", G_CALLBACK(on_full), s);
  s->btn_ai = od_toggle_new(NULL, 0);
  s->ai_face = od_figure_new(OD_FIG_FACE);
  od_figure_small(s->ai_face);
  od_figure_follow(s->ai_face, s->btn_ai);
  gtk_container_add(GTK_CONTAINER(s->btn_ai), s->ai_face);
  g_signal_connect(s->btn_ai, "toggled", G_CALLBACK(on_ai), s);
  s->btn_menu = od_menu_button_new("dots-vertical", NULL, &s->menu_popover);
  od_popover_add_row(s->menu_popover, od_menu_row_new("folder-open", _("Открыть…"), "Ctrl+O"), G_CALLBACK(on_open), s);
  od_popover_add_row(s->menu_popover, od_menu_row_new("device-floppy", _("Сохранить как…"), "Ctrl+Shift+S"), G_CALLBACK(on_save_as), s);
  s->row_password = od_menu_row_new("lock", _("Пароль…"), NULL);
  od_popover_add_row(s->menu_popover, s->row_password, G_CALLBACK(on_password), s);
  s->row_print = od_menu_row_new("printer", _("Печать…"), "Ctrl+P");
  od_popover_add_row(s->menu_popover, s->row_print, G_CALLBACK(on_print), s);
  s->row_pdf = od_menu_row_new("file-type-pdf", _("Сохранить как PDF…"), NULL);
  od_popover_add_row(s->menu_popover, s->row_pdf, G_CALLBACK(on_pdf), s);
  od_popover_add_separator(s->menu_popover);
  od_popover_add_row(s->menu_popover, od_menu_row_new("folder", _("Показать в папке"), NULL), G_CALLBACK(on_show_folder), s);
  od_popover_add_row(s->menu_popover, od_menu_row_new("external-link", _("Открыть в другой программе"), NULL), G_CALLBACK(on_open_with), s);
  od_popover_add_separator(s->menu_popover);
  od_popover_add_row(s->menu_popover, od_menu_row_new("maximize", _("Полный экран"), "F11"), G_CALLBACK(on_full), s);
  od_popover_add_row(s->menu_popover, od_menu_row_new("settings", _("Настройки"), "Ctrl+,"), G_CALLBACK(on_settings), s);
  od_popover_add_row(s->menu_popover, od_menu_row_new("keyboard", _("Горячие клавиши"), "F1"), G_CALLBACK(on_keys), s);
  od_popover_add_row(s->menu_popover, od_menu_row_new("info-circle", _("О программе"), NULL), G_CALLBACK(on_about), s);
  s->btn_save = od_primary_button_new(_("Сохранить"));
  gtk_widget_set_margin_start(s->btn_save, 6);
  gtk_widget_set_margin_end(s->btn_save, 4);
  g_signal_connect(s->btn_save, "clicked", G_CALLBACK(on_save), s);
  gtk_box_pack_start(tb, s->btn_sidebar, FALSE, FALSE, 0);
  gtk_box_pack_start(tb, s->btn_search, FALSE, FALSE, 0);
  gtk_box_pack_start(tb, s->btn_edit, FALSE, FALSE, 0);
  gtk_box_pack_start(tb, s->btn_save, FALSE, FALSE, 0);
  gtk_box_pack_start(tb, s->btn_full, FALSE, FALSE, 0);
  gtk_box_pack_start(tb, s->btn_ai, FALSE, FALSE, 0);
  if (!od_ai_on()) gtk_widget_set_no_show_all(s->btn_ai, TRUE);
  g_object_set_data(G_OBJECT(s->btn_home), "od-name", "home");
  g_object_set_data(G_OBJECT(s->btn_save), "od-name", "device-floppy");
  g_object_set_data(G_OBJECT(zl), "od-name", "zoom-level");
  gtk_box_pack_start(tb, s->btn_menu, FALSE, FALSE, 0);
  s->toolbar_scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(s->toolbar_scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(s->toolbar_scroll), TRUE);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->toolbar_scroll), "od-editscroll");
  gtk_container_add(GTK_CONTAINER(s->toolbar_scroll), s->toolbar);
  gtk_box_pack_start(GTK_BOX(root), s->toolbar_scroll, FALSE, FALSE, 0);

  s->edit_revealer = gtk_revealer_new();
  gtk_revealer_set_transition_type(GTK_REVEALER(s->edit_revealer), GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
  gtk_revealer_set_transition_duration(GTK_REVEALER(s->edit_revealer), 180);
  s->edit_slot = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->edit_slot), "od-editbar");
  s->edit_scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(s->edit_scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(s->edit_scroll), TRUE);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->edit_scroll), "od-editscroll");
  gtk_container_add(GTK_CONTAINER(s->edit_scroll), s->edit_slot);
  gtk_widget_add_events(s->edit_scroll, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
  g_signal_connect(s->edit_scroll, "scroll-event", G_CALLBACK(on_edit_scroll), s);
  gtk_container_add(GTK_CONTAINER(s->edit_revealer), s->edit_scroll);
  g_signal_connect(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(s->edit_scroll)), "changed", G_CALLBACK(on_bar_overflow), s);
  gtk_box_pack_start(GTK_BOX(root), s->edit_revealer, FALSE, FALSE, 0);

  s->search_revealer = gtk_revealer_new();
  gtk_revealer_set_transition_type(GTK_REVEALER(s->search_revealer), GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
  gtk_revealer_set_transition_duration(GTK_REVEALER(s->search_revealer), 160);
  GtkWidget *sb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_style_context_add_class(gtk_widget_get_style_context(sb), "od-searchbar");
  s->search_entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(s->search_entry), _("Найти в документе"));
  gtk_entry_set_width_chars(GTK_ENTRY(s->search_entry), 32);
  s->search_count = gtk_label_new("");
  gtk_style_context_add_class(gtk_widget_get_style_context(s->search_count), "od-count");
  g_signal_connect(s->search_entry, "changed", G_CALLBACK(on_search_changed), s);
  g_signal_connect(s->search_entry, "activate", G_CALLBACK(on_search_activate), s);
  GtkWidget *sp = od_button_new("chevron-up", OD_ICON_EDIT), *sn = od_button_new("chevron-down", OD_ICON_EDIT),
            *sx = od_button_new("x", OD_ICON_EDIT);
  g_signal_connect(sp, "clicked", G_CALLBACK(on_search_prev), s);
  g_signal_connect(sn, "clicked", G_CALLBACK(on_search_next), s);
  g_signal_connect(sx, "clicked", G_CALLBACK(on_search_close), s);
  GtkWidget *sicon = od_icon_new("search", 18);
  gtk_widget_set_margin_end(sicon, 4);
  gtk_box_pack_start(GTK_BOX(sb), sicon, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(sb), s->search_entry, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(sb), sp, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(sb), sn, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(sb), s->search_count, FALSE, FALSE, 6);
  gtk_box_pack_end(GTK_BOX(sb), sx, FALSE, FALSE, 0);
  s->btn_case = od_toggle_new("letter-case", OD_ICON_EDIT);
  s->btn_word = od_toggle_new("abc", OD_ICON_EDIT);
  s->btn_replace = od_button_new("replace", OD_ICON_EDIT);
  gtk_widget_set_no_show_all(s->btn_replace, TRUE);
  gtk_widget_show_all(gtk_bin_get_child(GTK_BIN(s->btn_replace)));
  g_signal_connect(s->btn_case, "toggled", G_CALLBACK(on_search_changed), s);
  g_signal_connect(s->btn_word, "toggled", G_CALLBACK(on_search_changed), s);
  g_signal_connect(s->btn_replace, "clicked", G_CALLBACK(on_replace_toggle), s);
  GtkWidget *put[] = {s->btn_case, s->btn_word, s->btn_replace};
  for (int i = 0; i < 3; i++) { gtk_box_pack_start(GTK_BOX(sb), put[i], FALSE, FALSE, 0); gtk_box_reorder_child(GTK_BOX(sb), put[i], 4 + i); }
  GtkWidget *bars = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *rb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4), *ricon = od_icon_new("replace", 18);
  od_css(rb, "od-searchbar");
  s->replace_rev = gtk_revealer_new();
  gtk_revealer_set_transition_duration(GTK_REVEALER(s->replace_rev), 160);
  s->replace_entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(s->replace_entry), _("Заменить на"));
  gtk_entry_set_width_chars(GTK_ENTRY(s->replace_entry), 32);
  g_signal_connect(s->replace_entry, "activate", G_CALLBACK(on_replace_one), s);
  GtkWidget *one = od_button_new_with_label(NULL, _("Заменить")), *every = od_button_new_with_label(NULL, _("Заменить всё"));
  od_css(one, "od-soft"); od_css(every, "od-soft");
  g_signal_connect(one, "clicked", G_CALLBACK(on_replace_one), s);
  g_signal_connect(every, "clicked", G_CALLBACK(on_replace_all), s);
  gtk_widget_set_margin_end(ricon, 4);
  gtk_widget_set_margin_start(one, 4);
  gtk_box_pack_start(GTK_BOX(rb), ricon, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(rb), s->replace_entry, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(rb), one, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(rb), every, FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(s->replace_rev), rb);
  gtk_box_pack_start(GTK_BOX(bars), sb, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(bars), s->replace_rev, FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(s->search_revealer), bars);
  gtk_box_pack_start(GTK_BOX(root), s->search_revealer, FALSE, FALSE, 0);

  s->stack = gtk_stack_new();
  gtk_stack_set_transition_type(GTK_STACK(s->stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_stack_set_transition_duration(GTK_STACK(s->stack), 160);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->stack), "od-content");
  OdHomeOps hops = {home_open, home_create, home_choose, home_rescue, home_known, s};
  s->home = od_home_new(&hops);
  gtk_stack_add_named(GTK_STACK(s->stack), s->home, "welcome");

  GtkWidget *loading = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
  gtk_widget_set_halign(loading, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(loading, GTK_ALIGN_CENTER);
  GtkWidget *spin = od_figure_new(OD_FIG_LOAD);
  s->loading_label = gtk_label_new("");
  gtk_style_context_add_class(gtk_widget_get_style_context(s->loading_label), "od-welcome-sub");
  gtk_box_pack_start(GTK_BOX(loading), spin, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(loading), s->loading_label, FALSE, FALSE, 0);
  gtk_stack_add_named(GTK_STACK(s->stack), loading, "loading");

  GtkWidget *err = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_halign(err, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(err, GTK_ALIGN_CENTER);
  GtkWidget *eicon = od_figure_new(OD_FIG_SAD);
  s->error_title = gtk_label_new("");
  s->error_body = gtk_label_new("");
  gtk_label_set_line_wrap(GTK_LABEL(s->error_body), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(s->error_body), 60);
  gtk_label_set_justify(GTK_LABEL(s->error_body), GTK_JUSTIFY_CENTER);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->error_title), "od-error-title");
  gtk_style_context_add_class(gtk_widget_get_style_context(s->error_body), "od-error-body");
  GtkWidget *eb = od_primary_button_new(_("Открыть другой файл"));
  gtk_widget_set_halign(eb, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_top(eb, 10);
  g_signal_connect(eb, "clicked", G_CALLBACK(on_open), s);
  gtk_box_pack_start(GTK_BOX(err), eicon, FALSE, FALSE, 6);
  gtk_box_pack_start(GTK_BOX(err), s->error_title, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(err), s->error_body, FALSE, FALSE, 0);
  s->error_retry = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *er = od_primary_button_new(_("Ввести пароль")), *eo = gtk_button_new_with_label(_("Открыть другой файл"));
  gtk_style_context_add_class(gtk_widget_get_style_context(eo), "od-secondary");
  gtk_widget_set_can_focus(eo, FALSE);
  gtk_widget_set_halign(s->error_retry, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_top(s->error_retry, 10);
  g_signal_connect(er, "clicked", G_CALLBACK(on_retry), s);
  g_signal_connect(eo, "clicked", G_CALLBACK(on_open), s);
  gtk_box_pack_start(GTK_BOX(s->error_retry), er, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(s->error_retry), eo, FALSE, FALSE, 0);
  s->error_other = eb;
  gtk_box_pack_start(GTK_BOX(err), s->error_retry, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(err), eb, FALSE, FALSE, 0);
  gtk_stack_add_named(GTK_STACK(s->stack), err, "error");

  s->doc_slot = gtk_event_box_new();
  gtk_stack_add_named(GTK_STACK(s->stack), s->doc_slot, "doc");
  s->body = gtk_overlay_new();
  gtk_style_context_add_class(gtk_widget_get_style_context(s->body), "od-content");
  gtk_container_add(GTK_CONTAINER(s->body), s->stack);
  s->chat_rev = gtk_revealer_new();
  gtk_revealer_set_transition_type(GTK_REVEALER(s->chat_rev), GTK_REVEALER_TRANSITION_TYPE_SLIDE_LEFT);
  gtk_revealer_set_transition_duration(GTK_REVEALER(s->chat_rev), 240);
  gtk_widget_set_halign(s->chat_rev, GTK_ALIGN_END);
  gtk_widget_set_margin_top(s->chat_rev, CHAT_GAP);
  gtk_widget_set_margin_bottom(s->chat_rev, CHAT_GAP);
  gtk_widget_set_margin_end(s->chat_rev, CHAT_GAP);
  gtk_widget_set_no_show_all(s->chat_rev, TRUE);
  g_signal_connect(s->chat_rev, "notify::child-revealed", G_CALLBACK(on_chat_gone), s);
  g_signal_connect(s->body, "size-allocate", G_CALLBACK(on_body_size), s);
  gtk_overlay_add_overlay(GTK_OVERLAY(s->body), s->chat_rev);
  gtk_box_pack_start(GTK_BOX(root), s->body, TRUE, TRUE, 0);

  s->statusbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->statusbar), "od-statusbar");
  s->status_left = gtk_label_new("");
  s->status_right = gtk_label_new("");
  gtk_label_set_ellipsize(GTK_LABEL(s->status_left), PANGO_ELLIPSIZE_END);
  gtk_label_set_xalign(GTK_LABEL(s->status_left), 0);
  gtk_box_pack_start(GTK_BOX(s->statusbar), s->status_left, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(s->statusbar), s->status_right, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(root), s->statusbar, FALSE, FALSE, 0);

  GtkWidget *dh = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4), *dhl = gtk_label_new(_("Отпустите, чтобы открыть"));
  gtk_style_context_add_class(gtk_widget_get_style_context(dh), "od-drop-hint");
  gtk_style_context_add_class(gtk_widget_get_style_context(dhl), "od-welcome-title");
  GtkWidget *dhc = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_valign(dhc, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(dhc), od_figure_new(OD_FIG_CATCH), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(dhc), dhl, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(dh), dhc, TRUE, TRUE, 0);
  s->drop_hint = dh;
  gtk_widget_show_all(dhc);
  gtk_widget_set_no_show_all(dh, TRUE);
  gtk_overlay_add_overlay(GTK_OVERLAY(s->overlay), s->drop_hint);
  gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(s->overlay), s->drop_hint, TRUE);

  gtk_widget_show_all(s->overlay);
  show_page(s, "welcome");
  update_chrome(s);
}

static void ask_test(gpointer data) {
  Shell *s = data;
  static int n;
  char **q = g_strsplit(g_getenv("OD_ASK"), "|", -1);
  chat_show(s, TRUE);
  if (n < (int)g_strv_length(q)) {
    if (!od_chat_busy(s->chat)) od_chat_ask(s->chat, q[n++]);
    g_timeout_add_once(400, ask_test, s);
  }
  g_strfreev(q);
}

static void on_window_gone(GtkWidget *w, Shell *s) { s->gen++; }

static void purge_idle(void *unused) { od_store_purge(); }

GtkWidget *od_shell_new(GtkApplication *app) {
  static gboolean first = TRUE;
  if (first) {
    od_theme_start();
    od_scroll_start();
    apply_animations();
    g_timeout_add_seconds_once(8, purge_idle, NULL);
  }
  first = FALSE;
  Shell *s = g_new0(Shell, 1);
  s->keys = od_keys_new();
  s->draft = od_draft_new();
  s->held = g_ptr_array_new_with_free_func(g_free);
  s->sidebar = od_setting_bool("sidebar", FALSE);
  GtkWidget *w = gtk_application_window_new(app);
  s->window = w;
  g_object_set_data_full(G_OBJECT(w), "od-shell", s, shell_free);
  gtk_window_set_decorated(GTK_WINDOW(w), FALSE);
  gtk_window_set_default_size(GTK_WINDOW(w), 1180, 760);
  gtk_window_set_title(GTK_WINDOW(w), "Docs");
  gtk_style_context_add_class(gtk_widget_get_style_context(w), "od-window");

  g_signal_connect(w, "destroy", G_CALLBACK(on_window_gone), s);
  g_signal_connect(w, "key-press-event", G_CALLBACK(on_key), s);
  g_signal_connect(w, "delete-event", G_CALLBACK(on_delete), s);
  g_signal_connect(w, "window-state-event", G_CALLBACK(on_window_state), s);
  g_signal_connect(w, "size-allocate", G_CALLBACK(on_window_size), s);
  g_signal_connect(w, "configure-event", G_CALLBACK(on_configure), s);
  g_signal_connect(w, "realize", G_CALLBACK(on_realize_size), s);
  gtk_drag_dest_set(w, GTK_DEST_DEFAULT_ALL, NULL, 0, GDK_ACTION_COPY);
  gtk_drag_dest_add_uri_targets(w);
  g_signal_connect(w, "drag-data-received", G_CALLBACK(on_drop), s);
  g_signal_connect(w, "drag-motion", G_CALLBACK(on_drag_motion), s);
  g_signal_connect(w, "drag-leave", G_CALLBACK(on_drag_leave), s);
  px_hat = (int)sky_dress();
  build_ui(s);
  autosave_start(s);
  s->draft_id = g_timeout_add_seconds(10, draft_cb, s);
  static gboolean looked;
  if (!looked && !g_getenv("OD_SNAPSHOT")) s->crash_id = g_timeout_add(700, crash_cb, s);
  looked = TRUE;
  static gboolean shown;
  if (!shown && od_setting_bool("splash", TRUE) && (!g_getenv("OD_SNAPSHOT") || g_getenv("OD_SPLASH"))) {
    shown = TRUE;
    s->splash = od_splash_show(GTK_OVERLAY(s->overlay));
    if (s->splash) g_signal_connect(s->splash, "destroy", G_CALLBACK(on_splash_gone), s);
  }
  if (g_getenv("OD_NEW")) create_doc(s, g_getenv("OD_NEW"));
  if (g_getenv("OD_SETTINGS")) show_settings(s, g_getenv("OD_SETTINGS"));
  if (g_getenv("OD_CHAT")) chat_show(s, TRUE);
  if (g_getenv("OD_ASK")) g_timeout_add_once(900, ask_test, s);
  return w;
}

gboolean od_shell_open_last(GtkWidget *window) {
  char *last = od_setting_int("start", 0) == 1 ? od_setting_string("last", "") : NULL;
  gboolean ok = last && *last && g_file_test(last, G_FILE_TEST_IS_REGULAR);
  if (ok) od_shell_open(window, last);
  g_free(last);
  return ok;
}


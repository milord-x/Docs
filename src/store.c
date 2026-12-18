#include "store.h"
#include "i18n.h"
#include "util.h"
#include "crypt/crypt.h"
#include "draft.h"
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <utime.h>
#include <string.h>

#define KEEP_DAYS 30

char *od_backup_dir(void) { return g_build_filename(g_get_user_data_dir(), "docs", "originals", NULL); }
char *od_chat_dir(void) { return g_build_filename(g_get_user_state_dir(), "docs", "chats", NULL); }

static char *dir_of(const char *what) {
  if (!strcmp(what, "backups")) return od_backup_dir();
  if (!strcmp(what, "chats")) return od_chat_dir();
  if (!strcmp(what, "texts")) return g_build_filename(g_get_user_cache_dir(), "docs", "text", NULL);
  if (!strcmp(what, "previews")) return g_build_filename(g_get_user_cache_dir(), "docs", "previews", NULL);
  return NULL;
}

void od_backup_before_save(const char *path) {
  GStatBuf st;
  if (!od_setting_bool("backup", TRUE) || g_lstat(path, &st) || !S_ISREG(st.st_mode) || st.st_size > 200 * 1024 * 1024) return;
  char *dir = od_backup_dir(), *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, path, -1), *base = g_path_get_basename(path);
  GDateTime *now = g_date_time_new_now_local();
  char *day = g_date_time_format(now, "%Y-%m-%d"), *name = g_strdup_printf("%s %.6s %s", day, sum, base), *to = g_build_filename(dir, name, NULL);
  if (!g_mkdir_with_parents(dir, 0700) && !g_file_test(to, G_FILE_TEST_EXISTS)) {
    GFile *a = g_file_new_for_path(path), *b = g_file_new_for_path(to);
    if (g_file_copy(a, b, G_FILE_COPY_NOFOLLOW_SYMLINKS, NULL, NULL, NULL, NULL)) {
      g_chmod(to, 0600);
      g_utime(to, NULL);
    }
    g_object_unref(a); g_object_unref(b);
  }
  g_date_time_unref(now);
  g_free(dir); g_free(sum); g_free(base); g_free(day); g_free(name); g_free(to);
}

static void seal(const char *file, const char *password) {
  if (od_lock_kind(file)) return;
  char *data, *ext = od_ext(file);
  gsize n;
  if (g_file_get_contents(file, &data, &n, NULL)) {
    GBytes *b = g_bytes_new_take(data, n), *locked = od_lock_make(b, ext, password, NULL);
    if (!locked || !g_file_set_contents_full(file, g_bytes_get_data(locked, NULL), g_bytes_get_size(locked), G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL)) g_unlink(file);
    if (locked) g_bytes_unref(locked);
    g_bytes_unref(b);
  }
  g_free(ext);
}

void od_backup_seal(const char *path, const char *password) {
  char *dir = od_backup_dir(), *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, path, -1), *mark = g_strdup_printf(" %.6s ", sum);
  GDir *d = g_dir_open(dir, 0, NULL);
  const char *n;
  while (d && (n = g_dir_read_name(d))) {
    if (strlen(n) < 18 || strncmp(n + 10, mark, 8)) continue;
    char *f = g_build_filename(dir, n, NULL);
    seal(f, password);
    g_free(f);
  }
  if (d) g_dir_close(d);
  g_free(dir); g_free(sum); g_free(mark);
}

static int each(const char *dir, gint64 older_than, gboolean remove, goffset *size) {
  GDir *d = g_dir_open(dir, 0, NULL);
  const char *n;
  int count = 0;
  while (d && (n = g_dir_read_name(d))) {
    char *p = g_build_filename(dir, n, NULL);
    GStatBuf st;
    if (g_lstat(p, &st) == 0 && S_ISREG(st.st_mode) && (!older_than || st.st_mtime < older_than)) {
      count++;
      if (size) *size += st.st_size;
      if (remove) g_unlink(p);
    }
    g_free(p);
  }
  if (d) g_dir_close(d);
  return count;
}

void od_store_purge(void) {
  gint64 old = g_get_real_time() / G_USEC_PER_SEC - KEEP_DAYS * 86400;
  const char *w[] = {"backups", "chats", "texts"};
  for (int i = 0; i < 3; i++) { char *d = dir_of(w[i]); each(d, old, TRUE, NULL); g_free(d); }
}

static char *recents_path(void) { return g_build_filename(g_get_user_data_dir(), "recently-used.xbel", NULL); }
static char *pages_path(void) { return g_build_filename(g_get_user_state_dir(), "docs", "pages.ini", NULL); }

static int recents(gboolean remove) {
  char *p = recents_path();
  GBookmarkFile *b = g_bookmark_file_new();
  int n = 0;
  if (g_bookmark_file_load_from_file(b, p, NULL)) {
    char **u = g_bookmark_file_get_uris(b, NULL);
    for (char **i = u; i && *i; i++) {
      if (!g_bookmark_file_has_application(b, *i, "docs", NULL) && !g_bookmark_file_has_application(b, *i, "Docs", NULL) && !g_bookmark_file_has_application(b, *i, "oled-docs", NULL)) continue;
      n++;
      if (remove) g_bookmark_file_remove_item(b, *i, NULL);
    }
    g_strfreev(u);
    if (remove && n) g_bookmark_file_to_file(b, p, NULL);
  }
  g_bookmark_file_free(b);
  g_free(p);
  return n;
}

char *od_store_describe(const char *what) {
  if (!strcmp(what, "recents")) {
    int n = recents(FALSE);
    return n ? g_strdup_printf("%d %s", n, od_plural(n, "документ", "документа", "документов", "document", "documents")) : g_strdup(_("Пусто"));
  }
  if (!strcmp(what, "pages")) {
    char *p = pages_path(), **g = NULL;
    GKeyFile *k = g_key_file_new();
    int n = 0;
    if (g_key_file_load_from_file(k, p, 0, NULL)) {
      g = g_key_file_get_groups(k, NULL);
      for (char **i = g; i && *i; i++) { gsize c = 0; g_strfreev(g_key_file_get_keys(k, *i, &c, NULL)); n += c; }
    }
    g_strfreev(g);
    g_key_file_free(k);
    g_free(p);
    return n ? g_strdup_printf("%d %s", n, od_plural(n, "документ", "документа", "документов", "document", "documents")) : g_strdup(_("Пусто"));
  }
  goffset size = 0;
  int n = 0;
  if (!strcmp(what, "drafts")) {
    GPtrArray *a = od_drafts_lost();
    for (guint i = 0; i < a->len; i++) { GStatBuf st; if (!g_stat(((OdLost *)a->pdata[i])->file, &st)) size += st.st_size; n++; }
    g_ptr_array_unref(a);
  } else { char *d = dir_of(what); n = each(d, 0, FALSE, &size); g_free(d); }
  if (!n) return g_strdup(_("Пусто"));
  char *s = od_human_size(size), *r = g_strdup_printf("%d %s, %s", n, od_plural(n, "файл", "файла", "файлов", "file", "files"), s);
  g_free(s);
  return r;
}

void od_store_clear(const char *what) {
  if (!strcmp(what, "recents")) { recents(TRUE); od_setting_set_string("last", ""); return; }
  if (!strcmp(what, "pages")) { char *p = pages_path(); g_unlink(p); g_free(p); return; }
  if (!strcmp(what, "drafts")) {
    GPtrArray *a = od_drafts_lost();
    for (guint i = 0; i < a->len; i++) if (od_lost_take(a->pdata[i])) od_lost_delete(a->pdata[i]);
    g_ptr_array_unref(a);
    return;
  }
  char *d = dir_of(what);
  if (d) each(d, 0, TRUE, NULL);
  g_free(d);
}

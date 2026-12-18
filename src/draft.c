#include "draft.h"
#include "platform/platform.h"
#include "util.h"
#include "crypt/crypt.h"
#include <glib/gstdio.h>
#ifndef G_OS_WIN32
#include <sys/file.h>
#endif
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#define KEEP (30 * 86400)

struct OdDraft { char *dir; int hold; };

static char *root(void) { return g_build_filename(g_get_user_state_dir(), "docs", "drafts", NULL); }

static void wipe(const char *dir) {
  GDir *d = g_dir_open(dir, 0, NULL);
  const char *n;
  while (d && (n = g_dir_read_name(d))) { char *p = g_build_filename(dir, n, NULL); g_unlink(p); g_free(p); }
  if (d) g_dir_close(d);
  g_rmdir(dir);
}

static int hold(const char *dir) {
  char *p = g_build_filename(dir, "lock", NULL);
  int fd = g_open(p, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
  g_free(p);
  if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB)) { close(fd); fd = -1; }
  return fd;
}

OdDraft *od_draft_new(void) { OdDraft *d = g_new0(OdDraft, 1); d->hold = -1; return d; }

static gint64 stamp_of(const char *path) { GStatBuf st; return g_stat(path, &st) ? 0 : od_stat_stamp(&st); }

gboolean od_draft_write(OdDraft *d, OdDoc *doc, gboolean untitled, const char *lock) {
  if (!doc->ops->draft) return FALSE;
  char *ext = doc->ops->draft_ext && doc->ops->draft_ext(doc) ? g_strdup(doc->ops->draft_ext(doc)) : od_ext(doc->path);
  if (lock && !od_lock_can_write(ext)) { g_free(ext); return FALSE; }
  if (!d->dir) {
    char *r = root(), *id = g_uuid_string_random();
    d->dir = g_build_filename(r, id, NULL);
    g_free(r); g_free(id);
    if (g_mkdir_with_parents(d->dir, 0700) || (d->hold = hold(d->dir)) < 0) { g_clear_pointer(&d->dir, g_free); g_free(ext); return FALSE; }
  }
  char *base = g_path_get_basename(doc->path), *dot = strrchr(base, '.');
  if (dot && dot > base) *dot = 0;
  if (strlen(base) > 180) { char *cut = g_utf8_substring(base, 0, 40); g_free(base); base = cut; }
  char *name = g_strdup_printf("%s.%s", base, ext), *file = g_build_filename(d->dir, name, NULL), *info = g_build_filename(d->dir, "info", NULL);
  char *next = g_strdup_printf("%s/new.%s", d->dir, ext);
  GError *error = NULL;
  gboolean held = lock && od_safe_put(next, lock, NULL, &error), ok = (!lock || held) && doc->ops->draft(doc, next, &error);
  if (held) od_safe_drop(next);
  if (ok) {
    GKeyFile *k = g_key_file_new();
    char *uri = g_filename_to_uri(doc->path, NULL, NULL);
    g_chmod(next, 0600);
    g_key_file_set_string(k, "draft", "uri", uri ? uri : "");
    g_key_file_set_string(k, "draft", "file", name);
    g_key_file_set_boolean(k, "draft", "untitled", untitled);
    g_key_file_set_boolean(k, "draft", "locked", lock != NULL);
    g_key_file_set_int64(k, "draft", "time", g_get_real_time() / G_USEC_PER_SEC);
    g_key_file_set_int64(k, "draft", "stamp", stamp_of(doc->path));
    gsize n;
    char *t = g_key_file_to_data(k, &n, NULL);
    ok = !g_rename(next, file) && g_file_set_contents_full(info, t, n, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
    g_free(t); g_free(uri);
    g_key_file_free(k);
  } else g_unlink(next);
  if (error) g_debug("draft: %s", error->message);
  g_clear_error(&error);
  g_free(base); g_free(name); g_free(file); g_free(info); g_free(next); g_free(ext);
  return ok;
}

void od_draft_drop(OdDraft *d) {
  if (!d->dir) return;
  wipe(d->dir);
  if (d->hold >= 0) close(d->hold);
  d->hold = -1;
  g_clear_pointer(&d->dir, g_free);
}
void od_draft_free(OdDraft *d) { if (!d) return; od_draft_drop(d); g_free(d); }

void od_lost_free(OdLost *l) { if (!l) return; if (l->hold >= 0) close(l->hold); g_free(l->dir); g_free(l->file); g_free(l->path); g_free(l); }
void od_lost_delete(OdLost *l) { wipe(l->dir); if (l->hold >= 0) close(l->hold); l->hold = -1; }
gboolean od_lost_take(OdLost *l) { if (l->hold < 0) l->hold = hold(l->dir); return l->hold >= 0 && g_file_test(l->file, G_FILE_TEST_IS_REGULAR); }
gboolean od_lost_outdated(OdLost *l) { return !l->untitled && stamp_of(l->path) != l->stamp; }

static OdLost *load(const char *dir) {
  char *info = g_build_filename(dir, "info", NULL);
  GKeyFile *k = g_key_file_new();
  OdLost *l = NULL;
  if (g_key_file_load_from_file(k, info, 0, NULL)) {
    char *uri = g_key_file_get_string(k, "draft", "uri", NULL), *file = g_key_file_get_string(k, "draft", "file", NULL);
    l = g_new0(OdLost, 1);
    l->hold = -1;
    l->dir = g_strdup(dir);
    l->path = uri ? g_filename_from_uri(uri, NULL, NULL) : NULL;
    l->file = file && !strchr(file, '/') ? g_build_filename(dir, file, NULL) : NULL;
    l->time = g_key_file_get_int64(k, "draft", "time", NULL);
    l->stamp = g_key_file_get_int64(k, "draft", "stamp", NULL);
    l->untitled = g_key_file_get_boolean(k, "draft", "untitled", NULL);
    l->locked = g_key_file_get_boolean(k, "draft", "locked", NULL);
    g_free(uri); g_free(file);
    if (!l->path || !l->file || !g_file_test(l->file, G_FILE_TEST_IS_REGULAR)) g_clear_pointer(&l, od_lost_free);
  }
  g_key_file_free(k);
  g_free(info);
  return l;
}

static gint newer(gconstpointer a, gconstpointer b) { gint64 x = (*(OdLost **)a)->time, y = (*(OdLost **)b)->time; return x < y ? 1 : x > y ? -1 : 0; }

GPtrArray *od_drafts_lost(void) {
  GPtrArray *out = g_ptr_array_new_with_free_func((GDestroyNotify)od_lost_free);
  char *r = root();
  GDir *d = g_dir_open(r, 0, NULL);
  const char *n;
  gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  while (d && (n = g_dir_read_name(d))) {
    if (!g_uuid_string_is_valid(n)) continue;
    char *dir = g_build_filename(r, n, NULL);
    int fd = hold(dir);
    if (fd >= 0) {
      OdLost *l = load(dir);
      if (!l || now - l->time > KEEP) { wipe(dir); g_clear_pointer(&l, od_lost_free); }
      if (l) g_ptr_array_add(out, l);
      close(fd);
    }
    g_free(dir);
  }
  if (d) g_dir_close(d);
  g_free(r);
  g_ptr_array_sort(out, newer);
  for (guint i = 0; i < out->len; i++) for (guint j = out->len - 1; j > i; j--) {
    OdLost *a = out->pdata[i], *b = out->pdata[j];
    if (!strcmp(a->path, b->path)) { wipe(b->dir); g_ptr_array_remove_index(out, j); }
  }
  return out;
}

OdLost *od_draft_find(const char *path) {
  GPtrArray *a = od_drafts_lost();
  OdLost *r = NULL;
  for (guint i = 0; i < a->len && !r; i++) if (!strcmp(((OdLost *)a->pdata[i])->path, path)) r = g_ptr_array_steal_index(a, i);
  g_ptr_array_unref(a);
  return r;
}

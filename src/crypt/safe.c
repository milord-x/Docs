#define _GNU_SOURCE
#include "crypt.h"
#include "i18n.h"
#include "util.h"
#include <glib/gstdio.h>
#include "platform/platform.h"
#ifdef __linux__
#include <sys/vfs.h>
#include <linux/magic.h>
#endif
#include <fcntl.h>
#include <unistd.h>
#include <string.h>

typedef struct { int refs, fd, conv; char *password, *fd_path; } Entry;
static GHashTable *safe;

static void fd_clear(int *fd) { od_mem_close(*fd); *fd = -1; }

static void entry_free(gpointer p) {
  Entry *e = p;
  fd_clear(&e->fd);
  fd_clear(&e->conv);
  od_secret_free(e->password);
  g_free(e->fd_path);
  g_free(e);
}

static Entry *find(const char *path) { return safe && path ? g_hash_table_lookup(safe, path) : NULL; }

static int memory_file(const void *d, gsize n, GError **error) {
  int fd = od_mem_new("docs");
  if (fd >= 0 && !od_write_all(fd, d, n)) fd_clear(&fd);
  if (fd < 0) g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, _("Не хватает памяти"));
  return fd;
}

static gboolean set_plain(Entry *e, const void *d, gsize n, GError **error) {
  int fd = memory_file(d, n, error);
  if (fd < 0) return FALSE;
  fd_clear(&e->fd);
  e->fd = fd;
  g_free(e->fd_path);
  e->fd_path = od_mem_path(fd);
  return TRUE;
}

gboolean od_safe_put(const char *path, const char *password, GBytes *plain, GError **error) {
  if (!safe) safe = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, entry_free);
  Entry *e = find(path);
  gboolean fresh = !e;
  if (!e) { e = g_new0(Entry, 1); e->fd = e->conv = -1; }
  gsize n = 0;
  const void *d = plain ? g_bytes_get_data(plain, &n) : NULL;
  if (plain && !set_plain(e, d, n, error)) { if (fresh) entry_free(e); return FALSE; }
  if (fresh) g_hash_table_insert(safe, g_strdup(path), e);
  e->refs++;
  od_safe_set_password(path, password);
  return TRUE;
}

void od_safe_drop(const char *path) {
  Entry *e = find(path);
  if (e && --e->refs <= 0) g_hash_table_remove(safe, path);
}

void od_safe_set_password(const char *path, const char *password) {
  Entry *e = find(path);
  if (!e || !g_strcmp0(e->password, password)) return;
  od_secret_free(e->password);
  e->password = od_secret_dup(password);
}

const char *od_safe_password(const char *path) { Entry *e = find(path); return e ? e->password : NULL; }
gboolean od_safe_secret(const char *path) {
  const char *p = od_safe_password(path);
  return p && strcmp(p, "VelvetSweatshop") && strcmp(p, "/01Hannes Ruescher/01");
}
const char *od_plain_path(const char *path) { Entry *e = find(path); return e && e->fd >= 0 ? e->fd_path : path; }

gboolean od_safe_refuse(const char *path, GError **error) {
  if (find(path) || od_lock_kind(path) == OD_LOCK_NONE) return FALSE;
  g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, _("Файл защищён паролем"));
  return TRUE;
}

void od_safe_written(const char *path) {
  Entry *e = find(path);
  if (e) { fd_clear(&e->fd); g_clear_pointer(&e->fd_path, g_free); }
}

char *od_safe_tmp(const char *path) {
  if (!od_safe_password(path)) return NULL;
  int fd = od_mem_new("docs-save");
  return fd < 0 ? NULL : od_mem_path(fd);
}

static gboolean replace_file(const char *path, GBytes *b, GError **error) {
  GStatBuf st;
  int mode = g_stat(path, &st) == 0 ? (int)(st.st_mode & 07777) : 0600;
  return g_file_set_contents_full(path, g_bytes_get_data(b, NULL), g_bytes_get_size(b), G_FILE_SET_CONTENTS_CONSISTENT, mode, error);
}

gboolean od_safe_write(const char *path, const void *data, gsize len, GError **error) {
  Entry *e = find(path);
  g_return_val_if_fail(e && e->password, FALSE);
  char *ext = od_ext(path);
  GBytes *plain = g_bytes_new_static(data, len), *locked = od_lock_make(plain, ext, e->password, error);
  gboolean ok = locked && replace_file(path, locked, error);
  if (ok) ok = set_plain(e, data, len, error);
  if (locked) g_bytes_unref(locked);
  g_bytes_unref(plain);
  g_free(ext);
  return ok;
}

gboolean od_safe_commit(const char *tmp, const char *path, gboolean ok, GError **error) {
  int fd = od_mem_fd(tmp);
  GMappedFile *m = ok && fd >= 0 ? g_mapped_file_new_from_fd(fd, FALSE, NULL) : NULL;
  ok = m && g_mapped_file_get_length(m) > 0 && od_safe_write(path, g_mapped_file_get_contents(m), g_mapped_file_get_length(m), error);
  if (m) g_mapped_file_unref(m);
  od_mem_close(fd);
  if (!ok && error && !*error) g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Не удалось зашифровать файл"));
  return ok;
}

static gboolean opening;
void od_safe_opening(gboolean secret) { opening = secret; }
char *od_safe_font(const void *data, gsize len) {
  int fd = opening ? memory_file(data, len, NULL) : -1;
  return fd < 0 ? NULL : od_mem_path(fd);
}

static void remove_tree(const char *dir) {
  GDir *d = g_dir_open(dir, 0, NULL);
  const char *n;
  while (d && (n = g_dir_read_name(d))) {
    char *p = g_build_filename(dir, n, NULL);
    if (g_file_test(p, G_FILE_TEST_IS_DIR) && !g_file_test(p, G_FILE_TEST_IS_SYMLINK)) remove_tree(p); else g_unlink(p);
    g_free(p);
  }
  if (d) g_dir_close(d);
  g_rmdir(dir);
}

char *od_safe_convert(const char *path, const char *format) {
  Entry *e = find(path);
  const char *office = od_soffice(), *run = g_getenv("XDG_RUNTIME_DIR");
#ifdef __linux__
  struct statfs fs;
  if (!e || e->fd < 0 || !office || !run || statfs(run, &fs) || fs.f_type != TMPFS_MAGIC) return NULL;
#else
  return NULL;
#endif
  char *dir = g_build_filename(run, "docs-XXXXXX", NULL), *got = NULL;
  if (!g_mkdtemp_full(dir, 0700)) { g_free(dir); return NULL; }
  char *ext = od_ext(path), *in = g_strdup_printf("%s/in.%s", dir, ext), *out = g_strdup_printf("%s/in.%s", dir, format), *data = NULL;
  char *profile = g_strdup_printf("-env:UserInstallation=file://%s/profile", dir), **env = g_environ_setenv(g_get_environ(), "TMPDIR", dir, TRUE);
  const char *argv[] = {office, profile, "--headless", "--norestore", "--convert-to", format, "--outdir", dir, in, NULL};
  gsize n = 0;
  if (g_file_get_contents(e->fd_path, &data, &n, NULL) && g_file_set_contents_full(in, data, n, G_FILE_SET_CONTENTS_NONE, 0600, NULL) &&
      g_spawn_sync(NULL, (char **)argv, env, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL)) {
    g_free(data);
    data = NULL;
    if (g_file_get_contents(out, &data, &n, NULL) && n) {
      fd_clear(&e->conv);
      e->conv = memory_file(data, n, NULL);
      if (e->conv >= 0) got = od_mem_path(e->conv);
    }
  }
  if (data) cr_wipe(data, n);
  g_free(data);
  remove_tree(dir);
  g_strfreev(env);
  g_free(profile); g_free(ext); g_free(in); g_free(out); g_free(dir);
  return got;
}

char *od_secret_dup(const char *s) { return g_strdup(s); }
void od_secret_free(char *s) { if (s) { cr_wipe(s, strlen(s)); g_free(s); } }
GHashTable *od_keys_new(void) { return g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)od_secret_free); }
void od_keys_set(GHashTable *keys, const char *path, const char *password) {
  if (password) g_hash_table_replace(keys, g_strdup(path), od_secret_dup(password)); else g_hash_table_remove(keys, path);
}

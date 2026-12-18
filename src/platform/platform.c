#define _GNU_SOURCE
#include "platform.h"
#include <glib/gstdio.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#ifdef G_OS_WIN32
#include <windows.h>
#include <io.h>
#include <process.h>
#else
#include <signal.h>
#include <unistd.h>
#include <sys/resource.h>
#endif
#ifdef __linux__
#include <sys/mman.h>
#include <sys/prctl.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <gio/gio.h>
#endif
#ifdef __GLIBC__
#include <malloc.h>
#endif

static void path_add(const char *const *dirs, gsize n) {
  const char *old = g_getenv("PATH");
  GString *p = g_string_new(old ? old : "");
  for (gsize i = 0; i < n; i++) {
    if (!dirs[i] || !g_file_test(dirs[i], G_FILE_TEST_IS_DIR)) continue;
    char *with = g_strconcat(G_SEARCHPATH_SEPARATOR_S, p->str, G_SEARCHPATH_SEPARATOR_S, NULL), *me = g_strconcat(G_SEARCHPATH_SEPARATOR_S, dirs[i], G_SEARCHPATH_SEPARATOR_S, NULL);
    if (!strstr(with, me)) g_string_append_printf(p, "%s%s", p->len ? G_SEARCHPATH_SEPARATOR_S : "", dirs[i]);
    g_free(with);
    g_free(me);
  }
  g_setenv("PATH", p->str, TRUE);
  g_string_free(p, TRUE);
}

#ifdef __APPLE__
static void cache_from(const char *res, const char *rel, const char *var) {
  char *tpl = g_build_filename(res, rel, NULL), *text = NULL;
  if (g_file_get_contents(tpl, &text, NULL, NULL) && strstr(text, "@RES@")) {
    char **parts = g_strsplit(text, "@RES@", -1), *done = g_strjoinv(res, parts);
    char *dir = g_build_filename(g_get_user_cache_dir(), "io.github.milord_x.Docs", NULL), *base = g_path_get_basename(rel);
    char *out = g_build_filename(dir, base, NULL), *now = NULL;
    g_mkdir_with_parents(dir, 0700);
    if (!g_file_get_contents(out, &now, NULL, NULL) || strcmp(now, done)) g_file_set_contents(out, done, -1, NULL);
    g_setenv(var, out, TRUE);
    g_free(now);
    g_free(out);
    g_free(base);
    g_free(dir);
    g_free(done);
    g_strfreev(parts);
  }
  g_free(text);
  g_free(tpl);
}

static void tls_roots(const char *res) {
  char *file = NULL;
  CFArrayRef certs = NULL;
  CFDataRef pem = NULL;
  if (SecTrustCopyAnchorCertificates(&certs) == errSecSuccess && certs && CFArrayGetCount(certs) > 0
      && SecItemExport(certs, kSecFormatPEMSequence, 0, NULL, &pem) == errSecSuccess && pem) {
    char *dir = g_build_filename(g_get_user_cache_dir(), "io.github.milord_x.Docs", NULL), *now = NULL;
    gsize n = 0;
    file = g_build_filename(dir, "roots.pem", NULL);
    g_mkdir_with_parents(dir, 0700);
    gsize len = (gsize)CFDataGetLength(pem);
    if (!g_file_get_contents(file, &now, &n, NULL) || n != len || memcmp(now, CFDataGetBytePtr(pem), len))
      if (!g_file_set_contents(file, (const char *)CFDataGetBytePtr(pem), (gssize)len, NULL)) g_clear_pointer(&file, g_free);
    g_free(now);
    g_free(dir);
  }
  if (pem) CFRelease(pem);
  if (certs) CFRelease(certs);
  if (!file) file = g_build_filename(res, "etc", "ssl", "cert.pem", NULL);
  GTlsBackend *tls = g_tls_backend_get_default();
  GTlsDatabase *db = g_tls_backend_supports_tls(tls) ? g_tls_file_database_new(file, NULL) : NULL;
  if (db) {
    g_tls_backend_set_default_database(tls, db);
    g_object_unref(db);
  }
  g_free(file);
}

static char *bundle_res;

static void bundle_init(void) {
  char *self = od_self_exe(), *dir = self ? g_path_get_dirname(self) : NULL;
  if (dir && g_str_has_suffix(dir, "/Contents/MacOS")) {
    char *up = g_build_filename(dir, "..", "Resources", NULL), *res = g_canonicalize_filename(up, NULL);
    bundle_res = g_strdup(res);
    const char *data = g_getenv("XDG_DATA_DIRS");
    char *share = g_build_filename(res, "share", NULL), *dirs = g_strdup_printf("%s:%s", share, data && *data ? data : "/usr/local/share:/usr/share");
    g_setenv("XDG_DATA_DIRS", dirs, TRUE);
    char *v = g_build_filename(res, "share", "glib-2.0", "schemas", NULL);
    g_setenv("GSETTINGS_SCHEMA_DIR", v, TRUE);
    g_free(v);
    v = g_build_filename(res, "lib", "gio", "modules", NULL);
    g_setenv("GIO_MODULE_DIR", v, TRUE);
    g_free(v);
    v = g_build_filename(res, "etc", "fonts", NULL);
    g_setenv("FONTCONFIG_PATH", v, TRUE);
    g_setenv("FONTCONFIG_FILE", "fonts.conf", TRUE);
    g_free(v);
    v = g_build_filename(res, "lib", "gtk-3.0", NULL);
    g_setenv("GTK_PATH", v, TRUE);
    g_free(v);
    g_setenv("GTK_DATA_PREFIX", res, TRUE);
    g_setenv("GTK_EXE_PREFIX", res, TRUE);
    cache_from(res, "lib/gdk-pixbuf-2.0/2.10.0/loaders.cache", "GDK_PIXBUF_MODULE_FILE");
    cache_from(res, "lib/gtk-3.0/3.0.0/immodules.cache", "GTK_IM_MODULE_FILE");
    tls_roots(res);
    g_free(dirs);
    g_free(share);
    g_free(res);
    g_free(up);
  }
  g_free(dir);
  g_free(self);
}
#endif

void od_platform_init(void) {
#if defined(G_OS_WIN32) || defined(__APPLE__)
  g_setenv("PANGOCAIRO_BACKEND", "fc", FALSE);
#endif
#ifdef G_OS_WIN32
  const char *pf = g_getenv("ProgramFiles");
  char *lo = pf ? g_build_filename(pf, "LibreOffice", "program", NULL) : NULL, *ocr = pf ? g_build_filename(pf, "Tesseract-OCR", NULL) : NULL;
  const char *more[] = {lo, ocr};
  path_add(more, G_N_ELEMENTS(more));
  g_free(lo);
  g_free(ocr);
#elif defined(__APPLE__)
  bundle_init();
  char *local = g_build_filename(g_get_home_dir(), ".local", "bin", NULL);
  const char *more[] = {"/opt/homebrew/bin", "/usr/local/bin", "/Applications/LibreOffice.app/Contents/MacOS", local};
  path_add(more, G_N_ELEMENTS(more));
  g_free(local);
#else
  (void)path_add;
#endif
}

char *od_self_exe(void) {
#if defined(__linux__)
  return g_file_read_link("/proc/self/exe", NULL);
#elif defined(G_OS_WIN32)
  wchar_t buf[32768];
  DWORD n = GetModuleFileNameW(NULL, buf, G_N_ELEMENTS(buf));
  return n && n < G_N_ELEMENTS(buf) ? g_utf16_to_utf8((const gunichar2 *)buf, n, NULL, NULL, NULL) : NULL;
#elif defined(__APPLE__)
  uint32_t n = 0;
  _NSGetExecutablePath(NULL, &n);
  char *raw = g_malloc(n + 1), *real = NULL;
  if (!_NSGetExecutablePath(raw, &n)) real = realpath(raw, NULL);
  g_free(raw);
  char *r = g_strdup(real);
  free(real);
  return r;
#else
  return NULL;
#endif
}

char *od_beside_self(const char *const *rel, gboolean exe) {
  char *self = od_self_exe(), *dir = self ? g_path_get_dirname(self) : NULL, *r = NULL;
  for (; dir && *rel && !r; rel++) {
    r = g_build_filename(dir, *rel, NULL);
#ifdef G_OS_WIN32
    if (exe && !g_str_has_suffix(r, ".exe")) { char *e = g_strconcat(r, ".exe", NULL); g_free(r); r = e; }
#endif
    if (!g_file_test(r, exe ? G_FILE_TEST_IS_EXECUTABLE : G_FILE_TEST_EXISTS)) g_clear_pointer(&r, g_free);
  }
  g_free(self);
  g_free(dir);
  return r;
}

#ifdef __linux__
gboolean od_mem_in_memory(void) { return TRUE; }
int od_mem_new(const char *name) { return memfd_create(name, MFD_CLOEXEC); }
char *od_mem_path(int fd) { return fd < 0 ? NULL : g_strdup_printf("/proc/self/fd/%d", fd); }
int od_mem_fd(const char *path) {
  if (!path || !g_str_has_prefix(path, "/proc/self/fd/")) return -1;
  char *end = NULL;
  long fd = strtol(path + 14, &end, 10);
  return end && !*end && fd >= 0 ? (int)fd : -1;
}
void od_mem_close(int fd) { if (fd >= 0) close(fd); }
#else
static GHashTable *mem;
G_LOCK_DEFINE_STATIC(mem);

static void mem_cleanup(void) {
  G_LOCK(mem);
  GHashTableIter i;
  gpointer k, v;
  if (mem) for (g_hash_table_iter_init(&i, mem); g_hash_table_iter_next(&i, &k, &v);) { close(GPOINTER_TO_INT(k)); g_unlink(v); }
  G_UNLOCK(mem);
}

#ifdef G_OS_WIN32
static void mem_sweep(void) {
  GDir *d = g_dir_open(g_get_tmp_dir(), 0, NULL);
  const char *n;
  while (d && (n = g_dir_read_name(d)))
    if (g_str_has_prefix(n, "docs-mem-")) { char *p = g_build_filename(g_get_tmp_dir(), n, NULL); g_unlink(p); g_free(p); }
  if (d) g_dir_close(d);
}
#endif

gboolean od_mem_in_memory(void) { return FALSE; }

int od_mem_new(const char *name) {
  char *path = NULL;
  int fd = g_file_open_tmp("docs-mem-XXXXXX", &path, NULL);
  if (fd < 0) return -1;
  G_LOCK(mem);
  if (!mem) {
    mem = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
#ifdef G_OS_WIN32
    mem_sweep();
#endif
    atexit(mem_cleanup);
  }
  g_hash_table_replace(mem, GINT_TO_POINTER(fd), path);
  G_UNLOCK(mem);
  return fd;
}

char *od_mem_path(int fd) {
  G_LOCK(mem);
  char *r = mem && fd >= 0 ? g_strdup(g_hash_table_lookup(mem, GINT_TO_POINTER(fd))) : NULL;
  G_UNLOCK(mem);
  return r;
}

int od_mem_fd(const char *path) {
  int r = -1;
  GHashTableIter i;
  gpointer k, v;
  G_LOCK(mem);
  if (mem && path)
    for (g_hash_table_iter_init(&i, mem); r < 0 && g_hash_table_iter_next(&i, &k, &v);)
      if (!strcmp(v, path)) r = GPOINTER_TO_INT(k);
  G_UNLOCK(mem);
  return r;
}

void od_mem_close(int fd) {
  if (fd < 0) return;
  char *path = NULL;
  G_LOCK(mem);
  if (mem) g_hash_table_steal_extended(mem, GINT_TO_POINTER(fd), NULL, (gpointer *)&path);
  G_UNLOCK(mem);
  close(fd);
  if (path) g_unlink(path);
  g_free(path);
}
#endif

int od_mem_copy(const char *path) {
  int in = g_open(path, O_RDONLY | O_CLOEXEC, 0);
  if (in < 0) return -1;
  int fd = od_mem_new("docs-base");
  char *buf = g_malloc(1 << 18);
  gssize n = 0;
  while (fd >= 0 && (n = read(in, buf, 1 << 18)) > 0)
    if (!od_write_all(fd, buf, n)) { od_mem_close(fd); fd = -1; }
  if (n < 0 && fd >= 0) { od_mem_close(fd); fd = -1; }
  g_free(buf);
  close(in);
  if (fd >= 0) lseek(fd, 0, SEEK_SET);
  return fd;
}

int od_mem_hold(const char *path) {
#ifdef __linux__
  return g_open(path, O_RDONLY | O_CLOEXEC, 0);
#else
  return od_mem_copy(path);
#endif
}

gboolean od_write_all(int fd, const void *data, gsize len) {
  const char *p = data;
  while (len) {
    gssize w = write(fd, p, MIN(len, (gsize)1 << 30));
    if (w < 0 && errno == EINTR) continue;
    if (w <= 0) return FALSE;
    p += w;
    len -= w;
  }
  return TRUE;
}

#ifdef G_OS_WIN32
static gssize at_offset(int fd, void *buf, gsize len, gint64 at, gboolean put) {
  HANDLE h = (HANDLE)_get_osfhandle(fd);
  OVERLAPPED o = {0};
  DWORD n = 0;
  o.Offset = (DWORD)(at & 0xffffffff);
  o.OffsetHigh = (DWORD)(at >> 32);
  len = MIN(len, (gsize)1 << 30);
  BOOL ok = put ? WriteFile(h, buf, (DWORD)len, &n, &o) : ReadFile(h, buf, (DWORD)len, &n, &o);
  return ok || GetLastError() == ERROR_HANDLE_EOF ? (gssize)n : -1;
}
gssize od_pread(int fd, void *buf, gsize len, gint64 at) { return at_offset(fd, buf, len, at, FALSE); }
int flock(int fd, int op) {
  HANDLE h = (HANDLE)_get_osfhandle(fd);
  OVERLAPPED o = {0};
  if (op & LOCK_UN) return UnlockFileEx(h, 0, MAXDWORD, MAXDWORD, &o) ? 0 : -1;
  DWORD f = (op & LOCK_EX ? LOCKFILE_EXCLUSIVE_LOCK : 0) | (op & LOCK_NB ? LOCKFILE_FAIL_IMMEDIATELY : 0);
  return LockFileEx(h, f, 0, MAXDWORD, MAXDWORD, &o) ? 0 : -1;
}
gssize od_pwrite(int fd, const void *buf, gsize len, gint64 at) { return at_offset(fd, (void *)buf, len, at, TRUE); }
#else
gssize od_pread(int fd, void *buf, gsize len, gint64 at) { return pread(fd, buf, len, at); }
gssize od_pwrite(int fd, const void *buf, gsize len, gint64 at) { return pwrite(fd, buf, len, at); }
#endif

void od_heap_tune(void) {
#ifdef __GLIBC__
  mallopt(M_TRIM_THRESHOLD, 4 << 20);
  mallopt(M_ARENA_MAX, 2);
#endif
}

void od_heap_trim(void) {
#ifdef __GLIBC__
  malloc_trim(0);
#endif
}

void od_no_dumps(void) {
#ifndef G_OS_WIN32
  struct rlimit none = {0, 0};
  setrlimit(RLIMIT_CORE, &none);
#endif
#ifdef __linux__
  prctl(PR_SET_DUMPABLE, 0);
#endif
}

#ifdef G_OS_WIN32
static VOID CALLBACK out_of_time(PVOID p, BOOLEAN fired) { TerminateProcess(GetCurrentProcess(), 124); }
#endif

void od_limit_self(gint64 memory, int seconds, gboolean low) {
#ifdef G_OS_WIN32
  if (memory > 0) {
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION l = {0};
    l.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    l.ProcessMemoryLimit = (SIZE_T)memory;
    if (job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &l, sizeof l)) AssignProcessToJobObject(job, GetCurrentProcess());
  }
  HANDLE t;
  if (seconds > 0) CreateTimerQueueTimer(&t, NULL, out_of_time, NULL, (DWORD)seconds * 1000, 0, WT_EXECUTEONLYONCE);
  if (low) SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
#else
#ifndef __SANITIZE_ADDRESS__
  if (memory > 0) { struct rlimit m = {(rlim_t)memory, (rlim_t)memory}; setrlimit(RLIMIT_DATA, &m); }
#endif
  if (seconds > 0) alarm(seconds);
  if (low && nice(12) == -1) errno = 0;
#endif
}

gboolean od_child_crashed(GSubprocess *p) {
#ifdef G_OS_WIN32
  guint code = g_subprocess_get_if_exited(p) ? (guint)g_subprocess_get_exit_status(p) : 0;
  return code >= 0xC0000000u && code != 0xC000013Au;
#else
  int sig = g_subprocess_get_if_signaled(p) ? g_subprocess_get_term_sig(p) : 0;
  return sig == SIGSEGV || sig == SIGABRT || sig == SIGBUS || sig == SIGILL || sig == SIGFPE || sig == SIGSYS;
#endif
}

gint64 od_stat_stamp(const GStatBuf *st) {
#ifdef __APPLE__
  return (gint64)st->st_mtimespec.tv_sec * 1000000 + st->st_mtimespec.tv_nsec / 1000;
#elif defined(G_OS_WIN32)
  return (gint64)st->st_mtime * 1000000;
#else
  return (gint64)st->st_mtim.tv_sec * 1000000 + st->st_mtim.tv_nsec / 1000;
#endif
}

int od_system_dark(void) {
#ifdef G_OS_WIN32
  DWORD light = 1, n = sizeof light;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                   RRF_RT_REG_DWORD, NULL, &light, &n) != ERROR_SUCCESS) return -1;
  return !light;
#elif defined(__APPLE__)
  CFPreferencesAppSynchronize(kCFPreferencesAnyApplication);
  CFPropertyListRef v = CFPreferencesCopyAppValue(CFSTR("AppleInterfaceStyle"), kCFPreferencesAnyApplication);
  int dark = v && CFGetTypeID(v) == CFStringGetTypeID() && CFStringCompare(v, CFSTR("Dark"), 0) == kCFCompareEqualTo;
  if (v) CFRelease(v);
  return dark;
#else
  return -1;
#endif
}

void od_restart_self(char **argv) {
  char *self = od_self_exe();
#ifdef G_OS_WIN32
  if (self) { argv[0] = self; g_spawn_async(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL); }
#else
  if (self && g_file_test(self, G_FILE_TEST_IS_EXECUTABLE)) execv(self, argv);
#ifdef OD_BIN_PATH
  execv(OD_BIN_PATH, argv);
#endif
#endif
  g_free(self);
}

const char *od_key_word(const char *word) {
#ifdef __APPLE__
  static const char *const map[][2] = {{"Ctrl", "\u2318"}, {"Shift", "\u21e7"}, {"Alt", "\u2325"}, {"Esc", "\u238b"}, {"Enter", "\u21a9"}};
  for (guint i = 0; word && i < G_N_ELEMENTS(map); i++) if (!strcmp(word, map[i][0])) return map[i][1];
#endif
  return word;
}

char *od_keys_text(const char *keys) {
#ifdef __APPLE__
  if (!keys) return NULL;
  gboolean ctrl = FALSE, shift = FALSE, alt = FALSE;
  const char *rest = keys;
  for (;;) {
    if (g_str_has_prefix(rest, "Ctrl+")) { ctrl = TRUE; rest += 5; }
    else if (g_str_has_prefix(rest, "Shift+")) { shift = TRUE; rest += 6; }
    else if (g_str_has_prefix(rest, "Alt+")) { alt = TRUE; rest += 4; }
    else break;
  }
  return g_strconcat(shift ? "\u21e7" : "", alt ? "\u2325" : "", ctrl ? "\u2318" : "", od_key_word(rest), NULL);
#else
  return g_strdup(keys);
#endif
}

#ifdef __APPLE__
#include <libintl.h>
#endif

void od_platform_gtk_ready(void) {
#ifdef __APPLE__
  if (!bundle_res) return;
  char *loc = g_build_filename(bundle_res, "share", "locale", NULL);
  bindtextdomain("gtk30", loc);
  bindtextdomain("gtk30-properties", loc);
  bind_textdomain_codeset("gtk30", "UTF-8");
  g_free(loc);
#endif
}

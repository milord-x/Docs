#define _GNU_SOURCE
#include "media.h"
#include "render.h"
#include "media/proto.h"
#include "util.h"
#include "i18n.h"
#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include "platform/platform.h"
#include <math.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(OD_HAVE_MEDIA) && (defined(G_OS_WIN32) || defined(__APPLE__))
#define OD_MEDIA_PIPES 1
#ifdef G_OS_WIN32
#include <windows.h>
#include <io.h>
#else
#include <limits.h>
#include <sys/mman.h>
#endif
#elif defined(OD_HAVE_MEDIA)
#include <gio/gunixfdlist.h>
#include <glib-unix.h>
#include <sys/mman.h>
#include <sys/socket.h>
#endif

#define MAX_UNPACKED ((gint64)2 << 30)

static guint32 le32(const guchar *p) { return p[0] | p[1] << 8 | p[2] << 16 | (guint32)p[3] << 24; }
static guint32 le16(const guchar *p) { return p[0] | p[1] << 8; }

G_GNUC_UNUSED static gboolean zip_place(int fd, const char *name, gint64 *off, gint64 *len) {
  struct stat st;
  if (fstat(fd, &st) < 0 || st.st_size < 22) return FALSE;
  gsize tail = MIN(st.st_size, 65557), nl = strlen(name);
  guchar *b = g_malloc(tail), *dir = NULL;
  gboolean ok = FALSE;
  if (pread(fd, b, tail, st.st_size - (off_t)tail) != (gssize)tail) goto out;
  gssize e = (gssize)tail - 22;
  while (e >= 0 && le32(b + e) != 0x06054b50) e--;
  if (e < 0) goto out;
  guint32 dlen = le32(b + e + 12), doff = le32(b + e + 16);
  if (doff == 0xffffffff || dlen > 64 << 20 || (gint64)doff + dlen > st.st_size) goto out;
  dir = g_try_malloc(dlen ? dlen : 1);
  if (!dir || pread(fd, dir, dlen, doff) != (gssize)dlen) goto out;
  for (gsize p = 0; p + 46 <= dlen && le32(dir + p) == 0x02014b50;) {
    const guchar *h = dir + p;
    guint32 n = le16(h + 28), next = 46 + n + le16(h + 30) + le16(h + 32);
    if (p + 46 + n > dlen) break;
    if (n == nl && !memcmp(h + 46, name, n)) {
      guint32 csize = le32(h + 20), size = le32(h + 24), lo = le32(h + 42);
      guchar l[30];
      if (le16(h + 10) != 0 || (le16(h + 8) & 1) || csize != size || size == 0xffffffff || lo == 0xffffffff) break;
      if (pread(fd, l, 30, lo) != 30 || le32(l) != 0x04034b50) break;
      *off = (gint64)lo + 30 + le16(l + 26) + le16(l + 28);
      *len = size;
      ok = *off + *len <= st.st_size;
      break;
    }
    p += next;
  }
out:
  g_free(b);
  g_free(dir);
  return ok;
}

G_GNUC_UNUSED static int zip_unpack(int zip, const char *name, gint64 *len) {
  struct archive *a = archive_read_new();
  struct archive_entry *e;
  int out = -1;
  archive_read_support_format_zip(a);
  lseek(zip, 0, SEEK_SET);
  if (archive_read_open_fd(a, zip, 65536) == ARCHIVE_OK)
    while (out < 0 && archive_read_next_header(a, &e) == ARCHIVE_OK) {
      const char *n = archive_entry_pathname(e);
      if (!n || strcmp(n, name)) continue;
      out = od_mem_new("od-media");
      const void *d;
      size_t sz;
      la_int64_t at;
      *len = 0;
      while (out >= 0 && archive_read_data_block(a, &d, &sz, &at) == ARCHIVE_OK) {
        if (at + (gint64)sz > MAX_UNPACKED || pwrite(out, d, sz, at) != (gssize)sz) { od_mem_close(out); archive_read_free(a); return -1; }
        *len = at + (gint64)sz;
      }
      break;
    }
  archive_read_free(a);
  return out;
}

static int open_regular(const char *path, gint64 *len) {
  int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
  struct stat st;
  if (fd >= 0 && (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || !st.st_size)) { close(fd); fd = -1; }
  if (fd >= 0) *len = st.st_size;
  return fd;
}

gboolean sl_media_remote(const SlMedia *m) {
  if (!m || m->part || m->fd > 0 || !m->url) return FALSE;
  char *s = g_uri_parse_scheme(m->url);
  gboolean r = s && strlen(s) > 1 && g_ascii_strcasecmp(s, "file");
  g_free(s);
  return r;
}

G_GNUC_UNUSED static int open_linked(const char *dir, const char *url, gint64 *len) {
  if (!dir || !url) return -1;
  const char *u = g_ascii_strncasecmp(url, "file:", 5) ? url : url + 5;
  char *p = g_uri_unescape_string(u, NULL);
  if (!p) p = g_strdup(u);
  g_strdelimit(p, "\\", '/');
  int fd = -1;
  gboolean rel = *p != '/' && !strstr(p, "../") && !(p[0] && p[1] == ':');
  if (rel) {
    char *f = g_build_filename(dir, p, NULL);
    fd = open_regular(f, len);
    g_free(f);
  }
  if (fd < 0) {
    char *b = g_path_get_basename(p), *f = g_build_filename(dir, b, NULL);
    if (strcmp(b, ".") && strcmp(b, "..") && strcmp(b, "/")) fd = open_regular(f, len);
    g_free(b);
    g_free(f);
  }
  g_free(p);
  return fd;
}

SlMedia *sl_media_from_file(const char *path, GError **error) {
  gint64 len;
  int fd = open_regular(path, &len);
  if (fd < 0) {
    char *b = g_filename_display_basename(path);
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, _("Файл «%s» нельзя прочитать"), b);
    g_free(b);
    return NULL;
  }
  SlMedia *m = sl_media_new(TRUE);
  m->fd = fd;
  return m;
}

static void fail(SlPlayer *p, const char *why) {
  p->state = SL_PL_ERROR;
  p->playing = p->waiting = FALSE;
  g_free(p->problem);
  p->problem = g_strdup(why);
  if (p->fn) p->fn(p, SL_PLE_ERROR, p->data);
}

static gboolean fail_idle(gpointer d) {
  SlPlayer *p = d;
  p->idle = 0;
  char *why = p->problem;
  p->problem = NULL;
  fail(p, why);
  g_free(why);
  return G_SOURCE_REMOVE;
}

#ifdef OD_HAVE_MEDIA
typedef struct {
  int ref;
  void *p;
  gsize len;
#ifdef G_OS_WIN32
  HANDLE h;
#endif
} Map;

static void map_unref(gpointer d) {
  Map *m = d;
  if (--m->ref) return;
#ifdef G_OS_WIN32
  UnmapViewOfFile(m->p);
  CloseHandle(m->h);
#else
  munmap(m->p, m->len);
#endif
  g_free(m);
}

#ifdef OD_MEDIA_PIPES
typedef struct {
  GSubprocess *sp;
  GOutputStream *to;
  GInputStream *from;
  GCancellable *stop;
  OdMediaMsg in;
  int file;
  char *pid;
  int depth;
  gboolean reading, dead;
} Link;
#endif

static char *helper_path(void) {
  const char *env = g_getenv("OD_MEDIA_HELPER");
  if (env) return g_strdup(env);
  static const char *const at[] = {"docs-media", "src/media/docs-media", "../lib/docs/docs-media", "../libexec/docs/docs-media", NULL};
  return od_beside_self(at, TRUE);
}

static void say(SlPlayer *p, int op, int a, int b, double v) {
  OdMediaMsg m = {op, a, b, 0, v, 0};
#ifdef OD_MEDIA_PIPES
  Link *L = p->link;
  if (L && L->to && !L->dead) g_output_stream_write_all(L->to, &m, sizeof m, NULL, NULL, NULL);
#else
  if (p->fd >= 0) (void)!send(p->fd, &m, sizeof m, MSG_NOSIGNAL | MSG_DONTWAIT);
#endif
}

#if defined(OD_MEDIA_PIPES) && !defined(G_OS_WIN32)
static void new_buffer(SlPlayer *p, const OdMediaMsg *m, int fd) {
  Link *L = p->link;
  gsize len = (gsize)MAX(m->a, 0) * MAX(m->b, 0) * 4 * OD_MEDIA_SLOTS;
  if (m->a < 1 || m->b < 1 || m->a > 8192 || m->b > 8192 || !L->pid) return;
  char name[48];
  g_snprintf(name, sizeof name, "/docs-media-%s-%d", L->pid, m->c);
  int f = shm_open(name, O_RDONLY, 0);
  if (f < 0) return;
  shm_unlink(name);
  struct stat st;
  void *q = fstat(f, &st) == 0 && (gsize)st.st_size >= len ? mmap(NULL, len, PROT_READ, MAP_SHARED, f, 0) : MAP_FAILED;
  close(f);
  if (q == MAP_FAILED) return;
  if (p->map) map_unref(p->map);
  Map *mp = g_new(Map, 1);
  *mp = (Map){1, q, len};
  p->map = mp;
  p->gen = m->c;
  p->vw = m->a;
  p->vh = m->b;
  p->slot = -1;
}
#elif defined(OD_MEDIA_PIPES)
static void new_buffer(SlPlayer *p, const OdMediaMsg *m, int fd) {
  Link *L = p->link;
  gsize len = (gsize)MAX(m->a, 0) * MAX(m->b, 0) * 4 * OD_MEDIA_SLOTS;
  if (m->a < 1 || m->b < 1 || m->a > 8192 || m->b > 8192 || !L->pid) return;
  wchar_t name[64];
  _snwprintf(name, 64, L"Local\\docs-media-%hs-%d", L->pid, m->c);
  HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
  void *q = h ? MapViewOfFile(h, FILE_MAP_READ, 0, 0, len) : NULL;
  MEMORY_BASIC_INFORMATION mi;
  if (!q || !VirtualQuery(q, &mi, sizeof mi) || mi.RegionSize < len) {
    if (q) UnmapViewOfFile(q);
    if (h) CloseHandle(h);
    return;
  }
  if (p->map) map_unref(p->map);
  Map *mp = g_new(Map, 1);
  *mp = (Map){1, q, len, h};
  p->map = mp;
  p->gen = m->c;
  p->vw = m->a;
  p->vh = m->b;
  p->slot = -1;
}
#else
static void new_buffer(SlPlayer *p, const OdMediaMsg *m, int fd) {
  struct stat st;
  gsize len = (gsize)MAX(m->a, 0) * MAX(m->b, 0) * 4 * OD_MEDIA_SLOTS;
  if (m->a < 1 || m->b < 1 || m->a > 8192 || m->b > 8192 || fstat(fd, &st) < 0 || (gsize)st.st_size < len || !(fcntl(fd, F_GET_SEALS) & F_SEAL_SHRINK)) return;
  void *q = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, 0);
  if (q == MAP_FAILED) return;
  if (p->map) map_unref(p->map);
  Map *mp = g_new(Map, 1);
  *mp = (Map){1, q, len};
  p->map = mp;
  p->gen = m->c;
  p->vw = m->a;
  p->vh = m->b;
  p->slot = -1;
}
#endif

static void new_frame(SlPlayer *p, const OdMediaMsg *m) {
  static const cairo_user_data_key_t key;
  if (!p->map || m->c != p->gen || m->a < 0 || m->a >= OD_MEDIA_SLOTS) return;
  Map *mp = p->map;
  cairo_surface_t *s = cairo_image_surface_create_for_data((guchar *)mp->p + (gsize)p->vw * p->vh * 4 * m->a, CAIRO_FORMAT_RGB24, p->vw, p->vh, p->vw * 4);
  mp->ref++;
  cairo_surface_set_user_data(s, &key, mp, map_unref);
  if (p->frame) cairo_surface_destroy(p->frame);
  p->frame = s;
  if (p->slot >= 0 && p->slot != m->a) say(p, OD_M_FREE, p->slot, p->gen, 0);
  p->slot = m->a;
}

static int take(SlPlayer *p, const OdMediaMsg *mm, int got) {
  OdMediaMsg m = *mm;
  SlPlayerEvent ev = SL_PLE_STATE;
  switch (m.op) {
    case OD_M_INFO:
      p->state = SL_PL_READY;
      p->w = CLAMP(m.a, 0, 16384);
      p->h = CLAMP(m.b, 0, 16384);
      p->dur = isfinite(m.v) ? MAX(m.v, 0) : 0;
      p->sound = m.w > 0;
      ev = SL_PLE_INFO;
      break;
    case OD_M_BUFFER:
      new_buffer(p, &m, got);
      return -1;
    case OD_M_FRAME: new_frame(p, &m); ev = SL_PLE_FRAME; break;
    case OD_M_POS:
      p->pos = isfinite(m.v) ? MAX(m.v, 0) : 0;
      p->pos_at = g_get_monotonic_time();
      break;
    case OD_M_END:
      p->state = SL_PL_ENDED;
      p->playing = FALSE;
      p->pos = p->dur;
      ev = SL_PLE_END;
      break;
    case OD_M_STATS:
      p->shown = m.a;
      p->dropped = m.b;
      p->lag = m.v;
      return -1;
    case OD_M_ERROR:
      fail(p, m.a == 2 ? _("Для этого видео или звука нет декодера.") : _("Этот файл нельзя воспроизвести."));
      return -2;
  }
  return ev;
}

#ifndef OD_MEDIA_PIPES
static gboolean on_msg(gint fd, GIOCondition c, gpointer d) {
  SlPlayer *p = d;
  for (int k = 0; k < 16; k++) {
    OdMediaMsg m;
    struct iovec io = {&m, sizeof m};
    char cb[CMSG_SPACE(sizeof(int))];
    struct msghdr mh = {.msg_iov = &io, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb};
    ssize_t n = recvmsg(fd, &mh, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return G_SOURCE_CONTINUE;
    if (n != sizeof m) {
      p->watch = 0;
      close(p->fd);
      p->fd = -1;
      if (p->state != SL_PL_ERROR) fail(p, _("Проигрыватель остановился: файл повреждён."));
      return G_SOURCE_REMOVE;
    }
    int got = -1;
    for (struct cmsghdr *h = CMSG_FIRSTHDR(&mh); h; h = CMSG_NXTHDR(&mh, h))
      if (h->cmsg_level == SOL_SOCKET && h->cmsg_type == SCM_RIGHTS) memcpy(&got, CMSG_DATA(h), sizeof got);
    int ev = m.op == OD_M_BUFFER && got < 0 ? -1 : take(p, &m, got);
    if (got >= 0) close(got);
    if (ev == -2) return G_SOURCE_CONTINUE;
    if (p->fn && ev >= 0) {
      guint w = p->watch;
      p->fn(p, ev, p->data);
      if (g_source_is_destroyed(g_main_current_source())) return G_SOURCE_REMOVE;
      (void)w;
    }
  }
  return G_SOURCE_CONTINUE;
}

SlPlayer *sl_player_new(const char *pkg, const char *dir, SlMedia *m, int px_w, int px_h, SlPlayerFn fn, gpointer data) {
  SlPlayer *p = g_new0(SlPlayer, 1);
  p->media = sl_media_ref(m);
  p->fn = fn;
  p->data = data;
  p->fd = p->slot = -1;
  p->volume = 1;
  gint64 off = 0, len = 0;
  int file = -1;
  if (m->fd > 0) {
    struct stat st;
    file = fcntl(m->fd, F_DUPFD_CLOEXEC, 3);
    if (file >= 0 && fstat(file, &st) == 0) len = st.st_size;
  } else if (m->part && pkg) {
    int zip = open(pkg, O_RDONLY | O_CLOEXEC);
    if (zip >= 0 && zip_place(zip, m->part, &off, &len)) file = zip;
    else if (zip >= 0) {
      file = zip_unpack(zip, m->part, &len);
      close(zip);
    }
  } else if (!sl_media_remote(m)) file = open_linked(dir, m->url, &len);
  char *bin = helper_path();
  int sv[2] = {-1, -1};
  const char *why = file < 0 ? m->part ? _("Этот файл нельзя воспроизвести.") : _("Связанный файл не найден рядом с документом.") : !bin ? _("Проигрыватель не установлен.") : NULL;
  if (!why && socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) < 0) why = _("Этот файл нельзя воспроизвести.");
  if (!why) {
    char a[8][G_ASCII_DTOSTR_BUF_SIZE];
    g_snprintf(a[0], sizeof *a, "%" G_GINT64_FORMAT, off);
    g_snprintf(a[1], sizeof *a, "%" G_GINT64_FORMAT, len);
    g_ascii_dtostr(a[2], sizeof *a, m->start);
    g_ascii_dtostr(a[3], sizeof *a, m->end);
    g_ascii_dtostr(a[4], sizeof *a, m->fade_in);
    g_ascii_dtostr(a[5], sizeof *a, m->fade_out);
    g_snprintf(a[6], sizeof *a, "%d", px_w);
    g_snprintf(a[7], sizeof *a, "%d", px_h);
    GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | (g_getenv("OD_DEBUG_MEDIA") ? 0 : G_SUBPROCESS_FLAGS_STDERR_SILENCE));
    g_subprocess_launcher_take_fd(l, sv[1], 3);
    g_subprocess_launcher_take_fd(l, file, 4);
    file = -1;
    GSubprocess *sp = g_subprocess_launcher_spawn(l, NULL, bin, "3", "4", a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], NULL);
    g_object_unref(l);
    if (sp) {
      g_object_unref(sp);
      p->fd = sv[0];
      p->watch = g_unix_fd_add_full(G_PRIORITY_DEFAULT, p->fd, G_IO_IN | G_IO_HUP | G_IO_ERR, on_msg, p, NULL);
    } else {
      close(sv[0]);
      why = _("Проигрыватель не запустился.");
    }
  }
  if (file >= 0) close(file);
  g_free(bin);
  if (why) {
    p->problem = g_strdup(why);
    p->idle = g_idle_add(fail_idle, p);
  }
  return p;
}

void sl_player_free(SlPlayer *p) {
  if (!p) return;
  if (p->idle) g_source_remove(p->idle);
  if (p->watch) g_source_remove(p->watch);
  if (p->fd >= 0) close(p->fd);
  if (p->frame) cairo_surface_destroy(p->frame);
  if (p->map) map_unref(p->map);
  sl_media_unref(p->media);
  g_free(p->problem);
  g_free(p);
}

#else
static void player_destroy(SlPlayer *p) {
  Link *L = p->link;
  if (p->idle) g_source_remove(p->idle);
  if (L) {
    if (L->stop) { g_cancellable_cancel(L->stop); g_object_unref(L->stop); }
    if (L->sp) { g_subprocess_force_exit(L->sp); g_object_unref(L->sp); }
    od_mem_close(L->file);
    g_free(L->pid);
    g_free(L);
  }
  if (p->frame) cairo_surface_destroy(p->frame);
  if (p->map) map_unref(p->map);
  sl_media_unref(p->media);
  g_free(p->problem);
  g_free(p);
}

static void read_next(SlPlayer *p);

static void on_read(GObject *o, GAsyncResult *r, gpointer d) {
  SlPlayer *p = d;
  Link *L = p->link;
  gsize n = 0;
  gboolean ok = g_input_stream_read_all_finish(G_INPUT_STREAM(o), r, &n, NULL) && n == sizeof L->in;
  L->reading = FALSE;
  if (L->dead) { player_destroy(p); return; }
  int ev = -2;
  L->depth++;
  if (!ok) { if (p->state != SL_PL_ERROR) fail(p, _("Проигрыватель остановился: файл повреждён.")); }
  else {
    ev = take(p, &L->in, -1);
    if (ev >= 0 && p->fn) p->fn(p, ev, p->data);
  }
  L->depth--;
  if (L->dead) { player_destroy(p); return; }
  if (ok) read_next(p);
}

static void read_next(SlPlayer *p) {
  Link *L = p->link;
  L->reading = TRUE;
  g_input_stream_read_all_async(L->from, &L->in, sizeof L->in, G_PRIORITY_DEFAULT, L->stop, on_read, p);
}

static char *fd_path(int fd) {
  char *r = od_mem_path(fd);
  if (r || fd < 0) return r;
#ifdef __APPLE__
  char buf[PATH_MAX];
  return fcntl(fd, F_GETPATH, buf) == 0 ? g_strdup(buf) : NULL;
#else
  HANDLE h = (HANDLE)_get_osfhandle(fd);
  wchar_t *w = g_new(wchar_t, 32768), *s = w;
  DWORD n = h != INVALID_HANDLE_VALUE ? GetFinalPathNameByHandleW(h, w, 32768, FILE_NAME_NORMALIZED) : 0;
  if (n && n < 32768) {
    if (!wcsncmp(s, L"\\\\?\\UNC\\", 8)) { s += 6; *s = L'\\'; }
    else if (!wcsncmp(s, L"\\\\?\\", 4)) s += 4;
    r = g_utf16_to_utf8((gunichar2 *)s, -1, NULL, NULL, NULL);
  }
  g_free(w);
  return r;
#endif
}

SlPlayer *sl_player_new(const char *pkg, const char *dir, SlMedia *m, int px_w, int px_h, SlPlayerFn fn, gpointer data) {
  SlPlayer *p = g_new0(SlPlayer, 1);
  Link *L = g_new0(Link, 1);
  p->media = sl_media_ref(m);
  p->fn = fn;
  p->data = data;
  p->fd = p->slot = -1;
  p->volume = 1;
  p->link = L;
  L->file = -1;
  gint64 off = 0, len = 0;
  char *path = NULL;
  if (m->fd > 0) {
    struct stat st;
    path = fd_path(m->fd);
    if (fstat(m->fd, &st) == 0) len = st.st_size;
  } else if (m->part && pkg) {
    int zip = open(pkg, O_RDONLY | O_CLOEXEC);
    if (zip >= 0 && zip_place(zip, m->part, &off, &len)) path = g_strdup(pkg);
    else if (zip >= 0 && (L->file = zip_unpack(zip, m->part, &len)) >= 0) path = od_mem_path(L->file);
    if (zip >= 0) close(zip);
  } else if (!sl_media_remote(m)) {
    int fd = open_linked(dir, m->url, &len);
    path = fd_path(fd);
    if (fd >= 0) close(fd);
  }
  char *bin = helper_path();
  const char *why = !path ? m->part ? _("Этот файл нельзя воспроизвести.") : _("Связанный файл не найден рядом с документом.") : !bin ? _("Проигрыватель не установлен.") : NULL;
  if (!why) {
    char a[8][G_ASCII_DTOSTR_BUF_SIZE];
    g_snprintf(a[0], sizeof *a, "%" G_GINT64_FORMAT, off);
    g_snprintf(a[1], sizeof *a, "%" G_GINT64_FORMAT, len);
    g_ascii_dtostr(a[2], sizeof *a, m->start);
    g_ascii_dtostr(a[3], sizeof *a, m->end);
    g_ascii_dtostr(a[4], sizeof *a, m->fade_in);
    g_ascii_dtostr(a[5], sizeof *a, m->fade_out);
    g_snprintf(a[6], sizeof *a, "%d", px_w);
    g_snprintf(a[7], sizeof *a, "%d", px_h);
    GSubprocessFlags fl = G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | (g_getenv("OD_DEBUG_MEDIA") ? 0 : G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    L->sp = g_subprocess_new(fl, NULL, bin, "-", path, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], NULL);
    if (L->sp) {
      L->to = g_subprocess_get_stdin_pipe(L->sp);
      L->from = g_subprocess_get_stdout_pipe(L->sp);
      L->pid = g_strdup(g_subprocess_get_identifier(L->sp));
      L->stop = g_cancellable_new();
      read_next(p);
    } else why = _("Проигрыватель не запустился.");
  }
  g_free(path);
  g_free(bin);
  if (why) {
    p->problem = g_strdup(why);
    p->idle = g_idle_add(fail_idle, p);
  }
  return p;
}

void sl_player_free(SlPlayer *p) {
  if (!p) return;
  Link *L = p->link;
  if (L->reading || L->depth) {
    L->dead = TRUE;
    if (L->stop) g_cancellable_cancel(L->stop);
    if (p->idle) { g_source_remove(p->idle); p->idle = 0; }
    return;
  }
  player_destroy(p);
}
#endif

#else
static void say(SlPlayer *p, int op, int a, int b, double v) {}

SlPlayer *sl_player_new(const char *pkg, const char *dir, SlMedia *m, int px_w, int px_h, SlPlayerFn fn, gpointer data) {
  SlPlayer *p = g_new0(SlPlayer, 1);
  p->media = sl_media_ref(m);
  p->fn = fn;
  p->data = data;
  p->fd = p->slot = -1;
  p->volume = 1;
  p->problem = g_strdup(_("Проигрыватель не установлен."));
  p->idle = g_idle_add(fail_idle, p);
  return p;
}

void sl_player_free(SlPlayer *p) {
  if (!p) return;
  if (p->idle) g_source_remove(p->idle);
  if (p->frame) cairo_surface_destroy(p->frame);
  sl_media_unref(p->media);
  g_free(p->problem);
  g_free(p);
}
#endif

double sl_player_pos(SlPlayer *p) {
  double t = p->pos;
  if (p->playing && p->pos_at && p->state == SL_PL_READY) t += CLAMP((g_get_monotonic_time() - p->pos_at) / 1e6, 0, .6);
  return p->dur > 0 ? MIN(t, p->dur) : t;
}

void sl_player_play(SlPlayer *p, gboolean on) {
  if (p->state == SL_PL_ERROR || p->playing == on) return;
  if (on && p->state == SL_PL_ENDED) { sl_player_seek(p, 0); p->state = SL_PL_READY; }
  else p->pos = sl_player_pos(p);
  p->pos_at = 0;
  p->playing = on;
  say(p, on ? OD_M_PLAY : OD_M_PAUSE, 0, 0, 0);
}

void sl_player_seek(SlPlayer *p, double t) {
  t = CLAMP(t, 0, p->dur > 0 ? p->dur : 1e9);
  if (p->state == SL_PL_ENDED) p->state = SL_PL_READY;
  p->pos = t;
  p->pos_at = 0;
  say(p, OD_M_SEEK, 0, 0, t);
}

void sl_player_volume(SlPlayer *p, double v, gboolean muted) {
  p->volume = CLAMP(v, 0, 1);
  p->muted = muted;
  say(p, OD_M_VOLUME, 0, 0, muted ? 0 : p->volume);
}

void sl_player_loop(SlPlayer *p, gboolean on) {
  p->loop = on;
  say(p, OD_M_LOOP, on, 0, 0);
}

void sl_player_size(SlPlayer *p, int px_w, int px_h) { say(p, OD_M_SIZE, px_w, px_h, 0); }

void sl_film_paint(cairo_t *cr, cairo_surface_t *frame, const SlShape *s, double k) {
  double w = s->w * k, h = s->h * k, cl = s->crop_l, ct = s->crop_t, fw = 1 - cl - s->crop_r, fh = 1 - ct - s->crop_b;
  int sw = cairo_image_surface_get_width(frame), sh = cairo_image_surface_get_height(frame);
  if (w <= 0 || h <= 0 || sw < 1 || sh < 1) return;
  if (fw <= .02 || fh <= .02 || cl < 0 || ct < 0) { cl = ct = 0; fw = fh = 1; }
  cairo_save(cr);
  cairo_translate(cr, (s->x + s->w / 2) * k, (s->y + s->h / 2) * k);
  if (s->rot != 0) cairo_rotate(cr, s->rot * G_PI / 180);
  if (s->flip_h || s->flip_v) cairo_scale(cr, s->flip_h ? -1 : 1, s->flip_v ? -1 : 1);
  cairo_translate(cr, -w / 2, -h / 2);
  double e = s->rot == 0 ? 0 : .5;
  cairo_new_path(cr);
  if (s->prst && strcmp(s->prst, "rect")) { cairo_save(cr); cairo_scale(cr, k, k); sl_shape_path(cr, s, s->w, s->h); cairo_restore(cr); }
  else if (e == 0) {
    double x = 0, y = 0;
    cairo_user_to_device(cr, &x, &y);
    double ox = round(x) - x, oy = round(y) - y;
    cairo_translate(cr, ox, oy);
    cairo_rectangle(cr, 0, 0, round(w), round(h));
    w = round(w);
    h = round(h);
  } else cairo_rectangle(cr, 0, 0, w, h);
  cairo_clip(cr);
  double sx = w / fw / sw, sy = h / fh / sh;
  if (fabs(sx - 1) < .004) sx = 1;
  if (fabs(sy - 1) < .004) sy = 1;
  cairo_scale(cr, sx, sy);
  cairo_set_source_surface(cr, frame, -cl * sw, -ct * sh);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
  cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
  cairo_paint(cr);
  cairo_restore(cr);
}

static void pill(cairo_t *cr, double x, double y, double w, double h, double r) {
  r = MIN(r, MIN(w, h) / 2);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
}

static void tri(cairo_t *cr, double cx, double cy, double r) {
  cairo_save(cr);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_set_line_width(cr, r * .34);
  cairo_move_to(cr, cx - r * .5, cy - r * .72);
  cairo_line_to(cr, cx + r * .78, cy);
  cairo_line_to(cr, cx - r * .5, cy + r * .72);
  cairo_close_path(cr);
  cairo_fill_preserve(cr);
  cairo_stroke(cr);
  cairo_restore(cr);
}

void sl_play_button(cairo_t *cr, double cx, double cy, double r, gboolean hover, double alpha) {
  cairo_new_path(cr);
  cairo_arc(cr, cx, cy, r, 0, 2 * G_PI);
  cairo_set_source_rgba(cr, 0, 0, 0, alpha * (hover ? 1 : .82));
  cairo_fill_preserve(cr);
  cairo_set_source_rgba(cr, 1, 1, 1, alpha * (hover ? 1 : .55));
  cairo_set_line_width(cr, MAX(1, r / 16));
  cairo_stroke(cr);
  cairo_set_source_rgba(cr, 1, 1, 1, alpha);
  tri(cr, cx + r * .04, cy, r * .42);
}

typedef struct { double x, y, w, h, play_x, seek_x, seek_w, time_x, mute_x, vol_x, vol_w; } Bar;

static Bar bar_of(SlPlayer *p, double x, double y, double w, double h) {
  Bar b = {0};
  const double bh = 40;
  b.w = CLAMP(w - 16, 120, 720);
  b.h = bh;
  b.x = x + (w - b.w) / 2;
  b.y = h >= 110 ? y + h - bh - 8 : y + h + 8;
  double l = b.x + 44, r = b.x + b.w - 12;
  if (p->sound || p->state == SL_PL_LOADING) {
    if (b.w >= 360) { b.vol_w = 64; b.vol_x = r - b.vol_w - 4; r = b.vol_x - 6; }
    if (b.w >= 170) { b.mute_x = r - 28; r = b.mute_x - 6; }
  }
  if (b.w >= 250) { b.time_x = r - 86; r = b.time_x - 8; }
  b.seek_x = l;
  b.seek_w = MAX(r - l, 20);
  return b;
}

static void slider(cairo_t *cr, double x, double cy, double w, double f, gboolean hover, double a) {
  double hh = hover ? 5 : 3;
  pill(cr, x, cy - hh / 2, w, hh, hh / 2);
  cairo_set_source_rgba(cr, 1, 1, 1, .28 * a);
  cairo_fill(cr);
  if (f > 0) {
    pill(cr, x, cy - hh / 2, MAX(w * f, hh), hh, hh / 2);
    cairo_set_source_rgba(cr, 1, 1, 1, a);
    cairo_fill(cr);
  }
  cairo_arc(cr, x + w * f, cy, hover ? 7 : 5, 0, 2 * G_PI);
  cairo_set_source_rgba(cr, 1, 1, 1, a);
  cairo_fill(cr);
}

static void speaker(cairo_t *cr, double cx, double cy, gboolean off, double vol, double a) {
  cairo_save(cr);
  cairo_set_source_rgba(cr, 1, 1, 1, a);
  cairo_set_line_width(cr, 1.8);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_translate(cr, cx - 10, cy - 10);
  cairo_move_to(cr, 2, 7.5);
  cairo_line_to(cr, 5, 7.5);
  cairo_line_to(cr, 9, 4);
  cairo_line_to(cr, 9, 16);
  cairo_line_to(cr, 5, 12.5);
  cairo_line_to(cr, 2, 12.5);
  cairo_close_path(cr);
  cairo_stroke(cr);
  if (off) {
    cairo_move_to(cr, 13, 8); cairo_line_to(cr, 17.5, 12.5);
    cairo_move_to(cr, 17.5, 8); cairo_line_to(cr, 13, 12.5);
  } else {
    cairo_new_sub_path(cr);
    cairo_arc(cr, 9.5, 10, 4, -.7, .7);
    if (vol > .5) { cairo_new_sub_path(cr); cairo_arc(cr, 9.5, 10, 7.5, -.75, .75); }
  }
  cairo_stroke(cr);
  cairo_restore(cr);
}

static void clock_text(char *o, gsize n, double t) {
  int s = (int)CLAMP(t, 0, 359999);
  if (s >= 3600) g_snprintf(o, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
  else g_snprintf(o, n, "%d:%02d", s / 60, s % 60);
}

void sl_bar_draw(cairo_t *cr, SlPlayer *p, double x, double y, double w, double h, SlBarPart hover, double a) {
  if (a <= 0) return;
  Bar b = bar_of(p, x, y, w, h);
  double cy = b.y + b.h / 2;
  cairo_save(cr);
  pill(cr, b.x, b.y, b.w, b.h, 12);
  cairo_set_source_rgba(cr, 0, 0, 0, a);
  cairo_fill_preserve(cr);
  cairo_set_source_rgba(cr, 1, 1, 1, .16 * a);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  if (hover == SL_BAR_PLAY) {
    pill(cr, b.x + 5, b.y + 5, 30, 30, 8);
    cairo_set_source_rgba(cr, 1, 1, 1, .14 * a);
    cairo_fill(cr);
  }
  cairo_set_source_rgba(cr, 1, 1, 1, a);
  if (p->playing) {
    pill(cr, b.x + 14, cy - 7, 4, 14, 1.2);
    pill(cr, b.x + 22, cy - 7, 4, 14, 1.2);
    cairo_fill(cr);
  } else tri(cr, b.x + 20, cy, 8.5);
  PangoLayout *l = pango_cairo_create_layout(cr);
  PangoFontDescription *fd = pango_font_description_from_string("sans 600 12px");
  PangoAttrList *at = pango_attr_list_new();
  pango_attr_list_insert(at, pango_attr_font_features_new("tnum"));
  pango_layout_set_attributes(l, at);
  pango_attr_list_unref(at);
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  int lw, lh;
  if (p->state == SL_PL_ERROR) {
    pango_layout_set_text(l, p->problem ? p->problem : "", -1);
    pango_layout_set_width(l, (int)(b.w - 56) * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    pango_layout_get_pixel_size(l, &lw, &lh);
    cairo_move_to(cr, b.seek_x, cy - lh / 2.0);
    pango_cairo_show_layout(cr, l);
  } else {
    double pos = sl_player_pos(p);
    slider(cr, b.seek_x, cy, b.seek_w, p->dur > 0 ? CLAMP(pos / p->dur, 0, 1) : 0, hover == SL_BAR_SEEK, a);
    if (b.time_x) {
      char s1[16], s2[16], s[40];
      clock_text(s1, sizeof s1, pos);
      clock_text(s2, sizeof s2, p->dur);
      g_snprintf(s, sizeof s, p->dur > 0 ? "%s / %s" : "%s", s1, s2);
      pango_layout_set_text(l, s, -1);
      pango_layout_get_pixel_size(l, &lw, &lh);
      cairo_set_source_rgba(cr, 1, 1, 1, .85 * a);
      cairo_move_to(cr, b.time_x + (86 - lw) / 2.0, cy - lh / 2.0);
      pango_cairo_show_layout(cr, l);
    }
    if (b.mute_x) {
      if (hover == SL_BAR_MUTE) {
        pill(cr, b.mute_x - 1, b.y + 5, 30, 30, 8);
        cairo_set_source_rgba(cr, 1, 1, 1, .14 * a);
        cairo_fill(cr);
      }
      speaker(cr, b.mute_x + 14, cy, p->muted || p->volume <= 0, p->volume, a);
    }
    if (b.vol_w) slider(cr, b.vol_x, cy, b.vol_w, p->muted ? 0 : p->volume, hover == SL_BAR_VOLUME, a);
  }
  g_object_unref(l);
  cairo_restore(cr);
}

SlBarPart sl_bar_hit(SlPlayer *p, double x, double y, double w, double h, double mx, double my, double *frac) {
  Bar b = bar_of(p, x, y, w, h);
  *frac = 0;
  if (my < b.y || my > b.y + b.h || mx < b.x || mx > b.x + b.w) return SL_BAR_NONE;
  if (mx < b.x + 38) return SL_BAR_PLAY;
  if (b.vol_w && mx >= b.vol_x - 5) { *frac = CLAMP((mx - b.vol_x) / b.vol_w, 0, 1); return SL_BAR_VOLUME; }
  if (b.mute_x && mx >= b.mute_x - 3) return mx < b.mute_x + 32 ? SL_BAR_MUTE : SL_BAR_NONE;
  *frac = CLAMP((mx - b.seek_x) / b.seek_w, 0, 1);
  return mx < b.seek_x + b.seek_w + 8 ? SL_BAR_SEEK : SL_BAR_NONE;
}

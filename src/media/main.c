#define _GNU_SOURCE
#include "proto.h"
#include <errno.h>
#include <fcntl.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/time.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include <libavutil/cpu.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32) || defined(__APPLE__)
#define OD_MEDIA_PIPES 1
#endif
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <shellapi.h>
#else
#define _read read
#define _write write
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <sys/resource.h>
#endif
#ifdef __linux__
#define OD_MEDIA_PULSE 1
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <pulse/pulseaudio.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#else
#include "ma.h"
#endif

#define RATE 48000
#define RING (RATE / 2)
#define MAX_BYTES (24 << 20)

#undef MIN
#undef MAX
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(x, a, b) ((x) < (a) ? (a) : (x) > (b) ? (b) : (x))

typedef struct Pkt { AVPacket *p; int serial; struct Pkt *next; } Pkt;
typedef struct { Pkt *first, *last; int n; int64_t bytes; } Queue;

#ifndef OD_MEDIA_PIPES
static int sock;
#endif
static struct {
#ifdef _WIN32
  HANDLE fd;
#else
  int fd;
#endif
  int64_t off, len, pos;
} file;
static double t_start, t_end;
static double fade_in, fade_out;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static Queue vq, aq;
static AVFormatContext *fmt;
static AVCodecContext *vdec, *adec;
static int vi = -1, ai = -1, serial;
static int quit, playing, looping, eof_in;
static int v_done = 1, a_done = 1;
static double seek_to = -1;

static int out_w, out_h, want_w, want_h, rot, gen;
#ifdef _WIN32
static HANDLE mem_map;
#elif defined(OD_MEDIA_PIPES)
static char mem_name[32];
#else
static int mem_fd = -1;
#endif
static uint8_t *mem;
static size_t mem_len;
enum { S_FREE, S_FILL, S_READY, S_SHOWN };
static struct { int state, serial; double pts; } slot[OD_MEDIA_SLOTS];

#ifdef OD_MEDIA_PULSE
static pa_threaded_mainloop *pa;
static pa_context *pctx;
static pa_stream *pst;
#else
static ma_device dev;
static void *pst;
static double dev_latency;
#endif
static int16_t ring[RING * 2];
static int ring_r, ring_n, ring_serial;
static double ring_pts;
static double heard_pts;
static double taken_at;
static int deaf;
static _Atomic double volume = 1;

static double clk_base, clk_at, clk_play;
static int shown, dropped;
static double worst;

#ifdef OD_MEDIA_PIPES
static pthread_mutex_t ev_mu = PTHREAD_MUTEX_INITIALIZER, out_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ev_cv = PTHREAD_COND_INITIALIZER;
static OdMediaMsg inq[64];
static int inq_n, ev_set, in_gone;

static void wake(void) {
  pthread_mutex_lock(&ev_mu);
  ev_set = 1;
  pthread_cond_signal(&ev_cv);
  pthread_mutex_unlock(&ev_mu);
}

static int read_full(int fd, void *buf, int n) {
  for (int got = 0; got < n;) {
    int r = _read(fd, (char *)buf + got, (unsigned)(n - got));
    if (r <= 0) return 0;
    got += r;
  }
  return 1;
}

static void *reader_thread(void *u) {
  for (;;) {
    OdMediaMsg m;
    int ok = read_full(0, &m, sizeof m);
    pthread_mutex_lock(&ev_mu);
    while (ok && inq_n == 64) pthread_cond_wait(&ev_cv, &ev_mu);
    if (ok) inq[inq_n++] = m;
    else in_gone = 1;
    ev_set = 1;
    pthread_cond_broadcast(&ev_cv);
    pthread_mutex_unlock(&ev_mu);
    if (!ok) return NULL;
  }
}
#else
static int wake_fd;
static void wake(void) { if (write(wake_fd, "", 1) < 0) {} }
#endif

static double now(void) { return av_gettime_relative() / 1e6; }

static void out(int op, int a, int b, int c, double v, double w) {
  OdMediaMsg m = {op, a, b, c, v, w};
#ifdef OD_MEDIA_PIPES
  pthread_mutex_lock(&out_mu);
  int ok = _write(1, &m, sizeof m) == (int)sizeof m;
  pthread_mutex_unlock(&out_mu);
  if (!ok) _exit(0);
#else
  if (send(sock, &m, sizeof m, MSG_NOSIGNAL) < 0 && errno != EAGAIN) _exit(0);
#endif
}

static int file_read(void *u, uint8_t *buf, int n) {
  if (file.pos >= file.len) return AVERROR_EOF;
#ifdef _WIN32
  int64_t at = file.off + file.pos;
  OVERLAPPED ov = {0};
  ov.Offset = (DWORD)at;
  ov.OffsetHigh = (DWORD)(at >> 32);
  DWORD got = 0;
  if (!ReadFile(file.fd, buf, (DWORD)MIN((int64_t)n, file.len - file.pos), &got, &ov) && GetLastError() != ERROR_HANDLE_EOF) return AVERROR(EIO);
  int64_t r = got;
  if (r <= 0) return AVERROR_EOF;
#else
  ssize_t r = pread(file.fd, buf, (size_t)MIN((int64_t)n, file.len - file.pos), file.off + file.pos);
  if (r <= 0) return r < 0 ? AVERROR(errno) : AVERROR_EOF;
#endif
  file.pos += r;
  return (int)r;
}

static int64_t file_seek(void *u, int64_t to, int whence) {
  whence &= ~AVSEEK_FORCE;
  if (whence == AVSEEK_SIZE) return file.len;
  if (whence == SEEK_CUR) to += file.pos;
  else if (whence == SEEK_END) to += file.len;
  if (to < 0) return AVERROR(EINVAL);
  return file.pos = MIN(to, file.len);
}

static int no_open(AVFormatContext *s, AVIOContext **pb, const char *url, int flags, AVDictionary **o) { return AVERROR(EPERM); }

static void lock_down(void) {
#ifdef __linux__
  prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
  struct rlimit none = {0, 0}, heap = {(rlim_t)3 << 30, (rlim_t)3 << 30};
  setrlimit(RLIMIT_CORE, &none);
#ifndef __SANITIZE_ADDRESS__
  setrlimit(RLIMIT_DATA, &heap);
#else
  (void)heap;
#endif
#if defined(__x86_64__) || defined(__aarch64__)
  static const int deny[] = {
#ifdef SYS_open
    SYS_open, SYS_creat, SYS_fork, SYS_vfork, SYS_unlink, SYS_rename,
#endif
    SYS_openat, SYS_openat2, SYS_execve, SYS_execveat, SYS_socket, SYS_connect, SYS_bind, SYS_listen, SYS_accept, SYS_accept4, SYS_ptrace, SYS_kill, SYS_tkill,
    SYS_unlinkat, SYS_renameat, SYS_renameat2, SYS_mount, SYS_process_vm_readv, SYS_process_vm_writev, SYS_add_key, SYS_keyctl, SYS_bpf, SYS_perf_event_open, SYS_unshare,
    SYS_setns, SYS_io_uring_setup, SYS_userfaultfd,
  };
  enum { N = sizeof deny / sizeof *deny };
  struct sock_filter f[N * 2 + 4];
  int k = 0;
#ifdef __x86_64__
  const unsigned arch = AUDIT_ARCH_X86_64;
#else
  const unsigned arch = AUDIT_ARCH_AARCH64;
#endif
  f[k++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch));
  f[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, arch, 0, N * 2);
  f[k++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr));
  for (int i = 0; i < N; i++) {
    f[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned)deny[i], 0, 1);
    f[k++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM);
  }
  f[k++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
  struct sock_fprog prog = {(unsigned short)k, f};
  if (syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &prog) != 0) prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog, 0, 0);
#endif
#elif defined(__APPLE__)
  struct rlimit none = {0, 0};
  setrlimit(RLIMIT_CORE, &none);
#endif
}

static void q_put(Queue *q, AVPacket *p) {
  Pkt *k = calloc(1, sizeof *k);
  if (!k) { av_packet_free(&p); return; }
  k->p = p;
  k->serial = serial;
  if (q->last) q->last->next = k; else q->first = k;
  q->last = k;
  q->n++;
  q->bytes += p ? p->size : 0;
}

static void q_clear(Queue *q) {
  while (q->first) {
    Pkt *k = q->first;
    q->first = k->next;
    av_packet_free(&k->p);
    free(k);
  }
  *q = (Queue){0};
}

static int q_get(Queue *q, Pkt *o) {
  pthread_mutex_lock(&mu);
  while (!quit && !q->first) pthread_cond_wait(&cv, &mu);
  if (quit) { pthread_mutex_unlock(&mu); return 0; }
  Pkt *k = q->first;
  q->first = k->next;
  if (!q->first) q->last = NULL;
  q->n--;
  q->bytes -= k->p ? k->p->size : 0;
  *o = *k;
  free(k);
  pthread_cond_broadcast(&cv);
  pthread_mutex_unlock(&mu);
  return 1;
}

static double first_ts(void) { return fmt->start_time != AV_NOPTS_VALUE ? fmt->start_time / (double)AV_TIME_BASE : 0; }

static void *demux_thread(void *u) {
  for (;;) {
    pthread_mutex_lock(&mu);
    for (;;) {
      if (quit) { pthread_mutex_unlock(&mu); return NULL; }
      if (seek_to >= 0) break;
      int full = vq.bytes + aq.bytes > MAX_BYTES || ((vi < 0 || vq.n > 40) && (ai < 0 || aq.n > 60)) || vq.n + aq.n > 4000;
      if (!eof_in && !full) break;
      pthread_cond_wait(&cv, &mu);
    }
    double to = seek_to;
    seek_to = -1;
    if (to >= 0) {
      eof_in = 0;
      pthread_mutex_unlock(&mu);
      int64_t ts = (int64_t)((to + first_ts()) * AV_TIME_BASE);
      if (avformat_seek_file(fmt, -1, INT64_MIN, ts, ts, 0) < 0) avformat_seek_file(fmt, -1, INT64_MIN, ts, INT64_MAX, AVSEEK_FLAG_ANY);
      continue;
    }
    int s = serial;
    pthread_mutex_unlock(&mu);
    AVPacket *p = av_packet_alloc();
    int r = p ? av_read_frame(fmt, p) : AVERROR(ENOMEM);
    pthread_mutex_lock(&mu);
    if (s != serial) { av_packet_free(&p); pthread_mutex_unlock(&mu); continue; }
    double tm = r >= 0 && p->pts != AV_NOPTS_VALUE ? p->pts * av_q2d(fmt->streams[p->stream_index]->time_base) - first_ts() : 0;
    if (r < 0 || (p->stream_index == (vi >= 0 ? vi : ai) && t_end > 0 && tm > t_end + 1)) {
      av_packet_free(&p);
      eof_in = 1;
      if (vi >= 0) q_put(&vq, NULL);
      if (ai >= 0) q_put(&aq, NULL);
    } else if (p->stream_index == vi) q_put(&vq, p);
    else if (p->stream_index == ai) q_put(&aq, p);
    else av_packet_free(&p);
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&mu);
  }
}

#ifdef OD_MEDIA_PULSE
static double audio_clock(void) {
  pa_usec_t l = 0;
  int neg = 0;
  if (!pst || pa_stream_get_latency(pst, &l, &neg) < 0) return NAN;
  return heard_pts - (neg ? 0 : l / 1e6);
}
static void snd_lock(void) { if (pa) pa_threaded_mainloop_lock(pa); }
static void snd_unlock(void) { if (pa) pa_threaded_mainloop_unlock(pa); }
#else
static double audio_clock(void) {
  if (!pst || taken_at <= 0) return NAN;
  return heard_pts - dev_latency + MIN(now() - taken_at, dev_latency);
}
static void snd_lock(void) {}
static void snd_unlock(void) {}
#endif

static int sound_leads(void) { return pst && !deaf && ai >= 0 && !a_done; }

static double clock_now(void) {
  double t;
  snd_lock();
  pthread_mutex_lock(&mu);
  if (!playing) t = clk_base;
  else if (sound_leads() && ring_serial == serial) {
    double a = audio_clock(), w = clk_base + now() - clk_at;
    if (!isfinite(a)) t = w;
    else if (fabs(a - w) > .08) { clk_base = a; clk_at = now(); t = a; }
    else { clk_base += (a - w) * .05; t = clk_base + now() - clk_at; }
  } else t = clk_base + now() - clk_at;
  pthread_mutex_unlock(&mu);
  snd_unlock();
  return t;
}

#ifdef _WIN32
static int new_memory(int w, int h) {
  size_t len = (size_t)w * h * 4 * OD_MEDIA_SLOTS;
  wchar_t name[64];
  _snwprintf(name, 64, L"Local\\docs-media-%lu-%d", (unsigned long)GetCurrentProcessId(), gen + 1);
  HANDLE hm = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, (DWORD)((uint64_t)len >> 32), (DWORD)len, name);
  uint8_t *m = hm ? MapViewOfFile(hm, FILE_MAP_WRITE, 0, 0, len) : NULL;
  if (!m) { if (hm) CloseHandle(hm); return 0; }
  if (mem) UnmapViewOfFile(mem);
  if (mem_map) CloseHandle(mem_map);
  mem = m;
  mem_len = len;
  mem_map = hm;
  out_w = w;
  out_h = h;
  gen++;
  for (int i = 0; i < OD_MEDIA_SLOTS; i++) slot[i].state = S_FREE;
  out(OD_M_BUFFER, w, h, gen, 0, 0);
  return 1;
}
#elif defined(OD_MEDIA_PIPES)
static int new_memory(int w, int h) {
  size_t len = (size_t)w * h * 4 * OD_MEDIA_SLOTS;
  char name[32];
  snprintf(name, sizeof name, "/docs-media-%d-%d", (int)getpid(), gen + 1);
  shm_unlink(name);
  int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
  if (fd < 0) return 0;
  uint8_t *m = ftruncate(fd, (off_t)len) == 0 ? mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
  close(fd);
  if (m == MAP_FAILED) { shm_unlink(name); return 0; }
  if (mem) munmap(mem, mem_len);
  if (mem_name[0]) shm_unlink(mem_name);
  snprintf(mem_name, sizeof mem_name, "%s", name);
  mem = m;
  mem_len = len;
  out_w = w;
  out_h = h;
  gen++;
  for (int i = 0; i < OD_MEDIA_SLOTS; i++) slot[i].state = S_FREE;
  out(OD_M_BUFFER, w, h, gen, 0, 0);
  return 1;
}

static void forget_name(void) { if (mem_name[0]) shm_unlink(mem_name); }
#else
static int new_memory(int w, int h) {
  size_t len = (size_t)w * h * 4 * OD_MEDIA_SLOTS;
  int fd = (int)memfd_create("od-frames", MFD_CLOEXEC | MFD_ALLOW_SEALING);
  if (fd < 0 || ftruncate(fd, (off_t)len) < 0 || fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW) < 0) return 0;
  uint8_t *m = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (m == MAP_FAILED) { close(fd); return 0; }
  if (mem) munmap(mem, mem_len);
  if (mem_fd >= 0) close(mem_fd);
  mem = m;
  mem_len = len;
  mem_fd = fd;
  out_w = w;
  out_h = h;
  gen++;
  for (int i = 0; i < OD_MEDIA_SLOTS; i++) slot[i].state = S_FREE;
  OdMediaMsg msg = {OD_M_BUFFER, w, h, gen, 0, 0};
  struct iovec io = {&msg, sizeof msg};
  char c[CMSG_SPACE(sizeof(int))] = {0};
  struct msghdr mh = {.msg_iov = &io, .msg_iovlen = 1, .msg_control = c, .msg_controllen = sizeof c};
  struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
  cm->cmsg_level = SOL_SOCKET;
  cm->cmsg_type = SCM_RIGHTS;
  cm->cmsg_len = CMSG_LEN(sizeof(int));
  memcpy(CMSG_DATA(cm), &fd, sizeof fd);
  if (sendmsg(sock, &mh, MSG_NOSIGNAL) < 0) _exit(0);
  return 1;
}
#endif

static void turn(const uint8_t *src, int ss, uint8_t *dst, int ds, int w, int h) {
  for (int y = 0; y < h; y++) {
    uint32_t *d = (uint32_t *)(dst + (size_t)y * ds);
    for (int x = 0; x < w; x++) {
      int sx = rot == 90 ? y : rot == 180 ? w - 1 - x : h - 1 - y, sy = rot == 90 ? w - 1 - x : rot == 180 ? h - 1 - y : x;
      d[x] = ((const uint32_t *)(src + (size_t)sy * ss))[sx];
    }
  }
}

static struct SwsContext *sws;
static int sws_key[6];
static uint8_t *tmp_pic;
static size_t tmp_len;

static void convert(const AVFrame *f, uint8_t *dst) {
  int w = rot == 90 || rot == 270 ? out_h : out_w, h = rot == 90 || rot == 270 ? out_w : out_h;
  int key[6] = {f->width, f->height, f->format, w, h, f->colorspace * 4 + f->color_range};
  if (!sws || memcmp(key, sws_key, sizeof key)) {
    sws_freeContext(sws);
    sws = sws_alloc_context();
    if (!sws) return;
    int same = f->width == w && f->height == h;
    av_opt_set_int(sws, "srcw", f->width, 0);
    av_opt_set_int(sws, "srch", f->height, 0);
    av_opt_set_int(sws, "src_format", f->format, 0);
    av_opt_set_int(sws, "dstw", w, 0);
    av_opt_set_int(sws, "dsth", h, 0);
    av_opt_set_int(sws, "dst_format", AV_PIX_FMT_BGR0, 0);
    av_opt_set_int(sws, "sws_flags", same ? SWS_POINT : SWS_BILINEAR, 0);
    av_opt_set_int(sws, "threads", 4, 0);
    const int *co = sws_getCoefficients(f->colorspace != AVCOL_SPC_UNSPECIFIED ? f->colorspace : f->height >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601);
    if (sws_init_context(sws, NULL, NULL) < 0) { sws_freeContext(sws); sws = NULL; return; }
    sws_setColorspaceDetails(sws, co, f->color_range == AVCOL_RANGE_JPEG, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);
    memcpy(sws_key, key, sizeof key);
  }
  int st = w * 4;
  uint8_t *to = dst;
  if (rot) {
    size_t len = (size_t)st * h;
    if (len > tmp_len) { free(tmp_pic); tmp_pic = malloc(len + 64); tmp_len = tmp_pic ? len : 0; }
    if (!tmp_pic) return;
    to = tmp_pic;
  }
  uint8_t *d[4] = {to};
  int ds[4] = {st};
  sws_scale(sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, d, ds);
  if (rot) turn(to, st, dst, out_w * 4, out_w, out_h);
}

static void fit(int sw, int sh, int *w, int *h) {
  *w = CLAMP(want_w > 0 ? want_w : sw, 16, 3840) & ~1;
  *h = CLAMP(want_h > 0 ? want_h : sh, 16, 2160) & ~1;
}

static void *video_thread(void *u) {
  AVFrame *f = av_frame_alloc();
  Pkt k;
  int cur = -1;
  double skip_until = 0, frame_len = 1 / 25.0;
  AVRational fr = fmt->streams[vi]->avg_frame_rate, tb = fmt->streams[vi]->time_base;
  if (fr.num > 0 && fr.den > 0) frame_len = av_q2d(av_inv_q(fr));
  double guess = 0;
  while (q_get(&vq, &k)) {
    if (k.serial != serial) { av_packet_free(&k.p); continue; }
    if (k.serial != cur) {
      avcodec_flush_buffers(vdec);
      cur = k.serial;
      pthread_mutex_lock(&mu);
      skip_until = guess = clk_base;
      pthread_mutex_unlock(&mu);
    }
    int r = avcodec_send_packet(vdec, k.p), end = !k.p;
    av_packet_free(&k.p);
    (void)r;
    while (avcodec_receive_frame(vdec, f) >= 0) {
      int64_t ts = f->best_effort_timestamp;
      double pts = ts != AV_NOPTS_VALUE ? ts * av_q2d(tb) - first_ts() : guess;
      guess = pts + frame_len;
      if (t_end > 0 && pts > t_end) continue;
      if (pts + frame_len * .9 < skip_until) continue;
      pthread_mutex_lock(&mu);
      int s = -1, w, h;
      fit(rot % 180 ? f->height : f->width, rot % 180 ? f->width : f->height, &w, &h);
      for (;;) {
        if (quit || serial != cur) break;
        if ((w != out_w || h != out_h) && !new_memory(w, h)) { quit = 1; break; }
        for (int i = 0; i < OD_MEDIA_SLOTS && s < 0; i++) if (slot[i].state == S_FREE) s = i;
        if (s >= 0) break;
        pthread_cond_wait(&cv, &mu);
        fit(rot % 180 ? f->height : f->width, rot % 180 ? f->width : f->height, &w, &h);
      }
      double lag = playing ? clk_base + now() - clk_at - pts : 0;
      int late = s >= 0 && lag > MAX(frame_len * 2, .06);
      vdec->skip_frame = lag > .4 ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
      if (late && dropped % 8 != 7) { dropped++; s = -1; }
      if (s < 0) { if (serial == cur && !late) { pthread_mutex_unlock(&mu); break; } pthread_mutex_unlock(&mu); continue; }
      slot[s].state = S_FILL;
      slot[s].serial = cur;
      slot[s].pts = pts;
      uint8_t *dst = mem + (size_t)s * out_w * out_h * 4;
      pthread_mutex_unlock(&mu);
      convert(f, dst);
      pthread_mutex_lock(&mu);
      if (slot[s].state == S_FILL) slot[s].state = S_READY;
      pthread_cond_broadcast(&cv);
      pthread_mutex_unlock(&mu);
      wake();
    }
    if (end) {
      pthread_mutex_lock(&mu);
      if (serial == cur) v_done = 1;
      pthread_mutex_unlock(&mu);
      wake();
    }
  }
  av_frame_free(&f);
  return NULL;
}

static void fill(int16_t *o, int want) {
  int got = 0;
  pthread_mutex_lock(&mu);
  double v = volume, len = (t_end > 0 ? t_end : 1e18);
  v = v * v * v > 0 ? v * v : 0;
  if (playing) while (got < want && ring_n > 0) {
    double g = v, p = ring_pts;
    if (fade_in > 0 && p - t_start < fade_in) g *= CLAMP((p - t_start) / fade_in, 0, 1);
    if (fade_out > 0 && len - p < fade_out) g *= CLAMP((len - p) / fade_out, 0, 1);
    int run = MIN(MIN(want - got, ring_n), RATE / 200);
    run = MIN(run, RING - ring_r);
    for (int i = 0; i < run * 2; i++) o[got * 2 + i] = (int16_t)(ring[ring_r * 2 + i] * g);
    ring_r = (ring_r + run) % RING;
    ring_n -= run;
    got += run;
    ring_pts += run / (double)RATE;
  }
  heard_pts = ring_pts;
  taken_at = now();
  pthread_cond_broadcast(&cv);
  pthread_mutex_unlock(&mu);
  memset(o + got * 2, 0, (size_t)(want - got) * 4);
}

#ifdef OD_MEDIA_PULSE
static void pa_write_cb(pa_stream *s, size_t bytes, void *u) {
  while (bytes > 0) {
    void *buf = NULL;
    size_t n = bytes;
    if (pa_stream_begin_write(s, &buf, &n) < 0 || !buf) return;
    int want = (int)(n / 4);
    fill(buf, want);
    pa_stream_write(s, buf, (size_t)want * 4, NULL, 0, PA_SEEK_RELATIVE);
    bytes -= MIN(bytes, (size_t)want * 4);
    if (!want) return;
  }
}

static void pa_state_cb(pa_context *c, void *u) { pa_threaded_mainloop_signal(pa, 0); }

static void sound_connect(void) {
  pa = pa_threaded_mainloop_new();
  if (!pa) return;
  pctx = pa_context_new(pa_threaded_mainloop_get_api(pa), "Docs");
  pa_context_set_state_callback(pctx, pa_state_cb, NULL);
  int ok = pctx && pa_context_connect(pctx, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) >= 0 && pa_threaded_mainloop_start(pa) >= 0;
  if (ok) {
    pa_threaded_mainloop_lock(pa);
    for (;;) {
      pa_context_state_t s = pa_context_get_state(pctx);
      if (s == PA_CONTEXT_READY) break;
      if (!PA_CONTEXT_IS_GOOD(s)) { ok = 0; break; }
      pa_threaded_mainloop_wait(pa);
    }
    pa_threaded_mainloop_unlock(pa);
  }
  if (!ok) {
    pa_threaded_mainloop_stop(pa);
    if (pctx) pa_context_unref(pctx);
    pa_threaded_mainloop_free(pa);
    pa = NULL;
    pctx = NULL;
  }
}

static void pst_state_cb(pa_stream *s, void *u) {
  if (pa_stream_get_state(s) != PA_STREAM_READY || !playing) return;
  pa_operation *o = pa_stream_cork(s, 0, NULL, NULL);
  if (o) pa_operation_unref(o);
}

static void sound_open(void) {
  if (!pa) return;
  pa_sample_spec ss = {PA_SAMPLE_S16NE, RATE, 2};
  pa_buffer_attr ba = {(uint32_t)-1, RATE * 4 / 10, 0 , RATE * 4 / 50, (uint32_t)-1};
  pa_threaded_mainloop_lock(pa);
  pa_proplist *pl = pa_proplist_new();
  pa_proplist_sets(pl, PA_PROP_MEDIA_ROLE, "video");
  pst = pa_stream_new_with_proplist(pctx, "Docs", &ss, NULL, pl);
  pa_proplist_free(pl);
  if (pst) {
    pa_stream_set_write_callback(pst, pa_write_cb, NULL);
    pa_stream_set_state_callback(pst, pst_state_cb, NULL);
    if (pa_stream_connect_playback(pst, NULL, &ba, PA_STREAM_START_CORKED | PA_STREAM_AUTO_TIMING_UPDATE | PA_STREAM_INTERPOLATE_TIMING | PA_STREAM_ADJUST_LATENCY, NULL, NULL) < 0) {
      pa_stream_unref(pst);
      pst = NULL;
    }
  }
  pa_threaded_mainloop_unlock(pa);
}
#else
static void ma_cb(ma_device *d, void *o, const void *in, ma_uint32 n) { fill(o, (int)n); }

static void sound_connect(void) {}

static void sound_open(void) {
  ma_device_config c = ma_device_config_init(ma_device_type_playback);
  c.playback.format = ma_format_s16;
  c.playback.channels = 2;
  c.sampleRate = RATE;
  c.dataCallback = ma_cb;
  c.periodSizeInMilliseconds = 20;
  c.noPreSilencedOutputBuffer = MA_TRUE;
  if (ma_device_init(NULL, &c, &dev) != MA_SUCCESS) return;
  dev_latency = dev.playback.internalPeriodSizeInFrames * (double)MAX(dev.playback.internalPeriods, 1) / MAX(dev.playback.internalSampleRate, 1);
  dev_latency = CLAMP(dev_latency, .005, .5);
  pst = &dev;
}
#endif

static void wait_taken(void) {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  ts.tv_nsec += 200000000;
  if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
  pthread_cond_timedwait(&cv, &mu, &ts);
  if (playing && ring_n > 0 && now() - MAX(taken_at, clk_play) > 2) { deaf = 1; ring_n = 0; }
}

static void *audio_thread(void *u) {
  AVFrame *f = av_frame_alloc();
  SwrContext *swr = NULL;
  int key[3] = {0};
  Pkt k;
  int cur = -1;
  double from = 0, next = 0;
  AVRational tb = fmt->streams[ai]->time_base;
  int16_t *buf = NULL;
  int buf_n = 0;
  while (q_get(&aq, &k)) {
    if (k.serial != serial) { av_packet_free(&k.p); continue; }
    if (k.serial != cur) {
      avcodec_flush_buffers(adec);
      cur = k.serial;
      pthread_mutex_lock(&mu);
      from = next = clk_base;
      pthread_mutex_unlock(&mu);
    }
    int end = !k.p;
    avcodec_send_packet(adec, k.p);
    av_packet_free(&k.p);
    while (avcodec_receive_frame(adec, f) >= 0) {
      int nk[3] = {f->sample_rate, f->format, f->ch_layout.nb_channels};
      if (!swr || memcmp(key, nk, sizeof nk)) {
        swr_free(&swr);
        AVChannelLayout st = AV_CHANNEL_LAYOUT_STEREO;
        if (swr_alloc_set_opts2(&swr, &st, AV_SAMPLE_FMT_S16, RATE, &f->ch_layout, f->format, f->sample_rate, 0, NULL) < 0 || swr_init(swr) < 0) { swr_free(&swr); continue; }
        memcpy(key, nk, sizeof nk);
      }
      double pts = f->pts != AV_NOPTS_VALUE ? f->pts * av_q2d(tb) - first_ts() : next;
      int cap = (int)av_rescale_rnd(swr_get_delay(swr, f->sample_rate) + f->nb_samples, RATE, f->sample_rate, AV_ROUND_UP) + 64;
      if (cap > buf_n) { int16_t *nb = realloc(buf, (size_t)cap * 4); if (!nb) continue; buf = nb; buf_n = cap; }
      uint8_t *o = (uint8_t *)buf;
      int n = swr_convert(swr, &o, cap, (const uint8_t **)f->extended_data, f->nb_samples), at = 0;
      if (n <= 0) continue;
      next = pts + n / (double)RATE;
      if (pts < from) at = MIN(n, (int)((from - pts) * RATE));
      if (t_end > 0 && next > t_end) n = CLAMP((int)((t_end - pts) * RATE), at, n);
      pthread_mutex_lock(&mu);
      while (at < n && !quit && serial == cur) {
        if (!pst || deaf) {
          double c = playing ? clk_base + now() - clk_at : clk_base;
          if (pts > c + .3 && !playing) { pthread_cond_wait(&cv, &mu); continue; }
          if (pts > c + .3) { struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_nsec += 50000000; if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; } pthread_cond_timedwait(&cv, &mu, &ts); continue; }
          break;
        }
        if (ring_n == RING) { wait_taken(); continue; }
        if (ring_serial != cur) { ring_serial = cur; ring_n = 0; }
        if (!ring_n) ring_pts = pts + at / (double)RATE;
        int w = (ring_r + ring_n) % RING, m = MIN(MIN(n - at, RING - ring_n), RING - w);
        memcpy(ring + w * 2, buf + at * 2, (size_t)m * 4);
        ring_n += m;
        at += m;
      }
      pthread_mutex_unlock(&mu);
    }
    if (end) {
      pthread_mutex_lock(&mu);
      while (!quit && serial == cur && pst && !deaf && ring_n > 0 && ring_serial == cur) wait_taken();
      if (serial == cur) {
        if (!pst || !a_done) { double c = clk_base + now() - clk_at; if (playing) { clk_base = c; clk_at = now(); } }
        a_done = 1;
      }
      pthread_mutex_unlock(&mu);
    }
  }
  return NULL;
}

static void cork(int on) {
  if (!pst) return;
#ifndef OD_MEDIA_PULSE
  if (on) ma_device_stop(&dev);
  else ma_device_start(&dev);
  return;
#else
  pa_threaded_mainloop_lock(pa);
  pa_operation *o = pa_stream_cork(pst, on, NULL, NULL);
  if (o) pa_operation_unref(o);
  pa_threaded_mainloop_unlock(pa);
#endif
}

static void do_seek(double t) {
  t = CLAMP(t, t_start, t_end > 0 ? MAX(t_end - .05, t_start) : 1e9);
#ifdef OD_MEDIA_PULSE
  if (pst) {
    pa_threaded_mainloop_lock(pa);
    pa_operation *o = pa_stream_flush(pst, NULL, NULL);
    if (o) pa_operation_unref(o);
    pa_threaded_mainloop_unlock(pa);
  }
#endif
  pthread_mutex_lock(&mu);
  serial++;
  seek_to = t;
  q_clear(&vq);
  q_clear(&aq);
  for (int i = 0; i < OD_MEDIA_SLOTS; i++) if (slot[i].state == S_READY || slot[i].state == S_FILL) slot[i].state = slot[i].state == S_READY ? S_FREE : S_SHOWN;
  ring_n = 0;
  ring_serial = -1;
  ring_pts = heard_pts = t;
  clk_base = t;
  clk_at = now();
  v_done = vi < 0;
  a_done = ai < 0;
  eof_in = 0;
  pthread_cond_broadcast(&cv);
  pthread_mutex_unlock(&mu);
}

static int open_decoder(int i, AVCodecContext **out_ctx) {
  const AVCodec *c = avcodec_find_decoder(fmt->streams[i]->codecpar->codec_id);
  AVCodecContext *x = c ? avcodec_alloc_context3(c) : NULL;
  if (!x) return 0;
  avcodec_parameters_to_context(x, fmt->streams[i]->codecpar);
  x->pkt_timebase = fmt->streams[i]->time_base;
#ifdef _WIN32
  x->thread_count = CLAMP(av_cpu_count() / 2, 1, 6);
#else
  x->thread_count = CLAMP((int)sysconf(_SC_NPROCESSORS_ONLN) / 2, 1, 6);
#endif
  x->max_pixels = 8192LL * 8192;
  if (avcodec_open2(x, c, NULL) < 0) { avcodec_free_context(&x); return 0; }
  *out_ctx = x;
  return 1;
}

static int start_file(void) {
  AVIOContext *io = avio_alloc_context(av_malloc(65536), 65536, 0, NULL, file_read, NULL, file_seek);
  fmt = avformat_alloc_context();
  if (!io || !fmt) return 1;
  fmt->pb = io;
  fmt->io_open = no_open;
  fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
  AVDictionary *o = NULL;
  av_dict_set(&o, "format_whitelist", "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,avi,asf,mp3,wav,ogg,flac,aac,mpeg,mpegts,mpegvideo,flv,aiff,au,amr,w64,caf,ac3,m4v,h264,hevc,dv,gif", 0);
  int r = avformat_open_input(&fmt, NULL, NULL, &o);
  av_dict_free(&o);
  if (r < 0 || avformat_find_stream_info(fmt, NULL) < 0) return 1;
  vi = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
  if (vi >= 0 && (fmt->streams[vi]->disposition & AV_DISPOSITION_ATTACHED_PIC)) vi = -1;
  ai = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, vi, NULL, 0);
  int had = vi >= 0 || ai >= 0;
  if (vi >= 0 && !open_decoder(vi, &vdec)) vi = -1;
  if (ai >= 0 && !open_decoder(ai, &adec)) ai = -1;
  if (vi < 0 && ai < 0) return had ? 2 : 1;
  for (unsigned i = 0; i < fmt->nb_streams; i++) if ((int)i != vi && (int)i != ai) fmt->streams[i]->discard = AVDISCARD_ALL;
  if (vi >= 0) {
    const AVCodecParameters *cp = fmt->streams[vi]->codecpar;
    const AVPacketSideData *sd = av_packet_side_data_get(cp->coded_side_data, cp->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (sd && sd->size >= 36) { double a = -av_display_rotation_get((const int32_t *)sd->data); if (isfinite(a)) rot = ((int)lround(a / 90) * 90 % 360 + 360) % 360; }
  }
  double dur = fmt->duration != AV_NOPTS_VALUE ? fmt->duration / (double)AV_TIME_BASE : 0;
  if (t_end > 0 && dur > t_end + t_start) t_end = dur - t_end; else t_end = 0;
  if (t_start > 0 && dur > 0 && t_start >= dur) t_start = 0;
  int w = 0, h = 0;
  if (vi >= 0) {
    AVRational sar = av_guess_sample_aspect_ratio(fmt, fmt->streams[vi], NULL);
    w = vdec->width;
    h = vdec->height;
    if (sar.num > 0 && sar.den > 0 && sar.num != sar.den) w = (int)(w * av_q2d(sar));
    if (rot % 180) { int t = w; w = h; h = t; }
  }
  out(OD_M_INFO, w, h, 0, MAX((t_end > 0 ? t_end : dur) - t_start, 0), ai >= 0);
  return 0;
}

static void set_playing(int on) {
  if (playing == on) return;
  double t = clock_now();
  pthread_mutex_lock(&mu);
  clk_base = t;
  clk_at = now();
  clk_play = clk_at;
  playing = on;
  pthread_cond_broadcast(&cv);
  pthread_mutex_unlock(&mu);
  cork(!on);
  out(OD_M_POS, on, 0, 0, t - t_start, 0);
}

static void handle(OdMediaMsg m) {
    switch (m.op) {
      case OD_M_PLAY: set_playing(1); break;
      case OD_M_PAUSE: set_playing(0); break;
      case OD_M_SEEK: if (isfinite(m.v)) do_seek(t_start + MAX(m.v, 0)); out(OD_M_POS, playing, 0, 0, MAX(m.v, 0), 0); break;
      case OD_M_VOLUME: if (isfinite(m.v)) volume = CLAMP(m.v, 0, 1); break;
      case OD_M_LOOP: looping = m.a; break;
      case OD_M_SIZE:
        pthread_mutex_lock(&mu);
        want_w = m.a;
        want_h = m.b;
        pthread_cond_broadcast(&cv);
        pthread_mutex_unlock(&mu);
        break;
      case OD_M_FREE:
        pthread_mutex_lock(&mu);
        if (m.b == gen && m.a >= 0 && m.a < OD_MEDIA_SLOTS && slot[m.a].state == S_SHOWN) slot[m.a].state = S_FREE;
        pthread_cond_broadcast(&cv);
        pthread_mutex_unlock(&mu);
        break;
    }
}

static int control(void) {
#ifdef OD_MEDIA_PIPES
  for (;;) {
    pthread_mutex_lock(&ev_mu);
    if (!inq_n) { int gone = in_gone; pthread_mutex_unlock(&ev_mu); return !gone; }
    OdMediaMsg m = inq[0];
    memmove(inq, inq + 1, (size_t)--inq_n * sizeof m);
    pthread_cond_broadcast(&ev_cv);
    pthread_mutex_unlock(&ev_mu);
    handle(m);
  }
#else
  for (;;) {
    OdMediaMsg m;
    ssize_t n = recv(sock, &m, sizeof m, MSG_DONTWAIT);
    if (n < 0) return errno == EAGAIN || errno == EINTR;
    if (n == 0) return 0;
    if (n != sizeof m) continue;
    handle(m);
  }
#endif
}

int main(int argc, char **argv) {
  if (argc != 11) return 2;
#ifdef _WIN32
  _setmode(0, _O_BINARY);
  _setmode(1, _O_BINARY);
  int wn = 0;
  wchar_t **wa = CommandLineToArgvW(GetCommandLineW(), &wn);
  file.fd = wa && wn == 11 ? CreateFileW(wa[2], GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL) : INVALID_HANDLE_VALUE;
  if (wa) LocalFree(wa);
#elif defined(OD_MEDIA_PIPES)
  signal(SIGPIPE, SIG_IGN);
  atexit(forget_name);
  file.fd = open(argv[2], O_RDONLY | O_CLOEXEC);
#else
#ifdef __linux__
  prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
  signal(SIGPIPE, SIG_IGN);
  sock = atoi(argv[1]);
  file.fd = atoi(argv[2]);
#endif
  file.off = atoll(argv[3]);
  file.len = atoll(argv[4]);
  t_start = strtod(argv[5], NULL);
  t_end = strtod(argv[6], NULL);
  fade_in = strtod(argv[7], NULL);
  fade_out = strtod(argv[8], NULL);
  want_w = atoi(argv[9]);
  want_h = atoi(argv[10]);
  av_log_set_level(AV_LOG_QUIET);
#ifdef OD_MEDIA_PIPES
  pthread_t rt;
  pthread_create(&rt, NULL, reader_thread, NULL);
#else
  int ev[2];
  if (pipe2(ev, O_NONBLOCK | O_CLOEXEC) < 0) return 1;
  wake_fd = ev[1];
#endif
  sound_connect();
  lock_down();
#ifdef OD_MEDIA_PIPES
#ifdef _WIN32
  int err = file.fd == INVALID_HANDLE_VALUE ? 1 : start_file();
#else
  int err = file.fd < 0 ? 1 : start_file();
#endif
  if (err) { out(OD_M_ERROR, err, 0, 0, 0, 0); return 0; }
#else
  int err = start_file();
  if (err) {
    out(OD_M_ERROR, err, 0, 0, 0, 0);
    struct pollfd p = {sock, POLLIN, 0};
    poll(&p, 1, 2000);
    return 0;
  }
#endif
  if (ai >= 0) sound_open();
  do_seek(t_start);
  pthread_t th;
  pthread_create(&th, NULL, demux_thread, NULL);
  if (vi >= 0) pthread_create(&th, NULL, video_thread, NULL);
  if (ai >= 0) pthread_create(&th, NULL, audio_thread, NULL);
  double told = 0;
  int ended = 0, first_serial = -1;
  for (;;) {
    double t = clock_now(), wait = .1;
    pthread_mutex_lock(&mu);
    if (quit) { pthread_mutex_unlock(&mu); return 0; }
    int best = -1, next = -1;
    for (int i = 0; i < OD_MEDIA_SLOTS; i++) {
      if (slot[i].state != S_READY) continue;
      if (slot[i].serial != serial) { slot[i].state = S_FREE; pthread_cond_broadcast(&cv); continue; }
      int due = slot[i].pts <= t + .002 || (first_serial != serial);
      if (first_serial != serial) { if (best < 0 || slot[i].pts < slot[best].pts) best = i; }
      else if (due) {
        if (best >= 0) { int old = slot[i].pts > slot[best].pts ? best : i; if (old == best) best = i; slot[old].state = S_FREE; dropped++; pthread_cond_broadcast(&cv); }
        else best = i;
      } else if (next < 0 || slot[i].pts < slot[next].pts) next = i;
    }
    double off = 0;
    int bg = gen;
    if (best >= 0) {
      slot[best].state = S_SHOWN;
      off = t - slot[best].pts;
      if (first_serial == serial && playing && off > worst) worst = off;
      first_serial = serial;
      shown++;
    }
    if (next >= 0 && playing) wait = CLAMP(slot[next].pts - t, 0.001, .1);
    double bp = best >= 0 ? slot[best].pts : 0;
    int busy = best >= 0;
    for (int i = 0; i < OD_MEDIA_SLOTS; i++) busy |= slot[i].state == S_READY || slot[i].state == S_FILL;
    int over = playing && v_done && a_done && !busy && eof_in;
    if (t_end > 0 && playing && t >= t_end + .3) over = 1;
    pthread_mutex_unlock(&mu);
    if (best >= 0) out(OD_M_FRAME, best, 0, bg, bp - t_start, 0);
    if (over && !ended) {
      if (looping) { do_seek(t_start); out(OD_M_POS, 1, 0, 0, 0, 0); }
      else {
        ended = 1;
        set_playing(0);
        out(OD_M_STATS, shown, dropped, 0, worst, 0);
        out(OD_M_END, 0, 0, 0, t - t_start, 0);
      }
    }
    if (playing) ended = 0;
    if (playing && now() - told > .25) { told = now(); out(OD_M_POS, 1, 0, 0, t - t_start, 0); }
#ifdef OD_MEDIA_PIPES
    pthread_mutex_lock(&ev_mu);
    if (!ev_set) {
      if (playing) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += (long)(wait * 1e9);
        if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&ev_cv, &ev_mu, &ts);
      } else pthread_cond_wait(&ev_cv, &ev_mu);
    }
    ev_set = 0;
    pthread_mutex_unlock(&ev_mu);
    if (!control()) return 0;
#else
    struct pollfd p[2] = {{sock, POLLIN, 0}, {ev[0], POLLIN, 0}};
    struct timespec ts = {0, (long)(wait * 1e9)};
    ppoll(p, 2, playing ? &ts : NULL, NULL);
    if (p[1].revents & POLLIN) { char b[256]; while (read(ev[0], b, sizeof b) > 0) {} }
    if ((p[0].revents & (POLLIN | POLLHUP)) && !control()) return 0;
#endif
  }
}

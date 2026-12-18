#pragma once
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <sys/types.h>

#undef O_CLOEXEC
#define O_CLOEXEC (_O_NOINHERIT | _O_BINARY)
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#ifndef O_NONBLOCK
#define O_NONBLOCK 0
#endif
#ifndef O_NOCTTY
#define O_NOCTTY 0
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif

#include <stdlib.h>
#include <string.h>
#include <time.h>

static inline struct tm *localtime_r(const time_t *t, struct tm *out) { return localtime_s(out, t) ? NULL : out; }
static inline struct tm *gmtime_r(const time_t *t, struct tm *out) { return gmtime_s(out, t) ? NULL : out; }
static inline char *realpath(const char *path, char *out) { return _fullpath(out, path, 4096); }
static inline char *strcasestr(const char *hay, const char *needle) {
  size_t n = strlen(needle);
  for (; *hay; hay++) if (!_strnicmp(hay, needle, n)) return (char *)hay;
  return n ? NULL : (char *)hay;
}
static inline void *memmem(const void *hay, size_t n, const void *needle, size_t k) {
  const char *h = hay;
  if (!k) return (void *)hay;
  for (size_t i = 0; i + k <= n; i++) if (h[i] == *(const char *)needle && !memcmp(h + i, needle, k)) return (void *)(h + i);
  return NULL;
}
#include <stdio.h>
static inline long long getline(char **line, size_t *cap, FILE *f) {
  size_t n = 0;
  int c;
  while ((c = fgetc(f)) != EOF) {
    if (n + 2 > *cap) { size_t m = *cap ? *cap * 2 : 128; char *p = realloc(*line, m); if (!p) return -1; *line = p; *cap = m; }
    (*line)[n++] = (char)c;
    if (c == '\n') break;
  }
  if (!n) return -1;
  (*line)[n] = 0;
  return (long long)n;
}
#ifndef CMPLX
#define CMPLX(x, y) __builtin_complex((double)(x), (double)(y))
#endif

#define LOCK_SH 1
#define LOCK_EX 2
#define LOCK_NB 4
#define LOCK_UN 8
int flock(int fd, int op);
long long od_pread(int fd, void *buf, size_t len, long long at);
long long od_pwrite(int fd, const void *buf, size_t len, long long at);
#define pread(fd, buf, len, at) od_pread(fd, buf, len, at)
#define pwrite(fd, buf, len, at) od_pwrite(fd, buf, len, at)

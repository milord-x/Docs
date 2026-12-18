#pragma once
#include <glib.h>

void od_platform_init(void);

char *od_self_exe(void);
char *od_beside_self(const char *const *rel, gboolean exe);

int       od_mem_new(const char *name);
int       od_mem_copy(const char *path);
int       od_mem_hold(const char *path);
char     *od_mem_path(int fd);
int       od_mem_fd(const char *path);
void      od_mem_close(int fd);
gboolean  od_mem_in_memory(void);

gboolean od_write_all(int fd, const void *data, gsize len);
gssize od_pread(int fd, void *buf, gsize len, gint64 at);
gssize od_pwrite(int fd, const void *buf, gsize len, gint64 at);

void od_heap_tune(void);
void od_heap_trim(void);
void od_no_dumps(void);
void od_limit_self(gint64 memory, int seconds, gboolean low);
#include <gio/gio.h>
gboolean od_child_crashed(GSubprocess *p);
#include <glib/gstdio.h>
gint64 od_stat_stamp(const GStatBuf *st);

int od_system_dark(void);

void od_platform_gtk_ready(void);

const char *od_key_word(const char *word);
char *od_keys_text(const char *keys);

void od_restart_self(char **argv);

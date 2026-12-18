#include "confine.h"
#include "ai/folder.h"
#include "ai/aidoc.h"
#include "i18n.h"
#include "shell.h"
#include "ui.h"
#include "util.h"
#include <errno.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform/platform.h"
#include <unistd.h>
#include <utime.h>

#define MAX_FILES   4000
#define MAX_DEPTH   10
#define MAX_SIZE    ((gint64)150 << 20)
#define MAX_TEXT    (6 << 20)
#define WORKERS     2
#define FILE_TIME   40
#define WAIT_TIME   90
#define MAGIC       "docs-text 2"

typedef enum { S_WAIT, S_OK, S_EMPTY, S_LOCKED, S_FAILED } State;
static const char *const state_names[] = {"wait", "ok", "empty", "locked", "failed"};

typedef struct {
  grefcount refs;
  int id;
  char *path, *rel, *cache;
  gint64 time, size;
  State state;
  gboolean gone, queued;
} File;

static File *file_ref(File *f) { g_ref_count_inc(&f->refs); return f; }
static void file_unref(gpointer p) {
  File *f = p;
  if (!g_ref_count_dec(&f->refs)) return;
  g_free(f->path); g_free(f->rel); g_free(f->cache);
  g_free(f);
}

static char *cache_of(const char *path) {
  char *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, path, -1), *n = g_strconcat(sum, ".txt", NULL);
  char *r = g_build_filename(g_get_user_cache_dir(), "docs", "text", n, NULL);
  g_free(sum); g_free(n);
  return r;
}

static gboolean stat_of(const char *path, gint64 *time, gint64 *size) {
  GStatBuf st;
  if (g_stat(path, &st) || !S_ISREG(st.st_mode)) return FALSE;
  *time = od_stat_stamp(&st) / 1000;
  *size = st.st_size;
  return TRUE;
}

static State cached(const char *cache, gint64 time, gint64 size) {
  char line[128], st[16] = "", magic[32];
  long long t, n;
  FILE *f = fopen(cache, "re");
  State r = S_WAIT;
  if (!f) return r;
  g_snprintf(magic, sizeof magic, "%s ", MAGIC);
  if (fgets(line, sizeof line, f) && g_str_has_prefix(line, magic) && sscanf(line + strlen(magic), "%lld %lld %15s", &t, &n, st) == 3 && t == time && n == size)
    for (guint i = S_OK; i < G_N_ELEMENTS(state_names); i++) if (!strcmp(st, state_names[i])) r = i;
  fclose(f);
  return r;
}

static void keep(const char *cache, const char *path, gint64 time, gint64 size, State s, const char *text) {
  char *dir = g_path_get_dirname(cache);
  GString *o = g_string_new(NULL);
  g_string_printf(o, "%s %lld %lld %s\n%s\n", MAGIC, (long long)time, (long long)size, state_names[s], path);
  if (text) g_string_append(o, text);
  g_mkdir_with_parents(dir, 0700);
  g_file_set_contents_full(cache, o->str, o->len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
  g_string_free(o, TRUE);
  g_free(dir);
}

typedef enum { M_WORD, M_TEXT, M_PAGES, M_SLIDES, M_SHEET } Mode;

typedef struct { GString *out, *cur; char *sheet; char col[8]; Mode mode; GRegex *look, *formula; } Norm;

static void emit(Norm *n, const char *at, const char *text) {
  while (*text == ' ' || *text == '\t') text++;
  if (*text) g_string_append_printf(n->out, "%s\t%s\n", at, text);
}

static gsize digits(const char *s) { gsize n = 0; while (g_ascii_isdigit(s[n])) n++; return n; }

static void take(Norm *n, char *l) {
  g_strchomp(l);
  if (!*l || g_str_has_prefix(l, "… ") || g_str_has_prefix(l, "{\"}")) return;
  char a[64];
  gsize k;
  switch (n->mode) {
  case M_TEXT:
    if (*l == 'L' && (k = digits(l + 1)) && l[k + 1] == '\t') { l[k + 1] = 0; emit(n, l, l + k + 2); }
    return;
  case M_PAGES:
    if (*l == '[' && l[1] == 'P' && (k = digits(l + 2)) && !strcmp(l + 2 + k, "]")) { l[k + 2] = 0; g_string_assign(n->cur, l + 1); return; }
    if (!g_str_has_prefix(l, "(no text on this page")) emit(n, n->cur->str, l);
    return;
  case M_SLIDES: {
    char *s = l;
    while (*s == ' ') s++;
    if (*s == 'S' && (k = digits(s + 1))) {
      gsize e = 1 + k;
      while (s[e] == '.' && s[e + 1]) { e++; while (g_ascii_isalnum(s[e])) e++; }
      if (s[e] == ' ' || s[e] == ':' || !s[e]) {
        gboolean slide = e == 1 + k;
        char *rest = s[e] ? s + e + 1 : s + e;
        s[e] = 0;
        g_string_assign(n->cur, s);
        if (slide) return;
        char *t = g_regex_replace(n->look, rest, -1, 0, "", 0, NULL);
        char *c = strstr(t, ": ");
        emit(n, s, c ? c + 2 : g_str_has_suffix(t, ":") ? "" : t);
        g_free(t);
        return;
      }
    }
    if (n->cur->len) emit(n, n->cur->str, s);
    return;
  }
  case M_SHEET: {
    if (g_str_has_prefix(l, "row | ")) { gsize e = strcspn(l + 6, " "); g_strlcpy(n->col, l + 6, MIN(sizeof n->col, e + 1)); return; }
    if (g_str_has_prefix(l, "header (row") || g_str_has_prefix(l, "computed over") || g_str_has_prefix(l, n->sheet)) return;
    char *t = g_regex_replace(n->formula, l, -1, 0, "", 0, NULL), *s = t;
    if ((k = digits(s)) && (s[k] == ' ')) {
      char *bar = strstr(s, "| ");
      s[k] = 0;
      g_snprintf(a, sizeof a, "!%s%s", *n->col ? n->col : "A", s);
      char *at = g_strconcat(n->sheet, a, NULL);
      if (bar) emit(n, at, bar + 2);
      g_free(at);
    } else if (g_ascii_isupper(*s)) {
      k = strcspn(s, ":");
      if (k < 12 && s[k]) { s[k] = 0; char *at = g_strconcat(n->sheet, "!", s, NULL); emit(n, at, s + k + 1); g_free(at); }
    }
    g_free(t);
    return;
  }
  case M_WORD:
    if (*l == 'B' && (k = digits(l + 1)) && (l[k + 1] == ' ' || l[k + 1] == '.')) {
      gsize e = k + 1;
      while (l[e] && l[e] != ' ') e++;
      char *rest = l[e] ? l + e + 1 : l + e;
      l[e] = 0;
      g_string_assign(n->cur, l);
      if (!g_str_has_prefix(rest, "table, ")) emit(n, l, rest);
      return;
    }
    if (*l == 'R' && (k = digits(l + 1)) && l[k + 1] == ':' && n->cur->len) {
      l[k + 1] = 0;
      char *at = g_strconcat(n->cur->str, ".", l, NULL);
      emit(n, at, l + k + 2);
      g_free(at);
      return;
    }
    if (n->cur->len) emit(n, n->cur->str, l);
  }
}

static char *text_of(OdDoc *d);
char *od_folder_text(OdDoc *d) { return text_of(d); }

static char *text_of(OdDoc *d) {
  Norm n = {.out = g_string_new(NULL), .cur = g_string_new(NULL)};
  n.look = g_regex_new("\\[x [^\\]]*\\]|\\b[0-9.]+pt\\b|#[0-9a-f]{6}\\b", G_REGEX_OPTIMIZE, 0, NULL);
  n.formula = g_regex_new(" \\{(=[^{}]*|\")\\}", G_REGEX_OPTIMIZE, 0, NULL);
  char **parts = d->ai->parts ? d->ai->parts(d) : g_strsplit("", " ", 1), *none[] = {"", NULL}, **p = parts && *parts ? parts : none;
  gboolean first = TRUE;
  for (; *p && n.out->len < MAX_TEXT; p++) {
    char *at = g_strdup(*p), *last = NULL;
    n.sheet = *p;
    n.col[0] = 0;
    for (int round = 0; at && round < 4000 && n.out->len < MAX_TEXT; round++) {
      char *t = d->ai->read(d, *at ? at : NULL, 1 << 20, NULL);
      g_free(last);
      last = at;
      at = NULL;
      if (!t) break;
      if (first) n.mode = d->ai->parts ? M_SHEET : g_str_has_prefix(t, "L1\t") ? M_TEXT : g_str_has_prefix(t, "[P") ? M_PAGES : g_str_has_prefix(t, "Slide size") ? M_SLIDES : M_WORD;
      first = FALSE;
      char *more = g_strrstr(t, "\n… "), *q = more ? strstr(more, "ead \"") : NULL, *e = q ? strrchr(q + 5, '"') : NULL;
      if (e && e > q + 5) { at = g_strndup(q + 5, e - q - 5); if (!strcmp(at, last)) g_clear_pointer(&at, g_free); }
      if (more && q) *more = 0;
      char **l = g_strsplit(t, "\n", -1);
      for (int i = 0; l[i]; i++) take(&n, l[i]);
      g_strfreev(l);
      g_free(t);
    }
    g_free(at); g_free(last);
  }
  g_strfreev(parts);
  g_regex_unref(n.look); g_regex_unref(n.formula);
  g_string_free(n.cur, TRUE);
  char *r = g_utf8_make_valid(n.out->str, n.out->len);
  g_string_free(n.out, TRUE);
  return r;
}

int od_folder_worker(void) {
  od_limit_self((gint64)3 << 30, 0, TRUE);
  od_quiet = TRUE;
  g_set_prgname("docs");
  FILE *out = fdopen(dup(STDOUT_FILENO), "w");
  if (!out || dup2(STDERR_FILENO, STDOUT_FILENO) < 0 || !gtk_init_check(NULL, NULL)) return 1;
  char *texts = g_build_filename(g_get_user_cache_dir(), "docs", "text", NULL);
  g_mkdir_with_parents(texts, 0700);
  od_confine((const char *const[]){texts, NULL}, NULL);
  g_free(texts);
  char *line = NULL;
  size_t cap = 0;
  ssize_t n;
  while ((n = getline(&line, &cap, stdin)) > 0) {
    if (line[n - 1] == '\n') line[n - 1] = 0;
    char *path = g_strcompress(line), *cache = cache_of(path), *text = NULL;
    gint64 time = 0, size = 0;
    State s = S_FAILED;
    if (stat_of(path, &time, &size)) {
      GError *e = NULL;
      OdOpenFunc open = od_shell_backend_for(path);
      OdDoc *d = open ? open(path, &e) : NULL;
      if (d) {
        if (d->view && g_object_is_floating(d->view)) g_object_ref_sink(d->view);
        if (d->edit_bar && g_object_is_floating(d->edit_bar)) g_object_ref_sink(d->edit_bar);
        if (d->ai && d->ai->read) text = text_of(d);
        s = text && *text ? S_OK : S_EMPTY;
        od_doc_free(d);
        for (int i = 0; i < 50 && g_main_context_iteration(NULL, FALSE); i++);
      } else if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)) s = S_LOCKED;
      g_clear_error(&e);
      keep(cache, path, time, size, s, text);
    }
    fprintf(out, "%s\n", state_names[s]);
    fflush(out);
    od_heap_trim();
    g_free(path); g_free(cache); g_free(text);
  }
  return 0;
}

typedef struct { OdFolder *f; GSubprocess *p; GDataInputStream *out; GCancellable *cancel; File *now; guint late; } Worker;
typedef struct Ask Ask;

struct OdFolder {
  char *path;
  void (*changed)(gpointer data);
  gpointer data;
  GPtrArray *files;
  GHashTable *by_path;
  int next_id, skipped;
  GQueue *queue;
  Worker w[WORKERS];
  GCancellable *cancel;
  gboolean scanning;
  GSList *asks;
  guint serve;
};

typedef enum { A_SEARCH, A_LIST, A_READ } AskKind;
struct Ask {
  OdFolder *f;
  AskKind kind;
  char **queries, *file, *at;
  int max;
  gint64 until;
  GCancellable *cancel;
  gulong stop;
  OdFolderCb cb;
  gpointer data;
  GPtrArray *files;
  char *folder;
  int unread, skipped;
  char *text;
  int hits;
  gboolean failed;
};

static void ask_free(Ask *a) {
  if (a->stop) g_signal_handler_disconnect(a->cancel, a->stop);
  g_clear_object(&a->cancel);
  g_strfreev(a->queries);
  g_free(a->file); g_free(a->at); g_free(a->text); g_free(a->folder);
  if (a->files) g_ptr_array_unref(a->files);
  g_free(a);
}

static void serve_soon(OdFolder *f);

typedef struct { GPtrArray *files; int skipped; } Scan;
static void scan_free(gpointer p) { Scan *s = p; g_ptr_array_unref(s->files); g_free(s); }

static gboolean wanted(const char *name) {
  static const char *const ext[] = {"docx", "docm", "dotx", "dotm", "doc", "dot", "odt", "ott", "fodt", "rtf", "xlsx", "xlsm", "xltx", "xltm", "xlsb", "xls", "ods", "ots", "fods", "csv", "tsv",
    "pptx", "pptm", "ppsx", "ppsm", "potx", "potm", "ppt", "pps", "pot", "odp", "otp", "fodp", "pdf", "epub", "fb2", "fbz", "mobi", "azw", "azw3", "prc", "djvu", "djv", "xps", "oxps",
    "md", "markdown", "txt", "text", "rst", "org", "adoc", "tex", "eml", "ipynb", "srt", "vtt", NULL};
  char *e = od_ext(name);
  gboolean r = g_strv_contains(ext, e);
  g_free(e);
  return r && !g_str_has_prefix(name, "~$");
}

static void scan_dir(Scan *s, const char *root, const char *dir, int depth, GCancellable *cancel) {
  GDir *d = g_dir_open(dir, 0, NULL);
  for (const char *n; d && (n = g_dir_read_name(d)) && !g_cancellable_is_cancelled(cancel);) {
    if (*n == '.') continue;
    char *p = g_build_filename(dir, n, NULL);
    GStatBuf st;
    if (g_lstat(p, &st)) { g_free(p); continue; }
    if (S_ISDIR(st.st_mode)) { if (depth < MAX_DEPTH && strcmp(n, "node_modules") && strcmp(n, "__pycache__")) scan_dir(s, root, p, depth + 1, cancel); }
    else if (wanted(n) && g_utf8_validate(p, -1, NULL)) {
      File *f = g_new0(File, 1);
      g_ref_count_init(&f->refs);
      if (!stat_of(p, &f->time, &f->size) || f->size > MAX_SIZE || s->files->len >= MAX_FILES * 4) { s->skipped++; g_free(f); }
      else { f->path = g_strdup(p); f->rel = g_strdup(p + strlen(root) + (g_str_has_suffix(root, "/") ? 0 : 1)); g_ptr_array_add(s->files, f); }
    }
    g_free(p);
  }
  if (d) g_dir_close(d);
}

static int newest(gconstpointer a, gconstpointer b) {
  const File *x = *(File *const *)a, *y = *(File *const *)b;
  return x->time != y->time ? (x->time < y->time ? 1 : -1) : strcmp(x->rel, y->rel);
}

static void scan_run(GTask *t, gpointer src, gpointer path, GCancellable *cancel) {
  Scan *s = g_new0(Scan, 1);
  s->files = g_ptr_array_new_with_free_func(file_unref);
  scan_dir(s, path, path, 0, cancel);
  g_ptr_array_sort(s->files, newest);
  if (s->files->len > MAX_FILES) { s->skipped += s->files->len - MAX_FILES; g_ptr_array_set_size(s->files, MAX_FILES); }
  for (guint i = 0; i < s->files->len; i++) {
    File *f = s->files->pdata[i];
    f->cache = cache_of(f->path);
    f->state = cached(f->cache, f->time, f->size);
    if (f->state != S_WAIT) g_utime(f->cache, NULL);
  }
  g_task_return_pointer(t, s, scan_free);
}

static void feed(OdFolder *f);

static void worker_stop(Worker *w) {
  if (w->late) { g_source_remove(w->late); w->late = 0; }
  if (w->cancel) g_cancellable_cancel(w->cancel);
  if (w->p) g_subprocess_force_exit(w->p);
  g_clear_object(&w->cancel); g_clear_object(&w->out); g_clear_object(&w->p);
  if (w->now) { w->now->queued = FALSE; g_clear_pointer(&w->now, file_unref); }
}

static void worker_lost(Worker *w) {
  OdFolder *f = w->f;
  if (w->now) {
    w->now->state = S_FAILED;
    keep(w->now->cache, w->now->path, w->now->time, w->now->size, S_FAILED, NULL);
  }
  worker_stop(w);
  feed(f);
  f->changed(f->data);
}
static gboolean worker_late(gpointer p) { Worker *w = p; w->late = 0; worker_lost(w); return G_SOURCE_REMOVE; }

static void got_line(GObject *src, GAsyncResult *res, gpointer p) {
  GError *e = NULL;
  char *l = g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(src), res, NULL, &e);
  if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { g_error_free(e); return; }
  g_clear_error(&e);
  Worker *w = p;
  if (!l) { worker_lost(w); return; }
  if (w->late) { g_source_remove(w->late); w->late = 0; }
  for (guint i = S_OK; i < G_N_ELEMENTS(state_names) && w->now; i++) if (!strcmp(l, state_names[i])) w->now->state = i;
  g_free(l);
  if (w->now) { w->now->queued = FALSE; g_clear_pointer(&w->now, file_unref); }
  OdFolder *f = w->f;
  feed(f);
  f->changed(f->data);
}

static gboolean worker_start(Worker *w) {
  static char *self;
  if (!self) self = od_self_exe();
  GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
  g_subprocess_launcher_setenv(l, "NO_AT_BRIDGE", "1", TRUE);
  w->p = self ? g_subprocess_launcher_spawn(l, NULL, self, "--read-worker", NULL) : NULL;
  g_object_unref(l);
  if (!w->p) return FALSE;
  w->cancel = g_cancellable_new();
  w->out = g_data_input_stream_new(g_subprocess_get_stdout_pipe(w->p));
  return TRUE;
}

static void feed(OdFolder *f) {
  for (int i = 0; i < WORKERS; i++) {
    Worker *w = &f->w[i];
    if (w->now) continue;
    File *x;
    while ((x = g_queue_pop_head(f->queue)) && (x->gone || x->state != S_WAIT)) { x->queued = FALSE; file_unref(x); }
    if (!x) { if (w->p) worker_stop(w); continue; }
    w->f = f;
    if (!w->p && !worker_start(w)) { x->state = S_FAILED; x->queued = FALSE; file_unref(x); continue; }
    w->now = x;
    char *esc = g_strescape(x->path, NULL), *l = g_strconcat(esc, "\n", NULL);
    g_output_stream_write_all(g_subprocess_get_stdin_pipe(w->p), l, strlen(l), NULL, NULL, NULL);
    g_free(esc); g_free(l);
    w->late = g_timeout_add_seconds(FILE_TIME, worker_late, w);
    g_data_input_stream_read_line_async(w->out, G_PRIORITY_DEFAULT, w->cancel, got_line, w);
  }
  serve_soon(f);
}

static void scanned(GObject *src, GAsyncResult *res, gpointer p) {
  Scan *s = g_task_propagate_pointer(G_TASK(res), NULL);
  if (g_cancellable_is_cancelled(g_task_get_cancellable(G_TASK(res)))) { if (s) scan_free(s); return; }
  OdFolder *f = p;
  f->scanning = FALSE;
  for (guint i = 0; i < f->files->len; i++) ((File *)f->files->pdata[i])->gone = TRUE;
  GPtrArray *now = g_ptr_array_new_with_free_func(file_unref);
  for (guint i = 0; i < s->files->len; i++) {
    File *n = s->files->pdata[i], *x = g_hash_table_lookup(f->by_path, n->path);
    if (!x) { x = file_ref(n); x->id = ++f->next_id; g_hash_table_insert(f->by_path, x->path, x); }
    else if (x->time != n->time || x->size != n->size) { x->time = n->time; x->size = n->size; x->state = n->state; }
    x->gone = FALSE;
    if (x->state == S_WAIT && !x->queued) { x->queued = TRUE; g_queue_push_tail(f->queue, file_ref(x)); }
    g_ptr_array_add(now, file_ref(x));
  }
  g_ptr_array_unref(f->files);
  f->files = now;
  f->skipped = s->skipped;
  scan_free(s);
  feed(f);
  f->changed(f->data);
}

static void scan(OdFolder *f) {
  if (f->scanning) return;
  f->scanning = TRUE;
  GTask *t = g_task_new(NULL, f->cancel, scanned, f);
  g_task_set_return_on_cancel(t, FALSE);
  g_task_set_task_data(t, g_strdup(f->path), g_free);
  g_task_run_in_thread(t, scan_run);
  g_object_unref(t);
}

OdFolder *od_folder_new(const char *path, void (*changed)(gpointer), gpointer data) {
  OdFolder *f = g_new0(OdFolder, 1);
  f->path = g_canonicalize_filename(path, NULL);
  f->changed = changed;
  f->data = data;
  f->files = g_ptr_array_new_with_free_func(file_unref);
  f->by_path = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, file_unref);
  f->queue = g_queue_new();
  f->cancel = g_cancellable_new();
  scan(f);
  return f;
}

void od_folder_free(OdFolder *f) {
  if (!f) return;
  g_cancellable_cancel(f->cancel);
  if (f->serve) g_source_remove(f->serve);
  for (int i = 0; i < WORKERS; i++) worker_stop(&f->w[i]);
  g_slist_free_full(f->asks, (GDestroyNotify)ask_free);
  g_queue_free_full(f->queue, file_unref);
  g_ptr_array_unref(f->files);
  g_hash_table_unref(f->by_path);
  g_object_unref(f->cancel);
  g_free(f->path);
  g_free(f);
}

const char *od_folder_path(OdFolder *f) { return f->path; }

gboolean od_folder_state(OdFolder *f, int *done, int *total) {
  int n = 0;
  for (guint i = 0; i < f->files->len; i++) n += ((File *)f->files->pdata[i])->state != S_WAIT;
  *done = n;
  *total = f->files->len;
  return f->scanning || n < *total;
}

#define MAX_STEMS 48
typedef struct { char s[64]; int len, chars; gboolean whole; } Stem;
typedef struct { int n; int stem[MAX_STEMS]; } Query;
typedef struct { File *f; char *at; const char *line; int pos; guint64 mask; gboolean phrase; double score; } Hit;
typedef struct { File *f; char *body; GArray *hits; guint64 mask, name; double score; } Found;

static gunichar plain(gunichar c) {
  if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
  if (c >= 0x410 && c <= 0x42F) return c + 32;
  if (c >= 0x430 && c <= 0x44F) return c;
  if (c == 0x401 || c == 0x451) return 0x435;
  gunichar d[G_UNICHAR_MAX_DECOMPOSITION_LENGTH];
  gsize n = g_unichar_fully_decompose(c, FALSE, d, G_N_ELEMENTS(d));
  return g_unichar_tolower(n ? d[0] : c);
}
static gboolean wordy(gunichar c) { return c < 0x80 ? g_ascii_isalnum(c) : (c >= 0x400 && c <= 0x481) || g_unichar_isalnum(c); }

static gboolean next_word(const char **p, const char **start, char *w, int *len, int *chars) {
  const char *s = *p;
  gunichar c = 0;
  while (*s && *s != '\n' && !wordy(c = g_utf8_get_char(s))) s = g_utf8_next_char(s);
  if (!*s || *s == '\n') { *p = s; return FALSE; }
  *start = s;
  int n = 0, k = 0;
  while (*s && *s != '\n' && wordy(c = g_utf8_get_char(s))) {
    if (n < 58) n += g_unichar_to_utf8(plain(c), w + n);
    k++;
    s = g_utf8_next_char(s);
    if ((guchar)*s == 0xCC || (guchar)*s == 0xCD || ((guchar)*s == 0xC2 && (guchar)s[1] == 0xAD)) s = g_utf8_next_char(s);
  }
  w[n] = 0;
  *len = n;
  *chars = k;
  *p = s;
  return TRUE;
}

static int stem_of(GArray *all, const char *w, int len, int chars) {
  Stem s = {.chars = chars};
  int drop = g_ascii_isdigit(*w) ? 0 : chars >= 8 ? 3 : chars >= 6 ? 2 : chars >= 5 ? 1 : 0;
  memcpy(s.s, w, len + 1);
  while (drop--) *g_utf8_find_prev_char(s.s, s.s + strlen(s.s)) = 0;
  s.len = strlen(s.s);
  s.whole = chars < 5;
  for (guint i = 0; i < all->len; i++) if (!strcmp(g_array_index(all, Stem, i).s, s.s)) return i;
  if (all->len >= MAX_STEMS) return -1;
  g_array_append_val(all, s);
  return all->len - 1;
}

static guint64 match(const GArray *stems, const guint8 *first, const char *w, int len, int chars) {
  if (!first[(guchar)w[0] ^ (guchar)(len > 1 ? w[1] : 0)]) return 0;
  guint64 m = 0;
  for (guint i = 0; i < stems->len; i++) {
    const Stem *s = &g_array_index(stems, Stem, i);
    if (len >= s->len && !memcmp(w, s->s, s->len) && (!s->whole || chars <= s->chars + 2)) m |= G_GUINT64_CONSTANT(1) << i;
  }
  return m;
}

static void search_run(Ask *a, GCancellable *cancel) {
  GArray *stems = g_array_new(FALSE, FALSE, sizeof(Stem)), *qs = g_array_new(FALSE, TRUE, sizeof(Query));
  guint8 first[256] = {0};
  char w[64];
  const char *st;
  int len, chars;
  for (int i = 0; a->queries[i] && i < 12; i++) {
    Query q = {0};
    for (int all = 0; all < 2 && !q.n; all++)
      for (const char *p = a->queries[i]; next_word(&p, &st, w, &len, &chars);) {
        if (!all && chars < 3 && !g_ascii_isdigit(*w)) continue;
        int k = stem_of(stems, w, len, chars);
        if (k >= 0 && q.n < MAX_STEMS) q.stem[q.n++] = k;
      }
    if (q.n) g_array_append_val(qs, q);
  }
  if (!qs->len) { a->text = g_strdup("The queries are empty: give one or more characteristic words."); a->failed = TRUE; goto out; }
  for (guint i = 0; i < stems->len; i++) { const Stem *s = &g_array_index(stems, Stem, i); first[(guchar)s->s[0] ^ (guchar)(s->len > 1 ? s->s[1] : 0)] = 1; if (s->len == 1) memset(first, 1, sizeof first); }

  int files_with[MAX_STEMS] = {0}, n_files = 0, locked = 0, failed = 0, empty = 0;
  GPtrArray *found = g_ptr_array_new();
  for (guint i = 0; i < a->files->len && !g_cancellable_is_cancelled(cancel); i++) {
    File *f = a->files->pdata[i];
    locked += f->state == S_LOCKED; failed += f->state == S_FAILED; empty += f->state == S_EMPTY;
    n_files += f->state == S_OK;
    Found x = {.f = f, .hits = g_array_new(FALSE, FALSE, sizeof(Hit))};
    for (const char *p = f->rel; next_word(&p, &st, w, &len, &chars);) x.name |= match(stems, first, w, len, chars);
    if (f->state == S_OK && g_file_get_contents(f->cache, &x.body, NULL, NULL)) {
      char *l = strchr(x.body, '\n');
      l = l ? strchr(l + 1, '\n') : NULL;
      while (l && *++l) {
        char *tab = strchr(l, '\t'), *end = strchr(l, '\n');
        if (!end) break;
        if (tab && tab < end) {
          Hit h = {.f = f, .at = l, .line = tab + 1, .pos = -1};
          guint64 before = 0;
          for (const char *p = tab + 1; next_word(&p, &st, w, &len, &chars);) {
            guint64 m = match(stems, first, w, len, chars);
            if (m && (h.pos < 0 || (m & ~h.mask && !h.phrase))) { if (h.pos < 0 || before) h.pos = st - h.line; }
            if (m && before) for (guint q = 0; q < qs->len && !h.phrase; q++) {
              const Query *y = &g_array_index(qs, Query, q);
              for (int k = 1; k < y->n; k++) if (before >> y->stem[k - 1] & 1 && m >> y->stem[k] & 1) { h.phrase = TRUE; break; }
            }
            h.mask |= m;
            before = m;
          }
          if (h.mask && x.hits->len < 20000) { g_array_append_val(x.hits, h); x.mask |= h.mask; }
        }
        l = end;
      }
    }
    if (!x.mask && !x.name) { g_array_unref(x.hits); g_free(x.body); continue; }
    for (guint k = 0; k < stems->len; k++) files_with[k] += ((x.mask | x.name) >> k) & 1;
    g_ptr_array_add(found, g_memdup2(&x, sizeof x));
  }

  double idf[MAX_STEMS];
  for (guint k = 0; k < stems->len; k++) idf[k] = log(1 + (a->files->len + .5) / (files_with[k] + .5));
  #define COVER(m) ({ double best_ = 0; for (guint q_ = 0; q_ < qs->len; q_++) { const Query *y_ = &g_array_index(qs, Query, q_); double all_ = 0, got_ = 0; \
    for (int k_ = 0; k_ < y_->n; k_++) { all_ += idf[y_->stem[k_]]; if ((m) >> y_->stem[k_] & 1) got_ += idf[y_->stem[k_]]; } best_ = MAX(best_, got_ / all_); } best_; })
  for (guint i = 0; i < found->len; i++) {
    Found *x = found->pdata[i];
    double best = 0;
    for (guint k = 0; k < x->hits->len; k++) {
      Hit *h = &g_array_index(x->hits, Hit, k);
      double c = COVER(h->mask);
      h->score = c * c + (h->phrase ? .3 : 0);
      best = MAX(best, h->score);
    }
    x->score = best + .35 * COVER(x->mask) + .6 * COVER(x->name) + .02 * log(1 + x->hits->len);
  }
  for (guint i = 0; i < found->len && i < 12; i++)
    for (guint k = i + 1; k < found->len; k++)
      if (((Found *)found->pdata[k])->score > ((Found *)found->pdata[i])->score) { gpointer t = found->pdata[i]; found->pdata[i] = found->pdata[k]; found->pdata[k] = t; }

  GString *o = g_string_new(NULL);
  double top = found->len ? ((Found *)found->pdata[0])->score : 0;
  for (guint i = 0; i < found->len && i < 12 && o->len < 14000; i++) {
    Found *x = found->pdata[i];
    if (x->score < top * .3) break;
    GDateTime *t = g_date_time_new_from_unix_local(x->f->time / 1000);
    char *d = g_date_time_format(t, "%Y-%m-%d");
    g_string_append_printf(o, "%sF%d \"%s\" (changed %s)\n", i ? "\n" : "", x->f->id, x->f->rel, d);
    g_free(d);
    g_date_time_unref(t);
    if (!x->hits->len) g_string_append(o, "  only its name matches\n");
    for (int n = 0; n < (i < 4 ? 5 : 3); n++) {
      Hit *b = NULL;
      for (guint k = 0; k < x->hits->len; k++) { Hit *h = &g_array_index(x->hits, Hit, k); if (h->score > 0 && (!b || h->score > b->score + 1e-9)) b = h; }
      if (!b || (n && b->score < .12)) break;
      b->score = 0;
      a->hits++;
      const char *s = b->line + b->pos, *e = s, *eol = strchr(b->line, '\n');
      for (int k = 0; k < 70 && s > b->line; k++) s = g_utf8_prev_char(s);
      while (s > b->line && wordy(g_utf8_get_char(s)) && wordy(g_utf8_get_char(g_utf8_prev_char(s)))) s = g_utf8_prev_char(s);
      for (int k = 0; k < 190 && e < eol; k++) e = g_utf8_next_char(e);
      g_string_append_printf(o, "F%d/%.*s\t%s%.*s%s\n", x->f->id, (int)strcspn(b->at, "\t"), b->at, s > b->line ? "…" : "", (int)(e - s), s, e < eol ? "…" : "");
    }
  }
  if (!found->len) g_string_append_printf(o, "Nothing found in %d documents. Try other words: synonyms, another language, a shorter word.", n_files);
  else g_string_append_printf(o, "\n%d documents searched, %u match%s", n_files, found->len, found->len > 12 ? ", the best are shown" : "");
  if (a->unread) g_string_append_printf(o, "\n%d documents are still being read for the first time and were not searched; say so and search again later.", a->unread);
  if (locked) g_string_append_printf(o, "\n%d documents are protected by a password and were not searched.", locked);
  if (empty) g_string_append_printf(o, "\n%d documents have no text (scans or empty).", empty);
  if (failed) g_string_append_printf(o, "\n%d files could not be opened.", failed);
  if (a->skipped) g_string_append_printf(o, "\n%d files were left out: the folder is too large.", a->skipped);
  a->text = g_string_free(o, FALSE);
  for (guint i = 0; i < found->len; i++) { Found *x = found->pdata[i]; g_array_unref(x->hits); g_free(x->body); g_free(x); }
  g_ptr_array_unref(found);
out:
  g_array_unref(stems); g_array_unref(qs);
}

static void list_run(Ask *a) {
  GString *o = g_string_new(NULL);
  char *want = a->file && *a->file ? g_utf8_casefold(a->file, -1) : NULL;
  int n = 0, shown = 0;
  for (guint i = 0; i < a->files->len; i++) {
    File *f = a->files->pdata[i];
    char *low = want ? g_utf8_casefold(f->rel, -1) : NULL;
    gboolean hit = !want || strstr(low, want);
    g_free(low);
    if (!hit) continue;
    n++;
    if (o->len > 12000) continue;
    shown++;
    GDateTime *t = g_date_time_new_from_unix_local(f->time / 1000);
    char *d = g_date_time_format(t, "%Y-%m-%d"), *size = g_format_size(f->size);
    g_string_append_printf(o, "F%d \"%s\" %s, %s%s\n", f->id, f->rel, d, size, f->state == S_LOCKED ? ", protected by a password" : f->state == S_FAILED ? ", cannot be opened" : f->state == S_EMPTY ? ", no text inside" : "");
    g_free(d); g_free(size);
    g_date_time_unref(t);
  }
  g_string_append_printf(o, "%d documents%s%s in \"%s\", newest first", n, want ? " with that in their name" : "", shown < n ? " (the list is cut: use filter)" : "", a->folder);
  if (a->skipped) g_string_append_printf(o, "; %d more were left out", a->skipped);
  a->hits = n;
  a->text = g_string_free(o, FALSE);
  g_free(want);
}

static gboolean inside(const char *line, const char *at) {
  gsize n = strlen(at);
  return !strncmp(line, at, n) && strchr("\t.!", line[n]);
}

static void read_run(Ask *a) {
  File *f = a->files->pdata[0];
  char *body = NULL;
  a->failed = TRUE;
  if (f->state == S_LOCKED) { a->text = g_strdup_printf("\"%s\" is protected by a password. Ask the user to open it.", f->rel); return; }
  if (f->state == S_EMPTY) { a->text = g_strdup_printf("\"%s\" has no text: it is empty or a scan.", f->rel); return; }
  if (f->state == S_WAIT) { a->text = g_strdup_printf("\"%s\" is still being read. Try again in a moment.", f->rel); return; }
  if (f->state == S_FAILED || !g_file_get_contents(f->cache, &body, NULL, NULL)) { a->text = g_strdup_printf("\"%s\" cannot be opened.", f->rel); return; }
  char *l = strchr(body, '\n');
  l = l ? strchr(l + 1, '\n') : NULL;
  l = l ? l + 1 : body + strlen(body);
  char *from = g_strdup(a->at ? a->at : ""), *dash = strchr(from, '-'), *to = NULL;
  if (dash && !strchr(from, '!')) { *dash = 0; to = dash + 1; }
  char *bang = strchr(from, '!'), *colon = bang ? strchr(bang, ':') : NULL;
  if (colon) *colon = 0;
  gboolean cell = FALSE;
  if (bang && bang[1]) {
    bang++;
    while (g_ascii_isalpha(*bang)) memmove(bang, bang + 1, strlen(bang));
    cell = TRUE;
  }
  GString *o = g_string_new(NULL);
  g_string_append_printf(o, "F%d \"%s\"\n", f->id, f->rel);
  gboolean on = !*from, was = FALSE, over = FALSE;
  const char *rest = NULL;
  for (char *e; *l && (e = strchr(l, '\n')); l = e + 1) {
    gboolean here;
    if (cell) {
      const char *x = strchr(l, '!');
      gsize k = strcspn(from, "!");
      here = x && (gsize)(x - l) == k && !strncmp(l, from, k);
      if (here) { x++; while (g_ascii_isalpha(*x)) x++; here = atoi(x) >= atoi(from + k + 1); }
    } else here = *from && inside(l, from);
    if (here) on = TRUE;
    if (!on) continue;
    if (to && !over) { if (inside(l, to)) was = TRUE; else if (was) over = TRUE; }
    if (over) break;
    if ((int)o->len > a->max) { rest = l; break; }
    g_string_append_printf(o, "F%d/%.*s\n", f->id, (int)MIN(e - l, 3000), l);
  }
  if (!on) {
    g_string_free(o, TRUE);
    a->text = g_strdup_printf("There is no place \"%s\" in F%d. Read it without \"at\" to see its anchors.", a->at, f->id);
  } else {
    if (rest) g_string_append_printf(o, "… the document goes on: read with at \"%.*s\"", (int)strcspn(rest, "\t"), rest);
    a->text = g_string_free(o, FALSE);
    a->failed = FALSE;
  }
  g_free(from); g_free(body);
}

static void ask_run(GTask *t, gpointer src, gpointer data, GCancellable *cancel) {
  Ask *a = data;
  if (a->kind == A_SEARCH) search_run(a, cancel); else if (a->kind == A_LIST) list_run(a); else read_run(a);
  od_heap_trim();
  g_task_return_boolean(t, TRUE);
}

static void ask_done(GObject *src, GAsyncResult *res, gpointer data) {
  Ask *a = data;
  if (!g_cancellable_is_cancelled(a->cancel)) a->cb(a->text, a->hits, a->failed, a->data);
  ask_free(a);
}

static File *find_file(OdFolder *f, const char *ref, const char **rest);

static gboolean serve(gpointer data) {
  OdFolder *f = data;
  int done, total;
  gboolean busy = od_folder_state(f, &done, &total), again = FALSE;
  gint64 now = g_get_monotonic_time();
  f->serve = 0;
  for (GSList *l = f->asks, *next; l; l = next) {
    Ask *a = l->data;
    next = l->next;
    File *one = a->kind == A_READ && !f->scanning ? find_file(f, a->file, NULL) : NULL;
    if (one && one->state == S_WAIT && one->queued && g_queue_remove(f->queue, one)) g_queue_push_head(f->queue, one);
    gboolean ready = a->kind == A_LIST ? !f->scanning : a->kind == A_READ ? !f->scanning && (!one || one->state != S_WAIT) : !busy;
    if (!ready && now < a->until) { again = TRUE; continue; }
    f->asks = g_slist_delete_link(f->asks, l);
    if (a->stop) { g_signal_handler_disconnect(a->cancel, a->stop); a->stop = 0; }
    a->files = g_ptr_array_new_with_free_func(file_unref);
    if (a->kind == A_READ && !one) {
      char *t = g_strdup_printf("There is no document \"%s\" in this folder. Use the names like F3 from find_in_folder or list_folder.", a->file);
      a->cb(t, 0, TRUE, a->data);
      g_free(t);
      ask_free(a);
      continue;
    }
    for (guint i = 0; i < (one ? 1 : f->files->len); i++) { File *x = one ? one : f->files->pdata[i]; g_ptr_array_add(a->files, file_ref(x)); a->unread += x->state == S_WAIT; }
    a->folder = g_strdup(f->path);
    a->skipped = f->skipped;
    GTask *t = g_task_new(NULL, a->cancel, ask_done, a);
    g_task_set_return_on_cancel(t, FALSE);
    g_task_set_task_data(t, a, NULL);
    g_task_run_in_thread(t, ask_run);
    g_object_unref(t);
  }
  if (again && !f->serve) f->serve = g_timeout_add(200, serve, f);
  return G_SOURCE_REMOVE;
}
static void serve_soon(OdFolder *f) { if (f->asks && !f->serve) f->serve = g_timeout_add(10, serve, f); }

static void ask_drop(GCancellable *c, Ask *a) {
  a->f->asks = g_slist_remove(a->f->asks, a);
  g_signal_handlers_disconnect_by_data(c, a);
  a->stop = 0;
  ask_free(a);
}

static void ask(OdFolder *f, Ask a, GCancellable *cancel, OdFolderCb cb, gpointer data) {
  Ask *q = g_memdup2(&a, sizeof a);
  q->f = f;
  q->cancel = cancel ? g_object_ref(cancel) : g_cancellable_new();
  q->cb = cb;
  q->data = data;
  q->until = g_get_monotonic_time() + WAIT_TIME * G_USEC_PER_SEC;
  q->stop = g_signal_connect(q->cancel, "cancelled", G_CALLBACK(ask_drop), q);
  f->asks = g_slist_append(f->asks, q);
  scan(f);
  serve_soon(f);
}

void od_folder_search(OdFolder *f, const char *const *q, GCancellable *c, OdFolderCb cb, gpointer d) { ask(f, (Ask){.kind = A_SEARCH, .queries = g_strdupv((char **)q)}, c, cb, d); }
void od_folder_list(OdFolder *f, const char *filter, GCancellable *c, OdFolderCb cb, gpointer d) { ask(f, (Ask){.kind = A_LIST, .file = g_strdup(filter)}, c, cb, d); }
void od_folder_read(OdFolder *f, const char *file, const char *at, int max, GCancellable *c, OdFolderCb cb, gpointer d) {
  const char *slash = *file == 'F' ? strchr(file, '/') : NULL;
  gboolean id = slash && digits(file + 1) == (gsize)(slash - file - 1);
  const char *own = at && *at == 'F' ? strchr(at, '/') : NULL;
  if (own && digits(at + 1) == (gsize)(own - at - 1)) at = own + 1;
  ask(f, (Ask){.kind = A_READ, .file = id ? g_strndup(file, slash - file) : g_strdup(file), .at = g_strdup(at && *at ? at : id ? slash + 1 : ""), .max = max}, c, cb, d);
}

static File *find_file(OdFolder *f, const char *ref, const char **rest) {
  gsize k = *ref == 'F' ? digits(ref + 1) : 0;
  if (rest) *rest = "";
  if (k && (!ref[k + 1] || strchr("/#", ref[k + 1]))) {
    int id = atoi(ref + 1);
    for (guint i = 0; i < f->files->len; i++) if (((File *)f->files->pdata[i])->id == id) { if (rest) *rest = ref[k + 1] ? ref + k + 2 : ref + k + 1; return f->files->pdata[i]; }
  }
  File *by_name = NULL;
  for (guint i = 0; i < f->files->len; i++) {
    File *x = f->files->pdata[i];
    const char *b = strrchr(x->rel, '/');
    if (!strcmp(x->rel, ref) || !strcmp(x->path, ref)) return x;
    if (!by_name && !strcmp(b ? b + 1 : x->rel, ref)) by_name = x;
  }
  return by_name;
}

char *od_folder_resolve(OdFolder *f, const char *ref, char **at) {
  const char *rest;
  File *x = find_file(f, ref, &rest);
  if (at) *at = x ? g_strdup(rest) : NULL;
  return x ? g_strdup(x->path) : NULL;
}

char *od_folder_links(OdFolder *f, const char *md) {
  GString *o = g_string_new(NULL);
  for (const char *p = md, *q;; p = q) {
    q = strstr(p, "](doc:F");
    if (!q) { g_string_append(o, p); break; }
    const char *ref = q + 6, *end = strpbrk(ref, "|)");
    g_string_append_len(o, p, q - p);
    char *r = end ? g_strndup(ref, end - ref) : NULL, *at = NULL, *path = r ? od_folder_resolve(f, r, &at) : NULL, *uri = path ? g_filename_to_uri(path, NULL, NULL) : NULL;
    if (uri) {
      for (char *c = uri; *c; c++) if (*c == '(' || *c == ')') { GString *u = g_string_new(uri); g_string_replace(u, "(", "%28", 0); g_string_replace(u, ")", "%29", 0); g_free(uri); uri = g_string_free(u, FALSE); break; }
      g_string_append_printf(o, "](%s#%s", uri, at);
      q = end;
    } else { g_string_append_len(o, q, 6); q += 6; }
    g_free(r); g_free(at); g_free(path); g_free(uri);
  }
  return g_string_free(o, FALSE);
}

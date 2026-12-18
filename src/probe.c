#include "probe.h"
#include "ai/folder.h"
#include "ai/aidoc.h"
#include "confine.h"
#include "crypt/crypt.h"
#include "doc.h"
#include "i18n.h"
#include "shell.h"
#include "ui.h"
#include "util.h"
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include "platform/platform.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void settle(void) { for (int i = 0; i < 50 && g_main_context_iteration(NULL, FALSE); i++); }

static OdDoc *open_doc(const char *path, GError **e) {
  OdOpenFunc open = od_shell_backend_for(path);
  OdDoc *d = open ? open(path, e) : NULL;
  if (!d) return NULL;
  if (d->view && g_object_is_floating(d->view)) g_object_ref_sink(d->view);
  if (d->edit_bar && g_object_is_floating(d->edit_bar)) g_object_ref_sink(d->edit_bar);
  return d;
}

static char *text(OdDoc *d) { char *t = d->ai && d->ai->read ? od_folder_text(d) : NULL; return t ? t : g_strdup(""); }

static int pages(OdDoc *d, int most, const char *dir) {
  if (!d->ops->print_begin) return -1;
  OdPrintJob j = {.paper_w = 595, .paper_h = 842, .margin = 42};
  int n = d->ops->print_begin(d, &j, NULL);
  for (int i = 0; i < MIN(n, most); i++) {
    double w = 0, h = 0;
    d->ops->print_size(d, &j, i, &w, &h);
    if (!(w > 0 && h > 0 && w < 1e5 && h < 1e5)) continue;
    double k = MIN(1, 700 / MAX(w, h));
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, MAX(1, w * k), MAX(1, h * k));
    cairo_t *cr = cairo_create(s);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    cairo_scale(cr, k, k);
    d->ops->print_page(d, &j, i, cr);
    cairo_destroy(cr);
    if (dir && i < 2) { char *f = g_strdup_printf("%s/page%d.png", dir, i + 1); cairo_surface_write_to_png(s, f); g_free(f); }
    cairo_surface_destroy(s);
  }
  if (n > 0) d->ops->print_end(d, &j);
  return n;
}

static void keep(const char *dir, const char *name, const char *t) { if (!dir) return; char *f = g_build_filename(dir, name, NULL); g_file_set_contents(f, t, -1, NULL); g_free(f); }
static int letters(const char *t) { return (int)g_utf8_strlen(t, -1); }

int od_probe_file(int n, char **a) {
  if (n < 1) return 2;
  od_quiet = TRUE;
  if (!gtk_init_check(NULL, NULL)) return 3;
  const char *path = a[0], *dir = n > 1 ? a[1] : NULL;
  int most = g_getenv("OD_PROBE_PAGES") ? atoi(g_getenv("OD_PROBE_PAGES")) : 6;
  GError *e = NULL;
  OdDoc *d = open_doc(path, &e);
  if (!d) {
    g_print("state=%s %s\n", g_error_matches(e, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED) ? "closed" : "failed", e ? e->message : "");
    g_clear_error(&e);
    return 0;
  }
  settle();
  char *t = text(d);
  keep(dir, "text0.txt", t);
  int np = pages(d, most, dir), hits = 0;
  const char *again = "none", *edit = "none";
  char *saved = NULL;
  if (dir && d->ops->draft && (d->caps & OD_CAP_EDIT)) {
    char *ext = d->ops->draft_ext && d->ops->draft_ext(d) ? g_strdup(d->ops->draft_ext(d)) : od_ext(path);
    for (int pass = 0; pass < 2; pass++) {
      const char **r = pass ? &edit : &again;
      if (pass) {
        if (!d->ops->replace || !(d->caps & OD_CAP_EDIT) || !d->ops->set_editing) break;
        d->editing = TRUE;
        d->ops->set_editing(d, TRUE);
        hits = d->ops->replace(d, "e", "ə", TRUE);
        if (!hits) break;
        settle();
      }
      char *name = g_strdup_printf("%s.%s", pass ? "edited" : "again", ext), *f = g_build_filename(dir, name, NULL), *now = text(d);
      OdDoc *b = NULL;
      *r = "failed";
      if (d->ops->draft(d, f, &e) && (b = open_doc(f, &e))) {
        settle();
        char *u = text(b);
        *r = strcmp(now, u) ? "differs" : "same";
        keep(dir, pass ? "text2.txt" : "text1.txt", u);
        if (pass) keep(dir, "text2want.txt", now);
        g_free(u);
        pages(b, 2, NULL);
        od_doc_free(b);
      } else g_printerr("%s: %s\n", pass ? "edited" : "again", e ? e->message : "?");
      g_clear_error(&e);
      g_free(saved);
      saved = name;
      g_free(f); g_free(now);
    }
    g_free(ext);
  }
  g_print("state=ok pages=%d text=%d again=%s edit=%s hits=%d save=%s\n", np, letters(t), again, edit, hits, saved ? saved : "-");
  g_free(t); g_free(saved);
  od_doc_free(d);
  settle();
  return 0;
}

int od_look(const char *path) {
  od_limit_self((gint64)3 << 30, 20, FALSE);
  od_no_dumps();
  od_quiet = TRUE;
  if (!gtk_init_check(NULL, NULL)) return 0;
  od_confine(NULL, path);
  OdDoc *d = open_doc(path, NULL);
  if (d) { settle(); pages(d, 2, NULL); }
  _exit(0);
}

static char *seen_path(void) { return g_build_filename(g_get_user_state_dir(), "docs", "looked.txt", NULL); }

static gboolean seen(const char *path, gboolean add) {
  GStatBuf st;
  if (g_stat(path, &st)) return TRUE;
  char *what = g_strdup_printf("%s %lld %lld.%ld", path, (long long)st.st_size, (long long)(od_stat_stamp(&st) / 1000000), (long)(od_stat_stamp(&st) % 1000000 * 1000)), *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, what, -1), *f = seen_path(), *t = NULL;
  g_file_get_contents(f, &t, NULL, NULL);
  gboolean was = t && strstr(t, sum);
  if (!was && add) {
    const char *rest = t ? t : "";
    if (strlen(rest) > 65 * 400) rest += 65 * 100;
    char *all = g_strconcat(rest, sum, "\n", NULL), *dir = g_path_get_dirname(f);
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents_full(f, all, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
    g_free(all); g_free(dir);
  }
  g_free(what); g_free(sum); g_free(f); g_free(t);
  return was;
}

typedef struct { GSubprocess *p; GCancellable *c; OdLookFunc done; void *data; char *path; } Look;

static void look_over(GObject *o, GAsyncResult *r, gpointer data) {
  Look *l = data;
  gboolean ended = g_subprocess_wait_finish(G_SUBPROCESS(o), r, NULL);
  if (!g_cancellable_is_cancelled(l->c)) {
    gboolean bad = ended && od_child_crashed(l->p);
    if (!bad) seen(l->path, TRUE);
    l->done(bad, l->data);
  }
  g_object_unref(l->p); g_object_unref(l->c);
  g_free(l->path);
  g_free(l);
}

void *od_first_look(const char *path, OdLookFunc done, void *data) {
  static const char *const plain[] = {"md", "txt", "log", "csv", "tsv", "json", "yaml", "toml", "ini", "rst", "org", NULL};
  char *ext = od_ext(path), *self, *ours = g_build_filename(g_get_user_cache_dir(), "docs", "new", NULL);
  gboolean own = g_str_has_prefix(path, ours);
  g_free(ours);
  gboolean skip = own || g_strv_contains(plain, ext) || !od_setting_bool("first_look", TRUE) || od_lock_kind(path) || !od_shell_backend_for(path) || seen(path, FALSE);
  g_free(ext);
  if (skip || !(self = od_self_exe())) return NULL;
  GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, self, "--look", path, NULL);
  g_free(self);
  if (!p) return NULL;
  Look *l = g_new0(Look, 1);
  *l = (Look){p, g_cancellable_new(), done, data, g_strdup(path)};
  g_subprocess_wait_async(p, l->c, look_over, l);
  return l;
}
void od_first_look_cancel(void *look) { Look *l = look; if (l) { g_subprocess_force_exit(l->p); g_cancellable_cancel(l->c); } }

#include "pdf-slides.h"
#include "pdf-out.h"
#include "shell.h"
#include "i18n.h"
#include "ui.h"
#include "util.h"
#include "slides/pdf-read.h"
#include "crypt/crypt.h"
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#define OWNER "slides"
#define JOB_KEY "od-slides-job"

typedef struct {
  PageView *pv;
  GtkWidget *canvas;
  char *src, *tmp, *password, *out, *part;
  SlPdfProgress prog;
  SlPdfReport rep;
  GError *error;
  gboolean ok;
  gint finished;
  GThread *thread;
  guint poll;
  int shown;
} Job;

static void job_free(Job *j) {
  if (j->tmp) { g_unlink(j->tmp); g_free(j->tmp); }
  if (j->part) { g_unlink(j->part); g_free(j->part); }
  od_secret_free(j->password);
  g_free(j->src);
  g_free(j->out);
  sl_pdf_report_clear(&j->rep);
  g_clear_error(&j->error);
  g_free(j);
}

static void orphan(gpointer data) {
  Job *j = data;
  j->pv = NULL;
  j->canvas = NULL;
  g_atomic_int_set(&j->prog.cancel, 1);
}

static gpointer work(gpointer data) {
  Job *j = data;
  j->ok = sl_pdf_import(j->tmp ? j->tmp : j->src, j->password, j->part, &j->prog, &j->rep, &j->error);
  g_atomic_int_set(&j->finished, 1);
  return NULL;
}

static void close_note(GtkWidget *b, PageView *pv) { pv_note_drop(pv, OWNER); }

static GtkWidget *note_button(GtkWidget *box, const char *label, GCallback cb, gpointer data) {
  GtkWidget *b = label ? od_button_new_with_label(NULL, label) : od_button_new("x", OD_ICON_SMALL);
  g_signal_connect(b, "clicked", cb, data);
  gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
  gtk_widget_show_all(b);
  return b;
}

static void stop_clicked(GtkWidget *b, Job *j) {
  g_atomic_int_set(&j->prog.cancel, 1);
  gtk_widget_set_sensitive(b, FALSE);
}

static void open_clicked(GtkWidget *b, gpointer data) {
  const char *path = g_object_get_data(G_OBJECT(b), "od-path");
  GtkWidget *window = gtk_widget_get_toplevel(b);
  if (path) {
    char *p = g_strdup(path);
    od_shell_open(window, p);
    g_free(p);
  }
}

static gboolean poll(gpointer data) {
  Job *j = data;
  if (!g_atomic_int_get(&j->finished)) {
    int done = g_atomic_int_get(&j->prog.done), all = g_atomic_int_get(&j->prog.total);
    if (j->pv && all && done != j->shown) {
      char *t = g_strdup_printf(_("Превращаю страницы в слайды: %d из %d"), MIN(done + 1, all), all);
      pv_note_text(j->pv, OWNER, t);
      g_free(t);
      j->shown = done;
    }
    return G_SOURCE_CONTINUE;
  }
  j->poll = 0;
  g_thread_join(g_steal_pointer(&j->thread));
  PageView *pv = j->pv;
  if (j->canvas) g_object_steal_data(G_OBJECT(j->canvas), JOB_KEY);
  if (j->ok && pv && g_rename(j->part, j->out)) {
    j->ok = FALSE;
    g_clear_error(&j->error);
    g_set_error_literal(&j->error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Нельзя заменить файл"));
  }
  if (!pv) { job_free(j); return G_SOURCE_REMOVE; }
  if (j->ok) {
    g_clear_pointer(&j->part, g_free);
    char *base = g_path_get_basename(j->out);
    GString *t = g_string_new(NULL);
    g_string_append_printf(t, _("Сохранено как презентация: %s"), base);
    if (j->rep.cut) { g_string_append_c(t, ' '); g_string_append_printf(t, _("В презентацию вошли первые %d страниц."), j->rep.slides); }
    if (j->rep.pictures) { g_string_append_c(t, ' '); g_string_append_printf(t, _("Сканы без текста стали картинками: %d."), j->rep.pictures); }
    if (j->rep.fonts) { g_string_append_c(t, ' '); g_string_append_printf(t, _("Нет шрифтов %s, взяты похожие."), j->rep.fonts); }
    GtkWidget *box = pv_note(pv, OWNER, "presentation", t->str);
    GtkWidget *open = note_button(box, _("Открыть"), G_CALLBACK(open_clicked), NULL);
    g_object_set_data_full(G_OBJECT(open), "od-path", g_strdup(j->out), g_free);
    note_button(box, NULL, G_CALLBACK(close_note), pv);
    g_string_free(t, TRUE);
    g_free(base);
  } else if (g_error_matches(j->error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    pv_note_drop(pv, OWNER);
  } else {
    char *t = g_strdup_printf(_("Не получилось сделать слайды: %s"), j->error ? j->error->message : "");
    note_button(pv_note(pv, OWNER, "alert-triangle", t), NULL, G_CALLBACK(close_note), pv);
    g_free(t);
  }
  job_free(j);
  return G_SOURCE_REMOVE;
}

static gboolean copy_tick(gpointer data, int done, int all) { return TRUE; }

void pv_slides_export(PageView *pv, const char *pptx) {
  GtkWidget *canvas = pv_canvas(pv);
  if (g_object_get_data(G_OBJECT(canvas), JOB_KEY) || !pptx) return;
  OdDoc *doc = pv_doc(pv);
  PSrc *src = pv_src(pv);
  if (!psrc_is_pdf(src)) return;
  struct PdfEdit *e = pv_edit(pv);
  if (e) pdfedit_commit(e);
  Job *j = g_new0(Job, 1);
  j->pv = pv;
  j->canvas = canvas;
  MuSrc *m = mu_impl(src);
  j->password = m->password ? g_strdup(m->password) : NULL;
  GError *err = NULL;
  if (doc->modified) {
    j->tmp = pdf_temp_of(src, NULL, 0, copy_tick, NULL, &err);
    if (!j->tmp) {
      char *t = g_strdup_printf(_("Не получилось сделать слайды: %s"), err ? err->message : "");
      note_button(pv_note(pv, OWNER, "alert-triangle", t), NULL, G_CALLBACK(close_note), pv);
      g_free(t);
      g_clear_error(&err);
      job_free(j);
      return;
    }
  }
  j->src = g_strdup(od_plain_path(doc->path));
  j->out = g_strdup(pptx);
  j->part = g_strdup_printf("%s.od-tmp-%d", pptx, (int)getpid());
  g_object_set_data_full(G_OBJECT(canvas), JOB_KEY, j, orphan);
  pv_note_drop(pv, NULL);
  GtkWidget *box = pv_note(pv, OWNER, "presentation", _("Превращаю страницы в слайды…"));
  note_button(box, _("Остановить"), G_CALLBACK(stop_clicked), j);
  j->shown = -1;
  j->thread = g_thread_new("od-pdf-slides", work, j);
  j->poll = g_timeout_add(120, poll, j);
}

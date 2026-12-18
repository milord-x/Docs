#include "mode.h"
#include "print.h"
#include "ui.h"
#include "i18n.h"
#include "util.h"
#include "theme.h"
#include "settings.h"
#include "pixel/cheer.h"
#include "pixel/figure.h"
#ifdef OD_HAVE_UNIX_PRINT
#include <gtk/gtkunixprint.h>
#else
typedef struct _OdNoPrinter GtkPrinter;
static inline gboolean gtk_printer_has_details(GtkPrinter *p) { return FALSE; }
static inline GList *gtk_printer_list_papers(GtkPrinter *p) { return NULL; }
static inline GtkPageSetup *gtk_printer_get_default_page_size(GtkPrinter *p) { return NULL; }
static inline void gtk_printer_request_details(GtkPrinter *p) {}
static inline const char *gtk_printer_get_name(GtkPrinter *p) { return ""; }
static inline const char *gtk_printer_get_description(GtkPrinter *p) { return ""; }
static inline gboolean gtk_printer_is_accepting_jobs(GtkPrinter *p) { return TRUE; }
static inline gboolean gtk_printer_is_paused(GtkPrinter *p) { return FALSE; }
#endif
#include <cairo-pdf.h>
#include <glib/gstdio.h>
#include <fcntl.h>
#include <math.h>
#include <string.h>
#include <unistd.h>

#define MM(x) ((x) * 72 / 25.4)
typedef struct { char *name; double w, h, left, top, right, bottom; char *media; } Paper;
enum { TURN_AUTO, TURN_UP, TURN_SIDE };
enum { PAGES_ALL, PAGES_THIS, PAGES_SOME };

typedef struct {
  int refs;
  gboolean gone;
  GtkWidget *window, *dialog, *form, *view, *count, *go, *entry, *say, *bar;
  OdDoc *doc;
  char *title;
  GPtrArray *printers;
  GtkPrinter *printer;
  gboolean sys;
  gboolean listed, chosen;
  GPtrArray *papers;
  int paper;
  const char *const *choices; int choice;
  int turn, nup, what, copies, sides, grey, whole;
  char *range;
  OdPrintJob job; gboolean open; int n;
  GArray *pages;
  int sheet;
  cairo_surface_t *shown; int shown_sheet, shown_w;
  guint later;
  gulong details;
} P;

static void refresh(P *p);
static void build_form(P *p);
#define PRINTING(p) ((p)->printer || (p)->sys)

static void paper_free(gpointer d) { Paper *a = d; g_free(a->name); g_free(a->media); g_free(a); }
static void unref(P *p) {
  if (--p->refs) return;
  g_ptr_array_unref(p->printers);
  g_ptr_array_unref(p->papers);
  g_array_unref(p->pages);
  g_free(p->range); g_free(p->title);
  g_free(p);
}

static void add_paper(P *p, GtkPaperSize *s, GtkPageSetup *setup) {
  double w = gtk_paper_size_get_width(s, GTK_UNIT_POINTS), h = gtk_paper_size_get_height(s, GTK_UNIT_POINTS);
  if (w < 72 || h < 72) return;
  for (guint i = 0; i < p->papers->len; i++) { Paper *o = p->papers->pdata[i]; if (fabs(o->w - w) < 3 && fabs(o->h - h) < 3) return; }
  Paper *a = g_new0(Paper, 1);
  a->name = g_strdup(gtk_paper_size_get_display_name(s));
  a->w = w; a->h = h;
  a->media = g_strdup_printf("%s_%gx%gmm", gtk_paper_size_get_name(s), round(gtk_paper_size_get_width(s, GTK_UNIT_MM) * 10) / 10, round(gtk_paper_size_get_height(s, GTK_UNIT_MM) * 10) / 10);
  if (strchr(gtk_paper_size_get_name(s), 'x') && strpbrk(gtk_paper_size_get_name(s), "0123456789")) { const char *n = gtk_paper_size_get_name(s); if (strstr(n, "mm") || strstr(n, "in")) { g_free(a->media); a->media = g_strdup(n); } }
  if (setup) {
    a->left = gtk_page_setup_get_left_margin(setup, GTK_UNIT_POINTS); a->right = gtk_page_setup_get_right_margin(setup, GTK_UNIT_POINTS);
    a->top = gtk_page_setup_get_top_margin(setup, GTK_UNIT_POINTS); a->bottom = gtk_page_setup_get_bottom_margin(setup, GTK_UNIT_POINTS);
  }
  g_ptr_array_add(p->papers, a);
}

static int paper_like(P *p, double w, double h) {
  for (guint i = 0; i < p->papers->len; i++) { Paper *a = p->papers->pdata[i]; if ((fabs(a->w - w) < 6 && fabs(a->h - h) < 6) || (fabs(a->h - w) < 6 && fabs(a->w - h) < 6)) return i; }
  return -1;
}

static void load_papers(P *p) {
  static const char *const usual[] = {"iso_a4", "na_letter", "iso_a3", "iso_a5", "iso_a6", "na_legal", "na_ledger", "na_executive", "iso_b5", "jis_b5", "iso_c5", "iso_dl", "na_number-10", "na_index-4x6", "na_5x7", NULL};
  g_ptr_array_set_size(p->papers, 0);
  GList *have = p->printer && gtk_printer_has_details(p->printer) ? gtk_printer_list_papers(p->printer) : NULL;
  for (int i = 0; usual[i]; i++) {
    GtkPaperSize *s = gtk_paper_size_new(usual[i]);
    if (!have) { if (i < 6) add_paper(p, s, NULL); }
    else for (GList *l = have; l; l = l->next) {
      GtkPaperSize *o = gtk_page_setup_get_paper_size(l->data);
      if (fabs(gtk_paper_size_get_width(o, GTK_UNIT_MM) - gtk_paper_size_get_width(s, GTK_UNIT_MM)) < 1.2 && fabs(gtk_paper_size_get_height(o, GTK_UNIT_MM) - gtk_paper_size_get_height(s, GTK_UNIT_MM)) < 1.2) { add_paper(p, s, l->data); break; }
    }
    gtk_paper_size_free(s);
  }
  for (GList *l = have; l && p->papers->len < 4; l = l->next) add_paper(p, gtk_page_setup_get_paper_size(l->data), l->data);
  g_list_free_full(have, g_object_unref);
  double w = 0, h = 0;
  if (p->open && p->n && !p->job.priv) w = h = 0;
  if (p->open && p->n) p->doc->ops->print_size(p->doc, &p->job, 0, &w, &h);
  int own = w > 0 ? paper_like(p, w, h) : -1;
  if (!PRINTING(p)) { p->paper = -1; return; }
  GtkPaperSize *def = NULL;
  GtkPageSetup *ds = gtk_printer_get_default_page_size(p->printer);
  def = ds ? gtk_paper_size_copy(gtk_page_setup_get_paper_size(ds)) : gtk_paper_size_new(gtk_paper_size_get_default());
  int usual_one = paper_like(p, gtk_paper_size_get_width(def, GTK_UNIT_POINTS), gtk_paper_size_get_height(def, GTK_UNIT_POINTS));
  gtk_paper_size_free(def);
  if (ds) g_object_unref(ds);
  p->paper = usual_one >= 0 ? usual_one : own >= 0 ? own : 0;
}

static gboolean parse(const char *t, int n, GArray *out) {
  char **part = g_strsplit_set(t, ",;", -1);
  gboolean ok = TRUE;
  for (char **q = part; *q && ok; q++) {
    char *s = g_strstrip(*q), *e;
    if (!*s) continue;
    for (char *d; (d = strstr(s, "–")) || (d = strstr(s, "—")); ) { *d = '-'; memmove(d + 1, d + 3, strlen(d + 3) + 1); }
    long a = 1, b;
    if (*s != '-') { a = strtol(s, &e, 10); if (e == s) { ok = FALSE; break; } s = e; }
    while (*s == ' ') s++;
    if (!*s) b = a;
    else if (*s == '-') { s++; while (*s == ' ') s++; if (!*s) b = n; else { b = strtol(s, &e, 10); if (e == s || *e) ok = FALSE; } }
    else ok = FALSE;
    if (!ok || a < 1 || b < 1) { ok = FALSE; break; }
    if (a <= b) for (long i = a; i <= MIN(b, n); i++) { int v = i - 1; g_array_append_val(out, v); }
    else for (long i = MIN(a, n); i >= b; i--) { int v = i - 1; g_array_append_val(out, v); }
  }
  g_strfreev(part);
  return ok && out->len > 0;
}

static void job_close(P *p) { if (p->open) p->doc->ops->print_end(p->doc, &p->job); p->open = FALSE; p->n = 0; }

static void paper_size(P *p, double *w, double *h) {
  const char *usual = gtk_paper_size_get_default();
  if (p->paper >= 0) { Paper *a = p->papers->pdata[p->paper]; *w = a->w; *h = a->h; }
  else { GtkPaperSize *s = gtk_paper_size_new(usual); *w = gtk_paper_size_get_width(s, GTK_UNIT_POINTS); *h = gtk_paper_size_get_height(s, GTK_UNIT_POINTS); gtk_paper_size_free(s); }
  if (p->turn == TURN_SIDE) { double t = *w; *w = *h; *h = t; }
}

static void job_open(P *p) {
  GError *error = NULL;
  job_close(p);
  memset(&p->job, 0, sizeof p->job);
  paper_size(p, &p->job.paper_w, &p->job.paper_h);
  p->job.margin = MM(15);
  p->job.choice = p->choice;
  p->n = p->doc->ops->print_begin(p->doc, &p->job, &error);
  p->open = p->n > 0;
  gtk_label_set_text(GTK_LABEL(p->say), p->open ? "" : error ? error->message : _("Печатать нечего"));
  g_clear_error(&error);
}

static void pick_pages(P *p) {
  g_array_set_size(p->pages, 0);
  if (!p->open) return;
  gboolean ok = TRUE;
  if (p->what == PAGES_SOME && p->range && *p->range) ok = parse(p->range, p->n, p->pages);
  else if (p->what == PAGES_THIS) { int v = CLAMP(p->job.current ? p->job.current - 1 : p->doc->ops->get_page ? p->doc->ops->get_page(p->doc) : 0, 0, p->n - 1); g_array_append_val(p->pages, v); }
  else for (int i = 0; i < p->n; i++) g_array_append_val(p->pages, i);
  gtk_label_set_text(GTK_LABEL(p->say), ok ? "" : _("Напишите номера так: 1-3, 5, 8-"));
  if (!ok) g_array_set_size(p->pages, 0);
}

static int sheets(P *p) { return (p->pages->len + p->nup - 1) / p->nup; }

static void grid(int nup, gboolean side, int *c, int *r) {
  int a = nup == 2 ? 1 : nup == 4 ? 2 : nup == 6 ? 2 : nup == 9 ? 3 : 1, b = nup / a;
  *c = side ? b : a; *r = side ? a : b;
}

static void sheet_size(P *p, int sheet, double *W, double *H) {
  double w, h, pw = 1, ph = 1;
  int first = g_array_index(p->pages, int, sheet * p->nup);
  p->doc->ops->print_size(p->doc, &p->job, first, &pw, &ph);
  if (p->paper < 0 && p->nup == 1) { *W = pw; *H = ph; if (p->turn && (p->turn == TURN_SIDE) != (pw > ph) && pw != ph) { *W = ph; *H = pw; } return; }
  paper_size(p, &w, &h);
  double lo = MIN(w, h), hi = MAX(w, h);
  gboolean side = p->turn == TURN_SIDE;
  if (p->turn == TURN_AUTO) side = p->nup == 2 || p->nup == 6 ? pw <= ph : pw > ph;
  *W = side ? hi : lo; *H = side ? lo : hi;
}

static void draw_sheet(P *p, int sheet, cairo_t *cr) {
  double W, H;
  sheet_size(p, sheet, &W, &H);
  gboolean own = p->paper < 0 && p->nup == 1;
  Paper *a = p->paper >= 0 ? p->papers->pdata[p->paper] : NULL;
  double edge = own ? 0 : a ? MIN(MAX(MAX(a->left, a->right), MAX(a->top, a->bottom)), MM(13)) : 0;
  int c, r;
  grid(p->nup, W > H, &c, &r);
  double gap = p->nup > 1 ? MM(5) : 0, out = p->nup > 1 ? MAX(edge, MM(8)) : 0, cw = (W - 2 * out - gap * (c - 1)) / c, ch = (H - 2 * out - gap * (r - 1)) / r;
  for (int k = 0; k < p->nup; k++) {
    guint i = sheet * p->nup + k;
    if (i >= p->pages->len) break;
    int page = g_array_index(p->pages, int, i);
    double w = 1, h = 1;
    p->doc->ops->print_size(p->doc, &p->job, page, &w, &h);
    double x = out + (k % c) * (cw + gap), y = out + (k / c) * (ch + gap), s = MIN(cw / w, ch / h);
    if (p->nup == 1 && !own) {
      gboolean same = fabs(w - W) < 6 && fabs(h - H) < 6;
      if (p->whole || same) s = same ? MIN(s, 1) : 1;
      else s = MIN((W - 2 * edge) / w, (H - 2 * edge) / h);
    }
    cairo_save(cr);
    cairo_translate(cr, x + (cw - w * s) / 2, y + (ch - h * s) / 2);
    cairo_scale(cr, s, s);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_clip(cr);
    cairo_save(cr);
    p->doc->ops->print_page(p->doc, &p->job, page, cr);
    cairo_restore(cr);
    cairo_restore(cr);
    if (p->nup > 1) { cairo_set_source_rgb(cr, .72, .72, .72); cairo_set_line_width(cr, .5); cairo_rectangle(cr, x + (cw - w * s) / 2, y + (ch - h * s) / 2, w * s, h * s); cairo_stroke(cr); }
  }
}

static gboolean view_draw(GtkWidget *v, cairo_t *cr, P *p) {
  int aw = gtk_widget_get_allocated_width(v), ah = gtk_widget_get_allocated_height(v), k = gtk_widget_get_scale_factor(v);
  od_src_canvas(cr);
  cairo_paint(cr);
  if (!p->open || !p->pages->len) return TRUE;
  double W, H;
  sheet_size(p, p->sheet, &W, &H);
  double s = MIN((aw - 36) / W, (ah - 36) / H);
  int w = MAX(1, lround(W * s)), h = MAX(1, lround(H * s)), x = (aw - w) / 2, y = (ah - h) / 2;
  if (!p->shown || p->shown_sheet != p->sheet || p->shown_w != w * k) {
    if (p->shown) cairo_surface_destroy(p->shown);
    p->shown = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w * k, h * k);
    p->shown_sheet = p->sheet; p->shown_w = w * k;
    cairo_t *c = cairo_create(p->shown);
    cairo_set_source_rgb(c, 1, 1, 1);
    cairo_paint(c);
    cairo_scale(c, w * k / W, h * k / H);
    draw_sheet(p, p->sheet, c);
    if (p->grey && PRINTING(p)) { cairo_identity_matrix(c); cairo_set_operator(c, CAIRO_OPERATOR_HSL_SATURATION); cairo_set_source_rgb(c, .5, .5, .5); cairo_paint(c); }
    cairo_destroy(c);
    cairo_surface_set_device_scale(p->shown, k, k);
  }
  if (p->nup > 0 && p->sheet + 1 < sheets(p)) { od_src(cr, .42, 1); cairo_rectangle(cr, x + 5, y + 5, w, h); cairo_fill(cr); }
  od_src(cr, .3, 1);
  cairo_rectangle(cr, x - 1, y - 1, w + 2, h + 2);
  cairo_fill(cr);
  cairo_set_source_surface(cr, p->shown, x, y);
  cairo_paint(cr);
  return TRUE;
}

static void stale(P *p) { g_clear_pointer(&p->shown, cairo_surface_destroy); gtk_widget_queue_draw(p->view); }

static void show_count(P *p) {
  int n = p->open ? sheets(p) : 0;
  p->sheet = CLAMP(p->sheet, 0, MAX(0, n - 1));
  char *t = n ? g_strdup_printf(_("%d из %d"), p->sheet + 1, n) : g_strdup("");
  gtk_label_set_text(GTK_LABEL(p->count), t);
  g_free(t);
  gtk_widget_set_sensitive(p->go, n > 0);
  gtk_button_set_label(GTK_BUTTON(p->go), PRINTING(p) ? _("Печатать") : _("Сохранить PDF"));
}

static void refresh(P *p) { pick_pages(p); show_count(p); stale(p); }
static void reopen(P *p) { job_open(p); refresh(p); }

static void leaf(P *p, int d) { int n = sheets(p), to = CLAMP(p->sheet + d, 0, MAX(0, n - 1)); if (to == p->sheet) return; p->sheet = to; show_count(p); gtk_widget_queue_draw(p->view); }
static void on_back(GtkWidget *b, P *p) { leaf(p, -1); }
static void on_on(GtkWidget *b, P *p) { leaf(p, 1); }
static gboolean on_wheel(GtkWidget *v, GdkEventScroll *e, P *p) {
  double dx, dy = 0;
  if (gdk_event_get_scroll_deltas((GdkEvent *)e, &dx, &dy)) { static double sum; sum += dy; if (fabs(sum) >= 1) { leaf(p, sum > 0 ? 1 : -1); sum = 0; } }
  else if (e->direction == GDK_SCROLL_UP || e->direction == GDK_SCROLL_DOWN) leaf(p, e->direction == GDK_SCROLL_UP ? -1 : 1);
  return TRUE;
}

static void field(GtkWidget *form, const char *name, GtkWidget *w) {
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5), *l = gtk_label_new(name);
  od_css(l, "od-print-name");
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_box_pack_start(GTK_BOX(v), l, FALSE, FALSE, 0);
  gtk_widget_set_halign(w, GTK_ALIGN_START);
  if (GTK_IS_BUTTON(w)) od_css(w, "od-print-pick");
  gtk_box_pack_start(GTK_BOX(v), w, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(form), v, FALSE, FALSE, 0);
}

static void fields(GtkWidget *form, const char *an, GtkWidget *a, const char *bn, GtkWidget *b) {
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
  field(h, an, a);
  field(h, bn, b);
  gtk_box_pack_start(GTK_BOX(form), h, FALSE, FALSE, 0);
}

static gboolean rebuild(gpointer d) { P *p = d; p->later = 0; if (!p->gone) { build_form(p); refresh(p); } unref(p); return G_SOURCE_REMOVE; }
static void form_soon(P *p) { if (p->later || p->gone) return; p->refs++; p->later = g_idle_add(rebuild, p); }

static void on_details(GtkPrinter *pr, gboolean ok, P *p) { if (p->printer == pr && !p->gone) { load_papers(p); job_open(p); form_soon(p); } }

static void use_printer(P *p, GtkPrinter *pr) {
  if (p->details) g_signal_handler_disconnect(p->printer, p->details);
  p->details = 0;
  p->printer = pr;
  if (pr && !gtk_printer_has_details(pr)) {
    p->details = g_signal_connect(pr, "details-acquired", G_CALLBACK(on_details), p);
    gtk_printer_request_details(pr);
  }
  load_papers(p);
}

static void set_target(GtkWidget *d, int i, gpointer data) {
  P *p = data;
  p->chosen = TRUE;
#ifdef OD_HAVE_UNIX_PRINT
  use_printer(p, i < (int)p->printers->len ? p->printers->pdata[i] : NULL);
  od_setting_set_string("print_to", p->printer ? gtk_printer_get_name(p->printer) : "pdf");
#else
  p->sys = i == 0;
  load_papers(p);
  od_setting_set_string("print_to", p->sys ? "system" : "pdf");
#endif
  job_open(p);
  form_soon(p);
}
static void set_choice(GtkWidget *d, int i, gpointer data) { P *p = data; p->choice = i; p->sheet = 0; reopen(p); }
static void set_paper(GtkWidget *d, int i, gpointer data) { P *p = data; p->paper = PRINTING(p) ? i : i - 1; reopen(p); }
static void set_what(int i, gpointer data) { P *p = data; p->what = i; p->sheet = 0; gtk_widget_set_visible(p->entry, i == PAGES_SOME); if (i == PAGES_SOME) gtk_widget_grab_focus(p->entry); refresh(p); }
static void set_range(GtkWidget *e, P *p) { g_free(p->range); p->range = g_strdup(gtk_entry_get_text(GTK_ENTRY(e))); p->sheet = 0; refresh(p); }
static void set_turn(int i, gpointer data) { P *p = data; p->turn = i; reopen(p); }
static const int nups[] = {1, 2, 4, 6, 9};
static void set_nup(int i, gpointer data) { P *p = data; p->nup = nups[i]; p->sheet = 0; refresh(p); }
static void set_copies(GtkWidget *w, double v, gpointer data) { ((P *)data)->copies = v; }
static void set_sides(int i, gpointer data) { ((P *)data)->sides = i; }
static void set_grey(int i, gpointer data) { ((P *)data)->grey = i; stale(data); }
static void set_whole(int i, gpointer data) { ((P *)data)->whole = i; stale(data); }

static void build_form(P *p) {
  GtkWidget *f = p->form;
  GList *k = gtk_container_get_children(GTK_CONTAINER(f));
  for (GList *l = k; l; l = l->next) gtk_widget_destroy(l->data);
  g_list_free(k);
  const char **to = g_new0(const char *, p->printers->len + 1);
  int at = p->printers->len;
  for (guint i = 0; i < p->printers->len; i++) {
    GtkPrinter *q = p->printers->pdata[i];
    const char *d = gtk_printer_get_description(q);
    to[i] = d && *d ? d : gtk_printer_get_name(q);
    for (guint j = 0; j < i; j++) if (!strcmp(to[j], to[i])) to[i] = gtk_printer_get_name(q);
    if (q == p->printer) at = i;
  }
  to[p->printers->len] = _("Файл PDF");
#ifdef OD_HAVE_UNIX_PRINT
  field(f, _("Куда"), od_dropdown_new(to, p->printers->len + 1, at, set_target, p));
#else
  const char *sys[] = {_("Принтер…"), _("Файл PDF")};
  field(f, _("Куда"), od_dropdown_new(sys, 2, p->sys ? 0 : 1, set_target, p));
  (void)at;
#endif
  g_free(to);
  const char *note = NULL;
  if (!p->printer) { if (p->listed && !p->printers->len) note = _("Принтеры не найдены. Подключите принтер в настройках системы, и он появится здесь."); }
  else if (!gtk_printer_is_accepting_jobs(p->printer)) note = _("Этот принтер сейчас не принимает задания.");
  else if (gtk_printer_is_paused(p->printer)) note = _("Принтер на паузе: задание подождёт в очереди.");
  if (note) {
    GtkWidget *l = gtk_label_new(note);
    od_css(l, "od-print-note");
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 38);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_box_pack_start(GTK_BOX(f), l, FALSE, FALSE, 0);
  }
  if (p->choices && p->choices[0] && p->choices[1]) field(f, _("Что"), od_dropdown_new(p->choices, g_strv_length((char **)p->choices), p->choice, set_choice, p));
  GtkWidget *pg = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  const char *what[] = {_("Все"), _("Текущая"), _("Выбрать")};
  gtk_box_pack_start(GTK_BOX(pg), od_segment_new(what, 3, p->what, set_what, p), FALSE, FALSE, 0);
  p->entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(p->entry), "1-3, 5, 8-");
  gtk_entry_set_text(GTK_ENTRY(p->entry), p->range ? p->range : "");
  g_signal_connect(p->entry, "changed", G_CALLBACK(set_range), p);
  gtk_box_pack_start(GTK_BOX(pg), p->entry, FALSE, FALSE, 0);
  field(f, _("Страницы"), pg);
  int own = PRINTING(p) ? 0 : 1, np = p->papers->len + own;
  const char **names = g_new0(const char *, np + 1);
  if (own) names[0] = _("Как в документе");
  for (guint i = 0; i < p->papers->len; i++) names[i + own] = ((Paper *)p->papers->pdata[i])->name;
  GtkWidget *paper = od_dropdown_new(names, np, p->paper + own, set_paper, p);
  if (PRINTING(p)) fields(f, _("Копии"), od_stepper_new(p->copies, 1, 999, set_copies, p), _("Бумага"), paper);
  else field(f, _("Бумага"), paper);
  g_free(names);
  const char *turn[] = {_("Авто"), _("Книжная"), _("Альбомная")};
  field(f, _("Ориентация"), od_segment_new(turn, 3, p->turn, set_turn, p));
  const char *many[] = {"1", "2", "4", "6", "9"};
  int ni = 0;
  for (int i = 0; i < 5; i++) if (nups[i] == p->nup) ni = i;
  field(f, _("Страниц на листе"), od_segment_new(many, 5, ni, set_nup, p));
  if (PRINTING(p)) {
    const char *size[] = {_("Вписать в лист"), "100%"};
    GtkWidget *scale = od_segment_new(size, 2, p->whole, set_whole, p);
    const char *grey[] = {_("Цветная"), _("Чёрно-белая")};
    field(f, _("Масштаб"), scale);
    field(f, _("Цвет"), od_segment_new(grey, 2, p->grey, set_grey, p));
    const char *sides[] = {_("Нет"), _("По длинному краю"), _("По короткому")};
    field(f, _("Двусторонняя"), od_segment_new(sides, 3, p->sides, set_sides, p));
  }
  gtk_widget_show_all(f);
  gtk_widget_set_visible(p->entry, p->what == PAGES_SOME);
}

#ifdef OD_HAVE_UNIX_PRINT

static gboolean printer_found(GtkPrinter *pr, gpointer data) {
  P *p = data;
  if (p->gone) return TRUE;
  if (gtk_printer_is_virtual(pr) || !gtk_printer_accepts_pdf(pr)) return FALSE;
  for (guint i = 0; i < p->printers->len; i++) if (gtk_printer_compare(p->printers->pdata[i], pr) == 0) return FALSE;
  guint at = gtk_printer_is_default(pr) ? 0 : p->printers->len;
  g_ptr_array_insert(p->printers, at, g_object_ref(pr));
  char *last = od_setting_string("print_to", "");
  if (!p->chosen && strcmp(last, "pdf") && (!p->printer || !strcmp(last, gtk_printer_get_name(pr)) || (!*last && gtk_printer_is_default(pr)))) { use_printer(p, pr); job_open(p); }
  g_free(last);
  form_soon(p);
  return FALSE;
}
static void printers_done(gpointer data) { P *p = data; p->listed = TRUE; form_soon(p); unref(p); }
#endif

static gboolean keep_going(P *p, int done, int all) {
  static gint64 last;
  gint64 now = g_get_monotonic_time();
  if (now - last < 40000) return !p->gone;
  last = now;
  gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(p->bar), (double)done / MAX(1, all));
  for (int i = 0; i < 50 && g_main_context_pending(NULL); i++) g_main_context_iteration(NULL, FALSE);
  return !p->gone;
}

static gboolean write_pdf(P *p, const char *path, GError **error) {
  if (p->doc->ops->print_pdf && p->nup == 1 && p->paper < 0 && !p->turn) return p->doc->ops->print_pdf(p->doc, &p->job, (int *)p->pages->data, p->pages->len, path, error);
  double W = 595, H = 842;
  int n = sheets(p);
  sheet_size(p, 0, &W, &H);
  cairo_surface_t *f = cairo_pdf_surface_create(path, W, H);
  char *t = g_path_get_basename(p->title);
  cairo_pdf_surface_set_metadata(f, CAIRO_PDF_METADATA_TITLE, t);
  cairo_pdf_surface_set_metadata(f, CAIRO_PDF_METADATA_CREATOR, "Docs " OD_VERSION);
  g_free(t);
  gboolean on = TRUE;
  for (int i = 0; i < n && on; i++) {
    sheet_size(p, i, &W, &H);
    cairo_pdf_surface_set_size(f, W, H);
    cairo_t *cr = cairo_create(f);
    draw_sheet(p, i, cr);
    cairo_show_page(cr);
    cairo_status_t st = cairo_status(cr);
    cairo_destroy(cr);
    if (st) { g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", cairo_status_to_string(st)); on = FALSE; break; }
    if (!keep_going(p, i + 1, n)) { g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, ""); on = FALSE; }
  }
  cairo_surface_finish(f);
  if (on && cairo_surface_status(f)) { g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", cairo_status_to_string(cairo_surface_status(f))); on = FALSE; }
  cairo_surface_destroy(f);
  return on;
}

G_GNUC_UNUSED static char *private_file(void) {
  const char *dir = g_get_user_runtime_dir();
  char *path = g_build_filename(dir && g_access(dir, W_OK) == 0 ? dir : g_get_tmp_dir(), "docs-print-XXXXXX.pdf", NULL);
  int fd = g_mkstemp_full(path, O_RDWR, 0600);
  if (fd < 0) { g_free(path); return NULL; }
  close(fd);
  return path;
}

#ifdef OD_HAVE_UNIX_PRINT
typedef struct { GtkWidget *window; char *file; } Sent;
static void sent(GtkPrintJob *job, gpointer data, const GError *error) {
  Sent *s = data;
  if (gtk_widget_get_mapped(s->window)) {
    if (error) { const char *labels[] = {"OK"}; od_confirm(s->window, _("Не удалось напечатать"), error->message, labels, 1); }
    else od_cheer(s->window, OD_CHEER_SAVED, _("Отправлено на печать"));
  }
}
static void sent_free(gpointer data) { Sent *s = data; g_unlink(s->file); g_free(s->file); g_object_unref(s->window); g_free(s); }

static void send_job(P *p) {
  GError *error = NULL;
  char *file = private_file();
  if (!file) return;
  int paper = p->paper;
  gboolean plain = p->doc->ops->print_pdf && p->nup == 1 && !p->whole && !p->turn;
  if (plain) p->paper = -1;
  gboolean ok = write_pdf(p, file, &error);
  p->paper = paper;
  GtkPrintSettings *set = gtk_print_settings_new();
  Paper *a = p->papers->pdata[p->paper];
  gtk_print_settings_set(set, "cups-media", a->media);
  gtk_print_settings_set(set, "cups-sides", p->sides == 0 ? "one-sided" : p->sides == 1 ? "two-sided-long-edge" : "two-sided-short-edge");
  gtk_print_settings_set_duplex(set, p->sides == 0 ? GTK_PRINT_DUPLEX_SIMPLEX : p->sides == 1 ? GTK_PRINT_DUPLEX_HORIZONTAL : GTK_PRINT_DUPLEX_VERTICAL);
  gtk_print_settings_set_use_color(set, !p->grey);
  if (p->grey) gtk_print_settings_set(set, "cups-print-color-mode", "monochrome");
  gtk_print_settings_set(set, "cups-print-scaling", plain ? "auto" : "none");
  if (plain) gtk_print_settings_set(set, "cups-fit-to-page", "true");
  GtkPageSetup *ps = gtk_page_setup_new();
  GtkPaperSize *size = gtk_paper_size_new_custom(a->name, a->name, a->w, a->h, GTK_UNIT_POINTS);
  gtk_page_setup_set_paper_size(ps, size);
  gtk_print_settings_set_paper_size(set, size);
  gtk_paper_size_free(size);
  if (ok) {
    GtkPrintJob *job = gtk_print_job_new(p->title, p->printer, set, ps);
    ok = gtk_print_job_set_source_file(job, file, &error);
    if (ok) {
      gtk_print_job_set_num_copies(job, p->copies);
      gtk_print_job_set_collate(job, TRUE);
      Sent *s = g_new0(Sent, 1);
      *s = (Sent){g_object_ref(p->window), file};
      gtk_print_job_send(job, sent, s, sent_free);
      file = NULL;
    }
    g_object_unref(job);
  }
  if (file) { g_unlink(file); g_free(file); }
  if (!ok && !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { const char *labels[] = {"OK"}; od_confirm(p->window, _("Не удалось напечатать"), error ? error->message : NULL, labels, 1); }
  g_clear_error(&error);
  g_object_unref(ps); g_object_unref(set);
}

#else
static void op_begin(GtkPrintOperation *op, GtkPrintContext *c, P *p) { gtk_print_operation_set_n_pages(op, sheets(p)); }
static void op_page(GtkPrintOperation *op, GtkPrintContext *c, int sheet, P *p) {
  double W, H, cw = gtk_print_context_get_width(c), ch = gtk_print_context_get_height(c);
  sheet_size(p, sheet, &W, &H);
  cairo_t *cr = gtk_print_context_get_cairo_context(c);
  double k = MIN(cw / W, ch / H);
  cairo_save(cr);
  cairo_translate(cr, (cw - W * k) / 2, (ch - H * k) / 2);
  cairo_scale(cr, k, k);
  draw_sheet(p, sheet, cr);
  cairo_restore(cr);
  keep_going(p, sheet + 1, sheets(p));
}
static void op_setup(GtkPrintOperation *op, GtkPrintContext *c, int sheet, GtkPageSetup *ps, P *p) {
  double W, H;
  sheet_size(p, sheet, &W, &H);
  gtk_page_setup_set_orientation(ps, W > H ? GTK_PAGE_ORIENTATION_LANDSCAPE : GTK_PAGE_ORIENTATION_PORTRAIT);
}

static void send_job(P *p) {
  GtkPrintOperation *op = gtk_print_operation_new();
  GtkPrintSettings *set = gtk_print_settings_new();
  GtkPageSetup *ps = gtk_page_setup_new();
  double W = 595, H = 842;
  sheet_size(p, 0, &W, &H);
  Paper *a = p->paper >= 0 ? p->papers->pdata[p->paper] : NULL;
  GtkPaperSize *size = gtk_paper_size_new_custom("docs", a ? a->name : "", MIN(W, H), MAX(W, H), GTK_UNIT_POINTS);
  gtk_page_setup_set_paper_size_and_default_margins(ps, size);
  gtk_print_settings_set_paper_size(set, size);
  gtk_paper_size_free(size);
  gtk_print_settings_set_n_copies(set, p->copies);
  gtk_print_settings_set_collate(set, TRUE);
  gtk_print_settings_set_use_color(set, !p->grey);
  gtk_print_settings_set_duplex(set, p->sides == 0 ? GTK_PRINT_DUPLEX_SIMPLEX : p->sides == 1 ? GTK_PRINT_DUPLEX_HORIZONTAL : GTK_PRINT_DUPLEX_VERTICAL);
  gtk_print_operation_set_print_settings(op, set);
  gtk_print_operation_set_default_page_setup(op, ps);
  gtk_print_operation_set_use_full_page(op, TRUE);
  gtk_print_operation_set_unit(op, GTK_UNIT_POINTS);
  gtk_print_operation_set_job_name(op, p->title);
  g_signal_connect(op, "begin-print", G_CALLBACK(op_begin), p);
  g_signal_connect(op, "draw-page", G_CALLBACK(op_page), p);
  g_signal_connect(op, "request-page-setup", G_CALLBACK(op_setup), p);
  GError *error = NULL;
  GtkPrintOperationResult r = gtk_print_operation_run(op, GTK_PRINT_OPERATION_ACTION_PRINT_DIALOG, GTK_WINDOW(p->dialog), &error);
  if (r == GTK_PRINT_OPERATION_RESULT_APPLY) od_cheer(p->window, OD_CHEER_SAVED, _("Отправлено на печать"));
  else if (r == GTK_PRINT_OPERATION_RESULT_ERROR) { const char *labels[] = {"OK"}; od_confirm(p->window, _("Не удалось напечатать"), error ? error->message : NULL, labels, 1); }
  g_clear_error(&error);
  g_object_unref(ps); g_object_unref(set); g_object_unref(op);
}
#endif

static gboolean save_pdf(P *p) {
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Сохранить как PDF"), GTK_WINDOW(p->dialog), GTK_FILE_CHOOSER_ACTION_SAVE, _("Сохранить"), _("Отмена"));
  gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(n), TRUE);
  char *dir = g_path_get_dirname(p->doc->path), *base = g_strdup(p->title), *dot = strrchr(base, '.');
  char *cache = g_build_filename(g_get_user_cache_dir(), NULL);
  const char *docs = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS);
  if (g_str_has_prefix(dir, cache)) { g_free(dir); dir = g_strdup(docs ? docs : g_get_home_dir()); }
  if (dot && dot > base) *dot = 0;
  char *name = g_strdup_printf("%s.pdf", base);
  char *full = g_build_filename(dir, name, NULL);
  if (!strcmp(full, p->doc->path)) { g_free(name); name = g_strdup_printf(_("%s (копия).pdf"), base); }
  gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(n), dir);
  gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(n), name);
  char *path = NULL;
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
  g_object_unref(n);
  g_free(dir); g_free(base); g_free(name); g_free(full); g_free(cache);
  if (!path) return FALSE;
  GError *error = NULL;
  char *low = g_ascii_strdown(path, -1);
  if (!g_str_has_suffix(low, ".pdf")) { char *q = g_strconcat(path, ".pdf", NULL); g_free(path); path = q; }
  g_free(low);
  gboolean ok = FALSE;
  if (!strcmp(path, p->doc->path)) g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_EXISTS, _("Этот файл сейчас открыт. Выберите другое имя."));
  else {
    char *d = g_path_get_dirname(path), *tmp = g_build_filename(d, ".docs-XXXXXX.pdf", NULL);
    int fd = g_mkstemp_full(tmp, O_RDWR, 0666);
    if (fd < 0) g_set_error(&error, G_IO_ERROR, g_io_error_from_errno(errno), "%s", g_strerror(errno));
    else {
      close(fd);
      ok = write_pdf(p, tmp, &error);
      if (ok && g_rename(tmp, path)) { g_set_error(&error, G_IO_ERROR, g_io_error_from_errno(errno), "%s", g_strerror(errno)); ok = FALSE; }
      if (!ok) g_unlink(tmp);
    }
    g_free(d); g_free(tmp);
  }
  g_free(path);
  if (ok) { od_cheer(p->window, OD_CHEER_SAVED, _("PDF сохранён")); return TRUE; }
  gboolean quit = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  if (!quit) { const char *labels[] = {"OK"}; od_confirm(p->dialog, _("Не удалось сохранить PDF"), error ? error->message : NULL, labels, 1); }
  g_clear_error(&error);
  return quit;
}

gboolean od_print_can(OdDoc *d) { return d && d->ops->print_begin && d->ops->print_page && d->ops->print_size && d->ops->print_end; }

static GMainLoop *loop;
static int answer;
static void on_button(GtkWidget *b, P *p) { answer = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "od-resp")); if (answer) p->gone = TRUE; g_main_loop_quit(loop); }
static gboolean on_close(GtkWidget *w, GdkEvent *e, P *p) { answer = 1; p->gone = TRUE; g_main_loop_quit(loop); return TRUE; }
static gboolean on_key(GtkWidget *w, GdkEventKey *e, P *p) {
  if (e->keyval == GDK_KEY_Escape) return on_close(w, NULL, p);
  if (e->keyval == GDK_KEY_Page_Down) { leaf(p, 1); return TRUE; }
  if (e->keyval == GDK_KEY_Page_Up) { leaf(p, -1); return TRUE; }
  if ((e->keyval == GDK_KEY_Return || e->keyval == GDK_KEY_KP_Enter) && gtk_widget_get_sensitive(p->go)) { answer = 0; g_main_loop_quit(loop); return TRUE; }
  return FALSE;
}

void od_print(GtkWidget *window, OdDoc *doc, const char *title, gboolean pdf) {
  if (!od_print_can(doc) || loop || od_quiet) return;
  od_css_add(".od-print-name { color: #929292; font-size: 13px; font-weight: 600; }"
             "dialog.od-dialog button.od-print-pick { border: 1px solid #262626; border-radius: 9px; min-height: 34px; }"
             "dialog.od-dialog .od-print-note { color: #b9b9b9; font-size: 13px; }"
             "dialog.od-dialog .od-print-say { color: #ff5a68; font-size: 13px; font-weight: 600; }"
             "dialog.od-dialog progressbar.od-print-bar trough { min-height: 3px; border: none; background: #1c1c1c; }"
             "dialog.od-dialog progressbar.od-print-bar progress { min-height: 3px; border: none; background: #fff; }");
  P *p = g_new0(P, 1);
  p->refs = 1;
  p->window = window; p->doc = doc; p->title = g_strdup(title);
  p->printers = g_ptr_array_new_with_free_func(g_object_unref);
  p->papers = g_ptr_array_new_with_free_func(paper_free);
  p->pages = g_array_new(FALSE, FALSE, sizeof(int));
  p->paper = -1; p->nup = 1; p->copies = 1;
  p->chosen = pdf;
#ifndef OD_HAVE_UNIX_PRINT
  char *last = od_setting_string("print_to", "");
  p->sys = !pdf && strcmp(last, "pdf");
  g_free(last);
#endif
  if (doc->ops->print_choices) p->choices = doc->ops->print_choices(doc, &p->choice);
  GtkWidget *content, *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 22), *left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *sw = gtk_scrolled_window_new(NULL, NULL), *turn = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  const char *labels[] = {_("Сохранить PDF"), _("Отмена")};
  p->dialog = od_dialog_open(window, pdf ? _("Сохранить как PDF") : _("Печать"), NULL, &content, labels, 2);
  int ww = gtk_widget_get_allocated_width(window), wh = gtk_widget_get_allocated_height(window);
  p->view = gtk_drawing_area_new();
  gtk_widget_set_size_request(p->view, CLAMP(ww - 520, 220, 460), CLAMP(wh - (od_pixels_on() ? 290 : 240), 240, 640));
  gtk_widget_add_events(p->view, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
  g_signal_connect(p->view, "draw", G_CALLBACK(view_draw), p);
  g_signal_connect(p->view, "scroll-event", G_CALLBACK(on_wheel), p);
  GtkWidget *back = od_button_new("chevron-left", OD_ICON_EDIT), *on = od_button_new("chevron-right", OD_ICON_EDIT);
  g_signal_connect(back, "clicked", G_CALLBACK(on_back), p);
  g_signal_connect(on, "clicked", G_CALLBACK(on_on), p);
  p->count = gtk_label_new("");
  gtk_label_set_width_chars(GTK_LABEL(p->count), 10);
  gtk_box_pack_start(GTK_BOX(turn), back, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(turn), p->count, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(turn), on, FALSE, FALSE, 0);
  gtk_widget_set_halign(turn, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(left), p->view, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(left), turn, FALSE, FALSE, 0);
  p->form = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_end(p->form, 12);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(sw), p->form);
  gtk_widget_set_size_request(sw, 330, -1);
  gtk_box_pack_start(GTK_BOX(h), left, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(h), sw, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(content), h, TRUE, TRUE, 6);
  p->say = gtk_label_new("");
  gtk_label_set_xalign(GTK_LABEL(p->say), 0);
  gtk_label_set_line_wrap(GTK_LABEL(p->say), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(p->say), 60);
  od_css(p->say, "od-print-say");
  gtk_box_pack_start(GTK_BOX(content), p->say, FALSE, FALSE, 0);
  p->bar = gtk_progress_bar_new();
  od_css(p->bar, "od-print-bar");
  gtk_widget_set_no_show_all(p->bar, TRUE);
  gtk_box_pack_start(GTK_BOX(content), p->bar, FALSE, FALSE, 0);
  GList *b = gtk_container_get_children(GTK_CONTAINER(g_object_get_data(G_OBJECT(p->dialog), "od-bar")));
  for (GList *l = b; l; l = l->next) {
    g_signal_handlers_disconnect_matched(l->data, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, p->dialog);
    g_signal_connect(l->data, "clicked", G_CALLBACK(on_button), p);
    if (!GPOINTER_TO_INT(g_object_get_data(G_OBJECT(l->data), "od-resp"))) p->go = l->data;
  }
  g_list_free(b);
  GtkWidget *fig = od_figure_new(OD_FIG_PRINT), *bar = g_object_get_data(G_OBJECT(p->dialog), "od-bar");
  gtk_widget_set_halign(fig, GTK_ALIGN_START);
  gtk_widget_set_hexpand(fig, TRUE);
  gtk_box_pack_start(GTK_BOX(bar), fig, TRUE, TRUE, 0);
  gtk_box_reorder_child(GTK_BOX(bar), fig, 0);
  gtk_widget_set_halign(bar, GTK_ALIGN_FILL);
  gtk_widget_set_margin_start(bar, 22);
  b = gtk_container_get_children(GTK_CONTAINER(bar));
  for (GList *l = b; l; l = l->next) if (l->data != fig) gtk_widget_set_valign(l->data, GTK_ALIGN_END);
  g_list_free(b);
  g_signal_connect(p->dialog, "delete-event", G_CALLBACK(on_close), p);
  g_signal_connect(p->dialog, "key-press-event", G_CALLBACK(on_key), p);
  load_papers(p);
  job_open(p);
  build_form(p);
  refresh(p);
#ifdef OD_HAVE_UNIX_PRINT
  p->refs++;
  gtk_enumerate_printers(printer_found, p, printers_done, FALSE);
#endif
  gtk_widget_show_all(p->dialog);
  gtk_widget_set_visible(p->entry, p->what == PAGES_SOME);
  loop = g_main_loop_new(NULL, FALSE);
  for (;;) {
    answer = 1;
    g_main_loop_run(loop);
    if (answer || !p->open || !p->pages->len) { if (answer) break; continue; }
    gtk_widget_set_sensitive(p->go, FALSE);
    gtk_widget_set_sensitive(h, FALSE);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(p->bar), 0);
    gtk_widget_show(p->bar);
    gboolean done = TRUE;
    if (PRINTING(p)) send_job(p); else done = save_pdf(p);
    if (done || p->gone) break;
    gtk_widget_hide(p->bar);
    gtk_widget_set_sensitive(h, TRUE);
    gtk_widget_set_sensitive(p->go, TRUE);
  }
  p->gone = TRUE;
  g_clear_pointer(&loop, g_main_loop_unref);
  use_printer(p, NULL);
  job_close(p);
  g_clear_pointer(&p->shown, cairo_surface_destroy);
  gtk_widget_destroy(p->dialog);
  unref(p);
}

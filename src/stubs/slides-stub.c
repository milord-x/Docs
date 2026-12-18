#include "doc.h"
OdDoc *od_slides_open(const char *path, GError **error) {
  g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Module not built");
  return NULL;
}

#include "slides/pdf-read.h"
gboolean sl_pdf_import(const char *pdf, const char *password, const char *pptx, SlPdfProgress *progress, SlPdfReport *report, GError **error) {
  g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Module not built");
  return FALSE;
}
void sl_pdf_report_clear(SlPdfReport *r) {}
char *sl_pdf_report_text(const SlPdfReport *r) { return g_strdup(""); }
int sl_pdf_cli(int argc, char **argv) { return 1; }

#include "slides/pdf-edit.h"
PdfObjects *pdfobj_new(PageView *pv) { return NULL; }
void pdfobj_free(PdfObjects *po) {}
gboolean pdfobj_press(PdfObjects *po, GdkEventButton *ev) { return FALSE; }
gboolean pdfobj_motion(PdfObjects *po, GdkEventMotion *ev) { return FALSE; }
gboolean pdfobj_release(PdfObjects *po, GdkEventButton *ev) { return FALSE; }
gboolean pdfobj_key(PdfObjects *po, GdkEventKey *ev) { return FALSE; }
void pdfobj_draw(PdfObjects *po, cairo_t *cr) {}
gboolean pdfobj_typing(PdfObjects *po) { return FALSE; }
gboolean pdfobj_busy(PdfObjects *po) { return FALSE; }
void pdfobj_moved(PdfObjects *po) {}
void pdfobj_commit(PdfObjects *po) {}
void pdfobj_drop(PdfObjects *po) {}
void pdfobj_doc_changed(PdfObjects *po) {}
gboolean pdfobj_edited(PdfObjects *po) { return FALSE; }
void pdfobj_insert(PdfObjects *po, int page, const char *what) {}
gboolean pdfobj_insert_picture(PdfObjects *po, int page, const char *path, double x, double y) { return FALSE; }
gboolean pdfobj_chosen(PdfObjects *po) { return FALSE; }
gboolean pdfobj_menu(PdfObjects *po, GdkEventButton *ev) { return FALSE; }
void pdfobj_page_rows(PdfObjects *po, GtkWidget *popover) {}
gboolean pdfobj_set_background(PdfObjects *po, int page, const GdkRGBA *color, const char *picture) { return FALSE; }
GBytes *sl_pdf_design_new(double w, double h, GPtrArray *objs) { return NULL; }
int sl_pdf_template_count(void) { return 1; }
const char *sl_pdf_template_name(int i) { return NULL; }
GBytes *sl_pdf_template_new(int i, double w, double h) { return NULL; }
void sl_pdf_template_draw(cairo_t *cr, int i, double w, double h) {}

#include "slides/new.h"
char *sl_new_ask(GtkWidget *parent) { return NULL; }
gboolean od_slides_drop(OdDoc *doc, const char *path, GtkWidget *from, int x, int y) { return FALSE; }

#pragma once
#include "pageview.h"

typedef struct PdfForm PdfForm;
PdfForm    *pdfform_new(PageView *pv);
gboolean    pdfform_press(PdfForm *f, GdkEventButton *ev);
const char *pdfform_hover(PdfForm *f, double x, double y);
gboolean    pdfform_key(PdfForm *f, GdkEventKey *ev);
gboolean    pdfform_typing(PdfForm *f);
void        pdfform_moved(PdfForm *f);
void        pdfform_commit(PdfForm *f);
void        pdfform_changed(PdfForm *f, int page);
void        pdfform_draw(PdfForm *f, cairo_t *cr, int from, int to);
void        pdfform_free(PdfForm *f);

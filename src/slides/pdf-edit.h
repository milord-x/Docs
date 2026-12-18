#pragma once
#include "../pageview.h"
#include <mupdf/fitz.h>

typedef struct SlShape SlShape;
typedef struct SlPres SlPres;

typedef struct { float x, y; gunichar c; } SlPdfMark;
typedef enum { SL_PDF_TEXT, SL_PDF_PICTURE, SL_PDF_SHAPE } SlPdfKind;

typedef struct {
  SlPdfKind kind;
  int seq;
  int id;
  float alpha;
  char form[16];
  fz_rect box;
  SlShape *shape;
  GArray *marks;
  GArray *rules;
  fz_image *image;
  fz_matrix ctm;
  int image_num;
  int group;
  gboolean lock;
  int mask;
  fz_rect crop;
  char *svg;
  gboolean raw;
  fz_matrix um;
  fz_image *orig;
  int orig_num;
} SlPdfObj;

GPtrArray *sl_pdf_objects(fz_context *ctx, fz_page *page, SlPres *pres, GHashTable *missing);
SlPdfObj  *sl_pdf_obj_copy(fz_context *ctx, const SlPdfObj *o);
void       sl_pdf_obj_free(fz_context *ctx, SlPdfObj *o);

typedef struct PdfObjects PdfObjects;
PdfObjects *pdfobj_new(PageView *pv);
void        pdfobj_free(PdfObjects *po);
gboolean    pdfobj_press(PdfObjects *po, GdkEventButton *ev);
gboolean    pdfobj_motion(PdfObjects *po, GdkEventMotion *ev);
gboolean    pdfobj_release(PdfObjects *po, GdkEventButton *ev);
gboolean    pdfobj_key(PdfObjects *po, GdkEventKey *ev);
void        pdfobj_draw(PdfObjects *po, cairo_t *cr);
gboolean    pdfobj_typing(PdfObjects *po);
gboolean    pdfobj_busy(PdfObjects *po);
void        pdfobj_moved(PdfObjects *po);
void        pdfobj_commit(PdfObjects *po);
void        pdfobj_drop(PdfObjects *po);
void        pdfobj_doc_changed(PdfObjects *po);
gboolean    pdfobj_edited(PdfObjects *po);
void        pdfobj_insert(PdfObjects *po, int page, const char *what);
gboolean    pdfobj_insert_picture(PdfObjects *po, int page, const char *path, double x, double y);
gboolean    pdfobj_menu(PdfObjects *po, GdkEventButton *ev);
void        pdfobj_page_rows(PdfObjects *po, GtkWidget *popover);
gboolean    pdfobj_chosen(PdfObjects *po);
gboolean    pdfobj_set_background(PdfObjects *po, int page, const GdkRGBA *color, const char *picture);
GBytes     *sl_pdf_design_new(double w, double h, GPtrArray *objs);
int         sl_pdf_template_count(void);
const char *sl_pdf_template_name(int i);
GBytes     *sl_pdf_template_new(int i, double w, double h);
void        sl_pdf_template_draw(cairo_t *cr, int i, double w, double h);

#pragma once
#include "src-mupdf.h"

gboolean pdfout_write(PSrc *s, const char *path, int mode, GError **error);

typedef struct { fz_context *ctx; pdf_document *doc; } PdfCopy;
typedef gboolean (*PdfTick)(gpointer data, int done, int all);
PdfCopy *pdfcopy_new(PSrc *s, const int *pages, int n, PdfTick tick, gpointer data, GError **error);
gboolean pdfcopy_save(PdfCopy *c, const char *path, GError **error);
void     pdfcopy_free(PdfCopy *c);
PdfCopy *pdfcopy_open(const char *path, const char *password, GError **error);
char    *pdf_temp_of(PSrc *s, const int *pages, int n, PdfTick tick, gpointer data, GError **error);

void     pdf_text_layer(fz_context *ctx, pdf_document *doc, int page, GArray *words, int turn, pdf_obj **font);

void     psrc_print_page(PSrc *s, int page, cairo_t *cr);
char    *pdf_temp_path(void);

#pragma once
#include "psrc.h"
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#define MU_STEXT_CACHE 3

typedef struct {
  fz_context *ctx;
  fz_document *doc;
  pdf_document *pdf;
  char *path;
  char *password;
  fz_stext_page *stext[MU_STEXT_CACHE];
  int stext_page[MU_STEXT_CACHE];
  int stext_next;
  gboolean cut;
  fz_device *(*hide)(fz_context *ctx, fz_device *dev, int page, fz_matrix ctm, void *data);
  void *hide_data;
  double em, lw, lh;
} MuSrc;

MuSrc *mu_impl(PSrc *s);
void   mu_invalidate(PSrc *s, int page);
void   mu_refresh_pages(PSrc *s);

#pragma once
#include <glib.h>

typedef struct {
  gint cancel;
  gint done, total;
} SlPdfProgress;

typedef struct {
  int pages;
  int slides;
  int pictures;
  int flat;
  gboolean cut;
  char *fonts;
} SlPdfReport;

gboolean sl_pdf_import(const char *pdf, const char *password, const char *pptx, SlPdfProgress *progress,
                       SlPdfReport *report, GError **error);
void     sl_pdf_report_clear(SlPdfReport *r);
char    *sl_pdf_report_text(const SlPdfReport *r);

int      sl_pdf_cli(int argc, char **argv);

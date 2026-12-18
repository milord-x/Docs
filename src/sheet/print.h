#pragma once
#include "sheetdoc.h"

const char *const *sh_print_choices(OdDoc *doc, int *first);
int  sh_print_begin(OdDoc *doc, OdPrintJob *job, GError **error);
void sh_print_size(OdDoc *doc, OdPrintJob *job, int page, double *w, double *h);
void sh_print_page(OdDoc *doc, OdPrintJob *job, int page, cairo_t *cr);
void sh_print_end(OdDoc *doc, OdPrintJob *job);
void sh_print_titles(ShBook *b, ShSheet *sh, int rows[2], int cols[2]);

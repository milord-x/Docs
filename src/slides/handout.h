#pragma once
#include "doc.h"

const char *const *sl_print_choices(OdDoc *doc, int *first);
int  sl_print_begin(OdDoc *doc, OdPrintJob *job, GError **error);
void sl_print_size(OdDoc *doc, OdPrintJob *job, int page, double *w, double *h);
void sl_print_page(OdDoc *doc, OdPrintJob *job, int page, cairo_t *cr);
void sl_print_end(OdDoc *doc, OdPrintJob *job);

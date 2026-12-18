#pragma once
#include <glib.h>
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

void pdf_order_pages(fz_context *ctx, pdf_document *doc, const int *pages, int n);
void pdf_prune(fz_context *ctx, pdf_document *doc);
void pdf_prune_outline(fz_context *ctx, pdf_document *doc);

void pdf_import_pages(fz_context *ctx, pdf_document *doc, pdf_document *from, const int *pages, int n);
void pdf_import_outline(fz_context *ctx, pdf_document *doc, pdf_document *from, const char *title, int first);
gboolean pdf_has_outline(fz_context *ctx, pdf_document *doc);

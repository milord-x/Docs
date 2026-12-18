#pragma once
#include <gtk/gtk.h>

gboolean od_emf_is(const void *data, gsize len);
gboolean od_emf_size(GBytes *bytes, double *w, double *h);

gboolean od_emf_draw(GBytes *bytes, cairo_t *cr, double x, double y, double w, double h);

GdkPixbuf *od_emf_pixbuf(GBytes *bytes, int w, int h);

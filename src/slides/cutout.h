#pragma once
#include <gtk/gtk.h>

typedef struct {
  double x, y;
  gboolean keep;
} SlCutMark;

guint8 *sl_cutout_mask(const guint8 *rgba, int w, int h, int stride, double tol, const SlCutMark *marks, int n_marks,
                       GCancellable *cancel);

GBytes *sl_cutout_png(const guint8 *rgba, int w, int h, int stride, const guint8 *mask);

guint8 *sl_cutout_decode(GBytes *data, int max_side, int *w, int *h, int *stride);

#define SL_CUTOUT_MAX 4096
#define SL_CUTOUT_TOL 25.0

typedef struct SlCut SlCut;
typedef struct {
  void (*preview)(SlCut *c, cairo_surface_t *look, gpointer data);
  void (*done)(SlCut *c, GBytes *png, gpointer data);
} SlCutHooks;

SlCut *sl_cut_open(GtkWidget *relative_to, const GdkRectangle *at, guint8 *rgba, int w, int h, int stride,
                   const SlCutHooks *hooks, gpointer data);
void   sl_cut_click(SlCut *c, double x, double y);
void   sl_cut_finish(SlCut *c, gboolean apply);

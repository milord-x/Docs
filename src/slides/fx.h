#pragma once
#include "model.h"
#include "timing.h"
#include <cairo.h>

cairo_pattern_t *sl_fx_clip(cairo_t *cr, const SlFx *fx, gboolean out, double x, double y, double w, double h, double t, double *sx, double *sy);
void sl_transition_draw(cairo_t *cr, const SlTransition *tr, cairo_surface_t *from, cairo_surface_t *to, double x, double y, double w, double h, double t);
void sl_paint_surface(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double alpha);

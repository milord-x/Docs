#pragma once
#include "model.h"
#include <cairo.h>

typedef struct {
  int slide_number;
  const SlText *hide_text;
  gboolean edit_hints;
  const SlText *hl_text;
  int hl_para, hl_start, hl_len;
  const SlText *part_text;
  const guint8 *part_skip;
} SlRenderOpts;

void   sl_render_slide(cairo_t *cr, SlPres *p, SlSlide *s, double scale, const SlRenderOpts *opts);
void   sl_render_shape(cairo_t *cr, SlPres *p, SlSlide *s, const SlShape *sh, double scale, const SlRenderOpts *opts);
cairo_surface_t *sl_render_surface(SlPres *p, SlSlide *s, int width_px, const SlRenderOpts *opts);

void   sl_shape_path(cairo_t *cr, const SlShape *sh, double w, double h);
typedef struct { double x, y, w, h, base; } SlRect;
void   sl_text_rects(SlPres *p, const SlShape *top, const SlText *t, int para, int start, int len, GArray *out);
double sl_text_height(SlPres *p, const SlText *t, double width);
double sl_text_min_width(SlPres *p, const SlText *t);
void   sl_text_fit(SlPres *p, SlText *t, double w, double h);
void   sl_table_layout(SlPres *p, const SlTable *t, double *cx, double *ry);
const char *sl_font_family(const char *name);
void   sl_font_embed(GBytes *font);

gboolean sl_media_size(SlPres *p, const char *part, double *w, double *h);

void   sl_render_cache_free(gpointer cache);
void   sl_render_cache_trim(SlPres *p);

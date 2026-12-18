#pragma once
#include "model.h"
#include "render.h"

typedef struct {
  cairo_surface_t *s;
  int x, y, w, h;
  double k;
} SlSprite;

void sl_sprite_render(SlSprite *sp, SlPres *p, SlSlide *s, const SlShape *sh, double k, const SlRenderOpts *opts);
void sl_sprite_clear(SlSprite *sp);
void sl_sprite_paint(cairo_t *cr, const SlSprite *sp, double k, double alpha);

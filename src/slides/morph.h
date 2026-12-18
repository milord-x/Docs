#pragma once
#include "model.h"
#include <cairo.h>

typedef struct SlMorph SlMorph;
SlMorph *sl_morph_new(SlPres *p, SlSlide *a, SlSlide *b, int num_a, int num_b, int W, int H);
void     sl_morph_free(SlMorph *m);
void     sl_morph_draw(SlMorph *m, cairo_t *cr, double t);

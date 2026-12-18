#pragma once
#include <cairo.h>

#define OD_COVER_H 296

cairo_surface_t *od_cover_make(cairo_surface_t *raw, const char *path, int w, int h, int scale);

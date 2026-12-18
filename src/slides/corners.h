#pragma once
#include "model.h"

#define SL_CORNERS_MAX 12

typedef struct {
  double x, y;
  double bx, by;
  double sin_half;
  double r, rmax;
} SlCorner;

int      sl_corners_count(const SlShape *sh);
int      sl_corners_get(const SlShape *sh, SlCorner c[SL_CORNERS_MAX]);
void     sl_corners_set(SlShape *sh, const float r[SL_CORNERS_MAX]);
void     sl_corners_put(SlShape *sh, int k, double r);
gboolean sl_corners_own(const SlShape *sh);
gboolean sl_corners_preset(const char *prst);
SlGeom  *sl_corners_apply(const SlShape *sh, SlGeom *g, double w, double h);

gboolean sl_corners_shown(const SlShape *sh, double sc);
void     sl_corner_dot(const SlShape *sh, const SlCorner *c, double sc, double *x, double *y);
double   sl_corner_along(const SlShape *sh, const SlCorner *c, double x, double y);

extern gboolean sl_corners_each;

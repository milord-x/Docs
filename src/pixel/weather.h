#pragma once
#include "px.h"
#include <math.h>

enum {
  WX_COVER,
  WX_DARK,
  WX_RAIN, WX_SNOW, WX_HAIL, WX_FOG,
  WX_STORM,
  WX_WIND,
  WX_ICE,
  WX_COLD,
  WX_HEAT,
  WX_BOW,
  WX_CAPS,
  WX_N
};
typedef struct { float v[WX_N]; } Wx;

Wx   wx_make(int code, double cloud_percent, double degrees, double wind, double from, double depth);
Wx   wx_step(const Wx *from, const Wx *to, float u);

typedef struct {
  Px *p;
  const guint32 *room, *town;
  int x, y, w, h, mid;
  float lum, night;
  Rgb top, mids, low;
  float sunx, suny;
  gboolean sun, shower, spook;
  int season;
  int px, py;
  double t, drift, drift0;
  double storm0;
} Glass;

double wx_since(const Glass *g, const Wx *w);
float wx_flash(const Glass *g, const Wx *w);
void  wx_sky(const Glass *g, const Wx *w);
void  wx_air(const Glass *g, const Wx *w);
void  wx_degrees(const Glass *g, int degrees, float alpha);

static inline float ss(float a, float b, float x) { x = CLAMP((x - a) / (b - a), 0.f, 1.f); return x * x * (3 - 2 * x); }
static inline float wrap(double v, double span) { v = fmod(v, span); return v < 0 ? v + span : v; }
static inline float chance(int a, int b) { return (px_hash(a, b) & 0xffff) / 65536.f; }
static inline gboolean open_at(const Glass *g, int x, int y) { return x >= g->x && y >= g->y && x < g->x + g->w && y < g->y + g->h && !g->room[y * g->p->w + x]; }
static inline void sky_put(const Glass *g, int x, int y, guint32 c) { if (open_at(g, x, y) && !g->town[y * g->p->w + x]) g->p->d[y * g->p->w + x] = c; }
static inline void air_mix(const Glass *g, int x, int y, Rgb c, float a) {
  if (!open_at(g, x, y)) return;
  guint32 *q = &g->p->d[y * g->p->w + x];
  *q = px_pack(px_mix(px_rgb(*q), c, a));
}
static inline void sky_mix(const Glass *g, int x, int y, Rgb c, float a) { if (open_at(g, x, y) && !g->town[y * g->p->w + x]) air_mix(g, x, y, c, a); }
static inline gboolean wx_flyable(const Wx *w) { const float *v = w->v; return v[WX_STORM] < .1f && v[WX_RAIN] < .3f && v[WX_SNOW] < .6f && v[WX_FOG] < .45f && v[WX_HAIL] <= 0 && fabsf(v[WX_WIND]) < .8f; }
static inline Rgb dim(Rgb c, float k) { return (Rgb){c.r * k, c.g * k, c.b * k}; }

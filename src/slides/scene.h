#pragma once
#include "model.h"
#include "media.h"
#include "sprite.h"
#include "timing.h"

typedef struct { const SlTn *step; double began; int seq; } SlRun2;

typedef struct { double x, y, w, h; } SlBox;

typedef struct {
  int shape;
  SlFrag *frag;
  SlSprite sp, big;
  SlSprite body;
  SlAnimState drawn;
  gboolean stale;
  SlAnimState *st, *was;
  SlBox *cut;
  SlPlayer *player;
  gboolean off;
  cairo_rectangle_int_t area;
  gboolean touched;
} SlStageLayer;

typedef struct { int shape; const char *action; SlBox box; double rot; } SlSpot;

typedef struct {
  SlPres *pres;
  SlSlide *slide;
  int num, W, H;
  double k;
  SlTimeline *tl;
  GArray *layers;
  GArray *spots;
  cairo_surface_t *base, *stage;
  int built;
} SlScene;

SlScene *sl_scene_new(SlPres *p, SlSlide *s, int num, int W, int H);
void     sl_scene_free(SlScene *sc);
gboolean sl_scene_build(SlScene *sc);
gboolean sl_scene_update(SlScene *sc, const SlRun2 *runs, int n, double now, cairo_rectangle_int_t *dirty);
SlStageLayer *sl_scene_layer(SlScene *sc, int shape);
gboolean sl_scene_visible(SlScene *sc, int shape);
gboolean sl_scene_hit(SlScene *sc, int shape, double x, double y);
void     sl_scene_box(SlScene *sc, int shape, SlBox *px);

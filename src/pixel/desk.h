#pragma once
#include "acts.h"
#include "cat.h"
#include "words.h"

typedef struct { int x, w; } Span;
typedef struct {
  int y, left, right;
  int home;
  int cat, plant, tree, lamp, cup;
  int screen_x, screen_w;
  int look_x, look_y;
  int width;
  gboolean night, dark_clear, feast, spook, nauryz, rain, cold, snow, summer, cheers, bang;
  int busy;
  Rgb edge;
} Place;

typedef struct Desk Desk;
Desk *desk_new(void);
void  desk_free(Desk *d);
void  desk_step(Desk *d, const Place *pl, double t);
void  desk_draw(Desk *d, Px *p, const Place *pl, double t, PxLight light, gpointer data);
void  desk_land(Desk *d, int x);
int   desk_spot(const Place *pl, gboolean left);
void  desk_away(Desk *d, gboolean away, double t);
void  desk_say(Desk *d, const char *text);
void  desk_poke(Desk *d, double t);
void  desk_stroke(Desk *d, double cells, double t);
gboolean desk_hit(Desk *d, const Place *pl, int x, int y);
gboolean desk_hit_cat(Desk *d, const Place *pl, int x, int y);
gboolean desk_near_cat(const Place *pl, int x, int y);
gboolean desk_moves(const Desk *d);
gboolean desk_has_cup(const Desk *d);
double   desk_bloom(const Desk *d, double t);
void  desk_order(Desk *d, const Place *pl, PxAct act, double t);
void  desk_order_cat(Desk *d, CatDo what, double t);

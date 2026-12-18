#pragma once
#include "px.h"

typedef enum { CAT_SIT, CAT_WASH , CAT_LICK , CAT_YAWN, CAT_STRETCH, CAT_WATCH ,
               CAT_PAT , CAT_EAT, CAT_LIE, CAT_SLEEP, CAT_N } CatDo;
#define CAT_W 22
#define CAT_H 15
typedef struct {
  int look_x, look_y;
  gboolean purr;
  int press;
  guint32 eye;
  Rgb edge;
  gboolean cap;
  gboolean takiya;
} CatLook;
void cat_draw(Px *p, int x, int ground, CatDo what, double t, double a, const CatLook *look);
gboolean cat_hit(int x, int ground, CatDo what, int px, int py);

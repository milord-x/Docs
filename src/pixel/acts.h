#pragma once
#include "px.h"

typedef enum {
  ACT_NONE, ACT_WAVE,
  ACT_IDEA, ACT_COFFEE, ACT_READ, ACT_JUGGLE, ACT_DRAW, ACT_PLANE, ACT_BUBBLES, ACT_DANCE, ACT_SIT, ACT_FLOAT, ACT_LENS, ACT_STRETCH,
  ACT_GAZE , ACT_SWEEP, ACT_ROPE, ACT_YOYO, ACT_GUITAR, ACT_TOWER, ACT_BALL, ACT_LIFT, ACT_TYPE, ACT_PHOTO, ACT_PAINT, ACT_MAGIC,
  ACT_SCOPE , ACT_UMBRELLA, ACT_SCARF, ACT_SHADES, ACT_SNOWMAN, ACT_SPARKLER , ACT_GHOST, ACT_CANDY , ACT_DOMBRA ,
  ACT_WATER, ACT_TOY , ACT_DUST , ACT_WIPE , ACT_SIP ,
  ACT_PET, ACT_YARN, ACT_FEED,
  ACT_N
} PxAct;

double px_act_time(PxAct act);
PxRig  px_act_rig(PxAct act, double a, double t, int lx, int ly);
int    px_act_lift(PxAct act, double a);
void   px_act(Px *p, int x, int y, PxAct act, double a, const PxRig *r, gboolean flip, PxLight light, gpointer data);
#define YARN_ROUND 2.0

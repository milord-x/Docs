#pragma once
#include "px.h"
#include "sun.h"
#include "weather.h"

typedef struct Scene Scene;
typedef enum { SCENE_NOTHING, SCENE_MASCOT, SCENE_CAT, SCENE_LAMP, SCENE_CUP, SCENE_SEAT  } SceneSpot;

Scene *scene_new(void);
void   scene_free(Scene *s);
gboolean scene_resize(Scene *s, int w, int h, int hero, int middle);
void   scene_light(Scene *s, const Sky *sky);
void   scene_weather(Scene *s, const Wx *to, double t, gboolean soft);
gboolean scene_turns(Scene *s, double t);
int    scene_pace(const Scene *s);
void   scene_degrees(Scene *s, gboolean known, int degrees, double t);
void   scene_habits(Scene *s, gboolean lively, int busy);
Px    *scene_frame(Scene *s, double t);
Px    *scene_still(Scene *s);
SceneSpot scene_hit(Scene *s, int x, int y);
void   scene_say(Scene *s, const char *text);
void   scene_stroke(Scene *s, double cells, double t);
void   scene_order(Scene *s, int act, int cat, double t);
void   scene_hello(Scene *s, double t, gboolean away);
void   scene_landed(Scene *s, int x);
gboolean scene_seat(Scene *s, int *x, int *y);
void   scene_seat_label(Scene *s, const char *text, gboolean over, double t);
gboolean scene_near_cat(Scene *s, int x, int y);
void   scene_look(Scene *s, int x, int y);
void   scene_poke(Scene *s, SceneSpot spot, double t);

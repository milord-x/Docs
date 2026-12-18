#pragma once
#include "weather.h"
void life_sky(const Glass *g, const Wx *w, gboolean lively);
void life_near(const Glass *g, const Wx *w, double *scare);
void spook_sky(const Glass *g, const Wx *w);
void spook_near(const Glass *g);
void spook_pumpkin(Px *p, int x, int y, int size, double t, float dark);

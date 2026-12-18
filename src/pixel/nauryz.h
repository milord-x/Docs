#pragma once
#include "weather.h"
#include "sun.h"
#include <gtk/gtk.h>

typedef struct { Px *p; int x, y, w, h; float lum, caps, sunx; Rgb low; } NzView;
void nz_steppe(const NzView *v);
void nz_sky(const Glass *g, const Wx *w);
void nz_near(const Glass *g, const Wx *w);

#define NZ_TULIPS_W 13
#define NZ_TREAT_W 31
void nz_tulips(Px *p, int x, int y, PxLight l, gpointer d);
void nz_bloom(Px *p, int x, int y, double u, PxLight l, gpointer d);
void nz_treat(Px *p, int x, int y, PxLight l, gpointer d);
void nz_dombra(Px *p, int x, int y, PxLight l, gpointer d);
void nz_band(Px *p, int x, int y, int w, double t, gboolean (*skip)(int x, int y, gpointer d), PxLight l, gpointer d);
void nz_bunting(Px *p, int x, int y, int w, double t, PxLight l, gpointer d);
void nz_screen(Px *p, int x, int y, int w, int h, double t);

#define NZ_EMBLEM 15
void nz_emblem(Px *p, int x, int y, double shine, float glow);

GtkWidget *nz_button_new(void);
void       nz_button_update(GtkWidget *b);

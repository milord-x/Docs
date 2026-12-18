#pragma once
#include <gtk/gtk.h>
void od_logo_draw(cairo_t *cr, double x, double y, double size, double t);
GtkWidget *od_logo_new(int size);
void od_logo_play(GtkWidget *logo);
void od_logo_set_busy(GtkWidget *logo, gboolean busy);
GtkWidget *od_logo_splash_show(GtkOverlay *overlay);
void od_logo_splash_finish(GtkWidget *splash);

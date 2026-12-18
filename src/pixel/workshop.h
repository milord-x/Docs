#pragma once
#include <gtk/gtk.h>
GtkWidget *od_workshop_new(void);
void od_workshop_here(GtkWidget *w, gboolean here);
gboolean od_workshop_seat(GtkWidget *w, GtkWidget *rel, int *x, int *y);

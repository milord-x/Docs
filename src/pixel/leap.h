#pragma once
#include <gtk/gtk.h>
typedef gboolean (*OdSeat)(GtkWidget *w, GtkWidget *rel, int *x, int *y);
void od_leap(GtkWidget *from, OdSeat out, GtkWidget *to, OdSeat in, void (*landed)(gpointer), gpointer data);
gboolean od_leaping(GtkWidget *any);
void od_leap_stop(GtkWidget *any);

#pragma once
#include <gtk/gtk.h>
typedef struct { const char *name, *exts; } OdShelfFamily;
GtkWidget *od_shelf_new(const OdShelfFamily *f, int n, const char *idle);
void od_shelf_here(GtkWidget *w, gboolean here);
gboolean od_shelf_seat(GtkWidget *w, GtkWidget *rel, int *x, int *y);

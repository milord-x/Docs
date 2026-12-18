#pragma once
#include <gtk/gtk.h>
void od_hint_set(GtkWidget *w, const char *name, const char *keys, const char *more);
void od_hint_now(GtkWidget *w);
void od_hint_auto(GtkWidget *w, const char *icon, const char *file);

#pragma once
#include <gtk/gtk.h>
typedef enum { OD_CHEER_SAVED, OD_CHEER_SAD } OdCheer;
void od_cheer(GtkWidget *any_widget_in_window, OdCheer kind, const char *message);

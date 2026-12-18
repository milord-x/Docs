#pragma once
#include <gtk/gtk.h>
void od_crash_watch(void);
void od_crash_kind(const char *ext);
gboolean od_crash_show(GtkWidget *window);

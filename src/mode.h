#pragma once
#include <gtk/gtk.h>
gboolean od_ai_on(void);
gboolean od_pixels_on(void);
void     od_mode_reload(void);
void     od_restart_ask(GtkWidget *sw, const char *key, gboolean (*running)(void));
char   **od_restart_files(int *n);

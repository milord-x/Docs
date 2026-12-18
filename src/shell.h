#pragma once
#include <gtk/gtk.h>

GtkWidget *od_shell_new(GtkApplication *app);
void       od_shell_open(GtkWidget *window, const char *path);
typedef struct OdDoc *(*OdOpenFunc)(const char *path, GError **error);
OdOpenFunc od_shell_backend_for(const char *path);
void       od_shell_fullscreen(GtkWidget *window, gboolean on);
gboolean   od_shell_open_last(GtkWidget *window);
void       od_shell_create(GtkWidget *window, const char *ext);
gboolean od_shell_known(const char *path);
gboolean   od_shell_open_new(GtkWidget *window, const char *path);

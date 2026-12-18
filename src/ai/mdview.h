#pragma once
#include <gtk/gtk.h>

typedef void (*OdMdLink)(GtkWidget *view, const char *href, gpointer data);

GtkWidget *od_md_new(OdMdLink link, gpointer data);
void       od_md_set(GtkWidget *view, const char *markdown, gboolean animate);
void       od_md_finish(GtkWidget *view);
gboolean   od_md_busy(GtkWidget *view);
void       od_md_on_grow(GtkWidget *view, void (*cb)(gpointer), gpointer data);

GtkWidget *od_rich_new_plain(const char *text);
void       od_rich_set_plain(GtkWidget *rich, const char *text);

#pragma once
#include <gtk/gtk.h>
#include "i18n.h"

typedef struct {
  void (*close)(gpointer data);
  void (*language)(OdLang lang, gpointer data);
  void (*apply)(const char *key, gpointer data);
  gpointer data;
} OdSettingsOps;

GtkWidget *od_settings_new(const OdSettingsOps *ops);
void od_settings_show(GtkWidget *settings, const char *section);
void od_settings_connect(GtkWidget *settings);
const char *od_settings_section(GtkWidget *settings);
double od_settings_get_scroll(GtkWidget *settings);
void   od_settings_set_scroll(GtkWidget *settings, double y);
gboolean od_settings_back(GtkWidget *settings);

GtkWidget *od_set_page(const char *title, const char *subtitle);
GtkWidget *od_set_headline(const char *title, const char *subtitle, int figure);
GtkWidget *od_set_group(GtkWidget *page, const char *title);
GtkWidget *od_set_row(GtkWidget *group, GtkWidget *icon, const char *title, const char *sub, GtkWidget *control);
void od_set_fit(GtkWidget *scroller, GdkRectangle *a, GtkWidget *page);
GtkWidget *od_set_note(GtkWidget *page, const char *icon, const char *text, const char *css);
char      *od_settings_rows(GtkWidget *settings);
GtkWidget *od_settings_row(GtkWidget *settings, const char *section, const char *icon);
GtkWidget *od_switch_new(gboolean on, void (*cb)(GtkWidget *sw, gboolean on, gpointer data), gpointer data);
void       od_switch_set(GtkWidget *sw, gboolean on);
typedef void (*OdSegCb)(int index, gpointer data);
GtkWidget *od_segment_new(const char *const *names, int n, int active, OdSegCb cb, gpointer data);
void       od_css(GtkWidget *w, const char *cls);

void od_set_head(GtkWidget *page, const char *title);
void od_settings_rebuild(GtkWidget *page, const char *id);

GtkWidget *od_settings_look_new(const OdSettingsOps *ops);
gboolean   od_settings_city(GtkWidget *any);

GtkWidget *od_settings_ai_new(void);
gboolean   od_settings_ai_back(GtkWidget *section);
void       od_settings_ai_add(GtkWidget *section);

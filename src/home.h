#pragma once
#include <gtk/gtk.h>
#include "draft.h"
typedef struct {
  void (*open)(const char *path, gpointer data);
  void (*create)(const char *ext, gpointer data);
  void (*choose)(gpointer data);
  void (*rescue)(OdLost *lost, gpointer data);
  gboolean (*known)(const char *path);
  gpointer data;
} OdHomeOps;
GtkWidget *od_home_new(const OdHomeOps *ops);
void od_home_refresh(GtkWidget *home);
void od_home_set_inset(GtkWidget *home, int room);

void od_preview_store(const char *path, GtkWidget *view, const GdkRectangle *area, gboolean pages);
void od_preview_forget(const char *path);

int  od_memory_get_page(const char *path);
void od_memory_set_page(const char *path, int page);

#pragma once
#include "doc.h"

typedef struct {
  OdDoc *(*doc)(gpointer data);
  void (*create)(const char *ext, gpointer data);
  gboolean (*point)(const char *control, gpointer data);
  char *(*controls)(gpointer data);
  char *(*rows)(gpointer data);
  void (*settings)(gboolean add, gpointer data);
  void (*close)(gpointer data);
  void (*open)(const char *path, gpointer data);
  gpointer data;
} OdChatOps;

GtkWidget *od_chat_new(const OdChatOps *ops);
void       od_chat_doc_closing(GtkWidget *chat);
void       od_chat_doc_opened(GtkWidget *chat);
void       od_chat_doc_changed(GtkWidget *chat);
void       od_chat_focus(GtkWidget *chat);
gboolean   od_chat_key(GtkWidget *chat, GdkEventKey *e);
gboolean   od_chat_busy(GtkWidget *chat);
void       od_chat_ask(GtkWidget *chat, const char *text);

GtkWidget *od_shimmer_new(const char *text);
void       od_shimmer_set(GtkWidget *shimmer, const char *text, gboolean running);
void       od_appear(GtkWidget *w);

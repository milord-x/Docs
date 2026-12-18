#pragma once
#include <gtk/gtk.h>
#include "edit.h"

void     sh_ce_set_base(GtkWidget *view, ShBook *book, const ShStyle *st, double zoom);
void     sh_ce_load(GtkWidget *view, const char *text, const ShRich *rich);
char    *sh_ce_text(GtkWidget *view);
int      sh_ce_cursor(GtkWidget *view);
void     sh_ce_splice(GtkWidget *view, int from, int to, const char *text);
void     sh_ce_update(GtkWidget *view, const char *text);
GArray  *sh_ce_runs(GtkWidget *view);
gboolean sh_ce_format(GtkWidget *view, ShStyleProp prop, ShStyleVal v, gboolean toggle);
void     sh_ce_measure(GtkWidget *view, int max_w, int *w, int *h);

typedef struct ShComplete ShComplete;
typedef void (*ShCompleteCb)(int from, int to, const char *text, gpointer data);
ShComplete *sh_complete_new(ShCompleteCb cb, gpointer data);
void     sh_complete_free(ShComplete *c);
void     sh_complete_update(ShComplete *c, GtkWidget *relative_to, const GdkRectangle *at, const char *text, int cursor);
void     sh_complete_hide(ShComplete *c);
gboolean sh_complete_key(ShComplete *c, guint keyval);

typedef struct {
  void (*sort)(gpointer data, gboolean desc);
  void (*values)(gpointer data, GHashTable *values, gboolean blanks);
  void (*custom)(gpointer data, ShOp op, const char *val);
} ShFilterMenuOps;
void sh_filter_menu(GtkWidget *grid, const GdkRectangle *at, GPtrArray *choices, gboolean has_blanks,
                    const ShFilterCol *now, gboolean can_sort, const ShFilterMenuOps *ops, gpointer data);

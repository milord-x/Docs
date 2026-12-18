#pragma once
#include <gtk/gtk.h>

typedef enum {
  OD_FIG_MASCOT,
  OD_FIG_FACE,
  OD_FIG_DOTS,
  OD_FIG_SLIDERS, OD_FIG_PALETTE, OD_FIG_BOOK, OD_FIG_FOLDER, OD_FIG_ROBOT, OD_FIG_LOCK, OD_FIG_KEYS, OD_FIG_WALK,
  OD_FIG_SAD, OD_FIG_CATCH, OD_FIG_PLUG,
  OD_FIG_HELLO,
  OD_FIG_LOAD,
  OD_FIG_FAINT,
  OD_FIG_PRINT,
  OD_FIG_RESCUE,
  OD_FIG_LENS,
  OD_FIG_PEN,
  OD_FIG_N
} OdFigure;

GtkWidget *od_figure_new(OdFigure kind);
void       od_figure_small(GtkWidget *w);
void od_figure_busy(GtkWidget *w, gboolean busy);
void od_figure_play(GtkWidget *w);
void od_figure_follow(GtkWidget *w, GtkWidget *owner);

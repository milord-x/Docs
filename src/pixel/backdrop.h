#pragma once
#include <gtk/gtk.h>
typedef struct Backdrop Backdrop;
Backdrop *od_backdrop_new(GtkWidget *scrolled);
int  od_backdrop_hero(GtkWidget *scrolled, int height);
void od_backdrop_middle(Backdrop *b, int x);
gboolean od_backdrop_seat(GtkWidget *rel, int *x, int *y);
void od_backdrop_away(gboolean away);
void od_backdrop_landed(GtkWidget *rel, int x, int y);
void od_backdrop_glass(Backdrop *b, GtkWidget *card);
void od_backdrop_nauryz(Backdrop *b, int x, int y, gboolean on);

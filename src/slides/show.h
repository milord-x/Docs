#pragma once
#include "slides.h"

typedef struct SlShow SlShow;
SlShow  *sl_show_new(Sl *sl);
void     sl_show_free(SlShow *s);
void     sl_show_draw(SlShow *s, cairo_t *cr);
gboolean sl_show_key(SlShow *s, GdkEventKey *e);
gboolean sl_show_press(SlShow *s, GdkEventButton *e);
gboolean sl_show_release(SlShow *s, GdkEventButton *e);
gboolean sl_show_motion(SlShow *s, GdkEventMotion *e);
void     sl_show_step(SlShow *s, int dir);
void     sl_show_arrive(SlShow *s, int from, gboolean animate);
void     sl_show_changed(SlShow *s);

typedef enum { SL_TOOL_NONE, SL_TOOL_LASER, SL_TOOL_PEN, SL_TOOL_MARKER } SlTool;
#define SL_INKS 6
typedef struct { int slide; guint32 rgb; gboolean marker; GArray *pt; } SlStroke;
typedef struct {
  int slide, count, next;
  int steps, done, blank, ink, px;
  gboolean over, alive;
  SlTool tool;
} SlShowState;
void     sl_show_state(SlShow *s, SlShowState *out);
typedef void (*SlShowWatch)(const cairo_rectangle_int_t *px, gpointer data);
void     sl_show_watch(SlShow *s, GtkWidget *ticker, SlShowWatch f, gpointer data);
void     sl_show_paint(SlShow *s, cairo_t *cr, double w);
void     sl_show_goto(SlShow *s, int slide);
void     sl_show_set_blank(SlShow *s, int how);
void     sl_show_set_tool(SlShow *s, SlTool t);
void     sl_show_set_ink(SlShow *s, int colour);
guint32  sl_ink_rgb(int colour);
void     sl_show_erase(SlShow *s);
void     sl_show_resume(SlShow *s, int done);
void     sl_show_remote(SlShow *s, GdkEventType type, double fx, double fy, guint button, guint state);
void     sl_stroke_free(gpointer stroke);

typedef struct SlInplace SlInplace;
void     sl_inplace_draw(Sl *sl, cairo_t *cr, double ox, double oy, double scale);
void     sl_inplace_draw_bar(Sl *sl, cairo_t *cr, double ox, double oy, double scale);
gboolean sl_inplace_press(Sl *sl, GdkEventButton *e);
gboolean sl_inplace_motion(Sl *sl, GdkEventMotion *e);
gboolean sl_inplace_release(Sl *sl, GdkEventButton *e);
gboolean sl_inplace_key(Sl *sl, GdkEventKey *e);
void     sl_inplace_stop(Sl *sl);

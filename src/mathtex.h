#pragma once
#include <gtk/gtk.h>

typedef struct OdMath OdMath;

OdMath  *od_math_new(const char *tex, int len, gboolean display, double px);
void     od_math_free(OdMath *m);
gboolean od_math_failed(const OdMath *m);
void     od_math_extents(const OdMath *m, double *width, double *ascent, double *descent);
void     od_math_draw(const OdMath *m, cairo_t *cr, double x, double baseline);

char    *od_math_markup(const char *tex, int len);

GtkWidget *od_math_view_new(const char *tex, int len, gboolean display, double px, guint32 ink);
void       od_math_view_set_px(GtkWidget *view, double px);
int        od_math_view_descent(GtkWidget *view);
int        od_math_view_width(GtkWidget *view);
gboolean   od_math_view_failed(GtkWidget *view);

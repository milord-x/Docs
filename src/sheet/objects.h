#pragma once
#include "model.h"
#include "chart/chart.h"

typedef struct ShObjects ShObjects;
ShObjects *sh_objects_new(ShBook *book);
void sh_objects_free(ShObjects *o);
void sh_objects_for_print(ShObjects *o);
void sh_objects_stale(ShObjects *o);
void sh_object_draw(ShObjects *o, cairo_t *cr, ShSheet *sheet, const ShObject *ob, double x, double y, double w, double h, double zoom);
gboolean sh_media_draw_fit(cairo_t *cr, ShMedia *m, double x, double y, double w, double h);
OdChart *sh_chart_load(ShBook *book, ShSheet *home, GBytes *xml);

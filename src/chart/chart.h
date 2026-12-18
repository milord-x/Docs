#pragma once
#include <gtk/gtk.h>

typedef struct OdChart OdChart;

typedef struct {
  GdkRGBA dk1, lt1, dk2, lt2, accent[6];
  const char *major_font, *minor_font;
} OdChartTheme;

OdChart *od_chart_parse(GBytes *chart_xml, const OdChartTheme *theme, GError **error);
void od_chart_free(OdChart *c);

void od_chart_render(OdChart *c, cairo_t *cr, double x, double y, double w, double h);

void od_chart_set_background(OdChart *c, const GdkRGBA *fill, const GdkRGBA *border);

char *od_chart_describe(OdChart *c);

typedef gboolean (*OdChartResolve)(const char *ref, GPtrArray *texts, GArray *values, char **fmt, gpointer data);
void od_chart_refresh(OdChart *c, OdChartResolve resolve, gpointer data);

typedef char *(*OdChartRemap)(const char *ref, gpointer data);
GBytes *od_chart_remap(GBytes *chart_xml, OdChartRemap remap, gpointer data);

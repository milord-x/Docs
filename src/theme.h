#pragma once
#include <gtk/gtk.h>

typedef struct {
  const char *id, *name;
  gboolean light;
  guint32 ramp[9], canvas;
} OdTheme;

const OdTheme *od_themes(int *n);
const OdTheme *od_theme(void);
const OdTheme *od_theme_find(const char *id);
const char *od_theme_default(void);
gboolean od_theme_light(void);
guint    od_theme_age(void);

guint32  od_theme_hex_in(const OdTheme *t, guint32 c);
guint32  od_theme_hex(guint32 design);
GdkRGBA  od_theme_rgba(guint32 design);
const char *od_theme_str(guint32 design);
void     od_src(cairo_t *cr, double grey, double alpha);
void     od_src_hex(cairo_t *cr, guint32 design, double alpha);
void     od_src_canvas(cairo_t *cr);
guint32  od_accent(void);
extern const guint32 od_accents[];

double   od_ui(double points);
void     od_css_add(const char *css);
void     od_theme_start(void);
void     od_theme_apply(void);

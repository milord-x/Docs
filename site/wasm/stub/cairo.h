#pragma once
typedef struct { unsigned char *data; } cairo_surface_t;
typedef struct cairo cairo_t;
typedef enum { CAIRO_FORMAT_ARGB32 } cairo_format_t;
typedef enum { CAIRO_FILTER_NEAREST } cairo_filter_t;
cairo_surface_t *cairo_image_surface_create(cairo_format_t f, int w, int h);
unsigned char *cairo_image_surface_get_data(cairo_surface_t *s);
void cairo_surface_destroy(cairo_surface_t *s);
typedef struct cairo_pattern cairo_pattern_t;
static inline void cairo_surface_mark_dirty(cairo_surface_t *s) { (void)s; }
static inline void cairo_save(cairo_t *c) { (void)c; }
static inline void cairo_restore(cairo_t *c) { (void)c; }
static inline void cairo_translate(cairo_t *c, double x, double y) { (void)c; (void)x; (void)y; }
static inline void cairo_scale(cairo_t *c, double x, double y) { (void)c; (void)x; (void)y; }
static inline void cairo_set_source_surface(cairo_t *c, cairo_surface_t *s, double x, double y) { (void)c; (void)s; (void)x; (void)y; }
static inline cairo_pattern_t *cairo_get_source(cairo_t *c) { (void)c; return 0; }
static inline void cairo_pattern_set_filter(cairo_pattern_t *p, cairo_filter_t f) { (void)p; (void)f; }
static inline void cairo_rectangle(cairo_t *c, double x, double y, double w, double h) { (void)c; (void)x; (void)y; (void)w; (void)h; }
static inline void cairo_fill(cairo_t *c) { (void)c; }

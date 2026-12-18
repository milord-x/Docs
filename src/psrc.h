#pragma once
#include <gtk/gtk.h>

typedef struct { double x0, y0, x1, y1; } PRect;

typedef struct {
  char *title;
  int page;
  int depth;
} POutline;

typedef struct {
  PRect rect;
  int page;
  double y;
  char *uri;
} PLink;

typedef struct { PRect r; char *text; int line; } PWord;

#define PFIND_CASE 1
#define PFIND_WORD 2

typedef struct PSrc PSrc;
struct PSrc {
  GMutex lock;
  int n;
  double *w, *h;
  const char *kind;
  gboolean reflowable;
  gboolean has_text;
  gboolean scan;
  GPtrArray *ocr;
  char *info;

  cairo_surface_t *(*render)(PSrc *s, int page, double scale);
  cairo_surface_t *(*render_print)(PSrc *s, int page, double scale);
  int   (*find)(PSrc *s, int page, const char *needle, int flags, PRect *hits, int *marks, int max);
  GArray *(*words)(PSrc *s, int page);
  int   (*search)(PSrc *s, int page, const char *needle, PRect *hits, int max);
  int   (*select)(PSrc *s, int page, double ax, double ay, double bx, double by, int mode, PRect *rects, int max);
  char *(*copy)(PSrc *s, int page, double ax, double ay, double bx, double by, int mode);
  char *(*text)(PSrc *s, int page);
  GArray *(*links)(PSrc *s, int page);
  GPtrArray *(*outline)(PSrc *s);
  void  (*relayout)(PSrc *s, double w, double h, double em);
  void  (*measure)(PSrc *s, int from, int to);
  int   measured;
  void  (*free)(PSrc *s);
  gpointer impl;
};

#define PSEL_CHARS 0
#define PSEL_WORDS 1
#define PSEL_LINES 2

PSrc *psrc_mupdf_open(const char *path, const char *password, GError **error);
PSrc *psrc_djvu_open(const char *path, GError **error);
void  psrc_set_ocr(PSrc *s, int page, GArray *words);
GArray *psrc_ocr_words(PSrc *s, int page);
gboolean psrc_readable(PSrc *s);
void  psrc_links_free(GArray *links);
void  psrc_outline_free(GPtrArray *outline);

gboolean psrc_is_pdf(PSrc *s);

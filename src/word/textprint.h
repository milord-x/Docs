#pragma once
#include <gtk/gtk.h>

typedef struct TextPrint TextPrint;
typedef struct {
  const char *text;
  gboolean md, mono;
  const char *dir;
  double paper_w, paper_h, margin;
} TextPrintSetup;

typedef struct TprDrawn TprDrawn;
struct TprDrawn {
  double w, ascent, descent;
  void (*draw)(TprDrawn *d, cairo_t *cr, double x, double baseline);
  void (*free)(TprDrawn *d);
  gpointer data;
};
typedef TprDrawn *(*TprFenceFunc)(const char *lang, const char *body, gsize len, double width, double size);
void       tpr_add_fence(const char *lang, TprFenceFunc make);
TprDrawn  *tpr_drawn_new(void);
void       tpr_drawn_free(TprDrawn *d);

TextPrint *tpr_new(const TextPrintSetup *s);
int        tpr_pages(TextPrint *p);
void       tpr_page(TextPrint *p, int page, cairo_t *cr);
void       tpr_free(TextPrint *p);
char      *od_md_entity(const char *s, int len);
gboolean   tpr_links_wanted(cairo_t *cr);
void       tpr_link(cairo_t *cr, double x, double y, double w, double h, const char *url);

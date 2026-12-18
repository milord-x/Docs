#pragma once
#include "mermaid.h"
#include "theme.h"
#include <pango/pangocairo.h>

#define MM_BASE 14.0
#define MM_MAX_SRC (96 * 1024)
#define MM_MAX_LABEL 600
#define MM_MAX_NODES 500
#define MM_MAX_EDGES 1500
#define MM_MAX_DEPTH 16
#define MM_MAX_ITEMS 800
#define MM_MAX_DUMMIES 20000

typedef struct {
  char *markup;
  double w, h, size;
} MmText;

typedef struct {
  char *s;
  int line;
  int indent;
} MmLine;

typedef struct {
  GPtrArray *lines;
  int kind;
  char *title;
} MmSrc;

enum { MM_NONE, MM_FLOW, MM_SEQ, MM_PIE, MM_STATE, MM_CLASS, MM_ER, MM_GANTT, MM_JOURNEY, MM_MINDMAP, MM_GIT, MM_C4, MM_SANKEY, MM_UNKNOWN };

typedef struct MmGraph MmGraph;
typedef struct MmSeq MmSeq;
typedef struct MmPie MmPie;
typedef struct MmGantt MmGantt;
typedef struct MmMind MmMind;
typedef struct MmGit MmGit;
typedef struct MmSankey MmSankey;

struct OdMermaid {
  int kind;
  double w, h;
  MmGraph *g;
  MmSeq *seq;
  MmPie *pie;
  MmGantt *gantt;
  MmMind *mind;
  MmGit *git;
  MmSankey *sankey;
  MmText *title;
};

typedef struct {
  int line;
  int why;
} MmErr;

MmText *mm_text(const char *raw, int len, gboolean md, double size);
MmText *mm_text_markup(const char *markup, double size);
void    mm_text_free(MmText *t);
void    mm_text_draw(cairo_t *cr, const MmText *t, double cx, double cy, guint32 rgb);
void    mm_text_draw_at(cairo_t *cr, const MmText *t, double x, double y, guint32 rgb, int align);
char   *mm_unquote(const char *s, int len, gboolean *md);

typedef struct {
  const OdTheme *t;
  guint32 ground;
} MmInk;
guint32 mm_c(const MmInk *k, guint32 design);
void    mm_set(cairo_t *cr, guint32 rgb, double a);
guint32 mm_on(guint32 fill);
gboolean mm_color(const char *s, guint32 *out);
const guint32 *mm_series(int *n);

void mm_round_rect(cairo_t *cr, double x, double y, double w, double h, double r);
void mm_arrow_head(cairo_t *cr, double x, double y, double dx, double dy, double size, int kind);

MmSrc *mm_src_split(const char *src, int len, gboolean semicolons);
void   mm_src_free(MmSrc *s);
int    mm_kind_of(const char *first_line);

MmGraph *mm_graph_parse(MmSrc *s, int kind, MmErr *err);
void     mm_graph_size(MmGraph *g, double *w, double *h);
void     mm_graph_draw(MmGraph *g, cairo_t *cr, const MmInk *k);
void     mm_graph_free(MmGraph *g);

MmSeq *mm_seq_parse(MmSrc *s, MmErr *err);
void   mm_seq_size(MmSeq *q, double *w, double *h);
void   mm_seq_draw(MmSeq *q, cairo_t *cr, const MmInk *k);
void   mm_seq_free(MmSeq *q);

MmPie *mm_pie_parse(MmSrc *s, MmErr *err);
void   mm_pie_size(MmPie *p, double *w, double *h);
void   mm_pie_draw(MmPie *p, cairo_t *cr, const MmInk *k);
void   mm_pie_free(MmPie *p);

MmGantt *mm_gantt_parse(MmSrc *s, int kind, MmErr *err);
void     mm_gantt_size(MmGantt *g, double *w, double *h);
void     mm_gantt_draw(MmGantt *g, cairo_t *cr, const MmInk *k);
void     mm_gantt_free(MmGantt *g);

MmMind *mm_mind_parse(MmSrc *s, MmErr *err);
void    mm_mind_size(MmMind *m, double *w, double *h);
void    mm_mind_draw(MmMind *m, cairo_t *cr, const MmInk *k);
void    mm_mind_free(MmMind *m);

MmGit *mm_git_parse(MmSrc *s, MmErr *err);
void   mm_git_size(MmGit *g, double *w, double *h);
void   mm_git_draw(MmGit *g, cairo_t *cr, const MmInk *k);
void   mm_git_free(MmGit *g);

MmSankey *mm_sankey_parse(MmSrc *s, MmErr *err);
void      mm_sankey_size(MmSankey *s, double *w, double *h);
void      mm_sankey_draw(MmSankey *s, cairo_t *cr, const MmInk *k);
void      mm_sankey_free(MmSankey *s);

#define MM_INK      0xe8e8e8
#define MM_SOFT     0xa8a8a8
#define MM_LINE     0x9a9a9a
#define MM_FILL     0x1d1f36
#define MM_EDGE     0x8a84e0
#define MM_GROUP    0x121212
#define MM_GROUPE   0x4a4a4a
#define MM_NOTE     0x2c2712
#define MM_NOTEE    0x9c8c44
#define MM_BOX      0x161616

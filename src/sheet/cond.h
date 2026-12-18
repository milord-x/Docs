#pragma once
#include "formula.h"

typedef struct {
  ShDxf dxf;
  gboolean bar;
  double bar_from, bar_to;
  double axis;
  guint32 bar_color, bar_border;
  gboolean bar_solid, hide_value;
  const char *icons;
  int icon, n_icons;
} ShCondFx;

typedef struct ShCondEval ShCondEval;
ShCondEval *sh_cond_eval_new(ShBook *book, ShSheet *sheet);
void        sh_cond_eval_free(ShCondEval *e);
const ShCondFx *sh_cond_at(ShCondEval *e, int r, int c);
void sh_cond_draw_bar(cairo_t *cr, const ShCondFx *fx, double x, double y, double w, double h);
void sh_cond_draw_icon(cairo_t *cr, const ShCondFx *fx, double x, double y, double size);

typedef struct { guint32 fill, color, line_t, line_b; gboolean bold; } ShTableLook;
gboolean sh_table_look(ShSheet *sh, const guint32 theme[12], int r, int c, ShTableLook *out);

gboolean   sh_valid_ok(ShBook *book, ShSheet *sh, const ShValid *v, int r, int c);
GPtrArray *sh_valid_items(ShBook *book, ShSheet *sh, const ShValid *v, int r, int c);

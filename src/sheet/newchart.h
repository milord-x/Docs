#pragma once
#include "model.h"
#include "formula.h"

typedef enum { SH_CH_COLUMN, SH_CH_BAR, SH_CH_LINE, SH_CH_AREA, SH_CH_PIE, SH_CH_DOUGHNUT, SH_CH_SCATTER, SH_CH_N } ShChartKind;
enum { SH_STACK_NO, SH_STACK_YES, SH_STACK_FULL };
#define SH_PALETTES 6
#define SH_PALETTE_THEME 1

typedef struct {
  char *name, *cat, *val;
  guint32 color;
} ShChartSer;

typedef struct {
  ShChartKind kind;
  int stack;
  char *title;
  char legend;
  int palette;
  gboolean labels, smooth;
  gboolean upward;
  GPtrArray *ser;
  gboolean has_range, by_rows, head_row, head_col;
  ShSheet *sheet;
  ShRange range;
} ShChartSpec;

ShChartSpec *sh_chart_guess(ShBook *b, ShSheet *sh, ShRange sel);
gboolean     sh_chart_use(ShBook *b, ShChartSpec *c, ShSheet *sh, ShRange r);
gboolean     sh_chart_series(ShBook *b, ShChartSpec *c);
ShChartSpec *sh_chart_spec(ShBook *b, ShSheet *home, GBytes *xml);
GBytes      *sh_chart_xml(ShBook *b, ShSheet *home, const ShChartSpec *c);
GBytes      *sh_chart_fresh(ShBook *b, ShSheet *home, GBytes *xml);
gboolean     sh_total_row(ShSheet *sh, int r, int col);
void         sh_chart_spec_free(ShChartSpec *c);
const char  *sh_chart_ink(guint32 rgb);
guint32      sh_chart_color(ShBook *b, int palette, int i);

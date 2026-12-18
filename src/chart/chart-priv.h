#pragma once
#include "chart.h"
#include <libxml/tree.h>
#include <math.h>

enum { CH_MAX_STOPS = 10 };

typedef enum { CH_FILL_AUTO, CH_FILL_NONE, CH_FILL_SOLID, CH_FILL_GRAD } ChFillType;

typedef struct {
  ChFillType type;
  GdkRGBA c;
  int n_stops;
  struct { double pos; GdkRGBA c; } stops[CH_MAX_STOPS];
  double angle;
  gboolean radial;
} ChFill;

typedef struct {
  ChFillType type;
  GdkRGBA c;
  double w;
  int dash;
} ChLine;

typedef struct { ChFill fill; ChLine line; } ChSp;

typedef struct {
  double size;
  int bold, italic, underline;
  gboolean has_color, has_rot;
  GdkRGBA color;
  const char *font;
  double rot;
} ChTx;

typedef struct { const char *text; const char *field; ChTx tx; } ChRun;

typedef struct { ChRun *runs; int n; } ChRich;

typedef struct {
  gboolean set, inner;
  gboolean x_edge, y_edge, w_edge, h_edge;
  double x, y, w, h;
} ChLayout;

typedef struct { char **s; int n; } ChLevel;

typedef struct {
  char *ref;
  int n;
  char **s;
  double *v;
  gboolean num;
  char *fmt;
  gboolean live;
  gboolean flat, by_row;
  ChLevel *outer;
  int n_outer;
} ChData;

typedef struct {
  ChRich rich;
  ChData *data;
  ChTx tx;
  ChSp sp;
  ChLayout layout;
  gboolean overlay, present, has_text;
} ChTitle;

typedef enum { CH_LP_AUTO, CH_LP_CTR, CH_LP_IN_END, CH_LP_IN_BASE, CH_LP_OUT_END, CH_LP_T, CH_LP_B, CH_LP_L, CH_LP_R, CH_LP_BEST } ChLblPos;

typedef struct ChDLbls ChDLbls;
struct ChDLbls {
  gboolean present, deleted;
  int val, cat, ser, pct, bubble, key, leader;
  ChLblPos pos;
  const char *sep, *fmt;
  ChTx tx;
  ChSp sp;
  ChRich rich;
  ChLayout layout;
  int idx;
  ChDLbls *pts;
  int n_pts;
};

typedef enum { CH_SYM_AUTO, CH_SYM_NONE, CH_SYM_CIRCLE, CH_SYM_SQUARE, CH_SYM_DIAMOND, CH_SYM_TRIANGLE, CH_SYM_X,
               CH_SYM_STAR, CH_SYM_PLUS, CH_SYM_DOT, CH_SYM_DASH } ChSymbol;

typedef struct { ChSymbol sym; double size; ChSp sp; } ChMarker;

typedef struct { int idx; ChSp sp; ChMarker marker; gboolean has_marker; double explosion; } ChPoint;

typedef enum { CH_TR_LINEAR, CH_TR_EXP, CH_TR_LOG, CH_TR_POWER, CH_TR_POLY, CH_TR_MOVING } ChTrendType;
typedef struct { ChTrendType type; int order, period; double fwd, back; const char *name; ChSp sp; } ChTrend;

typedef struct {
  gboolean present, x_dir, plus, minus, no_cap;
  enum { CH_ERR_FIXED, CH_ERR_PERCENT, CH_ERR_STDDEV, CH_ERR_STDERR, CH_ERR_CUSTOM } type;
  double val;
  ChData *p, *m;
  ChSp sp;
} ChErr;

typedef struct {
  int idx, order;
  ChData *name, *cat, *val, *size, *lblrange;
  ChData *from, *shown;
  ChSp sp;
  ChMarker marker;
  int smooth;
  gboolean invert_neg;
  double explosion;
  ChPoint *pts;
  int n_pts;
  ChDLbls lbl;
  ChTrend *trends;
  int n_trends;
  ChErr err[2];
} ChSer;

typedef enum { CH_BAR, CH_LINE, CH_AREA, CH_PIE, CH_DOUGHNUT, CH_SCATTER, CH_BUBBLE, CH_RADAR, CH_BOX, CH_TREEMAP, CH_SUNBURST, CH_MAP } ChType;
typedef enum { CH_GROUP_STD, CH_GROUP_STACKED, CH_GROUP_PERCENT } ChGrouping;

typedef struct ChAxis ChAxis;
struct ChAxis {
  enum { CH_AX_CAT, CH_AX_DATE, CH_AX_VAL } kind;
  char *id, *cross_id;
  char pos;
  gboolean deleted, reversed;
  double min, max, log_base;
  double major, minor;
  int major_tu, minor_tu, base_tu;
  int major_tick, minor_tick;
  enum { CH_TL_NEXT, CH_TL_LOW, CH_TL_HIGH, CH_TL_NONE } lblpos;
  enum { CH_CR_AUTO, CH_CR_MIN, CH_CR_MAX, CH_CR_AT } crosses;
  double crosses_at;
  gboolean has_major_grid, has_minor_grid, between;
  ChLine major_grid, minor_grid;
  ChTitle title;
  const char *fmt;
  gboolean linked;
  int lbl_skip, mark_skip;
  double unit;
  const char *unit_label;
  ChSp sp;
  ChTx tx;
  ChAxis *cross;
  gboolean horiz;
  double lo, hi, step;
  int ncat;
  double d0, d1;
  int tu;
  double px0, px1;
  ChData *cats;
  const char *auto_fmt;
  gboolean percent, date1904;
  int skip;
  double lrot;
  double lblw;
  double thick;
  gboolean used;
};

typedef struct {
  ChType type;
  gboolean horizontal;
  ChGrouping grouping;
  int vary;
  double gap, overlap, hole, first_angle, bubble_scale;
  gboolean size_width, markers, filled, scatter_line, smooth_all, bubble_neg;
  gboolean funnel;
  double *level;
  int n_level;
  gboolean has_hilow, has_drop, has_updown, has_serlines;
  ChLine hilow, drop, serlines;
  ChSp up, down;
  double updown_gap;
  ChDLbls lbl;
  ChSer **ser;
  int n_ser;
  char *ax_id[3];
  ChAxis *x, *y;
} ChGroup;

typedef struct { int idx; gboolean deleted; ChTx tx; } ChLegEntry;

typedef enum { CX_NONE, CX_WATERFALL, CX_FUNNEL, CX_HIST, CX_BOX, CX_TREEMAP, CX_SUNBURST, CX_MAP } ChCxKind;

typedef struct {
  ChData *name, *cat, *val, *colour;
  ChSp sp;
  ChPoint *pts;
  int n_pts;
  ChDLbls lbl;
  int *subs, n_subs;
  gboolean connectors;
  gboolean aggregate, pareto, closed_left, under_auto, over_auto;
  double bin_size, under, over;
  int bins;
  ChSp pareto_sp;
  gboolean mean_line, mean_marker, inner, outliers, inclusive;
  int parents;
} ChCxSer;

typedef struct { int n; double q1, med, q3, lo, hi, mean, *v; } ChBox;

typedef struct ChNode ChNode;
struct ChNode { const char *name; double val; int row, depth, branch; ChNode *child, *next; };

typedef struct {
  char *id;
  char **names;
  const char *title;
  double *xy;
  int *ring, n_ring;
  double x0, y0, x1, y1;
  double value;
  int row;
} ChRegion;

typedef struct {
  ChCxKind kind;
  ChCxSer **ser;
  int n_ser;
  ChAxis *x, *y, *y2;
  double gap;
  GSList *arena;
  guint n_datas;
  ChBox *box;
  int n_cat;
  ChNode *root;
  int depth;
  GPtrArray *geo;
  char *projection, *attribution;
  gboolean world;
  gboolean labels;
  GdkRGBA col[3];
  int n_col;
  double pos[3];
  const char **cats;
  int n_cats;
} ChCx;

struct OdChart {
  GSList *arena;
  GPtrArray *datas;
  GdkRGBA dk1, lt1, dk2, lt2, accent[6];
  const char *major_font, *minor_font;
  int style;
  gboolean date1904, rounded;
  gboolean has_def_bg, has_def_border;
  GdkRGBA def_bg, def_border;
  ChSp sp, plot_sp;
  ChTx tx;
  ChTitle title;
  gboolean auto_title_deleted;
  ChLayout plot_layout;
  ChGroup **groups;
  int n_groups;
  ChAxis **axes;
  int n_axes;
  gboolean has_legend, legend_overlay;
  char legend_pos;
  ChLayout legend_layout;
  ChSp legend_sp;
  ChTx legend_tx;
  ChLegEntry *leg_entries;
  int n_leg_entries;
  enum { CH_BLANK_GAP, CH_BLANK_ZERO, CH_BLANK_SPAN } blanks;
  ChCx *cx;
  const char *note;
};

gpointer ch_alloc(OdChart *c, gsize n);
char    *ch_strdup(OdChart *c, const char *s);
ChData  *ch_data_new(OdChart *c, int n);
void     ch_data_clear(ChData *d);

gboolean ch_parse(OdChart *c, xmlNodePtr root, GError **error);
gboolean ch_parse_cx(OdChart *c, xmlNodePtr root, GError **error);
void     ch_tx_init(ChTx *t);
ChTx     ch_tx_merge(ChTx base, const ChTx *over);
void     ch_tint(GdkRGBA *c, double lum_mod, double lum_off);

void     ch_cx_build(OdChart *c);
void     ch_cx_free(ChCx *x);
void     ch_geo_cache(OdChart *c, const char *base64);
GPtrArray *ch_geo_world(void);
char    *ch_geo_norm(const char *name);
void     ch_geo_assign(OdChart *c, GPtrArray *regions, ChCxSer *s, int n);
const char *ch_cx_level(const ChData *d, int n, int i, int k);
int      ch_cx_levels(const ChData *d, int n);

char    *ch_format(double v, const char *code, gboolean date1904);
gboolean ch_fmt_is_date(const char *code);
void     ch_date_parts(double serial, gboolean date1904, int *y, int *m, int *d);
double   ch_date_serial(int y, int m, int d, gboolean date1904);

typedef struct {
  double x, y, w, h;
} ChRect;

typedef struct {
  ChRich rich;
  double x, y;
  double ax, ay;
  ChTx tx;
  ChSp sp;
  double dx, dy;
  double lx, ly;
  gboolean leader;
  double maxw;
} ChLabel;

typedef struct {
  cairo_t *cr;
  PangoContext *pc;
  OdChart *c;
  ChRect full, plot;
  GArray *labels;
  GPtrArray *tmp;
} ChDraw;

PangoLayout *ch_text(ChDraw *d, const char *text, const ChTx *tx, double width);
void  ch_text_size(ChDraw *d, const char *text, const ChTx *tx, double width, double *w, double *h);
void  ch_show(ChDraw *d, PangoLayout *l, const ChTx *tx, double x, double y);
void  ch_fill_path(ChDraw *d, const ChFill *f, const GdkRGBA *autoc, ChRect r);
void  ch_stroke(ChDraw *d, const ChLine *l, const GdkRGBA *autoc, double autow);
const char *ch_keep(ChDraw *d, char *s);
int   ch_ser_points(const ChSer *s);
double ch_val(const ChData *d, int i);
const char *ch_cat_text(ChDraw *d, const ChData *c, int i, const char *fmt);
double ch_axis_pos(const ChAxis *a, double v);
double ch_cat_pos(const ChAxis *a, const ChSer *s, int i);
double ch_axis_slot(const ChAxis *a);
double ch_cross_value(const ChAxis *a);
GdkRGBA ch_line_gray(const OdChart *c);
double ch_stack(const ChGroup *g, int ser, int i, double *base);
GdkRGBA ch_auto_color(const OdChart *c, int i, int n);
gboolean ch_group_varied(const OdChart *c, const ChGroup *g);
void  ch_point_style(const OdChart *c, const ChGroup *g, const ChSer *s, int pt, ChFill *fill, ChLine *line, GdkRGBA *autoc);
gboolean ch_marker_style(const OdChart *c, const ChGroup *g, const ChSer *s, int pt, ChMarker *out, GdkRGBA *autoc);
void  ch_draw_marker(ChDraw *d, const ChMarker *m, const GdkRGBA *autoc, double x, double y);
void  ch_draw_group(ChDraw *d, ChGroup *g);
void  ch_draw_pie(ChDraw *d, ChGroup *g, ChRect area);
void  ch_draw_box(ChDraw *d, ChGroup *g);
void  ch_draw_tree(ChDraw *d, ChGroup *g, ChRect area);
void  ch_draw_map(ChDraw *d, ChGroup *g, ChRect area);
gboolean ch_make_label(ChDraw *d, const ChGroup *g, const ChSer *s, int i, ChLabel *out, ChLblPos *pos);
void  ch_put_label(ChDraw *d, ChLabel *l, double x, double y, double ax, double ay);
void  ch_draw_radar(ChDraw *d, ChGroup **gs, int n, ChRect area);

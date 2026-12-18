#pragma once
#include <gtk/gtk.h>

typedef struct ShBook ShBook;
typedef struct { int r1, c1, r2, c2; } ShRange;

typedef struct {
  ShRange range;
  char *url;
  char *location;
  char *tip;
} ShLink;

typedef enum {
  SH_CF_CELL_IS, SH_CF_EXPRESSION, SH_CF_COLOR_SCALE, SH_CF_DATA_BAR, SH_CF_ICON_SET,
  SH_CF_TOP10, SH_CF_ABOVE_AVERAGE, SH_CF_DUPLICATE, SH_CF_UNIQUE,
  SH_CF_CONTAINS, SH_CF_NOT_CONTAINS, SH_CF_BEGINS, SH_CF_ENDS,
  SH_CF_BLANKS, SH_CF_NOT_BLANKS, SH_CF_ERRORS, SH_CF_NOT_ERRORS, SH_CF_TIME_PERIOD,
} ShCondType;

typedef enum {
  SH_OP_BETWEEN, SH_OP_NOT_BETWEEN, SH_OP_EQ, SH_OP_NE, SH_OP_GT, SH_OP_LT, SH_OP_GE, SH_OP_LE,
} ShOp;

typedef enum { SH_V_MIN, SH_V_MAX, SH_V_NUM, SH_V_PERCENT, SH_V_PERCENTILE, SH_V_FORMULA, SH_V_AUTO_MIN, SH_V_AUTO_MAX } ShCfvoType;
typedef struct { ShCfvoType type; char *val;  gboolean gt;  } ShCfvo;

enum {
  SH_DX_COLOR = 1 << 0, SH_DX_FILL = 1 << 1, SH_DX_BOLD = 1 << 2, SH_DX_ITALIC = 1 << 3,
  SH_DX_UNDERLINE = 1 << 4, SH_DX_STRIKE = 1 << 5, SH_DX_NUMFMT = 1 << 6, SH_DX_BORDER = 1 << 7,
};
typedef struct {
  guint mask;
  guint32 color, fill;
  guint8 bold, italic, underline, strike;
  guint8 border[4];
  guint32 bcolor[4];
  char *numfmt;
} ShDxf;

typedef struct {
  GArray *ranges;
  ShCondType type;
  ShOp op;
  int priority;
  gboolean stop;
  char *f[2];
  char *text;
  int rank;
  gboolean percent, bottom;
  gboolean below, equal;
  int stddev;
  ShDxf dxf;
  int n_cfvo;
  ShCfvo cfvo[5];
  guint32 colors[5];
  char *icons;
  gboolean reverse, hide_value;
  gboolean bar_solid, bar_border;
  guint32 bar_border_color;
  gboolean bar_axis_mid, bar_no_axis;
  int bar_min_len, bar_max_len;
} ShCond;

typedef enum { SH_DV_ANY, SH_DV_WHOLE, SH_DV_DECIMAL, SH_DV_LIST, SH_DV_DATE, SH_DV_TIME, SH_DV_LENGTH, SH_DV_CUSTOM } ShValidType;
typedef struct {
  GArray *ranges;
  ShValidType type;
  ShOp op;
  char *f[2];
  gboolean allow_blank, no_dropdown;
  int error_style;
  gboolean show_error, show_prompt;
  char *error_title, *error, *prompt_title, *prompt;
} ShValid;

typedef struct { int r, c; char *author, *text; } ShNote;

typedef enum { SH_OBJ_IMAGE, SH_OBJ_CHART, SH_OBJ_SHAPE } ShObjKind;
typedef enum { SH_ANCHOR_TWO, SH_ANCHOR_ONE, SH_ANCHOR_ABS } ShAnchor;
typedef struct {
  int ref;
  GBytes *bytes;
  char *mime;
  char *part;
  gboolean edited;
  gpointer chart;
  cairo_surface_t *surface;
  gboolean failed;
  gboolean vector;
} ShMedia;
typedef struct {
  ShObjKind kind;
  ShAnchor anchor;
  int edit_as;
  int r1, c1, r2, c2;
  double dx1, dy1, dx2, dy2;
  double w, h;
  ShMedia *media;
  double sub[4];
  double crop[4];
  double rotation;
  gboolean flip_h, flip_v;
  char *geom;
  guint32 fill, line;
  double line_w;
  char *text;
  guint32 text_color;
  float text_size;
  gboolean text_bold, text_center;
  int index;
  gboolean moved;
  double box[4];
} ShObject;

typedef struct {
  int col;
  GHashTable *values;
  gboolean blanks;
  int n_custom;
  ShOp op[2];
  char *val[2];
  gboolean and_;
  char *raw;
} ShFilterCol;
typedef struct { ShRange range; GPtrArray *cols;  } ShFilter;

typedef struct {
  char *name;
  ShRange range;
  int header_rows, totals_rows;
  GPtrArray *cols;
  char *style;
  gboolean row_stripes, col_stripes, first_col, last_col;
  ShFilter *filter;
  gboolean filter_changed;
  char *part;
} ShTable;

typedef struct {
  ShRange ref;
  int r1, c1, r2, c2;
  gboolean two, row, del1, del2;
} ShDataTable;

typedef struct {
  GPtrArray *links, *conds, *valids, *notes, *objects, *tables;
  ShFilter *filter;
  GArray *dtables;
  GArray *gone;
  gboolean filter_changed, links_changed, notes_changed;
} ShExtras;

typedef struct {
  char *name;
  char *formula;
  int sheet;
  gboolean hidden;
} ShName;

ShExtras *sh_extras_new(void);
void      sh_extras_free(ShExtras *x);
ShExtras *sh_extras_copy(const ShExtras *x);

ShLink   *sh_link_new(ShExtras *x, ShRange range, const char *url, const char *location);
ShCond   *sh_cond_new(ShExtras *x, ShCondType type);
ShValid  *sh_valid_new(ShExtras *x, ShValidType type);
ShNote   *sh_note_new(ShExtras *x, int r, int c, const char *author, const char *text);
ShObject *sh_object_new(ShExtras *x, ShObjKind kind);
ShTable  *sh_table_new(ShExtras *x, const char *name, ShRange range);
ShFilter *sh_filter_new(ShRange range);
ShFilterCol *sh_filter_col(ShFilter *f, int col, gboolean create);
void      sh_filter_col_remove(ShFilter *f, int col);
void      sh_filter_free(ShFilter *f);
ShMedia  *sh_media_new(GBytes *bytes, const char *mime);
ShMedia  *sh_media_ref(ShMedia *m);
void      sh_media_unref(ShMedia *m);

GPtrArray *sh_names_new(void);
GPtrArray *sh_names_copy(GPtrArray *names);
ShName   *sh_name_add(GPtrArray *names, const char *name, const char *formula, int sheet);

const ShLink *sh_link_at(const ShExtras *x, int r, int c);
const ShNote *sh_note_at(const ShExtras *x, int r, int c);
const ShValid *sh_valid_at(const ShExtras *x, int r, int c);

gboolean sh_range_shift(ShRange *r, gboolean rows, int at, int n);
void      sh_ranges_origin(const GArray *ranges, int *r, int *c);
gboolean  sh_ranges_contain(const GArray *ranges, int r, int c);
gboolean  sh_ranges_shift(GArray *ranges, char **f, int nf, const char *name, gboolean rows, int at, int n);
void      sh_anchor_shift(int *index, double *offset, int at, int n);
void      sh_extras_shift(ShExtras *x, const char *name, gboolean home, gboolean rows, int at, int n);
void      sh_names_shift(GPtrArray *names, const char *name, gboolean rows, int at, int n);

#pragma once
#include <gtk/gtk.h>

#include "chart/chart.h"

#define SL_EMU_PER_PT 12700.0

typedef struct { float r, g, b, a; } SlColor;

typedef enum { SL_FILL_NONE, SL_FILL_SOLID, SL_FILL_GRAD, SL_FILL_IMAGE } SlFillType;

typedef struct { float pos; SlColor c; } SlStop;

typedef struct {
  SlFillType type;
  SlColor color;
  int n_stops;
  SlStop *stops;
  float angle;
  gboolean boxed;
  float focus[4];
  gboolean radial;
  float off_x, off_y;
  float radius;
  char *image;
  char *fx;
  float image_alpha;
  float crop[4];
  float rect[4];
  gboolean tile;
  float tile_sx, tile_sy;
  float tile_w, tile_h;
  float tile_tx, tile_ty;
  gboolean tile_once;
  int tile_ax, tile_ay;
  gboolean tile_fx, tile_fy;
} SlFill;

typedef enum { SL_ARROW_NONE, SL_ARROW_TRIANGLE, SL_ARROW_OPEN, SL_ARROW_STEALTH, SL_ARROW_OVAL, SL_ARROW_DIAMOND } SlArrow;

typedef struct {
  SlFill fill;
  float width;
  int dash;
  SlArrow head, tail;
  int head_size, tail_size;
} SlLine;

enum {
  SL_RUN_SIZE = 1 << 0, SL_RUN_BOLD = 1 << 1, SL_RUN_ITALIC = 1 << 2,
  SL_RUN_UNDERLINE = 1 << 3, SL_RUN_COLOR = 1 << 4, SL_RUN_FONT = 1 << 5, SL_RUN_STRIKE = 1 << 6,
};

typedef enum { SL_RUN_TEXT, SL_RUN_BREAK, SL_RUN_FIELD_SLIDENUM, SL_RUN_FIELD } SlRunKind;

typedef struct {
  SlRunKind kind;
  char *text;
  float size;
  gboolean bold, italic, underline, strike;
  int baseline;
  SlColor color;
  char *font;
  int caps;
  float spacing;
  gboolean has_mark;
  SlColor mark;
  char *link;
  char *fld;
  char *math;
  gboolean math_display;
  char *rpr_xml;
  guint dirty;
} SlRun;

typedef enum { SL_ALIGN_LEFT, SL_ALIGN_CENTER, SL_ALIGN_RIGHT, SL_ALIGN_JUSTIFY } SlAlign;
typedef enum { SL_BULLET_NONE, SL_BULLET_CHAR, SL_BULLET_NUM } SlBulletType;

#define SL_MAX_TABS 12

typedef struct {
  SlRun *runs;
  int n_runs;
  int level;
  SlAlign align;
  float mar_l, indent;
  float line_pct;
  float line_pts;
  float spc_bef, spc_aft;
  SlBulletType bullet;
  char *bu_char;
  char *bu_font;
  gboolean bu_has_color;
  SlColor bu_color;
  float bu_size;
  int bu_scheme;
  int bu_start;
  float end_size;
  float tab_size;
  int n_tabs;
  float tabs[SL_MAX_TABS];
  char tab_align[SL_MAX_TABS];
  char *ppr_xml;
  char *endrpr_xml;
  gboolean align_dirty;
  gboolean bullet_dirty;
  gboolean level_dirty;
  gboolean spacing_dirty;
} SlPara;

typedef enum {
  SL_NUM_ARABIC_PERIOD, SL_NUM_ARABIC_PAREN_R, SL_NUM_ARABIC_PARENS, SL_NUM_ARABIC_PLAIN,
  SL_NUM_ALPHA_LC_PERIOD, SL_NUM_ALPHA_UC_PERIOD, SL_NUM_ALPHA_LC_PAREN_R, SL_NUM_ALPHA_UC_PAREN_R,
  SL_NUM_ROMAN_LC_PERIOD, SL_NUM_ROMAN_UC_PERIOD,
} SlNumScheme;

typedef enum { SL_ANCHOR_TOP, SL_ANCHOR_MIDDLE, SL_ANCHOR_BOTTOM } SlAnchor;
typedef enum { SL_AUTOFIT_NONE, SL_AUTOFIT_SHRINK, SL_AUTOFIT_RESIZE } SlAutofit;

typedef struct {
  SlPara *paras;
  int n_paras;
  float ins_l, ins_t, ins_r, ins_b;
  SlAnchor anchor;
  gboolean anchor_ctr;
  gboolean wrap;
  SlAutofit autofit;
  float font_scale;
  float spc_reduction;
  int cols;
  float col_gap;
  int vert;
  float rot;
  char *bodypr_xml;
  char *lststyle_xml;
  gboolean anchor_dirty, fit_dirty;
} SlText;

typedef enum { SL_PATH_MOVE, SL_PATH_LINE, SL_PATH_CUBIC, SL_PATH_QUAD, SL_PATH_ARC, SL_PATH_CLOSE } SlPathOp;

typedef struct {
  SlPathOp op;
  float p[6];
} SlPathCmd;

typedef struct {
  float w, h;
  gboolean fill, stroke;
  int shade;
  int n_cmds;
  SlPathCmd *cmds;
} SlPath;

typedef struct {
  int n_paths;
  SlPath *paths;
} SlGeom;

typedef struct {
  gboolean on;
  SlColor color;
  float blur, dist, dir;
  float sx, sy;
  gboolean turns;
} SlShadow;

typedef struct {
  SlText *text;
  SlFill fill;
  SlLine border[4];
  int grid_span, row_span;
  gboolean merged;
  gboolean own_fill;
  guint own_border;
  guint dirty;
} SlCell;

typedef struct {
  gboolean has_fill, has_color, bold;
  SlFill fill;
  SlColor color;
  SlLine border[6];
  gboolean has_border[6];
} SlTblPart;

enum { SL_TBL_WHOLE, SL_TBL_BAND1H, SL_TBL_BAND2H, SL_TBL_BAND1V, SL_TBL_BAND2V, SL_TBL_LAST_COL, SL_TBL_FIRST_COL,
       SL_TBL_LAST_ROW, SL_TBL_FIRST_ROW, SL_TBL_PARTS };

typedef struct {
  int ref;
  gboolean first_row, last_row, first_col, last_col, band_row, band_col;
  SlColor text_color;
  SlTblPart part[SL_TBL_PARTS];
} SlTblStyle;

typedef struct {
  int rows, cols;
  SlTblStyle *style;
  int *row_src, *col_src;
  gboolean *row_new, *col_new;
  float *col_w, *row_h;
  SlCell *cells;
} SlTable;

typedef struct {
  int ref;
  OdChart *chart;
} SlChart;

typedef struct {
  int ref;
  gboolean video;
  char *part;
  char *url;
  int fd;
  double start, end;
  double fade_in, fade_out;
} SlMedia;

typedef enum { SL_SHAPE_SP, SL_SHAPE_PIC, SL_SHAPE_GROUP, SL_SHAPE_TABLE, SL_SHAPE_CHART, SL_SHAPE_OTHER } SlKind;

typedef enum {
  SL_PH_NONE, SL_PH_TITLE, SL_PH_CTR_TITLE, SL_PH_SUBTITLE, SL_PH_BODY, SL_PH_OBJ,
  SL_PH_DATE, SL_PH_FOOTER, SL_PH_SLIDENUM, SL_PH_PIC, SL_PH_OTHER,
} SlPhType;

enum {
  SL_DIRTY_XFRM = 1 << 0, SL_DIRTY_TEXT = 1 << 1, SL_DIRTY_FILL = 1 << 2, SL_DIRTY_LINE = 1 << 3,
  SL_DIRTY_TABLE = 1 << 4,
  SL_DIRTY_SHADOW = 1 << 5,
  SL_DIRTY_GEOM = 1 << 6,
  SL_DIRTY_PICTURE = 1 << 7,
  SL_DIRTY_IMAGE = 1 << 8,
  SL_DIRTY_LOCK = 1 << 9,
};

typedef struct SlSmart SlSmart;
typedef struct SlShape SlShape;
struct SlShape {
  SlKind kind;
  int id;
  char *name;
  double x, y, w, h;
  double rot;
  gboolean flip_h, flip_v;
  gboolean hidden;
  gboolean locked;
  gboolean pinned;
  char *prst;
  float adj[8];
  float corner[12];
  SlGeom *geom;
  char *geom_src;
  SlShadow shadow;
  float glow, soft;
  SlColor glow_color;
  gboolean bg_fill;
  gboolean has_tx_box;
  float tx_box[4];
  gboolean is_line;
  SlFill fill;
  SlLine line;
  SlText *text;
  SlPhType ph;
  int ph_idx;
  char *image;
  char *image_fx;
  char *image_svg;
  char *image_orig;
  float crop_l, crop_t, crop_r, crop_b;
  float image_alpha;
  SlShape **children;
  int n_children;
  double ch_x, ch_y, ch_w, ch_h;
  SlTable *table;
  SlChart *chart;
  SlSmart *smart;
  SlMedia *media;
  char *action;
  int ordinal;
  guint dirty;
  char *xml;
  char *clone_part;
  int clone_ordinal;
  char *src_path;
};

typedef struct {
  int ref;
  SlShape **shapes;
  int n_shapes;
  SlFill bg;
  char *part;
  char *name;
} SlLayer;

typedef enum {
  SL_TR_NONE,
  SL_TR_CUT, SL_TR_FADE, SL_TR_FADE_BLACK, SL_TR_PUSH, SL_TR_WIPE, SL_TR_COVER, SL_TR_PULL, SL_TR_SPLIT, SL_TR_ZOOM,
  SL_TR_CIRCLE, SL_TR_DIAMOND, SL_TR_PLUS, SL_TR_WEDGE, SL_TR_WHEEL, SL_TR_BLINDS, SL_TR_CHECKER, SL_TR_COMB, SL_TR_DISSOLVE, SL_TR_BARS,
  SL_TR_STRIPS, SL_TR_NEWS, SL_TR_FLASH, SL_TR_CUBE, SL_TR_BOX, SL_TR_FLIP, SL_TR_DOORS, SL_TR_WINDOW, SL_TR_GALLERY, SL_TR_ZOOM_THROUGH,
  SL_TR_REVEAL, SL_TR_RIPPLE, SL_TR_VORTEX, SL_TR_FALL, SL_TR_PEEL, SL_TR_MORPH, SL_TR_RANDOM,
  SL_TR_LAST,
} SlTransType;

typedef struct {
  SlTransType type;
  int dx, dy;
  gboolean out, horz;
  int ms;
  int n;
  int advance;
  gboolean no_click;
  gboolean sound_loop, sound_stop;
} SlTransition;

typedef struct SlTiming SlTiming;

typedef struct {
  int ref;
  guint stamp;
  SlFill bg;
  SlLayer *layer;
  SlShape **shapes;
  int n_shapes;
  SlTransition trans;
  char *trans_sound;
  SlTiming *timing;
  gboolean skip;
  char *notes;
  char *part;
  char *src_part;
  char *rid;
  guint sld_id;
  gboolean dirty;
  gboolean bg_dirty, notes_dirty, trans_dirty, timing_dirty, skip_dirty;
  gboolean bg_reset;
  char *layout;
  int next_id;
  GHashTable *new_media;
} SlSlide;

typedef enum { SL_FORMAT_PPTX, SL_FORMAT_ODP, SL_FORMAT_PPT } SlFormat;

typedef struct SlPres SlPres;
struct SlPres {
  SlFormat format;
  double width, height;
  GPtrArray *slides;
  GHashTable *media;
  GHashTable *part_types;
  gpointer reader;
  GDestroyNotify reader_free;
  gpointer img_cache;
  char *notice;
  gboolean show_loop, show_still, show_manual;
  int show_from, show_to;
  double xf_k, xf_dx, xf_dy;
};

SlColor  sl_rgb(guint32 rgb);
SlColor  sl_rgba(float r, float g, float b, float a);
gboolean sl_color_parse(const char *hex, SlColor *out);
void     sl_fill_solid(SlFill *f, SlColor c);
void     sl_fill_clear(SlFill *f);
void     sl_fill_copy(SlFill *dst, const SlFill *src);

SlText  *sl_text_new(void);
SlPara  *sl_text_add_para(SlText *t);
SlRun   *sl_para_add_run(SlPara *p, const char *text);
SlText  *sl_text_copy(const SlText *t);
void     sl_text_free(SlText *t);
char    *sl_text_plain(const SlText *t);
void     sl_run_clear(SlRun *r);
void     sl_run_copy(SlRun *dst, const SlRun *src);
void     sl_para_clear(SlPara *p);
void     sl_para_copy(SlPara *dst, const SlPara *src);

SlShape *sl_shape_new(SlKind kind);
SlShape *sl_shape_copy(const SlShape *s);
void     sl_shape_free(SlShape *s);
void     sl_shape_add_child(SlShape *group, SlShape *child);
SlTable *sl_table_new(int rows, int cols);
void     sl_table_free(SlTable *t);
void     sl_table_restyle(SlTable *t);
void     sl_tbl_style_unref(SlTblStyle *s);
void     sl_table_insert_row(SlTable *t, int at, int like);
void     sl_table_insert_col(SlTable *t, int at, int like);
void     sl_table_delete_row(SlTable *t, int r);
void     sl_table_delete_col(SlTable *t, int c);
SlChart *sl_chart_new(OdChart *c);
SlChart *sl_chart_ref(SlChart *c);
void     sl_chart_unref(SlChart *c);

SlMedia *sl_media_new(gboolean video);
SlMedia *sl_media_ref(SlMedia *m);
void     sl_media_unref(SlMedia *m);

SlLayer *sl_layer_new(void);
SlLayer *sl_layer_ref(SlLayer *l);
void     sl_layer_unref(SlLayer *l);
void     sl_layer_add(SlLayer *l, SlShape *s);

SlSlide *sl_slide_new(void);
SlSlide *sl_slide_ref(SlSlide *s);
void     sl_slide_unref(SlSlide *s);
SlSlide *sl_slide_copy(const SlSlide *s);
void     sl_slide_add(SlSlide *s, SlShape *shape);
SlText  *sl_slide_text(const SlSlide *s, int n, SlShape **top);
void     sl_slide_touch(SlSlide *s);

SlPres  *sl_pres_new(SlFormat format, double width, double height);
void     sl_pres_free(SlPres *p);
GBytes  *sl_pres_media(SlPres *p, const char *part);
void     sl_pres_add_media(SlPres *p, const char *part, GBytes *bytes);

typedef struct { const char *id, *label; double w, h; const char *ooxml; } SlSizePreset;
const SlSizePreset *sl_size_presets(int *n);
const SlSizePreset *sl_size_preset_of(double w, double h);
char    *sl_size_words(double w, double h);
void     sl_resize_params(double ow, double oh, double nw, double nh, gboolean scale, double *k, double *dx, double *dy);
void     sl_shape_rescale(SlShape *sh, double k, double dx, double dy);
SlLayer *sl_layer_rescaled(const SlLayer *l, double k, double dx, double dy);
GHashTable *sl_layer_map_new(void);
void     sl_slide_rescale(SlSlide *s, double k, double dx, double dy, GHashTable *layers);
void     sl_pres_resized(SlPres *p, double nw, double nh, double k, double dx, double dy);

SlPres  *sl_pptx_read(const char *path, GError **error);
SlPres  *sl_odp_read(const char *path, GError **error);
SlPres  *sl_ppt_read(const char *path, GError **error);

#pragma once
#include <gtk/gtk.h>
#include <libxml/tree.h>
#include "doc.h"
#include "util.h"
#include "i18n.h"
#include "chart/chart.h"

#define WUNSET (-0x7fffffff)
#define TW(x) ((x) / 15.0)
#define EMU(x) ((x) / 9525.0)

typedef struct WDoc WDoc;
typedef struct WObj WObj;
typedef struct WTable WTable;
typedef struct WCell WCell;
typedef struct WFlow WFlow;
typedef struct WPart WPart;
typedef struct WNote WNote;
typedef struct WPage WPage;

typedef struct {
  gint8 b, i, strike, smallcaps, hidden, valign;
  const char *u;
  int sz;
  const char *font;
  const char *color;
  const char *bg;
  int jc;
  int ind_l, ind_r, ind_f;
  int sb, sa, line, rule;
  int num_id, ilvl;
  const char *pbg;
  GArray *tabs;
  const char *pbdr;
  gint8 contextual, page_before, keep_next, keep_lines, widow;
  gint8 caps, dstrike;
  gint8 rev;
  const char *rcol;
  int ls, pos;
} WProps;

typedef struct { int pos; char align, clear, leader; } WTab;

void wp_init(WProps *p);
void wt_num_indent(WDoc *d, WProps *p, int num_id, int ilvl);
void wt_context(WFlow *f);
void wp_merge(WProps *dst, const WProps *src);

typedef enum {
  WK_PSTYLE, WK_NUM, WK_JC, WK_IND, WK_SPACING, WK_PEXTRA, WK_SECT, WK_PB, WK_BLOCK,
  WK_RSTYLE,
  WK_BOLD, WK_ITALIC, WK_UNDERLINE, WK_STRIKE, WK_COLOR, WK_HIGHLIGHT, WK_SHADE, WK_SIZE,
  WK_FONT, WK_VALIGN, WK_SMALLCAPS, WK_HIDDEN, WK_REXTRA, WK_LINK, WK_LABEL, WK_RAWCH, WK_INVIS, WK_WRAP, WK_WRAPIN,
  WK_INS, WK_DEL, WK_RCHG, WK_PCHG,
  WK_N
} WKind;

#define WK_IS_RUN(k) ((k) >= WK_RSTYLE && (k) <= WK_LINK)
#define WK_IS_PARA(k) ((k) <= WK_BLOCK)

typedef struct {
  WKind kind;
  char *key;
  int v[4];
  char *s;
  const char *family;
  const char *who;
  char *raw;
  WProps *x;
  GArray *merged, *merged_base;
} WTag;

WTag       *wt_info(GtkTextTag *tag);
GtkTextTag *wt_bool(WDoc *d, WKind k, gboolean on);
GtkTextTag *wt_int(WDoc *d, WKind k, int v);
GtkTextTag *wt_str(WDoc *d, WKind k, const char *s);
GtkTextTag *wt_xml(WDoc *d, WKind k, int v, const char *s, const char *raw);
GtkTextTag *wt_font(WDoc *d, const char *rfonts_xml, const char *family);
GtkTextTag *wt_ind(WDoc *d, int l, int r, int f);
GtkTextTag *wt_spacing(WDoc *d, int b, int a, int line, int rule);
GtkTextTag *wt_raw4(WDoc *d, WKind k, const int v[4], const char *raw);
GtkTextTag *wt_num(WDoc *d, int num_id, int ilvl);
GtkTextTag *wt_block(WDoc *d, int ind, int jc);
GtkTextTag *wt_simple(WDoc *d, WKind k);
GtkTextTagTable *wt_table(WDoc *d);
GArray *wt_parse_tabs(const char *xml);
void wt_parse_ppr_extra(const char *xml, WProps *p);

void wt_fold(WDoc *d, GSList *tags, WProps *out, const char **pstyle);
void wt_run_props(WDoc *d, GSList *tags, WProps *out);
void wt_para_props(WDoc *d, GSList *tags, WProps *out);

enum { WC_WHOLE, WC_BAND1H, WC_BAND2H, WC_BAND1V, WC_BAND2V, WC_FIRSTCOL, WC_LASTCOL, WC_FIRSTROW, WC_LASTROW, WC_NW, WC_NE, WC_SW, WC_SE, WC_N };
#define WB_DOUBLE 0x10000
#define WB_DOTTED 0x20000
#define WB_DASHED 0x40000
#define WB_W(b) ((b) & 0xffff)
typedef struct {
  WProps p;
  int bdr[6];
  const char *col[6];
  const char *shade;
  int valign;
} WCond;

typedef enum { WS_PARA, WS_CHAR, WS_TABLE, WS_OTHER } WStyleType;

typedef struct {
  char *id, *name, *based, *next;
  WStyleType type;
  gboolean is_default, resolved, synthetic;
  WProps own, eff;
  WProps chain;
  WCond *cond[WC_N];
  int cell_mar_l, cell_mar_r, cell_mar_t, cell_mar_b, tbl_ind;
  int band_r, band_c;
  char *xml;
} WStyle;

typedef struct {
  int start, fmt, jc, ind_l, ind_hang, suff;
  int tab;
  char *text;
  const char *font;
  gint8 b; const char *color; int sz;
  gboolean lgl;
} WLvl;

enum { NF_DECIMAL, NF_BULLET, NF_LLETTER, NF_ULETTER, NF_LROMAN, NF_UROMAN, NF_NONE, NF_DECZERO,
       NF_RLOWER, NF_RUPPER };

typedef struct { int id; WLvl lvl[9]; } WAbsNum;
typedef struct { int id; WAbsNum *abs; int start_override[9]; } WNum;

WStyle *ws_get(WDoc *d, const char *id);
WStyle *ws_by_name(WDoc *d, const char *name);
const char *ws_default_para(WDoc *d);
WStyle *ws_ensure_builtin(WDoc *d, const char *kind);
WStyle *ws_add(WDoc *d, const char *id, const char *name, WStyleType type);
WNum   *wn_get(WDoc *d, int num_id);
int     wn_new_list(WDoc *d, gboolean bullets);
char   *wn_format(WLvl *lvl, int value);
const char *wn_special(int num_fmt, int value);

typedef enum { WO_IMAGE, WO_TABLE, WO_RAW, WO_BLOCKRAW, WO_LABEL, WO_PB, WO_NOTE } WObjType;

typedef struct {
  enum { SH_RECT, SH_ROUND, SH_ELLIPSE, SH_LINE, SH_PIC, SH_TRI, SH_ARROW, SH_DIAMOND } kind;
  double x, y, w, h;
  gboolean fliph, flipv;
  double rot;
  const char *fill, *line;
  double lw;
  GBytes *img;
  WFlow *flow;
  double ins[4];
  int valign;
} WShape;

typedef struct {
  int cx, cy;
  int fx, fy;
  gint8 rel_h, rel_v;
  gint8 al_h, al_v;
  gint8 wrap;
} WGeom;
enum { WREL_COLUMN, WREL_MARGIN, WREL_PAGE, WREL_PARA, WREL_LINE };
enum { WWRAP_NONE, WWRAP_SQUARE, WWRAP_TOPBOTTOM };
enum { WFLD_NONE, WFLD_PAGE, WFLD_NUMPAGES };

struct WObj {
  int ref;
  WObjType type;
  char *xml;
  GtkTextChildAnchor *anchor;
  GBytes *img;
  char *img_ext;
  OdChart *chart;
  GBytes *chart_xml;
  GPtrArray *shapes;
  WGeom g;
  float crop[4];
  int dist[4];
  gboolean floating, behind;
  WTable *table;
  char *text;
  int lab_jc;
  const WLvl *lvl;
  WNote *note;
  int field;
  int pb_kind;
  gboolean in_run;
  WPart *part;
  gboolean block;
  gint8 mark;
  gint8 comment;
  int comment_id;
  gboolean note_mark;
};

WObj *wo_new(WObjType t);
WObj *wo_ref(WObj *o);
void  wo_unref(WObj *o);
WObj *wo_copy(WDoc *d, WObj *o);
WObj *wo_of(GtkTextChildAnchor *a);
GPtrArray *wo_shapes(WObj *o);
OdChart *wo_chart(WDoc *d, GBytes *xml);
gboolean wo_invisible(WObj *o);
gboolean wo_where(WObj *o, GtkTextBuffer **b, GtkTextIter *it);
gboolean wo_drawn(WObj *o);
void  wo_set_geom(WObj *o, const WGeom *g);
GtkTextChildAnchor *wo_insert(WDoc *d, GtkTextBuffer *b, GtkTextIter *at, WObj *o);

typedef struct { int idx; WObj *o; float w, h, asc; int num; } WRObj;
typedef struct {
  int start, len;
  float x, y, w, asc, h;
  float tasc, th;
  gint16 piece, k;
} WLine;
typedef struct { int start; float x, w, indent; PangoLayout *lay; } WPiece;

typedef struct {
  WLine *l; int n;
  WPiece *pc; int npc;
  WRObj *o; int no;
  float h, sb, sa;
  float y;
  float x0, x1;
  float wrapped;
  guint wrap_key;
  guint valid : 1, brk : 2, keep_next : 1, keep_lines : 1, widow : 1, page_before : 1, contextual : 1,
        notes : 1, fields : 1, floats : 1, leaders : 1, para_end : 1, cont : 1;
  gboolean auto_b, auto_a;
  int num;
  const char *style, *pbg, *pbdr;
  WTable *table;
  struct WTFrag *tf;
  float tx;
  GArray *sp;
  guint sp_age;
} WPar;
enum { WBRK_NONE, WBRK_PAGE, WBRK_COLUMN };

typedef struct { double x0, y0, x1, y1; gboolean tb; } WExcl;
typedef struct { WObj *o; double x, y, w, h; int page; } WFloatV;

typedef struct { double pg_x, pg_y, pg_w, pg_h, mar_l, mar_r, mar_t, mar_b; } WFrame;

struct WFlow {
  WDoc *d;
  int ref;
  GtkTextBuffer *b;
  GPtrArray *pars;
  double w, h;
  gboolean dirty, readonly;
  WCell *cell;
  WObj *shape_obj;
  WPart *part;
  WNote *note;
  GArray *floats;
  GArray *marks;
  int del_line;
};

WFlow *wf_new(WDoc *d, WPart *part);
void   wf_free(WFlow *f);
void   wf_copy_text(WFlow *to, WFlow *from);
WFlow *wf_of(GtkTextBuffer *b);
WFlow *wf_parent(WFlow *f, GtkTextIter *at);
WPar  *wf_par(WFlow *f, int line, double w, const WExcl *ex, int nex);
double  wf_before(WFlow *f, int line);
void   wf_gap(WFlow *f, int line, double *before, double *after);
double wf_layout(WFlow *f, double w, const WFrame *frame);
double wf_break(WFlow *f, double from, double avail);
void   wf_dirty(WFlow *f, int line0, int line1);
void   wf_dirty_all(WFlow *f);
void   wf_touch(WFlow *f);
void   wf_set_page(WFlow *f, const char *page, const char *total);
void   wf_draw(WFlow *f, cairo_t *cr, int line, int l0, int l1, double x, double y);
int    wf_hit(WFlow *f, int line, int l, double x);
gboolean wf_caret(WFlow *f, int line, int col, gboolean line_end, int *l, double *x);
PangoLayout *wf_line_layout(WFlow *f, int line, int l);
void   wf_float_pos(WObj *o, const WFrame *fr, double col_x, double col_w, double par_y, double *x, double *y);
void   wf_trim(WDoc *d);
gboolean wf_empty(WFlow *f);
int    wf_lines(WFlow *f);
void   wf_seal(WFlow *f);
gboolean wf_range_box(WFlow *f, int line, int l, int s, int e, double *x0, double *x1, gboolean *obj);
gboolean wf_obj_pos(WFlow *f, int line, int k, int *l, double *x, double *y);
double wu_page_text_w(WDoc *d);

typedef struct WWrap { struct WWrap *up; char *open, *close, *pre, *post; } WWrap;

struct WCell {
  WFlow *flow;
  GtkTextBuffer *buf;
  WTable *table;
  char *tcpr;
  WWrap *wrap;
  char *pre;
  int span, vmerge;
  int rowspan;
  const char *shade;
  int valign;
  const WCond *ts;
  int sbdr[4];
  const char *sbdr_col[4];
  int bdr[4];
  const char *bdr_col[4];
  int mar_l, mar_r, mar_t, mar_b;
  int row, col;
  double x, w, cx, cw, ch;
  double done;
};

typedef struct {
  GPtrArray *cells;
  char *trpr, *prex;
  WWrap *wrap;
  char *pre, *tail;
  int min_h, exact_h;
  gboolean header, cant_split;
  int before;
  double h, pt, pb;
} WRow;

struct WTable {
  WObj *obj;
  char *tblpr;
  char *tail;
  GArray *cols;
  GPtrArray *rows;
  int ind, jc;
  int bdr[6];
  const char *bdr_col[6];
  guint own_bdr;
  WStyle *style;
  guint look;
  int mar_l, mar_r, mar_t, mar_b;
  gboolean readonly;
  gboolean dirty;
  double lay_w, w;
};

typedef struct { WCell *c; float x, y, w, h, cy; float from, to; guint8 top, bottom, rep; } WCellV;
typedef struct WTFrag { WTable *t; GArray *cv; double h; int r0, r1; } WTFrag;

enum { WLOOK_FIRSTROW = 0x20, WLOOK_LASTROW = 0x40, WLOOK_FIRSTCOL = 0x80, WLOOK_LASTCOL = 0x100, WLOOK_NOH = 0x200, WLOOK_NOV = 0x400 };
void    wtab_use_style(WDoc *d, WTable *t);
WTable *wtab_new(void);
void    wtab_free(WTable *t);
WCell  *wtab_cell_new(WDoc *d);
WTable *wtab_copy(WDoc *d, WTable *t);
void    wtab_finish(WTable *t);
WTable *wtab_new_simple(WDoc *d, int rows, int cols, int width);
void    wtab_measure(WDoc *d, WTable *t, double avail);
WTFrag *wtab_next(WDoc *d, WTable *t, int *row, double avail, gboolean force);
void    wtab_rewind(WTable *t);
void    wtf_free(WTFrag *f);
void    wtab_paint_back(WDoc *d, WTFrag *f, cairo_t *cr, double x, double y);
void    wtab_paint_lines(WDoc *d, WTFrag *f, cairo_t *cr, double x, double y);
int     wtab_ncols(WTable *t);
WCell  *wtab_at(WTable *t, int row, int col);

typedef struct { WTable *t; int r0, c0, r1, c1; } WSel;
typedef enum { WT_ROW_ABOVE, WT_ROW_BELOW, WT_COL_LEFT, WT_COL_RIGHT, WT_DEL_ROW, WT_DEL_COL, WT_DEL_TABLE,
               WT_MERGE, WT_SPLIT } WTabOp;
gboolean wtab_can(WDoc *d, const WSel *s, WTabOp op);
void     wtab_do(WDoc *d, WSel s, WTabOp op);
const char *wtab_col_mark(WTable *t, int col, const char *el);
void     wtab_shade(WDoc *d, WSel s, const char *hex);
void     wtab_change(WDoc *d, WTable *t, WTabOp op, int at, int n);
void     wtab_fill_head(WDoc *d, WSel s, const char *hex);
WTable  *wtab_new_like(WDoc *d, WTable *like, int rows, int cols, int width);
void     wtab_set_widths(WTable *t, const double *part, int width);
void     wtab_set_col(WDoc *d, WTable *t, int border, double dx);
WTable  *wtab_state(WDoc *d, WTable *t);
void     wtab_restore(WDoc *d, WTable *t, WTable *state);

struct WPart {
  char *path;
  char *root;
  WFlow *flow;
  GHashTable *rels;
  gboolean dirty, is_new, footer;
  gboolean keep;
  GString *rels_add;
};

struct WNote {
  int id, num;
  gboolean end;
  char *attrs;
  char *xml;
  WFlow *flow;
  gboolean placed, in_file;
};

typedef struct {
  double pg_w, pg_h, mar_l, mar_r, mar_t, mar_b, hdr, ftr;
  gboolean fix_t, fix_b;
  int ncol; double col_w[12], col_x[12];
  gboolean col_line;
  int type;
  gboolean title;
  int num_start, num_fmt;
  char *rid[6];
  WPart *part[6];
  int end_line;
  GtkTextTag *tag;
} WSect;

typedef struct { int par, l0, l1; double x, y, h; WTFrag *tf; } WFrag;
typedef struct {
  WNote *n;
  double y, from, to;
  double x, w;
  int sect, col;
  gboolean rule;
} WNoteV;

struct WPage {
  double x, y, w, h;
  int sect, num;
  const char *label;
  WPart *hdr, *ftr;
  double top, bottom, ftr_y, hdr_h, ftr_h;
  GArray *frags;
  GArray *notes;
  double notes_y;
  GArray *floats;
  GArray *excl;
  GArray *cols;
  int par0;
  gboolean resumable;
  struct WPgState *st;
  GArray *pvs, *boxes;
  guint tab_stamp;
};

typedef enum { WB_BODY, WB_CELL, WB_HEADER, WB_FOOTER, WB_NOTE, WB_SHAPE } WBoxKind;
typedef struct { WFlow *f; WBoxKind kind; double x, y, w, h; int parent; WObj *shape; gboolean rule; } WBox;
typedef struct { WFlow *f; int par, l0, l1; double x, y, h; WTFrag *tf; int box; } WPV;

void  wpg_init(WDoc *d);
void  wpg_free(WDoc *d);
void  wp_dirty(WDoc *d, int line);
gboolean wp_run(WDoc *d, double until_y, gint64 budget_us);
void  wp_views(WDoc *d, WPage *pg);
int   wp_page_at(WDoc *d, double y);
int   wp_page_of_line(WDoc *d, int line, int l);
void  wpg_sect_xml(WDoc *d, WSect *s, const char *xml);
WPart *wp_edit_part(WDoc *d, WPage *pg, gboolean footer);
WPart *wp_sect_part(WDoc *d, int sect, int kind, gboolean create);
void  wn_renumber(WDoc *d);
WNote *wn_new(WDoc *d, gboolean end);
WPart *wn_part(WDoc *d, gboolean end);

struct WDoc {
  OdDoc *od;
  GtkWidget *scroll, *view, *edit_bar;
  GtkTextBuffer *buf;
  WFlow *body;
  GtkTextTagTable *ttab;
  GHashTable *tags;
  int prio[9];
  double zoom, dpi;
  gboolean zoom_auto;
  int pg_w, pg_h, mar_l, mar_r, mar_t, mar_b;
  int default_tab, compat;
  GHashTable *styles;
  WProps defaults;
  char *def_pstyle;
  GHashTable *absnums, *nums;
  GHashTable *rels;
  char *theme_major, *theme_minor;
  char *theme_col[12];
  char *root_xml;
  char *body_sectpr;
  char *src;
  int next_rid, next_num, next_abs, img_count, next_part;
  GPtrArray *new_styles;
  GPtrArray *new_nums;
  GPtrArray *parts;
  GPtrArray *notes;
  WPart *note_part[2];
  gboolean sp_sum;
  gboolean no_expand_br;
  gboolean even_odd;
  int note_fmt[2];
  WPart *build_part;
  char *font_dir;
  PangoContext *pctx;
  PangoFontMap *fmap;
  GHashTable *fmetrics;
  GPtrArray *lays;
  guint lay_stamp;
  guint lost;
  char *save_note;
  GHashTable *hints;
  GPtrArray *wraps;
  guint script_id;
  GString *extra_refs;
  gboolean sect_done;
  guint tab_stamp;
  GHashTable *imgs;
  GPtrArray *pages;
  GPtrArray *sects;
  struct WPgState *pg_st;
  int dirty_line;
  double canvas_w, canvas_h;
  int inset;
  const char *fld_page, *fld_total;
  guint layout_id;
  double px;
  struct WUndo *undo;
  gboolean loading, replaying, internal;
  WFlow *act;
  int act_page;
  const WProps *tprops;
  GHashTable *tconds;
  WSel csel;
  WObj *osel;
  gboolean line_end;
  GtkWidget *eb_style, *eb_font, *eb_size, *eb_bold, *eb_italic, *eb_under, *eb_color, *eb_hl,
      *eb_align[4], *eb_bul, *eb_num, *eb_undo, *eb_redo, *eb_table, *eb_shade, *eb_review;
  gboolean eb_sync;
  guint eb_sync_id;
  GHashTable *pending_fmt;
  guint status_id, renum_id;
  GPtrArray *comments;
  char *cm_path, *cm_root, *cmx_path;
  gboolean cm_dirty;
  gboolean has_rev;
  gboolean track;
  gboolean track_saved;
  gboolean rev_ai;
  int rev_raw;
  int rev_view;
  struct WRec *rec;
  GPtrArray *rev_auth;
  char *find_text;
  char *find_last;
  int find_opt;
  gboolean printing;
  gboolean sp_typing;
  int src_fd;
  GArray *matches;
  int match_idx;
  gboolean editing;
  GArray *ai_ranges;
  struct OdAiMark *ai_mark;
  guint ai_undo;
  gboolean ai_clean;
};

typedef struct { WFlow *f; int s, e; int page; } WMatch;

gboolean wdocx_read(WDoc *d, const char *path, GError **error);
gboolean wodt_read(WDoc *d, const char *path, gboolean flat, GError **error);
gboolean wrtf_read(WDoc *d, const char *path, GError **error);
gboolean wdoc_read(WDoc *d, const char *path, GError **error);
int wdocx_tags(WDoc *d, WPart *part, const char *xml, gboolean paragraph, GtkTextTag *tags[40]);
char *wdocx_props(WDoc *d, GSList *tags, gboolean paragraph);
gboolean wdocx_write(WDoc *d, const char *path, GError **error);
gboolean wdocx_draft(WDoc *d, const char *path, GError **error);
void     wd_set_src(WDoc *d, const char *path);

void wd_hints(WDoc *d, GString *xml, gboolean save);

typedef struct {
  WDoc *d;
  GtkTextBuffer *b;
  int para_start, offset, start;
  GArray *ranges;
  GHashTable *last;
  gboolean need_sep;
  GtkTextTag *rev[2];
} WBuild;
void wb_init(WBuild *wb, WDoc *d, GtkTextBuffer *b);
void wb_text(WBuild *wb, const char *text, int len, GtkTextTag **tags, int n);
void wb_obj(WBuild *wb, WObj *o, GtkTextTag **tags, int n);
void wb_para(WBuild *wb, GtkTextTag **ptags, int n, GtkTextTag **mtags, int nm);
void wb_pagebreak(WBuild *wb, int kind);
void wb_done(WBuild *wb);
int  wb_offset(WBuild *wb);

enum { WL_COMMENTS = 1, WL_SHAPES = 2, WL_PICTURES = 4, WL_OBJECTS = 8, WL_COLUMNS = 16, WL_CHANGES = 32 };
typedef struct {
  int w, h, l, r, t, b, hdr, ftr;
  int type;
  int ncol, gap, start;
  gboolean land, title, line;
  const char *fmt;
  const char *rid[6];
} WSectNew;
WPart *wd_part_new(WDoc *d, gboolean footer, char **rid);
void   wd_sect_init(WSectNew *s);
void   wd_sect_page(WDoc *d, WSectNew *s);
char  *wd_sect_xml(WDoc *d, const WSectNew *s);
void   wd_sect_end(WDoc *d, WBuild *wb, const char *xml);
void   wd_parts_prune(WDoc *d);
WNote *wd_note_start(WDoc *d, WBuild *wb, WBuild *nb, gboolean end, gboolean own, gboolean space, GtkTextTag **tags, int n);
int    wd_field_kind(const char *instr);
WObj  *wd_field_new(int kind);
GtkTextTag *wd_tabs_tag(WDoc *d, const WTab *t, int n, int shift);
char  *wd_lost_text(WDoc *d);
typedef void (*WLineFunc)(WDoc *d, GtkTextBuffer *b, GtkTextIter *line, gpointer data);
void wd_walk(WDoc *d, WLineFunc f, gpointer data);
void wd_each_buffer(WDoc *d, void (*fn)(WDoc *d, GtkTextBuffer *b));
void wl_ensure(WDoc *d, GtkTextBuffer *b, int start, int end);
void wl_renumber(WDoc *d);

const char *wo_img_ext(GBytes *b);
GBytes *wo_wmf(const guint8 *p, gsize n, int tw, int th);
#define WAUTO_SP 281
GdkPixbuf *wv_load_image(GBytes *bytes, int w, int h);
void wv_draw_obj(WDoc *d, cairo_t *cr, WObj *o, double x, double y, double w, double h);
WObj *wo_parse_drawing(WDoc *d, OdZip *zip, const char *dir, GHashTable *rels, xmlNodePtr raw, xmlNodePtr dr,
                       void (*text)(gpointer ctx, WFlow *f, xmlNodePtr txbx), gpointer ctx);
WObj *wo_parse_vml(WDoc *d, OdZip *zip, const char *dir, GHashTable *rels, xmlNodePtr raw,
                   void (*text)(gpointer ctx, WFlow *f, xmlNodePtr txbx), gpointer ctx);

GtkWidget *wv_new(WDoc *d);
void   wv_contact(WDoc *d, const char *path, double scale, int cols, int from, int n);
void   wv_detach(WDoc *d);
void   wv_set_zoom(WDoc *d, double zoom);
double wv_fit_zoom(WDoc *d);
void   wv_set_inset(WDoc *d, int end);
void   wv_set_editing(WDoc *d, gboolean on);
void   wv_queue(WDoc *d);
void   wv_sync(WDoc *d);
void   wv_show_caret(WDoc *d);
void   wv_set_flow(WDoc *d, WFlow *f);
gboolean wv_locate(WDoc *d, WFlow *f, int off, int *page, GdkRectangle *r);
void   wv_queue_status(WDoc *d);
void   wv_reveal(WDoc *d, WFlow *f, int a, int b, int page);
void   wv_all(WDoc *d);
void   wv_paint_page(WDoc *d, cairo_t *cr, int page, double px);

gboolean wv_find(WDoc *d, const char *text, gboolean back);
void   wv_find_forget(WDoc *d);
int    wv_find_count(WDoc *d, const char *text, int *cur);
int    wv_replace(WDoc *d, const char *text, const char *with, gboolean all);
void   wv_put(WDoc *d, const WMatch *m, const char *with);
void   wr_put_text(WDoc *d, WFlow *f, int off, const char *text, int n, int src, int after);

int    wpr_begin(OdDoc *od, OdPrintJob *job, GError **error);
void   wpr_size(OdDoc *od, OdPrintJob *job, int page, double *w, double *h);
void   wpr_page(OdDoc *od, OdPrintJob *job, int page, cairo_t *cr);
void   wpr_end(OdDoc *od, OdPrintJob *job);
void   wpr_links(WFlow *f, cairo_t *cr, int line, int l, double x, double y, double h);
const char *wpr_draft_ext(OdDoc *od);
gboolean wpr_draft(OdDoc *od, const char *path, GError **error);

GArray *wq_words(WFlow *f, int line);
gboolean wq_typing(WFlow *f, int a, int z);
void   wq_menu(WDoc *d, GtkWidget *popover);

int    wv_cur_page(WDoc *d);
void   wv_goto_page(WDoc *d, int page);
gboolean wv_key(WDoc *d, GdkEventKey *e);
void   wv_review_menu(WDoc *d, GtkWidget *relative_to);
void   wv_card(WDoc *d, gboolean click);
void   wv_table_menu(WDoc *d, GtkWidget *relative_to, GdkRectangle *at);
gboolean wv_click(WDoc *d, double cx, double cy, int n, gboolean shift);
gboolean wv_drag(WDoc *d, double cx, double cy);
void   wv_drop(WDoc *d);

void   wv_ai_forget(WDoc *d);
void   wv_ai_add(WDoc *d, WFlow *f, int a, int z);
void   wv_ai_show(WDoc *d);
void   wv_ai_clear(WDoc *d);
void   wv_hold(WDoc *d, gboolean on);

void wu_init(WDoc *d);
void wu_free(WDoc *d);
void wu_attach(WDoc *d, GtkTextBuffer *b);
void wu_begin(WDoc *d);
void wu_end(WDoc *d);
void wu_geom(WDoc *d, WObj *o, const WGeom *g);
void wu_table(WDoc *d, WTable *t, WTable *before);
void wu_undo(WDoc *d);
void wu_redo(WDoc *d);
gboolean wu_can_undo(WDoc *d);
gboolean wu_can_redo(WDoc *d);
int  wu_depth(WDoc *d);
gboolean we_can(WDoc *d);
gboolean we_key(WDoc *d, GdkEventKey *e);
void we_type(WDoc *d, const char *text);
void we_copy(WDoc *d, gboolean cut);
void we_paste(WDoc *d);
void we_set_run(WDoc *d, WKind k, GtkTextTag *tag_or_null);
void we_set_style(WDoc *d, const char *style_id);
void we_set_align(WDoc *d, int jc);
void we_toggle_list(WDoc *d, gboolean bullets);
void we_indent(WDoc *d, int dir);
void we_clear_format(WDoc *d);
void we_insert_link(WDoc *d);
void we_apply_link(WDoc *d, const char *url);
int  we_link_at(WDoc *d, GtkTextBuffer *b, int a, int z, const char *url, gboolean plain);
void we_insert_image(WDoc *d);
void we_insert_image_file(WDoc *d, const char *path);
void we_insert_table(WDoc *d, int rows, int cols);
void we_insert_note(WDoc *d, gboolean end);
void we_move_obj(WDoc *d, WObj *o, WFlow *to, int off);
void we_delete_obj(WDoc *d, WObj *o);
void we_page_break(WDoc *d);
void we_props_at_cursor(WDoc *d, WProps *rp, const char **pstyle, WProps *pp);
void we_spacing(WDoc *d, int before, int after, int line);
void we_first_line(WDoc *d, int twips);
enum { WCASE_LOWER, WCASE_UPPER, WCASE_TITLE };
void we_change_case(WDoc *d, int mode);
GtkTextBuffer *we_buffer(WDoc *d);

void  we_para_props(WDoc *d, GtkTextIter *it, WProps *pp);
void  we_drop_kind(WDoc *d, GtkTextBuffer *b, WKind k, GtkTextIter *s, GtkTextIter *e);
void  we_run_at(WDoc *d, GtkTextBuffer *b, int a, int z, WKind k, GtkTextTag *tag);
void  we_align_at(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, GtkTextIter *le, int jc);
void  we_spacing_at(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, GtkTextIter *le, int before, int after, int line);
void  we_first_line_at(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, GtkTextIter *le, int twips);
int   we_case_at(WDoc *d, GtkTextBuffer *b, int a, int z, int mode);
void  wu_body_sect(WDoc *d, const char *xml);
guint wu_stamp(WDoc *d);
void  wu_seal(WDoc *d);
gboolean wu_live(WDoc *d, WFlow *f);

void   wr_free(WDoc *d);
gboolean wr_on(WDoc *d);
void   wr_set(WDoc *d, gboolean on);
char  *wr_author(void);
char  *wr_initials(const char *name);
char  *wr_stamp(WDoc *d, const char *el);
gboolean wr_mine(WDoc *d, const WTag *t);
void   wr_inserted(WDoc *d, GtkTextBuffer *b, int off, int n);
void   wr_format(WDoc *d, GtkTextBuffer *b, GtkTextTag *tag, const GtkTextIter *s, const GtkTextIter *e, gboolean apply);
void   wr_commit(WDoc *d);
void   wr_erase(WDoc *d, GtkTextBuffer *b, GtkTextIter *s, GtkTextIter *e);
void   wtab_uninsert_col(WDoc *d, WTable *t, int c);
void   wr_rows_inserted(WDoc *d, WTable *t, int r0, int r1);
void   wr_swap_marks(WDoc *d, GtkTextBuffer *b, int old, int own);
gboolean wr_erase_rows(WDoc *d, WTable *t, int r0, int r1);
void   wr_number(GString *xml, const char *was, int *top);
char  *wr_cut_extra(GString *s, const char *name);
gboolean wr_ghost(WObj *o);
int    wr_top_id(const char *xml, int max);
gboolean wr_dead(GtkTextIter *it);
gboolean wr_fwd_dead(GtkTextIter *it);
gboolean wr_back_dead(GtkTextIter *it);
void   wr_para(const GtkTextIter *at, GtkTextIter *s, GtkTextIter *e);
gboolean wr_live_in(GtkTextBuffer *b, int a, int z, int x, int y);
GSList *wr_look(const GtkTextIter *mark);
void   wr_set_look(GtkTextBuffer *b, int mark, GSList *look);

const char *wr_who(const char *tag);
const char *wr_color(WDoc *d, const char *tag);
typedef enum { WR_ACCEPT, WR_REJECT } WRevAct;
enum { WR_VIEW_ALL, WR_VIEW_FINAL, WR_VIEW_ORIGINAL };
gboolean wr_any(WDoc *d);
void   wr_show(WDoc *d, int view);
int    wr_count(WDoc *d);
GSList *wr_own_look(WDoc *d, GSList *look, GtkTextIter *nl);
gboolean wr_at_para(WDoc *d);
const char *wr_color_at(WDoc *d);
void   wu_stash(WDoc *d, gboolean on);
char  *wr_at(WDoc *d, char **when);
void   wr_resolve(WDoc *d, WRevAct act, gboolean all);
gboolean wr_next(WDoc *d, int dir);
char  *wr_text(WDoc *d, GtkTextBuffer *b, const GtkTextIter *s, const GtkTextIter *e);
char  *wd_date(const char *iso);
void   wr_strip(WDoc *d, GtkTextBuffer *b, int a, int *z);

typedef struct {
  int id;
  char *author, *initials, *date, *text;
  char *para, *parent_para;
  char *xml;
  gboolean done, in_file;
  WObj *obj[3];
} WComment;
typedef void (*WCommentFn)(WDoc *d, WComment *c, WFlow *f, int a, int z, gpointer data);
void wc_free(WDoc *d);
void wc_read(WDoc *d, GBytes *comments, GBytes *extended, const char *root);
void wc_mark(WObj *o, xmlNodePtr n);
void wc_placed(WDoc *d, WObj *o);
void wc_copied(WDoc *d, WObj *o);
gboolean wc_orphan(WDoc *d, WObj *o);
void wc_each(WDoc *d, WCommentFn fn, gpointer data);
gboolean wc_any(WDoc *d);
gboolean wc_can_add(WDoc *d);
void wc_add(WDoc *d);
void wc_add_at(WDoc *d, WFlow *f, int a, int z, const char *text);
void wc_fill(WDoc *d, GtkWidget *pop, WComment *c);
gboolean wc_write(WDoc *d, GString **comments, GString **extended);
void wc_saved(WDoc *d);

extern const struct OdAiOps wai_ops;

typedef struct { const char *name; int w, h, code; } WPaper;
extern const WPaper wps_papers[];
#define WPS_NPAPERS 5
typedef struct { const char *name; int top, right, bottom, left; } WMargins;
extern const WMargins wps_margins[];
#define WPS_NMARGINS 4
typedef struct { int w, h, top, right, bottom, left, cols; gboolean land; } WPageSet;
enum { WPS_SIZE = 1, WPS_ORIENT = 2, WPS_MARGINS = 4, WPS_COLS = 8 };
int   wps_count(WDoc *d);
int   wps_current(WDoc *d);
int   wps_first_line(WDoc *d, int sect, int *last);
void  wps_get(WDoc *d, int sect, WPageSet *p);
gboolean wps_apply(WDoc *d, int sect, unsigned what, const WPageSet *p);
int   wps_paper(const WPageSet *p);
int   wps_preset(const WPageSet *p);
gboolean wps_margins_fit(const WPageSet *p);
void  wps_numbers(WDoc *d, int sect, int *where, int *jc);
gboolean wps_set_numbers(WDoc *d, int sect, int where, int jc);
char *wps_describe(const WPageSet *p);
char *wx_set_attr(const char *xml, const char *el, const char *attr, const char *val);
GtkWidget *wps_page_button(WDoc *d);
GtkWidget *wps_spacing_button(WDoc *d);
GtkWidget *wps_text_button(WDoc *d);

GtkWidget *web_new(WDoc *d);
void web_sync(WDoc *d);
gboolean web_key(WDoc *d, GdkEventKey *e);

const char *wu_attr(const char *xml, const char *el, const char *attr, char *buf, int n);
const char *wcolor_highlight(const char *name);
char *wx_dump(xmlNodePtr n);
char *wm_omml_tex(const char *xml, gboolean *display);

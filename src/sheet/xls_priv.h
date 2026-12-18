#pragma once
#include "model.h"
#include <string.h>

enum {
  R_FORMULA = 0x0006, R_EOF = 0x000A, R_PROTECT = 0x0012, R_PASSWORD = 0x0013, R_HEADER = 0x0014, R_FOOTER = 0x0015,
  R_EXTERNSHEET = 0x0017, R_NAME = 0x0018, R_VBREAKS = 0x001A, R_HBREAKS = 0x001B, R_NOTE = 0x001C, R_SELECTION = 0x001D,
  R_DATEMODE = 0x0022, R_EXTERNNAME = 0x0023, R_LEFTMARGIN = 0x0026, R_RIGHTMARGIN, R_TOPMARGIN, R_BOTTOMMARGIN,
  R_CALCCOUNT = 0x000C, R_CALCMODE = 0x000D, R_REFMODE = 0x000F, R_DELTA = 0x0010, R_ITERATION = 0x0011, R_SAVERECALC = 0x005F, R_GRIDSET = 0x0082,
  R_PRINTHEADERS = 0x002A, R_PRINTGRID = 0x002B, R_FILEPASS = 0x002F, R_FONT = 0x0031, R_CONTINUE = 0x003C,
  R_WINDOW1 = 0x003D, R_PANE = 0x0041, R_CODEPAGE = 0x0042, R_DEFCOLWIDTH = 0x0055, R_OBJ = 0x005D,
  R_OBJPROTECT = 0x0063, R_COLINFO = 0x007D, R_GUTS = 0x0080, R_WSBOOL = 0x0081, R_HCENTER = 0x0083, R_VCENTER = 0x0084,
  R_BOUNDSHEET = 0x0085, R_PALETTE = 0x0092, R_STANDARDWIDTH = 0x0099, R_FILTERMODE = 0x009B, R_AUTOFILTERINFO = 0x009D,
  R_AUTOFILTER = 0x009E, R_SCL = 0x00A0, R_SETUP = 0x00A1, R_SCENARIOS = 0x00AE, R_SXVIEW = 0x00B0, R_MULRK = 0x00BD,
  R_MULBLANK = 0x00BE, R_RSTRING = 0x00D6, R_SCENPROTECT = 0x00DD, R_XF = 0x00E0, R_MERGEDCELLS = 0x00E5,
  R_MSODRAWINGGROUP = 0x00EB, R_MSODRAWING = 0x00EC, R_SST = 0x00FC, R_LABELSST = 0x00FD, R_EXTSST = 0x00FF,
  R_SUPBOOK = 0x01AE, R_CONDFMT = 0x01B0, R_CF = 0x01B1, R_DVAL = 0x01B2, R_TXO = 0x01B6, R_HLINK = 0x01B8, R_DV = 0x01BE,
  R_DIMENSIONS = 0x0200, R_BLANK = 0x0201, R_NUMBER = 0x0203, R_LABEL = 0x0204, R_BOOLERR = 0x0205, R_STRING = 0x0207,
  R_ROW = 0x0208, R_INDEX = 0x020B, R_ARRAY = 0x0221, R_DEFAULTROWHEIGHT = 0x0225, R_WINDOW2 = 0x023E, R_RK = 0x027E,
  R_STYLE = 0x0293, R_FORMAT = 0x041E, R_SHRFMLA = 0x04BC, R_QUERYTABLE = 0x01AD, R_HLINKTOOLTIP = 0x0800, R_BOF = 0x0809,
  R_SHEETEXT = 0x0862, R_AUTOFILTER12 = 0x087E, R_CF12 = 0x087A,
};

#define XLS_REC 8224
#define XLS_ROWS 65536
#define XLS_COLS 256

static inline guint16 u16(const guint8 *p) { return p[0] | (p[1] << 8); }
static inline guint32 u32(const guint8 *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((guint32)p[3] << 24); }
static inline double f64(const guint8 *p) {
  guint64 v = 0;
  for (int i = 7; i >= 0; i--) v = (v << 8) | p[i];
  double d;
  memcpy(&d, &v, 8);
  return d;
}

typedef struct {
  const char *name;
  float size;
  guint8 bold, italic, underline, strike;
  gint8 script;
  guint16 icv;
} XFont;

typedef struct {
  guint16 ifnt, ifmt;
  guint8 halign, valign, wrap, indent, rot;
  guint8 border[4];
  guint16 bicv[4];
  guint8 fls;
  guint16 fore, back;
  gboolean mapped;
  guint32 style;
} XXf;

typedef struct {
  guint32 pos;
  guint8 hidden, type;
  char *name;
  int sheet;
} XSheet;

typedef struct { guint16 supbook, first, last; } XTi;
enum { SUP_INTERNAL, SUP_ADDIN, SUP_OTHER };
typedef struct { int kind; GPtrArray *names;  } XSup;
typedef struct { char *name; int sheet;  guint16 flags; const guint8 *f; guint cce, avail; } XName;

enum {
  XLS_L_MACROS = 1 << 0, XLS_L_PIVOT = 1 << 1, XLS_L_CHARTS = 1 << 2, XLS_L_CHARTSHEETS = 1 << 3, XLS_L_CONTROLS = 1 << 4,
  XLS_L_OLE = 1 << 5, XLS_L_SHAPES = 1 << 6, XLS_L_FORMULAS = 1 << 7, XLS_L_CF12 = 1 << 8, XLS_L_EXTERN = 1 << 9,
  XLS_L_SCENARIOS = 1 << 10, XLS_L_QUERIES = 1 << 11, XLS_L_FILTER = 1 << 12, XLS_L_VIEWS = 1 << 13, XLS_L_SIGNATURE = 1 << 14,
  XLS_L_TABLES = 1 << 15, XLS_L_SIZE = 1 << 16, XLS_L_FORMATS = 1 << 17, XLS_L_IMAGES = 1 << 18, XLS_L_VALIDS = 1 << 19,
};

typedef struct { GByteArray *setup, *protect, *zoom; guint16 wsbool; gboolean has_wsbool; } XlsKeep;
typedef struct {
  guint loss;
  GHashTable *sheets;
  GBytes *summary, *doc_summary;
  GByteArray *protect;
  const char *sys_fmt[50];
} XlsData;

typedef struct {
  ShBook *book;
  const guint8 *buf;
  gsize size;
  gboolean biff8;
  int codepage;
  guint32 palette[64];
  GArray *fonts, *xfs, *bsheets, *xti, *sups, *names;
  GHashTable *formats;
  GPtrArray *sst;
  GByteArray *dgg;
  GPtrArray *blips;
  XlsData *keep;
  int depth;
} Ld;

typedef struct { const guint8 *d; guint len; } XRec;
typedef struct { XRec head; guint first, n; } XTxo;
typedef struct {
  GByteArray *escher;
  GArray *objs;
  GArray *txos;
  GArray *conts;
  GArray *notes;
} XDraw;

const char *xls_error_text(guint8 code);
int         xls_error_code(const char *text);
void        xls_units(GString *out, const guint16 *u, gsize n);
char       *xls_chars(Ld *ld, const guint8 *p, guint n, gboolean high);
char       *xls_rec_string(Ld *ld, const guint8 *p, guint avail, gboolean len16, guint *used);
guint32     xls_icv(Ld *ld, guint icv);
guint8      xls_border_in(guint dg);

char *xls_decode(Ld *ld, const guint8 *p, guint cce, guint avail, int br, int bc, gboolean rel);

void xls_names_in(Ld *ld);
void xls_hlink_in(Ld *ld, ShSheet *sh, const guint8 *d, guint len);
void xls_hltip_in(Ld *ld, ShSheet *sh, const guint8 *d, guint len);
typedef struct { GArray *ranges; int left, priority; } XCond;
void xls_condfmt_in(Ld *ld, XCond *c, const guint8 *d, guint len);
void xls_cf_in(Ld *ld, ShSheet *sh, XCond *c, const guint8 *d, guint len);
void xls_dv_in(Ld *ld, ShSheet *sh, const guint8 *d, guint len);
void xls_autofilter_in(Ld *ld, ShSheet *sh, const guint8 *d, guint len);

void xls_dgg_in(Ld *ld);
void xls_draw_in(Ld *ld, ShSheet *sh, XDraw *dr);

typedef GByteArray Buf;
typedef struct { guint32 pal[56]; gboolean claimed[56]; } Pal;

#define XLS_HELPER "_cfdv_"

typedef struct { char *name; int sheet; guint16 flags; int builtin; char *formula; GByteArray *rgce; guint cce; } WName;
typedef struct { GBytes *bytes; int type; int refs; guint8 uid[16]; } WBlip;

typedef struct {
  ShBook *book;
  Pal pal;
  GHashTable *font_ix;
  GPtrArray *font_recs;
  GHashTable *fmt_ix;
  GPtrArray *fmt_codes;
  guint16 *style_xf;
  GPtrArray *xf_recs;
  GHashTable *sst_ix;
  GPtrArray *sst;
  GArray *sst_style;
  guint32 sst_total;
  GPtrArray *names;
  GArray *xti;
  GPtrArray *addins;
  GPtrArray *blips;
  GHashTable *blip_ix;
  GArray *drawings;
  guint loss;
} Wr;
typedef struct { guint shapes, last; } WDg;

void  w8(Buf *b, guint8 v);
void  w16(Buf *b, guint16 v);
void  w32(Buf *b, guint32 v);
void  wf64(Buf *b, double d);
void  set16(Buf *b, guint off, guint16 v);
void  set32(Buf *b, guint off, guint32 v);
guint rec_begin(Buf *b, guint16 type);
void  rec_end(Buf *b, guint start);
guint16 *xls_to_units(const char *s, guint max, guint *n);
void  wstr(Buf *b, const char *s, gboolean len16, guint max);
guint16 xls_pal(Wr *w, guint32 rgb);
guint16 xls_font(Wr *w, const ShStyle *st, const ShRun *run);
guint8  xls_border_out(guint8 b);

enum { XF_CELL, XF_ARRAY, XF_NAME, XF_REL , XF_LIST  };
Buf  *xls_encode(Wr *w, int sheet, const char *f, int mode, int br, int bc, guint *cce);
guint xls_xti(Wr *w, int supbook, int first, int last);

void  xls_names_out(Wr *w);
void  xls_links_out(Wr *w, Buf *globals);
void  xls_filter_out(Wr *w, Buf *b, ShSheet *sh);
void  xls_conds_out(Wr *w, Buf *b, ShSheet *sh, int index);
void  xls_hlinks_out(Buf *b, ShSheet *sh);
void  xls_valids_out(Wr *w, Buf *b, ShSheet *sh, int index);

void  xls_draw_out(Wr *w, Buf *b, ShSheet *sh, int index);
void  xls_dgg_out(Wr *w, Buf *globals);
void  xls_blip_free(gpointer p);

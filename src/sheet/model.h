#pragma once
#include "i18n.h"
#include <glib.h>
#include "extras.h"

#define SH_MAX_ROWS 1048576
#define SH_MAX_COLS 16384

#define SH_DEF_ROW_H 20.0f
#define SH_DEF_COL_W 64.0f
#define SH_DEF_FONT "Calibri"
#define SH_DEF_SIZE 11.0f

typedef enum { SH_EMPTY, SH_NUM, SH_STR, SH_BOOL, SH_ERR } ShType;

enum {
  SH_CELL_FORMULA = 1 << 0,
  SH_CELL_ARRAY   = 1 << 1,
  SH_CELL_SPILL   = 1 << 2,
  SH_CELL_QUOTED  = 1 << 4,
  SH_CELL_BARE    = 1 << 5,
  SH_CELL_DYN     = 1 << 3,
};

typedef struct {
  guint16 col;
  guint8 type;
  guint8 flags;
  guint32 style;
  union {
    double num;
    const char *str;
  } v;
} ShCell;

typedef struct {
  ShCell *cells;
  guint32 n, cap;
  float height;
  guint8 hidden;
  guint8 custom;
  guint8 filtered;
  guint8 outline;
  guint32 style;
  float auto_h;
  guint16 csv_short;
} ShRow;

typedef struct {
  float width;
  guint8 hidden;
  guint8 outline;
  guint32 style;
} ShCol;

#define SH_RGB(rgb) (0xFF000000u | ((guint32)(rgb) & 0xFFFFFFu))

enum { SH_HA_GENERAL, SH_HA_LEFT, SH_HA_CENTER, SH_HA_RIGHT, SH_HA_FILL, SH_HA_JUSTIFY, SH_HA_CENTER_SEL };
enum { SH_VA_BOTTOM, SH_VA_CENTER, SH_VA_TOP };
enum { SH_B_NONE, SH_B_THIN, SH_B_MEDIUM, SH_B_THICK, SH_B_DASHED, SH_B_DOTTED, SH_B_DOUBLE, SH_B_HAIR };
enum { SH_SIDE_L, SH_SIDE_T, SH_SIDE_R, SH_SIDE_B };

typedef struct {
  const char *font;
  float size;
  guint32 color;
  guint32 fill;
  guint8 bold, italic, underline, strike;
  guint8 halign, valign, wrap, indent;
  guint8 border[4];
  guint32 bcolor[4];
  const char *numfmt;
  short rotation;
  int x_numfmt;
  int x_font, x_fill, x_border;
  int x_xf;
} ShStyle;

typedef struct {
  guint32 start, len;
  guint8 plain;
  guint8 bold, italic, underline, strike;
  gint8 script;
  float size;
  guint32 color;
  const char *font;
} ShRun;
typedef struct { guint n; ShRun *runs; } ShRich;

typedef enum { SH_FMT_XLSX, SH_FMT_XLS, SH_FMT_ODS, SH_FMT_CSV } ShFormat;

typedef struct { struct ShSheet *sheet; gboolean rows; int at, n; } ShShift;

typedef struct {
  float scale;
  gboolean fit;
  int fit_w, fit_h;
  gboolean grid, hcenter, vcenter;
  GArray *breaks[2];
  int size;
  int orient;
  gboolean has_margins;
  double margin[6];
  gboolean changed;
  gboolean titles_changed;
} ShPaper;
enum { SH_ORIENT_NONE, SH_ORIENT_PORTRAIT, SH_ORIENT_LANDSCAPE };
enum { SH_M_LEFT, SH_M_RIGHT, SH_M_TOP, SH_M_BOTTOM, SH_M_HEADER, SH_M_FOOTER };
enum { SH_PAPER_LETTER = 1, SH_PAPER_TABLOID = 3, SH_PAPER_LEGAL = 5, SH_PAPER_EXECUTIVE = 7, SH_PAPER_A3 = 8, SH_PAPER_A4 = 9,
       SH_PAPER_A5 = 11, SH_PAPER_B5 = 13 };

typedef struct ShSheet {
  char *name;
  char *file_name;
  GArray *rows;
  GArray *cols;
  GArray *merges;
  GHashTable *formulas;
  GHashTable *arrays;
  ShExtras *x;
  float def_row_h, def_col_w;
  int freeze_rows, freeze_cols;
  ShPaper paper;
  ShCol tail;
  int tail_max;
  gboolean show_grid;
  gboolean hidden;
  guint32 tab_color;
  gboolean tab_changed;
  int sel_r, sel_c;
  char *part;
  gboolean loaded;
  gboolean dirty;
  gboolean structural;
} ShSheet;

typedef struct { char *name; GBytes *cache; struct ShBook *book; gboolean tried, live; } ShExt;

struct ShBook {
  ShFormat format;
  char *path;
  GPtrArray *exts;
  GPtrArray *sheets;
  GArray *styles;
  GHashTable *style_ix;
  int n_file_styles;
  GStringChunk *pool;
  GHashTable *rich;
  GHashTable *rich_ix;
  GHashTable *vals;
  GPtrArray *names;
  GArray *ops;
  gboolean names_changed;
  gboolean date1904;
  const char *def_font;
  float def_size;
  int active;
  char csv_delim;
  char csv_decimal;
  int csv_encoding;
  gboolean csv_crlf, csv_no_eol;
  gboolean csv_quote, csv_quote_empty;
  int csv_cols, csv_rows;
  gboolean (*load_sheet)(ShBook *book, ShSheet *sheet, GError **error);
  gpointer fmt_data;
  void (*fmt_free)(gpointer fmt_data);
};

enum { SH_ENC_UTF8, SH_ENC_UTF8_BOM, SH_ENC_UTF16LE, SH_ENC_UTF16BE, SH_ENC_CP1251 };

ShBook  *sh_book_new(ShFormat format);
void     sh_book_free(ShBook *book);
ShSheet *sh_book_add_sheet(ShBook *book, const char *name);
void     sh_sheet_free(ShSheet *sheet);
ShSheet *sh_book_sheet(ShBook *book, int index);
int      sh_book_sheet_index(ShBook *book, const char *name);
gboolean sh_book_ensure_loaded(ShBook *book, ShSheet *sheet, GError **error);
const char *sh_intern(ShBook *book, const char *s);
const char *sh_intern_len(ShBook *book, const char *s, gssize len);
const char *sh_intern_rich(ShBook *book, const char *text, const ShRun *runs, guint n);
const ShRich *sh_rich(ShBook *book, const char *str);

typedef struct { int vm; ShMedia *image; } ShRichValue;
const char *sh_intern_value(ShBook *book, const char *text, int vm, ShMedia *image);
const ShRichValue *sh_rich_value(ShBook *book, const char *str);

void     sh_ext_add(ShBook *book, const char *target, GBytes *cache);
void     sh_exts_free(GPtrArray *exts);
ShSheet *sh_ext_sheet(ShBook *book, const char *name, ShBook **from);
gboolean sh_ext_linked(ShBook *book, const char *name);
char    *sh_ext_spell(ShBook *book, const char *formula, gboolean names);

void     sh_style_init(ShStyle *st);
const ShStyle *sh_book_get_style(ShBook *book, guint32 id);
guint32  sh_book_style(ShBook *book, const ShStyle *st);
guint32  sh_book_style_append(ShBook *book, const ShStyle *st);

static inline guint64 sh_key(int r, int c) { return ((guint64)r << 16) | (guint64)c; }
ShRow   *sh_row(ShSheet *sh, int r);
ShRow   *sh_row_ensure(ShSheet *sh, int r);
ShCell  *sh_cell(ShSheet *sh, int r, int c);
ShCell  *sh_cell_ensure(ShSheet *sh, int r, int c);
void     sh_cell_remove(ShSheet *sh, int r, int c);
void     sh_set_num(ShSheet *sh, int r, int c, double v, guint32 style);
void     sh_set_str(ShBook *book, ShSheet *sh, int r, int c, const char *s, guint32 style);
void     sh_set_bool(ShSheet *sh, int r, int c, gboolean b, guint32 style);
void     sh_set_err(ShBook *book, ShSheet *sh, int r, int c, const char *err, guint32 style);
const char *sh_formula(ShSheet *sh, int r, int c);
void     sh_set_formula(ShSheet *sh, int r, int c, const char *f);
void     sh_set_array(ShSheet *sh, int r, int c, ShRange ref);
const ShRange *sh_array_ref(ShSheet *sh, int r, int c);
guint32  sh_style_at(ShSheet *sh, int r, int c);
void     sh_sheet_used(ShSheet *sh, int *rows, int *cols);
void     sh_sheet_compact(ShSheet *sh);

float    sh_row_height(ShSheet *sh, int r);
float    sh_col_width(ShSheet *sh, int c);
void     sh_set_col_width(ShSheet *sh, int c, float px);
void     sh_set_row_height(ShSheet *sh, int r, float px, gboolean custom);
ShCol   *sh_col_ensure(ShSheet *sh, int c);
void     sh_paper_break(ShSheet *sh, gboolean row, int at);
gboolean sh_paper_mm(int size, double *w, double *h);
int      sh_paper_size(double w_mm, double h_mm);
const char *sh_paper_name(int size);
void     sh_paper_margins(int preset, double m[6]);
int      sh_paper_margin_preset(const ShPaper *p);
const ShRange *sh_merge_at(ShSheet *sh, int r, int c);

void     sh_col_name(int c, char buf[8]);
char    *sh_ref_name(int r, int c);
int      sh_parse_ref(const char *s, int *r, int *c);
gboolean sh_parse_range(const char *s, ShRange *out);

const char *sh_currency_code(void);
const char *sh_currency_text(void);
const char *sh_date_time_code(void);
const char *sh_builtin_numfmt(int id);
char    *sh_cell_display(ShBook *book, const ShCell *cell, guint32 *color_out);
char    *sh_format_number(const char *code, double v, gboolean date1904, guint32 *color_out);
char    *sh_cell_edit_text(ShBook *book, ShSheet *sh, int r, int c);
gboolean sh_numfmt_is_date(const char *code);
char    *sh_format_general(double v, int decimals, gboolean scientific);
gboolean sh_numfmt_is_text(const char *code);
void     sh_serial_to_ymd(double serial, gboolean date1904, int *y, int *m, int *d, int *hh, int *mm, double *ss);
double   sh_ymd_to_serial(int y, int m, int d, gboolean date1904);
typedef enum { SH_IN_TEXT, SH_IN_NUMBER, SH_IN_PERCENT, SH_IN_DATE, SH_IN_BOOL, SH_IN_CURRENCY } ShInputKind;
ShInputKind sh_parse_input(const char *text, gboolean date1904, double *value);
ShInputKind sh_parse_neutral(const char *text, gboolean date1904, double *value);
const char *sh_bool_text(gboolean on);

ShBook  *sh_xlsx_load(const char *path, GError **error);
gboolean sh_xlsx_theme(ShBook *book, guint32 out[12], const char **major, const char **minor);
gboolean sh_xlsx_save(ShBook *book, const char *path, GError **error);
ShBook  *sh_xls_load(const char *path, GError **error);
gboolean sh_xls_save(ShBook *book, const char *path, GError **error);
gboolean sh_xls_lossy(ShBook *book, const char **what);
gboolean sh_ods_lossy(ShBook *book, const char **what);
gboolean sh_xlsx_lossy(ShBook *book, gboolean macros, const char **what);
gboolean sh_book_has_cell_pictures(ShBook *book);
gboolean sh_book_has_data_tables(ShBook *book);
ShBook  *sh_ods_load(const char *path, GError **error);
gboolean sh_ods_save(ShBook *book, const char *src_path, const char *path, GError **error);
ShBook  *sh_csv_load(const char *path, GError **error);
gboolean sh_csv_save(ShBook *book, ShSheet *sheet, const char *path, char delim, GError **error);

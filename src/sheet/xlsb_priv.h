#pragma once
#include "xlsx-priv.h"
#include "xls_priv.h"

#define XB_ROWS 0x100000
#define XB_COLS 0x4000

typedef struct { const guint8 *p, *e; gboolean bad; } Rd;
guint8  rd_8(Rd *r);
guint16 rd_16(Rd *r);
guint32 rd_32(Rd *r);
double  rd_f(Rd *r);
char   *rd_str(Rd *r);
char   *rd_nstr(Rd *r);
char   *rd_utf16(Rd *r, gsize n);
gboolean rd_range(Rd *r, ShRange *out);
char   *rd_sqref(Rd *r, ShRange *first);
gboolean rd_next(Rd *part, int *type, Rd *rec);

enum { SUP_SELF, SUP_BOOK, SUP_ADD };
typedef struct {
  int kind, ext;
  GPtrArray *sheets, *names;
} XbSup;
typedef struct { guint32 sup; gint32 first, last; } XbXti;
typedef struct { char *name; GPtrArray *cols; } XbTable;
typedef struct { char *name, *rid; int state; } XbSheet;

enum { XB_L_VBA = 1, XB_L_PIVOT = 2, XB_L_FORMULA = 4, XB_L_MACRO = 8, XB_L_OTHER = 16 };

typedef struct {
  OdZip *zip;
  GPtrArray *sheets;
  GPtrArray *sups;
  GArray *xti;
  GPtrArray *names;
  GHashTable *tables;
  GPtrArray *fonts;
  gboolean dyn;
  guint loss;
  gint64 work;
} Xb;

char *xb_formula(Xb *b, const guint8 *p, gsize cce, const guint8 *x, gsize cb, int row, int col, gboolean rel);
char *xb_parsed(Xb *b, Rd *r, int row, int col, gboolean rel);

GBytes *xb_styles(Xb *b, GBytes *part);
void  xb_rich(Xb *b, GString *o, Rd *r);
void  xb_text(GString *o, const char *s, gboolean attr);
void  xb_color(GString *o, const char *tag, Rd *r);
void  xb_attr(GString *o, const char *name, const char *value);

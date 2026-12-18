#pragma once
#define MIME_ODS "application/vnd.oasis.opendocument.spreadsheet"
#include "model.h"
#include "util.h"

#define NS_OFFICE  "urn:oasis:names:tc:opendocument:xmlns:office:1.0"
#define NS_TABLE   "urn:oasis:names:tc:opendocument:xmlns:table:1.0"
#define NS_CALCEXT "urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0"

typedef struct { GPtrArray *names; GHashTable *data; } OdsPkg;
OdsPkg  *ods_pkg_read(GBytes *file);
OdsPkg  *ods_pkg_new(void);
void     ods_pkg_put(OdsPkg *p, const char *name, GBytes *b);
GBytes  *ods_pkg_get(OdsPkg *p, const char *name);
void     ods_pkg_free(OdsPkg *p);
gboolean ods_pkg_write(OdsPkg *p, const char *path, GError **error);

void        ods_esc(GString *o, const char *s);
const char *ods_attr_ns(xmlNodePtr n, const char *name, const char *ns);
const char *ods_attr(xmlNodePtr n, const char *name);
void        ods_num(GString *o, double v);
float       ods_length_px(const char *s);
double      ods_length_signed(const char *s);

typedef gboolean (*OdsAttrHook)(xmlNodePtr n, xmlAttrPtr a, const char *val, char **out, gpointer data);
void        ods_dump(GString *o, xmlNodePtr n, OdsAttrHook hook, gpointer data);
gboolean    ods_external_name(const char *table);

GBytes     *ods_chart_content(ShBook *book, ShSheet *home, GBytes *drawingml, double w, double h);
GBytes     *ods_chart_to_drawingml(OdsPkg *p, const char *dir);

typedef struct {
  int parts;
  char *sheet[2];
  gboolean sabs[2], rabs[2], cabs[2];
  int r[2], c[2];
} OdsRef;
gboolean ods_ref_parse(const char *s, gssize len, OdsRef *out);
void     ods_ref_clear(OdsRef *r);
void     ods_ref_print(GString *o, const OdsRef *r);
ShRange  ods_ref_range(const OdsRef *r);
void     ods_sheet_name(GString *o, const char *name);
void     ods_put_range(GString *o, const char *sheet, ShRange r, gboolean absolute);
char   **ods_addr_split(const char *list);

typedef struct {
  ShBook *book;
  GHashTable *rename;
} OdsShift;
char    *ods_addr_shift(const OdsShift *sx, const char *list, const char *home);
char    *ods_formula_shift(const OdsShift *sx, const char *text, const char *home);
gboolean ods_range_shift(const OdsShift *sx, const ShSheet *sheet, ShRange *r);

char *ods_formula_in(const char *f, gboolean prefixed);
char *ods_formula_out(ShBook *book, ShSheet *home, int row, const char *f);

typedef enum { ODS_V_FLOAT, ODS_V_PERCENT, ODS_V_CURRENCY, ODS_V_DATE, ODS_V_TIME } OdsValueKind;
OdsValueKind ods_numfmt_kind(const char *code);
const char  *ods_numfmt_currency(const char *code);
void         ods_numfmt_out(GString *o, const char *name, const char *code);

typedef struct {
  int r, c;
  int obj;
  char *xml;
} OdsShape;

typedef struct {
  GPtrArray *shapes;
  GArray *cond_elem;
  GPtrArray *valid_names;
  int filter_elem;
} OdsSheetKeep;

typedef struct { char *table; int elem; } OdsNameKeep;

typedef struct {
  GHashTable *resolved;
  GPtrArray *style_names;
  GPtrArray *sheets;
  GPtrArray *names;
} OdsKeep;
gboolean ods_keep_style(const OdsKeep *k, const char *name, guint32 *id, gboolean *maps);

typedef struct {
  GBytes *file;
  GPtrArray *sheets;
  OdsKeep *keep;
} OdsData;

ShBook *ods_load_bytes(GBytes *file, gboolean keep, GError **error);

GBytes *ods_chart_png(ShBook *book, const ShObject *ob, double w, double h);
GBytes *ods_crop_png(const ShObject *ob);

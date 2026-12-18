#pragma once
#include "model.h"
#include "formula.h"
#include "util.h"

typedef struct {
  OdZip *zip;
  int src_fd;
  GPtrArray *sst;
  GArray *dxfs;
  guint32 theme[12];
  char *major_font, *minor_font;
  guint32 indexed[66];
  int n_loaded_pending;
  GArray *sheet_ix;
  GPtrArray *vm;
  gboolean lost_meta;
  int dyn_cm;
} Xlsx;

typedef struct { GHashTable *by_id, *by_type, *external; } Rels;

void  xl_rels_load(OdZip *zip, const char *part, Rels *out);
void  xl_rels_free(Rels *r);
char *xl_rels_path(const char *part);
char *xl_resolve(const char *base_dir, const char *target);
char *xl_workbook_part(OdZip *zip);
OdZip *xl_base_zip(Xlsx *x, GError **error);

guint32 xl_color(Xlsx *x, xmlNodePtr n);
guint32 xl_tint(guint32 rgb, double tint);
int   xl_border_style(const char *s);
gboolean xl_attr_bool(xmlNodePtr n, const char *name, gboolean def);
double xl_attr_num(xmlNodePtr n, const char *name, double def);
void  xl_parse_rpr(ShBook *book, Xlsx *x, xmlNodePtr rpr, ShRun *run);
void  xl_parse_ranges(const char *sqref, GArray *out);
char *xl_ranges_text(const GArray *ranges);
char *xl_range_text(const ShRange *r);

void  xl_load_dxfs(ShBook *book, Xlsx *x, xmlNodePtr dxfs);
gboolean xl_is_extra(const char *element);
void  xl_parse_extra(ShBook *book, Xlsx *x, ShSheet *sh, Rels *rels, xmlNodePtr node);
void  xl_parse_names(ShBook *book, Xlsx *x, xmlNodePtr defined_names);

gboolean xl_moved(ShBook *book);
gboolean xl_shift_sheet(ShBook *book, ShSheet *sh, xmlNodePtr worksheet);
gboolean xl_shift_names(ShBook *book, xmlNodePtr defined_names);
void  xl_shift_parts(ShBook *book, OdZip *zip, GHashTable *replace);

void  xl_escape(GString *o, const char *s, gboolean attr);
void  xl_number(GString *o, double v);

typedef struct {
  OdZip *zip;
  GHashTable *parts;
  GHashTable *rels;
  xmlDocPtr types;
  gboolean types_changed;
} XlPkg;
void     xl_pkg_open(XlPkg *p, OdZip *zip);
void     xl_pkg_close(XlPkg *p);
GBytes  *xl_pkg_get(XlPkg *p, const char *part);
xmlDocPtr xl_xml_parse(GBytes *b);
void     xl_pkg_put(XlPkg *p, const char *part, GBytes *bytes);
void     xl_pkg_type(XlPkg *p, const char *part, const char *type);
void     xl_pkg_default(XlPkg *p, const char *ext, const char *type);
void     xl_pkg_drop(XlPkg *p, const char *part);
char    *xl_pkg_relate(XlPkg *p, const char *from, const char *type, const char *target, gboolean external);
void     xl_pkg_unrelate(XlPkg *p, const char *from, const char *type, const char *target);
char    *xl_pkg_new_part(XlPkg *p, const char *pattern);
gboolean xl_pkg_write(XlPkg *p, const char *dst, GError **error);

#define XL_REL "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"
#define XL_CT  "application/vnd.openxmlformats-officedocument.spreadsheetml."

char *xl_filter_xml(const ShFilter *f);
char *xl_links_xml(XlPkg *p, const char *sheet_part, const ShExtras *x);
void  xl_conds_xml(GString *o, const ShExtras *x, GString *dxfs, int *n_dxfs);
void  xl_valids_xml(GString *o, const ShExtras *x);
void  xl_objects_xml(GString *o, XlPkg *p, const char *sheet_part, ShBook *book, ShSheet *sh);
gboolean xl_patch_objects(XlPkg *p, const char *sheet_part, ShBook *book, ShSheet *sh);
void  xl_notes_xml(GString *o, XlPkg *p, const char *sheet_part, const ShExtras *x);

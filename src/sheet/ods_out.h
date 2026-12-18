#pragma once
#include "ods_priv.h"

typedef struct {
  ShBook *book;
  ShBook *old;
  OdsKeep *keep;
  OdsPkg *pkg;
  OdsShift sx;
  gboolean moved;
  const char *home;
  char *root_tag;
  GHashTable *nodes;
  GHashTable *made;
  GString *autos, *data;
  GString *commons;
  GString *valids;
  GHashTable *media;
  GHashTable *charts;
  char prefix[24];
  gboolean has_default;
  int n_valid;
  int n_style;
  xmlDocPtr sdoc;
  GString *pages_auto, *pages_master;
  int n_page;
} Out;

xmlNodePtr  out_parse(Out *x, const char *xml, xmlDocPtr *doc);
OdsAttrHook out_hook(Out *x);
#define OUT_DUMP(x, o, n) ods_dump((o), (n), out_hook(x), (x))

const char *out_cell_style(Out *x, guint32 id, const char *orig);
void        out_default_style(Out *x);
const char *out_len_style(Out *x, gboolean row, const char *orig, float px, gboolean optimal);
const char *out_table_style(Out *x, const char *orig, gboolean hidden, guint32 tab, const char *master);
const char *out_table_master(Out *x, const char *orig);

void out_text(Out *x, GString *o, const char *text, const ShRich *rich, const char *href);
char *out_href(ShBook *book, const ShLink *l);
void out_value_attrs(Out *x, GString *o, const ShCell *c, gboolean formula);
void out_note(Out *x, GString *o, const ShNote *n);
void out_conds(Out *x, GString *o, ShSheet *sh, GPtrArray *conds);
char *out_cond_value(Out *x, ShSheet *sh, const ShCond *c);
const char *out_valid(Out *x, ShSheet *sh, const ShValid *v, const char *orig_xml);
void out_name(Out *x, GString *o, const ShName *n, const char *base);
void out_filter(Out *x, GString *o, const char *name, const char *sheet, const ShFilter *f);
char *out_object(Out *x, ShSheet *sh, const ShObject *ob, int *r, int *c);
char *out_object_moved(Out *x, ShSheet *sh, const ShObject *ob, const char *xml, gboolean geometry, int *r, int *c);

gboolean out_abs_range(const char *f, char **sheet, ShRange *r);
void out_len(GString *o, double px);

#pragma once
#include "model.h"
#include <libxml/tree.h>

typedef enum { SM_DOC, SM_NODE, SM_ASST, SM_PAR, SM_SIB, SM_PRES } SmType;

typedef struct {
  SmType type;
  char *id;
  char *cxn;
  char *prset, *sppr, *t, *ext;
  int parent, *ch, n_ch;
  int par, sib;
  int owner;
  int depth;
  char *assoc, *name;
} SmPoint;

typedef struct {
  int ref;
  int doc;
  int n;
  SmPoint *p;
  char *ns;
  char *bg, *whole, *exts;
  GPtrArray *more;
  GHashTable *pres;
} SmModel;

SmModel *sm_model_parse(GBytes *data, GHashTable *rels_by_id);
SmModel *sm_model_new(void);
SmModel *sm_model_ref(SmModel *m);
void     sm_model_unref(SmModel *m);
SmModel *sm_model_copy(const SmModel *m);
int      sm_count(const SmModel *m);
char    *sm_text(const SmModel *m, int i);
char    *sm_attr(const SmModel *m, int i, const char *name);
int      sm_find(const SmModel *m, const char *id);

typedef struct { int node, level; char *text; gboolean asst; } SmLine;
GArray  *sm_outline(const SmModel *m);
void     sm_line_clear(gpointer line);
void     sm_set_outline(SmModel *m, const GArray *lines);
void     sm_set_text(SmModel *m, int i, const char *text);
void     sm_set_t(SmModel *m, int i, const char *xml);
void     sm_format(SmModel *m, int i, int from, int to, const char *attr, const char *value);
void     sm_set_align(SmModel *m, int i, const char *algn);
void     sm_clear_look(SmModel *m, int i);

typedef enum { SM_AFTER, SM_BEFORE, SM_ABOVE, SM_BELOW, SM_ASSISTANT } SmWhere;
int      sm_add(SmModel *m, int at, SmWhere where, const char *text);
gboolean sm_delete(SmModel *m, int i, gboolean branch);
gboolean sm_indent(SmModel *m, int i, int by);
gboolean sm_move(SmModel *m, int i, int by);
void     sm_set_pres_attr(SmModel *m, const char *assoc, const char *name, const char *attr, const char *value);
void     sm_set_pres_fill(SmModel *m, const char *assoc, const char *name, const char *fill_xml);
void     sm_fix(SmModel *m);
int      sm_pres(SmModel *m, const char *assoc, const char *name);
void     sm_clear_pres(SmModel *m, gboolean keep_fill);
void     sm_set_prop(SmModel *m, int i, const char *attr, const char *value);

#define SM_NS_DGM "http://schemas.openxmlformats.org/drawingml/2006/diagram"
#define SM_NS_A   "http://schemas.openxmlformats.org/drawingml/2006/main"
#define SM_NS_R   "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define SM_NS_DSP "http://schemas.microsoft.com/office/drawing/2008/diagram"

typedef struct SmDef SmDef;
SmDef   *sm_def_parse(GBytes *layout);
SmDef   *sm_def_ref(SmDef *d);
void     sm_def_unref(SmDef *d);
const char *sm_def_id(const SmDef *d);

typedef struct {
  const char *type;
  char *path;
  double x, y, w, h, rot;
  gboolean flip_h, flip_v;
  double adj[8];
  gboolean hide;
  gboolean blip;
  int pres;
  gboolean arrows[2];
  gboolean filled;
  gboolean cust_t;
  SlText *text;
  double tx[4];
  double tx_rot;
  int *par_node, n_par;
  int tx_pres;
} SmShape;

typedef struct {
  const char *name, *style;
  char *id;
  int assoc;
  int parent, order;
  int idx, cnt;
  int *of, n_of;
  char *vars;
  int old;
} SmPres;

typedef struct {
  SmShape *shapes; int n;
  SmPres *pres; int n_pres;
  gboolean complete;
} SmLayout;

typedef SlText *(*SmTextFn)(const char *t_xml, gpointer data);
SmLayout *sm_layout(SmModel *m, SmDef *def, double w, double h, SlPres *pres, SmTextFn text, gpointer data);
void      sm_layout_free(SmLayout *l);

typedef gboolean (*SmColorFn)(xmlNodePtr parent, SlColor *out, gpointer data);
typedef struct { GBytes *colors, *style; SmColorFn color; gpointer data; } SmLook;
char    *sm_drawing_xml(SmModel *m, SmLayout *l, const SmLook *look);
char    *sm_data_xml(SmModel *m, SmLayout *l, const char *def_id, const char *drawing_rel);
char    *sm_take_rels(char **xml);

typedef struct {
  const char *key;
  const char *label;
  const char *group;
  const char *id, *cat;
  const char *layout;
  char *(*make)(void);
  const char *sample;
} SmBuiltin;
extern const SmBuiltin sm_builtins[];
extern const int sm_n_builtins;
const SmBuiltin *sm_builtin(const char *key_or_id);
char    *sm_builtin_layout(const SmBuiltin *b);
typedef struct { const char *id, *cat, *label; int from, to;  int look; } SmColors;
extern const SmColors sm_colors[];
extern const int sm_n_colors;
char    *sm_colors_xml(const SmColors *c);
#define SM_STYLE_ID "urn:microsoft.com/office/officeart/2005/8/quickstyle/simple1"
char    *sm_style_xml(void);
void     sm_describe(SmModel *m, const SmBuiltin *b, const SmColors *c);

enum { SM_DATA, SM_LAYOUT, SM_STYLE, SM_COLORS, SM_DRAWING, SM_PARTS };

typedef struct {
  int node;
  int pres;
  int assoc;
  int *par; int n_par;
} SmKid;

SlSmart *sl_smart_new(GBytes *bytes[SM_PARTS], char *parts[SM_PARTS], char *nv_xml, GHashTable *data_rels, GPtrArray *ids);
SlSmart *sl_smart_ref(SlSmart *s);
void     sl_smart_unref(SlSmart *s);
SmModel *sl_smart_model(SlPres *p, const SlSlide *slide, const SlShape *sh);
SmDef   *sl_smart_def(SlPres *p, const SlSlide *slide, const SlShape *sh);
const SmKid *sl_smart_kid(SlPres *p, const SlSlide *slide, const SlShape *sh, int child);
const char *sl_smart_pres_name(const SlShape *sh, const SmKid *k, const char **style);
GBytes  *sl_smart_part(const SlShape *sh, int which);
typedef struct { GBytes *layout, *style, *colors; } SmParts;
gboolean sl_smart_apply(SlPres *p, const SlSlide *slide, SlShape *sh, SmModel *m, const SmParts *parts);
SlShape *sl_smart_create(SlPres *p, const SlSlide *slide, const SmBuiltin *b, const SmColors *c, const GArray *lines, double x, double y, double w, double h);
GPtrArray *sl_smart_to_shapes(SlPres *p, const SlSlide *slide, const SlShape *sh);
double   sl_smart_text_size(SlPres *p, const SlSlide *slide, const SlShape *sh, const SmModel *m, int node);

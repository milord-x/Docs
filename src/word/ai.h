#pragma once
#include "word.h"
#include "ai/aidoc.h"

typedef struct {
  WDoc *d;
  GHashTable *starts;
  GPtrArray *boxes;
  GPtrArray *marks;
  gboolean hidden;
} AiCtx;

void    ax_init(AiCtx *x, WDoc *d);
void    ax_clear(AiCtx *x);
void    ax_changed(AiCtx *x);
GArray *ax_starts(AiCtx *x, WFlow *f);
int     ax_count(AiCtx *x, WFlow *f);
int     ax_block_of(AiCtx *x, WFlow *f, int line);
WTable *ax_table(AiCtx *x, WFlow *f, int block);
char   *ax_anchor(AiCtx *x, WFlow *f, int block);
char   *ax_cell_anchor(AiCtx *x, WCell *c);

typedef struct {
  WFlow *f;
  int b0, b1;
  WTable *t;
  WSel s;
  enum { AT_BLOCKS, AT_ROWS, AT_COLS, AT_CELLS } kind;
  gboolean root;
} AiAt;
gboolean ax_parse(AiCtx *x, const char *at, AiAt *out, GError **error);

#define AI_MARK 0x200000
#define AX_START(s, i) g_array_index(s, int, i)
enum { EL_TEXT, EL_OBJ, EL_FIELD };
typedef struct { guint32 c; int off; guint8 kind; } AiEl;
GArray *ax_para(AiCtx *x, WFlow *f, int block);
char   *ax_text(AiCtx *x, GArray *els, int a, int z);
void    ax_append(AiCtx *x, GString *s, GArray *els, int a, int z);

enum { FM_BOLD = 1, FM_ITALIC = 2 };
typedef struct { guint32 c; guint8 fmt; gint16 link; } AiCh;
GArray *ax_chars(AiCtx *x, const char *s, gboolean markup, GPtrArray *links);
void    ax_find(GArray *els, GArray *q, int level, GArray *hits);

typedef struct { WFlow *f; int block; } AiLeaf;
GArray *ax_leaves(AiCtx *x, const AiAt *at);
GArray *ax_all_leaves(AiCtx *x);
void    ax_block_range(AiCtx *x, WFlow *f, int block, int *a, int *z);

int     ax_heading(WDoc *d, const WStyle *s);
typedef enum { LK_NONE, LK_BULLET, LK_NUMBER } AiList;
AiList  ax_list(AiCtx *x, WFlow *f, int block, int *level, const WProps *pp);
WStyle *ax_style(WDoc *d, GtkTextIter *it);
char   *ax_tables(AiCtx *x);
char   *ax_cut(const char *s, int chars);
GPtrArray *ax_paras(AiCtx *x, GArray *leaves);
GArray *ax_quote(AiCtx *x, GPtrArray *paras, const char *quote, gboolean *loose);
gboolean ax_bold_line(AiCtx *x, WFlow *f, int block);

extern const char wai_help[];
JsonArray *wai_preview(OdDoc *doc, JsonArray *ops, GError **error);
gboolean   wai_apply(OdDoc *doc, JsonArray *ops, GError **error);
gboolean   wai_undo(OdDoc *doc);

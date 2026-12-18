#pragma once
#include "model.h"

typedef struct ShUndo ShUndo;
typedef struct ShHistory ShHistory;

ShHistory *sh_history_new(ShBook *book);
void       sh_history_free(ShHistory *h);
ShBook    *sh_history_book(ShHistory *h);
gboolean   sh_history_can_undo(ShHistory *h);
gboolean   sh_history_can_redo(ShHistory *h);
guint64    sh_history_top(ShHistory *h);

void sh_undo_begin(ShHistory *h, ShSheet *sheet, ShRange sel);
void sh_undo_cell(ShHistory *h, ShSheet *sheet, int r, int c);
void sh_undo_col(ShHistory *h, ShSheet *sheet, int c);
void sh_undo_row(ShHistory *h, ShSheet *sheet, int r);
void sh_undo_snapshot(ShHistory *h, ShSheet *sheet);
void sh_undo_extras(ShHistory *h, ShSheet *sheet);
gboolean sh_undo_end(ShHistory *h);
void     sh_undo_cancel(ShHistory *h);
ShSheet *sh_history_undo(ShHistory *h, ShRange *sel);
ShSheet *sh_history_redo(ShHistory *h, ShRange *sel);

void sh_edit_input(ShHistory *h, ShSheet *sh, int r, int c, const char *text);
void sh_edit_neutral(ShHistory *h, ShSheet *sh, int r, int c, const char *text);
void sh_edit_rich(ShHistory *h, ShSheet *sh, int r, int c, const char *text, const ShRun *runs, guint n);
gboolean sh_edit_allowed(ShSheet *sh, ShRange range);
gboolean sh_edit_whole(ShSheet *sh, gboolean rows, int at, int n);
void sh_edit_drop_tables(ShHistory *h, ShSheet *sh, ShRange range);
void sh_edit_object_delete(ShHistory *h, ShSheet *sh, int index);
void sh_edit_freeze(ShHistory *h, ShSheet *sh, int rows, int cols);
void sh_edit_clear(ShHistory *h, ShSheet *sh, ShRange range);

typedef enum {
  SH_SET_BOLD, SH_SET_ITALIC, SH_SET_UNDERLINE, SH_SET_STRIKE,
  SH_SET_SIZE,
  SH_SET_COLOR, SH_SET_FILL,
  SH_SET_HALIGN, SH_SET_WRAP,
  SH_SET_NUMFMT,
  SH_SET_VALIGN,
  SH_SET_ROTATION,
} ShStyleProp;
typedef struct { int ival; double dval; guint32 uval; const char *sval; } ShStyleVal;
void sh_edit_style(ShHistory *h, ShSheet *sh, ShRange range, ShStyleProp prop, ShStyleVal val);

typedef enum { SH_BORDER_ALL, SH_BORDER_INNER, SH_BORDER_HORIZONTAL, SH_BORDER_VERTICAL, SH_BORDER_OUTER,
               SH_BORDER_LEFT, SH_BORDER_TOP, SH_BORDER_RIGHT, SH_BORDER_BOTTOM, SH_BORDER_CLEAR } ShBorderWhere;
void sh_edit_borders(ShHistory *h, ShSheet *sh, ShRange range, ShBorderWhere where, int style, guint32 color);
gboolean sh_edit_merge(ShHistory *h, ShSheet *sh, ShRange range, gboolean merge);
gboolean sh_merge_loses(ShSheet *sh, ShRange range);
void sh_edit_hide(ShHistory *h, ShSheet *sh, gboolean rows, int a, int b, gboolean hidden);
void sh_edit_row_height(ShHistory *h, ShSheet *sh, int a, int b, float px);
void sh_edit_paper(ShHistory *h, ShSheet *sh, const ShPaper *p);
void sh_edit_titles(ShHistory *h, ShSheet *sh, int r1, int r2, int c1, int c2);
void sh_edit_tab_color(ShHistory *h, ShSheet *sh, guint32 color);

void sh_edit_insert(ShHistory *h, ShSheet *sh, gboolean rows, int at, int n);
void sh_edit_delete(ShHistory *h, ShSheet *sh, gboolean rows, int at, int n);
ShSheet *sh_edit_add_sheet(ShHistory *h, const char *name);
void     sh_edit_rename_sheet(ShHistory *h, ShSheet *sh, const char *name);
gboolean sh_sheet_name_ok(ShBook *book, const char *name, const ShSheet *self);
gboolean sh_edit_sort(ShHistory *h, ShSheet *sh, ShRange range, int col, gboolean descending);
ShRange sh_edit_paste_tsv(ShHistory *h, ShSheet *sh, int r, int c, const char *text);

char *sh_range_to_tsv(ShBook *book, ShSheet *sh, ShRange range);
typedef struct ShClip ShClip;
ShClip *sh_clip_new(ShBook *book, ShSheet *sh, ShRange range);
void    sh_clip_free(ShClip *clip);
const char *sh_clip_text(ShClip *clip);
ShRange sh_edit_paste_clip(ShHistory *h, ShSheet *sh, ShRange sel, ShClip *clip);

typedef enum { SH_FILL_AUTO, SH_FILL_SERIES , SH_FILL_COPY } ShFillMode;
void sh_edit_fill(ShHistory *h, ShSheet *sh, ShRange src, ShRange dst, ShFillMode mode);
int  sh_fill_depth(ShSheet *sh, ShRange src);
void sh_edit_touched(ShHistory *h, ShSheet *sh, int r, int c);

ShFilter *sh_filter_at(ShSheet *sh, int r, int c, ShTable **table);
gboolean  sh_filter_active(const ShFilter *f, int col);
void      sh_edit_filter_toggle(ShHistory *h, ShBook *b, ShSheet *sh, ShRange sel);
void      sh_edit_filter_values(ShHistory *h, ShBook *b, ShSheet *sh, ShTable *table, int col, GHashTable *values, gboolean blanks);
void      sh_edit_filter_custom(ShHistory *h, ShBook *b, ShSheet *sh, ShTable *table, int col, ShOp op, const char *val);
GPtrArray *sh_filter_choices(ShBook *book, ShSheet *sh, ShFilter *f, const ShTable *t, int col, gboolean *has_blanks);

void      sh_edit_link(ShHistory *h, ShSheet *sh, int r, int c, const char *target);

ShRange sh_range_clamp_used(ShSheet *sh, ShRange range);

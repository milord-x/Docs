#pragma once
#include "doc.h"
#include "ui.h"
#include "util.h"
#include "model.h"
#include "formula.h"
#include "edit.h"
#include "grid.h"
#include "celledit.h"
#include "ai/aidoc.h"

typedef struct {
  OdDoc *doc;
  ShBook *book;
  ShSheet *sheet;
  int sheet_ix;
  ShHistory *hist;
  ShClip *clip;
  const char *note_seen;
  GtkWidget *root, *overlay, *scroll, *grid, *tabs, *tabs_box;
  GtkWidget *editor;
  GtkWidget *etext;
  GtkWidget *formulabar;
  GtkWidget *card, *card_title, *card_text;
  GPtrArray *tab_buttons;
  GtkWidget *b_add_sheet;
  GtkWidget *b_page;
  GtkWidget *bar, *b_undo, *b_redo, *dd_fmt, *stepper, *t_bold, *t_italic, *t_strike, *c_text, *c_fill,
      *t_left, *t_center, *t_right, *t_wrap, *cellref, *fbar, *t_filter;
  gboolean syncing;
  gboolean was_modified;
  gboolean editing_cell;
  gboolean enter_mode;
  int er, ec;
  int tab_origin_col;
  gboolean pointing;
  int pt_from, pt_to, pt_r, pt_c;
  ShComplete *complete;
  guint complete_id;
  int filter_r, filter_c;
  guint64 ai_top;
  gboolean ai_was_modified, ai_busy;
  struct ShFind *find;
  gboolean saved;
  guint lost_charts;
  guint64 chart_top;
} Sheet;

static inline ShGrid *sh_doc_grid(Sheet *s) { return SH_GRID(s->grid); }
void sh_doc_changed(Sheet *s);
void sh_doc_after(Sheet *s);
void sh_doc_switch(Sheet *s, int sheet_index);
void sh_doc_commit(Sheet *s);
void sh_doc_values(Sheet *s, ShSheet *sheet);
void sh_doc_undo(Sheet *s, gboolean redo);
void sh_doc_sync_tabs(Sheet *s);

extern const OdAiOps sh_ai_ops;

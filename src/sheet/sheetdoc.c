#include "../theme.h"
#include "sheetdoc.h"
#include "crypt/crypt.h"
#include "xlsb.h"
#include "cond.h"
#include "print.h"
#include <cairo-pdf.h>
#include "find.h"
#include "chartui.h"
#include "newchart.h"
#include "sheetsetup.h"
#include <math.h>
#include <string.h>

static void sync_ui(Sheet *s);
static void commit_edit(Sheet *s);
static void cancel_edit(Sheet *s);

static const char *fmt_items[] = {N_("Автоматический"), N_("Число"), N_("Процент"), N_("Валюта"), N_("Дата")};
static const char *fmt_code(int i) {
  switch (i) {
  case 1: return "#,##0.00";
  case 2: return "0.00%";
  case 3: return sh_currency_code();
  case 4: return sh_builtin_numfmt(14);
  default: return NULL;
  }
}

static void load_css(void) {
  static gboolean done;
  if (done) return;
  done = TRUE;
  const char *css =
    ".sh-editor { background: #fff; border: 2px solid #007aff; border-radius: 0; box-shadow: 0 2px 6px rgba(0,0,0,.35); padding: 0; }"
    ".sh-editor scrolledwindow { background: transparent; border: 0; }"
    ".sh-card { background: #101010; border: 1px solid #373737; border-radius: 10px; padding: 9px 12px; }"
    ".sh-card .sh-card-title { color: #fff; font-weight: 700; font-size: 13px; }"
    ".sh-card .sh-card-text { color: #d6d6d6; font-size: 13px; }"
    "button.od-row label.sh-fname { font-weight: 600; }"
    "button.od-row label.sh-fargs { font-size: 12px; color: #d0d0d0; }"
    "button.od-row label.sh-fhelp, label.sh-fhelp { font-size: 12px; color: #8a8a8a; }"
    ".sh-filter { padding: 2px 4px 4px 4px; }"
    "checkbutton.sh-check { padding: 2px 4px; color: #eee; }"
    "checkbutton.sh-check check { background: #1a1a1a; background-image: none; border: 1px solid #555; border-radius: 4px; min-width: 15px; min-height: 15px; color: #000; margin-right: 6px; }"
    "checkbutton.sh-check check:checked { background: #f2f2f2; border-color: #f2f2f2; color: #000; }"
    ".od-formulabar { padding: 3px 12px; }"
    ".od-formulabar .od-cellref { background: #111; border: 1px solid #262626; border-radius: 7px;"
    "  padding: 0 10px; min-height: 28px; min-width: 64px; font-weight: 700; }"
    ".od-formulabar entry, window.od-window .od-formulabar entry { min-height: 28px; border-radius: 7px; }"
    ".sh-fx { color: #8c8c8c; }"
    ".od-tabs { padding: 3px 6px; }"
    ".od-tabs button.od-tab { margin-right: 2px; }"
    ".od-tabs scrolledwindow, .od-tabs viewport { background: transparent; border: 0; }"
    ".sh-tabbar-sep { background: #262626; min-width: 1px; margin: 5px 6px; }";
  od_css_add(css);
}

static gboolean in_editor(Sheet *s) { return s->editing_cell && gtk_widget_get_visible(s->editor); }

static ShGrid *G(Sheet *s) { return sh_doc_grid(s); }

static ShRange cur_range(Sheet *s) { return sh_grid_get_range(G(s)); }

static void mark_modified(Sheet *s) {
  sh_find_stale(s);
  od_doc_set_modified(s->doc, TRUE);
}

static void refresh_note(Sheet *s) {
  char *ext = od_ext(s->doc->path);
  const char *what = NULL;
  if (!strcmp(ext, "ods") && s->book->format == SH_FMT_ODS) sh_ods_lossy(s->book, &what);
  else if (s->book->format == SH_FMT_XLSX) sh_xlsx_lossy(s->book, !strcmp(ext, "xlsm") || !strcmp(ext, "xltm"), &what);
  if (what && what != s->note_seen) s->doc->save_note = what;
  g_free(ext);
}

static gboolean csv_holds(ShBook *b) {
  if (b->sheets->len > 1) return FALSE;
  const ShSheet *sh = b->sheets->pdata[0];
  return !g_hash_table_size(sh->formulas) && !sh->x->objects->len;
}

static guint new_charts(Sheet *s) {
  guint n = 0;
  for (guint i = 0; i < s->book->sheets->len; i++) {
    const GPtrArray *o = ((ShSheet *)s->book->sheets->pdata[i])->x->objects;
    for (guint k = 0; k < o->len; k++) n += ((ShObject *)o->pdata[k])->kind == SH_OBJ_CHART && ((ShObject *)o->pdata[k])->index < 0;
  }
  return n;
}

static void fit_format(Sheet *s) {
  OdDoc *d = s->doc;
  if (d->save_ext) return;
  char *ext = od_ext(d->path);
  gboolean xls = !strcmp(ext, "xls"), csv = !strcmp(ext, "csv") || !strcmp(ext, "tsv");
  ShFormat own = xls ? SH_FMT_XLS : SH_FMT_CSV;
  if ((xls || csv) && (new_charts(s) > s->lost_charts || (!s->saved && s->book->format != own && (xls || !csv_holds(s->book))))) d->save_ext = "xlsx";
  g_free(ext);
}

void sh_doc_changed(Sheet *s) {
  fit_format(s);
  if (!s->ai_busy) sh_grid_ai_mark(G(s), NULL, NULL, 0);
  sh_grid_invalidate(G(s));
  mark_modified(s);
  sync_ui(s);
}

static void follow_path(Sheet *s) {
  if (!g_strcmp0(s->book->path, s->doc->path)) return;
  g_free(s->book->path);
  s->book->path = g_strdup(s->doc->path);
  for (guint i = 0; s->book->exts && i < s->book->exts->len; i++) { ShExt *e = s->book->exts->pdata[i]; if (!e->live && !e->book) e->tried = FALSE; }
}

static void after_change(Sheet *s) {
  follow_path(s);
  sh_recalc(s->book);
  sh_doc_changed(s);
}

static gboolean can_edit(Sheet *s) { return s->doc->editing; }

void sh_doc_after(Sheet *s) {
  follow_path(s);
  sh_recalc(s->book);
  sh_grid_remeasure(G(s));
  sh_doc_changed(s);
}

static void update_status(Sheet *s) {
  if (!s->sheet) return;
  int r, c;
  sh_grid_get_cursor(G(s), &r, &c);
  ShRange rg = cur_range(s);
  const ShRange *m = sh_merge_at(s->sheet, r, c);
  gboolean single = (rg.r1 == rg.r2 && rg.c1 == rg.c2) ||
                    (m && m->r1 == rg.r1 && m->r2 == rg.r2 && m->c1 == rg.c1 && m->c2 == rg.c2);
  char *ref = sh_ref_name(r, c);
  if (single) {
    od_doc_set_status(s->doc, "%s · %s", s->sheet->name, ref);
    g_free(ref);
    return;
  }
  double sum = 0;
  long nums = 0, count = 0;
  int r2 = MIN(rg.r2, (int)s->sheet->rows->len - 1);
  for (int rr = rg.r1; rr <= r2; rr++) {
    ShRow *row = sh_row(s->sheet, rr);
    if (!row) continue;
    for (guint i = 0; i < row->n; i++) {
      ShCell *cell = &row->cells[i];
      if (cell->col < rg.c1) continue;
      if (cell->col > rg.c2) break;
      if (cell->type == SH_EMPTY) continue;
      count++;
      if (cell->type == SH_NUM) { sum += cell->v.num; nums++; }
    }
  }
  if (nums) {
    char *a = sh_format_number("#,##0.##", sum, FALSE, NULL), *b = sh_format_number("#,##0.##", sum / nums, FALSE, NULL);
    od_doc_set_status(s->doc, _("%s · Сумма: %s · Среднее: %s · Количество: %ld"), s->sheet->name, a, b, count);
    g_free(a); g_free(b);
  } else od_doc_set_status(s->doc, _("%s · Количество: %ld"), s->sheet->name, count);
  g_free(ref);
}

static void update_card(Sheet *s) {
  if (!s->sheet) return;
  int r, c;
  sh_grid_get_cursor(G(s), &r, &c);
  const ShNote *n = sh_note_at(s->sheet->x, r, c);
  const ShValid *v = n || !can_edit(s) ? NULL : sh_valid_at(s->sheet->x, r, c);
  if (v && (!v->show_prompt || !((v->prompt && *v->prompt) || (v->prompt_title && *v->prompt_title)))) v = NULL;
  const char *title = n ? n->author : v ? v->prompt_title : NULL, *text = n ? n->text : v ? v->prompt : NULL;
  if ((!n && !v) || s->editing_cell) { gtk_widget_hide(s->card); return; }
  gtk_label_set_text(GTK_LABEL(s->card_title), title ? title : "");
  gtk_widget_set_visible(s->card_title, title && *title);
  gtk_label_set_text(GTK_LABEL(s->card_text), text ? text : "");
  gtk_widget_set_visible(s->card_text, text && *text);
  gtk_widget_show(s->card);
  gtk_widget_queue_resize(s->card);
}

static gboolean has_filter(Sheet *s) {
  if (s->sheet->x->filter) return TRUE;
  int r, c;
  sh_grid_get_cursor(G(s), &r, &c);
  for (guint i = 0; i < s->sheet->x->tables->len; i++) {
    const ShTable *t = s->sheet->x->tables->pdata[i];
    if (t->filter && r >= t->range.r1 && r <= t->range.r2 && c >= t->range.c1 && c <= t->range.c2) return TRUE;
  }
  return FALSE;
}

static gboolean colors_equal(const GdkRGBA *a, guint32 c) {
  return a && c && fabs(a->red - ((c >> 16) & 255) / 255.0) < 0.003 && fabs(a->green - ((c >> 8) & 255) / 255.0) < 0.003 &&
         fabs(a->blue - (c & 255) / 255.0) < 0.003;
}

static void sync_ui(Sheet *s) {
  update_status(s);
  update_card(s);
  if (!s->bar) return;
  s->syncing = TRUE;
  int r, c;
  sh_grid_get_cursor(G(s), &r, &c);
  ShRange rg = cur_range(s);
  char *ref;
  if (rg.r1 == rg.r2 && rg.c1 == rg.c2) ref = sh_ref_name(r, c);
  else {
    char a[8], b[8];
    sh_col_name(rg.c1, a);
    sh_col_name(rg.c2, b);
    ref = g_strdup_printf("%s%d:%s%d", a, rg.r1 + 1, b, rg.r2 + 1);
  }
  gtk_label_set_text(GTK_LABEL(s->cellref), ref);
  g_free(ref);
  if (!s->editing_cell) {
    char *t = sh_cell_edit_text(s->book, s->sheet, r, c);
    gtk_entry_set_text(GTK_ENTRY(s->fbar), t);
    g_free(t);
  }
  const ShStyle *st = sh_book_get_style(s->book, sh_style_at(s->sheet, r, c));
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->t_bold), st->bold);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->t_italic), st->italic);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->t_strike), st->strike);
  int ha = st->halign;
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->t_left), ha == SH_HA_LEFT);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->t_center), ha == SH_HA_CENTER || ha == SH_HA_CENTER_SEL);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->t_right), ha == SH_HA_RIGHT);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->t_wrap), st->wrap);
  od_stepper_set_value(s->stepper, st->size > 0 ? st->size : s->book->def_size);
  GdkRGBA rgba;
  if (st->color) {
    rgba = (GdkRGBA){((st->color >> 16) & 255) / 255.0, ((st->color >> 8) & 255) / 255.0, (st->color & 255) / 255.0, 1};
    od_color_button_set(s->c_text, &rgba);
  } else {
    rgba = (GdkRGBA){0, 0, 0, 1};
    od_color_button_set(s->c_text, &rgba);
  }
  if (st->fill) {
    rgba = (GdkRGBA){((st->fill >> 16) & 255) / 255.0, ((st->fill >> 8) & 255) / 255.0, (st->fill & 255) / 255.0, 1};
    od_color_button_set(s->c_fill, &rgba);
  } else od_color_button_set(s->c_fill, NULL);
  (void)colors_equal;
  const char *code = st->numfmt;
  int fi = -1;
  if (!code) fi = 0;
  else if (sh_numfmt_is_date(code)) fi = 4;
  else if (strstr(code, "₽") || strchr(code, '$') || strstr(code, "€") || strstr(code, "₸")) fi = 3;
  else if (strchr(code, '%')) fi = 2;
  else if (strpbrk(code, "0#")) fi = 1;
  if (fi >= 0) od_dropdown_set_active(s->dd_fmt, fi);
  else od_dropdown_set_text(s->dd_fmt, sh_numfmt_is_text(code) ? _("Текст") : _("Другой"));
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->t_filter), has_filter(s));
  gtk_widget_set_sensitive(s->b_undo, sh_history_can_undo(s->hist));
  gtk_widget_set_sensitive(s->b_redo, sh_history_can_redo(s->hist));
  s->syncing = FALSE;
}

static void editor_font(Sheet *s) {
  sh_ce_set_base(s->etext, s->book, sh_book_get_style(s->book, sh_style_at(s->sheet, s->er, s->ec)), sh_grid_get_zoom(G(s)));
}

static gboolean overlay_position(GtkOverlay *o, GtkWidget *w, GdkRectangle *a, Sheet *s) {
  int ow = gtk_widget_get_allocated_width(GTK_WIDGET(o)), oh = gtk_widget_get_allocated_height(GTK_WIDGET(o));
  GdkRectangle r;
  if (w == s->card) {
    int rr, cc, mw, nw, mh, nh;
    sh_grid_get_cursor(G(s), &rr, &cc);
    if (!sh_grid_cell_rect(G(s), rr, cc, &r)) r = (GdkRectangle){0, 0, 1, 1};
    gtk_widget_get_preferred_width(w, &mw, &nw);
    gtk_widget_get_preferred_height_for_width(w, nw, &mh, &nh);
    a->width = nw; a->height = nh;
    a->x = r.x + r.width + 10;
    if (a->x + nw > ow - 8) a->x = MAX(r.x - nw - 10, 8);
    a->y = CLAMP(r.y, 4, MAX(4, oh - nh - 8));
    return TRUE;
  }
  if (w != s->editor) return FALSE;
  if (!s->editing_cell) { *a = (GdkRectangle){0, 0, 1, 1}; return TRUE; }
  if (!sh_grid_cell_rect(G(s), s->er, s->ec, &r)) r = (GdkRectangle){0, 0, 1, 1};
  gboolean wrap = sh_book_get_style(s->book, sh_style_at(s->sheet, s->er, s->ec))->wrap;
  int room = MAX(r.width, ow - r.x - 18), tw, th;
  sh_ce_measure(s->etext, wrap ? MAX(r.width - 5, 20) : room - 8, &tw, &th);
  a->x = r.x - 2;
  a->y = r.y - 2;
  a->width = wrap ? r.width + 3 : MAX(r.width + 3, MIN(tw + 14, room));
  a->height = MIN(MAX(r.height + 3, th + 6), MAX(oh - a->y - 4, r.height + 3));
  return TRUE;
}

static void reposition_editor(Sheet *s) {
  if (gtk_widget_get_visible(s->editor)) gtk_widget_queue_resize(s->editor);
  if (gtk_widget_get_visible(s->card)) gtk_widget_queue_resize(s->card);
}

static gboolean in_fbar(Sheet *s) { return gtk_widget_has_focus(s->fbar) || !gtk_widget_get_visible(s->editor); }

static char *edit_text(Sheet *s, int *cursor) {
  if (in_fbar(s)) {
    char *t = g_strdup(gtk_entry_get_text(GTK_ENTRY(s->fbar)));
    if (cursor) *cursor = (int)(g_utf8_offset_to_pointer(t, gtk_editable_get_position(GTK_EDITABLE(s->fbar))) - t);
    return t;
  }
  if (cursor) *cursor = sh_ce_cursor(s->etext);
  return sh_ce_text(s->etext);
}

static void edit_splice(Sheet *s, int from, int to, const char *text) {
  if (!in_fbar(s)) { sh_ce_splice(s->etext, from, to, text); return; }
  const char *t = gtk_entry_get_text(GTK_ENTRY(s->fbar));
  int a = (int)g_utf8_strlen(t, from), z = (int)g_utf8_strlen(t, to);
  char *n = g_strdup_printf("%.*s%s%s", from, t, text, t + to);
  gtk_entry_set_text(GTK_ENTRY(s->fbar), n);
  gtk_editable_set_position(GTK_EDITABLE(s->fbar), a + (int)g_utf8_strlen(text, -1));
  g_free(n);
  (void)z;
}

static void update_complete(Sheet *s) {
  if (!s->editing_cell) return;
  int cur;
  char *t = edit_text(s, &cur);
  GdkRectangle at;
  if (in_fbar(s)) {
    at = (GdkRectangle){24, 0, 1, gtk_widget_get_allocated_height(s->fbar)};
    sh_complete_update(s->complete, s->fbar, &at, t, cur);
  } else {
    if (!sh_grid_cell_rect(G(s), s->er, s->ec, &at)) at = (GdkRectangle){0, 0, 1, 1};
    int tw, th;
    sh_ce_measure(s->etext, 0, &tw, &th);
    at.height = MAX(at.height, th + 4);
    at.width = MIN(at.width, 120);
    sh_complete_update(s->complete, s->grid, &at, t, cur);
  }
  g_free(t);
}

static gboolean complete_idle(gpointer data) {
  Sheet *s = data;
  s->complete_id = 0;
  update_complete(s);
  return G_SOURCE_REMOVE;
}

static void queue_complete(Sheet *s) { if (!s->complete_id) s->complete_id = g_idle_add(complete_idle, s); }

static void on_complete(int from, int to, const char *text, gpointer data) { edit_splice(data, from, to, text); }

static void start_edit(Sheet *s, gboolean enter_mode) {
  int r, c;
  sh_grid_get_cursor(G(s), &r, &c);
  const ShRange *m = sh_merge_at(s->sheet, r, c);
  s->er = m ? m->r1 : r;
  s->ec = m ? m->c1 : c;
  s->editing_cell = TRUE;
  s->was_modified = s->doc->modified;
  s->enter_mode = enter_mode;
  s->pt_to = -1;
  gtk_widget_hide(s->card);
}

static void begin_edit(Sheet *s, const char *initial, gboolean enter_mode, gboolean in_cell) {
  if (!can_edit(s)) return;
  start_edit(s, enter_mode);
  char *text = initial ? g_strdup(initial) : sh_cell_edit_text(s->book, s->sheet, s->er, s->ec);
  const ShCell *cell = sh_cell(s->sheet, s->er, s->ec);
  const ShRich *rich = !initial && cell && cell->type == SH_STR && !(cell->flags & SH_CELL_FORMULA) ? sh_rich(s->book, cell->v.str) : NULL;
  if (rich) { g_free(text); text = g_strdup(cell->v.str); }
  s->syncing = TRUE;
  gtk_entry_set_text(GTK_ENTRY(s->fbar), text);
  editor_font(s);
  sh_ce_load(s->etext, text, rich);
  s->syncing = FALSE;
  if (in_cell) {
    sh_grid_set_editing_cell(G(s), s->er, s->ec);
    gtk_widget_show(s->editor);
    gtk_widget_grab_focus(s->etext);
    queue_complete(s);
  }
  if (initial) mark_modified(s);
  g_free(text);
}

static void end_edit_ui(Sheet *s) {
  s->editing_cell = FALSE;
  s->pointing = FALSE;
  if (s->complete_id) { g_source_remove(s->complete_id); s->complete_id = 0; }
  sh_complete_hide(s->complete);
  gtk_widget_hide(s->editor);
  sh_grid_set_editing_cell(G(s), -1, -1);
  gtk_widget_grab_focus(s->grid);
}

static gboolean refuse_array(Sheet *s, ShRange rg) {
  if (sh_edit_allowed(s->sheet, rg)) return FALSE;
  od_toast(s->grid, _("Нельзя изменить часть массива"));
  return TRUE;
}

static gboolean same_runs(const ShRich *a, const GArray *b) {
  if (!a || !b) return !a && !b;
  return a->n == b->len && !memcmp(a->runs, b->data, a->n * sizeof(ShRun));
}

static void commit_edit(Sheet *s) {
  if (!s->editing_cell) return;
  int er = s->er, ec = s->ec;
  char *t = gtk_widget_get_visible(s->editor) ? sh_ce_text(s->etext) : g_strdup(gtk_entry_get_text(GTK_ENTRY(s->fbar)));
  char *old = sh_cell_edit_text(s->book, s->sheet, er, ec);
  const ShCell *cell = sh_cell(s->sheet, er, ec);
  const ShRich *orich = cell && cell->type == SH_STR && !(cell->flags & SH_CELL_FORMULA) ? sh_rich(s->book, cell->v.str) : NULL;
  if (orich) { g_free(old); old = g_strdup(cell->v.str); }
  GArray *runs = *t && *t != '=' ? sh_ce_runs(s->etext) : NULL;
  end_edit_ui(s);
  ShRange sel = {er, ec, er, ec};
  if ((strcmp(t, old) || !same_runs(orich, runs)) && !refuse_array(s, sel)) {
    sh_undo_begin(s->hist, s->sheet, sel);
    if (runs) sh_edit_rich(s->hist, s->sheet, er, ec, t, (const ShRun *)(void *)runs->data, runs->len);
    else sh_edit_input(s->hist, s->sheet, er, ec, t);
    const ShValid *v = sh_valid_at(s->sheet->x, er, ec);
    gboolean bad = FALSE;
    if (v && v->show_error) {
      if (sh_formula(s->sheet, er, ec)) sh_recalc(s->book);
      bad = !sh_valid_ok(s->book, s->sheet, v, er, ec);
    }
    if (bad) {
      const char *msg = v->error && *v->error ? v->error : v->error_title && *v->error_title ? v->error_title : _("Значение не соответствует правилу проверки данных");
      od_toast(s->grid, msg);
    }
    if (bad && v->error_style == 0) {
      sh_undo_cancel(s->hist);
      sh_recalc(s->book);
      od_doc_set_modified(s->doc, s->was_modified);
      sync_ui(s);
    } else if (sh_undo_end(s->hist)) after_change(s);
  } else {
    od_doc_set_modified(s->doc, s->was_modified);
    sync_ui(s);
  }
  if (runs) g_array_free(runs, TRUE);
  g_free(t);
  g_free(old);
}

static void cancel_edit(Sheet *s) {
  if (!s->editing_cell) return;
  end_edit_ui(s);
  od_doc_set_modified(s->doc, s->was_modified);
  sync_ui(s);
}

static void on_fbar_changed(GtkEditable *e, Sheet *s) {
  if (s->syncing) return;
  if (!s->editing_cell) {
    if (!can_edit(s)) return;
    start_edit(s, FALSE);
  }
  s->syncing = TRUE;
  sh_ce_update(s->etext, gtk_entry_get_text(GTK_ENTRY(s->fbar)));
  s->syncing = FALSE;
  mark_modified(s);
  reposition_editor(s);
  queue_complete(s);
}

static void on_etext_changed(GtkTextBuffer *b, Sheet *s) {
  if (s->syncing) return;
  s->syncing = TRUE;
  char *t = sh_ce_text(s->etext);
  gtk_entry_set_text(GTK_ENTRY(s->fbar), t);
  g_free(t);
  s->syncing = FALSE;
  mark_modified(s);
  reposition_editor(s);
  queue_complete(s);
}

static gboolean fbar_focus_in(GtkWidget *w, GdkEvent *e, Sheet *s) {
  if (!can_edit(s) || s->editing_cell) return FALSE;
  begin_edit(s, NULL, FALSE, FALSE);
  return FALSE;
}

static gboolean can_point(Sheet *s, int *from, int *to) {
  if (!s->editing_cell) return FALSE;
  int cur;
  char *t = edit_text(s, &cur);
  gboolean ok = FALSE;
  if (*t == '=') {
    if (s->pt_to == cur) { *from = s->pt_from; *to = s->pt_to; ok = TRUE; }
    else {
      int i = cur;
      while (i > 0 && t[i - 1] == ' ') i--;
      ok = i > 0 && strchr("=(;,+-*/^&<>:", t[i - 1]);
      gboolean str = FALSE;
      for (i = 0; i < cur; i++) if (t[i] == '"') str = !str;
      ok = ok && !str;
      *from = *to = cur;
    }
  }
  g_free(t);
  return ok;
}

static void point_to(Sheet *s, int from, int to, int r, int c) {
  ShRange g = {MIN(r, s->pt_r), MIN(c, s->pt_c), MAX(r, s->pt_r), MAX(c, s->pt_c)};
  char a[8], b[8], t[48];
  sh_col_name(g.c1, a);
  sh_col_name(g.c2, b);
  if (g.r1 == g.r2 && g.c1 == g.c2) g_snprintf(t, sizeof t, "%s%d", a, g.r1 + 1);
  else g_snprintf(t, sizeof t, "%s%d:%s%d", a, g.r1 + 1, b, g.r2 + 1);
  edit_splice(s, from, to, t);
  s->pt_from = from;
  s->pt_to = from + (int)strlen(t);
}

static gboolean chart_later(gpointer w) {
  Sheet *s = g_object_get_data(G_OBJECT(w), "sh-sheet");
  if (s && gtk_widget_get_mapped(w)) sh_chart_edit(s, sh_grid_object(G(s)));
  return G_SOURCE_REMOVE;
}

static gboolean grid_press_before(GtkWidget *g, GdkEventButton *e, Sheet *s) {
  if (e->type == GDK_2BUTTON_PRESS && e->button == 1 && can_edit(s) && sh_chart_is(s, sh_grid_object(G(s))) && sh_grid_object_hit(G(s), e->x, e->y)) {
    sh_grid_cancel_drag(G(s));
    g_timeout_add_full(G_PRIORITY_DEFAULT, 120, chart_later, g_object_ref(g), g_object_unref);
    return TRUE;
  }
  if (!s->editing_cell) return FALSE;
  int from, to, r, c;
  if (e->button == 1 && e->type == GDK_BUTTON_PRESS && can_point(s, &from, &to) && sh_grid_cell_at(G(s), e->x, e->y, &r, &c)) {
    if (!(e->state & GDK_SHIFT_MASK) || s->pt_to < 0) { s->pt_r = r; s->pt_c = c; }
    point_to(s, from, to, r, c);
    s->pointing = TRUE;
    return TRUE;
  }
  if (s->pointing) return TRUE;
  commit_edit(s);
  return FALSE;
}

static gboolean grid_motion_before(GtkWidget *g, GdkEventMotion *e, Sheet *s) {
  int r, c;
  if (!s->pointing) return FALSE;
  if (sh_grid_cell_at(G(s), e->x, e->y, &r, &c)) point_to(s, s->pt_from, s->pt_to, r, c);
  return TRUE;
}

static gboolean grid_release_before(GtkWidget *g, GdkEventButton *e, Sheet *s) {
  if (!s->pointing) return FALSE;
  s->pointing = FALSE;
  return TRUE;
}

static gboolean cell_filled(ShSheet *sh, int r, int c) {
  ShCell *cell = sh_cell(sh, r, c);
  return cell && cell->type != SH_EMPTY;
}

static void jump(Sheet *s, int *r, int *c, int dr, int dc) {
  int maxr = sh_grid_n_rows(G(s)) - 1, maxc = sh_grid_n_cols(G(s)) - 1;
  int ur, uc;
  sh_sheet_used(s->sheet, &ur, &uc);
  int nr = *r, nc = *c;
  gboolean here = cell_filled(s->sheet, nr, nc);
  gboolean next = nr + dr >= 0 && nc + dc >= 0 && cell_filled(s->sheet, nr + dr, nc + dc);
  if (here && next) {
    while (nr + dr >= 0 && nc + dc >= 0 && nr + dr <= maxr && nc + dc <= maxc && cell_filled(s->sheet, nr + dr, nc + dc)) { nr += dr; nc += dc; }
  } else {
    nr += dr; nc += dc;
    while (nr >= 0 && nc >= 0 && nr <= MAX(ur, 0) && nc <= MAX(uc, 0) && !cell_filled(s->sheet, nr, nc)) { nr += dr; nc += dc; }
    if (nr < 0 || nc < 0 || nr > MAX(ur, 0) || nc > MAX(uc, 0) || !cell_filled(s->sheet, nr, nc)) {
      if (dr < 0) nr = 0;
      if (dc < 0) nc = 0;
      if (dr > 0) nr = MAX(ur - 1, *r) < *r ? *r : (ur > *r ? ur - 1 : maxr);
      if (dc > 0) nc = MAX(uc - 1, *c) < *c ? *c : (uc > *c ? uc - 1 : maxc);
      if (dr > 0 && nr <= *r) nr = maxr;
      if (dc > 0 && nc <= *c) nc = maxc;
    }
  }
  *r = CLAMP(nr, 0, maxr);
  *c = CLAMP(nc, 0, maxc);
}

static void move_cursor(Sheet *s, int dr, int dc, gboolean extend) {
  int r, c;
  if (extend) {
    int ar, ac;
    sh_grid_get_cursor(G(s), &ar, &ac);
    sh_grid_get_corner(G(s), &r, &c);
    ShRange old = cur_range(s);
    for (int guard = 0; guard < 2000; guard++) {
      r += dr; c += dc;
      if (r < 0 || c < 0 || r >= SH_MAX_ROWS || c >= SH_MAX_COLS) return;
      sh_grid_select(G(s), r, c, TRUE);
      ShRange now = cur_range(s);
      if (memcmp(&now, &old, sizeof now)) break;
    }
    return;
  }
  sh_grid_get_cursor(G(s), &r, &c);
  const ShRange *m = sh_merge_at(s->sheet, r, c);
  if (m) {
    if (dr > 0) r = m->r2;
    if (dc > 0) c = m->c2;
  }
  int nr = r + dr, nc = c + dc;
  while (dr && nr >= 0 && nr < SH_MAX_ROWS && sh_row_height(s->sheet, nr) <= 0) nr += dr;
  while (dc && nc >= 0 && nc < SH_MAX_COLS && sh_col_width(s->sheet, nc) <= 0) nc += dc;
  if (nr < 0 || nc < 0 || nr >= SH_MAX_ROWS || nc >= SH_MAX_COLS) { nr = r; nc = c; }
  sh_grid_select(G(s), nr, nc, FALSE);
}

static void do_undo(Sheet *s, gboolean redo) {
  if (s->editing_cell) cancel_edit(s);
  ShRange sel;
  ShSheet *sh = redo ? sh_history_redo(s->hist, &sel) : sh_history_undo(s->hist, &sel);
  if (!sh) return;
  if (sh != s->sheet) {
    for (guint i = 0; i < s->book->sheets->len; i++)
      if (s->book->sheets->pdata[i] == sh) {
        s->book->active = s->sheet_ix = i;
        s->sheet = sh;
        sh_grid_set_sheet(G(s), sh);
      }
  }
  sh_doc_sync_tabs(s);
  if (!s->ai_busy) sh_grid_ai_mark(G(s), NULL, NULL, 0);
  sh_recalc(s->book);
  sh_grid_remeasure(G(s));
  sh_grid_invalidate(G(s));
  sh_grid_select_range(G(s), sel.r1, sel.c1, sel.r2, sel.c2);
  mark_modified(s);
  sync_ui(s);
}

static void apply_style(Sheet *s, ShStyleProp prop, ShStyleVal v) {
  if (!can_edit(s)) return;
  if (in_editor(s) && sh_ce_format(s->etext, prop, v, FALSE)) { reposition_editor(s); return; }
  if (s->editing_cell) commit_edit(s);
  ShRange rg = cur_range(s);
  sh_undo_begin(s->hist, s->sheet, rg);
  sh_edit_style(s->hist, s->sheet, rg, prop, v);
  if (sh_undo_end(s->hist)) after_change(s);
}

static void toggle_prop(Sheet *s, ShStyleProp prop) {
  ShStyleVal none = {0};
  if (in_editor(s) && sh_ce_format(s->etext, prop, none, TRUE)) { reposition_editor(s); return; }
  int r, c;
  sh_grid_get_cursor(G(s), &r, &c);
  const ShStyle *st = sh_book_get_style(s->book, sh_style_at(s->sheet, r, c));
  int cur = prop == SH_SET_BOLD ? st->bold : prop == SH_SET_ITALIC ? st->italic : prop == SH_SET_UNDERLINE ? st->underline : st->strike;
  ShStyleVal v = {.ival = !cur};
  apply_style(s, prop, v);
}

static void clear_selection(Sheet *s) {
  if (!can_edit(s)) return;
  ShRange rg = cur_range(s);
  if (refuse_array(s, rg)) return;
  sh_undo_begin(s->hist, s->sheet, rg);
  sh_edit_clear(s->hist, s->sheet, rg);
  if (sh_undo_end(s->hist)) after_change(s);
}

static void copy_selection(Sheet *s, gboolean cut) {
  ShRange rg = cur_range(s);
  sh_clip_free(s->clip);
  s->clip = sh_clip_new(s->book, s->sheet, rg);
  GtkClipboard *cb = gtk_widget_get_clipboard(s->grid, GDK_SELECTION_CLIPBOARD);
  gtk_clipboard_set_text(cb, sh_clip_text(s->clip), -1);
  if (cut) clear_selection(s);
  od_toast(s->grid, cut ? _("Вырезано") : _("Скопировано"));
}

static void paste_text(GtkClipboard *cb, const char *text, gpointer data) {
  Sheet *s = data;
  if (!text || !s->sheet) return;
  ShRange rg = cur_range(s);
  if (refuse_array(s, rg)) return;
  sh_undo_begin(s->hist, s->sheet, rg);
  ShRange out;
  if (s->clip && !strcmp(text, sh_clip_text(s->clip))) out = sh_edit_paste_clip(s->hist, s->sheet, rg, s->clip);
  else out = sh_edit_paste_tsv(s->hist, s->sheet, rg.r1, rg.c1, text);
  if (!sh_edit_allowed(s->sheet, out)) {
    sh_undo_cancel(s->hist);
    sh_grid_invalidate(G(s));
    od_toast(s->grid, _("Нельзя изменить часть массива"));
    return;
  }
  sh_edit_drop_tables(s->hist, s->sheet, out);
  if (sh_undo_end(s->hist)) {
    after_change(s);
    sh_grid_select_range(G(s), out.r1, out.c1, out.r2, out.c2);
  }
}

static void fill(Sheet *s, ShRange src, ShRange dst, ShFillMode mode) {
  if (!can_edit(s) || refuse_array(s, dst)) return;
  ShRange sel = cur_range(s), all = {MIN(src.r1, dst.r1), MIN(src.c1, dst.c1), MAX(src.r2, dst.r2), MAX(src.c2, dst.c2)};
  if (sh_grid_whole_cols(G(s))) all.r2 = sh_grid_n_rows(G(s)) - 1;
  if (sh_grid_whole_rows(G(s))) all.c2 = sh_grid_n_cols(G(s)) - 1;
  sh_undo_begin(s->hist, s->sheet, sel);
  sh_edit_fill(s->hist, s->sheet, src, dst, mode);
  if (sh_undo_end(s->hist)) after_change(s);
  sh_grid_mark_range(G(s), all);
}

static void on_fill(GtkWidget *g, const ShRange *to, gboolean ctrl, Sheet *s) {
  ShRange src = cur_range(s), dst = src;
  if (to) dst = *to;
  else {
    dst.r1 = src.r2 + 1;
    dst.r2 = sh_fill_depth(s->sheet, src);
    if (dst.r2 < dst.r1) return;
  }
  fill(s, src, dst, ctrl ? SH_FILL_SERIES : SH_FILL_AUTO);
}

static void fill_key(Sheet *s, gboolean down) {
  ShRange src = cur_range(s), dst = src;
  int first = down ? src.r1 : src.c1, last = down ? src.r2 : src.c2;
  const ShRange *m = sh_merge_at(s->sheet, src.r1, src.c1);
  int size = !m ? 1 : down ? m->r2 - m->r1 + 1 : m->c2 - m->c1 + 1;
  if (last - first + 1 <= size) {
    if (!first) return;
    first--;
    const ShRange *up = sh_merge_at(s->sheet, down ? first : src.r1, down ? src.c1 : first);
    size = !up ? 1 : down ? up->r2 - up->r1 + 1 : up->c2 - up->c1 + 1;
    first -= size - 1;
  }
  if (down) { src.r1 = first; src.r2 = first + size - 1; dst.r1 = src.r2 + 1; }
  else { src.c1 = first; src.c2 = first + size - 1; dst.c1 = src.c2 + 1; }
  ShRange sel = cur_range(s);
  fill(s, src, dst, SH_FILL_COPY);
  sh_grid_mark_range(G(s), sel);
}

static void on_object_placed(GtkWidget *g, int index, const double *box, Sheet *s) {
  if (!can_edit(s)) return;
  sh_undo_begin(s->hist, s->sheet, cur_range(s));
  sh_undo_extras(s->hist, s->sheet);
  s->sheet->dirty = TRUE;
  sh_grid_object_place(G(s), index, box);
  if (sh_undo_end(s->hist)) { mark_modified(s); sync_ui(s); }
  sh_grid_redraw(G(s));
}

static void delete_object(Sheet *s) {
  int ix = sh_grid_object(G(s));
  if (!can_edit(s) || ix < 0) return;
  sh_undo_begin(s->hist, s->sheet, cur_range(s));
  sh_edit_object_delete(s->hist, s->sheet, ix);
  sh_grid_select_object(G(s), -1);
  if (sh_undo_end(s->hist)) after_change(s);
}

static gboolean object_key(Sheet *s, guint k, gboolean ctrl, gboolean shift) {
  int ix = sh_grid_object(G(s)), dx = 0, dy = 0;
  switch (k) {
  case GDK_KEY_Escape: sh_grid_select_object(G(s), -1); return TRUE;
  case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_F2: if (!ctrl) sh_chart_edit(s, ix); return TRUE;
  case GDK_KEY_Delete: case GDK_KEY_BackSpace: case GDK_KEY_KP_Delete: delete_object(s); return TRUE;
  case GDK_KEY_Up: case GDK_KEY_KP_Up: dy = -1; break;
  case GDK_KEY_Down: case GDK_KEY_KP_Down: dy = 1; break;
  case GDK_KEY_Left: case GDK_KEY_KP_Left: dx = -1; break;
  case GDK_KEY_Right: case GDK_KEY_KP_Right: dx = 1; break;
  default: break;
  }
  if (dx || dy) {
    double b[4], step = shift ? 10 : 1;
    sh_grid_object_box(G(s), ix, b);
    dx = dx < 0 ? -(int)MIN(step, b[0]) : dx * (int)step;
    dy = dy < 0 ? -(int)MIN(step, b[1]) : dy * (int)step;
    if (!dx && !dy) return TRUE;
    b[0] += dx; b[2] += dx; b[1] += dy; b[3] += dy;
    on_object_placed(s->grid, ix, b, s);
    return TRUE;
  }
  guint lk = gdk_keyval_to_lower(k);
  if (ctrl) return lk == GDK_KEY_x || lk == GDK_KEY_c || lk == GDK_KEY_d || lk == GDK_KEY_r || lk == GDK_KEY_b || lk == GDK_KEY_i || lk == GDK_KEY_u;
  gunichar u = gdk_keyval_to_unicode(k);
  return k == GDK_KEY_Return || k == GDK_KEY_KP_Enter || k == GDK_KEY_F2 || (u && g_unichar_isprint(u));
}

static void paste(Sheet *s) {
  if (!can_edit(s)) return;
  GtkClipboard *cb = gtk_widget_get_clipboard(s->grid, GDK_SELECTION_CLIPBOARD);
  gtk_clipboard_request_text(cb, paste_text, s);
}

static void insert_rc(Sheet *s, gboolean rows, gboolean remove) {
  if (!can_edit(s)) return;
  if (s->editing_cell) commit_edit(s);
  ShRange rg = cur_range(s);
  int at = rows ? rg.r1 : rg.c1;
  int n = rows ? rg.r2 - rg.r1 + 1 : rg.c2 - rg.c1 + 1;
  if (rows ? sh_grid_whole_cols(G(s)) : sh_grid_whole_rows(G(s))) {
    if (remove) return;
    n = 1;
  }
  int ur, uc;
  sh_sheet_used(s->sheet, &ur, &uc);
  if (n > 1000) n = MAX(1, MIN(n, (rows ? ur : uc) - at));
  if (!sh_edit_whole(s->sheet, rows, at, remove ? -n : n)) { od_toast(s->grid, _("Нельзя изменить часть массива")); return; }
  sh_undo_begin(s->hist, s->sheet, rg);
  if (remove) sh_edit_delete(s->hist, s->sheet, rows, at, n);
  else sh_edit_insert(s->hist, s->sheet, rows, at, n);
  gboolean first = s->book->ops->len == 1;
  if (sh_undo_end(s->hist)) after_change(s);
  if (first) refresh_note(s);
}

static void sort_range(Sheet *s, ShRange rg, int col, gboolean desc) {
  if (refuse_array(s, rg)) return;
  sh_undo_begin(s->hist, s->sheet, cur_range(s));
  if (!sh_edit_sort(s->hist, s->sheet, rg, col, desc)) {
    sh_undo_end(s->hist);
    od_toast(s->grid, _("Нельзя сортировать диапазон с объединёнными ячейками"));
    return;
  }
  sh_edit_drop_tables(s->hist, s->sheet, rg);
  if (sh_undo_end(s->hist)) after_change(s);
}

static void sort_column(Sheet *s, gboolean desc) {
  if (!can_edit(s)) return;
  if (s->editing_cell) commit_edit(s);
  ShRange rg = cur_range(s);
  int r, c;
  sh_grid_get_cursor(G(s), &r, &c);
  ShFilter *f = s->sheet->x->filter;
  ShTable *tb = NULL;
  for (guint i = 0; i < s->sheet->x->tables->len; i++) {
    ShTable *t = s->sheet->x->tables->pdata[i];
    if (r >= t->range.r1 && r <= t->range.r2 && c >= t->range.c1 && c <= t->range.c2) tb = t;
  }
  if (rg.r2 > rg.r1 && rg.r2 - rg.r1 < sh_grid_n_rows(G(s)) - 1) {
    if (rg.c1 == rg.c2) { rg.c1 = 0; rg.c2 = SH_MAX_COLS - 1; }
  } else if (tb) { rg = tb->range; rg.r1 += tb->header_rows; rg.r2 -= tb->totals_rows; }
  else if (f && c >= f->range.c1 && c <= f->range.c2) { rg = f->range; rg.r1++; }
  else rg = (ShRange){s->sheet->freeze_rows, 0, SH_MAX_ROWS - 1, SH_MAX_COLS - 1};
  sort_range(s, rg, c, desc);
}

static void toggle_filter(Sheet *s) {
  if (!can_edit(s)) return;
  if (s->editing_cell) commit_edit(s);
  ShRange rg = cur_range(s);
  sh_undo_begin(s->hist, s->sheet, rg);
  sh_edit_filter_toggle(s->hist, s->book, s->sheet, rg);
  if (sh_undo_end(s->hist)) after_change(s);
}

static ShFilter *menu_filter(Sheet *s, ShTable **t) { return sh_filter_at(s->sheet, s->filter_r, s->filter_c, t); }

static void fm_sort(gpointer data, gboolean desc) {
  Sheet *s = data;
  ShTable *t;
  ShFilter *f = menu_filter(s, &t);
  if (!f) return;
  ShRange rg = f->range;
  rg.r1++;
  if (t && rg.r2 == t->range.r2) rg.r2 -= t->totals_rows;
  sort_range(s, rg, s->filter_c, desc);
}

static void fm_values(gpointer data, GHashTable *values, gboolean blanks) {
  Sheet *s = data;
  ShTable *t;
  if (!menu_filter(s, &t)) return;
  sh_undo_begin(s->hist, s->sheet, cur_range(s));
  sh_edit_filter_values(s->hist, s->book, s->sheet, t, s->filter_c, values, blanks);
  if (sh_undo_end(s->hist)) after_change(s);
}

static void fm_custom(gpointer data, ShOp op, const char *val) {
  Sheet *s = data;
  ShTable *t;
  if (!menu_filter(s, &t)) return;
  sh_undo_begin(s->hist, s->sheet, cur_range(s));
  sh_edit_filter_custom(s->hist, s->book, s->sheet, t, s->filter_c, op, val);
  if (sh_undo_end(s->hist)) after_change(s);
}

static const ShFilterMenuOps filter_ops = {fm_sort, fm_values, fm_custom};

static void on_filter_button(GtkWidget *g, int r, int c, Sheet *s) {
  if (s->editing_cell) commit_edit(s);
  if (!can_edit(s)) { od_toast(s->grid, _("Фильтр доступен в режиме редактирования")); return; }
  s->filter_r = r; s->filter_c = c;
  ShTable *t;
  ShFilter *f = menu_filter(s, &t);
  GdkRectangle at;
  if (!f || !sh_grid_cell_rect(G(s), r, c, &at)) return;
  gboolean blanks;
  GPtrArray *ch = sh_filter_choices(s->book, s->sheet, f, t, c, &blanks);
  sh_filter_menu(s->grid, &at, ch, blanks, sh_filter_col(f, c, FALSE), TRUE, &filter_ops, s);
}

static void pick_item(GtkWidget *b, Sheet *s) {
  const char *t = g_object_get_data(G_OBJECT(b), "sh-val");
  int r, c;
  sh_grid_get_cursor(G(s), &r, &c);
  ShRange rg = {r, c, r, c};
  sh_undo_begin(s->hist, s->sheet, rg);
  sh_edit_input(s->hist, s->sheet, r, c, t);
  if (sh_undo_end(s->hist)) after_change(s);
}

static gboolean destroy_later(gpointer w) { gtk_widget_destroy(w); return G_SOURCE_REMOVE; }
static void popover_gone(GtkWidget *p, gpointer d) { g_idle_add_full(G_PRIORITY_LOW, destroy_later, g_object_ref(p), g_object_unref); }

static gboolean dropdown_key(GtkWidget *pop, GdkEventKey *e, GtkWidget *box) {
  guint k = e->keyval;
  GList *rows = gtk_container_get_children(GTK_CONTAINER(box));
  int n = g_list_length(rows), at = -1;
  for (int i = 0; i < n; i++) if (gtk_style_context_has_class(gtk_widget_get_style_context(g_list_nth_data(rows, i)), "od-current")) at = i;
  gboolean used = TRUE;
  if (k == GDK_KEY_Return || k == GDK_KEY_KP_Enter) {
    if (at >= 0) gtk_button_clicked(g_list_nth_data(rows, at));
  } else if (k == GDK_KEY_Down || k == GDK_KEY_Up || k == GDK_KEY_Home || k == GDK_KEY_End) {
    if (at >= 0) gtk_style_context_remove_class(gtk_widget_get_style_context(g_list_nth_data(rows, at)), "od-current");
    at = k == GDK_KEY_Home ? 0 : k == GDK_KEY_End ? n - 1 : CLAMP(at + (k == GDK_KEY_Down ? 1 : -1), 0, n - 1);
    GtkWidget *b = g_list_nth_data(rows, at);
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-current");
    GtkAllocation a;
    gtk_widget_get_allocation(b, &a);
    gtk_adjustment_clamp_page(g_object_get_data(G_OBJECT(pop), "sh-adj"), a.y, a.y + a.height);
  } else used = FALSE;
  g_list_free(rows);
  return used;
}

static void on_dropdown(GtkWidget *g, Sheet *s) {
  if (s->editing_cell) commit_edit(s);
  if (!can_edit(s)) return;
  int r, c;
  sh_grid_get_cursor(G(s), &r, &c);
  const ShValid *v = sh_valid_at(s->sheet->x, r, c);
  GPtrArray *items = v ? sh_valid_items(s->book, s->sheet, v, r, c) : NULL;
  GdkRectangle at;
  if (!items || !items->len || !sh_grid_cell_rect(G(s), r, c, &at)) { if (items) g_ptr_array_unref(items); return; }
  GtkWidget *pop = od_popover_new(s->grid), *sw = gtk_scrolled_window_new(NULL, NULL), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  g_object_set_data_full(G_OBJECT(pop), "sh-items", items, (GDestroyNotify)g_ptr_array_unref);
  gtk_popover_set_pointing_to(GTK_POPOVER(pop), &at);
  gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_BOTTOM);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 280);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
  gtk_widget_set_size_request(sw, MAX(at.width, 140), -1);
  gtk_container_add(GTK_CONTAINER(sw), box);
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), sw, FALSE, FALSE, 0);
  ShCell *cell = sh_cell(s->sheet, r, c);
  char *now = cell ? sh_cell_display(s->book, cell, NULL) : g_strdup("");
  for (guint i = 0; i < MIN(items->len, 500u); i++) {
    GtkWidget *b = od_menu_row_new(NULL, items->pdata[i], NULL);
    if (!strcmp(now, items->pdata[i])) gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-current");
    g_object_set_data(G_OBJECT(b), "sh-val", items->pdata[i]);
    g_signal_connect(b, "clicked", G_CALLBACK(pick_item), s);
    g_signal_connect_swapped(b, "clicked", G_CALLBACK(gtk_popover_popdown), pop);
    gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
  }
  g_free(now);
  g_object_set_data(G_OBJECT(pop), "sh-adj", gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw)));
  g_signal_connect(pop, "key-press-event", G_CALLBACK(dropdown_key), box);
  g_signal_connect(pop, "closed", G_CALLBACK(popover_gone), NULL);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
}

static void switch_sheet(Sheet *s, int ix);

static char *link_target(Sheet *s, int r, int c) {
  const ShLink *l = sh_link_at(s->sheet->x, r, c);
  if (l) return l->url ? g_strdup(l->url) : l->location ? g_strconcat("#", l->location, NULL) : NULL;
  const char *f = sh_formula(s->sheet, r, c);
  if (!f || g_ascii_strncasecmp(f, "HYPERLINK(", 10)) return NULL;
  const char *p = f + 10, *a = p;
  int depth = 0;
  gboolean q = FALSE;
  for (; *p; p++) {
    if (*p == '"') q = !q;
    else if (q) continue;
    else if (*p == '(') depth++;
    else if ((*p == ')' || *p == ',') && depth == 0) break;
    else if (*p == ')') depth--;
  }
  char *arg = g_strndup(a, p - a);
  ShValue v = {0};
  char *res = sh_eval(s->book, s->sheet, r, c, arg, &v) && v.type == SH_STR && *v.str ? g_strdup(v.str) : NULL;
  sh_value_clear(&v);
  g_free(arg);
  return res;
}

static void go_to(Sheet *s, const char *ref) {
  GArray *areas = g_array_new(FALSE, FALSE, sizeof(ShArea));
  char *f = sh_formula_from_xlsx(ref);
  if (sh_ref_areas(s->book, s->sheet, f, areas) && areas->len) {
    ShArea a = g_array_index(areas, ShArea, 0);
    for (guint i = 0; i < s->book->sheets->len; i++) if (s->book->sheets->pdata[i] == a.sheet) switch_sheet(s, i);
    sh_grid_select_range(G(s), a.range.r1, a.range.c1, a.range.r2, a.range.c2);
  } else od_toast(s->grid, _("Место, на которое ведёт ссылка, не найдено"));
  g_free(f);
  g_array_free(areas, TRUE);
}

static void open_link(Sheet *s, int r, int c) {
  char *t = link_target(s, r, c);
  if (!t) return;
  if (*t == '#') go_to(s, t + 1);
  else {
    char *scheme = g_uri_parse_scheme(t);
    char *uri = scheme ? g_strdup(t) : g_strconcat(g_str_has_prefix(t, "www.") ? "http://" : "file:", t, NULL);
    if (g_getenv("OD_SHEET_SCRIPT")) g_printerr("OD_SHEET link %s\n", uri);
    else od_open_link(s->grid, uri);
    g_free(uri); g_free(scheme);
  }
  g_free(t);
}

static void on_link(GtkWidget *g, int r, int c, Sheet *s) { open_link(s, r, c); }

static void edit_link(Sheet *s) {
  if (!can_edit(s)) return;
  if (s->editing_cell) commit_edit(s);
  int r, c;
  sh_grid_get_cursor(G(s), &r, &c);
  char *old = link_target(s, r, c), *t = od_prompt(s->grid, _("Адрес ссылки"), old ? old : "https://");
  if (t) {
    g_strstrip(t);
    ShRange rg = {r, c, r, c};
    sh_undo_begin(s->hist, s->sheet, rg);
    char *sch = g_uri_parse_scheme(t);
    char *full = *t && *t != '#' && !sch ? (strchr(t, '@') ? g_strconcat("mailto:", t, NULL) : g_strconcat("https://", t, NULL)) : g_strdup(t);
    sh_edit_link(s->hist, s->sheet, r, c, strcmp(full, "https://") ? full : NULL);
    g_free(sch); g_free(full);
    if (sh_undo_end(s->hist)) after_change(s);
  }
  g_free(t);
  g_free(old);
}

static void recalc_if_uncached(Sheet *s, ShSheet *sh) {
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, sh->formulas);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    guint64 key = *(guint64 *)k;
    ShCell *cell = sh_cell(sh, (int)(key >> 16), (int)(key & 0xFFFF));
    if (cell && cell->type == SH_EMPTY) { sh_recalc(s->book); return; }
  }
}

void sh_doc_values(Sheet *s, ShSheet *sheet) { recalc_if_uncached(s, sheet); }

static void switch_sheet(Sheet *s, int ix) {
  ShSheet *sh = sh_book_sheet(s->book, ix);
  if (!sh || sh == s->sheet) return;
  if (s->editing_cell) commit_edit(s);
  GError *err = NULL;
  if (!sh_book_ensure_loaded(s->book, sh, &err)) {
    od_toast(s->grid, err ? err->message : _("Не удалось загрузить лист"));
    g_clear_error(&err);
  }
  refresh_note(s);
  recalc_if_uncached(s, sh);
  if (s->sheet) sh_grid_get_cursor(G(s), &s->sheet->sel_r, &s->sheet->sel_c);
  s->sheet = sh;
  s->sheet_ix = ix;
  s->book->active = ix;
  sh_grid_set_sheet(G(s), sh);
  sh_grid_set_found(G(s), -1, -1);
  sh_doc_sync_tabs(s);
  sync_ui(s);
}

static void tab_clicked(GtkToggleButton *b, Sheet *s) {
  int ix = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "sh-index"));
  if (!gtk_toggle_button_get_active(b)) {
    if (ix == s->sheet_ix) gtk_toggle_button_set_active(b, TRUE);
    return;
  }
  switch_sheet(s, ix);
  gtk_widget_grab_focus(s->grid);
}

static gboolean tab_dot_draw(GtkWidget *w, cairo_t *cr, gpointer color) {
  guint32 c = GPOINTER_TO_UINT(color);
  int wd = gtk_widget_get_allocated_width(w), ht = gtk_widget_get_allocated_height(w);
  cairo_set_source_rgb(cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0);
  cairo_arc(cr, wd / 2.0, ht / 2.0, 3.5, 0, 2 * G_PI);
  cairo_fill(cr);
  return FALSE;
}

static void fill_tabs(Sheet *s);

static gboolean tab_press(GtkWidget *b, GdkEventButton *e, Sheet *s) {
  if (e->type != GDK_BUTTON_PRESS || e->button != 3) return FALSE;
  sh_setup_tab_menu(s, b, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "sh-index")));
  return TRUE;
}

static void on_add_sheet(GtkWidget *b, Sheet *s) { sh_setup_add_sheet(s); }

static GtkWidget *build_tabs(Sheet *s) {
  GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(bar), "od-tabs");
  GtkWidget *icon = od_icon_new("table", OD_ICON_SMALL);
  gtk_widget_set_margin_start(icon, 6);
  gtk_widget_set_margin_end(icon, 4);
  gtk_box_pack_start(GTK_BOX(bar), icon, FALSE, FALSE, 0);
  GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
  gtk_style_context_add_class(gtk_widget_get_style_context(sep), "sh-tabbar-sep");
  gtk_box_pack_start(GTK_BOX(bar), sep, FALSE, FALSE, 0);
  GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
  s->tabs_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_container_add(GTK_CONTAINER(sw), s->tabs_box);
  s->b_add_sheet = od_button_new("plus", OD_ICON_SMALL);
  gtk_widget_set_valign(s->b_add_sheet, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_start(s->b_add_sheet, 2);
  gtk_widget_set_margin_end(s->b_add_sheet, 2);
  g_signal_connect(s->b_add_sheet, "clicked", G_CALLBACK(on_add_sheet), s);
  gtk_widget_show_all(s->b_add_sheet);
  gtk_widget_set_no_show_all(s->b_add_sheet, TRUE);
  gtk_widget_hide(s->b_add_sheet);
  gtk_box_pack_start(GTK_BOX(bar), s->b_add_sheet, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(bar), sw, TRUE, TRUE, 0);
  s->tab_buttons = g_ptr_array_new();
  fill_tabs(s);
  return bar;
}

static void fill_tabs(Sheet *s) {
  for (guint i = 0; i < s->book->sheets->len; i++) {
    ShSheet *sh = s->book->sheets->pdata[i];
    if (sh->hidden) continue;
    GtkWidget *b = gtk_toggle_button_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    if (sh->tab_color) {
      GtkWidget *dot = gtk_drawing_area_new();
      gtk_widget_set_size_request(dot, 8, 8);
      gtk_widget_set_valign(dot, GTK_ALIGN_CENTER);
      g_signal_connect(dot, "draw", G_CALLBACK(tab_dot_draw), GUINT_TO_POINTER(sh->tab_color & 0xFFFFFF));
      gtk_box_pack_start(GTK_BOX(box), dot, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(box), gtk_label_new(sh->name), FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(b), box);
    gtk_widget_set_can_focus(b, FALSE);
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-tab");
    g_object_set_data(G_OBJECT(b), "sh-index", GINT_TO_POINTER(i));
    g_object_set_data_full(G_OBJECT(b), "sh-name", g_strdup(sh->name), g_free);
    g_object_set_data(G_OBJECT(b), "sh-color", GUINT_TO_POINTER(sh->tab_color));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), (int)i == s->sheet_ix);
    g_signal_connect(b, "toggled", G_CALLBACK(tab_clicked), s);
    g_signal_connect(b, "button-press-event", G_CALLBACK(tab_press), s);
    gtk_box_pack_start(GTK_BOX(s->tabs_box), b, FALSE, FALSE, 0);
    gtk_widget_show_all(b);
    g_ptr_array_add(s->tab_buttons, b);
  }
}

void sh_doc_sync_tabs(Sheet *s) {
  guint n = 0;
  gboolean same = TRUE;
  for (guint i = 0; i < s->book->sheets->len; i++) {
    const ShSheet *sh = s->book->sheets->pdata[i];
    if (sh->hidden) continue;
    GtkWidget *b = n < s->tab_buttons->len ? s->tab_buttons->pdata[n] : NULL;
    same = same && b && GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "sh-index")) == (int)i && !strcmp(g_object_get_data(G_OBJECT(b), "sh-name"), sh->name) &&
           GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "sh-color")) == sh->tab_color;
    n++;
  }
  if (!same || n != s->tab_buttons->len) {
    for (guint i = 0; i < s->tab_buttons->len; i++) {
      g_signal_handlers_disconnect_by_data(s->tab_buttons->pdata[i], s);
      gtk_widget_destroy(s->tab_buttons->pdata[i]);
    }
    g_ptr_array_set_size(s->tab_buttons, 0);
    fill_tabs(s);
  }
  for (guint k = 0; k < s->tab_buttons->len; k++) {
    GtkWidget *b = s->tab_buttons->pdata[k];
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "sh-index")) == s->sheet_ix);
  }
}

void sh_doc_switch(Sheet *s, int ix) { switch_sheet(s, ix); }
void sh_doc_commit(Sheet *s) { if (s->editing_cell) commit_edit(s); }
void sh_doc_undo(Sheet *s, gboolean redo) { do_undo(s, redo); }

static void on_undo(GtkWidget *b, Sheet *s) { do_undo(s, FALSE); }
static void on_redo(GtkWidget *b, Sheet *s) { do_undo(s, TRUE); }

static void on_fmt(GtkWidget *dd, int index, Sheet *s) {
  if (s->syncing || index < 0 || index >= (int)G_N_ELEMENTS(fmt_items)) return;
  ShStyleVal v = {.sval = fmt_code(index)};
  apply_style(s, SH_SET_NUMFMT, v);
  gtk_widget_grab_focus(s->grid);
}

static void on_size(GtkWidget *st, double value, Sheet *s) {
  if (s->syncing) return;
  ShStyleVal v = {.dval = value};
  apply_style(s, SH_SET_SIZE, v);
  gtk_widget_grab_focus(s->grid);
}

static void on_toggle(GtkToggleButton *b, Sheet *s) {
  if (s->syncing) return;
  GtkWidget *w = GTK_WIDGET(b);
  gboolean on = gtk_toggle_button_get_active(b);
  ShStyleVal v = {.ival = on};
  if (w == s->t_bold) apply_style(s, SH_SET_BOLD, v);
  else if (w == s->t_italic) apply_style(s, SH_SET_ITALIC, v);
  else if (w == s->t_strike) apply_style(s, SH_SET_STRIKE, v);
  else if (w == s->t_wrap) apply_style(s, SH_SET_WRAP, v);
  else {
    int ha = w == s->t_left ? SH_HA_LEFT : w == s->t_center ? SH_HA_CENTER : SH_HA_RIGHT;
    v.ival = on ? ha : SH_HA_GENERAL;
    apply_style(s, SH_SET_HALIGN, v);
  }
  sync_ui(s);
  gtk_widget_grab_focus(s->grid);
}

static guint32 rgba_to_u32(const GdkRGBA *c) {
  if (!c) return 0;
  return SH_RGB(((guint32)lround(c->red * 255) << 16) | ((guint32)lround(c->green * 255) << 8) | (guint32)lround(c->blue * 255));
}

static void on_text_color(GtkWidget *b, const GdkRGBA *c, Sheet *s) {
  guint32 u = rgba_to_u32(c);
  if (u == SH_RGB(0)) u = 0;
  ShStyleVal v = {.uval = u};
  apply_style(s, SH_SET_COLOR, v);
  gtk_widget_grab_focus(s->grid);
}

static void on_fill_color(GtkWidget *b, const GdkRGBA *c, Sheet *s) {
  ShStyleVal v = {.uval = rgba_to_u32(c)};
  apply_style(s, SH_SET_FILL, v);
  gtk_widget_grab_focus(s->grid);
}

static void on_ins_row(GtkWidget *b, Sheet *s) { insert_rc(s, TRUE, FALSE); }
static void on_ins_col(GtkWidget *b, Sheet *s) { insert_rc(s, FALSE, FALSE); }
static void on_del_row(GtkWidget *b, Sheet *s) { insert_rc(s, TRUE, TRUE); }
static void on_del_col(GtkWidget *b, Sheet *s) { insert_rc(s, FALSE, TRUE); }
static void on_sort_asc(GtkWidget *b, Sheet *s) { sort_column(s, FALSE); }
static void on_sort_desc(GtkWidget *b, Sheet *s) { sort_column(s, TRUE); }

static GtkWidget *bar_button(GtkWidget *box, const char *icon, GCallback cb, Sheet *s) {
  GtkWidget *b = od_button_new(icon, OD_ICON_EDIT);
  g_signal_connect(b, "clicked", cb, s);
  gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
  return b;
}

static GtkWidget *bar_toggle(GtkWidget *box, const char *icon, Sheet *s) {
  GtkWidget *b = od_toggle_new(icon, OD_ICON_EDIT);
  g_signal_connect(b, "toggled", G_CALLBACK(on_toggle), s);
  gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
  return b;
}

static void on_filter(GtkToggleButton *b, Sheet *s) {
  if (s->syncing) return;
  toggle_filter(s);
  sync_ui(s);
  gtk_widget_grab_focus(s->grid);
}

static void freeze_to(Sheet *s, int rows, int cols) {
  if (!can_edit(s)) return;
  sh_doc_commit(s);
  sh_undo_begin(s->hist, s->sheet, cur_range(s));
  sh_edit_freeze(s->hist, s->sheet, rows, cols);
  if (sh_undo_end(s->hist)) sh_doc_changed(s);
  gtk_widget_grab_focus(s->grid);
}
static void on_freeze_row(GtkWidget *b, Sheet *s) { freeze_to(s, 1, s->sheet->freeze_cols); }
static void on_freeze_col(GtkWidget *b, Sheet *s) { freeze_to(s, s->sheet->freeze_rows, 1); }
static void on_freeze_cell(GtkWidget *b, Sheet *s) { int r, c; sh_grid_get_cursor(G(s), &r, &c); freeze_to(s, r, c); }
static void on_unfreeze(GtkWidget *b, Sheet *s) { freeze_to(s, 0, 0); }

static void freeze_here(Sheet *s, GtkWidget *pop) {
  int r, c;
  sh_grid_get_cursor(G(s), &r, &c);
  if ((r || c) && !(r == s->sheet->freeze_rows && c == s->sheet->freeze_cols)) {
    char *ref = sh_ref_name(r, c), *t = g_strdup_printf(!c ? _("Закрепить всё выше %s") : !r ? _("Закрепить всё левее %s") : _("Закрепить всё выше и левее %s"), ref);
    od_popover_add_row(pop, od_menu_row_new("freeze-row-column", t, NULL), G_CALLBACK(on_freeze_cell), s);
    g_free(ref); g_free(t);
  }
}

static void on_pin(GtkWidget *b, Sheet *s) {
  GtkWidget *pop = od_popover_new(b);
  if (s->sheet->freeze_rows != 1) od_popover_add_row(pop, od_menu_row_new("freeze-row", _("Закрепить первую строку"), NULL), G_CALLBACK(on_freeze_row), s);
  if (s->sheet->freeze_cols != 1) od_popover_add_row(pop, od_menu_row_new("freeze-column", _("Закрепить первый столбец"), NULL), G_CALLBACK(on_freeze_col), s);
  freeze_here(s, pop);
  if (s->sheet->freeze_rows || s->sheet->freeze_cols) {
    od_popover_add_separator(pop);
    od_popover_add_row(pop, od_menu_row_new("pinned-off", _("Открепить"), NULL), G_CALLBACK(on_unfreeze), s);
  }
  od_popover_once(pop);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
}

static void on_chart(GtkWidget *b, Sheet *s) {
  int ix = sh_grid_object(G(s));
  if (sh_chart_is(s, ix)) sh_chart_edit(s, ix); else sh_chart_insert(s);
}

static GtkWidget *build_bar(Sheet *s) {
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 1);
  s->b_undo = bar_button(h, "arrow-back-up", G_CALLBACK(on_undo), s);
  s->b_redo = bar_button(h, "arrow-forward-up", G_CALLBACK(on_redo), s);
  gtk_box_pack_start(GTK_BOX(h), od_separator_new(), FALSE, FALSE, 0);
  const char *fmts[G_N_ELEMENTS(fmt_items)];
  for (guint i = 0; i < G_N_ELEMENTS(fmt_items); i++) fmts[i] = _(fmt_items[i]);
  s->dd_fmt = od_dropdown_new(fmts, G_N_ELEMENTS(fmt_items), 0, (OdDropdownCb)on_fmt, s);
  gtk_widget_set_size_request(s->dd_fmt, 150, -1);
  gtk_box_pack_start(GTK_BOX(h), s->dd_fmt, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), od_separator_new(), FALSE, FALSE, 0);
  s->stepper = od_stepper_new(11, 6, 96, (OdStepperCb)on_size, s);
  gtk_widget_set_valign(s->stepper, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(h), s->stepper, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), od_separator_new(), FALSE, FALSE, 0);
  s->t_bold = bar_toggle(h, "bold", s);
  s->t_italic = bar_toggle(h, "italic", s);
  s->t_strike = bar_toggle(h, "strikethrough", s);
  GdkRGBA black = {0, 0, 0, 1};
  s->c_text = od_color_button_new("text-color", &black, FALSE, (OdColorCb)on_text_color, s);
  gtk_box_pack_start(GTK_BOX(h), s->c_text, FALSE, FALSE, 0);
  s->c_fill = od_color_button_new("paint", NULL, TRUE, (OdColorCb)on_fill_color, s);
  gtk_box_pack_start(GTK_BOX(h), s->c_fill, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), od_separator_new(), FALSE, FALSE, 0);
  s->t_left = bar_toggle(h, "align-left", s);
  s->t_center = bar_toggle(h, "align-center", s);
  s->t_right = bar_toggle(h, "align-right", s);
  s->t_wrap = bar_toggle(h, "text-wrap", s);
  gtk_box_pack_start(GTK_BOX(h), sh_setup_align_button(s), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), sh_setup_border_button(s), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), sh_setup_merge_button(s), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), od_separator_new(), FALSE, FALSE, 0);
  bar_button(h, "row-insert-top", G_CALLBACK(on_ins_row), s);
  bar_button(h, "column-insert-left", G_CALLBACK(on_ins_col), s);
  bar_button(h, "row-remove", G_CALLBACK(on_del_row), s);
  bar_button(h, "column-remove", G_CALLBACK(on_del_col), s);
  gtk_box_pack_start(GTK_BOX(h), od_separator_new(), FALSE, FALSE, 0);
  bar_button(h, "sort-ascending-letters", G_CALLBACK(on_sort_asc), s);
  bar_button(h, "sort-descending-letters", G_CALLBACK(on_sort_desc), s);
  s->t_filter = od_toggle_new("filter", OD_ICON_EDIT);
  g_signal_connect(s->t_filter, "toggled", G_CALLBACK(on_filter), s);
  gtk_box_pack_start(GTK_BOX(h), s->t_filter, FALSE, FALSE, 0);
  bar_button(h, "pin", G_CALLBACK(on_pin), s);
  gtk_box_pack_start(GTK_BOX(h), od_separator_new(), FALSE, FALSE, 0);
  bar_button(h, "chart-bar", G_CALLBACK(on_chart), s);
  s->b_page = sh_setup_page_button(s);
  gtk_box_pack_start(GTK_BOX(h), s->b_page, FALSE, FALSE, 0);
  gtk_widget_show_all(h);
  return h;
}

static GtkWidget *build_formulabar(Sheet *s) {
  GtkWidget *f = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_style_context_add_class(gtk_widget_get_style_context(f), "od-formulabar");
  s->cellref = gtk_label_new("A1");
  gtk_style_context_add_class(gtk_widget_get_style_context(s->cellref), "od-cellref");
  gtk_label_set_width_chars(GTK_LABEL(s->cellref), 7);
  GtkWidget *fx = od_icon_new("math-function", OD_ICON_SMALL);
  gtk_style_context_add_class(gtk_widget_get_style_context(fx), "sh-fx");
  s->fbar = g_object_ref(gtk_entry_new());
  gtk_entry_set_has_frame(GTK_ENTRY(s->fbar), TRUE);
  g_object_set(s->fbar, "truncate-multiline", FALSE, NULL);
  g_signal_connect(s->fbar, "changed", G_CALLBACK(on_fbar_changed), s);
  g_signal_connect(s->fbar, "focus-in-event", G_CALLBACK(fbar_focus_in), s);
  gtk_box_pack_start(GTK_BOX(f), s->cellref, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(f), fx, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(f), s->fbar, TRUE, TRUE, 0);
  gtk_widget_show_all(f);
  gtk_widget_set_no_show_all(f, TRUE);
  gtk_widget_hide(f);
  return f;
}

static gboolean editor_keys(Sheet *s, GdkEventKey *e, guint mods) {
  guint k = e->keyval;
  gboolean shift = (mods & GDK_SHIFT_MASK) != 0;
  if (!(mods & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SHIFT_MASK)) && sh_complete_key(s->complete, k)) return TRUE;
  if (k == GDK_KEY_Escape) { cancel_edit(s); return TRUE; }
  if ((mods & GDK_CONTROL_MASK) && !(mods & GDK_MOD1_MASK)) {
    guint lk = gdk_keyval_to_lower(k);
    if (lk == GDK_KEY_b) { toggle_prop(s, SH_SET_BOLD); return TRUE; }
    if (lk == GDK_KEY_i) { toggle_prop(s, SH_SET_ITALIC); return TRUE; }
    if (lk == GDK_KEY_u) { toggle_prop(s, SH_SET_UNDERLINE); return TRUE; }
  }
  if (k == GDK_KEY_Return || k == GDK_KEY_KP_Enter) {
    if (mods & (GDK_MOD1_MASK | GDK_CONTROL_MASK)) {
      int cur;
      g_free(edit_text(s, &cur));
      edit_splice(s, cur, cur, "\n");
      s->enter_mode = FALSE;
      return TRUE;
    }
    int r = s->er, c = s->ec;
    commit_edit(s);
    int tc = s->tab_origin_col >= 0 ? s->tab_origin_col : c;
    s->tab_origin_col = -1;
    const ShRange *m = sh_merge_at(s->sheet, r, c);
    int nr = shift ? r - 1 : (m ? m->r2 : r) + 1;
    sh_grid_select(G(s), MAX(nr, 0), shift ? c : tc, FALSE);
    return TRUE;
  }
  if (k == GDK_KEY_Tab || k == GDK_KEY_ISO_Left_Tab) {
    int r = s->er, c = s->ec;
    if (s->tab_origin_col < 0) s->tab_origin_col = c;
    commit_edit(s);
    sh_grid_select(G(s), r, MAX(c + (shift || k == GDK_KEY_ISO_Left_Tab ? -1 : 1), 0), FALSE);
    return TRUE;
  }
  if (s->enter_mode && !(mods & GDK_CONTROL_MASK)) {
    int dr = 0, dc = 0;
    if (k == GDK_KEY_Up) dr = -1;
    else if (k == GDK_KEY_Down) dr = 1;
    else if (k == GDK_KEY_Left) dc = -1;
    else if (k == GDK_KEY_Right) dc = 1;
    if (dr || dc) {
      commit_edit(s);
      move_cursor(s, dr, dc, FALSE);
      return TRUE;
    }
  }
  return FALSE;
}

static gboolean key_press(OdDoc *doc, GdkEventKey *e) {
  Sheet *s = doc->priv;
  if (!s->sheet) return FALSE;
  guint mods = e->state & gtk_accelerator_get_default_mod_mask();
  gboolean ctrl = (mods & GDK_CONTROL_MASK) != 0, shift = (mods & GDK_SHIFT_MASK) != 0;
  guint k = e->keyval;
  guint lk = gdk_keyval_to_lower(k);
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(gtk_widget_get_toplevel(s->grid)));

  if (s->editing_cell && (focus == s->etext || focus == s->fbar)) return editor_keys(s, e, mods);
  if (focus != s->grid) return FALSE;
  if (mods & (GDK_MOD1_MASK | GDK_SUPER_MASK)) return FALSE;

  if (k == GDK_KEY_Escape && sh_grid_cancel_drag(G(s))) return TRUE;
  if (can_edit(s) && sh_grid_object(G(s)) >= 0 && object_key(s, k, ctrl, shift)) return TRUE;

  int r, c;
  if (shift) sh_grid_get_corner(G(s), &r, &c);
  else sh_grid_get_cursor(G(s), &r, &c);
  int dr = 0, dc = 0;
  switch (k) {
  case GDK_KEY_Up: case GDK_KEY_KP_Up: dr = -1; break;
  case GDK_KEY_Down: case GDK_KEY_KP_Down: dr = 1; break;
  case GDK_KEY_Left: case GDK_KEY_KP_Left: dc = -1; break;
  case GDK_KEY_Right: case GDK_KEY_KP_Right: dc = 1; break;
  default: break;
  }
  if (dr || dc) {
    s->tab_origin_col = -1;
    if (ctrl) {
      int nr = r, nc = c;
      jump(s, &nr, &nc, dr, dc);
      sh_grid_select(G(s), nr, nc, shift);
    } else move_cursor(s, dr, dc, shift);
    return TRUE;
  }
  if (k == GDK_KEY_Page_Down || k == GDK_KEY_Page_Up) {
    if (ctrl) {
      int n = s->book->sheets->len, ix = s->sheet_ix;
      for (int i = 0; i < n; i++) {
        ix = (ix + (k == GDK_KEY_Page_Down ? 1 : -1) + n) % n;
        if (!((ShSheet *)s->book->sheets->pdata[ix])->hidden) break;
      }
      switch_sheet(s, ix);
      return TRUE;
    }
    int page = sh_grid_page_rows(G(s));
    sh_grid_select(G(s), MAX(r + (k == GDK_KEY_Page_Down ? page : -page), 0), c, shift);
    return TRUE;
  }
  if (k == GDK_KEY_Home) {
    sh_grid_select(G(s), ctrl ? 0 : r, 0, shift);
    return TRUE;
  }
  if (k == GDK_KEY_End) {
    int ur, uc;
    sh_sheet_used(s->sheet, &ur, &uc);
    if (ctrl) sh_grid_select(G(s), MAX(ur - 1, 0), MAX(uc - 1, 0), shift);
    else {
      ShRow *row = sh_row(s->sheet, r);
      int last = 0;
      if (row) for (guint i = 0; i < row->n; i++) if (row->cells[i].type != SH_EMPTY) last = row->cells[i].col;
      sh_grid_select(G(s), r, last, shift);
    }
    return TRUE;
  }
  if (ctrl && lk == GDK_KEY_a) {
    sh_grid_select_range(G(s), 0, 0, sh_grid_n_rows(G(s)) - 1, sh_grid_n_cols(G(s)) - 1);
    return TRUE;
  }
  if (ctrl && (lk == GDK_KEY_c || k == GDK_KEY_Insert)) { copy_selection(s, FALSE); return TRUE; }
  if (k == GDK_KEY_Tab || k == GDK_KEY_ISO_Left_Tab) {
    sh_grid_get_cursor(G(s), &r, &c);
    if (s->tab_origin_col < 0) s->tab_origin_col = c;
    sh_grid_select(G(s), r, MAX(c + ((shift || k == GDK_KEY_ISO_Left_Tab) ? -1 : 1), 0), FALSE);
    return TRUE;
  }
  if (!can_edit(s)) {
    if ((k == GDK_KEY_Return || k == GDK_KEY_KP_Enter) && !mods) { move_cursor(s, 1, 0, FALSE); return TRUE; }
    return FALSE;
  }
  if (ctrl && !shift && lk == GDK_KEY_z) { do_undo(s, FALSE); return TRUE; }
  if (ctrl && (lk == GDK_KEY_y || (shift && lk == GDK_KEY_z))) { do_undo(s, TRUE); return TRUE; }
  if (ctrl && shift && lk == GDK_KEY_x) { toggle_prop(s, SH_SET_STRIKE); return TRUE; }
  if (ctrl && shift && lk == GDK_KEY_l) { toggle_filter(s); return TRUE; }
  if (ctrl && !shift && lk == GDK_KEY_k) { edit_link(s); return TRUE; }
  if (ctrl && lk == GDK_KEY_x) { copy_selection(s, TRUE); return TRUE; }
  if (ctrl && lk == GDK_KEY_v) { paste(s); return TRUE; }
  if (ctrl && !shift && lk == GDK_KEY_d) { fill_key(s, TRUE); return TRUE; }
  if (ctrl && !shift && lk == GDK_KEY_r) { fill_key(s, FALSE); return TRUE; }
  if (ctrl && lk == GDK_KEY_b) { toggle_prop(s, SH_SET_BOLD); return TRUE; }
  if (ctrl && lk == GDK_KEY_i) { toggle_prop(s, SH_SET_ITALIC); return TRUE; }
  if (ctrl && lk == GDK_KEY_u) { toggle_prop(s, SH_SET_UNDERLINE); return TRUE; }
  if (k == GDK_KEY_Delete || k == GDK_KEY_BackSpace) {
    clear_selection(s);
    return TRUE;
  }
  if (k == GDK_KEY_F2 || ((k == GDK_KEY_Return || k == GDK_KEY_KP_Enter) && !mods)) {
    s->tab_origin_col = -1;
    begin_edit(s, NULL, FALSE, TRUE);
    return TRUE;
  }
  if ((k == GDK_KEY_Return || k == GDK_KEY_KP_Enter) && shift) { move_cursor(s, -1, 0, FALSE); return TRUE; }
  if (!ctrl && !(mods & GDK_MOD1_MASK) && !(mods & GDK_SUPER_MASK)) {
    gunichar u = gdk_keyval_to_unicode(k);
    if (u && g_unichar_isprint(u)) {
      char buf[8] = {0};
      g_unichar_to_utf8(u, buf);
      begin_edit(s, buf, TRUE, TRUE);
      return TRUE;
    }
  }
  return FALSE;
}

static void on_selection(GtkWidget *g, Sheet *s) {
  if (!s->sheet) return;
  sync_ui(s);
}

static void on_activate(GtkWidget *g, Sheet *s) {
  if (can_edit(s)) begin_edit(s, NULL, FALSE, TRUE);
}

static void on_zoom_changed(GtkWidget *g, Sheet *s) {
  if (in_editor(s)) editor_font(s);
  reposition_editor(s);
  od_doc_changed(s->doc);
}

static void on_resize_begin(GtkWidget *g, gboolean is_col, int index, Sheet *s) {
  if (!can_edit(s)) return;
  ShRange rg = cur_range(s);
  sh_undo_begin(s->hist, s->sheet, rg);
  if (is_col) sh_undo_col(s->hist, s->sheet, index);
  else sh_undo_row(s->hist, s->sheet, index);
}

static void on_resize_end(GtkWidget *g, gboolean is_col, int index, Sheet *s) {
  if (is_col) {
    sh_grid_remeasure(G(s));
    sh_grid_invalidate(G(s));
  }
  if (!can_edit(s)) {
    return;
  }
  if (sh_undo_end(s->hist)) { mark_modified(s); sync_ui(s); }
}

static void ctx_copy(GtkWidget *w, Sheet *s) { copy_selection(s, FALSE); }
static void ctx_cut(GtkWidget *w, Sheet *s) { copy_selection(s, TRUE); }
static void ctx_paste(GtkWidget *w, Sheet *s) { paste(s); }
static void ctx_clear(GtkWidget *w, Sheet *s) { clear_selection(s); }

static void ctx_object(GtkWidget *w, Sheet *s) { delete_object(s); }

static void ctx_chart(GtkWidget *w, Sheet *s) {
  g_timeout_add_full(G_PRIORITY_DEFAULT, 60, chart_later, g_object_ref(s->grid), g_object_unref);
}
static void ctx_insert(GtkWidget *w, Sheet *s) { sh_chart_insert(s); }
static void ctx_open(GtkWidget *w, Sheet *s) { int r, c; sh_grid_get_cursor(G(s), &r, &c); open_link(s, r, c); }
static void ctx_link(GtkWidget *w, Sheet *s) { edit_link(s); }
static void ctx_filter(GtkWidget *w, Sheet *s) { toggle_filter(s); }

static void on_context(GtkWidget *g, GdkEvent *ev, Sheet *s) {
  GtkWidget *pop = od_popover_new(s->grid);
  GdkRectangle at = {(int)((GdkEventButton *)ev)->x, (int)((GdkEventButton *)ev)->y, 1, 1};
  gtk_popover_set_pointing_to(GTK_POPOVER(pop), &at);
  gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_BOTTOM);
  if (can_edit(s) && sh_grid_object(G(s)) >= 0) {
    if (sh_chart_is(s, sh_grid_object(G(s)))) od_popover_add_row(pop, od_menu_row_new("chart-bar", _("Изменить диаграмму"), "Enter"), G_CALLBACK(ctx_chart), s);
    od_popover_add_row(pop, od_menu_row_new("trash", _("Удалить"), "Delete"), G_CALLBACK(ctx_object), s);
    g_signal_connect(pop, "closed", G_CALLBACK(popover_gone), NULL);
    gtk_widget_show_all(od_popover_box(pop));
    gtk_popover_popup(GTK_POPOVER(pop));
    return;
  }
  if (can_edit(s)) od_popover_add_row(pop, od_menu_row_new("cut", _("Вырезать"), "Ctrl+X"), G_CALLBACK(ctx_cut), s);
  od_popover_add_row(pop, od_menu_row_new("copy", _("Копировать"), "Ctrl+C"), G_CALLBACK(ctx_copy), s);
  if (can_edit(s)) {
    od_popover_add_row(pop, od_menu_row_new("clipboard", _("Вставить"), "Ctrl+V"), G_CALLBACK(ctx_paste), s);
    od_popover_add_row(pop, od_menu_row_new("eraser", _("Очистить"), "Delete"), G_CALLBACK(ctx_clear), s);
    od_popover_add_separator(pop);
  }
  int cr, cc;
  sh_grid_get_cursor(G(s), &cr, &cc);
  char *link = link_target(s, cr, cc);
  if (link) od_popover_add_row(pop, od_menu_row_new("external-link", _("Открыть ссылку"), NULL), G_CALLBACK(ctx_open), s);
  if (can_edit(s)) {
    od_popover_add_row(pop, od_menu_row_new("link", link ? _("Изменить ссылку") : _("Вставить ссылку"), "Ctrl+K"), G_CALLBACK(ctx_link), s);
    od_popover_add_row(pop, od_menu_row_new("filter", has_filter(s) ? _("Убрать фильтр") : _("Создать фильтр"), "Ctrl+Shift+L"), G_CALLBACK(ctx_filter), s);
  }
  g_free(link);
  if (can_edit(s)) {
    ShRange sel = cur_range(s);
    if (sel.r1 != sel.r2 || sel.c1 != sel.c2) od_popover_add_row(pop, od_menu_row_new("chart-bar", _("Построить диаграмму"), NULL), G_CALLBACK(ctx_insert), s);
    od_popover_add_separator(pop);
    gboolean rows = !sh_grid_whole_cols(G(s)), cols = !sh_grid_whole_rows(G(s));
    if (rows) od_popover_add_row(pop, od_menu_row_new("row-insert-top", _("Вставить строку выше"), NULL), G_CALLBACK(on_ins_row), s);
    if (cols) od_popover_add_row(pop, od_menu_row_new("column-insert-left", _("Вставить столбец слева"), NULL), G_CALLBACK(on_ins_col), s);
    if (rows) od_popover_add_row(pop, od_menu_row_new("row-remove", _("Удалить строку"), NULL), G_CALLBACK(on_del_row), s);
    if (cols) od_popover_add_row(pop, od_menu_row_new("column-remove", _("Удалить столбец"), NULL), G_CALLBACK(on_del_col), s);
    if (s->sheet->freeze_rows || s->sheet->freeze_cols) od_popover_add_row(pop, od_menu_row_new("pinned-off", _("Открепить"), NULL), G_CALLBACK(on_unfreeze), s);
    else freeze_here(s, pop);
    sh_setup_context(s, pop);
    od_popover_add_separator(pop);
    od_popover_add_row(pop, od_menu_row_new("sort-ascending-letters", _("Сортировать А → Я"), NULL), G_CALLBACK(on_sort_asc), s);
    od_popover_add_row(pop, od_menu_row_new("sort-descending-letters", _("Сортировать Я → А"), NULL), G_CALLBACK(on_sort_desc), s);
  }
  g_signal_connect(pop, "closed", G_CALLBACK(popover_gone), NULL);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
}

static void on_scrolled(GtkAdjustment *a, Sheet *s) { reposition_editor(s); }

static const double zoom_steps[] = {0.5, 0.67, 0.75, 0.8, 0.9, 1.0, 1.1, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0};

static void op_zoom(OdDoc *doc, OdZoom how) {
  Sheet *s = doc->priv;
  double z = sh_grid_get_zoom(G(s));
  int n = G_N_ELEMENTS(zoom_steps);
  switch (how) {
  case OD_ZOOM_IN:
    for (int i = 0; i < n; i++) if (zoom_steps[i] > z + 0.01) { z = zoom_steps[i]; break; }
    break;
  case OD_ZOOM_OUT:
    for (int i = n - 1; i >= 0; i--) if (zoom_steps[i] < z - 0.01) { z = zoom_steps[i]; break; }
    break;
  case OD_ZOOM_RESET: z = 1.0; break;
  case OD_ZOOM_FIT: {
    int ur, uc;
    sh_sheet_used(s->sheet, &ur, &uc);
    double w = 0;
    for (int c = 0; c < MAX(uc, 1); c++) w += sh_col_width(s->sheet, c);
    double avail = gtk_widget_get_allocated_width(s->grid) - 60;
    if (w > 0 && avail > 0) z = CLAMP(avail / w, 0.5, 2.0);
    break;
  }
  }
  sh_grid_set_zoom(G(s), z);
}

static double op_get_zoom(OdDoc *doc) { return sh_grid_get_zoom(G((Sheet *)doc->priv)); }

static void op_set_editing(OdDoc *doc, gboolean editing) {
  Sheet *s = doc->priv;
  if (!editing && s->editing_cell) commit_edit(s);
  doc->editing = editing;
  gtk_widget_set_visible(s->formulabar, editing);
  gtk_widget_set_visible(s->b_add_sheet, editing && s->book->format != SH_FMT_CSV);
  sh_grid_set_editable(G(s), editing);
  sync_ui(s);
  gtk_widget_grab_focus(s->grid);
  od_doc_changed(doc);
}

static const char *op_draft_ext(OdDoc *doc) {
  Sheet *s = doc->priv;
  char *ext = od_ext(doc->path);
  const char *e = NULL;
  switch (s->book->format) {
  case SH_FMT_XLSX: e = !strcmp(ext, "xlsm") || !strcmp(ext, "xltm") ? "xlsm" : "xlsx"; break;
  case SH_FMT_ODS: e = "ods"; break;
  case SH_FMT_XLS: e = sh_xls_lossy(s->book, NULL) ? "xlsx" : "xls"; break;
  case SH_FMT_CSV: e = csv_holds(s->book) ? (strcmp(ext, "tsv") ? "csv" : "tsv") : "xlsx"; break;
  }
  g_free(ext);
  return e;
}

static gboolean op_draft(OdDoc *doc, const char *path, GError **error) {
  Sheet *s = doc->priv;
  ShBook *b = s->book;
  char *ext = od_ext(path);
  char *t = s->editing_cell ? sh_ce_text(s->etext) : NULL;
  gboolean typed = t && *t != '=' && sh_edit_allowed(s->sheet, (ShRange){s->er, s->ec, s->er, s->ec}), dirty = s->sheet->dirty, ok;
  if (typed) {
    sh_undo_begin(s->hist, s->sheet, cur_range(s));
    sh_edit_input(s->hist, s->sheet, s->er, s->ec, t);
  }
  if (!strcmp(ext, "csv") || !strcmp(ext, "tsv")) ok = sh_csv_save(b, s->sheet, path, b->csv_delim ? b->csv_delim : ',', error);
  else if (!strcmp(ext, "xls")) ok = sh_xls_save(b, path, error);
  else if (!strcmp(ext, "ods")) ok = sh_ods_save(b, NULL, path, error);
  else ok = sh_xlsx_save(b, path, error);
  if (typed) {
    sh_undo_cancel(s->hist);
    s->sheet->dirty = dirty;
  }
  g_free(t);
  g_free(ext);
  return ok;
}

static gboolean tell_loss(gpointer data) {
  GtkWidget *w = data;
  const char *what = g_object_get_data(G_OBJECT(w), "sh-loss");
  if (what && gtk_widget_get_mapped(w)) {
    char *t = g_strdup_printf(_("Этот формат не сохранил: %s"), what);
    od_toast(w, t);
    g_free(t);
  }
  g_object_unref(w);
  return G_SOURCE_REMOVE;
}

static gboolean op_save(OdDoc *doc, const char *path, GError **error) {
  Sheet *s = doc->priv;
  if (s->editing_cell) commit_edit(s);
  char *ext = od_ext(path);
  gboolean ok = FALSE, ods = !strcmp(ext, "ods"), xls = !strcmp(ext, "xls");
  const char *what = NULL;
  if ((ods && s->book->format != SH_FMT_ODS) || (xls && s->book->format != SH_FMT_XLS)) {
    for (guint i = 0; i < s->book->sheets->len; i++) sh_book_ensure_loaded(s->book, s->book->sheets->pdata[i], NULL);
    sh_recalc(s->book);
  }
  if (g_strcmp0(path, doc->path) && (ods || xls)) { if (ods) sh_ods_lossy(s->book, &what); else sh_xls_lossy(s->book, &what); }
  if (!strcmp(ext, "csv") || !strcmp(ext, "tsv") || !strcmp(ext, "txt")) {
    char delim = !strcmp(ext, "tsv") ? '\t' : (s->book->format == SH_FMT_CSV && s->book->csv_delim != '\t') ? s->book->csv_delim : ',';
    if (s->book->format != SH_FMT_CSV) { s->book->csv_decimal = '.'; s->book->csv_encoding = SH_ENC_UTF8; }
    ok = sh_csv_save(s->book, s->sheet, path, delim, error);
  } else if (!strcmp(ext, "xlsx") || !strcmp(ext, "xlsm")) {
    if (g_strcmp0(path, doc->path)) sh_xlsx_lossy(s->book, !strcmp(ext, "xlsm"), &what);
    ok = sh_xlsx_save(s->book, path, error);
    if (ok) doc->kind = _("Таблица Excel");
  } else if (!strcmp(ext, "ods")) {
    ok = sh_ods_save(s->book, s->book->format == SH_FMT_ODS ? doc->path : NULL, path, error);
    if (ok) doc->kind = _("Таблица OpenDocument");
  } else if (!strcmp(ext, "xls")) {
    ok = sh_xls_save(s->book, path, error);
    if (ok) doc->kind = _("Таблица Excel 97–2003");
  } else {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Сохранение в формат .%s не поддерживается — выберите .xlsx"), ext);
  }
  g_free(ext);
  if (ok) {
    if (doc->save_note) s->note_seen = doc->save_note;
    doc->save_note = NULL;
    if (what && what != s->note_seen) {
      g_object_set_data(G_OBJECT(s->grid), "sh-loss", (gpointer)what);
      g_timeout_add(2500, tell_loss, g_object_ref(s->grid));
    }
    s->saved = TRUE;
    s->lost_charts = new_charts(s);
    doc->modified = FALSE;
    s->ai_was_modified = TRUE;
    od_doc_changed(doc);
  }
  return ok;
}

static gboolean op_key_press(OdDoc *doc, GdkEventKey *e) { return key_press(doc, e); }

static void op_free(OdDoc *doc) {
  Sheet *s = doc->priv;
  if (!s) return;
  g_signal_handlers_disconnect_by_data(s->grid, s);
  g_object_set_data(G_OBJECT(s->grid), "sh-sheet", NULL);
  g_object_set_data(G_OBJECT(s->grid), "sh-new-chart", NULL);
  g_signal_handlers_disconnect_by_data(s->overlay, s);
  g_signal_handlers_disconnect_by_data(gtk_text_view_get_buffer(GTK_TEXT_VIEW(s->etext)), s);
  if (s->complete_id) g_source_remove(s->complete_id);
  sh_complete_free(s->complete);
  if (s->fbar) g_signal_handlers_disconnect_by_data(s->fbar, s);
  GtkAdjustment *va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(s->scroll));
  GtkAdjustment *ha = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(s->scroll));
  g_signal_handlers_disconnect_by_data(va, s);
  g_signal_handlers_disconnect_by_data(ha, s);
  for (guint i = 0; i < s->tab_buttons->len; i++) g_signal_handlers_disconnect_by_data(s->tab_buttons->pdata[i], s);
  sh_grid_set_sheet(G(s), NULL);
  sh_history_free(s->hist);
  sh_clip_free(s->clip);
  sh_book_free(s->book);
  g_ptr_array_free(s->tab_buttons, TRUE);
  sh_find_free(s);
  GtkWidget *held[] = {s->grid, s->scroll, s->overlay, s->etext, s->fbar};
  for (guint i = 0; i < G_N_ELEMENTS(held); i++) if (held[i]) g_object_unref(held[i]);
  g_free(s);
  doc->priv = NULL;
}

static void op_set_inset(OdDoc *doc, int end) {
  Sheet *s = doc->priv;
  sh_grid_set_inset(SH_GRID(s->grid), end);
  gtk_widget_set_margin_end(s->fbar, end);
  gtk_widget_set_margin_end(gtk_widget_get_ancestor(s->tabs_box, GTK_TYPE_SCROLLED_WINDOW), end);
}

static void op_cover_area(OdDoc *doc, GdkRectangle *a) {
  Sheet *s = doc->priv;
  GdkRectangle c;
  int x, y;
  sh_grid_cells_area(SH_GRID(s->grid), &c);
  if (gtk_widget_translate_coordinates(s->grid, doc->view, c.x, c.y, &x, &y)) *a = (GdkRectangle){x, y, c.width, c.height};
}

static const OdDocOps sheet_ops = {
  .cover_area = op_cover_area,
  .set_inset = op_set_inset,
  .zoom = op_zoom,
  .get_zoom = op_get_zoom,
  .set_editing = op_set_editing,
  .save = op_save,
  .find = sh_find,
  .find_count = sh_find_count,
  .replace = sh_replace,
  .print_choices = sh_print_choices,
  .print_begin = sh_print_begin,
  .print_size = sh_print_size,
  .print_page = sh_print_page,
  .print_end = sh_print_end,
  .draft_ext = op_draft_ext,
  .draft = op_draft,
  .key_press = op_key_press,
  .free = op_free,
};

static gboolean run_script(gpointer data) {
  Sheet *s = data;
  const char *script = g_getenv("OD_SHEET_SCRIPT");
  if (!script || !s->sheet) return G_SOURCE_REMOVE;
  char **cmds = g_strsplit(script, ";;", -1);
  for (int i = 0; cmds[i]; i++) {
    char *cmd = g_strstrip(cmds[i]);
    char *arg = strchr(cmd, ' ');
    if (arg) *arg++ = 0;
    ShRange rg;
    if (!strcmp(cmd, "sel") && arg && sh_parse_range(arg, &rg)) {
      if (rg.r1 == rg.r2 && rg.c1 == rg.c2) sh_grid_select(G(s), rg.r1, rg.c1, FALSE);
      else sh_grid_select_range(G(s), rg.r1, rg.c1, rg.r2, rg.c2);
    } else if (!strcmp(cmd, "set")) {
      begin_edit(s, arg ? arg : "", TRUE, TRUE);
      commit_edit(s);
    } else if (!strcmp(cmd, "type")) begin_edit(s, arg ? arg : "", TRUE, TRUE);
    else if (!strcmp(cmd, "bold")) toggle_prop(s, SH_SET_BOLD);
    else if (!strcmp(cmd, "italic")) toggle_prop(s, SH_SET_ITALIC);
    else if (!strcmp(cmd, "fill") && arg) { GdkRGBA c; gdk_rgba_parse(&c, arg); on_fill_color(NULL, &c, s); }
    else if (!strcmp(cmd, "color") && arg) { GdkRGBA c; gdk_rgba_parse(&c, arg); on_text_color(NULL, &c, s); }
    else if (!strcmp(cmd, "center")) { ShStyleVal v = {.ival = SH_HA_CENTER}; apply_style(s, SH_SET_HALIGN, v); }
    else if (!strcmp(cmd, "size") && arg) { ShStyleVal v = {.dval = atof(arg)}; apply_style(s, SH_SET_SIZE, v); }
    else if (!strcmp(cmd, "fmt") && arg) on_fmt(NULL, atoi(arg), s);
    else if (!strcmp(cmd, "insrow")) insert_rc(s, TRUE, FALSE);
    else if (!strcmp(cmd, "inscol")) insert_rc(s, FALSE, FALSE);
    else if (!strcmp(cmd, "delrow")) insert_rc(s, TRUE, TRUE);
    else if (!strcmp(cmd, "delcol")) insert_rc(s, FALSE, TRUE);
    else if (!strcmp(cmd, "edit")) op_set_editing(s->doc, TRUE);
    else if (!strcmp(cmd, "pdf") && arg) {
      char path[1024] = "";
      OdPrintJob j = {.paper_w = 595, .paper_h = 842, .margin = 42};
      sscanf(arg, "%d %lf %lf %1023[^\n]", &j.choice, &j.paper_w, &j.paper_h, path);
      GError *err = NULL;
      int n = sh_print_begin(s->doc, &j, &err);
      cairo_surface_t *pdf = cairo_pdf_surface_create(path, j.paper_w, j.paper_h);
      cairo_t *cr = cairo_create(pdf);
      for (int i = 0; i < n; i++) {
        double pw, ph;
        sh_print_size(s->doc, &j, i, &pw, &ph);
        cairo_pdf_surface_set_size(pdf, pw, ph);
        sh_print_page(s->doc, &j, i, cr);
        cairo_show_page(cr);
      }
      cairo_destroy(cr);
      cairo_surface_destroy(pdf);
      if (n) sh_print_end(s->doc, &j);
      g_printerr("OD_SHEET pdf %d pages %s\n", n, err ? err->message : "");
      g_clear_error(&err);
    } else if (!strcmp(cmd, "replace") && arg) {
      char **v = g_strsplit(arg, "|", 2);
      int cur, n = sh_find_count(s->doc, v[0], &cur);
      g_printerr("OD_SHEET found %d", n);
      g_printerr(" replaced %d\n", v[1] ? sh_replace(s->doc, v[0], v[1], TRUE) : 0);
      g_strfreev(v);
    } else if (!strcmp(cmd, "draft") && arg) {
      GError *err = NULL;
      g_printerr("OD_SHEET draft .%s %s\n", op_draft_ext(s->doc), op_draft(s->doc, arg, &err) ? "ok" : err ? err->message : "failed");
      g_clear_error(&err);
    } else if (!strcmp(cmd, "undo1")) do_undo(s, FALSE);
    else if (!strcmp(cmd, "chart")) sh_chart_insert(s);
    else if (!strcmp(cmd, "chartkind") && arg) {
      int k = 0, st = 0, l = 0, pal = 0;
      sscanf(arg, "%d %d %d %d", &k, &st, &l, &pal);
      ShObject *o = s->sheet->x->objects->len ? s->sheet->x->objects->pdata[s->sheet->x->objects->len - 1] : NULL;
      ShChartSpec *c = o && o->media ? sh_chart_spec(s->book, s->sheet, o->media->bytes) : NULL;
      if (c) {
        c->kind = k; c->stack = st; c->labels = l; c->palette = pal;
        if (c->has_range) sh_chart_series(s->book, c);
        sh_media_unref(o->media);
        GBytes *b = sh_chart_xml(s->book, s->sheet, c);
        o->media = sh_media_new(b, "application/vnd.openxmlformats-officedocument.drawingml.chart+xml");
        g_bytes_unref(b);
        sh_chart_spec_free(c);
      } else g_printerr("chartkind: not simple\n");
    }
    else if (!strcmp(cmd, "freeze") && arg && sh_parse_range(arg, &rg)) freeze_to(s, rg.r1, rg.c1);
    else if (!strcmp(cmd, "paper") && arg) {
      ShPaper p = s->sheet->paper;
      int o = 0, z = 0, m = -1, fw = 0, fh = 0, sc = 100, gr = 0;
      sscanf(arg, "%d %d %d %d %d %d %d", &o, &z, &m, &fw, &fh, &sc, &gr);
      p.orient = o; p.size = z; p.fit = fw || fh; p.fit_w = fw; p.fit_h = fh; p.scale = sc / 100.0; p.grid = gr;
      if (m >= 0) { sh_paper_margins(m, p.margin); p.has_margins = TRUE; }
      sh_undo_begin(s->hist, s->sheet, cur_range(s));
      sh_edit_paper(s->hist, s->sheet, &p);
      if (sh_undo_end(s->hist)) sh_doc_after(s);
    } else if (!strcmp(cmd, "titles") && arg) {
      int a = -1, b = -1, c = -1, d = -1;
      sscanf(arg, "%d %d %d %d", &a, &b, &c, &d);
      sh_undo_begin(s->hist, s->sheet, cur_range(s));
      sh_edit_titles(s->hist, s->sheet, a, b, c, d);
      if (sh_undo_end(s->hist)) sh_doc_after(s);
    } else if (!strcmp(cmd, "merge")) sh_setup_merge(s);
    else if (!strcmp(cmd, "border") && arg) {
      int wh = 0, st = SH_B_THIN;
      sscanf(arg, "%d %d", &wh, &st);
      sh_undo_begin(s->hist, s->sheet, cur_range(s));
      sh_edit_borders(s->hist, s->sheet, cur_range(s), wh, st, 0);
      if (sh_undo_end(s->hist)) sh_doc_after(s);
    } else if ((!strcmp(cmd, "hide") || !strcmp(cmd, "unhide")) && arg) {
      gboolean rows = !strcmp(arg, "rows");
      rg = cur_range(s);
      sh_undo_begin(s->hist, s->sheet, rg);
      sh_edit_hide(s->hist, s->sheet, rows, rows ? rg.r1 : rg.c1, rows ? rg.r2 : rg.c2, *cmd == 'h');
      if (sh_undo_end(s->hist)) sh_doc_after(s);
    } else if ((!strcmp(cmd, "valign") || !strcmp(cmd, "rotate")) && arg) { ShStyleVal v = {.ival = atoi(arg)}; apply_style(s, *cmd == 'v' ? SH_SET_VALIGN : SH_SET_ROTATION, v); }
    else if (!strcmp(cmd, "tabcolor") && arg) {
      GdkRGBA c;
      guint32 u = gdk_rgba_parse(&c, arg) ? rgba_to_u32(&c) : 0;
      sh_undo_begin(s->hist, s->sheet, cur_range(s));
      sh_edit_tab_color(s->hist, s->sheet, u);
      if (sh_undo_end(s->hist)) sh_doc_after(s);
      sh_doc_sync_tabs(s);
    } else if (!strcmp(cmd, "addsheet")) sh_setup_add_sheet(s);
    else if (!strcmp(cmd, "pagesetup")) gtk_button_clicked(GTK_BUTTON(s->b_page));
    else if (!strcmp(cmd, "sort")) sort_column(s, arg && !strcmp(arg, "desc"));
    else if (!strcmp(cmd, "filter")) toggle_filter(s);
    else if (!strcmp(cmd, "filtermenu") && arg && sh_parse_range(arg, &rg)) on_filter_button(NULL, rg.r1, rg.c1, s);
    else if (!strcmp(cmd, "filtervals") && arg) {
      char *v = strchr(arg, ' ');
      if (v) *v++ = 0;
      sh_parse_range(arg, &rg);
      s->filter_r = rg.r1; s->filter_c = rg.c1;
      GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
      char **p = g_strsplit(v ? v : "", "|", -1);
      for (int k = 0; p[k]; k++) g_hash_table_add(h, g_strdup(p[k]));
      g_strfreev(p);
      fm_values(s, h, FALSE);
      g_hash_table_unref(h);
    } else if (!strcmp(cmd, "dropdown")) on_dropdown(NULL, s);
    else if (!strcmp(cmd, "link")) { int r, c; sh_grid_get_cursor(G(s), &r, &c); open_link(s, r, c); }
    else if (!strcmp(cmd, "setlink") && arg) {
      rg = cur_range(s);
      sh_undo_begin(s->hist, s->sheet, rg);
      sh_edit_link(s->hist, s->sheet, rg.r1, rg.c1, arg);
      if (sh_undo_end(s->hist)) after_change(s);
    } else if (!strcmp(cmd, "edit")) begin_edit(s, NULL, FALSE, TRUE);
    else if (!strcmp(cmd, "esel") && arg) {
      int a = 0, z = 0;
      GtkTextIter ia, iz;
      GtkTextBuffer *tb = gtk_text_view_get_buffer(GTK_TEXT_VIEW(s->etext));
      sscanf(arg, "%d %d", &a, &z);
      gtk_text_buffer_get_iter_at_offset(tb, &ia, a);
      gtk_text_buffer_get_iter_at_offset(tb, &iz, z);
      gtk_text_buffer_select_range(tb, &ia, &iz);
    } else if (!strcmp(cmd, "etype") && arg) {
      char *t = g_strcompress(arg);
      int cur;
      g_free(edit_text(s, &cur));
      edit_splice(s, cur, cur, t);
      g_free(t);
    } else if (!strcmp(cmd, "commit")) commit_edit(s);
    else if (!strcmp(cmd, "print")) {
      rg = cur_range(s);
      for (int r = rg.r1; r <= rg.r2; r++)
        for (int c = rg.c1; c <= rg.c2; c++) {
          ShCell *cell = sh_cell(s->sheet, r, c);
          char *n = sh_ref_name(r, c), *t = cell ? sh_cell_display(s->book, cell, NULL) : g_strdup("");
          const char *f = sh_formula(s->sheet, r, c);
          g_printerr("OD_SHEET %s = %s%s%s\n", n, t, f ? "  =" : "", f ? f : "");
          g_free(n); g_free(t);
        }
    } else if (!strcmp(cmd, "where")) {
      rg = cur_range(s);
      int r, c;
      sh_grid_get_cursor(G(s), &r, &c);
      g_printerr("OD_SHEET sel %d,%d..%d,%d active %d,%d\n", rg.r1, rg.c1, rg.r2, rg.c2, r, c);
    } else if (!strcmp(cmd, "undo")) do_undo(s, FALSE);
    else if (!strcmp(cmd, "redo")) do_undo(s, TRUE);
    else if (!strcmp(cmd, "clear")) clear_selection(s);
    else if (!strcmp(cmd, "copy")) copy_selection(s, FALSE);
    else if (!strcmp(cmd, "pastetext") && arg) {
      char *t = g_strcompress(arg);
      paste_text(NULL, t, s);
      g_free(t);
    } else if (!strcmp(cmd, "pasteclip") && s->clip) paste_text(NULL, sh_clip_text(s->clip), s);
    else if (!strcmp(cmd, "key") && arg) {
      guint key = 0;
      GdkModifierType m = 0;
      gtk_accelerator_parse(arg, &key, &m);
      if (!key && g_utf8_strlen(arg, -1) == 1) key = gdk_unicode_to_keyval(g_utf8_get_char(arg));
      GtkWidget *top = gtk_widget_get_toplevel(s->grid);
      GdkWindow *win = gtk_widget_get_window(top);
      if (key && win) {
        GdkEvent *ev = gdk_event_new(GDK_KEY_PRESS);
        ev->key.window = g_object_ref(win);
        ev->key.keyval = key;
        ev->key.state = m;
        ev->key.time = GDK_CURRENT_TIME;
        gdk_event_set_device(ev, gdk_seat_get_keyboard(gdk_display_get_default_seat(gdk_window_get_display(win))));
        gtk_main_do_event(ev);
        gdk_event_free(ev);
      }
    } else if (!strcmp(cmd, "tab") && arg) switch_sheet(s, atoi(arg));
    else if (!strcmp(cmd, "zoom") && arg) sh_grid_set_zoom(G(s), g_ascii_strtod(arg, NULL));
    else if (!strcmp(cmd, "find") && arg) sh_find(s->doc, arg, FALSE);
    else if (!strcmp(cmd, "save") && arg) {
      GError *err = NULL;
      if (!op_save(s->doc, arg, &err)) g_printerr("OD_SHEET save failed: %s\n", err ? err->message : "?");
      else g_printerr("OD_SHEET saved %s\n", arg);
      g_clear_error(&err);
    } else if (*cmd) g_printerr("OD_SHEET: unknown command '%s'\n", cmd);
  }
  g_strfreev(cmds);
  return G_SOURCE_REMOVE;
}

OdDoc *od_sheet_open(const char *path, GError **error) {
  if (od_safe_refuse(path, error)) return NULL;
  char *ext = od_ext(path);
  ShBook *book = NULL;
  gint64 t0 = g_get_monotonic_time();
  const char *kind = _("Таблица");
  gboolean tmpl = !strcmp(ext, "xltx") || !strcmp(ext, "xltm");
  char *note = NULL;
  if (!strcmp(ext, "xlsb")) { book = sh_xlsb_load(path, &note, error); kind = _("Двоичная книга Excel"); }
  else if (!strcmp(ext, "xlsx") || !strcmp(ext, "xlsm") || tmpl) { book = sh_xlsx_load(path, error); kind = _("Таблица Excel"); }
  else if (!strcmp(ext, "xls")) { book = sh_xls_load(path, error); kind = _("Таблица Excel 97–2003"); }
  else if (!strcmp(ext, "ods") || !strcmp(ext, "ots") || !strcmp(ext, "fods")) { book = sh_ods_load(path, error); kind = _("Таблица OpenDocument"); }
  else { book = sh_csv_load(path, error); kind = !strcmp(ext, "tsv") ? _("Таблица TSV") : _("Таблица CSV"); }
  if (!book) { g_free(ext); return NULL; }
  book->path = g_strdup(path);
  if (g_getenv("OD_SHEET_DEBUG")) g_printerr("OD_SHEET load %.1f ms\n", (g_get_monotonic_time() - t0) / 1000.0);
  load_css();

  Sheet *s = g_new0(Sheet, 1);
  s->book = book;
  s->hist = sh_history_new(book);
  s->tab_origin_col = -1;
  s->sheet_ix = CLAMP(book->active, 0, (int)book->sheets->len - 1);
  s->sheet = book->sheets->pdata[s->sheet_ix];
  sh_book_ensure_loaded(book, s->sheet, NULL);

  OdDoc *doc = od_doc_new(&sheet_ops, path, kind, OD_CAP_EDIT | OD_CAP_ZOOM | OD_CAP_FIND);
  doc->priv = s;
  s->doc = doc;
  doc->ai = &sh_ai_ops;
  if (!strcmp(ext, "xls")) {
    const char *what = NULL;
    if (sh_xls_lossy(book, &what)) doc->save_ext = "xlsx";
  }
  else if (!strcmp(ext, "xlsb")) {
    doc->save_ext = "xlsx";
    if (note) doc->save_note = g_intern_string(note);
    g_free(note);
  }
  else if (tmpl) doc->save_ext = ext[3] == 'm' ? "xlsm" : "xlsx";
  else if (!strcmp(ext, "ots") || !strcmp(ext, "fods")) doc->save_ext = "ods";
  else refresh_note(s);
  g_free(ext);

  s->grid = g_object_ref(sh_grid_new(book));
  s->scroll = g_object_ref(gtk_scrolled_window_new(NULL, NULL));
  gtk_style_context_add_class(gtk_widget_get_style_context(s->scroll), "od-scroll");
  gtk_container_add(GTK_CONTAINER(s->scroll), s->grid);
  s->overlay = g_object_ref(gtk_overlay_new());
  gtk_container_add(GTK_CONTAINER(s->overlay), s->scroll);
  s->editor = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->editor), "sh-editor");
  GtkWidget *esw = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(esw), GTK_POLICY_EXTERNAL, GTK_POLICY_EXTERNAL);
  s->etext = g_object_ref(gtk_text_view_new());
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(s->etext), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(s->etext), FALSE);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(s->etext), 3);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(s->etext), 2);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(s->etext), 1);
  gtk_container_add(GTK_CONTAINER(esw), s->etext);
  gtk_box_pack_start(GTK_BOX(s->editor), esw, TRUE, TRUE, 0);
  gtk_widget_show_all(s->editor);
  gtk_widget_set_no_show_all(s->editor, TRUE);
  gtk_widget_hide(s->editor);
  s->card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->card), "sh-card");
  s->card_title = gtk_label_new(NULL);
  s->card_text = gtk_label_new(NULL);
  gtk_style_context_add_class(gtk_widget_get_style_context(s->card_title), "sh-card-title");
  gtk_style_context_add_class(gtk_widget_get_style_context(s->card_text), "sh-card-text");
  GtkWidget *cl[] = {s->card_title, s->card_text};
  for (int i = 0; i < 2; i++) {
    gtk_label_set_xalign(GTK_LABEL(cl[i]), 0);
    gtk_label_set_line_wrap(GTK_LABEL(cl[i]), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(cl[i]), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(cl[i]), 36);
    gtk_box_pack_start(GTK_BOX(s->card), cl[i], FALSE, FALSE, 0);
  }
  gtk_widget_set_no_show_all(s->card, TRUE);
  gtk_overlay_add_overlay(GTK_OVERLAY(s->overlay), s->card);
  s->complete = sh_complete_new(on_complete, s);
  gtk_overlay_add_overlay(GTK_OVERLAY(s->overlay), s->editor);
  g_signal_connect(s->overlay, "get-child-position", G_CALLBACK(overlay_position), s);
  g_signal_connect(gtk_text_view_get_buffer(GTK_TEXT_VIEW(s->etext)), "changed", G_CALLBACK(on_etext_changed), s);

  s->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  s->formulabar = build_formulabar(s);
  gtk_box_pack_start(GTK_BOX(s->root), s->formulabar, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(s->root), s->overlay, TRUE, TRUE, 0);
  s->tabs = build_tabs(s);
  gtk_box_pack_start(GTK_BOX(s->root), s->tabs, FALSE, FALSE, 0);
  gtk_widget_show_all(s->root);

  s->bar = build_bar(s);
  doc->view = g_object_ref_sink(s->root);
  doc->edit_bar = g_object_ref_sink(s->bar);

  g_object_set_data(G_OBJECT(s->grid), "sh-sheet", s);
  g_signal_connect(s->grid, "selection-changed", G_CALLBACK(on_selection), s);
  g_signal_connect(s->grid, "cell-activated", G_CALLBACK(on_activate), s);
  g_signal_connect(s->grid, "zoom-changed", G_CALLBACK(on_zoom_changed), s);
  g_signal_connect(s->grid, "button-press-event", G_CALLBACK(grid_press_before), s);
  g_signal_connect(s->grid, "motion-notify-event", G_CALLBACK(grid_motion_before), s);
  g_signal_connect(s->grid, "button-release-event", G_CALLBACK(grid_release_before), s);
  g_signal_connect(s->grid, "filter-clicked", G_CALLBACK(on_filter_button), s);
  g_signal_connect(s->grid, "dropdown-clicked", G_CALLBACK(on_dropdown), s);
  g_signal_connect(s->grid, "link-clicked", G_CALLBACK(on_link), s);
  g_signal_connect(s->grid, "fill", G_CALLBACK(on_fill), s);
  g_signal_connect(s->grid, "object-placed", G_CALLBACK(on_object_placed), s);
  g_signal_connect(s->grid, "resize-begin", G_CALLBACK(on_resize_begin), s);
  g_signal_connect(s->grid, "resize-end", G_CALLBACK(on_resize_end), s);
  g_signal_connect(s->grid, "context-menu", G_CALLBACK(on_context), s);
  g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(s->scroll)), "value-changed", G_CALLBACK(on_scrolled), s);
  g_signal_connect(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(s->scroll)), "value-changed", G_CALLBACK(on_scrolled), s);

  recalc_if_uncached(s, s->sheet);
  sh_grid_set_sheet(G(s), s->sheet);
  sync_ui(s);
  if (g_getenv("OD_SHEET_SCRIPT")) g_timeout_add(300, run_script, s);
  return doc;
}

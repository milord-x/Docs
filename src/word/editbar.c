#include "word.h"
#include "ui.h"
#include "theme.h"
#include <string.h>

static const char *style_labels[] = {N_("Обычный текст"), N_("Заголовок"), N_("Заголовок 1"), N_("Заголовок 2"), N_("Заголовок 3")};
static const char *style_kinds[] = {"Normal", "Title", "Heading1", "Heading2", "Heading3"};
static const char *fonts[] = {"Arial", "Calibri", "Cambria", "Courier New", "Georgia", "Noto Sans", "Noto Serif",
                              "Times New Roman", "Verdana"};

static gboolean refocus(gpointer data) {
  WDoc *d = data;
  g_object_set_data(G_OBJECT(d->edit_bar), "od-refocus", NULL);
  if (d->view && gtk_widget_get_mapped(d->view)) gtk_widget_grab_focus(d->view);
  return G_SOURCE_REMOVE;
}

static void after_op(WDoc *d) {
  if (!g_object_get_data(G_OBJECT(d->edit_bar), "od-refocus"))
    g_object_set_data(G_OBJECT(d->edit_bar), "od-refocus", GUINT_TO_POINTER(g_idle_add(refocus, d)));
  web_sync(d);
}

static int style_index(WDoc *d, const char *id) {
  if (!id) return 0;
  for (int i = 0; i < 5; i++) {
    WStyle *s = NULL;
    if (i == 0) s = ws_get(d, ws_default_para(d));
    else {
      static const char *names[] = {NULL, "title", "heading 1", "heading 2", "heading 3"};
      s = ws_get(d, style_kinds[i]);
      if (!s) s = ws_by_name(d, names[i]);
    }
    if (s && !strcmp(s->id, id)) return i;
  }
  return -1;
}

static const char *font_label(const char *family) {
  static char buf[64];
  g_strlcpy(buf, family ? family : "", sizeof buf);
  char *c = strchr(buf, ',');
  if (c) *c = 0;
  return buf;
}

static void set_toggle(GtkWidget *t, gboolean on) {
  if (t && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(t)) != on) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(t), on);
}

static void sync_mode(WDoc *d) {
  static const char *const name[] = {N_("Правка"), N_("Предложения"), N_("Итоговый"), N_("Исходный")}, *const icon[] = {"pencil", "writing", "file-text", "history"};
  int k = d->rev_view ? d->rev_view + 1 : d->track;
  GtkWidget *i = od_button_get_icon(d->eb_review), *l = g_object_get_data(G_OBJECT(d->eb_review), "od-mode");
  if (!strcmp(od_icon_get_name(i), icon[k]) && !strcmp(gtk_label_get_text(GTK_LABEL(l)), _(name[k]))) return;
  od_icon_set_name(i, icon[k]);
  gtk_label_set_text(GTK_LABEL(l), _(name[k]));
  GtkStyleContext *s = gtk_widget_get_style_context(d->eb_review);
  if (k == 1) { gtk_style_context_add_class(s, "od-word-rec"); gtk_style_context_add_class(gtk_widget_get_style_context(i), "od-green"); }
  else { gtk_style_context_remove_class(s, "od-word-rec"); gtk_style_context_remove_class(gtk_widget_get_style_context(i), "od-green"); }
}

static gboolean sync_idle(gpointer data) {
  WDoc *d = data;
  d->eb_sync_id = 0;
  if (!d->eb_style || !d->undo) return G_SOURCE_REMOVE;
  d->eb_sync = TRUE;
  WProps rp, pp;
  const char *pstyle = NULL;
  we_props_at_cursor(d, &rp, &pstyle, &pp);
  set_toggle(d->eb_bold, rp.b == 1);
  set_toggle(d->eb_italic, rp.i == 1);
  set_toggle(d->eb_under, rp.u && strcmp(rp.u, "none"));
  int si = style_index(d, pstyle);
  if (si >= 0) od_dropdown_set_active(d->eb_style, si);
  else {
    WStyle *s = ws_get(d, pstyle);
    od_dropdown_set_text(d->eb_style, s && s->name ? s->name : pstyle ? pstyle : "");
  }
  od_dropdown_set_text(d->eb_font, font_label(rp.font));
  od_stepper_set_value(d->eb_size, rp.sz ? rp.sz / 2.0 : 11);
  GdkRGBA c;
  char hex[16];
  g_snprintf(hex, sizeof hex, "#%s", rp.color && strcmp(rp.color, "auto") ? rp.color : "000000");
  if (gdk_rgba_parse(&c, hex)) od_color_button_set(d->eb_color, &c);
  if (rp.bg) { g_snprintf(hex, sizeof hex, "#%s", rp.bg); if (gdk_rgba_parse(&c, hex)) od_color_button_set(d->eb_hl, &c); }
  else od_color_button_set(d->eb_hl, NULL);
  int jc = pp.jc < 0 ? 0 : pp.jc;
  for (int i = 0; i < 4; i++) set_toggle(d->eb_align[i], i == jc);
  WNum *n = wn_get(d, pp.num_id);
  int lvl = pp.ilvl == WUNSET ? 0 : CLAMP(pp.ilvl, 0, 8);
  set_toggle(d->eb_bul, n && n->abs->lvl[lvl].fmt == NF_BULLET);
  set_toggle(d->eb_num, n && n->abs->lvl[lvl].fmt != NF_BULLET);
  gboolean cell = FALSE;
  GtkTextIter it;
  for (WFlow *f = d->act; f && !cell; f = wf_parent(f, &it)) cell = f->cell && f->cell->table && !f->cell->table->readonly;
  sync_mode(d);
  gtk_widget_set_visible(d->eb_table, cell || d->csel.t);
  gtk_widget_set_sensitive(d->eb_undo, wu_can_undo(d));
  gtk_widget_set_sensitive(d->eb_redo, wu_can_redo(d));
  d->eb_sync = FALSE;
  return G_SOURCE_REMOVE;
}

void web_sync(WDoc *d) {
  if (!d->edit_bar || d->loading) return;
  if (d->eb_sync_id) return;
  d->eb_sync_id = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, sync_idle, d, NULL);
}

static void toggle_run(WDoc *d, WKind k) {
  WProps rp;
  const char *ps;
  we_props_at_cursor(d, &rp, &ps, NULL);
  GtkTextTag *t = NULL;
  switch (k) {
  case WK_BOLD: t = wt_bool(d, k, rp.b != 1); break;
  case WK_ITALIC: t = wt_bool(d, k, rp.i != 1); break;
  case WK_STRIKE: t = wt_bool(d, k, rp.strike != 1); break;
  case WK_UNDERLINE: t = wt_str(d, k, rp.u && strcmp(rp.u, "none") ? "none" : "single"); break;
  default: return;
  }
  we_set_run(d, k, t);
  after_op(d);
}

static void valign(WDoc *d, int v) {
  WProps rp;
  const char *ps;
  we_props_at_cursor(d, &rp, &ps, NULL);
  we_set_run(d, WK_VALIGN, rp.valign == v ? NULL : wt_int(d, WK_VALIGN, v));
  after_op(d);
}

static void on_toggle_run(GtkToggleButton *b, WDoc *d) {
  if (d->eb_sync) return;
  toggle_run(d, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "od-kind")));
}

static void on_undo(GtkWidget *w, WDoc *d) { wu_undo(d); after_op(d); }
static void on_redo(GtkWidget *w, WDoc *d) { wu_redo(d); after_op(d); }

static void apply_style(WDoc *d, int i) {
  WStyle *s = ws_ensure_builtin(d, style_kinds[i]);
  if (s) we_set_style(d, s->id);
  after_op(d);
}

static void on_style(GtkWidget *dd, int i, WDoc *d) { apply_style(d, i); }

static void on_font(GtkWidget *dd, int i, WDoc *d) {
  char *raw = g_markup_printf_escaped("<w:rFonts w:ascii=\"%s\" w:hAnsi=\"%s\" w:cs=\"%s\" w:eastAsia=\"%s\"/>", fonts[i], fonts[i], fonts[i], fonts[i]);
  we_set_run(d, WK_FONT, wt_font(d, raw, g_intern_string(fonts[i])));
  g_free(raw);
  after_op(d);
}

static void on_size(GtkWidget *st, double v, WDoc *d) {
  if (d->eb_sync) return;
  we_set_run(d, WK_SIZE, wt_int(d, WK_SIZE, (int)(v * 2 + 0.5)));
  after_op(d);
}

static void hex_of(const GdkRGBA *c, char *out) {
  g_snprintf(out, 8, "%02X%02X%02X", (int)(c->red * 255 + .5), (int)(c->green * 255 + .5), (int)(c->blue * 255 + .5));
}

static void on_color(GtkWidget *b, const GdkRGBA *c, WDoc *d) {
  char hex[8] = "000000";
  if (c) hex_of(c, hex);
  we_set_run(d, WK_COLOR, wt_str(d, WK_COLOR, hex));
  after_op(d);
}

static void on_highlight(GtkWidget *b, const GdkRGBA *c, WDoc *d) {
  char hex[8];
  if (c) hex_of(c, hex);
  wu_begin(d);
  we_set_run(d, WK_HIGHLIGHT, NULL);
  we_set_run(d, WK_SHADE, c ? wt_str(d, WK_SHADE, hex) : NULL);
  wu_end(d);
  after_op(d);
}

static void on_align(GtkToggleButton *b, WDoc *d) {
  if (d->eb_sync) return;
  int jc = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "od-jc"));
  we_set_align(d, jc);
  after_op(d);
}

static void on_list(GtkToggleButton *b, WDoc *d) {
  if (d->eb_sync) return;
  we_toggle_list(d, b == GTK_TOGGLE_BUTTON(d->eb_bul));
  after_op(d);
}

static void on_indent(GtkWidget *b, WDoc *d) {
  we_indent(d, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "od-dir")));
  after_op(d);
}

static void on_link(GtkWidget *b, WDoc *d) { we_insert_link(d); after_op(d); }
static void on_image(GtkWidget *b, WDoc *d) { we_insert_image(d); after_op(d); }
static void on_review(GtkWidget *b, WDoc *d) { wv_review_menu(d, b); }
static void on_table(GtkWidget *b, WDoc *d) { wv_table_menu(d, b, NULL); }
static void on_note(GtkWidget *b, WDoc *d) { we_insert_note(d, FALSE); after_op(d); }
static void on_clear(GtkWidget *b, WDoc *d) { we_clear_format(d); after_op(d); }
static void on_pagebreak(GtkWidget *b, WDoc *d) { we_page_break(d); after_op(d); }

#define TG_R 8
#define TG_C 10

typedef struct { WDoc *d; GtkWidget *pop, *label, *cells[TG_R][TG_C]; } TGrid;

static void tg_hover(TGrid *g, int r, int c) {
  for (int i = 0; i < TG_R; i++)
    for (int j = 0; j < TG_C; j++) {
      GtkStyleContext *sc = gtk_widget_get_style_context(g->cells[i][j]);
      if (i <= r && j <= c) gtk_style_context_add_class(sc, "od-on");
      else gtk_style_context_remove_class(sc, "od-on");
    }
  char buf[32];
  g_snprintf(buf, sizeof buf, "%d × %d", c + 1, r + 1);
  gtk_label_set_text(GTK_LABEL(g->label), buf);
}

static gboolean tg_enter(GtkWidget *w, GdkEvent *e, TGrid *g) {
  int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "od-idx"));
  tg_hover(g, idx / TG_C, idx % TG_C);
  return FALSE;
}

static void tg_click(GtkWidget *w, TGrid *g) {
  int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "od-idx"));
  gtk_popover_popdown(GTK_POPOVER(g->pop));
  we_insert_table(g->d, idx / TG_C + 1, idx % TG_C + 1);
  after_op(g->d);
}

static void tg_open(GtkWidget *b, TGrid *g) {
  tg_hover(g, 0, 0);
  gtk_popover_popup(GTK_POPOVER(g->pop));
}

static GtkWidget *table_button(WDoc *d) {
  GtkWidget *b = od_button_new("table-plus", OD_ICON_EDIT);
  TGrid *g = g_new0(TGrid, 1);
  g->d = d;
  g->pop = od_popover_new(b);
  GtkWidget *box = od_popover_box(g->pop);
  GtkWidget *grid = gtk_grid_new();
  gtk_style_context_add_class(gtk_widget_get_style_context(grid), "od-word-grid");
  gtk_grid_set_row_spacing(GTK_GRID(grid), 3);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 3);
  gtk_widget_set_margin_start(grid, 6); gtk_widget_set_margin_end(grid, 6); gtk_widget_set_margin_top(grid, 6);
  for (int r = 0; r < TG_R; r++)
    for (int c = 0; c < TG_C; c++) {
      GtkWidget *cell = gtk_button_new();
      gtk_widget_set_can_focus(cell, FALSE);
      gtk_widget_set_size_request(cell, 18, 18);
      g_object_set_data(G_OBJECT(cell), "od-idx", GINT_TO_POINTER(r * TG_C + c));
      g_signal_connect(cell, "enter-notify-event", G_CALLBACK(tg_enter), g);
      g_signal_connect(cell, "clicked", G_CALLBACK(tg_click), g);
      g->cells[r][c] = cell;
      gtk_grid_attach(GTK_GRID(grid), cell, c, r, 1, 1);
    }
  g->label = gtk_label_new("1 × 1");
  gtk_style_context_add_class(gtk_widget_get_style_context(g->label), "od-word-gridlabel");
  gtk_widget_set_margin_top(g->label, 6);
  gtk_widget_set_margin_bottom(g->label, 4);
  gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), g->label, FALSE, FALSE, 0);
  gtk_widget_show_all(box);
  g_signal_connect(b, "clicked", G_CALLBACK(tg_open), g);
  g_object_set_data_full(G_OBJECT(b), "od-tgrid", g, g_free);
  return b;
}

static GtkWidget *add(GtkWidget *box, GtkWidget *w) {
  gtk_box_pack_start(GTK_BOX(box), w, FALSE, FALSE, 0);
  return w;
}

static GtkWidget *btn(GtkWidget *box, const char *icon, GCallback cb, WDoc *d) {
  GtkWidget *b = od_button_new(icon, OD_ICON_EDIT);
  g_signal_connect(b, "clicked", cb, d);
  return add(box, b);
}

static GtkWidget *tog(GtkWidget *box, const char *icon, GCallback cb, WDoc *d) {
  GtkWidget *b = od_toggle_new(icon, OD_ICON_EDIT);
  g_signal_connect(b, "toggled", cb, d);
  return add(box, b);
}

GtkWidget *web_new(WDoc *d) {
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 1);
  d->edit_bar = box;
  d->eb_undo = btn(box, "arrow-back-up", G_CALLBACK(on_undo), d);
  d->eb_redo = btn(box, "arrow-forward-up", G_CALLBACK(on_redo), d);
  od_css_add("button.od-btn.od-word-rec label { color: #00e05a; }");
  d->eb_review = add(box, od_button_new_with_label("pencil", _("Правка")));
  g_signal_connect(d->eb_review, "clicked", G_CALLBACK(on_review), d);
  GList *kids = gtk_container_get_children(GTK_CONTAINER(gtk_bin_get_child(GTK_BIN(d->eb_review))));
  g_object_set_data(G_OBJECT(d->eb_review), "od-mode", g_list_last(kids)->data);
  g_list_free(kids);
  add(box, wps_page_button(d));
  add(box, od_separator_new());
  const char *labels[G_N_ELEMENTS(style_labels)];
  for (guint i = 0; i < G_N_ELEMENTS(style_labels); i++) labels[i] = _(style_labels[i]);
  d->eb_style = add(box, od_dropdown_new(labels, 5, 0, (OdDropdownCb)on_style, d));
  gtk_style_context_add_class(gtk_widget_get_style_context(d->eb_style), "od-word-style");
  add(box, od_separator_new());
  d->eb_font = add(box, od_dropdown_new(fonts, G_N_ELEMENTS(fonts), 0, (OdDropdownCb)on_font, d));
  gtk_style_context_add_class(gtk_widget_get_style_context(d->eb_font), "od-word-font");
  add(box, od_separator_new());
  d->eb_size = add(box, od_stepper_new(11, 1, 400, (OdStepperCb)on_size, d));
  add(box, od_separator_new());
  d->eb_bold = tog(box, "bold", G_CALLBACK(on_toggle_run), d);
  g_object_set_data(G_OBJECT(d->eb_bold), "od-kind", GINT_TO_POINTER(WK_BOLD));
  d->eb_italic = tog(box, "italic", G_CALLBACK(on_toggle_run), d);
  g_object_set_data(G_OBJECT(d->eb_italic), "od-kind", GINT_TO_POINTER(WK_ITALIC));
  d->eb_under = tog(box, "underline", G_CALLBACK(on_toggle_run), d);
  g_object_set_data(G_OBJECT(d->eb_under), "od-kind", GINT_TO_POINTER(WK_UNDERLINE));
  GdkRGBA black = {0, 0, 0, 1};
  d->eb_color = add(box, od_color_button_new("text-color", &black, FALSE, (OdColorCb)on_color, d));
  d->eb_hl = add(box, od_color_button_new("highlight", NULL, TRUE, (OdColorCb)on_highlight, d));
  add(box, wps_text_button(d));
  add(box, od_separator_new());
  btn(box, "link", G_CALLBACK(on_link), d);
  btn(box, "photo", G_CALLBACK(on_image), d);
  add(box, table_button(d));
  d->eb_table = btn(box, "table", G_CALLBACK(on_table), d);
  btn(box, "page-break", G_CALLBACK(on_pagebreak), d);
  btn(box, "superscript", G_CALLBACK(on_note), d);
  add(box, od_separator_new());
  static const char *al[] = {"align-left", "align-center", "align-right", "align-justified"};
  for (int i = 0; i < 4; i++) {
    d->eb_align[i] = tog(box, al[i], G_CALLBACK(on_align), d);
    g_object_set_data(G_OBJECT(d->eb_align[i]), "od-jc", GINT_TO_POINTER(i));
  }
  add(box, wps_spacing_button(d));
  add(box, od_separator_new());
  d->eb_bul = tog(box, "list", G_CALLBACK(on_list), d);
  d->eb_num = tog(box, "list-numbers", G_CALLBACK(on_list), d);
  GtkWidget *dec = btn(box, "indent-decrease", G_CALLBACK(on_indent), d);
  g_object_set_data(G_OBJECT(dec), "od-dir", GINT_TO_POINTER(-1));
  GtkWidget *inc = btn(box, "indent-increase", G_CALLBACK(on_indent), d);
  g_object_set_data(G_OBJECT(inc), "od-dir", GINT_TO_POINTER(1));
  add(box, od_separator_new());
  btn(box, "clear-formatting", G_CALLBACK(on_clear), d);
  gtk_widget_show_all(box);

  gtk_widget_set_no_show_all(d->eb_table, TRUE);
  gtk_widget_hide(d->eb_table);
  web_sync(d);
  return box;
}

gboolean web_key(WDoc *d, GdkEventKey *e) {
  if (!d->view || !gtk_widget_has_focus(d->view)) return FALSE;
  guint mods = e->state & gtk_accelerator_get_default_mod_mask();
  if (!(mods & GDK_CONTROL_MASK)) return FALSE;
  guint kv = e->keyval;
  GdkKeymap *km = gdk_keymap_get_for_display(gtk_widget_get_display(d->view));
  guint latin;
  if (gdk_keymap_translate_keyboard_state(km, e->hardware_keycode, e->state & ~GDK_SHIFT_MASK, 0, &latin, NULL, NULL, NULL))
    kv = latin;
  kv = gdk_keyval_to_lower(kv);
  gboolean shift = (mods & GDK_SHIFT_MASK) != 0, alt = (mods & GDK_MOD1_MASK) != 0;
  if (!shift && !alt) {
    switch (kv) {
    case GDK_KEY_c: we_copy(d, FALSE); return TRUE;
    case GDK_KEY_a: {
      GtkTextBuffer *b = we_buffer(d);
      GtkTextIter s, z;
      gtk_text_buffer_get_start_iter(b, &s);
      gtk_text_buffer_get_iter_at_offset(b, &z, gtk_text_buffer_get_char_count(b) - 1);
      d->csel.t = NULL;
      d->osel = NULL;
      gtk_text_buffer_select_range(b, &z, &s);
      gtk_widget_queue_draw(d->view);
      return TRUE;
    }
    }
  }
  if (!d->editing) return FALSE;
  if (!shift && !alt) {
    switch (kv) {
    case GDK_KEY_x: we_copy(d, TRUE); return TRUE;
    case GDK_KEY_v: we_paste(d); return TRUE;
    case GDK_KEY_z: wu_undo(d); return TRUE;
    case GDK_KEY_y: wu_redo(d); return TRUE;
    case GDK_KEY_b: toggle_run(d, WK_BOLD); return TRUE;
    case GDK_KEY_i: toggle_run(d, WK_ITALIC); return TRUE;
    case GDK_KEY_u: toggle_run(d, WK_UNDERLINE); return TRUE;
    case GDK_KEY_k: we_insert_link(d); return TRUE;
    case GDK_KEY_backslash: we_clear_format(d); web_sync(d); return TRUE;
    case GDK_KEY_bracketright: we_indent(d, 1); return TRUE;
    case GDK_KEY_bracketleft: we_indent(d, -1); return TRUE;
    case GDK_KEY_period: valign(d, 1); return TRUE;
    }
  }
  if (shift && !alt) {
    switch (kv) {
    case GDK_KEY_z: wu_redo(d); return TRUE;
    case GDK_KEY_7: we_toggle_list(d, FALSE); return TRUE;
    case GDK_KEY_8: we_toggle_list(d, TRUE); return TRUE;
    case GDK_KEY_x: toggle_run(d, WK_STRIKE); return TRUE;
    case GDK_KEY_period: valign(d, 2); return TRUE;
    case GDK_KEY_l: we_set_align(d, 0); return TRUE;
    case GDK_KEY_e: wr_show(d, WR_VIEW_ALL); wr_set(d, !d->track); return TRUE;
    case GDK_KEY_r: we_set_align(d, 2); return TRUE;
    case GDK_KEY_j: we_set_align(d, 3); return TRUE;
    }
  }
  if (shift && kv == GDK_KEY_v) { we_paste(d); return TRUE; }
  if (alt && !shift) {
    if (kv == GDK_KEY_m) { wc_add(d); return TRUE; }
    if (kv == GDK_KEY_f || kv == GDK_KEY_d) { we_insert_note(d, kv == GDK_KEY_d); return TRUE; }
    if (kv >= GDK_KEY_0 && kv <= GDK_KEY_3) { apply_style(d, kv == GDK_KEY_0 ? 0 : kv - GDK_KEY_0 + 1); return TRUE; }
  }
  return FALSE;
}

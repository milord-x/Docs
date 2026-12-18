#include "sheetsetup.h"
#include "print.h"
#include "settings.h"
#include "theme.h"
#include <math.h>
#include <string.h>

static ShGrid *G(Sheet *s) { return sh_doc_grid(s); }

static gboolean ready(Sheet *s) {
  if (!s->doc->editing) return FALSE;
  sh_doc_commit(s);
  return TRUE;
}

static void begin(Sheet *s) { sh_undo_begin(s->hist, s->sheet, sh_grid_get_range(G(s))); }

static void finish(Sheet *s) {
  if (sh_undo_end(s->hist)) sh_doc_after(s);
}

static void css(void) {
  od_css_add(".sh-setup-name { color: #929292; font-size: 13px; font-weight: 600; }"
             ".sh-setup-unit { color: #929292; }"
             ".sh-setup-switch { font-size: 14px; }");
}

static GtkWidget *field(GtkWidget *form, const char *name, GtkWidget *w) {
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6), *l = gtk_label_new(name);
  od_css(l, "sh-setup-name");
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_box_pack_start(GTK_BOX(v), l, FALSE, FALSE, 0);
  gtk_widget_set_halign(w, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(v), w, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(form), v, FALSE, FALSE, 0);
  return v;
}

static GtkWidget *segment(const char *const *names, int n, int active, OdSegCb cb, gpointer data) {
  const char **all = g_new0(const char *, n + 2);
  for (int i = 0; i < n; i++) all[i] = names[i];
  all[n] = "";
  GtkWidget *seg = od_segment_new(all, n + 1, active < 0 ? n : active, cb, data);
  g_free(all);
  GList *k = gtk_container_get_children(GTK_CONTAINER(seg));
  GtkWidget *other = g_list_last(k)->data;
  gtk_widget_set_no_show_all(other, TRUE);
  gtk_widget_hide(other);
  g_list_free(k);
  return seg;
}

static void seg_pick(GtkWidget *seg, int i) {
  GList *k = gtk_container_get_children(GTK_CONTAINER(seg));
  GtkWidget *b = g_list_nth_data(k, i);
  if (b) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE);
  g_list_free(k);
}

static const int paper_sizes[] = {SH_PAPER_A4, SH_PAPER_A3, SH_PAPER_A5, SH_PAPER_LETTER, SH_PAPER_LEGAL};
enum { SC_100, SC_WIDTH, SC_HEIGHT, SC_PAGE, SC_N };
static const char *const scale_names[SC_N] = {N_("Обычный (100 %)"), N_("По ширине страницы"), N_("По высоте страницы"), N_("Уместить на странице")};

typedef struct {
  Sheet *s;
  ShSheet *sh;
  GtkWidget *pop, *orient, *paper, *preset, *ent[4], *scale, *percent, *grid, *center, *repeat, *repeat_note;
  gboolean busy;
} PS;

static int default_size(void) {
  const char *d = gtk_paper_size_get_default();
  return d && g_str_has_prefix(d, "na_letter") ? SH_PAPER_LETTER : SH_PAPER_A4;
}

static ShPaper effective(ShSheet *sh) {
  ShPaper p = sh->paper;
  if (!p.orient) p.orient = SH_ORIENT_PORTRAIT;
  if (!p.size) p.size = default_size();
  if (!p.has_margins) { sh_paper_margins(0, p.margin); p.has_margins = TRUE; }
  if (p.scale <= 0) p.scale = 1;
  return p;
}

static void apply(PS *p, const ShPaper *n) {
  Sheet *s = p->s;
  if (!ready(s) || s->sheet != p->sh) return;
  begin(s);
  sh_edit_paper(s->hist, p->sh, n);
  finish(s);
}

static char *cm_text(double inches) {
  char t[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(t, sizeof t, "%.2f", inches * 2.54);
  char *e = t + strlen(t);
  while (e > t && e[-1] == '0') *--e = 0;
  if (e > t && e[-1] == '.') *--e = 0;
  for (char *q = t; *q; q++) if (*q == '.') *q = od_decimal_point();
  return g_strdup(t);
}

static int scale_kind(const ShPaper *p) {
  if (!p->fit) return p->scale <= 0 || fabs(p->scale - 1) < .005 ? SC_100 : -1;
  if (p->fit_w == 1 && p->fit_h == 0) return SC_WIDTH;
  if (p->fit_w == 0 && p->fit_h == 1) return SC_HEIGHT;
  if (p->fit_w == 1 && p->fit_h == 1) return SC_PAGE;
  return -1;
}

static void ps_fill(PS *p) {
  ShPaper e = effective(p->sh);
  p->busy = TRUE;
  seg_pick(p->orient, e.orient == SH_ORIENT_LANDSCAPE);
  int k = G_N_ELEMENTS(paper_sizes);
  for (guint i = 0; i < G_N_ELEMENTS(paper_sizes); i++) if (paper_sizes[i] == e.size) k = i;
  seg_pick(p->paper, k);
  int m = sh_paper_margin_preset(&e);
  seg_pick(p->preset, m < 0 ? 3 : m);
  static const int order[4] = {SH_M_TOP, SH_M_BOTTOM, SH_M_LEFT, SH_M_RIGHT};
  for (int i = 0; i < 4; i++) { char *t = cm_text(e.margin[order[i]]); gtk_entry_set_text(GTK_ENTRY(p->ent[i]), t); g_free(t); }
  int sc = scale_kind(&e);
  if (sc >= 0) od_dropdown_set_active(p->scale, sc);
  else if (e.fit) {
    char *t = g_strdup_printf(_("Страниц: %d × %d"), e.fit_w, e.fit_h);
    od_dropdown_set_text(p->scale, t);
    g_free(t);
  } else {
    char *t = g_strdup_printf("%d %%", (int)lround(e.scale * 100));
    od_dropdown_set_text(p->scale, t);
    g_free(t);
  }
  od_stepper_set_value(p->percent, e.fit ? 100 : lround(e.scale * 100));
  gtk_widget_set_sensitive(p->percent, !e.fit);
  od_switch_set(p->grid, e.grid);
  od_switch_set(p->center, e.hcenter);
  int tr[2], tc[2];
  sh_print_titles(p->s->book, p->sh, tr, tc);
  gboolean on = tr[0] >= 0 || tc[0] >= 0, can = on || p->sh->freeze_rows || p->sh->freeze_cols;
  od_switch_set(p->repeat, on);
  gtk_widget_set_sensitive(p->repeat, can);
  gtk_widget_set_visible(p->repeat_note, !can);
  p->busy = FALSE;
}

static void ps_orient(int i, gpointer data) {
  PS *p = data;
  if (p->busy || i > 1) return;
  ShPaper n = effective(p->sh);
  n.orient = i ? SH_ORIENT_LANDSCAPE : SH_ORIENT_PORTRAIT;
  apply(p, &n);
  ps_fill(p);
}

static void ps_paper(int i, gpointer data) {
  PS *p = data;
  if (p->busy || i >= (int)G_N_ELEMENTS(paper_sizes)) return;
  ShPaper n = effective(p->sh);
  n.size = paper_sizes[i];
  apply(p, &n);
  ps_fill(p);
}

static void ps_preset(int i, gpointer data) {
  PS *p = data;
  if (p->busy || i > 2) return;
  ShPaper n = effective(p->sh);
  sh_paper_margins(i, n.margin);
  apply(p, &n);
  ps_fill(p);
}

static void ps_typed(PS *p) {
  if (p->busy) return;
  static const int order[4] = {SH_M_TOP, SH_M_BOTTOM, SH_M_LEFT, SH_M_RIGHT};
  ShPaper n = effective(p->sh);
  for (int i = 0; i < 4; i++) {
    char *t = g_strdup(gtk_entry_get_text(GTK_ENTRY(p->ent[i]))), *e;
    for (char *q = t; *q; q++) if (*q == ',') *q = '.';
    double x = g_ascii_strtod(g_strstrip(t), &e);
    gboolean ok = e != t && !*e && x >= 0 && x <= 10;
    g_free(t);
    if (!ok) { ps_fill(p); return; }
    n.margin[order[i]] = round(x / 2.54 * 1000) / 1000;
  }
  double w, h;
  if (!sh_paper_mm(n.size, &w, &h)) { w = 210; h = 297; }
  if (n.orient == SH_ORIENT_LANDSCAPE) { double t = w; w = h; h = t; }
  if ((n.margin[SH_M_LEFT] + n.margin[SH_M_RIGHT]) * 25.4 > w * .8 || (n.margin[SH_M_TOP] + n.margin[SH_M_BOTTOM]) * 25.4 > h * .8) {
    od_toast(p->pop, _("Поля слишком большие для этой страницы"));
    ps_fill(p);
    return;
  }
  apply(p, &n);
  ps_fill(p);
}

static void ps_activate(GtkWidget *e, PS *p) { ps_typed(p); }
static gboolean ps_focus_out(GtkWidget *e, GdkEvent *ev, PS *p) { ps_typed(p); return FALSE; }

static void ps_scale(GtkWidget *dd, int i, gpointer data) {
  PS *p = data;
  if (p->busy) return;
  ShPaper n = effective(p->sh);
  n.fit = i != SC_100;
  n.fit_w = i == SC_WIDTH || i == SC_PAGE;
  n.fit_h = i == SC_HEIGHT || i == SC_PAGE;
  if (i == SC_100) n.scale = 1;
  apply(p, &n);
  ps_fill(p);
}

static void ps_percent(GtkWidget *st, double v, gpointer data) {
  PS *p = data;
  if (p->busy) return;
  ShPaper n = effective(p->sh);
  n.fit = FALSE;
  n.scale = CLAMP(v, 10, 400) / 100.0;
  apply(p, &n);
  ps_fill(p);
}

static void ps_grid(GtkWidget *sw, gboolean on, gpointer data) {
  PS *p = data;
  if (p->busy) return;
  ShPaper n = effective(p->sh);
  n.grid = on;
  apply(p, &n);
}

static void ps_center(GtkWidget *sw, gboolean on, gpointer data) {
  PS *p = data;
  if (p->busy) return;
  ShPaper n = effective(p->sh);
  n.hcenter = on;
  apply(p, &n);
}

static void ps_repeat(GtkWidget *sw, gboolean on, gpointer data) {
  PS *p = data;
  Sheet *s = p->s;
  if (p->busy || !ready(s) || s->sheet != p->sh) return;
  ShSheet *sh = p->sh;
  ShPaper n = effective(sh);
  begin(s);
  sh_edit_paper(s->hist, sh, &n);
  if (on) sh_edit_titles(s->hist, sh, sh->freeze_rows ? 0 : -1, sh->freeze_rows - 1, sh->freeze_cols ? 0 : -1, sh->freeze_cols - 1);
  else sh_edit_titles(s->hist, sh, -1, -1, -1, -1);
  finish(s);
  ps_fill(p);
}

static GtkWidget *switch_row(GtkWidget *form, const char *text, GtkWidget **sw, void (*cb)(GtkWidget *, gboolean, gpointer), PS *p) {
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *l = gtk_label_new(text);
  od_css(l, "sh-setup-switch");
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  *sw = od_switch_new(FALSE, cb, p);
  gtk_widget_set_valign(*sw, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(h), l, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(h), *sw, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(form), h, FALSE, FALSE, 0);
  return h;
}

static void ps_closed(GtkWidget *pop, Sheet *s) { if (s->grid && gtk_widget_get_mapped(s->grid)) gtk_widget_grab_focus(s->grid); }

static void page_open(GtkWidget *b, Sheet *s) {
  if (!ready(s)) return;
  css();
  PS *p = g_new0(PS, 1);
  p->s = s;
  p->sh = s->sheet;
  GtkWidget *pop = p->pop = od_popover_new(b);
  od_popover_once(pop);
  g_object_set_data_full(G_OBJECT(pop), "sh-ps", p, g_free);
  g_signal_connect(pop, "closed", G_CALLBACK(ps_closed), s);
  GtkWidget *form = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
  g_object_set(form, "margin-start", 14, "margin-end", 14, "margin-top", 12, "margin-bottom", 14, NULL);
  const char *ori[] = {_("Книжная"), _("Альбомная")};
  p->orient = segment(ori, 2, 0, ps_orient, p);
  field(form, _("Ориентация"), p->orient);
  const char *pn[G_N_ELEMENTS(paper_sizes)];
  for (guint i = 0; i < G_N_ELEMENTS(paper_sizes); i++) pn[i] = sh_paper_name(paper_sizes[i]);
  p->paper = segment(pn, G_N_ELEMENTS(paper_sizes), 0, ps_paper, p);
  field(form, _("Размер бумаги"), p->paper);
  GtkWidget *mbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  const char *mn[] = {_("Обычные"), _("Узкие"), _("Широкие")};
  p->preset = segment(mn, 3, 0, ps_preset, p);
  gtk_box_pack_start(GTK_BOX(mbox), p->preset, FALSE, FALSE, 0);
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
  const char *side[] = {_("Верхнее"), _("Нижнее"), _("Левое"), _("Правое")};
  for (int i = 0; i < 4; i++) {
    GtkWidget *l = gtk_label_new(side[i]), *u = gtk_label_new(_("см"));
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    od_css(u, "sh-setup-unit");
    p->ent[i] = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(p->ent[i]), 5);
    gtk_entry_set_max_width_chars(GTK_ENTRY(p->ent[i]), 5);
    gtk_entry_set_alignment(GTK_ENTRY(p->ent[i]), 1);
    g_signal_connect(p->ent[i], "activate", G_CALLBACK(ps_activate), p);
    g_signal_connect(p->ent[i], "focus-out-event", G_CALLBACK(ps_focus_out), p);
    int col = (i % 2) * 4, row = i / 2;
    gtk_grid_attach(GTK_GRID(grid), l, col, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), p->ent[i], col + 1, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), u, col + 2, row, 1, 1);
    if (i % 2 == 0) { GtkWidget *gap = gtk_label_new(""); gtk_widget_set_size_request(gap, 10, -1); gtk_grid_attach(GTK_GRID(grid), gap, 3, row, 1, 1); }
  }
  gtk_box_pack_start(GTK_BOX(mbox), grid, FALSE, FALSE, 0);
  field(form, _("Поля"), mbox);
  GtkWidget *sbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  const char *sn[SC_N];
  for (int i = 0; i < SC_N; i++) sn[i] = _(scale_names[i]);
  p->scale = od_dropdown_new(sn, SC_N, 0, ps_scale, p);
  gtk_widget_set_size_request(p->scale, 210, -1);
  p->percent = od_stepper_new(100, 10, 400, ps_percent, p);
  gtk_widget_set_valign(p->percent, GTK_ALIGN_CENTER);
  GtkWidget *pc = gtk_label_new("%");
  od_css(pc, "sh-setup-unit");
  gtk_box_pack_start(GTK_BOX(sbox), p->scale, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(sbox), p->percent, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(sbox), pc, FALSE, FALSE, 0);
  field(form, _("Масштаб"), sbox);
  GtkWidget *opts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  switch_row(opts, _("Линии сетки"), &p->grid, ps_grid, p);
  switch_row(opts, _("По центру страницы"), &p->center, ps_center, p);
  switch_row(opts, _("Повторять закреплённые строки и столбцы"), &p->repeat, ps_repeat, p);
  p->repeat_note = gtk_label_new(_("Закрепите строки заголовка кнопкой с булавкой, и они будут печататься на каждой странице."));
  od_css(p->repeat_note, "sh-setup-unit");
  gtk_label_set_line_wrap(GTK_LABEL(p->repeat_note), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(p->repeat_note), 40);
  gtk_label_set_xalign(GTK_LABEL(p->repeat_note), 0);
  gtk_widget_set_no_show_all(p->repeat_note, TRUE);
  gtk_box_pack_start(GTK_BOX(opts), p->repeat_note, FALSE, FALSE, 0);
  GtkWidget *ov = field(form, _("Печать"), opts);
  gtk_widget_set_halign(opts, GTK_ALIGN_FILL);
  gtk_widget_set_halign(ov, GTK_ALIGN_FILL);
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), form, FALSE, FALSE, 0);
  ps_fill(p);
  gtk_widget_show_all(od_popover_box(pop));
  ps_fill(p);
  gtk_popover_popup(GTK_POPOVER(pop));
}

GtkWidget *sh_setup_page_button(Sheet *s) {
  GtkWidget *b = od_button_new("file-settings", OD_ICON_EDIT);
  g_signal_connect(b, "clicked", G_CALLBACK(page_open), s);
  return b;
}

typedef struct { Sheet *s; ShStyleProp prop; int v; } Pick;

static void pick_do(GtkWidget *w, Pick *k) {
  Sheet *s = k->s;
  if (!ready(s)) return;
  ShStyleVal v = {.ival = k->v};
  begin(s);
  sh_edit_style(s->hist, s->sheet, sh_grid_get_range(G(s)), k->prop, v);
  finish(s);
  gtk_widget_grab_focus(s->grid);
}

static void pick_row(Sheet *s, GtkWidget *pop, const char *icon, const char *label, ShStyleProp prop, int v, gboolean on) {
  Pick *k = g_new0(Pick, 1);
  k->s = s; k->prop = prop; k->v = v;
  GtkWidget *r = od_menu_row_new(icon, label, NULL);
  g_object_set_data_full(G_OBJECT(r), "sh-pick", k, g_free);
  if (on) gtk_style_context_add_class(gtk_widget_get_style_context(r), "od-current");
  od_popover_add_row(pop, r, G_CALLBACK(pick_do), k);
}

static void align_open(GtkWidget *b, Sheet *s) {
  if (!ready(s)) return;
  int r, c;
  sh_grid_get_cursor(G(s), &r, &c);
  const ShStyle *st = sh_book_get_style(s->book, sh_style_at(s->sheet, r, c));
  GtkWidget *pop = od_popover_new(b);
  od_popover_once(pop);
  g_signal_connect(pop, "closed", G_CALLBACK(ps_closed), s);
  pick_row(s, pop, "layout-align-top", _("По верхнему краю"), SH_SET_VALIGN, SH_VA_TOP, st->valign == SH_VA_TOP);
  pick_row(s, pop, "layout-align-middle", _("По середине"), SH_SET_VALIGN, SH_VA_CENTER, st->valign == SH_VA_CENTER);
  pick_row(s, pop, "layout-align-bottom", _("По нижнему краю"), SH_SET_VALIGN, SH_VA_BOTTOM, st->valign == SH_VA_BOTTOM);
  od_popover_add_separator(pop);
  static const struct { const char *icon, *name; int v; } turns[] = {
    {"arrow-right", N_("Без поворота"), 0}, {"arrow-up-right", N_("Наклон вверх"), 45}, {"arrow-down-right", N_("Наклон вниз"), 135},
    {"arrows-vertical", N_("Вертикально"), 255}, {"arrow-up", N_("Повернуть вверх"), 90}, {"arrow-down", N_("Повернуть вниз"), 180}};
  for (guint i = 0; i < G_N_ELEMENTS(turns); i++)
    pick_row(s, pop, turns[i].icon, _(turns[i].name), SH_SET_ROTATION, turns[i].v, st->rotation == turns[i].v);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
}

GtkWidget *sh_setup_align_button(Sheet *s) {
  GtkWidget *b = od_button_new("layout-align-middle", OD_ICON_EDIT);
  g_signal_connect(b, "clicked", G_CALLBACK(align_open), s);
  return b;
}

static int border_style = SH_B_THIN;
static guint32 border_color;
static const int pen_styles[] = {SH_B_THIN, SH_B_MEDIUM, SH_B_THICK, SH_B_DASHED, SH_B_DOTTED, SH_B_DOUBLE};
static const char *const pen_names[] = {N_("Тонкая"), N_("Средняя"), N_("Толстая"), N_("Штрихи"), N_("Точки"), N_("Двойная")};

typedef struct { Sheet *s; ShBorderWhere where; GtkWidget *pop; } Edge;

static void edge_do(GtkWidget *w, Edge *e) {
  Sheet *s = e->s;
  if (!ready(s)) return;
  begin(s);
  sh_edit_borders(s->hist, s->sheet, sh_grid_get_range(G(s)), e->where, border_style, border_color);
  finish(s);
  gtk_popover_popdown(GTK_POPOVER(e->pop));
}

static void pen_pick(GtkWidget *dd, int i, gpointer data) { border_style = pen_styles[CLAMP(i, 0, (int)G_N_ELEMENTS(pen_styles) - 1)]; }

static void pen_color(GtkWidget *b, const GdkRGBA *c, gpointer data) {
  guint32 u = c ? SH_RGB(((guint32)lround(c->red * 255) << 16) | ((guint32)lround(c->green * 255) << 8) | (guint32)lround(c->blue * 255)) : 0;
  border_color = u == SH_RGB(0) ? 0 : u;
}

static void border_open(GtkWidget *b, Sheet *s) {
  if (!ready(s)) return;
  css();
  GtkWidget *pop = od_popover_new(b);
  od_popover_once(pop);
  g_signal_connect(pop, "closed", G_CALLBACK(ps_closed), s);
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  g_object_set(box, "margin-start", 10, "margin-end", 10, "margin-top", 10, "margin-bottom", 12, NULL);
  static const struct { const char *icon; ShBorderWhere where; } edges[] = {
    {"border-all", SH_BORDER_ALL}, {"border-inner", SH_BORDER_INNER}, {"border-horizontal", SH_BORDER_HORIZONTAL}, {"border-vertical", SH_BORDER_VERTICAL},
    {"border-outer", SH_BORDER_OUTER}, {"border-left", SH_BORDER_LEFT}, {"border-top", SH_BORDER_TOP}, {"border-right", SH_BORDER_RIGHT},
    {"border-bottom", SH_BORDER_BOTTOM}, {"border-none", SH_BORDER_CLEAR}};
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 2);
  for (guint i = 0; i < G_N_ELEMENTS(edges); i++) {
    GtkWidget *e = od_button_new(edges[i].icon, OD_ICON_EDIT);
    Edge *d = g_new0(Edge, 1);
    d->s = s; d->where = edges[i].where; d->pop = pop;
    g_object_set_data_full(G_OBJECT(e), "sh-edge", d, g_free);
    g_signal_connect(e, "clicked", G_CALLBACK(edge_do), d);
    gtk_grid_attach(GTK_GRID(grid), e, i % 5, i / 5, 1, 1);
  }
  gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
  GtkWidget *pen = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  const char *pn[G_N_ELEMENTS(pen_names)];
  int at = 0;
  for (guint i = 0; i < G_N_ELEMENTS(pen_names); i++) { pn[i] = _(pen_names[i]); if (pen_styles[i] == border_style) at = i; }
  GtkWidget *dd = od_dropdown_new(pn, G_N_ELEMENTS(pen_names), at, pen_pick, s);
  gtk_widget_set_size_request(dd, 120, -1);
  GdkRGBA now = {((border_color >> 16) & 255) / 255.0, ((border_color >> 8) & 255) / 255.0, (border_color & 255) / 255.0, 1};
  GtkWidget *col = od_color_button_new("brush", &now, FALSE, pen_color, s);
  gtk_box_pack_start(GTK_BOX(pen), dd, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(pen), col, FALSE, FALSE, 0);
  field(box, _("Линия"), pen);
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), box, FALSE, FALSE, 0);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
}

GtkWidget *sh_setup_border_button(Sheet *s) {
  GtkWidget *b = od_button_new("border-all", OD_ICON_EDIT);
  g_signal_connect(b, "clicked", G_CALLBACK(border_open), s);
  return b;
}

void sh_setup_merge(Sheet *s) {
  if (!ready(s)) return;
  ShRange g = sh_grid_get_range(G(s));
  gboolean any = FALSE;
  for (guint i = 0; i < s->sheet->merges->len && !any; i++) {
    const ShRange *m = &g_array_index(s->sheet->merges, ShRange, i);
    any = m->r1 <= g.r2 && m->r2 >= g.r1 && m->c1 <= g.c2 && m->c2 >= g.c1;
  }
  if (!any && g.r1 == g.r2 && g.c1 == g.c2) { od_toast(s->grid, _("Выделите несколько ячеек, чтобы объединить их")); return; }
  g = sh_range_clamp_used(s->sheet, g);
  if (!any && sh_merge_loses(s->sheet, g)) {
    const char *labels[] = {_("Объединить"), _("Отмена")};
    if (od_confirm(s->grid, _("Объединить ячейки?"), _("Останется только значение из левой верхней ячейки, остальные будут удалены."), labels, 2) != 0) return;
  }
  begin(s);
  gboolean ok = sh_edit_merge(s->hist, s->sheet, g, !any);
  finish(s);
  if (!ok && !any) od_toast(s->grid, _("Эти ячейки нельзя объединить: в них таблица или формула массива"));
  if (ok && !any) sh_grid_select_range(G(s), g.r1, g.c1, g.r2, g.c2);
  gtk_widget_grab_focus(s->grid);
}

static void on_merge(GtkWidget *b, Sheet *s) { sh_setup_merge(s); }

GtkWidget *sh_setup_merge_button(Sheet *s) {
  GtkWidget *b = od_button_new("arrow-autofit-content", OD_ICON_EDIT);
  g_signal_connect(b, "clicked", G_CALLBACK(on_merge), s);
  return b;
}

static gboolean any_hidden(ShSheet *sh, gboolean rows, int a, int b) {
  if (rows) {
    for (int r = a; r <= MIN(b, (int)sh->rows->len - 1); r++) if (g_array_index(sh->rows, ShRow, r).hidden) return TRUE;
  } else {
    for (int c = a; c <= MIN(b, (int)sh->cols->len - 1); c++) if (g_array_index(sh->cols, ShCol, c).hidden) return TRUE;
  }
  return FALSE;
}

static void hide(Sheet *s, gboolean rows, gboolean hidden) {
  if (!ready(s)) return;
  ShRange g = sh_grid_get_range(G(s));
  int a = rows ? g.r1 : g.c1, b = rows ? g.r2 : g.c2;
  if (!hidden) { a = MAX(a - 1, 0); b++; }
  if (hidden && a == 0 && b >= (rows ? SH_MAX_ROWS : SH_MAX_COLS) - 1) return;
  begin(s);
  sh_edit_hide(s->hist, s->sheet, rows, a, b, hidden);
  finish(s);
  gtk_widget_grab_focus(s->grid);
}

static void ctx_hide_rows(GtkWidget *w, Sheet *s) { hide(s, TRUE, TRUE); }
static void ctx_hide_cols(GtkWidget *w, Sheet *s) { hide(s, FALSE, TRUE); }
static void ctx_show_rows(GtkWidget *w, Sheet *s) { hide(s, TRUE, FALSE); }
static void ctx_show_cols(GtkWidget *w, Sheet *s) { hide(s, FALSE, FALSE); }

void sh_setup_context(Sheet *s, GtkWidget *pop) {
  ShRange g = sh_grid_get_range(G(s));
  gboolean wr = sh_grid_whole_rows(G(s)), wc = sh_grid_whole_cols(G(s));
  if (wr) od_popover_add_row(pop, od_menu_row_new("eye-off", g.r1 == g.r2 ? _("Скрыть строку") : _("Скрыть строки"), NULL), G_CALLBACK(ctx_hide_rows), s);
  if (wc) od_popover_add_row(pop, od_menu_row_new("eye-off", g.c1 == g.c2 ? _("Скрыть столбец") : _("Скрыть столбцы"), NULL), G_CALLBACK(ctx_hide_cols), s);
  if (any_hidden(s->sheet, TRUE, MAX(g.r1 - 1, 0), g.r2 + 1)) od_popover_add_row(pop, od_menu_row_new("eye", _("Показать скрытые строки"), NULL), G_CALLBACK(ctx_show_rows), s);
  if (any_hidden(s->sheet, FALSE, MAX(g.c1 - 1, 0), g.c2 + 1)) od_popover_add_row(pop, od_menu_row_new("eye", _("Показать скрытые столбцы"), NULL), G_CALLBACK(ctx_show_cols), s);
}

typedef struct { Sheet *s; int index; GtkWidget *pop; } TabMenu;

static ShSheet *tab_sheet(TabMenu *t) { return sh_book_sheet(t->s->book, t->index); }

static void tab_rename(GtkWidget *w, TabMenu *t) {
  Sheet *s = t->s;
  ShSheet *sh = tab_sheet(t);
  if (!sh || !ready(s)) return;
  char *name = od_prompt(s->grid, _("Название листа"), sh->name);
  if (!name) return;
  g_strstrip(name);
  if (*name && strcmp(name, sh->name)) {
    if (!sh_sheet_name_ok(s->book, name, sh)) od_toast(s->grid, sh_book_sheet_index(s->book, name) >= 0 ? _("Лист с таким названием уже есть") : _("Название: до 31 знака, без [ ] : * ? / \\"));
    else {
      begin(s);
      sh_edit_rename_sheet(s->hist, sh, name);
      finish(s);
      sh_doc_sync_tabs(s);
    }
  }
  g_free(name);
}

static void tab_color(GtkWidget *b, const GdkRGBA *c, TabMenu *t) {
  Sheet *s = t->s;
  ShSheet *sh = tab_sheet(t);
  if (!sh || !ready(s)) return;
  guint32 u = c ? SH_RGB(((guint32)lround(c->red * 255) << 16) | ((guint32)lround(c->green * 255) << 8) | (guint32)lround(c->blue * 255)) : 0;
  sh_undo_begin(s->hist, sh, sh_grid_get_range(G(s)));
  sh_edit_tab_color(s->hist, sh, u);
  finish(s);
  sh_doc_sync_tabs(s);
  if (t->pop) gtk_popover_popdown(GTK_POPOVER(t->pop));
}

void sh_setup_tab_menu(Sheet *s, GtkWidget *tab, int index) {
  if (!s->doc->editing || !sh_book_sheet(s->book, index)) return;
  sh_doc_commit(s);
  css();
  ShSheet *sh = sh_book_sheet(s->book, index);
  TabMenu *t = g_new0(TabMenu, 1);
  t->s = s; t->index = index;
  GtkWidget *pop = t->pop = od_popover_new(tab);
  gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_TOP);
  od_popover_once(pop);
  g_object_set_data_full(G_OBJECT(pop), "sh-tab", t, g_free);
  if (s->book->format != SH_FMT_CSV) od_popover_add_row(pop, od_menu_row_new("pencil", _("Переименовать"), NULL), G_CALLBACK(tab_rename), t);
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *l = gtk_label_new(_("Цвет ярлыка"));
  g_object_set(h, "margin-start", 12, "margin-end", 6, "margin-top", 4, "margin-bottom", 4, NULL);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  GdkRGBA now = {((sh->tab_color >> 16) & 255) / 255.0, ((sh->tab_color >> 8) & 255) / 255.0, (sh->tab_color & 255) / 255.0, 1};
  GtkWidget *cb = od_color_button_new("palette", sh->tab_color ? &now : NULL, TRUE, (OdColorCb)tab_color, t);
  gtk_box_pack_start(GTK_BOX(h), l, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(h), cb, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), h, FALSE, FALSE, 0);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
}

void sh_setup_add_sheet(Sheet *s) {
  if (!ready(s) || s->book->format == SH_FMT_CSV) return;
  char *name = NULL;
  for (guint i = s->book->sheets->len + 1; !name || !sh_sheet_name_ok(s->book, name, NULL); i++) {
    g_free(name);
    name = g_strdup_printf(_("Лист%u"), i);
  }
  begin(s);
  ShSheet *sh = sh_edit_add_sheet(s->hist, name);
  g_free(name);
  finish(s);
  sh_doc_sync_tabs(s);
  for (guint i = 0; i < s->book->sheets->len; i++) if (s->book->sheets->pdata[i] == sh) sh_doc_switch(s, i);
  gtk_widget_grab_focus(s->grid);
}

#include "chartui.h"
#include "newchart.h"
#include "theme.h"
#include "settings.h"
#include "i18n.h"
#include <math.h>
#include <string.h>

#define CHART_W 480
#define CHART_H 290
#define CHART_MIME "application/vnd.openxmlformats-officedocument.drawingml.chart+xml"

typedef struct {
  Sheet *s;
  ShSheet *sheet;
  int index;
  ShChartSpec *c;
  guint64 top;
  gboolean loading;
  guint typing;
  GtkWidget *pop, *kind_name, *tiles[SH_CH_N], *title, *range, *swap, *stack, *pal[SH_PALETTES], *head_row, *head_col, *labels, *heads;
} Panel;

static void load_css(void) {
  od_css_add(".sh-chart { padding: 10px 12px 12px 12px; }"
             ".sh-chart .sh-kind { font-weight: 700; font-size: 14px; color: #fff; }"
             ".sh-chart .sh-cap { color: #8a8a8a; font-size: 12px; }"
             ".sh-chart button.sh-tile { background: transparent; background-image: none; border: 1px solid transparent; border-radius: 9px; box-shadow: none; padding: 5px; min-width: 0; min-height: 0; }"
             ".sh-chart button.sh-tile:hover { background: #1c1c1c; }"
             ".sh-chart button.sh-tile:checked { background: #242424; border-color: #6a6a6a; }"
             ".sh-chart button.sh-tile:focus { border-color: #6a6a6a; }"
             ".sh-chart entry { min-height: 32px; border-radius: 8px; }"
             ".sh-chart entry.sh-wrong { border-color: #c0392b; }"
             ".sh-chart .od-segment button { padding: 3px 9px; }");
}

gboolean sh_chart_is(Sheet *s, int i) { return i >= 0 && i < (int)s->sheet->x->objects->len && ((ShObject *)s->sheet->x->objects->pdata[i])->kind == SH_OBJ_CHART; }

static void ink(cairo_t *cr, ShBook *b, int pal, int i, double alpha) {
  guint32 c = sh_chart_color(b, pal, i);
  cairo_set_source_rgba(cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0, alpha);
}

static gboolean tile_draw(GtkWidget *w, cairo_t *cr, Panel *p) {
  int k = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "sh-i")), st = p->c->stack, pal = p->c->palette < 0 ? 0 : p->c->palette;
  ShBook *b = p->s->book;
  double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
  cairo_translate(cr, (W - 34) / 2, (H - 28) / 2);
  static const double v[4][2] = {{11, 7}, {17, 12}, {13, 20}, {22, 15}};
  switch (k) {
  case SH_CH_COLUMN: case SH_CH_BAR:
    for (int i = 0; i < 4; i++)
      for (int j = 0; j < 2; j++) {
        double at = 1.5 + i * 8, len = v[i][j] * (k == SH_CH_BAR ? 1.15 : 1), from = 0, thick = 3;
        if (k == SH_CH_BAR) { at = 1 + i * 7; thick = 2.5; }
        if (st) { double sum = v[i][0] + v[i][1], f = st == SH_STACK_FULL ? 26 / sum : .68; len = v[i][j] * f; from = j ? v[i][0] * f : 0; thick = k == SH_CH_BAR ? 5 : 6; }
        else at += j * thick;
        ink(cr, b, pal, j, 1);
        if (k == SH_CH_BAR) cairo_rectangle(cr, 1 + from, at, len, thick);
        else cairo_rectangle(cr, at, 27 - from - len, thick, len);
        cairo_fill(cr);
      }
    break;
  case SH_CH_LINE: case SH_CH_AREA: {
    static const double y[2][4] = {{19, 9, 14, 4}, {24, 18, 20, 12}};
    for (int j = 0; j < 2; j++) {
      for (int i = 0; i < 4; i++) cairo_line_to(cr, 2 + i * 10, y[j][i]);
      ink(cr, b, pal, j, 1);
      if (k == SH_CH_LINE) { cairo_set_line_width(cr, 2.2); cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); cairo_stroke(cr); }
      else { cairo_line_to(cr, 32, 27); cairo_line_to(cr, 2, 27); cairo_close_path(cr); cairo_fill(cr); }
    }
    break;
  }
  case SH_CH_PIE: case SH_CH_DOUGHNUT: {
    static const double part[4] = {.42, .27, .19, .12};
    double a = -G_PI / 2;
    for (int i = 0; i < 4; i++) {
      double e = a + part[i] * 2 * G_PI;
      ink(cr, b, pal, i, 1);
      if (k == SH_CH_PIE) { cairo_move_to(cr, 17, 14); cairo_arc(cr, 17, 14, 13, a + .05, e - .05); cairo_fill(cr); }
      else { cairo_set_line_width(cr, 6); cairo_arc(cr, 17, 14, 10, a + .07, e - .07); cairo_stroke(cr); }
      a = e;
    }
    break;
  }
  default: {
    static const double d[][3] = {{5, 22, 0}, {10, 17, 0}, {15, 18, 0}, {20, 10, 0}, {28, 5, 0}, {7, 12, 1}, {17, 25, 1}, {24, 18, 1}, {30, 14, 1}};
    for (guint i = 0; i < G_N_ELEMENTS(d); i++) { ink(cr, b, pal, (int)d[i][2], 1); cairo_arc(cr, d[i][0], d[i][1], 2.3, 0, 2 * G_PI); cairo_fill(cr); }
  }
  }
  return FALSE;
}

static gboolean pal_draw(GtkWidget *w, cairo_t *cr, Panel *p) {
  int k = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "sh-i"));
  double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
  cairo_translate(cr, (W - 36) / 2, (H - 16) / 2);
  cairo_new_sub_path(cr);
  cairo_arc(cr, 5, 5, 5, G_PI, 1.5 * G_PI); cairo_arc(cr, 31, 5, 5, 1.5 * G_PI, 0);
  cairo_arc(cr, 31, 11, 5, 0, .5 * G_PI); cairo_arc(cr, 5, 11, 5, .5 * G_PI, G_PI);
  cairo_close_path(cr);
  cairo_clip(cr);
  for (int i = 0; i < 4; i++) { ink(cr, p->s->book, k, i, 1); cairo_rectangle(cr, i * 9, 0, 9, 16); cairo_fill(cr); }
  return FALSE;
}

static ShObject *object_of(Panel *p) { return p->s->sheet == p->sheet && sh_chart_is(p->s, p->index) ? p->sheet->x->objects->pdata[p->index] : NULL; }

static void apply(Panel *p) {
  Sheet *s = p->s;
  ShObject *o = object_of(p);
  if (p->loading || !o || !s->doc->editing) return;
  gboolean into = p->top && sh_history_top(s->hist) == p->top;
  if (!into) {
    sh_undo_begin(s->hist, s->sheet, sh_grid_get_range(sh_doc_grid(s)));
    sh_undo_extras(s->hist, s->sheet);
    s->sheet->dirty = TRUE;
    o = object_of(p);
  }
  GBytes *b = sh_chart_xml(s->book, p->sheet, p->c);
  ShMedia *m = sh_media_new(b, CHART_MIME);
  g_bytes_unref(b);
  m->part = g_strdup(o->media ? o->media->part : NULL);
  m->edited = o->index >= 0;
  sh_media_unref(o->media);
  o->media = m;
  if (!into && sh_undo_end(s->hist)) p->top = sh_history_top(s->hist);
  sh_doc_changed(s);
}

static void panel_sync(Panel *p);

static void on_kind(GtkToggleButton *b, Panel *p) {
  if (p->loading) return;
  ShChartKind k = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "sh-i"));
  p->c->kind = k;
  if (k == SH_CH_PIE || k == SH_CH_DOUGHNUT || k == SH_CH_LINE || k == SH_CH_SCATTER) p->c->stack = SH_STACK_NO;
  if ((k == SH_CH_PIE || k == SH_CH_DOUGHNUT) && !p->c->legend) p->c->legend = 'r';
  if (p->c->has_range) sh_chart_series(p->s->book, p->c);
  panel_sync(p);
  apply(p);
}

static void on_stack(int i, gpointer d) { Panel *p = d; if (!p->loading) { p->c->stack = i; gtk_widget_queue_draw(p->pop); apply(p); } }
static void on_legend(int i, gpointer d) { Panel *p = d; if (!p->loading) { p->c->legend = "\0brt"[i]; apply(p); } }

static void on_palette(GtkToggleButton *b, Panel *p) {
  if (p->loading) return;
  p->c->palette = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "sh-i"));
  for (guint i = 0; i < p->c->ser->len; i++) ((ShChartSer *)p->c->ser->pdata[i])->color = sh_chart_color(p->s->book, p->c->palette, i);
  panel_sync(p);
  apply(p);
}

static void on_check(GtkToggleButton *b, Panel *p) {
  if (p->loading) return;
  ShChartSpec *c = p->c;
  gboolean on = gtk_toggle_button_get_active(b), row = c->head_row, col = c->head_col;
  if (GTK_WIDGET(b) == p->labels) { c->labels = on; apply(p); return; }
  if (GTK_WIDGET(b) == p->head_row) c->head_row = on; else c->head_col = on;
  if (!sh_chart_series(p->s->book, c)) { c->head_row = row; c->head_col = col; }
  panel_sync(p);
  apply(p);
}

static void on_swap(GtkWidget *b, Panel *p) {
  p->c->by_rows = !p->c->by_rows;
  if (!sh_chart_series(p->s->book, p->c)) { p->c->by_rows = !p->c->by_rows; return; }
  apply(p);
}

static gboolean title_now(gpointer d) {
  Panel *p = d;
  p->typing = 0;
  const char *t = gtk_entry_get_text(GTK_ENTRY(p->title));
  if (g_strcmp0(p->c->title ? p->c->title : "", t)) {
    g_free(p->c->title);
    p->c->title = *t ? g_strdup(t) : NULL;
    apply(p);
  }
  return G_SOURCE_REMOVE;
}

static void on_title(GtkEditable *e, Panel *p) {
  if (p->loading) return;
  if (p->typing) g_source_remove(p->typing);
  p->typing = g_timeout_add(150, title_now, p);
}

static char *range_text(Panel *p) {
  if (!p->c->has_range) return g_strdup("");
  char *q = sh_sheet_quoted(p->c->sheet->name), a[8], z[8];
  sh_col_name(p->c->range.c1, a); sh_col_name(p->c->range.c2, z);
  char *t = g_strdup_printf("%s!%s%d:%s%d", q, a, p->c->range.r1 + 1, z, p->c->range.r2 + 1);
  g_free(q);
  return t;
}

static void range_wrong(Panel *p, gboolean on) {
  GtkStyleContext *c = gtk_widget_get_style_context(p->range);
  if (on) gtk_style_context_add_class(c, "sh-wrong"); else gtk_style_context_remove_class(c, "sh-wrong");
}

static void on_range(GtkEntry *e, Panel *p) {
  if (p->loading) return;
  char *t = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(p->range)))), *now = range_text(p);
  gboolean ok = TRUE;
  if (*t && strcmp(t, now)) {
    GArray *a = g_array_new(FALSE, FALSE, sizeof(ShArea));
    ok = sh_ref_areas(p->s->book, p->sheet, *t == '=' ? t + 1 : t, a) && a->len == 1 && sh_book_ensure_loaded(p->s->book, g_array_index(a, ShArea, 0).sheet, NULL) &&
         sh_chart_use(p->s->book, p->c, g_array_index(a, ShArea, 0).sheet, g_array_index(a, ShArea, 0).range);
    g_array_free(a, TRUE);
    if (ok) { panel_sync(p); apply(p); }
  } else if (!*t) panel_sync(p);
  range_wrong(p, !ok);
  g_free(t); g_free(now);
}
static gboolean on_range_out(GtkWidget *w, GdkEvent *e, Panel *p) { on_range(NULL, p); return FALSE; }

static void remove_chart(GtkWidget *b, Panel *p) {
  Sheet *s = p->s;
  if (!object_of(p)) return;
  sh_undo_begin(s->hist, s->sheet, sh_grid_get_range(sh_doc_grid(s)));
  sh_edit_object_delete(s->hist, s->sheet, p->index);
  sh_grid_select_object(sh_doc_grid(s), -1);
  p->index = -1;
  if (sh_undo_end(s->hist)) sh_doc_changed(s);
  gtk_popover_popdown(GTK_POPOVER(p->pop));
}

static const char *kind_name(ShChartKind k) {
  static const char *const n[SH_CH_N] = {N_("Столбцы"), N_("Полосы"), N_("Линии"), N_("Области"), N_("Круговая"), N_("Кольцо"), N_("Точки")};
  return _(n[k]);
}

static void segment_set(GtkWidget *seg, int i) {
  GList *l = gtk_container_get_children(GTK_CONTAINER(seg));
  GtkWidget *b = g_list_nth_data(l, i);
  if (b) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE);
  g_list_free(l);
}

static void panel_sync(Panel *p) {
  const ShChartSpec *c = p->c;
  gboolean was = p->loading;
  p->loading = TRUE;
  gtk_label_set_text(GTK_LABEL(p->kind_name), kind_name(c->kind));
  for (int i = 0; i < SH_CH_N; i++) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->tiles[i]), i == (int)c->kind);
  for (int i = 0; i < SH_PALETTES; i++) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->pal[i]), i == c->palette);
  gtk_widget_set_sensitive(p->stack, c->kind == SH_CH_COLUMN || c->kind == SH_CH_BAR || c->kind == SH_CH_AREA);
  segment_set(p->stack, c->stack);
  char *t = range_text(p);
  gtk_entry_set_text(GTK_ENTRY(p->range), t);
  g_free(t);
  range_wrong(p, FALSE);
  gtk_widget_set_sensitive(p->swap, c->has_range);
  gtk_widget_set_sensitive(p->heads, c->has_range);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->head_row), c->head_row);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->head_col), c->head_col);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->labels), c->labels);
  gtk_widget_queue_draw(p->pop);
  p->loading = was;
}

static GtkWidget *caption(GtkWidget *box, const char *text) {
  GtkWidget *l = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  od_css(l, "sh-cap");
  gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
  return l;
}

static GtkWidget *tile(Panel *p, GtkWidget *box, int i, int w, int h, GCallback draw, GCallback cb) {
  GtkWidget *b = gtk_toggle_button_new(), *d = gtk_drawing_area_new();
  gtk_widget_set_size_request(d, w, h);
  od_css(b, "sh-tile");
  g_object_set_data(G_OBJECT(b), "sh-i", GINT_TO_POINTER(i));
  g_object_set_data(G_OBJECT(d), "sh-i", GINT_TO_POINTER(i));
  g_signal_connect(d, "draw", draw, p);
  gtk_container_add(GTK_CONTAINER(b), d);
  gtk_box_pack_start(GTK_BOX(box), b, TRUE, TRUE, 0);
  g_signal_connect(b, "toggled", cb, p);
  return b;
}

static GtkWidget *check(Panel *p, GtkWidget *box, const char *text) {
  GtkWidget *c = gtk_check_button_new_with_label(text);
  od_css(c, "sh-check");
  g_signal_connect(c, "toggled", G_CALLBACK(on_check), p);
  gtk_box_pack_start(GTK_BOX(box), c, FALSE, FALSE, 0);
  return c;
}

static void panel_free(gpointer d) {
  Panel *p = d;
  sh_chart_spec_free(p->c);
  g_free(p);
}

static void on_closed(GtkWidget *w, Panel *p) {
  if (p->typing) { g_source_remove(p->typing); title_now(p); }
  if (p->index >= 0) on_range(NULL, p);
  p->index = -1;
  gtk_widget_grab_focus(p->s->grid);
}

static void on_gone(GtkWidget *w, Panel *p) {
  if (p->typing) { g_source_remove(p->typing); p->typing = 0; }
  p->index = -1;
}

gboolean sh_chart_edit(Sheet *s, int index) {
  if (!s->doc->editing || !sh_chart_is(s, index)) return FALSE;
  const ShObject *o = s->sheet->x->objects->pdata[index];
  ShChartSpec *c = o->media && o->media->bytes ? sh_chart_spec(s->book, s->sheet, o->media->bytes) : NULL;
  if (!c || (o->index >= 0 && s->book->format == SH_FMT_XLSX && !o->media->part)) {
    sh_chart_spec_free(c);
    od_toast(s->grid, _("В этой диаграмме есть особые настройки: её можно двигать и удалять, но не менять"));
    return TRUE;
  }
  load_css();
  Panel *p = g_new0(Panel, 1);
  p->s = s; p->sheet = s->sheet; p->index = index; p->c = c;
  p->top = s->chart_top && s->chart_top == sh_history_top(s->hist) ? s->chart_top : 0;
  s->chart_top = 0;
  p->loading = TRUE;
  p->pop = od_popover_new(s->grid);
  g_object_set_data_full(G_OBJECT(p->pop), "sh-panel", p, panel_free);
  GtkWidget *box = od_popover_box(p->pop), *h;
  od_css(box, "sh-chart");
  gtk_box_set_spacing(GTK_BOX(box), 6);

  h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  p->kind_name = gtk_label_new(NULL);
  od_css(p->kind_name, "sh-kind");
  gtk_box_pack_start(GTK_BOX(h), p->kind_name, FALSE, FALSE, 0);
  GtkWidget *del = od_button_new("trash", OD_ICON_EDIT);
  g_signal_connect(del, "clicked", G_CALLBACK(remove_chart), p);
  gtk_box_pack_end(GTK_BOX(h), del, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);

  h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  for (int i = 0; i < SH_CH_N; i++) p->tiles[i] = tile(p, h, i, 36, 30, G_CALLBACK(tile_draw), G_CALLBACK(on_kind));
  gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);

  p->title = gtk_entry_new();
  gtk_entry_set_text(GTK_ENTRY(p->title), c->title ? c->title : "");
  gtk_entry_set_placeholder_text(GTK_ENTRY(p->title), _("Название диаграммы"));
  g_signal_connect(p->title, "changed", G_CALLBACK(on_title), p);
  gtk_box_pack_start(GTK_BOX(box), p->title, FALSE, FALSE, 0);

  caption(box, _("Данные"));
  h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  p->range = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(p->range), _("Ячейки из разных мест"));
  g_signal_connect(p->range, "activate", G_CALLBACK(on_range), p);
  g_signal_connect(p->range, "focus-out-event", G_CALLBACK(on_range_out), p);
  gtk_box_pack_start(GTK_BOX(h), p->range, TRUE, TRUE, 0);
  p->swap = od_button_new_with_label("transform", _("Строки ↔ столбцы"));
  g_signal_connect(p->swap, "clicked", G_CALLBACK(on_swap), p);
  gtk_box_pack_start(GTK_BOX(h), p->swap, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);
  p->heads = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  p->head_row = check(p, p->heads, _("Первая строка — названия"));
  p->head_col = check(p, p->heads, _("Первый столбец — названия"));
  gtk_box_pack_start(GTK_BOX(box), p->heads, FALSE, FALSE, 0);

  const char *const st[] = {_("Рядом"), _("Друг на друге"), _("Доли, %")};
  p->stack = od_segment_new(st, 3, c->stack, on_stack, p);
  gtk_box_pack_start(GTK_BOX(box), p->stack, FALSE, FALSE, 0);

  const char *const lg[] = {_("Нет"), _("Снизу"), _("Справа"), _("Сверху")};
  GtkWidget *cap = caption(box, _("Легенда")), *leg = od_segment_new(lg, 4, c->legend == 'b' ? 1 : c->legend == 'r' || c->legend == 'l' ? 2 : c->legend == 't' ? 3 : 0, on_legend, p);
  gtk_widget_set_margin_top(cap, 2);
  gtk_box_pack_start(GTK_BOX(box), leg, FALSE, FALSE, 0);
  p->labels = check(p, box, _("Подписать значения"));

  h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  for (int i = 0; i < SH_PALETTES; i++) p->pal[i] = tile(p, h, i, 38, 18, G_CALLBACK(pal_draw), G_CALLBACK(on_palette));
  gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);
  panel_sync(p);
  p->loading = FALSE;

  GdkRectangle r, a;
  sh_grid_object_rect(sh_doc_grid(s), index, &r);
  sh_grid_cells_area(sh_doc_grid(s), &a);
  if (!gdk_rectangle_intersect(&r, &a, &r)) r = (GdkRectangle){a.x + a.width / 2, a.y + a.height / 2, 1, 1};
  gtk_widget_show_all(box);
  GtkWidget *top = gtk_widget_get_toplevel(s->grid);
  int need, gx = 0, gy = 0, W = gtk_widget_get_allocated_width(top);
  gtk_widget_get_preferred_width(box, NULL, &need);
  need += 44;
  gtk_widget_translate_coordinates(s->grid, top, 0, 0, &gx, &gy);
  GtkPositionType side = GTK_POS_RIGHT;
  if (W - gx - r.x - r.width < need) {
    if (gx + r.x >= need) side = GTK_POS_LEFT;
    else { r.x = MAX(r.x, MIN(r.x + r.width, W - gx - need)) - 1; r.width = 1; }
  }
  gtk_popover_set_pointing_to(GTK_POPOVER(p->pop), &r);
  gtk_popover_set_position(GTK_POPOVER(p->pop), side);
  g_signal_connect(p->pop, "closed", G_CALLBACK(on_closed), p);
  g_signal_connect(p->pop, "destroy", G_CALLBACK(on_gone), p);
  od_popover_once(p->pop);
  gtk_popover_popup(GTK_POPOVER(p->pop));
  return TRUE;
}

static gboolean edit_later(gpointer d) {
  GtkWidget *g = d;
  Sheet *s = g_object_get_data(G_OBJECT(g), "sh-new-chart");
  g_object_set_data(G_OBJECT(g), "sh-new-chart", NULL);
  if (s && gtk_widget_get_mapped(g)) sh_chart_edit(s, sh_grid_object(sh_doc_grid(s)));
  return G_SOURCE_REMOVE;
}

static gboolean touches(Sheet *s, const double b[4], double *below) {
  for (guint i = 0; i < s->sheet->x->objects->len; i++) {
    double q[4];
    sh_grid_object_box(sh_doc_grid(s), i, q);
    if (q[0] < b[2] && q[2] > b[0] && q[1] < b[3] && q[3] > b[1]) { *below = q[3]; return TRUE; }
  }
  return FALSE;
}

void sh_chart_insert(Sheet *s) {
  if (!s->doc->editing) return;
  sh_doc_commit(s);
  ShGrid *g = sh_doc_grid(s);
  ShRange sel = sh_grid_get_range(g);
  ShChartSpec *c = sh_chart_guess(s->book, s->sheet, sel);
  if (!c) { od_toast(s->grid, _("Выделите ячейки с числами, по ним построится диаграмма")); return; }
  double v[4], b[4], below;
  sh_grid_view_box(g, v);
  GdkRectangle r;
  b[0] = v[0] + MAX(0, (v[2] - v[0] - CHART_W) / 2);
  b[1] = v[1] + MAX(0, (v[3] - v[1] - CHART_H) / 2);
  if (sh_grid_cell_rect(g, MAX(c->range.r1, 0), c->range.c2, &r)) {
    double at[2];
    sh_grid_cell_pos(g, c->range.r1, c->range.c2 + 1, at);
    if (at[0] + 24 + CHART_W <= v[2]) { b[0] = at[0] + 24; b[1] = MAX(at[1], v[1] + 4); }
  }
  b[0] = round(b[0]); b[1] = round(b[1]);
  b[2] = b[0] + CHART_W; b[3] = b[1] + CHART_H;
  for (int i = 0; i < 50 && touches(s, b, &below); i++) { b[1] = round(below) + 16; b[3] = b[1] + CHART_H; }
  sh_undo_begin(s->hist, s->sheet, sel);
  sh_undo_extras(s->hist, s->sheet);
  s->sheet->dirty = TRUE;
  GBytes *x = sh_chart_xml(s->book, s->sheet, c);
  ShObject *o = sh_object_new(s->sheet->x, SH_OBJ_CHART);
  o->media = sh_media_new(x, CHART_MIME);
  o->anchor = SH_ANCHOR_TWO;
  o->edit_as = 1;
  g_bytes_unref(x);
  int ix = s->sheet->x->objects->len - 1;
  sh_grid_object_place(g, ix, b);
  if (sh_undo_end(s->hist)) s->chart_top = sh_history_top(s->hist);
  sh_chart_spec_free(c);
  sh_doc_changed(s);
  sh_grid_show_box(g, b);
  sh_grid_select_object(g, ix);
  g_object_set_data(G_OBJECT(s->grid), "sh-new-chart", s);
  g_timeout_add_full(G_PRIORITY_DEFAULT, 60, edit_later, g_object_ref(s->grid), g_object_unref);
}

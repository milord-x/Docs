#include "slides.h"
#include "pptx.h"
#include "settings.h"
#include "theme.h"
#include "ui.h"
#include "hint.h"
#include "i18n.h"
#include <librsvg/rsvg.h>
#include <math.h>
#include <string.h>

#define CM (72 / 2.54)

static void load_css(void) {
  od_css_add(".sl-pop { padding: 8px 12px 12px 12px; }"
             ".sl-layouts button.od-btn { padding: 6px; border-radius: 9px; }"
             ".sl-layouts button.od-btn label { font-size: 12px; font-weight: 500; }"
             ".sl-pop .sl-cap { color: #8a8a8a; font-size: 12px; margin-top: 4px; }"
             ".sl-pop .sl-note { color: #6a6a6a; font-size: 12px; }"
             ".sl-pop entry.sl-num { min-height: 28px; padding: 0 6px; border-radius: 7px; }"
             ".sl-pop .od-segment button { padding: 3px 9px; }"
             ".sl-pop .od-row { margin-left: -8px; margin-right: -8px; }");
}

static GtkWidget *pop_new(GtkWidget *button, GtkWidget **box) {
  load_css();
  GtkWidget *pop = od_popover_new(button);
  od_popover_once(pop);
  *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  od_css(*box, "sl-pop");
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), *box, FALSE, FALSE, 0);
  return pop;
}

static GtkWidget *segment(const char *const *names, int n, int active, OdSegCb cb, gpointer data) {
  GtkWidget *seg = od_segment_new(names, n, active, cb, data);
  if (active >= 0) return seg;
  GList *kids = gtk_container_get_children(GTK_CONTAINER(seg));
  if (kids && GTK_IS_RADIO_BUTTON(kids->data)) {
    GtkWidget *none = gtk_radio_button_new_from_widget(GTK_RADIO_BUTTON(kids->data));
    gtk_box_pack_start(GTK_BOX(seg), none, FALSE, FALSE, 0);
    gtk_widget_set_no_show_all(none, TRUE);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(none), TRUE);
  }
  g_list_free(kids);
  return seg;
}

static void pop_show(GtkWidget *pop) {
  gtk_widget_show_all(pop);
  gtk_popover_popup(GTK_POPOVER(pop));
}

static GtkWidget *caption(GtkWidget *box, const char *text) {
  GtkWidget *l = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  od_css(l, "sl-cap");
  gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
  return l;
}

static GtkWidget *hbox(GtkWidget *box, int spacing) {
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, spacing);
  gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);
  return h;
}

void sl_set_size(Sl *sl, double w, double h) {
  SlPres *p = sl->pres;
  w = CLAMP(w, 72, 4032);
  h = CLAMP(h, 72, 4032);
  if (fabs(w - p->width) < 0.01 && fabs(h - p->height) < 0.01) return;
  sl_editor_commit_text(sl);
  sl_editor_push(sl);
  double k, dx, dy;
  sl_resize_params(p->width, p->height, w, h, TRUE, &k, &dx, &dy);
  GHashTable *layers = sl_layer_map_new();
  for (guint i = 0; i < p->slides->len; i++) sl_slide_rescale(sl_editor_mut(sl, i), k, dx, dy, layers);
  g_hash_table_unref(layers);
  sl_pres_resized(p, w, h, k, dx, dy);
  sl_view_flush(sl);
  sl_editor_end(sl);
}

typedef struct { Sl *sl; GtkWidget *w, *h; } SizePop;

static void size_preset(GtkWidget *dd, int i, Sl *sl) {
  int n;
  const SlSizePreset *ps = sl_size_presets(&n);
  if (i < 0 || i >= n) return;
  gboolean portrait = sl->pres->height > sl->pres->width + 0.5;
  if (sl_size_preset_of(sl->pres->width, sl->pres->height) != &ps[i]) sl_set_size(sl, portrait ? ps[i].h : ps[i].w, portrait ? ps[i].w : ps[i].h);
  GtkWidget *pop = gtk_widget_get_ancestor(dd, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
}

static void size_turn(int i, gpointer data) {
  SizePop *s = data;
  SlPres *p = s->sl->pres;
  if ((i == 1) != (p->height > p->width + 0.5)) sl_set_size(s->sl, p->height, p->width);
  od_stepper_set_value(s->w, round(p->width / CM * 10) / 10);
  od_stepper_set_value(s->h, round(p->height / CM * 10) / 10);
}

static void size_apply(GtkWidget *b, SizePop *s) {
  SlPres *p = s->sl->pres;
  double w = od_stepper_get_value(s->w), h = od_stepper_get_value(s->h);
  gboolean cw = fabs(w - round(p->width / CM * 10) / 10) > 0.01, ch = fabs(h - round(p->height / CM * 10) / 10) > 0.01;
  if (cw || ch) sl_set_size(s->sl, cw ? w * CM : p->width, ch ? h * CM : p->height);
  gtk_popover_popdown(GTK_POPOVER(gtk_widget_get_ancestor(b, GTK_TYPE_POPOVER)));
}

static void on_page(GtkWidget *b, Sl *sl) {
  sl_editor_commit_text(sl);
  GtkWidget *box, *pop = pop_new(b, &box);
  SizePop *s = g_new0(SizePop, 1);
  s->sl = sl;
  g_object_set_data_full(G_OBJECT(pop), "sl-size", s, g_free);
  SlPres *p = sl->pres;
  int n;
  const SlSizePreset *ps = sl_size_presets(&n), *cur = sl_size_preset_of(p->width, p->height);
  const char *names[8];
  for (int i = 0; i < n && i < 8; i++) names[i] = _(ps[i].label);
  caption(box, _("Размер слайда"));
  GtkWidget *dd = od_dropdown_new(names, MIN(n, 8), cur ? (int)(cur - ps) : 0, (OdDropdownCb)size_preset, sl);
  if (!cur) od_dropdown_set_text(dd, _("Свой размер"));
  gtk_box_pack_start(GTK_BOX(box), dd, FALSE, FALSE, 0);
  caption(box, _("Ориентация"));
  const char *turn[] = {_("Альбомная"), _("Книжная")};
  gtk_box_pack_start(GTK_BOX(box), od_segment_new(turn, 2, p->height > p->width + 0.5, size_turn, s), FALSE, FALSE, 0);
  caption(box, _("Свой размер, см"));
  GtkWidget *h = hbox(box, 6);
  s->w = od_stepper_new(round(p->width / CM * 10) / 10, 2.5, 142, NULL, NULL);
  s->h = od_stepper_new(round(p->height / CM * 10) / 10, 2.5, 142, NULL, NULL);
  gtk_box_pack_start(GTK_BOX(h), s->w, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), gtk_label_new("×"), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), s->h, FALSE, FALSE, 0);
  GtkWidget *ok = od_button_new_with_label(NULL, _("Применить"));
  g_signal_connect(ok, "clicked", G_CALLBACK(size_apply), s);
  gtk_box_pack_end(GTK_BOX(h), ok, FALSE, FALSE, 0);
  GtkWidget *note = gtk_label_new(_("Содержимое слайдов масштабируется под новый размер."));
  gtk_label_set_xalign(GTK_LABEL(note), 0);
  gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(note), 34);
  od_css(note, "sl-note");
  gtk_box_pack_start(GTK_BOX(box), note, FALSE, FALSE, 0);
  pop_show(pop);
}

static void sl_set_background(Sl *sl, const SlFill *f, gboolean all) {
  sl_editor_commit_text(sl);
  sl_editor_push(sl);
  for (guint i = 0; i < sl->pres->slides->len; i++) {
    if (!all && (int)i != sl->cur) continue;
    SlSlide *s = sl_editor_mut(sl, i);
    sl_fill_clear(&s->bg);
    if (f) sl_fill_copy(&s->bg, f);
    else if (s->layer) sl_fill_copy(&s->bg, &s->layer->bg);
    else sl_fill_solid(&s->bg, sl_rgb(0xffffff));
    s->bg_reset = !f;
    s->bg_dirty = TRUE;
  }
  sl_editor_end(sl);
}

static void bg_color(GtkWidget *b, const GdkRGBA *c, Sl *sl) {
  if (!c) return;
  SlFill f = {0};
  sl_fill_solid(&f, sl_rgba(c->red, c->green, c->blue, 1));
  sl_set_background(sl, &f, FALSE);
  sl_fill_clear(&f);
  GtkWidget *pop = g_object_get_data(G_OBJECT(b), "sl-pop");
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
}

char *sl_add_picture(Sl *sl, const char *file, int *iw, int *ih) {
  char *data;
  gsize len;
  if (!g_file_get_contents(file, &data, &len, NULL)) return NULL;
  GBytes *b = g_bytes_new_take(data, len);
  const char *ext = "png";
  int w = 0, h = 0;
  char *lower = g_ascii_strdown(file, -1);
  if (g_str_has_suffix(lower, ".svg")) {
    RsvgHandle *r = rsvg_handle_new_from_data(g_bytes_get_data(b, NULL), len, NULL);
    double dw = 0, dh = 0;
    if (r && rsvg_handle_get_intrinsic_size_in_pixels(r, &dw, &dh)) { w = (int)dw; h = (int)dh; }
    if (r) g_object_unref(r);
    else { g_bytes_unref(b); g_free(lower); return NULL; }
    ext = "svg";
  } else {
    GdkPixbufFormat *fmt = gdk_pixbuf_get_file_info(file, &w, &h);
    char *kind = fmt ? gdk_pixbuf_format_get_name(fmt) : NULL;
    if (!kind || w <= 0 || h <= 0) { g_free(kind); g_bytes_unref(b); g_free(lower); return NULL; }
    if (!strcmp(kind, "png") || !strcmp(kind, "jpeg") || !strcmp(kind, "gif") || !strcmp(kind, "bmp")) ext = !strcmp(kind, "jpeg") ? "jpeg" : kind[0] == 'p' ? "png" : kind[0] == 'g' ? "gif" : "bmp";
    else {
      GdkPixbuf *pb = gdk_pixbuf_new_from_file(file, NULL);
      char *buf = NULL;
      gsize n = 0;
      g_bytes_unref(b);
      b = NULL;
      if (pb && gdk_pixbuf_save_to_buffer(pb, &buf, &n, "png", NULL, NULL)) b = g_bytes_new_take(buf, n);
      if (pb) g_object_unref(pb);
      if (!b) { g_free(kind); g_free(lower); return NULL; }
    }
    g_free(kind);
  }
  g_free(lower);
  char *part = NULL;
  while (!part || sl_pres_media(sl->pres, part)) {
    g_free(part);
    part = g_strdup_printf("ppt/media/od%08x.%s", g_random_int(), ext);
  }
  sl_pres_add_media(sl->pres, part, b);
  g_bytes_unref(b);
  if (iw) *iw = w;
  if (ih) *ih = h;
  return part;
}

void sl_fill_picture(SlFill *f, const char *part) {
  memset(f, 0, sizeof *f);
  f->type = SL_FILL_IMAGE;
  f->image = g_strdup(part);
  f->image_alpha = 1;
}

static void bg_image(GtkWidget *row, Sl *sl) {
  GtkWidget *top = gtk_widget_get_toplevel(sl->root);
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Изображение для фона"), GTK_WINDOW(top), GTK_FILE_CHOOSER_ACTION_OPEN,
                                                        _("Выбрать"), _("Отмена"));
  GtkFileFilter *f = gtk_file_filter_new();
  gtk_file_filter_set_name(f, _("Изображения"));
  gtk_file_filter_add_pixbuf_formats(f);
  gtk_file_filter_add_mime_type(f, "image/svg+xml");
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(n), f);
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) {
    char *file = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
    char *part = file ? sl_add_picture(sl, file, NULL, NULL) : NULL;
    if (part) {
      SlFill fill;
      sl_fill_picture(&fill, part);
      sl_set_background(sl, &fill, FALSE);
      sl_fill_clear(&fill);
    } else if (file) od_toast(sl->root, _("Не удалось открыть изображение"));
    g_free(part);
    g_free(file);
  }
  g_object_unref(n);
}

static void bg_reset(GtkWidget *row, Sl *sl) { sl_set_background(sl, NULL, FALSE); }

static void bg_all(GtkWidget *row, Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  if (!s) return;
  SlFill f;
  sl_fill_copy(&f, &s->bg);
  sl_set_background(sl, &f, TRUE);
  sl_fill_clear(&f);
  od_toast(sl->root, _("Фон применён ко всем слайдам"));
}

void sl_format_bg(GtkWidget *b, Sl *sl) {
  sl_editor_commit_text(sl);
  GtkWidget *box, *pop = pop_new(b, &box);
  caption(box, _("Фон слайда"));
  GtkWidget *h = hbox(box, 8);
  GtkWidget *l = gtk_label_new(_("Цвет"));
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_box_pack_start(GTK_BOX(h), l, TRUE, TRUE, 0);
  SlSlide *s = sl_cur_slide(sl);
  GdkRGBA c = {1, 1, 1, 1};
  if (s && s->bg.type == SL_FILL_SOLID) c = (GdkRGBA){s->bg.color.r, s->bg.color.g, s->bg.color.b, 1};
  GtkWidget *cb = od_color_button_new("background", &c, FALSE, (OdColorCb)bg_color, sl);
  g_object_set_data(G_OBJECT(cb), "sl-pop", pop);
  sl_color_extras(sl, cb, (OdColorCb)bg_color, sl);
  gtk_box_pack_end(GTK_BOX(h), cb, FALSE, FALSE, 0);
  od_popover_add_row(pop, od_menu_row_new("photo", _("Изображение…"), NULL), G_CALLBACK(bg_image), sl);
  od_popover_add_row(pop, od_menu_row_new("refresh", _("Сбросить фон"), NULL), G_CALLBACK(bg_reset), sl);
  od_popover_add_separator(pop);
  od_popover_add_row(pop, od_menu_row_new("copy", _("Применить ко всем слайдам"), NULL), G_CALLBACK(bg_all), sl);
  pop_show(pop);
}

typedef enum { P_LINE, P_BEFORE, P_AFTER, P_LIST, P_VALIGN } ParaProp;

static void sl_set_paragraph(Sl *sl, ParaProp what, double v) {
  sl_editor_commit_text(sl);
  if (!sl_editor_has_text(sl)) return;
  GPtrArray *a = sl_sel_leaves(sl, sl_want_text);
  for (guint q = 0; q < a->len; q++) {
    GPtrArray *texts = sl_editor_texts(sl, a->pdata[q]);
    for (guint n = 0; n < texts->len; n++) {
      SlText *t = texts->pdata[n];
      if (what == P_VALIGN) { t->anchor = (SlAnchor)v; t->anchor_dirty = TRUE; continue; }
      for (int i = 0; i < t->n_paras; i++) {
        SlPara *p = &t->paras[i];
        if (what == P_LIST) { if (p->bullet != (SlBulletType)v) sl_para_set_bullet(p, (SlBulletType)v); continue; }
        if (what == P_LINE) { p->line_pct = v; p->line_pts = 0; }
        else if (what == P_BEFORE) p->spc_bef = v;
        else p->spc_aft = v;
        p->spacing_dirty = TRUE;
      }
    }
    g_ptr_array_unref(texts);
    sl_editor_text_changed(sl, a->pdata[q]);
  }
  if (a->len) sl_editor_end(sl);
  g_ptr_array_unref(a);
}

static const double line_steps[] = {1, 1.15, 1.5, 2};

static void para_line(int i, gpointer sl) { sl_set_paragraph(sl, P_LINE, line_steps[i]); }
static void para_list(int i, gpointer sl) { sl_set_paragraph(sl, P_LIST, i == 0 ? SL_BULLET_NONE : i == 1 ? SL_BULLET_CHAR : SL_BULLET_NUM); }
static void para_valign(int i, gpointer sl) { sl_set_paragraph(sl, P_VALIGN, i); }
static void para_before(GtkWidget *st, double v, Sl *sl) { sl_set_paragraph(sl, P_BEFORE, v); }
static void para_after(GtkWidget *st, double v, Sl *sl) { sl_set_paragraph(sl, P_AFTER, v); }

static const SlPara *first_para(Sl *sl, const SlText **text) {
  const SlShape *sh = sl_sel_first(sl, sl_want_text);
  if (!sh) return NULL;
  const SlText *t = sh->text;
  if (sh->table) {
    int r = MAX(sl->cell_r, 0), c = MAX(sl->cell_c, 0);
    t = r < sh->table->rows && c < sh->table->cols ? sh->table->cells[r * sh->table->cols + c].text : NULL;
  }
  *text = t;
  return t && t->n_paras ? &t->paras[0] : NULL;
}

static void on_para(GtkWidget *b, Sl *sl) {
  sl_editor_commit_text(sl);
  if (!sl_editor_has_text(sl)) return;
  const SlText *t = NULL;
  const SlPara *p = first_para(sl, &t);
  GtkWidget *box, *pop = pop_new(b, &box);
  caption(box, _("Межстрочный интервал"));
  int line = -1;
  double pct = p && p->line_pts <= 0 ? (p->line_pct > 0 ? p->line_pct : 1) : 0;
  for (int i = 0; i < 4; i++) if (fabs(pct - line_steps[i]) < 0.02) line = i;
  const char *ls[] = {"1", "1,15", "1,5", "2"};
  GtkWidget *seg = segment(ls, 4, line, para_line, sl);
  gtk_box_pack_start(GTK_BOX(box), seg, FALSE, FALSE, 0);
  caption(box, _("Интервал перед абзацем и после, пт"));
  GtkWidget *h = hbox(box, 8);
  GtkWidget *bef = od_stepper_new(p ? round(p->spc_bef) : 0, 0, 200, (OdStepperCb)para_before, sl);
  GtkWidget *aft = od_stepper_new(p ? round(p->spc_aft) : 0, 0, 200, (OdStepperCb)para_after, sl);
  gtk_box_pack_start(GTK_BOX(h), bef, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), aft, FALSE, FALSE, 0);
  caption(box, _("Список"));
  const char *lists[] = {_("Нет"), _("Маркеры"), _("Нумерация")};
  int list = !p ? -1 : p->bullet == SL_BULLET_NONE ? 0 : p->bullet == SL_BULLET_CHAR ? 1 : 2;
  gtk_box_pack_start(GTK_BOX(box), segment(lists, 3, list, para_list, sl), FALSE, FALSE, 0);
  caption(box, _("Текст по вертикали"));
  const char *va[] = {_("Сверху"), _("По центру"), _("Снизу")};
  gtk_box_pack_start(GTK_BOX(box), segment(va, 3, t ? (int)t->anchor : -1, para_valign, sl), FALSE, FALSE, 0);
  pop_show(pop);
}

static gboolean can_outline(const SlShape *sh) {
  return sh && !sh->locked && !sh->smart && (sh->kind == SL_SHAPE_SP || sh->kind == SL_SHAPE_PIC);
}

static void sl_set_outline(Sl *sl, const SlColor *color, gboolean none, double width, int dash) {
  sl_editor_commit_text(sl);
  GPtrArray *a = sl_sel_leaves(sl, can_outline);
  for (guint i = 0; i < a->len; i++) {
    SlShape *sh = a->pdata[i];
    SlLine *l = &sh->line;
    if (none) sl_fill_clear(&l->fill);
    else if (color) sl_fill_solid(&l->fill, *color);
    else if (l->fill.type == SL_FILL_NONE) sl_fill_solid(&l->fill, sl_rgb(0x5f6368));
    if (width > 0) l->width = width;
    else if (l->width <= 0) l->width = 1;
    if (dash >= 0) l->dash = dash;
    sh->dirty |= SL_DIRTY_LINE;
  }
  if (a->len) sl_editor_end(sl);
  g_ptr_array_unref(a);
}

static const double widths[] = {1, 2, 3, 4, 6, 8};

static void line_color(GtkWidget *b, const GdkRGBA *c, Sl *sl) {
  SlColor col = c ? sl_rgba(c->red, c->green, c->blue, 1) : sl_rgb(0);
  sl_set_outline(sl, c ? &col : NULL, !c, 0, -1);
}
static void line_width(int i, gpointer sl) { sl_set_outline(sl, NULL, FALSE, widths[i], -1); }
static const int dashes[] = {0, 1, 4, 3, 2};
static void line_dash(int i, gpointer sl) { sl_set_outline(sl, NULL, FALSE, 0, dashes[i]); }

static const SlArrow heads[] = {SL_ARROW_NONE, SL_ARROW_TRIANGLE, SL_ARROW_OPEN, SL_ARROW_OVAL, SL_ARROW_DIAMOND};
static gboolean is_line(const SlShape *sh) { return sh->is_line && !sh->locked; }

static void set_end(Sl *sl, gboolean tail, SlArrow a) {
  sl_editor_commit_text(sl);
  GPtrArray *l = sl_sel_leaves(sl, is_line);
  for (guint i = 0; i < l->len; i++) {
    SlShape *sh = l->pdata[i];
    if (tail) { sh->line.tail = a; sh->line.tail_size = MAX(sh->line.tail_size, 1); }
    else { sh->line.head = a; sh->line.head_size = MAX(sh->line.head_size, 1); }
    sh->dirty |= SL_DIRTY_LINE;
  }
  if (l->len) sl_editor_end(sl);
  g_ptr_array_unref(l);
}
static void line_head(int i, gpointer sl) { set_end(sl, FALSE, heads[i]); }
static void line_tail(int i, gpointer sl) { set_end(sl, TRUE, heads[i]); }

void sl_format_line(GtkWidget *b, Sl *sl) {
  sl_editor_commit_text(sl);
  const SlShape *sh = sl_sel_first(sl, can_outline);
  if (!sh) return;
  GtkWidget *box, *pop = pop_new(b, &box);
  GtkWidget *h = hbox(box, 8);
  GtkWidget *l = gtk_label_new(_("Цвет контура"));
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_box_pack_start(GTK_BOX(h), l, TRUE, TRUE, 0);
  gboolean has = sh->line.fill.type == SL_FILL_SOLID && sh->line.width > 0;
  GdkRGBA c = {sh->line.fill.color.r, sh->line.fill.color.g, sh->line.fill.color.b, 1};
  GtkWidget *cb = od_color_button_new("border-style-2", has ? &c : NULL, TRUE, (OdColorCb)line_color, sl);
  sl_color_extras(sl, cb, (OdColorCb)line_color, sl);
  gtk_box_pack_end(GTK_BOX(h), cb, FALSE, FALSE, 0);
  caption(box, _("Толщина, пт"));
  const char *ws[] = {"1", "2", "3", "4", "6", "8"};
  int wi = -1;
  for (int i = 0; i < 6; i++) if (has && fabs(sh->line.width - widths[i]) < 0.13) wi = i;
  gtk_box_pack_start(GTK_BOX(box), segment(ws, 6, wi, line_width, sl), FALSE, FALSE, 0);
  caption(box, _("Штрих"));
  const char *ds[] = {"───", "– – –", "—  —", "– · –", "· · ·"};
  int di = -1;
  for (int i = 0; has && i < 5; i++) if (dashes[i] == sh->line.dash) di = i;
  gtk_box_pack_start(GTK_BOX(box), segment(ds, 5, di, line_dash, sl), FALSE, FALSE, 0);
  if (sh->is_line) {
    const char *left[] = {"──", "◀─", "←─", "●─", "◆─"}, *right[] = {"──", "─▶", "─→", "─●", "─◆"};
    int hi = -1, ti = -1;
    for (int i = 0; i < 5; i++) { if (heads[i] == sh->line.head) hi = i; if (heads[i] == sh->line.tail) ti = i; }
    caption(box, _("Начало и конец линии"));
    gtk_box_pack_start(GTK_BOX(box), segment(left, 5, hi, line_head, sl), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), segment(right, 5, ti, line_tail, sl), FALSE, FALSE, 0);
  }
  pop_show(pop);
}

static gboolean can_turn(const SlShape *sh) { return sh && !sh->smart && sh->kind != SL_SHAPE_TABLE && sh->kind != SL_SHAPE_CHART && sh->kind != SL_SHAPE_OTHER; }

static void sl_arrange_turn(Sl *sl, const char *how) {
  sl_editor_commit_text(sl);
  SlRect box;
  if (!sl_sel_box(sl, &box)) return;
  int n;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; i < n; i++) if (!can_turn(s->shapes[idx[i]])) return;
  GPtrArray *a = sl_sel_edit(sl);
  double cx = box.x + box.w / 2, cy = box.y + box.h / 2;
  for (guint i = 0; i < a->len; i++) {
    SlShape *sh = a->pdata[i];
    double dx = sh->x + sh->w / 2 - cx, dy = sh->y + sh->h / 2 - cy, t = dx;
    if (!strcmp(how, "cw")) { sh->rot += 90; dx = -dy; dy = t; }
    else if (!strcmp(how, "ccw")) { sh->rot += 270; dx = dy; dy = -t; }
    else if (!strcmp(how, "flip_h")) { sh->flip_h = !sh->flip_h; sh->rot = 360 - sh->rot; dx = -dx; }
    else { sh->flip_v = !sh->flip_v; sh->rot = 360 - sh->rot; dy = -dy; }
    sh->rot = fmod(sh->rot, 360);
    if (n > 1) { sh->x = cx + dx - sh->w / 2; sh->y = cy + dy - sh->h / 2; }
    sh->dirty |= SL_DIRTY_XFRM;
  }
  if (a->len) sl_editor_end(sl);
  g_ptr_array_unref(a);
}

static void arr_order(GtkWidget *row, Sl *sl) { sl_obj_order(sl, g_object_get_data(G_OBJECT(row), "sl-what")); }
static void arr_align(GtkWidget *b, Sl *sl) { sl_obj_align(sl, g_object_get_data(G_OBJECT(b), "sl-what")); }
static void arr_turn(GtkWidget *b, Sl *sl) { sl_arrange_turn(sl, g_object_get_data(G_OBJECT(b), "sl-what")); }

static void arr_spread(GtkWidget *b, Sl *sl) { sl_obj_distribute(sl, !strcmp(g_object_get_data(G_OBJECT(b), "sl-what"), "v")); }

#define F_N 5
typedef struct { Sl *sl; GtkWidget *e[F_N]; char was[F_N][32]; gboolean filling; } Numbers;
static Numbers *numbers_shown;

static void numbers_fill(Numbers *f) {
  const SlShape *sh = sl_editor_selected(f->sl);
  SlRect b;
  if (!sh || !sl_sel_box(f->sl, &b)) return;
  gboolean one = sl_sel_count(f->sl) == 1;
  double v[F_N] = {one ? sh->x / CM : b.x / CM, one ? sh->y / CM : b.y / CM, one ? sh->w / CM : b.w / CM, one ? sh->h / CM : b.h / CM, sh->rot};
  f->filling = TRUE;
  for (int i = 0; i < F_N; i++) {
    char t[32];
    g_snprintf(t, sizeof t, i == 4 ? "%.0f" : "%.2f", v[i]);
    g_strlcpy(f->was[i], t, sizeof f->was[i]);
    gtk_entry_set_text(GTK_ENTRY(f->e[i]), t);
    gtk_widget_set_sensitive(f->e[i], !sh->pinned && (i < 2 || (one && (i < 4 || can_turn(sh)) && (i > 3 || sh->kind != SL_SHAPE_TABLE))));
  }
  f->filling = FALSE;
}

static void numbers_apply(Numbers *f, int i, double v) {
  Sl *sl = f->sl;
  const SlShape *was = sl_editor_selected(sl);
  SlRect b;
  if (!was || f->filling || !sl_sel_box(sl, &b)) return;
  gboolean one = sl_sel_count(sl) == 1;
  double now[F_N] = {one ? was->x : b.x, one ? was->y : b.y, was->w, was->h, was->rot}, to = i == 4 ? fmod(fmod(v, 360) + 360, 360) : v * CM;
  if (fabs(to - now[i]) < (i == 4 ? .5 : .005 * CM)) { numbers_fill(f); return; }
  if ((i == 2 || i == 3) && to < 1 && !was->is_line) { numbers_fill(f); return; }
  GPtrArray *a = sl_sel_edit(sl);
  for (guint k = 0; k < a->len; k++) {
    SlShape *sh = a->pdata[k];
    if (i == 0) sh->x += to - now[0];
    else if (i == 1) sh->y += to - now[1];
    else if (i == 4) sh->rot = to;
    else {
      double q = to / MAX(now[i], .01);
      if (i == 2 || sh->kind == SL_SHAPE_PIC) sh->w = i == 2 ? to : sh->w * q;
      if (i == 3 || sh->kind == SL_SHAPE_PIC) sh->h = i == 3 ? to : sh->h * q;
      if (sh->smart) sl_smart_resized(sl);
    }
    sh->dirty |= SL_DIRTY_XFRM;
  }
  if (a->len) sl_editor_end(sl);
  g_ptr_array_unref(a);
  numbers_fill(f);
}

static int number_of(Numbers *f, GtkWidget *e) { for (int i = 0; i < F_N; i++) if (f->e[i] == e) return i; return 0; }

static gboolean number_read(GtkWidget *e, double *v) {
  char *t = g_strdelimit(g_strdup(gtk_entry_get_text(GTK_ENTRY(e))), ",", '.'), *end;
  *v = g_ascii_strtod(t, &end);
  gboolean ok = end != t;
  g_free(t);
  return ok && isfinite(*v) && fabs(*v) < 1000;
}

static void number_done(GtkWidget *e, Numbers *f) {
  double v;
  if (f->filling || !strcmp(gtk_entry_get_text(GTK_ENTRY(e)), f->was[number_of(f, e)])) return;
  if (number_read(e, &v)) numbers_apply(f, number_of(f, e), v); else numbers_fill(f);
}

static gboolean number_left(GtkWidget *e, GdkEvent *ev, Numbers *f) { number_done(e, f); return FALSE; }

static gboolean number_key(GtkWidget *e, GdkEventKey *k, Numbers *f) {
  double v;
  int dir = k->keyval == GDK_KEY_Up ? 1 : k->keyval == GDK_KEY_Down ? -1 : 0, i = number_of(f, e);
  if (!dir || !number_read(e, &v)) return FALSE;
  numbers_apply(f, i, v + dir * (i == 4 ? 1 : .1) * (k->state & GDK_SHIFT_MASK ? 10 : 1));
  return TRUE;
}

static void numbers_free(gpointer f) { if (numbers_shown == f) numbers_shown = NULL; g_free(f); }

static GtkWidget *numbers(GtkWidget *box, Sl *sl) {
  Numbers *f = g_new0(Numbers, 1);
  f->sl = sl;
  caption(box, _("Положение и размер, см"));
  GtkWidget *g = gtk_grid_new();
  gtk_grid_set_column_spacing(GTK_GRID(g), 6);
  gtk_grid_set_row_spacing(GTK_GRID(g), 6);
  static const char *const names[F_N] = {"X", "Y", "↔", "↕", "∠"};
  for (int i = 0; i < F_N; i++) {
    GtkWidget *l = gtk_label_new(names[i]), *e = gtk_entry_new();
    od_css(l, "sl-cap");
    od_css(e, "sl-num");
    gtk_entry_set_width_chars(GTK_ENTRY(e), 6);
    gtk_entry_set_max_width_chars(GTK_ENTRY(e), 6);
    gtk_entry_set_alignment(GTK_ENTRY(e), .5);
    g_signal_connect(e, "activate", G_CALLBACK(number_done), f);
    g_signal_connect(e, "focus-out-event", G_CALLBACK(number_left), f);
    g_signal_connect(e, "key-press-event", G_CALLBACK(number_key), f);
    gtk_grid_attach(GTK_GRID(g), l, i % 2 * 2, i / 2, 1, 1);
    gtk_grid_attach(GTK_GRID(g), e, i % 2 * 2 + 1, i / 2, 1, 1);
    f->e[i] = e;
  }
  gtk_box_pack_start(GTK_BOX(box), g, FALSE, FALSE, 0);
  g_object_set_data_full(G_OBJECT(g), "sl-numbers", f, numbers_free);
  numbers_shown = f;
  numbers_fill(f);
  return f->e[0];
}

static void icon_row(GtkWidget *box, const char *const (*items)[2], int n, GCallback cb, Sl *sl, gboolean on) {
  GtkWidget *h = hbox(box, 2);
  for (int i = 0; i < n; i++) {
    GtkWidget *b = od_button_new(items[i][0], OD_ICON_EDIT);
    g_object_set_data(G_OBJECT(b), "sl-what", (gpointer)items[i][1]);
    g_signal_connect(b, "clicked", cb, sl);
    if (cb == G_CALLBACK(arr_spread)) od_hint_set(b, *items[i][1] == 'h' ? _("Одинаковые промежутки по горизонтали") : _("Одинаковые промежутки по вертикали"), NULL, NULL);
    gtk_widget_set_sensitive(b, on);
    gtk_box_pack_start(GTK_BOX(h), b, FALSE, FALSE, 0);
  }
}

void sl_format_arrange(GtkWidget *b, Sl *sl) {
  sl_editor_commit_text(sl);
  SlShape *sh = sl_editor_selected(sl);
  if (!sh) return;
  int n;
  const int *idx = sl_sel_list(sl, &n);
  gboolean turns = TRUE;
  for (int i = 0; i < n; i++) turns &= can_turn(sl_cur_slide(sl)->shapes[idx[i]]) && !sl_cur_slide(sl)->shapes[idx[i]]->pinned;
  GtkWidget *box, *pop = pop_new(b, &box);
  static const struct { const char *icon, *label, *what, *accel; } order[] = {
    {"stack-front", N_("На передний план"), "front", "Ctrl+Shift+]"}, {"stack-forward", N_("Переместить вперёд"), "forward", "Ctrl+]"},
    {"stack-backward", N_("Переместить назад"), "backward", "Ctrl+["}, {"stack-back", N_("На задний план"), "back", "Ctrl+Shift+["},
  };
  caption(box, _("Порядок"));
  for (guint i = 0; i < G_N_ELEMENTS(order); i++) {
    GtkWidget *row = od_menu_row_new(order[i].icon, _(order[i].label), order[i].accel);
    g_object_set_data(G_OBJECT(row), "sl-what", (gpointer)order[i].what);
    g_signal_connect(row, "clicked", G_CALLBACK(arr_order), sl);
    g_signal_connect_swapped(row, "clicked", G_CALLBACK(gtk_popover_popdown), pop);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
  }
  caption(box, n > 1 ? _("Выровнять между собой") : _("Выровнять на слайде"));
  static const char *const align[][2] = {
    {"layout-align-left", "left"}, {"layout-align-center", "center"}, {"layout-align-right", "right"},
    {"layout-align-top", "top"}, {"layout-align-middle", "middle"}, {"layout-align-bottom", "bottom"},
  };
  icon_row(box, align, 6, G_CALLBACK(arr_align), sl, TRUE);
  if (n > 2) {
    static const char *const spread[][2] = {{"layout-distribute-vertical", "h"}, {"layout-distribute-horizontal", "v"}};
    caption(box, _("Одинаковые промежутки"));
    icon_row(box, spread, 2, G_CALLBACK(arr_spread), sl, TRUE);
  }
  caption(box, _("Повернуть и отразить"));
  static const char *const turn[][2] = {
    {"rotate", "ccw"}, {"rotate-clockwise", "cw"}, {"flip-vertical", "flip_h"}, {"flip-horizontal", "flip_v"},
  };
  icon_row(box, turn, 4, G_CALLBACK(arr_turn), sl, turns);
  GtkWidget *first = numbers(box, sl);
  pop_show(pop);
  gtk_widget_grab_focus(first);
}

static void layout_pick(GtkWidget *row, Sl *sl) {
  SlSlide *ns = sl_pptx_new_slide_with(sl->pres, g_object_get_data(G_OBJECT(row), "sl-part"));
  if (!ns) return;
  sl_pptx_number_like(sl->pres, ns, sl_cur_slide(sl));
  sl_editor_commit_text(sl);
  sl_editor_push(sl);
  g_ptr_array_insert(sl->pres->slides, sl->cur + 1, ns);
  sl->cur++;
  sl->sel = -1;
  sl_editor_slide_changed(sl);
  sl_editor_end(sl);
  sl_view_show_current(sl);
}

static gboolean layout_draw(GtkWidget *da, cairo_t *cr, Sl *sl) {
  cairo_surface_t *pic = g_object_get_data(G_OBJECT(da), "sl-pic");
  int w = gtk_widget_get_allocated_width(da), h = gtk_widget_get_allocated_height(da), k = gtk_widget_get_scale_factor(da);
  if (!pic) {
    SlSlide *s = sl_pptx_new_slide_with(sl->pres, g_object_get_data(G_OBJECT(da), "sl-part"));
    if (!s) return FALSE;
    for (int i = 0; i < s->n_shapes; i++) {
      SlText *t = s->shapes[i]->text;
      SlPhType ph = s->shapes[i]->ph;
      if (!t || !t->n_paras || !t->paras[0].n_runs || ph == SL_PH_PIC) continue;
      g_free(t->paras[0].runs[0].text);
      t->paras[0].runs[0].text = g_strdup(ph == SL_PH_TITLE || ph == SL_PH_CTR_TITLE ? _("Заголовок") : ph == SL_PH_SUBTITLE ? _("Подзаголовок") : _("Текст"));
    }
    SlRenderOpts o = {.slide_number = sl->cur + 2, .edit_hints = TRUE};
    pic = sl_render_surface(sl->pres, s, w * k, &o);
    cairo_surface_set_device_scale(pic, k, k);
    sl_slide_unref(s);
    g_object_set_data_full(G_OBJECT(da), "sl-pic", pic, (GDestroyNotify)cairo_surface_destroy);
  }
  cairo_set_source_surface(cr, pic, 0, 0);
  cairo_paint(cr);
  cairo_rectangle(cr, .5, .5, w - 1, h - 1);
  od_src(cr, .55, od_theme_light() ? .9 : .5);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  return FALSE;
}

static void on_layouts(GtkWidget *b, Sl *sl) {
  sl_editor_commit_text(sl);
  int n = sl->pres->format == SL_FORMAT_PPTX ? sl_pptx_n_layouts(sl->pres) : 0;
  if (!n) return;
  GtkWidget *box, *pop = pop_new(b, &box);
  caption(box, _("Новый слайд с макетом"));
  GtkWidget *grid = gtk_grid_new();
  od_css(grid, "sl-layouts");
  int w = (int)od_ui(sl->pres->width >= sl->pres->height ? 132 : 76), h = (int)round(w * sl->pres->height / sl->pres->width);
  for (int i = 0; i < n; i++) {
    const char *part, *name;
    sl_pptx_layout(sl->pres, i, &part, &name, NULL);
    GtkWidget *row = gtk_button_new(), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5), *da = gtk_drawing_area_new();
    GtkWidget *l = gtk_label_new(*name ? name : _("Без названия"));
    od_css(row, "od-btn");
    gtk_widget_set_can_focus(row, FALSE);
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 1);
    gtk_widget_set_hexpand(l, TRUE);
    gtk_widget_set_size_request(da, w, h);
    g_object_set_data_full(G_OBJECT(da), "sl-part", g_strdup(part), g_free);
    g_signal_connect(da, "draw", G_CALLBACK(layout_draw), sl);
    gtk_box_pack_start(GTK_BOX(v), da, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), l, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(row), v);
    gtk_widget_set_tooltip_text(row, *name ? name : _("Без названия"));
    g_object_set_data_full(G_OBJECT(row), "sl-part", g_strdup(part), g_free);
    g_signal_connect(row, "clicked", G_CALLBACK(layout_pick), sl);
    g_signal_connect_swapped(row, "clicked", G_CALLBACK(gtk_popover_popdown), pop);
    gtk_grid_attach(GTK_GRID(grid), row, i % 3, i / 3, 1, 1);
  }
  if (n > 12) {
    GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(sc), TRUE);
    gtk_widget_set_size_request(sc, -1, (int)od_ui(440));
    gtk_container_add(GTK_CONTAINER(sc), grid);
    gtk_box_pack_start(GTK_BOX(box), sc, FALSE, FALSE, 0);
  } else gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
  pop_show(pop);
}

static GtkWidget *button(GtkWidget *box, const char *icon, GCallback cb, Sl *sl) {
  GtkWidget *b = od_button_new(icon, OD_ICON_EDIT);
  g_signal_connect(b, "clicked", cb, sl);
  gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
  return b;
}

GtkWidget *sl_format_para_button(Sl *sl, GtkWidget *box) { return button(box, "line-height", G_CALLBACK(on_para), sl); }
GtkWidget *sl_format_line_button(Sl *sl, GtkWidget *box) { return button(box, "border-style-2", G_CALLBACK(sl_format_line), sl); }
GtkWidget *sl_format_arrange_button(Sl *sl, GtkWidget *box) { return button(box, "stack-2", G_CALLBACK(sl_format_arrange), sl); }
GtkWidget *sl_format_bg_button(Sl *sl, GtkWidget *box) { return button(box, "background", G_CALLBACK(sl_format_bg), sl); }
GtkWidget *sl_format_layout_button(Sl *sl, GtkWidget *box) { return button(box, "template", G_CALLBACK(on_layouts), sl); }
GtkWidget *sl_format_page_button(Sl *sl, GtkWidget *box) { return button(box, "aspect-ratio", G_CALLBACK(on_page), sl); }

void sl_format_sync(Sl *sl, GtkWidget *para, GtkWidget *line, GtkWidget *arrange) {
  if (numbers_shown && numbers_shown->sl == sl && !numbers_shown->filling) numbers_fill(numbers_shown);
  SlShape *sh = sl_editor_selected(sl);
  gtk_widget_set_sensitive(para, sl_editor_has_text(sl));
  gtk_widget_set_sensitive(line, sl_sel_first(sl, can_outline) != NULL);
  gtk_widget_set_sensitive(arrange, sh != NULL);
}

gboolean sl_format_debug(Sl *sl, const char *cmd, const char *arg) {
  double a = 0, b = 0;
  if (!strcmp(cmd, "pagesize") && arg && sscanf(arg, "%lf,%lf", &a, &b) == 2) sl_set_size(sl, a, b);
  else if (!strcmp(cmd, "bgimage") && arg) {
    char *part = sl_add_picture(sl, arg, NULL, NULL);
    SlFill f;
    if (!part) return TRUE;
    sl_fill_picture(&f, part);
    sl_set_background(sl, &f, FALSE);
    sl_fill_clear(&f);
    g_free(part);
  } else if (!strcmp(cmd, "bgreset")) bg_reset(NULL, sl);
  else if (!strcmp(cmd, "bgall")) bg_all(NULL, sl);
  else if (!strcmp(cmd, "spacing") && arg) sl_set_paragraph(sl, P_LINE, g_ascii_strtod(arg, NULL));
  else if (!strcmp(cmd, "before") && arg) sl_set_paragraph(sl, P_BEFORE, g_ascii_strtod(arg, NULL));
  else if (!strcmp(cmd, "after") && arg) sl_set_paragraph(sl, P_AFTER, g_ascii_strtod(arg, NULL));
  else if (!strcmp(cmd, "list") && arg) para_list(atoi(arg), sl);
  else if (!strcmp(cmd, "valign") && arg) sl_set_paragraph(sl, P_VALIGN, atoi(arg));
  else if (!strcmp(cmd, "outline") && arg) {
    char **f = g_strsplit(arg, ",", 3);
    SlColor c;
    gboolean has = f[0] && sl_color_parse(f[0], &c);
    sl_set_outline(sl, has ? &c : NULL, f[0] && !strcmp(f[0], "none"), f[0] && f[1] ? g_ascii_strtod(f[1], NULL) : 0, f[0] && f[1] && f[2] ? atoi(f[2]) : -1);
    g_strfreev(f);
  } else if (!strcmp(cmd, "order") && arg) sl_obj_order(sl, arg);
  else if (!strcmp(cmd, "slidealign") && arg) sl_obj_align(sl, arg);
  else if (!strcmp(cmd, "turn") && arg) sl_arrange_turn(sl, arg);
  else return FALSE;
  return TRUE;
}

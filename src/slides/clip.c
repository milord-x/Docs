#include "slides.h"
#include "pptx.h"
#include "ui.h"
#include "i18n.h"
#include <math.h>
#include <string.h>

#define SHAPE_TARGET "application/x-docs-shape"
#define SLIDES_TARGET "application/x-docs-slides"
enum { T_SHAPE, T_TEXT, T_IMAGE };

typedef struct { GBytes *shape; char *text; cairo_surface_t *image; } Offer;

static void offer_get(GtkClipboard *cb, GtkSelectionData *sel, guint info, gpointer data) {
  Offer *o = data;
  if (info == T_SHAPE) gtk_selection_data_set(sel, gdk_atom_intern_static_string(SHAPE_TARGET), 8, g_bytes_get_data(o->shape, NULL), (int)g_bytes_get_size(o->shape));
  else if (info == T_TEXT) gtk_selection_data_set_text(sel, o->text, -1);
  else {
    GdkPixbuf *p = gdk_pixbuf_get_from_surface(o->image, 0, 0, cairo_image_surface_get_width(o->image), cairo_image_surface_get_height(o->image));
    if (p) { gtk_selection_data_set_pixbuf(sel, p); g_object_unref(p); }
  }
}

static void offer_free(GtkClipboard *cb, gpointer data) {
  Offer *o = data;
  if (o->shape) g_bytes_unref(o->shape);
  g_free(o->text);
  if (o->image) cairo_surface_destroy(o->image);
  g_free(o);
}

static void all_text(GString *o, const SlShape *sh, int depth) {
  if (sh->text) {
    char *t = sl_text_plain(sh->text);
    if (*t) g_string_append_printf(o, "%s%s", o->len ? "\n" : "", t);
    g_free(t);
  }
  for (int i = 0; sh->table && i < sh->table->rows * sh->table->cols; i++) {
    const SlCell *c = &sh->table->cells[i];
    char *t = c->text && !c->merged ? sl_text_plain(c->text) : g_strdup("");
    if (i) g_string_append_c(o, i % sh->table->cols ? '\t' : '\n');
    g_string_append(o, g_strdelimit(t, "\t\n", ' '));
    g_free(t);
  }
  for (int i = 0; i < sh->n_children && depth < 20; i++) all_text(o, sh->children[i], depth + 1);
}

static cairo_surface_t *shape_image(Sl *sl, const SlShape *sh) {
  double a = sh->rot * G_PI / 180, w = fabs(sh->w * cos(a)) + fabs(sh->h * sin(a)) + 8, h = fabs(sh->w * sin(a)) + fabs(sh->h * cos(a)) + 8;
  double x = sh->x + (sh->w - w) / 2, y = sh->y + (sh->h - h) / 2, k = CLAMP(1600 / MAX(w, h), .5, 2.5);
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, MAX(1, (int)ceil(w * k)), MAX(1, (int)ceil(h * k)));
  SlSlide *one = sl_slide_new();
  sl_fill_clear(&one->bg);
  SlShape *c = sl_shape_copy(sh);
  c->x -= x;
  c->y -= y;
  sl_slide_add(one, c);
  cairo_t *cr = cairo_create(s);
  SlRenderOpts o = {.slide_number = sl->cur + 1};
  sl_render_slide(cr, sl->pres, one, k, &o);
  cairo_destroy(cr);
  sl_slide_unref(one);
  return s;
}

#define SEVERAL "od:several"

gboolean sl_clip_copy(Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  int n_sel;
  const int *idx = sl_sel_list(sl, &n_sel);
  if (!s || !n_sel) return FALSE;
  SlSlide *tmp = n_sel > 1 ? sl_slide_copy(s) : sl_slide_ref(s);
  int index = n_sel > 1 ? sl_slide_group(tmp, idx, n_sel, SEVERAL) : idx[0];
  Offer *o = g_new0(Offer, 1);
  o->shape = sl_pptx_clip_make(sl->pres, sl->src_path, tmp, index);
  GString *t = g_string_new(NULL);
  all_text(t, tmp->shapes[index], 0);
  o->text = g_string_free(t, FALSE);
  o->image = shape_image(sl, tmp->shapes[index]);
  sl_slide_unref(tmp);
  GtkTargetList *l = gtk_target_list_new(NULL, 0);
  if (o->shape) gtk_target_list_add(l, gdk_atom_intern_static_string(SHAPE_TARGET), 0, T_SHAPE);
  if (*o->text) gtk_target_list_add_text_targets(l, T_TEXT);
  gtk_target_list_add_image_targets(l, T_IMAGE, TRUE);
  int n = 0;
  GtkTargetEntry *e = gtk_target_table_new_from_list(l, &n);
  GtkClipboard *cb = gtk_widget_get_clipboard(sl->canvas, GDK_SELECTION_CLIPBOARD);
  gboolean ok = gtk_clipboard_set_with_data(cb, e, n, offer_get, offer_free, o);
  if (ok) gtk_clipboard_set_can_store(cb, NULL, 0);
  else offer_free(cb, o);
  gtk_target_table_free(e, n);
  gtk_target_list_unref(l);
  return ok;
}

typedef struct { Sl *sl; GPtrArray *slides; GBytes *bytes; } SlideOffer;
static SlideOffer *offered;

static void pack(SlideOffer *o) {
  if (!o->bytes && o->sl) o->bytes = sl_pptx_slides_make(o->sl->pres, o->sl->src_path, o->slides);
}

static void slides_get(GtkClipboard *cb, GtkSelectionData *sel, guint info, gpointer data) {
  SlideOffer *o = data;
  pack(o);
  if (o->bytes) gtk_selection_data_set(sel, gdk_atom_intern_static_string(SLIDES_TARGET), 8, g_bytes_get_data(o->bytes, NULL), (int)g_bytes_get_size(o->bytes));
}

static void slides_drop(GtkClipboard *cb, gpointer data) {
  SlideOffer *o = data;
  if (offered == o) offered = NULL;
  g_ptr_array_unref(o->slides);
  if (o->bytes) g_bytes_unref(o->bytes);
  g_free(o);
}

void sl_clip_copy_slides(Sl *sl, const int *idx, int n) {
  sl_editor_commit_text(sl);
  if (n < 1) return;
  SlideOffer *o = g_new0(SlideOffer, 1);
  o->sl = sl;
  o->slides = g_ptr_array_new_with_free_func((GDestroyNotify)sl_slide_unref);
  for (int i = 0; i < n; i++) g_ptr_array_add(o->slides, sl_slide_ref(sl->pres->slides->pdata[idx[i]]));
  GtkTargetEntry e = {SLIDES_TARGET, 0, 0};
  GtkClipboard *cb = gtk_widget_get_clipboard(sl->root, GDK_SELECTION_CLIPBOARD);
  if (!gtk_clipboard_set_with_data(cb, &e, 1, slides_get, slides_drop, o)) { slides_drop(cb, o); return; }
  gtk_clipboard_set_can_store(cb, NULL, 0);
  offered = o;
}

typedef struct { GtkWidget *root; } Ask;

static Ask *ask_new(Sl *sl) {
  Ask *a = g_new(Ask, 1);
  a->root = g_object_ref(sl->root);
  g_object_set_data(G_OBJECT(sl->root), "sl-doc", sl);
  return a;
}

static Sl *ask_done(Ask *a) {
  Sl *sl = g_object_get_data(G_OBJECT(a->root), "sl-doc");
  g_object_unref(a->root);
  g_free(a);
  return sl && sl->doc->editing && !sl->presenting ? sl : NULL;
}

static int after_chosen(Sl *sl) {
  int n;
  const int *idx = sl_side_list(sl, &n);
  return n ? idx[n - 1] + 1 : sl->cur + 1;
}

static void got_slides(GtkClipboard *cb, GtkSelectionData *d, gpointer data) {
  Sl *sl = ask_done(data);
  int n = 0;
  const guchar *p = gtk_selection_data_get_data_with_length(d, &n);
  if (!sl) return;
  GBytes *b = p && n > 0 ? g_bytes_new(p, n) : NULL;
  GPtrArray *a = b ? sl_pptx_slides_paste(sl->pres, b) : NULL;
  if (b) g_bytes_unref(b);
  if (!a) { od_toast(sl->root, _("Не удалось вставить слайды")); return; }
  g_ptr_array_set_free_func(a, NULL);
  sl_editor_slides_insert(sl, a, after_chosen(sl));
  g_ptr_array_unref(a);
}

void sl_clip_closed(Sl *sl) {
  if (offered && offered->sl == sl) { pack(offered); offered->sl = NULL; g_ptr_array_set_size(offered->slides, 0); }
  g_object_set_data(G_OBJECT(sl->root), "sl-doc", NULL); }

static gboolean several(const SlShape *c) { return sl_shape_is_group(c) && !g_strcmp0(c->name, SEVERAL); }

static void settle(Sl *sl, SlShape *c) {
  SlSlide *s = sl_cur_slide(sl);
  if (c->x > sl->pres->width - 8 || c->x + c->w < 8) c->x = (sl->pres->width - c->w) / 2;
  if (c->y > sl->pres->height - 8 || c->y + c->h < 8) c->y = (sl->pres->height - c->h) / 2;
  SlShape first = *c;
  if (several(c)) { first = *c->children[0]; sl_member_place(c, &first); }
  double ax = first.x - c->x, ay = first.y - c->y;
  double x = c->x, y = c->y;
  for (int i = 0; i < s->n_shapes && x + 8 < sl->pres->width && y + 8 < sl->pres->height; i++) {
    const SlShape *q = s->shapes[i];
    if (fabs(q->x - x - ax) > 1 || fabs(q->y - y - ay) > 1 || fabs(q->w - first.w) > 1) continue;
    x += 12;
    y += 12;
    i = -1;
  }
  if (x + 8 >= sl->pres->width || y + 8 >= sl->pres->height || (fabs(x - c->x) < .1 && fabs(y - c->y) < .1)) return;
  c->x = x;
  c->y = y;
  c->dirty |= SL_DIRTY_XFRM;
}

static void got_shape(GtkClipboard *cb, GtkSelectionData *d, gpointer data) {
  Sl *sl = ask_done(data);
  int n = 0;
  const guchar *p = gtk_selection_data_get_data_with_length(d, &n);
  if (!sl || !p || n <= 0) return;
  GBytes *b = g_bytes_new(p, n);
  SlSlide *tmp = sl_slide_copy(sl_cur_slide(sl));
  SlShape *c = sl_pptx_clip_paste(sl->pres, tmp, b);
  g_bytes_unref(b);
  int next = tmp->next_id;
  sl_slide_unref(tmp);
  if (!c) { od_toast(sl->root, _("Не удалось вставить объект")); return; }
  double x = c->x, y = c->y;
  settle(sl, c);
  if (x != c->x || y != c->y) c->dirty |= SL_DIRTY_XFRM;
  sl_editor_insert(sl, c, next);
  if (!several(c)) return;
  int at = sl->sel, n_new = sl_slide_ungroup(sl_editor_mut(sl, sl->cur), at), *idx = g_new(int, n_new);
  for (int i = 0; i < n_new; i++) idx[i] = at + i;
  sl_sel_set(sl, idx, n_new, -1);
  g_free(idx);
  sl_editor_end(sl);
}

static SlShape *text_table(Sl *sl, const char *text) {
  char *t = g_strdelimit(g_strdup(text), "\r", '\n');
  char **l = g_strsplit(t, "\n", -1);
  g_free(t);
  int rows = 0, cols = 0;
  gboolean ok = TRUE;
  for (int i = 0; l[i] && ok; i++) {
    if (!*l[i]) continue;
    int c = 1;
    for (const char *p = l[i]; *p; p++) c += *p == '\t';
    if (rows && c != cols) ok = FALSE;
    cols = c;
    rows++;
  }
  SlShape *sh = ok && cols > 1 && rows >= 1 && rows <= 40 && cols <= 20 ? sl_pptx_new_table(sl->pres, sl_cur_slide(sl), rows, cols) : NULL;
  if (sh && sh->table) {
    int r = 0;
    double w = sl->pres->width * .86 / cols;
    for (int i = 0; l[i]; i++) {
      if (!*l[i]) continue;
      char **c = g_strsplit(l[i], "\t", -1);
      for (int k = 0; k < cols && c[k]; k++) {
        SlCell *cell = &sh->table->cells[r * cols + k];
        SlPara *p = cell->text && cell->text->n_paras ? &cell->text->paras[0] : NULL;
        if (!p) continue;
        SlRun *run = p->n_runs ? &p->runs[0] : sl_para_add_run(p, "");
        if (p->end_size > 0) run->size = p->end_size;
        g_free(run->text);
        run->text = g_strdup(c[k]);
        cell->dirty |= SL_DIRTY_TEXT;
      }
      g_strfreev(c);
      r++;
    }
    for (int k = 0; k < cols; k++) sh->table->col_w[k] = w;
    sl_table_restyle(sh->table);
    sh->dirty |= SL_DIRTY_TABLE | SL_DIRTY_XFRM;
    sl_shape_text_changed(sl->pres, sh);
    sh->x = (sl->pres->width - sh->w) / 2;
    sh->y = MAX((sl->pres->height - sh->h) / 2, 0);
  }
  g_strfreev(l);
  return sh;
}

static void got_text(GtkClipboard *cb, const char *text, gpointer data) {
  Sl *sl = ask_done(data);
  if (!sl || !text) return;
  char *t = g_utf8_make_valid(text, MIN(strlen(text), 200000)), *w = t;
  for (char *c = t; *c; c++) if ((guchar)*c >= 0x20 || *c == '\n' || *c == '\t' || *c == '\r') *w++ = *c;
  *w = 0;
  g_strchomp(t);
  if (*t) {
    SlShape *sh = text_table(sl, t);
    if (sh) { settle(sl, sh); sl_editor_insert(sl, sh, 0); }
    else {
      char **p = g_strsplit(t, "\r\n", -1), *n = g_strjoinv("\n", p);
      sl_editor_insert_text(sl, n);
      g_strfreev(p);
      g_free(n);
    }
  }
  g_free(t);
}

static void got_image(GtkClipboard *cb, GdkPixbuf *p, gpointer data) {
  Sl *sl = ask_done(data);
  char *buf = NULL;
  gsize n = 0;
  if (!sl || !p || !gdk_pixbuf_save_to_buffer(p, &buf, &n, "png", NULL, NULL)) return;
  GBytes *b = g_bytes_new_take(buf, n);
  sl_editor_insert_image(sl, b, "png", _("Изображение"), gdk_pixbuf_get_width(p), gdk_pixbuf_get_height(p));
  g_bytes_unref(b);
}

static void got_uris(GtkClipboard *cb, char **uris, gpointer data) {
  Ask *a = data;
  Sl *sl = g_object_get_data(G_OBJECT(a->root), "sl-doc");
  int added = 0;
  for (int i = 0; sl && uris && uris[i] && i < 20; i++) {
    char *f = g_filename_from_uri(uris[i], NULL, NULL);
    if (f && sl->doc->editing) added += sl_editor_insert_file(sl, f);
    g_free(f);
  }
  if (added || !sl) { ask_done(a); return; }
  gtk_clipboard_request_text(cb, got_text, a);
}

static void got_targets(GtkClipboard *cb, GdkAtom *t, int n, gpointer data) {
  Ask *a = data;
  gboolean shape = FALSE, uris = FALSE, slides = FALSE;
  for (int i = 0; t && i < n; i++) {
    slides |= t[i] == gdk_atom_intern_static_string(SLIDES_TARGET);
    shape |= t[i] == gdk_atom_intern_static_string(SHAPE_TARGET);
    uris |= t[i] == gdk_atom_intern_static_string("text/uri-list");
  }
  if (slides) gtk_clipboard_request_contents(cb, gdk_atom_intern_static_string(SLIDES_TARGET), got_slides, a);
  else if (shape) gtk_clipboard_request_contents(cb, gdk_atom_intern_static_string(SHAPE_TARGET), got_shape, a);
  else if (uris) gtk_clipboard_request_uris(cb, got_uris, a);
  else if (t && gtk_targets_include_text(t, n)) gtk_clipboard_request_text(cb, got_text, a);
  else if (t && gtk_targets_include_image(t, n, FALSE)) gtk_clipboard_request_image(cb, got_image, a);
  else ask_done(a);
}

void sl_clip_paste(Sl *sl) {
  if (offered && offered->sl == sl) {
    GPtrArray *a = g_ptr_array_new();
    for (guint i = 0; i < offered->slides->len; i++) g_ptr_array_add(a, sl_slide_duplicate(offered->slides->pdata[i]));
    sl_editor_slides_insert(sl, a, after_chosen(sl));
    g_ptr_array_unref(a);
    return;
  }
  gtk_clipboard_request_targets(gtk_widget_get_clipboard(sl->canvas, GDK_SELECTION_CLIPBOARD), got_targets, ask_new(sl));
}

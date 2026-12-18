#include "slides.h"
#include "model.h"
#include "corners.h"
#include "cutout.h"
#include "../i18n.h"
#include "../ui.h"
#include <math.h>
#include <string.h>

gboolean sl_pic_holds(const SlShape *sh) {
  if (!sh || sh->kind != SL_SHAPE_SP || sh->is_line || sh->ph || sh->pinned || sh->locked || sh->geom || sh->smart || sh->table ||
      sh->media || sh->chart || sh->n_children)
    return FALSE;
  if (sh->text) {
    char *t = sl_text_plain(sh->text);
    gboolean empty = !t || !*g_strstrip(t);
    g_free(t);
    if (!empty) return FALSE;
  }
  return TRUE;
}

void sl_pic_frame_from(SlShape *pic, const SlShape *shape) {
  g_free(pic->prst);
  pic->prst = g_strdup(shape->prst ? shape->prst : "rect");
  memcpy(pic->adj, shape->adj, sizeof pic->adj);
  memcpy(pic->corner, shape->corner, sizeof pic->corner);
  g_free(pic->geom_src);
  pic->geom_src = g_strdup(shape->geom_src);
  sl_fill_clear(&pic->line.fill);
  pic->line = shape->line;
  sl_fill_copy(&pic->line.fill, &shape->line.fill);
  pic->shadow = shape->shadow;
  pic->flip_h = shape->flip_h;
  pic->flip_v = shape->flip_v;
}

gboolean sl_pic_framed(const SlShape *pic) {
  return pic && pic->kind == SL_SHAPE_PIC && !pic->media &&
         ((pic->prst && strcmp(pic->prst, "rect")) || pic->geom_src || pic->geom || sl_corners_own(pic));
}

static SlShape *selected(Sl *sl, int *at) {
  SlSlide *s = sl_cur_slide(sl);
  int n = 0;
  sl_sel_list(sl, &n);
  if (!s || n != 1 || sl->sel < 0 || sl->sel >= s->n_shapes) return NULL;
  if (at) *at = sl->sel;
  return s->shapes[sl->sel];
}

void sl_pic_into(Sl *sl) {
  if (!sl_pic_holds(selected(sl, NULL))) return;
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Поместить картинку в фигуру"), GTK_WINDOW(gtk_widget_get_toplevel(sl->root)),
                                                        GTK_FILE_CHOOSER_ACTION_OPEN, _("Открыть"), _("Отмена"));
  GtkFileFilter *f = gtk_file_filter_new();
  gtk_file_filter_set_name(f, _("Изображения"));
  gtk_file_filter_add_pixbuf_formats(f);
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(n), f);
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) {
    char *file = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
    if (file && sl_pic_holds(selected(sl, NULL)) && !sl_editor_insert_file(sl, file)) od_toast(sl->root, _("Не удалось открыть изображение"));
    g_free(file);
  }
  g_object_unref(n);
}

void sl_pic_out(Sl *sl) {
  int at;
  SlShape *old = selected(sl, &at);
  if (!sl_pic_framed(old) || old->pinned || old->locked || !old->image) return;
  double iw = 0, ih = 0;
  if (!sl_media_size(sl->pres, old->image, &iw, &ih) || iw <= 0 || ih <= 0) { iw = old->w; ih = old->h; }
  sl_editor_push(sl);
  SlSlide *s = sl_editor_mut(sl, sl->cur);
  old = s->shapes[at];
  SlShape *fr = sl_shape_new(SL_SHAPE_SP);
  fr->prst = g_strdup(old->prst ? old->prst : "rect");
  memcpy(fr->adj, old->adj, sizeof fr->adj);
  memcpy(fr->corner, old->corner, sizeof fr->corner);
  fr->geom_src = g_strdup(old->geom_src);
  fr->name = g_strdup(_("Рамка"));
  fr->x = old->x; fr->y = old->y; fr->w = old->w; fr->h = old->h; fr->rot = old->rot;
  fr->flip_h = old->flip_h; fr->flip_v = old->flip_v;
  fr->id = old->id;
  sl_fill_solid(&fr->fill, sl_rgb(0xdfe3e8));
  fr->line = old->line;
  sl_fill_copy(&fr->line.fill, &old->line.fill);
  fr->dirty = SL_DIRTY_XFRM | SL_DIRTY_FILL | SL_DIRTY_LINE | SL_DIRTY_GEOM;
  SlShape *pic = sl_shape_new(SL_SHAPE_PIC);
  pic->image = g_strdup(old->image);
  pic->image_orig = g_strdup(old->image_orig);
  pic->image_alpha = old->image_alpha;
  pic->prst = g_strdup("rect");
  pic->name = g_strdup(old->name);
  double k = MIN(old->w / iw, old->h / ih);
  pic->w = iw * k;
  pic->h = ih * k;
  pic->x = old->x + (old->w - pic->w) / 2;
  pic->y = old->y + (old->h - pic->h) / 2;
  pic->rot = old->rot;
  pic->id = s->next_id++;
  pic->dirty = SL_DIRTY_XFRM | SL_DIRTY_PICTURE;
  s->shapes[at] = fr;
  sl_shape_free(old);
  sl_slide_add(s, pic);
  int top = s->n_shapes - 1;
  sl_sel_set(sl, &top, 1, top);
  sl_editor_end(sl);
}

void sl_pic_restore(Sl *sl) {
  int at;
  SlShape *sh = selected(sl, &at);
  if (!sh || sh->kind != SL_SHAPE_PIC || !sh->image_orig || sh->pinned || !sl_pres_media(sl->pres, sh->image_orig)) return;
  sl_editor_push(sl);
  SlSlide *s = sl_editor_mut(sl, sl->cur);
  sh = s->shapes[at];
  g_free(sh->image);
  sh->image = sh->image_orig;
  sh->image_orig = NULL;
  sh->dirty |= SL_DIRTY_IMAGE;
  sl_editor_end(sl);
}

typedef struct {
  Sl *sl;
  SlCut *cut;
  int slide, id;
  char *start;
  gboolean stepped;
  gboolean closing;
  GPtrArray *temp;
} Cutting;

static Cutting *now;

static int index_of(SlSlide *s, int id) {
  for (int i = 0; s && i < s->n_shapes; i++) if (s->shapes[i]->id == id) return i;
  return -1;
}

static char *new_part(SlPres *p, const char *stem) {
  char *part = NULL;
  while (!part || sl_pres_media(p, part)) {
    g_free(part);
    part = g_strdup_printf("ppt/media/%s%08x.png", stem, g_random_int());
  }
  return part;
}

static gboolean show_part(Cutting *c, const char *part, const char *orig) {
  Sl *sl = c->sl;
  if (sl->cur != c->slide || index_of(sl_cur_slide(sl), c->id) < 0) return FALSE;
  SlSlide *s = sl_editor_begin(sl, c->stepped);
  c->stepped = TRUE;
  SlShape *sh = s->shapes[index_of(s, c->id)];
  g_free(sh->image);
  sh->image = g_strdup(part);
  if (orig && !sh->image_orig) sh->image_orig = g_strdup(orig);
  sh->dirty |= SL_DIRTY_IMAGE;
  sl_editor_end(sl);
  return TRUE;
}

static cairo_status_t to_array(void *a, const unsigned char *d, unsigned n) { g_byte_array_append(a, d, n); return CAIRO_STATUS_SUCCESS; }

static void cut_preview(SlCut *cut, cairo_surface_t *look, gpointer data) {
  Cutting *c = data;
  if (!look) return;
  GByteArray *a = g_byte_array_new();
  if (cairo_surface_write_to_png_stream(look, to_array, a) != CAIRO_STATUS_SUCCESS) { g_byte_array_unref(a); return; }
  GBytes *b = g_byte_array_free_to_bytes(a);
  char *part = new_part(c->sl->pres, "odcut");
  sl_pres_add_media(c->sl->pres, part, b);
  g_bytes_unref(b);
  g_ptr_array_add(c->temp, part);
  show_part(c, part, NULL);
}

static void cut_done(SlCut *cut, GBytes *png, gpointer data) {
  Cutting *c = data;
  Sl *sl = c->sl;
  now = NULL;
  if (png) {
    char *part = new_part(sl->pres, "od");
    sl_pres_add_media(sl->pres, part, png);
    if (!show_part(c, part, c->start) && c->stepped) png = NULL;
    g_free(part);
  }
  if (c->closing) png = NULL;
  if (!png && c->stepped && sl->undo->len && !c->closing) {
    sl_editor_undo(sl);
    if (sl->redo->len) g_ptr_array_remove_index(sl->redo, sl->redo->len - 1);
  }
  for (guint i = 0; i < c->temp->len; i++) g_hash_table_remove(sl->pres->media, c->temp->pdata[i]);
  g_ptr_array_unref(c->temp);
  g_free(c->start);
  if (!c->closing) sl_view_redraw(sl);
  g_free(c);
}

void sl_pic_cutout(Sl *sl) {
  int at;
  SlShape *sh = selected(sl, &at);
  if (now || !sh || sh->kind != SL_SHAPE_PIC || !sh->image || sh->media || sh->pinned || sh->locked) return;
  sl_editor_commit_text(sl);
  const char *from = sh->image_orig && sl_pres_media(sl->pres, sh->image_orig) ? sh->image_orig : sh->image;
  GBytes *b = sl_pres_media(sl->pres, from);
  char *lower = g_ascii_strdown(from, -1);
  gboolean drawing = g_str_has_suffix(lower, ".svg") || g_str_has_suffix(lower, ".emf") || g_str_has_suffix(lower, ".wmf");
  g_free(lower);
  int w = 0, h = 0, stride = 0;
  guint8 *rgba = b && !drawing ? sl_cutout_decode(b, SL_CUTOUT_MAX, &w, &h, &stride) : NULL;
  if (!rgba) { od_toast(sl->root, _("Фон этой картинки убрать нельзя")); return; }
  Cutting *c = g_new0(Cutting, 1);
  c->sl = sl;
  c->slide = sl->cur;
  c->id = sh->id;
  c->start = g_strdup(sh->image_orig ? sh->image_orig : sh->image);
  c->temp = g_ptr_array_new_with_free_func(g_free);
  double ox, oy, sc;
  sl_view_geometry(sl, &ox, &oy, &sc);
  GdkRectangle r = {(int)(ox + (sh->x + sh->w / 2) * sc), (int)(oy + sh->y * sc), 1, 1};
  static const SlCutHooks hooks = {cut_preview, cut_done};
  now = c;
  c->cut = sl_cut_open(sl->canvas, &r, rgba, w, h, stride, &hooks, c);
  if (!c->cut) { now = NULL; g_ptr_array_unref(c->temp); g_free(c->start); g_free(c); }
}

gboolean sl_pic_cutting(Sl *sl) { return now && now->sl == sl; }

char *sl_pic_cut_hold(Sl *sl) {
  if (!sl_pic_cutting(sl) || !now->stepped || !sl->pres || now->slide >= (int)sl->pres->slides->len) return NULL;
  SlSlide *s = sl->pres->slides->pdata[now->slide];
  int i = index_of(s, now->id);
  if (i < 0) return NULL;
  char *was = s->shapes[i]->image;
  s->shapes[i]->image = g_strdup(now->start);
  return was;
}

void sl_pic_cut_release(Sl *sl, char *was) {
  if (!was) return;
  SlSlide *s = sl->pres->slides->pdata[now->slide];
  SlShape *sh = s->shapes[index_of(s, now->id)];
  g_free(sh->image);
  sh->image = was;
}

gboolean sl_pic_cut_press(Sl *sl, GdkEventButton *e) {
  if (!sl_pic_cutting(sl)) return FALSE;
  SlSlide *s = sl_cur_slide(sl);
  int i = index_of(s, now->id);
  if (i < 0 || e->button != 1 || e->type != GDK_BUTTON_PRESS) return TRUE;
  const SlShape *sh = s->shapes[i];
  double ox, oy, sc;
  sl_view_geometry(sl, &ox, &oy, &sc);
  double x = (e->x - ox) / sc - (sh->x + sh->w / 2), y = (e->y - oy) / sc - (sh->y + sh->h / 2);
  double a = -sh->rot * G_PI / 180, lx = x * cos(a) - y * sin(a), ly = x * sin(a) + y * cos(a);
  double u = lx / MAX(sh->w, 1e-6) + .5, v = ly / MAX(sh->h, 1e-6) + .5;
  if (u < 0 || u > 1 || v < 0 || v > 1) return TRUE;
  if (sh->flip_h) u = 1 - u;
  if (sh->flip_v) v = 1 - v;
  double fx = sh->crop_l + u * (1 - sh->crop_l - sh->crop_r), fy = sh->crop_t + v * (1 - sh->crop_t - sh->crop_b);
  sl_cut_click(now->cut, fx, fy);
  return TRUE;
}

gboolean sl_pic_cut_key(Sl *sl, GdkEventKey *e) {
  if (!sl_pic_cutting(sl)) return FALSE;
  guint k = gdk_keyval_to_lower(e->keyval);
  if (k == GDK_KEY_Escape || k == GDK_KEY_Return || k == GDK_KEY_KP_Enter) sl_cut_finish(now->cut, k != GDK_KEY_Escape);
  return !e->is_modifier;
}

void sl_pic_cut_stop(Sl *sl) {
  if (!sl_pic_cutting(sl)) return;
  now->closing = TRUE;
  sl_cut_finish(now->cut, FALSE);
}

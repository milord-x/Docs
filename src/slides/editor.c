#include "slides.h"
#include "corners.h"
#include "spelling.h"
#include "geom.h"
#include "pptx.h"
#include "ui.h"
#include "theme.h"
#include "i18n.h"
#include <librsvg/rsvg.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define DEG (G_PI / 180.0)
#define HANDLE 4.5
#define UNDO_MAX 100

typedef enum { D_NONE, D_MOVE, D_SIZE, D_TURN, D_SCALE, D_RUBBER, D_CROP, D_CORNER } SlDrag;
#define H_TURN 8
#define H_CORNER 16

static void update_bar(Sl *sl);
static void start_text_edit(Sl *sl, int idx, double wx, double wy);

static SlSnapshot *snap_take(Sl *sl) {
  SlSnapshot *s = g_new0(SlSnapshot, 1);
  s->slides = g_ptr_array_new_with_free_func((GDestroyNotify)sl_slide_unref);
  for (guint i = 0; i < sl->pres->slides->len; i++) g_ptr_array_add(s->slides, sl_slide_ref(sl->pres->slides->pdata[i]));
  s->cur = sl->cur;
  s->sel = sl->sel;
  int n;
  const int *idx = sl_sel_list(sl, &n);
  s->sels = g_array_new(FALSE, FALSE, sizeof(int));
  if (n) g_array_append_vals(s->sels, idx, n);
  SlPres *p = sl->pres;
  s->w = p->width; s->h = p->height; s->k = p->xf_k; s->dx = p->xf_dx; s->dy = p->xf_dy;
  return s;
}

static void snap_free(gpointer p) {
  SlSnapshot *s = p;
  g_ptr_array_unref(s->slides);
  g_array_unref(s->sels);
  g_free(s);
}

static void snap_restore(Sl *sl, SlSnapshot *s) {
  SlPres *p = sl->pres;
  p->width = s->w; p->height = s->h; p->xf_k = s->k; p->xf_dx = s->dx; p->xf_dy = s->dy;
  g_ptr_array_set_size(sl->pres->slides, 0);
  for (guint i = 0; i < s->slides->len; i++) g_ptr_array_add(sl->pres->slides, sl_slide_ref(s->slides->pdata[i]));
  sl->cur = CLAMP(s->cur, 0, (int)sl->pres->slides->len - 1);
  sl->sel = s->sel;
  if (sl->sels) g_array_unref(sl->sels);
  sl->sels = g_array_ref(s->sels);
  sl->crop = -1;
  SlSlide *cur = sl_cur_slide(sl);
  if (!cur || sl->sel >= cur->n_shapes) sl->sel = -1;
  const SlShape *sh = sl->sel >= 0 ? cur->shapes[sl->sel] : NULL;
  if (!sh || !sh->table || sl->cell_r >= sh->table->rows || sl->cell_c >= sh->table->cols) sl->cell_r = sl->cell_c = -1;
}

static guint pushes;

static void push_undo(Sl *sl) {
  sl->notes_typing = FALSE;
  pushes++;
  sl_ai_clear(sl);
  g_ptr_array_add(sl->undo, snap_take(sl));
  if (sl->undo->len > UNDO_MAX) g_ptr_array_remove_index(sl->undo, 0);
  g_ptr_array_set_size(sl->redo, 0);
  od_doc_set_modified(sl->doc, TRUE);
}

static SlSlide *mut_slide(Sl *sl, int idx) {
  SlSlide *s = sl->pres->slides->pdata[idx];
  if (s->ref > 1) {
    SlSlide *c = sl_slide_copy(s);
    sl->pres->slides->pdata[idx] = c;
    sl_slide_unref(s);
    s = c;
  }
  s->dirty = TRUE;
  sl_slide_touch(s);
  return s;
}

static SlSlide *mut(Sl *sl) { return mut_slide(sl, sl->cur); }

SlSlide *sl_editor_begin(Sl *sl, gboolean join) {
  if (!join) push_undo(sl);
  return mut(sl);
}

static void changed(Sl *sl) {
  sl_view_changed(sl);
  update_bar(sl);
}

void sl_editor_end(Sl *sl) { changed(sl); }

void sl_editor_push(Sl *sl) { push_undo(sl); }
SlSlide *sl_editor_mut(Sl *sl, int idx) { return mut_slide(sl, idx); }

static void undo_redo(Sl *sl, gboolean redo) {
  pushes++;
  sl_side_pick(sl, NULL, 0, sl->cur);
  sl_editor_commit_text(sl);
  sl->notes_typing = FALSE;
  sl_ai_clear(sl);
  GPtrArray *from = redo ? sl->redo : sl->undo, *to = redo ? sl->undo : sl->redo;
  if (!from->len) return;
  g_ptr_array_add(to, snap_take(sl));
  SlSnapshot *s = g_ptr_array_steal_index(from, from->len - 1);
  snap_restore(sl, s);
  snap_free(s);
  od_doc_set_modified(sl->doc, TRUE);
  changed(sl);
  sl_view_show_current(sl);
}

void sl_editor_undo(Sl *sl) { undo_redo(sl, FALSE); }

void sl_editor_swap_slides(Sl *sl, GPtrArray *slides, int cur) {
  push_undo(sl);
  GPtrArray *a = sl->pres->slides;
  for (guint i = 0; i < slides->len; i++) sl_slide_ref(slides->pdata[i]);
  g_ptr_array_set_size(a, 0);
  for (guint i = 0; i < slides->len; i++) g_ptr_array_add(a, slides->pdata[i]);
  sl->cur = CLAMP(cur, 0, (int)a->len - 1);
  sl_editor_slide_changed(sl);
  changed(sl);
  sl_view_show_current(sl);
}

void sl_editor_notes_typed(Sl *sl, const char *text) {
  gboolean first = !sl->notes_typing;
  if (first) push_undo(sl);
  sl->notes_typing = TRUE;
  SlSlide *s = sl->pres->slides->pdata[sl->cur];
  if (s->ref > 1) s = mut(sl);
  s->dirty = s->notes_dirty = TRUE;
  g_free(s->notes);
  s->notes = *text ? g_strdup(text) : NULL;
  if (first) changed(sl);
}

static SlShape *sel_shape(Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  return s && sl->sel >= 0 && sl->sel < s->n_shapes ? s->shapes[sl->sel] : NULL;
}

static void to_local(const SlShape *sh, double px, double py, double *lx, double *ly) {
  double cx = sh->x + sh->w / 2, cy = sh->y + sh->h / 2, a = -sh->rot * DEG;
  double dx = px - cx, dy = py - cy;
  *lx = dx * cos(a) - dy * sin(a) + sh->w / 2;
  *ly = dx * sin(a) + dy * cos(a) + sh->h / 2;
}

static void to_world(const SlShape *sh, double lx, double ly, double *px, double *py) {
  double cx = sh->x + sh->w / 2, cy = sh->y + sh->h / 2, a = sh->rot * DEG;
  double dx = lx - sh->w / 2, dy = ly - sh->h / 2;
  *px = cx + dx * cos(a) - dy * sin(a);
  *py = cy + dx * sin(a) + dy * cos(a);
}

static void widget_to_slide(Sl *sl, double wx, double wy, double *x, double *y) {
  double ox, oy, sc;
  sl_view_geometry(sl, &ox, &oy, &sc);
  *x = (wx - ox) / sc;
  *y = (wy - oy) / sc;
}

static gboolean is_line_shape(const SlShape *sh) { return sh->is_line && fabs(sh->rot) < 0.01; }

static gboolean is_table(const SlShape *sh) { return sh && sh->kind == SL_SHAPE_TABLE && sh->table && !sh->locked; }

static gboolean can_resize(const SlShape *sh) { return sh->kind != SL_SHAPE_TABLE || is_table(sh); }

static int text_member(const SlShape *g, double x, double y, gboolean point) {
  int first = -1;
  for (int i = g->n_children - 1; i >= 0; i--) {
    const SlShape *c = g->children[i];
    if (c->kind != SL_SHAPE_SP || c->is_line || c->locked || c->hidden || !c->text) continue;
    first = i;
    if (!point) continue;
    SlShape at = *c;
    sl_member_place(g, &at);
    double lx, ly;
    to_local(&at, x, y, &lx, &ly);
    if (lx >= 0 && ly >= 0 && lx <= at.w && ly <= at.h) return i;
  }
  return point ? -1 : first;
}

static gboolean can_turn(const SlShape *sh) { return !sh->smart && !sh->pinned && !is_line_shape(sh) && sh->kind != SL_SHAPE_TABLE && sh->kind != SL_SHAPE_CHART && sh->kind != SL_SHAPE_OTHER; }

gboolean sl_shape_picture_place(const SlShape *sh) {
  return sh && sh->ph == SL_PH_PIC && sh->kind == SL_SHAPE_SP && !sh->locked && !sh->pinned && (!sh->text || !sh->text->n_paras || (sh->text->n_paras == 1 && sh->text->paras[0].n_runs <= 1 && (!sh->text->paras[0].n_runs || !sh->text->paras[0].runs[0].text || !*sh->text->paras[0].runs[0].text)));
}

static gboolean can_edit_text(const SlShape *sh) {
  if (sh && sh->smart) return TRUE;
  if (sl_shape_is_group(sh)) return text_member(sh, 0, 0, FALSE) >= 0;
  return sh && !sh->locked && !sh->is_line && (sh->kind == SL_SHAPE_SP || is_table(sh)) && !sl_shape_picture_place(sh);
}

static SlText **text_slot(SlShape *sh, int r, int c) {
  if (sh->smart || sl_shape_is_group(sh)) return r >= 0 && r < sh->n_children ? &sh->children[r]->text : NULL;
  if (!is_table(sh)) return &sh->text;
  SlTable *t = sh->table;
  return r >= 0 && c >= 0 && r < t->rows && c < t->cols ? &t->cells[r * t->cols + c].text : NULL;
}

static gboolean table_cell_at(Sl *sl, const SlShape *sh, double lx, double ly, int *r, int *c) {
  const SlTable *t = sh->table;
  double *cx = g_new(double, t->cols + 1), *ry = g_new(double, t->rows + 1);
  sl_table_layout(sl->pres, t, cx, ry);
  gboolean found = FALSE;
  for (int i = 0; i < t->rows && !found; i++)
    for (int k = 0; k < t->cols && !found; k++) {
      const SlCell *cell = &t->cells[i * t->cols + k];
      if (cell->merged) continue;
      double x1 = cx[MIN(k + cell->grid_span, t->cols)], y1 = ry[MIN(i + cell->row_span, t->rows)];
      if (lx >= cx[k] && lx <= x1 && ly >= ry[i] && ly <= y1) { *r = i; *c = k; found = TRUE; }
    }
  g_free(cx);
  g_free(ry);
  return found;
}

static gboolean table_cell_box(Sl *sl, const SlShape *sh, int r, int c, double box[4]) {
  const SlTable *t = sh->table;
  if (r < 0 || c < 0 || r >= t->rows || c >= t->cols) return FALSE;
  double *cx = g_new(double, t->cols + 1), *ry = g_new(double, t->rows + 1);
  sl_table_layout(sl->pres, t, cx, ry);
  const SlCell *cell = &t->cells[r * t->cols + c];
  box[0] = cx[c];
  box[1] = ry[r];
  box[2] = cx[MIN(c + cell->grid_span, t->cols)] - cx[c];
  box[3] = ry[MIN(r + cell->row_span, t->rows)] - ry[r];
  g_free(cx);
  g_free(ry);
  return TRUE;
}

static void refit(SlPres *p, SlShape *sh) {
  SlTable *t = sh->table;
  double *cx = g_new(double, t->cols + 1), *ry = g_new(double, t->rows + 1);
  sl_table_layout(p, t, cx, ry);
  if (fabs(sh->w - cx[t->cols]) > 0.01 || fabs(sh->h - ry[t->rows]) > 0.01) sh->dirty |= SL_DIRTY_XFRM;
  sh->w = cx[t->cols];
  sh->h = ry[t->rows];
  g_free(cx);
  g_free(ry);
}

static void table_refit(Sl *sl, SlShape *sh) { refit(sl->pres, sh); }

void sl_shape_text_changed(SlPres *p, SlShape *sh) {
  if (sh->table) { refit(p, sh); return; }
  SlText *t = sh->text;
  if (!t || sh->is_line) return;
  double box[4];
  sl_shape_text_box(sh, sh->w, sh->h, box);
  if (t->autofit == SL_AUTOFIT_SHRINK) {
    float scale = t->font_scale, red = t->spc_reduction;
    sl_text_fit(p, t, box[2], box[3]);
    if (scale <= 0) scale = 1;
    if (fabs(scale - t->font_scale) > .001 || fabs(red - t->spc_reduction) > .001) t->fit_dirty = TRUE;
  } else if (t->autofit == SL_AUTOFIT_RESIZE || (sh->ph == SL_PH_NONE && sh->fill.type == SL_FILL_NONE && sh->line.fill.type == SL_FILL_NONE)) {
    if (t->vert) return;
    double h = sl_text_height(p, t, box[2]) * (box[3] > 1 ? sh->h / box[3] : 1);
    if (h > sh->h + 0.5 || (t->autofit == SL_AUTOFIT_RESIZE && fabs(h - sh->h) > 0.5)) {
      sh->h = h;
      sh->dirty |= SL_DIRTY_XFRM;
    }
  }
}

static const int handle_dir[8][2] = {{-1, -1}, {0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}};

static void handle_local(const SlShape *sh, int i, double *lx, double *ly) {
  *lx = (handle_dir[i][0] + 1) * sh->w / 2;
  *ly = (handle_dir[i][1] + 1) * sh->h / 2;
}

static void line_points(const SlShape *sh, double *x0, double *y0, double *x1, double *y1) {
  *x0 = sh->flip_h ? sh->x + sh->w : sh->x;
  *x1 = sh->flip_h ? sh->x : sh->x + sh->w;
  *y0 = sh->flip_v ? sh->y + sh->h : sh->y;
  *y1 = sh->flip_v ? sh->y : sh->y + sh->h;
}

#define TURN_GAP 24

static void turn_place(const SlShape *sh, double ox, double oy, double sc, double *x, double *y) {
  double px, py;
  to_world(sh, sh->w / 2, sh->h + TURN_GAP / sc, &px, &py);
  *x = ox + px * sc;
  *y = oy + py * sc;
}

static gboolean several_turn_place(Sl *sl, const SlRect *b, double ox, double oy, double sc, double *x, double *y) {
  int n, free = 0;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; i < n; i++) {
    const SlShape *q = s->shapes[idx[i]];
    if (q->pinned) continue;
    if (!can_turn(q) && !is_line_shape(q)) return FALSE;
    free++;
  }
  *x = ox + (b->x + b->w / 2) * sc;
  *y = oy + (b->y + b->h) * sc + TURN_GAP;
  return free > 0;
}

static void box_corner(const SlRect *b, int i, double *x, double *y) {
  *x = b->x + (handle_dir[i][0] + 1) * b->w / 2;
  *y = b->y + (handle_dir[i][1] + 1) * b->h / 2;
}

static gboolean side_shown(const SlShape *sh, int i, double sc) { return i % 2 == 0 || (i == 1 || i == 5 ? sh->w * sc : sh->h * sc) >= 36; }

static int corner_dots(Sl *sl, const SlShape *sh, double pts[SL_CORNERS_MAX * 2]) {
  double ox, oy, sc;
  sl_view_geometry(sl, &ox, &oy, &sc);
  if (!sh || sl_sel_count(sl) != 1 || sl->crop >= 0 || sl->edit_shape >= 0 || sh->pinned || sh->locked || sh->smart || sh->media ||
      !sl_corners_shown(sh, sc))
    return 0;
  SlCorner c[SL_CORNERS_MAX];
  int n = sl_corners_get(sh, c);
  for (int k = 0; k < n; k++) {
    double lx, ly, x, y;
    sl_corner_dot(sh, &c[k], sc, &lx, &ly);
    to_world(sh, lx, ly, &x, &y);
    pts[k * 2] = ox + x * sc;
    pts[k * 2 + 1] = oy + y * sc;
  }
  return n;
}

static int hit_dot(Sl *sl, const SlShape *sh, double wx, double wy) {
  double p[SL_CORNERS_MAX * 2];
  int n = corner_dots(sl, sh, p), best = -1;
  double d = 7;
  for (int k = 0; k < n; k++) if (hypot(p[k * 2] - wx, p[k * 2 + 1] - wy) <= d) { d = hypot(p[k * 2] - wx, p[k * 2 + 1] - wy); best = k; }
  return best >= 0 ? H_CORNER + best : -1;
}

static int hit_handle(Sl *sl, double wx, double wy) {
  SlShape *sh = sl->crop >= 0 ? sl_crop_shape(sl) : sel_shape(sl);
  if (!sh) return -1;
  double ox, oy, sc;
  sl_view_geometry(sl, &ox, &oy, &sc);
  if (sl_sel_count(sl) > 1) {
    SlRect b;
    sl_sel_box(sl, &b);
    for (int i = 0; i < 8; i += 2) {
      double x, y;
      box_corner(&b, i, &x, &y);
      if (hypot(ox + x * sc - wx, oy + y * sc - wy) <= 8) return i;
    }
    double x, y;
    return several_turn_place(sl, &b, ox, oy, sc, &x, &y) && hypot(x - wx, y - wy) <= 11 ? H_TURN : -1;
  }
  if (!can_resize(sh) || (sh->pinned && sl->crop < 0)) return -1;
  if (is_line_shape(sh)) {
    double p[4];
    line_points(sh, &p[0], &p[1], &p[2], &p[3]);
    for (int i = 0; i < 2; i++)
      if (hypot(ox + p[i * 2] * sc - wx, oy + p[i * 2 + 1] * sc - wy) <= 8) return i ? 4 : 0;
    return -1;
  }
  if (can_turn(sh) && sl->crop < 0) {
    double x, y;
    turn_place(sh, ox, oy, sc, &x, &y);
    if (hypot(x - wx, y - wy) <= 11) return H_TURN;
  }
  for (int pass = 0; pass < 2; pass++)
    for (int i = pass; i < 8; i += 2) {
      double lx, ly, x, y;
      if (!side_shown(sh, i, sc)) continue;
      handle_local(sh, i, &lx, &ly);
      to_world(sh, lx, ly, &x, &y);
      if (hypot(ox + x * sc - wx, oy + y * sc - wy) <= 8) return i;
    }
  return hit_dot(sl, sh, wx, wy);
}

static int hit_shape(Sl *sl, double x, double y) {
  SlSlide *s = sl_cur_slide(sl);
  if (!s) return -1;
  double ox, oy, sc;
  sl_view_geometry(sl, &ox, &oy, &sc);
  double tol = 4 / sc;
  for (int i = s->n_shapes - 1; i >= 0; i--) {
    SlShape *sh = s->shapes[i];
    if (!sl_shape_pickable(sh)) continue;
    if (is_line_shape(sh)) {
      double x0, y0, x1, y1;
      line_points(sh, &x0, &y0, &x1, &y1);
      double dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
      double t = len2 > 0 ? CLAMP(((x - x0) * dx + (y - y0) * dy) / len2, 0, 1) : 0;
      if (hypot(x - (x0 + t * dx), y - (y0 + t * dy)) <= tol + 2 / sc) return i;
      continue;
    }
    double lx, ly;
    to_local(sh, x, y, &lx, &ly);
    if (lx >= -tol && ly >= -tol && lx <= sh->w + tol && ly <= sh->h + tol) return i;
  }
  return -1;
}

static void frame_path(cairo_t *cr, const SlShape *sh, double ox, double oy, double sc) {
  if (is_line_shape(sh)) {
    double p[4];
    line_points(sh, &p[0], &p[1], &p[2], &p[3]);
    cairo_move_to(cr, ox + p[0] * sc, oy + p[1] * sc);
    cairo_line_to(cr, ox + p[2] * sc, oy + p[3] * sc);
    return;
  }
  double pts[8];
  double c[4][2] = {{0, 0}, {sh->w, 0}, {sh->w, sh->h}, {0, sh->h}};
  for (int i = 0; i < 4; i++) {
    double x, y;
    to_world(sh, c[i][0], c[i][1], &x, &y);
    pts[i * 2] = round(ox + x * sc) + 0.5;
    pts[i * 2 + 1] = round(oy + y * sc) + 0.5;
  }
  cairo_move_to(cr, pts[0], pts[1]);
  for (int i = 1; i < 4; i++) cairo_line_to(cr, pts[i * 2], pts[i * 2 + 1]);
  cairo_close_path(cr);
}

static void set_accent(cairo_t *cr, double a) {
  guint32 c = od_accent();
  if (!c) c = 0x007aff;
  cairo_set_source_rgba(cr, (c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255., a);
}

static void edge_stroke(cairo_t *cr, double light, double width, double a) {
  cairo_set_source_rgba(cr, 1, 1, 1, light);
  cairo_set_line_width(cr, width + 2);
  cairo_stroke_preserve(cr);
  set_accent(cr, a);
  cairo_set_line_width(cr, width);
  cairo_stroke(cr);
}

static void white_button(cairo_t *cr) {
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);
  set_accent(cr, 1);
  cairo_set_line_width(cr, 1.5);
  cairo_stroke(cr);
}

static void round_handle(cairo_t *cr, double x, double y) {
  cairo_new_sub_path(cr);
  cairo_arc(cr, x, y, 5, 0, 2 * G_PI);
  white_button(cr);
}

static void side_handle(cairo_t *cr, double x, double y, double angle) {
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_rotate(cr, angle);
  cairo_new_sub_path(cr);
  cairo_arc(cr, 4.5, 0, 2.5, -G_PI / 2, G_PI / 2);
  cairo_arc(cr, -4.5, 0, 2.5, G_PI / 2, 3 * G_PI / 2);
  cairo_close_path(cr);
  cairo_restore(cr);
  white_button(cr);
}

static void turn_handle(cairo_t *cr, double x, double y) {
  cairo_new_sub_path(cr);
  cairo_arc(cr, x, y, 9, 0, 2 * G_PI);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);
  cairo_set_source_rgba(cr, 0, 0, 0, .18);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  set_accent(cr, 1);
  cairo_set_line_width(cr, 1.6);
  cairo_save(cr);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x, y, 4.2, -G_PI * .15, G_PI * 1.45);
  cairo_stroke(cr);
  double hx = x + 4.2 * cos(-G_PI * .15), hy = y + 4.2 * sin(-G_PI * .15);
  cairo_move_to(cr, hx + 2.6, hy - .6);
  cairo_line_to(cr, hx, hy + .4);
  cairo_line_to(cr, hx - .6, hy - 3);
  cairo_stroke(cr);
  cairo_restore(cr);
}

static void lock_badge(cairo_t *cr, double x, double y) {
  cairo_new_sub_path(cr);
  cairo_arc(cr, x, y, 10, 0, 2 * G_PI);
  set_accent(cr, 1);
  cairo_fill(cr);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_rectangle(cr, x - 4, y - 1, 8, 5.5);
  cairo_fill(cr);
  cairo_set_line_width(cr, 1.5);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x, y - 1.5, 2.5, G_PI, 2 * G_PI);
  cairo_stroke(cr);
}

static int corner_k;
static gboolean corner_one;
static double corner_r0[SL_CORNERS_MAX], corner_p0, corner_now;

static void drag_label(Sl *sl, cairo_t *cr, double x, double y) {
  char t[96];
  SlShape *sh = sl->crop >= 0 ? sl_crop_shape(sl) : sel_shape(sl);
  if (!sh) return;
  SlRect b = sl_shape_bounds(sh);
  if (sl_sel_count(sl) > 1) sl_sel_box(sl, &b);
  const double cm = 2.54 / 72;
  if (sl->drag_mode == D_TURN) g_snprintf(t, sizeof t, "%.0f°", sl_sel_count(sl) > 1 ? sl->drag_angle : sh->rot);
  else if (sl->drag_mode == D_CORNER) g_snprintf(t, sizeof t, _("Скругление %g пт"), corner_now);
  else if (sl->drag_mode == D_MOVE) g_snprintf(t, sizeof t, "X %.1f  Y %.1f", b.x * cm, b.y * cm);
  else if (is_line_shape(sh) && sl->drag_mode == D_SIZE) g_snprintf(t, sizeof t, _("%.1f см"), hypot(sh->w, sh->h) * cm);
  else if (sl->drag_mode == D_SCALE) g_snprintf(t, sizeof t, _("%.1f × %.1f см"), b.w * cm, b.h * cm);
  else g_snprintf(t, sizeof t, _("%.1f × %.1f см"), sh->w * cm, sh->h * cm);
  PangoLayout *l = gtk_widget_create_pango_layout(sl->canvas, t);
  PangoFontDescription *fd = pango_font_description_from_string("600 12px");
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  int w, h, W = gtk_widget_get_allocated_width(sl->canvas), H = gtk_widget_get_allocated_height(sl->canvas);
  pango_layout_get_pixel_size(l, &w, &h);
  x = CLAMP(x + 16, 4, W - w - 20);
  y = CLAMP(y + 20, 4, H - h - 12);
  double r = (h + 8) / 2.;
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + r, y + r, r, G_PI / 2, 3 * G_PI / 2);
  cairo_arc(cr, x + w + 16 - r, y + r, r, -G_PI / 2, G_PI / 2);
  cairo_close_path(cr);
  cairo_set_source_rgba(cr, .08, .08, .08, .92);
  cairo_fill(cr);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_move_to(cr, x + 8, y + 4);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
}

static int hover_shape = -1;
static double label_x, label_y;
static gboolean drag_clean;

void sl_editor_draw(Sl *sl, cairo_t *cr, double ox, double oy, double sc) {
  SlSlide *s = sl_cur_slide(sl);
  if (!s) return;
  if (sl->crop >= 0) sl_crop_draw(sl, cr, ox, oy, sc);
  if (sl->drag_started) sl_snap_draw(cr, ox, oy, sc);
  if (hover_shape >= 0 && hover_shape < s->n_shapes && !sl_sel_has(sl, hover_shape) && sl->drag_mode == 0 && sl->crop < 0) {
    frame_path(cr, s->shapes[hover_shape], ox, oy, sc);
    edge_stroke(cr, .35, 1.5, .55);
  }
  if (sl->drag_mode == D_RUBBER && sl->drag_started) {
    double x = ox + MIN(sl->press_x, sl->rub_x) * sc, y = oy + MIN(sl->press_y, sl->rub_y) * sc;
    cairo_rectangle(cr, round(x) + .5, round(y) + .5, round(fabs(sl->rub_x - sl->press_x) * sc), round(fabs(sl->rub_y - sl->press_y) * sc));
    set_accent(cr, .12);
    cairo_fill_preserve(cr);
    set_accent(cr, .9);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
  }
  sl_smart_draw(sl, cr, ox, oy, sc);
  SlShape *sh = sl->crop >= 0 ? sl_crop_shape(sl) : sel_shape(sl);
  if (!sh) return;
  int n;
  const int *idx = sl_sel_list(sl, &n);
  if (n > 1) {
    for (int i = 0; i < n; i++) {
      const SlShape *q = s->shapes[idx[i]];
      frame_path(cr, q, ox, oy, sc);
      edge_stroke(cr, .4, 1.5, 1);
      if (q->pinned) { double x, y; to_world(q, q->w, 0, &x, &y); lock_badge(cr, ox + x * sc, oy + y * sc); }
    }
    SlRect b;
    sl_sel_box(sl, &b);
    double x0 = round(ox + b.x * sc) + .5, y0 = round(oy + b.y * sc) + .5;
    if (sl->drag_started && sl->drag_mode == D_TURN) {
      const SlRect *d = &sl->drag_box;
      cairo_save(cr);
      cairo_translate(cr, ox + (d->x + d->w / 2) * sc, oy + (d->y + d->h / 2) * sc);
      cairo_rotate(cr, sl->drag_angle * DEG);
      cairo_rectangle(cr, -d->w / 2 * sc, -d->h / 2 * sc, d->w * sc, d->h * sc);
      cairo_restore(cr);
    } else cairo_rectangle(cr, x0, y0, round(ox + (b.x + b.w) * sc) + .5 - x0, round(oy + (b.y + b.h) * sc) + .5 - y0);
    static const double dash[] = {5, 4};
    cairo_set_dash(cr, dash, 2, 0);
    edge_stroke(cr, .3, 1, .9);
    cairo_set_dash(cr, NULL, 0, 0);
    if (!sl->drag_started) for (int i = 0; i < 8; i += 2) {
      double x, y;
      box_corner(&b, i, &x, &y);
      round_handle(cr, ox + x * sc, oy + y * sc);
    }
    double tx, ty;
    if (!sl->drag_started && several_turn_place(sl, &b, ox, oy, sc, &tx, &ty)) turn_handle(cr, tx, ty);
    if (sl->drag_started && sl->drag_mode != D_RUBBER) drag_label(sl, cr, label_x, label_y);
    return;
  }
  if (is_line_shape(sh)) {
    double p[4];
    line_points(sh, &p[0], &p[1], &p[2], &p[3]);
    if (sh->pinned) lock_badge(cr, ox + (p[0] + p[2]) / 2 * sc, oy + (p[1] + p[3]) / 2 * sc);
    else for (int i = 0; i < 2; i++) round_handle(cr, ox + p[i * 2] * sc, oy + p[i * 2 + 1] * sc);
    if (sl->drag_started) drag_label(sl, cr, label_x, label_y);
    return;
  }
  frame_path(cr, sh, ox, oy, sc);
  edge_stroke(cr, .55, 1.5, 1);
  double box[4];
  if (is_table(sh) && table_cell_box(sl, sh, sl->cell_r, sl->cell_c, box)) {
    double x = round(ox + (sh->x + box[0]) * sc) + 0.5, y = round(oy + (sh->y + box[1]) * sc) + 0.5;
    cairo_rectangle(cr, x, y, round(box[2] * sc), round(box[3] * sc));
    set_accent(cr, 1);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
  }
  if (sh->pinned) { double x, y; to_world(sh, sh->w, 0, &x, &y); lock_badge(cr, ox + x * sc, oy + y * sc); }
  if (sl->edit_shape >= 0) return;
  if (sl->drag_started) { drag_label(sl, cr, label_x, label_y); return; }
  if (!can_resize(sh) || (sh->pinned && sl->crop < 0)) return;
  for (int i = 0; i < 8; i++) {
    double lx, ly, x, y;
    if (!side_shown(sh, i, sc)) continue;
    handle_local(sh, i, &lx, &ly);
    to_world(sh, lx, ly, &x, &y);
    if (i % 2) side_handle(cr, ox + x * sc, oy + y * sc, sh->rot * DEG + (i == 3 || i == 7 ? G_PI / 2 : 0));
    else round_handle(cr, ox + x * sc, oy + y * sc);
  }
  if (can_turn(sh) && sl->crop < 0) {
    double x, y;
    turn_place(sh, ox, oy, sc, &x, &y);
    turn_handle(cr, x, y);
  }
  double dots[SL_CORNERS_MAX * 2];
  int nd = corner_dots(sl, sh, dots);
  for (int k = 0; k < nd; k++) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, dots[k * 2], dots[k * 2 + 1], 3.5, 0, 2 * G_PI);
    white_button(cr);
  }
}

static void select_cell(Sl *sl, int r, int c) {
  sl->cell_r = r;
  sl->cell_c = c;
  sl_view_redraw(sl);
  update_bar(sl);
}

static void select_shape(Sl *sl, int idx) {
  if (sl->sel == idx && sl_sel_count(sl) < 2) return;
  if (sl->crop >= 0) sl_crop_end(sl);
  sl_sel_set(sl, &idx, idx >= 0 ? 1 : 0, idx);
}

void sl_editor_slide_changed(Sl *sl) {
  sl->sel = -1;
  sl->crop = -1;
  if (sl->sels) g_array_set_size(sl->sels, 0);
  sl->cell_r = sl->cell_c = -1;
  sl->drag_mode = D_NONE;
  sl->drag_started = FALSE;
  hover_shape = -1;
  update_bar(sl);
}

const SlText *sl_editor_hidden_text(Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  if (!s || sl->edit_shape < 0 || sl->edit_shape >= s->n_shapes || !sl->text_view) return NULL;
  SlText **slot = text_slot(s->shapes[sl->edit_shape], sl->edit_r, sl->edit_c);
  return slot ? *slot : NULL;
}

static SlColor theme_accent(Sl *sl) {
  return sl_rgb(0x1677ff);
}

static SlRun default_run(Sl *sl) {
  SlRun r = {0};
  sl_pptx_init_run(sl->pres, &r);
  return r;
}

static int insert_shape(Sl *sl, SlShape *sh) {
  push_undo(sl);
  SlSlide *s = mut(sl);
  sh->id = s->next_id++;
  sl_slide_add(s, sh);
  sl->sel = s->n_shapes - 1;
  changed(sl);
  return sl->sel;
}

static SlText *new_text(Sl *sl, const char *str, SlAlign align, SlAnchor anchor, SlColor *color) {
  SlText *t = sl_text_new();
  t->anchor = anchor;
  SlPara *p = sl_text_add_para(t);
  p->align = align;
  p->align_dirty = align != SL_ALIGN_LEFT;
  SlRun dr = default_run(sl);
  SlRun *r = sl_para_add_run(p, str);
  g_free(r->font);
  r->size = dr.size;
  r->font = dr.font;
  r->color = color ? *color : dr.color;
  if (color) r->dirty |= SL_RUN_COLOR;
  p->end_size = dr.size;
  return t;
}

static void add_text_box(Sl *sl) {
  sl_editor_commit_text(sl);
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  sh->prst = g_strdup("rect");
  sh->name = g_strdup(_("Текст"));
  sh->w = sl->pres->width * 0.5;
  sh->text = new_text(sl, "", SL_ALIGN_LEFT, SL_ANCHOR_TOP, NULL);
  sh->text->autofit = SL_AUTOFIT_RESIZE;
  sh->h = sl_text_height(sl->pres, sh->text, sh->w);
  sh->x = (sl->pres->width - sh->w) / 2;
  sh->y = (sl->pres->height - sh->h) / 2;
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_TEXT;
  int i = insert_shape(sl, sh);
  start_text_edit(sl, i, -1, -1);
}

void sl_editor_insert(Sl *sl, SlShape *sh, int next_id) {
  sl_editor_commit_text(sl);
  push_undo(sl);
  SlSlide *s = mut(sl);
  s->next_id = MAX(s->next_id, next_id);
  if (!next_id || sh->id <= 0) sh->id = s->next_id++;
  sl_slide_add(s, sh);
  sl->cell_r = sl->cell_c = -1;
  sl->sel = s->n_shapes - 1;
  changed(sl);
}

void sl_editor_insert_text(Sl *sl, const char *text) {
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  sh->prst = g_strdup("rect");
  sh->name = g_strdup(_("Текст"));
  sh->text = new_text(sl, "", SL_ALIGN_LEFT, SL_ANCHOR_TOP, NULL);
  sh->text->autofit = SL_AUTOFIT_RESIZE;
  SlText *t = sh->text;
  char **l = g_strsplit(text, "\n", 2000);
  for (int i = 0; l[i]; i++) {
    if (i) { SlPara *n = sl_text_add_para(t); sl_para_copy(n, &t->paras[0]); }
    SlRun *r = &t->paras[i].runs[0];
    g_free(r->text);
    r->text = g_strdelimit(g_strdup(l[i]), "\r", ' ');
  }
  g_strfreev(l);
  double W = sl->pres->width * .8, one = sl_text_height(sl->pres, t, 1e5);
  sh->w = W;
  if (sl_text_height(sl->pres, t, W) < one + 1) {
    double lo = 40;
    while (W - lo > 4) { double m = (lo + W) / 2; if (sl_text_height(sl->pres, t, m) < one + 1) W = m; else lo = m; }
    sh->w = W;
  }
  sh->h = sl_text_height(sl->pres, t, sh->w);
  sh->x = (sl->pres->width - sh->w) / 2;
  sh->y = MAX((sl->pres->height - sh->h) / 2, 0);
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_TEXT;
  sl_editor_insert(sl, sh, 0);
}

static void add_preset(Sl *sl, const char *prst) {
  sl_editor_commit_text(sl);
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  sh->prst = g_strdup(prst);
  gboolean arrow = !strcmp(prst, "arrow"), line = arrow || !strcmp(prst, "line");
  if (arrow) { g_free(sh->prst); sh->prst = g_strdup("line"); }
  sh->is_line = line;
  double k = sl_preset_ratio(prst), side = MIN(sl->pres->width, sl->pres->height) * .36, w = line ? sl->pres->width * .24 : side * sqrt(k), h = line ? 0 : side / sqrt(k);
  sh->w = w;
  sh->h = h;
  sh->x = (sl->pres->width - w) / 2;
  sh->y = (sl->pres->height - h) / 2;
  sh->name = g_strdup(line ? _("Линия") : _("Фигура"));
  SlColor acc = theme_accent(sl);
  if (line) {
    sl_fill_solid(&sh->line.fill, sl_rgb(0x5f6368));
    sh->line.width = 2;
    if (arrow) { sh->line.tail = SL_ARROW_TRIANGLE; sh->line.tail_size = 1; }
  } else if (strstr(prst, "Brace")) {
    sl_fill_solid(&sh->line.fill, sl_rgb(0x5f6368));
    sh->line.width = 2;
  } else if (sl_shape_hollow) {
    sl_fill_solid(&sh->line.fill, acc);
    sh->line.width = 2.5;
    sh->text = new_text(sl, "", SL_ALIGN_CENTER, SL_ANCHOR_MIDDLE, NULL);
  } else {
    sl_fill_solid(&sh->fill, acc);
    SlColor white = sl_rgb(0xffffff);
    sh->text = new_text(sl, "", SL_ALIGN_CENTER, SL_ANCHOR_MIDDLE, &white);
  }
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_FILL | SL_DIRTY_LINE | (sh->text ? SL_DIRTY_TEXT : 0);
  insert_shape(sl, sh);
}

static gboolean add_image_file(Sl *sl, const char *file) {
  char *data;
  gsize len;
  if (!g_file_get_contents(file, &data, &len, NULL)) return FALSE;
  GBytes *b = g_bytes_new_take(data, len);
  char *lower = g_ascii_strdown(file, -1);
  const char *ext = g_str_has_suffix(lower, ".png") ? "png" : g_str_has_suffix(lower, ".svg") ? "svg"
                  : g_str_has_suffix(lower, ".gif") ? "gif" : g_str_has_suffix(lower, ".bmp") ? "bmp" : "jpeg";
  g_free(lower);
  int iw = 0, ih = 0;
  if (!strcmp(ext, "svg")) {
    RsvgHandle *h = rsvg_handle_new_from_data(g_bytes_get_data(b, NULL), len, NULL);
    double w = 0, hh = 0;
    if (h && rsvg_handle_get_intrinsic_size_in_pixels(h, &w, &hh)) { iw = (int)w; ih = (int)hh; }
    if (h) g_object_unref(h);
    if (!h) { g_bytes_unref(b); return FALSE; }
    if (iw <= 0 || ih <= 0) iw = ih = 300;
  } else {
    GdkPixbufFormat *f = gdk_pixbuf_get_file_info(file, &iw, &ih);
    if (!f || iw <= 0 || ih <= 0) { g_bytes_unref(b); return FALSE; }
    char *kind = gdk_pixbuf_format_get_name(f);
    if (!strcmp(kind, "png") || !strcmp(kind, "jpeg") || !strcmp(kind, "gif") || !strcmp(kind, "bmp")) ext = !strcmp(kind, "png") ? "png" : !strcmp(kind, "gif") ? "gif" : !strcmp(kind, "bmp") ? "bmp" : "jpeg";
    else {
      GdkPixbuf *p = gdk_pixbuf_new_from_file(file, NULL);
      char *buf = NULL;
      gsize n = 0;
      if (p && gdk_pixbuf_save_to_buffer(p, &buf, &n, "png", NULL, NULL)) { g_bytes_unref(b); b = g_bytes_new_take(buf, n); ext = "png"; }
      if (p) g_object_unref(p);
      if (!buf) { g_free(kind); g_bytes_unref(b); return FALSE; }
    }
    g_free(kind);
  }
  char *base = g_path_get_basename(file);
  sl_editor_insert_image(sl, b, ext, base, iw, ih);
  g_free(base);
  g_bytes_unref(b);
  return TRUE;
}

static const double *drop_at;

static gboolean fill_place(Sl *sl, const char *part, const char *name, int iw, int ih) {
  SlSlide *s = sl_cur_slide(sl);
  int at = -1;
  for (int i = s && drop_at ? s->n_shapes - 1 : -1; i >= 0 && at < 0; i--) {
    const SlShape *p = s->shapes[i];
    if ((sl_shape_picture_place(p) || sl_pic_holds(p)) && drop_at[0] >= p->x && drop_at[0] <= p->x + p->w && drop_at[1] >= p->y && drop_at[1] <= p->y + p->h) at = i;
  }
  if (drop_at && at < 0) return FALSE;
  if (at < 0 && s && sl->sel >= 0 && sl->sel < s->n_shapes && sl_shape_picture_place(s->shapes[sl->sel])) at = sl->sel;
  int n_sel = 0;
  sl_sel_list(sl, &n_sel);
  if (at < 0 && s && sl->sel >= 0 && sl->sel < s->n_shapes && n_sel == 1 && sl_pic_holds(s->shapes[sl->sel])) at = sl->sel;
  for (int i = 0; s && at < 0 && i < s->n_shapes; i++) if (sl_shape_picture_place(s->shapes[i])) at = i;
  if (at < 0 || iw < 1 || ih < 1 || s->shapes[at]->w < 1 || s->shapes[at]->h < 1) return FALSE;
  sl_editor_push(sl);
  s = sl_editor_mut(sl, sl->cur);
  SlShape *old = s->shapes[at], *sh = sl_shape_new(SL_SHAPE_PIC);
  sh->image = g_strdup(part);
  sh->prst = g_strdup("rect");
  sh->name = g_strdup(name);
  sh->x = old->x; sh->y = old->y; sh->w = old->w; sh->h = old->h; sh->rot = old->rot;
  sh->id = old->id;
  sh->ph = old->ph;
  sh->ph_idx = old->ph_idx;
  if (sl_pic_holds(old)) sl_pic_frame_from(sh, old);
  double k = ((double)iw / ih) / (sh->w / sh->h);
  if (k > 1) sh->crop_l = sh->crop_r = (1 - 1 / k) / 2;
  else sh->crop_t = sh->crop_b = (1 - k) / 2;
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_PICTURE | SL_DIRTY_GEOM | SL_DIRTY_LINE;
  s->shapes[at] = sh;
  sl_shape_free(old);
  select_shape(sl, at);
  sl_editor_end(sl);
  return TRUE;
}

gboolean sl_editor_insert_file(Sl *sl, const char *path) { return add_image_file(sl, path); }

gboolean sl_editor_drop_file(Sl *sl, const char *path, double wx, double wy) {
  double at[2];
  widget_to_slide(sl, wx, wy, &at[0], &at[1]);
  at[0] = CLAMP(at[0], 0, sl->pres->width);
  at[1] = CLAMP(at[1], 0, sl->pres->height);
  sl_editor_commit_text(sl);
  drop_at = at;
  gboolean ok = add_image_file(sl, path);
  drop_at = NULL;
  return ok;
}

void sl_editor_insert_image(Sl *sl, GBytes *b, const char *ext, const char *name, int iw, int ih) {
  char *part = NULL;
  while (!part || sl_pres_media(sl->pres, part)) {
    g_free(part);
    part = g_strdup_printf("ppt/media/od%08x.%s", g_random_int(), ext);
  }
  sl_pres_add_media(sl->pres, part, b);
  if (strcmp(name, _("Значок")) && fill_place(sl, part, name, iw, ih)) { g_free(part); return; }
  SlShape *sh = sl_shape_new(SL_SHAPE_PIC);
  sh->image = part;
  sh->prst = g_strdup("rect");
  sh->name = g_strdup(name);
  double maxw = sl->pres->width * 0.6, maxh = sl->pres->height * 0.6;
  double s = MIN(maxw / iw, maxh / ih);
  s = MIN(s, 1.0);
  sh->w = iw * s;
  sh->h = ih * s;
  sh->x = (sl->pres->width - sh->w) / 2;
  sh->y = (sl->pres->height - sh->h) / 2;
  if (drop_at) { sh->x = drop_at[0] - sh->w / 2; sh->y = drop_at[1] - sh->h / 2; }
  sh->dirty = SL_DIRTY_XFRM;
  insert_shape(sl, sh);
}

static void pick_image(Sl *sl) {
  sl_editor_commit_text(sl);
  GtkWidget *top = gtk_widget_get_toplevel(sl->root);
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Вставить изображение"), GTK_WINDOW(top), GTK_FILE_CHOOSER_ACTION_OPEN,
                                                        _("Вставить рисунок"), _("Отмена"));
  GtkFileFilter *f = gtk_file_filter_new();
  gtk_file_filter_set_name(f, _("Изображения"));
  gtk_file_filter_add_mime_type(f, "image/png");
  gtk_file_filter_add_mime_type(f, "image/jpeg");
  gtk_file_filter_add_mime_type(f, "image/gif");
  gtk_file_filter_add_mime_type(f, "image/svg+xml");
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(n), f);
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) {
    char *file = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
    if (file && !add_image_file(sl, file)) od_toast(sl->root, _("Не удалось открыть изображение"));
    g_free(file);
  }
  g_object_unref(n);
}

static void nudge(Sl *sl, double dx, double dy) {
  static gint64 last;
  static guint mine;
  static Sl *of;
  gint64 now = g_get_monotonic_time();
  gboolean join = of == sl && mine == pushes && now - last < 900000;
  int n;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = sl_cur_slide(sl);
  gboolean any = FALSE;
  for (int i = 0; i < n; i++) any |= !s->shapes[idx[i]]->pinned;
  if (!any) return;
  s = sl_editor_begin(sl, join);
  last = now;
  mine = pushes;
  of = sl;
  for (int i = 0; i < n; i++) {
    SlShape *sh = s->shapes[idx[i]];
    if (sh->pinned) continue;
    sh->x += dx;
    sh->y += dy;
    sh->dirty |= SL_DIRTY_XFRM;
  }
  changed(sl);
}

static void clone_source(SlShape *c, const char *part) {
  if (c->ordinal >= 0 && part) {
    g_free(c->clone_part);
    c->clone_part = g_strdup(part);
    c->clone_ordinal = c->ordinal;
    g_clear_pointer(&c->src_path, g_free);
  } else if (c->src_path) { if (!c->clone_part) c->clone_part = g_strdup(part); }
  else if (sl_shape_is_group(c) && c->ordinal < 0 && !c->clone_part && !c->xml)
    for (int i = 0; i < c->n_children; i++) clone_source(c->children[i], part);
  c->ordinal = -1;
}

static SlShape *clone_shape(const SlShape *src, const char *part) {
  SlShape *c = sl_shape_copy(src);
  clone_source(c, part);
  c->dirty |= SL_DIRTY_XFRM;
  if (c->ph != SL_PH_NONE && !c->clone_part) c->ph = SL_PH_NONE;
  return c;
}

static const char *slide_src_part(SlSlide *s) { return s->part ? s->part : s->src_part; }

SlShape *sl_shape_duplicate(const SlShape *sh, SlSlide *from) { return clone_shape(sh, slide_src_part(from)); }

SlSlide *sl_slide_duplicate(SlSlide *s) {
  SlSlide *n = sl_slide_copy(s);
  g_free(n->src_part);
  n->src_part = g_strdup(slide_src_part(s));
  g_clear_pointer(&n->part, g_free);
  g_clear_pointer(&n->rid, g_free);
  n->sld_id = 0;
  n->dirty = TRUE;
  if (n->notes && !n->src_part) n->notes_dirty = TRUE;
  return n;
}

static void copy_selected(Sl *sl) { sl_clip_copy(sl); }

typedef enum { F_SIZE, F_BOLD, F_ITALIC, F_UNDERLINE, F_COLOR } FmtProp;

static void run_apply(SlRun *r, FmtProp p, double v, const SlColor *c) {
  switch (p) {
    case F_SIZE: r->size = v; r->dirty |= SL_RUN_SIZE; break;
    case F_BOLD: r->bold = v != 0; r->dirty |= SL_RUN_BOLD; break;
    case F_ITALIC: r->italic = v != 0; r->dirty |= SL_RUN_ITALIC; break;
    case F_UNDERLINE: r->underline = v != 0; r->dirty |= SL_RUN_UNDERLINE; break;
    case F_COLOR: r->color = *c; r->dirty |= SL_RUN_COLOR; break;
  }
}

static void text_view_format(Sl *sl, FmtProp p, double v, const SlColor *c);
static void text_view_align(Sl *sl, SlAlign a);

static GPtrArray *target_texts(Sl *sl, SlShape *sh) {
  GPtrArray *a = g_ptr_array_new();
  if (!is_table(sh)) {
    if (sh->text) g_ptr_array_add(a, sh->text);
    return a;
  }
  SlTable *t = sh->table;
  for (int r = 0; r < t->rows; r++)
    for (int c = 0; c < t->cols; c++) {
      SlCell *cell = &t->cells[r * t->cols + c];
      if (cell->merged || !cell->text || (sl->cell_r >= 0 && (r != sl->cell_r || c != sl->cell_c))) continue;
      cell->dirty |= SL_DIRTY_TEXT;
      g_ptr_array_add(a, cell->text);
    }
  return a;
}

static void text_changed(Sl *sl, SlShape *sh) {
  sh->dirty |= is_table(sh) ? SL_DIRTY_TABLE : SL_DIRTY_TEXT;
  sl_shape_text_changed(sl->pres, sh);
}

SlShape *sl_editor_selected(Sl *sl) { return sel_shape(sl); }
gboolean sl_editor_has_text(Sl *sl) {
  SlShape *sh = sel_shape(sl);
  if (!sh || (sl_sel_count(sl) == 1 && sh->smart)) return FALSE;
  return sl_sel_first(sl, sl_want_text) != NULL;
}
GPtrArray *sl_editor_texts(Sl *sl, SlShape *sh) { return target_texts(sl, sh); }
void sl_editor_text_changed(Sl *sl, SlShape *sh) { text_changed(sl, sh); }

static void leaves(SlShape *sh, gboolean (*want)(const SlShape *), GPtrArray *out) {
  if (sl_shape_is_group(sh)) for (int i = 0; i < sh->n_children; i++) leaves(sh->children[i], want, out);
  else if (want(sh)) g_ptr_array_add(out, sh);
}

GPtrArray *sl_sel_leaves(Sl *sl, gboolean (*want)(const SlShape *)) {
  GPtrArray *a = g_ptr_array_new();
  int n;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; i < n; i++) leaves(s->shapes[idx[i]], want, a);
  if (!a->len) return a;
  g_ptr_array_set_size(a, 0);
  s = sl_editor_begin(sl, FALSE);
  for (int i = 0; i < n; i++) leaves(s->shapes[idx[i]], want, a);
  return a;
}

GPtrArray *sl_sel_leaves_more(Sl *sl, gboolean (*want)(const SlShape *)) {
  GPtrArray *a = g_ptr_array_new();
  int n;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = mut(sl);
  for (int i = 0; i < n; i++) leaves(s->shapes[idx[i]], want, a);
  return a;
}

const SlShape *sl_sel_first(Sl *sl, gboolean (*want)(const SlShape *)) {
  GPtrArray *a = g_ptr_array_new();
  SlSlide *s = sl_cur_slide(sl);
  if (sel_shape(sl)) leaves(s->shapes[sl->sel], want, a);
  int n;
  const int *idx = sl_sel_list(sl, &n);
  for (int i = 0; i < n && !a->len; i++) leaves(s->shapes[idx[i]], want, a);
  const SlShape *sh = a->len ? a->pdata[0] : NULL;
  g_ptr_array_unref(a);
  return sh;
}

gboolean sl_want_text(const SlShape *sh) { return !sh->smart && can_edit_text(sh) && (sh->text || sh->table); }
static gboolean want_fill(const SlShape *sh) { return !sh->smart && !sh->locked && (sh->kind == SL_SHAPE_SP || sh->kind == SL_SHAPE_PIC || is_table(sh)); }

static void format_shape(Sl *sl, FmtProp p, double v, const SlColor *c) {
  if (sl->text_view) { text_view_format(sl, p, v, c); return; }
  SlShape *one = sel_shape(sl);
  if (one && one->smart && sl_sel_count(sl) == 1) {
    SlRun like = {0};
    run_apply(&like, p, v, c);
    sl_smart_format(sl, &like);
    return;
  }
  GPtrArray *a = sl_sel_leaves(sl, sl_want_text);
  for (guint q = 0; q < a->len; q++) {
    SlShape *sh = a->pdata[q];
    GPtrArray *texts = target_texts(sl, sh);
    for (guint n = 0; n < texts->len; n++) {
      SlText *t = texts->pdata[n];
      for (int i = 0; i < t->n_paras; i++) {
        for (int k = 0; k < t->paras[i].n_runs; k++) run_apply(&t->paras[i].runs[k], p, v, c);
        if (p == F_SIZE) t->paras[i].end_size = v;
      }
    }
    g_ptr_array_unref(texts);
    text_changed(sl, sh);
  }
  if (a->len) changed(sl);
  g_ptr_array_unref(a);
}

static void align_shape(Sl *sl, SlAlign al) {
  if (sl->text_view) { text_view_align(sl, al); return; }
  SlShape *one = sel_shape(sl);
  if (one && one->smart && sl_sel_count(sl) == 1) { sl_smart_align(sl, al); return; }
  GPtrArray *a = sl_sel_leaves(sl, sl_want_text);
  for (guint q = 0; q < a->len; q++) {
    GPtrArray *texts = target_texts(sl, a->pdata[q]);
    for (guint n = 0; n < texts->len; n++) {
      SlText *t = texts->pdata[n];
      for (int i = 0; i < t->n_paras; i++) {
        t->paras[i].align = al;
        t->paras[i].align_dirty = TRUE;
      }
    }
    g_ptr_array_unref(texts);
    text_changed(sl, a->pdata[q]);
  }
  if (a->len) changed(sl);
  g_ptr_array_unref(a);
}

static void table_action(Sl *sl, const char *action) {
  sl_editor_commit_text(sl);
  SlShape *sh = sel_shape(sl);
  if (!is_table(sh)) return;
  int r = sl->cell_r, c = sl->cell_c, rows = sh->table->rows, cols = sh->table->cols;
  if (r < 0 || c < 0) { r = rows - 1; c = cols - 1; }
  if ((!strcmp(action, "row-del") && rows < 2) || (!strcmp(action, "col-del") && cols < 2)) return;
  push_undo(sl);
  sh = mut(sl)->shapes[sl->sel];
  SlTable *t = sh->table;
  const SlCell *cell = &t->cells[r * cols + c];
  if (!strcmp(action, "row-above")) sl_table_insert_row(t, r, r);
  else if (!strcmp(action, "row-below")) {
    int at = MIN(r + cell->row_span, rows), like = at - 1;
    if (like == 0 && t->style && t->style->first_row && rows > 1) like = 1;
    sl_table_insert_row(t, at, like);
    r = at;
  } else if (!strcmp(action, "row-del")) {
    sl_table_delete_row(t, r);
    r = MIN(r, rows - 2);
  } else if (!strcmp(action, "clear")) {
    SlCell *cl = &t->cells[r * cols + c];
    for (int i = 0; cl->text && i < cl->text->n_paras; i++)
      for (int k = 0; k < cl->text->paras[i].n_runs; k++) {
        g_free(cl->text->paras[i].runs[k].text);
        cl->text->paras[i].runs[k].text = g_strdup("");
      }
    cl->dirty |= SL_DIRTY_TEXT;
  } else if (!strcmp(action, "col-del")) {
    sl_table_delete_col(t, c);
    c = MIN(c, cols - 2);
  } else {
    gboolean left = !strcmp(action, "col-left");
    int at = left ? c : MIN(c + cell->grid_span, cols);
    sl_table_insert_col(t, at, left ? c : at - 1);
    c = at;
    double w = 0;
    for (int i = 0; i < t->cols; i++) w += t->col_w[i];
    if (sh->x + w > sl->pres->width && w > sh->w)
      for (int i = 0; i < t->cols; i++) t->col_w[i] *= sh->w / w;
  }
  while (c > 0 && t->cells[r * t->cols + c].merged) c--;
  while (r > 0 && t->cells[r * t->cols + c].merged) r--;
  sl->cell_r = r;
  sl->cell_c = c;
  sh->dirty |= SL_DIRTY_TABLE;
  table_refit(sl, sh);
  changed(sl);
}

static gboolean next_cell(const SlTable *t, int dir, int *r, int *c) {
  int i = *r * t->cols + *c;
  do i += dir; while (i >= 0 && i < t->rows * t->cols && t->cells[i].merged);
  if (i < 0 || i >= t->rows * t->cols) return FALSE;
  *r = i / t->cols;
  *c = i % t->cols;
  return TRUE;
}

static gboolean text_empty_of(const SlShape *sh) {
  char *t = sl_text_plain(sh->text);
  gboolean empty = !*g_strstrip(t);
  g_free(t);
  return empty;
}

static void fill_shape(Sl *sl, const SlColor *c) {
  SlShape *one = sel_shape(sl);
  if (one && one->smart && sl_sel_count(sl) == 1) { sl_smart_fill(sl, c); return; }
  sl_editor_commit_text(sl);
  GPtrArray *a = sl_sel_leaves(sl, want_fill);
  for (guint q = 0; q < a->len; q++) {
    SlShape *sh = a->pdata[q];
    if (is_table(sh)) {
      for (int i = 0; i < sh->table->rows * sh->table->cols; i++) {
        SlCell *cell = &sh->table->cells[i];
        if (sl->cell_r >= 0 && i != sl->cell_r * sh->table->cols + sl->cell_c) continue;
        if (c) sl_fill_solid(&cell->fill, *c);
        else sl_fill_clear(&cell->fill);
        cell->own_fill = TRUE;
        cell->dirty |= SL_DIRTY_FILL;
      }
      sh->dirty |= SL_DIRTY_TABLE;
    } else if (sh->is_line) {
      if (c) sl_fill_solid(&sh->line.fill, *c);
      else sl_fill_clear(&sh->line.fill);
      if (sh->line.width <= 0) sh->line.width = 1;
      sh->dirty |= SL_DIRTY_LINE;
    } else {
      gboolean seen = sh->fill.type != SL_FILL_NONE, edge = sh->line.fill.type != SL_FILL_NONE && sh->line.width > 0;
      gboolean box = sh->ph != SL_PH_NONE || sh->kind != SL_SHAPE_SP || ((!sh->prst || !strcmp(sh->prst, "rect")) && sh->text && !text_empty_of(sh));
      if (!c && seen && !edge && !box) {
        SlColor k = sh->fill.type == SL_FILL_GRAD && sh->fill.n_stops ? sh->fill.stops[0].c : sh->fill.color;
        k.a = 1;
        sl_fill_solid(&sh->line.fill, k);
        sh->line.width = MAX(sh->line.width, 2.5);
        sh->dirty |= SL_DIRTY_LINE;
      }
      if (c) sl_fill_solid(&sh->fill, *c);
      else sl_fill_clear(&sh->fill);
      sh->dirty |= SL_DIRTY_FILL;
    }
  }
  if (a->len) changed(sl);
  g_ptr_array_unref(a);
}

static void set_background(Sl *sl, const SlColor *c) {
  sl_editor_commit_text(sl);
  push_undo(sl);
  SlSlide *s = mut(sl);
  if (c) sl_fill_solid(&s->bg, *c);
  else sl_fill_solid(&s->bg, sl_rgb(0xffffff));
  s->bg_dirty = TRUE;
  s->bg_reset = FALSE;
  changed(sl);
}

static void free_run_data(gpointer p) {
  SlRun *r = p;
  sl_run_clear(r);
  g_free(r);
}

static void free_para_data(gpointer p) {
  sl_para_clear(p);
  g_free(p);
}

static double view_scale(Sl *sl) {
  double ox, oy, sc;
  sl_view_geometry(sl, &ox, &oy, &sc);
  return sc;
}

static double edit_fscale(Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  if (!s || sl->edit_shape < 0 || sl->edit_shape >= s->n_shapes) return 1;
  SlText **slot = text_slot(s->shapes[sl->edit_shape], sl->edit_r, sl->edit_c), *t = slot ? *slot : NULL;
  return (t && t->font_scale > 0 ? t->font_scale : 1) * sl_smart_fit(sl);
}

static GtkTextTag *run_tag(Sl *sl, GtkTextBuffer *buf, const SlRun *r) {
  char *key = g_strdup_printf("%s|%.2f|%d%d%d%d|%.3f,%.3f,%.3f,%.3f|%u|%u", r->font ? r->font : "", r->size, r->bold, r->italic,
                              r->underline, r->strike, r->color.r, r->color.g, r->color.b, r->color.a, r->dirty,
                              r->rpr_xml ? g_str_hash(r->rpr_xml) : 0);
  GtkTextTag *tag = g_hash_table_lookup(sl->edit_tags, key);
  if (tag) {
    g_free(key);
    return tag;
  }
  PangoFontDescription *fd = pango_font_description_new();
  pango_font_description_set_family(fd, sl_font_family(r->font));
  pango_font_description_set_absolute_size(fd, MAX(1, r->size * edit_fscale(sl) * view_scale(sl)) * PANGO_SCALE);
  pango_font_description_set_weight(fd, r->bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
  pango_font_description_set_style(fd, r->italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
  GdkRGBA rgba = {r->color.r, r->color.g, r->color.b, MAX(r->color.a, 0.2)};
  tag = gtk_text_buffer_create_tag(buf, NULL, "font-desc", fd, "foreground-rgba", &rgba, "underline",
                                   r->underline ? PANGO_UNDERLINE_SINGLE : PANGO_UNDERLINE_NONE, "strikethrough", r->strike, NULL);
  if (r->caps == 1) g_object_set(tag, "variant", PANGO_VARIANT_SMALL_CAPS, NULL);
  if (r->spacing) g_object_set(tag, "letter-spacing", (int)(r->spacing * edit_fscale(sl) * view_scale(sl) * PANGO_SCALE), NULL);
  if (r->has_mark) {
    GdkRGBA m = {r->mark.r, r->mark.g, r->mark.b, 1};
    g_object_set(tag, "background-rgba", &m, NULL);
  }
  pango_font_description_free(fd);
  SlRun *copy = g_new0(SlRun, 1);
  sl_run_copy(copy, r);
  g_free(copy->text);
  copy->text = NULL;
  g_object_set_data_full(G_OBJECT(tag), "sl-run", copy, free_run_data);
  g_hash_table_insert(sl->edit_tags, key, tag);
  return tag;
}

static GtkTextTag *para_tag(Sl *sl, GtkTextBuffer *buf, const SlPara *p, int index) {
  double sc = view_scale(sl) * edit_fscale(sl);
  GtkJustification j = p->align == SL_ALIGN_CENTER ? GTK_JUSTIFY_CENTER : p->align == SL_ALIGN_RIGHT ? GTK_JUSTIFY_RIGHT
                     : p->align == SL_ALIGN_JUSTIFY ? GTK_JUSTIFY_FILL : GTK_JUSTIFY_LEFT;
  double indent = p->bullet != SL_BULLET_NONE ? 0 : p->indent;
  double left = p->bullet != SL_BULLET_NONE ? p->mar_l : p->mar_l + MIN(indent, 0);
  GtkTextTag *tag = gtk_text_buffer_create_tag(buf, NULL, "justification", j, "accumulative-margin", TRUE, "left-margin", (int)MAX(0, left * sc),
                                               "indent", (int)(indent * sc), "pixels-above-lines",
                                               index ? (int)(p->spc_bef * sc) : 0, "pixels-below-lines", (int)(p->spc_aft * sc), NULL);
  SlPara *copy = g_new0(SlPara, 1);
  sl_para_copy(copy, p);
  for (int i = 0; i < copy->n_runs; i++) sl_run_clear(&copy->runs[i]);
  g_free(copy->runs);
  copy->runs = NULL;
  copy->n_runs = 0;
  g_object_set_data_full(G_OBJECT(tag), "sl-para", copy, free_para_data);
  g_object_set_data(G_OBJECT(tag), "sl-index", GINT_TO_POINTER(index + 1));
  return tag;
}

static GtkTextTag *align_tag(GtkTextBuffer *buf, SlAlign a) {
  static const char *names[] = {"sl-al-l", "sl-al-c", "sl-al-r", "sl-al-j"};
  GtkTextTag *t = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buf), names[a]);
  if (t) return t;
  GtkJustification j[] = {GTK_JUSTIFY_LEFT, GTK_JUSTIFY_CENTER, GTK_JUSTIFY_RIGHT, GTK_JUSTIFY_FILL};
  t = gtk_text_buffer_create_tag(buf, names[a], "justification", j[a], NULL);
  g_object_set_data(G_OBJECT(t), "sl-align", GINT_TO_POINTER(a + 1));
  return t;
}

static GtkTextTag *find_tag(GtkTextIter *it, const char *key) {
  GSList *tags = gtk_text_iter_get_tags(it);
  GtkTextTag *r = NULL;
  for (GSList *l = tags; l; l = l->next)
    if (g_object_get_data(l->data, key)) r = l->data;
  g_slist_free(tags);
  return r;
}

int sl_editor_para_index(GtkTextIter *it) {
  GtkTextTag *t = find_tag(it, "sl-index");
  return t ? GPOINTER_TO_INT(g_object_get_data(G_OBJECT(t), "sl-index")) - 1 : -1;
}

void sl_editor_rescale(Sl *sl) {
  GHashTableIter it;
  gpointer tag;
  if (!sl->text_view || !sl->edit_tags) return;
  double k = edit_fscale(sl) * view_scale(sl);
  g_hash_table_iter_init(&it, sl->edit_tags);
  while (g_hash_table_iter_next(&it, NULL, &tag)) {
    const SlRun *r = g_object_get_data(tag, "sl-run");
    PangoFontDescription *fd;
    g_object_get(tag, "font-desc", &fd, NULL);
    pango_font_description_set_absolute_size(fd, MAX(1, r->size * k) * PANGO_SCALE);
    g_object_set(tag, "font-desc", fd, NULL);
    pango_font_description_free(fd);
  }
  SlText **slot = text_slot(sl_cur_slide(sl)->shapes[sl->edit_shape], sl->edit_r, sl->edit_c), *t = slot ? *slot : NULL;
  GtkTextView *v = GTK_TEXT_VIEW(sl->text_view);
  if (t) {
    gtk_text_view_set_left_margin(v, (int)(t->ins_l * k));
    gtk_text_view_set_right_margin(v, (int)(t->ins_r * k));
    gtk_text_view_set_top_margin(v, (int)(t->ins_t * k));
    gtk_text_view_set_bottom_margin(v, (int)(t->ins_b * k));
  }
  gtk_widget_queue_resize(sl->text_view);
}

static gboolean edits_smart(Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  return s && sl->edit_shape >= 0 && sl->edit_shape < s->n_shapes && s->shapes[sl->edit_shape]->smart;
}

static void on_insert_after(GtkTextBuffer *buf, GtkTextIter *end, char *text, int len, Sl *sl) {
  GtkTextIter start = *end;
  gtk_text_iter_backward_chars(&start, g_utf8_strlen(text, len));
  GtkTextIter prev = start;
  GtkTextTag *rt = NULL, *pt = NULL, *at = NULL;
  if (gtk_text_iter_backward_char(&prev)) {
    rt = find_tag(&prev, "sl-run");
    pt = find_tag(&prev, "sl-para");
    at = find_tag(&prev, "sl-align");
  } else {
    GtkTextIter next = *end;
    rt = find_tag(&next, "sl-run");
    pt = find_tag(&next, "sl-para");
    at = find_tag(&next, "sl-align");
    if (!rt) rt = g_object_get_data(G_OBJECT(buf), "sl-default-run");
    if (!pt) pt = g_object_get_data(G_OBJECT(buf), "sl-default-para");
  }
  if (rt && !find_tag(&start, "sl-run")) gtk_text_buffer_apply_tag(buf, rt, &start, end);
  if (pt) gtk_text_buffer_apply_tag(buf, pt, &start, end);
  if (at) gtk_text_buffer_apply_tag(buf, at, &start, end);
  sl->edit_changed = TRUE;
}

static void on_buffer_changed(GtkTextBuffer *buf, Sl *sl) {
  if (!sl->edit_changed || !sl->doc->modified) od_doc_set_modified(sl->doc, TRUE);
  sl->edit_changed = TRUE;
  if (edits_smart(sl)) sl_smart_typed(sl);
  if (sl->text_view) gtk_widget_queue_resize(sl->text_view);
}

static int wrapped_height(GtkWidget *tv, int w) {
  GtkTextView *v = GTK_TEXT_VIEW(tv);
  int min, nat, y, h;
  gtk_widget_get_preferred_width(tv, &min, &nat);
  gtk_widget_get_preferred_height_for_width(tv, w, &min, &nat);
  if (gtk_widget_get_allocated_width(tv) == w) return nat;
  gtk_widget_size_allocate(tv, &(GtkAllocation){0, 0, w, 20000});
  GtkTextIter end;
  gtk_text_buffer_get_end_iter(gtk_text_view_get_buffer(v), &end);
  gtk_text_view_get_line_yrange(v, &end, &y, &h);
  return y + h + gtk_text_view_get_top_margin(v) + gtk_text_view_get_bottom_margin(v);
}

static gboolean overlay_position(GtkOverlay *ov, GtkWidget *child, GdkRectangle *r, Sl *sl) {
  if (child != sl->text_view) return FALSE;
  SlSlide *s = sl_cur_slide(sl);
  if (!s || sl->edit_shape < 0 || sl->edit_shape >= s->n_shapes) return FALSE;
  SlShape *sh = s->shapes[sl->edit_shape];
  double ox, oy, sc;
  sl_view_geometry(sl, &ox, &oy, &sc);
  double box[4];
  sl_shape_text_box(sh, sh->w, sh->h, box);
  if (is_table(sh) && !table_cell_box(sl, sh, sl->edit_r, sl->edit_c, box)) return FALSE;
  if (sh->smart) {
    if (!sl_smart_text_area(sh, sl->edit_r, box)) return FALSE;
    box[0] -= sh->x;
    box[1] -= sh->y;
  } else if (sl_shape_is_group(sh)) {
    if (sl->edit_r < 0 || sl->edit_r >= sh->n_children) return FALSE;
    SlShape at = *sh->children[sl->edit_r];
    sl_member_place(sh, &at);
    sl_shape_text_box(&at, at.w, at.h, box);
    box[0] += at.x - sh->x;
    box[1] += at.y - sh->y;
  }
  SlText **slot = text_slot(sh, sl->edit_r, sl->edit_c);
  int w = MAX(20, (int)round(box[2] * sc));
  int bh = (int)round(box[3] * sc), h = MAX(wrapped_height(child, w), 10);
  int y = (int)round(oy + (sh->y + box[1]) * sc);
  SlAnchor a = slot && *slot ? (*slot)->anchor : SL_ANCHOR_TOP;
  if (h < bh) {
    if (a == SL_ANCHOR_MIDDLE) y += (bh - h) / 2;
    else if (a == SL_ANCHOR_BOTTOM) y += bh - h;
  } else if (is_table(sh)) ;
  else if (a == SL_ANCHOR_BOTTOM) y -= h - bh;
  else if (a == SL_ANCHOR_MIDDLE) y -= (h - bh) / 2;
  r->x = (int)round(ox + (sh->x + box[0]) * sc);
  r->y = y;
  r->width = w;
  r->height = h;
  return TRUE;
}

static void place_cursor(Sl *sl, double wx, double wy) {
  if (!sl->text_view) return;
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
  GtkTextIter it;
  if (wx == -2) {
    GtkTextIter end;
    gtk_text_buffer_get_bounds(buf, &it, &end);
    gtk_text_buffer_select_range(buf, &end, &it);
    return;
  }
  if (wx <= -3) {
    gtk_text_buffer_get_iter_at_line(buf, &it, (int)(-3 - wx));
    if (!gtk_text_iter_ends_line(&it)) gtk_text_iter_forward_to_line_end(&it);
  } else if (wx < 0) {
    gtk_text_buffer_get_end_iter(buf, &it);
  } else {
    GtkAllocation a;
    gtk_widget_get_allocation(sl->text_view, &a);
    int bx, by;
    gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(sl->text_view), GTK_TEXT_WINDOW_WIDGET, (int)(wx - a.x), (int)(wy - a.y), &bx, &by);
    gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(sl->text_view), &it, bx, by);
  }
  gtk_text_buffer_place_cursor(buf, &it);
}

typedef struct { Sl *sl; double x, y; } CursorReq;

static gboolean place_cursor_idle(gpointer p) {
  CursorReq *c = p;
  c->sl->cursor_idle = 0;
  place_cursor(c->sl, c->x, c->y);
  return G_SOURCE_REMOVE;
}

void sl_editor_caret(Sl *sl, int line, gboolean home) {
  if (sl->cursor_idle) g_source_remove(sl->cursor_idle);
  sl->cursor_idle = 0;
  if (!sl->text_view) return;
  place_cursor(sl, -3 - line, -1);
  if (!home) return;
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_line(buf, &it, line);
  gtk_text_buffer_place_cursor(buf, &it);
}

void sl_editor_type(Sl *sl, int line, const char *s) {
  if (!sl->text_view) return;
  sl_editor_caret(sl, line, TRUE);
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
  GtkTextIter a, b;
  gtk_text_buffer_get_iter_at_line(buf, &a, line);
  int at = gtk_text_iter_get_offset(&a);
  gboolean had = !gtk_text_iter_ends_line(&a);
  if (had) {
    b = a;
    gtk_text_iter_forward_to_line_end(&b);
    gtk_text_iter_forward_char(&a);
    gtk_text_buffer_delete(buf, &a, &b);
  }
  gtk_text_buffer_insert(buf, &a, s, -1);
  if (had) {
    gtk_text_buffer_get_iter_at_offset(buf, &a, at);
    b = a;
    gtk_text_iter_forward_char(&b);
    gtk_text_buffer_delete(buf, &a, &b);
  }
  sl_editor_caret(sl, line, FALSE);
}

static void edit_next_cell(Sl *sl, int dir);

static gboolean next_placeholder(Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  for (int i = sl->edit_shape + 1; i < s->n_shapes; i++) {
    const SlShape *sh = s->shapes[i];
    if (sh->ph == SL_PH_NONE || sh->ph == SL_PH_DATE || sh->ph == SL_PH_FOOTER || sh->ph == SL_PH_SLIDENUM || is_table(sh) || sh->hidden || !can_edit_text(sh)) continue;
    sl_editor_commit_text(sl);
    select_shape(sl, i);
    start_text_edit(sl, i, -2, -1);
    return TRUE;
  }
  return FALSE;
}

static gboolean text_view_key(GtkWidget *w, GdkEventKey *e, Sl *sl) {
  if (e->keyval == GDK_KEY_Escape) {
    sl_editor_commit_text(sl);
    return TRUE;
  }
  if (edits_smart(sl)) return sl_smart_text_key(sl, e);
  const SlShape *at = sl->edit_r < 0 ? sel_shape(sl) : NULL;
  if (at && at->ph != SL_PH_NONE) {
    if ((e->state & GDK_CONTROL_MASK) && (e->keyval == GDK_KEY_Return || e->keyval == GDK_KEY_KP_Enter)) {
      if (!next_placeholder(sl)) sl_editor_slide_action(sl, "new", sl->cur);
      return TRUE;
    }
    if (e->keyval == GDK_KEY_Tab && (at->ph == SL_PH_TITLE || at->ph == SL_PH_CTR_TITLE || at->ph == SL_PH_SUBTITLE) && next_placeholder(sl)) return TRUE;
  }
  if (sl->edit_r >= 0 && (e->keyval == GDK_KEY_Tab || e->keyval == GDK_KEY_ISO_Left_Tab)) {
    edit_next_cell(sl, e->keyval == GDK_KEY_ISO_Left_Tab ? -1 : 1);
    return TRUE;
  }
  return FALSE;
}

static void edit_next_cell(Sl *sl, int dir) {
  int idx = sl->edit_shape, r = sl->edit_r, c = sl->edit_c;
  sl_editor_commit_text(sl);
  SlShape *sh = sel_shape(sl);
  if (!is_table(sh)) return;
  if (next_cell(sh->table, dir, &r, &c)) select_cell(sl, r, c);
  else if (dir > 0) {
    table_action(sl, "row-below");
    sl->cell_c = 0;
  } else return;
  start_text_edit(sl, idx, -2, -1);
}

void sl_editor_edit(Sl *sl, int idx, double wx, double wy) { start_text_edit(sl, idx, wx, wy); }

static void start_text_edit(Sl *sl, int idx, double wx, double wy) {
  SlSlide *s = sl_cur_slide(sl);
  if (!s || idx < 0 || idx >= s->n_shapes || !can_edit_text(s->shapes[idx])) return;
  sl_editor_commit_text(sl);
  SlShape *sh = s->shapes[idx];
  int er = -1, ec = -1;
  if (is_table(sh)) {
    er = sl->sel == idx && sl->cell_r >= 0 ? sl->cell_r : 0;
    ec = sl->sel == idx && sl->cell_c >= 0 ? sl->cell_c : 0;
    if (wx >= 0) {
      double px, py, lx, ly;
      widget_to_slide(sl, wx, wy, &px, &py);
      to_local(sh, px, py, &lx, &ly);
      table_cell_at(sl, sh, lx, ly, &er, &ec);
    }
    if (!*text_slot(sh, er, ec)) return;
  } else if (sh->smart) {
    double px = 0, py = 0;
    if (wx >= 0) widget_to_slide(sl, wx, wy, &px, &py);
    er = sl_smart_edit_child(sl, sh, px, py, wx >= 0);
    if (er < 0) return;
    ec = 0;
  } else if (sl_shape_is_group(sh)) {
    double px = 0, py = 0;
    if (wx >= 0) widget_to_slide(sl, wx, wy, &px, &py);
    er = text_member(sh, px, py, wx >= 0);
    if (er < 0) return;
    ec = 0;
  } else if (!sh->text) {
    push_undo(sl);
    s = mut(sl);
    sh = s->shapes[idx];
    SlColor white = sl_rgb(0xffffff);
    sh->text = new_text(sl, "", SL_ALIGN_CENTER, SL_ANCHOR_MIDDLE, &white);
    sh->dirty |= SL_DIRTY_TEXT;
  }
  const SlText *text = *text_slot(sh, er, ec);
  sl->edit_r = er;
  sl->edit_c = ec;
  sl->cell_r = is_table(sh) ? er : -1;
  sl->cell_c = is_table(sh) ? ec : -1;
  if (sl_sel_count(sl) > 1 && sl->sels) g_array_set_size(sl->sels, 0);
  sl->sel = idx;
  sl->edit_shape = idx;
  sl->edit_changed = FALSE;
  if (sl->edit_tags) g_hash_table_unref(sl->edit_tags);
  sl->edit_tags = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  GtkWidget *tv = gtk_text_view_new();
  sl->text_view = tv;
  gtk_style_context_add_class(gtk_widget_get_style_context(tv), "sl-textedit");
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), text->wrap ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE);
  double sc = view_scale(sl);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(tv), (int)(text->ins_l * sc));
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(tv), (int)(text->ins_r * sc));
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(tv), (int)(text->ins_t * sc));
  gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(tv), (int)(text->ins_b * sc));
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
  GtkTextIter end;
  for (int i = 0; i < text->n_paras; i++) {
    const SlPara *p = &text->paras[i];
    gtk_text_buffer_get_end_iter(buf, &end);
    int line_start = gtk_text_iter_get_offset(&end);
    GtkTextTag *pt = para_tag(sl, buf, p, i);
    if (i == 0) g_object_set_data(G_OBJECT(buf), "sl-default-para", pt);
    for (int k = 0; k < p->n_runs; k++) {
      const SlRun *r = &p->runs[k];
      GtkTextTag *rt = run_tag(sl, buf, r);
      if (i == 0 && k == 0) g_object_set_data(G_OBJECT(buf), "sl-default-run", rt);
      const char *t = r->kind == SL_RUN_BREAK ? " " : r->text ? r->text : "";
      if (!*t) continue;
      gtk_text_buffer_get_end_iter(buf, &end);
      gtk_text_buffer_insert_with_tags(buf, &end, t, -1, rt, NULL);
    }
    if (i + 1 < text->n_paras) {
      gtk_text_buffer_get_end_iter(buf, &end);
      const SlRun *last = p->n_runs ? &p->runs[p->n_runs - 1] : NULL;
      if (last) gtk_text_buffer_insert_with_tags(buf, &end, "\n", 1, run_tag(sl, buf, last), NULL);
      else gtk_text_buffer_insert(buf, &end, "\n", 1);
    }
    GtkTextIter a, b;
    gtk_text_buffer_get_iter_at_offset(buf, &a, line_start);
    gtk_text_buffer_get_end_iter(buf, &b);
    gtk_text_buffer_apply_tag(buf, pt, &a, &b);
  }
  if (!g_object_get_data(G_OBJECT(buf), "sl-default-run")) {
    SlRun dr = default_run(sl);
    if (sh->smart) {
      sl_smart_empty_run(sh, er, &dr);
      if (text->n_paras) gtk_text_view_set_justification(GTK_TEXT_VIEW(tv), text->paras[0].align == SL_ALIGN_CENTER ? GTK_JUSTIFY_CENTER : text->paras[0].align == SL_ALIGN_RIGHT ? GTK_JUSTIFY_RIGHT : GTK_JUSTIFY_LEFT);
    }
    g_object_set_data(G_OBJECT(buf), "sl-default-run", run_tag(sl, buf, &dr));
    sl_run_clear(&dr);
  }
  GtkTextTag *dt = g_object_get_data(G_OBJECT(buf), "sl-default-run");
  SlRun *dr = g_object_get_data(G_OBJECT(dt), "sl-run");
  char *css = g_strdup_printf("textview.sl-textedit text { caret-color: rgb(%d,%d,%d); }", (int)(dr->color.r * 255),
                              (int)(dr->color.g * 255), (int)(dr->color.b * 255));
  GtkCssProvider *prov = gtk_css_provider_new();
  gtk_css_provider_load_from_data(prov, css, -1, NULL);
  gtk_style_context_add_provider(gtk_widget_get_style_context(tv), GTK_STYLE_PROVIDER(prov), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  g_object_unref(prov);
  g_free(css);
  g_signal_connect_after(buf, "insert-text", G_CALLBACK(on_insert_after), sl);
  g_signal_connect(buf, "changed", G_CALLBACK(on_buffer_changed), sl);
  g_signal_connect(tv, "key-press-event", G_CALLBACK(text_view_key), sl);
  sl_spell_attach(sl, tv);
  sl->edit_changed = FALSE;
  gtk_overlay_add_overlay(GTK_OVERLAY(sl->overlay), tv);
  gtk_widget_show(tv);
  gtk_widget_grab_focus(tv);
  CursorReq *c = g_new(CursorReq, 1);
  *c = (CursorReq){sl, wx, wy};
  if (sl->cursor_idle) g_source_remove(sl->cursor_idle);
  sl->cursor_idle = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, place_cursor_idle, c, g_free);
  sl_view_flush(sl);
  update_bar(sl);
}

static void restyle_range(Sl *sl, GtkTextBuffer *buf, GtkTextIter *a, GtkTextIter *b, FmtProp p, double v, const SlColor *c) {
  int start = gtk_text_iter_get_offset(a), stop = gtk_text_iter_get_offset(b);
  int pos = start;
  while (pos < stop) {
    GtkTextIter it, next;
    gtk_text_buffer_get_iter_at_offset(buf, &it, pos);
    next = it;
    if (!gtk_text_iter_forward_to_tag_toggle(&next, NULL) || gtk_text_iter_get_offset(&next) > stop)
      gtk_text_buffer_get_iter_at_offset(buf, &next, stop);
    if (gtk_text_iter_get_offset(&next) <= pos) gtk_text_buffer_get_iter_at_offset(buf, &next, pos + 1);
    GtkTextTag *old = find_tag(&it, "sl-run");
    SlRun nr = {0};
    if (old) sl_run_copy(&nr, g_object_get_data(G_OBJECT(old), "sl-run"));
    else nr = default_run(sl);
    run_apply(&nr, p, v, c);
    GtkTextTag *nt = run_tag(sl, buf, &nr);
    sl_run_clear(&nr);
    if (old) gtk_text_buffer_remove_tag(buf, old, &it, &next);
    gtk_text_buffer_apply_tag(buf, nt, &it, &next);
    pos = gtk_text_iter_get_offset(&next);
  }
}

static void text_view_format(Sl *sl, FmtProp p, double v, const SlColor *c) {
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
  GtkTextIter a, b;
  if (!gtk_text_buffer_get_selection_bounds(buf, &a, &b)) gtk_text_buffer_get_bounds(buf, &a, &b);
  restyle_range(sl, buf, &a, &b, p, v, c);
  GtkTextTag *dt = g_object_get_data(G_OBJECT(buf), "sl-default-run");
  if (gtk_text_buffer_get_char_count(buf) == 0 && dt) {
    SlRun nr = {0};
    sl_run_copy(&nr, g_object_get_data(G_OBJECT(dt), "sl-run"));
    run_apply(&nr, p, v, c);
    g_object_set_data(G_OBJECT(buf), "sl-default-run", run_tag(sl, buf, &nr));
    sl_run_clear(&nr);
  }
  sl->edit_changed = TRUE;
  gtk_widget_queue_resize(sl->text_view);
  gtk_widget_grab_focus(sl->text_view);
}

static void text_view_align(Sl *sl, SlAlign al) {
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
  GtkTextIter a, b;
  gtk_text_buffer_get_selection_bounds(buf, &a, &b);
  gtk_text_iter_set_line_offset(&a, 0);
  if (!gtk_text_iter_ends_line(&b)) gtk_text_iter_forward_to_line_end(&b);
  gtk_text_iter_forward_char(&b);
  for (int i = 0; i < 4; i++) gtk_text_buffer_remove_tag(buf, align_tag(buf, i), &a, &b);
  gtk_text_buffer_apply_tag(buf, align_tag(buf, al), &a, &b);
  sl->edit_changed = TRUE;
  gtk_widget_grab_focus(sl->text_view);
}

static const SlPara *line_para(GtkTextIter *line_start, const SlText *orig, int line) {
  GtkTextTag *pt = find_tag(line_start, "sl-para");
  if (pt) return g_object_get_data(G_OBJECT(pt), "sl-para");
  if (orig->n_paras) return &orig->paras[MIN(line, orig->n_paras - 1)];
  return NULL;
}

static SlText *typed_text(Sl *sl, const SlText *old, GArray *from) {
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
  SlText *t = g_new0(SlText, 1);
  *t = *old;
  t->paras = NULL;
  t->n_paras = 0;
  t->bodypr_xml = g_strdup(old->bodypr_xml);
  t->lststyle_xml = g_strdup(old->lststyle_xml);
  GtkTextTag *dt = g_object_get_data(G_OBJECT(buf), "sl-default-run");
  int lines = gtk_text_buffer_get_line_count(buf);
  for (int ln = 0; ln < lines; ln++) {
    GtkTextIter it, eol;
    gtk_text_buffer_get_iter_at_line(buf, &it, ln);
    eol = it;
    if (!gtk_text_iter_ends_line(&eol)) gtk_text_iter_forward_to_line_end(&eol);
    const SlPara *tpl = line_para(&it, old, ln);
    int index = sl_editor_para_index(&it);
    g_array_append_val(from, index);
    SlPara *p = sl_text_add_para(t);
    if (tpl) {
      sl_para_copy(p, tpl);
      for (int k = 0; k < p->n_runs; k++) sl_run_clear(&p->runs[k]);
      g_free(p->runs);
      p->runs = NULL;
      p->n_runs = 0;
    }
    GtkTextTag *at = find_tag(&it, "sl-align");
    if (at) {
      SlAlign a = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(at), "sl-align")) - 1;
      if (a != p->align) { p->align = a; p->align_dirty = TRUE; }
    }
    int pos = gtk_text_iter_get_offset(&it), stop = gtk_text_iter_get_offset(&eol);
    SlRun *last = NULL;
    while (pos < stop) {
      GtkTextIter a, b;
      gtk_text_buffer_get_iter_at_offset(buf, &a, pos);
      GtkTextTag *rt = find_tag(&a, "sl-run");
      b = a;
      while (gtk_text_iter_get_offset(&b) < stop) {
        gtk_text_iter_forward_char(&b);
        if (gtk_text_iter_get_offset(&b) >= stop) break;
        if (find_tag(&b, "sl-run") != rt) break;
      }
      char *txt = gtk_text_buffer_get_text(buf, &a, &b, FALSE);
      SlRun *tr = rt ? g_object_get_data(G_OBJECT(rt), "sl-run") : dt ? g_object_get_data(G_OBJECT(dt), "sl-run") : NULL;
      char **pieces = g_strsplit(txt, " ", -1);
      for (int k = 0; pieces[k]; k++) {
        if (k) {
          SlRun *br = sl_para_add_run(p, "");
          if (tr) { g_free(br->text); sl_run_copy(br, tr); br->text = g_strdup(""); }
          br->kind = SL_RUN_BREAK;
        }
        if (!*pieces[k]) continue;
        SlRun *r = sl_para_add_run(p, NULL);
        if (tr) {
          g_free(r->text);
          sl_run_copy(r, tr);
        }
        g_free(r->text);
        r->text = g_strdup(pieces[k]);
        r->kind = SL_RUN_TEXT;
        last = r;
      }
      g_strfreev(pieces);
      g_free(txt);
      pos = gtk_text_iter_get_offset(&b);
    }
    if (!p->n_runs) {
      GtkTextIter prev = it;
      GtkTextTag *rt = find_tag(&prev, "sl-run");
      if (!rt && gtk_text_iter_backward_char(&prev)) rt = find_tag(&prev, "sl-run");
      SlRun *tr = rt ? g_object_get_data(G_OBJECT(rt), "sl-run") : dt ? g_object_get_data(G_OBJECT(dt), "sl-run") : NULL;
      SlRun *r = sl_para_add_run(p, NULL);
      if (tr) { g_free(r->text); sl_run_copy(r, tr); }
      g_free(r->text);
      r->text = g_strdup("");
      p->end_size = r->size;
    } else p->end_size = last ? last->size : p->end_size;
  }
  return t;
}

void sl_editor_commit_text(Sl *sl) {
  sl_smart_flush(sl);
  if (!sl->text_view) return;
  GtkWidget *tv = sl->text_view;
  int idx = sl->edit_shape;
  gboolean had_focus = gtk_widget_has_focus(tv);
  SlSlide *s = sl_cur_slide(sl);
  if (sl->edit_changed && s && idx >= 0 && idx < s->n_shapes) {
    gboolean smart = s->shapes[idx]->smart != NULL;
    if (!smart) { push_undo(sl); s = mut(sl); }
    GArray *from = g_array_new(FALSE, FALSE, sizeof(int));
    SlShape *sh = s->shapes[idx];
    SlText **slot = text_slot(sh, sl->edit_r, sl->edit_c), *old = *slot;
    SlText *t = typed_text(sl, old, from);
    if (smart) {
      sl_smart_commit(sl, idx, sl->edit_r, t, (const int *)from->data);
      sl_text_free(t);
    } else {
      *slot = t;
      sl_text_free(old);
      if (is_table(sh)) {
        sh->table->cells[sl->edit_r * sh->table->cols + sl->edit_c].dirty |= SL_DIRTY_TEXT;
      }
      text_changed(sl, sl_shape_is_group(sh) ? sh->children[sl->edit_r] : sh);
    }
    g_array_unref(from);
  }
  sl->text_view = NULL;
  sl->edit_shape = -1;
  sl->edit_r = sl->edit_c = -1;
  gtk_widget_destroy(tv);
  if (sl->edit_tags) {
    g_hash_table_unref(sl->edit_tags);
    sl->edit_tags = NULL;
  }
  if (had_focus) gtk_widget_grab_focus(sl->canvas);
  sl_view_flush(sl);
  changed(sl);
}

SlSlide *sl_editor_typed_slide(Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  int idx = sl->edit_shape;
  if (!sl->text_view || !sl->edit_changed || !s || idx < 0 || idx >= s->n_shapes) return NULL;
  s = sl_slide_copy(s);
  s->dirty = TRUE;
  SlShape *sh = s->shapes[idx];
  SlText **slot = text_slot(sh, sl->edit_r, sl->edit_c);
  if (!slot || !*slot) return s;
  GArray *from = g_array_new(FALSE, FALSE, sizeof(int));
  SlText *t = typed_text(sl, *slot, from);
  if (sh->smart) {
    sl_smart_typed_into(sl, s, sh, sl->edit_r, t, (const int *)from->data);
    sl_text_free(t);
  } else {
    sl_text_free(*slot);
    *slot = t;
    if (is_table(sh)) {
      sh->table->cells[sl->edit_r * sh->table->cols + sl->edit_c].dirty |= SL_DIRTY_TEXT;
      sh->dirty |= SL_DIRTY_TABLE;
    } else {
      if (sl_shape_is_group(sh)) sh = sh->children[sl->edit_r];
      sh->dirty |= SL_DIRTY_TEXT;
    }
    sl_shape_text_changed(sl->pres, sh);
  }
  g_array_unref(from);
  return s;
}

static void select_cell_at(Sl *sl, double x, double y) {
  SlShape *sh = sel_shape(sl);
  if (!is_table(sh)) return;
  double lx, ly;
  int r = -1, c = -1;
  to_local(sh, x, y, &lx, &ly);
  table_cell_at(sl, sh, lx, ly, &r, &c);
  select_cell(sl, r, c);
}

static struct { float *col, *row; int cols, rows; } drag_tbl;

static void drag_table_begin(Sl *sl, const SlShape *sh) {
  const SlTable *t = sh->table;
  double *cx = g_new(double, t->cols + 1), *ry = g_new(double, t->rows + 1);
  sl_table_layout(sl->pres, t, cx, ry);
  g_free(drag_tbl.col);
  g_free(drag_tbl.row);
  drag_tbl.col = g_new(float, t->cols);
  drag_tbl.row = g_new(float, t->rows);
  drag_tbl.cols = t->cols;
  drag_tbl.rows = t->rows;
  for (int i = 0; i < t->cols; i++) drag_tbl.col[i] = cx[i + 1] - cx[i];
  for (int i = 0; i < t->rows; i++) drag_tbl.row[i] = ry[i + 1] - ry[i];
  g_free(cx);
  g_free(ry);
}

static void drag_table_apply(Sl *sl, SlShape *sh) {
  SlTable *t = sh->table;
  if (t->cols != drag_tbl.cols || t->rows != drag_tbl.rows || sl->orig_w <= 0 || sl->orig_h <= 0) return;
  for (int i = 0; i < t->cols; i++) t->col_w[i] = drag_tbl.col[i] * sh->w / sl->orig_w;
  for (int i = 0; i < t->rows; i++) t->row_h[i] = drag_tbl.row[i] * sh->h / sl->orig_h;
  sh->dirty |= SL_DIRTY_TABLE;
  double bottom = sh->y + sh->h;
  table_refit(sl, sh);
  if (handle_dir[sl->drag_handle][1] < 0) sh->y = bottom - sh->h;
}

static void keep_originals(Sl *sl) {
  if (!sl->drag_orig) sl->drag_orig = g_ptr_array_new_with_free_func((GDestroyNotify)sl_shape_free);
  g_ptr_array_set_size(sl->drag_orig, 0);
  int n;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; i < n; i++) {
    SlShape *sh = s->shapes[idx[i]];
    if (sh->pinned) continue;
    SlRect b = sl_shape_bounds(sh);
    if (!sl->drag_orig->len) sl->drag_box = b;
    else {
      double x1 = MAX(sl->drag_box.x + sl->drag_box.w, b.x + b.w), y1 = MAX(sl->drag_box.y + sl->drag_box.h, b.y + b.h);
      sl->drag_box.x = MIN(sl->drag_box.x, b.x);
      sl->drag_box.y = MIN(sl->drag_box.y, b.y);
      sl->drag_box.w = x1 - sl->drag_box.x;
      sl->drag_box.h = y1 - sl->drag_box.y;
    }
    g_ptr_array_add(sl->drag_orig, sl_shape_copy(sh));
  }
}

static void rubber_begin(Sl *sl, gboolean keep) {
  sl->drag_mode = D_RUBBER;
  if (sl->rub_keep) g_array_unref(sl->rub_keep);
  sl->rub_keep = g_array_new(FALSE, FALSE, sizeof(int));
  int n;
  const int *idx = sl_sel_list(sl, &n);
  if (keep && n) g_array_append_vals(sl->rub_keep, idx, n);
  if (!keep) select_shape(sl, -1);
}

static void rubber_to(Sl *sl, double x, double y) {
  sl->rub_x = x;
  sl->rub_y = y;
  double x0 = MIN(x, sl->press_x), x1 = MAX(x, sl->press_x), y0 = MIN(y, sl->press_y), y1 = MAX(y, sl->press_y);
  SlSlide *s = sl_cur_slide(sl);
  GArray *a = g_array_copy(sl->rub_keep);
  for (int i = 0; i < s->n_shapes; i++) {
    const SlShape *sh = s->shapes[i];
    if (!sl_shape_pickable(sh) || sh->pinned) continue;
    SlRect b = sl_shape_bounds(sh);
    if (b.x > x1 || b.y > y1 || b.x + b.w < x0 || b.y + b.h < y0) continue;
    gboolean had = FALSE;
    for (guint k = 0; k < a->len; k++) had |= g_array_index(a, int, k) == i;
    if (!had) g_array_append_val(a, i);
  }
  if ((int)a->len != sl_sel_count(sl)) sl_sel_set(sl, (int *)a->data, a->len, -1);
  else for (guint k = 0; k < a->len; k++) if (!sl_sel_has(sl, g_array_index(a, int, k))) { sl_sel_set(sl, (int *)a->data, a->len, -1); break; }
  g_array_unref(a);
  sl_view_redraw(sl);
}

gboolean sl_editor_press(Sl *sl, GdkEventButton *e) {
  if (sl_pic_cut_press(sl, e)) return TRUE;
  double x, y;
  widget_to_slide(sl, e->x, e->y, &x, &y);
  if (sl->text_view) sl_editor_commit_text(sl);
  label_x = e->x;
  label_y = e->y;
  if (sl->crop >= 0 && e->button == 1) {
    int h = hit_handle(sl, e->x, e->y);
    if (e->type == GDK_BUTTON_PRESS && sl_crop_press(sl, x, y, h)) {
      sl->drag_mode = D_CROP;
      sl->drag_started = FALSE;
      sl->press_x = x;
      sl->press_y = y;
      return TRUE;
    }
    sl_crop_end(sl);
    if (e->type != GDK_BUTTON_PRESS) return TRUE;
  }
  if (e->type == GDK_2BUTTON_PRESS && e->button == 1) {
    int i = hit_shape(sl, x, y);
    sl->drag_mode = D_NONE;
    if (i < 0) return TRUE;
    const SlShape *sh = sl_cur_slide(sl)->shapes[i];
    if (sh->kind == SL_SHAPE_PIC && !sh->media && !sh->locked) { select_shape(sl, i); sl_crop_start(sl, i); }
    else if (sl_shape_is_group(sh) && !sh->pinned && sl_crop_in_group(sh, x, y)) { select_shape(sl, i); sl_crop_start_at(sl, i, x, y); }
    else start_text_edit(sl, i, e->x, e->y);
    return TRUE;
  }
  if (e->type != GDK_BUTTON_PRESS) return TRUE;
  if (e->button == 3) {
    int i = hit_shape(sl, x, y);
    if (i < 0) { select_shape(sl, -1); sl_canvas_menu(sl, e->x, e->y); return TRUE; }
    if (!sl_sel_has(sl, i)) select_shape(sl, i);
    if (sl_sel_count(sl) == 1) {
      select_cell_at(sl, x, y);
      sl_smart_click(sl, x, y);
    }
    sl_object_menu(sl, e->x, e->y);
    return TRUE;
  }
  if (e->button != 1) return TRUE;
  int h = hit_handle(sl, e->x, e->y);
  gboolean add = (e->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK)) != 0;
  sl->press_x = x;
  sl->press_y = y;
  sl->drag_started = sl->drag_copy = sl->drag_toggle = sl->drag_alone = FALSE;
  if (h >= H_CORNER) {
    SlShape *sh = sel_shape(sl);
    SlCorner c[SL_CORNERS_MAX];
    int n = sl_corners_get(sh, c);
    corner_k = MIN(h - H_CORNER, n - 1);
    corner_one = sl_corners_each || (e->state & GDK_MOD1_MASK);
    for (int k = 0; k < n; k++) corner_r0[k] = c[k].r;
    double lx, ly;
    to_local(sh, x, y, &lx, &ly);
    corner_p0 = sl_corner_along(sh, &c[corner_k], lx, ly);
    corner_now = round(c[corner_k].r);
    sl->drag_mode = D_CORNER;
    sl->drag_handle = corner_k;
  } else if (h >= 0) {
    sl->drag_mode = h == H_TURN ? D_TURN : sl_sel_count(sl) > 1 ? D_SCALE : D_SIZE;
    sl->drag_handle = h;
  } else {
    int i = hit_shape(sl, x, y);
    gboolean in = i >= 0 && sl_sel_has(sl, i);
    if (i < 0) rubber_begin(sl, add);
    else if (add) {
      if (in) sl->drag_toggle = TRUE;
      else sl_sel_toggle(sl, i);
      sl->drag_mode = D_MOVE;
    } else {
      if (in && sl_sel_count(sl) == 1) { select_cell_at(sl, x, y); sl_smart_click(sl, x, y); }
      if (in && sl_sel_count(sl) > 1) sl->drag_alone = TRUE;
      else select_shape(sl, i);
      sl->drag_mode = D_MOVE;
    }
    if (i >= 0) sl->drag_handle = i;
    if (i >= 0 && sl_cur_slide(sl)->shapes[i]->pinned) {
      sl->drag_mode = D_RUBBER;
      if (sl->rub_keep) g_array_unref(sl->rub_keep);
      sl->rub_keep = g_array_new(FALSE, FALSE, sizeof(int));
    }
  }
  SlShape *sh = sel_shape(sl);
  if (sh) {
    sl->orig_x = sh->x;
    sl->orig_y = sh->y;
    sl->orig_w = sh->w;
    sl->orig_h = sh->h;
    if (is_table(sh) && sl->drag_mode == D_SIZE) drag_table_begin(sl, sh);
  }
  return TRUE;
}

static void set_cursor(Sl *sl, const char *name) {
  GdkWindow *win = gtk_widget_get_window(sl->canvas);
  if (!win) return;
  GdkCursor *c = name ? gdk_cursor_new_from_name(gdk_window_get_display(win), name) : NULL;
  gdk_window_set_cursor(win, c);
  if (c) g_object_unref(c);
}

static const char *handle_cursor(const SlShape *sh, int h) {
  static const char *names[8] = {"nwse-resize", "ns-resize", "nesw-resize", "ew-resize", "nwse-resize", "ns-resize", "nesw-resize", "ew-resize"};
  int k = ((h + (int)round(fmod(fmod(sh->rot, 360) + 360, 360) / 45)) % 8 + 8) % 8;
  return names[k];
}

static void do_resize(Sl *sl, SlShape *sh, double x, double y, gboolean keep_aspect) {
  SlShape o = *sh;
  o.x = sl->orig_x;
  o.y = sl->orig_y;
  o.w = sl->orig_w;
  o.h = sl->orig_h;
  if (is_line_shape(sh)) {
    double p[4];
    line_points(&o, &p[0], &p[1], &p[2], &p[3]);
    int k = sl->drag_handle == 0 ? 0 : 1;
    p[k * 2] = x;
    p[k * 2 + 1] = y;
    if (keep_aspect) {
      int a = 1 - k;
      double dx = p[k * 2] - p[a * 2], dy = p[k * 2 + 1] - p[a * 2 + 1];
      double ang = round(atan2(dy, dx) / (G_PI / 4)) * (G_PI / 4), len = hypot(dx, dy);
      p[k * 2] = p[a * 2] + cos(ang) * len;
      p[k * 2 + 1] = p[a * 2 + 1] + sin(ang) * len;
    }
    sh->x = MIN(p[0], p[2]);
    sh->y = MIN(p[1], p[3]);
    sh->w = fabs(p[2] - p[0]);
    sh->h = fabs(p[3] - p[1]);
    sh->flip_h = p[0] > p[2];
    sh->flip_v = p[1] > p[3];
    return;
  }
  double lx, ly;
  to_local(&o, x, y, &lx, &ly);
  int hx = handle_dir[sl->drag_handle][0], hy = handle_dir[sl->drag_handle][1];
  double l = 0, t = 0, r = o.w, b = o.h, minsz = 4;
  if (hx < 0) l = MIN(lx, r - minsz);
  if (hx > 0) r = MAX(lx, l + minsz);
  if (hy < 0) t = MIN(ly, b - minsz);
  if (hy > 0) b = MAX(ly, t + minsz);
  if (keep_aspect && o.w > 0 && o.h > 0) {
    double sx = (r - l) / o.w, sy = (b - t) / o.h;
    double s = hx && hy ? MAX(sx, sy) : hx ? sx : sy;
    double nw = o.w * s, nh = o.h * s;
    if (hx < 0) l = r - nw; else if (hx > 0) r = l + nw; else { l = (o.w - nw) / 2; r = l + nw; }
    if (hy < 0) t = b - nh; else if (hy > 0) b = t + nh; else { t = (o.h - nh) / 2; b = t + nh; }
  }
  double cx, cy;
  to_world(&o, (l + r) / 2, (t + b) / 2, &cx, &cy);
  sh->w = r - l;
  sh->h = b - t;
  sh->x = cx - sh->w / 2;
  sh->y = cy - sh->h / 2;
}

static void size_snap(Sl *sl, SlShape *sh, double tol, gboolean keep) {
  int hx = handle_dir[sl->drag_handle][0], hy = handle_dir[sl->drag_handle][1];
  double dx = hx ? sl_snap_edge(hx > 0 ? sh->x + sh->w : sh->x, TRUE, tol) : 0, dy = hy ? sl_snap_edge(hy > 0 ? sh->y + sh->h : sh->y, FALSE, tol) : 0;
  double w = sh->w + (hx > 0 ? dx : -dx), h = sh->h + (hy > 0 ? dy : -dy);
  if (keep && sl->orig_w > 0 && sl->orig_h > 0) {
    if (dx && (!dy || fabs(dx) <= fabs(dy))) h = w * sl->orig_h / sl->orig_w;
    else if (dy) w = h * sl->orig_w / sl->orig_h;
  }
  if (w < 4 || h < 4) return;
  double cx = sh->x + sh->w / 2, cy = sh->y + sh->h / 2;
  sh->x = hx < 0 ? sh->x + sh->w - w : hx ? sh->x : cx - w / 2;
  sh->y = hy < 0 ? sh->y + sh->h - h : hy ? sh->y : cy - h / 2;
  sh->w = w;
  sh->h = h;
}

static void drag_size(Sl *sl, SlShape *sh, double x, double y, double tol, guint mods) {
  gboolean keep = (mods & GDK_SHIFT_MASK) != 0, line = is_line_shape(sh), middle = (mods & GDK_CONTROL_MASK) != 0;
  if (mods & GDK_MOD1_MASK) tol = 0;
  sl_snap_clear();
  if (line) {
    if (!keep && tol) {
      x += sl_snap_edge(x, TRUE, tol);
      y += sl_snap_edge(y, FALSE, tol);
      SlRect p = {x, y, 0, 0, 0};
      sl_snap_mark(&p, TRUE, TRUE);
    }
    do_resize(sl, sh, x, y, keep);
    return;
  }
  if (sh->kind == SL_SHAPE_PIC && sl->drag_handle % 2 == 0) keep = !keep;
  do_resize(sl, sh, x, y, keep);
  if (middle) {
    double w = MAX(2 * sh->w - sl->orig_w, 4), h = MAX(2 * sh->h - sl->orig_h, 4);
    sh->x = sl->orig_x + (sl->orig_w - w) / 2;
    sh->y = sl->orig_y + (sl->orig_h - h) / 2;
    sh->w = w;
    sh->h = h;
  } else if (tol && fabs(sh->rot) < .01) {
    size_snap(sl, sh, tol, keep);
    SlRect b = {sh->x, sh->y, sh->w, sh->h, 0};
    sl_snap_mark(&b, handle_dir[sl->drag_handle][0] != 0, handle_dir[sl->drag_handle][1] != 0);
  }
  if (is_table(sh)) drag_table_apply(sl, sh);
  if (sh->smart && sh->n_children < 60) sl_smart_resized(sl);
  if (sh->kind == SL_SHAPE_SP && sh->text && sh->text->autofit == SL_AUTOFIT_RESIZE) {
    double h = sl_text_height(sl->pres, sh->text, sh->w);
    if (h > sh->h) sh->h = h;
  }
}

static void drag_scale(Sl *sl, double x, double y, double tol) {
  const SlRect *b = &sl->drag_box;
  int hx = handle_dir[sl->drag_handle][0], hy = handle_dir[sl->drag_handle][1];
  double ax = hx > 0 ? b->x : b->x + b->w, ay = hy > 0 ? b->y : b->y + b->h;
  double kx = b->w > 1 ? (x - ax) * hx / b->w : 0, ky = b->h > 1 ? (y - ay) * hy / b->h : 0, k = MAX(MAX(kx, ky), .05);
  if (tol) {
    double ex = ax + hx * b->w * k, ey = ay + hy * b->h * k, dx = sl_snap_edge(ex, TRUE, tol), dy = sl_snap_edge(ey, FALSE, tol);
    if (dx && b->w > 1 && (!dy || fabs(dx) <= fabs(dy))) k += dx * hx / b->w;
    else if (dy && b->h > 1) k += dy * hy / b->h;
  }
  SlRect now = {hx > 0 ? ax : ax - b->w * k, hy > 0 ? ay : ay - b->h * k, b->w * k, b->h * k, 0};
  if (tol) sl_snap_mark(&now, TRUE, TRUE); else sl_snap_clear();
  int n, q = 0;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; i < n; i++) {
    SlShape *sh = s->shapes[idx[i]];
    if (sh->pinned || q >= (int)sl->drag_orig->len) continue;
    const SlShape *o = sl->drag_orig->pdata[q++];
    double cx = ax + (o->x + o->w / 2 - ax) * k, cy = ay + (o->y + o->h / 2 - ay) * k;
    sh->w = o->w * k;
    sh->h = o->h * k;
    sh->x = cx - sh->w / 2;
    sh->y = cy - sh->h / 2;
    if (is_table(sh)) {
      for (int c = 0; c < sh->table->cols; c++) sh->table->col_w[c] = o->table->col_w[c] * k;
      for (int r = 0; r < sh->table->rows; r++) sh->table->row_h[r] = o->table->row_h[r] * k;
      sh->dirty |= SL_DIRTY_TABLE;
      table_refit(sl, sh);
    }
    sh->dirty |= SL_DIRTY_XFRM;
  }
}

static void drag_move(Sl *sl, double dx, double dy, double tol, gboolean straight) {
  gboolean fx = TRUE, fy = TRUE;
  if (straight) { if (fabs(dx) >= fabs(dy)) { dy = 0; fy = FALSE; } else { dx = 0; fx = FALSE; } }
  SlRect b = sl->drag_box;
  b.x += dx;
  b.y += dy;
  if (tol) sl_snap_box(&b, tol, fx, fy); else sl_snap_clear();
  dx = b.x - sl->drag_box.x;
  dy = b.y - sl->drag_box.y;
  int n, q = 0;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; i < n; i++) {
    SlShape *sh = s->shapes[idx[i]];
    if (sh->pinned || q >= (int)sl->drag_orig->len) continue;
    const SlShape *o = sl->drag_orig->pdata[q++];
    sh->x = o->x + dx;
    sh->y = o->y + dy;
    sh->dirty |= SL_DIRTY_XFRM;
  }
}

static double turn_snap(double a, guint mods) {
  if (mods & GDK_SHIFT_MASK) a = round(a / 15) * 15;
  else if (!(mods & GDK_MOD1_MASK) && fabs(a - round(a / 45) * 45) < 4) a = round(a / 45) * 45;
  else a = round(a);
  return fmod(a + 720, 360);
}

static void drag_turn(SlShape *sh, double x, double y, guint mods) {
  sh->rot = turn_snap(atan2(y - sh->y - sh->h / 2, x - sh->x - sh->w / 2) / DEG - 90, mods);
}

static void turn_several(Sl *sl, double angle) {
  double cx = sl->drag_box.x + sl->drag_box.w / 2, cy = sl->drag_box.y + sl->drag_box.h / 2, c = cos(angle * DEG), z = sin(angle * DEG);
  int n, q = 0;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = sl_cur_slide(sl);
  sl->drag_angle = angle;
  for (int i = 0; i < n; i++) {
    SlShape *sh = s->shapes[idx[i]];
    if (sh->pinned || q >= (int)sl->drag_orig->len) continue;
    const SlShape *o = sl->drag_orig->pdata[q++];
    if (is_line_shape(o) && (!o->prst || !strstr(o->prst, "entConnector")) && (!o->prst || !strstr(o->prst, "urvedConnector"))) {
      double p[4];
      line_points(o, &p[0], &p[1], &p[2], &p[3]);
      for (int k = 0; k < 4; k += 2) { double dx = p[k] - cx, dy = p[k + 1] - cy; p[k] = cx + dx * c - dy * z; p[k + 1] = cy + dx * z + dy * c; }
      sh->rot = 0;
      sh->x = MIN(p[0], p[2]); sh->y = MIN(p[1], p[3]);
      sh->w = fabs(p[2] - p[0]); sh->h = fabs(p[3] - p[1]);
      sh->flip_h = p[2] < p[0]; sh->flip_v = p[3] < p[1];
    } else {
      double dx = o->x + o->w / 2 - cx, dy = o->y + o->h / 2 - cy;
      sh->x = cx + dx * c - dy * z - o->w / 2;
      sh->y = cy + dx * z + dy * c - o->h / 2;
      sh->rot = fmod(o->rot + angle, 360);
    }
    sh->dirty |= SL_DIRTY_XFRM;
  }
}

static void drag_corner(SlShape *sh, double x, double y, guint state) {
  SlCorner c[SL_CORNERS_MAX];
  int n = sl_corners_get(sh, c);
  if (corner_k >= n) return;
  const SlCorner *k = &c[corner_k];
  double lx, ly;
  to_local(sh, x, y, &lx, &ly);
  double r0 = corner_r0[corner_k], r = (r0 / MAX(k->sin_half, 1e-3) + sl_corner_along(sh, k, lx, ly) - corner_p0) * k->sin_half;
  r = (state & GDK_SHIFT_MASK) ? round(r / 5) * 5 : round(r);
  r = MAX(r, 0);
  if (corner_one) {
    float v[SL_CORNERS_MAX];
    for (int i = 0; i < n; i++) v[i] = (float)corner_r0[i];
    sl_corners_set(sh, v);
    sl_corners_put(sh, corner_k, r);
  } else sl_corners_put(sh, -1, r);
  n = sl_corners_get(sh, c);
  corner_now = round(c[corner_k].r);
}

static void drag_end(Sl *sl) {
  sl->drag_mode = D_NONE;
  sl->drag_started = FALSE;
  sl_snap_end();
  if (sl->drag_orig) g_ptr_array_set_size(sl->drag_orig, 0);
}

gboolean sl_editor_motion(Sl *sl, GdkEventMotion *e) {
  double x, y;
  widget_to_slide(sl, e->x, e->y, &x, &y);
  label_x = e->x;
  label_y = e->y;
  if (!(e->state & GDK_BUTTON1_MASK) || sl->drag_mode == D_NONE) {
    int h = hit_handle(sl, e->x, e->y);
    SlShape *sh = sel_shape(sl);
    int over = hit_shape(sl, x, y);
    set_cursor(sl, h >= H_CORNER ? "default" : h == H_TURN ? "grab" : h >= 0 ? (sl_sel_count(sl) > 1 ? (h % 4 ? "nesw-resize" : "nwse-resize") : is_line_shape(sh) ? "crosshair" : handle_cursor(sh, h))
                   : over >= 0 && !sl_cur_slide(sl)->shapes[over]->pinned ? "move" : NULL);
    if (over != hover_shape) {
      hover_shape = over;
      sl_view_redraw(sl);
    }
    return TRUE;
  }
  double ox, oy, sc;
  sl_view_geometry(sl, &ox, &oy, &sc);
  if (!sl->drag_started) {
    if (hypot(x - sl->press_x, y - sl->press_y) * sc < 3) return TRUE;
    sl->drag_started = TRUE;
    sl_smart_hide(sl);
    if (sl->drag_mode == D_RUBBER) { if (!sl->rub_keep->len) select_shape(sl, -1); }
    else {
      drag_clean = !sl->doc->modified;
      push_undo(sl);
      mut(sl);
      if (sl->drag_mode == D_MOVE && (e->state & (GDK_MOD1_MASK | GDK_CONTROL_MASK))) {
        sl->drag_copy = TRUE;
        sl_obj_clone(sl, 0, 0);
      }
      keep_originals(sl);
      sl_snap_begin(sl);
    }
    sl_objbar_sync(sl);
  }
  if (sl->drag_mode == D_RUBBER) { rubber_to(sl, x, y); return TRUE; }
  SlSlide *s = sl_cur_slide(sl);
  sl_slide_touch(s);
  SlShape *sh = s->shapes[sl->sel];
  double tol = 6 / sc;
  if (sl->drag_mode == D_MOVE) {
    gboolean free = (e->state & GDK_MOD1_MASK) && !sl->drag_copy;
    drag_move(sl, x - sl->press_x, y - sl->press_y, free ? 0 : tol, (e->state & GDK_SHIFT_MASK) != 0);
  } else if (sl->drag_mode == D_SCALE) drag_scale(sl, x, y, e->state & GDK_MOD1_MASK ? 0 : tol);
  else if (sl->drag_mode == D_CROP) sl_crop_drag(sl, x, y, (e->state & GDK_SHIFT_MASK) != 0);
  else if (sl->drag_mode == D_CORNER) drag_corner(sh, x, y, e->state);
  else if (sl->drag_mode == D_TURN && sl_sel_count(sl) > 1) {
    const SlRect *b = &sl->drag_box;
    turn_several(sl, turn_snap(atan2(y - b->y - b->h / 2, x - b->x - b->w / 2) / DEG - 90, e->state));
  } else {
    if (sl->drag_mode == D_TURN) drag_turn(sh, x, y, e->state);
    else drag_size(sl, sh, x, y, tol, e->state);
    sh->dirty |= SL_DIRTY_XFRM;
  }
  sl_view_redraw(sl);
  return TRUE;
}

gboolean sl_editor_release(Sl *sl, GdkEventButton *e) {
  if (e->button != 1) return TRUE;
  SlDrag was = sl->drag_mode;
  if (sl->drag_started) {
    drag_end(sl);
    if (was == D_SIZE) sl_smart_resized(sl);
    if (was == D_RUBBER) sl_editor_update(sl); else changed(sl);
    sl_view_redraw(sl);
    return TRUE;
  }
  drag_end(sl);
  if (was == D_MOVE || was == D_RUBBER) {
    if (sl->drag_toggle) sl_sel_toggle(sl, sl->drag_handle);
    else if (sl->drag_alone) select_shape(sl, sl->drag_handle);
    else if (was == D_MOVE && sl_sel_count(sl) == 1 && !(e->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK))) {
      SlShape *sh = sel_shape(sl);
      if (sl_shape_picture_place(sh)) { pick_image(sl); return TRUE; }
      if (sh && sh->ph != SL_PH_NONE && sh->text && can_edit_text(sh)) {
        char *t = sl_text_plain(sh->text);
        gboolean empty = !*t;
        g_free(t);
        if (empty) { start_text_edit(sl, sl->sel, e->x, e->y); return TRUE; }
      }
    }
  }
  sl->drag_toggle = sl->drag_alone = FALSE;
  sl_view_redraw(sl);
  return TRUE;
}

void sl_editor_resize(Sl *sl, SlShape *sh, double x, double y, gboolean keep) { do_resize(sl, sh, x, y, keep); }
void sl_editor_fill(Sl *sl, const GdkRGBA *c) { SlColor k = c ? sl_rgba(c->red, c->green, c->blue, 1) : sl_rgb(0); fill_shape(sl, c ? &k : NULL); }
void sl_editor_table_action(Sl *sl, const char *action) { table_action(sl, action); }
gboolean sl_editor_can_type(Sl *sl) { return can_edit_text(sel_shape(sl)); }

static gboolean next_object(Sl *sl, int dir) {
  SlSlide *s = sl_cur_slide(sl);
  int n = s ? s->n_shapes : 0, i = sl->sel >= 0 ? sl->sel : dir > 0 ? -1 : n;
  for (int k = 0; k < n; k++) {
    i = (i + dir + n) % n;
    if (sl_shape_pickable(s->shapes[i])) { select_shape(sl, i); return TRUE; }
  }
  return FALSE;
}

static gboolean type_into(Sl *sl, int idx, guint keyval) {
  SlSlide *s = sl_cur_slide(sl);
  gunichar ch = gdk_keyval_to_unicode(keyval);
  if (!s || idx < 0 || ch <= ' ' || !g_unichar_isprint(ch) || sl_sel_count(sl) > 1) return FALSE;
  const SlShape *sh = s->shapes[idx];
  if (sh->smart || sh->pinned || sl_shape_is_group(sh) || !can_edit_text(sh)) return FALSE;
  char buf[8] = {0};
  g_unichar_to_utf8(ch, buf);
  start_text_edit(sl, idx, -1, -1);
  if (!sl->text_view) return TRUE;
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
  GtkTextIter from, end;
  if (sl->cursor_idle) { g_source_remove(sl->cursor_idle); sl->cursor_idle = 0; }
  gtk_text_buffer_get_bounds(b, &from, &end);
  if (gtk_text_iter_forward_char(&from)) gtk_text_buffer_delete(b, &from, &end);
  gboolean one = gtk_text_buffer_get_char_count(b) > 0;
  gtk_text_buffer_get_end_iter(b, &end);
  gtk_text_buffer_place_cursor(b, &end);
  gtk_text_buffer_insert_at_cursor(b, buf, -1);
  if (one) {
    gtk_text_buffer_get_start_iter(b, &from);
    end = from;
    gtk_text_iter_forward_char(&end);
    gtk_text_buffer_delete(b, &from, &end);
  }
  gtk_text_buffer_get_end_iter(b, &end);
  gtk_text_buffer_place_cursor(b, &end);
  return TRUE;
}

static int empty_placeholder(Sl *sl) {
  const SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; s && i < s->n_shapes; i++) {
    const SlShape *sh = s->shapes[i];
    if (sh->ph == SL_PH_NONE || sh->ph == SL_PH_DATE || sh->ph == SL_PH_FOOTER || sh->ph == SL_PH_SLIDENUM || sh->kind != SL_SHAPE_SP || sh->hidden || !sh->text || !can_edit_text(sh)) continue;
    gboolean has = FALSE;
    for (int p = 0; p < sh->text->n_paras; p++) for (int r = 0; r < sh->text->paras[p].n_runs; r++) has |= sh->text->paras[p].runs[r].text && *sh->text->paras[p].runs[r].text;
    if (!has) return i;
  }
  return -1;
}

gboolean sl_editor_key(Sl *sl, GdkEventKey *e) {
  if (sl_pic_cutting(sl)) return sl_pic_cut_key(sl, e);
  guint mods = e->state & gtk_accelerator_get_default_mod_mask();
  gboolean ctrl = (mods & GDK_CONTROL_MASK) != 0, shift = (mods & GDK_SHIFT_MASK) != 0;
  gboolean alt = (mods & GDK_MOD1_MASK) != 0;
  guint k = gdk_keyval_to_lower(e->keyval);
  if (ctrl && !alt && !sl->drag_started && k == GDK_KEY_m) { sl_editor_slide_action(sl, "new", sl->cur); return TRUE; }
  if (sl->drag_started) {
    if (e->keyval == GDK_KEY_Escape) {
      gboolean band = sl->drag_mode == D_RUBBER;
      drag_end(sl);
      if (!band) { undo_redo(sl, FALSE); g_ptr_array_set_size(sl->redo, 0); if (drag_clean) od_doc_set_modified(sl->doc, FALSE); }
      update_bar(sl);
      sl_view_redraw(sl);
      return TRUE;
    }
    return e->keyval != GDK_KEY_Shift_L && e->keyval != GDK_KEY_Shift_R && e->keyval != GDK_KEY_Control_L && e->keyval != GDK_KEY_Control_R;
  }
  if (sl->text_view) {
    if (e->keyval == GDK_KEY_Escape) { sl_editor_commit_text(sl); return TRUE; }
    if (ctrl && k == GDK_KEY_b) { format_shape(sl, F_BOLD, !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(sl->b_bold)), NULL); update_bar(sl); return TRUE; }
    if (ctrl && k == GDK_KEY_i) { format_shape(sl, F_ITALIC, !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(sl->b_italic)), NULL); update_bar(sl); return TRUE; }
    if (ctrl && k == GDK_KEY_u) { format_shape(sl, F_UNDERLINE, !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(sl->b_under)), NULL); update_bar(sl); return TRUE; }
    if (ctrl && (k == GDK_KEY_z || k == GDK_KEY_y)) { sl_editor_commit_text(sl); undo_redo(sl, k == GDK_KEY_y || shift); return TRUE; }
    return FALSE;
  }
  if (ctrl && k == GDK_KEY_z) { undo_redo(sl, shift); return TRUE; }
  if (ctrl && k == GDK_KEY_y) { undo_redo(sl, TRUE); return TRUE; }
  if (ctrl && k == GDK_KEY_m) { sl_editor_slide_action(sl, "new", sl->cur); return TRUE; }
  if (ctrl && !alt && k == GDK_KEY_v) { sl_clip_paste(sl); return TRUE; }
  if (ctrl && !alt && k == GDK_KEY_a) { sl_sel_all(sl); return TRUE; }
  SlShape *sh = sel_shape(sl);
  int count = sl_sel_count(sl);
  if (!sh) {
    if (!(mods & ~GDK_SHIFT_MASK) && (e->keyval == GDK_KEY_Tab || e->keyval == GDK_KEY_ISO_Left_Tab)) return next_object(sl, e->keyval == GDK_KEY_ISO_Left_Tab || shift ? -1 : 1);
    int i = mods & ~GDK_SHIFT_MASK ? -1 : empty_placeholder(sl);
    if (i >= 0 && gdk_keyval_to_unicode(e->keyval) > ' ') { select_shape(sl, i); return type_into(sl, i, e->keyval); }
    return FALSE;
  }
  if (sl->crop >= 0 && (e->keyval == GDK_KEY_Escape || e->keyval == GDK_KEY_Return || e->keyval == GDK_KEY_KP_Enter)) { sl_crop_end(sl); return TRUE; }
  if (ctrl && alt && k == GDK_KEY_c) { sl_style_copy(sl); return TRUE; }
  if (ctrl && alt && k == GDK_KEY_v) { sl_style_paste(sl); return TRUE; }
  if (ctrl && k == GDK_KEY_g) { if (shift) sl_obj_ungroup(sl); else sl_obj_group(sl); return TRUE; }
  if (ctrl && shift && k == GDK_KEY_l) { sl_obj_lock(sl); return TRUE; }
  guint plain = 0;
  if (ctrl) gdk_keymap_translate_keyboard_state(gdk_keymap_get_for_display(gtk_widget_get_display(sl->canvas)), e->hardware_keycode, 0, 0, &plain, NULL, NULL, NULL);
  if (ctrl && (plain == GDK_KEY_bracketright || k == GDK_KEY_bracketright)) { sl_obj_order(sl, shift ? "front" : "forward"); return TRUE; }
  if (ctrl && (plain == GDK_KEY_bracketleft || k == GDK_KEY_bracketleft)) { sl_obj_order(sl, shift ? "back" : "backward"); return TRUE; }
  if (ctrl && k == GDK_KEY_c) { copy_selected(sl); return TRUE; }
  if (ctrl && k == GDK_KEY_x) { copy_selected(sl); sl_obj_delete(sl); return TRUE; }
  if (ctrl && k == GDK_KEY_d) { sl_obj_duplicate(sl); return TRUE; }
  if (ctrl && k == GDK_KEY_b) { format_shape(sl, F_BOLD, !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(sl->b_bold)), NULL); return TRUE; }
  if (ctrl && k == GDK_KEY_i) { format_shape(sl, F_ITALIC, !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(sl->b_italic)), NULL); return TRUE; }
  if (ctrl && k == GDK_KEY_u) { format_shape(sl, F_UNDERLINE, !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(sl->b_under)), NULL); return TRUE; }
  if (count == 1 && sh->smart && sl_smart_key(sl, e)) return TRUE;
  if (mods & ~GDK_SHIFT_MASK) return FALSE;
  double step = shift ? 10 : 1;
  if (count == 1 && is_table(sh) && sl->cell_r >= 0) {
    const SlTable *t = sh->table;
    int r = sl->cell_r, c = sl->cell_c;
    switch (e->keyval) {
      case GDK_KEY_Escape: select_cell(sl, -1, -1); return TRUE;
      case GDK_KEY_Delete: case GDK_KEY_BackSpace: case GDK_KEY_KP_Delete: table_action(sl, "clear"); return TRUE;
      case GDK_KEY_Left: case GDK_KEY_ISO_Left_Tab: if (next_cell(t, -1, &r, &c)) select_cell(sl, r, c); return TRUE;
      case GDK_KEY_Right: case GDK_KEY_Tab: if (next_cell(t, 1, &r, &c)) select_cell(sl, r, c); return TRUE;
      case GDK_KEY_Up: case GDK_KEY_Down: {
        int d = e->keyval == GDK_KEY_Up ? -1 : 1;
        do r += d; while (r >= 0 && r < t->rows && t->cells[r * t->cols + c].merged);
        if (r >= 0 && r < t->rows) select_cell(sl, r, c);
        return TRUE;
      }
    }
  }
  switch (e->keyval) {
    case GDK_KEY_Escape: select_shape(sl, -1); return TRUE;
    case GDK_KEY_Delete: case GDK_KEY_BackSpace: case GDK_KEY_KP_Delete: sl_obj_delete(sl); return TRUE;
    case GDK_KEY_Left: nudge(sl, -step, 0); return TRUE;
    case GDK_KEY_Right: nudge(sl, step, 0); return TRUE;
    case GDK_KEY_Up: nudge(sl, 0, -step); return TRUE;
    case GDK_KEY_Down: nudge(sl, 0, step); return TRUE;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_F2:
      start_text_edit(sl, sl->sel, -1, -1);
      return TRUE;
    case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab: return next_object(sl, e->keyval == GDK_KEY_ISO_Left_Tab || shift ? -1 : 1);
  }
  if (type_into(sl, sl->sel, e->keyval)) return TRUE;
  return FALSE;
}

void sl_editor_reorder(Sl *sl, int from, int to) {
  int n = sl->pres->slides->len;
  if (from < 0 || from >= n || to < 0 || to >= n || from == to) return;
  sl_editor_slides_move(sl, &from, 1, to > from ? to + 1 : to);
}

void sl_editor_slides_move(Sl *sl, const int *idx, int n, int to) {
  GPtrArray *a = sl->pres->slides;
  if (n < 1) return;
  if (to >= idx[0] && to <= idx[n - 1] + 1 && idx[n - 1] - idx[0] == n - 1) return;
  int *was = g_memdup2(idx, n * sizeof(int)), cur = sl->cur, cur_at = 0;
  sl_editor_commit_text(sl);
  push_undo(sl);
  gpointer *s = g_new(gpointer, n);
  for (int i = n - 1; i >= 0; i--) {
    s[i] = g_ptr_array_steal_index(a, was[i]);
    if (was[i] < to) to--;
    if (was[i] == cur) cur_at = i;
  }
  for (int i = 0; i < n; i++) { g_ptr_array_insert(a, to + i, s[i]); was[i] = to + i; }
  sl->sel = -1;
  sl->cur = to + cur_at;
  sl_side_pick(sl, was, n, sl->cur);
  changed(sl);
  sl_view_show_current(sl);
  g_free(s);
  g_free(was);
}

static void slides_insert(Sl *sl, GPtrArray *add, int at) {
  int n = add->len, *now = g_new(int, n);
  push_undo(sl);
  for (int i = 0; i < n; i++) { g_ptr_array_insert(sl->pres->slides, at + i, add->pdata[i]); now[i] = at + i; }
  sl->sel = -1;
  sl->cur = at;
  sl_side_pick(sl, now, n, at);
  changed(sl);
  sl_view_show_current(sl);
  g_free(now);
}

void sl_editor_slides_insert(Sl *sl, GPtrArray *slides, int at) {
  sl_editor_commit_text(sl);
  slides_insert(sl, slides, CLAMP(at, 0, (int)sl->pres->slides->len));
}

void sl_editor_slides(Sl *sl, const char *action, const int *list, int n) {
  if (n < 1) return;
  sl_editor_commit_text(sl);
  int *idx = g_memdup2(list, n * sizeof(int)), total = sl->pres->slides->len;
  if (!strcmp(action, "dup")) {
    GPtrArray *add = g_ptr_array_new();
    for (int i = 0; i < n; i++) g_ptr_array_add(add, sl_slide_duplicate(sl->pres->slides->pdata[idx[i]]));
    slides_insert(sl, add, idx[n - 1] + 1);
    g_ptr_array_unref(add);
  } else if (!strcmp(action, "skip")) {
    gboolean to = !((SlSlide *)sl->pres->slides->pdata[idx[0]])->skip;
    push_undo(sl);
    for (int i = 0; i < n; i++) {
      SlSlide *s = mut_slide(sl, idx[i]);
      s->skip = to;
      s->skip_dirty = TRUE;
    }
    changed(sl);
  } else if (!strcmp(action, "del") && total > 1) {
    int from = n == total ? 1 : 0;
    push_undo(sl);
    for (int i = n - 1; i >= from; i--) g_ptr_array_remove_index(sl->pres->slides, idx[i]);
    sl->cur = MIN(idx[from], (int)sl->pres->slides->len - 1);
    sl->sel = -1;
    sl_side_pick(sl, NULL, 0, sl->cur);
    changed(sl);
  }
  g_free(idx);
}

void sl_editor_slide_action(Sl *sl, const char *action, int index) {
  int n = sl->pres->slides->len;
  if (index < 0 || index >= n) return;
  sl_editor_commit_text(sl);
  if (!strcmp(action, "up")) { sl_editor_reorder(sl, index, index - 1); return; }
  if (!strcmp(action, "down")) { sl_editor_reorder(sl, index, index + 1); return; }
  if (!strcmp(action, "new")) {
    GPtrArray *add = g_ptr_array_new();
    g_ptr_array_add(add, sl_pptx_new_slide(sl->pres, sl->pres->slides->pdata[index]));
    slides_insert(sl, add, index + 1);
    g_ptr_array_unref(add);
    return;
  }
  sl_editor_slides(sl, action, &index, 1);
}

static void on_undo(GtkWidget *b, Sl *sl) { undo_redo(sl, FALSE); }
static void on_redo(GtkWidget *b, Sl *sl) { undo_redo(sl, TRUE); }
static void on_new_slide(GtkWidget *b, Sl *sl) { sl_editor_slide_action(sl, "new", sl->cur); }
static void on_dup_slide(GtkWidget *b, Sl *sl) { sl_editor_slide_action(sl, "dup", sl->cur); }
static void on_del_slide(GtkWidget *b, Sl *sl) { sl_editor_slide_action(sl, "del", sl->cur); }
static void on_text_box(GtkWidget *b, Sl *sl) { add_text_box(sl); }
static void on_image(GtkWidget *b, Sl *sl) { pick_image(sl); }
static void on_media(GtkWidget *b, Sl *sl) { sl_media_pick(sl); }
static void on_anim(GtkWidget *b, Sl *sl) { sl_anim_pane(sl, !sl_anim_open(sl)); }
static void on_smart(GtkWidget *b, Sl *sl) { sl_smart_gallery(sl, b); }
static void on_shape_row(GtkWidget *row, Sl *sl) {
  const char *prst = g_object_get_data(G_OBJECT(row), "sl-prst");
  if (!strcmp(prst, "icons")) sl_icon_gallery(sl, g_object_get_data(G_OBJECT(row), "sl-from"));
  else add_preset(sl, prst);
}

static void on_size(GtkWidget *st, double v, Sl *sl) {
  if (!sl->updating_bar) format_shape(sl, F_SIZE, v, NULL);
}

static void on_toggle(GtkWidget *b, Sl *sl) {
  if (sl->updating_bar) return;
  FmtProp p = b == sl->b_bold ? F_BOLD : b == sl->b_italic ? F_ITALIC : F_UNDERLINE;
  format_shape(sl, p, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)), NULL);
}

static void on_text_color(GtkWidget *b, const GdkRGBA *c, Sl *sl) {
  if (!c) return;
  SlColor col = {c->red, c->green, c->blue, c->alpha};
  format_shape(sl, F_COLOR, 0, &col);
}

static void on_fill(GtkWidget *b, const GdkRGBA *c, Sl *sl) {
  SlColor col = c ? (SlColor){c->red, c->green, c->blue, c->alpha} : (SlColor){0};
  fill_shape(sl, c ? &col : NULL);
}

static void on_align(GtkWidget *b, Sl *sl) {
  if (sl->updating_bar || !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b))) {
    if (!sl->updating_bar) update_bar(sl);
    return;
  }
  align_shape(sl, b == sl->b_left ? SL_ALIGN_LEFT : b == sl->b_center ? SL_ALIGN_CENTER : SL_ALIGN_RIGHT);
  update_bar(sl);
}

static const SlRun *current_run(Sl *sl, SlAlign *align) {
  *align = SL_ALIGN_LEFT;
  if (sl->text_view) {
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
    GtkTextIter it, b;
    if (!gtk_text_buffer_get_selection_bounds(buf, &it, &b)) {
      gtk_text_buffer_get_iter_at_mark(buf, &it, gtk_text_buffer_get_insert(buf));
      if (!gtk_text_iter_is_start(&it)) gtk_text_iter_backward_char(&it);
    }
    GtkTextTag *at = find_tag(&it, "sl-align"), *pt = find_tag(&it, "sl-para");
    if (at) *align = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(at), "sl-align")) - 1;
    else if (pt) *align = ((SlPara *)g_object_get_data(G_OBJECT(pt), "sl-para"))->align;
    else if ((pt = g_object_get_data(G_OBJECT(buf), "sl-default-para"))) *align = ((SlPara *)g_object_get_data(G_OBJECT(pt), "sl-para"))->align;
    GtkTextTag *rt = find_tag(&it, "sl-run");
    if (!rt) rt = g_object_get_data(G_OBJECT(buf), "sl-default-run");
    return rt ? g_object_get_data(G_OBJECT(rt), "sl-run") : NULL;
  }
  SlShape *sh = sel_shape(sl);
  if (sh && sh->smart && sl_sel_count(sl) == 1) {
    int q;
    const SlShape *c = sl_smart_sample(sl, &q);
    const SlPara *p = c && c->text && q < c->text->n_paras ? &c->text->paras[q] : NULL;
    if (p) *align = p->align;
    return p && p->n_runs ? &p->runs[0] : NULL;
  }
  if (sh && (sl_shape_is_group(sh) || sl_sel_count(sl) > 1)) sh = (SlShape *)sl_sel_first(sl, sl_want_text);
  if (!can_edit_text(sh)) return NULL;
  SlText **slot = text_slot(sh, MAX(sl->cell_r, 0), MAX(sl->cell_c, 0));
  const SlText *t = slot ? *slot : NULL;
  if (!t || !t->n_paras) return NULL;
  *align = t->paras[0].align;
  for (int i = 0; i < t->n_paras; i++)
    if (t->paras[i].n_runs) return &t->paras[i].runs[0];
  return NULL;
}

static void cursor_moved(GtkTextBuffer *buf, GtkTextIter *it, GtkTextMark *m, Sl *sl) {
  if (m == gtk_text_buffer_get_insert(buf)) update_bar(sl);
}

static void update_bar(Sl *sl) {
  if (!sl->bar) return;
  sl->updating_bar = TRUE;
  gtk_widget_set_sensitive(sl->b_undo, sl->undo->len > 0 || sl->text_view);
  gtk_widget_set_sensitive(sl->b_redo, sl->redo->len > 0);
  gtk_widget_set_sensitive(sl->b_del_slide, sl->pres->slides->len > 1);
  SlShape *sh = sel_shape(sl);
  SlAlign al;
  const SlRun *r = current_run(sl, &al);
  gboolean text = r != NULL;
  gtk_widget_set_sensitive(sl->fmt_box, text);
  if (r) {
    od_stepper_set_value(sl->b_size, round(r->size * sl_smart_fit(sl) * 2) / 2);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sl->b_bold), r->bold);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sl->b_italic), r->italic);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sl->b_under), r->underline);
    GdkRGBA c = {r->color.r, r->color.g, r->color.b, 1};
    od_color_button_set(sl->b_color, &c);
  } else {
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sl->b_bold), FALSE);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sl->b_italic), FALSE);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sl->b_under), FALSE);
  }
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sl->b_left), text && al == SL_ALIGN_LEFT);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sl->b_center), text && al == SL_ALIGN_CENTER);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sl->b_right), text && al == SL_ALIGN_RIGHT);
  int q;
  gboolean one = sl_sel_count(sl) == 1;
  const SlShape *node = one && sh && sh->smart ? sl_smart_sample(sl, &q) : NULL;
  if (sh && !node) sh = (SlShape *)sl_sel_first(sl, want_fill);
  gboolean fillable = sh && want_fill(sh);
  fillable |= node != NULL;
  if (node) sh = (SlShape *)node;
  gtk_widget_set_sensitive(sl->b_fill, fillable);
  if (fillable) {
    const SlFill *f = sh->is_line ? &sh->line.fill : &sh->fill;
    if (is_table(sh)) f = &sh->table->cells[MAX(sl->cell_r, 0) * sh->table->cols + MAX(sl->cell_c, 0)].fill;
    if (f->type == SL_FILL_SOLID) {
      GdkRGBA c = {f->color.r, f->color.g, f->color.b, 1};
      od_color_button_set(sl->b_fill, &c);
    } else od_color_button_set(sl->b_fill, NULL);
  }
  sl_format_sync(sl, sl->b_para, sl->b_line, sl->b_arrange);
  sl->updating_bar = FALSE;
  sl_smart_sync(sl);
  sl_anim_changed(sl);
  sl_objbar_sync(sl);
  if (sl->text_view && !g_object_get_data(G_OBJECT(sl->text_view), "sl-mark-hooked")) {
    g_object_set_data(G_OBJECT(sl->text_view), "sl-mark-hooked", GINT_TO_POINTER(1));
    g_signal_connect(gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view)), "mark-set", G_CALLBACK(cursor_moved), sl);
  }
}

void sl_editor_update(Sl *sl) {
  sl_view_redraw(sl);
  update_bar(sl);
}

static GtkWidget *bar_button(GtkWidget *box, const char *icon, GCallback cb, Sl *sl) {
  GtkWidget *b = od_button_new(icon, OD_ICON_EDIT);
  g_signal_connect(b, "clicked", cb, sl);
  gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
  return b;
}

static GtkWidget *bar_toggle(GtkWidget *box, const char *icon, GCallback cb, Sl *sl) {
  GtkWidget *b = od_toggle_new(icon, OD_ICON_EDIT);
  g_signal_connect(b, "toggled", cb, sl);
  gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
  return b;
}

GtkWidget *sl_editor_bar(Sl *sl) {
  sl->undo = g_ptr_array_new_with_free_func(snap_free);
  sl->redo = g_ptr_array_new_with_free_func(snap_free);
  g_signal_connect(sl->overlay, "get-child-position", G_CALLBACK(overlay_position), sl);
  GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 1);
  sl->bar = bar;
  sl->b_undo = bar_button(bar, "arrow-back-up", G_CALLBACK(on_undo), sl);
  sl->b_redo = bar_button(bar, "arrow-forward-up", G_CALLBACK(on_redo), sl);
  gtk_box_pack_start(GTK_BOX(bar), od_separator_new(), FALSE, FALSE, 0);
  bar_button(bar, "square-plus", G_CALLBACK(on_new_slide), sl);
  if (sl_pptx_n_layouts(sl->pres) > 1) sl_format_layout_button(sl, bar);
  bar_button(bar, "copy-plus", G_CALLBACK(on_dup_slide), sl);
  sl->b_del_slide = bar_button(bar, "trash", G_CALLBACK(on_del_slide), sl);
  gtk_box_pack_start(GTK_BOX(bar), od_separator_new(), FALSE, FALSE, 0);
  bar_button(bar, "text-plus", G_CALLBACK(on_text_box), sl);
  bar_button(bar, "photo-plus", G_CALLBACK(on_image), sl);
  bar_button(bar, "movie", G_CALLBACK(on_media), sl);
  GtkWidget *pop;
  GtkWidget *shapes = od_menu_button_new("shape", NULL, &pop);
  sl_shape_grid_insert(od_popover_box(pop), G_CALLBACK(on_shape_row), sl);
  static const struct { const char *icon, *label, *prst; } presets[] = {
    {"line", N_("Линия"), "line"}, {"arrow-narrow-right", N_("Линия со стрелкой"), "arrow"}, {"icons", N_("Значки"), "icons"},
  };
  od_popover_add_separator(pop);
  for (guint i = 0; i < G_N_ELEMENTS(presets); i++) {
    GtkWidget *row = od_menu_row_new(presets[i].icon, _(presets[i].label), NULL);
    g_object_set_data(G_OBJECT(row), "sl-prst", (gpointer)presets[i].prst);
    g_object_set_data(G_OBJECT(row), "sl-from", shapes);
    od_popover_add_row(pop, row, G_CALLBACK(on_shape_row), sl);
  }
  gtk_box_pack_start(GTK_BOX(bar), shapes, FALSE, FALSE, 0);
  bar_button(bar, "sitemap", G_CALLBACK(on_smart), sl);
  gtk_box_pack_start(GTK_BOX(bar), od_separator_new(), FALSE, FALSE, 0);

  sl->fmt_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  sl->b_size = od_stepper_new(18, 1, 400, (OdStepperCb)on_size, sl);
  gtk_widget_set_valign(sl->b_size, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_end(sl->b_size, 4);
  gtk_box_pack_start(GTK_BOX(sl->fmt_box), sl->b_size, FALSE, FALSE, 0);
  sl->b_bold = bar_toggle(sl->fmt_box, "bold", G_CALLBACK(on_toggle), sl);
  sl->b_italic = bar_toggle(sl->fmt_box, "italic", G_CALLBACK(on_toggle), sl);
  sl->b_under = bar_toggle(sl->fmt_box, "underline", G_CALLBACK(on_toggle), sl);
  GdkRGBA black = {0, 0, 0, 1};
  sl->b_color = od_color_button_new("text-color", &black, FALSE, (OdColorCb)on_text_color, sl);
  sl_color_extras(sl, sl->b_color, (OdColorCb)on_text_color, sl);
  gtk_box_pack_start(GTK_BOX(sl->fmt_box), sl->b_color, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(sl->fmt_box), od_separator_new(), FALSE, FALSE, 0);
  sl->b_left = bar_toggle(sl->fmt_box, "align-left", G_CALLBACK(on_align), sl);
  sl->b_center = bar_toggle(sl->fmt_box, "align-center", G_CALLBACK(on_align), sl);
  sl->b_right = bar_toggle(sl->fmt_box, "align-right", G_CALLBACK(on_align), sl);
  gtk_box_pack_start(GTK_BOX(bar), sl->fmt_box, FALSE, FALSE, 0);
  sl->b_para = sl_format_para_button(sl, bar);
  gtk_box_pack_start(GTK_BOX(bar), od_separator_new(), FALSE, FALSE, 0);
  GdkRGBA blue = {0, 0.48, 1, 1};
  sl->b_fill = od_color_button_new("bucket-droplet", &blue, TRUE, (OdColorCb)on_fill, sl);
  sl_color_extras(sl, sl->b_fill, (OdColorCb)on_fill, sl);
  gtk_box_pack_start(GTK_BOX(bar), sl->b_fill, FALSE, FALSE, 0);
  sl->b_line = sl_format_line_button(sl, bar);
  sl->b_arrange = sl_format_arrange_button(sl, bar);
  gtk_box_pack_start(GTK_BOX(bar), od_separator_new(), FALSE, FALSE, 0);
  sl->b_bg = sl_format_bg_button(sl, bar);
  sl_format_page_button(sl, bar);
  bar_button(bar, "keyframes", G_CALLBACK(on_anim), sl);
  gtk_widget_show_all(bar);
  update_bar(sl);
  return bar;
}

void sl_editor_set_editing(Sl *sl, gboolean on) {
  if (!on) {
    sl_editor_commit_text(sl);
    sl->sel = sl->crop = -1;
    hover_shape = -1;
    set_cursor(sl, NULL);
  }
  update_bar(sl);
}

void sl_editor_free(Sl *sl) {
  sl_smart_free(sl);
  sl_anim_free(sl);
  if (sl->cursor_idle) g_source_remove(sl->cursor_idle);
  if (sl->text_view) {
    sl->text_view = NULL;
  }
  if (sl->edit_tags) g_hash_table_unref(sl->edit_tags);
  sl_objbar_free(sl);
  sl_snap_end();
  g_clear_pointer(&sl->picked, g_array_unref);
  g_clear_pointer(&sl->sels, g_array_unref);
  g_clear_pointer(&sl->dup_ids, g_array_unref);
  g_clear_pointer(&sl->rub_keep, g_array_unref);
  g_clear_pointer(&sl->drag_orig, g_ptr_array_unref);
  if (sl->undo) g_ptr_array_unref(sl->undo);
  if (sl->redo) g_ptr_array_unref(sl->redo);
  sl->bar = NULL;
}

static void debug_set_text(Sl *sl, const char *str) {
  SlShape *sh = sel_shape(sl);
  if (!can_edit_text(sh)) return;
  start_text_edit(sl, sl->sel, -1, -1);
  if (!sl->text_view) return;
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
  GtkTextIter a, b;
  gboolean had = gtk_text_buffer_get_char_count(buf) > 0;
  gtk_text_buffer_get_bounds(buf, &a, &b);
  if (had) gtk_text_iter_forward_char(&a);
  gtk_text_buffer_delete(buf, &a, &b);
  gtk_text_buffer_get_end_iter(buf, &b);
  char *s = g_strcompress(str);
  gtk_text_buffer_insert(buf, &b, s, -1);
  g_free(s);
  if (had) {
    gtk_text_buffer_get_start_iter(buf, &a);
    b = a;
    gtk_text_iter_forward_char(&b);
    gtk_text_buffer_delete(buf, &a, &b);
  }
}

void sl_editor_debug(Sl *sl) {
  const char *script = g_getenv("OD_SLIDES_EDIT");
  if (!script || !sl->bar) return;
  char **cmds = g_strsplit(script, ";", -1);
  for (char **c = cmds; *c; c++) {
    char *cmd = g_strstrip(*c), *arg = strchr(cmd, ':');
    if (arg) *arg++ = 0;
    SlColor col;
    if (sl_smart_debug(sl, cmd, arg) || sl_anim_debug(sl, cmd, arg) || sl_format_debug(sl, cmd, arg)) continue;
    if (sl_objbar_debug(sl, cmd, arg)) continue;
    if (!strcmp(cmd, "sel")) {
      char **p = g_strsplit(arg, ",", -1);
      GArray *a = g_array_new(FALSE, FALSE, sizeof(int));
      for (int i = 0; p[i]; i++) { int v = atoi(p[i]); if (v >= 0) g_array_append_val(a, v); }
      sl_sel_set(sl, (int *)a->data, a->len, -1);
      g_array_unref(a);
      g_strfreev(p);
    }
    else if (!strcmp(cmd, "goto")) sl_view_goto(sl, atoi(arg) - 1, FALSE);
    else if (!strcmp(cmd, "move")) {
      double dx = 0, dy = 0;
      sscanf(arg, "%lf,%lf", &dx, &dy);
      nudge(sl, dx, dy);
    } else if (!strcmp(cmd, "size") && sel_shape(sl)) {
      double w = 0, h = 0;
      sscanf(arg, "%lf,%lf", &w, &h);
      push_undo(sl);
      SlShape *sh = mut(sl)->shapes[sl->sel];
      sh->w = w;
      sh->h = h;
      sh->dirty |= SL_DIRTY_XFRM;
      if (sh->smart) sl_smart_resized(sl);
      changed(sl);
    } else if (!strcmp(cmd, "text")) { debug_set_text(sl, arg); if (!g_getenv("OD_SLIDES_KEEP_EDIT")) sl_editor_commit_text(sl); }
    else if (!strcmp(cmd, "cell")) {
      int r = 0, c = 0;
      sscanf(arg, "%d,%d", &r, &c);
      select_cell(sl, r, c);
    } else if (!strcmp(cmd, "tbl")) table_action(sl, arg);
    else if (!strcmp(cmd, "tab")) edit_next_cell(sl, 1);
    else if (!strcmp(cmd, "edit")) start_text_edit(sl, sl->sel, -1, -1);
    else if (!strcmp(cmd, "bold")) format_shape(sl, F_BOLD, 1, NULL);
    else if (!strcmp(cmd, "italic")) format_shape(sl, F_ITALIC, 1, NULL);
    else if (!strcmp(cmd, "size-pt")) format_shape(sl, F_SIZE, atof(arg), NULL);
    else if (!strcmp(cmd, "color") && sl_color_parse(arg, &col)) format_shape(sl, F_COLOR, 0, &col);
    else if (!strcmp(cmd, "fill") && sl_color_parse(arg, &col)) fill_shape(sl, &col);
    else if (!strcmp(cmd, "align")) align_shape(sl, arg[0] == 'c' ? SL_ALIGN_CENTER : arg[0] == 'r' ? SL_ALIGN_RIGHT : SL_ALIGN_LEFT);
    else if (!strcmp(cmd, "bg") && sl_color_parse(arg, &col)) set_background(sl, &col);
    else if (!strcmp(cmd, "textbox")) { add_text_box(sl); debug_set_text(sl, arg); sl_editor_commit_text(sl); }
    else if (!strcmp(cmd, "rect")) add_preset(sl, "rect");
    else if (!strcmp(cmd, "ellipse")) add_preset(sl, "ellipse");
    else if (!strcmp(cmd, "line")) add_preset(sl, "line");
    else if (!strcmp(cmd, "turnall")) {
      sl_editor_push(sl);
      sl_editor_mut(sl, sl->cur);
      keep_originals(sl);
      if (sl->drag_orig->len) turn_several(sl, atof(arg));
      g_ptr_array_set_size(sl->drag_orig, 0);
      sl_editor_end(sl);
    }
    else if (!strcmp(cmd, "image")) add_image_file(sl, arg);
    else if (!strcmp(cmd, "newslide")) sl_editor_slide_action(sl, "new", sl->cur);
    else if (!strcmp(cmd, "dupslide")) sl_editor_slide_action(sl, "dup", sl->cur);
    else if (!strcmp(cmd, "skipslide")) sl_editor_slide_action(sl, "skip", sl->cur);
    else if (!strcmp(cmd, "delslide")) sl_editor_slide_action(sl, "del", sl->cur);
    else if (!strcmp(cmd, "up")) sl_editor_slide_action(sl, "up", sl->cur);
    else if (!strcmp(cmd, "down")) sl_editor_slide_action(sl, "down", sl->cur);
    else if (!strcmp(cmd, "dup")) sl_obj_duplicate(sl);
    else if (!strcmp(cmd, "copy")) copy_selected(sl);
    else if (!strcmp(cmd, "paste")) sl_clip_paste(sl);
    else if (!strcmp(cmd, "copyslides") || !strcmp(cmd, "slidesfile")) {
      if (*cmd == 'c') {
        char **l = g_strsplit(arg, ",", -1);
        int n = g_strv_length(l), *idx = g_new(int, n);
        for (int i = 0; i < n; i++) idx[i] = CLAMP(atoi(l[i]) - 1, 0, (int)sl->pres->slides->len - 1);
        sl_clip_copy_slides(sl, idx, n);
        g_free(idx);
        g_strfreev(l);
      } else {
        SlPres *q = sl_pptx_read(arg, NULL);
        GBytes *c = q ? sl_pptx_slides_make(q, arg, q->slides) : NULL;
        GPtrArray *a = c ? sl_pptx_slides_paste(sl->pres, c) : NULL;
        if (a) { g_ptr_array_set_free_func(a, NULL); sl_editor_slides_insert(sl, a, sl->cur + 1); g_ptr_array_unref(a); }
        else g_printerr("slidesfile: nothing (%d, %d)\n", q != NULL, c != NULL);
        if (c) g_bytes_unref(c);
        if (q) sl_pres_free(q);
      }
    }
    else if (!strcmp(cmd, "del")) sl_obj_delete(sl);
    else if (!strcmp(cmd, "front")) sl_obj_order(sl, "front");
    else if (!strcmp(cmd, "undo")) undo_redo(sl, FALSE);
    else if (!strcmp(cmd, "redo")) undo_redo(sl, TRUE);
    else if (!strcmp(cmd, "save")) {
      GError *err = NULL;
      gboolean ok = sl->doc->ops->save(sl->doc, arg, &err);
      g_printerr("save %s: %s\n", arg, ok ? "ok" : err ? err->message : "failed");
      g_clear_error(&err);
    }
  }
  g_strfreev(cmds);
}

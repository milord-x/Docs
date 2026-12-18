#include "slides.h"
#include "pptx.h"
#include "theme.h"
#include "ui.h"
#include "i18n.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define DEG (G_PI / 180)

static GArray *sels(Sl *sl) {
  if (!sl->sels) sl->sels = g_array_new(FALSE, FALSE, sizeof(int));
  GArray *a = sl->sels;
  SlSlide *s = sl_cur_slide(sl);
  int n = s ? s->n_shapes : 0;
  gboolean has = FALSE;
  for (guint i = 0; i < a->len; i++) {
    int k = g_array_index(a, int, i);
    if (k < 0 || k >= n) { g_array_remove_index(a, i--); continue; }
    has |= k == sl->sel;
  }
  if (sl->sel < 0 || sl->sel >= n) g_array_set_size(a, 0);
  else if (!has) { g_array_set_size(a, 0); g_array_append_val(a, sl->sel); }
  return a;
}

const int *sl_sel_list(Sl *sl, int *n) {
  GArray *a = sels(sl);
  *n = a->len;
  return (const int *)a->data;
}

int sl_sel_count(Sl *sl) { return sels(sl)->len; }

gboolean sl_sel_has(Sl *sl, int idx) {
  GArray *a = sels(sl);
  for (guint i = 0; i < a->len; i++) if (g_array_index(a, int, i) == idx) return TRUE;
  return FALSE;
}

static int by_value(gconstpointer a, gconstpointer b) { return *(const int *)a - *(const int *)b; }

static void put_sel(Sl *sl, const int *idx, int n, int primary) {
  int *copy = g_memdup2(idx, sizeof(int) * n);
  if (!sl->sels) sl->sels = g_array_new(FALSE, FALSE, sizeof(int));
  g_array_set_size(sl->sels, 0);
  if (n) g_array_append_vals(sl->sels, copy, n);
  g_array_sort(sl->sels, by_value);
  sl->sel = !n ? -1 : primary >= 0 ? primary : g_array_index(sl->sels, int, n - 1);
  g_free(copy);
}

void sl_sel_set(Sl *sl, const int *idx, int n, int primary) {
  int was = sl->sel;
  put_sel(sl, idx, n, primary);
  if (n != 1 || sl->sel != was) { sl->cell_r = sl->cell_c = -1; sl_smart_unselect(sl); }
  sl_editor_update(sl);
  sl_update_status(sl);
}

void sl_sel_toggle(Sl *sl, int idx) {
  GArray *a = g_array_copy(sels(sl));
  gboolean had = FALSE;
  for (guint i = 0; i < a->len; i++) if (g_array_index(a, int, i) == idx) { g_array_remove_index(a, i); had = TRUE; break; }
  if (!had) g_array_append_val(a, idx);
  sl_sel_set(sl, (int *)a->data, a->len, had ? (sl->sel == idx ? -1 : sl->sel) : idx);
  g_array_unref(a);
}

gboolean sl_shape_pickable(const SlShape *sh) { return !sh->hidden && sh->kind != SL_SHAPE_OTHER; }

void sl_sel_all(Sl *sl) {
  sl_editor_commit_text(sl);
  SlSlide *s = sl_cur_slide(sl);
  GArray *a = g_array_new(FALSE, FALSE, sizeof(int));
  for (int i = 0; s && i < s->n_shapes; i++) if (sl_shape_pickable(s->shapes[i]) && !s->shapes[i]->pinned) g_array_append_val(a, i);
  sl_sel_set(sl, (int *)a->data, a->len, -1);
  g_array_unref(a);
}

SlRect sl_shape_bounds(const SlShape *sh) {
  double a = sh->rot * DEG, c = fabs(cos(a)), s = fabs(sin(a)), w = sh->w * c + sh->h * s, h = sh->w * s + sh->h * c;
  return (SlRect){sh->x + (sh->w - w) / 2, sh->y + (sh->h - h) / 2, w, h, 0};
}

static void join(SlRect *r, const SlRect *b, gboolean first) {
  if (first) { *r = *b; return; }
  double x1 = MAX(r->x + r->w, b->x + b->w), y1 = MAX(r->y + r->h, b->y + b->h);
  r->x = MIN(r->x, b->x);
  r->y = MIN(r->y, b->y);
  r->w = x1 - r->x;
  r->h = y1 - r->y;
}

gboolean sl_sel_box(Sl *sl, SlRect *out) {
  int n;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; i < n; i++) {
    SlRect b = sl_shape_bounds(s->shapes[idx[i]]);
    join(out, &b, i == 0);
  }
  return n > 0;
}

static GPtrArray *chosen(Sl *sl, gboolean all) {
  sl_editor_commit_text(sl);
  GPtrArray *out = g_ptr_array_new();
  int n;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = sl_cur_slide(sl);
  gboolean any = FALSE;
  for (int i = 0; i < n; i++) any |= all || !s->shapes[idx[i]]->pinned;
  if (!any) return out;
  s = sl_editor_begin(sl, FALSE);
  for (int i = 0; i < n; i++) if (all || !s->shapes[idx[i]]->pinned) g_ptr_array_add(out, s->shapes[idx[i]]);
  return out;
}

GPtrArray *sl_sel_edit(Sl *sl) { return chosen(sl, FALSE); }

static void select_shapes(Sl *sl, GPtrArray *a, const SlShape *primary) {
  SlSlide *s = sl_cur_slide(sl);
  GArray *idx = g_array_new(FALSE, FALSE, sizeof(int));
  int main = -1;
  for (int i = 0; i < s->n_shapes; i++) {
    if (!g_ptr_array_find(a, s->shapes[i], NULL)) continue;
    g_array_append_val(idx, i);
    if (s->shapes[i] == primary) main = i;
  }
  put_sel(sl, (int *)idx->data, idx->len, main);
  g_array_unref(idx);
}

static gboolean made_group(const SlShape *g) {
  return g->kind == SL_SHAPE_GROUP && !g->locked && g->ordinal < 0 && !g->clone_part && !g->xml && !g->src_path;
}

int sl_slide_group(SlSlide *s, const int *idx, int n, const char *name) {
  SlShape *g = sl_shape_new(SL_SHAPE_GROUP);
  g->name = g_strdup(name);
  g->id = s->next_id++;
  SlRect box = {0};
  for (int i = 0; i < n; i++) {
    SlShape *c = s->shapes[idx[i]];
    SlRect b = sl_shape_bounds(c);
    join(&box, &b, i == 0);
    sl_shape_flatten(c);
    if (c->ordinal >= 0) {
      g_free(c->src_path);
      c->src_path = g_strdup_printf("%d", c->ordinal);
      c->ordinal = -1;
    }
    sl_shape_add_child(g, c);
    s->shapes[idx[i]] = NULL;
  }
  g->x = g->ch_x = box.x;
  g->y = g->ch_y = box.y;
  g->w = g->ch_w = MAX(box.w, .01);
  g->h = g->ch_h = MAX(box.h, .01);
  g->dirty = SL_DIRTY_XFRM;
  int top = idx[n - 1], k = 0, at = 0;
  s->shapes[top] = g;
  for (int i = 0; i < s->n_shapes; i++) if (s->shapes[i]) {
    if (s->shapes[i] == g) at = k;
    s->shapes[k++] = s->shapes[i];
  }
  s->n_shapes = k;
  return at;
}

void sl_member_place(const SlShape *g, SlShape *c) {
  double sx = g->ch_w > 0 ? g->w / g->ch_w : 1, sy = g->ch_h > 0 ? g->h / g->ch_h : 1;
  double w = c->w * sx, h = c->h * sy, cx = (c->x - g->ch_x) * sx + w / 2, cy = (c->y - g->ch_y) * sy + h / 2;
  if (g->flip_h) { cx = g->w - cx; c->flip_h = !c->flip_h; c->rot = -c->rot; }
  if (g->flip_v) { cy = g->h - cy; c->flip_v = !c->flip_v; c->rot = -c->rot; }
  double a = g->rot * DEG, dx = cx - g->w / 2, dy = cy - g->h / 2;
  cx = g->x + g->w / 2 + dx * cos(a) - dy * sin(a);
  cy = g->y + g->h / 2 + dx * sin(a) + dy * cos(a);
  c->rot = fmod(c->rot + g->rot + 720, 360);
  if (c->is_line && fabs(c->rot - 180) < .01) { c->rot = 0; c->flip_h = !c->flip_h; c->flip_v = !c->flip_v; }
  c->w = w;
  c->h = h;
  c->x = cx - w / 2;
  c->y = cy - h / 2;
}

void sl_member_unplace(const SlShape *g, SlRect *r, const SlShape *c) {
  double sx = g->ch_w > 0 ? g->w / g->ch_w : 1, sy = g->ch_h > 0 ? g->h / g->ch_h : 1;
  double a = -g->rot * DEG, dx = c->x + c->w / 2 - g->x - g->w / 2, dy = c->y + c->h / 2 - g->y - g->h / 2;
  double cx = g->w / 2 + dx * cos(a) - dy * sin(a), cy = g->h / 2 + dx * sin(a) + dy * cos(a);
  if (g->flip_h) cx = g->w - cx;
  if (g->flip_v) cy = g->h - cy;
  if (sx <= 0 || sy <= 0) return;
  r->w = c->w / sx;
  r->h = c->h / sy;
  r->x = g->ch_x + (cx - c->w / 2) / sx;
  r->y = g->ch_y + (cy - c->h / 2) / sy;
}

void sl_group_refit(SlShape *g) {
  double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
  for (int i = 0; i < g->n_children; i++) {
    SlRect b = sl_shape_bounds(g->children[i]);
    x0 = MIN(x0, b.x);
    y0 = MIN(y0, b.y);
    x1 = MAX(x1, b.x + b.w);
    y1 = MAX(y1, b.y + b.h);
  }
  if (x1 - x0 < .01 || y1 - y0 < .01 || g->ch_w <= 0 || g->ch_h <= 0) return;
  double sx = g->w / g->ch_w, sy = g->h / g->ch_h;
  SlShape box = {.x = x0, .y = y0, .w = x1 - x0, .h = y1 - y0};
  sl_member_place(g, &box);
  g->x = box.x;
  g->y = box.y;
  g->w = (x1 - x0) * sx;
  g->h = (y1 - y0) * sy;
  g->ch_x = x0;
  g->ch_y = y0;
  g->ch_w = x1 - x0;
  g->ch_h = y1 - y0;
  g->dirty |= SL_DIRTY_XFRM;
}

static void leave(const SlShape *g, SlShape *c) {
  sl_member_place(g, c);
  c->dirty |= SL_DIRTY_XFRM;
  if (made_group(g)) {
    if (c->src_path && !c->clone_part && !strchr(c->src_path, '/')) { c->ordinal = atoi(c->src_path); g_clear_pointer(&c->src_path, g_free); }
    return;
  }
  if (g->xml) c->xml = sl_pptx_child_xml(g->xml, c->ordinal);
  else {
    if (g->src_path) c->src_path = g_strdup_printf("%s/%d", g->src_path, c->ordinal);
    else c->src_path = g_strdup_printf("%d/%d", g->clone_part ? g->clone_ordinal : g->ordinal, c->ordinal);
    c->clone_part = g_strdup(g->clone_part);
  }
  c->ordinal = -1;
}

int sl_slide_ungroup(SlSlide *s, int i) {
  SlShape *g = s->shapes[i];
  int n = g->n_children;
  s->shapes = g_renew(SlShape *, s->shapes, s->n_shapes + n);
  memmove(&s->shapes[i + n], &s->shapes[i + 1], sizeof(SlShape *) * (s->n_shapes - i - 1));
  for (int k = 0; k < n; k++) {
    leave(g, g->children[k]);
    s->shapes[i + k] = g->children[k];
  }
  s->n_shapes += n - 1;
  g->n_children = 0;
  sl_shape_free(g);
  return n;
}

gboolean sl_shape_is_group(const SlShape *sh) { return sh && sh->kind == SL_SHAPE_GROUP && !sh->locked && !sh->smart && sh->n_children > 0; }

static int groupable(Sl *sl) {
  int n;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; i < n; i++) {
    const SlShape *sh = s->shapes[idx[i]];
    if (sh->kind == SL_SHAPE_TABLE || sh->kind == SL_SHAPE_OTHER || sh->smart) return n > 1 ? -1 : 0;
  }
  return n > 1;
}

gboolean sl_obj_can_group(Sl *sl) { return groupable(sl) == 1; }

gboolean sl_obj_can_ungroup(Sl *sl) {
  int n;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; i < n; i++) if (sl_shape_is_group(s->shapes[idx[i]]) && !s->shapes[idx[i]]->pinned) return TRUE;
  return FALSE;
}

void sl_obj_group(Sl *sl) {
  sl_editor_commit_text(sl);
  int ok = groupable(sl), n;
  if (ok < 0) od_toast(sl->root, _("Таблицы и схемы нельзя сгруппировать"));
  if (ok <= 0) return;
  SlSlide *s = sl_editor_begin(sl, FALSE);
  const int *idx = sl_sel_list(sl, &n);
  int at = sl_slide_group(s, idx, n, _("Группа"));
  put_sel(sl, &at, 1, at);
  sl_editor_end(sl);
}

void sl_obj_ungroup(Sl *sl) {
  sl_editor_commit_text(sl);
  if (!sl_obj_can_ungroup(sl)) return;
  SlSlide *s = sl_editor_begin(sl, FALSE);
  int n;
  const int *idx = sl_sel_list(sl, &n);
  GPtrArray *now = g_ptr_array_new();
  for (int i = n - 1; i >= 0; i--) {
    int k = idx[i], c = 1;
    if (sl_shape_is_group(s->shapes[k]) && !s->shapes[k]->pinned) c = sl_slide_ungroup(s, k);
    for (int q = 0; q < c; q++) g_ptr_array_add(now, s->shapes[k + q]);
  }
  select_shapes(sl, now, NULL);
  g_ptr_array_unref(now);
  sl_editor_end(sl);
}

void sl_obj_delete(Sl *sl) {
  GPtrArray *a = chosen(sl, FALSE);
  if (a->len) {
    SlSlide *s = sl_cur_slide(sl);
    int k = 0;
    for (int i = 0; i < s->n_shapes; i++) {
      if (g_ptr_array_find(a, s->shapes[i], NULL)) sl_shape_free(s->shapes[i]);
      else s->shapes[k++] = s->shapes[i];
    }
    s->n_shapes = k;
    put_sel(sl, NULL, 0, -1);
    sl_editor_end(sl);
  } else if (sl->sel >= 0) od_toast(sl->root, _("Объект заблокирован"));
  g_ptr_array_unref(a);
}

static void fresh_ids(SlSlide *s, SlShape *sh) {
  sh->id = s->next_id++;
  if (!sh->locked) for (int i = 0; i < sh->n_children; i++) fresh_ids(s, sh->children[i]);
}

static void remember_step(Sl *sl, double x, double y, GPtrArray *made) {
  if (!sl->dup_ids) sl->dup_ids = g_array_new(FALSE, FALSE, sizeof(int));
  g_array_set_size(sl->dup_ids, 0);
  for (guint i = 0; i < made->len; i++) g_array_append_val(sl->dup_ids, ((SlShape *)made->pdata[i])->id);
  sl->dup_x = x;
  sl->dup_y = y;
}

void sl_obj_clone(Sl *sl, double dx, double dy) {
  SlSlide *s = sl_editor_mut(sl, sl->cur);
  int n;
  const int *idx = sl_sel_list(sl, &n);
  if (!n) return;
  SlRect box;
  sl_sel_box(sl, &box);
  GPtrArray *made = g_ptr_array_new();
  SlShape *primary = NULL;
  int *from = g_new(int, n);
  for (int i = 0; i < n; i++) {
    SlShape *c = sl_shape_duplicate(s->shapes[idx[i]], s);
    from[i] = s->shapes[idx[i]]->id;
    c->x += dx;
    c->y += dy;
    if (c->pinned) { c->pinned = FALSE; c->dirty |= SL_DIRTY_LOCK; }
    fresh_ids(s, c);
    if (idx[i] == sl->sel) primary = c;
    g_ptr_array_add(made, c);
  }
  for (guint i = 0; i < made->len; i++) sl_slide_add(s, made->pdata[i]);
  remember_step(sl, box.x, box.y, made);
  select_shapes(sl, made, primary);
  for (int i = 0; i < n; i++) sl_anim_duplicated(sl, from[i], ((SlShape *)made->pdata[i])->id);
  g_free(from);
  g_ptr_array_unref(made);
}

void sl_obj_duplicate(Sl *sl) {
  sl_editor_commit_text(sl);
  SlRect box;
  if (!sl_sel_box(sl, &box)) return;
  SlSlide *s = sl_cur_slide(sl);
  double dx = 12, dy = 12;
  int n;
  const int *idx = sl_sel_list(sl, &n);
  gboolean again = sl->dup_ids && (int)sl->dup_ids->len == n;
  for (int i = 0; again && i < n; i++) again = s->shapes[idx[i]]->id == g_array_index(sl->dup_ids, int, i);
  if (again) { dx = box.x - sl->dup_x; dy = box.y - sl->dup_y; }
  if (fabs(dx) < .5 && fabs(dy) < .5) dx = dy = 12;
  if (box.x + dx > sl->pres->width - 4 || box.y + dy > sl->pres->height - 4 || box.x + box.w + dx < 4 || box.y + box.h + dy < 4) dx = dy = 12;
  sl_editor_push(sl);
  sl_obj_clone(sl, dx, dy);
  sl_editor_end(sl);
}

void sl_obj_order(Sl *sl, const char *order) {
  sl_editor_commit_text(sl);
  SlSlide *s = sl_cur_slide(sl);
  int n;
  const int *idx = sl_sel_list(sl, &n);
  if (!n || n == s->n_shapes) return;
  gboolean up = !strcmp(order, "front") || !strcmp(order, "forward"), step = !strcmp(order, "forward") || !strcmp(order, "backward");
  if (up ? idx[0] == s->n_shapes - n : idx[n - 1] == n - 1) return;
  s = sl_editor_begin(sl, FALSE);
  SlShape *primary = s->shapes[sl->sel];
  GPtrArray *a = g_ptr_array_new(), *out = g_ptr_array_new();
  for (int i = 0; i < n; i++) g_ptr_array_add(a, s->shapes[idx[i]]);
  if (step) {
    gboolean *on = g_new0(gboolean, s->n_shapes);
    for (int i = 0; i < n; i++) on[idx[i]] = TRUE;
    for (int q = 1; q < s->n_shapes; q++) {
      int i = up ? s->n_shapes - 1 - q : q, j = up ? i + 1 : i - 1;
      if (!on[i] || on[j]) continue;
      SlShape *t = s->shapes[i];
      s->shapes[i] = s->shapes[j];
      s->shapes[j] = t;
      on[i] = FALSE;
      on[j] = TRUE;
    }
    g_free(on);
  } else {
    for (int pass = 0; pass < 2; pass++)
      for (int i = 0; i < s->n_shapes; i++) if (g_ptr_array_find(a, s->shapes[i], NULL) == (pass == (up ? 1 : 0))) g_ptr_array_add(out, s->shapes[i]);
    memcpy(s->shapes, out->pdata, sizeof(SlShape *) * s->n_shapes);
  }
  select_shapes(sl, a, primary);
  g_ptr_array_unref(a);
  g_ptr_array_unref(out);
  sl_editor_end(sl);
}

void sl_obj_lock(Sl *sl) {
  int n;
  const int *idx = sl_sel_list(sl, &n);
  SlSlide *s = sl_cur_slide(sl);
  gboolean all = n > 0;
  for (int i = 0; i < n; i++) all &= s->shapes[idx[i]]->pinned;
  GPtrArray *a = chosen(sl, TRUE);
  for (guint i = 0; i < a->len; i++) {
    SlShape *sh = a->pdata[i];
    if (sh->pinned != !all) sh->dirty |= SL_DIRTY_LOCK;
    sh->pinned = !all;
  }
  if (a->len) sl_editor_end(sl);
  g_ptr_array_unref(a);
}

void sl_obj_align(Sl *sl, const char *where) {
  SlRect box;
  if (!sl_sel_box(sl, &box)) return;
  if (sl_sel_count(sl) == 1) box = (SlRect){0, 0, sl->pres->width, sl->pres->height, 0};
  GPtrArray *a = chosen(sl, FALSE);
  for (guint i = 0; i < a->len; i++) {
    SlShape *sh = a->pdata[i];
    SlRect b = sl_shape_bounds(sh);
    double dx = 0, dy = 0;
    if (!strcmp(where, "left")) dx = box.x - b.x;
    else if (!strcmp(where, "center")) dx = box.x + box.w / 2 - b.x - b.w / 2;
    else if (!strcmp(where, "right")) dx = box.x + box.w - b.x - b.w;
    else if (!strcmp(where, "top")) dy = box.y - b.y;
    else if (!strcmp(where, "middle")) dy = box.y + box.h / 2 - b.y - b.h / 2;
    else if (!strcmp(where, "bottom")) dy = box.y + box.h - b.y - b.h;
    sh->x += dx;
    sh->y += dy;
    sh->dirty |= SL_DIRTY_XFRM;
  }
  if (a->len) sl_editor_end(sl);
  g_ptr_array_unref(a);
}

static int by_left(gconstpointer a, gconstpointer b) {
  SlRect p = sl_shape_bounds(*(SlShape *const *)a), q = sl_shape_bounds(*(SlShape *const *)b);
  double d = p.x + p.w / 2 - q.x - q.w / 2;
  return d < 0 ? -1 : d > 0;
}

static int by_top(gconstpointer a, gconstpointer b) {
  SlRect p = sl_shape_bounds(*(SlShape *const *)a), q = sl_shape_bounds(*(SlShape *const *)b);
  double d = p.y + p.h / 2 - q.y - q.h / 2;
  return d < 0 ? -1 : d > 0;
}

void sl_obj_distribute(Sl *sl, gboolean vert) {
  if (sl_sel_count(sl) < 3) return;
  GPtrArray *a = chosen(sl, TRUE);
  g_ptr_array_sort(a, vert ? by_top : by_left);
  double used = 0, from = 0, to = 0;
  for (guint i = 0; i < a->len; i++) {
    SlRect b = sl_shape_bounds(a->pdata[i]);
    used += vert ? b.h : b.w;
    if (i == 0) from = vert ? b.y : b.x;
    if (i == a->len - 1) to = vert ? b.y + b.h : b.x + b.w;
  }
  double gap = (to - from - used) / (a->len - 1), at = from;
  for (guint i = 0; i < a->len; i++) {
    SlShape *sh = a->pdata[i];
    SlRect b = sl_shape_bounds(sh);
    if (i && i < a->len - 1 && !sh->pinned) {
      if (vert) sh->y += at - b.y; else sh->x += at - b.x;
      sh->dirty |= SL_DIRTY_XFRM;
    }
    at += (vert ? b.h : b.w) + gap;
  }
  sl_editor_end(sl);
  g_ptr_array_unref(a);
}

static SlShape *style;

static const SlRun *first_run(const SlText *t) {
  for (int i = 0; t && i < t->n_paras; i++) if (t->paras[i].n_runs) return &t->paras[i].runs[0];
  return NULL;
}

static const SlText *any_text(const SlShape *sh) { return sh->text ? sh->text : sh->table && sh->table->cells ? sh->table->cells[0].text : NULL; }

gboolean sl_style_has(void) { return style != NULL; }

void sl_style_copy(Sl *sl) {
  const SlShape *sh = sl_editor_selected(sl);
  if (!sh) return;
  while (sl_shape_is_group(sh)) sh = sh->children[0];
  sl_shape_free(style);
  style = sl_shape_copy(sh);
  if (!style->text && any_text(sh)) style->text = sl_text_copy(any_text(sh));
  od_toast(sl->root, _("Стиль скопирован"));
}

static void style_text(SlText *t) {
  const SlRun *f = first_run(style->text);
  if (!f || !t) return;
  for (int i = 0; i < t->n_paras; i++) {
    SlPara *p = &t->paras[i];
    p->align = style->text->paras[0].align;
    p->align_dirty = TRUE;
    p->end_size = f->size;
    for (int k = 0; k < p->n_runs; k++) {
      SlRun *r = &p->runs[k];
      r->size = f->size;
      r->bold = f->bold;
      r->italic = f->italic;
      r->underline = f->underline;
      r->strike = f->strike;
      r->color = f->color;
      g_free(r->font);
      r->font = g_strdup(f->font);
      r->dirty |= SL_RUN_SIZE | SL_RUN_BOLD | SL_RUN_ITALIC | SL_RUN_UNDERLINE | SL_RUN_STRIKE | SL_RUN_COLOR | SL_RUN_FONT;
    }
  }
}

static void style_put(Sl *sl, SlShape *sh) {
  if (sh->locked || sh->smart) return;
  if (sh->kind == SL_SHAPE_GROUP) { for (int i = 0; i < sh->n_children; i++) style_put(sl, sh->children[i]); return; }
  gboolean boxes = sh->kind == SL_SHAPE_SP && style->kind == SL_SHAPE_SP && !sh->is_line && !style->is_line;
  if (boxes) {
    sl_fill_clear(&sh->fill);
    sl_fill_copy(&sh->fill, &style->fill);
    sh->bg_fill = FALSE;
    sh->dirty |= SL_DIRTY_FILL;
    if (sh->prst && style->prst && !strcmp(sh->prst, "roundRect") && !strcmp(style->prst, "roundRect")) { sh->adj[0] = style->adj[0]; sh->dirty |= SL_DIRTY_GEOM; }
  }
  if ((sh->kind == SL_SHAPE_SP || sh->kind == SL_SHAPE_PIC) && (style->kind == SL_SHAPE_SP || style->kind == SL_SHAPE_PIC) && sh->is_line == style->is_line) {
    SlLine *l = &sh->line;
    sl_fill_clear(&l->fill);
    *l = style->line;
    sl_fill_copy(&l->fill, &style->line.fill);
    sh->shadow = style->shadow;
    sh->dirty |= SL_DIRTY_LINE | SL_DIRTY_SHADOW;
  }
  if (sh->kind == SL_SHAPE_PIC && style->kind == SL_SHAPE_PIC) { sh->image_alpha = style->image_alpha; sh->dirty |= SL_DIRTY_PICTURE; }
  if (sh->text) style_text(sh->text);
  for (int i = 0; sh->table && i < sh->table->rows * sh->table->cols; i++) { style_text(sh->table->cells[i].text); sh->table->cells[i].dirty |= SL_DIRTY_TEXT; }
  if (sh->text || sh->table) sl_editor_text_changed(sl, sh);
}

void sl_style_paste(Sl *sl) {
  if (!style) return;
  GPtrArray *a = chosen(sl, TRUE);
  for (guint i = 0; i < a->len; i++) style_put(sl, a->pdata[i]);
  if (a->len) sl_editor_end(sl);
  g_ptr_array_unref(a);
}

typedef struct { gboolean vert; double at, a, b; } Guide;
typedef struct { gboolean horz; double from, to, at; } Gap;

static struct {
  GArray *rects;
  GArray *lines;
  GArray *gaps;
} snap;

void sl_snap_begin(Sl *sl) {
  sl_snap_end();
  snap.rects = g_array_new(FALSE, FALSE, sizeof(SlRect));
  snap.lines = g_array_new(FALSE, FALSE, sizeof(Guide));
  snap.gaps = g_array_new(FALSE, FALSE, sizeof(Gap));
  SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; s && i < s->n_shapes && snap.rects->len < 400; i++) {
    if (!sl_shape_pickable(s->shapes[i]) || sl_sel_has(sl, i)) continue;
    SlRect b = sl_shape_bounds(s->shapes[i]);
    g_array_append_val(snap.rects, b);
  }
  SlRect page = {0, 0, sl->pres->width, sl->pres->height, 0};
  g_array_append_val(snap.rects, page);
}

void sl_snap_clear(void) {
  if (!snap.rects) return;
  g_array_set_size(snap.lines, 0);
  g_array_set_size(snap.gaps, 0);
}

void sl_snap_end(void) {
  g_clear_pointer(&snap.rects, g_array_unref);
  g_clear_pointer(&snap.lines, g_array_unref);
  g_clear_pointer(&snap.gaps, g_array_unref);
}

static double lo(const SlRect *r, gboolean x) { return x ? r->x : r->y; }
static double len(const SlRect *r, gboolean x) { return x ? r->w : r->h; }
static double hi(const SlRect *r, gboolean x) { return lo(r, x) + len(r, x); }

static double near_line(double at, gboolean x, double tol) {
  double best = 1e9;
  for (guint i = 0; i < snap.rects->len; i++) {
    const SlRect *r = &g_array_index(snap.rects, SlRect, i);
    for (int k = 0; k < 3; k++) {
      double d = lo(r, x) + len(r, x) * k / 2 - at;
      if (fabs(d) <= tol && fabs(d) < fabs(best)) best = d;
    }
  }
  return best;
}

static void mark_lines(const SlRect *b, gboolean x) {
  for (int e = 0; e < 3; e++) {
    double at = lo(b, x) + len(b, x) * e / 2, from = lo(b, !x), to = hi(b, !x);
    gboolean any = FALSE;
    for (guint i = 0; i < snap.rects->len; i++) {
      const SlRect *r = &g_array_index(snap.rects, SlRect, i);
      for (int k = 0; k < 3; k++) if (fabs(lo(r, x) + len(r, x) * k / 2 - at) < .05) {
        from = MIN(from, lo(r, !x));
        to = MAX(to, hi(r, !x));
        any = TRUE;
      }
    }
    Guide g = {x, at, from, to};
    if (any) g_array_append_val(snap.lines, g);
  }
}

static GArray *row_of(const SlRect *b, gboolean x) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(SlRect));
  for (guint i = 0; i + 1 < snap.rects->len; i++) {
    SlRect r = g_array_index(snap.rects, SlRect, i);
    if (hi(&r, !x) <= lo(b, !x) || lo(&r, !x) >= hi(b, !x)) continue;
    if (lo(&r, x) < hi(b, x) - 2 && hi(&r, x) > lo(b, x) + 2) continue;
    guint k = 0;
    while (k < a->len && lo(&g_array_index(a, SlRect, k), x) < lo(&r, x)) k++;
    g_array_insert_val(a, k, r);
  }
  return a;
}

static double near_gap(const SlRect *b, gboolean x, double tol, gboolean mark) {
  GArray *a = row_of(b, x);
  int l = -1, r = -1;
  for (guint i = 0; i < a->len; i++) {
    const SlRect *q = &g_array_index(a, SlRect, i);
    if (hi(q, x) <= lo(b, x) + 2) l = i;
    else if (r < 0 && lo(q, x) >= hi(b, x) - 2) r = i;
  }
#define R(i) (&g_array_index(a, SlRect, i))
  double want[3] = {NAN, NAN, NAN}, best = 1e9;
  int pick = -1;
  if (l >= 0 && r >= 0) want[0] = (hi(R(l), x) + lo(R(r), x) - len(b, x)) / 2;
  if (l > 0 && lo(R(l), x) - hi(R(l - 1), x) > 1) want[1] = hi(R(l), x) + lo(R(l), x) - hi(R(l - 1), x);
  if (r >= 0 && r + 1 < (int)a->len && lo(R(r + 1), x) - hi(R(r), x) > 1) want[2] = lo(R(r), x) - (lo(R(r + 1), x) - hi(R(r), x)) - len(b, x);
  for (int i = 0; i < 3; i++) {
    double d = want[i] - lo(b, x);
    if (!isnan(d) && fabs(d) <= tol && fabs(d) < fabs(best)) { best = d; pick = i; }
  }
  if (mark && pick >= 0) {
    double at = (MAX(lo(b, !x), lo(R(pick == 2 ? r : l), !x)) + MIN(hi(b, !x), hi(R(pick == 2 ? r : l), !x))) / 2;
    Gap g = {x, 0, 0, at};
    if (pick != 2) { g.from = hi(R(l), x); g.to = lo(b, x); g_array_append_val(snap.gaps, g); }
    if (pick != 1) { g.from = hi(b, x); g.to = lo(R(r), x); g_array_append_val(snap.gaps, g); }
    if (pick == 1) { g.from = hi(R(l - 1), x); g.to = lo(R(l), x); g_array_append_val(snap.gaps, g); }
    if (pick == 2) { g.from = hi(R(r), x); g.to = lo(R(r + 1), x); g_array_append_val(snap.gaps, g); }
  }
#undef R
  g_array_unref(a);
  return best;
}

void sl_snap_box(SlRect *b, double tol, gboolean x, gboolean y) {
  sl_snap_clear();
  if (!snap.rects) return;
  for (int k = 0; k < 2; k++) {
    gboolean ax = k == 0;
    if (ax ? !x : !y) continue;
    double best = 1e9;
    for (int e = 0; e < 3; e++) {
      double d = near_line(lo(b, ax) + len(b, ax) * e / 2, ax, tol);
      if (fabs(d) < fabs(best)) best = d;
    }
    double g = near_gap(b, ax, tol, FALSE);
    if (fabs(g) < fabs(best) - .01) best = g;
    if (best < 1e8) { if (ax) b->x += best; else b->y += best; }
  }
  if (x) { mark_lines(b, TRUE); near_gap(b, TRUE, .05, TRUE); }
  if (y) { mark_lines(b, FALSE); near_gap(b, FALSE, .05, TRUE); }
}

double sl_snap_edge(double at, gboolean x, double tol) {
  double d = snap.rects ? near_line(at, x, tol) : 1e9;
  return d < 1e8 ? d : 0;
}

void sl_snap_mark(const SlRect *b, gboolean x, gboolean y) {
  sl_snap_clear();
  if (!snap.rects) return;
  if (x) mark_lines(b, TRUE);
  if (y) mark_lines(b, FALSE);
}

void sl_snap_draw(cairo_t *cr, double ox, double oy, double sc) {
  if (!snap.rects) return;
  cairo_set_source_rgba(cr, 1, .18, .55, .95);
  cairo_set_line_width(cr, 1);
  for (guint i = 0; i < snap.lines->len; i++) {
    const Guide *g = &g_array_index(snap.lines, Guide, i);
    double p = round((g->vert ? ox : oy) + g->at * sc) + .5, a = (g->vert ? oy : ox) + g->a * sc, b = (g->vert ? oy : ox) + g->b * sc;
    cairo_move_to(cr, g->vert ? p : a, g->vert ? a : p);
    cairo_line_to(cr, g->vert ? p : b, g->vert ? b : p);
  }
  for (guint i = 0; i < snap.gaps->len; i++) {
    const Gap *g = &g_array_index(snap.gaps, Gap, i);
    double a = round((g->horz ? ox : oy) + g->from * sc) + .5, b = round((g->horz ? ox : oy) + g->to * sc) - .5, p = round((g->horz ? oy : ox) + g->at * sc) + .5;
    if (b - a < 3) continue;
    if (g->horz) {
      cairo_move_to(cr, a, p); cairo_line_to(cr, b, p);
      cairo_move_to(cr, a, p - 4); cairo_line_to(cr, a, p + 4);
      cairo_move_to(cr, b, p - 4); cairo_line_to(cr, b, p + 4);
    } else {
      cairo_move_to(cr, p, a); cairo_line_to(cr, p, b);
      cairo_move_to(cr, p - 4, a); cairo_line_to(cr, p + 4, a);
      cairo_move_to(cr, p - 4, b); cairo_line_to(cr, p + 4, b);
    }
  }
  cairo_stroke(cr);
}

#include "../theme.h"
#include "slides.h"
#include "smart.h"
#include "pptx.h"
#include "geom.h"
#include "ui.h"
#include "i18n.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define LS "\xe2\x80\xa8"
#define MAX_LEVEL 12

typedef struct { char *id; int level; gboolean asst; } Line;

struct SlSmartUi {
  char *node;
  GtkWidget *bar, *b_add, *b_in, *b_out, *b_up, *b_down, *b_del, *b_text;
  GtkWidget *pane, *view;
  int pane_shape;
  SlSmart *shown;
  GArray *lines;
  gboolean loading;
  guint apply_id;
  gpointer step;
  gint64 typed;
  guint fit_id;
  double fit;
};

static SlSmartUi *state(Sl *sl) {
  if (!sl->smart) { sl->smart = g_new0(SlSmartUi, 1); sl->smart->pane_shape = -1; sl->smart->fit = 1; }
  return sl->smart;
}

static SlShape *selected(Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  SlShape *sh = s && sl->sel >= 0 && sl->sel < s->n_shapes && sl_sel_count(sl) == 1 ? s->shapes[sl->sel] : NULL;
  return sl_smart_editable(sl, sh) ? sh : NULL;
}

gboolean sl_smart_editable(Sl *sl, const SlShape *sh) { return sh && sh->smart && sl_smart_model(sl->pres, sl_cur_slide(sl), sh) != NULL; }

static SmModel *model(Sl *sl, const SlShape *sh) { return sl_smart_model(sl->pres, sl_cur_slide(sl), sh); }

static int node_index(Sl *sl, const SlShape *sh) {
  SlSmartUi *u = state(sl);
  return sh && u->node ? sm_find(model(sl, sh), u->node) : -1;
}

static gboolean has_text(const SlShape *c, const SmKid *k) { return c->text && k->n_par && k->n_par == c->text->n_paras; }

int sl_smart_child(SlPres *p, const SlSlide *s, const SlShape *sh, int node, int *para) {
  int any = -1;
  *para = 0;
  for (int i = 0; i < sh->n_children && node >= 0; i++) {
    const SmKid *k = sl_smart_kid(p, s, sh, i);
    if (!k) continue;
    if (has_text(sh->children[i], k)) for (int q = 0; q < k->n_par; q++) if (k->par[q] == node) { *para = q; return i; }
    if (any < 0 && k->node == node) any = i;
  }
  return any;
}

static int kid_of(Sl *sl, const SlShape *sh, int node, int *para) { return sl_smart_child(sl->pres, sl_cur_slide(sl), sh, node, para); }

static SlShape child_on_slide(const SlShape *sh, int child) {
  SlShape c = *sh->children[child];
  double fx = sh->ch_w > 0 ? sh->w / sh->ch_w : 1, fy = sh->ch_h > 0 ? sh->h / sh->ch_h : 1;
  c.x = sh->x + (c.x - sh->ch_x) * fx;
  c.y = sh->y + (c.y - sh->ch_y) * fy;
  c.w *= fx;
  c.h *= fy;
  return c;
}

gboolean sl_smart_text_area(const SlShape *sh, int child, double box[4]) {
  if (child < 0 || child >= sh->n_children) return FALSE;
  SlShape c = child_on_slide(sh, child);
  double b[4], a = c.rot * G_PI / 180;
  sl_shape_text_box(&c, c.w, c.h, b);
  double dx = b[0] + b[2] / 2 - c.w / 2, dy = b[1] + b[3] / 2 - c.h / 2, w = b[2], h = b[3];
  double turn = fabs(fmod(c.rot + (c.text ? c.text->rot : 0) + 720, 180) - 90);
  if (turn < 45) { double t = w; w = h; h = t; }
  box[0] = c.x + c.w / 2 + dx * cos(a) - dy * sin(a) - w / 2;
  box[1] = c.y + c.h / 2 + dx * sin(a) + dy * cos(a) - h / 2;
  box[2] = w;
  box[3] = h;
  return TRUE;
}

static gboolean para_rect(SlPres *p, const SlShape *sh, int child, int para, SlRect *out) {
  GArray *r = g_array_new(FALSE, FALSE, sizeof(SlRect));
  sl_text_rects(p, sh, sh->children[child]->text, para, 0, G_MAXINT, r);
  gboolean ok = r->len > 0;
  for (guint i = 0; i < r->len; i++) {
    SlRect q = g_array_index(r, SlRect, i);
    if (!i) { *out = q; continue; }
    double x1 = MAX(out->x + out->w, q.x + q.w), y1 = MAX(out->y + out->h, q.y + q.h);
    out->x = MIN(out->x, q.x);
    out->y = MIN(out->y, q.y);
    out->w = x1 - out->x;
    out->h = y1 - out->y;
  }
  g_array_unref(r);
  return ok;
}

gboolean sl_smart_rect(SlPres *p, const SlSlide *s, const SlShape *sh, int node, SlRect *out) {
  int para, i = sl_smart_child(p, s, sh, node, &para);
  if (i < 0) return FALSE;
  const SmKid *k = sl_smart_kid(p, s, sh, i);
  SlShape c = child_on_slide(sh, i);
  if (k && has_text(&c, k) && (k->n_par > 1 || c.fill.type == SL_FILL_NONE) && para_rect(p, sh, i, para, out)) return TRUE;
  double a = c.rot * G_PI / 180, w = fabs(c.w * cos(a)) + fabs(c.h * sin(a)), h = fabs(c.w * sin(a)) + fabs(c.h * cos(a));
  *out = (SlRect){c.x + (c.w - w) / 2, c.y + (c.h - h) / 2, MAX(w, 4), MAX(h, 4)};
  return TRUE;
}

static int hit(Sl *sl, const SlShape *sh, double x, double y, int *child, int *para) {
  for (int i = sh->n_children - 1; i >= 0; i--) {
    const SmKid *k = sl_smart_kid(sl->pres, sl_cur_slide(sl), sh, i);
    if (!k || (k->node < 0 && !k->n_par)) continue;
    SlShape c = child_on_slide(sh, i);
    double a = -c.rot * G_PI / 180, dx = x - c.x - c.w / 2, dy = y - c.y - c.h / 2;
    double lx = dx * cos(a) - dy * sin(a), ly = dx * sin(a) + dy * cos(a);
    if (fabs(lx) > c.w / 2 + 1 || fabs(ly) > c.h / 2 + 1) continue;
    *child = i;
    *para = 0;
    if (!has_text(&c, k)) return k->node;
    double best = 1e9;
    for (int q = 0; k->n_par > 1 && q < k->n_par; q++) {
      SlRect r;
      if (!para_rect(sl->pres, sh, i, q, &r)) continue;
      double d = y < r.y ? r.y - y : y > r.y + r.h ? y - r.y - r.h : 0;
      if (d < best) { best = d; *para = q; }
    }
    return k->par[*para];
  }
  return -1;
}

static void refresh(Sl *sl);

static void select_node(Sl *sl, const SlShape *sh, int node) {
  SlSmartUi *u = state(sl);
  g_free(u->node);
  u->node = sh && node >= 0 ? g_strdup(model(sl, sh)->p[node].id) : NULL;
}

void sl_smart_unselect(Sl *sl) { if (sl->smart) g_clear_pointer(&sl->smart->node, g_free); }

int sl_smart_node_index(Sl *sl, const SlShape *sh) { return sh && sh->smart && sl->smart && sl->smart->node && model(sl, sh) ? node_index(sl, sh) : -1; }

gboolean sl_smart_node(Sl *sl) { return sl->smart && sl->smart->node; }

void sl_smart_click(Sl *sl, double x, double y) {
  const SlShape *sh = selected(sl);
  int c, p;
  if (!sh) return;
  select_node(sl, sh, hit(sl, sh, x, y, &c, &p));
  sl_editor_update(sl);
}

static void toast(Sl *sl, const char *s) { od_toast(sl->root, s); }

static gboolean apply(Sl *sl, int idx, SmModel *m, const SmParts *parts, gboolean join) {
  SlSlide *s = sl_cur_slide(sl);
  SlShape *c = sl_shape_copy(s->shapes[idx]);
  if (!sl_smart_apply(sl->pres, s, c, m, parts)) {
    sl_shape_free(c);
    toast(sl, _("В этом виде столько элементов не помещается"));
    return FALSE;
  }
  s = sl_editor_begin(sl, join);
  sl_shape_free(s->shapes[idx]);
  s->shapes[idx] = c;
  return TRUE;
}

static void edit_node(Sl *sl, gboolean all) {
  const SlShape *sh = selected(sl);
  int n = node_index(sl, sh), p, c = sh ? kid_of(sl, sh, n, &p) : -1;
  if (c < 0) return;
  if (!has_text(sh->children[c], sl_smart_kid(sl->pres, sl_cur_slide(sl), sh, c))) { if (!state(sl)->pane) sl_smart_pane(sl, TRUE); return; }
  sl_editor_edit(sl, sl->sel, all && sh->children[c]->text->n_paras == 1 ? -2 : -3 - p, -1);
}

int sl_smart_edit_child(Sl *sl, const SlShape *sh, double x, double y, gboolean point) {
  int p = 0, c = -1, n;
  if (!sl_smart_editable(sl, sh)) return -1;
  if (point) { n = hit(sl, sh, x, y, &c, &p); select_node(sl, sh, n); }
  else n = node_index(sl, sh);
  if (n < 0 && !point) {
    SmModel *m = model(sl, sh);
    if (m->p[m->doc].n_ch) { n = m->p[m->doc].ch[0]; select_node(sl, sh, n); }
  }
  if (n < 0) return -1;
  c = kid_of(sl, sh, n, &p);
  const SmKid *k = c >= 0 ? sl_smart_kid(sl->pres, sl_cur_slide(sl), sh, c) : NULL;
  return k && has_text(sh->children[c], k) ? c : -1;
}

enum { OP_AFTER = SM_AFTER, OP_BEFORE = SM_BEFORE, OP_ABOVE = SM_ABOVE, OP_BELOW = SM_BELOW, OP_ASSISTANT = SM_ASSISTANT, OP_IN, OP_OUT, OP_UP, OP_DOWN, OP_DELETE, OP_RESET };

static char *node_after_delete(SmModel *m, int n) {
  int p = m->p[n].parent, k = 0;
  if (m->p[n].n_ch) return g_strdup(m->p[m->p[n].ch[0]].id);
  while (k < m->p[p].n_ch && m->p[p].ch[k] != n) k++;
  int to = k ? m->p[p].ch[k - 1] : k + 1 < m->p[p].n_ch ? m->p[p].ch[k + 1] : p;
  while (k && m->p[to].n_ch) to = m->p[to].ch[m->p[to].n_ch - 1];
  return to == m->doc ? NULL : g_strdup(m->p[to].id);
}

static void commit_pane(Sl *sl);

static void operate(Sl *sl, int op, gboolean type, gboolean join) {
  SlSmartUi *u = state(sl);
  commit_pane(sl);
  if (sl->text_view) { guint n = sl->undo->len; sl_editor_commit_text(sl); join |= sl->undo->len != n; type = TRUE; }
  const SlShape *sh = selected(sl);
  if (!sh) return;
  SmModel *m = sm_model_copy(model(sl, sh));
  int n = node_index(sl, sh);
  gboolean ok = TRUE;
  char *next = NULL;
  if (op <= OP_ASSISTANT) {
    int a = sm_add(m, n < 0 ? m->doc : n, n < 0 ? SM_AFTER : (SmWhere)op, NULL);
    ok = a >= 0;
    if (ok) next = g_strdup(m->p[a].id);
  } else if (op == OP_RESET) {
    sm_clear_pres(m, FALSE);
    for (int i = 0; i < m->n; i++) if (m->p[i].type == SM_NODE || m->p[i].type == SM_ASST) {
      static const char *const a[] = {"sz", "b", "i", "u", "color"};
      for (guint k = 0; k < G_N_ELEMENTS(a); k++) sm_format(m, i, 0, -1, a[k], NULL);
      sm_set_align(m, i, NULL);
      sm_clear_look(m, i);
    }
    next = g_strdup(u->node);
  } else if (n < 0) ok = FALSE;
  else if (op == OP_DELETE) {
    if (sm_count(m) < 2) { sm_set_text(m, n, ""); next = g_strdup(u->node); }
    else { next = node_after_delete(m, n); ok = sm_delete(m, n, FALSE); }
  } else {
    next = g_strdup(u->node);
    ok = op == OP_IN || op == OP_OUT ? sm_indent(m, n, op == OP_IN ? 1 : -1) : sm_move(m, n, op == OP_DOWN ? 1 : -1);
  }
  if (ok && (ok = apply(sl, sl->sel, m, NULL, join))) {
    g_free(u->node);
    u->node = next;
    next = NULL;
    sl_editor_end(sl);
  }
  g_free(next);
  sm_model_unref(m);
  if (type) edit_node(sl, ok && op == OP_AFTER);
  else if (!ok) gtk_widget_error_bell(sl->canvas);
}

typedef struct { char *id; GString *text; GArray *fmt; int align; gboolean fresh; } Entry;
typedef struct { int from, to; const SlRun *run; } Fmt;

static void entry_free(gpointer p) {
  Entry *e = p;
  g_free(e->id);
  g_string_free(e->text, TRUE);
  g_array_unref(e->fmt);
  g_free(e);
}

static void run_format(SmModel *m, int n, int from, int to, const SlRun *r) {
  char b[32];
  if (r->dirty & SL_RUN_SIZE) { g_snprintf(b, sizeof b, "%d", (int)(r->size * 100 + .5)); sm_format(m, n, from, to, "sz", b); }
  if (r->dirty & SL_RUN_BOLD) sm_format(m, n, from, to, "b", r->bold ? "1" : "0");
  if (r->dirty & SL_RUN_ITALIC) sm_format(m, n, from, to, "i", r->italic ? "1" : "0");
  if (r->dirty & SL_RUN_UNDERLINE) sm_format(m, n, from, to, "u", r->underline ? "sng" : "none");
  if (r->dirty & SL_RUN_COLOR) {
    g_snprintf(b, sizeof b, "%02X%02X%02X", (int)(r->color.r * 255 + .5), (int)(r->color.g * 255 + .5), (int)(r->color.b * 255 + .5));
    sm_format(m, n, from, to, "color", b);
  }
}

static void own_size(SmModel *m, const SlShape *sh, const SmKid *k) {
  const char *name = sl_smart_pres_name(sh, k, NULL);
  if (name && k->assoc >= 0) { char *id = g_strdup(m->p[k->assoc].id); sm_set_pres_attr(m, id, name, "custT", "1"); g_free(id); }
}

static const char *const algn[] = {"l", "ctr", "r", "just"};

static SmModel *typed_model(Sl *sl, const SlShape *sh, int child, const SlText *t, const int *para) {
  const SmKid *k = sl_smart_kid(sl->pres, sl_cur_slide(sl), sh, child);
  if (!k || !k->n_par) return NULL;
  SmModel *m = sm_model_copy(model(sl, sh));
  GPtrArray *e = g_ptr_array_new_with_free_func(entry_free);
  int prev = -1;
  gboolean *seen = g_new0(gboolean, k->n_par), sized = FALSE;
  for (int i = 0; i < t->n_paras; i++) {
    const SlPara *p = &t->paras[i];
    int q = para[i] >= 0 ? MIN(para[i], k->n_par - 1) : MIN(prev + 1, k->n_par - 1);
    Entry *x = e->len ? e->pdata[e->len - 1] : NULL;
    if (seen[q] || !x || k->par[q] != k->par[prev]) {
      x = g_new0(Entry, 1);
      x->id = seen[q] ? NULL : g_strdup(m->p[k->par[q]].id);
      x->text = g_string_new(NULL);
      x->fmt = g_array_new(FALSE, FALSE, sizeof(Fmt));
      x->align = -1;
      g_ptr_array_add(e, x);
    } else g_string_append_c(x->text, '\v');
    seen[q] = TRUE;
    prev = q;
    if (p->align_dirty) x->align = p->align;
    for (int r = 0; r < p->n_runs; r++) {
      const SlRun *run = &p->runs[r];
      Fmt f = {x->text->len, 0, run};
      g_string_append(x->text, run->kind == SL_RUN_BREAK ? "\v" : run->text ? run->text : "");
      f.to = x->text->len;
      if (run->dirty) { g_array_append_val(x->fmt, f); sized |= (run->dirty & SL_RUN_SIZE) != 0; }
    }
  }
  gboolean change = FALSE;
  char *last = NULL;
  for (guint i = 0; i < e->len; i++) {
    Entry *x = e->pdata[i];
    int n = x->id ? sm_find(m, x->id) : sm_add(m, last ? sm_find(m, last) : m->doc, SM_AFTER, NULL);
    if (n < 0) continue;
    char *was = sm_text(m, n);
    if (strcmp(was, x->text->str) || !x->id) { sm_set_text(m, n, x->text->str); change = TRUE; }
    g_free(was);
    for (guint f = 0; f < x->fmt->len; f++) {
      const Fmt *q = &g_array_index(x->fmt, Fmt, f);
      gboolean whole = !q->from && q->to == (int)x->text->len;
      run_format(m, n, whole ? 0 : q->from, whole ? -1 : q->to, q->run);
      change = TRUE;
    }
    if (x->align >= 0) { sm_set_align(m, n, algn[x->align]); change = TRUE; }
    g_free(last);
    last = g_strdup(m->p[n].id);
  }
  for (int q = 0; q < k->n_par; q++) {
    gboolean left = FALSE;
    for (int z = 0; z < k->n_par; z++) left |= seen[z] && k->par[z] == k->par[q];
    if (left) continue;
    int n = sm_find(m, model(sl, sh)->p[k->par[q]].id);
    if (n >= 0) { sm_delete(m, n, FALSE); change = TRUE; }
  }
  if (sized) own_size(m, sh, k);
  g_free(last);
  g_free(seen);
  g_ptr_array_unref(e);
  if (!change) g_clear_pointer(&m, sm_model_unref);
  return m;
}

gboolean sl_smart_commit(Sl *sl, int idx, int child, const SlText *t, const int *para) {
  SlSmartUi *u = state(sl);
  if (u->fit_id) { g_source_remove(u->fit_id); u->fit_id = 0; }
  u->fit = 1;
  SmModel *m = typed_model(sl, sl_cur_slide(sl)->shapes[idx], child, t, para);
  gboolean ok = m && apply(sl, idx, m, NULL, FALSE);
  if (m) sm_model_unref(m);
  return ok;
}

void sl_smart_typed_into(Sl *sl, SlSlide *s, SlShape *sh, int child, const SlText *t, const int *para) {
  SmModel *m = typed_model(sl, sh, child, t, para);
  if (m) { sl_smart_apply(sl->pres, s, sh, m, NULL); sm_model_unref(m); }
}

static int caret_para(Sl *sl, GtkTextIter *it, int *line) {
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
  gtk_text_buffer_get_iter_at_mark(b, it, gtk_text_buffer_get_insert(b));
  *line = gtk_text_iter_get_line(it);
  GtkTextIter q = *it;
  gtk_text_iter_set_line_offset(&q, 0);
  int p = sl_editor_para_index(&q);
  return p >= 0 ? p : *line;
}

static void caret_node(Sl *sl) {
  const SlShape *sh = selected(sl);
  GtkTextIter it;
  int line, p = caret_para(sl, &it, &line);
  const SmKid *k = sh ? sl_smart_kid(sl->pres, sl_cur_slide(sl), sh, sl->edit_r) : NULL;
  if (k && k->n_par) select_node(sl, sh, k->par[CLAMP(p, 0, k->n_par - 1)]);
}

gboolean sl_smart_text_key(Sl *sl, GdkEventKey *e) {
  guint mods = e->state & gtk_accelerator_get_default_mod_mask();
  gboolean shift = (mods & GDK_SHIFT_MASK) != 0, alt = (mods & GDK_MOD1_MASK) != 0;
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
  if (mods & GDK_CONTROL_MASK) return FALSE;
  GtkTextIter it, eol;
  int line;
  switch (e->keyval) {
    case GDK_KEY_Return: case GDK_KEY_KP_Enter:
      if (shift) { gtk_text_buffer_delete_selection(b, TRUE, TRUE); gtk_text_buffer_insert_at_cursor(b, LS, -1); return TRUE; }
      caret_node(sl);
      gtk_text_buffer_delete_selection(b, TRUE, TRUE);
      caret_para(sl, &it, &line);
      eol = it;
      if (!gtk_text_iter_ends_line(&eol)) gtk_text_iter_forward_to_line_end(&eol);
      char *rest = gtk_text_buffer_get_text(b, &it, &eol, FALSE);
      if (*rest) gtk_text_buffer_delete(b, &it, &eol);
      for (char *q = rest; (q = strstr(q, LS));) { *q = '\v'; memmove(q + 1, q + 3, strlen(q + 3) + 1); }
      operate(sl, OP_AFTER, TRUE, FALSE);
      if (*rest && sl->text_view) {
        b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
        const SlShape *sh = selected(sl);
        SmModel *m = sh ? sm_model_copy(model(sl, sh)) : NULL;
        if (m) {
          int n = node_index(sl, sh);
          sm_set_text(m, n, rest);
          sl_editor_commit_text(sl);
          if (apply(sl, sl->sel, m, NULL, TRUE)) sl_editor_end(sl);
          sm_model_unref(m);
          edit_node(sl, FALSE);
          int q = 0;
          sh = selected(sl);
          if (sh) kid_of(sl, sh, node_index(sl, sh), &q);
          sl_editor_caret(sl, q, TRUE);
        }
      }
      g_free(rest);
      return TRUE;
    case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab:
      caret_node(sl);
      operate(sl, shift || e->keyval == GDK_KEY_ISO_Left_Tab ? OP_OUT : OP_IN, TRUE, FALSE);
      return TRUE;
    case GDK_KEY_Up: case GDK_KEY_Down:
      if (!alt) return FALSE;
      caret_node(sl);
      operate(sl, e->keyval == GDK_KEY_Up ? OP_UP : OP_DOWN, TRUE, FALSE);
      return TRUE;
    case GDK_KEY_BackSpace: {
      GtkTextIter x, y;
      if (gtk_text_buffer_get_selection_bounds(b, &x, &y)) return FALSE;
      caret_para(sl, &it, &line);
      const SlShape *sh = selected(sl);
      if (!gtk_text_iter_starts_line(&it) || !gtk_text_iter_ends_line(&it) || !sh || sm_count(model(sl, sh)) < 2) return FALSE;
      caret_node(sl);
      operate(sl, OP_DELETE, TRUE, FALSE);
      return TRUE;
    }
  }
  return FALSE;
}

static gboolean fit_now(gpointer d) {
  Sl *sl = d;
  SlSmartUi *u = state(sl);
  u->fit_id = 0;
  const SlShape *sh = selected(sl);
  const SmKid *k = sh && sl->text_view ? sl_smart_kid(sl->pres, sl_cur_slide(sl), sh, sl->edit_r) : NULL;
  if (!k || !k->n_par) return G_SOURCE_REMOVE;
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
  SmModel *m = sm_model_copy(model(sl, sh));
  int lines = gtk_text_buffer_get_line_count(b);
  for (int i = 0; i < lines && i < k->n_par; i++) {
    GtkTextIter x, y;
    gtk_text_buffer_get_iter_at_line(b, &x, i);
    y = x;
    if (!gtk_text_iter_ends_line(&y)) gtk_text_iter_forward_to_line_end(&y);
    char *s = gtk_text_buffer_get_text(b, &x, &y, FALSE), **w = g_strsplit(s, LS, -1), *j = g_strjoinv("\v", w);
    sm_set_text(m, k->par[i], j);
    g_free(s); g_free(j);
    g_strfreev(w);
  }
  double old = sl_smart_text_size(sl->pres, sl_cur_slide(sl), sh, model(sl, sh), k->par[0]), now = sl_smart_text_size(sl->pres, sl_cur_slide(sl), sh, m, k->par[0]);
  if (old > 0 && now > 0 && fabs(now / old - u->fit) > .01) { u->fit = now / old; sl_editor_rescale(sl); sl_editor_update(sl); }
  sm_model_unref(m);
  return G_SOURCE_REMOVE;
}

void sl_smart_typed(Sl *sl) {
  SlSmartUi *u = state(sl);
  if (!u->fit_id) u->fit_id = g_timeout_add(60, fit_now, sl);
}

double sl_smart_fit(Sl *sl) { return sl->smart ? sl->smart->fit : 1; }

static GArray *targets(Sl *sl, const SlShape *sh) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(int));
  const SmModel *m = model(sl, sh);
  int n = node_index(sl, sh);
  for (int i = 0; i < m->n; i++) if (i == n || (n < 0 && (m->p[i].type == SM_NODE || m->p[i].type == SM_ASST))) g_array_append_val(a, i);
  return a;
}

static void finish(Sl *sl, SmModel *m) {
  if (apply(sl, sl->sel, m, NULL, FALSE)) sl_editor_end(sl);
  sm_model_unref(m);
}

void sl_smart_format(Sl *sl, const SlRun *like) {
  const SlShape *sh = selected(sl);
  if (!sh) return;
  commit_pane(sl);
  SmModel *m = sm_model_copy(model(sl, sh));
  GArray *a = targets(sl, sh);
  for (guint i = 0; i < a->len; i++) {
    int n = g_array_index(a, int, i), p, c = kid_of(sl, sh, n, &p);
    run_format(m, n, 0, -1, like);
    if (c >= 0 && (like->dirty & SL_RUN_SIZE)) own_size(m, sh, sl_smart_kid(sl->pres, sl_cur_slide(sl), sh, c));
  }
  g_array_unref(a);
  finish(sl, m);
}

void sl_smart_align(Sl *sl, SlAlign al) {
  const SlShape *sh = selected(sl);
  if (!sh) return;
  commit_pane(sl);
  SmModel *m = sm_model_copy(model(sl, sh));
  GArray *a = targets(sl, sh);
  for (guint i = 0; i < a->len; i++) sm_set_align(m, g_array_index(a, int, i), algn[al]);
  g_array_unref(a);
  finish(sl, m);
}

static void fill_kid(SmModel *m, const SlShape *sh, const SmKid *k, const char *xml) {
  const char *name = sl_smart_pres_name(sh, k, NULL);
  if (!name || k->assoc < 0) return;
  char *id = g_strdup(m->p[k->assoc].id);
  sm_set_pres_fill(m, id, name, xml);
  g_free(id);
}

void sl_smart_fill(Sl *sl, const SlColor *c) {
  sl_editor_commit_text(sl);
  commit_pane(sl);
  const SlShape *sh = selected(sl);
  if (!sh) return;
  char *xml = c ? g_strdup_printf("<a:solidFill><a:srgbClr val=\"%02X%02X%02X\"/></a:solidFill>", (int)(c->r * 255 + .5), (int)(c->g * 255 + .5), (int)(c->b * 255 + .5)) : g_strdup("<a:noFill/>");
  SmModel *m = sm_model_copy(model(sl, sh));
  int n = node_index(sl, sh), p;
  if (n >= 0) {
    int at = kid_of(sl, sh, n, &p);
    if (at >= 0) fill_kid(m, sh, sl_smart_kid(sl->pres, sl_cur_slide(sl), sh, at), xml);
  } else for (int i = 0; i < sh->n_children; i++) {
    const SmKid *k = sl_smart_kid(sl->pres, sl_cur_slide(sl), sh, i);
    if (k && k->node >= 0 && sh->children[i]->fill.type != SL_FILL_NONE) fill_kid(m, sh, k, xml);
  }
  g_free(xml);
  finish(sl, m);
}

const SlShape *sl_smart_sample(Sl *sl, int *para) {
  const SlShape *sh = selected(sl);
  int n = node_index(sl, sh), c = -1;
  *para = 0;
  if (!sh) return NULL;
  if (n >= 0) c = kid_of(sl, sh, n, para);
  else for (int i = 0; i < sh->n_children && c < 0; i++) {
    const SmKid *k = sl_smart_kid(sl->pres, sl_cur_slide(sl), sh, i);
    if (k && has_text(sh->children[i], k)) c = i;
  }
  return c >= 0 ? sh->children[c] : NULL;
}

void sl_smart_resized(Sl *sl) {
  SlShape *sh = selected(sl);
  if (sh) sl_smart_apply(sl->pres, sl_cur_slide(sl), sh, model(sl, sh), NULL);
}

static void convert(Sl *sl) {
  commit_pane(sl);
  const SlShape *sh = selected(sl);
  if (!sh) return;
  GPtrArray *a = sl_smart_to_shapes(sl->pres, sl_cur_slide(sl), sh);
  if (!a || !a->len) { if (a) g_ptr_array_unref(a); return; }
  SlSlide *s = sl_editor_begin(sl, FALSE);
  int at = sl->sel;
  sl_shape_free(s->shapes[at]);
  s->shapes = g_renew(SlShape *, s->shapes, s->n_shapes + a->len);
  memmove(&s->shapes[at + a->len], &s->shapes[at + 1], sizeof(SlShape *) * (s->n_shapes - at - 1));
  for (guint i = 0; i < a->len; i++) { s->shapes[at + i] = a->pdata[i]; s->next_id = MAX(s->next_id, s->shapes[at + i]->id + 1); }
  s->n_shapes += a->len - 1;
  g_ptr_array_set_free_func(a, NULL);
  g_ptr_array_unref(a);
  sl->sel = -1;
  sl_smart_unselect(sl);
  sl_editor_end(sl);
}

static void outline(cairo_t *cr, const SlShape *c, double ox, double oy, double sc) {
  cairo_save(cr);
  cairo_translate(cr, ox + (c->x + c->w / 2) * sc, oy + (c->y + c->h / 2) * sc);
  cairo_rotate(cr, c->rot * G_PI / 180);
  cairo_rectangle(cr, -c->w / 2 * sc, -c->h / 2 * sc, c->w * sc, c->h * sc);
  cairo_restore(cr);
}

static gboolean blank(const SlText *t) {
  for (int i = 0; i < t->n_paras; i++) for (int k = 0; k < t->paras[i].n_runs; k++) if (t->paras[i].runs[k].text && *t->paras[i].runs[k].text) return FALSE;
  return TRUE;
}

static SlColor on_fill(const SlShape *c) {
  const SlFill *f = &c->fill;
  double lum = f->type == SL_FILL_SOLID ? f->color.r * .3 + f->color.g * .59 + f->color.b * .11 : 1;
  return lum < .7 ? (SlColor){1, 1, 1, 1} : (SlColor){0, 0, 0, 1};
}

static void prompts(Sl *sl, cairo_t *cr, const SlShape *sh, int skip, double ox, double oy, double sc) {
  for (int i = 0; i < sh->n_children; i++) {
    const SmKid *k = sl_smart_kid(sl->pres, sl_cur_slide(sl), sh, i);
    const SlText *t = sh->children[i]->text;
    if (i == skip || !k || !has_text(sh->children[i], k)) continue;
    gboolean all = blank(t);
    for (int q = 0; q < t->n_paras; q++) {
      const SlPara *p = &t->paras[q];
      double b[4], size = MAX(p->end_size, p->n_runs ? p->runs[0].size : 0);
      gboolean empty = TRUE;
      for (int r = 0; r < p->n_runs; r++) empty &= !p->runs[r].text || !*p->runs[r].text;
      if (!empty || !sl_smart_text_area(sh, i, b)) continue;
      if (!all) {
        SlRect r;
        if (!para_rect(sl->pres, sh, i, q, &r)) continue;
        b[0] = r.x; b[1] = r.y; b[3] = r.h;
      }
      size = MIN(size, b[3] * .7);
      if (size * sc < 4) continue;
      PangoLayout *l = gtk_widget_create_pango_layout(sl->canvas, _("Текст"));
      PangoFontDescription *fd = pango_font_description_new();
      pango_font_description_set_family(fd, sl_font_family(p->n_runs ? p->runs[0].font : NULL));
      pango_font_description_set_absolute_size(fd, size * sc * PANGO_SCALE);
      pango_layout_set_font_description(l, fd);
      pango_font_description_free(fd);
      int w, h;
      pango_layout_get_pixel_size(l, &w, &h);
      double x = ox + b[0] * sc, y = oy + b[1] * sc, W = b[2] * sc, H = b[3] * sc;
      if (all) {
        x += p->align == SL_ALIGN_CENTER ? (W - w) / 2 : p->align == SL_ALIGN_RIGHT ? W - w - t->ins_r * sc : t->ins_l * sc + (p->bullet ? p->mar_l * sc : 0);
        y += t->n_paras > 1 ? q * h : t->anchor == SL_ANCHOR_MIDDLE ? (H - h) / 2 : t->anchor == SL_ANCHOR_BOTTOM ? H - h : t->ins_t * sc;
      }
      SlColor c = p->n_runs ? p->runs[0].color : on_fill(sh->children[i]);
      cairo_set_source_rgba(cr, c.r, c.g, c.b, .55);
      cairo_move_to(cr, x, y);
      pango_cairo_show_layout(cr, l);
      g_object_unref(l);
    }
  }
}

void sl_smart_empty_run(const SlShape *sh, int child, SlRun *r) {
  const SlShape *c = sh->children[child];
  double size = c->text && c->text->n_paras ? c->text->paras[0].end_size : 0;
  if (size > 0) r->size = size;
  r->color = on_fill(c);
}

void sl_smart_draw(Sl *sl, cairo_t *cr, double ox, double oy, double sc) {
  SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; i < s->n_shapes; i++) {
    const SlShape *q = s->shapes[i];
    if (q->smart && !q->hidden && (i == sl->sel || q->ordinal < 0) && sl_smart_editable(sl, q)) prompts(sl, cr, q, sl->text_view && sl->edit_shape == i ? sl->edit_r : -1, ox, oy, sc);
  }
  const SlShape *sh = selected(sl);
  int n = node_index(sl, sh), p, c = sh && n >= 0 && sl->drag_mode != 2 ? kid_of(sl, sh, n, &p) : -1;
  if (c < 0 || sl->text_view) return;
  const SmKid *k = sl_smart_kid(sl->pres, s, sh, c);
  SlRect r;
  if (k->n_par > 1 && has_text(sh->children[c], k) && para_rect(sl->pres, sh, c, p, &r)) cairo_rectangle(cr, round(ox + r.x * sc) - 2.5, round(oy + r.y * sc) - .5, round(r.w * sc) + 5, round(r.h * sc) + 1);
  else { SlShape q = child_on_slide(sh, c); outline(cr, &q, ox, oy, sc); }
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_set_line_width(cr, 4);
  cairo_stroke_preserve(cr);
  cairo_set_source_rgb(cr, 0, .48, 1);
  cairo_set_line_width(cr, 2);
  cairo_stroke(cr);
}

enum { G_INSERT, G_LAYOUT, G_COLORS };

#define TILE_W 138
#define TILE_H 86

typedef struct { Sl *sl; GtkWidget *pop, *image[64]; int mode, n, next, which[64]; guint idle; } Gallery;

static GArray *sample_lines(const SmBuiltin *b, gboolean filled) {
  static const char *const words[] = {N_("Идея"), N_("План"), N_("Проект"), N_("Запуск"), N_("Клиенты"), N_("Команда"), N_("Рынок"), N_("Бюджет"), N_("Итог")};
  GArray *a = g_array_new(FALSE, TRUE, sizeof(SmLine));
  g_array_set_clear_func(a, sm_line_clear);
  char **l = g_strsplit(b->sample, "\n", -1);
  for (int i = 0; l[i]; i++) {
    int d = 0;
    while (l[i][d] == '\t') d++;
    SmLine x = {-1, d, g_strdup(filled ? _(words[i % G_N_ELEMENTS(words)]) : ""), l[i][d] == '*'};
    g_array_append_val(a, x);
  }
  g_strfreev(l);
  return a;
}

static cairo_surface_t *tile_surface(Gallery *g, int which) {
  Sl *sl = g->sl;
  SlSlide *s = sl_cur_slide(sl);
  const SlShape *sh = g->mode == G_INSERT ? NULL : selected(sl);
  int k = gtk_widget_get_scale_factor(g->pop);
  cairo_surface_t *f = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, TILE_W * k, TILE_H * k);
  cairo_surface_set_device_scale(f, k, k);
  cairo_t *cr = cairo_create(f);
  SlColor bg = s->bg.type == SL_FILL_SOLID ? s->bg.color : sl_rgb(0xffffff);
  cairo_new_sub_path(cr);
  for (int i = 0; i < 4; i++) cairo_arc(cr, i == 0 || i == 3 ? TILE_W - 6 : 6, i < 2 ? TILE_H - 6 : 6, 6, i * G_PI / 2, (i + 1) * G_PI / 2);
  cairo_close_path(cr);
  cairo_set_source_rgb(cr, bg.r, bg.g, bg.b);
  cairo_fill_preserve(cr);
  cairo_clip(cr);
  double w = 440, h = 262;
  SlShape *c = NULL;
  if (sh) {
    c = sl_shape_copy(sh);
    w = sh->w; h = sh->h;
    double z = MIN((TILE_W - 10) / w, (TILE_H - 10) / h);
    const SmModel *have = model(sl, sh);
    SmModel *m = sm_count(have) <= 60 ? sm_model_copy(have) : NULL;
    GBytes *b;
    gboolean ok = FALSE;
    if (g->mode == G_LAYOUT && m) {
      char *x = sm_builtin_layout(&sm_builtins[which]);
      b = g_bytes_new_take(x, strlen(x));
      sm_clear_pres(m, TRUE);
      sm_describe(m, &sm_builtins[which], NULL);
      ok = sl_smart_apply(sl->pres, s, c, m, &(SmParts){.layout = b});
      g_bytes_unref(b);
    } else if (g->mode == G_COLORS) {
      char *x = sm_colors_xml(&sm_colors[which]);
      b = g_bytes_new_take(x, strlen(x));
      ok = sl_smart_apply(sl->pres, s, c, (SmModel *)(m ? m : have), &(SmParts){.colors = b});
      g_bytes_unref(b);
    }
    sm_model_unref(m);
    if (!ok) g_clear_pointer(&c, sl_shape_free);
    else { c->x = (TILE_W / z - w) / 2; c->y = (TILE_H / z - h) / 2; }
  }
  if (!c) {
    GArray *l = sample_lines(g->mode == G_COLORS ? sm_builtin("tree") : &sm_builtins[which], TRUE);
    w = 440; h = 262;
    c = sl_smart_create(sl->pres, s, g->mode == G_COLORS ? sm_builtin("tree") : &sm_builtins[which], g->mode == G_COLORS ? &sm_colors[which] : NULL, l, 0, 0, w, h);
    g_array_unref(l);
    if (c) { double z = MIN((TILE_W - 10) / w, (TILE_H - 10) / h); c->x = (TILE_W / z - w) / 2; c->y = (TILE_H / z - h) / 2; }
  }
  if (c) {
    SlRenderOpts o = {0};
    sl_render_shape(cr, sl->pres, s, c, MIN((TILE_W - 10) / w, (TILE_H - 10) / h), &o);
    sl_shape_free(c);
  }
  cairo_destroy(cr);
  return f;
}

static gboolean gallery_idle(gpointer d) {
  Gallery *g = d;
  if (g->next >= g->n) { g->idle = 0; return G_SOURCE_REMOVE; }
  cairo_surface_t *f = tile_surface(g, g->which[g->next]);
  gtk_image_set_from_surface(GTK_IMAGE(g->image[g->next]), f);
  cairo_surface_destroy(f);
  g->next++;
  return G_SOURCE_CONTINUE;
}

static void gallery_free(gpointer d) {
  Gallery *g = d;
  if (g->idle) g_source_remove(g->idle);
  g_free(g);
}

void sl_smart_insert(Sl *sl, const SmBuiltin *b, const GArray *lines) {
  sl_editor_commit_text(sl);
  double W = sl->pres->width, H = sl->pres->height, w = W * .74, h = H * .6, x = (W - w) / 2, y = (H - h) / 2 + H * .05;
  SlSlide *s = sl_cur_slide(sl);
  int at = -1;
  for (int i = 0; i < s->n_shapes && at < 0; i++) {
    const SlShape *q = s->shapes[i];
    if ((q->ph == SL_PH_BODY || q->ph == SL_PH_OBJ) && q->kind == SL_SHAPE_SP && q->w > W * .3 && q->h > H * .3 && (!q->text || blank(q->text))) at = i;
  }
  if (at >= 0) { const SlShape *q = s->shapes[at]; x = q->x; y = q->y; w = q->w; h = q->h; }
  SlShape *sh = sl_smart_create(sl->pres, s, b, NULL, lines, x, y, w, h);
  if (!sh) { toast(sl, _("Не удалось вставить схему")); return; }
  sl_smart_unselect(sl);
  if (at < 0) { sl_editor_insert(sl, sh, 0); return; }
  s = sl_editor_begin(sl, FALSE);
  sh->id = s->next_id++;
  sl_shape_free(s->shapes[at]);
  s->shapes[at] = sh;
  sl->sel = at;
  sl_editor_end(sl);
}

static void set_look(Sl *sl, const SmBuiltin *b, const SmColors *c) {
  commit_pane(sl);
  const SlShape *sh = selected(sl);
  if (!sh) return;
  SmModel *m = sm_model_copy(model(sl, sh));
  char *x = b ? sm_builtin_layout(b) : sm_colors_xml(c);
  GBytes *y = g_bytes_new_take(x, strlen(x));
  if (b) sm_clear_pres(m, TRUE);
  sm_describe(m, b, c);
  if (apply(sl, sl->sel, m, &(SmParts){.layout = b ? y : NULL, .colors = b ? NULL : y}, FALSE)) sl_editor_end(sl);
  g_bytes_unref(y);
  sm_model_unref(m);
}

static void tile_clicked(GtkWidget *w, Gallery *g) {
  Sl *sl = g->sl;
  int i = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "sl-which")), mode = g->mode;
  gtk_popover_popdown(GTK_POPOVER(g->pop));
  if (mode == G_INSERT) {
    GArray *l = sample_lines(&sm_builtins[i], FALSE);
    sl_smart_insert(sl, &sm_builtins[i], l);
    g_array_unref(l);
    gtk_widget_grab_focus(sl->canvas);
    if (selected(sl)) sl_editor_edit(sl, sl->sel, -2, -1);
  } else set_look(sl, mode == G_LAYOUT ? &sm_builtins[i] : NULL, mode == G_COLORS ? &sm_colors[i] : NULL);
}

static void css(void) {
  static gboolean done;
  if (done) return;
  done = TRUE;
  od_css_add(
    ".sl-smartbar { background: #0c0c0c; border: 1px solid #3a3a3a; border-radius: 11px; padding: 3px; }"
    ".sl-smartbar button.od-btn label { font-weight: 600; }"
    "button.sl-tile { background: transparent; background-image: none; border: 1px solid transparent; border-image: none; border-radius: 10px; padding: 5px 5px 3px; box-shadow: none; }"
    "button.sl-tile:hover, button.sl-tile:focus { background: #262626; border-color: #5a5a5a; }"
    "button.sl-tile.od-current { border-color: #fff; }"
    "button.sl-tile label { color: #d6d6d6; font-size: 12px; font-weight: 600; }"
    ".sl-gallery, .sl-gallery viewport { background: transparent; border: 0; }"
    "label.sl-group { color: #fff; font-size: 13px; font-weight: 700; }"
    ".sl-smartpane { background: #0a0a0a; border-right: 1px solid #262626; }"
    ".sl-smartpane textview, .sl-smartpane textview text { background: #0a0a0a; color: #ededed; font-size: 14px; caret-color: #fff; }"
    ".sl-smartpane textview text selection { background: #fff; color: #000; }"
    ".sl-smartpane .sl-group { font-size: 14px; }");
}

static void gallery_open(Sl *sl, GtkWidget *at, int mode) {
  css();
  if (mode != G_INSERT) { commit_pane(sl); sl_editor_commit_text(sl); if (!selected(sl)) return; }
  Gallery *g = g_new0(Gallery, 1);
  g->sl = sl;
  g->mode = mode;
  g->pop = od_popover_new(at);
  g_object_set_data_full(G_OBJECT(g->pop), "sl-gallery", g, gallery_free);
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_column_spacing(GTK_GRID(grid), 2);
  gtk_widget_set_margin_start(grid, 4);
  gtk_widget_set_margin_end(grid, 12);
  const char *now = mode == G_LAYOUT ? sm_def_id(sl_smart_def(sl->pres, sl_cur_slide(sl), selected(sl))) : NULL, *group = NULL;
  char *col = mode == G_COLORS ? sm_attr(model(sl, selected(sl)), model(sl, selected(sl))->doc, "csTypeId") : NULL;
  int cols = gtk_widget_get_allocated_width(sl->root) < 700 ? 2 : 4, row = 0, x = 0;
  for (int i = 0; i < (mode == G_COLORS ? sm_n_colors : sm_n_builtins) && i < (int)G_N_ELEMENTS(g->image); i++) {
    if (mode != G_COLORS && (!group || strcmp(group, sm_builtins[i].group))) {
      group = sm_builtins[i].group;
      GtkWidget *l = gtk_label_new(_(group));
      gtk_label_set_xalign(GTK_LABEL(l), 0);
      gtk_style_context_add_class(gtk_widget_get_style_context(l), "sl-group");
      gtk_widget_set_margin_start(l, 7);
      gtk_widget_set_margin_top(l, i ? 10 : 4);
      gtk_widget_set_margin_bottom(l, 3);
      if (i) row++;
      x = 0;
      gtk_grid_attach(GTK_GRID(grid), l, 0, row++, cols, 1);
    }
    GtkWidget *b = gtk_button_new(), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3), *im = gtk_image_new();
    GtkWidget *name = gtk_label_new(_(mode == G_COLORS ? sm_colors[i].label : sm_builtins[i].label));
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(name), 18);
    gtk_widget_set_size_request(im, TILE_W, TILE_H);
    gtk_box_pack_start(GTK_BOX(v), im, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), name, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(b), v);
    GtkStyleContext *sc = gtk_widget_get_style_context(b);
    gtk_style_context_add_class(sc, "sl-tile");
    if ((now && !strcmp(now, sm_builtins[i].id)) || (col && !strcmp(col, sm_colors[i].id))) gtk_style_context_add_class(sc, "od-current");
    g_object_set_data(G_OBJECT(b), "sl-which", GINT_TO_POINTER(i));
    g_signal_connect(b, "clicked", G_CALLBACK(tile_clicked), g);
    g->image[g->n] = im;
    g->which[g->n++] = i;
    if (x == cols) { x = 0; row++; }
    gtk_grid_attach(GTK_GRID(grid), b, x++, row, 1, 1);
  }
  g_free(col);
  GtkWidget *scr = gtk_scrolled_window_new(NULL, NULL);
  gtk_style_context_add_class(gtk_widget_get_style_context(scr), "od-scroll");
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scr), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scr), TRUE);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scr), CLAMP(gtk_widget_get_allocated_height(sl->root) - 90, 200, 470));
  gtk_container_add(GTK_CONTAINER(scr), grid);
  gtk_box_pack_start(GTK_BOX(od_popover_box(g->pop)), scr, TRUE, TRUE, 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(scr), "sl-gallery");
  gtk_widget_show_all(scr);
  g_signal_connect(g->pop, "closed", G_CALLBACK(sl_popover_closed), NULL);
  g->idle = g_idle_add_full(G_PRIORITY_LOW, gallery_idle, g, NULL);
  gtk_popover_popup(GTK_POPOVER(g->pop));
}

void sl_smart_gallery(Sl *sl, GtkWidget *at) { gallery_open(sl, at, G_INSERT); }

static gboolean assistants(const SlShape *sh) {
  GBytes *b = sl_smart_part(sh, SM_LAYOUT);
  gsize n = 0;
  const char *s = b ? g_bytes_get_data(b, &n) : NULL;
  return s && (g_strstr_len(s, n, "asst") != NULL);
}

static void op_clicked(GtkWidget *w, Sl *sl) { if (sl->text_view) caret_node(sl); operate(sl, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "sl-op")), sl->text_view != NULL, FALSE); }
static void add_clicked(GtkWidget *w, Sl *sl) { if (sl->text_view) caret_node(sl); operate(sl, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "sl-op")), TRUE, FALSE); }
static void layout_clicked(GtkWidget *w, Sl *sl) { gallery_open(sl, w, G_LAYOUT); }
static void colors_clicked(GtkWidget *w, Sl *sl) { gallery_open(sl, w, G_COLORS); }
static void text_toggled(GtkWidget *w, Sl *sl) { if (!state(sl)->loading) sl_smart_pane(sl, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w))); }

static void add_rows(Sl *sl, GtkWidget *pop) {
  static const struct { const char *icon, *label; int op; } rows[] = {
    {"plus", N_("Добавить после"), OP_AFTER}, {"plus", N_("Добавить перед"), OP_BEFORE}, {"arrow-up", N_("Добавить уровнем выше"), OP_ABOVE},
    {"arrow-down", N_("Добавить уровнем ниже"), OP_BELOW}, {"sitemap", N_("Добавить помощника"), OP_ASSISTANT},
  };
  const SlShape *sh = selected(sl);
  for (guint i = 0; i < G_N_ELEMENTS(rows); i++) {
    if (rows[i].op == OP_ASSISTANT && !assistants(sh)) continue;
    GtkWidget *r = od_menu_row_new(rows[i].icon, _(rows[i].label), rows[i].op == OP_AFTER ? "Enter" : NULL);
    g_object_set_data(G_OBJECT(r), "sl-op", GINT_TO_POINTER(rows[i].op));
    od_popover_add_row(pop, r, G_CALLBACK(add_clicked), sl);
  }
}

static void add_menu(GtkWidget *w, Sl *sl) {
  const SlShape *sh = selected(sl);
  if (!sh) return;
  if (sl->text_view) caret_node(sl);
  if (node_index(sl, sh) < 0) { operate(sl, OP_AFTER, TRUE, FALSE); return; }
  GtkWidget *pop = od_popover_new(w);
  add_rows(sl, pop);
  g_signal_connect(pop, "closed", G_CALLBACK(sl_popover_closed), NULL);
  gtk_popover_popup(GTK_POPOVER(pop));
}

static void convert_clicked(GtkWidget *w, Sl *sl) { convert(sl); }

void sl_smart_menu(Sl *sl, GtkWidget *pop) {
  if (!selected(sl)) return;
  GtkWidget *r;
  if (state(sl)->node) {
    add_rows(sl, pop);
    r = od_menu_row_new("trash", _("Удалить элемент"), "Del");
    g_object_set_data(G_OBJECT(r), "sl-op", GINT_TO_POINTER(OP_DELETE));
    od_popover_add_row(pop, r, G_CALLBACK(op_clicked), sl);
    od_popover_add_separator(pop);
  }
  r = od_menu_row_new("clear-formatting", _("Сбросить оформление"), NULL);
  g_object_set_data(G_OBJECT(r), "sl-op", GINT_TO_POINTER(OP_RESET));
  od_popover_add_row(pop, r, G_CALLBACK(op_clicked), sl);
  od_popover_add_row(pop, od_menu_row_new("shape", _("Преобразовать в фигуры"), NULL), G_CALLBACK(convert_clicked), sl);
  od_popover_add_separator(pop);
}

static GtkWidget *bar_op(Sl *sl, GtkWidget *box, const char *icon, int op) {
  GtkWidget *b = od_button_new(icon, OD_ICON_EDIT);
  g_object_set_data(G_OBJECT(b), "sl-op", GINT_TO_POINTER(op));
  g_signal_connect(b, "clicked", G_CALLBACK(op_clicked), sl);
  gtk_widget_set_focus_on_click(b, FALSE);
  gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
  return b;
}

static GtkWidget *bar_label(Sl *sl, GtkWidget *box, GtkWidget *b, GCallback cb, const char *sig) {
  g_signal_connect(b, sig, cb, sl);
  gtk_widget_set_focus_on_click(b, FALSE);
  gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
  return b;
}

static gboolean bar_place(GtkOverlay *o, GtkWidget *w, GdkRectangle *r, Sl *sl) {
  SlSmartUi *u = sl->smart;
  const SlShape *sh = u && w == u->bar ? selected(sl) : NULL;
  if (!u || w != u->bar) return FALSE;
  GtkRequisition q;
  gtk_widget_get_preferred_size(w, NULL, &q);
  int W = gtk_widget_get_allocated_width(sl->canvas) - sl->inset, H = gtk_widget_get_allocated_height(sl->canvas);
  double ox, oy, sc, x = 0, y = 0, h = 0, bw = 0;
  sl_view_geometry(sl, &ox, &oy, &sc);
  if (sh) { x = sh->x; y = sh->y; h = sh->h; bw = sh->w; }
  int top = (int)(oy + y * sc) - q.height - 12, below = (int)(oy + (y + h) * sc) + 12;
  r->width = MIN(q.width, W);
  r->height = q.height;
  r->x = CLAMP((int)(ox + (x + bw / 2) * sc - q.width / 2), 4, MAX(4, W - q.width - 4));
  r->y = below + q.height + 4 <= H ? below : top >= 4 ? top : H - q.height - 4;
  return TRUE;
}

static void bar_build(Sl *sl) {
  SlSmartUi *u = state(sl);
  css();
  u->bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 1);
  gtk_style_context_add_class(gtk_widget_get_style_context(u->bar), "sl-smartbar");
  gtk_style_context_add_class(gtk_widget_get_style_context(u->bar), "od-editbar");
  u->b_add = bar_label(sl, u->bar, od_button_new_with_label("plus", _("Добавить")), G_CALLBACK(add_menu), "clicked");
  u->b_out = bar_op(sl, u->bar, "indent-decrease", OP_OUT);
  u->b_in = bar_op(sl, u->bar, "indent-increase", OP_IN);
  u->b_up = bar_op(sl, u->bar, "arrow-up", OP_UP);
  u->b_down = bar_op(sl, u->bar, "arrow-down", OP_DOWN);
  u->b_del = bar_op(sl, u->bar, "trash", OP_DELETE);
  gtk_box_pack_start(GTK_BOX(u->bar), od_separator_new(), FALSE, FALSE, 0);
  bar_label(sl, u->bar, od_button_new_with_label("sitemap", _("Макет")), G_CALLBACK(layout_clicked), "clicked");
  bar_label(sl, u->bar, od_button_new_with_label("palette", _("Цвета")), G_CALLBACK(colors_clicked), "clicked");
  u->b_text = bar_label(sl, u->bar, od_toggle_new_with_label("list", _("Список")), G_CALLBACK(text_toggled), "toggled");
  g_signal_connect(sl->overlay, "get-child-position", G_CALLBACK(bar_place), sl);
  gtk_widget_set_no_show_all(u->bar, TRUE);
  gtk_overlay_add_overlay(GTK_OVERLAY(sl->overlay), u->bar);
  GList *kids = gtk_container_get_children(GTK_CONTAINER(u->bar));
  for (GList *l = kids; l; l = l->next) gtk_widget_show_all(l->data);
  g_list_free(kids);
}

static void line_clear(gpointer p) { g_clear_pointer(&((Line *)p)->id, g_free); }

static GtkTextBuffer *pane_buffer(SlSmartUi *u) { return gtk_text_view_get_buffer(GTK_TEXT_VIEW(u->view)); }

static SlShape *pane_shape(Sl *sl, int *idx) {
  SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; s && i < s->n_shapes; i++)
    if (s->shapes[i]->id == state(sl)->pane_shape && sl_smart_editable(sl, s->shapes[i])) { *idx = i; return s->shapes[i]; }
  return NULL;
}

static void pane_levels(SlSmartUi *u) {
  GtkTextBuffer *b = pane_buffer(u);
  GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(b);
  GtkTextTag *tag[MAX_LEVEL];
  for (int i = 0; i < MAX_LEVEL; i++) {
    char n[16];
    g_snprintf(n, sizeof n, "lv%d", i);
    tag[i] = gtk_text_tag_table_lookup(tt, n);
    if (!tag[i]) tag[i] = gtk_text_buffer_create_tag(b, n, "left-margin", 30 + i * 17, NULL);
  }
  GtkTextIter x, y;
  gtk_text_buffer_get_bounds(b, &x, &y);
  gtk_text_buffer_remove_all_tags(b, &x, &y);
  for (guint i = 0; i < u->lines->len; i++) {
    gtk_text_buffer_get_iter_at_line(b, &x, i);
    y = x;
    gtk_text_iter_forward_line(&y);
    gtk_text_buffer_apply_tag(b, tag[MIN(g_array_index(u->lines, Line, i).level, MAX_LEVEL - 1)], &x, &y);
  }
  gtk_widget_queue_draw(u->view);
}

static gboolean pane_draw(GtkWidget *w, cairo_t *cr, Sl *sl) {
  SlSmartUi *u = sl->smart;
  GtkTextView *v = GTK_TEXT_VIEW(w);
  GtkTextBuffer *b = pane_buffer(u);
  GdkRectangle clip;
  if (!gdk_cairo_get_clip_rectangle(cr, &clip)) return FALSE;
  GtkTextIter it, caret;
  int bx, by;
  gtk_text_view_window_to_buffer_coords(v, GTK_TEXT_WINDOW_WIDGET, 0, clip.y, &bx, &by);
  gtk_text_view_get_line_at_y(v, &it, by, NULL);
  gtk_text_buffer_get_iter_at_mark(b, &caret, gtk_text_buffer_get_insert(b));
  for (guint i = gtk_text_iter_get_line(&it); i < u->lines->len; i++) {
    const Line *l = &g_array_index(u->lines, Line, i);
    GdkRectangle r;
    int x, y;
    gtk_text_buffer_get_iter_at_line(b, &it, i);
    gtk_text_view_get_iter_location(v, &it, &r);
    gtk_text_view_buffer_to_window_coords(v, GTK_TEXT_WINDOW_WIDGET, 0, r.y, &x, &y);
    if (y > clip.y + clip.height) break;
    double cx = 30 + MIN(l->level, MAX_LEVEL - 1) * 17 - 12, cy = y + r.height / 2. + .5, a = i == (guint)gtk_text_iter_get_line(&caret) ? 1 : .5;
    od_src(cr, 1, a);
    if (l->asst) {
      cairo_set_line_width(cr, 1.6);
      cairo_move_to(cr, cx - 3, cy - 4);
      cairo_line_to(cr, cx - 3, cy);
      cairo_line_to(cr, cx + 4, cy);
      cairo_stroke(cr);
    } else { cairo_arc(cr, cx, cy, l->level ? 2 : 2.8, 0, 2 * G_PI); cairo_fill(cr); }
    if (gtk_text_iter_ends_line(&it)) {
      PangoLayout *p = gtk_widget_create_pango_layout(w, _("Текст"));
      od_src(cr, 1, .34);
      cairo_move_to(cr, cx + 12 + (a == 1 ? 3 : 0), y);
      pango_cairo_show_layout(cr, p);
      g_object_unref(p);
    }
  }
  return FALSE;
}

static void pane_load(Sl *sl, const SlShape *sh) {
  SlSmartUi *u = state(sl);
  GtkTextBuffer *b = pane_buffer(u);
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_mark(b, &it, gtk_text_buffer_get_insert(b));
  int line = gtk_text_iter_get_line(&it), off = gtk_text_iter_get_line_offset(&it);
  char *keep = line < (int)u->lines->len ? g_strdup(g_array_index(u->lines, Line, line).id) : NULL;
  u->loading = TRUE;
  g_array_set_size(u->lines, 0);
  GArray *o = sm_outline(model(sl, sh));
  GString *t = g_string_new(NULL);
  if (!o->len) { Line l = {0}; g_array_append_val(u->lines, l); }
  for (guint i = 0; i < o->len; i++) {
    const SmLine *x = &g_array_index(o, SmLine, i);
    Line l = {g_strdup(model(sl, sh)->p[x->node].id), x->level, x->asst};
    g_array_append_val(u->lines, l);
    if (i) g_string_append_c(t, '\n');
    for (const char *c = x->text; *c; c++) if (*c == '\v') g_string_append(t, LS); else g_string_append_c(t, *c == '\n' || *c == '\r' ? ' ' : *c);
    if (keep && !strcmp(keep, l.id)) line = i;
  }
  gtk_text_buffer_set_text(b, t->str, -1);
  gtk_text_buffer_get_iter_at_line(b, &it, MIN(line, (int)u->lines->len - 1));
  for (int i = 0; i < off && !gtk_text_iter_ends_line(&it); i++) gtk_text_iter_forward_char(&it);
  gtk_text_buffer_place_cursor(b, &it);
  pane_levels(u);
  g_string_free(t, TRUE);
  g_array_unref(o);
  g_free(keep);
  if (u->shown) sl_smart_unref(u->shown);
  u->shown = sl_smart_ref(sh->smart);
  u->loading = FALSE;
}

static gboolean pane_apply(gpointer d) {
  Sl *sl = d;
  SlSmartUi *u = state(sl);
  u->apply_id = 0;
  int idx = -1;
  const SlShape *sh = u->pane ? pane_shape(sl, &idx) : NULL;
  if (!sh) return G_SOURCE_REMOVE;
  GtkTextBuffer *b = pane_buffer(u);
  SmModel *m = sm_model_copy(model(sl, sh));
  GArray *a = g_array_new(FALSE, TRUE, sizeof(SmLine));
  g_array_set_clear_func(a, sm_line_clear);
  gboolean tabs = FALSE;
  int lv = -1;
  for (guint i = 0; i < u->lines->len; i++) {
    Line *l = &g_array_index(u->lines, Line, i);
    GtkTextIter x, y;
    gtk_text_buffer_get_iter_at_line(b, &x, i);
    y = x;
    if (!gtk_text_iter_ends_line(&y)) gtk_text_iter_forward_to_line_end(&y);
    char *s = gtk_text_buffer_get_text(b, &x, &y, FALSE), *q = s;
    while (*q == '\t') { q++; l->level++; tabs = TRUE; }
    l->level = CLAMP(l->level, 0, MIN(lv + 1, MAX_LEVEL - 1));
    if (!l->level) l->asst = FALSE;
    lv = l->level;
    char **w = g_strsplit(q, LS, -1);
    SmLine n = {l->id ? sm_find(m, l->id) : -1, l->level, g_strjoinv("\v", w), l->asst};
    g_array_append_val(a, n);
    g_strfreev(w);
    g_free(s);
  }
  sm_set_outline(m, a);
  g_array_unref(a);
  gint64 now = g_get_monotonic_time();
  gboolean join = u->step && sl->undo->len && sl->undo->pdata[sl->undo->len - 1] == u->step && !sl->redo->len && now - u->typed < 3 * G_USEC_PER_SEC;
  u->typed = now;
  if (apply(sl, idx, m, NULL, join)) {
    u->step = sl->undo->pdata[sl->undo->len - 1];
    sh = sl_cur_slide(sl)->shapes[idx];
    GArray *o = sm_outline(model(sl, sh));
    if (o->len == u->lines->len && !tabs) {
      for (guint i = 0; i < o->len; i++) {
        Line *l = &g_array_index(u->lines, Line, i);
        g_free(l->id);
        l->id = g_strdup(model(sl, sh)->p[g_array_index(o, SmLine, i).node].id);
      }
      if (u->shown) sl_smart_unref(u->shown);
      u->shown = sl_smart_ref(sh->smart);
    }
    g_array_unref(o);
    sl->sel = idx;
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_mark(b, &it, gtk_text_buffer_get_insert(b));
    g_free(u->node);
    u->node = g_strdup(g_array_index(u->lines, Line, MIN(gtk_text_iter_get_line(&it), (int)u->lines->len - 1)).id);
    sl_editor_end(sl);
  } else pane_load(sl, sh);
  sm_model_unref(m);
  return G_SOURCE_REMOVE;
}

static void commit_pane(Sl *sl) {
  SlSmartUi *u = state(sl);
  if (!u->apply_id) return;
  g_source_remove(u->apply_id);
  pane_apply(sl);
}

static void pane_dirty(Sl *sl) {
  SlSmartUi *u = state(sl);
  int idx;
  const SlShape *sh = pane_shape(sl, &idx);
  if (u->apply_id) g_source_remove(u->apply_id);
  u->apply_id = g_timeout_add(sh && sm_count(model(sl, sh)) > 80 ? 350 : 70, pane_apply, sl);
  if (!sl->doc->modified) od_doc_set_modified(sl->doc, TRUE);
}

static void pane_insert(GtkTextBuffer *b, GtkTextIter *at, char *text, int len, Sl *sl) {
  SlSmartUi *u = state(sl);
  if (u->loading) return;
  if (memchr(text, '\r', len) || g_strstr_len(text, len, "\xe2\x80\xa9")) {
    char *t = g_strndup(text, len), **w = g_strsplit(t, "\r\n", -1), *j = g_strjoinv("\n", w), **w2 = g_strsplit(j, "\xe2\x80\xa9", -1), *k = g_strjoinv("\n", w2);
    g_strdelimit(k, "\r", '\n');
    g_signal_stop_emission_by_name(b, "insert-text");
    gtk_text_buffer_insert(b, at, k, -1);
    g_free(t); g_free(j); g_free(k);
    g_strfreev(w);
    g_strfreev(w2);
    return;
  }
  int line = gtk_text_iter_get_line(at), n = 0;
  for (int i = 0; i < len; i++) n += text[i] == '\n';
  if (!n || line >= (int)u->lines->len) return;
  gboolean before = gtk_text_iter_starts_line(at) && !gtk_text_iter_ends_line(at) && text[len - 1] == '\n';
  const Line like = g_array_index(u->lines, Line, line);
  for (int i = 0; i < n; i++) {
    Line l = {NULL, like.level, FALSE};
    g_array_insert_val(u->lines, before ? line : line + 1, l);
  }
}

static void pane_delete(GtkTextBuffer *b, GtkTextIter *x, GtkTextIter *y, Sl *sl) {
  SlSmartUi *u = state(sl);
  if (u->loading) return;
  int a = gtk_text_iter_get_line(x), z = gtk_text_iter_get_line(y);
  if (z <= a || z >= (int)u->lines->len) return;
  gboolean whole = gtk_text_iter_starts_line(x) && gtk_text_iter_starts_line(y);
  g_array_remove_range(u->lines, whole ? a : a + 1, z - a);
}

static void pane_changed(GtkTextBuffer *b, Sl *sl) {
  SlSmartUi *u = state(sl);
  if (u->loading) return;
  if ((int)u->lines->len != gtk_text_buffer_get_line_count(b)) g_array_set_size(u->lines, gtk_text_buffer_get_line_count(b));
  pane_levels(u);
  pane_dirty(sl);
}

static void pane_caret(GtkTextBuffer *b, GtkTextIter *it, GtkTextMark *mark, Sl *sl) {
  SlSmartUi *u = state(sl);
  if (u->loading || mark != gtk_text_buffer_get_insert(b) || !gtk_widget_has_focus(u->view)) return;
  guint line = gtk_text_iter_get_line(it);
  const char *id = line < u->lines->len ? g_array_index(u->lines, Line, line).id : NULL;
  gtk_widget_queue_draw(u->view);
  int idx;
  if (!pane_shape(sl, &idx) || !id || (sl->sel == idx && !g_strcmp0(id, u->node))) return;
  g_free(u->node);
  u->node = g_strdup(id);
  sl->sel = idx;
  u->loading = TRUE;
  sl_editor_update(sl);
  u->loading = FALSE;
  sl_view_redraw(sl);
}

static void pane_indent(Sl *sl, int by) {
  SlSmartUi *u = state(sl);
  GtkTextBuffer *b = pane_buffer(u);
  GtkTextIter x, y;
  gtk_text_buffer_get_selection_bounds(b, &x, &y);
  int a = gtk_text_iter_get_line(&x), z = gtk_text_iter_get_line(&y), n = u->lines->len;
  if (z > a && gtk_text_iter_starts_line(&y)) z--;
  Line *l = (Line *)u->lines->data;
  if (by > 0 && (!a || l[a].level > l[a - 1].level)) return;
  if (by < 0 && !l[a].level) return;
  for (int lv = l[z].level; z + 1 < n && l[z + 1].level > lv;) z++;
  for (int i = a; i <= z; i++) { l[i].level = MAX(0, l[i].level + by); if (i == a) l[i].asst = FALSE; }
  pane_levels(u);
  pane_dirty(sl);
  commit_pane(sl);
}

static gboolean pane_key(GtkWidget *w, GdkEventKey *e, Sl *sl) {
  SlSmartUi *u = state(sl);
  guint mods = e->state & gtk_accelerator_get_default_mod_mask(), k = gdk_keyval_to_lower(e->keyval);
  GtkTextBuffer *b = pane_buffer(u);
  if ((mods & GDK_CONTROL_MASK) && (k == GDK_KEY_z || k == GDK_KEY_y)) {
    commit_pane(sl);
    return sl_editor_key(sl, e);
  }
  if ((mods & GDK_MOD1_MASK) && (k == GDK_KEY_Up || k == GDK_KEY_Down)) { operate(sl, k == GDK_KEY_Up ? OP_UP : OP_DOWN, FALSE, FALSE); return TRUE; }
  if (mods & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) return FALSE;
  switch (e->keyval) {
    case GDK_KEY_Escape: commit_pane(sl); gtk_widget_grab_focus(sl->canvas); return TRUE;
    case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab: pane_indent(sl, e->keyval == GDK_KEY_Tab && !(mods & GDK_SHIFT_MASK) ? 1 : -1); return TRUE;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter:
      gtk_text_buffer_delete_selection(b, TRUE, TRUE);
      gtk_text_buffer_insert_at_cursor(b, mods & GDK_SHIFT_MASK ? LS : "\n", -1);
      gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(w), gtk_text_buffer_get_insert(b));
      return TRUE;
    case GDK_KEY_BackSpace: {
      GtkTextIter x, y;
      if (gtk_text_buffer_get_selection_bounds(b, &x, &y) || !gtk_text_iter_starts_line(&x)) return FALSE;
      if (!g_array_index(u->lines, Line, gtk_text_iter_get_line(&x)).level) return FALSE;
      pane_indent(sl, -1);
      return TRUE;
    }
  }
  return FALSE;
}

gboolean sl_smart_pane_focus(Sl *sl) { return sl->smart && sl->smart->view && gtk_widget_has_focus(sl->smart->view); }

static void pane_close(GtkWidget *w, Sl *sl) { sl_smart_pane(sl, FALSE); }

void sl_smart_pane(Sl *sl, gboolean on) {
  SlSmartUi *u = state(sl);
  if (on == (u->pane != NULL)) return;
  if (!on) {
    commit_pane(sl);
    GtkWidget *p = u->pane;
    u->pane = u->view = NULL;
    u->pane_shape = -1;
    if (u->shown) { sl_smart_unref(u->shown); u->shown = NULL; }
    g_clear_pointer(&u->lines, g_array_unref);
    gtk_widget_destroy(p);
    if (sl->bar) refresh(sl);
    gtk_widget_grab_focus(sl->canvas);
    return;
  }
  const SlShape *sh = selected(sl);
  if (!sh) return;
  sl_editor_commit_text(sl);
  if (!(sh = selected(sl))) return;
  css();
  u->pane_shape = sh->id;
  u->lines = g_array_new(FALSE, TRUE, sizeof(Line));
  g_array_set_clear_func(u->lines, line_clear);
  u->pane = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(u->pane), "sl-smartpane");
  GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), *l = gtk_label_new(_("Текст схемы")), *x = od_button_new("x", OD_ICON_SMALL);
  gtk_style_context_add_class(gtk_widget_get_style_context(l), "sl-group");
  gtk_widget_set_margin_start(l, 14);
  g_signal_connect(x, "clicked", G_CALLBACK(pane_close), sl);
  gtk_box_pack_start(GTK_BOX(head), l, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(head), x, FALSE, FALSE, 4);
  gtk_widget_set_margin_top(head, 6);
  gtk_widget_set_margin_bottom(head, 4);
  gtk_box_pack_start(GTK_BOX(u->pane), head, FALSE, FALSE, 0);
  GtkWidget *scr = gtk_scrolled_window_new(NULL, NULL);
  gtk_style_context_add_class(gtk_widget_get_style_context(scr), "od-scroll");
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scr), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  u->view = gtk_text_view_new();
  GtkTextView *v = GTK_TEXT_VIEW(u->view);
  gtk_text_view_set_wrap_mode(v, GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_right_margin(v, 10);
  gtk_text_view_set_top_margin(v, 4);
  gtk_text_view_set_bottom_margin(v, 16);
  gtk_text_view_set_pixels_below_lines(v, 5);
  gtk_text_view_set_left_margin(v, 30);
  g_signal_connect(u->view, "key-press-event", G_CALLBACK(pane_key), sl);
  g_signal_connect_after(u->view, "draw", G_CALLBACK(pane_draw), sl);
  GtkTextBuffer *b = pane_buffer(u);
  g_signal_connect(b, "insert-text", G_CALLBACK(pane_insert), sl);
  g_signal_connect(b, "delete-range", G_CALLBACK(pane_delete), sl);
  g_signal_connect(b, "changed", G_CALLBACK(pane_changed), sl);
  g_signal_connect(b, "mark-set", G_CALLBACK(pane_caret), sl);
  gtk_container_add(GTK_CONTAINER(scr), u->view);
  gtk_box_pack_start(GTK_BOX(u->pane), scr, TRUE, TRUE, 0);
  int W = gtk_widget_get_allocated_width(sl->root);
  gtk_widget_set_size_request(u->pane, CLAMP(W / 4, 190, 290), -1);
  gtk_widget_show_all(u->pane);
  gtk_box_pack_start(GTK_BOX(sl->root), u->pane, FALSE, FALSE, 0);
  gtk_box_reorder_child(GTK_BOX(sl->root), u->pane, 1);
  pane_load(sl, sh);
  refresh(sl);
  gtk_widget_grab_focus(u->view);
}

static void refresh(Sl *sl) {
  if (!sl->doc->editing && !sl->smart) return;
  const SlShape *sh = sl->presenting || !sl->doc->editing ? NULL : selected(sl);
  if (!sl->smart && !sh) return;
  SlSmartUi *u = state(sl);
  if (sh && u->node && node_index(sl, sh) < 0) g_clear_pointer(&u->node, g_free);
  if (!sh) g_clear_pointer(&u->node, g_free);
  if (u->pane) {
    int idx;
    if (sh && sh->id != u->pane_shape && !u->apply_id) { u->pane_shape = sh->id; pane_load(sl, sh); }
    const SlShape *p = pane_shape(sl, &idx);
    if (!p || !sl->doc->editing) { sl_smart_pane(sl, FALSE); return; }
    if (p->smart != u->shown && !u->apply_id) pane_load(sl, p);
    if (!u->loading && u->node && !gtk_widget_has_focus(u->view))
      for (guint i = 0; i < u->lines->len; i++) if (!g_strcmp0(g_array_index(u->lines, Line, i).id, u->node)) {
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_line(pane_buffer(u), &it, i);
        if (!gtk_text_iter_ends_line(&it)) gtk_text_iter_forward_to_line_end(&it);
        gtk_text_buffer_place_cursor(pane_buffer(u), &it);
        gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(u->view), gtk_text_buffer_get_insert(pane_buffer(u)));
        gtk_widget_queue_draw(u->view);
      }
  }
  if (!sh) { if (u->bar) gtk_widget_hide(u->bar); return; }
  if (!u->bar) bar_build(sl);
  const SmModel *m = model(sl, sh);
  int n = node_index(sl, sh), at = 0, par = n >= 0 ? m->p[n].parent : -1;
  if (par >= 0) while (at < m->p[par].n_ch && m->p[par].ch[at] != n) at++;
  gtk_widget_set_sensitive(u->b_in, n >= 0 && at > 0);
  gtk_widget_set_sensitive(u->b_out, n >= 0 && m->p[n].depth > 1);
  gtk_widget_set_sensitive(u->b_up, n >= 0 && at > 0);
  gtk_widget_set_sensitive(u->b_down, n >= 0 && par >= 0 && at + 1 < m->p[par].n_ch);
  gtk_widget_set_sensitive(u->b_del, n >= 0);
  gboolean was = u->loading;
  u->loading = TRUE;
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(u->b_text), u->pane != NULL);
  u->loading = was;
  gtk_widget_show(u->bar);
  gtk_widget_queue_resize(u->bar);
}

void sl_smart_sync(Sl *sl) { refresh(sl); }

void sl_smart_hide(Sl *sl) { if (sl->smart && sl->smart->bar) gtk_widget_hide(sl->smart->bar); }

void sl_smart_flush(Sl *sl) { if (sl->smart && sl->smart->apply_id) commit_pane(sl); }

void sl_smart_free(Sl *sl) {
  SlSmartUi *u = sl->smart;
  if (!u) return;
  if (u->apply_id) g_source_remove(u->apply_id);
  if (u->fit_id) g_source_remove(u->fit_id);
  if (u->shown) sl_smart_unref(u->shown);
  if (u->lines) { if (u->view) g_signal_handlers_disconnect_by_data(pane_buffer(u), sl), g_signal_handlers_disconnect_by_data(u->view, sl); g_array_unref(u->lines); }
  g_free(u->node);
  g_free(u);
  sl->smart = NULL;
}

gboolean sl_smart_key(Sl *sl, GdkEventKey *e) {
  const SlShape *sh = selected(sl);
  if (!sh) return FALSE;
  SlSmartUi *u = state(sl);
  guint mods = e->state & gtk_accelerator_get_default_mod_mask();
  gboolean shift = (mods & GDK_SHIFT_MASK) != 0;
  if (mods & GDK_CONTROL_MASK) return FALSE;
  int n = node_index(sl, sh);
  if (mods & GDK_MOD1_MASK) {
    if (n < 0 || (e->keyval != GDK_KEY_Up && e->keyval != GDK_KEY_Down)) return FALSE;
    operate(sl, e->keyval == GDK_KEY_Up ? OP_UP : OP_DOWN, FALSE, FALSE);
    return TRUE;
  }
  if (n < 0) return FALSE;
  switch (e->keyval) {
    case GDK_KEY_Escape: g_clear_pointer(&u->node, g_free); sl_editor_update(sl); return TRUE;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: operate(sl, OP_AFTER, TRUE, FALSE); return TRUE;
    case GDK_KEY_F2: edit_node(sl, FALSE); return TRUE;
    case GDK_KEY_Tab: operate(sl, shift ? OP_OUT : OP_IN, FALSE, FALSE); return TRUE;
    case GDK_KEY_ISO_Left_Tab: operate(sl, OP_OUT, FALSE, FALSE); return TRUE;
    case GDK_KEY_Delete: case GDK_KEY_KP_Delete: case GDK_KEY_BackSpace: operate(sl, OP_DELETE, FALSE, FALSE); return TRUE;
    case GDK_KEY_Left: case GDK_KEY_Up: case GDK_KEY_Right: case GDK_KEY_Down: {
      GArray *o = sm_outline(model(sl, sh));
      int at = 0, d = e->keyval == GDK_KEY_Left || e->keyval == GDK_KEY_Up ? -1 : 1;
      while (at < (int)o->len && g_array_index(o, SmLine, at).node != n) at++;
      at = CLAMP(at + d, 0, (int)o->len - 1);
      select_node(sl, sh, g_array_index(o, SmLine, at).node);
      g_array_unref(o);
      sl_editor_update(sl);
      return TRUE;
    }
  }
  gunichar c = gdk_keyval_to_unicode(e->keyval);
  if (c >= 0x20 && c != 0x7f && g_unichar_isprint(c)) {
    edit_node(sl, TRUE);
    if (!sl->text_view) return TRUE;
    char s[8] = {0};
    int p = 0;
    g_unichar_to_utf8(c, s);
    kid_of(sl, sh, n, &p);
    sl_editor_type(sl, p, s);
    return TRUE;
  }
  return FALSE;
}

gboolean sl_smart_debug(Sl *sl, const char *cmd, const char *arg) {
  static const char *const ops[] = {"after", "before", "above", "below", "assistant", "in", "out", "up", "down", "delete", "reset"};
  const SlShape *sh = selected(sl);
  if (!strcmp(cmd, "smart")) {
    const SmBuiltin *b = sm_builtin(arg);
    if (!b) return TRUE;
    GArray *l = sample_lines(b, TRUE);
    sl_smart_insert(sl, b, l);
    g_array_unref(l);
  } else if (!strcmp(cmd, "node") && sh) {
    GArray *o = sm_outline(model(sl, sh));
    int i = atoi(arg);
    select_node(sl, sh, i >= 0 && i < (int)o->len ? g_array_index(o, SmLine, i).node : -1);
    g_array_unref(o);
    sl_editor_update(sl);
  } else if (!strcmp(cmd, "op") && sh) {
    for (guint i = 0; i < G_N_ELEMENTS(ops); i++) if (!strcmp(arg, ops[i])) operate(sl, i, FALSE, FALSE);
  } else if (!strcmp(cmd, "layout") && sh && sm_builtin(arg)) set_look(sl, sm_builtin(arg), NULL);
  else if (!strcmp(cmd, "colors") && sh) set_look(sl, NULL, &sm_colors[CLAMP(atoi(arg), 0, sm_n_colors - 1)]);
  else if (!strcmp(cmd, "convert")) convert(sl);
  else if (!strcmp(cmd, "pane")) sl_smart_pane(sl, TRUE);
  else return FALSE;
  return TRUE;
}

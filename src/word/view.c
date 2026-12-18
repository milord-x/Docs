#include "../theme.h"
#include "word.h"
#include "ui.h"
#include "ai/aidoc.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define GAP 28

typedef enum { DR_NONE, DR_TEXT, DR_MOVE, DR_SIZE, DR_COL } Drag;

typedef struct {
  GtkWidget parent;
  WDoc *d;
  GtkAdjustment *ha, *va;
  GtkScrollablePolicy hp, vp;
  GtkIMContext *im;
  char *preedit;
  guint idle, blink, autoscroll, fit;
  gboolean idle_low, caret_on, want_caret;
  double goal_x;
  Drag drag;
  WFlow *from; int from_off, from_page;
  double px0, py0, lx, ly;
  int handle;
  WGeom g0, g1;
  double ow, oh;
  WTable *ct; int cb; double cx0;
  int clicks;
  gboolean moved;
  GtkWidget *menu, *card;
  int open_comment;
} WView;
typedef struct { GtkWidgetClass parent; } WViewClass;
enum { P_0, P_HADJ, P_VADJ, P_HPOL, P_VPOL };

G_DEFINE_TYPE_WITH_CODE(WView, wview, GTK_TYPE_WIDGET, G_IMPLEMENT_INTERFACE(GTK_TYPE_SCROLLABLE, NULL))

static WView *V(WDoc *d) { return (WView *)d->view; }
static void card_close(WView *v);
static double scale_of(WDoc *d) { return d->zoom * d->dpi / 96; }

static double off_x(WView *v) {
  double W = gtk_widget_get_allocated_width(GTK_WIDGET(v)) - v->d->inset, cw = v->d->canvas_w * scale_of(v->d);
  return cw + 2 * GAP <= W ? floor((W - cw) / 2) : GAP - gtk_adjustment_get_value(v->ha);
}

static void to_canvas(WView *v, double wx, double wy, double *cx, double *cy) {
  double s = scale_of(v->d);
  *cx = (wx - off_x(v)) / s;
  *cy = (wy + gtk_adjustment_get_value(v->va)) / s;
}

static void update_adj(WView *v) {
  WDoc *d = v->d;
  if (!v->va || !v->ha) return;
  double s = scale_of(d), W = MAX(1, gtk_widget_get_allocated_width(GTK_WIDGET(v)) - d->inset), H = gtk_widget_get_allocated_height(GTK_WIDGET(v));
  double h = d->canvas_h;
  if (d->pg_st && d->pages->len) {
    int done = MAX(1, ((WPage *)g_ptr_array_index(d->pages, d->pages->len - 1))->par0), n = wf_lines(d->body);
    if (done > 5) h = MAX(h, h * n / done);
    else h = MAX(h, gtk_adjustment_get_upper(v->va) / s);
  }
  double up = MAX(H, h * s), uw = MAX(W, d->canvas_w * s + 2 * GAP);
  gtk_adjustment_configure(v->va, CLAMP(gtk_adjustment_get_value(v->va), 0, up - H), 0, up, 40, H * 0.9, H);
  gtk_adjustment_configure(v->ha, CLAMP(gtk_adjustment_get_value(v->ha), 0, uw - W), 0, uw, 40, W * 0.9, W);
}

static gboolean layout_idle(gpointer p) {
  WView *v = p;
  WDoc *d = v->d;
  double bottom = (gtk_adjustment_get_value(v->va) + gtk_widget_get_allocated_height(GTK_WIDGET(v))) / scale_of(d) + 600;
  gboolean done = wp_run(d, bottom, v->idle_low ? 8000 : 15000);
  update_adj(v);
  if (v->want_caret) { v->want_caret = FALSE; wv_show_caret(d); }
  gtk_widget_queue_draw(GTK_WIDGET(v));
  v->idle = 0;
  if (!done) {
    v->idle_low = TRUE;
    v->idle = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, layout_idle, v, NULL);
  } else {
    v->idle_low = FALSE;
    wv_queue_status(d);
    if (d->od) od_doc_changed(d->od);
  }
  return G_SOURCE_REMOVE;
}

void wv_queue(WDoc *d) {
  if (!d->view) return;
  WView *v = V(d);
  if (v->idle && !v->idle_low) return;
  if (v->idle) g_source_remove(v->idle);
  v->idle_low = FALSE;
  v->idle = g_idle_add_full(GTK_PRIORITY_RESIZE, layout_idle, v, NULL);
}

static WFlow *root_of(WFlow *f, int *line) {
  GtkTextIter it;
  for (WFlow *up; (up = wf_parent(f, &it)); f = up) if (line) *line = gtk_text_iter_get_line(&it);
  return f;
}

static int cursor_off(GtkTextBuffer *b) {
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_mark(b, &it, gtk_text_buffer_get_insert(b));
  return gtk_text_iter_get_offset(&it);
}

void wv_sync(WDoc *d) {
  if (d->dirty_line == G_MAXINT && !d->pg_st) return;
  WFlow *f = d->act ? d->act : d->body;
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(f->b, &it, cursor_off(f->b));
  int line = gtk_text_iter_get_line(&it);
  WFlow *r = root_of(f, &line);
  while (!wp_run(d, 0, 4000)) {
    if (r != d->body) { if (d->act_page < (int)d->pages->len - 1) break; continue; }
    if (((WPage *)g_ptr_array_index(d->pages, d->pages->len - 1))->par0 > line + 1) break;
  }
  update_adj(V(d));
}

static gboolean locate_on(WDoc *d, int page, WFlow *f, int line, int l, GdkRectangle *r, double x) {
  WPage *pg = d->pages->pdata[page];
  wp_views(d, pg);
  for (guint i = 0; i < pg->pvs->len; i++) {
    WPV *v = &g_array_index(pg->pvs, WPV, i);
    if (v->f != f || v->par != line || l < v->l0 || l >= v->l1) continue;
    WPar *p = f->pars->pdata[line];
    if (v->tf) { *r = (GdkRectangle){(int)(v->x + x), (int)v->y, 1, (int)MIN(v->h, 40)}; return TRUE; }
    WLine *ln = &p->l[MIN(l, p->n - 1)];
    double y = v->y + ln->y - p->l[v->l0].y + ln->asc - ln->tasc;
    *r = (GdkRectangle){(int)floor(v->x + x), (int)floor(y), 1, (int)ceil(MAX(6, ln->th))};
    return TRUE;
  }
  return FALSE;
}

gboolean wv_locate(WDoc *d, WFlow *f, int off, int *page, GdkRectangle *r) {
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
  int line = gtk_text_iter_get_line(&it), l = 0, rl = line;
  double x = 0;
  if (line >= wf_lines(f)) line = wf_lines(f) - 1;
  if (!d->pages->len) return FALSE;
  WFlow *root = root_of(f, &rl);
  if (root == d->body) {
    int p0 = wp_page_of_line(d, rl, -1);
    if (p0 < 0) return FALSE;
    wp_views(d, d->pages->pdata[p0]);
    if (!wf_caret(f, line, gtk_text_iter_get_line_offset(&it), d->line_end && f == d->act, &l, &x)) return FALSE;
    for (int p = p0; p < (int)d->pages->len && ((WPage *)d->pages->pdata[p])->par0 <= rl; p++)
      if (locate_on(d, p, f, line, l, r, x)) { *page = p; return TRUE; }
    return FALSE;
  }
  if (root->note) {
    for (guint p = 0; p < d->pages->len; p++) {
      WPage *pg = d->pages->pdata[p];
      gboolean here = FALSE;
      for (guint k = 0; k < pg->notes->len; k++) if (g_array_index(pg->notes, WNoteV, k).n == root->note) here = TRUE;
      if (!here) continue;
      wp_views(d, pg);
      if (wf_caret(f, line, gtk_text_iter_get_line_offset(&it), FALSE, &l, &x) && locate_on(d, p, f, line, l, r, x)) { *page = p; return TRUE; }
    }
    return FALSE;
  }
  int p = CLAMP(d->act_page, 0, (int)d->pages->len - 1);
  wp_views(d, d->pages->pdata[p]);
  if (!wf_caret(f, line, gtk_text_iter_get_line_offset(&it), FALSE, &l, &x)) return FALSE;
  *page = p;
  return locate_on(d, p, f, line, l, r, x);
}

static gboolean caret_rect(WDoc *d, int *page, GdkRectangle *r) {
  if (!d->act) return FALSE;
  return wv_locate(d, d->act, cursor_off(d->act->b), page, r);
}

static void scroll_y(WDoc *d, double cy, double h) {
  WView *v = V(d);
  double s = scale_of(d), H = gtk_adjustment_get_page_size(v->va), val = gtk_adjustment_get_value(v->va);
  double top = cy * s, bot = (cy + h) * s;
  if (top < val + 12) gtk_adjustment_set_value(v->va, top - MIN(60, H * 0.2));
  else if (bot > val + H - 12) gtk_adjustment_set_value(v->va, bot - H + MIN(60, H * 0.2));
}

void wv_show_caret(WDoc *d) {
  int page;
  GdkRectangle r;
  wv_sync(d);
  if (!caret_rect(d, &page, &r)) return;
  WPage *pg = d->pages->pdata[page];
  scroll_y(d, pg->y + r.y, r.height);
  WView *v = V(d);
  double s = scale_of(d), x = (pg->x + r.x) * s, W = gtk_adjustment_get_page_size(v->ha), val = gtk_adjustment_get_value(v->ha);
  if (x + GAP < val + 8) gtk_adjustment_set_value(v->ha, x - 40);
  else if (x + GAP > val + W - 8) gtk_adjustment_set_value(v->ha, x + GAP - W + 60);
  GdkRectangle c = {(int)(x + off_x(v)), (int)((pg->y + r.y) * s - gtk_adjustment_get_value(v->va)), 1, (int)(r.height * s)};
  if (v->im) gtk_im_context_set_cursor_location(v->im, &c);
}

static gboolean blink(gpointer p) {
  WView *v = p;
  v->caret_on = !v->caret_on;
  gtk_widget_queue_draw(GTK_WIDGET(v));
  return G_SOURCE_CONTINUE;
}

static void blink_reset(WView *v) {
  v->caret_on = TRUE;
  if (v->blink) g_source_remove(v->blink);
  v->blink = 0;
  if (v->d->editing && gtk_widget_has_focus(GTK_WIDGET(v)) && !g_getenv("OD_SNAPSHOT")) v->blink = g_timeout_add(560, blink, v);
  gtk_widget_queue_draw(GTK_WIDGET(v));
}

void wv_set_flow(WDoc *d, WFlow *f) {
  if (d->act != f) {
    if (d->pending_fmt) g_hash_table_remove_all(d->pending_fmt);
    d->act = f;
    d->build_part = f->part;
    if (d->undo) wu_attach(d, f->b);
    GtkTextIter it;
    int n = MAX(0, gtk_text_buffer_get_char_count(f->b) - 1);
    gtk_text_buffer_get_iter_at_mark(f->b, &it, gtk_text_buffer_get_insert(f->b));
    if (gtk_text_iter_get_offset(&it) > n) {
      gtk_text_buffer_get_iter_at_offset(f->b, &it, n);
      gtk_text_buffer_place_cursor(f->b, &it);
    }
  }
  d->csel.t = NULL;
  d->osel = NULL;
  d->line_end = FALSE;
  web_sync(d);
  if (d->view) blink_reset(V(d));
}

typedef struct { WFlow *f; int off; gboolean line_end, inside; int page; } Hit;

static double rdist(double x, double y, double x0, double y0, double w, double h) {
  double dx = x < x0 ? x0 - x : x > x0 + w ? x - x0 - w : 0, dy = y < y0 ? y0 - y : y > y0 + h ? y - y0 - h : 0;
  return dx + dy * 4;
}

static WBoxKind region_of(WDoc *d, WFlow *f) {
  WFlow *r = root_of(f, NULL);
  if (r == d->body) return WB_BODY;
  if (r->note) return WB_NOTE;
  return r->part && r->part->footer ? WB_FOOTER : WB_HEADER;
}

static int box_root(WPage *pg, int b) {
  while (g_array_index(pg->boxes, WBox, b).parent >= 0) b = g_array_index(pg->boxes, WBox, b).parent;
  return b;
}

static gboolean hit_box(WDoc *d, WPage *pg, int b, double x, double y, Hit *h) {
  WBox *bx = &g_array_index(pg->boxes, WBox, b);
  WPV *best = NULL;
  double bd = 1e12;
  for (guint i = 0; i < pg->pvs->len; i++) {
    WPV *v = &g_array_index(pg->pvs, WPV, i);
    if (v->box != b) continue;
    double dy = y < v->y ? v->y - y : y > v->y + v->h ? y - v->y - v->h : 0;
    if (dy < bd || (dy == bd && v->h > 0)) { bd = dy; best = v; }
  }
  if (!best) return FALSE;
  if (best->tf) {
    int cb = -1;
    double cd = 1e12;
    for (guint i = 0; i < pg->boxes->len; i++) {
      WBox *c = &g_array_index(pg->boxes, WBox, i);
      if (c->kind != WB_CELL || c->parent != b || c->y + c->h < best->y - 1 || c->y > best->y + best->h + 1) continue;
      double q = rdist(x, y, c->x, c->y, c->w, c->h);
      if (q < cd) { cd = q; cb = i; }
    }
    if (cb >= 0 && hit_box(d, pg, cb, x, y, h)) return TRUE;
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_line(bx->f->b, &it, best->par);
    h->f = bx->f;
    h->off = gtk_text_iter_get_offset(&it);
    return TRUE;
  }
  WPar *p = best->f->pars->pdata[best->par];
  int l = best->l0;
  double y0 = p->l[best->l0].y;
  while (l + 1 < MIN(best->l1, p->n) && y > best->y + p->l[l].y + p->l[l].h - y0) l++;
  h->f = best->f;
  h->off = wf_hit(best->f, best->par, l, x - best->x);
  h->inside = y >= best->y + p->l[l].y - y0 && y <= best->y + p->l[l].y + p->l[l].h - y0 && x >= best->x + p->l[l].x && x <= best->x + p->l[l].x + p->l[l].w;
  if (l + 1 < p->n) {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_offset(h->f->b, &it, h->off);
    int lo;
    double cx;
    if (wf_caret(h->f, best->par, gtk_text_iter_get_line_offset(&it), FALSE, &lo, &cx) && lo > l) h->line_end = TRUE;
  }
  return TRUE;
}

static gboolean hit(WDoc *d, double cx, double cy, WBoxKind region, Hit *h) {
  memset(h, 0, sizeof *h);
  if (!d->pages->len) return FALSE;
  h->page = region == WB_HEADER || region == WB_FOOTER ? CLAMP(d->act_page, 0, (int)d->pages->len - 1) : wp_page_at(d, cy);
  WPage *pg = d->pages->pdata[h->page];
  wp_views(d, pg);
  double x = cx - pg->x, y = cy - pg->y;
  int best = -1;
  double bd = 1e12;
  for (guint i = 0; i < pg->boxes->len; i++) {
    WBox *b = &g_array_index(pg->boxes, WBox, i);
    int root = box_root(pg, i);
    if (g_array_index(pg->boxes, WBox, root).kind != region) continue;
    if (b->kind == WB_CELL) continue;
    double q = rdist(x, y, b->x, b->y, b->w, b->h);
    if (b->kind == WB_SHAPE && q > 0) continue;
    if (q < bd || (q == bd && b->kind == WB_SHAPE)) { bd = q; best = i; }
  }
  return best >= 0 && hit_box(d, pg, best, x, y, h);
}

typedef gboolean (*ObjFn)(WObj *o, double x, double y, double w, double h, gpointer data);

static gboolean each_obj(WDoc *d, WPage *pg, ObjFn fn, gpointer data) {
  wp_views(d, pg);
  for (int pass = 0; pass < 3; pass++) {
    if (pass == 1) {
      for (guint i = 0; i < pg->pvs->len; i++) {
        WPV *v = &g_array_index(pg->pvs, WPV, i);
        if (v->tf) continue;
        WPar *p = v->f->pars->pdata[v->par];
        for (int k = 0; k < p->no; k++) {
          WObj *o = p->o[k].o;
          int l;
          double x, y;
          if (!o || !wo_drawn(o) || o->floating || !wf_obj_pos(v->f, v->par, k, &l, &x, &y) || l < v->l0 || l >= v->l1) continue;
          if (fn(o, v->x + x, v->y + y - p->l[v->l0].y, p->o[k].w, p->o[k].h, data)) return TRUE;
        }
      }
      continue;
    }
    for (int i = (int)pg->floats->len - 1; i >= 0; i--) {
      WFloatV *f = &g_array_index(pg->floats, WFloatV, i);
      if (f->o->behind == (pass == 2) && fn(f->o, f->x, f->y, f->w, f->h, data)) return TRUE;
    }
    for (int q = (int)pg->boxes->len - 1; q >= 0; q--) {
      WBox *b = &g_array_index(pg->boxes, WBox, q);
      if (b->kind == WB_BODY || !b->f->floats) continue;
      double oy = b->y, ox = b->x;
      for (guint i = 0; i < pg->pvs->len; i++) {
        WPV *v = &g_array_index(pg->pvs, WPV, i);
        if (v->box == q && !v->tf) { WPar *p = v->f->pars->pdata[v->par]; oy = v->y - p->y - p->l[v->l0].y; ox = v->x; break; }
      }
      for (guint i = 0; i < b->f->floats->len; i++) {
        WFloatV *f = &g_array_index(b->f->floats, WFloatV, i);
        if (f->o->behind == (pass == 2) && fn(f->o, ox + f->x, oy + f->y, f->w, f->h, data)) return TRUE;
      }
    }
  }
  return FALSE;
}

typedef struct { WObj *want, *o; double px, py, x, y, w, h; } ObjQ;

static gboolean obj_is(WObj *o, double x, double y, double w, double h, gpointer p) {
  ObjQ *q = p;
  if (q->want ? o != q->want : !(q->px >= x && q->px <= x + w && q->py >= y && q->py <= y + h)) return FALSE;
  q->o = o; q->x = x; q->y = y; q->w = w; q->h = h;
  return TRUE;
}

static gboolean obj_rect(WDoc *d, WObj *o, int *page, ObjQ *q) {
  int a = wp_page_at(d, gtk_adjustment_get_value(V(d)->va) / scale_of(d));
  for (int i = MAX(0, a - 1); i < (int)d->pages->len && i < a + 6; i++) {
    memset(q, 0, sizeof *q);
    q->want = o;
    if (each_obj(d, d->pages->pdata[i], obj_is, q)) { *page = i; return TRUE; }
  }
  return FALSE;
}

static gboolean in_float(WPage *pg, int b) {
  for (; b >= 0; b = g_array_index(pg->boxes, WBox, b).parent) {
    WBox *x = &g_array_index(pg->boxes, WBox, b);
    if (x->kind == WB_SHAPE && x->shape->floating) return TRUE;
  }
  return FALSE;
}

typedef struct { WDoc *d; cairo_t *cr; gboolean behind; } FloatDraw;

static gboolean draw_float(WObj *o, double x, double y, double w, double h, gpointer p) {
  FloatDraw *f = p;
  if (o->floating && o->behind == f->behind) wv_draw_obj(f->d, f->cr, o, x, y, w, h);
  return FALSE;
}

static void draw_views(WDoc *d, WPage *pg, cairo_t *cr, gboolean floating, double y0, double y1) {
  for (guint i = 0; i < pg->pvs->len; i++) {
    WPV v = g_array_index(pg->pvs, WPV, i);
    if (v.y > y1 + 60 || v.y + v.h < y0 - 60 || in_float(pg, v.box) != floating) continue;
    WPar *p = v.par < (int)v.f->pars->len ? v.f->pars->pdata[v.par] : NULL;
    if (!p) continue;
    if (v.tf) {
      wtab_paint_back(d, v.tf, cr, v.x + p->tx, v.y);
      wtab_paint_lines(d, v.tf, cr, v.x + p->tx, v.y);
      continue;
    }
    WBox *b = &g_array_index(pg->boxes, WBox, v.box);
    gboolean clip = b->kind == WB_CELL && b->f->cell && ((WRow *)b->f->cell->table->rows->pdata[b->f->cell->row])->exact_h;
    if (clip) { cairo_save(cr); cairo_rectangle(cr, b->x, b->y, b->w, b->h); cairo_clip(cr); }
    wf_draw(v.f, cr, v.par, v.l0, v.l1, v.x, v.y);
    if (clip) cairo_restore(cr);
  }
}

static const double HX[8] = {0, .5, 1, 1, 1, .5, 0, 0}, HY[8] = {0, 0, 0, .5, 1, 1, 1, .5};

static void draw_handles(WDoc *d, cairo_t *cr, double x, double y, double w, double h) {
  cairo_set_source_rgb(cr, 0, 0.48, 1);
  cairo_set_line_width(cr, 1.5 * d->px);
  cairo_rectangle(cr, x, y, w, h);
  cairo_stroke(cr);
  double r = 4.5 * d->px;
  for (int i = 0; i < 8; i++) {
    cairo_rectangle(cr, x + w * HX[i] - r, y + h * HY[i] - r, 2 * r, 2 * r);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, 0, 0.48, 1);
    cairo_stroke(cr);
  }
}

static void draw_page(WView *v, cairo_t *cr, int n, double y0, double y1) {
  WDoc *d = v->d;
  WPage *pg = d->pages->pdata[n];
  wp_views(d, pg);
  if (pg->hdr) wf_set_page(pg->hdr->flow, pg->label, d->fld_total);
  if (pg->ftr) wf_set_page(pg->ftr->flow, pg->label, d->fld_total);
  d->fld_page = pg->label;
  cairo_save(cr);
  cairo_translate(cr, pg->x, pg->y);
  cairo_rectangle(cr, 0, 0, pg->w, pg->h);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);
  cairo_clip(cr);
  FloatDraw fd = {d, cr, TRUE};
  each_obj(d, pg, draw_float, &fd);
  draw_views(d, pg, cr, FALSE, y0, y1);
  for (guint i = 1; i < pg->cols->len; i++) {
    WBox *b = &g_array_index(pg->cols, WBox, i), *a = b - 1;
    if (!b->rule || b->x <= a->x + a->w) continue;
    double bot = a->y, end = 1e9;
    for (guint k = i + 1; k < pg->cols->len; k++) { double y = g_array_index(pg->cols, WBox, k).y; if (y > a->y + 1) end = MIN(end, y); }
    for (guint k = 0; k < pg->frags->len; k++) { WFrag *f = &g_array_index(pg->frags, WFrag, k); if (f->y >= a->y - 1 && f->y < end - 1) bot = MAX(bot, f->y + f->h); }
    double x = (a->x + a->w + b->x) / 2;
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, MAX(d->px, .7));
    cairo_move_to(cr, x, a->y);
    cairo_line_to(cr, x, bot);
    cairo_stroke(cr);
  }
  for (guint i = 0; i < pg->notes->len; i++) {
    WNoteV *f = &g_array_index(pg->notes, WNoteV, i);
    if (!f->rule) continue;
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, MAX(d->px, .7));
    cairo_move_to(cr, f->x, f->y - 6);
    cairo_rel_line_to(cr, f->from > 0 ? f->w : MIN(f->w, 192), 0);
    cairo_stroke(cr);
  }
  fd.behind = FALSE;
  each_obj(d, pg, draw_float, &fd);
  draw_views(d, pg, cr, TRUE, y0, y1);
  if (d->editing && !d->printing && n == d->act_page && d->act) {
    WBoxKind rg = region_of(d, d->act);
    if (rg == WB_HEADER || rg == WB_FOOTER) {
      double y = rg == WB_HEADER ? pg->top - 4 : pg->ftr_y - 6, dash[2] = {4, 3};
      cairo_set_source_rgb(cr, 0, 0.48, 1);
      cairo_set_line_width(cr, d->px);
      cairo_set_dash(cr, dash, 2, 0);
      cairo_move_to(cr, 0, y);
      cairo_line_to(cr, pg->w, y);
      cairo_stroke(cr);
      cairo_set_dash(cr, NULL, 0, 0);
      PangoLayout *l = pango_layout_new(d->pctx);
      pango_layout_set_text(l, rg == WB_HEADER ? _("Верхний колонтитул") : _("Нижний колонтитул"), -1);
      PangoFontDescription *f = pango_font_description_from_string("Sans");
      pango_font_description_set_absolute_size(f, 11 * PANGO_SCALE);
      pango_layout_set_font_description(l, f);
      pango_font_description_free(f);
      cairo_move_to(cr, 8, rg == WB_HEADER ? y + 3 : y - 17);
      pango_cairo_show_layout(cr, l);
      g_object_unref(l);
    }
  }
  cairo_restore(cr);
}

typedef struct { WFlow *f; GtkTextMark *a, *z; } AiRange;

static void range_offs(AiRange *r, int *a, int *z) {
  GtkTextIter i, k;
  gtk_text_buffer_get_iter_at_mark(r->f->b, &i, r->a);
  gtk_text_buffer_get_iter_at_mark(r->f->b, &k, r->z);
  *a = gtk_text_iter_get_offset(&i);
  *z = gtk_text_iter_get_offset(&k);
}

typedef void (*RectFn)(double x, double y, double w, double h, gpointer data);

static void range_rects(WPage *pg, WFlow *f, int a, int z, RectFn fn, gpointer data) {
  if (z <= a) return;
  for (guint i = 0; i < pg->pvs->len; i++) {
    WPV *v = &g_array_index(pg->pvs, WPV, i);
    if (v->f != f || v->par >= (int)v->f->pars->len) continue;
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_line(f->b, &it, v->par);
    int base = gtk_text_iter_get_offset(&it), len = gtk_text_iter_get_chars_in_line(&it);
    if (base >= z || base + len <= a) continue;
    WPar *p = v->f->pars->pdata[v->par];
    if (v->tf) { if (a <= base) fn(v->x + p->tx, v->y, v->tf->t->w, v->tf->h, data); continue; }
    for (int l = v->l0; l < MIN(v->l1, p->n); l++) {
      double x0, x1;
      gboolean obj;
      if (!wf_range_box(v->f, v->par, l, a - base, z - base, &x0, &x1, &obj)) continue;
      WLine *ln = &p->l[l];
      double y = v->y + ln->y - p->l[v->l0].y;
      if (obj) fn(v->x + x0, y, x1 - x0, ln->h, data);
      else fn(v->x + x0, y + ln->asc - ln->tasc, x1 - x0, ln->th, data);
    }
  }
}

static void ai_rects(WDoc *d, WPage *pg, RectFn fn, gpointer data) {
  wp_views(d, pg);
  for (guint k = 0; k < d->ai_ranges->len; k++) {
    AiRange *r = &g_array_index(d->ai_ranges, AiRange, k);
    int a, z;
    range_offs(r, &a, &z);
    range_rects(pg, r->f, a, z, fn, data);
  }
}

typedef struct { GArray *r; double ox, oy, s; } RectCtx;

static void add_rect(double x, double y, double w, double h, gpointer p) {
  RectCtx *c = p;
  if (c->r->len >= 400) return;
  int x0 = (int)floor(c->ox + x * c->s), y0 = (int)floor(c->oy + y * c->s);
  GdkRectangle q = {x0, y0, (int)ceil(c->ox + (x + w) * c->s) - x0, (int)ceil(c->oy + (y + h) * c->s) - y0};
  g_array_append_val(c->r, q);
}

typedef struct { int page; double x, y; WComment *c; WFlow *f; int a, z; } Bubble;

#define BUBBLE_R 8.0

typedef struct { WPage *pg; GArray *out; int page; } BubbleCtx;

static void add_bubble(WDoc *d, WComment *c, WFlow *f, int a, int z, gpointer data) {
  BubbleCtx *q = data;
  WPage *pg = q->pg;
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(f->b, &it, z);
  int line = gtk_text_iter_get_line(&it), col = gtk_text_iter_get_line_offset(&it), l;
  double x;
  for (guint i = 0; i < pg->pvs->len; i++) {
    WPV *v = &g_array_index(pg->pvs, WPV, i);
    if (v->f != f || v->par != line || v->tf || v->par >= (int)f->pars->len || !wf_caret(f, line, col, TRUE, &l, &x) || l < v->l0 || l >= v->l1) continue;
    WPar *p = f->pars->pdata[line];
    Bubble b = {q->page, pg->w - 20, v->y + p->l[l].y - p->l[v->l0].y + p->l[l].h / 2, c, f, a, z};
    for (gboolean again = TRUE; again; ) {
      again = FALSE;
      for (guint k = 0; k < q->out->len; k++) {
        Bubble *o = &g_array_index(q->out, Bubble, k);
        if (o->page == b.page && fabs(o->x - b.x) < 2 * BUBBLE_R + 2 && fabs(o->y - b.y) < 2 * BUBBLE_R) { b.x = o->x - 2 * BUBBLE_R - 4; again = b.x > pg->w / 2; }
      }
    }
    g_array_append_val(q->out, b);
    return;
  }
}

static GArray *page_bubbles(WDoc *d, int page) {
  BubbleCtx q = {d->pages->pdata[page], g_array_new(FALSE, FALSE, sizeof(Bubble)), page};
  if (d->comments) { wp_views(d, q.pg); wc_each(d, add_bubble, &q); }
  return q.out;
}

typedef struct { WFlow *f; int off; Bubble *b; gboolean ok; } CommentHit;

static void comment_under(WDoc *d, WComment *c, WFlow *f, int a, int z, gpointer data) {
  CommentHit *q = data;
  if (f != q->f || c->done || q->off < a || q->off > z || a == z) return;
  if (!q->ok || a > q->b->a) { q->b->c = c; q->b->a = a; }
  q->ok = TRUE;
}

static gboolean bubble_at(WDoc *d, double cx, double cy, gboolean text, Bubble *out) {
  if (!d->comments || !d->pages->len) return FALSE;
  int page = wp_page_at(d, cy);
  WPage *pg = d->pages->pdata[page];
  double x = cx - pg->x, y = cy - pg->y;
  GArray *l = page_bubbles(d, page);
  gboolean over = FALSE;
  Hit h;
  for (guint i = 0; i < l->len && !over; i++) {
    Bubble *b = &g_array_index(l, Bubble, i);
    if (fabs(b->x - x) <= BUBBLE_R + 2 && fabs(b->y - y) <= BUBBLE_R + 2) { *out = *b; over = TRUE; }
  }
  g_array_unref(l);
  if (over || !text || !hit(d, cx, cy, WB_BODY, &h) || !h.inside) return over;
  CommentHit q = {h.f, h.off, out, FALSE};
  wc_each(d, comment_under, &q);
  out->page = page;
  out->x = x;
  out->y = y;
  return q.ok;
}

static void tint_rect(double x, double y, double w, double h, gpointer cr) { cairo_rectangle(cr, x, y, w, h); }

typedef struct { WView *v; cairo_t *cr; WPage *pg; } Tint;

static void tint(WDoc *d, WComment *c, WFlow *f, int a, int z, gpointer data) {
  Tint *t = data;
  if (c->done) return;
  range_rects(t->pg, f, a, z, tint_rect, t->cr);
  gboolean on = t->v->open_comment == c->id + 1;
  cairo_set_source_rgb(t->cr, 1, on ? 0.80 : 0.91, on ? 0.16 : 0.50);
  cairo_fill(t->cr);
}

static void draw_comments(WView *v, cairo_t *cr, double vy, double vh) {
  WDoc *d = v->d;
  if (!d->comments) return;
  for (int i = wp_page_at(d, vy); i < (int)d->pages->len; i++) {
    WPage *pg = d->pages->pdata[i];
    if (pg->y > vy + vh) break;
    GArray *l = page_bubbles(d, i);
    cairo_save(cr);
    cairo_translate(cr, pg->x, pg->y);
    cairo_rectangle(cr, 0, 0, pg->w, pg->h);
    cairo_clip(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_MULTIPLY);
    Tint t = {v, cr, pg};
    wc_each(d, tint, &t);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    for (guint k = 0; k < l->len; k++) {
      Bubble *b = &g_array_index(l, Bubble, k);
      double r = 3, x0 = b->x - BUBBLE_R, y0 = b->y - BUBBLE_R + 1, x1 = b->x + BUBBLE_R, y1 = b->y + BUBBLE_R - 4;
      cairo_new_sub_path(cr);
      cairo_arc(cr, x1 - r, y0 + r, r, -G_PI / 2, 0);
      cairo_arc(cr, x1 - r, y1 - r, r, 0, G_PI / 2);
      cairo_line_to(cr, x0 + 8, y1);
      cairo_line_to(cr, x0 + 4, y1 + 4);
      cairo_line_to(cr, x0 + 4, y1);
      cairo_arc(cr, x0 + r, y1 - r, r, G_PI / 2, G_PI);
      cairo_arc(cr, x0 + r, y0 + r, r, G_PI, 1.5 * G_PI);
      cairo_close_path(cr);
      gboolean on = v->open_comment == b->c->id + 1;
      if (b->c->done) cairo_set_source_rgb(cr, .96, .96, .96);
      else cairo_set_source_rgb(cr, 1, on ? 0.80 : 0.91, on ? 0.16 : 0.50);
      cairo_fill_preserve(cr);
      if (b->c->done) cairo_set_source_rgb(cr, .72, .72, .72); else cairo_set_source_rgb(cr, .62, .46, .08);
      cairo_set_line_width(cr, 1);
      cairo_stroke(cr);
    }
    cairo_restore(cr);
    g_array_unref(l);
  }
}

static void draw_rev_marks(WView *v, cairo_t *cr, double vy, double vh) {
  WDoc *d = v->d;
  if (!d->has_rev) return;
  for (int i = wp_page_at(d, vy); i < (int)d->pages->len; i++) {
    WPage *pg = d->pages->pdata[i];
    if (pg->y > vy + vh) break;
    wp_views(d, pg);
    for (guint k = 0; k < pg->pvs->len; k++) {
      WPV *w = &g_array_index(pg->pvs, WPV, k);
      WPar *p = w->par < (int)w->f->pars->len ? w->f->pars->pdata[w->par] : NULL;
      int l;
      double x;
      if (!p || w->tf || !p->n || w->l1 < p->n || pg->y + w->y > vy + vh || pg->y + w->y + w->h < vy) continue;
      GtkTextIter it;
      gtk_text_buffer_get_iter_at_line(w->f->b, &it, w->par);
      if (!gtk_text_iter_ends_line(&it)) gtk_text_iter_forward_to_line_end(&it);
      GSList *tags = gtk_text_iter_get_tags(&it);
      WTag *t = NULL;
      for (GSList *q = tags; q; q = q->next) { WTag *n = wt_info(q->data); if (n && (n->kind == WK_INS || n->kind == WK_DEL) && (!t || n->kind == WK_DEL)) t = n; }
      g_slist_free(tags);
      if (!t || !wf_caret(w->f, w->par, gtk_text_iter_get_line_offset(&it), TRUE, &l, &x)) continue;
      WLine *ln = &p->l[l];
      PangoLayout *lay = pango_layout_new(d->pctx);
      PangoFontDescription *fd = pango_font_description_from_string("Sans");
      pango_font_description_set_absolute_size(fd, MAX(8, ln->th * .62) * PANGO_SCALE);
      pango_layout_set_font_description(lay, fd);
      pango_font_description_free(fd);
      pango_layout_set_text(lay, "\u00b6", -1);
      if (t->kind == WK_DEL) {
        PangoAttrList *al = pango_attr_list_new();
        pango_attr_list_insert(al, pango_attr_strikethrough_new(TRUE));
        pango_layout_set_attributes(lay, al);
        pango_attr_list_unref(al);
      }
      unsigned c = strtoul(t->family, NULL, 16);
      cairo_set_source_rgb(cr, (c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255.);
      cairo_move_to(cr, pg->x + w->x + x + 2, pg->y + w->y + ln->y - p->l[w->l0].y + ln->asc - pango_layout_get_baseline(lay) / (double)PANGO_SCALE);
      pango_cairo_show_layout(cr, lay);
      g_object_unref(lay);
    }
  }
}

static void draw_rev_bars(WView *v, cairo_t *cr, double vy, double vh) {
  WDoc *d = v->d;
  if (!d->has_rev) return;
  for (int i = wp_page_at(d, vy); i < (int)d->pages->len; i++) {
    WPage *pg = d->pages->pdata[i];
    if (pg->y > vy + vh) break;
    wp_views(d, pg);
    for (guint k = 0; k < pg->pvs->len; k++) {
      WPV *w = &g_array_index(pg->pvs, WPV, k);
      WPar *p = w->par < (int)w->f->pars->len ? w->f->pars->pdata[w->par] : NULL;
      if (!p || pg->y + w->y > vy + vh || pg->y + w->y + w->h < vy) continue;
      double left = MAX(6, d->sects->len ? ((WSect *)d->sects->pdata[CLAMP(pg->sect, 0, (int)d->sects->len - 1)])->mar_l - 14 : w->x - 14);
      GtkTextIter it, n;
      gtk_text_buffer_get_iter_at_line(w->f->b, &it, w->par);
      int base = gtk_text_iter_get_offset(&it), end = base + gtk_text_iter_get_chars_in_line(&it);
      gboolean all = FALSE;
      for (n = it; !all && gtk_text_iter_get_offset(&it) < end; it = n) {
        GSList *tags = gtk_text_iter_get_tags(&it);
        WTag *t = NULL;
        for (GSList *q = tags; q; q = q->next) { WTag *x = wt_info(q->data); if (x && x->kind >= WK_INS && x->kind <= WK_PCHG) t = x; if (t && t->kind == WK_PCHG) break; }
        g_slist_free(tags);
        if (!gtk_text_iter_forward_to_tag_toggle(&n, NULL)) gtk_text_buffer_get_end_iter(w->f->b, &n);
        if (!t || w->tf) continue;
        int a = gtk_text_iter_get_offset(&it) - base, z = MIN(end, gtk_text_iter_get_offset(&n)) - base;
        all = t->kind == WK_PCHG;
        double y0 = -1, y1 = -1;
        for (int l = w->l0; l < MIN(w->l1, p->n); l++) {
          double x0, x1;
          gboolean obj, last = l == p->n - 1 && z == end - base;
          if (!all && !last && !wf_range_box(w->f, w->par, l, a, z, &x0, &x1, &obj)) continue;
          double y = w->y + p->l[l].y - p->l[w->l0].y;
          if (y0 < 0) y0 = y;
          y1 = y + p->l[l].h;
        }
        if (y0 < 0) continue;
        unsigned c = strtoul(t->family, NULL, 16);
        cairo_set_source_rgb(cr, (c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255.);
        cairo_rectangle(cr, pg->x + left, pg->y + y0, 2, y1 - y0);
        cairo_fill(cr);
      }
    }
  }
}

static void comment_closed(GtkWidget *w, WView *v) {
  v->open_comment = 0;
  gtk_widget_queue_draw(GTK_WIDGET(v));
}

static void menu_closed(GtkWidget *w, WView *v);

static void comment_show(WDoc *d, Bubble *b) {
  WView *v = V(d);
  WPage *pg = d->pages->pdata[b->page];
  double s = scale_of(d);
  if (v->menu) gtk_popover_popdown(GTK_POPOVER(v->menu));
  GtkWidget *pop = od_popover_new(GTK_WIDGET(v));
  v->menu = pop;
  v->open_comment = b->c->id + 1;
  GdkRectangle r = {(int)(off_x(v) + (pg->x + b->x - BUBBLE_R) * s), (int)((pg->y + b->y - BUBBLE_R) * s - gtk_adjustment_get_value(v->va)), (int)(2 * BUBBLE_R * s), (int)(2 * BUBBLE_R * s)};
  gtk_popover_set_pointing_to(GTK_POPOVER(pop), &r);
  wc_fill(d, pop, b->c);
  g_signal_connect(pop, "closed", G_CALLBACK(comment_closed), v);
  g_signal_connect(pop, "closed", G_CALLBACK(menu_closed), v);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
  gtk_widget_queue_draw(GTK_WIDGET(v));
}

static void draw_ai(WView *v, cairo_t *cr, double vy, double vh) {
  WDoc *d = v->d;
  if (!d->ai_ranges || !od_ai_mark_visible(d->ai_mark)) return;
  double s = scale_of(d), x = off_x(v), y = -floor(gtk_adjustment_get_value(v->va));
  RectCtx c = {g_array_new(FALSE, FALSE, sizeof(GdkRectangle)), 0, 0, s};
  for (int i = wp_page_at(d, vy); i < (int)d->pages->len; i++) {
    WPage *pg = d->pages->pdata[i];
    if (pg->y > vy + vh) break;
    c.ox = x + pg->x * s;
    c.oy = y + pg->y * s;
    ai_rects(d, pg, add_rect, &c);
  }
  od_ai_mark_draw(d->ai_mark, cr, (GdkRectangle *)c.r->data, c.r->len, FALSE, 1);
  g_array_unref(c.r);
}

void wv_ai_forget(WDoc *d) {
  for (guint i = 0; d->ai_ranges && i < d->ai_ranges->len; i++) {
    AiRange *r = &g_array_index(d->ai_ranges, AiRange, i);
    gtk_text_buffer_delete_mark(r->f->b, r->a);
    gtk_text_buffer_delete_mark(r->f->b, r->z);
    wf_free(r->f);
  }
  if (d->ai_ranges) g_array_set_size(d->ai_ranges, 0);
}

void wv_ai_add(WDoc *d, WFlow *f, int a, int z) {
  if (!d->ai_ranges) d->ai_ranges = g_array_new(FALSE, FALSE, sizeof(AiRange));
  if (d->ai_ranges->len >= 400) return;
  GtkTextIter i;
  AiRange r = {f, NULL, NULL};
  gtk_text_buffer_get_iter_at_offset(f->b, &i, a);
  r.a = gtk_text_buffer_create_mark(f->b, NULL, &i, TRUE);
  gtk_text_buffer_get_iter_at_offset(f->b, &i, z);
  r.z = gtk_text_buffer_create_mark(f->b, NULL, &i, FALSE);
  f->ref++;
  g_array_append_val(d->ai_ranges, r);
}

void wv_ai_clear(WDoc *d) { if (d->ai_mark) od_ai_mark_clear(d->ai_mark); }

static gboolean ai_locate(WDoc *d, AiRange *q, int *page, GdkRectangle *r) {
  int a, z, line = 0;
  range_offs(q, &a, &z);
  if (!wu_live(d, q->f)) return FALSE;
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(q->f->b, &it, a);
  line = gtk_text_iter_get_line(&it);
  WFlow *root = root_of(q->f, &line);
  if (root != d->body) line = G_MAXINT - 2;
  while (!wp_run(d, 0, 20000)) {
    if (d->pages->len && ((WPage *)g_ptr_array_index(d->pages, d->pages->len - 1))->par0 > line + 1) break;
    if (root->part && !root->note && d->pages->len > 3) break;
  }
  int keep = d->act_page;
  if (root != d->body && !root->note) {
    int cur = wv_cur_page(d), best = -1;
    for (int i = 0; i < (int)d->pages->len; i++) {
      WPage *p = d->pages->pdata[i];
      if (((p->hdr && p->hdr->flow == root) || (p->ftr && p->ftr->flow == root)) && (best < 0 || ABS(i - cur) < ABS(best - cur))) best = i;
    }
    if (best < 0) return FALSE;
    d->act_page = best;
  }
  gboolean ok = wv_locate(d, q->f, a, page, r);
  d->act_page = keep;
  return ok;
}

void wv_hold(WDoc *d, gboolean on) {
  static double x, y;
  if (!d->view) return;
  WView *v = V(d);
  if (on) { x = gtk_adjustment_get_value(v->ha); y = gtk_adjustment_get_value(v->va); return; }
  update_adj(v);
  gtk_adjustment_set_value(v->ha, x);
  gtk_adjustment_set_value(v->va, y);
}

void wv_ai_show(WDoc *d) {
  if (!d->view || !d->ai_ranges || !d->ai_ranges->len) return;
  WView *v = V(d);
  if (!d->ai_mark) d->ai_mark = od_ai_mark_new(d->view);
  double top = 1e12, bottom = -1, x = 0, s = scale_of(d);
  for (guint i = 0; i < d->ai_ranges->len; i++) {
    int page;
    GdkRectangle r;
    AiRange *q = &g_array_index(d->ai_ranges, AiRange, i);
    if (!ai_locate(d, q, &page, &r)) continue;
    WPage *pg = d->pages->pdata[page];
    double y = pg->y + r.y;
    if (y < top) { if (bottom < 0) bottom = y + r.height; top = y; x = pg->x + r.x; }
    bottom = MAX(bottom, y + r.height);
    GtkTextIter e;
    int a, z;
    range_offs(q, &a, &z);
    gtk_text_buffer_get_iter_at_offset(q->f->b, &e, MAX(a, z - 1));
    if (z - a > 1 && q->f == d->body && wv_locate(d, q->f, gtk_text_iter_get_offset(&e), &page, &r)) bottom = MAX(bottom, ((WPage *)d->pages->pdata[page])->y + r.y + r.height);
    if (i > 40) break;
  }
  od_ai_mark_start(d->ai_mark);
  if (top > 1e11) return;
  update_adj(v);
  if (d->pg_st) wv_queue(d);
  double H = gtk_adjustment_get_page_size(v->va), val = gtk_adjustment_get_value(v->va), y0 = top * s, y1 = MIN(bottom * s, y0 + H * .7);
  if (y0 < val + 16 || y1 > val + H - 16) od_ai_scroll(d->view, v->va, y0 - MAX(H * .12, (H - (y1 - y0)) * .38));
  double W = gtk_adjustment_get_page_size(v->ha), hx = x * s + GAP, hv = gtk_adjustment_get_value(v->ha);
  if (hx < hv + 8 || hx > hv + W - 60) od_ai_scroll(d->view, v->ha, hx - W * .25);
}

static gboolean wview_draw(GtkWidget *w, cairo_t *cr) {
  WView *v = (WView *)w;
  WDoc *d = v->d;
  od_src_canvas(cr);
  cairo_paint(cr);
  if (d->dirty_line < G_MAXINT) {
    wp_run(d, (gtk_adjustment_get_value(v->va) + gtk_widget_get_allocated_height(w)) / scale_of(d), 15000);
    update_adj(v);
    if (d->pg_st) wv_queue(d);
  }
  if (!d->pages->len) return TRUE;
  wf_trim(d);
  double s = scale_of(d), vy = gtk_adjustment_get_value(v->va) / s, vh = gtk_widget_get_allocated_height(w) / s;
  cairo_save(cr);
  cairo_translate(cr, off_x(v), -floor(gtk_adjustment_get_value(v->va)));
  cairo_scale(cr, s, s);
  d->px = 1 / s;
  int first = wp_page_at(d, vy);
  for (int i = first; i < (int)d->pages->len; i++) {
    WPage *pg = d->pages->pdata[i];
    if (pg->y > vy + vh) break;
    if (pg->y + pg->h < vy) continue;
    draw_page(v, cr, i, vy - pg->y, vy + vh - pg->y);
  }
  draw_comments(v, cr, vy, vh);
  draw_rev_marks(v, cr, vy, vh);
  draw_rev_bars(v, cr, vy, vh);
  int page;
  GdkRectangle r;
  ObjQ q;
  if (d->osel && obj_rect(d, d->osel, &page, &q)) {
    WPage *pg = d->pages->pdata[page];
    double x = q.x, y = q.y, ow = q.w, oh = q.h;
    if ((v->drag == DR_SIZE || v->drag == DR_MOVE) && v->moved) {
      if (v->drag == DR_SIZE) {
        double nw = EMU(v->g1.cx), nh = EMU(v->g1.cy);
        if (d->osel->floating) { if (HX[v->handle] == 0) x += ow - nw; if (HY[v->handle] == 0) y += oh - nh; }
        ow = nw; oh = nh;
      } else { x += v->lx - v->px0; y += v->ly - v->py0; }
    }
    cairo_save(cr);
    cairo_translate(cr, pg->x, pg->y);
    draw_handles(d, cr, x, y, ow, oh);
    cairo_restore(cr);
  } else if (d->editing && d->act && !d->csel.t && v->caret_on && (gtk_widget_has_focus(w) || g_getenv("OD_SNAPSHOT")) && caret_rect(d, &page, &r)) {
    GtkTextIter a, b;
    if (!gtk_text_buffer_get_selection_bounds(d->act->b, &a, &b)) {
      WPage *pg = d->pages->pdata[page];
      double cw = MAX(1.0, round(1.2 * s)) / s;
      cairo_set_source_rgb(cr, 0, 0, 0);
      cairo_rectangle(cr, pg->x + r.x, pg->y + r.y, cw, r.height);
      cairo_fill(cr);
      if (v->preedit && *v->preedit) {
        PangoLayout *l = pango_layout_new(d->pctx);
        pango_layout_set_text(l, v->preedit, -1);
        PangoFontDescription *f = pango_font_description_from_string("Times New Roman");
        pango_font_description_set_absolute_size(f, r.height * 0.8 * PANGO_SCALE);
        pango_layout_set_font_description(l, f);
        pango_font_description_free(f);
        int tw, th;
        pango_layout_get_pixel_size(l, &tw, &th);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_rectangle(cr, pg->x + r.x, pg->y + r.y, tw + 2, th);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_rectangle(cr, pg->x + r.x, pg->y + r.y + th - 1, tw, 1);
        cairo_fill(cr);
        cairo_move_to(cr, pg->x + r.x, pg->y + r.y);
        pango_cairo_show_layout(cr, l);
        g_object_unref(l);
      }
    }
  }
  if (v->drag == DR_COL && v->moved) {
    WPage *pg = d->pages->pdata[wp_page_at(d, v->py0)];
    cairo_set_source_rgb(cr, 0, 0.48, 1);
    cairo_set_line_width(cr, 1.5 / s);
    cairo_move_to(cr, v->lx, pg->y);
    cairo_line_to(cr, v->lx, pg->y + pg->h);
    cairo_stroke(cr);
  }
  cairo_restore(cr);
  draw_ai(v, cr, vy, vh);
  return TRUE;
}

void wv_contact(WDoc *d, const char *path, double s, int cols, int from, int n) {
  while (!wp_run(d, 1e12, G_MAXINT64)) {}
  n = MIN(n, (int)d->pages->len - from);
  if (n <= 0) return;
  double pw = 0, ph = 0;
  for (int i = from; i < from + n; i++) { WPage *p = d->pages->pdata[i]; pw = MAX(pw, p->w); ph = MAX(ph, p->h); }
  int W = (int)(pw * s) + 10, H = (int)(ph * s) + 10, rows = (n + cols - 1) / cols;
  cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W * MIN(cols, n), H * rows);
  cairo_t *cr = cairo_create(sf);
  double px = d->px;
  d->px = 1 / s;
  for (int i = 0; i < n; i++) {
    WPage *p = d->pages->pdata[from + i];
    cairo_save(cr);
    cairo_translate(cr, i % cols * W + 5, i / cols * H + 5);
    cairo_scale(cr, s, s);
    cairo_translate(cr, -p->x, -p->y);
    draw_page(V(d), cr, from + i, 0, p->h);
    cairo_restore(cr);
  }
  d->px = px;
  cairo_destroy(cr);
  cairo_surface_write_to_png(sf, path);
  cairo_surface_destroy(sf);
}

static void select_range(WDoc *d, WFlow *f, int a, int b) {
  int n = MAX(0, gtk_text_buffer_get_char_count(f->b) - 1);
  GtkTextIter s, e;
  gtk_text_buffer_get_iter_at_offset(f->b, &s, CLAMP(a, 0, n));
  gtk_text_buffer_get_iter_at_offset(f->b, &e, CLAMP(b, 0, n));
  gtk_text_buffer_select_range(f->b, &e, &s);
  gtk_widget_queue_draw(d->view);
}

typedef struct { WFlow *f; int off; WCell *c; } Up;

static int chain(WFlow *f, int off, Up *u, int max) {
  int n = 0;
  u[n++] = (Up){f, off, NULL};
  GtkTextIter it;
  for (WFlow *up; n < max && (up = wf_parent(f, &it)); f = up) u[n++] = (Up){up, gtk_text_iter_get_offset(&it), f->cell};
  return n;
}

static void select_between(WDoc *d, WFlow *a, int ao, WFlow *b, int bo) {
  Up ua[16], ub[16];
  int na = chain(a, ao, ua, 16), nb = chain(b, bo, ub, 16);
  for (int i = 0; i < na; i++)
    for (int k = 0; k < nb; k++) {
      if (ua[i].f != ub[k].f) continue;
      WFlow *f = ua[i].f;
      if (ua[i].c && ub[k].c && ua[i].c->table == ub[k].c->table) {
        WCell *x = ua[i].c, *y = ub[k].c;
        wv_set_flow(d, x->flow);
        GtkTextIter c;
        gtk_text_buffer_get_start_iter(x->flow->b, &c);
        gtk_text_buffer_place_cursor(x->flow->b, &c);
        d->csel = (WSel){x->table, MIN(x->row, y->row), MIN(x->col, y->col), MAX(x->row + x->rowspan, y->row + y->rowspan) - 1,
                         MAX(x->col + x->span, y->col + y->span) - 1};
        gtk_widget_queue_draw(d->view);
        return;
      }
      int s = ua[i].off, e = ub[k].off;
      if (s <= e && ub[k].c) e++;
      if (s > e && ua[i].c) s++;
      if (d->act != f || d->csel.t) wv_set_flow(d, f);
      select_range(d, f, s, e);
      return;
    }
}

static void place(WDoc *d, WFlow *f, int off, gboolean extend) {
  if (extend && d->act == f) {
    GtkTextIter b;
    gtk_text_buffer_get_iter_at_mark(f->b, &b, gtk_text_buffer_get_selection_bound(f->b));
    select_range(d, f, gtk_text_iter_get_offset(&b), off);
    return;
  }
  if (d->act != f || d->csel.t || d->osel) wv_set_flow(d, f);
  select_range(d, f, off, off);
}

static const char *link_at(WDoc *d, double cx, double cy) {
  Hit h;
  if (!hit(d, cx, cy, region_of(d, d->act ? d->act : d->body), &h) || !h.inside) return NULL;
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(h.f->b, &it, h.off);
  const char *url = NULL;
  for (int pass = 0; pass < 2 && !url; pass++) {
    GSList *tags = gtk_text_iter_get_tags(&it);
    for (GSList *l = tags; l; l = l->next) { WTag *t = wt_info(l->data); if (t && t->kind == WK_LINK) url = t->s; }
    g_slist_free(tags);
    gtk_text_iter_backward_char(&it);
  }
  return url;
}

static void open_url(WDoc *d, const char *url) {
  if (!url) return;
  if (url[0] == '#') {
    char *name = g_markup_printf_escaped("w:name=\"%s\"", url + 1);
    GtkTextIter it;
    gtk_text_buffer_get_start_iter(d->buf, &it);
    do {
      WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
      if (o && o->type == WO_RAW && o->xml && strstr(o->xml, "bookmarkStart") && strstr(o->xml, name)) {
        place(d, d->body, gtk_text_iter_get_offset(&it), FALSE);
        int page; GdkRectangle r;
        wv_sync(d);
        if (wv_locate(d, d->body, gtk_text_iter_get_offset(&it), &page, &r))
          gtk_adjustment_set_value(V(d)->va, (((WPage *)d->pages->pdata[page])->y + r.y) * scale_of(d) - 40);
        break;
      }
    } while (gtk_text_iter_forward_char(&it));
    g_free(name);
    return;
  }
  char *sc = g_uri_parse_scheme(url);
  const char *rest = sc ? url + strlen(sc) + 1 : "";
  char *u = !sc || g_ascii_isdigit(*rest) ? g_strdup_printf("https://%s", url) : g_strdup(url);
  g_free(sc);
  od_open_link(d->view, u);
  g_free(u);
}

static gboolean border_at(WDoc *d, double cx, double cy, WTable **t, int *col) {
  if (!d->editing || !d->pages->len) return FALSE;
  WPage *pg = d->pages->pdata[wp_page_at(d, cy)];
  wp_views(d, pg);
  double x = cx - pg->x, y = cy - pg->y, tol = 3.5 / scale_of(d);
  WBoxKind rg = region_of(d, d->act ? d->act : d->body);
  for (int i = (int)pg->boxes->len - 1; i >= 0; i--) {
    WBox *b = &g_array_index(pg->boxes, WBox, i);
    if (b->kind != WB_CELL || !b->f->cell || b->f->cell->table->readonly || y < b->y || y > b->y + b->h) continue;
    if (g_array_index(pg->boxes, WBox, box_root(pg, i)).kind != rg) continue;
    WCell *c = b->f->cell;
    if (fabs(x - b->x - b->w) < tol) { *t = c->table; *col = c->col + c->span; return TRUE; }
  }
  return FALSE;
}

static int handle_at(WDoc *d, ObjQ *q, double x, double y) {
  double r = 8 / scale_of(d);
  for (int i = 0; i < 8; i++) if (fabs(x - q->x - q->w * HX[i]) < r && fabs(y - q->y - q->h * HY[i]) < r) return i;
  return -1;
}

static gboolean word_at(WDoc *d, WFlow *f, int off, int *a, int *b) {
  GtkTextIter s, e;
  gtk_text_buffer_get_iter_at_offset(f->b, &s, off);
  e = s;
  if (!gtk_text_iter_inside_word(&s) && !gtk_text_iter_ends_word(&s)) return FALSE;
  if (!gtk_text_iter_starts_word(&s)) gtk_text_iter_backward_word_start(&s);
  if (!gtk_text_iter_ends_word(&e)) gtk_text_iter_forward_word_end(&e);
  *a = gtk_text_iter_get_offset(&s);
  *b = gtk_text_iter_get_offset(&e);
  return TRUE;
}

static void para_at(WFlow *f, int off, int *a, int *b) {
  GtkTextIter s, e;
  gtk_text_buffer_get_iter_at_offset(f->b, &s, off);
  gtk_text_iter_set_line_offset(&s, 0);
  WObj *o = wo_of(gtk_text_iter_get_child_anchor(&s));
  if (o && o->type == WO_LABEL) gtk_text_iter_forward_char(&s);
  e = s;
  if (!gtk_text_iter_ends_line(&e)) gtk_text_iter_forward_to_line_end(&e);
  *a = gtk_text_iter_get_offset(&s);
  *b = gtk_text_iter_get_offset(&e);
}

gboolean wv_click(WDoc *d, double cx, double cy, int n, gboolean shift) {
  WView *v = V(d);
  wv_sync(d);
  if (!d->pages->len) return FALSE;
  v->goal_x = -1;
  v->drag = DR_NONE;
  v->moved = FALSE;
  v->clicks = n;
  v->px0 = v->lx = cx;
  v->py0 = v->ly = cy;
  int page = wp_page_at(d, cy);
  WPage *pg = d->pages->pdata[page];
  double x = cx - pg->x, y = cy - pg->y;
  WBoxKind rg = region_of(d, d->act ? d->act : d->body);
  ObjQ q;
  int op;
  if (d->editing && d->osel && obj_rect(d, d->osel, &op, &q) && op == page && (v->handle = handle_at(d, &q, x, y)) >= 0) {
    v->drag = DR_SIZE;
    v->g0 = v->g1 = d->osel->g;
    v->ow = q.w; v->oh = q.h;
    return TRUE;
  }
  if (d->editing && n == 1 && border_at(d, cx, cy, &v->ct, &v->cb)) { v->drag = DR_COL; return TRUE; }
  gboolean in_h = y < pg->top - 2 && y >= 0, in_f = y > pg->bottom + 2 && y <= pg->h;
  if (d->editing && (in_h || in_f) && (n == 2 || rg == WB_HEADER || rg == WB_FOOTER)) {
    WPart *p = wp_edit_part(d, pg, in_f);
    d->act_page = page;
    if (d->dirty_line < G_MAXINT) wv_sync(d);
    d->act_page = MIN(page, (int)d->pages->len - 1);
    rg = in_f ? WB_FOOTER : WB_HEADER;
    if (root_of(d->act, NULL) != p->flow) wv_set_flow(d, p->flow);
    if (n == 2) n = 1;
  } else if (rg == WB_HEADER || rg == WB_FOOTER) { wv_set_flow(d, d->body); rg = WB_BODY; }
  else {
    rg = WB_BODY;
    for (guint i = 0; i < pg->notes->len; i++) {
      WNoteV *nv = &g_array_index(pg->notes, WNoteV, i);
      if (x >= nv->x - 12 && x <= nv->x + nv->w + 12 && y >= nv->y - 3 && y <= nv->y + nv->to - nv->from + 3) rg = WB_NOTE;
    }
  }
  pg = d->pages->pdata[MIN(page, (int)d->pages->len - 1)];
  memset(&q, 0, sizeof q);
  q.px = x; q.py = y;
  if (d->editing && each_obj(d, pg, obj_is, &q)) {
    gboolean text = FALSE, edge = fmin(fmin(q.px - q.x, q.x + q.w - q.px), fmin(q.py - q.y, q.y + q.h - q.py)) < 6 / scale_of(d);
    for (guint i = 0; q.o->shapes && i < q.o->shapes->len; i++) if (((WShape *)q.o->shapes->pdata[i])->flow) text = TRUE;
    GtkTextBuffer *ob;
    GtkTextIter oi;
    if ((!text || edge) && wo_where(q.o, &ob, &oi) && region_of(d, wf_of(ob)) == rg && (!q.o->behind || n == 2)) {
      int off = gtk_text_iter_get_offset(&oi);
      wv_set_flow(d, wf_of(ob));
      select_range(d, wf_of(ob), off, off);
      d->osel = q.o;
      v->g0 = v->g1 = q.o->g;
      v->ow = q.w; v->oh = q.h;
      v->drag = DR_MOVE;
      gtk_widget_queue_draw(d->view);
      return TRUE;
    }
  }
  Hit h;
  if (!hit(d, cx, cy, rg, &h)) return FALSE;
  if (n >= 2) {
    int a = h.off, b = h.off;
    if (n == 2) word_at(d, h.f, h.off, &a, &b); else para_at(h.f, h.off, &a, &b);
    place(d, h.f, a, FALSE);
    select_range(d, h.f, a, b);
    v->from = h.f; v->from_off = a;
    return TRUE;
  }
  if (shift && d->act) {
    GtkTextIter b;
    gtk_text_buffer_get_iter_at_mark(d->act->b, &b, gtk_text_buffer_get_selection_bound(d->act->b));
    v->from = d->act;
    v->from_off = gtk_text_iter_get_offset(&b);
    select_between(d, v->from, v->from_off, h.f, h.off);
  } else {
    place(d, h.f, h.off, FALSE);
    d->line_end = h.line_end;
    v->from = h.f;
    v->from_off = h.off;
  }
  v->drag = DR_TEXT;
  blink_reset(v);
  return TRUE;
}

gboolean wv_drag(WDoc *d, double cx, double cy) {
  WView *v = V(d);
  if (v->drag == DR_NONE) return FALSE;
  v->lx = cx;
  v->ly = cy;
  if (fabs(cx - v->px0) + fabs(cy - v->py0) > 3) v->moved = TRUE;
  if (!v->moved) return TRUE;
  if (v->drag == DR_TEXT) {
    Hit h;
    if (hit(d, cx, cy, region_of(d, v->from), &h)) select_between(d, v->from, v->from_off, h.f, h.off);
  } else if (v->drag == DR_SIZE) {
    double hx = HX[v->handle], hy = HY[v->handle], dx = cx - v->px0, dy = cy - v->py0;
    double nw = MAX(8, v->ow + (hx == 0 ? -dx : hx == 1 ? dx : 0)), nh = MAX(8, v->oh + (hy == 0 ? -dy : hy == 1 ? dy : 0));
    if (hx != .5 && hy != .5) {
      double k = MAX(nw / v->ow, nh / v->oh);
      nw = v->ow * k; nh = v->oh * k;
    }
    v->g1 = v->g0;
    v->g1.cx = (int)(nw * 9525);
    v->g1.cy = (int)(nh * 9525);
    if (d->osel->floating) {
      if (hx == 0 && !v->g0.al_h) v->g1.fx = v->g0.fx - (v->g1.cx - v->g0.cx);
      if (hy == 0 && !v->g0.al_v) v->g1.fy = v->g0.fy - (v->g1.cy - v->g0.cy);
    }
  }
  gtk_widget_queue_draw(d->view);
  return TRUE;
}

void wv_drop(WDoc *d) {
  WView *v = V(d);
  Drag dr = v->drag;
  v->drag = DR_NONE;
  if (v->autoscroll) { g_source_remove(v->autoscroll); v->autoscroll = 0; }
  if (!v->moved) return;
  WObj *o = d->osel;
  if (dr == DR_SIZE && o) wu_geom(d, o, &v->g1);
  else if (dr == DR_COL) wtab_set_col(d, v->ct, v->cb, v->lx - v->px0);
  else if (dr == DR_MOVE && o && !o->floating) {
    Hit h;
    GtkTextBuffer *b;
    GtkTextIter it;
    if (wo_where(o, &b, &it) && hit(d, v->lx, v->ly, region_of(d, wf_of(b)), &h)) we_move_obj(d, o, h.f, h.off);
  } else if (dr == DR_MOVE && o) {
    WGeom g = v->g0;
    int page;
    ObjQ q;
    if (!obj_rect(d, o, &page, &q)) return;
    double dx = v->lx - v->px0, dy = v->ly - v->py0;
    WPage *pg = d->pages->pdata[page];
    if (g.al_h) { g.al_h = 0; g.rel_h = WREL_PAGE; g.fx = (int)(q.x * 9525); }
    if (g.al_v) { g.al_v = 0; g.rel_v = WREL_PAGE; g.fy = (int)(q.y * 9525); }
    g.fx += (int)(dx * 9525);
    if (g.rel_v == WREL_PARA || g.rel_v == WREL_LINE) dy = CLAMP(dy, -q.y, pg->h - q.h - q.y);
    g.fy += (int)(dy * 9525);
    wu_geom(d, o, &g);
  }
  gtk_widget_queue_draw(d->view);
}

static gboolean autoscroll(gpointer p) {
  WView *v = p;
  int H = gtk_widget_get_allocated_height(GTK_WIDGET(v));
  double s = scale_of(v->d), y = v->ly * s - gtk_adjustment_get_value(v->va), by = y < 0 ? y : y > H ? y - H : 0;
  if (!by || v->drag == DR_NONE) { v->autoscroll = 0; return G_SOURCE_REMOVE; }
  double before = gtk_adjustment_get_value(v->va);
  gtk_adjustment_set_value(v->va, before + CLAMP(by * 0.5, -60, 60));
  wv_drag(v->d, v->lx, v->ly + (gtk_adjustment_get_value(v->va) - before) / s);
  return G_SOURCE_CONTINUE;
}

static void card_close(WView *v) { if (v->card) gtk_popover_popdown(GTK_POPOVER(v->card)); }

static gboolean wview_press(GtkWidget *w, GdkEventButton *e) {
  WView *v = (WView *)w;
  gtk_widget_grab_focus(w);
  card_close(v);
  double cx, cy;
  to_canvas(v, e->x, e->y, &cx, &cy);
  int n = e->type == GDK_2BUTTON_PRESS ? 2 : e->type == GDK_3BUTTON_PRESS ? 3 : 1;
  if (e->button == 1) {
    Bubble b;
    if (v->im) gtk_im_context_reset(v->im);
    if (n == 1 && bubble_at(v->d, cx, cy, FALSE, &b)) { comment_show(v->d, &b); return TRUE; }
    return wv_click(v->d, cx, cy, n, (e->state & GDK_SHIFT_MASK) != 0);
  }
  if (e->button == 3 && n == 1) {
    WDoc *d = v->d;
    GtkTextIter a, b;
    Hit h;
    gboolean keep = d->csel.t != NULL;
    if (d->act && gtk_text_buffer_get_selection_bounds(d->act->b, &a, &b) && hit(d, cx, cy, region_of(d, d->act), &h) && h.f == d->act &&
        h.off >= gtk_text_iter_get_offset(&a) && h.off <= gtk_text_iter_get_offset(&b)) keep = TRUE;
    if (!keep) { wv_click(d, cx, cy, 1, FALSE); v->drag = DR_NONE; }
    GdkRectangle r = {(int)e->x, (int)e->y, 1, 1};
    wv_table_menu(d, w, &r);
    return TRUE;
  }
  return FALSE;
}

static gboolean wview_release(GtkWidget *w, GdkEventButton *e) {
  WView *v = (WView *)w;
  WDoc *d = v->d;
  if (e->button != 1) return FALSE;
  gboolean click = !v->moved && v->clicks == 1;
  wv_drop(d);
  if (click && d->editing && !(e->state & GDK_CONTROL_MASK)) wv_card(d, TRUE);
  if (click && (!d->editing || (e->state & GDK_CONTROL_MASK))) {
    double cx, cy;
    to_canvas(v, e->x, e->y, &cx, &cy);
    const char *u = link_at(d, cx, cy);
    Bubble b;
    if (u) open_url(d, u);
    else if (!d->editing && bubble_at(d, cx, cy, TRUE, &b)) comment_show(d, &b);
  }
  return TRUE;
}

static void set_cursor(WView *v, const char *name) {
  GdkWindow *win = gtk_widget_get_window(GTK_WIDGET(v));
  if (!win || g_object_get_data(G_OBJECT(v), "od-cur") == name) return;
  g_object_set_data(G_OBJECT(v), "od-cur", (gpointer)name);
  GdkCursor *c = gdk_cursor_new_from_name(gtk_widget_get_display(GTK_WIDGET(v)), name);
  gdk_window_set_cursor(win, c);
  if (c) g_object_unref(c);
}

static gboolean wview_motion(GtkWidget *w, GdkEventMotion *e) {
  WView *v = (WView *)w;
  WDoc *d = v->d;
  double cx, cy;
  to_canvas(v, e->x, e->y, &cx, &cy);
  if (v->drag != DR_NONE) {
    if (!(e->state & GDK_BUTTON1_MASK)) { wv_drop(d); return TRUE; }
    wv_drag(d, cx, cy);
    if ((e->y < 0 || e->y > gtk_widget_get_allocated_height(w)) && !v->autoscroll) v->autoscroll = g_timeout_add(30, autoscroll, v);
    return TRUE;
  }
  if (!d->pages->len || d->dirty_line < G_MAXINT) return FALSE;
  static const char *hc[] = {"nwse-resize", "ns-resize", "nesw-resize", "ew-resize", "nwse-resize", "ns-resize", "nesw-resize", "ew-resize"};
  const char *cur = "default";
  Bubble bb;
  int page = wp_page_at(d, cy), op, hd;
  WPage *pg = d->pages->pdata[page];
  gboolean paper = cx >= pg->x && cx <= pg->x + pg->w && cy >= pg->y && cy <= pg->y + pg->h;
  WTable *t;
  int col;
  ObjQ q;
  if (d->editing && d->osel && obj_rect(d, d->osel, &op, &q) && op == page && (hd = handle_at(d, &q, cx - pg->x, cy - pg->y)) >= 0) cur = hc[hd];
  else if (bubble_at(d, cx, cy, FALSE, &bb)) cur = "pointer";
  else if (border_at(d, cx, cy, &t, &col)) cur = "col-resize";
  else if (paper) {
    if ((!d->editing || (e->state & GDK_CONTROL_MASK)) && link_at(d, cx, cy)) cur = "pointer";
    else cur = "text";
  }
  set_cursor(v, cur);
  return FALSE;
}

static gboolean wview_scroll(GtkWidget *w, GdkEventScroll *e) {
  WDoc *d = ((WView *)w)->d;
  if (!(e->state & GDK_CONTROL_MASK)) return FALSE;
  double dy = e->direction == GDK_SCROLL_UP ? -1 : e->direction == GDK_SCROLL_DOWN ? 1 : e->direction == GDK_SCROLL_SMOOTH ? e->delta_y : 0;
  if (dy) wv_set_zoom(d, d->zoom * pow(1.1, -CLAMP(dy, -3, 3)));
  return TRUE;
}

typedef struct { WDoc *d; int op; const char *hex; } MenuCmd;

static WSel menu_sel(WDoc *d) {
  if (d->csel.t) return d->csel;
  WSel s = {0};
  for (WFlow *f = d->act; f; ) {
    if (f->cell && f->cell->table) { WCell *c = f->cell; return (WSel){c->table, c->row, c->col, c->row + c->rowspan - 1, c->col + c->span - 1}; }
    GtkTextIter it;
    f = wf_parent(f, &it);
  }
  return s;
}

static void menu_do(GtkWidget *w, MenuCmd *c) {
  WDoc *d = c->d;
  if (c->op >= 0 && c->op < 100) wtab_do(d, menu_sel(d), c->op);
  else if (c->op == 100) we_copy(d, TRUE);
  else if (c->op == 101) we_copy(d, FALSE);
  else if (c->op == 102) we_paste(d);
  else if (c->op == 103) we_insert_note(d, FALSE);
  else if (c->op == 104) we_insert_note(d, TRUE);
  else if (c->op == 105) wtab_shade(d, menu_sel(d), c->hex);
  else if (c->op == 106) { if (d->osel) we_delete_obj(d, d->osel); }
  else if (c->op == 107) we_insert_link(d);
  else if (c->op == 108) wc_add(d);
  else if (c->op == 114 || c->op == 115) wr_next(d, c->op == 114 ? 1 : -1);
  else if (c->op >= 110 && c->op <= 113) { wr_resolve(d, c->op & 1 ? WR_REJECT : WR_ACCEPT, c->op >= 112); card_close(V(d)); }
  else if (c->op == 116 || c->op == 117) { wr_show(d, WR_VIEW_ALL); wr_set(d, c->op == 117); }
  else if (c->op >= 120 && c->op <= 122) wr_show(d, c->op - 120);
  if (c->op == 114 || c->op == 115) wv_card(d, FALSE);
  if (c->op == 105 && V(d)->menu) gtk_popover_popdown(GTK_POPOVER(V(d)->menu));
  gtk_widget_grab_focus(d->view);
}

static void row_add(WDoc *d, GtkWidget *pop, const char *icon, const char *label, const char *accel, int op) {
  MenuCmd *c = g_new0(MenuCmd, 1);
  c->d = d;
  c->op = op;
  GtkWidget *r = od_menu_row_new(icon, label, accel);
  g_object_set_data_full(G_OBJECT(r), "od-cmd", c, g_free);
  od_popover_add_row(pop, r, G_CALLBACK(menu_do), c);
}

static void info_add(GtkWidget *pop, const char *a, const char *b) {
  GtkWidget *l = gtk_label_new(NULL);
  char *m = b ? g_markup_printf_escaped("%s\n<span size=\"small\" alpha=\"60%%\">%s</span>", a, b) : g_markup_escape_text(a, -1);
  gtk_label_set_markup(GTK_LABEL(l), m);
  g_free(m);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(l), 40);
  g_object_set(l, "margin-start", 12, "margin-end", 12, "margin-top", 6, "margin-bottom", 6, NULL);
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), l, FALSE, FALSE, 0);
}

static gboolean swatch_draw(GtkWidget *w, cairo_t *cr, const char *hex) {
  double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), r = MIN(W, H) / 2 - 2;
  gboolean over = (gtk_widget_get_state_flags(w) & GTK_STATE_FLAG_PRELIGHT) != 0;
  cairo_arc(cr, W / 2, H / 2, r, 0, 2 * G_PI);
  if (hex) {
    unsigned v = strtoul(hex, NULL, 16);
    cairo_set_source_rgb(cr, ((v >> 16) & 255) / 255.0, ((v >> 8) & 255) / 255.0, (v & 255) / 255.0);
    cairo_fill_preserve(cr);
  }
  od_src(cr, 1, over ? 1 : 0.28);
  cairo_set_line_width(cr, over ? 2 : 1);
  cairo_stroke(cr);
  if (!hex) {
    cairo_move_to(cr, W / 2 - r * .7, H / 2 + r * .7);
    cairo_line_to(cr, W / 2 + r * .7, H / 2 - r * .7);
    cairo_set_source_rgb(cr, 1, 0.15, 0.25);
    cairo_stroke(cr);
  }
  return TRUE;
}

static gboolean menu_gone(gpointer w) { gtk_widget_destroy(w); return G_SOURCE_REMOVE; }
static void menu_closed(GtkWidget *w, WView *v) {
  if (v->menu == w) v->menu = NULL;
  g_idle_add(menu_gone, w);
}

static void card_closed(GtkWidget *w, WView *v) {
  if (v->card == w) v->card = NULL;
  g_idle_add(menu_gone, w);
}

void wv_card(WDoc *d, gboolean click) {
  WView *v = V(d);
  card_close(v);
  if (!d->editing || d->rev_view || (click && wr_at_para(d))) return;
  int page;
  GdkRectangle r;
  char *when = NULL, *who = wr_at(d, &when);
  const char *hex = who ? wr_color_at(d) : NULL;
  wv_sync(d);
  if (who && caret_rect(d, &page, &r)) {
    WPage *pg = d->pages->pdata[page];
    double s = scale_of(d);
    GtkWidget *pop = v->card = od_popover_new(GTK_WIDGET(v)), *l = gtk_label_new(NULL), *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_popover_set_modal(GTK_POPOVER(pop), FALSE);
    gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_BOTTOM);
    GdkRectangle at = {(int)(off_x(v) + (pg->x + r.x) * s), (int)((pg->y + r.y) * s - gtk_adjustment_get_value(v->va)), 1, (int)(r.height * s) + 2};
    gtk_popover_set_pointing_to(GTK_POPOVER(pop), &at);
    char *m = g_markup_printf_escaped("<span foreground=\"#%s\">\xe2\x97\x8f</span>  <b>%s</b>%s%s", hex ? hex : "808080", who, when ? "\n" : "", when ? when : "");
    gtk_label_set_markup(GTK_LABEL(l), m);
    g_free(m);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 40);
    g_object_set(l, "margin", 8, NULL);
    gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), l, FALSE, FALSE, 0);
    for (int i = 0; i < 2; i++) {
      GtkWidget *b = od_button_new_with_label(i ? "x" : "check", i ? _("Отклонить") : _("Принять"));
      MenuCmd *c = g_new0(MenuCmd, 1);
      c->d = d;
      c->op = 110 + i;
      gtk_widget_set_can_focus(b, FALSE);
      gtk_style_context_add_class(gtk_widget_get_style_context(od_button_get_icon(b)), i ? "od-red" : "od-green");
      g_object_set_data_full(G_OBJECT(b), "od-cmd", c, g_free);
      g_signal_connect(b, "clicked", G_CALLBACK(menu_do), c);
      gtk_box_pack_start(GTK_BOX(row), b, TRUE, TRUE, 0);
    }
    gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), row, FALSE, FALSE, 0);
    g_signal_connect(pop, "closed", G_CALLBACK(card_closed), v);
    gtk_widget_show_all(od_popover_box(pop));
    gtk_popover_popup(GTK_POPOVER(pop));
  }
  g_free(who);
  g_free(when);
}

static void pick_add(WDoc *d, GtkWidget *pop, const char *icon, const char *label, const char *accel, int op, gboolean on) {
  row_add(d, pop, icon, label, accel, op);
  if (!on) return;
  GList *k = gtk_container_get_children(GTK_CONTAINER(od_popover_box(pop)));
  if (k) gtk_style_context_add_class(gtk_widget_get_style_context(g_list_last(k)->data), "od-current");
  g_list_free(k);
}

void wv_review_menu(WDoc *d, GtkWidget *rel) {
  WView *v = V(d);
  if (v->menu) gtk_popover_popdown(GTK_POPOVER(v->menu));
  GtkWidget *pop = od_popover_new(rel);
  v->menu = pop;
  gboolean any = d->rev_view || wr_count(d) > 0;
  pick_add(d, pop, "pencil", _("Правка"), NULL, 116, !d->track);
  pick_add(d, pop, "writing", _("Предложения"), "Ctrl+Shift+E", 117, d->track);
  od_popover_add_separator(pop);
  if (any) {
    pick_add(d, pop, "eye", _("С правками"), NULL, 120, d->rev_view == WR_VIEW_ALL);
    pick_add(d, pop, "file-text", _("Итоговый"), NULL, 121, d->rev_view == WR_VIEW_FINAL);
    pick_add(d, pop, "history", _("Исходный"), NULL, 122, d->rev_view == WR_VIEW_ORIGINAL);
    od_popover_add_separator(pop);
  }
  if (any && !d->rev_view) {
    row_add(d, pop, "arrow-down", _("Следующее изменение"), NULL, 114);
    row_add(d, pop, "arrow-up", _("Предыдущее изменение"), NULL, 115);
    od_popover_add_separator(pop);
    row_add(d, pop, "checks", _("Принять все изменения"), NULL, 112);
    row_add(d, pop, "x", _("Отклонить все изменения"), NULL, 113);
    if (wc_can_add(d)) od_popover_add_separator(pop);
  }
  if (wc_can_add(d)) row_add(d, pop, "message-circle", _("Комментарий"), "Ctrl+Alt+M", 108);
  g_signal_connect(pop, "closed", G_CALLBACK(menu_closed), v);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
}

void wv_table_menu(WDoc *d, GtkWidget *rel, GdkRectangle *at) {
  WView *v = V(d);
  if (v->menu) gtk_popover_popdown(GTK_POPOVER(v->menu));
  GtkWidget *pop = od_popover_new(rel);
  v->menu = pop;
  if (at) gtk_popover_set_pointing_to(GTK_POPOVER(pop), at);
  WSel s = menu_sel(d);
  gboolean edit = we_can(d), table = s.t && edit && !s.t->readonly;
  GtkTextIter a, b;
  gboolean sel = d->act && (gtk_text_buffer_get_selection_bounds(d->act->b, &a, &b) || d->csel.t);
  if (at) {
    if (edit && !sel && !d->osel) wq_menu(d, pop);
    char *when = NULL, *who = wr_at(d, &when);
    if (who) {
      info_add(pop, who, when);
      if (edit) {
        row_add(d, pop, "check", _("Принять изменение"), NULL, 110);
        row_add(d, pop, "x", _("Отклонить изменение"), NULL, 111);
      }
      if (edit || sel) od_popover_add_separator(pop);
    }
    g_free(who);
    g_free(when);
    if (edit && sel) row_add(d, pop, "cut", _("Вырезать"), "Ctrl+X", 100);
    if (sel) row_add(d, pop, "copy", _("Копировать"), "Ctrl+C", 101);
    if (edit) row_add(d, pop, "clipboard", _("Вставить"), "Ctrl+V", 102);
    if (d->osel && edit) row_add(d, pop, "trash", _("Удалить объект"), NULL, 106);
    else if (edit && region_of(d, d->act) == WB_BODY) {
      od_popover_add_separator(pop);
      row_add(d, pop, "link", _("Ссылка"), "Ctrl+K", 107);
      row_add(d, pop, "superscript", _("Сноска"), "Ctrl+Alt+F", 103);
      row_add(d, pop, "note", _("Концевая сноска"), "Ctrl+Alt+D", 104);
      if (wc_can_add(d)) row_add(d, pop, "message-circle", _("Комментарий"), "Ctrl+Alt+M", 108);
    }
    if (table) od_popover_add_separator(pop);
  }
  if (table && !d->osel) {
    row_add(d, pop, "row-insert-top", _("Вставить строку выше"), NULL, WT_ROW_ABOVE);
    row_add(d, pop, "row-insert-bottom", _("Вставить строку ниже"), NULL, WT_ROW_BELOW);
    row_add(d, pop, "column-insert-left", _("Вставить столбец слева"), NULL, WT_COL_LEFT);
    row_add(d, pop, "column-insert-right", _("Вставить столбец справа"), NULL, WT_COL_RIGHT);
    od_popover_add_separator(pop);
    if (wtab_can(d, &s, WT_MERGE)) row_add(d, pop, "arrow-merge", _("Объединить ячейки"), NULL, WT_MERGE);
    if (wtab_can(d, &s, WT_SPLIT)) row_add(d, pop, "arrows-split", _("Разделить ячейку"), NULL, WT_SPLIT);
    od_popover_add_separator(pop);
    row_add(d, pop, "row-remove", s.r1 > s.r0 ? _("Удалить строки") : _("Удалить строку"), NULL, WT_DEL_ROW);
    row_add(d, pop, "column-remove", s.c1 > s.c0 ? _("Удалить столбцы") : _("Удалить столбец"), NULL, WT_DEL_COL);
    row_add(d, pop, "trash", _("Удалить таблицу"), NULL, WT_DEL_TABLE);
    od_popover_add_separator(pop);
    static const char *cols[] = {NULL, "F3F3F3", "D9D9D9", "FFC2C8", "FFD9B8", "FFF0A3", "B8F5CE", "ADF0F5", "B8DBFF", "DDC7FF"};
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 1);
    gtk_widget_set_margin_start(box, 10);
    gtk_widget_set_margin_end(box, 10);
    gtk_widget_set_margin_top(box, 4);
    gtk_widget_set_margin_bottom(box, 4);
    for (guint i = 0; i < G_N_ELEMENTS(cols); i++) {
      GtkWidget *bt = gtk_button_new();
      gtk_widget_set_size_request(bt, 23, 23);
      gtk_widget_set_can_focus(bt, FALSE);
      g_signal_connect(bt, "draw", G_CALLBACK(swatch_draw), (gpointer)cols[i]);
      MenuCmd *c = g_new0(MenuCmd, 1);
      c->d = d; c->op = 105; c->hex = cols[i];
      g_object_set_data_full(G_OBJECT(bt), "od-cmd", c, g_free);
      g_signal_connect(bt, "clicked", G_CALLBACK(menu_do), c);
      gtk_box_pack_start(GTK_BOX(box), bt, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), box, FALSE, FALSE, 0);
  }
  g_signal_connect(pop, "closed", G_CALLBACK(menu_closed), v);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
}

static gboolean leave_cell(WDoc *d, WFlow *f, int dir, WFlow **nf, int *off) {
  GtkTextIter it;
  WFlow *up = wf_parent(f, &it);
  if (!up) return FALSE;
  if (f->cell) {
    WTable *t = f->cell->table;
    GPtrArray *all = g_ptr_array_new();
    for (guint r = 0; r < t->rows->len; r++) {
      WRow *row = t->rows->pdata[r];
      for (guint k = 0; k < row->cells->len; k++) if (((WCell *)row->cells->pdata[k])->vmerge != 2) g_ptr_array_add(all, row->cells->pdata[k]);
    }
    guint i = 0;
    g_ptr_array_find(all, f->cell, &i);
    int n = (int)i + dir;
    WCell *c = n >= 0 && n < (int)all->len ? all->pdata[n] : NULL;
    g_ptr_array_unref(all);
    if (c) { *nf = c->flow; *off = dir > 0 ? 0 : gtk_text_buffer_get_char_count(c->flow->b) - 1; return TRUE; }
  }
  *nf = up;
  if (f->cell) {
    if (dir > 0) gtk_text_iter_forward_line(&it);
    else if (!gtk_text_iter_backward_char(&it)) return FALSE;
  }
  *off = gtk_text_iter_get_offset(&it);
  return TRUE;
}

static void skip_hidden(GtkTextIter *it, int dir) {
  while (TRUE) {
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(it));
    gboolean hid = o && (o->type == WO_LABEL || (wo_invisible(o) && o->type != WO_PB));
    if (!hid) return;
    if (dir > 0) { if (!gtk_text_iter_forward_char(it)) return; }
    else {
      if (o->type == WO_LABEL && gtk_text_iter_starts_line(it)) {
        if (!gtk_text_iter_backward_char(it)) { gtk_text_iter_forward_char(it); return; }
        return;
      }
      if (!gtk_text_iter_backward_char(it)) return;
    }
  }
}

static void move_h(WDoc *d, int dir, gboolean word, gboolean extend) {
  WFlow *f = d->act;
  GtkTextIter a, b, it;
  gboolean sel = gtk_text_buffer_get_selection_bounds(f->b, &a, &b);
  if (sel && !extend) { place(d, f, gtk_text_iter_get_offset(dir > 0 ? &b : &a), FALSE); return; }
  int last = gtk_text_buffer_get_char_count(f->b) - 1;
  gtk_text_buffer_get_iter_at_offset(f->b, &it, cursor_off(f->b));
  int from = gtk_text_iter_get_offset(&it);
  if (word) { if (dir > 0) gtk_text_iter_forward_word_end(&it); else gtk_text_iter_backward_word_start(&it); }
  else if (dir > 0) { skip_hidden(&it, 1); gtk_text_iter_forward_cursor_position(&it); }
  else gtk_text_iter_backward_cursor_position(&it);
  skip_hidden(&it, dir);
  if (extend) skip_hidden(&it, dir);
  int off = gtk_text_iter_get_offset(&it);
  if (off > last || off == from) {
    WFlow *nf;
    int no;
    if (extend || (dir > 0 && off <= last && off != from)) { place(d, f, MIN(off, last), extend); return; }
    if (leave_cell(d, f, dir, &nf, &no)) { f = nf; off = no; gtk_text_buffer_get_iter_at_offset(f->b, &it, off); }
    else { place(d, f, MIN(off, last), FALSE); return; }
  }
  if (!extend) {
    for (int guard = 0; guard < 8; guard++) {
      GtkTextIter ls = it;
      gtk_text_iter_set_line_offset(&ls, 0);
      WObj *o = wo_of(gtk_text_iter_get_child_anchor(&ls));
      if (!o || !o->table || !o->table->rows->len) break;
      WTable *t = o->table;
      WRow *r = dir > 0 ? t->rows->pdata[0] : g_ptr_array_index(t->rows, t->rows->len - 1);
      WCell *c = wtab_at(t, dir > 0 ? 0 : (int)t->rows->len - 1, dir > 0 ? r->before : wtab_ncols(t) - 1);
      if (!c && r->cells->len) c = dir > 0 ? r->cells->pdata[0] : g_ptr_array_index(r->cells, r->cells->len - 1);
      if (!c) break;
      f = c->flow;
      gtk_text_buffer_get_iter_at_offset(f->b, &it, dir > 0 ? 0 : gtk_text_buffer_get_char_count(f->b) - 1);
    }
    off = gtk_text_iter_get_offset(&it);
  }
  place(d, f, off, extend);
}

static gboolean move_v(WDoc *d, int dir, gboolean extend) {
  WView *v = V(d);
  int page;
  GdkRectangle r;
  if (!caret_rect(d, &page, &r)) return FALSE;
  WPage *pg = d->pages->pdata[page];
  double gx = v->goal_x >= 0 ? v->goal_x : pg->x + r.x, y = dir > 0 ? r.y + r.height : r.y;
  WBoxKind rg = region_of(d, d->act);
  WFlow *best = NULL;
  int boff = 0;
  gboolean bend = FALSE;
  for (int p = page; p >= 0 && p < (int)d->pages->len && !best; p += dir) {
    if (p != page && (rg == WB_HEADER || rg == WB_FOOTER || rg == WB_NOTE)) break;
    WPage *q = d->pages->pdata[p];
    wp_views(d, q);
    double from = p == page ? y : dir > 0 ? -1e9 : 1e9, bd = 1e12;
    WPV *bv = NULL;
    int bl = 0;
    for (guint i = 0; i < q->pvs->len; i++) {
      WPV *w = &g_array_index(q->pvs, WPV, i);
      if (w->tf || g_array_index(q->boxes, WBox, box_root(q, w->box)).kind != rg || (extend && w->f != d->act)) continue;
      WBox *b = &g_array_index(q->boxes, WBox, w->box);
      double side = gx - q->x < b->x ? b->x - gx + q->x : gx - q->x > b->x + b->w ? gx - q->x - b->x - b->w : 0;
      WPar *pr = w->f->pars->pdata[w->par];
      for (int l = w->l0; l < MIN(w->l1, pr->n); l++) {
        double ty = w->y + pr->l[l].y - pr->l[w->l0].y, by = ty + pr->l[l].h, mid = (ty + by) / 2;
        double dist = dir > 0 ? mid - from : from - mid;
        if (p == page ? dist <= 1 : FALSE) continue;
        if (p != page) dist = dir > 0 ? mid : 1e6 - mid;
        dist += side * 50;
        if (dist < bd) { bd = dist; bv = w; bl = l; }
      }
    }
    if (bv) {
      best = bv->f;
      boff = wf_hit(bv->f, bv->par, bl, gx - q->x - bv->x);
      GtkTextIter it;
      gtk_text_buffer_get_iter_at_offset(best->b, &it, boff);
      int lo; double cx;
      bend = wf_caret(best, bv->par, gtk_text_iter_get_line_offset(&it), FALSE, &lo, &cx) && lo > bl;
    }
  }
  if (!best) { place(d, d->act, dir > 0 ? G_MAXINT / 2 : 0, extend); return TRUE; }
  place(d, best, boff, extend);
  d->line_end = bend;
  v->goal_x = gx;
  return TRUE;
}

static void move_line_edge(WDoc *d, int dir, gboolean extend) {
  WFlow *f = d->act;
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(f->b, &it, cursor_off(f->b));
  int line = gtk_text_iter_get_line(&it), l;
  double x;
  if (!wf_caret(f, line, gtk_text_iter_get_line_offset(&it), d->line_end, &l, &x)) return;
  WPar *p = f->pars->pdata[line];
  if (p->table || p->brk) return;
  int off = wf_hit(f, line, l, dir < 0 ? -1e5 : 1e5);
  gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
  if (dir < 0) skip_hidden(&it, 1);
  place(d, f, gtk_text_iter_get_offset(&it), extend);
  d->line_end = dir > 0 && l + 1 < p->n;
}

static void scroll_by(WView *v, double dy) { gtk_adjustment_set_value(v->va, gtk_adjustment_get_value(v->va) + dy); }

gboolean wv_key(WDoc *d, GdkEventKey *e) {
  WView *v = V(d);
  guint mods = e->state & gtk_accelerator_get_default_mod_mask();
  gboolean ctrl = mods & GDK_CONTROL_MASK, shift = mods & GDK_SHIFT_MASK;
  if (mods & GDK_MOD1_MASK) return FALSE;
  double page = gtk_adjustment_get_page_size(v->va);
  guint k = e->keyval;
  if (!d->editing) {
    switch (k) {
    case GDK_KEY_Up: case GDK_KEY_KP_Up: scroll_by(v, -50); return TRUE;
    case GDK_KEY_Down: case GDK_KEY_KP_Down: scroll_by(v, 50); return TRUE;
    case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up: scroll_by(v, -page * .9); return TRUE;
    case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down: scroll_by(v, page * .9); return TRUE;
    case GDK_KEY_space: scroll_by(v, shift ? -page * .9 : page * .9); return TRUE;
    case GDK_KEY_Home: case GDK_KEY_KP_Home: gtk_adjustment_set_value(v->va, 0); return TRUE;
    case GDK_KEY_End: case GDK_KEY_KP_End: while (!wp_run(d, 1e12, 50000)) {} update_adj(v); gtk_adjustment_set_value(v->va, 1e12); return TRUE;
    }
    return FALSE;
  }
  wv_sync(d);
  double goal = v->goal_x;
  v->goal_x = -1;
  if (k == GDK_KEY_Escape) {
    if (d->osel || d->csel.t) { d->osel = NULL; d->csel.t = NULL; gtk_widget_queue_draw(d->view); return TRUE; }
    if (region_of(d, d->act) != WB_BODY) { wv_set_flow(d, d->body); wv_show_caret(d); return TRUE; }
    return FALSE;
  }
  gboolean end = d->line_end;
  d->line_end = FALSE;
  switch (k) {
  case GDK_KEY_Left: case GDK_KEY_KP_Left: move_h(d, -1, ctrl, shift); break;
  case GDK_KEY_Right: case GDK_KEY_KP_Right: move_h(d, 1, ctrl, shift); break;
  case GDK_KEY_Up: case GDK_KEY_KP_Up: v->goal_x = goal; d->line_end = end; move_v(d, -1, shift); break;
  case GDK_KEY_Down: case GDK_KEY_KP_Down: v->goal_x = goal; d->line_end = end; move_v(d, 1, shift); break;
  case GDK_KEY_Home: case GDK_KEY_KP_Home: if (ctrl) place(d, d->act, 0, shift); else { d->line_end = end; move_line_edge(d, -1, shift); } break;
  case GDK_KEY_End: case GDK_KEY_KP_End: if (ctrl) place(d, d->act, G_MAXINT / 2, shift); else { d->line_end = end; move_line_edge(d, 1, shift); } break;
  case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up:
  case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down: {
    int pg; GdkRectangle r; Hit h;
    double dy = (k == GDK_KEY_Page_Up || k == GDK_KEY_KP_Page_Up ? -.85 : .85) * page;
    if (!caret_rect(d, &pg, &r)) break;
    WPage *q = d->pages->pdata[pg];
    double cx = q->x + r.x, cy = q->y + r.y + r.height / 2.0 + dy / scale_of(d);
    scroll_by(v, dy);
    if (hit(d, cx, CLAMP(cy, 0, d->canvas_h), region_of(d, d->act), &h)) place(d, h.f, h.off, shift && h.f == d->act);
    break;
  }
  default: d->line_end = end; return FALSE;
  }
  wv_show_caret(d);
  blink_reset(v);
  return TRUE;
}

static gboolean wview_key(GtkWidget *w, GdkEventKey *e) {
  WView *v = (WView *)w;
  WDoc *d = v->d;
  if (!e->is_modifier) card_close(v);
  if (d->editing && d->rev_view) {
    if (!(e->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) && (g_unichar_isprint(gdk_keyval_to_unicode(e->keyval)) || e->keyval == GDK_KEY_BackSpace || e->keyval == GDK_KEY_Delete || e->keyval == GDK_KEY_Return)) {
      od_toast(w, _("Чтобы править текст, выберите вид «С правками»"));
      return TRUE;
    }
    return wv_key(d, e);
  }
  if (we_can(d) && v->im && gtk_im_context_filter_keypress(v->im, e)) { blink_reset(v); return TRUE; }
  if (d->editing && we_key(d, e)) { v->goal_x = -1; blink_reset(v); return TRUE; }
  return wv_key(d, e);
}

static gboolean wview_key_up(GtkWidget *w, GdkEventKey *e) {
  WView *v = (WView *)w;
  return we_can(v->d) && v->im && gtk_im_context_filter_keypress(v->im, e);
}

static void on_commit(GtkIMContext *im, const char *text, WView *v) {
  v->goal_x = -1;
  if (we_can(v->d)) we_type(v->d, text);
  blink_reset(v);
}

static void on_preedit(GtkIMContext *im, WView *v) {
  g_free(v->preedit);
  gtk_im_context_get_preedit_string(im, &v->preedit, NULL, NULL);
  gtk_widget_queue_draw(GTK_WIDGET(v));
}

static gboolean wview_focus_in(GtkWidget *w, GdkEventFocus *e) {
  WView *v = (WView *)w;
  if (v->im) gtk_im_context_focus_in(v->im);
  blink_reset(v);
  return FALSE;
}

static gboolean wview_focus_out(GtkWidget *w, GdkEventFocus *e) {
  WView *v = (WView *)w;
  if (v->im) gtk_im_context_focus_out(v->im);
  blink_reset(v);
  return FALSE;
}

static void wview_realize(GtkWidget *w) {
  WView *v = (WView *)w;
  gtk_widget_set_realized(w, TRUE);
  GtkAllocation a;
  gtk_widget_get_allocation(w, &a);
  GdkWindowAttr at = {0};
  at.window_type = GDK_WINDOW_CHILD;
  at.x = a.x; at.y = a.y; at.width = a.width; at.height = a.height;
  at.wclass = GDK_INPUT_OUTPUT;
  at.visual = gtk_widget_get_visual(w);
  at.event_mask = gtk_widget_get_events(w) | GDK_EXPOSURE_MASK | GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
                  GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_KEY_PRESS_MASK | GDK_KEY_RELEASE_MASK | GDK_FOCUS_CHANGE_MASK | GDK_TOUCH_MASK;
  GdkWindow *win = gdk_window_new(gtk_widget_get_parent_window(w), &at, GDK_WA_X | GDK_WA_Y | GDK_WA_VISUAL);
  gtk_widget_set_window(w, win);
  gtk_widget_register_window(w, win);
  v->im = gtk_im_multicontext_new();
  g_signal_connect(v->im, "commit", G_CALLBACK(on_commit), v);
  g_signal_connect(v->im, "preedit-changed", G_CALLBACK(on_preedit), v);
  gtk_im_context_set_client_window(v->im, win);
}

static void wview_unrealize(GtkWidget *w) {
  WView *v = (WView *)w;
  if (v->im) {
    g_signal_handlers_disconnect_by_data(v->im, v);
    gtk_im_context_set_client_window(v->im, NULL);
    g_clear_object(&v->im);
  }
  GTK_WIDGET_CLASS(wview_parent_class)->unrealize(w);
}

double wv_fit_zoom(WDoc *d) {
  int W = gtk_widget_get_allocated_width(d->view) - d->inset;
  return W <= 1 || d->canvas_w <= 0 ? 1.0 : CLAMP((W - 2.0 * GAP) / (d->canvas_w * d->dpi / 96), 0.25, 4.0);
}

void wv_set_inset(WDoc *d, int end) {
  if (d->inset == end) return;
  d->inset = end;
  gtk_widget_queue_resize(d->view);
  gtk_widget_queue_draw(d->view);
}

static void fit_view(WView *v) {
  WDoc *d = v->d;
  if (d->zoom_auto && gtk_widget_get_allocated_width(GTK_WIDGET(v)) > 1) {
    double z = MIN(1.0, wv_fit_zoom(d));
    if (fabs(z - d->zoom) > 0.004) {
      double s = scale_of(d), y = gtk_adjustment_get_value(v->va) / s;
      d->zoom = z;
      update_adj(v);
      gtk_adjustment_set_value(v->va, y * scale_of(d));
    }
  }
  update_adj(v);
}
static gboolean fit_later(gpointer p) { WView *v = p; v->fit = 0; if (v->d && v->va) fit_view(v); return G_SOURCE_REMOVE; }

static void wview_allocate(GtkWidget *w, GtkAllocation *a) {
  WView *v = (WView *)w;
  WDoc *d = v->d;
  gboolean same = a->width == gtk_widget_get_allocated_width(w) && a->height == gtk_widget_get_allocated_height(w);
  gtk_widget_set_allocation(w, a);
  if (gtk_widget_get_realized(w)) gdk_window_move_resize(gtk_widget_get_window(w), a->x, a->y, a->width, a->height);
  if (!same) fit_view(v);
  else if (!v->fit) v->fit = g_idle_add_full(GTK_PRIORITY_RESIZE - 1, fit_later, v, NULL);
  if (d->pg_st || d->dirty_line < G_MAXINT) wv_queue(d);
}

static void pref(GtkWidget *w, int *min, int *nat) { *min = 1; *nat = 400; }

static void adj_changed(GtkAdjustment *a, WView *v) {
  card_close(v);
  gtk_widget_queue_draw(GTK_WIDGET(v));
  if (v->d->pg_st) wv_queue(v->d);
  if (v->d->od) {
    int p = wv_cur_page(v->d), was = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(v), "od-page"));
    if (p + 1 != was) { g_object_set_data(G_OBJECT(v), "od-page", GINT_TO_POINTER(p + 1)); od_doc_changed(v->d->od); }
  }
}

static void set_adj(WView *v, GtkAdjustment **slot, GtkAdjustment *a) {
  if (*slot == a && a) return;
  if (*slot) { g_signal_handlers_disconnect_by_data(*slot, v); g_object_unref(*slot); }
  if (!a) a = gtk_adjustment_new(0, 0, 0, 0, 0, 0);
  *slot = g_object_ref_sink(a);
  g_signal_connect(a, "value-changed", G_CALLBACK(adj_changed), v);
  if (v->va && v->ha && v->d) update_adj(v);
}

static void wview_set(GObject *o, guint id, const GValue *val, GParamSpec *ps) {
  WView *v = (WView *)o;
  if (id == P_HADJ) set_adj(v, &v->ha, g_value_get_object(val));
  else if (id == P_VADJ) set_adj(v, &v->va, g_value_get_object(val));
  else if (id == P_HPOL) v->hp = g_value_get_enum(val);
  else if (id == P_VPOL) v->vp = g_value_get_enum(val);
}

static void wview_get(GObject *o, guint id, GValue *val, GParamSpec *ps) {
  WView *v = (WView *)o;
  if (id == P_HADJ) g_value_set_object(val, v->ha);
  else if (id == P_VADJ) g_value_set_object(val, v->va);
  else if (id == P_HPOL) g_value_set_enum(val, v->hp);
  else if (id == P_VPOL) g_value_set_enum(val, v->vp);
}

static void stop_timers(WView *v) {
  if (v->idle) g_source_remove(v->idle);
  if (v->blink) g_source_remove(v->blink);
  if (v->autoscroll) g_source_remove(v->autoscroll);
  if (v->fit) g_source_remove(v->fit);
  v->idle = v->blink = v->autoscroll = v->fit = 0;
}

void wv_detach(WDoc *d) {
  WView *v = V(d);
  stop_timers(v);
  if (v->menu) gtk_popover_popdown(GTK_POPOVER(v->menu));
  v->d = NULL;
  d->view = NULL;
}

static void wview_destroy(GtkWidget *w) {
  WView *v = (WView *)w;
  stop_timers(v);
  if (v->d && v->d->view == w) v->d->view = NULL;
  for (int i = 0; i < 2; i++) {
    GtkAdjustment **a = i ? &v->va : &v->ha;
    if (*a) { g_signal_handlers_disconnect_by_data(*a, v); g_clear_object(a); }
  }
  g_clear_pointer(&v->preedit, g_free);
  GTK_WIDGET_CLASS(wview_parent_class)->destroy(w);
}

static void wview_class_init(WViewClass *k) {
  GObjectClass *o = G_OBJECT_CLASS(k);
  GtkWidgetClass *w = GTK_WIDGET_CLASS(k);
  o->set_property = wview_set;
  o->get_property = wview_get;
  w->draw = wview_draw;
  w->realize = wview_realize;
  w->unrealize = wview_unrealize;
  w->size_allocate = wview_allocate;
  w->get_preferred_width = pref;
  w->get_preferred_height = pref;
  w->button_press_event = wview_press;
  w->button_release_event = wview_release;
  w->motion_notify_event = wview_motion;
  w->scroll_event = wview_scroll;
  w->key_press_event = wview_key;
  w->key_release_event = wview_key_up;
  w->focus_in_event = wview_focus_in;
  w->focus_out_event = wview_focus_out;
  w->destroy = wview_destroy;
  g_object_class_override_property(o, P_HADJ, "hadjustment");
  g_object_class_override_property(o, P_VADJ, "vadjustment");
  g_object_class_override_property(o, P_HPOL, "hscroll-policy");
  g_object_class_override_property(o, P_VPOL, "vscroll-policy");
}

static void wview_init(WView *v) {
  gtk_widget_set_has_window(GTK_WIDGET(v), TRUE);
  gtk_widget_set_can_focus(GTK_WIDGET(v), TRUE);
  v->goal_x = -1;
  v->caret_on = TRUE;
}

void wv_set_zoom(WDoc *d, double z) {
  WView *v = V(d);
  z = CLAMP(z, 0.25, 4.0);
  d->zoom_auto = FALSE;
  if (fabs(z - d->zoom) < 0.0001) return;
  double H = gtk_widget_get_allocated_height(d->view), mid = (gtk_adjustment_get_value(v->va) + H / 2) / scale_of(d);
  gboolean top = gtk_adjustment_get_value(v->va) < 2;
  d->zoom = z;
  update_adj(v);
  gtk_adjustment_set_value(v->va, top ? 0 : mid * scale_of(d) - H / 2);
  gtk_adjustment_set_value(v->ha, (gtk_adjustment_get_upper(v->ha) - gtk_adjustment_get_page_size(v->ha)) / 2);
  gtk_widget_queue_draw(d->view);
  od_doc_changed(d->od);
}

int wv_cur_page(WDoc *d) {
  if (!d->view || !V(d)->va) return 0;
  return wp_page_at(d, (gtk_adjustment_get_value(V(d)->va) + gtk_adjustment_get_page_size(V(d)->va) * 0.4) / scale_of(d));
}

void wv_goto_page(WDoc *d, int page) {
  while (page >= (int)d->pages->len && !wp_run(d, 0, 20000)) {}
  if (!d->pages->len) return;
  page = CLAMP(page, 0, (int)d->pages->len - 1);
  update_adj(V(d));
  gtk_adjustment_set_value(V(d)->va, (((WPage *)d->pages->pdata[page])->y - 12) * scale_of(d));
}

static char *group(long n) {
  char buf[32];
  g_snprintf(buf, sizeof buf, "%ld", n);
  GString *s = g_string_new(NULL);
  int len = strlen(buf);
  for (int i = 0; i < len; i++) {
    if (i && (len - i) % 3 == 0) g_string_append(s, od_thousands_sep());
    g_string_append_c(s, buf[i]);
  }
  return g_string_free(s, FALSE);
}

static void count_line(WDoc *d, GtkTextBuffer *b, GtkTextIter *line, gpointer data) {
  WCell *c = d->has_rev && wf_of(b) ? wf_of(b)->cell : NULL;
  if (c && c->table && c->row < (int)c->table->rows->len) {
    const char *pr = ((WRow *)c->table->rows->pdata[c->row])->trpr;
    if (pr && strstr(pr, "<w:del ")) return;
  }
  long *words = data;
  WFlow *f = wf_of(b);
  if (f && f->part && !f->note) return;
  GtkTextIter e = *line;
  if (!gtk_text_iter_ends_line(&e)) gtk_text_iter_forward_to_line_end(&e);
  char *t = wr_text(d, b, line, &e);
  gboolean in = FALSE;
  for (const char *p = t; *p; p = g_utf8_next_char(p)) {
    gunichar ch = g_utf8_get_char(p);
    gboolean w = g_unichar_isalnum(ch) || ch == '\'' || ch == 0x2019 || (ch == '-' && in);
    if (w && !in) ++*words;
    in = w;
  }
  g_free(t);
}

static gboolean status_idle(gpointer data) {
  WDoc *d = data;
  d->status_id = 0;
  if (!d->view) return G_SOURCE_REMOVE;
  long words = 0, pages = d->pages->len;
  wd_walk(d, count_line, &words);
  char *w = group(words), *p = group(pages), *ch = NULL;
  int n = d->rev_view ? 0 : wr_count(d);
  if (n) { char *g = group(n); ch = g_strdup_printf("  ·  %s %s", g, od_plural(n, "изменение", "изменения", "изменений", "change", "changes")); g_free(g); }
  else if (d->rev_view) ch = g_strdup_printf("  ·  %s", d->rev_view == WR_VIEW_FINAL ? _("Итоговый") : _("Исходный"));
  od_doc_set_status(d->od, "%s %s  ·  %s %s%s", p, od_plural(pages, "страница", "страницы", "страниц", "page", "pages"), w,
                    od_plural(words, "слово", "слова", "слов", "word", "words"), ch ? ch : "");
  g_free(ch);
  g_free(w);
  g_free(p);
  return G_SOURCE_REMOVE;
}

void wv_queue_status(WDoc *d) {
  if (V(d)) card_close(V(d));
  if (d->status_id) g_source_remove(d->status_id);
  d->status_id = g_timeout_add(300, status_idle, d);
}

void wv_reveal(WDoc *d, WFlow *f, int a, int b, int at_page) {
  if (f->cell && !f->cell->table) return;
  if (at_page >= 0) d->act_page = at_page;
  if (d->act != f || d->csel.t) wv_set_flow(d, f);
  select_range(d, f, a, b);
  wv_sync(d);
  int page;
  GdkRectangle r;
  if (!wv_locate(d, f, a, &page, &r)) return;
  WView *v = V(d);
  double s = scale_of(d), y = (((WPage *)d->pages->pdata[page])->y + r.y) * s, H = gtk_adjustment_get_page_size(v->va), val = gtk_adjustment_get_value(v->va);
  if (y < val + 40 || y > val + H - 80) gtk_adjustment_set_value(v->va, y - H * 0.35);
}

void wv_all(WDoc *d) {
  gboolean more = d->pg_st || d->dirty_line < G_MAXINT;
  while (!wp_run(d, 1e12, G_MAXINT64)) {}
  if (more && d->view) { update_adj(V(d)); wv_queue(d); }
}

void wv_paint_page(WDoc *d, cairo_t *cr, int n, double px) {
  WPage *p = d->pages->pdata[n];
  double was = d->px;
  d->px = px;
  d->printing = TRUE;
  cairo_save(cr);
  cairo_translate(cr, -p->x, -p->y);
  draw_page(V(d), cr, n, 0, p->h);
  cairo_restore(cr);
  d->printing = FALSE;
  d->px = was;
}

void wv_set_editing(WDoc *d, gboolean on) {
  WView *v = V(d);
  if (!on) { card_close(v); wr_show(d, WR_VIEW_ALL); }
  d->editing = on;
  g_object_set_data(G_OBJECT(v), "od-text-input", on ? GINT_TO_POINTER(1) : NULL);
  if (!d->act) d->act = d->body;
  if (on) {
    wu_attach(d, d->act->b);
    gtk_widget_grab_focus(d->view);
    int page;
    GdkRectangle r;
    double s = scale_of(d), top = gtk_adjustment_get_value(v->va) / s, bot = top + gtk_widget_get_allocated_height(d->view) / s;
    gboolean vis = FALSE;
    if (caret_rect(d, &page, &r)) { double y = ((WPage *)d->pages->pdata[page])->y + r.y; vis = y >= top && y < bot; }
    Hit h;
    if (!vis && hit(d, 0, top + 40 / s, WB_BODY, &h)) place(d, h.f, h.off, FALSE);
  } else {
    d->osel = NULL;
    d->csel.t = NULL;
    if (region_of(d, d->act) != WB_BODY) wv_set_flow(d, d->body);
  }
  blink_reset(v);
}

static void load_css(void) {
  static gboolean done;
  if (done) return;
  done = TRUE;
  od_css_add(
    "button.od-btn.od-word-wide { padding: 1px 8px; }\n"
    "button.od-dropdown.od-word-style { min-width: 128px; }\n"
    "button.od-dropdown.od-word-font { min-width: 118px; }\n"
    "popover.od-popover .od-word-grid button { min-width: 20px; min-height: 20px; padding: 0; margin: 0;"
    "  border-radius: 3px; border: 1px solid #3a3a3a; background: transparent; }\n"
    "popover.od-popover .od-word-grid button.od-on { background: #e8e8e8; border-color: #e8e8e8; }\n"
    "popover.od-popover label.od-word-gridlabel { color: #bbb; font-weight: 600; font-size: 13px; }\n");
}

GtkWidget *wv_new(WDoc *d) {
  load_css();
  WView *v = g_object_new(wview_get_type(), NULL);
  v->d = d;
  d->view = GTK_WIDGET(v);
  d->act = d->body;
  if (!v->va) { set_adj(v, &v->va, NULL); set_adj(v, &v->ha, NULL); }
  wp_run(d, 1400, 0);
  d->scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_style_context_add_class(gtk_widget_get_style_context(d->scroll), "od-scroll");
  gtk_container_add(GTK_CONTAINER(d->scroll), d->view);
  gtk_widget_show_all(d->scroll);
  if (d->pg_st) wv_queue(d);
  return d->scroll;
}

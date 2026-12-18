#include "word.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

WTable *wtab_new(void) {
  WTable *t = g_new0(WTable, 1);
  t->cols = g_array_new(FALSE, TRUE, sizeof(int));
  t->rows = g_ptr_array_new();
  t->mar_l = t->mar_r = 108;
  t->dirty = TRUE;
  return t;
}

static void cell_free(WCell *c) {
  if (c->flow->cell == c) c->flow->cell = NULL;
  wf_free(c->flow);
  g_free(c->tcpr);
  g_free(c->pre);
  g_free(c);
}

static void row_free(WRow *row) {
  for (guint c = 0; c < row->cells->len; c++) cell_free(row->cells->pdata[c]);
  g_ptr_array_unref(row->cells);
  g_free(row->trpr);
  g_free(row->prex);
  g_free(row->pre);
  g_free(row->tail);
  g_free(row);
}

static void clear_rows(WTable *t) {
  for (guint r = 0; r < t->rows->len; r++) row_free(t->rows->pdata[r]);
  g_ptr_array_set_size(t->rows, 0);
}

void wtab_free(WTable *t) {
  if (!t) return;
  clear_rows(t);
  g_ptr_array_unref(t->rows);
  g_array_unref(t->cols);
  g_free(t->tblpr);
  g_free(t->tail);
  g_free(t);
}

static WCell *cell_blank(void) {
  WCell *c = g_new0(WCell, 1);
  c->valign = -1;
  for (int i = 0; i < 4; i++) c->sbdr[i] = -1;
  c->span = c->rowspan = 1;
  for (int i = 0; i < 4; i++) c->bdr[i] = -1;
  c->mar_l = c->mar_r = c->mar_t = c->mar_b = WUNSET;
  return c;
}

WCell *wtab_cell_new(WDoc *d) {
  WCell *c = cell_blank();
  c->flow = wf_new(d, d->build_part);
  c->flow->cell = c;
  c->buf = c->flow->b;
  return c;
}

static WCell *cell_dup(WDoc *d, WCell *s, gboolean share) {
  WCell *c = g_memdup2(s, sizeof *s);
  c->tcpr = g_strdup(s->tcpr);
  c->pre = share ? g_strdup(s->pre) : NULL;
  if (share) c->flow->ref++;
  else {
    c->flow = wf_new(d, s->flow->part);
    c->flow->cell = c;
    c->flow->readonly = s->flow->readonly;
    c->buf = c->flow->b;
  }
  return c;
}

static WTable *dup_table(WDoc *d, WTable *t, gboolean share) {
  WTable *n = g_memdup2(t, sizeof *t);
  n->obj = NULL;
  n->tblpr = g_strdup(t->tblpr);
  n->tail = share ? g_strdup(t->tail) : NULL;
  n->cols = g_array_new(FALSE, TRUE, sizeof(int));
  g_array_append_vals(n->cols, t->cols->data, t->cols->len);
  n->rows = g_ptr_array_new();
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r], *nr = g_memdup2(row, sizeof *row);
    nr->trpr = g_strdup(row->trpr);
    nr->prex = g_strdup(row->prex);
    nr->pre = share ? g_strdup(row->pre) : NULL;
    nr->tail = share ? g_strdup(row->tail) : NULL;
    nr->cells = g_ptr_array_new();
    for (guint c = 0; c < row->cells->len; c++) {
      WCell *o = row->cells->pdata[c], *nc = cell_dup(d, o, share);
      if (!share) wf_copy_text(nc->flow, o->flow);
      g_ptr_array_add(nr->cells, nc);
    }
    g_ptr_array_add(n->rows, nr);
  }
  n->dirty = TRUE;
  return n;
}

WTable *wtab_copy(WDoc *d, WTable *t) {
  WTable *n = dup_table(d, t, FALSE);
  wtab_finish(n);
  return n;
}

WTable *wtab_state(WDoc *d, WTable *t) { return dup_table(d, t, TRUE); }

static void table_dirty(WTable *t) {
  t->dirty = TRUE;
  GtkTextIter it;
  GtkTextBuffer *b;
  if (t->obj && wo_where(t->obj, &b, &it)) {
    WFlow *f = wf_of(b);
    int l = gtk_text_iter_get_line(&it);
    if (f->part) wf_touch(f);
    wf_dirty(f, l, l);
  }
}

void wtab_restore(WDoc *d, WTable *t, WTable *state) {
  WTable *n = dup_table(d, state, TRUE);
  clear_rows(t);
  g_ptr_array_unref(t->rows);
  g_array_unref(t->cols);
  g_free(t->tblpr);
  g_free(t->tail);
  WObj *o = t->obj;
  *t = *n;
  t->obj = o;
  g_free(n);
  wtab_finish(t);
  table_dirty(t);
}

int wtab_ncols(WTable *t) {
  int n = 0;
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    int k = row->before;
    for (guint c = 0; c < row->cells->len; c++) k += ((WCell *)row->cells->pdata[c])->span;
    n = MAX(n, k);
  }
  return MAX(n, (int)t->cols->len);
}

static WCell *cell_in_row(WTable *t, int r, int col, int *idx) {
  if (r < 0 || r >= (int)t->rows->len) return NULL;
  WRow *row = t->rows->pdata[r];
  for (guint k = 0; k < row->cells->len; k++) {
    WCell *c = row->cells->pdata[k];
    if (col >= c->col && col < c->col + c->span) { if (idx) *idx = k; return c; }
  }
  return NULL;
}

WCell *wtab_at(WTable *t, int r, int col) {
  WCell *c = cell_in_row(t, r, col, NULL);
  while (c && c->vmerge == 2 && r > 0) {
    WCell *u = cell_in_row(t, --r, c->col, NULL);
    if (!u || u->vmerge == 0 || u->col != c->col) break;
    c = u;
  }
  return c;
}

static int style_chain(WDoc *d, WStyle *s, WStyle **out) {
  WStyle *c[12];
  int n = 0;
  for (; s && n < 12; s = s->based ? ws_get(d, s->based) : NULL) {
    if (n && c[n - 1] == s) break;
    c[n++] = s;
  }
  for (int i = 0; i < n; i++) out[i] = c[n - 1 - i];
  return n;
}

void wtab_use_style(WDoc *d, WTable *t) {
  WStyle *ch[12];
  int n = style_chain(d, t->style, ch);
  for (int i = 0; i < n; i++) {
    WStyle *s = ch[i];
    if (s->cell_mar_l != WUNSET) t->mar_l = s->cell_mar_l;
    if (s->cell_mar_r != WUNSET) t->mar_r = s->cell_mar_r;
    if (s->cell_mar_t != WUNSET) t->mar_t = s->cell_mar_t;
    if (s->cell_mar_b != WUNSET) t->mar_b = s->cell_mar_b;
    if (s->tbl_ind != WUNSET) t->ind = s->tbl_ind;
    if (s->cond[0]) for (int b = 0; b < 6; b++) if (s->cond[0]->bdr[b] >= 0) { t->bdr[b] = s->cond[0]->bdr[b]; t->bdr_col[b] = s->cond[0]->col[b]; }
  }
}

typedef struct { WStyle *s; guint mask; } TKey;
static guint tkey_hash(gconstpointer p) { const TKey *k = p; return g_direct_hash(k->s) * 31 + k->mask; }
static gboolean tkey_eq(gconstpointer a, gconstpointer b) { const TKey *x = a, *y = b; return x->s == y->s && x->mask == y->mask; }

static const WCond *merged_cond(WDoc *d, WStyle *s, WStyle **ch, int n, guint mask) {
  if (!d->tconds) d->tconds = g_hash_table_new_full(tkey_hash, tkey_eq, g_free, g_free);
  TKey k = {s, mask};
  WCond *q = g_hash_table_lookup(d->tconds, &k);
  if (q) return q;
  q = g_new0(WCond, 1);
  wp_init(&q->p);
  q->valign = -1;
  for (int c = 0; c < WC_N; c++) for (int i = 0; i < n; i++) {
    const WCond *o = mask >> c & 1 ? ch[i]->cond[c] : NULL;
    if (!o) continue;
    wp_merge(&q->p, &o->p);
    if (o->shade) q->shade = o->shade;
    if (o->valign >= 0) q->valign = o->valign;
  }
  g_hash_table_insert(d->tconds, g_memdup2(&k, sizeof k), q);
  return q;
}

static void apply_style(WTable *t) {
  if (!t->style) return;
  WStyle *ch[12];
  WDoc *d = NULL;
  int nr = t->rows->len, nc = wtab_ncols(t), n = 0, br = 1, bc = 1;
  gboolean fr = t->look & WLOOK_FIRSTROW, lr = (t->look & WLOOK_LASTROW) && nr > 1, fc = t->look & WLOOK_FIRSTCOL, lc = (t->look & WLOOK_LASTCOL) && nc > 1;
  int r0 = fr ? 1 : 0, r9 = lr ? nr - 1 : nr, c0 = fc ? 1 : 0, c9 = lc ? nc - 1 : nc;
  for (int r = 0; r < nr; r++) {
    WRow *row = t->rows->pdata[r];
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *c = row->cells->pdata[k];
      if (!d) {
        d = c->flow->d;
        n = style_chain(d, t->style, ch);
        for (int i = 0; i < n; i++) { if (ch[i]->band_r) br = ch[i]->band_r; if (ch[i]->band_c) bc = ch[i]->band_c; }
      }
      int e = r + c->rowspan, x0 = k ? c->col : 0, x1 = k + 1 < row->cells->len ? c->col + c->span : nc;
      gboolean R0 = fr && r == 0, R9 = lr && e >= nr, C0 = fc && x0 == 0, C9 = lc && x1 >= nc;
      struct { int y0, y1, x0, x1; } in[WC_N];
      guint mask = 1;
#define PART(w, a, b, l, m) do { mask |= 1u << (w); in[w].y0 = a; in[w].y1 = b; in[w].x0 = l; in[w].x1 = m; } while (0)
      if (bc > 0 && !(t->look & WLOOK_NOV) && !C0 && !C9 && !R0 && !R9) {
        int b = (x0 - c0) / bc;
        PART(b % 2 ? WC_BAND2V : WC_BAND1V, r0, r9, c0 + b * bc, MIN(c9, c0 + (b + 1) * bc));
      }
      if (br > 0 && !(t->look & WLOOK_NOH) && !R0 && !R9) {
        int b = (r - r0) / br;
        PART(b % 2 ? WC_BAND2H : WC_BAND1H, r0 + b * br, MIN(r9, r0 + (b + 1) * br), 0, nc);
      }
      if (C0) PART(WC_FIRSTCOL, 0, nr, x0, x1);
      if (C9) PART(WC_LASTCOL, 0, nr, x0, x1);
      if (R0) PART(WC_FIRSTROW, r, e, 0, nc);
      if (R9) PART(WC_LASTROW, r, e, 0, nc);
      if (R0 && C0) PART(WC_NW, r, e, x0, x1);
      if (R0 && C9) PART(WC_NE, r, e, x0, x1);
      if (R9 && C0) PART(WC_SW, r, e, x0, x1);
      if (R9 && C9) PART(WC_SE, r, e, x0, x1);
#undef PART
      for (int s = 0; s < 4; s++) c->sbdr[s] = -1;
      for (int p = 1; p < WC_N; p++) for (int i = 0; i < n && mask >> p & 1; i++) {
        const WCond *q = ch[i]->cond[p];
        if (!q) continue;
        int side[4] = {r <= in[p].y0 ? 0 : 4, x0 <= in[p].x0 ? 1 : 5, e >= in[p].y1 ? 2 : 4, x1 >= in[p].x1 ? 3 : 5};
        for (int s = 0; s < 4; s++) if (q->bdr[side[s]] >= 0) { c->sbdr[s] = q->bdr[side[s]]; c->sbdr_col[s] = q->col[side[s]]; }
      }
      const WCond *ts = merged_cond(d, t->style, ch, n, mask);
      if (ts != c->ts) { c->ts = ts; if (c->flow->pars) wf_dirty_all(c->flow); }
    }
  }
}

static const char *shade_of(const WCell *c) {
  const char *s = c->shade ? c->shade : c->ts ? c->ts->shade : NULL;
  return s && *s ? s : NULL;
}

void wtab_finish(WTable *t) {
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    int col = row->before;
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *c = row->cells->pdata[k];
      c->table = t;
      c->flow->cell = c;
      c->row = r;
      c->col = col;
      c->rowspan = 1;
      if (t->readonly) c->flow->readonly = TRUE;
      wf_seal(c->flow);
      col += c->span;
    }
  }
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *c = row->cells->pdata[k], *n;
      if (c->vmerge == 2 && !(r && (n = cell_in_row(t, r - 1, c->col, NULL)) && n->col == c->col && n->vmerge)) c->vmerge = 1;
      if (c->vmerge != 1) continue;
      while ((n = cell_in_row(t, r + c->rowspan, c->col, NULL)) && n->col == c->col && n->vmerge == 2) c->rowspan++;
    }
  }
  apply_style(t);
  t->dirty = TRUE;
}

WTable *wtab_new_simple(WDoc *d, int rows, int cols, int width) {
  WTable *t = wtab_new();
  for (int c = 0; c < cols; c++) { int w = width / cols; g_array_append_val(t->cols, w); }
  for (int i = 0; i < 6; i++) { t->bdr[i] = 4; t->bdr_col[i] = NULL; }
  t->tblpr = g_strdup_printf("<w:tblPr><w:tblW w:w=\"%d\" w:type=\"dxa\"/><w:tblBorders>"
                             "<w:top w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                             "<w:left w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                             "<w:bottom w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                             "<w:right w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                             "<w:insideH w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                             "<w:insideV w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                             "</w:tblBorders><w:tblLayout w:type=\"fixed\"/><w:tblLook w:val=\"04A0\"/></w:tblPr>", width);
  for (int r = 0; r < rows; r++) {
    WRow *row = g_new0(WRow, 1);
    row->cells = g_ptr_array_new();
    for (int c = 0; c < cols; c++) {
      WCell *cl = wtab_cell_new(d);
      cl->tcpr = g_strdup_printf("<w:tcPr><w:tcW w:w=\"%d\" w:type=\"dxa\"/></w:tcPr>", width / cols);
      g_ptr_array_add(row->cells, cl);
    }
    g_ptr_array_add(t->rows, row);
  }
  wtab_finish(t);
  return t;
}

static double pad_v(WRow *r) { return r->pt + r->pb; }
#define ROW_OF(t, c) ((WRow *)(t)->rows->pdata[(c)->row])

static int edge(WTable *t, WCell *cl, int side, gboolean outer, const char **col);

static double rule_h(WTable *t, int r) {
  int w = 0, nr = t->rows->len;
  const char *col;
  for (int up = 0; up < 2; up++) {
    int i = r - up;
    if (i < 0 || i >= nr) continue;
    WRow *row = t->rows->pdata[i];
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *c = row->cells->pdata[k];
      if (c->vmerge == 2 || (up && c->rowspan > 1)) continue;
      int e = edge(t, c, up ? 2 : 0, r == 0 || r == nr, &col);
      w = MAX(w, WB_W(e) * (e & WB_DOUBLE ? 3 : 1));
    }
  }
  return w / 6.0;
}

void wtab_measure(WDoc *d, WTable *t, double avail) {
  if (!t->dirty && fabs(t->lay_w - avail) < 0.01) return;
  int n = wtab_ncols(t);
  t->lay_w = avail;
  t->dirty = FALSE;
  if (!n) { t->w = 0; return; }
  double *cx = g_new0(double, n + 1);
  int total = 0, known = 0;
  for (guint i = 0; i < t->cols->len; i++) { int w = g_array_index(t->cols, int, i); if (w > 0) { total += w; known++; } }
  for (int i = 0; i < n; i++) {
    int w = i < (int)t->cols->len ? g_array_index(t->cols, int, i) : 0;
    cx[i + 1] = cx[i] + (w > 0 ? TW(w) : known ? TW(total) / known : avail / n);
  }
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    double rh = 0;
    int mt = 0, mb = 0;
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *c = row->cells->pdata[k];
      mt = MAX(mt, c->mar_t != WUNSET ? c->mar_t : t->mar_t);
      mb = MAX(mb, c->mar_b != WUNSET ? c->mar_b : t->mar_b);
      int c0 = MIN(c->col, n - 1), c1 = CLAMP(c->col + c->span, c0 + 1, n);
      c->x = cx[c0];
      c->w = cx[c1] - cx[c0];
      double ml = TW(c->mar_l != WUNSET ? c->mar_l : t->mar_l), mr = TW(c->mar_r != WUNSET ? c->mar_r : t->mar_r);
      c->cx = c->x + ml;
      c->cw = MAX(8, c->w - ml - mr);
      c->ch = c->vmerge == 2 ? 0 : wf_layout(c->flow, c->cw, NULL);
      if (c->rowspan <= 1) rh = MAX(rh, c->ch);
    }
    row->pt = TW(mt) + rule_h(t, r) / 2;
    row->pb = TW(mb) + rule_h(t, r + 1) / 2;
    rh += pad_v(row);
    if (row->exact_h) rh = TW(row->exact_h);
    else if (row->min_h) rh = MAX(rh, TW(row->min_h));
    row->h = MAX(rh, 4);
  }
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *c = row->cells->pdata[k];
      if (c->rowspan <= 1) continue;
      double h = 0;
      for (int i = 0; i < c->rowspan; i++) h += ((WRow *)t->rows->pdata[r + i])->h;
      double need = c->ch + pad_v(row) - h;
      if (need > 0) ((WRow *)t->rows->pdata[r + c->rowspan - 1])->h += need;
    }
  }
  t->w = cx[n];
  g_free(cx);
}

void wtab_rewind(WTable *t) {
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    for (guint k = 0; k < row->cells->len; k++) ((WCell *)row->cells->pdata[k])->done = 0;
  }
}

void wtf_free(WTFrag *f) {
  if (!f) return;
  g_array_unref(f->cv);
  g_free(f);
}

static void add_view(WTFrag *f, WCell *c, double y, double h, gboolean rep) {
  WCellV v = {c, c->x, y, c->w, h, 0, c->done, c->ch, 0, 0, rep};
  g_array_append_val(f->cv, v);
}

WTFrag *wtab_next(WDoc *d, WTable *t, int *row, double avail, gboolean force) {
  int nr = t->rows->len, r = *row;
  if (r >= nr) return NULL;
  WTFrag *f = g_new0(WTFrag, 1);
  f->t = t;
  f->cv = g_array_new(FALSE, FALSE, sizeof(WCellV));
  f->r0 = r;
  double y = 0;
  gboolean resumed = FALSE;
  for (guint k = 0; k < ((WRow *)t->rows->pdata[r])->cells->len; k++) if (((WCell *)((WRow *)t->rows->pdata[r])->cells->pdata[k])->done > 0) resumed = TRUE;
  int nh = 0;
  while (nh < nr && ((WRow *)t->rows->pdata[nh])->header) nh++;
  if ((r > 0 || resumed) && nh > 0 && nh < nr && r >= nh) {
    double hh = 0;
    for (int i = 0; i < nh; i++) hh += ((WRow *)t->rows->pdata[i])->h;
    if (hh < avail * 0.6)
      for (int i = 0; i < nh; i++) {
        WRow *hr = t->rows->pdata[i];
        for (guint k = 0; k < hr->cells->len; k++) {
          WCell *c = hr->cells->pdata[k];
          if (c->vmerge == 2) continue;
          double h = 0, keep = c->done;
          for (int q = 0; q < c->rowspan && i + q < nh; q++) h += ((WRow *)t->rows->pdata[i + q])->h;
          c->done = 0;
          add_view(f, c, y, h, TRUE);
          c->done = keep;
        }
        y += hr->h;
      }
  }
  double head = y;
  gboolean partial = FALSE;
  for (; r < nr && !partial; r++) {
    WRow *rw = t->rows->pdata[r];
    double rh = rw->h;
    gboolean cont = FALSE;
    if (r == f->r0 && resumed) {
      cont = TRUE;
      rh = 0;
      for (guint k = 0; k < rw->cells->len; k++) {
        WCell *c = rw->cells->pdata[k];
        if (c->vmerge != 2 && c->rowspan <= 1) rh = MAX(rh, c->ch - c->done);
      }
      rh = MAX(4, rh + pad_v(rw));
    }
    if (y + rh > avail + 0.5) {
      double room = avail - y - pad_v(rw);
      gboolean can = !rw->cant_split && !rw->exact_h && room > 0, any = FALSE;
      for (guint k = 0; can && k < rw->cells->len; k++) {
        WCell *c = rw->cells->pdata[k];
        if (c->vmerge == 2 || c->rowspan > 1 || c->done >= c->ch - 0.5) continue;
        if (wf_break(c->flow, c->done, room) <= c->done + 0.5) can = FALSE;
        else any = TRUE;
      }
      if (can && any) { rh = avail - y; partial = TRUE; }
      else if (r > f->r0 || !force) break;
    }
    for (guint k = 0; k < rw->cells->len; k++) {
      WCell *c = rw->cells->pdata[k];
      if (c->vmerge == 2) {
        if (r != f->r0 || r == 0) continue;
        WCell *o = wtab_at(t, r, c->col);
        if (!o || o == c) continue;
        add_view(f, o, y, 0, FALSE);
        g_array_index(f->cv, WCellV, f->cv->len - 1).h = -(o->row + o->rowspan - r);
        continue;
      }
      if (c->rowspan > 1) {
        add_view(f, c, y, 0, FALSE);
        g_array_index(f->cv, WCellV, f->cv->len - 1).h = -c->rowspan;
        continue;
      }
      add_view(f, c, y, rh, FALSE);
      WCellV *v = &g_array_index(f->cv, WCellV, f->cv->len - 1);
      if (partial) { v->to = wf_break(c->flow, c->done, rh - pad_v(rw)); c->done = v->to; }
      else if (cont) c->done = 0;
    }
    for (guint i = 0; i < f->cv->len; i++) {
      WCellV *v = &g_array_index(f->cv, WCellV, i);
      if (v->h >= 0) continue;
      int last = v->c->row + v->c->rowspan - 1;
      if (last == r && !partial) { v->h = y + rh - v->y; v->c->done = 0; }
    }
    y += rh;
    if (partial) break;
  }
  if (r == f->r0 && !partial) { wtf_free(f); return NULL; }
  for (guint i = 0; i < f->cv->len; i++) {
    WCellV *v = &g_array_index(f->cv, WCellV, i);
    if (v->h >= 0) continue;
    v->h = y - v->y;
    v->to = wf_break(v->c->flow, v->from, v->h - pad_v(ROW_OF(t, v->c)));
    v->c->done = v->to;
  }
  for (guint i = 0; i < f->cv->len; i++) {
    WCellV *v = &g_array_index(f->cv, WCellV, i);
    v->top = v->y <= 0.01;
    v->bottom = v->y + v->h >= y - 0.5;
    double spare = v->h - pad_v(ROW_OF(t, v->c)) - (v->to - v->from);
    v->cy = v->y + ROW_OF(t, v->c)->pt;
    int va = v->c->valign >= 0 ? v->c->valign : v->c->ts ? v->c->ts->valign : 0;
    if (spare > 0 && va > 0) v->cy += va == 1 ? spare / 2 : spare;
  }
  (void)head;
  f->h = y;
  f->r1 = partial ? r + 1 : r;
  *row = r;
  return f;
}

static void set_hex(cairo_t *cr, const char *hex) {
  unsigned v = hex ? strtoul(hex, NULL, 16) : 0;
  cairo_set_source_rgb(cr, ((v >> 16) & 255) / 255.0, ((v >> 8) & 255) / 255.0, (v & 255) / 255.0);
}

static int edge(WTable *t, WCell *cl, int side, gboolean outer, const char **col) {
  if (cl->bdr[side] >= 0) { *col = cl->bdr_col[side]; return cl->bdr[side]; }
  int idx = outer ? side : (side == 0 || side == 2) ? 4 : 5;
  if (cl->sbdr[side] >= 0 && !(t->own_bdr >> idx & 1)) { *col = cl->sbdr_col[side]; return cl->sbdr[side]; }
  *col = t->bdr_col[idx];
  return t->bdr[idx];
}

typedef struct { int w; const char *col; double x1, y1, x2, y2; } Edge;

static void line(WDoc *d, cairo_t *cr, const Edge *e) {
  double w = MAX(1.0, round(WB_W(e->w) / 8.0 * 96 / 72 / d->px)), off = fmod(w, 2) ? 0.5 : 0;
  gboolean flat = e->y1 == e->y2;
  int n = e->w & WB_DOUBLE ? 2 : 1;
  set_hex(cr, e->col);
  cairo_set_line_width(cr, w * d->px);
  if (e->w & WB_DOTTED) cairo_set_dash(cr, (double[]){w * d->px, w * d->px}, 2, 0);
  else if (e->w & WB_DASHED) cairo_set_dash(cr, (double[]){4 * w * d->px, 3 * w * d->px}, 2, 0);
  for (int i = 0; i < n; i++) {
    double dx1 = e->x1, dy1 = e->y1, dx2 = e->x2, dy2 = e->y2, at = off + (n == 2 ? i ? w : -w : 0);
    cairo_user_to_device(cr, &dx1, &dy1);
    cairo_user_to_device(cr, &dx2, &dy2);
    if (flat) { dy1 = dy2 = round(dy1) + at; dx1 = round(dx1); dx2 = round(dx2) + 1; }
    else { dx1 = dx2 = round(dx1) + at; dy1 = round(dy1); dy2 = round(dy2) + 1; }
    cairo_device_to_user(cr, &dx1, &dy1);
    cairo_device_to_user(cr, &dx2, &dy2);
    cairo_move_to(cr, dx1, dy1);
    cairo_line_to(cr, dx2, dy2);
    cairo_stroke(cr);
  }
  cairo_set_dash(cr, NULL, 0, 0);
}

static int bright(const char *hex) {
  unsigned v = hex ? strtoul(hex, NULL, 16) : 0;
  return (v >> 16 & 255) + (v >> 8 & 255) * 2 + (v & 255);
}

static int edge_cmp(const void *a, const void *b) {
  const Edge *x = a, *y = b;
  int wx = WB_W(x->w) * (x->w & WB_DOUBLE ? 3 : 1), wy = WB_W(y->w) * (y->w & WB_DOUBLE ? 3 : 1);
  return wx != wy ? wx - wy : bright(y->col) - bright(x->col);
}

static gboolean cell_selected(WDoc *d, WTable *t, WCell *c) {
  const WSel *s = &d->csel;
  return s->t == t && !d->printing && c->row + c->rowspan > s->r0 && c->row <= s->r1 && c->col + c->span > s->c0 && c->col <= s->c1;
}

void wtab_paint_back(WDoc *d, WTFrag *f, cairo_t *cr, double x, double y) {
  for (guint i = 0; i < f->cv->len; i++) {
    WCellV *v = &g_array_index(f->cv, WCellV, i);
    gboolean sel = cell_selected(d, f->t, v->c);
    const char *shade = shade_of(v->c);
    const char *rev = NULL;
    if (d->has_rev) {
      const char *pr = v->c->row < (int)f->t->rows->len ? ((WRow *)f->t->rows->pdata[v->c->row])->trpr : NULL, *tc = v->c->tcpr;
      if (pr) { rev = strstr(pr, "<w:del "); if (!rev) rev = strstr(pr, "<w:ins "); }
      if (!rev && tc) { rev = strstr(tc, "<w:cellDel "); if (!rev) rev = strstr(tc, "<w:cellIns "); }
    }
    if (!shade && !sel && !rev) continue;
    double x0 = x + v->x, y0 = y + v->y, x1 = x0 + v->w, y1 = y0 + v->h;
    cairo_user_to_device(cr, &x0, &y0);
    cairo_user_to_device(cr, &x1, &y1);
    x0 = round(x0); y0 = round(y0); x1 = round(x1); y1 = round(y1);
    cairo_device_to_user(cr, &x0, &y0);
    cairo_device_to_user(cr, &x1, &y1);
    cairo_rectangle(cr, x0, y0, x1 - x0, y1 - y0);
    if (shade) { set_hex(cr, shade); cairo_fill_preserve(cr); }
    if (rev) {
      unsigned c = strtoul(wr_color(d, rev + 1), NULL, 16);
      cairo_set_source_rgba(cr, (c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255., .13);
      cairo_fill_preserve(cr);
      if (strstr(rev, ":del ") == rev + 2 || !strncmp(rev, "<w:cellDel", 10)) {
        cairo_new_path(cr);
        cairo_set_source_rgba(cr, (c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255., .55);
        cairo_set_line_width(cr, 1);
        cairo_move_to(cr, x0, (y0 + y1) / 2);
        cairo_line_to(cr, x1, (y0 + y1) / 2);
        cairo_stroke(cr);
        cairo_rectangle(cr, x0, y0, x1 - x0, y1 - y0);
      }
    }
    if (!sel) cairo_new_path(cr);
    if (sel) { cairo_set_source_rgba(cr, 0.45, 0.66, 0.97, 0.4); cairo_fill(cr); }
  }
}

void wtab_paint_lines(WDoc *d, WTFrag *f, cairo_t *cr, double x, double y) {
  WTable *t = f->t;
  GArray *all = g_array_sized_new(FALSE, FALSE, sizeof(Edge), f->cv->len * 4);
  for (guint i = 0; i < f->cv->len; i++) {
    WCellV *v = &g_array_index(f->cv, WCellV, i);
    WCell *c = v->c;
    double x0 = x + v->x, y0 = y + v->y, x1 = x0 + v->w, y1 = y0 + v->h;
    gboolean left = v->x < 0.5, right = v->x + v->w >= t->w - 0.5;
    Edge e[4] = {{0, NULL, x0, y0, x1, y0}, {0, NULL, x0, y0, x0, y1}, {0, NULL, x0, y1, x1, y1}, {0, NULL, x1, y0, x1, y1}};
    e[0].w = edge(t, c, 0, v->top, &e[0].col);
    e[1].w = edge(t, c, 1, left, &e[1].col);
    e[3].w = edge(t, c, 3, right, &e[3].col);
    if (v->bottom || c->bdr[2] > 0 || c->sbdr[2] > 0) e[2].w = edge(t, c, 2, v->bottom, &e[2].col);
    for (int k = 0; k < 4; k++) if (e[k].w > 0) g_array_append_val(all, e[k]);
  }
  qsort(all->data, all->len, sizeof(Edge), edge_cmp);
  for (guint i = 0; i < all->len; i++) line(d, cr, &g_array_index(all, Edge, i));
  g_array_unref(all);
}

static const char *TC_ORDER[] = {"w:cnfStyle", "w:tcW", "w:gridSpan", "w:hMerge", "w:vMerge", "w:tcBorders", "w:shd", "w:noWrap", "w:tcMar",
                                 "w:textDirection", "w:tcFitText", "w:vAlign", "w:hideMark", "w:headers", "w:cellIns", "w:cellDel", "w:cellMerge", "w:tcPrChange", NULL};

static int tc_order(const char *name) {
  for (int i = 0; TC_ORDER[i]; i++) if (!strcmp(TC_ORDER[i], name)) return i;
  return 99;
}

static const char *el_end(const char *p) {
  int depth = 0;
  while (*p) {
    if (*p != '<') { p++; continue; }
    const char *e = strchr(p, '>');
    if (!e) return p + strlen(p);
    if (p[1] == '/') depth--;
    else if (e[-1] != '/') depth++;
    p = e + 1;
    if (depth <= 0) return p;
  }
  return p;
}

static void tcpr_set(WCell *c, const char *name, const char *xml) {
  GString *s = g_string_new("<w:tcPr>");
  gboolean put = xml == NULL;
  const char *p = c->tcpr ? strchr(c->tcpr, '>') : NULL;
  if (p && p[-1] != '/') {
    p++;
    while (*p) {
      while (*p && *p != '<') p++;
      if (!*p || p[1] == '/') break;
      const char *e = el_end(p);
      char *nm = g_strndup(p + 1, strcspn(p + 1, " />"));
      if (strcmp(nm, name)) {
        if (!put && tc_order(nm) > tc_order(name)) { g_string_append(s, xml); put = TRUE; }
        g_string_append_len(s, p, e - p);
      }
      g_free(nm);
      p = e;
    }
  }
  if (!put) g_string_append(s, xml);
  g_string_append(s, "</w:tcPr>");
  g_free(c->tcpr);
  c->tcpr = g_string_free(s, FALSE);
}

static void set_span(WCell *c, int span) {
  c->span = MAX(1, span);
  char b[64];
  g_snprintf(b, sizeof b, "<w:gridSpan w:val=\"%d\"/>", c->span);
  tcpr_set(c, "w:gridSpan", c->span > 1 ? b : NULL);
}

static void set_vmerge(WCell *c, int v) {
  c->vmerge = v;
  tcpr_set(c, "w:vMerge", v == 1 ? "<w:vMerge w:val=\"restart\"/>" : v == 2 ? "<w:vMerge/>" : NULL);
}

static void fix_widths(WTable *t) {
  int col_n = t->cols->len, total = 0;
  for (int i = 0; i < col_n; i++) total += g_array_index(t->cols, int, i);
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *c = row->cells->pdata[k];
      int w = 0;
      for (int i = c->col; i < c->col + c->span && i < col_n; i++) w += g_array_index(t->cols, int, i);
      if (!w) continue;
      char b[64];
      g_snprintf(b, sizeof b, "<w:tcW w:w=\"%d\" w:type=\"dxa\"/>", w);
      tcpr_set(c, "w:tcW", b);
    }
  }
  char v[32];
  if (t->tblpr && wu_attr(t->tblpr, "w:tblW", "w:type", v, sizeof v) && !strcmp(v, "dxa")) {
    char *p = strstr(t->tblpr, "<w:tblW"), *e = p ? strchr(p, '>') : NULL;
    if (e) {
      char *n = g_strdup_printf("%.*s<w:tblW w:w=\"%d\" w:type=\"dxa\"/>%s", (int)(p - t->tblpr), t->tblpr, total, e + 1);
      g_free(t->tblpr);
      t->tblpr = n;
    }
  }
}

static void full_grid(WDoc *d, WTable *t) {
  int n = wtab_ncols(t), known = 0, total = 0;
  for (guint i = 0; i < t->cols->len; i++) { int w = g_array_index(t->cols, int, i); if (w > 0) { known++; total += w; } }
  int def = known ? total / known : (d->pg_w - d->mar_l - d->mar_r) / MAX(1, n);
  for (int i = 0; i < n; i++) {
    if (i >= (int)t->cols->len) g_array_append_val(t->cols, def);
    else if (g_array_index(t->cols, int, i) <= 0) g_array_index(t->cols, int, i) = def;
  }
}

static char *drop_el(char *xml, const char *el) {
  char open[40];
  g_snprintf(open, sizeof open, "<%s", el);
  size_t n = strlen(open);
  char *p = xml;
  while (p && (p = strstr(p, open)) && !strchr(" />", p[n])) p += n;
  if (!p) return xml;
  const char *e = el_end(p);
  memmove(p, e, strlen(e) + 1);
  return xml;
}

static WWrap *common_wrap(WWrap *a, WWrap *b) {
  for (; a; a = a->up) for (WWrap *x = b; x; x = x->up) if (x == a) return a;
  return NULL;
}

static void wrap_new_cells(WRow *row, int i, int n) {
  WWrap *a = i > 0 ? ((WCell *)row->cells->pdata[i - 1])->wrap : NULL, *b = i + n < (int)row->cells->len ? ((WCell *)row->cells->pdata[i + n])->wrap : NULL;
  for (int k = i; k < i + n; k++) ((WCell *)row->cells->pdata[k])->wrap = common_wrap(a, b);
}

static void pass_on(char **to, char **from) {
  if (!*from) return;
  char *s = g_strconcat(*from, *to, NULL);
  g_free(*to);
  *to = s;
  g_clear_pointer(from, g_free);
}

static gboolean inside(WWrap *a, WWrap *w) {
  for (; a; a = a->up) if (a == w) return TRUE;
  return FALSE;
}

static void pass_copy(char **to, const char *s) {
  char *x = g_strdup(s);
  pass_on(to, &x);
}

static void remove_cell(WRow *row, int k) {
  WCell *c = row->cells->pdata[k];
  char **to = k + 1 < (int)row->cells->len ? &((WCell *)row->cells->pdata[k + 1])->pre : &row->tail;
  GPtrArray *gone = g_ptr_array_new();
  for (WWrap *w = c->wrap; w; w = w->up) {
    gboolean used = FALSE;
    for (guint i = 0; i < row->cells->len; i++) if ((int)i != k && inside(((WCell *)row->cells->pdata[i])->wrap, w)) used = TRUE;
    if (!used) g_ptr_array_add(gone, w);
  }
  for (int i = (int)gone->len - 1; i >= 0; i--) pass_copy(to, ((WWrap *)gone->pdata[i])->post);
  pass_on(to, &c->pre);
  for (guint i = 0; i < gone->len; i++) pass_copy(to, ((WWrap *)gone->pdata[i])->pre);
  g_ptr_array_unref(gone);
  cell_free(c);
  g_ptr_array_remove_index(row->cells, k);
}

static void remove_row(WTable *t, int r) {
  WRow *row = t->rows->pdata[r];
  char **to = r + 1 < (int)t->rows->len ? &((WRow *)t->rows->pdata[r + 1])->pre : &t->tail;
  while (row->cells->len) remove_cell(row, row->cells->len - 1);
  GPtrArray *gone = g_ptr_array_new();
  for (WWrap *w = row->wrap; w; w = w->up) {
    gboolean used = FALSE;
    for (guint i = 0; i < t->rows->len; i++) if ((int)i != r && inside(((WRow *)t->rows->pdata[i])->wrap, w)) used = TRUE;
    if (!used) g_ptr_array_add(gone, w);
  }
  for (int i = (int)gone->len - 1; i >= 0; i--) pass_copy(to, ((WWrap *)gone->pdata[i])->post);
  pass_on(to, &row->tail);
  pass_on(to, &row->pre);
  for (guint i = 0; i < gone->len; i++) pass_copy(to, ((WWrap *)gone->pdata[i])->pre);
  g_ptr_array_unref(gone);
  row_free(row);
  g_ptr_array_remove_index(t->rows, r);
}

static WCell *cell_like(WDoc *d, WCell *like) {
  WCell *c = cell_dup(d, like, FALSE);
  c->done = 0;
  static const char *const el[] = {"w:cnfStyle", "w:cellIns", "w:cellDel", "w:cellMerge", "w:tcPrChange"};
  for (guint i = 0; i < G_N_ELEMENTS(el); i++) c->tcpr = drop_el(c->tcpr, el[i]);
  set_vmerge(c, 0);
  c->rowspan = 1;
  c->wrap = NULL;
  g_clear_pointer(&c->pre, g_free);
  GtkTextIter e, s;
  gtk_text_buffer_get_end_iter(like->buf, &e);
  GSList *tags = NULL, *run = NULL;
  if (gtk_text_iter_backward_char(&e)) tags = gtk_text_iter_get_tags(&e);
  if (!gtk_text_iter_starts_line(&e) && gtk_text_iter_backward_char(&e) && !gtk_text_iter_get_child_anchor(&e)) {
    run = gtk_text_iter_get_tags(&e);
    for (GSList *l = run; l; l = l->next) if (wt_info(l->data)->kind == WK_LINK) { g_slist_free(run); run = NULL; break; }
  }
  gtk_text_buffer_get_end_iter(c->buf, &s);
  gtk_text_buffer_insert(c->buf, &s, "\n", 1);
  gtk_text_buffer_get_bounds(c->buf, &s, &e);
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (t && !(run && WK_IS_RUN(t->kind)) && t->kind != WK_NUM && t->kind != WK_LINK && t->kind != WK_INVIS && t->kind != WK_LABEL && t->kind != WK_BLOCK && t->kind < WK_INS) gtk_text_buffer_apply_tag(c->buf, l->data, &s, &e);
  }
  for (GSList *l = run; l; l = l->next) if (WK_IS_RUN(wt_info(l->data)->kind)) gtk_text_buffer_apply_tag(c->buf, l->data, &s, &e);
  g_slist_free(run);
  g_slist_free(tags);
  return c;
}

static void clamp_sel(WSel *s) {
  int r = (int)s->t->rows->len - 1, c = wtab_ncols(s->t) - 1;
  if (s->r0 > s->r1) { int x = s->r0; s->r0 = s->r1; s->r1 = x; }
  if (s->c0 > s->c1) { int x = s->c0; s->c0 = s->c1; s->c1 = x; }
  s->r0 = CLAMP(s->r0, 0, r); s->r1 = CLAMP(s->r1, 0, r);
  s->c0 = CLAMP(s->c0, 0, c); s->c1 = CLAMP(s->c1, 0, c);
}

static void norm(WSel *s) {
  clamp_sel(s);
  for (int again = 1; again;) {
    again = 0;
    for (int r = s->r0; r <= s->r1; r++)
      for (int k = s->c0; k <= s->c1; k++) {
        WCell *c = wtab_at(s->t, r, k);
        if (!c) continue;
        if (c->row < s->r0) { s->r0 = c->row; again = 1; }
        if (c->row + c->rowspan - 1 > s->r1) { s->r1 = c->row + c->rowspan - 1; again = 1; }
        if (c->col < s->c0) { s->c0 = c->col; again = 1; }
        if (c->col + c->span - 1 > s->c1) { s->c1 = c->col + c->span - 1; again = 1; }
      }
  }
}

static void insert_row(WDoc *d, WTable *t, int like, gboolean below) {
  WRow *src = t->rows->pdata[like], *row = g_new0(WRow, 1);
  row->cells = g_ptr_array_new();
  static const char *const el[] = {"w:tblHeader", "w:cnfStyle", "w:ins", "w:del", "w:trPrChange"};
  row->trpr = g_strdup(src->trpr);
  for (guint i = 0; i < G_N_ELEMENTS(el); i++) row->trpr = drop_el(row->trpr, el[i]);
  row->prex = g_strdup(src->prex);
  row->min_h = src->min_h;
  row->exact_h = src->exact_h;
  row->cant_split = src->cant_split;
  row->before = src->before;
  for (guint k = 0; k < src->cells->len; k++) {
    WCell *s = src->cells->pdata[k], *c = cell_like(d, wtab_at(t, like, s->col));
    c->span = 0;
    set_span(c, s->span);
    WCell *dn = below ? cell_in_row(t, like + 1, s->col, NULL) : s;
    if (dn && dn->col == s->col && dn->vmerge == 2) set_vmerge(c, 2);
    g_ptr_array_add(row->cells, c);
  }
  int at = like + (below ? 1 : 0);
  row->wrap = common_wrap(at > 0 ? ((WRow *)t->rows->pdata[at - 1])->wrap : NULL, at < (int)t->rows->len ? ((WRow *)t->rows->pdata[at])->wrap : NULL);
  g_ptr_array_insert(t->rows, at, row);
}

static void insert_col(WDoc *d, WTable *t, int at, int like) {
  full_grid(d, t);
  int total = 0, n = t->cols->len, w = g_array_index(t->cols, int, like);
  for (int i = 0; i < n; i++) total += g_array_index(t->cols, int, i);
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    int idx = -1;
    WCell *c = cell_in_row(t, r, at, &idx), *l = cell_in_row(t, r, like, NULL);
    if (at < row->before) { row->before++; continue; }
    if (c && c->col < at) { set_span(c, c->span + 1); continue; }
    if (!l) l = row->cells->len ? g_ptr_array_index(row->cells, row->cells->len - 1) : NULL;
    if (!l) continue;
    if (at > l->col + l->span) continue;
    WCell *nc = cell_like(d, wtab_at(t, r, l->col));
    set_span(nc, 1);
    if (l->vmerge) set_vmerge(nc, l->vmerge);
    if (idx < 0) idx = row->cells->len;
    g_ptr_array_insert(row->cells, idx, nc);
    wrap_new_cells(row, idx, 1);
  }
  g_array_insert_val(t->cols, at, w);
  for (guint i = 0; i < t->cols->len; i++) g_array_index(t->cols, int, i) = MAX(120, (int)((double)g_array_index(t->cols, int, i) * total / (total + w)));
}

static void delete_rows(WDoc *d, WTable *t, int r0, int r1) {
  for (int r = r0; r <= r1; r++) {
    WRow *row = t->rows->pdata[r];
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *c = row->cells->pdata[k];
      if (c->vmerge != 1 || r + c->rowspan - 1 <= r1) continue;
      WCell *n = cell_in_row(t, r1 + 1, c->col, NULL);
      if (!n) continue;
      WFlow *f = n->flow;
      n->flow = c->flow; n->buf = c->buf;
      c->flow = f; c->buf = f->b;
      n->flow->cell = n; c->flow->cell = c;
      set_vmerge(n, 1);
    }
  }
  for (int r = r1; r >= r0; r--) remove_row(t, r);
}

static void delete_cols(WDoc *d, WTable *t, int c0, int c1) {
  full_grid(d, t);
  for (int r = (int)t->rows->len - 1; r >= 0; r--) {
    WRow *row = t->rows->pdata[r];
    for (int k = (int)row->cells->len - 1; k >= 0; k--) {
      WCell *c = row->cells->pdata[k];
      int cut = MIN(c1 + 1, c->col + c->span) - MAX(c0, c->col);
      if (cut <= 0) continue;
      if (cut >= c->span) remove_cell(row, k);
      else set_span(c, c->span - cut);
    }
    row->before -= MAX(0, MIN(c1 + 1, row->before) - c0);
    if (!row->cells->len) remove_row(t, r);
  }
  g_array_remove_range(t->cols, c0, c1 - c0 + 1);
}

static void append_text(WDoc *d, WCell *to, WCell *from) {
  if (wf_empty(from->flow)) return;
  wu_attach(d, to->buf);
  wu_attach(d, from->buf);
  GtkTextIter a, b, e;
  if (wf_empty(to->flow)) {
    WFlow *f = to->flow;
    to->flow = from->flow; to->buf = from->buf;
    from->flow = f; from->buf = f->b;
    to->flow->cell = to; from->flow->cell = from;
    return;
  }
  (void)a; (void)b;
  gtk_text_buffer_get_end_iter(to->buf, &e);
  d->internal = TRUE;
  wf_copy_text(to->flow, from->flow);
  d->internal = FALSE;
}

static void merge(WDoc *d, WSel *s) {
  WTable *t = s->t;
  WCell *o = wtab_at(t, s->r0, s->c0);
  for (int r = s->r0; r <= s->r1; r++)
    for (int k = s->c0; k <= s->c1; k++) {
      WCell *c = cell_in_row(t, r, k, NULL);
      if (!c || c->col != k || c == o || c->vmerge == 2) continue;
      append_text(d, o, c);
    }
  for (int r = s->r0; r <= s->r1; r++) {
    WRow *row = t->rows->pdata[r];
    WCell *keep = r == s->r0 ? o : NULL;
    for (int k = (int)row->cells->len - 1; k >= 0; k--) {
      WCell *c = row->cells->pdata[k];
      if (c->col < s->c0 || c->col > s->c1 || c == keep) continue;
      if (!keep && c->col == s->c0) { keep = c; continue; }
      remove_cell(row, k);
    }
    if (!keep) continue;
    set_span(keep, s->c1 - s->c0 + 1);
    set_vmerge(keep, s->r1 == s->r0 ? 0 : r == s->r0 ? 1 : 2);
    if (keep != o && !wf_empty(keep->flow)) {
      WCell *blank = cell_like(d, keep);
      WFlow *f = keep->flow;
      keep->flow = blank->flow; keep->buf = blank->buf; keep->flow->cell = keep;
      blank->flow = f; blank->buf = f->b;
      cell_free(blank);
    }
  }
}

static void split(WDoc *d, WTable *t, WCell *c) {
  int r0 = c->row, nr = c->rowspan, span = c->span, col = c->col;
  if (nr <= 1 && span <= 1) {
    full_grid(d, t);
    int w = g_array_index(t->cols, int, col), a = w / 2, b = w - a;
    for (guint r = 0; r < t->rows->len; r++) {
      int idx;
      WCell *x = cell_in_row(t, r, col, &idx);
      if (!x) { WRow *row = t->rows->pdata[r]; if (col < row->before) row->before++; continue; }
      if (x != c) { set_span(x, x->span + 1); continue; }
      WCell *n = cell_like(d, c);
      set_span(n, 1);
      g_ptr_array_insert(((WRow *)t->rows->pdata[r])->cells, idx + 1, n);
      wrap_new_cells(t->rows->pdata[r], idx + 1, 1);
    }
    g_array_index(t->cols, int, col) = a;
    g_array_insert_val(t->cols, col + 1, b);
    return;
  }
  for (int r = r0; r < r0 + nr; r++) {
    int idx;
    WCell *x = cell_in_row(t, r, col, &idx);
    if (!x) continue;
    set_vmerge(x, 0);
    set_span(x, 1);
    for (int k = 1; k < span; k++) {
      WCell *n = cell_like(d, c);
      set_span(n, 1);
      g_ptr_array_insert(((WRow *)t->rows->pdata[r])->cells, idx + k, n);
    }
    wrap_new_cells(t->rows->pdata[r], idx + 1, span - 1);
  }
}

gboolean wtab_can(WDoc *d, const WSel *s, WTabOp op) {
  if (!s->t || s->t->readonly || !d->editing) return FALSE;
  WSel n = *s;
  norm(&n);
  WCell *c = wtab_at(n.t, n.r0, n.c0);
  gboolean one = c && c->row == n.r0 && c->col == n.c0 && c->rowspan == n.r1 - n.r0 + 1 && c->span == n.c1 - n.c0 + 1;
  if (op == WT_MERGE) return !one;
  if (op == WT_SPLIT) return one;
  return TRUE;
}

static WFlow *first_flow(WTable *t, int r, int c) {
  if (!t->rows->len) return NULL;
  r = CLAMP(r, 0, (int)t->rows->len - 1);
  WCell *x = NULL;
  for (c = CLAMP(c, 0, wtab_ncols(t) - 1); c >= 0 && !x; c--) x = wtab_at(t, r, c);
  return x ? x->flow : NULL;
}

static gboolean col_cell(WCell *c, int col) { return c->col == col && c->span == 1; }

static void mark_cols(WDoc *d, WTable *t, int c0, int c1, const char *el) {
  if (!wr_on(d)) return;
  char *s = wr_stamp(d, el), *x = g_strdup_printf("<%s/>", s);
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *c = row->cells->pdata[k];
      if (c->col >= c0 && c->col + c->span - 1 <= c1) tcpr_set(c, el, x);
    }
  }
  g_free(x);
  g_free(s);
  d->has_rev = TRUE;
}

static void mark_col(WDoc *d, WTable *t, int col, const char *el) { mark_cols(d, t, col, col, el); }

const char *wtab_col_mark(WTable *t, int col, const char *el) {
  char open[24];
  const char *r = NULL;
  g_snprintf(open, sizeof open, "<%s ", el);
  for (guint i = 0; i < t->rows->len; i++) {
    WRow *row = t->rows->pdata[i];
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *c = row->cells->pdata[k];
      if (!col_cell(c, col)) continue;
      const char *p = c->tcpr ? strstr(c->tcpr, open) : NULL;
      if (!p) return NULL;
      if (!r) r = p;
    }
  }
  return r;
}

static void erase_cols(WDoc *d, WTable *t, int at, int n) {
  wu_begin(d);
  for (int c = at + n - 1; c >= at; c--) {
    const char *in = wtab_col_mark(t, c, "w:cellIns");
    char *tag = in ? g_strndup(in, strcspn(in, ">")) : NULL;
    WTag w = {.who = tag ? wr_who(tag) : NULL};
    gboolean own = tag && wr_mine(d, &w), bare = TRUE;
    g_free(tag);
    for (guint r = 0; r < t->rows->len && bare; r++) {
      WRow *row = t->rows->pdata[r];
      for (guint k = 0; k < row->cells->len; k++) if (col_cell(row->cells->pdata[k], c)) bare = FALSE;
    }
    if ((own || bare) && wtab_ncols(t) > 1) {
      d->rev_raw++;
      if (own) wtab_uninsert_col(d, t, c); else wtab_change(d, t, WT_DEL_COL, c, 1);
      d->rev_raw--;
      n--;
    }
  }
  for (guint r = 0; r < t->rows->len && n > 0; r++) {
    WRow *row = t->rows->pdata[r];
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *x = row->cells->pdata[k];
      if (x->col < at || x->col + x->span > at + n) continue;
      GtkTextIter s, e;
      wu_attach(d, x->buf);
      gtk_text_buffer_get_start_iter(x->buf, &s);
      gtk_text_buffer_get_iter_at_offset(x->buf, &e, MAX(0, gtk_text_buffer_get_char_count(x->buf) - 1));
      wr_erase(d, x->buf, &s, &e);
    }
  }
  if (n > 0) {
    WTable *before = wtab_state(d, t);
    mark_cols(d, t, at, at + n - 1, "w:cellDel");
    table_dirty(t);
    wu_table(d, t, before);
  }
  wu_end(d);
}

static gboolean cell_stays(WTable *t, int r, int c) {
  WCell *x = wtab_at(t, r, c);
  const char *pr = r < (int)t->rows->len ? ((WRow *)t->rows->pdata[r])->trpr : NULL;
  return x && !(pr && strstr(pr, "<w:del ")) && !(x->tcpr && strstr(x->tcpr, "<w:cellDel "));
}

void wtab_do(WDoc *d, WSel s, WTabOp op) {
  WTable *t = s.t;
  if (!t || !t->rows->len || !wtab_ncols(t)) return;
  clamp_sel(&s);
  if (!wtab_can(d, &s, op)) return;
  int rows = t->rows->len, cols = wtab_ncols(t), r = s.r0, c = s.c0;
  if (op == WT_MERGE || op == WT_SPLIT) norm(&s);
  if (op == WT_DEL_TABLE || (op == WT_DEL_ROW && s.r0 == 0 && s.r1 >= rows - 1) || (op == WT_DEL_COL && s.c0 == 0 && s.c1 >= cols - 1)) {
    d->csel.t = NULL;
    we_delete_obj(d, t->obj);
    return;
  }
  if (wr_on(d) && (op == WT_DEL_ROW || op == WT_DEL_COL)) {
    wu_begin(d);
    d->csel.t = NULL;
    gboolean row = op == WT_DEL_ROW;
    wtab_change(d, t, op, row ? s.r0 : s.c0, row ? s.r1 - s.r0 + 1 : s.c1 - s.c0 + 1);
    WFlow *f = NULL;
    for (int i = row ? r : c, n = row ? (int)t->rows->len : wtab_ncols(t); i < n && !f; i++) if (cell_stays(t, row ? i : r, row ? c : i)) f = first_flow(t, row ? i : r, row ? c : i);
    for (int i = row ? r : c; i >= 0 && !f; i--) if (cell_stays(t, row ? i : r, row ? c : i)) f = first_flow(t, row ? i : r, row ? c : i);
    if (!f) f = first_flow(t, r, c);
    wv_set_flow(d, f ? f : d->body);
    wu_end(d);
    return;
  }
  wu_begin(d);
  WTable *before = wtab_state(d, t);
  switch (op) {
  case WT_ROW_ABOVE: insert_row(d, t, s.r0, FALSE); if (wr_on(d)) wr_rows_inserted(d, t, s.r0, s.r0); break;
  case WT_ROW_BELOW: insert_row(d, t, s.r1, TRUE); r = s.r1 + 1; if (wr_on(d)) wr_rows_inserted(d, t, r, r); break;
  case WT_COL_LEFT: insert_col(d, t, s.c0, s.c0); wtab_finish(t); mark_col(d, t, s.c0, "w:cellIns"); break;
  case WT_COL_RIGHT: insert_col(d, t, s.c1 + 1, s.c1); c = s.c1 + 1; wtab_finish(t); mark_col(d, t, c, "w:cellIns"); break;
  case WT_DEL_ROW: delete_rows(d, t, s.r0, s.r1); break;
  case WT_DEL_COL: delete_cols(d, t, s.c0, s.c1); break;
  case WT_MERGE: merge(d, &s); r = s.r0; c = s.c0; break;
  case WT_SPLIT: split(d, t, wtab_at(t, s.r0, s.c0)); r = s.r0; c = s.c0; break;
  default: break;
  }
  wtab_finish(t);
  if (op != WT_ROW_ABOVE && op != WT_ROW_BELOW && op != WT_DEL_ROW) fix_widths(t);
  table_dirty(t);
  wu_table(d, t, before);
  d->csel.t = NULL;
  WFlow *f = first_flow(t, r, c);
  wv_set_flow(d, f ? f : d->body);
  wu_end(d);
}

void wtab_change(WDoc *d, WTable *t, WTabOp op, int at, int n) {
  if (t->readonly || n < 1 || !t->rows->len) return;
  if (wr_on(d) && op == WT_DEL_ROW) { wu_begin(d); wr_erase_rows(d, t, at, at + n - 1); wu_end(d); return; }
  if (wr_on(d) && op == WT_DEL_COL) { erase_cols(d, t, at, n); return; }
  wu_begin(d);
  WTable *before = wtab_state(d, t);
  if (op == WT_DEL_ROW) delete_rows(d, t, at, at + n - 1);
  else if (op == WT_DEL_COL) delete_cols(d, t, at, at + n - 1);
  else if (op == WT_ROW_ABOVE) {
    int like = at > 1 || (at == 1 && t->rows->len < 2) ? at - 1 : at;
    for (int i = 0; i < n; i++) insert_row(d, t, like, like < at);
    if (wr_on(d)) wr_rows_inserted(d, t, like < at ? like + 1 : like, (like < at ? like + 1 : like) + n - 1);
  } else for (int i = 0; i < n; i++) { insert_col(d, t, at, at > 0 ? at - 1 : 0); wtab_finish(t); mark_col(d, t, at, "w:cellIns"); }
  wtab_finish(t);
  if (op != WT_DEL_ROW && op != WT_ROW_ABOVE) fix_widths(t);
  table_dirty(t);
  wu_table(d, t, before);
  wu_end(d);
}

WTable *wtab_new_like(WDoc *d, WTable *like, int rows, int cols, int width) {
  WTable *t = wtab_new_simple(d, 1, cols, width);
  while (t->rows->len) { row_free(t->rows->pdata[0]); g_ptr_array_remove_index(t->rows, 0); }
  g_free(t->tblpr);
  t->tblpr = drop_el(drop_el(drop_el(g_strdup(like->tblpr), "w:tblpPr"), "w:tblCaption"), "w:tblPrChange");
  memcpy(t->bdr, like->bdr, sizeof t->bdr);
  memcpy(t->bdr_col, like->bdr_col, sizeof t->bdr_col);
  t->own_bdr = like->own_bdr;
  t->style = like->style;
  t->look = like->look;
  t->ind = like->ind;
  t->jc = like->jc;
  t->mar_l = like->mar_l; t->mar_r = like->mar_r; t->mar_t = like->mar_t; t->mar_b = like->mar_b;
  int n = like->rows->len;
  for (int r = 0; r < rows; r++) {
    WRow *src = like->rows->pdata[!r ? 0 : n > 2 ? n / 2 : n - 1], *row = g_new0(WRow, 1);
    row->cells = g_ptr_array_new();
    if (!r) { row->trpr = drop_el(drop_el(drop_el(drop_el(g_strdup(src->trpr), "w:cnfStyle"), "w:ins"), "w:del"), "w:trPrChange"); row->header = src->header; }
    row->cant_split = src->cant_split && !r;
    for (int c = 0; c < cols; c++) {
      WCell *cl = cell_like(d, src->cells->pdata[MIN(c, (int)src->cells->len - 1)]);
      set_span(cl, 1);
      g_ptr_array_add(row->cells, cl);
    }
    g_ptr_array_add(t->rows, row);
  }
  wtab_finish(t);
  fix_widths(t);
  return t;
}

void wtab_set_widths(WTable *t, const double *part, int width) {
  for (guint i = 0; i < t->cols->len; i++) g_array_index(t->cols, int, i) = MAX(300, (int)(width * part[i]));
  fix_widths(t);
}

void wtab_uninsert_col(WDoc *d, WTable *t, int c) {
  wu_begin(d);
  int total = 0, w = c < (int)t->cols->len ? g_array_index(t->cols, int, c) : 0;
  for (guint i = 0; i < t->cols->len; i++) total += g_array_index(t->cols, int, i);
  wtab_change(d, t, WT_DEL_COL, c, 1);
  if (w > 0 && total > w) {
    WTable *before = wtab_state(d, t);
    double k = (double)total / (total - w), at = 0;
    int was = 0;
    for (guint i = 0; i < t->cols->len; i++) {
      int *v = &g_array_index(t->cols, int, i), now;
      at += *v * k;
      now = (int)(at + .5);
      *v = now - was;
      was = now;
    }
    wtab_finish(t);
    fix_widths(t);
    table_dirty(t);
    wu_table(d, t, before);
  }
  wu_end(d);
}

static void shade_cells(WSel s, const char *hex) {
  for (guint r = s.r0; (int)r <= s.r1 && r < s.t->rows->len; r++) {
    WRow *row = s.t->rows->pdata[r];
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *c = row->cells->pdata[k];
      if (c->col > s.c1 || c->col + c->span <= s.c0) continue;
      char b[96];
      const char *st = c->ts ? c->ts->shade : NULL;
      gboolean none = !hex && st && *st;
      c->shade = hex ? g_intern_string(hex) : none ? "" : NULL;
      g_snprintf(b, sizeof b, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%s\"/>", hex ? hex : "auto");
      tcpr_set(c, "w:shd", hex || none ? b : NULL);
    }
  }
}

void wtab_fill_head(WDoc *d, WSel s, const char *hex) { shade_cells(s, hex); }

void wtab_shade(WDoc *d, WSel s, const char *hex) {
  if (!s.t || s.t->readonly) return;
  norm(&s);
  wu_begin(d);
  WTable *before = wtab_state(d, s.t);
  shade_cells(s, hex);
  table_dirty(s.t);
  wu_table(d, s.t, before);
  wu_end(d);
}

void wtab_set_col(WDoc *d, WTable *t, int border, double dx) {
  int n = wtab_ncols(t), tw = (int)round(dx * 15);
  if (t->readonly || border < 1 || border > n || !tw) return;
  wu_begin(d);
  WTable *before = wtab_state(d, t);
  full_grid(d, t);
  int *a = &g_array_index(t->cols, int, border - 1), *b = border < n ? &g_array_index(t->cols, int, border) : NULL;
  tw = MAX(tw, 240 - *a);
  if (b) tw = MIN(tw, *b - 240);
  *a += tw;
  if (b) *b -= tw;
  wtab_finish(t);
  fix_widths(t);
  table_dirty(t);
  wu_table(d, t, before);
  wu_end(d);
}

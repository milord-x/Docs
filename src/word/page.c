#include "word.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define GAP 28
#define NOTE_SEP 13.0

typedef struct WPgState {
  int par, line, row;
  int sect;
  int col;
  double y, band, band_max;
  double limit;
  double gap;
  gboolean fresh;
  gboolean hard;
  int num;
  int sect_page;
  WNote *carry; double carry_from, carry_w;
  double reserve;
  gboolean started;
  int chain_ok;
  int endnote;
  gboolean done;
} St;

static void sect_free(gpointer p) {
  WSect *s = p;
  for (int i = 0; i < 6; i++) g_free(s->rid[i]);
  g_free(s);
}

static double at(const char *x, const char *el, const char *attr, double def) {
  char b[32];
  return wu_attr(x, el, attr, b, sizeof b) ? atof(b) : def;
}

void wpg_sect_xml(WDoc *d, WSect *s, const char *x) {
  char b[64];
  memset(s, 0, sizeof *s);
  double w = at(x, "w:pgSz", "w:w", d->pg_w), h = at(x, "w:pgSz", "w:h", d->pg_h);
  double l = at(x, "w:pgMar", "w:left", d->mar_l), r = at(x, "w:pgMar", "w:right", d->mar_r);
  double t = at(x, "w:pgMar", "w:top", d->mar_t), m = at(x, "w:pgMar", "w:bottom", d->mar_b);
  if (w < 2000 || w > 40000) w = 11906;
  if (h < 2000 || h > 40000) h = 16838;
  l += at(x, "w:pgMar", "w:gutter", 0);
  if (l + r > w - 720) l = r = MIN(1134, w / 6);
  s->fix_t = t < 0; s->fix_b = m < 0;
  t = fabs(t); m = fabs(m);
  if (t + m > h - 720) t = m = MIN(1134, h / 6);
  s->pg_w = TW(w); s->pg_h = TW(h); s->mar_l = TW(l); s->mar_r = TW(r); s->mar_t = TW(t); s->mar_b = TW(m);
  s->hdr = TW(at(x, "w:pgMar", "w:header", 708));
  s->ftr = TW(at(x, "w:pgMar", "w:footer", 708));
  if (wu_attr(x, "w:type", "w:val", b, sizeof b))
    s->type = !strcmp(b, "continuous") ? 1 : !strcmp(b, "oddPage") ? 2 : !strcmp(b, "evenPage") ? 3 : !strcmp(b, "nextColumn") ? 4 : 0;
  s->title = x && strstr(x, "<w:titlePg") && !(wu_attr(x, "w:titlePg", "w:val", b, sizeof b) && (!strcmp(b, "0") || !strcmp(b, "false")));
  s->num_start = (int)at(x, "w:pgNumType", "w:start", -1);
  if (wu_attr(x, "w:pgNumType", "w:fmt", b, sizeof b))
    s->num_fmt = !strcmp(b, "lowerRoman") ? NF_LROMAN : !strcmp(b, "upperRoman") ? NF_UROMAN : !strcmp(b, "lowerLetter") ? NF_LLETTER
               : !strcmp(b, "upperLetter") ? NF_ULETTER : NF_DECIMAL;
  double tw = s->pg_w - s->mar_l - s->mar_r, gap = TW(at(x, "w:cols", "w:space", 720));
  s->ncol = CLAMP((int)at(x, "w:cols", "w:num", 1), 1, 12);
  s->col_line = wu_attr(x, "w:cols", "w:sep", b, sizeof b) && (b[0] == '1' || b[0] == 't');
  const char *c = x ? strstr(x, "<w:cols") : NULL, *ce = c ? strstr(c, "</w:cols>") : NULL, *self = c ? strchr(c, '>') : NULL;
  int k = 0;
  double px = 0;
  if (ce && self && self[-1] != '/')
    for (const char *p = c + 7; k < s->ncol && (p = strstr(p, "<w:col ")) && p < ce; p += 6) {
      s->col_w[k] = TW(at(p, "w:col", "w:w", tw * 15 / s->ncol));
      s->col_x[k] = px;
      px += s->col_w[k++] + TW(at(p, "w:col", "w:space", 0));
    }
  if (k < s->ncol || s->ncol == 1) {
    double cw = MAX(24, (tw - gap * (s->ncol - 1)) / s->ncol);
    for (k = 0; k < s->ncol; k++) { s->col_w[k] = cw; s->col_x[k] = k * (cw + gap); }
  }
  static const char *els[] = {"<w:headerReference", "<w:footerReference"};
  for (int f = 0; f < 2; f++)
    for (const char *p = x; p && (p = strstr(p, els[f])); p += 10) {
      char id[64];
      if (!wu_attr(p, els[f] + 1, "r:id", id, sizeof id)) continue;
      int i = 0;
      if (wu_attr(p, els[f] + 1, "w:type", b, sizeof b)) i = !strcmp(b, "first") ? 1 : !strcmp(b, "even") ? 2 : 0;
      g_free(s->rid[f * 3 + i]);
      s->rid[f * 3 + i] = g_strdup(id);
    }
}

static WPart *part_by_rid(WDoc *d, const char *rid) {
  const char *t = rid ? g_hash_table_lookup(d->rels, rid) : NULL;
  if (!t) return NULL;
  char *base = g_path_get_basename(t);
  WPart *r = NULL;
  for (guint i = 0; i < d->parts->len && !r; i++) {
    WPart *p = d->parts->pdata[i];
    char *b = g_path_get_basename(p->path);
    if (!strcmp(b, base)) r = p;
    g_free(b);
  }
  g_free(base);
  return r;
}

static gint sect_cmp(gconstpointer a, gconstpointer b) { return (*(WSect *const *)a)->end_line - (*(WSect *const *)b)->end_line; }

static void read_sects(WDoc *d) {
  g_ptr_array_set_size(d->sects, 0);
  GHashTableIter hi;
  gpointer v;
  int n = wf_lines(d->body);
  g_hash_table_iter_init(&hi, d->tags);
  while (g_hash_table_iter_next(&hi, NULL, &v)) {
    WTag *t = wt_info(v);
    if (!t || t->kind != WK_SECT) continue;
    GtkTextIter it;
    gtk_text_buffer_get_start_iter(d->buf, &it);
    if (!gtk_text_iter_has_tag(&it, v) && !gtk_text_iter_forward_to_tag_toggle(&it, v)) continue;
    while (gtk_text_iter_has_tag(&it, v)) {
      GtkTextIter e = it;
      if (!gtk_text_iter_ends_line(&e)) gtk_text_iter_forward_to_line_end(&e);
      if (gtk_text_iter_get_char(&e) != 0x2029 && gtk_text_iter_has_tag(&e, v)) {
        WSect *s = g_new0(WSect, 1);
        wpg_sect_xml(d, s, t->s);
        s->tag = v;
        s->end_line = gtk_text_iter_get_line(&e);
        g_ptr_array_add(d->sects, s);
      }
      if (!gtk_text_iter_forward_line(&it)) break;
      if (!gtk_text_iter_has_tag(&it, v) && !gtk_text_iter_forward_to_tag_toggle(&it, v)) break;
    }
  }
  g_ptr_array_sort(d->sects, sect_cmp);
  WSect *last = d->sects->len ? g_ptr_array_index(d->sects, d->sects->len - 1) : NULL;
  if (!last || last->end_line < n - 1) {
    WSect *s = g_new0(WSect, 1);
    wpg_sect_xml(d, s, d->body_sectpr);
    s->end_line = n - 1;
    g_ptr_array_add(d->sects, s);
  }
  if (d->extra_refs) {
    WSect *s = d->sects->pdata[0], x = {0};
    char *xml = g_strdup_printf("<w:sectPr>%s</w:sectPr>", d->extra_refs->str);
    wpg_sect_xml(d, &x, xml);
    for (int k = 0; k < 6; k++) { if (!s->rid[k]) s->rid[k] = x.rid[k]; else g_free(x.rid[k]); }
    g_free(xml);
  }
  for (guint i = 0; i < d->sects->len; i++) {
    WSect *s = d->sects->pdata[i], *p = i ? d->sects->pdata[i - 1] : NULL;
    for (int k = 0; k < 6; k++) {
      s->part[k] = part_by_rid(d, s->rid[k]);
      if (!s->part[k] && p) s->part[k] = p->part[k];
    }
  }
}

static void page_unview(WPage *p) {
  if (p->pvs) g_array_unref(p->pvs);
  if (p->boxes) g_array_unref(p->boxes);
  p->pvs = p->boxes = NULL;
}

static void clear_frags(WPage *p) {
  for (guint i = 0; i < p->frags->len; i++) wtf_free(g_array_index(p->frags, WFrag, i).tf);
  g_array_set_size(p->frags, 0);
}

static void page_free(gpointer q) {
  WPage *p = q;
  clear_frags(p);
  page_unview(p);
  g_array_unref(p->frags); g_array_unref(p->notes); g_array_unref(p->floats); g_array_unref(p->excl); g_array_unref(p->cols);
  g_free(p->st);
  g_free(p);
}

void wpg_init(WDoc *d) {
  d->pages = g_ptr_array_new_with_free_func(page_free);
  d->sects = g_ptr_array_new_with_free_func(sect_free);
  d->dirty_line = 0;
}

void wpg_free(WDoc *d) {
  if (d->pages) g_ptr_array_unref(d->pages);
  if (d->sects) g_ptr_array_unref(d->sects);
  g_clear_pointer(&d->pg_st, g_free);
  d->pages = d->sects = NULL;
}

static WFrame frame_of(WSect *s) { return (WFrame){0, 0, s->pg_w, s->pg_h, s->mar_l, s->mar_r, s->mar_t, s->mar_b}; }

static double part_height(WDoc *d, WSect *s, WPart *p, gboolean footer) {
  if (!p) return 0;
  double w = s->pg_w - s->mar_l - s->mar_r;
  WFrame f = frame_of(s);
  f.pg_x = -s->mar_l;
  f.pg_y = -s->hdr;
  double h = wf_layout(p->flow, w, &f);
  if (footer && p->flow->floats && p->flow->floats->len) {
    f.pg_y = -(s->pg_h - s->ftr - h);
    p->flow->dirty = TRUE;
    h = wf_layout(p->flow, w, &f);
  }
  return h;
}

static WPage *cur(WDoc *d) { return g_ptr_array_index(d->pages, d->pages->len - 1); }

static void add_col_box(WDoc *d, St *st) {
  WPage *p = cur(d);
  WSect *s = d->sects->pdata[st->sect];
  WBox b = {d->body, WB_BODY, s->mar_l + s->col_x[st->col], st->band, s->col_w[st->col], p->bottom - st->band, -1, NULL, s->col_line && st->col > 0};
  g_array_append_val(p->cols, b);
}

static void stack_notes(WDoc *d, St *st);
static void place_carry(WDoc *d, St *st);

static WPage *new_page(WDoc *d, St *st) {
  WSect *s = d->sects->pdata[st->sect];
  WPage *prev = d->pages->len ? cur(d) : NULL;
  WPage *p = g_new0(WPage, 1);
  p->frags = g_array_new(FALSE, FALSE, sizeof(WFrag));
  p->notes = g_array_new(FALSE, FALSE, sizeof(WNoteV));
  p->floats = g_array_new(FALSE, FALSE, sizeof(WFloatV));
  p->excl = g_array_new(FALSE, FALSE, sizeof(WExcl));
  p->cols = g_array_new(FALSE, FALSE, sizeof(WBox));
  p->st = g_memdup2(st, sizeof *st);
  p->par0 = st->par;
  p->resumable = st->row < 0 && !st->carry && st->endnote < 0 && !st->limit;
  p->sect = st->sect;
  p->w = s->pg_w;
  p->h = s->pg_h;
  p->y = prev ? prev->y + prev->h + GAP : GAP;
  st->num = st->sect_page == 0 && s->num_start >= 0 ? s->num_start : st->num + 1;
  if (st->sect_page == 0 && ((s->type == 2 && st->num % 2 == 0) || (s->type == 3 && st->num % 2))) st->num++;
  p->num = st->num;
  p->label = wn_special(s->num_fmt, p->num);
  d->fld_page = p->label;
  st->sect_page++;
  int which = s->title && st->sect_page == 1 ? 1 : d->even_odd && p->num % 2 == 0 ? 2 : 0;
  p->hdr = s->part[which];
  p->ftr = s->part[3 + which];
  p->hdr_h = part_height(d, s, p->hdr, FALSE);
  p->ftr_h = part_height(d, s, p->ftr, TRUE);
  p->top = s->mar_t;
  p->bottom = p->h - s->mar_b;
  if (p->hdr && !s->fix_t && !wf_empty(p->hdr->flow)) p->top = MAX(p->top, s->hdr + p->hdr_h);
  if (p->ftr && !s->fix_b && !wf_empty(p->ftr->flow)) p->bottom = MIN(p->bottom, p->h - s->ftr - p->ftr_h);
  if (p->bottom < p->top + 60) { p->top = MIN(p->top, p->h * 0.5); p->bottom = MAX(p->bottom, p->top + 60); }
  p->ftr_y = p->h - s->ftr - p->ftr_h;
  p->notes_y = p->bottom;
  g_ptr_array_add(d->pages, p);
  d->canvas_w = MAX(d->canvas_w, p->w);
  st->col = 0;
  st->y = st->band = st->band_max = p->top;
  st->fresh = TRUE;
  st->limit = 0;
  st->gap = 0;
  st->reserve = 0;
  st->started = TRUE;
  add_col_box(d, st);
  stack_notes(d, st);
  place_carry(d, st);
  return p;
}

static double bottom_of(WDoc *d, St *st) {
  WPage *p = cur(d);
  return st->limit > 0 ? MIN(p->notes_y, st->band + st->limit) : p->notes_y;
}

static WPage *next_col(WDoc *d, St *st) {
  WSect *s = d->sects->pdata[st->sect];
  st->band_max = MAX(st->band_max, st->y);
  st->hard = FALSE;
  if (st->col + 1 < s->ncol) {
    st->col++;
    st->y = st->band;
    st->fresh = TRUE;
    st->gap = 0;
    add_col_box(d, st);
    stack_notes(d, st);
    place_carry(d, st);
    return cur(d);
  }
  return new_page(d, st);
}

static double col_notes(WPage *p, int sect, int col) {
  double h = 0;
  for (guint i = 0; i < p->notes->len; i++) {
    WNoteV *v = &g_array_index(p->notes, WNoteV, i);
    if (!v->n->end && v->sect == sect && v->col == col) h += (h > 0 ? 0 : NOTE_SEP) + v->to - v->from;
  }
  return h;
}

static gboolean mixed_notes(WPage *p, int sect) {
  for (guint i = 0; i < p->notes->len; i++) { WNoteV *v = &g_array_index(p->notes, WNoteV, i); if (!v->n->end && v->sect != sect) return TRUE; }
  return FALSE;
}

static double sect_notes(WDoc *d, WPage *p, int sect) {
  double h = 0;
  for (int c = 0; c < ((WSect *)d->sects->pdata[sect])->ncol; c++) h = MAX(h, col_notes(p, sect, c));
  return h;
}

static double note_slack(WDoc *d, St *st, WPage *p) {
  return mixed_notes(p, st->sect) ? MAX(st->reserve, sect_notes(d, p, st->sect)) - col_notes(p, st->sect, st->col) : 0;
}

static void stack_notes(WDoc *d, St *st) {
  WPage *p = cur(d);
  gboolean mixed = mixed_notes(p, st->sect);
  double below = 0;
  for (int k = st->sect; k >= p->sect; k--) {
    for (int c = 0; c < ((WSect *)d->sects->pdata[k])->ncol; c++) {
      double y = p->bottom - below - col_notes(p, k, c) + NOTE_SEP;
      gboolean first = TRUE;
      for (guint i = 0; i < p->notes->len; i++) {
        WNoteV *v = &g_array_index(p->notes, WNoteV, i);
        if (v->n->end || v->sect != k || v->col != c) continue;
        v->y = y;
        v->rule = first;
        first = FALSE;
        y += v->to - v->from;
      }
    }
    double h = sect_notes(d, p, k);
    below += k == st->sect && mixed ? MAX(h, st->reserve) : h;
  }
  p->notes_y = p->bottom - (mixed ? below : col_notes(p, st->sect, st->col));
}

static void place_note(WDoc *d, St *st, WNote *n, double from, double limit_top) {
  WPage *p = cur(d);
  WSect *s = d->sects->pdata[st->sect];
  double w = s->col_w[st->col], h = wf_layout(n->flow, w, NULL), need = h - from;
  double sep = col_notes(p, st->sect, st->col) > 0 ? 0 : NOTE_SEP, room = p->notes_y + note_slack(d, st, p) - sep - limit_top, to = h;
  if (need > room) {
    to = wf_break(n->flow, from, MAX(0, room));
    if (to <= from + 0.5) {
      if (from > 0 || room > 40) to = h;
      else { st->carry = n; st->carry_from = from; st->carry_w = w; return; }
    }
    if (to < h - 0.5) { st->carry = n; st->carry_from = to; st->carry_w = w; }
  }
  WNoteV v = {n, 0, from, to, s->mar_l + s->col_x[st->col], w, st->sect, st->col, FALSE};
  g_array_append_val(p->notes, v);
  stack_notes(d, st);
}

static double same_place(WFlow *f, double from, double w0, double w1) {
  if (from <= 0 || fabs(w0 - w1) < 0.5) return from;
  wf_layout(f, w0, NULL);
  int par = -1, at = 0;
  for (guint i = 0; f->pars && i < f->pars->len && par < 0; i++) {
    WPar *q = f->pars->pdata[i];
    if (q && (q->table || !q->n) && q->y >= from - 0.5) par = i;
    for (int l = 0; q && !q->table && l < q->n && par < 0; l++) if (q->y + q->l[l].y >= from - 0.5) { par = i; at = q->l[l].start; }
  }
  double h = wf_layout(f, w1, NULL);
  if (par < 0 || par >= (int)f->pars->len || !f->pars->pdata[par]) return h;
  WPar *q = f->pars->pdata[par];
  if (q->table || !q->n) return q->y;
  int l = 0;
  while (l + 1 < q->n && q->l[l + 1].start <= at) l++;
  return q->y + q->l[l].y;
}

static void place_carry(WDoc *d, St *st) {
  WNote *n = st->carry;
  if (!n) return;
  WPage *p = cur(d);
  st->carry = NULL;
  double from = same_place(n->flow, st->carry_from, st->carry_w, ((WSect *)d->sects->pdata[st->sect])->col_w[st->col]);
  place_note(d, st, n, from, st->band + (p->bottom - st->band) * 0.3);
}

static double note_room(WDoc *d, St *st, WNote *n) {
  return wf_layout(n->flow, ((WSect *)d->sects->pdata[st->sect])->col_w[st->col], NULL);
}

static void cell_notes(WFlow *f, double from, double to, GPtrArray *out) {
  for (guint i = 0; f->pars && i < f->pars->len; i++) {
    WPar *q = f->pars->pdata[i];
    if (!q) continue;
    if (q->tf) { for (guint k = 0; k < q->tf->cv->len; k++) { WCellV *v = &g_array_index(q->tf->cv, WCellV, k); cell_notes(v->c->flow, 0, 1e9, out); } continue; }
    for (int k = 0; q->notes && k < q->no; k++) {
      WObj *o = q->o[k].o;
      if (!o || !o->note || o->note->end) continue;
      int l = 0;
      while (l + 1 < q->n && q->o[k].idx >= q->l[l + 1].start) l++;
      double y = q->y + q->l[l].y + q->l[l].h / 2;
      if (y >= from && y < to) g_ptr_array_add(out, o->note);
    }
  }
}

static void add_frag(WDoc *d, St *st, int par, int l0, int l1, double h, WTFrag *tf) {
  WSect *s = d->sects->pdata[st->sect];
  WFrag f = {par, l0, l1, s->mar_l + s->col_x[st->col], st->y, h, tf};
  g_array_append_val(cur(d)->frags, f);
}

static double chain_height(WDoc *d, int par, double w, int end) {
  double h = 0, gap = 0;
  for (int i = par, k = 0; i <= end && k < 12; i++, k++) {
    WPar *p = wf_par(d->body, i, w, NULL, 0);
    if (i + 1 <= end) wf_par(d->body, i + 1, w, NULL, 0);
    double sb, sa;
    wf_gap(d->body, i, &sb, &sa);
    h += gap + sb;
    gap = sa;
    if (p->brk || p->page_before) return h;
    if (!p->keep_next || p->table) {
      if (p->table) {
        if (p->table->rows->len) h += ((WRow *)p->table->rows->pdata[0])->h;
      } else h += p->keep_lines || p->n <= 3 ? p->h : p->l[1].y + p->l[1].h;
      return h;
    }
    h += p->h;
  }
  return h;
}

static GArray *excl_for(WPage *pg, double x, double y, double h) {
  GArray *r = NULL;
  for (guint i = 0; i < pg->excl->len; i++) {
    WExcl q = g_array_index(pg->excl, WExcl, i);
    if (q.y1 <= y || q.y0 > y + h + 60) continue;
    q.x0 -= x; q.x1 -= x; q.y0 -= y; q.y1 -= y;
    if (!r) r = g_array_new(FALSE, FALSE, sizeof(WExcl));
    g_array_append_val(r, q);
  }
  return r;
}

static gboolean place_floats(WDoc *d, St *st, WPar *p, double y) {
  WPage *pg = cur(d);
  WSect *s = d->sects->pdata[st->sect];
  WFrame fr = frame_of(s);
  gboolean again = FALSE;
  for (int k = 0; k < p->no; k++) {
    WObj *o = p->o[k].o;
    if (!o || !o->floating || !wo_drawn(o)) continue;
    gboolean have = FALSE;
    for (guint i = 0; i < pg->floats->len; i++) if (g_array_index(pg->floats, WFloatV, i).o == o) have = TRUE;
    if (have) continue;
    WFloatV v = {o, 0, 0, EMU(o->g.cx), EMU(o->g.cy), 0};
    wf_float_pos(o, &fr, s->mar_l + s->col_x[st->col], s->col_w[st->col], y, &v.x, &v.y);
    if (o->g.rel_v == WREL_PARA || o->g.rel_v == WREL_LINE) v.y = MAX(0, MIN(v.y, pg->h - MIN(v.h, pg->h)));
    g_array_append_val(pg->floats, v);
    if (o->g.wrap == WWRAP_NONE) continue;
    WExcl q = {v.x - EMU(o->dist[0]), v.y - EMU(o->dist[1]), v.x + v.w + EMU(o->dist[2]), v.y + v.h + EMU(o->dist[3]),
               o->g.wrap == WWRAP_TOPBOTTOM};
    g_array_append_val(pg->excl, q);
    for (guint i = 0; i < pg->frags->len; i++) {
      WFrag *f = &g_array_index(pg->frags, WFrag, i);
      if (f->y < q.y1 && f->y + f->h > q.y0 + 1 && f->x < q.x1 && f->x + s->col_w[st->col] > q.x0) again = TRUE;
    }
  }
  return again;
}

static void restart_page(WDoc *d, St *st) {
  WPage *p = cur(d);
  St *o = p->st;
  GArray *cols = p->cols;
  clear_frags(p);
  g_array_set_size(p->notes, 0);
  int num = st->num, sp = p->sect == st->sect ? st->sect_page : 1;
  int sect = st->sect;
  *st = *o;
  if (sect != p->sect) sp = o->sect_page + 1;
  st->num = num;
  st->sect_page = sp;
  g_array_set_size(cols, 0);
  st->col = 0;
  st->y = st->band = st->band_max = p->top;
  st->fresh = TRUE;
  st->limit = 0;
  st->gap = 0;
  st->reserve = 0;
  st->started = TRUE;
  add_col_box(d, st);
  stack_notes(d, st);
  place_carry(d, st);
}

static void place_text(WDoc *d, St *st, WSect *s) {
  WPage *pg = cur(d);
  double w = s->col_w[st->col], x = s->mar_l + s->col_x[st->col];
  WPar *p = st->line ? d->body->pars->pdata[st->par] : wf_par(d->body, st->par, w, NULL, 0);
  if (st->line && (!p || !p->valid || fabs(p->wrapped - w) > 0.01)) p = wf_par(d->body, st->par, w, NULL, 0);
  if (st->par < s->end_line) wf_par(d->body, st->par + 1, w, NULL, 0);
  double sb, sa;
  wf_gap(d->body, st->par, &sb, &sa);
  if (st->fresh) sb = wf_before(d->body, st->par);
  if (p->brk && !st->line) {
    add_frag(d, st, st->par, 0, 1, 0, NULL);
    gboolean col = p->brk == WBRK_COLUMN, end = p->para_end;
    st->par++;
    st->line = 0;
    st->gap = 0;
    if (st->par > s->end_line && end) { st->y = bottom_of(d, st); return; }
    if (col) next_col(d, st);
    else new_page(d, st);
    st->hard = TRUE;
    return;
  }
  if (!st->line) {
    if (p->page_before && !(st->fresh && st->col == 0 && st->band <= pg->top + 0.5)) {
      new_page(d, st);
      st->hard = TRUE;
      return;
    }
    double before = st->fresh && !st->hard && st->par > 0 && (d->pages->len > 1 || st->col > 0) && st->band <= pg->top + 0.5 ? 0 : sb;
    double y = st->y + (st->fresh ? 0 : st->gap) + before;
    if (p->keep_next && st->chain_ok <= st->par) {
      double need = chain_height(d, st->par, w, s->end_line);
      int i = st->par;
      while (i <= s->end_line && i < st->par + 12 && ((WPar *)d->body->pars->pdata[i]) && ((WPar *)d->body->pars->pdata[i])->keep_next) i++;
      st->chain_ok = i;
      if (!st->fresh && st->y + st->gap + need > bottom_of(d, st) + 0.5 && need < (pg->bottom - pg->top) * 0.9) { st->chain_ok = 0; next_col(d, st); return; }
      p = d->body->pars->pdata[st->par];
    }
    if (p->floats && place_floats(d, st, p, y) && pg->resumable && !GPOINTER_TO_INT(g_object_get_data(G_OBJECT(d->buf), "od-again"))) {
      g_object_set_data(G_OBJECT(d->buf), "od-again", GINT_TO_POINTER(1));
      restart_page(d, st);
      return;
    }
    GArray *ex = pg->excl->len ? excl_for(pg, x, y, p->h) : NULL;
    if (ex) {
      p = wf_par(d->body, st->par, w, (WExcl *)ex->data, ex->len);
      g_array_unref(ex);
      if (p->n && p->l[0].y > 0 && y + p->l[0].y + p->l[0].h > bottom_of(d, st) && !st->fresh) { next_col(d, st); return; }
    }
    if (st->y + (st->fresh ? 0 : st->gap) + before + (p->n ? p->l[0].h : 0) > bottom_of(d, st) + 0.5 && !st->fresh) { next_col(d, st); return; }
    st->y = y + (p->n ? p->l[0].y : 0);
  }
  int l0 = st->line, l1 = l0;
  double y0 = l0 < p->n ? p->l[l0].y : 0, used = 0;
  double slack = note_slack(d, st, pg), taken = 0, lim = st->limit > 0 ? st->band + st->limit : 1e9;
  gboolean any_note = col_notes(pg, st->sect, st->col) > 0;
  while (l1 < p->n) {
    double b = p->l[l1].y + p->l[l1].h - y0, extra = 0;
    if (p->notes)
      for (int k = 0; k < p->no; k++) {
        WObj *o = p->o[k].o;
        if (!o || !o->note || o->note->end || p->o[k].idx < p->l[l1].start || p->o[k].idx >= (l1 + 1 < p->n ? p->l[l1 + 1].start : G_MAXINT)) continue;
        double nh = note_room(d, st, o->note);
        if (nh > 60) nh = MAX(50, MIN(nh, pg->notes_y + slack - taken - (st->y + b) - NOTE_SEP));
        extra += nh;
        if (!any_note) { extra += NOTE_SEP; any_note = TRUE; }
      }
    if (st->y + b > MIN(lim, pg->notes_y - MAX(0, taken + extra - slack)) + 0.5 && !(st->fresh && l1 == l0)) break;
    taken += extra;
    used = b;
    l1++;
  }
  if (l1 < p->n) {
    int left = p->n - l1, here = l1 - l0, total = p->n;
    if (p->keep_lines && !l0 && !st->fresh && p->h < pg->bottom - pg->top) l1 = l0;
    else if (p->widow && total > 1) {
      if (left == 1 && here > 1) { l1--; here--; }
      if (!l0 && here == 1) l1 = st->fresh && here == l1 ? l1 : l0;
      if (!l0 && total == 3 && here < 3 && !st->fresh) l1 = l0;
    }
    if (l1 <= l0 && st->fresh) l1 = l0 + 1;
    used = l1 > l0 ? p->l[l1 - 1].y + p->l[l1 - 1].h - y0 : 0;
  }
  if (l1 > l0) {
    add_frag(d, st, st->par, l0, l1, used, NULL);
    st->y += used;
    st->fresh = FALSE;
    st->hard = FALSE;
    if (p->notes)
      for (int k = 0; k < p->no; k++) {
        WObj *o = p->o[k].o;
        if (o && o->note && !o->note->end && p->o[k].idx >= p->l[l0].start && p->o[k].idx < (l1 < p->n ? p->l[l1].start : G_MAXINT))
          place_note(d, st, o->note, 0, st->y);
      }
  }
  if (l1 < p->n) { st->line = l1; next_col(d, st); return; }
  st->gap = sa;
  st->par++;
  st->line = 0;
}

static void place_table(WDoc *d, St *st, WSect *s, WPar *p) {
  WPage *pg = cur(d);
  WTable *t = p->table;
  if (st->row < 0) {
    st->row = 0;
    wtab_rewind(t);
    if (!st->fresh) st->y += st->gap;
    for (guint i = 0; i < pg->excl->len; i++) {
      WExcl *q = &g_array_index(pg->excl, WExcl, i);
      double x = s->mar_l + s->col_x[st->col] + p->tx;
      if (q->y0 < st->y + 20 && q->y1 > st->y && q->x0 < x + t->w && q->x1 > x) st->y = q->y1;
    }
  }
  double avail = bottom_of(d, st) - st->y;
  int row = st->row;
  GArray *keep = NULL;
  gboolean notes = FALSE;
  for (guint i = 0; i < d->notes->len && !notes; i++) if (!((WNote *)d->notes->pdata[i])->end) notes = TRUE;
  if (notes) {
    keep = g_array_new(FALSE, FALSE, sizeof(double));
    for (guint r = 0; r < t->rows->len; r++) for (guint k = 0; k < ((WRow *)t->rows->pdata[r])->cells->len; k++) g_array_append_val(keep, ((WCell *)((WRow *)t->rows->pdata[r])->cells->pdata[k])->done);
  }
  WTFrag *f = wtab_next(d, t, &row, avail, st->fresh);
  GPtrArray *ns = g_ptr_array_new();
  if (f && notes) {
    for (int pass = 0; pass < 2 && f; pass++) {
      g_ptr_array_set_size(ns, 0);
      for (guint i = 0; i < f->cv->len; i++) { WCellV *v = &g_array_index(f->cv, WCellV, i); if (!v->rep) cell_notes(v->c->flow, v->from, v->to, ns); }
      if (!ns->len || pass) break;
      double nh = (col_notes(pg, st->sect, st->col) > 0 ? 0 : NOTE_SEP) - note_slack(d, st, pg);
      for (guint i = 0; i < ns->len; i++) nh += note_room(d, st, ns->pdata[i]);
      if (f->h + MAX(0, nh) <= avail) break;
      guint q = 0;
      for (guint r = 0; r < t->rows->len; r++) for (guint k = 0; k < ((WRow *)t->rows->pdata[r])->cells->len; k++) ((WCell *)((WRow *)t->rows->pdata[r])->cells->pdata[k])->done = g_array_index(keep, double, q++);
      wtf_free(f);
      row = st->row;
      f = wtab_next(d, t, &row, MAX(30, avail - MAX(0, nh)), st->fresh);
    }
  }
  if (keep) g_array_unref(keep);
  if (!f) {
    g_ptr_array_unref(ns);
    if (t->rows->len) { next_col(d, st); return; }
  } else {
    add_frag(d, st, st->par, 0, 1, f->h, f);
    st->y += f->h;
    st->fresh = FALSE;
    st->hard = FALSE;
    for (guint i = 0; i < ns->len; i++) place_note(d, st, ns->pdata[i], 0, st->y);
    g_ptr_array_unref(ns);
    if (row < (int)t->rows->len) { st->row = row; next_col(d, st); return; }
  }
  st->row = -1;
  st->gap = 0;
  st->par++;
}

static void begin_sect(WDoc *d, St *st) {
  WSect *s = d->sects->pdata[st->sect], *p = st->sect ? d->sects->pdata[st->sect - 1] : NULL;
  gboolean cont = p && s->type == 1 && fabs(s->pg_w - p->pg_w) < 1 && fabs(s->pg_h - p->pg_h) < 1 && d->pages->len;
  st->sect_page = cont && s->num_start < 0 ? MAX(1, st->sect_page) : 0;
  if (!cont) { new_page(d, st); return; }
  double y = MAX(st->band_max, st->y) + st->gap;
  st->col = 0;
  st->reserve = 0;
  stack_notes(d, st);
  if (y > cur(d)->notes_y - 30) { st->sect_page = 0; new_page(d, st); return; }
  if (!st->sect_page) st->sect_page = 1;
  st->band = st->band_max = st->y = y;
  st->col = 0;
  st->fresh = TRUE;
  st->gap = 0;
  st->limit = 0;
  st->started = TRUE;
  add_col_box(d, st);
}

static void step(WDoc *d, St *st) {
  WSect *s = d->sects->pdata[st->sect];
  if (st->row >= 0) { place_table(d, st, s, wf_par(d->body, st->par, s->col_w[st->col], NULL, 0)); return; }
  WPar *p = st->line ? d->body->pars->pdata[st->par] : wf_par(d->body, st->par, s->col_w[st->col], NULL, 0);
  if (p->table) place_table(d, st, s, p);
  else place_text(d, st, s);
}

static gboolean try_columns(WDoc *d, St *st, double limit, double reserve, double *notes) {
  St save = *st;
  WSect *s = d->sects->pdata[st->sect];
  WPage *pg = cur(d);
  guint frags = pg->frags->len, cols = pg->cols->len, nn = pg->notes->len, fl = pg->floats->len, ex = pg->excl->len, np = d->pages->len;
  gpointer again = g_object_get_data(G_OBJECT(d->buf), "od-again");
  g_object_set_data(G_OBJECT(d->buf), "od-again", GINT_TO_POINTER(1));
  st->limit = limit;
  st->reserve = reserve;
  stack_notes(d, st);
  while (st->par <= s->end_line && d->pages->len == np) step(d, st);
  gboolean ok = d->pages->len == np && !st->carry;
  while (d->pages->len > np) g_ptr_array_remove_index(d->pages, d->pages->len - 1);
  *notes = sect_notes(d, pg, save.sect);
  for (guint i = frags; i < pg->frags->len; i++) wtf_free(g_array_index(pg->frags, WFrag, i).tf);
  g_array_set_size(pg->frags, frags);
  g_array_set_size(pg->cols, cols);
  g_array_set_size(pg->notes, nn);
  g_array_set_size(pg->floats, fl);
  g_array_set_size(pg->excl, ex);
  g_object_set_data(G_OBJECT(d->buf), "od-again", again);
  *st = save;
  stack_notes(d, st);
  return ok;
}

static void balance(WDoc *d, St *st) {
  WSect *s = d->sects->pdata[st->sect], *n = st->sect + 1 < (int)d->sects->len ? d->sects->pdata[st->sect + 1] : NULL;
  if (s->ncol < 2 || st->row >= 0 || st->par > s->end_line) return;
  WPage *pg = cur(d);
  gboolean mixed = mixed_notes(pg, st->sect), level = n && n->type == 1 && s->end_line - st->par <= 400;
  double room = pg->notes_y - st->band, total = 0, reserve = 0, notes = 0;
  for (int i = st->par; level && i <= s->end_line; i++) {
    WPar *p = wf_par(d->body, i, s->col_w[0], NULL, 0);
    double sb, sa;
    wf_gap(d->body, i, &sb, &sa);
    total += p->h + sb + sa;
    if (i == st->par && st->line && st->line < p->n) total -= p->l[st->line].y;
    if (p->brk || (total - p->h) / s->ncol > room) level = FALSE;
  }
  if (level) {
    int tries = 0;
    for (double h = MIN(room, MAX(20, total / s->ncol * 0.8)); tries < 400; tries++) {
      gboolean ok = try_columns(d, st, h, reserve, &notes);
      if (mixed && notes > reserve + 0.5) { reserve = notes; continue; }
      if (ok) { st->limit = h; break; }
      if (h >= room) break;
      h = MIN(h + 6, room);
    }
  }
  if (mixed && st->limit <= 0)
    for (int k = 0; k < 8; k++) {
      try_columns(d, st, 0, reserve, &notes);
      if (notes <= reserve + 0.5) break;
      reserve = notes;
    }
  st->reserve = reserve;
  stack_notes(d, st);
}

static void endnotes(WDoc *d, St *st) {
  WSect *s = d->sects->pdata[st->sect];
  int i = st->endnote;
  WNote *n = NULL;
  for (; i < (int)d->notes->len; i++) { WNote *q = d->notes->pdata[i]; if (q->end && q->placed) { n = q; break; } }
  if (!n) { st->done = TRUE; return; }
  double h = wf_layout(n->flow, s->col_w[st->col], NULL), from = st->carry_from;
  WPage *p = cur(d);
  double sep = st->endnote == 0 && from == 0 ? NOTE_SEP : 0;
  double to = wf_break(n->flow, from, bottom_of(d, st) - st->y - sep);
  if (to <= from + 0.5 && !st->fresh) { next_col(d, st); return; }
  if (to <= from + 0.5) to = h;
  WNoteV v = {n, st->y + sep, from, to, s->mar_l + s->col_x[st->col], s->col_w[st->col], st->sect, st->col, sep > 0};
  g_array_append_val(p->notes, v);
  st->y += sep + to - from;
  st->fresh = FALSE;
  if (to < h - 0.5) { st->carry_from = to; st->endnote = i; next_col(d, st); return; }
  st->carry_from = 0;
  st->endnote = i + 1;
}

static int note_order(gconstpointer a, gconstpointer b) {
  const WNote *x = *(WNote *const *)a, *y = *(WNote *const *)b;
  return x->end != y->end ? x->end - y->end : x->num - y->num;
}

void wp_dirty(WDoc *d, int line) {
  d->dirty_line = MIN(d->dirty_line, MAX(0, line));
  wv_queue(d);
}

static void finish(WDoc *d) {
  g_clear_pointer(&d->pg_st, g_free);
  char b[16];
  g_snprintf(b, sizeof b, "%d", (int)d->pages->len);
  d->fld_total = g_intern_string(b);
}

static void measure_canvas(WDoc *d) {
  double w = 0;
  for (guint i = 0; i < d->pages->len; i++) w = MAX(w, ((WPage *)d->pages->pdata[i])->w);
  for (guint i = 0; i < d->pages->len; i++) { WPage *p = d->pages->pdata[i]; p->x = (w - p->w) / 2; }
  d->canvas_w = w;
  d->canvas_h = d->pages->len ? cur(d)->y + cur(d)->h + GAP : 0;
}

gboolean wp_run(WDoc *d, double until_y, gint64 budget) {
  gint64 t0 = g_get_monotonic_time();
  if (d->dirty_line < G_MAXINT) {
    int dl = d->dirty_line;
    d->dirty_line = G_MAXINT;
    wn_renumber(d);
    g_ptr_array_sort(d->notes, note_order);
    d->dirty_line = G_MAXINT;
    read_sects(d);
    int keep = 0;
    while (keep < (int)d->pages->len && ((WPage *)d->pages->pdata[keep])->par0 <= dl) keep++;
    keep = MAX(0, keep - 2);
    while (keep > 0 && !((WPage *)d->pages->pdata[keep])->resumable) keep--;
    St *st = g_new0(St, 1);
    if (keep > 0 && keep < (int)d->pages->len) {
      *st = *((WPage *)d->pages->pdata[keep])->st;
      int si = 0;
      while (si + 1 < (int)d->sects->len && ((WSect *)d->sects->pdata[si])->end_line < st->par) si++;
      if (si != st->sect) { keep = 0; memset(st, 0, sizeof *st); }
    } else keep = 0;
    g_ptr_array_set_size(d->pages, keep);
    if (!keep) { st->row = -1; st->endnote = -1; }
    g_free(d->pg_st);
    d->pg_st = st;
    if (!keep) begin_sect(d, st);
    else new_page(d, st);
  }
  St *st = d->pg_st;
  if (!st) return TRUE;
  int n = 0;
  while (!st->done) {
    if (st->endnote >= 0) endnotes(d, st);
    else {
      WSect *s = d->sects->pdata[st->sect];
      if (st->row < 0 && st->par > s->end_line) {
        if (st->sect + 1 >= (int)d->sects->len) { st->endnote = 0; st->y += st->gap; st->carry_from = 0; while (st->carry) next_col(d, st); continue; }
        st->band_max = MAX(st->band_max, st->y);
        st->sect++;
        st->chain_ok = 0;
        begin_sect(d, st);
        continue;
      }
      if (st->started) { st->started = FALSE; balance(d, st); }
      guint pages = d->pages->len;
      step(d, st);
      if (d->pages->len != pages) g_object_set_data(G_OBJECT(d->buf), "od-again", NULL);
    }
    if ((++n & 7) == 0 && cur(d)->y > until_y && g_get_monotonic_time() - t0 > budget) break;
  }
  g_object_set_data(G_OBJECT(d->buf), "od-again", NULL);
  measure_canvas(d);
  d->layout_id++;
  if (!st->done) return FALSE;
  finish(d);
  return TRUE;
}

static void flow_views(WDoc *d, WPage *pg, WFlow *f, int box, double x, double y, double from, double to);

static void shape_views(WDoc *d, WPage *pg, WObj *o, int box, double x, double y, double w, double h) {
  for (guint i = 0; o->shapes && i < o->shapes->len; i++) {
    WShape *s = o->shapes->pdata[i];
    if (!s->flow) continue;
    double sx = x + s->x * w, sy = y + s->y * h, sw = s->w * w, sh = s->h * h;
    double tw = MAX(10, sw - s->ins[0] - s->ins[2]), th = wf_layout(s->flow, tw, NULL);
    double spare = sh - s->ins[1] - s->ins[3] - th, ty = sy + s->ins[1];
    if (spare > 0 && s->valign) ty += s->valign == 1 ? spare / 2 : spare;
    WBox b = {s->flow, WB_SHAPE, sx, sy, sw, MAX(sh, th + s->ins[1]), box, o};
    g_array_append_val(pg->boxes, b);
    flow_views(d, pg, s->flow, pg->boxes->len - 1, sx + s->ins[0], ty, 0, th);
  }
}

static void par_view(WDoc *d, WPage *pg, WFlow *f, int par, int l0, int l1, double x, double y, double h, WTFrag *tf, int box) {
  WPar *p = f->pars->pdata[par];
  WPV v = {f, par, l0, l1, x, y, h, tf, box};
  g_array_append_val(pg->pvs, v);
  if (tf) {
    for (guint i = 0; i < tf->cv->len; i++) {
      WCellV *c = &g_array_index(tf->cv, WCellV, i);
      WBox b = {c->c->flow, WB_CELL, x + p->tx + c->x, y + c->y, c->w, c->h, box, NULL};
      g_array_append_val(pg->boxes, b);
      flow_views(d, pg, c->c->flow, pg->boxes->len - 1, x + p->tx + c->c->cx, y + c->cy, c->from, c->to);
    }
    return;
  }
  for (int k = 0; k < p->no; k++) {
    WObj *o = p->o[k].o;
    if (!o || !o->shapes || o->floating) continue;
    int l;
    double ox, oy;
    if (!wf_obj_pos(f, par, k, &l, &ox, &oy) || l < l0 || l >= l1) continue;
    shape_views(d, pg, o, box, x + ox, y + oy - p->l[l0].y, p->o[k].w, p->o[k].h);
  }
}

static void flow_views(WDoc *d, WPage *pg, WFlow *f, int box, double x, double y, double from, double to) {
  for (guint i = 0; f->pars && i < f->pars->len; i++) {
    WPar *p = f->pars->pdata[i];
    if (!p || p->y > to) break;
    if (p->y + p->h < from - 0.5) continue;
    if (p->table) {
      if (p->tf) par_view(d, pg, f, i, 0, 1, x, y + p->y - from, p->h, p->tf, box);
      continue;
    }
    int l0 = 0, l1 = p->n;
    while (l0 < p->n && p->y + p->l[l0].y + p->l[l0].h <= from + 0.5 && from > 0) l0++;
    while (l1 > l0 && p->y + p->l[l1 - 1].y + p->l[l1 - 1].h > to + 0.6) l1--;
    if (l0 >= l1) continue;
    double ly = p->y + p->l[l0].y;
    par_view(d, pg, f, i, l0, l1, x, y + ly - from, p->l[l1 - 1].y + p->l[l1 - 1].h - p->l[l0].y, NULL, box);
  }
  for (guint i = 0; f->floats && i < f->floats->len; i++) {
    WFloatV *v = &g_array_index(f->floats, WFloatV, i);
    if (v->o->shapes) shape_views(d, pg, v->o, box, x + v->x, y + v->y - from, v->w, v->h);
  }
}

void wp_views(WDoc *d, WPage *pg) {
  if (pg->pvs && pg->tab_stamp == d->tab_stamp) return;
  page_unview(pg);
  WSect *s = d->sects->pdata[pg->sect];
  pg->pvs = g_array_new(FALSE, FALSE, sizeof(WPV));
  pg->boxes = g_array_new(FALSE, FALSE, sizeof(WBox));
  double tw = s->pg_w - s->mar_l - s->mar_r;
  if (pg->hdr) {
    wf_set_page(pg->hdr->flow, pg->label, d->fld_total);
    part_height(d, s, pg->hdr, FALSE);
    WBox b = {pg->hdr->flow, WB_HEADER, s->mar_l, s->hdr, tw, pg->hdr_h, -1, NULL};
    g_array_append_val(pg->boxes, b);
    flow_views(d, pg, pg->hdr->flow, 0, s->mar_l, s->hdr, 0, 1e9);
  }
  if (pg->ftr) {
    wf_set_page(pg->ftr->flow, pg->label, d->fld_total);
    part_height(d, s, pg->ftr, TRUE);
    WBox b = {pg->ftr->flow, WB_FOOTER, s->mar_l, pg->ftr_y, tw, pg->ftr_h, -1, NULL};
    g_array_append_val(pg->boxes, b);
    flow_views(d, pg, pg->ftr->flow, pg->boxes->len - 1, s->mar_l, pg->ftr_y, 0, 1e9);
  }
  guint first = pg->boxes->len;
  g_array_append_vals(pg->boxes, pg->cols->data, pg->cols->len);
  for (guint i = 0; i < pg->frags->len; i++) {
    WFrag *f = &g_array_index(pg->frags, WFrag, i);
    int box = first;
    for (guint k = first; k < first + pg->cols->len; k++) {
      WBox *b = &g_array_index(pg->boxes, WBox, k);
      if (fabs(b->x - f->x) < 1 && f->y >= b->y - 1) box = k;
    }
    par_view(d, pg, d->body, f->par, f->l0, f->l1, f->x, f->y, f->h, f->tf, box);
  }
  for (guint i = 0; i < pg->floats->len; i++) {
    WFloatV *v = &g_array_index(pg->floats, WFloatV, i);
    if (v->o->shapes) shape_views(d, pg, v->o, first, v->x, v->y, v->w, v->h);
  }
  for (guint i = 0; i < pg->notes->len; i++) {
    WNoteV *v = &g_array_index(pg->notes, WNoteV, i);
    wf_layout(v->n->flow, v->w, NULL);
    WBox b = {v->n->flow, WB_NOTE, v->x, v->y, v->w, v->to - v->from, -1, NULL};
    g_array_append_val(pg->boxes, b);
    flow_views(d, pg, v->n->flow, pg->boxes->len - 1, v->x, v->y, v->from, v->to);
  }
  pg->tab_stamp = d->tab_stamp;
}

double wu_page_text_w(WDoc *d) {
  int line = 0;
  GtkTextIter it;
  WFlow *f = d->act ? d->act : d->body;
  gtk_text_buffer_get_iter_at_mark(f->b, &it, gtk_text_buffer_get_insert(f->b));
  line = gtk_text_iter_get_line(&it);
  for (WFlow *up; (up = wf_parent(f, &it)); f = up) line = gtk_text_iter_get_line(&it);
  if (f == d->body)
    for (guint i = 0; i < d->sects->len; i++) { WSect *s = d->sects->pdata[i]; if (line <= s->end_line) return s->col_w[0] * 15; }
  return d->pg_w - d->mar_l - d->mar_r;
}

int wp_page_at(WDoc *d, double y) {
  int a = 0, b = (int)d->pages->len - 1;
  while (a < b) {
    int m = (a + b + 1) / 2;
    if (((WPage *)d->pages->pdata[m])->y - GAP / 2.0 <= y) a = m; else b = m - 1;
  }
  return MAX(0, a);
}

int wp_page_of_line(WDoc *d, int line, int l) {
  int best = -1;
  for (int i = wp_page_at(d, 1e12); i >= 0; i--) {
    WPage *p = d->pages->pdata[i];
    if (p->par0 > line) continue;
    for (guint k = 0; k < p->frags->len; k++) {
      WFrag *f = &g_array_index(p->frags, WFrag, k);
      if (f->par == line && (l < 0 || f->tf || (l >= f->l0 && l < f->l1))) { best = i; if (l >= 0 && !f->tf) return i; break; }
    }
    if (p->par0 < line) break;
  }
  return best;
}

WPart *wp_edit_part(WDoc *d, WPage *pg, gboolean footer) {
  WPart *p = footer ? pg->ftr : pg->hdr;
  if (p) return p;
  WSect *s = d->sects->pdata[pg->sect];
  St *st = pg->st;
  int which = s->title && st->sect_page == 0 ? 1 : d->even_odd && pg->num % 2 == 0 ? 2 : 0;
  char *rid;
  gboolean was = d->loading;
  d->loading = TRUE;
  p = wd_part_new(d, footer, &rid);
  wf_seal(p->flow);
  d->loading = was;
  static const char *types[] = {"default", "first", "even"};
  char *ref = g_strdup_printf("<w:%sReference w:type=\"%s\" r:id=\"%s\"/>", footer ? "footer" : "header", types[which], rid);
  if (!d->extra_refs) d->extra_refs = g_string_new(NULL);
  g_string_append(d->extra_refs, ref);
  g_free(ref);
  g_free(rid);
  wp_dirty(d, 0);
  return p;
}

WPart *wp_sect_part(WDoc *d, int sect, int kind, gboolean create) {
  read_sects(d);
  if (!d->sects->len || kind < 0 || kind > 5) return NULL;
  WSect *s = d->sects->pdata[CLAMP(sect, 0, (int)d->sects->len - 1)];
  if (s->part[kind] || !create) return s->part[kind];
  static const char *types[] = {"default", "first", "even"};
  char *rid;
  gboolean was = d->loading;
  d->loading = TRUE;
  WPart *p = wd_part_new(d, kind >= 3, &rid);
  wf_seal(p->flow);
  d->loading = was;
  char *ref = g_strdup_printf("<w:%sReference w:type=\"%s\" r:id=\"%s\"/>", kind >= 3 ? "footer" : "header", types[kind % 3], rid);
  if (!d->extra_refs) d->extra_refs = g_string_new(NULL);
  g_string_append(d->extra_refs, ref);
  g_free(ref);
  g_free(rid);
  wp_dirty(d, 0);
  read_sects(d);
  return p;
}

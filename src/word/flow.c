#include "word.h"
#include "spell.h"
#include "mathtex.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define PS ((double)PANGO_SCALE)

static void par_free(gpointer p) {
  WPar *q = p;
  if (!q) return;
  for (int i = 0; i < q->npc; i++) g_clear_object(&q->pc[i].lay);
  wtf_free(q->tf);
  g_free(q->l); g_free(q->pc); g_free(q->o);
  if (q->sp) g_array_unref(q->sp);
  g_free(q);
}

static void par_drop(WFlow *f, guint i) {
  WPar *p = f->pars->pdata[i];
  if (p && p->tf) f->d->tab_stamp++;
  if (p) g_ptr_array_remove_fast(f->d->lays, p);
  par_free(p);
  f->pars->pdata[i] = NULL;
}

WFlow *wf_of(GtkTextBuffer *b) { return g_object_get_data(G_OBJECT(b), "od-flow"); }

WFlow *wf_parent(WFlow *f, GtkTextIter *at) {
  WObj *o = f->cell && f->cell->table ? f->cell->table->obj : f->shape_obj;
  GtkTextBuffer *b;
  return wo_where(o, &b, at) ? wf_of(b) : NULL;
}

static void holder_dirty(WFlow *f) {
  WDoc *d = f->d;
  if (f->cell && f->cell->table) f->cell->table->dirty = TRUE;
  GtkTextIter it;
  WFlow *up = wf_parent(f, &it);
  if (up) { int l = gtk_text_iter_get_line(&it); wf_dirty(up, l, l); }
  else if (f->part || f->note) wp_dirty(d, 0);
}

void wf_dirty(WFlow *f, int line0, int line1) {
  WDoc *d = f->d;
  if (f->pars)
    for (int i = MAX(0, line0); i <= line1 && i < (int)f->pars->len; i++) {
      WPar *p = f->pars->pdata[i];
      if (p) { p->valid = FALSE; p->sp_age = 0; }
    }
  f->dirty = TRUE;
  if (d->loading) return;
  if (f == d->body) wp_dirty(d, line0);
  else holder_dirty(f);
}

void wf_dirty_all(WFlow *f) { wf_dirty(f, 0, G_MAXINT); }

void wf_touch(WFlow *f) {
  if (f->d->loading) return;
  for (WFlow *p = f; p;) {
    if (p->part) p->part->dirty = TRUE;
    if (p->note) g_clear_pointer(&p->note->xml, g_free);
    GtkTextIter it;
    WFlow *up = wf_parent(p, &it);
    if (p->shape_obj) g_object_set_data(G_OBJECT(p->b), "od-edited", GINT_TO_POINTER(1));
    p = up;
  }
}

int wf_lines(WFlow *f) { return MAX(1, gtk_text_buffer_get_line_count(f->b) - 1); }

static void sync_lines(WFlow *f, int line) {
  if (!f->pars) { f->dirty = TRUE; return; }
  int now = wf_lines(f), had = f->pars->len;
  line = CLAMP(line, 0, MAX(0, had - 1));
  for (; had < now; had++) g_ptr_array_insert(f->pars, line + 1, NULL);
  while (had > now) {
    int at = MIN(line + 1, had - 1);
    par_drop(f, at);
    g_ptr_array_remove_index(f->pars, at);
    had--;
  }
}

static void on_insert(GtkTextBuffer *b, GtkTextIter *at, const char *t, int len, WFlow *f) {
  if (f->d->loading) return;
  GtkTextIter s = *at;
  gtk_text_iter_backward_chars(&s, g_utf8_strlen(t, len));
  int l0 = gtk_text_iter_get_line(&s), l1 = gtk_text_iter_get_line(at);
  sync_lines(f, l0);
  wf_touch(f);
  wf_dirty(f, MAX(0, l0 - 1), l1 + 1);
}

static void on_anchor(GtkTextBuffer *b, GtkTextIter *at, GtkTextChildAnchor *a, WFlow *f) {
  if (f->d->loading) return;
  int l = gtk_text_iter_get_line(at);
  wf_touch(f);
  wf_dirty(f, MAX(0, l - 1), l + 1);
}

static void on_delete0(GtkTextBuffer *b, GtkTextIter *s, GtkTextIter *e, WFlow *f) { f->del_line = gtk_text_iter_get_line(s); }

static void on_delete1(GtkTextBuffer *b, GtkTextIter *s, GtkTextIter *e, WFlow *f) {
  if (f->d->loading) return;
  int l = gtk_text_iter_get_line(s);
  sync_lines(f, l);
  wf_touch(f);
  wf_dirty(f, MAX(0, l - 1), l + 1);
}

static void on_tag(GtkTextBuffer *b, GtkTextTag *t, GtkTextIter *s, GtkTextIter *e, WFlow *f) {
  if (f->d->loading) return;
  wf_touch(f);
  wf_dirty(f, MAX(0, gtk_text_iter_get_line(s) - 1), gtk_text_iter_get_line(e) + 1);
  WTag *w = wt_info(t);
  if (w && w->kind == WK_SECT && f == f->d->body) wp_dirty(f->d, 0);
}

WFlow *wf_new(WDoc *d, WPart *part) {
  WFlow *f = g_new0(WFlow, 1);
  f->d = d;
  f->ref = 1;
  f->part = part;
  f->b = gtk_text_buffer_new(wt_table(d));
  f->dirty = TRUE;
  g_object_set_data(G_OBJECT(f->b), "od-flow", f);
  g_signal_connect_after(f->b, "insert-text", G_CALLBACK(on_insert), f);
  g_signal_connect_after(f->b, "insert-child-anchor", G_CALLBACK(on_anchor), f);
  g_signal_connect(f->b, "delete-range", G_CALLBACK(on_delete0), f);
  g_signal_connect_after(f->b, "delete-range", G_CALLBACK(on_delete1), f);
  g_signal_connect_after(f->b, "apply-tag", G_CALLBACK(on_tag), f);
  g_signal_connect_after(f->b, "remove-tag", G_CALLBACK(on_tag), f);
  return f;
}

void wf_free(WFlow *f) {
  if (!f || --f->ref > 0) return;
  WDoc *d = f->d;
  if (d->act == f) d->act = d->body;
  g_signal_handlers_disconnect_matched(f->b, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, f);
  g_object_set_data(G_OBJECT(f->b), "od-flow", NULL);
  if (f->pars) {
    for (guint i = 0; i < f->pars->len; i++) par_drop(f, i);
    g_ptr_array_unref(f->pars);
    f->pars = NULL;
  }
  if (f->floats) g_array_unref(f->floats);
  if (f->marks) g_array_unref(f->marks);
  g_object_unref(f->b);
  g_free(f);
}

gboolean wf_empty(WFlow *f) { return gtk_text_buffer_get_char_count(f->b) <= 1; }

void wf_seal(WFlow *f) {
  GtkTextIter e, p, ls;
  gtk_text_buffer_get_end_iter(f->b, &e);
  p = e;
  if (gtk_text_iter_backward_char(&p) && gtk_text_iter_get_char(&p) == '\n') {
    ls = p;
    gtk_text_iter_set_line_offset(&ls, 0);
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&ls));
    if (!o || (o->type != WO_TABLE && o->type != WO_BLOCKRAW)) return;
  }
  int off = gtk_text_iter_get_offset(&e);
  ls = e;
  gtk_text_iter_set_line_offset(&ls, 0);
  gboolean fresh = gtk_text_iter_equal(&ls, &e);
  gtk_text_buffer_insert(f->b, &e, "\n", 1);
  if (!fresh) return;
  gtk_text_buffer_get_iter_at_offset(f->b, &p, off);
  gtk_text_buffer_get_end_iter(f->b, &e);
  gtk_text_buffer_apply_tag(f->b, wt_str(f->d, WK_PSTYLE, ws_default_para(f->d)), &p, &e);
  gtk_text_buffer_apply_tag(f->b, wt_str(f->d, WK_RAWCH, ""), &p, &e);
}

typedef struct { float asc, h; } FM;

static const FM *font_metrics(WDoc *d, PangoFont *font) {
  FM *m = g_hash_table_lookup(d->fmetrics, font);
  if (m) return m;
  m = g_new(FM, 1);
  PangoFontMetrics *pm = pango_font_get_metrics(font, NULL);
  double asc = pango_font_metrics_get_ascent(pm) / PS, desc = pango_font_metrics_get_descent(pm) / PS;
  m->asc = asc;
  m->h = MAX(asc + desc, pango_font_metrics_get_height(pm) / PS);
  pango_font_metrics_unref(pm);
  g_hash_table_insert(d->fmetrics, g_object_ref(font), m);
  return m;
}

static PangoFontDescription *font_desc(const WProps *p) {
  PangoFontDescription *fd = pango_font_description_new();
  pango_font_description_set_family(fd, p->font ? p->font : "Times New Roman");
  double size = (p->sz > 0 ? p->sz / 2.0 : 10) * 96 / 72;
  if (p->valign == 1 || p->valign == 2) size *= 0.65;
  pango_font_description_set_absolute_size(fd, size * PANGO_SCALE);
  pango_font_description_set_weight(fd, p->b == 1 ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
  pango_font_description_set_style(fd, p->i == 1 ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
  if (p->smallcaps == 1) pango_font_description_set_variant(fd, PANGO_VARIANT_SMALL_CAPS);
  return fd;
}

static FM desc_metrics(WDoc *d, const PangoFontDescription *fd) {
  PangoFont *font = pango_context_load_font(d->pctx, fd);
  if (!font) return (FM){12, 15};
  FM m = *font_metrics(d, font);
  g_object_unref(font);
  return m;
}

typedef struct {
  GString *t;
  PangoAttrList *al;
  GArray *objs;
  WProps pp, mark;
  const char *style;
  gboolean cont, para_end, bare;
} Src;

static void attr_add(PangoAttrList *l, PangoAttribute *a, int s, int e) {
  a->start_index = s;
  a->end_index = e;
  pango_attr_list_insert(l, a);
}

static void color_attr(PangoAttrList *l, PangoAttribute *(*mk)(guint16, guint16, guint16), const char *hex, int s, int e) {
  unsigned v = strtoul(hex, NULL, 16);
  attr_add(l, mk(((v >> 16) & 255) * 257, ((v >> 8) & 255) * 257, (v & 255) * 257), s, e);
}

static void run_attrs(PangoAttrList *l, const WProps *p, int s, int e) {
  PangoFontDescription *fd = font_desc(p);
  attr_add(l, pango_attr_font_desc_new(fd), s, e);
  pango_font_description_free(fd);
  if (p->color && strcmp(p->color, "auto") && strlen(p->color) == 6) color_attr(l, pango_attr_foreground_new, p->color, s, e);
  if (p->bg) color_attr(l, pango_attr_background_new, p->bg, s, e);
  if (p->u && strcmp(p->u, "none"))
    attr_add(l, pango_attr_underline_new(!strncmp(p->u, "double", 6) ? PANGO_UNDERLINE_DOUBLE : strstr(p->u, "wav") ? PANGO_UNDERLINE_ERROR
                                         : PANGO_UNDERLINE_SINGLE), s, e);
  if (p->rev & 3) {
    color_attr(l, pango_attr_foreground_new, p->rcol, s, e);
    if (p->rev & 1) attr_add(l, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE), s, e);
  }
  if (p->strike == 1 || p->dstrike == 1 || (p->rev & 2)) attr_add(l, pango_attr_strikethrough_new(TRUE), s, e);
  double rise = 0, size = (p->sz > 0 ? p->sz / 2.0 : 10) * 96 / 72;
  if (p->valign == 1) rise = size * 0.35;
  if (p->valign == 2) rise = -size * 0.14;
  if (p->pos != WUNSET) rise += p->pos / 2.0 * 96 / 72;
  if (rise) attr_add(l, pango_attr_rise_new((int)(rise * PANGO_SCALE)), s, e);
  if (p->ls != WUNSET && p->ls) attr_add(l, pango_attr_letter_spacing_new((int)(TW(p->ls) * PANGO_SCALE)), s, e);
}

static PangoLayout *obj_text(WDoc *d, WObj *o, const WProps *p, const char *text) {
  PangoLayout *l = pango_layout_new(d->pctx);
  WProps q = *p;
  if (o->type == WO_LABEL && o->lvl) {
    const WLvl *v = o->lvl;
    if (v->b >= 0) q.b = v->b;
    if (v->sz) q.sz = v->sz;
    if (v->color) q.color = v->color;
    if (v->fmt == NF_BULLET) { q.b = 0; q.i = 0; }
    q.u = NULL; q.bg = NULL;
    if (v->font && v->fmt != NF_BULLET) q.font = v->font;
  }
  if (o->type == WO_NOTE && q.valign < 1) q.valign = 1;
  if (o->type == WO_RAW && o->xml && g_str_has_prefix(o->xml, "<m:")) q.i = 1;
  if (q.caps == 1) { char *u = g_utf8_strup(text, -1); pango_layout_set_text(l, u, -1); g_free(u); }
  else pango_layout_set_text(l, text, -1);
  PangoAttrList *al = pango_attr_list_new();
  run_attrs(al, &q, 0, G_MAXINT);
  pango_layout_set_attributes(l, al);
  pango_attr_list_unref(al);
  return l;
}

static OdMath *obj_math(WObj *o, const WProps *p) {
  if (!o || o->type != WO_RAW || !o->xml || !g_str_has_prefix(o->xml, "<m:")) return NULL;
  static GHashTable *cache;
  if (!cache) cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)od_math_free);
  if (g_hash_table_size(cache) > 300) g_hash_table_remove_all(cache);
  double px = (p->sz > 0 ? p->sz / 2.0 : 11) * 96 / 72;
  char *key = g_strdup_printf("%.2f|%s", px, o->xml);
  OdMath *m = NULL;
  if (g_hash_table_lookup_extended(cache, key, NULL, (gpointer *)&m)) { g_free(key); return m; }
  gboolean display;
  char *tex = wm_omml_tex(o->xml, &display);
  if (tex) {
    m = od_math_new(tex, -1, display, px);
    if (od_math_failed(m)) { od_math_free(m); m = NULL; }
  }
  g_free(tex);
  g_hash_table_insert(cache, key, m);
  return m;
}

static const char *obj_label(WDoc *d, WObj *o) {
  if (o->field == WFLD_PAGE) return d->fld_page ? d->fld_page : "1";
  if (o->field == WFLD_NUMPAGES) return d->fld_total ? d->fld_total : "1";
  return o->text ? o->text : "";
}

static double label_width(WDoc *d, WObj *o, const WProps *pp, double tw) {
  double ind_l = pp->ind_l == WUNSET ? 0 : TW(pp->ind_l), f = pp->ind_f == WUNSET ? 0 : TW(pp->ind_f), x0 = ind_l + f;
  int suff = o->lvl ? o->lvl->suff : 0;
  if (o->lab_jc) tw = o->lab_jc == 2 ? 0 : tw / 2;
  if (suff == 2) return tw;
  if (suff == 1) return tw + 4;
  double want = x0 + tw + 1, best = f < 0 && tw <= -f ? ind_l : 1e9, dt = TW(d->default_tab > 0 ? d->default_tab : 720);
  for (guint i = 0; pp->tabs && i < pp->tabs->len; i++) {
    WTab *t = &g_array_index(pp->tabs, WTab, i);
    if (!t->clear && TW(t->pos) >= want) best = MIN(best, TW(t->pos));
  }
  if (o->lvl && o->lvl->tab && TW(o->lvl->tab) >= want) best = MIN(best, TW(o->lvl->tab));
  if (best > 1e8) best = ceil(want / dt) * dt;
  return best - x0;
}

static void src_free(Src *s) {
  g_string_free(s->t, TRUE);
  pango_attr_list_unref(s->al);
  g_array_unref(s->objs);
}

static void src_read(WFlow *f, int line, double width, Src *s) {
  WDoc *d = f->d;
  memset(s, 0, sizeof *s);
  s->t = g_string_new(NULL);
  s->al = pango_attr_list_new();
  s->objs = g_array_new(FALSE, TRUE, sizeof(WRObj));
  GtkTextIter it, e, body;
  gtk_text_buffer_get_iter_at_line(f->b, &it, line);
  body = it;
  WObj *first = wo_of(gtk_text_iter_get_child_anchor(&body));
  if (first && first->type == WO_LABEL) gtk_text_iter_forward_char(&body);
  wt_context(f);
  GSList *pt = gtk_text_iter_get_tags(&body);
  wt_para_props(d, pt, &s->pp);
  const char *ps = NULL;
  WProps tmp;
  wt_fold(d, pt, &tmp, &ps);
  s->style = g_intern_string(ps ? ps : ws_default_para(d));
  e = it;
  if (!gtk_text_iter_ends_line(&e)) gtk_text_iter_forward_to_line_end(&e);
  if (gtk_text_iter_is_end(&e)) { wt_run_props(d, pt, &s->mark); s->para_end = TRUE; }
  else {
    GSList *mt = gtk_text_iter_get_tags(&e);
    wt_run_props(d, mt, &s->mark);
    g_slist_free(mt);
    s->para_end = gtk_text_iter_get_char(&e) != 0x2029;
  }
  g_slist_free(pt);
  s->bare = !ps && gtk_text_iter_compare(&it, &e) < 0;
  GtkTextIter prev = it;
  if (gtk_text_iter_backward_char(&prev)) s->cont = gtk_text_iter_get_char(&prev) == 0x2029;

  double maxw = MAX(8, width - (s->pp.ind_l == WUNSET ? 0 : TW(MAX(0, s->pp.ind_l))) - (s->pp.ind_r == WUNSET ? 0 : TW(MAX(0, s->pp.ind_r))));
  GtkTextIter a = it;
  while (gtk_text_iter_compare(&a, &e) < 0) {
    GtkTextIter n = a;
    gtk_text_iter_forward_to_tag_toggle(&n, NULL);
    if (gtk_text_iter_compare(&n, &e) > 0) n = e;
    GSList *tags = gtk_text_iter_get_tags(&a);
    WProps p;
    wt_run_props(d, tags, &p);
    g_slist_free(tags);
    int bs = s->t->len;
    char *txt = gtk_text_iter_get_slice(&a, &n);
    if (p.caps == 1) {
      for (const char *q = txt; *q; q = g_utf8_next_char(q)) g_string_append_unichar(s->t, g_unichar_toupper(g_utf8_get_char(q)));
    } else g_string_append(s->t, txt);
    g_free(txt);
    int be = s->t->len;
    run_attrs(s->al, &p, bs, be);
    if (p.hidden == 1) {
      PangoRectangle z = {0, 0, 0, 0};
      attr_add(s->al, pango_attr_shape_new(&z, &z), bs, be);
    }
    if (memchr(s->t->str + bs, 0xEF, be - bs)) {
      GtkTextIter oi = a;
      for (int q = bs; q < be; q = g_utf8_next_char(s->t->str + q) - s->t->str, gtk_text_iter_forward_char(&oi)) {
        if (g_utf8_get_char(s->t->str + q) != 0xFFFC) continue;
        WObj *o = wo_of(gtk_text_iter_get_child_anchor(&oi));
        WRObj r = {q, o, 0, 0, 0, s->objs->len};
        if (o && wo_drawn(o) && !o->floating) {
          r.w = MAX(1, EMU(o->g.cx));
          r.h = MAX(1, EMU(o->g.cy));
          if (o->type == WO_IMAGE && r.w > maxw && f->cell) { r.h *= maxw / r.w; r.w = maxw; }
          r.asc = r.h;
        } else if (obj_math(o, &p)) {
          double mw, ma, md;
          od_math_extents(obj_math(o, &p), &mw, &ma, &md);
          r.w = mw + 2;
          r.asc = ma;
          r.h = ma + md;
        } else if (o && (o->type == WO_LABEL || o->type == WO_NOTE || o->field || o->note_mark || (o->type == WO_RAW && o->text))) {
          WProps lp = p;
          if (o->type == WO_LABEL) {
            lp = s->mark;
            lp.hidden = -1;
          }
          if (o->note_mark && f->note) { g_free(o->text); o->text = g_strdup(wn_special(d->note_fmt[f->note->end], f->note->num)); }
          PangoLayout *l = obj_text(d, o, &lp, obj_label(d, o));
          int tw, th;
          pango_layout_get_size(l, &tw, &th);
          PangoFontDescription *fd = font_desc(&lp);
          FM fm = desc_metrics(d, fd);
          pango_font_description_free(fd);
          r.w = tw / PS;
          r.asc = fm.asc;
          r.h = fm.h;
          if (o->type == WO_LABEL) r.w = label_width(d, o, &s->pp, r.w);
          g_object_unref(l);
        }
        PangoRectangle rect = {0, (int)(-r.asc * PANGO_SCALE), (int)(r.w * PANGO_SCALE), (int)(r.h * PANGO_SCALE)};
        attr_add(s->al, pango_attr_shape_new(&rect, &rect), q, q + 3);
        g_array_append_val(s->objs, r);
        if (o && !wo_drawn(o) && o->type != WO_PB) {
          int from = q, to = q + 3;
          if (o->type == WO_LABEL) { if (to < be) to = g_utf8_next_char(s->t->str + to) - s->t->str; }
          else if (q > 0) {
            const char *pc = g_utf8_find_prev_char(s->t->str, s->t->str + q);
            if (pc && *pc != ' ' && *pc != '\t') from = pc - s->t->str;
          }
          if (to > from) attr_add(s->al, pango_attr_allow_breaks_new(FALSE), from, to);
        }
      }
    }
    a = n;
  }
}

static PangoTabArray *make_tabs(WDoc *d, const WProps *pp, double x0, double w) {
  PangoTabArray *ta = pango_tab_array_new(8, FALSE);
  int k = 0;
  double last = 0, il = pp->ind_l == WUNSET ? 0 : TW(pp->ind_l), f = pp->ind_f == WUNSET ? 0 : TW(pp->ind_f);
  gboolean hang = f < 0;
#define PUT(al, pos) do { pango_tab_array_set_tab(ta, k++, al, (int)(((pos) - x0) * PANGO_SCALE)); last = pos; } while (0)
  for (guint i = 0; pp->tabs && i < pp->tabs->len; i++) {
    WTab *t = &g_array_index(pp->tabs, WTab, i);
    double pos = TW(t->pos);
    if (t->clear || pos <= x0 + 0.5) continue;
    if (hang && il > x0 + 0.5 && il < pos) { PUT(PANGO_TAB_LEFT, il); hang = FALSE; }
    PUT(t->align == 'r' ? PANGO_TAB_RIGHT : t->align == 'c' ? PANGO_TAB_CENTER : t->align == 'd' ? PANGO_TAB_DECIMAL : PANGO_TAB_LEFT, pos);
  }
  if (hang && il > x0 + 0.5 && il > last) PUT(PANGO_TAB_LEFT, il);
  double dt = TW(d->default_tab > 0 ? d->default_tab : 720);
  double next = (floor((MAX(last, x0) + 0.5) / dt) + 1) * dt;
  do { PUT(PANGO_TAB_LEFT, next); next += dt; } while (next < x0 + w + dt && k < 200);
#undef PUT
  pango_tab_array_resize(ta, k);
  return ta;
}

static void justify(WDoc *d, PangoLayout *l, const WPiece *pc) {
  const char *t = pango_layout_get_text(l);
  int len = (int)strlen(t), n = pango_layout_get_line_count(l);
  for (int k = 0; k < n; k++) {
    PangoLayoutLine *pl = pango_layout_get_line(l, k);
    int from = pl->start_index, to = from + pl->length;
    if (to >= len) break;
    if (g_str_has_prefix(t + to, "\u2028") && d->no_expand_br) continue;
    const char *tab = g_strrstr_len(t + from, to - from, "\t");
    if (tab) from = (int)(tab - t) + 1;
    while (to > from && t[to - 1] == ' ') to--;
    int sp = 0;
    for (int i = from; i < to; i++) sp += t[i] == ' ' || ((guchar)t[i] == 0xC2 && (guchar)t[i + 1] == 0xA0);
    if (!sp) continue;
    PangoRectangle log;
    pango_layout_line_get_extents(pl, NULL, &log);
    double w = pc->w - (pc->indent > 0 ? (k ? 0 : pc->indent) : (k ? -pc->indent : 0));
    int extra = (int)(w * PANGO_SCALE) - log.width;
    if (extra <= 0) continue;
    for (GSList *r = pl->runs; r; r = r->next) {
      PangoGlyphItem *gi = r->data;
      PangoGlyphItemIter it;
      for (gboolean ok = pango_glyph_item_iter_init_start(&it, gi, t); ok; ok = pango_glyph_item_iter_next_cluster(&it)) {
        int i = it.start_index;
        if (i < from || i >= to || !(t[i] == ' ' || ((guchar)t[i] == 0xC2 && (guchar)t[i + 1] == 0xA0))) continue;
        int add = extra / sp;
        extra -= add;
        sp--;
        gi->glyphs->glyphs[it.start_glyph].geometry.width += add;
      }
    }
  }
}

static gboolean formula_alone(Src *s, int start) {
  const char *t = s->t->str + start;
  while (*t == ' ' || *t == '\t') t++;
  if (strncmp(t, "\xef\xbf\xbc", 3)) return FALSE;
  for (t += 3; *t; t++) if (*t != ' ' && *t != '\t' && *t != '\n') return FALSE;
  WObj *o = g_array_index(s->objs, WRObj, 0).o;
  if (!o || o->type != WO_RAW || !o->xml || !g_str_has_prefix(o->xml, "<m:oMathPara")) return FALSE;
  const char *jc = strstr(o->xml, "<m:jc ");
  if (!jc || jc - o->xml > 400) return TRUE;
  const char *e = strchr(jc, '>');
  return !e || g_strstr_len(jc, e - jc, "center") != NULL;
}

static PangoLayout *piece_layout(WDoc *d, Src *s, const WPiece *pc) {
  PangoLayout *l = pango_layout_new(d->pctx);
  pango_layout_set_text(l, s->t->str + pc->start, -1);
  if (!*(s->t->str + pc->start)) {
    PangoFontDescription *fd = font_desc(&s->mark);
    pango_layout_set_font_description(l, fd);
    pango_font_description_free(fd);
  }
  if (pc->start) {
    PangoAttrList *al = pango_attr_list_copy(s->al);
    pango_attr_list_update(al, 0, pc->start, 0);
    pango_layout_set_attributes(l, al);
    pango_attr_list_unref(al);
  } else pango_layout_set_attributes(l, s->al);
  pango_layout_set_width(l, (int)(MAX(1, pc->w) * PANGO_SCALE));
  pango_layout_set_indent(l, (int)(pc->indent * PANGO_SCALE));
  pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
  int jc = s->pp.jc;
  if (jc <= 0 && s->objs->len == 1 && formula_alone(s, pc->start)) jc = 1;
  switch (jc) {
  case 1: pango_layout_set_alignment(l, PANGO_ALIGN_CENTER); break;
  case 2: pango_layout_set_alignment(l, PANGO_ALIGN_RIGHT); break;
  default: break;
  }
  if (strchr(s->t->str + pc->start, '\t')) {
    PangoTabArray *ta = make_tabs(d, &s->pp, pc->x, pc->w);
    pango_layout_set_tabs(l, ta);
    pango_tab_array_free(ta);
  }
  if (s->pp.jc == 3) justify(d, l, pc);
  return l;
}

static void line_box(WDoc *d, Src *s, WPiece *pc, PangoLayoutLine *pl, FM empty, WLine *ln) {
  double asc = 0, desc = 0, oasc = 0, odesc = 0;
  gboolean text = FALSE;
  for (GSList *r = pl->runs; r; r = r->next) {
    PangoGlyphItem *gi = r->data;
    gboolean shape = FALSE;
    for (GSList *x = gi->item->analysis.extra_attrs; x; x = x->next)
      if (((PangoAttribute *)x->data)->klass->type == PANGO_ATTR_SHAPE) shape = TRUE;
    if (shape) {
      int from = gi->item->offset + pc->start, to = from + gi->item->length;
      for (guint i = 0; i < s->objs->len; i++) {
        WRObj *o = &g_array_index(s->objs, WRObj, i);
        if (o->idx < from || o->idx >= to || !o->o || o->w <= 0) continue;
        if (wo_drawn(o->o)) oasc = MAX(oasc, o->asc);
        else { asc = MAX(asc, o->asc); desc = MAX(desc, o->h - o->asc); text = TRUE; }
      }
      continue;
    }
    const FM *m = font_metrics(d, gi->item->analysis.font);
    asc = MAX(asc, m->asc);
    desc = MAX(desc, m->h - m->asc);
    text = TRUE;
  }
  if (!text) {
    if (oasc <= 0) asc = empty.asc;
    desc = empty.h - empty.asc;
  }
  ln->tasc = text || oasc <= 0 ? asc : MIN(oasc, empty.asc);
  ln->th = ln->tasc + desc;
  double h = MAX(asc, oasc) + MAX(desc, odesc), base = MAX(asc, oasc);
  int line = s->pp.line == WUNSET ? 0 : s->pp.line, rule = s->pp.rule == WUNSET ? 0 : s->pp.rule;
  if (line > 0) {
    if (rule == 0) {
      double th = asc + desc, nh = th * line / 240.0;
      if (oasc <= asc) { if (nh < th) base -= th - nh; h = nh; }
      else h += MAX(0, nh - th);
    } else {
      double want = TW(line);
      if (rule == 1) { base += (want - h) * 0.8; h = want; }
      else if (want > h) { base += want - h; h = want; }
    }
  }
  ln->asc = base;
  ln->h = h;
}

static void par_build(WFlow *f, int line, WPar *p, double width, const WExcl *ex, int nex, guint key) {
  WDoc *d = f->d;
  for (int i = 0; i < p->npc; i++) g_clear_object(&p->pc[i].lay);
  g_ptr_array_remove_fast(d->lays, p);
  if (p->tf) d->tab_stamp++;
  wtf_free(p->tf);
  g_free(p->l); g_free(p->pc); g_free(p->o);
  float y_keep = p->y;
  memset(p, 0, sizeof *p);
  p->y = y_keep;
  p->valid = TRUE;
  p->wrapped = width;
  p->wrap_key = key;
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_line(f->b, &it, line);
  WObj *first = wo_of(gtk_text_iter_get_child_anchor(&it));
  if (first && (first->type == WO_TABLE || first->type == WO_BLOCKRAW)) {
    p->para_end = TRUE;
    p->style = "";
    p->widow = 1;
    if (first->table) {
      p->table = first->table;
      wtab_measure(d, p->table, width);
      int jc = first->table->jc;
      double tx = TW(first->table->ind);
      if (d->compat < 15 && !first->table->readonly && !f->cell) tx -= TW(first->table->mar_l);
      if (jc) tx = (width - first->table->w) * (jc == 1 ? 0.5 : 1);
      p->tx = tx;
    }
    p->l = g_new0(WLine, 1);
    p->n = 1;
    return;
  }
  Src s;
  src_read(f, line, width, &s);
  WProps *pp = &s.pp;
  p->style = s.style;
  p->pbg = pp->pbg;
  p->pbdr = pp->pbdr;
  p->keep_next = pp->keep_next == 1;
  p->keep_lines = pp->keep_lines == 1;
  p->widow = pp->widow != 0;
  p->page_before = pp->page_before == 1 && !s.cont;
  p->contextual = pp->contextual == 1;
  p->para_end = s.para_end;
  p->cont = s.cont;
  p->auto_b = pp->sb == WAUTO_SP;
  p->auto_a = pp->sa == WAUTO_SP;
  p->num = pp->num_id == WUNSET ? 0 : pp->num_id;
  p->sb = s.cont || pp->sb == WUNSET ? 0 : TW(MAX(0, pp->sb));
  p->sa = !s.para_end || pp->sa == WUNSET ? 0 : TW(MAX(0, pp->sa));
  p->no = s.objs->len;
  if (p->no) p->o = g_memdup2(s.objs->data, p->no * sizeof(WRObj));
  for (int i = 0; i < p->no; i++) {
    WObj *o = p->o[i].o;
    if (!o) continue;
    if (o->type == WO_NOTE) p->notes = TRUE;
    if (o->field) p->fields = TRUE;
    if (o->floating && wo_drawn(o)) p->floats = TRUE;
  }
  for (guint i = 0; pp->tabs && i < pp->tabs->len; i++) if (g_array_index(pp->tabs, WTab, i).leader) p->leaders = TRUE;
  if (first && first->type == WO_PB) {
    p->brk = first->pb_kind == 1 ? WBRK_COLUMN : WBRK_PAGE;
    p->l = g_new0(WLine, 1);
    p->n = 1;
    p->l[0].len = s.t->len;
    p->l[0].th = 14;
    p->l[0].tasc = 11;
    p->pc = g_new0(WPiece, 1);
    p->npc = 1;
    p->pc[0].w = width;
    p->sb = p->sa = 0;
    src_free(&s);
    return;
  }
  if (s.bare) {
    p->l = g_new0(WLine, 1);
    p->n = 1;
    p->sb = p->sa = 0;
    src_free(&s);
    return;
  }
  double il = pp->ind_l == WUNSET ? 0 : TW(pp->ind_l), ir = pp->ind_r == WUNSET ? 0 : TW(pp->ind_r);
  double fi = pp->ind_f == WUNSET || s.cont ? 0 : TW(pp->ind_f);
  double x0 = il + MIN(fi, 0), x1 = width - ir;
  if (x1 < x0 + 12) x1 = x0 + 12;
  p->x0 = x0;
  p->x1 = x1;
  PangoFontDescription *fd = font_desc(&s.mark);
  FM empty = desc_metrics(d, fd);
  pango_font_description_free(fd);
  GArray *lines = g_array_new(FALSE, TRUE, sizeof(WLine)), *pieces = g_array_new(FALSE, TRUE, sizeof(WPiece));
  double y = 0, est = empty.h;
  int start = 0;
  for (int guard = 0; guard < 500; guard++) {
    double a = x0, b = x1, until = 1e9;
    for (int pass = 0; nex && pass < 50; pass++) {
      a = x0; b = x1; until = 1e9;
      double skip = 1e9;
      gboolean blocked = FALSE;
      for (int i = 0; i < nex; i++) {
        const WExcl *q = &ex[i];
        if (q->y1 <= y + 0.5 || q->x1 <= x0 || q->x0 >= x1) continue;
        if (q->y0 >= y + est - 0.5) { until = MIN(until, q->y0); continue; }
        if (q->tb) { blocked = TRUE; skip = MIN(skip, q->y1); continue; }
        double left = q->x0 - a, right = b - q->x1;
        if (MAX(left, right) < 48) { blocked = TRUE; skip = MIN(skip, q->y1); continue; }
        if (left >= right) b = MIN(b, q->x0); else a = MAX(a, q->x1);
        until = MIN(until, q->y1);
        skip = MIN(skip, q->y1);
      }
      if (b - a < 48 && b - a < x1 - x0 - 1) blocked = TRUE;
      if (!blocked || skip > 1e8) break;
      y = skip;
    }
    WPiece pc = {start, a, b - a, 0, NULL};
    if (!start) pc.indent = fi;
    else if (fi < 0) {
      if (a < il) { pc.x = il; pc.w = MAX(12, b - il); }
    }
    PangoLayout *l = piece_layout(d, &s, &pc);
    PangoLayoutIter *li = pango_layout_get_iter(l);
    int k = 0, next = -1;
    do {
      PangoLayoutLine *pl = pango_layout_iter_get_line_readonly(li);
      PangoRectangle log;
      pango_layout_iter_get_line_extents(li, NULL, &log);
      WLine ln = {0};
      line_box(d, &s, &pc, pl, empty, &ln);
      if (k && y + ln.h > until + 0.5) { next = pl->start_index + start; break; }
      ln.start = pl->start_index + start;
      ln.len = pl->length;
      ln.x = pc.x + log.x / PS;
      ln.w = log.width / PS;
      ln.y = y;
      ln.piece = pieces->len;
      ln.k = k++;
      y += ln.h;
      g_array_append_val(lines, ln);
    } while (pango_layout_iter_next_line(li));
    pango_layout_iter_free(li);
    g_object_unref(l);
    g_array_append_val(pieces, pc);
    if (next < 0 || next <= start) break;
    start = next;
  }
  p->h = y;
  p->n = lines->len;
  p->npc = pieces->len;
  p->l = (WLine *)g_array_free(lines, FALSE);
  p->pc = (WPiece *)g_array_free(pieces, FALSE);
  src_free(&s);
}

static guint excl_key(const WExcl *ex, int nex) {
  if (!nex) return 0;
  guint h = 2166136261u;
  for (int i = 0; i < nex; i++) {
    int v[5] = {(int)(ex[i].x0 * 4), (int)(ex[i].y0 * 4), (int)(ex[i].x1 * 4), (int)(ex[i].y1 * 4), ex[i].tb};
    for (int k = 0; k < 5; k++) h = (h ^ (guint)v[k]) * 16777619u;
  }
  return h ? h : 1;
}

WPar *wf_par(WFlow *f, int line, double w, const WExcl *ex, int nex) {
  int n = wf_lines(f);
  if (!f->pars) f->pars = g_ptr_array_new();
  if ((int)f->pars->len != n) {
    for (guint i = 0; i < f->pars->len; i++) par_drop(f, i);
    g_ptr_array_set_size(f->pars, n);
  }
  if (line < 0 || line >= n) return NULL;
  WPar *p = f->pars->pdata[line];
  guint key = excl_key(ex, nex);
  if (!p) p = f->pars->pdata[line] = g_new0(WPar, 1);
  if (!p->valid || fabs(p->wrapped - w) > 0.01 || p->wrap_key != key || (p->table && p->table->dirty)) par_build(f, line, p, w, ex, nex, key);
  return p;
}

static double space_after(WFlow *f, int line) {
  WPar *p = f->pars->pdata[line], *q = line + 1 < (int)f->pars->len ? f->pars->pdata[line + 1] : NULL;
  if (q && !q->valid) q = NULL;
  if (p->contextual && q && q->style == p->style) return 0;
  if (!p->auto_a) return p->sa;
  if (f->d->sp_sum) return TW(100);
  return (line + 1 == (int)f->pars->len && f->cell) || (q && p->num && q->num == p->num) ? 0 : p->sa;
}

double wf_before(WFlow *f, int line) {
  WPar *p = f->pars->pdata[line], *q = line > 0 ? f->pars->pdata[line - 1] : NULL;
  if (p->contextual && q && q->style == p->style) return 0;
  if (!p->auto_b) return p->sb;
  if (f->d->sp_sum) return TW(100);
  return !line || (q && p->num && q->num == p->num) ? 0 : p->sb;
}

void wf_gap(WFlow *f, int line, double *before, double *after) {
  *before = wf_before(f, line);
  *after = space_after(f, line);
  WPar *q = line > 0 ? f->pars->pdata[line - 1] : NULL;
  if (!f->d->sp_sum && q && q->valid) *before = MAX(0, *before - space_after(f, line - 1));
}

void wf_float_pos(WObj *o, const WFrame *fr, double col_x, double col_w, double par_y, double *x, double *y) {
  const WGeom *g = &o->g;
  double w = EMU(g->cx), h = EMU(g->cy), bx = col_x, bw = col_w, by = par_y, bh = 0;
  if (fr) {
    if (g->rel_h == WREL_PAGE) { bx = fr->pg_x; bw = fr->pg_w; }
    else if (g->rel_h == WREL_MARGIN) { bx = fr->pg_x + fr->mar_l; bw = fr->pg_w - fr->mar_l - fr->mar_r; }
    if (g->rel_v == WREL_PAGE) { by = fr->pg_y; bh = fr->pg_h; }
    else if (g->rel_v == WREL_MARGIN) { by = fr->pg_y + fr->mar_t; bh = fr->pg_h - fr->mar_t - fr->mar_b; }
  }
  *x = g->al_h == 2 ? bx + (bw - w) / 2 : g->al_h == 3 ? bx + bw - w : bx + (g->al_h ? 0 : EMU(g->fx));
  *y = g->al_v == 2 ? by + (bh - h) / 2 : g->al_v == 3 ? by + bh - h : by + (g->al_v ? 0 : EMU(g->fy));
}

double wf_layout(WFlow *f, double w, const WFrame *frame) {
  int n = wf_lines(f);
  if (!f->dirty && fabs(f->w - w) < 0.01 && f->pars && (int)f->pars->len == n) return f->h;
  if (f->floats) g_array_set_size(f->floats, 0);
  GArray *ex = NULL;
  double y = 0;
  for (int i = 0; i < n; i++) {
    WPar *p = wf_par(f, i, w, NULL, 0);
    if (i + 1 < n) wf_par(f, i + 1, w, NULL, 0);
    double sb, sa;
    wf_gap(f, i, &sb, &sa);
    y += sb;
    if (p->floats) {
      if (!f->floats) f->floats = g_array_new(FALSE, FALSE, sizeof(WFloatV));
      for (int k = 0; k < p->no; k++) {
        WObj *o = p->o[k].o;
        if (!o || !o->floating || !wo_drawn(o)) continue;
        WFloatV v = {o, 0, 0, EMU(o->g.cx), EMU(o->g.cy), 0};
        wf_float_pos(o, frame, 0, w, y, &v.x, &v.y);
        g_array_append_val(f->floats, v);
        if (o->g.wrap == WWRAP_NONE) continue;
        WExcl q = {v.x - EMU(o->dist[0]), v.y - EMU(o->dist[1]), v.x + v.w + EMU(o->dist[2]), v.y + v.h + EMU(o->dist[3]),
                   o->g.wrap == WWRAP_TOPBOTTOM};
        if (!ex) ex = g_array_new(FALSE, FALSE, sizeof(WExcl));
        g_array_append_val(ex, q);
      }
    }
    if (ex && !p->table) {
      GArray *rel = g_array_new(FALSE, FALSE, sizeof(WExcl));
      for (guint k = 0; k < ex->len; k++) {
        WExcl q = g_array_index(ex, WExcl, k);
        q.y0 -= y; q.y1 -= y;
        if (q.y1 > 0 && q.y0 < p->h + 40) g_array_append_val(rel, q);
      }
      if (rel->len) p = wf_par(f, i, w, (WExcl *)rel->data, rel->len);
      g_array_unref(rel);
    }
    p->y = y;
    if (p->table) {
      if (p->tf) f->d->tab_stamp++;
      wtf_free(p->tf);
      int row = 0;
      wtab_rewind(p->table);
      p->tf = wtab_next(f->d, p->table, &row, 1e9, TRUE);
      p->h = p->tf ? p->tf->h : 0;
    }
    y += p->h + sa;
  }
  if (ex) g_array_unref(ex);
  f->w = w;
  f->h = y;
  f->dirty = FALSE;
  return y;
}

double wf_break(WFlow *f, double from, double avail) {
  double lim = from + avail + 0.5, best = from;
  if (f->h <= lim) return f->h;
  for (guint i = 0; i < f->pars->len; i++) {
    WPar *p = f->pars->pdata[i];
    if (p->y > lim) break;
    if (p->tf) {
      for (guint k = 0; k < p->tf->cv->len; k++) {
        WCellV *v = &g_array_index(p->tf->cv, WCellV, k);
        if (v->c->vmerge != 2 && v->c->rowspan > 1) continue;
        double b = p->y + v->y + v->h;
        if (b <= lim && b > best) best = b;
      }
      continue;
    }
    for (int k = 0; k < p->n; k++) {
      double b = p->y + p->l[k].y + p->l[k].h;
      if (b > lim) break;
      if (p->widow && p->n > 3 && (k == 0 || k == p->n - 2)) continue;
      best = MAX(best, b);
    }
  }
  return best;
}

void wf_set_page(WFlow *f, const char *page, const char *total) {
  WDoc *d = f->d;
  d->fld_page = page;
  d->fld_total = total;
  if (!f->pars) return;
  for (guint i = 0; i < f->pars->len; i++) {
    WPar *p = f->pars->pdata[i];
    if (!p) continue;
    if (p->fields && p->wrap_key) for (int k = 0; k < p->npc; k++) { g_clear_object(&p->pc[k].lay); g_ptr_array_remove_fast(d->lays, p); }
    else if (p->fields) {
      p->valid = FALSE;
      wf_par(f, i, p->wrapped, NULL, 0);
    }
    if (p->tf)
      for (guint k = 0; k < p->tf->cv->len; k++) {
        WCell *c = g_array_index(p->tf->cv, WCellV, k).c;
        if (c->vmerge != 2) wf_set_page(c->flow, page, total);
      }
  }
}

void wf_trim(WDoc *d) {
  d->lay_stamp++;
  if (d->lays->len < 500) return;
  for (guint i = 0; i < d->lays->len;) {
    WPar *p = d->lays->pdata[i];
    guint used = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(p->pc[0].lay), "od-st"));
    if (used + 3 < d->lay_stamp) {
      for (int k = 0; k < p->npc; k++) g_clear_object(&p->pc[k].lay);
      g_ptr_array_remove_index_fast(d->lays, i);
    } else i++;
  }
}

PangoLayout *wf_line_layout(WFlow *f, int line, int l) {
  WDoc *d = f->d;
  WPar *p = line < (int)f->pars->len ? f->pars->pdata[line] : NULL;
  if (!p || p->table || l >= p->n || !p->npc) return NULL;
  if (!p->pc[0].lay) {
    Src s;
    src_read(f, line, p->wrapped, &s);
    for (int i = 0; i < p->npc; i++) p->pc[i].lay = piece_layout(d, &s, &p->pc[i]);
    src_free(&s);
    g_ptr_array_add(d->lays, p);
  }
  g_object_set_data(G_OBJECT(p->pc[0].lay), "od-st", GUINT_TO_POINTER(d->lay_stamp));
  return p->pc[p->l[l].piece].lay;
}

static PangoLayoutLine *line_of(WFlow *f, int line, int l) {
  PangoLayout *lay = wf_line_layout(f, line, l);
  if (!lay) return NULL;
  WPar *p = f->pars->pdata[line];
  return pango_layout_get_line_readonly(lay, p->l[l].k);
}

static double idx_x(WPar *p, PangoLayoutLine *pl, int l, int idx) {
  int x;
  pango_layout_line_index_to_x(pl, MAX(0, idx - p->pc[p->l[l].piece].start), FALSE, &x);
  return p->l[l].x + x / PS;
}

static const char *par_text(WFlow *f, int line) {
  PangoLayout *lay = wf_line_layout(f, line, 0);
  return lay ? pango_layout_get_text(lay) : "";
}

int wf_hit(WFlow *f, int line, int l, double x) {
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_line(f->b, &it, line);
  int base = gtk_text_iter_get_offset(&it);
  PangoLayoutLine *pl = line_of(f, line, l);
  if (!pl) return base;
  WPar *p = f->pars->pdata[line];
  if (p->brk) return base;
  int idx, trail;
  WLine *ln = &p->l[l];
  pango_layout_line_x_to_index(pl, (int)((x - ln->x) * PANGO_SCALE), &idx, &trail);
  const char *t = par_text(f, line);
  idx += p->pc[ln->piece].start;
  int off = g_utf8_pointer_to_offset(t, t + idx) + trail;
  return base + off;
}

gboolean wf_caret(WFlow *f, int line, int col, gboolean line_end, int *lo, double *x) {
  WPar *p = f->pars && line < (int)f->pars->len ? f->pars->pdata[line] : NULL;
  if (!p || !p->valid) return FALSE;
  *lo = 0;
  *x = p->table ? p->tx : 0;
  if (p->table || p->brk) return TRUE;
  const char *t = par_text(f, line);
  int idx = g_utf8_offset_to_pointer(t, MIN(col, g_utf8_strlen(t, -1))) - t, l = 0;
  while (l + 1 < p->n && idx >= p->l[l + 1].start) l++;
  if (line_end && l > 0 && idx == p->l[l].start) l--;
  *lo = l;
  PangoLayoutLine *pl = line_of(f, line, l);
  if (pl) *x = idx_x(p, pl, l, idx);
  return TRUE;
}

static void set_hex(cairo_t *cr, const char *hex) {
  unsigned v = hex ? strtoul(hex, NULL, 16) : 0;
  cairo_set_source_rgb(cr, ((v >> 16) & 255) / 255.0, ((v >> 8) & 255) / 255.0, (v & 255) / 255.0);
}

static void draw_range(WFlow *f, cairo_t *cr, int line, int l, double x, double y, int s, int e, gboolean mark_end) {
  WPar *p = f->pars->pdata[line];
  WLine *ln = &p->l[l];
  if (p->brk) return;
  const char *t = par_text(f, line);
  long n = g_utf8_strlen(t, -1);
  int bs = g_utf8_offset_to_pointer(t, CLAMP(s, 0, n)) - t, be = g_utf8_offset_to_pointer(t, CLAMP(e, 0, n)) - t;
  int next = l + 1 < p->n ? p->l[l + 1].start : G_MAXINT;
  if (be <= ln->start && !(mark_end && ln->start == be && l == p->n - 1)) return;
  if (bs >= next) return;
  PangoLayoutLine *pl = line_of(f, line, l);
  if (!pl) return;
  int from = MAX(bs, ln->start) - p->pc[ln->piece].start, to = MIN(be, ln->start + ln->len) - p->pc[ln->piece].start;
  double top = y + ln->asc - ln->tasc;
  if (to > from) {
    int *r, nr;
    pango_layout_line_get_x_ranges(pl, from, to, &r, &nr);
    for (int i = 0; i < nr; i++) {
      double a = p->pc[ln->piece].x + r[2 * i] / PS, b = p->pc[ln->piece].x + r[2 * i + 1] / PS;
      cairo_rectangle(cr, x + a, top, b - a, ln->th);
    }
    g_free(r);
  }
  if (mark_end && l == p->n - 1) cairo_rectangle(cr, x + ln->x + ln->w, top, 5, ln->th);
  cairo_fill(cr);
}

static void draw_leaders(WFlow *f, cairo_t *cr, WPar *p, int line, int l, PangoLayoutLine *pl, double x, double base) {
  WDoc *d = f->d;
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_line(f->b, &it, line);
  GSList *tags = gtk_text_iter_get_tags(&it);
  WProps pp;
  wt_context(f);
  wt_para_props(d, tags, &pp);
  g_slist_free(tags);
  WLine *ln = &p->l[l];
  const char *t = par_text(f, line);
  for (int i = ln->start; i < ln->start + ln->len; i++) {
    if (t[i] != '\t') continue;
    double a = idx_x(p, pl, l, i), b = idx_x(p, pl, l, i + 1);
    char leader = 0;
    for (guint k = 0; pp.tabs && k < pp.tabs->len && !leader; k++) {
      WTab *tb = &g_array_index(pp.tabs, WTab, k);
      if (TW(tb->pos) > a + 0.5) { leader = tb->leader; break; }
    }
    if (!leader || b - a < 6) continue;
    cairo_save(cr);
    cairo_set_source_rgb(cr, 0, 0, 0);
    if (leader == '_') { cairo_set_line_width(cr, 0.8); cairo_move_to(cr, x + a, base + 1); cairo_line_to(cr, x + b, base + 1); }
    else {
      double step = leader == '.' ? 4 : 6, r = leader == '.' ? 0.01 : 2.5;
      double ds[2] = {r, step - r};
      cairo_set_line_cap(cr, leader == '.' ? CAIRO_LINE_CAP_ROUND : CAIRO_LINE_CAP_BUTT);
      cairo_set_line_width(cr, leader == '.' ? 1.1 : 0.8);
      double s = ceil((x + a + 2) / step) * step;
      cairo_set_dash(cr, ds, 2, 0);
      cairo_move_to(cr, s, base - (leader == '.' ? 0.6 : 3));
      cairo_line_to(cr, x + b - 2, base - (leader == '.' ? 0.6 : 3));
    }
    cairo_stroke(cr);
    cairo_restore(cr);
  }
}

typedef struct { int w[5]; float sp[5]; const char *col[5]; gboolean dbl[5]; } PBdr;

static void parse_pbdr(const char *xml, PBdr *b) {
  static const char *n[] = {"w:top", "w:left", "w:bottom", "w:right", "w:between"};
  memset(b, 0, sizeof *b);
  char v[32];
  for (int i = 0; i < 5; i++) {
    if (!wu_attr(xml, n[i], "w:val", v, sizeof v) || !strcmp(v, "nil") || !strcmp(v, "none")) continue;
    b->dbl[i] = !strncmp(v, "double", 6);
    b->w[i] = wu_attr(xml, n[i], "w:sz", v, sizeof v) ? MAX(2, atoi(v)) : 4;
    b->sp[i] = wu_attr(xml, n[i], "w:space", v, sizeof v) ? atoi(v) * 96 / 72.0 : 0;
    if (wu_attr(xml, n[i], "w:color", v, sizeof v) && strlen(v) == 6) b->col[i] = g_intern_string(v);
  }
}

static void hv_line(WDoc *d, cairo_t *cr, double w, const char *col, double x1, double y1, double x2, double y2) {
  set_hex(cr, col);
  cairo_set_line_width(cr, MAX(d->px, w));
  cairo_move_to(cr, x1, y1);
  cairo_line_to(cr, x2, y2);
  cairo_stroke(cr);
}

static void draw_frame(WFlow *f, cairo_t *cr, WPar *p, int line, int l0, int l1, double x, double y, double h) {
  WDoc *d = f->d;
  WPar *up = line > 0 ? f->pars->pdata[line - 1] : NULL, *dn = line + 1 < (int)f->pars->len ? f->pars->pdata[line + 1] : NULL;
  PBdr b = {0};
  if (p->pbdr) parse_pbdr(p->pbdr, &b);
  gboolean jt = up && up->valid && up->pbdr == p->pbdr && up->pbg == p->pbg && fabs(up->x0 - p->x0) < 0.5;
  gboolean jb = dn && dn->valid && dn->pbdr == p->pbdr && dn->pbg == p->pbg && fabs(dn->x0 - p->x0) < 0.5;
  double x0 = x + p->x0 - b.sp[1], x1 = x + p->x1 + b.sp[3], y0 = y, y1 = y + h;
  double gb, ga;
  wf_gap(f, line, &gb, &ga);
  if (l0 == 0) y0 -= jt ? gb : b.sp[0];
  if (l1 == p->n) y1 += jb ? ga : b.sp[2];
  if (p->pbg) {
    set_hex(cr, p->pbg);
    cairo_rectangle(cr, x0, y0, x1 - x0, y1 - y0);
    cairo_fill(cr);
  }
  if (!p->pbdr) return;
#define W8(i) (b.w[i] / 8.0 * 96 / 72)
  if (b.w[0] && l0 == 0 && !jt) {
    hv_line(d, cr, W8(0), b.col[0], x0, y0, x1, y0);
    if (b.dbl[0]) hv_line(d, cr, W8(0), b.col[0], x0, y0 - 2.5 * W8(0), x1, y0 - 2.5 * W8(0));
  }
  if (b.w[4] && l0 == 0 && jt) hv_line(d, cr, W8(4), b.col[4], x0, y0, x1, y0);
  if (b.w[2] && l1 == p->n && !jb) {
    hv_line(d, cr, W8(2), b.col[2], x0, y1, x1, y1);
    if (b.dbl[2]) hv_line(d, cr, W8(2), b.col[2], x0, y1 + 2.5 * W8(2), x1, y1 + 2.5 * W8(2));
  }
  if (b.w[1]) hv_line(d, cr, W8(1), b.col[1], x0, y0, x0, y1);
  if (b.w[3]) hv_line(d, cr, W8(3), b.col[3], x1, y0, x1, y1);
#undef W8
}

static void draw_waves(WFlow *f, cairo_t *cr, WPar *p, int line, int l, PangoLayoutLine *pl, GArray *wrong, int base, double x, double by) {
  const char *t = par_text(f, line), *at = t;
  WLine *ln = &p->l[l];
  int st = p->pc[ln->piece].start, end = strlen(t), n = 0;
  for (guint i = 0; i + 1 < wrong->len; i += 2) {
    int s = g_array_index(wrong, int, i), e = g_array_index(wrong, int, i + 1), bs, be;
    for (; n < s && *at; n++) at = g_utf8_next_char(at);
    bs = at - t;
    for (; n < e && *at; n++) at = g_utf8_next_char(at);
    be = MIN(at - t, end);
    if (bs >= ln->start + ln->len) break;
    if (be <= ln->start || wq_typing(f, base + s, base + e)) continue;
    int *r, nr;
    pango_layout_line_get_x_ranges(pl, MAX(bs, ln->start) - st, MIN(be, ln->start + ln->len) - st, &r, &nr);
    for (int k = 0; k < nr; k++) od_spell_wave(cr, x + p->pc[ln->piece].x + r[2 * k] / PS, by, (r[2 * k + 1] - r[2 * k]) / PS, f->d->px);
    g_free(r);
  }
}

void wf_draw(WFlow *f, cairo_t *cr, int line, int l0, int l1, double x, double y) {
  WDoc *d = f->d;
  WPar *p = f->pars->pdata[line];
  if (!p || p->table || !p->n) return;
  l1 = MIN(l1, p->n);
  if (l0 >= l1) return;
  double y0 = p->l[l0].y;
  if (p->pbdr || p->pbg) draw_frame(f, cr, p, line, l0, l1, x, y, p->l[l1 - 1].y + p->l[l1 - 1].h - y0);
  GtkTextIter it, s, e;
  gtk_text_buffer_get_iter_at_line(f->b, &it, line);
  int base = gtk_text_iter_get_offset(&it), len = gtk_text_iter_get_chars_in_line(&it);
  gboolean sel = d->act == f && !d->printing && !d->csel.t && gtk_text_buffer_get_selection_bounds(f->b, &s, &e) && gtk_text_iter_get_offset(&s) < base + MAX(1, len) &&
                 gtk_text_iter_get_offset(&e) > base;
  int so = sel ? gtk_text_iter_get_offset(&s) - base : 0, eo = sel ? gtk_text_iter_get_offset(&e) - base : 0;
  GArray *wrong = wq_words(f, line);
  for (int l = l0; l < l1; l++) {
    WLine *ln = &p->l[l];
    double ly = y + ln->y - y0, by = ly + ln->asc;
    PangoLayoutLine *pl = line_of(f, line, l);
    if (!pl) continue;
    guint k0 = 0;
    if (f->marks && !d->printing) for (guint hi = f->marks->len / 2; k0 < hi; ) { guint m = (k0 + hi) / 2; if (g_array_index(f->marks, int, 2 * m + 1) <= base) k0 = m + 1; else hi = m; }
    for (guint k = 2 * k0; !d->printing && f->marks && k + 1 < f->marks->len; k += 2) {
      int ms = g_array_index(f->marks, int, k), me = g_array_index(f->marks, int, k + 1);
      if (ms >= base + len) break;
      cairo_set_source_rgb(cr, 0.992, 0.886, 0.576);
      draw_range(f, cr, line, l, x, ly, ms - base, me - base, FALSE);
    }
    if (sel) {
      cairo_set_source_rgb(cr, 0.776, 0.855, 0.988);
      draw_range(f, cr, line, l, x, ly, so, eo, eo >= len && p->para_end);
    }
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_move_to(cr, x + ln->x, by);
    pango_cairo_show_layout_line(cr, pl);
    for (int k = 0; k < p->no; k++) {
      WRObj *o = &p->o[k];
      if (!o->o || o->w <= 0 || o->idx < ln->start || o->idx >= ln->start + MAX(1, ln->len)) continue;
      double ox = x + idx_x(p, pl, l, o->idx);
      if (wo_drawn(o->o)) { wv_draw_obj(d, cr, o->o, ox, by - o->asc, o->w, o->h); continue; }
      GSList *tags;
      GtkTextIter oi = it;
      if (o->o->type == WO_LABEL) { if (!gtk_text_iter_ends_line(&oi)) gtk_text_iter_forward_to_line_end(&oi); }
      else gtk_text_iter_forward_chars(&oi, g_utf8_pointer_to_offset(par_text(f, line), par_text(f, line) + o->idx));
      tags = gtk_text_iter_get_tags(&oi);
      if (!tags) { oi = it; tags = gtk_text_iter_get_tags(&oi); }
      WProps rp;
      wt_context(f);
      wt_run_props(d, tags, &rp);
      g_slist_free(tags);
      OdMath *fm = obj_math(o->o, &rp);
      if (fm) {
        cairo_set_source_rgb(cr, 0, 0, 0);
        od_math_draw(fm, cr, ox + 1, by);
        continue;
      }
      PangoLayout *ol = obj_text(d, o->o, &rp, obj_label(d, o->o));
      int tw;
      pango_layout_get_size(ol, &tw, NULL);
      if (o->o->type == WO_LABEL && o->o->lab_jc) ox -= tw / PS * (o->o->lab_jc == 2 ? 1 : 0.5);
      cairo_set_source_rgb(cr, 0, 0, 0);
      cairo_move_to(cr, ox, by);
      pango_cairo_show_layout_line(cr, pango_layout_get_line_readonly(ol, 0));
      g_object_unref(ol);
    }
    if (p->leaders) draw_leaders(f, cr, p, line, l, pl, x, by);
    if (wrong) draw_waves(f, cr, p, line, l, pl, wrong, base, x, by);
    if (d->printing) wpr_links(f, cr, line, l, x, ly, ln->h);
  }
}

gboolean wf_range_box(WFlow *f, int line, int l, int s, int e, double *x0, double *x1, gboolean *obj) {
  WPar *p = f->pars->pdata[line];
  if (p->brk || p->table || l >= p->n) return FALSE;
  WLine *ln = &p->l[l];
  const char *t = par_text(f, line);
  long n = g_utf8_strlen(t, -1);
  int bs = g_utf8_offset_to_pointer(t, CLAMP(s, 0, n)) - t, be = g_utf8_offset_to_pointer(t, CLAMP(e, 0, n)) - t;
  int from = MAX(bs, ln->start), to = MIN(be, ln->start + ln->len);
  PangoLayoutLine *pl = to > from ? line_of(f, line, l) : NULL;
  if (!pl) return FALSE;
  int *r, nr, st = p->pc[ln->piece].start;
  pango_layout_line_get_x_ranges(pl, from - st, to - st, &r, &nr);
  *x0 = 1e9; *x1 = -1e9;
  for (int i = 0; i < nr; i++) { *x0 = MIN(*x0, p->pc[ln->piece].x + r[2 * i] / PS); *x1 = MAX(*x1, p->pc[ln->piece].x + r[2 * i + 1] / PS); }
  g_free(r);
  *obj = FALSE;
  for (int k = 0; k < p->no; k++) if (p->o[k].idx >= from && p->o[k].idx < to && p->o[k].o && wo_drawn(p->o[k].o) && !p->o[k].o->floating) *obj = TRUE;
  return *x1 > *x0;
}

gboolean wf_obj_pos(WFlow *f, int line, int k, int *l, double *x, double *y) {
  WPar *p = f->pars->pdata[line];
  int idx = p->o[k].idx, n = 0;
  while (n + 1 < p->n && idx >= p->l[n + 1].start) n++;
  PangoLayoutLine *pl = line_of(f, line, n);
  if (!pl) return FALSE;
  *l = n;
  *x = idx_x(p, pl, n, idx);
  *y = p->l[n].y + p->l[n].asc - p->o[k].asc;
  return TRUE;
}

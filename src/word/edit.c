#include "word.h"
#include "ui.h"
#include <string.h>

typedef struct { int s, e; GtkTextTag *t; } TRun;
typedef struct {
  char *text;
  int len;
  GArray *runs;
  GPtrArray *objs;
} Snap;

static void snap_free(Snap *s) {
  if (!s) return;
  g_free(s->text);
  g_array_unref(s->runs);
  g_ptr_array_unref(s->objs);
  g_free(s);
}

static Snap *snap_take(WDoc *d, GtkTextBuffer *b, GtkTextIter *s, GtkTextIter *e) {
  Snap *sn = g_new0(Snap, 1);
  sn->text = gtk_text_buffer_get_slice(b, s, e, TRUE);
  sn->len = gtk_text_iter_get_offset(e) - gtk_text_iter_get_offset(s);
  sn->runs = g_array_new(FALSE, FALSE, sizeof(TRun));
  sn->objs = g_ptr_array_new_with_free_func((GDestroyNotify)wo_unref);
  int base = gtk_text_iter_get_offset(s);
  GtkTextIter it = *s;
  GHashTable *open = g_hash_table_new(NULL, NULL);
  while (gtk_text_iter_compare(&it, e) < 0) {
    GtkTextIter n = it;
    gtk_text_iter_forward_to_tag_toggle(&n, NULL);
    if (gtk_text_iter_compare(&n, e) > 0) n = *e;
    if (gtk_text_iter_equal(&n, &it)) gtk_text_iter_forward_char(&n);
    GSList *tags = gtk_text_iter_get_tags(&it);
    int a = gtk_text_iter_get_offset(&it) - base, z = gtk_text_iter_get_offset(&n) - base;
    for (GSList *l = tags; l; l = l->next) {
      int idx = GPOINTER_TO_INT(g_hash_table_lookup(open, l->data));
      if (idx && g_array_index(sn->runs, TRun, idx - 1).e == a) g_array_index(sn->runs, TRun, idx - 1).e = z;
      else {
        TRun r = {a, z, l->data};
        g_array_append_val(sn->runs, r);
        g_hash_table_insert(open, l->data, GINT_TO_POINTER(sn->runs->len));
      }
    }
    g_slist_free(tags);
    it = n;
  }
  g_hash_table_unref(open);
  it = *s;
  for (const char *p = sn->text; *p; p = g_utf8_next_char(p)) {
    if (g_utf8_get_char(p) == 0xFFFC) {
      gtk_text_buffer_get_iter_at_offset(b, &it, base + g_utf8_pointer_to_offset(sn->text, p));
      g_ptr_array_add(sn->objs, wo_ref(wo_of(gtk_text_iter_get_child_anchor(&it))));
    }
  }
  return sn;
}

static GtkTextTag *tag_for(WDoc *d, GtkTextTag *tag) {
  WTag *t = wt_info(tag);
  switch (t->kind) {
  case WK_PSTYLE: case WK_RSTYLE: return ws_get(d, t->s) ? wt_str(d, t->kind, t->s) : NULL;
  case WK_BOLD: case WK_ITALIC: case WK_STRIKE: case WK_SMALLCAPS: case WK_HIDDEN: return wt_bool(d, t->kind, t->v[0]);
  case WK_JC: case WK_SIZE: case WK_VALIGN: return wt_int(d, t->kind, t->v[0]);
  case WK_RAWCH: case WK_INS: case WK_DEL: return wt_str(d, t->kind, t->s);
  case WK_UNDERLINE: case WK_COLOR: case WK_HIGHLIGHT: case WK_SHADE: case WK_LINK: return wt_str(d, t->kind, t->s);
  case WK_FONT: return wt_font(d, t->s, t->family);
  case WK_IND: case WK_SPACING: return wt_raw4(d, t->kind, t->v, t->s);
  case WK_INVIS: case WK_LABEL: return wt_simple(d, t->kind);
  default: return NULL;
  }
}

static void snap_insert(WDoc *d, GtkTextBuffer *b, int off, Snap *sn, gboolean copy, WDoc *from) {
  const char *p = sn->text, *start = p;
  guint oi = 0;
  int pos = off;
  GtkTextIter it;
  while (TRUE) {
    if (!*p || g_utf8_get_char(p) == 0xFFFC) {
      if (p > start) {
        gtk_text_buffer_get_iter_at_offset(b, &it, pos);
        gtk_text_buffer_insert(b, &it, start, p - start);
        pos += g_utf8_strlen(start, p - start);
      }
      if (!*p) break;
      WObj *o = oi < sn->objs->len ? sn->objs->pdata[oi] : NULL;
      oi++;
      gtk_text_buffer_get_iter_at_offset(b, &it, pos);
      if (o && !(from != d && o->type != WO_IMAGE)) {
        if (copy) {
          WObj *c = wo_copy(d, o);
          if (c->comment) wc_copied(d, c);
          if (from != d) {
            g_clear_pointer(&c->xml, g_free);
            c->part = NULL;
            c->floating = FALSE;
            c->in_run = TRUE;
            memset(c->crop, 0, sizeof c->crop);
          }
          wo_insert(d, b, &it, c);
          wo_unref(c);
        } else wo_insert(d, b, &it, o);
      } else gtk_text_buffer_insert(b, &it, " ", 1);
      pos++;
      p = g_utf8_next_char(p);
      start = p;
    } else p = g_utf8_next_char(p);
  }
  GtkTextIter a, z;
  gtk_text_buffer_get_iter_at_offset(b, &a, off);
  gtk_text_buffer_get_iter_at_offset(b, &z, off + sn->len);
  gtk_text_buffer_remove_all_tags(b, &a, &z);
  for (guint i = 0; i < sn->runs->len; i++) {
    TRun *r = &g_array_index(sn->runs, TRun, i);
    GtkTextTag *t = from == d ? r->t : tag_for(d, r->t);
    if (!t) continue;
    gtk_text_buffer_get_iter_at_offset(b, &a, off + r->s);
    gtk_text_buffer_get_iter_at_offset(b, &z, off + r->e);
    gtk_text_buffer_apply_tag(b, t, &a, &z);
  }
}

typedef enum { U_INSERT, U_DELETE, U_TAG, U_TABLE, U_GEOM, U_SECT } UKind;

typedef struct {
  UKind k;
  GtkTextBuffer *b;
  int off, len;
  Snap *snap;
  GtkTextTag *tag;
  gboolean apply;
  GArray *had;
  WObj *obj;
  WDoc *d;
  WTable *t0, *t1;
  WGeom g0, g1;
  char *x0, *x1;
} UOp;

typedef struct {
  GPtrArray *ops;
  GtkTextBuffer *b0, *b1;
  int c0, c1, page;
  gboolean typing;
  gint64 time;
  guint id;
} UGroup;

typedef struct { GtkTextBuffer *b; int a, z; } Touched;

struct WUndo {
  GPtrArray *undo, *redo;
  UGroup *open;
  int depth;
  GPtrArray *undo0, *redo0;
  GArray *touched;
  GPtrArray *bufs;
  GtkTextBuffer *begin_buf;
  int begin_cur;
};

static void op_free(UOp *o) {
  snap_free(o->snap);
  if (o->had) g_array_unref(o->had);
  if (o->b) g_object_unref(o->b);
  wtab_free(o->t0);
  wtab_free(o->t1);
  wo_unref(o->obj);
  g_free(o->x0); g_free(o->x1);
  g_free(o);
}

static void group_free(UGroup *g) {
  g_ptr_array_unref(g->ops);
  g_clear_object(&g->b0);
  g_clear_object(&g->b1);
  g_free(g);
}

static int cursor_off(GtkTextBuffer *b) {
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_mark(b, &it, gtk_text_buffer_get_insert(b));
  return gtk_text_iter_get_offset(&it);
}

static Touched *touched(WDoc *d, GtkTextBuffer *b, int a, int z) {
  GArray *t = d->undo->touched;
  for (guint i = 0; i < t->len; i++) if (g_array_index(t, Touched, i).b == b) return &g_array_index(t, Touched, i);
  Touched n = {b, a, z};
  g_array_append_val(t, n);
  return &g_array_index(t, Touched, t->len - 1);
}

static void touch_insert(WDoc *d, GtkTextBuffer *b, int off, int n) {
  Touched *t = touched(d, b, off, off);
  if (off <= t->z) t->z += n;
  t->a = MIN(t->a, off);
  t->z = MAX(t->z, off + n);
}

static void touch_delete(WDoc *d, GtkTextBuffer *b, int off, int n) {
  Touched *t = touched(d, b, off, off + n);
  t->a = MIN(t->a, off);
  t->z = MAX(off, t->z - n);
}

static void touch(WDoc *d, GtkTextBuffer *b, int a, int z) {
  Touched *t = touched(d, b, a, z);
  t->a = MIN(t->a, a);
  t->z = MAX(t->z, z);
}

static gboolean recording(WDoc *d) { return d->undo && !d->replaying && !d->loading; }

static void group_close(WDoc *d);

static void add_op(WDoc *d, GtkTextBuffer *b, UOp *o) {
  struct WUndo *u = d->undo;
  if (b) o->b = g_object_ref(b);
  if (!u->open) {
    UGroup *g = u->open = g_new0(UGroup, 1);
    g->ops = g_ptr_array_new_with_free_func((GDestroyNotify)op_free);
    GtkTextBuffer *cb = u->depth && u->begin_buf ? u->begin_buf : d->act ? d->act->b : d->buf;
    g->b0 = g_object_ref(cb);
    g->c0 = u->depth && u->begin_buf ? u->begin_cur : cursor_off(cb);
    g->page = d->act_page;
    g->time = g_get_monotonic_time();
  }
  g_ptr_array_add(u->open->ops, o);
  if (u->redo->len) g_ptr_array_set_size(u->redo, 0);
  if (!u->depth) group_close(d);
}

static void after_insert(GtkTextBuffer *b, GtkTextIter *at, const char *text, int len, WDoc *d);

static void insert_op(WDoc *d, GtkTextBuffer *b, GtkTextIter *at, int n) {
  int end = gtk_text_iter_get_offset(at), off = end - n;
  GtkTextIter s;
  gtk_text_buffer_get_iter_at_offset(b, &s, off);
  UOp *o = g_new0(UOp, 1);
  o->k = U_INSERT;
  o->off = off;
  o->len = n;
  o->snap = snap_take(d, b, &s, at);
  touch_insert(d, b, off, n);
  add_op(d, b, o);
}

static void on_insert(GtkTextBuffer *b, GtkTextIter *at, const char *text, int len, WDoc *d) {
  if (!recording(d)) return;
  if (!d->internal) d->sp_typing = TRUE;
  insert_op(d, b, at, g_utf8_strlen(text, len));
}

static void on_anchor(GtkTextBuffer *b, GtkTextIter *at, GtkTextChildAnchor *a, WDoc *d) {
  if (!recording(d)) return;
  insert_op(d, b, at, 1);
  wr_inserted(d, b, gtk_text_iter_get_offset(at) - 1, 1);
}

static void on_delete(GtkTextBuffer *b, GtkTextIter *s, GtkTextIter *e, WDoc *d) {
  if (!recording(d)) return;
  int off = gtk_text_iter_get_offset(s), len = gtk_text_iter_get_offset(e) - off;
  if (len <= 0) return;
  if (!d->internal) d->sp_typing = TRUE;
  UOp *o = g_new0(UOp, 1);
  o->k = U_DELETE;
  o->off = off;
  o->len = len;
  o->snap = snap_take(d, b, s, e);
  touch_delete(d, b, off, len);
  add_op(d, b, o);
}

static void tag_op(GtkTextBuffer *b, GtkTextTag *tag, GtkTextIter *s, GtkTextIter *e, WDoc *d, gboolean apply) {
  if (!recording(d)) return;
  WTag *t = wt_info(tag);
  if (!t) return;
  UOp *o = g_new0(UOp, 1);
  o->k = U_TAG;
  o->tag = tag;
  o->apply = apply;
  o->off = gtk_text_iter_get_offset(s);
  o->len = gtk_text_iter_get_offset(e) - o->off;
  o->had = g_array_new(FALSE, FALSE, sizeof(int));
  GtkTextIter it = *s;
  gboolean in = gtk_text_iter_has_tag(&it, tag);
  int start = o->off;
  while (gtk_text_iter_compare(&it, e) < 0) {
    GtkTextIter n = it;
    if (!gtk_text_iter_forward_to_tag_toggle(&n, tag) || gtk_text_iter_compare(&n, e) > 0) n = *e;
    if (in) {
      int a = MAX(start, gtk_text_iter_get_offset(&it)), z = gtk_text_iter_get_offset(&n);
      g_array_append_val(o->had, a);
      g_array_append_val(o->had, z);
    }
    in = !in;
    it = n;
  }
  touch(d, b, o->off, o->off + o->len);
  add_op(d, b, o);
}

static void on_apply(GtkTextBuffer *b, GtkTextTag *t, GtkTextIter *s, GtkTextIter *e, WDoc *d) { wr_format(d, b, t, s, e, TRUE); tag_op(b, t, s, e, d, TRUE); }
static void on_remove(GtkTextBuffer *b, GtkTextTag *t, GtkTextIter *s, GtkTextIter *e, WDoc *d) { wr_format(d, b, t, s, e, FALSE); tag_op(b, t, s, e, d, FALSE); }

static void fixups(WDoc *d);

void wu_begin(WDoc *d) {
  struct WUndo *u = d->undo;
  if (!u || d->replaying || d->loading) return;
  if (u->depth++) return;
  g_array_set_size(u->touched, 0);
  u->begin_buf = d->act ? d->act->b : d->buf;
  u->begin_cur = cursor_off(u->begin_buf);
}

void wu_end(WDoc *d) {
  struct WUndo *u = d->undo;
  if (!u || d->replaying || d->loading || u->depth <= 0) return;
  if (u->depth == 1) {
    fixups(d);
    wr_commit(d);
    u->depth = 0;
    group_close(d);
  } else u->depth--;
}

static gboolean is_typing(UGroup *g) {
  int inserts = 0;
  for (guint i = 0; i < g->ops->len; i++) {
    UOp *o = g->ops->pdata[i];
    if (o->k != U_INSERT && o->k != U_TAG) return FALSE;
    if (o->k == U_INSERT && o->len == 1 && g_utf8_get_char(o->snap->text) == 0xFFFC) continue;
    if (o->k == U_INSERT) {
      inserts++;
      if (o->len != 1 || o->snap->text[0] == '\n' || o->snap->text[0] == ' ') return FALSE;
    }
  }
  return inserts == 1;
}

static void group_close(WDoc *d) {
  struct WUndo *u = d->undo;
  UGroup *g = u->open;
  u->open = NULL;
  if (!g) return;
  g->b1 = g_object_ref(d->act ? d->act->b : d->buf);
  g->c1 = cursor_off(g->b1);
  static guint ids;
  g->id = ++ids;
  g->typing = is_typing(g);
  UGroup *prev = u->undo->len ? g_ptr_array_index(u->undo, u->undo->len - 1) : NULL;
  if (g->typing && prev && prev->typing && prev->b1 == g->b0 && g->time - prev->time < 4000000 && prev->c1 == g->c0) {
    for (guint i = 0; i < g->ops->len; i++) g_ptr_array_add(prev->ops, g->ops->pdata[i]);
    g_ptr_array_set_free_func(g->ops, NULL);
    prev->c1 = g->c1;
    prev->time = g->time;
    prev->id = g->id;
    group_free(g);
  } else {
    g_ptr_array_add(u->undo, g);
    if (u->undo->len > 500) g_ptr_array_remove_index(u->undo, 0);
  }
  od_doc_set_modified(d->od, TRUE);
  web_sync(d);
}

static void set_geom(UOp *o, gboolean undo) {
  WObj *x = o->obj;
  x->g = undo ? o->g0 : o->g1;
  g_free(x->xml);
  x->xml = g_strdup(undo ? o->x0 : o->x1);
  GtkTextBuffer *b;
  GtkTextIter it;
  if (!wo_where(x, &b, &it)) return;
  WFlow *f = wf_of(b);
  wf_touch(f);
  wf_dirty(f, gtk_text_iter_get_line(&it), gtk_text_iter_get_line(&it));
}

void wu_geom(WDoc *d, WObj *obj, const WGeom *g) {
  if (!memcmp(&obj->g, g, sizeof *g)) return;
  UOp *o = g_new0(UOp, 1);
  o->k = U_GEOM;
  o->obj = wo_ref(obj);
  o->g0 = obj->g;
  o->x0 = g_strdup(obj->xml);
  wo_set_geom(obj, g);
  o->g1 = obj->g;
  o->x1 = g_strdup(obj->xml);
  set_geom(o, FALSE);
  wu_begin(d);
  add_op(d, NULL, o);
  wu_end(d);
}

void wu_table(WDoc *d, WTable *t, WTable *before) {
  if (!recording(d)) { wtab_free(before); return; }
  UOp *o = g_new0(UOp, 1);
  o->k = U_TABLE;
  o->obj = wo_ref(t->obj);
  o->t0 = before;
  o->t1 = wtab_state(d, t);
  add_op(d, NULL, o);
}

gboolean wu_live(WDoc *d, WFlow *f) {
  for (int i = 0; f && i < 20; i++) {
    if (f == d->body) return TRUE;
    if (f->note) return f->note->placed;
    if (f->part && !f->cell && !f->shape_obj) return TRUE;
    GtkTextIter it;
    f = wf_parent(f, &it);
  }
  return FALSE;
}

void wu_body_sect(WDoc *d, const char *xml) {
  if (!g_strcmp0(d->body_sectpr, xml)) return;
  UOp *o = g_new0(UOp, 1);
  o->k = U_SECT;
  o->x0 = g_strdup(d->body_sectpr);
  o->x1 = g_strdup(xml);
  g_free(d->body_sectpr);
  d->body_sectpr = g_strdup(xml);
  wp_dirty(d, 0);
  if (!recording(d)) { op_free(o); return; }
  wu_begin(d);
  add_op(d, NULL, o);
  wu_end(d);
}

static void replay(WDoc *d, UGroup *g, gboolean undo) {
  d->csel.t = NULL;
  d->osel = NULL;
  d->replaying = TRUE;
  d->osel = NULL;
  for (guint k = 0; k < g->ops->len; k++) {
    UOp *o = g->ops->pdata[undo ? g->ops->len - 1 - k : k];
    GtkTextIter a, z;
    if (o->k == U_GEOM) { set_geom(o, undo); d->osel = o->obj; continue; }
    if (o->k == U_TABLE) { wtab_restore(d, o->obj->table, undo ? o->t0 : o->t1); continue; }
    if (o->k == U_SECT) { g_free(d->body_sectpr); d->body_sectpr = g_strdup(undo ? o->x0 : o->x1); wp_dirty(d, 0); continue; }
    gboolean del = (o->k == U_INSERT) == undo;
    if (o->k == U_TAG) {
      gtk_text_buffer_get_iter_at_offset(o->b, &a, o->off);
      gtk_text_buffer_get_iter_at_offset(o->b, &z, o->off + o->len);
      if (undo) {
        if (o->apply) gtk_text_buffer_remove_tag(o->b, o->tag, &a, &z);
        for (guint i = 0; i + 1 < o->had->len; i += 2) {
          gtk_text_buffer_get_iter_at_offset(o->b, &a, g_array_index(o->had, int, i));
          gtk_text_buffer_get_iter_at_offset(o->b, &z, g_array_index(o->had, int, i + 1));
          gtk_text_buffer_apply_tag(o->b, o->tag, &a, &z);
        }
      } else if (o->apply) gtk_text_buffer_apply_tag(o->b, o->tag, &a, &z);
      else gtk_text_buffer_remove_tag(o->b, o->tag, &a, &z);
    } else if (del) {
      gtk_text_buffer_get_iter_at_offset(o->b, &a, o->off);
      gtk_text_buffer_get_iter_at_offset(o->b, &z, o->off + o->len);
      gtk_text_buffer_delete(o->b, &a, &z);
    } else snap_insert(d, o->b, o->off, o->snap, FALSE, d);
  }
  d->replaying = FALSE;
  wn_renumber(d);
  WObj *sel = d->osel;
  WFlow *f = wf_of(undo ? g->b0 : g->b1);
  if (!wu_live(d, f)) f = d->body;
  d->act_page = g->page;
  wv_set_flow(d, f);
  GtkTextIter c;
  gtk_text_buffer_get_iter_at_offset(f->b, &c, MIN(undo ? g->c0 : g->c1, gtk_text_buffer_get_char_count(f->b) - 1));
  gtk_text_buffer_place_cursor(f->b, &c);
  if (wo_where(sel, NULL, &c)) d->osel = sel;
  wl_renumber(d);
  wv_find_forget(d);
  od_doc_set_modified(d->od, TRUE);
  wv_show_caret(d);
  web_sync(d);
}

void wu_stash(WDoc *d, gboolean on) {
  struct WUndo *u = d->undo;
  if (!u || on == (u->undo0 != NULL)) return;
  if (on) {
    u->undo0 = u->undo;
    u->redo0 = u->redo;
    u->undo = g_ptr_array_new_with_free_func((GDestroyNotify)group_free);
    u->redo = g_ptr_array_new_with_free_func((GDestroyNotify)group_free);
  } else {
    g_ptr_array_unref(u->undo);
    g_ptr_array_unref(u->redo);
    u->undo = g_steal_pointer(&u->undo0);
    u->redo = g_steal_pointer(&u->redo0);
  }
}

void wu_undo(WDoc *d) {
  if (d->rev_view) { wr_show(d, WR_VIEW_ALL); return; }
  struct WUndo *u = d->undo;
  if (!u || !u->undo->len) return;
  UGroup *g = g_ptr_array_steal_index(u->undo, u->undo->len - 1);
  replay(d, g, TRUE);
  g_ptr_array_add(u->redo, g);
}

void wu_redo(WDoc *d) {
  struct WUndo *u = d->undo;
  if (!u || !u->redo->len) return;
  UGroup *g = g_ptr_array_steal_index(u->redo, u->redo->len - 1);
  replay(d, g, FALSE);
  g->typing = FALSE;
  g_ptr_array_add(u->undo, g);
}

gboolean wu_can_undo(WDoc *d) { return !d->rev_view && d->undo && d->undo->undo->len; }
int wu_depth(WDoc *d) { return d->undo ? (int)d->undo->undo->len : 0; }
guint wu_stamp(WDoc *d) { return wu_can_undo(d) ? ((UGroup *)g_ptr_array_index(d->undo->undo, d->undo->undo->len - 1))->id : 0; }
void wu_seal(WDoc *d) { if (wu_can_undo(d)) ((UGroup *)g_ptr_array_index(d->undo->undo, d->undo->undo->len - 1))->typing = FALSE; }
gboolean wu_can_redo(WDoc *d) { return d->undo && d->undo->redo->len; }

void wu_init(WDoc *d) {
  d->undo = g_new0(struct WUndo, 1);
  d->undo->undo = g_ptr_array_new_with_free_func((GDestroyNotify)group_free);
  d->undo->redo = g_ptr_array_new_with_free_func((GDestroyNotify)group_free);
  d->undo->bufs = g_ptr_array_new_with_free_func(g_object_unref);
  d->undo->touched = g_array_new(FALSE, FALSE, sizeof(Touched));
  d->pending_fmt = g_hash_table_new(NULL, NULL);
}

static void clip_forget(WDoc *d);

void wu_free(WDoc *d) {
  struct WUndo *u = d->undo;
  clip_forget(d);
  if (!u) return;
  for (guint i = 0; i < u->bufs->len; i++)
    g_signal_handlers_disconnect_matched(u->bufs->pdata[i], G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, d);
  if (u->open) group_free(u->open);
  wu_stash(d, FALSE);
  g_ptr_array_unref(u->undo);
  g_ptr_array_unref(u->redo);
  g_ptr_array_unref(u->bufs);
  g_array_unref(u->touched);
  g_free(u);
  d->undo = NULL;
}

static void on_mark_set(GtkTextBuffer *b, GtkTextIter *it, GtkTextMark *m, WDoc *d);

void wu_attach(WDoc *d, GtkTextBuffer *b) {
  if (!d->undo || g_object_get_data(G_OBJECT(b), "od-undo")) return;
  g_object_set_data(G_OBJECT(b), "od-undo", d);
  g_ptr_array_add(d->undo->bufs, g_object_ref(b));
  g_signal_connect_after(b, "insert-text", G_CALLBACK(on_insert), d);
  g_signal_connect_after(b, "insert-text", G_CALLBACK(after_insert), d);
  g_signal_connect_after(b, "insert-child-anchor", G_CALLBACK(on_anchor), d);
  g_signal_connect(b, "delete-range", G_CALLBACK(on_delete), d);
  g_signal_connect(b, "apply-tag", G_CALLBACK(on_apply), d);
  g_signal_connect(b, "remove-tag", G_CALLBACK(on_remove), d);
  g_signal_connect_after(b, "mark-set", G_CALLBACK(on_mark_set), d);
}

GtkTextBuffer *we_buffer(WDoc *d) { return d->act ? d->act->b : d->buf; }

gboolean we_can(WDoc *d) { return d->editing && !d->rev_view && d->undo && d->act && !d->act->readonly; }

static void line_bounds(GtkTextIter *ls, GtkTextIter *le) {
  gtk_text_iter_set_line_offset(ls, 0);
  *le = *ls;
  if (!gtk_text_iter_forward_line(le)) gtk_text_iter_forward_to_end(le);
}

static GtkTextIter body_start(GtkTextIter *ls) {
  GtkTextIter b = *ls;
  WObj *o = wo_of(gtk_text_iter_get_child_anchor(&b));
  if (o && o->type == WO_LABEL) gtk_text_iter_forward_char(&b);
  return b;
}

static WObj *block_of(GtkTextIter *ls) {
  WObj *o = wo_of(gtk_text_iter_get_child_anchor(ls));
  return o && (o->type == WO_TABLE || o->type == WO_BLOCKRAW || o->type == WO_PB) ? o : NULL;
}

void we_para_props(WDoc *d, GtkTextIter *it, WProps *pp) {
  GtkTextIter ls = *it;
  gtk_text_iter_set_line_offset(&ls, 0);
  GtkTextIter b = body_start(&ls);
  if (d->has_rev) { wr_para(it, &ls, &b); gtk_text_iter_set_line_offset(&b, 0); b = body_start(&b); }
  GSList *tags = gtk_text_iter_get_tags(&b);
  wt_context(wf_of(gtk_text_iter_get_buffer(it)));
  wt_para_props(d, tags, pp);
  g_slist_free(tags);
}

static GtkTextTag *tag_of_kind(GtkTextIter *it, WKind k) {
  GSList *tags = gtk_text_iter_get_tags(it);
  GtkTextTag *r = NULL;
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (t && t->kind == k) r = l->data;
  }
  g_slist_free(tags);
  return r;
}

void we_drop_kind(WDoc *d, GtkTextBuffer *b, WKind k, GtkTextIter *s, GtkTextIter *e) {
  GHashTableIter hi;
  gpointer key, v;
  GPtrArray *list = g_ptr_array_new();
  g_hash_table_iter_init(&hi, d->tags);
  while (g_hash_table_iter_next(&hi, &key, &v)) {
    WTag *t = wt_info(v);
    if (t && t->kind == k) g_ptr_array_add(list, v);
  }
  for (guint i = 0; i < list->len; i++) {
    GtkTextIter a = *s, z = *e;
    gboolean present = gtk_text_iter_has_tag(&a, list->pdata[i]);
    if (!present) {
      GtkTextIter t = a;
      present = gtk_text_iter_forward_to_tag_toggle(&t, list->pdata[i]) && gtk_text_iter_compare(&t, &z) < 0;
    }
    if (present) gtk_text_buffer_remove_tag(b, list->pdata[i], &a, &z);
  }
  g_ptr_array_unref(list);
}

typedef struct { GtkTextBuffer *b; int s, e; } Range;

static GArray *sel_ranges(WDoc *d) {
  GArray *r = g_array_new(FALSE, FALSE, sizeof(Range));
  if (d->csel.t) {
    GHashTable *seen = g_hash_table_new(NULL, NULL);
    for (int i = d->csel.r0; i <= d->csel.r1; i++)
      for (int k = d->csel.c0; k <= d->csel.c1; k++) {
        WCell *c = wtab_at(d->csel.t, i, k);
        if (!c || !g_hash_table_add(seen, c)) continue;
        wu_attach(d, c->buf);
        Range x = {c->buf, 0, gtk_text_buffer_get_char_count(c->buf) - 1};
        g_array_append_val(r, x);
      }
    g_hash_table_unref(seen);
    return r;
  }
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter s, e;
  gtk_text_buffer_get_selection_bounds(b, &s, &e);
  Range x = {b, gtk_text_iter_get_offset(&s), gtk_text_iter_get_offset(&e)};
  g_array_append_val(r, x);
  return r;
}

static void fix_blocks(WDoc *d, GtkTextBuffer *b, int a, int z) {
  GtkTextIter it;
  d->internal = TRUE;
  gtk_text_buffer_get_iter_at_offset(b, &it, a);
  gtk_text_iter_set_line_offset(&it, 0);
  gtk_text_iter_backward_line(&it);
  for (int off = gtk_text_iter_get_offset(&it); off <= z + 1; off++) {
    gtk_text_buffer_get_iter_at_offset(b, &it, off);
    if (gtk_text_iter_is_end(&it)) break;
    WObj *o = block_of(&it);
    if (!o) continue;
    const char *brk = o->type == WO_PB ? "\xe2\x80\xa9" : "\n";
    if (!gtk_text_iter_starts_line(&it)) { gtk_text_buffer_insert(b, &it, brk, -1); off++; z++; }
    gtk_text_buffer_get_iter_at_offset(b, &it, off + 1);
    if (!gtk_text_iter_ends_line(&it)) { gtk_text_buffer_insert(b, &it, brk, -1); z++; }
    GtkTextIter ls, le;
    gtk_text_buffer_get_iter_at_offset(b, &ls, off);
    line_bounds(&ls, &le);
    GtkTextTag *own = o->type == WO_PB ? wt_simple(d, WK_PB) : wt_block(d, o->table ? o->table->ind : 0, 0);
    GtkTextIter nl;
    gtk_text_buffer_get_iter_at_offset(b, &nl, off + 1);
    for (int p = 0; p < 2; p++) {
      GSList *tags = gtk_text_iter_get_tags(p ? &nl : &ls);
      gboolean has = FALSE;
      for (GSList *l = tags; l; l = l->next) {
        WTag *t = wt_info(l->data);
        if (t->kind == WK_PB || t->kind == WK_BLOCK) has = TRUE;
        else if (o->type != WO_PB && WK_IS_PARA(t->kind)) gtk_text_buffer_remove_tag(b, l->data, &ls, &le);
      }
      g_slist_free(tags);
      if (!has) gtk_text_buffer_apply_tag(b, own, &ls, &le);
    }
  }
  d->internal = FALSE;
}

static gboolean markers_only(const GtkTextIter *ls) {
  GtkTextIter it = *ls;
  for (int n = 0;; n++, gtk_text_iter_forward_char(&it)) {
    if (gtk_text_iter_get_char(&it) == '\n') return n && !tag_of_kind(&it, WK_PSTYLE);
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
    if (!o || o->type != WO_RAW || o->in_run || tag_of_kind(&it, WK_PSTYLE)) return FALSE;
  }
}

static void fix_lines(WDoc *d, GtkTextBuffer *b, int a, int z) {
  GtkTextTag *pb = wt_simple(d, WK_PB);
  int nlines = wf_lines(wf_of(b));
  GtkTextIter it, stop;
  gtk_text_buffer_get_iter_at_offset(b, &it, a);
  gtk_text_iter_set_line_offset(&it, 0);
  gtk_text_buffer_get_iter_at_offset(b, &stop, z);
  int last = gtk_text_iter_get_line(&stop);
  if (gtk_text_iter_get_line(&it) > 0) gtk_text_iter_backward_line(&it);
  while (gtk_text_iter_get_line(&it) <= last + 1) {
    int line = gtk_text_iter_get_line(&it);
    if (line >= nlines) break;
    GtkTextIter ls = it, le;
    line_bounds(&ls, &le);
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&ls));
    if (o && (o->type == WO_TABLE || o->type == WO_BLOCKRAW || (o->type == WO_RAW && markers_only(&ls)))) { if (!gtk_text_iter_forward_line(&it)) break; continue; }
    gboolean is_pb = o && o->type == WO_PB;
    gboolean has_pb = gtk_text_iter_has_tag(&ls, pb);
    if (!is_pb && has_pb) gtk_text_buffer_remove_tag(b, pb, &ls, &le);
    else if (is_pb) gtk_text_buffer_apply_tag(b, pb, &ls, &le);
    GtkTextIter bs = body_start(&ls);
    if (!is_pb && !tag_of_kind(&bs, WK_PSTYLE) && !tag_of_kind(&bs, WK_BLOCK)) {
      GtkTextIter src = ls;
      gboolean found = FALSE;
      if (gtk_text_iter_backward_line(&src)) found = tag_of_kind(&src, WK_PSTYLE) != NULL;
      GSList *tags = found ? gtk_text_iter_get_tags(&src) : NULL;
      if (found) {
        for (GSList *l = tags; l; l = l->next) {
          WTag *t = wt_info(l->data);
          if (t && WK_IS_PARA(t->kind) && t->kind != WK_SECT && t->kind != WK_PB && t->kind != WK_BLOCK)
            gtk_text_buffer_apply_tag(b, l->data, &ls, &le);
        }
      } else gtk_text_buffer_apply_tag(b, wt_str(d, WK_PSTYLE, ws_default_para(d)), &ls, &le);
      g_slist_free(tags);
      gtk_text_buffer_get_iter_at_line(b, &ls, line);
      line_bounds(&ls, &le);
    }
    if (!is_pb) {
      bs = body_start(&ls);
      GSList *keep = gtk_text_iter_get_tags(&bs);
      GtkTextIter t = bs;
      GPtrArray *drop = g_ptr_array_new();
      while (gtk_text_iter_forward_to_tag_toggle(&t, NULL) && gtk_text_iter_compare(&t, &le) < 0) {
        GSList *tg = gtk_text_iter_get_toggled_tags(&t, TRUE);
        for (GSList *l = tg; l; l = l->next) {
          WTag *w = wt_info(l->data);
          if (w && WK_IS_PARA(w->kind) && w->kind != WK_PB && w->kind != WK_BLOCK &&
              !g_slist_find(keep, l->data) && !g_ptr_array_find(drop, l->data, NULL))
            g_ptr_array_add(drop, l->data);
        }
        g_slist_free(tg);
      }
      GtkTextIter nl = le;
      gtk_text_iter_backward_char(&nl);
      GtkTextTag *end = gtk_text_iter_get_char(&nl) == '\n' ? tag_of_kind(&nl, WK_SECT) : NULL;
      if (end && g_ptr_array_remove(drop, end)) keep = g_slist_prepend(keep, end);
      if (drop->len || gtk_text_iter_get_offset(&le) > gtk_text_iter_get_offset(&bs)) {
        for (guint i = 0; i < drop->len; i++) gtk_text_buffer_remove_tag(b, drop->pdata[i], &ls, &le);
        for (GSList *l = keep; l; l = l->next) {
          WTag *w = wt_info(l->data);
          if (w && WK_IS_PARA(w->kind) && w->kind != WK_PB && w->kind != WK_BLOCK) {
            GtkTextIter a = ls, z = le;
            GtkTextIter chk = a;
            gboolean full = gtk_text_iter_has_tag(&chk, l->data) && !gtk_text_iter_forward_to_tag_toggle(&chk, l->data);
            if (!full && gtk_text_iter_compare(&chk, &z) < 0) full = FALSE;
            else if (gtk_text_iter_compare(&chk, &z) >= 0 && gtk_text_iter_has_tag(&a, l->data)) full = TRUE;
            if (!full) gtk_text_buffer_apply_tag(b, l->data, &a, &z);
          }
        }
      }
      g_ptr_array_unref(drop);
      g_slist_free(keep);
      gtk_text_buffer_get_iter_at_line(b, &ls, line);
      line_bounds(&ls, &le);
      bs = body_start(&ls);
    }
    GtkTextTag *sect = tag_of_kind(&bs, WK_SECT);
    if (sect) {
      GtkTextIter nx = le;
      if (!gtk_text_iter_is_end(&nx) && gtk_text_iter_has_tag(&nx, sect)) {
        GtkTextIter bend = le;
        gtk_text_iter_backward_char(&bend);
        if (gtk_text_iter_get_char(&bend) == '\n') gtk_text_buffer_remove_tag(b, sect, &ls, &le);
      }
    }
    gtk_text_buffer_get_iter_at_line(b, &it, line);
    if (!gtk_text_iter_forward_line(&it)) break;
  }
}

static gboolean renum_idle(gpointer data) {
  WDoc *d = data;
  d->renum_id = 0;
  wl_renumber(d);
  return G_SOURCE_REMOVE;
}

static void fixups(WDoc *d) {
  struct WUndo *u = d->undo;
  for (guint i = 0; i < u->touched->len; i++) {
    Touched t = g_array_index(u->touched, Touched, i);
    WFlow *f = wf_of(t.b);
    if (!f) continue;
    d->internal = TRUE;
    d->rev_raw++;
    wf_seal(f);
    d->rev_raw--;
    d->internal = FALSE;
    fix_blocks(d, t.b, t.a, t.z);
    d->internal = TRUE;
    d->rev_raw++;
    wf_seal(f);
    d->rev_raw--;
    t = g_array_index(u->touched, Touched, i);
    int z = MIN(t.z, gtk_text_buffer_get_char_count(t.b)), a = MIN(t.a, z);
    d->internal = FALSE;
    fix_lines(d, t.b, a, z);
    z = MIN(g_array_index(u->touched, Touched, i).z, gtk_text_buffer_get_char_count(t.b) - 1);
    wl_ensure(d, t.b, MIN(a, z), z);
  }
  if (u->touched->len && !d->renum_id) d->renum_id = g_idle_add(renum_idle, d);
  if (d->matches && d->matches->len && u->touched->len) wv_find_forget(d);
}

static gboolean run_kind(WKind k) { return WK_IS_RUN(k) && k != WK_LINK; }

static void typed_look(GtkTextBuffer *b, GtkTextIter *at, const char *text, int len, WDoc *d);

static void after_insert(GtkTextBuffer *b, GtkTextIter *at, const char *text, int len, WDoc *d) {
  if (d->loading || d->replaying || !d->undo) return;
  int n = g_utf8_strlen(text, len), off = gtk_text_iter_get_offset(at) - n;
  if (!d->internal && d->undo->depth) {
    d->internal = TRUE;
    typed_look(b, at, text, len, d);
    d->internal = FALSE;
  }
  wr_inserted(d, b, off, n);
}

static void typed_look(GtkTextBuffer *b, GtkTextIter *at, const char *text, int len, WDoc *d) {
  int n = g_utf8_strlen(text, len);
  int end = gtk_text_iter_get_offset(at), off = end - n;
  GtkTextIter s, e, src;
  gtk_text_buffer_get_iter_at_offset(b, &s, off);
  e = s;
  gtk_text_iter_forward_chars(&e, n);
  src = s;
  gboolean have = FALSE;
  if (d->has_rev) wr_back_dead(&src);
  if (gtk_text_iter_get_line_offset(&src) > 0 && gtk_text_iter_backward_char(&src)) {
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&src));
    have = !o || o->type != WO_LABEL;
  }
  if (!have) { src = e; if (d->has_rev) wr_fwd_dead(&src); have = !gtk_text_iter_is_end(&src); }
  GSList *want = have ? gtk_text_iter_get_tags(&src) : NULL;
  GSList *cur = gtk_text_iter_get_tags(&s);
  for (GSList *l = cur; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (t && (t->kind == WK_RAWCH || t->kind == WK_LABEL || t->kind == WK_INVIS || t->kind == WK_INS || t->kind == WK_DEL || t->kind == WK_RCHG || t->kind == WK_PCHG || (run_kind(t->kind) && !g_slist_find(want, l->data))))
      gtk_text_buffer_remove_tag(b, l->data, &s, &e);
  }
  GtkTextTag *src_link = NULL;
  for (GSList *l = want; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (!t) continue;
    if (t->kind == WK_LINK) src_link = l->data;
    if (run_kind(t->kind) && !g_hash_table_contains(d->pending_fmt, GINT_TO_POINTER(t->kind)))
      gtk_text_buffer_apply_tag(b, l->data, &s, &e);
  }
  if (src_link) {
    GtkTextIter after = e;
    if (gtk_text_iter_is_end(&after) || !gtk_text_iter_has_tag(&after, src_link)) gtk_text_buffer_remove_tag(b, src_link, &s, &e);
  }
  GHashTableIter hi;
  gpointer k, v;
  g_hash_table_iter_init(&hi, d->pending_fmt);
  while (g_hash_table_iter_next(&hi, &k, &v)) {
    we_drop_kind(d, b, GPOINTER_TO_INT(k), &s, &e);
    if (v) gtk_text_buffer_apply_tag(b, v, &s, &e);
  }
  if (!tag_of_kind(&s, WK_PSTYLE) && have) {
    if (d->has_rev && !gtk_text_iter_is_end(&e)) { g_slist_free(want); want = gtk_text_iter_get_tags(&e); }
    for (GSList *l = want; l; l = l->next) {
      WTag *t = wt_info(l->data);
      if (t && WK_IS_PARA(t->kind) && t->kind != WK_PB && t->kind != WK_BLOCK) gtk_text_buffer_apply_tag(b, l->data, &s, &e);
    }
  }
  g_slist_free(want);
  g_slist_free(cur);
  if (memchr(text, '\n', len)) g_hash_table_remove_all(d->pending_fmt);
}

static void on_mark_set(GtkTextBuffer *b, GtkTextIter *it, GtkTextMark *m, WDoc *d) {
  if (m != gtk_text_buffer_get_insert(b) || d->loading || d->replaying) return;
  if (!d->undo || !d->undo->depth) d->sp_typing = FALSE;
  GtkTextIter sel;
  gtk_text_buffer_get_iter_at_mark(b, &sel, gtk_text_buffer_get_selection_bound(b));
  WObj *o = wo_of(gtk_text_iter_get_child_anchor(it));
  if (o && o->type == WO_LABEL && gtk_text_iter_equal(it, &sel) && gtk_text_iter_starts_line(it)) {
    GtkTextIter n = *it;
    gtk_text_iter_forward_char(&n);
    gtk_text_buffer_place_cursor(b, &n);
    return;
  }
  if (!d->undo || !d->undo->depth) g_hash_table_remove_all(d->pending_fmt);
  web_sync(d);
}

void we_props_at_cursor(WDoc *d, WProps *rp, const char **pstyle, WProps *pp) {
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter s, e;
  gtk_text_buffer_get_selection_bounds(b, &s, &e);
  GtkTextIter src = s;
  if (gtk_text_iter_equal(&s, &e)) {
    if (d->has_rev) wr_back_dead(&src);
    if (gtk_text_iter_get_line_offset(&src) > 0) gtk_text_iter_backward_char(&src);
    else src = s;
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&src));
    if (o && o->type == WO_LABEL) src = s;
  }
  if (d->has_rev && wr_dead(&src)) wr_fwd_dead(&src);
  GSList *tags = gtk_text_iter_get_tags(&src);
  GHashTableIter hi;
  gpointer k, v;
  if (d->pending_fmt) {
    g_hash_table_iter_init(&hi, d->pending_fmt);
    while (g_hash_table_iter_next(&hi, &k, &v)) {
      for (GSList *l = tags; l;) {
        GSList *nx = l->next;
        WTag *t = wt_info(l->data);
        if (t && t->kind == (WKind)GPOINTER_TO_INT(k)) tags = g_slist_delete_link(tags, l);
        l = nx;
      }
      if (v) tags = g_slist_append(tags, v);
    }
  }
  wt_context(wf_of(gtk_text_iter_get_buffer(&src)));
  wt_fold(d, tags, rp, pstyle);
  WProps sp;
  wp_init(&sp);
  if (pstyle && !*pstyle) *pstyle = ws_default_para(d);
  if (!rp->sz || !rp->font) {
    WStyle *st = ws_get(d, pstyle && *pstyle ? *pstyle : ws_default_para(d));
    if (st) { wt_run_props(d, tags, &sp); if (!rp->sz) { WProps k = sp; wp_merge(&k, rp); *rp = k; } else wp_merge(&sp, rp), *rp = sp; }
  }
  g_slist_free(tags);
  if (pp) we_para_props(d, &s, pp);
}

typedef struct { GtkTextBuffer *t; GArray *off; int at; } Live;

static Live live_new(GtkTextIter *it) {
  GtkTextIter s, e, p;
  Live v = {gtk_text_buffer_new(NULL), g_array_new(FALSE, FALSE, sizeof(int)), -1};
  GString *x = g_string_new(NULL);
  wr_para(it, &s, &e);
  int cur = gtk_text_iter_get_offset(it);
  for (p = s; gtk_text_iter_compare(&p, &e) < 0; ) {
    if (wr_fwd_dead(&p)) continue;
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&p));
    int off = gtk_text_iter_get_offset(&p);
    if (!o || o->type != WO_LABEL) {
      if (v.at < 0 && off >= cur) v.at = v.off->len;
      g_array_append_val(v.off, off);
      g_string_append_unichar(x, gtk_text_iter_get_char(&p));
    }
    if (!gtk_text_iter_forward_char(&p)) break;
  }
  int end = gtk_text_iter_get_offset(&e);
  if (v.at < 0) v.at = v.off->len;
  g_array_append_val(v.off, end);
  gtk_text_buffer_set_text(v.t, x->str, x->len);
  g_string_free(x, TRUE);
  return v;
}

static void live_free(Live *v) { g_object_unref(v->t); g_array_unref(v->off); }

static void live_word(GtkTextIter *it, int dir) {
  Live v = live_new(it);
  GtkTextIter c;
  gtk_text_buffer_get_iter_at_offset(v.t, &c, v.at);
  gboolean ok = dir < 0 ? gtk_text_iter_backward_word_start(&c) : gtk_text_iter_forward_word_end(&c);
  int k = gtk_text_iter_get_offset(&c), n = v.off->len;
  if (!ok) {
    GtkTextIter x;
    for (k = v.at; dir < 0 ? k > 0 : k < n; k += dir) {
      gtk_text_buffer_get_iter_at_offset(v.t, &x, dir < 0 ? k - 1 : k);
      if (gtk_text_iter_get_char(&x) == 0xFFFC || gtk_text_iter_get_char(&x) == '\n') { if (k == v.at) k += dir; break; }
    }
    k = MIN(k, gtk_text_buffer_get_char_count(v.t));
    ok = k != v.at && (dir < 0 ? k < n : k - 1 < n);
  }
  if (ok) {
    if (dir < 0) gtk_text_iter_set_offset(it, g_array_index(v.off, int, k));
    else gtk_text_iter_set_offset(it, g_array_index(v.off, int, k - 1) + 1);
  }
  live_free(&v);
}

static gboolean word_bounds(WDoc *d, GtkTextIter *s, GtkTextIter *e) {
  if (d->has_rev) {
    Live v = live_new(s);
    GtkTextIter c, x;
    gtk_text_buffer_get_iter_at_offset(v.t, &c, v.at);
    gboolean in = gtk_text_iter_inside_word(&c) && !gtk_text_iter_starts_word(&c) && !gtk_text_iter_ends_word(&c);
    if (in) {
      x = c;
      gtk_text_iter_backward_word_start(&c);
      gtk_text_iter_forward_word_end(&x);
      gtk_text_iter_set_offset(s, g_array_index(v.off, int, gtk_text_iter_get_offset(&c)));
      *e = *s;
      gtk_text_iter_set_offset(e, g_array_index(v.off, int, gtk_text_iter_get_offset(&x) - 1) + 1);
    }
    live_free(&v);
    return in;
  }
  GtkTextIter c = *s;
  if (!gtk_text_iter_inside_word(&c) || gtk_text_iter_starts_word(&c)) return FALSE;
  if (gtk_text_iter_ends_word(&c)) return FALSE;
  *s = c;
  *e = c;
  gtk_text_iter_backward_word_start(s);
  gtk_text_iter_forward_word_end(e);
  return TRUE;
}

static gboolean style_has(WDoc *d, GtkTextIter *it, GtkTextTag *tag) {
  WTag *t = wt_info(tag);
  if (!t) return FALSE;
  WProps pp;
  GSList *tags = gtk_text_iter_get_tags(it), *style = NULL;
  for (GSList *l = tags; l; l = l->next) {
    WTag *x = wt_info(l->data);
    if (x && (x->kind == WK_PSTYLE || x->kind == WK_RSTYLE)) style = g_slist_append(style, l->data);
  }
  g_slist_free(tags);
  wt_context(wf_of(gtk_text_iter_get_buffer(it)));
  wt_fold(d, style, &pp, NULL);
  if (!style) { WStyle *s = ws_get(d, ws_default_para(d)); if (s) pp = s->eff; }
  g_slist_free(style);
  switch (t->kind) {
  case WK_BOLD: return (pp.b == 1) == (t->v[0] == 1);
  case WK_ITALIC: return (pp.i == 1) == (t->v[0] == 1);
  case WK_STRIKE: return (pp.strike == 1) == (t->v[0] == 1);
  case WK_UNDERLINE: return (pp.u && strcmp(pp.u, "none") != 0) == (strcmp(t->s, "none") != 0);
  case WK_SIZE: return pp.sz == t->v[0];
  default: return FALSE;
  }
}

void we_run_at(WDoc *d, GtkTextBuffer *b, int a, int z, WKind k, GtkTextTag *tag) {
  GtkTextIter s, e;
  gtk_text_buffer_get_iter_at_offset(b, &s, a);
  gtk_text_buffer_get_iter_at_offset(b, &e, z);
  we_drop_kind(d, b, k, &s, &e);
  if (!tag) return;
  gtk_text_buffer_get_iter_at_offset(b, &s, a);
  while (gtk_text_iter_get_offset(&s) < z) {
    GtkTextIter le = s;
    if (!gtk_text_iter_ends_line(&le)) gtk_text_iter_forward_to_line_end(&le);
    int next = gtk_text_iter_get_offset(&le) + 1;
    gtk_text_buffer_get_iter_at_offset(b, &le, MIN(next, z));
    GtkTextIter ls = s;
    gtk_text_iter_set_line_offset(&ls, 0);
    if (!block_of(&ls) && !style_has(d, &s, tag)) gtk_text_buffer_apply_tag(b, tag, &s, &le);
    if (next >= z) break;
    gtk_text_buffer_get_iter_at_offset(b, &s, next);
  }
}

void we_set_run(WDoc *d, WKind k, GtkTextTag *tag) {
  if (!we_can(d)) return;
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter s, e;
  if (!d->csel.t && !gtk_text_buffer_get_selection_bounds(b, &s, &e)) {
    if (!word_bounds(d, &s, &e)) {
      g_hash_table_insert(d->pending_fmt, GINT_TO_POINTER(k), tag);
      web_sync(d);
      return;
    }
    wu_begin(d);
    we_run_at(d, b, gtk_text_iter_get_offset(&s), gtk_text_iter_get_offset(&e), k, tag);
    wu_end(d);
    return;
  }
  wu_begin(d);
  GArray *r = sel_ranges(d);
  for (guint i = 0; i < r->len; i++) {
    Range *x = &g_array_index(r, Range, i);
    we_run_at(d, x->b, x->s, d->csel.t ? x->e + 1 : x->e, k, tag);
  }
  g_array_unref(r);
  wu_end(d);
}

void we_clear_format(WDoc *d) {
  if (!we_can(d)) return;
  static const WKind ks[] = {WK_BOLD, WK_ITALIC, WK_UNDERLINE, WK_STRIKE, WK_COLOR, WK_HIGHLIGHT, WK_SHADE, WK_SIZE,
                             WK_FONT, WK_VALIGN, WK_SMALLCAPS, WK_RSTYLE};
  GtkTextIter s, e;
  if (!d->csel.t && !gtk_text_buffer_get_selection_bounds(we_buffer(d), &s, &e)) {
    g_hash_table_remove_all(d->pending_fmt);
    for (guint i = 0; i + 2 < G_N_ELEMENTS(ks); i++) g_hash_table_insert(d->pending_fmt, GINT_TO_POINTER(ks[i]), NULL);
    web_sync(d);
    return;
  }
  wu_begin(d);
  GArray *r = sel_ranges(d);
  for (guint n = 0; n < r->len; n++) {
    Range *x = &g_array_index(r, Range, n);
    for (guint i = 0; i < G_N_ELEMENTS(ks); i++) {
      gtk_text_buffer_get_iter_at_offset(x->b, &s, x->s);
      gtk_text_buffer_get_iter_at_offset(x->b, &e, x->e);
      we_drop_kind(d, x->b, ks[i], &s, &e);
    }
  }
  g_array_unref(r);
  wu_end(d);
}

typedef void (*ParaFn)(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, GtkTextIter *le, gpointer data);

static void each_para(WDoc *d, ParaFn fn, gpointer data) {
  if (!we_can(d)) return;
  wu_begin(d);
  GArray *r = sel_ranges(d);
  for (guint i = 0; i < r->len; i++) {
    Range *x = &g_array_index(r, Range, i);
    GtkTextIter s, e;
    gtk_text_buffer_get_iter_at_offset(x->b, &s, x->s);
    gtk_text_buffer_get_iter_at_offset(x->b, &e, x->e);
    if (d->has_rev && x->e > x->s) { wr_back_dead(&e); if (gtk_text_iter_compare(&e, &s) < 0) e = s; }
    int first = gtk_text_iter_get_line(&s), last = gtk_text_iter_get_line(&e);
    if (gtk_text_iter_starts_line(&e) && last > first) last--;
    while (first > 0) {
      gtk_text_buffer_get_iter_at_line(x->b, &s, first);
      gtk_text_iter_backward_char(&s);
      if (gtk_text_iter_get_char(&s) != 0x2029) break;
      first--;
    }
    gboolean on = FALSE;
    for (int line = first; line <= last; line++) {
      GtkTextIter ls, le;
      gtk_text_buffer_get_iter_at_line(x->b, &ls, line);
      line_bounds(&ls, &le);
      gboolean dead = FALSE;
      if (on && block_of(&ls)) { if (line == last) last++; continue; }
      if (last + 1 < wf_lines(wf_of(x->b))) {
        GtkTextIter q = le, ps, pe;
        gtk_text_iter_backward_char(&q);
        if (d->has_rev && gtk_text_iter_get_char(&q) == '\n' && wr_dead(&q)) { wr_para(&q, &ps, &pe); dead = !gtk_text_iter_equal(&pe, &q); }
        if (line == last && (dead || gtk_text_iter_get_char(&q) == 0x2029)) last++;
      }
      on = dead;
      if (block_of(&ls) || dead) continue;
      fn(d, x->b, &ls, &le, data);
    }
  }
  g_array_unref(r);
  wu_end(d);
  web_sync(d);
}

static void p_style(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, GtkTextIter *le, gpointer data) {
  we_drop_kind(d, b, WK_PSTYLE, ls, le);
  gtk_text_buffer_apply_tag(b, wt_str(d, WK_PSTYLE, data), ls, le);
}

void we_set_style(WDoc *d, const char *id) { each_para(d, p_style, (gpointer)id); }

static void p_align(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, GtkTextIter *le, gpointer data) {
  int jc = GPOINTER_TO_INT(data);
  we_drop_kind(d, b, WK_JC, ls, le);
  WProps pp;
  we_para_props(d, ls, &pp);
  int cur = pp.jc < 0 ? 0 : pp.jc;
  if (cur != jc) gtk_text_buffer_apply_tag(b, wt_int(d, WK_JC, jc), ls, le);
}

void we_align_at(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, GtkTextIter *le, int jc) { p_align(d, b, ls, le, GINT_TO_POINTER(jc)); }

void we_set_align(WDoc *d, int jc) { each_para(d, p_align, GINT_TO_POINTER(jc)); }

typedef struct { int num_id; gboolean off; } ListOp;

static void p_list(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, GtkTextIter *le, gpointer data) {
  ListOp *op = data;
  WProps pp;
  we_para_props(d, ls, &pp);
  int lvl = pp.ilvl == WUNSET ? 0 : pp.ilvl;
  we_drop_kind(d, b, WK_NUM, ls, le);
  we_drop_kind(d, b, WK_IND, ls, le);
  if (op->off) {
    WStyle *st = NULL;
    GtkTextTag *ps = tag_of_kind(ls, WK_PSTYLE);
    if (ps) st = ws_get(d, wt_info(ps)->s);
    if (st && st->eff.num_id != WUNSET && st->eff.num_id > 0)
      gtk_text_buffer_apply_tag(b, wt_num(d, 0, 0), ls, le);
  } else gtk_text_buffer_apply_tag(b, wt_num(d, op->num_id, wn_get(d, pp.num_id) ? lvl : 0), ls, le);
}

static gboolean is_bullet(WDoc *d, int num_id, int lvl) {
  WNum *n = wn_get(d, num_id);
  return n && n->abs->lvl[CLAMP(lvl == WUNSET ? 0 : lvl, 0, 8)].fmt == NF_BULLET;
}

void we_toggle_list(WDoc *d, gboolean bullets) {
  if (!we_can(d)) return;
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter s, e;
  gtk_text_buffer_get_selection_bounds(b, &s, &e);
  gtk_text_iter_set_line_offset(&s, 0);
  gboolean all = TRUE;
  GtkTextIter it = s;
  if (d->has_rev) {
    GtkTextIter ps, pe;
    if (!gtk_text_iter_equal(&s, &e)) wr_back_dead(&e);
    wr_para(&s, &ps, &pe);
    s = it = ps;
  }
  do {
    WProps pp;
    we_para_props(d, &it, &pp);
    if (!wn_get(d, pp.num_id) || is_bullet(d, pp.num_id, pp.ilvl) != bullets) { all = FALSE; break; }
  } while (gtk_text_iter_forward_line(&it) && gtk_text_iter_compare(&it, &e) < 0);
  ListOp op = {0, all};
  if (!all) {
    GtkTextIter prev = s;
    if (gtk_text_iter_backward_line(&prev)) {
      WProps pp;
      we_para_props(d, &prev, &pp);
      if (wn_get(d, pp.num_id) && is_bullet(d, pp.num_id, pp.ilvl) == bullets) op.num_id = pp.num_id;
    }
    if (!op.num_id) op.num_id = wn_new_list(d, bullets);
  }
  each_para(d, p_list, &op);
}

static void p_indent(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, GtkTextIter *le, gpointer data) {
  int dir = GPOINTER_TO_INT(data);
  WProps pp;
  we_para_props(d, ls, &pp);
  if (wn_get(d, pp.num_id)) {
    int lvl = CLAMP((pp.ilvl == WUNSET ? 0 : pp.ilvl) + dir, 0, 8);
    we_drop_kind(d, b, WK_NUM, ls, le);
    gtk_text_buffer_apply_tag(b, wt_num(d, pp.num_id, lvl), ls, le);
    return;
  }
  GtkTextIter bs = body_start(ls);
  GtkTextTag *old = tag_of_kind(&bs, WK_IND);
  WTag *ot = wt_info(old);
  int l = pp.ind_l == WUNSET ? 0 : pp.ind_l;
  int nl = MAX(0, (l / 720 + (dir > 0 ? 1 : (l % 720 ? 0 : -1))) * 720);
  we_drop_kind(d, b, WK_IND, ls, le);
  gtk_text_buffer_apply_tag(b, wt_ind(d, nl, ot ? ot->v[1] : WUNSET, ot ? ot->v[2] : WUNSET), ls, le);
}

void we_indent(WDoc *d, int dir) { each_para(d, p_indent, GINT_TO_POINTER(dir)); }

void we_spacing_at(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, GtkTextIter *le, int sb, int sa, int line) {
  GtkTextIter bs = body_start(ls);
  WTag *ot = wt_info(tag_of_kind(&bs, WK_SPACING));
  int v[4] = {WUNSET, WUNSET, WUNSET, WUNSET};
  if (ot) memcpy(v, ot->v, sizeof v);
  char *raw = ot && ot->s ? g_strdup(ot->s) : NULL, n[16];
  if (sb != WUNSET) {
    v[0] = MAX(0, sb);
    if (raw) { char *x = wx_set_attr(raw, "w:spacing", "w:beforeLines", NULL), *y = wx_set_attr(x, "w:spacing", "w:beforeAutospacing", NULL); g_snprintf(n, sizeof n, "%d", v[0]); g_free(raw); g_free(x); raw = wx_set_attr(y, "w:spacing", "w:before", n); g_free(y); }
  }
  if (sa != WUNSET) {
    v[1] = MAX(0, sa);
    if (raw) { char *x = wx_set_attr(raw, "w:spacing", "w:afterLines", NULL), *y = wx_set_attr(x, "w:spacing", "w:afterAutospacing", NULL); g_snprintf(n, sizeof n, "%d", v[1]); g_free(raw); g_free(x); raw = wx_set_attr(y, "w:spacing", "w:after", n); g_free(y); }
  }
  if (line != WUNSET) {
    v[2] = CLAMP(line, 24, 2400);
    v[3] = 0;
    if (raw) { char *x = wx_set_attr(raw, "w:spacing", "w:lineRule", "auto"); g_snprintf(n, sizeof n, "%d", v[2]); g_free(raw); raw = wx_set_attr(x, "w:spacing", "w:line", n); g_free(x); }
  }
  GtkTextTag *t = wt_raw4(d, WK_SPACING, v, raw);
  g_free(raw);
  if (ot && tag_of_kind(&bs, WK_SPACING) == t) return;
  we_drop_kind(d, b, WK_SPACING, ls, le);
  gtk_text_buffer_apply_tag(b, t, ls, le);
}

static void p_spacing(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, GtkTextIter *le, gpointer data) {
  const int *v = data;
  we_spacing_at(d, b, ls, le, v[0], v[1], v[2]);
}

void we_spacing(WDoc *d, int sb, int sa, int line) {
  int v[3] = {sb, sa, line};
  each_para(d, p_spacing, v);
}

void we_first_line_at(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, GtkTextIter *le, int tw) {
  WProps pp;
  we_para_props(d, ls, &pp);
  if (wn_get(d, pp.num_id)) return;
  GtkTextIter bs = body_start(ls);
  WTag *ot = wt_info(tag_of_kind(&bs, WK_IND));
  char *raw = NULL, n[16];
  g_snprintf(n, sizeof n, "%d", MAX(0, tw));
  if (ot && ot->s) {
    char *x = wx_set_attr(ot->s, "w:ind", "w:hanging", NULL), *y = wx_set_attr(x, "w:ind", "w:hangingChars", NULL), *z = wx_set_attr(y, "w:ind", "w:firstLineChars", NULL);
    raw = wx_set_attr(z, "w:ind", "w:firstLine", n);
    g_free(x); g_free(y); g_free(z);
  }
  GtkTextTag *t = wt_raw4(d, WK_IND, (int[4]){ot ? ot->v[0] : WUNSET, ot ? ot->v[1] : WUNSET, MAX(0, tw), 0}, raw);
  g_free(raw);
  if (ot && tag_of_kind(&bs, WK_IND) == t) return;
  we_drop_kind(d, b, WK_IND, ls, le);
  gtk_text_buffer_apply_tag(b, t, ls, le);
}

static void p_first(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, GtkTextIter *le, gpointer data) { we_first_line_at(d, b, ls, le, GPOINTER_TO_INT(data)); }

void we_first_line(WDoc *d, int tw) { each_para(d, p_first, GINT_TO_POINTER(tw)); }

static gunichar case_of(gunichar c, gunichar prev, int mode) {
  gboolean start = !(g_unichar_isalnum(prev) || g_unichar_ismark(prev) || prev == '\'' || prev == 0x2019);
  if (mode == WCASE_UPPER || (mode == WCASE_TITLE && start)) return g_unichar_toupper(c);
  return g_unichar_tolower(c);
}

int we_case_at(WDoc *d, GtkTextBuffer *b, int a, int z, int mode) {
  GtkTextIter it;
  int n = 0;
  GArray *pc = g_array_new(FALSE, FALSE, sizeof(int));
  gunichar prev = 0;
  if (a > 0) { gtk_text_buffer_get_iter_at_offset(b, &it, a - 1); prev = gtk_text_iter_get_char(&it); }
  int run = -1;
  gtk_text_buffer_get_iter_at_offset(b, &it, a);
  for (int i = a; i < z; i++, gtk_text_iter_forward_char(&it)) {
    gunichar c = gtk_text_iter_get_char(&it), to = c;
    gboolean dead = d->has_rev && wr_dead(&it);
    if (!dead && g_unichar_isalpha(c)) to = case_of(c, prev, mode);
    if (!dead) prev = c;
    gboolean cut = run >= 0 && (to == c || (i > run && gtk_text_iter_toggles_tag(&it, NULL)));
    if (cut) { g_array_append_val(pc, run); g_array_append_val(pc, i); run = -1; }
    if (to != c && run < 0) run = i;
  }
  if (run >= 0) { g_array_append_val(pc, run); g_array_append_val(pc, z); }
  for (guint k = pc->len; k >= 2; k -= 2) {
    int s = g_array_index(pc, int, k - 2), e = g_array_index(pc, int, k - 1);
    GtkTextIter x, y;
    gtk_text_buffer_get_iter_at_offset(b, &x, s);
    gtk_text_buffer_get_iter_at_offset(b, &y, e);
    char *old = gtk_text_buffer_get_slice(b, &x, &y, TRUE);
    gunichar pv = 0;
    if (s > 0) { GtkTextIter q = x; gtk_text_iter_backward_char(&q); pv = gtk_text_iter_get_char(&q); }
    GString *t = g_string_new(NULL);
    for (const char *p = old; *p; p = g_utf8_next_char(p)) { gunichar c = g_utf8_get_char(p); g_string_append_unichar(t, g_unichar_isalpha(c) ? case_of(c, pv, mode) : c); pv = c; }
    wr_put_text(d, wf_of(b), e, t->str, e - s, s, -1);
    gtk_text_buffer_get_iter_at_offset(b, &x, s);
    gtk_text_buffer_get_iter_at_offset(b, &y, e);
    wr_erase(d, b, &x, &y);
    n += e - s;
    g_string_free(t, TRUE);
    g_free(old);
  }
  g_array_unref(pc);
  return n;
}

void we_change_case(WDoc *d, int mode) {
  if (!we_can(d)) return;
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter s, e;
  gboolean sel = gtk_text_buffer_get_selection_bounds(b, &s, &e);
  if (!sel && !d->csel.t && !word_bounds(d, &s, &e)) return;
  int a = gtk_text_iter_get_offset(&s), z = gtk_text_iter_get_offset(&e);
  wu_begin(d);
  if (d->csel.t) {
    GArray *r = sel_ranges(d);
    for (guint i = 0; i < r->len; i++) { Range *x = &g_array_index(r, Range, i); we_case_at(d, x->b, x->s, x->e, mode); }
    g_array_unref(r);
  } else {
    int before = gtk_text_buffer_get_char_count(b);
    we_case_at(d, b, a, z, mode);
    z += gtk_text_buffer_get_char_count(b) - before;
    if (sel) {
      gtk_text_buffer_get_iter_at_offset(b, &s, a);
      gtk_text_buffer_get_iter_at_offset(b, &e, z);
      gtk_text_buffer_select_range(b, &e, &s);
    }
  }
  wu_end(d);
  web_sync(d);
}

static void place(WDoc *d, GtkTextBuffer *b, int off) {
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(b, &it, CLAMP(off, 0, gtk_text_buffer_get_char_count(b) - 1));
  gtk_text_buffer_place_cursor(b, &it);
}

static gboolean delete_sel(WDoc *d) {
  if (d->osel) { WObj *o = d->osel; d->osel = NULL; we_delete_obj(d, o); return TRUE; }
  GtkTextIter s, e;
  if (!d->csel.t && !gtk_text_buffer_get_selection_bounds(we_buffer(d), &s, &e)) return FALSE;
  wu_begin(d);
  GArray *r = sel_ranges(d);
  for (guint i = 0; i < r->len; i++) {
    Range *x = &g_array_index(r, Range, i);
    if (x->e <= x->s) continue;
    gtk_text_buffer_get_iter_at_offset(x->b, &s, x->s);
    gtk_text_buffer_get_iter_at_offset(x->b, &e, MIN(x->e, gtk_text_buffer_get_char_count(x->b) - 1));
    wr_erase(d, x->b, &s, &e);
    gtk_text_buffer_place_cursor(x->b, &e);
  }
  g_array_unref(r);
  d->csel.t = NULL;
  wu_end(d);
  return TRUE;
}

static void leave_block(WDoc *d) {
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(b, &it, cursor_off(b));
  gtk_text_iter_set_line_offset(&it, 0);
  while (block_of(&it) && gtk_text_iter_get_line(&it) + 1 < wf_lines(wf_of(b))) {
    gtk_text_iter_forward_line(&it);
    gtk_text_buffer_place_cursor(b, &it);
  }
}

void we_type(WDoc *d, const char *text) {
  if (!we_can(d) || !*text) return;
  wu_begin(d);
  if (d->osel) d->osel = NULL;
  else delete_sel(d);
  leave_block(d);
  GtkTextBuffer *b = we_buffer(d);
  gtk_text_buffer_insert_at_cursor(b, text, -1);
  wu_end(d);
  d->line_end = FALSE;
  wv_show_caret(d);
}

static void insert_block(WDoc *d, WObj *o) {
  wu_begin(d);
  if (d->osel) d->osel = NULL;
  else delete_sel(d);
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter it, bs;
  gtk_text_buffer_get_iter_at_offset(b, &it, cursor_off(b));
  if (!gtk_text_iter_starts_line(&it)) { leave_block(d); gtk_text_buffer_get_iter_at_offset(b, &it, cursor_off(b)); }
  bs = it;
  gtk_text_iter_set_line_offset(&bs, 0);
  bs = body_start(&bs);
  gboolean split = gtk_text_iter_compare(&it, &bs) > 0;
  if (split && d->has_rev) {
    GtkTextIter ps, pe;
    wr_para(&it, &ps, &pe);
    if (!wr_live_in(b, gtk_text_iter_get_offset(&ps), gtk_text_iter_get_offset(&it), 0, 0)) { split = FALSE; it = ps; }
  }
  if (split) gtk_text_buffer_insert(b, &it, "\n", 1);
  else gtk_text_iter_set_line_offset(&it, 0);
  int off = gtk_text_iter_get_offset(&it);
  d->internal = TRUE;
  gtk_text_buffer_insert(b, &it, "\n", 1);
  d->internal = FALSE;
  gtk_text_buffer_get_iter_at_offset(b, &it, off);
  wo_insert(d, b, &it, o);
  place(d, b, off + 2);
  wu_end(d);
}

void we_insert_table(WDoc *d, int rows, int cols) {
  if (!we_can(d)) return;
  WObj *o = wo_new(WO_TABLE);
  int w = d->act->cell ? (int)(d->act->cell->cw * 15) : (int)wu_page_text_w(d);
  o->table = wtab_new_simple(d, rows, cols, w);
  o->table->ind = d->compat < 15 && !d->act->cell ? 108 : 0;
  wu_begin(d);
  insert_block(d, o);
  WCell *c = wtab_at(o->table, 0, 0);
  if (c) wv_set_flow(d, c->flow);
  wu_end(d);
  wo_unref(o);
  wv_show_caret(d);
}

void we_page_break(WDoc *d) {
  if (!we_can(d) || d->act != d->body) return;
  WObj *o = wo_new(WO_PB);
  insert_block(d, o);
  wo_unref(o);
  wv_show_caret(d);
}

static void insert_inline(WDoc *d, WObj *o) {
  wu_begin(d);
  if (d->osel) d->osel = NULL;
  else delete_sel(d);
  leave_block(d);
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter s, e, src;
  int off = cursor_off(b);
  gtk_text_buffer_get_iter_at_offset(b, &s, off);
  src = s;
  if (gtk_text_iter_get_line_offset(&s) > 0) gtk_text_iter_backward_char(&src);
  GSList *tags = gtk_text_iter_get_tags(&src);
  wo_insert(d, b, &s, o);
  gtk_text_buffer_get_iter_at_offset(b, &s, off);
  gtk_text_buffer_get_iter_at_offset(b, &e, off + 1);
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (WK_IS_RUN(t->kind) || (WK_IS_PARA(t->kind) && t->kind != WK_SECT && t->kind != WK_PB && t->kind != WK_BLOCK)) gtk_text_buffer_apply_tag(b, l->data, &s, &e);
  }
  g_slist_free(tags);
  place(d, b, off + 1);
  wu_end(d);
}

static void insert_image_bytes(WDoc *d, GBytes *img, const char *ext, int w, int h) {
  if (!we_can(d)) return;
  WObj *o = wo_new(WO_IMAGE);
  o->img = img;
  o->img_ext = g_strdup(ext);
  o->in_run = TRUE;
  double max_w = (d->act->cell ? d->act->cell->cw * 15 : wu_page_text_w(d)) / 1440.0 * 914400.0;
  double cx = w * 9525.0, cy = h * 9525.0;
  if (cx > max_w) { cy *= max_w / cx; cx = max_w; }
  o->g.cx = (int)cx;
  o->g.cy = (int)cy;
  insert_inline(d, o);
  wo_unref(o);
  wv_show_caret(d);
}

void we_insert_image(WDoc *d) {
  if (!we_can(d)) return;
  GtkWidget *top = gtk_widget_get_toplevel(d->view);
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Вставить изображение"), GTK_WINDOW(top),
                                                        GTK_FILE_CHOOSER_ACTION_OPEN, _("Открыть"), _("Отмена"));
  GtkFileFilter *f = gtk_file_filter_new();
  gtk_file_filter_set_name(f, _("Изображения"));
  gtk_file_filter_add_pattern(f, "*.png"); gtk_file_filter_add_pattern(f, "*.PNG");
  gtk_file_filter_add_pattern(f, "*.jpg"); gtk_file_filter_add_pattern(f, "*.jpeg");
  gtk_file_filter_add_pattern(f, "*.JPG"); gtk_file_filter_add_pattern(f, "*.gif");
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(n), f);
  char *path = NULL;
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
  g_object_unref(n);
  if (!path) return;
  we_insert_image_file(d, path);
  g_free(path);
}

void we_insert_image_file(WDoc *d, const char *path) {
  char *data = NULL;
  gsize len = 0;
  int w = 0, h = 0;
  GdkPixbufFormat *fmt = gdk_pixbuf_get_file_info(path, &w, &h);
  if (!fmt || w < 1 || h < 1 || !g_file_get_contents(path, &data, &len, NULL)) {
    od_toast(d->view, _("Не удалось открыть изображение"));
    return;
  }
  char *name = gdk_pixbuf_format_get_name(fmt);
  const char *ext = !strcmp(name, "jpeg") ? "jpeg" : !strcmp(name, "gif") ? "gif" : "png";
  GBytes *img = NULL;
  if (!strcmp(ext, "png") && strcmp(name, "png")) {
    GdkPixbuf *pb = gdk_pixbuf_new_from_file(path, NULL);
    char *buf;
    gsize n;
    if (pb && gdk_pixbuf_save_to_buffer(pb, &buf, &n, "png", NULL, NULL)) img = g_bytes_new_take(buf, n);
    if (pb) g_object_unref(pb);
    g_free(data);
  } else img = g_bytes_new_take(data, len);
  g_free(name);
  if (img) insert_image_bytes(d, img, ext, w, h);
  else od_toast(d->view, _("Не удалось открыть изображение"));
}

void we_delete_obj(WDoc *d, WObj *o) {
  GtkTextBuffer *b;
  GtkTextIter s, e;
  if (!d->editing || !wo_where(o, &b, &s) || wf_of(b)->readonly) return;
  wo_ref(o);
  wu_begin(d);
  wu_attach(d, b);
  wv_set_flow(d, wf_of(b));
  wo_where(o, &b, &s);
  int off = gtk_text_iter_get_offset(&s);
  e = s;
  gtk_text_iter_forward_char(&e);
  if (o->table && gtk_text_iter_get_char(&e) == '\n') gtk_text_iter_forward_char(&e);
  wr_erase(d, b, &s, &e);
  place(d, b, o->table ? gtk_text_iter_get_offset(&e) : off);
  wu_end(d);
  wo_unref(o);
  wv_show_caret(d);
}

void we_move_obj(WDoc *d, WObj *o, WFlow *to, int off) {
  GtkTextBuffer *b;
  GtkTextIter s, e;
  if (!we_can(d) || !wo_where(o, &b, &s) || to->readonly) return;
  int from = gtk_text_iter_get_offset(&s);
  if (to->b == b && (off == from || off == from + 1)) return;
  GtkTextIter up;
  for (WFlow *f = to; f; f = wf_parent(f, &up)) if (f->shape_obj == o) return;
  gtk_text_buffer_get_iter_at_offset(to->b, &e, off);
  gtk_text_iter_set_line_offset(&e, 0);
  if (block_of(&e)) return;
  wu_begin(d);
  wu_attach(d, b);
  wu_attach(d, to->b);
  wo_where(o, &b, &s);
  e = s;
  gtk_text_iter_forward_char(&e);
  Snap *sn = snap_take(d, b, &s, &e);
  for (guint i = sn->runs->len; i-- > 0;) if (WK_IS_PARA(wt_info(g_array_index(sn->runs, TRun, i).t)->kind)) g_array_remove_index(sn->runs, i);
  wr_erase(d, b, &s, &e);
  gboolean kept = gtk_text_iter_get_offset(&e) > gtk_text_iter_get_offset(&s);
  if (to->b == b && off > from && !kept) off--;
  gtk_text_buffer_get_iter_at_offset(to->b, &s, off);
  gtk_text_iter_set_line_offset(&s, 0);
  s = body_start(&s);
  off = MAX(off, gtk_text_iter_get_offset(&s));
  d->internal = TRUE;
  snap_insert(d, to->b, off, sn, kept, d);
  d->internal = FALSE;
  if (kept) { gtk_text_buffer_get_iter_at_offset(to->b, &s, off); o = wo_of(gtk_text_iter_get_child_anchor(&s)); }
  gtk_text_buffer_get_iter_at_offset(to->b, &s, off + 1);
  GSList *tags = gtk_text_iter_get_tags(&s);
  e = s;
  gtk_text_iter_backward_char(&s);
  d->internal = TRUE;
  for (GSList *l = tags; l; l = l->next) if (WK_IS_PARA(wt_info(l->data)->kind)) gtk_text_buffer_apply_tag(to->b, l->data, &s, &e);
  d->internal = FALSE;
  g_slist_free(tags);
  snap_free(sn);
  wv_set_flow(d, to);
  place(d, to->b, off);
  d->osel = o;
  wu_end(d);
}

void we_insert_note(WDoc *d, gboolean end) {
  GtkTextIter it;
  if (!we_can(d)) return;
  WFlow *root = d->act;
  for (WFlow *up; (up = wf_parent(root, &it)); ) root = up;
  if (root != d->body || d->act->shape_obj) { od_toast(d->view, _("Сноску можно поставить только в основном тексте")); return; }
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter s, e;
  if (gtk_text_buffer_get_selection_bounds(b, &s, &e)) gtk_text_buffer_place_cursor(b, &e);
  d->csel.t = NULL;
  d->osel = NULL;
  wu_begin(d);
  gboolean was = d->loading;
  d->loading = TRUE;
  WNote *n = wn_new(d, end);
  WStyle *ts = ws_by_name(d, end ? "endnote text" : "footnote text"), *rs = ws_by_name(d, end ? "endnote reference" : "footnote reference");
  GtkTextTag *ref = rs ? wt_str(d, WK_RSTYLE, rs->id) : wt_int(d, WK_VALIGN, 1);
  WBuild wb;
  wb_init(&wb, d, n->flow->b);
  WObj *m = wo_new(WO_RAW);
  m->xml = g_strdup(end ? "<w:endnoteRef/>" : "<w:footnoteRef/>");
  m->note_mark = m->in_run = TRUE;
  m->text = g_strdup("");
  GtkTextTag *pt = wt_str(d, WK_PSTYLE, ts ? ts->id : ws_default_para(d));
  GtkTextTag *sz = wt_int(d, WK_SIZE, 20);
  GtkTextTag *rt[] = {ref, sz};
  wb_obj(&wb, m, rt, ts ? 1 : 2);
  wo_unref(m);
  wb_text(&wb, " ", 1, &sz, ts ? 0 : 1);
  wb_para(&wb, &pt, 1, &sz, ts ? 0 : 1);
  wb_done(&wb);
  d->loading = was;
  d->note_part[end]->dirty = TRUE;
  WObj *o = wo_new(WO_NOTE);
  o->note = n;
  o->in_run = TRUE;
  insert_inline(d, o);
  GtkTextIter a, z;
  int off = cursor_off(b);
  gtk_text_buffer_get_iter_at_offset(b, &z, off);
  a = z;
  gtk_text_iter_backward_char(&a);
  we_drop_kind(d, b, WK_RSTYLE, &a, &z);
  gtk_text_buffer_apply_tag(b, ref, &a, &z);
  wo_unref(o);
  wn_renumber(d);
  wv_set_flow(d, n->flow);
  place(d, n->flow->b, 2);
  wu_end(d);
  wv_show_caret(d);
}

void we_insert_link(WDoc *d) {
  if (!we_can(d)) return;
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter s, e;
  gtk_text_buffer_get_selection_bounds(b, &s, &e);
  GtkTextTag *cur = tag_of_kind(&s, WK_LINK);
  char *url = od_prompt(d->view, _("Ссылка"), cur ? wt_info(cur)->s : "https://");
  if (!url) return;
  we_apply_link(d, url);
  g_free(url);
}

static int drop_ghosts(GtkTextBuffer *b, int a, int z) {
  for (int p = z - 1; p >= a; p--) {
    GtkTextIter s, e;
    gtk_text_buffer_get_iter_at_offset(b, &s, p);
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&s));
    if (!o || !(wr_ghost(o) || o->mark || o->block)) continue;
    e = s;
    gtk_text_iter_forward_char(&e);
    gtk_text_buffer_delete(b, &s, &e);
    z--;
  }
  return z;
}

static void retype(WDoc *d, GtkTextBuffer *b, GtkTextIter *s, GtkTextIter *e) {
  if (!wr_on(d)) return;
  GtkTextMark *a = gtk_text_buffer_create_mark(b, NULL, s, TRUE), *z = gtk_text_buffer_create_mark(b, NULL, e, FALSE);
  for (int at = gtk_text_iter_get_offset(e), from = gtk_text_iter_get_offset(s); at > from; ) {
    GtkTextIter x, y;
    gtk_text_buffer_get_iter_at_offset(b, &y, at);
    x = y;
    gtk_text_iter_backward_char(&x);
    if (gtk_text_iter_get_char(&x) == '\n' || gtk_text_iter_get_char(&x) == 0x2029 || block_of(&x)) { at--; continue; }
    x = y;
    if (gtk_text_iter_backward_to_tag_toggle(&x, NULL)) {} else gtk_text_buffer_get_start_iter(b, &x);
    gunichar c = 0;
    GtkTextIter p = y;
    while (gtk_text_iter_compare(&p, &x) > 0 && gtk_text_iter_backward_char(&p) && (c = gtk_text_iter_get_char(&p)) != '\n' && c != 0x2029) {}
    if (c == '\n' || c == 0x2029) { gtk_text_iter_forward_char(&p); x = p; }
    int so = MAX(from, gtk_text_iter_get_offset(&x));
    gtk_text_buffer_get_iter_at_offset(b, &x, so);
    GtkTextTag *ins = tag_of_kind(&x, WK_INS);
    if (!wr_dead(&x) && !(ins && wr_mine(d, wt_info(ins)))) {
      Snap *sn = snap_take(d, b, &x, &y);
      wr_erase(d, b, &x, &y);
      int to = gtk_text_iter_get_offset(&y);
      d->internal = TRUE;
      snap_insert(d, b, to, sn, TRUE, d);
      d->internal = FALSE;
      wr_inserted(d, b, to, drop_ghosts(b, to, to + sn->len) - to);
      snap_free(sn);
    }
    at = so;
  }
  gtk_text_buffer_get_iter_at_mark(b, s, a);
  gtk_text_buffer_get_iter_at_mark(b, e, z);
  gtk_text_buffer_delete_mark(b, a);
  gtk_text_buffer_delete_mark(b, z);
}

static gboolean is_pb_char(gunichar c, gpointer data) { return c == 0xFFFC; }

int we_link_at(WDoc *d, GtkTextBuffer *b, int a, int z, const char *url, gboolean plain) {
  GtkTextIter s, e;
  gtk_text_buffer_get_iter_at_offset(b, &s, a);
  gtk_text_buffer_get_iter_at_offset(b, &e, z);
  retype(d, b, &s, &e);
  WStyle *hs = *url ? ws_ensure_builtin(d, "Hyperlink") : NULL;
  z = gtk_text_iter_get_offset(&e);
  for (int p = gtk_text_iter_get_offset(&s); p < z; ) {
    int q = z;
    gtk_text_buffer_get_iter_at_offset(b, &s, p);
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&s));
    if (o && o->type == WO_PB) { p++; continue; }
    if (wr_on(d)) {
      gboolean del = wr_dead(&s);
      e = s;
      if (!gtk_text_iter_forward_to_tag_toggle(&e, NULL)) gtk_text_buffer_get_end_iter(b, &e);
      q = MIN(z, gtk_text_iter_get_offset(&e));
      GtkTextTag *ins = tag_of_kind(&s, WK_INS);
      if (del || !ins || !wr_mine(d, wt_info(ins))) { p = q; continue; }
    } else {
      e = s;
      gtk_text_iter_forward_char(&e);
      GtkTextIter lim;
      gtk_text_buffer_get_iter_at_offset(b, &lim, z);
      while (gtk_text_iter_compare(&e, &lim) < 0 && gtk_text_iter_forward_find_char(&e, is_pb_char, NULL, &lim)) { WObj *x = wo_of(gtk_text_iter_get_child_anchor(&e)); if (x && x->type == WO_PB) { q = gtk_text_iter_get_offset(&e); break; } }
    }
    gtk_text_buffer_get_iter_at_offset(b, &e, q);
    we_drop_kind(d, b, WK_LINK, &s, &e);
    we_drop_kind(d, b, WK_RSTYLE, &s, &e);
    if (plain) we_drop_kind(d, b, WK_COLOR, &s, &e);
    if (*url) gtk_text_buffer_apply_tag(b, wt_str(d, WK_LINK, url), &s, &e);
    if (hs) gtk_text_buffer_apply_tag(b, wt_str(d, WK_RSTYLE, hs->id), &s, &e);
    p = q;
  }
  return z;
}

void we_apply_link(WDoc *d, const char *url_in) {
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter s, e;
  gboolean sel = gtk_text_buffer_get_selection_bounds(b, &s, &e);
  GtkTextTag *cur = tag_of_kind(&s, WK_LINK);
  if (!sel && cur) {
    if (!gtk_text_iter_starts_tag(&s, cur)) gtk_text_iter_backward_to_tag_toggle(&s, cur);
    e = s;
    if (!gtk_text_iter_forward_to_tag_toggle(&e, cur)) gtk_text_iter_forward_to_end(&e);
    sel = TRUE;
  }
  char *url = g_strstrip(g_strdup(url_in));
  wu_begin(d);
  if (!sel && *url && strcmp(url, "https://")) {
    int off = gtk_text_iter_get_offset(&s);
    gtk_text_buffer_insert(b, &s, url, -1);
    gtk_text_buffer_get_iter_at_offset(b, &s, off);
    gtk_text_buffer_get_iter_at_offset(b, &e, off + g_utf8_strlen(url, -1));
    sel = TRUE;
  }
  if (sel) {
    int z = we_link_at(d, b, gtk_text_iter_get_offset(&s), gtk_text_iter_get_offset(&e), strcmp(url, "https://") ? url : "", FALSE);
    gtk_text_buffer_get_iter_at_offset(b, &e, z);
    gtk_text_buffer_place_cursor(b, &e);
  }
  wu_end(d);
  g_free(url);
}

static Snap *clip_snap;
static WDoc *clip_doc;
static char *clip_text;

static void clip_forget(WDoc *d) {
  if (clip_doc != d) return;
  snap_free(clip_snap);
  clip_snap = NULL;
  clip_doc = NULL;
}

static void plain_text(GString *out, GtkTextBuffer *b, GtkTextIter *s, GtkTextIter *e);

static gboolean dead_row(WTable *t, int r) { WRow *w = t->rows->pdata[r]; return w->trpr && strstr(w->trpr, "<w:del "); }

static GPtrArray *looks_at(Snap *sn, int off) {
  GPtrArray *r = g_ptr_array_new();
  for (guint i = 0; i < sn->runs->len; i++) {
    TRun *x = &g_array_index(sn->runs, TRun, i);
    WTag *t = wt_info(x->t);
    if (x->s <= off && x->e > off && t && WK_IS_PARA(t->kind) && t->kind != WK_BLOCK && t->kind != WK_PB && t->kind != WK_SECT) g_ptr_array_add(r, x->t);
  }
  return r;
}

static Snap *snap_live(Snap *sn) {
  char *dead = g_malloc0(sn->len + 1);
  gunichar *c = g_utf8_to_ucs4_fast(sn->text, -1, NULL);
  guint oi = 0;
  for (guint i = 0; i < sn->runs->len; i++) {
    TRun *r = &g_array_index(sn->runs, TRun, i);
    WTag *t = wt_info(r->t);
    if (t && t->kind == WK_DEL) memset(dead + r->s, 1, r->e - r->s);
  }
  Snap *n = g_new0(Snap, 1);
  GString *x = g_string_new(NULL);
  int *map = g_new(int, sn->len + 1);
  gunichar last = 0;
  n->objs = g_ptr_array_new_with_free_func((GDestroyNotify)wo_unref);
  for (int i = 0; i < sn->len; i++) {
    WObj *o = c[i] == 0xFFFC && oi < sn->objs->len ? sn->objs->pdata[oi++] : NULL;
    if (o && o->table && !o->table->readonly) {
      gboolean all = TRUE;
      for (guint r = 0; r < o->table->rows->len; r++) all = all && dead_row(o->table, r);
      if (all) { dead[i] = 1; if (i + 1 < sn->len && c[i + 1] == '\n') dead[i + 1] = 1; }
    }
    if (o && o->type == WO_LABEL && last && last != '\n') dead[i] = 1;
    map[i] = n->len;
    if (dead[i]) continue;
    g_string_append_unichar(x, last = c[i]);
    n->len++;
    if (c[i] == 0xFFFC) g_ptr_array_add(n->objs, o ? wo_ref(o) : NULL);
  }
  map[sn->len] = n->len;
  n->text = g_string_free(x, FALSE);
  n->runs = g_array_new(FALSE, FALSE, sizeof(TRun));
  for (guint i = 0; i < sn->runs->len; i++) {
    TRun r = g_array_index(sn->runs, TRun, i);
    WTag *t = wt_info(r.t);
    if (t && t->kind >= WK_INS && t->kind <= WK_PCHG) continue;
    r.s = map[r.s];
    r.e = map[r.e];
    if (r.e > r.s) g_array_append_val(n->runs, r);
  }
  for (int i = sn->len - 1; i > 0; i--) {
    if (c[i - 1] != '\n' || !dead[i - 1] || map[i] >= n->len) continue;
    int a = i - 1, at = map[i];
    while (a > 0 && c[a - 1] != '\n') a--;
    if (map[a] >= at) continue;
    GPtrArray *look = looks_at(n, at), *old = looks_at(n, at - 1);
    for (guint k = 0, cnt = n->runs->len; k < cnt; k++) {
      TRun *r = &g_array_index(n->runs, TRun, k);
      if (!g_ptr_array_find(old, r->t, NULL) || r->s >= at || r->e <= map[a]) continue;
      TRun l = {r->s, map[a], r->t}, z = {at, r->e, r->t};
      *r = (TRun){0, 0, r->t};
      if (l.e > l.s) g_array_append_val(n->runs, l);
      if (z.e > z.s) g_array_append_val(n->runs, z);
    }
    for (guint k = 0; k < look->len; k++) { TRun r = {map[a], at, look->pdata[k]}; g_array_append_val(n->runs, r); }
    g_ptr_array_unref(look);
    g_ptr_array_unref(old);
  }
  g_free(map);
  g_free(dead);
  g_free(c);
  snap_free(sn);
  return n;
}

static void plain_table(GString *out, WTable *t, int r0, int c0, int r1, int c1) {
  gboolean first = TRUE;
  for (int r = r0; r <= r1; r++) {
    if (dead_row(t, r)) continue;
    if (!first) g_string_append_c(out, '\n');
    first = FALSE;
    for (int k = c0; k <= c1; k++) {
      WCell *c = wtab_at(t, r, k);
      if (k > c0) g_string_append_c(out, '\t');
      if (!c || c->row != r || c->col != k) continue;
      GtkTextIter a, z;
      gtk_text_buffer_get_bounds(c->buf, &a, &z);
      gtk_text_iter_backward_char(&z);
      gsize at = out->len;
      plain_text(out, c->buf, &a, &z);
      for (; at < out->len; at++) if (out->str[at] == '\n') out->str[at] = ' ';
    }
  }
}

static void plain_text(GString *out, GtkTextBuffer *b, GtkTextIter *s, GtkTextIter *e) {
  gboolean rev = wf_of(b)->d->has_rev;
  for (GtkTextIter it = *s; gtk_text_iter_compare(&it, e) < 0; gtk_text_iter_forward_char(&it)) {
    if (rev && wr_fwd_dead(&it) && gtk_text_iter_compare(&it, e) >= 0) break;
    gunichar c = gtk_text_iter_get_char(&it);
    if (c == 0xFFFC) {
      WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
      if (o && (o->type == WO_LABEL || o->type == WO_NOTE) && o->text) {
        g_string_append(out, o->text);
        if (o->type == WO_LABEL) g_string_append_c(out, ' ');
      } else if (o && o->table) plain_table(out, o->table, 0, 0, (int)o->table->rows->len - 1, wtab_ncols(o->table) - 1);
    } else if (c == 0x2028 || c == 0x2029) g_string_append_c(out, '\n');
    else g_string_append_unichar(out, c);
  }
}

void we_copy(WDoc *d, gboolean cut) {
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter s, e;
  gboolean sel = gtk_text_buffer_get_selection_bounds(b, &s, &e);
  if (d->osel) {
    if (!wo_where(d->osel, &b, &s)) return;
    e = s;
    gtk_text_iter_forward_char(&e);
  } else if (!sel && !d->csel.t) return;
  snap_free(clip_snap);
  g_free(clip_text);
  clip_snap = NULL;
  GString *t = g_string_new(NULL);
  if (d->csel.t) plain_table(t, d->csel.t, d->csel.r0, d->csel.c0, d->csel.r1, d->csel.c1);
  else {
    clip_snap = snap_take(d, b, &s, &e);
    if (d->has_rev) clip_snap = snap_live(clip_snap);
    for (guint i = 0; i < clip_snap->objs->len; i++) {
      WObj *o = clip_snap->objs->pdata[i];
      if (!o || !o->table) continue;
      clip_snap->objs->pdata[i] = wo_copy(d, o);
      wo_unref(o);
    }
    clip_doc = d;
    plain_text(t, b, &s, &e);
    if (!t->len) g_string_append_c(t, ' ');
  }
  clip_text = g_string_free(t, FALSE);
  gtk_clipboard_set_text(gtk_widget_get_clipboard(d->view, GDK_SELECTION_CLIPBOARD), clip_text, -1);
  if (cut && we_can(d)) { delete_sel(d); wv_show_caret(d); }
}

static gboolean snap_has(Snap *s, WObjType t) {
  for (guint i = 0; i < s->objs->len; i++) if (s->objs->pdata[i] && ((WObj *)s->objs->pdata[i])->type == t) return TRUE;
  return FALSE;
}

static void paste_look(WDoc *d, GtkTextBuffer *b, int a, int z, GSList *look, gboolean before) {
  GtkTextIter it, s, e;
  int seg = a;
  gboolean keep = d->internal;
  for (int p = a; p < z; p++) {
    gtk_text_buffer_get_iter_at_offset(b, &it, p);
    if (gtk_text_iter_get_char(&it) != '\n') continue;
    if (seg == a) {
      gtk_text_buffer_get_iter_at_offset(b, &s, a);
      GSList *own = before ? NULL : wr_look(&s);
      d->internal = TRUE;
      wr_set_look(b, p, before ? look : own);
      d->internal = keep;
      g_slist_free(own);
    }
    seg = p + 1;
  }
  gtk_text_buffer_get_iter_at_offset(b, &it, z);
  wr_para(&it, &s, &e);
  if (seg < z && (seg > a || !before)) {
    gtk_text_buffer_get_iter_at_offset(b, &s, seg);
    GSList *own = wr_own_look(d, wr_look(&s), &e);
    if (own) wr_set_look(b, gtk_text_iter_get_offset(&e), own);
    g_slist_free(own);
  }
  gtk_text_buffer_get_iter_at_offset(b, &it, z);
  if (!gtk_text_iter_ends_line(&it)) gtk_text_iter_forward_to_line_end(&it);
  if (gtk_text_iter_get_char(&it) != '\n') return;
  GSList *line = wr_look(&it);
  d->internal = TRUE;
  wr_set_look(b, gtk_text_iter_get_offset(&it), line);
  d->internal = keep;
  g_slist_free(line);
}

void we_paste(WDoc *d) {
  if (!we_can(d)) return;
  GtkClipboard *cb = gtk_widget_get_clipboard(d->view, GDK_SELECTION_CLIPBOARD);
  char *text = gtk_clipboard_wait_for_text(cb);
  if (!text) {
    GdkPixbuf *pb = gtk_clipboard_wait_for_image(cb);
    char *buf;
    gsize n;
    if (pb && gdk_pixbuf_save_to_buffer(pb, &buf, &n, "png", NULL, NULL))
      insert_image_bytes(d, g_bytes_new_take(buf, n), "png", gdk_pixbuf_get_width(pb), gdk_pixbuf_get_height(pb));
    if (pb) g_object_unref(pb);
    return;
  }
  gboolean rich = clip_snap && clip_text && !strcmp(text, clip_text);
  if (rich && clip_doc != d && (snap_has(clip_snap, WO_TABLE) || snap_has(clip_snap, WO_BLOCKRAW) || snap_has(clip_snap, WO_NOTE))) rich = FALSE;
  if (rich && snap_has(clip_snap, WO_NOTE)) {
    GtkTextIter it;
    WFlow *root = d->act;
    for (WFlow *up; (up = wf_parent(root, &it)); ) root = up;
    if (root != d->body || d->act->shape_obj) rich = FALSE;
  }
  wu_begin(d);
  if (d->osel && !rich) d->osel = NULL;
  else delete_sel(d);
  leave_block(d);
  GtkTextBuffer *b = we_buffer(d);
  int off = cursor_off(b);
  if (rich) {
    GtkTextIter at, s, e;
    gtk_text_buffer_get_iter_at_offset(b, &at, off);
    wr_para(&at, &s, &e);
    GSList *look = wr_look(&e);
    gboolean before = wr_live_in(b, gtk_text_iter_get_offset(&s), off, 0, 0);
    d->internal = TRUE;
    snap_insert(d, b, off, clip_snap, TRUE, clip_doc);
    d->internal = FALSE;
    int z = off + clip_snap->len;
    wr_strip(d, b, off, &z);
    if (wr_on(d)) {
      z = drop_ghosts(b, off, z);
      paste_look(d, b, off, z, look, before);
    }
    g_slist_free(look);
    place(d, b, z);
  } else {
    GString *t = g_string_new(NULL);
    for (const char *p = text; *p; p = g_utf8_next_char(p)) {
      gunichar c = g_utf8_get_char(p);
      if (c == '\r') { if (p[1] != '\n') g_string_append_c(t, '\n'); }
      else if (c == 0x2029) g_string_append_c(t, '\n');
      else if (c != 0xFFFC && (c >= 32 || c == '\t' || c == '\n')) g_string_append_unichar(t, c);
    }
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_offset(b, &it, off);
    if (t->len) gtk_text_buffer_insert(b, &it, t->str, t->len);
    g_string_free(t, TRUE);
  }
  wu_end(d);
  g_free(text);
  wv_show_caret(d);
}

static void delete_range(WDoc *d, GtkTextBuffer *b, int a, int z, gboolean fwd) {
  GtkTextIter s, e;
  z = MIN(z, gtk_text_buffer_get_char_count(b) - 1);
  if (a >= z) return;
  wu_begin(d);
  gtk_text_buffer_get_iter_at_offset(b, &s, a);
  gtk_text_buffer_get_iter_at_offset(b, &e, z);
  wr_erase(d, b, &s, &e);
  if (wr_on(d)) gtk_text_buffer_place_cursor(b, fwd ? &e : &s);
  wu_end(d);
}

static void delete_break(WDoc *d, GtkTextBuffer *b, int line) {
  GtkTextIter ls, le;
  gtk_text_buffer_get_iter_at_line(b, &ls, line);
  line_bounds(&ls, &le);
  int a = gtk_text_iter_get_offset(&ls), z = gtk_text_iter_get_offset(&le);
  GtkTextIter p = ls, q = le;
  gtk_text_iter_backward_char(&q);
  if (line > 0 && gtk_text_iter_backward_char(&p) && gtk_text_iter_get_char(&p) == 0x2029) { a--; if (gtk_text_iter_get_char(&q) == '\n') z--; }
  delete_range(d, b, a, z, FALSE);
  place(d, b, a);
}

static gboolean invisible_at(GtkTextIter *it) {
  WObj *o = wo_of(gtk_text_iter_get_child_anchor(it));
  return o && wo_invisible(o) && o->type != WO_PB;
}

static void mark_bounds(WDoc *d, GtkTextIter *ls, GtkTextIter *le) {
  if (d->has_rev) { GtkTextIter at = *ls, s; wr_para(&at, &s, ls); }
  line_bounds(ls, le);
}

static void backspace(WDoc *d, gboolean word) {
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter cur, ls, bs, p;
  gtk_text_buffer_get_iter_at_offset(b, &cur, cursor_off(b));
  for (gboolean more = d->has_rev; more; ) {
    p = cur;
    while (gtk_text_iter_backward_char(&p) && invisible_at(&p)) {}
    if (!gtk_text_iter_is_start(&p)) gtk_text_iter_forward_char(&p);
    more = wr_back_dead(&p);
    if (more || wr_back_dead(&cur)) { if (more) cur = p; more = TRUE; }
  }
  ls = cur;
  gtk_text_iter_set_line_offset(&ls, 0);
  bs = body_start(&ls);
  p = cur;
  while (gtk_text_iter_compare(&p, &bs) > 0) {
    GtkTextIter q = p;
    gtk_text_iter_backward_char(&q);
    if (!invisible_at(&q)) break;
    p = q;
  }
  if (gtk_text_iter_compare(&p, &bs) > 0) {
    GtkTextIter s = p;
    if (word) live_word(&s, -1);
    else gtk_text_iter_backward_cursor_position(&s);
    delete_range(d, b, gtk_text_iter_get_offset(&s), gtk_text_iter_get_offset(&p), FALSE);
    return;
  }
  WProps pp;
  we_para_props(d, &ls, &pp);
  if (wn_get(d, pp.num_id)) {
    ListOp op = {0, TRUE};
    GtkTextIter le;
    wu_begin(d);
    mark_bounds(d, &ls, &le);
    p_list(d, b, &ls, &le, &op);
    wu_end(d);
    return;
  }
  int line = gtk_text_iter_get_line(&ls);
  if (!line) return;
  GtkTextIter up;
  gtk_text_buffer_get_iter_at_line(b, &up, line - 1);
  WObj *o = block_of(&up);
  if (o && o->type == WO_PB) { delete_break(d, b, line - 1); return; }
  if (o) {
    if (o->table && !o->table->readonly && o->table->rows->len) {
      WFlow *f = NULL;
      for (int c = wtab_ncols(o->table) - 1; c >= 0 && !f; c--) { WCell *x = wtab_at(o->table, (int)o->table->rows->len - 1, c); if (x) f = x->flow; }
      if (f) { wv_set_flow(d, f); place(d, f->b, G_MAXINT); }
    }
    return;
  }
  int a = gtk_text_iter_get_offset(&ls);
  delete_range(d, b, a - 1, a, FALSE);
}

static void delete_fwd(WDoc *d, gboolean word) {
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter cur, p, ls;
  gtk_text_buffer_get_iter_at_offset(b, &cur, cursor_off(b));
  ls = cur;
  gtk_text_iter_set_line_offset(&ls, 0);
  WObj *o = block_of(&ls);
  if (o && o->type == WO_PB) { delete_break(d, b, gtk_text_iter_get_line(&ls)); return; }
  p = cur;
  do { while (!gtk_text_iter_ends_line(&p) && invisible_at(&p)) gtk_text_iter_forward_char(&p); } while (d->has_rev && wr_fwd_dead(&p));
  int a = gtk_text_iter_get_offset(&p);
  if (!gtk_text_iter_ends_line(&p)) {
    GtkTextIter e = p;
    if (word) live_word(&e, 1);
    else gtk_text_iter_forward_cursor_position(&e);
    delete_range(d, b, a, gtk_text_iter_get_offset(&e), TRUE);
    return;
  }
  int line = gtk_text_iter_get_line(&p);
  if (line + 1 >= wf_lines(wf_of(b))) return;
  gtk_text_buffer_get_iter_at_line(b, &ls, line + 1);
  o = block_of(&ls);
  if (o && o->type == WO_PB) { delete_break(d, b, line + 1); return; }
  if (o) return;
  delete_range(d, b, a, a + 1, TRUE);
}

static void enter(WDoc *d) {
  GtkTextBuffer *b = we_buffer(d);
  wu_begin(d);
  delete_sel(d);
  GtkTextIter cur, ls, bs, le;
  gtk_text_buffer_get_iter_at_offset(b, &cur, cursor_off(b));
  ls = cur;
  gtk_text_iter_set_line_offset(&ls, 0);
  WObj *o = block_of(&ls);
  if (o) {
    if (o->table && !gtk_text_iter_get_line(&ls)) {
      d->internal = TRUE;
      gtk_text_buffer_insert(b, &ls, "\n", 1);
      d->internal = FALSE;
      place(d, b, 0);
    } else leave_block(d);
    wu_end(d);
    return;
  }
  bs = body_start(&ls);
  WProps pp;
  we_para_props(d, &cur, &pp);
  gboolean empty = gtk_text_iter_ends_line(&bs), at_end = gtk_text_iter_ends_line(&cur);
  if (d->has_rev) {
    GtkTextIter pe;
    wr_para(&cur, &ls, &pe);
    int c = gtk_text_iter_get_offset(&cur), z = gtk_text_iter_get_offset(&pe);
    at_end = !wr_live_in(b, c, z, 0, 0);
    empty = at_end && !wr_live_in(b, gtk_text_iter_get_offset(&ls), c, 0, 0);
    if (!gtk_text_iter_equal(&cur, &bs) || !gtk_text_iter_ends_line(&bs)) bs = empty ? cur : bs;
    ls = pe;
    gtk_text_iter_set_line_offset(&ls, 0);
  }
  if (wn_get(d, pp.num_id) && empty) {
    ListOp op = {0, TRUE};
    line_bounds(&ls, &le);
    p_list(d, b, &ls, &le, &op);
    wu_end(d);
    return;
  }
  GtkTextTag *ps = tag_of_kind(&ls, WK_PSTYLE);
  if (!ps) ps = tag_of_kind(&bs, WK_PSTYLE);
  WStyle *st = ps ? ws_get(d, wt_info(ps)->s) : NULL;
  gboolean next = at_end && !empty && st && st->next && strcmp(st->next, st->id) && ws_get(d, st->next);
  GHashTable *keep = g_hash_table_new(NULL, NULL);
  if (at_end) {
    GtkTextIter src = cur;
    if (d->has_rev) { if (empty) { GtkTextIter x; wr_para(&cur, &x, &src); } else wr_back_dead(&src); }
    if (!empty) gtk_text_iter_backward_char(&src);
    GSList *tags = gtk_text_iter_get_tags(&src);
    for (GSList *l = tags; l; l = l->next) if (run_kind(wt_info(l->data)->kind)) g_hash_table_insert(keep, GINT_TO_POINTER(wt_info(l->data)->kind), l->data);
    g_slist_free(tags);
    GHashTableIter hi;
    gpointer k, v;
    g_hash_table_iter_init(&hi, d->pending_fmt);
    while (g_hash_table_iter_next(&hi, &k, &v)) if (v) g_hash_table_insert(keep, k, v); else g_hash_table_remove(keep, k);
  }
  int off = gtk_text_iter_get_offset(&cur);
  if (empty) off = gtk_text_iter_get_offset(&bs);
  gtk_text_buffer_insert(b, &cur, "\n", 1);
  if (at_end) {
    gtk_text_buffer_get_iter_at_offset(b, &ls, off + 1);
    mark_bounds(d, &ls, &le);
    GtkTextIter from = ls;
    if (d->has_rev) { from = le; gtk_text_iter_backward_char(&from); }
    static const WKind ks[] = {WK_BOLD, WK_ITALIC, WK_UNDERLINE, WK_STRIKE, WK_COLOR, WK_HIGHLIGHT, WK_SHADE, WK_SIZE, WK_FONT, WK_VALIGN, WK_SMALLCAPS, WK_RSTYLE, WK_REXTRA};
    for (guint i = 0; i < G_N_ELEMENTS(ks); i++) {
      GtkTextTag *t = g_hash_table_lookup(keep, GINT_TO_POINTER(ks[i]));
      we_drop_kind(d, b, ks[i], &from, &le);
      if (t && !next) gtk_text_buffer_apply_tag(b, t, &from, &le);
    }
    if (next) {
      we_drop_kind(d, b, WK_PSTYLE, &ls, &le);
      gtk_text_buffer_apply_tag(b, wt_str(d, WK_PSTYLE, st->next), &ls, &le);
    }
  }
  g_hash_table_unref(keep);
  g_hash_table_remove_all(d->pending_fmt);
  place(d, b, off + 1);
  wu_end(d);
}

static gboolean tab_cell(WDoc *d, int dir) {
  WCell *c = d->act->cell;
  if (!c || !c->table) return FALSE;
  WTable *t = c->table;
  int r = c->row, k = c->col;
  while (TRUE) {
    k += dir;
    if (k < 0) { if (--r < 0) return TRUE; k = wtab_ncols(t) - 1; }
    if (k >= wtab_ncols(t)) { r++; k = 0; }
    if (r >= (int)t->rows->len) {
      wtab_do(d, (WSel){t, (int)t->rows->len - 1, 0, (int)t->rows->len - 1, 0}, WT_ROW_BELOW);
      return TRUE;
    }
    WCell *n = wtab_at(t, r, k);
    if (!n || n == c || n->row != r || n->col != k) continue;
    wv_set_flow(d, n->flow);
    GtkTextIter a, z;
    gtk_text_buffer_get_start_iter(n->buf, &a);
    gtk_text_buffer_get_iter_at_offset(n->buf, &z, gtk_text_buffer_get_char_count(n->buf) - 1);
    gtk_text_buffer_select_range(n->buf, &z, &a);
    return TRUE;
  }
}

gboolean we_key(WDoc *d, GdkEventKey *e) {
  if (!we_can(d)) return FALSE;
  guint mods = e->state & gtk_accelerator_get_default_mod_mask(), k = e->keyval;
  gboolean shift = mods & GDK_SHIFT_MASK, ctrl = mods & GDK_CONTROL_MASK;
  if (mods & (GDK_MOD1_MASK | GDK_SUPER_MASK)) return FALSE;
  switch (k) {
  case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_ISO_Enter:
    if (ctrl) { if (d->act == d->body) we_page_break(d); return TRUE; }
    if (shift) { we_type(d, "\xe2\x80\xa8"); return TRUE; }
    enter(d);
    break;
  case GDK_KEY_BackSpace:
    if (!delete_sel(d)) backspace(d, ctrl);
    break;
  case GDK_KEY_Delete: case GDK_KEY_KP_Delete:
    if (shift && !ctrl) { we_copy(d, TRUE); return TRUE; }
    if (!delete_sel(d)) delete_fwd(d, ctrl);
    break;
  case GDK_KEY_Insert: case GDK_KEY_KP_Insert:
    if (shift) we_paste(d);
    else if (ctrl) we_copy(d, FALSE);
    return TRUE;
  case GDK_KEY_Tab: case GDK_KEY_KP_Tab: case GDK_KEY_ISO_Left_Tab: {
    int dir = shift || k == GDK_KEY_ISO_Left_Tab ? -1 : 1;
    if (ctrl) return FALSE;
    GtkTextBuffer *b = we_buffer(d);
    GtkTextIter s, en, ls;
    gboolean sel = gtk_text_buffer_get_selection_bounds(b, &s, &en);
    ls = s;
    if (d->has_rev) wr_back_dead(&ls);
    if (gtk_text_iter_equal(&ls, &s)) {
      gtk_text_iter_set_line_offset(&ls, 0);
      ls = body_start(&ls);
    } else {
      GtkTextIter t = ls;
      gtk_text_iter_set_line_offset(&t, 0);
      t = body_start(&t);
      if (gtk_text_iter_equal(&t, &ls)) ls = s;
    }
    WProps pp;
    we_para_props(d, &s, &pp);
    if (wn_get(d, pp.num_id) && (gtk_text_iter_get_line(&s) != gtk_text_iter_get_line(&en) || gtk_text_iter_equal(&s, &ls))) we_indent(d, dir);
    else if (tab_cell(d, dir)) ;
    else if (sel && gtk_text_iter_get_line(&s) != gtk_text_iter_get_line(&en)) we_indent(d, dir);
    else if (dir > 0) we_type(d, "\t");
    break;
  }
  default: return FALSE;
  }
  d->line_end = FALSE;
  wv_show_caret(d);
  return TRUE;
}

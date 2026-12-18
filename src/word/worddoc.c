#include <stdlib.h>
#include "platform/platform.h"
#include "word.h"
#include <cairo-pdf.h>
#include "crypt/crypt.h"
#include "util.h"
#include "ai/aidoc.h"
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

static WDoc *W(OdDoc *od) { return od->priv; }

static void do_zoom(OdDoc *od, OdZoom how) {
  WDoc *d = W(od);
  static const double steps[] = {0.5, 0.67, 0.75, 0.9, 1.0, 1.1, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0, 4.0};
  int n = G_N_ELEMENTS(steps);
  double z = d->zoom;
  switch (how) {
  case OD_ZOOM_IN: {
    double t = steps[n - 1];
    for (int i = 0; i < n; i++) if (steps[i] > z + 0.01) { t = steps[i]; break; }
    wv_set_zoom(d, t);
    break;
  }
  case OD_ZOOM_OUT: {
    double t = steps[0];
    for (int i = n - 1; i >= 0; i--) if (steps[i] < z - 0.01) { t = steps[i]; break; }
    wv_set_zoom(d, t);
    break;
  }
  case OD_ZOOM_RESET: wv_set_zoom(d, 1.0); break;
  case OD_ZOOM_FIT: wv_set_zoom(d, wv_fit_zoom(d)); break;
  }
}

static double get_zoom(OdDoc *od) { return W(od)->zoom; }

static int get_page(OdDoc *od) { return wv_cur_page(W(od)); }
static int get_n_pages(OdDoc *od) { return MAX(1, (int)W(od)->pages->len); }
static void goto_page(OdDoc *od, int p) { wv_goto_page(W(od), p); }

static void set_editing(OdDoc *od, gboolean on) {
  WDoc *d = W(od);
  wv_set_editing(d, on);
  web_sync(d);
}

void wd_set_src(WDoc *d, const char *path) {
  if (d->src_fd > 0) od_mem_close(d->src_fd);
  d->src_fd = 0;
  g_free(d->src);
  d->src = g_strdup(path);
  int fd = od_mem_copy(od_plain_path(path));
  char *at = od_mem_path(fd);
  if (fd > 0 && at && !g_access(at, R_OK)) { d->src_fd = fd; g_free(d->src); d->src = g_steal_pointer(&at); }
  else if (fd >= 0) od_mem_close(fd);
  g_free(at);
}

static gboolean save(OdDoc *od, const char *path, GError **error) {
  WDoc *d = W(od);
  int view = d->rev_view;
  wr_show(d, WR_VIEW_ALL);
  gboolean ok = wdocx_write(d, path, error);
  if (view) wr_show(d, view);
  if (!ok) return FALSE;
  wd_set_src(d, path);
  od->kind = _("Документ Word");
  od->modified = FALSE;
  return TRUE;
}

static gboolean find(OdDoc *od, const char *text, gboolean back) { return wv_find(W(od), text, back); }

static int find_count(OdDoc *od, const char *text, int *current) { return wv_find_count(W(od), text, current); }
static int replace(OdDoc *od, const char *text, const char *with, gboolean all) { return wv_replace(W(od), text, with, all); }

static gboolean key_press(OdDoc *od, GdkEventKey *e) { return web_key(W(od), e); }

static void free_style(gpointer p) {
  WStyle *s = p;
  g_free(s->id); g_free(s->name); g_free(s->based); g_free(s->next);
  g_free(s->xml);
  for (int i = 0; i < WC_N; i++) g_free(s->cond[i]);
  if (s->own.tabs) g_array_unref(s->own.tabs);
  g_free(s);
}

static void free_abs(gpointer p) {
  WAbsNum *a = p;
  for (int i = 0; i < 9; i++) g_free(a->lvl[i].text);
  g_free(a);
}

static void free_part(gpointer p) {
  WPart *q = p;
  if (!q) return;
  wf_free(q->flow);
  g_free(q->path); g_free(q->root);
  if (q->rels) g_hash_table_unref(q->rels);
  g_free(q);
}

static void free_note(gpointer p) {
  WNote *n = p;
  wf_free(n->flow);
  g_free(n->xml); g_free(n->attrs);
  g_free(n);
}

static void doc_free(OdDoc *od) {
  WDoc *d = W(od);
  if (!d) return;
  if (d->script_id) g_source_remove(d->script_id);
  if (d->status_id) g_source_remove(d->status_id);
  if (d->renum_id) g_source_remove(d->renum_id);
  if (d->eb_sync_id) g_source_remove(d->eb_sync_id);
  if (d->edit_bar) {
    guint id = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(d->edit_bar), "od-refocus"));
    if (id) g_source_remove(id);
  }
  wv_ai_forget(d);
  wc_free(d);
  if (d->rev_auth) g_ptr_array_unref(d->rev_auth);
  if (d->ai_ranges) g_array_unref(d->ai_ranges);
  od_ai_mark_free(d->ai_mark);
  d->ai_ranges = NULL;
  d->ai_mark = NULL;
  if (d->view) wv_detach(d);
  d->loading = TRUE;
  wv_find_forget(d);
  wr_free(d);
  wu_free(d);
  wpg_free(d);
  if (d->matches) g_array_unref(d->matches);
  g_free(d->find_last);
  if (d->src_fd > 0) od_mem_close(d->src_fd);
  if (d->extra_refs) g_string_free(d->extra_refs, TRUE);
  if (d->hints) g_hash_table_unref(d->hints);
  g_free(d->save_note);
  for (guint i = 0; d->wraps && i < d->wraps->len; i++) { WWrap *w = d->wraps->pdata[i]; g_free(w->open); g_free(w->close); g_free(w->pre); g_free(w->post); g_free(w); }
  if (d->wraps) g_ptr_array_unref(d->wraps);
  if (d->pending_fmt) g_hash_table_unref(d->pending_fmt);
  wf_free(d->body);
  g_ptr_array_unref(d->parts);
  g_ptr_array_unref(d->notes);
  for (int i = 0; i < 2; i++) free_part(d->note_part[i]);
  g_ptr_array_unref(d->lays);
  if (d->imgs) g_hash_table_unref(d->imgs);
  g_hash_table_unref(d->fmetrics);
  g_clear_object(&d->pctx);
  if (d->fmap) g_object_unref(d->fmap);
  if (d->tags) g_hash_table_unref(d->tags);
  if (d->ttab) g_object_unref(d->ttab);
  for (int i = 0; i < 12; i++) g_free(d->theme_col[i]);
  if (d->styles) {
    GHashTableIter it; gpointer k, v;
    g_hash_table_iter_init(&it, d->styles);
    while (g_hash_table_iter_next(&it, &k, &v)) free_style(v);
    g_hash_table_unref(d->styles);
  }
  g_ptr_array_unref(d->new_styles);
  g_ptr_array_unref(d->new_nums);
  if (d->tconds) g_hash_table_unref(d->tconds);
  if (d->absnums) {
    GHashTableIter it; gpointer k, v;
    g_hash_table_iter_init(&it, d->absnums);
    while (g_hash_table_iter_next(&it, &k, &v)) free_abs(v);
    g_hash_table_unref(d->absnums);
  }
  if (d->nums) {
    GHashTableIter it; gpointer k, v;
    g_hash_table_iter_init(&it, d->nums);
    while (g_hash_table_iter_next(&it, &k, &v)) g_free(v);
    g_hash_table_unref(d->nums);
  }
  if (d->defaults.tabs) g_array_unref(d->defaults.tabs);
  g_hash_table_unref(d->rels);
  g_free(d->theme_major); g_free(d->theme_minor);
  g_free(d->root_xml); g_free(d->body_sectpr); g_free(d->src); g_free(d->def_pstyle);
  g_free(d);
  od->priv = NULL;
}

static void set_inset(OdDoc *od, int end) { wv_set_inset(od->priv, end); }

static const OdDocOps ops = {
  .set_inset = set_inset,
  .zoom = do_zoom,
  .get_zoom = get_zoom,
  .get_page = get_page,
  .get_n_pages = get_n_pages,
  .goto_page = goto_page,
  .set_editing = set_editing,
  .save = save,
  .find = find,
  .find_count = find_count,
  .replace = replace,
  .print_begin = wpr_begin,
  .print_size = wpr_size,
  .print_page = wpr_page,
  .print_end = wpr_end,
  .draft_ext = wpr_draft_ext,
  .draft = wpr_draft,
  .key_press = key_press,
  .free = doc_free,
};

static void ensure_labels(WDoc *d, GtkTextBuffer *b) { wl_ensure(d, b, 0, MAX(0, gtk_text_buffer_get_char_count(b) - 1)); }

static gboolean debug_scroll(gpointer data) {
  WDoc *d = data;
  GtkAdjustment *va = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(d->view));
  gtk_adjustment_set_value(va, g_ascii_strtod(g_getenv("OD_WORD_SCROLL"), NULL) * (gtk_adjustment_get_upper(va) - gtk_adjustment_get_page_size(va)));
  return G_SOURCE_REMOVE;
}

typedef struct { WDoc *d; char **cmds; int i; } Script;

static void script_key(WDoc *d, const char *spec) {
  char **p = g_strsplit(spec, ":", -1);
  guint kv = gdk_keyval_from_name(p[0]);
  guint state = 0;
  for (char **m = p + 1; *m; m++) {
    if (!strcmp(*m, "ctrl")) state |= GDK_CONTROL_MASK;
    if (!strcmp(*m, "shift")) state |= GDK_SHIFT_MASK;
    if (!strcmp(*m, "alt")) state |= GDK_MOD1_MASK;
  }
  g_strfreev(p);
  GtkWidget *top = gtk_widget_get_toplevel(d->view);
  GdkWindow *win = gtk_widget_get_window(top);
  if (!win) return;
  GdkEvent *e = gdk_event_new(GDK_KEY_PRESS);
  e->key.window = g_object_ref(win);
  e->key.send_event = TRUE;
  e->key.time = GDK_CURRENT_TIME;
  e->key.state = state;
  e->key.keyval = kv;
  GdkKeymapKey *keys;
  gint n;
  if (gdk_keymap_get_entries_for_keyval(gdk_keymap_get_for_display(gdk_display_get_default()), kv, &keys, &n)) {
    e->key.hardware_keycode = keys[0].keycode;
    e->key.group = keys[0].group;
    g_free(keys);
  }
  gunichar u = gdk_keyval_to_unicode(kv);
  char buf[8] = {0};
  if (u >= 0x20 && !(state & GDK_CONTROL_MASK)) g_unichar_to_utf8(u, buf);
  e->key.string = g_strdup(buf);
  e->key.length = strlen(buf);
  gdk_event_set_device(e, gdk_seat_get_keyboard(gdk_display_get_default_seat(gdk_display_get_default())));
  gtk_main_do_event(e);
  gdk_event_free(e);
}

static WObj *nth_obj(WDoc *d, int n, gboolean table) {
  GtkTextIter it;
  gtk_text_buffer_get_start_iter(d->buf, &it);
  do {
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
    if (o && (table ? o->type == WO_TABLE : wo_drawn(o)) && !n--) return o;
  } while (gtk_text_iter_forward_char(&it));
  return NULL;
}

static void caret_end(WDoc *d, WFlow *f) {
  GtkTextIter it;
  wv_set_flow(d, f);
  gtk_text_buffer_get_iter_at_offset(f->b, &it, gtk_text_buffer_get_char_count(f->b) - 1);
  gtk_text_buffer_place_cursor(f->b, &it);
}

static GArray *live_offsets(WDoc *d, GtkTextBuffer *b) {
  GArray *r = g_array_new(FALSE, FALSE, sizeof(int));
  GtkTextIter it;
  gtk_text_buffer_get_start_iter(b, &it);
  while (!gtk_text_iter_is_end(&it)) {
    if (d->has_rev && wr_fwd_dead(&it)) continue;
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
    int off = gtk_text_iter_get_offset(&it);
    if (!o || (o->type != WO_LABEL && (o->type == WO_PB || !wo_invisible(o)))) g_array_append_val(r, off);
    gtk_text_iter_forward_char(&it);
  }
  return r;
}

static void live_cells(WDoc *d, GtkTextBuffer *b, GtkTextIter *line, gpointer data) {
  WObj *o = wo_of(gtk_text_iter_get_child_anchor(line));
  if (!o || !o->table || o->table->readonly) return;
  for (guint r = 0; r < o->table->rows->len; r++) {
    WRow *row = o->table->rows->pdata[r];
    for (guint c = 0; c < row->cells->len && !(row->trpr && strstr(row->trpr, "<w:del ")); c++) {
      WCell *x = row->cells->pdata[c];
      if (x->vmerge != 2 && !(x->tcpr && strstr(x->tcpr, "<w:cellDel "))) g_ptr_array_add(data, x);
    }
  }
}

static gboolean script_step(gpointer data) {
  Script *sc = data;
  WDoc *d = sc->d;
  const char *c = sc->cmds[sc->i];
  if (!c || !d->view) { d->script_id = 0; g_strfreev(sc->cmds); g_free(sc); return G_SOURCE_REMOVE; }
  sc->i++;
  GtkTextBuffer *b = we_buffer(d);
  GtkTextIter it;
  int a[6] = {0};
  const char *arg = strchr(c, ':');
  int na = arg ? sscanf(arg + 1, "%d:%d:%d:%d:%d:%d", a, a + 1, a + 2, a + 3, a + 4, a + 5) : 0;
#define IS(x) g_str_has_prefix(c, x)
  if (!gtk_widget_has_focus(d->view)) gtk_widget_grab_focus(d->view);
  if (IS("goto:")) {
    gtk_text_buffer_get_iter_at_line_offset(b, &it, a[0], a[1]);
    gtk_text_buffer_place_cursor(b, &it);
    wv_show_caret(d);
  } else if (IS("sel:")) {
    GtkTextIter e;
    gtk_text_buffer_get_iter_at_offset(b, &it, a[0]);
    gtk_text_buffer_get_iter_at_offset(b, &e, a[0] + a[1]);
    gtk_text_buffer_select_range(b, &e, &it);
  } else if (IS("lsel:")) {
    GArray *v = live_offsets(d, b);
    int n = (int)v->len - 1, i = n > 0 ? (int)((gint64)a[0] * n / 1000) : 0, k = MIN(n, i + a[1]);
    GtkTextIter e;
    gtk_text_buffer_get_iter_at_offset(b, &it, g_array_index(v, int, MAX(0, i)));
    e = it;
    if (k > i) gtk_text_buffer_get_iter_at_offset(b, &e, g_array_index(v, int, k - 1) + 1);
    gtk_text_buffer_select_range(b, &e, &it);
    g_array_unref(v);
  } else if (IS("lcell:")) {
    GPtrArray *v = g_ptr_array_new();
    wd_walk(d, live_cells, v);
    if (v->len) caret_end(d, ((WCell *)v->pdata[a[0] % v->len])->flow);
    g_ptr_array_unref(v);
  } else if (!strcmp(c, "live")) {
    GArray *v = live_offsets(d, d->buf);
    GString *t = g_string_new(NULL);
    for (guint i = 0; i < v->len; i++) { gtk_text_buffer_get_iter_at_offset(d->buf, &it, g_array_index(v, int, i)); g_string_append_unichar(t, gtk_text_iter_get_char(&it)); }
    char *h = g_compute_checksum_for_string(G_CHECKSUM_MD5, t->str, -1);
    g_printerr("word: live %u %s\n", v->len, h);
    g_free(h);
    g_string_free(t, TRUE);
    g_array_unref(v);
  } else if (IS("track:")) wr_set(d, a[0]);
  else if (IS("view:")) wr_show(d, a[0]);
  else if (!strcmp(c, "count")) g_printerr("word: %d changes\n", wr_count(d));
  else if (!strcmp(c, "quit")) exit(0);
  else if (!strcmp(c, "end")) caret_end(d, d->act);
  else if (IS("type:")) {
    for (const char *p = c + 5; *p; p = g_utf8_next_char(p)) {
      char ch[8] = {0};
      g_unichar_to_utf8(g_utf8_get_char(p), ch);
      we_type(d, ch);
    }
  } else if (IS("key:")) script_key(d, c + 4);
  else if (IS("style:")) {
    static const char *k[] = {"Normal", "Title", "Heading1", "Heading2", "Heading3"};
    WStyle *s = ws_ensure_builtin(d, k[CLAMP(a[0], 0, 4)]);
    if (s) we_set_style(d, s->id);
  } else if (!strcmp(c, "bullets")) we_toggle_list(d, TRUE);
  else if (!strcmp(c, "numbers")) we_toggle_list(d, FALSE);
  else if (!strcmp(c, "bold")) we_set_run(d, WK_BOLD, wt_bool(d, WK_BOLD, TRUE));
  else if (!strcmp(c, "italic")) we_set_run(d, WK_ITALIC, wt_bool(d, WK_ITALIC, TRUE));
  else if (IS("accept")) wr_resolve(d, WR_ACCEPT, !strcmp(c, "accept:all"));
  else if (IS("reject")) wr_resolve(d, WR_REJECT, !strcmp(c, "reject:all"));
  else if (IS("next:")) wr_next(d, a[0]);
  else if (IS("comment:")) {
    GtkTextIter e;
    if (gtk_text_buffer_get_selection_bounds(b, &it, &e) && wc_can_add(d)) wc_add_at(d, d->act, gtk_text_iter_get_offset(&it), gtk_text_iter_get_offset(&e), c + 8);
  }
  else if (IS("color:")) we_set_run(d, WK_COLOR, wt_str(d, WK_COLOR, c + 6));
  else if (IS("size:")) we_set_run(d, WK_SIZE, wt_int(d, WK_SIZE, a[0] * 2));
  else if (IS("align:")) we_set_align(d, a[0]);
  else if (IS("indent:")) we_indent(d, a[0]);
  else if (IS("table:")) we_insert_table(d, a[0], a[1]);
  else if (IS("image:")) we_insert_image_file(d, c + 6);
  else if (IS("link:")) we_apply_link(d, c + 5);
  else if (IS("cell:")) {
    WObj *o = nth_obj(d, a[0], TRUE);
    WCell *cl = o ? wtab_at(o->table, a[1], a[2]) : NULL;
    if (cl) { caret_end(d, cl->flow); wv_show_caret(d); }
    else g_printerr("word: no such cell\n");
  } else if (IS("cellsel:")) {
    WObj *o = nth_obj(d, a[0], TRUE);
    if (o && wtab_at(o->table, a[1], a[2])) { caret_end(d, wtab_at(o->table, a[1], a[2])->flow); d->csel = (WSel){o->table, a[1], a[2], a[3], a[4]}; gtk_widget_queue_draw(d->view); }
  } else if (IS("tab:")) {
    WCell *x = d->act->cell;
    if (d->csel.t) wtab_do(d, d->csel, a[0]);
    else if (x) wtab_do(d, (WSel){x->table, x->row, x->col, x->row + x->rowspan - 1, x->col + x->span - 1}, a[0]);
  } else if (IS("shade:")) {
    WCell *x = d->act->cell;
    if (d->csel.t) wtab_shade(d, d->csel, c + 6);
    else if (x) wtab_shade(d, (WSel){x->table, x->row, x->col, x->row, x->col}, c + 6);
  } else if (IS("col:")) { WObj *o = nth_obj(d, a[0], TRUE); if (o) wtab_set_col(d, o->table, a[1], a[2]); }
  else if (!strcmp(c, "main")) wv_set_flow(d, d->body);
  else if (IS("header:") || IS("footer:")) {
    wv_goto_page(d, a[0]);
    WPart *p = wp_edit_part(d, d->pages->pdata[MIN(a[0], (int)d->pages->len - 1)], c[0] == 'f');
    d->act_page = a[0];
    caret_end(d, p->flow);
  } else if (IS("note")) we_insert_note(d, !strcmp(c, "note:end"));
  else if (IS("innote:")) { if (a[0] < (int)d->notes->len) { caret_end(d, ((WNote *)d->notes->pdata[a[0]])->flow); wv_show_caret(d); } }
  else if (IS("inbox:")) {
    WObj *o = nth_obj(d, a[0], FALSE);
    for (guint i = 0; o && o->shapes && i < o->shapes->len; i++) { WShape *s = o->shapes->pdata[i]; if (s->flow) { caret_end(d, s->flow); break; } }
  } else if (!strcmp(c, "copy")) we_copy(d, FALSE);
  else if (!strcmp(c, "cut")) we_copy(d, TRUE);
  else if (!strcmp(c, "paste")) we_paste(d);
  else if (IS("cliptext:")) gtk_clipboard_set_text(gtk_widget_get_clipboard(d->view, GDK_SELECTION_CLIPBOARD), g_strcompress(c + 9), -1);
  else if (IS("click:")) {
    wv_sync(d);
    WPage page = *(WPage *)d->pages->pdata[MIN(a[0], (int)d->pages->len - 1)], *p = &page;
    if (na > 3 && a[3] > 1) { wv_click(d, p->x + a[1], p->y + a[2], 1, FALSE); wv_drop(d); }
    wv_click(d, p->x + a[1], p->y + a[2], na > 3 ? a[3] : 1, FALSE);
    wv_drop(d);
  } else if (IS("drag:")) {
    wv_sync(d);
    WPage page = *(WPage *)d->pages->pdata[MIN(a[0], (int)d->pages->len - 1)], *p = &page;
    wv_click(d, p->x + a[1], p->y + a[2], 1, FALSE);
    wv_drag(d, p->x + (a[1] + a[3]) / 2, p->y + (a[2] + a[4]) / 2);
    wv_drag(d, p->x + a[3], p->y + a[4]);
    wv_drop(d);
  } else if (IS("selobj:")) {
    WObj *o = nth_obj(d, a[0], FALSE);
    if (o && wo_where(o, &b, &it)) { wv_set_flow(d, wf_of(b)); gtk_text_buffer_place_cursor(b, &it); d->osel = o; wv_show_caret(d); }
  } else if (!strcmp(c, "menu")) { GdkRectangle r = {500, 300, 1, 1}; wv_table_menu(d, d->view, &r); }
  else if (IS("bench:")) {
    gint64 worst = 0, sum = 0;
    cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, gtk_widget_get_allocated_width(d->view), gtk_widget_get_allocated_height(d->view));
    cairo_t *cr = cairo_create(sf);
    for (int i = 0; i < a[0]; i++) {
      gint64 t = g_get_monotonic_time();
      we_type(d, i % 6 == 5 ? " " : "n");
      wv_sync(d);
      gtk_widget_draw(d->view, cr);
      t = g_get_monotonic_time() - t;
      worst = MAX(worst, t);
      sum += t;
    }
    cairo_destroy(cr);
    cairo_surface_destroy(sf);
    g_printerr("word: %d keys, average %.2f ms, worst %.2f ms\n", a[0], sum / 1000.0 / MAX(1, a[0]), worst / 1000.0);
  } else if (IS("contact:")) {
    int skip = 0;
    sscanf(c, "contact:%*d:%*d:%*d:%*d:%n", &skip);
    if (skip) wv_contact(d, c + skip, a[0] / 100.0, MAX(1, a[1]), a[2], a[3]);
  } else if (IS("find:") || IS("findback:")) {
    int cur = 0;
    gboolean ok = d->od->ops->find(d->od, arg + 1, IS("findback:"));
    int n = d->od->ops->find_count(d->od, arg + 1, &cur);
    g_printerr("word: find %d, %d of %d\n", ok, cur, n);
  } else if (IS("findopt:")) { d->od->find_case = a[0] & 1; d->od->find_word = (a[0] & 2) != 0; }
  else if (IS("replace:") || IS("replaceall:")) {
    char **p = g_strsplit(arg + 1, "=", 2);
    gint64 t = g_get_monotonic_time();
    int n = d->od->ops->replace(d->od, p[0], p[1], IS("replaceall:"));
    g_printerr("word: replaced %d in %.1f ms\n", n, (g_get_monotonic_time() - t) / 1000.0);
    g_strfreev(p);
  } else if (IS("draft:")) {
    GError *err = NULL;
    gint64 t = g_get_monotonic_time();
    gboolean was = d->od->modified, ok = d->od->ops->draft(d->od, arg + 1, &err);
    g_printerr("word: draft %d in %.1f ms, ext %s, modified %d -> %d %s\n", ok, (g_get_monotonic_time() - t) / 1000.0, d->od->ops->draft_ext(d->od), was, d->od->modified, err ? err->message : "");
    g_clear_error(&err);
  } else if (IS("print:")) {
    OdPrintJob j = {595, 842, 42, 0, NULL};
    gint64 t = g_get_monotonic_time();
    int n = wpr_begin(d->od, &j, NULL);
    cairo_surface_t *sf = cairo_pdf_surface_create(arg + 1, 595, 842);
    cairo_t *cr = cairo_create(sf);
    for (int i = 0; i < n; i++) {
      double w, h;
      wpr_size(d->od, &j, i, &w, &h);
      cairo_pdf_surface_set_size(sf, w, h);
      wpr_page(d->od, &j, i, cr);
      cairo_show_page(cr);
    }
    g_printerr("word: printed %d pages, %s, %.1f ms\n", n, cairo_status_to_string(cairo_status(cr)), (g_get_monotonic_time() - t) / 1000.0);
    cairo_destroy(cr);
    cairo_surface_destroy(sf);
    wpr_end(d->od, &j);
  } else if (IS("page:")) wv_goto_page(d, a[0]);
  else if (!strcmp(c, "pages")) {
    while (!wp_run(d, 1e12, G_MAXINT64)) {}
    for (guint i = 0; i < d->pages->len; i++) {
      WPage *p = d->pages->pdata[i];
      g_printerr("word: page %u label=%s %.0fx%.0f sect=%d par0=%d frags=%u notes=%u\n", i, p->label, p->w, p->h, p->sect, p->par0, p->frags->len, p->notes->len);
    }
  } else if (!strcmp(c, "where")) {
    int page = -1;
    GdkRectangle r = {0};
    gtk_text_buffer_get_iter_at_mark(b, &it, gtk_text_buffer_get_insert(b));
    wv_sync(d);
    gboolean ok = wv_locate(d, d->act, gtk_text_iter_get_offset(&it), &page, &r);
    WFlow *f = d->act;
    g_printerr("word: caret %s%s off=%d line=%d col=%d page=%d at %d,%d h=%d ok=%d obj=%d cells=%d\n", f == d->body ? "body" : f->cell ? "cell" : f->note ? "note" : f->shape_obj ? "box" : "part",
               f->cell ? g_strdup_printf("[%d,%d]", f->cell->row, f->cell->col) : "", gtk_text_iter_get_offset(&it), gtk_text_iter_get_line(&it), gtk_text_iter_get_line_offset(&it),
               page, r.x, r.y, r.height, ok, d->osel != NULL, d->csel.t ? (d->csel.r1 - d->csel.r0 + 1) * (d->csel.c1 - d->csel.c0 + 1) : 0);
  } else if (!strcmp(c, "pagebreak")) we_page_break(d);
  else if (IS("undo")) for (int i = 0; i < (na ? a[0] : 1); i++) wu_undo(d);
  else if (IS("redo")) for (int i = 0; i < (na ? a[0] : 1); i++) wu_redo(d);
  else if (!strcmp(c, "clear")) we_clear_format(d);
  else if (IS("save:")) {
    GError *err = NULL;
    if (!d->od->ops->save(d->od, c + 5, &err)) g_printerr("word: save failed: %s\n", err ? err->message : "?");
    else g_printerr("word: saved %s\n", c + 5);
    g_clear_error(&err);
  } else if (!strcmp(c, "dump")) {
    GtkTextIter s, z;
    gtk_text_buffer_get_bounds(b, &s, &z);
    char *t = gtk_text_buffer_get_slice(b, &s, &z, TRUE);
    g_printerr("word: undo=%d text=[%s]\n", wu_depth(d), t);
    g_free(t);
  } else g_printerr("word: unknown command %s\n", c);
#undef IS
  return G_SOURCE_CONTINUE;
}

static const char *real_kind(const char *path, const char *ext) {
  guchar h[512] = {0};
  FILE *f = g_fopen(od_plain_path(path), "rb");
  gsize n = f ? fread(h, 1, sizeof h - 1, f) : 0;
  if (f) fclose(f);
  if (n > 8 && !memcmp(h, "PK\3\4", 4)) {
    OdZip *z = od_zip_open(path, NULL);
    gboolean odf = z && od_zip_has(z, "content.xml") && !od_zip_has(z, "[Content_Types].xml");
    if (z) od_zip_free(z);
    return odf ? "odt" : "docx";
  }
  if (n > 8 && !memcmp(h, "\xD0\xCF\x11\xE0", 4)) return "doc";
  if (n > 5 && !memcmp(h, "{\\rtf", 5)) return "rtf";
  if (!strcmp(ext, "fodt") || strstr((char *)h, "<office:document") || strstr((char *)h, "opendocument")) return "fodt";
  return !strcmp(ext, "odt") || !strcmp(ext, "ott") ? "odt" : !strcmp(ext, "doc") || !strcmp(ext, "dot") ? "doc" : !strcmp(ext, "rtf") ? "rtf" : "docx";
}

OdDoc *od_word_open(const char *path, GError **error) {
  if (od_safe_refuse(path, error)) return NULL;
  char *fext = od_ext(path);
  const char *ext = real_kind(path, fext);
  WDoc *d = g_new0(WDoc, 1);
  d->zoom = 1.0;
  d->zoom_auto = TRUE;
  GdkScreen *scr = gdk_screen_get_default();
  d->dpi = scr ? gdk_screen_get_resolution(scr) : 96;
  if (d->dpi <= 0) d->dpi = 96;
  d->pg_w = 11906; d->pg_h = 16838;
  d->mar_l = d->mar_r = d->mar_t = d->mar_b = 1440;
  d->default_tab = 720;
  d->styles = g_hash_table_new(g_str_hash, g_str_equal);
  d->rels = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  d->compat = 15;
  d->note_fmt[0] = NF_DECIMAL;
  d->note_fmt[1] = NF_LROMAN;
  d->px = 1;
  d->parts = g_ptr_array_new_with_free_func(free_part);
  d->notes = g_ptr_array_new_with_free_func(free_note);
  d->lays = g_ptr_array_new();
  d->fmetrics = g_hash_table_new_full(NULL, NULL, g_object_unref, g_free);
  wpg_init(d);
  d->new_styles = g_ptr_array_new();
  d->new_nums = g_ptr_array_new();
  wp_init(&d->defaults);
  wt_table(d);
  d->loading = TRUE;
  d->body = wf_new(d, NULL);
  d->buf = d->body->b;

  gint64 t0 = g_get_monotonic_time();
  gboolean ok;
  const char *kind = _("Документ Word");
  const char *save_ext = NULL;
  if (!strcmp(ext, "docx")) {
    ok = wdocx_read(d, path, error);
    if (strcmp(fext, "docx") && strcmp(fext, "docm") && strcmp(fext, "dotx") && strcmp(fext, "dotm")) save_ext = "docx";
  } else {
    save_ext = "docx";
    char *conv = NULL;
    if (!strcmp(ext, "doc")) kind = _("Документ Word 97–2003");
    else if (strcmp(ext, "rtf")) kind = _("Документ OpenDocument");
    else kind = _("Документ RTF");
    if (!strcmp(ext, "doc") && od_soffice()) conv = od_convert(path, "docx", NULL);
    if (conv) {
      ok = wdocx_read(d, conv, error);
      g_free(conv);
    } else if (!strcmp(ext, "doc")) ok = wdoc_read(d, path, error);
    else if (strcmp(ext, "rtf")) ok = wodt_read(d, path, !strcmp(ext, "fodt"), error);
    else ok = wrtf_read(d, path, error);
  }
  g_free(fext);
  if (!ok) {
    OdDoc tmp = {0};
    tmp.priv = d;
    d->loading = FALSE;
    doc_free(&tmp);
    if (error && !*error) g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Не удалось прочитать документ"));
    return NULL;
  }
  if (!d->styles || !g_hash_table_size(d->styles) || !ws_get(d, ws_default_para(d))) ws_ensure_builtin(d, "Normal");

  d->pctx = pango_font_map_create_context(d->fmap ? d->fmap : pango_cairo_font_map_get_default());
  cairo_font_options_t *fo = cairo_font_options_create();
  cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
  cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
  cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
  pango_cairo_context_set_font_options(d->pctx, fo);
  cairo_font_options_destroy(fo);
  pango_cairo_context_set_resolution(d->pctx, 96);
  pango_context_set_round_glyph_positions(d->pctx, FALSE);
  wd_each_buffer(d, ensure_labels);
  wl_renumber(d);
  wn_renumber(d);
  for (guint i = 0; i < d->notes->len; i++) { WNote *n = d->notes->pdata[i]; n->in_file = n->placed; }
  d->loading = FALSE;

  OdDoc *od = od_doc_new(&ops, path, kind, OD_CAP_EDIT | OD_CAP_ZOOM | OD_CAP_FIND | OD_CAP_PAGES);
  od->priv = d;
  od->save_ext = save_ext;
  if (save_ext) od->save_note = d->save_note = wd_lost_text(d);
  if (g_getenv("OD_WORD_TIME") && d->save_note) g_printerr("word: save note: %s\n", d->save_note);
  d->od = od;
  od->view = g_object_ref_sink(wv_new(d));
  wu_init(d);
  od->ai = &wai_ops;
  od->edit_bar = g_object_ref_sink(web_new(d));
  GtkTextIter start;
  gtk_text_buffer_get_start_iter(d->buf, &start);
  gtk_text_buffer_place_cursor(d->buf, &start);
  wv_queue_status(d);
  if (g_getenv("OD_WORD_SCROLL")) g_timeout_add(600, debug_scroll, d);
  if (g_getenv("OD_WORD_SCRIPT")) {
    Script *sc = g_new0(Script, 1);
    sc->d = d;
    sc->cmds = g_strsplit(g_getenv("OD_WORD_SCRIPT"), ";;", -1);
    d->script_id = g_timeout_add(g_getenv("OD_WORD_STEP") ? atoi(g_getenv("OD_WORD_STEP")) : 60, script_step, sc);
  }
  if (g_getenv("OD_WORD_TIME"))
    g_printerr("word: opened %s in %.1f ms\n", path, (g_get_monotonic_time() - t0) / 1000.0);
  return od;
}

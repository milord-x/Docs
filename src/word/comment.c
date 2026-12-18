#include "word.h"
#include "ui.h"
#include <string.h>
#include <stdlib.h>

#define NS14 "http://schemas.microsoft.com/office/word/2010/wordml"
#define NS15 "http://schemas.microsoft.com/office/word/2012/wordml"
#define NSW "http://schemas.openxmlformats.org/wordprocessingml/2006/main"

static void comment_free(gpointer p) {
  WComment *c = p;
  g_free(c->author); g_free(c->initials); g_free(c->date); g_free(c->para); g_free(c->parent_para); g_free(c->xml); g_free(c->text);
  for (int i = 0; i < 3; i++) if (c->obj[i]) wo_unref(c->obj[i]);
  g_free(c);
}

void wc_free(WDoc *d) {
  if (d->comments) g_ptr_array_unref(d->comments);
  d->comments = NULL;
  g_clear_pointer(&d->cm_path, g_free);
  g_clear_pointer(&d->cm_root, g_free);
  g_clear_pointer(&d->cmx_path, g_free);
}

static WComment *by_id(WDoc *d, int id) {
  for (guint i = 0; d->comments && i < d->comments->len; i++) { WComment *c = d->comments->pdata[i]; if (c->id == id) return c; }
  return NULL;
}

static WComment *by_para(WDoc *d, const char *para) {
  for (guint i = 0; para && i < d->comments->len; i++) { WComment *c = d->comments->pdata[i]; if (!g_strcmp0(c->para, para)) return c; }
  return NULL;
}

static WComment *comment_new(WDoc *d) {
  WComment *c = g_new0(WComment, 1);
  if (!d->comments) d->comments = g_ptr_array_new_with_free_func(comment_free);
  g_ptr_array_add(d->comments, c);
  return c;
}

void wc_read(WDoc *d, GBytes *com, GBytes *ext, const char *root) {
  xmlDocPtr x = com ? od_xml_parse(com) : NULL;
  if (!x) return;
  g_free(d->cm_root);
  d->cm_root = g_strdup(root);
  OD_XML_FOREACH(k, xmlDocGetRootElement(x)) {
    if (!od_xml_is(k, "comment")) continue;
    char *id = od_xml_attr(k, "id");
    if (!id || by_id(d, atoi(id))) { g_free(id); continue; }
    WComment *c = comment_new(d);
    c->id = atoi(id);
    g_free(id);
    c->author = od_xml_attr(k, "author");
    c->initials = od_xml_attr(k, "initials");
    c->date = od_xml_attr(k, "date");
    c->xml = wx_dump(k);
    c->in_file = TRUE;
    GString *t = g_string_new(NULL);
    OD_XML_FOREACH(p, k) {
      char *s = od_xml_text(p);
      if (t->len) g_string_append_c(t, '\n');
      g_string_append(t, s ? s : "");
      g_free(s);
      if (od_xml_is(p, "p")) { g_free(c->para); c->para = od_xml_attr(p, "paraId"); }
    }
    c->text = g_string_free(t, FALSE);
  }
  xmlFreeDoc(x);
  x = ext ? od_xml_parse(ext) : NULL;
  if (x) {
    OD_XML_FOREACH(k, xmlDocGetRootElement(x)) {
      char *para = od_xml_attr(k, "paraId"), *up = od_xml_attr(k, "paraIdParent"), *done = od_xml_attr(k, "done");
      WComment *c = by_para(d, para);
      if (c) {
        c->done = done && (!strcmp(done, "1") || !strcmp(done, "true"));
        g_free(c->parent_para);
        c->parent_para = up && g_strcmp0(up, para) ? g_strdup(up) : NULL;
      }
      g_free(para); g_free(up); g_free(done);
    }
    xmlFreeDoc(x);
  }
}

void wc_mark(WObj *o, xmlNodePtr n) {
  static const char *const els[] = {"commentRangeStart", "commentRangeEnd", "commentReference"};
  for (int i = 0; i < 3; i++) {
    xmlNodePtr k = od_xml_is(n, els[i]) ? n : i == 2 && od_xml_is(n, "r") ? od_xml_child(n, els[i]) : NULL;
    char *id = k ? od_xml_attr(k, "id") : NULL;
    if (id) { o->comment = i + 1; o->comment_id = atoi(id); }
    g_free(id);
  }
}

void wc_placed(WDoc *d, WObj *o) {
  WComment *c = by_id(d, o->comment_id);
  if (!c || c->obj[o->comment - 1] == o) return;
  if (c->obj[o->comment - 1]) wo_unref(c->obj[o->comment - 1]);
  c->obj[o->comment - 1] = wo_ref(o);
}

void wc_copied(WDoc *d, WObj *o) {
  WComment *c = by_id(d, o->comment_id);
  GtkTextIter it;
  if (c && !wo_where(c->obj[o->comment - 1], NULL, &it)) return;
  o->comment = 0;
  g_clear_pointer(&o->xml, g_free);
}

static gboolean place_of(WDoc *d, WComment *c, int k, WFlow **f, int *off) {
  GtkTextBuffer *b;
  GtkTextIter it;
  if (!wo_where(c->obj[k], &b, &it)) return FALSE;
  *f = wf_of(b);
  *off = gtk_text_iter_get_offset(&it);
  return *f != NULL;
}

static gboolean alive(WDoc *d, WComment *c) {
  WFlow *f;
  int off;
  return place_of(d, c, 2, &f, &off) && wu_live(d, f);
}

static gboolean loose(WComment *c) { return c->in_file && !c->obj[2]; }

gboolean wc_orphan(WDoc *d, WObj *o) {
  WComment *c = by_id(d, o->comment_id);
  if (!c) return FALSE;
  if (!alive(d, c)) return TRUE;
  WFlow *f;
  int off;
  return o->comment < 3 && !place_of(d, c, o->comment == 1 ? 1 : 0, &f, &off);
}

static WComment *top_of(WDoc *d, WComment *c) {
  for (int i = 0; i < 50 && c->parent_para; i++) { WComment *p = by_para(d, c->parent_para); if (!p) break; c = p; }
  return c;
}

gboolean wc_any(WDoc *d) {
  for (guint i = 0; d->comments && i < d->comments->len; i++) if (alive(d, d->comments->pdata[i])) return TRUE;
  return FALSE;
}

static gboolean range_of(WDoc *d, WComment *c, WFlow **f, int *a, int *z) {
  WFlow *fs;
  int s;
  if (!place_of(d, c, 2, f, z)) return FALSE;
  *a = *z;
  if (place_of(d, c, 0, &fs, &s) && fs == *f && s < *z) *a = s;
  return TRUE;
}

void wc_each(WDoc *d, WCommentFn fn, gpointer data) {
  for (guint i = 0; d->comments && i < d->comments->len; i++) {
    WComment *c = d->comments->pdata[i];
    WFlow *f;
    int a, z;
    if (top_of(d, c) == c && range_of(d, c, &f, &a, &z)) fn(d, c, f, a, z, data);
  }
}

static char *now(void) {
  GDateTime *t = g_date_time_new_now_local();
  char *r = g_date_time_format(t, "%Y-%m-%dT%H:%M:%SZ");
  g_date_time_unref(t);
  return r;
}

static char *new_para(WDoc *d) {
  for (;;) {
    char *p = g_strdup_printf("%08X", g_random_int_range(0x10000000, 0x7fffffff));
    if (!by_para(d, p)) return p;
    g_free(p);
  }
}

static void insert_raw(WDoc *d, GtkTextBuffer *b, int off, WComment *c, int k) {
  WObj *o = wo_new(WO_RAW);
  o->xml = k < 2 ? g_strdup_printf("<w:commentRange%s w:id=\"%d\"/>", k ? "End" : "Start", c->id) : g_strdup_printf("<w:r><w:commentReference w:id=\"%d\"/></w:r>", c->id);
  o->comment = k + 1;
  o->comment_id = c->id;
  GtkTextIter s, e;
  gtk_text_buffer_get_iter_at_offset(b, &s, off);
  GSList *tags = gtk_text_iter_get_tags(&s);
  d->internal = TRUE;
  wo_insert(d, b, &s, o);
  gtk_text_buffer_get_iter_at_offset(b, &s, off);
  gtk_text_buffer_get_iter_at_offset(b, &e, off + 1);
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (t && WK_IS_PARA(t->kind) && t->kind != WK_PB && t->kind != WK_BLOCK) gtk_text_buffer_apply_tag(b, l->data, &s, &e);
  }
  d->internal = FALSE;
  g_slist_free(tags);
  wo_unref(o);
}

static WComment *make(WDoc *d, const char *text) {
  int id = -1;
  for (guint i = 0; d->comments && i < d->comments->len; i++) id = MAX(id, ((WComment *)d->comments->pdata[i])->id);
  WComment *c = comment_new(d);
  c->id = id + 1;
  c->author = wr_author();
  c->initials = wr_initials(c->author);
  c->date = now();
  c->text = g_strdup(text);
  c->para = new_para(d);
  return c;
}

gboolean wc_can_add(WDoc *d) {
  if (!we_can(d) || d->osel) return FALSE;
  WFlow *f = d->act;
  GtkTextIter it;
  for (WFlow *up; (up = wf_parent(f, &it)); ) f = up;
  return f == d->body && !d->act->shape_obj;
}

static int fit(GtkTextBuffer *b, int off) {
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(b, &it, off);
  WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
  return off + (o && o->type == WO_LABEL);
}

void wc_add_at(WDoc *d, WFlow *f, int a, int z, const char *text) {
  WComment *c = make(d, text);
  GtkTextBuffer *b = f->b;
  wu_begin(d);
  wu_attach(d, b);
  a = fit(b, a);
  z = MAX(a, MIN(fit(b, z), gtk_text_buffer_get_char_count(b) - 1));
  d->rev_raw++;
  insert_raw(d, b, z, c, 1);
  insert_raw(d, b, z + 1, c, 2);
  insert_raw(d, b, a, c, 0);
  d->rev_raw--;
  wu_end(d);
}

static void reply(WDoc *d, WComment *to, const char *text) {
  WFlow *f;
  int a, z;
  if (!range_of(d, to, &f, &a, &z)) return;
  if (!to->para) to->para = new_para(d);
  wc_add_at(d, f, a, z, text);
  ((WComment *)d->comments->pdata[d->comments->len - 1])->parent_para = g_strdup(to->para);
  d->cm_dirty = TRUE;
}

static void drop(WDoc *d, WComment *top) {
  wu_begin(d);
  for (guint i = 0; i < d->comments->len; i++) {
    WComment *c = d->comments->pdata[i];
    if (top_of(d, c) != top) continue;
    for (int k = 0; k < 3; k++) {
      GtkTextBuffer *b;
      GtkTextIter s, e;
      if (!wo_where(c->obj[k], &b, &s)) continue;
      wu_attach(d, b);
      e = s;
      gtk_text_iter_forward_char(&e);
      gtk_text_buffer_delete(b, &s, &e);
    }
  }
  wu_end(d);
}

static void set_done(WDoc *d, WComment *top, gboolean done) {
  top->done = done;
  if (!top->para) top->para = new_para(d);
  d->cm_dirty = TRUE;
  od_doc_set_modified(d->od, TRUE);
  if (d->view) gtk_widget_queue_draw(d->view);
}

static void put_esc(GString *s, const char *t) {
  char *e = g_markup_escape_text(t ? t : "", -1);
  g_string_append(s, e);
  g_free(e);
}

static void put_comment(GString *s, WComment *c) {
  if (c->xml) {
    const char *p = c->xml, *last = NULL, *end;
    while ((p = strstr(p, "<w:p"))) { if (strchr(" />", p[4])) last = p; p += 4; }
    end = last ? strchr(last, '>') : NULL;
    char *head = end ? g_strndup(last, end - last) : NULL;
    if (c->para && head && !strstr(head, "paraId=")) {
      g_string_append_len(s, c->xml, last + 4 - c->xml);
      g_string_append_printf(s, " w14:paraId=\"%s\"%s", c->para, last + 4);
    } else g_string_append(s, c->xml);
    g_free(head);
    return;
  }
  g_string_append_printf(s, "<w:comment w:id=\"%d\" w:author=\"", c->id);
  put_esc(s, c->author);
  g_string_append_printf(s, "\" w:date=\"%s\" w:initials=\"", c->date);
  put_esc(s, c->initials);
  g_string_append(s, "\">");
  char **l = g_strsplit(c->text, "\n", -1);
  int n = (int)g_strv_length(l);
  for (int i = 0; i < MAX(1, n); i++) {
    if (i >= n - 1) g_string_append_printf(s, "<w:p w14:paraId=\"%s\">", c->para); else g_string_append(s, "<w:p>");
    if (!i) g_string_append(s, "<w:r><w:annotationRef/></w:r>");
    g_string_append(s, "<w:r><w:t xml:space=\"preserve\">");
    put_esc(s, n ? l[i] : "");
    g_string_append(s, "</w:t></w:r></w:p>");
  }
  g_strfreev(l);
  g_string_append(s, "</w:comment>");
}

static void with_ns(GString *s, const char *pre, const char *uri) {
  char key[32];
  g_snprintf(key, sizeof key, "xmlns:%s=", pre);
  char *gt = strchr(s->str, '>'), *at = strstr(s->str, key);
  if (gt && (!at || at > gt)) { char *x = g_strdup_printf(" %s\"%s\"", key, uri); g_string_insert(s, gt - s->str - (gt[-1] == '/'), x); g_free(x); }
}

gboolean wc_write(WDoc *d, GString **com, GString **ext) {
  gboolean change = d->cm_dirty, threads = FALSE;
  for (guint i = 0; d->comments && i < d->comments->len; i++) { WComment *c = d->comments->pdata[i]; if (!loose(c) && alive(d, c) != c->in_file) change = TRUE; }
  if (!change) return FALSE;
  GString *s = g_string_new(d->cm_root ? d->cm_root : "<w:comments xmlns:w=\"" NSW "\">");
  if (s->len > 2 && s->str[s->len - 2] == '/') g_string_erase(s, s->len - 2, 1);
  with_ns(s, "w14", NS14);
  if (!strstr(s->str, "Ignorable=")) {
    with_ns(s, "mc", "http://schemas.openxmlformats.org/markup-compatibility/2006");
    char *gt = strchr(s->str, '>');
    g_string_insert(s, gt - s->str, " mc:Ignorable=\"w14\"");
  }
  GString *x = g_string_new("<w15:commentsEx xmlns:w15=\"" NS15 "\">");
  for (guint i = 0; i < d->comments->len; i++) {
    WComment *c = d->comments->pdata[i], *up = c->parent_para ? by_para(d, c->parent_para) : NULL;
    if (!alive(d, c) && !loose(c)) continue;
    put_comment(s, c);
    if (!c->para) continue;
    g_string_append_printf(x, "<w15:commentEx w15:paraId=\"%s\"", c->para);
    if (up && alive(d, up)) g_string_append_printf(x, " w15:paraIdParent=\"%s\"", c->parent_para);
    g_string_append_printf(x, " w15:done=\"%d\"/>", c->done);
    threads |= c->done || up;
  }
  g_string_append(s, "</w:comments>");
  g_string_append(x, "</w15:commentsEx>");
  *com = s;
  *ext = threads || d->cmx_path ? x : NULL;
  if (!*ext) g_string_free(x, TRUE);
  return TRUE;
}

void wc_saved(WDoc *d) {
  d->cm_dirty = FALSE;
  for (guint i = 0; d->comments && i < d->comments->len; i++) { WComment *c = d->comments->pdata[i]; c->in_file = alive(d, c) || loose(c); }
}

static char *ask(WDoc *d, const char *title) {
  GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL), *tv = gtk_text_view_new();
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(tv), FALSE);
  gtk_style_context_add_class(gtk_widget_get_style_context(tv), "od-text");
  g_object_set(tv, "left-margin", 10, "right-margin", 10, "top-margin", 8, "bottom-margin", 8, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
  gtk_widget_set_size_request(sw, 380, 120);
  gtk_container_add(GTK_CONTAINER(sw), tv);
  gtk_widget_show_all(sw);
  GtkTextBuffer *b = g_object_ref(gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv)));
  const char *labels[] = {_("Сохранить"), _("Отмена")};
  gtk_widget_grab_focus(tv);
  int r = od_dialog(d->view, title, sw, labels, 2);
  GtkTextIter s, e;
  gtk_text_buffer_get_bounds(b, &s, &e);
  char *t = r == 0 ? g_strstrip(gtk_text_buffer_get_text(b, &s, &e, FALSE)) : NULL;
  g_object_unref(b);
  if (t && !*t) g_clear_pointer(&t, g_free);
  return t;
}

void wc_add(WDoc *d) {
  if (!wc_can_add(d)) return;
  WFlow *f = d->act;
  GtkTextIter s, e;
  if (!gtk_text_buffer_get_selection_bounds(f->b, &s, &e)) {
    gtk_text_buffer_get_iter_at_mark(f->b, &s, gtk_text_buffer_get_insert(f->b));
    e = s;
    if (gtk_text_iter_inside_word(&s) || gtk_text_iter_ends_word(&s)) {
      if (!gtk_text_iter_starts_word(&s)) gtk_text_iter_backward_word_start(&s);
      if (!gtk_text_iter_ends_word(&e)) gtk_text_iter_forward_word_end(&e);
    }
  }
  int a = gtk_text_iter_get_offset(&s), z = gtk_text_iter_get_offset(&e);
  char *t = ask(d, _("Новый комментарий"));
  if (t && d->view && wu_live(d, f)) {
    d->csel.t = NULL;
    wc_add_at(d, f, a, z, t);
    web_sync(d);
  }
  g_free(t);
  if (d->view) gtk_widget_grab_focus(d->view);
}

typedef struct { WDoc *d; int id, op; } Cmd;

static gboolean run_cmd(gpointer p) {
  Cmd *q = p;
  WDoc *d = q->d;
  WComment *c = d->view ? by_id(d, q->id) : NULL;
  if (c && d->editing) {
    if (q->op == 0) { char *t = ask(d, _("Ответ")); if (t && d->view) reply(d, c, t); g_free(t); }
    else if (q->op == 1) set_done(d, c, !c->done);
    else drop(d, c);
    if (d->view) { web_sync(d); gtk_widget_grab_focus(d->view); }
  }
  return G_SOURCE_REMOVE;
}

static void on_cmd(GtkWidget *w, Cmd *q) {
  g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, run_cmd, g_memdup2(q, sizeof *q), g_free);
}

static void cmd_row(GtkWidget *pop, WDoc *d, WComment *c, const char *icon, const char *label, int op) {
  Cmd *q = g_new0(Cmd, 1);
  *q = (Cmd){d, c->id, op};
  GtkWidget *r = od_menu_row_new(icon, label, NULL);
  g_object_set_data_full(G_OBJECT(r), "od-cmd", q, g_free);
  od_popover_add_row(pop, r, G_CALLBACK(on_cmd), q);
}

void wc_fill(WDoc *d, GtkWidget *pop, WComment *top) {
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10), *sw = gtk_scrolled_window_new(NULL, NULL);
  g_object_set(box, "margin", 12, NULL);
  for (guint i = 0; i < d->comments->len; i++) {
    WComment *c = d->comments->pdata[i];
    if (top_of(d, c) != top || !alive(d, c)) continue;
    char *date = wd_date(c->date), *m = g_markup_printf_escaped("<b>%s</b>  <span size=\"small\" alpha=\"60%%\">%s</span>", c->author ? c->author : "", date ? date : "");
    GtkWidget *h = gtk_label_new(NULL), *t = gtk_label_new(c->text);
    gtk_label_set_markup(GTK_LABEL(h), m);
    gtk_label_set_line_wrap(GTK_LABEL(t), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(t), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_selectable(GTK_LABEL(t), TRUE);
    gtk_widget_set_can_focus(t, FALSE);
    gtk_label_set_xalign(GTK_LABEL(h), 0);
    gtk_label_set_xalign(GTK_LABEL(t), 0);
    gtk_label_set_width_chars(GTK_LABEL(t), 36);
    gtk_label_set_max_width_chars(GTK_LABEL(t), 44);
    gtk_label_set_ellipsize(GTK_LABEL(h), PANGO_ELLIPSIZE_END);
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    if (c != top) gtk_widget_set_margin_start(v, 16);
    gtk_box_pack_start(GTK_BOX(v), h, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), t, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), v, FALSE, FALSE, 0);
    g_free(date);
    g_free(m);
  }
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 320);
  gtk_container_add(GTK_CONTAINER(sw), box);
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), sw, FALSE, FALSE, 0);
  if (!d->editing) return;
  od_popover_add_separator(pop);
  cmd_row(pop, d, top, "message-circle", _("Ответить"), 0);
  cmd_row(pop, d, top, "check", top->done ? _("Открыть снова") : _("Отметить решённым"), 1);
  cmd_row(pop, d, top, "trash", _("Удалить комментарий"), 2);
}

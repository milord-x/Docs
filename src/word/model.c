#include "word.h"
#include <string.h>

WObj *wo_new(WObjType t) {
  WObj *o = g_new0(WObj, 1);
  o->ref = 1;
  o->type = t;
  return o;
}

WObj *wo_ref(WObj *o) { if (o) o->ref++; return o; }

static void shape_free(gpointer p) {
  WShape *s = p;
  if (s->img) g_bytes_unref(s->img);
  wf_free(s->flow);
  g_free(s);
}

GPtrArray *wo_shapes(WObj *o) {
  if (!o->shapes) o->shapes = g_ptr_array_new_with_free_func(shape_free);
  return o->shapes;
}

void wo_unref(WObj *o) {
  if (!o || --o->ref > 0) return;
  g_free(o->xml);
  if (o->img) g_bytes_unref(o->img);
  g_free(o->img_ext);
  if (o->chart) od_chart_free(o->chart);
  if (o->chart_xml) g_bytes_unref(o->chart_xml);
  if (o->shapes) g_ptr_array_unref(o->shapes);
  if (o->table) wtab_free(o->table);
  g_free(o->text);
  g_free(o);
}

static void copy_text(WFlow *to, WFlow *from) {
  GtkTextIter a, b, e;
  gtk_text_buffer_get_bounds(from->b, &a, &b);
  int n = gtk_text_iter_get_offset(&b);
  for (int i = 0; i < n;) {
    gtk_text_buffer_get_iter_at_offset(from->b, &a, i);
    GtkTextChildAnchor *an = gtk_text_iter_get_child_anchor(&a);
    b = a;
    gtk_text_buffer_get_end_iter(to->b, &e);
    if (an) {
      gtk_text_iter_forward_char(&b);
      int off = gtk_text_iter_get_offset(&e);
      WObj *c = wo_copy(to->d, wo_of(an));
      if (c) { wo_insert(to->d, to->b, &e, c); wo_unref(c); }
      else gtk_text_buffer_insert(to->b, &e, " ", 1);
      GSList *tags = gtk_text_iter_get_tags(&a);
      GtkTextIter s, z;
      gtk_text_buffer_get_iter_at_offset(to->b, &s, off);
      gtk_text_buffer_get_iter_at_offset(to->b, &z, off + 1);
      for (GSList *l = tags; l; l = l->next) gtk_text_buffer_apply_tag(to->b, l->data, &s, &z);
      g_slist_free(tags);
    } else {
      while (!gtk_text_iter_is_end(&b) && !gtk_text_iter_get_child_anchor(&b)) gtk_text_iter_forward_char(&b);
      gtk_text_buffer_insert_range(to->b, &e, &a, &b);
    }
    i = gtk_text_iter_get_offset(&b);
  }
}

void wf_copy_text(WFlow *to, WFlow *from) { copy_text(to, from); }

WObj *wo_copy(WDoc *d, WObj *o) {
  if (!o) return NULL;
  WObj *n = wo_new(o->type);
  n->part = o->part;
  n->xml = g_strdup(o->xml);
  n->text = g_strdup(o->text);
  n->img = o->img ? g_bytes_ref(o->img) : NULL;
  n->img_ext = g_strdup(o->img_ext);
  n->g = o->g;
  memcpy(n->dist, o->dist, sizeof n->dist);
  memcpy(n->crop, o->crop, sizeof n->crop);
  n->floating = o->floating; n->behind = o->behind;
  n->lab_jc = o->lab_jc; n->lvl = o->lvl;
  n->block = o->block; n->mark = o->mark; n->note_mark = o->note_mark;
  n->comment = o->comment; n->comment_id = o->comment_id;
  n->in_run = o->in_run; n->pb_kind = o->pb_kind; n->field = o->field;
  for (guint i = 0; o->shapes && i < o->shapes->len; i++) {
    WShape *s = o->shapes->pdata[i], *c = g_memdup2(s, sizeof *s);
    if (s->img) g_bytes_ref(s->img);
    if (s->flow) { c->flow = wf_new(d, d->build_part); copy_text(c->flow, s->flow); c->flow->shape_obj = n; }
    g_ptr_array_add(wo_shapes(n), c);
  }
  if (o->chart && o->chart_xml) {
    n->chart_xml = g_bytes_ref(o->chart_xml);
    n->chart = wo_chart(d, n->chart_xml);
  }
  if (o->table) { n->table = wtab_copy(d, o->table); n->table->obj = n; }
  if (o->note) {
    n->note = wn_new(d, o->note->end);
    copy_text(n->note->flow, o->note->flow);
    g_free(n->xml);
    n->xml = NULL;
  }
  return n;
}

OdChart *wo_chart(WDoc *d, GBytes *xml) {
  OdChartTheme th;
  memset(&th, 0, sizeof th);
  GdkRGBA *dst[] = {&th.dk1, &th.lt1, &th.dk2, &th.lt2, &th.accent[0], &th.accent[1], &th.accent[2], &th.accent[3], &th.accent[4], &th.accent[5]};
  gboolean all = TRUE;
  for (int i = 0; i < 10; i++) {
    char hex[16];
    g_snprintf(hex, sizeof hex, "#%s", d->theme_col[i] ? d->theme_col[i] : "");
    if (!d->theme_col[i] || !gdk_rgba_parse(dst[i], hex)) all = FALSE;
  }
  th.major_font = d->theme_major;
  th.minor_font = d->theme_minor;
  return od_chart_parse(xml, all ? &th : NULL, NULL);
}

WObj *wo_of(GtkTextChildAnchor *a) { return a ? g_object_get_data(G_OBJECT(a), "od-wobj") : NULL; }

gboolean wo_drawn(WObj *o) { return o && (o->img || o->chart || o->shapes) && (o->type == WO_IMAGE || o->type == WO_RAW); }

gboolean wo_invisible(WObj *o) {
  return (o->type == WO_RAW && !(o->text && *o->text)) || o->type == WO_PB || (o->type == WO_IMAGE && o->floating) ||
         (o->type == WO_BLOCKRAW && !o->table);
}

gboolean wo_where(WObj *o, GtkTextBuffer **b, GtkTextIter *it) {
  if (!o || !o->anchor || gtk_text_child_anchor_get_deleted(o->anchor)) return FALSE;
  GtkTextBuffer *buf = g_object_get_data(G_OBJECT(o->anchor), "od-buf");
  gtk_text_buffer_get_iter_at_child_anchor(buf, it, o->anchor);
  if (b) *b = buf;
  return TRUE;
}

GtkTextChildAnchor *wo_insert(WDoc *d, GtkTextBuffer *b, GtkTextIter *at, WObj *o) {
  GtkTextChildAnchor *a = gtk_text_child_anchor_new();
  g_object_set_data_full(G_OBJECT(a), "od-wobj", wo_ref(o), (GDestroyNotify)wo_unref);
  g_object_set_data(G_OBJECT(a), "od-buf", b);
  if (o->anchor) g_object_remove_weak_pointer(G_OBJECT(o->anchor), (gpointer *)&o->anchor);
  o->anchor = a;
  if (o->table) o->table->obj = o;
  if (o->comment) wc_placed(d, o);
  g_object_add_weak_pointer(G_OBJECT(a), (gpointer *)&o->anchor);
  int off = gtk_text_iter_get_offset(at);
  gtk_text_buffer_insert_child_anchor(b, at, a);
  if (wo_invisible(o)) {
    GtkTextIter s, e;
    gtk_text_buffer_get_iter_at_offset(b, &s, off);
    gtk_text_buffer_get_iter_at_offset(b, &e, off + 1);
    gtk_text_buffer_apply_tag(b, wt_simple(d, WK_INVIS), &s, &e);
    gtk_text_buffer_get_iter_at_offset(b, at, off + 1);
  }
  g_object_unref(a);
  return a;
}

static void patch_attr(GString *s, gsize from, const char *el, const char *attr, long v, gboolean all) {
  char open[64], key[32];
  g_snprintf(open, sizeof open, "<%s", el);
  g_snprintf(key, sizeof key, " %s=\"", attr);
  gsize at = from;
  while (TRUE) {
    char *p = strstr(s->str + at, open);
    if (!p) return;
    char *e = strchr(p, '>'), *k = strstr(p, key);
    at = p - s->str + 1;
    if (!strchr(" />", p[strlen(open)]) || !k || (e && k > e)) continue;
    k += strlen(key);
    gsize pos = k - s->str;
    g_string_erase(s, pos, strcspn(k, "\""));
    char num[24];
    g_snprintf(num, sizeof num, "%ld", v);
    g_string_insert(s, pos, num);
    if (!all) return;
  }
}

static void patch_pos(GString *s, const char *el, const char *rel, int off) {
  char open[40], close[40];
  g_snprintf(open, sizeof open, "<%s", el);
  g_snprintf(close, sizeof close, "</%s>", el);
  char *p = strstr(s->str, open), *e = p ? strstr(p, close) : NULL;
  if (!e) return;
  gsize pos = p - s->str;
  g_string_erase(s, pos, e + strlen(close) - p);
  char *n = g_strdup_printf("<%s relativeFrom=\"%s\"><wp:posOffset>%d</wp:posOffset></%s>", el, rel, off, el);
  g_string_insert(s, pos, n);
  g_free(n);
}

void wo_set_geom(WObj *o, const WGeom *g) {
  static const char *rh[] = {"column", "margin", "page", "column", "column"};
  static const char *rv[] = {"paragraph", "margin", "page", "paragraph", "line"};
  if (o->xml) {
    GString *s = g_string_new(o->xml);
    if (g->cx != o->g.cx || g->cy != o->g.cy) {
      patch_attr(s, 0, "wp:extent", "cx", g->cx, FALSE);
      patch_attr(s, 0, "wp:extent", "cy", g->cy, FALSE);
      char *x = strstr(s->str, "<a:xfrm");
      if (x) {
        gsize at = x - s->str;
        patch_attr(s, at, "a:ext", "cx", g->cx, FALSE);
        patch_attr(s, at, "a:ext", "cy", g->cy, FALSE);
      }
    }
    if (g->fx != o->g.fx || g->rel_h != o->g.rel_h || g->al_h != o->g.al_h) patch_pos(s, "wp:positionH", rh[(int)g->rel_h], g->fx);
    if (g->fy != o->g.fy || g->rel_v != o->g.rel_v || g->al_v != o->g.al_v) patch_pos(s, "wp:positionV", rv[(int)g->rel_v], g->fy);
    g_free(o->xml);
    o->xml = g_string_free(s, FALSE);
  }
  o->g = *g;
}

char *wx_dump(xmlNodePtr n) {
  if (!n) return NULL;
  xmlBufferPtr buf = xmlBufferCreate();
  xmlNodeDump(buf, n->doc, n, 0, 0);
  char *r = g_strndup((const char *)xmlBufferContent(buf), xmlBufferLength(buf));
  xmlBufferFree(buf);
  return r;
}

void wd_hints(WDoc *d, GString *xml, gboolean save) {
  for (gsize at = 0;;) {
    const char *m = strstr(xml->str + at, "<w:showingPlcHdr"), *p = m, *pr = NULL;
    if (!m) return;
    at = m - xml->str + 16;
    for (const char *q = m; q > xml->str && !pr; q--) if (g_str_has_prefix(q, "<w:sdtPr")) pr = q;
    const char *id = pr ? strstr(pr, "<w:id ") : NULL, *body = strstr(m, "<w:sdtContent");
    if (!id || !body || id > body || !(id = strstr(id, "w:val=\""))) continue;
    char *key = g_strndup(id + 7, strcspn(id + 7, "\""));
    GString *t = g_string_new(NULL);
    int depth = 0;
    for (p = body; (p = strchr(p, '<')); p++) {
      if (g_str_has_prefix(p, "<w:sdtContent>") || g_str_has_prefix(p, "<w:sdtContent ")) depth++;
      else if (g_str_has_prefix(p, "</w:sdtContent>") && !--depth) break;
      else if (g_str_has_prefix(p, "<w:t>") || g_str_has_prefix(p, "<w:t ")) {
        const char *a = strchr(p, '>'), *z = a ? strchr(a, '<') : NULL;
        if (z && a[-1] != '/') g_string_append_len(t, a + 1, z - a - 1);
      }
    }
    if (!save) {
      if (!d->hints) d->hints = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
      g_hash_table_insert(d->hints, key, g_string_free(t, FALSE));
      continue;
    }
    const char *old = d->hints ? g_hash_table_lookup(d->hints, key) : NULL;
    if (old && strcmp(old, t->str)) {
      gsize from = m - xml->str;
      const char *z = strchr(m, '>');
      if (z && z[-1] == '/') { g_string_erase(xml, from, z + 1 - m); at = from; }
    }
    g_free(key);
    g_string_free(t, TRUE);
  }
}

typedef struct { int s, e; GtkTextTag *t; } Range;

void wb_init(WBuild *wb, WDoc *d, GtkTextBuffer *b) {
  memset(wb, 0, sizeof *wb);
  wb->d = d;
  wb->b = b;
  wb->offset = wb->para_start = wb->start = gtk_text_buffer_get_char_count(b);
  wb->ranges = g_array_new(FALSE, FALSE, sizeof(Range));
  wb->last = g_hash_table_new(NULL, NULL);
}

int wb_offset(WBuild *wb) { return wb->offset; }

static void add_range(WBuild *wb, int s, int e, GtkTextTag *t) {
  if (!t || s >= e) return;
  int idx = GPOINTER_TO_INT(g_hash_table_lookup(wb->last, t));
  if (idx) {
    Range *r = &g_array_index(wb->ranges, Range, idx - 1);
    if (r->e == s) { r->e = e; return; }
  }
  Range r = {s, e, t};
  g_array_append_val(wb->ranges, r);
  g_hash_table_insert(wb->last, t, GINT_TO_POINTER(wb->ranges->len));
}

static void sep(WBuild *wb) {
  if (!wb->need_sep) return;
  wb->need_sep = FALSE;
  GtkTextIter end;
  gtk_text_buffer_get_end_iter(wb->b, &end);
  gtk_text_buffer_insert(wb->b, &end, "\xe2\x80\xa9", 3);
  wb->offset++;
  for (int i = 0; i < 2; i++) add_range(wb, wb->offset - 1, wb->offset, wb->rev[i]);
}

void wb_text(WBuild *wb, const char *text, int len, GtkTextTag **tags, int n) {
  if (len < 0) len = strlen(text);
  if (!len) return;
  char *fixed = NULL;
  if (!g_utf8_validate(text, len, NULL)) { text = fixed = g_utf8_make_valid(text, len); len = strlen(text); }
  sep(wb);
  GtkTextIter end;
  gtk_text_buffer_get_end_iter(wb->b, &end);
  gtk_text_buffer_insert(wb->b, &end, text, len);
  int nc = g_utf8_strlen(text, len);
  for (int i = 0; i < n; i++) add_range(wb, wb->offset, wb->offset + nc, tags[i]);
  wb->offset += nc;
  g_free(fixed);
}

void wb_obj(WBuild *wb, WObj *o, GtkTextTag **tags, int n) {
  o->part = wb->d->build_part;
  sep(wb);
  GtkTextIter end;
  gtk_text_buffer_get_end_iter(wb->b, &end);
  wo_insert(wb->d, wb->b, &end, o);
  for (int i = 0; i < n; i++) add_range(wb, wb->offset, wb->offset + 1, tags[i]);
  wb->offset++;
}

void wb_pagebreak(WBuild *wb, int kind) {
  int from = wb->offset;
  if (wb->offset > wb->para_start && !wb->need_sep) {
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(wb->b, &end);
    gtk_text_buffer_insert(wb->b, &end, "\xe2\x80\xa9", 3);
    wb->offset++;
  }
  wb->need_sep = FALSE;
  WObj *o = wo_new(WO_PB);
  o->pb_kind = kind;
  GtkTextTag *pb = wt_simple(wb->d, WK_PB);
  int s = wb->offset;
  wb_obj(wb, o, NULL, 0);
  wo_unref(o);
  add_range(wb, s, s + 1, pb);
  for (int i = 0; i < 2; i++) add_range(wb, from, s + 1, wb->rev[i]);
  wb->need_sep = TRUE;
}

void wb_para(WBuild *wb, GtkTextTag **ptags, int n, GtkTextTag **mtags, int nm) {
  GtkTextIter end;
  gtk_text_buffer_get_end_iter(wb->b, &end);
  gtk_text_buffer_insert(wb->b, &end, "\n", 1);
  int nl = wb->offset;
  wb->offset++;
  GtkTextTag *pb = wt_simple(wb->d, WK_PB);
  if (wb->need_sep) add_range(wb, nl, nl + 1, pb);
  for (int i = 0; i < nm; i++) add_range(wb, nl, nl + 1, mtags[i]);
  for (int i = 0; i < n; i++) add_range(wb, wb->para_start, wb->offset, ptags[i]);
  for (guint i = 0; i < wb->ranges->len; i++) {
    Range *r = &g_array_index(wb->ranges, Range, i);
    GtkTextIter a, b;
    gtk_text_buffer_get_iter_at_offset(wb->b, &a, r->s);
    gtk_text_buffer_get_iter_at_offset(wb->b, &b, r->e);
    gtk_text_buffer_apply_tag(wb->b, r->t, &a, &b);
  }
  g_array_set_size(wb->ranges, 0);
  g_hash_table_remove_all(wb->last);
  wb->para_start = wb->offset;
  wb->need_sep = FALSE;
}

void wb_done(WBuild *wb) {
  WFlow *f = wf_of(wb->b);
  g_array_unref(wb->ranges);
  g_hash_table_unref(wb->last);
  if (f) wf_seal(f);
}

static void resolve(WDoc *d, WStyle *s, int depth) {
  if (s->resolved) return;
  s->resolved = TRUE;
  WProps e;
  wp_init(&e);
  WStyle *b = s->based ? g_hash_table_lookup(d->styles, s->based) : NULL;
  if (b && b != s && depth < 24) {
    resolve(d, b, depth + 1);
    e = b->eff;
    s->chain = b->chain;
  } else {
    wp_init(&s->chain);
    if (s->type == WS_PARA) e = d->defaults;
  }
  WProps *to[2] = {&e, &s->chain};
  for (int i = 0; i < 2; i++) {
    WProps *p = to[i];
    if (s->own.num_id != WUNSET || s->own.ilvl != WUNSET) wt_num_indent(d, p, s->own.num_id != WUNSET ? s->own.num_id : p->num_id, s->own.ilvl != WUNSET ? s->own.ilvl : p->ilvl);
    wp_merge(p, &s->own);
  }
  s->eff = e;
}

WStyle *ws_get(WDoc *d, const char *id) {
  if (!id || !d->styles) return NULL;
  WStyle *s = g_hash_table_lookup(d->styles, id);
  if (s && !s->resolved) resolve(d, s, 0);
  return s;
}

WStyle *ws_by_name(WDoc *d, const char *name) {
  if (!d->styles) return NULL;
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, d->styles);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    WStyle *s = v;
    if (s->name && !g_ascii_strcasecmp(s->name, name)) return ws_get(d, s->id);
  }
  return NULL;
}

const char *ws_default_para(WDoc *d) {
  if (d->def_pstyle) return d->def_pstyle;
  return "Normal";
}

static WStyle *add_style(WDoc *d, const char *id, const char *name, WStyleType type) {
  WStyle *s = g_new0(WStyle, 1);
  s->id = g_strdup(id);
  s->name = g_strdup(name);
  s->type = type;
  wp_init(&s->own);
  g_hash_table_insert(d->styles, s->id, s);
  return s;
}

WStyle *ws_add(WDoc *d, const char *id, const char *name, WStyleType type) {
  if (!d->styles) d->styles = g_hash_table_new(g_str_hash, g_str_equal);
  return add_style(d, id, name, type);
}

WStyle *ws_ensure_builtin(WDoc *d, const char *kind) {
  static const struct { const char *id, *name; int sz, sb, sa; const char *color; gboolean b; } defs[] = {
    {"Title", "title", 52, 0, 60, NULL, FALSE},
    {"Heading1", "heading 1", 40, 400, 120, NULL, FALSE},
    {"Heading2", "heading 2", 32, 360, 120, NULL, FALSE},
    {"Heading3", "heading 3", 28, 320, 80, "434343", FALSE},
  };
  if (!d->styles) d->styles = g_hash_table_new(g_str_hash, g_str_equal);
  if (!strcmp(kind, "Normal")) {
    WStyle *s = ws_get(d, ws_default_para(d));
    if (s) return s;
    s = add_style(d, ws_default_para(d), "Normal", WS_PARA);
    s->is_default = TRUE;
    s->synthetic = TRUE;
    s->xml = g_strdup_printf("<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"%s\"><w:name w:val=\"Normal\"/><w:qFormat/></w:style>", s->id);
    g_ptr_array_add(d->new_styles, s);
    return ws_get(d, s->id);
  }
  if (!strcmp(kind, "Hyperlink")) {
    WStyle *s = ws_get(d, "Hyperlink");
    if (!s) s = ws_by_name(d, "hyperlink");
    if (s) return s;
    s = add_style(d, "Hyperlink", "Hyperlink", WS_CHAR);
    s->own.color = g_intern_string("1155CC");
    s->own.u = g_intern_string("single");
    s->synthetic = TRUE;
    s->xml = g_strdup("<w:style w:type=\"character\" w:styleId=\"Hyperlink\"><w:name w:val=\"Hyperlink\"/>"
                      "<w:uiPriority w:val=\"99\"/><w:unhideWhenUsed/><w:rPr><w:color w:val=\"1155CC\"/>"
                      "<w:u w:val=\"single\"/></w:rPr></w:style>");
    g_ptr_array_add(d->new_styles, s);
    return ws_get(d, s->id);
  }
  for (guint i = 0; i < G_N_ELEMENTS(defs); i++) {
    if (strcmp(kind, defs[i].id)) continue;
    WStyle *s = ws_get(d, defs[i].id);
    if (!s) s = ws_by_name(d, defs[i].name);
    if (s) return s;
    ws_ensure_builtin(d, "Normal");
    s = add_style(d, defs[i].id, defs[i].name, WS_PARA);
    s->based = g_strdup(ws_default_para(d));
    s->next = g_strdup(ws_default_para(d));
    s->own.sz = defs[i].sz;
    s->own.sb = defs[i].sb;
    s->own.sa = defs[i].sa;
    if (defs[i].color) s->own.color = g_intern_string(defs[i].color);
    s->synthetic = TRUE;
    GString *x = g_string_new(NULL);
    g_string_append_printf(x, "<w:style w:type=\"paragraph\" w:styleId=\"%s\"><w:name w:val=\"%s\"/>"
                              "<w:basedOn w:val=\"%s\"/><w:next w:val=\"%s\"/><w:uiPriority w:val=\"9\"/><w:qFormat/>"
                              "<w:pPr><w:keepNext/><w:keepLines/><w:spacing w:before=\"%d\" w:after=\"%d\"/>",
                           s->id, s->name, s->based, s->next, defs[i].sb, defs[i].sa);
    if (i > 0) g_string_append_printf(x, "<w:outlineLvl w:val=\"%d\"/>", (int)i - 1);
    g_string_append(x, "</w:pPr><w:rPr>");
    if (defs[i].color) g_string_append_printf(x, "<w:color w:val=\"%s\"/>", defs[i].color);
    g_string_append_printf(x, "<w:sz w:val=\"%d\"/><w:szCs w:val=\"%d\"/></w:rPr></w:style>", defs[i].sz, defs[i].sz);
    s->xml = g_string_free(x, FALSE);
    g_ptr_array_add(d->new_styles, s);
    return ws_get(d, s->id);
  }
  return NULL;
}

WNum *wn_get(WDoc *d, int id) {
  if (!d->nums || id == WUNSET || id <= 0) return NULL;
  WNum *n = g_hash_table_lookup(d->nums, GINT_TO_POINTER(id));
  return n && n->abs ? n : NULL;
}

int wn_new_list(WDoc *d, gboolean bullets) {
  if (!d->absnums) {
    d->absnums = g_hash_table_new(NULL, NULL);
    d->nums = g_hash_table_new(NULL, NULL);
  }
  WAbsNum *a = g_new0(WAbsNum, 1);
  a->id = ++d->next_abs;
  static const char *bul[] = {"\xe2\x97\x8f", "\xe2\x97\x8b", "\xe2\x96\xa0"};
  static const int fmts[] = {NF_DECIMAL, NF_LLETTER, NF_LROMAN};
  for (int l = 0; l < 9; l++) {
    WLvl *v = &a->lvl[l];
    v->start = 1;
    v->fmt = bullets ? NF_BULLET : fmts[l % 3];
    v->text = bullets ? g_strdup(bul[l % 3]) : g_strdup_printf("%%%d.", l + 1);
    v->ind_l = 720 * (l + 1);
    v->ind_hang = 360;
    v->b = -1;
    v->jc = fmts[l % 3] == NF_LROMAN && !bullets ? 2 : 0;
  }
  g_hash_table_insert(d->absnums, GINT_TO_POINTER(a->id), a);
  WNum *n = g_new0(WNum, 1);
  n->id = ++d->next_num;
  n->abs = a;
  for (int l = 0; l < 9; l++) n->start_override[l] = WUNSET;
  g_hash_table_insert(d->nums, GINT_TO_POINTER(n->id), n);
  g_ptr_array_add(d->new_nums, GINT_TO_POINTER(n->id));
  return n->id;
}

static void roman(GString *s, int v, gboolean upper) {
  static const int val[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
  static const char *sym[] = {"m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i"};
  if (v <= 0) { g_string_append_printf(s, "%d", v); return; }
  for (int i = 0; i < 13; i++)
    while (v >= val[i]) {
      for (const char *p = sym[i]; *p; p++) g_string_append_c(s, upper ? g_ascii_toupper(*p) : *p);
      v -= val[i];
    }
}

char *wn_format(WLvl *lvl, int v) {
  GString *s = g_string_new(NULL);
  switch (lvl->fmt) {
  case NF_LLETTER: case NF_ULETTER: {
    if (v < 1) v = 1;
    int rep = (v - 1) / 26 + 1;
    char c = 'a' + (v - 1) % 26;
    for (int i = 0; i < rep; i++) g_string_append_c(s, lvl->fmt == NF_ULETTER ? g_ascii_toupper(c) : c);
    break;
  }
  case NF_LROMAN: roman(s, v, FALSE); break;
  case NF_UROMAN: roman(s, v, TRUE); break;
  case NF_DECZERO: g_string_append_printf(s, "%02d", v); break;
  case NF_RLOWER: case NF_RUPPER: {
    static const char *ru = "абвгдежзиклмнопрстуфхцчшщэюя";
    int n = g_utf8_strlen(ru, -1);
    if (v < 1) v = 1;
    const char *p = g_utf8_offset_to_pointer(ru, (v - 1) % n);
    gunichar c = g_utf8_get_char(p);
    if (lvl->fmt == NF_RUPPER) c = g_unichar_toupper(c);
    for (int i = 0; i < (v - 1) / n + 1; i++) g_string_append_unichar(s, c);
    break;
  }
  case NF_NONE: case NF_BULLET: break;
  default: g_string_append_printf(s, "%d", v);
  }
  return g_string_free(s, FALSE);
}

static char *bullet_text(WLvl *l) {
  const char *t = l->text ? l->text : "";
  gunichar c = g_utf8_get_char(t);
  if (!*t) return g_strdup("");
  const char *font = l->font ? l->font : "";
  if (c >= 0xF000 && c <= 0xF0FF) c -= 0xF000;
  gboolean sym = !g_ascii_strncasecmp(font, "Symbol", 6), wing = !g_ascii_strncasecmp(font, "Wingdings", 9);
  if (wing) {
    switch (c) {
    case 0xA7: case 0x6E: return g_strdup("\xe2\x96\xaa");
    case 0xD8: case 0xE0: return g_strdup("\xe2\x9e\xa2");
    case 0x76: return g_strdup("\xe2\x9d\x96");
    case 0xFC: return g_strdup("\xe2\x9c\x93");
    case 0x71: return g_strdup("\xe2\x9d\x91");
    case 0x6C: return g_strdup("\xe2\x97\x8f");
    default: return g_strdup("\xe2\x96\xaa");
    }
  }
  if (sym && (c == 0xB7 || c == 0x2022)) return g_strdup("\xe2\x80\xa2");
  if (c == 'o' && (!g_ascii_strncasecmp(font, "Courier", 7) || !*font)) return g_strdup("\xe2\x97\xa6");
  if (c < 0x20 || (c >= 0xE000 && c <= 0xF8FF) || sym) return g_strdup("\xe2\x80\xa2");
  return g_strdup(t);
}

static char *label_text(WAbsNum *a, int ilvl, const int *cnt) {
  WLvl *l = &a->lvl[ilvl];
  if (l->fmt == NF_BULLET) return bullet_text(l);
  if (l->fmt == NF_NONE && (!l->text || !strchr(l->text, '%'))) return g_strdup(l->text ? l->text : "");
  GString *s = g_string_new(NULL);
  for (const char *p = l->text ? l->text : ""; *p; p++) {
    if (*p == '%' && p[1] >= '1' && p[1] <= '9') {
      int k = p[1] - '1';
      WLvl tmp = a->lvl[k];
      if (l->lgl && tmp.fmt != NF_DECZERO) tmp.fmt = NF_DECIMAL;
      char *f = wn_format(&tmp, cnt[k] > 0 || tmp.fmt == NF_DECIMAL ? cnt[k] : tmp.start);
      g_string_append(s, f);
      g_free(f);
      p++;
    } else g_string_append_c(s, *p);
  }
  return g_string_free(s, FALSE);
}

static gboolean find_obj(gunichar c, gpointer data) { return c == 0xFFFC; }

static void walk_buffer(WDoc *d, GtkTextBuffer *b, WLineFunc f, gpointer data, int depth) {
  int n = gtk_text_buffer_get_line_count(b);
  for (int line = 0; line < n; line++) {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_line(b, &it, line);
    f(d, b, &it, data);
    gtk_text_buffer_get_iter_at_line(b, &it, line);
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
    if (o && o->type == WO_LABEL) {
      GtkTextIter t = it;
      gtk_text_iter_forward_char(&t);
      o = wo_of(gtk_text_iter_get_child_anchor(&t));
    }
    if (o && o->table && depth < 8)
      for (guint r = 0; r < o->table->rows->len; r++) {
        WRow *row = o->table->rows->pdata[r];
        for (guint c = 0; c < row->cells->len; c++) {
          WCell *cell = row->cells->pdata[c];
          if (cell->vmerge != 2) walk_buffer(d, cell->buf, f, data, depth + 1);
        }
      }
    n = gtk_text_buffer_get_line_count(b);
  }
}

void wd_walk(WDoc *d, WLineFunc f, gpointer data) {
  walk_buffer(d, d->buf, f, data, 0);
  for (guint i = 0; i < d->parts->len; i++) walk_buffer(d, ((WPart *)d->parts->pdata[i])->flow->b, f, data, 0);
  for (guint i = 0; i < d->notes->len; i++) walk_buffer(d, ((WNote *)d->notes->pdata[i])->flow->b, f, data, 0);
}

static void count_buf(WDoc *d, GtkTextBuffer *b, GtkTextIter *line, gpointer data) {
  GHashTable *seen = data;
  g_hash_table_add(seen, b);
}

void wd_each_buffer(WDoc *d, void (*fn)(WDoc *d, GtkTextBuffer *b)) {
  GHashTable *seen = g_hash_table_new(NULL, NULL);
  wd_walk(d, count_buf, seen);
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init(&it, seen);
  while (g_hash_table_iter_next(&it, &k, NULL)) fn(d, k);
  g_hash_table_unref(seen);
}

WPart *wn_part(WDoc *d, gboolean end) {
  if (!d->note_part[end]) {
    WPart *p = d->note_part[end] = g_new0(WPart, 1);
    p->path = g_strdup(end ? "word/endnotes.xml" : "word/footnotes.xml");
    p->is_new = TRUE;
    p->rels = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  }
  return d->note_part[end];
}

WNote *wn_new(WDoc *d, gboolean end) {
  WNote *n = g_new0(WNote, 1);
  n->end = end;
  n->id = 0;
  for (guint i = 0; i < d->notes->len; i++) { WNote *o = d->notes->pdata[i]; if (o->end == end) n->id = MAX(n->id, o->id); }
  n->id++;
  n->flow = wf_new(d, wn_part(d, end));
  n->flow->note = n;
  g_ptr_array_add(d->notes, n);
  return n;
}

typedef struct { int n[2]; } NoteCount;

static void note_line(WDoc *d, GtkTextBuffer *b, GtkTextIter *it, gpointer data) {
  NoteCount *c = data;
  GtkTextIter i = *it, e = *it;
  if (!gtk_text_iter_ends_line(&e)) gtk_text_iter_forward_to_line_end(&e);
  if (gtk_text_iter_get_char(&i) != 0xFFFC && !gtk_text_iter_forward_find_char(&i, find_obj, NULL, &e)) return;
  while (gtk_text_iter_compare(&i, &e) < 0) {
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&i));
    if (o && o->type == WO_NOTE && o->note) {
      WNote *n = o->note;
      n->placed = TRUE;
      if (o->xml && strstr(o->xml, "customMarkFollows")) { if (!gtk_text_iter_forward_find_char(&i, find_obj, NULL, &e)) break; continue; }
      int num = ++c->n[n->end];
      const char *t = wn_special(d->note_fmt[n->end], num);
      if (n->num != num || g_strcmp0(o->text, t)) {
        n->num = num;
        g_free(o->text);
        o->text = g_strdup(t);
        WFlow *f = wf_of(b);
        if (f) wf_dirty(f, gtk_text_iter_get_line(&i), gtk_text_iter_get_line(&i));
        wf_dirty_all(n->flow);
      }
    }
    if (!gtk_text_iter_forward_find_char(&i, find_obj, NULL, &e)) break;
  }
}

void wn_renumber(WDoc *d) {
  if (!d->notes->len) return;
  NoteCount c = {{0, 0}};
  for (guint i = 0; i < d->notes->len; i++) ((WNote *)d->notes->pdata[i])->placed = FALSE;
  walk_buffer(d, d->buf, note_line, &c, 0);
}

const char *wn_special(int fmt, int v) {
  WLvl l;
  memset(&l, 0, sizeof l);
  l.fmt = fmt;
  if (fmt == NF_NONE || fmt == NF_BULLET) return "";
  char *t = wn_format(&l, v);
  const char *r = g_intern_string(t);
  g_free(t);
  return r;
}

static gboolean is_continuation(GtkTextIter *ls) {
  GtkTextIter p = *ls;
  if (!gtk_text_iter_backward_char(&p)) return FALSE;
  return gtk_text_iter_get_char(&p) == 0x2029;
}

static gboolean is_label(GtkTextIter *it) {
  WObj *o = wo_of(gtk_text_iter_get_child_anchor(it));
  return o && o->type == WO_LABEL;
}

void wl_ensure(WDoc *d, GtkTextBuffer *b, int start, int end) {
  GtkTextIter it, stop;
  gtk_text_buffer_get_iter_at_offset(b, &it, start);
  gtk_text_iter_set_line_offset(&it, 0);
  gtk_text_buffer_get_iter_at_offset(b, &stop, end);
  int last = gtk_text_iter_get_line(&stop);
  GtkTextTag *ltag = wt_simple(d, WK_LABEL);
  while (gtk_text_iter_get_line(&it) <= last) {
    int line = gtk_text_iter_get_line(&it);
    if (!d->loading) {
      GtkTextIter s = it, le = it;
      gtk_text_iter_forward_char(&s);
      if (!gtk_text_iter_ends_line(&le)) gtk_text_iter_forward_to_line_end(&le);
      while (gtk_text_iter_compare(&s, &le) < 0 && gtk_text_iter_forward_find_char(&s, find_obj, NULL, &le)) {
        if (is_label(&s)) {
          GtkTextIter e = s;
          gtk_text_iter_forward_char(&e);
          gtk_text_buffer_delete(b, &s, &e);
          gtk_text_buffer_get_iter_at_line(b, &le, line);
          if (!gtk_text_iter_ends_line(&le)) gtk_text_iter_forward_to_line_end(&le);
          gtk_text_buffer_get_iter_at_line(b, &s, line);
        }
        gtk_text_iter_forward_char(&s);
      }
      gtk_text_buffer_get_iter_at_line(b, &it, line);
    }
    GtkTextIter body = it;
    gboolean has = is_label(&it);
    if (has) gtk_text_iter_forward_char(&body);
    GSList *tags = gtk_text_iter_get_tags(&body);
    WProps pp;
    wt_para_props(d, tags, &pp);
    WObj *first = wo_of(gtk_text_iter_get_child_anchor(&body));
    gboolean block = first && (first->type == WO_PB || first->type == WO_TABLE || first->type == WO_BLOCKRAW);
    WNum *n = wn_get(d, pp.num_id);
    int lvl = pp.ilvl == WUNSET ? 0 : CLAMP(pp.ilvl, 0, 8);
    gboolean need = n && n->abs->lvl[lvl].fmt != NF_NONE && !block && !is_continuation(&it);
    if (n && n->abs->lvl[lvl].fmt == NF_NONE && n->abs->lvl[lvl].text && strchr(n->abs->lvl[lvl].text, '%')) need = !block;
    if (need && !has) {
      WObj *o = wo_new(WO_LABEL);
      o->lvl = &n->abs->lvl[lvl];
      o->lab_jc = n->abs->lvl[lvl].jc;
      o->text = g_strdup("");
      wo_insert(d, b, &it, o);
      wo_unref(o);
      GtkTextIter s, e;
      gtk_text_buffer_get_iter_at_line(b, &s, line);
      e = s;
      gtk_text_iter_forward_char(&e);
      for (GSList *l = tags; l; l = l->next) {
        WTag *t = wt_info(l->data);
        if (t && (WK_IS_PARA(t->kind) || WK_IS_RUN(t->kind)) && t->kind != WK_LINK) gtk_text_buffer_apply_tag(b, l->data, &s, &e);
      }
      gtk_text_buffer_apply_tag(b, ltag, &s, &e);
    } else if (!need && has) {
      GtkTextIter e = it;
      gtk_text_iter_forward_char(&e);
      gtk_text_buffer_delete(b, &it, &e);
    } else if (need && has) {
      WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
      if (o->lvl != &n->abs->lvl[lvl]) {
        o->lvl = &n->abs->lvl[lvl];
        o->lab_jc = o->lvl->jc;
      }
    }
    g_slist_free(tags);
    gtk_text_buffer_get_iter_at_line(b, &it, line);
    if (!gtk_text_iter_forward_line(&it)) break;
  }
}

typedef struct { GHashTable *state; gboolean changed; } Renum;
typedef struct { int cnt[9]; int num; } NumState;

static void renum_line(WDoc *d, GtkTextBuffer *b, GtkTextIter *it, gpointer data) {
  Renum *r = data;
  GtkTextChildAnchor *a = gtk_text_iter_get_child_anchor(it);
  WObj *o = wo_of(a);
  if (!o || o->type != WO_LABEL) return;
  GtkTextIter body = *it;
  gtk_text_iter_forward_char(&body);
  GSList *tags = gtk_text_iter_get_tags(&body);
  WProps pp;
  wt_para_props(d, tags, &pp);
  g_slist_free(tags);
  WNum *n = wn_get(d, pp.num_id);
  if (!n) return;
  int lvl = pp.ilvl == WUNSET ? 0 : CLAMP(pp.ilvl, 0, 8);
  NumState *st = g_hash_table_lookup(r->state, n->abs);
  if (!st) {
    st = g_new0(NumState, 1);
    g_hash_table_insert(r->state, n->abs, st);
  }
  if (st->num != n->id) {
    if (st->num && n->start_override[lvl] != WUNSET) st->cnt[lvl] = 0;
    st->num = n->id;
  }
  for (int l = lvl + 1; l < 9; l++) st->cnt[l] = 0;
  if (!st->cnt[lvl]) st->cnt[lvl] = n->start_override[lvl] != WUNSET ? n->start_override[lvl] : n->abs->lvl[lvl].start;
  else st->cnt[lvl]++;
  int cnt[9];
  for (int l = 0; l < 9; l++) cnt[l] = st->cnt[l] ? st->cnt[l] : n->abs->lvl[l].start;
  char *text = label_text(n->abs, lvl, cnt);
  if (g_strcmp0(text, o->text)) {
    g_free(o->text);
    o->text = text;
    r->changed = TRUE;
    WFlow *f = wf_of(b);
    if (f) wf_dirty(f, gtk_text_iter_get_line(it), gtk_text_iter_get_line(it));
  } else g_free(text);
}

void wl_renumber(WDoc *d) {
  Renum r = {g_hash_table_new_full(NULL, NULL, NULL, g_free), FALSE};
  wd_walk(d, renum_line, &r);
  g_hash_table_unref(r.state);
}

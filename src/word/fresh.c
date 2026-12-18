#include "word.h"
#include <string.h>

WPart *wd_part_new(WDoc *d, gboolean footer, char **rid) {
  WPart *p = g_new0(WPart, 1);
  p->is_new = TRUE;
  p->footer = footer;
  p->rels = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  int n = 1;
  for (gboolean again = TRUE; again; n++) {
    g_free(p->path);
    p->path = g_strdup_printf("word/%s%d.xml", footer ? "footer" : "header", n);
    again = FALSE;
    for (guint i = 0; i < d->parts->len; i++) if (!strcmp(((WPart *)d->parts->pdata[i])->path, p->path)) again = TRUE;
  }
  p->flow = wf_new(d, p);
  g_ptr_array_add(d->parts, p);
  char *r = NULL;
  do { g_free(r); r = g_strdup_printf("rIdOd%d", ++d->next_part); } while (g_hash_table_contains(d->rels, r));
  g_hash_table_insert(d->rels, g_strdup(r), g_path_get_basename(p->path));
  *rid = r;
  return p;
}

void wd_sect_init(WSectNew *s) {
  memset(s, 0, sizeof *s);
  s->w = 12240; s->h = 15840;
  s->l = s->r = 1800; s->t = s->b = 1440;
  s->hdr = s->ftr = 720;
  s->ncol = 1;
  s->gap = 720;
  s->start = -1;
}

void wd_sect_page(WDoc *d, WSectNew *s) {
  if (s->w < 2000) s->w = 11906;
  if (s->h < 2000) s->h = 16838;
  if (s->l + s->r > s->w - 1440) s->l = s->r = 1134;
  d->pg_w = s->w; d->pg_h = s->h;
  d->mar_l = s->l; d->mar_r = s->r; d->mar_t = s->t; d->mar_b = s->b;
}

char *wd_sect_xml(WDoc *d, const WSectNew *s) {
  static const char *types[] = {"default", "first", "even"}, *breaks[] = {NULL, "continuous", "oddPage", "evenPage", "nextColumn"};
  GString *x = g_string_new("<w:sectPr>");
  for (int i = 0; i < 6; i++) {
    if (!s->rid[i]) continue;
    g_string_append_printf(x, "<w:%sReference w:type=\"%s\" r:id=\"%s\"/>", i < 3 ? "header" : "footer", types[i % 3], s->rid[i]);
    const char *base = g_hash_table_lookup(d->rels, s->rid[i]);
    for (guint k = 0; base && k < d->parts->len; k++) { WPart *p = d->parts->pdata[k]; if (g_str_has_suffix(p->path, base)) p->keep = TRUE; }
  }
  if (s->type) g_string_append_printf(x, "<w:type w:val=\"%s\"/>", breaks[s->type]);
  g_string_append_printf(x, "<w:pgSz w:w=\"%d\" w:h=\"%d\"%s/><w:pgMar w:top=\"%d\" w:right=\"%d\" w:bottom=\"%d\" w:left=\"%d\" w:header=\"%d\" w:footer=\"%d\" w:gutter=\"0\"/>",
                         s->w, s->h, s->land || s->w > s->h ? " w:orient=\"landscape\"" : "", s->t, s->r, s->b, s->l, s->hdr, s->ftr);
  if (s->start >= 0 || s->fmt) {
    g_string_append(x, "<w:pgNumType");
    if (s->fmt) g_string_append_printf(x, " w:fmt=\"%s\"", s->fmt);
    if (s->start >= 0) g_string_append_printf(x, " w:start=\"%d\"", s->start);
    g_string_append(x, "/>");
  }
  if (s->ncol > 1) g_string_append_printf(x, "<w:cols w:num=\"%d\"%s w:space=\"%d\"/>", MIN(s->ncol, 12), s->line ? " w:sep=\"1\"" : "", s->gap);
  if (s->title) g_string_append(x, "<w:titlePg/>");
  g_string_append(x, "</w:sectPr>");
  return g_string_free(x, FALSE);
}

void wd_sect_end(WDoc *d, WBuild *wb, const char *xml) {
  GtkTextIter e, s;
  gtk_text_buffer_get_end_iter(wb->b, &e);
  s = e;
  gboolean para = gtk_text_iter_backward_char(&s) && gtk_text_iter_get_char(&s) == '\n';
  if (para) {
    gtk_text_iter_set_line_offset(&s, 0);
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&s));
    if (o && (o->type == WO_TABLE || o->type == WO_BLOCKRAW)) para = FALSE;
  }
  if (!para) {
    GtkTextTag *t = wt_str(d, WK_PSTYLE, ws_default_para(d));
    wb_para(wb, &t, 1, NULL, 0);
    gtk_text_buffer_get_end_iter(wb->b, &e);
    s = e;
    gtk_text_iter_backward_char(&s);
    gtk_text_iter_set_line_offset(&s, 0);
  }
  gtk_text_buffer_apply_tag(wb->b, wt_str(d, WK_SECT, xml), &s, &e);
}

void wd_parts_prune(WDoc *d) {
  for (int i = (int)d->parts->len - 1; i >= 0; i--) {
    WPart *p = d->parts->pdata[i];
    if (p->keep) continue;
    GHashTableIter hi;
    gpointer v;
    g_hash_table_iter_init(&hi, d->rels);
    while (g_hash_table_iter_next(&hi, NULL, &v)) if (g_str_has_suffix(p->path, v)) { g_hash_table_iter_remove(&hi); break; }
    g_ptr_array_remove_index(d->parts, i);
  }
}

WNote *wd_note_start(WDoc *d, WBuild *wb, WBuild *nb, gboolean end, gboolean own, gboolean space, GtkTextTag **tags, int n) {
  WNote *nt = wn_new(d, end);
  GtkTextTag *t[40], *sup = wt_int(d, WK_VALIGN, 1);
  int m = 0;
  for (int i = 0; i < n && m < 38; i++) if (wt_info(tags[i])->kind != WK_VALIGN) t[m++] = tags[i];
  t[m++] = sup;
  WObj *o = wo_new(WO_NOTE);
  o->note = nt;
  o->in_run = TRUE;
  if (own) o->xml = g_strdup_printf("<w:%s w:customMarkFollows=\"1\" w:id=\"%d\"/>", end ? "endnoteReference" : "footnoteReference", nt->id);
  wb_obj(wb, o, t, m);
  wo_unref(o);
  d->build_part = wn_part(d, end);
  d->build_part->dirty = TRUE;
  wb_init(nb, d, nt->flow->b);
  if (own) return nt;
  o = wo_new(WO_RAW);
  o->xml = g_strdup(end ? "<w:endnoteRef/>" : "<w:footnoteRef/>");
  o->note_mark = o->in_run = TRUE;
  o->text = g_strdup("");
  wb_obj(nb, o, &sup, 1);
  wo_unref(o);
  if (space) wb_text(nb, " ", 1, NULL, 0);
  return nt;
}

int wd_field_kind(const char *instr) {
  char *t = g_strstrip(g_strdup(instr ? instr : ""));
  t[strcspn(t, " \t\\")] = 0;
  int r = !g_ascii_strcasecmp(t, "PAGE") ? WFLD_PAGE : !g_ascii_strcasecmp(t, "NUMPAGES") ? WFLD_NUMPAGES : WFLD_NONE;
  g_free(t);
  return r;
}

WObj *wd_field_new(int kind) {
  WObj *o = wo_new(WO_RAW);
  o->field = kind;
  o->in_run = TRUE;
  o->text = g_strdup("1");
  return o;
}

GtkTextTag *wd_tabs_tag(WDoc *d, const WTab *t, int n, int shift) {
  if (n <= 0) return NULL;
  GString *x = g_string_new("tabs\x02<w:tabs>");
  for (int i = 0; i < n; i++) {
    const char *al = t[i].align == 'c' ? "center" : t[i].align == 'r' ? "right" : t[i].align == 'd' ? "decimal" : "left";
    const char *ld = t[i].leader == '.' ? " w:leader=\"dot\"" : t[i].leader == '-' ? " w:leader=\"hyphen\"" : t[i].leader == '_' ? " w:leader=\"underscore\"" : "";
    g_string_append_printf(x, "<w:tab w:val=\"%s\"%s w:pos=\"%d\"/>", al, ld, t[i].pos + shift);
  }
  g_string_append(x, "</w:tabs>");
  GtkTextTag *r = wt_str(d, WK_PEXTRA, x->str);
  g_string_free(x, TRUE);
  return r;
}

char *wd_lost_text(WDoc *d) {
  if (!d->lost) return NULL;
  GPtrArray *a = g_ptr_array_new();
  if (d->lost & WL_COMMENTS) g_ptr_array_add(a, (gpointer)_("комментарии"));
  if (d->lost & WL_SHAPES) g_ptr_array_add(a, (gpointer)_("фигуры и размещение надписей"));
  if (d->lost & WL_PICTURES) g_ptr_array_add(a, (gpointer)_("часть рисунков"));
  if (d->lost & WL_OBJECTS) g_ptr_array_add(a, (gpointer)_("встроенные объекты"));
  if (d->lost & WL_COLUMNS) g_ptr_array_add(a, (gpointer)_("колонки внутри страницы"));
  if (d->lost & WL_CHANGES) g_ptr_array_add(a, (gpointer)_("история правок"));
  g_ptr_array_add(a, NULL);
  char *l = g_strjoinv(", ", (char **)a->pdata), *r = g_strdup_printf(_("Документ будет сохранён как новый файл DOCX. В него не попадут: %s."), l);
  g_free(l);
  g_ptr_array_unref(a);
  return r;
}

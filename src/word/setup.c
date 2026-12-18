#include "word.h"
#include "ui.h"
#include "settings.h"
#include "theme.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

const WPaper wps_papers[WPS_NPAPERS] = {
  {"A4", 11906, 16838, 9}, {"A5", 8391, 11906, 11}, {"A3", 16838, 23811, 8}, {"Letter", 12240, 15840, 1}, {"Legal", 12240, 20160, 5},
};

const WMargins wps_margins[WPS_NMARGINS] = {
  {N_("Обычные"), 1440, 1440, 1440, 1440},
  {N_("Узкие"), 720, 720, 720, 720},
  {N_("Широкие"), 1440, 2880, 1440, 2880},
  {N_("ГОСТ"), 1134, 850, 1134, 1701},
};

static int el_find(const char *x, int lim, const char *name, int *gt) {
  size_t n = strlen(name);
  for (const char *p = x; (p = strstr(p, name)) && p - x < lim; p += n) {
    if (p == x || p[-1] != '<') continue;
    char c = p[n];
    if (c != ' ' && c != '/' && c != '>' && c != '\t' && c != '\n' && c != '\r') continue;
    const char *g = strchr(p, '>');
    if (!g) return -1;
    *gt = g - x;
    return p - 1 - x;
  }
  return -1;
}

static void attr_in(GString *s, int a, int *gt, const char *attr, const char *val) {
  char *key = g_strdup_printf(" %s=", attr);
  size_t kn = strlen(key);
  char *f = g_strstr_len(s->str + a, *gt - a, key);
  if (f && (f[kn] == '"' || f[kn] == '\'')) {
    char *ve = strchr(f + kn + 1, f[kn]);
    if (ve && ve - s->str < *gt) {
      int fa = f - s->str, fz = ve + 1 - s->str;
      g_string_erase(s, fa, fz - fa);
      *gt -= fz - fa;
    }
  }
  g_free(key);
  if (!val) return;
  int at = s->str[*gt - 1] == '/' ? *gt - 1 : *gt;
  char *ins = g_markup_printf_escaped(" %s=\"%s\"", attr, val);
  g_string_insert(s, at, ins);
  *gt += strlen(ins);
  g_free(ins);
}

char *wx_set_attr(const char *xml, const char *el, const char *attr, const char *val) {
  GString *s = g_string_new(xml);
  int gt, a = el_find(s->str, s->len, el, &gt);
  if (a >= 0) attr_in(s, a, &gt, attr, val);
  return g_string_free(s, FALSE);
}

static const char *const ORDER[] = {"w:headerReference", "w:footerReference", "w:footnotePr", "w:endnotePr", "w:type", "w:pgSz", "w:pgMar",
                                    "w:paperSrc", "w:pgBorders", "w:lnNumType", "w:pgNumType", "w:cols", "w:formProt", "w:vAlign", "w:noEndnote",
                                    "w:titlePg", "w:textDirection", "w:bidi", "w:rtlGutter", "w:docGrid", "w:printerSettings"};

static int sect_lim(const char *x) { const char *c = strstr(x, "<w:sectPrChange"); return c ? (int)(c - x) : (int)strlen(x); }

static int sect_el(GString *s, const char *name, int *gt) {
  int a = el_find(s->str, sect_lim(s->str), name, gt);
  if (a >= 0) return a;
  int sg, sa = el_find(s->str, s->len, "w:sectPr", &sg);
  if (sa < 0) return -1;
  if (s->str[sg - 1] == '/') { g_string_erase(s, sg - 1, 1); g_string_insert(s, sg, "</w:sectPr>"); }
  guint k = 0;
  while (k < G_N_ELEMENTS(ORDER) && strcmp(ORDER[k], name)) k++;
  int at = -1, g;
  for (guint j = k + 1; j < G_N_ELEMENTS(ORDER) && at < 0; j++) at = el_find(s->str, sect_lim(s->str), ORDER[j], &g);
  if (at < 0) {
    const char *c = strstr(s->str, "<w:sectPrChange"), *e = g_strrstr(s->str, "</w:sectPr>");
    if (!c && !e) return -1;
    at = (c ? c : e) - s->str;
  }
  char *el = g_strdup_printf("<%s/>", name);
  g_string_insert(s, at, el);
  *gt = at + strlen(el) - 1;
  g_free(el);
  return at;
}

typedef struct { GtkTextTag *tag; int line; } SRef;

static GtkTextTag *sect_tag_at(GtkTextIter *it) {
  GSList *tags = gtk_text_iter_get_tags(it);
  GtkTextTag *r = NULL;
  for (GSList *l = tags; l && !r; l = l->next) { WTag *t = wt_info(l->data); if (t && t->kind == WK_SECT) r = l->data; }
  g_slist_free(tags);
  return r;
}

static GArray *sect_list(WDoc *d) {
  GArray *r = g_array_new(FALSE, FALSE, sizeof(SRef));
  gboolean any = FALSE;
  GHashTableIter hi;
  gpointer v;
  g_hash_table_iter_init(&hi, d->tags);
  while (!any && g_hash_table_iter_next(&hi, NULL, &v)) { WTag *t = wt_info(v); any = t && t->kind == WK_SECT; }
  int n = gtk_text_buffer_get_line_count(d->buf);
  for (int l = 0; any && l < n; l++) {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_line(d->buf, &it, l);
    if (!gtk_text_iter_ends_line(&it)) gtk_text_iter_forward_to_line_end(&it);
    if (gtk_text_iter_is_end(&it) || gtk_text_iter_get_char(&it) == 0x2029) continue;
    GtkTextTag *t = sect_tag_at(&it);
    if (t) { SRef s = {t, l}; g_array_append_val(r, s); }
  }
  int last = MAX(0, wf_lines(d->body) - 1);
  if (!r->len || g_array_index(r, SRef, r->len - 1).line < last) { SRef s = {NULL, last}; g_array_append_val(r, s); }
  return r;
}

static char *sect_xml(WDoc *d, const SRef *x) {
  if (x->tag) return g_strdup(wt_info(x->tag)->s);
  if (d->body_sectpr) return g_strdup(d->body_sectpr);
  return g_strdup_printf("<w:sectPr><w:pgSz w:w=\"%d\" w:h=\"%d\"/><w:pgMar w:top=\"%d\" w:right=\"%d\" w:bottom=\"%d\" "
                         "w:left=\"%d\" w:header=\"708\" w:footer=\"708\" w:gutter=\"0\"/></w:sectPr>",
                         d->pg_w, d->pg_h, d->mar_t, d->mar_r, d->mar_b, d->mar_l);
}

int wps_count(WDoc *d) {
  GArray *r = sect_list(d);
  int n = r->len;
  g_array_unref(r);
  return n;
}

int wps_first_line(WDoc *d, int sect, int *last) {
  GArray *r = sect_list(d);
  sect = CLAMP(sect, 0, (int)r->len - 1);
  int first = sect ? g_array_index(r, SRef, sect - 1).line + 1 : 0;
  if (last) *last = g_array_index(r, SRef, sect).line;
  g_array_unref(r);
  return first;
}

int wps_current(WDoc *d) {
  GArray *r = sect_list(d);
  int k = r->len - 1, line = -1;
  WFlow *f = d->act;
  GtkTextIter it;
  if (f) gtk_text_buffer_get_iter_at_mark(f->b, &it, gtk_text_buffer_get_insert(f->b));
  for (int i = 0; f && f != d->body && i < 20; i++) f = wf_parent(f, &it);
  if (f == d->body) line = gtk_text_iter_get_line(&it);
  if (line >= 0) {
    for (guint i = 0; i < r->len; i++) if (g_array_index(r, SRef, i).line >= line) { k = i; break; }
  } else if (d->pages && d->act_page >= 0 && d->act_page < (int)d->pages->len)
    k = CLAMP(((WPage *)d->pages->pdata[d->act_page])->sect, 0, (int)r->len - 1);
  g_array_unref(r);
  return k;
}

static int iat(const char *x, const char *el, const char *attr, int def) {
  char b[32];
  return wu_attr(x, el, attr, b, sizeof b) ? (int)g_ascii_strtod(b, NULL) : def;
}

static void parse(WDoc *d, const char *x, WPageSet *p) {
  p->w = iat(x, "w:pgSz", "w:w", d->pg_w);
  p->h = iat(x, "w:pgSz", "w:h", d->pg_h);
  if (p->w < 2000 || p->w > 40000) p->w = 11906;
  if (p->h < 2000 || p->h > 40000) p->h = 16838;
  p->top = abs(iat(x, "w:pgMar", "w:top", d->mar_t));
  p->bottom = abs(iat(x, "w:pgMar", "w:bottom", d->mar_b));
  p->left = iat(x, "w:pgMar", "w:left", d->mar_l);
  p->right = iat(x, "w:pgMar", "w:right", d->mar_r);
  p->cols = CLAMP(iat(x, "w:cols", "w:num", 1), 1, 12);
  p->land = p->w > p->h;
}

void wps_get(WDoc *d, int sect, WPageSet *p) {
  GArray *r = sect_list(d);
  char *x = sect_xml(d, &g_array_index(r, SRef, CLAMP(sect, 0, (int)r->len - 1)));
  parse(d, x, p);
  g_free(x);
  g_array_unref(r);
}

int wps_paper(const WPageSet *p) {
  int a = MIN(p->w, p->h), b = MAX(p->w, p->h);
  for (int i = 0; i < WPS_NPAPERS; i++) if (abs(a - wps_papers[i].w) <= 30 && abs(b - wps_papers[i].h) <= 30) return i;
  return -1;
}

int wps_preset(const WPageSet *p) {
  for (int i = 0; i < WPS_NMARGINS; i++) {
    const WMargins *m = &wps_margins[i];
    if (abs(p->top - m->top) <= 10 && abs(p->bottom - m->bottom) <= 10 && abs(p->left - m->left) <= 10 && abs(p->right - m->right) <= 10) return i;
  }
  return -1;
}

gboolean wps_margins_fit(const WPageSet *p) {
  return p->top >= 0 && p->bottom >= 0 && p->left >= 0 && p->right >= 0 && p->left + p->right <= p->w - 1440 && p->top + p->bottom <= p->h - 1440;
}

static char *num(double v, char point) {
  char *s = g_strdup_printf("%.2f", v);
  char *e = s + strlen(s) - 1;
  while (*e == '0') *e-- = 0;
  if (*e == '.') *e = 0;
  char *dot = strchr(s, '.');
  if (dot) *dot = point;
  return s;
}

static double cm(int tw) { return tw * 2.54 / 1440; }

char *wps_describe(const WPageSet *p) {
  int k = wps_paper(p), m = wps_preset(p);
  static const char *const preset[] = {"Normal", "Narrow", "Wide", "GOST"};
  char *w = num(cm(p->w), '.'), *h = num(cm(p->h), '.'), *t = num(cm(p->top), '.'), *b = num(cm(p->bottom), '.'), *l = num(cm(p->left), '.'), *r = num(cm(p->right), '.');
  GString *s = g_string_new(NULL);
  g_string_append_printf(s, "%s %s (%s x %s cm), margins top %s, bottom %s, left %s, right %s cm", k >= 0 ? wps_papers[k].name : "custom size",
                         p->land ? "landscape" : "portrait", w, h, t, b, l, r);
  if (m >= 0) g_string_append_printf(s, " (%s)", preset[m]);
  if (p->cols > 1) g_string_append_printf(s, ", %d columns", p->cols);
  g_free(w); g_free(h); g_free(t); g_free(b); g_free(l); g_free(r);
  return g_string_free(s, FALSE);
}

static void set_int(GString *s, int a, int *gt, const char *attr, int v) {
  char b[16];
  g_snprintf(b, sizeof b, "%d", v);
  attr_in(s, a, gt, attr, b);
}

static char *patched(WDoc *d, const char *xml, unsigned what, const WPageSet *p) {
  WPageSet c;
  parse(d, xml, &c);
  GString *s = g_string_new(xml);
  int a, gt;
  if ((what & (WPS_SIZE | WPS_ORIENT)) && (a = sect_el(s, "w:pgSz", &gt)) >= 0) {
    int w = c.w, h = c.h;
    if (what & WPS_SIZE) {
      int x = MIN(p->w, p->h), y = MAX(p->w, p->h);
      w = c.land ? y : x;
      h = c.land ? x : y;
    }
    if ((what & WPS_ORIENT) && p->land != (w > h) && w != h) { int t = w; w = h; h = t; }
    set_int(s, a, &gt, "w:w", w);
    set_int(s, a, &gt, "w:h", h);
    attr_in(s, a, &gt, "w:orient", w > h ? "landscape" : NULL);
    if (what & WPS_SIZE) {
      WPageSet n = {.w = w, .h = h};
      int k = wps_paper(&n);
      if (k >= 0) set_int(s, a, &gt, "w:code", wps_papers[k].code);
      else attr_in(s, a, &gt, "w:code", NULL);
    }
  }
  if ((what & WPS_MARGINS) && (a = sect_el(s, "w:pgMar", &gt)) >= 0) {
    set_int(s, a, &gt, "w:top", p->top);
    set_int(s, a, &gt, "w:right", p->right);
    set_int(s, a, &gt, "w:bottom", p->bottom);
    set_int(s, a, &gt, "w:left", p->left);
    char *el = g_strndup(s->str + a, gt + 1 - a);
    if (!strstr(el, " w:header=")) set_int(s, a, &gt, "w:header", 708);
    if (!strstr(el, " w:footer=")) set_int(s, a, &gt, "w:footer", 708);
    if (!strstr(el, " w:gutter=")) set_int(s, a, &gt, "w:gutter", 0);
    g_free(el);
  }
  if ((what & WPS_COLS) && (a = sect_el(s, "w:cols", &gt)) >= 0) {
    int z = gt + 1;
    if (s->str[gt - 1] != '/') { const char *e = strstr(s->str + gt, "</w:cols>"); if (e) z = e - s->str + 9; }
    int space = iat(s->str + a, "w:cols", "w:space", 720);
    char *n = p->cols > 1 ? g_strdup_printf("<w:cols w:num=\"%d\" w:space=\"%d\"/>", CLAMP(p->cols, 2, 12), CLAMP(space, 0, 9000))
                          : g_strdup_printf("<w:cols w:space=\"%d\"/>", CLAMP(space, 0, 9000));
    g_string_erase(s, a, z - a);
    g_string_insert(s, a, n);
    g_free(n);
  }
  return g_string_free(s, FALSE);
}

static void set_sect(WDoc *d, const SRef *x, const char *xml) {
  if (!x->tag) { wu_body_sect(d, xml); return; }
  GtkTextBuffer *b = d->buf;
  GtkTextIter s, e;
  int first = x->line;
  while (first > 0) {
    gtk_text_buffer_get_iter_at_line(b, &s, first);
    gtk_text_iter_backward_char(&s);
    if (gtk_text_iter_get_char(&s) != 0x2029) break;
    first--;
  }
  gtk_text_buffer_get_iter_at_line(b, &s, first);
  gtk_text_buffer_get_iter_at_line(b, &e, x->line);
  if (!gtk_text_iter_ends_line(&e)) gtk_text_iter_forward_to_line_end(&e);
  gtk_text_iter_forward_char(&e);
  wu_attach(d, b);
  gtk_text_buffer_remove_tag(b, x->tag, &s, &e);
  gtk_text_buffer_apply_tag(b, wt_str(d, WK_SECT, xml), &s, &e);
}

gboolean wps_apply(WDoc *d, int sect, unsigned what, const WPageSet *p) {
  if (!d->undo || d->rev_view) return FALSE;
  if ((what & WPS_MARGINS) && (p->top < 0 || p->bottom < 0 || p->left < 0 || p->right < 0)) return FALSE;
  GArray *r = sect_list(d);
  gboolean any = FALSE;
  wu_begin(d);
  for (guint i = 0; i < r->len; i++) {
    if (sect >= 0 && (int)i != sect) continue;
    SRef *x = &g_array_index(r, SRef, i);
    char *old = sect_xml(d, x), *nx = patched(d, old, what, p);
    WPageSet n;
    parse(d, nx, &n);
    if (strcmp(old, nx) && wps_margins_fit(&n)) { set_sect(d, x, nx); any = TRUE; }
    g_free(old);
    g_free(nx);
  }
  wu_end(d);
  g_array_unref(r);
  if (any) { wp_dirty(d, 0); web_sync(d); }
  return any;
}

static int page_field(WFlow *f) {
  if (!f) return -1;
  GtkTextIter it;
  gtk_text_buffer_get_start_iter(f->b, &it);
  do {
    GtkTextChildAnchor *a = gtk_text_iter_get_child_anchor(&it);
    WObj *o = a ? wo_of(a) : NULL;
    if (o && o->field == WFLD_PAGE && !wr_dead(&it)) return gtk_text_iter_get_offset(&it);
  } while (gtk_text_iter_forward_char(&it));
  return -1;
}

void wps_numbers(WDoc *d, int sect, int *where, int *jc) {
  *where = 0;
  *jc = 2;
  for (int k = 0; k < 2 && !*where; k++) {
    WPart *p = wp_sect_part(d, sect, k ? 3 : 0, FALSE);
    int off = page_field(p ? p->flow : NULL);
    if (off < 0) continue;
    GtkTextIter it;
    WProps pp;
    gtk_text_buffer_get_iter_at_offset(p->flow->b, &it, off);
    wt_context(p->flow);
    we_para_props(d, &it, &pp);
    *where = k + 1;
    *jc = pp.jc < 0 ? 0 : pp.jc == 3 ? 0 : pp.jc;
  }
}

static int number_line(WDoc *d, WFlow *f) {
  GtkTextBuffer *b = f->b;
  if (wf_empty(f)) return 0;
  GtkTextIter e;
  gtk_text_buffer_get_end_iter(b, &e);
  gtk_text_iter_backward_char(&e);
  int at = gtk_text_iter_get_offset(&e);
  GtkTextIter ls = e;
  gtk_text_iter_set_line_offset(&ls, 0);
  if (gtk_text_iter_equal(&ls, &e) && gtk_text_iter_get_line(&e) > 0) return at;
  GSList *tags = gtk_text_iter_get_tags(&e);
  d->internal = TRUE;
  gtk_text_buffer_insert(b, &e, "\n", 1);
  d->internal = FALSE;
  GtkTextIter m, n;
  gtk_text_buffer_get_iter_at_offset(b, &m, at);
  gtk_text_buffer_get_iter_at_offset(b, &n, at + 1);
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (t && WK_IS_PARA(t->kind) && t->kind != WK_SECT && t->kind != WK_PB && t->kind != WK_BLOCK) gtk_text_buffer_apply_tag(b, l->data, &m, &n);
    else if (t && t->kind == WK_RCHG) gtk_text_buffer_apply_tag(b, l->data, &m, &n);
  }
  g_slist_free(tags);
  return at + 1;
}

static void drop_numbers(WDoc *d, WPart *p) {
  int off;
  for (int guard = 0; p && guard < 20 && (off = page_field(p->flow)) >= 0; guard++) {
    GtkTextBuffer *b = p->flow->b;
    wu_attach(d, b);
    GtkTextIter s, e;
    gtk_text_buffer_get_iter_at_offset(b, &s, off);
    e = s;
    gtk_text_iter_forward_char(&e);
    GtkTextIter ls = s, le = e;
    gtk_text_iter_set_line_offset(&ls, 0);
    if (gtk_text_iter_equal(&ls, &s) && gtk_text_iter_get_char(&le) == '\n' && gtk_text_buffer_get_line_count(b) > 2) {
      gtk_text_iter_forward_char(&le);
      e = le;
    }
    int n0 = gtk_text_buffer_get_char_count(b);
    wr_erase(d, b, &s, &e);
    if (gtk_text_buffer_get_char_count(b) == n0) break;
    wf_dirty_all(p->flow);
  }
}

gboolean wps_set_numbers(WDoc *d, int sect, int where, int jc) {
  if (!d->undo || d->rev_view) return FALSE;
  int n = wps_count(d);
  wu_begin(d);
  GHashTable *done = g_hash_table_new(NULL, NULL), *added = g_hash_table_new(NULL, NULL);
  for (int i = sect < 0 ? 0 : sect; i < (sect < 0 ? n : sect + 1); i++) {
    for (int k = 0; k < 2; k++) {
      WPart *p = wp_sect_part(d, i, k ? 3 : 0, FALSE);
      if (p && g_hash_table_add(done, p)) drop_numbers(d, p);
    }
    if (!where) continue;
    WPart *p = wp_sect_part(d, i, where == 2 ? 3 : 0, TRUE);
    if (!p || !g_hash_table_add(added, p)) continue;
    g_hash_table_add(done, p);
    GtkTextBuffer *b = p->flow->b;
    wu_attach(d, b);
    int at = number_line(d, p->flow);
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_offset(b, &it, at);
    WObj *o = wd_field_new(WFLD_PAGE);
    wo_insert(d, b, &it, o);
    wo_unref(o);
    GtkTextIter ls, le;
    gtk_text_buffer_get_iter_at_offset(b, &ls, at);
    gtk_text_iter_set_line_offset(&ls, 0);
    le = ls;
    if (!gtk_text_iter_ends_line(&le)) gtk_text_iter_forward_to_line_end(&le);
    gtk_text_iter_forward_char(&le);
    we_align_at(d, b, &ls, &le, CLAMP(jc, 0, 2));
    p->dirty = TRUE;
    wf_touch(p->flow);
    wf_dirty_all(p->flow);
  }
  g_hash_table_unref(done);
  g_hash_table_unref(added);
  wu_end(d);
  wp_dirty(d, 0);
  web_sync(d);
  return TRUE;
}

typedef struct {
  WDoc *d;
  GtkWidget *pop, *ent[4], *preset, *paper, *njc;
  int sect, nwhere;
  gboolean all, busy;
} PS;

static int ps_target(PS *p) { return p->all ? -1 : p->sect; }

static char *cm_text(int tw) { return num(cm(tw), od_decimal_point()); }

static int od_segment_get(GtkWidget *seg) {
  GList *k = gtk_container_get_children(GTK_CONTAINER(seg));
  int i = 0, r = 0;
  for (GList *l = k; l; l = l->next, i++) if (gtk_toggle_button_get_active(l->data)) r = i;
  g_list_free(k);
  return r;
}

static void seg_pick(GtkWidget *seg, int i) {
  GList *k = gtk_container_get_children(GTK_CONTAINER(seg));
  GtkWidget *b = g_list_nth_data(k, i);
  if (b) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE);
  g_list_free(k);
}

static GtkWidget *segment(const char *const *names, int n, int active, OdSegCb cb, PS *p) {
  const char **all = g_new0(const char *, n + 2);
  for (int i = 0; i < n; i++) all[i] = names[i];
  all[n] = "";
  GtkWidget *seg = od_segment_new(all, n + 1, active < 0 ? n : active, cb, p);
  g_free(all);
  GList *k = gtk_container_get_children(GTK_CONTAINER(seg));
  GtkWidget *other = g_list_last(k)->data;
  gtk_widget_set_no_show_all(other, TRUE);
  gtk_widget_hide(other);
  g_list_free(k);
  return seg;
}

static void ps_fill(PS *p) {
  WPageSet c;
  wps_get(p->d, p->sect, &c);
  const int v[4] = {c.top, c.bottom, c.left, c.right};
  p->busy = TRUE;
  for (int i = 0; i < 4; i++) { char *t = cm_text(v[i]); gtk_entry_set_text(GTK_ENTRY(p->ent[i]), t); g_free(t); }
  int k = wps_preset(&c);
  seg_pick(p->preset, k < 0 ? WPS_NMARGINS : k);
  p->busy = FALSE;
}

static void ps_orient(int i, gpointer data) {
  PS *p = data;
  if (p->busy) return;
  WPageSet s = {.land = i == 1};
  wps_apply(p->d, ps_target(p), WPS_ORIENT, &s);
  ps_fill(p);
}

static void ps_paper(int i, gpointer data) {
  PS *p = data;
  if (p->busy || i >= WPS_NPAPERS) return;
  WPageSet s = {.w = wps_papers[i].w, .h = wps_papers[i].h};
  wps_apply(p->d, ps_target(p), WPS_SIZE, &s);
  ps_fill(p);
}

static void ps_preset(int i, gpointer data) {
  PS *p = data;
  if (p->busy || i >= WPS_NMARGINS) return;
  const WMargins *m = &wps_margins[i];
  WPageSet s = {.top = m->top, .right = m->right, .bottom = m->bottom, .left = m->left};
  wps_apply(p->d, ps_target(p), WPS_MARGINS, &s);
  ps_fill(p);
}

static void ps_cols(int i, gpointer data) {
  PS *p = data;
  if (p->busy || i > 2) return;
  WPageSet s = {.cols = i + 1};
  wps_apply(p->d, ps_target(p), WPS_COLS, &s);
}

static void ps_scope(int i, gpointer data) { ((PS *)data)->all = i == 1; }

static void ps_num_where(int i, gpointer data) {
  PS *p = data;
  if (p->busy || i == p->nwhere) return;
  int jc = od_segment_get(p->njc);
  if (!p->nwhere && i) jc = i == 1 ? 2 : 1;
  p->nwhere = i;
  wps_set_numbers(p->d, ps_target(p), i, jc);
  p->busy = TRUE;
  seg_pick(p->njc, jc);
  p->busy = FALSE;
  gtk_widget_set_sensitive(p->njc, i != 0);
}

static void ps_num_jc(int i, gpointer data) {
  PS *p = data;
  if (p->busy || !p->nwhere) return;
  wps_set_numbers(p->d, ps_target(p), p->nwhere, i);
}

static void ps_typed(PS *p) {
  if (p->busy) return;
  WPageSet c;
  wps_get(p->d, p->sect, &c);
  int v[4];
  const int was[4] = {c.top, c.bottom, c.left, c.right};
  for (int i = 0; i < 4; i++) {
    char *shown = cm_text(was[i]);
    gboolean same = !strcmp(shown, gtk_entry_get_text(GTK_ENTRY(p->ent[i])));
    g_free(shown);
    if (same) { v[i] = was[i]; continue; }
    char *t = g_strdup(gtk_entry_get_text(GTK_ENTRY(p->ent[i]))), *e;
    for (char *q = t; *q; q++) if (*q == ',') *q = '.';
    double x = g_ascii_strtod(g_strstrip(t), &e);
    gboolean ok = e != t && x >= 0 && x <= 50;
    g_free(t);
    if (!ok) { ps_fill(p); return; }
    v[i] = (int)lround(x * 1440 / 2.54);
  }
  WPageSet s = c;
  s.top = v[0]; s.bottom = v[1]; s.left = v[2]; s.right = v[3];
  if (s.top == c.top && s.bottom == c.bottom && s.left == c.left && s.right == c.right) { ps_fill(p); return; }
  if (!wps_margins_fit(&s)) { od_toast(p->pop, _("Поля слишком большие для этой страницы")); ps_fill(p); return; }
  wps_apply(p->d, ps_target(p), WPS_MARGINS, &s);
  ps_fill(p);
}

static void ps_activate(GtkWidget *e, PS *p) { ps_typed(p); }

static void ps_close(GtkWidget *pop, PS *p) {
  ps_typed(p);
  for (int i = 0; i < 4; i++) g_signal_handlers_disconnect_by_data(p->ent[i], p);
}
static gboolean ps_focus_out(GtkWidget *e, GdkEvent *ev, PS *p) { ps_typed(p); return FALSE; }

static void ps_closed(GtkWidget *pop, WDoc *d) {
  if (d->view && gtk_widget_get_mapped(d->view)) gtk_widget_grab_focus(d->view);
}

static GtkWidget *field(GtkWidget *form, const char *name, GtkWidget *w) {
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6), *l = gtk_label_new(name);
  od_css(l, "od-word-setup-name");
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_box_pack_start(GTK_BOX(v), l, FALSE, FALSE, 0);
  gtk_widget_set_halign(w, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(v), w, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(form), v, FALSE, FALSE, 0);
  return v;
}

static void page_open(GtkWidget *b, WDoc *d) {
  if (!d->editing || !d->undo || d->rev_view) return;
  od_css_add(".od-word-setup-name { color: #929292; font-size: 13px; font-weight: 600; }"
             ".od-word-setup-unit { color: #929292; }"
             ".od-segment.od-word-dim:disabled { opacity: 0.4; }");
  PS *p = g_new0(PS, 1);
  p->d = d;
  p->sect = wps_current(d);
  p->all = wps_count(d) < 2;
  WPageSet c;
  wps_get(d, p->sect, &c);
  GtkWidget *pop = p->pop = od_popover_new(b);
  od_popover_once(pop);
  g_object_set_data_full(G_OBJECT(pop), "od-ps", p, g_free);
  g_signal_connect(pop, "closed", G_CALLBACK(ps_close), p);
  g_signal_connect(pop, "closed", G_CALLBACK(ps_closed), d);
  GtkWidget *form = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
  g_object_set(form, "margin-start", 14, "margin-end", 14, "margin-top", 12, "margin-bottom", 14, NULL);
  const char *ori[] = {_("Книжная"), _("Альбомная")};
  field(form, _("Ориентация"), od_segment_new(ori, 2, c.land, ps_orient, p));
  const char *pn[WPS_NPAPERS];
  for (int i = 0; i < WPS_NPAPERS; i++) pn[i] = wps_papers[i].name;
  p->paper = segment(pn, WPS_NPAPERS, wps_paper(&c), ps_paper, p);
  field(form, _("Размер бумаги"), p->paper);
  const char *mn[WPS_NMARGINS];
  for (int i = 0; i < WPS_NMARGINS; i++) mn[i] = _(wps_margins[i].name);
  GtkWidget *mbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  p->preset = segment(mn, WPS_NMARGINS, wps_preset(&c), ps_preset, p);
  gtk_widget_set_halign(p->preset, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(mbox), p->preset, FALSE, FALSE, 0);
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
  const char *side[] = {_("Верхнее"), _("Нижнее"), _("Левое"), _("Правое")};
  for (int i = 0; i < 4; i++) {
    GtkWidget *l = gtk_label_new(side[i]), *u = gtk_label_new(_("см"));
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    od_css(u, "od-word-setup-unit");
    p->ent[i] = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(p->ent[i]), 5);
    gtk_entry_set_max_width_chars(GTK_ENTRY(p->ent[i]), 5);
    gtk_entry_set_alignment(GTK_ENTRY(p->ent[i]), 1);
    g_signal_connect(p->ent[i], "activate", G_CALLBACK(ps_activate), p);
    g_signal_connect(p->ent[i], "focus-out-event", G_CALLBACK(ps_focus_out), p);
    int col = (i % 2) * 3 + (i % 2), row = i / 2;
    gtk_grid_attach(GTK_GRID(grid), l, col, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), p->ent[i], col + 1, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), u, col + 2, row, 1, 1);
    if (i % 2 == 0) { GtkWidget *gap = gtk_label_new(""); gtk_widget_set_size_request(gap, 10, -1); gtk_grid_attach(GTK_GRID(grid), gap, 3, row, 1, 1); }
  }
  gtk_box_pack_start(GTK_BOX(mbox), grid, FALSE, FALSE, 0);
  field(form, _("Поля"), mbox);
  const char *cn[] = {"1", "2", "3"};
  GtkWidget *cols = segment(cn, 3, c.cols <= 3 ? c.cols - 1 : -1, ps_cols, p);
  field(form, _("Колонки"), cols);
  int jc;
  wps_numbers(d, p->sect, &p->nwhere, &jc);
  const char *nw[] = {_("Нет"), _("Вверху"), _("Внизу")}, *nj[] = {_("Слева"), _("По центру"), _("Справа")};
  GtkWidget *nbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *nseg = od_segment_new(nw, 3, p->nwhere, ps_num_where, p);
  gtk_widget_set_halign(nseg, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(nbox), nseg, FALSE, FALSE, 0);
  p->njc = od_segment_new(nj, 3, jc, ps_num_jc, p);
  gtk_widget_set_halign(p->njc, GTK_ALIGN_START);
  od_css(p->njc, "od-word-dim");
  gtk_widget_set_sensitive(p->njc, p->nwhere != 0);
  gtk_box_pack_start(GTK_BOX(nbox), p->njc, FALSE, FALSE, 0);
  field(form, _("Номера страниц"), nbox);
  if (!p->all) {
    const char *sc[] = {_("Этот раздел"), _("Весь документ")};
    field(form, _("Применить к"), od_segment_new(sc, 2, 0, ps_scope, p));
  }
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), form, FALSE, FALSE, 0);
  ps_fill(p);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
}

GtkWidget *wps_page_button(WDoc *d) {
  GtkWidget *b = od_button_new("file-settings", OD_ICON_EDIT);
  g_signal_connect(b, "clicked", G_CALLBACK(page_open), d);
  return b;
}

typedef struct { WDoc *d; int op; } Cmd;

enum { SP_LINE1, SP_LINE115, SP_LINE15, SP_LINE2, SP_BEFORE, SP_AFTER, SP_FIRST, TX_STRIKE, TX_SUP, TX_SUB, TX_UPPER, TX_LOWER, TX_TITLE };
static const int line_v[] = {240, 276, 360, 480};

#define SPACE_ADD 240
#define FIRST_LINE 709

static void refocus(WDoc *d) {
  if (d->view && gtk_widget_get_mapped(d->view)) gtk_widget_grab_focus(d->view);
  web_sync(d);
}

static void cmd_do(GtkWidget *w, Cmd *c) {
  WDoc *d = c->d;
  WProps rp, pp;
  const char *ps;
  we_props_at_cursor(d, &rp, &ps, &pp);
  switch (c->op) {
  case SP_LINE1: case SP_LINE115: case SP_LINE15: case SP_LINE2: we_spacing(d, WUNSET, WUNSET, line_v[c->op - SP_LINE1]); break;
  case SP_BEFORE: we_spacing(d, pp.sb > 0 ? 0 : SPACE_ADD, WUNSET, WUNSET); break;
  case SP_AFTER: we_spacing(d, WUNSET, pp.sa > 0 ? 0 : SPACE_ADD, WUNSET); break;
  case SP_FIRST: we_first_line(d, pp.ind_f != WUNSET && pp.ind_f > 0 ? 0 : FIRST_LINE); break;
  case TX_STRIKE: we_set_run(d, WK_STRIKE, wt_bool(d, WK_STRIKE, rp.strike != 1)); break;
  case TX_SUP: we_set_run(d, WK_VALIGN, rp.valign == 1 ? NULL : wt_int(d, WK_VALIGN, 1)); break;
  case TX_SUB: we_set_run(d, WK_VALIGN, rp.valign == 2 ? NULL : wt_int(d, WK_VALIGN, 2)); break;
  case TX_UPPER: we_change_case(d, WCASE_UPPER); break;
  case TX_LOWER: we_change_case(d, WCASE_LOWER); break;
  case TX_TITLE: we_change_case(d, WCASE_TITLE); break;
  }
  refocus(d);
}

static void row(WDoc *d, GtkWidget *pop, const char *icon, const char *label, const char *accel, int op, gboolean on) {
  Cmd *c = g_new0(Cmd, 1);
  c->d = d;
  c->op = op;
  GtkWidget *r = od_menu_row_new(icon, label, accel);
  g_object_set_data_full(G_OBJECT(r), "od-cmd", c, g_free);
  if (on) gtk_style_context_add_class(gtk_widget_get_style_context(r), "od-current");
  od_popover_add_row(pop, r, G_CALLBACK(cmd_do), c);
}

static void spacing_open(GtkWidget *b, WDoc *d) {
  if (!we_can(d)) return;
  WProps rp, pp;
  const char *ps;
  we_props_at_cursor(d, &rp, &ps, &pp);
  GtkWidget *pop = od_popover_new(b);
  od_popover_once(pop);
  g_signal_connect(pop, "closed", G_CALLBACK(ps_closed), d);
  int line = pp.rule == 0 && pp.line > 0 ? pp.line : 240;
  static const char *const names[] = {N_("Одинарный"), "1,15", "1,5", N_("Двойной")};
  for (int i = 0; i < 4; i++) {
    const char *n = i == 1 || i == 2 ? names[i] : _(names[i]);
    char *t = NULL;
    if (i == 1 || i == 2) { t = g_strdup(n); if (od_decimal_point() == '.') t[1] = '.'; }
    row(d, pop, NULL, t ? t : n, NULL, SP_LINE1 + i, pp.rule == 0 && abs(line - line_v[i]) <= 2);
    g_free(t);
  }
  od_popover_add_separator(pop);
  row(d, pop, NULL, pp.sb > 0 ? _("Убрать интервал перед абзацем") : _("Добавить интервал перед абзацем"), NULL, SP_BEFORE, FALSE);
  row(d, pop, NULL, pp.sa > 0 ? _("Убрать интервал после абзаца") : _("Добавить интервал после абзаца"), NULL, SP_AFTER, FALSE);
  od_popover_add_separator(pop);
  row(d, pop, NULL, _("Отступ первой строки"), NULL, SP_FIRST, pp.ind_f != WUNSET && pp.ind_f > 0);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
}

GtkWidget *wps_spacing_button(WDoc *d) {
  GtkWidget *b = od_button_new("line-height", OD_ICON_EDIT);
  g_signal_connect(b, "clicked", G_CALLBACK(spacing_open), d);
  return b;
}

static void text_open(GtkWidget *b, WDoc *d) {
  if (!we_can(d)) return;
  WProps rp;
  const char *ps;
  we_props_at_cursor(d, &rp, &ps, NULL);
  GtkWidget *pop = od_popover_new(b);
  od_popover_once(pop);
  g_signal_connect(pop, "closed", G_CALLBACK(ps_closed), d);
  row(d, pop, "strikethrough", _("Зачёркнутый"), "Ctrl+Shift+X", TX_STRIKE, rp.strike == 1);
  row(d, pop, "superscript", _("Надстрочный"), "Ctrl+.", TX_SUP, rp.valign == 1);
  row(d, pop, "subscript", _("Подстрочный"), "Ctrl+Shift+.", TX_SUB, rp.valign == 2);
  od_popover_add_separator(pop);
  row(d, pop, "letter-case-upper", _("ВСЕ ПРОПИСНЫЕ"), NULL, TX_UPPER, FALSE);
  row(d, pop, "letter-case-lower", _("все строчные"), NULL, TX_LOWER, FALSE);
  row(d, pop, "letter-case", _("Каждое Слово С Прописной"), NULL, TX_TITLE, FALSE);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
}

GtkWidget *wps_text_button(WDoc *d) {
  GtkWidget *b = od_button_new("typography", OD_ICON_EDIT);
  g_signal_connect(b, "clicked", G_CALLBACK(text_open), d);
  return b;
}

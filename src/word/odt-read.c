#include "word.h"
#include "util.h"
#include <string.h>
#include <stdlib.h>

typedef struct {
  char *parent, *list_style, *master;
  WProps p;
  const char *font_name;
  int outline;
  int border;
  const char *shade;
  double col_w;
  gboolean col_rel;
  gboolean has_ind, has_sp, cols;
  GArray *tabs;
} OStyle;

typedef struct { WSectNew s; char *next; } Master;

typedef struct {
  WDoc *d;
  OdZip *zip;
  GHashTable *styles;
  GHashTable *lists;
  GHashTable *fonts;
  GHashTable *masters;
  char *master;
  WSectNew sect;
} Ctx;

static int twips(const char *v) {
  if (!v) return WUNSET;
  char *end;
  double x = g_ascii_strtod(v, &end);
  if (end == v) return WUNSET;
  if (!strncmp(end, "cm", 2)) x *= 1440 / 2.54;
  else if (!strncmp(end, "mm", 2)) x *= 144 / 2.54;
  else if (!strncmp(end, "in", 2)) x *= 1440;
  else if (!strncmp(end, "pt", 2)) x *= 20;
  else if (!strncmp(end, "pc", 2)) x *= 240;
  else if (!strncmp(end, "px", 2)) x *= 15;
  else return WUNSET;
  return (int)(x + (x < 0 ? -0.5 : 0.5));
}

static char *attr(xmlNodePtr n, const char *name) { return n ? od_xml_attr(n, name) : NULL; }

static const char *hexcol(const char *v) {
  if (!v || v[0] != '#' || strlen(v) != 7) return NULL;
  char *u = g_ascii_strup(v + 1, -1);
  const char *r = g_intern_string(u);
  g_free(u);
  return r;
}

static void free_style(gpointer p) {
  OStyle *s = p;
  g_free(s->parent);
  g_free(s->list_style);
  g_free(s->master);
  if (s->tabs) g_array_unref(s->tabs);
  g_free(s);
}

static void read_style(Ctx *c, xmlNodePtr n) {
  char *name = attr(n, "name");
  if (!name) return;
  OStyle *s = g_new0(OStyle, 1);
  wp_init(&s->p);
  s->border = -1;
  s->parent = attr(n, "parent-style-name");
  s->list_style = attr(n, "list-style-name");
  s->master = attr(n, "master-page-name");
  if (s->master && !*s->master) g_clear_pointer(&s->master, g_free);
  char *dn = attr(n, "display-name");
  const char *nm = dn ? dn : name;
  if (!g_ascii_strncasecmp(nm, "Heading", 7)) {
    const char *q = nm + 7;
    while (*q == ' ' || *q == '_' || *q == '2' || *q == '0') { if (*q == '2' && q[1] == '0' && q[2] == '_') q += 3; else if (*q == ' ' || *q == '_') q++; else break; }
    s->outline = atoi(q) > 0 ? atoi(q) : (*q ? 0 : 1);
  }
  if (!g_ascii_strcasecmp(nm, "Title")) s->outline = -1;
  g_free(dn);
  char *ol = attr(n, "default-outline-level");
  if (ol && atoi(ol) > 0) s->outline = atoi(ol);
  g_free(ol);
  OD_XML_FOREACH(k, n) {
    char *v;
    if (od_xml_is(k, "paragraph-properties")) {
      if ((v = attr(k, "text-align"))) {
        s->p.jc = !strcmp(v, "center") ? 1 : !strcmp(v, "end") || !strcmp(v, "right") ? 2 : !strcmp(v, "justify") ? 3 : 0;
        g_free(v);
      }
      if ((v = attr(k, "margin-left"))) { s->p.ind_l = twips(v); s->has_ind = TRUE; g_free(v); }
      if ((v = attr(k, "margin-right"))) { s->p.ind_r = twips(v); s->has_ind = TRUE; g_free(v); }
      if ((v = attr(k, "text-indent"))) { s->p.ind_f = twips(v); s->has_ind = TRUE; g_free(v); }
      if ((v = attr(k, "margin-top"))) { s->p.sb = twips(v); s->has_sp = TRUE; g_free(v); }
      if ((v = attr(k, "margin-bottom"))) { s->p.sa = twips(v); s->has_sp = TRUE; g_free(v); }
      if ((v = attr(k, "line-height"))) {
        if (strchr(v, '%')) { s->p.line = (int)(g_ascii_strtod(v, NULL) * 2.4); s->p.rule = 0; }
        else { s->p.line = twips(v); s->p.rule = 1; }
        s->has_sp = TRUE;
        g_free(v);
      }
      if ((v = attr(k, "background-color"))) { s->p.pbg = hexcol(v); g_free(v); }
      xmlNodePtr ts = od_xml_child(k, "tab-stops");
      if (ts) {
        s->tabs = g_array_new(FALSE, FALSE, sizeof(WTab));
        OD_XML_FOREACH(q, ts) {
          char *pos = attr(q, "position"), *ty = attr(q, "type"), *ld = attr(q, "leader-text"), *ls = attr(q, "leader-style");
          WTab t = {pos ? twips(pos) : 0, !g_strcmp0(ty, "center") ? 'c' : !g_strcmp0(ty, "right") ? 'r' : !g_strcmp0(ty, "char") ? 'd' : 'l', 0,
                    ld && strchr(".-_", *ld) && *ld ? *ld : ls && !strcmp(ls, "dotted") ? '.' : ls && !strcmp(ls, "solid") ? '_' : '0'};
          if (t.pos != WUNSET && s->tabs->len < 32) g_array_append_val(s->tabs, t);
          g_free(pos); g_free(ty); g_free(ld); g_free(ls);
        }
      }
      if ((v = attr(k, "break-before"))) { if (!strcmp(v, "page")) s->p.page_before = 1; g_free(v); }
    } else if (od_xml_is(k, "text-properties")) {
      if ((v = attr(k, "font-weight"))) { s->p.b = !strcmp(v, "bold") || atoi(v) >= 600; g_free(v); }
      if ((v = attr(k, "font-style"))) { s->p.i = !strcmp(v, "italic") || !strcmp(v, "oblique"); g_free(v); }
      if ((v = attr(k, "text-underline-style"))) { s->p.u = g_intern_string(strcmp(v, "none") ? "single" : "none"); g_free(v); }
      if ((v = attr(k, "text-line-through-style"))) { s->p.strike = strcmp(v, "none") != 0; g_free(v); }
      if ((v = attr(k, "color"))) { s->p.color = hexcol(v); g_free(v); }
      if ((v = attr(k, "background-color"))) { if (strcmp(v, "transparent")) s->p.bg = hexcol(v); g_free(v); }
      if ((v = attr(k, "font-size"))) { int t = twips(v); if (t != WUNSET && t > 0) s->p.sz = t / 10; g_free(v); }
      if ((v = attr(k, "text-position"))) {
        s->p.valign = g_str_has_prefix(v, "super") || (atoi(v) > 0) ? 1 : g_str_has_prefix(v, "sub") || atoi(v) < 0 ? 2 : 0;
        g_free(v);
      }
      if ((v = attr(k, "font-variant"))) { s->p.smallcaps = !strcmp(v, "small-caps"); g_free(v); }
      if ((v = attr(k, "font-name"))) {
        const char *fam = g_hash_table_lookup(c->fonts, v);
        s->font_name = g_intern_string(fam ? fam : v);
        g_free(v);
      } else if ((v = attr(k, "font-family"))) {
        g_strdelimit(v, "'\"", ' ');
        s->font_name = g_intern_string(g_strstrip(v));
        g_free(v);
      }
    } else if (od_xml_is(k, "table-cell-properties")) {
      if ((v = attr(k, "border")) || (v = attr(k, "border-top"))) {
        s->border = !strcmp(v, "none") ? 0 : MAX(2, twips(v) * 8 / 20);
        g_free(v);
      }
      if ((v = attr(k, "background-color"))) { s->shade = hexcol(v); g_free(v); }
    } else if (od_xml_is(k, "section-properties")) {
      char *n = attr(od_xml_child(k, "columns"), "column-count");
      s->cols = n && atoi(n) > 1;
      g_free(n);
    } else if (od_xml_is(k, "table-column-properties")) {
      if ((v = attr(k, "column-width"))) { s->col_w = twips(v); g_free(v); }
      else if ((v = attr(k, "rel-column-width"))) { s->col_w = g_ascii_strtod(v, NULL); s->col_rel = TRUE; g_free(v); }
    }
  }
  g_hash_table_replace(c->styles, name, s);
}

static void read_list_style(Ctx *c, xmlNodePtr n) {
  char *name = attr(n, "name");
  if (!name) return;
  int packed = 0;
  OD_XML_FOREACH(k, n) {
    char *lv = attr(k, "level");
    int l = lv ? CLAMP(atoi(lv) - 1, 0, 8) : 0;
    g_free(lv);
    if (od_xml_is(k, "list-level-style-number")) packed |= 1 << l;
  }
  g_hash_table_replace(c->lists, name, GINT_TO_POINTER(packed | 1 << 16));
}

static void read_styles_in(Ctx *c, xmlNodePtr root) {
  xmlNodePtr ff = od_xml_child(root, "font-face-decls");
  OD_XML_FOREACH(f, ff) {
    char *n = attr(f, "name"), *fam = attr(f, "font-family");
    if (n && fam) { g_strdelimit(fam, "'\"", ' '); g_hash_table_replace(c->fonts, n, g_strdup(g_strstrip(fam))); n = NULL; }
    g_free(n);
    g_free(fam);
  }
  static const char *sections[] = {"styles", "automatic-styles"};
  for (int i = 0; i < 2; i++) {
    xmlNodePtr s = od_xml_child(root, sections[i]);
    OD_XML_FOREACH(k, s) {
      if (od_xml_is(k, "style")) read_style(c, k);
      else if (od_xml_is(k, "list-style")) read_list_style(c, k);
      else if (od_xml_is(k, "default-style")) {
        char *fam = attr(k, "family");
        if (fam && !strcmp(fam, "paragraph")) {
          xmlNodePtr tp = od_xml_child(k, "text-properties");
          char *v = attr(tp, "font-size");
          if (v) { int t = twips(v); if (t > 0) c->d->defaults.sz = t / 10; g_free(v); }
          v = attr(tp, "font-name");
          if (v) { const char *f = g_hash_table_lookup(c->fonts, v); c->d->defaults.font = g_intern_string(f ? f : v); g_free(v); }
        }
        g_free(fam);
      }
    }
  }
}

static void resolve(Ctx *c, const char *name, WProps *out, const char **font, int *outline, const char **list) {
  GPtrArray *chain = g_ptr_array_new();
  for (int depth = 0; name && depth < 20; depth++) {
    OStyle *s = g_hash_table_lookup(c->styles, name);
    if (!s) break;
    g_ptr_array_add(chain, s);
    name = s->parent;
  }
  for (int i = chain->len - 1; i >= 0; i--) {
    OStyle *s = chain->pdata[i];
    wp_merge(out, &s->p);
    if (s->font_name && font) *font = s->font_name;
    if (s->outline && outline) *outline = s->outline;
    if (s->list_style && list) *list = s->list_style;
  }
  g_ptr_array_unref(chain);
}

static GtkTextTag *font_tag(WDoc *d, const char *name) {
  char *e = g_markup_escape_text(name, -1);
  char *raw = g_strdup_printf("<w:rFonts w:ascii=\"%s\" w:hAnsi=\"%s\" w:cs=\"%s\"/>", e, e, e);
  GtkTextTag *t = wt_font(d, raw, g_intern_string(name));
  g_free(raw);
  g_free(e);
  return t;
}

#define MAXT 24

static int run_tags(WDoc *d, WProps *p, const char *font, GtkTextTag **t) {
  int n = 0;
  if (font) t[n++] = font_tag(d, font);
  if (p->b >= 0) t[n++] = wt_bool(d, WK_BOLD, p->b);
  if (p->i >= 0) t[n++] = wt_bool(d, WK_ITALIC, p->i);
  if (p->strike >= 0) t[n++] = wt_bool(d, WK_STRIKE, p->strike);
  if (p->smallcaps >= 0) t[n++] = wt_bool(d, WK_SMALLCAPS, p->smallcaps);
  if (p->u) t[n++] = wt_str(d, WK_UNDERLINE, p->u);
  if (p->color) t[n++] = wt_str(d, WK_COLOR, p->color);
  if (p->bg) t[n++] = wt_str(d, WK_SHADE, p->bg);
  if (p->sz) t[n++] = wt_int(d, WK_SIZE, p->sz);
  if (p->valign > 0) t[n++] = wt_int(d, WK_VALIGN, p->valign);
  return n;
}

typedef struct { int num_id, level; } LCtx;

static void blocks(Ctx *c, WBuild *wb, xmlNodePtr parent, LCtx *lc);
static void table(Ctx *c, WBuild *wb, xmlNodePtr tn);

static WObj *image(Ctx *c, xmlNodePtr frame) {
  xmlNodePtr im = NULL;
  GBytes *b = NULL;
  const char *ext = NULL;
  OD_XML_FOREACH(k, frame) {
    if (!od_xml_is(k, "image") || ext) continue;
    im = k;
    char *href = attr(k, "href"), *b64 = href ? NULL : od_xml_text(od_xml_child(k, "binary-data"));
    g_clear_pointer(&b, g_bytes_unref);
    if (href && c->zip) b = od_zip_get(c->zip, g_str_has_prefix(href, "./") ? href + 2 : href);
    else if (b64 && *b64) { gsize n; guchar *p = g_base64_decode(b64, &n); b = g_bytes_new_take(p, n); }
    ext = wo_img_ext(b);
    g_free(href);
    g_free(b64);
  }
  if (!b) { c->d->lost |= im || !od_xml_child(frame, "text-box") ? WL_PICTURES : 0; return NULL; }
  WObj *o = NULL;
  if (ext) {
    o = wo_new(WO_IMAGE);
    o->img = g_bytes_ref(b);
    o->img_ext = g_strdup(ext);
    o->in_run = TRUE;
    char *w = attr(frame, "width"), *h = attr(frame, "height");
    int tw = twips(w), th = twips(h);
    o->g.cx = tw != WUNSET ? tw * 635 : 914400;
    o->g.cy = th != WUNSET ? th * 635 : 914400;
    int maxw = (c->d->pg_w - c->d->mar_l - c->d->mar_r) * 635;
    if (o->g.cx > maxw && maxw > 0) { o->g.cy = (int)((double)o->g.cy * maxw / o->g.cx); o->g.cx = maxw; }
    g_free(w);
    g_free(h);
  }
  if (!o) c->d->lost |= WL_PICTURES;
  g_bytes_unref(b);
  return o;
}

typedef struct { GtkTextTag *t[MAXT]; int n; } Tags;

static void inline_content(Ctx *c, WBuild *wb, xmlNodePtr parent, WProps *base, const char *bfont, GtkTextTag *link) {
  WDoc *d = c->d;
  for (xmlNodePtr k = parent->children; k; k = k->next) {
    if (k->type == XML_TEXT_NODE || k->type == XML_CDATA_SECTION_NODE) {
      GString *s = g_string_new(NULL);
      gboolean sp = FALSE;
      for (const char *p = (const char *)k->content; *p; p++) {
        if (*p == '\n' || *p == '\r' || *p == '\t' || *p == ' ') { if (!sp) g_string_append_c(s, ' '); sp = TRUE; }
        else { g_string_append_c(s, *p); sp = FALSE; }
      }
      if (s->len) {
        GtkTextTag *t[MAXT];
        int n = run_tags(d, base, bfont, t);
        if (link) t[n++] = link;
        wb_text(wb, s->str, s->len, t, n);
      }
      g_string_free(s, TRUE);
      continue;
    }
    if (k->type != XML_ELEMENT_NODE) continue;
    const char *nm = (const char *)k->name;
    GtkTextTag *t[MAXT];
    int n = run_tags(d, base, bfont, t);
    if (link) t[n++] = link;
    if (!strcmp(nm, "span")) {
      char *sn = attr(k, "style-name");
      WProps p = *base;
      const char *font = bfont;
      resolve(c, sn, &p, &font, NULL, NULL);
      g_free(sn);
      inline_content(c, wb, k, &p, font, link);
    } else if (!strcmp(nm, "a")) {
      char *href = attr(k, "href");
      GtkTextTag *lt = href ? wt_str(d, WK_LINK, href) : link;
      WProps p = *base;
      if (href && !p.color) p.color = g_intern_string("1155CC");
      if (href && !p.u) p.u = g_intern_string("single");
      inline_content(c, wb, k, &p, bfont, lt);
      g_free(href);
    } else if (!strcmp(nm, "s")) {
      char *cnt = attr(k, "c");
      int m = cnt ? MAX(1, atoi(cnt)) : 1;
      g_free(cnt);
      char *sp = g_strnfill(m, ' ');
      wb_text(wb, sp, m, t, n);
      g_free(sp);
    } else if (!strcmp(nm, "tab")) wb_text(wb, "\t", 1, t, n);
    else if (!strcmp(nm, "line-break")) wb_text(wb, "\xe2\x80\xa8", 3, t, n);
    else if (!strcmp(nm, "frame")) {
      if (od_xml_child(k, "object") || od_xml_child(k, "object-ole")) d->lost |= WL_OBJECTS;
      WObj *o = image(c, k);
      if (o) { wb_obj(wb, o, t, n); wo_unref(o); }
      else {
        xmlNodePtr tb = od_xml_child(k, "text-box");
        if (tb) { d->lost |= WL_SHAPES; inline_content(c, wb, tb, base, bfont, link); }
      }
    } else if (!strcmp(nm, "note")) {
      xmlNodePtr cit = od_xml_child(k, "note-citation"), text = od_xml_child(k, "note-body");
      char *cls = attr(k, "note-class"), *label = attr(cit, "label");
      WPart *was = d->build_part;
      WBuild nb;
      wd_note_start(d, wb, &nb, !g_strcmp0(cls, "endnote"), label && *label, TRUE, t, n);
      GtkTextTag *sup = wt_int(d, WK_VALIGN, 1);
      if (label && *label) { wb_text(wb, label, -1, &sup, 1); wb_text(&nb, label, -1, &sup, 1); wb_text(&nb, " ", 1, NULL, 0); }
      LCtx none = {0, 0};
      if (text) blocks(c, &nb, text, &none);
      wb_done(&nb);
      d->build_part = was;
      g_free(cls);
      g_free(label);
    } else if (!strcmp(nm, "bookmark") || !strcmp(nm, "bookmark-start") || !strcmp(nm, "bookmark-end") ||
               !strcmp(nm, "soft-page-break") || !strcmp(nm, "annotation-end") ||
               !strcmp(nm, "reference-mark-start") || !strcmp(nm, "reference-mark-end")) {
    } else if (!strcmp(nm, "annotation")) d->lost |= WL_COMMENTS;
    else if (!strcmp(nm, "page-number") || !strcmp(nm, "page-count")) {
      WObj *o = wd_field_new(nm[5] == 'n' ? WFLD_PAGE : WFLD_NUMPAGES);
      wb_obj(wb, o, t, n);
      wo_unref(o);
    } else if (k->ns && k->ns->prefix && !strcmp((const char *)k->ns->prefix, "draw")) {
      d->lost |= WL_SHAPES;
      inline_content(c, wb, k, base, bfont, link);
    } else inline_content(c, wb, k, base, bfont, link);
  }
}

static gboolean page_style(Ctx *c, WBuild *wb, const char *style) {
  WDoc *d = c->d;
  if (wb->b != d->buf) return FALSE;
  const char *want = NULL;
  for (int i = 0; style && i < 20 && !want; i++) {
    OStyle *s = g_hash_table_lookup(c->styles, style);
    if (!s) break;
    want = s->master;
    style = s->parent;
  }
  Master *m = want ? g_hash_table_lookup(c->masters, want) : NULL;
  if (!c->master) {
    if (!m) { want = "Standard"; m = g_hash_table_lookup(c->masters, want); }
    if (!m) {
      GHashTableIter it; gpointer k, v;
      g_hash_table_iter_init(&it, c->masters);
      if (g_hash_table_iter_next(&it, &k, &v)) { want = k; m = v; }
    }
    c->master = g_strdup(m ? want : "");
    if (!m) return FALSE;
  } else {
    if (!m) return FALSE;
    if (!strcmp(want, c->master)) return TRUE;
    char *x = wd_sect_xml(d, &c->sect);
    wd_sect_end(d, wb, x);
    g_free(x);
    g_free(c->master);
    c->master = g_strdup(want);
  }
  c->sect = m->s;
  Master *nx = m->next && strcmp(m->next, want) ? g_hash_table_lookup(c->masters, m->next) : NULL;
  if (nx) {
    c->sect = nx->s;
    c->sect.title = TRUE;
    c->sect.rid[1] = m->s.rid[0];
    c->sect.rid[4] = m->s.rid[3];
  }
  wd_sect_page(d, &c->sect);
  return FALSE;
}

static void paragraph(Ctx *c, WBuild *wb, xmlNodePtr p, LCtx *lc, gboolean heading) {
  WDoc *d = c->d;
  char *sn = attr(p, "style-name");
  gboolean new_page = page_style(c, wb, sn);
  const GArray *tabs = NULL;
  for (OStyle *s = sn ? g_hash_table_lookup(c->styles, sn) : NULL; s && !tabs; s = s->parent ? g_hash_table_lookup(c->styles, s->parent) : NULL) {
    tabs = s->tabs;
    if (s->parent && g_hash_table_lookup(c->styles, s->parent) == s) break;
  }
  WProps pp;
  wp_init(&pp);
  const char *font = NULL, *lst = NULL;
  int outline = 0;
  resolve(c, sn, &pp, &font, &outline, &lst);
  OStyle *own = sn ? g_hash_table_lookup(c->styles, sn) : NULL;
  g_free(sn);
  if (heading) {
    char *ol = attr(p, "outline-level");
    outline = ol ? MAX(1, atoi(ol)) : MAX(1, outline);
    g_free(ol);
  }
  const char *sid = ws_default_para(d);
  WStyle *hs = NULL;
  if (outline == -1) hs = ws_ensure_builtin(d, "Title");
  else if (outline >= 1) {
    char k[16];
    g_snprintf(k, sizeof k, "Heading%d", MIN(outline, 3));
    hs = ws_ensure_builtin(d, k);
  }
  if (hs) sid = hs->id;
  GtkTextTag *pt[12];
  int np = 0;
  pt[np++] = wt_str(d, WK_PSTYLE, sid);
  if (pp.jc >= 0) pt[np++] = wt_int(d, WK_JC, pp.jc);
  gboolean has_ind = pp.ind_l != WUNSET || pp.ind_f != WUNSET || pp.ind_r != WUNSET;
  if (has_ind && !lc->num_id) pt[np++] = wt_ind(d, pp.ind_l, pp.ind_r, pp.ind_f);
  if (pp.sb != WUNSET || pp.sa != WUNSET || pp.line != WUNSET) pt[np++] = wt_spacing(d, pp.sb, pp.sa, pp.line, pp.rule);
  if (lc->num_id) pt[np++] = wt_num(d, lc->num_id, MIN(lc->level, 8));
  if (tabs && tabs->len) pt[np++] = wd_tabs_tag(d, (WTab *)tabs->data, tabs->len, has_ind && pp.ind_l != WUNSET ? pp.ind_l : 0);
  if (pp.page_before == 1 || new_page) pt[np++] = wt_str(d, WK_PEXTRA, "pageBreakBefore\x02<w:pageBreakBefore/>");
  (void)own;
  if (hs) { pp.sz = 0; pp.b = -1; pp.color = NULL; font = NULL; }
  WProps runp;
  wp_init(&runp);
  runp.b = pp.b; runp.i = pp.i; runp.u = pp.u; runp.strike = pp.strike; runp.color = pp.color; runp.bg = pp.bg;
  runp.sz = pp.sz; runp.smallcaps = pp.smallcaps;
  if (runp.sz == d->defaults.sz) runp.sz = 0;
  inline_content(c, wb, p, &runp, font, NULL);
  wb_para(wb, pt, np, NULL, 0);
}

static int list_kind(Ctx *c, const char *style, int level) {
  int packed = style ? GPOINTER_TO_INT(g_hash_table_lookup(c->lists, style)) : 0;
  if (!packed) return 1;
  return packed & (1 << MIN(level, 8)) ? 2 : 1;
}

static void list(Ctx *c, WBuild *wb, xmlNodePtr l, LCtx *lc, const char *inherited) {
  char *sn = attr(l, "style-name");
  const char *style = sn ? sn : inherited;
  LCtx inner = *lc;
  if (!lc->num_id) {
    gboolean bullets = list_kind(c, style, 0) == 1;
    inner.num_id = wn_new_list(c->d, bullets);
    inner.level = 0;
  } else inner.level = lc->level + 1;
  OD_XML_FOREACH(it, l) {
    if (!od_xml_is(it, "list-item") && !od_xml_is(it, "list-header")) continue;
    OD_XML_FOREACH(k, it) {
      if (od_xml_is(k, "list")) list(c, wb, k, &inner, style);
      else if (od_xml_is(k, "p") || od_xml_is(k, "h")) paragraph(c, wb, k, &inner, od_xml_is(k, "h"));
      else if (od_xml_is(k, "table")) table(c, wb, k);
    }
  }
  g_free(sn);
}

static void collect(Ctx *c, xmlNodePtr n, GArray *rel, GPtrArray *rows, gboolean *relative) {
  OD_XML_FOREACH(k, n) {
    if (od_xml_is(k, "table-column")) {
      char *sn = attr(k, "style-name"), *rep = attr(k, "number-columns-repeated");
      OStyle *s = sn ? g_hash_table_lookup(c->styles, sn) : NULL;
      double w = s ? s->col_w : 0;
      if (s && !s->col_rel) *relative = FALSE;
      for (int i = 0; i < (rep ? CLAMP(atoi(rep), 1, 64) : 1); i++) g_array_append_val(rel, w);
      g_free(sn);
      g_free(rep);
    } else if (od_xml_is(k, "table-row")) g_ptr_array_add(rows, k);
    else if (od_xml_is(k, "table-header-rows") || od_xml_is(k, "table-rows") || od_xml_is(k, "table-column-group") ||
             od_xml_is(k, "table-columns") || od_xml_is(k, "table-header-columns") || od_xml_is(k, "table-row-group"))
      collect(c, k, rel, rows, relative);
  }
}

static void table(Ctx *c, WBuild *wb, xmlNodePtr tn) {
  WDoc *d = c->d;
  char *tsn = attr(tn, "style-name");
  page_style(c, wb, tsn);
  g_free(tsn);
  WTable *t = wtab_new();
  GArray *rel = g_array_new(FALSE, FALSE, sizeof(double));
  gboolean relative = TRUE;
  GPtrArray *rows = g_ptr_array_new();
  collect(c, tn, rel, rows, &relative);
  int text_w = d->pg_w - d->mar_l - d->mar_r;
  double sum = 0;
  for (guint i = 0; i < rel->len; i++) sum += g_array_index(rel, double, i);
  for (guint i = 0; i < rel->len; i++) {
    double v = g_array_index(rel, double, i);
    int w = sum <= 0 ? text_w / (int)rel->len : relative ? (int)(v / sum * text_w) : (int)v;
    g_array_append_val(t->cols, w);
  }
  g_array_unref(rel);
  gboolean any_border = FALSE;
  for (guint r = 0; r < rows->len; r++) {
    WRow *row = g_new0(WRow, 1);
    row->cells = g_ptr_array_new();
    OD_XML_FOREACH(k, (xmlNodePtr)rows->pdata[r]) {
      gboolean covered = od_xml_is(k, "covered-table-cell");
      if (!od_xml_is(k, "table-cell") && !covered) continue;
      char *rep = attr(k, "number-columns-repeated");
      int nrep = rep ? CLAMP(atoi(rep), 1, 64) : 1;
      g_free(rep);
      for (int i = 0; i < nrep; i++) {
        if (covered) {
          gboolean vertical = FALSE;
          if (r > 0) {
            int col = 0;
            for (guint q = 0; q < row->cells->len; q++) col += ((WCell *)row->cells->pdata[q])->span;
            WRow *prev = t->rows->pdata[r - 1];
            int pc = 0;
            for (guint q = 0; q < prev->cells->len; q++) {
              WCell *pcl = prev->cells->pdata[q];
              if (pc == col && pcl->vmerge) vertical = TRUE;
              pc += pcl->span;
            }
          }
          if (!vertical) continue;
          WCell *cl = wtab_cell_new(d);
          cl->vmerge = 2;
          WCell *above = ((WRow *)t->rows->pdata[r - 1])->cells->pdata[0];
          for (guint q = 0, pc = 0; q < ((WRow *)t->rows->pdata[r - 1])->cells->len; q++) {
            WCell *pcl = ((WRow *)t->rows->pdata[r - 1])->cells->pdata[q];
            int col = 0;
            for (guint z = 0; z < row->cells->len; z++) col += ((WCell *)row->cells->pdata[z])->span;
            if ((int)pc == col) above = pcl;
            pc += pcl->span;
          }
          cl->span = above->span;
          memcpy(cl->bdr, above->bdr, sizeof cl->bdr);
          GtkTextIter e;
          gtk_text_buffer_get_end_iter(cl->buf, &e);
          g_ptr_array_add(row->cells, cl);
          continue;
        }
        WCell *cl = wtab_cell_new(d);
        char *cs = attr(k, "number-columns-spanned"), *rs = attr(k, "number-rows-spanned"), *sn = attr(k, "style-name");
        cl->span = cs ? MAX(1, atoi(cs)) : 1;
        if (rs && atoi(rs) > 1) cl->vmerge = 1;
        OStyle *s = sn ? g_hash_table_lookup(c->styles, sn) : NULL;
        if (s && s->border >= 0) { for (int b = 0; b < 4; b++) cl->bdr[b] = s->border; if (s->border) any_border = TRUE; }
        if (s && s->shade) cl->shade = s->shade;
        g_free(cs); g_free(rs); g_free(sn);
        WBuild cb;
        wb_init(&cb, d, cl->buf);
        LCtx none = {0, 0};
        blocks(c, &cb, k, &none);
        wb_done(&cb);
        g_ptr_array_add(row->cells, cl);
      }
    }
    g_ptr_array_add(t->rows, row);
  }
  g_ptr_array_unref(rows);
  for (int b = 0; b < 6; b++) t->bdr[b] = any_border ? 4 : 0;
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *cl = row->cells->pdata[k];
      GString *x = g_string_new("<w:tcPr>");
      if (cl->span > 1) g_string_append_printf(x, "<w:gridSpan w:val=\"%d\"/>", cl->span);
      if (cl->vmerge) g_string_append(x, cl->vmerge == 1 ? "<w:vMerge w:val=\"restart\"/>" : "<w:vMerge/>");
      if (cl->bdr[0] >= 0) {
        g_string_append(x, "<w:tcBorders>");
        static const char *nm[] = {"top", "left", "bottom", "right"};
        for (int b = 0; b < 4; b++)
          if (cl->bdr[b] > 0) g_string_append_printf(x, "<w:%s w:val=\"single\" w:sz=\"%d\" w:space=\"0\" w:color=\"auto\"/>", nm[b], cl->bdr[b]);
          else g_string_append_printf(x, "<w:%s w:val=\"nil\"/>", nm[b]);
        g_string_append(x, "</w:tcBorders>");
      }
      if (cl->shade) g_string_append_printf(x, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%s\"/>", cl->shade);
      g_string_append(x, "</w:tcPr>");
      cl->tcpr = g_string_free(x, FALSE);
    }
  }
  int ncols = 0;
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    int n = 0;
    for (guint k = 0; k < row->cells->len; k++) n += ((WCell *)row->cells->pdata[k])->span;
    ncols = MAX(ncols, n);
  }
  while ((int)t->cols->len < ncols) { int w = text_w / MAX(1, ncols); g_array_append_val(t->cols, w); }
  t->tblpr = g_strdup_printf("<w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/>%s<w:tblLayout w:type=\"fixed\"/></w:tblPr>",
                             any_border ? "<w:tblBorders><w:top w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                                          "<w:left w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                                          "<w:bottom w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                                          "<w:right w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                                          "<w:insideH w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                                          "<w:insideV w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/></w:tblBorders>" : "");
  wtab_finish(t);
  WObj *o = wo_new(WO_TABLE);
  o->table = t;
  GtkTextTag *bt = wt_block(d, 0, 0);
  wb_obj(wb, o, &bt, 1);
  wb_para(wb, &bt, 1, NULL, 0);
  wo_unref(o);
}

static void blocks(Ctx *c, WBuild *wb, xmlNodePtr parent, LCtx *lc) {
  OD_XML_FOREACH(k, parent) {
    const char *nm = (const char *)k->name;
    if (!strcmp(nm, "p")) paragraph(c, wb, k, lc, FALSE);
    else if (!strcmp(nm, "h")) paragraph(c, wb, k, lc, TRUE);
    else if (!strcmp(nm, "list")) list(c, wb, k, lc, NULL);
    else if (!strcmp(nm, "table")) table(c, wb, k);
    else if (!strcmp(nm, "tracked-changes")) c->d->lost |= WL_CHANGES;
    else if (k->ns && k->ns->prefix && !strcmp((const char *)k->ns->prefix, "draw")) c->d->lost |= WL_SHAPES;
    else if (!strcmp(nm, "section") || !strcmp(nm, "index-body") || !strcmp(nm, "table-of-content") ||
             !strcmp(nm, "alphabetical-index") || !strcmp(nm, "illustration-index") || !strcmp(nm, "bibliography") ||
             !strcmp(nm, "user-index") || !strcmp(nm, "object-index") || !strcmp(nm, "table-index")) {
      char *sn = attr(k, "style-name");
      OStyle *s = sn ? g_hash_table_lookup(c->styles, sn) : NULL;
      if (s && s->cols) c->d->lost |= WL_COLUMNS;
      g_free(sn);
      blocks(c, wb, od_xml_is(k, "section") || od_xml_is(k, "index-body") ? k : od_xml_child(k, "index-body") ? od_xml_child(k, "index-body") : k, lc);
    }
  }
}

static const char *page_part(Ctx *c, xmlNodePtr m, const char *name, gboolean footer) {
  WDoc *d = c->d;
  xmlNodePtr n = od_xml_child(m, name);
  char *show = attr(n, "display");
  gboolean off = !n || !g_strcmp0(show, "false");
  g_free(show);
  if (off) return NULL;
  char *rid;
  WPart *p = wd_part_new(d, footer, &rid);
  WBuild wb;
  LCtx none = {0, 0};
  d->build_part = p;
  wb_init(&wb, d, p->flow->b);
  blocks(c, &wb, n, &none);
  wb_done(&wb);
  d->build_part = NULL;
  const char *r = g_intern_string(rid);
  g_free(rid);
  return r;
}

static void read_masters(Ctx *c, xmlNodePtr root) {
  WDoc *d = c->d;
  xmlNodePtr as = od_xml_child(root, "automatic-styles");
  OD_XML_FOREACH(m, od_xml_child(root, "master-styles")) {
    char *name = attr(m, "name"), *layout = attr(m, "page-layout-name");
    if (!od_xml_is(m, "master-page") || !name) { g_free(name); g_free(layout); continue; }
    Master *ms = g_new0(Master, 1);
    WSectNew *s = &ms->s;
    wd_sect_init(s);
    s->w = 11906; s->h = 16838;
    s->l = s->r = s->t = s->b = 1134;
    ms->next = attr(m, "next-style-name");
    int grow[2] = {0, 0};
    OD_XML_FOREACH(k, as) {
      char *n = od_xml_is(k, "page-layout") ? attr(k, "name") : NULL;
      gboolean match = n && !g_strcmp0(n, layout);
      g_free(n);
      if (!match) continue;
      xmlNodePtr pp = od_xml_child(k, "page-layout-properties");
      char *v;
      int x;
#define GET(a, field) if ((v = attr(pp, a))) { x = twips(v); if (x != WUNSET && x > 0) s->field = x; g_free(v); }
      GET("page-width", w);
      GET("page-height", h);
      GET("margin-left", l);
      GET("margin-right", r);
      GET("margin-top", t);
      GET("margin-bottom", b);
#undef GET
      xmlNodePtr co = od_xml_child(pp, "columns");
      if ((v = attr(co, "column-count"))) { s->ncol = CLAMP(atoi(v), 1, 12); g_free(v); }
      if ((v = attr(co, "column-gap"))) { if ((x = twips(v)) != WUNSET) s->gap = x; g_free(v); }
      s->line = co && od_xml_child(co, "column-sep");
      for (int f = 0; f < 2; f++) {
        xmlNodePtr h = od_xml_child(od_xml_child(k, f ? "footer-style" : "header-style"), "header-footer-properties");
        int mh = 0, gap = 0;
        if ((v = attr(h, "min-height")) || (v = attr(h, "height"))) { mh = twips(v); g_free(v); }
        if ((v = attr(h, f ? "margin-top" : "margin-bottom"))) { gap = twips(v); g_free(v); }
        grow[f] = MAX(mh == WUNSET ? 0 : mh, 280) + (gap == WUNSET ? 0 : gap);
      }
    }
    wd_sect_page(d, s);
    static const char *names[] = {"header", "header-first", "header-left", "footer", "footer-first", "footer-left"};
    for (int k = 0; k < 6; k++) s->rid[k] = page_part(c, m, names[k], k > 2);
    if (s->rid[2] || s->rid[5]) d->even_odd = TRUE;
    if (s->rid[1] || s->rid[4]) s->title = TRUE;
    s->hdr = s->t;
    s->ftr = s->b;
    if (s->rid[0]) s->t += grow[0];
    if (s->rid[3]) s->b += grow[1];
    g_hash_table_replace(c->masters, name, ms);
    g_free(layout);
  }
  const char *blank[2] = {NULL, NULL};
  GHashTableIter mi;
  gpointer mv;
  for (int f = 0; f < 2; f++) {
    gboolean any = FALSE;
    g_hash_table_iter_init(&mi, c->masters);
    while (g_hash_table_iter_next(&mi, NULL, &mv)) if (((Master *)mv)->s.rid[f * 3]) any = TRUE;
    g_hash_table_iter_init(&mi, c->masters);
    while (any && g_hash_table_iter_next(&mi, NULL, &mv)) {
      const char **r = &((Master *)mv)->s.rid[f * 3];
      if (*r) continue;
      if (!blank[f]) {
        char *rid;
        WPart *p = wd_part_new(d, f, &rid);
        wf_seal(p->flow);
        blank[f] = g_intern_string(rid);
        g_free(rid);
      }
      *r = blank[f];
    }
  }
  GHashTableIter it;
  gpointer v;
  g_hash_table_iter_init(&it, c->masters);
  while (g_hash_table_iter_next(&it, NULL, &v)) {
    WSectNew *s = &((Master *)v)->s;
    for (int f = 0; f < 6; f += 3) {
      if (d->even_odd && !s->rid[f + 2]) s->rid[f + 2] = s->rid[f];
      if (s->title && !s->rid[f + 1]) s->rid[f + 1] = s->rid[f];
    }
  }
}

static void free_master(gpointer p) { g_free(((Master *)p)->next); g_free(p); }

gboolean wodt_read(WDoc *d, const char *path, gboolean flat, GError **error) {
  OdZip *zip = flat ? NULL : od_zip_open(path, error);
  if (!zip && !flat) return FALSE;
  GBytes *cb = NULL;
  if (flat) {
    char *t;
    gsize n;
    if (!g_file_get_contents(path, &t, &n, error)) return FALSE;
    cb = g_bytes_new_take(t, n);
  } else cb = od_zip_get(zip, "content.xml");
  xmlDocPtr content = od_xml_parse(cb);
  if (!content) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("В файле нет текста документа"));
    if (cb) g_bytes_unref(cb);
    if (zip) od_zip_free(zip);
    return FALSE;
  }
  Ctx c = {d, zip, g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_style),
           g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL),
           g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free),
           g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_master), NULL, {0}};
  d->defaults.sz = 24;
  d->defaults.font = g_intern_string("Liberation Serif");
  d->pg_w = 11906; d->pg_h = 16838;
  d->mar_l = d->mar_r = d->mar_t = d->mar_b = 1134;
  GBytes *sb = flat ? NULL : od_zip_get(zip, "styles.xml");
  xmlDocPtr styles = od_xml_parse(sb);
  if (sb) g_bytes_unref(sb);
  ws_ensure_builtin(d, "Normal");
  wd_sect_init(&c.sect);
  c.sect.w = d->pg_w; c.sect.h = d->pg_h;
  c.sect.l = c.sect.r = c.sect.t = c.sect.b = 1134;
  if (styles) { read_styles_in(&c, xmlDocGetRootElement(styles)); read_masters(&c, xmlDocGetRootElement(styles)); }
  xmlNodePtr root = xmlDocGetRootElement(content);
  read_styles_in(&c, root);
  if (flat) read_masters(&c, root);
  GBytes *set = flat ? g_bytes_ref(cb) : od_zip_get(zip, "settings.xml");
  gsize sn = 0;
  const char *st = set ? g_bytes_get_data(set, &sn) : NULL, *item = st ? g_strstr_len(st, sn, "\"AddParaTableSpacing\"") : NULL;
  d->sp_sum = !item || !g_strstr_len(item, MIN(60, st + sn - item), ">false<");
  if (set) g_bytes_unref(set);
  g_bytes_unref(cb);
  WBuild wb;
  wb_init(&wb, d, d->buf);
  xmlNodePtr body = od_xml_child(root, "body");
  xmlNodePtr text = body ? od_xml_child(body, "text") : NULL;
  LCtx none = {0, 0};
  if (text) blocks(&c, &wb, text, &none);
  wb_done(&wb);
  wd_sect_page(d, &c.sect);
  d->body_sectpr = wd_sect_xml(d, &c.sect);
  wd_parts_prune(d);
  xmlFreeDoc(content);
  if (styles) xmlFreeDoc(styles);
  g_hash_table_unref(c.styles);
  g_hash_table_unref(c.lists);
  g_hash_table_unref(c.fonts);
  g_hash_table_unref(c.masters);
  g_free(c.master);
  if (zip) od_zip_free(zip);
  return TRUE;
}

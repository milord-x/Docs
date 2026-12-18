#include "textprint.h"
#include "i18n.h"
#include "util.h"
#include "mathtex.h"
#include "mdmath.h"
#include <md4c.h>
#include <math.h>
#include <string.h>

#define BODY 10.5
#define MONO 8.7
#define INK 0.0
#define SOFT .42
#define LEAD 1.3
#define PS ((double)PANGO_SCALE)

typedef struct { int a, z; char *url; } Link;
typedef struct { PangoLayout *lay; GArray *links; int head; int align; } Cell;
typedef enum { B_TEXT, B_CODE, B_RULE, B_IMAGE, B_TABLE, B_DRAWN } Kind;
typedef struct {
  Kind kind;
  PangoLayout *lay;
  GArray *links;
  double x, above, below;
  double lead;
  gboolean keep;
  int quote;
  char mark;
  PangoLayout *num;
  GdkPixbuf *pix; GBytes *jpeg;
  GPtrArray *rows;
  TprDrawn *dr;
} Block;

typedef enum { S_LINE, S_FILL, S_STROKE, S_IMAGE, S_LINK, S_MARK, S_DRAWN } StepKind;
typedef struct {
  StepKind k;
  double x, y, w, h, grey;
  PangoLayoutLine *line;
  GdkPixbuf *pix; GBytes *jpeg;
  char *url;
  char mark;
  TprDrawn *dr;
} Step;

struct TextPrint {
  PangoContext *ctx;
  char *sans, *fixed;
  double w, h, m, bottom;
  GPtrArray *blocks;
  GPtrArray *pages;
  GArray *cur;
  double y;
  char *text;
  gboolean plain, mono;
  GArray *starts;
  PangoLayout *pl;
  double line_h, base, char_w;
  int cols;
  GPtrArray *drawns;
};
typedef struct { gsize at; int sub; } Start;

static PangoFontDescription *font(const char *family, double size, int weight, gboolean italic) {
  PangoFontDescription *f = pango_font_description_new();
  pango_font_description_set_family(f, family);
  pango_font_description_set_absolute_size(f, size * PANGO_SCALE);
  pango_font_description_set_weight(f, weight);
  if (italic) pango_font_description_set_style(f, PANGO_STYLE_ITALIC);
  return f;
}

static PangoLayout *layout(TextPrint *p, const char *family, double size, int weight, gboolean italic, const char *text, int len) {
  PangoLayout *l = pango_layout_new(p->ctx);
  PangoFontDescription *f = font(family, size, weight, italic);
  pango_layout_set_font_description(l, f);
  pango_font_description_free(f);
  pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_text(l, text, len);
  return l;
}

static char *family_of(const char *key, const char *rest) {
  char *s = od_setting_string(key, "");
  if (strpbrk(s, "\"\\;{}")) *s = 0;
  char *r = *s ? g_strconcat(s, ",", rest, NULL) : g_strdup(rest);
  g_free(s);
  return r;
}

TprDrawn *tpr_drawn_new(void) { return g_new0(TprDrawn, 1); }
void tpr_drawn_free(TprDrawn *d) { if (!d) return; if (d->free) d->free(d); g_free(d); }

static void math_draw(TprDrawn *d, cairo_t *cr, double x, double base) { od_math_draw(d->data, cr, x, base); }
static void math_free(TprDrawn *d) { od_math_free(d->data); }

static TprDrawn *math_drawn(const char *tex, gssize len, gboolean display, double size) {
  OdMath *m = od_math_new(tex, len, display, size);
  if (od_math_failed(m)) { od_math_free(m); return NULL; }
  TprDrawn *d = tpr_drawn_new();
  od_math_extents(m, &d->w, &d->ascent, &d->descent);
  d->data = m;
  d->draw = math_draw;
  d->free = math_free;
  return d;
}

static TprDrawn *math_fence(const char *lang, const char *body, gsize len, double width, double size) { return math_drawn(body, len, TRUE, size); }

static struct { char *lang; TprFenceFunc make; } fences[16];
void tpr_add_fence(const char *lang, TprFenceFunc make) {
  for (int i = 0; i < 16; i++)
    if (!fences[i].lang || !g_ascii_strcasecmp(fences[i].lang, lang)) {
      if (!fences[i].lang) fences[i].lang = g_strdup(lang);
      fences[i].make = make;
      return;
    }
}
static TprFenceFunc fence_of(const char *lang) {
  if (!g_ascii_strcasecmp(lang, "math")) return math_fence;
  for (int i = 0; i < 16 && fences[i].lang; i++) if (!g_ascii_strcasecmp(fences[i].lang, lang)) return fences[i].make;
  return NULL;
}

static gpointer drawn_same(gconstpointer p) { return (gpointer)p; }
static void drawn_shape(cairo_t *cr, PangoAttrShape *a, gboolean path, gpointer data) {
  TprDrawn *d = a->data;
  if (path || !d || !d->draw) return;
  double x, y;
  cairo_get_current_point(cr, &x, &y);
  cairo_save(cr);
  d->draw(d, cr, x + .5, y);
  cairo_restore(cr);
}

typedef struct {
  TextPrint *p;
  const char *dir;
  GString *t;
  PangoAttrList *al;
  GArray *links, *open;
  int head;
  gboolean code, html, any;
  int depth, quote;
  GArray *ol;
  GArray *tight;
  char mark;
  int number;
  gboolean done;
  GString *alt;
  char *src;
  GPtrArray *rows, *row;
  gboolean in_cell, head_row;
  int align;
  GPtrArray *maths;
  TprFenceFunc fence;
  char *fence_lang;
  GString *fence_text;
} Md;
typedef struct { MD_SPANTYPE k; int at; char *url; } Open;

static void link_clear(gpointer p) { g_free(((Link *)p)->url); }
static void cell_free(gpointer p) { Cell *c = p; g_object_unref(c->lay); if (c->links) g_array_unref(c->links); g_free(c); }
static void block_free(gpointer q) {
  Block *b = q;
  g_clear_object(&b->lay); g_clear_object(&b->num); g_clear_object(&b->pix);
  if (b->links) g_array_unref(b->links);
  if (b->jpeg) g_bytes_unref(b->jpeg);
  if (b->rows) g_ptr_array_unref(b->rows);
  g_free(b);
}

static void text_start(Md *m) {
  g_string_truncate(m->t, 0);
  if (m->al) pango_attr_list_unref(m->al);
  m->al = pango_attr_list_new();
  pango_attr_list_insert(m->al, pango_attr_insert_hyphens_new(FALSE));
  if (m->links) g_array_unref(m->links);
  m->links = g_array_new(FALSE, FALSE, sizeof(Link));
  g_array_set_clear_func(m->links, link_clear);
  for (guint i = 0; i < m->open->len; i++) g_array_index(m->open, Open, i).at = 0;
}

static void attr(Md *m, PangoAttribute *a, int s) { a->start_index = s; a->end_index = m->t->len; pango_attr_list_insert(m->al, a); }

static void span_end(Md *m, Open *o) {
  if ((int)m->t->len <= o->at) return;
  switch (o->k) {
  case MD_SPAN_EM: attr(m, pango_attr_style_new(PANGO_STYLE_ITALIC), o->at); break;
  case MD_SPAN_STRONG: attr(m, pango_attr_weight_new(PANGO_WEIGHT_BOLD), o->at); break;
  case MD_SPAN_U: attr(m, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE), o->at); break;
  case MD_SPAN_DEL: attr(m, pango_attr_strikethrough_new(TRUE), o->at); break;
  case MD_SPAN_CODE:
    attr(m, pango_attr_family_new(m->p->fixed), o->at);
    attr(m, pango_attr_scale_new(.88), o->at);
    attr(m, pango_attr_background_new(0xF0F0, 0xF0F0, 0xF0F0), o->at);
    break;
  case MD_SPAN_A: {
    attr(m, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE), o->at);
    attr(m, pango_attr_foreground_new(0x1414, 0x4848, 0x9C9C), o->at);
    Link l = {o->at, m->t->len, g_strdup(o->url)};
    g_array_append_val(m->links, l);
    break;
  }
  default: break;
  }
}

static Block *add(Md *m, Kind k) {
  Block *b = g_new0(Block, 1);
  b->kind = k;
  b->lead = LEAD;
  b->x = m->quote * 14 + m->depth * 18;
  b->quote = m->quote;
  g_ptr_array_add(m->p->blocks, b);
  return b;
}

static void flush_as(Md *m, gboolean empty) {
  static const double hs[] = {20, 16, 13.5, 12, 11, 10.5};
  if (m->in_cell) return;
  if (m->html && m->t->len) {
    static GRegex *re;
    if (!re) re = g_regex_new("<!--.*?(-->|$)|<(script|style)\\b.*?(</\\2>|$)|<[^>]*>", G_REGEX_DOTALL | G_REGEX_CASELESS | G_REGEX_OPTIMIZE, 0, NULL);
    char *w = g_regex_replace_literal(re, m->t->str, m->t->len, 0, "", 0, NULL);
    g_string_assign(m->t, w ? g_strstrip(w) : "");
    g_free(w);
  }
  while (m->t->len && strchr(" \n", m->t->str[m->t->len - 1])) g_string_truncate(m->t, m->t->len - 1);
  if (!m->t->len && !(empty && m->mark && !m->any)) { text_start(m); return; }
  for (guint i = 0; i < m->open->len; i++) span_end(m, &g_array_index(m->open, Open, i));
  Block *b = add(m, m->code ? B_CODE : B_TEXT);
  gboolean tight = m->depth && m->tight->len && g_array_index(m->tight, gboolean, m->tight->len - 1);
  b->below = m->head ? 5 : m->code ? 10 : tight ? 2.5 : 7;
  if (m->code) { b->above = 4; b->lead = 1.25; }
  if (m->head) {
    b->above = m->p->blocks->len == 1 ? 0 : m->head <= 2 ? 14 : 9;
    b->keep = TRUE;
    b->lead = 1.2;
  }
  double size = m->head ? hs[m->head - 1] : m->code ? MONO : BODY;
  if (m->done && !m->head && m->t->len) attr(m, pango_attr_foreground_new(0x6B6B, 0x6B6B, 0x6B6B), 0);
  b->lay = layout(m->p, m->code ? m->p->fixed : m->p->sans, size, m->head ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, m->quote && !m->code && !m->head, m->t->str, m->t->len);
  pango_layout_set_attributes(b->lay, m->al);
  b->links = g_array_ref(m->links);
  if (m->mark && !m->any) {
    b->mark = m->mark;
    if (m->mark == 'n') { char n[16]; g_snprintf(n, sizeof n, "%d.", m->number); b->num = layout(m->p, m->p->sans, BODY, PANGO_WEIGHT_NORMAL, FALSE, n, -1); }
  }
  m->any = TRUE;
  text_start(m);
}

static void flush(Md *m) { flush_as(m, FALSE); }

static void drawn_block(Md *m, TprDrawn *d) {
  flush(m);
  g_ptr_array_add(m->p->drawns, d);
  Block *b = add(m, B_DRAWN);
  b->dr = d;
  b->above = 3;
  b->below = 7;
  m->any = TRUE;
}

static double text_size(Md *m) {
  static const double hs[] = {20, 16, 13.5, 12, 11, 10.5};
  return m->in_cell ? 9 : m->head ? hs[m->head - 1] : m->code ? MONO : BODY;
}

static void words(Md *m, const char *s, gsize n) {
  gsize from = 0;
  for (gsize i = 0; i < n; i++) {
    int bytes, kind, v;
    if ((guchar)s[i] != 0xEE || (v = od_md_mark_at(s + i, n - i, &bytes, &kind)) < 0) continue;
    g_string_append_len(m->t, s + from, i - from);
    from = i + bytes;
    i += bytes - 1;
    if (kind != 'm' || !m->maths || v >= (int)m->maths->len) continue;
    OdMdMath *x = m->maths->pdata[v];
    gboolean display = x->display && !m->in_cell && !m->head;
    TprDrawn *d = math_drawn(x->tex, -1, display, text_size(m));
    if (!d) {
      int at = m->t->len;
      g_string_append(m->t, x->tex);
      attr(m, pango_attr_family_new(m->p->fixed), at);
      attr(m, pango_attr_foreground_new(0x6B6B, 0x6B6B, 0x6B6B), at);
      continue;
    }
    if (display) { drawn_block(m, d); continue; }
    g_ptr_array_add(m->p->drawns, d);
    int at = m->t->len;
    g_string_append(m->t, "\xEF\xBF\xBC");
    PangoRectangle r = {0, (int)(-d->ascent * PANGO_SCALE), (int)((d->w + 1) * PANGO_SCALE), (int)((d->ascent + d->descent) * PANGO_SCALE)};
    attr(m, pango_attr_shape_new_with_data(&r, &r, d, drawn_same, NULL), at);
  }
  if (n > from) g_string_append_len(m->t, s + from, n - from);
}

static void image(Md *m) {
  GBytes *raw = NULL;
  if (g_str_has_prefix(m->src, "data:")) {
    const char *c = strstr(m->src, ";base64,");
    gsize n = 0;
    guchar *d = c ? g_base64_decode(c + 8, &n) : NULL;
    if (d) raw = g_bytes_new_take(d, n);
  } else if (!strstr(m->src, "://")) {
    char *un = g_uri_unescape_string(m->src, NULL), *path = g_path_is_absolute(un ? un : m->src) ? g_strdup(un ? un : m->src) : g_build_filename(m->dir, un ? un : m->src, NULL), *d;
    gsize n;
    if (g_file_test(path, G_FILE_TEST_IS_REGULAR) && g_file_get_contents(path, &d, &n, NULL)) raw = g_bytes_new_take(d, n);
    g_free(path);
    g_free(un);
  }
  GInputStream *in = raw ? g_memory_input_stream_new_from_bytes(raw) : NULL;
  GdkPixbuf *pb = in ? gdk_pixbuf_new_from_stream(in, NULL, NULL) : NULL;
  if (in) g_object_unref(in);
  if (pb && !m->in_cell) {
    flush(m);
    Block *b = add(m, B_IMAGE);
    b->above = 2;
    b->below = 8;
    gsize n;
    const guchar *d = g_bytes_get_data(raw, &n);
    const char *turn = gdk_pixbuf_get_option(pb, "orientation");
    if (n > 3 && d[0] == 0xFF && d[1] == 0xD8 && gdk_pixbuf_get_n_channels(pb) == 3 && (!turn || !strcmp(turn, "1"))) b->jpeg = g_bytes_ref(raw);
    b->pix = gdk_pixbuf_apply_embedded_orientation(pb);
    m->any = TRUE;
  } else {
    int at = m->t->len;
    g_string_append_printf(m->t, "[%s]", m->alt->len ? m->alt->str : g_str_has_prefix(m->src, "data:") ? "…" : m->src);
    attr(m, pango_attr_foreground_new(0x6B6B, 0x6B6B, 0x6B6B), at);
  }
  g_clear_object(&pb);
  if (raw) g_bytes_unref(raw);
}

static int enter_block(MD_BLOCKTYPE type, void *detail, void *ud) {
  Md *m = ud;
  switch (type) {
  case MD_BLOCK_H: flush(m); m->head = ((MD_BLOCK_H_DETAIL *)detail)->level; break;
  case MD_BLOCK_P: flush(m); break;
  case MD_BLOCK_QUOTE: flush(m); m->quote++; break;
  case MD_BLOCK_CODE: {
    flush(m);
    MD_BLOCK_CODE_DETAIL *c = detail;
    char *lang = c->lang.size ? g_strndup(c->lang.text, MIN(c->lang.size, 32)) : NULL;
    if (lang) lang[strcspn(lang, " {,")] = 0;
    if (lang && (m->fence = fence_of(lang))) { m->fence_lang = lang; m->fence_text = g_string_new(NULL); break; }
    g_free(lang);
    m->code = TRUE;
    break;
  }
  case MD_BLOCK_HTML: flush(m); m->html = TRUE; break;
  case MD_BLOCK_UL:
  case MD_BLOCK_OL: {
    flush(m);
    int n = type == MD_BLOCK_OL ? (int)((MD_BLOCK_OL_DETAIL *)detail)->start : -1;
    gboolean t = type == MD_BLOCK_OL ? ((MD_BLOCK_OL_DETAIL *)detail)->is_tight : ((MD_BLOCK_UL_DETAIL *)detail)->is_tight;
    g_array_append_val(m->ol, n);
    g_array_append_val(m->tight, t);
    m->depth++;
    break;
  }
  case MD_BLOCK_LI: {
    MD_BLOCK_LI_DETAIL *li = detail;
    flush(m);
    int *n = &g_array_index(m->ol, int, m->ol->len - 1);
    m->done = li->is_task && (li->task_mark == 'x' || li->task_mark == 'X');
    m->mark = li->is_task ? (m->done ? 'x' : 't') : *n >= 0 ? 'n' : m->depth == 1 ? 'o' : m->depth == 2 ? 'c' : 's';
    if (*n >= 0) m->number = (*n)++;
    m->any = FALSE;
    break;
  }
  case MD_BLOCK_HR: { flush(m); Block *b = add(m, B_RULE); b->above = b->below = 8; break; }
  case MD_BLOCK_TABLE: flush(m); m->rows = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref); break;
  case MD_BLOCK_THEAD: m->head_row = TRUE; break;
  case MD_BLOCK_TBODY: m->head_row = FALSE; break;
  case MD_BLOCK_TR: m->row = g_ptr_array_new_with_free_func(cell_free); g_ptr_array_add(m->rows, m->row); break;
  case MD_BLOCK_TH:
  case MD_BLOCK_TD: text_start(m); m->in_cell = TRUE; m->align = ((MD_BLOCK_TD_DETAIL *)detail)->align; break;
  default: break;
  }
  return 0;
}

static int leave_block(MD_BLOCKTYPE type, void *detail, void *ud) {
  Md *m = ud;
  switch (type) {
  case MD_BLOCK_H: flush(m); m->head = 0; break;
  case MD_BLOCK_P: flush(m); break;
  case MD_BLOCK_QUOTE: flush(m); m->quote--; break;
  case MD_BLOCK_CODE:
    if (m->fence) {
      TprFenceFunc make = m->fence;
      m->fence = NULL;
      TprDrawn *d = make(m->fence_lang, m->fence_text->str, m->fence_text->len, m->p->w - 2 * m->p->m - (m->quote * 14 + m->depth * 18), BODY);
      if (d) drawn_block(m, d);
      else {
        m->code = TRUE;
        g_string_append_len(m->t, m->fence_text->str, m->fence_text->len);
        flush(m);
        m->code = FALSE;
      }
      g_string_free(m->fence_text, TRUE);
      m->fence_text = NULL;
      g_clear_pointer(&m->fence_lang, g_free);
      break;
    }
    flush(m); m->code = FALSE; break;
  case MD_BLOCK_HTML: flush(m); m->html = FALSE; break;
  case MD_BLOCK_UL:
  case MD_BLOCK_OL:
    flush(m);
    m->depth--;
    g_array_set_size(m->ol, m->ol->len - 1);
    g_array_set_size(m->tight, m->tight->len - 1);
    if (!m->depth && m->p->blocks->len) { Block *b = g_ptr_array_index(m->p->blocks, m->p->blocks->len - 1); b->below = MAX(b->below, 8); }
    break;
  case MD_BLOCK_LI: flush_as(m, TRUE); m->mark = 0; m->done = FALSE; m->any = TRUE; break;
  case MD_BLOCK_TH:
  case MD_BLOCK_TD: {
    Cell *c = g_new0(Cell, 1);
    c->lay = layout(m->p, m->p->sans, 9, m->head_row ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, FALSE, m->t->str, m->t->len);
    pango_layout_set_attributes(c->lay, m->al);
    pango_layout_set_alignment(c->lay, m->align == MD_ALIGN_CENTER ? PANGO_ALIGN_CENTER : m->align == MD_ALIGN_RIGHT ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
    c->links = g_array_ref(m->links);
    c->head = m->head_row;
    g_ptr_array_add(m->row, c);
    m->in_cell = FALSE;
    text_start(m);
    break;
  }
  case MD_BLOCK_TABLE: { Block *b = add(m, B_TABLE); b->above = 2; b->below = 10; b->rows = m->rows; m->rows = NULL; break; }
  default: break;
  }
  return 0;
}

static int enter_span(MD_SPANTYPE type, void *detail, void *ud) {
  Md *m = ud;
  if (type == MD_SPAN_IMG) {
    MD_SPAN_IMG_DETAIL *i = detail;
    if (m->alt) return 0;
    m->alt = g_string_new(NULL);
    m->src = g_strndup(i->src.text ? i->src.text : "", i->src.size);
    return 0;
  }
  Open o = {type, m->t->len, NULL};
  if (type == MD_SPAN_A) { MD_SPAN_A_DETAIL *a = detail; o.url = g_strndup(a->href.text ? a->href.text : "", a->href.size); }
  g_array_append_val(m->open, o);
  return 0;
}

static int leave_span(MD_SPANTYPE type, void *detail, void *ud) {
  Md *m = ud;
  if (type == MD_SPAN_IMG) {
    if (!m->alt) return 0;
    image(m);
    g_string_free(m->alt, TRUE);
    m->alt = NULL;
    g_clear_pointer(&m->src, g_free);
    return 0;
  }
  if (!m->open->len) return 0;
  Open *o = &g_array_index(m->open, Open, m->open->len - 1);
  span_end(m, o);
  g_free(o->url);
  g_array_set_size(m->open, m->open->len - 1);
  return 0;
}

static int md_text(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size, void *ud) {
  Md *m = ud;
  if (m->alt) { g_string_append_len(m->alt, text, size); return 0; }
  if (m->fence_text) { g_string_append_len(m->fence_text, text, size); return 0; }
  switch (type) {
  case MD_TEXT_BR: g_string_append(m->t, "\xE2\x80\xA8"); break;
  case MD_TEXT_SOFTBR: g_string_append_c(m->t, ' '); break;
  case MD_TEXT_ENTITY: { char *e = od_md_entity(text, size); g_string_append(m->t, e); g_free(e); break; }
  case MD_TEXT_NULLCHAR: g_string_append(m->t, "\xEF\xBF\xBD"); break;
  case MD_TEXT_HTML:
    if (size >= 3 && !g_ascii_strncasecmp(text, "<br", 3)) g_string_append(m->t, "\xE2\x80\xA8");
    else if (m->html) g_string_append_len(m->t, text, size);
    break;
  case MD_TEXT_NORMAL: words(m, text, size); break;
  default: g_string_append_len(m->t, text, size); break;
  }
  return 0;
}

static void read_md(TextPrint *p, const TextPrintSetup *s) {
  Md m = {.p = p, .dir = s->dir};
  m.t = g_string_new(NULL);
  m.open = g_array_new(FALSE, FALSE, sizeof(Open));
  m.ol = g_array_new(FALSE, FALSE, sizeof(int));
  m.tight = g_array_new(FALSE, FALSE, sizeof(gboolean));
  text_start(&m);
  MD_PARSER q = {0};
  q.flags = MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH | MD_FLAG_TASKLISTS | MD_FLAG_PERMISSIVEURLAUTOLINKS | MD_FLAG_PERMISSIVEWWWAUTOLINKS | MD_FLAG_PERMISSIVEEMAILAUTOLINKS;
  q.enter_block = enter_block;
  q.leave_block = leave_block;
  q.enter_span = enter_span;
  q.leave_span = leave_span;
  q.text = md_text;
  char *prepared = od_md_math_prepare(s->text, &m.maths);
  const char *text = prepared ? prepared : s->text;
  md_parse(text, strlen(text), &q, &m);
  flush(&m);
  g_free(prepared);
  if (m.maths) g_ptr_array_unref(m.maths);
  if (m.fence_text) g_string_free(m.fence_text, TRUE);
  g_free(m.fence_lang);
  for (guint i = 0; i < m.open->len; i++) g_free(g_array_index(m.open, Open, i).url);
  g_string_free(m.t, TRUE);
  pango_attr_list_unref(m.al);
  g_array_unref(m.links);
  g_array_unref(m.open);
  g_array_unref(m.ol);
  g_array_unref(m.tight);
  if (m.rows) g_ptr_array_unref(m.rows);
}

static void step_clear(gpointer p) {
  Step *s = p;
  if (s->line) pango_layout_line_unref(s->line);
}

static void page_new(TextPrint *p) {
  p->cur = g_array_new(FALSE, TRUE, sizeof(Step));
  g_array_set_clear_func(p->cur, step_clear);
  g_ptr_array_add(p->pages, p->cur);
  p->y = p->m;
}

static void put(TextPrint *p, Step s) { g_array_append_val(p->cur, s); }
static gboolean top(TextPrint *p) { return p->y <= p->m + .01; }

typedef struct { PangoLayoutLine *line; double x, base, h; } Line;

static double lines_of(PangoLayout *l, double width, double lead, GArray *out) {
  pango_layout_set_width(l, MAX(10, width) * PANGO_SCALE);
  PangoLayoutIter *it = pango_layout_get_iter(l);
  double sum = 0;
  do {
    PangoRectangle r;
    pango_layout_iter_get_line_extents(it, NULL, &r);
    double h = r.height / PS * lead / 1.2, asc = (pango_layout_iter_get_baseline(it) - r.y) / PS;
    Line q = {pango_layout_iter_get_line(it), r.x / PS, asc + (h - r.height / PS) / 2, h};
    if (out) { pango_layout_line_ref(q.line); g_array_append_val(out, q); }
    sum += h;
  } while (pango_layout_iter_next_line(it));
  pango_layout_iter_free(it);
  return sum;
}

static GArray *lines_new(void) { return g_array_new(FALSE, FALSE, sizeof(Line)); }

static void put_line(TextPrint *p, Line *q, double x, double y, GArray *links) {
  put(p, (Step){.k = S_LINE, .x = x + q->x, .y = y + q->base, .line = pango_layout_line_ref(q->line)});
  for (guint i = 0; links && i < links->len; i++) {
    Link *l = &g_array_index(links, Link, i);
    int s = q->line->start_index, e = s + q->line->length, *r, n;
    if (!l->url || l->z <= s || l->a >= e) continue;
    pango_layout_line_get_x_ranges(q->line, MAX(s, l->a), MIN(e, l->z), &r, &n);
    for (int k = 0; k < n; k++) put(p, (Step){.k = S_LINK, .x = x + r[2 * k] / PS, .y = y, .w = (r[2 * k + 1] - r[2 * k]) / PS, .h = q->h, .url = l->url});
    g_free(r);
  }
}

static void bars(TextPrint *p, Block *b, double y, double h) { for (int i = 0; i < b->quote; i++) put(p, (Step){.k = S_FILL, .x = p->m + i * 14 + 1, .y = y, .w = 2, .h = h, .grey = .78}); }

static void text_block(TextPrint *p, Block *b, double need, double tail) {
  double pad = b->kind == B_CODE ? 7 : 0, x = p->m + b->x, w = p->w - 2 * p->m - b->x;
  GArray *l = lines_new();
  double all = lines_of(b->lay, w - 2 * pad, b->lead, l);
#define L(i) (&g_array_index(l, Line, i))
  int n = l->len;
  if (!top(p)) {
    double first = L(0)->h + (n == 2 || n == 3 ? L(1)->h : 0) + (n == 3 ? L(2)->h : 0) + (n > 3 ? L(1)->h : 0);
    if (b->keep) first = all + need;
    if (p->y + 2 * pad + first > p->bottom && first < (p->bottom - p->m) * (b->keep ? .95 : .6)) page_new(p);
  }
  for (int i = 0; i < n; ) {
    int k = i;
    double h = 0, room = p->bottom - p->y - 2 * pad;
    while (k < n && (h + L(k)->h <= room + .01 || k == i)) h += L(k++)->h;
    if (k - i == 1 && h > room && !top(p)) { page_new(p); continue; }
    if (k == n - 1 && k - i > 2) h -= L(--k)->h;
    if (k == n && tail > 0 && p->y + h + 2 * pad + tail > p->bottom + .01 && !top(p)) {
      if (k - i == 1) { page_new(p); continue; }
      h -= L(--k)->h;
    }
    if (b->kind == B_CODE) put(p, (Step){.k = S_FILL, .x = x, .y = p->y, .w = w, .h = h + 2 * pad, .grey = .958});
    bars(p, b, p->y, h + 2 * pad);
    double y = p->y + pad;
    if (!i && b->mark) {
      double mid = y + L(0)->base;
      if (b->num) {
        PangoLayoutLine *q = pango_layout_get_line_readonly(b->num, 0);
        int nw;
        pango_layout_get_size(b->num, &nw, NULL);
        put(p, (Step){.k = S_LINE, .x = x - 5 - nw / PS, .y = mid, .line = pango_layout_line_ref(q)});
      } else put(p, (Step){.k = S_MARK, .x = x - 10, .y = mid - BODY * .34, .mark = b->mark});
    }
    for (; i < k; i++) { put_line(p, L(i), x + pad, y, b->links); y += L(i)->h; }
    p->y = y + pad;
    if (i < n) page_new(p);
  }
  for (int i = 0; i < n; i++) pango_layout_line_unref(L(i)->line);
#undef L
  g_array_unref(l);
}

static void image_block(TextPrint *p, Block *b) {
  double x = p->m + b->x, w = p->w - 2 * p->m - b->x, full = p->bottom - p->m;
  double iw = gdk_pixbuf_get_width(b->pix) * .75, ih = gdk_pixbuf_get_height(b->pix) * .75, k = MIN(1, MIN(w / iw, full / ih));
  double left = p->bottom - p->y;
  if (ih * k > left && ih * k * .7 <= left) k = left / ih;
  if (ih * k > left + .01 && !top(p)) page_new(p);
  bars(p, b, p->y, ih * k);
  put(p, (Step){.k = S_IMAGE, .x = x, .y = p->y, .w = iw * k, .h = ih * k, .pix = b->pix, .jpeg = b->jpeg});
  p->y += ih * k;
}

#define PADX 5
#define PADY 3.5

static double *columns(Block *b, int n, double room) {
  double *min = g_new0(double, n), *nat = g_new0(double, n), *w = g_new0(double, n), smin = 0, snat = 0;
  for (guint r = 0; r < b->rows->len; r++) {
    GPtrArray *row = b->rows->pdata[r];
    for (guint c = 0; c < row->len; c++) {
      PangoLayout *l = ((Cell *)row->pdata[c])->lay;
      int a;
      pango_layout_set_width(l, -1);
      pango_layout_get_size(l, &a, NULL);
      nat[c] = MAX(nat[c], a / PS + 2 * PADX + 1);
      pango_layout_set_wrap(l, PANGO_WRAP_WORD);
      pango_layout_set_width(l, 0);
      pango_layout_get_size(l, &a, NULL);
      pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
      min[c] = MAX(min[c], MIN(a / PS + 2 * PADX + 1, room * .5));
    }
  }
  for (int c = 0; c < n; c++) { min[c] = MAX(min[c], 2 * PADX + 8); nat[c] = MAX(nat[c], min[c]); smin += min[c]; snat += nat[c]; }
  for (int c = 0; c < n; c++) w[c] = snat <= room ? nat[c] : smin >= room ? min[c] * room / smin : min[c] + (room - smin) * (nat[c] - min[c]) / MAX(1, snat - smin);
  g_free(min);
  g_free(nat);
  return w;
}

static void table_block(TextPrint *p, Block *b) {
  int n = 0, nr = b->rows->len;
  for (int r = 0; r < nr; r++) n = MAX(n, (int)((GPtrArray *)b->rows->pdata[r])->len);
  if (!n) return;
  double x0 = p->m + b->x, full = p->bottom - p->m, head_h = 0, sum = 0, *w = columns(b, n, p->w - 2 * p->m - b->x);
  for (int c = 0; c < n; c++) sum += w[c];
  for (int r = 0, again = -1; r < nr; ) {
    GPtrArray *row = b->rows->pdata[r];
    GArray **l = g_new0(GArray *, row->len);
    int *at = g_new0(int, row->len);
    double h = 0;
    gboolean head = row->len && ((Cell *)row->pdata[0])->head;
    for (guint c = 0; c < row->len; c++) { l[c] = lines_new(); double ch = lines_of(((Cell *)row->pdata[c])->lay, w[c] - 2 * PADX, LEAD, l[c]) + 2 * PADY; h = MAX(h, ch); }
    if (head) head_h = h;
    if (!top(p) && p->y + h + (head ? 18 : 0) > p->bottom && (h <= full - head_h || p->bottom - p->y < full * .3)) {
      page_new(p);
      if (!head && head_h > 0 && head_h < full * .4 && again != r) {
        again = r;
        for (guint c = 0; c < row->len; c++) { for (guint i = 0; i < l[c]->len; i++) pango_layout_line_unref(g_array_index(l[c], Line, i).line); g_array_unref(l[c]); }
        g_free(l); g_free(at);
        row = b->rows->pdata[0];
        l = g_new0(GArray *, row->len); at = g_new0(int, row->len);
        for (guint c = 0; c < row->len; c++) { l[c] = lines_new(); lines_of(((Cell *)row->pdata[c])->lay, w[c] - 2 * PADX, LEAD, l[c]); }
        h = head_h;
        head = TRUE;
        r--;
      }
    }
    for (gboolean more = TRUE; more; ) {
      double room = p->bottom - p->y - 2 * PADY, used = 0;
      more = FALSE;
      int *to = g_new0(int, row->len);
      for (guint c = 0; c < row->len; c++) {
        double s = 0;
        int i = at[c];
        for (; i < (int)l[c]->len; i++) { double lh = g_array_index(l[c], Line, i).h; if (s + lh > room + .01 && i > at[c]) break; s += lh; }
        to[c] = i;
        if (i < (int)l[c]->len) more = TRUE;
        used = MAX(used, s);
      }
      double rh = used + 2 * PADY, x = x0;
      if (head) put(p, (Step){.k = S_FILL, .x = x0, .y = p->y, .w = sum, .h = rh, .grey = .93});
      for (int c = 0; c < n; c++) {
        double y = p->y + PADY;
        if (c < (int)row->len) for (int i = at[c]; i < to[c]; i++) { Line *q = &g_array_index(l[c], Line, i); put_line(p, q, x + PADX, y, ((Cell *)row->pdata[c])->links); y += q->h; }
        put(p, (Step){.k = S_STROKE, .x = x, .y = p->y, .w = w[c], .h = rh, .grey = .72});
        x += w[c];
        if (c < (int)row->len) at[c] = to[c];
      }
      g_free(to);
      p->y += rh;
      if (more) page_new(p);
    }
    for (guint c = 0; c < row->len; c++) { for (guint i = 0; i < l[c]->len; i++) pango_layout_line_unref(g_array_index(l[c], Line, i).line); g_array_unref(l[c]); }
    g_free(l);
    g_free(at);
    r++;
  }
  g_free(w);
}

static void drawn_place(TextPrint *p, Block *b) {
  TprDrawn *d = b->dr;
  double x = p->m + b->x, w = p->w - 2 * p->m - b->x, full = p->bottom - p->m, h = d->ascent + d->descent;
  double k = MIN(1, MIN(d->w > 0 ? w / d->w : 1, h > 0 ? full / h : 1));
  if (p->y + h * k > p->bottom + .01 && !top(p)) page_new(p);
  bars(p, b, p->y, h * k);
  put(p, (Step){.k = S_DRAWN, .x = x + (w - d->w * k) / 2, .y = p->y + d->ascent * k, .w = k, .dr = d});
  p->y += h * k;
}

static double first_lines(Block *b, double width) {
  GArray *l = lines_new();
  lines_of(b->lay, width, b->lead, l);
  double h = 0;
  for (guint i = 0; i < l->len; i++) { if (i < 2) h += g_array_index(l, Line, i).h; pango_layout_line_unref(g_array_index(l, Line, i).line); }
  g_array_unref(l);
  return h;
}

static double start_of(TextPrint *p, Block *b) {
  double w = p->w - 2 * p->m - b->x, full = p->bottom - p->m;
  switch (b->kind) {
  case B_RULE: return 1;
  case B_DRAWN: {
    TprDrawn *d = b->dr;
    double h = d->ascent + d->descent;
    return h * MIN(1, MIN(d->w > 0 ? w / d->w : 1, h > 0 ? full / h : 1));
  }
  case B_IMAGE: {
    double iw = gdk_pixbuf_get_width(b->pix) * .75, ih = gdk_pixbuf_get_height(b->pix) * .75;
    return ih * MIN(1, MIN(w / iw, full / ih));
  }
  case B_TABLE: {
    int n = 0;
    for (guint r = 0; r < b->rows->len; r++) n = MAX(n, (int)((GPtrArray *)b->rows->pdata[r])->len);
    if (!n) return 0;
    double *cw = columns(b, n, w), sum = 0;
    for (guint r = 0; r < b->rows->len && r < 2; r++) {
      GPtrArray *row = b->rows->pdata[r];
      double h = 0;
      for (guint c = 0; c < row->len; c++) h = MAX(h, lines_of(((Cell *)row->pdata[c])->lay, cw[c] - 2 * PADX, LEAD, NULL) + 2 * PADY);
      sum += h;
    }
    g_free(cw);
    return sum;
  }
  case B_CODE: return b->lay ? first_lines(b, w - 14) + 14 : 0;
  default: return b->lay ? (b->keep ? lines_of(b->lay, w, b->lead, NULL) : first_lines(b, w)) : 0;
  }
}

static double keep_need(TextPrint *p, guint i) {
  double need = 0;
  for (guint k = i + 1; k < p->blocks->len && k <= i + 4; k++) {
    Block *q = p->blocks->pdata[k], *was = p->blocks->pdata[k - 1];
    need += MAX(q->above, was->below) + start_of(p, q);
    if (!q->keep) break;
  }
  return need;
}

static void paginate(TextPrint *p) {
  page_new(p);
  for (guint i = 0; i < p->blocks->len; i++) {
    Block *b = p->blocks->pdata[i], *was = i ? p->blocks->pdata[i - 1] : NULL;
    if (!top(p)) {
      double y = p->y, gap = MAX(b->above, was ? was->below : 0);
      p->y += gap;
      if (was && b->quote && was->quote && p->y < p->bottom) { Block q = {.quote = MIN(b->quote, was->quote)}; bars(p, &q, y, gap); }
    }
    switch (b->kind) {
    case B_RULE: if (p->y + 1 > p->bottom) page_new(p); else { put(p, (Step){.k = S_FILL, .x = p->m + b->x, .y = p->y, .w = p->w - 2 * p->m - b->x, .h = .6, .grey = .6}); p->y += .6; } break;
    case B_IMAGE: image_block(p, b); break;
    case B_TABLE: table_block(p, b); break;
    case B_DRAWN: drawn_place(p, b); break;
    default: {
      double need = b->keep ? keep_need(p, i) : 0;
      double tail = 0;
      Block *next = i + 1 < p->blocks->len ? p->blocks->pdata[i + 1] : NULL;
      if (next && next->kind == B_DRAWN && b->kind == B_TEXT && b->lay) {
        const char *s = pango_layout_get_text(b->lay);
        const char *e = s + strlen(s);
        for (;;) {
          if (e > s && g_ascii_isspace(e[-1])) e--;
          else if (e - s >= 3 && !memcmp(e - 3, "\xEF\xBF\xBC", 3)) e -= 3;
          else break;
        }
        double h = next->dr->ascent + next->dr->descent;
        if (e > s && e[-1] == ':' && h < (p->bottom - p->m) * .6) tail = MAX(b->below, next->above) + h;
      }
      text_block(p, b, need, tail);
    }
    }
  }
}

static const char *line_end(const char *s) { const char *e = strchr(s, '\n'); return e ? e : s + strlen(s); }

static gboolean simple(const char *s, gsize n, int *chars) {
  int k = 0;
  for (const char *p = s; p < s + n; p = g_utf8_next_char(p), k++) {
    gunichar c = g_utf8_get_char(p);
    if (c < 0x20 || (c > 0x7E && c < 0xC0) || (c > 0x24F && c < 0x400) || c > 0x4FF) return FALSE;
  }
  *chars = k;
  return TRUE;
}

static int wrapped(TextPrint *p, const char *s, gsize n) {
  int k;
  if (p->mono && n <= (gsize)p->cols * 4 && simple(s, n, &k) && k <= p->cols) return 1;
  pango_layout_set_text(p->pl, s, n);
  return MAX(1, pango_layout_get_line_count(p->pl));
}

static int per_page(TextPrint *p) { return MAX(1, (int)((p->bottom - p->m) / p->line_h + .001)); }

static void plain_start(TextPrint *p) {
  double size = p->mono ? 9 : BODY;
  p->pl = layout(p, p->mono ? p->fixed : p->sans, size, PANGO_WEIGHT_NORMAL, FALSE, "0000000000", -1);
  PangoAttrList *al = pango_attr_list_new();
  pango_attr_list_insert(al, pango_attr_insert_hyphens_new(FALSE));
  pango_layout_set_attributes(p->pl, al);
  pango_attr_list_unref(al);
  int w, h;
  pango_layout_get_size(p->pl, &w, &h);
  p->char_w = w / PS / 10;
  p->line_h = h / PS * (p->mono ? 1.08 : 1.12);
  p->base = pango_layout_get_baseline(p->pl) / PS;
  p->cols = (int)((p->w - 2 * p->m) / p->char_w);
  pango_layout_set_width(p->pl, (p->w - 2 * p->m) * PANGO_SCALE);
  int room = per_page(p), left = room;
  Start st = {0, 0};
  p->starts = g_array_new(FALSE, FALSE, sizeof(Start));
  g_array_append_val(p->starts, st);
  gsize len = strlen(p->text);
  while (len && strchr(" \t\n", p->text[len - 1])) p->text[--len] = 0;
  for (const char *s = p->text; *s; ) {
    const char *e = line_end(s);
    const char *ff = memchr(s, '\f', e - s);
    if (ff) {
      if (ff == s) {
        s++;
        if (left < room) { st = (Start){s - p->text, 0}; g_array_append_val(p->starts, st); left = room; }
        continue;
      }
      e = ff;
    }
    int n = wrapped(p, s, e - s);
    for (int k = 0; k < n; ) {
      if (!left) { st = (Start){s - p->text, k}; g_array_append_val(p->starts, st); left = room; }
      int take = MIN(left, n - k);
      k += take;
      left -= take;
    }
    s = *e == '\n' ? e + 1 : e;
  }
}

static void plain_page(TextPrint *p, int page, cairo_t *cr) {
  Start *st = &g_array_index(p->starts, Start, page);
  int left = per_page(p), sub = st->sub;
  double y = p->m;
  gsize stop = page + 1 < (int)p->starts->len ? g_array_index(p->starts, Start, page + 1).at : G_MAXSIZE;
  for (const char *s = p->text + st->at; *s && left; ) {
    if ((gsize)(s - p->text) > stop) break;
    const char *e = line_end(s), *ff = memchr(s, '\f', e - s);
    if (ff == s) break;
    if (ff) e = ff;
    pango_layout_set_text(p->pl, s, e - s);
    PangoLayoutIter *it = pango_layout_get_iter(p->pl);
    for (int k = 0; k < sub && pango_layout_iter_next_line(it); k++) {}
    do {
      PangoRectangle r;
      pango_layout_iter_get_line_extents(it, NULL, &r);
      cairo_move_to(cr, p->m + r.x / PS, y + p->base);
      pango_cairo_show_layout_line(cr, pango_layout_iter_get_line_readonly(it));
      y += p->line_h;
      left--;
    } while (left && pango_layout_iter_next_line(it));
    pango_layout_iter_free(it);
    sub = 0;
    s = *e == '\n' ? e + 1 : e;
  }
}

gboolean tpr_links_wanted(cairo_t *cr) { return cairo_surface_get_type(cairo_get_target(cr)) == CAIRO_SURFACE_TYPE_PDF; }

void tpr_link(cairo_t *cr, double x, double y, double w, double h, const char *u) {
  if (!tpr_links_wanted(cr) || !u || (!g_str_has_prefix(u, "http://") && !g_str_has_prefix(u, "https://") && !g_str_has_prefix(u, "mailto:"))) return;
  double x1 = x + w, y1 = y + h;
  cairo_user_to_device(cr, &x, &y);
  cairo_user_to_device(cr, &x1, &y1);
  double v[4] = {MIN(x, x1), MIN(y, y1), fabs(x1 - x), fabs(y1 - y)};
  GString *s = g_string_new("rect=[");
  for (int i = 0; i < 4; i++) { char b[G_ASCII_DTOSTR_BUF_SIZE]; g_string_append_printf(s, "%s ", g_ascii_formatd(b, sizeof b, "%.2f", v[i])); }
  g_string_append(s, "] uri='");
  for (const guchar *c = (const guchar *)u; *c; c++)
    if (*c > 0x20 && *c < 0x7F && !strchr("'\"\\<>^`{|}", *c)) g_string_append_c(s, *c); else g_string_append_printf(s, "%%%02X", *c);
  g_string_append_c(s, '\'');
  cairo_tag_begin(cr, CAIRO_TAG_LINK, s->str);
  cairo_tag_end(cr, CAIRO_TAG_LINK);
  g_string_free(s, TRUE);
}

static void draw_mark(cairo_t *cr, Step *s) {
  double r = 1.9;
  cairo_new_path(cr);
  cairo_set_line_width(cr, .8);
  switch (s->mark) {
  case 'o': cairo_arc(cr, s->x, s->y, r, 0, 2 * G_PI); cairo_fill(cr); break;
  case 'c': cairo_arc(cr, s->x, s->y, r, 0, 2 * G_PI); cairo_stroke(cr); break;
  case 's': cairo_rectangle(cr, s->x - 1.5, s->y - 1.5, 3, 3); cairo_fill(cr); break;
  default:
    cairo_rectangle(cr, s->x - 5, s->y - 4.2, 8, 8);
    cairo_stroke(cr);
    if (s->mark != 'x') break;
    cairo_set_line_width(cr, 1.2);
    cairo_move_to(cr, s->x - 3.2, s->y - .2);
    cairo_rel_line_to(cr, 1.8, 2);
    cairo_rel_line_to(cr, 2.8, -4);
    cairo_stroke(cr);
  }
}

static void draw_image(cairo_t *cr, Step *s) {
  cairo_surface_t *sf = gdk_cairo_surface_create_from_pixbuf(s->pix, 1, NULL);
  if (s->jpeg) {
    gsize n;
    const guchar *d = g_bytes_get_data(s->jpeg, &n);
    cairo_surface_set_mime_data(sf, CAIRO_MIME_TYPE_JPEG, d, n, (cairo_destroy_func_t)g_bytes_unref, g_bytes_ref(s->jpeg));
  }
  cairo_save(cr);
  cairo_rectangle(cr, s->x, s->y, s->w, s->h);
  cairo_clip(cr);
  cairo_translate(cr, s->x, s->y);
  cairo_scale(cr, s->w / gdk_pixbuf_get_width(s->pix), s->h / gdk_pixbuf_get_height(s->pix));
  cairo_set_source_surface(cr, sf, 0, 0);
  cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
  cairo_paint(cr);
  cairo_restore(cr);
  cairo_surface_destroy(sf);
}

int tpr_pages(TextPrint *p) { return p->plain ? p->starts->len : p->pages->len; }

void tpr_page(TextPrint *p, int page, cairo_t *cr) {
  int n = tpr_pages(p);
  if (page < 0 || page >= n) return;
  cairo_save(cr);
  cairo_set_source_rgb(cr, INK, INK, INK);
  if (p->plain) plain_page(p, page, cr);
  else {
    GArray *a = p->pages->pdata[page];
    for (guint i = 0; i < a->len; i++) {
      Step *s = &g_array_index(a, Step, i);
      double g = s->k == S_LINE || s->k == S_MARK ? INK : s->grey;
      cairo_set_source_rgb(cr, g, g, g);
      switch (s->k) {
      case S_LINE: cairo_move_to(cr, s->x, s->y); pango_cairo_show_layout_line(cr, s->line); break;
      case S_FILL: cairo_rectangle(cr, s->x, s->y, s->w, s->h); cairo_fill(cr); break;
      case S_STROKE: cairo_set_line_width(cr, .5); cairo_rectangle(cr, s->x, s->y, s->w, s->h); cairo_stroke(cr); break;
      case S_IMAGE: draw_image(cr, s); break;
      case S_MARK: draw_mark(cr, s); break;
      case S_LINK: tpr_link(cr, s->x, s->y, s->w, s->h, s->url); break;
      case S_DRAWN:
        cairo_save(cr);
        cairo_translate(cr, s->x, s->y);
        cairo_scale(cr, s->w, s->w);
        if (s->dr->draw) s->dr->draw(s->dr, cr, 0, 0);
        cairo_restore(cr);
        break;
      }
    }
  }
  if (n > 1) {
    char t[24];
    g_snprintf(t, sizeof t, "%d / %d", page + 1, n);
    PangoLayout *l = layout(p, p->sans, 8, PANGO_WEIGHT_NORMAL, FALSE, t, -1);
    int w, h;
    pango_layout_get_size(l, &w, &h);
    cairo_set_source_rgb(cr, SOFT, SOFT, SOFT);
    cairo_move_to(cr, (p->w - w / PS) / 2, (p->bottom + p->h - h / PS) / 2 + 2);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
  }
  cairo_restore(cr);
}

TextPrint *tpr_new(const TextPrintSetup *s) {
  TextPrint *p = g_new0(TextPrint, 1);
  p->ctx = pango_font_map_create_context(pango_cairo_font_map_get_default());
  cairo_font_options_t *fo = cairo_font_options_create();
  cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
  cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
  pango_cairo_context_set_font_options(p->ctx, fo);
  cairo_font_options_destroy(fo);
  pango_cairo_context_set_resolution(p->ctx, 72);
  pango_context_set_round_glyph_positions(p->ctx, FALSE);
  pango_cairo_context_set_shape_renderer(p->ctx, drawn_shape, NULL, NULL);
  p->drawns = g_ptr_array_new_with_free_func((GDestroyNotify)tpr_drawn_free);
  p->sans = family_of("doc_font", "Noto Sans,sans-serif");
  p->fixed = family_of("mono_font", "JetBrains Mono,Noto Sans Mono,monospace");
  p->w = s->paper_w;
  p->h = s->paper_h;
  p->m = CLAMP(s->margin, 0, MIN(p->w, p->h) * .4);
  p->bottom = p->h - MAX(p->m, 18);
  p->mono = s->mono;
  p->plain = !s->md;
  if (p->plain) { p->text = g_strdup(s->text); plain_start(p); return p; }
  p->blocks = g_ptr_array_new_with_free_func(block_free);
  p->pages = g_ptr_array_new_with_free_func((GDestroyNotify)g_array_unref);
  read_md(p, s);
  paginate(p);
  return p;
}

void tpr_free(TextPrint *p) {
  if (!p) return;
  if (p->pages) g_ptr_array_unref(p->pages);
  if (p->blocks) g_ptr_array_unref(p->blocks);
  if (p->starts) g_array_unref(p->starts);
  g_clear_object(&p->pl);
  g_ptr_array_unref(p->drawns);
  g_object_unref(p->ctx);
  g_free(p->text); g_free(p->sans); g_free(p->fixed);
  g_free(p);
}

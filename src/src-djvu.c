#include "i18n.h"
#include "words.h"
#include <libdjvu/ddjvuapi.h>
#include <libdjvu/miniexp.h>
#include <string.h>

typedef struct {
  ddjvu_context_t *ctx;
  ddjvu_document_t *doc;
  ddjvu_format_t *fmt;
  int *dpi;
  int words_page;
  GArray *words;
} DjSrc;

static void pump(DjSrc *d, gboolean wait) {
  if (wait) ddjvu_message_wait(d->ctx);
  const ddjvu_message_t *msg;
  while ((msg = ddjvu_message_peek(d->ctx))) ddjvu_message_pop(d->ctx);
}

static gboolean wait_doc(DjSrc *d) {
  while (!ddjvu_document_decoding_done(d->doc)) pump(d, TRUE);
  return !ddjvu_document_decoding_error(d->doc);
}

static void dj_measure(PSrc *s, int from, int to) {
  DjSrc *d = s->impl;
  g_mutex_lock(&s->lock);
  to = MIN(to, s->n);
  for (int i = from; i < to; i++) {
    ddjvu_pageinfo_t info;
    ddjvu_status_t r;
    while ((r = ddjvu_document_get_pageinfo(d->doc, i, &info)) < DDJVU_JOB_OK) pump(d, TRUE);
    if (r == DDJVU_JOB_OK && info.dpi > 0) {
      d->dpi[i] = info.dpi;
      gboolean rot = info.rotation == 1 || info.rotation == 3;
      s->w[i] = (rot ? info.height : info.width) * 72.0 / info.dpi;
      s->h[i] = (rot ? info.width : info.height) * 72.0 / info.dpi;
    }
  }
  if (to > s->measured) s->measured = to;
  g_mutex_unlock(&s->lock);
}

static cairo_surface_t *dj_render(PSrc *s, int index, double scale) {
  DjSrc *d = s->impl;
  g_mutex_lock(&s->lock);
  if (index < 0 || index >= s->n) { g_mutex_unlock(&s->lock); return NULL; }
  ddjvu_page_t *page = ddjvu_page_create_by_pageno(d->doc, index);
  if (!page) { g_mutex_unlock(&s->lock); return NULL; }
  while (!ddjvu_page_decoding_done(page)) pump(d, TRUE);
  cairo_surface_t *surface = NULL;
  if (!ddjvu_page_decoding_error(page)) {
    int pw = ddjvu_page_get_width(page), ph = ddjvu_page_get_height(page), dpi = ddjvu_page_get_resolution(page);
    ddjvu_page_rotation_t rot = ddjvu_page_get_rotation(page);
    if (rot == DDJVU_ROTATE_90 || rot == DDJVU_ROTATE_270) { int t = pw; pw = ph; ph = t; }
    if (dpi <= 0) dpi = 300;
    s->w[index] = pw * 72.0 / dpi;
    s->h[index] = ph * 72.0 / dpi;
    int w = MAX(1, (int)(s->w[index] * scale + 0.5)), h = MAX(1, (int)(s->h[index] * scale + 0.5));
    surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    ddjvu_rect_t prect = {0, 0, (unsigned)w, (unsigned)h};
    ddjvu_rect_t rrect = prect;
    cairo_surface_flush(surface);
    unsigned char *data = cairo_image_surface_get_data(surface);
    int stride = cairo_image_surface_get_stride(surface);
    memset(data, 0xff, (size_t)stride * h);
    if (!ddjvu_page_render(page, DDJVU_RENDER_COLOR, &prect, &rrect, d->fmt, stride, (char *)data)) {
    }
    cairo_surface_mark_dirty(surface);
  }
  ddjvu_page_release(page);
  g_mutex_unlock(&s->lock);
  return surface;
}

static void collect_words(miniexp_t e, double ph, double k, int *line, GArray *out) {
  if (!miniexp_consp(e)) return;
  miniexp_t type = miniexp_car(e);
  const char *name = miniexp_symbolp(type) ? miniexp_to_name(type) : "";
  if (!strcmp(name, "word") || !strcmp(name, "char")) {
    int x0 = miniexp_to_int(miniexp_nth(1, e)), y0 = miniexp_to_int(miniexp_nth(2, e));
    int x1 = miniexp_to_int(miniexp_nth(3, e)), y1 = miniexp_to_int(miniexp_nth(4, e));
    miniexp_t t = miniexp_nth(5, e);
    if (miniexp_stringp(t)) {
      char *u = g_utf8_make_valid(miniexp_to_str(t), -1);
      pwords_add(out, (PRect){x0 * k, (ph - y1) * k, x1 * k, (ph - y0) * k}, u, *line);
      g_free(u);
    }
    return;
  }
  if (!strcmp(name, "line")) (*line)++;
  for (miniexp_t c = miniexp_cdr(miniexp_cdr(miniexp_cdr(miniexp_cdr(miniexp_cdr(e))))); miniexp_consp(c); c = miniexp_cdr(c))
    collect_words(miniexp_car(c), ph, k, line, out);
}

static void words_clear(DjSrc *d) {
  g_clear_pointer(&d->words, g_array_unref);
  d->words_page = -1;
}

static GArray *words_for(PSrc *s, int page) {
  DjSrc *d = s->impl;
  GArray *seen = psrc_ocr_words(s, page);
  if (seen) return seen;
  if (d->words_page == page && d->words) return d->words;
  words_clear(d);
  miniexp_t r;
  while ((r = ddjvu_document_get_pagetext(d->doc, page, "word")) == miniexp_dummy) pump(d, TRUE);
  d->words = pwords_new();
  d->words_page = page;
  if (miniexp_consp(r)) {
    int dpi = d->dpi[page] > 0 ? d->dpi[page] : 300;
    double k = 72.0 / dpi;
    double ph = s->h[page] / k;
    int line = 0;
    collect_words(r, ph, k, &line, d->words);
    ddjvu_miniexp_release(d->doc, r);
  }
  return d->words;
}

static int dj_find(PSrc *s, int page, const char *needle, int flags, PRect *hits, int *marks, int max) {
  g_mutex_lock(&s->lock);
  int n = pwords_find(words_for(s, page), needle, flags, hits, marks, max);
  g_mutex_unlock(&s->lock);
  return n;
}

static int dj_search(PSrc *s, int page, const char *needle, PRect *hits, int max) { return dj_find(s, page, needle, 0, hits, NULL, max); }

static int dj_select(PSrc *s, int page, double ax, double ay, double bx, double by, int mode, PRect *rects, int max) {
  g_mutex_lock(&s->lock);
  int n = pwords_select(words_for(s, page), ax, ay, bx, by, rects, max);
  g_mutex_unlock(&s->lock);
  return n;
}

static char *dj_copy(PSrc *s, int page, double ax, double ay, double bx, double by, int mode) {
  g_mutex_lock(&s->lock);
  char *t = pwords_copy(words_for(s, page), ax, ay, bx, by);
  g_mutex_unlock(&s->lock);
  return t;
}

static char *dj_text(PSrc *s, int page) {
  g_mutex_lock(&s->lock);
  char *t = pwords_text(words_for(s, page));
  g_mutex_unlock(&s->lock);
  return t;
}

static GArray *dj_words(PSrc *s, int page) {
  GArray *out = pwords_new();
  g_mutex_lock(&s->lock);
  GArray *w = words_for(s, page);
  for (guint i = 0; i < w->len; i++) {
    PWord *x = &g_array_index(w, PWord, i);
    pwords_add(out, x->r, x->text, x->line);
  }
  g_mutex_unlock(&s->lock);
  return out;
}

static void outline_walk(miniexp_t list, int depth, GPtrArray *out) {
  for (; miniexp_consp(list); list = miniexp_cdr(list)) {
    miniexp_t item = miniexp_car(list);
    if (!miniexp_consp(item)) continue;
    miniexp_t title = miniexp_car(item), dest = miniexp_nth(1, item);
    if (!miniexp_stringp(title)) continue;
    POutline *o = g_new0(POutline, 1);
    o->title = g_strdup(miniexp_to_str(title));
    o->depth = depth;
    o->page = -1;
    if (miniexp_stringp(dest)) {
      const char *d = miniexp_to_str(dest);
      if (d[0] == '#' && g_ascii_isdigit(d[1])) o->page = atoi(d + 1) - 1;
    }
    g_ptr_array_add(out, o);
    outline_walk(miniexp_cdr(miniexp_cdr(item)), depth + 1, out);
  }
}

static void outline_item_free(gpointer p) {
  POutline *o = p;
  g_free(o->title);
  g_free(o);
}

static GPtrArray *dj_outline(PSrc *s) {
  DjSrc *d = s->impl;
  GPtrArray *out = g_ptr_array_new_with_free_func(outline_item_free);
  g_mutex_lock(&s->lock);
  miniexp_t r;
  while ((r = ddjvu_document_get_outline(d->doc)) == miniexp_dummy) pump(d, TRUE);
  if (miniexp_consp(r)) {
    outline_walk(miniexp_cdr(r), 0, out);
    ddjvu_miniexp_release(d->doc, r);
  }
  g_mutex_unlock(&s->lock);
  return out;
}

static GArray *dj_links(PSrc *s, int page) { return g_array_new(FALSE, TRUE, sizeof(PLink)); }

static void dj_free(PSrc *s) {
  DjSrc *d = s->impl;
  words_clear(d);
  if (s->ocr) g_ptr_array_unref(s->ocr);
  ddjvu_format_release(d->fmt);
  ddjvu_document_release(d->doc);
  ddjvu_context_release(d->ctx);
  g_free(d->dpi);
  g_free(d);
  g_free(s->w);
  g_free(s->h);
  g_free(s->info);
  g_mutex_clear(&s->lock);
  g_free(s);
}

PSrc *psrc_djvu_open(const char *path, GError **error) {
  DjSrc *d = g_new0(DjSrc, 1);
  d->words_page = -1;
  d->ctx = ddjvu_context_create("docs");
  ddjvu_cache_set_size(d->ctx, 16 << 20);
  d->doc = ddjvu_document_create_by_filename_utf8(d->ctx, path, TRUE);
  if (!d->doc || !wait_doc(d)) {
    if (d->doc) ddjvu_document_release(d->doc);
    ddjvu_context_release(d->ctx);
    g_free(d);
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Файл DjVu повреждён"));
    return NULL;
  }
  static unsigned int masks[4] = {0xff0000, 0xff00, 0xff, 0xff000000};
  d->fmt = ddjvu_format_create(DDJVU_FORMAT_RGBMASK32, 4, masks);
  ddjvu_format_set_row_order(d->fmt, 1);
  ddjvu_format_set_y_direction(d->fmt, 1);
  PSrc *s = g_new0(PSrc, 1);
  g_mutex_init(&s->lock);
  s->impl = d;
  s->kind = _("Документ DjVu");
  s->n = ddjvu_document_get_pagenum(d->doc);
  s->w = g_new(double, MAX(1, s->n));
  s->h = g_new(double, MAX(1, s->n));
  d->dpi = g_new0(int, MAX(1, s->n));
  for (int i = 0; i < s->n; i++) { s->w[i] = 612; s->h[i] = 792; }
  s->render = dj_render;
  s->search = dj_search;
  s->find = dj_find;
  s->words = dj_words;
  s->select = dj_select;
  s->copy = dj_copy;
  s->text = dj_text;
  s->links = dj_links;
  s->outline = dj_outline;
  s->measure = dj_measure;
  s->free = dj_free;
  s->has_text = TRUE;
  dj_measure(s, 0, MIN(s->n, 32));
  for (int i = s->measured; i < s->n; i++) { s->w[i] = s->w[s->measured - 1]; s->h[i] = s->h[s->measured - 1]; d->dpi[i] = d->dpi[s->measured - 1]; }
  if (s->n <= 0) {
    dj_free(s);
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("В документе нет страниц"));
    return NULL;
  }
  return s;
}

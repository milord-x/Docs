#include "i18n.h"
#include "crypt/crypt.h"
#include "src-mupdf.h"
#include "util.h"
#include "words.h"
#include <archive.h>
#include <archive_entry.h>
#include <string.h>

#define STORE_LIMIT (48u << 20)

MuSrc *mu_impl(PSrc *s) { return s->impl; }

static void mu_free(PSrc *s);

gboolean psrc_is_pdf(PSrc *s) { return s && s->free == mu_free && ((MuSrc *)s->impl)->pdf != NULL; }

gboolean psrc_readable(PSrc *s) { return s->has_text || s->ocr; }

GArray *psrc_ocr_words(PSrc *s, int page) { return s->ocr && page >= 0 && page < (int)s->ocr->len ? s->ocr->pdata[page] : NULL; }

static void words_unref(gpointer w) { if (w) g_array_unref(w); }

void psrc_set_ocr(PSrc *s, int page, GArray *words) {
  g_mutex_lock(&s->lock);
  if (!s->ocr) {
    s->ocr = g_ptr_array_new_with_free_func(words_unref);
    g_ptr_array_set_size(s->ocr, s->n);
  }
  if (page >= 0 && page < (int)s->ocr->len) {
    words_unref(s->ocr->pdata[page]);
    s->ocr->pdata[page] = words;
  } else words_unref(words);
  g_mutex_unlock(&s->lock);
}

void psrc_links_free(GArray *links) {
  if (!links) return;
  for (guint i = 0; i < links->len; i++) g_free(g_array_index(links, PLink, i).uri);
  g_array_free(links, TRUE);
}

static void outline_item_free(gpointer p) {
  POutline *o = p;
  g_free(o->title);
  g_free(o);
}

void psrc_outline_free(GPtrArray *outline) {
  if (outline) g_ptr_array_unref(outline);
}

static void mu_measure(PSrc *s, int from, int to) {
  MuSrc *m = s->impl;
  g_mutex_lock(&s->lock);
  to = MIN(to, s->n);
  for (int i = from; i < to; i++) {
    fz_page *page = NULL;
    fz_var(page);
    fz_try(m->ctx) {
      page = fz_load_page(m->ctx, m->doc, i);
      fz_rect r = fz_bound_page(m->ctx, page);
      s->w[i] = MAX(1, r.x1 - r.x0);
      s->h[i] = MAX(1, r.y1 - r.y0);
    }
    fz_always(m->ctx) fz_drop_page(m->ctx, page);
    fz_catch(m->ctx) {  }
  }
  if (to > s->measured) s->measured = to;
  g_mutex_unlock(&s->lock);
}

static void drop_stext(MuSrc *m) {
  for (int i = 0; i < MU_STEXT_CACHE; i++) {
    if (m->stext[i]) fz_drop_stext_page(m->ctx, m->stext[i]);
    m->stext[i] = NULL;
    m->stext_page[i] = -1;
  }
}

void mu_invalidate(PSrc *s, int page) {
  MuSrc *m = s->impl;
  for (int i = 0; i < MU_STEXT_CACHE; i++)
    if (m->stext_page[i] == page || page < 0) {
      if (m->stext[i]) fz_drop_stext_page(m->ctx, m->stext[i]);
      m->stext[i] = NULL;
      m->stext_page[i] = -1;
    }
}

void mu_refresh_pages(PSrc *s) {
  MuSrc *m = s->impl;
  drop_stext(m);
  int n = 0;
  fz_try(m->ctx) n = fz_count_pages(m->ctx, m->doc);
  fz_catch(m->ctx) n = 0;
  s->n = n;
  s->w = g_renew(double, s->w, MAX(1, n));
  s->h = g_renew(double, s->h, MAX(1, n));
  for (int i = 0; i < n; i++) { s->w[i] = 612; s->h[i] = 792; }
  s->measured = 0;
  g_mutex_unlock(&s->lock);
  mu_measure(s, 0, n);
  g_mutex_lock(&s->lock);
}

static cairo_surface_t *mu_draw(PSrc *s, int index, double scale, gboolean print) {
  MuSrc *m = s->impl;
  cairo_surface_t *surface = NULL;
  g_mutex_lock(&s->lock);
  if (index < 0 || index >= s->n) { g_mutex_unlock(&s->lock); return NULL; }
  fz_page *page = NULL;
  fz_pixmap *pix = NULL;
  fz_device *dev = NULL, *top = NULL;
  fz_var(page); fz_var(pix); fz_var(dev); fz_var(surface); fz_var(top);
  fz_try(m->ctx) {
    page = fz_load_page(m->ctx, m->doc, index);
    fz_rect bounds = fz_bound_page(m->ctx, page);
    fz_matrix ctm = fz_concat(fz_translate(-bounds.x0, -bounds.y0), fz_scale(scale, scale));
    fz_rect tr = fz_transform_rect(bounds, ctm);
    fz_irect bbox = fz_round_rect(tr);
    pix = fz_new_pixmap_with_bbox(m->ctx, fz_device_bgr(m->ctx), bbox, NULL, 1);
    fz_clear_pixmap_with_value(m->ctx, pix, 0xff);
    dev = fz_new_draw_device(m->ctx, fz_identity, pix);
    if (m->hide && !print) top = m->hide(m->ctx, dev, index, ctm, m->hide_data);
    if (print && m->pdf) pdf_run_page_with_usage(m->ctx, (pdf_page *)page, dev, ctm, "Print", NULL);
    else fz_run_page(m->ctx, page, top ? top : dev, ctm, NULL);
    if (top) fz_close_device(m->ctx, top);
    fz_close_device(m->ctx, dev);
    int w = fz_pixmap_width(m->ctx, pix), h = fz_pixmap_height(m->ctx, pix);
    surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    unsigned char *dst = cairo_image_surface_get_data(surface);
    int ds = cairo_image_surface_get_stride(surface);
    unsigned char *src = fz_pixmap_samples(m->ctx, pix);
    ptrdiff_t ss = fz_pixmap_stride(m->ctx, pix);
    for (int y = 0; y < h; y++) memcpy(dst + (size_t)y * ds, src + (size_t)y * ss, (size_t)w * 4);
    cairo_surface_mark_dirty(surface);
  }
  fz_always(m->ctx) {
    fz_drop_device(m->ctx, top);
    fz_drop_device(m->ctx, dev);
    fz_drop_pixmap(m->ctx, pix);
    fz_drop_page(m->ctx, page);
  }
  fz_catch(m->ctx) {
    if (surface) cairo_surface_destroy(surface);
    surface = NULL;
  }
  g_mutex_unlock(&s->lock);
  return surface;
}

static cairo_surface_t *mu_render(PSrc *s, int index, double scale) { return mu_draw(s, index, scale, FALSE); }
static cairo_surface_t *mu_render_print(PSrc *s, int index, double scale) { return mu_draw(s, index, scale, TRUE); }

static fz_stext_page *stext_for(MuSrc *m, int page) {
  for (int i = 0; i < MU_STEXT_CACHE; i++)
    if (m->stext_page[i] == page && m->stext[i]) return m->stext[i];
  int slot = m->stext_next;
  m->stext_next = (m->stext_next + 1) % MU_STEXT_CACHE;
  if (m->stext[slot]) fz_drop_stext_page(m->ctx, m->stext[slot]);
  m->stext[slot] = NULL;
  m->stext_page[slot] = -1;
  fz_stext_page *st = NULL;
  fz_var(st);
  fz_try(m->ctx) {
    fz_stext_options opts = {0};
    opts.flags = FZ_STEXT_DEHYPHENATE;
    st = fz_new_stext_page_from_page_number(m->ctx, m->doc, page, &opts);
  }
  fz_catch(m->ctx) st = NULL;
  m->stext[slot] = st;
  m->stext_page[slot] = st ? page : -1;
  return st;
}

static gboolean letter(const fz_stext_char *c) { return c && (g_unichar_isalnum(c->c) || c->c == '_'); }

static gboolean whole_word(const fz_search_match *q) {
  fz_stext_char *prev = NULL;
  if (q->begin.line)
    for (fz_stext_char *c = q->begin.line->first_char; c && c != q->begin.ch; c = c->next) prev = c;
  if (letter(prev)) return FALSE;
  return !letter(q->end.ch ? q->end.ch->next : NULL);
}

static int mu_find(PSrc *s, int page, const char *needle, int flags, PRect *hits, int *marks, int max) {
  MuSrc *m = s->impl;
  int n = 0, found = 0;
  fz_search *q = NULL;
  fz_var(n); fz_var(found); fz_var(q);
  g_mutex_lock(&s->lock);
  GArray *seen = psrc_ocr_words(s, page);
  if (seen) {
    n = pwords_find(seen, needle, flags, hits, marks, max);
    g_mutex_unlock(&s->lock);
    return n;
  }
  fz_stext_page *st = stext_for(m, page);
  if (st) fz_try(m->ctx) {
    q = fz_new_search(m->ctx, needle, flags & PFIND_CASE ? FZ_SEARCH_EXACT : FZ_SEARCH_IGNORE_CASE | FZ_SEARCH_IGNORE_DIACRITICS);
    fz_feed_search(m->ctx, q, fz_keep_stext_page(m->ctx, st), page);
    while (n < max) {
      fz_search_result r = fz_search_forwards(m->ctx, q);
      if (r.reason == FZ_SEARCH_MORE_INPUT) { fz_feed_search(m->ctx, q, NULL, r.u.seq_needed); continue; }
      if (r.reason != FZ_SEARCH_MATCH) break;
      if ((flags & PFIND_WORD) && !whole_word(r.u.match)) continue;
      int first = n;
      for (int i = 0; i < r.u.match->num_quads && n < max; i++) {
        fz_rect b = fz_rect_from_quad(r.u.match->quads[i].quad);
        if (marks) marks[n] = found;
        hits[n++] = (PRect){b.x0, b.y0, b.x1, b.y1};
      }
      if (n > first) found++;
    }
  }
  fz_always(m->ctx) fz_drop_search(m->ctx, q);
  fz_catch(m->ctx) {}
  g_mutex_unlock(&s->lock);
  return n;
}

static int mu_search(PSrc *s, int page, const char *needle, PRect *hits, int max) { return mu_find(s, page, needle, 0, hits, NULL, max); }

static int mu_select(PSrc *s, int page, double ax, double ay, double bx, double by, int mode, PRect *rects, int max) {
  MuSrc *m = s->impl;
  int n = 0;
  fz_var(n);
  fz_quad *quads = g_new(fz_quad, max);
  g_mutex_lock(&s->lock);
  GArray *seen = psrc_ocr_words(s, page);
  if (seen) {
    n = pwords_select(seen, ax, ay, bx, by, rects, max);
    g_mutex_unlock(&s->lock);
    g_free(quads);
    return n;
  }
  fz_stext_page *st = stext_for(m, page);
  if (st) {
    fz_point a = {ax, ay}, b = {bx, by};
    fz_try(m->ctx) {
      if (mode != PSEL_CHARS) fz_snap_selection(m->ctx, st, &a, &b, mode == PSEL_WORDS ? FZ_SELECT_WORDS : FZ_SELECT_LINES);
      n = fz_highlight_selection(m->ctx, st, a, b, quads, max);
    }
    fz_catch(m->ctx) n = 0;
  }
  g_mutex_unlock(&s->lock);
  for (int i = 0; i < n; i++) {
    fz_rect r = fz_rect_from_quad(quads[i]);
    rects[i] = (PRect){r.x0, r.y0, r.x1, r.y1};
  }
  g_free(quads);
  return n;
}

static char *mu_copy(PSrc *s, int page, double ax, double ay, double bx, double by, int mode) {
  MuSrc *m = s->impl;
  char *result = NULL;
  fz_var(result);
  g_mutex_lock(&s->lock);
  GArray *seen = psrc_ocr_words(s, page);
  if (seen) {
    result = pwords_copy(seen, ax, ay, bx, by);
    g_mutex_unlock(&s->lock);
    return result;
  }
  fz_stext_page *st = stext_for(m, page);
  if (st) {
    fz_point a = {ax, ay}, b = {bx, by};
    char *text = NULL;
    fz_var(text);
    fz_try(m->ctx) {
      if (mode != PSEL_CHARS) fz_snap_selection(m->ctx, st, &a, &b, mode == PSEL_WORDS ? FZ_SELECT_WORDS : FZ_SELECT_LINES);
      text = fz_copy_selection(m->ctx, st, a, b, 0);
      result = g_strdup(text);
    }
    fz_always(m->ctx) fz_free(m->ctx, text);
    fz_catch(m->ctx) result = NULL;
  }
  g_mutex_unlock(&s->lock);
  return result;
}

static char *mu_text(PSrc *s, int page) {
  MuSrc *m = s->impl;
  char *r = NULL;
  fz_var(r);
  g_mutex_lock(&s->lock);
  GArray *seen = psrc_ocr_words(s, page);
  if (seen) {
    r = pwords_text(seen);
    g_mutex_unlock(&s->lock);
    return r;
  }
  fz_stext_page *st = stext_for(m, page);
  if (st) {
    fz_buffer *b = NULL;
    fz_var(b);
    fz_try(m->ctx) {
      b = fz_new_buffer_from_stext_page(m->ctx, st);
      unsigned char *d;
      size_t n = fz_buffer_storage(m->ctx, b, &d);
      r = g_utf8_make_valid((char *)d, n);
    }
    fz_always(m->ctx) fz_drop_buffer(m->ctx, b);
    fz_catch(m->ctx) {}
  }
  g_mutex_unlock(&s->lock);
  return r ? r : g_strdup("");
}

static GArray *mu_links(PSrc *s, int index) {
  MuSrc *m = s->impl;
  GArray *arr = g_array_new(FALSE, TRUE, sizeof(PLink));
  g_mutex_lock(&s->lock);
  fz_page *page = NULL;
  fz_link *links = NULL;
  fz_var(page); fz_var(links);
  fz_try(m->ctx) {
    page = fz_load_page(m->ctx, m->doc, index);
    fz_rect b = fz_bound_page(m->ctx, page);
    links = fz_load_links(m->ctx, page);
    for (fz_link *l = links; l; l = l->next) {
      if (!l->uri) continue;
      PLink pl = {{l->rect.x0 - b.x0, l->rect.y0 - b.y0, l->rect.x1 - b.x0, l->rect.y1 - b.y0}, -1, 0, NULL};
      if (fz_is_external_link(m->ctx, l->uri)) pl.uri = g_strdup(l->uri);
      else {
        fz_link_dest d = fz_resolve_link_dest(m->ctx, m->doc, l->uri);
        pl.page = fz_page_number_from_location(m->ctx, m->doc, d.loc);
        pl.y = isnan(d.y) ? 0 : d.y;
      }
      g_array_append_val(arr, pl);
    }
  }
  fz_always(m->ctx) {
    fz_drop_link(m->ctx, links);
    fz_drop_page(m->ctx, page);
  }
  fz_catch(m->ctx) {}
  g_mutex_unlock(&s->lock);
  return arr;
}

static void outline_walk(MuSrc *m, fz_outline *o, int depth, GPtrArray *out) {
  for (; o; o = o->next) {
    POutline *p = g_new0(POutline, 1);
    p->title = g_strdup(o->title ? o->title : "");
    g_strstrip(p->title);
    p->depth = depth;
    p->page = -1;
    fz_try(m->ctx) p->page = fz_page_number_from_location(m->ctx, m->doc, o->page);
    fz_catch(m->ctx) p->page = -1;
    if (p->page < 0 && o->uri && !fz_is_external_link(m->ctx, o->uri)) {
      fz_try(m->ctx) p->page = fz_page_number_from_location(m->ctx, m->doc, fz_resolve_link(m->ctx, m->doc, o->uri, NULL, NULL));
      fz_catch(m->ctx) p->page = -1;
    }
    g_ptr_array_add(out, p);
    if (o->down) outline_walk(m, o->down, depth + 1, out);
  }
}

static GPtrArray *mu_outline(PSrc *s) {
  MuSrc *m = s->impl;
  GPtrArray *out = g_ptr_array_new_with_free_func(outline_item_free);
  g_mutex_lock(&s->lock);
  fz_outline *o = NULL;
  fz_var(o);
  fz_try(m->ctx) {
    o = fz_load_outline(m->ctx, m->doc);
    outline_walk(m, o, 0, out);
  }
  fz_always(m->ctx) fz_drop_outline(m->ctx, o);
  fz_catch(m->ctx) {}
  g_mutex_unlock(&s->lock);
  return out;
}

static void mu_relayout(PSrc *s, double w, double h, double em) {
  MuSrc *m = s->impl;
  g_mutex_lock(&s->lock);
  m->lw = w; m->lh = h; m->em = em;
  drop_stext(m);
  fz_try(m->ctx) {
    fz_layout_document(m->ctx, m->doc, w, h, em);
    s->n = fz_count_pages(m->ctx, m->doc);
  }
  fz_catch(m->ctx) {}
  s->w = g_renew(double, s->w, MAX(1, s->n));
  s->h = g_renew(double, s->h, MAX(1, s->n));
  for (int i = 0; i < s->n; i++) { s->w[i] = w; s->h[i] = h; }
  s->measured = s->n;
  g_mutex_unlock(&s->lock);
}

static void mu_free(PSrc *s) {
  MuSrc *m = s->impl;
  if (s->ocr) g_ptr_array_unref(s->ocr);
  drop_stext(m);
  fz_drop_document(m->ctx, m->doc);
  fz_drop_context(m->ctx);
  od_secret_free(m->password);
  g_free(m->path);
  g_free(m);
  g_free(s->w);
  g_free(s->h);
  g_free(s->info);
  g_mutex_clear(&s->lock);
  g_free(s);
}

static la_ssize_t sink(struct archive *a, void *data, const void *buf, size_t n) { g_byte_array_append(data, buf, n); return n; }

static char *pdfa_info(MuSrc *m) {
  if (!m->pdf) return NULL;
  char *info = NULL;
  fz_buffer *buf = NULL;
  fz_var(buf); fz_var(info);
  fz_try(m->ctx) {
    pdf_obj *meta = pdf_dict_getp(m->ctx, pdf_trailer(m->ctx, m->pdf), "Root/Metadata");
    if (meta && pdf_is_stream(m->ctx, meta)) {
      buf = pdf_load_stream(m->ctx, meta);
      unsigned char *data;
      size_t len = fz_buffer_storage(m->ctx, buf, &data);
      char *xmp = g_strndup((char *)data, len);
      char *p = strstr(xmp, "pdfaid:part");
      if (p) {
        p += strlen("pdfaid:part");
        while (*p && !g_ascii_isdigit(*p) && p - xmp < (long)len && *p != '<' ) p++;
        if (*p == '<') { p = strchr(p, '>'); if (p) p++; }
        int part = p ? atoi(p) : 0;
        char conf = 0;
        char *c = strstr(xmp, "pdfaid:conformance");
        if (c) {
          c += strlen("pdfaid:conformance");
          while (*c && (*c == '=' || *c == '"' || *c == '\'' || *c == '>' || *c == ' ')) c++;
          if (g_ascii_isalpha(*c)) conf = g_ascii_tolower(*c);
        }
        if (part > 0) info = conf ? g_strdup_printf("PDF/A-%d%c", part, conf) : g_strdup_printf("PDF/A-%d", part);
      }
      g_free(xmp);
    }
  }
  fz_always(m->ctx) fz_drop_buffer(m->ctx, buf);
  fz_catch(m->ctx) {}
  return info;
}

static fz_document *open_helped(fz_context *ctx, const char *path, const char *ext) {
  GByteArray *out = NULL;
  const char *as = NULL;
  if (!strcmp(ext, "cbr") || !strcmp(ext, "cb7") || !strcmp(ext, "cbt")) {
    struct archive *in = archive_read_new(), *zip = NULL;
    archive_read_support_format_all(in);
    archive_read_support_filter_all(in);
    if (archive_read_open_filename(in, path, 1 << 16) == ARCHIVE_OK) {
      struct archive_entry *e;
      goffset total = 0;
      out = g_byte_array_new();
      zip = archive_write_new();
      archive_write_set_format_zip(zip);
      archive_write_set_options(zip, "compression=store");
      archive_write_set_bytes_per_block(zip, 0);
      archive_write_open2(zip, out, NULL, sink, NULL, NULL);
      int pages = 0;
      while (archive_read_next_header(in, &e) == ARCHIVE_OK && pages < 5000) {
        const char *name = archive_entry_pathname_utf8(e);
        if (!name) name = archive_entry_pathname(e);
        if (!name || archive_entry_filetype(e) != AE_IFREG) continue;
        char *x = od_ext(name);
        static const char *const pics[] = {"jpg", "jpeg", "png", "gif", "bmp", "tif", "tiff", "webp", "jp2", NULL};
        gboolean pic = g_strv_contains(pics, x);
        g_free(x);
        if (!pic) continue;
        GByteArray *d = g_byte_array_new();
        char buf[65536];
        la_ssize_t n;
        while ((n = archive_read_data(in, buf, sizeof buf)) > 0 && total < (goffset)1 << 31) { g_byte_array_append(d, (guint8 *)buf, n); total += n; }
        struct archive_entry *w = archive_entry_new();
        archive_entry_set_pathname_utf8(w, name);
        archive_entry_set_size(w, d->len);
        archive_entry_set_filetype(w, AE_IFREG);
        archive_entry_set_perm(w, 0600);
        if (archive_write_header(zip, w) == ARCHIVE_OK) { archive_write_data(zip, d->data, d->len); pages++; }
        archive_entry_free(w);
        g_byte_array_unref(d);
      }
      archive_write_close(zip);
      archive_write_free(zip);
      as = "cbz";
      if (!pages) g_clear_pointer(&out, g_byte_array_unref);
    }
    archive_read_free(in);
  } else if (!strcmp(ext, "webp") || !strcmp(ext, "avif") || !strcmp(ext, "heic")) {
    GdkPixbuf *p = gdk_pixbuf_new_from_file(path, NULL);
    char *png = NULL;
    gsize n = 0;
    if (p && gdk_pixbuf_save_to_buffer(p, &png, &n, "png", NULL, "compression", "1", NULL)) out = g_byte_array_append(g_byte_array_new(), (guint8 *)png, n);
    g_free(png);
    if (p) g_object_unref(p);
    as = "png";
  } else return fz_open_document(ctx, path);
  if (!out) fz_throw(ctx, FZ_ERROR_FORMAT, "cannot read %s", ext);
  fz_buffer *b = NULL;
  fz_document *doc = NULL;
  fz_var(b); fz_var(doc);
  fz_try(ctx) {
    b = fz_new_buffer_from_copied_data(ctx, out->data, out->len);
    doc = fz_open_document_with_buffer(ctx, as, b);
  }
  fz_always(ctx) { fz_drop_buffer(ctx, b); g_byte_array_unref(out); }
  fz_catch(ctx) fz_rethrow(ctx);
  return doc;
}

static const char *const picture_exts[] = {"png", "jpg", "jpeg", "gif", "bmp", "tif", "tiff", "webp", "avif", "heic", "svg", "jp2", NULL};

static const char *kind_for(const char *ext) {
  if (g_strv_contains(picture_exts, ext)) return _("Изображение");
  if (g_str_has_prefix(ext, "cb")) return _("Комикс");
  if (!strcmp(ext, "html") || !strcmp(ext, "htm") || !strcmp(ext, "xhtml")) return _("Веб-страница");
  if (!strcmp(ext, "pdf")) return _("PDF документ");
  if (!strcmp(ext, "epub")) return _("Книга EPUB");
  if (!strcmp(ext, "fb2") || !strcmp(ext, "fbz")) return _("Книга FB2");
  if (!strcmp(ext, "mobi") || !strcmp(ext, "azw") || !strcmp(ext, "azw3") || !strcmp(ext, "prc")) return _("Книга MOBI");
  if (!strcmp(ext, "xps") || !strcmp(ext, "oxps")) return _("Документ XPS");
  return _("Документ");
}

static const char *book_css =
  "@page { margin: 1.6em 1.8em 1.8em 1.8em; }"
  "body { line-height: 1.45; }"
  "p { text-align: justify; margin-top: 0; margin-bottom: 0; text-indent: 1.4em; }"
  "h1, h2, h3 { text-align: center; text-indent: 0; }";

static void quiet(void *user, const char *message) {}

PSrc *psrc_mupdf_open(const char *path, const char *password, GError **error) {
  MuSrc *m = g_new0(MuSrc, 1);
  m->ctx = fz_new_context(NULL, NULL, STORE_LIMIT);
  if (!m->ctx) {
    g_free(m);
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("MuPDF не запустился"));
    return NULL;
  }
  for (int i = 0; i < MU_STEXT_CACHE; i++) m->stext_page[i] = -1;
  fz_set_warning_callback(m->ctx, quiet, NULL);
  fz_set_error_callback(m->ctx, quiet, NULL);
  m->path = g_strdup(path);
  char *ext = od_ext(path);
  gboolean book = !strcmp(ext, "epub") || !strcmp(ext, "fb2") || !strcmp(ext, "fbz") || !strcmp(ext, "mobi") ||
                  !strcmp(ext, "azw") || !strcmp(ext, "azw3") || !strcmp(ext, "prc");
  int needs_pw = 0, failed = 0;
  char *errmsg = NULL;
  fz_var(failed);
  fz_try(m->ctx) {
    fz_register_document_handlers(m->ctx);
    m->doc = open_helped(m->ctx, path, ext);
    if (book) fz_style_document(m->ctx, m->doc, 1, book_css);
    if (fz_needs_password(m->ctx, m->doc)) {
      if (!password || !fz_authenticate_password(m->ctx, m->doc, password)) needs_pw = 1;
    }
  }
  fz_catch(m->ctx) {
    failed = 1;
    errmsg = g_strdup(fz_caught_message(m->ctx));
  }
  if (failed || needs_pw) {
    if (needs_pw) g_set_error(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, _("Документ защищён паролем"));
    else g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Файл повреждён или формат не распознан (%s)"), errmsg ? errmsg : "");
    g_free(errmsg);
    if (m->doc) fz_drop_document(m->ctx, m->doc);
    fz_drop_context(m->ctx);
    g_free(m->path);
    g_free(m);
    g_free(ext);
    return NULL;
  }
  m->password = g_strdup(password);
  PSrc *s = g_new0(PSrc, 1);
  g_mutex_init(&s->lock);
  s->impl = m;
  s->kind = kind_for(ext);
  m->pdf = pdf_specifics(m->ctx, m->doc);
  s->reflowable = fz_is_document_reflowable(m->ctx, m->doc);
  s->render = mu_render;
  s->render_print = mu_render_print;
  s->search = mu_search;
  s->find = mu_find;
  s->select = mu_select;
  s->copy = mu_copy;
  s->text = mu_text;
  s->links = mu_links;
  s->outline = mu_outline;
  s->measure = mu_measure;
  s->free = mu_free;
  s->scan = strcmp(ext, "svg") && (g_strv_contains(picture_exts, ext) || !strncmp(ext, "cb", 2));
  s->has_text = strncmp(ext, "cb", 2) != 0 && !g_strv_contains(picture_exts, ext);
  if (s->reflowable) {
    s->relayout = mu_relayout;
    mu_relayout(s, 420, 600, 11.5);
  } else {
    fz_try(m->ctx) s->n = fz_count_pages(m->ctx, m->doc);
    fz_catch(m->ctx) s->n = 0;
    s->w = g_new(double, MAX(1, s->n));
    s->h = g_new(double, MAX(1, s->n));
    for (int i = 0; i < s->n; i++) { s->w[i] = 595; s->h[i] = 842; }
    mu_measure(s, 0, MIN(s->n, 64));
    for (int i = s->measured; i < s->n; i++) { s->w[i] = s->w[s->measured - 1]; s->h[i] = s->h[s->measured - 1]; }
    s->info = pdfa_info(m);
  }
  g_free(ext);
  if (s->n <= 0) {
    mu_free(s);
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("В документе нет страниц"));
    return NULL;
  }
  return s;
}

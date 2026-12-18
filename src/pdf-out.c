#include "pdf-out.h"
#include "i18n.h"
#include "pdf-merge.h"
#include "words.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_PIXELS 36e6

static void set_fail(GError **error, const char *what) {
  if (error && !*error) g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", what && *what ? what : _("Ошибка записи PDF"));
}

char *pdf_temp_path(void) {
  char *dir = g_build_filename(g_get_user_cache_dir(), "docs", "tmp", NULL);
  g_mkdir_with_parents(dir, 0700);
  GDir *d = g_dir_open(dir, 0, NULL);
  for (const char *n; d && (n = g_dir_read_name(d));) {
    char *old = g_build_filename(dir, n, NULL);
    GStatBuf st;
    if (!g_lstat(old, &st) && S_ISREG(st.st_mode) && st.st_mtime < time(NULL) - 86400) g_unlink(old);
    g_free(old);
  }
  if (d) g_dir_close(d);
  char *path = g_build_filename(dir, "pdf-XXXXXX", NULL);
  g_free(dir);
  int fd = g_mkstemp_full(path, O_RDWR | O_CLOEXEC, 0600);
  if (fd < 0) { g_free(path); return NULL; }
  close(fd);
  return path;
}

static fz_buffer *deflated(fz_context *ctx, fz_buffer *raw, fz_deflate_level level) {
  size_t n = 0;
  unsigned char *p, *z;
  size_t len = fz_buffer_storage(ctx, raw, &p);
  z = fz_new_deflated_data(ctx, &n, p, len, level);
  return fz_new_buffer_from_data(ctx, z, n);
}

static void emit(fz_context *ctx, void *out, const unsigned char *d, size_t n) { fz_write_data(ctx, out, d, n); }

static void write_update(fz_context *ctx, pdf_document *doc, fz_output *out) {
  fz_buffer *chunk = NULL, *data = NULL;
  pdf_obj *obj = NULL, *trailer = NULL;
  int n = pdf_xref_len(ctx, doc);
  gint64 *at = g_new0(gint64, MAX(1, n));
  fz_var(chunk); fz_var(data); fz_var(obj); fz_var(trailer);
  fz_try(ctx) {
    unsigned char *p;
    chunk = fz_new_buffer(ctx, 1 << 18);
    fz_seek(ctx, doc->file, 0, SEEK_SET);
    for (size_t k; (k = fz_available(ctx, doc->file, 1 << 18)) > 0;) {
      fz_write_data(ctx, out, doc->file->rp, k);
      doc->file->rp += k;
    }
    gboolean any = FALSE;
    for (int i = 1; i < n && doc->num_incremental_sections > 0; i++) any |= pdf_xref_is_incremental(ctx, doc, i);
    if (any) {
      fz_write_string(ctx, out, "\n");
      for (int i = 1; i < n; i++) {
        if (!pdf_xref_is_incremental(ctx, doc, i)) continue;
        pdf_xref_entry *e = pdf_cache_object(ctx, doc, i);
        if (e->type == 'f' || !e->obj) { at[i] = -1; continue; }
        int gen = e->type == 'o' ? 0 : e->gen;
        gboolean stream = pdf_obj_num_is_stream(ctx, doc, i);
        obj = pdf_load_object(ctx, doc, i);
        at[i] = fz_tell_output(ctx, out);
        fz_write_printf(ctx, out, "%d %d obj\n", i, gen);
        if (stream) {
          gboolean clear = doc->crypt && pdf_name_eq(ctx, pdf_dict_get(ctx, obj, PDF_NAME(Type)), PDF_NAME(XRef));
          data = pdf_load_raw_stream_number(ctx, doc, i);
          size_t len = fz_buffer_storage(ctx, data, &p);
          pdf_obj *d = pdf_copy_dict(ctx, obj);
          pdf_drop_obj(ctx, obj);
          obj = d;
          if (len > 200 && !pdf_dict_get(ctx, obj, PDF_NAME(Filter)) && !pdf_name_eq(ctx, pdf_dict_get(ctx, obj, PDF_NAME(Type)), PDF_NAME(Metadata))) {
            fz_buffer *z = deflated(ctx, data, FZ_DEFLATE_DEFAULT);
            fz_drop_buffer(ctx, data);
            data = z;
            len = fz_buffer_storage(ctx, data, &p);
            pdf_dict_put(ctx, obj, PDF_NAME(Filter), PDF_NAME(FlateDecode));
            pdf_dict_del(ctx, obj, PDF_NAME(DecodeParms));
          }
          fz_buffer *b = NULL;
          fz_output *bo = NULL;
          fz_var(b); fz_var(bo);
          if (doc->crypt && !clear) {
            fz_try(ctx) {
              b = fz_new_buffer(ctx, len + 64);
              bo = fz_new_output_with_buffer(ctx, b);
              pdf_encrypt_data(ctx, doc->crypt, i, gen, emit, bo, p, len);
              fz_close_output(ctx, bo);
            }
            fz_always(ctx) fz_drop_output(ctx, bo);
            fz_catch(ctx) { fz_drop_buffer(ctx, b); fz_rethrow(ctx); }
            fz_drop_buffer(ctx, data);
            data = b;
            len = fz_buffer_storage(ctx, data, &p);
          }
          pdf_dict_put_int(ctx, obj, PDF_NAME(Length), len);
          pdf_print_encrypted_obj(ctx, out, obj, 1, 0, clear ? NULL : doc->crypt, i, gen, NULL);
          fz_write_string(ctx, out, "\nstream\n");
          fz_write_data(ctx, out, p, len);
          fz_write_string(ctx, out, "\nendstream");
          fz_drop_buffer(ctx, data);
          data = NULL;
        } else pdf_print_encrypted_obj(ctx, out, obj, 1, 0, doc->crypt, i, gen, NULL);
        fz_write_string(ctx, out, "\nendobj\n");
        pdf_drop_obj(ctx, obj);
        obj = NULL;
      }
      gint64 xref = fz_tell_output(ctx, out);
      fz_write_string(ctx, out, "xref\n");
      for (int i = 1; i < n;) {
        int j = i;
        while (j < n && at[j]) j++;
        if (j == i) { i++; continue; }
        fz_write_printf(ctx, out, "%d %d\n", i, j - i);
        for (; i < j; i++) {
          char line[32];
          int gen = at[i] > 0 ? pdf_cache_object(ctx, doc, i)->type == 'o' ? 0 : pdf_cache_object(ctx, doc, i)->gen : 0;
          g_snprintf(line, sizeof line, "%010" G_GINT64_FORMAT " %05d %c \n", MAX(at[i], 0), gen, at[i] > 0 ? 'n' : 'f');
          fz_write_string(ctx, out, line);
        }
      }
      pdf_obj *old = pdf_trailer(ctx, doc);
      trailer = pdf_new_dict(ctx, doc, 6);
      pdf_obj *keep[] = {PDF_NAME(Root), PDF_NAME(Info), PDF_NAME(ID), PDF_NAME(Encrypt)};
      for (guint i = 0; i < G_N_ELEMENTS(keep); i++) {
        pdf_obj *v = pdf_dict_get(ctx, old, keep[i]);
        if (v) pdf_dict_put(ctx, trailer, keep[i], v);
      }
      pdf_dict_put_int(ctx, trailer, PDF_NAME(Size), n);
      pdf_dict_put_int(ctx, trailer, PDF_NAME(Prev), doc->startxref);
      fz_write_string(ctx, out, "trailer\n");
      pdf_print_obj(ctx, out, trailer, 1, 0);
      fz_write_printf(ctx, out, "\nstartxref\n%ld\n%%%%EOF\n", (int64_t)xref);
    }
  }
  fz_always(ctx) {
    g_free(at);
    fz_drop_buffer(ctx, chunk);
    fz_drop_buffer(ctx, data);
    pdf_drop_obj(ctx, obj);
    pdf_drop_obj(ctx, trailer);
  }
  fz_catch(ctx) fz_rethrow(ctx);
}

static gboolean can_update(fz_context *ctx, pdf_document *doc) {
  return pdf_can_be_saved_incrementally(ctx, doc) && !doc->repair_attempted && !doc->bias && doc->startxref > 0 && doc->file;
}

static gboolean write_locked(MuSrc *m, const char *path, int mode, GError **error) {
  fz_context *ctx = m->ctx;
  int fd = g_open(path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
  if (fd < 0) {
    g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), _("Нельзя записать файл: %s"), g_strerror(errno));
    return FALSE;
  }
  FILE *f = fdopen(fd, "w+b");
  fz_output *out = NULL;
  gboolean ok = FALSE;
  char *msg = NULL;
  fz_var(f); fz_var(out); fz_var(ok); fz_var(msg);
  fz_try(ctx) {
    out = fz_new_output_with_file_ptr(ctx, f);
    f = NULL;
    if (can_update(ctx, m->pdf)) write_update(ctx, m->pdf, out);
    else {
      pdf_write_options w = pdf_default_write_options;
      w.do_compress = w.do_compress_images = w.do_compress_fonts = 1;
      pdf_write_document(ctx, m->pdf, out, &w);
    }
    fz_flush_output(ctx, out);
    fz_close_output(ctx, out);
    ok = TRUE;
  }
  fz_always(ctx) fz_drop_output(ctx, out);
  fz_catch(ctx) msg = g_strdup(fz_caught_message(ctx));
  if (f) fclose(f);
  if (!ok) set_fail(error, msg);
  g_free(msg);
  return ok;
}

gboolean pdfout_write(PSrc *s, const char *path, int mode, GError **error) {
  g_mutex_lock(&s->lock);
  gboolean ok = write_locked(s->impl, path, mode, error);
  gboolean cut = ((MuSrc *)s->impl)->cut;
  g_mutex_unlock(&s->lock);
  if (ok && cut) {
    PdfCopy *c = pdfcopy_open(path, ((MuSrc *)s->impl)->password, error);
    char *msg = NULL;
    ok = FALSE;
    if (c) {
      fz_try(c->ctx) pdf_prune(c->ctx, c->doc);
      fz_catch(c->ctx) msg = g_strdup(fz_caught_message(c->ctx));
      ok = !msg && pdfcopy_save(c, path, error);
      if (msg) set_fail(error, msg);
      g_free(msg);
      pdfcopy_free(c);
    }
  }
  return ok;
}

static GByteArray *empty_font(void) {
  static const guint8 head[54] = {0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0x5f, 0x0f, 0x3c, 0xf5, 0, 3, 4, 0, [44] = 0, [46] = 0, 3, 0, 2};
  static const guint8 hhea[36] = {0, 1, 0, 0, 4, 0, 0, 0, 0, 0, 2, 0, [34] = 0, 2};
  static const guint8 maxp[32] = {0, 1, 0, 0, 0, 2, [14] = 0, 2};
  static const guint8 hmtx[8] = {2, 0, 0, 0, 2, 0, 0, 0};
  static const guint8 loca[8] = {0}, glyf[4] = {0};
  static const guint8 post[32] = {0, 3, 0, 0};
  const struct { const char *tag; const guint8 *d; guint n; } t[] = {
    {"glyf", glyf, 4}, {"head", head, 54}, {"hhea", hhea, 36}, {"hmtx", hmtx, 8}, {"loca", loca, 6}, {"maxp", maxp, 32}, {"post", post, 32}};
  guint n = G_N_ELEMENTS(t), at = 12 + 16 * n;
  GByteArray *f = g_byte_array_new();
  const guint8 start[12] = {0, 1, 0, 0, 0, n, 0, 64, 0, 2, 0, n * 16 - 64};
  g_byte_array_append(f, start, 12);
  for (guint i = 0; i < n; i++) {
    guint32 sum = 0;
    for (guint k = 0; k < t[i].n; k++) sum += (guint32)t[i].d[k] << (24 - 8 * (k & 3));
    guint32 rec[3] = {GUINT32_TO_BE(sum), GUINT32_TO_BE(at), GUINT32_TO_BE(t[i].n)};
    g_byte_array_append(f, (const guint8 *)t[i].tag, 4);
    g_byte_array_append(f, (const guint8 *)rec, 12);
    at += (t[i].n + 3) & ~3u;
  }
  for (guint i = 0; i < n; i++) {
    static const guint8 pad[4];
    g_byte_array_append(f, t[i].d, t[i].n);
    g_byte_array_append(f, pad, (4 - (t[i].n & 3)) & 3);
  }
  return f;
}

static pdf_obj *add_bytes(fz_context *ctx, pdf_document *doc, const void *d, size_t n, int length1) {
  fz_buffer *raw = NULL, *z = NULL;
  pdf_obj *dict = NULL, *r = NULL;
  fz_var(raw); fz_var(z); fz_var(dict); fz_var(r);
  fz_try(ctx) {
    raw = fz_new_buffer_from_copied_data(ctx, d, n);
    z = deflated(ctx, raw, FZ_DEFLATE_BEST);
    dict = pdf_new_dict(ctx, doc, 3);
    pdf_dict_put(ctx, dict, PDF_NAME(Filter), PDF_NAME(FlateDecode));
    if (length1) pdf_dict_put_int(ctx, dict, PDF_NAME(Length1), n);
    r = pdf_add_stream(ctx, doc, z, dict, 1);
  }
  fz_always(ctx) { fz_drop_buffer(ctx, raw); fz_drop_buffer(ctx, z); pdf_drop_obj(ctx, dict); }
  fz_catch(ctx) fz_rethrow(ctx);
  return r;
}

static pdf_obj *hidden_font(fz_context *ctx, pdf_document *doc) {
  static const char cmap[] =
    "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
    "/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n"
    "1 beginbfrange\n<0000> <FFFF> <0000>\nendbfrange\nendcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n";
  pdf_obj *font = NULL, *cid = NULL, *desc = NULL, *file = NULL, *uni = NULL, *map = NULL, *a;
  GByteArray *ttf = empty_font();
  guint8 *gids = g_new(guint8, 131072);
  for (int i = 0; i < 65536; i++) { gids[2 * i] = 0; gids[2 * i + 1] = 1; }
  fz_var(font); fz_var(cid); fz_var(desc); fz_var(file); fz_var(uni); fz_var(map);
  fz_try(ctx) {
    file = add_bytes(ctx, doc, ttf->data, ttf->len, 1);
    map = add_bytes(ctx, doc, gids, 131072, 0);
    uni = add_bytes(ctx, doc, cmap, sizeof cmap - 1, 0);
    desc = pdf_add_new_dict(ctx, doc, 10);
    pdf_dict_put(ctx, desc, PDF_NAME(Type), PDF_NAME(FontDescriptor));
    pdf_dict_put_name(ctx, desc, PDF_NAME(FontName), "GlyphLessFont");
    pdf_dict_put_int(ctx, desc, PDF_NAME(Flags), 5);
    pdf_dict_put_rect(ctx, desc, PDF_NAME(FontBBox), fz_make_rect(0, 0, 500, 1000));
    pdf_dict_put_int(ctx, desc, PDF_NAME(ItalicAngle), 0);
    pdf_dict_put_int(ctx, desc, PDF_NAME(Ascent), 1000);
    pdf_dict_put_int(ctx, desc, PDF_NAME(Descent), 0);
    pdf_dict_put_int(ctx, desc, PDF_NAME(CapHeight), 1000);
    pdf_dict_put_int(ctx, desc, PDF_NAME(StemV), 80);
    pdf_dict_put(ctx, desc, PDF_NAME(FontFile2), file);
    cid = pdf_add_new_dict(ctx, doc, 8);
    pdf_dict_put(ctx, cid, PDF_NAME(Type), PDF_NAME(Font));
    pdf_dict_put(ctx, cid, PDF_NAME(Subtype), PDF_NAME(CIDFontType2));
    pdf_dict_put_name(ctx, cid, PDF_NAME(BaseFont), "GlyphLessFont");
    pdf_dict_put(ctx, cid, PDF_NAME(CIDToGIDMap), map);
    a = pdf_dict_put_dict(ctx, cid, PDF_NAME(CIDSystemInfo), 3);
    pdf_dict_put_string(ctx, a, PDF_NAME(Registry), "Adobe", 5);
    pdf_dict_put_string(ctx, a, PDF_NAME(Ordering), "Identity", 8);
    pdf_dict_put_int(ctx, a, PDF_NAME(Supplement), 0);
    pdf_dict_put(ctx, cid, PDF_NAME(FontDescriptor), desc);
    pdf_dict_put_int(ctx, cid, PDF_NAME(DW), 500);
    font = pdf_add_new_dict(ctx, doc, 6);
    pdf_dict_put(ctx, font, PDF_NAME(Type), PDF_NAME(Font));
    pdf_dict_put(ctx, font, PDF_NAME(Subtype), PDF_NAME(Type0));
    pdf_dict_put_name(ctx, font, PDF_NAME(BaseFont), "GlyphLessFont");
    pdf_dict_put_name(ctx, font, PDF_NAME(Encoding), "Identity-H");
    a = pdf_dict_put_array(ctx, font, PDF_NAME(DescendantFonts), 1);
    pdf_array_push(ctx, a, cid);
    pdf_dict_put(ctx, font, PDF_NAME(ToUnicode), uni);
  }
  fz_always(ctx) {
    g_byte_array_unref(ttf);
    g_free(gids);
    pdf_drop_obj(ctx, file); pdf_drop_obj(ctx, map); pdf_drop_obj(ctx, uni); pdf_drop_obj(ctx, desc); pdf_drop_obj(ctx, cid);
  }
  fz_catch(ctx) { pdf_drop_obj(ctx, font); fz_rethrow(ctx); }
  return font;
}

static pdf_obj *own_dict(fz_context *ctx, pdf_document *doc, pdf_obj *parent, pdf_obj *key, pdf_obj *from) {
  pdf_obj *d = pdf_is_dict(ctx, from) ? pdf_copy_dict(ctx, pdf_resolve_indirect(ctx, from)) : pdf_new_dict(ctx, doc, 2);
  pdf_dict_put_drop(ctx, parent, key, d);
  return pdf_dict_get(ctx, parent, key);
}

void pdf_text_layer(fz_context *ctx, pdf_document *doc, int index, GArray *words, int turn, pdf_obj **font) {
  if (!words || !words->len) return;
  pdf_page *page = NULL;
  pdf_obj *st = NULL, *pre = NULL, *arr = NULL;
  fz_buffer *buf = NULL, *q = NULL;
  fz_var(page); fz_var(st); fz_var(pre); fz_var(arr); fz_var(buf); fz_var(q);
  fz_try(ctx) {
    page = pdf_load_page(ctx, doc, index);
    fz_rect box;
    fz_matrix ctm;
    pdf_page_transform(ctx, page, &box, &ctm);
    fz_rect view = pdf_bound_page(ctx, page, FZ_CROP_BOX);
    fz_matrix inv = fz_invert_matrix(ctm);
    if (!*font) *font = hidden_font(ctx, doc);
    buf = fz_new_buffer(ctx, 4096);
    fz_append_string(ctx, buf, "\nQ\nq\n3 Tr\n");
    for (guint i = 0; i < words->len; i++) {
      PWord *w = &g_array_index(words, PWord, i);
      glong n = 0;
      gunichar2 *u = g_utf8_to_utf16(w->text, -1, NULL, &n, NULL);
      PRect r = {w->r.x0 + view.x0, w->r.y0 + view.y0, w->r.x1 + view.x0, w->r.y1 + view.y0};
      double len = turn % 180 ? r.y1 - r.y0 : r.x1 - r.x0, size = turn % 180 ? r.x1 - r.x0 : r.y1 - r.y0;
      if (u && n > 0 && len > .1 && size > .1) {
        fz_matrix t = turn == 90 ? (fz_matrix){0, 1, 1, 0, r.x0, r.y0} : turn == 180 ? (fz_matrix){-1, 0, 0, 1, r.x1, r.y0}
                    : turn == 270 ? (fz_matrix){0, -1, -1, 0, r.x1, r.y1} : (fz_matrix){1, 0, 0, -1, r.x0, r.y1};
        t = fz_concat(t, inv);
        fz_append_printf(ctx, buf, "BT /OdHidden %g Tf %g Tz %g %g %g %g %g %g Tm <", size, len / (n * .5 * size) * 100, t.a, t.b, t.c, t.d, t.e, t.f);
        for (glong k = 0; k < n; k++) fz_append_printf(ctx, buf, "%04x", u[k]);
        fz_append_string(ctx, buf, "0020> Tj ET\n");
      }
      g_free(u);
    }
    fz_append_string(ctx, buf, "Q\n");
    st = add_bytes(ctx, doc, buf->data, buf->len, 0);
    pre = add_bytes(ctx, doc, "q\n", 2, 0);
    arr = pdf_new_array(ctx, doc, 4);
    pdf_array_push(ctx, arr, pre);
    pdf_obj *old = pdf_dict_get(ctx, page->obj, PDF_NAME(Contents));
    if (pdf_is_array(ctx, old)) for (int i = 0; i < pdf_array_len(ctx, old); i++) pdf_array_push(ctx, arr, pdf_array_get(ctx, old, i));
    else if (old) pdf_array_push(ctx, arr, old);
    pdf_array_push(ctx, arr, st);
    pdf_dict_put(ctx, page->obj, PDF_NAME(Contents), arr);
    pdf_obj *res = own_dict(ctx, doc, page->obj, PDF_NAME(Resources), pdf_dict_get_inheritable(ctx, page->obj, PDF_NAME(Resources)));
    pdf_obj *fonts = own_dict(ctx, doc, res, PDF_NAME(Font), pdf_dict_get(ctx, res, PDF_NAME(Font)));
    pdf_dict_puts(ctx, fonts, "OdHidden", *font);
  }
  fz_always(ctx) {
    pdf_drop_obj(ctx, st); pdf_drop_obj(ctx, pre); pdf_drop_obj(ctx, arr);
    fz_drop_buffer(ctx, buf);
    fz_drop_page(ctx, (fz_page *)page);
  }
  fz_catch(ctx) fz_rethrow(ctx);
}

static gboolean bilevel(cairo_surface_t *s) {
  int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), st = cairo_image_surface_get_stride(s);
  const guint8 *d = cairo_image_surface_get_data(s);
  gsize odd = 0, all = 0;
  for (int y = 0; y < h; y += 3)
    for (int x = 0; x < w; x += 3, all++) {
      guint32 p = *(const guint32 *)(d + (gsize)y * st + x * 4);
      int r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
      if (ABS(r - g) > 12 || ABS(g - b) > 12) return FALSE;
      odd += g > 50 && g < 205;
    }
  return odd < all / 12;
}

static pdf_obj *add_picture(fz_context *ctx, pdf_document *doc, cairo_surface_t *s) {
  int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), st = cairo_image_surface_get_stride(s);
  const guint8 *d = cairo_image_surface_get_data(s);
  char *data = NULL;
  gsize n = 0;
  gboolean bits = bilevel(s);
  if (bits) {
    int row = (w + 7) / 8;
    n = (gsize)row * h;
    data = g_malloc0(n);
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++)
        if ((((const guint32 *)(d + (gsize)y * st))[x] >> 8 & 255) > 127) data[(gsize)y * row + x / 8] |= 0x80 >> (x & 7);
  } else {
    GdkPixbuf *p = gdk_pixbuf_get_from_surface(s, 0, 0, w, h);
    if (p) {
      gdk_pixbuf_save_to_buffer(p, &data, &n, "jpeg", NULL, "quality", "86", NULL);
      g_object_unref(p);
    }
    if (!data) fz_throw(ctx, FZ_ERROR_GENERIC, "cannot write a picture");
  }
  fz_buffer *raw = NULL, *z = NULL;
  pdf_obj *o = NULL, *r = NULL;
  fz_var(raw); fz_var(z); fz_var(o); fz_var(r);
  fz_try(ctx) {
    raw = fz_new_buffer_from_copied_data(ctx, (guint8 *)data, n);
    if (bits) z = deflated(ctx, raw, FZ_DEFLATE_DEFAULT);
    o = pdf_new_dict(ctx, doc, 8);
    pdf_dict_put(ctx, o, PDF_NAME(Type), PDF_NAME(XObject));
    pdf_dict_put(ctx, o, PDF_NAME(Subtype), PDF_NAME(Image));
    pdf_dict_put_int(ctx, o, PDF_NAME(Width), w);
    pdf_dict_put_int(ctx, o, PDF_NAME(Height), h);
    pdf_dict_put_int(ctx, o, PDF_NAME(BitsPerComponent), bits ? 1 : 8);
    pdf_dict_put(ctx, o, PDF_NAME(ColorSpace), bits ? PDF_NAME(DeviceGray) : PDF_NAME(DeviceRGB));
    pdf_dict_put(ctx, o, PDF_NAME(Filter), bits ? PDF_NAME(FlateDecode) : PDF_NAME(DCTDecode));
    r = pdf_add_stream(ctx, doc, bits ? z : raw, o, 1);
  }
  fz_always(ctx) { g_free(data); fz_drop_buffer(ctx, raw); fz_drop_buffer(ctx, z); pdf_drop_obj(ctx, o); }
  fz_catch(ctx) fz_rethrow(ctx);
  return r;
}

static void add_drawn_page(fz_context *ctx, pdf_document *doc, PSrc *s, int index) {
  double dpi = 300, w = s->w[index], h = s->h[index];
  dpi = MIN(dpi, sqrt(MAX_PIXELS / (w * h)) * 72);
  cairo_surface_t *surf = s->render(s, index, dpi / 72);
  if (surf && dpi > 200 && !bilevel(surf)) {
    cairo_surface_destroy(surf);
    surf = s->render(s, index, 200 / 72.0);
  }
  pdf_obj *im = NULL, *res = NULL, *page = NULL;
  fz_buffer *b = NULL;
  fz_var(im); fz_var(res); fz_var(page); fz_var(b);
  fz_try(ctx) {
    b = fz_new_buffer(ctx, 64);
    res = pdf_new_dict(ctx, doc, 1);
    if (surf) {
      im = add_picture(ctx, doc, surf);
      pdf_obj *x = pdf_dict_put_dict(ctx, res, PDF_NAME(XObject), 1);
      pdf_dict_puts(ctx, x, "Im0", im);
      fz_append_printf(ctx, b, "q %g 0 0 %g 0 0 cm /Im0 Do Q\n", w, h);
    }
    page = pdf_add_page(ctx, doc, fz_make_rect(0, 0, w, h), 0, res, b);
    pdf_insert_page(ctx, doc, -1, page);
  }
  fz_always(ctx) {
    if (surf) cairo_surface_destroy(surf);
    pdf_drop_obj(ctx, im); pdf_drop_obj(ctx, res); pdf_drop_obj(ctx, page);
    fz_drop_buffer(ctx, b);
  }
  fz_catch(ctx) fz_rethrow(ctx);
}

static double add_run_page(fz_context *ctx, pdf_document *doc, PSrc *s, int index) {
  fz_page *page = NULL;
  fz_device *dev = NULL;
  pdf_obj *res = NULL, *obj = NULL;
  fz_buffer *b = NULL;
  double k = 1;
  fz_var(page); fz_var(dev); fz_var(res); fz_var(obj); fz_var(b); fz_var(k);
  fz_try(ctx) {
    page = fz_load_page(ctx, ((MuSrc *)s->impl)->doc, index);
    fz_rect r = fz_bound_page(ctx, page);
    double w = r.x1 - r.x0, h = r.y1 - r.y0;
    if (s->scan && MAX(w, h) > 1000) k = 842 / MAX(w, h);
    fz_rect box = {0, 0, MAX(1, w * k), MAX(1, h * k)};
    dev = pdf_page_write(ctx, doc, box, &res, &b);
    fz_run_page(ctx, page, dev, fz_concat(fz_translate(-r.x0, -r.y0), fz_scale(k, k)), NULL);
    fz_close_device(ctx, dev);
    obj = pdf_add_page(ctx, doc, box, 0, res, b);
    pdf_insert_page(ctx, doc, -1, obj);
  }
  fz_always(ctx) {
    fz_drop_device(ctx, dev);
    fz_drop_page(ctx, page);
    pdf_drop_obj(ctx, res); pdf_drop_obj(ctx, obj);
    fz_drop_buffer(ctx, b);
  }
  fz_catch(ctx) fz_rethrow(ctx);
  return k;
}

static void quiet(void *user, const char *message) {}

static fz_context *new_context(void) {
  fz_context *ctx = fz_new_context(NULL, NULL, 32u << 20);
  if (!ctx) return NULL;
  fz_set_warning_callback(ctx, quiet, NULL);
  fz_set_error_callback(ctx, quiet, NULL);
  fz_try(ctx) fz_register_document_handlers(ctx);
  fz_catch(ctx) {}
  return ctx;
}

static gboolean convert(PSrc *s, const int *pages, int n, const char *path, PdfTick tick, gpointer data, GError **error) {
  gboolean mu = s->render_print != NULL, ok = FALSE;
  fz_context *ctx = mu ? ((MuSrc *)s->impl)->ctx : new_context();
  pdf_document *doc = NULL;
  pdf_obj *font = NULL;
  char *msg = NULL;
  int err = G_IO_ERROR_FAILED, i = 0;
  if (!ctx) { set_fail(error, NULL); return FALSE; }
  fz_var(doc); fz_var(font); fz_var(ok); fz_var(i);
  if (mu) g_mutex_lock(&s->lock);
  fz_try(ctx) {
    doc = pdf_create_document(ctx);
    for (i = 0; i < n; i++) {
      int p = pages ? pages[i] : i;
      double k = 1;
      GArray *words = NULL;
      if (tick && !tick(data, i, n)) break;
      if (mu) {
        k = add_run_page(ctx, doc, s, p);
        GArray *w = psrc_ocr_words(s, p);
        if (w) {
          words = pwords_new();
          for (guint j = 0; j < w->len; j++) {
            PWord *x = &g_array_index(w, PWord, j);
            pwords_add(words, (PRect){x->r.x0 * k, x->r.y0 * k, x->r.x1 * k, x->r.y1 * k}, x->text, x->line);
          }
        }
        g_mutex_unlock(&s->lock);
        g_thread_yield();
        g_mutex_lock(&s->lock);
      } else {
        add_drawn_page(ctx, doc, s, p);
        words = s->words ? s->words(s, p) : NULL;
      }
      fz_try(ctx) pdf_text_layer(ctx, doc, i, words, 0, &font);
      fz_always(ctx) if (words) g_array_unref(words);
      fz_catch(ctx) fz_rethrow(ctx);
    }
    if (i == n) {
      fz_try(ctx) pdf_subset_fonts(ctx, doc, 0, NULL);
      fz_catch(ctx) {}
      pdf_write_options w = pdf_default_write_options;
      w.do_compress = w.do_compress_images = w.do_compress_fonts = 1;
      w.do_garbage = 1;
      pdf_save_document(ctx, doc, path, &w);
      ok = TRUE;
    } else err = G_IO_ERROR_CANCELLED;
  }
  fz_always(ctx) { pdf_drop_obj(ctx, font); pdf_drop_document(ctx, doc); }
  fz_catch(ctx) msg = g_strdup(fz_caught_message(ctx));
  if (mu) g_mutex_unlock(&s->lock); else fz_drop_context(ctx);
  if (!ok && error && !*error) g_set_error(error, G_IO_ERROR, err, "%s", msg ? msg : _("Отменено"));
  g_free(msg);
  return ok;
}

char *pdf_temp_of(PSrc *s, const int *pages, int n, PdfTick tick, gpointer data, GError **error) {
  char *path = pdf_temp_path();
  if (!path) { set_fail(error, _("Нет места для временного файла")); return NULL; }
  if (!pages) n = s->n;
  if (psrc_is_pdf(s) ? pdfout_write(s, path, 0600, error) : convert(s, pages, n, path, tick, data, error)) return path;
  g_unlink(path);
  g_free(path);
  return NULL;
}

PdfCopy *pdfcopy_open(const char *path, const char *password, GError **error) {
  PdfCopy *c = g_new0(PdfCopy, 1);
  c->ctx = new_context();
  char *msg = NULL;
  gboolean ok = FALSE;
  fz_var(ok);
  if (c->ctx) {
    fz_stream *f = NULL;
    fz_var(f);
    fz_try(c->ctx) {
      f = fz_open_file(c->ctx, path);
      c->doc = pdf_open_document_with_stream(c->ctx, f);
      if (pdf_needs_password(c->ctx, c->doc) && !pdf_authenticate_password(c->ctx, c->doc, password ? password : "")) fz_throw(c->ctx, FZ_ERROR_ARGUMENT, "password");
      ok = TRUE;
    }
    fz_always(c->ctx) fz_drop_stream(c->ctx, f);
    fz_catch(c->ctx) msg = g_strdup(fz_caught_message(c->ctx));
  }
  if (!ok) { set_fail(error, msg); pdfcopy_free(c); c = NULL; }
  g_free(msg);
  return c;
}

PdfCopy *pdfcopy_new(PSrc *s, const int *pages, int n, PdfTick tick, gpointer data, GError **error) {
  gboolean pdf = psrc_is_pdf(s);
  char *path = pdf_temp_of(s, pages, n, tick, data, error);
  if (!path) return NULL;
  PdfCopy *c = pdfcopy_open(path, pdf ? ((MuSrc *)s->impl)->password : NULL, error);
  g_unlink(path);
  g_free(path);
  if (c && pdf && pages) {
    gboolean ok = FALSE;
    fz_var(ok);
    fz_try(c->ctx) {
      pdf_order_pages(c->ctx, c->doc, pages, n);
      pdf_prune(c->ctx, c->doc);
      ok = TRUE;
    }
    fz_catch(c->ctx) set_fail(error, fz_caught_message(c->ctx));
    if (!ok) { pdfcopy_free(c); c = NULL; }
  }
  return c;
}

void pdfcopy_free(PdfCopy *c) {
  if (!c) return;
  if (c->ctx) {
    pdf_drop_document(c->ctx, c->doc);
    fz_drop_context(c->ctx);
  }
  g_free(c);
}

gboolean pdfcopy_save(PdfCopy *c, const char *path, GError **error) {
  char *tmp = g_strdup_printf("%s.od-tmp-%d", path, (int)getpid()), *msg = NULL;
  gboolean ok = FALSE;
  fz_var(ok);
  fz_try(c->ctx) {
    pdf_write_options w = pdf_default_write_options;
    w.do_garbage = 3;
    w.do_compress = w.do_compress_images = w.do_compress_fonts = 1;
    w.do_use_objstms = 1;
    pdf_save_document(c->ctx, c->doc, tmp, &w);
    ok = TRUE;
  }
  fz_catch(c->ctx) msg = g_strdup(fz_caught_message(c->ctx));
  struct stat st;
  if (ok && !stat(path, &st)) chmod(tmp, st.st_mode & 07777);
  if (ok && g_rename(tmp, path)) { ok = FALSE; msg = g_strdup(_("Нельзя заменить файл")); }
  if (!ok) { g_unlink(tmp); set_fail(error, msg); }
  g_free(msg);
  g_free(tmp);
  return ok;
}

void psrc_print_page(PSrc *s, int page, cairo_t *cr) {
  if (page < 0 || page >= s->n) return;
  double w = s->w[page], h = s->h[page], dx = 1, dy = 0, dsx = 1, dsy = 1;
  cairo_user_to_device_distance(cr, &dx, &dy);
  double scale = MAX(.05, hypot(dx, dy));
  cairo_surface_t *to = cairo_get_target(cr);
  if (cairo_surface_get_type(to) == CAIRO_SURFACE_TYPE_IMAGE) {
    cairo_surface_get_device_scale(to, &dsx, &dsy);
    scale *= dsx;
  } else scale *= 300 / 72.0;
  scale = MIN(scale, sqrt(MAX_PIXELS / (w * h)));
  cairo_surface_t *surf = (s->render_print ? s->render_print : s->render)(s, page, scale);
  if (!surf) return;
  cairo_surface_flush(surf);
  int pw = cairo_image_surface_get_width(surf), ph = cairo_image_surface_get_height(surf);
  cairo_surface_t *flat = cairo_image_surface_create_for_data(cairo_image_surface_get_data(surf), CAIRO_FORMAT_RGB24, pw, ph, cairo_image_surface_get_stride(surf));
  static const cairo_user_data_key_t key;
  cairo_surface_set_user_data(flat, &key, surf, (cairo_destroy_func_t)cairo_surface_destroy);
  cairo_save(cr);
  cairo_scale(cr, w / pw, h / ph);
  cairo_set_source_surface(cr, flat, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
  cairo_paint(cr);
  cairo_restore(cr);
  cairo_surface_destroy(flat);
}

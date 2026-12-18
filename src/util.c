#include "platform/platform.h"
#include "i18n.h"
#include "util.h"
#include "doc.h"
#include "crypt/crypt.h"
#include <unistd.h>
#ifndef G_OS_WIN32
#include <sys/file.h>
#endif
#include <fcntl.h>
#include <errno.h>
#include <archive.h>
#include <archive_entry.h>
#include <libxml/parser.h>
#include <glib/gstdio.h>
#include <string.h>
#include <stdarg.h>

OdDoc *od_doc_new(const OdDocOps *ops, const char *path, const char *kind, guint caps) {
  OdDoc *d = g_new0(OdDoc, 1);
  d->ops = ops;
  d->path = g_strdup(path);
  d->kind = kind;
  d->caps = caps;
  return d;
}

void od_doc_changed(OdDoc *doc) {
  if (doc && doc->notify) doc->notify(doc, doc->notify_data);
}

void od_doc_set_modified(OdDoc *doc, gboolean modified) {
  if (doc->modified == modified) return;
  doc->modified = modified;
  od_doc_changed(doc);
}

void od_doc_set_status(OdDoc *doc, const char *fmt, ...) {
  char *s = NULL;
  if (fmt) {
    va_list ap;
    va_start(ap, fmt);
    s = g_strdup_vprintf(fmt, ap);
    va_end(ap);
  }
  if (!g_strcmp0(s, doc->status)) { g_free(s); return; }
  g_free(doc->status);
  doc->status = s;
  od_doc_changed(doc);
}

void od_doc_free(OdDoc *doc) {
  if (!doc) return;
  if (doc->ops && doc->ops->free) doc->ops->free(doc);
  if (doc->view) g_object_unref(doc->view);
  if (doc->edit_bar) g_object_unref(doc->edit_bar);
  g_free(doc->path);
  g_free(doc->status);
  g_free(doc);
}

struct OdZip {
  GPtrArray *names;
  GHashTable *data;
};

static const char *norm(const char *name) {
  while (*name == '/') name++;
  return name;
}

guint64 od_unpack_limit(guint64 packed) { return MIN(((guint64)1 << 30) + 4 * packed, (guint64)4000 << 20); }

static OdZip *zip_read(const char *path, GBytes *bytes, GError **error) {
  struct archive *a = archive_read_new();
  archive_read_support_format_zip(a);
  if ((bytes ? archive_read_open_memory(a, g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes)) : archive_read_open_filename(a, path, 1 << 16)) != ARCHIVE_OK) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Не удалось открыть архив: %s"), archive_error_string(a));
    archive_read_free(a);
    return NULL;
  }
  OdZip *z = g_new0(OdZip, 1);
  z->names = g_ptr_array_new_with_free_func(g_free);
  z->data = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_bytes_unref);
  struct archive_entry *e;
  GStatBuf st;
  guint64 room = od_unpack_limit(bytes ? g_bytes_get_size(bytes) : !g_stat(path, &st) ? (guint64)st.st_size : 0);
  gboolean bomb = FALSE;
  while (!bomb && archive_read_next_header(a, &e) == ARCHIVE_OK) {
    const char *name = archive_entry_pathname(e);
    if (!name || archive_entry_filetype(e) == AE_IFDIR) { archive_read_data_skip(a); continue; }
    GByteArray *buf = g_byte_array_new();
    char chunk[65536];
    la_ssize_t n;
    while ((n = archive_read_data(a, chunk, sizeof chunk)) > 0) {
      if ((bomb = (guint64)n > room)) break;
      room -= n;
      g_byte_array_append(buf, (guint8 *)chunk, n);
    }
    char *key = g_strdup(norm(name));
    if (!g_hash_table_contains(z->data, key)) g_ptr_array_add(z->names, g_strdup(key));
    g_hash_table_replace(z->data, key, g_byte_array_free_to_bytes(buf));
  }
  archive_read_free(a);
  if (bomb) {
    od_zip_free(z);
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Внутри файла слишком много данных. Похоже, он сделан, чтобы занять всю память."));
    return NULL;
  }
  if (!z->names->len) {
    od_zip_free(z);
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Файл повреждён или это не документ"));
    return NULL;
  }
  return z;
}

OdZip *od_zip_open(const char *path, GError **error) { return zip_read(od_plain_path(path), NULL, error); }
OdZip *od_zip_open_bytes(GBytes *bytes, GError **error) { return zip_read(NULL, bytes, error); }

GBytes *od_zip_get(OdZip *zip, const char *name) {
  GBytes *b = g_hash_table_lookup(zip->data, norm(name));
  if (!b) {
    GHashTableIter it; gpointer k, v;
    g_hash_table_iter_init(&it, zip->data);
    while (g_hash_table_iter_next(&it, &k, &v))
      if (!g_ascii_strcasecmp(k, norm(name))) { b = v; break; }
  }
  return b ? g_bytes_ref(b) : NULL;
}

char *od_zip_get_text(OdZip *zip, const char *name) {
  GBytes *b = od_zip_get(zip, name);
  if (!b) return NULL;
  gsize n;
  const char *d = g_bytes_get_data(b, &n);
  char *s = g_strndup(d, n);
  g_bytes_unref(b);
  return s;
}

gboolean od_zip_has(OdZip *zip, const char *name) { return g_hash_table_contains(zip->data, norm(name)); }
GPtrArray *od_zip_names(OdZip *zip) { return zip->names; }

void od_zip_free(OdZip *zip) {
  if (!zip) return;
  g_ptr_array_unref(zip->names);
  g_hash_table_unref(zip->data);
  g_free(zip);
}

GHashTable *od_zip_replace_table(void) {
  return g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_bytes_unref);
}

static gboolean zip_put(struct archive *w, const char *name, GBytes *bytes, GError **error) {
  gsize n;
  const void *d = g_bytes_get_data(bytes, &n);
  struct archive_entry *e = archive_entry_new();
  archive_entry_set_pathname(e, name);
  archive_entry_set_filetype(e, AE_IFREG);
  archive_entry_set_perm(e, 0644);
  archive_entry_set_size(e, n);
  archive_entry_set_mtime(e, g_get_real_time() / G_USEC_PER_SEC, 0);
  if (!strcmp(name, "mimetype")) archive_write_zip_set_compression_store(w);
  else archive_write_zip_set_compression_deflate(w);
  if (archive_write_header(w, e) != ARCHIVE_OK || (n && archive_write_data(w, d, n) < 0)) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Ошибка записи: %s"), archive_error_string(w));
    archive_entry_free(e);
    return FALSE;
  }
  archive_entry_free(e);
  return TRUE;
}

static struct archive *zip_begin(const char *tmp, GError **error) {
  struct archive *w = archive_write_new();
  archive_write_set_format_zip(w);
  if (archive_write_open_filename(w, tmp) != ARCHIVE_OK) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Нельзя записать файл: %s"), archive_error_string(w));
    archive_write_free(w);
    return NULL;
  }
  return w;
}

static char *zip_tmp(const char *dst) {
  char *safe = od_safe_tmp(dst);
  return safe ? safe : g_strdup_printf("%s.od-tmp-%d", dst, (int)getpid());
}

static gboolean zip_finish(struct archive *w, const char *tmp, const char *dst, gboolean ok, GError **error) {
  if (archive_write_close(w) != ARCHIVE_OK && ok) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Ошибка записи: %s"), archive_error_string(w));
    ok = FALSE;
  }
  archive_write_free(w);
  if (od_mem_fd(tmp) >= 0) return od_safe_commit(tmp, dst, ok, error);
  if (ok && g_rename(tmp, dst) != 0) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Нельзя заменить файл %s"), dst);
    ok = FALSE;
  }
  if (!ok) g_unlink(tmp); else od_safe_written(dst);
  return ok;
}

gboolean od_zip_rewrite(const char *src, const char *dst, GHashTable *replace, GError **error) {
  OdZip *z = od_zip_open(src, error);
  if (!z) return FALSE;
  char *tmp = zip_tmp(dst);
  struct archive *w = zip_begin(tmp, error);
  gboolean ok = w != NULL;
  for (guint i = 0; ok && i < z->names->len; i++) {
    const char *name = z->names->pdata[i];
    GBytes *b;
    if (replace && g_hash_table_lookup_extended(replace, name, NULL, (gpointer *)&b)) {
      if (b) ok = zip_put(w, name, b, error);
    } else ok = zip_put(w, name, g_hash_table_lookup(z->data, name), error);
  }
  if (ok && replace) {
    GHashTableIter it; gpointer k, v;
    g_hash_table_iter_init(&it, replace);
    while (ok && g_hash_table_iter_next(&it, &k, &v))
      if (v && !g_hash_table_contains(z->data, k)) ok = zip_put(w, k, v, error);
  }
  if (w) ok = zip_finish(w, tmp, dst, ok, error);
  g_free(tmp);
  od_zip_free(z);
  return ok;
}

gboolean od_zip_write(const char *dst, GPtrArray *names, GHashTable *contents, GError **error) {
  char *tmp = zip_tmp(dst);
  struct archive *w = zip_begin(tmp, error);
  gboolean ok = w != NULL;
  for (guint i = 0; ok && i < names->len; i++) {
    GBytes *b = g_hash_table_lookup(contents, names->pdata[i]);
    if (b) ok = zip_put(w, names->pdata[i], b, error);
  }
  if (w) ok = zip_finish(w, tmp, dst, ok, error);
  g_free(tmp);
  return ok;
}

xmlDocPtr od_xml_parse(GBytes *bytes) {
  if (!bytes) return NULL;
  gsize n;
  const char *d = g_bytes_get_data(bytes, &n);
  return xmlReadMemory(d, (int)n, NULL, NULL, XML_PARSE_NONET | XML_PARSE_HUGE | XML_PARSE_NOWARNING | XML_PARSE_NOERROR);
}

gboolean od_xml_is(xmlNodePtr node, const char *local_name) {
  return node && node->type == XML_ELEMENT_NODE && !strcmp((const char *)node->name, local_name);
}

xmlNodePtr od_xml_child(xmlNodePtr node, const char *local_name) {
  if (!node) return NULL;
  for (xmlNodePtr c = node->children; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE && (!local_name || !strcmp((const char *)c->name, local_name))) return c;
  return NULL;
}

xmlNodePtr od_xml_next(xmlNodePtr node, const char *local_name) {
  for (xmlNodePtr c = node ? node->next : NULL; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE && (!local_name || !strcmp((const char *)c->name, local_name))) return c;
  return NULL;
}

xmlNodePtr od_xml_find(xmlNodePtr node, const char *local_name) {
  if (!node) return NULL;
  for (xmlNodePtr c = node->children; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE) continue;
    if (!strcmp((const char *)c->name, local_name)) return c;
    xmlNodePtr r = od_xml_find(c, local_name);
    if (r) return r;
  }
  return NULL;
}

char *od_xml_attr(xmlNodePtr node, const char *local_name) {
  if (!node) return NULL;
  for (xmlAttrPtr a = node->properties; a; a = a->next) {
    if (strcmp((const char *)a->name, local_name)) continue;
    xmlChar *v = xmlNodeListGetString(node->doc, a->children, 1);
    char *r = g_strdup(v ? (const char *)v : "");
    xmlFree(v);
    return r;
  }
  return NULL;
}

char *od_xml_text(xmlNodePtr node) {
  if (!node) return NULL;
  xmlChar *c = xmlNodeGetContent(node);
  char *r = g_strdup(c ? (const char *)c : "");
  xmlFree(c);
  return r;
}

GBytes *od_xml_dump(xmlDocPtr doc) {
  xmlChar *mem = NULL;
  int size = 0;
  xmlDocDumpMemoryEnc(doc, &mem, &size, "UTF-8");
  GBytes *b = g_bytes_new(mem, size);
  xmlFree(mem);
  return b;
}

char *od_ext(const char *path) {
  const char *base = strrchr(path, '/');
#ifdef G_OS_WIN32
  const char *back = strrchr(path, '\\');
  if (back > base) base = back;
#endif
  base = base ? base + 1 : path;
  const char *dot = strrchr(base, '.');
  return g_ascii_strdown(dot ? dot + 1 : "", -1);
}

G_GNUC_UNUSED static const char *icon_by_ext(const char *path) {
  static const struct { const char *icon, *exts; } kinds[] = {
    {"x-office-document", " docx docm dotx dotm doc dot odt ott fodt rtf "},
    {"x-office-spreadsheet", " xlsx xlsm xltx xltm xlsb xls ods ots fods csv tsv "},
    {"x-office-presentation", " pptx pptm ppsx ppsm potx potm ppt pps pot odp otp fodp "},
    {"application-pdf", " pdf xps oxps "},
    {"image-vnd.djvu", " djvu djv "},
    {"application-epub+zip", " epub fb2 mobi azw3 azw "},
    {"application-x-cbr", " cbz cbr cb7 cbt "},
    {"text-markdown", " md markdown "},
    {"message-rfc822", " eml ipynb "},
    {"text-html", " html htm xhtml "},
    {"image-x-generic", " png jpg jpeg tiff tif webp svg gif bmp "},
    {"text-x-generic", " txt log rst org adoc tex srt vtt json xml yaml yml toml ini nfo "},
  };
  char *ext = od_ext(path), *key = g_strdup_printf(" %s ", ext);
  const char *r = "unknown";
  for (guint i = 0; i < G_N_ELEMENTS(kinds); i++) if (*ext && strstr(kinds[i].exts, key)) { r = kinds[i].icon; break; }
  g_free(ext); g_free(key);
  return r;
}

GIcon *od_file_gicon(const char *path) {
#if defined(G_OS_WIN32) || defined(__APPLE__)
  return g_themed_icon_new(icon_by_ext(path));
#endif
  GFile *f = g_file_new_for_path(path);
  GFileInfo *info = g_file_query_info(f, G_FILE_ATTRIBUTE_STANDARD_ICON, 0, NULL, NULL);
  GIcon *icon = NULL;
  if (info) {
    icon = g_file_info_get_icon(info);
    if (icon) g_object_ref(icon);
    g_object_unref(info);
  }
  if (!icon) {
    char *ct = g_content_type_guess(path, NULL, 0, NULL);
    icon = g_content_type_get_icon(ct);
    g_free(ct);
  }
  g_object_unref(f);
  return icon;
}

const char *od_soffice(void) {
  static gboolean done;
  static char *path;
  if (!done) {
    done = TRUE;
    const char *names[] = {"soffice", "libreoffice", "lowriter"};
    for (guint i = 0; i < G_N_ELEMENTS(names) && !path; i++) path = g_find_program_in_path(names[i]);
  }
  return path;
}

char *od_convert(const char *path, const char *format, GError **error) {
  if (od_safe_password(path)) {
    char *r = od_safe_convert(path, format);
    if (!r) g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("LibreOffice не смог преобразовать файл"));
    return r;
  }
  const char *office = od_soffice();
  if (!office) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                _("Для этого формата нужен LibreOffice"));
    return NULL;
  }
  GStatBuf st;
  if (g_stat(path, &st) != 0) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, _("Файл не найден"));
    return NULL;
  }
  char *key = g_strdup_printf("%s|%ld|%ld", path, (long)st.st_mtime, (long)st.st_size);
  char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA1, key, -1);
  char *dir = g_build_filename(g_get_user_cache_dir(), "docs", "convert", hash, NULL);
  char *base = g_path_get_basename(path);
  char *dot = strrchr(base, '.');
  if (dot) *dot = 0;
  char *outname = g_strdup_printf("%s.%s", base, format);
  char *out = g_build_filename(dir, outname, NULL);
  g_free(key); g_free(hash); g_free(outname); g_free(base);
  if (g_file_test(out, G_FILE_TEST_EXISTS)) { g_free(dir); return out; }
  g_mkdir_with_parents(dir, 0700);
  char *profile = g_strdup_printf("-env:UserInstallation=file://%s/docs/lo-profile", g_get_user_cache_dir());
  const char *argv[] = {office, profile, "--headless", "--norestore", "--convert-to", format, "--outdir", dir, path, NULL};
  int status = 0;
  char *lockname = g_build_filename(g_get_user_cache_dir(), "docs", "convert.lock", NULL);
  int lock = open(lockname, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  g_free(lockname);
  if (lock >= 0) while (flock(lock, LOCK_EX) < 0 && errno == EINTR) ;
  gboolean ran = g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                              NULL, NULL, NULL, NULL, &status, error);
  g_free(profile);
  if (lock >= 0) close(lock);
  g_free(dir);
  if (!ran) { g_free(out); return NULL; }
  if (!g_file_test(out, G_FILE_TEST_EXISTS)) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("LibreOffice не смог преобразовать файл"));
    g_free(out);
    return NULL;
  }
  return out;
}

char *od_human_size(goffset size) {
  static const char *const unit[] = {N_("Б"), N_("КБ"), N_("МБ"), N_("ГБ"), N_("ТБ")};
  double v = size;
  int u = 0;
  while (v >= 1024 && u < 4) { v /= 1024; u++; }
  char *t = g_strdup_printf(u && v < 100 ? "%.1f %s" : "%.0f %s", v, _(unit[u]));
  for (char *c = t; *c; c++) if (*c == '.' || *c == ',') *c = od_decimal_point();
  return t;
}

gboolean od_write_file_atomic(const char *path, const void *data, gsize len, GError **error) {
  if (od_safe_password(path)) return od_safe_write(path, data, len, error);
  GStatBuf st;
  int mode = g_stat(path, &st) == 0 ? (int)(st.st_mode & 07777) : 0666;
  gboolean ok = g_file_set_contents_full(path, data, len, G_FILE_SET_CONTENTS_CONSISTENT, mode, error);
  if (ok) od_safe_written(path);
  return ok;
}

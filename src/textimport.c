#include "textimport.h"
#include "ai/aidoc.h"
#include "i18n.h"
#include "util.h"
#include <gio/gio.h>
#include <libxml/HTMLparser.h>
#include <string.h>

static void esc(GString *o, const char *t) {
  for (const char *p = t; *p; p++) {
    if (strchr("\\`*_[]<>#|~!", *p)) g_string_append_c(o, '\\');
    g_string_append_c(o, *p);
  }
}

static char *to_utf8(const char *d, gsize n, const char *charset) {
  char *r = NULL;
  if (charset && *charset && g_ascii_strcasecmp(charset, "utf-8")) r = g_convert_with_fallback(d, n, "UTF-8", charset, "\xEF\xBF\xBD", NULL, NULL, NULL);
  if (!r && !g_utf8_validate(d, n, NULL)) r = g_convert(d, n, "UTF-8", "WINDOWS-1251", NULL, NULL, NULL);
  return r ? r : g_utf8_make_valid(d, n);
}

typedef struct { const char *s; gsize n; } Span;

static GBytes *unquote(const char *d, gsize n, const char *enc, gboolean header) {
  GByteArray *o = g_byte_array_sized_new(n);
  if (enc && !g_ascii_strncasecmp(enc, "base64", 6)) {
    char *c = g_malloc(n + 1);
    gsize k = 0;
    for (gsize i = 0; i < n; i++) if (g_ascii_isalnum(d[i]) || d[i] == '+' || d[i] == '/' || d[i] == '=') c[k++] = d[i];
    c[k] = 0;
    gsize len = 0;
    guchar *b = k > 1 ? g_base64_decode(c, &len) : NULL;
    if (b) g_byte_array_append(o, b, len);
    g_free(b); g_free(c);
  } else if (enc && !g_ascii_strncasecmp(enc, "quoted-printable", 16)) {
    for (gsize i = 0; i < n; i++) {
      guint8 c = d[i];
      if (c == '=' && i + 2 < n && g_ascii_isxdigit(d[i + 1]) && g_ascii_isxdigit(d[i + 2])) { c = g_ascii_xdigit_value(d[i + 1]) * 16 + g_ascii_xdigit_value(d[i + 2]); i += 2; }
      else if (c == '=') { while (i + 1 < n && d[i + 1] != '\n') i++; i++; continue; }
      else if (header && c == '_') c = ' ';
      g_byte_array_append(o, &c, 1);
    }
  } else g_byte_array_append(o, (const guint8 *)d, n);
  return g_byte_array_free_to_bytes(o);
}

static char *decode_header(const char *v) {
  GString *o = g_string_new(NULL);
  gboolean was = FALSE;
  for (const char *p = v; *p;) {
    char **w = NULL;
    const char *e = NULL;
    if (p[0] == '=' && p[1] == '?') {
      const char *a = strchr(p + 2, '?'), *b = a ? strchr(a + 1, '?') : NULL;
      e = b ? strstr(b + 1, "?=") : NULL;
      if (e) {
        char *set = g_strndup(p + 2, a - p - 2);
        GBytes *x = unquote(b + 1, e - b - 1, (a[1] | 32) == 'b' ? "base64" : "quoted-printable", TRUE);
        char *t = to_utf8(g_bytes_get_data(x, NULL), g_bytes_get_size(x), set);
        if (was) g_strchomp(o->str), o->len = strlen(o->str);
        g_string_append(o, t);
        g_free(t); g_free(set);
        g_bytes_unref(x);
        p = e + 2;
        was = TRUE;
        continue;
      }
    }
    (void)w;
    if (!g_ascii_isspace(*p)) was = FALSE;
    g_string_append_c(o, *p++);
  }
  char *t = to_utf8(o->str, o->len, NULL);
  g_string_free(o, TRUE);
  return t;
}

static char *header(Span h, const char *name) {
  gsize nl = strlen(name);
  for (const char *p = h.s, *end = h.s + h.n; p < end;) {
    const char *e = memchr(p, '\n', end - p);
    if (!e) e = end;
    if ((gsize)(e - p) > nl && !g_ascii_strncasecmp(p, name, nl) && p[nl] == ':') {
      GString *v = g_string_new_len(p + nl + 1, e - p - nl - 1);
      while (e + 1 < end && (e[1] == ' ' || e[1] == '\t')) {
        const char *n = memchr(e + 1, '\n', end - e - 1);
        if (!n) n = end;
        g_string_append_len(v, e + 1, n - e - 1);
        e = n;
      }
      for (gsize i = 0; i < v->len; i++) if (v->str[i] == '\r' || v->str[i] == '\t') v->str[i] = ' ';
      return g_strstrip(g_string_free(v, FALSE));
    }
    p = e + 1;
  }
  return NULL;
}

static char *param(const char *h, const char *name) {
  char *re = g_strdup_printf("[;\\s]%s\\*?\\d?\\*?\\s*=\\s*(?:\"([^\"]*)\"|([^;\\s]+))", name), *r = NULL;
  GRegex *x = g_regex_new(re, G_REGEX_CASELESS, 0, NULL);
  GMatchInfo *m = NULL;
  if (h && g_utf8_validate(h, -1, NULL) && g_regex_match(x, h, 0, &m)) {
    r = g_match_info_fetch(m, 1);
    if (!r || !*r) { g_free(r); r = g_match_info_fetch(m, 2); }
    if (r && !g_ascii_strncasecmp(r, "utf-8''", 7)) { char *u = g_uri_unescape_string(r + 7, NULL); if (u) { g_free(r); r = u; } }
  }
  if (m) g_match_info_free(m);
  g_regex_unref(x);
  g_free(re);
  return r;
}

static void html_walk(xmlNodePtr n, GString *o, int depth) {
  static const char *const skip[] = {"script", "style", "head", "title", "meta", NULL}, *const block[] = {"p", "div", "br", "tr", "li", "h1", "h2", "h3", "h4", "table", "ul", "ol", "blockquote", "hr", NULL};
  for (; n && depth < 200; n = n->next) {
    if (n->type == XML_TEXT_NODE && n->content) {
      for (const char *p = (char *)n->content; *p; p++) {
        gboolean sp = g_ascii_isspace(*p);
        if (sp && (!o->len || o->str[o->len - 1] == ' ' || o->str[o->len - 1] == '\n')) continue;
        if (sp) { g_string_append_c(o, ' '); continue; }
        if (strchr("\\`*_[]<>#|~", *p)) g_string_append_c(o, '\\');
        g_string_append_c(o, *p);
      }
      continue;
    }
    if (n->type != XML_ELEMENT_NODE || g_strv_contains(skip, (char *)n->name)) continue;
    gboolean b = g_strv_contains(block, (char *)n->name), li = !strcmp((char *)n->name, "li");
    if (b && o->len && o->str[o->len - 1] != '\n') g_string_append(o, "\n\n");
    if (li) g_string_append(o, "- ");
    if (!strcmp((char *)n->name, "td")) g_string_append(o, " ");
    html_walk(n->children, o, depth + 1);
    if (b && o->len && o->str[o->len - 1] != '\n') g_string_append(o, li ? "\n" : "\n\n");
  }
}

static char *html_text(const char *t) {
  htmlDocPtr d = htmlReadMemory(t, strlen(t), NULL, "UTF-8", HTML_PARSE_RECOVER | HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING | HTML_PARSE_NONET);
  GString *o = g_string_new(NULL);
  if (d) { html_walk(xmlDocGetRootElement(d), o, 0); xmlFreeDoc(d); }
  return g_string_free(o, FALSE);
}

typedef struct { char *plain, *html; GString *files; } Mail;

static void part(Mail *m, Span all, int depth) {
  const char *end = all.s + all.n, *b = NULL;
  for (const char *p = all.s; p < end; p++) {
    if (*p != '\n') continue;
    if (p + 1 < end && p[1] == '\n') { b = p + 2; break; }
    if (p + 2 < end && p[1] == '\r' && p[2] == '\n') { b = p + 3; break; }
  }
  if (!b) b = end;
  Span h = {all.s, b - all.s}, body = {b, end - b};
  char *type = header(h, "Content-Type"), *enc = header(h, "Content-Transfer-Encoding"), *disp = header(h, "Content-Disposition");
  if (type && !g_ascii_strncasecmp(type, "multipart/", 10) && depth < 12) {
    char *bound = param(type, "boundary"), *mark = bound ? g_strconcat("--", bound, NULL) : NULL;
    gsize ml = mark ? strlen(mark) : 0;
    const char *from = NULL;
    for (const char *p = body.s; mark && p < end;) {
      const char *e = memchr(p, '\n', end - p);
      if (!e) e = end;
      if ((gsize)(e - p) >= ml && !memcmp(p, mark, ml)) {
        if (from) part(m, (Span){from, p - from}, depth + 1);
        from = e < end ? e + 1 : end;
        if ((gsize)(e - p) >= ml + 2 && p[ml] == '-' && p[ml + 1] == '-') { from = NULL; break; }
      }
      p = e + 1;
    }
    if (from && from < end) part(m, (Span){from, end - from}, depth + 1);
    g_free(bound); g_free(mark);
  } else {
    char *file = param(disp, "filename");
    if (!file) file = param(type, "name");
    GBytes *x = unquote(body.s, body.n, enc, FALSE);
    gboolean attached = file || (disp && !g_ascii_strncasecmp(disp, "attachment", 10)), text = !type || !g_ascii_strncasecmp(type, "text/", 5);
    if (attached || !text) {
      if (file) {
        char *n = decode_header(file), *s = od_human_size(g_bytes_get_size(x));
        g_string_append(m->files, "- ");
        esc(m->files, n);
        g_string_append_printf(m->files, " (%s)\n", s);
        g_free(n); g_free(s);
      }
    } else {
      char *set = param(type, "charset"), *t = to_utf8(g_bytes_get_data(x, NULL), g_bytes_get_size(x), set);
      gboolean html = type && !g_ascii_strncasecmp(type, "text/html", 9);
      char **to = html ? &m->html : &m->plain;
      if (!*to) *to = g_steal_pointer(&t);
      g_free(t); g_free(set);
    }
    g_bytes_unref(x);
    g_free(file);
  }
  g_free(type); g_free(enc); g_free(disp);
}

static char *mail(const char *data, gsize len) {
  Mail m = {.files = g_string_new(NULL)};
  part(&m, (Span){data, len}, 0);
  Span h = {data, len};
  const char *e = g_strstr_len(data, len, "\n\n"), *f = g_strstr_len(data, len, "\n\r\n");
  if (f && (!e || f < e)) e = f;
  if (e) h.n = e - data + 1;
  GString *o = g_string_new("# ");
  char *s = header(h, "Subject"), *t = s ? decode_header(s) : NULL;
  esc(o, t && *t ? t : _("Без темы"));
  g_string_append(o, "\n\n");
  g_free(s); g_free(t);
  static const struct { const char *name, *label; } rows[] = {{"From", N_("От")}, {"To", N_("Кому")}, {"Cc", N_("Копия")}, {"Date", N_("Дата")}};
  for (int i = 0; i < 4; i++) {
    s = header(h, rows[i].name);
    if (!s) continue;
    t = decode_header(s);
    g_string_append_printf(o, "**%s:** ", _(rows[i].label));
    esc(o, t);
    g_string_append(o, "  \n");
    g_free(s); g_free(t);
  }
  g_string_append(o, "\n---\n\n");
  if (m.plain) {
    char **l = g_strsplit(m.plain, "\n", -1);
    for (char **i = l; *i; i++) {
      g_strchomp(*i);
      const char *p = *i;
      int q = 0;
      while (*p == '>' || (q && *p == ' ')) { q += *p == '>'; p++; }
      if (q) g_string_append(o, "> ");
      while (*p == ' ' || *p == '\t') { g_string_append(o, "\u00a0"); p++; }
      if ((*p == '-' || *p == '+' || *p == '=') && p[1] != ' ') g_string_append_c(o, '\\');
      esc(o, p);
      g_string_append(o, **i ? "  \n" : "\n");
    }
    g_strfreev(l);
  } else if (m.html) { t = html_text(m.html); g_string_append(o, t); g_free(t); }
  if (m.files->len) g_string_append_printf(o, "\n---\n\n## %s\n\n%s", _("Вложения"), m.files->str);
  g_free(m.plain); g_free(m.html);
  g_string_free(m.files, TRUE);
  return g_string_free(o, FALSE);
}

static char *joined(JsonObject *o, const char *name) {
  JsonArray *a = od_js_arr(o, name);
  if (!a) return g_strdup(od_js_str(o, name, ""));
  GString *s = g_string_new(NULL);
  for (guint i = 0; i < json_array_get_length(a); i++) {
    JsonNode *n = json_array_get_element(a, i);
    if (JSON_NODE_HOLDS_VALUE(n) && json_node_get_value_type(n) == G_TYPE_STRING) g_string_append(s, json_node_get_string(n));
  }
  return g_string_free(s, FALSE);
}

static void fenced(GString *o, const char *lang, const char *t) {
  int n = 3;
  while (TRUE) { char *f = g_strnfill(n, '`'); gboolean in = strstr(t, f) != NULL; g_free(f); if (!in) break; n++; }
  char *f = g_strnfill(n, '`');
  g_string_append_printf(o, "%s%s\n%s%s%s\n\n", f, lang, t, *t && t[strlen(t) - 1] == '\n' ? "" : "\n", f);
  g_free(f);
}

static char *notebook(const char *data, gsize len, GError **error) {
  JsonParser *p = json_parser_new();
  if (!json_parser_load_from_data(p, data, len, error)) { g_object_unref(p); return NULL; }
  JsonNode *root = json_parser_get_root(p);
  JsonObject *o = root && JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : NULL;
  JsonArray *cells = od_js_arr(o, "cells");
  if (!cells) cells = od_js_arr(od_js_at(od_js_arr(o, "worksheets"), 0), "cells");
  if (!cells) { g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Это не блокнот Jupyter")); g_object_unref(p); return NULL; }
  const char *lang = od_js_str(od_js_obj(od_js_obj(o, "metadata"), "language_info"), "name", "python");
  GRegex *ansi = g_regex_new("\\x1b\\[[0-9;]*[A-Za-z]", 0, 0, NULL);
  GString *s = g_string_new(NULL);
  for (guint i = 0; i < json_array_get_length(cells); i++) {
    JsonObject *c = od_js_at(cells, i);
    const char *type = od_js_str(c, "cell_type", "code");
    char *src = joined(c, c && json_object_has_member(c, "source") ? "source" : "input");
    if (!strcmp(type, "markdown")) g_string_append_printf(s, "%s\n\n", src);
    else if (*src) fenced(s, !strcmp(type, "code") ? lang : "", src);
    g_free(src);
    JsonArray *out = od_js_arr(c, "outputs");
    for (guint k = 0; out && k < json_array_get_length(out); k++) {
      JsonObject *x = od_js_at(out, k), *d = od_js_obj(x, "data");
      char *t = joined(x, "text"), *clean;
      if (!*t && d) { g_free(t); t = joined(d, "text/plain"); }
      if (!*t && od_js_arr(x, "traceback")) { g_free(t); t = g_strdup_printf("%s: %s", od_js_str(x, "ename", "Error"), od_js_str(x, "evalue", "")); }
      if (d && (json_object_has_member(d, "image/png") || json_object_has_member(d, "image/jpeg"))) g_string_append_printf(s, "*%s*\n\n", _("[рисунок]"));
      clean = g_utf8_validate(t, -1, NULL) ? g_regex_replace_literal(ansi, t, -1, 0, "", 0, NULL) : g_strdup("");
      if (clean && *clean) fenced(s, "", clean);
      g_free(clean); g_free(t);
    }
  }
  g_regex_unref(ansi);
  g_object_unref(p);
  return g_string_free(s, FALSE);
}

char *od_text_import(const char *ext, const char *data, gsize len, GError **error) {
  if (!strcmp(ext, "eml")) return mail(data, len);
  if (!strcmp(ext, "ipynb")) return notebook(data, len, error);
  return NULL;
}

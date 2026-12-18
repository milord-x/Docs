#include "theme.h"
#include "ai/net.h"
#include "ui.h"
#include <glib/gstdio.h>
#include <librsvg/rsvg.h>
#include <math.h>
#include <string.h>

#define KEEP (30 * 86400)
#define PX 96

static GHashTable *cache;

static char *logo_dir(void) { return g_build_filename(g_get_user_cache_dir(), "docs", "logos", NULL); }
static char *logo_file(const char *id) {
  char *d = logo_dir(), *n = g_strconcat(id, ".png", NULL), *f = g_build_filename(d, n, NULL);
  g_free(d); g_free(n);
  return f;
}

static cairo_surface_t *decode(const char *data, gsize n, gboolean white) {
  if (n < 16) return NULL;
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, PX, PX);
  cairo_t *cr = cairo_create(s);
  gboolean ok = FALSE;
  if (g_strstr_len(data, MIN(n, 1024), "<svg")) {
    RsvgHandle *h = rsvg_handle_new_from_data((const guint8 *)data, n, NULL);
    if (h) {
      if (white) rsvg_handle_set_stylesheet(h, (const guint8 *)"svg{color:#fff}", 15, NULL);
      RsvgRectangle vp = {0, 0, PX, PX};
      ok = rsvg_handle_render_document(h, cr, &vp, NULL);
      g_object_unref(h);
    }
  } else {
    GdkPixbufLoader *l = gdk_pixbuf_loader_new();
    ok = gdk_pixbuf_loader_write(l, (const guchar *)data, n, NULL);
    ok = gdk_pixbuf_loader_close(l, NULL) && ok;
    GdkPixbuf *p = ok ? gdk_pixbuf_loader_get_pixbuf(l) : NULL;
    ok = FALSE;
    if (p && gdk_pixbuf_get_width(p) >= 16 && gdk_pixbuf_get_height(p) >= 16 && gdk_pixbuf_get_width(p) <= 4096 && gdk_pixbuf_get_height(p) <= 4096) {
      double w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p), k = PX / MAX(w, h);
      cairo_translate(cr, (PX - w * k) / 2, (PX - h * k) / 2);
      cairo_scale(cr, k, k);
      gdk_cairo_set_source_pixbuf(cr, p, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
      cairo_paint(cr);
      ok = TRUE;
    }
    g_object_unref(l);
  }
  cairo_destroy(cr);
  if (!ok) { cairo_surface_destroy(s); return NULL; }
  return s;
}

static void surface_free(gpointer p) { if (p) cairo_surface_destroy(p); }
static GHashTable *table(void) {
  if (!cache) cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, surface_free);
  return cache;
}

static cairo_surface_t *builtin(const char *name) {
  gpointer v;
  if (!name) return NULL;
  if (g_hash_table_lookup_extended(table(), name, NULL, &v)) return v;
  cairo_surface_t *s = NULL;
  static const char *const ext[] = {"svg", "png"};
  for (int i = 0; i < 2 && !s; i++) {
    char *r = g_strdup_printf("/docs/logos/%s.%s", name, ext[i]);
    GBytes *b = g_resources_lookup_data(r, 0, NULL);
    if (b) { s = decode(g_bytes_get_data(b, NULL), g_bytes_get_size(b), TRUE); g_bytes_unref(b); }
    g_free(r);
  }
  g_hash_table_insert(table(), g_strdup(name), s);
  return s;
}

static cairo_surface_t *fetched(const char *id) {
  gpointer v;
  char *key = g_strconcat("@", id, NULL);
  if (g_hash_table_lookup_extended(table(), key, NULL, &v)) { g_free(key); return v; }
  char *f = logo_file(id);
  cairo_surface_t *s = g_file_test(f, G_FILE_TEST_EXISTS) ? cairo_image_surface_create_from_png(f) : NULL;
  if (s && cairo_surface_status(s)) { cairo_surface_destroy(s); s = NULL; }
  g_free(f);
  g_hash_table_insert(table(), key, s);
  return s;
}

const char *od_model_logo(const char *model) {
  static const struct { const char *word, *logo; } map[] = {
    {"qwen", "qwen"}, {"qwq", "qwen"}, {"gemma", "gemma"}, {"gemini", "gemini"}, {"llama", "meta"}, {"mistral", "mistral"}, {"mixtral", "mistral"},
    {"ministral", "mistral"}, {"magistral", "mistral"}, {"devstral", "mistral"}, {"codestral", "mistral"}, {"deepseek", "deepseek"}, {"gpt", "openai"}, {"claude", "claude"},
    {"grok", "grok"}, {"kimi", "kimi"}, {"moonshot", "kimi"}, {"glm", "zai"}, {"phi", "microsoft"}, {"granite", "ibm"}, {"command", "cohere"}, {"aya", "cohere"}, {"nemotron", "nvidia"},
    {"minimax", "minimax"}, {"hunyuan", "hunyuan"}, {"hermes", "nousresearch"}, {"internlm", "internlm"}, {"internvl", "internlm"}, {"yi-", "yi"}, {"step-", "stepfun"}, {"doubao", "doubao"},
    {"seed", "doubao"}, {"sonar", "perplexity"}, {"smollm", "huggingface"}, {"o3", "openai"}, {"o4", "openai"}};
  if (!model) return NULL;
  const char *base = strrchr(model, '/');
  char *m = g_ascii_strdown(base ? base + 1 : model, -1);
  const char *r = NULL;
  for (guint i = 0; i < G_N_ELEMENTS(map) && !r; i++) {
    const char *at = strstr(m, map[i].word);
    if (at && (at == m || strlen(map[i].word) > 3)) r = map[i].logo;
  }
  g_free(m);
  return r;
}

typedef struct { char *service, *logo; int size; } Logo;
static void logo_free(gpointer p) { Logo *l = p; g_free(l->service); g_free(l->logo); g_free(l); }

static cairo_surface_t *for_theme(cairo_surface_t *s) {
  static const cairo_user_data_key_t twin;
  if (!s || !od_theme_light() || cairo_surface_get_type(s) != CAIRO_SURFACE_TYPE_IMAGE || cairo_image_surface_get_format(s) != CAIRO_FORMAT_ARGB32) return s;
  cairo_surface_t *t = cairo_surface_get_user_data(s, &twin);
  if (t) return t;
  cairo_surface_flush(s);
  int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), st = cairo_image_surface_get_stride(s);
  const guint8 *d = cairo_image_surface_get_data(s);
  double ink = 0, light = 0, hue = 0;
  for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
    guint32 c = ((const guint32 *)(d + y * st))[x];
    int a = c >> 24, r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
    ink += a; light += (r + g + b) / 3.; hue += MAX(r, MAX(g, b)) - MIN(r, MIN(g, b));
  }
  if (ink < 1 || hue / ink > .05 || light / ink < .6 || ink / 255 > .97 * w * h) t = cairo_surface_reference(s);
  else {
    t = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    guint8 *o = cairo_image_surface_get_data(t);
    int ot = cairo_image_surface_get_stride(t);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
      guint32 c = ((const guint32 *)(d + y * st))[x], a = c >> 24;
      ((guint32 *)(o + y * ot))[x] = a << 24 | (a - MIN(a, c >> 16 & 255)) << 16 | (a - MIN(a, c >> 8 & 255)) << 8 | (a - MIN(a, c & 255));
    }
    cairo_surface_mark_dirty(t);
  }
  if (t == s) { cairo_surface_destroy(t); return s; }
  cairo_surface_set_user_data(s, &twin, t, (cairo_destroy_func_t)cairo_surface_destroy);
  return t;
}

static gboolean logo_draw(GtkWidget *w, cairo_t *cr, Logo *l) {
  double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), s = l->size;
  cairo_surface_t *img = builtin(l->logo);
  if (!img && l->service) {
    OdService *v = od_service_by_id(l->service);
    const OdPreset *p = v ? od_preset(v->preset) : NULL;
    img = p && p->logo ? builtin(p->logo) : NULL;
    if (!img) img = fetched(l->service);
    if (!img && v) img = builtin(od_model_logo(v->model));
  }
  cairo_translate(cr, floor((W - s) / 2), floor((H - s) / 2));
  img = for_theme(img);
  if (img) {
    cairo_scale(cr, s / PX, s / PX);
    cairo_set_source_surface(cr, img, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
    cairo_paint(cr);
    return FALSE;
  }
  GBytes *b = g_resources_lookup_data("/docs/icons/server.svg", 0, NULL);
  RsvgHandle *h = b ? rsvg_handle_new_from_data(g_bytes_get_data(b, NULL), g_bytes_get_size(b), NULL) : NULL;
  if (h) {
    char css[32];
    g_snprintf(css, sizeof css, "svg{color:%s}", od_theme_str(0xe6e6e6));
    rsvg_handle_set_stylesheet(h, (const guint8 *)css, strlen(css), NULL);
    RsvgRectangle vp = {0, 0, s, s};
    rsvg_handle_render_document(h, cr, &vp, NULL);
    g_object_unref(h);
  }
  if (b) g_bytes_unref(b);
  return FALSE;
}

static GtkWidget *logo_widget(const char *service, const char *logo, int size) {
  GtkWidget *w = gtk_drawing_area_new();
  Logo *l = g_new0(Logo, 1);
  l->service = g_strdup(service);
  l->logo = g_strdup(logo);
  l->size = size = od_ui(size);
  gtk_widget_set_size_request(w, size, size);
  gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
  g_object_set_data_full(G_OBJECT(w), "od-logo", l, logo_free);
  g_signal_connect(w, "draw", G_CALLBACK(logo_draw), l);
  return w;
}

static void redraw(gpointer w) { gtk_widget_queue_draw(w); }

GtkWidget *od_logo_image_new(const char *logo, int size) { return logo_widget(NULL, logo, size); }
GtkWidget *od_service_logo_new(OdService *s, int size) {
  GtkWidget *w = logo_widget(s->id, NULL, size);
  od_services_watch(w, redraw, w);
  return w;
}
GtkWidget *od_model_logo_new(OdService *s, const char *model, int size) {
  GtkWidget *w = logo_widget(s->id, od_model_logo(model), size);
  od_services_watch(w, redraw, w);
  return w;
}

typedef struct { char *id, *site; GPtrArray *tries; guint i; } Want;
static void want_free(Want *w) { g_free(w->id); g_free(w->site); g_ptr_array_unref(w->tries); g_free(w); }
static void next_try(Want *w);

static void icon_got(GBytes *b, const char *type, int status, gpointer data) {
  Want *w = data;
  cairo_surface_t *s = b && status == 200 ? decode(g_bytes_get_data(b, NULL), g_bytes_get_size(b), TRUE) : NULL;
  if (!s) { next_try(w); return; }
  if (od_service_by_id(w->id)) {
    char *f = logo_file(w->id), *d = logo_dir();
    g_mkdir_with_parents(d, 0700);
    cairo_surface_write_to_png(s, f);
    g_free(f); g_free(d);
    g_hash_table_insert(table(), g_strconcat("@", w->id, NULL), s);
    od_services_changed();
  } else cairo_surface_destroy(s);
  want_free(w);
}

static void next_try(Want *w) {
  if (w->i < w->tries->len && w->i < 5) od_http_get(w->tries->pdata[w->i++], 1 << 20, NULL, icon_got, w);
  else want_free(w);
}

static char *same_site(const char *base, const char *ref) {
  char *u = g_uri_resolve_relative(base, ref, G_URI_FLAGS_NONE, NULL);
  if (!u) return NULL;
  GUri *a = g_uri_parse(base, G_URI_FLAGS_NONE, NULL), *b = g_uri_parse(u, G_URI_FLAGS_NONE, NULL);
  gboolean ok = FALSE;
  if (a && b && g_uri_get_host(a) && g_uri_get_host(b)) {
    const char *x = g_uri_get_host(a), *y = g_uri_get_host(b), *bx = soup_tld_get_base_domain(x, NULL), *by = soup_tld_get_base_domain(y, NULL);
    ok = !strcmp(x, y) ? g_uri_get_port(a) == g_uri_get_port(b) : bx && by && !strcmp(bx, by) && od_place(u) == od_place(base);
  }
  if (a) g_uri_unref(a);
  if (b) g_uri_unref(b);
  if (!ok) g_clear_pointer(&u, g_free);
  return u;
}

static void page_got(GBytes *b, const char *type, int status, gpointer data) {
  Want *w = data;
  if (b && status == 200 && type && strstr(type, "html")) {
    char *t = g_utf8_make_valid(g_bytes_get_data(b, NULL), g_bytes_get_size(b));
    GRegex *link = g_regex_new("<link\\b[^>]*>", G_REGEX_CASELESS, 0, NULL), *rel = g_regex_new("rel\\s*=\\s*[\"']?[^\"'>]*icon", G_REGEX_CASELESS, 0, NULL),
           *href = g_regex_new("href\\s*=\\s*[\"']?([^\"'\\s>]+)", G_REGEX_CASELESS, 0, NULL);
    GMatchInfo *m;
    guint at = 0;
    g_regex_match(link, t, 0, &m);
    for (int n = 0; g_match_info_matches(m) && n < 200; n++, g_match_info_next(m, NULL)) {
      char *l = g_match_info_fetch(m, 0);
      GMatchInfo *h = NULL;
      if (g_regex_match(rel, l, 0, NULL) && !strstr(l, "mask-icon") && g_regex_match(href, l, 0, &h)) {
        char *r = g_match_info_fetch(h, 1), *u = same_site(w->site, r);
        if (u) g_ptr_array_insert(w->tries, strstr(l, "apple-touch") || strstr(u, ".svg") ? 0 : (int)at, u);
        if (u) at++;
        g_free(r);
      }
      if (h) g_match_info_free(h);
      g_free(l);
    }
    g_match_info_free(m);
    g_regex_unref(link); g_regex_unref(rel); g_regex_unref(href);
    g_free(t);
  }
  next_try(w);
}

void od_service_logo_refresh(OdService *s) {
  const OdPreset *p = od_preset(s->preset);
  if ((p && p->logo) || !s->url || g_str_has_prefix(s->url, "unix:")) return;
  char *f = logo_file(s->id);
  GStatBuf st;
  gboolean fresh = g_stat(f, &st) == 0 && time(NULL) - st.st_mtime < KEEP;
  g_free(f);
  if (fresh) return;
  GUri *u = g_uri_parse(s->url, G_URI_FLAGS_NONE, NULL);
  if (!u || !g_uri_get_host(u)) { if (u) g_uri_unref(u); return; }
  Want *w = g_new0(Want, 1);
  w->id = g_strdup(s->id);
  w->tries = g_ptr_array_new_with_free_func(g_free);
  const char *host = g_uri_get_host(u), *base = od_place(s->url) == OD_PLACE_INTERNET ? soup_tld_get_base_domain(host, NULL) : NULL;
  w->site = base ? g_strdup_printf("https://%s/", base) : g_uri_join(G_URI_FLAGS_NONE, g_uri_get_scheme(u), NULL, host, g_uri_get_port(u), "/", NULL, NULL);
  g_ptr_array_add(w->tries, g_strconcat(w->site, "favicon.ico", NULL));
  g_uri_unref(u);
  od_http_get(w->site, 2 << 20, NULL, page_got, w);
}

void od_service_logo_forget(OdService *s) {
  char *f = logo_file(s->id), *k = g_strconcat("@", s->id, NULL);
  g_unlink(f);
  g_hash_table_remove(table(), k);
  g_free(f); g_free(k);
}

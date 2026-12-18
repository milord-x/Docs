#include "slides.h"
#include "timing.h"
#include "ai/aidoc.h"
#include "chart/chart-priv.h"
#include "pptx.h"
#include "ui.h"
#include "i18n.h"
#include <glib/gstdio.h>
#include <math.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <string.h>

#define BREAK "\342\200\250"
#define MAX_DEPTH 6

struct SlAi {
  OdAiMark *mark, *notes_mark;
  int slide;
  GArray *rects;
  gpointer undo_top;
  gboolean was_modified;
};

G_GNUC_PRINTF(2, 3) static gboolean fail_(GError **error, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  if (error && !*error) *error = g_error_new_valist(OD_AI_ERROR, 0, fmt, ap);
  va_end(ap);
  return FALSE;
}
#define fail(...) fail_(error, __VA_ARGS__)

static char *para_text(const SlPara *p) {
  GString *s = g_string_new(NULL);
  for (int i = 0; i < p->n_runs; i++)
    if (p->runs[i].kind == SL_RUN_BREAK) g_string_append(s, BREAK);
    else if (p->runs[i].text) g_string_append(s, p->runs[i].text);
  return g_string_free(s, FALSE);
}

static gboolean has_text(const SlText *t) {
  for (int i = 0; t && i < t->n_paras; i++)
    for (int k = 0; k < t->paras[i].n_runs; k++)
      if (t->paras[i].runs[k].kind != SL_RUN_BREAK && t->paras[i].runs[k].text && *t->paras[i].runs[k].text) return TRUE;
  return FALSE;
}

static char *shorten(const char *s, int n) {
  GString *o = g_string_new(NULL);
  gboolean sp = FALSE;
  int k = 0;
  for (const char *p = s ? s : ""; *p; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    if (g_unichar_isspace(c)) { sp = o->len > 0; continue; }
    if (k >= n) { g_string_append(o, "…"); break; }
    if (sp) { g_string_append_c(o, ' '); k++; sp = FALSE; }
    g_string_append_unichar(o, c);
    k++;
  }
  return g_string_free(o, FALSE);
}

typedef struct { gunichar c; int at, end; } Fold;

static GArray *fold(const char *s) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(Fold));
  for (const char *p = s; *p;) {
    const char *n = g_utf8_next_char(p);
    gunichar c = g_unichar_tolower(g_utf8_get_char(p)), d[8];
    if (g_unichar_isspace(c) || c == 0xA0) {
      if (a->len && g_array_index(a, Fold, a->len - 1).c == ' ') { g_array_index(a, Fold, a->len - 1).end = n - s; p = n; continue; }
      c = ' ';
    } else if (c == 0x2013 || c == 0x2014 || c == 0x2212 || c == 0x2011) c = '-';
    else if (c == 0x201C || c == 0x201D || c == 0x201E || c == 0xAB || c == 0xBB) c = '"';
    else if (c == 0x2018 || c == 0x2019) c = '\'';
    else if (c == 0x2026) c = '.';
    else if (c != 0x439 && g_unichar_fully_decompose(c, FALSE, d, G_N_ELEMENTS(d)) > 1) c = d[0];
    Fold f = {c, (int)(p - s), (int)(n - s)};
    if (!g_unichar_ismark(c)) g_array_append_val(a, f);
    p = n;
  }
  return a;
}

static gboolean find_text(const char *hay, const char *needle, int from, int *start, int *end) {
  if (from > (int)strlen(hay)) return FALSE;
  const char *e = strstr(hay + from, needle);
  if (e) { *start = e - hay; *end = *start + strlen(needle); return *end > *start; }
  GArray *h = fold(hay), *n = fold(needle);
  Fold *hd = (Fold *)h->data, *nd = (Fold *)n->data;
  guint nl = n->len, off = 0;
  while (nl && nd[nl - 1].c == ' ') nl--;
  while (off < nl && nd[off].c == ' ') off++;
  nl -= off;
  gboolean ok = FALSE;
  for (guint i = 0; nl && !ok && i + nl <= h->len; i++) {
    if (hd[i].at < from) continue;
    guint k = 0;
    while (k < nl && hd[i + k].c == nd[off + k].c) k++;
    if (k < nl) continue;
    *start = hd[i].at;
    *end = hd[i + nl - 1].end;
    ok = TRUE;
  }
  g_array_free(h, TRUE);
  g_array_free(n, TRUE);
  return ok;
}

typedef struct {
  int slide, last;
  gboolean notes;
  int path[MAX_DEPTH], n;
  int r, c;
} Ref;

static gboolean num(const char **p, int *v) {
  if (!g_ascii_isdigit(**p)) return FALSE;
  gint64 n = 0;
  while (g_ascii_isdigit(**p)) { n = MIN(n * 10 + (**p - '0'), 1000000); (*p)++; }
  *v = (int)n;
  return TRUE;
}

static gboolean parse_ref(const char *at, int n_slides, Ref *ref, GError **error) {
  *ref = (Ref){.slide = -1, .last = -1, .r = -1, .c = -1};
  const char *p = at ? at : "";
  while (*p && strchr(" [(\"'", *p)) p++;
  if (!g_ascii_strncasecmp(p, "slide", 5)) { p += 5; while (*p == ' ') p++; }
  else if (*p == 's' || *p == 'S') p++;
  int v;
  if (!num(&p, &v))
    return fail("bad anchor \"%.40s\": use \"S3\" (slide), \"S3.2\" (shape), \"S3.2.R1C2\" (table cell) or \"S3.notes\"", at ? at : "");
  if (v < 1 || v > n_slides) return fail("no slide S%d: the presentation has %d slides (S1-S%d)", v, n_slides, n_slides);
  ref->slide = ref->last = v - 1;
  while (*p == ' ') p++;
  if (*p == '-' || g_str_has_prefix(p, "–") || *p == ':') {
    p += *p == '-' || *p == ':' ? 1 : strlen("–");
    while (*p == ' ' || *p == 'S' || *p == 's') p++;
    if (!num(&p, &v) || v < ref->slide + 1) return fail("bad range \"%.40s\": use \"S3-S5\"", at);
    ref->last = MIN(v, n_slides) - 1;
  }
  while (*p == '.' || *p == '/') {
    p++;
    if (!g_ascii_strncasecmp(p, "notes", 5)) { ref->notes = TRUE; p += 5; break; }
    if (*p == 'R' || *p == 'r') {
      p++;
      if (!num(&p, &ref->r) || (*p != 'C' && *p != 'c') || (p++, !num(&p, &ref->c)) || ref->r < 1 || ref->c < 1)
        return fail("bad table cell in \"%.40s\": use \"S3.2.R1C2\" (row 1, column 2)", at);
      ref->r--;
      ref->c--;
      break;
    }
    if (!num(&p, &v) || ref->n >= MAX_DEPTH) return fail("bad anchor \"%.40s\": use \"S3.2\" for the second shape of slide 3", at);
    ref->path[ref->n++] = v;
  }
  while (*p && strchr(" ])\"'", *p)) p++;
  if (*p) return fail("bad anchor \"%.40s\": only one anchor like \"S3\", \"S3.2\" or \"S3.notes\" is allowed", at);
  if (ref->r >= 0 && !ref->n) return fail("\"%.40s\" names no table: use \"S%d.2.R1C1\"", at, ref->slide + 1);
  if (ref->last > ref->slide && (ref->n || ref->notes)) return fail("bad range \"%.40s\": use \"S3-S5\"", at);
  return TRUE;
}

static const char *shape_word(const SlShape *sh);

static SmModel *dia(SlPres *p, const SlSlide *s, const SlShape *sh) { return sh && sh->smart ? sl_smart_model(p, s, sh) : NULL; }

static int dia_node(SlPres *p, const SlSlide *s, const Ref *ref, GError **error) {
  const SlShape *sh = ref->path[0] <= s->n_shapes ? s->shapes[ref->path[0] - 1] : NULL;
  SmModel *m = dia(p, s, sh);
  if (!m) { fail("no diagram S%d.%d", ref->slide + 1, ref->path[0]); return -1; }
  GArray *l = sm_outline(m);
  int k = ref->path[1], r = k >= 1 && k <= (int)l->len ? g_array_index(l, SmLine, k - 1).node : -1;
  if (r < 0) fail("no node S%d.%d.%d: the diagram has %u nodes", ref->slide + 1, ref->path[0], k, l->len);
  g_array_unref(l);
  return r;
}

static char *swap(const char *s, const char *from, const char *to) {
  char **p = g_strsplit(s ? s : "", from, -1), *r = g_strjoinv(to, p);
  g_strfreev(p);
  return r;
}

static gboolean ref_shape(SlPres *p, const SlSlide *s, const Ref *ref, SlShape **top, SlShape **out, GError **error) {
  SlShape **list = s->shapes, *sh = NULL;
  int n = s->n_shapes;
  GString *name = g_string_new(NULL);
  g_string_printf(name, "S%d", ref->slide + 1);
  for (int i = 0; i < ref->n; i++) {
    int k = ref->path[i];
    if (k < 1 || k > n) {
      if (sh && sh->kind != SL_SHAPE_GROUP) fail("%s is a %s, not a group", name->str, shape_word(sh));
      else if (!n) fail("%s has no shapes", name->str);
      else fail("no shape %s.%d: %s has %d (%s.1-%s.%d)", name->str, k, name->str, n, name->str, name->str, n);
      g_string_free(name, TRUE);
      return FALSE;
    }
    sh = list[k - 1];
    if (!i && top) *top = sh;
    if (!i && ref->n > 1 && dia(p, s, sh)) {
      gboolean ok = ref->n == 2 && ref->r < 0;
      if (!ok) fail("%s.%d is a diagram; its nodes are S%d.%d.1, S%d.%d.2 …", name->str, k, ref->slide + 1, k, ref->slide + 1, k);
      g_string_free(name, TRUE);
      *out = sh;
      return ok;
    }
    g_string_append_printf(name, ".%d", k);
    list = sh->children;
    n = sh->n_children;
  }
  if (sh && ref->r >= 0) {
    if (!sh->table) { fail("%s is a %s, not a table", name->str, shape_word(sh)); g_string_free(name, TRUE); return FALSE; }
    if (ref->r >= sh->table->rows || ref->c >= sh->table->cols) {
      fail("no cell R%dC%d: the table %s has %d rows and %d columns", ref->r + 1, ref->c + 1, name->str, sh->table->rows, sh->table->cols);
      g_string_free(name, TRUE);
      return FALSE;
    }
  }
  g_string_free(name, TRUE);
  *out = sh;
  return TRUE;
}

static char *ref_name(const Ref *r) {
  GString *s = g_string_new(NULL);
  g_string_printf(s, "S%d", r->slide + 1);
  for (int i = 0; i < r->n; i++) g_string_append_printf(s, ".%d", r->path[i]);
  if (r->r >= 0) g_string_append_printf(s, ".R%dC%d", r->r + 1, r->c + 1);
  if (r->notes) g_string_append(s, ".notes");
  return g_string_free(s, FALSE);
}

typedef gboolean (*TextCb)(SlPres *p, SlSlide *s, const Ref *ref, SlShape *top, SlShape *owner, SlText **slot, gpointer data);

static gboolean walk_shape(SlPres *p, SlSlide *s, Ref *ref, SlShape *top, SlShape *sh, TextCb cb, gpointer data) {
  if (dia(p, s, sh)) return cb(p, s, ref, top, sh, NULL, data);
  if (sh->text && !cb(p, s, ref, top, sh, &sh->text, data)) return FALSE;
  if (ref->n < MAX_DEPTH)
    for (int i = 0; i < sh->n_children; i++) {
      ref->path[ref->n++] = i + 1;
      gboolean go = walk_shape(p, s, ref, top, sh->children[i], cb, data);
      ref->n--;
      if (!go) return FALSE;
    }
  for (int i = 0; sh->table && i < sh->table->rows * sh->table->cols; i++) {
    if (sh->table->cells[i].merged) continue;
    ref->r = i / sh->table->cols;
    ref->c = i % sh->table->cols;
    gboolean go = cb(p, s, ref, top, sh, &sh->table->cells[i].text, data);
    ref->r = ref->c = -1;
    if (!go) return FALSE;
  }
  return TRUE;
}

static void walk_slide(SlPres *p, SlSlide *s, int idx, TextCb cb, gpointer data) {
  for (int i = 0; i < s->n_shapes; i++) {
    Ref ref = {.slide = idx, .last = idx, .n = 1, .r = -1, .c = -1};
    ref.path[0] = i + 1;
    if (s->shapes[i]->kind != SL_SHAPE_OTHER && !walk_shape(p, s, &ref, s->shapes[i], s->shapes[i], cb, data)) return;
  }
}

static SlSlide *slide_at(Sl *sl, int i) { return sl->pres->slides->pdata[i]; }

static const char *shape_word(const SlShape *sh) {
  switch (sh->ph) {
    case SL_PH_TITLE: case SL_PH_CTR_TITLE: return "title";
    case SL_PH_SUBTITLE: return "subtitle";
    case SL_PH_BODY: if (sh->kind == SL_SHAPE_SP) return "body"; break;
    case SL_PH_OBJ: if (sh->kind == SL_SHAPE_SP) return "body"; break;
    case SL_PH_DATE: return "date";
    case SL_PH_FOOTER: return "footer";
    case SL_PH_SLIDENUM: return "slide number";
    default: break;
  }
  switch (sh->kind) {
    case SL_SHAPE_PIC: return !sh->media ? "picture" : sh->media->video ? "video" : "sound";
    case SL_SHAPE_GROUP: return sh->locked ? "diagram" : "group";
    case SL_SHAPE_TABLE: return "table";
    case SL_SHAPE_CHART: return "chart";
    case SL_SHAPE_OTHER: return "object";
    default: return sh->is_line ? "line" : sh->text && sh->fill.type == SL_FILL_NONE && sh->line.fill.type == SL_FILL_NONE ? "text box" : "shape";
  }
}

static gboolean is_title(const SlShape *sh) { return sh->ph == SL_PH_TITLE || sh->ph == SL_PH_CTR_TITLE; }

static char *slide_title(const SlSlide *s, int n, gboolean *real) {
  if (real) *real = TRUE;
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < s->n_shapes; i++) {
      const SlShape *sh = s->shapes[i];
      if (!has_text(sh->text) || (pass ? sh->ph >= SL_PH_DATE && sh->ph <= SL_PH_SLIDENUM : !is_title(sh))) continue;
      if (real) *real = !pass;
      char *t = sl_text_plain(sh->text), *r = shorten(t, n);
      g_free(t);
      return r;
    }
  if (real) *real = FALSE;
  return g_strdup("");
}

static char *hex_of(SlColor c) {
  return g_strdup_printf("#%02x%02x%02x", (int)lround(CLAMP(c.r, 0, 1) * 255), (int)lround(CLAMP(c.g, 0, 1) * 255), (int)lround(CLAMP(c.b, 0, 1) * 255));
}

static void add_indent(GString *o, int n) { for (int i = 0; i < n; i++) g_string_append(o, "  "); }

static void text_lines(GString *o, const SlText *t, int ind) {
  int no[10] = {0};
  for (int i = 0; i < t->n_paras; i++) {
    const SlPara *p = &t->paras[i];
    int lv = CLAMP(p->level, 0, 8);
    char *s = para_text(p);
    add_indent(o, ind + (p->bullet != SL_BULLET_NONE ? lv : 0));
    if (*s && p->bullet == SL_BULLET_CHAR) g_string_append(o, "- ");
    else if (*s && p->bullet == SL_BULLET_NUM) {
      no[lv] = no[lv] ? no[lv] + 1 : p->bu_start;
      g_string_append_printf(o, "%d. ", no[lv]);
    }
    if (*s) {
      for (int k = lv + 1; k < 10; k++) no[k] = 0;
      if (p->bullet != SL_BULLET_NUM) no[lv] = 0;
    }
    char **parts = g_strsplit(s, BREAK, -1);
    for (int k = 0; parts[k]; k++) {
      if (k) { g_string_append_c(o, '\n'); add_indent(o, ind + lv + 1); }
      g_string_append(o, parts[k]);
    }
    g_strfreev(parts);
    g_string_append_c(o, '\n');
    g_free(s);
  }
}

static void text_style(GString *o, const SlText *t) {
  for (int i = 0; i < t->n_paras; i++)
    for (int k = 0; k < t->paras[i].n_runs; k++) {
      const SlRun *r = &t->paras[i].runs[k];
      if (!r->text || !*r->text) continue;
      char *c = hex_of(r->color);
      g_string_append_printf(o, " %gpt%s%s %s", round(r->size * 10) / 10, r->bold ? " bold" : "", r->italic ? " italic" : "", c);
      g_free(c);
      const SlPara *p = &t->paras[i];
      if (p->line_pts > 0) g_string_append_printf(o, " line spacing %gpt", round(p->line_pts));
      else if (p->line_pct > 0 && fabs(p->line_pct - 1) > 0.01) g_string_append_printf(o, " line spacing %g", round(p->line_pct * 100) / 100);
      return;
    }
}

static const char *data_point(const ChData *d, int i, char buf[32]) {
  if (!d || i >= d->n) return "";
  if (d->v && !isnan(d->v[i]) && (d->num || !d->s || !d->s[i])) return g_ascii_formatd(buf, 32, "%.6g", d->v[i]);
  return d->s && d->s[i] ? d->s[i] : "";
}

static void chart_lines(GString *o, const OdChart *c, int ind, int max_points) {
  static const char *const kind[] = {"column", "line", "area", "pie", "doughnut", "scatter", "bubble", "radar"};
  char buf[32];
  for (int g = 0; g < c->n_groups; g++) {
    const ChGroup *gr = c->groups[g];
    const ChData *cat = NULL;
    for (int i = 0; i < gr->n_ser && !cat; i++) cat = gr->ser[i]->cat;
    add_indent(o, ind);
    g_string_append_printf(o, "%s chart", gr->type == CH_BAR && gr->horizontal ? "bar" : (guint)gr->type < G_N_ELEMENTS(kind) ? kind[gr->type] : "other");
    if (cat) {
      g_string_append(o, "; categories: ");
      for (int i = 0; i < MIN(cat->n, max_points); i++) g_string_append_printf(o, "%s%s", i ? " | " : "", data_point(cat, i, buf));
      if (cat->n > max_points) g_string_append_printf(o, " | … %d more", cat->n - max_points);
    }
    g_string_append_c(o, '\n');
    for (int i = 0; i < gr->n_ser; i++) {
      const ChSer *s = gr->ser[i];
      add_indent(o, ind);
      g_string_append_printf(o, "series \"%s\": ", s->name && s->name->n ? data_point(s->name, 0, buf) : "");
      const ChData *v = s->val;
      for (int k = 0; v && k < MIN(v->n, max_points); k++) g_string_append_printf(o, "%s%s", k ? " | " : "", data_point(v, k, buf));
      if (v && v->n > max_points) g_string_append_printf(o, " | … %d more", v->n - max_points);
      g_string_append_c(o, '\n');
    }
  }
}

static char *chart_title(const OdChart *c) {
  GString *s = g_string_new(NULL);
  for (int i = 0; i < c->title.rich.n; i++) g_string_append(s, c->title.rich.runs[i].text ? c->title.rich.runs[i].text : "");
  if (!s->len && c->title.data && c->title.data->n && c->title.data->s && c->title.data->s[0]) g_string_append(s, c->title.data->s[0]);
  char *r = shorten(s->str, 80);
  g_string_free(s, TRUE);
  return r;
}

static const char *layout_key(SlPres *p, const SlSlide *s, const SlShape *sh) {
  const char *id = sm_def_id(sl_smart_def(p, s, sh)), *cut = id ? strrchr(id, '/') : NULL;
  const SmBuiltin *b = sm_builtin(id);
  return b ? b->key : cut ? cut + 1 : "custom";
}

static void node_lines(GString *o, const SmModel *m, const Ref *ref, int ind, int only) {
  GArray *l = sm_outline(m);
  for (guint i = only > 0 ? only - 1 : 0; i < l->len; i++) {
    SmLine *q = &g_array_index(l, SmLine, i);
    int base = only > 0 && only <= (int)l->len ? g_array_index(l, SmLine, only - 1).level : 0;
    if (only > 0 && (int)i >= only && q->level <= base) break;
    char *t = swap(q->text, "\v", BREAK);
    add_indent(o, ind + q->level - base);
    g_string_append_printf(o, "S%d.%d.%u: %s%s\n", ref->slide + 1, ref->path[0], i + 1, q->asst ? "(assistant) " : "", *t ? t : "(empty)");
    g_free(t);
  }
  g_array_unref(l);
}

static void describe(SlPres *p, const SlSlide *s, GString *o, Ref *ref, const SlShape *sh, int ind, gboolean full) {
  if (sh->kind == SL_SHAPE_OTHER && sh->hidden) return;
  SmModel *m = dia(p, s, sh);
  if (m && ref->n == 2) { node_lines(o, m, ref, ind, ref->path[1]); return; }
  char *at = ref_name(ref);
  add_indent(o, ind);
  g_string_append_printf(o, "%s %s", at, shape_word(sh));
  g_free(at);
  if (sh->kind == SL_SHAPE_PIC || (sh->kind == SL_SHAPE_SP && sh->ph == SL_PH_NONE && !sh->text) || sh->kind == SL_SHAPE_GROUP) {
    char *n = shorten(sh->name, 40);
    if (*n) g_string_append_printf(o, " \"%s\"", n);
    g_free(n);
  }
  if (sh->kind == SL_SHAPE_SP && sh->prst && strcmp(sh->prst, "rect") && sh->ph == SL_PH_NONE) g_string_append_printf(o, " (%s)", sh->prst);
  if (sh->table) g_string_append_printf(o, " %d rows x %d columns", sh->table->rows, sh->table->cols);
  g_string_append_printf(o, " [x %.0f y %.0f w %.0f h %.0f]", sh->x, sh->y, sh->w, sh->h);
  if (fabs(sh->rot) > 0.5) g_string_append_printf(o, " rotated %.0f", sh->rot);
  if (sh->hidden) g_string_append(o, " hidden");
  if (sh->flip_h || sh->flip_v) g_string_append_printf(o, " flipped%s%s", sh->flip_h ? " horizontally" : "", sh->flip_v ? " vertically" : "");
  if (sh->kind == SL_SHAPE_SP && sh->fill.type == SL_FILL_SOLID) {
    char *c = hex_of(sh->fill.color);
    g_string_append_printf(o, " fill %s", c);
    g_free(c);
  }
  if ((sh->kind == SL_SHAPE_SP || sh->kind == SL_SHAPE_PIC) && !sh->is_line && sh->line.fill.type == SL_FILL_SOLID && sh->line.width > 0) {
    static const char *const dash[] = {"", " dash", " dot", " dash_dot", " long_dash"};
    char *c = hex_of(sh->line.fill.color);
    g_string_append_printf(o, " outline %s %gpt%s", c, round(sh->line.width * 10) / 10, dash[CLAMP(sh->line.dash, 0, 4)]);
    g_free(c);
  }
  if (sh->text && has_text(sh->text)) {
    text_style(o, sh->text);
    char *s = sh->text->n_paras == 1 && sh->text->paras[0].bullet == SL_BULLET_NONE ? para_text(&sh->text->paras[0]) : NULL;
    if (s && !strstr(s, BREAK)) g_string_append_printf(o, ": %s\n", s);
    else { g_string_append(o, ":\n"); text_lines(o, sh->text, ind + 1); }
    g_free(s);
  } else if (sh->text && sh->ph != SL_PH_NONE && sh->kind == SL_SHAPE_SP) g_string_append(o, ": (empty)\n");
  else if (sh->table) {
    g_string_append(o, ":\n");
    const SlTable *t = sh->table;
    for (int r = 0; r < t->rows; r++) {
      add_indent(o, ind + 1);
      g_string_append_printf(o, "R%d: ", r + 1);
      for (int c = 0; c < t->cols; c++) {
        const SlCell *cell = &t->cells[r * t->cols + c];
        char *s = cell->merged || !cell->text ? g_strdup("") : sl_text_plain(cell->text), *one = full ? g_strdelimit(g_strdup(s), "\n", '/') : shorten(s, 200);
        g_string_append_printf(o, "%s%s", c ? " | " : "", one);
        g_free(s);
        g_free(one);
      }
      g_string_append_c(o, '\n');
    }
  } else if (sh->chart) {
    char *t = chart_title(sh->chart->chart);
    if (*t) g_string_append_printf(o, " \"%s\"", t);
    g_free(t);
    g_string_append(o, ":\n");
    chart_lines(o, sh->chart->chart, ind + 1, full ? 400 : 40);
  } else if (m) {
    g_string_append_printf(o, " layout %s, nodes:\n", layout_key(p, s, sh));
    node_lines(o, m, ref, ind + 1, 0);
  } else if (sh->kind == SL_SHAPE_GROUP) {
    g_string_append_printf(o, " with %d shapes:\n", sh->n_children);
    if (ref->n < MAX_DEPTH)
      for (int i = 0; i < sh->n_children; i++) {
        ref->path[ref->n++] = i + 1;
        describe(p, s, o, ref, sh->children[i], ind + 1, full);
        ref->n--;
      }
  } else g_string_append_c(o, '\n');
}

static const char *layout_name(Sl *sl, const SlSlide *s) {
  if (sl->pres->format == SL_FORMAT_PPTX && s->layout)
    for (int i = 0; i < sl_pptx_n_layouts(sl->pres); i++) {
      const char *part, *name;
      sl_pptx_layout(sl->pres, i, &part, &name, NULL);
      if (!strcmp(part, s->layout)) return name;
    }
  return s->layer && s->layer->name ? s->layer->name : "";
}

static void notes_lines(GString *o, const SlSlide *s, int idx) {
  if (!s->notes) return;
  g_string_append_printf(o, "  S%d.notes: ", idx + 1);
  for (const char *p = s->notes; *p; p++)
    if (*p == '\n' || *p == '\v') g_string_append(o, "\n    ");
    else g_string_append_c(o, *p);
  g_string_append_c(o, '\n');
}

static int count_effects(Sl *sl, SlSlide *s, GString *o, int idx) {
  if (!s->timing) return 0;
  static const char *const cls[] = {"", "entrance", "emphasis", "exit", "motion path", "media", "verb"}, *const start[] = {"", "on click", "with previous", "after previous"};
  GArray *a = sl_timing_effects(sl_timing_get(sl->pres, s));
  int n = 0;
  for (guint k = 0; k < a->len; k++) {
    const SlEffect *e = &g_array_index(a, SlEffect, k);
    int at = e->tgt.shape > 0 ? -1 : 0;
    for (int q = 0; q < s->n_shapes && at < 0; q++) if (s->shapes[q]->id == e->tgt.shape) at = q + 1;
    if (at < 0 || e->cls < 0 || e->cls > 6 || e->start < 0 || e->start > 3) continue;
    if (o && n < 40) g_string_append(o, n ? "; " : "  animations (read-only): ");
    if (o && n < 40) {
      if (at) g_string_append_printf(o, "S%d.%d ", idx + 1, at);
      g_string_append_printf(o, "%s, %s", cls[e->cls], e->trigger ? "on click of a shape" : start[e->start]);
    }
    n++;
  }
  if (o && n > 40) g_string_append_printf(o, "; … %d more", n - 40);
  if (o && n) g_string_append_c(o, '\n');
  g_array_unref(a);
  return n;
}

static void describe_slide(Sl *sl, GString *o, int i) {
  SlSlide *s = slide_at(sl, i);
  g_string_append_printf(o, "S%d", i + 1);
  const char *ln = layout_name(sl, s);
  if (*ln) g_string_append_printf(o, " layout \"%s\"", ln);
  if (s->bg.type == SL_FILL_SOLID) {
    char *c = hex_of(s->bg.color);
    g_string_append_printf(o, " background %s", c);
    g_free(c);
  } else if (s->bg.type == SL_FILL_IMAGE) g_string_append(o, " background picture");
  else if (s->bg.type == SL_FILL_GRAD) g_string_append(o, " background gradient");
  if (s->trans.type != SL_TR_NONE) g_string_append(o, s->trans.type == SL_TR_MORPH ? " (morph transition)" : " (has a transition)");
  if (s->skip) g_string_append(o, " (hidden in the show)");
  if (!s->n_shapes) g_string_append(o, " (no shapes)");
  g_string_append_c(o, '\n');
  for (int k = 0; k < s->n_shapes; k++) {
    Ref ref = {.slide = i, .last = i, .n = 1, .r = -1, .c = -1};
    ref.path[0] = k + 1;
    describe(sl->pres, s, o, &ref, s->shapes[k], 1, FALSE);
  }
  count_effects(sl, s, o, i);
  notes_lines(o, s, i);
}

static void cut(GString *o, int max, const char *hint) {
  if ((int)o->len <= max) return;
  int end = max;
  while (end > 0 && o->str[end - 1] != '\n') end--;
  if (!end) {
    end = max;
    while (end > 0 && ((guchar)o->str[end] & 0xC0) == 0x80) end--;
  }
  int lines = 0;
  for (gsize i = end; i < o->len; i++) lines += o->str[i] == '\n';
  g_string_truncate(o, end);
  g_string_append_printf(o, "… %d more lines%s", lines, hint);
}

static char *ai_read(OdDoc *doc, const char *at, int max, GError **error) {
  Sl *sl = sl_of(doc);
  int n = sl->pres->slides->len;
  max = CLAMP(max > 0 ? max : OD_AI_READ_MAX, 400, OD_AI_READ_MAX * 2);
  while (at && *at == ' ') at++;
  Ref ref = {.slide = 0, .last = n - 1, .r = -1, .c = -1};
  if (at && *at && !parse_ref(at, n, &ref, error)) return NULL;
  GString *o = g_string_new(NULL);
  if (ref.notes) {
    SlSlide *s = slide_at(sl, ref.slide);
    if (s->notes) notes_lines(o, s, ref.slide);
    else g_string_append_printf(o, "S%d has no speaker notes\n", ref.slide + 1);
    cut(o, max, "");
    return g_string_free(o, FALSE);
  }
  if (ref.n) {
    SlShape *sh = NULL;
    if (!ref_shape(sl->pres, slide_at(sl, ref.slide), &ref, NULL, &sh, error) || (ref.n == 2 && dia(sl->pres, slide_at(sl, ref.slide), sh) && dia_node(sl->pres, slide_at(sl, ref.slide), &ref, error) < 0)) { g_string_free(o, TRUE); return NULL; }
    if (ref.r >= 0) {
      const SlCell *c = &sh->table->cells[ref.r * sh->table->cols + ref.c];
      char *name = ref_name(&ref);
      g_string_append_printf(o, "%s table cell", name);
      g_free(name);
      if (c->merged) g_string_append(o, " (covered by a merged cell)\n");
      else { if (c->text) text_style(o, c->text); g_string_append(o, ":\n"); if (c->text) text_lines(o, c->text, 1); }
    } else describe(sl->pres, slide_at(sl, ref.slide), o, &ref, sh, 0, TRUE);
    cut(o, max, sh->table ? "; read single cells like \"S1.2.R30C1\"" : "");
    return g_string_free(o, FALSE);
  }
  g_string_append_printf(o, "Slide size %.0f x %.0f pt.\n", sl->pres->width, sl->pres->height);
  for (int i = ref.slide; i <= ref.last; i++) {
    gsize before = o->len;
    describe_slide(sl, o, i);
    if ((int)o->len <= max) continue;
    if (i == ref.slide) {
      char *hint = g_strdup_printf("; read one shape, like \"S%d.%d\"%s", i + 1, MAX(1, slide_at(sl, i)->n_shapes), "");
      cut(o, max, hint);
      g_free(hint);
      if (i < ref.last) g_string_append_printf(o, "\n… more slides: read \"S%d-S%d\"", i + 2, ref.last + 1);
    } else {
      g_string_truncate(o, before);
      if (i == ref.last) g_string_append_printf(o, "… 1 more slide: read \"S%d\"", i + 1);
      else g_string_append_printf(o, "… %d more slides: read \"S%d-S%d\"", ref.last - i + 1, i + 1, ref.last + 1);
    }
    break;
  }
  return g_string_free(o, FALSE);
}

static char *ai_overview(OdDoc *doc) {
  Sl *sl = sl_of(doc);
  SlPres *p = sl->pres;
  int n = p->slides->len;
  GString *o = g_string_new(NULL);
  char *base = g_path_get_basename(doc->path ? doc->path : "");
  char *size = sl_size_words(p->width, p->height);
  g_string_append_printf(o, "Presentation \"%s\": %d slides. Slide size: %s. The user is on S%d%s.\n", base, n, size, sl->cur + 1,
                         doc->editing ? " (edit mode)" : "");
  g_free(size);
  g_free(base);
  if (!(doc->caps & OD_CAP_EDIT)) g_string_append(o, "This file is read-only here.\n");
  int nl = p->format == SL_FORMAT_PPTX ? sl_pptx_n_layouts(p) : 0;
  if (nl) {
    g_string_append(o, "Layouts: ");
    for (int i = 0; i < MIN(nl, 24); i++) {
      const char *name;
      sl_pptx_layout(p, i, NULL, &name, NULL);
      char *sn = shorten(name, 40);
      g_string_append_printf(o, "%s\"%s\"", i ? ", " : "", sn);
      g_free(sn);
    }
    g_string_append(o, nl > 24 ? ", …\n" : "\n");
  }
  g_string_append(o, "Slides:\n");
  int width = n > 60 ? 40 : 80;
  for (int i = 0; i < n; i++) {
    SlSlide *s = slide_at(sl, i);
    gboolean real;
    char *t = slide_title(s, width, &real);
    GString *l = g_string_new(NULL);
    g_string_printf(l, "S%d %s%s", i + 1, *t ? t : "(no text)", *t && !real ? " (no title placeholder)" : "");
    int pics = 0, tbl = 0, ch = 0, dg = 0, films = 0, sounds = 0, fx = count_effects(sl, s, NULL, i);
    for (int k = 0; k < s->n_shapes; k++) {
      const SlMedia *md = s->shapes[k]->media;
      films += md && md->video;
      sounds += md && !md->video;
      pics += !md && s->shapes[k]->kind == SL_SHAPE_PIC;
      tbl += s->shapes[k]->kind == SL_SHAPE_TABLE;
      ch += s->shapes[k]->kind == SL_SHAPE_CHART;
      dg += s->shapes[k]->smart != NULL;
    }
    if (s->skip) g_string_append(l, " (hidden in the show)");
    if (pics || tbl || ch || dg || films || sounds || fx || s->notes) {
      g_string_append(l, " [");
      const char *sep = "";
      if (pics) { g_string_append_printf(l, "%d picture%s", pics, pics > 1 ? "s" : ""); sep = ", "; }
      if (tbl) { g_string_append_printf(l, "%s%d table%s", sep, tbl, tbl > 1 ? "s" : ""); sep = ", "; }
      if (ch) { g_string_append_printf(l, "%s%d chart%s", sep, ch, ch > 1 ? "s" : ""); sep = ", "; }
      if (dg) { g_string_append_printf(l, "%s%d diagram%s", sep, dg, dg > 1 ? "s" : ""); sep = ", "; }
      if (films) { g_string_append_printf(l, "%s%d video%s", sep, films, films > 1 ? "s" : ""); sep = ", "; }
      if (sounds) { g_string_append_printf(l, "%s%d sound%s", sep, sounds, sounds > 1 ? "s" : ""); sep = ", "; }
      if (fx) { g_string_append_printf(l, "%s%d animation%s", sep, fx, fx > 1 ? "s" : ""); sep = ", "; }
      if (s->notes) g_string_append_printf(l, "%snotes", sep);
      g_string_append_c(l, ']');
    }
    g_free(t);
    if (o->len + l->len > OD_AI_OVERVIEW_MAX - 80) {
      g_string_append_printf(o, "… %d more slides: read \"S%d-S%d\"\n", n - i, i + 1, n);
      g_string_free(l, TRUE);
      break;
    }
    g_string_append_printf(o, "%s\n", l->str);
    g_string_free(l, TRUE);
  }
  return g_string_free(o, FALSE);
}

typedef struct { GString *o; const char *q; int hits; } Search;

static void add_hits(Search *s, const char *at, const char *text) {
  int a, b, from = 0;
  while (find_text(text, s->q, from, &a, &b)) {
    from = b;
    if (++s->hits > OD_AI_HITS_MAX) continue;
    const char *l = text + a, *r = text + b;
    for (int i = 0; i < 50 && l > text; i++) l = g_utf8_prev_char(l);
    for (int i = 0; i < 50 && *r; i++) r = g_utf8_next_char(r);
    char *c = g_strndup(l, r - l), *one = shorten(c, 400);
    g_string_append_printf(s->o, "%s\t%s%s%s\n", at, l > text ? "…" : "", one, *r ? "…" : "");
    g_free(c);
    g_free(one);
  }
}

static gboolean search_text(SlPres *p, SlSlide *s, const Ref *ref, SlShape *top, SlShape *owner, SlText **slot, gpointer data) {
  if (!slot) {
    GArray *l = sm_outline(dia(p, s, owner));
    for (guint i = 0; i < l->len; i++) {
      if (ref->n == 2 && ref->path[1] != (int)i + 1) continue;
      Ref r = *ref;
      r.n = 2;
      r.path[1] = i + 1;
      char *at = ref_name(&r), *t = swap(g_array_index(l, SmLine, i).text, "\v", BREAK);
      add_hits(data, at, t);
      g_free(at);
      g_free(t);
    }
    g_array_unref(l);
    return TRUE;
  }
  char *at = ref_name(ref);
  for (int i = 0; *slot && i < (*slot)->n_paras; i++) {
    char *t = para_text(&(*slot)->paras[i]);
    add_hits(data, at, t);
    g_free(t);
  }
  g_free(at);
  return TRUE;
}

static char *ai_search(OdDoc *doc, const char *query, GError **error) {
  Sl *sl = sl_of(doc);
  char *q = g_strstrip(g_strdup(query ? query : ""));
  if (!*q) {
    g_free(q);
    fail("nothing to search for: pass the words to find");
    return NULL;
  }
  Search s = {g_string_new(NULL), q, 0};
  for (guint i = 0; i < sl->pres->slides->len; i++) {
    SlSlide *sd = slide_at(sl, i);
    walk_slide(sl->pres, sd, i, search_text, &s);
    for (int k = 0; k < sd->n_shapes; k++)
      if (sd->shapes[k]->chart) {
        GString *c = g_string_new(NULL);
        char *t = chart_title(sd->shapes[k]->chart->chart), *at = g_strdup_printf("S%u.%d", i + 1, k + 1);
        g_string_append_printf(c, "%s\n", t);
        chart_lines(c, sd->shapes[k]->chart->chart, 0, 400);
        add_hits(&s, at, c->str);
        g_free(t);
        g_free(at);
        g_string_free(c, TRUE);
      }
    if (sd->notes) {
      char *at = g_strdup_printf("S%u.notes", i + 1);
      add_hits(&s, at, sd->notes);
      g_free(at);
    }
  }
  if (!s.hits) g_string_append_printf(s.o, "\"%s\" is not in the presentation (searched all slides and speaker notes)\n", q);
  else if (s.hits > OD_AI_HITS_MAX) g_string_append_printf(s.o, "… %d more hits: search for something longer\n", s.hits - OD_AI_HITS_MAX);
  g_free(q);
  return g_string_free(s.o, FALSE);
}

static char *ai_selection(OdDoc *doc) {
  Sl *sl = sl_of(doc);
  char *note = sl_notes_selection(sl);
  if (note) {
    char *r = g_strdup_printf("S%d.notes\n%s", sl->cur + 1, note);
    g_free(note);
    return r;
  }
  SlSlide *s = sl_cur_slide(sl);
  if (!doc->editing || !s || sl->sel < 0 || sl->sel >= s->n_shapes) return NULL;
  Ref ref = {.slide = sl->cur, .last = sl->cur, .n = 1, .r = sl->cell_r, .c = sl->cell_c};
  ref.path[0] = sl->sel + 1;
  SlShape *sh = s->shapes[sl->sel];
  if (!sh->table || ref.r < 0 || ref.r >= sh->table->rows || ref.c < 0 || ref.c >= sh->table->cols) ref.r = ref.c = -1;
  SmModel *dm = dia(sl->pres, s, sh);
  int dn = dm ? sl_smart_node_index(sl, sh) : -1;
  if (dn >= 0) {
    GArray *l = sm_outline(dm);
    for (guint i = 0; i < l->len; i++) if (g_array_index(l, SmLine, i).node == dn) { ref.n = 2; ref.path[1] = i + 1; }
    g_array_unref(l);
  }
  char *at = ref_name(&ref), *r;
  GString *o = g_string_new(NULL);
  if (sl->text_view) {
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->text_view));
    GtkTextIter a, b;
    gboolean part = gtk_text_buffer_get_selection_bounds(buf, &a, &b);
    if (!part) gtk_text_buffer_get_bounds(buf, &a, &b);
    char *t = gtk_text_buffer_get_text(buf, &a, &b, FALSE);
    g_string_append(o, t);
    g_free(t);
  } else if (ref.r >= 0) {
    const SlCell *c = &sh->table->cells[ref.r * sh->table->cols + ref.c];
    if (c->text) text_lines(o, c->text, 0);
  } else {
    r = ai_read(doc, at, 4000, NULL);
    if (r) g_string_append(o, r);
    g_free(r);
  }
  r = g_strdup_printf("%s\n%s", at, o->str);
  g_free(at);
  g_string_free(o, TRUE);
  return r;
}

static SlAi *ai_of(Sl *sl) {
  if (!sl->ai) {
    sl->ai = g_new0(SlAi, 1);
    sl->ai->mark = od_ai_mark_new(sl->canvas);
    sl->ai->notes_mark = od_ai_mark_new(sl->notes_view);
    sl->ai->rects = g_array_new(FALSE, FALSE, sizeof(SlRect));
    sl->ai->slide = -1;
  }
  return sl->ai;
}

void sl_ai_free(Sl *sl) {
  if (!sl->ai) return;
  od_ai_mark_free(sl->ai->mark);
  od_ai_mark_free(sl->ai->notes_mark);
  g_array_free(sl->ai->rects, TRUE);
  g_clear_pointer(&sl->ai, g_free);
}

void sl_ai_saved(Sl *sl) { if (sl->ai) sl->ai->was_modified = TRUE; }

void sl_ai_clear(Sl *sl) {
  if (!sl->ai) return;
  od_ai_mark_clear(sl->ai->mark);
  od_ai_mark_clear(sl->ai->notes_mark);
}

void sl_ai_draw(Sl *sl, cairo_t *cr, cairo_surface_t *slide, double ox, double oy, double scale) {
  SlAi *a = sl->ai;
  if (!a || a->slide != sl->cur || !od_ai_mark_visible(a->mark)) return;
  GdkRectangle *r = g_new0(GdkRectangle, MAX(a->rects->len, 1));
  double lum = 0;
  int cnt = 0, iw = cairo_image_surface_get_width(slide), ih = cairo_image_surface_get_height(slide), st = cairo_image_surface_get_stride(slide);
  const guchar *px = cairo_image_surface_get_data(slide);
  double k = iw / sl->pres->width;
  for (guint i = 0; i < a->rects->len; i++) {
    const SlRect *q = &g_array_index(a->rects, SlRect, i);
    int x0 = (int)floor(ox + q->x * scale), y0 = (int)floor(oy + q->y * scale);
    r[i] = (GdkRectangle){x0, y0, (int)ceil(ox + (q->x + q->w) * scale) - x0, (int)ceil(oy + (q->y + q->h) * scale) - y0};
    for (int s = 0; px && s < 64; s++) {
      int sx = (int)((q->x + q->w * ((s % 8) + .5) / 8) * k), sy = (int)((q->y + q->h * ((s / 8) + .5) / 8) * k);
      if (sx < 0 || sy < 0 || sx >= iw || sy >= ih) continue;
      const guchar *p = px + (gsize)sy * st + (gsize)sx * 4;
      lum += p[1] * .6 + p[2] * .3 + p[0] * .1;
      cnt++;
    }
  }
  od_ai_mark_draw(a->mark, cr, r, a->rects->len, cnt && lum / cnt < 110, 1);
  g_free(r);
}

static gboolean notes_draw(GtkWidget *w, cairo_t *cr, Sl *sl) {
  SlAi *a = sl->ai;
  if (!a || a->slide != sl->cur || !od_ai_mark_visible(a->notes_mark)) return FALSE;
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w));
  GArray *rs = g_array_new(FALSE, FALSE, sizeof(GdkRectangle));
  for (guint i = 0; i < a->rects->len; i++) {
    const SlRect *q = &g_array_index(a->rects, SlRect, i);
    GtkTextIter it, end;
    gtk_text_buffer_get_iter_at_offset(buf, &it, (int)q->x);
    gtk_text_buffer_get_iter_at_offset(buf, &end, (int)(q->x + q->w));
    while (gtk_text_iter_compare(&it, &end) < 0 && rs->len < 60) {
      GtkTextIter eol = it;
      if (!gtk_text_view_forward_display_line_end(GTK_TEXT_VIEW(w), &eol) && gtk_text_iter_equal(&eol, &it)) gtk_text_iter_forward_char(&eol);
      if (gtk_text_iter_compare(&eol, &end) > 0) eol = end;
      GdkRectangle p, n;
      gtk_text_view_get_iter_location(GTK_TEXT_VIEW(w), &it, &p);
      gtk_text_view_get_iter_location(GTK_TEXT_VIEW(w), &eol, &n);
      int wx, wy;
      gtk_text_view_buffer_to_window_coords(GTK_TEXT_VIEW(w), GTK_TEXT_WINDOW_WIDGET, p.x, p.y, &wx, &wy);
      GdkRectangle r = {wx, wy, n.y == p.y ? MAX(n.x - p.x, 4) : 60, p.height};
      g_array_append_val(rs, r);
      it = eol;
      if (!gtk_text_iter_forward_char(&it)) break;
    }
  }
  od_ai_mark_draw(a->notes_mark, cr, (GdkRectangle *)rs->data, rs->len, TRUE, 1);
  g_array_free(rs, TRUE);
  return FALSE;
}

void sl_ai_hook_notes(Sl *sl) { g_signal_connect_after(sl->notes_view, "draw", G_CALLBACK(notes_draw), sl); }

static void mark_notes(Sl *sl, const char *quote) {
  SlAi *a = ai_of(sl);
  SlSlide *s = sl_cur_slide(sl);
  const char *t = s->notes ? s->notes : "";
  int from = 0, to = strlen(t), x, y;
  if (quote && *quote && find_text(t, quote, 0, &x, &y)) { from = x; to = y; }
  SlRect r = {g_utf8_pointer_to_offset(t, t + from), 0, g_utf8_pointer_to_offset(t + from, t + to), 1};
  g_array_set_size(a->rects, 0);
  g_array_append_val(a->rects, r);
  od_ai_mark_clear(a->mark);
  od_ai_mark_start(a->notes_mark);
}

static void start_marks(Sl *sl) {
  SlAi *a = ai_of(sl);
  if (!a->rects->len) {
    SlRect r = {0, 0, sl->pres->width, sl->pres->height};
    g_array_append_val(a->rects, r);
  }
  od_ai_mark_clear(a->notes_mark);
  od_ai_mark_start(a->mark);
}

static gboolean text_marks(Sl *sl, const SlShape *top, const SlText *t, const char *quote, GArray *out) {
  if (!has_text(t)) return FALSE;
  if (!quote || !*quote) { sl_text_rects(sl->pres, top, t, -1, 0, -1, out); return out->len > 0; }
  char **lines = g_strsplit(quote, "\n", -1);
  guint before = out->len;
  int para = 0;
  for (int i = 0; lines[i]; i++) {
    char *l = g_strstrip(lines[i]);
    if (!*l) continue;
    for (int k = 0; k < t->n_paras; k++) {
      int p = (para + k) % t->n_paras, a, b;
      char *s = para_text(&t->paras[p]);
      gboolean hit = find_text(s, l, 0, &a, &b);
      if (!hit && g_str_has_prefix(l, "- ")) hit = find_text(s, l + 2, 0, &a, &b);
      g_free(s);
      if (!hit) continue;
      sl_text_rects(sl->pres, top, t, p, a, b - a, out);
      para = p;
      break;
    }
  }
  g_strfreev(lines);
  return out->len > before;
}

typedef struct { Sl *sl; const char *quote; GArray *out; } QuoteFind;

static gboolean quote_cb(SlPres *p, SlSlide *s, const Ref *ref, SlShape *top, SlShape *owner, SlText **slot, gpointer data) {
  QuoteFind *q = data;
  if (!slot) {
    int only = -1, para;
    if (ref->n == 2) { only = sl_smart_child(p, s, owner, dia_node(p, s, ref, NULL), &para); if (only < 0) return TRUE; }
    for (int i = only < 0 ? 0 : only; i < owner->n_children; i++) {
      if (text_marks(q->sl, top, owner->children[i]->text, q->quote, q->out)) return FALSE;
      if (only >= 0) break;
    }
    return TRUE;
  }
  return !(*slot && text_marks(q->sl, top, *slot, q->quote, q->out));
}

static void shape_rect(GArray *out, const SlShape *sh) {
  double a = sh->rot * G_PI / 180, w = fabs(sh->w * cos(a)) + fabs(sh->h * sin(a)), h = fabs(sh->w * sin(a)) + fabs(sh->h * cos(a));
  SlRect r = {sh->x + (sh->w - w) / 2, sh->y + (sh->h - h) / 2, MAX(w, 4), MAX(h, 4)};
  g_array_append_val(out, r);
}

static gboolean ai_show(OdDoc *doc, const char *at, const char *quote, GError **error) {
  Sl *sl = sl_of(doc);
  Ref ref;
  if (!parse_ref(at, sl->pres->slides->len, &ref, error)) return FALSE;
  SlSlide *s = slide_at(sl, ref.slide);
  SlShape *top = NULL, *sh = NULL;
  if (ref.n && !ref_shape(sl->pres, s, &ref, &top, &sh, error)) return FALSE;
  if (ref.slide != sl->cur) sl_view_goto(sl, ref.slide, TRUE);
  s = slide_at(sl, ref.slide);
  if (ref.n && !ref_shape(sl->pres, s, &ref, &top, &sh, error)) return FALSE;
  SlAi *a = ai_of(sl);
  a->slide = ref.slide;
  if (quote && !*quote) quote = NULL;
  if (ref.notes) {
    if (s->notes) sl_notes_reveal(sl);
    if (s->notes) mark_notes(sl, quote);
    return TRUE;
  }
  g_array_set_size(a->rects, 0);
  QuoteFind q = {sl, quote, a->rects};
  if (ref.r >= 0) {
    SlText *t = sh->table->cells[ref.r * sh->table->cols + ref.c].text;
    if (!text_marks(sl, top, t, quote, a->rects) && !text_marks(sl, top, t, NULL, a->rects)) shape_rect(a->rects, top);
  } else if (sh) {
    gboolean hit = FALSE;
    if (quote) { walk_shape(sl->pres, s, &ref, top, sh, quote_cb, &q); hit = a->rects->len > 0; }
    SlRect nr;
    if (!hit && ref.n == 2 && dia(sl->pres, s, sh)) {
      int k = dia_node(sl->pres, s, &ref, error);
      if (k < 0) return FALSE;
      if (sl_smart_rect(sl->pres, s, sh, k, &nr)) { g_array_append_val(a->rects, nr); hit = TRUE; }
    }
    if (!hit && sh->text && sh->fill.type == SL_FILL_NONE) hit = text_marks(sl, top, sh->text, NULL, a->rects);
    if (!hit && ref.n == 1) shape_rect(a->rects, top);
    else if (!hit) { if (!sh->text || !text_marks(sl, top, sh->text, NULL, a->rects)) shape_rect(a->rects, top); }
  } else if (quote) {
    walk_slide(sl->pres, s, ref.slide, quote_cb, &q);
    if (!a->rects->len && s->notes) {
      int x, y;
      if (find_text(s->notes, quote, 0, &x, &y)) { sl_notes_reveal(sl); mark_notes(sl, quote); return TRUE; }
    }
  }
  start_marks(sl);
  return TRUE;
}

static void ai_clear_marks(OdDoc *doc) { sl_ai_clear(sl_of(doc)); }

typedef struct Item Item;
struct Item {
  SlSlide *s;
  int orig;
  gboolean own;
  Item *after;
};

typedef struct { Item *item; SlShape *shape; int r, c, para, start, len; gboolean notes; const char *node; } Touch;

typedef struct {
  Sl *sl;
  SlPres *p;
  GPtrArray *items;
  GPtrArray *order;
  GPtrArray *all;
  GHashTable *dead;
  GArray *touched;
  JsonArray *log;
  GStringChunk *ids;
  gboolean resized, keep_size;
  double was[5];
} Batch;

static void item_free(gpointer p) {
  Item *it = p;
  sl_slide_unref(it->s);
  g_free(it);
}

static Item *item_new(Batch *b, SlSlide *s, int orig) {
  Item *it = g_new0(Item, 1);
  it->s = s;
  it->orig = orig;
  g_ptr_array_add(b->all, it);
  return it;
}

static void batch_init(Batch *b, Sl *sl) {
  *b = (Batch){.sl = sl, .p = sl->pres};
  b->items = g_ptr_array_new();
  b->order = g_ptr_array_new();
  b->all = g_ptr_array_new_with_free_func(item_free);
  b->dead = g_hash_table_new(NULL, NULL);
  b->touched = g_array_new(FALSE, TRUE, sizeof(Touch));
  b->log = json_array_new();
  b->ids = g_string_chunk_new(256);
  for (guint i = 0; i < b->p->slides->len; i++) {
    Item *it = item_new(b, sl_slide_ref(b->p->slides->pdata[i]), i);
    g_ptr_array_add(b->items, it);
    g_ptr_array_add(b->order, it);
  }
}

static void size_get(SlPres *p, double v[5]) { v[0] = p->width; v[1] = p->height; v[2] = p->xf_k; v[3] = p->xf_dx; v[4] = p->xf_dy; }
static void size_set(SlPres *p, const double v[5]) { p->width = v[0]; p->height = v[1]; p->xf_k = v[2]; p->xf_dx = v[3]; p->xf_dy = v[4]; }

static void batch_free(Batch *b) {
  if (b->resized && !b->keep_size) size_set(b->p, b->was);
  g_ptr_array_unref(b->items);
  g_ptr_array_unref(b->order);
  g_ptr_array_unref(b->all);
  g_hash_table_unref(b->dead);
  g_array_free(b->touched, TRUE);
  json_array_unref(b->log);
  g_string_chunk_free(b->ids);
}

static SlSlide *own(Item *it) {
  if (!it->own) {
    SlSlide *c = sl_slide_copy(it->s);
    sl_slide_unref(it->s);
    it->s = c;
    it->own = TRUE;
  }
  it->s->dirty = TRUE;
  return it->s;
}

static void touch(Batch *b, Item *it, SlShape *sh, int r, int c, int para, int start, int len) {
  Touch t = {it, sh, r, c, para, start, len, FALSE, NULL};
  if (b->touched->len < 400) g_array_append_val(b->touched, t);
}

static void touch_node(Batch *b, Item *it, SlShape *sh, const char *id) {
  touch(b, it, sh, -1, -1, -2, 0, 0);
  if (id && b->touched->len < 400) g_array_index(b->touched, Touch, b->touched->len - 1).node = g_string_chunk_insert_const(b->ids, id);
}

static void log_change(Batch *b, const char *at, const char *before, const char *after) {
  if (json_array_get_length(b->log) >= 200) return;
  char *x = shorten(before, 160), *y = shorten(after, 160);
  od_ai_change(b->log, at, x, y);
  g_free(x);
  g_free(y);
}

static void run_set_text(SlRun *r, const char *s, gssize n) {
  g_free(r->text);
  r->text = n < 0 ? g_strdup(s) : g_strndup(s, n);
}

static void run_insert(SlPara *p, int at, const SlRun *like) {
  p->runs = g_renew(SlRun, p->runs, p->n_runs + 1);
  memmove(&p->runs[at + 1], &p->runs[at], sizeof(SlRun) * (p->n_runs - at));
  sl_run_copy(&p->runs[at], like);
  p->n_runs++;
}

static void run_delete(SlPara *p, int at) {
  sl_run_clear(&p->runs[at]);
  memmove(&p->runs[at], &p->runs[at + 1], sizeof(SlRun) * (p->n_runs - at - 1));
  p->n_runs--;
}

static int run_len(const SlRun *r) { return r->kind == SL_RUN_BREAK ? (int)strlen(BREAK) : r->text ? (int)strlen(r->text) : 0; }

static int run_split(SlPara *p, int at) {
  int pos = 0;
  for (int i = 0; i < p->n_runs; i++) {
    int n = run_len(&p->runs[i]);
    if (at <= pos) return i;
    if (at < pos + n && p->runs[i].kind == SL_RUN_TEXT) {
      SlRun like = p->runs[i];
      run_insert(p, i + 1, &like);
      run_set_text(&p->runs[i + 1], p->runs[i].text + (at - pos), -1);
      p->runs[i].text[at - pos] = 0;
      return i + 1;
    }
    pos += n;
  }
  return p->n_runs;
}

gboolean sl_para_replace(SlPara *p, int start, int end, const char *text) {
  int pos = 0;
  for (int i = 0; i < p->n_runs; i++) {
    int n = run_len(&p->runs[i]);
    if (p->runs[i].kind >= SL_RUN_FIELD_SLIDENUM && pos < end && pos + n > start) return FALSE;
    pos += n;
  }
  int a = run_split(p, start), z = end > start ? run_split(p, end) : a;
  int src = a < p->n_runs && p->runs[a].kind == SL_RUN_TEXT && (end > start || !a) ? a : -1;
  for (int i = a - 1; src < 0 && i >= 0; i--) if (p->runs[i].kind == SL_RUN_TEXT) src = i;
  for (int i = 0; src < 0 && i < p->n_runs; i++) if (p->runs[i].kind == SL_RUN_TEXT) src = i;
  SlRun like = {0};
  if (src >= 0) sl_run_copy(&like, &p->runs[src]);
  else if (p->n_runs) { sl_run_copy(&like, &p->runs[0]); like.kind = SL_RUN_TEXT; }
  for (int i = a; i < z; i++) run_delete(p, a);
  char **parts = g_strsplit(text, "\n", -1);
  int at = a;
  for (int i = 0; parts[i]; i++) {
    if (i) { run_insert(p, at, &like); p->runs[at].kind = SL_RUN_BREAK; run_set_text(&p->runs[at], "", 0); at++; }
    if (*parts[i]) { run_insert(p, at, &like); run_set_text(&p->runs[at], parts[i], -1); at++; }
  }
  g_strfreev(parts);
  for (int i = p->n_runs - 1; i > 0; i--) {
    SlRun *l = &p->runs[i - 1], *r = &p->runs[i];
    if (l->kind != SL_RUN_TEXT || r->kind != SL_RUN_TEXT || l->dirty != r->dirty || g_strcmp0(l->rpr_xml, r->rpr_xml) || l->size != r->size ||
        l->bold != r->bold || l->italic != r->italic || l->underline != r->underline || l->strike != r->strike ||
        memcmp(&l->color, &r->color, sizeof l->color) || g_strcmp0(l->font, r->font) || g_strcmp0(l->link, r->link)) continue;
    char *t = g_strconcat(l->text, r->text, NULL);
    run_set_text(l, t, -1);
    g_free(t);
    run_delete(p, i);
  }
  if (!p->n_runs) { run_insert(p, 0, &like); run_set_text(&p->runs[0], "", 0); }
  sl_run_clear(&like);
  return TRUE;
}

void sl_para_set_bullet(SlPara *p, SlBulletType type) {
  double size = p->n_runs ? p->runs[0].size : p->end_size;
  gboolean had = p->mar_l > 0 && p->indent < 0;
  p->bullet = type;
  p->bullet_dirty = TRUE;
  if (type == SL_BULLET_NONE) { p->mar_l = p->level * 27; p->indent = 0; return; }
  if (!had) {
    double hang = type == SL_BULLET_NUM ? MAX(size * 1.45, 20) : MAX(size * 1.1, 16);
    p->mar_l = hang * (p->level + 1);
    p->indent = -hang;
  }
  if (type == SL_BULLET_CHAR && !p->bu_char) p->bu_char = g_strdup("•");
  if (type == SL_BULLET_NUM) { p->bu_scheme = SL_NUM_ARABIC_PERIOD; p->bu_start = 1; }
  if (!p->bu_size) p->bu_size = 1;
}

typedef struct { char *text; int indent; SlBulletType mark; } Line;

static void line_clear(gpointer p) { g_free(((Line *)p)->text); }

static GArray *parse_lines(const char *s) {
  GArray *a = g_array_new(FALSE, TRUE, sizeof(Line));
  g_array_set_clear_func(a, line_clear);
  char *clean = g_utf8_make_valid(s, -1);
  char **l = g_strsplit(clean, "\n", -1);
  int n = g_strv_length(l);
  while (n > 1 && !*g_strstrip(l[n - 1])) n--;
  for (int i = 0; i < n; i++) {
    const char *p = g_strchomp(l[i]);
    int sp = 0;
    for (; *p == ' ' || *p == '\t'; p++) sp += *p == '\t' ? 2 : 1;
    Line ln = {NULL, MIN(sp / 2, 8), SL_BULLET_NONE};
    static const char *const marks[] = {"- ", "* ", "• ", "– ", "— ", "· ", "▪ ", "◦ ", "‣ "};
    for (guint k = 0; k < G_N_ELEMENTS(marks) && !ln.mark; k++)
      if (g_str_has_prefix(p, marks[k])) { ln.mark = SL_BULLET_CHAR; p += strlen(marks[k]); }
    const char *d = p;
    while (g_ascii_isdigit(*d) && d - p < 3) d++;
    if (!ln.mark && d > p && (*d == '.' || *d == ')') && d[1] == ' ') { ln.mark = SL_BULLET_NUM; p = d + 2; }
    if (!ln.mark && sp < 4 && sp != 2) ln.indent = 0;
    while (*p == ' ' || *p == '\t') p++;
    ln.text = g_strdup(p);
    g_array_append_val(a, ln);
  }
  g_strfreev(l);
  g_free(clean);
  int nums = 0;
  for (guint i = 0; i < a->len; i++) nums += g_array_index(a, Line, i).mark == SL_BULLET_NUM;
  if (nums == 1) {
    for (guint i = 0; i < a->len; i++) {
      Line *ln = &g_array_index(a, Line, i);
      if (ln->mark != SL_BULLET_NUM) continue;
      char **raw = g_strsplit(s, "\n", -1);
      if (i < g_strv_length(raw)) { g_free(ln->text); ln->text = g_strstrip(g_utf8_make_valid(raw[i], -1)); }
      ln->mark = SL_BULLET_NONE;
      g_strfreev(raw);
    }
  }
  return a;
}

static const SlRun *template_run(const SlPara *p) {
  const SlRun *any = NULL;
  for (int i = 0; i < p->n_runs; i++) {
    const SlRun *r = &p->runs[i];
    if (r->kind == SL_RUN_BREAK) continue;
    if (!any) any = r;
    if (!r->baseline && !(r->rpr_xml && strstr(r->rpr_xml, "hlinkClick")) && r->text && *r->text) return r;
  }
  return any ? any : p->n_runs ? &p->runs[0] : NULL;
}

static void fill_para(SlPara *p, const SlRun *tpl, const char *text) {
  const char *s = text;
  while (*s) {
    const char *b = strstr(s, "**"), *e = b && b[2] && b[2] != ' ' && b[2] != '*' ? strstr(b + 2, "**") : NULL;
    if (e && e[-1] == ' ') e = NULL;
    const char *stop = e ? b : s + strlen(s);
    if (stop > s) {
      SlRun *r = sl_para_add_run(p, NULL);
      if (tpl) { g_free(r->text); sl_run_copy(r, tpl); }
      r->kind = SL_RUN_TEXT;
      run_set_text(r, s, stop - s);
    }
    if (!e) break;
    SlRun *r = sl_para_add_run(p, NULL);
    if (tpl) { g_free(r->text); sl_run_copy(r, tpl); }
    r->kind = SL_RUN_TEXT;
    r->bold = TRUE;
    r->dirty |= SL_RUN_BOLD;
    run_set_text(r, b + 2, e - b - 2);
    s = e + 2;
  }
  if (!p->n_runs) {
    SlRun *r = sl_para_add_run(p, NULL);
    if (tpl) { g_free(r->text); sl_run_copy(r, tpl); }
    r->kind = SL_RUN_TEXT;
    run_set_text(r, "", 0);
  }
  p->end_size = p->runs[p->n_runs - 1].size;
}

static void set_text(Batch *b, const SlSlide *s, const SlShape *sh, SlText *t, const char *str) {
  GArray *lines = parse_lines(str);
  gboolean title = sh && is_title(sh), indented = FALSE;
  for (guint i = 0; i < lines->len; i++) indented |= g_array_index(lines, Line, i).indent > 0;
  if (!t->n_paras) sl_text_add_para(t);
  SlPara *old = t->paras;
  int n_old = t->n_paras;
  gboolean same = (int)lines->len == n_old && !indented;
  int first = 0;
  for (int i = n_old - 1; i >= 0; i--) { char *x = para_text(&old[i]); if (*x) first = i; g_free(x); }
  t->paras = NULL;
  t->n_paras = 0;
  for (guint i = 0; i < lines->len; i++) {
    Line *ln = &g_array_index(lines, Line, i);
    const SlPara *tpl = (int)i < n_old && (same || (!indented && old[i].level == old[first].level)) ? &old[i] : &old[first];
    char *was = para_text(tpl);
    int level = indented ? ln->indent : tpl->level;
    SlPara *p = sl_text_add_para(t);
    if ((int)i < n_old && tpl == &old[i] && *was && !strstr(ln->text, "**")) {
      int la = strlen(was), lb = strlen(ln->text), a = 0, z = 0;
      while (a < la && a < lb && was[a] == ln->text[a]) a++;
      while (a > 0 && (((guchar)was[a] & 0xC0) == 0x80 || ((guchar)ln->text[a] & 0xC0) == 0x80)) a--;
      while (z < la - a && z < lb - a && was[la - 1 - z] == ln->text[lb - 1 - z]) z++;
      while (z > 0 && ((guchar)was[la - z] & 0xC0) == 0x80) z--;
      if ((a + z) * 2 >= MAX(la, lb)) {
        sl_para_copy(p, tpl);
        char *mid = g_strndup(ln->text + a, lb - a - z);
        if (!strcmp(was, ln->text) || sl_para_replace(p, a, la - z, mid)) { g_free(mid); g_free(was); goto marks; }
        sl_para_clear(p);
        g_free(mid);
      }
    }
    g_free(was);
    sl_para_copy(p, tpl);
    for (int k = 0; k < p->n_runs; k++) sl_run_clear(&p->runs[k]);
    g_free(p->runs);
    p->runs = NULL;
    p->n_runs = 0;
    fill_para(p, template_run(tpl), ln->text);
  marks:
    if (level != p->level) sl_pptx_set_level(b->p, s, sh && !sh->table ? sh : NULL, p, level);
    if (ln->mark && !title && ln->mark != p->bullet) sl_para_set_bullet(p, ln->mark);
  }
  for (int i = 0; i < n_old; i++) sl_para_clear(&old[i]);
  g_free(old);
  g_array_free(lines, TRUE);
}

static gboolean editable_text(const SlShape *sh, const char *name, GError **error) {
  if (sh->locked) return fail("%s is a %s whose text cannot be changed here", name, shape_word(sh));
  if (sh->kind != SL_SHAPE_SP && !sh->table) return fail("%s is a %s and holds no text", name, shape_word(sh));
  if (sh->is_line) return fail("%s is a line and holds no text", name);
  return TRUE;
}

static SlText *make_text(Batch *b, SlShape *sh) {
  if (!sh->text) {
    sh->text = sl_text_new();
    sh->text->anchor = SL_ANCHOR_MIDDLE;
    SlPara *p = sl_text_add_para(sh->text);
    p->align = SL_ALIGN_CENTER;
    p->align_dirty = TRUE;
    SlRun *r = sl_para_add_run(p, "");
    sl_pptx_init_run(b->p, r);
    if (sh->fill.type == SL_FILL_SOLID && sh->fill.color.r * .3 + sh->fill.color.g * .59 + sh->fill.color.b * .11 < .6) {
      r->color = sl_rgb(0xffffff);
      r->dirty |= SL_RUN_COLOR;
    }
  }
  return sh->text;
}

static gboolean locked_top(const SlSlide *s, const Ref *ref, GError **error) {
  if (ref->n > 1 && s->shapes[ref->path[0] - 1]->locked)
    return fail("S%d.%d is a diagram whose data cannot be read: move or delete it, or make a new one with add_diagram", ref->slide + 1, ref->path[0]);
  return TRUE;
}

static void mark_dirty(Batch *b, SlShape *top, SlShape *sh, int r, int c, guint what) {
  if (sh->table) {
    if (r >= 0) sh->table->cells[r * sh->table->cols + c].dirty |= what;
    sh->dirty |= SL_DIRTY_TABLE;
  } else sh->dirty |= what;
  if (what & SL_DIRTY_TEXT) sl_shape_text_changed(b->p, sh);
  (void)top;
}

typedef struct {
  JsonObject *o;
  const char *name;
  Item *it;
  Ref ref;
  SlShape *top, *sh;
  char *at;
  char *node;
} Op;

static char *join_array(JsonArray *a, int depth) {
  GString *s = g_string_new(NULL);
  for (guint i = 0; i < json_array_get_length(a); i++) {
    JsonNode *n = json_array_get_element(a, i);
    if (JSON_NODE_HOLDS_ARRAY(n)) {
      char *x = depth < 6 ? join_array(json_node_get_array(n), depth + 1) : g_strdup("");
      char **l = g_strsplit(x, "\n", -1);
      for (int k = 0; l[k]; k++) g_string_append_printf(s, "%s  - %s", s->len ? "\n" : "", l[k]);
      g_strfreev(l);
      g_free(x);
      continue;
    }
    JsonObject *o = json_object_new();
    json_object_set_member(o, "v", json_node_copy(n));
    char *t = od_js_text(o, "v");
    json_object_unref(o);
    if (s->len || i) g_string_append_c(s, '\n');
    if (t) g_string_append(s, t);
    g_free(t);
  }
  return g_string_free(s, FALSE);
}

static char *op_text(JsonObject *o, const char *const *names) {
  for (int i = 0; names[i]; i++) {
    JsonArray *a = od_js_arr(o, names[i]);
    if (a) return join_array(a, 0);
    char *t = od_js_text(o, names[i]);
    if (t) {
      char *v = g_utf8_make_valid(t, -1);
      g_free(t);
      if (strstr(v, "\\n") && !strchr(v, '\n')) {
        char **p = g_strsplit(v, "\\n", -1);
        g_free(v);
        v = g_strjoinv("\n", p);
        g_strfreev(p);
      }
      char *w = v;
      for (char *c = v; *c; c++) if (*c != '\r' && ((guchar)*c >= 0x20 || *c == '\n' || *c == '\t')) *w++ = *c;
      *w = 0;
      return v;
    }
  }
  return NULL;
}

#define NAMES(...) ((const char *const[]){__VA_ARGS__, NULL})

static gboolean has(JsonObject *o, const char *n) { return json_object_has_member(o, n) && !json_object_get_null_member(o, n); }

static gboolean parse_color(JsonObject *o, const char *name, SlColor *c, gboolean *none, GError **error) {
  const char *s = od_js_str(o, name, NULL);
  *none = FALSE;
  if (!s) return fail("\"%s\" must be a colour like \"#1a73e8\"", name);
  if (!g_ascii_strcasecmp(s, "none") || !g_ascii_strcasecmp(s, "transparent")) { *none = TRUE; return TRUE; }
  GdkRGBA g;
  char *h = strlen(s) == 6 && strspn(s, "0123456789abcdefABCDEF") == 6 ? g_strconcat("#", s, NULL) : g_ascii_strdown(s, -1);
  gboolean ok = gdk_rgba_parse(&g, h);
  g_free(h);
  if (!ok) return fail("unknown colour \"%.40s\": use a hex value like \"#1a73e8\" or \"red\"", s);
  *c = sl_rgba(g.red, g.green, g.blue, g.alpha);
  return TRUE;
}

typedef struct {
  int bold, italic, underline, strike;
  double size, dsize;
  gboolean has_color;
  SlColor color;
  char *font;
  int align, bullets, level, valign;
  double line, before, after;
  gboolean any_run, any;
} Fmt;

static void fmt_clear(Fmt *f) { g_free(f->font); }

static gboolean parse_fmt(JsonObject *o, Fmt *f, GError **error) {
  *f = (Fmt){.bold = -1, .italic = -1, .underline = -1, .strike = -1, .align = -1, .bullets = -1, .level = -1, .valign = -1, .line = -1, .before = -1, .after = -1};
  if (has(o, "bold")) f->bold = od_js_bool(o, "bold", TRUE);
  if (has(o, "italic")) f->italic = od_js_bool(o, "italic", TRUE);
  if (has(o, "underline")) f->underline = od_js_bool(o, "underline", TRUE);
  if (has(o, "strike")) f->strike = od_js_bool(o, "strike", TRUE);
  const char *sn = has(o, "size") ? "size" : has(o, "font_size") ? "font_size" : NULL;
  if (sn) {
    const char *s = od_js_str(o, sn, NULL);
    if (s && (*s == '+' || *s == '-')) f->dsize = g_ascii_strtod(s, NULL);
    else if (s) f->size = g_ascii_strtod(s, NULL);
    else f->size = od_js_num(o, sn, 0);
    if (!f->dsize && !(f->size >= 1 && f->size <= 400)) return fail("\"size\" must be 1 to 400 points, or a change like \"+4\"");
    if (fabs(f->dsize) > 400) return fail("\"size\" changes by too much");
  }
  if (has(o, "color")) {
    gboolean none;
    if (!parse_color(o, "color", &f->color, &none, error)) return FALSE;
    if (none) return fail("text colour cannot be \"none\"");
    f->has_color = TRUE;
  }
  if (has(o, "font")) {
    const char *s = od_js_str(o, "font", "");
    if (!*s || strlen(s) > 90 || !g_utf8_validate(s, -1, NULL)) return fail("\"font\" must be a font name like \"Arial\"");
    f->font = g_strdup(s);
  }
  if (has(o, "align")) {
    const char *s = od_js_str(o, "align", "");
    static const char *const n[] = {"left", "center", "right", "justify"};
    for (int i = 0; i < 4; i++) if (!g_ascii_strcasecmp(s, n[i])) f->align = i;
    if (!g_ascii_strcasecmp(s, "centre")) f->align = 1;
    if (f->align < 0) return fail("\"align\" must be left, center, right or justify");
  }
  if (has(o, "valign")) {
    const char *s = od_js_str(o, "valign", "");
    f->valign = !g_ascii_strcasecmp(s, "top") ? 0 : !g_ascii_strcasecmp(s, "middle") || !g_ascii_strcasecmp(s, "center") ? 1 : !g_ascii_strcasecmp(s, "bottom") ? 2 : -1;
    if (f->valign < 0) return fail("\"valign\" must be top, middle or bottom");
  }
  if (has(o, "bullets")) {
    const char *s = od_js_str(o, "bullets", NULL);
    f->bullets = s && !g_ascii_strncasecmp(s, "num", 3) ? SL_BULLET_NUM : s && !g_ascii_strcasecmp(s, "none") ? SL_BULLET_NONE
               : s && !g_ascii_strncasecmp(s, "bullet", 6) ? SL_BULLET_CHAR : od_js_bool(o, "bullets", TRUE) ? SL_BULLET_CHAR : SL_BULLET_NONE;
  }
  if (has(o, "level")) {
    f->level = (int)od_js_int(o, "level", -1);
    if (f->level < 0 || f->level > 8) return fail("\"level\" must be 0 (top level) to 8");
  }
  const char *ln = has(o, "line_spacing") ? "line_spacing" : has(o, "spacing") ? "spacing" : NULL;
  if (ln) {
    f->line = od_js_num(o, ln, -1);
    if (!(f->line >= 0.5 && f->line <= 5)) return fail("\"line_spacing\" must be a multiple of the single spacing from 0.5 to 5, like 1.15 or 1.5");
  }
  static const char *const around[] = {"space_before", "space_after"};
  for (int i = 0; i < 2; i++) {
    if (!has(o, around[i])) continue;
    double v = od_js_num(o, around[i], -1);
    if (!(v >= 0 && v <= 200)) return fail("\"%s\" must be 0 to 200 points", around[i]);
    *(i ? &f->after : &f->before) = v;
  }
  f->any_run = f->bold >= 0 || f->italic >= 0 || f->underline >= 0 || f->strike >= 0 || f->size > 0 || f->dsize || f->has_color || f->font;
  f->any = f->any_run || f->align >= 0 || f->bullets >= 0 || f->level >= 0 || f->valign >= 0 || f->line >= 0 || f->before >= 0 || f->after >= 0;
  return TRUE;
}

static void fmt_run(const Fmt *f, SlRun *r) {
  if (f->bold >= 0) { r->bold = f->bold; r->dirty |= SL_RUN_BOLD; }
  if (f->italic >= 0) { r->italic = f->italic; r->dirty |= SL_RUN_ITALIC; }
  if (f->underline >= 0) { r->underline = f->underline; r->dirty |= SL_RUN_UNDERLINE; }
  if (f->strike >= 0) { r->strike = f->strike; r->dirty |= SL_RUN_STRIKE; }
  if (f->size > 0 || f->dsize) { r->size = f->size > 0 ? f->size : CLAMP(r->size + f->dsize, 1, 400); r->dirty |= SL_RUN_SIZE; }
  if (f->has_color) { r->color = f->color; r->dirty |= SL_RUN_COLOR; }
  if (f->font) { g_free(r->font); r->font = g_strdup(f->font); r->dirty |= SL_RUN_FONT; }
}

static void fmt_text(Batch *b, const SlSlide *s, const SlShape *sh, SlText *t, const Fmt *f) {
  for (int i = 0; i < t->n_paras; i++) {
    SlPara *p = &t->paras[i];
    if (f->level >= 0 && p->level != f->level) sl_pptx_set_level(b->p, s, sh && !sh->table ? sh : NULL, p, f->level);
    for (int k = 0; k < p->n_runs; k++) fmt_run(f, &p->runs[k]);
    if (f->size > 0) p->end_size = f->size;
    if (f->align >= 0) { p->align = f->align; p->align_dirty = TRUE; }
    if (f->bullets >= 0 && p->bullet != (SlBulletType)f->bullets) sl_para_set_bullet(p, f->bullets);
    if (f->line >= 0) { p->line_pct = f->line; p->line_pts = 0; p->spacing_dirty = TRUE; }
    if (f->before >= 0) { p->spc_bef = f->before; p->spacing_dirty = TRUE; }
    if (f->after >= 0) { p->spc_aft = f->after; p->spacing_dirty = TRUE; }
  }
  if (f->valign >= 0) { t->anchor = f->valign; t->anchor_dirty = TRUE; }
}

static char *fmt_words(const Fmt *f) {
  GString *o = g_string_new(NULL);
#define W(...) G_STMT_START { if (o->len) g_string_append(o, ", "); g_string_append_printf(o, __VA_ARGS__); } G_STMT_END
  if (f->bold >= 0) W("%s", f->bold ? _("жирный") : _("не жирный"));
  if (f->italic >= 0) W("%s", f->italic ? _("курсив") : _("без курсива"));
  if (f->underline >= 0) W("%s", f->underline ? _("подчёркнутый") : _("без подчёркивания"));
  if (f->strike >= 0) W("%s", f->strike ? _("зачёркнутый") : _("без зачёркивания"));
  if (f->size > 0) W(_("%g пт"), f->size);
  if (f->dsize) W(_("%+g пт"), f->dsize);
  if (f->has_color) { char *h = hex_of(f->color); W(_("цвет %s"), h); g_free(h); }
  if (f->font) W(_("шрифт %s"), f->font);
  static const char *const al[] = {N_("по левому краю"), N_("по центру"), N_("по правому краю"), N_("по ширине")};
  static const char *const va[] = {N_("сверху"), N_("посередине"), N_("снизу")};
  if (f->align >= 0) W("%s", _(al[f->align]));
  if (f->valign >= 0) W("%s", _(va[f->valign]));
  if (f->bullets >= 0) W("%s", f->bullets == SL_BULLET_NUM ? _("нумерованный список") : f->bullets ? _("маркированный список") : _("без маркеров"));
  if (f->level >= 0) W(_("уровень %d"), f->level);
  if (f->line >= 0) W(_("межстрочный интервал %g"), f->line);
  if (f->before >= 0) W(_("перед абзацем %g пт"), f->before);
  if (f->after >= 0) W(_("после абзаца %g пт"), f->after);
  return g_string_free(o, FALSE);
}

static gboolean get_slide(Batch *b, Op *op, gboolean shape, GError **error) {
  const char *at = od_js_str(op->o, "at", NULL);
  if (!at) at = od_js_str(op->o, "slide", NULL);
  char num_at[24];
  if (!at && has(op->o, "slide")) { g_snprintf(num_at, sizeof num_at, "S%d", (int)CLAMP(od_js_int(op->o, "slide", 0), -1, 1000000)); at = num_at; }
  if (!at) return fail("\"at\" is missing: pass an anchor like \"%s\"", shape ? "S3.2" : "S3");
  if (!parse_ref(at, b->items->len, &op->ref, error)) return FALSE;
  if (op->ref.last > op->ref.slide) return fail("\"at\" must be one slide, not a range");
  op->it = b->items->pdata[op->ref.slide];
  op->at = ref_name(&op->ref);
  if (op->ref.n && !ref_shape(b->p, op->it->s, &op->ref, &op->top, &op->sh, error)) return FALSE;
  if (op->ref.n == 2 && dia(b->p, op->it->s, op->top)) {
    const SlSlide *was = slide_at(b->sl, op->ref.slide);
    int k = dia_node(b->p, was, &op->ref, error);
    if (k < 0) return FALSE;
    op->node = g_strdup(dia(b->p, was, was->shapes[op->ref.path[0] - 1])->p[k].id);
    if (sm_find(dia(b->p, op->it->s, op->top), op->node) < 0) return fail("%s was deleted by an earlier operation", op->at);
  }
  if (shape && !op->ref.n) {
    GString *l = g_string_new(NULL);
    for (int i = 0; i < op->it->s->n_shapes && i < 12; i++)
      if (op->it->s->shapes[i]->kind != SL_SHAPE_OTHER)
        g_string_append_printf(l, "%sS%d.%d (%s)", l->len ? ", " : "", op->ref.slide + 1, i + 1, shape_word(op->it->s->shapes[i]));
    fail("%s is a whole slide; name a shape: %s", op->at, l->len ? l->str : "it has none, use add_text");
    g_string_free(l, TRUE);
    return FALSE;
  }
  return TRUE;
}

static void renew(Batch *b, Op *op) {
  own(op->it);
  if (op->ref.n) ref_shape(b->p, op->it->s, &op->ref, &op->top, &op->sh, NULL);
}

static void set_notes(Batch *b, Item *it, const char *at, const char *text) {
  SlSlide *s = own(it);
  log_change(b, at, s->notes, text);
  g_free(s->notes);
  char *t = g_strchomp(g_strdup(text));
  s->notes = *t ? t : NULL;
  if (!*t) g_free(t);
  s->notes_dirty = TRUE;
  Touch tt = {it, NULL, -1, -1, 0, 0, 0, TRUE, NULL};
  g_array_append_val(b->touched, tt);
}

static const char *const text_names[] = {"text", "value", "content", "new", "with", "replace", NULL};

static int norm_eq(const char *a, const char *b);

static gboolean relay(Batch *b, Op *op, SmModel *m, const SmParts *parts, GError **error) {
  gboolean ok = sl_smart_apply(b->p, op->it->s, op->top, m, parts);
  sm_model_unref(m);
  return ok || fail("so many nodes do not fit this layout: use fewer, or another layout");
}

static SmModel *edit_model(Batch *b, Op *op) {
  renew(b, op);
  return sm_model_copy(dia(b->p, op->it->s, op->top));
}

static void fmt_node(Batch *b, const SlSlide *s, const SlShape *sh, SmModel *m, int n, int from, int to, const Fmt *f) {
  char v[32];
  if (f->bold >= 0) sm_format(m, n, from, to, "b", f->bold ? "1" : "0");
  if (f->italic >= 0) sm_format(m, n, from, to, "i", f->italic ? "1" : "0");
  if (f->underline >= 0) sm_format(m, n, from, to, "u", f->underline ? "sng" : "none");
  if (f->has_color) {
    g_snprintf(v, sizeof v, "%02X%02X%02X", (int)(f->color.r * 255 + .5), (int)(f->color.g * 255 + .5), (int)(f->color.b * 255 + .5));
    sm_format(m, n, from, to, "color", v);
  }
  if (f->size > 0 || f->dsize) {
    int para, c = sl_smart_child(b->p, s, sh, n, &para);
    const SlText *t = c >= 0 ? sh->children[c]->text : NULL;
    double now = t && para < t->n_paras && t->paras[para].n_runs ? t->paras[para].runs[0].size : 18;
    g_snprintf(v, sizeof v, "%d", (int)(CLAMP(f->size > 0 ? f->size : now + f->dsize, 1, 400) * 100 + .5));
    sm_format(m, n, from, to, "sz", v);
    const SmKid *k = c >= 0 ? sl_smart_kid(b->p, s, sh, c) : NULL;
    const char *name = k ? sl_smart_pres_name(sh, k, NULL) : NULL;
    if (name && k->assoc >= 0) { char *id = g_strdup(m->p[k->assoc].id); sm_set_pres_attr(m, id, name, "custT", "1"); g_free(id); }
  }
  if (f->align >= 0) { static const char *const al[] = {"l", "ctr", "r", "just"}; sm_set_align(m, n, al[f->align]); }
}

static int fmt_nodes(Batch *b, Item *it, SlShape *sh, const char *id, const Fmt *f, const char *fill_xml) {
  SmModel *m = sm_model_copy(dia(b->p, it->s, sh));
  GArray *l = sm_outline(m);
  int n = 0, only = id ? sm_find(m, id) : -1;
  for (guint i = 0; i < l->len; i++) {
    int node = g_array_index(l, SmLine, i).node, para;
    if (id && node != only) continue;
    fmt_node(b, it->s, sh, m, node, 0, -1, f);
    int c = fill_xml ? sl_smart_child(b->p, it->s, sh, node, &para) : -1;
    const SmKid *k = c >= 0 ? sl_smart_kid(b->p, it->s, sh, c) : NULL;
    const char *name = k && (id || sh->children[c]->fill.type != SL_FILL_NONE) ? sl_smart_pres_name(sh, k, NULL) : NULL;
    if (name && k->assoc >= 0) { char *a = g_strdup(m->p[k->assoc].id); sm_set_pres_fill(m, a, name, fill_xml); g_free(a); }
    touch_node(b, it, sh, m->p[node].id);
    n++;
  }
  g_array_unref(l);
  if (!sl_smart_apply(b->p, it->s, sh, m, NULL)) n = 0;
  sm_model_unref(m);
  return n;
}

static gboolean format_nodes(Batch *b, Op *op, const Fmt *f, const SlColor *fill, gboolean none, gboolean line, GError **error) {
  if (line || f->strike >= 0 || f->font || f->bullets >= 0 || f->level >= 0 || f->valign >= 0)
    return fail("%s is a diagram: only bold, italic, underline, size, color, align and fill can be set (colours of the whole diagram: set_diagram)", op->at);
  renew(b, op);
  char *xml = !fill ? NULL : none ? g_strdup("<a:noFill/>") : g_strdup_printf("<a:solidFill><a:srgbClr val=\"%02X%02X%02X\"/></a:solidFill>", (int)(fill->r * 255 + .5), (int)(fill->g * 255 + .5), (int)(fill->b * 255 + .5));
  int n = fmt_nodes(b, op->it, op->top, op->node, f, xml);
  g_free(xml);
  if (!n) return fail("%s has no nodes to format", op->at);
  GString *after = g_string_new(NULL);
  char *w = fmt_words(f), *h = fill ? hex_of(*fill) : NULL;
  g_string_append(after, w);
  if (fill) g_string_append_printf(after, "%s%s %s", after->len ? ", " : "", _("заливка"), none ? _("нет") : h);
  SmModel *m = dia(b->p, op->it->s, op->top);
  char *what = op->node ? sm_text(m, sm_find(m, op->node)) : g_strdup(op->top->name);
  log_change(b, op->at, what, after->str);
  g_free(what);
  g_free(w);
  g_free(h);
  g_string_free(after, TRUE);
  return TRUE;
}

static char *node_text_in(const char *t) {
  char *x = g_strstrip(swap(t, BREAK, "\n")), *y = swap(x, "\n", "\v");
  g_free(x);
  return y;
}

static gboolean set_node(Batch *b, Op *op, const char *t, GError **error) {
  SmModel *m = edit_model(b, op);
  int n = sm_find(m, op->node);
  char *was = sm_text(m, n), *now = node_text_in(t);
  sm_set_text(m, n, now);
  Fmt f;
  gboolean ok = parse_fmt(op->o, &f, error);
  if (ok && f.any) fmt_node(b, op->it->s, op->top, m, n, 0, -1, &f);
  fmt_clear(&f);
  if (ok) ok = relay(b, op, m, NULL, error);
  else sm_model_unref(m);
  if (ok) { log_change(b, op->at, was, now); touch_node(b, op->it, op->top, op->node); }
  g_free(was);
  g_free(now);
  return ok;
}

static GArray *parse_outline(const char *s, const Ref *ref, const GArray *old) {
  GArray *a = g_array_new(FALSE, TRUE, sizeof(SmLine));
  g_array_set_clear_func(a, sm_line_clear);
  char **l = g_strsplit(s, "\n", -1);
  int ind[32], top = 0;
  gboolean *used = g_new0(gboolean, old ? old->len + 1 : 1);
  for (int i = 0; l[i] && a->len < 3000; i++) {
    char *p = g_strchomp(l[i]);
    int sp = 0;
    for (; *p == ' ' || *p == '\t'; p++) sp += *p == '\t' ? 4 : 1;
    if (!*p) continue;
    static const char *const marks[] = {"- ", "* ", "• ", "– ", "— ", "· ", "▪ ", "◦ ", "‣ "};
    for (guint k = 0; k < G_N_ELEMENTS(marks); k++) if (g_str_has_prefix(p, marks[k])) { p += strlen(marks[k]); break; }
    while (*p == ' ') p++;
    SmLine q = {-1, 0, NULL, FALSE};
    int x, y, z, len = 0;
    if (sscanf(p, "S%d.%d.%d%n", &x, &y, &z, &len) == 3 && len && (p[len] == ':' || p[len] == ' ')) {
      if (old && x == ref->slide + 1 && y == ref->path[0] && z >= 1 && z <= (int)old->len && !used[z - 1]) { q.node = g_array_index(old, SmLine, z - 1).node; used[z - 1] = TRUE; }
      p += len + (p[len] == ':');
      while (*p == ' ') p++;
    }
    if (!g_ascii_strncasecmp(p, "(assistant)", 11)) { q.asst = TRUE; p += 11; if (*p == ':') p++; while (*p == ' ') p++; }
    if (!strcmp(p, "(empty)")) p = "";
    while (top && sp <= ind[top - 1]) top--;
    q.level = top;
    if (top < 32) ind[top++] = sp;
    q.text = swap(p, BREAK, "\v");
    g_array_append_val(a, q);
  }
  g_strfreev(l);
  for (int pass = 0; old && pass < 2; pass++)
    for (guint i = 0, next = 0; i < a->len; i++) {
      SmLine *q = &g_array_index(a, SmLine, i);
      if (q->node >= 0) continue;
      for (guint k = pass ? next : 0; k < old->len; k++) {
        if (used[k] || (!pass && strcmp(g_array_index(old, SmLine, k).text, q->text))) continue;
        q->node = g_array_index(old, SmLine, k).node;
        used[k] = TRUE;
        next = k + 1;
        break;
      }
    }
  g_free(used);
  return a;
}

static char *outline_words(const SmModel *m) {
  GArray *l = sm_outline(m);
  GString *o = g_string_new(NULL);
  for (guint i = 0; i < l->len && o->len < 1000; i++) g_string_append_printf(o, "%s%s", i ? " / " : "", g_array_index(l, SmLine, i).text);
  g_array_unref(l);
  return g_string_free(o, FALSE);
}

static gboolean set_outline(Batch *b, Op *op, const char *t, GError **error) {
  const SlSlide *org = slide_at(b->sl, op->ref.slide);
  SmModel *now = dia(b->p, op->it->s, op->top), *first = op->ref.path[0] <= org->n_shapes ? dia(b->p, org, org->shapes[op->ref.path[0] - 1]) : NULL;
  GArray *old = sm_outline(first ? first : now);
  for (guint i = 0; first && i < old->len; i++) { SmLine *q = &g_array_index(old, SmLine, i); q->node = sm_find(now, first->p[q->node].id); }
  GArray *l = parse_outline(t, &op->ref, old);
  g_array_unref(old);
  if (!l->len) { g_array_unref(l); return fail("the outline is empty: pass one line per node, or delete the diagram %s", op->at); }
  SmModel *m = edit_model(b, op);
  char *was = outline_words(m);
  sm_set_outline(m, l);
  g_array_unref(l);
  char *is = outline_words(m);
  gboolean ok = relay(b, op, m, NULL, error);
  if (ok) { log_change(b, op->at, was, is); touch(b, op->it, op->top, -1, -1, -2, 0, 0); }
  g_free(was);
  g_free(is);
  return ok;
}

static gboolean delete_node(Batch *b, Op *op, GError **error) {
  SmModel *m = edit_model(b, op);
  int n = sm_find(m, op->node);
  char *was = sm_text(m, n);
  sm_delete(m, n, TRUE);
  gboolean ok = sm_count(m) > 0;
  if (ok) ok = relay(b, op, m, NULL, error);
  else { sm_model_unref(m); fail("without %s and what is below it nothing is left: delete the diagram S%d.%d instead", op->at, op->ref.slide + 1, op->ref.path[0]); }
  if (ok) { log_change(b, op->at, was, ""); touch(b, op->it, op->top, -1, -1, -2, 0, 0); }
  g_free(was);
  return ok;
}

static gboolean do_add_node(Batch *b, Op *op, GError **error) {
  if (!dia(b->p, op->it->s, op->top)) return fail("%s is a %s, not a diagram", op->at, shape_word(op->sh));
  static const char *const names[] = {"after", "before", "above", "below", "assistant"};
  const char *w = od_js_str(op->o, "where", op->node ? "after" : "below");
  int where = -1;
  for (int i = 0; i < 5; i++) if (!g_ascii_strcasecmp(w, names[i])) where = i;
  if (!g_ascii_strcasecmp(w, "child") || !g_ascii_strcasecmp(w, "under")) where = SM_BELOW;
  if (!g_ascii_strcasecmp(w, "parent")) where = SM_ABOVE;
  if (where < 0) return fail("\"where\" must be after, before, below, above or assistant");
  char *t = op_text(op->o, text_names);
  if (!t) return fail("\"text\" is missing: the text of the new node");
  SmModel *m = edit_model(b, op);
  char *x = node_text_in(t);
  int n = sm_add(m, op->node ? sm_find(m, op->node) : m->doc, where, x);
  char *id = n >= 0 ? g_strdup(m->p[n].id) : NULL;
  gboolean ok = relay(b, op, m, NULL, error);
  if (ok) { log_change(b, op->at, "", x); touch_node(b, op->it, op->top, id); }
  g_free(id);
  g_free(x);
  g_free(t);
  return ok;
}

static const char *const color_keys[] = {"accent1", "accent2", "accent3", "accent4", "accent5", "accent6", "colorful", "transition", "shades", "outline"};

static gboolean look_of(JsonObject *o, const SmBuiltin **l, const SmColors **c, GError **error) {
  const char *w = od_js_str(o, "layout", NULL), *k = od_js_str(o, "colors", NULL);
  if (!k) k = od_js_str(o, "color", NULL);
  *l = NULL;
  *c = NULL;
  for (int i = 0; w && i < sm_n_builtins; i++) if (norm_eq(sm_builtins[i].key, w)) *l = &sm_builtins[i];
  if (w && !*l) {
    GString *s = g_string_new(NULL);
    for (int i = 0; i < sm_n_builtins; i++) g_string_append_printf(s, "%s%s", i ? ", " : "", sm_builtins[i].key);
    fail("unknown layout \"%.40s\"; layouts: %s", w, s->str);
    g_string_free(s, TRUE);
    return FALSE;
  }
  for (int i = 0; k && i < MIN(sm_n_colors, (int)G_N_ELEMENTS(color_keys)); i++) if (norm_eq(color_keys[i], k)) *c = &sm_colors[i];
  if (k && !*c) return fail("unknown colors \"%.40s\": use accent1 to accent6, colorful, transition, shades or outline; one node is painted with format and \"fill\"", k);
  return TRUE;
}

static gboolean do_set_diagram(Batch *b, Op *op, GError **error) {
  const SmBuiltin *l;
  const SmColors *c;
  if (!dia(b->p, op->it->s, op->top)) return fail("%s is a %s, not a diagram", op->at, shape_word(op->sh));
  if (!look_of(op->o, &l, &c, error)) return FALSE;
  if (!l && !c) return fail("nothing to change: set \"layout\" or \"colors\"");
  SmModel *m = edit_model(b, op);
  char *was = g_strdup(layout_key(b->p, op->it->s, op->top)), *x = l ? sm_builtin_layout(l) : NULL, *y = c ? sm_colors_xml(c) : NULL;
  SmParts parts = {.layout = x ? g_bytes_new_take(x, strlen(x)) : NULL, .colors = y ? g_bytes_new_take(y, strlen(y)) : NULL};
  if (l) sm_clear_pres(m, TRUE);
  sm_describe(m, l, c);
  gboolean ok = relay(b, op, m, &parts, error);
  if (ok) {
    const SmBuiltin *w = sm_builtin(was);
    char *d = g_strdup_printf("%s%s%s", l ? _(l->label) : "", l && c ? ", " : "", c ? _(c->label) : "");
    log_change(b, op->at, l ? w ? _(w->label) : was : op->top->name, d);
    touch(b, op->it, op->top, -1, -1, -2, 0, 0);
    g_free(d);
  }
  if (parts.layout) g_bytes_unref(parts.layout);
  if (parts.colors) g_bytes_unref(parts.colors);
  g_free(was);
  return ok;
}

static gboolean do_set_text(Batch *b, Op *op, GError **error) {
  char *t = op_text(op->o, text_names);
  if (!t) return fail("\"text\" is missing: the new text, one line per paragraph");
  gboolean ok = FALSE;
  if (op->ref.notes) { set_notes(b, op->it, op->at, t); g_free(t); return TRUE; }
  if (op->sh->table && op->ref.r < 0) { fail("%s is a table; name a cell like \"%s.R1C2\"", op->at, op->at); goto out; }
  if (dia(b->p, op->it->s, op->top)) { ok = op->node ? set_node(b, op, t, error) : set_outline(b, op, t, error); goto out; }
  if (!locked_top(op->it->s, &op->ref, error) || !editable_text(op->sh, op->at, error)) goto out;
  Fmt f;
  if (!parse_fmt(op->o, &f, error)) { fmt_clear(&f); goto out; }
  renew(b, op);
  SlText *tx;
  if (op->ref.r >= 0) {
    SlCell *c = &op->sh->table->cells[op->ref.r * op->sh->table->cols + op->ref.c];
    if (c->merged) { fail("%s is covered by a merged cell", op->at); fmt_clear(&f); goto out; }
    if (!c->text) c->text = sl_text_new();
    tx = c->text;
  } else tx = make_text(b, op->sh);
  char *was = sl_text_plain(tx);
  set_text(b, op->it->s, op->sh, tx, t);
  if (f.any) fmt_text(b, op->it->s, op->sh, tx, &f);
  fmt_clear(&f);
  mark_dirty(b, op->top, op->sh, op->ref.r, op->ref.c, SL_DIRTY_TEXT);
  char *now = sl_text_plain(tx);
  log_change(b, op->at, was, now);
  g_free(was);
  g_free(now);
  touch(b, op->it, op->sh, op->ref.r, op->ref.c, -1, 0, -1);
  ok = TRUE;
out:
  g_free(t);
  return ok;
}

static gboolean do_set_title(Batch *b, Op *op, GError **error) {
  SlSlide *s = op->it->s;
  for (int i = 0; i < s->n_shapes; i++) {
    if (!is_title(s->shapes[i]) || s->shapes[i]->kind != SL_SHAPE_SP) continue;
    op->ref.n = 1;
    op->ref.path[0] = i + 1;
    op->ref.r = -1;
    op->ref.notes = FALSE;
    g_free(op->at);
    op->at = ref_name(&op->ref);
    ref_shape(b->p, s, &op->ref, &op->top, &op->sh, NULL);
    return do_set_text(b, op, error);
  }
  return fail("S%d has no title placeholder: use set_text on one of its shapes, or add_text", op->ref.slide + 1);
}

typedef struct { Batch *b; Item *it; const char *find, *with; int count; const Fmt *fmt; GError *err; } Repl;

static gboolean repl_nodes(Repl *r, const Ref *ref, SlShape *sh) {
  Batch *b = r->b;
  SlSlide *s = r->it->s;
  SmModel *m = sm_model_copy(dia(b->p, s, sh));
  GArray *l = sm_outline(m);
  int n = 0;
  int only = ref->n == 2 ? dia_node(b->p, s, ref, NULL) : -1;
  for (guint i = 0; i < l->len; i++) {
    int node = g_array_index(l, SmLine, i).node, from = 0, x, y, hits = 0;
    if (ref->n == 2 && node != only) continue;
    const char *t = g_array_index(l, SmLine, i).text;
    GString *o = g_string_new(NULL);
    while (find_text(t, r->find, from, &x, &y)) {
      if (r->with) { g_string_append_len(o, t + from, x - from); g_string_append(o, r->with); }
      else fmt_node(b, s, sh, m, node, x, y, r->fmt);
      from = y;
      hits++;
    }
    if (hits) {
      Ref q = *ref;
      q.n = 2;
      q.path[1] = i + 1;
      char *at = ref_name(&q);
      if (r->with) {
        g_string_append(o, t + from);
        char *now = swap(o->str, "\n", "\v");
        sm_set_text(m, node, now);
        log_change(b, at, t, now);
        g_free(now);
      } else { char *w = fmt_words(r->fmt); log_change(b, at, r->find, w); g_free(w); }
      g_free(at);
      touch_node(b, r->it, sh, m->p[node].id);
    }
    g_string_free(o, TRUE);
    n += hits;
  }
  g_array_unref(l);
  if (n && sl_smart_apply(b->p, s, sh, m, NULL)) r->count += n;
  sm_model_unref(m);
  return TRUE;
}

static gboolean repl_cb(SlPres *p, SlSlide *s, const Ref *ref, SlShape *top, SlShape *owner, SlText **slot, gpointer data) {
  Repl *r = data;
  if (!slot) return repl_nodes(r, ref, owner);
  SlText *t = *slot;
  if (!t || top->locked || owner->locked || owner->is_line) return TRUE;
  int changed = 0;
  for (int i = 0; i < t->n_paras; i++) {
    int from = 0, a, z;
    char *was = NULL, *now = para_text(&t->paras[i]);
    while (find_text(now, r->find, from, &a, &z)) {
      if (!was) was = g_strdup(now);
      int len = z - a;
      if (r->with) {
        if (!sl_para_replace(&t->paras[i], a, z, r->with)) { from = z; continue; }
        len = 0;
        for (const char *c = r->with; *c; c++) len += *c == '\n' ? (int)strlen(BREAK) : 1;
        g_free(now);
        now = para_text(&t->paras[i]);
      } else {
        int k0 = run_split(&t->paras[i], a), k1 = run_split(&t->paras[i], z);
        for (int k = k0; k < k1; k++) fmt_run(r->fmt, &t->paras[i].runs[k]);
      }
      touch(r->b, r->it, owner, ref->r, ref->c, i, a, len);
      from = a + len;
      r->count++;
      changed++;
      if (r->count > 5000) break;
    }
    if (was && changed) {
      char *at = ref_name(ref);
      if (r->with) log_change(r->b, at, was, now);
      else { char *w = fmt_words(r->fmt); log_change(r->b, at, r->find, w); g_free(w); }
      g_free(at);
    }
    g_free(was);
    g_free(now);
  }
  if (changed) mark_dirty(r->b, top, owner, ref->r, ref->c, SL_DIRTY_TEXT);
  return TRUE;
}

static gboolean find_apply(Batch *b, Op *op, const char *find, const char *with, const Fmt *fmt, GError **error) {
  Repl r = {.b = b, .find = find, .with = with, .fmt = fmt};
  int from = 0, to = b->items->len - 1;
  if (op->it) from = to = op->ref.slide;
  for (int i = from; i <= to; i++) {
    Item *it = r.it = b->items->pdata[i];
    if (!g_ptr_array_find(b->order, it, NULL)) continue;
    if (!op->ref.notes) {
      Search probe = {g_string_new(NULL), find, 0};
      walk_slide(b->p, it->s, i, search_text, &probe);
      g_string_free(probe.o, TRUE);
      if (probe.hits) {
        own(it);
        if (op->ref.n) {
          ref_shape(b->p, it->s, &op->ref, &op->top, &op->sh, NULL);
          if (op->ref.r >= 0) repl_cb(b->p, it->s, &op->ref, op->top, op->sh, &op->sh->table->cells[op->ref.r * op->sh->table->cols + op->ref.c].text, &r);
          else { Ref w = op->ref; walk_shape(b->p, it->s, &w, op->top, op->sh, repl_cb, &r); }
        } else walk_slide(b->p, it->s, i, repl_cb, &r);
      }
    }
    if (with && it->s->notes && (op->ref.notes || !op->ref.n)) {
      int a, z, at = 0, n = 0;
      GString *o = g_string_new(NULL);
      while (find_text(it->s->notes, find, at, &a, &z)) {
        g_string_append_len(o, it->s->notes + at, a - at);
        g_string_append(o, with);
        at = z;
        n++;
      }
      g_string_append(o, it->s->notes + at);
      if (n) {
        char *name = g_strdup_printf("S%d.notes", i + 1);
        set_notes(b, it, name, o->str);
        g_free(name);
        r.count += n;
      }
      g_string_free(o, TRUE);
    }
  }
  if (r.count) return TRUE;
  char *q = shorten(find, 60);
  if (op->sh && (op->top->locked || op->sh->locked) && !dia(b->p, op->it->s, op->top)) fail("%s is a %s whose text cannot be changed here", op->at, shape_word(op->sh));
  else if (op->sh && op->ref.r < 0 && op->sh->text) {
    char *t = sl_text_plain(op->sh->text), *s = shorten(t, 200);
    fail("\"%s\" is not in %s; its text is: %s", q, op->at, s);
    g_free(t);
    g_free(s);
  } else if (op->it) fail("\"%s\" is not in %s: read it first and copy the words exactly", q, op->at);
  else fail("\"%s\" is not in the presentation: search for it first", q);
  g_free(q);
  return FALSE;
}

static gboolean do_replace(Batch *b, Op *op, GError **error) {
  char *find = op_text(op->o, NAMES("find", "old", "search", "from"));
  if (!find || !*find) { g_free(find); return fail("\"find\" is missing: the words to replace"); }
  char *with = op_text(op->o, NAMES("text", "with", "new", "replace", "to", "value"));
  gboolean ok = with ? find_apply(b, op, find, with, NULL, error) : fail("\"text\" is missing: what to put instead of \"find\" (\"\" deletes it)");
  g_free(find);
  g_free(with);
  return ok;
}

typedef struct { Batch *b; Item *it; const Fmt *f; int n; } FmtAll;

static gboolean fmt_cb(SlPres *p, SlSlide *s, const Ref *ref, SlShape *top, SlShape *owner, SlText **slot, gpointer data) {
  FmtAll *a = data;
  if (!slot) {
    if (ref->n < 2 && a->f->any_run) a->n += fmt_nodes(a->b, a->it, owner, NULL, a->f, NULL);
    return TRUE;
  }
  if (!*slot || top->locked || owner->locked || owner->is_line) return TRUE;
  fmt_text(a->b, a->it->s, owner, *slot, a->f);
  mark_dirty(a->b, top, owner, ref->r, ref->c, SL_DIRTY_TEXT);
  touch(a->b, a->it, owner, ref->r, ref->c, -1, 0, -1);
  a->n++;
  return TRUE;
}

static void fill_one(SlShape *sh, SlCell *cell, const SlColor *c) {
  SlFill *f = cell ? &cell->fill : &sh->fill;
  if (c) sl_fill_solid(f, *c);
  else sl_fill_clear(f);
  if (cell) { cell->own_fill = TRUE; cell->dirty |= SL_DIRTY_FILL; sh->dirty |= SL_DIRTY_TABLE; }
  else sh->dirty |= SL_DIRTY_FILL;
}

static gboolean do_format(Batch *b, Op *op, GError **error) {
  Fmt f;
  SlColor fill = {0}, line = {0};
  gboolean ok = FALSE, fill_none = FALSE, line_none = FALSE, has_fill = has(op->o, "fill"), has_line = has(op->o, "line");
  gboolean line_color = has_line;
  int dash = -1;
  if (has(op->o, "line_dash") || has(op->o, "dash")) {
    const char *d = od_js_str(op->o, has(op->o, "line_dash") ? "line_dash" : "dash", "");
    static const char *const dn[] = {"solid", "dash", "dot", "dash_dot", "long_dash"};
    for (int i = 0; i < 5; i++) if (norm_eq(dn[i], d) || (i == 2 && norm_eq("dotted", d)) || (i == 1 && norm_eq("dashed", d))) dash = i;
    if (dash < 0) return fail("\"line_dash\" must be solid, dash, dot, dash_dot or long_dash");
    has_line = TRUE;
  }
  if (has(op->o, "line_width")) has_line = TRUE;
  char *find = op_text(op->o, NAMES("find"));
  if (!parse_fmt(op->o, &f, error) || (has_fill && !parse_color(op->o, "fill", &fill, &fill_none, error)) ||
      (line_color && !parse_color(op->o, "line", &line, &line_none, error))) goto out;
  if (!f.any && !has_fill && !has_line) {
    fail("nothing to format: set bold, italic, underline, strike, size, color, font, align, valign, bullets, level, line_spacing, space_before, space_after, fill, line, line_width or line_dash");
    goto out;
  }
  if (op->ref.notes) { fail("speaker notes have no formatting"); goto out; }
  if (find && *find) {
    if (!f.any_run) { fail("\"find\" works with bold, italic, underline, strike, size, color and font only"); goto out; }
    ok = find_apply(b, op, find, NULL, &f, error);
    goto out;
  }
  if (!op->it) { fail("\"at\" is missing: pass an anchor like \"S3.2\""); goto out; }
  if ((has_fill || has_line) && !op->sh) { fail("fill and line need a shape, like \"S%d.2\"; use set_background for the slide", op->ref.slide + 1); goto out; }
  if (op->top && dia(b->p, op->it->s, op->top)) { ok = format_nodes(b, op, &f, has_fill ? &fill : NULL, fill_none, has_line, error); goto out; }
  if (!locked_top(op->it->s, &op->ref, error)) goto out;
  if ((has_fill || has_line) && (op->sh->locked || (op->sh->kind != SL_SHAPE_SP && op->sh->kind != SL_SHAPE_PIC && !op->sh->table))) {
    fail("%s is a %s: its fill and outline cannot be changed here", op->at, shape_word(op->sh));
    goto out;
  }
  renew(b, op);
  FmtAll a = {b, op->it, &f, 0};
  if (f.any) {
    if (op->sh && op->ref.r >= 0) fmt_cb(b->p, op->it->s, &op->ref, op->top, op->sh, &op->sh->table->cells[op->ref.r * op->sh->table->cols + op->ref.c].text, &a);
    else if (op->sh) { Ref w = op->ref; walk_shape(b->p, op->it->s, &w, op->top, op->sh, fmt_cb, &a); }
    else walk_slide(b->p, op->it->s, op->ref.slide, fmt_cb, &a);
    if (!a.n) { fail("%s has no text to format", op->at); goto out; }
  }
  char *w = fmt_words(&f);
  GString *after = g_string_new(w);
  g_free(w);
  if (has_fill) {
    if (op->sh->table) {
      for (int i = 0; i < op->sh->table->rows * op->sh->table->cols; i++)
        if (op->ref.r < 0 || i == op->ref.r * op->sh->table->cols + op->ref.c) fill_one(op->sh, &op->sh->table->cells[i], fill_none ? NULL : &fill);
    } else if (op->sh->is_line) {
      has_line = TRUE;
      line = fill;
      line_none = fill_none;
      line_color = TRUE;
    } else fill_one(op->sh, NULL, fill_none ? NULL : &fill);
    char *h = hex_of(fill);
    g_string_append_printf(after, "%s%s %s", after->len ? ", " : "", _("заливка"), fill_none ? _("нет") : h);
    g_free(h);
  }
  if (has_line && !op->sh->table) {
    SlLine *l = &op->sh->line;
    if (line_none) sl_fill_clear(&l->fill);
    else if (line_color) sl_fill_solid(&l->fill, line);
    else if (l->fill.type == SL_FILL_NONE || l->width <= 0) sl_fill_solid(&l->fill, sl_rgb(0x5f6368));
    double lw = od_js_num(op->o, "line_width", 0);
    if (lw > 0 && lw <= 100) l->width = lw;
    else if (l->width <= 0) l->width = 1;
    if (dash >= 0) l->dash = dash;
    op->sh->dirty |= SL_DIRTY_LINE;
    char *h = l->fill.type == SL_FILL_SOLID ? hex_of(l->fill.color) : g_strdup("");
    static const char *const dw[] = {N_("сплошной"), N_("пунктир"), N_("точки"), N_("штрихпунктир"), N_("длинный пунктир")};
    if (line_none) g_string_append_printf(after, "%s%s %s", after->len ? ", " : "", _("контур"), _("нет"));
    else g_string_append_printf(after, "%s%s %s %g %s, %s", after->len ? ", " : "", _("контур"), h, l->width, _("пт"), _(dw[CLAMP(l->dash, 0, 4)]));
    g_free(h);
  }
  if ((has_fill || has_line) && !f.any) touch(b, op->it, op->sh, op->ref.r, op->ref.c, -2, 0, 0);
  char *what = op->sh && op->sh->text ? sl_text_plain(op->sh->text) : g_strdup(op->sh ? op->sh->name : "");
  log_change(b, op->at, what, after->str);
  g_free(what);
  g_string_free(after, TRUE);
  ok = TRUE;
out:
  g_free(find);
  fmt_clear(&f);
  return ok;
}

static gboolean parse_after(Batch *b, JsonObject *o, Item **after, gboolean *given, GError **error) {
  *given = TRUE;
  gboolean before = FALSE;
  const char *n = has(o, "after") ? "after" : has(o, "before") ? "before" : has(o, "at") ? "at" : NULL;
  if (!n) { *given = FALSE; *after = b->order->len ? b->order->pdata[b->order->len - 1] : NULL; return TRUE; }
  before = *n == 'b';
  char *t = od_js_text(o, n);
  if (t && (!g_ascii_strcasecmp(t, "start") || !g_ascii_strcasecmp(t, "S0") || !strcmp(t, "0") || !g_ascii_strcasecmp(t, "beginning"))) { *after = NULL; g_free(t); return TRUE; }
  if (t && !g_ascii_strcasecmp(t, "end")) { *after = b->order->len ? b->order->pdata[b->order->len - 1] : NULL; g_free(t); return TRUE; }
  Ref ref;
  gboolean ok = parse_ref(t, b->items->len, &ref, error);
  g_free(t);
  if (!ok) return FALSE;
  Item *it = b->items->pdata[ref.slide];
  guint i;
  if (!g_ptr_array_find(b->order, it, &i)) return fail("S%d was deleted by an earlier operation", ref.slide + 1);
  *after = before ? (i ? b->order->pdata[i - 1] : NULL) : it;
  return TRUE;
}

static void insert_item(Batch *b, Item *it, Item *after) {
  guint i = 0;
  if (after && g_ptr_array_find(b->order, after, &i)) i++;
  while (i < b->order->len && ((Item *)b->order->pdata[i])->orig < 0 && ((Item *)b->order->pdata[i])->after == after) i++;
  it->after = after;
  g_ptr_array_insert(b->order, i, it);
}

static int norm_eq(const char *a, const char *b) {
  while (*a || *b) {
    while (*a && strchr(" _-", *a)) a++;
    while (*b && strchr(" _-", *b)) b++;
    gunichar x = *a ? g_unichar_tolower(g_utf8_get_char(a)) : 0, y = *b ? g_unichar_tolower(g_utf8_get_char(b)) : 0;
    if (x != y) return FALSE;
    if (*a) a = g_utf8_next_char(a);
    if (*b) b = g_utf8_next_char(b);
  }
  return TRUE;
}

static const struct { const char *name, *type; } layout_types[] = {
  {"Title Slide", "title"}, {"Title", "title"}, {"Cover", "title"}, {"Title and Content", "obj"}, {"Content", "obj"}, {"Bullets", "obj"},
  {"Title and Body", "obj"}, {"Section Header", "secHead"}, {"Section", "secHead"}, {"Two Content", "twoObj"}, {"Two Columns", "twoObj"},
  {"Comparison", "twoTxTwoObj"}, {"Title Only", "titleOnly"}, {"Blank", "blank"}, {"Content with Caption", "objTx"}, {"Picture with Caption", "picTx"},
};

static const char *layout_of_type(SlPres *p, const char *type) {
  for (int i = 0; i < sl_pptx_n_layouts(p); i++) {
    const char *part, *t;
    sl_pptx_layout(p, i, &part, NULL, &t);
    if (!strcmp(t, type)) return part;
  }
  return NULL;
}

static const char *pick_layout(SlPres *p, const char *want, GError **error) {
  for (int i = 0; i < sl_pptx_n_layouts(p); i++) {
    const char *part, *name, *type;
    sl_pptx_layout(p, i, &part, &name, &type);
    if (norm_eq(name, want) || norm_eq(type, want)) return part;
  }
  for (guint i = 0; i < G_N_ELEMENTS(layout_types); i++)
    if (norm_eq(layout_types[i].name, want)) {
      const char *part = layout_of_type(p, layout_types[i].type);
      if (part) return part;
    }
  GString *l = g_string_new(NULL);
  for (int i = 0; i < MIN(sl_pptx_n_layouts(p), 20); i++) {
    const char *name;
    sl_pptx_layout(p, i, NULL, &name, NULL);
    g_string_append_printf(l, "%s\"%s\"", i ? ", " : "", name);
  }
  fail("no layout \"%.40s\"; layouts: %s", want, l->str);
  g_string_free(l, TRUE);
  return NULL;
}

static SlShape *find_ph_shape(SlSlide *s, gboolean title, int nth) {
  for (int i = 0; i < s->n_shapes; i++) {
    SlShape *sh = s->shapes[i];
    gboolean body = sh->ph == SL_PH_BODY || sh->ph == SL_PH_OBJ || sh->ph == SL_PH_SUBTITLE;
    if (sh->kind == SL_SHAPE_SP && (title ? is_title(sh) : body) && nth-- == 0) return sh;
  }
  return NULL;
}

static double free_y(Batch *b, const SlSlide *s, double x, double w, double h, double start) {
  double H = b->p->height;
  for (double y = start; y + h <= H * .96; y += 8) {
    gboolean ok = TRUE;
    for (int i = 0; i < s->n_shapes && ok; i++) {
      const SlShape *q = s->shapes[i];
      double qh = q->h;
      if (q->hidden || g_hash_table_contains(b->dead, q)) continue;
      if (q->kind == SL_SHAPE_SP && !has_text(q->text) && q->fill.type == SL_FILL_NONE && q->line.fill.type == SL_FILL_NONE) continue;
      if (q->text && has_text(q->text) && q->fill.type == SL_FILL_NONE && q->text->anchor == SL_ANCHOR_TOP) qh = MIN(qh, sl_text_height(b->p, q->text, q->w));
      ok = x >= q->x + q->w || x + w <= q->x || y >= q->y + qh || y + h <= q->y;
    }
    if (ok) return y;
  }
  return MAX(H * .94 - h, H * .04);
}

static SlShape *new_text_box(Batch *b, SlSlide *s, const char *text, const Fmt *f, JsonObject *o) {
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  sh->prst = g_strdup("rect");
  sh->name = g_strdup(_("Текст"));
  double W = b->p->width, H = b->p->height;
  SlText *t = sh->text = sl_text_new();
  t->autofit = SL_AUTOFIT_RESIZE;
  sl_pptx_init_run(b->p, sl_para_add_run(sl_text_add_para(t), ""));
  set_text(b, s, sh, t, text);
  if (f) fmt_text(b, s, sh, t, f);
  const SlShape *title = find_ph_shape(s, TRUE, 0);
  double left = title && title->w > W * .3 ? title->x : W * .07;
  sh->w = CLAMP(od_js_num(o, "w", od_js_num(o, "width", MIN(W * .86, W - 2 * left > W * .3 ? W - 2 * left : W * .86))), 10, W * 4);
  sh->h = od_js_num(o, "h", od_js_num(o, "height", 0));
  double need = sl_text_height(b->p, t, sh->w);
  sh->h = CLAMP(MAX(sh->h, need), 4, H * 4);
  if (has(o, "x") || has(o, "left")) left = CLAMP(od_js_num(o, "x", od_js_num(o, "left", left)), -W, 2 * W);
  sh->x = left;
  if (has(o, "y") || has(o, "top")) sh->y = CLAMP(od_js_num(o, "y", od_js_num(o, "top", 0)), -H, 2 * H);
  else {
    sh->y = free_y(b, s, sh->x, sh->w, sh->h, title ? title->y + title->h + 6 : H * .08);
  }
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_TEXT;
  sh->id = s->next_id++;
  return sh;
}

static gboolean do_add_slide(Batch *b, Op *op, GError **error) {
  Item *after;
  gboolean given;
  if (!parse_after(b, op->o, &after, &given, error)) return FALSE;
  if (b->order->len >= 2000) return fail("too many slides");
  char *title = op_text(op->o, NAMES("title")), *body = op_text(op->o, NAMES("body", "content", "bullets", "text", "subtitle")),
       *body2 = op_text(op->o, NAMES("body2", "right")), *notes = op_text(op->o, NAMES("notes"));
  const char *want = od_js_str(op->o, "layout", NULL), *part = NULL;
  gboolean ok = FALSE;
  if (want && *want) {
    if (!(part = pick_layout(b->p, want, error))) goto out;
  } else if (body2) part = layout_of_type(b->p, "twoObj");
  else if (!body && title) part = layout_of_type(b->p, "titleOnly");
  SlSlide *s = part ? sl_pptx_new_slide_with(b->p, part) : NULL;
  if (!s) s = sl_pptx_new_slide(b->p, after ? after->s : b->order->len ? ((Item *)b->order->pdata[0])->s : NULL);
  Item *it = item_new(b, s, -1);
  it->own = TRUE;
  const char *const texts[3] = {title, body, body2};
  for (int i = 0; i < 3; i++) {
    if (!texts[i] || !*texts[i]) continue;
    SlShape *sh = find_ph_shape(s, i == 0, i == 2);
    if (sh) {
      set_text(b, s, sh, make_text(b, sh), texts[i]);
      sh->dirty |= SL_DIRTY_TEXT;
    } else {
      Fmt f = {.bold = i == 0 ? 1 : -1, .italic = -1, .underline = -1, .strike = -1, .size = i == 0 ? 32 : 20, .align = -1, .bullets = -1, .level = -1, .valign = -1};
      JsonObject *none = json_object_new();
      sl_slide_add(s, new_text_box(b, s, texts[i], &f, none));
      json_object_unref(none);
    }
  }
  if (notes && *notes) { s->notes = g_strchomp(g_strdup(notes)); s->notes_dirty = TRUE; }
  insert_item(b, it, after);
  touch(b, it, NULL, -1, -1, -1, 0, -1);
  char *at = after && after->orig >= 0 ? g_strdup_printf("S%d", after->orig + 1) : g_strdup("S1");
  char *desc = g_strdup_printf("%s: %s%s%s", _("новый слайд"), title ? title : "", title && body ? " — " : "", body ? body : "");
  log_change(b, at, "", desc);
  g_free(desc);
  g_free(at);
  ok = TRUE;
out:
  g_free(title);
  g_free(body);
  g_free(body2);
  g_free(notes);
  return ok;
}

static gboolean do_duplicate(Batch *b, Op *op, GError **error) {
  if (b->order->len >= 2000) return fail("too many slides");
  Item *after = op->it;
  if (!g_ptr_array_find(b->order, after, NULL)) return fail("%s was deleted by an earlier operation", op->at);
  gboolean given;
  if (op->sh) {
    if (op->node) return fail("%s is a node of a diagram: use add_node", op->at);
    if (op->ref.n > 1) return fail("%s is inside a group; duplicate the group S%d.%d", op->at, op->ref.slide + 1, op->ref.path[0]);
    renew(b, op);
    SlShape *c = sl_shape_duplicate(op->top, op->it->s);
    c->x += 12;
    c->y += 12;
    c->id = op->it->s->next_id++;
    sl_slide_add(op->it->s, c);
    touch(b, op->it, c, -1, -1, -2, 0, 0);
    log_change(b, op->at, op->top->name, _("копия"));
    return TRUE;
  }
  if ((has(op->o, "after") || has(op->o, "before"))) {
    JsonObject *o = json_object_ref(op->o);
    gboolean ok = parse_after(b, o, &after, &given, error);
    json_object_unref(o);
    if (!ok) return FALSE;
  }
  Item *it = item_new(b, sl_slide_duplicate(op->it->s), -1);
  it->own = TRUE;
  insert_item(b, it, after);
  touch(b, it, NULL, -1, -1, -1, 0, -1);
  char *t = slide_title(op->it->s, 80, NULL);
  log_change(b, op->at, t, _("копия слайда"));
  g_free(t);
  return TRUE;
}

static gboolean do_delete(Batch *b, Op *op, GError **error) {
  if (op->ref.notes) { set_notes(b, op->it, op->at, ""); return TRUE; }
  if (op->ref.r >= 0) return fail("%s is a table cell: use set_text with \"\", delete_row or delete_column", op->at);
  if (op->sh) {
    if (op->node) return delete_node(b, op, error);
    if (op->ref.n > 1) return fail("%s is inside a group; delete the group S%d.%d or empty the text", op->at, op->ref.slide + 1, op->ref.path[0]);
    renew(b, op);
    g_hash_table_add(b->dead, op->top);
    char *t = op->top->text ? sl_text_plain(op->top->text) : NULL, *d = g_strdup_printf("%s %s", shape_word(op->top), t && *t ? t : op->top->name ? op->top->name : "");
    log_change(b, op->at, d, "");
    g_free(t);
    g_free(d);
    Touch tt = {op->it, NULL, -1, -1, -3, 0, 0, FALSE, NULL};
    g_array_append_val(b->touched, tt);
    return TRUE;
  }
  guint i;
  if (!g_ptr_array_find(b->order, op->it, &i)) return fail("%s is deleted twice", op->at);
  if (b->order->len <= 1) return fail("a presentation needs at least one slide; add the new slides first");
  g_ptr_array_remove_index(b->order, i);
  char *t = slide_title(op->it->s, 80, NULL), *d = g_strdup_printf("%s: %s", _("слайд"), t);
  log_change(b, op->at, d, "");
  g_free(t);
  g_free(d);
  return TRUE;
}

static gboolean do_move_slide(Batch *b, Op *op, GError **error) {
  guint i, to;
  if (!g_ptr_array_find(b->order, op->it, &i)) return fail("%s was deleted by an earlier operation", op->at);
  if (has(op->o, "to")) {
    char *t = od_js_text(op->o, "to");
    Ref ref;
    GError *e = NULL;
    gboolean ok = !g_ascii_strcasecmp(t ? t : "", "end") || parse_ref(t, b->order->len, &ref, &e);
    to = ok && g_ascii_strcasecmp(t ? t : "", "end") ? (guint)ref.slide : b->order->len - 1;
    g_free(t);
    if (!ok) { g_clear_error(&e); return fail("\"to\" must be the new position, 1 to %d", b->order->len); }
  } else if (has(op->o, "after") || has(op->o, "before")) {
    Item *after;
    gboolean given;
    if (!parse_after(b, op->o, &after, &given, error)) return FALSE;
    if (after == op->it) to = i;
    else {
      guint k = 0;
      if (after) { g_ptr_array_find(b->order, after, &k); k++; }
      to = k > i ? k - 1 : k;
    }
  } else return fail("\"to\" is missing: the new position, 1 to %d", b->order->len);
  gpointer it = g_ptr_array_steal_index(b->order, i);
  g_ptr_array_insert(b->order, to, it);
  touch(b, op->it, NULL, -1, -1, -1, 0, -1);
  char *t = slide_title(op->it->s, 80, NULL), *x = g_strdup_printf(_("место %d: %s"), i + 1, t), *y = g_strdup_printf(_("место %d"), to + 1);
  log_change(b, op->at, x, y);
  g_free(t); g_free(x); g_free(y);
  return TRUE;
}

static gboolean num_field(JsonObject *o, const char *a, const char *alt, double lo, double hi, double *v, gboolean *set, GError **error) {
  const char *n = has(o, a) ? a : has(o, alt) ? alt : NULL;
  if (!n) return TRUE;
  double d = od_js_num(o, n, NAN);
  if (isnan(d) || d < lo || d > hi) return fail("\"%s\" must be a number of points from %.0f to %.0f", n, lo, hi);
  *v = d;
  *set = TRUE;
  return TRUE;
}

static gboolean do_move_shape(Batch *b, Op *op, GError **error) {
  if (op->node) return fail("%s is a node: the layout places it. To reorder nodes set the whole outline of S%d.%d with set_text", op->at, op->ref.slide + 1, op->ref.path[0]);
  if (op->ref.n > 1) return fail("%s is inside a group; move the group S%d.%d", op->at, op->ref.slide + 1, op->ref.path[0]);
  if (op->ref.r >= 0) return fail("%s is a table cell; move the table S%d.%d", op->at, op->ref.slide + 1, op->ref.path[0]);
  double W = b->p->width, H = b->p->height, x = op->top->x, y = op->top->y, w = op->top->w, h = op->top->h, rot = op->top->rot;
  gboolean set = FALSE, size = FALSE, rs = FALSE;
  if (!num_field(op->o, "x", "left", -W, 2 * W, &x, &set, error) || !num_field(op->o, "y", "top", -H, 2 * H, &y, &set, error) ||
      !num_field(op->o, "w", "width", 1, 3 * W, &w, &size, error) || !num_field(op->o, "h", "height", op->top->is_line ? 0 : 1, 3 * H, &h, &size, error) ||
      !num_field(op->o, "rotation", "rotate", -360, 360, &rot, &rs, error)) return FALSE;
  if (!set && !size && !rs) return fail("nothing to change: set x, y, w, h (points) or rotation");
  if (op->top->kind == SL_SHAPE_OTHER) return fail("%s cannot be moved here", op->at);
  if (rs && op->top->smart) return fail("a diagram cannot be rotated");
  renew(b, op);
  SlShape *sh = op->top;
  char *was = g_strdup_printf("x %.0f y %.0f w %.0f h %.0f", sh->x, sh->y, sh->w, sh->h);
  if (size && sh->kind == SL_SHAPE_PIC && !((has(op->o, "w") || has(op->o, "width")) && (has(op->o, "h") || has(op->o, "height"))) && sh->w > 0 && sh->h > 0) {
    if (has(op->o, "w") || has(op->o, "width")) h = sh->h * w / sh->w;
    else w = sh->w * h / sh->h;
  }
  if (sh->table && size && sh->w > 0 && sh->h > 0) {
    for (int i = 0; i < sh->table->cols; i++) sh->table->col_w[i] *= w / sh->w;
    for (int i = 0; i < sh->table->rows; i++) sh->table->row_h[i] *= h / sh->h;
    sh->dirty |= SL_DIRTY_TABLE;
  }
  sh->x = x; sh->y = y; sh->w = w; sh->h = h;
  if (rs) sh->rot = fmod(rot + 360, 360);
  sh->dirty |= SL_DIRTY_XFRM;
  if (size && (sh->table || sh->text)) sl_shape_text_changed(b->p, sh);
  if (size && dia(b->p, op->it->s, sh)) relay(b, op, sm_model_ref(dia(b->p, op->it->s, sh)), NULL, NULL);
  char *now = g_strdup_printf("x %.0f y %.0f w %.0f h %.0f", sh->x, sh->y, sh->w, sh->h);
  log_change(b, op->at, was, now);
  g_free(was);
  g_free(now);
  touch(b, op->it, sh, -1, -1, -2, 0, 0);
  return TRUE;
}

static gboolean do_add_text(Batch *b, Op *op, GError **error) {
  char *t = op_text(op->o, text_names);
  if (!t || !*t) { g_free(t); return fail("\"text\" is missing"); }
  Fmt f;
  if (!parse_fmt(op->o, &f, error)) { fmt_clear(&f); g_free(t); return FALSE; }
  SlSlide *s = own(op->it);
  SlShape *sh = new_text_box(b, s, t, &f, op->o);
  gboolean ok = TRUE, none;
  SlColor c;
  if (has(op->o, "fill")) {
    ok = parse_color(op->o, "fill", &c, &none, error);
    if (ok && !none) { sl_fill_solid(&sh->fill, c); sh->dirty |= SL_DIRTY_FILL; }
  }
  sl_slide_add(s, sh);
  fmt_clear(&f);
  touch(b, op->it, sh, -1, -1, -1, 0, -1);
  log_change(b, op->at, "", t);
  g_free(t);
  return ok;
}

static const struct { const char *name, *prst; } shape_names[] = {
  {"rectangle", "rect"}, {"rect", "rect"}, {"square", "rect"}, {"rounded rectangle", "roundRect"}, {"ellipse", "ellipse"}, {"circle", "ellipse"},
  {"oval", "ellipse"}, {"triangle", "triangle"}, {"diamond", "diamond"}, {"arrow", "rightArrow"}, {"right arrow", "rightArrow"},
  {"left arrow", "leftArrow"}, {"up arrow", "upArrow"}, {"down arrow", "downArrow"}, {"line", "line"}, {"star", "star5"}, {"hexagon", "hexagon"},
  {"chevron", "chevron"}, {"callout", "wedgeRectCallout"}, {"heart", "heart"}, {"cloud", "cloud"},
};

static gboolean do_add_shape(Batch *b, Op *op, GError **error) {
  const char *want = od_js_str(op->o, "shape", "rectangle"), *prst = NULL;
  for (guint i = 0; i < G_N_ELEMENTS(shape_names) && !prst; i++)
    if (norm_eq(shape_names[i].name, want) || norm_eq(shape_names[i].prst, want)) prst = shape_names[i].prst;
  if (!prst) return fail("unknown shape \"%.40s\": use rectangle, rounded rectangle, ellipse, triangle, diamond, arrow, left arrow, line, star, hexagon, chevron, callout, heart or cloud", want);
  gboolean line = !strcmp(prst, "line"), set = FALSE, none = FALSE, ok = FALSE;
  double W = b->p->width, H = b->p->height, w = W * .24, h = line ? 0 : w * .6, x = NAN, y = NAN;
  SlColor fill = sl_rgb(0x1677ff), ln = sl_rgb(0x5f6368);
  gboolean has_line = line, no_fill = FALSE;
  char *t = op_text(op->o, text_names);
  Fmt f = {0};
  if (!num_field(op->o, "x", "left", -W, 2 * W, &x, &set, error) || !num_field(op->o, "y", "top", -H, 2 * H, &y, &set, error) ||
      !num_field(op->o, "w", "width", 1, 3 * W, &w, &set, error) || !num_field(op->o, "h", "height", 0, 3 * H, &h, &set, error)) goto out;
  if (has(op->o, "fill") && !parse_color(op->o, "fill", &fill, &no_fill, error)) goto out;
  if (has(op->o, "line")) { if (!parse_color(op->o, "line", &ln, &none, error)) goto out; has_line = !none; }
  if (!parse_fmt(op->o, &f, error)) goto out;
  SlSlide *s = own(op->it);
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  sh->prst = g_strdup(prst);
  sh->is_line = line;
  sh->name = g_strdup(line ? _("Линия") : _("Фигура"));
  sh->x = isnan(x) ? (W - w) / 2 : x;
  sh->y = isnan(y) ? (H - h) / 2 : y;
  sh->w = w;
  sh->h = line ? h : MAX(h, 1);
  if (!line && !no_fill) sl_fill_solid(&sh->fill, fill);
  if (has_line) {
    sl_fill_solid(&sh->line.fill, ln);
    double lw = od_js_num(op->o, "line_width", line ? 2 : 1);
    sh->line.width = lw > 0 && lw <= 100 ? lw : 1;
  }
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_FILL | SL_DIRTY_LINE;
  if (!line) {
    make_text(b, sh);
    if (t && *t) set_text(b, s, sh, sh->text, t);
    fmt_text(b, s, sh, sh->text, &f);
    sh->dirty |= SL_DIRTY_TEXT;
  }
  sh->id = s->next_id++;
  sl_slide_add(s, sh);
  touch(b, op->it, sh, -1, -1, -2, 0, 0);
  char *d = g_strdup_printf("%s%s%s", want, t && *t ? ": " : "", t ? t : "");
  log_change(b, op->at, "", d);
  g_free(d);
  ok = TRUE;
out:
  g_free(t);
  fmt_clear(&f);
  return ok;
}

static gboolean do_add_diagram(Batch *b, Op *op, GError **error) {
  const SmBuiltin *l;
  const SmColors *c;
  if (b->p->format != SL_FORMAT_PPTX) return fail("diagrams need a .pptx presentation; use add_shape");
  if (!look_of(op->o, &l, &c, error)) return FALSE;
  if (!l) l = sm_builtin("process");
  char *t = op_text(op->o, NAMES("text", "outline", "nodes", "items", "value", "content"));
  GArray *lines = parse_outline(t ? t : "", &op->ref, NULL);
  g_free(t);
  SlShape *sh = NULL;
  gboolean ok = FALSE, set = FALSE;
  if (!lines->len) { fail("\"text\" is missing: one line per node, two leading spaces for each deeper level"); goto out; }
  SlSlide *s = own(op->it);
  double W = b->p->width, H = b->p->height;
  const SlShape *title = find_ph_shape(s, TRUE, 0);
  SlShape *ph = NULL;
  for (int i = 0; i < s->n_shapes && !ph; i++) {
    SlShape *q = s->shapes[i];
    if ((q->ph == SL_PH_OBJ || q->ph == SL_PH_BODY) && q->kind == SL_SHAPE_SP && !has_text(q->text) && q->w > W * .3 && q->h > H * .3 && !g_hash_table_contains(b->dead, q)) ph = q;
  }
  double w = ph ? ph->w : W * .74, h = ph ? ph->h : H * .6, x = ph ? ph->x : (W - w) / 2, y = ph ? ph->y : title ? title->y + title->h + 8 : H * .2;
  if (!ph && y + h > H * .97) h = MAX(H * .97 - y, H * .3);
  if (!num_field(op->o, "x", "left", -W, 2 * W, &x, &set, error) || !num_field(op->o, "y", "top", -H, 2 * H, &y, &set, error) ||
      !num_field(op->o, "w", "width", 20, 3 * W, &w, &set, error) || !num_field(op->o, "h", "height", 20, 3 * H, &h, &set, error)) goto out;
  sh = sl_smart_create(b->p, s, l, c, lines, x, y, w, h);
  if (!sh) { fail("so many nodes do not fit this layout: use fewer, or another layout"); goto out; }
  if (ph && !set) g_hash_table_add(b->dead, ph);
  sh->id = s->next_id++;
  sl_slide_add(s, sh);
  touch(b, op->it, sh, -1, -1, -2, 0, 0);
  char *d = outline_words(dia(b->p, s, sh)), *e = g_strdup_printf("%s: %s", _(l->label), d);
  log_change(b, op->at, "", e);
  g_free(d);
  g_free(e);
  ok = TRUE;
out:
  g_array_unref(lines);
  return ok;
}

static char *fill_words(const SlSlide *s) {
  if (s->bg.type == SL_FILL_SOLID) return hex_of(s->bg.color);
  return g_strdup(s->bg.type == SL_FILL_IMAGE ? _("изображение") : s->bg.type == SL_FILL_GRAD ? _("градиент") : "");
}

static gboolean do_background(Batch *b, Op *op, GError **error) {
  gboolean all = od_js_bool(op->o, "all", FALSE) || od_js_bool(op->o, "all_slides", FALSE), reset = od_js_bool(op->o, "reset", FALSE), none;
  const char *image = od_js_str(op->o, "image", NULL);
  int n = has(op->o, "color") + (image != NULL) + reset;
  if (n != 1) return fail("give one of \"color\" (like \"#f1f3f4\"), \"image\" (the full path of a picture file) or \"reset\":true");
  if (!op->it && !all) return fail("\"at\" is missing: pass a slide like \"S3\", or \"all\":true for every slide");
  SlFill f = {0};
  char *now = NULL;
  if (has(op->o, "color")) {
    SlColor c;
    if (!parse_color(op->o, "color", &c, &none, error)) return FALSE;
    if (none) return fail("a slide background cannot be \"none\": use \"reset\":true for the layout's background");
    sl_fill_solid(&f, c);
    now = hex_of(c);
  } else if (image) {
    GStatBuf st;
    if (!g_path_is_absolute(image) || g_stat(image, &st) || !S_ISREG(st.st_mode)) return fail("\"image\" must be the full path of a picture file that exists");
    if (st.st_size > 64 << 20) return fail("the picture is too large (over 64 MB)");
    char *part = sl_add_picture(b->sl, image, NULL, NULL);
    if (!part) return fail("%s is not a picture this editor can read (png, jpeg, gif, bmp, svg, webp)", image);
    sl_fill_picture(&f, part);
    g_free(part);
    now = g_path_get_basename(image);
  } else now = g_strdup(_("фон макета"));
  for (guint i = 0; i < b->order->len; i++) {
    Item *it = b->order->pdata[i];
    if (!all && it != op->it) continue;
    SlSlide *s = own(it);
    char *was = fill_words(s), *at = g_strdup_printf("S%u", i + 1);
    sl_fill_clear(&s->bg);
    if (reset) {
      if (s->layer) sl_fill_copy(&s->bg, &s->layer->bg);
      else sl_fill_solid(&s->bg, sl_rgb(0xffffff));
    } else sl_fill_copy(&s->bg, &f);
    s->bg_dirty = TRUE;
    s->bg_reset = reset;
    if (all ? i < 40 : TRUE) log_change(b, all ? at : op->at, was, now);
    touch(b, it, NULL, -1, -1, -1, 0, -1);
    g_free(was);
    g_free(at);
  }
  sl_fill_clear(&f);
  g_free(now);
  return TRUE;
}

static gboolean do_slide_size(Batch *b, Op *op, GError **error) {
  SlPres *p = b->p;
  if (p->format != SL_FORMAT_PPTX) return fail("the slide size can be changed in .pptx presentations only");
  double w = p->width, h = p->height;
  const char *size = od_js_str(op->o, "size", od_js_str(op->o, "preset", NULL)), *orient = od_js_str(op->o, "orientation", NULL);
  gboolean portrait = h > w + 0.5;
  if (size) {
    int n;
    const SlSizePreset *ps = sl_size_presets(&n), *pick = NULL;
    for (int i = 0; i < n; i++) if (norm_eq(ps[i].id, size)) pick = &ps[i];
    if (!pick && (norm_eq(size, "widescreen") || norm_eq(size, "16x9"))) pick = &ps[0];
    if (!pick && (norm_eq(size, "standard") || norm_eq(size, "4x3"))) pick = &ps[1];
    if (!pick && norm_eq(size, "16x10")) pick = &ps[2];
    if (!pick) return fail("unknown \"size\" \"%.20s\": use 16:9, 4:3, 16:10 or A4, or give width_cm and height_cm", size);
    if (sl_size_preset_of(w, h) != pick) { w = pick->w; h = pick->h; }
    if ((w > h) == portrait && fabs(w - h) > 0.5) { double t = w; w = h; h = t; }
  }
  gboolean set = FALSE;
  double cw = NAN, ch = NAN;
  static const char *const cms[] = {"width_cm", "height_cm"};
  for (int i = 0; i < 2; i++) {
    if (!has(op->o, cms[i])) continue;
    double v = od_js_num(op->o, cms[i], NAN);
    if (isnan(v) || v < 2.54 || v > 142.24) return fail("\"%s\" must be 2.54 to 142.24 (centimetres)", cms[i]);
    *(i ? &ch : &cw) = v;
    set = TRUE;
  }
  if (!isnan(cw)) w = cw * 72 / 2.54;
  if (!isnan(ch)) h = ch * 72 / 2.54;
  if (!num_field(op->o, "width", "w", 72, 4032, &w, &set, error) || !num_field(op->o, "height", "h", 72, 4032, &h, &set, error)) return FALSE;
  if (orient) {
    gboolean want = norm_eq(orient, "portrait") || norm_eq(orient, "vertical");
    if (!want && !norm_eq(orient, "landscape") && !norm_eq(orient, "horizontal")) return fail("\"orientation\" must be landscape or portrait");
    if ((h > w + 0.5) != want) { double t = w; w = h; h = t; }
  }
  if (!size && !orient && !set) return fail("say what size: \"size\" (16:9, 4:3, 16:10, A4), \"orientation\" (landscape, portrait) or width_cm and height_cm");
  if (fabs(w - p->width) < 0.01 && fabs(h - p->height) < 0.01) {
    char *d = sl_size_words(w, h);
    log_change(b, _("Размер слайда"), d, d);
    g_free(d);
    return TRUE;
  }
  double k, dx, dy;
  sl_resize_params(p->width, p->height, w, h, od_js_bool(op->o, "scale", TRUE), &k, &dx, &dy);
  if (!b->resized) { size_get(p, b->was); b->resized = TRUE; }
  GHashTable *layers = sl_layer_map_new();
  for (guint i = 0; i < b->order->len; i++) {
    Item *it = b->order->pdata[i];
    SlSlide *s = own(it);
    sl_slide_rescale(s, k, dx, dy, layers);
    s->dirty = TRUE;
  }
  g_hash_table_unref(layers);
  char *was = sl_size_words(p->width, p->height);
  sl_pres_resized(p, w, h, k, dx, dy);
  char *now = sl_size_words(w, h);
  log_change(b, _("Размер слайда"), was, now);
  g_free(was);
  g_free(now);
  return TRUE;
}

static gboolean do_arrange(Batch *b, Op *op, GError **error) {
  if (op->node) return fail("%s is a node: the layout places it", op->at);
  if (op->ref.n > 1) return fail("%s is inside a group; arrange the group S%d.%d", op->at, op->ref.slide + 1, op->ref.path[0]);
  if (op->ref.r >= 0) return fail("%s is a table cell; arrange the table S%d.%d", op->at, op->ref.slide + 1, op->ref.path[0]);
  const char *order = od_js_str(op->o, "order", NULL), *align = od_js_str(op->o, "align", NULL), *flip = od_js_str(op->o, "flip", NULL);
  double turn = od_js_num(op->o, "rotate_by", 0);
  if (!order && !align && !flip && !turn) return fail("say what to do: \"order\" (front, forward, backward, back), \"align\" on the slide (left, center, right, top, middle, bottom), \"flip\" (horizontal, vertical) or \"rotate_by\" (degrees)");
  static const char *const orders[] = {"front", "forward", "backward", "back"}, *const aligns[] = {"left", "center", "right", "top", "middle", "bottom"};
  int oi = -1, ai = -1;
  for (int i = 0; order && i < 4; i++) if (norm_eq(orders[i], order)) oi = i;
  for (int i = 0; align && i < 6; i++) if (norm_eq(aligns[i], align) || (i == 1 && norm_eq("centre", align))) ai = i;
  if (order && oi < 0) return fail("\"order\" must be front, forward, backward or back");
  if (align && ai < 0) return fail("\"align\" must be left, center, right, top, middle or bottom");
  gboolean fh = flip && (norm_eq(flip, "horizontal") || norm_eq(flip, "h")), fv = flip && (norm_eq(flip, "vertical") || norm_eq(flip, "v"));
  if (flip && !fh && !fv) return fail("\"flip\" must be horizontal or vertical");
  if ((flip || turn) && (op->top->smart || op->top->kind == SL_SHAPE_TABLE || op->top->kind == SL_SHAPE_CHART || op->top->kind == SL_SHAPE_OTHER))
    return fail("%s is a %s: it cannot be rotated or flipped", op->at, shape_word(op->top));
  if (fabs(turn) > 3600) return fail("\"rotate_by\" is too large");
  renew(b, op);
  SlSlide *s = op->it->s;
  SlShape *sh = op->top;
  GString *d = g_string_new(NULL);
  if (ai >= 0) {
    double W = b->p->width, H = b->p->height;
    if (ai == 0) sh->x = 0; else if (ai == 1) sh->x = (W - sh->w) / 2; else if (ai == 2) sh->x = W - sh->w;
    else if (ai == 3) sh->y = 0; else if (ai == 4) sh->y = (H - sh->h) / 2; else sh->y = H - sh->h;
    sh->dirty |= SL_DIRTY_XFRM;
    g_string_append_printf(d, "x %.0f y %.0f", sh->x, sh->y);
  }
  if (turn) {
    sh->rot = fmod(fmod(sh->rot + turn, 360) + 360, 360);
    sh->dirty |= SL_DIRTY_XFRM;
    g_string_append_printf(d, "%s%s %.0f°", d->len ? ", " : "", _("поворот"), sh->rot);
  }
  if (flip) {
    if (fh) sh->flip_h = !sh->flip_h; else sh->flip_v = !sh->flip_v;
    sh->dirty |= SL_DIRTY_XFRM;
    g_string_append_printf(d, "%s%s", d->len ? ", " : "", fh ? _("отражено по горизонтали") : _("отражено по вертикали"));
  }
  if (oi >= 0 && s->n_shapes > 1) {
    int from = -1;
    for (int i = 0; i < s->n_shapes; i++) if (s->shapes[i] == sh) from = i;
    int to = oi == 0 ? s->n_shapes - 1 : oi == 3 ? 0 : oi == 1 ? MIN(from + 1, s->n_shapes - 1) : MAX(from - 1, 0);
    if (from >= 0 && to != from) {
      if (to > from) memmove(&s->shapes[from], &s->shapes[from + 1], sizeof(SlShape *) * (to - from));
      else memmove(&s->shapes[to + 1], &s->shapes[to], sizeof(SlShape *) * (from - to));
      s->shapes[to] = sh;
    }
    static const char *const ow[] = {N_("на передний план"), N_("вперёд"), N_("назад"), N_("на задний план")};
    g_string_append_printf(d, "%s%s", d->len ? ", " : "", _(ow[oi]));
  }
  log_change(b, op->at, sh->name ? sh->name : "", d->str);
  g_string_free(d, TRUE);
  touch(b, op->it, sh, -1, -1, -2, 0, 0);
  return TRUE;
}

static void cell_text(Batch *b, SlSlide *s, SlShape *sh, int r, int c, const char *text) {
  SlCell *cell = &sh->table->cells[r * sh->table->cols + c];
  if (cell->merged) return;
  if (!cell->text) cell->text = sl_text_new();
  set_text(b, s, sh, cell->text, text);
  cell->dirty |= SL_DIRTY_TEXT;
}

static char *node_text(JsonNode *n) {
  JsonObject *o = json_object_new();
  json_object_set_member(o, "v", json_node_copy(n));
  char *t = op_text(o, NAMES("v"));
  json_object_unref(o);
  return t ? t : g_strdup("");
}

static gboolean do_table(Batch *b, Op *op, GError **error) {
  if (!op->sh->table) return fail("%s is a %s, not a table", op->at, shape_word(op->sh));
  if (op->ref.n > 1 || op->sh->locked) return fail("%s cannot be changed here", op->at);
  gboolean row = strstr(op->name, "row") != NULL, ins = *op->name == 'i' || *op->name == 'a';
  const char *n = row ? "row" : "column";
  SlTable *t = op->sh->table;
  int max = row ? t->rows : t->cols, at = (int)CLAMP(od_js_int(op->o, n, op->ref.r >= 0 ? (row ? op->ref.r : op->ref.c) + 1 : ins ? max + 1 : 0), -1, 1000000);
  if (at < 1 || at > max + (ins ? 1 : 0)) return fail("\"%s\" must be 1 to %d (the table has %d %ss)", n, max + (ins ? 1 : 0), max, n);
  if (!ins && max < 2) return fail("a table needs at least one %s: delete the table %s instead", n, op->at);
  if (ins && max >= 200) return fail("the table is too large");
  renew(b, op);
  SlShape *sh = op->sh;
  t = sh->table;
  GString *d = g_string_new(NULL);
  if (ins) {
    int like = at - 2 < 0 ? 0 : at - 2;
    if (row && like == 0 && t->style && t->style->first_row && t->rows > 1 && at > 1) like = 1;
    if (row) sl_table_insert_row(t, at - 1, like);
    else {
      sl_table_insert_col(t, at - 1, like);
      double w = 0;
      for (int i = 0; i < t->cols; i++) w += t->col_w[i];
      if (sh->x + w > b->p->width && w > sh->w) for (int i = 0; i < t->cols; i++) t->col_w[i] *= sh->w / w;
    }
    JsonArray *v = od_js_arr(op->o, "values");
    if (!v) v = od_js_arr(op->o, "cells");
    for (guint i = 0; v && i < json_array_get_length(v) && (int)i < (row ? t->cols : t->rows); i++) {
      char *x = node_text(json_array_get_element(v, i));
      cell_text(b, op->it->s, sh, row ? at - 1 : (int)i, row ? (int)i : at - 1, x);
      g_string_append_printf(d, "%s%s", i ? " | " : "", x);
      g_free(x);
    }
    char *msg = g_strdup_printf("%s %d: %s", row ? _("новая строка") : _("новый столбец"), at, d->str);
    log_change(b, op->at, "", msg);
    g_free(msg);
    touch(b, op->it, sh, row ? at - 1 : 0, row ? 0 : at - 1, -1, 0, -1);
  } else {
    for (int i = 0; i < (row ? t->cols : t->rows); i++) {
      const SlCell *c = &t->cells[row ? (at - 1) * t->cols + i : i * t->cols + at - 1];
      char *x = c->text ? sl_text_plain(c->text) : g_strdup("");
      g_string_append_printf(d, "%s%s", i ? " | " : "", x);
      g_free(x);
    }
    if (row) sl_table_delete_row(t, at - 1);
    else sl_table_delete_col(t, at - 1);
    log_change(b, op->at, d->str, "");
    touch(b, op->it, sh, -1, -1, -2, 0, 0);
  }
  g_string_free(d, TRUE);
  sh->dirty |= SL_DIRTY_TABLE;
  sl_shape_text_changed(b->p, sh);
  return TRUE;
}

static gboolean do_add_table(Batch *b, Op *op, GError **error) {
  JsonArray *rows = od_js_arr(op->o, "rows");
  if (!rows) rows = od_js_arr(op->o, "values");
  int nr = rows ? json_array_get_length(rows) : 0, nc = 0;
  for (int i = 0; i < nr; i++) {
    JsonNode *n = json_array_get_element(rows, i);
    if (!JSON_NODE_HOLDS_ARRAY(n)) return fail("\"rows\" must be a list of rows, like [[\"Name\",\"Price\"],[\"Tea\",\"3\"]]");
    nc = MAX(nc, (int)json_array_get_length(json_node_get_array(n)));
  }
  if (!nr || !nc) return fail("\"rows\" is missing: a list of rows, like [[\"Name\",\"Price\"],[\"Tea\",\"3\"]]");
  if (nr > 60 || nc > 20) return fail("a table on a slide can have at most 60 rows and 20 columns");
  SlSlide *s = own(op->it);
  SlShape *sh = sl_pptx_new_table(b->p, s, nr, nc);
  if (!sh || !sh->table) { sl_shape_free(sh); return fail("the table could not be made"); }
  for (int r = 0; r < nr; r++) {
    JsonArray *row = json_node_get_array(json_array_get_element(rows, r));
    for (int c = 0; c < (int)json_array_get_length(row); c++) {
      char *x = node_text(json_array_get_element(row, c));
      cell_text(b, s, sh, r, c, x);
      g_free(x);
    }
  }
  double W = b->p->width, H = b->p->height;
  const SlShape *title = find_ph_shape(s, TRUE, 0);
  SlShape *ph = NULL;
  for (int i = 0; i < s->n_shapes && !ph; i++)
    if ((s->shapes[i]->ph == SL_PH_OBJ || s->shapes[i]->ph == SL_PH_BODY) && !has_text(s->shapes[i]->text) && s->shapes[i]->kind == SL_SHAPE_SP) ph = s->shapes[i];
  double x = ph ? ph->x : title ? title->x : W * .07, y = ph ? ph->y : title ? title->y + title->h + 8 : H * .1, w = ph ? ph->w : W - 2 * x, h = 0;
  gboolean set = FALSE;
  if (!num_field(op->o, "x", "left", -W, 2 * W, &x, &set, error) || !num_field(op->o, "y", "top", -H, 2 * H, &y, &set, error) ||
      !num_field(op->o, "w", "width", 1, 3 * W, &w, &set, error) || !num_field(op->o, "h", "height", 0, 3 * H, &h, &set, error)) {
    sl_shape_free(sh);
    return FALSE;
  }
  if (ph && !set) g_hash_table_add(b->dead, ph);
  sh->x = x;
  sh->y = y;
  for (int i = 0; i < nc; i++) sh->table->col_w[i] = w / nc;
  for (int i = 0; i < nr; i++) sh->table->row_h[i] = MAX(h / nr, 20);
  sh->dirty |= SL_DIRTY_TABLE | SL_DIRTY_XFRM;
  sl_shape_text_changed(b->p, sh);
  if (!ph && !has(op->o, "y") && !has(op->o, "top")) sh->y = free_y(b, s, sh->x, sh->w, sh->h, y);
  sh->id = s->next_id++;
  sl_slide_add(s, sh);
  touch(b, op->it, sh, -1, -1, -2, 0, 0);
  char *d = g_strdup_printf(_("таблица %d × %d"), nr, nc);
  log_change(b, op->at, "", d);
  g_free(d);
  return TRUE;
}

static gboolean do_notes(Batch *b, Op *op, GError **error) {
  char *t = op_text(op->o, text_names), *full = NULL;
  if (!t) t = op_text(op->o, NAMES("notes"));
  if (!t) return fail("\"text\" is missing: the speaker notes (\"\" removes them)");
  g_free(op->at);
  op->at = g_strdup_printf("S%d.notes", op->ref.slide + 1);
  if (od_js_bool(op->o, "append", FALSE) && op->it->s->notes) full = g_strconcat(op->it->s->notes, "\n", t, NULL);
  set_notes(b, op->it, op->at, full ? full : t);
  g_free(full);
  g_free(t);
  return TRUE;
}

enum { AT_NONE, AT_SLIDE, AT_SHAPE, AT_ANY, AT_OPT };
static const struct { const char *name; int at; gboolean (*run)(Batch *, Op *, GError **); } op_table[] = {
  {"replace_text", AT_OPT, do_replace}, {"set_text", AT_SHAPE, do_set_text}, {"set_title", AT_SLIDE, do_set_title}, {"format", AT_OPT, do_format},
  {"add_slide", AT_NONE, do_add_slide}, {"duplicate", AT_ANY, do_duplicate}, {"delete", AT_ANY, do_delete}, {"move_slide", AT_SLIDE, do_move_slide},
  {"move_shape", AT_SHAPE, do_move_shape}, {"add_text", AT_SLIDE, do_add_text}, {"add_shape", AT_SLIDE, do_add_shape},
  {"add_table", AT_SLIDE, do_add_table}, {"insert_row", AT_SHAPE, do_table}, {"delete_row", AT_SHAPE, do_table},
  {"insert_column", AT_SHAPE, do_table}, {"delete_column", AT_SHAPE, do_table}, {"set_notes", AT_SLIDE, do_notes},
  {"set_background", AT_OPT, do_background}, {"set_slide_size", AT_NONE, do_slide_size}, {"arrange", AT_SHAPE, do_arrange}, {"add_diagram", AT_SLIDE, do_add_diagram}, {"set_diagram", AT_SHAPE, do_set_diagram}, {"add_node", AT_SHAPE, do_add_node},
};
static const struct { const char *from, *to; } op_alias[] = {
  {"replace", "replace_text"}, {"find_replace", "replace_text"}, {"edit_text", "set_text"}, {"set", "set_text"}, {"set_body", "set_text"}, {"write", "set_text"},
  {"title", "set_title"}, {"format_text", "format"}, {"style", "format"}, {"insert_slide", "add_slide"}, {"new_slide", "add_slide"}, {"create_slide", "add_slide"},
  {"duplicate_slide", "duplicate"}, {"copy_slide", "duplicate"}, {"delete_slide", "delete"}, {"remove_slide", "delete"}, {"delete_shape", "delete"}, {"remove", "delete"},
  {"reorder_slide", "move_slide"}, {"resize_shape", "move_shape"}, {"resize", "move_shape"}, {"move", "move_shape"}, {"add_text_box", "add_text"}, {"add_textbox", "add_text"},
  {"insert_table", "add_table"}, {"add_row", "insert_row"}, {"add_column", "insert_column"}, {"add_notes", "set_notes"}, {"notes", "set_notes"}, {"background", "set_background"}, {"slide_size", "set_slide_size"}, {"page_setup", "set_slide_size"},
  {"set_page_size", "set_slide_size"}, {"resize_slides", "set_slide_size"}, {"orientation", "set_slide_size"}, {"set_orientation", "set_slide_size"},
  {"order", "arrange"}, {"align_shape", "arrange"}, {"flip", "arrange"}, {"bring_to_front", "arrange"}, {"send_to_back", "arrange"},
  {"insert_text", "add_text"}, {"insert_shape", "add_shape"}, {"add_smartart", "add_diagram"}, {"insert_diagram", "add_diagram"}, {"create_diagram", "add_diagram"},
  {"change_diagram", "set_diagram"}, {"set_layout", "set_diagram"}, {"insert_node", "add_node"}, {"add_item", "add_node"}, {"delete_node", "delete"}, {"remove_node", "delete"}, {"set_node", "set_text"},
};

static const char *edit_help =
  "Sizes and positions are points (pt) from the top left corner of the slide. In \"text\" every line is one paragraph; "
  "start a line with \"- \" for a bullet, two more leading spaces for each deeper level, **bold** works. The format of the old text is kept.\n"
  "{\"op\":\"replace_text\",\"at\":\"S3.2\",\"find\":\"old words\",\"text\":\"new words\"} - every occurrence; \"at\" may be a slide or left out for the whole presentation\n"
  "{\"op\":\"set_text\",\"at\":\"S3.2\",\"text\":\"First line\\nSecond line\"} - all text of a shape or of a table cell \"S3.4.R2C1\"\n"
  "{\"op\":\"set_title\",\"at\":\"S3\",\"text\":\"New title\"}\n"
  "{\"op\":\"format\",\"at\":\"S3.2\",\"find\":\"words\",\"bold\":true} - also italic, underline, strike, size, color, font, align, valign, bullets (true, false, \"numbered\"), level, line_spacing, space_before, space_after, fill, line, line_width, line_dash; without \"find\" the whole shape, cell or slide\n"
  "{\"op\":\"add_slide\",\"after\":\"S3\",\"layout\":\"Title and Content\",\"title\":\"Plan\",\"body\":\"- One\\n- Two\",\"notes\":\"…\"} - \"after\":\"S0\" puts it first; \"body2\" fills a second column\n"
  "{\"op\":\"duplicate\",\"at\":\"S3\"} - a slide or a shape\n"
  "{\"op\":\"delete\",\"at\":\"S3.2\"} - a slide or a shape\n"
  "{\"op\":\"move_slide\",\"at\":\"S3\",\"to\":1} - new position\n"
  "{\"op\":\"move_shape\",\"at\":\"S3.2\",\"x\":60,\"y\":120,\"w\":400,\"h\":200} - any of x, y, w, h, rotation\n"
  "{\"op\":\"add_text\",\"at\":\"S3\",\"text\":\"Note\",\"size\":18} - a new text box; x, y, w are optional\n"
  "{\"op\":\"add_shape\",\"at\":\"S3\",\"shape\":\"arrow\",\"text\":\"Next\",\"fill\":\"#1a73e8\",\"x\":60,\"y\":300,\"w\":160,\"h\":80}\n"
  "{\"op\":\"add_table\",\"at\":\"S3\",\"rows\":[[\"Name\",\"Price\"],[\"Tea\",\"3\"]]}\n"
  "{\"op\":\"insert_row\",\"at\":\"S3.4\",\"row\":3,\"values\":[\"a\",\"b\"]} - also delete_row, insert_column, delete_column (with \"column\")\n"
  "{\"op\":\"add_diagram\",\"at\":\"S3\",\"layout\":\"process\",\"text\":\"Plan\\nBuild\\nShip\"} - one line per node, two more leading spaces = below the node above, \"(assistant) Ann\" in an orgchart. "
  "Layouts: blocks, bullets, columns, rows (lists); process, chevrons, steps, snake, arrow, timeline; cycle, radial (first node in the centre, the others below it); orgchart, tree, tiers (hierarchies); venn, nested, matrix (like radial), pyramid, funnel. \"colors\" and x, y, w, h are optional\n"
  "{\"op\":\"set_text\",\"at\":\"S3.2\",\"text\":\"Plan\\n  Budget\\nShip\"} - for a diagram: its whole outline, to change or reorder many nodes; {\"op\":\"set_text\",\"at\":\"S3.2.1\",…} one node\n"
  "{\"op\":\"add_node\",\"at\":\"S3.2.1\",\"where\":\"after\",\"text\":\"Test\"} - next to a node of a diagram: after, before, below (child), above (parent), assistant; delete and format work on nodes too\n"
  "{\"op\":\"set_diagram\",\"at\":\"S3.2\",\"layout\":\"cycle\",\"colors\":\"colorful\"} - another look, same text; colors: accent1-accent6, colorful, transition, shades, outline\n"
  "{\"op\":\"set_notes\",\"at\":\"S3\",\"text\":\"What to say\"}\n"
  "{\"op\":\"set_background\",\"at\":\"S3\",\"color\":\"#ffffff\"} - or \"image\":\"/full/path/picture.jpg\" (stretched over the slide), or \"reset\":true (the layout's background); \"all\":true instead of \"at\" does every slide\n"
  "{\"op\":\"set_slide_size\",\"size\":\"16:9\",\"orientation\":\"landscape\"} - size: 16:9, 4:3, 16:10, A4; orientation: landscape, portrait; or \"width_cm\" and \"height_cm\". "
  "Changes every slide: the content is scaled to fit and centred (fonts too); \"scale\":false leaves it where it is. Sizes of other ops in the same batch are in the new size\n"
  "{\"op\":\"format\",\"at\":\"S3.2\",\"line_spacing\":1.5,\"space_before\":6,\"space_after\":12} - paragraphs: line spacing (1 single, 1.15, 1.5, 2), space around them in pt\n"
  "{\"op\":\"format\",\"at\":\"S3.2\",\"line\":\"#5f6368\",\"line_width\":2,\"line_dash\":\"dash\"} - the outline of a shape or picture; \"line\":\"none\" removes it; line_dash: solid, dash, dot, dash_dot, long_dash\n"
  "{\"op\":\"arrange\",\"at\":\"S3.2\",\"order\":\"front\"} - order: front, forward, backward, back; \"align\": left, center, right, top, middle, bottom (on the slide); \"flip\": horizontal, vertical; \"rotate_by\": 90 (degrees, clockwise)";

static gboolean run_op(Batch *b, JsonObject *o, GError **error) {
  if (!o) return fail("every operation must be an object like {\"op\":\"set_text\",\"at\":\"S3.2\",\"text\":\"…\"}");
  const char *name = od_js_str(o, "op", NULL);
  if (!name) name = od_js_str(o, "type", NULL);
  if (!name) name = od_js_str(o, "action", NULL);
  if (!name) return fail("\"op\" is missing: say what to do, like \"set_text\"");
  for (guint i = 0; i < G_N_ELEMENTS(op_alias); i++) if (norm_eq(op_alias[i].from, name)) { name = op_alias[i].to; break; }
  for (guint i = 0; i < G_N_ELEMENTS(op_table); i++) {
    if (!norm_eq(op_table[i].name, name)) continue;
    Op op = {.o = o, .name = op_table[i].name, .ref = {.r = -1, .c = -1}};
    int at = op_table[i].at;
    gboolean ok = at == AT_NONE || (at == AT_OPT && !has(o, "at") && !has(o, "slide")) || get_slide(b, &op, at == AT_SHAPE && !strstr(od_js_str(o, "at", ""), "notes"), error);
    if (ok && op.it && !g_ptr_array_find(b->order, op.it, NULL) && op_table[i].run != do_delete) ok = fail("%s was deleted by an earlier operation", op.at);
    if (ok && op.ref.notes && at == AT_SHAPE && op_table[i].run != do_set_text) ok = fail("%s are speaker notes: use set_notes", op.at);
    if (ok) ok = op_table[i].run(b, &op, error);
    g_free(op.at);
    g_free(op.node);
    return ok;
  }
  GString *l = g_string_new(NULL);
  for (guint i = 0; i < G_N_ELEMENTS(op_table); i++) g_string_append_printf(l, "%s%s", i ? ", " : "", op_table[i].name);
  fail("unknown operation \"%.40s\"; operations: %s", name, l->str);
  g_string_free(l, TRUE);
  return FALSE;
}

static gboolean run_batch(Batch *b, JsonArray *ops, GError **error) {
  guint n = ops ? json_array_get_length(ops) : 0;
  if (!n) return fail("no operations: pass a list like [{\"op\":\"set_title\",\"at\":\"S1\",\"text\":\"…\"}]");
  if (n > 500) return fail("too many operations at once (%u): split them into batches of up to 500", n);
  for (guint i = 0; i < n; i++) {
    GError *e = NULL;
    if (run_op(b, od_js_at(ops, i), &e)) continue;
    g_set_error(error, OD_AI_ERROR, 0, "op %u: %s", i + 1, e ? e->message : "failed");
    g_clear_error(&e);
    return FALSE;
  }
  for (guint i = 0; i < b->all->len; i++) {
    SlSlide *s = ((Item *)b->all->pdata[i])->s;
    if (!((Item *)b->all->pdata[i])->own) continue;
    int k = 0;
    for (int j = 0; j < s->n_shapes; j++) {
      if (g_hash_table_contains(b->dead, s->shapes[j])) {
        for (guint t = 0; t < b->touched->len; t++)
          if (g_array_index(b->touched, Touch, t).shape == s->shapes[j]) g_array_index(b->touched, Touch, t) = (Touch){b->all->pdata[i], NULL, -1, -1, -3, 0, 0, FALSE, NULL};
        sl_shape_free(s->shapes[j]);
      }
      else s->shapes[k++] = s->shapes[j];
    }
    s->n_shapes = k;
  }
  return TRUE;
}

static gboolean can_edit(OdDoc *doc, GError **error) {
  if (doc->caps & OD_CAP_EDIT) return TRUE;
  return fail("this file format is read-only here; the user can save a copy as .pptx and edit that");
}

static JsonArray *ai_preview(OdDoc *doc, JsonArray *ops, GError **error) {
  Sl *sl = sl_of(doc);
  if (!can_edit(doc, error)) return NULL;
  sl_editor_commit_text(sl);
  Batch b;
  batch_init(&b, sl);
  JsonArray *out = run_batch(&b, ops, error) ? json_array_ref(b.log) : NULL;
  batch_free(&b);
  return out;
}

static gboolean ai_apply(OdDoc *doc, JsonArray *ops, GError **error) {
  Sl *sl = sl_of(doc);
  if (!can_edit(doc, error)) return FALSE;
  sl_editor_commit_text(sl);
  Batch b;
  batch_init(&b, sl);
  if (!run_batch(&b, ops, error)) { batch_free(&b); return FALSE; }
  GPtrArray *slides = g_ptr_array_new();
  for (guint i = 0; i < b.order->len; i++) g_ptr_array_add(slides, ((Item *)b.order->pdata[i])->s);
  int go = -1;
  Item *goal = NULL;
  for (guint i = 0; i < b.touched->len && !goal; i++) {
    guint k;
    if (g_ptr_array_find(b.order, g_array_index(b.touched, Touch, i).item, &k)) { go = k; goal = g_array_index(b.touched, Touch, i).item; }
  }
  if (go < 0) {
    guint k;
    go = g_ptr_array_find(b.order, b.items->pdata[sl->cur], &k) ? (int)k : MIN(sl->cur, (int)b.order->len - 1);
  }
  gboolean was = doc->modified;
  double size[5] = {0};
  if (b.resized) { size_get(b.p, size); size_set(b.p, b.was); }
  sl_editor_swap_slides(sl, slides, go);
  if (b.resized) {
    size_set(b.p, size);
    b.keep_size = TRUE;
    sl_view_flush(sl);
    sl_view_changed(sl);
  }
  g_ptr_array_unref(slides);
  SlAi *a = ai_of(sl);
  a->undo_top = sl->undo->pdata[sl->undo->len - 1];
  a->was_modified = was;
  a->slide = go;
  g_array_set_size(a->rects, 0);
  gboolean notes = FALSE, whole = FALSE;
  for (guint i = 0; goal && i < b.touched->len && a->rects->len < 60; i++) {
    Touch *t = &g_array_index(b.touched, Touch, i);
    if (t->item != goal) continue;
    if (t->notes) { notes = TRUE; continue; }
    if (!t->shape) { whole |= t->para == -1; continue; }
    if (t->node && dia(sl->pres, goal->s, t->shape)) {
      SlRect r;
      if (sl_smart_rect(sl->pres, goal->s, t->shape, sm_find(dia(sl->pres, goal->s, t->shape), t->node), &r)) g_array_append_val(a->rects, r);
      continue;
    }
    SlShape *top = NULL;
    for (int k = 0; k < goal->s->n_shapes && !top; k++) {
      SlShape *sh = goal->s->shapes[k];
      if (sh == t->shape) top = sh;
      for (int q = 0; !top && q < sh->n_children; q++) if (sh->children[q] == t->shape) top = sh;
    }
    if (!top) top = t->shape;
    const SlText *tx = t->shape->table && t->r >= 0 && t->r < t->shape->table->rows && t->c < t->shape->table->cols
                         ? t->shape->table->cells[t->r * t->shape->table->cols + t->c].text : t->shape->text;
    guint before = a->rects->len;
    if (t->para >= 0 && tx && t->para < tx->n_paras && t->len > 0) sl_text_rects(sl->pres, top, tx, t->para, t->start, t->len, a->rects);
    else if (t->para == -1 && tx && has_text(tx)) sl_text_rects(sl->pres, top, tx, -1, 0, -1, a->rects);
    if (a->rects->len == before) shape_rect(a->rects, top);
  }
  if (a->rects->len || whole) start_marks(sl);
  else if (notes && goal->s->notes) { sl_notes_reveal(sl); mark_notes(sl, NULL); }
  batch_free(&b);
  return TRUE;
}

static gboolean ai_undo(OdDoc *doc) {
  Sl *sl = sl_of(doc);
  SlAi *a = sl->ai;
  if (!a || !a->undo_top || !sl->undo || !sl->undo->len || (sl->text_view && sl->edit_changed) || sl->undo->pdata[sl->undo->len - 1] != a->undo_top) return FALSE;
  gboolean was = a->was_modified;
  a->undo_top = NULL;
  sl_ai_clear(sl);
  sl_editor_undo(sl);
  if (!was) od_doc_set_modified(doc, FALSE);
  return TRUE;
}

static const OdAiOps read_ops = {
  .overview = ai_overview, .read = ai_read, .search = ai_search, .show = ai_show, .clear_marks = ai_clear_marks, .selection = ai_selection,
};

const OdAiOps *sl_ai_ops(gboolean editable) {
  static OdAiOps ops;
  if (!editable) return &read_ops;
  ops = read_ops;
  ops.edit_help = edit_help;
  ops.preview = ai_preview;
  ops.apply = ai_apply;
  ops.undo = ai_undo;
  return &ops;
}

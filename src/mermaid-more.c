#include "mermaid-int.h"
#include <math.h>
#include <string.h>

enum { CM_NORMAL, CM_REVERSE, CM_HIGHLIGHT, CM_MERGE, CM_CHERRY };
#define GIT_MAX_BRANCHES 64
#define GIT_MAX_TAGS 4

typedef struct {
  char *id;
  int branch, parent, parent2, type, ntags;
  MmText *label, *tag[GIT_MAX_TAGS];
  double a, foot;
} Commit;

typedef struct {
  char *name;
  int head, order, lane, seq;
  MmText *label;
  double b;
  double before, after;
} Branch;

struct MmGit {
  int dir;
  GPtrArray *commits, *branches;
  GHashTable *ids;
  double w, h, a0, a1, name_w, name_h;
};

static Commit *GC(MmGit *g, int i) { return g->commits->pdata[i]; }
static Branch *GB(MmGit *g, int i) { return g->branches->pdata[i]; }

static void commit_free(gpointer p) {
  Commit *c = p;
  g_free(c->id);
  mm_text_free(c->label);
  for (int i = 0; i < c->ntags; i++) mm_text_free(c->tag[i]);
  g_free(c);
}
static void branch_free(gpointer p) {
  Branch *b = p;
  g_free(b->name);
  mm_text_free(b->label);
  g_free(b);
}

static int branch_find(MmGit *g, const char *name) {
  for (guint i = 0; i < g->branches->len; i++) if (!strcmp(GB(g, i)->name, name)) return i;
  return -1;
}

static char *git_value(const char **p) {
  const char *s = *p;
  while (*s == ' ') s++;
  char *r;
  if (*s == '"' || *s == '\'') {
    char q = *s++;
    const char *e = strchr(s, q);
    if (!e) e = s + strlen(s);
    r = g_strndup(s, e - s);
    s = *e ? e + 1 : e;
  } else {
    const char *e = s;
    while (*e && *e != ' ') e++;
    r = g_strndup(s, e - s);
    s = e;
  }
  *p = s;
  return r;
}

typedef struct { char *id, *tag[GIT_MAX_TAGS], *type, *order, *parent, *name; int ntags; gboolean bad; } GitArgs;

static void git_args_clear(GitArgs *a) {
  g_free(a->id); g_free(a->type); g_free(a->order); g_free(a->parent); g_free(a->name);
  for (int i = 0; i < a->ntags; i++) g_free(a->tag[i]);
  memset(a, 0, sizeof *a);
}

static void git_args(const char *s, GitArgs *a, gboolean want_name) {
  const char *p = s;
  while (*p == ' ') p++;
  if (want_name && *p) {
    const char *c = p;
    while (*c && *c != ' ' && *c != ':') c++;
    if (*c != ':' || *p == '"') a->name = git_value(&p);
  }
  while (*p) {
    while (*p == ' ') p++;
    if (!*p) break;
    const char *k = p;
    while (*p && *p != ':' && *p != ' ') p++;
    int kl = p - k;
    while (*p == ' ') p++;
    if (*p != ':') { a->bad = TRUE; return; }
    p++;
    char *v = git_value(&p);
    if (kl == 2 && !strncmp(k, "id", 2)) { g_free(a->id); a->id = v; }
    else if (kl == 3 && !strncmp(k, "tag", 3)) { if (a->ntags < GIT_MAX_TAGS) a->tag[a->ntags++] = v; else g_free(v); }
    else if (kl == 4 && !strncmp(k, "type", 4)) { g_free(a->type); a->type = v; }
    else if (kl == 5 && !strncmp(k, "order", 5)) { g_free(a->order); a->order = v; }
    else if (kl == 6 && !strncmp(k, "parent", 6)) { g_free(a->parent); a->parent = v; }
    else if (kl == 3 && !strncmp(k, "msg", 3)) g_free(v);
    else { g_free(v); a->bad = TRUE; return; }
  }
}

static int commit_add(MmGit *g, int branch, int parent, int parent2, GitArgs *a, int type) {
  if (g->commits->len >= MM_MAX_ITEMS) return -2;
  Commit *c = g_new0(Commit, 1);
  c->branch = branch;
  c->parent = parent;
  c->parent2 = parent2;
  c->type = type;
  if (a->type) {
    if (!strcmp(a->type, "REVERSE")) c->type = CM_REVERSE;
    else if (!strcmp(a->type, "HIGHLIGHT")) c->type = CM_HIGHLIGHT;
    else if (strcmp(a->type, "NORMAL")) { g_free(c); return -1; }
  }
  int n = g->commits->len;
  if (a->id && *a->id) c->id = g_strdup(a->id);
  else c->id = g_strdup_printf("%d-%07x", n, (g_str_hash(GB(g, branch)->name) * 2654435761u + n * 40503u) & 0xfffffff);
  if (g_hash_table_contains(g->ids, c->id)) { g_free(c->id); g_free(c); return -1; }
  c->label = mm_text(c->id, -1, FALSE, MM_BASE * .8);
  for (int i = 0; i < a->ntags; i++) c->tag[c->ntags++] = mm_text(a->tag[i], -1, FALSE, MM_BASE * .8);
  g_ptr_array_add(g->commits, c);
  g_hash_table_insert(g->ids, g_strdup(c->id), GINT_TO_POINTER(n + 1));
  GB(g, branch)->head = n;
  return n;
}

static gboolean is_ancestor(MmGit *g, int anc, int c) {
  GArray *todo = g_array_new(FALSE, FALSE, sizeof(int));
  guint8 *seen = g_new0(guint8, g->commits->len);
  gboolean found = FALSE;
  if (c >= 0) g_array_append_val(todo, c);
  while (todo->len && !found) {
    int x = g_array_index(todo, int, todo->len - 1);
    g_array_set_size(todo, todo->len - 1);
    if (x < 0 || seen[x]) continue;
    seen[x] = 1;
    if (x == anc) { found = TRUE; break; }
    g_array_append_val(todo, GC(g, x)->parent);
    g_array_append_val(todo, GC(g, x)->parent2);
  }
  g_array_unref(todo);
  g_free(seen);
  return found;
}

static void git_layout(MmGit *g);

MmGit *mm_git_parse(MmSrc *s, MmErr *err) {
  MmGit *g = g_new0(MmGit, 1);
  g->commits = g_ptr_array_new_with_free_func(commit_free);
  g->branches = g_ptr_array_new_with_free_func(branch_free);
  g->ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  Branch *m = g_new0(Branch, 1);
  m->name = g_strdup("main");
  m->head = -1;
  g_ptr_array_add(g->branches, m);
  int cur = 0;
  for (guint i = 0; i < s->lines->len; i++) {
    MmLine *l = s->lines->pdata[i];
    const char *t = l->s;
    GitArgs a = {0};
    err->line = l->line;
    err->why = OD_MERMAID_SYNTAX;
    if (i == 0) {
      t += 8;
      while (*t == ' ') t++;
      if (!strncmp(t, "TB", 2)) g->dir = 1;
      else if (!strncmp(t, "BT", 2)) g->dir = 2;
      else if (*t && strncmp(t, "LR", 2) && *t != ':') goto bad;
      continue;
    }
    const char *sp = t;
    while (*sp && *sp != ' ') sp++;
    int wl = sp - t;
#define W(x) (wl == (int)strlen(x) && !strncmp(t, x, wl))
    if (W("title") || W("accTitle:") || W("accTitle") || W("accDescr") || W("accDescr:") || g_str_has_prefix(t, "accDescr{") || g_str_has_prefix(t, "accDescr {")) {
      if (W("title")) { g_free(s->title); s->title = g_strstrip(g_strdup(sp)); }
      continue;
    }
    if (W("commit")) {
      git_args(sp, &a, FALSE);
      if (a.bad || a.parent) goto bad_a;
      int n = commit_add(g, cur, GB(g, cur)->head, -1, &a, CM_NORMAL);
      if (n == -2) { err->why = OD_MERMAID_TOO_BIG; goto bad_a; }
      if (n < 0) goto bad_a;
    } else if (W("branch")) {
      git_args(sp, &a, TRUE);
      if (a.bad || !a.name || !*a.name || branch_find(g, a.name) >= 0 || a.id || a.ntags) goto bad_a;
      if (g->branches->len >= GIT_MAX_BRANCHES) { err->why = OD_MERMAID_TOO_BIG; goto bad_a; }
      Branch *b = g_new0(Branch, 1);
      b->name = g_strdup(a.name);
      b->head = GB(g, cur)->head;
      b->order = a.order ? atoi(a.order) : G_MAXINT / 2;
      b->seq = g->branches->len;
      g_ptr_array_add(g->branches, b);
      cur = g->branches->len - 1;
    } else if (W("checkout") || W("switch")) {
      git_args(sp, &a, TRUE);
      int b = a.name ? branch_find(g, a.name) : -1;
      if (a.bad || b < 0) goto bad_a;
      cur = b;
    } else if (W("merge")) {
      git_args(sp, &a, TRUE);
      int b = a.name ? branch_find(g, a.name) : -1;
      if (a.bad || b < 0 || b == cur || a.parent) goto bad_a;
      int h1 = GB(g, cur)->head, h2 = GB(g, b)->head;
      if (h1 < 0 || h2 < 0 || h1 == h2 || is_ancestor(g, h2, h1)) goto bad_a;
      int n = commit_add(g, cur, h1, h2, &a, CM_MERGE);
      if (n == -2) { err->why = OD_MERMAID_TOO_BIG; goto bad_a; }
      if (n < 0) goto bad_a;
    } else if (W("cherry-pick")) {
      git_args(sp, &a, FALSE);
      int src = a.id ? GPOINTER_TO_INT(g_hash_table_lookup(g->ids, a.id)) - 1 : -1;
      if (a.bad || src < 0 || GC(g, src)->branch == cur || GB(g, cur)->head < 0) goto bad_a;
      g_free(a.id);
      a.id = NULL;
      if (!a.ntags) a.tag[a.ntags++] = g_strdup_printf("cherry-pick: %s", GC(g, src)->id);
      int n = commit_add(g, cur, GB(g, cur)->head, -1, &a, CM_CHERRY);
      if (n == -2) { err->why = OD_MERMAID_TOO_BIG; goto bad_a; }
      if (n < 0) goto bad_a;
    } else goto bad;
#undef W
    git_args_clear(&a);
    continue;
  bad_a:
    git_args_clear(&a);
    goto bad;
  }
  if (!g->commits->len) { err->why = OD_MERMAID_EMPTY; err->line = 0; goto bad; }
  err->why = OD_MERMAID_OK;
  err->line = 0;
  git_layout(g);
  return g;
bad:
  mm_git_free(g);
  return NULL;
}

static int cmp_branch(gconstpointer x, gconstpointer y) {
  const Branch *a = *(Branch *const *)x, *b = *(Branch *const *)y;
  if (!a->seq || !b->seq) return a->seq - b->seq;
  if (a->order != b->order) return a->order < b->order ? -1 : 1;
  return a->seq - b->seq;
}

static void git_layout(MmGit *g) {
  gboolean vert = g->dir != 0;
  GPtrArray *order = g_ptr_array_new();
  for (guint i = 0; i < g->branches->len; i++) g_ptr_array_add(order, GB(g, i));
  g_ptr_array_sort(order, cmp_branch);
  for (guint i = 0; i < order->len; i++) ((Branch *)order->pdata[i])->lane = i;
  g->name_w = g->name_h = 0;
  for (guint i = 0; i < g->branches->len; i++) {
    Branch *b = GB(g, i);
    b->label = mm_text(b->name, -1, FALSE, MM_BASE * .9);
    g->name_w = MAX(g->name_w, b->label->w + 16);
    g->name_h = MAX(g->name_h, b->label->h + 8);
  }
  for (guint i = 0; i < g->commits->len; i++) {
    Commit *c = GC(g, i);
    Branch *b = GB(g, c->branch);
    double tw = 0, th = 0;
    for (int k = 0; k < c->ntags; k++) { tw = MAX(tw, c->tag[k]->w + 18); th += c->tag[k]->h + 6; }
    if (vert) {
      b->after = MAX(b->after, c->label->w + 14);
      b->before = MAX(b->before, tw + 8);
      c->foot = MAX(c->label->h, th) + 10;
    } else {
      b->after = MAX(b->after, c->label->h + 10);
      b->before = MAX(b->before, th + 6);
      c->foot = MAX(c->label->w, tw) + 10;
    }
  }
  double pos = 0;
  for (guint i = 0; i < order->len; i++) {
    Branch *b = order->pdata[i];
    if (i == 0) pos = vert ? MAX(b->before + 14, g->name_w / 2 + 4) : MAX(b->before + 14, 20);
    else {
      Branch *p = order->pdata[i - 1];
      double gap = p->after + b->before + 28;
      if (vert) gap = MAX(gap, (p->label->w + b->label->w) / 2 + 30);
      pos += MAX(gap, vert ? 60 : 54);
    }
    b->b = pos;
  }
  Branch *last = order->pdata[order->len - 1];
  double across = last->b + MAX(last->after + 14, vert ? g->name_w / 2 + 4 : 20);
  double a = vert ? g->name_h + 30 : g->name_w + 34;
  g->a0 = a - 18;
  for (guint i = 0; i < g->commits->len; i++) {
    Commit *c = GC(g, i);
    if (i) a += vert ? MAX(38, (GC(g, i - 1)->foot + c->foot) / 2 + 4) : MAX(48, (GC(g, i - 1)->foot + c->foot) / 2 + 26);
    else a += vert ? 0 : c->foot / 2 - 10 > 0 ? c->foot / 2 - 10 : 0;
    c->a = a;
  }
  double along = a + (vert ? 34 : MAX(30, GC(g, g->commits->len - 1)->foot / 2 + 12));
  g->a1 = along - 12;
  g->w = vert ? across : along;
  g->h = vert ? along : across;
  g_ptr_array_unref(order);
}

void mm_git_size(MmGit *g, double *w, double *h) {
  *w = g->w;
  *h = g->h;
}

static void git_xy(MmGit *g, double a, double b, double *x, double *y) {
  if (g->dir == 0) { *x = a; *y = b; }
  else if (g->dir == 1) { *x = b; *y = a; }
  else { *x = b; *y = g->h - a; }
}
static void git_move(MmGit *g, cairo_t *cr, double a, double b) { double x, y; git_xy(g, a, b, &x, &y); cairo_move_to(cr, x, y); }
static void git_line(MmGit *g, cairo_t *cr, double a, double b) { double x, y; git_xy(g, a, b, &x, &y); cairo_line_to(cr, x, y); }
static void git_curve(MmGit *g, cairo_t *cr, double a1, double b1, double a2, double b2, double a3, double b3) {
  double x1, y1, x2, y2, x3, y3;
  git_xy(g, a1, b1, &x1, &y1);
  git_xy(g, a2, b2, &x2, &y2);
  git_xy(g, a3, b3, &x3, &y3);
  cairo_curve_to(cr, x1, y1, x2, y2, x3, y3);
}

static guint32 branch_color(MmGit *g, const MmInk *k, int branch) {
  int n;
  const guint32 *s = mm_series(&n);
  return mm_c(k, s[GB(g, branch)->lane % n]);
}

static void git_tag(cairo_t *cr, const MmInk *k, MmText *t, double x, double y, int side) {
  double w = t->w + 14, h = t->h + 4, p = h / 2;
  double l = side > 0 ? x : x - w, r = l + w, top = y - h / 2;
  cairo_new_path(cr);
  if (side > 0) {
    cairo_move_to(cr, l, y); cairo_line_to(cr, l + p, top); cairo_line_to(cr, r, top); cairo_line_to(cr, r, top + h); cairo_line_to(cr, l + p, top + h);
  } else if (side < 0) {
    cairo_move_to(cr, r, y); cairo_line_to(cr, r - p, top); cairo_line_to(cr, l, top); cairo_line_to(cr, l, top + h); cairo_line_to(cr, r - p, top + h);
  } else mm_round_rect(cr, x - w / 2, top, w, h, 3);
  cairo_close_path(cr);
  mm_set(cr, mm_c(k, MM_NOTE), 1);
  cairo_fill_preserve(cr);
  mm_set(cr, mm_c(k, MM_NOTEE), 1);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  double cx = side > 0 ? l + p + (w - p) / 2 : side < 0 ? l + (w - p) / 2 : x;
  mm_text_draw(cr, t, cx, y, mm_c(k, MM_INK));
}

void mm_git_draw(MmGit *g, cairo_t *cr, const MmInk *k) {
  gboolean vert = g->dir != 0;
  double sgn = g->dir == 2 ? -1 : 1, r = 11;
  cairo_set_line_width(cr, 1);
  for (guint i = 0; i < g->branches->len; i++) {
    Branch *b = GB(g, i);
    double d[] = {3, 4};
    cairo_set_dash(cr, d, 2, 0);
    mm_set(cr, mm_c(k, MM_GROUPE), 1);
    git_move(g, cr, g->a0, b->b);
    git_line(g, cr, g->a1, b->b);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0);
    double x, y, w = b->label->w + 16, h = b->label->h + 8;
    if (vert) git_xy(g, g->name_h / 2 + 6, b->b, &x, &y);
    else { x = 6 + w / 2; y = b->b; }
    guint32 col = branch_color(g, k, i);
    mm_round_rect(cr, x - w / 2, y - h / 2, w, h, 5);
    mm_set(cr, col, 1);
    cairo_fill(cr);
    mm_text_draw(cr, b->label, x, y, mm_on(col));
  }
  cairo_set_line_width(cr, 2.6);
  for (guint i = 0; i < g->commits->len; i++) {
    Commit *c = GC(g, i);
    double bc = GB(g, c->branch)->b;
    for (int pass = 0; pass < 2; pass++) {
      int pi = pass ? c->parent2 : c->parent;
      if (pi < 0) continue;
      Commit *p = GC(g, pi);
      double bp = GB(g, p->branch)->b;
      double s = bc > bp ? 1 : -1, rr = MIN(r, fabs(bc - bp) / 2);
      cairo_new_path(cr);
      if (bp == bc) {
        mm_set(cr, branch_color(g, k, c->branch), 1);
        git_move(g, cr, p->a, bp);
        git_line(g, cr, c->a, bc);
      } else {
        double ae = !pass ? (p->a + GC(g, pi + 1)->a) / 2 : (GC(g, i - 1)->a + c->a) / 2;
        double ra = MIN(rr, MIN(ae - p->a, c->a - ae) * .9);
        mm_set(cr, branch_color(g, k, pass ? p->branch : c->branch), 1);
        git_move(g, cr, p->a, bp);
        git_line(g, cr, ae - ra, bp);
        git_curve(g, cr, ae - ra * .45, bp, ae, bp + s * ra * .45, ae, bp + s * ra);
        git_line(g, cr, ae, bc - s * ra);
        git_curve(g, cr, ae, bc - s * ra * .45, ae + ra * .45, bc, ae + ra, bc);
        git_line(g, cr, c->a, bc);
      }
      cairo_stroke(cr);
    }
  }
  (void)sgn;
  for (guint i = 0; i < g->commits->len; i++) {
    Commit *c = GC(g, i);
    double x, y, rad = 8.5;
    git_xy(g, c->a, GB(g, c->branch)->b, &x, &y);
    guint32 col = branch_color(g, k, c->branch), ground = k->ground;
    cairo_new_path(cr);
    if (c->type == CM_HIGHLIGHT) {
      cairo_rectangle(cr, x - rad, y - rad, 2 * rad, 2 * rad);
      mm_set(cr, col, 1);
      cairo_fill(cr);
      cairo_rectangle(cr, x - rad * .45, y - rad * .45, rad * .9, rad * .9);
      mm_set(cr, ground, 1);
      cairo_fill(cr);
    } else {
      cairo_arc(cr, x, y, rad, 0, 2 * G_PI);
      mm_set(cr, col, 1);
      cairo_fill(cr);
      cairo_set_line_width(cr, 2);
      if (c->type == CM_MERGE) {
        cairo_arc(cr, x, y, rad * .5, 0, 2 * G_PI);
        mm_set(cr, ground, 1);
        cairo_fill(cr);
      } else if (c->type == CM_REVERSE) {
        double q = rad * .45;
        cairo_move_to(cr, x - q, y - q); cairo_line_to(cr, x + q, y + q);
        cairo_move_to(cr, x + q, y - q); cairo_line_to(cr, x - q, y + q);
        mm_set(cr, ground, 1);
        cairo_stroke(cr);
      } else if (c->type == CM_CHERRY) {
        cairo_set_line_width(cr, 1.2);
        mm_set(cr, ground, 1);
        cairo_move_to(cr, x - 2.5, y + 1.5); cairo_curve_to(cr, x - 2, y - 3, x, y - 4.5, x + .5, y - 5);
        cairo_move_to(cr, x + 2.5, y + 1.5); cairo_curve_to(cr, x + 2, y - 3, x + 1, y - 4.5, x + .5, y - 5);
        cairo_stroke(cr);
        cairo_arc(cr, x - 2.5, y + 2.5, 2, 0, 2 * G_PI);
        cairo_fill(cr);
        cairo_arc(cr, x + 2.5, y + 2.5, 2, 0, 2 * G_PI);
        cairo_fill(cr);
      }
    }
    if (vert) mm_text_draw_at(cr, c->label, x + 14, y - c->label->h / 2, mm_c(k, MM_SOFT), 0);
    else mm_text_draw(cr, c->label, x, y + rad + 5 + c->label->h / 2, mm_c(k, MM_SOFT));
    double ty = 0;
    for (int t = 0; t < c->ntags; t++) {
      MmText *tg = c->tag[t];
      if (vert) {
        double total = 0;
        for (int u = 0; u < c->ntags; u++) total += c->tag[u]->h + 6;
        git_tag(cr, k, tg, x - 13, y - total / 2 + ty + (tg->h + 4) / 2, -1);
      } else git_tag(cr, k, tg, x, y - rad - 6 - ty - (tg->h + 4) / 2, 0);
      ty += tg->h + 6;
    }
  }
}

void mm_git_free(MmGit *g) {
  if (!g) return;
  g_ptr_array_unref(g->commits);
  g_ptr_array_unref(g->branches);
  g_hash_table_unref(g->ids);
  g_free(g);
}

typedef struct {
  char *name;
  MmText *label;
  double in, out, v;
  int col, idx;
  double x, y, h;
  double oy, iy;
} SkNode;

typedef struct {
  int a, b;
  double v, w, sy, ty;
} SkLink;

struct MmSankey {
  GPtrArray *nodes;
  GArray *links;
  GHashTable *ids;
  int cols;
  double w, h, nw, k;
};

static void sk_node_free(gpointer p) {
  SkNode *n = p;
  g_free(n->name);
  mm_text_free(n->label);
  g_free(n);
}

static SkNode *SN(MmSankey *s, int i) { return s->nodes->pdata[i]; }

static gboolean csv_row(const char *s, char **f) {
  int n = 0;
  const char *p = s;
  for (;;) {
    if (n >= 3) return FALSE;
    while (*p == ' ') p++;
    GString *v = g_string_new(NULL);
    if (*p == '"') {
      p++;
      for (;;) {
        if (!*p) { g_string_free(v, TRUE); return FALSE; }
        if (*p == '"' && p[1] == '"') { g_string_append_c(v, '"'); p += 2; continue; }
        if (*p == '"') { p++; break; }
        g_string_append_c(v, *p++);
      }
      while (*p == ' ') p++;
      if (*p && *p != ',') { g_string_free(v, TRUE); return FALSE; }
    } else {
      while (*p && *p != ',') g_string_append_c(v, *p++);
    }
    f[n++] = g_strstrip(g_string_free(v, FALSE));
    if (!*p) break;
    p++;
  }
  return n == 3;
}

static int sk_node(MmSankey *s, const char *name) {
  int i = GPOINTER_TO_INT(g_hash_table_lookup(s->ids, name)) - 1;
  if (i >= 0) return i;
  if (s->nodes->len >= MM_MAX_NODES) return -1;
  SkNode *n = g_new0(SkNode, 1);
  n->name = g_strdup(name);
  n->idx = s->nodes->len;
  g_ptr_array_add(s->nodes, n);
  g_hash_table_insert(s->ids, g_strdup(name), GINT_TO_POINTER(s->nodes->len));
  return s->nodes->len - 1;
}

static int cmp_y(gconstpointer x, gconstpointer y) {
  const SkNode *a = *(SkNode *const *)x, *b = *(SkNode *const *)y;
  return a->y < b->y ? -1 : a->y > b->y ? 1 : a->idx - b->idx;
}

static double sk_room(const SkNode *n) { return MAX(n->h, n->label->h + 2); }
static double sk_top(const SkNode *n) { return n->y + n->h / 2 - sk_room(n) / 2; }

static void sk_collide(GPtrArray *col, double pad, double height) {
  g_ptr_array_sort(col, cmp_y);
  double y = 0;
  for (guint i = 0; i < col->len; i++) {
    SkNode *n = col->pdata[i];
    if (sk_top(n) < y) n->y += y - sk_top(n);
    y = sk_top(n) + sk_room(n) + pad;
  }
  y = height;
  for (int i = (int)col->len - 1; i >= 0; i--) {
    SkNode *n = col->pdata[i];
    if (sk_top(n) + sk_room(n) > y) n->y -= sk_top(n) + sk_room(n) - y;
    y = sk_top(n) - pad;
  }
  if (col->len && sk_top(col->pdata[0]) < 0) {
    y = 0;
    for (guint i = 0; i < col->len; i++) { SkNode *n = col->pdata[i]; if (sk_top(n) < y) n->y += y - sk_top(n); y = sk_top(n) + sk_room(n) + pad; }
  }
}

static char *sk_value(double v) {
  char b[48];
  if (fabs(v - round(v)) < 1e-9 && fabs(v) < 1e15) g_snprintf(b, sizeof b, "%.0f", v);
  else g_snprintf(b, sizeof b, "%.2f", v);
  return g_strdup(b);
}

MmSankey *mm_sankey_parse(MmSrc *src, MmErr *err) {
  MmSankey *s = g_new0(MmSankey, 1);
  s->nodes = g_ptr_array_new_with_free_func(sk_node_free);
  s->links = g_array_new(FALSE, TRUE, sizeof(SkLink));
  s->ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  for (guint i = 1; i < src->lines->len; i++) {
    MmLine *l = src->lines->pdata[i];
    char *f[3] = {0};
    gboolean ok = csv_row(l->s, f);
    char *e = NULL;
    double v = ok ? g_ascii_strtod(f[2], &e) : 0;
    ok = ok && e != f[2] && !*e && isfinite(v) && v >= 0 && *f[0] && *f[1];
    int a = ok ? sk_node(s, f[0]) : -1, b = ok ? sk_node(s, f[1]) : -1;
    for (int k = 0; k < 3; k++) g_free(f[k]);
    if (!ok) { err->why = OD_MERMAID_SYNTAX; err->line = l->line; goto bad; }
    if (a < 0 || b < 0 || s->links->len >= MM_MAX_EDGES) { err->why = OD_MERMAID_TOO_BIG; err->line = 0; goto bad; }
    if (a == b) { err->why = OD_MERMAID_SYNTAX; err->line = l->line; goto bad; }
    if (v <= 0) continue;
    SkLink lk = {a, b, v, 0, 0, 0};
    g_array_append_val(s->links, lk);
  }
  err->why = OD_MERMAID_SYNTAX;
  err->line = 0;
  if (!s->links->len) { err->why = OD_MERMAID_EMPTY; goto bad; }
  int nn = s->nodes->len;
  int *indeg = g_new0(int, nn), *queue = g_new(int, nn), qh = 0, qt = 0;
  for (guint i = 0; i < s->links->len; i++) indeg[g_array_index(s->links, SkLink, i).b]++;
  for (int i = 0; i < nn; i++) if (!indeg[i]) queue[qt++] = i;
  GPtrArray *out = g_ptr_array_new_with_free_func((GDestroyNotify)g_array_unref);
  for (int i = 0; i < nn; i++) g_ptr_array_add(out, g_array_new(FALSE, FALSE, sizeof(int)));
  for (guint i = 0; i < s->links->len; i++) { int li = i; g_array_append_val(out->pdata[g_array_index(s->links, SkLink, i).a], li); }
  while (qh < qt) {
    int x = queue[qh++];
    GArray *o = out->pdata[x];
    for (guint j = 0; j < o->len; j++) {
      SkLink *lk = &g_array_index(s->links, SkLink, g_array_index(o, int, j));
      SN(s, lk->b)->col = MAX(SN(s, lk->b)->col, SN(s, x)->col + 1);
      if (!--indeg[lk->b]) queue[qt++] = lk->b;
    }
  }
  gboolean loop = qt < nn;
  g_free(indeg);
  g_free(queue);
  if (loop) { g_ptr_array_unref(out); goto bad; }
  int cols = 0;
  for (int i = 0; i < nn; i++) cols = MAX(cols, SN(s, i)->col + 1);
  for (int i = 0; i < nn; i++) if (!((GArray *)out->pdata[i])->len) SN(s, i)->col = cols - 1;
  g_ptr_array_unref(out);
  s->cols = cols;
  for (guint i = 0; i < s->links->len; i++) {
    SkLink *lk = &g_array_index(s->links, SkLink, i);
    SN(s, lk->a)->out += lk->v;
    SN(s, lk->b)->in += lk->v;
  }
  GPtrArray **colv = g_new0(GPtrArray *, cols);
  for (int c = 0; c < cols; c++) colv[c] = g_ptr_array_new();
  double lw = 0;
  int most = 0;
  for (int i = 0; i < nn; i++) {
    SkNode *n = SN(s, i);
    n->v = MAX(n->in, n->out);
    char *vs = sk_value(n->v);
    MmText *nm = mm_text(n->name, -1, FALSE, MM_BASE * .92);
    char *mk = g_strdup_printf("%s\n<span size=\"smaller\">%s</span>", nm->markup, vs);
    n->label = mm_text_markup(mk, MM_BASE * .92);
    mm_text_free(nm);
    g_free(mk);
    g_free(vs);
    lw = MAX(lw, n->label->w);
    g_ptr_array_add(colv[n->col], n);
    most = MAX(most, (int)colv[n->col]->len);
  }
  const double pad = 10;
  s->nw = 12;
  s->h = 320;
  for (int c = 0; c < cols; c++) {
    double need = 0;
    for (guint i = 0; i < colv[c]->len; i++) need += ((SkNode *)colv[c]->pdata[i])->label->h + 2 + pad;
    s->h = MAX(s->h, need * 1.15);
  }
  (void)most;
  s->k = G_MAXDOUBLE;
  for (int c = 0; c < cols; c++) {
    double sum = 0;
    for (guint i = 0; i < colv[c]->len; i++) sum += ((SkNode *)colv[c]->pdata[i])->v;
    if (sum > 0) s->k = MIN(s->k, (s->h - pad * (colv[c]->len - 1)) / sum);
  }
  if (!(s->k > 0 && s->k < G_MAXDOUBLE)) s->k = 1;
  double gap = MAX(150, lw + 40);
  s->w = (cols - 1) * (gap + s->nw) + s->nw;
  if (cols == 1) s->w += lw + 20;
  for (int c = 0; c < cols; c++) {
    double y = 0;
    for (guint i = 0; i < colv[c]->len; i++) {
      SkNode *n = colv[c]->pdata[i];
      n->x = c * (gap + s->nw);
      n->h = MAX(n->v * s->k, 1);
      n->y = y;
      y += n->h + pad;
    }
    double extra = (s->h - (y - pad)) / 2;
    for (guint i = 0; i < colv[c]->len; i++) ((SkNode *)colv[c]->pdata[i])->y += MAX(extra, 0);
  }
  for (guint i = 0; i < s->links->len; i++) g_array_index(s->links, SkLink, i).w = g_array_index(s->links, SkLink, i).v * s->k;
  for (int it = 0; it < 8; it++) {
    double alpha = pow(.99, it) * .8;
    for (int dirn = 0; dirn < 2; dirn++) {
      for (int cc = 0; cc < cols; cc++) {
        int c = dirn ? cols - 1 - cc : cc;
        for (guint i = 0; i < colv[c]->len; i++) {
          SkNode *n = colv[c]->pdata[i];
          double sw = 0, sy = 0;
          for (guint j = 0; j < s->links->len; j++) {
            SkLink *lk = &g_array_index(s->links, SkLink, j);
            SkNode *o = dirn ? (lk->a == n->idx ? SN(s, lk->b) : NULL) : (lk->b == n->idx ? SN(s, lk->a) : NULL);
            if (!o) continue;
            sw += lk->v;
            sy += lk->v * (o->y + o->h / 2);
          }
          if (sw > 0) n->y += (sy / sw - n->h / 2 - n->y) * alpha;
        }
        sk_collide(colv[c], pad, s->h);
      }
    }
  }
  for (int c = 0; c < cols; c++) g_ptr_array_unref(colv[c]);
  g_free(colv);
  for (int i = 0; i < nn; i++) SN(s, i)->oy = SN(s, i)->iy = 0;
  GArray *idx = g_array_new(FALSE, FALSE, sizeof(int));
  for (guint i = 0; i < s->links->len; i++) { int v = i; g_array_append_val(idx, v); }
  for (int pass = 0; pass < 2; pass++) {
    for (guint i = 1; i < idx->len; i++)
      for (guint j = i; j > 0; j--) {
        SkLink *x = &g_array_index(s->links, SkLink, g_array_index(idx, int, j - 1));
        SkLink *y = &g_array_index(s->links, SkLink, g_array_index(idx, int, j));
        double kx = pass ? SN(s, x->a)->y : SN(s, x->b)->y, ky = pass ? SN(s, y->a)->y : SN(s, y->b)->y;
        if (kx <= ky) break;
        int t = g_array_index(idx, int, j - 1);
        g_array_index(idx, int, j - 1) = g_array_index(idx, int, j);
        g_array_index(idx, int, j) = t;
      }
    for (guint i = 0; i < idx->len; i++) {
      SkLink *lk = &g_array_index(s->links, SkLink, g_array_index(idx, int, i));
      if (!pass) { SkNode *a = SN(s, lk->a); lk->sy = a->y + a->oy + lk->w / 2; a->oy += lk->w; }
      else { SkNode *b = SN(s, lk->b); lk->ty = b->y + b->iy + lk->w / 2; b->iy += lk->w; }
    }
  }
  g_array_unref(idx);
  double top = G_MAXDOUBLE, bottom = -G_MAXDOUBLE;
  for (int i = 0; i < nn; i++) { top = MIN(top, SN(s, i)->y); bottom = MAX(bottom, SN(s, i)->y + SN(s, i)->h); }
  for (int i = 0; i < nn; i++) {
    SkNode *n = SN(s, i);
    top = MIN(top, n->y + n->h / 2 - n->label->h / 2);
    bottom = MAX(bottom, n->y + n->h / 2 + n->label->h / 2);
  }
  for (int i = 0; i < nn; i++) SN(s, i)->y -= top;
  for (guint i = 0; i < s->links->len; i++) { g_array_index(s->links, SkLink, i).sy -= top; g_array_index(s->links, SkLink, i).ty -= top; }
  s->h = bottom - top;
  err->why = OD_MERMAID_OK;
  return s;
bad:
  mm_sankey_free(s);
  return NULL;
}

void mm_sankey_size(MmSankey *s, double *w, double *h) {
  *w = s->w;
  *h = s->h;
}

static guint32 sk_color(MmSankey *s, const MmInk *k, int i) {
  int n;
  const guint32 *c = mm_series(&n);
  (void)s;
  return mm_c(k, c[i % n]);
}

void mm_sankey_draw(MmSankey *s, cairo_t *cr, const MmInk *k) {
  for (guint i = 0; i < s->links->len; i++) {
    SkLink *lk = &g_array_index(s->links, SkLink, i);
    SkNode *a = SN(s, lk->a), *b = SN(s, lk->b);
    double x0 = a->x + s->nw, x1 = b->x, xm = (x0 + x1) / 2, h = lk->w / 2;
    cairo_new_path(cr);
    cairo_move_to(cr, x0, lk->sy - h);
    cairo_curve_to(cr, xm, lk->sy - h, xm, lk->ty - h, x1, lk->ty - h);
    cairo_line_to(cr, x1, lk->ty + h);
    cairo_curve_to(cr, xm, lk->ty + h, xm, lk->sy + h, x0, lk->sy + h);
    cairo_close_path(cr);
    guint32 ca = sk_color(s, k, lk->a), cb = sk_color(s, k, lk->b);
    cairo_pattern_t *p = cairo_pattern_create_linear(x0, 0, x1, 0);
    cairo_pattern_add_color_stop_rgba(p, 0, (ca >> 16 & 255) / 255., (ca >> 8 & 255) / 255., (ca & 255) / 255., .5);
    cairo_pattern_add_color_stop_rgba(p, 1, (cb >> 16 & 255) / 255., (cb >> 8 & 255) / 255., (cb & 255) / 255., .5);
    cairo_set_source(cr, p);
    cairo_fill(cr);
    cairo_pattern_destroy(p);
  }
  for (guint i = 0; i < s->nodes->len; i++) {
    SkNode *n = SN(s, i);
    cairo_rectangle(cr, n->x, n->y, s->nw, n->h);
    mm_set(cr, sk_color(s, k, i), 1);
    cairo_fill(cr);
  }
  for (guint i = 0; i < s->nodes->len; i++) {
    SkNode *n = SN(s, i);
    gboolean right = n->x + s->nw / 2 < s->w / 2 || s->cols == 1;
    double tx = right ? n->x + s->nw + 7 : n->x - 7 - n->label->w, ty = n->y + n->h / 2 - n->label->h / 2;
    mm_round_rect(cr, tx - 3, ty, n->label->w + 6, n->label->h, 3);
    mm_set(cr, k->ground, .6);
    cairo_fill(cr);
    mm_text_draw_at(cr, n->label, tx, ty, mm_c(k, MM_INK), right ? 0 : 2);
  }
}

void mm_sankey_free(MmSankey *s) {
  if (!s) return;
  g_ptr_array_unref(s->nodes);
  g_array_unref(s->links);
  g_hash_table_unref(s->ids);
  g_free(s);
}

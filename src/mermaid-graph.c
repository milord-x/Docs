#include "mermaid-int.h"
#include <math.h>
#include <string.h>

enum { SH_RECT, SH_ROUND, SH_STADIUM, SH_SUB, SH_CYL, SH_CIRCLE, SH_DCIRCLE, SH_ASYM, SH_DIAMOND, SH_HEX, SH_PARA, SH_PARA_ALT,
       SH_TRAP, SH_TRAP_ALT, SH_START, SH_END, SH_BAR, SH_NOTE, SH_BOX, SH_TEXT, SH_CLUSTER, SH_DOC, SH_CHOICE, SH_SMALLCIRCLE,
       SH_C4, SH_C4_PERSON, SH_QUEUE };
enum { HEAD_NONE, HEAD_ARROW, HEAD_CIRCLE, HEAD_CROSS, HEAD_OPEN, HEAD_TRIANGLE, HEAD_DIAMOND, HEAD_ODIAMOND,
       HEAD_ONE = 10, HEAD_ZERO_ONE, HEAD_MANY, HEAD_ZERO_MANY, HEAD_ONE_MANY };
enum { ST_SOLID, ST_DOTTED, ST_THICK, ST_HIDDEN };
enum { DIR_TB, DIR_BT, DIR_LR, DIR_RL };

typedef struct {
  guint32 fill, stroke, color;
  gboolean has_fill, has_stroke, has_color, dashed;
  double width;
} Style;

typedef struct {
  char *id;
  int shape;
  MmText *label;
  MmText *note;
  GPtrArray *parts;
  GPtrArray *cells;
  int cols;
  double colw[4];
  Style st;
  char *classes;
  int cluster;
  int is_cluster;
  gboolean shaped;
  double w, h, x, y;
  int loops;
} Node;

typedef struct {
  int a, b;
  MmText *label, *la, *lb;
  int style, ha, hb, minlen;
  guint32 color;
  gboolean has_color;
  double width;
  GArray *pts;
  double lx, ly;
  gboolean label_set;
  int exit_a, exit_b;
  int scope;
} Edge;

typedef struct {
  char *id;
  MmText *title;
  int parent, node, dir, depth;
  Style st;
  double x, y, w, h;
  double ox, oy;
  double cw, ch;
} Cluster;

struct MmGraph {
  int kind, dir;
  GPtrArray *nodes, *edges, *clusters;
  GHashTable *ids;
  GHashTable *classdefs;
  GHashTable *link_styles;
  int stack[MM_MAX_DEPTH + 1], depth;
  double w, h;
  int dummies;
  MmErr *err;
  int line;
  gboolean bad;
};

static Node *N(MmGraph *g, int i) { return g->nodes->pdata[i]; }
static Edge *E(MmGraph *g, int i) { return g->edges->pdata[i]; }
static Cluster *C(MmGraph *g, int i) { return g->clusters->pdata[i]; }

static void node_free(gpointer p) {
  Node *n = p;
  g_free(n->id);
  mm_text_free(n->label);
  mm_text_free(n->note);
  if (n->parts) g_ptr_array_unref(n->parts);
  if (n->cells) g_ptr_array_unref(n->cells);
  g_free(n->classes);
  g_free(n);
}
static void edge_free(gpointer p) {
  Edge *e = p;
  mm_text_free(e->label);
  mm_text_free(e->la);
  mm_text_free(e->lb);
  if (e->pts) g_array_unref(e->pts);
  g_free(e);
}
static void cluster_free(gpointer p) {
  Cluster *c = p;
  g_free(c->id);
  mm_text_free(c->title);
  g_free(c);
}

static void fail(MmGraph *g, int why) {
  if (g->bad) return;
  g->bad = TRUE;
  g->err->why = why;
  g->err->line = why == OD_MERMAID_SYNTAX ? g->line : 0;
}

static int cur_cluster(MmGraph *g) { return g->depth ? g->stack[g->depth - 1] : -1; }

static gboolean inside(MmGraph *g, int c, int anc) {
  for (int k = 0; c >= 0 && k <= MM_MAX_DEPTH + 2; k++, c = C(g, c)->parent) if (c == anc) return TRUE;
  return FALSE;
}

static int node_get(MmGraph *g, const char *id, int len) {
  char *key = g_strndup(id, len);
  int i = GPOINTER_TO_INT(g_hash_table_lookup(g->ids, key)) - 1;
  if (i >= 0) {
    g_free(key);
    Node *n = N(g, i);
    int c = cur_cluster(g);
    if (c >= 0 && n->cluster < 0 && !(n->is_cluster && inside(g, c, n->is_cluster - 1))) n->cluster = c;
    return i;
  }
  if (g->nodes->len >= MM_MAX_NODES) { g_free(key); fail(g, OD_MERMAID_TOO_BIG); return -1; }
  Node *n = g_new0(Node, 1);
  n->id = key;
  n->cluster = cur_cluster(g);
  n->shape = g->kind == MM_STATE ? SH_ROUND : g->kind == MM_CLASS || g->kind == MM_ER ? SH_BOX : SH_RECT;
  g_ptr_array_add(g->nodes, n);
  g_hash_table_insert(g->ids, g_strdup(key), GINT_TO_POINTER(g->nodes->len));
  return g->nodes->len - 1;
}

static Edge *edge_add(MmGraph *g, int a, int b) {
  if (a < 0 || b < 0) return NULL;
  if (g->edges->len >= MM_MAX_EDGES) { fail(g, OD_MERMAID_TOO_BIG); return NULL; }
  Edge *e = g_new0(Edge, 1);
  e->a = a;
  e->b = b;
  e->minlen = 1;
  e->hb = HEAD_ARROW;
  g_ptr_array_add(g->edges, e);
  return e;
}

static int cluster_add(MmGraph *g, const char *id, const char *title, gboolean md) {
  if (g->depth >= MM_MAX_DEPTH) { fail(g, OD_MERMAID_TOO_BIG); return -1; }
  int node = node_get(g, id, strlen(id));
  if (node < 0) return -1;
  Node *n = N(g, node);
  if (n->is_cluster) {
    int k = n->is_cluster - 1;
    if (inside(g, cur_cluster(g), k)) { fail(g, OD_MERMAID_SYNTAX); return -1; }
    g->stack[g->depth++] = k;
    return k;
  }
  Cluster *c = g_new0(Cluster, 1);
  c->id = g_strdup(id);
  c->parent = cur_cluster(g);
  c->node = node;
  c->dir = -1;
  c->depth = g->depth;
  if (title && *title) c->title = mm_text(title, -1, md, MM_BASE);
  g_ptr_array_add(g->clusters, c);
  n->is_cluster = g->clusters->len;
  n->shape = SH_CLUSTER;
  n->cluster = c->parent;
  g->stack[g->depth++] = g->clusters->len - 1;
  return g->clusters->len - 1;
}

static void style_parse(Style *st, const char *s) {
  int depth = 0;
  const char *from = s;
  for (const char *p = s;; p++) {
    if (*p == '(') depth++;
    else if (*p == ')') depth = MAX(0, depth - 1);
    if (*p && (*p != ',' || depth)) continue;
    char *item = g_strstrip(g_strndup(from, p - from));
    char *colon = strchr(item, ':');
    if (colon) {
      *colon = 0;
      char *k = g_strstrip(item), *v = g_strstrip(colon + 1);
      size_t vl = strlen(v);
      if (vl && v[vl - 1] == ';') v[vl - 1] = 0;
      guint32 c;
      if (!strcmp(k, "fill") && mm_color(v, &c)) { st->fill = c; st->has_fill = TRUE; }
      else if (!strcmp(k, "fill") && !strcmp(v, "none")) { st->has_fill = TRUE; st->fill = G_MAXUINT32; }
      else if (!strcmp(k, "stroke") && mm_color(v, &c)) { st->stroke = c; st->has_stroke = TRUE; }
      else if (!strcmp(k, "color") && mm_color(v, &c)) { st->color = c; st->has_color = TRUE; }
      else if (!strcmp(k, "stroke-width")) st->width = CLAMP(g_ascii_strtod(v, NULL), 0, 12);
      else if (!strcmp(k, "stroke-dasharray")) st->dashed = TRUE;
    }
    g_free(item);
    if (!*p) break;
    from = p + 1;
  }
}

static void style_merge(Style *to, const Style *from) {
  if (from->has_fill) { to->fill = from->fill; to->has_fill = TRUE; }
  if (from->has_stroke) { to->stroke = from->stroke; to->has_stroke = TRUE; }
  if (from->has_color) { to->color = from->color; to->has_color = TRUE; }
  if (from->width > 0) to->width = from->width;
  if (from->dashed) to->dashed = TRUE;
}

static void classdef(MmGraph *g, const char *rest) {
  const char *sp = strchr(rest, ' ');
  if (!sp) return;
  char *names = g_strndup(rest, sp - rest);
  char **v = g_strsplit(names, ",", -1);
  for (char **n = v; *n; n++) {
    Style *st = g_new0(Style, 1);
    style_parse(st, sp + 1);
    g_hash_table_replace(g->classdefs, g_strdup(g_strstrip(*n)), st);
  }
  g_strfreev(v);
  g_free(names);
}

static void add_class(MmGraph *g, int node, const char *name, int len) {
  if (node < 0 || len <= 0 || len > 100) return;
  Node *n = N(g, node);
  char *c = g_strndup(name, len);
  char *was = n->classes;
  n->classes = was ? g_strconcat(was, " ", c, NULL) : g_strdup(c);
  g_free(was);
  g_free(c);
  if (strlen(n->classes) > 400) n->classes[400] = 0;
}

static void class_stmt(MmGraph *g, const char *rest) {
  const char *sp = strrchr(rest, ' ');
  if (!sp) return;
  char *ids = g_strndup(rest, sp - rest);
  char **v = g_strsplit(ids, ",", -1);
  for (char **n = v; *n; n++) {
    char *id = g_strstrip(*n);
    if (*id) add_class(g, node_get(g, id, strlen(id)), sp + 1, strlen(sp + 1));
  }
  g_strfreev(v);
  g_free(ids);
}

static void style_stmt(MmGraph *g, const char *rest) {
  const char *sp = strchr(rest, ' ');
  if (!sp) return;
  int n = node_get(g, rest, sp - rest);
  if (n < 0) return;
  Node *x = N(g, n);
  Style st = {0};
  style_parse(&st, sp + 1);
  style_merge(&x->st, &st);
  if (x->is_cluster) style_merge(&C(g, x->is_cluster - 1)->st, &st);
}

static void link_style(MmGraph *g, const char *rest) {
  const char *sp = strchr(rest, ' ');
  if (!sp) return;
  char *which = g_strndup(rest, sp - rest);
  char **v = g_strsplit(which, ",", -1);
  for (char **n = v; *n && g_hash_table_size(g->link_styles) < MM_MAX_EDGES; n++) {
    Style *st = g_new0(Style, 1);
    style_parse(st, sp + 1);
    int k = !strcmp(*n, "default") ? -1 : atoi(*n);
    g_hash_table_replace(g->link_styles, GINT_TO_POINTER(k), st);
  }
  g_strfreev(v);
  g_free(which);
}

static int parse_dir(const char *s) {
  while (*s == ' ') s++;
  if (!strncmp(s, "LR", 2)) return DIR_LR;
  if (!strncmp(s, "RL", 2)) return DIR_RL;
  if (!strncmp(s, "BT", 2)) return DIR_BT;
  if (!strncmp(s, "TB", 2) || !strncmp(s, "TD", 2)) return DIR_TB;
  if (*s == '>') return DIR_LR;
  if (*s == '<') return DIR_RL;
  if (*s == '^') return DIR_BT;
  if (*s == 'v') return DIR_TB;
  return -1;
}

static gboolean kw(const char *s, const char *w) {
  size_t n = strlen(w);
  return !strncmp(s, w, n) && (!s[n] || s[n] == ' ');
}

static const char *skip_sp(const char *p) { while (*p == ' ') p++; return p; }

static gboolean link_start(const char *p) {
  if ((p[0] == '-' && (p[1] == '-' || p[1] == '.')) || (p[0] == '=' && p[1] == '=') || (p[0] == '~' && p[1] == '~' && p[2] == '~')) return TRUE;
  if ((p[0] == '<' || p[0] == 'o' || p[0] == 'x') && ((p[1] == '-' && (p[2] == '-' || p[2] == '.')) || (p[1] == '=' && p[2] == '='))) return p[0] == '<';
  return FALSE;
}

static gboolean id_char(const char *p) {
  unsigned char c = *p;
  if (!c || c == ' ' || strchr("[](){}<>|&;\":,", c)) return FALSE;
  if (c == '-' || c == '=' || c == '.' || c == '~') return !link_start(p);
  if (c == '@' && p[1] == '{') return FALSE;
  return TRUE;
}

typedef struct { const char *open, *close; int shape; } Opener;
static const Opener openers[] = {
  {"(((", ")))", SH_DCIRCLE}, {"((", "))", SH_CIRCLE}, {"([", "])", SH_STADIUM}, {"[[", "]]", SH_SUB}, {"[(", ")]", SH_CYL},
  {"[/", "/]", SH_PARA}, {"[\\", "\\]", SH_PARA_ALT}, {"{{", "}}", SH_HEX}, {"(", ")", SH_ROUND}, {"[", "]", SH_RECT},
  {"{", "}", SH_DIAMOND}, {">", "]", SH_ASYM}};

static int shape_name(const char *v) {
  static const struct { const char *n; int s; } names[] = {
    {"rect", SH_RECT}, {"proc", SH_RECT}, {"process", SH_RECT}, {"rectangle", SH_RECT}, {"rounded", SH_ROUND}, {"event", SH_ROUND},
    {"stadium", SH_STADIUM}, {"pill", SH_STADIUM}, {"terminal", SH_STADIUM}, {"subproc", SH_SUB}, {"subprocess", SH_SUB},
    {"fr-rect", SH_SUB}, {"cyl", SH_CYL}, {"database", SH_CYL}, {"db", SH_CYL}, {"circle", SH_CIRCLE}, {"circ", SH_CIRCLE},
    {"dbl-circ", SH_DCIRCLE}, {"double-circle", SH_DCIRCLE}, {"diam", SH_DIAMOND}, {"diamond", SH_DIAMOND}, {"decision", SH_DIAMOND},
    {"question", SH_DIAMOND}, {"hex", SH_HEX}, {"hexagon", SH_HEX}, {"prepare", SH_HEX}, {"lean-r", SH_PARA}, {"in-out", SH_PARA},
    {"lean-l", SH_PARA_ALT}, {"out-in", SH_PARA_ALT}, {"trap-b", SH_TRAP}, {"priority", SH_TRAP}, {"trapezoid", SH_TRAP},
    {"trap-t", SH_TRAP_ALT}, {"manual", SH_TRAP_ALT}, {"doc", SH_DOC}, {"document", SH_DOC}, {"text", SH_TEXT},
    {"odd", SH_ASYM}, {"sm-circ", SH_START}, {"start", SH_START}, {"fr-circ", SH_END}, {"stop", SH_END}, {"fork", SH_BAR},
    {"join", SH_BAR}, {"notch-rect", SH_RECT}, {"card", SH_RECT}, {"delay", SH_STADIUM}};
  for (guint i = 0; i < G_N_ELEMENTS(names); i++) if (!strcmp(v, names[i].n)) return names[i].s;
  return SH_RECT;
}

static const char *at_props(MmGraph *g, Node *n, const char *p) {
  const char *e = strchr(p, '}');
  if (!e) { fail(g, OD_MERMAID_SYNTAX); return p + strlen(p); }
  char *body = g_strndup(p + 2, e - p - 2);
  char **v = g_strsplit(body, ",", -1);
  for (char **it = v; *it; it++) {
    char *c = strchr(*it, ':');
    if (!c) continue;
    *c = 0;
    char *k = g_strstrip(*it), *val = g_strstrip(c + 1);
    if (!strcmp(k, "shape")) { n->shape = shape_name(val); n->shaped = TRUE; }
    else if (!strcmp(k, "label")) {
      gboolean md;
      char *l = mm_unquote(val, strlen(val), &md);
      mm_text_free(n->label);
      n->label = mm_text(l, -1, md, MM_BASE);
      n->shaped = TRUE;
      g_free(l);
    }
  }
  g_strfreev(v);
  g_free(body);
  return e + 1;
}

static const char *flow_node(MmGraph *g, const char *p, int *out) {
  *out = -1;
  p = skip_sp(p);
  const char *id = p;
  while (id_char(p)) p = g_utf8_next_char(p);
  if (p == id) { fail(g, OD_MERMAID_SYNTAX); return p; }
  int n = node_get(g, id, p - id);
  if (n < 0) return p;
  *out = n;
  Node *x = N(g, n);
  if (p[0] == '@' && p[1] == '{') p = at_props(g, x, p);
  for (guint i = 0; i < G_N_ELEMENTS(openers); i++) {
    const Opener *o = &openers[i];
    size_t ol = strlen(o->open);
    if (strncmp(p, o->open, ol)) continue;
    const char *t = p + ol, *te, *after;
    int shape = o->shape;
    if (*skip_sp(t) == '"') {
      t = skip_sp(t);
      const char *q = strchr(t + 1, '"');
      if (!q) { fail(g, OD_MERMAID_SYNTAX); return p + strlen(p); }
      te = q + 1;
      after = skip_sp(te);
    } else {
      te = NULL;
      after = NULL;
    }
    const char *close = NULL;
    if (shape == SH_PARA || shape == SH_PARA_ALT) {
      const char *s = after ? after : t;
      const char *a = strstr(s, "/]"), *b = strstr(s, "\\]");
      if (a && (!b || a < b)) { close = a; shape = shape == SH_PARA ? SH_PARA : SH_TRAP_ALT; }
      else if (b) { close = b; shape = shape == SH_PARA ? SH_TRAP : SH_PARA_ALT; }
      if (close && after && close != after) close = NULL;
      if (close) {
        if (!te) te = close;
        p = close + 2;
      }
    } else {
      size_t cl = strlen(o->close);
      if (after) close = !strncmp(after, o->close, cl) ? after : NULL;
      else {
        int depth = 0;
        for (const char *s = t; *s; s++) {
          if (!strncmp(s, o->close, cl) && depth == 0) { close = s; break; }
          if (*s == o->open[0]) depth++;
          else if (*s == o->close[0] && depth) depth--;
        }
      }
      if (close) {
        if (!te) te = close;
        p = close + cl;
      }
    }
    if (!close) { fail(g, OD_MERMAID_SYNTAX); return t + strlen(t); }
    gboolean md;
    char *text = mm_unquote(t, te - t, &md);
    mm_text_free(x->label);
    x->label = mm_text(text, -1, md, MM_BASE);
    g_free(text);
    if (!x->is_cluster) x->shape = shape;
    x->shaped = TRUE;
    break;
  }
  if (p[0] == ':' && p[1] == ':' && p[2] == ':') {
    p += 3;
    const char *c = p;
    while (*p && *p != ' ' && *p != ';' && !link_start(p) && *p != '&') p++;
    add_class(g, n, c, p - c);
  }
  return p;
}

static const char *flow_group(MmGraph *g, const char *p, GArray *ids) {
  g_array_set_size(ids, 0);
  for (int k = 0; k < 200; k++) {
    int n;
    p = flow_node(g, p, &n);
    if (g->bad) return p;
    g_array_append_val(ids, n);
    p = skip_sp(p);
    if (*p != '&') break;
    p++;
  }
  return p;
}

typedef struct { int style, ha, hb, minlen; char *label; gboolean md; } Link;

static const char *link_run(const char *p, Link *l, gboolean opening) {
  if (*p == '<') { l->ha = HEAD_ARROW; p++; }
  else if ((*p == 'o' || *p == 'x') && (p[1] == '-' || p[1] == '=' || p[1] == '.')) { l->ha = *p == 'o' ? HEAD_CIRCLE : HEAD_CROSS; p++; }
  const char *r = p;
  int dot = 0, eq = 0, tilde = 0;
  while (*p == '-' || *p == '.' || *p == '=' || *p == '~') {
    if (*p == '.') dot++; else if (*p == '=') eq++; else if (*p == '~') tilde++;
    p++;
  }
  int len = p - r;
  l->hb = HEAD_NONE;
  if (*p == '>') { l->hb = HEAD_ARROW; p++; }
  else if ((*p == 'o' || *p == 'x') && (p[1] == ' ' || p[1] == '|' || !p[1])) { l->hb = *p == 'o' ? HEAD_CIRCLE : HEAD_CROSS; p++; }
  l->style = tilde ? ST_HIDDEN : dot ? ST_DOTTED : eq ? ST_THICK : ST_SOLID;
  int extra = dot ? dot - 1 : l->hb ? len - 2 : len - 3;
  if (opening) extra = 0;
  l->minlen = 1 + CLAMP(extra, 0, 4);
  return p;
}

static const char *flow_link(MmGraph *g, const char *p, Link *l) {
  memset(l, 0, sizeof *l);
  p = skip_sp(p);
  if (!link_start(p) && !((*p == 'o' || *p == 'x') && (p[1] == '-' || p[1] == '='))) { fail(g, OD_MERMAID_SYNTAX); return p; }
  const char *start = p;
  p = link_run(p, l, FALSE);
  int run = p - start - (l->ha ? 1 : 0) - (l->hb ? 1 : 0);
  if (!l->hb && run == 2 && *p == ' ' && l->style != ST_HIDDEN) {
    const char *open = start + (l->ha ? 1 : 0);
    const char *want = open[0] == '=' ? "==" : open[1] == '.' ? ".-" : "--";
    const char *t = p, *c = NULL;
    for (const char *s = t + 1; *s; s++) if (!strncmp(s, want, 2)) { c = s; break; }
    if (c) {
      if (want[0] == '.') c++;
      const char *cs = want[0] == '.' ? c - 1 : c;
      int ha = l->ha;
      Link tail = {0};
      const char *q = link_run(cs, &tail, FALSE);
      l->hb = tail.hb;
      l->ha = ha;
      l->minlen = tail.minlen;
      l->label = mm_unquote(t, cs - t, &l->md);
      p = q;
    }
  }
  p = skip_sp(p);
  if (*p == '|') {
    const char *e = strchr(p + 1, '|');
    if (!e) { fail(g, OD_MERMAID_SYNTAX); return p + strlen(p); }
    g_free(l->label);
    l->label = mm_unquote(p + 1, e - p - 1, &l->md);
    p = e + 1;
  }
  return p;
}

static void flow_chain(MmGraph *g, const char *p) {
  GArray *from = g_array_new(FALSE, FALSE, sizeof(int)), *to = g_array_new(FALSE, FALSE, sizeof(int));
  p = flow_group(g, p, from);
  for (int k = 0; !g->bad && k < 400; k++) {
    p = skip_sp(p);
    if (!*p) break;
    Link l;
    p = flow_link(g, p, &l);
    if (g->bad) { g_free(l.label); break; }
    p = flow_group(g, p, to);
    if (g->bad) { g_free(l.label); break; }
    for (guint i = 0; i < from->len; i++)
      for (guint j = 0; j < to->len; j++) {
        Edge *e = edge_add(g, g_array_index(from, int, i), g_array_index(to, int, j));
        if (!e) break;
        e->style = l.style;
        e->ha = l.ha;
        e->hb = l.hb;
        e->minlen = l.minlen;
        if (l.label && *l.label) e->label = mm_text(l.label, -1, l.md, MM_BASE * .93);
      }
    g_free(l.label);
    GArray *t = from;
    from = to;
    to = t;
  }
  g_array_unref(from);
  g_array_unref(to);
}

static void flow_stmt(MmGraph *g, const char *s) {
  if (kw(s, "subgraph")) {
    const char *r = skip_sp(s + 8);
    gboolean md = FALSE;
    char *id, *title;
    const char *br = strchr(r, '[');
    if (*r == '"') { title = mm_unquote(r, strlen(r), &md); id = g_strdup(title); }
    else if (br && br > r) {
      const char *e = strrchr(br, ']');
      id = g_strstrip(g_strndup(r, br - r));
      title = mm_unquote(br + 1, (e ? e : br + strlen(br)) - br - 1, &md);
    } else { id = g_strdup(r); title = g_strdup(r); }
    if (!*id) { g_free(id); id = g_strdup_printf("subgraph %u", g->clusters->len); }
    cluster_add(g, id, title, md);
    g_free(id);
    g_free(title);
  } else if (!strcmp(s, "end")) {
    if (g->depth) g->depth--;
    else fail(g, OD_MERMAID_SYNTAX);
  } else if (kw(s, "direction")) {
    int d = parse_dir(s + 9);
    if (d >= 0 && g->depth) C(g, cur_cluster(g))->dir = d;
    else if (d >= 0) g->dir = d;
  } else if (kw(s, "classDef")) classdef(g, skip_sp(s + 8));
  else if (kw(s, "class")) class_stmt(g, skip_sp(s + 5));
  else if (kw(s, "style")) style_stmt(g, skip_sp(s + 5));
  else if (kw(s, "linkStyle")) link_style(g, skip_sp(s + 9));
  else if (kw(s, "click") || g_str_has_prefix(s, "accTitle") || g_str_has_prefix(s, "accDescr") || kw(s, "title")) return;
  else flow_chain(g, s);
}

static int state_point(MmGraph *g, gboolean end) {
  int c = cur_cluster(g);
  char *id = g_strdup_printf("\x01%s%d", end ? "end" : "start", c);
  int n = node_get(g, id, strlen(id));
  g_free(id);
  if (n >= 0) N(g, n)->shape = end ? SH_END : SH_START;
  return n;
}

static int state_ref(MmGraph *g, const char *s, int len, gboolean end) {
  while (len > 0 && s[len - 1] == ' ') len--;
  while (len > 0 && *s == ' ') { s++; len--; }
  if (len == 3 && !strncmp(s, "[*]", 3)) return state_point(g, end);
  const char *cls = g_strstr_len(s, len, ":::");
  int n = node_get(g, s, cls ? cls - s : len);
  if (cls && n >= 0) add_class(g, n, cls + 3, s + len - cls - 3);
  return n;
}

static void add_part(Node *n, const char *text, gboolean md) {
  if (!n->parts) n->parts = g_ptr_array_new_with_free_func((GDestroyNotify)mm_text_free);
  if (n->parts->len < 40) g_ptr_array_add(n->parts, mm_text(text, -1, md, MM_BASE * .93));
}

static int note_add(MmGraph *g, int target, const char *text, int side) {
  char *id = g_strdup_printf("\x01note%u", g->nodes->len);
  int n = node_get(g, id, strlen(id));
  g_free(id);
  if (n < 0) return -1;
  Node *x = N(g, n);
  x->shape = SH_NOTE;
  x->label = mm_text(text, -1, FALSE, MM_BASE * .93);
  x->shaped = TRUE;
  if (target >= 0) {
    Edge *e = side ? edge_add(g, target, n) : edge_add(g, n, target);
    if (e) { e->style = ST_DOTTED; e->hb = HEAD_NONE; }
  }
  return n;
}

typedef struct { GString *note; int target, side; } Pending;

static void state_stmt(MmGraph *g, const char *s, Pending *pn) {
  if (pn->note) {
    if (!strcmp(s, "end note")) { note_add(g, pn->target, pn->note->str, pn->side); g_string_free(pn->note, TRUE); pn->note = NULL; }
    else if (pn->note->len < MM_MAX_LABEL) { if (pn->note->len) g_string_append(pn->note, "<br>"); g_string_append(pn->note, s); }
    return;
  }
  if (kw(s, "direction")) {
    int d = parse_dir(s + 9);
    if (d >= 0 && g->depth) C(g, cur_cluster(g))->dir = d;
    else if (d >= 0) g->dir = d;
    return;
  }
  if (kw(s, "classDef")) { classdef(g, skip_sp(s + 8)); return; }
  if (kw(s, "class")) { class_stmt(g, skip_sp(s + 5)); return; }
  if (kw(s, "style")) { style_stmt(g, skip_sp(s + 5)); return; }
  if (!strcmp(s, "--") || g_str_has_prefix(s, "accTitle") || g_str_has_prefix(s, "accDescr") || kw(s, "hide") || kw(s, "scale")) return;
  if (!strcmp(s, "}")) { if (g->depth) g->depth--; else fail(g, OD_MERMAID_SYNTAX); return; }
  if (kw(s, "note")) {
    const char *r = skip_sp(s + 4);
    int side = 1;
    if (g_str_has_prefix(r, "left of ")) { side = 0; r += 8; }
    else if (g_str_has_prefix(r, "right of ")) r += 9;
    else { fail(g, OD_MERMAID_SYNTAX); return; }
    r = skip_sp(r);
    const char *colon = strchr(r, ':');
    int target = state_ref(g, r, colon ? colon - r : (int)strlen(r), FALSE);
    if (colon) note_add(g, target, skip_sp(colon + 1), side);
    else { pn->note = g_string_new(NULL); pn->target = target; pn->side = side; }
    return;
  }
  if (kw(s, "state")) {
    const char *r = skip_sp(s + 5);
    char *name = NULL;
    if (*r == '"') {
      const char *q = strchr(r + 1, '"');
      if (!q) { fail(g, OD_MERMAID_SYNTAX); return; }
      name = g_strndup(r + 1, q - r - 1);
      r = skip_sp(q + 1);
      if (g_str_has_prefix(r, "as ")) r = skip_sp(r + 3);
    }
    const char *e = r;
    while (*e && *e != ' ' && *e != '{' && strncmp(e, "<<", 2) && *e != ':') e++;
    int n = node_get(g, r, e - r);
    if (n < 0) { g_free(name); return; }
    Node *x = N(g, n);
    if (name) { mm_text_free(x->label); x->label = mm_text(name, -1, FALSE, MM_BASE); x->shaped = TRUE; }
    g_free(name);
    e = skip_sp(e);
    if (g_str_has_prefix(e, "<<fork>>") || g_str_has_prefix(e, "<<join>>")) x->shape = SH_BAR;
    else if (g_str_has_prefix(e, "<<choice>>")) x->shape = SH_CHOICE;
    else if (*e == ':') add_part(x, skip_sp(e + 1), FALSE);
    if (strchr(e, '{')) {
      char *id = g_strndup(r, strcspn(r, " {"));
      char *title = x->label ? NULL : g_strdup(id);
      cluster_add(g, id, title ? title : "", FALSE);
      if (!title && x->is_cluster) { Cluster *c = C(g, x->is_cluster - 1); c->title = x->label; x->label = NULL; }
      g_free(title);
      g_free(id);
    }
    return;
  }
  const char *arrow = strstr(s, "-->");
  if (arrow) {
    const char *rest = arrow + 3, *colon = strchr(rest, ':');
    int a = state_ref(g, s, arrow - s, FALSE);
    int b = state_ref(g, rest, colon ? colon - rest : (int)strlen(rest), TRUE);
    Edge *e = edge_add(g, a, b);
    if (e && colon && *skip_sp(colon + 1)) e->label = mm_text(skip_sp(colon + 1), -1, FALSE, MM_BASE * .93);
    return;
  }
  const char *colon = strchr(s, ':');
  if (colon) {
    int n = state_ref(g, s, colon - s, FALSE);
    if (n >= 0) add_part(N(g, n), skip_sp(colon + 1), FALSE);
    return;
  }
  int n = state_ref(g, s, strlen(s), FALSE);
  (void)n;
}

static const char *class_rel(const char *s, int *ha, int *hb, int *style, int *len) {
  for (const char *p = s; *p; p++) {
    if (*p == '"') { const char *q = strchr(p + 1, '"'); if (!q) return NULL; p = q; continue; }
    const char *q = p;
    int a = HEAD_NONE, b = HEAD_NONE;
    if (!strncmp(q, "<|", 2)) { a = HEAD_TRIANGLE; q += 2; }
    else if (*q == '*' && (q[1] == '-' || q[1] == '.')) { a = HEAD_DIAMOND; q++; }
    else if (*q == 'o' && (q[1] == '-' || q[1] == '.') && (q[2] == '-' || q[2] == '.') && (q == s || q[-1] == ' ')) { a = HEAD_ODIAMOND; q++; }
    else if (*q == '<' && (q[1] == '-' || q[1] == '.')) { a = HEAD_OPEN; q++; }
    if (!((q[0] == '-' && q[1] == '-') || (q[0] == '.' && q[1] == '.'))) continue;
    int st = q[0] == '.' ? ST_DOTTED : ST_SOLID;
    q += 2;
    if (!strncmp(q, "|>", 2)) { b = HEAD_TRIANGLE; q += 2; }
    else if (*q == '*') { b = HEAD_DIAMOND; q++; }
    else if (*q == 'o' && (q[1] == ' ' || q[1] == '"' || !q[1])) { b = HEAD_ODIAMOND; q++; }
    else if (*q == '>') { b = HEAD_OPEN; q++; }
    *ha = a;
    *hb = b;
    *style = st;
    *len = q - p;
    return p;
  }
  return NULL;
}

static int class_name(MmGraph *g, const char *s, int len) {
  while (len > 0 && s[len - 1] == ' ') len--;
  while (len > 0 && *s == ' ') { s++; len--; }
  if (len <= 0) { fail(g, OD_MERMAID_SYNTAX); return -1; }
  char *id = g_strndup(s, len);
  char *t = strchr(id, '~');
  int idlen = t ? t - id : len;
  const char *cls = g_strstr_len(id, idlen, ":::");
  if (cls) idlen = cls - id;
  int n = node_get(g, id, idlen);
  if (n >= 0 && t && !N(g, n)->shaped) {
    GString *o = g_string_new(NULL);
    gboolean open = FALSE;
    for (char *c = id; *c; c++) if (*c == '~') { g_string_append_c(o, open ? '>' : '<'); open = !open; } else g_string_append_c(o, *c);
    char *esc = g_markup_escape_text(o->str, -1);
    char *b = g_strdup_printf("<b>%s</b>", esc);
    N(g, n)->label = mm_text_markup(b, MM_BASE);
    N(g, n)->shaped = TRUE;
    g_free(b);
    g_free(esc);
    g_string_free(o, TRUE);
  }
  if (n >= 0 && cls) add_class(g, n, cls + 3, strlen(cls + 3));
  g_free(id);
  return n;
}

static void class_member(Node *n, const char *m) {
  m = skip_sp(m);
  if (!*m) return;
  if (g_str_has_prefix(m, "<<")) {
    const char *e = strstr(m, ">>");
    char *a = g_strndup(m + 2, e ? e - m - 2 : (long)strlen(m + 2));
    char *t = g_strdup_printf("«%s»", a);
    mm_text_free(n->note);
    n->note = mm_text(t, -1, FALSE, MM_BASE * .86);
    g_free(t);
    g_free(a);
    return;
  }
  if (!n->parts) {
    n->parts = g_ptr_array_new_with_free_func((GDestroyNotify)mm_text_free);
    g_ptr_array_add(n->parts, mm_text_markup("", MM_BASE * .93));
    g_ptr_array_add(n->parts, mm_text_markup("", MM_BASE * .93));
  }
  gboolean method = strchr(m, '(') != NULL;
  MmText *t = n->parts->pdata[method];
  if (strlen(t->markup) > 4 * MM_MAX_LABEL) return;
  size_t l = strlen(m);
  char *body = g_strdup(m);
  const char *open = "", *close = "";
  if (l > 1 && (body[l - 1] == '$' || body[l - 1] == '*')) { open = body[l - 1] == '$' ? "<u>" : "<i>"; close = body[l - 1] == '$' ? "</u>" : "</i>"; body[l - 1] = 0; }
  for (char *c = body; *c; c++) if (*c == '~') *c = '<';
  gboolean gt = FALSE;
  for (char *c = body; *c; c++) if (*c == '<' && strchr(m, '~')) { if (gt) *c = '>'; gt = !gt; }
  char *esc = g_markup_escape_text(body, -1);
  char *mk = g_strdup_printf("%s%s%s%s%s", t->markup, *t->markup ? "\n" : "", open, esc, close);
  MmText *nt = mm_text_markup(mk, MM_BASE * .93);
  mm_text_free(t);
  n->parts->pdata[method] = nt;
  g_free(mk);
  g_free(esc);
  g_free(body);
}

typedef struct { int open; } ClassBlock;

static void class_stmt_line(MmGraph *g, const char *s, ClassBlock *cb) {
  if (cb->open >= 0) {
    if (*s == '}') { cb->open = -1; return; }
    class_member(N(g, cb->open), s);
    return;
  }
  if (kw(s, "direction")) { int d = parse_dir(s + 9); if (d >= 0) g->dir = d; return; }
  if (kw(s, "classDef")) { classdef(g, skip_sp(s + 8)); return; }
  if (kw(s, "cssClass")) {
    const char *r = skip_sp(s + 8);
    const char *e = strchr(r + 1, '"');
    if (*r == '"' && e) {
      char *ids = g_strndup(r + 1, e - r - 1);
      char **v = g_strsplit(ids, ",", -1);
      for (char **n = v; *n; n++) { char *id = g_strstrip(*n); add_class(g, node_get(g, id, strlen(id)), skip_sp(e + 1), strlen(skip_sp(e + 1))); }
      g_strfreev(v);
      g_free(ids);
    }
    return;
  }
  if (kw(s, "style")) { style_stmt(g, skip_sp(s + 5)); return; }
  if (kw(s, "click") || kw(s, "link") || kw(s, "callback") || g_str_has_prefix(s, "accTitle") || g_str_has_prefix(s, "accDescr")) return;
  if (kw(s, "namespace")) {
    const char *r = skip_sp(s + 9);
    char *id = g_strstrip(g_strndup(r, strcspn(r, "{")));
    cluster_add(g, id, id, FALSE);
    g_free(id);
    return;
  }
  if (!strcmp(s, "}")) { if (g->depth) g->depth--; return; }
  if (kw(s, "note")) {
    const char *r = skip_sp(s + 4);
    int target = -1;
    if (g_str_has_prefix(r, "for ")) {
      r = skip_sp(r + 4);
      const char *e = r;
      while (*e && *e != ' ' && *e != '"') e++;
      target = class_name(g, r, e - r);
      r = skip_sp(e);
    }
    char *t = mm_unquote(r, strlen(r), NULL);
    char *nl = t;
    GString *o = g_string_new(NULL);
    for (; *nl; nl++) if (nl[0] == '\\' && nl[1] == 'n') { g_string_append(o, "<br>"); nl++; } else g_string_append_c(o, *nl);
    note_add(g, target, o->str, 1);
    g_string_free(o, TRUE);
    g_free(t);
    return;
  }
  if (g_str_has_prefix(s, "<<")) {
    const char *e = strstr(s, ">>");
    if (!e) { fail(g, OD_MERMAID_SYNTAX); return; }
    int n = class_name(g, e + 2, strlen(e + 2));
    if (n >= 0) { char *a = g_strndup(s, e + 2 - s); class_member(N(g, n), a); g_free(a); }
    return;
  }
  if (kw(s, "class")) {
    const char *r = skip_sp(s + 5);
    const char *e = r;
    while (*e && *e != ' ' && *e != '{' && *e != '[' && strncmp(e, ":::", 3)) e++;
    const char *after = e;
    if (!strncmp(after, ":::", 3)) while (*after && *after != ' ' && *after != '{') after++;
    int n = class_name(g, r, after - r);
    if (n < 0) return;
    const char *p = skip_sp(after);
    if (*p == '[') {
      const char *q = strchr(p, ']');
      char *l = mm_unquote(p + 1, (q ? q : p + strlen(p)) - p - 1, NULL);
      char *esc = g_markup_escape_text(l, -1);
      char *b = g_strdup_printf("<b>%s</b>", esc);
      mm_text_free(N(g, n)->label);
      N(g, n)->label = mm_text_markup(b, MM_BASE);
      N(g, n)->shaped = TRUE;
      g_free(b);
      g_free(esc);
      g_free(l);
      p = q ? skip_sp(q + 1) : p + strlen(p);
    }
    if (*p == '{') {
      p = skip_sp(p + 1);
      const char *close = strrchr(p, '}');
      if (close) {
        char *body = g_strndup(p, close - p);
        char **v = g_strsplit(body, ";", -1);
        for (char **m = v; *m; m++) class_member(N(g, n), *m);
        g_strfreev(v);
        g_free(body);
      } else {
        if (*p) class_member(N(g, n), p);
        cb->open = n;
      }
    }
    return;
  }
  int ha, hb, st, len;
  const char *rel = class_rel(s, &ha, &hb, &st, &len);
  if (rel) {
    const char *l = rel, *r = rel + len;
    char *la = NULL, *lb = NULL;
    const char *lend = l;
    while (lend > s && lend[-1] == ' ') lend--;
    if (lend > s && lend[-1] == '"') {
      const char *q = lend - 2;
      while (q >= s && *q != '"') q--;
      if (q >= s) { la = g_strndup(q + 1, lend - q - 2); lend = q; }
    }
    r = skip_sp(r);
    if (*r == '"') {
      const char *q = strchr(r + 1, '"');
      if (q) { lb = g_strndup(r + 1, q - r - 1); r = skip_sp(q + 1); }
    }
    const char *colon = strchr(r, ':');
    int a = class_name(g, s, lend - s);
    int b = class_name(g, r, colon ? colon - r : (int)strlen(r));
    Edge *e = edge_add(g, a, b);
    if (e) {
      e->ha = ha;
      e->hb = hb;
      e->style = st;
      if (colon && *skip_sp(colon + 1)) e->label = mm_text(skip_sp(colon + 1), -1, FALSE, MM_BASE * .93);
      if (la && *la) e->la = mm_text(la, -1, FALSE, MM_BASE * .86);
      if (lb && *lb) e->lb = mm_text(lb, -1, FALSE, MM_BASE * .86);
    }
    g_free(la);
    g_free(lb);
    return;
  }
  const char *colon = strchr(s, ':');
  if (colon && colon[1] != ':') {
    int n = class_name(g, s, colon - s);
    if (n >= 0) class_member(N(g, n), colon + 1);
    return;
  }
  class_name(g, s, strlen(s));
}

static int er_card(const char *s, gboolean left, int *len) {
  static const struct { const char *t; int k; } l[] = {{"||", HEAD_ONE}, {"|o", HEAD_ZERO_ONE}, {"}|", HEAD_ONE_MANY}, {"}o", HEAD_ZERO_MANY}},
                                               r[] = {{"||", HEAD_ONE}, {"o|", HEAD_ZERO_ONE}, {"|{", HEAD_ONE_MANY}, {"o{", HEAD_ZERO_MANY}};
  for (int i = 0; i < 4; i++) {
    const char *t = left ? l[i].t : r[i].t;
    if (!strncmp(s, t, 2)) { *len = 2; return left ? l[i].k : r[i].k; }
  }
  return -1;
}

static void er_row(MmGraph *g, Node *n, const char *s) {
  char *t = g_strdup(s);
  char *comment = NULL;
  char *q = strchr(t, '"');
  if (q) { char *e = strrchr(q + 1, '"'); comment = g_strndup(q + 1, e ? e - q - 1 : (long)strlen(q + 1)); *q = 0; }
  char **w = g_strsplit(g_strstrip(t), " ", 4);
  if (!n->cells) { n->cells = g_ptr_array_new_with_free_func((GDestroyNotify)mm_text_free); n->cols = 4; }
  if (n->cells->len < 4 * 80) {
    int k = 0;
    const char *cell[4] = {NULL, NULL, NULL, comment};
    for (char **x = w; *x && k < 3; x++) if (**x) cell[k++] = *x;
    for (int i = 0; i < 4; i++) {
      char *v = cell[i] ? g_strdup(cell[i]) : g_strdup("");
      for (char *c = v; *c; c++) if (*c == '~') *c = ' ';
      g_ptr_array_add(n->cells, mm_text(v, -1, FALSE, MM_BASE * .9));
      g_free(v);
    }
  }
  g_strfreev(w);
  g_free(comment);
  g_free(t);
  (void)g;
}

static void er_stmt(MmGraph *g, const char *s, ClassBlock *cb) {
  if (cb->open >= 0) {
    if (*s == '}') { cb->open = -1; return; }
    er_row(g, N(g, cb->open), s);
    return;
  }
  if (kw(s, "direction")) { int d = parse_dir(s + 9); if (d >= 0) g->dir = d; return; }
  if (kw(s, "classDef")) { classdef(g, skip_sp(s + 8)); return; }
  if (kw(s, "class")) { class_stmt(g, skip_sp(s + 5)); return; }
  if (kw(s, "style")) { style_stmt(g, skip_sp(s + 5)); return; }
  if (g_str_has_prefix(s, "accTitle") || g_str_has_prefix(s, "accDescr")) return;
  for (const char *p = s; *p; p++) {
    int la, lb;
    int a = er_card(p, TRUE, &la);
    if (a < 0 || (p > s && p[-1] != ' ' && !g_ascii_isalnum(p[-1]) && p[-1] != '"' && p[-1] != ']')) continue;
    const char *m = p + la;
    int st;
    if (!strncmp(m, "--", 2)) st = ST_SOLID;
    else if (!strncmp(m, "..", 2)) st = ST_DOTTED;
    else continue;
    int b = er_card(m + 2, FALSE, &lb);
    if (b < 0) continue;
    const char *r = m + 2 + lb, *colon = strchr(r, ':');
    int x = class_name(g, s, p - s);
    int y = class_name(g, r, colon ? colon - r : (int)strlen(r));
    Edge *e = edge_add(g, x, y);
    if (e) {
      e->ha = a;
      e->hb = b;
      e->style = st;
      if (colon) {
        char *l = mm_unquote(colon + 1, strlen(colon + 1), NULL);
        if (*l) e->label = mm_text(l, -1, FALSE, MM_BASE * .93);
        g_free(l);
      }
    }
    return;
  }
  const char *br = strchr(s, '{');
  const char *al = strchr(s, '[');
  int n = class_name(g, s, (al && (!br || al < br) ? al : br ? br : s + strlen(s)) - s);
  if (n < 0) return;
  if (al && (!br || al < br)) {
    const char *e = strchr(al, ']');
    char *l = mm_unquote(al + 1, (e ? e : al + strlen(al)) - al - 1, NULL);
    char *esc = g_markup_escape_text(l, -1);
    char *b = g_strdup_printf("<b>%s</b>", esc);
    mm_text_free(N(g, n)->label);
    N(g, n)->label = mm_text_markup(b, MM_BASE);
    N(g, n)->shaped = TRUE;
    g_free(b);
    g_free(esc);
    g_free(l);
  }
  if (br) {
    const char *rest = skip_sp(br + 1);
    const char *close = strchr(rest, '}');
    if (close) { char *row = g_strndup(rest, close - rest); if (*g_strstrip(row)) er_row(g, N(g, n), row); g_free(row); }
    else { if (*rest) er_row(g, N(g, n), rest); cb->open = n; }
  }
}

static char *c4_wrap(const char *s, int width) {
  GString *o = g_string_new(NULL);
  int col = 0;
  char **words = g_strsplit(s, " ", -1);
  for (char **w = words; *w; w++) {
    if (!**w) continue;
    int len = g_utf8_strlen(*w, -1);
    if (col && col + 1 + len > width) { g_string_append(o, "<br>"); col = 0; }
    else if (col) { g_string_append_c(o, ' '); col++; }
    g_string_append(o, *w);
    col += len;
    if (strstr(*w, "<br")) col = 0;
  }
  g_strfreev(words);
  return g_string_free(o, FALSE);
}

static char *c4_piece(const char *raw, int wrap) {
  char *w = wrap ? c4_wrap(raw, wrap) : g_strdup(raw);
  MmText *t = mm_text(w, -1, FALSE, MM_BASE);
  char *m = g_strdup(t->markup);
  mm_text_free(t);
  g_free(w);
  return m;
}

static GPtrArray *c4_args(const char *s, GHashTable *named) {
  GPtrArray *v = g_ptr_array_new_with_free_func(g_free);
  const char *p = s;
  while (*p) {
    while (*p == ' ' || *p == ',') { if (*p == ',' && (p == s || p[-1] == ',')) g_ptr_array_add(v, g_strdup("")); p++; }
    if (!*p) break;
    GString *a = g_string_new(NULL);
    gboolean q = FALSE;
    for (; *p && (q || *p != ','); p++) {
      if (*p == '"') { q = !q; continue; }
      g_string_append_c(a, *p);
    }
    char *x = g_strstrip(g_string_free(a, FALSE));
    if (*x == '$') {
      char *eq = strchr(x, '=');
      if (eq) {
        char *key = g_strstrip(g_strndup(x + 1, eq - x - 1)), *val = g_strstrip(g_strdup(eq + 1));
        if (named) g_hash_table_replace(named, key, val);
        else { g_free(key); g_free(val); }
      }
      g_free(x);
    } else g_ptr_array_add(v, x);
    if (*p == ',') p++;
  }
  return v;
}

static const char *arg(GPtrArray *v, guint i) { return i < v->len ? v->pdata[i] : ""; }

static void c4_colors(Node *n, const char *type) {
  static const struct { const char *t; guint32 bg, line; } cs[] = {
    {"person", 0x08427b, 0x073b6f}, {"external_person", 0x686868, 0x8a8a8a}, {"system", 0x1168bd, 0x3c7fc0},
    {"external_system", 0x999999, 0x8a8a8a}, {"container", 0x438dd5, 0x3c7fc0}, {"external_container", 0xb3b3b3, 0xa6a6a6},
    {"component", 0x85bbf0, 0x78a8d8}, {"external_component", 0xcccccc, 0xbfbfbf}};
  for (guint i = 0; i < G_N_ELEMENTS(cs); i++)
    if (g_str_has_prefix(type, cs[i].t) && (!type[strlen(cs[i].t)] || type[strlen(cs[i].t)] == '_')) {
      if (!n->st.has_fill) { n->st.fill = cs[i].bg; n->st.has_fill = TRUE; }
      if (!n->st.has_stroke) { n->st.stroke = cs[i].line; n->st.has_stroke = TRUE; }
    }
}

static void c4_style(Style *st, GHashTable *named, gboolean rel) {
  const char *v;
  guint32 c;
  if ((v = g_hash_table_lookup(named, rel ? "lineColor" : "bgColor")) && mm_color(v, &c)) { if (rel) { st->stroke = c; st->has_stroke = TRUE; } else { st->fill = c; st->has_fill = TRUE; } }
  if (!rel && (v = g_hash_table_lookup(named, "borderColor")) && mm_color(v, &c)) { st->stroke = c; st->has_stroke = TRUE; }
  if ((v = g_hash_table_lookup(named, rel ? "textColor" : "fontColor")) && mm_color(v, &c)) { st->color = c; st->has_color = TRUE; }
}

static void c4_stmt(MmGraph *g, const char *s, MmSrc *src) {
  if (!strcmp(s, "}")) { if (g->depth) g->depth--; else fail(g, OD_MERMAID_SYNTAX); return; }
  if (kw(s, "title")) { g_free(src->title); src->title = g_strstrip(g_strdup(s + 5)); return; }
  if (g_str_has_prefix(s, "accTitle") || g_str_has_prefix(s, "accDescr")) return;
  const char *open = strchr(s, '(');
  const char *close = open ? strrchr(open, ')') : NULL;
  if (!open || !close) { fail(g, OD_MERMAID_SYNTAX); return; }
  const char *after = skip_sp(close + 1);
  gboolean block = *after == '{';
  if (*after && !(block && !*skip_sp(after + 1))) { fail(g, OD_MERMAID_SYNTAX); return; }
  char *fn = g_strstrip(g_strndup(s, open - s)), *inner = g_strndup(open + 1, close - open - 1);
  GHashTable *named = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  GPtrArray *v = c4_args(inner, named);
  g_free(inner);
  char *lower = g_ascii_strdown(fn, -1);
  gboolean ext = g_str_has_suffix(lower, "_ext");
  if (ext) lower[strlen(lower) - 4] = 0;
  gboolean handled = TRUE;
  if (!g_str_has_suffix(lower, "boundary") && (!strcmp(lower, "person") || !strncmp(lower, "system", 6) || !strncmp(lower, "container", 9) || !strncmp(lower, "component", 9))) {
    gboolean person = !strcmp(lower, "person");
    const char *kind = person ? "person" : !strncmp(lower, "system", 6) ? "system" : !strncmp(lower, "container", 9) ? "container" : "component";
    const char *rest = lower + strlen(kind);
    int shape = person ? SH_C4_PERSON : !strcmp(rest, "db") ? SH_CYL : !strcmp(rest, "queue") ? SH_QUEUE : SH_C4;
    if ((*rest && shape == SH_C4) || v->len < 1 || !*arg(v, 0)) { handled = FALSE; goto done; }
    gboolean techn = !strcmp(kind, "container") || !strcmp(kind, "component");
    int ni = node_get(g, arg(v, 0), strlen(arg(v, 0)));
    if (ni < 0) goto done;
    Node *n = N(g, ni);
    char *type = g_strdup_printf("%s%s%s%s", ext ? "external_" : "", kind, *rest ? "_" : "", rest);
    GString *m = g_string_new(NULL);
    g_string_append_printf(m, "<span size=\"smaller\">«%s»</span>\n", type);
    char *name = c4_piece(*arg(v, 1) ? arg(v, 1) : arg(v, 0), 28);
    g_string_append_printf(m, "<b>%s</b>", name);
    g_free(name);
    const char *tech = techn ? arg(v, 2) : "", *descr = techn ? arg(v, 3) : arg(v, 2);
    if (g_hash_table_lookup(named, "techn")) tech = g_hash_table_lookup(named, "techn");
    if (g_hash_table_lookup(named, "descr")) descr = g_hash_table_lookup(named, "descr");
    if (*tech) { char *t = c4_piece(tech, 34); g_string_append_printf(m, "\n<span size=\"smaller\"><i>[%s]</i></span>", t); g_free(t); }
    if (*descr) { char *t = c4_piece(descr, 34); g_string_append_printf(m, "\n\n<span size=\"smaller\">%s</span>", t); g_free(t); }
    mm_text_free(n->label);
    n->label = mm_text_markup(m->str, MM_BASE);
    g_string_free(m, TRUE);
    n->shape = shape;
    n->shaped = TRUE;
    c4_style(&n->st, named, FALSE);
    c4_colors(n, type);
    g_free(type);
  } else if (g_str_has_suffix(lower, "boundary") || !strcmp(lower, "deployment_node") || !strcmp(lower, "node") || !strcmp(lower, "node_l") || !strcmp(lower, "node_r")) {
    if (!block || v->len < 1 || !*arg(v, 0)) { handled = FALSE; goto done; }
    gboolean deploy = !g_str_has_suffix(lower, "boundary");
    const char *type = deploy || !strcmp(lower, "boundary") ? arg(v, 2) : !strcmp(lower, "enterprise_boundary") ? "Enterprise"
                     : !strcmp(lower, "system_boundary") ? "System" : !strcmp(lower, "container_boundary") ? "Container" : "";
    if (g_hash_table_lookup(named, "type")) type = g_hash_table_lookup(named, "type");
    int c = cluster_add(g, arg(v, 0), "", FALSE);
    if (c < 0) goto done;
    Cluster *cl = C(g, c);
    GString *m = g_string_new(NULL);
    char *name = c4_piece(*arg(v, 1) ? arg(v, 1) : arg(v, 0), 40);
    g_string_append_printf(m, "<b>%s</b>", name);
    g_free(name);
    if (*type) { char *t = c4_piece(type, 40); g_string_append_printf(m, "\n<span size=\"smaller\">[%s]</span>", t); g_free(t); }
    mm_text_free(cl->title);
    cl->title = mm_text_markup(m->str, MM_BASE);
    g_string_free(m, TRUE);
    cl->st.has_fill = TRUE;
    cl->st.fill = G_MAXUINT32;
    cl->st.dashed = !deploy;
    c4_style(&cl->st, named, FALSE);
    block = FALSE;
  } else if (!strncmp(lower, "rel", 3) || !strcmp(lower, "birel")) {
    gboolean index = !strcmp(lower, "relindex");
    guint o = index ? 1 : 0;
    const char *dirs = lower + (lower[0] == 'b' ? 5 : 3);
    if (*dirs == '_') dirs++;
    gboolean back = !strcmp(dirs, "back"), up = !strcmp(dirs, "u") || !strcmp(dirs, "up");
    if (!index && *dirs && !back && !up && strcmp(dirs, "d") && strcmp(dirs, "down") && strcmp(dirs, "l") && strcmp(dirs, "left") &&
        strcmp(dirs, "r") && strcmp(dirs, "right")) { handled = FALSE; goto done; }
    if (v->len < o + 2 || !*arg(v, o) || !*arg(v, o + 1)) { handled = FALSE; goto done; }
    int a = node_get(g, arg(v, o), strlen(arg(v, o))), b = node_get(g, arg(v, o + 1), strlen(arg(v, o + 1)));
    gboolean rev = back || up;
    Edge *e = edge_add(g, rev ? b : a, rev ? a : b);
    if (!e) goto done;
    if (back) { e->ha = HEAD_NONE; e->hb = HEAD_ARROW; }
    else if (up) { e->ha = HEAD_ARROW; e->hb = HEAD_NONE; }
    if (lower[0] == 'b') e->ha = e->hb = HEAD_ARROW;
    GString *m = g_string_new(NULL);
    if (index) g_string_append_printf(m, "%s: ", arg(v, 0));
    char *t = c4_piece(arg(v, o + 2), 30);
    g_string_append(m, t);
    g_free(t);
    if (*arg(v, o + 3)) { t = c4_piece(arg(v, o + 3), 30); g_string_append_printf(m, "\n<span size=\"smaller\"><i>[%s]</i></span>", t); g_free(t); }
    if (m->len) e->label = mm_text_markup(m->str, MM_BASE * .9);
    g_string_free(m, TRUE);
    Style st = {0};
    c4_style(&st, named, TRUE);
    if (st.has_stroke) { e->color = st.stroke; e->has_color = TRUE; }
  } else if (!strcmp(lower, "updateelementstyle") || !strcmp(lower, "updaterelstyle") || !strcmp(lower, "updatelayoutconfig") ||
             !strcmp(lower, "updateboundarystyle")) {
    if (!strcmp(lower, "updateelementstyle") && v->len >= 1) {
      int i = GPOINTER_TO_INT(g_hash_table_lookup(g->ids, arg(v, 0))) - 1;
      if (i >= 0) { Style st = {0}; c4_style(&st, named, FALSE); style_merge(&N(g, i)->st, &st); if (N(g, i)->is_cluster) style_merge(&C(g, N(g, i)->is_cluster - 1)->st, &st); }
    } else if (!strcmp(lower, "updaterelstyle") && v->len >= 2) {
      int a = GPOINTER_TO_INT(g_hash_table_lookup(g->ids, arg(v, 0))) - 1, b = GPOINTER_TO_INT(g_hash_table_lookup(g->ids, arg(v, 1))) - 1;
      Style st = {0};
      c4_style(&st, named, TRUE);
      for (guint i = 0; st.has_stroke && i < g->edges->len; i++)
        if ((E(g, i)->a == a && E(g, i)->b == b) || (E(g, i)->a == b && E(g, i)->b == a)) { E(g, i)->color = st.stroke; E(g, i)->has_color = TRUE; }
    }
  } else handled = FALSE;
done:
  if (!handled) fail(g, OD_MERMAID_SYNTAX);
  else if (block) fail(g, OD_MERMAID_SYNTAX);
  g_ptr_array_unref(v);
  g_hash_table_unref(named);
  g_free(lower);
  g_free(fn);
}

static void node_size(MmGraph *g, Node *n) {
  if (!n->label && !n->is_cluster && n->shape != SH_START && n->shape != SH_END && n->shape != SH_BAR && n->shape != SH_CHOICE) {
    if (g->kind == MM_CLASS || g->kind == MM_ER) {
      char *esc = g_markup_escape_text(n->id, -1);
      char *b = g_strdup_printf("<b>%s</b>", esc);
      n->label = mm_text_markup(b, MM_BASE);
      g_free(b);
      g_free(esc);
    } else n->label = mm_text(n->id, -1, FALSE, MM_BASE);
  }
  double tw = n->label ? n->label->w : 0, th = n->label ? n->label->h : 0;
  const double px = 16, py = 10;
  switch (n->shape) {
  case SH_START: n->w = n->h = 16; return;
  case SH_SMALLCIRCLE: n->w = n->h = 12; return;
  case SH_END: n->w = n->h = 20; return;
  case SH_CHOICE: n->w = n->h = 28; return;
  case SH_BAR: n->w = 74; n->h = 8; return;
  case SH_STADIUM: n->h = th + 2 * py; n->w = tw + n->h + 8; break;
  case SH_SUB: n->w = tw + 2 * px + 16; n->h = th + 2 * py; break;
  case SH_CYL: n->w = tw + 2 * px; { double ry = CLAMP(n->w * .09, 4, 12); n->h = th + 2 * py + 2 * ry; } break;
  case SH_CIRCLE: n->w = n->h = MAX(hypot(tw, th) + 14, 40); break;
  case SH_DCIRCLE: n->w = n->h = MAX(hypot(tw, th) + 26, 50); break;
  case SH_ASYM: n->h = th + 2 * py; n->w = tw + 2 * px + n->h / 2; break;
  case SH_DIAMOND: n->h = 2 * th + 22; n->w = MAX(tw * n->h / (n->h - th) + 22, n->h); break;
  case SH_HEX: n->h = th + 2 * py; n->w = tw + 2 * px + n->h * .6; break;
  case SH_PARA: case SH_PARA_ALT: case SH_TRAP: case SH_TRAP_ALT: n->h = th + 2 * py; n->w = tw + 2 * px + n->h * .7; break;
  case SH_NOTE: n->w = tw + 24; n->h = th + 18; break;
  case SH_TEXT: n->w = tw + 8; n->h = th + 6; break;
  case SH_DOC: n->w = tw + 2 * px; n->h = th + 2 * py + 8; break;
  case SH_C4: n->w = MAX(tw + 32, 170); n->h = MAX(th + 26, 80); return;
  case SH_C4_PERSON: n->w = MAX(tw + 32, 170); n->h = th + 26 + 30; return;
  case SH_QUEUE: n->w = MAX(tw + 56, 170); n->h = MAX(th + 26, 80); return;
  case SH_BOX: {
    double w = tw, h = th + 2 * py;
    if (n->note) { w = MAX(w, n->note->w); h += n->note->h; }
    if (n->parts) for (guint i = 0; i < n->parts->len; i++) { MmText *t = n->parts->pdata[i]; w = MAX(w, t->w); h += MAX(t->h, 4) + 12; }
    if (n->cells && n->cols) {
      int rows = n->cells->len / n->cols;
      double cw = 0, rh = 0;
      for (int c = 0; c < n->cols; c++) {
        n->colw[c] = 0;
        for (int r = 0; r < rows; r++) n->colw[c] = MAX(n->colw[c], ((MmText *)n->cells->pdata[r * n->cols + c])->w);
        if (n->colw[c] > 0) cw += n->colw[c] + 16;
      }
      for (int r = 0; r < rows; r++) rh += ((MmText *)n->cells->pdata[r * n->cols])->h + 8;
      w = MAX(w, cw - 2 * px);
      h += rh;
    }
    n->w = MAX(w + 2 * px, 60);
    n->h = h;
    return;
  }
  case SH_ROUND:
    if (g->kind == MM_STATE && n->parts) {
      double w = tw, h = th + 2 * py;
      for (guint i = 0; i < n->parts->len; i++) { MmText *t = n->parts->pdata[i]; w = MAX(w, t->w); h += t->h + 4; }
      n->w = w + 2 * px;
      n->h = h + 6;
      return;
    } __attribute__((fallthrough));
  default: n->w = tw + 2 * px; n->h = th + 2 * py; break;
  }
  if (g->kind == MM_STATE && n->shape == SH_ROUND) n->w = MAX(n->w, 54);
}

typedef struct {
  int node, edge;
  double cs, ms;
  int rank;
  double order, pos, main;
  GArray *up, *down;
} V;

typedef struct { int a, b, len; gboolean rev; int edge; } SE;

static void pav(double *x, const double *want, const double *w, const double *gap, int n) {
  double *off = g_new(double, n), *sw = g_new(double, n), *swt = g_new(double, n);
  int *cnt = g_new(int, n), nb = 0;
  off[0] = 0;
  for (int i = 1; i < n; i++) off[i] = off[i - 1] + gap[i - 1];
  for (int i = 0; i < n; i++) {
    sw[nb] = w[i];
    swt[nb] = w[i] * (want[i] - off[i]);
    cnt[nb] = 1;
    nb++;
    while (nb > 1 && swt[nb - 2] / sw[nb - 2] > swt[nb - 1] / sw[nb - 1]) {
      sw[nb - 2] += sw[nb - 1];
      swt[nb - 2] += swt[nb - 1];
      cnt[nb - 2] += cnt[nb - 1];
      nb--;
    }
  }
  for (int b = 0, i = 0; b < nb; b++) for (int k = 0; k < cnt[b]; k++, i++) x[i] = swt[b] / sw[b] + off[i];
  g_free(off);
  g_free(sw);
  g_free(swt);
  g_free(cnt);
}

static int cmp_order(gconstpointer a, gconstpointer b, gpointer ud) {
  V *v = ud;
  double x = v[*(const int *)a].order, y = v[*(const int *)b].order;
  return x < y ? -1 : x > y;
}

static long crossings(V *v, GArray *upper, GArray *lower) {
  int n = lower->len;
  if (!n || !upper->len) return 0;
  long c = 0;
  int *tree = g_new0(int, n + 1);
  for (guint i = 0; i < upper->len; i++) {
    V *u = &v[g_array_index(upper, int, i)];
    int m = u->down->len;
    int *ends = g_new(int, MAX(m, 1));
    for (int k = 0; k < m; k++) ends[k] = (int)v[g_array_index(u->down, int, k)].order;
    for (int a = 1; a < m; a++) for (int b = a; b > 0 && ends[b - 1] > ends[b]; b--) { int t = ends[b]; ends[b] = ends[b - 1]; ends[b - 1] = t; }
    for (int k = 0; k < m; k++) {
      int p = CLAMP(ends[k], 0, n - 1);
      long le = 0;
      for (int j = p + 1; j > 0; j -= j & -j) le += tree[j];
      long all = 0;
      for (int j = n; j > 0; j -= j & -j) all += tree[j];
      c += all - le;
    }
    for (int k = 0; k < m; k++) { int p = CLAMP(ends[k], 0, n - 1); for (int j = p + 1; j <= n; j += j & -j) tree[j]++; }
    g_free(ends);
  }
  g_free(tree);
  return c;
}

static void renumber(V *v, GArray **ranks, int nr) {
  for (int r = 0; r < nr; r++) for (guint i = 0; i < ranks[r]->len; i++) v[g_array_index(ranks[r], int, i)].order = i;
}

static gboolean layout_scope(MmGraph *g, int scope, int dir, double *out_w, double *out_h) {
  int nn = g->nodes->len;
  int *vid = g_new(int, nn);
  GArray *verts = g_array_new(FALSE, TRUE, sizeof(V));
  for (int i = 0; i < nn; i++) {
    vid[i] = -1;
    Node *n = N(g, i);
    if (n->cluster != scope) continue;
    V v = {0};
    v.node = i;
    v.edge = -1;
    gboolean across_x = dir == DIR_TB || dir == DIR_BT;
    v.cs = across_x ? n->w : n->h;
    v.ms = across_x ? n->h : n->w;
    if (n->loops) v.cs += 2 * 30;
    vid[i] = verts->len;
    g_array_append_val(verts, v);
  }
  int nv0 = verts->len;
  if (!nv0) { g_free(vid); g_array_unref(verts); *out_w = *out_h = 0; return TRUE; }
  GArray *se = g_array_new(FALSE, TRUE, sizeof(SE));
  for (guint i = 0; i < g->edges->len; i++) {
    Edge *e = E(g, i);
    int ra = e->a, rb = e->b;
    for (int k = 0; k < MM_MAX_DEPTH + 2 && ra >= 0 && N(g, ra)->cluster != scope; k++) { int c = N(g, ra)->cluster; ra = c >= 0 ? C(g, c)->node : -1; }
    for (int k = 0; k < MM_MAX_DEPTH + 2 && rb >= 0 && N(g, rb)->cluster != scope; k++) { int c = N(g, rb)->cluster; rb = c >= 0 ? C(g, c)->node : -1; }
    if (ra < 0 || rb < 0 || ra == rb || N(g, ra)->cluster != scope || N(g, rb)->cluster != scope) continue;
    SE s = {vid[ra], vid[rb], 2 * e->minlen, FALSE, i};
    e->exit_a = ra != e->a ? ra + 1 : 0;
    e->exit_b = rb != e->b ? rb + 1 : 0;
    e->scope = scope;
    g_array_append_val(se, s);
  }
  int ne = se->len;
  {
    GArray **out = g_new0(GArray *, nv0);
    for (int i = 0; i < nv0; i++) out[i] = g_array_new(FALSE, FALSE, sizeof(int));
    for (int i = 0; i < ne; i++) g_array_append_val(out[g_array_index(se, SE, i).a], i);
    int *state = g_new0(int, nv0), *stack = g_new(int, nv0 + 1), *it = g_new0(int, nv0);
    for (int s = 0; s < nv0; s++) {
      if (state[s]) continue;
      int sp = 0;
      stack[sp++] = s;
      state[s] = 1;
      while (sp) {
        int u = stack[sp - 1];
        if (it[u] < (int)out[u]->len) {
          int ei = g_array_index(out[u], int, it[u]++);
          SE *x = &g_array_index(se, SE, ei);
          if (state[x->b] == 1) x->rev = TRUE;
          else if (!state[x->b]) { state[x->b] = 1; stack[sp++] = x->b; }
        } else { state[u] = 2; sp--; }
      }
    }
    for (int i = 0; i < nv0; i++) g_array_unref(out[i]);
    g_free(out);
    g_free(state);
    g_free(stack);
    g_free(it);
  }
  int *rank = g_new0(int, nv0), *indeg = g_new0(int, nv0), *topo = g_new(int, nv0), nt = 0;
  for (int i = 0; i < ne; i++) { SE *x = &g_array_index(se, SE, i); indeg[x->rev ? x->a : x->b]++; }
  for (int i = 0; i < nv0; i++) if (!indeg[i]) topo[nt++] = i;
  for (int k = 0; k < nt; k++) {
    int u = topo[k];
    for (int i = 0; i < ne; i++) {
      SE *x = &g_array_index(se, SE, i);
      int a = x->rev ? x->b : x->a, b = x->rev ? x->a : x->b;
      if (a != u) continue;
      rank[b] = MAX(rank[b], rank[u] + x->len);
      if (--indeg[b] == 0) topo[nt++] = b;
    }
  }
  if (nt < nv0) for (int i = 0; i < nv0; i++) if (indeg[i] > 0) topo[nt++] = i;
  for (int k = nt - 1; k >= 0; k--) {
    int u = topo[k], lo = G_MAXINT;
    gboolean has_in = FALSE;
    for (int i = 0; i < ne; i++) {
      SE *x = &g_array_index(se, SE, i);
      int a = x->rev ? x->b : x->a, b = x->rev ? x->a : x->b;
      if (b == u) has_in = TRUE;
      if (a == u) lo = MIN(lo, rank[b] - x->len);
    }
    if (!has_in && lo != G_MAXINT && lo > rank[u]) rank[u] = lo;
  }
  int minr = G_MAXINT, maxr = 0;
  for (int i = 0; i < nv0; i++) minr = MIN(minr, rank[i]);
  for (int i = 0; i < nv0; i++) { rank[i] -= minr; maxr = MAX(maxr, rank[i]); }
  int *chain_from = g_new(int, MAX(ne, 1)), *label_v = g_new(int, MAX(ne, 1));
  gboolean ok = TRUE;
  for (int i = 0; i < nv0; i++) { V *v = &g_array_index(verts, V, i); v->rank = rank[i]; v->up = g_array_new(FALSE, FALSE, sizeof(int)); v->down = g_array_new(FALSE, FALSE, sizeof(int)); }
  for (int i = 0; i < ne && ok; i++) {
    SE *x = &g_array_index(se, SE, i);
    int top = x->rev ? x->b : x->a, bot = x->rev ? x->a : x->b;
    int r0 = rank[top], r1 = rank[bot];
    Edge *e = E(g, x->edge);
    label_v[i] = -1;
    chain_from[i] = verts->len;
    if (g->dummies + (r1 - r0) > MM_MAX_DUMMIES) { ok = FALSE; break; }
    int prev = top, mid = r0 + (r1 - r0) / 2;
    if ((mid & 1) == 0 && r1 - r0 > 2) mid++;
    for (int r = r0 + 1; r < r1; r++) {
      V d = {0};
      d.node = -1;
      d.edge = x->edge;
      d.rank = r;
      d.up = g_array_new(FALSE, FALSE, sizeof(int));
      d.down = g_array_new(FALSE, FALSE, sizeof(int));
      if (r == mid && e->label) {
        gboolean across_x = dir == DIR_TB || dir == DIR_BT;
        d.cs = (across_x ? e->label->w : e->label->h) + 10;
        d.ms = (across_x ? e->label->h : e->label->w) + 8;
        label_v[i] = verts->len;
      }
      int id = verts->len;
      g_array_append_val(verts, d);
      g_array_append_val(g_array_index(verts, V, prev).down, id);
      g_array_append_val(g_array_index(verts, V, id).up, prev);
      prev = id;
      g->dummies++;
    }
    g_array_append_val(g_array_index(verts, V, prev).down, bot);
    g_array_append_val(g_array_index(verts, V, bot).up, prev);
  }
  int nv = verts->len;
  int nr = maxr + 1;
  GArray **ranks = g_new0(GArray *, nr);
  for (int r = 0; r < nr; r++) ranks[r] = g_array_new(FALSE, FALSE, sizeof(int));
  V *v = (V *)verts->data;
  if (ok) {
    gboolean *seen = g_new0(gboolean, nv);
    int *stack = g_new(int, nv + 1);
    double next = 0;
    for (int s = 0; s < nv; s++) {
      if (seen[s] || v[s].up->len) continue;
      int sp = 0;
      stack[sp++] = s;
      seen[s] = TRUE;
      while (sp) {
        int u = stack[--sp];
        v[u].order = next++;
        for (int k = v[u].down->len - 1; k >= 0; k--) { int w = g_array_index(v[u].down, int, k); if (!seen[w]) { seen[w] = TRUE; stack[sp++] = w; } }
      }
    }
    for (int s = 0; s < nv; s++) if (!seen[s]) v[s].order = next++;
    g_free(seen);
    g_free(stack);
    for (int i = 0; i < nv; i++) g_array_append_val(ranks[v[i].rank], i);
    for (int r = 0; r < nr; r++) g_array_sort_with_data(ranks[r], cmp_order, v);
    renumber(v, ranks, nr);
    long best = 0;
    for (int r = 0; r + 1 < nr; r++) best += crossings(v, ranks[r], ranks[r + 1]);
    double *keep = g_new(double, nv);
    for (int i = 0; i < nv; i++) keep[i] = v[i].order;
    int iters = nv > 3000 ? 4 : nv > 800 ? 10 : 24;
    for (int it = 0; it < iters && best > 0; it++) {
      gboolean down = !(it & 1);
      for (int k = 1; k < nr; k++) {
        int r = down ? k : nr - 1 - k;
        GArray *L = ranks[r];
        for (guint i = 0; i < L->len; i++) {
          V *x = &v[g_array_index(L, int, i)];
          GArray *nb = down ? x->up : x->down;
          if (!nb->len) continue;
          double s = 0;
          for (guint j = 0; j < nb->len; j++) s += v[g_array_index(nb, int, j)].order;
          x->order = s / nb->len - (it > 8 ? .001 * (i & 1) : 0);
        }
        g_array_sort_with_data(L, cmp_order, v);
        for (guint i = 0; i < L->len; i++) v[g_array_index(L, int, i)].order = i;
      }
      long c = 0;
      for (int r = 0; r + 1 < nr; r++) c += crossings(v, ranks[r], ranks[r + 1]);
      if (c < best) { best = c; for (int i = 0; i < nv; i++) keep[i] = v[i].order; }
    }
    for (int i = 0; i < nv; i++) v[i].order = keep[i];
    for (int r = 0; r < nr; r++) g_array_sort_with_data(ranks[r], cmp_order, v);
    renumber(v, ranks, nr);
    g_free(keep);
    for (int r = 0; r < nr; r++) {
      double x = 0;
      for (guint i = 0; i < ranks[r]->len; i++) {
        V *a = &v[g_array_index(ranks[r], int, i)];
        if (i) {
          V *b = &v[g_array_index(ranks[r], int, i - 1)];
          x += (a->cs + b->cs) / 2 + (a->node >= 0 && b->node >= 0 ? 30 : a->node >= 0 || b->node >= 0 ? 18 : 10);
        }
        a->pos = x;
      }
      for (guint i = 0; i < ranks[r]->len; i++) v[g_array_index(ranks[r], int, i)].pos -= x / 2;
    }
    for (int it = 0; it < 12; it++) {
      gboolean down = !(it & 1), both = it >= 10;
      for (int k = 0; k < nr; k++) {
        int r = down ? k : nr - 1 - k;
        GArray *L = ranks[r];
        int n = L->len;
        double *x = g_new(double, n), *want = g_new(double, n), *w = g_new(double, n), *gap = g_new(double, MAX(n, 1));
        for (int i = 0; i < n; i++) {
          V *a = &v[g_array_index(L, int, i)];
          double s = 0, sw = 0;
          for (int pass = 0; pass < 2; pass++) {
            if (!both && pass != (down ? 0 : 1)) continue;
            GArray *nb = pass ? a->down : a->up;
            for (guint j = 0; j < nb->len; j++) {
              V *b = &v[g_array_index(nb, int, j)];
              double wt = a->node < 0 && b->node < 0 ? 8 : a->node < 0 || b->node < 0 ? 2 : 1;
              s += wt * b->pos;
              sw += wt;
            }
          }
          want[i] = sw > 0 ? s / sw : a->pos;
          w[i] = sw > 0 ? sw : .05;
          if (i + 1 < n) {
            V *b = &v[g_array_index(L, int, i + 1)];
            gap[i] = (a->cs + b->cs) / 2 + (a->node >= 0 && b->node >= 0 ? 30 : a->node >= 0 || b->node >= 0 ? 18 : 10);
          }
        }
        if (n) pav(x, want, w, gap, n);
        for (int i = 0; i < n; i++) v[g_array_index(L, int, i)].pos = x[i];
        g_free(x);
        g_free(want);
        g_free(w);
        g_free(gap);
      }
    }
  }
  double *rms = g_new0(double, nr), *rpos = g_new0(double, nr);
  for (int i = 0; ok && i < nv; i++) rms[v[i].rank] = MAX(rms[v[i].rank], v[i].ms);
  double rgap = g->kind == MM_ER || g->kind == MM_CLASS ? 30 : 22;
  for (int r = 0; r < nr; r++) rpos[r] = r ? rpos[r - 1] + rms[r - 1] / 2 + rms[r] / 2 + rgap : rms[0] / 2;
  double lo = G_MAXDOUBLE, hi = -G_MAXDOUBLE, mlo = G_MAXDOUBLE, mhi = -G_MAXDOUBLE;
  for (int i = 0; ok && i < nv; i++) {
    v[i].main = rpos[v[i].rank];
    if (v[i].node < 0 && v[i].cs <= 0) continue;
    lo = MIN(lo, v[i].pos - v[i].cs / 2);
    hi = MAX(hi, v[i].pos + v[i].cs / 2);
    mlo = MIN(mlo, v[i].main - v[i].ms / 2);
    mhi = MAX(mhi, v[i].main + v[i].ms / 2);
  }
  if (ok) {
    double W = hi - lo, H = mhi - mlo;
    gboolean across_x = dir == DIR_TB || dir == DIR_BT;
    *out_w = across_x ? W : H;
    *out_h = across_x ? H : W;
    for (int i = 0; i < nv; i++) {
      double c = v[i].pos - lo, m = v[i].main - mlo;
      if (dir == DIR_BT || dir == DIR_RL) m = H - m;
      double x = across_x ? c : m, y = across_x ? m : c;
      v[i].pos = x;
      v[i].main = y;
      if (v[i].node >= 0) { N(g, v[i].node)->x = x; N(g, v[i].node)->y = y; }
    }
    for (int i = 0; i < ne; i++) {
      SE *x = &g_array_index(se, SE, i);
      Edge *e = E(g, x->edge);
      if (e->pts) g_array_unref(e->pts);
      e->pts = g_array_new(FALSE, FALSE, sizeof(double));
      int top = x->rev ? x->b : x->a;
      GArray *seq = g_array_new(FALSE, FALSE, sizeof(int));
      g_array_append_val(seq, top);
      int cur = top;
      for (int k = 0; k < 100000; k++) {
        int nx = -1;
        for (guint j = 0; j < v[cur].down->len; j++) {
          int d = g_array_index(v[cur].down, int, j);
          if (v[d].node < 0 && v[d].edge == x->edge && d >= chain_from[i]) { nx = d; break; }
        }
        if (nx < 0) break;
        g_array_append_val(seq, nx);
        cur = nx;
      }
      int bot = x->rev ? x->a : x->b;
      g_array_append_val(seq, bot);
      for (guint k = 0; k < seq->len; k++) {
        int id = g_array_index(seq, int, x->rev ? seq->len - 1 - k : k);
        double p[2] = {v[id].pos, v[id].main};
        g_array_append_vals(e->pts, p, 2);
      }
      g_array_unref(seq);
      if (label_v[i] >= 0) { e->lx = v[label_v[i]].pos; e->ly = v[label_v[i]].main; e->label_set = TRUE; }
    }
  }
  for (int i = 0; i < nv; i++) { g_array_unref(v[i].up); g_array_unref(v[i].down); }
  for (int r = 0; r < nr; r++) g_array_unref(ranks[r]);
  g_free(ranks);
  g_free(rms);
  g_free(rpos);
  g_free(rank);
  g_free(indeg);
  g_free(topo);
  g_free(chain_from);
  g_free(label_v);
  g_free(vid);
  g_array_unref(se);
  g_array_unref(verts);
  return ok;
}

static void shift_scope(MmGraph *g, int scope, double dx, double dy) {
  for (guint i = 0; i < g->nodes->len; i++) {
    Node *n = N(g, i);
    if (n->cluster != scope) continue;
    n->x += dx;
    n->y += dy;
    if (n->is_cluster) {
      Cluster *c = C(g, n->is_cluster - 1);
      c->x = n->x - n->w / 2;
      c->y = n->y - n->h / 2;
      c->w = n->w;
      c->h = n->h;
      shift_scope(g, n->is_cluster - 1, c->x + c->ox, c->y + c->oy);
    }
  }
}

static gboolean layout(MmGraph *g) {
  int nc = g->clusters->len;
  for (guint i = 0; i < g->nodes->len; i++) node_size(g, N(g, i));
  for (guint i = 0; i < g->edges->len; i++) { Edge *e = E(g, i); if (e->a == e->b) N(g, e->a)->loops++; }
  for (int d = MM_MAX_DEPTH; d >= 0; d--)
    for (int k = 0; k < nc; k++) {
      Cluster *c = C(g, k);
      if (c->depth != d) continue;
      int dir = c->dir >= 0 ? c->dir : g->dir;
      if (!layout_scope(g, k, dir, &c->cw, &c->ch)) return FALSE;
      double tw = c->title ? c->title->w + 24 : 0, th = c->title ? c->title->h + 10 : 4;
      Node *n = N(g, c->node);
      n->w = MAX(c->cw + 2 * 14, MAX(tw, 60));
      n->h = c->ch + 2 * 12 + th;
      c->ox = (n->w - c->cw) / 2;
      c->oy = 12 + th;
    }
  if (!layout_scope(g, -1, g->dir, &g->w, &g->h)) return FALSE;
  shift_scope(g, -1, 4, 4);
  g->w += 8;
  g->h += 8;
  for (guint i = 0; i < g->edges->len; i++) {
    Edge *e = E(g, i);
    if (!e->pts) continue;
    int s = e->scope;
    double dx = 4, dy = 4;
    if (s >= 0) { dx = C(g, s)->x + C(g, s)->ox; dy = C(g, s)->y + C(g, s)->oy; }
    for (guint k = 0; k < e->pts->len; k += 2) { g_array_index(e->pts, double, k) += dx; g_array_index(e->pts, double, k + 1) += dy; }
    e->lx += dx;
    e->ly += dy;
  }
  return TRUE;
}

static gboolean along_y(MmGraph *g) { return g->dir == DIR_TB || g->dir == DIR_BT; }

static void clip(MmGraph *g, Node *n, double px, double py, double *ox, double *oy) {
  double dx = px - n->x, dy = py - n->y;
  if (fabs(dx) < 1e-6 && fabs(dy) < 1e-6) { *ox = n->x; *oy = n->y; return; }
  double hw = n->w / 2, hh = n->h / 2, t;
  switch (n->shape) {
  case SH_CIRCLE: case SH_DCIRCLE: case SH_START: case SH_END: case SH_SMALLCIRCLE:
    t = hw / hypot(dx, dy);
    break;
  case SH_DIAMOND: case SH_CHOICE:
    t = 1 / (fabs(dx) / hw + fabs(dy) / hh);
    break;
  default:
    t = MIN(fabs(dx) > 1e-9 ? hw / fabs(dx) : G_MAXDOUBLE, fabs(dy) > 1e-9 ? hh / fabs(dy) : G_MAXDOUBLE);
  }
  t = MIN(t, 1);
  *ox = n->x + dx * t;
  *oy = n->y + dy * t;
  (void)g;
}

static void edge_ink(MmGraph *g, Edge *e, int idx, const MmInk *k, cairo_t *cr, guint32 *color) {
  Style *ls = g_hash_table_lookup(g->link_styles, GINT_TO_POINTER(idx));
  if (!ls) ls = g_hash_table_lookup(g->link_styles, GINT_TO_POINTER(-1));
  double w = e->style == ST_THICK ? 3.2 : 1.5;
  *color = mm_c(k, MM_LINE);
  if (ls && ls->has_stroke) *color = ls->stroke;
  if (ls && ls->width > 0) w = ls->width;
  cairo_set_line_width(cr, w);
  if (e->style == ST_DOTTED || (ls && ls->dashed)) { double d[] = {3, 4}; cairo_set_dash(cr, d, 2, 0); }
  else cairo_set_dash(cr, NULL, 0, 0);
  mm_set(cr, *color, 1);
}

static void er_end(cairo_t *cr, double x, double y, double dx, double dy, int kind, guint32 ground) {
  double l = hypot(dx, dy);
  if (l < 1e-9) return;
  dx /= l;
  dy /= l;
  double nx = -dy, ny = dx;
  cairo_save(cr);
  cairo_set_dash(cr, NULL, 0, 0);
  gboolean many = kind == HEAD_MANY || kind == HEAD_ZERO_MANY || kind == HEAD_ONE_MANY;
  gboolean zero = kind == HEAD_ZERO_ONE || kind == HEAD_ZERO_MANY;
  if (many) {
    double bx = x - dx * 12, by = y - dy * 12;
    cairo_move_to(cr, bx, by); cairo_line_to(cr, x + nx * 7, y + ny * 7);
    cairo_move_to(cr, bx, by); cairo_line_to(cr, x - nx * 7, y - ny * 7);
    cairo_move_to(cr, bx, by); cairo_line_to(cr, x, y);
    cairo_stroke(cr);
  } else {
    double bx = x - dx * 7, by = y - dy * 7;
    cairo_move_to(cr, bx + nx * 7, by + ny * 7); cairo_line_to(cr, bx - nx * 7, by - ny * 7);
    cairo_stroke(cr);
  }
  if (kind == HEAD_ONE || kind == HEAD_ONE_MANY) {
    double bx = x - dx * (many ? 17 : 12), by = y - dy * (many ? 17 : 12);
    cairo_move_to(cr, bx + nx * 7, by + ny * 7); cairo_line_to(cr, bx - nx * 7, by - ny * 7);
    cairo_stroke(cr);
  }
  if (zero) {
    double cx = x - dx * (many ? 20 : 16), cy = y - dy * (many ? 20 : 16);
    cairo_new_sub_path(cr);
    cairo_arc(cr, cx, cy, 4.5, 0, 2 * G_PI);
    cairo_path_t *p = cairo_copy_path(cr);
    mm_set(cr, ground, 1);
    cairo_fill(cr);
    cairo_restore(cr);
    cairo_save(cr);
    cairo_append_path(cr, p);
    cairo_path_destroy(p);
    cairo_stroke(cr);
  }
  cairo_restore(cr);
}

static double head_len(int h) {
  switch (h) {
  case HEAD_NONE: return 0;
  case HEAD_ARROW: case HEAD_OPEN: return 9;
  case HEAD_TRIANGLE: return 13;
  case HEAD_DIAMOND: case HEAD_ODIAMOND: return 16;
  case HEAD_CIRCLE: return 6;
  case HEAD_CROSS: return 4;
  default: return 0;
  }
}

static void draw_head(cairo_t *cr, double x, double y, double dx, double dy, int h, guint32 ground, guint32 line) {
  if (h >= HEAD_ONE) { er_end(cr, x, y, dx, dy, h, ground); return; }
  if (h == HEAD_ARROW) { mm_arrow_head(cr, x, y, dx, dy, 8 + 1.3 * cairo_get_line_width(cr), 1); return; }
  if (h == HEAD_OPEN) { mm_arrow_head(cr, x, y, dx, dy, 10, 4); return; }
  if (h == HEAD_CIRCLE) { mm_arrow_head(cr, x, y, dx, dy, 14, 2); return; }
  if (h == HEAD_CROSS) { mm_arrow_head(cr, x, y, dx, dy, 14, 3); return; }
  double l = hypot(dx, dy);
  if (l < 1e-9) return;
  dx /= l;
  dy /= l;
  double nx = -dy, ny = dx;
  cairo_save(cr);
  cairo_set_dash(cr, NULL, 0, 0);
  cairo_set_line_width(cr, 1.4);
  if (h == HEAD_TRIANGLE) {
    cairo_move_to(cr, x, y);
    cairo_line_to(cr, x - dx * 13 + nx * 7, y - dy * 13 + ny * 7);
    cairo_line_to(cr, x - dx * 13 - nx * 7, y - dy * 13 - ny * 7);
  } else {
    cairo_move_to(cr, x, y);
    cairo_line_to(cr, x - dx * 8 + nx * 5.5, y - dy * 8 + ny * 5.5);
    cairo_line_to(cr, x - dx * 16, y - dy * 16);
    cairo_line_to(cr, x - dx * 8 - nx * 5.5, y - dy * 8 - ny * 5.5);
  }
  cairo_close_path(cr);
  mm_set(cr, h == HEAD_DIAMOND ? line : ground, 1);
  cairo_fill_preserve(cr);
  mm_set(cr, line, 1);
  cairo_stroke(cr);
  cairo_restore(cr);
}

static void draw_edge(MmGraph *g, cairo_t *cr, int idx, const MmInk *k) {
  Edge *e = E(g, idx);
  if (e->style == ST_HIDDEN) return;
  guint32 col;
  Node *a = N(g, e->a), *b = N(g, e->b);
  if (e->a == e->b) {
    cairo_save(cr);
    edge_ink(g, e, idx, k, cr, &col);
    double x = a->x + a->w / 2, y0 = a->y - a->h / 4, y1 = a->y + a->h / 4;
    if (!along_y(g)) { x = a->x + a->w / 4; }
    if (along_y(g)) {
      cairo_move_to(cr, x, y0);
      cairo_curve_to(cr, x + 34, y0 - 14, x + 34, y1 + 14, x + 6, y1 + 2);
      cairo_stroke(cr);
      if (e->hb) draw_head(cr, x, y1, -1, -.3, e->hb, k->ground, col);
      if (e->label) {
        double lx = x + 30 + e->label->w / 2 + 4;
        mm_text_draw(cr, e->label, lx, a->y, mm_c(k, MM_SOFT));
      }
    } else {
      double y = a->y - a->h / 2, x0 = a->x - a->w / 4, x1 = a->x + a->w / 4;
      cairo_move_to(cr, x0, y);
      cairo_curve_to(cr, x0 - 14, y - 34, x1 + 14, y - 34, x1 + 2, y - 6);
      cairo_stroke(cr);
      if (e->hb) draw_head(cr, x1, y, -.3, 1, e->hb, k->ground, col);
    }
    cairo_restore(cr);
    return;
  }
  if (!e->pts || e->pts->len < 4) return;
  int np = e->pts->len / 2;
  double *p = g_new(double, 2 * (np + 2));
  int m = 0;
  double *src = (double *)e->pts->data;
  gboolean ay = along_y(g);
  Node *ea = e->exit_a ? N(g, e->exit_a - 1) : NULL, *eb = e->exit_b ? N(g, e->exit_b - 1) : NULL;
  p[m++] = a->x; p[m++] = a->y;
  if (ea) {
    double tx = src[2], ty = src[3];
    if (np > 2 || !eb) { tx = src[2]; ty = src[3]; }
    if (ay) { double y = ty > ea->y ? ea->y + ea->h / 2 : ea->y - ea->h / 2; p[m++] = a->x; p[m++] = y; }
    else { double x = tx > ea->x ? ea->x + ea->w / 2 : ea->x - ea->w / 2; p[m++] = x; p[m++] = a->y; }
  }
  for (int i = 1; i < np - 1; i++) { p[m++] = src[2 * i]; p[m++] = src[2 * i + 1]; }
  if (eb) {
    double fx = m >= 2 ? p[m - 2] : a->x, fy = m >= 2 ? p[m - 1] : a->y;
    if (ay) { double y = fy > eb->y ? eb->y + eb->h / 2 : eb->y - eb->h / 2; p[m++] = b->x; p[m++] = y; }
    else { double x = fx > eb->x ? eb->x + eb->w / 2 : eb->x - eb->w / 2; p[m++] = x; p[m++] = b->y; }
  }
  p[m++] = b->x; p[m++] = b->y;
  int n = m / 2;
  clip(g, a, p[2], p[3], &p[0], &p[1]);
  clip(g, b, p[2 * n - 4], p[2 * n - 3], &p[2 * n - 2], &p[2 * n - 1]);
  double *tx = g_new(double, n), *ty = g_new(double, n);
  for (int i = 0; i < n; i++) {
    double dx = 0, dy = 0;
    if (i == 0) { dx = p[2] - p[0]; dy = p[3] - p[1]; }
    else if (i == n - 1) { dx = p[2 * i] - p[2 * i - 2]; dy = p[2 * i + 1] - p[2 * i - 1]; }
    else { dx = p[2 * i + 2] - p[2 * i - 2]; dy = p[2 * i + 3] - p[2 * i - 1]; }
    if (ay) { tx[i] = 0; ty[i] = dy >= 0 ? 1 : -1; } else { tx[i] = dx >= 0 ? 1 : -1; ty[i] = 0; }
    Node *end = i == 0 ? a : i == n - 1 ? b : NULL;
    if (end) {
      double rx = (p[2 * i] - end->x) / MAX(end->w / 2, 1), ry = (p[2 * i + 1] - end->y) / MAX(end->h / 2, 1);
      gboolean side = ay ? fabs(rx) > fabs(ry) + .05 : fabs(ry) > fabs(rx) + .05;
      if (side || end->shape == SH_CIRCLE || end->shape == SH_DIAMOND || end->shape == SH_DCIRCLE || end->shape == SH_CHOICE) {
        double l = hypot(p[2 * i] - end->x, p[2 * i + 1] - end->y);
        if (l > 1e-6) { tx[i] = (p[2 * i] - end->x) / l; ty[i] = (p[2 * i + 1] - end->y) / l; }
        if (i == n - 1) { tx[i] = -tx[i]; ty[i] = -ty[i]; }
      }
    }
  }
  cairo_save(cr);
  edge_ink(g, e, idx, k, cr, &col);
  double sa = head_len(e->ha), sb = head_len(e->hb);
  double x0 = p[0] + tx[0] * sa * .8, y0 = p[1] + ty[0] * sa * .8;
  double xn = p[2 * n - 2] - tx[n - 1] * sb * .8, yn = p[2 * n - 1] - ty[n - 1] * sb * .8;
  cairo_move_to(cr, x0, y0);
  for (int i = 0; i + 1 < n; i++) {
    double ax = i ? p[2 * i] : x0, ay2 = i ? p[2 * i + 1] : y0;
    double bx = i + 1 == n - 1 ? xn : p[2 * i + 2], by = i + 1 == n - 1 ? yn : p[2 * i + 3];
    double d = hypot(bx - ax, by - ay2) * .45;
    cairo_curve_to(cr, ax + tx[i] * d, ay2 + ty[i] * d, bx - tx[i + 1] * d, by - ty[i + 1] * d, bx, by);
  }
  cairo_stroke(cr);
  if (e->hb) draw_head(cr, p[2 * n - 2], p[2 * n - 1], tx[n - 1], ty[n - 1], e->hb, k->ground, col);
  if (e->ha) draw_head(cr, p[0], p[1], -tx[0], -ty[0], e->ha, k->ground, col);
  cairo_restore(cr);
  guint32 soft = mm_c(k, MM_SOFT);
  if (e->la) mm_text_draw(cr, e->la, p[0] + tx[0] * 16 + (ay ? 12 + e->la->w / 2 : 0), p[1] + ty[0] * 16 + (ay ? 0 : -10), soft);
  if (e->lb) mm_text_draw(cr, e->lb, p[2 * n - 2] - tx[n - 1] * 16 + (ay ? 12 + e->lb->w / 2 : 0), p[2 * n - 1] - ty[n - 1] * 16 + (ay ? 0 : -10), soft);
  if (!e->label_set && e->label) { e->lx = (p[0] + p[2 * n - 2]) / 2; e->ly = (p[1] + p[2 * n - 1]) / 2; }
  g_free(p);
  g_free(tx);
  g_free(ty);
}

static void draw_edge_label(MmGraph *g, cairo_t *cr, Edge *e, const MmInk *k) {
  if (!e->label || e->style == ST_HIDDEN || !*e->label->markup) return;
  double w = e->label->w + 10, h = e->label->h + 4;
  mm_round_rect(cr, e->lx - w / 2, e->ly - h / 2, w, h, 4);
  mm_set(cr, k->ground, .94);
  cairo_fill(cr);
  mm_text_draw(cr, e->label, e->lx, e->ly, mm_c(k, MM_SOFT));
  (void)g;
}

static void shape_path(cairo_t *cr, Node *n) {
  double x = n->x - n->w / 2, y = n->y - n->h / 2, w = n->w, h = n->h;
  switch (n->shape) {
  case SH_ROUND: mm_round_rect(cr, x, y, w, h, MIN(10, h / 3)); break;
  case SH_STADIUM: mm_round_rect(cr, x, y, w, h, h / 2); break;
  case SH_CIRCLE: case SH_START: case SH_END: case SH_SMALLCIRCLE: cairo_new_sub_path(cr); cairo_arc(cr, n->x, n->y, w / 2, 0, 2 * G_PI); break;
  case SH_DCIRCLE: cairo_new_sub_path(cr); cairo_arc(cr, n->x, n->y, w / 2, 0, 2 * G_PI); break;
  case SH_DIAMOND: case SH_CHOICE:
    cairo_move_to(cr, n->x, y); cairo_line_to(cr, x + w, n->y); cairo_line_to(cr, n->x, y + h); cairo_line_to(cr, x, n->y); cairo_close_path(cr); break;
  case SH_HEX: { double s = h / 2 * .6; cairo_move_to(cr, x + s, y); cairo_line_to(cr, x + w - s, y); cairo_line_to(cr, x + w, n->y);
    cairo_line_to(cr, x + w - s, y + h); cairo_line_to(cr, x + s, y + h); cairo_line_to(cr, x, n->y); cairo_close_path(cr); break; }
  case SH_ASYM: cairo_move_to(cr, x, y); cairo_line_to(cr, x + w, y); cairo_line_to(cr, x + w, y + h); cairo_line_to(cr, x, y + h);
    cairo_line_to(cr, x + h / 2, n->y); cairo_close_path(cr); break;
  case SH_PARA: case SH_PARA_ALT: case SH_TRAP: case SH_TRAP_ALT: {
    double s = h * .35;
    double tl = n->shape == SH_PARA ? s : n->shape == SH_PARA_ALT ? -s : n->shape == SH_TRAP ? s : -s;
    double bl = n->shape == SH_PARA ? -s : n->shape == SH_PARA_ALT ? s : n->shape == SH_TRAP ? -s : s;
    double tr = n->shape == SH_PARA ? s : n->shape == SH_PARA_ALT ? -s : n->shape == SH_TRAP ? -s : s;
    double br = n->shape == SH_PARA ? -s : n->shape == SH_PARA_ALT ? s : n->shape == SH_TRAP ? s : -s;
    x += s; w -= 2 * s;
    cairo_move_to(cr, x + tl, y); cairo_line_to(cr, x + w + tr, y); cairo_line_to(cr, x + w + br, y + h); cairo_line_to(cr, x + bl, y + h);
    cairo_close_path(cr); break; }
  case SH_CYL: {
    double ry = CLAMP(w * .09, 4, 12), rx = w / 2;
    cairo_save(cr); cairo_new_sub_path(cr);
    cairo_move_to(cr, x, y + ry);
    cairo_restore(cr);
    cairo_save(cr); cairo_translate(cr, n->x, y + ry); cairo_scale(cr, rx, ry); cairo_arc(cr, 0, 0, 1, G_PI, 2 * G_PI); cairo_restore(cr);
    cairo_line_to(cr, x + w, y + h - ry);
    cairo_save(cr); cairo_translate(cr, n->x, y + h - ry); cairo_scale(cr, rx, ry); cairo_arc(cr, 0, 0, 1, 0, G_PI); cairo_restore(cr);
    cairo_close_path(cr); break; }
  case SH_DOC: {
    cairo_move_to(cr, x, y); cairo_line_to(cr, x + w, y); cairo_line_to(cr, x + w, y + h - 6);
    cairo_curve_to(cr, x + w * .75, y + h - 14, x + w * .5, y + h + 4, x, y + h - 4); cairo_close_path(cr); break; }
  case SH_NOTE: {
    double f = 9;
    cairo_move_to(cr, x, y); cairo_line_to(cr, x + w - f, y); cairo_line_to(cr, x + w, y + f); cairo_line_to(cr, x + w, y + h);
    cairo_line_to(cr, x, y + h); cairo_close_path(cr); break; }
  case SH_BAR: mm_round_rect(cr, x, y, w, h, 2); break;
  case SH_BOX: mm_round_rect(cr, x, y, w, h, 3); break;
  case SH_C4: case SH_C4_PERSON: mm_round_rect(cr, x, y, w, h, 8); break;
  case SH_QUEUE: {
    double rx = CLAMP(h * .12, 5, 12), ry = h / 2;
    cairo_move_to(cr, x + rx, y); cairo_line_to(cr, x + w - rx, y);
    cairo_save(cr); cairo_translate(cr, x + w - rx, n->y); cairo_scale(cr, rx, ry); cairo_arc(cr, 0, 0, 1, -G_PI / 2, G_PI / 2); cairo_restore(cr);
    cairo_line_to(cr, x + rx, y + h);
    cairo_save(cr); cairo_translate(cr, x + rx, n->y); cairo_scale(cr, rx, ry); cairo_arc(cr, 0, 0, 1, G_PI / 2, 3 * G_PI / 2); cairo_restore(cr);
    cairo_close_path(cr); break; }
  default: cairo_rectangle(cr, x, y, w, h);
  }
}

static void node_colors(MmGraph *g, Node *n, const MmInk *k, guint32 *fill, guint32 *stroke, guint32 *text, gboolean *no_fill) {
  gboolean note = n->shape == SH_NOTE;
  *fill = mm_c(k, note ? MM_NOTE : MM_FILL);
  *stroke = mm_c(k, note ? MM_NOTEE : MM_EDGE);
  *text = mm_c(k, MM_INK);
  *no_fill = FALSE;
  if (n->st.has_fill) {
    if (n->st.fill == G_MAXUINT32) *no_fill = TRUE;
    else { *fill = n->st.fill; *text = mm_on(n->st.fill); }
  }
  if (n->st.has_stroke) *stroke = n->st.stroke;
  if (n->st.has_color) *text = n->st.color;
  (void)g;
}

static void draw_node(MmGraph *g, cairo_t *cr, Node *n, const MmInk *k) {
  if (n->is_cluster) return;
  guint32 fill, stroke, text;
  gboolean no_fill;
  node_colors(g, n, k, &fill, &stroke, &text, &no_fill);
  cairo_save(cr);
  cairo_set_line_width(cr, n->st.width > 0 ? n->st.width : 1.4);
  if (n->st.dashed) { double d[] = {4, 3}; cairo_set_dash(cr, d, 2, 0); }
  if (n->shape == SH_START || n->shape == SH_BAR) {
    shape_path(cr, n);
    mm_set(cr, n->st.has_fill ? fill : mm_c(k, MM_INK), 1);
    cairo_fill(cr);
    cairo_restore(cr);
    return;
  }
  if (n->shape == SH_END) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, n->x, n->y, n->w / 2 - .8, 0, 2 * G_PI);
    mm_set(cr, mm_c(k, MM_INK), 1);
    cairo_set_line_width(cr, 1.5);
    cairo_stroke(cr);
    cairo_arc(cr, n->x, n->y, n->w / 2 - 4.5, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_restore(cr);
    return;
  }
  if (n->shape == SH_TEXT) { mm_text_draw(cr, n->label, n->x, n->y, n->st.has_color ? n->st.color : mm_c(k, MM_INK)); cairo_restore(cr); return; }
  shape_path(cr, n);
  if (!no_fill) { mm_set(cr, fill, 1); cairo_fill_preserve(cr); }
  mm_set(cr, stroke, 1);
  cairo_stroke(cr);
  double x = n->x - n->w / 2, y = n->y - n->h / 2;
  if (n->shape == SH_SUB) {
    cairo_move_to(cr, x + 8, y); cairo_line_to(cr, x + 8, y + n->h);
    cairo_move_to(cr, x + n->w - 8, y); cairo_line_to(cr, x + n->w - 8, y + n->h);
    cairo_stroke(cr);
  } else if (n->shape == SH_DCIRCLE) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, n->x, n->y, n->w / 2 - 5, 0, 2 * G_PI);
    cairo_stroke(cr);
  } else if (n->shape == SH_CYL) {
    double ry = CLAMP(n->w * .09, 4, 12);
    cairo_save(cr); cairo_translate(cr, n->x, y + ry); cairo_scale(cr, n->w / 2, ry);
    cairo_new_sub_path(cr); cairo_arc(cr, 0, 0, 1, 0, G_PI); cairo_restore(cr);
    cairo_stroke(cr);
  } else if (n->shape == SH_QUEUE) {
    double rx = CLAMP(n->h * .12, 5, 12);
    cairo_save(cr); cairo_translate(cr, x + n->w - rx, n->y); cairo_scale(cr, rx, n->h / 2);
    cairo_new_sub_path(cr); cairo_arc(cr, 0, 0, 1, G_PI / 2, 3 * G_PI / 2); cairo_restore(cr);
    cairo_stroke(cr);
  } else if (n->shape == SH_C4_PERSON) {
    double hx = n->x, hy = y + 13;
    mm_set(cr, text, .92);
    cairo_new_sub_path(cr); cairo_arc(cr, hx, hy, 6.5, 0, 2 * G_PI); cairo_fill(cr);
    cairo_move_to(cr, hx - 12, hy + 21); cairo_curve_to(cr, hx - 12, hy + 9, hx + 12, hy + 9, hx + 12, hy + 21); cairo_close_path(cr); cairo_fill(cr);
  } else if (n->shape == SH_NOTE) {
    cairo_move_to(cr, x + n->w - 9, y); cairo_line_to(cr, x + n->w - 9, y + 9); cairo_line_to(cr, x + n->w, y + 9);
    cairo_stroke(cr);
  }
  cairo_set_dash(cr, NULL, 0, 0);
  if (n->shape == SH_BOX || (n->shape == SH_ROUND && n->parts)) {
    double cy = y + 10;
    if (n->note) { mm_text_draw(cr, n->note, n->x, cy + n->note->h / 2, text); cy += n->note->h; }
    if (n->label) { mm_text_draw(cr, n->label, n->x, cy + n->label->h / 2, text); cy += n->label->h + 10; }
    cairo_set_line_width(cr, 1);
    for (guint i = 0; n->parts && i < n->parts->len; i++) {
      MmText *t = n->parts->pdata[i];
      mm_set(cr, stroke, .9);
      cairo_move_to(cr, x, cy); cairo_line_to(cr, x + n->w, cy); cairo_stroke(cr);
      if (n->shape == SH_ROUND) { mm_text_draw(cr, t, n->x, cy + 2 + t->h / 2, text); cy += t->h + 4; }
      else { mm_text_draw_at(cr, t, x + 12, cy + 6, text, 0); cy += MAX(t->h, 4) + 12; }
    }
    if (n->cells && n->cols) {
      int rows = n->cells->len / n->cols;
      for (int r = 0; r < rows; r++) {
        double rh = ((MmText *)n->cells->pdata[r * n->cols])->h + 8;
        mm_set(cr, stroke, .9);
        cairo_move_to(cr, x, cy); cairo_line_to(cr, x + n->w, cy); cairo_stroke(cr);
        if (r & 1) { cairo_rectangle(cr, x + .7, cy + .5, n->w - 1.4, rh - .5); mm_set(cr, text, .05); cairo_fill(cr); }
        double cx = x + 12;
        for (int c = 0; c < n->cols; c++) {
          if (n->colw[c] <= 0) continue;
          MmText *t = n->cells->pdata[r * n->cols + c];
          mm_text_draw_at(cr, t, cx, cy + 4, c == 3 || c == 2 ? mm_c(k, MM_SOFT) : text, 0);
          cx += n->colw[c] + 16;
        }
        cy += rh;
      }
    }
  } else if (n->label) mm_text_draw(cr, n->label, n->x, n->y + (n->shape == SH_CYL ? CLAMP(n->w * .09, 4, 12) / 2 : n->shape == SH_DOC ? -3 : n->shape == SH_C4_PERSON ? 15 : 0), text);
  cairo_restore(cr);
}

static void draw_cluster(MmGraph *g, cairo_t *cr, Cluster *c, const MmInk *k) {
  mm_round_rect(cr, c->x, c->y, c->w, c->h, 6);
  guint32 fill = c->st.has_fill && c->st.fill != G_MAXUINT32 ? c->st.fill : mm_c(k, MM_GROUP);
  if (!(c->st.has_fill && c->st.fill == G_MAXUINT32)) { mm_set(cr, fill, 1); cairo_fill_preserve(cr); }
  mm_set(cr, c->st.has_stroke ? c->st.stroke : mm_c(k, MM_GROUPE), 1);
  cairo_set_line_width(cr, c->st.width > 0 ? c->st.width : 1);
  if (c->st.dashed) { double d[] = {4, 3}; cairo_set_dash(cr, d, 2, 0); }
  cairo_stroke(cr);
  cairo_set_dash(cr, NULL, 0, 0);
  (void)g;
}

static void draw_cluster_title(MmGraph *g, cairo_t *cr, Cluster *c, const MmInk *k) {
  if (!c->title) return;
  guint32 tc = c->st.has_color ? c->st.color : c->st.has_fill && c->st.fill != G_MAXUINT32 ? mm_on(c->st.fill) : mm_c(k, MM_INK);
  guint32 under = k->ground;
  for (Cluster *q = c; q; q = q->parent >= 0 ? C(g, q->parent) : NULL)
    if (!(q->st.has_fill && q->st.fill == G_MAXUINT32)) { under = q->st.has_fill ? q->st.fill : mm_c(k, MM_GROUP); break; }
  double w = c->title->w + 10, h = c->title->h + 2, cx = c->x + c->w / 2, cy = c->y + 8 + c->title->h / 2;
  mm_round_rect(cr, cx - w / 2, cy - h / 2, w, h, 3);
  mm_set(cr, under, 1);
  cairo_fill(cr);
  mm_text_draw(cr, c->title, cx, cy, tc);
}

void mm_graph_draw(MmGraph *g, cairo_t *cr, const MmInk *k) {
  for (int d = 0; d <= MM_MAX_DEPTH; d++)
    for (guint i = 0; i < g->clusters->len; i++) if (C(g, i)->depth == d) draw_cluster(g, cr, C(g, i), k);
  for (guint i = 0; i < g->edges->len; i++) draw_edge(g, cr, i, k);
  for (guint i = 0; i < g->clusters->len; i++) draw_cluster_title(g, cr, C(g, i), k);
  for (guint i = 0; i < g->nodes->len; i++) draw_node(g, cr, N(g, i), k);
  for (guint i = 0; i < g->edges->len; i++) draw_edge_label(g, cr, E(g, i), k);
}

static void apply_classes(MmGraph *g) {
  for (guint i = 0; i < g->nodes->len; i++) {
    Node *n = N(g, i);
    Style base = n->st, st = {0};
    Style *def = g_hash_table_lookup(g->classdefs, "default");
    if (def) style_merge(&st, def);
    if (n->classes) {
      char **v = g_strsplit(n->classes, " ", -1);
      for (char **c = v; *c; c++) { Style *x = g_hash_table_lookup(g->classdefs, *c); if (x) style_merge(&st, x); }
      g_strfreev(v);
    }
    style_merge(&st, &base);
    n->st = st;
    if (n->is_cluster) style_merge(&C(g, n->is_cluster - 1)->st, &st);
  }
}

MmGraph *mm_graph_parse(MmSrc *s, int kind, MmErr *err) {
  MmGraph *g = g_new0(MmGraph, 1);
  g->kind = kind;
  g->err = err;
  g->nodes = g_ptr_array_new_with_free_func(node_free);
  g->edges = g_ptr_array_new_with_free_func(edge_free);
  g->clusters = g_ptr_array_new_with_free_func(cluster_free);
  g->ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  g->classdefs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  g->link_styles = g_hash_table_new_full(NULL, NULL, NULL, g_free);
  g->dir = kind == MM_FLOW || kind == MM_STATE || kind == MM_CLASS || kind == MM_ER ? DIR_TB : DIR_TB;
  Pending pn = {0};
  ClassBlock cb = {-1};
  for (guint i = 0; i < s->lines->len && !g->bad; i++) {
    MmLine *l = s->lines->pdata[i];
    g->line = l->line;
    const char *t = l->s;
    if (i == 0) {
      const char *sp = strchr(t, ' ');
      if (kind == MM_FLOW && sp) { int d = parse_dir(sp); if (d >= 0) g->dir = d; }
      continue;
    }
    if (kind == MM_FLOW) flow_stmt(g, t);
    else if (kind == MM_STATE) {
      if (*t == '}' || strstr(t, "{")) {
        if (!strcmp(t, "}")) { state_stmt(g, t, &pn); continue; }
      }
      state_stmt(g, t, &pn);
    } else if (kind == MM_CLASS) {
      class_stmt_line(g, t, &cb);
    } else if (kind == MM_C4) c4_stmt(g, t, s);
    else er_stmt(g, t, &cb);
  }
  if (pn.note) g_string_free(pn.note, TRUE);
  if (!g->bad && !g->nodes->len) { g->bad = TRUE; err->why = OD_MERMAID_EMPTY; err->line = 0; }
  if (g->bad) { mm_graph_free(g); return NULL; }
  apply_classes(g);
  if (!layout(g)) { err->why = OD_MERMAID_TOO_BIG; err->line = 0; mm_graph_free(g); return NULL; }
  return g;
}

void mm_graph_size(MmGraph *g, double *w, double *h) {
  *w = g->w;
  *h = g->h;
}

void mm_graph_free(MmGraph *g) {
  if (!g) return;
  g_ptr_array_unref(g->nodes);
  g_ptr_array_unref(g->edges);
  g_ptr_array_unref(g->clusters);
  g_hash_table_unref(g->ids);
  g_hash_table_unref(g->classdefs);
  g_hash_table_unref(g->link_styles);
  g_free(g);
}

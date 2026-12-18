#include "odf.h"
#include "util.h"
#include <math.h>
#include <string.h>

#define MAX_EQ 512
#define HMM (2540.0 / 72.0)

typedef struct {
  int n_eq;
  char *name[MAX_EQ], *formula[MAX_EQ];
  double value[MAX_EQ];
  char state[MAX_EQ];
  double mod[64];
  int n_mod;
  double vx, vy, vw, vh;
  double lw, lh;
  gboolean bad;
} Geo;

typedef struct { Geo *g; const char *s; int depth; } Px;

static double expr(Px *p);

static double lookup(Geo *g, const char *name, int len, int depth) {
  for (int i = 0; i < g->n_eq; i++) {
    if ((int)strlen(g->name[i]) != len || strncmp(g->name[i], name, len)) continue;
    if (g->state[i] == 2) return g->value[i];
    if (g->state[i] == 1 || depth > 60) break;
    g->state[i] = 1;
    Px q = {g, g->formula[i], depth + 1};
    g->value[i] = expr(&q);
    g->state[i] = 2;
    return g->value[i];
  }
  g->bad = TRUE;
  return 0;
}

static void skip(Px *p) { while (g_ascii_isspace(*p->s)) p->s++; }

static gboolean eat(Px *p, char c) {
  skip(p);
  if (*p->s != c) return FALSE;
  p->s++;
  return TRUE;
}

static double atom(Px *p) {
  Geo *g = p->g;
  skip(p);
  if (++p->depth > 200) { g->bad = TRUE; return 0; }
  double v = 0;
  if (eat(p, '(')) {
    v = expr(p);
    if (!eat(p, ')')) g->bad = TRUE;
  } else if (*p->s == '$') {
    char *e;
    long i = strtol(++p->s, &e, 10);
    if (e == p->s || i < 0 || i >= g->n_mod) g->bad = TRUE;
    else v = g->mod[i];
    p->s = e;
  } else if (*p->s == '?') {
    const char *n = ++p->s;
    while (g_ascii_isalnum(*p->s) || *p->s == '_') p->s++;
    v = lookup(g, n, (int)(p->s - n), p->depth);
  } else if (g_ascii_isalpha(*p->s)) {
    const char *n = p->s;
    while (g_ascii_isalnum(*p->s)) p->s++;
    int len = (int)(p->s - n);
    char id[16] = "";
    memcpy(id, n, MIN(len, 15));
    if (eat(p, '(')) {
      double a[3] = {0};
      int k = 0;
      do { double x = expr(p); if (k < 3) a[k] = x; k++; } while (eat(p, ','));
      if (!eat(p, ')')) g->bad = TRUE;
      if (!strcmp(id, "abs")) v = fabs(a[0]);
      else if (!strcmp(id, "sqrt")) v = sqrt(MAX(a[0], 0));
      else if (!strcmp(id, "sin")) v = sin(a[0]);
      else if (!strcmp(id, "cos")) v = cos(a[0]);
      else if (!strcmp(id, "tan")) v = tan(a[0]);
      else if (!strcmp(id, "atan")) v = atan(a[0]);
      else if (!strcmp(id, "atan2")) v = atan2(a[0], a[1]);
      else if (!strcmp(id, "min")) v = MIN(a[0], a[1]);
      else if (!strcmp(id, "max")) v = MAX(a[0], a[1]);
      else if (!strcmp(id, "if")) v = a[0] > 0 ? a[1] : a[2];
      else g->bad = TRUE;
    } else if (!strcmp(id, "pi")) v = G_PI;
    else if (!strcmp(id, "left")) v = g->vx;
    else if (!strcmp(id, "top")) v = g->vy;
    else if (!strcmp(id, "right")) v = g->vx + g->vw;
    else if (!strcmp(id, "bottom")) v = g->vy + g->vh;
    else if (!strcmp(id, "width")) v = g->vw;
    else if (!strcmp(id, "height")) v = g->vh;
    else if (!strcmp(id, "logwidth")) v = g->lw;
    else if (!strcmp(id, "logheight")) v = g->lh;
    else if (!strcmp(id, "xstretch") || !strcmp(id, "ystretch")) v = 0;
    else if (!strcmp(id, "hasstroke") || !strcmp(id, "hasfill")) v = 1;
    else g->bad = TRUE;
  } else {
    char *e;
    v = g_ascii_strtod(p->s, &e);
    if (e == p->s) { g->bad = TRUE; p->s += *p->s != 0; }
    else p->s = e;
  }
  p->depth--;
  return v;
}

static double unary(Px *p) {
  if (eat(p, '-')) return -atom(p);
  eat(p, '+');
  return atom(p);
}

static double term(Px *p) {
  double v = unary(p);
  while (!p->g->bad) {
    if (eat(p, '*')) v *= unary(p);
    else if (eat(p, '/')) { double d = unary(p); v = d != 0 ? v / d : 0; }
    else break;
  }
  return v;
}

static double expr(Px *p) {
  double v = term(p);
  while (!p->g->bad) {
    if (eat(p, '+')) v += term(p);
    else if (eat(p, '-')) v -= term(p);
    else break;
  }
  return v;
}

static gboolean param(Geo *g, const char **s, double *v) {
  while (g_ascii_isspace(**s) || **s == ',') (*s)++;
  if (!**s || (g_ascii_isalpha(**s))) return FALSE;
  Px p = {g, *s, 0};
  *v = eat(&p, '-') ? -atom(&p) : atom(&p);
  *s = p.s;
  return !g->bad && isfinite(*v);
}

typedef struct { SlGeom *geom; double x, y, ox, oy; } Out;

static SlPath *cur_path(Out *o) {
  if (!o->geom->n_paths) {
    o->geom->paths = g_new0(SlPath, 1);
    o->geom->n_paths = 1;
    o->geom->paths[0].fill = o->geom->paths[0].stroke = TRUE;
  }
  return &o->geom->paths[o->geom->n_paths - 1];
}

static void add(Out *o, SlPathOp op, const double *v, int n) {
  SlPath *p = cur_path(o);
  p->cmds = g_renew(SlPathCmd, p->cmds, p->n_cmds + 1);
  SlPathCmd *c = &p->cmds[p->n_cmds++];
  memset(c, 0, sizeof *c);
  c->op = op;
  for (int i = 0; i < n; i++) c->p[i] = (float)(v[i] - (i % 2 ? o->oy : o->ox));
  if (n >= 2) { o->x = v[n - 2]; o->y = v[n - 1]; }
}

static void point(Out *o, SlPathOp op, double x, double y) { add(o, op, (double[]){x, y}, 2); }

static void arc(Out *o, double cx, double cy, double rx, double ry, double a, double sw, gboolean move) {
  point(o, move ? SL_PATH_MOVE : SL_PATH_LINE, cx + rx * cos(a), cy + ry * sin(a));
  int n = CLAMP((int)ceil(fabs(sw) / (G_PI / 2) - 1e-6), 1, 8);
  double d = sw / n, k = 4.0 / 3 * tan(d / 4);
  for (int i = 0; i < n; i++, a += d) {
    double c0 = cos(a), s0 = sin(a), c1 = cos(a + d), s1 = sin(a + d);
    add(o, SL_PATH_CUBIC, (double[]){cx + rx * (c0 - k * s0), cy + ry * (s0 + k * c0), cx + rx * (c1 + k * s1),
                                     cy + ry * (s1 - k * c1), cx + rx * c1, cy + ry * s1}, 6);
  }
}

static gboolean build(Geo *g, const char *s, Out *o) {
  static const struct { char c; int n; } args[] = {
    {'M', 2}, {'L', 2}, {'C', 6}, {'Q', 4}, {'T', 6}, {'U', 6}, {'A', 8}, {'B', 8}, {'W', 8}, {'V', 8}, {'X', 2}, {'Y', 2}, {'G', 4},
  };
  int total = 0;
  gboolean ended = FALSE;
  while (*s) {
    while (g_ascii_isspace(*s) || *s == ',') s++;
    if (!*s) break;
    if (!g_ascii_isalpha(*s)) return FALSE;
    char c = *s++;
    if (c == 'N') { ended = TRUE; continue; }
    if (ended) {
      o->geom->paths = g_renew(SlPath, o->geom->paths, o->geom->n_paths + 1);
      SlPath *p = &o->geom->paths[o->geom->n_paths++];
      memset(p, 0, sizeof *p);
      p->fill = p->stroke = TRUE;
      ended = FALSE;
    }
    if (c == 'F') { cur_path(o)->fill = FALSE; continue; }
    if (c == 'S') { cur_path(o)->stroke = FALSE; continue; }
    if (c == 'Z') { if (cur_path(o)->n_cmds) add(o, SL_PATH_CLOSE, NULL, 0); continue; }
    if (strchr("HIJK", c)) continue;
    int n = 0;
    for (guint i = 0; i < G_N_ELEMENTS(args); i++) if (args[i].c == c) n = args[i].n;
    if (!n) return FALSE;
    double v[8];
    for (int rep = 0;; rep++) {
      int k = 0;
      while (k < n && param(g, &s, &v[k])) k++;
      if (g->bad || (k && k < n)) return FALSE;
      if (!k) break;
      if (++total > 20000) return FALSE;
      switch (c) {
        case 'M': point(o, rep ? SL_PATH_LINE : SL_PATH_MOVE, v[0], v[1]); break;
        case 'L': point(o, SL_PATH_LINE, v[0], v[1]); break;
        case 'C': add(o, SL_PATH_CUBIC, v, 6); break;
        case 'Q': add(o, SL_PATH_QUAD, v, 4); break;
        case 'T': case 'U': {
          double a = v[4] * G_PI / 180, sw = (v[5] - v[4]) * G_PI / 180;
          if (sw == 0) break;
          while (sw < 0) sw += 2 * G_PI;
          arc(o, v[0], v[1], v[2], v[3], a, MIN(sw, 2 * G_PI), c == 'U' || !cur_path(o)->n_cmds);
          break;
        }
        case 'A': case 'B': case 'W': case 'V': {
          double cx = (v[0] + v[2]) / 2, cy = (v[1] + v[3]) / 2, rx = fabs(v[2] - v[0]) / 2, ry = fabs(v[3] - v[1]) / 2;
          if (rx <= 0 || ry <= 0) { point(o, SL_PATH_LINE, v[6], v[7]); break; }
          double a = atan2((v[5] - cy) / ry, (v[4] - cx) / rx), b = atan2((v[7] - cy) / ry, (v[6] - cx) / rx), sw = b - a;
          gboolean cw = c == 'W' || c == 'V';
          if (cw) while (sw <= 1e-9) sw += 2 * G_PI;
          else while (sw >= -1e-9) sw -= 2 * G_PI;
          arc(o, cx, cy, rx, ry, a, sw, c == 'B' || c == 'V' || !cur_path(o)->n_cmds);
          break;
        }
        case 'X': case 'Y': {
          const double q = 0.5522847498;
          double x0 = o->x, y0 = o->y, dx = v[0] - x0, dy = v[1] - y0;
          if ((c == 'X') == (rep % 2 == 0))
            add(o, SL_PATH_CUBIC, (double[]){x0 + q * dx, y0, v[0], v[1] - q * dy, v[0], v[1]}, 6);
          else add(o, SL_PATH_CUBIC, (double[]){x0, y0 + q * dy, v[0] - q * dx, v[1], v[0], v[1]}, 6);
          break;
        }
        case 'G': {
          double a = v[2] * G_PI / 180, sw = v[3] * G_PI / 180;
          if (v[0] <= 0 || v[1] <= 0 || sw == 0) break;
          double t0 = atan2(v[0] * sin(a), v[1] * cos(a)), t1 = atan2(v[0] * sin(a + sw), v[1] * cos(a + sw)), d = t1 - t0;
          if (fabs(sw) >= 2 * G_PI - 1e-6) d = sw > 0 ? 2 * G_PI : -2 * G_PI;
          else if (sw > 0) while (d <= 0) d += 2 * G_PI;
          else while (d >= 0) d -= 2 * G_PI;
          arc(o, o->x - v[0] * cos(t0), o->y - v[1] * sin(t0), v[0], v[1], t0, d, FALSE);
          break;
        }
      }
    }
  }
  return total > 0;
}

static int numbers(const char *s, double *v, int max) {
  int n = 0;
  while (s && n < max) {
    while (g_ascii_isspace(*s) || *s == ',') s++;
    char *e;
    double d = g_ascii_strtod(s, &e);
    if (e == s) break;
    v[n++] = d;
    s = e;
  }
  return n;
}

SlGeom *sl_odf_geometry(xmlNodePtr eg, double w, double h, double text[4]) {
  for (int i = 0; i < 4; i++) text[i] = 0;
  char *path = NULL;
  for (xmlAttrPtr a = eg->properties; a; a = a->next) {
    if (strcmp((const char *)a->name, "enhanced-path") || (path && (!a->ns || !strstr((const char *)a->ns->href, "openoffice")))) continue;
    xmlChar *v = xmlNodeListGetString(eg->doc, a->children, 1);
    g_free(path);
    path = g_strdup(v ? (const char *)v : "");
    xmlFree(v);
  }
  if (!path || w <= 0 || h <= 0) { g_free(path); return NULL; }
  Geo *g = g_new0(Geo, 1);
  g->lw = w * HMM;
  g->lh = h * HMM;
  double vb[4] = {0, 0, 21600, 21600};
  char *v = od_xml_attr(eg, "viewBox");
  if (v) numbers(v, vb, 4);
  g_free(v);
  g->vx = vb[0];
  g->vy = vb[1];
  g->vw = vb[2] > 0 ? vb[2] : g->lw;
  g->vh = vb[3] > 0 ? vb[3] : g->lh;
  v = od_xml_attr(eg, "modifiers");
  g->n_mod = v ? numbers(v, g->mod, G_N_ELEMENTS(g->mod)) : 0;
  g_free(v);
  OD_XML_FOREACH(e, eg) {
    if (!od_xml_is(e, "equation") || g->n_eq >= MAX_EQ) continue;
    char *n = od_xml_attr(e, "name"), *f = od_xml_attr(e, "formula");
    if (n && f) {
      g->name[g->n_eq] = n;
      g->formula[g->n_eq++] = f;
    } else { g_free(n); g_free(f); }
  }
  SlGeom *geom = g_new0(SlGeom, 1);
  Out o = {geom, 0, 0, g->vx, g->vy};
  gboolean ok = build(g, path, &o);
  g_free(path);
  if (ok) {
    for (int i = 0; i < geom->n_paths; i++) {
      geom->paths[i].w = (float)g->vw;
      geom->paths[i].h = (float)g->vh;
    }
    v = od_xml_attr(eg, "text-areas");
    const char *s = v;
    double a[4];
    int n = 0;
    while (s && n < 4 && param(g, &s, &a[n])) n++;
    if (n == 4 && a[2] > a[0] && a[3] > a[1]) {
      double sx = w / g->vw, sy = h / g->vh;
      text[0] = CLAMP((a[0] - g->vx) * sx, 0, w / 2);
      text[1] = CLAMP((a[1] - g->vy) * sy, 0, h / 2);
      text[2] = CLAMP((g->vx + g->vw - a[2]) * sx, 0, w / 2);
      text[3] = CLAMP((g->vy + g->vh - a[3]) * sy, 0, h / 2);
    }
    g_free(v);
  } else {
    for (int i = 0; i < geom->n_paths; i++) g_free(geom->paths[i].cmds);
    g_free(geom->paths);
    g_clear_pointer(&geom, g_free);
  }
  for (int i = 0; i < g->n_eq; i++) { g_free(g->name[i]); g_free(g->formula[i]); }
  g_free(g);
  return geom;
}

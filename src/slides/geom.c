#include "model.h"
#include "geom.h"
#include "presets.h"
#include "corners.h"
#include "../util.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_VARS 1200
#define ANG (G_PI / 180 / 60000)

typedef struct { const char *name; int len; double v; } Var;

typedef struct {
  Var *vars;
  int n;
  const char *p;
} Env;

static void put(Env *e, const char *name, int len, double v) {
  if (e->n < MAX_VARS) e->vars[e->n++] = (Var){name, len, isfinite(v) ? v : 0};
}

static gboolean word(Env *e, const char **w, int *len) {
  while (*e->p == ' ') e->p++;
  *w = e->p;
  while (*e->p && *e->p != ' ' && *e->p != '\n') e->p++;
  *len = (int)(e->p - *w);
  return *len > 0;
}

static double arg(Env *e) {
  const char *w;
  int len;
  if (!word(e, &w, &len)) return 0;
  if (*w == '-' || *w == '+' || g_ascii_isdigit(*w)) {
    char *end;
    double v = g_ascii_strtod(w, &end);
    if (end == w + len) return v;
  }
  for (int i = e->n - 1; i >= 0; i--) if (e->vars[i].len == len && !memcmp(e->vars[i].name, w, len)) return e->vars[i].v;
  return 0;
}

static double formula(Env *e) {
  const char *op;
  int n;
  if (!word(e, &op, &n)) return 0;
#define OP(s) (n == (int)strlen(s) && !memcmp(op, s, n))
  double x = arg(e);
  if (OP("val")) return x;
  if (OP("abs")) return fabs(x);
  if (OP("sqrt")) return x > 0 ? sqrt(x) : 0;
  double y = arg(e);
  if (OP("sin")) return x * sin(y * ANG);
  if (OP("cos")) return x * cos(y * ANG);
  if (OP("tan")) return x * tan(y * ANG);
  if (OP("at2")) return x || y ? atan2(y, x) / ANG : 0;
  if (OP("max")) return MAX(x, y);
  if (OP("min")) return MIN(x, y);
  double z = arg(e);
  if (OP("*/")) return z ? x * y / z : 0;
  if (OP("+-")) return x + y - z;
  if (OP("+/")) return z ? (x + y) / z : 0;
  if (OP("?:")) return x > 0 ? y : z;
  if (OP("pin")) return y < x ? x : y > z ? z : y;
  if (OP("mod")) return sqrt(x * x + y * y + z * z);
  if (OP("cat2")) return x * cos(atan2(z, y));
  if (OP("sat2")) return x * sin(atan2(z, y));
#undef OP
  return 0;
}

static const char *preset_src(const char *name) {
  int lo = 0, hi = G_N_ELEMENTS(presets) - 1;
  while (name && lo <= hi) {
    int m = (lo + hi) / 2, c = strcmp(name, presets[m].name);
    if (!c) return presets[m].src;
    if (c < 0) hi = m - 1; else lo = m + 1;
  }
  return NULL;
}

gboolean sl_geom_one_adj(const char *prst) {
  const char *s = preset_src(prst);
  return s && strstr(s, "a adj ") != NULL;
}

SlGeom *sl_geom_eval_plain(const SlShape *sh, double w, double h, double text[4]) {
  if (text) { text[0] = text[1] = 0; text[2] = w; text[3] = h; }
  const char *src = sh->geom_src ? sh->geom_src : preset_src(sh->prst);
  if (!src) return NULL;
  Env e = {.vars = g_new(Var, MAX_VARS)};
  double W = w * SL_EMU_PER_PT, H = h * SL_EMU_PER_PT, ss = MIN(W, H);
  static const struct { const char *n; int of, div; } dims[] = {
    {"w", 0, 1}, {"h", 1, 1}, {"r", 0, 1}, {"b", 1, 1}, {"hc", 0, 2}, {"vc", 1, 2}, {"ss", 2, 1}, {"wd2", 0, 2}, {"hd2", 1, 2}, {"ssd2", 2, 2},
    {"wd3", 0, 3}, {"hd3", 1, 3}, {"wd4", 0, 4}, {"hd4", 1, 4}, {"ssd4", 2, 4}, {"wd5", 0, 5}, {"hd5", 1, 5}, {"wd6", 0, 6}, {"hd6", 1, 6},
    {"ssd6", 2, 6}, {"wd8", 0, 8}, {"hd8", 1, 8}, {"ssd8", 2, 8}, {"wd10", 0, 10}, {"hd10", 1, 10}, {"wd12", 0, 12}, {"hd12", 1, 12},
    {"ssd16", 2, 16}, {"wd32", 0, 32}, {"ssd32", 2, 32}};
  static const struct { const char *n; double v; } consts[] = {
    {"l", 0}, {"t", 0}, {"cd2", 10800000}, {"cd4", 5400000}, {"cd8", 2700000}, {"3cd4", 16200000}, {"3cd8", 8100000}, {"5cd8", 13500000}, {"7cd8", 18900000}};
  for (guint i = 0; i < G_N_ELEMENTS(dims); i++) put(&e, dims[i].n, strlen(dims[i].n), (dims[i].of == 0 ? W : dims[i].of == 1 ? H : ss) / dims[i].div);
  for (guint i = 0; i < G_N_ELEMENTS(consts); i++) put(&e, consts[i].n, strlen(consts[i].n), consts[i].v);
  put(&e, "ls", 2, MAX(W, H));
  GArray *paths = g_array_new(FALSE, TRUE, sizeof(SlPath)), *cmds = NULL;
  double sx = 1, sy = 1;
#define FLUSH() G_STMT_START { if (cmds) { SlPath *q = &g_array_index(paths, SlPath, paths->len - 1); \
    q->n_cmds = cmds->len; q->cmds = (SlPathCmd *)g_array_free(cmds, FALSE); cmds = NULL; } } G_STMT_END
  for (const char *l = src; l && *l;) {
    const char *next = strchr(l, '\n'), *name;
    int len;
    e.p = l + 1;
    switch (*l) {
      case 'a':
        if (word(&e, &name, &len)) {
          double v = formula(&e);
          int i = len == 3 && !memcmp(name, "adj", 3) ? 0 : len == 4 && !memcmp(name, "adj", 3) && name[3] >= '1' && name[3] <= '8' ? name[3] - '1' : -1;
          put(&e, name, len, i >= 0 && !isnan(sh->adj[i]) ? sh->adj[i] : v);
        }
        break;
      case 'g':
        if (word(&e, &name, &len)) { double v = formula(&e); put(&e, name, len, v); }
        break;
      case 'r':
        if (text) for (int i = 0; i < 4; i++) text[i] = arg(&e) / SL_EMU_PER_PT;
        break;
      case 'p': {
        FLUSH();
        double pw = arg(&e), ph = arg(&e);
        sx = pw > 0 ? w / pw : 1 / SL_EMU_PER_PT;
        sy = ph > 0 ? h / ph : 1 / SL_EMU_PER_PT;
        SlPath p = {.fill = TRUE};
        if (word(&e, &name, &len)) {
          p.fill = strncmp(name, "none", 4) != 0;
          p.shade = !strncmp(name, "lightenLess", 11) ? 20 : !strncmp(name, "lighten", 7) ? 40 : !strncmp(name, "darkenLess", 10) ? -20 : !strncmp(name, "darken", 6) ? -40 : 0;
        }
        p.stroke = arg(&e) != 0;
        g_array_append_val(paths, p);
        cmds = g_array_new(FALSE, TRUE, sizeof(SlPathCmd));
        break;
      }
      case 'M': case 'L': case 'C': case 'Q': {
        SlPathCmd c = {.op = *l == 'M' ? SL_PATH_MOVE : *l == 'L' ? SL_PATH_LINE : *l == 'C' ? SL_PATH_CUBIC : SL_PATH_QUAD};
        int n = *l == 'C' ? 6 : *l == 'Q' ? 4 : 2;
        for (int i = 0; i < n; i++) c.p[i] = (float)(arg(&e) * (i % 2 ? sy : sx));
        if (cmds) g_array_append_val(cmds, c);
        break;
      }
      case 'A': {
        SlPathCmd c = {.op = SL_PATH_ARC};
        c.p[0] = (float)(arg(&e) * sx);
        c.p[1] = (float)(arg(&e) * sy);
        c.p[2] = (float)(arg(&e) / 60000);
        c.p[3] = (float)(arg(&e) / 60000);
        if (cmds) g_array_append_val(cmds, c);
        break;
      }
      case 'Z': { SlPathCmd c = {.op = SL_PATH_CLOSE}; if (cmds) g_array_append_val(cmds, c); break; }
    }
    l = next ? next + 1 : NULL;
  }
  FLUSH();
  g_free(e.vars);
  SlGeom *g = g_new0(SlGeom, 1);
  g->n_paths = paths->len;
  g->paths = (SlPath *)g_array_free(paths, FALSE);
  if (text && (text[2] - text[0] < 1 || text[3] - text[1] < 1 || !isfinite(text[0] + text[1] + text[2] + text[3]))) {
    text[0] = text[1] = 0;
    text[2] = w;
    text[3] = h;
  }
  return g;
}

SlGeom *sl_geom_eval(const SlShape *sh, double w, double h, double text[4]) {
  return sl_corners_apply(sh, sl_geom_eval_plain(sh, w, h, text), w, h);
}

void sl_geom_free(SlGeom *g) {
  if (!g) return;
  for (int i = 0; i < g->n_paths; i++) g_free(g->paths[i].cmds);
  g_free(g->paths);
  g_free(g);
}

void sl_shape_text_box(const SlShape *sh, double w, double h, double box[4]) {
  if (sh->has_tx_box) {
    for (int i = 0; i < 4; i++) box[i] = sh->tx_box[i] * (i % 2 ? h : w);
    return;
  }
  double t[4] = {0, 0, w, h};
  if (!sh->geom && !sh->is_line && (sh->geom_src || (sh->prst && strcmp(sh->prst, "rect")))) sl_geom_free(sl_geom_eval(sh, w, h, t));
  box[0] = sh->flip_h ? w - t[2] : t[0];
  box[1] = sh->flip_v ? h - t[3] : t[1];
  box[2] = t[2] - t[0];
  box[3] = t[3] - t[1];
}

static void add_word(GString *o, xmlNodePtr n, const char *attr, const char *def) {
  char *v = od_xml_attr(n, attr);
  g_string_append_c(o, ' ');
  g_string_append(o, v && *v ? g_strdelimit(v, " \n\r\t", '_') : def);
  g_free(v);
}

char *sl_geom_program(xmlNodePtr cg) {
  xmlNodePtr pl = od_xml_child(cg, "pathLst");
  if (!od_xml_child(pl, "path")) return NULL;
  GString *o = g_string_new(NULL);
  for (int k = 0; k < 2; k++)
    OD_XML_FOREACH(gd, od_xml_child(cg, k ? "gdLst" : "avLst")) {
      char *f = od_xml_attr(gd, "fmla");
      if (f) {
        g_string_append(o, k ? "g" : "a");
        add_word(o, gd, "name", "_");
        g_string_append_printf(o, " %s\n", g_strdelimit(g_strstrip(f), "\n\r\t", ' '));
      }
      g_free(f);
    }
  xmlNodePtr r = od_xml_child(cg, "rect");
  if (r) {
    g_string_append_c(o, 'r');
    add_word(o, r, "l", "l"); add_word(o, r, "t", "t"); add_word(o, r, "r", "r"); add_word(o, r, "b", "b");
    g_string_append_c(o, '\n');
  }
  OD_XML_FOREACH(p, pl) {
    if (!od_xml_is(p, "path")) continue;
    g_string_append_c(o, 'p');
    add_word(o, p, "w", "0"); add_word(o, p, "h", "0"); add_word(o, p, "fill", "norm");
    char *st = od_xml_attr(p, "stroke");
    g_string_append(o, st && (!strcmp(st, "0") || !strcmp(st, "false")) ? " 0\n" : " 1\n");
    g_free(st);
    OD_XML_FOREACH(c, p) {
      const char *n = (const char *)c->name;
      if (!strcmp(n, "close")) { g_string_append(o, "Z\n"); continue; }
      if (!strcmp(n, "arcTo")) {
        g_string_append_c(o, 'A');
        add_word(o, c, "wR", "0"); add_word(o, c, "hR", "0"); add_word(o, c, "stAng", "0"); add_word(o, c, "swAng", "0");
      } else {
        char k = !strcmp(n, "moveTo") ? 'M' : !strcmp(n, "lnTo") ? 'L' : !strcmp(n, "cubicBezTo") ? 'C' : !strcmp(n, "quadBezTo") ? 'Q' : 0;
        if (!k) continue;
        g_string_append_c(o, k);
        OD_XML_FOREACH(pt, c) { add_word(o, pt, "x", "0"); add_word(o, pt, "y", "0"); }
      }
      g_string_append_c(o, '\n');
    }
  }
  return g_string_free(o, FALSE);
}

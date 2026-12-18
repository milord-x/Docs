#include "timing.h"
#include "pptx.h"
#include "util.h"
#include <libxml/parser.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DEPTH 60
#define MAX_NODES 20000
#define MAX_KEYS 2000
#define MAX_FRAGS 400

SlTiming *sl_timing_new(const char *xml, gboolean odf) {
  SlTiming *t = g_new0(SlTiming, 1);
  t->ref = 1;
  t->xml = g_strdup(xml);
  t->odf = odf;
  t->rels = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  return t;
}

SlTiming *sl_timing_ref(SlTiming *t) {
  if (t) t->ref++;
  return t;
}

static void key_clear(SlKey *k) {
  g_free(k->s);
  g_free(k->fmla);
}

static void tn_free(SlTn *n) {
  for (SlTn *c = n->first, *next; c; c = next) { next = c->next; tn_free(c); }
  for (int i = 0; i < n->n_keys; i++) key_clear(&n->keys[i]);
  g_free(n->keys);
  key_clear(&n->from);
  key_clear(&n->to);
  key_clear(&n->by);
  g_free(n->filter);
  g_free(n->pts);
  g_free(n->cmd);
  g_free(n->tgt.part);
  g_free(n);
}

void sl_timing_unref(SlTiming *t) {
  if (!t || --t->ref > 0) return;
  if (t->root) tn_free(t->root);
  g_hash_table_unref(t->rels);
  if (t->paras) g_hash_table_unref(t->paras);
  g_free(t->xml);
  g_free(t);
}

static gboolean pptx_color(gpointer data, xmlNodePtr parent, SlColor *out) {
  gpointer *d = data;
  return sl_pptx_color(d[0], d[1], parent, out);
}

SlTiming *sl_timing_get(SlPres *p, const SlSlide *s) {
  SlTiming *t = s->timing;
  if (t && !t->parsed) {
    gpointer d[2] = {p, (gpointer)s};
    sl_timing_parse(t, pptx_color, d);
  }
  return t;
}

gboolean sl_fx_parse(const char *f, SlFx *fx) {
  static const struct { const char *name; SlFxKind kind; } kinds[] = {
    {"fade", SL_FX_FADE}, {"dissolve", SL_FX_DISSOLVE}, {"wipe", SL_FX_WIPE}, {"barn", SL_FX_SPLIT}, {"box", SL_FX_BOX},
    {"circle", SL_FX_CIRCLE}, {"diamond", SL_FX_DIAMOND}, {"plus", SL_FX_PLUS}, {"blinds", SL_FX_BLINDS}, {"checkerboard", SL_FX_CHECKER},
    {"randombar", SL_FX_BARS}, {"randomBar", SL_FX_BARS}, {"strips", SL_FX_STRIPS}, {"wedge", SL_FX_WEDGE}, {"wheel", SL_FX_WHEEL}, {"slide", SL_FX_SLIDE},
  };
  memset(fx, 0, sizeof *fx);
  if (!f) return FALSE;
  const char *a = strchr(f, '(');
  gsize n = a ? (gsize)(a - f) : strlen(f);
  for (guint i = 0; i < G_N_ELEMENTS(kinds); i++) if (strlen(kinds[i].name) == n && !strncmp(kinds[i].name, f, n)) fx->kind = kinds[i].kind;
  if (!fx->kind) { fx->kind = SL_FX_FADE; return FALSE; }
  a = a ? a + 1 : "";
  fx->in = g_str_has_prefix(a, "in");
  fx->horz = strstr(a, "orizontal") || g_str_has_prefix(a, "across");
  fx->n = CLAMP(atoi(a), 1, 16);
  switch (fx->kind) {
    case SL_FX_WIPE:
      fx->dx = g_str_has_prefix(a, "left") ? 1 : g_str_has_prefix(a, "right") ? -1 : 0;
      fx->dy = g_str_has_prefix(a, "up") ? 1 : g_str_has_prefix(a, "down") ? -1 : 0;
      if (!fx->dx && !fx->dy) fx->dx = 1;
      break;
    case SL_FX_SLIDE:
      fx->dx = strstr(a, "Left") ? 1 : strstr(a, "Right") ? -1 : 0;
      fx->dy = strstr(a, "Top") ? 1 : strstr(a, "Bottom") ? -1 : 0;
      if (!fx->dx && !fx->dy) fx->dy = -1;
      break;
    case SL_FX_STRIPS:
      fx->dx = strstr(a, "Left") ? -1 : 1;
      fx->dy = g_str_has_prefix(a, "up") ? -1 : 1;
      break;
    default: break;
  }
  return TRUE;
}

gboolean sl_fx_parse_smil(const char *type, const char *sub, gboolean reverse, SlFx *fx) {
  memset(fx, 0, sizeof *fx);
  fx->kind = SL_FX_FADE;
  fx->n = 1;
  if (!type) return FALSE;
  if (!sub) sub = "";
  int s = reverse ? -1 : 1;
  fx->horz = strstr(sub, "orizontal") || !strcmp(sub, "across") || !strcmp(sub, "down");
  if (!strcmp(type, "fade")) return TRUE;
  if (!strcmp(type, "barWipe")) { fx->kind = SL_FX_WIPE; if (strstr(sub, "top")) fx->dy = s; else fx->dx = s; }
  else if (!strcmp(type, "barnDoorWipe")) { fx->kind = SL_FX_SPLIT; fx->in = reverse; fx->horz = strstr(sub, "orizontal") != NULL; }
  else if (!strcmp(type, "irisWipe")) { fx->kind = strstr(sub, "iamond") ? SL_FX_DIAMOND : SL_FX_BOX; fx->in = reverse; }
  else if (!strcmp(type, "ellipseWipe")) { fx->kind = SL_FX_CIRCLE; fx->in = reverse; }
  else if (!strcmp(type, "fourBoxWipe")) { fx->kind = SL_FX_PLUS; fx->in = strstr(sub, "In") ? !reverse : reverse; }
  else if (!strcmp(type, "blindsWipe")) fx->kind = SL_FX_BLINDS;
  else if (!strcmp(type, "checkerBoardWipe")) { fx->kind = SL_FX_CHECKER; fx->horz = !strcmp(sub, "across"); }
  else if (!strcmp(type, "randomBarWipe")) fx->kind = SL_FX_BARS;
  else if (!strcmp(type, "waterfallWipe")) {
    fx->kind = SL_FX_STRIPS;
    fx->dx = strstr(sub, "Left") ? -1 : 1;
    fx->dy = 1;
    if (reverse) { fx->dx = -fx->dx; fx->dy = -1; }
  }
  else if (!strcmp(type, "fanWipe")) fx->kind = SL_FX_WEDGE;
  else if (!strcmp(type, "clockWipe")) fx->kind = SL_FX_WHEEL;
  else if (!strcmp(type, "pinWheelWipe")) {
    fx->kind = SL_FX_WHEEL;
    fx->n = g_str_has_prefix(sub, "two") ? 2 : g_str_has_prefix(sub, "three") ? 3 : g_str_has_prefix(sub, "four") ? 4 : g_str_has_prefix(sub, "eight") ? 8 : 1;
  }
  else if (!strcmp(type, "slideWipe") || !strcmp(type, "pushWipe")) {
    fx->kind = SL_FX_SLIDE;
    fx->dx = strstr(sub, "Left") ? s : strstr(sub, "Right") ? -s : 0;
    fx->dy = strstr(sub, "Top") ? s : strstr(sub, "Bottom") ? -s : 0;
    if (!fx->dx && !fx->dy) fx->dy = -1;
  }
  else if (!strcmp(type, "dissolve")) fx->kind = SL_FX_DISSOLVE;
  else return FALSE;
  return TRUE;
}

typedef struct { const char *p; const double *v; int depth; gboolean ok; } Fm;

static double fm_sum(Fm *f);

static void fm_ws(Fm *f) { while (*f->p == ' ' || *f->p == '\t' || *f->p == '\n') f->p++; }

static double fm_atom(Fm *f) {
  fm_ws(f);
  if (++f->depth > 100) { f->ok = FALSE; return 0; }
  double r = 0;
  char c = *f->p;
  if (c == '(') {
    f->p++;
    r = fm_sum(f);
    fm_ws(f);
    if (*f->p == ')') f->p++; else f->ok = FALSE;
  } else if (c == '-' || c == '+') { f->p++; r = fm_atom(f); if (c == '-') r = -r; }
  else if (c == '$') { f->p++; r = f->v[0]; }
  else if (g_ascii_isdigit(c) || c == '.') {
    char *e;
    r = g_ascii_strtod(f->p, &e);
    if (e == f->p) f->ok = FALSE;
    f->p = e;
  } else if (g_ascii_isalpha(c) || c == '#') {
    char w[24];
    guint n = 0;
    while ((g_ascii_isalnum(*f->p) || *f->p == '_' || *f->p == '#' || *f->p == '.') && n < sizeof w - 1) w[n++] = *f->p++;
    w[n] = 0;
    static const char *const base[] = {"#ppt_x", "#ppt_y", "#ppt_w", "#ppt_h", "ppt_x", "ppt_y", "ppt_w", "ppt_h"},
      *const odf[] = {"x", "y", "width", "height"};
    for (int i = 0; i < 8; i++) if (!strcmp(w, base[i])) { r = f->v[1 + i]; goto out; }
    for (int i = 0; i < 4; i++) if (!strcmp(w, odf[i])) { r = f->v[1 + i]; goto out; }
    if (!g_ascii_strcasecmp(w, "pi")) { r = G_PI; goto out; }
    if (!strcmp(w, "e")) { r = G_E; goto out; }
    fm_ws(f);
    if (*f->p != '(') { f->ok = FALSE; goto out; }
    f->p++;
    double a = fm_sum(f), b = 0;
    fm_ws(f);
    if (*f->p == ',') { f->p++; b = fm_sum(f); fm_ws(f); }
    if (*f->p == ')') f->p++; else f->ok = FALSE;
    if (!strcmp(w, "sin")) r = sin(a);
    else if (!strcmp(w, "cos")) r = cos(a);
    else if (!strcmp(w, "tan")) r = tan(a);
    else if (!strcmp(w, "asin")) r = asin(CLAMP(a, -1, 1));
    else if (!strcmp(w, "acos")) r = acos(CLAMP(a, -1, 1));
    else if (!strcmp(w, "atan")) r = atan(a);
    else if (!strcmp(w, "sqrt")) r = sqrt(MAX(a, 0));
    else if (!strcmp(w, "abs")) r = fabs(a);
    else if (!strcmp(w, "exp")) r = exp(MIN(a, 50));
    else if (!strcmp(w, "ln")) r = a > 0 ? log(a) : 0;
    else if (!strcmp(w, "ceil")) r = ceil(a);
    else if (!strcmp(w, "floor")) r = floor(a);
    else if (!strcmp(w, "sign")) r = a > 0 ? 1 : a < 0 ? -1 : 0;
    else if (!strcmp(w, "min")) r = MIN(a, b);
    else if (!strcmp(w, "max")) r = MAX(a, b);
    else if (!strcmp(w, "rand")) r = a * .5;
    else f->ok = FALSE;
  } else f->ok = FALSE;
out:
  f->depth--;
  fm_ws(f);
  if (*f->p == '^' && f->ok) { f->p++; r = pow(r, fm_atom(f)); }
  return r;
}

static double fm_mul(Fm *f) {
  double r = fm_atom(f);
  for (;;) {
    fm_ws(f);
    if (!f->ok) return 0;
    if (*f->p == '*') { f->p++; r *= fm_atom(f); }
    else if (*f->p == '/') { f->p++; double d = fm_atom(f); r = d != 0 ? r / d : 0; }
    else return r;
  }
}

static double fm_sum(Fm *f) {
  double r = fm_mul(f);
  for (;;) {
    fm_ws(f);
    if (!f->ok) return 0;
    if (*f->p == '+') { f->p++; r += fm_mul(f); }
    else if (*f->p == '-') { f->p++; r -= fm_mul(f); }
    else return r;
  }
}

double sl_formula(const char *s, const double v[9], gboolean *ok) {
  Fm f = {s, v, 0, TRUE};
  double r = fm_sum(&f);
  fm_ws(&f);
  if (*f.p || !isfinite(r)) f.ok = FALSE;
  if (ok) *ok = f.ok;
  return f.ok ? r : 0;
}

static void pt_add(GArray *a, double x, double y) {
  double len = 0;
  if (a->len) {
    double *l = &g_array_index(a, double, a->len - 3);
    len = l[2] + hypot(x - l[0], y - l[1]);
  }
  double v[3] = {x, y, len};
  if (isfinite(len)) g_array_append_vals(a, v, 3);
}

static void parse_path(SlTn *n, const char *s) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(double));
  char op = 0;
  double x = 0, y = 0, sx = 0, sy = 0;
  while (s && *s && a->len < 3 * 20000) {
    while (*s == ' ' || *s == ',' || *s == '\n' || *s == '\t') s++;
    if (g_ascii_isalpha(*s)) {
      op = *s++;
      if (op == 'Z' || op == 'z') { if (a->len) pt_add(a, sx, sy); x = sx; y = sy; }
      if (op == 'E' || op == 'e') break;
      continue;
    }
    if (!*s) break;
    int need = op == 'M' || op == 'm' || op == 'L' || op == 'l' ? 2 : op == 'C' || op == 'c' ? 6 : op == 'H' || op == 'h' || op == 'V' || op == 'v' ? 1 :
               op == 'Q' || op == 'q' || op == 'S' || op == 's' ? 4 : 0;
    double v[6];
    int k = 0;
    for (; k < need; k++) {
      while (*s == ' ' || *s == ',' || *s == '\n' || *s == '\t') s++;
      char *e;
      v[k] = g_ascii_strtod(s, &e);
      if (e == s || !isfinite(v[k])) break;
      s = e;
    }
    if (!need || k < need) break;
    gboolean rel = g_ascii_islower(op);
    if (need == 1) {
      if (op == 'H' || op == 'h') x = rel ? x + v[0] : v[0]; else y = rel ? y + v[0] : v[0];
      pt_add(a, x, y);
      continue;
    }
    if (rel) for (int i = 0; i < need; i += 2) { v[i] += x; v[i + 1] += y; }
    if (op == 'M' || op == 'm') { sx = v[0]; sy = v[1]; op = rel ? 'l' : 'L'; }
    if (need >= 4) {
      double c1x = v[0], c1y = v[1], c2x = v[need - 4], c2y = v[need - 3], ex = v[need - 2], ey = v[need - 1];
      for (int i = 1; i <= 24; i++) {
        double t = i / 24.0, q = 1 - t;
        pt_add(a, q * q * q * x + 3 * q * q * t * c1x + 3 * q * t * t * c2x + t * t * t * ex, q * q * q * y + 3 * q * q * t * c1y + 3 * q * t * t * c2y + t * t * t * ey);
      }
    } else pt_add(a, v[0], v[1]);
    x = v[need - 2];
    y = v[need - 1];
  }
  n->n_pts = a->len / 3;
  n->pts = (double *)g_array_free(a, FALSE);
  if (!n->n_pts) g_clear_pointer(&n->pts, g_free);
}

static void path_at(const SlTn *n, double p, double *x, double *y) {
  int k = n->n_pts;
  double want = n->pts[(k - 1) * 3 + 2] * p;
  int a = 0, b = k - 1;
  while (b - a > 1) { int m = (a + b) / 2; if (n->pts[m * 3 + 2] <= want) a = m; else b = m; }
  double l0 = n->pts[a * 3 + 2], l1 = n->pts[b * 3 + 2], t = l1 > l0 ? CLAMP((want - l0) / (l1 - l0), 0, 1) : 1;
  *x = n->pts[a * 3] + (n->pts[b * 3] - n->pts[a * 3]) * t;
  *y = n->pts[a * 3 + 1] + (n->pts[b * 3 + 1] - n->pts[a * 3 + 1]) * t;
}

typedef struct { SlTiming *t; SlColorFn color; gpointer data; int nodes; } Rd;

static double num_attr(xmlNodePtr n, const char *name, double def) {
  char *v = od_xml_attr(n, name), *e;
  if (!v) return def;
  double d = g_ascii_strtod(v, &e);
  if (e == v || !isfinite(d)) d = def;
  g_free(v);
  return d;
}

static gboolean bool_attr(xmlNodePtr n, const char *name) {
  char *v = od_xml_attr(n, name);
  gboolean b = v && (!strcmp(v, "1") || !strcmp(v, "true") || !strcmp(v, "on"));
  g_free(v);
  return b;
}

static SlAnimProp prop_of(const char *s) {
  static const struct { const char *n; SlAnimProp p; } map[] = {
    {"ppt_x", SL_AP_X}, {"ppt_y", SL_AP_Y}, {"ppt_w", SL_AP_W}, {"ppt_h", SL_AP_H}, {"x", SL_AP_X}, {"y", SL_AP_Y}, {"width", SL_AP_W}, {"height", SL_AP_H},
    {"r", SL_AP_ROT}, {"ppt_r", SL_AP_ROT}, {"style.rotation", SL_AP_ROT}, {"rotate", SL_AP_ROT}, {"xshear", SL_AP_SKEW}, {"skewX", SL_AP_SKEW},
    {"ScaleX", SL_AP_SX}, {"ScaleY", SL_AP_SY}, {"style.opacity", SL_AP_ALPHA}, {"opacity", SL_AP_ALPHA}, {"style.visibility", SL_AP_VISIBLE}, {"visibility", SL_AP_VISIBLE},
    {"style.fontSize", SL_AP_FSIZE}, {"font-size", SL_AP_FSIZE}, {"fillcolor", SL_AP_FILL}, {"fill.color", SL_AP_FILL}, {"fill-color", SL_AP_FILL}, {"fillColor", SL_AP_FILL},
    {"stroke.color", SL_AP_LINE}, {"stroke-color", SL_AP_LINE}, {"style.color", SL_AP_TEXT}, {"color", SL_AP_TEXT}, {"ppt_c", SL_AP_DIM}, {"dim", SL_AP_DIM},
    {"style.fontWeight", SL_AP_BOLD}, {"font-weight", SL_AP_BOLD}, {"style.fontStyle", SL_AP_ITALIC}, {"font-style", SL_AP_ITALIC},
    {"style.textDecorationUnderline", SL_AP_UNDERLINE}, {"text-underline", SL_AP_UNDERLINE}, {"fill.on", SL_AP_FILL_ON}, {"stroke.on", SL_AP_LINE_ON}, {"stroke", SL_AP_LINE_ON},
  };
  for (guint i = 0; s && i < G_N_ELEMENTS(map); i++) if (!strcmp(map[i].n, s)) return map[i].p;
  return SL_AP_NONE;
}

static void key_text(SlKey *k, char *take) {
  char *e = NULL;
  if (!take) return;
  k->s = take;
  k->num = g_ascii_strtod(take, &e);
  while (e && *e == ' ') e++;
  k->is_num = e != take && e && !*e && isfinite(k->num);
  if (*take == '#' && strlen(take) == 7) sl_color_parse(take, &k->c);
}

static void key_value(Rd *r, SlKey *k, xmlNodePtr v) {
  xmlNodePtr c = v ? v->children : NULL;
  while (c && c->type != XML_ELEMENT_NODE) c = c->next;
  if (!c) return;
  if (od_xml_is(c, "clrVal")) { if (!r->color || !r->color(r->data, c, &k->c)) k->c = sl_rgb(0); }
  else key_text(k, od_xml_attr(c, "val"));
}

static SlTn *tn_new(Rd *r, SlTn *parent, SlTnType type) {
  if (r->nodes >= MAX_NODES) return NULL;
  SlTn *n = g_new0(SlTn, 1);
  n->type = type;
  n->seq = r->nodes++;
  n->dur = -1;
  n->repeat = 1;
  n->repeat_dur = INFINITY;
  n->image_alpha = -1;
  n->volume = 1;
  n->slides = 1;
  n->parent = parent;
  if (parent) {
    if (parent->last) parent->last->next = n; else parent->first = n;
    parent->last = n;
  }
  return n;
}

static double ms_attr(xmlNodePtr n, const char *name, double def) {
  char *v = od_xml_attr(n, name);
  double d = !v ? def : !strcmp(v, "indefinite") ? INFINITY : MAX(g_ascii_strtod(v, NULL) / 1000, 0);
  g_free(v);
  return isnan(d) ? def : d;
}

static void read_filter(SlTn *n, const char *s) {
  double v[128];
  int k = 0;
  while (s && *s && k < 128) {
    char *e;
    v[k] = g_ascii_strtod(s, &e);
    if (e == s || !isfinite(v[k])) break;
    k++;
    s = e;
    while (*s == ' ' || *s == ',' || *s == ';') s++;
  }
  n->n_filter = k / 2;
  if (n->n_filter < 2) { n->n_filter = 0; return; }
  n->filter = g_memdup2(v, sizeof(double) * 2 * n->n_filter);
}

static void read_target(Rd *r, SlTgt *t, xmlNodePtr el) {
  xmlNodePtr sp = od_xml_child(el, "spTgt"), snd = od_xml_child(el, "sndTgt");
  if (snd) {
    char *id = od_xml_attr(snd, "embed");
    const char *part = id ? g_hash_table_lookup(r->t->rels, id) : NULL;
    t->kind = SL_TGT_SOUND;
    t->part = g_strdup(part);
    g_free(id);
  }
  if (!sp) return;
  t->kind = SL_TGT_SHAPE;
  t->shape = (int)num_attr(sp, "spid", 0);
  xmlNodePtr tx = od_xml_child(sp, "txEl"), pr = od_xml_child(tx, "pRg"), ge = od_xml_child(sp, "graphicEl");
  if (pr) {
    t->kind = SL_TGT_PARAS;
    t->p0 = (int)CLAMP(num_attr(pr, "st", 0), 0, 100000);
    t->p1 = (int)CLAMP(num_attr(pr, "end", t->p0), t->p0, 100000);
  } else if (tx) t->kind = SL_TGT_TEXT;
  else if (od_xml_child(sp, "bg")) t->kind = SL_TGT_BACK;
  else if (ge) {
    xmlNodePtr d = od_xml_child(ge, "dgm");
    t->kind = SL_TGT_PART;
    t->part = d ? od_xml_attr(d, "id") : NULL;
    if (!t->part) t->part = g_strdup("chart");
  } else if (od_xml_child(sp, "subSp")) t->shape = (int)num_attr(od_xml_child(sp, "subSp"), "spid", t->shape);
}

static int click_target(xmlNodePtr cond) {
  char *e = od_xml_attr(cond, "evt");
  int id = 0;
  if (e && (!strcmp(e, "onClick") || !strcmp(e, "onDblClick") || !strcmp(e, "onMouseOver"))) {
    xmlNodePtr sp = od_xml_child(od_xml_child(cond, "tgtEl"), "spTgt");
    id = (int)num_attr(sp, "spid", 0);
  }
  g_free(e);
  return id;
}

static void read_children(Rd *r, SlTn *n, xmlNodePtr list, int depth, gboolean after);

static void read_ctn(Rd *r, SlTn *n, xmlNodePtr c, int depth) {
  if (!c) return;
  n->id = (int)num_attr(c, "id", 0);
  n->dur = ms_attr(c, "dur", -1);
  n->repeat_dur = ms_attr(c, "repeatDur", INFINITY);
  char *v = od_xml_attr(c, "repeatCount");
  if (v) n->repeat = !strcmp(v, "indefinite") ? INFINITY : CLAMP(g_ascii_strtod(v, NULL) / 1000, 0.001, 1e6);
  g_free(v);
  n->autorev = bool_attr(c, "autoRev");
  n->accel = CLAMP(num_attr(c, "accel", 0) / 100000, 0, 1);
  n->decel = CLAMP(num_attr(c, "decel", 0) / 100000, 0, 1);
  v = od_xml_attr(c, "fill");
  n->hold = v ? strcmp(v, "remove") != 0 : n->type <= SL_TN_SEQ || n->dur < 0;
  g_free(v);
  v = od_xml_attr(c, "tmFilter");
  if (v) read_filter(n, v);
  g_free(v);
  v = od_xml_attr(c, "masterRel");
  if (v && n->after) n->after = !strcmp(v, "nextClick") ? 1 : !strcmp(v, "lastClick") || !strcmp(v, "sameClick") ? 2 : n->after;
  g_free(v);
  v = od_xml_attr(c, "presetClass");
  static const char *const cls[] = {"", "entr", "emph", "exit", "path", "mediacall", "verb"};
  for (int i = 1; v && i < 7; i++) if (!strcmp(v, cls[i])) n->cls = i;
  g_free(v);
  n->preset = (int)num_attr(c, "presetID", 0);
  n->subtype = (int)num_attr(c, "presetSubtype", 0);
  v = od_xml_attr(c, "nodeType");
  if (v) {
    n->start = !strcmp(v, "clickEffect") ? SL_START_CLICK : !strcmp(v, "withEffect") ? SL_START_WITH : !strcmp(v, "afterEffect") ? SL_START_AFTER : SL_START_NONE;
    if (!strcmp(v, "mainSeq") && !r->t->main) r->t->main = n;
  }
  g_free(v);
  xmlNodePtr st = od_xml_child(c, "stCondLst");
  gboolean any = FALSE, waits = FALSE;
  OD_XML_FOREACH(cond, st) {
    char *e = od_xml_attr(cond, "evt");
    double d = ms_attr(cond, "delay", 0);
    int tr = click_target(cond);
    if (tr) n->trigger = tr;
    else if (e && (!strcmp(e, "onBegin") || !strcmp(e, "begin"))) { if (n->type <= SL_TN_SEQ) n->at_begin = TRUE; n->delay = isfinite(d) ? d : 0; }
    else if (e && (!strcmp(e, "onEnd") || !strcmp(e, "end"))) n->at_begin = TRUE;
    else if (!e && !isfinite(d)) waits = TRUE;
    else if (!e) { n->delay = d; n->at_begin = TRUE; }
    any = TRUE;
    g_free(e);
  }
  if (!any) n->at_begin = TRUE;
  else if (waits && !n->at_begin && !n->trigger) n->delay = INFINITY;
  OD_XML_FOREACH(cond, od_xml_child(c, "endCondLst")) {
    char *e = od_xml_attr(cond, "evt");
    if (e && (!strcmp(e, "onNext") || !strcmp(e, "onClick") || !strcmp(e, "onPrev"))) n->end_next = TRUE;
    g_free(e);
  }
  xmlNodePtr it = od_xml_child(c, "iterate");
  if (it) {
    v = od_xml_attr(it, "type");
    n->iter = v && !strcmp(v, "lt") ? 2 : v && !strcmp(v, "wd") ? 1 : 0;
    g_free(v);
    n->iter_back = bool_attr(it, "backwards");
    n->iter_pct = CLAMP(num_attr(od_xml_child(it, "tmPct"), "val", 0) / 100000, 0, 100);
    n->iter_abs = CLAMP(num_attr(od_xml_child(it, "tmAbs"), "val", 0) / 1000, 0, 3600);
  }
  read_children(r, n, od_xml_child(c, "childTnLst"), depth, FALSE);
  read_children(r, n, od_xml_child(c, "subTnLst"), depth, TRUE);
}

static void read_color(Rd *r, SlTn *n, SlKey *k, xmlNodePtr v, gboolean by) {
  xmlNodePtr c = v ? v->children : NULL;
  while (c && c->type != XML_ELEMENT_NODE) c = c->next;
  if (!c) return;
  gboolean rgb = od_xml_is(c, "rgb"), hsl = od_xml_is(c, "hsl");
  if (by && (rgb || hsl)) {
    static const char *const names[2][3] = {{"r", "g", "b"}, {"h", "s", "l"}};
    for (int i = 0; i < 3; i++) n->by_hsl[i] = num_attr(c, names[hsl][i], 0) / (hsl && !i ? 21600000 : 100000);
    n->hsl = hsl;
  } else if (!r->color || !r->color(r->data, v, &k->c)) return;
  else if (by) { n->by_hsl[0] = k->c.r; n->by_hsl[1] = k->c.g; n->by_hsl[2] = k->c.b; n->hsl = FALSE; }
  if (by) n->has_by = TRUE; else if (k == &n->from) n->has_from = TRUE; else n->has_to = TRUE;
}

static gboolean read_xy(xmlNodePtr c, double *v, double unit) {
  if (!c) return FALSE;
  v[0] = num_attr(c, "x", unit) / unit;
  v[1] = num_attr(c, "y", unit) / unit;
  return TRUE;
}

static void read_node(Rd *r, SlTn *parent, xmlNodePtr el, int depth, gboolean after) {
  static const struct { const char *n; SlTnType t; } types[] = {
    {"par", SL_TN_PAR}, {"excl", SL_TN_PAR}, {"seq", SL_TN_SEQ}, {"anim", SL_TN_ANIM}, {"animClr", SL_TN_COLOR}, {"animEffect", SL_TN_FILTER},
    {"animMotion", SL_TN_MOTION}, {"animRot", SL_TN_ROT}, {"animScale", SL_TN_SCALE}, {"set", SL_TN_SET}, {"cmd", SL_TN_CMD},
    {"audio", SL_TN_MEDIA}, {"video", SL_TN_MEDIA},
  };
  if (depth > MAX_DEPTH) return;
  if (od_xml_is(el, "AlternateContent")) {
    xmlNodePtr pick = od_xml_child(el, "Choice");
    if (!pick) pick = od_xml_child(el, "Fallback");
    OD_XML_FOREACH(c, pick) read_node(r, parent, c, depth + 1, after);
    return;
  }
  int type = -1;
  for (guint i = 0; i < G_N_ELEMENTS(types) && type < 0; i++) if (od_xml_is(el, types[i].n)) type = types[i].t;
  SlTn *n = type < 0 ? NULL : tn_new(r, parent, type);
  if (!n) return;
  if (after) n->after = 2;
  if (type <= SL_TN_SEQ) {
    read_ctn(r, n, od_xml_child(el, "cTn"), depth + 1);
    OD_XML_FOREACH(cond, type == SL_TN_SEQ ? od_xml_child(el, "nextCondLst") : NULL) if (!n->trigger) n->trigger = click_target(cond);
    return;
  }
  if (type == SL_TN_MEDIA) {
    xmlNodePtr m = od_xml_child(el, "cMediaNode");
    n->video = od_xml_is(el, "video");
    n->volume = CLAMP(num_attr(m, "vol", 50000) / 100000, 0, 1);
    n->mute = bool_attr(m, "mute");
    char *sw = od_xml_attr(m, "showWhenStopped");
    n->hide_stopped = sw && (!strcmp(sw, "0") || !strcmp(sw, "false"));
    g_free(sw);
    n->slides = (int)CLAMP(num_attr(m, "numSld", 1), 1, 1e6);
    read_ctn(r, n, od_xml_child(m, "cTn"), depth + 1);
    n->loop = !isfinite(n->repeat);
    if (after && n->after == 2) n->after = 0;
    read_target(r, &n->tgt, od_xml_child(m, "tgtEl"));
    return;
  }
  xmlNodePtr b = od_xml_child(el, "cBhvr");
  read_ctn(r, n, od_xml_child(b, "cTn"), depth + 1);
  read_target(r, &n->tgt, od_xml_child(b, "tgtEl"));
  OD_XML_FOREACH(a, od_xml_child(b, "attrNameLst")) {
    char *t = od_xml_text(a);
    if (t && !n->prop) n->prop = prop_of(g_strstrip(t));
    g_free(t);
  }
  char *v = od_xml_attr(b, "additive");
  n->additive = v && !strcmp(v, "sum");
  g_free(v);
  switch (type) {
    case SL_TN_ANIM: {
      v = od_xml_attr(el, "calcmode");
      n->discrete = v && !strcmp(v, "discrete");
      g_free(v);
      if ((v = od_xml_attr(el, "from"))) { n->has_from = TRUE; key_text(&n->from, v); }
      if ((v = od_xml_attr(el, "to"))) { n->has_to = TRUE; key_text(&n->to, v); }
      if ((v = od_xml_attr(el, "by"))) { n->has_by = TRUE; key_text(&n->by, v); }
      GArray *keys = g_array_new(FALSE, TRUE, sizeof(SlKey));
      OD_XML_FOREACH(tav, od_xml_child(el, "tavLst")) {
        if (keys->len >= MAX_KEYS) break;
        SlKey k = {0};
        v = od_xml_attr(tav, "tm");
        k.tm = v && strcmp(v, "indefinite") ? CLAMP(g_ascii_strtod(v, NULL) / 100000, 0, 1) : 0;
        g_free(v);
        k.fmla = od_xml_attr(tav, "fmla");
        if (k.fmla && !*k.fmla) g_clear_pointer(&k.fmla, g_free);
        key_value(r, &k, od_xml_child(tav, "val"));
        if (keys->len && k.tm < g_array_index(keys, SlKey, keys->len - 1).tm) k.tm = g_array_index(keys, SlKey, keys->len - 1).tm;
        g_array_append_val(keys, k);
      }
      n->n_keys = keys->len;
      n->keys = (SlKey *)g_array_free(keys, keys->len == 0);
      break;
    }
    case SL_TN_SET:
      n->has_to = TRUE;
      key_value(r, &n->to, od_xml_child(el, "to"));
      break;
    case SL_TN_COLOR: {
      v = od_xml_attr(el, "clrSpc");
      n->hsl = v && !strcmp(v, "hsl");
      g_free(v);
      v = od_xml_attr(el, "dir");
      n->ccw = v && !strcmp(v, "ccw");
      g_free(v);
      gboolean hsl = n->hsl;
      read_color(r, n, &n->from, od_xml_child(el, "from"), FALSE);
      read_color(r, n, &n->to, od_xml_child(el, "to"), FALSE);
      read_color(r, n, &n->by, od_xml_child(el, "by"), TRUE);
      if (!n->has_by) n->hsl = hsl;
      break;
    }
    case SL_TN_FILTER: {
      char *f = od_xml_attr(el, "filter"), **alt = f ? g_strsplit(f, ";", -1) : NULL;
      v = od_xml_attr(el, "transition");
      n->out = v && !strcmp(v, "out");
      if (v && !strcmp(v, "none")) n->fx.kind = SL_FX_NONE;
      else for (char **a = alt; a && *a; a++) if (sl_fx_parse(g_strstrip(*a), &n->fx)) break;
      g_free(v);
      if (f && g_str_has_prefix(f, "image")) {
        n->fx.kind = SL_FX_NONE;
        v = od_xml_attr(el, "prLst");
        const char *o = v ? strstr(v, "opacity:") : NULL;
        if (o) n->image_alpha = CLAMP(g_ascii_strtod(o + 8, NULL), 0, 1);
        g_free(v);
      }
      g_strfreev(alt);
      g_free(f);
      break;
    }
    case SL_TN_MOTION: {
      v = od_xml_attr(el, "path");
      if (v) parse_path(n, v);
      g_free(v);
      n->has_from = read_xy(od_xml_child(el, "from"), n->v, 100000);
      n->has_to = read_xy(od_xml_child(el, "to"), n->v + 2, 100000);
      n->has_by = read_xy(od_xml_child(el, "by"), n->v + 4, 100000);
      break;
    }
    case SL_TN_ROT: {
      static const char *const names[] = {"from", "to", "by"};
      for (int i = 0; i < 3; i++) {
        v = od_xml_attr(el, names[i]);
        if (!v) continue;
        n->v[i] = num_attr(el, names[i], 0) / 60000;
        if (i == 0) n->has_from = TRUE; else if (i == 1) n->has_to = TRUE; else n->has_by = TRUE;
        g_free(v);
      }
      break;
    }
    case SL_TN_SCALE:
      n->has_from = read_xy(od_xml_child(el, "from"), n->v, 100000);
      n->has_to = read_xy(od_xml_child(el, "to"), n->v + 2, 100000);
      n->has_by = read_xy(od_xml_child(el, "by"), n->v + 4, 100000);
      break;
    case SL_TN_CMD:
      n->cmd = od_xml_attr(el, "cmd");
      break;
    default: break;
  }
}

static void read_children(Rd *r, SlTn *n, xmlNodePtr list, int depth, gboolean after) {
  OD_XML_FOREACH(c, list) read_node(r, n, c, depth, after);
}

static double smil_time(const char *v, double def) {
  if (!v) return def;
  if (!strcmp(v, "indefinite") || !strcmp(v, "next") || !strcmp(v, "media")) return INFINITY;
  char *e;
  double d = g_ascii_strtod(v, &e);
  if (e == v || !isfinite(d)) return def;
  if (g_str_has_prefix(e, "ms")) d /= 1000;
  else if (g_str_has_prefix(e, "min")) d *= 60;
  return MAX(d, 0);
}

int sl_odf_id(const char *s) {
  const char *d = g_str_has_prefix(s, "id") ? s + 2 : s;
  char *e;
  long v = strtol(d, &e, 10);
  return *d && !*e && v > 0 && v < 0x40000 ? (int)v : (int)((g_str_hash(s) & 0x3ffff) | 0x40000);
}

static void odf_target(Rd *r, SlTgt *t, xmlNodePtr el) {
  char *id = od_xml_attr(el, "targetElement"), *sub = od_xml_attr(el, "sub-item");
  if (id) {
    gpointer v = r->t->paras ? g_hash_table_lookup(r->t->paras, id) : NULL;
    if (v) {
      t->kind = SL_TGT_PARAS;
      t->shape = GPOINTER_TO_INT(v) >> 12;
      t->p0 = t->p1 = GPOINTER_TO_INT(v) & 4095;
    } else {
      t->kind = !g_strcmp0(sub, "text") ? SL_TGT_TEXT : !g_strcmp0(sub, "background") ? SL_TGT_BACK : SL_TGT_SHAPE;
      t->shape = sl_odf_id(id);
    }
  }
  g_free(id);
  g_free(sub);
}

static gboolean smil_pair(xmlNodePtr el, const char *name, double *v) {
  char *s = od_xml_attr(el, name), *e;
  if (!s) return FALSE;
  v[0] = g_ascii_strtod(s, &e);
  while (*e == ',' || *e == ' ' || *e == ';') e++;
  v[1] = *e ? g_ascii_strtod(e, NULL) : v[0];
  gboolean ok = isfinite(v[0]) && isfinite(v[1]);
  g_free(s);
  return ok;
}

static void odf_preset(SlTn *n, const char *id) {
  static const struct { const char *s; int id; SlEffectClass cls; } map[] = {
    {"appear", 1, 1}, {"fly-in", 2, 1}, {"blinds", 3, 1}, {"box", 4, 1}, {"checkerboard", 5, 1}, {"circle", 6, 1}, {"dissolve-in", 9, 1}, {"fade-in", 10, 1},
    {"split", 16, 1}, {"wheel", 21, 1}, {"wipe", 22, 1}, {"zoom", 23, 1}, {"bounce", 26, 1}, {"grow-and-turn", 31, 1}, {"float-up", 42, 1},
    {"grow-and-shrink", 6, 2}, {"spin", 8, 2}, {"transparency", 9, 2}, {"fill-color", 1, 2}, {"font-color", 3, 2}, {"teeter", 32, 2}, {"flash-bulb", 26, 2},
    {"disappear", 1, 3}, {"fly-out", 2, 3}, {"fade-out", 10, 3},
  };
  for (guint i = 0; id && i < G_N_ELEMENTS(map); i++) if (n->cls == map[i].cls && g_str_has_suffix(id, map[i].s) && !n->preset) n->preset = map[i].id;
}

static void odf_children(Rd *r, SlTn *n, xmlNodePtr el, int depth, SlTgt *inherit) {
  static const struct { const char *n; SlTnType t; } types[] = {
    {"par", SL_TN_PAR}, {"iterate", SL_TN_PAR}, {"seq", SL_TN_SEQ}, {"animate", SL_TN_ANIM}, {"animateColor", SL_TN_COLOR}, {"transitionFilter", SL_TN_FILTER},
    {"animateMotion", SL_TN_MOTION}, {"animateTransform", SL_TN_SCALE}, {"set", SL_TN_SET}, {"command", SL_TN_CMD}, {"audio", SL_TN_MEDIA},
  };
  if (depth > MAX_DEPTH) return;
  OD_XML_FOREACH(c, el) {
    int type = -1;
    for (guint i = 0; i < G_N_ELEMENTS(types) && type < 0; i++) if (od_xml_is(c, types[i].n)) type = types[i].t;
    SlTn *k = type < 0 ? NULL : tn_new(r, n, type);
    if (!k) continue;
    char *v = od_xml_attr(c, "begin"), *dot = v ? strchr(v, '.') : NULL;
    if (dot && !g_ascii_isdigit(dot[1])) {
      *dot = 0;
      if (g_str_has_prefix(dot + 1, "click") || g_str_has_prefix(dot + 1, "dbl")) k->trigger = atoi(g_str_has_prefix(v, "id") ? v + 2 : v);
      else k->at_begin = TRUE;
    } else {
      k->delay = smil_time(v, 0);
      k->at_begin = isfinite(k->delay);
    }
    g_free(v);
    v = od_xml_attr(c, "dur");
    k->dur = v && !strcmp(v, "media") ? 0 : smil_time(v, -1);
    g_free(v);
    v = od_xml_attr(c, "repeatDur");
    k->repeat_dur = smil_time(v, INFINITY);
    g_free(v);
    v = od_xml_attr(c, "repeatCount");
    if (v) k->repeat = !strcmp(v, "indefinite") ? INFINITY : CLAMP(g_ascii_strtod(v, NULL), 0.001, 1e6);
    g_free(v);
    v = od_xml_attr(c, "end");
    k->end_next = v && (strstr(v, "next") || strstr(v, "click"));
    g_free(v);
    k->autorev = bool_attr(c, "autoReverse");
    k->accel = CLAMP(num_attr(c, "accelerate", 0), 0, 1);
    k->decel = CLAMP(num_attr(c, "decelerate", 0), 0, 1);
    v = od_xml_attr(c, "fill");
    k->hold = v && strcmp(v, "auto") && strcmp(v, "default") ? strcmp(v, "remove") != 0 : type <= SL_TN_SEQ || k->dur < 0;
    g_free(v);
    v = od_xml_attr(c, "preset-class");
    static const char *const cls[] = {"", "entrance", "emphasis", "exit", "motion-path", "media-call", "ole-action"};
    for (int i = 1; v && i < 7; i++) if (!strcmp(v, cls[i])) k->cls = i;
    g_free(v);
    v = od_xml_attr(c, "preset-id");
    odf_preset(k, v);
    g_free(v);
    v = od_xml_attr(c, "node-type");
    if (v) {
      k->start = !strcmp(v, "on-click") ? SL_START_CLICK : !strcmp(v, "with-previous") ? SL_START_WITH : !strcmp(v, "after-previous") ? SL_START_AFTER : SL_START_NONE;
      if (!strcmp(v, "main-sequence") && !r->t->main) r->t->main = k;
    }
    g_free(v);
    SlTgt tgt = {0};
    odf_target(r, &tgt, c);
    if (!tgt.kind && inherit) tgt = *inherit;
    if (type <= SL_TN_SEQ) {
      v = od_xml_attr(c, "iterate-type");
      k->iter = v && !strcmp(v, "by-letter") ? 2 : v && !strcmp(v, "by-word") ? 1 : 0;
      g_free(v);
      v = od_xml_attr(c, "iterate-interval");
      if (k->iter) { k->iter_abs = smil_time(v, 0); if (!isfinite(k->iter_abs)) k->iter_abs = 0; }
      g_free(v);
      odf_children(r, k, c, depth + 1, tgt.kind ? &tgt : inherit);
      continue;
    }
    k->tgt = tgt;
    v = od_xml_attr(c, "attributeName");
    k->prop = prop_of(v);
    g_free(v);
    v = od_xml_attr(c, "additive");
    k->additive = v && !strcmp(v, "sum");
    g_free(v);
    v = od_xml_attr(c, "keySplines");
    if (v && type != SL_TN_FILTER) read_filter(k, v);
    g_free(v);
    v = od_xml_attr(c, "timeFilter");
    if (v && !k->n_filter) read_filter(k, v);
    g_free(v);
    char *from = od_xml_attr(c, "from"), *to = od_xml_attr(c, "to"), *by = od_xml_attr(c, "by");
    k->has_from = from != NULL;
    k->has_to = to != NULL;
    k->has_by = by != NULL;
    switch (type) {
      case SL_TN_SET: case SL_TN_ANIM: case SL_TN_COLOR: {
        if (type == SL_TN_COLOR) {
          v = od_xml_attr(c, "color-interpolation");
          k->hsl = v && !strcmp(v, "hsl");
          g_free(v);
          v = od_xml_attr(c, "color-interpolation-direction");
          k->ccw = v && !strcmp(v, "counter-clockwise");
          g_free(v);
          double h[3];
          if (by && sscanf(by, "hsl(%lf,%lf%%,%lf%%", h, h + 1, h + 2) == 3) { k->by_hsl[0] = h[0] / 360; k->by_hsl[1] = h[1] / 100; k->by_hsl[2] = h[2] / 100; k->hsl = TRUE; }
          else if (by) { SlColor q = {0}; sl_color_parse(by, &q); k->by_hsl[0] = q.r; k->by_hsl[1] = q.g; k->by_hsl[2] = q.b; k->hsl = FALSE; }
        }
        key_text(&k->from, g_steal_pointer(&from));
        key_text(&k->to, g_steal_pointer(&to));
        key_text(&k->by, g_steal_pointer(&by));
        v = od_xml_attr(c, "values");
        char *kt = od_xml_attr(c, "keyTimes"), **vs = v ? g_strsplit(v, ";", MAX_KEYS) : NULL, **ts = kt ? g_strsplit(kt, ";", MAX_KEYS) : NULL;
        int nv = vs ? g_strv_length(vs) : 0, nt = ts ? g_strv_length(ts) : 0;
        char *f = od_xml_attr(c, "formula"), *cm = od_xml_attr(c, "calcMode");
        k->discrete = cm && !strcmp(cm, "discrete");
        k->keys = nv ? g_new0(SlKey, nv) : NULL;
        k->n_keys = nv;
        for (int i = 0; i < nv; i++) {
          key_text(&k->keys[i], g_strdup(vs[i]));
          k->keys[i].tm = i < nt ? CLAMP(g_ascii_strtod(ts[i], NULL), 0, 1) : nv > 1 ? i / (double)(nv - 1) : 0;
          if (i && k->keys[i].tm < k->keys[i - 1].tm) k->keys[i].tm = k->keys[i - 1].tm;
          if (f && *f) k->keys[i].fmla = g_strdup(f);
        }
        g_strfreev(vs);
        g_strfreev(ts);
        g_free(v); g_free(kt); g_free(f); g_free(cm);
        break;
      }
      case SL_TN_FILTER: {
        char *ty = od_xml_attr(c, "type"), *su = od_xml_attr(c, "subtype"), *di = od_xml_attr(c, "direction"), *mo = od_xml_attr(c, "mode");
        sl_fx_parse_smil(ty, su, di && !strcmp(di, "reverse"), &k->fx);
        k->out = mo && !strcmp(mo, "out");
        g_free(ty); g_free(su); g_free(di); g_free(mo);
        break;
      }
      case SL_TN_MOTION:
        v = od_xml_attr(c, "path");
        if (v) parse_path(k, v);
        g_free(v);
        smil_pair(c, "from", k->v);
        smil_pair(c, "to", k->v + 2);
        smil_pair(c, "by", k->v + 4);
        break;
      case SL_TN_SCALE: {
        v = od_xml_attr(c, "type");
        gboolean skew = v && g_str_has_prefix(v, "skew");
        if (v && !strcmp(v, "translate")) k->type = SL_TN_MOTION;
        else if ((v && !strcmp(v, "rotate")) || skew) k->type = SL_TN_ROT;
        g_free(v);
        smil_pair(c, "from", k->v);
        smil_pair(c, "to", k->v + 2);
        if (smil_pair(c, "by", k->v + 4) && k->type == SL_TN_SCALE) { k->v[4] += 1; k->v[5] += 1; }
        if (k->type == SL_TN_ROT) { k->v[1] = k->v[2]; k->v[2] = k->v[4]; k->prop = skew ? SL_AP_SKEW : SL_AP_ROT; }
        break;
      }
      case SL_TN_CMD:
        v = od_xml_attr(c, "command");
        k->cmd = g_strdup(v && !strcmp(v, "play") ? "playFrom(0.0)" : v && !strcmp(v, "toggle-pause") ? "togglePause" : v ? v : "");
        g_free(v);
        break;
      case SL_TN_MEDIA:
        v = od_xml_attr(c, "href");
        k->tgt.kind = SL_TGT_SOUND;
        if (v && !strstr(v, ":") && *v != '/' && !strstr(v, "..")) k->tgt.part = g_strdup(v);
        g_free(v);
        break;
      default: break;
    }
    g_free(from);
    g_free(to);
    g_free(by);
  }
}

static void times(SlTn *n) {
  double inner = 0;
  for (SlTn *c = n->first; c; c = c->next) {
    times(c);
    if (c->after || c->type == SL_TN_MEDIA) continue;
    if (!isfinite(c->delay)) continue;
    inner = MAX(inner, c->delay + c->active + c->iter_total);
  }
  n->simple = n->dur >= 0 ? n->dur : n->type <= SL_TN_SEQ ? inner : 0;
  double once = n->simple * (n->autorev ? 2 : 1);
  n->active = once > 0 ? once * n->repeat : 0;
  if (n->repeat_dur < n->active) n->active = n->repeat_dur;
  if (n->iter) n->iter_gap = n->iter_abs > 0 ? n->iter_abs : n->iter_pct * (n->simple > 0 && isfinite(n->simple) ? n->simple : 0);
}

void sl_timing_parse(SlTiming *t, SlColorFn color, gpointer data) {
  if (t->parsed) return;
  t->parsed = TRUE;
  if (!t->xml) return;
  char *s = g_strconcat("<x xmlns:p=\"p\" xmlns:a=\"a\" xmlns:r=\"r\" xmlns:p14=\"p14\" xmlns:p15=\"p15\" xmlns:a14=\"a14\" xmlns:mc=\"mc\" xmlns:anim=\"anim\" "
    "xmlns:smil=\"smil\" xmlns:presentation=\"pres\" xmlns:svg=\"svg\" xmlns:xlink=\"xlink\" xmlns:draw=\"draw\">", t->xml, "</x>", NULL);
  GBytes *b = g_bytes_new_take(s, strlen(s));
  xmlDocPtr d = od_xml_parse(b);
  g_bytes_unref(b);
  if (!d) return;
  Rd r = {.t = t, .color = color, .data = data};
  SlTn *root = tn_new(&r, NULL, SL_TN_PAR);
  root->hold = TRUE;
  xmlNodePtr x = xmlDocGetRootElement(d);
  if (t->odf) odf_children(&r, root, x, 0, NULL);
  else read_children(&r, root, od_xml_child(od_xml_find(x, "timing"), "tnLst"), 0, FALSE);
  xmlFreeDoc(d);
  times(root);
  t->root = root;
}

static const SlTn *first_target(const SlTn *n) {
  for (const SlTn *c = n->first; c; c = c->next) {
    if (c->tgt.kind && c->tgt.kind != SL_TGT_SOUND) return c;
    const SlTn *k = first_target(c);
    if (k) return k;
  }
  return NULL;
}

static double own_end(const SlTn *n) {
  double e = 0;
  for (const SlTn *c = n->first; c; c = c->next) if (isfinite(c->delay) && !c->after) e = MAX(e, c->delay + (isfinite(c->active) ? c->active : c->simple));
  return isfinite(e) ? e : 0;
}

static void collect(const SlTn *n, GArray *out, int step, int trigger) {
  for (const SlTn *c = n->first; c; c = c->next) {
    if (c->cls) {
      const SlTn *t = first_target(c);
      SlEffect e = {.tn = c, .cls = c->cls, .start = c->start, .preset = c->preset, .subtype = c->subtype, .step = step, .trigger = trigger, .dur = own_end(c), .delay = isfinite(c->delay) ? c->delay : 0};
      if (t) e.tgt = t->tgt;
      g_array_append_val(out, e);
    } else collect(c, out, step, trigger);
  }
}

static void find_seqs(const SlTn *n, const SlTn *main, GPtrArray *out) {
  for (const SlTn *c = n->first; c; c = c->next) {
    if (c == main) continue;
    if (c->type == SL_TN_SEQ && c->trigger) g_ptr_array_add(out, (gpointer)c);
    else find_seqs(c, main, out);
  }
}

GArray *sl_timing_effects(const SlTiming *t) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(SlEffect));
  if (!t || !t->root) return a;
  int step = 0;
  for (const SlTn *c = t->main ? t->main->first : NULL; c; c = c->next) {
    SlTn one = {.first = (SlTn *)c};
    if (c->cls) { SlTn copy = *c; copy.next = NULL; one.first = &copy; collect(&one, a, step, 0); }
    else collect(c, a, step, 0);
    step++;
  }
  GPtrArray *seqs = g_ptr_array_new();
  find_seqs(t->root, t->main, seqs);
  for (guint i = 0; i < seqs->len; i++) {
    const SlTn *q = seqs->pdata[i];
    step = 0;
    for (const SlTn *c = q->first; c; c = c->next) collect(c, a, step++, q->trigger);
  }
  g_ptr_array_unref(seqs);
  return a;
}

static void frag_free(gpointer p) {
  SlFrag *f = p;
  if (f->leaves) g_ptr_array_unref(f->leaves);
  g_free(f);
}

static void gather(SlTn *n, GHashTable *by_shape) {
  if (n->type > SL_TN_SEQ && n->type != SL_TN_MEDIA && n->type != SL_TN_CMD && n->tgt.kind && n->tgt.kind != SL_TGT_SOUND) {
    GPtrArray *a = g_hash_table_lookup(by_shape, GINT_TO_POINTER(n->tgt.shape));
    if (!a) g_hash_table_insert(by_shape, GINT_TO_POINTER(n->tgt.shape), a = g_ptr_array_new());
    g_ptr_array_add(a, n);
  }
  for (SlTn *c = n->first; c; c = c->next) gather(c, by_shape);
}

static gboolean in_step(const SlTn *n, const SlTn *step) {
  for (; n; n = n->parent) if (n == step) return TRUE;
  return FALSE;
}

static const SlTn *effect_of(const SlTn *n) {
  for (; n; n = n->parent) if (n->cls) return n;
  return NULL;
}

static int count_pieces(const SlText *t, int p0, int p1, int iter) {
  int n = 0;
  for (int p = MAX(p0, 0); t && p < t->n_paras && p <= p1; p++) {
    gboolean word = FALSE;
    for (int r = 0; r < t->paras[p].n_runs; r++) {
      const char *c = t->paras[p].runs[r].kind == SL_RUN_BREAK ? " " : t->paras[p].runs[r].text;
      for (; c && *c; c = g_utf8_next_char(c)) {
        gboolean sp = g_unichar_isspace(g_utf8_get_char(c));
        if (!sp && (iter == 2 || !word)) n++;
        word = !sp;
      }
    }
  }
  return n;
}

static gboolean hits(const SlFrag *f, const SlTgt *t) {
  switch (t->kind) {
    case SL_TGT_SHAPE: case SL_TGT_PART: return TRUE;
    case SL_TGT_TEXT: return f->kind != 2;
    case SL_TGT_BACK: return f->kind != 1;
    case SL_TGT_PARAS: return f->kind == 1 && f->p0 >= t->p0 && f->p1 <= t->p1;
    default: return FALSE;
  }
}

static gboolean repeated_part(GPtrArray *leaves, guint i) {
  const SlTn *n = leaves->pdata[i], *e = effect_of(n);
  if (n->tgt.kind != SL_TGT_PART || !e) return FALSE;
  for (guint k = 0; k < i; k++) {
    const SlTn *m = leaves->pdata[k], *f = effect_of(m);
    if (m->tgt.kind == SL_TGT_PART && f && f != e && f->cls == e->cls) return TRUE;
  }
  return FALSE;
}

static void add_frag(SlTimeline *tl, int shape, int kind, int p0, int p1, GPtrArray *leaves) {
  const SlShape *sh = tl->slide->shapes[shape];
  SlFrag *f = g_new0(SlFrag, 1);
  f->shape = shape;
  f->kind = kind;
  f->p0 = p0;
  f->p1 = p1;
  f->pieces = 1;
  f->x = sh->x; f->y = sh->y; f->w = sh->w; f->h = sh->h;
  f->fill = sh->fill.type == SL_FILL_SOLID ? sh->fill.color : sh->fill.type == SL_FILL_GRAD && sh->fill.n_stops ? sh->fill.stops[0].c : sl_rgb(0xffffff);
  f->line = sh->line.fill.type == SL_FILL_SOLID ? sh->line.fill.color : sl_rgb(0);
  for (int p = kind == 1 ? p0 : 0; sh->text && p < sh->text->n_paras; p++)
    if (sh->text->paras[p].n_runs) { f->text = sh->text->paras[p].runs[0].color; break; }
  f->leaves = g_ptr_array_new();
  gboolean known = FALSE;
  for (guint i = 0; i < leaves->len; i++) {
    SlTn *n = leaves->pdata[i];
    if (!hits(f, &n->tgt) || repeated_part(leaves, i)) continue;
    g_ptr_array_add(f->leaves, n);
    const SlTn *e = effect_of(n);
    if (!known && n->prop == SL_AP_VISIBLE && n->type == SL_TN_SET && n->to.s && (!e || e->cls != SL_CLS_EMPH)) {
      known = TRUE;
      f->hidden0 = !strcmp(n->to.s, "visible");
    }
    for (const SlTn *q = n; q; q = q->parent)
      if (q->iter && sh->text && kind != 2) {
        int k = count_pieces(sh->text, kind == 1 ? p0 : 0, kind == 1 ? p1 : sh->text->n_paras - 1, q->iter);
        if (k > f->pieces && k <= 1500) { f->pieces = k; f->iter = q->iter; }
      }
  }
  if (!f->leaves->len && kind != 2) { frag_free(f); return; }
  g_ptr_array_add(tl->frags, f);
}

static int by_para(gconstpointer a, gconstpointer b) {
  const int *x = a, *y = b;
  return x[0] != y[0] ? x[0] - y[0] : x[1] - y[1];
}

static gboolean empty_step(const SlTimeline *tl, const SlTn *step) {
  gboolean part = FALSE, live = FALSE;
  GPtrArray *st = g_ptr_array_new();
  g_ptr_array_add(st, (gpointer)step);
  while (st->len && !live) {
    const SlTn *n = g_ptr_array_steal_index(st, st->len - 1);
    if (n->type > SL_TN_SEQ) {
      if (n->tgt.kind != SL_TGT_PART) live = TRUE;
      else {
        part = TRUE;
        for (guint i = 0; i < tl->frags->len && !live; i++) {
          const SlFrag *f = tl->frags->pdata[i];
          if (tl->slide->shapes[f->shape]->id == n->tgt.shape) live = g_ptr_array_find(f->leaves, n, NULL);
        }
      }
    }
    for (const SlTn *c = n->first; c; c = c->next) g_ptr_array_add(st, (gpointer)c);
  }
  g_ptr_array_unref(st);
  return part && !live;
}

SlTimeline *sl_timeline_new(SlPres *p, SlSlide *s) {
  SlTimeline *tl = g_new0(SlTimeline, 1);
  tl->pres = p;
  tl->slide = sl_slide_ref(s);
  tl->timing = sl_timing_ref(sl_timing_get(p, s));
  tl->frags = g_ptr_array_new_with_free_func(frag_free);
  tl->steps = g_ptr_array_new();
  tl->seqs = g_ptr_array_new();
  SlTiming *t = tl->timing;
  if (!t || !t->root) return tl;
  GHashTable *by_shape = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, (GDestroyNotify)g_ptr_array_unref);
  gather(t->root, by_shape);
  for (int i = 0; i < s->n_shapes; i++) {
    const SlShape *sh = s->shapes[i];
    GPtrArray *leaves = sh->id ? g_hash_table_lookup(by_shape, GINT_TO_POINTER(sh->id)) : NULL;
    if (!leaves) continue;
    g_hash_table_steal(by_shape, GINT_TO_POINTER(sh->id));
    GArray *r = g_array_new(FALSE, FALSE, 2 * sizeof(int));
    for (guint k = 0; k < leaves->len; k++) {
      const SlTgt *g = &((SlTn *)leaves->pdata[k])->tgt;
      int v[2] = {g->p0, MIN(g->p1, (sh->text ? sh->text->n_paras : 0) - 1)};
      if (g->kind == SL_TGT_TEXT || g->kind == SL_TGT_BACK) v[0] = 0, v[1] = (sh->text ? sh->text->n_paras : 0) - 1;
      else if (g->kind != SL_TGT_PARAS) continue;
      if (!sh->text || v[0] > v[1]) continue;
      gboolean known = FALSE;
      for (guint q = 0; q < r->len && !known; q++) { const int *w = &g_array_index(r, int, q * 2); known = w[0] == v[0] && w[1] == v[1]; }
      if (!known && r->len < MAX_FRAGS) g_array_append_vals(r, v, 1);
    }
    if (!r->len) add_frag(tl, i, 0, 0, 0, leaves);
    else {
      g_array_sort(r, by_para);
      gboolean overlap = FALSE;
      for (guint q = 1; q < r->len; q++) overlap |= g_array_index(r, int, q * 2) <= g_array_index(r, int, q * 2 - 1);
      add_frag(tl, i, 2, 0, 0, leaves);
      if (overlap) for (int q = 0; q < sh->text->n_paras && q < MAX_FRAGS; q++) add_frag(tl, i, 1, q, q, leaves);
      else for (guint q = 0; q < r->len; q++) add_frag(tl, i, 1, g_array_index(r, int, q * 2), g_array_index(r, int, q * 2 + 1), leaves);
    }
    g_array_unref(r);
    g_ptr_array_unref(leaves);
  }
  g_hash_table_unref(by_shape);
  for (SlTn *c = t->main ? t->main->first : NULL; c; c = c->next) if (!empty_step(tl, c)) g_ptr_array_add(tl->steps, c);
  find_seqs(t->root, t->main, tl->seqs);
  gboolean iter = FALSE;
  for (int pass = 0; pass < 2; pass++)
    for (guint i = 0; i < tl->frags->len; i++) {
      const SlFrag *f = tl->frags->pdata[i];
      for (guint k = 0; k < f->leaves->len; k++)
        for (SlTn *q = f->leaves->pdata[k]; q; q = q->parent) {
          if (!q->iter) continue;
          iter = TRUE;
          q->iter_total = !pass ? 0 : MAX(q->iter_total, q->iter == f->iter ? (f->pieces - 1) * q->iter_gap : 0);
        }
    }
  if (iter) times(t->root);
  return tl;
}

void sl_timeline_free(SlTimeline *tl) {
  if (!tl) return;
  g_ptr_array_unref(tl->frags);
  g_ptr_array_unref(tl->steps);
  g_ptr_array_unref(tl->seqs);
  sl_timing_unref(tl->timing);
  sl_slide_unref(tl->slide);
  g_free(tl);
}

SlFrag *sl_timeline_frag(SlTimeline *tl, int shape) {
  for (guint i = 0; i < tl->frags->len; i++) if (((SlFrag *)tl->frags->pdata[i])->shape == shape) return tl->frags->pdata[i];
  return NULL;
}

static double cycle(const SlTn *n, double st, gboolean end) {
  double d = n->simple, l;
  if (!(d > 0)) return 0;
  if (!isfinite(d)) return isfinite(st) ? st : 0;
  double dd = d * (n->autorev ? 2 : 1), k = st / dd;
  if (!isfinite(k)) return d;
  if (end && k > 0 && fabs(k - round(k)) < 1e-9) return n->autorev ? 0 : d;
  l = st - floor(k) * dd;
  return n->autorev && l > d ? 2 * d - l : l;
}

static gboolean node_time(const SlTn *n, const SlRunning *r, const SlFrag *f, int piece, double *since, double *local) {
  double pt, b = 0, st;
  if (n == r->step) st = r->t;
  else {
    double ps;
    if (!n->parent || !node_time(n->parent, r, f, piece, &ps, &pt)) return FALSE;
    if (n->after == 1) {
      if (!isfinite(r->next)) return FALSE;
      st = r->t - r->next - n->delay;
    } else if (n->after == 2) st = ps - n->parent->active - n->delay;
    else {
      b = n->delay;
      st = pt - b;
    }
  }
  if (n->iter && f->pieces > 1 && n->iter == f->iter) {
    int k = n->iter_back ? f->pieces - 1 - piece : piece;
    st -= k * n->iter_gap;
  }
  if (!(st >= -1e-9)) return FALSE;
  st = MAX(st, 0);
  *since = st;
  double ad = n->active;
  if (n->end_next && isfinite(r->next) && r->t >= r->next) {
    double at = st - (r->t - r->next);
    if (at < ad) ad = MAX(at, 0);
  }
  if (st < ad) *local = cycle(n, st, FALSE);
  else if (n->hold || (ad == 0 && st == 0)) *local = cycle(n, ad, TRUE);
  else return FALSE;
  return TRUE;
}

static double progress(const SlTn *n, double local) {
  double p = n->simple > 0 && isfinite(n->simple) ? CLAMP(local / n->simple, 0, 1) : 1, a = n->accel, b = n->decel;
  if (a + b > 1) { double s = a + b; a /= s; b /= s; }
  if (a > 0 || b > 0) {
    double r = 1 / (1 - a / 2 - b / 2);
    if (p < a) p = r * p * p / (2 * a);
    else if (p <= 1 - b) p = r * (p - a / 2);
    else p = r * (p - a / 2 - (p - 1 + b) * (p - 1 + b) / (2 * b));
    p = CLAMP(p, 0, 1);
  }
  if (n->n_filter) {
    const double *f = n->filter;
    int k = 1;
    while (k < n->n_filter - 1 && f[k * 2] < p) k++;
    double x0 = f[k * 2 - 2], y0 = f[k * 2 - 1], x1 = f[k * 2], y1 = f[k * 2 + 1];
    p = x1 > x0 ? y0 + (y1 - y0) * CLAMP((p - x0) / (x1 - x0), 0, 1) : y1;
  }
  return p;
}

static double key_num(const SlKey *k, const double *vars) {
  if (k->is_num) return k->num;
  return k->s ? sl_formula(k->s, vars, NULL) : 0;
}

static double *num_prop(SlAnimState *s, SlAnimProp p) {
  switch (p) {
    case SL_AP_X: return &s->x;
    case SL_AP_Y: return &s->y;
    case SL_AP_W: return &s->w;
    case SL_AP_H: return &s->h;
    case SL_AP_ROT: return &s->rot;
    case SL_AP_SX: return &s->sx;
    case SL_AP_SY: return &s->sy;
    case SL_AP_SKEW: return &s->skew;
    case SL_AP_ALPHA: return &s->alpha;
    case SL_AP_FSIZE: return &s->fsize;
    default: return NULL;
  }
}

static void rgb_hsl(SlColor c, double *o) {
  double mx = MAX(c.r, MAX(c.g, c.b)), mn = MIN(c.r, MIN(c.g, c.b)), d = mx - mn;
  o[2] = (mx + mn) / 2;
  o[1] = d < 1e-6 ? 0 : d / (1 - fabs(2 * o[2] - 1) + 1e-9);
  o[0] = d < 1e-6 ? 0 : mx == c.r ? (c.g - c.b) / d / 6 : mx == c.g ? (2 + (c.b - c.r) / d) / 6 : (4 + (c.r - c.g) / d) / 6;
  if (o[0] < 0) o[0] += 1;
}

static SlColor hsl_rgb(const double *h) {
  double s = CLAMP(h[1], 0, 1), l = CLAMP(h[2], 0, 1), hh = (h[0] - floor(h[0])) * 6, c = (1 - fabs(2 * l - 1)) * s, x = c * (1 - fabs(fmod(hh, 2) - 1)), m = l - c / 2;
  double r = hh < 1 || hh >= 5 ? c : hh < 2 || hh >= 4 ? x : 0, g = hh < 1 || (hh >= 3 && hh < 4) ? x : hh < 3 ? c : 0, b = hh < 2 ? 0 : hh < 3 || hh >= 5 ? x : c;
  return sl_rgba((float)(r + m), (float)(g + m), (float)(b + m), 1);
}

static SlColor mix_color(const SlTn *n, SlColor a, SlColor b, double p) {
  if (!n->hsl) return sl_rgba((float)(a.r + (b.r - a.r) * p), (float)(a.g + (b.g - a.g) * p), (float)(a.b + (b.b - a.b) * p), 1);
  double x[3], y[3], o[3];
  rgb_hsl(a, x);
  rgb_hsl(b, y);
  if (n->ccw ? y[0] > x[0] : y[0] < x[0]) y[0] += n->ccw ? -1 : 1;
  for (int i = 0; i < 3; i++) o[i] = x[i] + (y[i] - x[i]) * p;
  return hsl_rgb(o);
}

static void set_color(SlAnimState *s, SlAnimProp prop, const SlFrag *f, SlColor c) {
  c.a = 1;
  if (prop == SL_AP_FILL || (prop == SL_AP_DIM && f->kind != 1)) { s->fill = c; s->has_fill = TRUE; }
  if (prop == SL_AP_LINE) { s->line = c; s->has_line = TRUE; }
  if (prop == SL_AP_TEXT || prop == SL_AP_DIM) { s->text = c; s->has_text = TRUE; }
}

static void set_string(SlAnimState *s, SlAnimProp prop, const char *v) {
  if (!v) return;
  gboolean on = !strcmp(v, "true") || !strcmp(v, "1") || !strcmp(v, "bold") || !strcmp(v, "italic") || !strcmp(v, "solid") || !strcmp(v, "on");
  switch (prop) {
    case SL_AP_VISIBLE: s->visible = strcmp(v, "hidden") != 0; break;
    case SL_AP_BOLD: s->bold = on; s->has_bold = TRUE; break;
    case SL_AP_ITALIC: s->italic = on; s->has_italic = TRUE; break;
    case SL_AP_UNDERLINE: s->underline = on; s->has_underline = TRUE; break;
    case SL_AP_FILL_ON: s->no_fill = !on && !g_ascii_isalpha(*v) ? TRUE : !strcmp(v, "false"); break;
    case SL_AP_LINE_ON: s->no_line = !strcmp(v, "false") || !strcmp(v, "0") || !strcmp(v, "none"); break;
    default: break;
  }
}

static void apply(const SlTn *n, const SlFrag *f, double local, const double *base, SlAnimState *s) {
  double p = progress(n, local), vars[9] = {0, base[0], base[1], base[2], base[3], s->x, s->y, s->w, s->h};
  switch (n->type) {
    case SL_TN_SET: {
      double *v = num_prop(s, n->prop);
      if (v) { if (n->to.s) *v = key_num(&n->to, vars); }
      else if (n->prop >= SL_AP_FILL && n->prop <= SL_AP_DIM) set_color(s, n->prop, f, n->to.c);
      else set_string(s, n->prop, n->to.s);
      break;
    }
    case SL_TN_ANIM: {
      double *v = num_prop(s, n->prop);
      const SlKey *a = NULL, *b = NULL;
      double t = p;
      if (n->n_keys) {
        int i = 0;
        while (i < n->n_keys - 1 && n->keys[i + 1].tm <= p) i++;
        a = &n->keys[i];
        b = i < n->n_keys - 1 ? &n->keys[i + 1] : a;
        t = b->tm > a->tm ? (p - a->tm) / (b->tm - a->tm) : 0;
        if (p < a->tm) t = 0;
        if (n->discrete) b = a;
      }
      if (!v) {
        const SlKey *k = a ? a : p < 1 && n->has_from ? &n->from : &n->to;
        if (n->prop >= SL_AP_FILL && n->prop <= SL_AP_DIM) set_color(s, n->prop, f, a ? mix_color(n, a->c, b->c, t) : mix_color(n, n->has_from ? n->from.c : k->c, n->to.c, p));
        else set_string(s, n->prop, k->s);
        break;
      }
      double r;
      if (a) {
        double x = key_num(a, vars), y = b == a ? x : key_num(b, vars);
        r = x + (y - x) * t;
        const char *fm = a->fmla ? a->fmla : b->fmla ? b->fmla : n->keys[0].fmla;
        if (fm) {
          vars[0] = r;
          gboolean ok;
          double q = sl_formula(fm, vars, &ok);
          if (ok) r = q;
        }
      } else {
        double x = n->has_from ? key_num(&n->from, vars) : *v, y = n->has_to ? key_num(&n->to, vars) : n->has_by ? x + key_num(&n->by, vars) : x;
        r = x + (y - x) * (n->discrete ? p >= .5 : p);
      }
      if (n->additive) r += *v;
      if (isfinite(r)) *v = r;
      break;
    }
    case SL_TN_COLOR: {
      SlAnimProp pr = n->prop ? n->prop : SL_AP_FILL;
      SlColor cur = pr == SL_AP_LINE ? (s->has_line ? s->line : f->line) : pr == SL_AP_TEXT || (pr == SL_AP_DIM && f->kind == 1) ? (s->has_text ? s->text : f->text) : s->has_fill ? s->fill : f->fill;
      SlColor a = n->has_from ? n->from.c : cur, b = n->to.c;
      if (n->has_by && !n->has_to) {
        if (n->hsl) {
          double h[3];
          rgb_hsl(a, h);
          for (int i = 0; i < 3; i++) h[i] += n->by_hsl[i] * p;
          set_color(s, pr, f, hsl_rgb(h));
        } else set_color(s, pr, f, sl_rgba((float)CLAMP(a.r + n->by_hsl[0] * p, 0, 1), (float)CLAMP(a.g + n->by_hsl[1] * p, 0, 1), (float)CLAMP(a.b + n->by_hsl[2] * p, 0, 1), 1));
      } else if (n->has_to) set_color(s, pr, f, mix_color(n, a, b, p));
      break;
    }
    case SL_TN_FILTER:
      if (n->image_alpha >= 0) s->alpha *= n->image_alpha;
      else if (n->fx.kind == SL_FX_FADE) s->alpha *= n->out ? 1 - p : p;
      else if (n->fx.kind) {
        if (!s->fx.kind) { s->fx = n->fx; s->fx_t = p; s->fx_out = n->out; }
        else { s->fx2 = n->fx; s->fx2_t = p; s->fx2_out = n->out; }
      }
      break;
    case SL_TN_MOTION: {
      double x = 0, y = 0;
      if (n->n_pts) path_at(n, p, &x, &y);
      else {
        double fx = n->has_from ? n->v[0] : 0, fy = n->has_from ? n->v[1] : 0, tx = n->has_to ? n->v[2] : n->has_by ? fx + n->v[4] : fx, ty = n->has_to ? n->v[3] : n->has_by ? fy + n->v[5] : fy;
        x = fx + (tx - fx) * p;
        y = fy + (ty - fy) * p;
      }
      s->x = base[0] + x;
      s->y = base[1] + y;
      break;
    }
    case SL_TN_ROT: {
      double *v = n->prop == SL_AP_SKEW ? &s->skew : &s->rot, a = n->has_from ? n->v[0] : *v, b = n->has_to ? n->v[1] : n->has_by ? a + n->v[2] : a;
      *v = a + (b - a) * p;
      break;
    }
    case SL_TN_SCALE: {
      double ax = n->has_from ? n->v[0] : 1, ay = n->has_from ? n->v[1] : 1, bx = n->has_to ? n->v[2] : n->has_by ? ax * n->v[4] : ax, by = n->has_to ? n->v[3] : n->has_by ? ay * n->v[5] : ay;
      double x = ax + (bx - ax) * p, y = ay + (by - ay) * p;
      if (n->has_by) { s->sx *= x; s->sy *= y; } else { s->sx = x; s->sy = y; }
      break;
    }
    default: break;
  }
}

void sl_frag_state(const SlTimeline *tl, const SlFrag *f, int piece, const SlRunning *run, int n, SlAnimState *s) {
  double W = tl->pres->width, H = tl->pres->height;
  memset(s, 0, sizeof *s);
  s->x = (f->x + f->w / 2) / W;
  s->y = (f->y + f->h / 2) / H;
  s->w = f->w / W;
  s->h = f->h / H;
  s->sx = s->sy = s->alpha = s->fsize = 1;
  s->visible = !f->hidden0;
  const double base[4] = {s->x, s->y, s->w, s->h};
  for (int i = 0; i < n; i++)
    for (guint k = 0; k < f->leaves->len; k++) {
      const SlTn *l = f->leaves->pdata[k];
      double since, local;
      if (!in_step(l, run[i].step) || !node_time(l, &run[i], f, piece, &since, &local)) continue;
      apply(l, f, local, base, s);
    }
  s->alpha = CLAMP(s->alpha, 0, 1);
}

typedef struct { double end; gboolean forever; void (*fn)(double, const SlTn *, gpointer); gpointer data; } Walk;

static void step_walk(const SlTn *n, double at, double extra, int depth, Walk *w) {
  for (const SlTn *c = n->first; c && depth < MAX_DEPTH; c = c->next) {
    if (c->after == 1 || !isfinite(c->delay)) continue;
    double b = at + c->delay + (c->after == 2 && isfinite(n->active) ? n->active : 0);
    if (c->type <= SL_TN_SEQ) {
      step_walk(c, b, extra + c->iter_total, depth + 1, w);
      if (c->repeat != 1 && isfinite(c->active)) w->end = MAX(w->end, b + c->active + extra);
      if (c->simple > 0 && isfinite(c->simple) && !isfinite(c->active)) w->forever = TRUE;
    } else if (c->type == SL_TN_CMD || c->type == SL_TN_MEDIA) { if (w->fn) w->fn(b, c, w->data); }
    else if (isfinite(c->active)) w->end = MAX(w->end, b + c->active + extra);
    else w->forever = TRUE;
  }
}

double sl_step_end(const SlTn *step) {
  Walk w = {0};
  step_walk(step, 0, 0, 0, &w);
  return w.end;
}

gboolean sl_step_forever(const SlTn *step) {
  Walk w = {0};
  step_walk(step, 0, 0, 0, &w);
  return w.forever;
}

void sl_step_events(const SlTn *step, void (*fn)(double, const SlTn *, gpointer), gpointer data) {
  Walk w = {.fn = fn, .data = data};
  step_walk(step, 0, 0, 0, &w);
}

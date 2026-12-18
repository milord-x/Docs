#include "mathml.h"
#include <libxml/parser.h>
#include <string.h>

typedef struct { GString *s; int depth, nodes; } Mx;

static const char *local(xmlNodePtr n) {
  const char *c = (const char *)n->name, *p = strrchr(c, ':');
  return p ? p + 1 : c;
}
static gboolean is(xmlNodePtr n, const char *name) { return n && n->type == XML_ELEMENT_NODE && !strcmp(local(n), name); }
static xmlNodePtr first(xmlNodePtr n) { for (xmlNodePtr k = n ? n->children : NULL; k; k = k->next) if (k->type == XML_ELEMENT_NODE) return k; return NULL; }
static xmlNodePtr next(xmlNodePtr n) { for (xmlNodePtr k = n ? n->next : NULL; k; k = k->next) if (k->type == XML_ELEMENT_NODE) return k; return NULL; }
static int count(xmlNodePtr n) { int c = 0; for (xmlNodePtr k = first(n); k; k = next(k)) c++; return c; }
static char *attr(xmlNodePtr n, const char *name) { xmlChar *v = xmlGetProp(n, (const xmlChar *)name); char *r = v ? g_strdup((const char *)v) : NULL; xmlFree(v); return r; }

static char *content(xmlNodePtr n) {
  xmlChar *c = xmlNodeGetContent(n);
  char *r = g_strstrip(g_strdup(c ? (const char *)c : ""));
  xmlFree(c);
  return r;
}

static void put_text(Mx *m, const char *s) {
  for (const char *p = s; *p; p = g_utf8_next_char(p)) {
    switch (*p) {
    case '\\': g_string_append(m->s, "\\backslash "); break;
    case '{': case '}': case '#': case '%': case '$': case '_': case '&': g_string_append_c(m->s, '\\'); g_string_append_c(m->s, *p); break;
    case '^': g_string_append(m->s, "\\wedge "); break;
    case '~': g_string_append(m->s, "\\sim "); break;
    default: g_string_append_len(m->s, p, g_utf8_next_char(p) - p);
    }
  }
}

static void walk(Mx *m, xmlNodePtr n);
static void kids(Mx *m, xmlNodePtr n) { for (xmlNodePtr k = first(n); k; k = next(k)) walk(m, k); }
static void group(Mx *m, xmlNodePtr n) { g_string_append_c(m->s, '{'); if (n) walk(m, n); g_string_append_c(m->s, '}'); }

static const char *const fnames[] = {"sin", "cos", "tan", "cot", "sec", "csc", "arcsin", "arccos", "arctan", "sinh", "cosh", "tanh", "coth",
                                     "log", "ln", "lg", "exp", "lim", "max", "min", "sup", "inf", "det", "gcd", "deg", "dim", "ker", "arg", "Pr", NULL};

static void mi(Mx *m, xmlNodePtr n) {
  char *t = content(n), *v = attr(n, "mathvariant");
  glong len = g_utf8_strlen(t, -1);
  gboolean known = FALSE;
  for (int i = 0; fnames[i] && len > 1; i++) if (!strcmp(t, fnames[i])) { g_string_append_printf(m->s, "\\%s ", t); known = TRUE; }
  if (!known) {
    const char *wrap = NULL;
    if (v && !strcmp(v, "bold")) wrap = "\\mathbf";
    else if (v && !strcmp(v, "bold-italic")) wrap = "\\boldsymbol";
    else if (v && !strcmp(v, "double-struck")) wrap = "\\mathbb";
    else if (v && !strcmp(v, "script")) wrap = "\\mathcal";
    else if (v && !strcmp(v, "fraktur")) wrap = "\\mathfrak";
    else if (v && !strcmp(v, "sans-serif")) wrap = "\\mathsf";
    else if (v && !strcmp(v, "monospace")) wrap = "\\mathtt";
    else if ((v && !strcmp(v, "normal")) || len > 1) wrap = "\\mathrm";
    if (wrap) g_string_append_printf(m->s, "%s{", wrap);
    put_text(m, t);
    if (wrap) g_string_append_c(m->s, '}');
    else g_string_append_c(m->s, ' ');
  }
  g_free(t);
  g_free(v);
}

static const char *op_name(const char *t) {
  static const struct { const char *u, *tex; } ops[] = {
    {"∑", "\\sum"}, {"∏", "\\prod"}, {"∐", "\\coprod"}, {"∫", "\\int"}, {"∬", "\\iint"}, {"∭", "\\iiint"}, {"∮", "\\oint"},
    {"⋃", "\\bigcup"}, {"⋂", "\\bigcap"}, {"⋁", "\\bigvee"}, {"⋀", "\\bigwedge"}, {"⨁", "\\bigoplus"}, {"⨂", "\\bigotimes"}};
  for (guint i = 0; i < G_N_ELEMENTS(ops); i++) if (!strcmp(t, ops[i].u)) return ops[i].tex;
  return NULL;
}

static void mo(Mx *m, xmlNodePtr n) {
  char *t = content(n);
  const char *name = op_name(t);
  if (name) g_string_append_printf(m->s, "%s ", name);
  else if (!strcmp(t, "⁡") || !strcmp(t, "⁢") || !strcmp(t, "⁣")) ;
  else if (g_utf8_strlen(t, -1) > 1 && g_ascii_isalpha(*t)) { g_string_append(m->s, "\\operatorname{"); put_text(m, t); g_string_append(m->s, "} "); }
  else put_text(m, t);
  g_free(t);
}

static gboolean is_fence(xmlNodePtr n) {
  if (!is(n, "mo")) return FALSE;
  char *f = attr(n, "fence"), *s = attr(n, "stretchy");
  gboolean r = (f && !strcmp(f, "true")) || (s && !strcmp(s, "true"));
  g_free(f);
  g_free(s);
  if (!r) {
    char *t = content(n);
    r = strlen(t) <= 3 && *t && strchr("()[]{}|", *t) && t[1] == 0;
    if (!r) r = !strcmp(t, "‖") || !strcmp(t, "⟨") || !strcmp(t, "⟩") || !strcmp(t, "⌊") || !strcmp(t, "⌋") || !strcmp(t, "⌈") || !strcmp(t, "⌉");
    g_free(t);
  }
  return r;
}

static void delim(Mx *m, const char *t) {
  if (!*t) g_string_append_c(m->s, '.');
  else if (!strcmp(t, "{")) g_string_append(m->s, "\\{");
  else if (!strcmp(t, "}")) g_string_append(m->s, "\\}");
  else if (!strcmp(t, "‖")) g_string_append(m->s, "\\|");
  else if (!strcmp(t, "⟨")) g_string_append(m->s, "\\langle ");
  else if (!strcmp(t, "⟩")) g_string_append(m->s, "\\rangle ");
  else if (!strcmp(t, "⌊")) g_string_append(m->s, "\\lfloor ");
  else if (!strcmp(t, "⌋")) g_string_append(m->s, "\\rfloor ");
  else if (!strcmp(t, "⌈")) g_string_append(m->s, "\\lceil ");
  else if (!strcmp(t, "⌉")) g_string_append(m->s, "\\rceil ");
  else g_string_append(m->s, t);
}

static void mrow(Mx *m, xmlNodePtr n) {
  xmlNodePtr a = first(n), z = NULL;
  for (xmlNodePtr k = a; k; k = next(k)) z = k;
  if (a && z && a != z && is_fence(a) && is_fence(z)) {
    char *o = content(a), *c = content(z);
    g_string_append(m->s, "\\left");
    delim(m, o);
    g_string_append_c(m->s, ' ');
    for (xmlNodePtr k = next(a); k && k != z; k = next(k)) walk(m, k);
    g_string_append(m->s, "\\right");
    delim(m, c);
    g_string_append_c(m->s, ' ');
    g_free(o);
    g_free(c);
    return;
  }
  g_string_append_c(m->s, '{');
  kids(m, n);
  g_string_append_c(m->s, '}');
}

static gboolean big_op(xmlNodePtr n) {
  if (is(n, "mrow") && count(n) == 1) n = first(n);
  if (!is(n, "mo")) return FALSE;
  char *t = content(n);
  gboolean r = op_name(t) != NULL || !strcmp(t, "lim");
  g_free(t);
  return r;
}

static void accent(Mx *m, xmlNodePtr base, xmlNodePtr acc, gboolean over) {
  char *t = is(acc, "mo") ? content(acc) : g_strdup("");
  const char *cmd = NULL;
  if (over) {
    if (!strcmp(t, "^") || !strcmp(t, "ˆ") || !strcmp(t, "̂")) cmd = "\\widehat";
    else if (!strcmp(t, "~") || !strcmp(t, "˜") || !strcmp(t, "̃")) cmd = "\\widetilde";
    else if (!strcmp(t, "¯") || !strcmp(t, "‾") || !strcmp(t, "̅") || !strcmp(t, "_")) cmd = "\\overline";
    else if (!strcmp(t, "→") || !strcmp(t, "⃗")) cmd = "\\vec";
    else if (!strcmp(t, "˙") || !strcmp(t, "̇")) cmd = "\\dot";
    else if (!strcmp(t, "¨") || !strcmp(t, "̈")) cmd = "\\ddot";
    else if (!strcmp(t, "⏞")) cmd = "\\overbrace";
  } else {
    if (!strcmp(t, "¯") || !strcmp(t, "‾") || !strcmp(t, "_")) cmd = "\\underline";
    else if (!strcmp(t, "⏟")) cmd = "\\underbrace";
  }
  if (cmd) { g_string_append(m->s, cmd); group(m, base); }
  else { g_string_append(m->s, over ? "\\overset" : "\\underset"); group(m, acc); group(m, base); }
  g_free(t);
}

static void walk(Mx *m, xmlNodePtr n) {
  if (!n || n->type != XML_ELEMENT_NODE) return;
  if (++m->nodes > 20000 || m->depth > 60) return;
  m->depth++;
  const char *nm = local(n);
  xmlNodePtr a = first(n), b = next(a), c = next(b);
  if (!strcmp(nm, "mi")) mi(m, n);
  else if (!strcmp(nm, "mn")) { char *t = content(n); put_text(m, t); g_free(t); }
  else if (!strcmp(nm, "mo")) mo(m, n);
  else if (!strcmp(nm, "mtext") || !strcmp(nm, "ms")) { char *t = content(n); g_string_append(m->s, "\\text{"); put_text(m, t); g_string_append_c(m->s, '}'); g_free(t); }
  else if (!strcmp(nm, "mspace")) g_string_append(m->s, "\\ ");
  else if (!strcmp(nm, "mrow") || !strcmp(nm, "mstyle") || !strcmp(nm, "mpadded") || !strcmp(nm, "merror")) mrow(m, n);
  else if (!strcmp(nm, "semantics")) walk(m, a);
  else if (!strcmp(nm, "annotation") || !strcmp(nm, "annotation-xml") || !strcmp(nm, "none") || !strcmp(nm, "mprescripts")) ;
  else if (!strcmp(nm, "mphantom")) { g_string_append(m->s, "\\phantom{"); kids(m, n); g_string_append_c(m->s, '}'); }
  else if (!strcmp(nm, "menclose")) { g_string_append(m->s, "\\boxed{"); kids(m, n); g_string_append_c(m->s, '}'); }
  else if (!strcmp(nm, "mfrac")) {
    char *lt = attr(n, "linethickness");
    gboolean none = lt && (!strcmp(lt, "0") || !strcmp(lt, "0pt") || !strcmp(lt, "0px"));
    if (none) { g_string_append(m->s, "{"); group(m, a); g_string_append(m->s, "\\atop "); group(m, b); g_string_append(m->s, "}"); }
    else { g_string_append(m->s, "\\frac"); group(m, a); group(m, b); }
    g_free(lt);
  } else if (!strcmp(nm, "msqrt")) { g_string_append(m->s, "\\sqrt{"); kids(m, n); g_string_append_c(m->s, '}'); }
  else if (!strcmp(nm, "mroot")) { g_string_append(m->s, "\\sqrt["); walk(m, b); g_string_append_c(m->s, ']'); group(m, a); }
  else if (!strcmp(nm, "msub")) { group(m, a); g_string_append_c(m->s, '_'); group(m, b); }
  else if (!strcmp(nm, "msup")) { group(m, a); g_string_append_c(m->s, '^'); group(m, b); }
  else if (!strcmp(nm, "msubsup")) { group(m, a); g_string_append_c(m->s, '_'); group(m, b); g_string_append_c(m->s, '^'); group(m, c); }
  else if (!strcmp(nm, "munder") || !strcmp(nm, "mover") || !strcmp(nm, "munderover")) {
    gboolean under = !strcmp(nm, "munder");
    if (big_op(a)) {
      walk(m, a);
      g_string_append(m->s, "\\limits");
      if (!strcmp(nm, "munderover")) { g_string_append_c(m->s, '_'); group(m, b); g_string_append_c(m->s, '^'); group(m, c); }
      else { g_string_append_c(m->s, under ? '_' : '^'); group(m, b); }
    } else if (!strcmp(nm, "munderover")) {
      g_string_append(m->s, "\\overset");
      group(m, c);
      g_string_append(m->s, "{\\underset");
      group(m, b);
      group(m, a);
      g_string_append_c(m->s, '}');
    } else accent(m, a, b, !under);
  } else if (!strcmp(nm, "mmultiscripts")) {
    group(m, a);
    for (xmlNodePtr k = b; k && !is(k, "mprescripts"); k = next(next(k))) {
      if (!is(k, "none")) { g_string_append_c(m->s, '_'); group(m, k); }
      if (next(k) && !is(next(k), "none")) { g_string_append_c(m->s, '^'); group(m, next(k)); }
      if (!next(k)) break;
    }
  } else if (!strcmp(nm, "mtable")) {
    g_string_append(m->s, "\\begin{matrix}");
    gboolean r1 = TRUE;
    for (xmlNodePtr r = a; r; r = next(r)) {
      if (!r1) g_string_append(m->s, "\\\\");
      r1 = FALSE;
      gboolean c1 = TRUE;
      for (xmlNodePtr d = first(r); d; d = next(d)) {
        if (is(d, "mlabeledtr") && c1) continue;
        if (!c1) g_string_append_c(m->s, '&');
        c1 = FALSE;
        kids(m, d);
      }
    }
    g_string_append(m->s, "\\end{matrix}");
  } else if (!strcmp(nm, "mfenced")) {
    char *o = attr(n, "open"), *cl = attr(n, "close"), *sep = attr(n, "separators");
    g_string_append(m->s, "\\left");
    delim(m, o ? o : "(");
    g_string_append_c(m->s, ' ');
    int i = 0;
    for (xmlNodePtr k = a; k; k = next(k), i++) {
      if (i) {
        const char *sp = sep ? sep : ",";
        gunichar ch = 0;
        int len = g_utf8_strlen(sp, -1);
        if (len) { const char *p = g_utf8_offset_to_pointer(sp, MIN(i - 1, len - 1)); ch = g_utf8_get_char(p); }
        if (ch && ch != ' ') { char u[8] = {0}; g_unichar_to_utf8(ch, u); put_text(m, u); }
      }
      walk(m, k);
    }
    g_string_append(m->s, "\\right");
    delim(m, cl ? cl : ")");
    g_string_append_c(m->s, ' ');
    g_free(o);
    g_free(cl);
    g_free(sep);
  } else kids(m, n);
  m->depth--;
}

char *od_mathml_tex(const char *xml, int len, gboolean *display) {
  if (display) *display = FALSE;
  if (!xml) return NULL;
  if (len < 0) len = strlen(xml);
  if (len > (256 << 10)) return NULL;
  xmlDocPtr d = xmlReadMemory(xml, len, NULL, NULL, XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
  if (!d) return NULL;
  char *r = od_mathml_tex_node(xmlDocGetRootElement(d), display);
  xmlFreeDoc(d);
  return r;
}

char *od_mathml_tex_node(xmlNodePtr root, gboolean *display) {
  if (display) *display = FALSE;
  if (!is(root, "math")) return NULL;
  char *disp = attr(root, "display");
  if (display) *display = disp && !strcmp(disp, "block");
  g_free(disp);
  Mx m = {g_string_new(NULL), 0, 0};
  kids(&m, root);
  if (m.nodes > 20000 || !m.s->len) { g_string_free(m.s, TRUE); return NULL; }
  return g_string_free(m.s, FALSE);
}

#include "word.h"
#include <libxml/parser.h>
#include <string.h>

typedef struct { GString *s; int depth, nodes; } Tx;

static const char *local(xmlNodePtr n) {
  const char *c = (const char *)n->name, *p = strrchr(c, ':');
  return p ? p + 1 : c;
}
static gboolean is(xmlNodePtr n, const char *name) { return n && n->type == XML_ELEMENT_NODE && !strcmp(local(n), name); }

static xmlNodePtr kid(xmlNodePtr n, const char *name) {
  for (xmlNodePtr k = n ? n->children : NULL; k; k = k->next) if (is(k, name)) return k;
  return NULL;
}

static char *val(xmlNodePtr pr, const char *name) {
  xmlNodePtr k = kid(pr, name);
  if (!k) return NULL;
  for (xmlAttrPtr a = k->properties; a; a = a->next)
    if (!strcmp((const char *)a->name, "val")) { xmlChar *v = xmlNodeGetContent((xmlNodePtr)a); char *r = g_strdup((const char *)v); xmlFree(v); return r; }
  return g_strdup("");
}
static gboolean on(xmlNodePtr pr, const char *name) {
  char *v = val(pr, name);
  gboolean r = v && strcmp(v, "0") && strcmp(v, "off") && strcmp(v, "false");
  g_free(v);
  return r;
}

static void walk(Tx *t, xmlNodePtr n, gboolean amp);
static void kids(Tx *t, xmlNodePtr n, gboolean amp) { for (xmlNodePtr k = n ? n->children : NULL; k; k = k->next) walk(t, k, amp); }
static void group(Tx *t, xmlNodePtr n, gboolean amp) { g_string_append_c(t->s, '{'); kids(t, n, amp); g_string_append_c(t->s, '}'); }

static const char *const opnames[] = {"sin", "cos", "tan", "cot", "sec", "csc", "arcsin", "arccos", "arctan", "sinh", "cosh", "tanh", "coth",
                                      "log", "ln", "lg", "exp", "lim", "max", "min", "sup", "inf", "det", "gcd", "deg", "dim", "ker", "arg", "Pr", "hom", NULL};

static void put_text(Tx *t, const char *s, gboolean amp) {
  for (const char *p = s; *p; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    switch (c) {
    case '\\': g_string_append(t->s, "\\backslash "); break;
    case '{': case '}': case '#': case '%': case '$': case '_': g_string_append_c(t->s, '\\'); g_string_append_c(t->s, *p); break;
    case '&': g_string_append(t->s, amp ? "&" : "\\&"); break;
    case '^': g_string_append(t->s, "\\wedge "); break;
    case '~': g_string_append(t->s, "\\sim "); break;
    case 0x2061: case 0x2062: case 0x2063: case 0x200B: break;
    default: g_string_append_len(t->s, p, g_utf8_next_char(p) - p);
    }
  }
}

static void run(Tx *t, xmlNodePtr r, gboolean amp) {
  GString *txt = g_string_new(NULL);
  for (xmlNodePtr k = r->children; k; k = k->next)
    if (is(k, "t")) { xmlChar *c = xmlNodeGetContent(k); g_string_append(txt, (const char *)c); xmlFree(c); }
  if (!txt->len) { g_string_free(txt, TRUE); return; }
  xmlNodePtr pr = kid(r, "rPr");
  char *sty = val(pr, "sty"), *scr = val(pr, "scr");
  gboolean nor = on(pr, "nor");
  const char *wrap = NULL;
  if (nor) wrap = "\\text";
  else if (scr && !strcmp(scr, "double-struck")) wrap = "\\mathbb";
  else if (scr && !strcmp(scr, "script")) wrap = "\\mathcal";
  else if (scr && !strcmp(scr, "fraktur")) wrap = "\\mathfrak";
  else if (scr && !strcmp(scr, "sans-serif")) wrap = "\\mathsf";
  else if (scr && !strcmp(scr, "monospace")) wrap = "\\mathtt";
  else if (sty && !strcmp(sty, "b")) wrap = "\\mathbf";
  else if (sty && !strcmp(sty, "bi")) wrap = "\\boldsymbol";
  else if (sty && !strcmp(sty, "p")) {
    for (int i = 0; opnames[i]; i++)
      if (!strcmp(txt->str, opnames[i])) { g_string_append_printf(t->s, "\\%s ", opnames[i]); goto done; }
    gboolean letters = FALSE;
    for (const char *p = txt->str; *p; p++) if (g_ascii_isalpha(*p)) letters = TRUE;
    if (letters) wrap = "\\mathrm";
  }
  if (wrap) { g_string_append_printf(t->s, "%s{", wrap); put_text(t, txt->str, FALSE); g_string_append_c(t->s, '}'); }
  else put_text(t, txt->str, amp);
done:
  g_free(sty); g_free(scr);
  g_string_free(txt, TRUE);
}

static const char *delim(const char *c, char *buf) {
  static const struct { const char *u, *tex; } map[] = {{"{", "\\{"}, {"}", "\\}"}, {"⟨", "\\langle"}, {"⟩", "\\rangle"}, {"〈", "\\langle"}, {"〉", "\\rangle"},
    {"‖", "\\|"}, {"⌊", "\\lfloor"}, {"⌋", "\\rfloor"}, {"⌈", "\\lceil"}, {"⌉", "\\rceil"}, {"|", "|"}, {"(", "("}, {")", ")"}, {"[", "["}, {"]", "]"},
    {"/", "/"}, {"⟦", "[\\!["}, {"⟧", "]\\!]"}};
  if (!c || !*c) return ".";
  for (guint i = 0; i < G_N_ELEMENTS(map); i++) if (!strcmp(c, map[i].u)) return map[i].tex;
  g_strlcpy(buf, c, 8);
  return buf;
}

static void nary(Tx *t, xmlNodePtr n, gboolean amp) {
  xmlNodePtr pr = kid(n, "naryPr");
  char *chr = val(pr, "chr"), *loc = val(pr, "limLoc");
  static const struct { const char *u, *tex; gboolean integral; } ops[] = {{"∑", "\\sum", 0}, {"∏", "\\prod", 0}, {"∐", "\\coprod", 0}, {"∫", "\\int", 1},
    {"∬", "\\iint", 1}, {"∭", "\\iiint", 1}, {"∮", "\\oint", 1}, {"∯", "\\oiint", 1}, {"⋃", "\\bigcup", 0}, {"⋂", "\\bigcap", 0},
    {"⋁", "\\bigvee", 0}, {"⋀", "\\bigwedge", 0}, {"⨁", "\\bigoplus", 0}, {"⨂", "\\bigotimes", 0}};
  const char *op = "\\int";
  gboolean integral = TRUE, known = !chr || !*chr;
  for (guint i = 0; i < G_N_ELEMENTS(ops); i++)
    if (chr && !strcmp(chr, ops[i].u)) { op = ops[i].tex; integral = ops[i].integral; known = TRUE; }
  if (known) g_string_append(t->s, op);
  else { g_string_append_printf(t->s, "\\mathop{%s}", chr); integral = FALSE; }
  if (loc && !strcmp(loc, "undOvr") && integral) g_string_append(t->s, "\\limits");
  else if (loc && !strcmp(loc, "subSup") && !integral) g_string_append(t->s, "\\nolimits");
  if (!on(pr, "subHide") && kid(n, "sub") && kid(n, "sub")->children) { g_string_append_c(t->s, '_'); group(t, kid(n, "sub"), amp); }
  if (!on(pr, "supHide") && kid(n, "sup") && kid(n, "sup")->children) { g_string_append_c(t->s, '^'); group(t, kid(n, "sup"), amp); }
  g_string_append_c(t->s, ' ');
  group(t, kid(n, "e"), amp);
  g_free(chr); g_free(loc);
}

static void walk(Tx *t, xmlNodePtr n, gboolean amp) {
  if (n->type != XML_ELEMENT_NODE || ++t->nodes > 20000 || t->depth > 60) return;
  const char *nm = local(n);
  if (g_str_has_suffix(nm, "Pr")) return;
  t->depth++;
  char buf[8], buf2[8];
  if (!strcmp(nm, "r")) run(t, n, amp);
  else if (!strcmp(nm, "f")) {
    char *type = val(kid(n, "fPr"), "type");
    if (type && !strcmp(type, "lin")) { group(t, kid(n, "num"), amp); g_string_append_c(t->s, '/'); group(t, kid(n, "den"), amp); }
    else if (type && !strcmp(type, "noBar")) { g_string_append(t->s, "{"); group(t, kid(n, "num"), amp); g_string_append(t->s, "\\atop "); group(t, kid(n, "den"), amp); g_string_append(t->s, "}"); }
    else { g_string_append(t->s, "\\frac"); group(t, kid(n, "num"), amp); group(t, kid(n, "den"), amp); }
    g_free(type);
  } else if (!strcmp(nm, "sSup")) { group(t, kid(n, "e"), amp); g_string_append_c(t->s, '^'); group(t, kid(n, "sup"), amp); }
  else if (!strcmp(nm, "sSub")) { group(t, kid(n, "e"), amp); g_string_append_c(t->s, '_'); group(t, kid(n, "sub"), amp); }
  else if (!strcmp(nm, "sSubSup")) {
    group(t, kid(n, "e"), amp);
    g_string_append_c(t->s, '_'); group(t, kid(n, "sub"), amp);
    g_string_append_c(t->s, '^'); group(t, kid(n, "sup"), amp);
  } else if (!strcmp(nm, "sPre")) {
    g_string_append(t->s, "{}_"); group(t, kid(n, "sub"), amp);
    g_string_append_c(t->s, '^'); group(t, kid(n, "sup"), amp);
    group(t, kid(n, "e"), amp);
  } else if (!strcmp(nm, "rad")) {
    xmlNodePtr deg = kid(n, "deg");
    g_string_append(t->s, "\\sqrt");
    if (!on(kid(n, "radPr"), "degHide") && deg && deg->children) { g_string_append_c(t->s, '['); kids(t, deg, amp); g_string_append_c(t->s, ']'); }
    group(t, kid(n, "e"), amp);
  } else if (!strcmp(nm, "nary")) nary(t, n, amp);
  else if (!strcmp(nm, "d")) {
    xmlNodePtr pr = kid(n, "dPr");
    char *b = val(pr, "begChr"), *e = val(pr, "endChr"), *sep = val(pr, "sepChr");
    g_string_append_printf(t->s, "\\left%s ", delim(b ? b : "(", buf));
    gboolean first = TRUE;
    for (xmlNodePtr k = n->children; k; k = k->next) {
      if (!is(k, "e")) continue;
      if (!first) g_string_append_printf(t->s, " \\middle%s ", delim(sep ? sep : "|", buf2));
      first = FALSE;
      group(t, k, amp);
    }
    g_string_append_printf(t->s, "\\right%s ", delim(e ? e : ")", buf));
    g_free(b); g_free(e); g_free(sep);
  } else if (!strcmp(nm, "m")) {
    g_string_append(t->s, "\\begin{matrix}");
    gboolean first = TRUE;
    for (xmlNodePtr row = n->children; row; row = row->next) {
      if (!is(row, "mr")) continue;
      if (!first) g_string_append(t->s, "\\\\");
      first = FALSE;
      gboolean c1 = TRUE;
      for (xmlNodePtr e = row->children; e; e = e->next) {
        if (!is(e, "e")) continue;
        if (!c1) g_string_append_c(t->s, '&');
        c1 = FALSE;
        group(t, e, FALSE);
      }
    }
    g_string_append(t->s, "\\end{matrix}");
  } else if (!strcmp(nm, "eqArr")) {
    g_string_append(t->s, "\\begin{aligned}");
    gboolean first = TRUE;
    for (xmlNodePtr e = n->children; e; e = e->next) {
      if (!is(e, "e")) continue;
      if (!first) g_string_append(t->s, "\\\\");
      first = FALSE;
      kids(t, e, TRUE);
    }
    g_string_append(t->s, "\\end{aligned}");
  } else if (!strcmp(nm, "acc")) {
    char *chr = val(kid(n, "accPr"), "chr");
    static const struct { const char *u, *tex; } acc[] = {{"\xcc\x82", "\\hat"}, {"\xcc\x83", "\\tilde"}, {"\xcc\x84", "\\bar"}, {"\xcc\x85", "\\overline"},
      {"\xe2\x83\x97", "\\vec"}, {"\xcc\x87", "\\dot"}, {"\xcc\x88", "\\ddot"}, {"\xcc\x8c", "\\check"}, {"\xcc\x81", "\\acute"}, {"\xcc\x80", "\\grave"},
      {"\xcc\x86", "\\breve"}, {"^", "\\hat"}, {"~", "\\tilde"}, {"→", "\\vec"}, {"¯", "\\bar"}, {"\xe2\x83\x96", "\\overleftarrow"}, {"\xe2\x83\xa1", "\\overleftrightarrow"}};
    const char *tex = "\\hat";
    for (guint i = 0; chr && i < G_N_ELEMENTS(acc); i++) if (!strcmp(chr, acc[i].u)) tex = acc[i].tex;
    g_string_append(t->s, tex);
    group(t, kid(n, "e"), amp);
    g_free(chr);
  } else if (!strcmp(nm, "bar")) {
    char *pos = val(kid(n, "barPr"), "pos");
    g_string_append(t->s, pos && !strcmp(pos, "top") ? "\\overline" : "\\underline");
    group(t, kid(n, "e"), amp);
    g_free(pos);
  } else if (!strcmp(nm, "func")) {
    GString *keep = t->s;
    t->s = g_string_new(NULL);
    kids(t, kid(n, "fName"), amp);
    char *name = g_string_free(t->s, FALSE);
    t->s = keep;
    g_string_append(t->s, name[0] == '\\' || !*name ? name : "\\operatorname{");
    if (name[0] != '\\' && *name) { g_string_append(t->s, name); g_string_append_c(t->s, '}'); }
    g_string_append(t->s, "\\,");
    group(t, kid(n, "e"), amp);
    g_free(name);
  } else if (!strcmp(nm, "limLow") || !strcmp(nm, "limUpp")) {
    gboolean low = nm[3] == 'L';
    GString *keep = t->s;
    t->s = g_string_new(NULL);
    kids(t, kid(n, "e"), amp);
    char *e = g_string_free(t->s, FALSE);
    t->s = keep;
    gboolean op = FALSE;
    for (int i = 0; opnames[i]; i++) { char *o = g_strdup_printf("\\%s ", opnames[i]); if (!strcmp(e, o)) op = TRUE; g_free(o); }
    if (op) { g_string_append(t->s, e); g_string_append(t->s, low ? "_" : "^"); group(t, kid(n, "lim"), amp); }
    else { g_string_append(t->s, low ? "\\underset" : "\\overset"); group(t, kid(n, "lim"), amp); g_string_append_printf(t->s, "{%s}", e); }
    g_free(e);
  } else if (!strcmp(nm, "groupChr")) {
    char *chr = val(kid(n, "groupChrPr"), "chr"), *pos = val(kid(n, "groupChrPr"), "pos");
    gboolean top = chr && (!strcmp(chr, "⏞") || (pos && !strcmp(pos, "top")));
    if (chr && (!strcmp(chr, "→") || !strcmp(chr, "←"))) {
      g_string_append(t->s, top ? "\\overset{" : "\\underset{");
      g_string_append(t->s, !strcmp(chr, "→") ? "\\rightarrow}" : "\\leftarrow}");
      group(t, kid(n, "e"), amp);
    } else { g_string_append(t->s, top ? "\\overbrace" : "\\underbrace"); group(t, kid(n, "e"), amp); }
    g_free(chr); g_free(pos);
  } else if (!strcmp(nm, "borderBox")) { g_string_append(t->s, "\\boxed"); group(t, kid(n, "e"), amp); }
  else if (!strcmp(nm, "phant")) {
    gboolean show = on(kid(n, "phantPr"), "show");
    if (!show) g_string_append(t->s, "\\phantom");
    group(t, kid(n, "e"), amp);
  } else if (!strcmp(nm, "oMath") && t->depth > 2) group(t, n, amp);
  else kids(t, n, amp);
  t->depth--;
}

char *wm_omml_tex(const char *xml, gboolean *display) {
  if (display) *display = FALSE;
  if (!xml || strlen(xml) > (1u << 20)) return NULL;
  char *doc = g_strconcat("<x xmlns:m=\"http://schemas.openxmlformats.org/officeDocument/2006/math\" "
                          "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">", xml, "</x>", NULL);
  xmlDocPtr d = xmlReadMemory(doc, strlen(doc), NULL, NULL, XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING | XML_PARSE_RECOVER);
  g_free(doc);
  if (!d) return NULL;
  xmlNodePtr root = xmlDocGetRootElement(d), top = root ? root->children : NULL;
  while (top && top->type != XML_ELEMENT_NODE) top = top->next;
  Tx t = {g_string_new(NULL), 0, 0};
  if (is(top, "oMathPara")) {
    if (display) *display = TRUE;
    int n = 0;
    for (xmlNodePtr k = top->children; k; k = k->next) if (is(k, "oMath")) n++;
    if (n > 1) g_string_append(t.s, "\\begin{gathered}");
    gboolean first = TRUE;
    for (xmlNodePtr k = top->children; k; k = k->next) {
      if (!is(k, "oMath")) continue;
      if (!first) g_string_append(t.s, "\\\\");
      first = FALSE;
      kids(&t, k, FALSE);
    }
    if (n > 1) g_string_append(t.s, "\\end{gathered}");
  } else if (top) kids(&t, top, FALSE);
  xmlFreeDoc(d);
  if (t.nodes > 20000 || !t.s->len) { g_string_free(t.s, TRUE); return NULL; }
  return g_string_free(t.s, FALSE);
}

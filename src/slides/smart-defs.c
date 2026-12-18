#include "smart.h"
#include "../i18n.h"
#include "../util.h"
#include <math.h>
#include <string.h>

#define MS "urn:microsoft.com/office/officeart/2005/8/"
#define OWN "urn:docs-viewer/diagram/"

static void side(GString *o, char *s, gboolean ref) {
  char *pt = strchr(s, '/'), *at = strchr(s, '@');
  if (pt) *pt++ = 0;
  if (at) *at++ = 0;
  g_string_append_printf(o, " %s=\"%s\"", ref ? "refType" : "type", s);
  if (at) {
    gboolean des = *at == '*';
    g_string_append_printf(o, " %s=\"%s\"", ref ? "refFor" : "for", des ? "des" : "ch");
    if (at[des]) g_string_append_printf(o, " %s=\"%s\"", ref ? "refForName" : "forName", at + des);
  }
  if (pt) g_string_append_printf(o, " %s=\"%s\"", ref ? "refPtType" : "ptType", pt);
}

static void constr(GString *o, char **w, int n) {
  g_string_append(o, "<dgm:constr");
  side(o, w[1], FALSE);
  const char *op = n > 2 ? w[2] : "=";
  if (n > 3) {
    char *x = strrchr(w[3], '*'), *dot = strchr("0123456789-.", w[3][0]) ? w[3] : NULL;
    if (x && x > w[3] && x[-1] == '@') x = NULL;
    if (x) *x++ = 0;
    if (dot) g_string_append_printf(o, " val=\"%s\"", dot);
    else side(o, w[3], TRUE);
    if (x) g_string_append_printf(o, " fact=\"%s\"", x);
  }
  if (strcmp(op, "=")) g_string_append_printf(o, " op=\"%s\"", !strcmp(op, "==") ? "equ" : !strcmp(op, "<=") ? "lte" : "gte");
  g_string_append(o, "/>");
}

static void params(GString *o, char **w, int n, int side_) {
  g_string_append_printf(o, "<dgm:alg type=\"%s\">", w[1]);
  for (int i = 2; i < n; i++) {
    char *e = strchr(w[i], '='), *bar = strchr(w[i], '|');
    if (!e) continue;
    g_string_append_printf(o, "<dgm:param type=\"%.*s\" val=\"", (int)(e - w[i]), w[i]);
    for (const char *p = side_ && bar ? bar + 1 : e + 1; *p && !(p == bar); p++) g_string_append_c(o, *p == '_' ? ' ' : *p);
    g_string_append(o, "\"/>");
  }
  g_string_append(o, "</dgm:alg>");
}

static void axis(GString *o, const char *ax, const char *pt) {
  if (!ax || !pt) return;
  char *a = g_strdelimit(g_strdup(ax), ",", ' '), *t = g_strdelimit(g_strdup(pt), ",", ' ');
  g_string_append_printf(o, " axis=\"%s\" ptType=\"%s\"", a, t);
  g_free(a);
  g_free(t);
}

static int serial;

static int depth_of(const char *s) { int d = 0; while (s[d] == ' ') d++; return d; }

static void block(GString *o, char **l, int *i, int d) {
  enum { NONE, CONS, RULE, CHOOSE } open = NONE;
  static const char *const close[] = {"", "</dgm:constrLst>", "</dgm:ruleLst>", "</dgm:choose>"};
  gboolean ended = FALSE;
  for (; l[*i]; ) {
    if (!*l[*i]) { ++*i; continue; }
    int q = depth_of(l[*i]);
    if (q <= d) break;
    char **w = g_strsplit(l[*i] + q, " ", 24);
    int n = g_strv_length(w), want;
    const char *k = w[0];
    ++*i;
    want = !strcmp(k, "c") || !strcmp(k, "marg") ? CONS : !strcmp(k, "rule") || !strcmp(k, "fit") ? RULE : !strcmp(k, "if") || !strcmp(k, "else") ? CHOOSE : NONE;
    if (want != (int)open || (want == CHOOSE && ended)) {
      g_string_append(o, close[open]);
      if (want == CONS) g_string_append(o, "<dgm:constrLst>");
      if (want == RULE) g_string_append(o, "<dgm:ruleLst>");
      if (want == CHOOSE) g_string_append_printf(o, "<dgm:choose name=\"choose%d\">", ++serial);
      open = want;
    }
    ended = !strcmp(k, "else");
    if (!strcmp(k, "node")) {
      g_string_append_printf(o, "<dgm:layoutNode name=\"%s\"", w[1]);
      for (int a = 2; a < n; a++) if (g_str_has_prefix(w[a], "style=")) g_string_append_printf(o, " styleLbl=\"%s\"", w[a] + 6); else if (g_str_has_prefix(w[a], "move=")) g_string_append_printf(o, " moveWith=\"%s\"", w[a] + 5);
      g_string_append_c(o, '>');
      block(o, l, i, q);
      g_string_append(o, "</dgm:layoutNode>");
    } else if (!strcmp(k, "each") || !strcmp(k, "gap")) {
      gboolean gap = k[0] == 'g';
      GString *name = g_string_new(NULL);
      g_string_printf(name, "each%d", ++serial);
      GString *at = g_string_new(NULL);
      if (gap) axis(at, "followSib", "sibTrans");
      else if (n > 2 && !strchr(w[1], '=')) axis(at, w[1], w[2]);
      if (gap) g_string_append(at, " cnt=\"1\"");
      for (int a = 1; a < n; a++) {
        char *e = strchr(w[a], '=');
        if (!e) continue;
        *e = 0;
        if (!strcmp(w[a], "name")) g_string_assign(name, e + 1);
        else g_string_append_printf(at, " %s=\"%s\"", !strcmp(w[a], "last") ? "hideLastTrans" : w[a], g_strdelimit(e + 1, ",", ' '));
      }
      g_string_append_printf(o, "<dgm:forEach name=\"%s\"%s>", name->str, at->str);
      if (gap) g_string_append_printf(o, "<dgm:layoutNode name=\"%s\"><dgm:alg type=\"sp\"/><dgm:shape xmlns:r=\"" SM_NS_R "\" r:blip=\"\"><dgm:adjLst/></dgm:shape></dgm:layoutNode>", w[1]);
      block(o, l, i, q);
      g_string_append(o, "</dgm:forEach>");
      g_string_free(name, TRUE);
      g_string_free(at, TRUE);
    } else if (!strcmp(k, "if")) {
      g_string_append_printf(o, "<dgm:if name=\"if%d\"", ++serial);
      if (!strcmp(w[1], "var")) g_string_append_printf(o, " func=\"var\" arg=\"%s\" op=\"equ\" val=\"%s\">", w[2], w[3]);
      else { axis(o, w[2], w[3]); g_string_append_printf(o, " func=\"%s\" op=\"%s\" val=\"%s\">", w[1], w[4], w[5]); }
      block(o, l, i, q);
      g_string_append(o, "</dgm:if>");
    } else if (!strcmp(k, "else")) {
      g_string_append_printf(o, "<dgm:else name=\"else%d\">", ++serial);
      block(o, l, i, q);
      g_string_append(o, "</dgm:else>");
    } else if (!strcmp(k, "alg")) {
      if (strchr(l[*i - 1], '|')) {
        g_string_append_printf(o, "<dgm:choose name=\"dir%d\"><dgm:if name=\"ltr%d\" func=\"var\" arg=\"dir\" op=\"equ\" val=\"norm\">", serial + 1, serial + 1);
        serial++;
        params(o, w, n, 0);
        g_string_append_printf(o, "</dgm:if><dgm:else name=\"rtl%d\">", serial);
        params(o, w, n, 1);
        g_string_append(o, "</dgm:else></dgm:choose>");
      } else params(o, w, n, 0);
    } else if (!strcmp(k, "shape")) {
      g_string_append(o, "<dgm:shape xmlns:r=\"" SM_NS_R "\"");
      GString *adj = g_string_new(NULL);
      if (strcmp(w[1], "-")) g_string_append_printf(o, " type=\"%s\"", w[1]);
      g_string_append(o, " r:blip=\"\"");
      for (int a = 2; a < n; a++) {
        if (g_str_has_prefix(w[a], "rot=")) g_string_append_printf(o, " rot=\"%s\"", w[a] + 4);
        else if (g_str_has_prefix(w[a], "z=")) g_string_append_printf(o, " zOrderOff=\"%s\"", w[a] + 2);
        else if (!strcmp(w[a], "hide")) g_string_append(o, " hideGeom=\"1\"");
        else if (w[a][0] == 'a') g_string_append_printf(adj, "<dgm:adj idx=\"%c\" val=\"%s\"/>", w[a][1], w[a] + 3);
      }
      g_string_append_printf(o, "><dgm:adjLst>%s</dgm:adjLst></dgm:shape>", adj->str);
      g_string_free(adj, TRUE);
    } else if (!strcmp(k, "of")) {
      g_string_append(o, "<dgm:presOf");
      axis(o, w[1], w[2]);
      g_string_append(o, "/>");
    } else if (!strcmp(k, "vars")) {
      g_string_append(o, "<dgm:varLst>");
      for (int a = 1; a < n; a++) {
        char *e = strchr(w[a], '=');
        if (e) g_string_append_printf(o, "<dgm:%.*s val=\"%s\"/>", (int)(e - w[a]), w[a], e + 1); else g_string_append_printf(o, "<dgm:%s/>", w[a]);
      }
      g_string_append(o, "</dgm:varLst>");
    } else if (!strcmp(k, "c")) constr(o, w, n);
    else if (!strcmp(k, "marg")) {
      for (int a = 0; a < 4; a++) g_string_append_printf(o, "<dgm:constr type=\"%cMarg\" refType=\"primFontSz\" fact=\"%s\"/>", "ltrb"[a], w[1]);
    } else if (!strcmp(k, "fit")) g_string_append(o, "<dgm:rule type=\"primFontSz\" val=\"5\" fact=\"NaN\" max=\"NaN\"/>");
    else if (!strcmp(k, "rule")) {
      const char *v = w[2], *e = strchr(v, '=');
      g_string_append(o, "<dgm:rule");
      side(o, w[1], FALSE);
      g_string_append_printf(o, " val=\"%s\" fact=\"%s\" max=\"NaN\"/>", e ? "NaN" : !strcmp(v, "inf") ? "INF" : v, e ? e + 1 : "NaN");
    }
    g_strfreev(w);
  }
  g_string_append(o, close[open]);
}

static const char blocks[] =
  "node diagram\n"
  " vars dir resizeHandles=exact\n"
  " alg snake grDir=tL|tR flowDir=row contDir=sameDir off=ctr\n"
  " shape -\n"
  " c w@node = w\n"
  " c h@node = w@node*0.6\n"
  " c w@sibTrans = w@node*0.1\n"
  " c sp = w@sibTrans\n"
  " c primFontSz@node == 65\n"
  " each ch node\n"
  "  node node\n"
  "   vars bulletEnabled=1\n"
  "   alg tx\n"
  "   shape rect\n"
  "   of desOrSelf node\n"
  "   marg 0.3\n"
  "   fit\n"
  "  gap sibTrans\n";

static const char bullets[] =
  "node linear\n"
  " vars dir animLvl=lvl resizeHandles=exact\n"
  " alg lin linDir=fromT vertAlign=mid\n"
  " shape -\n"
  " c w@parentText = w\n"
  " c h@parentText = primFontSz@parentText*0.52\n"
  " c w@childText = w\n"
  " c h@childText = primFontSz@parentText*0.46\n"
  " c h@parentText ==\n"
  " c primFontSz@parentText == 65\n"
  " c primFontSz@childText = primFontSz@parentText\n"
  " c h@spacer = primFontSz@parentText*0.08\n"
  " rule primFontSz@parentText 5\n"
  " each ch node\n"
  "  node parentText style=node1\n"
  "   vars chMax=0 bulletEnabled=1\n"
  "   alg tx parTxLTRAlign=l parTxRTLAlign=r\n"
  "   shape roundRect\n"
  "   of self node\n"
  "   c tMarg = primFontSz*0.3\n"
  "   c bMarg = primFontSz*0.3\n"
  "   c lMarg = primFontSz*0.3\n"
  "   c rMarg = primFontSz*0.3\n"
  "   rule h inf\n"
  "  if cnt ch node gte 1\n"
  "   node childText style=revTx\n"
  "    vars bulletEnabled=1\n"
  "    alg tx stBulletLvl=1 lnSpAfChP=20\n"
  "    shape rect\n"
  "    of des node\n"
  "    c secFontSz = 65\n"
  "    c primFontSz = secFontSz\n"
  "    c lMarg = w*0.09\n"
  "    c rMarg = primFontSz*0.4\n"
  "    c tMarg = primFontSz*0.1\n"
  "    c bMarg = primFontSz*0.1\n"
  "    rule h inf\n"
  "  else\n"
  "   if cnt followSib node gte 1\n"
  "    gap spacer\n";

static const char columns[] =
  "node columns\n"
  " vars dir animLvl=lvl resizeHandles=exact\n"
  " alg lin linDir=fromL|fromR nodeVertAlign=t\n"
  " shape -\n"
  " c h@column = h\n"
  " c w@column = w\n"
  " c w@space = w@column*0.14\n"
  " c h@*head ==\n"
  " c h@*body ==\n"
  " c primFontSz@*head = 65\n"
  " c secFontSz@*body == primFontSz@*head\n"
  " c h@*head = primFontSz@*head*0.8\n"
  " c h@*body = primFontSz@*head*1.22\n"
  " rule w@column 0\n"
  " rule primFontSz@*head 5\n"
  " each ch node\n"
  "  node column\n"
  "   alg composite\n"
  "   shape -\n"
  "   c l@head =\n"
  "   c w@head = w\n"
  "   c t@head =\n"
  "   c l@body =\n"
  "   c w@body = w@head\n"
  "   c t@body = h@head\n"
  "   rule h inf\n"
  "   node head style=alignNode1\n"
  "    vars chMax=0 chPref=0 bulletEnabled=1\n"
  "    alg tx\n"
  "    shape rect\n"
  "    of self node\n"
  "    c h <= w*0.4\n"
  "    c h =\n"
  "    c tMarg = primFontSz*0.32\n"
  "    c bMarg = primFontSz*0.32\n"
  "    rule h inf\n"
  "   node body style=alignAccFollowNode1\n"
  "    vars bulletEnabled=1\n"
  "    alg tx stBulletLvl=1\n"
  "    shape rect\n"
  "    of des node\n"
  "    c secFontSz = 65\n"
  "    c primFontSz = secFontSz\n"
  "    c h =\n"
  "    c lMarg = primFontSz*0.42\n"
  "    c tMarg = primFontSz*0.42\n"
  "    c bMarg = primFontSz*0.63\n"
  "    rule h inf\n"
  "  gap space\n";

static const char rows[] =
  "node rows\n"
  " vars dir animLvl=lvl resizeHandles=exact\n"
  " alg lin linDir=fromT nodeHorzAlign=l|r\n"
  " shape -\n"
  " c h@row = h\n"
  " c w@row = w\n"
  " c h@sp = h*0.05\n"
  " c primFontSz@*parentText == 65\n"
  " c secFontSz@*descendantText ==\n"
  " each ch node\n"
  "  node row\n"
  "   if maxDepth root,des all,node gt 1\n"
  "    alg lin linDir=fromL|fromR horzAlign=l|r\n"
  "   else\n"
  "    alg lin linDir=fromL|fromR\n"
  "   shape -\n"
  "   c w@parentText = w*0.36\n"
  "   c w@descendantText = w*0.64\n"
  "   c h@parentText = h\n"
  "   c h@descendantText = h@parentText*0.8\n"
  "   node parentText\n"
  "    vars chMax=1 bulletEnabled=1\n"
  "    alg tx\n"
  "    shape roundRect z=3\n"
  "    of self node\n"
  "    c tMarg = primFontSz*0.15\n"
  "    c bMarg = primFontSz*0.15\n"
  "    c lMarg = primFontSz*0.3\n"
  "    c rMarg = primFontSz*0.3\n"
  "    fit\n"
  "   if cnt ch node gte 1\n"
  "    node descendantText style=alignAccFollowNode1\n"
  "     vars bulletEnabled=1\n"
  "     alg tx stBulletLvl=1 txAnchorVertCh=mid\n"
  "     if var dir norm\n"
  "      shape round2SameRect rot=90\n"
  "     else\n"
  "      shape round2SameRect rot=-90\n"
  "     of des node\n"
  "     c secFontSz = 65\n"
  "     c primFontSz = secFontSz\n"
  "     c lMarg = secFontSz*0.3\n"
  "     c rMarg = secFontSz*0.3\n"
  "     c tMarg = secFontSz*0.15\n"
  "     c bMarg = secFontSz*0.15\n"
  "     rule secFontSz 5\n"
  "  gap sp\n";

#define ARROW(d) \
  d "each followSib sibTrans cnt=1\n" \
  d " node sibTrans\n" \
  d "  alg conn begPts=auto endPts=auto\n" \
  d "  shape conn\n" \
  d "  of self sibTrans\n" \
  d "  c h = w*0.62\n" \
  d "  c connDist\n" \
  d "  c begPad = connDist*0.25\n" \
  d "  c endPad = connDist*0.22\n" \
  d "  node connectorText\n" \
  d "   alg tx autoTxRot=grav\n" \
  d "   shape conn hide\n" \
  d "   of self sibTrans\n" \
  d "   c lMarg\n" \
  d "   c rMarg\n" \
  d "   c tMarg\n" \
  d "   c bMarg\n" \
  d "   fit\n"

#define STEP(d) \
  d "node node\n" \
  d " vars bulletEnabled=1\n" \
  d " alg tx\n" \
  d " shape roundRect a1=0.1\n" \
  d " of desOrSelf node\n" \
  d " c h = w*0.6\n" \
  d " marg 0.3\n" \
  d " rule primFontSz 18\n" \
  d " rule h fact=1.5\n" \
  d " rule primFontSz 5\n" \
  d " rule h inf\n"

#define TIES \
  " c primFontSz@/node == 65\n" \
  " c primFontSz@*connectorText == 55\n" \
  " c primFontSz@*connectorText <= primFontSz@/node*0.8\n"

static const char process[] =
  "node process\n"
  " vars dir resizeHandles=exact\n"
  " alg lin linDir=fromL|fromR\n"
  " shape -\n"
  " c w@/node = w\n"
  " c h@/node ==\n"
  " c w@/sibTrans == w@/node*0.4\n"
  " c h@/sibTrans ==\n"
  TIES
  " each ch node\n"
  STEP("  ")
  ARROW("  ");

static const char steps[] =
  "node steps\n"
  " vars resizeHandles=exact\n"
  " alg lin linDir=fromT\n"
  " shape -\n"
  " c h@/node = h\n"
  " c h@/sibTrans = h@/node*0.5\n"
  " c w@/node ==\n"
  TIES
  " each ch node\n"
  "  node node\n"
  "   vars bulletEnabled=1\n"
  "   alg tx\n"
  "   shape roundRect a1=0.1\n"
  "   of desOrSelf node\n"
  "   c w = h*3.5\n"
  "   marg 0.3\n"
  "   fit\n"
  "  each followSib sibTrans cnt=1\n"
  "   node sibTrans\n"
  "    alg conn begPts=auto endPts=auto\n"
  "    shape conn\n"
  "    of self sibTrans\n"
  "    c w = h*0.9\n"
  "    c connDist\n"
  "    c begPad = connDist*0.1\n"
  "    c endPad = connDist*0.1\n"
  "    node connectorText\n"
  "     alg tx autoTxRot=upr\n"
  "     shape conn hide\n"
  "     of self sibTrans\n"
  "     marg 0\n"
  "     fit\n";

static const char snake[] =
  "node snake\n"
  " vars dir resizeHandles=exact\n"
  " alg snake grDir=tL|tR flowDir=row contDir=revDir bkpt=endCnv\n"
  " shape -\n"
  " c w@/node = w\n"
  " c w@/sibTrans == w@/node*0.4\n"
  " c sp = w@/node*0.4\n"
  TIES
  " each ch node\n"
  "  node node\n"
  "   vars bulletEnabled=1\n"
  "   alg tx\n"
  "   shape roundRect a1=0.1\n"
  "   of desOrSelf node\n"
  "   c h = w*0.6\n"
  "   marg 0.3\n"
  "   fit\n"
  ARROW("  ");

static const char chevrons[] =
  "node chevrons\n"
  " vars dir animLvl=lvl resizeHandles=exact\n"
  " alg lin linDir=fromL|fromR nodeVertAlign=t\n"
  " shape -\n"
  " c w@step = w\n"
  " c h@step = h\n"
  " c w@/sibTrans = w@step*-0.1\n"
  " c primFontSz@*head == 65\n"
  " c secFontSz@*body == 65\n"
  " c primFontSz@*body <= primFontSz@*head\n"
  " each ch node\n"
  "  node step\n"
  "   alg composite vertAlign=mid\n"
  "   shape -\n"
  "   c w@head = w\n"
  "   c h@head = w*0.4\n"
  "   c t@head =\n"
  "   c l@head =\n"
  "   c w@body = w*0.8\n"
  "   c l@body =\n"
  "   c t@body = h@head*1.15\n"
  "   c h@body = w*0.8\n"
  "   node head\n"
  "    vars chMax=0 chPref=0 bulletEnabled=1\n"
  "    alg tx\n"
  "    if var dir norm\n"
  "     if pos self node equ 1\n"
  "      shape homePlate\n"
  "     else\n"
  "      shape chevron\n"
  "    else\n"
  "     shape chevron rot=180\n"
  "    of self node\n"
  "    c tMarg = primFontSz*0.1\n"
  "    c bMarg = primFontSz*0.1\n"
  "    c lMarg = primFontSz*0.3\n"
  "    c rMarg = primFontSz*0.1\n"
  "    fit\n"
  "   if cnt ch node gte 1\n"
  "    node body style=revTx\n"
  "     vars bulletEnabled=1\n"
  "     alg tx stBulletLvl=1\n"
  "     shape rect\n"
  "     of des node\n"
  "     c secFontSz = 65\n"
  "     c primFontSz = secFontSz\n"
  "     marg 0.1\n"
  "     rule secFontSz 5\n"
  "  gap space\n";

static const char arrow[] =
  "node onArrow\n"
  " vars dir resizeHandles=exact\n"
  " alg composite\n"
  " shape -\n"
  " c w@arrow = w*0.85\n"
  " c h@arrow = h\n"
  " c ctrX@arrow = w*0.5\n"
  " c ctrY@arrow = h*0.5\n"
  " c w@line = w\n"
  " c h@line = h*0.4\n"
  " c ctrX@line = w*0.5\n"
  " c ctrY@line = h*0.5\n"
  " node arrow style=bgShp\n"
  "  alg sp\n"
  "  if var dir norm\n"
  "   shape rightArrow\n"
  "  else\n"
  "   shape leftArrow\n"
  " node line\n"
  "  alg lin linDir=fromL|fromR\n"
  "  shape -\n"
  "  c w@step = w\n"
  "  c h@step = h\n"
  "  c w@space = w@step*0.08\n"
  "  c primFontSz@step == 65\n"
  "  each ch node\n"
  "   node step style=node1\n"
  "    vars bulletEnabled=1\n"
  "    alg tx\n"
  "    shape roundRect\n"
  "    of desOrSelf node\n"
  "    marg 0.3\n"
  "    fit\n"
  "   gap space\n";

#define SIDE(n, edge, other, anchor) \
  "    node event" n "\n" \
  "     alg composite\n" \
  "     shape -\n" \
  "     c w@text = w\n" \
  "     c h@text = h*0.38\n" \
  "     c " edge "@text =" other "\n" \
  "     c l@text =\n" \
  "     c h@dot = h*0.1\n" \
  "     c h@dot <= w*0.5\n" \
  "     c w@dot == h@dot\n" \
  "     c ctrX@dot = w*0.5\n" \
  "     c ctrY@dot = h*0.5\n" \
  "     c w@whole = w\n" \
  "     c h@whole = h\n" \
  "     node whole\n" \
  "      alg sp\n" \
  "      shape -\n" \
  "     node text style=revTx\n" \
  "      vars bulletEnabled=1\n" \
  "      alg tx txAnchorVert=" anchor " txAnchorVertCh=" anchor " txAnchorHorzCh=ctr\n" \
  "      shape rect\n" \
  "      of desOrSelf node\n" \
  "      marg 0.2\n" \
  "      fit\n" \
  "     node dot\n" \
  "      alg sp\n" \
  "      shape ellipse\n"
static const char timeline[] =
  "node timeline\n"
  " vars dir resizeHandles=exact\n"
  " alg composite\n"
  " shape -\n"
  " c w@arrow = w\n"
  " c h@arrow = h*0.4\n"
  " c h@arrow <= w*0.18\n"
  " c ctrY@arrow = h*0.5\n"
  " c l@arrow =\n"
  " c w@events = w*0.9\n"
  " c h@events = h\n"
  " c t@events =\n"
  " if var dir norm\n"
  "  c l@events =\n"
  " else\n"
  "  c r@events = w\n"
  " node arrow style=bgShp\n"
  "  alg sp\n"
  "  if var dir norm\n"
  "   shape notchedRightArrow\n"
  "  else\n"
  "   shape notchedRightArrow rot=180\n"
  " node events\n"
  "  alg lin linDir=fromL|fromR\n"
  "  shape -\n"
  "  c w@eventA = w\n"
  "  c h@eventA = h\n"
  "  c w@eventB = w\n"
  "  c h@eventB = h\n"
  "  c w@space = w*0.05\n"
  "  c primFontSz@*/node == 65\n"
  "  each ch node\n"
  "   if posOdd self node equ 1\n"
  SIDE("A", "t", "", "b")
  "   else\n"
  SIDE("B", "b", " h", "t")
  "   gap space\n";

static const char cycle[] =
  "node cycle\n"
  " vars dir resizeHandles=exact\n"
  " if cnt ch node gt 2\n"
  "  alg cycle stAng=0 spanAng=360|-360\n"
  " else\n"
  "  alg cycle stAng=-90|90 spanAng=360|-360\n"
  " shape -\n"
  " c w@/node = w\n"
  " c w@/sibTrans == w@/node*0.25\n"
  " c sibSp = w@/node*0.5\n"
  TIES
  " each ch node\n"
  "  node node\n"
  "   vars bulletEnabled=1\n"
  "   alg tx txAnchorVertCh=mid\n"
  "   shape ellipse\n"
  "   of desOrSelf node\n"
  "   c h = w\n"
  "   marg 0.1\n"
  "   fit\n"
  "  if cnt par,ch doc,node gt 1\n"
  "   each followSib sibTrans cnt=1 last=0\n"
  "    node sibTrans\n"
  "     if cnt par,ch doc,node lt 3\n"
  "      alg conn begPts=radial endPts=radial\n"
  "     else\n"
  "      alg conn begPts=auto endPts=auto\n"
  "     shape conn\n"
  "     of self sibTrans\n"
  "     c h = w*1.35\n"
  "     c connDist\n"
  "     c w@ = connDist*0.45\n"
  "     c h@ = h\n"
  "     node connectorText\n"
  "      alg tx autoTxRot=grav\n"
  "      shape conn hide\n"
  "      of self sibTrans\n"
  "      c lMarg\n"
  "      c rMarg\n"
  "      c tMarg\n"
  "      c bMarg\n"
  "      fit\n";

static const char radial[] =
  "node radial\n"
  " vars chMax=1 chPref=1 dir resizeHandles=exact\n"
  " alg cycle stAng=0 spanAng=360|-360 ctrShpMap=fNode\n"
  " shape -\n"
  " c w@centre = w\n"
  " c w@/node == w@centre\n"
  " c w@/parTrans = w@centre*0.2\n"
  " c sp = w@centre*0.18\n"
  " c sibSp = w@centre*0.1\n"
  " c primFontSz@centre = 65\n"
  " c primFontSz@satellite == 65\n"
  " c primFontSz@satellite <= primFontSz@centre\n"
  " each ch node cnt=1\n"
  "  node centre style=node0\n"
  "   alg tx\n"
  "   shape ellipse\n"
  "   of self node\n"
  "   c h = w\n"
  "   marg 0.1\n"
  "   fit\n"
  "  each ch node\n"
  "   each precedSib parTrans st=-1 cnt=1\n"
  "    node spoke\n"
  "     alg conn dim=1D begPts=auto endPts=auto begSty=noArr endSty=noArr\n"
  "     shape conn z=-999\n"
  "     of self parTrans\n"
  "     c connDist\n"
  "     c begPad\n"
  "     c endPad\n"
  "   node satellite\n"
  "    vars bulletEnabled=1\n"
  "    alg tx txAnchorVertCh=mid\n"
  "    shape ellipse\n"
  "    of desOrSelf node\n"
  "    c h = w\n"
  "    marg 0.1\n"
  "    fit\n";

#define BOX(name, style, in) \
  in "node " name " \n" \
  in " alg composite\n" \
  in " shape -\n" \
  in " of self node\n" \
  in " c l@rootText =\n" \
  in " c t@rootText =\n" \
  in " c w@rootText = w\n" \
  in " c h@rootText = h\n" \
  in " if var hierBranch l\n" \
  in "  c r@rootConnector = w\n" \
  in "  c t@rootConnector =\n" \
  in "  c w@rootConnector = w*0.2\n" \
  in "  c h@rootConnector = h\n" \
  in " else\n" \
  in "  c l@rootConnector =\n" \
  in "  c t@rootConnector =\n" \
  in "  c w@rootConnector = w*0.2\n" \
  in "  c h@rootConnector = h\n" \
  in " node rootText" style "\n" \
  in "  vars chPref=3\n" \
  in "  alg tx\n" \
  in "  shape rect\n" \
  in "  of self node\n" \
  in "  c primFontSz = 65\n" \
  in "  marg 0.05\n" \
  in "  fit\n" \
  in " node rootConnector move=rootText\n" \
  in "  alg sp\n" \
  in "  shape rect hide\n" \
  in "  of self node\n"

#define ROOT(in, small) \
  in "if var hierBranch l\n" \
  in " alg hierRoot hierAlign=tR\n" \
  in "if var hierBranch r\n" \
  in " alg hierRoot hierAlign=tL\n" \
  in "if var hierBranch init\n" \
  small \
  in "else\n" \
  in " alg hierRoot\n"
#define OFFSET(in) \
  in "if cnt ch asst gte 1\n" \
  in " c alignOff = 0.65\n" \
  in "else\n" \
  in " c alignOff = 0.25\n"

#define KIDS(in, small) \
  in "if var hierBranch l\n" \
  in " alg hierChild chAlign=r linDir=fromT\n" \
  in "if var hierBranch r\n" \
  in " alg hierChild chAlign=l linDir=fromT\n" \
  in "if var hierBranch hang\n" \
  in " alg hierChild chAlign=l linDir=fromL|fromR secChAlign=t secLinDir=fromT\n" \
  in "if var hierBranch init\n" \
  small \
  in "else\n" \
  in " alg hierChild linDir=fromL|fromR\n"

#define LINE(in, ends) \
  in "node line\n" \
  in " alg conn connRout=bend dim=1D endSty=noArr begPts=bCtr " ends "\n" \
  in " shape conn z=-99999\n" \
  in " of self parTrans\n" \
  in " c begPad\n" \
  in " c endPad\n"
#define TO_TOP "endPts=tCtr bendPt=end"
#define TO_SIDE "endPts=midL_midR srcNode=rootConnector"
#define FROM_MIDDLE "endPts=midL_midR"

static const char orgchart[] =
  "node hierChild1\n"
  " vars orgChart=1 chPref=1 dir animOne=branch animLvl=lvl resizeHandles=rel\n"
  " alg hierChild linDir=fromL|fromR\n"
  " shape -\n"
  " c w@*rootComposite = w*10\n"
  " c h@*rootComposite = w@*rootComposite*0.5\n"
  " c primFontSz@*/node ==\n"
  " c sp@*hierRoot1 = w@*rootComposite*0.21\n"
  " c sp@*hierRoot2 = w@*rootComposite*0.21\n"
  " c bendDist@*/parTrans = w@*rootComposite*0.105\n"
  " c sibSp = w@*rootComposite*0.21\n"
  " c sibSp@*hierChild2 = w@*rootComposite*0.21\n"
  " c sibSp@*hierChild3 = w@*rootComposite*0.21\n"
  " c secSibSp = w@*rootComposite*0.21\n"
  " c secSibSp@*hierChild2 = w@*rootComposite*0.21\n"
  " c secSibSp@*hierChild3 = w@*rootComposite*0.21\n"
  " each ch node\n"
  "  node hierRoot1\n"
  "   vars hierBranch=init\n"
  ROOT("   ", "    alg hierRoot\n")
  "   shape -\n"
  OFFSET("   ")
  BOX("rootComposite", " style=node0", "   ")
  "   node hierChild2\n"
  KIDS("    ", "     alg hierChild linDir=fromL|fromR\n")
  "    shape -\n"
  "    each ch nonAsst name=kids\n"
  "     each precedSib parTrans st=-1 cnt=1\n"
  "      if var hierBranch std\n"
  LINE("       ", TO_TOP)
  "      if var hierBranch init\n"
  "       if depth self parTrans lte 2\n"
  LINE("        ", TO_TOP)
  "       else\n"
  "        if maxDepth par,des node,node lte 1\n"
  "         if cnt par,ch node,asst gte 1\n"
  LINE("          ", FROM_MIDDLE)
  "         else\n"
  LINE("          ", TO_SIDE)
  "        else\n"
  LINE("         ", TO_TOP)
  "      else\n"
  LINE("       ", TO_SIDE)
  "     node hierRoot2\n"
  "      vars hierBranch=init\n"
  ROOT("      ", "       if maxDepth des node lte 1\n        alg hierRoot hierAlign=tL\n       else\n        alg hierRoot\n")
  "      shape -\n"
  OFFSET("      ")
  BOX("rootComposite", "", "      ")
  "      node hierChild2\n"
  KIDS("       ", "        if maxDepth des node lte 1\n         alg hierChild chAlign=l linDir=fromT\n        else\n         alg hierChild linDir=fromL|fromR\n")
  "       shape -\n"
  "       each ref=kids\n"
  "      node hierChild3\n"
  "       alg hierChild chAlign=l linDir=fromL|fromR secChAlign=t secLinDir=fromT\n"
  "       shape -\n"
  "       each ref=helpers\n"
  "   node hierChild3\n"
  "    alg hierChild chAlign=l linDir=fromL|fromR secChAlign=t secLinDir=fromT\n"
  "    shape -\n"
  "    each ch asst name=helpers\n"
  "     each precedSib parTrans st=-1 cnt=1\n"
  LINE("      ", FROM_MIDDLE)
  "     node hierRoot2\n"
  "      vars hierBranch=init\n"
  ROOT("      ", "       if maxDepth des node lte 1\n        alg hierRoot hierAlign=tL\n       else\n        alg hierRoot\n")
  "      shape -\n"
  OFFSET("      ")
  BOX("rootComposite", "", "      ")
  "      node hierChild2\n"
  KIDS("       ", "        if maxDepth des node lte 1\n         alg hierChild chAlign=l linDir=fromT\n        else\n         alg hierChild linDir=fromL|fromR\n")
  "       shape -\n"
  "       each ref=kids\n"
  "      node hierChild3\n"
  "       alg hierChild chAlign=l linDir=fromL|fromR secChAlign=t secLinDir=fromT\n"
  "       shape -\n"
  "       each ref=helpers\n";

static const char tree[] =
  "node tree\n"
  " vars chPref=1 dir animOne=branch animLvl=lvl resizeHandles=exact\n"
  " alg hierChild linDir=fromT chAlign=l|r\n"
  " shape -\n"
  " c h@*/node = h\n"
  " c w@*/node = h@*/node*2\n"
  " c sibSp = h@*/node*0.15\n"
  " c sibSp@*children = h@*/node*0.15\n"
  " c sp@*root = w@*/node*0.25\n"
  " c primFontSz@*/node == 65\n"
  " each ch node\n"
  "  node root\n"
  "   alg hierRoot hierAlign=lCtrCh|rCtrCh\n"
  "   shape -\n"
  "   node text style=node0\n"
  "    vars chPref=3\n"
  "    alg tx\n"
  "    shape roundRect a1=0.1\n"
  "    of self node\n"
  "    marg 0.1\n"
  "    fit\n"
  "   node children\n"
  "    alg hierChild linDir=fromT chAlign=l|r\n"
  "    shape -\n"
  "    each ch node name=branches\n"
  "     each precedSib parTrans st=-1 cnt=1\n"
  "      node line\n"
  "       alg conn connRout=bend dim=1D begPts=midR|midL endPts=midL|midR endSty=noArr\n"
  "       shape conn z=-999\n"
  "       of self parTrans\n"
  "       c begPad\n"
  "       c endPad\n"
  "     node root\n"
  "      alg hierRoot hierAlign=lCtrCh|rCtrCh\n"
  "      shape -\n"
  "      node text\n"
  "       vars chPref=3\n"
  "       alg tx\n"
  "       shape roundRect a1=0.1\n"
  "       of self node\n"
  "       marg 0.1\n"
  "       fit\n"
  "      node children\n"
  "       alg hierChild linDir=fromT chAlign=l|r\n"
  "       shape -\n"
  "       each ref=branches\n";

static const char tiers[] =
  "node tiers\n"
  " vars chPref=1 dir animOne=branch animLvl=lvl resizeHandles=rel\n"
  " alg lin linDir=fromL|fromR nodeVertAlign=t\n"
  " shape -\n"
  " c w@*column = w\n"
  " c w@*under = w\n"
  " c w@*text = w\n"
  " c h@*/node ==\n"
  " c h@*text = h\n"
  " c w@*space = w*0.06\n"
  " c h@*step = w*0.04\n"
  " c primFontSz@*text == 65\n"
  " each ch node name=columns\n"
  "  node column\n"
  "   alg lin linDir=fromT\n"
  "   shape -\n"
  "   c w@text >= w@under\n"
  "   node text\n"
  "    vars chPref=3\n"
  "    alg tx\n"
  "    shape roundRect a1=0.1\n"
  "    of self node\n"
  "    marg 0.3\n"
  "    fit\n"
  "   if cnt des node gt 0\n"
  "    node step\n"
  "     alg sp\n"
  "     shape -\n"
  "    node under\n"
  "     alg lin linDir=fromL|fromR nodeVertAlign=t\n"
  "     shape -\n"
  "     rule w inf\n"
  "     each ref=columns\n"
  "  gap space\n";

static const char matrix[] =
  "node matrix\n"
  " vars chMax=1 dir resizeHandles=exact\n"
  " alg composite\n"
  " shape -\n"
  " c w@tile1 = w*0.5\n"
  " c h@tile1 = h*0.5\n"
  " c l@tile1 =\n"
  " c t@tile1 =\n"
  " c w@tile2 = w*0.5\n"
  " c h@tile2 = h*0.5\n"
  " c r@tile2 = w\n"
  " c t@tile2 =\n"
  " c w@tile3 = w*0.5\n"
  " c h@tile3 = h*0.5\n"
  " c l@tile3 =\n"
  " c b@tile3 = h\n"
  " c w@tile4 = w*0.5\n"
  " c h@tile4 = h*0.5\n"
  " c r@tile4 = w\n"
  " c b@tile4 = h\n"
  " c w@title = w*0.28\n"
  " c h@title = h*0.2\n"
  " c ctrX@title = w*0.5\n"
  " c ctrY@title = h*0.5\n"
  " c primFontSz/node == 65\n"
  " c primFontSz@tile1 == 65\n"
  " c primFontSz@tile2 == primFontSz@tile1\n"
  " c primFontSz@tile3 == primFontSz@tile1\n"
  " c primFontSz@tile4 == primFontSz@tile1\n"
#define TILE(n, rot) \
  " each ch,ch node,node st=1," n " cnt=1,1\n" \
  "  node tile" n "\n" \
  "   vars bulletEnabled=1\n" \
  "   alg tx\n" \
  "   shape round1Rect rot=" rot "\n" \
  "   of desOrSelf node\n" \
  "   marg 0.7\n" \
  "   fit\n"
  TILE("1", "270") TILE("2", "0") TILE("3", "180") TILE("4", "90")
  " each ch node cnt=1\n"
  "  node title style=fgShp\n"
  "   vars chMax=0 chPref=0\n"
  "   alg tx\n"
  "   shape roundRect\n"
  "   of self node\n"
  "   c primFontSz = 65\n"
  "   marg 0.2\n"
  "   fit\n";

#define PYRAMID(dir, tip, anchor) \
  "node pyramid\n" \
  " vars dir animLvl=lvl resizeHandles=exact\n" \
  " alg pyra linDir=" dir " txDir=fromT pyraAcctPos=aft|bef pyraAcctTxMar=step pyraAcctBkgdNode=notes pyraAcctTxNode=notesTx pyraLvlNode=level\n" \
  " shape -\n" \
  " if maxDepth root,des all,node gte 2\n" \
  "  c primFontSz@*levelTx ==\n" \
  "  c secFontSz@*notesTx ==\n" \
  "  c pyraAcctRatio = 0.4\n" \
  " else\n" \
  "  c primFontSz@*levelTx ==\n" \
  "  c pyraAcctRatio =\n" \
  " each ch node\n" \
  "  node tier\n" \
  "   alg composite horzAlign=none\n" \
  "   shape -\n" \
  "   if cnt ch node gte 1\n" \
  "    node notes style=alignAcc1\n" \
  "     alg sp\n" \
  "     shape nonIsoscelesTrapezoid\n" \
  "     of des node\n" \
  "    node notesTx style=alignAcc1\n" \
  "     vars bulletEnabled=1\n" \
  "     alg tx stBulletLvl=1 txAnchorVertCh=mid\n" \
  "     shape nonIsoscelesTrapezoid hide\n" \
  "     of des node\n" \
  "     c secFontSz = 65\n" \
  "     c primFontSz = secFontSz\n" \
  "     marg 0.3\n" \
  "     rule secFontSz 5\n" \
  "   node level\n" \
  "    vars chMax=1 bulletEnabled=1\n" \
  "    alg sp\n" \
  "    shape trapezoid\n" \
  "    of self node\n" \
  "    c h = 500\n" \
  "    c w = 1\n" \
  "   node levelTx style=revTx\n" \
  "    vars chMax=1 bulletEnabled=1\n" \
  "    if " tip " self node equ 1\n" \
  "     alg tx txAnchorVert=" anchor "\n" \
  "    else\n" \
  "     alg tx\n" \
  "    shape rect hide\n" \
  "    of self node\n" \
  "    c primFontSz = 65\n" \
  "    c tMarg = primFontSz*0.1\n" \
  "    c bMarg = primFontSz*0.1\n" \
  "    if " tip " self node equ 1\n" \
  "     c lMarg = w*0.6\n" \
  "     c rMarg = w*0.6\n" \
  "    else\n" \
  "     c lMarg = primFontSz*0.4\n" \
  "     c rMarg = primFontSz*0.4\n" \
  "    fit\n"
static const char pyramid[] = PYRAMID("fromB", "pos", "b"), funnel[] = PYRAMID("fromT", "revPos", "t");

static void put_num(GString *o, double v) {
  char b[G_ASCII_DTOSTR_BUF_SIZE];
  g_string_append(o, g_ascii_formatd(b, sizeof b, "%.4f", v));
}

static void put_c(GString *o, const char *type, const char *name, int n, const char *ref, double v) {
  g_string_append_printf(o, "  c %s@%s%d = %s*", type, name, n, ref);
  put_num(o, v);
  g_string_append_c(o, '\n');
}

#define CIRCLES 7
static char *venn(void) {
  GString *o = g_string_new("node venn\n vars chMax=7 dir resizeHandles=exact\n");
  for (int pass = 0; pass < 2; pass++) {
    for (int n = 1; n <= CIRCLES; n++) {
      if (n < CIRCLES) g_string_append_printf(o, " if cnt ch node equ %d\n", n); else g_string_append(o, " else\n");
      double d = n == 1 ? 1 : n == 2 ? 0.58 : n == 3 ? 0.58 : n == 4 ? 0.5 : n == 5 ? 0.46 : 0.42;
      double r = n == 1 ? 0 : (1 - d) / 2;
      if (!pass) { g_string_append(o, n == 2 ? "  alg composite ar=1.7241\n" : "  alg composite ar=1\n"); continue; }
      for (int i = 0; i < n; i++) {
        double a = 2 * G_PI * i / n - (n == 2 ? G_PI / 2 : 0), cx = 0.5 + r * sin(a), cy = 0.5 - r * cos(a), t = n == 1 ? 0 : r + d * (n == 2 ? 0.12 : 0.16), w = d * (n == 1 ? 0.7 : n == 2 ? 0.56 : n == 3 ? 0.62 : 0.56), hh = d * (n == 1 ? 0.7 : n == 2 ? 0.7 : 0.4);
        if (n == 2) { cy = 0.5; }
        put_c(o, "w", "circle", i + 1, "w", d);
        g_string_append_printf(o, "  c h@circle%d = w@circle%d\n", i + 1, i + 1);
        put_c(o, "ctrX", "circle", i + 1, "w", cx);
        put_c(o, "ctrY", "circle", i + 1, "h", cy);
        put_c(o, "w", "text", i + 1, "w", w);
        put_c(o, "h", "text", i + 1, "w", hh);
        put_c(o, "ctrX", "text", i + 1, "w", n == 2 ? 0.5 + t * sin(a) : 0.5 + t * sin(a));
        put_c(o, "ctrY", "text", i + 1, "h", n == 2 ? 0.5 : 0.5 - t * cos(a));
      }
      g_string_append(o, "  c primFontSz@/node == 65\n");
    }
  }
  g_string_append(o, " shape -\n");
  for (int i = 1; i <= CIRCLES; i++)
    g_string_append_printf(o, " each ch node st=%d cnt=1\n  node circle%d style=vennNode1\n   alg sp\n   shape ellipse\n   of desOrSelf node\n  node text%d style=vennNode1\n   vars chMax=0 chPref=0 bulletEnabled=1\n   alg tx\n"
                              "   shape rect hide\n   of desOrSelf node\n   marg 0\n   fit\n", i, i, i);
  return g_string_free(o, FALSE);
}

static char *nested(void) {
  GString *o = g_string_new("node nested\n vars chMax=7 resizeHandles=exact\n alg composite ar=1\n shape -\n");
  for (int n = 1; n <= CIRCLES; n++) {
    if (n < CIRCLES) g_string_append_printf(o, " if cnt ch node equ %d\n", n); else g_string_append(o, " else\n");
    double least = n == 1 ? 1 : n == 2 ? 0.6 : 0.4, step = n > 1 ? (1 - least) / (n - 1) : 0;
    for (int i = 0; i < n; i++) {
      double d = 1 - step * i, free_h = i == n - 1 ? d * 0.6 : step * 0.8, top = i == n - 1 ? 1 - d * 0.8 : 1 - d + step * 0.2;
      double y = i == n - 1 ? 0.5 : (top + free_h * 0.35 - (1 - d)) / d;
      put_c(o, "w", "circle", i + 1, "w", d);
      put_c(o, "h", "circle", i + 1, "h", d);
      put_c(o, "ctrX", "circle", i + 1, "w", 0.5);
      put_c(o, "b", "circle", i + 1, "h", 1);
      put_c(o, "w", "text", i + 1, "w", MIN(0.9, 1.7 * sqrt(MAX(0.02, y * (1 - y)))) * d);
      put_c(o, "h", "text", i + 1, "h", free_h);
      put_c(o, "ctrX", "text", i + 1, "w", 0.5);
      put_c(o, "t", "text", i + 1, "h", top);
    }
    g_string_append(o, "  c primFontSz@/node == 65\n");
  }
  for (int i = 1; i <= CIRCLES; i++)
    g_string_append_printf(o, " each ch node st=%d cnt=1\n  node circle%d style=node1\n   alg sp\n   shape ellipse\n   of desOrSelf node\n  node text%d style=node1\n   vars chMax=0 chPref=0 bulletEnabled=1\n   alg tx\n"
                              "   shape rect hide\n   of desOrSelf node\n   marg 0\n   fit\n", i, i, i);
  return g_string_free(o, FALSE);
}

#define FIVE "1\n2\n3\n4\n5"
#define THREE "1\n2\n3"
#define PAIRS "1\n\ta\n\tb\n2\n\ta\n\tb\n3\n\ta\n\tb"
#define LISTS N_("Списки")
#define PROCESSES N_("Процессы")
#define CYCLES N_("Циклы")
#define TREES N_("Иерархия")
#define PARTS N_("Связи и доли")

const SmBuiltin sm_builtins[] = {
  {"blocks", N_("Блоки"), LISTS, MS "layout/default", "list", blocks, NULL, FIVE},
  {"bullets", N_("Список с заголовками"), LISTS, OWN "bullets", "list", bullets, NULL, "1\n\ta\n2\n\ta\n3\n\ta"},
  {"columns", N_("Колонки"), LISTS, OWN "columns", "list", columns, NULL, PAIRS},
  {"rows", N_("Строки"), LISTS, OWN "rows", "list", rows, NULL, PAIRS},
  {"process", N_("Процесс"), PROCESSES, MS "layout/process1", "process", process, NULL, THREE},
  {"chevrons", N_("Шевроны"), PROCESSES, OWN "chevrons", "process", chevrons, NULL, THREE},
  {"steps", N_("Шаги сверху вниз"), PROCESSES, OWN "steps", "process", steps, NULL, THREE},
  {"snake", N_("Длинный процесс"), PROCESSES, OWN "snake", "process", snake, NULL, "1\n2\n3\n4\n5\n6"},
  {"arrow", N_("Путь к цели"), PROCESSES, OWN "arrow", "process", arrow, NULL, THREE},
  {"timeline", N_("Лента времени"), PROCESSES, OWN "timeline", "process", timeline, NULL, "1\n2\n3\n4"},
  {"cycle", N_("Цикл"), CYCLES, MS "layout/cycle2", "cycle", cycle, NULL, FIVE},
  {"radial", N_("Центр и лучи"), CYCLES, OWN "radial", "cycle", radial, NULL, "0\n\t1\n\t2\n\t3\n\t4\n\t5"},
  {"orgchart", N_("Оргструктура"), TREES, OWN "orgchart", "hierarchy", orgchart, NULL, "1\n\t*a\n\t2\n\t3\n\t4"},
  {"tree", N_("Дерево"), TREES, OWN "tree", "hierarchy", tree, NULL, "1\n\t2\n\t\t3\n\t\t4\n\t5\n\t\t6"},
  {"tiers", N_("Уровни"), TREES, OWN "tiers", "hierarchy", tiers, NULL, "1\n\t2\n\t\t3\n\t\t4\n\t5\n\t\t6"},
  {"venn", N_("Пересечение"), PARTS, OWN "venn", "relationship", NULL, venn, THREE},
  {"nested", N_("Круг в круге"), PARTS, OWN "nested", "relationship", NULL, nested, THREE},
  {"matrix", N_("Матрица"), PARTS, OWN "matrix", "matrix", matrix, NULL, "0\n\t1\n\t2\n\t3\n\t4"},
  {"pyramid", N_("Пирамида"), PARTS, OWN "pyramid", "pyramid", pyramid, NULL, THREE},
  {"funnel", N_("Воронка"), PARTS, OWN "funnel", "pyramid", funnel, NULL, THREE},
};
const int sm_n_builtins = G_N_ELEMENTS(sm_builtins);

const SmBuiltin *sm_builtin(const char *key) {
  for (int i = 0; key && i < sm_n_builtins; i++) if (!g_ascii_strcasecmp(sm_builtins[i].key, key) || !strcmp(sm_builtins[i].id, key)) return &sm_builtins[i];
  return NULL;
}

#define HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
char *sm_builtin_layout(const SmBuiltin *b) {
  static const char data[] = "<dgm:dataModel><dgm:ptLst><dgm:pt modelId=\"0\" type=\"doc\"/><dgm:pt modelId=\"1\"><dgm:prSet phldr=\"1\"/></dgm:pt><dgm:pt modelId=\"2\"><dgm:prSet phldr=\"1\"/></dgm:pt>"
    "</dgm:ptLst><dgm:cxnLst><dgm:cxn modelId=\"4\" srcId=\"0\" destId=\"1\" srcOrd=\"0\" destOrd=\"0\"/><dgm:cxn modelId=\"5\" srcId=\"0\" destId=\"2\" srcOrd=\"1\" destOrd=\"0\"/></dgm:cxnLst><dgm:bg/><dgm:whole/></dgm:dataModel>";
  char *made = b->make ? b->make() : NULL, **l = g_strsplit(made ? made : b->layout, "\n", -1);
  GString *o = g_string_new(HEAD "<dgm:layoutDef xmlns:dgm=\"" SM_NS_DGM "\" xmlns:a=\"" SM_NS_A "\" uniqueId=\"");
  g_string_append_printf(o, "%s\"><dgm:title val=\"\"/><dgm:desc val=\"\"/><dgm:catLst><dgm:cat type=\"%s\" pri=\"1000\"/></dgm:catLst><dgm:sampData>%s</dgm:sampData><dgm:styleData>%s</dgm:styleData><dgm:clrData>%s</dgm:clrData>",
                         b->id, b->cat, data, data, data);
  int i = 0;
  serial = 0;
  block(o, l, &i, -1);
  g_string_append(o, "</dgm:layoutDef>");
  g_strfreev(l);
  g_free(made);
  return g_string_free(o, FALSE);
}

const SmColors sm_colors[] = {
  {MS "colors/accent1_2", "accent1", N_("Акцент 1"), 1, 1, 0},
  {MS "colors/accent2_2", "accent2", N_("Акцент 2"), 2, 2, 0},
  {MS "colors/accent3_2", "accent3", N_("Акцент 3"), 3, 3, 0},
  {MS "colors/accent4_2", "accent4", N_("Акцент 4"), 4, 4, 0},
  {MS "colors/accent5_2", "accent5", N_("Акцент 5"), 5, 5, 0},
  {MS "colors/accent6_2", "accent6", N_("Акцент 6"), 6, 6, 0},
  {OWN "colors/all", "colorful", N_("Разноцветная"), 1, 6, 0},
  {OWN "colors/warm", "colorful", N_("Переход цветов"), 2, 3, 1},
  {OWN "colors/shades", "accent1", N_("Оттенки"), 1, 1, 2},
  {OWN "colors/outline", "mainScheme", N_("Контур"), 1, 1, 3},
};
const int sm_n_colors = G_N_ELEMENTS(sm_colors);

typedef enum { K_NODE, K_VENN, K_PICTURE, K_ARROW, K_LINE, K_ACC, K_FOLLOW, K_BACK, K_FRONT, K_TEXT } Kind;
static const struct { Kind k; const char *names; } kinds[] = {
  {K_NODE, "node0 node1 lnNode1 alignNode1 node2 node3 node4 asst0 asst1 asst2 asst3 asst4"}, {K_VENN, "vennNode1"}, {K_PICTURE, "fgImgPlace1 alignImgPlace1 bgImgPlace1"},
  {K_ARROW, "sibTrans2D1 fgSibTrans2D1 bgSibTrans2D1 parChTrans2D1 parChTrans2D2 parChTrans2D3 parChTrans2D4"}, {K_LINE, "sibTrans1D1 parChTrans1D1 parChTrans1D2 parChTrans1D3 parChTrans1D4 callout"},
  {K_ACC, "fgAcc1 conFgAcc1 alignAcc1 trAlignAcc1 bgAcc1 solidFgAcc1 solidAlignAcc1 solidBgAcc1 fgAcc0 fgAcc2 fgAcc3 fgAcc4"}, {K_FOLLOW, "fgAccFollowNode1 alignAccFollowNode1 bgAccFollowNode1"},
  {K_BACK, "bgShp dkBgShp trBgShp"}, {K_FRONT, "fgShp"}, {K_TEXT, "revTx"},
};

static void one(GString *o, const char *name, const char *mod) { g_string_append_printf(o, "<a:schemeClr val=\"%s\">%s</a:schemeClr>", name, mod); }

static void accents(GString *o, const SmColors *c, const char *list, const char *mod, gboolean single) {
  gboolean many = !single && (c->from != c->to || c->look == 2);
  g_string_append_printf(o, "<dgm:%sClrLst meth=\"%s\">", list, many ? c->look ? "span" : "repeat" : "repeat");
  for (int i = c->from; i <= (many ? c->to : c->from); i++) { char n[16]; g_snprintf(n, sizeof n, "accent%d", i); one(o, n, mod); }
  if (many && c->look == 2) { char n[16]; g_snprintf(n, sizeof n, "accent%d", c->from); one(o, n, "<a:tint val=\"75000\"/>"); }
  g_string_append_printf(o, "</dgm:%sClrLst>", list);
}

static void plain(GString *o, const char *list, const char *name, const char *mod) {
  g_string_append_printf(o, "<dgm:%sClrLst meth=\"repeat\">", list);
  one(o, name, mod);
  g_string_append_printf(o, "</dgm:%sClrLst>", list);
}

char *sm_colors_xml(const SmColors *c) {
  GString *o = g_string_new(HEAD "<dgm:colorsDef xmlns:dgm=\"" SM_NS_DGM "\" xmlns:a=\"" SM_NS_A "\" uniqueId=\"");
  g_string_append_printf(o, "%s\"><dgm:title val=\"\"/><dgm:desc val=\"\"/><dgm:catLst><dgm:cat type=\"%s\" pri=\"11200\"/></dgm:catLst>", c->id, c->cat);
  gboolean outline = c->look == 3;
  for (guint k = 0; k < G_N_ELEMENTS(kinds); k++) {
    char **n = g_strsplit(kinds[k].names, " ", -1);
    for (int i = 0; n[i]; i++) {
      const char *tx = NULL;
      g_string_append_printf(o, "<dgm:styleLbl name=\"%s\">", n[i]);
      gboolean first = !strcmp(n[i], "node0") || !strcmp(n[i], "asst0");
      switch (kinds[k].k) {
        case K_NODE: case K_VENN: {
          const char *a = kinds[k].k == K_VENN ? "<a:alpha val=\"50000\"/>" : "";
          if (outline) { plain(o, "fill", "lt1", a); accents(o, c, "lin", "<a:shade val=\"80000\"/>", FALSE); tx = "dk1"; }
          else { accents(o, c, "fill", a, first); plain(o, "lin", "lt1", ""); if (kinds[k].k == K_VENN) tx = "tx1"; }
          break;
        }
        case K_PICTURE: accents(o, c, "fill", "<a:tint val=\"50000\"/>", FALSE); plain(o, "lin", "lt1", ""); tx = "lt1"; break;
        case K_ARROW: accents(o, c, "fill", "<a:tint val=\"60000\"/>", FALSE); accents(o, c, "lin", "<a:tint val=\"60000\"/>", FALSE); if (outline) tx = "dk1"; break;
        case K_LINE: accents(o, c, "fill", "", TRUE); accents(o, c, "lin", "<a:shade val=\"80000\"/>", TRUE); tx = "tx1"; break;
        case K_ACC: plain(o, "fill", "lt1", strstr(n[i], "solid") ? "" : "<a:alpha val=\"90000\"/>"); accents(o, c, "lin", "", FALSE); tx = "dk1"; break;
        case K_FOLLOW: if (outline) plain(o, "fill", "lt1", "<a:alpha val=\"90000\"/>"); else accents(o, c, "fill", "<a:alpha val=\"90000\"/><a:tint val=\"40000\"/>", FALSE);
          accents(o, c, "lin", "<a:alpha val=\"90000\"/><a:tint val=\"40000\"/>", FALSE); tx = "dk1"; break;
        case K_BACK: accents(o, c, "fill", "<a:tint val=\"40000\"/>", TRUE); accents(o, c, "lin", "", TRUE); tx = "dk1"; break;
        case K_FRONT: accents(o, c, "fill", "<a:tint val=\"60000\"/>", TRUE); plain(o, "lin", "lt1", ""); tx = "dk1"; break;
        case K_TEXT: plain(o, "fill", "lt1", "<a:alpha val=\"0\"/>"); plain(o, "lin", "dk1", "<a:alpha val=\"0\"/>"); tx = "tx1"; break;
      }
      g_string_append(o, "<dgm:effectClrLst/><dgm:txLinClrLst/>");
      if (tx) plain(o, "txFill", tx, ""); else g_string_append(o, "<dgm:txFillClrLst/>");
      g_string_append(o, "<dgm:txEffectClrLst/></dgm:styleLbl>");
    }
    g_strfreev(n);
  }
  g_string_append(o, "</dgm:colorsDef>");
  return g_string_free(o, FALSE);
}

char *sm_style_xml(void) {
#define FLAT "<dgm:scene3d><a:camera prst=\"orthographicFront\"/><a:lightRig rig=\"threePt\" dir=\"t\"/></dgm:scene3d><dgm:sp3d/>"
#define ZERO "<a:scrgbClr r=\"0\" g=\"0\" b=\"0\"/>"
  GString *o = g_string_new(HEAD "<dgm:styleDef xmlns:dgm=\"" SM_NS_DGM "\" xmlns:a=\"" SM_NS_A "\" uniqueId=\"" SM_STYLE_ID "\"><dgm:title val=\"\"/><dgm:desc val=\"\"/><dgm:catLst><dgm:cat type=\"simple\" pri=\"10100\"/></dgm:catLst>"
                           "<dgm:scene3d><a:camera prst=\"orthographicFront\"/><a:lightRig rig=\"threePt\" dir=\"t\"/></dgm:scene3d>");
  for (guint k = 0; k < G_N_ELEMENTS(kinds); k++) {
    char **n = g_strsplit(kinds[k].names, " ", -1);
    Kind q = kinds[k].k;
    int ln = q == K_ARROW || q == K_BACK || q == K_TEXT ? 0 : q == K_LINE ? 1 : 2, fill = q == K_LINE || q == K_TEXT ? 0 : 1;
    const char *font = q == K_NODE || q == K_ARROW || q == K_PICTURE ? "<a:schemeClr val=\"lt1\"/>" : "";
    for (int i = 0; n[i]; i++)
      g_string_append_printf(o, "<dgm:styleLbl name=\"%s\">" FLAT "<dgm:txPr/><dgm:style><a:lnRef idx=\"%d\">" ZERO "</a:lnRef><a:fillRef idx=\"%d\">" ZERO "</a:fillRef><a:effectRef idx=\"0\">" ZERO "</a:effectRef><a:fontRef idx=\"minor\">%s</a:fontRef></dgm:style></dgm:styleLbl>",
                             n[i], g_str_has_prefix(n[i], "parChTrans1D") ? 2 : ln, fill, font);
    g_strfreev(n);
  }
  g_string_append(o, "</dgm:styleDef>");
  return g_string_free(o, FALSE);
}

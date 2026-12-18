#include "templates.h"
#include "util.h"
#include "i18n.h"
#include <math.h>
#include <string.h>

#define H 540.0
#define NSS "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" " \
            "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" " \
            "xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\""
#define XML "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
#define CT "application/vnd.openxmlformats-officedocument.presentationml."
#define RT "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"

#define FONTS(k) "<a:latin typeface=\"+" k "-lt\"/><a:ea typeface=\"+" k "-ea\"/><a:cs typeface=\"+" k "-cs\"/>"

enum { BOLD = 1, HEAD = 2, CENTER = 4, RIGHT = 8, MID = 16, BOTTOM = 32, TIGHT = 64, FLIPH = 128, FLIPV = 256 };

typedef enum { L_TITLE, L_OBJ, L_TWO, L_SECTION, L_PICTURE, L_PICTURE_WIDE, L_PICTURES, L_THOUGHT, L_TITLE_ONLY, L_BLANK, N_LAYOUTS } Kind;

typedef struct { double x, y, w, h; } Box;

typedef struct T T;
typedef struct {
  const char *name;
  gboolean dark;
  const char *ink, *paper, *mute, *panel, *accent[6];
  const char *head, *body;
  gboolean head_bold;
  double title, cover, text;
  const char *bullet;
  double margin;
  void (*layout)(T *t, Kind k);
  void (*slides)(T *t);
} Design;

#define CW (t->W - t->M - t->R)

struct T {
  const Design *d;
  double W, M, R;
  gboolean wide;
  GString *o;
  const char *bg;
  gboolean plain;
  int id;
  const char *lang;
  GPtrArray *names;
  GHashTable *files;
  GString *types, *slide_rels, *slide_ids;
  int n_slides, rid;
};

static gint64 emu(double pt) { return llround(pt * 12700); }

static void put(T *t, const char *name, char *data) {
  g_ptr_array_add(t->names, g_strdup(name));
  g_hash_table_replace(t->files, g_strdup(name), g_bytes_new_take(data, strlen(data)));
}

static void colour(GString *o, const char *c) {
  char **p = g_strsplit(c, "/", 2);
  char *alpha = p[1] ? g_strdup_printf("<a:alpha val=\"%d000\"/>", atoi(p[1])) : g_strdup("");
  if (*c == '#') g_string_append_printf(o, "<a:srgbClr val=\"%s\">%s</a:srgbClr>", p[0] + 1, alpha);
  else g_string_append_printf(o, "<a:schemeClr val=\"%s\">%s</a:schemeClr>", p[0], alpha);
  g_free(alpha);
  g_strfreev(p);
}

static void solid(GString *o, const char *c) {
  if (!c) { g_string_append(o, "<a:noFill/>"); return; }
  g_string_append(o, "<a:solidFill>");
  colour(o, c);
  g_string_append(o, "</a:solidFill>");
}

static void xfrm(GString *o, Box b, int flags, double rot) {
  g_string_append(o, "<a:xfrm");
  if (rot) g_string_append_printf(o, " rot=\"%d\"", (int)round(rot * 60000));
  if (flags & FLIPH) g_string_append(o, " flipH=\"1\"");
  if (flags & FLIPV) g_string_append(o, " flipV=\"1\"");
  g_string_append_printf(o, "><a:off x=\"%" G_GINT64_FORMAT "\" y=\"%" G_GINT64_FORMAT "\"/><a:ext cx=\"%" G_GINT64_FORMAT "\" cy=\"%" G_GINT64_FORMAT "\"/></a:xfrm>",
                         emu(b.x), emu(b.y), emu(b.w), emu(b.h));
}

static void run(T *t, const char *text, double size, const char *color, int flags) {
  char *e = g_markup_escape_text(text, -1);
  g_string_append_printf(t->o, "<a:r><a:rPr lang=\"%s\"", t->lang);
  if (size > 0) g_string_append_printf(t->o, " sz=\"%d\"", (int)round(size * 100));
  if (flags & BOLD) g_string_append(t->o, " b=\"1\"");
  else if (size > 0) g_string_append(t->o, " b=\"0\"");
  g_string_append(t->o, " dirty=\"0\">");
  if (color) solid(t->o, color);
  if (flags & HEAD) g_string_append(t->o, "<a:latin typeface=\"+mj-lt\"/><a:ea typeface=\"+mj-ea\"/><a:cs typeface=\"+mj-cs\"/>");
  g_string_append_printf(t->o, "</a:rPr><a:t>%s</a:t></a:r>", e);
  g_free(e);
}

static void paras(T *t, const char *text, double size, const char *color, int flags, double before) {
  char **l = g_strsplit(text, "\n", -1);
  for (int i = 0; l[i]; i++) {
    g_string_append_printf(t->o, "<a:p><a:pPr algn=\"%s\">", flags & CENTER ? "ctr" : flags & RIGHT ? "r" : "l");
    if (flags & TIGHT) g_string_append(t->o, "<a:lnSpc><a:spcPct val=\"90000\"/></a:lnSpc>");
    if (before > 0 || i) g_string_append_printf(t->o, "<a:spcBef><a:spcPts val=\"%d\"/></a:spcBef>", (int)round((i ? size * .35 : before) * 100));
    g_string_append(t->o, "</a:pPr>");
    run(t, l[i], size, color, flags);
    g_string_append(t->o, "</a:p>");
  }
  g_strfreev(l);
}

typedef struct {
  const char *prst, *fill, *line;
  double lw, adj, adj2, adj3, rot;
  int flags;
  const char *text, *color; double size;
  const char *text2, *color2; double size2;
  double pad;
} Sh;

static void shape(T *t, double x, double y, double w, double h, Sh s) {
  gboolean box = !s.fill && !s.line && s.text;
  int id = ++t->id;
  char *name = g_markup_printf_escaped("%s %d", s.text ? _("Текст") : _("Фигура"), id - 1);
  g_string_append_printf(t->o, "<p:sp><p:nvSpPr><p:cNvPr id=\"%d\" name=\"%s\"/><p:cNvSpPr%s/><p:nvPr/></p:nvSpPr><p:spPr>", id, name, box ? " txBox=\"1\"" : "");
  g_free(name);
  xfrm(t->o, (Box){x, y, w, h}, s.flags, s.rot);
  g_string_append_printf(t->o, "<a:prstGeom prst=\"%s\"><a:avLst>", s.prst ? s.prst : "rect");
  if (s.adj || s.adj2 || s.adj3) {
    g_string_append_printf(t->o, "<a:gd name=\"%s\" fmla=\"val %d\"/>", s.adj2 || s.adj3 ? "adj1" : "adj", (int)s.adj);
    if (s.adj2 || s.adj3) g_string_append_printf(t->o, "<a:gd name=\"adj2\" fmla=\"val %d\"/>", (int)s.adj2);
    if (s.adj3) g_string_append_printf(t->o, "<a:gd name=\"adj3\" fmla=\"val %d\"/>", (int)s.adj3);
  }
  g_string_append(t->o, "</a:avLst></a:prstGeom>");
  solid(t->o, s.fill);
  if (s.line) g_string_append_printf(t->o, "<a:ln w=\"%" G_GINT64_FORMAT "\">", emu(s.lw > 0 ? s.lw : 1));
  else g_string_append(t->o, "<a:ln>");
  solid(t->o, s.line);
  g_string_append(t->o, "</a:ln></p:spPr>");
  gint64 pad = emu(s.pad);
  g_string_append_printf(t->o, "<p:txBody><a:bodyPr wrap=\"square\" lIns=\"%" G_GINT64_FORMAT "\" tIns=\"%" G_GINT64_FORMAT "\" rIns=\"%" G_GINT64_FORMAT "\" bIns=\"%" G_GINT64_FORMAT "\" anchor=\"%s\"><a:normAutofit/></a:bodyPr><a:lstStyle/>",
                         pad, pad, pad, pad, s.flags & MID ? "ctr" : s.flags & BOTTOM ? "b" : "t");
  if (s.text) paras(t, s.text, s.size, s.color ? s.color : "tx1", s.flags, 0);
  if (s.text2) paras(t, s.text2, s.size2, s.color2 ? s.color2 : "tx2", s.flags & ~(BOLD | HEAD | TIGHT), s.size2 * .4);
  if (!s.text && !s.text2) g_string_append_printf(t->o, "<a:p><a:endParaRPr lang=\"%s\"/></a:p>", t->lang);
  g_string_append(t->o, "</p:txBody></p:sp>");
}
#define SHAPE(x, y, w, h, ...) shape(t, x, y, w, h, (Sh){__VA_ARGS__})
#define TEXT(x, y, w, h, s, sz, c, f) shape(t, x, y, w, h, (Sh){.text = s, .size = sz, .color = c, .flags = f})

static void rule(T *t, double x, double y, double w, double h, const char *c, double lw) {
  int id = ++t->id;
  g_string_append_printf(t->o, "<p:cxnSp><p:nvCxnSpPr><p:cNvPr id=\"%d\" name=\"%s %d\"/><p:cNvCxnSpPr/><p:nvPr/></p:nvCxnSpPr><p:spPr>", id, _("Линия"), id - 1);
  xfrm(t->o, (Box){x, y, w, h}, 0, 0);
  g_string_append_printf(t->o, "<a:prstGeom prst=\"line\"><a:avLst/></a:prstGeom><a:ln w=\"%" G_GINT64_FORMAT "\">", emu(lw));
  solid(t->o, c);
  g_string_append(t->o, "</a:ln></p:spPr></p:cxnSp>");
}

typedef struct { double size; const char *color; int flags; gboolean plain; } Ls;

static void ph_open(T *t, const char *type, int idx, const char *name, const Box *b) {
  int id = ++t->id;
  char *e = g_markup_escape_text(name, -1);
  g_string_append_printf(t->o, "<p:sp><p:nvSpPr><p:cNvPr id=\"%d\" name=\"%s %d\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph", id, e, id - 1);
  g_free(e);
  if (type) g_string_append_printf(t->o, " type=\"%s\"", type);
  if (!g_strcmp0(type, "sldNum") || !g_strcmp0(type, "ftr")) g_string_append(t->o, " sz=\"quarter\"");
  if (idx) g_string_append_printf(t->o, " idx=\"%d\"", idx);
  g_string_append(t->o, "/></p:nvPr></p:nvSpPr><p:spPr>");
  if (b) xfrm(t->o, *b, 0, 0);
  if (!g_strcmp0(type, "pic") && b) g_string_append(t->o, "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom>");
  g_string_append(t->o, "</p:spPr>");
}

static const char *const prompts[] = {N_("Заголовок"), N_("Подзаголовок"), N_("Текст"), N_("Изображение")};

static void slot(T *t, const char *type, int idx, Box b, Ls s) {
  gboolean title = type && strstr(type, "itle") && strcmp(type, "subTitle"), pic = !g_strcmp0(type, "pic");
  const char *name = _(prompts[title ? 0 : !g_strcmp0(type, "subTitle") ? 1 : pic ? 3 : 2]);
  ph_open(t, type, idx, name, &b);
  g_string_append_printf(t->o, "<p:txBody><a:bodyPr lIns=\"0\" tIns=\"0\" rIns=\"0\" bIns=\"0\" anchor=\"%s\"><a:normAutofit/></a:bodyPr><a:lstStyle>",
                         s.flags & MID ? "ctr" : s.flags & BOTTOM ? "b" : "t");
  if (s.size > 0 || s.color || s.plain || s.flags & (CENTER | BOLD)) {
    g_string_append(t->o, "<a:lvl1pPr");
    if (s.plain || pic) g_string_append(t->o, " marL=\"0\" indent=\"0\"");
    if (s.flags & CENTER) g_string_append(t->o, " algn=\"ctr\"");
    g_string_append(t->o, ">");
    if (s.plain || pic) g_string_append(t->o, "<a:buNone/>");
    g_string_append(t->o, "<a:defRPr");
    if (s.size > 0) g_string_append_printf(t->o, " sz=\"%d\"", (int)round(s.size * 100));
    if (s.flags & BOLD) g_string_append(t->o, " b=\"1\"");
    g_string_append(t->o, ">");
    if (s.color) solid(t->o, s.color);
    if (s.flags & HEAD) g_string_append(t->o, "<a:latin typeface=\"+mj-lt\"/><a:ea typeface=\"+mj-ea\"/><a:cs typeface=\"+mj-cs\"/>");
    g_string_append(t->o, "</a:defRPr></a:lvl1pPr>");
  }
  g_string_append_printf(t->o, "</a:lstStyle><a:p>%s<a:r><a:rPr lang=\"%s\"/><a:t>%s</a:t></a:r></a:p></p:txBody></p:sp>", title || pic ? "" : "<a:pPr lvl=\"0\"/>", t->lang, name);
}

static void footers(T *t, gboolean master) {
  Box num = {t->W - t->R - 60, 500, 60, 22}, ftr = {t->M, 500, t->W * .5, 22};
  ph_open(t, "ftr", 11, _("Нижний колонтитул"), &ftr);
  g_string_append(t->o, "<p:txBody><a:bodyPr lIns=\"0\" tIns=\"0\" rIns=\"0\" bIns=\"0\" anchor=\"ctr\"/><a:lstStyle>");
  if (master) { g_string_append(t->o, "<a:lvl1pPr algn=\"l\"><a:defRPr sz=\"1200\">"); solid(t->o, "tx2"); g_string_append(t->o, FONTS("mn") "</a:defRPr></a:lvl1pPr>"); }
  g_string_append_printf(t->o, "</a:lstStyle><a:p><a:endParaRPr lang=\"%s\"/></a:p></p:txBody></p:sp>", t->lang);
  ph_open(t, "sldNum", 12, _("Номер слайда"), &num);
  g_string_append(t->o, "<p:txBody><a:bodyPr lIns=\"0\" tIns=\"0\" rIns=\"0\" bIns=\"0\" anchor=\"ctr\"/><a:lstStyle>");
  if (master) { g_string_append(t->o, "<a:lvl1pPr algn=\"r\"><a:defRPr sz=\"1200\">"); solid(t->o, "tx2"); g_string_append(t->o, FONTS("mn") "</a:defRPr></a:lvl1pPr>"); }
  g_string_append_printf(t->o, "</a:lstStyle><a:p><a:fld id=\"{B6F15528-21DE-4FAA-801E-634DDDAF4B2B}\" type=\"slidenum\"><a:rPr lang=\"%s\"/><a:t>‹#›</a:t></a:fld><a:endParaRPr lang=\"%s\"/></a:p></p:txBody></p:sp>", t->lang, t->lang);
}

static void G_GNUC_PRINTF(5, 6) fill(T *t, const char *type, int idx, const Box *at, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char *s = g_strdup_vprintf(fmt, ap), **l = g_strsplit(s, "\n", -1);
  va_end(ap);
  gboolean title = type && strstr(type, "itle") && strcmp(type, "subTitle");
  ph_open(t, type, idx, _(prompts[title ? 0 : !g_strcmp0(type, "subTitle") ? 1 : !g_strcmp0(type, "pic") ? 3 : 2]), at);
  g_string_append(t->o, "<p:txBody><a:bodyPr><a:normAutofit/></a:bodyPr><a:lstStyle/>");
  if (!l[0]) g_string_append_printf(t->o, "<a:p><a:endParaRPr lang=\"%s\"/></a:p>", t->lang);
  for (int i = 0; l[i]; i++) {
    gboolean head = *l[i] == '#';
    g_string_append(t->o, head ? "<a:p><a:pPr marL=\"0\" indent=\"0\"><a:buNone/></a:pPr>" : "<a:p>");
    if (head) run(t, l[i] + 1, 0, NULL, BOLD);
    else if (*l[i]) run(t, l[i], 0, NULL, 0);
    else g_string_append_printf(t->o, "<a:endParaRPr lang=\"%s\"/>", t->lang);
    g_string_append(t->o, "</a:p>");
  }
  g_string_append(t->o, "</p:txBody></p:sp>");
  g_strfreev(l);
  g_free(s);
}

static void table(T *t, double x, double y, double w, double row_h, double size, const char *head_fill, const char *head_ink, const char *const *rows, int n, const double *share) {
  int cols = 1, id = ++t->id;
  for (const char *c = rows[0]; *c; c++) cols += *c == '|';
  g_string_append_printf(t->o, "<p:graphicFrame><p:nvGraphicFramePr><p:cNvPr id=\"%d\" name=\"%s %d\"/><p:cNvGraphicFramePr><a:graphicFrameLocks noGrp=\"1\"/></p:cNvGraphicFramePr><p:nvPr/></p:nvGraphicFramePr>"
                         "<p:xfrm><a:off x=\"%" G_GINT64_FORMAT "\" y=\"%" G_GINT64_FORMAT "\"/><a:ext cx=\"%" G_GINT64_FORMAT "\" cy=\"%" G_GINT64_FORMAT "\"/></p:xfrm><a:graphic>"
                         "<a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/table\"><a:tbl><a:tblPr firstRow=\"1\"><a:tableStyleId>{2D5ABB26-0587-4C30-8999-92F81FD0307C}</a:tableStyleId></a:tblPr><a:tblGrid>",
                         id, _("Таблица на слайде"), id - 1, emu(x), emu(y), emu(w), emu(row_h * n));
  for (int c = 0; c < cols; c++) g_string_append_printf(t->o, "<a:gridCol w=\"%" G_GINT64_FORMAT "\"/>", emu(w * share[c]));
  g_string_append(t->o, "</a:tblGrid>");
  for (int r = 0; r < n; r++) {
    char **c = g_strsplit(rows[r], "|", -1);
    g_string_append_printf(t->o, "<a:tr h=\"%" G_GINT64_FORMAT "\">", emu(row_h));
    for (int k = 0; k < cols; k++) {
      g_string_append(t->o, "<a:tc><a:txBody><a:bodyPr/><a:lstStyle/>");
      paras(t, c[k] ? c[k] : "", size, r ? "tx1" : head_ink, (r ? 0 : BOLD) | (k ? RIGHT : 0), 0);
      g_string_append(t->o, "</a:txBody><a:tcPr marL=\"127000\" marR=\"127000\" anchor=\"ctr\">");
      static const char *const side[] = {"lnL", "lnR", "lnT", "lnB"};
      for (int b = 0; b < 4; b++) {
        if (b == 3 && r) { g_string_append(t->o, "<a:lnB w=\"9525\">"); solid(t->o, "accent4"); g_string_append(t->o, "</a:lnB>"); }
        else g_string_append_printf(t->o, "<a:%s w=\"0\"><a:noFill/></a:%s>", side[b], side[b]);
      }
      solid(t->o, r ? NULL : head_fill);
      g_string_append(t->o, "</a:tcPr></a:tc>");
    }
    g_string_append(t->o, "</a:tr>");
    g_strfreev(c);
  }
  g_string_append(t->o, "</a:tbl></a:graphicData></a:graphic></p:graphicFrame>");
}

static const char *const layout_names[N_LAYOUTS] = {
  N_("Титульный слайд"), N_("Заголовок и текст"), N_("Две колонки"), N_("Начало раздела"), N_("Картинка и текст"),
  N_("Большая картинка"), N_("Три картинки"), N_("Главная мысль"), N_("Только заголовок"), N_("Пустой слайд")};
static const char *const layout_types[N_LAYOUTS] = {"title", "obj", "twoObj", "secHead", NULL, NULL, NULL, NULL, "titleOnly", "blank"};

static void tree_begin(T *t) {
  t->o = g_string_new("<p:spTree><p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr>"
                      "<a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/><a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>");
  t->id = 1;
  t->bg = NULL;
  t->plain = FALSE;
}

static char *background(const char *c) {
  if (!c) return g_strdup("");
  GString *o = g_string_new("<p:bg><p:bgPr>");
  solid(o, c);
  g_string_append(o, "<a:effectLst/></p:bgPr></p:bg>");
  return g_string_free(o, FALSE);
}

static char *rels(const char *body) {
  return g_strconcat(XML "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">", body, "</Relationships>", NULL);
}

static void slide_begin(T *t) { tree_begin(t); }

static void slide_end(T *t, Kind k) {
  int n = ++t->n_slides;
  if (k != L_TITLE && k != L_SECTION && k != L_BLANK && !t->plain) {
    ph_open(t, "sldNum", 12, _("Номер слайда"), NULL);
    g_string_append_printf(t->o, "<p:txBody><a:bodyPr/><a:lstStyle/><a:p><a:fld id=\"{B6F15528-21DE-4FAA-801E-634DDDAF4B2B}\" type=\"slidenum\"><a:rPr lang=\"%s\"/><a:t>%d</a:t></a:fld><a:endParaRPr lang=\"%s\"/></a:p></p:txBody></p:sp>", t->lang, n, t->lang);
  }
  char *part = g_strdup_printf("ppt/slides/slide%d.xml", n), *rp = g_strdup_printf("ppt/slides/_rels/slide%d.xml.rels", n), *bg = background(t->bg);
  put(t, part, g_strconcat(XML "<p:sld " NSS "><p:cSld>", bg, t->o->str, "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sld>", NULL));
  char *r = g_strdup_printf("<Relationship Id=\"rId1\" Type=\"" RT "slideLayout\" Target=\"../slideLayouts/slideLayout%d.xml\"/>", k + 1);
  put(t, rp, rels(r));
  g_string_append_printf(t->types, "<Override PartName=\"/%s\" ContentType=\"" CT "slide+xml\"/>", part);
  g_string_append_printf(t->slide_rels, "<Relationship Id=\"rId%d\" Type=\"" RT "slide\" Target=\"slides/slide%d.xml\"/>", ++t->rid, n);
  g_string_append_printf(t->slide_ids, "<p:sldId id=\"%d\" r:id=\"rId%d\"/>", 255 + n, t->rid);
  g_free(r); g_free(part); g_free(rp); g_free(bg);
  g_string_free(t->o, TRUE);
}

#include "templates-designs.h"

int sl_template_count(void) { return (int)G_N_ELEMENTS(designs); }
const char *sl_template_name(int i) { return _(designs[CLAMP(i, 0, (int)G_N_ELEMENTS(designs) - 1)].name); }

static void write_theme(T *t) {
  const Design *d = t->d;
  GString *o = g_string_new(NULL);
  const char *dk = d->dark ? d->paper : d->ink, *lt = d->dark ? d->ink : d->paper, *dk2 = d->dark ? d->panel : d->mute, *lt2 = d->dark ? d->mute : d->panel;
  g_string_append_printf(o, XML "<a:theme xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" name=\"Docs\"><a:themeElements><a:clrScheme name=\"Docs\">"
    "<a:dk1><a:srgbClr val=\"%s\"/></a:dk1><a:lt1><a:srgbClr val=\"%s\"/></a:lt1><a:dk2><a:srgbClr val=\"%s\"/></a:dk2><a:lt2><a:srgbClr val=\"%s\"/></a:lt2>", dk, lt, dk2, lt2);
  for (int i = 0; i < 6; i++) g_string_append_printf(o, "<a:accent%d><a:srgbClr val=\"%s\"/></a:accent%d>", i + 1, d->accent[i], i + 1);
  g_string_append_printf(o, "<a:hlink><a:srgbClr val=\"%s\"/></a:hlink><a:folHlink><a:srgbClr val=\"%s\"/></a:folHlink></a:clrScheme><a:fontScheme name=\"Docs\">"
    "<a:majorFont><a:latin typeface=\"%s\"/><a:ea typeface=\"\"/><a:cs typeface=\"\"/></a:majorFont><a:minorFont><a:latin typeface=\"%s\"/><a:ea typeface=\"\"/><a:cs typeface=\"\"/></a:minorFont></a:fontScheme>",
    d->dark ? d->accent[2] : d->accent[2], d->mute, d->head, d->body);
  g_string_append(o, "<a:fmtScheme name=\"Docs\"><a:fillStyleLst>");
  for (int i = 0; i < 3; i++) g_string_append(o, "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>");
  g_string_append(o, "</a:fillStyleLst><a:lnStyleLst>");
  for (int i = 1; i < 4; i++) g_string_append_printf(o, "<a:ln w=\"%d\" cap=\"flat\" cmpd=\"sng\" algn=\"ctr\"><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill><a:prstDash val=\"solid\"/><a:miter lim=\"800000\"/></a:ln>", i * 6350);
  g_string_append(o, "</a:lnStyleLst><a:effectStyleLst>");
  for (int i = 0; i < 3; i++) g_string_append(o, "<a:effectStyle><a:effectLst/></a:effectStyle>");
  g_string_append(o, "</a:effectStyleLst><a:bgFillStyleLst>");
  for (int i = 0; i < 3; i++) g_string_append(o, "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>");
  g_string_append(o, "</a:bgFillStyleLst></a:fmtScheme></a:themeElements><a:objectDefaults/><a:extraClrSchemeLst/></a:theme>");
  put(t, "ppt/theme/theme1.xml", g_string_free(o, FALSE));
}

static void plain_levels(GString *o) {
  for (int i = 0; i < 9; i++) g_string_append_printf(o, "<a:lvl%dpPr marL=\"%d\" algn=\"l\" defTabSz=\"914400\" rtl=\"0\" eaLnBrk=\"1\" latinLnBrk=\"0\" hangingPunct=\"1\"><a:defRPr sz=\"1800\" kern=\"1200\"><a:solidFill><a:schemeClr val=\"tx1\"/></a:solidFill>" FONTS("mn") "</a:defRPr></a:lvl%dpPr>", i + 1, i * 457200, i + 1);
}

static void write_master(T *t) {
  const Design *d = t->d;
  tree_begin(t);
  slot(t, "title", 0, (Box){t->M, 36, CW, 64}, (Ls){.flags = MID});
  slot(t, "body", 1, (Box){t->M, 120, CW, 356}, (Ls){0});
  footers(t, TRUE);
  GString *o = g_string_new(XML "<p:sldMaster " NSS "><p:cSld><p:bg><p:bgPr><a:solidFill><a:schemeClr val=\"bg1\"/></a:solidFill><a:effectLst/></p:bgPr></p:bg>");
  g_string_append(o, t->o->str);
  g_string_append_printf(o, "</p:spTree></p:cSld><p:clrMap bg1=\"%s1\" tx1=\"%s1\" bg2=\"%s2\" tx2=\"%s2\" accent1=\"accent1\" accent2=\"accent2\" accent3=\"accent3\" accent4=\"accent4\" accent5=\"accent5\" accent6=\"accent6\" hlink=\"hlink\" folHlink=\"folHlink\"/><p:sldLayoutIdLst>",
    d->dark ? "dk" : "lt", d->dark ? "lt" : "dk", d->dark ? "dk" : "lt", d->dark ? "lt" : "dk");
  for (int i = 0; i < N_LAYOUTS; i++) g_string_append_printf(o, "<p:sldLayoutId id=\"%u\" r:id=\"rId%d\"/>", 2147483649u + i, i + 1);
  g_string_append_printf(o, "</p:sldLayoutIdLst><p:hf hdr=\"0\" ftr=\"0\" dt=\"0\"/><p:txStyles><p:titleStyle><a:lvl1pPr algn=\"l\" defTabSz=\"914400\" rtl=\"0\" eaLnBrk=\"1\" latinLnBrk=\"0\" hangingPunct=\"1\"><a:lnSpc><a:spcPct val=\"95000\"/></a:lnSpc><a:spcBef><a:spcPct val=\"0\"/></a:spcBef><a:buNone/>"
    "<a:defRPr sz=\"%d\" b=\"%d\" kern=\"1200\"><a:solidFill><a:schemeClr val=\"tx1\"/></a:solidFill>" FONTS("mj") "</a:defRPr></a:lvl1pPr></p:titleStyle><p:bodyStyle>", (int)(d->title * 100), d->head_bold);
  static const double step[] = {1, .9, .8, .75, .75, .75, .75, .75, .75};
  for (int i = 0; i < 9; i++) {
    g_string_append_printf(o, "<a:lvl%dpPr marL=\"%d\" indent=\"-254000\" algn=\"l\" defTabSz=\"914400\" rtl=\"0\" eaLnBrk=\"1\" latinLnBrk=\"0\" hangingPunct=\"1\"><a:lnSpc><a:spcPct val=\"100000\"/></a:lnSpc><a:spcBef><a:spcPts val=\"%d\"/></a:spcBef><a:buClr>",
                           i + 1, 254000 + i * 279400, i ? 500 : 900);
    colour(o, "accent1");
    g_string_append_printf(o, "</a:buClr><a:buFont typeface=\"Arial\"/><a:buChar char=\"%s\"/><a:defRPr sz=\"%d\" kern=\"1200\"><a:solidFill><a:schemeClr val=\"tx1\"/></a:solidFill>" FONTS("mn") "</a:defRPr></a:lvl%dpPr>",
                           d->bullet, (int)round(d->text * step[i]) * 100, i + 1);
  }
  g_string_append(o, "</p:bodyStyle><p:otherStyle>");
  plain_levels(o);
  g_string_append(o, "</p:otherStyle></p:txStyles></p:sldMaster>");
  put(t, "ppt/slideMasters/slideMaster1.xml", g_string_free(o, FALSE));
  g_string_free(t->o, TRUE);
  GString *r = g_string_new(NULL);
  for (int i = 0; i < N_LAYOUTS; i++) g_string_append_printf(r, "<Relationship Id=\"rId%d\" Type=\"" RT "slideLayout\" Target=\"../slideLayouts/slideLayout%d.xml\"/>", i + 1, i + 1);
  g_string_append_printf(r, "<Relationship Id=\"rId%d\" Type=\"" RT "theme\" Target=\"../theme/theme1.xml\"/>", N_LAYOUTS + 1);
  put(t, "ppt/slideMasters/_rels/slideMaster1.xml.rels", rels(r->str));
  g_string_free(r, TRUE);
}

static void write_layouts(T *t) {
  for (int i = 0; i < N_LAYOUTS; i++) {
    tree_begin(t);
    t->d->layout(t, i);
    if (!t->plain && i != L_TITLE && i != L_SECTION) footers(t, FALSE);
    char *part = g_strdup_printf("ppt/slideLayouts/slideLayout%d.xml", i + 1), *rp = g_strdup_printf("ppt/slideLayouts/_rels/slideLayout%d.xml.rels", i + 1);
    char *bg = background(t->bg), *type = layout_types[i] ? g_strdup_printf(" type=\"%s\"", layout_types[i]) : g_strdup(" userDrawn=\"1\"");
    char *head = g_markup_printf_escaped("<p:cSld name=\"%s\">", _(layout_names[i]));
    put(t, part, g_strconcat(XML "<p:sldLayout " NSS, type, " preserve=\"1\">", head, bg, t->o->str, "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sldLayout>", NULL));
    put(t, rp, rels("<Relationship Id=\"rId1\" Type=\"" RT "slideMaster\" Target=\"../slideMasters/slideMaster1.xml\"/>"));
    g_string_append_printf(t->types, "<Override PartName=\"/%s\" ContentType=\"" CT "slideLayout+xml\"/>", part);
    g_free(part); g_free(rp); g_free(bg); g_free(type); g_free(head);
    g_string_free(t->o, TRUE);
  }
}

gboolean sl_template_write(int i, double w, const char *path, GError **error) {
  static const char *const langs[OD_LANG_N] = {"en-US", "ru-RU", "kk-KZ", "uk-UA", "uz-Latn-UZ", "tr-TR", "de-DE", "fr-FR", "es-ES", "pt-BR", "it-IT", "pl-PL", "zh-CN", "ja-JP", "ko-KR"};
  T tt = {.d = &designs[CLAMP(i, 0, (int)G_N_ELEMENTS(designs) - 1)], .W = w, .wide = w > 800}, *t = &tt;
  t->M = t->wide ? t->d->margin : round(t->d->margin * .8);
  t->R = MIN(t->M, t->wide ? 64 : 52);
  t->lang = langs[od_lang()];
  t->names = g_ptr_array_new_with_free_func(g_free);
  t->files = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_bytes_unref);
  t->types = g_string_new(NULL);
  t->slide_rels = g_string_new(NULL);
  t->slide_ids = g_string_new(NULL);
  t->rid = 9;
  g_ptr_array_add(t->names, g_strdup("[Content_Types].xml"));
  put(t, "_rels/.rels", rels("<Relationship Id=\"rId1\" Type=\"" RT "officeDocument\" Target=\"ppt/presentation.xml\"/>"
    "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>"
    "<Relationship Id=\"rId3\" Type=\"" RT "extended-properties\" Target=\"docProps/app.xml\"/>"));
  write_theme(t);
  write_master(t);
  write_layouts(t);
  if (t->d->slides) t->d->slides(t);
  else {
    slide_begin(t);
    fill(t, "ctrTitle", 0, NULL, "%s", "");
    fill(t, "subTitle", 1, NULL, "%s", "");
    slide_end(t, L_TITLE);
  }
  GString *levels = g_string_new(NULL);
  plain_levels(levels);
  put(t, "ppt/presentation.xml", g_strdup_printf(XML "<p:presentation " NSS " saveSubsetFonts=\"1\"><p:sldMasterIdLst><p:sldMasterId id=\"2147483648\" r:id=\"rId1\"/></p:sldMasterIdLst><p:sldIdLst>%s</p:sldIdLst>"
    "<p:sldSz cx=\"%" G_GINT64_FORMAT "\" cy=\"6858000\"%s/><p:notesSz cx=\"6858000\" cy=\"9144000\"/><p:defaultTextStyle><a:defPPr><a:defRPr lang=\"%s\"/></a:defPPr>%s</p:defaultTextStyle></p:presentation>",
    t->slide_ids->str, emu(w), t->wide ? "" : " type=\"screen4x3\"", t->lang, levels->str));
  g_string_free(levels, TRUE);
  char *pr = g_strconcat("<Relationship Id=\"rId1\" Type=\"" RT "slideMaster\" Target=\"slideMasters/slideMaster1.xml\"/>"
    "<Relationship Id=\"rId2\" Type=\"" RT "presProps\" Target=\"presProps.xml\"/><Relationship Id=\"rId3\" Type=\"" RT "tableStyles\" Target=\"tableStyles.xml\"/>"
    "<Relationship Id=\"rId4\" Type=\"" RT "theme\" Target=\"theme/theme1.xml\"/>", t->slide_rels->str, NULL);
  put(t, "ppt/_rels/presentation.xml.rels", rels(pr));
  g_free(pr);
  put(t, "ppt/presProps.xml", g_strdup(XML "<p:presentationPr " NSS "/>"));
  put(t, "ppt/tableStyles.xml", g_strdup(XML "<a:tblStyleLst xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" def=\"{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}\"/>"));
  put(t, "docProps/app.xml", g_strdup_printf(XML "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\"><Slides>%d</Slides></Properties>", t->n_slides));
  GDateTime *now = g_date_time_new_now_utc();
  char *iso = g_date_time_format(now, "%Y-%m-%dT%H:%M:%SZ");
  put(t, "docProps/core.xml", g_strdup_printf(XML "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:dcterms=\"http://purl.org/dc/terms/\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
    "<dcterms:created xsi:type=\"dcterms:W3CDTF\">%s</dcterms:created><dcterms:modified xsi:type=\"dcterms:W3CDTF\">%s</dcterms:modified></cp:coreProperties>", iso, iso));
  g_free(iso);
  g_date_time_unref(now);
  char *ct = g_strconcat(XML "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
    "<Override PartName=\"/ppt/presentation.xml\" ContentType=\"" CT "presentation.main+xml\"/><Override PartName=\"/ppt/slideMasters/slideMaster1.xml\" ContentType=\"" CT "slideMaster+xml\"/>"
    "<Override PartName=\"/ppt/presProps.xml\" ContentType=\"" CT "presProps+xml\"/><Override PartName=\"/ppt/tableStyles.xml\" ContentType=\"" CT "tableStyles+xml\"/>"
    "<Override PartName=\"/ppt/theme/theme1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.theme+xml\"/>"
    "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/><Override PartName=\"/docProps/app.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.extended-properties+xml\"/>",
    t->types->str, "</Types>", NULL);
  g_hash_table_replace(t->files, g_strdup("[Content_Types].xml"), g_bytes_new_take(ct, strlen(ct)));
  gboolean ok = od_zip_write(path, t->names, t->files, error);
  g_ptr_array_unref(t->names);
  g_hash_table_unref(t->files);
  g_string_free(t->types, TRUE);
  g_string_free(t->slide_rels, TRUE);
  g_string_free(t->slide_ids, TRUE);
  return ok;
}

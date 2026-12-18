#include "pdf-edit.h"
#include "model.h"
#include "render.h"
#include "../i18n.h"
#include <math.h>

typedef struct {
  GPtrArray *objs;
  double w, h, k;
  int group;
} T;

static SlPdfObj *obj(SlPdfKind kind, SlShape *sh) {
  SlPdfObj *o = g_new0(SlPdfObj, 1);
  o->kind = kind;
  o->shape = sh;
  o->alpha = 1;
  o->marks = g_array_new(FALSE, FALSE, sizeof(SlPdfMark));
  o->rules = g_array_new(FALSE, FALSE, sizeof(fz_rect));
  return o;
}

static SlPdfObj *shape(T *t, const char *prst, double x, double y, double w, double h, gint64 fill, gint64 line, double lw) {
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  sh->prst = g_strdup(prst);
  sh->is_line = !strcmp(prst, "line");
  if (fill >= 0) sl_fill_solid(&sh->fill, sl_rgb((guint32)fill));
  if (line >= 0) {
    sl_fill_solid(&sh->line.fill, sl_rgb((guint32)line));
    sh->line.width = lw * t->k;
  }
  sh->x = x * t->w;
  sh->y = y * t->h;
  sh->w = w * t->w;
  sh->h = h * t->h;
  if (h < 0) {
    double d = w * MIN(t->w, t->h / M_SQRT2);
    sh->x += (sh->w - d) / 2;
    sh->w = sh->h = d;
  }
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_FILL | SL_DIRTY_LINE;
  SlPdfObj *o = obj(SL_PDF_SHAPE, sh);
  o->box = fz_make_rect(sh->x, sh->y, sh->x + sh->w, sh->y + sh->h);
  o->group = t->group;
  g_ptr_array_add(t->objs, o);
  return o;
}

static SlPdfObj *text(T *t, double x, double y, double w, const char *s, double size, gboolean bold, guint32 color, SlAlign al, const char *font) {
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  sh->prst = g_strdup("rect");
  sh->text = sl_text_new();
  sh->text->ins_l = sh->text->ins_r = 0;
  size = MAX(6, round(size * t->k * 2) / 2);
  char **lines = g_strsplit(s, "\n", 50);
  for (int i = 0; lines[i]; i++) {
    SlPara *p = sl_text_add_para(sh->text);
    p->align = al;
    p->align_dirty = TRUE;
    p->end_size = size;
    p->line_pct = size >= 28 * t->k ? .95 : 1.15;
    if (!*lines[i]) continue;
    SlRun *r = sl_para_add_run(p, lines[i]);
    r->size = size;
    r->bold = bold;
    r->color = sl_rgb(color);
    g_free(r->font);
    r->font = g_strdup(font ? font : "Carlito");
    r->dirty |= SL_RUN_SIZE | SL_RUN_BOLD | SL_RUN_COLOR | SL_RUN_FONT;
  }
  g_strfreev(lines);
  sh->x = x * t->w;
  sh->y = y * t->h;
  sh->w = w * t->w;
  sh->h = 0;
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_TEXT;
  SlPdfObj *o = obj(SL_PDF_TEXT, sh);
  o->group = t->group;
  g_ptr_array_add(t->objs, o);
  return o;
}

static void cell(T *t, double x, double y, double w, double h, const char *s, double size, gboolean bold, guint32 color, SlAlign al, guint32 fill) {
  SlShape *sh = text(t, x, y, w, s, size, bold, color, al, NULL)->shape;
  sl_fill_solid(&sh->fill, sl_rgb(fill));
  sl_fill_solid(&sh->line.fill, sl_rgb(0xd0d5dd));
  sh->line.width = .75;
  sh->h = h * t->h;
  sh->text->ins_l = sh->text->ins_r = size * t->k * .7;
  sh->text->ins_t = sh->text->ins_b = MAX(0, (sh->h - size * t->k * 1.4) / 2);
  sh->dirty |= SL_DIRTY_FILL | SL_DIRTY_LINE;
}

#define L SL_ALIGN_LEFT
#define C SL_ALIGN_CENTER
#define R SL_ALIGN_RIGHT

static void resume(T *t) {
  shape(t, "rect", 0, 0, .34, 1, 0x1f2a44, -1, 0);
  shape(t, "ellipse", .07, .05, .2, -1, 0x3a4a6e, 0xffffff, 2);
  text(t, .04, .25, .26, _("Контакты"), 13, TRUE, 0xffffff, L, NULL);
  text(t, .04, .285, .26, _("name@example.com\n+7 700 000 00 00\nАлматы"), 10, FALSE, 0xd5dbea, L, NULL);
  text(t, .04, .42, .26, _("Навыки"), 13, TRUE, 0xffffff, L, NULL);
  text(t, .04, .455, .26, _("Дизайн интерфейсов\nИсследования\nПрототипы\nРабота в команде"), 10, FALSE, 0xd5dbea, L, NULL);
  text(t, .04, .62, .26, _("Языки"), 13, TRUE, 0xffffff, L, NULL);
  text(t, .04, .655, .26, _("Казахский\nРусский\nАнглийский"), 10, FALSE, 0xd5dbea, L, NULL);
  text(t, .39, .05, .57, _("Анна Иванова"), 30, TRUE, 0x1f2a44, L, NULL);
  text(t, .39, .11, .57, _("Дизайнер интерфейсов"), 14, FALSE, 0x4f6bed, L, NULL);
  const char *heads[] = {_("Опыт"), _("Образование")};
  const char *bodies[] = {_("2021 — сейчас · Студия «Север»\nВела дизайн мобильного банка: от исследований до готовых экранов.\n\n"
                            "2018 — 2021 · Агентство «Точка»\nСайты и приложения для магазинов и школ."),
                          _("2014 — 2018 · Университет\nБакалавр, графический дизайн")};
  double y = .2;
  for (int i = 0; i < 2; i++) {
    text(t, .39, y, .57, heads[i], 15, TRUE, 0x1f2a44, L, NULL);
    shape(t, "rect", .39, y + .035, .08, .003, 0x4f6bed, -1, 0);
    text(t, .39, y + .05, .57, bodies[i], 10.5, FALSE, 0x30353d, L, NULL);
    y += .24;
  }
}

static void flyer(T *t) {
  shape(t, "rect", 0, 0, 1, .58, 0xff6b4a, -1, 0);
  shape(t, "ellipse", .62, -.08, .55, -1, 0xff8a6e, -1, 0);
  shape(t, "ellipse", -.12, .36, .36, -1, 0xff7a5c, -1, 0);
  text(t, .08, .14, .84, _("Летняя\nярмарка"), 54, TRUE, 0xffffff, L, NULL);
  text(t, .08, .42, .84, _("Еда, музыка и мастер-классы для всей семьи"), 16, FALSE, 0xfff1ec, L, NULL);
  text(t, .08, .64, .4, _("Когда"), 12, TRUE, 0xff6b4a, L, NULL);
  text(t, .08, .67, .4, _("20 июля, 12:00"), 18, TRUE, 0x1d1d1f, L, NULL);
  text(t, .52, .64, .4, _("Где"), 12, TRUE, 0xff6b4a, L, NULL);
  text(t, .52, .67, .4, _("Центральный парк"), 18, TRUE, 0x1d1d1f, L, NULL);
  shape(t, "roundRect", .08, .8, .4, .065, 0x1d1d1f, -1, 0);
  text(t, .08, .815, .4, _("Вход свободный"), 15, TRUE, 0xffffff, C, NULL);
}

static void certificate(T *t) {
  shape(t, "rect", 0, 0, 1, 1, 0xfffdf7, -1, 0);
  shape(t, "rect", .04, .04, .92, .92, -1, 0xc9a227, 3);
  shape(t, "rect", .055, .055, .89, .89, -1, 0xc9a227, .75);
  text(t, .1, .14, .8, _("СЕРТИФИКАТ"), 40, TRUE, 0x8a6d12, C, "Caladea");
  text(t, .1, .27, .8, _("настоящим подтверждается, что"), 13, FALSE, 0x5a5348, C, "Caladea");
  text(t, .1, .34, .8, _("Имя Фамилия"), 32, FALSE, 0x1d1d1f, C, "Caladea");
  shape(t, "line", .25, .43, .5, 0, -1, 0xc9a227, 1);
  text(t, .15, .47, .7, _("успешно прошёл(а) курс «Основы дизайна» и освоил(а) все его темы"), 13, FALSE, 0x5a5348, C, "Caladea");
  shape(t, "line", .14, .78, .28, 0, -1, 0x5a5348, .75);
  shape(t, "line", .58, .78, .28, 0, -1, 0x5a5348, .75);
  text(t, .14, .79, .28, _("Подпись"), 10, FALSE, 0x5a5348, C, NULL);
  text(t, .58, .79, .28, _("Дата"), 10, FALSE, 0x5a5348, C, NULL);
  shape(t, "star5", .45, .73, .1, -1, 0xc9a227, -1, 0);
}

static void invoice(T *t) {
  text(t, .08, .07, .5, _("СЧЁТ № 001"), 26, TRUE, 0x1d1d1f, L, NULL);
  text(t, .08, .12, .5, _("от 1 июля 2026"), 11, FALSE, 0x6b7280, L, NULL);
  text(t, .55, .07, .37, _("ТОО «Ваша компания»\nг. Астана, ул. Примерная, 1\nБИН 000000000000"), 10, FALSE, 0x30353d, R, NULL);
  text(t, .08, .2, .84, _("Покупатель: ТОО «Клиент»"), 11, TRUE, 0x30353d, L, NULL);
  t->group = 900001;
  const char *head[] = {_("Наименование"), _("Кол-во"), _("Цена"), _("Сумма")};
  const char *rows[3][4] = {{_("Дизайн логотипа"), "1", "150 000", "150 000"},
                            {_("Фирменный стиль"), "1", "250 000", "250 000"},
                            {_("Печать визиток"), "500", "60", "30 000"}};
  double cx[] = {.08, .5, .63, .77, .92}, y = .26, rh = .045;
  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 4; c++)
      cell(t, cx[c], y, cx[c + 1] - cx[c], rh, r ? rows[r - 1][c] : head[c], 10, !r, r ? 0x30353d : 0xffffff, c ? R : L, r ? 0xffffff : 0x1f2a44);
    y += rh;
  }
  t->group = 0;
  text(t, .5, y + .02, .42, _("Итого: 430 000 ₸"), 16, TRUE, 0x1d1d1f, R, NULL);
  text(t, .08, .86, .84, _("Оплата в течение 5 рабочих дней. Спасибо за работу с нами!"), 10, FALSE, 0x6b7280, L, NULL);
}

static void menu(T *t) {
  shape(t, "rect", 0, 0, 1, 1, 0x2b211c, -1, 0);
  shape(t, "rect", .05, .035, .9, .93, -1, 0xd8b98a, 1);
  text(t, .1, .07, .8, _("Меню"), 46, TRUE, 0xf3e6d0, C, "Caladea");
  text(t, .1, .16, .8, _("кофейня у дома"), 13, FALSE, 0xd8b98a, C, "Caladea");
  const char *dishes[] = {_("Капучино"), _("Латте"), _("Раф"), _("Чай с травами"), _("Чизкейк"), _("Круассан")};
  const char *prices[] = {"1 200", "1 300", "1 500", "900", "1 800", "1 000"};
  double y = .26;
  for (int i = 0; i < 6; i++) {
    text(t, .12, y, .56, dishes[i], 16, FALSE, 0xf3e6d0, L, "Caladea");
    text(t, .68, y, .2, prices[i], 16, TRUE, 0xd8b98a, R, "Caladea");
    shape(t, "line", .12, y + .05, .76, 0, -1, 0x5a4636, .75);
    y += .09;
  }
}

static void invitation(T *t) {
  shape(t, "rect", 0, 0, 1, 1, 0xf6efe9, -1, 0);
  shape(t, "ellipse", -.15, -.1, .55, -1, 0xeed9cc, -1, 0);
  shape(t, "ellipse", .7, .78, .5, -1, 0xeed9cc, -1, 0);
  text(t, .1, .2, .8, _("Приглашение"), 16, FALSE, 0xa0675a, C, "Caladea");
  text(t, .1, .27, .8, _("Айгерим и Тимур"), 40, FALSE, 0x3b2a26, C, "Caladea");
  text(t, .1, .4, .8, _("приглашают вас разделить с ними радость этого дня"), 14, FALSE, 0x6b5550, C, "Caladea");
  shape(t, "line", .4, .5, .2, 0, -1, 0xa0675a, 1);
  text(t, .1, .54, .8, _("12 сентября 2026, 17:00\nРесторан «Сад», ул. Цветочная, 5"), 14, TRUE, 0x3b2a26, C, "Caladea");
}

typedef struct { const char *name; void (*make)(T *t); } Template;

static const Template templates[] = {
  {N_("Пустой"), NULL},
  {N_("Резюме"), resume},
  {N_("Флаер"), flyer},
  {N_("Сертификат"), certificate},
  {N_("Счёт"), invoice},
  {N_("Меню"), menu},
  {N_("Приглашение"), invitation},
};

int sl_pdf_template_count(void) { return G_N_ELEMENTS(templates); }

const char *sl_pdf_template_name(int i) { return i >= 0 && i < (int)G_N_ELEMENTS(templates) ? _(templates[i].name) : NULL; }

static GPtrArray *template_objs(int i, double w, double h) {
  if (i <= 0 || i >= (int)G_N_ELEMENTS(templates) || !templates[i].make) return NULL;
  T t = {g_ptr_array_new(), w, h, MIN(w / 595.0, h / 842.0) * (w > h ? 1.15 : 1), 0};
  t.k = CLAMP(t.k, .4, 4);
  templates[i].make(&t);
  return t.objs;
}

static void objs_free(GPtrArray *a) {
  for (guint i = 0; a && i < a->len; i++) sl_pdf_obj_free(NULL, a->pdata[i]);
  if (a) g_ptr_array_unref(a);
}

GBytes *sl_pdf_template_new(int i, double w, double h) {
  GPtrArray *objs = template_objs(i, w, h);
  GBytes *b = sl_pdf_design_new(w, h, objs);
  objs_free(objs);
  return b;
}

void sl_pdf_template_draw(cairo_t *cr, int i, double w, double h) {
  static SlPres *pres;
  static SlSlide *slide;
  if (!pres) { pres = sl_pres_new(SL_FORMAT_PPTX, 720, 540); slide = sl_slide_new(); }
  cairo_save(cr);
  cairo_rectangle(cr, 0, 0, w, h);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);
  cairo_clip(cr);
  GPtrArray *objs = template_objs(i, w, h);
  for (guint k = 0; objs && k < objs->len; k++) {
    SlPdfObj *o = objs->pdata[k];
    if (o->shape->text && o->shape->h <= 0) o->shape->h = sl_text_height(pres, o->shape->text, o->shape->w);
    sl_render_shape(cr, pres, slide, o->shape, 1, NULL);
  }
  objs_free(objs);
  cairo_restore(cr);
}

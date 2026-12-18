static double fz(T *t, double size) { return t->wide ? size : round(size * .86); }
static Box box(double x, double y, double w, double h) { return (Box){x, y, w, h}; }

static void pic_slot(T *t, int idx, Box b, const char *panel) {
  SHAPE(b.x, b.y, b.w, b.h, .fill = panel);
  slot(t, "pic", idx, b, (Ls){.size = 14, .color = "tx2", .flags = CENTER});
}

static void common(T *t, Kind k) {
  double M = t->M, w = CW, gap = 36, half = (w - gap) / 2;
  Box title = box(M, 36, w, 64);
  switch (k) {
    case L_OBJ:
      slot(t, "title", 0, title, (Ls){.flags = MID});
      slot(t, NULL, 1, box(M, 124, w, 352), (Ls){0});
      break;
    case L_TWO:
      slot(t, "title", 0, title, (Ls){.flags = MID});
      slot(t, NULL, 1, box(M, 124, half, 352), (Ls){0});
      slot(t, NULL, 2, box(M + half + gap, 124, half, 352), (Ls){0});
      break;
    case L_PICTURE:
      slot(t, "title", 0, title, (Ls){.flags = MID});
      pic_slot(t, 13, box(M, 124, half, 352), "bg2");
      slot(t, "body", 1, box(M + half + gap, 124, half, 352), (Ls){0});
      break;
    case L_PICTURE_WIDE:
      pic_slot(t, 13, box(M, 36, w, 340), "bg2");
      slot(t, "title", 0, box(M, 396, half - 20, 88), (Ls){.size = t->d->title * .85});
      slot(t, "body", 1, box(M + half, 398, w - half, 86), (Ls){.size = 16, .color = "tx2", .plain = TRUE});
      break;
    case L_PICTURES: {
      double g = 24, c = (w - 2 * g) / 3;
      slot(t, "title", 0, title, (Ls){.flags = MID});
      for (int i = 0; i < 3; i++) {
        pic_slot(t, 13 + i, box(M + i * (c + g), 124, c, 240), "bg2");
        slot(t, "body", 1 + i, box(M + i * (c + g), 378, c, 100), (Ls){.size = 16, .plain = TRUE});
      }
      break;
    }
    case L_THOUGHT:
      slot(t, "title", 0, box(M, 116, w * .88, 226), (Ls){.size = fz(t, t->d->cover * .82), .flags = BOTTOM});
      slot(t, "body", 1, box(M, 364, w * .7, 60), (Ls){.size = 18, .color = "tx2", .plain = TRUE});
      break;
    case L_TITLE_ONLY: slot(t, "title", 0, title, (Ls){.flags = MID}); break;
    default: break;
  }
}

static double cols(T *t, int n, double gap) { return (CW - gap * (n - 1)) / n; }

static char *percent(int n) { return g_strdup_printf("%d%%", n); }

static void blank_layout(T *t, Kind k) {
  double M = t->M;
  if (k == L_TITLE) {
    slot(t, "ctrTitle", 0, box(M, 130, CW, 150), (Ls){.size = t->d->cover, .flags = CENTER | BOTTOM});
    slot(t, "subTitle", 1, box(M + 60, 300, CW - 120, 90), (Ls){.size = 22, .color = "tx2", .flags = CENTER, .plain = TRUE});
  } else if (k == L_SECTION) {
    slot(t, "title", 0, box(M, 170, CW, 130), (Ls){.size = 44, .flags = BOTTOM});
    slot(t, "body", 1, box(M, 318, CW, 90), (Ls){.color = "tx2", .plain = TRUE});
  } else common(t, k);
}

static void report_layout(T *t, Kind k) {
  double W = t->W, M = t->M, side = round(W * .32);
  if (k == L_TITLE) {
    SHAPE(0, 0, side, H, .fill = "accent1");
    SHAPE(side + 48, 300, 56, 5, .fill = "accent2");
    slot(t, "ctrTitle", 0, box(side + 48, 96, W - side - 48 - t->R, 186), (Ls){.size = fz(t, t->d->cover), .flags = BOTTOM});
    slot(t, "subTitle", 1, box(side + 48, 324, W - side - 48 - t->R, 90), (Ls){.size = 20, .color = "tx2", .plain = TRUE});
    return;
  }
  if (k == L_SECTION) {
    t->bg = "accent1";
    SHAPE(M, 300, 56, 5, .fill = "accent2");
    slot(t, "title", 0, box(M, 130, CW, 152), (Ls){.size = 44, .color = "bg1", .flags = BOTTOM});
    slot(t, "body", 1, box(M, 324, (CW) * .75, 100), (Ls){.size = 20, .color = "bg1", .plain = TRUE});
    return;
  }
  if (k != L_BLANK && k != L_PICTURE_WIDE && k != L_THOUGHT) SHAPE(0, 46, 14, 44, .fill = "accent1");
  if (k == L_THOUGHT) SHAPE(0, 110, 14, 250, .fill = "accent1");
  common(t, k);
}

static void report_slides(T *t) {
  double W = t->W, M = t->M, w = CW;
  slide_begin(t);
  GDateTime *now = g_date_time_new_now_local();
  char *year = g_strdup_printf("%d", g_date_time_get_year(now));
  g_date_time_unref(now);
  TEXT(36, 40, round(W * .32) - 60, 90, year, fz(t, 60), "bg1", BOLD | HEAD);
  g_free(year);
  fill(t, "ctrTitle", 0, NULL, "%s", _("Отчёт о работе"));
  fill(t, "subTitle", 1, NULL, "%s\n%s", _("Отдел или компания"), _("Имя докладчика"));
  slide_end(t, L_TITLE);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Главное за период"));
  const char mark[] = {'4', od_decimal_point(), '6', 0}, *const figures[] = {"120", "+18%", mark};
  const char *caps[] = {_("новых клиентов"), _("рост выручки"), _("средняя оценка")};
  double g = 20, c = cols(t, 3, g);
  for (int i = 0; i < 3; i++) SHAPE(M + i * (c + g), 124, c, 132, .fill = "bg2", .flags = HEAD | BOLD, .pad = 18, .text = figures[i], .size = fz(t, 44), .color = "accent1", .text2 = caps[i], .size2 = 16);
  Box b = box(M, 284, w, 190);
  fill(t, NULL, 1, &b, "%s\n%s\n%s", _("Самый важный результат одним предложением"), _("Что на него повлияло"), _("Что это значит для следующего периода"));
  slide_end(t, L_OBJ);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Выручка растёт третий квартал подряд"));
  static const int bars[] = {42, 55, 68, 90};
  double cw = w * .62, bw = cw / 4, base = 440, k = 3;
  rule(t, M, base, cw, 0, "tx2/60", 1);
  for (int i = 0; i < 4; i++) {
    char *v = g_strdup_printf("%d", bars[i]), *q = g_strdup_printf(_("%d кв."), i + 1);
    double h = bars[i] * k, x = M + i * bw + bw * .18;
    SHAPE(x, base - h, bw * .64, h, .fill = i == 3 ? "accent1" : "accent4");
    TEXT(x - 10, base - h - 30, bw * .64 + 20, 26, v, 18, "tx1", BOLD | CENTER | MID);
    TEXT(x - 10, base + 8, bw * .64 + 20, 24, q, 15, "tx2", CENTER | MID);
    g_free(v); g_free(q);
  }
  SHAPE(M + w * .68, 150, w * .32, 290, .fill = "bg2", .pad = 20, .flags = BOLD, .text = _("Вывод"), .size = 20, .color = "accent1",
        .text2 = _("Одна мысль, которую должен запомнить слушатель. Напишите её простыми словами."), .size2 = 17, .color2 = "tx1");
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("План и факт"));
  char *rows[] = {g_strjoin("|", _("Показатель"), _("План"), _("Факт"), "%", NULL), g_strjoin("|", _("Выручка"), "250", "255", "102%", NULL), g_strjoin("|", _("Расходы"), "180", "172", "96%", NULL),
                  g_strjoin("|", _("Прибыль"), "70", "83", "119%", NULL), g_strjoin("|", _("Новые клиенты"), "100", "120", "120%", NULL)};
  static const double share[] = {.43, .19, .19, .19};
  table(t, M, 128, w, 54, fz(t, 19), "accent1", "bg1", (const char *const *)rows, 5, share);
  for (int i = 0; i < 5; i++) g_free(rows[i]);
  TEXT(M, 424, w, 40, _("Подпись к таблице: период, единицы и источник данных"), 14, "tx2", 0);
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Что помогло и что мешало"));
  fill(t, NULL, 1, NULL, "#%s\n%s\n%s\n%s", _("Помогло"), _("Решение, которое сработало"), _("Сильная сторона команды"), _("Внешние условия"));
  fill(t, NULL, 2, NULL, "#%s\n%s\n%s\n%s", _("Мешало"), _("Чего не хватило"), _("Где потеряли время"), _("Что изменим"));
  slide_end(t, L_TWO);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Следующие шаги"));
  const char *steps[] = {_("Подготовка"), _("Запуск"), _("Проверка"), _("Итоги")};
  double s = cols(t, 4, g);
  rule(t, M + 22, 190, 3 * (s + g), 0, "accent1", 2);
  for (int i = 0; i < 4; i++) {
    char *n = g_strdup_printf("%d", i + 1);
    double x = M + i * (s + g);
    SHAPE(x, 168, 44, 44, .prst = "ellipse", .fill = i ? "bg1" : "accent1", .line = "accent1", .lw = 2, .flags = CENTER | MID | BOLD, .text = n, .size = 18, .color = i ? "accent1" : "bg1");
    TEXT(x, 232, s, 190, steps[i], fz(t, 21), "tx1", BOLD);
    g_string_truncate(t->o, t->o->len - strlen("</p:txBody></p:sp>"));
    paras(t, _("Что делаем, кто отвечает и к какому сроку"), fz(t, 16), "tx2", 0, 8);
    g_string_append(t->o, "</p:txBody></p:sp>");
    g_free(n);
  }
  slide_end(t, L_TITLE_ONLY);
}

static void pitch_layout(T *t, Kind k) {
  double W = t->W, M = t->M;
  if (k == L_TITLE || k == L_SECTION) {
    t->bg = k == L_TITLE ? "accent1" : "tx1";
    double q = t->wide ? 250 : 190;
    SHAPE(W - q, H - q, q, q, .prst = "pieWedge", .fill = k == L_TITLE ? "tx1" : "accent1");
    if (k == L_TITLE) SHAPE(W - q - 64, H - 64, 64, 64, .prst = "ellipse", .fill = "bg1");
    slot(t, k == L_TITLE ? "ctrTitle" : "title", 0, box(M, 84, (CW) * .86, 210), (Ls){.size = fz(t, t->d->cover), .color = k == L_TITLE ? NULL : "accent1", .flags = BOTTOM});
    slot(t, k == L_TITLE ? "subTitle" : "body", 1, box(M, 316, W - M - q - 90, 130), (Ls){.size = 22, .color = k == L_TITLE ? "tx1" : "bg1", .plain = TRUE});
    return;
  }
  if (k == L_THOUGHT) {
    t->bg = "bg2";
    SHAPE(M, 92, 72, 12, .fill = "accent1");
  } else if (k != L_BLANK && k != L_PICTURE_WIDE) SHAPE(M, 98, 56, 7, .fill = "accent1");
  common(t, k);
}

static void pitch_slides(T *t) {
  double W = t->W, M = t->M, w = CW;
  slide_begin(t);
  fill(t, "ctrTitle", 0, NULL, "%s", _("Название продукта"));
  fill(t, "subTitle", 1, NULL, "%s", _("Одной фразой: что это и для кого"));
  slide_end(t, L_TITLE);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Люди тратят часы на то, что можно сделать за минуту"));
  fill(t, "body", 1, NULL, "%s", _("Проблема, которую мы решаем"));
  slide_end(t, L_THOUGHT);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Наше решение"));
  const char *heads[] = {_("Быстро"), _("Просто"), _("Выгодно")};
  double g = 20, c = cols(t, 3, g);
  for (int i = 0; i < 3; i++) {
    char *n = g_strdup_printf("%d", i + 1);
    double x = M + i * (c + g);
    SHAPE(x, 136, c, 272, .prst = "roundRect", .adj = 5000, .fill = "bg2");
    SHAPE(x + 22, 160, 56, 56, .prst = "ellipse", .fill = "accent1", .flags = CENTER | MID | BOLD, .text = n, .size = 24);
    shape(t, x + 22, 238, c - 44, 154, (Sh){.flags = BOLD, .text = heads[i], .size = fz(t, 26), .text2 = _("Одно-два предложения о том, что получает клиент"), .size2 = fz(t, 18)});
    g_free(n);
  }
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Рынок"));
  double d0 = t->wide ? 330 : 290, cx = M + d0 / 2, bottom = 470;
  static const char *const fills[] = {"bg2", "accent1", "tx1"};
  static const double part[] = {1, .68, .38};
  const char *amount[] = {"500", "80", "5"}, *what[] = {_("Весь рынок"), _("Доступный нам"), _("Цель на три года")};
  for (int i = 0; i < 3; i++) { double d = d0 * part[i]; SHAPE(cx - d / 2, bottom - d, d, d, .prst = "ellipse", .fill = fills[i]); }
  for (int i = 0; i < 3; i++) {
    double lx = M + d0 + (t->wide ? 70 : 30), y = 150 + i * 106;
    SHAPE(lx, y + 8, 22, 22, .prst = "ellipse", .fill = fills[i], .line = i ? NULL : "tx2/50", .lw = 1);
    char *a = g_strdup_printf(_("%s млн"), amount[i]);
    shape(t, lx + 40, y, W - t->R - lx - 40, 92, (Sh){.flags = BOLD, .text = a, .size = fz(t, 32), .text2 = what[i], .size2 = 18});
    g_free(a);
  }
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Мы растём"));
  static const int grow[] = {40, 62, 88, 130, 190, 270};
  double gw = w * .6, gb = gw / 6;
  for (int i = 0; i < 6; i++) SHAPE(M + i * gb, 460 - grow[i], gb - 10, grow[i], .fill = i == 5 ? "accent1" : "tx1");
  shape(t, M + w * .66, 176, w * .34, 284, (Sh){.flags = BOLD | HEAD | BOTTOM, .text = "×7", .size = fz(t, 110), .text2 = _("за полгода выросло число пользователей"), .size2 = 20});
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Команда"));
  const char *role[] = {_("Основатель"), _("Продукт"), _("Разработка"), _("Продажи")};
  double p = cols(t, 4, g), r = MIN(p - 10, 150);
  static const char *const tone[] = {"accent1", "tx1", "bg2", "accent1"}, *const ink[] = {"tx1", "bg1", "tx1", "tx1"};
  const char *initials[] = {"А", "Б", "В", "Г"}, *latin[] = {"A", "B", "C", "D"};
  gboolean cyr = od_lang() == OD_LANG_RU || od_lang() == OD_LANG_KK || od_lang() == OD_LANG_UK;
  for (int i = 0; i < 4; i++) {
    double x = M + i * (p + g);
    SHAPE(x + (p - r) / 2, 150, r, r, .prst = "ellipse", .fill = tone[i], .flags = CENTER | MID | BOLD, .text = cyr ? initials[i] : latin[i], .size = 48, .color = ink[i]);
    shape(t, x, 160 + r, p, 120, (Sh){.flags = BOLD | CENTER, .text = _("Имя Фамилия"), .size = fz(t, 20), .text2 = role[i], .size2 = fz(t, 16)});
  }
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Давайте сделаем это вместе"));
  fill(t, "body", 1, NULL, "%s\n%s", _("Что нам нужно и на что пойдут средства"), "name@example.com");
  slide_end(t, L_SECTION);
}

static void lesson_layout(T *t, Kind k) {
  double M = t->M;
  double left = t->wide ? 58 : 46;
  rule(t, left, 0, 0, H, "accent4/70", 1.5);
  for (int i = 0; i < 3; i++) SHAPE(left / 2 - 9, 81 + i * 180, 18, 18, .prst = "ellipse", .fill = "bg2", .line = "tx2/40", .lw = 1);
  if (k == L_TITLE || k == L_SECTION) {
    slot(t, k == L_TITLE ? "ctrTitle" : "title", 0, box(M, 110, CW, 160), (Ls){.size = fz(t, t->d->cover), .color = "accent1", .flags = BOTTOM});
    slot(t, k == L_TITLE ? "subTitle" : "body", 1, box(M, 290, CW, 90), (Ls){.size = 24, .color = "tx2", .plain = TRUE});
    double y = 430, len = t->wide ? 330 : 250;
    SHAPE(M, y, 20, 24, .fill = "accent4");
    SHAPE(M + 20, y, 14, 24, .fill = "tx2/50");
    SHAPE(M + 34, y, len, 24, .fill = "accent2");
    rule(t, M + 34, y + 8, len, 0, "bg1/60", 1.5);
    SHAPE(M + 34 + len, y, 24, 24, .prst = "triangle", .fill = "#F0D3A0", .rot = 90);
    SHAPE(M + 34 + len + 16, y + 8, 8, 8, .prst = "triangle", .fill = "tx1", .rot = 90);
    return;
  }
  common(t, k);
}

static void lesson_slides(T *t) {
  double W = t->W, M = t->M, w = CW;
  slide_begin(t);
  fill(t, "ctrTitle", 0, NULL, "%s", _("Тема урока"));
  fill(t, "subTitle", 1, NULL, "%s", _("Предмет, класс, имя учителя"));
  slide_end(t, L_TITLE);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("План урока"));
  const char *plan[] = {_("Вспомним прошлую тему"), _("Узнаем новое"), _("Решим задачи вместе"), _("Проверим себя")};
  static const char *const tone[] = {"accent1", "accent3", "accent5", "accent4"};
  static const int minutes[] = {5, 15, 15, 10};
  for (int i = 0; i < 4; i++) {
    char *n = g_strdup_printf("%d", i + 1), *m = g_strdup_printf(_("%d мин"), minutes[i]);
    double y = 132 + i * 84;
    SHAPE(M, y, 56, 56, .prst = "ellipse", .fill = tone[i], .flags = CENTER | MID | BOLD, .text = n, .size = 24, .color = "bg1");
    TEXT(M + 78, y, w - 78 - 110, 56, plan[i], 24, "tx1", MID);
    TEXT(W - t->R - 100, y, 100, 56, m, 18, "tx2", MID | RIGHT);
    g_free(n); g_free(m);
  }
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Новое понятие"));
  fill(t, "pic", 13, NULL, "%s", "");
  fill(t, "body", 1, NULL, "#%s\n%s\n%s\n%s", _("Определение"), _("Объясните новое слово одной короткой фразой"), _("Пример из жизни"), _("Где это пригодится"));
  slide_end(t, L_PICTURE);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Сравним"));
  fill(t, NULL, 1, NULL, "#%s\n%s\n%s\n%s", _("Сходства"), _("Первый признак"), _("Второй признак"), _("Третий признак"));
  fill(t, NULL, 2, NULL, "#%s\n%s\n%s\n%s", _("Различия"), _("Первый признак"), _("Второй признак"), _("Третий признак"));
  slide_end(t, L_TWO);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Проверьте себя"));
  TEXT(M, 118, w, 70, _("Напишите здесь вопрос. Правильный ответ только один."), 24, "tx1", MID);
  double g = 20, c = cols(t, 2, g);
  static const char *const letter[] = {"A", "B", "C", "D"};
  for (int i = 0; i < 4; i++) {
    double x = M + (i % 2) * (c + g), y = 212 + (i / 2) * 130;
    char *a = g_strdup_printf(_("Вариант %d"), i + 1);
    SHAPE(x, y, c, 110, .prst = "roundRect", .adj = 12000, .fill = "bg2");
    SHAPE(x + 20, y + 27, 56, 56, .prst = "roundRect", .adj = 20000, .fill = tone[i], .flags = CENTER | MID | BOLD, .text = letter[i], .size = 26, .color = "bg1");
    TEXT(x + 94, y + 12, c - 110, 86, a, 22, "tx1", MID);
    g_free(a);
  }
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Домашнее задание"));
  const char *task[] = {_("Прочитать параграф и ответить на вопросы"), _("Решить две задачи на выбор"), _("Придумать свой пример")};
  for (int i = 0; i < 3; i++) {
    double y = 140 + i * 86;
    SHAPE(M, y + 6, 40, 40, .prst = "roundRect", .adj = 16000, .fill = "bg1", .line = "accent1", .lw = 2.5);
    TEXT(M + 62, y, w - 62, 52, task[i], 24, "tx1", MID);
  }
  SHAPE(M, 410, w, 60, .prst = "roundRect", .adj = 20000, .fill = "bg2", .pad = 14, .flags = MID, .text = _("Срок сдачи и куда прислать работу"), .size = 18);
  slide_end(t, L_TITLE_ONLY);
}

static void portfolio_layout(T *t, Kind k) {
  double W = t->W, M = t->M;
  switch (k) {
    case L_TITLE:
      pic_slot(t, 13, box(W * .52, 0, W * .48, H), "bg2");
      slot(t, "ctrTitle", 0, box(M, 110, W * .52 - M - 30, 200), (Ls){.size = fz(t, t->d->cover), .flags = BOTTOM});
      rule(t, M, 330, 60, 0, "accent1", 2);
      slot(t, "subTitle", 1, box(M, 350, W * .52 - M - 30, 90), (Ls){.size = 20, .color = "tx2", .plain = TRUE});
      break;
    case L_SECTION:
      t->bg = "accent2";
      slot(t, "title", 0, box(M, 140, CW, 150), (Ls){.size = t->d->cover, .color = "bg1", .flags = BOTTOM});
      slot(t, "body", 1, box(M, 312, (CW) * .7, 100), (Ls){.size = 20, .color = "bg1", .plain = TRUE});
      break;
    case L_PICTURE:
      pic_slot(t, 13, box(0, 0, W * .42, H), "bg2");
      slot(t, "title", 0, box(W * .42 + 44, 56, W * .58 - 44 - t->R, 90), (Ls){.flags = BOTTOM});
      slot(t, "body", 1, box(W * .42 + 44, 170, W * .58 - 44 - t->R, 306), (Ls){0});
      break;
    default: common(t, k);
  }
}

static void portfolio_slides(T *t) {
  double M = t->M;
  slide_begin(t);
  fill(t, "pic", 13, NULL, "%s", "");
  fill(t, "ctrTitle", 0, NULL, "%s", _("Имя Фамилия"));
  fill(t, "subTitle", 1, NULL, "%s", _("Чем вы занимаетесь"));
  slide_end(t, L_TITLE);

  slide_begin(t);
  fill(t, "pic", 13, NULL, "%s", "");
  fill(t, "title", 0, NULL, "%s", _("Обо мне"));
  fill(t, "body", 1, NULL, "%s\n%s\n%s", _("Опыт и образование"), _("Что вы умеете лучше всего"), _("С кем уже работали"));
  slide_end(t, L_PICTURE);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Избранные работы"));
  for (int i = 0; i < 3; i++) {
    char *n = g_strdup_printf(_("Проект %d"), i + 1);
    fill(t, "pic", 13 + i, NULL, "%s", "");
    fill(t, "body", 1 + i, NULL, "#%s\n%s", n, _("Что сделано и для кого"));
    g_free(n);
  }
  slide_end(t, L_PICTURES);

  slide_begin(t);
  fill(t, "pic", 13, NULL, "%s", "");
  fill(t, "title", 0, NULL, "%s", _("Название проекта"));
  fill(t, "body", 1, NULL, "%s", _("Задача, ваше решение и результат. Двух-трёх предложений достаточно: остальное расскажет картинка."));
  slide_end(t, L_PICTURE_WIDE);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("«Отзыв клиента, которым вы гордитесь»"));
  fill(t, "body", 1, NULL, "%s", _("Имя клиента, компания"));
  slide_end(t, L_THOUGHT);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Контакты"));
  const char *row[][2] = {{_("Почта"), "name@example.com"}, {_("Телефон"), "+0 000 000 00 00"}, {_("Сайт"), "example.com"}};
  for (int i = 0; i < 3; i++) {
    double y = 150 + i * 96;
    rule(t, M, y, CW, 0, "tx2/40", 1);
    TEXT(M, y + 14, 180, 60, row[i][0], 18, "tx2", MID);
    TEXT(M + 200, y + 14, CW - 200, 60, row[i][1], 28, "tx1", MID | HEAD);
  }
  rule(t, M, 150 + 3 * 96, CW, 0, "tx2/40", 1);
  slide_end(t, L_TITLE_ONLY);
}

static void tiles(T *t, double x, double y, double a, int nx, int ny) {
  static const char *const pal[] = {"accent1", "accent2", "accent3", "accent4", "accent5", "accent6"};
  for (int r = 0; r < ny; r++) for (int c = 0; c < nx; c++) {
    int k = (r * 5 + c * 2 + r * c) % 6, s = (r * 3 + c * 5 + (r + c) / 2) % 5;
    double px = x + c * a, py = y + r * a;
    SHAPE(px, py, a, a, .fill = pal[k]);
    const char *on = pal[(k + 2 + (r + c) % 2) % 6];
    if (s == 0) SHAPE(px + a * .2, py + a * .2, a * .6, a * .6, .prst = "ellipse", .fill = "bg1");
    else if (s < 4) SHAPE(px, py, a, a, .prst = "pieWedge", .fill = on, .flags = (s == 2 ? FLIPH : 0) | (s == 3 ? FLIPV : 0));
    else SHAPE(px, py, a, a, .prst = "rtTriangle", .fill = "bg1", .flags = r % 2 ? FLIPH : 0);
  }
}

static void event_layout(T *t, Kind k) {
  double W = t->W, M = t->M;
  if (k == L_TITLE) {
    int nx = t->wide ? 3 : 2;
    tiles(t, W - nx * 90, 0, 90, nx, 6);
    slot(t, "ctrTitle", 0, box(M, 90, W - nx * 90 - M - 36, 210), (Ls){.size = fz(t, t->d->cover), .flags = BOTTOM});
    slot(t, "subTitle", 1, box(M, 320, W - nx * 90 - M - 36, 70), (Ls){.size = 22, .color = "tx2", .plain = TRUE});
    return;
  }
  if (k == L_SECTION) {
    t->bg = "accent6";
    tiles(t, 0, H - W / (t->wide ? 10 : 8), W / (t->wide ? 10 : 8), t->wide ? 10 : 8, 1);
    slot(t, "title", 0, box(M, 90, CW, 150), (Ls){.size = 48, .color = "bg1", .flags = BOTTOM});
    slot(t, "body", 1, box(M, 262, (CW) * .75, 130), (Ls){.size = 22, .color = "bg1", .plain = TRUE});
    return;
  }
  static const char *const strip[] = {"accent1", "accent2", "accent3", "accent4", "accent5"};
  for (int i = 0; i < 5; i++) SHAPE(i * W / 5, H - 12, W / 5, 12, .fill = strip[i]);
  common(t, k);
}

static void event_slides(T *t) {
  double M = t->M, w = CW, g = 20;
  slide_begin(t);
  fill(t, "ctrTitle", 0, NULL, "%s", _("Название события"));
  fill(t, "subTitle", 1, NULL, "%s", _("Коротко о том, зачем прийти"));
  SHAPE(M, 416, t->wide ? 330 : 300, 48, .prst = "roundRect", .adj = 50000, .fill = "accent1", .flags = CENTER | MID | BOLD, .pad = 8, .text = _("Дата, время и место"), .size = 18, .color = "bg1");
  slide_end(t, L_TITLE);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Программа"));
  const char *what[] = {_("Встреча гостей"), _("Открытие и первое выступление"), _("Мастер-классы"), _("Музыка и общение")};
  static const char *const when[] = {"17:30", "18:00", "19:00", "20:30"}, *const tone[] = {"accent1", "accent3", "accent4", "accent5"};
  for (int i = 0; i < 4; i++) {
    double y = 126 + i * 86;
    SHAPE(M, y, 120, 70, .fill = tone[i], .flags = CENTER | MID | BOLD, .text = when[i], .size = 24, .color = "bg1");
    SHAPE(M + 120, y, w - 120, 70, .fill = "bg2", .flags = MID, .pad = 20, .text = what[i], .size = 22);
  }
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Кто выступает"));
  for (int i = 0; i < 3; i++) {
    fill(t, "pic", 13 + i, NULL, "%s", "");
    fill(t, "body", 1 + i, NULL, "#%s\n%s", _("Имя Фамилия"), _("Чем известен и о чём расскажет"));
  }
  slide_end(t, L_PICTURES);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Событие в цифрах"));
  static const char *const n[] = {"300", "12", "4", "1"};
  const char *cap[] = {_("гостей"), _("выступлений"), _("площадки"), _("вечер, который запомнится")};
  double c = cols(t, 2, g);
  for (int i = 0; i < 4; i++) SHAPE(M + (i % 2) * (c + g), 126 + (i / 2) * 176, c, 160, .fill = tone[i], .flags = MID | BOLD | HEAD, .pad = 24, .text = n[i], .size = 64, .color = "bg1", .text2 = cap[i], .size2 = 20, .color2 = "bg1");
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Как добраться"));
  fill(t, "pic", 13, NULL, "%s", "");
  fill(t, "body", 1, NULL, "#%s\n%s\n%s\n%s", _("Адрес"), _("Улица, дом, вход"), _("Ближайшая остановка"), _("Где оставить машину"));
  slide_end(t, L_PICTURE);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Ждём вас!"));
  fill(t, "body", 1, NULL, "%s\n%s", _("Как зарегистрироваться и до какого числа"), "example.com");
  slide_end(t, L_SECTION);
}

static void dark_layout(T *t, Kind k) {
  double M = t->M;
  if (k == L_TITLE || k == L_SECTION) {
    SHAPE(M, 64, 18, 18, .fill = "accent1");
    slot(t, k == L_TITLE ? "ctrTitle" : "title", 0, box(M, 190, (CW) * .88, 190), (Ls){.size = fz(t, t->d->cover), .flags = BOTTOM});
    slot(t, k == L_TITLE ? "subTitle" : "body", 1, box(M, 402, (CW) * .7, 80), (Ls){.size = 22, .color = "tx2", .plain = TRUE});
    return;
  }
  if (k != L_BLANK && k != L_PICTURE_WIDE && k != L_THOUGHT) SHAPE(M, 30, 28, 3, .fill = "accent1");
  if (k == L_THOUGHT) SHAPE(M, 64, 18, 18, .fill = "accent1");
  common(t, k);
}

static void dark_slides(T *t) {
  double M = t->M, w = CW;
  slide_begin(t);
  fill(t, "ctrTitle", 0, NULL, "%s", _("Название презентации"));
  fill(t, "subTitle", 1, NULL, "%s", _("Имя докладчика"));
  slide_end(t, L_TITLE);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Одна мысль на слайд. Так её услышат."));
  fill(t, "body", 1, NULL, "%s", _("Пояснение, если оно нужно"));
  slide_end(t, L_THOUGHT);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Три причины"));
  double g = 32, c = cols(t, 3, g);
  const char *why[] = {_("Первая причина"), _("Вторая причина"), _("Третья причина")};
  for (int i = 0; i < 3; i++) {
    char *n = g_strdup_printf("%02d", i + 1);
    double x = M + i * (c + g);
    rule(t, x, 150, c, 0, "tx2/50", 1);
    TEXT(x, 168, c, 50, n, 34, "accent1", HEAD);
    shape(t, x, 236, c, 220, (Sh){.flags = BOLD, .text = why[i], .size = fz(t, 23), .text2 = _("Короткое объяснение в две-три строки"), .size2 = fz(t, 18)});
    g_free(n);
  }
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Главная цифра"));
  double d = t->wide ? 310 : 270;
  char *pc = percent(72);
  SHAPE(M, 136, d, d, .prst = "donut", .adj = 9000, .fill = "bg2");
  SHAPE(M, 136, d, d, .prst = "blockArc", .adj = 16200000, .adj2 = (270 + 360 * .72 - 360) * 60000, .adj3 = 9000, .fill = "accent1");
  TEXT(M + d * .16, 136 + d * .3, d * .68, d * .4, pc, fz(t, 66), "tx1", CENTER | MID | HEAD);
  g_free(pc);
  shape(t, M + d + 50, 136, w - d - 50, d, (Sh){.flags = MID | BOLD, .text = _("Что показывает эта цифра"), .size = 26, .text2 = _("Объясните, почему она важна, и сравните с чем-то знакомым слушателю."), .size2 = 20});
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Было и стало"));
  fill(t, NULL, 1, NULL, "#%s\n%s\n%s", _("Было"), _("Как всё устроено сейчас"), _("Что в этом неудобно"));
  fill(t, NULL, 2, NULL, "#%s\n%s\n%s", _("Стало"), _("Что изменится"), _("Какой будет результат"));
  slide_end(t, L_TWO);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Спасибо!"));
  fill(t, "body", 1, NULL, "%s\n%s", _("Вопросы?"), "name@example.com");
  slide_end(t, L_SECTION);
}

static void light_layout(T *t, Kind k) {
  double W = t->W, M = t->M, side = round((CW) * .29), x = M + side + 36, w = W - t->R - x;
  Box title = box(M, 64, side, 240);
  if (k == L_TITLE || k == L_SECTION) {
    SHAPE(W - t->R - 30, 68, 30, 30, .prst = "ellipse", .fill = "accent1");
    slot(t, k == L_TITLE ? "ctrTitle" : "title", 0, box(M, 60, CW - 70, 250), (Ls){.size = fz(t, t->d->cover)});
    slot(t, k == L_TITLE ? "subTitle" : "body", 1, box(M, 400, (CW) * .6, 80), (Ls){.size = 20, .color = "tx2", .flags = BOTTOM, .plain = TRUE});
    return;
  }
  if (k != L_BLANK && k != L_PICTURE_WIDE && k != L_THOUGHT) SHAPE(M, 36, 12, 12, .prst = "ellipse", .fill = "accent1");
  switch (k) {
    case L_OBJ:
      slot(t, "title", 0, title, (Ls){0});
      slot(t, NULL, 1, box(x, 64, w, 412), (Ls){0});
      break;
    case L_TWO:
      slot(t, "title", 0, title, (Ls){0});
      slot(t, NULL, 1, box(x, 64, (w - 28) / 2, 412), (Ls){.size = 18});
      slot(t, NULL, 2, box(x + (w + 28) / 2, 64, (w - 28) / 2, 412), (Ls){.size = 18});
      break;
    case L_PICTURE:
      slot(t, "title", 0, box(M, 64, side, 110), (Ls){0});
      slot(t, "body", 1, box(M, 190, side, 286), (Ls){.size = 16, .color = "tx2", .plain = TRUE});
      pic_slot(t, 13, box(x, 0, W - x, H), "bg2");
      t->plain = TRUE;
      break;
    case L_TITLE_ONLY: slot(t, "title", 0, title, (Ls){0}); break;
    default: common(t, k);
  }
}

static void light_slides(T *t) {
  double W = t->W, M = t->M, side = round((CW) * .29), x = M + side + 36, w = W - t->R - x;
  slide_begin(t);
  fill(t, "ctrTitle", 0, NULL, "%s", _("Название презентации"));
  fill(t, "subTitle", 1, NULL, "%s", _("Имя докладчика"));
  slide_end(t, L_TITLE);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Содержание"));
  const char *part[] = {_("С чего всё началось"), _("Что мы узнали"), _("Что предлагаем"), _("Что дальше")};
  for (int i = 0; i < 4; i++) {
    char *n = g_strdup_printf("%d", i + 1);
    double y = 64 + i * 92;
    rule(t, x, y, w, 0, i ? "tx2/35" : "tx1", i ? 1 : 1.5);
    TEXT(x, y + 14, 44, 60, n, 24, "accent1", MID);
    TEXT(x + 54, y + 14, w - 54, 60, part[i], 24, "tx1", MID);
    g_free(n);
  }
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("С чего всё началось"));
  fill(t, NULL, 1, NULL, "%s\n%s\n%s\n%s", _("Какой вопрос стоял перед нами"), _("Почему он важен именно сейчас"), _("Кого он касается"), _("Что уже пробовали сделать"));
  slide_end(t, L_OBJ);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Что мы узнали"));
  static const int bar[] = {84, 61, 47, 22};
  for (int i = 0; i < 4; i++) {
    char *cap = g_strdup_printf(_("Вариант %d"), i + 1), *v = percent(bar[i]);
    double y = 64 + i * 92, full = w - 80;
    TEXT(x, y, w, 26, cap, 17, "tx2", MID);
    SHAPE(x, y + 32, full, 30, .fill = "bg2");
    SHAPE(x, y + 32, full * bar[i] / 100, 30, .fill = i ? "accent3" : "accent1");
    TEXT(x + full + 10, y + 32, 70, 30, v, 22, i ? "tx1" : "accent1", MID | RIGHT | BOLD);
    g_free(cap); g_free(v);
  }
  TEXT(x, 440, w, 36, _("Источник данных и число ответов"), 14, "tx2", MID);
  slide_end(t, L_TITLE_ONLY);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Что предлагаем"));
  fill(t, "body", 1, NULL, "%s\n%s", _("Суть предложения в одном абзаце."), _("Картинка справа показывает, как это будет выглядеть."));
  fill(t, "pic", 13, NULL, "%s", "");
  t->plain = TRUE;
  slide_end(t, L_PICTURE);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("«Цитата, которая объясняет всё лучше нас»"));
  fill(t, "body", 1, NULL, "%s", _("Автор цитаты"));
  slide_end(t, L_THOUGHT);

  slide_begin(t);
  fill(t, "title", 0, NULL, "%s", _("Что дальше"));
  fill(t, "body", 1, NULL, "%s\n%s", _("Решение, которое нужно принять сегодня"), "name@example.com");
  slide_end(t, L_SECTION);
}

static const Design designs[] = {
  {N_("Пустая"), FALSE, "1F1F1F", "FFFFFF", "5F5F5F", "F1F1F1", {"2F6FDE", "E07A2F", "4B9B6E", "C9A227", "8A5FBF", "6B7785"},
   "Calibri", "Calibri", FALSE, 36, 54, 24, "•", 60, blank_layout, NULL},
  {N_("Отчёт"), FALSE, "1B2733", "FFFFFF", "556472", "EFF3F6", {"0E5E6F", "E07A2F", "3B5BA5", "A9BCC6", "B23A48", "5F8A3C"},
   "Arial", "Arial", TRUE, 28, 40, 20, "•", 56, report_layout, report_slides},
  {N_("Питч"), FALSE, "141414", "FFFFFF", "595959", "F4F2EC", {"FFC933", "2F6BFF", "00875F", "D6402A", "7A4DD8", "8B8B8B"},
   "Arial", "Arial", TRUE, 34, 58, 22, "•", 56, pitch_layout, pitch_slides},
  {N_("Урок"), FALSE, "22313F", "FFFDF6", "56646F", "F4EDDA", {"2E7D5B", "F2A541", "3A6EA5", "C6453F", "7A5AA6", "4C8F88"},
   "Calibri", "Calibri", TRUE, 36, 56, 24, "•", 92, lesson_layout, lesson_slides},
  {N_("Портфолио"), FALSE, "1F1D1A", "F8F5F0", "675E53", "E6DED2", {"9A4F2E", "3E5C50", "C9A66B", "6D7F8C", "2B2B2B", "B98B73"},
   "Times New Roman", "Calibri", FALSE, 38, 54, 21, "–", 60, portfolio_layout, portfolio_slides},
  {N_("Событие"), FALSE, "2B1A4A", "FFF9EF", "5D4E78", "F7E9D0", {"CF3F26", "F3A712", "25759A", "4F7D22", "A23B72", "2B1A4A"},
   "Arial", "Arial", TRUE, 34, 50, 22, "•", 56, event_layout, event_slides},
  {N_("Минимализм, тёмная"), TRUE, "F3F2EE", "121316", "A9ACB2", "24262B", {"F0B35A", "6FB7A8", "8FA7E0", "E07A6B", "C9C2B2", "7C828C"},
   "Calibri", "Calibri", FALSE, 36, 64, 24, "–", 64, dark_layout, dark_slides},
  {N_("Минимализм, светлая"), FALSE, "111111", "FFFFFF", "636363", "F2F2F0", {"2447E8", "111111", "B9BAC2", "D94F30", "1B8A6B", "8C8C8C"},
   "Arial", "Arial", FALSE, 26, 58, 22, "–", 64, light_layout, light_slides},
};

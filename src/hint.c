#include "platform/platform.h"
#include "hint.h"
#include "i18n.h"
#include "theme.h"
#include "ui.h"
#include "mode.h"
#include <string.h>

typedef struct { const char *key, *name, *keys, *more; } Hint;
static const Hint table[] = {
  {"folder-open", N_("Открыть файл"), "Ctrl O"},
  {"shell/arrow-left", N_("Предыдущий файл"), "Alt ←", N_("Соседний документ в той же папке")},
  {"shell/arrow-right", N_("Следующий файл"), "Alt →", N_("Соседний документ в той же папке")},
  {"shell/folder", N_("Показать в папке")},
  {"shell/chevron-up", N_("Назад")}, {"shell/chevron-down", N_("Вперёд")},
  {"zoom-in", N_("Увеличить"), "Ctrl +"}, {"zoom-out", N_("Уменьшить"), "Ctrl −"},
  {"layout-sidebar", N_("Боковая панель"), NULL, N_("Страницы, слайды и оглавление")},
  {"search", N_("Найти"), "Ctrl F"},
  {"pencil", N_("Правка"), "Ctrl E", N_("Включает панель с инструментами")},
  {"maximize", N_("Полный экран"), "F11"}, {"minimize", N_("Выйти из полного экрана"), "F11"},
  {"dots-vertical", N_("Меню"), NULL, N_("Печать, сохранение в PDF, пароль, настройки")},
  {"letter-case", N_("Учитывать регистр"), NULL, N_("«Дом» и «дом» станут разными словами")},
  {"abc", N_("Только целые слова"), NULL, N_("«кот» не найдётся внутри «который»")},
  {"shell/replace", N_("Замена"), "Ctrl H"},
  {"x", N_("Закрыть"), "Esc"},
  {"lock", N_("Документ защищён паролем")},
  {"arrow-back-up", N_("Отменить"), "Ctrl Z"}, {"arrow-forward-up", N_("Повторить"), "Ctrl Y"},
  {"bold", N_("Жирный"), "Ctrl B"}, {"italic", N_("Курсив"), "Ctrl I"}, {"underline", N_("Подчёркнутый"), "Ctrl U"},
  {"strikethrough", N_("Зачёркнутый")},
  {"text-color", N_("Цвет текста")}, {"highlight", N_("Выделение цветом")}, {"bucket-droplet", N_("Заливка")}, {"background", N_("Фон слайда")},
  {"border-style-2", N_("Контур")}, {"line-dashed", N_("Контур")},
  {"align-left", N_("По левому краю")}, {"align-center", N_("По центру")}, {"align-right", N_("По правому краю")}, {"align-justified", N_("По ширине")},
  {"list", N_("Список с точками")}, {"list-numbers", N_("Нумерованный список")}, {"list-check", N_("Список дел")},
  {"indent-increase", N_("Увеличить отступ"), "Tab"}, {"indent-decrease", N_("Уменьшить отступ"), "Shift Tab"},
  {"line-height", N_("Межстрочный интервал")},
  {"link", N_("Ссылка"), "Ctrl K"}, {"photo", N_("Картинка")}, {"photo-plus", N_("Картинка")}, {"table", N_("Таблица")}, {"table-plus", N_("Таблица")},
  {"code", N_("Код")}, {"quote", N_("Цитата")}, {"separator-horizontal", N_("Разделитель")},
  {"page-break", N_("Разрыв страницы"), "Ctrl Enter"}, {"superscript", N_("Сноска"), NULL, N_("Примечание внизу страницы")},
  {"clear-formatting", N_("Убрать оформление"), NULL, N_("Текст останется, стиль станет обычным")},
  {"trash", N_("Удалить")}, {"copy", N_("Копировать")}, {"refresh", N_("Обновить")}, {"external-link", N_("Открыть в браузере")},
  {"eye", N_("Показать введённое")}, {"eye-off", N_("Скрыть")}, {"plus", N_("Больше")}, {"minus", N_("Меньше")},
  {"check", N_("Готово")}, {"arrow-up", N_("Выше")}, {"arrow-down", N_("Ниже")},
  {"editbar/pencil", N_("Предлагать правки"), "Ctrl Shift E", N_("Изменения видны другим, их можно принять или отклонить")},
  {"edit", N_("Предлагать правки"), "Ctrl Shift E", N_("Изменения видны другим, их можно принять или отклонить")},
  {"text-wrap", N_("Перенос текста"), NULL, N_("Длинный текст займёт несколько строк ячейки")},
  {"row-insert-top", N_("Вставить строку выше")}, {"column-insert-left", N_("Вставить столбец слева")},
  {"row-insert-bottom", N_("Вставить строку ниже")}, {"column-insert-right", N_("Вставить столбец справа")},
  {"row-remove", N_("Удалить строку")}, {"column-remove", N_("Удалить столбец")},
  {"sort-ascending-letters", N_("Сортировать А → Я")}, {"sort-descending-letters", N_("Сортировать Я → А")},
  {"filter", N_("Фильтр"), "Ctrl Shift L", N_("Показывает только нужные строки")},
  {"pin", N_("Закрепить"), NULL, N_("Шапка таблицы остаётся на месте при прокрутке")},
  {"chart-bar", N_("Диаграмма"), NULL, N_("Строится по выделенным ячейкам")},
  {"sheetdoc/plus", N_("Новый лист")}, {"sheetdoc/table", N_("Все листы")},
  {"square-plus", N_("Новый слайд"), "Ctrl+M"}, {"copy-plus", N_("Копия слайда")}, {"editor/trash", N_("Удалить слайд")},
  {"text-plus", N_("Текст")}, {"movie", N_("Видео или звук")}, {"shape", N_("Фигура")}, {"sitemap", N_("Схема"), NULL, N_("Процессы, циклы, иерархии")},
  {"border-radius", N_("Скругление углов, пт"), NULL, N_("Точка у угла скругляет только его. То же даёт Alt")},
  {"keyframes", N_("Анимация"), NULL, N_("Переходы и появление объектов")},
  {"anim-ui/player-play", N_("Посмотреть")}, {"player-play", N_("Продолжить")}, {"player-pause", N_("Пауза")},
  {"anim-ui/arrow-up", N_("Раньше")}, {"anim-ui/arrow-down", N_("Позже")},
  {"presenter/refresh", N_("Время с нуля")}, {"switch-horizontal", N_("Поменять экраны местами")},
  {"presenter/minus", N_("Заметки мельче"), "−"}, {"presenter/plus", N_("Заметки крупнее"), "+"},
  {"presenter/arrow-left", N_("Назад"), "←"}, {"presenter/arrow-right", N_("Дальше"), "→"},
  {"show/arrow-left", N_("Назад"), "←"}, {"show/arrow-right", N_("Дальше"), "→"},
  {"layout-grid", N_("Все слайды"), "G"}, {"pointer", N_("Указка"), "L"}, {"ballpen", N_("Перо"), "D"},
  {"presenter/highlight", N_("Маркер"), "H"}, {"presenter/eraser", N_("Стереть рисунки"), "E"}, {"show/eraser", N_("Стереть рисунки"), "E"},
  {"moon", N_("Чёрный экран"), "B"}, {"sun", N_("Белый экран"), "W"}, {"show/eye-off", N_("Чёрный экран"), "B"},
  {"presentation", N_("Экран докладчика"), "P", N_("Заметки, время и следующий слайд")},
  {"show/x", N_("Закончить показ"), "Esc"}, {"presenter/x", N_("Закончить показ"), "Esc"},

  {"format/template", N_("Новый слайд с макетом"), NULL, N_("Заголовок, два столбца, пустой и другие макеты темы")},
  {"format/line-height", N_("Абзац"), NULL, N_("Межстрочный интервал, отступы, список, текст по вертикали")},
  {"format/border-style-2", N_("Контур"), NULL, N_("Цвет, толщина, штрих и концы линии")},
  {"format/stack-2", N_("Порядок, выравнивание, размер"), NULL, N_("Выше или ниже других объектов, по краю или по центру, точные числа")},
  {"format/background", N_("Фон слайда"), NULL, N_("Цвет, изображение, для всех слайдов")},
  {"format/aspect-ratio", N_("Размер слайда"), NULL, N_("16:9, 4:3, A4, книжная или альбомная")},
  {"format/layout-align-left", N_("К левому краю слайда")}, {"format/layout-align-center", N_("По центру слайда")},
  {"format/layout-align-right", N_("К правому краю слайда")}, {"format/layout-align-top", N_("К верхнему краю слайда")},
  {"format/layout-align-middle", N_("По середине слайда")}, {"format/layout-align-bottom", N_("К нижнему краю слайда")},
  {"format/rotate", N_("Повернуть влево на 90°")}, {"format/rotate-clockwise", N_("Повернуть вправо на 90°")},
  {"format/flip-vertical", N_("Отразить по горизонтали")}, {"format/flip-horizontal", N_("Отразить по вертикали")},
  {"setup/file-settings", N_("Параметры страницы"), NULL, N_("Ориентация, бумага, поля, колонки, номера страниц")},
  {"setup/line-height", N_("Интервалы"), NULL, N_("Между строками и абзацами, отступ первой строки")},
  {"setup/typography", N_("Оформление текста"), NULL, N_("Зачёркнутый, надстрочный, подстрочный, регистр букв")},
  {"sheetsetup/layout-align-middle", N_("Выравнивание и поворот"), NULL, N_("По вертикали в ячейке, наклон и поворот текста")},
  {"sheetsetup/border-all", N_("Границы"), NULL, N_("Линии вокруг и внутри выделенных ячеек")},
  {"sheetsetup/arrow-autofit-content", N_("Объединить ячейки"), NULL, N_("Нажмите ещё раз, чтобы разъединить")},
  {"sheetsetup/file-settings", N_("Настройка страницы"), NULL, N_("Ориентация, бумага, поля и масштаб для печати и PDF")},
  {"sheetsetup/border-inner", N_("Внутренние")}, {"sheetsetup/border-horizontal", N_("Горизонтальные")},
  {"sheetsetup/border-vertical", N_("Вертикальные")}, {"sheetsetup/border-outer", N_("Внешние")},
  {"sheetsetup/border-left", N_("Слева")}, {"sheetsetup/border-top", N_("Сверху")}, {"sheetsetup/border-right", N_("Справа")},
  {"sheetsetup/border-bottom", N_("Снизу")}, {"sheetsetup/border-none", N_("Убрать границы")},
  {"pdfedit/trash", N_("Удалить страницу")},
  {"pdfedit/cursor-text", N_("Править"), NULL, N_("Щёлкните объект, чтобы выбрать его: тяните, меняйте размер за углы, поворачивайте круглой ручкой. Второй щелчок по тексту — печатать в нём. Delete удаляет")},
  {"pdfedit/square-plus", N_("Вставить"), NULL, N_("Заголовок, текст, картинка, таблица, значок, фигура или фон страницы")},
  {"pdf-edit/bucket-droplet", N_("Заливка"), NULL, N_("Цвет внутри фигуры")},
  {"pdf-edit/border-style-2", N_("Цвет линии"), NULL, N_("Цвет контура или линии")},
  {"pdf-edit/text-color", N_("Цвет текста"), NULL, N_("Цвет букв всего блока")},
  {"pdf-edit/bold", N_("Жирный"), NULL, NULL},
  {"pdf-edit/italic", N_("Курсив"), NULL, NULL},
  {"pdf-edit/underline", N_("Подчёркнутый"), NULL, NULL},
  {"pdf-edit/align-left", N_("Выравнивание"), NULL, NULL},
  {"pdf-edit/list", N_("Список"), NULL, NULL},
  {"pdf-edit/shadow", N_("Тень"), NULL, N_("Мягкая тень под объектом")},
  {"pdf-edit/stack-2", N_("Порядок и выравнивание"), NULL, N_("Выше или ниже других объектов, по краю или по центру, зеркально")},
  {"pdf-edit/box-multiple", N_("Сгруппировать"), "Ctrl+G", N_("Выбранное двигается вместе. Ctrl+Shift+G — разгруппировать")},
  {"pdf-edit/lock-open", N_("Заблокировать"), "Ctrl+Shift+L", N_("Объект не сдвинется и не изменится случайно")},
  {"pdf-edit/lock", N_("Разблокировать"), "Ctrl+Shift+L", NULL},
  {"pdf-edit/stack-front", N_("На передний план"), "Ctrl+]", N_("Shift — сразу поверх всех")},
  {"pdf-edit/stack-back", N_("На задний план"), "Ctrl+[", N_("Shift — сразу под все")},
  {"pdf-edit/copy", N_("Дублировать"), "Ctrl+D", N_("Копия рядом с этим объектом")},
  {"pdf-edit/replace", N_("Заменить картинку"), NULL, N_("Другая картинка встанет на место этой, в тех же границах")},
  {"pdf-edit/trash", N_("Удалить"), "Delete", N_("Убрать выбранный текст или картинку со страницы")},
  {"textdoc/code", N_("Код"), NULL, N_("Слова — в строке, несколько строк — блоком")},
  {"pdfedit/highlight", N_("Маркер"), NULL, N_("Ведите по тексту")}, {"pdfedit/ballpen", N_("Перо"), NULL, N_("Рисуйте прямо на странице")},
  {"pdfedit/underline", N_("Подчеркнуть"), NULL, N_("Ведите по тексту")}, {"pdfedit/strikethrough", N_("Зачеркнуть"), NULL, N_("Ведите по тексту")},
  {"pdfedit/text-plus", N_("Надпись"), NULL, N_("Щёлкните там, где нужен текст")},
  {"note", N_("Заметка"), NULL, N_("Щёлкните там, где её оставить")}, {"message", N_("Заметка"), NULL, N_("Щёлкните там, где её оставить")},
  {"pointer-2", N_("Выбор"), NULL, N_("Щёлкните пометку, чтобы изменить её")},
  {"eraser", N_("Ластик")},
  {"signature", N_("Подпись"), NULL, N_("Картинка, рисунок или имя")}, {"forms", N_("Поля формы")},
  {"files", N_("Страницы"), NULL, N_("Переставить, повернуть, добавить, разделить")},
  {"scan", N_("Распознать текст"), NULL, N_("После этого скан можно искать и копировать")},
  {"rotate", N_("Повернуть влево")}, {"rotate-clockwise", N_("Повернуть вправо")},
  {"file-plus", N_("Добавить"), NULL, N_("Страницы из другого PDF или картинки")},
  {"file-export", N_("В новый файл")}, {"scissors", N_("Разделить")},
  {"chat/plus", N_("Новый чат")}, {"chat/arrow-up", N_("Отправить"), "Enter"}, {"chat/refresh", N_("Ответить ещё раз")},
  {"history", N_("История чатов"), NULL, N_("Все разговоры: поиск, переименование и удаление")}, {"folder-search", N_("Искать в папке"), NULL, N_("Листик прочитает все документы рядом")},
  {"player-stop", N_("Остановить"), "Esc"}, {"settings", N_("Настройки"), "Ctrl ,"},
  {"settings/arrow-left", N_("Назад"), "Esc"}, {"settings-ai/arrow-left", N_("Назад")},
  {"arrow-left", N_("Назад")}, {"arrow-right", N_("Дальше")}, {"chevron-left", N_("Назад")}, {"chevron-right", N_("Дальше")},
  {"chevron-up", N_("Назад")}, {"chevron-down", N_("Дальше")},
  {"paperclip", N_("Прикрепить")}, {"language", N_("Язык")}, {"printer", N_("Печать"), "Ctrl P"},
};

typedef struct { char *name, *keys, *more, *key; } Own;

static void own_free(gpointer p) { Own *o = p; g_free(o->name); g_free(o->keys); g_free(o->more); g_free(o->key); g_free(o); }

static const Hint *find(const char *key) {
  static GHashTable *t;
  if (!t) { t = g_hash_table_new(g_str_hash, g_str_equal); for (guint i = 0; i < G_N_ELEMENTS(table); i++) g_hash_table_insert(t, (gpointer)table[i].key, (gpointer)&table[i]); }
  return g_hash_table_lookup(t, key);
}

static GtkWidget *card, *over;
static guint timer;
static gint64 closed;

static void cancel(void) { if (timer) g_source_remove(timer); timer = 0; }
static void gone(gpointer d, GObject *o) { if (over == (GtkWidget *)o) over = NULL; }
static void hide(void) {
  cancel();
  if (over) { g_object_weak_unref(G_OBJECT(over), gone, NULL); over = NULL; }
  if (card) { GtkWidget *c = card; card = NULL; closed = g_get_monotonic_time(); gtk_widget_destroy(c); }
}

static gboolean card_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
  double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), u = 4;
  for (int pass = 0; pass < 2; pass++) {
    double e = pass ? 1 : 0;
    if (od_pixels_on()) {
      cairo_new_path(cr);
      cairo_rectangle(cr, u + e, e, W - 2 * (u + e), H - 2 * e);
      cairo_rectangle(cr, e, u + e, W - 2 * e, H - 2 * (u + e));
      if (!pass) { od_src(cr, .34, 1); cairo_fill(cr); } else { od_src(cr, .085, 1); cairo_fill(cr); }
    } else {
      double r = 8 - e;
      cairo_new_sub_path(cr);
      cairo_arc(cr, W - e - r, e + r, r, -G_PI_2, 0); cairo_arc(cr, W - e - r, H - e - r, r, 0, G_PI_2);
      cairo_arc(cr, e + r, H - e - r, r, G_PI_2, G_PI); cairo_arc(cr, e + r, e + r, r, G_PI, 3 * G_PI_2);
      cairo_close_path(cr);
      od_src(cr, pass ? .085 : .34, 1);
      cairo_fill(cr);
    }
  }
  return FALSE;
}

static GtkWidget *words(const char *t, const char *css) {
  GtkWidget *l = gtk_label_new(t);
  gtk_style_context_add_class(gtk_widget_get_style_context(l), css);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  return l;
}

static gboolean show(gpointer data) {
  timer = 0;
  GtkWidget *w = over;
  if (!w || !gtk_widget_get_mapped(w) || gtk_grab_get_current() || (GTK_IS_TOGGLE_BUTTON(w) && g_object_get_data(G_OBJECT(w), "od-open"))) return G_SOURCE_REMOVE;
  Own *o = g_object_get_data(G_OBJECT(w), "od-hint");
  const Hint *h = o && o->key ? find(o->key) : NULL;
  if (!o || (!h && !o->name)) return G_SOURCE_REMOVE;
  const char *name = h ? _(h->name) : o->name, *keys = h ? h->keys : o->keys, *more = h ? (h->more ? _(h->more) : NULL) : o->more;
  od_css_add("popover.od-hint, popover.od-hint:backdrop { background: none; border: none; box-shadow: none; padding: 0; }"
             ".od-hint label { color: #f2f2f2; font-size: 13px; font-weight: 600; }"
             ".od-hint label.od-hint-more { color: #a2a2a2; font-size: 12px; font-weight: 500; }"
             ".od-hint label.od-hint-key { color: #c4c4c4; background: #262626; font-size: 11px; font-weight: 700; padding: 1px 6px; border-radius: 0; }");
  card = gtk_popover_new(w);
  gtk_style_context_add_class(gtk_widget_get_style_context(card), "od-hint");
  gtk_popover_set_modal(GTK_POPOVER(card), FALSE);
  gtk_popover_set_transitions_enabled(GTK_POPOVER(card), FALSE);
  gtk_popover_set_position(GTK_POPOVER(card), GTK_POS_BOTTOM);
  gtk_widget_set_can_focus(card, FALSE);
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2), *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5), *paper = gtk_event_box_new();
  gtk_event_box_set_visible_window(GTK_EVENT_BOX(paper), FALSE);
  gtk_widget_set_margin_start(v, 11); gtk_widget_set_margin_end(v, 11);
  gtk_widget_set_margin_top(v, 6); gtk_widget_set_margin_bottom(v, 7);
  gtk_box_pack_start(GTK_BOX(row), words(name, "od-hint-name"), FALSE, FALSE, 0);
  if (keys) {
    char **k = g_strsplit(keys, " ", -1);
    for (int i = 0; k[i]; i++) { GtkWidget *l = words(od_key_word(k[i]), "od-hint-key"); if (!i) gtk_widget_set_margin_start(l, 6); gtk_widget_set_valign(l, GTK_ALIGN_CENTER); gtk_box_pack_start(GTK_BOX(row), l, FALSE, FALSE, 0); }
    g_strfreev(k);
  }
  gtk_box_pack_start(GTK_BOX(v), row, FALSE, FALSE, 0);
  if (more) {
    GtkWidget *l = words(more, "od-hint-more");
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 34);
    gtk_box_pack_start(GTK_BOX(v), l, FALSE, FALSE, 0);
  }
  g_signal_connect(paper, "draw", G_CALLBACK(card_draw), NULL);
  gtk_container_add(GTK_CONTAINER(paper), v);
  gtk_container_add(GTK_CONTAINER(card), paper);
  gtk_widget_show_all(paper);
  gtk_popover_popup(GTK_POPOVER(card));
  return G_SOURCE_REMOVE;
}

static gboolean enter(GtkWidget *w, GdkEvent *e, gpointer d) {
  if (over == w || !od_setting_bool("hints", TRUE)) return FALSE;
  hide();
  over = w;
  g_object_weak_ref(G_OBJECT(w), gone, NULL);
  timer = g_timeout_add(g_get_monotonic_time() - closed < 500000 ? 90 : 520, show, NULL);
  return FALSE;
}
void od_hint_now(GtkWidget *w) {
  hide();
  over = w;
  g_object_weak_ref(G_OBJECT(w), gone, NULL);
  show(NULL);
}
static gboolean leave(GtkWidget *w, GdkEvent *e, gpointer d) { if (over == w) hide(); return FALSE; }
static void unmapped(GtkWidget *w, gpointer d) { if (over == w) hide(); }

static gboolean busy(GSignalInvocationHint *h, guint n, const GValue *v, gpointer d) {
  if (over) { GtkWidget *was = over; hide(); (void)was; }
  return TRUE;
}

static void watch(GtkWidget *w) {
  if (g_object_get_data(G_OBJECT(w), "od-hinted")) return;
  static gboolean once;
  if (!once) {
    once = TRUE;
    const char *ev[] = {"button-press-event", "key-press-event", "scroll-event"};
    for (int i = 0; i < 3; i++) g_signal_add_emission_hook(g_signal_lookup(ev[i], GTK_TYPE_WIDGET), 0, busy, NULL, NULL);
  }
  g_object_set_data(G_OBJECT(w), "od-hinted", GINT_TO_POINTER(1));
  gtk_widget_add_events(w, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
  g_signal_connect(w, "enter-notify-event", G_CALLBACK(enter), NULL);
  g_signal_connect(w, "leave-notify-event", G_CALLBACK(leave), NULL);
  g_signal_connect(w, "unmap", G_CALLBACK(unmapped), NULL);
}

static void say_to_reader(GtkWidget *w, const char *name, const char *more) {
  AtkObject *a = gtk_widget_get_accessible(w);
  if (a && name) atk_object_set_name(a, name);
  if (a && more) atk_object_set_description(a, more);
}

void od_hint_set(GtkWidget *w, const char *name, const char *keys, const char *more) {
  if (!name) { g_object_set_data(G_OBJECT(w), "od-hint", NULL); return; }
  Own *o = g_new0(Own, 1);
  o->name = g_strdup(name); o->keys = g_strdup(keys); o->more = g_strdup(more);
  g_object_set_data_full(G_OBJECT(w), "od-hint", o, own_free);
  say_to_reader(w, name, more);
  watch(w);
}

void od_hint_auto(GtkWidget *w, const char *icon, const char *file) {
  const char *b = strrchr(file, '/');
  b = b ? b + 1 : file;
  char *key = g_strdup_printf("%.*s/%s", (int)strcspn(b, "."), b, icon);
  const Hint *h = find(key);
  if (!h) h = find(icon);
  if (!h) g_debug("no hint: %s", key);
  else {
    Own *o = g_new0(Own, 1);
    o->key = g_strdup(h->key);
    g_object_set_data_full(G_OBJECT(w), "od-hint", o, own_free);
    say_to_reader(w, _(h->name), h->more ? _(h->more) : NULL);
    watch(w);
  }
  g_free(key);
}

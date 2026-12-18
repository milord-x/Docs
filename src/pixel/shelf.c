#include "pixel/shelf.h"
#include "pixel/px.h"
#include "pixel/words.h"
#include "theme.h"
#include "ui.h"
#include <math.h>
#include <string.h>

enum { BACK = 7, HIGH = 23, TOP = 31 , ROW = HIGH + 7, GAP = 3, SIDE = 7, NAME_W = 52, LOGO_W = 18 };

typedef struct { char ext[10]; int family, row, x , h, full; double open; } Book;
typedef enum { STAND, HELLO, JOY, LAND, POINT } Doing;

typedef struct {
  Px *p; guint32 *last;
  Book *book; int n, rows, width;
  const OdShelfFamily *fam; int nf;
  char *idle;
  int over;
  int lx, ly, mx, my;
  guint timer; gint64 t0; double now;
  gboolean here, met; Doing st; double at;
} Shelf;

static Shelf *shelf(GtkWidget *w) { return g_object_get_data(G_OBJECT(w), "od-shelf"); }

static const struct { guint32 c, dark, light; } cloth[] = {
  {0x1e90ff, 0x1461b4, 0x7cc0ff}, {0x00b84c, 0x007a32, 0x6ae89c}, {0xff8a1f, 0xb85a08, 0xffc07f}, {0xff2d3f, 0xae1424, 0xff8d97}, {0x8b5cf6, 0x5a34b0, 0xc3a8ff}, {0xffc800, 0xb88c00, 0xffe88a},
  {0x5a6578, 0x363f4e, 0xa3aec0}, {0xd8dde6, 0x9aa3b5, 0xffffff}, {0x14b8c4, 0x0a7882, 0x7fe8ef}, {0xff5c9a, 0xb32c62, 0xffb0cf}, {0x7a9c2e, 0x4f6a16, 0xc4e07a}};

static const struct { char c; guint8 r[5]; } tiny[] = {
  {'A', {2, 5, 7, 5, 5}}, {'B', {6, 5, 6, 5, 6}}, {'C', {3, 4, 4, 4, 3}}, {'D', {6, 5, 5, 5, 6}}, {'E', {7, 4, 6, 4, 7}}, {'F', {7, 4, 6, 4, 4}}, {'G', {3, 4, 5, 5, 3}}, {'H', {5, 5, 7, 5, 5}},
  {'I', {7, 2, 2, 2, 7}}, {'J', {1, 1, 1, 5, 2}}, {'K', {5, 5, 6, 5, 5}}, {'L', {4, 4, 4, 4, 7}}, {'M', {5, 7, 7, 5, 5}}, {'N', {6, 5, 5, 5, 5}}, {'O', {2, 5, 5, 5, 2}}, {'P', {6, 5, 6, 4, 4}},
  {'Q', {2, 5, 5, 6, 3}}, {'R', {6, 5, 6, 5, 5}}, {'S', {3, 4, 2, 1, 6}}, {'T', {7, 2, 2, 2, 2}}, {'U', {5, 5, 5, 5, 7}}, {'V', {5, 5, 5, 2, 2}}, {'W', {5, 5, 7, 7, 5}}, {'X', {5, 5, 2, 5, 5}},
  {'Y', {5, 5, 2, 2, 2}}, {'Z', {7, 1, 2, 4, 7}}, {'0', {7, 5, 5, 5, 7}}, {'1', {2, 6, 2, 2, 7}}, {'2', {6, 1, 2, 4, 7}}, {'3', {6, 1, 2, 1, 6}}, {'4', {5, 5, 7, 1, 1}}, {'5', {7, 4, 6, 1, 6}},
  {'6', {3, 4, 7, 5, 7}}, {'7', {7, 1, 2, 2, 2}}, {'8', {7, 5, 7, 5, 7}}, {'9', {7, 5, 7, 1, 6}}};
static gboolean ink_at(char c, int i, int j) { c = g_ascii_toupper(c); for (guint k = 0; k < G_N_ELEMENTS(tiny); k++) if (tiny[k].c == c) return tiny[k].r[j] >> (2 - i) & 1; return FALSE; }

static const char *const sign[] = {
  "wwwwwwwww..\nwxxxxxxww..\nwwwwwwwww..\nwxxxxxxxw..\nwwwwwwwww..\nwxxxxxxxw..\nwwwwwwwww..\nwxxxxwwww..\nwwwwwwwww..",
  "wwwwwwwwwww\nwxxwxxxwxxw\nwwwwwwwwwww\nwxxwxxxwxxw\nwwwwwwwwwww\nwxxwxxxwxxw\nwwwwwwwwwww\nwxxwxxxwxxw\nwwwwwwwwwww",
  "wwwwwwwwwww\nwxxxxxxxxxw\nwxxxxxxwxxw\nwxxxxwxwxxw\nwxxwxwxwxxw\nwxxxxxxxxxw\nwwwwwwwwwww\n.....w.....\n...wwwww...",
  "wwwwwww....\nwxxxxxww...\nwxxxxxwww..\nwxwwxxxxw..\nwxxxxxxxw..\nwxwwwwwxw..\nwxxxxxxxw..\nwxwwwxxxw..\nwwwwwwwww..",
  ".wwww.wwww.\nwxxxxwxxxxw\nwxwwxwxwwxw\nwxxxxwxxxxw\nwxwwxwxwwxw\nwxxxxwxxxxw\nwxxxxwxxxxw\n.wwwwwwwww.\n.....w.....",
  "...wwwww...\n.wwwwwwwww.\nwwwxwwwxwww\nwwwxwwwxwww\nwwwwwwwwwww\nwwxwwwwwxww\n.wwxxxxxww.\n...wwwww...\n..ww.......",
  "...w...w...\n...w...w...\n.wwwwwwwww.\n...w...w...\n...w...w...\n.wwwwwwwww.\n...w...w...\n...w...w...\n...........",
  "wwwwwwwww..\n...........\nwwwwwww....\n...........\nwwwwwwwwwww\n...........\nwwwww......\n...........\nwwwwwwww...",
  "wwwwwwwwwww\nwwxxxxxxxww\nwxwxxxxxwxw\nwxxwxxxwxxw\nwxxxwxwxxxw\nwxxxxwxxxxw\nwxxxxxxxxxw\nwwwwwwwwwww\n...........",
  "...wwwww...\n.wwxwwwxww.\n.wxxwwwxxw.\nwwwwwwwwwww\nwxxxwwwxxxw\nwwwwwwwwwww\n.wxxwwwxxw.\n.wwxwwwxww.\n...wwwww...",
  "wwwwwwwwwww\nwxxxxxxxxxw\nwxxxxxxwwxw\nwxxxxxxwwxw\nwxxwxxxxxxw\nwxwwwxxwxxw\nwwwwwwwwwxw\nwwwwwwwwwww\n..........."};

static int cover_w(const Book *b) { return MAX(19, (int)strlen(b->ext) * 4 + 5); }

static int fill(Shelf *s, int width, int room) {
  int i = 0, row = 0;
  while (i < s->n) {
    int j = i, w = 0, gaps = 0, end = i, endw = 0, endg = 0;
    while (j < s->n) {
      int k = j, fw = 0;
      while (k < s->n && s->book[k].family == s->book[j].family) { fw += BACK; k++; }
      int more = fw + (j > i ? GAP : 0);
      if (w + more > room) break;
      w += more; gaps += j > i; j = k; end = k; endw = w; endg = gaps;
    }
    if (end == i) { end = i; while (end < s->n && s->book[end].family == s->book[i].family && (end == i || (end - i + 1) * BACK <= room)) end++; endw = (end - i) * BACK; endg = 0; }
    int extra = endg ? CLAMP((width - 2 * SIDE - 14 - endw) / endg, 0, 8) : 0, x = (width - endw - extra * endg) / 2;
    for (int k = i; k < end; k++) {
      if (k > i && s->book[k].family != s->book[k - 1].family) x += GAP + extra;
      s->book[k].row = row; s->book[k].x = x;
      x += BACK;
    }
    i = end; row++;
  }
  return row;
}

static void arrange(Shelf *s, int width) {
  int room = width - 2 * SIDE - 14;
  s->width = width;
  s->rows = fill(s, width, room);
  while (room > 40 && fill(s, width, room - 2) == s->rows) room -= 2;
  fill(s, width, room);
}

static int height_of(const Shelf *s) { return TOP + 4 + s->rows * ROW + PX_LINE + 8; }
static int ground(const Book *b) { return TOP + 3 + (b->row + 1) * ROW - 2; }
static int me_x(const Shelf *s) { int all = LOGO_W + 5 + NAME_W + 8 + PM_W; return (s->p->w - all) / 2 + LOGO_W + 5 + NAME_W + 8; }

static double ease(double u) { return u * u * (3 - 2 * u); }
static int shown_w(const Book *b) {
  double a = ease(b->open) * G_PI_2;
  return lround(BACK * cos(a) + cover_w(b) * sin(a));
}
static int shown_x(const Shelf *s, int i) {
  double x = s->book[i].x - (shown_w(&s->book[i]) - BACK) / 2.;
  for (int k = 0; k < s->n; k++) if (k != i && s->book[k].row == s->book[i].row) x += (k < i ? 1 : -1) * (shown_w(&s->book[k]) - BACK) / 2.;
  return lround(x);
}

static guint32 back_at(const Book *b, int i, int j) {
  int f = b->family % G_N_ELEMENTS(cloth), n = strlen(b->ext) * 4 - 1, from = (b->h - n) / 2 + 1;
  guint32 c = i == 0 ? cloth[f].light : i == BACK - 1 ? cloth[f].dark : cloth[f].c;
  if (j == 1 || j == b->h - 2) c = i == BACK - 1 ? cloth[f].c : cloth[f].light;
  if (j == 0 && (i == 0 || i == BACK - 1)) return 0;
  int along = from + n - 1 - j, across = i - 1;
  if (along >= 0 && along < n && along % 4 < 3 && across >= 0 && across < 5 && ink_at(b->ext[along / 4], along % 4, across)) c = f == 7 || f == 5 ? 0x15171c : 0xffffff;
  return HEX(c);
}

static guint32 cover_at(const Book *b, int W, int i, int j) {
  int f = b->family % G_N_ELEMENTS(cloth), n = strlen(b->ext) * 4 - 1;
  if ((j == 0 || j == b->full - 1) && i == W - 1) return 0;
  if (i == W - 1 || j == b->full - 1) return j % 2 || j == b->full - 1 ? HEX(0xffffff) : HEX(0xc2c9d6);
  guint32 c = i < 2 ? cloth[f].dark : j == 0 ? cloth[f].light : cloth[f].c;
  int band = b->full - 10;
  if (j >= band && j < band + 7 && i >= 2) {
    c = 0xffffff;
    int at = i - 1 - (W - n) / 2, r = j - band - 1;
    if (at >= 0 && at < n && at % 4 < 3 && r >= 0 && r < 5 && ink_at(b->ext[at / 4], at % 4, r)) c = 0x15171c;
    return HEX(c);
  }
  int si = i - 1 - (W - 11) / 2, sj = j - 2;
  if (si >= 0 && si < 11 && sj >= 0 && sj < 9) { char q = sign[f][sj * 12 + si]; if (q == 'w') c = f == 7 || f == 5 ? 0x15171c : 0xffffff; else if (q == 'x') c = cloth[f].dark; }
  return HEX(c);
}

static void book(Shelf *s, int k) {
  const Book *b = &s->book[k];
  double e = ease(b->open), a = e * G_PI_2;
  int x = shown_x(s, k), G = ground(b), W = cover_w(b), bw = lround(BACK * cos(a)), cw = shown_w(b) - bw;
  int h = lround(b->h + (b->full - b->h) * e), up = lround(e * 2);
  for (int i = 0; i < bw; i++) for (int j = 0; j < h; j++) { guint32 c = back_at(b, MIN(BACK - 1, (int)((i + .5) * BACK / bw)), j * b->h / h); if (c) px_set(s->p, x + i, G - up - h + j, bw < 5 ? px_pack(px_mix(px_rgb(c), px_rgb(0), .3f)) : c); }
  for (int i = 0; i < cw; i++) for (int j = 0; j < h; j++) { guint32 c = cover_at(b, W, MIN(W - 1, (int)((i + .5) * W / cw)), j * b->full / h); if (c) px_set(s->p, x + bw + i, G - up - h + j, e < .5 ? px_pack(px_mix(px_rgb(0), px_rgb(c), .7f + e * .6f)) : c); }
}

static void board(Px *p, int x, int y, int w) {
  px_rect(p, x, y, w, 1, HEX(0xd9a066)); px_rect(p, x, y + 1, w, 1, HEX(0x8a5a34));
  for (int k = 0; k < 2; k++) { int at = k ? x + w - 9 : x + 6; px_rect(p, at, y + 2, 3, 1, HEX(0x5e3c22)); px_rect(p, at + 1, y + 3, 1, 1, HEX(0x5e3c22)); }
}

static void name(Px *p, int x, int y, double t) {
  static const char word[7][27] = {"#####.....................", "##..##....................", "##..##..####...#####..####", "##..##.##..##.##.....##...", "##..##.##..##.##......####", "##..##.##..##.##.........#", "#####...####...#####.#####"};
#define AT(i, j) ((j) >= 0 && (j) < 7 && (i) >= 0 && (i) < 26 && word[j][i] == '#')
  static const int from[5] = {0, 7, 14, 21, 26};
  for (int l = 0; l < 4; l++) {
    double a = t - .15 - l * .09;
    int dy = a < 0 || a > .5 ? 0 : -lround(sin(a / .5 * G_PI) * 3);
    for (int j = 0; j < 7; j++) for (int i = from[l]; i < from[l + 1]; i++) {
      gboolean c = AT(i, j), u = AT(i, j - 1), d = AT(i, j + 1), w = AT(i - 1, j), e = AT(i + 1, j);
      gboolean q[4] = {w == u && w != d && u != e ? w : c, u == e && u != w && e != d ? e : c, d == w && d != e && w != u ? w : c, e == d && e != u && d != w ? e : c};
      for (int k = 0; k < 4; k++) if (q[k]) px_set(p, x + i * 2 + (k & 1), y + j * 2 + k / 2 + dy, a >= 0 && a < .5 ? px_brand[l] : HEX(od_theme_hex(0xffffff)));
    }
  }
#undef AT
}

static void logo(Px *p, int x, int y, double t) {
  Px *q = px_new(LOGO_W + 2, 16);
  px_clear(q, 0);
  for (int k = 4; k >= 0; k--) {
    double u = CLAMP((t - .1 - (4 - k) * .07) / .35, 0, 1);
    int off = lround(k * 2 * (u * u * (3 - 2 * u)));
    guint32 c = k ? px_brand[k - 1] : HEX(0xffffff);
    for (int j = -1; j <= 14; j++) for (int i = -1; i <= 11; i++) {
      double dx = i - 3, dy = j - 6.5;
      gboolean in = j >= 0 && j < 14 && i >= 0 && (i <= 3 ? !(i == 0 && (j == 0 || j == 13)) : dx * dx + dy * dy <= 49);
      gboolean rim = !in && (j >= -1 && j <= 14 && i >= -1 && (i <= 3 || dx * dx + dy * dy <= 64));
      if (in) px_set(q, 1 + off + i, 1 + j, c);
      else if (rim && k < 4) px_set(q, 1 + off + i, 1 + j, 0);
    }
  }
  for (int r = 0; r < 3; r++) px_rect(q, 3, 4 + r * 3, r == 2 ? 3 : 5, 1, HEX(0xc8cdd6));
  for (int j = 0; j < q->h; j++) for (int i = 0; i < q->w; i++) if (px_get(q, i, j)) px_set(p, x + i - 1, y + j - 1, px_get(q, i, j));
  px_free(q);
}

static void wall(Shelf *s, int span, int bx) {
  Px *p = s->p;
  Rgb bg = px_rgb(HEX(od_theme_hex(0))), fg = px_rgb(HEX(od_theme_hex(0xffffff))), warm = px_rgb(0xffb35c);
  gboolean light = od_theme_light();
  int lamp[2] = {bx - 4, bx + span + 3}, ly = TOP - 13, bottom = TOP + 3 + s->rows * ROW + 2;
  for (int y = 0; y < p->h; y++) for (int x = 0; x < p->w; x++) {
    int cx = MIN(x, p->w - 1 - x), cy = MIN(y, bottom - y);
    if (y > bottom || cx + cy < 3) continue;
    Rgb c = px_mix(bg, fg, light ? .035f : .045f);
    if (x % 11 == 0) c = px_mix(bg, fg, light ? .055f : .03f);
    float g = 0;
    for (int k = 0; k < 2; k++) { float d = hypotf((x - lamp[k]) * .8f, y - ly - 2); g = MAX(g, 1 - d / 30); }
    g = g > 0 ? g * g : 0;
    c = px_mix(c, warm, (light ? .10f : .085f) * g + px_bayer(x, y) * .012f);
    px_set(p, x, y, px_pack(c));
  }
  for (int k = 0; k < 2; k++) {
    int x = lamp[k];
    px_rect(p, x, ly + 6, 1, 4, HEX(0x8a5a34)); px_rect(p, x - 1, ly + 9, 3, 1, HEX(0x8a5a34));
    for (int j = 0; j < 4; j++) px_rect(p, x - 1 - j / 2, ly + j, 3 + j / 2 * 2, 1, j == 3 ? HEX(0xffe2a8) : HEX(0xf0c48a));
    px_set(p, x, ly + 4, HEX(0xfff4c2)); px_set(p, x, ly + 5, HEX(0xffd98a));
  }
}

static void render(Shelf *s, double t) {
  Px *p = s->p, *q = px_new(p->w, p->h);
  px_clear(p, 0);
  int W = p->w, mx = me_x(s), span = MIN(W - 12, LOGO_W + 5 + NAME_W + 8 + PM_W + 30), bx = (W - span) / 2;
  px_clear(q, 0);
  wall(s, span, bx);
  board(p, bx, TOP, span);
  for (int r = 0; r < s->rows; r++) board(p, 1, TOP + 3 + (r + 1) * ROW - 2, W - 2);
  name(p, mx - 8 - NAME_W, TOP - 14, s->met ? t : 9);
  logo(q, mx - 8 - NAME_W - 5 - LOGO_W, TOP - 14, s->met ? t : 9);
  for (int k = 0; k < s->n; k++) if (s->book[k].open <= 0) book(s, k);
  for (int k = 0; k < s->n; k++) if (s->book[k].open > 0) book(s, k);
  if (s->here) {
    double a = t - s->at;
    PxRig r;
    int Y = TOP - PM_H;
    switch (s->st) {
    case HELLO: r = px_rig(PM_WAVE, t, s->lx, s->ly); break;
    case JOY: r = px_rig(PM_JOY, a, 0, 0); break;
    case LAND: r = px_rig(PM_STAND, 0, 0, 0); r.up = a < .12 ? -3 : a < .2 ? -1 : 0; r.eye = PE_HAPPY; r.lips = PL_LAUGH; if (a < .12) { r.hand[0][0] = -3; r.hand[1][0] = 13; } break;
    default: r = px_rig(PM_STAND, t, s->lx, s->ly); r.lips = PL_SMILE;
      if (s->over >= 0) { const Book *b = &s->book[s->over]; int k = b->x + BACK / 2 > mx + 5; r.ly = 1; r.hand[k][0] = k ? 14 : -4; r.hand[k][1] = 12 - r.up; }
    }
    if (r.up > Y - (px_hat ? 5 : 1)) { int cut = r.up - MAX(0, Y - (px_hat ? 5 : 1)); r.up -= cut; for (int k = 0; k < 2; k++) { r.foot[k][1] = MAX(0, r.foot[k][1] - cut); r.hand[k][1] += cut; } }
    px_rig_draw(q, mx, Y, &r, FALSE, NULL, NULL);
    if (s->st == JOY) for (int k = 0; k < 4; k++) { double g = fmod(a * 1.2 + k * .25, 1); px_set(q, mx + (k & 1 ? 14 + k : -4 - k), TOP - 5 - lround(g * 14), px_brand[k]); }
  }
  if (od_theme_light()) px_outline(q);
  for (int i = 0; i < p->w * p->h; i++) if (q->d[i]) p->d[i] = q->d[i];
  px_free(q);
  if (s->over < 0 && !s->idle) return;
  char *say = s->over >= 0 ? g_strdup_printf("%s · %s", s->book[s->over].ext, s->fam[s->book[s->over].family].name) : g_strdup(s->idle);
  if (s->over >= 0) for (char *c = say; *c && *c != ' '; c++) *c = g_ascii_toupper(*c);
  char *fits = px_text_fit(say, W - 4);
  px_text(p, (W - px_text_width(fits)) / 2, p->h - PX_LINE - 1, fits, HEX(od_theme_hex(s->over >= 0 ? 0xffffff : 0x9a9a9a)), FALSE);
  g_free(fits); g_free(say);
}

static void step(GtkWidget *w, Shelf *s) {
  if (!s->p) return;
  gboolean moves = od_animations_enabled(w);
  double t = moves ? (g_get_monotonic_time() - s->t0) / 1e6 : 9, dt = CLAMP(t - s->now, 0, .1);
  s->now = t;
  for (int k = 0; k < s->n; k++) { double to = k == s->over, go = moves ? dt * 5.5 : 1; Book *b = &s->book[k]; b->open = b->open < to ? MIN(to, b->open + go) : MAX(to, b->open - go); }
  if ((s->st == HELLO && t - s->at > 2) || (s->st == JOY && t - s->at > 1.1) || (s->st == LAND && t - s->at > .6)) { s->st = s->st == LAND ? HELLO : STAND; s->at = t; }
  render(s, t);
  size_t n = (size_t)s->p->w * s->p->h * 4;
  if (memcmp(s->last, s->p->d, n)) { memcpy(s->last, s->p->d, n); gtk_widget_queue_draw(w); }
}

static gboolean grow(gpointer d) {
  GtkWidget *w = d;
  Shelf *s = shelf(w);
  if (s) gtk_widget_set_size_request(w, -1, height_of(s) * OD_PX);
  return G_SOURCE_REMOVE;
}

static void fit(GtkWidget *w, GdkRectangle *a, Shelf *s) {
  int cw = MAX(44, a->width / OD_PX), h;
  if (cw != s->width) arrange(s, cw);
  h = height_of(s);
  gtk_widget_get_size_request(w, NULL, &a->height);
  if (a->height != h * OD_PX) g_idle_add_full(G_PRIORITY_HIGH_IDLE, grow, g_object_ref(w), g_object_unref);
  if (s->p && s->p->w == cw && s->p->h == h) return;
  px_free(s->p); g_free(s->last);
  s->p = px_new(cw, h);
  s->last = g_new0(guint32, (gsize)cw * h);
  if (gtk_widget_get_mapped(w)) step(w, s);
}

static int left_of(GtkWidget *w, Shelf *s) { return (gtk_widget_get_allocated_width(w) - s->p->w * OD_PX) / 2; }
static gboolean draw(GtkWidget *w, cairo_t *cr, Shelf *s) { if (s->p) px_paint(cr, s->p, left_of(w, s), 0); return FALSE; }
static gboolean tick(gpointer w) { step(w, shelf(w)); return G_SOURCE_CONTINUE; }
static void mapped(GtkWidget *w, Shelf *s) {
  s->t0 = g_get_monotonic_time(); s->now = 0; s->met = TRUE; s->at = .3; s->st = HELLO; s->over = -1;
  if (!s->timer && od_animations_enabled(w)) s->timer = g_timeout_add(45, tick, w);
  step(w, s);
}
static void unmapped(GtkWidget *w, Shelf *s) { if (s->timer) g_source_remove(s->timer); s->timer = 0; s->over = -1; for (int k = 0; k < s->n; k++) s->book[k].open = 0; }
static void shelf_free(gpointer d) { Shelf *s = d; if (s->timer) g_source_remove(s->timer); px_free(s->p); g_free(s->last); g_free(s->book); g_free(s->idle); g_free(s); }

static gboolean on_him(Shelf *s, int x, int y) { int m = me_x(s); return s->here && x >= m - 2 && x < m + PM_W + 2 && y >= TOP - PM_H - 1 && y < TOP; }

static int book_at(Shelf *s, int x, int y) {
  for (int pass = 0; pass < 2; pass++) for (int k = 0; k < s->n; k++) {
    const Book *b = &s->book[k];
    if (!pass && k != s->over) continue;
    int G = ground(b), at = shown_x(s, k);
    if (y <= G && y > G - HIGH - 2 && x >= at && x < at + shown_w(b)) return k;
  }
  return -1;
}

static gboolean motion(GtkWidget *w, GdkEventMotion *e, Shelf *s) {
  if (!s->p) return FALSE;
  int x = (e->x - left_of(w, s)) / OD_PX, y = e->y / OD_PX, m = me_x(s);
  s->lx = x < m - 8 ? -1 : x > m + PM_W + 8 ? 1 : 0;
  s->ly = y > TOP + 3 ? 1 : y < TOP - PM_H ? -1 : 0;
  s->over = book_at(s, x, y);
  GdkCursor *c = on_him(s, x, y) ? gdk_cursor_new_from_name(gtk_widget_get_display(w), "pointer") : NULL;
  gdk_window_set_cursor(e->window, c);
  g_clear_object(&c);
  if (!od_animations_enabled(w)) step(w, s);
  return FALSE;
}
static gboolean leave(GtkWidget *w, GdkEventCrossing *e, Shelf *s) { s->over = -1; s->lx = s->ly = 0; if (!od_animations_enabled(w)) step(w, s); return FALSE; }
static gboolean press(GtkWidget *w, GdkEventButton *e, Shelf *s) {
  if (!s->p || e->type != GDK_BUTTON_PRESS || e->button != 1 || !on_him(s, (e->x - left_of(w, s)) / OD_PX, e->y / OD_PX)) return FALSE;
  if (s->st == LAND || (s->st == JOY && s->now - s->at < .9)) return TRUE;
  s->st = JOY; s->at = s->now;
  return TRUE;
}

GtkWidget *od_shelf_new(const OdShelfFamily *f, int n, const char *idle) {
  GtkWidget *w = gtk_event_box_new();
  Shelf *s = g_new0(Shelf, 1);
  GArray *a = g_array_new(FALSE, TRUE, sizeof(Book));
  GString *all = g_string_new(NULL);
  for (int i = 0; i < n; i++) {
    char **e = g_strsplit(f[i].exts, "  ", -1);
    for (char **c = e; *c; c++) {
      if (strlen(*c) > 5) continue;
      Book b = {.family = i};
      g_strlcpy(b.ext, *c, sizeof b.ext);
      b.h = MAX((int)strlen(b.ext) * 4 + 3, 15) + px_hash(a->len, 12) % 3;
      b.h = MIN(b.h, HIGH); b.full = HIGH - 1;
      g_array_append_val(a, b);
    }
    g_string_append_printf(all, "%s: %s\n", f[i].name, f[i].exts);
    g_strfreev(e);
  }
  s->n = a->len; s->book = (Book *)g_array_free(a, FALSE);
  s->fam = f; s->nf = n; s->idle = g_strdup(idle);
  s->over = -1; s->here = TRUE;
  gtk_event_box_set_visible_window(GTK_EVENT_BOX(w), FALSE);
  AtkObject *acc = gtk_widget_get_accessible(w);
  atk_object_set_name(acc, "Docs");
  atk_object_set_description(acc, all->str);
  g_string_free(all, TRUE);
  g_object_set_data_full(G_OBJECT(w), "od-shelf", s, shelf_free);
  arrange(s, 170);
  gtk_widget_set_size_request(w, -1, height_of(s) * OD_PX);
  gtk_widget_add_events(w, GDK_BUTTON_PRESS_MASK | GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
  g_signal_connect(w, "size-allocate", G_CALLBACK(fit), s);
  g_signal_connect(w, "draw", G_CALLBACK(draw), s);
  g_signal_connect(w, "map", G_CALLBACK(mapped), s);
  g_signal_connect(w, "unmap", G_CALLBACK(unmapped), s);
  g_signal_connect(w, "motion-notify-event", G_CALLBACK(motion), s);
  g_signal_connect(w, "leave-notify-event", G_CALLBACK(leave), s);
  g_signal_connect(w, "button-press-event", G_CALLBACK(press), s);
  return w;
}

void od_shelf_here(GtkWidget *w, gboolean here) {
  Shelf *s = shelf(w);
  if (s->here == here) return;
  s->here = here;
  if (here) { s->st = LAND; s->at = s->now; }
  if (gtk_widget_get_mapped(w)) step(w, s);
}

gboolean od_shelf_seat(GtkWidget *w, GtkWidget *rel, int *x, int *y) {
  Shelf *s = shelf(w);
  return s->p && gtk_widget_get_mapped(w) && gtk_widget_translate_coordinates(w, rel, left_of(w, s) + me_x(s) * OD_PX, (TOP - PM_H) * OD_PX, x, y);
}

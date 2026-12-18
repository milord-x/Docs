#include "theme.h"
#include "nauryz.h"
#include "sun.h"
#include "words.h"
#include "hint.h"
#include "i18n.h"
#include "ui.h"
#include <math.h>
#include <string.h>

#define SKY 0x1497e0
#define SKY_DEEP 0x0a78c0
#define GOLD 0xffc800
#define GOLD_DEEP 0xe39b00
#define GOLD_LIGHT 0xffe680
#define TASSEL 0xff3b3b

static void put(Px *p, int x, int y, guint32 c, PxLight l, gpointer d) { px_set(p, x, y, l ? l(HEX(c), x, y, d) : HEX(c)); }

typedef struct { char ch; guint32 c; } Pal;
static void art(Px *p, int x, int y, const char *a, const Pal *pal, gboolean flip, PxLight l, gpointer d) {
  int w = strcspn(a, "\n");
  for (int i = 0, j = 0; *a; a++) {
    if (*a == '\n') { j++; i = 0; continue; }
    for (const Pal *q = pal; q->ch; q++) if (q->ch == *a) { put(p, x + (flip ? w - 1 - i : i), y + j, q->c, l, d); break; }
    i++;
  }
}

static float far_hill(float rx, int h) { return h * (.25f + .045f * sinf(rx * .043f + 1.1f) + .025f * sinf(rx * .11f + .4f)); }
static float near_hill(float rx, int h) { return h * (.12f + .045f * sinf(rx * .029f - .5f) + .018f * sinf(rx * .085f + 2)); }

typedef struct { int x, base; gboolean big; } Yurt;
static int yurts(int gx, int gy, int gw, int gh, Yurt *y) {
  int mid = gx + gw / 2, n = 0, bottom = gy + gh;
  if (gh < 26) return 0;
  int rx = gw * .22f;
  y[n++] = (Yurt){mid + rx, bottom - (int)near_hill(rx, gh) + 1, gh > 44};
  rx = -gw * .31f;
  if (gw > 110) y[n++] = (Yurt){mid + rx, bottom - (int)far_hill(rx, gh) + 1, FALSE};
  return n;
}

static Rgb shade_out(Rgb c, const NzView *v, float far) {
  c = px_mix(c, v->low, far);
  return px_mix(c, px_rgb(0x07120f), (1 - v->lum) * .82f);
}

static void yurt(const NzView *v, const Yurt *y) {
  static const char big[] =
    ".......kKk.......\n"
    ".....wwkKkws.....\n"
    "...wwwwrwwwrss...\n"
    "..wwwwrwwwwwrss..\n"
    ".wwwwrwwwwwwwrss.\n"
    "ccccccccccccccccc\n"
    "YbYbYbYbYbYbYbYbY\n"
    ".wwwwwwDDDwwwwss.\n"
    ".wwwwwwDYDwwwwss.\n"
    ".wwwwwwDDDwwwwss.\n"
    ".wwwwwwDDDwwwwss.";
  static const char small[] =
    "....kKk....\n"
    "..wwwwwws..\n"
    ".wwwwwwwss.\n"
    "ccccccccccc\n"
    "YbYbYbYbYbY\n"
    ".wwwDDwwss.\n"
    ".wwwDDwwss.";
  const char *a = y->big ? big : small;
  int w = strcspn(a, "\n"), rows = 1;
  for (const char *c = a; *c; c++) rows += *c == '\n';
  int x0 = y->x - w / 2, y0 = y->base - rows;
  gboolean flip = v->sunx < y->x;
  float far = y->big ? 0 : .30f;
  for (int i = 0, j = 0; *a; a++) {
    if (*a == '\n') { j++; i = 0; continue; }
    guint32 c = 0;
    switch (*a) {
    case 'w': c = 0xf6f3ea; break;
    case 's': c = 0xc9c3b4; break;
    case 'k': c = 0x6a4a2a; break;
    case 'K': c = 0x9a7040; break;
    case 'r': c = 0xb9ad96; break;
    case 'c': c = 0xc0303a; break;
    case 'Y': c = GOLD; break;
    case 'b': c = SKY; break;
    case 'D': c = 0xd0602a; break;
    }
    if (c) {
      Rgb q = px_rgb(c);
      if (v->caps > .3f && j < (y->big ? 5 : 3) && (*a == 'w' || *a == 's' || *a == 'r')) q = px_rgb(0xffffff);
      int X = x0 + (flip ? w - 1 - i : i);
      if (X >= v->x && X < v->x + v->w) px_set(v->p, X, y0 + j, px_pack(shade_out(q, v, far)));
    }
    i++;
  }
}

void nz_steppe(const NzView *v) {
  int bottom = v->y + v->h;
  for (int layer = 0; layer < 2; layer++) for (int x = 0; x < v->w; x++) {
    int X = v->x + x;
    float rx = x - v->w / 2.f, top = layer ? near_hill(rx, v->h) : far_hill(rx, v->h);
    int n = (int)top;
    for (int j = 0; j < n; j++) {
      int Y = bottom - 1 - j, down = n - 1 - j;
      Rgb c;
      if (!layer) c = px_mix(px_rgb(0x7cc46a), px_rgb(0x5aa85a), down > 3);
      else {
        guint32 r = px_hash(X * 3 + 7, Y);
        c = px_rgb(down < 1 ? 0x8fe070 : (r & 7) == 0 ? 0x3e9e3c : 0x52bf46);
        float bloom = MIN(1, (j < n - 2 ? (float)(n - j) / n : 0) * 1.4f) * (1 - v->caps * .8f);
        if ((r >> 4 & 63) < 9 * bloom && down > 1) c = px_rgb((r >> 10 & 7) == 0 ? 0xffd23c : (r >> 10 & 7) == 1 ? 0xffffff : 0xff3b30);
      }
      if (v->caps > .05f) {
        float high = 1 - (float)down / MAX(1, n), patch = chance((X + 900) / 3, (Y + 300) / 2 + layer * 77);
        if ((down < 1 && v->caps > .3f) || patch < v->caps * .55f * high * high) c = px_rgb(down < 1 || patch < .1f ? 0xf4f8ff : 0xdde8f4);
      }
      float far = layer ? 0 : .18f + .22f * (1 - (float)down / MAX(1, n));
      px_set(v->p, X, Y, px_pack(shade_out(c, v, far)));
    }
  }
  Yurt y[2];
  int n = yurts(v->x, v->y, v->w, v->h, y);
  for (int i = n - 1; i >= 0; i--) yurt(v, &y[i]);
}

static void crane(const Glass *g, int x, int y, int dir, int wing, Rgb c) {
  static const char a[3][3][10] = {
    {"...#.....", "....#....", "#########"},
    {".........", "...###...", "#########"},
    {".........", ".........", "#########"},
  };
  static const char down[2][10] = {"....#....", "...#....."};
  for (int j = 0; j < 3; j++) for (int i = 0; i < 9; i++) if (a[wing][j][i] == '#') sky_mix(g, x + (dir > 0 ? i : 8 - i), y + j - 2, c, .92f);
  if (wing == 2) for (int j = 0; j < 2; j++) for (int i = 0; i < 9; i++) if (down[j][i] == '#') sky_mix(g, x + (dir > 0 ? i : 8 - i), y + 1 + j, c, .92f);
}

void nz_sky(const Glass *g, const Wx *w) {
  const float *v = w->v;
  float clear = (1 - ss(.45f, .9f, v[WX_COVER])) * (1 - v[WX_FOG]);
  if (g->sun && clear > .05f) {
    double turn = g->t * .05;
    for (int k = 0; k < 12; k++) {
      double a = turn + k * G_PI / 6;
      int len = k & 1 ? 4 : 7;
      for (int r = 0; r < len; r++) {
        float d = 9 + r, fade = (1 - (float)r / len) * .55f * clear * (k & 1 ? .7f : 1);
        int X = lroundf(g->sunx + .5f + cos(a) * d), Y = lroundf(g->suny + .5f + sin(a) * d);
        if (fade > px_bayer(X, Y) * .5f) sky_mix(g, X, Y, px_rgb(0xffe27a), fade);
      }
    }
  }
  if (g->night > .4f || !wx_flyable(w) || v[WX_RAIN] > .05f || v[WX_COVER] > .8f) return;
  enum { SLOT = 47 };
  int n = (int)(g->t / SLOT);
  if (chance(n, 2201) < .25f) return;
  float a = g->t - n * (double)SLOT, way = a * 8 - 30;
  int dir = px_hash(n, 2203) & 1 ? 1 : -1, many = 5 + (px_hash(n, 2205) % 3) * 2;
  float lead = g->y + g->h * (.14f + .16f * chance(n, 2207));
  Rgb c = px_mix(px_rgb(0x2a2f45), g->top, .25f);
  for (int k = 0; k < many; k++) {
    int row = (k + 1) / 2, side = k & 1 ? -1 : 1;
    float x = dir > 0 ? g->x + way - row * 11 : g->x + g->w - way + row * 11, y = lead + side * row * 4 + sinf(g->t * 1.1f + k) * .8f;
    int wing = ((int)(g->t * 5) + k * 2) % 4;
    crane(g, x, y, dir, wing == 3 ? 1 : wing, c);
  }
}

void nz_near(const Glass *g, const Wx *w) {
  Yurt y[2];
  int n = yurts(g->x, g->y, g->w, g->h, y), f = (int)(g->t * 8);
  float wind = w->v[WX_WIND], wet = w->v[WX_RAIN];
  for (int i = 0; i < n; i++) {
    int top = y[i].base - (y[i].big ? 11 : 7);
    for (int k = 0; k < (y[i].big ? 6 : 4); k++) {
      double q = fmod(g->t * .22 + k / (y[i].big ? 6. : 4.), 1);
      int X = y[i].x + lround(sin(q * 6 + k + i) * 1.2 + q * q * (6 + wind * 14)), Y = top - 1 - q * (y[i].big ? 14 : 9);
      air_mix(g, X, Y, px_mix(px_rgb(0xd8dbe4), g->low, .2f), (1 - q) * .55f * (.45f + .55f * g->lum));
    }
    if (g->night > .3f) for (int j = 0; j < (y[i].big ? 4 : 2); j++) for (int k = -1; k <= (y[i].big ? 1 : 0); k++)
      air_mix(g, y[i].x + k, y[i].base - 1 - j, px_rgb(j == (y[i].big ? 3 : 1) ? 0xffb347 : 0xffd27a), g->night * .9f);
  }
  if (n && y[0].big && g->night > .3f && wet < .3f && w->v[WX_STORM] < .1f) {
    int x = y[0].x + 13, b = y[0].base;
    float k = g->night;
    for (int j = -6; j < 3; j++) for (int i = -7; i < 8; i++) {
      float d = hypotf(i, j * 1.6f);
      if (d < 7) air_mix(g, x + i, b - 1 + j, px_rgb(0xff8a2a), k * .30f * floorf((1 - d / 7) * 4 + px_bayer(x + i, b + j)) / 4);
    }
    for (int i = -2; i <= 2; i++) air_mix(g, x + i, b, px_rgb(0x5a3418), k);
    for (int i = -2; i <= 2; i++) {
      int hgt = 6 - abs(i) * 2 + (px_hash(i + 3, f / 2) % 3) - 1;
      for (int j = 0; j < hgt; j++) air_mix(g, x + i, b - 1 - j, px_rgb(j == hgt - 1 ? 0xff5a1f : j > hgt / 2 ? 0xffa21f : 0xffe27a), k);
    }
    for (int s = 0; s < 3; s++) { double q = fmod(g->t * .9 + s * .33, 1); air_mix(g, x + lround(sin(q * 9 + s) * 1.5), b - 5 - q * 7, px_rgb(0xffc04a), (1 - q) * k); }
  }
}

void nz_tulips(Px *p, int x, int y, PxLight l, gpointer d) {
  static const char a[] =
    "..r.r...y.y..\n"
    "..rRr...yYy..\n"
    "..rrr.r.yyy..\n"
    "...g.rRr.g...\n"
    "...g.rrr.g...\n"
    "..Gg..g.gG...\n"
    ".GGg..g.g.GG.\n"
    "..Gg.Gg.g....\n"
    "...gGGg.g....\n"
    "..wwwwwwwww..\n"
    "..wbbbbbbbs..\n"
    "...wYwYwYs...\n"
    "...wwwwwws...\n"
    "...wwwwwws...\n"
    "....wwwws....";
  static const Pal pal[] = {{'r', 0xff2d3f}, {'R', 0xff8a96}, {'y', GOLD}, {'Y', GOLD}, {'g', 0x2fbf4a}, {'G', 0x1f8a3c}, {'w', 0xffffff}, {'s', 0xc9ced8}, {'b', SKY}, {0}};
  art(p, x, y - 15, a, pal, FALSE, l, d);
}

void nz_bloom(Px *p, int x, int y, double u, PxLight l, gpointer d) {
  if (u <= 0) return;
  int X = x + 11, Y = y - 16;
  for (int j = 0; j < 4; j++) put(p, X, Y + 3 + j, 0x2fbf4a, l, d);
  put(p, X + 1, Y + 5, 0x1f8a3c, l, d);
  if (u < .5) { put(p, X, Y + 1, 0x9fe08a, l, d); put(p, X, Y + 2, 0x9fe08a, l, d); return; }
  static const char open[] = "w.w\nwyw\nwww";
  static const Pal pal[] = {{'w', 0xffffff}, {'y', GOLD}, {0}};
  art(p, X - 1, Y, open, pal, FALSE, l, d);
}

void nz_treat(Px *p, int x, int y, PxLight l, gpointer d) {
  static const char dish[] =
    "........aa..........\n"
    ".......aAaa.........\n"
    "......aAaaAa........\n"
    ".....aAaaAaaa.......\n"
    "....aaAaaaAaAa......\n"
    "..wwwwwwwwwwwwwwww..\n"
    "...cbcbcbcbcbcbcb...\n"
    ".....cccccccccc.....";
  static const char bowl[] =
    "hWWWWWWWh.\n"
    "hhhhhhhhh.\n"
    "hYhYhYhYh.\n"
    ".hhhhhhh..\n"
    "...HHH....";
  static const Pal pal[] = {{'a', 0xd28a2a}, {'A', 0xf4c060}, {'w', 0xffffff}, {'c', 0x9aa3b5}, {'b', SKY}, {'W', 0xf6f1e2}, {'h', 0x9a5a2a}, {'H', 0x6a3e1e},
                            {'k', 0x5a3418}, {'Y', GOLD}, {'l', 0xc98a4a}, {0}};
  art(p, x, y - 8, dish, pal, FALSE, l, d);
  art(p, x + 21, y - 5, bowl, pal, FALSE, l, d);
}

void nz_dombra(Px *p, int x, int y, PxLight l, gpointer d) {
  static const char a[] =
    "....n....\n"
    "...s.s...\n"
    "..pkkp...\n"
    "...kk....\n"
    "..pkkp...\n"
    "...kk....\n"
    "...dW....\n"
    "...dW....\n"
    "...fW....\n"
    "...dW....\n"
    "...dW....\n"
    "...fW....\n"
    "...dW....\n"
    "...dW....\n"
    "...fW....\n"
    "...dW....\n"
    "..ddWd...\n"
    "..dlWld..\n"
    ".dllWlld.\n"
    ".lllWlld.\n"
    "llllWllld\n"
    "lllgWglld\n"
    "llllWllld\n"
    "llllWllDD\n"
    ".lllWlDD.\n"
    ".llllDDD.\n"
    "..lDDDD..\n"
    "...DDD...";
  static const Pal pal[] = {{'n', 0x8a8a8a}, {'s', 0xd0d0d0}, {'p', 0xf0f0f0}, {'k', 0x5a3418}, {'d', 0x9a6a3a}, {'f', 0xd8c080}, {'W', 0xe8e8e8},
                            {'l', 0xd9a066}, {'D', 0xa86a34}, {'g', 0x3a2010}, {0}};
  art(p, x, y, a, pal, FALSE, l, d);
}

static const char *const horn[5] = {"..YY..YY..", ".Y..YY..Y.", ".Y.Y..Y.Y.", "..Y.YY.Y..", "....YY...."};

void nz_band(Px *p, int x, int y, int w, double t, gboolean (*skip)(int, int, gpointer), PxLight l, gpointer d) {
  double glint = fmod(t * 14, w + 140) - 20;
  for (int j = 0; j < 7; j++) for (int i = 0; i < w; i++) {
    int X = x + i, Y = y + j;
    if (skip && skip(X, Y, d)) continue;
    guint32 c = j == 0 || j == 6 ? (j ? GOLD_DEEP : GOLD) : horn[j - 1][(i + 4000 - w / 2) % 10] == 'Y' ? GOLD : SKY;
    if ((c == GOLD || c == GOLD_DEEP) && fabs(i - j * .6 - glint) < 1.6) c = 0xfff4c0;
    put(p, X, Y, c, l, d);
  }
  for (int i = 0; i < w; i++) {
    if ((i + 4000 - w / 2) % 10 != 5) continue;
    int X = x + i + (sin(t * 1.3 + i * .37) > .6 ? 1 : 0);
    if (skip && (skip(X, y + 7, d) || skip(X, y + 9, d))) continue;
    put(p, X, y + 7, GOLD, l, d); put(p, X, y + 8, TASSEL, l, d); put(p, X, y + 9, TASSEL, l, d);
    if ((i / 10) & 1) put(p, X, y + 10, 0xc4102a, l, d);
  }
}

void nz_bunting(Px *p, int x, int y, int w, double t, PxLight l, gpointer d) {
  static const guint32 flag[4] = {SKY, GOLD, 0xffffff, TASSEL};
  for (int i = 1; i < w - 1; i++) put(p, x + i, y + 1, 0xb8ab8a, l, d);
  for (int k = 0; 2 + k * 5 + 4 <= w - 1; k++) {
    int at = x + 2 + k * 5, flutter = sin(t * 1.7 + k * 1.3) > .85;
    guint32 c = flag[k & 3];
    for (int i = 0; i < 4; i++) put(p, at + i, y + 2, c, l, d);
    put(p, at + 1 + flutter, y + 3, c, l, d); put(p, at + 2 + flutter, y + 3, c, l, d);
  }
}

static const char emblem[] =
  ".....kkkkk.....\n"
  "...kkllGlbkk...\n"
  "..kllbbGbbbbk..\n"
  ".klGbbYYYbbGbk.\n"
  ".klbGYGsGGGbbk.\n"
  "klbbYsGsGsGbbbk\n"
  "klbYGGGGGGGObbk\n"
  "kGGYssGsGssOGGk\n"
  "klBYGGGGGGGOBBk\n"
  "kBBBGsGsGsOBBBk\n"
  ".kBBGGGsGOOBBk.\n"
  ".kBGBBOOOBBOBk.\n"
  "..kBBBBGBBBBk..\n"
  "...kkBBGBBkk...\n"
  ".....kkkkk.....";

void nz_emblem(Px *p, int x, int y, double shine, float glow) {
  static const Pal pal[] = {{'k', 0x14161c}, {'G', GOLD}, {'O', GOLD_DEEP}, {'Y', GOLD_LIGHT}, {'b', SKY}, {'B', SKY_DEEP}, {'s', 0x9ee6ff}, {'l', 0x6fd0ff}, {0}};
  art(p, x, y, emblem, pal, FALSE, NULL, NULL);
  for (int j = 0; j < NZ_EMBLEM; j++) for (int i = 0; i < NZ_EMBLEM; i++) {
    guint32 c = px_get(p, x + i, y + j);
    if (!c || c == HEX(0x14161c)) continue;
    Rgb v = px_rgb(c);
    if (glow > 0) v = px_mix(v, (Rgb){1, 1, 1}, glow * .18f * (c == HEX(GOLD) || c == HEX(GOLD_LIGHT)));
    float band = fabsf((i + j) - (float)(shine * 44 - 8));
    if (shine > 0 && shine < 1 && band < 2.2f) v = px_mix(v, (Rgb){1, 1, 1}, band < 1 ? .75f : .35f);
    px_set(p, x + i, y + j, px_pack(v));
  }
}

void nz_screen(Px *p, int x, int y, int w, int h, double t) {
  static const char sun[] =
    ".....G.....\n"
    ".....G.....\n"
    "..G.YYY.G..\n"
    "...YGsGG...\n"
    "..YGGGGGO..\n"
    "GGYsGsGsOGG\n"
    "..YGGGGGO..\n"
    "...GGsGO...\n"
    "..G.OOO.G..\n"
    ".....G.....\n"
    ".....G.....";
  static const Pal pal[] = {{'Y', GOLD_LIGHT}, {'G', GOLD}, {'O', GOLD_DEEP}, {'s', 0x9ee6ff}, {0}};
  for (int j = 0; j < h; j++) {
    Rgb c = px_mix(px_rgb(0x0a3a8a), px_rgb(0x38c0ff), (float)j / h);
    if (j > h * .7f) c = px_mix(c, px_rgb(0xffd27a), ((float)j / h - .7f) * 2.2f);
    for (int i = 0; i < w; i++) px_set(p, x + i, y + j, px_pack(c));
  }
  gboolean big = w >= 28 && h >= 17;
  int rise = h >= 17 ? 3 - (int)fmin(t * 3, 3) : 0;
  art(p, big ? x + 2 : x + (w - 11) / 2, y + (h - 11) / 2 + rise, sun, pal, FALSE, NULL, NULL);
  for (int i = 0; i < w; i++) px_set(p, x + i, y + h - 1, horn[0][(i + (int)(t * 4)) % 10] == 'Y' ? HEX(GOLD) : HEX(0x1f8a3c));
  if (big) px_text(p, x + w - 14, y + (h - 7) / 2 - 1 - ((int)(t * 3) % 6 == 0), "22", HEX(0xffffff), FALSE);
}

typedef struct { GtkWidget *w; guint timer; double born, hover_at; gboolean over, on; Px *px; } Btn;

#define PAD 4
#define SIDE (NZ_EMBLEM + 2 * PAD)

static double now_s(void) { return g_get_monotonic_time() / 1e6; }

static gboolean btn_draw(GtkWidget *w, cairo_t *cr, Btn *b) {
  int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), c = SIDE / 2;
  double t = now_s() - b->born, x0 = floor((W - SIDE * OD_PX) / 2.), y0 = floor((H - SIDE * OD_PX) / 2.);
  gboolean moving = od_animations_enabled(w), press = gtk_widget_get_state_flags(w) & GTK_STATE_FLAG_ACTIVE;
  int lift = b->over && !press ? 1 : 0;
  Px *p = b->px;
  px_clear(p, 0);
  for (int j = 0; j < SIDE; j++) for (int i = 0; i < SIDE; i++) { float d = hypotf(i - c, j - c + lift); if (d > 7.5f && d < 8.5f) px_set(p, i, j, HEX(b->on ? GOLD_LIGHT : GOLD)); }
  for (int k = 0; k < 8; k++) {
    double a = k * G_PI / 4 + G_PI / 8 + (moving && (b->over || b->on) ? t * .2 : 0);
    for (int r = 9; r < 11; r++) px_set(p, c + lround(cos(a) * r), c - lift + lround(sin(a) * r), HEX(GOLD));
  }
  double glow = b->over ? .95 : b->on ? .7 : moving ? .22 + .4 * (.5 - .5 * cos(t * 2 * G_PI / 3)) : .4;
  cairo_push_group(cr);
  px_paint(cr, p, x0, y0);
  cairo_pop_group_to_source(cr);
  cairo_paint_with_alpha(cr, glow);
  px_clear(p, 0);
  double cycle = b->over ? fmod(now_s() - b->hover_at, 2.4) / 1.1 : fmod(t, 5.2) / 1.1;
  nz_emblem(p, PAD, PAD - lift + (press ? 1 : 0), moving ? cycle : 0, b->over);
  if (gtk_widget_has_visible_focus(w)) for (int k = 0; k < 44; k += 2) {
    double a = k * 2 * G_PI / 44;
    px_set(p, c + lround(cos(a) * 10), c + lround(sin(a) * 10), HEX(od_theme_light() ? 0x15171c : 0xffffff));
  }
  px_paint(cr, p, x0, y0);
  return TRUE;
}

static gboolean btn_tick(gpointer data) {
  Btn *b = data;
  gtk_widget_queue_draw(b->w);
  return G_SOURCE_CONTINUE;
}

static void btn_hint(Btn *b) {
  b->on = sky_dress() == SKY_NAURYZ;
  od_hint_set(b->w, _("Наурыз"), NULL, _("Встретить весну по-казахски"));
}

static void btn_map(GtkWidget *w, Btn *b) {
  btn_hint(b);
  if (!b->timer && od_animations_enabled(w)) b->timer = g_timeout_add(70, btn_tick, b);
}
static void btn_unmap(GtkWidget *w, Btn *b) { if (b->timer) g_source_remove(b->timer); b->timer = 0; }

static gboolean btn_cross(GtkWidget *w, GdkEventCrossing *e, Btn *b) {
  if (e->detail == GDK_NOTIFY_INFERIOR) return FALSE;
  b->over = e->type == GDK_ENTER_NOTIFY;
  if (b->over) b->hover_at = now_s();
  gtk_widget_queue_draw(w);
  return FALSE;
}

static void btn_free(gpointer d) { Btn *b = d; if (b->timer) g_source_remove(b->timer); px_free(b->px); g_free(b); }
static void btn_clicked(GtkWidget *w, Btn *b) { btn_hint(b); gtk_widget_queue_draw(w); }

GtkWidget *nz_button_new(void) {
  Btn *b = g_new0(Btn, 1);
  b->w = gtk_button_new();
  b->px = px_new(SIDE, SIDE);
  b->born = now_s();
  gtk_widget_set_size_request(b->w, SIDE * OD_PX, SIDE * OD_PX);
  gtk_widget_set_halign(b->w, GTK_ALIGN_START);
  gtk_widget_set_valign(b->w, GTK_ALIGN_END);
  gtk_widget_set_can_focus(b->w, TRUE);
  gtk_widget_set_no_show_all(b->w, TRUE);
  gtk_style_context_add_class(gtk_widget_get_style_context(b->w), "od-nauryz");
  od_css_add(".od-nauryz { padding: 0; margin: 0; min-width: 0; min-height: 0; border: none; background: none; box-shadow: none; outline: none; }");
  gtk_widget_add_events(b->w, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
  g_object_set_data_full(G_OBJECT(b->w), "od-nauryz", b, btn_free);
  g_signal_connect(b->w, "draw", G_CALLBACK(btn_draw), b);
  g_signal_connect(b->w, "map", G_CALLBACK(btn_map), b);
  g_signal_connect(b->w, "unmap", G_CALLBACK(btn_unmap), b);
  g_signal_connect(b->w, "enter-notify-event", G_CALLBACK(btn_cross), b);
  g_signal_connect(b->w, "leave-notify-event", G_CALLBACK(btn_cross), b);
  g_signal_connect_after(b->w, "clicked", G_CALLBACK(btn_clicked), b);
  btn_hint(b);
  nz_button_update(b->w);
  return b->w;
}

void nz_button_update(GtkWidget *w) {
  Btn *b = g_object_get_data(G_OBJECT(w), "od-nauryz");
  gboolean days = sky_nauryz_days() && sky_dress() != SKY_NAURYZ;
  if (days != gtk_widget_get_visible(w)) gtk_widget_set_visible(w, days);
  if (days) gtk_widget_set_sensitive(w, TRUE);
  if (b && days) { btn_hint(b); gtk_widget_queue_draw(w); }
}

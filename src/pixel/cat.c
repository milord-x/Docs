#include "cat.h"
#include <math.h>

#define FUR HEX(0x17181e)
#define SOFT HEX(0xe9ecf4)
#define PINK HEX(0xff8fa8)
#define LID HEX(0x8b92a3)
enum { OX = 8, OY = 8, PW = 40, PH = 26 };

static void set(Px *p, int x, int y, guint32 c) { px_set(p, OX + x, OY + y, c); }
static void row(Px *p, int x0, int x1, int y, guint32 c) { for (int x = x0; x <= x1; x++) set(p, x, y, c); }
static void pic(Px *p, int x, int y, const char *a) {
  static const PxPal pal[] = {{'#', FUR}, {'w', SOFT}, {'p', PINK}, {'r', HEX(0xff2d3f)}, {'d', HEX(0xc4102a)}, {'y', HEX(0xffc800)}, {0}};
  px_art(p, OX + x, OY + y, a, pal, FALSE, NULL, NULL);
}

typedef enum { EYES_OPEN, EYES_SHUT, EYES_GLAD } Eyes;

static void head(Px *p, int x, int y, Eyes eyes, const CatLook *l, int mouth, int ear) {
  static const char a[] =
    "#.......#\n"
    "##.....##\n"
    "#p#####p#\n"
    "#########\n"
    "#########\n"
    "#########\n"
    "##wwpww##\n"
    ".##www##.";
  pic(p, x, y, a);
  if (ear) { set(p, x + (ear > 0 ? 8 : 0), y, 0); set(p, x + (ear > 0 ? 9 : -1), y + 1, FUR); }
  for (int k = 0; k < 2; k++) {
    int e = x + 1 + k * 5;
    if (eyes == EYES_OPEN) {
      int pupil = l->look_x < 0 ? 0 : l->look_x > 0 ? 1 : !k;
      for (int j = 0; j < 2; j++) for (int i = 0; i < 2; i++) set(p, e + i, y + 4 + j, i == pupil && j == (l->look_y >= 0) ? HEX(0x0a0a0c) : l->eye);
    } else if (eyes == EYES_SHUT) row(p, e, e + 1, y + 5, LID);
    else { set(p, e - (k == 0), y + 5, LID); set(p, e + (k == 0 ? 0 : 0), y + 4, LID); set(p, e + 1, y + 4 + (k == 0 ? 0 : 0), LID); set(p, e + 1 + (k == 1), y + 5, LID); }
  }
  if (mouth == 1) row(p, x + 4, x + 4, y + 8, PINK);
  if (mouth >= 2) { row(p, x + 3, x + 5, y + 7, HEX(0x7a1430)); for (int j = 8; j < 6 + mouth; j++) row(p, x + 3, x + 5, y + j, HEX(0x7a1430)); row(p, x + 3, x + 5, y + 6 + mouth, PINK); row(p, x + 2, x + 6, y + 7 + mouth, SOFT); }
  if (l->takiya) { row(p, x + 2, x + 6, y + 2, HEX(0x1497e0)); row(p, x + 3, x + 5, y + 1, HEX(0x1497e0)); set(p, x + 3, y + 2, HEX(0xffc800)); set(p, x + 5, y + 2, HEX(0xffc800)); set(p, x + 4, y + 1, HEX(0xffc800)); set(p, x + 4, y, HEX(0xff3b3b)); }
  if (l->cap) { row(p, x + 2, x + 6, y + 2, HEX(0xffffff)); row(p, x + 3, x + 6, y + 1, HEX(0xff2d3f)); row(p, x + 4, x + 6, y, HEX(0xff2d3f)); row(p, x + 6, x + 7, y - 1, HEX(0xffffff)); }
}

static void tail(Px *p, int x, int y, double t, double wild) {
  double s = sin(t * (1.3 + wild * 3)) * (1.4 + wild);
  for (int k = 0; k < 9; k++) {
    double u = k / 8.;
    int X = x + lround(u * 3.2 - u * u * 2 + s * u * u), Y = y - lround(k * .95);
    set(p, X, Y, k > 7 ? SOFT : FUR); if (k < 8) set(p, X + 1, Y, FUR);
  }
}

static void sitting(Px *p, gboolean paw) {
  static const char body[] =
    "..rryrr.....\n"
    "..#www###...\n"
    "..#www####..\n"
    "..##w######.\n"
    "..##.######.\n"
    "..##.#######\n"
    "..ww.ww.####";
  pic(p, 0, 8, body);
  if (paw) { row(p, 2, 3, 12, 0); row(p, 2, 3, 13, 0); row(p, 2, 3, 14, 0); row(p, 2, 4, 11, FUR); }
}

static void loaf(Px *p, double breath) {
  static const int l[7] = {11, 8, 7, 7, 7, 7, 7}, r[7] = {16, 18, 19, 20, 20, 20, 19};
  for (int j = 0; j < 7; j++) row(p, l[j], r[j], 8 + j, FUR);
  if (breath > 0) row(p, 12, 16, 7, FUR);
}

void cat_draw(Px *out, int x, int ground, CatDo what, double t, double a, const CatLook *l) {
  Px *p = px_new(PW, PH);
  px_clear(p, 0);
  int f = (int)(t * 8), blink = f % 43 < 2 || f % 43 == 4, ear = f % 71 == 3 || f % 71 == 4 ? 1 : f % 97 == 5 ? -1 : 0;
  Eyes eyes = l->purr ? EYES_GLAD : blink ? EYES_SHUT : EYES_OPEN;
  double breath = sin(t * 1.9);
  switch (what) {
  case CAT_SIT: case CAT_WATCH: case CAT_N: {
    CatLook q = *l;
    if (what == CAT_WATCH) { q.look_y = -1; ear = f % 9 == 0 ? 1 : 0; }
    tail(p, 11, 13, t, what == CAT_WATCH ? 1 : l->purr ? .3 : 0);
    sitting(p, FALSE);
    head(p, 0, l->press, eyes, &q, 0, ear);
    break;
  }
  case CAT_WASH: {
    static const int at[8][2] = {{2, 8}, {1, 7}, {0, 6}, {0, 5}, {0, 4}, {0, 4}, {0, 5}, {1, 7}};
    int k = (int)(a * 9) % 8, lick = (int)(a / 1.8) & 1 ? (int)(a * 5) & 1 : 0;
    gboolean mouth = fmod(a, 3.6) > 2;
    tail(p, 11, 13, t, 0);
    sitting(p, TRUE);
    head(p, 0, k > 2 && k < 6 && !mouth, EYES_SHUT, l, 0, 0);
    int X = mouth ? 2 : at[k][0], Y = mouth ? 8 - lick : at[k][1];
    for (int j = Y + 2; j < 12; j++) row(p, X + (j > 9), X + 1 + (j > 9), j, FUR);
    row(p, X, X + 1, Y, SOFT); row(p, X, X + 1, Y + 1, SOFT);
    if (mouth && lick) set(p, 4, 8, PINK);
    break;
  }
  case CAT_LICK: {
    int k = (int)(a * 5) & 3, down = a < .25 ? 2 : 4;
    tail(p, 11, 13, t, 0);
    sitting(p, FALSE);
    head(p, 4, down + (k == 1), EYES_SHUT, l, k == 2 ? 0 : 1, 0);
    break;
  }
  case CAT_YAWN: {
    int open = a < .35 || a > 1.6 ? 2 : 3;
    tail(p, 11, 13, t, 0);
    sitting(p, FALSE);
    head(p, 0, -1, EYES_SHUT, l, open, 0);
    break;
  }
  case CAT_STRETCH: {
    double u = a < .4 ? a / .4 : a > 2.1 ? MAX(0, (2.6 - a) / .5) : 1;
    int high = lround(4 * u);
    for (int i = 3; i < 19; i++) { double k = (i - 3) / 15.; int top = lround(10 - high * k * k * 1.2 - 2 * sin(k * G_PI) * (1 - u)), low = i < 7 ? 13 : 13 - lround((2 + high * .3) * k); for (int j = top; j <= low; j++) set(p, i, j, FUR); }
    for (int j = 9; j < 15; j++) { row(p, 13, 14, j, j == 14 ? SOFT : FUR); row(p, 16, 18, j, FUR); if (j == 14) row(p, 16, 17, j, SOFT); }
    row(p, -4 + (u < .5) * 3, 2, 14, SOFT); row(p, 0, 4, 13, FUR);
    for (int k = 0; k < 7; k++) set(p, 18 + (k > 2) + (k > 5), 9 - high - k, k == 6 ? SOFT : FUR), set(p, 19 + (k > 2), 9 - high - k, FUR);
    head(p, -2, 6, u > .6 ? EYES_SHUT : eyes, l, u > .8 && a < 1.6 ? 2 : 0, 0);
    break;
  }
  case CAT_PAT: {
    int k = (int)(a * 8) & 3;
    static const int reach[4][2] = {{-2, 12}, {-4, 11}, {-5, 12}, {-3, 13}};
    tail(p, 11, 13, t, 1);
    sitting(p, TRUE);
    head(p, -1, 1, EYES_OPEN, l, 0, 0);
    int X = reach[k][0], Y = reach[k][1];
    for (int i = X; i < 3; i++) { double u = (i - X) / (double)(3 - X); int y = lround(Y + (10 - Y) * u); set(p, i, y, i < X + 2 ? SOFT : FUR); set(p, i, y + 1, i < X + 2 ? SOFT : FUR); }
    break;
  }
  case CAT_EAT: {
    int k = (int)(a * 5) & 1;
    tail(p, 11, 13, t, .3);
    sitting(p, FALSE);
    head(p, -3, 5 + k, EYES_SHUT, l, 0, 0);
    break;
  }
  case CAT_LIE: {
    loaf(p, breath);
    for (int k = 0; k < 8; k++) { int up = k > 4 ? lround((k - 4) * (.4 + .5 * sin(t * 1.1))) : 0; set(p, 20 + k / 2 + (k > 5), 14 - MAX(0, up) - (k > 2), k > 5 ? SOFT : FUR); set(p, 20 + k / 2, 13 - MAX(0, up), k > 5 ? SOFT : FUR); }
    row(p, 0, 8, 14, FUR); row(p, 0, 2, 14, SOFT); row(p, 5, 7, 14, SOFT);
    head(p, 0, 6 + l->press, l->purr ? EYES_GLAD : f % 43 < 3 ? EYES_SHUT : EYES_OPEN, l, 0, ear);
    break;
  }
  case CAT_SLEEP: {
    loaf(p, breath);
    head(p, 1, 7, EYES_SHUT, l, 0, f % 113 == 7 ? 1 : 0);
    for (int i = 9; i < 21; i++) { set(p, i, 14, HEX(0x24262e)); set(p, i, 13 + (i < 11), HEX(0x24262e)); }
    row(p, 8, 10, 14, SOFT);
    break;
  }
  }
  int dx = x - OX, dy = ground - CAT_H - OY;
  for (int j = 0; j < PH; j++) for (int i = 0; i < PW; i++) {
    guint32 c = px_get(p, i, j);
    if (!c || c == FUR || c == HEX(0x24262e)) {
      gboolean top = c && !px_get(p, i, j - 1), side = c && !px_get(p, i + 1, j);
      if (top || side) c = px_pack(px_mix(px_rgb(c), l->edge, top ? .62f : .30f));
    }
    if (c) px_set(out, dx + i, dy + j, c);
  }
  px_free(p);
}

gboolean cat_hit(int x, int ground, CatDo what, int px, int py) {
  int i = px - x, j = py - ground + CAT_H;
  if (j < -1 || j > CAT_H) return FALSE;
  if (what == CAT_LIE || what == CAT_SLEEP) return i >= -1 && i < 22 && j >= (i < 10 ? 5 : 7);
  if (what == CAT_STRETCH) return i >= -4 && i < 21 && j >= 3;
  return i >= -1 && i < 13;
}

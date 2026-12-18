#include "theme.h"
#include "pixel/figure.h"
#include "pixel/px.h"
#include "logo.h"
#include "mode.h"
#include "ui.h"
#include <math.h>
#include <string.h>

typedef struct {
  OdFigure kind;
  Px *p;
  guint32 *last;
  guint timer;
  gboolean hover, busy;
  gint64 t0, since, played;
  GtkWidget *owner;
  int cell;
} Fig;

#define W HEX(0xffffff)
#define G HEX(0x9aa3b2)
#define D HEX(0x4b5262)
#define K HEX(0x000000)
#define B px_brand[0]
#define N px_brand[1]
#define Y px_brand[2]
#define R px_brand[3]

static const struct { int w, h; } size[OD_FIG_N] = {
  {26, 24}, {6, 6}, {7, 5}, {20, 16}, {20, 16}, {20, 16}, {20, 16}, {22, 22}, {20, 16}, {22, 16}, {44, 23}, {22, 20}, {26, 24}, {20, 16}, {26, 24}, {44, 23}, {30, 22}, {38, 22}, {26, 25}, {34, 22}, {36, 22},
};

static Fig *fig(GtkWidget *w) { return g_object_get_data(G_OBJECT(w), "od-fig"); }

static void ring(Px *p, double cx, double cy, double r, double in, guint32 c) {
  for (int y = 0; y < p->h; y++) for (int x = 0; x < p->w; x++) { double d = hypot(x + .5 - cx, y + .5 - cy); if (d < r && d >= in) px_set(p, x, y, c); }
}

static void sliders(Px *p, double t, double h) {
  double k = h >= 0 ? 3.2 : .5;
  for (int i = 0; i < 3; i++) {
    int y = 2 + i * 5, at = lround(7.5 + 6.5 * sin(t * k + i * 2.1));
    px_rect(p, 1, y + 1, 18, 1, D);
    px_rect(p, 1, y + 1, at, 1, px_brand[i == 2 ? 3 : i]);
    px_rect(p, at, y, 4, 3, W);
    px_rect(p, at + 3, y, 1, 3, G);
  }
}

static void palette(Px *p, double t, double h) {
  static const char a[] =
    "....wwwwwwww....\n"
    "..wwwwwwwwwwww..\n"
    ".wwwwwwwwwwwwww.\n"
    ".wwwwwwwwwwwwwww\n"
    "wwwwwwwwwwwwwwww\n"
    "wwwwwwwwwwwwwwww\n"
    "wwwwwwwwwwwwwwww\n"
    "wwwwwwwwww...www\n"
    ".wwwwwwwww...ww.\n"
    ".wwwwwwwwwwwww..\n"
    "..wwwwwwwwwg....\n"
    "....wwwwwgg.....";
  static const PxPal pal[] = {{'w', W}, {'g', G}, {0}};
  static const int at[4][2] = {{3, 5}, {6, 2}, {10, 3}, {5, 8}};
  px_art(p, 0, 3, a, pal, FALSE, NULL, NULL);
  int turn = h >= 0 ? (int)(h * 6) : 0;
  for (int i = 0; i < 4; i++) px_rect(p, at[i][0], at[i][1] + 2, 2, 2, px_brand[(i + turn) & 3]);
  double q = h >= 0 ? fmod(h * 1.5, 4) : 0;
  int i = (int)q, j = (i + 1) & 3, dy = lround(-2.5 * fabs(sin((q - i) * G_PI)));
  double u = od_ease_in_out(q - i);
  int bx = h >= 0 ? lround(at[i][0] + (at[j][0] - at[i][0]) * u) + 2 : 13, by = h >= 0 ? lround(at[i][1] + (at[j][1] - at[i][1]) * u) + 2 + dy : 6 + (int)(t * 1.2) % 2;
  px_set(p, bx, by, px_brand[(i + turn) & 3]); px_set(p, bx + 1, by - 1, px_brand[(i + turn) & 3]);
  px_set(p, bx + 1, by, K);
  px_set(p, bx + 2, by - 2, G); px_set(p, bx + 2, by - 1, K);
  for (int s = 3; s < 7; s++) { px_set(p, bx + s, by - s, s == 3 ? G : Y); px_set(p, bx + s, by - s + 1, K); }
}

static void book(Px *p, double t, double h) {
  double q = h >= 0 ? fmod(h * 1.4, 1) : 0;
  px_rect(p, 1, 2, 9, 12, W); px_rect(p, 10, 2, 9, 12, W);
  px_rect(p, 0, 3, 1, 12, B); px_rect(p, 19, 3, 1, 12, R); px_rect(p, 1, 14, 18, 1, G);
  px_rect(p, 9, 2, 1, 12, G); px_rect(p, 10, 2, 1, 12, HEX(0xd5dae4));
  int n = (int)(t * 5) % 60;
  for (int i = 0; i < 5; i++) {
    px_rect(p, 3, 4 + i * 2, i == 4 ? 3 : 5, 1, i ? G : K);
    px_rect(p, 12, 4 + i * 2, h >= 0 ? 5 : CLAMP(n - i * 6, 0, i == 3 ? 3 : 5), 1, i == 1 ? N : G);
  }
  if (h >= 0) {
    double a = q * G_PI;
    int tip = lround(cos(a) * 9), up = lround(sin(a) * 3);
    for (int s = 0; s <= abs(tip); s++) {
      int x = 9 + (tip > 0 ? s + 1 : -s), y = 2 - up * s / MAX(1, abs(tip));
      px_rect(p, x, y, 1, 12, s == abs(tip) ? G : HEX(0xeef1f7));
    }
  }
}

static void folder(Px *p, double t, double h) {
  int open = h >= 0 ? MIN(3, (int)(h * 14)) : 0;
  px_rect(p, 1, 3, 7, 2, Y); px_rect(p, 1, 5, 18, 10, D);
  static const guint32 strip[3] = {HEX(0x1e90ff), HEX(0x00e05a), HEX(0xff2d3f)};
  for (int i = 0; i < 3; i++) {
    double a = h >= 0 ? fabs(sin(MAX(0, h - i * .14) * 3.2)) : 0;
    int y = 5 - lround(a * 4) - open / 2;
    px_rect(p, 3 + i * 5, y, 4, 9, HEX(0xdfe4ee));
    px_rect(p, 3 + i * 5, y, 4, 1, strip[i]);
    px_rect(p, 4 + i * 5, y + 2, 2, 1, G);
  }
  int top = 7 + open;
  for (int y = top; y < 15; y++) px_rect(p, 1, y, 18, 1, y == 14 ? G : W);
  px_rect(p, 13, 12, 4, 1, Y);
}

static void lock(Px *p, double t, double h) {
  int up = 0;
  if (h >= 0) { double q = fmod(h, 1.5); up = q < .18 ? 1 : q < .6 ? 3 : q < .7 ? 1 : 0; }
  for (int y = 0; y < 7; y++) { px_rect(p, 6, 2 + y - up, 2, 1, W); if (!(up && y > 3)) px_rect(p, 12, 2 + y - up, 2, 1, G); }
  px_rect(p, 7, 1 - MIN(up, 1), 6, 2, W);
  px_rect(p, 4, 7, 12, 9, W); px_rect(p, 14, 7, 2, 9, G);
  guint32 c = h >= 0 ? up ? R : N : N;
  px_rect(p, 9, 9, 2, 3, c); px_rect(p, 9, 12, 2, 2, K);
  if (h < 0 && (int)(t * 2) % 5 == 0) px_rect(p, 9, 9, 2, 3, HEX(0x00803a));
  if (h >= 0 && !up) { static const int s[4][2] = {{1, 6}, {18, 6}, {2, 12}, {18, 13}}; for (int i = 0; i < 4; i++) if ((int)(h * 8 + i) & 1) px_set(p, s[i][0], s[i][1], N); }
}

static void keys(Px *p, double t, double h) {
  px_rect(p, 0, 3, 22, 13, W); px_rect(p, 0, 15, 22, 1, G);
  int tick = (int)(t * (h >= 0 ? 9 : 1.2));
  for (int r = 0; r < 3; r++) for (int c = 0; c < 5; c++) {
    gboolean down = px_hash(tick, 3) % 15 == (guint)(r * 5 + c) || (h >= 0 && px_hash(tick, 8) % 15 == (guint)(r * 5 + c));
    guint32 col = down ? px_brand[px_hash(tick, 5) & 3] : D;
    px_rect(p, 1 + c * 4 + (r == 1), 5 + r * 3 + (down ? 1 : 0), 3, down ? 1 : 2, col);
  }
  px_rect(p, 6, 14, 10, 1, D);
  if (h >= 0) { double a = fmod(h * 1.6, 1); px_rect(p, 4 + px_hash(tick / 5, 2) % 13, 2 - (int)(a * 3), 2, 1, px_brand[(tick / 5) & 3]); }
}

static void plug(Px *p, double t, double h) {
  int gap = h >= 0 ? (fmod(h, 1.4) < .5 ? 3 - (int)(fmod(h, 1.4) * 6) : 0) : 3 + ((int)(t * 1.5) & 1);
  px_rect(p, 0, 7, 3, 2, G); px_rect(p, 3, 4, 5, 8, W); px_rect(p, 7, 4, 1, 8, G);
  px_rect(p, 8, 5, 2, 2, Y); px_rect(p, 8, 9, 2, 2, Y);
  px_rect(p, 10 + gap, 4, 5, 8, W); px_rect(p, 10 + gap, 5, 1, 2, K); px_rect(p, 10 + gap, 9, 1, 2, K);
  px_rect(p, 15 + gap, 7, 20, 2, G);
  if (!gap) { int f = (int)(h * 10) & 1; static const int s[6][2] = {{8, 1}, {12, 1}, {6, 14}, {10, 14}, {14, 2}, {13, 13}}; for (int i = 0; i < 6; i++) if ((i + f) & 1) px_set(p, s[i][0], s[i][1], px_brand[i & 3]); }
}

static void face(Px *p, double t, double h, gboolean busy, int lx, double played) {
  static const char a[] = "wwww..\nwwwwg.\nwwwwww\nwwwwww\nwwwwww\nwwwwww";
  static const PxPal pal[] = {{'w', W}, {'g', G}, {0}};
  px_art(p, 0, 0, a, pal, FALSE, NULL, NULL);
  int f = (int)(t * 8), look = busy ? (int[]){-1, 0, 1, 0}[f / 3 & 3] : CLAMP(lx, -1, 1), l = look > 0 ? 2 : 1, q = look < 0 ? 3 : 4;
  if (played < 1.6) {
    int up = (int)(played * 8) & 1;
    px_set(p, 1, 2 + up, K); px_set(p, 4, 2 + up, K);
    px_set(p, 1, 4, px_brand[3]); px_rect(p, 2, 5, 2, 1, K); px_set(p, 4, 4, px_brand[3]);
    return;
  }
  if (f % 29 == 0 && !busy) return;
  px_set(p, l, 3, K); px_set(p, q, 3, K);
  if (h >= 0 && !busy) { px_set(p, 2, 5, R); px_set(p, 3, 5, R); }
}

static void dots(Px *p, double t, gboolean busy) {
  if (!busy) { for (int i = 0; i < 3; i++) px_set(p, 1 + i * 2, 2, HEX(0x8d96a6)); return; }
  static const int over[5][2] = {{0, 0}, {0, -1}, {1, -1}, {2, -1}, {2, 0}};
  int f = (int)(t * 11), phase = f % 6, n = f / 6, seat[3] = {0, 1, 2};
  for (int i = 0; i < n % 6; i++) { int a = i & 1, x = seat[a]; seat[a] = seat[a + 1]; seat[a + 1] = x; }
  int a = n % 6 & 1, s = MIN(phase, 4);
  guint32 c[3] = {W, px_brand[n / 6 & 3], HEX(0x8d96a6)};
  for (int i = 0; i < 3; i++) {
    int x = 1 + i * 2, y = 2;
    if (i == a) { x += over[s][0]; y += over[s][1]; }
    else if (i == a + 1) { x -= over[s][0]; y -= over[s][1]; }
    px_set(p, x, y, c[seat[i]]);
  }
}

static void mascot(Px *p, Fig *f, double t, double h, int lx, int ly) {
  double c = fmod(t, 21), played = f->played ? (g_get_monotonic_time() - f->played) / 1e6 : 9;
  PxPose q = PM_STAND;
  if (f->busy) q = PM_THINK;
  else if (played < 1.1 || h >= 0) q = PM_JOY;
  else if (c > 3 && c < 5) q = PM_WAVE;
  else if (c > 9 && c < 12) q = PM_WALK;
  else if (c > 15 && c < 18) q = PM_THINK;
  int come = (int)((c - 9) * 16 / 3), x = 7 + (q != PM_WALK ? 0 : come < 4 ? come : come < 12 ? 8 - come : come - 16);
  px_rect(p, x, 23, 11, 1, HEX(od_theme_hex(0x202020)));
  px_mascot(p, x, 6, q, q == PM_JOY ? (played < 1.1 ? played : h) : q == PM_WALK ? come / 8. + .001 : t, lx, ly, q == PM_WALK && come >= 4 && come < 12, NULL, NULL);
  if (q == PM_JOY) for (int k = 0; k < 4; k++) { double a = fmod(t * 1.3 + k * .25, 1); static const int sx[4] = {1, 24, 3, 22}; px_set(p, sx[k], 12 - a * 11, px_brand[k]); }
  if (q == PM_THINK) { int n = (int)(t * 3) % 4; for (int k = 0; k < n; k++) px_rect(p, 14 + k * 3, 4 - k, 1 + (k == 2), 1 + (k == 2), px_brand[k]); }
}

static void faint(Px *p, double t, double h) {
  px_rect(p, 1, 21, 28, 1, HEX(od_theme_hex(0x262626)));
  Px *m = px_new(PM_W + 6, PM_H + 5);
  px_clear(m, 0);
  int hat = px_hat;
  px_hat = 0;
  px_mascot(m, 3, 4, PM_FAINT, 0, 0, 0, FALSE, NULL, NULL);
  px_hat = hat;
  int twitch = h >= 0 ? (int)(h * 9) & 1 : (int)(t * 6) % 26 == 0, breath = (int)(t * 1.6) & 1;
  for (int y = 0; y < m->h; y++) for (int x = 0; x < m->w; x++) {
    guint32 c = px_get(m, x, y);
    if (!c) continue;
    int to = 2 + (m->h - 1 - y), down = 7 + x;
    if (y >= 18) down -= twitch;
    if (down > 20) continue;
    if (x == 3 && y > 11 && y < 16 && breath) down--;
    px_set(p, to, down, c);
  }
  px_free(m);
  if (hat == 1) { px_rect(p, 25, 18, 4, 2, R); px_set(p, 28, 17, W); px_rect(p, 24, 20, 5, 1, W); }
  for (int k = 0; k < 4; k++) {
    double a = t * 2.6 + k * G_PI_2;
    int x = lround(17 + 6.5 * cos(a)), y = lround(3 + 1.8 * sin(a));
    px_set(p, x, y, px_brand[k]);
    if (sin(a) > 0) px_set(p, x + 1, y, px_brand[k]);
  }
}

static void printer(Px *p, double t, double h) {
  double q = fmod(t * (h >= 0 ? 1 : .42), 1.25);
  px_rect(p, 0, 21, 38, 1, HEX(od_theme_hex(0x262626)));
  int out = q < 1 ? (int)(q * 10) : 10;
  px_rect(p, 22, 2, 10, 6, HEX(0xdfe4ee)); px_rect(p, 23, 3, 6, 1, G); px_rect(p, 23, 5, 8, 1, G);
  px_rect(p, 19, 8, 16, 8, W); px_rect(p, 19, 15, 16, 1, G); px_rect(p, 34, 8, 1, 8, G);
  px_rect(p, 21, 12, 12, 1, K);
  for (int i = 0; i < 4; i++) px_set(p, 21 + i * 2, 10, (int)(t * 6) % 4 == i || q >= 1 ? px_brand[i] : D);
  for (int j = 0; j < MIN(out, 8); j++) {
    int line = out - 1 - j;
    px_rect(p, 22, 12 + j, 10, 1, W);
    if (line >= 0 && line % 2 == 1) px_rect(p, 23, 12 + j, line == 7 ? 4 : 8, 1, px_brand[line / 2 & 3]);
  }
  if (out) { px_rect(p, 21, 12, 1, 1, K); px_rect(p, 32, 12, 1, 1, K); px_rect(p, 22, 12 + MIN(out, 8), 10, 1, G); }
  px_mascot(p, 4, 4, q >= 1 || h >= 0 ? PM_JOY : PM_STAND, q >= 1 ? (q - 1) * 4 : t, 1, 0, FALSE, NULL, NULL);
}

static void rescue(Px *p, double t, double h) {
  int up = lround(sin(t * 2) * 1.2);
  px_mascot(p, 6, 5 + up, h >= 0 ? PM_JOY : PM_WAVE, h >= 0 ? h : t, 0, 0, FALSE, NULL, NULL);
  px_rect(p, 0, 22, 26, 3, 0);
  for (int x = 0; x < 22; x++) {
    double d = (x - 10.5) / 11;
    int y = 15 + up + lround(3 * sqrt(MAX(0, 1 - d * d)));
    guint32 c = ((x + 1) / 4) & 1 ? R : W;
    px_rect(p, 1 + x, y, 1, 3, c);
    px_set(p, 1 + x, y + 2, c == R ? HEX(0xc4102a) : G);
  }
  for (int x = 0; x < 26; x++) { int w = lround(sin(x * .9 + t * 3)); px_rect(p, x, 21 + w, 1, 4 - w, w > 0 ? HEX(0x6db8ff) : B); if ((x + (int)(t * 4)) % 9 == 0) px_set(p, x, 23, W); }
}

static void lens(Px *p, double t, double h) {
  px_rect(p, 0, 21, 34, 1, HEX(od_theme_hex(0x262626)));
  px_rect(p, 18, 2, 15, 18, HEX(0xdfe4ee));
  double q = fmod(t * (h >= 0 ? .9 : .35), 1) * 4;
  int row = (int)q, x = 20 + lround((q - row) * 9), y = 4 + row * 4;
  for (int i = 0; i < 4; i++) { int n = i == 3 ? 6 : 11, done = i < row ? n : i == row ? CLAMP(x - 20, 0, n) : 0; px_rect(p, 20, 5 + i * 4, n, 1, G); px_rect(p, 20, 5 + i * 4, done, 1, px_brand[i]); }
  int me = 2 + (x - 20) / 2;
  PxRig r = px_rig(PM_HOLD, t, -1, CLAMP(row - 1, -1, 1));
  r.up = 0; r.hand[0][0] = me + 10 - (x - 5); r.hand[0][1] = y + 6 - 4;
  if (h >= 0) { r.eye = PE_HAPPY; r.lips = PL_LAUGH; }
  px_rig_draw(p, me, 4, &r, TRUE, NULL, NULL);
  static const int o[12][2] = {{1, 0}, {2, 0}, {3, 0}, {4, 1}, {4, 2}, {4, 3}, {3, 4}, {2, 4}, {1, 4}, {0, 3}, {0, 2}, {0, 1}};
  for (int i = 0; i < 12; i++) px_set(p, x - 2 + o[i][0], y - 1 + o[i][1], K);
  for (int i = 0; i < 3; i++) px_set(p, x - 3 - i, y + 4 + i, i ? HEX(0xff8a1f) : K);
}

static void pen(Px *p, double t, double h) {
  static const gint8 way[26] = {17, 15, 12, 10, 9, 10, 13, 15, 16, 14, 12, 12, 14, 16, 16, 14, 13, 14, 16, 16, 15, 14, 15, 16, 15, 14};
  px_rect(p, 0, 21, 36, 1, HEX(od_theme_hex(0x262626)));
  int n = MIN(17, (int)(fmod(t * (h >= 0 ? 1 : .45), 1.4) * 17));
  px_rect(p, 18, 18, 17, 1, D);
  for (int i = 0; i < n; i++) { int a = way[i], b = i ? way[i - 1] : a; for (int y = MIN(a, b); y <= MAX(a, b); y++) px_set(p, 18 + i, y, B); }
  int x = 18 + MIN(n, 16), y = way[MIN(n, 16)], me = 1 + (x - 18) / 3;
  PxRig r = px_rig(PM_HOLD, t, -1, 1);
  r.up = 0; r.hand[0][0] = me + 10 - (x - 6); r.hand[0][1] = y - 5 - 4;
  if (n == 17 || h >= 0) { r.eye = PE_HAPPY; r.lips = PL_LAUGH; }
  px_rig_draw(p, me, 4, &r, TRUE, NULL, NULL);
  for (int i = 0; i < 9; i++) { int c = y - i * 3 / 4; px_set(p, x - i, c, i == 0 ? B : i == 1 ? G : i > 7 ? R : Y); if (i > 1) px_set(p, x - i, c - 1, i > 7 ? R : HEX(0xffe68a)); }
  px_set(p, x - 6, y - 5, W);
}

static void render(Fig *f, double t, double h, int lx, int ly) {
  Px *p = f->p;
  px_clear(p, 0);
  switch (f->kind) {
  case OD_FIG_HELLO: case OD_FIG_MASCOT: mascot(p, f, t, h, lx, ly); break;
  case OD_FIG_FACE: face(p, t, h, f->busy, lx, f->played ? (g_get_monotonic_time() - f->played) / 1e6 : 9); break;
  case OD_FIG_DOTS: dots(p, t, f->busy); break;
  case OD_FIG_SLIDERS: sliders(p, t, h); break;
  case OD_FIG_PALETTE: palette(p, t, h); break;
  case OD_FIG_BOOK: book(p, t, h); break;
  case OD_FIG_FOLDER: folder(p, t, h); break;
  case OD_FIG_ROBOT:
    px_mascot(p, 4, 5, h >= 0 ? PM_JOY : PM_STAND, h >= 0 ? h : t, lx, ly, FALSE, NULL, NULL);
    for (int k = 0; k < 4; k++) { static const int at[4][2] = {{0, -2}, {2, 0}, {0, 2}, {-2, 0}}; if (!(((int)(t * 4) + k) & 3)) px_set(p, 19 + at[k][0], 3 + at[k][1], px_brand[k]); }
    px_rect(p, 19, 2, 1, 3, W); px_rect(p, 18, 3, 3, 1, W);
    break;
  case OD_FIG_LOCK: lock(p, t, h); break;
  case OD_FIG_KEYS: keys(p, t, h); break;
  case OD_FIG_LOAD: case OD_FIG_WALK: {
    double span = p->w - PM_W - 4, c = floor(fmod(t * 6, 2 * span));
    gboolean back = c > span;
    px_rect(p, 0, 22, p->w, 1, HEX(od_theme_hex(0x262626)));
    px_mascot(p, 2 + (int)(back ? 2 * span - c : c), 5, h >= 0 ? PM_JOY : PM_WALK, h >= 0 ? h : floor(t * 6) / 8 + .001, 0, 0, back, NULL, NULL);
    break;
  }
  case OD_FIG_SAD: px_mascot(p, 4, 2, h >= 0 ? PM_WAVE : PM_SAD, t, lx, ly, FALSE, NULL, NULL); if (h < 0) { int a = (int)(t * 5) % 12; if (a < 7) px_set(p, 4 + 2, 9 + a, B); } break;
  case OD_FIG_CATCH: {
    double a = fmod(t * .8, 1);
    px_mascot(p, 7, 7, a > .8 ? PM_JOY : PM_WAVE, t, 0, -1, FALSE, NULL, NULL);
    if (a <= .8) { int y = a * 8 - 6; px_rect(p, 10, y, 5, 6, G); px_rect(p, 10, y, 5, 1, B); px_rect(p, 11, y + 2, 3, 1, K); }
    break;
  }
  case OD_FIG_PLUG: plug(p, t, h); break;
  case OD_FIG_FAINT: faint(p, t, h); break;
  case OD_FIG_PRINT: printer(p, t, h); break;
  case OD_FIG_RESCUE: rescue(p, t, h); break;
  case OD_FIG_LENS: lens(p, t, h); break;
  case OD_FIG_PEN: pen(p, t, h); break;
  default: ring(p, p->w / 2., p->h / 2., 5, 3, W);
  }
}

static void pointer(GtkWidget *w, int *lx, int *ly) {
  GtkWidget *top = gtk_widget_get_toplevel(w);
  GdkWindow *g = gtk_widget_get_window(top);
  int x, y, mx, my;
  *lx = *ly = 0;
  if (!g || !gtk_widget_translate_coordinates(w, top, gtk_widget_get_allocated_width(w) / 2, gtk_widget_get_allocated_height(w) / 2, &x, &y)) return;
  GdkSeat *seat = gdk_display_get_default_seat(gtk_widget_get_display(w));
  GdkDevice *dev = seat ? gdk_seat_get_pointer(seat) : NULL;
  if (!dev) return;
  gdk_window_get_device_position(g, dev, &mx, &my, NULL);
  if (mx < 0 || my < 0 || mx > gdk_window_get_width(g) || my > gdk_window_get_height(g)) return;
  *lx = mx < x - 50 ? -1 : mx > x + 50 ? 1 : 0;
  *ly = my < y - 60 ? -1 : my > y + 60 ? 1 : 0;
}

static void step(GtkWidget *w, Fig *f) {
  gint64 now = g_get_monotonic_time();
  double t = od_animations_enabled(w) ? (now - f->t0) / 1e6 : 1.2, h = f->hover ? (now - f->since) / 1e6 : -1;
  int lx = 0, ly = 0;
  if (f->kind == OD_FIG_MASCOT || f->kind == OD_FIG_HELLO || f->kind == OD_FIG_FACE || f->kind == OD_FIG_ROBOT || f->kind == OD_FIG_SAD) pointer(w, &lx, &ly);
  render(f, t, h, lx, ly);
  size_t n = (size_t)f->p->w * f->p->h * 4;
  if (memcmp(f->last, f->p->d, n)) { memcpy(f->last, f->p->d, n); gtk_widget_queue_draw(w); }
}

static gboolean tick(gpointer w) { step(w, fig(w)); return G_SOURCE_CONTINUE; }

static void run(GtkWidget *w) {
  Fig *f = fig(w);
  gboolean on = gtk_widget_get_mapped(w) && od_animations_enabled(w);
  if (on && !f->timer) f->timer = g_timeout_add(90, tick, w);
  if (!on && f->timer) { g_source_remove(f->timer); f->timer = 0; }
  if (gtk_widget_get_mapped(w)) step(w, f);
}

static void paint(cairo_t *cr, Px *p, double x, double y, int cell) {
  if (cell == OD_PX) { px_paint(cr, p, x, y); return; }
  cairo_surface_mark_dirty(p->s);
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, cell, cell);
  cairo_set_source_surface(cr, p->s, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
  cairo_rectangle(cr, 0, 0, p->w, p->h);
  cairo_fill(cr);
  cairo_restore(cr);
}

static gboolean draw(GtkWidget *w, cairo_t *cr, Fig *f) {
  int k = f->cell, x = (gtk_widget_get_allocated_width(w) - f->p->w * k) / 2, y = (gtk_widget_get_allocated_height(w) - f->p->h * k) / 2;
  if (od_theme_light()) {
    int cw = f->p->w, ch = f->p->h;
    Px *o = px_new(cw + 2, ch + 2);
    guint32 ink = HEX(od_theme_hex(0xc8c8c8)), floor_ = HEX(od_theme_hex(0x202020)), line = HEX(od_theme_hex(0x262626));
    px_clear(o, 0);
#define SOLID(X, Y) ({ guint32 c_ = px_get(f->p, X, Y); c_ && c_ != floor_ && c_ != line; })
    for (int j = -1; j <= ch; j++) for (int i = -1; i <= cw; i++) {
      guint32 c = px_get(f->p, i, j);
      if (c) px_set(o, i + 1, j + 1, c);
      if ((!c || c == floor_ || c == line) && (SOLID(i - 1, j) || SOLID(i + 1, j) || SOLID(i, j - 1) || SOLID(i, j + 1))) px_set(o, i + 1, j + 1, ink);
    }
#undef SOLID
    paint(cr, o, x - k, y - k, k);
    px_free(o);
    return FALSE;
  }
  paint(cr, f->p, x, y, k);
  return FALSE;
}

static void hover(GtkWidget *w, gboolean on) {
  Fig *f = fig(w);
  if (f->hover == on) return;
  f->hover = on;
  f->since = g_get_monotonic_time();
  if (od_animations_enabled(w)) step(w, f);
}
static gboolean enter(GtkWidget *w, GdkEventCrossing *e, gpointer d) { hover(w, e->type == GDK_ENTER_NOTIFY); return FALSE; }
static void owner_state(GtkWidget *o, GtkStateFlags old, GtkWidget *w) { hover(w, (gtk_widget_get_state_flags(o) & GTK_STATE_FLAG_PRELIGHT) != 0); }
static void mapped(GtkWidget *w, gpointer d) { run(w); }
static void unmapped(GtkWidget *w, Fig *f) { if (f->timer) g_source_remove(f->timer); f->timer = 0; f->hover = FALSE; }
static void fig_free(gpointer p) { Fig *f = p; if (f->timer) g_source_remove(f->timer); px_free(f->p); g_free(f->last); g_free(f); }

typedef struct { gboolean busy; gint64 t0; guint tick; } Dots;
#define DOT_STEP .42
static gboolean dots_draw(GtkWidget *w, cairo_t *cr, Dots *d) {
  GdkRGBA c;
  GtkStyleContext *sc = gtk_widget_get_style_context(w);
  gtk_style_context_get_color(sc, gtk_style_context_get_state(sc), &c);
  double ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w), gap = od_ui(9.5), r = od_ui(3.4), cx = ww / 2, cy = wh / 2;
  static const double shade[3] = {1, .62, .32};
  int at[3] = {0, 1, 2};
  double u = 0;
  int pair = -1;
  if (d->busy && d->t0) {
    double t = (g_get_monotonic_time() - d->t0) / 1e6 / DOT_STEP;
    long n = (long)t;
    for (long i = 0; i < n % 12; i++) { int p = i % 2, a = -1, b = -1; for (int k = 0; k < 3; k++) { if (at[k] == p) a = k; if (at[k] == p + 1) b = k; } at[a] = p + 1; at[b] = p; }
    pair = n % 2;
    u = t - n;
    u = u < .5 ? 4 * u * u * u : 1 - pow(-2 * u + 2, 3) / 2;
  }
  for (int k = 0; k < 3; k++) {
    double x = cx + (at[k] - 1) * gap, y = cy;
    if (pair >= 0 && (at[k] == pair || at[k] == pair + 1)) {
      int dir = at[k] == pair ? 1 : -1;
      double ang = G_PI * u, mid = cx + (pair - .5) * gap;
      x = mid - dir * cos(ang) * gap / 2;
      y = cy - dir * sin(ang) * gap * .55;
    }
    cairo_set_source_rgba(cr, c.red, c.green, c.blue, c.alpha * (d->busy ? shade[k] : .55));
    cairo_arc(cr, x, y, r, 0, 2 * G_PI);
    cairo_fill(cr);
  }
  return FALSE;
}
static gboolean dots_tick(GtkWidget *w, GdkFrameClock *fc, gpointer data) { gtk_widget_queue_draw(w); return G_SOURCE_CONTINUE; }
static void dots_set(GtkWidget *w, gboolean busy) {
  Dots *d = g_object_get_data(G_OBJECT(w), "od-dots");
  busy = busy && od_animations_enabled(w);
  if (d->busy == busy) return;
  d->busy = busy;
  if (busy) { d->t0 = g_get_monotonic_time(); d->tick = gtk_widget_add_tick_callback(w, dots_tick, NULL, NULL); }
  else if (d->tick) { gtk_widget_remove_tick_callback(w, d->tick); d->tick = 0; }
  gtk_widget_queue_draw(w);
}
static GtkWidget *dots_new(void) {
  GtkWidget *w = gtk_drawing_area_new();
  Dots *d = g_new0(Dots, 1);
  g_object_set_data_full(G_OBJECT(w), "od-dots", d, g_free);
  gtk_widget_set_size_request(w, od_ui(34), od_ui(22));
  gtk_style_context_add_class(gtk_widget_get_style_context(w), "od-plain-fig");
  g_signal_connect(w, "draw", G_CALLBACK(dots_draw), d);
  gtk_widget_set_halign(w, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
  return w;
}

static GtkWidget *plain(OdFigure kind) {
  if (kind == OD_FIG_DOTS) return dots_new();
  static const struct { OdFigure kind; const char *icon; int size; } as[] = {
    {OD_FIG_HELLO, "sparkles", 44}, {OD_FIG_FACE, "sparkles", 22}, {OD_FIG_SAD, "alert-triangle", 40}, {OD_FIG_CATCH, "folder-open", 40},
    {OD_FIG_FAINT, "alert-triangle", 40}, {OD_FIG_RESCUE, "lifebuoy", 40}, {OD_FIG_LENS, "search", 34}};
  GtkWidget *w = NULL;
  if (kind == OD_FIG_LOAD) { w = od_logo_new(120); od_logo_set_busy(w, TRUE); }
  for (guint i = 0; i < G_N_ELEMENTS(as); i++) if (as[i].kind == kind) { w = od_icon_new(as[i].icon, as[i].size); gtk_style_context_add_class(gtk_widget_get_style_context(w), "od-plain-fig"); }
  if (!w) { w = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0); gtk_widget_set_no_show_all(w, TRUE); }
  gtk_widget_set_halign(w, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
  return w;
}

static void restyled(GtkWidget *w, Fig *f) {
  int more = od_theme_light() ? 2 : 0;
  gtk_widget_set_size_request(w, (f->p->w + more) * f->cell, (f->p->h + more) * f->cell);
}

GtkWidget *od_figure_new(OdFigure kind) {
  if (!od_pixels_on()) return plain(kind);
  GtkWidget *w = gtk_drawing_area_new();
  Fig *f = g_new0(Fig, 1);
  f->kind = kind;
  f->cell = OD_PX;
  f->p = px_new(size[kind].w, size[kind].h);
  f->last = g_new0(guint32, (gsize)f->p->w * f->p->h);
  f->t0 = g_get_monotonic_time();
  gtk_widget_set_halign(w, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
  g_object_set_data_full(G_OBJECT(w), "od-fig", f, fig_free);
  gtk_widget_add_events(w, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
  restyled(w, f);
  g_signal_connect(w, "style-updated", G_CALLBACK(restyled), f);
  g_signal_connect(w, "draw", G_CALLBACK(draw), f);
  g_signal_connect(w, "enter-notify-event", G_CALLBACK(enter), NULL);
  g_signal_connect(w, "leave-notify-event", G_CALLBACK(enter), NULL);
  g_signal_connect_after(w, "map", G_CALLBACK(mapped), NULL);
  g_signal_connect(w, "unmap", G_CALLBACK(unmapped), f);
  return w;
}

void od_figure_busy(GtkWidget *w, gboolean busy) {
  if (g_object_get_data(G_OBJECT(w), "od-dots")) { dots_set(w, busy); return; }
  if (!fig(w)) { GtkStyleContext *c = gtk_widget_get_style_context(w); if (busy) gtk_style_context_add_class(c, "od-busy"); else gtk_style_context_remove_class(c, "od-busy"); return; }
  fig(w)->busy = busy; if (gtk_widget_get_mapped(w)) step(w, fig(w)); }
void od_figure_play(GtkWidget *w) { if (fig(w)) fig(w)->played = g_get_monotonic_time(); }
void od_figure_follow(GtkWidget *w, GtkWidget *owner) { if (fig(w)) g_signal_connect_object(owner, "state-flags-changed", G_CALLBACK(owner_state), w, 0); }

void od_figure_small(GtkWidget *w) {
  Fig *f = fig(w);
  if (!f) return;
  f->cell = 3;
  restyled(w, f);
  gtk_widget_queue_resize(w);
}

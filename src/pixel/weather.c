#include "weather.h"
#include <math.h>
#include <string.h>

Wx wx_make(int code, double cloud, double deg, double wind, double from, double depth) {
  Wx w = {{0}};
  float *v = w.v;
  int heavy = 0;
  v[WX_COVER] = code <= 0 ? .12f : code == 1 ? .34f : code == 2 ? .58f : 1;
  if (code <= 3 && cloud >= 0) v[WX_COVER] = CLAMP(cloud / 100, code == 3 ? .8 : .1, code <= 1 ? .4 : code == 2 ? .72 : 1);
  switch (code) {
    case 45: case 48: v[WX_FOG] = code == 48 ? 1 : .85f; v[WX_DARK] = .10f; if (code == 48) v[WX_COLD] = .7f; break;
    case 51: case 53: case 55: case 56: case 57:
      heavy = code == 53 || code == 57 ? 1 : code == 55 ? 2 : 0;
      v[WX_RAIN] = .10f + .07f * heavy; v[WX_DARK] = .18f + .06f * heavy; v[WX_FOG] = .18f; if (code > 55) v[WX_ICE] = .6f; break;
    case 61: case 63: case 65: heavy = (code - 61) / 2; v[WX_RAIN] = .34f + .33f * heavy; v[WX_DARK] = .30f + .16f * heavy; break;
    case 66: case 67: heavy = code == 67 ? 2 : 0; v[WX_RAIN] = .34f + .2f * heavy; v[WX_DARK] = .34f + .1f * heavy; v[WX_ICE] = 1; break;
    case 71: case 73: case 75: heavy = (code - 71) / 2; v[WX_SNOW] = .32f + .34f * heavy; v[WX_DARK] = .08f + .08f * heavy; v[WX_FOG] = .10f * heavy; break;
    case 77: v[WX_SNOW] = .25f; v[WX_DARK] = .1f; break;
    case 80: case 81: case 82: heavy = code - 80; v[WX_RAIN] = .36f + .32f * heavy; v[WX_DARK] = .22f + .24f * heavy; v[WX_COVER] = .70f + .15f * heavy; v[WX_BOW] = heavy < 2; break;
    case 85: case 86: heavy = (code - 85) * 2; v[WX_SNOW] = .45f + .25f * heavy; v[WX_DARK] = .12f; v[WX_COVER] = .78f; break;
    case 95: case 96: case 97: case 98: case 99: v[WX_RAIN] = code == 95 ? .72f : .6f; v[WX_DARK] = code == 95 ? .78f : .9f; v[WX_STORM] = 1; v[WX_HAIL] = code == 96 ? .6f : code == 99 ? 1 : 0; break;
    default: break;
  }
  double strong = CLAMP(wind / 17, 0, 1), across = -sin(from * G_PI / 180);
  v[WX_WIND] = (across < 0 ? -1 : 1) * MAX(strong * (.55 + .45 * fabs(across)), .05);
  v[WX_COLD] = MAX(v[WX_COLD], ss(-4, -18, deg));
  v[WX_HEAT] = code <= 1 ? ss(28, 35, deg) : 0;
  v[WX_CAPS] = MAX(ss(0, .05f, depth), v[WX_SNOW] > 0 && deg < 1.5 ? .55f : 0);
  return w;
}

Wx wx_step(const Wx *a, const Wx *b, float u) {
  static const float at[WX_N][4] = {
    [WX_COVER] = {0, .74f, .18f, 1}, [WX_DARK] = {.12f, .80f, .15f, .85f}, [WX_RAIN] = {.52f, 1, 0, .42f}, [WX_SNOW] = {.48f, 1, 0, .45f},
    [WX_HAIL] = {.70f, 1, 0, .25f}, [WX_FOG] = {0, 1, 0, 1}, [WX_STORM] = {.86f, 1, 0, .15f}, [WX_WIND] = {0, .6f, 0, .8f}, [WX_ICE] = {.45f, 1, 0, .7f},
    [WX_COLD] = {.2f, 1, 0, .8f}, [WX_HEAT] = {.5f, 1, 0, .4f}, [WX_BOW] = {.75f, 1, 0, .4f}, [WX_CAPS] = {.45f, 1, 0, .9f}};
  Wx r;
  for (int i = 0; i < WX_N; i++) {
    const float *q = at[i] + (b->v[i] >= a->v[i] ? 0 : 2);
    float k = CLAMP((u - q[0]) / (q[1] - q[0]), 0.f, 1.f);
    if (i != WX_COVER) k = k * k * (3 - 2 * k);
    r.v[i] = a->v[i] + (b->v[i] - a->v[i]) * k;
  }
  return r;
}

#define SLOT 6.4
static double strike(const Glass *g, int *n) {
  double q = g->t - g->storm0;
  if (q < 0) { *n = 0; return -1; }
  *n = (int)(q / SLOT);
  return q - *n * SLOT - (*n ? .4 + 3.4 * chance(*n, 700) : .35);
}

float wx_flash(const Glass *g, const Wx *w) {
  int n;
  if (w->v[WX_STORM] < .9f) return 0;
  double a = strike(g, &n);
  float far = chance(n, 701) < .3f ? .5f : 1;
  return a < 0 || a > 1.2 ? 0 : far * (a < .10 ? 1 : a < .19 ? .3f : a < .28 ? .75f : .6f * expf(-(a - .28) * 5));
}

double wx_since(const Glass *g, const Wx *w) { int n; double a = w->v[WX_STORM] < .9f ? -1 : strike(g, &n); return a < 0 ? 99 : a; }

static void bolt(const Glass *g) {
  int n;
  double a = strike(g, &n);
  if (a < 0 || a > .42 || (n && chance(n, 701) < .3f)) return;
  float x = g->x + g->w * (.16f + .68f * chance(n, 702)), k = a < .28 ? 1 : 1 - (a - .28) / .14;
  int y = g->y + g->h * .24f, end = g->y + g->h * .84f, branch = y + (end - y) * (.25f + .3f * chance(n, 703)), step = 0;
  float bx = 0;
  Rgb core = {1, 1, 1}, glow = px_rgb(0x9db8ff);
  for (int j = 0; y < end; y++, j++) {
    if (j % 3 == 0) step = (int)(px_hash(n * 131 + j, 704) % 7) - 3;
    float to = x + step * .62f;
    int l = MIN(lroundf(x), lroundf(to)), r = MAX(lroundf(x), lroundf(to));
    for (int i = -3; i <= r - l + 3; i++) { gboolean in = i >= 0 && i <= r - l; sky_mix(g, l + i, y, in ? core : glow, k * (in ? 1 : i == -1 || i == r - l + 1 ? .45f : .14f)); }
    x = to;
    if (y == branch) bx = x;
    if (y >= branch && y < branch + (end - branch) * .5f) {
      bx += (chance(n, 703) < .5f ? -1 : 1) * (.5f + (px_hash(j / 2, n + 705) % 3) * .55f);
      sky_mix(g, lroundf(bx), y, core, k * .8f); sky_mix(g, lroundf(bx) + 1, y, glow, k * .35f); sky_mix(g, lroundf(bx) - 1, y, glow, k * .35f);
    }
  }
}

typedef struct { guint32 c[6]; } Tones;

static Tones tones(const Glass *g, const Wx *w, float flash, float away) {
  float cover = ss(.45f, 1, w->v[WX_COVER]), heavy = w->v[WX_DARK], day = ss(.06f, .75f, g->lum);
  float flat = cover * (1 - .5f * heavy);
  Rgb top = px_mix(px_mix(px_rgb(0xffffff), g->low, .10f + .22f * (1 - day)), px_rgb(0xdfe5ec), flat), belly = px_mix(px_mix(g->mids, px_rgb(0x9fb4d2), .5f), px_rgb(0x98a5b5), flat);
  top = px_mix(top, px_rgb(0x78839a), ss(0, .8f, heavy));
  belly = px_mix(belly, px_rgb(0x1b2036), ss(0, .85f, heavy));
  float k = .13f + .87f * day;
  Tones r;
  for (int i = 0; i < 6; i++) {
    float u = i / 5.f;
    Rgb c = dim(px_mix(belly, top, u), k);
    c = px_mix(c, px_mix(px_rgb(0x1a2246), px_rgb(0x4d5a8c), u), .55f * (1 - day));
    c = px_mix(c, px_mix(g->mids, g->low, u), .55f * (1 - flat) * (1 - g->night * .6f) * (1 - day));
    if (i < 2) c = px_mix(c, px_rgb(0x6a4a5c), .30f * g->night * cover);
    c = px_mix(c, g->low, away);
    c = px_mix(c, px_rgb(0xdfe6ff), flash * (.35f + .35f * (1 - u)));
    r.c[i] = px_pack(c);
  }
  return r;
}

static void heap(const Glass *g, int seed, float x, float y, float len, float r0, const Tones *c) {
  if (x + len * .7f + r0 < g->x || x - len * .7f - r0 > g->x + g->w) return;
  float lean = g->sunx < x ? -.45f : .45f, high = r0 * 2.1f;
  enum { N = 13 };
  for (int k = 0; k < N; k++) {
    int back = k < 6, i = back ? k : k - 6, many = back ? 6 : 7;
    float u = (i + .5f) / many * 2 - 1, hump = sqrtf(MAX(0, 1 - u * u)), jit = chance(seed * 17 + k, 811) - .5f;
    float r = r0 * (back ? .62f + .50f * hump : .52f + .34f * hump) * (1 + .35f * jit);
    float cx = x + u * len * (back ? .34f : .5f) + jit * r0 * .5f, cy = y - (back ? r0 * (.45f + .62f * hump) : r * .42f) + jit * r0 * .25f;
    int x0 = floorf(cx - r), x1 = ceilf(cx + r), yt = floorf(cy - r), yb = MIN((int)ceilf(cy + r), (int)y);
    for (int Y = MAX(yt, g->y); Y <= MIN(yb, g->y + g->h - 1); Y++) for (int X = MAX(x0, g->x); X <= MIN(x1, g->x + g->w - 1); X++) {
      float dx = (X - cx) / r, dy = (Y - cy) / r, d = dx * dx + dy * dy;
      if (d > 1) continue;
      if (Y == (int)y && px_hash(X / 3 + seed, 812) % 3 == 0) continue;
      float shape = (-dy * .8f + dx * lean) * .5f + .5f, up = CLAMP((y - Y) / high, 0.f, 1.f);
      int q = (shape * .50f + up * .56f) * 5 + px_bayer(X, Y) * .6f;
      sky_put(g, X, Y, c->c[CLAMP(q, 0, 5)]);
    }
  }
}

static void clouds(const Glass *g, const Wx *w, float flash) {
  static const struct { float y, size, speed, away; } rows[3] = {{.50f, .62f, .55f, .34f}, {.33f, .95f, .8f, .12f}, {.13f, 1.25f, 1.15f, 0}};
  float R = CLAMP(g->h * .105f, 4, 13), cover = w->v[WX_COVER];
  if (cover < .36f) return;
  for (int row = 0; row < 3; row++) {
    float r = R * rows[row].size, gap = r * 4.1f, len = r * 5.6f;
    int n = ceilf((g->w + 2 * len) / gap) + 1;
    float span = n * gap;
    Tones c = tones(g, w, flash, rows[row].away);
    for (int k = 0; k < n; k++) {
      float first = .38f + .42f * fmodf(k * .618034f + row * .41f + .2f, 1), come = CLAMP((cover - first) / .2f, 0.f, 1.f);
      if (come <= 0) continue;
      double home = k * gap + (chance(k, 820 + row) - .5f) * gap * .5f;
      float at = wrap(home + g->drift * rows[row].speed, span) - len, was = wrap(home + g->drift0 * rows[row].speed, span) - len;
      float out = was < g->w / 2.f ? -(at + len) : g->w + len - at;
      come = 1 - (1 - come) * (1 - come) * (1 - come);
      heap(g, k * 7 + row * 101, g->x + at + out * (1 - come), g->y + g->h * rows[row].y + (chance(k, 830 + row) - .5f) * r * .9f, len, r, &c);
    }
  }
}

static void wisps(const Glass *g, const Wx *w, float flash) {
  Rgb lo = px_mix(px_rgb(0xffffff), px_rgb(g->suny > g->y + g->h * .5f ? 0xff9a7a : 0xd7e6ff), .55f);
  float much = ss(0, .3f, w->v[WX_COVER]) * (1 - .75f * ss(.6f, 1, w->v[WX_COVER])) * (1 - .6f * w->v[WX_DARK]);
  int n = 4 + g->w / 60;
  for (int k = 0; k < n; k++) {
    float here = CLAMP(much * n - k, 0.f, 1.f);
    if (here <= 0) break;
    guint32 r = px_hash(k, 77);
    int len = 16 + r % 18, span = g->w + 90, y = g->y + 3 + (r >> 6) % MAX(1, (int)(g->h * .36f));
    int x = g->x - 50 + (int)wrap((r >> 12 & 4095) + g->drift * (.55 + (r >> 24 & 3) * .22), span);
    for (int j = 0; j < 5; j++) {
      int in = j == 4 ? 1 : (4 - j) * len / 11 + (px_hash(k, j) & 3) - 1, a = in, b = len - in - (px_hash(k, j + 9) & 3);
      if (j == 0) { a += len / 6; b -= len / 5; }
      for (int i = a; i < b; i++) {
        if (j == 4 && px_bayer(x + i, y + j) > .6f) continue;
        sky_mix(g, x + i, y + j, j < 2 ? px_mix(lo, px_rgb(0xffffff), .75f) : lo, here * (j >= 3 ? .45f : .85f) * (.10f + .9f * g->lum));
      }
    }
  }
}

static void rays(const Glass *g, float heat) {
  float turn = g->t * .12f;
  for (int y = -17; y <= 17; y++) for (int x = -17; x <= 17; x++) {
    float d = hypotf(x, y);
    if (d < 8.5f || d > 16.5f) continue;
    float a = fmodf(atan2f(y, x) / (2 * G_PI) + turn + 2, 1) * 10, off = fabsf(a - floorf(a) - .5f) * d * .63f;
    gboolean longer = (int)a % 2;
    if (off < .75f && d < (longer ? 16 : 12.5f) + sinf(g->t * 2 + longer) * 1.2f) sky_mix(g, g->sunx + x, g->suny + y, px_rgb(0xfff0a0), heat * (.85f - (d - 8) * .06f));
  }
}

static void rainbow(const Glass *g, float a) {
  static const guint32 band[6] = {0xff3b4e, 0xff9a2e, 0xffe14a, 0x2fe07a, 0x2e9bff, 0x8a5cff};
  a *= ss(.45f, .8f, g->lum);
  if (a <= 0 || !g->sun) return;
  float cx = g->x + (g->sunx < g->x + g->w / 2.f ? g->w * .70f : g->w * .30f), cy = g->y + g->h * .98f, r = MIN(g->h * .80f, g->w * .36f);
  for (int y = g->y; y < g->y + g->h; y++) for (int x = cx - r - 2; x <= cx + r + 2; x++) {
    float d = r - hypotf(x + .5f - cx, (y + .5f - cy) * 1.05f);
    if (d < 0 || d >= 6) continue;
    sky_mix(g, x, y, px_rgb(band[(int)d]), a * (.40f + .22f * ((y - g->y) / (float)g->h)));
  }
}

void wx_sky(const Glass *g, const Wx *w) {
  float flash = wx_flash(g, w);
  if (flash > 0) for (int y = g->y; y < g->y + g->h * .9f; y++) for (int x = g->x; x < g->x + g->w; x++) sky_mix(g, x, y, px_rgb(0xb9c6ff), flash * .42f);
  if (w->v[WX_HEAT] > 0 && g->sun) rays(g, w->v[WX_HEAT]);
  wisps(g, w, flash);
  clouds(g, w, flash);
  if (w->v[WX_BOW] > 0) rainbow(g, w->v[WX_BOW]);
  if (flash > 0) bolt(g);
}

static void fog(const Glass *g, float much) {
  Rgb c = px_mix(px_mix(g->low, px_rgb(0xd8dee6), .72f), px_rgb(0x20263c), .86f * (1 - ss(.05f, .8f, g->lum)));
  float lift = 1 - ss(0, 1, much);
  for (int y = 0; y < g->h; y++) {
    float v = (float)y / g->h, body = ss(.06f + lift * .9f, .62f + lift * .6f, v);
    if (body <= 0 && much < .5f) continue;
    for (int x = 0; x < g->w; x++) {
      float a = sinf((x + g->drift * 1.7f + 13 * sinf(y * .11f)) * .045f + y * .10f), b = sinf((x - g->drift * .9f) * .021f - y * .17f + 2);
      float k = much * CLAMP(body * (.70f + .20f * a + .16f * b) + .12f * much, 0.f, .93f);
      k = floorf(k * 9 + px_bayer(g->x + x, g->y + y)) / 9;
      if (k > 0) air_mix(g, g->x + x, g->y + y, c, MIN(k, .95f));
    }
  }
}

static void rain(const Glass *g, const Wx *w) {
  float much = w->v[WX_RAIN], wind = w->v[WX_WIND], slant = wind * .75f, l = .58f + .42f * ss(0, .7f, g->lum);
  Rgb c = {.74f * l, .84f * l, MIN(1, l)};
  int n = g->w * g->h / 26.f * much, span = g->w + g->h;
  for (int k = 0; k < n; k++) {
    guint32 r = px_hash(k, 905);
    gboolean near = (r & 3) == 0, fine = much < .25f;
    float v = fine ? 26 : near ? 74 : 52;
    int len = fine ? 1 + (int)near : near ? 4 + (int)(much * 2) : 2 + (r >> 2 & 1), high = g->h + 12;
    double way = (r >> 3 & 1023) + g->t * v;
    int turn = (int)(way / high), y = (int)(way - (double)turn * high) - 6;
    float x = px_hash(k, turn) % span - (slant > 0 ? slant * g->h : 0);
    for (int i = 0; i < len; i++) air_mix(g, g->x + (int)floorf(x + (y - i) * slant), g->y + y - i, c, (near ? .80f : .46f) * (1 - .5f * i / len));
  }
  for (int k = 0; k < g->w * much * .22f; k++) {
    int f = (int)(g->t * 9) + k * 5, a = f % 4, x = g->x + px_hash(k, 911 + f / 4) % g->w, y = g->y + g->h - 1;
    if (a == 0) air_mix(g, x, y, c, .8f);
    else if (a < 3) { air_mix(g, x - a, y - (a == 1), c, .7f); air_mix(g, x + a, y - (a == 1), c, .7f); }
  }
  for (int k = 0; k < g->w * g->h * much / 520; k++) {
    float life = 5 + chance(k, 921) * 7, q = g->t / life + chance(k, 922), a = q - floorf(q);
    int turn = (int)q, x = g->x + px_hash(k, 923 + turn) % g->w;
    float from = .05f + .6f * chance(k, 931 + turn), run = ss(.55f, 1, a), y = g->y + g->h * (from + run * (1.05f - from));
    for (int i = 0; i < 1 + run * 9; i++) air_mix(g, x + (int)(px_hash((int)(y - i) / 5, k) & 1), y - i, px_rgb(0xeaf4ff), (i ? .22f * (1 - i / 10.f) : .55f) * l * ss(0, .1f, a));
  }
}

static void hail(const Glass *g, const Wx *w) {
  float much = w->v[WX_HAIL], slant = w->v[WX_WIND] * .4f;
  for (int k = 0; k < g->w * g->h * much / 190; k++) {
    float fall = .62f + .2f * chance(k, 941), hop = .34f, q = g->t / (fall + hop) + chance(k, 942), a = (q - floorf(q)) * (fall + hop);
    int turn = (int)q, x = px_hash(k, 943 + turn) % g->w, y;
    if (a < fall) { y = a / fall * g->h; x += (y - g->h) * slant; }
    else { float b = (a - fall) / hop; y = g->h - 1 - sinf(b * G_PI) * (2 + (k & 3)); x += (k & 1 ? 1 : -1) * b * 4; }
    air_mix(g, g->x + x, g->y + MIN(y, g->h - 1), px_rgb(0xffffff), .5f + .5f * g->lum);
    if (!(k & 3)) air_mix(g, g->x + x + 1, g->y + MIN(y, g->h - 1), px_rgb(0xb9c8e6), .5f + .4f * g->lum);
  }
}

static void snow(const Glass *g, const Wx *w) {
  float much = w->v[WX_SNOW], wind = w->v[WX_WIND], l = .62f + .38f * ss(0, .7f, g->lum);
  Rgb c = {l, l, MIN(1, l + .08f)};
  double blow = g->drift * 1.4;
  for (int k = 0; k < g->w * g->h * much / 30; k++) {
    guint32 r = px_hash(k, 5);
    gboolean near = !(r >> 30);
    double v = (near ? 5.5 : 2.6) * (1 + .9 * fabsf(wind)), sway = sin(g->t * .7 + k) * (near ? 2.5 : 1.2);
    int y = wrap((r >> 8 & 1023) + g->t * v, g->h), x = wrap((r & 255) * 7 + (r >> 18 & 63) + blow * (near ? 1.5 : .8) + sway, g->w);
    air_mix(g, g->x + x, g->y + y, c, near ? .95f : .6f);
    if (near && much > .6f && k % 3 == 0) air_mix(g, g->x + x + 1, g->y + y, c, .6f);
  }
}

static void gale(const Glass *g, const Wx *w) {
  float wind = w->v[WX_WIND], much = ss(.42f, .85f, fabsf(wind));
  if (much <= 0) return;
  int dir = wind < 0 ? -1 : 1;
  gboolean white = w->v[WX_CAPS] > .4f;
  static const guint32 leaf[2][3] = {{0xff9a2e, 0xe0562b, 0xffc800}, {0x3ec96a, 0x1f9a4c, 0x9bd64a}};
  float l = .35f + .65f * ss(0, .7f, g->lum);
  for (int k = 0; k < 4 + much * g->w / 12 && !white; k++) {
    double way = g->t * (26 + 22 * chance(k, 951)) + chance(k, 952) * 900;
    int span = g->w + 40, turn = (int)(way / span);
    if (px_hash(k, 953 + turn) % 3 == 0) continue;
    float a = way - (double)turn * span, u = a / span, x = dir > 0 ? a - 20 : g->w + 20 - a;
    float y = g->h * (.30f + .55f * chance(k, 957 + turn)) + sinf(u * 11 + k) * g->h * .09f - sinf(u * 27 + k * 2) * 2;
    Rgb c = dim(px_rgb(leaf[g->season == 1 || g->season == 2][k % 3]), l);
    int pose = (int)(g->t * 7 + k) & 3;
    air_mix(g, g->x + x, g->y + y, c, 1);
    air_mix(g, g->x + x + (pose == 0 || pose == 1), g->y + y + (pose == 1 || pose == 2), c, 1);
    if (pose & 1) air_mix(g, g->x + x + 1, g->y + y, dim(c, .75f), 1);
    if (k % 3 == 0) air_mix(g, g->x + x, g->y + y + 1, dim(c, .8f), 1);
  }
  for (int k = 0; k < 4; k++) {
    double q = g->t / (2.6 + k * .7) + k * .37;
    int turn = (int)q;
    float a = q - turn, y = g->h * (.22f + .5f * chance(k, 961 + turn)), head = a * (g->w + 90) - 20, show = much * .75f * sinf(a * G_PI);
    for (int i = 0; i < 34; i++) {
      float X = head - i, Y = y + sinf((X + k * 30) * .06f) * 2.2f;
      if (i < 12) { float q2 = i / 12.f * 4.6f; X = head - 4 + sinf(q2) * 4 * (1 - i / 20.f); Y += -3.5f + cosf(q2 + .4f) * 3.5f; }
      air_mix(g, g->x + (dir > 0 ? X : g->w - X), g->y + Y, (Rgb){l, l, l}, show * (1 - i / 38.f));
    }
  }
}

static void ice(const Glass *g, const Wx *w) {
  float cold = w->v[WX_COLD], drip = w->v[WX_ICE], bank = w->v[WX_CAPS], l = .42f + .58f * ss(0, .6f, g->lum);
  int panes = MAX(2, (g->w + 14) / 44);
  if (bank > 0) for (int x = 0; x < g->w; x++) {
    int rx = x - g->w / 2 + 600, a = px_hash(rx / 5, 21) % 3, b = px_hash((rx + 5) / 5, 21) % 3;
    float h = bank * (1.5f + (a * (5 - rx % 5) + b * (rx % 5)) / 5.f);
    for (int j = 0; j < (int)(h + .5f); j++) air_mix(g, g->x + x, g->y + g->h - 1 - j, dim(px_rgb(j == (int)(h + .5f) - 1 ? 0xffffff : 0xd6e4ff), l), 1);
  }
  if (cold > 0) for (int x = 0; x < g->w; x++) {
    int edge = g->w;
    for (int i = 0; i <= panes; i++) edge = MIN(edge, abs(x - g->w * i / panes));
    float reach = 4 + 9 * cold;
    if (edge > reach) continue;
    for (int y = 0; y < g->h; y++) {
      int bottom = g->h - 1 - y, side = MIN(bottom, g->h > 34 ? abs(y - g->h / 5) + 60 * (y < g->h / 5) : 99);
      float d = edge + side * .8f;
      if (d < reach && px_bayer(g->x + x, g->y + y) * reach > d + 1.5f) air_mix(g, g->x + x, g->y + y, dim(px_rgb(0xe6f1ff), l), .92f);
    }
  }
  if (drip > 0) for (int k = 0; k * 4 < g->w; k++) {
    guint32 r = px_hash(k, 971);
    int x = g->x + k * 4 + (r & 1), len = ((r >> 2) % 7 + (r >> 6 & 1) * 3) * drip;
    for (int j = 0; j < len; j++) { air_mix(g, x, g->y + j, dim(px_rgb(0xf2f9ff), l), .95f); if (j < len / 2) air_mix(g, x + 1, g->y + j, dim(px_rgb(0xa9cdf2), l), .85f); }
    if (len > 4 && w->v[WX_RAIN] > .05f) { float a = fmodf(g->t * .5f + chance(k, 972), 1); if (a > .6f) air_mix(g, x, g->y + len + (a - .6f) * 2.5f * (a - .6f) * 2.5f * g->h, px_rgb(0xdff0ff), .8f * l); }
  }
}

void wx_air(const Glass *g, const Wx *w) {
  const float *v = w->v;
  float flash = wx_flash(g, w);
  if (flash > .05f) for (int y = g->y + g->h / 3; y < g->y + g->h; y++) for (int x = g->x; x < g->x + g->w; x++) if (g->town[y * g->p->w + x]) air_mix(g, x, y, px_rgb(0xaebcff), flash * .22f);
  if (v[WX_FOG] > .01f) fog(g, v[WX_FOG]);
  gale(g, w);
  if (v[WX_SNOW] > 0) snow(g, w);
  if (v[WX_RAIN] > 0) rain(g, w);
  if (v[WX_HAIL] > 0) hail(g, w);
  ice(g, w);
}

void wx_degrees(const Glass *g, int deg, float alpha) {
  static const guint16 font[10] = {075557, 026227, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717};
  char s[8];
  int wide = 0, y = g->y + (g->h > 34 ? g->h / 5 + 5 : 4);
  g_snprintf(s, sizeof s, "%d", ABS(deg) % 1000);
  wide = strlen(s) * 4 + 3 + (deg ? 4 : 0);
  if (g->w < 90 || g->h < 34 || alpha <= 0) return;
  int x = g->x + g->w - wide - 4;
  for (int pass = 0; pass < 2; pass++) {
    int X = x + !pass, Y = y + !pass;
    Rgb c = pass ? (Rgb){1, 1, 1} : px_rgb(0x0a1230);
    float a = alpha * (pass ? .80f : .34f);
    if (deg) { air_mix(g, X, Y + 2, c, a); air_mix(g, X + 1, Y + 2, c, a); air_mix(g, X + 2, Y + 2, c, a); if (deg > 0) { air_mix(g, X + 1, Y + 1, c, a); air_mix(g, X + 1, Y + 3, c, a); } X += 4; }
    for (const char *q = s; *q; q++, X += 4) for (int j = 0; j < 5; j++) for (int i = 0; i < 3; i++) if (font[*q - '0'] >> ((4 - j) * 3 + 2 - i) & 1) air_mix(g, X + i, Y + j, c, a);
    air_mix(g, X, Y, c, a); air_mix(g, X + 1, Y, c, a); air_mix(g, X, Y + 1, c, a); air_mix(g, X + 1, Y + 1, c, a);
  }
}

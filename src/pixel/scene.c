#include "theme.h"
#include "scene.h"
#include "desk.h"
#include "life.h"
#include "nauryz.h"
#include <math.h>
#include <string.h>

typedef struct { int x, y, w, h; } Box;

struct Scene {
  int w, h, hero, mid;
  Sky sky;
  gboolean lit;
  double lamp;
  Rgb ambient;
  int lamp_user;
  Px *room, *out, *still, *frame;
  Px *town;
  Box win, mon;
  int desk, floor, dl, dr;
  int lamps[3], nlamps, lampy, wall[2];
  int dlamp, cup, cat, plant, clockx, clocky, m0, m1;
  int look_x, look_y;
  int side;
  int landed_x;
  double poked[5];
  Desk *desk_life;
  PxBubble *seat_say; gboolean seat_over; double seat_at;
  float cloud[4], cspeed;
  float sunx, suny;
  int peak;
  double dark;
  Box shelf[4]; int nshelf;
  int flamp;
  int tree, tree_w, tree_h;
  double midnight; gboolean fresh;
  Rgb top, mids, low;
  Wx now, from, to, usual, seen;
  gboolean own, set;
  double turn, last, drift, drift0, storm0;
  gboolean known; int degrees; double told;
  gboolean still_life; int busy; double scare;
};

typedef struct { guint32 top, mid, low, amb; float lamp; } Key;
static const Key K[] = {
  {0x02030c, 0x070d2b, 0x16214f, 0x141c33, 1},
  {0x0a1038, 0x33297a, 0xb84a86, 0x3a3350, 1},
  {0x2b3f9c, 0xf0627f, 0xffb245, 0xb9787a, .35f},
  {0x2f7be6, 0x8ccbff, 0xffe3a1, 0xe6cfae, 0},
  {0x0a6cf0, 0x3fa6ff, 0xb9e8ff, 0xffffff, 0},
  {0x2a63c9, 0x93b6ea, 0xffcc66, 0xf2cc98, 0},
  {0x3a2387, 0xf03c5c, 0xff9a1f, 0xc9704e, .45f},
  {0x100b36, 0x4e2379, 0xc73b62, 0x46325a, 1},
};

static void day_key(const Sky *s, int *a, int *b, float *t) {
  double day = s->set - s->rise, q = MIN(2.4, day / 3), h = s->hour;
  double at[10] = {s->rise - 1.6, s->rise - .65, s->rise, s->rise + q * .42, s->rise + q, s->set - q, s->set - q * .42, s->set, s->set + .65, s->set + 1.6};
  static const int key[10] = {0, 1, 2, 3, 4, 4, 5, 6, 7, 0};
  if (h > at[9]) h -= 24;
  if (h < at[0] && h + 24 < at[9]) h += 24;
  if (h <= at[0] || h >= at[9]) { *a = *b = 0; *t = 0; return; }
  for (int i = 0; i < 9; i++)
    if (h < at[i + 1]) { *a = key[i]; *b = key[i + 1]; *t = (h - at[i]) / (at[i + 1] - at[i]); return; }
  *a = *b = 0; *t = 0;
}

static Rgb key_rgb(int a, int b, float t, int which) {
  const guint32 *p = &K[a].top, *q = &K[b].top;
  return px_mix(px_rgb(p[which]), px_rgb(q[which]), t);
}

#define TURN 5.2

static Rgb overcast(Rgb c, float cover, float heavy, float storm) {
  float g = .30f * c.r + .55f * c.g + .15f * c.b;
  c = px_mix(c, (Rgb){g * .93f, g, MIN(1, g * 1.09f)}, .80f * cover);
  c = px_mix(c, (Rgb){g * .50f, g * .53f, g * .72f}, .85f * heavy);
  return px_mix(c, (Rgb){c.r * .80f, c.g * .78f, c.b * 1.02f}, storm);
}

static void weather_light(Scene *s) {
  const float *v = s->now.v;
  float cover = ss(.5f, 1, v[WX_COVER]), heavy = v[WX_DARK], storm = v[WX_STORM] * .6f, fog = v[WX_FOG];
  s->top = overcast(s->top, cover, heavy, storm);
  s->mids = overcast(s->mids, cover, heavy, storm);
  s->low = overcast(s->low, cover * .85f, heavy * .8f, storm);
  float thick = cover * s->lamp * .85f;
  s->top = px_mix(s->top, px_rgb(0x141a33), thick); s->mids = px_mix(s->mids, px_rgb(0x1a2140), thick); s->low = px_mix(s->low, px_rgb(0x232a4a), thick);
  s->top = px_mix(s->top, s->low, .55f * fog); s->mids = px_mix(s->mids, s->low, .55f * fog);
  s->ambient = overcast(s->ambient, cover * .7f, heavy * .72f, storm * .5f);
  float k = 1 - .14f * cover - .10f * fog;
  s->ambient = (Rgb){s->ambient.r * k, s->ambient.g * k, s->ambient.b * k};
  s->lamp = MAX(s->lamp, ss(.36f, .8f, heavy) * .85f);
  s->seen = s->now;
}

static float cone(float dx, float dy, float spread) {
  if (dy < 0) return .22f / (1 + (dx * dx + dy * dy) / 12);
  float w = 4 + dy * spread, k = 1 - fabsf(dx) / w;
  return (k > 0 ? ss(0, .7f, k) : 0) / (1 + dy * dy / 2600) + .10f / (1 + (dx * dx + dy * dy) / 60);
}

static Rgb light_at(const Scene *s, int x, int y) {
  const Box *w = &s->win;
  float dx = x < w->x ? w->x - x : x >= w->x + w->w ? x - w->x - w->w + 1 : 0, dy = y < w->y ? w->y - y : y >= w->y + w->h ? y - w->y - w->h + 1 : 0;
  float d = sqrtf(dx * dx + dy * dy), k = .16f + .84f / (1 + d * d / 420);
  Rgb l = {s->ambient.r * k, s->ambient.g * k, s->ambient.b * k};
  float on = s->lamp, warm = 0;
  if (on > 0) {
    gboolean under = y > s->desk + 2 && x > s->dl && x < s->dr;
    for (int i = 0; i < s->nlamps; i++) warm += (under ? .45f : .85f) * cone(x - s->lamps[i], y - s->lampy, 1.15f);
    if (s->dlamp && !under) warm += .8f * cone(x - s->dlamp - 9, y - s->desk + 12, 1.1f);
    for (int i = 0; i < 2; i++) if (s->wall[i]) {
      float a = x - s->wall[i], b = y - 5, q = hypotf(a, b);
      warm += (b > -1 ? .95f : .3f) / (1 + q * q / 700);
    }
    if (s->flamp && y > s->desk + 2) warm += .62f * cone(x - s->flamp, y - s->floor + 38, .8f);
    warm = MIN(warm, 1.15f) * on + .10f * on;
    l.r += warm * 1.06f; l.g += warm * .80f; l.b += warm * .46f;
  }
  if (s->mon.w) {
    float mx = x - s->mon.x - s->mon.w / 2.f, my = y - s->mon.y - s->mon.h / 2.f, m = (.12f + .2f * on) / (1 + (mx * mx + my * my) / 130);
    l.r += m * .7f; l.g += m * .85f; l.b += m;
  }
  return l;
}

static guint32 lit(Rgb c, Rgb l, int x, int y, gboolean grain) {
  float v[3] = {c.r * l.r, c.g * l.g, c.b * l.b}, m = MAX(v[0], MAX(v[1], v[2]));
  if (m < .012f) return HEX(0);
  float e = sqrtf(MIN(m, 1.f)), q = floorf(e * 15 + (grain ? px_bayer(x, y) : .5f)) / 15;
  float f = q * q / m;
  return px_pack((Rgb){MIN(1, v[0] * f), MIN(1, v[1] * f), MIN(1, v[2] * f)});
}

static gboolean nauryz(const Scene *s) { return s->sky.nauryz == 2; }

static gboolean roomy(const Scene *s) { return s->floor - s->desk >= 60; }

static float quiet(const Scene *s, int x) { return abs(x - s->mid) > 134 ? .74f : .34f; }

static guint32 scene_tint(guint32 c, int x, int y, gpointer data) {
  Rgb l = light_at(data, x, y);
  l.r = .58f + l.r * .50f; l.g = .57f + l.g * .50f; l.b = .60f + l.b * .46f;
  if (y > ((Scene *)data)->desk + 2) { float k = quiet(data, x) * .9f; l.r *= k; l.g *= k; l.b *= k; }
  Rgb v = px_rgb(c);
  return px_pack((Rgb){MIN(1, v.r * l.r), MIN(1, v.g * l.g), MIN(1, v.b * l.b)});
}

static guint32 lift(guint32 c) {
  Rgb v = px_rgb(c), g = px_rgb(od_theme_hex(0));
  return px_pack((Rgb){1 - (1 - v.r) * (1 - g.r), 1 - (1 - v.g) * (1 - g.g), 1 - (1 - v.b) * (1 - g.b)});
}

static void put_(Scene *s, int x, int y, guint32 c, gboolean grain) {
  if (x < 0 || y < 0 || x >= s->w || y >= s->h) return;
  Rgb l = light_at(s, x, y);
  if (y > s->desk + 2 && !grain) { float k = quiet(s, x); l.r *= k; l.g *= k; l.b *= k; }
  if (!od_theme_light()) { px_set(s->room, x, y, lift(lit(px_rgb(c), l, x, y, grain))); return; }
  float m = MAX(l.r, MAX(l.g, l.b)), q = floorf(MIN(m, 1.f) * 6 + (grain ? px_bayer(x, y) : .5f)) / 6, k = .88f + .12f * q;
  Rgb v = px_rgb(od_theme_hex(c)), w = {k * (.94f + .06f * l.r / MAX(m, .01f)), k * (.94f + .06f * l.g / MAX(m, .01f)), k * (.94f + .06f * l.b / MAX(m, .01f))};
  v = (Rgb){v.r * w.r, v.g * w.g, v.b * w.b};
  if (y > s->desk + 2 && !grain) v = px_mix(v, px_rgb(od_theme_hex(0)), 1 - quiet(s, x) * .95f);
  px_set(s->room, x, y, px_pack(v));
}
static void put(Scene *s, int x, int y, guint32 c) { put_(s, x, y, c, FALSE); }
static void box(Scene *s, int x, int y, int w, int h, guint32 c) {
  for (int j = MAX(y, 0); j < MIN(y + h, s->h); j++) for (int i = MAX(x, 0); i < MIN(x + w, s->w); i++) put(s, i, j, c);
}
static void glow(Scene *s, int x, int y, int w, int h, guint32 c) { px_rect(s->room, x, y, w, h, HEX(c)); }
static void art(Scene *s, int x, int y, const char *a, const PxPal *pal, gboolean flip) { px_art(s->room, x, y, a, pal, flip, scene_tint, s); }

static void sky_draw(Scene *s) {
  const Box *w = &s->win;
  Rgb top = s->top, mid = s->mids, low = s->low;
  float veil = 1 - ss(.50f, .92f, s->now.v[WX_COVER]) * .97f, clear = veil * (1 - .85f * s->now.v[WX_FOG]), caps = s->now.v[WX_CAPS];
  double h = s->sky.hour, day = s->sky.set - s->sky.rise;
  float u = (h - s->sky.rise) / day;
  float ground = w->h * .80f;
  s->sunx = floorf(w->x + w->w * (.12f + .76f * u));
  s->suny = w->y + ground - sinf(CLAMP(u, -.2f, 1.2f) * G_PI) * ground * .76f;
  gboolean sun = u > -.06f && u < 1.06f;
  if (!sun) {
    double n = h < s->sky.rise ? h + 24 : h, v = (n - s->sky.set) / (24 - day);
    s->sunx = floorf(w->x + w->w * (.14f + .72f * v));
    s->suny = w->y + ground - sinf(v * G_PI) * ground * .60f;
  }
  s->suny = floorf(s->suny);
  float high = ss(0, .5f, sinf(CLAMP(u, 0.f, 1.f) * G_PI));
  Rgb core = px_mix(px_rgb(0xffd23c), px_rgb(0xfff6d0), high), halo = px_mix(px_rgb(0xff7a2a), px_rgb(0xffffff), high);
  if (u < .5f && high < .5f) halo = px_mix(px_rgb(0xff8fa0), halo, high * 2);
  int bands = 18;
  for (int y = 0; y < w->h; y++)
    for (int x = 0; x < w->w; x++) {
      int X = w->x + x, Y = w->y + y;
      float v = (float)y / ground, d = px_bayer(X, Y);
      v = CLAMP(floorf(v * bands + d) / bands, 0, 1);
      Rgb c = v < .55f ? px_mix(top, mid, v / .55f) : px_mix(mid, low, (v - .55f) / .45f);
      float dx = X + .5f - s->sunx, dy = Y + .5f - s->suny, r = sqrtf(dx * dx + dy * dy);
      if (sun) {
        float g = floorf(CLAMP(1 - r / 34, 0, 1) * 7 + d) / 7;
        c = px_mix(c, halo, g * g * (.14f + .48f * clear));
        if (r < 6.4f) c = px_mix(c, core, clear);
      } else {
        float g = floorf(CLAMP(1 - r / 20, 0, 1) * 5 + d) / 5 * s->dark;
        if (!s->sky.spook) c = px_mix(c, px_rgb(0x6f86c8), g * g * .35f * clear);
        if (r < 6.3f && !s->sky.spook) {
          float ph = s->sky.moon, e = cosf(ph * 2 * G_PI) * sqrtf(MAX(0, 6.3f * 6.3f - dy * dy)), q = s->sky.south ? -dx : dx;
          gboolean on = ph < .5f ? q > e : q < -e;
          gboolean crater = (fabsf(dx - 2.5f) < 1 && fabsf(dy + 1) < 1) || (fabsf(dx + 2.5f) < 1 && fabsf(dy - 1.5f) < 1);
          c = px_mix(c, on ? px_rgb(crater ? 0xd2d6e6 : 0xfffbe8) : px_rgb(0x1d2750), clear);
        }
      }
      px_set(s->out, X, Y, px_pack(c));
    }

  float lum = (s->ambient.r + s->ambient.g + s->ambient.b) / 3;
  for (int range = 0; range < 2; range++) for (int x = 0; x < w->w; x++) {
    int X = w->x + x, best = 0, off = 0, rx = x - w->w / 2;
    for (int k = -9; k < 10; k++) {
      guint32 r = px_hash(k, 61 + range);
      int px = k * (range ? 46 : 62) + (int)(r % 17), top = w->h * (range ? .38f + (r >> 8 & 255) / 255.f * .16f : .56f + (r >> 8 & 255) / 255.f * .20f);
      int slope = abs(rx - px), hh = top - slope * (range ? .52f : .66f) - (int)(px_hash(rx / 3, k) & 1) - (slope > 7 ? 2 : 0) + (slope > 15 ? 2 : 0);
      if (hh > best) { best = hh; off = rx - px; s->peak = top; }
    }
    int top = s->peak, bottom = w->y + w->h;
    for (int j = 0; j < best; j++) {
      int Y = bottom - 1 - j, down = top - j;
      int edge = (int)((px_hash(j / 3, range + 70) & 3)) - 1 + down / 6;
      gboolean sunny = (s->sunx > X) ? off > edge : off < edge;
      gboolean snow = down < w->h * (range ? .10f : .20f) + (int)(px_hash((off + 300) / 3, 9) % 4) - (int)(px_hash((off + 300) / 5, 3) % 3);
      Rgb rock = px_mix(px_mix(low, px_rgb(0x2c3a6e), range ? .72f : .55f), px_rgb(0x080d24), .12f + .62f * (1 - lum)), white = px_mix(px_mix(px_rgb(0xffffff), low, .22f), px_rgb(0x26336c), .78f * (1 - lum));
      Rgb c = snow ? white : rock;
      if (!sunny) c = px_mix(c, px_rgb(0x1c2a66), (snow ? .38f : .30f) * (.35f + .65f * veil));
      c = px_mix(c, low, floorf((1 - (float)j / MAX(1, top)) * 4 + px_bayer(X, Y)) / 4 * .34f);
      px_set(s->town, X, Y, px_pack(c));
    }
  }
  if (nauryz(s)) {
    NzView v = {s->town, w->x, w->y, w->w, w->h, lum, s->now.v[WX_CAPS], s->sunx, low};
    nz_steppe(&v);
    return;
  }
  for (int layer = 0; layer < 2; layer++) {
        for (int k = -60;; k++) {
      guint32 r = px_hash(k, 40 + layer);
      int bw = (layer ? 11 : 8) + r % (layer ? 8 : 6), at = k * (layer ? 17 : 12) + (int)(r >> 8 & 3) + w->w / 2;
      if (at >= w->w) break;
      if (at + bw < 0) continue;
      float hmin = layer ? .10f : .20f, hadd = layer ? .24f : .28f;
      int bh = w->h * hmin + (r >> 12 & 255) / 255.f * w->h * hadd, X0 = w->x + at, Y0 = w->y + w->h - bh;
      Rgb body = layer ? px_mix(px_mix(px_rgb(0x8fa3c8), low, .22f), px_rgb(0x050814), 1 - .72f * lum) : px_mix(px_mix(px_rgb(0xb7c6e2), low, .45f), px_rgb(0x0c1230), 1 - .80f * lum);
      Rgb side = px_mix(body, px_rgb(0x0a1030), .28f);
      gboolean right = s->sunx > X0 + bw / 2;
      int roof = r >> 20 & 3;
      for (int x = 0; x < bw; x++) {
        int X = X0 + x;
        if (X < w->x || X >= w->x + w->w) continue;
        int up = roof == 1 && x > 1 && x < bw - 2 ? 2 : roof == 2 && x == bw / 2 ? 5 : roof == 3 && x < bw / 2 ? 3 : 0;
        for (int Y = Y0 - up; Y < w->y + w->h; Y++) {
          gboolean shade = right ? x < bw / 3 : x >= bw - bw / 3;
          Rgb c = shade ? side : body;
          if (Y == Y0 - up && caps > px_bayer(X, Y0) * .98f && !(roof == 2 && x == bw / 2)) c = px_mix(px_rgb(0xffffff), px_rgb(0x1b2650), .8f * (1 - lum));
          int wy = Y - Y0 - 2, gx = layer ? 3 : 2, gy = layer ? 4 : 3;
          if (wy >= 0 && x > 0 && x < bw - 1 && wy % gy < (layer ? 2 : 1) && (x - 1) % gx < (layer ? 2 : 1) && (x - 1) / gx * gx + (layer ? 1 : 0) < bw - 2) {
            guint32 q = px_hash(k * 31 + x / gx, wy / gy + layer * 99);
            double n = h < s->sky.rise ? h + 24 : h, late = n - 21;
            float awake = .62f - CLAMP(late / 5, 0, 1) * .46f;
            if ((q & 255) / 255.f < awake && s->lamp * 1.15f > (q >> 8 & 255) / 255.f) c = px_rgb((q >> 16 & 7) == 0 ? 0x8fd0ff : (q >> 16 & 3) == 1 ? 0xffe08a : 0xffc24a);
            else c = px_mix(c, px_mix(px_rgb(0x1a2a55), top, .55f), layer ? .55f : .4f);
          }
          px_set(s->town, X, Y, px_pack(c));
        }
      }
      if (roof == 2 && s->lamp > .5f && X0 + bw / 2 > w->x && X0 + bw / 2 < w->x + w->w) px_set(s->town, X0 + bw / 2, Y0 - 5, HEX(0xff2d3f));
    }
  }
}

static void frame_of(Scene *s, int x, int y, int w, int h) { box(s, x, y, w, 1, 0xe8e8e8); box(s, x, y + h - 1, w, 1, 0x9a9a9a); box(s, x, y, 1, h, 0xe8e8e8); box(s, x + w - 1, y, 1, h, 0x9a9a9a); }

static void shelf(Scene *s, int x, int y, int w, int seed) {
  if (s->nshelf < 4) s->shelf[s->nshelf++] = (Box){x, y, w, 2};
  static const guint32 spine[] = {0xffffff, 0x1e90ff, 0xf2f2f2, 0xffc800, 0xd8d8d8, 0xff2d3f, 0xffffff, 0x00e05a, 0x9aa3b5};
  box(s, x, y, w, 2, 0xd9d9d9);
  box(s, x, y + 1, w, 1, 0x7d7d7d);
  box(s, x + 3, y + 2, 1, 2, 0x8a8a8a); box(s, x + w - 4, y + 2, 1, 2, 0x8a8a8a);
  int at = x + 2, k = 0;
  while (at < x + w - 4) {
    guint32 r = px_hash(seed, k++);
    if ((r & 15) < 3) { at += 2 + (r >> 4 & 1); continue; }
    int bw = 1 + (r >> 5) % 2 + ((r >> 9 & 7) == 0), bh = 6 + (r >> 12) % 4;
    if (at + bw > x + w - 2) break;
    guint32 c = spine[(r >> 16) % G_N_ELEMENTS(spine)];
    box(s, at, y - bh, bw, bh, c);
    if (bw > 1) { box(s, at, y - bh + 2, bw, 1, 0x555555); }
    at += bw + ((r >> 25 & 3) == 0);
  }
}

static gboolean bulb(const Scene *s, int k, double t, guint32 *c) {
  int step = (int)(t * 1.6);
  static const guint32 spook[3] = {HEX(0xff8a1f), HEX(0x9a4dff), HEX(0x7dff3a)};
  *c = s->sky.spook ? spook[(k + step) % 3] : px_brand[(k + step) & 3];
  return px_hash(k, step / 2) % 7 != 0;
}

static void shine(Scene *s, Px *p, int x, int y, guint32 c, gboolean on) {
  if (!on) { px_set(p, x, y, px_pack(px_mix(px_rgb(c), px_rgb(0x101018), .62f))); return; }
  float k = .10f + .26f * s->lamp;
  static const int n[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  for (int i = 0; i < 4; i++) { int X = x + n[i][0], Y = y + n[i][1]; if (px_get(p, X, Y)) px_set(p, X, Y, px_pack(px_mix(px_rgb(px_get(p, X, Y)), px_rgb(c), k))); }
  px_set(p, x, y, c);
}

static int fir_half(const Scene *s, int j) {
  int part = s->tree_h / 3, tier = MIN(2, j / part), q = j - tier * part;
  return 1 + tier * s->tree_w / 5 + q * (s->tree_w * 3 / 5) / MAX(1, part - 1);
}

static void fir(Scene *s) {
  int cx = s->tree, top = s->desk - 4 - s->tree_h;
  for (int j = 0; j < s->tree_h; j++) {
    int h = fir_half(s, j), part = s->tree_h / 3, low = (j + 1) % part == 0 && j / part < 3;
    for (int i = -h; i <= h; i++) {
      guint32 r = px_hash(i + 50, j);
      guint32 c = low && (i + j) % 2 ? 0x00642c : i > h / 3 + (int)(r & 1) ? 0x007a36 : (r & 7) == 0 ? 0x2fe07a : 0x00a848;
      if (low && abs(i) == h) c = 0xe8f4ff;
      px_set(s->room, cx + i, top + j, scene_tint(HEX(c), cx + i, top + j, s));
    }
  }
  box(s, cx - 1, s->desk - 4, 2, 2, 0x8a5a34);
  box(s, cx - 3, s->desk - 2, 7, 2, 0xff2d3f); box(s, cx - 3, s->desk - 2, 7, 1, 0xffffff);
  static const struct { int x, w, h, c, r; } g[2] = {{-9, 6, 5, 0x1e90ff, 0xffffff}, {4, 5, 4, 0xffc800, 0xff2d3f}};
  for (int i = 0; i < 2; i++) {
    int x = cx + g[i].x, y = s->desk - g[i].h;
    box(s, x, y, g[i].w, g[i].h, g[i].c);
    box(s, x + g[i].w / 2, y, 1, g[i].h, g[i].r);
    box(s, x, y + 1, g[i].w, 1, g[i].r);
    put(s, x + g[i].w / 2 - 1, y - 1, g[i].r); put(s, x + g[i].w / 2 + 1, y - 1, g[i].r);
  }
}

static void wreath(Scene *s, int x, int y) {
  for (int j = -3; j < 16; j++) for (int i = -3; i < 16; i++) {
    float d = hypotf(i - 6, j - 6);
    guint32 r = px_hash(i + 9, j + 9);
    if (d > 6.6f && d < 8.9f) put(s, x + i, y + j, r % 9 == 0 ? 0xff2d3f : r & 1 ? 0x00a848 : 0x007a36);
  }
  static const int bow[7][2] = {{4, 13}, {5, 14}, {6, 14}, {7, 14}, {8, 13}, {5, 16}, {7, 16}};
  for (int i = 0; i < 7; i++) put(s, x + bow[i][0], y + bow[i][1], 0xff2d3f);
  put(s, x + 4, y + 14, 0xff2d3f); put(s, x + 8, y + 14, 0xff2d3f);
}

static void plant(Scene *s, int x, int y, int tall) {
  static const char leaves[] =
    "....g.....G..\n"
    ".g..gg...GG..\n"
    ".gg..gg.GG.G.\n"
    "..gg.gg.G.GG.\n"
    "g..gg.gGG.G..\n"
    "gg..gggG.GG.G\n"
    ".ggg.ggGGG.GG\n"
    "...ggggGGGGG.\n"
    ".....ggGG....";
  static const PxPal pal[] = {{'g', HEX(0x00c853)}, {'G', HEX(0x008f3c)}, {0}};
  art(s, x, y - 8 - tall - 8, leaves, pal, FALSE);
  if (tall) { box(s, x + 6, y - 8 - tall, 1, tall + 1, 0x8a6a4a); }
  box(s, x + 2, y - 8, 9, 2, 0xffffff);
  box(s, x + 3, y - 6, 7, 6, 0xd6d6d6);
  box(s, x + 8, y - 6, 2, 6, 0x9c9c9c);
}

static void clock_face(Scene *s, int x, int y) {
  for (int j = 0; j < 13; j++) for (int i = 0; i < 13; i++) {
    float d = hypotf(i - 6, j - 6);
    if (d < 6.6f) put(s, x + i, y + j, d > 5.3f ? 0x8f8f8f : 0xffffff);
  }
  static const int tick[4][2] = {{6, 2}, {10, 6}, {6, 10}, {2, 6}};
  for (int i = 0; i < 4; i++) put(s, x + tick[i][0], y + tick[i][1], 0x777777);
  double h = fmod(s->sky.hour, 12) / 12 * 2 * G_PI, m = fmod(s->sky.hour, 1) * 2 * G_PI;
  for (float r = 0; r <= 3.6f; r += .5f) put(s, x + 6 + lround(sin(m) * r), y + 6 - lround(cos(m) * r), 0x111111);
  for (float r = 0; r <= 2.4f; r += .5f) put(s, x + 6 + lround(sin(h) * r), y + 6 - lround(cos(h) * r), 0xff2d3f);
  put(s, x + 6, y + 6, 0x000000);
}

static void poster(Scene *s, int x, int y) {
  frame_of(s, x, y, 19, 17);
  box(s, x + 1, y + 1, 17, 15, 0x0c0c0c);
  static const char d[] =
    "wwww.b.g.y.r.\n"
    "wwwww.b.g.y.r\n"
    "w..ww.b.g.y.r\n"
    "wwwww.b.g.y.r\n"
    "w...w.b.g.y.r\n"
    "wwwww.b.g.y.r\n"
    "w..ww.b.g.y.r\n"
    "wwwww.b.g.y.r\n"
    "wwww.b.g.y.r.";
  static const PxPal pal[] = {{'w', HEX(0xffffff)}, {'b', HEX(0x1e90ff)}, {'g', HEX(0x00e05a)}, {'y', HEX(0xffc800)}, {'r', HEX(0xff2d3f)}, {0}};
  art(s, x + 3, y + 4, d, pal, FALSE);
}

static void notes(Scene *s, int x, int y) {
  static const guint32 c[6] = {0xffc800, 0xffffff, 0x1e90ff, 0xffffff, 0xff2d3f, 0x00e05a};
  box(s, x, y, 27, 18, 0x2a2a2a);
  frame_of(s, x, y, 27, 18);
  for (int i = 0; i < 6; i++) {
    int X = x + 3 + i % 3 * 8, Y = y + 3 + i / 3 * 7;
    box(s, X, Y, 5, 5, c[i]);
    put(s, X + 2, Y, 0x222222);
    box(s, X + 1, Y + 2, 3, 1, 0x555555);
  }
}

static void armchair(Scene *s, int x, int y) {
  static const guint32 cloth = 0x2f74d8, light_ = 0x4b8df0, deep = 0x1d4f9c, wood = 0x8a5a34;
  box(s, x + 4, y - 3, 2, 3, wood); box(s, x + 26, y - 3, 2, 3, wood);
  box(s, x + 5, y - 24, 22, 2, light_); box(s, x + 4, y - 22, 24, 17, cloth); box(s, x + 4, y - 23, 1, 2, cloth); box(s, x + 27, y - 23, 1, 2, cloth);
  for (int i = 0; i < 3; i++) put(s, x + 10 + i * 6, y - 17, deep);
  box(s, x + 5, y - 12, 22, 4, light_); box(s, x + 5, y - 8, 22, 5, deep);
  for (int k = 0; k < 2; k++) { int a = x + k * 27; box(s, a, y - 15, 5, 12, cloth); box(s, a, y - 16, 5, 1, light_); box(s, a + (k ? 4 : 0), y - 14, 1, 10, deep); }
  static const char pillow[] = ".yyyyyy.\nyyyyyyyo\nyywwyyyo\nyywwyyyo\nyyyyyyyo\n.oooooo.";
  static const PxPal pal[] = {{'y', HEX(0xffc800)}, {'w', HEX(0xffffff)}, {'o', HEX(0xd89a00)}, {0}};
  art(s, x + 15, y - 18, pillow, pal, FALSE);
}

static void floor_lamp(Scene *s, int x, int y) {
  box(s, x - 4, y - 1, 9, 1, 0xd8d8d8); box(s, x, y - 36, 1, 35, 0xb0b0b0);
  for (int j = 0; j < 8; j++) box(s, x - 4 - j / 2, y - 44 + j, 9 + j / 2 * 2, 1, j == 7 ? 0xd8c9a0 : 0xf4ead0);
  if (s->lamp > .02f) for (int j = 0; j < 7; j++) for (int i = -4 - j / 2; i < 5 + j / 2; i++) if (px_bayer(x + i, j) < s->lamp) px_set(s->room, x + i, y - 44 + j, px_pack(px_mix(px_rgb(px_get(s->room, x + i, y - 44 + j)), px_rgb(0xffd98a), s->lamp * .7f)));
  box(s, x + 3, y - 36, 1, 4, 0x8a8a8a);
}

static void side_table(Scene *s, int x, int y) {
  box(s, x, y - 12, 14, 1, 0xd9a066); box(s, x, y - 11, 14, 1, 0x8a5a34); box(s, x + 6, y - 10, 2, 9, 0x8a5a34); box(s, x + 3, y - 1, 8, 1, 0x8a5a34);
  box(s, x + 1, y - 14, 8, 2, 0x00c853); box(s, x + 2, y - 16, 7, 2, 0xffffff); box(s, x + 2, y - 16, 1, 2, 0xff2d3f);
  box(s, x + 10, y - 15, 3, 3, 0xffffff); put(s, x + 13, y - 14, 0xe0e0e0);
}

static void cat_tree(Scene *s, int x, int y) {
  static const guint32 plush = 0xc9ced8, shade_ = 0x8f97a6, rope = 0xd9a066, dark = 0x9a6a3a;
  box(s, x, y - 2, 22, 2, plush); box(s, x, y - 1, 22, 1, shade_);
  box(s, x + 1, y - 15, 13, 13, plush); box(s, x + 12, y - 15, 2, 13, shade_);
  for (int j = -4; j < 5; j++) for (int i = -4; i < 5; i++) if (i * i + j * j < 17) put(s, x + 6 + i, y - 8 + j, 0x14161c);
  for (int j = 0; j < 20; j++) box(s, x + 17, y - 22 + j, 3, 1, j % 3 ? rope : dark);
  box(s, x, y - 17, 22, 2, plush); box(s, x, y - 16, 22, 1, shade_);
  for (int j = 0; j < 13; j++) box(s, x + 4, y - 30 + j, 3, 1, j % 3 ? rope : dark);
  box(s, x - 1, y - 32, 14, 2, plush); box(s, x - 1, y - 31, 14, 1, shade_); box(s, x - 1, y - 34, 1, 2, plush); box(s, x + 12, y - 34, 1, 2, plush);
  box(s, x + 10, y - 30, 1, 5, 0xb0b0b0); box(s, x + 9, y - 25, 3, 3, 0xff2d3f);
}

static void low_shelf(Scene *s, int x, int y, int w) {
  static const guint32 spine[] = {0xffffff, 0x1e90ff, 0xffc800, 0xd8d8d8, 0xff2d3f, 0x00e05a, 0x9aa3b5};
  box(s, x, y - 24, w, 24, 0x7a5232); box(s, x + 1, y - 22, w - 2, 9, 0x2a1c12); box(s, x + 1, y - 11, w - 2, 10, 0x2a1c12); box(s, x, y - 25, w, 1, 0xb98350);
  for (int r = 0; r < 2; r++) for (int at = x + 2, k = 0; at < x + w - 4; k++) {
    guint32 q = px_hash(77 + r, k);
    int bw = 1 + q % 3, bh = 5 + (q >> 4) % 3;
    if ((q >> 8 & 7) == 0) { at += 3; continue; }
    if (at + bw > x + w - 2) break;
    box(s, at, (r ? y - 1 : y - 13) - bh, bw, bh, spine[(q >> 12) % G_N_ELEMENTS(spine)]);
    at += bw;
  }
  plant(s, x + 1, y - 25, 0);
  if (w > 30) { box(s, x + w - 14, y - 32, 11, 7, 0xd9a066); box(s, x + w - 14, y - 32, 11, 1, 0xf0c48a); box(s, x + w - 10, y - 30, 4, 2, 0xffffff); }
}

static void carpet(Scene *s) {
  int cx = s->mid, cy = s->floor + 11, a = MIN(s->dr - s->dl, 2 * s->w / 3) / 2, b = 8;
  if (s->h - s->floor < 18 || a < 40) return;
  for (int y = cy - b; y <= MIN(cy + b, s->h - 1); y++) for (int x = cx - a; x <= cx + a; x++) {
    float d = hypotf((float)(x - cx) / a, (float)(y - cy) / b);
    if (d > 1) continue;
    put(s, x, y, d > .93f ? 0xe8e2d4 : d > .80f ? 0xc4102a : d > .74f ? 0xe8e2d4 : (int)(d * 12) & 1 ? 0x7a1a2a : 0x8f2032);
  }
}

static void floor_things(Scene *s) {
  if (!roomy(s)) return;
  int l = s->dl, r = s->w - s->dr, y = s->floor + 3;
  if (s->flamp) { armchair(s, l - 58, y); floor_lamp(s, s->flamp, y); if (l > 78) side_table(s, l - 76, y); }
  if (r > 46) cat_tree(s, s->dr + 23, y);
  if (r > 76) low_shelf(s, s->dr + 49, y, MIN(r - 52, 44));
}

static void layout(Scene *s) {
  int W = s->w, mid = s->mid, left = mid, right = W - mid, half = MIN(left, right);
  int ww = CLAMP((int)(2 * half * .60f), MIN(W - 8, 46), 300) & ~1;
  s->desk = s->hero - 5;
  s->win = (Box){mid - ww / 2, 4, ww, MAX(12, s->desk - 8)};
  s->floor = MIN(s->h - 6, MAX(s->desk + 34, s->h - 22));
  s->dl = MAX(2, mid - ww / 2 - 10);
  s->dr = MIN(W - 2, mid + ww / 2 + 10);
  int dw = s->dr - s->dl, big = s->win.h >= 34;
  int mw = big ? 30 : 20, mh = big ? 19 : 13, mx = dw > 110 ? MAX(mid - mw - 2, s->dl + 24) : s->dl + (dw > 84 ? 24 : 8);
  s->mon = (Box){mx, s->desk - mh - 4, mw, mh};
  s->dlamp = dw > 84 ? mx - 22 : 0;
  s->cup = dw > 60 ? mx + mw + 4 : 0;
  s->m0 = mx + mw + (s->cup ? 14 : 4);
  s->m1 = s->dr - PM_W - 4;
  s->cat = dw > 150 && big ? s->dr - 28 : 0;
  if (s->cat) s->m1 = s->cat - PM_W - 6;
  s->plant = dw > 130 ? s->dl + 3 : 0;
  if (s->m1 < s->m0) s->m1 = s->m0;
  s->flamp = s->dl > 62 && roomy(s) ? s->dl - 23 : 0;
  s->tree = s->sky.feast && s->plant && s->win.h > 26 ? s->dl + 10 : 0;
  s->tree_w = dw >= 150 ? 8 : 6;
  s->tree_h = MIN(24, (s->win.h - 8) / 3 * 3);
  int lw = s->win.x - 6, rw = W - s->win.x - ww - 6;
  s->wall[0] = lw >= 24 ? lw - MIN(lw - 8, 46) / 2 - 2 : 0;
  s->wall[1] = rw >= 24 ? s->win.x + ww + 6 + (rw >= 62 ? 24 : 11) : 0;
  s->nlamps = ww > 150 ? 3 : ww > 80 ? 2 : 1;
  s->lampy = big ? 9 : 6;
  for (int i = 0; i < s->nlamps; i++) s->lamps[i] = s->nlamps == 1 ? mid + ww / 5 : mid + (int)((i - (s->nlamps - 1) / 2.f) * ww / (s->nlamps == 2 ? 1.9f : 2.9f));
}

static void room_draw(Scene *s) {
  Scene *S = s;
  const Box *w = &s->win;
  int W = s->w, H = s->h;
  s->nshelf = 0;
  for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
    gboolean seam = y < s->floor && (x - s->mid + 4000) % 28 == 0;
    gboolean pale = od_theme_light();
    guint32 c = pale ? (y >= s->floor ? ((y - s->floor) % 5 == 0 || (x + (y - s->floor) / 5 * 13) % 34 == 0 ? 0x383838 : 0x242424) : y >= s->floor - 3 ? 0x404040 : seam ? 0x1f1f1f : 0x151515) : y >= s->floor ? ((y - s->floor) % 5 == 0 ? 0x000000 : (x + (y - s->floor) / 5 * 13) % 34 == 0 ? 0x000000 : 0x2e2823) : y >= s->floor - 3 ? 0x3a3a3a : seam ? 0x060606 : 0x1c1c1f;
    put_(s, x, y, c, TRUE);
  }
  if (!od_theme_light()) for (int y = s->floor; y < H; y++) for (int x = 0; x < W; x++) {
    float d = y - s->floor, l = w->x - d * 1.2f + (s->mid - s->sunx) * .25f, r = w->x + w->w + d * 1.2f + (s->mid - s->sunx) * .25f;
    if (x < l || x > r || (y - s->floor) % 5 == 0) continue;
    float a = (1 - s->lamp) * .34f * (1 - d / 26);
    if (a > 0 && a > px_bayer(x, y) * .3f) put_(s, x, y, 0x6b5f52, TRUE);
  }

  for (int i = 0; i < 2; i++) if (s->wall[i]) {
    int x = s->wall[i];
    box(s, x - 5, 2, 11, 1, 0xffffff); box(s, x - 4, 3, 9, 1, 0x9a9a9a);
    px_rect(s->room, x - 3, 4, 7, 1, px_pack(px_mix(px_rgb(0x3a3a3a), px_rgb(0xfff2bd), s->lamp)));
  }
  int lw = w->x - 6, rx = w->x + w->w + 6, rw = W - rx;
  if (lw >= 24) {
    int sw = MIN(lw - 8, 46), sx = lw - sw - 2;
    if (w->h > 30) {
      shelf(S, sx, 16, sw, 5);
      shelf(S, sx, 33, sw, 8);
      if (w->h > 52) shelf(S, sx, 50, sw, 13);
    }
    if (lw >= 92) notes(S, sx - 36, 12);
  }
  if (rw >= 24 && w->h > 24) {
    s->clockx = rx + 5; s->clocky = 9;
    clock_face(S, s->clockx, s->clocky);
    if (s->sky.feast) wreath(s, s->clockx, s->clocky);
    if (w->h > 46 && nauryz(s)) nz_dombra(s->room, rx + 7, 25, scene_tint, s);
    else if (w->h > 46) poster(S, rx + 2, 28);
    if (rw >= 62) shelf(S, rx + 28, 22, MIN(rw - 34, 44), 21);
    if (rw >= 92 && w->h > 46) notes(S, rx + 30, 32);
  } else s->clockx = 0;

  box(s, w->x - 3, w->y - 3, w->w + 6, 3, 0xf4f4f4);
  box(s, w->x - 3, w->y - 1, w->w + 6, 1, 0x8c8c8c);
  box(s, w->x - 3, w->y, 3, w->h, 0xf4f4f4);
  box(s, w->x - 1, w->y, 1, w->h, 0x8c8c8c);
  box(s, w->x + w->w, w->y, 3, w->h, 0xf4f4f4);
  box(s, w->x + w->w, w->y, 1, w->h, 0x8c8c8c);
  box(s, w->x - 5, w->y + w->h, w->w + 10, 2, 0xffffff);
  box(s, w->x - 5, w->y + w->h + 2, w->w + 10, 1, 0x777777);
  for (int y = 0; y < w->h; y++) memset(s->room->d + (w->y + y) * W + w->x, 0, w->w * 4);
  int panes = MAX(2, (w->w + 14) / 44);
  for (int i = 1; i < panes; i++) { int x = w->x + w->w * i / panes; box(s, x - 1, w->y, 2, w->h, 0xe9e9e9); box(s, x, w->y, 1, w->h, 0x8c8c8c); }
  if (w->h > 34) { box(s, w->x, w->y + w->h / 5, w->w, 2, 0xe9e9e9); box(s, w->x, w->y + w->h / 5 + 1, w->w, 1, 0x8c8c8c); }

  int d = s->desk, dw = s->dr - s->dl;
  for (int y = d + 3; y < s->floor; y++) for (int x = s->dl + 2; x < s->dr - 2; x++)
    if ((y - d) < 9 && px_bayer(x, y) > (y - d - 3) / 7.f) px_set(s->room, x, y, HEX(od_theme_hex(od_theme_light() ? 0x2a2a2a : 0)));
  box(s, s->dl + 2, d + 3, 3, s->floor - d - 3, 0x565656);
  box(s, s->dr - 5, d + 3, 3, s->floor - d - 3, 0x4a4a4a);
  if (dw > 70) {
    int x = s->dr - 30, h = MIN(27, s->floor - d - 3);
    box(s, x, d + 3, 24, h, 0xcfcfcf);
    for (int i = 0; i < 3; i++) { int y = d + 4 + i * (h / 3); box(s, x + 1, y, 22, h / 3 - 1, 0xa5a5a5); box(s, x + 9, y + 2, 6, 1, 0x222222); }
    if (dw > 110 && roomy(s)) {
      x = s->dl + 12;
      h = MIN(24, s->floor - d - 5);
      box(s, x, s->floor - h, 13, h, 0xd0d0d0); box(s, x + 10, s->floor - h, 3, h, 0x8a8a8a);
      box(s, x + 2, s->floor - h + 3, 6, 1, 0x333333); box(s, x + 2, s->floor - h + 5, 6, 1, 0x333333);
      glow(s, x + 2, s->floor - h + 8, 1, 1, 0x00e05a);
    }
  }
  carpet(s);
  floor_things(s);
  if (s->dl > 26 && roomy(s)) plant(s, s->dl - 16, s->floor + 2, 14);
  if (W - s->dr > 24 && roomy(s)) { int x = s->dr + 6; box(s, x, s->floor - 11, 12, 1, 0xffffff); for (int i = 0; i < 11; i++) for (int j = 0; j < 12; j++) if ((i + j) & 1) put(s, x + j, s->floor - 10 + i, 0x9a9a9a); box(s, x + 3, s->floor - 14, 5, 3, 0xffffff); }

  box(s, s->dl, d, dw, 1, 0xffffff);
  box(s, s->dl, d + 1, dw, 1, 0xd2d2d2);
  box(s, s->dl, d + 2, dw, 1, 0x7a7a7a);
  const Box *m = &s->mon;
  int cx = m->x + m->w / 2;
  box(s, cx - 2, m->y + m->h, 4, 4, 0x9c9c9c);
  box(s, cx - 6, d - 1, 12, 1, 0xdadada);
  box(s, m->x - 1, m->y - 1, m->w + 2, m->h + 2, 0xeeeeee);
  box(s, m->x - 1, m->y + m->h, m->w + 2, 1, 0x9a9a9a);
  px_rect(s->room, m->x, m->y, m->w, m->h, HEX(0x05070d));
  if (s->dlamp) {
    int x = s->dlamp;
    box(s, x - 1, d - 1, 8, 1, 0xffffff);
    for (int i = 0; i < 8; i++) { put(s, x + 2 - i / 3, d - 2 - i, 0xffffff); put(s, x + 3 - i / 3, d - 2 - i, 0x8a8a8a); }
    for (int i = 0; i < 7; i++) { put(s, x + i, d - 10 - i / 2, 0xffffff); put(s, x + i, d - 9 - i / 2, 0x8a8a8a); }
    static const char head[] = "..ww...\n.wwww..\nwwwwww.\nwwwwwww";
    static const PxPal pal[] = {{'w', HEX(0xffffff)}, {0}};
    art(s, x + 6, d - 16, head, pal, FALSE);
    if (s->lamp > .02f) { Rgb b = px_mix(px_rgb(0x8a8a8a), px_rgb(0xfff0b0), s->lamp); px_rect(s->room, x + 7, d - 12, 5, 1, px_pack(b)); }
  }
  if (s->tree) fir(s);
  else if (s->sky.spook) {}
  else if (s->plant && s->win.h > 34 && nauryz(s)) {
    nz_tulips(s->room, s->plant, d, scene_tint, s);
    if (s->dlamp - 2 - (s->plant + NZ_TULIPS_W + 2) >= NZ_TREAT_W) nz_treat(s->room, s->plant + NZ_TULIPS_W + 2, d, scene_tint, s);
  }
  else if (s->plant && s->win.h > 34) plant(s, s->plant, d, 0);
  else if (s->plant) { box(s, s->plant, d - 2, 12, 2, 0xf0f0f0); box(s, s->plant + 1, d - 4, 10, 2, 0x1e90ff); box(s, s->plant, d - 6, 11, 2, 0xffffff); }
  for (int i = 0; i < s->nlamps; i++) {
    int x = s->lamps[i], y = s->lampy;
    box(s, x, 0, 1, y - 4, 0x9a9a9a);
    box(s, x - 1, y - 4, 3, 1, 0xffffff);
    box(s, x - 3, y - 3, 7, 1, 0xffffff);
    box(s, x - 5, y - 2, 11, 1, 0xf0f0f0);
    box(s, x - 6, y - 1, 13, 1, 0xd8d8d8);
    px_rect(s->room, x - 4, y, 9, 1, px_pack(px_mix(px_rgb(0x4a4a4a), px_rgb(0xfff2bd), s->lamp)));
    if (s->lamp > .5f) px_rect(s->room, x - 1, y + 1, 3, 1, px_pack(px_mix(px_rgb(0), px_rgb(0xffe08a), s->lamp)));
  }
}

static void inside(Scene *s, Px *p, int x, int y, guint32 c) {
  const Box *w = &s->win;
  if (x < w->x || y < w->y || x >= w->x + w->w || y >= w->y + w->h) return;
  if (s->room->d[y * s->w + x] || s->town->d[y * s->w + x]) return;
  px_set(p, x, y, c);
}

static void rockets(Scene *s, Px *p, double t) {
  const Box *w = &s->win;
  double to = s->midnight - t;
  if (s->dark < .8 || !wx_flyable(&s->now) || to > 5 * 3600 || to < -26 * 3600) return;
  int many = to < 0 && to > -900 ? 7 : fabs(to) < 3600 ? 2 : 1;
  for (int k = 0; k < many; k++) {
    double period = 3.1 + k * .37, q = t / period + k * .31, a = (q - floor(q)) * period;
    guint32 r = px_hash((int)floor(q), 300 + k);
    if (many == 1 && (r >> 28) > 5) continue;
    double x = w->x + w->w * (.1 + .8 * (r & 255) / 255), y1 = w->y + w->h * (.12 + .26 * (r >> 8 & 255) / 255), y0 = w->y + w->h * .75;
    guint32 c = px_brand[r >> 16 & 3], c2 = (r >> 18 & 1) ? HEX(0xffffff) : px_brand[(r >> 19) & 3];
    if (a < .7) { double u = a / .7; for (int i = 0; i < 4; i++) inside(s, p, x, y0 + (y1 - y0) * u * (2 - u) + i, i ? HEX(0xffb347) : HEX(0xffffff)); continue; }
    double b = a - .7;
    if (b > 1.9) continue;
    int n = 30 + (r >> 21 & 7), ring = r >> 25 & 1;
    for (int i = 0; i < n; i++) for (int tail = 0; tail < 4; tail++) {
      double bt = MAX(0, b - tail * .07), ang = i * 2 * G_PI / n, v = ring ? 1 : .45 + .55 * ((px_hash(i, r) & 15) / 15.), d = 23 * v * (1 - exp(-bt * 2.4));
      if (b > 1.1 && (px_hash(i, (int)(t * 8)) & 3) > (b > 1.5 ? 0 : 1)) continue;
      int X = x + cos(ang) * d, Y = y1 + sin(ang) * d * .9 + bt * bt * 3.2;
      inside(s, p, X, Y, tail == 2 ? px_pack(px_mix(px_rgb(px_get(p, X, Y)), px_rgb(c), .5f)) : i & 1 ? c : c2);
    }
    if (b < .12) for (int j = -2; j < 3; j++) for (int i = -2; i < 3; i++) if (abs(i) + abs(j) < 4) inside(s, p, x + i, y1 + j, HEX(0xffffff));
  }
}

static void sleigh(Scene *s, Px *p, double t) {
  static const char art1[] = ".rw.....b....b....b\n"
                             "orr.o.oooo.oooo.ooo\n"
                             "ooooo-o..o-o..o-o.o\n"
                             ".ggg...............";
  const Box *w = &s->win;
  double c = fmod(t + 46, 71), span = (w->w + 60) / 17.;
  if (s->dark < .8 || !wx_flyable(&s->now) || c > span) return;
  int x = w->x - 25 + c * 17, y = w->y + w->h * .27 + sin(c * 1.6) * 2.5;
  for (int j = 0, i = 0; art1[j]; j++) {
    if (art1[j] == '\n') { y++; i = 0; continue; }
    char ch = art1[j];
    if (ch != '.') inside(s, p, x + i, y, ch == 'r' ? HEX(0xff2d3f) : ch == 'w' ? HEX(0xffffff) : ch == 'g' ? HEX(0xffc800) : ch == '-' ? HEX(0x8d6a3c) : ch == 'b' ? HEX(0xd9b27a) : HEX(0xb07a45));
    i++;
  }
  for (int k = 0; k < 14; k++) if (px_hash(k, (int)(t * 8)) & 1) inside(s, p, x - 2 - k * 2, y - 1 + (int)(px_hash(k, 4) % 4) - 1, px_brand[k & 3]);
}

static void digits(Px *p, int x, int y, const char *str, gboolean color) {
  static const char *const d[10] = {
    "01110 10001 10011 10101 11001 10001 01110", "00100 01100 00100 00100 00100 00100 01110", "01110 10001 00001 00110 01000 10000 11111",
    "01110 10001 00001 00110 00001 10001 01110", "00010 00110 01010 10010 11111 00010 00010", "11111 10000 11110 00001 00001 10001 01110",
    "00110 01000 10000 11110 10001 10001 01110", "11111 00001 00010 00100 01000 01000 01000", "01110 10001 10001 01110 10001 10001 01110", "01110 10001 10001 01111 00001 00010 01100"};
  for (int k = 0; *str; str++, k++) {
    if (*str == ':') { px_set(p, x, y + 2, HEX(0x98a2b8)); px_set(p, x, y + 4, HEX(0x98a2b8)); x += 2; continue; }
    const char *a = d[*str - '0'];
    for (int j = 0; j < 7; j++) for (int i = 0; i < 5; i++) if (a[j * 6 + i] == '1') px_set(p, x + i, y + j, color ? px_brand[k & 3] : HEX(0xffffff));
    x += 6;
  }
}

static gboolean feast_screen(Scene *s, Px *p, double t) {
  const Box *m = &s->mon;
  double to = s->midnight - t;
  gboolean count = to > 0 && to < 3600;
  if (m->w < 28 || (!count && fmod(t, 26) > 7 && !(to < 0 && to > -900))) return FALSE;
  char b[16];
  px_rect(p, m->x, m->y, m->w, m->h, HEX(0x05070d));
  for (int k = 0; k < 12; k++) { guint32 r = px_hash(k, 61); px_set(p, m->x + (r & 255) % m->w, m->y + (int)fmod((r >> 8 & 63) + t * (2 + (r >> 16 & 3)), m->h), HEX(0x5d7bb0)); }
  if (count) { int q = (int)ceil(to); g_snprintf(b, sizeof b, "%02d:%02d", q / 60 % 60, q % 60); if (q < 3600) digits(p, m->x + 2, m->y + 6, b, q <= 10); }
  else { g_snprintf(b, sizeof b, "%d", s->sky.feast); digits(p, m->x + (m->w - 23) / 2, m->y + 6 - ((int)(t * 4) % 8 == 0), b, TRUE); }
  return TRUE;
}

static void feast_lights(Scene *s, Px *p, double t) {
  const Box *w = &s->win;
  int panes = MAX(2, (w->w + 14) / 44), k = 0;
  for (int i = 0; i < panes; i++) {
    int a = w->w * i / panes, b = w->w * (i + 1) / panes, deep = MIN(6, w->h / 6);
    for (int x = a; x < b; x++) {
      double u = (x - a + .5) / (b - a) * 2 - 1;
      int X = w->x + x, Y = w->y + lround((1 - u * u) * deep);
      gboolean covered = FALSE;
      for (int l = 0; l < s->nlamps; l++) covered |= abs(X - s->lamps[l]) < 8 && Y <= s->lampy + 1;
      if (covered) continue;
      px_set(p, X, Y, HEX(s->sky.spook ? 0x2a1640 : 0x0c4a26));
      if ((x - a) % 4 == 2) { guint32 c; gboolean on = bulb(s, k++, t, &c); shine(s, p, X, Y + 1, c, on); if (on) px_set(p, X, Y + 2, c); }
    }
  }
  for (int i = 0; i < s->nshelf; i++) for (int x = s->shelf[i].x + 1, n = 0; x < s->shelf[i].x + s->shelf[i].w - 1; x += 3, n++) {
    guint32 c;
    gboolean on = bulb(s, n + i * 3, t + i, &c);
    shine(s, p, x, s->shelf[i].y + 2 + (n & 1), c, on);
  }
  if (s->tree) {
    int cx = s->tree, top = s->desk - 4 - s->tree_h;
    for (int j = 2, n = 0; j < s->tree_h; j += 2, n++) {
      int h = fir_half(s, j) - 1;
      if (h < 1) continue;
      for (int q = 0; q < 1 + h / 3; q++) {
        int x = -h + (int)((px_hash(n, q) % (2 * h + 1)));
        guint32 c;
        gboolean on = bulb(s, n * 3 + q, t * .8, &c);
        shine(s, p, cx + x, top + j, c, on);
      }
    }
    gboolean big = (int)(t * 2) & 1;
    px_rect(p, cx - 1, top - 2, 3, 1, HEX(0xffc800)); px_rect(p, cx, top - 3, 1, 3, HEX(0xffc800)); px_set(p, cx, top - 2, HEX(0xffffff));
    if (big) { px_set(p, cx - 2, top - 2, HEX(0xffe68a)); px_set(p, cx + 2, top - 2, HEX(0xffe68a)); px_set(p, cx, top - 4, HEX(0xffe68a)); }
  }
}

static void settle(Scene *s, double t) {
  if (!s->set) { s->now = s->from = s->to = s->usual; s->set = TRUE; s->last = t; s->drift = t; }
  float before = s->now.v[WX_STORM];
  if (s->turn) {
    float u = (t - s->turn) / TURN;
    if (u >= 1) { s->now = s->to; s->turn = 0; } else s->now = wx_step(&s->from, &s->to, MAX(u, 0));
  }
  if (before < .9f && s->now.v[WX_STORM] >= .9f) s->storm0 = t;
  double dt = CLAMP(t - s->last, 0, .4);
  float wind = s->now.v[WX_WIND];
  s->last = t;
  s->drift += dt * (wind < 0 ? -1 : 1) * (.75 + 7 * wind * wind);
}

static void turn_to(Scene *s, const Wx *to, double t, gboolean soft) {
  if (!s->set) settle(s, t);
  if (!memcmp(&s->to, to, sizeof *to)) return;
  s->to = *to;
  if (soft) { s->from = s->now; s->turn = t; s->drift0 = s->drift; } else { s->now = *to; s->turn = 0; s->storm0 = t - 2; }
}

void scene_weather(Scene *s, const Wx *to, double t, gboolean soft) {
  s->own = to != NULL;
  turn_to(s, to ? to : &s->usual, t, soft);
}

gboolean scene_turns(Scene *s, double t) {
  settle(s, t);
  static const int lights[] = {WX_COVER, WX_DARK, WX_FOG, WX_STORM, WX_CAPS};
  for (guint i = 0; i < G_N_ELEMENTS(lights); i++) if (fabsf(s->now.v[lights[i]] - s->seen.v[lights[i]]) > (s->turn ? .012f : 1e-5f)) return TRUE;
  return FALSE;
}

int scene_pace(const Scene *s) {
  const float *v = s->now.v;
  return s->turn ? 20 : desk_moves(s->desk_life) || s->seat_over || v[WX_RAIN] > .05f || v[WX_HAIL] > 0 || fabsf(v[WX_WIND]) > .45f ? 14 : 8;
}

void scene_degrees(Scene *s, gboolean known, int degrees, double t) {
  if (known && !s->known) s->told = t;
  s->known = known; s->degrees = degrees;
}

void scene_habits(Scene *s, gboolean lively, int busy) { s->still_life = !lively; s->busy = busy; }

static Glass glass_of(Scene *s, double t) {
  const Box *w = &s->win;
  double day = s->sky.set - s->sky.rise, u = (s->sky.hour - s->sky.rise) / day;
  return (Glass){.p = s->frame, .room = s->room->d, .town = s->town->d, .x = w->x, .y = w->y, .w = w->w, .h = w->h, .mid = s->mid,
                 .lum = (s->ambient.r + s->ambient.g + s->ambient.b) / 3, .night = s->dark, .top = s->top, .mids = s->mids, .low = s->low, .sunx = s->sunx, .suny = s->suny,
                 .sun = u > -.06 && u < 1.06, .shower = s->sky.shower, .spook = s->sky.spook, .season = s->sky.season, .px = s->look_x, .py = s->look_y,
                 .t = t, .drift = s->drift, .drift0 = s->drift0, .storm0 = s->storm0};
}

static void pumpkins(Scene *s, Px *p, double t) {
  float dark = s->lamp;
  for (int i = 0; i < s->nshelf; i++) spook_pumpkin(p, s->shelf[i].x + s->shelf[i].w - 10 - (i & 1) * 14, s->shelf[i].y - 1, 0, t + i, dark * .6f);
  if (!s->plant) return;
  int x = s->plant - 1, y = s->desk - 1;
  spook_pumpkin(p, x, y, 1, t, dark * .5f);
  spook_pumpkin(p, x + 13, y, 0, t + 3, dark * .5f);
  float f = .75f + .25f * ((px_hash((int)(t * 4), 7) & 3) / 3.f);
  for (int j = -16; j < 12; j++) for (int i = -18; i < 34; i++) {
    float d = hypotf((i - 8) * .8f, j + 5);
    guint32 c = px_get(p, x + i, y + j);
    if (!c || d > 18 || s->room->d[CLAMP(y + j, 0, s->h - 1) * s->w + CLAMP(x + i, 0, s->w - 1)] != c) continue;
    px_set(p, x + i, y + j, px_pack(px_mix(px_rgb(c), px_rgb(0xff8a1f), (.10f + .20f * dark) * f * floorf((1 - d / 18) * 5 + px_bayer(x + i, y + j)) / 5)));
  }
}

static gboolean behind_lamp(int x, int y, gpointer data) {
  Scene *s = data;
  for (int l = 0; l < s->nlamps; l++) if (abs(x - s->lamps[l]) < 8 && y <= s->lampy + 1) return TRUE;
  return FALSE;
}

static void ornament(Scene *s, Px *p, double t) {
  const Box *w = &s->win;
  if (w->h > 30) nz_band(p, w->x, w->y, w->w, t, behind_lamp, scene_tint, s);
  for (int i = 0; i < s->nshelf; i++) nz_bunting(p, s->shelf[i].x, s->shelf[i].y + 1, s->shelf[i].w, t + i, scene_tint, s);
}

static void screen_doc(Scene *s, Px *p, double t, int page, int done) {
  const Box *m = &s->mon;
  int lines = (m->h - 5) / 2, f8 = (int)(t * 8);
  px_rect(p, m->x + 4, m->y + 3, m->w - 8, m->h - 3, HEX(0xf4f7ff));
  for (int l = 0; l < lines; l++) {
    int full = 5 + px_hash(l, page) % MAX(1, m->w - 15), got = CLAMP(done - l * 16, 0, 16) * full / 16;
    if (l && px_hash(l, page + 50) % 5 == 0) { if (got) for (int i = 0; i < 4; i++) if (got > i * 2) px_rect(p, m->x + 6 + i * 3, m->y + 4 + l * 2, 2, 1, px_brand[i]); continue; }
    px_rect(p, m->x + 6, m->y + 4 + l * 2, MIN(got, m->w - 12), 1, l ? HEX(0x98a2b8) : HEX(0x111111));
    if (done / 16 == l && f8 % 4 < 2) px_set(p, m->x + 6 + MIN(got, m->w - 12), m->y + 4 + l * 2, HEX(0x1e90ff));
  }
}

static void screen_chart(Scene *s, Px *p, int page, float u) {
  const Box *m = &s->mon;
  int x0 = m->x + 4, w = m->w - 8, h = m->h - 6, base = m->y + m->h - 2, n = w / 4, last = 0;
  px_rect(p, x0, m->y + 3, w, m->h - 3, HEX(0xf4f7ff));
  for (int i = 0; i < n; i++) {
    float full = .25f + .6f * chance(i, page + 400) * (.5f + .5f * i / n), k = ss(i * .06f, i * .06f + .25f, u);
    int b = lroundf(full * h * k), y = base - b - 1 - (i & 1);
    px_rect(p, x0 + 1 + i * 4, base - b, 3, b, px_brand[i & 3]);
    if (u > .6f && (u - .6f) * 3 > (float)i / n) { for (int q = 0; q < 4; q++) px_set(p, x0 + 2 + i * 4 - q, i ? y + (last - y) * q / 4 : y, HEX(0x15171c)); }
    last = y;
  }
  px_rect(p, x0 + 1, base, w - 2, 1, HEX(0x98a2b8));
}

static void screen_snake(Scene *s, Px *p, double t) {
  const Box *m = &s->mon;
  int w = m->w - 2, h = m->h - 4, f = (int)(t * 8), len = 9 + (f / 40) % 8, loop = 2 * (w + h) - 4;
  px_rect(p, m->x, m->y + 2, m->w, m->h - 2, HEX(0x071208));
  for (int k = 0; k < len; k++) {
    int q = (f - k + loop * 8) % loop, x, y;
    if (q < w) { x = q; y = 0; } else if (q < w + h - 1) { x = w - 1; y = q - w + 1; } else if (q < 2 * w + h - 2) { x = 2 * w + h - 3 - q; y = h - 1; } else { x = 0; y = loop - q; }
    int in = (f / loop) % 3 * 2;
    x = CLAMP(x, in, w - 1 - in); y = CLAMP(y, in, h - 1 - in);
    px_set(p, m->x + 1 + x, m->y + 3 + y, k ? (k & 1 ? HEX(0x00c853) : HEX(0x00e05a)) : HEX(0xffffff));
  }
  if (f % 6 < 4) px_set(p, m->x + 1 + w / 2 + (f / 40 * 7) % 9 - 4, m->y + 3 + h / 2 + (f / 40 * 3) % 5 - 2, HEX(0xff2d3f));
}

static void screen_slide(Scene *s, Px *p, int page, float u) {
  const Box *m = &s->mon;
  int k = MIN(2, (int)(u * 3)), x = m->x + 2, y = m->y + 3, w = m->w - 4, h = m->h - 4;
  px_rect(p, x, y, w, h, px_brand[(page + k) & 3]);
  px_rect(p, x + 2, y + 2, w / 2, 2, HEX(0xffffff));
  for (int i = 0; i < 3 && u * 3 - k > .15f + i * .15f; i++) px_rect(p, x + 2, y + 6 + i * 2, w / 3 + (int)(px_hash(i, page + k) % 4), 1, HEX(0xffffff));
  for (int j = -3; j < 4; j++) for (int i = -3; i < 4; i++) if (k == 1 ? abs(i) + abs(j) < 4 : k == 2 ? j >= 0 || abs(i) < 4 + j : hypotf(i, j) < 3.6f) px_set(p, x + w - 6 + i, y + h / 2 + 1 + j, i > 0 && k != 1 ? HEX(0xe3e8f2) : HEX(0xffffff));
}

static void screen_boo(Scene *s, Px *p, double t) {
  static const char boo[] = "###...##...##..#\n#..#.#..#.#..#.#\n###..#..#.#..#.#\n#..#.#..#.#..#..\n###...##...##..#";
  const Box *m = &s->mon;
  px_rect(p, m->x, m->y, m->w, m->h, HEX(0x12051f));
  const PxPal pal[] = {{'#', (int)(t * 3) % 5 ? HEX(0xff8a1f) : HEX(0x7dff3a)}, {0}};
  px_art(p, m->x + (m->w - 16) / 2, m->y + 2 + ((int)(t * 2) & 1), boo, pal, FALSE, NULL, NULL);
  if (m->h > 16) spook_pumpkin(p, m->x + (m->w - 7) / 2, m->y + m->h - 3, 0, t, 0);
}

static Place place_of(Scene *s, double t) {
  const float *v = s->now.v;
  Glass g = glass_of(s, t);
  return (Place){.y = s->desk, .left = s->dl, .right = s->dr, .home = s->m1 - s->m0 < 8 ? (s->m0 + s->m1) / 2 : s->m0, .cat = s->cat, .plant = s->sky.spook || s->win.h <= 34 ? 0 : s->plant, .tree = s->tree,
                 .lamp = s->dlamp, .cup = s->cup, .screen_x = s->mon.x, .screen_w = s->mon.w, .look_x = s->look_x, .look_y = s->look_y, .width = s->w,
                 .night = s->sky.hour > 23 || s->sky.hour < 6, .dark_clear = s->dark > .8 && v[WX_COVER] < .5f, .feast = s->sky.feast != 0, .spook = s->sky.spook, .nauryz = nauryz(s), .rain = v[WX_RAIN] > .2f,
                 .cold = v[WX_COLD] > .3f, .snow = v[WX_CAPS] > .4f, .summer = s->dark < .2f && v[WX_COVER] < .5f && s->sky.season == 2, .cheers = s->sky.feast && t > s->midnight && t < s->midnight + 25,
                 .bang = wx_since(&g, &s->now) < 1.5, .busy = s->busy, .edge = px_mix(px_rgb(0x8ea6d8), px_rgb(0x4a4a55), 1 - s->lamp * .6f)};
}

static void flower(Scene *s, Px *p, double t) {
  double b = s->plant && !s->tree && !s->sky.spook ? desk_bloom(s->desk_life, t) : 0;
  if (b <= 0) return;
  if (nauryz(s)) { nz_bloom(p, s->plant, s->desk, b, scene_tint, s); return; }
  static const int at[3][2] = {{4, -15}, {9, -17}, {1, -12}};
  for (int k = 0; k < 3; k++) {
    double u = CLAMP(b * 3 - k, 0, 1);
    int x = s->plant + at[k][0], y = s->desk + at[k][1];
    guint32 c = k == 0 ? HEX(0xff8fa8) : k == 1 ? HEX(0xffc800) : HEX(0x6db8ff);
    if (u > .3) px_set(p, x, y, scene_tint(c, x, y, s));
    if (u < 1) continue;
    static const int n[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (int i = 0; i < 4; i++) px_set(p, x + n[i][0], y + n[i][1], scene_tint(c, x + n[i][0], y + n[i][1], s));
    px_set(p, x, y, HEX(k == 1 ? 0xffffff : 0xffe14a));
  }
}

Px *scene_frame(Scene *s, double t) {
  if (!s->frame) return NULL;
  const Box *w = &s->win;
  Px *p = s->frame;
  settle(s, t);
  Glass g = glass_of(s, t);
  if (s->fresh) { s->midnight = t + s->sky.to_new; s->fresh = FALSE; }
  int W = s->w;
  int f8 = (int)(t * 8);
  for (int y = 0; y < w->h; y++) memcpy(p->d + (w->y + y) * W + w->x, s->out->d + (w->y + y) * W + w->x, w->w * 4);
  float stars = s->dark * (1 - ss(.45f, .95f, s->now.v[WX_COVER])) * (1 - s->now.v[WX_FOG]);
  if (stars > .2f) for (int k = 0; k < w->w * w->h / 70; k++) {
    guint32 r = px_hash(k, 11);
    int x = w->x + r % w->w, y = w->y + (r >> 12) % MAX(1, (int)(w->h * .62f));
    if (hypotf(x - s->sunx, y - s->suny) < 8) continue;
    float tw = .55f + .45f * sinf(t * (.6f + (r >> 24 & 7) * .22f) + k), a = floorf(tw * 4) / 4 * stars * ((r >> 27 & 3) ? .5f : 1);
    inside(s, p, x, y, px_pack(px_mix(px_rgb(px_get(p, x, y)), px_rgb((r >> 29) ? 0xffffff : 0x9fc4ff), a)));
  }
  if (s->sky.spook) spook_sky(&g, &s->now);
  if (nauryz(s)) nz_sky(&g, &s->now);
  life_sky(&g, &s->now, !s->still_life);
  wx_sky(&g, &s->now);
  gboolean calm = s->now.v[WX_COVER] < .75f && s->now.v[WX_RAIN] < .05f;
  if (s->dark < .2f && !s->sky.winter && calm) {
    for (int k = 0; k < 3; k++) {
      double c = fmod(t * 5 + k * 9, w->w + 160);
      int x = w->x - 20 + c, y = w->y + w->h * .24 + k * 3 + sin(t * 1.3 + k) * 2, up = (f8 / 2 + k) & 1;
      static const int dx[5] = {-2, -1, 0, 1, 2};
      for (int i = 0; i < 5; i++) inside(s, p, x + dx[i], y - (abs(dx[i]) == (up ? 2 : 1)), HEX(0x1a2440));
    }
  }
  if (s->sky.feast) { sleigh(s, p, t); rockets(s, p, t); }
  for (int y = w->h / 3; y < w->h; y++) {
    guint32 *q = p->d + (w->y + y) * W + w->x, *c = s->town->d + (w->y + y) * W + w->x;
    for (int x = 0; x < w->w; x++) if (c[x]) q[x] = c[x];
  }
  if (!s->still_life) life_near(&g, &s->now, &s->scare);
  if (nauryz(s)) nz_near(&g, &s->now);
  wx_air(&g, &s->now);
  if (s->sky.spook) spook_near(&g);
  for (int y = 0; y < w->h; y++) for (int x = 0; x < w->w; x++) {
    int k = (x + y + 4000 - s->mid) % 88;
    if (k < 5 || (k > 8 && k < 10)) { guint32 *q = p->d + (w->y + y) * W + w->x + x; *q = px_pack(px_mix(px_rgb(*q), px_rgb(0xffffff), .055f)); }
  }
  if (s->known) wx_degrees(&g, s->degrees, ss(s->turn ? .6f : 0, 1, s->turn ? (t - s->turn) / TURN : t - s->told));
  for (int y = 0; y < s->h; y++) {
    guint32 *q = p->d + y * W, *c = s->room->d + y * W;
    if (y < w->y || y >= w->y + w->h) { memcpy(q, c, W * 4); continue; }
    for (int x = 0; x < W; x++) if (c[x]) q[x] = c[x];
  }

  float flash = wx_flash(&g, &s->now);
  if (flash > .05f) for (int y = 0; y < s->desk + 3; y++) for (int x = 0; x < W; x++) if (s->room->d[y * W + x]) {
    float dx = x < w->x ? w->x - x : x >= w->x + w->w ? x - w->x - w->w + 1 : 0;
    guint32 *q = p->d + y * W + x;
    *q = px_pack(px_mix(px_rgb(*q), px_rgb(0xaebcff), floorf(flash * .30f / (1 + dx * dx / 500) * 16 + px_bayer(x, y)) / 16));
  }

  const Box *m = &s->mon;
  int lines = (m->h - 5) / 2, round = lines * 16 + 30, done = (int)(t * 6) % round, page = (int)(t * 6) / round, what = px_hash(page, 1311) % 10;
  if (s->sky.spook && fmod(t, 24) > 17) screen_boo(s, p, t);
  else if (nauryz(s) && fmod(t, 26) < 8 && m->w >= 20) nz_screen(p, m->x, m->y, m->w, m->h, fmod(t, 26));
  else if (!s->sky.feast || !feast_screen(s, p, t)) {
    px_rect(p, m->x, m->y + 2, m->w, m->h - 2, HEX(0x05070d));
    float u = (float)done / round;
    if (what < 5) screen_doc(s, p, t, page, done); else if (what < 7) screen_chart(s, p, page, u); else if (what < 9) screen_slide(s, p, page, u); else screen_snake(s, p, t);
    px_rect(p, m->x, m->y, m->w, 2, HEX(0x1b1f2a));
    for (int i = 0; i < 4; i++) px_set(p, m->x + 1 + i * 2, m->y, px_brand[i]);
  }

  if (s->sky.feast || s->sky.spook) feast_lights(s, p, t);
  if (s->sky.spook) pumpkins(s, p, t);
  if (nauryz(s)) ornament(s, p, t);

  Place pl = place_of(s, t);
  desk_step(s->desk_life, &pl, t);
  if (s->cup && !desk_has_cup(s->desk_life)) {
    static const char mug[] = "wwwwgg..\nwwwwgge.\nrrrrrr.e\nwwwwgg.e\nwwwwgge.\nwwwwgg..";
    static const PxPal pal[] = {{'w', HEX(0xffffff)}, {'g', HEX(0xc2c2c2)}, {'e', HEX(0xe0e0e0)}, {'r', HEX(0xff2d3f)}, {0}};
    px_art(p, s->cup, s->desk - 6, mug, pal, FALSE, scene_tint, s);
    double hot = s->poked[SCENE_CUP] && t - s->poked[SCENE_CUP] < 3 ? 2 : 1;
    for (int k = 0; k < 3 * hot; k++) {
      double a = fmod(t * .9 * hot + k / (3.0 * hot), 1);
      int x = s->cup + 2 + lround(sin(a * 5 + k * 2) * 1.4), y = s->desk - 7 - a * 9;
      guint32 c = px_get(p, x, y);
      if (a < .9) px_set(p, x, y, px_pack(px_mix(px_rgb(c), px_rgb(0xffffff), (1 - a) * .75f)));
    }
  }
  flower(s, p, t);
  if ((f8 / 3) % 5 == 0 && s->dr - s->dl > 110 && roomy(s)) px_set(p, s->dl + 14, s->floor - MIN(24, s->floor - s->desk - 5) + 8, HEX(0x003d18));

  desk_draw(s->desk_life, p, &pl, t, scene_tint, s);
  double sa = t - s->seat_at;
  if (s->seat_say && s->flamp && roomy(s) && (s->seat_over || sa < .25)) {
    double u = s->seat_over ? MIN(1, sa / .18) : 1 - sa / .25;
    int hop = s->seat_over && sa < .3 ? lround(sin(MIN(1, sa / .3) * G_PI) * 2) : 0;
    if (u > .3) px_bubble(p, s->seat_say, s->dl - 44, s->floor - 23 - hop - lround((1 - u) * 3), 9999, 2, s->flamp - 6);
  }
  return p;
}

Px *scene_still(Scene *s) {
  if (!s->still) return NULL;
  const Box *w = &s->win;
  memcpy(s->still->d, s->room->d, (size_t)s->w * s->h * 4);
  for (int y = w->y; y < w->y + w->h; y++) for (int x = w->x; x < w->x + w->w; x++) {
    int i = y * s->w + x;
    if (!s->still->d[i]) s->still->d[i] = s->town->d[i] ? s->town->d[i] : s->out->d[i];
  }
  return s->still;
}

Scene *scene_new(void) {
  Scene *s = g_new0(Scene, 1);
  s->lamp_user = -1;
  s->busy = 1;
  s->look_x = s->look_y = -1;
  s->desk_life = desk_new();
  return s;
}

static void drop(Scene *s) { px_free(s->room); px_free(s->out); px_free(s->town); px_free(s->still); px_free(s->frame); s->room = s->out = s->town = s->still = s->frame = NULL; }
void scene_free(Scene *s) { drop(s); desk_free(s->desk_life); px_bubble_free(s->seat_say); g_free(s); }

gboolean scene_resize(Scene *s, int w, int h, int hero, int mid) {
  w = CLAMP(w, 8, 2200); h = CLAMP(h, 8, 1400); hero = CLAMP(hero, 8, h); mid = CLAMP(mid, 4, w - 4);
  if (s->frame && w == s->w && h == s->h && hero == s->hero && mid == s->mid) return FALSE;
  if (!s->frame || w != s->w || h != s->h) { drop(s); s->room = px_new(w, h); s->out = px_new(w, h); s->town = px_new(w, h); s->still = px_new(w, h); s->frame = px_new(w, h); }
  s->w = w; s->h = h; s->hero = hero; s->mid = mid;
  layout(s);
  if (s->lit) scene_light(s, &s->sky);
  return TRUE;
}

void scene_light(Scene *s, const Sky *sky) {
  int a, b;
  float t;
  Sky k = *sky;
  s->sky = k;
  s->lit = TRUE;
  if (!s->frame) return;
  s->fresh = TRUE;
  px_hat = k.feast ? 1 : k.spook ? 2 : k.nauryz == 2 ? 3 : 0;
  layout(s);
  day_key(&k, &a, &b, &t);
  s->top = key_rgb(a, b, t, 0); s->mids = key_rgb(a, b, t, 1); s->low = key_rgb(a, b, t, 2);
  s->ambient = key_rgb(a, b, t, 3);
  s->dark = s->lamp = K[a].lamp + (K[b].lamp - K[a].lamp) * t;
  s->usual = (Wx){{[WX_COVER] = .3f, [WX_WIND] = .14f, [WX_SNOW] = k.winter && k.day % 5 != 2 ? .5f : 0, [WX_CAPS] = k.winter, [WX_COLD] = k.winter && k.feast ? .55f : 0}};
  if (!s->own && s->set && memcmp(&s->to, &s->usual, sizeof s->usual)) { s->now = s->to = s->usual; s->turn = 0; }
  if (!s->set) s->now = s->usual;
  if (k.spook) {
    float d = ss(.2f, 1, s->dark);
    s->top = px_mix(s->top, px_rgb(0x1c0a48), .85f * d); s->mids = px_mix(s->mids, px_rgb(0x64209a), .85f * d); s->low = px_mix(s->low, px_rgb(0xe0561c), .7f * d);
  }
  if (k.nauryz == 2) {
    float d = 1 - s->dark;
    s->low = px_mix(s->low, px_rgb(0xffe3a8), .22f * d); s->top = px_mix(s->top, px_rgb(0x1a8cff), .12f * d);
  }
  weather_light(s);
  double want = s->lamp;
  if (s->lamp_user == (want > .5)) s->lamp_user = -1;
  if (s->lamp_user >= 0) s->lamp = s->lamp_user;
  px_clear(s->town, 0);
  double room = s->lamp;
  s->lamp = want;
  sky_draw(s);
  s->lamp = room;
  room_draw(s);
}

SceneSpot scene_hit(Scene *s, int x, int y) {
  int d = s->desk;
  Place pl = place_of(s, s->last);
  if (desk_hit(s->desk_life, &pl, x, y)) return SCENE_MASCOT;
  if (desk_hit_cat(s->desk_life, &pl, x, y)) return SCENE_CAT;
  if (s->cup && x >= s->cup - 1 && x < s->cup + 8 && y >= d - 8 && y <= d) return SCENE_CUP;
  if (s->flamp && roomy(s) && x >= s->dl - 59 && x < s->dl - 25 && y >= s->floor - 23 && y <= s->floor + 3) return SCENE_SEAT;
  if (s->dlamp && x >= s->dlamp - 1 && x < s->dlamp + 14 && y >= d - 17 && y <= d) return SCENE_LAMP;
  for (int i = 0; i < s->nlamps; i++) if (abs(x - s->lamps[i]) < 7 && y <= s->lampy + 1) return SCENE_LAMP;
  return SCENE_NOTHING;
}

void scene_hello(Scene *s, double t, gboolean away) {
  if (away) s->side = s->landed_x = 0;
  else if (s->landed_x > 0) desk_land(s->desk_life, s->landed_x);
  else if (s->side && s->frame) { Place pl = place_of(s, t); desk_land(s->desk_life, desk_spot(&pl, s->side == 1)); }
  if (!away) s->side = s->landed_x = 0;
  desk_away(s->desk_life, away, t);
}
void scene_say(Scene *s, const char *text) { desk_say(s->desk_life, text); }
void scene_stroke(Scene *s, double cells, double t) { desk_stroke(s->desk_life, cells, t); }
void scene_order(Scene *s, int act, int cat, double t) { Place pl = place_of(s, t); if (act >= 0) desk_order(s->desk_life, &pl, act, t); if (cat >= 0) desk_order_cat(s->desk_life, cat, t); }

gboolean scene_seat(Scene *s, int *x, int *y) {
  if (!s->frame) return FALSE;
  if (!s->side) s->side = g_random_boolean() ? 1 : 2;
  Place pl = place_of(s, s->last);
  *x = desk_spot(&pl, s->side == 1);
  *y = s->desk - PM_H;
  return TRUE;
}

void scene_landed(Scene *s, int x) { s->landed_x = MAX(0, x); }

void scene_seat_label(Scene *s, const char *text, gboolean over, double t) {
  if (!s->seat_say) {
    s->seat_say = px_bubble_new(text, 120);
    gboolean light = od_theme_light();
    s->seat_say->paper = HEX(od_theme_hex(light ? 0x1c1c1f : 0x1c1d22)); s->seat_say->ink = HEX(od_theme_hex(0x9a9ca4)); s->seat_say->edge = HEX(od_theme_hex(0x3a3c44));
  }
  if (over != s->seat_over) { s->seat_over = over; s->seat_at = t; }
}
gboolean scene_near_cat(Scene *s, int x, int y) { Place pl = place_of(s, s->last); return desk_near_cat(&pl, x, y); }

void scene_look(Scene *s, int x, int y) { s->look_x = x; s->look_y = y; }

void scene_poke(Scene *s, SceneSpot spot, double t) {
  if (spot == SCENE_LAMP) {
    s->lamp_user = s->lamp > .5f ? 0 : 1;
    scene_light(s, &s->sky);
  } else if (spot == SCENE_MASCOT) desk_poke(s->desk_life, t);
  else if (spot == SCENE_CAT) desk_stroke(s->desk_life, 5, t);
  else if (spot) s->poked[spot] = t;
}

#include "life.h"
#include <string.h>

typedef void (*Put)(const Glass *, int, int, guint32);
static void air_put(const Glass *g, int x, int y, guint32 c) { if (open_at(g, x, y)) g->p->d[y * g->p->w + x] = c; }

static void art(const Glass *g, Put put, int x, int y, const char *a, const PxPal *pal, gboolean flip, float light) {
  int w = strcspn(a, "\n");
  for (int i = 0, j = 0; *a; a++) {
    if (*a == '\n') { j++; i = 0; continue; }
    for (const PxPal *q = pal; q->ch; q++) if (q->ch == *a) put(g, x + (flip ? w - 1 - i : i), y + j, px_pack(dim(px_rgb(q->c), light)));
    i++;
  }
}

static void shine(const Glass *g, float clear) {
  for (int lane = 0; lane < 2; lane++) {
    double q = g->t / (4.3 + lane * 2.9) + lane * .4;
    int n = (int)q;
    float a = (q - n) * (4.3f + lane * 2.9f) / 1.7f;
    if (a > 1 || chance(n, 1001 + lane) < .25f) continue;
    float k = sinf(a * G_PI) * clear;
    int x = g->x + 6 + chance(n, 1003 + lane) * (g->w - 12), y = g->y + 4 + chance(n, 1005 + lane) * g->h * .46f, r = 1 + lroundf(k * 3);
    if (hypotf(x - g->sunx, y - g->suny) < 16) continue;
    Rgb c = px_rgb(px_hash(n, 1007) & 1 ? 0xffffff : px_hash(n, 1008) & 1 ? 0xffe9b0 : 0xa9d2ff);
    sky_mix(g, x, y, (Rgb){1, 1, 1}, k);
    for (int i = 1; i <= r; i++) { float l = k * (1 - (i - 1) / (float)r) * .9f; sky_mix(g, x + i, y, c, l); sky_mix(g, x - i, y, c, l); sky_mix(g, x, y + i, c, l); sky_mix(g, x, y - i, c, l); }
    if (r > 2) for (int i = 0; i < 4; i++) sky_mix(g, x + (i & 1 ? 1 : -1), y + (i & 2 ? 1 : -1), c, k * .35f);
  }
}

static void meteors(const Glass *g, float clear) {
  float slot = g->shower ? 3.7f : 23;
  for (int lane = 0; lane < (g->shower ? 2 : 1); lane++) {
    double q = g->t / slot + lane * .43;
    int n = (int)q;
    if (chance(n, 1011 + lane) < (g->shower ? .25f : .4f)) continue;
    gboolean big = chance(n, 1013 + lane) > (g->shower ? .88f : .70f);
    float life = big ? 1.7f : .8f, a = ((q - n) * slot - chance(n, 1015 + lane) * (slot - life - .2f)) / life;
    if (a < 0 || a > 1) continue;
    int dir = g->shower ? 1 : px_hash(n, 1017) & 1 ? 1 : -1;
    float x0 = g->x + g->w * (dir > 0 ? .04f + .55f * chance(n, 1019 + lane) : .96f - .55f * chance(n, 1019 + lane)), y0 = g->y + 2 + g->h * .16f * chance(n, 1021 + lane), far = big ? g->w * .40f : g->w * .22f;
    float fall = .34f + .22f * chance(n, 1023), x = x0 + dir * far * a, y = y0 + far * a * fall, fade = clear * MIN(1, (1 - a) * 4);
    int tail = (big ? 26 : 13) * MIN(1, a * 4);
    for (int i = tail; i > 0; i--) {
      float u = (float)i / tail;
      Rgb c = big ? px_mix(px_rgb(0xffe27a), px_rgb(u > .5f ? 0x4f7dff : 0xff7a3c), u) : px_mix((Rgb){1, 1, 1}, px_rgb(0x8fb8ff), u);
      sky_mix(g, x - dir * i, y - i * fall, c, fade * (1 - u) * .95f);
      if (big && u < .55f) { sky_mix(g, x - dir * i, y - i * fall - 1, c, fade * (.55f - u)); sky_mix(g, x - dir * i, y - i * fall + 1, c, fade * (.55f - u)); }
      if (big && px_hash(i, (int)(g->t * 9)) % 9 == 0) sky_mix(g, x - dir * i, y - i * fall + 2 + (i & 1), px_rgb(0xffc860), fade * .8f);
    }
    sky_mix(g, x, y, (Rgb){1, 1, 1}, fade);
    if (big) { sky_mix(g, x + dir, y, (Rgb){1, 1, 1}, fade); sky_mix(g, x, y + 1, (Rgb){1, 1, 1}, fade); sky_mix(g, x + dir, y + 1, px_rgb(0xfff0b0), fade); for (int j = -4; j < 6; j++) for (int i = -4; i < 6; i++) { float d = hypotf(i - .5f, j - .5f); if (d < 5) sky_mix(g, x + i, y + j, px_rgb(0xffc870), fade * .22f * (1 - d / 5)); } }
  }
}

static void plane(const Glass *g, float a, int n, gboolean night) {
  static const char day[] = "b............\nbb......w....\nbbwwwwwwwwww.\n.wwkwkwkwkwww\n....sww......\n...sww.......\n..sw.........";
  int dir = px_hash(n, 1031) & 1 ? 1 : -1;
  float v = night ? 11 : 15, way = a * v - 14, x = dir > 0 ? g->x + way : g->x + g->w - way, y = g->y + g->h * (.12f + .14f * chance(n, 1033)) - way * .02f;
  if (night) {
    int f = (int)(g->t * 8);
    for (int i = 0; i < 8; i++) sky_mix(g, x - dir * i, y, px_rgb(0x2a3358), .8f);
    for (int i = 1; i < 7; i += 2) sky_put(g, x - dir * i, y, HEX(0xffe08a));
    if (f % 8 < 2) { sky_put(g, x - dir * 4, y + 1, HEX(0xff2d3f)); sky_mix(g, x - dir * 4, y + 2, px_rgb(0xff2d3f), .5f); sky_mix(g, x - dir * 5, y + 1, px_rgb(0xff2d3f), .5f); sky_mix(g, x - dir * 3, y + 1, px_rgb(0xff2d3f), .5f); }
    if (f % 8 == 4 || f % 8 == 6) sky_put(g, x - dir * 8, y - 1, HEX(0xffffff));
    return;
  }
  for (int i = 12; i < 100 && i < way + 10; i++) for (int j = 0; j < 2; j++) if (px_bayer(x - dir * i, y + j) > i / 115.f) sky_mix(g, x - dir * i, y + 3 + (j ? (i > 45) - (i <= 45) * 0 : 0), (Rgb){1, 1, 1}, .75f * (1 - i / 100.f));
  const PxPal pal[] = {{'w', HEX(0xffffff)}, {'b', HEX(0x1e90ff)}, {'s', HEX(0xa8b4c8)}, {'k', HEX(0x35507a)}, {0}};
  art(g, sky_put, dir > 0 ? x - 12 : x, y, day, pal, dir < 0, .35f + .65f * g->lum);
}

static void balloon(const Glass *g, float a, int n) {
  int dir = px_hash(n, 1041) & 1 ? 1 : -1;
  float way = a * 6.2f - 10, l = .35f + .65f * g->lum;
  int x = dir > 0 ? g->x + way : g->x + g->w - way, y = g->y + g->h * .30f + sinf(a * .5f) * 3 - a * .12f;
  for (int j = -8; j < 8; j++) {
    float half = j < 1 ? sqrtf(MAX(0, 64 - j * j)) * .92f : 7.4f - j * .78f;
    for (int i = -8; i < 9; i++) {
      if (fabsf(i) > half) continue;
      float u = half > .5f ? i / (half + .5f) : 0;
      int s = (int)((asinf(CLAMP(u, -1, 1)) / G_PI + .5f) * 6);
      Rgb c = s & 1 ? (Rgb){1, 1, 1} : px_rgb(px_brand[(s / 2 + 3) & 3]);
      sky_put(g, x + i, y + j, px_pack(dim(c, l * (u > .45f ? .74f : 1))));
    }
  }
  for (int j = 8; j < 11; j++) { sky_put(g, x - 2, y + j, px_pack(dim(px_rgb(0x8d6a3c), l))); sky_put(g, x + 2, y + j, px_pack(dim(px_rgb(0x8d6a3c), l))); }
  for (int j = 11; j < 14; j++) for (int i = -2; i < 3; i++) sky_put(g, x + i, y + j, px_pack(dim(px_rgb(i > 0 ? 0x8d5a2c : 0xb87a45), l)));
  if (fmodf(a, 5) < .9f) { sky_put(g, x, y + 9, HEX(0xffd35a)); sky_put(g, x, y + 8, HEX(0xff8a1f)); }
}

static void bird_flock(const Glass *g, float a, int n) {
  int dir = px_hash(n, 1051) & 1 ? 1 : -1, f = (int)(g->t * 8);
  for (int k = -3; k < 4; k++) {
    float way = a * 9 - 8 - abs(k) * 7, x = dir > 0 ? g->x + way : g->x + g->w - way, y = g->y + g->h * .22f + k * 3.4f + sinf(a * .6f) * 2;
    int up = (f / 2 + k + 9) & 3;
    for (int i = -2; i < 3; i++) sky_put(g, x + i, y - (up == 0 ? abs(i) : up == 2 ? -abs(i) / 2 : abs(i) / 2), HEX(0x1a2440));
  }
}

static void paper(const Glass *g, float a, int n) {
  static const char p[] = "w......\nwww....\nswwwww.\n.sswwww\n...ss..";
  const PxPal pal[] = {{'w', HEX(0xffffff)}, {'s', HEX(0x9fb2d6)}, {0}};
  float u = a / 9;
  if (u > 1) return;
  art(g, air_put, g->x - 8 + u * (g->w + 16), g->y + g->h * (.42f + .16f * sinf(u * 9 + n)) - sinf(u * G_PI) * g->h * .14f, p, pal, FALSE, .5f + .5f * g->lum);
}

static void saucer(const Glass *g, float a, int n) {
  float stop = g->w * (.3f + .4f * chance(n, 1061)), x, y = g->y + g->h * .25f;
  if (a < 3) x = -14 + (stop + 14) * (1 - (1 - a / 3) * (1 - a / 3));
  else if (a < 10) { x = stop + sinf((a - 3) * 1.3f) * 3; y += sinf(a * 2) * 1.5f; }
  else { float u = a - 10; x = stop + u * u * 170; y -= u * u * 34; }
  if (x > g->w + 20) return;
  x += g->x;
  if (a > 4 && a < 9) { float k = MIN(1, MIN(a - 4, 9 - a)); for (int j = 4; j < g->h * .62f; j++) for (int i = -3 - j / 4; i <= 3 + j / 4; i++) sky_mix(g, x + i, y + j, px_rgb(0x8dffcf), k * (.36f - j * .004f) * (px_bayer(x + i, y + j + (int)(g->t * 8)) > .25f)); }
  for (int j = -4; j < 4; j++) for (int i = -8; i < 9; i++) {
    float dome = i * i / 16.f + (j + 1) * (j + 1) / 10.f, dish = i * i / 66.f + (j - 1) * (j - 1) / 5.f;
    if (dish < 1) sky_put(g, x + i, y + j, j == 1 ? ((i + 9) % 3 == 1 ? px_brand[((i + 9) / 3 + (int)(g->t * 6)) & 3] : HEX(0x6d7796)) : j < 1 ? HEX(0xc4cde4) : HEX(0x59627e));
    else if (dome < 1 && j < 0) sky_put(g, x + i, y + j, i == -1 && j == -3 ? HEX(0xffffff) : HEX(0x58d6ff));
  }
}

void life_sky(const Glass *g, const Wx *w, gboolean lively) {
  const float *v = w->v;
  float clear = ss(.35f, .85f, g->night) * (1 - ss(.45f, .85f, v[WX_COVER])) * (1 - v[WX_FOG]);
  if (clear > .05f) { shine(g, clear); meteors(g, clear); }
  if (!lively || v[WX_COVER] > .78f || v[WX_RAIN] > .05f || v[WX_FOG] > .3f || v[WX_STORM] > 0 || v[WX_SNOW] > .7f) return;
  enum { SLOT = 41 };
  int n = (int)(g->t / SLOT), q = chance(n, 1071) * 100;
  float a = g->t - n * (double)SLOT;
  if (g->night > .7f) { if (q < 38) plane(g, a, n, TRUE); else if (q < 50 && !g->spook) saucer(g, a, n); else if (q < 78) { float x = a * 5; sky_mix(g, g->x + x, g->y + g->h * .4f - x * .16f, (Rgb){1, 1, 1}, .9f); }  }
  else if (g->night < .3f) { if (q < 30) plane(g, a, n, FALSE); else if (q < 62 && fabsf(v[WX_WIND]) < .45f) balloon(g, a, n); else if (q < 78) bird_flock(g, a, n); else if (q < 90) paper(g, a, n); }
}

static void bird(const Glass *g, const Wx *w, double *scare) {
  enum { SLOT = 53 };
  int n = (int)(g->t / SLOT), dir = px_hash(n, 1101) & 1 ? 1 : -1;
  if (g->night > .35f || w->v[WX_RAIN] > .2f || w->v[WX_STORM] > 0 || w->v[WX_SNOW] > .8f || chance(n, 1103) < .3f) return;
  float a = g->t - n * (double)SLOT - 6, stay = 15 + 9 * chance(n, 1105), hop = 0;
  int sit = g->x + g->w * (chance(n, 1107) < .5f ? .20f + .1f * chance(n, 1109) : .60f + .14f * chance(n, 1109)), ground = g->y + g->h - 1 - lroundf(w->v[WX_CAPS] * 1.6f);
  if (*scare > g->t) *scare = 0;
  float fled = *scare > 0 && g->t - *scare < SLOT ? g->t - *scare : 99, gone = a - stay;
  if (a > 2.2f && a < stay && fled > SLOT - 1 && g->px >= 0 && abs(g->px - sit) < 15 && abs(g->py - ground) < 16) { *scare = g->t; fled = 0; }
  if (fled < SLOT - 1 && fled < 99) { if (a - fled < 2.2f || a - fled > stay) return; gone = fled; }
  if (a < 0 || gone > 3) return;
  float x = sit, y = ground, u;
  gboolean fly = FALSE;
  if (a < 2.2f) { u = 1 - a / 2.2f; x -= dir * u * 46; y -= u * u * g->h * .6f; fly = TRUE; }
  else if (gone > 0) { u = gone / 3; x += dir * u * u * 70 + dir * u * 8; y -= u * g->h * .85f; fly = TRUE; }
  else { int step = (int)((a - 2.2f) / 1.6f); x += (int)(px_hash(step, n) % 5) - 2; if (fmodf(a - 2.2f, 1.6f) < .25f) hop = 1; }
  gboolean winter = g->season == 0;
  const PxPal pal[] = {{'b', winter ? HEX(0x3a4152) : HEX(0x9a6a3e)}, {'r', winter ? HEX(0xff4a3d) : HEX(0xe2c79c)}, {'k', HEX(0x14161c)}, {'y', HEX(0xffb02e)}, {'w', HEX(0xe8edf7)}, {0}};
  static const char stand[] = "..kkk.\n.kkwky\n.brrr.\nbbrrr.\nb.rr..\n..y.y.", peck[] = "......\n......\nbb.kk.\n.bbkwk\n..rrry\n..y.y.", wing[2][48] = {"bb.kk.\n.bbkwy\n..rrr.\n......", "...kk.\n..bkwy\n.bbrr.\nbb...."};
  float l = .45f + .55f * g->lum;
  int look = gone <= 0 && a > 2.2f ? px_hash((int)((a - 2.2f) / 1.6f), n + 5) % 4 : 0;
  if (fly) art(g, air_put, x - 3, y - 5, wing[(int)(g->t * 12) & 1], pal, dir < 0, l);
  else art(g, air_put, x - 3, y - 5 - hop, look == 1 && fmodf(a, .6f) < .3f ? peck : stand, pal, look == 2 ? dir > 0 : dir < 0, l);
}

static void butterfly(const Glass *g) {
  enum { SLOT = 37 };
  int n = (int)(g->t / SLOT);
  float u = (g->t - n * (double)SLOT) / 17;
  if (u > 1 || chance(n, 1121) < .25f) return;
  float x = g->x - 6 + u * (g->w + 12) + sinf(u * 31) * 5, y = g->y + g->h * .62f + sinf(u * 17) * g->h * .13f + sinf(u * 70) * 2;
  guint32 c = px_brand[n & 3];
  gboolean open = (int)(g->t * 9) & 1;
  air_put(g, x, y, HEX(0x1a1c24)); air_put(g, x, y + 1, HEX(0x1a1c24));
  for (int s = -1; s < 2; s += 2) { air_put(g, x + s, y - 1, c); air_put(g, x + s, y + 1, c); if (open) { air_put(g, x + s * 2, y - 2, c); air_put(g, x + s * 2, y - 1, HEX(0xffffff)); air_put(g, x + s, y, c); air_put(g, x + s * 2, y + 1, c); } else air_put(g, x + s, y - 2, c); }
}

static void drifting(const Glass *g, const Wx *w) {
  static const guint32 c[2][3] = {{0xffc2dc, 0xffffff, 0xff9ec4}, {0xff9a2e, 0xe0562b, 0xffc800}};
  gboolean leaf = g->season == 3;
  float l = .4f + .6f * ss(0, .7f, g->lum);
  for (int k = 0; k < 3 + g->w / 34; k++) {
    float v = leaf ? 3.4f + chance(k, 1131) * 2 : 2.2f + chance(k, 1131) * 1.4f;
    double way = g->t * v + chance(k, 1133) * 500;
    int high = g->h + 8, turn = (int)(way / high);
    float y = way - (double)turn * high, x = chance(k, 1135 + turn) * (g->w + 30) - 15 + sinf(y * .16f + k) * 5 + w->v[WX_WIND] * y * .6f;
    Rgb q = dim(px_rgb(c[leaf][k % 3]), l);
    int pose = (int)(y * .5f + k) & 3;
    air_mix(g, g->x + x, g->y + y - 4, q, .95f);
    if (pose != 2) air_mix(g, g->x + x + (pose == 0 || pose == 1), g->y + y - 4 + (pose == 1 || pose == 3), q, .95f);
    if (leaf && pose == 1) air_mix(g, g->x + x + 1, g->y + y - 4, dim(q, .75f), .95f);
  }
}

static void fireflies(const Glass *g) {
  for (int k = 0; k < 4 + g->w / 40; k++) {
    float on = sinf(g->t * (.7f + .4f * chance(k, 1141)) + k * 2.1f);
    if (on < .1f) continue;
    int x = g->x + wrap(chance(k, 1143) * g->w + sinf(g->t * .31f + k) * 14 + sinf(g->t * .83f + k * 3) * 4, g->w), y = g->y + g->h * (.72f + .22f * chance(k, 1145)) + sinf(g->t * .6f + k * 1.7f) * 4;
    air_mix(g, x, y, px_rgb(0xe6ff6a), on);
    for (int i = 0; i < 4; i++) air_mix(g, x + (i == 0) - (i == 1), y + (i == 2) - (i == 3), px_rgb(0xb7f04a), on * .35f);
  }
}

void life_near(const Glass *g, const Wx *w, double *scare) {
  gboolean fine = w->v[WX_RAIN] < .05f && w->v[WX_STORM] < .1f && w->v[WX_FOG] < .5f && w->v[WX_SNOW] < .05f && w->v[WX_CAPS] < .5f;
  bird(g, w, scare);
  if (!fine) return;
  if ((g->season == 1 || g->season == 3) && fabsf(w->v[WX_WIND]) < .45f) drifting(g, w);
  if (g->season == 2 && g->night < .25f) butterfly(g);
  if (g->season == 2 && g->night > .7f) fireflies(g);
}

static void bat(const Glass *g, Put put, int x, int y, int f, int size) {
  static const char a[3][52] = {"#...#.#...#\n##.#####.##\n.#########.\n...#.#.#...", "....#.#....\n..#######..\n###########\n##.#.#.#.##", "....#.#....\n.#########.\n###.###.###\n#....#....#"};
  static const char s[2][20] = {"#.#.#\n.###.", ".#.#.\n#####"};
  const PxPal pal[] = {{'#', HEX(0x120a24)}, {0}};
  art(g, put, x, y, size ? a[f % 3] : s[f & 1], pal, FALSE, 1);
}

void spook_sky(const Glass *g, const Wx *w) {
  int f = (int)(g->t * 8);
  float dark = ss(.3f, .8f, g->night);
  if (dark > 0 && w->v[WX_COVER] < .85f) {
    float r = MIN(13, g->h * .17f), cx = g->x + g->w * .70f, cy = g->y + g->h * .36f;
    for (int j = -r * 2; j <= r * 2; j++) for (int i = -r * 2; i <= r * 2; i++) {
      float d = hypotf(i + .5f, j + .5f);
      gboolean spot = hypotf(i + r * .35f, j + r * .2f) < r * .26f || hypotf(i - r * .4f, j - r * .35f) < r * .2f || hypotf(i - r * .2f, j + r * .5f) < r * .15f;
      if (d < r) sky_mix(g, cx + i, cy + j, px_rgb(spot ? 0xe07a20 : d > r - 1.6f && i > 0 ? 0xf08a24 : 0xffa838), dark);
      else if (d < r * 2) sky_mix(g, cx + i, cy + j, px_rgb(0xff7a1f), dark * .30f * floorf((1 - (d - r) / r) * 5 + px_bayer(cx + i, cy + j)) / 5);
    }
    double q = fmod(g->t + 20, 38);
    if (q < 13 && wx_flyable(w)) {
      static const char witch[] = ".......#.......\n......##.......\n.....####......\n....######.....\n......##.......\n.....#####.....\n....######.....\n#..########....\n###############\n#...##.........";
      const PxPal pal[] = {{'#', HEX(0x0d0620)}, {0}};
      float u = q / 13;
      art(g, sky_put, g->x - 16 + u * (g->w + 32), cy - 5 - sinf(u * G_PI) * g->h * .08f + sinf(g->t * 3) * 1.2f, witch, pal, FALSE, 1);
    }
  }
  for (int k = 0; k < (wx_flyable(w) ? 3 + g->w / 50 : 0); k++) {
    double way = g->t * (9 + 5 * chance(k, 1201)) + chance(k, 1203) * 700;
    int span = g->w + 60, turn = (int)(way / span);
    float x = way - (double)turn * span - 20, y = g->h * (.10f + .42f * chance(k, 1205 + turn)) + sinf(g->t * 2.3f + k) * 4 + sinf(x * .07f) * 4;
    if (px_hash(k, turn) & 1) x = g->w - x;
    bat(g, sky_put, g->x + x, g->y + y, f / 2 + k, k % 3 == 0);
  }
}

void spook_near(const Glass *g) {
  float l = .55f + .45f * g->lum;
  int low = MAX(4, g->h / 7);
  for (int j = 0; j < low; j++) for (int i = 0; i < g->w; i++) {
    float wave = .5f + .28f * sinf((i + g->t * 4) * .075f + j * .2f) + .22f * sinf((i - g->t * 2.6f) * .041f - j * .13f), u = (float)(j + 1) / low;
    float k = floorf(wave * u * 5 + px_bayer(g->x + i, g->y + j)) / 5;
    if (k > 0) air_mix(g, g->x + i, g->y + g->h - low + j, px_rgb(0xb48cf0), k * (.30f + .25f * g->night));
  }
  double q = fmod(g->t + 9, 31);
  if (q < 11) {
    float u = q / 11, a = sinf(u * G_PI) * (.55f + .35f * g->night);
    int x = g->x + g->w * (.12f + .7f * u), y = g->y + g->h * .50f + sinf(g->t * 1.7f) * 4, f = (int)(g->t * 6);
    for (int j = -8; j < 10; j++) for (int i = -6; i < 7; i++) {
      float top = -8 + i * i * .16f;
      if (j < top || (j > 6 && ((i + 6 + f / 2) & 3) < j - 6)) continue;
      gboolean eye = (j > -4 && j < 0 && (abs(i - 1) == 2 || abs(i - 1) == 3)) || (j > 1 && j < 4 + (f & 1) && abs(i - 1) < 2);
      air_mix(g, x + i, y + j, eye ? px_rgb(0x1a1040) : px_rgb(i > 3 ? 0xb9c2f5 : 0xeef1ff), eye ? a : a * .92f);
    }
  }
  for (int side = 0; side < 2; side++) for (int j = 0; j < 17; j++) for (int i = 0; i < 17; i++) {
    float d = hypotf(i, j), ang = atan2f(j, i) / (G_PI / 2);
    if (d > 16 || i + j == 0) continue;
    float spoke = fabsf(ang * 4 - roundf(ang * 4)) * d * .39f, ring = fmodf(d + .9f * sinf(ang * 4 * G_PI) * sinf(ang * 4 * G_PI), 4.6f);
    if (spoke < .42f || (ring < .9f && d > 3)) air_mix(g, side ? g->x + g->w - 1 - i : g->x + i, g->y + j, px_rgb(0xdfe4f5), (.62f - d * .02f) * l);
  }
  int len = g->h * (.26f + .18f * sinf(g->t * .5f)), x = g->x + g->w * .26f;
  for (int j = 0; j < len; j++) air_mix(g, x, g->y + j, px_rgb(0xdfe4f5), .5f);
  int leg = (int)(g->t * 4) & 1;
  for (int j = 0; j < 4; j++) for (int i = -1; i < 3; i++) if (!((j == 0 || j == 3) && (i == -1 || i == 2))) air_put(g, x + i, g->y + len + j, HEX(0x17101f));
  for (int k = 0; k < 3; k++) { air_put(g, x - 2, g->y + len + k + (k && leg), HEX(0x17101f)); air_put(g, x - 3, g->y + len + k + 1 - 2 * (k == 0), HEX(0x17101f)); air_put(g, x + 3, g->y + len + k + (k && !leg), HEX(0x17101f)); air_put(g, x + 4, g->y + len + k + 1 - 2 * (k == 0), HEX(0x17101f)); }
  air_put(g, x, g->y + len + 2, HEX(0xff2d3f)); air_put(g, x + 1, g->y + len + 2, HEX(0xff2d3f));
}

void spook_pumpkin(Px *p, int x, int y, int size, double t, float dark) {
  static const char big[] = "......gg.......\n.....gg........\n..oooOoooOoo...\n.ooooOooooOooo.\nooKoooOoooKoooo\nooKKoooOoKKoooO\noKKKooooKKKoooO\nooooooKoooooooO\noKoKoooooKoKooO\nooKKKKKKKKKoooO\n.ooKKoKKoKooOO.\n..OoooOoooOOO..";
  static const char small[] = "...g...\n.oOooO.\noKooKoO\noooooOO\noKKKKoO\n.oOoOO.";
  const char *a = size ? big : small;
  int h = size ? 12 : 6, f = (int)(t * 8);
  float lit = t < 0 ? 0 : .72f + .28f * ((px_hash(f / 2, x) & 3) / 3.f), body = 1 - .42f * dark;
  for (int i = 0, j = 0; *a; a++) {
    if (*a == '\n') { j++; i = 0; continue; }
    Rgb c = *a == 'g' ? dim(px_rgb(0x2f9a3c), body) : *a == 'o' ? dim(px_rgb(0xff8a1f), body) : *a == 'O' ? dim(px_rgb(0xd85e00), body) : px_mix(px_rgb(0x3a1400), px_rgb(j > h / 2 ? 0xfff0a0 : 0xffd23c), lit);
    if (*a != '.') px_set(p, x + i, y - h + 1 + j, px_pack(c));
    i++;
  }
}

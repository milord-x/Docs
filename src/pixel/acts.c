#include "acts.h"
#include <math.h>
#include <string.h>

typedef struct { Px *p; int x, y; gboolean flip; PxLight l; gpointer d; } On;
static void at(const On *o, int i, int j, guint32 c) { int X = o->flip ? o->x + PM_W - 1 - i : o->x + i, Y = o->y + j; px_set(o->p, X, Y, o->l ? o->l(c, X, Y, o->d) : c); }
static void glow(const On *o, int i, int j, guint32 c) { px_set(o->p, o->flip ? o->x + PM_W - 1 - i : o->x + i, o->y + j, c); }
static void haze(const On *o, int i, int j, guint32 c, float a) {
  int X = o->flip ? o->x + PM_W - 1 - i : o->x + i, Y = o->y + j;
  guint32 was = px_get(o->p, X, Y);
  if (was) px_set(o->p, X, Y, px_pack(px_mix(px_rgb(was), px_rgb(c), CLAMP(a, 0, 1)))); else if (a > .5f) px_set(o->p, X, Y, c);
}
static Rgb dim_(Rgb c, float k) { return (Rgb){c.r * k, c.g * k, c.b * k}; }
static void pic(const On *o, int i, int j, const char *art, const PxPal *pal) {
  for (int X = i; *art; art++) {
    if (*art == '\n') { j++; X = i; continue; }
    for (const PxPal *q = pal; q->ch; q++) if (q->ch == *art) at(o, X, j, q->c);
    X++;
  }
}
#define W HEX(0xffffff)
#define K HEX(0x15171c)
#define B HEX(0x1e90ff)
#define G HEX(0x00e05a)
#define Y HEX(0xffc800)
#define R HEX(0xff2d3f)
#define S HEX(0xb9c0cc)

static void px_sip(double a, int *x, int *y, gboolean *drinks) {
  double u = a < .5 ? 0 : a < 1.3 ? (a - .5) / .8 : a < 5.8 ? 1 : a < 6.6 ? 1 - (a - 5.8) / .8 : 0, s = a > 1.3 && a < 5.8 ? fmod(a - 1.3, 1.5) : 9;
  *drinks = s > .4 && s < 1.1;
  *x = lround(-11 + 3 * u + (*drinks ? 2 : 0)); *y = lround(11 - 4 * u - (*drinks ? 2 : 0));
}

static const gint8 heart_way[20][2] = {{-10, 6}, {-11, 5}, {-12, 4}, {-13, 3}, {-14, 2}, {-14, 1}, {-13, 0}, {-12, 0}, {-11, 1}, {-10, 2}, {-9, 1}, {-8, 0}, {-7, 0}, {-6, 1}, {-6, 2}, {-7, 3}, {-8, 4}, {-9, 5}, {-10, 5}, {-10, 4}};
static void px_pencil(double a, int *i, int *j) { int n = CLAMP((int)(a * 4.5), 0, 19); *i = a < 4.8 ? heart_way[n][0] : -8; *j = a < 4.8 ? heart_way[n][1] : 7; }

double px_act_time(PxAct act) {
  switch (act) {
  case ACT_WAVE: return 1.6;
  case ACT_IDEA: return 5.4;
  case ACT_STRETCH: return 5.6;
  case ACT_GAZE: return 7;
  case ACT_FLOAT: return 6.6;
  case ACT_PLANE: return 6;
  case ACT_WATER: return 6.2;
  case ACT_TOY: return 4.2;
  case ACT_DUST: case ACT_WIPE: return 5.6;
  case ACT_SIP: return 8.2;
  case ACT_PET: return 8.4;
  case ACT_YARN: return YARN_ROUND * 4 + .4;
  case ACT_FEED: return 7;
  case ACT_TOWER: return 8;
  case ACT_PAINT: return 9;
  case ACT_READ: case ACT_TYPE: return 9.5;
  case ACT_PHOTO: return 5.4;
  case ACT_MAGIC: return 6.4;
  default: return 7.4;
  }
}

#define HAND(k, i, j) (r.hand[k][0] = (i), r.hand[k][1] = (j))
static double tri(double v) { v -= floor(v); return v < .5 ? v * 2 : 2 - v * 2; }
static int mix(double a, double b, double u) { return lround(a + (b - a) * CLAMP(u, 0, 1)); }

PxRig px_act_rig(PxAct act, double a, double t, int lx, int ly) {
  static const guint8 pose[ACT_N] = {
    [ACT_WAVE] = PM_WAVE, [ACT_DANCE] = PM_DANCE, [ACT_SIT] = PM_SIT, [ACT_COFFEE] = PM_HOLD, [ACT_DRAW] = PM_HOLD, [ACT_BUBBLES] = PM_HOLD, [ACT_SCOPE] = PM_HOLD, [ACT_UMBRELLA] = PM_HOLD,
    [ACT_SPARKLER] = PM_HOLD, [ACT_SNOWMAN] = PM_HOLD, [ACT_CANDY] = PM_HOLD, [ACT_WATER] = PM_HOLD, [ACT_TOY] = PM_HOLD, [ACT_DUST] = PM_HOLD, [ACT_WIPE] = PM_HOLD, [ACT_SIP] = PM_HOLD,
    [ACT_PET] = PM_HOLD, [ACT_YARN] = PM_HOLD, [ACT_FEED] = PM_HOLD, [ACT_PAINT] = PM_HOLD, [ACT_TOWER] = PM_HOLD, [ACT_YOYO] = PM_HOLD, [ACT_SWEEP] = PM_HOLD, [ACT_TYPE] = PM_FLOOR};
  PxPose q = pose[act];
  if (act == ACT_IDEA) q = a < 2.6 ? PM_THINK : PM_JOY;
  if (act == ACT_PLANE) q = a < 1 ? PM_HOLD : a < 4.6 ? PM_WAVE : PM_JOY;
  if (act == ACT_FLOAT) q = a > .6 && a < 6 ? PM_WAVE : PM_STAND;
  if (act == ACT_GHOST) q = a < 5.6 ? PM_STAND : PM_JOY;
  PxRig r = px_rig(q, q == PM_JOY ? a : t, lx, ly);
  int f = (int)(a * 8);
  switch (act) {
  case ACT_READ: r.up = 0; r.lx = (int)(a * 2) % 3 - 1; r.ly = 1; HAND(0, -1, 11); HAND(1, 11, 11); break;
  case ACT_JUGGLE: r.up = 0; r.ly = -1; r.lx = (int)(a * 3.4) % 2 ? 1 : -1; r.lips = PL_SMILE; HAND(0, -3, 8 - (f & 1)); HAND(1, 13, 7 + (f & 1)); break;
  case ACT_DRAW: { int i, j; px_pencil(a, &i, &j); r.up = 0; r.lx = -1; r.ly = j < 3 ? -1 : 0; r.lips = a > 4.8 ? PL_LAUGH : PL_DOT; HAND(0, MIN(i + 5, -2), j + 2); break; }
  case ACT_BUBBLES: case ACT_SNOWMAN: case ACT_CANDY: case ACT_SPARKLER: r.lx = -1; r.ly = 0; if (act == ACT_BUBBLES) { r.lips = fmod(a, 1.4) < .9 ? PL_O : PL_SMILE; } break;
  case ACT_SCOPE: r.up = 0; r.lx = -1; r.ly = -1; HAND(0, -4, 6); break;
  case ACT_PLANE: r.lx = -1; r.ly = -1; break;
  case ACT_UMBRELLA: r.up = 0; r.turn = 0; r.ly = -1; r.lx = -1; r.lips = PL_SMILE; HAND(0, -2, 7); break;
  case ACT_FLOAT: r.ly = a < 3 ? -1 : 1; r.lips = PL_SMILE; HAND(0, -3, 5 - r.up); for (int k = 0; k < 2; k++) r.foot[k][1] = 0; break;
  case ACT_SIT: r.lx = (int)(a / 1.4) % 3 - 1; r.ly = 0; break;
  case ACT_LENS: HAND(0, -2, 9 - r.up); break;
  case ACT_STRETCH:
    r.up = a > 3 && a < 4.6 ? (f & 1) : 0;
    if (a < 3) { double u = sin(CLAMP(a / 3, 0, 1) * G_PI); r.eye = PE_SHUT; r.lips = u > .35 ? PL_O : PL_DOT; HAND(0, -2 - (u > .5), mix(10, 2, u * 1.3)); HAND(1, 12 + (u > .5), mix(10, 2, u * 1.3)); if (u > .8) r.up = 1; }
    else if (a < 4.6) { r.lean = f & 1 ? 1 : -1; r.eye = PE_TIGHT; }
    else r.lips = PL_SMILE;
    break;
  case ACT_GAZE: {
    r.back = TRUE; r.up = 0;
    if (a > 4.2 && a < 6) HAND(1, 13 + (f & 1), 2 + (f & 1)); else HAND(1, 8, 10);
    HAND(0, 2, 10);
    r.lean = a > 2 && a < 3.6 ? -1 : 0;
    break;
  }
  case ACT_SWEEP: { double s = tri(a * .9); r.up = 0; r.lean = s > .6 ? -1 : 0; r.ly = 1; r.lips = PL_SMILE; HAND(0, mix(-2, -5, s), 8); HAND(1, mix(1, -2, s), 11); break; }
  case ACT_ROPE: {
    double q_ = fmod(a * 1.7, 1); int up = q_ > .32 && q_ < .72 ? 2 + (q_ > .42 && q_ < .62) : 0;
    r.up = up ? up : -1; r.eye = PE_HAPPY; r.lips = PL_LAUGH; r.foot[0][1] = r.foot[1][1] = MAX(0, up);
    HAND(0, -3, 9 - up + (q_ < .5)); HAND(1, 13, 9 - up + (q_ < .5));
    break;
  }
  case ACT_YOYO: { double u = tri(a * .8); r.up = 0; r.ly = u > .4; r.lx = -1; r.lips = PL_SMILE; HAND(0, -4, u < .15 ? 6 : 7); break; }
  case ACT_DOMBRA:
    r.up = (f & 3) == 0 ? -1 : 0; r.eye = (int)(a / 2.2) & 1 ? PE_HAPPY : PE_OPEN; r.lx = -1; r.ly = 0; r.lips = (int)(a / 1.5) & 1 ? PL_LAUGH : PL_SMILE;
    r.lean = (f / 6) & 1 ? -1 : 0; HAND(0, -3, 5 + ((f / 3) & 1)); HAND(1, 6, 10 + (f & 1)); break;
  case ACT_GUITAR: r.up = (f & 3) == 0 ? -1 : 0; r.eye = PE_HAPPY; r.lips = PL_SMILE; r.lean = (f / 4) & 1 ? 1 : 0; HAND(0, -2, 8); HAND(1, 6, 10 + (f & 1)); break;
  case ACT_TOWER: {
    int n = MIN(4, (int)(a / 1.1)); double u = fmod(a / 1.1, 1);
    r.up = 0; r.lx = -1;
    if (a < 5.5) { int top = 15 - n * 3; HAND(0, u < .4 ? -3 : -5, u < .4 ? 13 - (int)(u * 8) : MAX(1, top - 1)); r.ly = u < .4 ? 1 : 0; if (n > 2 && u >= .4) { r.up = 1; HAND(0, -5, MAX(0, top - 1)); } r.lips = PL_SMILE; }
    else if (a < 6.6) { r = px_rig(PM_SCARED, t, 0, 0); } else { r.up = 0; r.turn = 0; r.eye = PE_HAPPY; r.lips = PL_LAUGH; HAND(0, -2, 10); }
    break;
  }
  case ACT_BALL: { double u = fmod(a * 1.25, 1); r.up = u < .12 ? 1 : u > .9 ? -1 : 0; r.ly = -1; r.lx = 0; r.lips = PL_O; HAND(0, -3, 9); HAND(1, 13, 9); break; }
  case ACT_LIFT: {
    double u = fmod(a, 2.4); int high = u < .8 ? mix(12, 5, u / .8) : u < 1.1 ? 5 : u < 1.5 ? -3 : u < 2 ? -3 : mix(-3, 12, (u - 2) / .4);
    r.up = u < .8 ? -1 : u < 1.5 ? 0 : 0; if (u > 1.1 && u < 2 && f & 1) r.lean = 1;
    r.eye = u > .5 && u < 1.1 ? PE_TIGHT : u > 1.1 && u < 2 ? PE_HAPPY : PE_OPEN; r.lips = u > 1.1 && u < 2 ? PL_LAUGH : PL_WAVY;
    HAND(0, -2, high); HAND(1, 12, high);
    break;
  }
  case ACT_TYPE: r.ly = 1; r.lx = 1; HAND(0, 9, 12 + (f & 1)); HAND(1, 12, 13 - (f & 1)); r.lips = f % 24 < 12 ? PL_DOT : PL_SMILE; break;
  case ACT_PHOTO: r.up = a > 1.6 && a < 2 ? 1 : 0; HAND(0, 1, 7); HAND(1, 9, 7); r.lips = a > 2.4 ? PL_LAUGH : PL_DOT; if (a > 2.4) { HAND(0, -3, 8); HAND(1, 12, 10); r.lx = -1; } break;
  case ACT_PAINT: { double s = tri(a * 1.3); r.up = 0; r.lx = -1; r.lips = PL_SMILE; HAND(0, -5 - (f / 3 & 1), mix(4, 9, s)); if (a > 7.6) { r.turn = 0; r.eye = PE_HAPPY; r.lips = PL_LAUGH; HAND(0, -3, 8); } break; }
  case ACT_MAGIC: r.up = 0; r.lx = -1; r.ly = 1; r.lips = PL_SMILE; HAND(0, -4, a < 1.8 ? 8 - (f & 1) * 2 : 9); if (a > 3) { r.eye = PE_HAPPY; r.lips = PL_LAUGH; HAND(1, 13, 4); } break;
  case ACT_WATER: { double u = CLAMP((a - .3) / .6, 0, 1); r.up = 0; r.lx = -1; r.ly = 0; r.lips = a > 5 ? PL_LAUGH : PL_SMILE; HAND(0, -4, mix(11, 5, u)); if (a > 5) { HAND(0, -3, 10); r.eye = PE_HAPPY; } break; }
  case ACT_TOY: r.lx = -1; r.ly = a < 2 ? -1 : 0; r.up = a > .7 && a < 2.2 ? 2 : 0; r.foot[0][1] = r.foot[1][1] = 0; HAND(0, a < .7 ? -3 : a < 2.2 ? -6 : -2, a < .7 ? 9 : a < 2.2 ? 3 : 10); if (a > 2.4) { r.turn = 0; r.eye = PE_HAPPY; r.lips = PL_LAUGH; } break;
  case ACT_DUST: { double s = tri(a * 1.6); r.up = 1; r.ly = -1; r.lx = -1; HAND(0, -3 - (s > .5), 5); r.lips = fmod(a, 3) > 2.5 ? PL_O : PL_SMILE; break; }
  case ACT_WIPE: { double s = a * 2.2; r.up = 0; r.lx = -1; HAND(0, -6 + lround(cos(s) * 2), 5 + lround(sin(s * .7) * 4)); r.lips = PL_SMILE; break; }
  case ACT_SIP: {
    int hx, hy; gboolean drinks; px_sip(a, &hx, &hy, &drinks);
    r.up = hy > 10 ? -1 : 0; r.ly = hy > 8 ? 1 : 0; r.lx = -1; r.eye = drinks ? PE_SHUT : a > 6.8 ? PE_HAPPY : r.eye; r.lips = drinks ? PL_NONE : a > 6.8 ? PL_LAUGH : PL_SMILE;
    HAND(0, hx + 6, hy + 3);
    if (a > 7.2) HAND(0, -2, 10);
    break;
  }
  case ACT_PET: { double s = tri(a * .62); r.up = -1; r.lean = -1; r.lx = -1; r.ly = 1; r.eye = fmod(a, 4) > 2.6 ? PE_HAPPY : PE_OPEN; r.lips = PL_SMILE; HAND(0, mix(-5, -8, s), 9); if (a < .35) HAND(0, -4, 8); break; }
  case ACT_YARN: { double u = fmod(a, YARN_ROUND) / YARN_ROUND; gboolean mine = u < .14 || u > .86; r.up = mine ? -1 : 0; r.lx = -1; r.ly = 1; r.lips = mine ? PL_SMILE : PL_LAUGH; HAND(0, mine ? -4 : -3, mine ? 13 : 9); break; }
  case ACT_FEED: { r.lx = -1; r.ly = 1; r.lips = PL_SMILE; r.up = a > .9 && a < 1.8 ? -2 : 0; HAND(0, a < .9 ? -3 : -4, a < .9 ? 7 : a < 1.8 ? 14 : 10); if (a > 3) { r.eye = fmod(a, 2) > 1 ? PE_HAPPY : PE_OPEN; } break; }
  default: break;
  }
  return r;
}
#undef HAND

int px_act_lift(PxAct act, double a) {
  if (act == ACT_FLOAT) { double u = CLAMP(a / 6.6, 0, 1); return lround(sin(u * G_PI) * 9 + (u > .2 && u < .8 ? sin(a * 2.4) : 0)); }
  if (act == ACT_GHOST) return a > 1 && a < 5.4 ? 1 + lround(sin(a * 3)) : 0;
  return 0;
}

static void note(const On *o, int i, int j, guint32 c) { at(o, i + 2, j, c); for (int k = 0; k < 4; k++) at(o, i + 1, j + k, c); at(o, i, j + 3, c); at(o, i, j + 4, c); at(o, i + 1, j + 4, c); }

void px_act(Px *p, int x, int y, PxAct act, double a, const PxRig *r, gboolean flip, PxLight light, gpointer data) {
  On o = {p, x, y, flip, light, data};
  int f = (int)(a * 8), bob = -r->up;
  switch (act) {
  case ACT_IDEA:
    if (a < 2.6) for (int k = 0; k < MIN((int)(a * 2.4), 3); k++) for (int i = 0; i <= (k == 2); i++) at(&o, -3 - k * 2 - i, 2 - k * 2, W);
    else {
      static const char bulb[] = ".yyy.\nyywyy\nywwyy\nyyyyy\n.yyy.\n.sss.\n..s..";
      const PxPal pal[] = {{'y', Y}, {'w', W}, {'s', S}, {0}};
      int up = a < 2.9 ? 1 : 0;
      pic(&o, 3, -9 - 3 * (a < 3.4) + up, bulb, pal);
      if (f % 4 < 2) { static const int ray[6][2] = {{0, -8}, {10, -8}, {1, -12}, {9, -12}, {-1, -5}, {11, -5}}; for (int i = 0; i < 6; i++) glow(&o, ray[i][0], ray[i][1], HEX(0xffe68a)); }
    }
    break;
  case ACT_COFFEE: {
    gboolean sip = fmod(a, 3) > 1.7;
    int i = sip ? -5 : -9, j = (sip ? 5 : 6) + bob;
    static const char mug[] = "wwwwws\nwwwwws\nrrrrrd\nwwwwws\nwwwwws\n.ssss.";
    const PxPal pal[] = {{'w', W}, {'r', R}, {'d', HEX(0xc4102a)}, {'s', S}, {0}};
    pic(&o, i, j, mug, pal);
    at(&o, i - 1, j + 1, W); at(&o, i - 2, j + 2, W); at(&o, i - 2, j + 3, W); at(&o, i - 1, j + 4, W);
    for (int k = 0; k < 3; k++) { double q = fmod(a * .8 + k / 3., 1); haze(&o, i + 2 + lround(sin(q * 5 + k) * 1.3), j - 1 - q * 6, W, (1 - q) * .8); }
    break;
  }
  case ACT_READ: {
    for (int j = 0; j < 6; j++) for (int i = -2; i < 13; i++) at(&o, i, 10 + j + bob - (abs(i - 5) < 3 ? 0 : 1), j == 5 || i == -2 || i == 12 ? B : i == 5 ? S : j % 2 == 1 && i != 4 && i != 6 && i != -1 && i != 11 ? S : W);
    int turn = f % 22;
    if (turn < 6) for (int j = 0; j < 5; j++) at(&o, 10 - turn * 2, 9 + j + bob - (turn > 1 && turn < 5), W), at(&o, 9 - turn * 2, 9 + j + bob - (turn > 1 && turn < 5), S);
    break;
  }
  case ACT_JUGGLE:
    for (int k = 0; k < 4; k++) {
      double q = fmod(a * .85 + k * .25, 1);
      int X, Z;
      if (q < .78) { double u = q / .78; X = lround(-3 + 16 * u); Z = lround(6 - 4 * 14 * u * (1 - u)); } else { double u = (q - .78) / .22; X = lround(13 - 16 * u); Z = 11; }
      for (int j = 0; j < 2; j++) for (int i = 0; i < 2; i++) at(&o, X + i, Z + j, px_brand[k]);
    }
    break;
  case ACT_DRAW: {
    int n = CLAMP((int)(a * 4.5), 0, 19), i, j;
    for (int k = 0; k <= n; k++) at(&o, heart_way[k][0], heart_way[k][1], R);
    if (a > 4.8) for (int v = 1; v < 5; v++) for (int u = -13; u < -6; u++) if (abs(u + 10) <= 5 - v) at(&o, u, v, (u == -12 && v == 1) ? W : R);
    if (a > 4.8 && f % 4 < 2) { glow(&o, -16, 0, Y); glow(&o, -4, -1, Y); glow(&o, -10, -2, Y); }
    px_pencil(a, &i, &j);
    for (int k = 0; k < 5; k++) { at(&o, i + k, j + k / 2, k == 0 ? K : k == 4 ? HEX(0xff8fa8) : Y); if (k > 1) at(&o, i + k, j + k / 2 - 1, k == 4 ? HEX(0xff8fa8) : HEX(0xffe68a)); }
    break;
  }
  case ACT_PLANE: {
    static const char fold[] = "w......\nwww....\nswwwww.\n.sswwww\n...ss..";
    const PxPal pal[] = {{'w', W}, {'s', S}, {0}};
    double X = -8, Z = 5;
    if (a > 1) { double u = (a - 1) / 3.6; if (u > 1) break; X = -8 - 46 * sin(u * G_PI); Z = 4 - 13 * sin(u * G_PI * 2) * (u < .5 ? 1 : .5) - 4 * sin(u * G_PI); for (int k = 1; k < 5; k++) { double v = MAX(0, u - k * .022); haze(&o, -5 - 46 * sin(v * G_PI), 6 - 13 * sin(v * G_PI * 2) * (v < .5 ? 1 : .5) - 4 * sin(v * G_PI), W, .7 - k * .13); } }
    gboolean out = a < 2.8;
    On q = o;
    if (out) { q.flip = !o.flip; q.x = o.flip ? o.x - 1 : o.x + 1; X = PM_W - 1 - X - 6; }
    pic(&q, lround(X), lround(Z), fold, pal);
    break;
  }
  case ACT_BUBBLES:
    at(&o, -4, 7, G); at(&o, -5, 6, G); at(&o, -6, 5, G); at(&o, -5, 4, G); at(&o, -4, 5, G);
    for (int k = 0; k < 6; k++) {
      double q = a * .24 + k / 6. - .1, u = q - floor(q);
      if (q < 0 || (int)q * 6 + k > 40) continue;
      int r = 1 + (k % 3 != 0), X = lround(-7 - u * 13 + sin(u * 9 + k) * 2), Z = lround(4 - u * 20);
      if (u > .94) { glow(&o, X - 2, Z, W); glow(&o, X + 2, Z, W); glow(&o, X, Z - 2, W); glow(&o, X, Z + 2, W); continue; }
      if (r == 1) { at(&o, X, Z, HEX(0x9fdcff)); at(&o, X + 1, Z, HEX(0xd9b3ff)); at(&o, X, Z + 1, HEX(0xa8ffd9)); at(&o, X + 1, Z + 1, HEX(0x9fdcff)); continue; }
      for (int i = -1; i < 2; i++) { at(&o, X + i, Z - 2, HEX(0x9fdcff)); at(&o, X + i, Z + 2, HEX(0xd9b3ff)); at(&o, X - 2, Z + i, HEX(0xa8ffd9)); at(&o, X + 2, Z + i, HEX(0x9fdcff)); }
      glow(&o, X - 1, Z - 1, W);
    }
    break;
  case ACT_STRETCH:
    break;
  case ACT_DANCE:
    for (int k = 0; k < 4; k++) { double q = fmod(a * .42 + k * .25, 1); if (q < .9) note(&o, (k & 1 ? 13 + k : -6 - k) + lround(sin(q * 7 + k) * 1.5), lround(3 - q * 15), px_brand[k]); }
    break;
  case ACT_SIT: break;
  case ACT_FLOAT: {
    int sway = lround(sin(a * 1.7) * 1.2);
    for (int j = 0; j < 7; j++) at(&o, -3 - (j < 3 ? sway : 0), 5 - j, S);
    for (int j = -4; j < 5; j++) for (int i = -3; i < 4; i++) if (i * i * 1.5 + j * j < 17) at(&o, -3 - sway + i, -5 + j, i == -1 && j == -2 ? W : i > 1 ? HEX(0xc4102a) : R);
    at(&o, -3 - sway, 0, HEX(0xc4102a));
    break;
  }
  case ACT_LENS: {
    int i0 = 3 + lround(sin(a * 1.1) * 1.5), j0 = 5 + bob;
    for (int j = -4; j < 5; j++) for (int i = -4; i < 5; i++) { float d = hypotf(i, j); if (d < 4.4f) at(&o, i0 + i, j0 + j, d > 3.3f ? Y : HEX(0xe2f3ff)); }
    int e = (int)(a * 1.3) % 3 - 1;
    for (int j = -1; j < 2; j++) for (int i = -1; i < 2; i++) at(&o, i0 + e + i, j0 + j, i == -1 && j == -1 ? W : K);
    for (int k = 0; k < 4; k++) at(&o, i0 - 4 - k, j0 + 3 + k, k ? HEX(0x9a5a1c) : Y);
    break;
  }
  case ACT_SCOPE:
    for (int k = 0; k < 10; k++) for (int j = 0; j < (k > 5 ? 3 : 2); j++) at(&o, -2 - k, 5 - k / 2 + j, k == 5 || k == 9 ? Y : j ? S : W);
    for (int k = 0; k < 12; k++) { at(&o, -6 - k / 3, 5 + k, S); at(&o, -6 + k / 3, 5 + k, S); }
    if (f % 12 < 2) glow(&o, -13, -1, W);
    break;
  case ACT_UMBRELLA: {
    static const int half[6] = {2, 5, 7, 9, 10, 10};
    double open = CLAMP(a * 3, .25, 1);
    for (int j = 0; j < 6; j++) { int h = half[j] * open; for (int i = -h; i <= h; i++) { if (j == 5 && (i + 20) % 5 == 2) continue; at(&o, -1 + i, -9 + j, px_brand[((i + 12) / 5) & 3]); } }
    at(&o, -1, -10, W);
    for (int j = -3; j < 9; j++) at(&o, -1, j, S);
    at(&o, -1, 7, W); at(&o, -2, 7, W);
    for (int k = 0; k < 4; k++) { double q = fmod(a * 1.6 + k * .27, 1); glow(&o, k & 1 ? -13 + k : 11 + k, -3 + q * 17, HEX(0x8fc8ff)); }
    break;
  }
  case ACT_SCARF: {
    for (int i = 0; i < 11; i++) { at(&o, i, 9 + bob, R); at(&o, i, 10 + bob, i % 3 == 1 ? W : R); }
    int s = f % 6 < 3;
    for (int k = 0; k < 4; k++) { at(&o, -1 - k, 10 + bob + (k + s) / 2, k == 3 ? W : R); at(&o, -1 - k, 11 + bob + (k + s) / 2, k == 3 ? W : HEX(0xc4102a)); }
    double q = fmod(a, 2.2) / 2.2;
    for (int k = 0; k < 5; k++) haze(&o, -3 - q * 7 - k % 3, 7 - q * 4 + k / 2, W, (1 - q) * .75);
    break;
  }
  case ACT_SHADES: {
    double in = CLAMP(a * 2.2, 0, 1);
    int j = lround(-6 + 11 * in) + bob;
    for (int i = 1; i < 10; i++) at(&o, i, j, K);
    for (int k = 0; k < 2; k++) for (int i = 0; i < 3; i++) { at(&o, 2 + k * 4 + i, j + 1, K); if (i < 2 + k) at(&o, 2 + k * 4 + i, j + 2, K); }
    if (f / 2 % 14 < 7 && f / 2 % 14 != 3) at(&o, 2 + f / 2 % 14, j + 1, HEX(0x7fd0ff));
    if (a > .9 && a < 1.5) { glow(&o, 10, 4, W); glow(&o, 11, 3, W); glow(&o, 10, 2, W); glow(&o, 9, 3, W); }
    static const char juice[] = "....b\n...b.\nooooo\noyooo\n.ooo.\n..s..\n.sss.";
    const PxPal pal[] = {{'b', B}, {'o', HEX(0xff8a1f)}, {'y', Y}, {'s', W}, {0}};
    pic(&o, -8, 10, juice, pal);
    break;
  }
  case ACT_SNOWMAN: {
    static const int r[3] = {4, 3, 2}, cy[3] = {13, 7, 3};
    for (int n = 0; n < MIN(3, 1 + (int)(a / 1.3)); n++) { double g = CLAMP((a - n * 1.3) / .9, .3, 1); for (int j = -4; j < 5; j++) for (int i = -4; i < 5; i++) if (hypot(i, j) < r[n] * g + .4) at(&o, -10 + i, cy[n] + j, i > r[n] / 2 ? HEX(0xc3d6f2) : W); }
    if (a > 3.9) { at(&o, -11, 2, K); at(&o, -9, 2, K); at(&o, -10, 3, HEX(0xff8a1f)); at(&o, -11, 3, HEX(0xff8a1f)); at(&o, -10, 7, K); at(&o, -10, 12, K); }
    if (a > 4.6) { for (int i = -12; i < -7; i++) at(&o, i, 0, K); for (int i = -11; i < -8; i++) { at(&o, i, -1, R); at(&o, i, -2, K); } for (int k = 0; k < 4; k++) { at(&o, -14 - k / 2, 7 - k, HEX(0x9a5a1c)); } }
    break;
  }
  case ACT_SPARKLER: {
    for (int k = 0; k < 7; k++) at(&o, -4 - k / 3, 7 - k, S);
    int cx = -6, cy = MIN(6, (int)(a * .8));
    for (int k = 0; k < 14; k++) { guint32 h = px_hash(k, f); double g = h % 628 / 100., d = 1 + (h >> 10 & 7) * .75; glow(&o, cx + lround(cos(g) * d), cy + lround(sin(g) * d * .9), h >> 14 & 1 ? HEX(0xfff2b0) : h >> 15 & 1 ? Y : W); }
    glow(&o, cx, cy, W);
    break;
  }
  case ACT_GHOST: {
    if (a > 5.6) { for (int k = 0; k < 7; k++) { double q = (a - 5.6) * 1.1; haze(&o, 5 + (k - 3) * (2 + q * 4), 4 - q * 9 + abs(k - 3), HEX(0xe8ecff), 1 - q); } break; }
    int drop = a < .5 ? -8 + (int)(a * 16) : 0;
    for (int j = -3; j < 17; j++) for (int i = -2; i < 13; i++) {
      float u = (i - 5) / 7.f, top = -3 + u * u * 7;
      if (j < top || (j > 14 && ((i + f / 3) & 3) < (j - 14))) continue;
      at(&o, i, j + drop, i > 10 || (j > 8 && (i + 2) % 6 == 5) ? HEX(0xc9cff2) : HEX(0xf4f6ff));
    }
    for (int k = 0; k < 2; k++) for (int j = 0; j < 4; j++) for (int i = 0; i < 2; i++) at(&o, 2 + k * 5 + i, 3 + j + drop, K);
    if (f % 12 < 6) for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) at(&o, 4 + i, 9 + j + drop, K);
    break;
  }
  case ACT_CANDY: {
    static const char pot[] = "..sss..\n.s...s.\noOooOoo\noKoOKoo\noOoooOo\noKKKKoo\n.oOoOo.";
    const PxPal pal[] = {{'s', S}, {'o', HEX(0xff8a1f)}, {'O', HEX(0xe86a00)}, {'K', HEX(0x3a1400)}, {0}};
    pic(&o, -10, 7 + bob, pot, pal);
    for (int k = 0; k < 4; k++) { double u = 1 - fmod(a * .55 + k * .25, 1); int X = lround(4 - 11 * u), Z = lround(8 - 4 * 13 * u * (1 - u)); if (u > .07) { at(&o, X, Z, px_brand[k]); at(&o, X + 1, Z, px_brand[k]); at(&o, X - 1, Z - 1, W); at(&o, X + 2, Z + 1, W); } }
    break;
  }
  case ACT_SWEEP: {
    double s = tri(a * .9); int hx = r->hand[0][0], gx = mix(-3, -11, s);
    for (int j = 0; j < 14; j++) at(&o, lround(r->hand[1][0] + (gx - r->hand[1][0]) * (j + 2) / 15.) , j + 1, j < 11 ? HEX(0xc98a4a) : Y);
    for (int i = -2; i < 3; i++) for (int j = 0; j < 3; j++) if (abs(i) <= j + 1) at(&o, gx + i, 14 + j, (i + j) & 1 ? Y : HEX(0xe0a000));
    (void)hx;
    for (int k = 0; k < 5; k++) { double q = fmod(a * 1.4 + k * .2, 1); if (s > .3) haze(&o, gx - 3 - k - q * 4, 16 - q * 5 + (k & 1), S, (1 - q) * .8); }
    break;
  }
  case ACT_ROPE: {
    double q = fmod(a * 1.7, 1) * 2 * G_PI;
    int x0 = r->hand[0][0], x1 = r->hand[1][0], y0 = r->hand[0][1];
    double deep = cos(q - G_PI) * 13;
    for (int i = x0; i <= x1; i++) { double u = (i - x0) / (double)(x1 - x0) * 2 - 1, k = sqrt(MAX(0, 1 - pow(fabs(u), 3))); int Z = lround(y0 + deep * k * (deep > 0 ? (16.5 - y0) / 13 : 1.25)); if (deep > 0 || Z < -1 - r->up) at(&o, i, MIN(Z, 16), R); }
    at(&o, x0, y0, Y); at(&o, x1, y0, Y);
    break;
  }
  case ACT_YOYO: {
    double u = tri(a * .8); int X = r->hand[0][0] - 1, Z = mix(r->hand[0][1] + 1, 14, u * (2 - u));
    for (int j = r->hand[0][1]; j < Z; j++) at(&o, X, j, S);
    static const char disc[2][16] = {".r.\nrwr\n.r.", ".b.\nbwb\n.b."};
    const PxPal pal[] = {{'r', R}, {'b', B}, {'w', W}, {0}};
    pic(&o, X - 1, Z - 1, disc[f & 1], pal);
    break;
  }
  case ACT_GUITAR: {
    int l = r->lean;
    static const char body[] = ".oo.oo..\noooooooo\noookkooo\noookkooo\noooooooo\n.oo.oo..";
    const PxPal pal[] = {{'o', HEX(0xff8a1f)}, {'k', HEX(0x4a2400)}, {0}};
    pic(&o, 3, 8 + bob, body, pal);
    for (int k = 0; k < 8; k++) { at(&o, 3 - k, 10 + bob - k / 3, HEX(0x8a4a14)); at(&o, 3 - k, 9 + bob - k / 3, HEX(0xb86a24)); }
    at(&o, -5, 7 + bob, W); at(&o, -5, 5 + bob, W);
    px_rig_arms(p, x, y, r, flip, light, data);
    for (int k = 0; k < 3; k++) { double q = fmod(a * .5 + k * .33, 1); if (q < .9) note(&o, 13 + k * 2 + l + lround(sin(q * 6 + k) * 1.5), lround(4 - q * 13), px_brand[k]); }
    break;
  }
  case ACT_DOMBRA: {
    static const char body[] = ".ll..\nlllld\nllglD\nlllDD\n.lDD.";
    const PxPal pal[] = {{'l', HEX(0xd9a066)}, {'d', HEX(0xb87a40)}, {'D', HEX(0xa86a34)}, {'g', HEX(0x3a2010)}, {0}};
    for (int k = 0; k < 11; k++) at(&o, 3 - k, 9 + bob - k * 5 / 10, k < 9 ? HEX(0x8a5a2c) : HEX(0x5a3418));
    at(&o, -8, 4 + bob, HEX(0xf0f0f0)); at(&o, -6, 3 + bob, HEX(0xf0f0f0));
    pic(&o, 3, 8 + bob, body, pal);
    px_rig_arms(p, x, y, r, flip, light, data);
    static const guint32 tone[3] = {HEX(0xffc800), HEX(0x1497e0), HEX(0xffffff)};
    for (int k = 0; k < 3; k++) { double q = fmod(a * .6 + k * .33, 1); if (q < .9) note(&o, 13 + k * 2 + lround(sin(q * 6 + k) * 1.5), lround(4 - q * 13), tone[k]); }
    break;
  }
  case ACT_TOWER: {
    int n = MIN(4, (int)(a / 1.1)); double u = fmod(a / 1.1, 1);
    if (a < 5.5) {
      double sway = n > 2 ? sin(a * 5) * .35 : 0;
      for (int k = 0; k < n + (u > .75 ? 1 : 0) && k < 5; k++) for (int j = 0; j < 3; j++) for (int i = 0; i < 4; i++) at(&o, -9 + i + lround(sway * k), 14 - k * 3 + j, i == 3 || j == 2 ? px_pack(dim_(px_rgb(k < 4 ? px_brand[k] : W), .7f)) : k < 4 ? px_brand[k] : W);
      if (u <= .75 && n < 5) for (int j = 0; j < 3; j++) for (int i = 0; i < 4; i++) at(&o, r->hand[0][0] - 4 + i, r->hand[0][1] - 1 + j, n < 4 ? px_brand[n] : W);
    } else for (int k = 0; k < 5; k++) {
      double q = a - 5.5, vx = (k - 2) * 5 - 2, X = -9 + vx * MIN(q, .8), Z = 14 - k * 3 - 6 * q + 34 * q * q;
      if (Z > 14) Z = 14;
      if (q > 1.9 && (f & 1)) continue;
      for (int j = 0; j < 3; j++) for (int i = 0; i < 4; i++) at(&o, lround(X) + i, lround(Z) + j, k < 4 ? px_brand[k] : W);
    }
    break;
  }
  case ACT_BALL: {
    double u = fmod(a * 1.25, 1); int Z = lround(-5 - r->up - 44 * u * (1 - u) * 1.1), X = 5 + lround(sin(a * 1.25 * G_PI) * .8);
    for (int j = -2; j < 3; j++) for (int i = -2; i < 3; i++) if (abs(i) + abs(j) < 4) at(&o, X + i, Z + j, ((i + (f & 1)) & 2) ? R : W);
    break;
  }
  case ACT_LIFT: {
    int h = r->hand[0][1];
    for (int i = -7; i < 18; i++) for (int j = -1; j < 2; j++) { guint32 c = i < -5 ? (j || i == -7 ? (i == -7 && j ? 0 : HEX(0xffe0a8)) : HEX(0xffe0a8)) : i > 15 ? HEX(0xff8fa8) : i > 13 ? S : j < 0 ? HEX(0xffdf6a) : j ? HEX(0xe0a000) : Y; if (i == -7 && !j) c = K; if (c) at(&o, i, h - 1 + j, c); }
    px_rig_arms(p, x, y, r, flip, light, data);
    if (r->eye == PE_TIGHT) for (int k = 0; k < 2; k++) { double q = fmod(a * 2 + k * .5, 1); at(&o, k ? 13 + q * 3 : -3 - q * 3, 2 - q * 2 + q * q * 5, HEX(0x8fc8ff)); }
    break;
  }
  case ACT_TYPE: {
    for (int i = 0; i < 7; i++) at(&o, 9 + i, 14, i < 6 ? S : HEX(0x8a93a5));
    for (int j = 0; j < 6; j++) { at(&o, 16 + j / 3, 13 - j, HEX(0x8a93a5)); at(&o, 15 + j / 3, 13 - j, f % 8 < 4 ? HEX(0xbfe2ff) : HEX(0x9fd2ff)); }
    if (f % 24 > 17) note(&o, 18, 2 - (f % 24 - 17) / 2, px_brand[f / 24 & 3]);
    px_rig_arms(p, x, y, r, flip, light, data);
    break;
  }
  case ACT_PHOTO:
    if (a < 2.4) {
      static const char cam[] = "..ss.....\nkkkkkkkrk\nkkkwwwkkk\nkkwbbbwkk\nkkwbbbwkk\nkkkwwwkkk";
      const PxPal pal[] = {{'k', HEX(0x2b2e38)}, {'s', S}, {'r', R}, {'w', W}, {'b', B}, {0}};
      pic(&o, 1, 3 + bob, cam, pal);
      px_rig_arms(p, x, y, r, flip, light, data);
      if (a > 1.6 && a < 1.9) for (int j = -7; j < 8; j++) for (int i = -7; i < 8; i++) { float d = hypotf(i, j); if (d < 7 && (abs(i) < 2 || abs(j) < 2 || abs(i) == abs(j))) haze(&o, 5 + i, 6 + j + bob, W, 1.1f - d / 9); }
    } else {
      int h = MIN(0, (int)((2.4 + .5 - a) * -8));
      for (int j = 0; j < 8; j++) for (int i = 0; i < 7; i++) at(&o, -9 + i, 4 + j + MAX(-2, h) / 2, j == 0 || j > 5 || i == 0 || i == 6 ? W : a < 3.4 ? HEX(0x5a6172) : HEX(0x3fa6ff));
      if (a > 3.4) { for (int i = 0; i < 2; i++) at(&o, -7 + i * 2, 6 + MAX(-2, h) / 2, W); for (int i = 0; i < 3; i++) at(&o, -7 + i, 8 + MAX(-2, h) / 2, W); }
    }
    break;
  case ACT_PAINT: {
    for (int j = 0; j < 16; j++) { at(&o, -13 + (15 - j) / 5, 1 + j, HEX(0x8a5a2c)); at(&o, -7 - (15 - j) / 7, 1 + j, HEX(0xb07a45)); }
    for (int j = 0; j < 10; j++) for (int i = 0; i < 9; i++) at(&o, -14 + i, 1 + j, j == 9 ? S : W);
    static const char art_[] = "bbbbbyy\nbbbbbyy\nbbgbbbb\nbgggbbr\nggggggr\nggggggg\nggggggg";
    const PxPal pal[] = {{'b', HEX(0x6db8ff)}, {'y', Y}, {'g', G}, {'r', R}, {0}};
    int n = MIN(49, (int)(a * 7)), k = 0;
    for (const char *c = art_; *c && k < n; c++) if (*c != '\n') { for (const PxPal *q = pal; q->ch; q++) if (q->ch == *c) at(&o, -13 + k % 7, 2 + k / 7, q->c); k++; }
    if (a < 7.6) { int i = r->hand[0][0], j = r->hand[0][1]; at(&o, i - 1, j, HEX(0x8a5a2c)); at(&o, i - 2, j, HEX(0x8a5a2c)); at(&o, i - 3, j, px_brand[f / 9 & 3]); px_rig_arms(p, x, y, r, flip, light, data); }
    break;
  }
  case ACT_MAGIC: {
    static const char hat_[] = ".kkkkk.\n.kkkkk.\n.krrrk.\n.kkkkk.\nkkkkkkk";
    const PxPal pal[] = {{'k', HEX(0x4a4e5c)}, {'r', R}, {0}};
    if (a > 2) { int up = MIN(7, (int)((a - 2) * 9)); static const char hare[] = ".w.w.\n.w.w.\n.w.w.\nwwwww\nwkwkw\nwwpww\n.www."; const PxPal hp[] = {{'w', W}, {'k', K}, {'p', HEX(0xff8fa8)}, {0}}; for (int j = 0, k = 0; hare[k]; k++) { static int i; if (!k) i = 0; if (hare[k] == '\n') { j++; i = 0; continue; } if (j < up) for (const PxPal *q = hp; q->ch; q++) if (q->ch == hare[k]) at(&o, -11 + i, 12 - up + j, q->c); i++; } }
    pic(&o, -12, 12, hat_, pal);
    int i = r->hand[0][0], j = r->hand[0][1];
    for (int k = 0; k < 4; k++) at(&o, i - 1 - k, j + k / 2, k == 3 ? W : HEX(0x6a6f80));
    if (a > 1.2 && a < 3.4) for (int k = 0; k < 8; k++) { double q = (a - 1.2) / 2.2, g = k * G_PI / 7; if ((f + k) & 1) glow(&o, -9 - cos(g) * (3 + q * 8), 10 - sin(g) * (3 + q * 9), px_brand[k & 3]); }
    break;
  }
  case ACT_WATER: {
    int i = r->hand[0][0], j = r->hand[0][1]; gboolean pours = a > 1 && a < 4.6;
    if (a > 5) break;
    static const char can[2][64] = {"....sss\ns..s...\n.s.bbbb\n..sbbbb\n...bbbb\n...bbbb", "...sss.\n..s...s\n..bbbb.\n.sbbbb.\ns.bbbb.\n..bbbb."};
    const PxPal pal[] = {{'b', B}, {'s', HEX(0x8fc8ff)}, {0}};
    pic(&o, i - 5, j - 1, can[pours], pal);
    if (pours) for (int k = 0; k < 7; k++) { double q = fmod(a * 1.5 + k / 7., 1); glow(&o, i - 6 - lround(q * 2) - (k % 3 == 2), j + 4 + lround(q * q * 6), k & 1 ? HEX(0x8fc8ff) : B); }
    px_rig_arms(p, x, y, r, flip, light, data);
    break;
  }
  case ACT_TOY:
    if (a < 2.2) { int i = r->hand[0][0] - 1, j = r->hand[0][1] + 1; at(&o, i, j - 1, Y); for (int v = 0; v < 3; v++) for (int u = -1; u < 2; u++) if (v != 2 || !u || 1) at(&o, i + u, j + v, u < 0 && !v ? W : R); }
    break;
  case ACT_DUST: {
    int i = r->hand[0][0], j = r->hand[0][1];
    for (int k = 1; k < 4; k++) at(&o, i - k, j - k, HEX(0x8a5a2c));
    for (int v = -2; v < 2; v++) for (int u = -2; u < 2; u++) at(&o, i - 5 + u, j - 4 + v, px_brand[(u + v + 8 + f) & 3]);
    for (int k = 0; k < 4; k++) { double q = fmod(a * .9 + k * .25, 1); haze(&o, i - 4 + (k - 2) * 2 - q * 2, j - 6 + q * 9, W, (1 - q) * .7); }
    break;
  }
  case ACT_WIPE: {
    int i = r->hand[0][0], j = r->hand[0][1];
    for (int v = -1; v < 2; v++) for (int u = -2; u < 1; u++) at(&o, i + u, j + v, (u + v) & 1 ? Y : HEX(0xffe68a));
    for (int k = 0; k < 3; k++) if ((f / 2 + k) % 5 == 0) { int X = -5 - k * 3, Z = 1 + k * 4; glow(&o, X, Z, W); glow(&o, X - 1, Z, HEX(0xbfe2ff)); glow(&o, X + 1, Z, HEX(0xbfe2ff)); glow(&o, X, Z - 1, HEX(0xbfe2ff)); glow(&o, X, Z + 1, HEX(0xbfe2ff)); }
    break;
  }
  case ACT_SIP: {
    int X, Z; gboolean drinks; px_sip(a, &X, &Z, &drinks);
    for (int j = 0; j < 6; j++) for (int i = 0; i < 6; i++) at(&o, X + i, Z + j, j == 2 ? R : i > 3 ? HEX(0xc2c2c2) : W);
    at(&o, X + 6, Z + 1, HEX(0xe0e0e0)); at(&o, X + 7, Z + 2, HEX(0xe0e0e0)); at(&o, X + 7, Z + 3, HEX(0xe0e0e0)); at(&o, X + 6, Z + 4, HEX(0xe0e0e0));
    for (int k = 0; k < 2; k++) { double q = fmod(a * .8 + k / 2., 1); haze(&o, X + 2 + lround(sin(q * 5 + k) * 1.3), Z - 1 - q * 6, W, (1 - q) * .8); }
    if (a < 7.2) px_rig_arms(p, x, y, r, flip, light, data);
    break;
  }
  case ACT_YARN: {
    double u = fmod(a, YARN_ROUND) / YARN_ROUND, v = u < .1 ? 0 : u < .45 ? (u - .1) / .35 : u < .6 ? 1 : u < .92 ? 1 - (u - .6) / .32 : 0;
    int X = mix(-5, -19, v), Z = 14 - lround(fabs(sin(v * G_PI * 2)) * 3);
    for (int j = -2; j < 3; j++) for (int i = -2; i < 3; i++) if (abs(i) + abs(j) < 4) at(&o, X + i, Z + j, ((i * 2 + j + (int)(v * 14)) % 4 + 4) % 4 == 1 ? HEX(0xff8fa8) : R);
    for (int k = 3; k < 3 + lround(v * 5); k++) at(&o, X + k, 16, R);
    break;
  }
  case ACT_FEED: {
    static const char fish[] = ".bbb..b\nbkbbbbb\nbbbbbbb\n.bbb..b"; const PxPal pal[] = {{'b', HEX(0x6db8ff)}, {'k', K}, {0}};
    int i = a < 1.8 ? r->hand[0][0] - 6 : -11, j = a < 1.8 ? MIN(13, r->hand[0][1] - 1) : 13;
    if (a < 2.6) pic(&o, i, j, fish, pal);
    else if (a < 5) { pic(&o, i, j, a < 3.6 ? "......b\n.bkbbbb\n.bbbbbb\n......b" : "......b\n.w.wbbb\n.wwwbbb\n......b", (const PxPal[]){{'b', HEX(0x6db8ff)}, {'k', K}, {'w', W}, {0}}); }
    else if (a < 6.2) pic(&o, i, j, "......w\n.w.w.ww\n.wwwwww\n......w", (const PxPal[]){{'w', W}, {0}});
    break;
  }
  default: break;
  }
}

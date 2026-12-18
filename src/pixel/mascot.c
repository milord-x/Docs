#include "px.h"
#include <math.h>

int px_hat;

static const guint32 white = HEX(0xffffff), shade = HEX(0xb9c0cc), line_ = HEX(0xaab2c0), ink = HEX(0x000000), over = HEX(0xc6cddb), cheek = HEX(0xff8fa8), red = HEX(0xff2d3f);

typedef struct { Px *p; int x, y, up, lean; gboolean flip; PxLight l; gpointer d; } To;

static void dot(const To *o, int i, int j, guint32 c) { int X = o->flip ? o->x + PM_W - 1 - i : o->x + i, Y = o->y + j; px_set(o->p, X, Y, o->l ? o->l(c, X, Y, o->d) : c); }
static int slant(const To *o, int j) { return j < 5 ? o->lean : j < 9 ? o->lean / 2 : 0; }
static void on(const To *o, int i, int j, guint32 c) { dot(o, i + slant(o, j), j - o->up, c); }

static gboolean paper(const To *o, int i, int j) {
  int q = j + o->up;
  i -= slant(o, q);
  return i >= 0 && i < 11 && q >= 0 && q < 14 && !(q < 3 && i > 7 + q);
}

static void limb(const To *o, int x0, int y0, int x1, int y1, guint32 c) {
  int n = MAX(abs(x1 - x0), abs(y1 - y0));
  for (int k = 0; k <= n; k++) {
    int i = n ? x0 + lround((double)(x1 - x0) * k / n) : x0, j = n ? y0 + lround((double)(y1 - y0) * k / n) : y0;
    dot(o, i, j, paper(o, i, j) ? over : c);
  }
}

static To to_of(Px *p, int x, int y, const PxRig *r, gboolean flip, PxLight l, gpointer d) { return (To){p, x, y, r->up, r->lean, flip, l, d}; }

static void arm(const To *o, const PxRig *r, int k) {
  if (r->hide[k]) return;
  int sx = k ? 11 : -1, sy = 8 - r->up, hx = r->hand[k][0], hy = r->hand[k][1];
  if (k ? hx < 11 : hx > -1) sx += k ? -1 : 1;
  limb(o, sx + (sy + r->up < 9 ? slant(o, 8) : 0), sy, hx, hy, r->side && !k ? HEX(0xe4e8f0) : white);
}

void px_rig_arms(Px *p, int x, int y, const PxRig *r, gboolean flip, PxLight l, gpointer d) {
  To o = to_of(p, x, y, r, flip, l, d);
  arm(&o, r, 0); arm(&o, r, 1);
}

static void hat(const To *o, const PxRig *r) {
  gboolean turned = r->turn > 0;
#define H(i, j, c) on(o, turned ? 10 - (i) : (i), (j), c)
  int sw = r->up > 0 || r->foot[0][1] || r->foot[1][1];
  if (px_hat == 2) {
    static const guint32 felt = HEX(0x7a35e8), fold = HEX(0x4f1ca8), band = HEX(0xff8a1f);
    for (int i = -2; i < 13; i++) H(i, 0, i > 9 ? fold : felt);
    for (int i = 2; i < 9; i++) H(i, -1, i == 5 ? HEX(0xffe14a) : band);
    for (int i = 3; i < 9; i++) H(i, -2, i > 6 ? fold : felt);
    for (int i = 4; i < 9; i++) H(i, -3, i > 6 ? fold : felt);
    for (int i = 6; i < 9; i++) H(i, -4, i > 7 ? fold : felt);
    H(8, -5 + sw, fold); H(9, -5 + sw, fold);
    return;
  }
  if (px_hat == 3) {
    static const char k[5][14] = {".....wws.....", "....wwwwws...", "...kwwwwwsk..", "..KKkwwwskKK.", ".KKKgKKKgKKK."};
    for (int j = 0; j < 5; j++) for (int i = 0; i < 13; i++) {
      char c = k[j][i];
      if (c != '.') H(i - 1, j - 4, c == 'w' ? white : c == 's' ? HEX(0xd5dae4) : c == 'k' ? HEX(0x4a5163) : c == 'K' ? HEX(0x262a35) : HEX(0xffc800));
    }
    return;
  }
  static const guint32 dark = HEX(0xc4102a), soft = HEX(0xd5dae4);
  for (int i = 0; i < 11; i++) H(i, 0, i == 10 ? soft : white);
  for (int i = 1; i < 10; i++) H(i, -1, i > 7 ? dark : red);
  for (int i = 2; i < 10; i++) H(i, -2, i > 7 ? dark : red);
  for (int i = 4; i < 10; i++) H(i, -3, i > 7 ? dark : red);
  H(10, -2 - sw, dark);
  H(11, -2 - sw, white); H(11, -1 - sw, white); H(12, -2 - sw, white); H(12, -1 - sw, soft);
#undef H
}

static void face(const To *o, const PxRig *r) {
  int ex = CLAMP(r->turn + r->lx, -2, 2), ey = CLAMP(r->ly, -1, 1), el = 3 + ex, er = 7 + ex, eh = 5 + ey, m = 5 + ex;
  switch (r->eye) {
  case PE_OPEN: for (int j = 0; j < 2; j++) { on(o, el, eh + j, ink); on(o, er, eh + j, ink); } break;
  case PE_WIDE: for (int j = 0; j < 3; j++) { on(o, el, 4 + j, ink); on(o, er, 4 + j, ink); } break;
  case PE_SHUT: for (int i = 0; i < 2; i++) { on(o, el - 1 + i, 6, ink); on(o, er + i, 6, ink); } break;
  case PE_HAPPY: for (int k = 0; k < 2; k++) { int c = k ? er : el; on(o, c - 1, 6, ink); on(o, c, 5, ink); on(o, c + 1, 6, ink); } break;
  case PE_TIGHT: on(o, el - 1, 5, ink); on(o, el, 6, ink); on(o, el - 1, 7, ink); on(o, er + 1, 5, ink); on(o, er, 6, ink); on(o, er + 1, 7, ink); break;
  case PE_CROSS: for (int k = 0; k < 2; k++) { int c = k ? er : el; on(o, c - 1, 4, ink); on(o, c + 1, 4, ink); on(o, c, 5, ink); on(o, c - 1, 6, ink); on(o, c + 1, 6, ink); } break;
  }
  switch (r->lips) {
  case PL_DOT: on(o, m, 8, ink); break;
  case PL_SMILE: on(o, m - 1, 8, ink); on(o, m, 9, ink); on(o, m + 1, 8, ink); break;
  case PL_LAUGH: for (int i = -1; i < 2; i++) on(o, m + i, 8, ink); on(o, m, 9, red); break;
  case PL_SAD: on(o, m - 1, 9, ink); on(o, m, 8, ink); on(o, m + 1, 9, ink); break;
  case PL_WAVY: on(o, m - 1, 9, ink); on(o, m, 8, ink); on(o, m + 1, 9, ink); on(o, m + 2, 8, ink); break;
  case PL_O: on(o, m, 8, ink); on(o, m, 9, ink); on(o, m + 1, 8, ink); on(o, m + 1, 9, ink); break;
  case PL_NONE: break;
  }
  if (!r->pale) { if (el - 2 >= 0) on(o, el - 2, 7, cheek); if (er + 2 < 11) on(o, er + 2, 7, cheek); }
}

void px_rig_draw(Px *p, int x, int y, const PxRig *r, gboolean flip, PxLight l, gpointer d) {
  To o = to_of(p, x, y, r, flip, l, d);
  int hip = 14 - r->up;
  for (int k = 0; k < 2; k++) {
    int hx = r->side ? 5 : k ? 7 : 3, toe = r->turn ? (r->turn > 0 ? 1 : -1) : k ? 1 : -1;
    if (r->seat == 1) { int s = k ? r->swing : -r->swing; for (int j = hip - 1; j < 20; j++) dot(&o, hx + (j > 17 ? s : 0), j, white); dot(&o, hx + s + toe, 19, white); }
    else if (r->seat == 2) { int at = r->turn >= 0 ? 10 : 0, w = r->turn >= 0 ? 1 : -1; for (int i = 0; i < 5; i++) dot(&o, at + w * (i + 1), 16 - k, k ? shade : white); dot(&o, at + w * (5 + k), 15 - k, k ? shade : white); dot(&o, at + w * (5 + k), 14 - k, k ? shade : white); }
    else { int fx = hx + r->foot[k][0], fy = 16 - r->foot[k][1]; guint32 far_ = r->side && !k ? shade : white; if (hip <= fy) limb(&o, hx, hip, fx, fy, far_); else dot(&o, fx, fy, far_); dot(&o, fx + toe, fy, far_); }
  }
  for (int j = 0; j < 14; j++) for (int i = 0; i < 11; i++) {
    int q = flip != (r->back != 0) ? 10 - i : i;
    if (j < 3 && q > 7 + j) continue;
    if ((i == 0 || i == 10) && j == 13) continue;
    if (q == 0 && !j) continue;
    on(&o, i, j, j < 4 && q > 7 && q <= MAX(10, 7 + j) ? shade : white);
  }
  if (!r->back) {
    int s = CLAMP(r->turn, -1, 1);
    for (int i = 2; i < 8; i++) on(&o, i + s, 10, line_);
    for (int i = 2; i < 6; i++) on(&o, i + s, 12, line_);
    face(&o, r);
  } else for (int i = 2; i < 9; i++) for (int j = 5; j < 12; j += 2) if (i < 8 - (j == 11) * 2) on(&o, i, j, HEX(0xe6eaf1));
  if (px_hat && y >= 4 - MIN(0, r->up)) hat(&o, r);
  arm(&o, r, 0); arm(&o, r, 1);
}

static void feet(PxRig *r, int ph) {
  static const int way[8] = {2, 1, 0, -1, -2, -1, 0, 1}, high[8] = {0, 0, 0, 0, 1, 2, 2, 1};
  for (int k = 0; k < 2; k++) { int q = (ph + k * 4) & 7; r->foot[k][0] = way[q]; r->foot[k][1] = high[q]; }
  static const int swing[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
  int s = swing[ph & 7];
  r->up = (ph & 3) >= 2;
  r->hand[0][0] = -2 + s; r->hand[0][1] = 11 - r->up - abs(s) / 2;
  r->hand[1][0] = 12 - s; r->hand[1][1] = 11 - r->up - abs(s) / 2;
}

PxRig px_rig(PxPose pose, double t, int lx, int ly) {
  PxRig r = {.lx = lx, .ly = ly, .hand = {{-2, 10}, {12, 10}}};
  int f = (int)floor(t * 8), blink = f % 37 == 0 || f % 37 == 3 || f % 37 == 4;
  gboolean calm = pose == PM_STAND || pose == PM_WAVE || pose == PM_THINK || pose == PM_HOLD;
  if (calm && f % 12 >= 6) r.up = -1;
  if (blink) r.eye = PE_SHUT;
#define HAND(k, i, j) (r.hand[k][0] = (i), r.hand[k][1] = (j) - r.up)
  HAND(0, -2, 10); HAND(1, 12, 10);
  switch (pose) {
  case PM_STAND: break;
  case PM_WALK: feet(&r, f & 7); r.turn = 1; r.side = TRUE; r.lips = PL_SMILE; break;
  case PM_WAVE: { static const int w[6] = {-4, -3, -2, -2, -3, -4}; HAND(0, w[f % 6 + 0], 3 - (f % 6 == 2 || f % 6 == 3)); r.lips = PL_LAUGH; break; }
  case PM_JOY: {
    static const int arc[8] = {-1, 2, 4, 5, 5, 4, 2, -1};
    int h = arc[f & 7];
    r.up = h; r.eye = PE_HAPPY; r.lips = PL_LAUGH;
    for (int k = 0; k < 2; k++) { r.foot[k][1] = MAX(0, h); r.foot[k][0] = h > 3 ? (k ? 1 : -1) : 0; }
    if (h > 0) { HAND(0, -3, 4); HAND(1, 13, 4); } else { HAND(0, -2, 9); HAND(1, 12, 9); }
    break;
  }
  case PM_SLEEP: r.up = f % 24 < 12 ? -2 : -3; r.eye = PE_SHUT; r.lips = f % 24 < 12 ? PL_DOT : PL_NONE; HAND(0, -2, 11); HAND(1, 12, 11); break;
  case PM_SAD: r.up = f % 16 < 8 ? -1 : -2; r.pale = TRUE; r.lips = PL_SAD; r.ly = 1; HAND(0, -2, 11); HAND(1, 12, 11); break;
  case PM_THINK: r.pale = TRUE; r.ly = -1; r.lx = f % 40 < 20 ? -1 : 1; HAND(0, 3, 10); r.lips = PL_DOT; break;
  case PM_SIT: r.up = -3; r.seat = 1; r.swing = f % 10 < 5; r.lips = PL_SMILE; HAND(0, -2, 13); HAND(1, 12, 13); break;
  case PM_FLOOR: r.up = -3; r.seat = 2; r.turn = 1; HAND(0, -2, 13); break;
  case PM_SCARED: r.up = -1 - (f & 1); r.eye = PE_TIGHT; r.lips = PL_WAVY; HAND(0, 1, 4); HAND(1, 9, 4); break;
  case PM_DANCE: {
    static const int b[4] = {0, -1, 0, -1}; int q = f & 7, side = q < 4 ? 0 : 1;
    r.up = b[q & 3]; r.eye = PE_HAPPY; r.lips = PL_LAUGH; r.lean = side ? 1 : -1;
    r.foot[side][1] = (q & 3) == 1 || (q & 3) == 2 ? 2 : 0; r.foot[side][0] = side ? 1 : -1;
    HAND(side, side ? 13 : -3, 4 - (q & 1)); HAND(!side, side ? -2 : 12, 11);
    break;
  }
  case PM_HOLD: r.turn = -1; HAND(0, -3, 8); break;
  case PM_FAINT: r.eye = PE_CROSS; r.lips = PL_LAUGH; r.pale = FALSE; HAND(0, -2, 11); HAND(1, 12, 11); break;
  }
#undef HAND
  return r;
}

void px_mascot(Px *p, int x, int y, PxPose pose, double t, int lx, int ly, gboolean flip, PxLight l, gpointer d) {
  PxRig r = px_rig(pose, t, flip ? -lx : lx, ly);
  if (pose == PM_JOY && r.up > 0) {
    int room = y - (px_hat ? 4 : 0);
    if (r.up > room) { int cut = r.up - MAX(0, room); r.up -= cut; for (int k = 0; k < 2; k++) { r.foot[k][1] = MAX(0, r.foot[k][1] - cut); r.hand[k][1] += cut; } }
  }
  px_rig_draw(p, x, y, &r, flip, l, d);
}

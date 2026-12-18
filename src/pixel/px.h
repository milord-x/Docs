#pragma once
#include <cairo.h>
#include <glib.h>

#define OD_PX 4

typedef struct { int w, h; guint32 *d; cairo_surface_t *s; } Px;
typedef struct { float r, g, b; } Rgb;

Px  *px_new(int w, int h);
void px_free(Px *p);
void px_clear(Px *p, guint32 c);
void px_paint(cairo_t *cr, Px *p, double x, double y);

static inline void px_set(Px *p, int x, int y, guint32 c) { if (x >= 0 && y >= 0 && x < p->w && y < p->h) p->d[y * p->w + x] = c; }
static inline guint32 px_get(const Px *p, int x, int y) { return x >= 0 && y >= 0 && x < p->w && y < p->h ? p->d[y * p->w + x] : 0; }
void px_rect(Px *p, int x, int y, int w, int h, guint32 c);

void px_soften(guint32 *d, int w, int h, int r, guint32 *tmp);

#define HEX(c) (0xff000000u | (c))
static inline guint32 px_pack(Rgb c) {
  int r = c.r * 255 + .5f, g = c.g * 255 + .5f, b = c.b * 255 + .5f;
  return 0xff000000u | (guint32)CLAMP(r, 0, 255) << 16 | (guint32)CLAMP(g, 0, 255) << 8 | (guint32)CLAMP(b, 0, 255);
}
static inline Rgb px_rgb(guint32 c) { return (Rgb){(c >> 16 & 255) / 255.f, (c >> 8 & 255) / 255.f, (c & 255) / 255.f}; }
static inline Rgb px_mix(Rgb a, Rgb b, float t) { return (Rgb){a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
float px_bayer(int x, int y);
guint32 px_hash(int a, int b);

extern const guint32 px_brand[4];

typedef guint32 (*PxLight)(guint32 c, int x, int y, gpointer data);
typedef struct { char ch; guint32 c; } PxPal;
void px_art(Px *p, int x, int y, const char *art, const PxPal *pal, gboolean flip, PxLight light, gpointer data);

#define PM_W 11
#define PM_H 17
typedef enum { PE_OPEN, PE_SHUT, PE_HAPPY, PE_TIGHT, PE_CROSS, PE_WIDE } PxEye;
typedef enum { PL_DOT, PL_SMILE, PL_LAUGH, PL_SAD, PL_WAVY, PL_O, PL_NONE } PxLips;
typedef struct {
  int up;
  int lean;
  int turn;
  int foot[2][2];
  int hand[2][2];
  gboolean side;
  gboolean hide[2];
  int lx, ly;
  PxEye eye;
  PxLips lips;
  gboolean pale, back;
  int seat;
  int swing;
} PxRig;
typedef enum { PM_STAND, PM_WALK , PM_WAVE, PM_JOY, PM_SLEEP, PM_SAD, PM_THINK, PM_SIT ,
               PM_SCARED, PM_DANCE, PM_HOLD , PM_FAINT , PM_FLOOR  } PxPose;
extern int px_hat;
PxRig px_rig(PxPose pose, double t, int look_x, int look_y);
void px_rig_draw(Px *p, int x, int y, const PxRig *r, gboolean flip, PxLight light, gpointer data);
void px_rig_arms(Px *p, int x, int y, const PxRig *r, gboolean flip, PxLight light, gpointer data);
void px_mascot(Px *p, int x, int y, PxPose pose, double t, int look_x, int look_y, gboolean flip, PxLight light, gpointer data);
void px_outline(Px *p);

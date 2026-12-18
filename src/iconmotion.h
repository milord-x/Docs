#pragma once
#include <gtk/gtk.h>
#include <librsvg/rsvg.h>

#define OD_ART_TRACKS 32
#define OD_ART_NODES 32

enum { OD_CH_X, OD_CH_Y, OD_CH_R, OD_CH_K, OD_CH_SX, OD_CH_SY,
       OD_CH_OPACITY, OD_CH_FILL, OD_CH_WIDTH, OD_CH_DASH, OD_CH_MORPH, OD_CH_N };

typedef struct { float t, v; } OdMoveKey;
typedef struct {
  guint8 node, ch;
  float rest, to;
  short delay, ms, out_delay, out_ms;
  float ease[4], out_ease[4];
  short key, nkeys;
} OdMoveTrack;
typedef struct {
  const char *d, *d2;
  gint8 parent;
  guint8 flags;
  float width, opacity, fill, dash_at, ox, oy, dash, gap;
} OdMoveNode;
typedef struct { const char *name; short node, nnodes, track, ntracks, crisp; } OdMove;

extern const OdMoveKey od_move_keys[];
extern const OdMoveTrack od_move_tracks[];
extern const OdMoveNode od_move_nodes[];
extern const OdMove od_moves[];
extern const guint od_n_moves;

typedef struct OdArt OdArt;

typedef struct {
  gboolean hovered, once;
  gint64 at;
  float from[OD_ART_TRACKS];
} OdArtPlay;

OdArt   *od_art_get(const char *name);
void     od_art_hover(OdArt *a, OdArtPlay *p, gboolean in, gint64 now);
void     od_art_play(OdArt *a, OdArtPlay *p, gint64 now);
void     od_art_reset(OdArtPlay *p);
gboolean od_art_busy(OdArt *a, OdArtPlay *p, gint64 now);
gboolean od_art_pose(OdArt *a, const OdArtPlay *p, gint64 now, double *v);
void     od_art_render(OdArt *a, cairo_t *cr, double size, const GdkRGBA *fg, const double *v,
                       double squeeze, RsvgHandle *fallback);

#pragma once
#include "model.h"
#include <gtk/gtk.h>

typedef enum { SL_PL_LOADING, SL_PL_READY, SL_PL_ENDED, SL_PL_ERROR } SlPlayerState;
typedef enum { SL_PLE_INFO, SL_PLE_FRAME, SL_PLE_STATE, SL_PLE_END, SL_PLE_ERROR } SlPlayerEvent;

typedef struct SlPlayer SlPlayer;
typedef void (*SlPlayerFn)(SlPlayer *p, SlPlayerEvent ev, gpointer data);
struct SlPlayer {
  SlMedia *media;
  SlPlayerState state;
  gboolean playing, muted, loop, sound, waiting;
  int w, h;
  double dur, volume;
  int shown, dropped;
  double lag;
  char *problem;
  cairo_surface_t *frame;
  SlPlayerFn fn;
  gpointer data;
  int fd, gen, slot, vw, vh;
  guint watch;
  double pos;
  gint64 pos_at;
  void *map;
  guint idle;
  void *link;
};

SlPlayer *sl_player_new(const char *pkg, const char *dir, SlMedia *m, int px_w, int px_h, SlPlayerFn fn, gpointer data);
void      sl_player_free(SlPlayer *p);
void      sl_player_play(SlPlayer *p, gboolean on);
void      sl_player_seek(SlPlayer *p, double t);
void      sl_player_volume(SlPlayer *p, double v, gboolean muted);
void      sl_player_loop(SlPlayer *p, gboolean on);
void      sl_player_size(SlPlayer *p, int px_w, int px_h);
double    sl_player_pos(SlPlayer *p);

void      sl_film_paint(cairo_t *cr, cairo_surface_t *frame, const SlShape *s, double k);

gboolean  sl_media_remote(const SlMedia *m);
SlMedia  *sl_media_from_file(const char *path, GError **error);

typedef enum { SL_BAR_NONE, SL_BAR_PLAY, SL_BAR_SEEK, SL_BAR_MUTE, SL_BAR_VOLUME } SlBarPart;
void      sl_bar_draw(cairo_t *cr, SlPlayer *p, double x, double y, double w, double h, SlBarPart hover, double alpha);
SlBarPart sl_bar_hit(SlPlayer *p, double x, double y, double w, double h, double mx, double my, double *frac);
void      sl_play_button(cairo_t *cr, double cx, double cy, double r, gboolean hover, double alpha);

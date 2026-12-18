#pragma once
#include "model.h"
#include <libxml/tree.h>

typedef enum {
  SL_FX_NONE, SL_FX_FADE, SL_FX_WIPE, SL_FX_SPLIT, SL_FX_BOX, SL_FX_CIRCLE, SL_FX_DIAMOND, SL_FX_PLUS, SL_FX_BLINDS, SL_FX_CHECKER,
  SL_FX_DISSOLVE, SL_FX_BARS, SL_FX_STRIPS, SL_FX_WEDGE, SL_FX_WHEEL, SL_FX_SLIDE, SL_FX_COMB,
} SlFxKind;

typedef struct {
  SlFxKind kind;
  int dx, dy;
  gboolean in;
  gboolean horz;
  int n;
} SlFx;

typedef enum { SL_TN_PAR, SL_TN_SEQ, SL_TN_ANIM, SL_TN_COLOR, SL_TN_FILTER, SL_TN_MOTION, SL_TN_ROT, SL_TN_SCALE, SL_TN_SET, SL_TN_CMD, SL_TN_MEDIA } SlTnType;

typedef enum {
  SL_AP_NONE, SL_AP_X, SL_AP_Y, SL_AP_W, SL_AP_H, SL_AP_ROT, SL_AP_SX, SL_AP_SY, SL_AP_SKEW, SL_AP_ALPHA, SL_AP_FSIZE, SL_AP_VISIBLE,
  SL_AP_FILL, SL_AP_LINE, SL_AP_TEXT, SL_AP_DIM, SL_AP_BOLD, SL_AP_ITALIC, SL_AP_UNDERLINE, SL_AP_FILL_ON, SL_AP_LINE_ON,
} SlAnimProp;

typedef enum { SL_TGT_NONE, SL_TGT_SHAPE, SL_TGT_PARAS, SL_TGT_TEXT, SL_TGT_BACK, SL_TGT_PART, SL_TGT_SOUND } SlTgtKind;

typedef struct {
  SlTgtKind kind;
  int shape;
  int p0, p1;
  char *part;
} SlTgt;

typedef enum { SL_CLS_NONE, SL_CLS_ENTR, SL_CLS_EMPH, SL_CLS_EXIT, SL_CLS_PATH, SL_CLS_MEDIA, SL_CLS_VERB } SlEffectClass;
typedef enum { SL_START_NONE, SL_START_CLICK, SL_START_WITH, SL_START_AFTER } SlEffectStart;

typedef struct { double tm; char *s; double num; SlColor c; gboolean is_num; char *fmla; } SlKey;

typedef struct SlTn SlTn;
struct SlTn {
  SlTnType type;
  int id;
  SlTn *parent, *first, *last, *next;
  double delay;
  gboolean at_begin;
  int trigger;
  double dur;
  double repeat, repeat_dur;
  gboolean autorev, hold, end_next;
  int after;
  double accel, decel;
  int n_filter;
  double *filter;
  double simple, active;
  int iter;
  gboolean iter_back;
  double iter_pct, iter_abs, iter_gap, iter_total;
  SlEffectClass cls;
  SlEffectStart start;
  int preset, subtype;
  SlTgt tgt;
  SlAnimProp prop;
  gboolean discrete, additive;
  int n_keys;
  SlKey *keys;
  gboolean has_from, has_to, has_by;
  SlKey from, to, by;
  gboolean hsl, ccw;
  double by_hsl[3];
  SlFx fx;
  gboolean out;
  double image_alpha;
  double v[6];
  int n_pts;
  double *pts;
  char *cmd;
  double volume;
  gboolean mute, loop, video, hide_stopped;
  int slides;
  int seq;
};

struct SlTiming {
  int ref;
  char *xml;
  gboolean odf;
  GHashTable *rels;
  GHashTable *paras;
  gboolean parsed;
  SlTn *root;
  SlTn *main;
};

typedef gboolean (*SlColorFn)(gpointer data, xmlNodePtr parent, SlColor *out);

SlTiming *sl_timing_new(const char *xml, gboolean odf);
SlTiming *sl_timing_ref(SlTiming *t);
void      sl_timing_unref(SlTiming *t);
SlTiming *sl_timing_get(SlPres *p, const SlSlide *s);
void      sl_timing_parse(SlTiming *t, SlColorFn color, gpointer data);
gboolean  sl_fx_parse(const char *filter, SlFx *fx);
gboolean  sl_fx_parse_smil(const char *type, const char *sub, gboolean reverse, SlFx *fx);

int       sl_odf_id(const char *xml_id);

typedef struct { const SlTn *tn; SlTgt tgt; SlEffectClass cls; SlEffectStart start; int preset, subtype, step; int trigger; double dur, delay; } SlEffect;
GArray   *sl_timing_effects(const SlTiming *t);

typedef struct {
  int shape;
  int kind;
  int p0, p1;
  double x, y, w, h;
  int pieces;
  int iter;
  SlColor fill, line, text;
  gboolean hidden0;
  GPtrArray *leaves;
} SlFrag;

typedef struct {
  double x, y, w, h;
  double rot, sx, sy, skew, alpha, fsize;
  gboolean visible;
  gboolean has_fill, has_line, has_text, bold, italic, underline, has_bold, has_italic, has_underline, no_fill, no_line;
  SlColor fill, line, text;
  SlFx fx;
  double fx_t;
  gboolean fx_out;
  SlFx fx2;
  double fx2_t;
  gboolean fx2_out;
} SlAnimState;

typedef struct { const SlTn *step; double t, next; } SlRunning;

typedef struct {
  SlPres *pres;
  SlSlide *slide;
  SlTiming *timing;
  GPtrArray *frags;
  GPtrArray *steps;
  GPtrArray *seqs;
} SlTimeline;

SlTimeline *sl_timeline_new(SlPres *p, SlSlide *s);
void     sl_timeline_free(SlTimeline *tl);
SlFrag  *sl_timeline_frag(SlTimeline *tl, int shape);
double   sl_step_end(const SlTn *step);
gboolean sl_step_forever(const SlTn *step);
void     sl_frag_state(const SlTimeline *tl, const SlFrag *f, int piece, const SlRunning *run, int n, SlAnimState *out);
void     sl_step_events(const SlTn *step, void (*fn)(double at, const SlTn *tn, gpointer data), gpointer data);
double   sl_formula(const char *s, const double vars[9], gboolean *ok);

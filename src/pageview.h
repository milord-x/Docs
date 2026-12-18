#pragma once
#include "doc.h"
#include "psrc.h"

typedef struct PageView PageView;

PSrc      *pv_src(PageView *pv);
OdDoc     *pv_doc(PageView *pv);
GtkWidget *pv_canvas(PageView *pv);
int        pv_page_at(PageView *pv, double x, double y, double *px, double *py);
void       pv_to_canvas(PageView *pv, int page, double px, double py, double *x, double *y);
double     pv_scale(PageView *pv);
void       pv_invalidate_page(PageView *pv, int page);
void       pv_page_now(PageView *pv, int page);
void       pv_reload(PageView *pv);
void       pv_stale(PageView *pv);
void       pv_redraw(PageView *pv);
void       pv_set_cursor(PageView *pv, const char *name);
void       pv_clear_selection(PageView *pv);
void       pv_text_changed(PageView *pv);
void       pv_goto(PageView *pv, int page, double y_pt);
gboolean   pv_fullscreen(PageView *pv);
void       pv_ocr(PageView *pv);
struct PdfEdit *pv_edit(PageView *pv);
GtkWidget *pv_note(PageView *pv, const char *owner, const char *icon, const char *text);
void       pv_note_text(PageView *pv, const char *owner, const char *text);
void       pv_note_drop(PageView *pv, const char *owner);
gboolean   pv_note_shown(PageView *pv, const char *owner);
char      *pv_ask_new_file(PageView *pv, GtkWidget *over , const char *title, const char *name);

typedef struct PdfEdit PdfEdit;
PdfEdit   *pdfedit_new(PageView *pv);
GtkWidget *pdfedit_bar(PdfEdit *e);
void       pdfedit_set_active(PdfEdit *e, gboolean active);
gboolean   pdfedit_press(PdfEdit *e, GdkEventButton *ev);
gboolean   pdfedit_motion(PdfEdit *e, GdkEventMotion *ev);
gboolean   pdfedit_release(PdfEdit *e, GdkEventButton *ev);
gboolean   pdfedit_key(PdfEdit *e, GdkEventKey *ev);
gboolean   pdfedit_typing(PdfEdit *e);
void       pdfedit_moved(PdfEdit *e);
void       pdfedit_draw(PdfEdit *e, cairo_t *cr);
gboolean   pdfedit_history_key(PdfEdit *e, GdkEventKey *ev);
void       pdfedit_commit(PdfEdit *e);
gboolean   pdfedit_selecting(PdfEdit *e);
void       pdfedit_changed(PdfEdit *e, int page , gboolean pages );
void       pdfedit_place(PdfEdit *e, GdkPixbuf *picture, int page, const PRect *rect);
gboolean   pdfedit_save(PdfEdit *e, const char *path, GError **error);
typedef enum { PM_HIGHLIGHT, PM_UNDERLINE, PM_STRIKE, PM_NOTE, PM_ROTATE, PM_DELETE, PM_BLANK } PdfMarkKind;
typedef struct { PdfMarkKind kind; int page; PRect *rects; int n; char *text; float color[3]; int angle; } PdfMark;
gboolean   pdfedit_apply(PdfEdit *e, GArray *marks , GError **error);
int        pdfedit_steps(PdfEdit *e);
char      *pdfedit_notes(PdfEdit *e, int page);
void       pdfedit_undo(PdfEdit *e);
void       pdfedit_free(PdfEdit *e);

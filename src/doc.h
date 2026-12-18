#pragma once
#include <gtk/gtk.h>

typedef struct OdDoc OdDoc;

typedef enum {
  OD_CAP_EDIT    = 1 << 0,
  OD_CAP_ZOOM    = 1 << 1,
  OD_CAP_PAGES   = 1 << 2,
  OD_CAP_FIND    = 1 << 3,
  OD_CAP_SIDEBAR = 1 << 4,
} OdCaps;

typedef enum { OD_ZOOM_IN, OD_ZOOM_OUT, OD_ZOOM_RESET, OD_ZOOM_FIT } OdZoom;

typedef struct {
  double paper_w, paper_h;
  double margin;
  int choice;
  gpointer priv;
  int current;
} OdPrintJob;

typedef struct {
  void     (*zoom)(OdDoc *doc, OdZoom how);
  double   (*get_zoom)(OdDoc *doc);
  int      (*get_page)(OdDoc *doc);
  int      (*get_n_pages)(OdDoc *doc);
  void     (*goto_page)(OdDoc *doc, int page);
  void     (*set_editing)(OdDoc *doc, gboolean editing);
  gboolean (*save)(OdDoc *doc, const char *path, GError **error);
  gboolean (*find)(OdDoc *doc, const char *text, gboolean backwards);
  void     (*set_sidebar)(OdDoc *doc, gboolean shown);
  void     (*set_fullscreen)(OdDoc *doc, gboolean fullscreen);
  void     (*set_inset)(OdDoc *doc, int end);
  gboolean (*key_press)(OdDoc *doc, GdkEventKey *event);
  void     (*cover_area)(OdDoc *doc, GdkRectangle *area);
  const char *const *(*print_choices)(OdDoc *doc, int *first);
  int      (*print_begin)(OdDoc *doc, OdPrintJob *job, GError **error);
  void     (*print_size)(OdDoc *doc, OdPrintJob *job, int page, double *w, double *h);
  void     (*print_page)(OdDoc *doc, OdPrintJob *job, int page, cairo_t *cr);
  void     (*print_end)(OdDoc *doc, OdPrintJob *job);
  gboolean (*print_pdf)(OdDoc *doc, OdPrintJob *job, const int *pages, int n, const char *path, GError **error);
  int      (*find_count)(OdDoc *doc, const char *text, int *current);
  int      (*replace)(OdDoc *doc, const char *text, const char *with, gboolean all);
  const char *(*draft_ext)(OdDoc *doc);
  gboolean (*draft)(OdDoc *doc, const char *path, GError **error);
  void     (*free)(OdDoc *doc);
} OdDocOps;

struct OdDoc {
  const OdDocOps *ops;
  const struct OdAiOps *ai;
  GtkWidget *view;
  GtkWidget *edit_bar;
  char *path;
  const char *kind;
  const char *save_ext;
  const char *save_note;
  guint caps;
  gboolean editing;
  gboolean modified;
  gboolean fullscreen;
  gboolean find_case, find_word;
  char *status;
  gpointer priv;
  void (*notify)(OdDoc *doc, gpointer data);
  gpointer notify_data;
};

OdDoc *od_doc_new(const OdDocOps *ops, const char *path, const char *kind, guint caps);
void   od_doc_changed(OdDoc *doc);
void   od_doc_set_modified(OdDoc *doc, gboolean modified);
void   od_doc_set_status(OdDoc *doc, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
void   od_doc_free(OdDoc *doc);

OdDoc *od_paged_open(const char *path, GError **error);
void   od_paged_setting(OdDoc *doc, const char *key);
OdDoc *od_text_open(const char *path, GError **error);
gboolean od_text_sniff(const char *path);
OdDoc *od_sheet_open(const char *path, GError **error);
OdDoc *od_word_open(const char *path, GError **error);
OdDoc *od_slides_open(const char *path, GError **error);
gboolean od_slides_drop(OdDoc *doc, const char *path, GtkWidget *from, int x, int y);

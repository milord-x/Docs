#pragma once
#include <gtk/gtk.h>

typedef struct OdFolder OdFolder;

OdFolder   *od_folder_new(const char *path, void (*changed)(gpointer data), gpointer data);
void        od_folder_free(OdFolder *f);
const char *od_folder_path(OdFolder *f);
gboolean    od_folder_state(OdFolder *f, int *done, int *total);

typedef void (*OdFolderCb)(const char *text, int hits, gboolean failed, gpointer data);
void  od_folder_search(OdFolder *f, const char *const *queries, GCancellable *cancel, OdFolderCb cb, gpointer data);
void  od_folder_list(OdFolder *f, const char *filter, GCancellable *cancel, OdFolderCb cb, gpointer data);
void  od_folder_read(OdFolder *f, const char *file, const char *at, int max, GCancellable *cancel, OdFolderCb cb, gpointer data);

char *od_folder_resolve(OdFolder *f, const char *ref, char **at);
char *od_folder_links(OdFolder *f, const char *markdown);

int   od_folder_worker(void);
struct OdDoc;
char *od_folder_text(struct OdDoc *d);

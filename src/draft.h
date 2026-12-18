#pragma once
#include "doc.h"

typedef struct OdDraft OdDraft;
OdDraft *od_draft_new(void);
gboolean od_draft_write(OdDraft *d, OdDoc *doc, gboolean untitled, const char *lock);
void     od_draft_drop(OdDraft *d);
void     od_draft_free(OdDraft *d);

typedef struct {
  char *dir, *file;
  char *path;
  gint64 time, stamp;
  gboolean untitled, locked;
  int hold;
} OdLost;
GPtrArray *od_drafts_lost(void);
OdLost  *od_draft_find(const char *path);
gboolean od_lost_take(OdLost *l);
gboolean od_lost_outdated(OdLost *l);
void     od_lost_delete(OdLost *l);
void     od_lost_free(OdLost *l);

#pragma once
#include <glib.h>
char    *od_backup_dir(void);
void     od_backup_before_save(const char *path);
void     od_backup_seal(const char *path, const char *password);
char    *od_chat_dir(void);
char    *od_store_describe(const char *what);
void     od_store_clear(const char *what);
void     od_store_purge(void);

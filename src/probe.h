#pragma once
int od_probe_file(int n, char **args);
int od_look(const char *path);
typedef void (*OdLookFunc)(int bad, void *data);
void *od_first_look(const char *path, OdLookFunc done, void *data);
void od_first_look_cancel(void *look);

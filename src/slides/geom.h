#pragma once
#include "model.h"
#include <libxml/tree.h>

SlGeom *sl_geom_eval(const SlShape *sh, double w, double h, double text[4]);
SlGeom *sl_geom_eval_plain(const SlShape *sh, double w, double h, double text[4]);
void    sl_geom_free(SlGeom *g);
gboolean sl_geom_one_adj(const char *prst);
void    sl_shape_text_box(const SlShape *sh, double w, double h, double box[4]);
char   *sl_geom_program(xmlNodePtr cust_geom);

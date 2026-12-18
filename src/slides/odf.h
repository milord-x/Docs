#pragma once
#include "model.h"
#include <libxml/tree.h>

SlGeom  *sl_odf_geometry(xmlNodePtr eg, double w, double h, double text[4]);

GBytes  *sl_odf_chart(xmlDocPtr content);

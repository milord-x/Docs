#pragma once
#include "pageview.h"

void     pv_slides_export(PageView *pv, const char *pptx);
gboolean od_paged_slides_can(OdDoc *doc);
void     od_paged_to_slides(OdDoc *doc, const char *pptx);

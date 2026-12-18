#pragma once
#include "pageview.h"

typedef struct OdOcr OdOcr;
OdOcr *od_ocr_new(PageView *pv);
void   od_ocr_searched(OdOcr *o);
void   od_ocr_show(OdOcr *o);
void   od_ocr_free(OdOcr *o);

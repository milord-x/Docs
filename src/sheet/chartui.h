#pragma once
#include "sheetdoc.h"

void     sh_chart_insert(Sheet *s);
gboolean sh_chart_edit(Sheet *s, int index);
gboolean sh_chart_is(Sheet *s, int index);

#!/usr/bin/env python3
import sys, pathlib
src, extra, out = map(pathlib.Path, sys.argv[1:4])
s = src.read_text()
a = s.index('typedef struct {')
b = s.index('static void pointer(GtkWidget *w')
body = s[a:b]
body = '\n'.join(l for l in body.split('\n') if not l.startswith('static Fig *fig(GtkWidget *w)'))
head = '''#include "theme.h"
#include "pixel/figure.h"
#include "pixel/px.h"
#include <math.h>
#include <string.h>
double od_ease_in_out(double t) { return t < .5 ? 4 * t * t * t : 1 - pow(-2 * t + 2, 3) / 2; }
'''
out.write_text(head + body + '\n' + extra.read_text())
print('figures:', body.count('static void'), 'drawings')

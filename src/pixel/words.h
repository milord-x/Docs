#pragma once
#include "px.h"
#define PX_LINE 10
int  px_text_width(const char *s);
void px_text(Px *p, int x, int y, const char *s, guint32 color, gboolean bright);
char *px_text_fit(const char *s, int cells);
char **px_text_wrap(const char *s, int cells);
typedef struct { char **line; int n, w, h, letters, from , per ; guint32 paper, ink, edge;  } PxBubble;
PxBubble *px_bubble_new(const char *text, int cells);
void px_bubble_free(PxBubble *b);
void px_bubble_room(PxBubble *b, int high);
int  px_bubble_letters(const PxBubble *b, int from);
void px_bubble(Px *p, const PxBubble *b, int x, int y, int shown, int left, int right);

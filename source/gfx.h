// Small software renderer. Buffers use the 3DS framebuffer layout (rotated 90 degrees).
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct { uint16_t cp; uint32_t off; uint8_t w, h; int8_t x, y; uint8_t adv; } glyph;
typedef struct { const glyph *g; int count; const uint8_t *px; int ascent, line; } font;
extern const font font_small, font_big;

#define SCR_H 240
typedef struct { uint16_t *px; int w; } surface;
extern surface top, bottom;

#define RGB(r, g, b) ((uint16_t)(((r) >> 3) << 11 | ((g) >> 2) << 5 | (b) >> 3))

void gfx_fill(surface *s, uint16_t c);
void gfx_rect(surface *s, int x, int y, int w, int h, uint16_t c);
void gfx_round(surface *s, int x, int y, int w, int h, int r, uint16_t c);
int gfx_width(const font *f, const char *t);
// Draws one line, shortened with an ellipsis if wider than maxw. y is the line's top.
int gfx_text(surface *s, const font *f, int x, int y, int maxw, uint16_t c, const char *t);
// Word-wraps; returns the y below the last line.
int gfx_para(surface *s, const font *f, int x, int y, int maxw, uint16_t c, const char *t);

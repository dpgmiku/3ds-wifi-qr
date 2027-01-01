#include "gfx.h"
#include <string.h>

static uint16_t top_px[400 * SCR_H], bottom_px[320 * SCR_H];
surface top = {top_px, 400}, bottom = {bottom_px, 320};

static inline uint16_t *at(surface *s, int x, int y) { return &s->px[x * SCR_H + SCR_H - 1 - y]; }

void gfx_rect(surface *s, int x, int y, int w, int h, uint16_t c) {
    for (int i = x < 0 ? 0 : x; i < x + w && i < s->w; i++)
        for (int j = y < 0 ? 0 : y; j < y + h && j < SCR_H; j++) *at(s, i, j) = c;
}
void gfx_fill(surface *s, uint16_t c) { gfx_rect(s, 0, 0, s->w, SCR_H, c); }

void gfx_round(surface *s, int x, int y, int w, int h, int r, uint16_t c) {
    for (int j = 0; j < h; j++) {
        int d = j < r ? r - j : j >= h - r ? j - (h - r) + 1 : 0, in = 0;
        if (d) while (in < r && (r - in) * (r - in) + d * d > r * r + r) in++;
        gfx_rect(s, x + in, y + j, w - 2 * in, 1, c);
    }
}

static uint32_t next_cp(const char **p) {
    const uint8_t *u = (const uint8_t *)*p;
    int n = u[0] < 0x80 ? 0 : (u[0] & 0xE0) == 0xC0 ? 1 : (u[0] & 0xF0) == 0xE0 ? 2 : (u[0] & 0xF8) == 0xF0 ? 3 : -1;
    uint32_t c = n <= 0 ? u[0] : u[0] & (0x3F >> n);
    if (n < 0) { (*p)++; return 0xFFFD; }
    for (int i = 1; i <= n; i++) {
        if ((u[i] & 0xC0) != 0x80) { *p += i; return 0xFFFD; }
        c = c << 6 | (u[i] & 0x3F);
    }
    *p += n + 1;
    return c;
}

static const glyph *find(const font *f, uint32_t cp) {
    int lo = 0, hi = f->count - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (f->g[m].cp == cp) return &f->g[m];
        if (f->g[m].cp < cp) lo = m + 1; else hi = m - 1;
    }
    return NULL;
}
static int advance(const font *f, uint32_t cp) {
    const glyph *g = find(f, cp);
    return g ? g->adv : f->ascent * 2 / 3 + 2;
}

static int width_n(const font *f, const char *t, const char *end) {
    int w = 0;
    while (t < end && *t) w += advance(f, next_cp(&t));
    return w;
}
int gfx_width(const font *f, const char *t) { return width_n(f, t, t + strlen(t)); }

static int draw_cp(surface *s, const font *f, int x, int y, uint16_t c, uint32_t cp) {
    const glyph *g = find(f, cp);
    if (!g) { // character we have no glyph for: hollow box
        int w = f->ascent * 2 / 3, h = f->ascent - 3;
        gfx_rect(s, x + 1, y + 3, w, 1, c); gfx_rect(s, x + 1, y + 2 + h, w, 1, c);
        gfx_rect(s, x + 1, y + 3, 1, h, c); gfx_rect(s, x + w, y + 3, 1, h, c);
        return w + 2;
    }
    const uint8_t *d = f->px + g->off;
    for (int i = 0, j = 0; j < g->h; j++)
        for (int k = 0; k < g->w; k++, i++) {
            int a = i & 1 ? d[i / 2] & 15 : d[i / 2] >> 4;
            int px = x + g->x + k, py = y + f->ascent + g->y + j;
            if (!a || px < 0 || px >= s->w || py < 0 || py >= SCR_H) continue;
            uint16_t *o = at(s, px, py), b = *o;
            int r = ((b >> 11) * (15 - a) + (c >> 11) * a) / 15;
            int gr = (((b >> 5) & 63) * (15 - a) + ((c >> 5) & 63) * a) / 15;
            int bl = ((b & 31) * (15 - a) + (c & 31) * a) / 15;
            *o = r << 11 | gr << 5 | bl;
        }
    return g->adv;
}

static int text_n(surface *s, const font *f, int x, int y, uint16_t c, const char *t, const char *end) {
    while (t < end && *t) x += draw_cp(s, f, x, y, c, next_cp(&t));
    return x;
}

int gfx_text(surface *s, const font *f, int x, int y, int maxw, uint16_t c, const char *t) {
    const char *end = t + strlen(t);
    if (width_n(f, t, end) <= maxw) return text_n(s, f, x, y, c, t, end);
    int room = maxw - advance(f, 0x2026), w = 0;
    const char *p = t, *cut = t;
    while (*p) {
        w += advance(f, next_cp(&p));
        if (w > room) break;
        cut = p;
    }
    return draw_cp(s, f, text_n(s, f, x, y, c, t, cut), y, c, 0x2026);
}

int gfx_para(surface *s, const font *f, int x, int y, int maxw, uint16_t c, const char *t) {
    while (*t) {
        const char *p = t, *brk = NULL, *end;
        int w = 0;
        for (;;) {
            if (!*p || *p == '\n') { end = p; break; }
            const char *q = p;
            w += advance(f, next_cp(&q));
            if (w > maxw) { end = brk ? brk : p > t ? p : q; break; }
            if (*p == ' ') brk = p;
            p = q;
        }
        text_n(s, f, x, y, c, t, end);
        y += f->line;
        t = end;
        if (*t == ' ' || *t == '\n') t++;
    }
    return y;
}

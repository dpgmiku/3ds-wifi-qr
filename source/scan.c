#include "scan.h"
#include "quirc.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

// The middle 240x240 is enlarged to 480x480 first. quirc places its grid far
// more precisely that way: in simulated pictures with soft or small codes this
// matters more than any other step.
#define N 480

static struct quirc *qr;
static uint8_t *big, *soft;
static uint32_t *sum; // (N + 1) * (N + 1) running totals

bool scan_init(void) {
    big = malloc(N * N);
    soft = malloc(N * N);
    sum = calloc((N + 1) * (N + 1), sizeof *sum);
    qr = quirc_new();
    return big && soft && sum && qr && quirc_resize(qr, N, N) >= 0;
}
void scan_free(void) {
    if (qr) quirc_destroy(qr);
    free(big); free(soft); free(sum);
    qr = NULL; big = soft = NULL; sum = NULL;
}

static void enlarge(const uint16_t *frame, uint8_t flip) {
    static uint8_t grey[SCAN_H][SCAN_H + 1];
    for (int y = 0; y < SCAN_H; y++)
        for (int x = 0; x <= SCAN_H; x++) {
            uint16_t p = frame[y * SCAN_W + x + (SCAN_W - SCAN_H) / 2];
            grey[y][x] = (((p >> 11) & 31) * 2 + ((p >> 5) & 63) * 2 + (p & 31) * 2) ^ flip;
        }
    for (int y = 0; y < N; y++) {
        const uint8_t *a = grey[y / 2], *b = y / 2 + 1 < SCAN_H ? grey[y / 2 + (y & 1)] : a;
        for (int x = 0; x < N; x++) {
            int l = x / 2, r = l + (x & 1);
            big[y * N + x] = (a[l] + a[r] + b[l] + b[r]) / 4;
        }
    }
}

// Black or white, depending on how a pixel compares with the square of
// 2r + 1 pixels around it.
static void local_threshold(uint8_t *out, int r, int bias) {
    memcpy(soft, big, N * N);
    for (int y = 1; y < N - 1; y++)
        for (int x = 1; x < N - 1; x++) {
            const uint8_t *g = &big[y * N + x];
            soft[y * N + x] = (g[-N - 1] + g[-N] + g[-N + 1] + g[-1] + g[0] + g[1] + g[N - 1] + g[N] + g[N + 1]) / 9;
        }
    const int S = N + 1;
    for (int y = 0; y < N; y++) {
        uint32_t row = 0;
        for (int x = 0; x < N; x++) {
            row += soft[y * N + x];
            sum[(y + 1) * S + x + 1] = sum[y * S + x + 1] + row;
        }
    }
    for (int y = 0; y < N; y++) {
        int y0 = y < r ? 0 : y - r, y1 = y + r >= N ? N : y + r + 1;
        for (int x = 0; x < N; x++) {
            int x0 = x < r ? 0 : x - r, x1 = x + r >= N ? N : x + r + 1;
            uint32_t area = (y1 - y0) * (x1 - x0);
            uint32_t total = sum[y1 * S + x1] - sum[y0 * S + x1] - sum[y1 * S + x0] + sum[y0 * S + x0];
            out[y * N + x] = (soft[y * N + x] + bias) * area < total ? 0 : 255;
        }
    }
}

// ---- Locator for styled codes ----------------------------------------------
//
// Some phones (Samsung, for one) draw codes with separate dots, round corner
// markers and a logo. quirc lines its grid up with the corners of square
// markers, so it cannot read those. This uses only the markers' centres.

typedef struct { float x, y, module; int hits; } marker;
typedef struct { float a, b, c, d, e, f, g, h; } mapping; // grid cell -> picture

static bool marker_runs(const int r[5]) {
    int total = r[0] + r[1] + r[2] + r[3] + r[4];
    if (total < 20) return false;
    float m = total / 7.f;
    for (int i = 0; i < 5; i++) {
        float want = i == 2 ? 3 * m : m;
        if (r[i] < want - (i == 2 ? 1.1f : .6f) * m || r[i] > want + (i == 2 ? 1.1f : .7f) * m) return false;
    }
    return true;
}

// Measures the five runs through (x, y) along one axis. Returns their total
// length, or 0, and moves *pos to the middle of the centre run.
static int cross(const uint8_t *bw, int x, int y, bool down, int limit, float *pos) {
    int step = down ? N : 1, at = down ? y : x, r[5] = {0};
    const uint8_t *p = &bw[y * N + x];
    if (*p) return 0;
    int i = 0;
    while (at - i >= 0 && !p[-i * step] && i < limit) i++;
    int lo = i;
    while (at - i >= 0 && p[-i * step] && r[1] < limit) { r[1]++; i++; }
    while (at - i >= 0 && !p[-i * step] && r[0] < limit) { r[0]++; i++; }
    i = 1;
    while (at + i < N && !p[i * step] && i < limit) i++;
    int hi = i;
    while (at + i < N && p[i * step] && r[3] < limit) { r[3]++; i++; }
    while (at + i < N && !p[i * step] && r[4] < limit) { r[4]++; i++; }
    r[2] = lo + hi - 1;
    *pos = at + (hi - lo) / 2.f + .5f;
    return marker_runs(r) ? r[0] + r[1] + r[2] + r[3] + r[4] : 0;
}

static int find_markers(const uint8_t *bw, marker *out, int max) {
    int count = 0;
    for (int y = 4; y < N - 4; y += 2) {
        int r[5] = {0}, k = 0;
        for (int x = 0; x <= N; x++) {
            bool dark = x < N && !bw[y * N + x];
            if (x < N && dark == (k % 2 == 0)) { r[k]++; continue; } // even runs are dark
            if (k == 0 && !r[0]) continue;
            if (k < 4) { r[++k] = 1; continue; }
            if (marker_runs(r)) {
                int cx = x - r[4] - r[3] - r[2] / 2, limit = (r[0] + r[1] + r[2] + r[3] + r[4]) * 3 / 4;
                float fx, fy;
                int v = cross(bw, cx, y, true, limit, &fy), h = v ? cross(bw, cx, (int)fy, false, limit, &fx) : 0;
                if (h && v * 2 > h && h * 2 > v) {
                    float m = (h + v) / 14.f;
                    int i = 0;
                    while (i < count && (fabsf(out[i].x - fx) > 2 * m || fabsf(out[i].y - fy) > 2 * m)) i++;
                    if (i < count) {
                        marker *o = &out[i];
                        o->x = (o->x * o->hits + fx) / (o->hits + 1);
                        o->y = (o->y * o->hits + fy) / (o->hits + 1);
                        o->module = (o->module * o->hits + m) / (o->hits + 1);
                        o->hits++;
                    } else if (count < max) out[count++] = (marker){fx, fy, m, 1};
                }
            }
            r[0] = r[2]; r[1] = r[3]; r[2] = r[4]; r[3] = 1; k = 3;
        }
    }
    return count;
}

// Square (0,0)-(1,1) to four picture points, in the order 00, 10, 11, 01.
static mapping map_square(const float p[4][2]) {
    float dx1 = p[1][0] - p[2][0], dx2 = p[3][0] - p[2][0], sx = p[0][0] - p[1][0] + p[2][0] - p[3][0];
    float dy1 = p[1][1] - p[2][1], dy2 = p[3][1] - p[2][1], sy = p[0][1] - p[1][1] + p[2][1] - p[3][1];
    float den = dx1 * dy2 - dx2 * dy1;
    mapping m;
    m.g = den ? (sx * dy2 - dx2 * sy) / den : 0;
    m.h = den ? (dx1 * sy - sx * dy1) / den : 0;
    m.a = p[1][0] - p[0][0] + m.g * p[1][0]; m.b = p[3][0] - p[0][0] + m.h * p[3][0]; m.c = p[0][0];
    m.d = p[1][1] - p[0][1] + m.g * p[1][1]; m.e = p[3][1] - p[0][1] + m.h * p[3][1]; m.f = p[0][1];
    return m;
}

// How much darker than its surroundings a cell's centre is. Positive = dark.
static int darkness(const mapping *m, int size, float cx, float cy) {
    float u = (cx + .5f - 3.5f) / (size - 7), v = (cy + .5f - 3.5f) / (size - 7), w = m->g * u + m->h * v + 1;
    int x = (int)((m->a * u + m->b * v + m->c) / w), y = (int)((m->d * u + m->e * v + m->f) / w);
    if (x < 1 || y < 1 || x >= N - 1 || y >= N - 1) return 0;
    const int S = N + 1, r = 40;
    int y0 = y < r ? 0 : y - r, y1 = y + r >= N ? N : y + r + 1, x0 = x < r ? 0 : x - r, x1 = x + r >= N ? N : x + r + 1;
    int mean = (sum[y1 * S + x1] - sum[y0 * S + x1] - sum[y1 * S + x0] + sum[y0 * S + x0]) / ((y1 - y0) * (x1 - x0));
    return mean - soft[y * N + x] - 4;
}

static int timing_score(const mapping *m, int size) {
    int s = 0;
    for (int i = 8; i < size - 8; i++)
        for (int k = 0; k < 2; k++) s += (darkness(m, size, k ? 6 : i, k ? i : 6) > 0) == !(i & 1) ? 1 : -1;
    return s * 100 / (2 * (size - 16));
}

static int alignment_score(const mapping *m, int size) { // the small 5x5 square near the fourth corner
    int s = 0;
    for (int y = -2; y <= 2; y++)
        for (int x = -2; x <= 2; x++) {
            bool dark = abs(x) == 2 || abs(y) == 2 || (!x && !y);
            int d = darkness(m, size, size - 7 + x, size - 7 + y);
            s += (dark ? d : -d) * (!x && !y ? 3 : 1);
        }
    return s;
}

static bool decode_grid(const mapping *m, int size, struct quirc_data *data) {
    static struct quirc_code c;
    memset(&c, 0, sizeof c);
    c.size = size;
    for (int y = 0, i = 0; y < size; y++)
        for (int x = 0; x < size; x++, i++)
            if (darkness(m, size, x, y) > 0) c.cell_bitmap[i >> 3] |= 1 << (i & 7);
    return quirc_decode(&c, data) == QUIRC_SUCCESS;
}

// The fourth reference point of a code with markers at a (corner), b and c,
// moved by (ox, oy) modules from where a flat, straight-on view would have it.
static mapping map_code(const marker *a, const marker *b, const marker *c, float ox, float oy, int size) {
    float ux = (b->x - a->x) / (size - 7), uy = (b->y - a->y) / (size - 7);
    float vx = (c->x - a->x) / (size - 7), vy = (c->y - a->y) / (size - 7);
    float p[4][2] = {{a->x, a->y}, {b->x, b->y},
                     {b->x + c->x - a->x + ox * ux + oy * vx, b->y + c->y - a->y + ox * uy + oy * vy}, {c->x, c->y}};
    return map_square(p);
}

static scan_result decode_styled(const uint8_t *bw, struct quirc_data *data) {
    marker f[12];
    int n = find_markers(bw, f, 12);
    scan_result r = SCAN_NOTHING;
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++)
            for (int k = 0; k < n; k++) {
                if (i == j || j == k || i == k) continue;
                const marker *a = &f[i], *b = &f[j], *c = &f[k];
                float ux = b->x - a->x, uy = b->y - a->y, vx = c->x - a->x, vy = c->y - a->y;
                float lu = sqrtf(ux * ux + uy * uy), lv = sqrtf(vx * vx + vy * vy), m = (a->module + b->module + c->module) / 3;
                if (ux * vy - uy * vx < .85f * lu * lv) continue; // not a right angle, or mirrored
                if (lu > 1.35f * lv || lv > 1.35f * lu || lu < 11 * m) continue;
                if (fabsf(a->module - b->module) > .35f * m || fabsf(a->module - c->module) > .35f * m) continue;

                int size = 0, best = 55;
                for (int s = 21; s <= 57; s += 4) { // versions 1 to 10
                    mapping t = map_code(a, b, c, 0, 0, s);
                    int score = timing_score(&t, s);
                    if (score > best) { best = score; size = s; }
                }
                if (!size) continue;
                r = SCAN_UNREADABLE;
                mapping g = map_code(a, b, c, 0, 0, size);
                if (decode_grid(&g, size, data)) return SCAN_OK;
                if (size == 21) continue; // has no alignment square
                float ox = 0, oy = 0;
                int top = -(1 << 30);
                for (float y = -3; y <= 3; y += .5f)
                    for (float x = -3; x <= 3; x += .5f) {
                        g = map_code(a, b, c, x, y, size);
                        int s = alignment_score(&g, size);
                        if (s > top) { top = s; ox = x; oy = y; }
                    }
                g = map_code(a, b, c, ox, oy, size);
                if (decode_grid(&g, size, data)) return SCAN_OK;
            }
    return r;
}

scan_result scan_frame(const uint16_t *frame, int mode, const char **text, int *len) {
    static struct quirc_code code;
    static struct quirc_data data;
    enlarge(frame, mode & 1 ? 255 : 0);
    uint8_t *img = quirc_begin(qr, NULL, NULL);
    if (mode < 2) local_threshold(img, 48, 6);
    else if (mode < 4) local_threshold(img, 14, 2);
    else memcpy(img, big, N * N);
    scan_result r = mode < 4 ? decode_styled(img, &data) : SCAN_NOTHING;
    quirc_end(qr);
    if (r == SCAN_OK) {
        *text = (const char *)data.payload;
        *len = data.payload_len;
        return r;
    }
    for (int i = 0; i < quirc_count(qr); i++) {
        quirc_extract(qr, i, &code);
        if (quirc_decode(&code, &data)) { r = SCAN_UNREADABLE; continue; }
        *text = (const char *)data.payload;
        *len = data.payload_len;
        return SCAN_OK;
    }
    return r;
}

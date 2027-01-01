#include "scan.h"
#include "quirc.h"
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

scan_result scan_frame(const uint16_t *frame, int mode, const char **text, int *len) {
    static struct quirc_code code;
    static struct quirc_data data;
    enlarge(frame, mode & 1 ? 255 : 0);
    uint8_t *img = quirc_begin(qr, NULL, NULL);
    if (mode >= 4) local_threshold(img, 48, 6);
    else if (mode >= 2) local_threshold(img, 14, 2);
    else memcpy(img, big, N * N);
    quirc_end(qr);
    scan_result r = SCAN_NOTHING;
    for (int i = 0; i < quirc_count(qr); i++) {
        quirc_extract(qr, i, &code);
        if (quirc_decode(&code, &data)) { r = SCAN_UNREADABLE; continue; }
        *text = (const char *)data.payload;
        *len = data.payload_len;
        return SCAN_OK;
    }
    return r;
}

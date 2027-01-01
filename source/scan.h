// Finds a QR code in the middle of a 400x240 RGB565 camera picture.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define SCAN_W 400
#define SCAN_H 240
#define SCAN_MODES 6

typedef enum { SCAN_NOTHING, SCAN_UNREADABLE, SCAN_OK } scan_result;

bool scan_init(void);
void scan_free(void);
// Each mode looks at the picture differently; call with 0..SCAN_MODES-1 in turn.
// Even modes: dark code on light. Odd modes: light on dark (Android's dark theme).
// 0-1: for uneven light and glow. 2-3: for blurred codes. 4-5: as is.
scan_result scan_frame(const uint16_t *frame, int mode, const char **text, int *len);

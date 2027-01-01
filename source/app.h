// Interface and behaviour, independent of the console.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { K_UP = 1, K_DOWN = 2, K_LEFT = 4, K_RIGHT = 8, K_A = 16, K_B = 32, K_START = 64, K_L = 128, K_R = 256, K_SELECT = 512, K_X = 1024 } app_key;

typedef struct { int x, y, w, h, style, act, arg, slot; char label[72], sub[40]; } button;
extern button btns[10];
extern int btn_count, btn_focus;

bool app_init(void);
void app_free(void);
void app_keys(uint32_t down);
void app_touch(int x, int y);      // stylus down
void app_touch_move(int x, int y); // still down
void app_touch_up(void);
bool app_wants_camera(void);
void app_camera(const uint16_t *frame); // 400x240 RGB565, the middle of the camera picture
void app_show_picture(const uint16_t *frame); // only shows it
void app_camera_error(void);
void app_tick(void);                    // about every two seconds: follows the live connection
void app_draw(void);                    // redraws both surfaces
extern bool app_dirty, app_quit;

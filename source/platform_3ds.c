#include "app.h"
#include "gfx.h"
#include "net.h"
#include "platform.h"
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The camera's full resolution. Only the middle 400x240 is used, pixel for
// pixel, which works like a 1.6x zoom: codes stay large at a distance where
// the fixed-focus lens is sharp.
#define CAM_W 640
#define CAM_H 480
#define FRAME_BYTES (CAM_W * CAM_H * 2)

u32 __stacksize__ = 128 * 1024; // quirc needs more than the 32 KB default

static u16 *frame, view[400 * SCR_H];
static bool cam_open;

// ---- Settings --------------------------------------------------------------

bool pl_slot_read(int i, void *out) { return R_SUCCEEDED(CFG_GetConfigInfoBlk8(sizeof(wifi_slot), SLOT_BLK + i, out)); }
bool pl_slot_write(int i, const void *in) { return R_SUCCEEDED(CFG_SetConfigInfoBlk8(sizeof(wifi_slot), SLOT_BLK + i, in)); }
bool pl_commit(void) { return R_SUCCEEDED(CFG_UpdateConfigSavegame()); }

// ---- Keyboard --------------------------------------------------------------

bool pl_keyboard(kb_kind kind, const char *hint, char *buf, size_t cap) {
    static SwkbdState kb;
    char out[128] = "";
    swkbdInit(&kb, kind == KB_TEXT ? SWKBD_TYPE_WESTERN : SWKBD_TYPE_NUMPAD, 2, cap - 1);
    swkbdSetHintText(&kb, hint);
    swkbdSetInitialText(&kb, buf);
    if (kind == KB_IP) swkbdSetNumpadKeys(&kb, L'.', 0);
    SwkbdButton b = swkbdInputText(&kb, out, sizeof out);
    app_dirty = true;
    if (b != SWKBD_BUTTON_CONFIRM || strlen(out) >= cap) return false;
    strcpy(buf, out);
    return true;
}

// ---- Connection test -------------------------------------------------------

// Connects with one access point mask and reports the network actually reached.
static bool connect_with(u8 mask, char ssid[33], u32 *code) {
    static acuConfig conf;
    Handle done = 0;
    u32 status = 0;
    bool ok = false;
    if (R_FAILED(acInit())) return false;
    if (R_SUCCEEDED(svcCreateEvent(&done, RESET_ONESHOT)) && R_SUCCEEDED(ACU_CreateDefaultConfig(&conf)) &&
        R_SUCCEEDED(ACU_SetNetworkArea(&conf, 2)) && R_SUCCEEDED(ACU_SetAllowApType(&conf, mask)) &&
        R_SUCCEEDED(ACU_SetRequestEulaVersion(&conf)) && R_SUCCEEDED(ACU_ConnectAsync(&conf, done))) {
        svcWaitSynchronization(done, 30000000000LL);
        ok = R_SUCCEEDED(ACU_GetStatus(&status)) && status == 3; // 3 = internet
        if (ok) ACU_GetSSID(ssid);
        else ACU_GetLastErrorCode(code);
    }
    if (done) svcCloseHandle(done);
    acExit();
    return ok;
}

bool pl_test_connection(int slot, char *msg, size_t cap) {
    static wifi_slot s;
    char want[33];
    u32 code = 0;
    if (!pl_slot_read(slot, &s)) { snprintf(msg, cap, "The 3DS could not start the test."); return false; }
    slot_name(&s, want);
    // Luma3DS counts the slot bits from 0, libctru's header from 1. Try both
    // and only trust the one that reached the network we asked for.
    for (int first = 0; first < 2; first++) {
        char got[64] = "";
        u32 c = 0;
        if (connect_with(1 << (slot + first), got, &c) && !strncmp(got, want, 32)) {
            snprintf(msg, cap, "Connected to %s.", want);
            return true;
        }
        if (!code) code = c;
    }
    snprintf(msg, cap, "Check the password and that the network is in range and on 2.4 GHz. Code %03lu-%04lu.",
             (unsigned long)(code / 10000), (unsigned long)(code % 10000));
    return false;
}

bool pl_restart(void) { return R_SUCCEEDED(APT_HardwareResetAsync()); }

// ---- Screens ---------------------------------------------------------------

void pl_present(void) {
    memcpy(gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL), top.px, 400 * SCR_H * 2);
    memcpy(gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL), bottom.px, 320 * SCR_H * 2);
    gfxFlushBuffers();
    gfxSwapBuffers();
    gspWaitForVBlank();
}

// ---- Camera ----------------------------------------------------------------

static bool camera_open(void) {
    if (R_FAILED(camInit())) return false;
    cam_open = true;
    if (R_FAILED(CAMU_SetSize(SELECT_OUT1, SIZE_VGA, CONTEXT_A)) ||
        R_FAILED(CAMU_SetOutputFormat(SELECT_OUT1, OUTPUT_RGB_565, CONTEXT_A))) return false;
    CAMU_SetNoiseFilter(SELECT_OUT1, true);
    CAMU_SetAutoExposure(SELECT_OUT1, true);
    CAMU_SetAutoWhiteBalance(SELECT_OUT1, true);
    CAMU_SetTrimming(PORT_CAM1, false);
    return R_SUCCEEDED(CAMU_Activate(SELECT_OUT1));
}
static void camera_close(void) {
    if (!cam_open) return;
    CAMU_Activate(SELECT_NONE);
    camExit();
    cam_open = false;
}
static bool camera_grab(void) {
    u32 unit;
    Handle done = 0;
    bool ok = false;
    if (R_FAILED(CAMU_GetMaxBytes(&unit, CAM_W, CAM_H))) return false;
    CAMU_SetTransferBytes(PORT_CAM1, unit, CAM_W, CAM_H);
    CAMU_ClearBuffer(PORT_CAM1);
    CAMU_StartCapture(PORT_CAM1);
    if (R_SUCCEEDED(CAMU_SetReceiving(&done, frame, PORT_CAM1, FRAME_BYTES, (s16)unit))) {
        // A timeout is not a failure code, so compare with 0.
        ok = svcWaitSynchronization(done, 300000000LL) == 0;
        svcCloseHandle(done);
    }
    CAMU_StopCapture(PORT_CAM1);
    for (int y = 0; ok && y < SCR_H; y++)
        memcpy(view + y * 400, frame + (y + (CAM_H - SCR_H) / 2) * CAM_W + (CAM_W - 400) / 2, 800);
    return ok;
}

static void on_apt(APT_HookType t, void *p) {
    (void)p;
    if (t == APTHOOK_ONSUSPEND || t == APTHOOK_ONSLEEP) camera_close(); // reopened by the main loop
    if (t == APTHOOK_ONRESTORE || t == APTHOOK_ONWAKEUP) app_dirty = true;
}

// ---- Main loop -------------------------------------------------------------

int main(void) {
    static const struct { u32 from; app_key to; } map[] = {
        {KEY_UP, K_UP}, {KEY_DOWN, K_DOWN}, {KEY_LEFT, K_LEFT}, {KEY_RIGHT, K_RIGHT}, {KEY_A, K_A}, {KEY_B, K_B},
        {KEY_START, K_START}, {KEY_L, K_L}, {KEY_R, K_R}, {KEY_SELECT, K_SELECT}};
    gfxInit(GSP_RGB565_OES, GSP_RGB565_OES, false);
    osSetSpeedupEnable(true); // faster scanning on New 3DS models
    bool cfg = R_SUCCEEDED(cfguInit());
    frame = malloc(FRAME_BYTES);
    aptHookCookie hook;
    aptHook(&hook, on_apt, NULL);

    if (frame && app_init()) {
        int misses = 0;
        while (aptMainLoop() && !app_quit) {
            hidScanInput();
            u32 k = hidKeysDown(), keys = 0;
            for (size_t i = 0; i < sizeof map / sizeof *map; i++) if (k & map[i].from) keys |= map[i].to;
            if (k & KEY_TOUCH) {
                touchPosition t;
                hidTouchRead(&t);
                app_touch(t.px, t.py);
            } else if (keys) app_keys(keys);

            if (app_wants_camera()) {
                if (app_dirty) { app_draw(); pl_present(); }
                if (!cam_open) { misses = 0; if (!camera_open()) { camera_close(); app_camera_error(); } }
                else if (camera_grab()) { misses = 0; app_camera(view); }
                else if (++misses > 20) { camera_close(); app_camera_error(); }
            } else camera_close();

            if (app_dirty) { app_draw(); pl_present(); }
            else gspWaitForVBlank();
        }
    }
    camera_close();
    app_free();
    aptUnhook(&hook);
    free(frame);
    if (cfg) cfguExit();
    gfxExit();
    return 0;
}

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

// Per 3dbrew: 1, 2 or 4 for the first, second or third connection, 0 for none.
static int active_mask(void) {
    u32 status = 0, wifi = 0;
    if (R_FAILED(ACU_GetStatus(&status)) || status != 3 || R_FAILED(ACU_GetWifiStatus(&wifi))) return 0;
    return wifi & 7;
}
int pl_active_slot(void) {
    if (R_FAILED(acInit())) return -1;
    int m = active_mask();
    acExit();
    return m == 1 ? 0 : m == 2 ? 1 : m == 4 ? 2 : -1;
}

int pl_signal(void) { int s = osGetWifiStrength(); return s > 3 ? 3 : s; }

// CloseAsync (8) ends our own connection, CloseAllAsync (0x19) every one.
static Result ac_close(u16 command) {
    Handle done = 0;
    Result r = svcCreateEvent(&done, RESET_ONESHOT);
    if (R_FAILED(r)) return r;
    u32 *cmd = getThreadCommandBuffer();
    cmd[0] = IPC_MakeHeader(command, 0, 4);
    cmd[1] = IPC_Desc_CurProcessId();
    cmd[3] = IPC_Desc_SharedHandles(1);
    cmd[4] = done;
    r = svcSendSyncRequest(*acGetSessionHandle());
    if (R_SUCCEEDED(r)) r = cmd[1];
    if (R_SUCCEEDED(r)) svcWaitSynchronization(done, 5000000000LL);
    svcCloseHandle(done);
    return r;
}

static bool wait_mask(int want, int tenths) { // the status follows a moment after the event
    for (int i = 0; i < tenths; i++) {
        if (active_mask() == want) return true;
        svcSleepThread(100000000LL);
    }
    return false;
}

static bool ac_held; // closing the session would also end a connection made with it

void pl_disconnect(void) { if (ac_held) ac_close(0x8); }

static Result ac_setting(u16 command, int slot) { // ac:i; slot -1 = command without a parameter
    u32 *cmd = getThreadCommandBuffer();
    cmd[0] = IPC_MakeHeader(command, slot >= 0, 0);
    cmd[1] = slot;
    Result r = svcSendSyncRequest(*acGetSessionHandle());
    return R_SUCCEEDED(r) ? (Result)cmd[1] : r;
}

void pl_quiet_network(const bool empty[3]) {
    u32 status = 0;
    Result removed[3] = {0}, flushed = 0;
    if (!ac_held && R_FAILED(acInit())) return;
    ac_held = true;
    ac_close(0x8);
    ACU_GetStatus(&status);
    if (status != 1) { ac_close(0x19); wait_mask(0, 30); }
    svcSleepThread(500000000LL); // let it finish saving
    bool any = false;
    for (int i = 0; i < 3; i++) if (empty[i]) { removed[i] = ac_setting(0x403, i); any = true; } // RemoveNetworkSetting
    if (any) flushed = ac_setting(0x404, -1); // FlushNetworkSetting
    FILE *f = fopen(SD_ROOT "/wifi-qr/connection-test.txt", "a");
    if (f) {
        fprintf(f, "before restart: status %lu, remove %08lX %08lX %08lX, flush %08lX\n", (unsigned long)status,
                (unsigned long)removed[0], (unsigned long)removed[1], (unsigned long)removed[2], (unsigned long)flushed);
        fclose(f);
    }
}

bool pl_connect(int slot, char *msg, size_t cap) {
    static acuConfig conf;
    const int want = 1 << slot;
    Handle done = 0;
    u32 code = 0, detail = 0, status = 0;
    Result closed = 0, closed_all = 0, r, waited = -1;
    snprintf(msg, cap, "The 3DS could not start connecting.");
    if (!ac_held && R_FAILED(acInit())) return false;
    ac_held = true;

    if (active_mask() == want) { // the best proof there is, so leave it alone
        snprintf(msg, cap, "The 3DS is online through this connection right now.");
        return true;
    }
    // A second connection cannot be opened next to a running one.
    ACU_GetStatus(&status);
    if (status != 1) {
        closed = ac_close(0x8);
        if (!wait_mask(0, 10)) { closed_all = ac_close(0x19); wait_mask(0, 30); }
    }
    bool ok = false;
    r = svcCreateEvent(&done, RESET_ONESHOT);
    if (R_SUCCEEDED(r)) r = ACU_CreateDefaultConfig(&conf);
    if (R_SUCCEEDED(r)) r = ACU_SetNetworkArea(&conf, 2);
    if (R_SUCCEEDED(r)) r = ACU_SetAllowApType(&conf, want);
    if (R_SUCCEEDED(r)) r = ACU_SetRequestEulaVersion(&conf);
    if (R_SUCCEEDED(r)) r = ACU_ConnectAsync(&conf, done);
    if (R_SUCCEEDED(r)) {
        waited = svcWaitSynchronization(done, 30000000000LL);
        ok = wait_mask(want, waited ? 1 : 50);
        for (int i = 0; ok && i < 20 && !osGetWifiStrength(); i++) svcSleepThread(100000000LL); // measured a moment later
    }
    if (!ok) { ACU_GetLastErrorCode(&code); ACU_GetLastDetailErrorCode(&detail); }
    u32 end = 0, wifi = 0;
    ACU_GetStatus(&end);
    ACU_GetWifiStatus(&wifi);
    if (done) svcCloseHandle(done);
    if (!ok) ac_close(0x8);

    // No names or passwords in here, so it can be shared.
    FILE *f = fopen(SD_ROOT "/wifi-qr/connection-test.txt", "a");
    if (f) {
        fprintf(f, "connection %d: %s, status %lu, close %08lX %08lX, connect %08lX, wait %08lX, end %lu/%lu, error %lu/%lu\n",
                slot + 1, ok ? "ok" : "failed", (unsigned long)status, (unsigned long)closed, (unsigned long)closed_all,
                (unsigned long)r, (unsigned long)waited, (unsigned long)end, (unsigned long)wifi, (unsigned long)code,
                (unsigned long)detail);
        fclose(f);
    }
    if (ok) snprintf(msg, cap, "The 3DS connected to the internet with it.");
    else if (code)
        snprintf(msg, cap, "Check that the network is in range, on 2.4 GHz, and the password is right. Error %03lu-%04lu.",
                 (unsigned long)(code / 10000), (unsigned long)(code % 10000));
    else snprintf(msg, cap, "Check that the network is in range, on 2.4 GHz, and the password is right.");
    return ok;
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
        {KEY_START, K_START}, {KEY_L, K_L}, {KEY_R, K_R}, {KEY_SELECT, K_SELECT}, {KEY_X, K_X}};
    gfxInit(GSP_RGB565_OES, GSP_RGB565_OES, false);
    osSetSpeedupEnable(true); // faster scanning on New 3DS models
    bool cfg = R_SUCCEEDED(cfguInit());
    frame = malloc(FRAME_BYTES);
    aptHookCookie hook;
    aptHook(&hook, on_apt, NULL);

    if (frame && app_init()) {
        int misses = 0;
        u64 last = osGetTime();
        while (aptMainLoop() && !app_quit) {
            hidScanInput();
            u32 k = hidKeysDown(), keys = 0;
            for (size_t i = 0; i < sizeof map / sizeof *map; i++) if (k & map[i].from) keys |= map[i].to;
            if (k & KEY_TOUCH) {
                touchPosition t;
                hidTouchRead(&t);
                app_touch(t.px, t.py);
            } else if (hidKeysHeld() & KEY_TOUCH) {
                touchPosition t;
                hidTouchRead(&t);
                app_touch_move(t.px, t.py);
            } else if (hidKeysUp() & KEY_TOUCH) app_touch_up();
            else if (keys) app_keys(keys);

            if (app_wants_camera()) {
                if (app_dirty) { app_draw(); pl_present(); }
                if (!cam_open) { misses = 0; if (!camera_open()) { camera_close(); app_camera_error(); } }
                else if (camera_grab()) { misses = 0; app_camera(view); }
                else if (++misses > 20) { camera_close(); app_camera_error(); }
            } else camera_close();

            if (osGetTime() - last > 2000) { app_tick(); last = osGetTime(); }
            if (app_dirty) { app_draw(); pl_present(); }
            else gspWaitForVBlank();
        }
    }
    camera_close();
    if (ac_held) acExit();
    app_free();
    aptUnhook(&hook);
    free(frame);
    if (cfg) cfguExit();
    gfxExit();
    return 0;
}

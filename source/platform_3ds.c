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

// ---- Experiment: changing the network service's own copy ---------------------
//
// ac:i edits one connection at a time in a work area: load, change field by
// field, then "update" puts it into the service's copy. Until then nothing has
// happened, so any failing step can simply stop. We do not ask it to save:
// our version is already in the settings.

typedef struct { u16 set; u16 size; u32 value; const void *data; } live_field; // size 0 = a number

// A service refuses a request whose text buffer has an unexpected number,
// before it does anything. The numbers are not documented, so find them.
#define WRONG_FORM ((Result)0xD9001830)
static u8 live_buffer;

static Result live_set(const live_field *f) {
    u32 *cmd = getThreadCommandBuffer();
    Result r = 0;
    for (int attempt = 0; attempt < (f->size ? 16 : 1); attempt++) {
        int id = (live_buffer + attempt) & 15; // the one that worked last comes first
        if (f->size) {
            cmd[0] = IPC_MakeHeader(f->set, 0, 2);
            cmd[1] = IPC_Desc_StaticBuffer(f->size, id);
            cmd[2] = (u32)f->data;
        } else {
            cmd[0] = IPC_MakeHeader(f->set, 1, 0);
            cmd[1] = f->value;
        }
        r = svcSendSyncRequest(*acGetSessionHandle());
        if (R_SUCCEEDED(r)) r = cmd[1];
        if (f->size && R_SUCCEEDED(r)) live_buffer = id;
        if (r != WRONG_FORM) break;
    }
    return r;
}

// Every "set" command has its "get" right before it.
static Result live_same(const live_field *f, bool *same) {
    static u8 buf[0x100];
    u32 *cmd = getThreadCommandBuffer(), *st = getThreadStaticBuffers(), keep[2] = {st[0], st[1]};
    memset(buf, 0, sizeof buf);
    cmd[0] = IPC_MakeHeader(f->set - 1, 0, 0);
    st[0] = IPC_Desc_StaticBuffer(f->size ? f->size : sizeof buf, 0);
    st[1] = (u32)buf;
    Result r = svcSendSyncRequest(*acGetSessionHandle());
    if (R_SUCCEEDED(r)) r = cmd[1];
    *same = f->size ? !memcmp(buf, f->data, f->size) : (cmd[2] & 0xFFFF) == (f->value & 0xFFFF);
    st[0] = keep[0]; st[1] = keep[1];
    return r;
}

bool pl_live_update(int slot, const wifi_slot *s) {
    const live_field f[] = {
        {0x40C, 0, 1}, {0x40E, 0, 1}, // in use, set up by hand
        {0x410, 0x20, 0, s->net.ssid}, {0x412, 0, s->net.ssid_len}, {0x414, 0, s->net.enc},
        {0x416, 0x40, 0, s->net.pass}, {0x418, 0x20, 0, s->net.key},
        {0x448, 0, s->dhcp}, {0x44A, 0, s->auto_dns}, {0x44C, 4, 0, s->ip}, {0x44E, 4, 0, s->gateway}, {0x450, 4, 0, s->mask},
        {0x452, 4, 0, s->dns1}, {0x454, 4, 0, s->dns2}, {0x456, 0, 0}, // no remembered access point
        {0x460, 0, s->proxy_enable}, {0x462, 0, s->proxy_auth}, {0x464, 0, s->proxy_port},
        {0x466, 0x30, 0, s->proxy_url}, {0x468, 0x20, 0, s->proxy_user}, {0x46A, 0x20, 0, s->proxy_pass}, {0x46E, 0, s->mtu}};
    const int n = sizeof f / sizeof *f;
    FILE *log = fopen(SD_ROOT "/wifi-qr/connection-test.txt", "a"); // no names or passwords in here
    const bool none[3] = {false, false, false};
    pl_quiet_network(none); // not while the connection is in use
    bool ok = ac_held;
    Result load = ok ? ACI_LoadNetworkSetting(slot) : -1, init = 0, r = 0;
    if (ok && R_FAILED(load)) { init = ac_setting(0x406, 1); ok = R_SUCCEEDED(init); } // an empty place cannot be loaded
    if (log) fprintf(log, "live %d: load %08lX init %08lX\n", slot + 1, (unsigned long)load, (unsigned long)init);
    for (int i = 0; ok && i < n; i++)
        if (R_FAILED(r = live_set(&f[i]))) {
            ok = false;
            if (log) fprintf(log, "  set %03X: %08lX, stopped, nothing changed\n", f[i].set, (unsigned long)r);
        }
    if (log && ok) fprintf(log, "  all set, buffer %d\n", live_buffer);
    if (ok) {
        ok = R_SUCCEEDED(r = ac_setting(0x402, slot));
        if (log) fprintf(log, "  update: %08lX\n", (unsigned long)r);
    }
    if (ok) {
        ok = R_SUCCEEDED(r = ACI_LoadNetworkSetting(slot));
        if (log) fprintf(log, "  load again: %08lX\n", (unsigned long)r);
        for (int i = 0; ok && i < n; i++) {
            bool same;
            r = live_same(&f[i], &same);
            if (R_SUCCEEDED(r) && same) continue;
            if (log) fprintf(log, "  get %03X: %08lX %s\n", f[i].set - 1, (unsigned long)r, same ? "same" : "different");
            // The name must be right. The other "get" numbers are deduced, so only note them.
            if (f[i].set == 0x410) ok = false;
        }
    }
    if (log) { fprintf(log, "  result: %s\n", ok ? "ok" : "failed"); fclose(log); }
    return ok;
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
    if (ok) {
        static wifi_slot saved;
        char got[64] = "", want_name[33];
        ACU_GetSSID(got);
        got[32] = 0;
        if (pl_slot_read(slot, &saved)) slot_name(&saved, want_name); else want_name[0] = 0;
        bool right = !strcmp(got, want_name);
        if ((f = fopen(SD_ROOT "/wifi-qr/connection-test.txt", "a"))) {
            fprintf(f, "  reached the saved network: %s\n", right ? "yes" : "NO, another one");
            fclose(f);
        }
        if (!right) { ok = false; snprintf(msg, cap, "It connected, but to %s. The 3DS still uses the old settings, so it needs a restart.", got); return ok; }
        snprintf(msg, cap, "The 3DS connected to the internet with it.");
    }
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

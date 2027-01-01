#include "app.h"
#include "gfx.h"
#include "platform.h"
#include "qrcodegen.h"
#include "scan.h"
#include "store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define C_NAVY RGB(4, 44, 83)
#define C_PALE RGB(230, 241, 251)
#define C_SOFT RGB(181, 212, 244)
#define C_BG RGB(239, 239, 239)
#define C_INK RGB(44, 44, 44)
#define C_GREY RGB(94, 94, 94)
#define C_LINE RGB(179, 179, 179)
#define C_BLUE RGB(24, 95, 165)
#define C_RED RGB(163, 45, 45)
#define C_WHITE RGB(255, 255, 255)
#define C_GREEN RGB(151, 196, 89)
#define C_DKGREEN RGB(59, 109, 17)

enum { ST_SLOT, ST_ROW, ST_MAIN, ST_PLAIN, ST_DANGER };
enum { S_HOME, S_SD, S_SCAN, S_FOUND, S_KNOWN, S_SWAP, S_NET, S_EDIT, S_BASIC, S_IP, S_PROXY, S_TOOLS, S_ORDER, S_SHARE, S_LOG,
       S_BACKUPS, S_DNS, S_ASK, S_DONE, S_MSG };
enum { A_GO, A_EMPTY, A_LIVE, A_SHARE, A_REPAIR, A_KEEP, A_CONNECT, A_ASK_ONLY, A_ONLY, A_USE_ALL, A_ASK_ALL, A_GRAB, A_SAVE_ORDER, A_TEST_ALL, A_SCAN, A_TYPE, A_NET, A_PAGE, A_SAVE_NEW, A_NEW_SD, A_EVICT, A_USE, A_PARK, A_TEST, A_SHOW, A_COPY,
       A_EDIT, A_SAVE_EDIT, A_KNOWN_UPDATE, A_KNOWN_NEW, A_F_NAME, A_F_PASS, A_F_SEC, A_F_DHCP, A_F_ADDR, A_F_ADNS,
       A_F_PROXY, A_F_HOST, A_F_PORT, A_F_AUTH, A_F_PUSER, A_F_PPASS, A_F_MTU, A_DNS_SET, A_DNS_TYPE, A_BACKUP,
       A_RESTORE, A_IMPORT, A_ASK_DELETE, A_ASK_RESTORE, A_DELETE, A_RESTART, A_QUIT, A_LEAVE_EDIT };

button btns[10];
int btn_count, btn_focus;
bool app_dirty = true, app_quit;

static int screen, page, cur, next_screen, back_screen, evict_for; // evict_for: -1 = new network, else index
static bool show_pass, edit_new, edit_basic;
static char title[128], body[220], toast[120], ask_yes[32], restore_file[40];
static int ask_act;
static bool msg_details; // the message offers the technical details
static int order[SLOT_COUNT], order_before[SLOT_COUNT], held = -1; // changing the order; held = place being moved
static bool dragging, from_home;
static int active = -1;                       // place in use right now
static enum { UNTESTED, WORKS, FAILS } tested[SLOT_COUNT];
#define QR_VERSION 12 // enough for the longest name and password
static uint8_t qr_code[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_VERSION)];
static wifi_slot ed;
static struct { char ssid[80], pass[80]; int enc; } eb; // basic fields being edited
static wifi_creds found;
static int scan_mode, scan_quiet;
static uint16_t cam[400 * SCR_H];
static bool cam_ok;

static void build(void);
static void save_photo(void);

static void go(int s) {
    screen = s;
    btn_focus = 0;
    held = -1;
    dragging = false;
    if (s == S_HOME || s == S_SD || s == S_BACKUPS) page = 0;
    if (s == S_HOME) { store_want = -1; active = pl_active_slot(); }
    if (s == S_SCAN) { cam_ok = false; *toast = 0; scan_mode = scan_quiet = 0; }
    build();
}
static void message(const char *t, const char *b, int then) {
    snprintf(title, sizeof title, "%s", t);
    snprintf(body, sizeof body, "%s", b);
    next_screen = then;
    msg_details = false;
    go(S_MSG);
}
static void with_details(void) { msg_details = true; build(); }
static void ask(const char *t, const char *b, const char *yes, int act, int back) {
    snprintf(title, sizeof title, "%s", t);
    snprintf(body, sizeof body, "%s", b);
    snprintf(ask_yes, sizeof ask_yes, "%s", yes);
    ask_act = act;
    back_screen = back;
    go(S_ASK);
}
static void say(const char *t) { snprintf(toast, sizeof toast, "%s", t); }

// Shows the error, or the "saved" screen offering a restart.
static void finish(const char *err, const char *ok_title, bool slot_changed) {
    if (err) { message("That did not work", err, S_HOME); return; }
    if (!slot_changed) { say(ok_title); go(S_HOME); return; }
    snprintf(title, sizeof title, "%s", ok_title);
    go(S_DONE);
}

// ---- Buttons ---------------------------------------------------------------

static button *add(int x, int y, int w, int h, int style, int act, int arg, const char *label, const char *sub) {
    button *b = &btns[btn_count++];
    *b = (button){.x = x, .y = y, .w = w, .h = h, .style = style, .act = act, .arg = arg};
    snprintf(b->label, sizeof b->label, "%s", label);
    snprintf(b->sub, sizeof b->sub, "%s", sub ? sub : "");
    return b;
}
static void row(int *y, int h, int style, int act, int arg, const char *label, const char *sub) {
    add(8, *y, 304, h, style, act, arg, label, sub);
    *y += h + 4;
}
static void ip_str(const uint8_t *ip, char out[24]) { snprintf(out, 24, "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]); }
static const char *onoff(bool b) { return b ? "On" : "Off"; }

static int in_slot(int slot) { // index in nets, or -1 if the place is empty
    for (int i = 0; i < net_count; i++) if (nets[i].slot == slot) return i;
    return -1;
}
static const char *slot_state(int slot) {
    return in_slot(slot) < 0 ? store_aside(slot) >= 0 ? "Waiting on SD card" : "Tap to add" : store_dirty[slot] ? "Restart needed" : slot == active ? "Connected"
         : tested[slot] == WORKS ? "Works" : tested[slot] == FAILS ? "No connection" : "Not tested";
}
// Name of what is in a place, or waiting for it. False if the place is empty.
static bool place_name(int slot, char out[33]) {
    int n = in_slot(slot), w = store_aside(slot);
    strcpy(out, "None");
    if (n >= 0 || w >= 0) slot_name(&nets[n >= 0 ? n : w].data, out);
    return n >= 0;
}
static int home_of(int i) { return nets[i].slot >= 0 ? S_HOME : S_SD; }

static int pages_of(int n, int per) { return n ? (n + per - 1) / per : 1; }

static void build(void) {
    char a[40], t[72];
    int y = 8;
    btn_count = 0;
    switch (screen) {
    case S_HOME: { // the same three places, in the same order, as in System Settings
        row(&y, 40, ST_MAIN, A_SCAN, 0, "Scan QR code", NULL);
        for (int i = 0; i < SLOT_COUNT; i++) {
            bool here = place_name(i, a);
            snprintf(t, sizeof t, "Connection %d \u00b7 %s", i + 1, slot_state(i));
            add(8, y, 304, 44, ST_SLOT, here ? A_NET : store_aside(i) >= 0 ? A_ASK_ALL : A_EMPTY, here ? in_slot(i) : i, a, t)->slot = i;
            y += 48;
        }
        int sd = 0;
        for (int i = 0; i < net_count; i++) sd += nets[i].slot < 0;
        snprintf(t, sizeof t, "SD card (%d)", sd);
        add(8, 200, 98, 32, ST_PLAIN, A_GO, S_SD, t, NULL);
        if (store_only_active()) add(111, 200, 98, 32, ST_MAIN, A_ASK_ALL, 0, "Use all again", NULL);
        else add(111, 200, 98, 32, ST_PLAIN, A_TYPE, 0, "Type it in", NULL);
        add(214, 200, 98, 32, ST_PLAIN, A_GO, S_TOOLS, "Tools", NULL);
        break;
    }
    case S_SD: {
        int first = 0;
        while (first < net_count && nets[first].slot >= 0) first++;
        int pages = pages_of(net_count - first, 4);
        if (page >= pages) page = pages - 1;
        for (int i = first + page * 4; i < net_count && i < first + page * 4 + 4; i++) {
            slot_name(&nets[i].data, a);
            row(&y, 38, ST_ROW, A_NET, i, a, NULL);
        }
        if (pages > 1) {
            snprintf(t, sizeof t, "More (%d/%d)", page + 1, pages);
            add(162, 198, 150, 34, ST_PLAIN, A_PAGE, 0, t, NULL);
        }
        add(8, 198, pages > 1 ? 150 : 304, 34, ST_PLAIN, A_GO, S_HOME, "Back", NULL);
        break;
    }
    case S_SCAN:
        add(8, 160, 304, 34, ST_ROW, A_TYPE, 0, "Type it in instead", NULL);
        add(8, 198, 304, 34, ST_PLAIN, A_GO, S_HOME, "Back", NULL);
        break;
    case S_FOUND:
        y = 84;
        if (store_free_slot() >= 0) row(&y, 46, ST_MAIN, A_SAVE_NEW, 0, "Save network", NULL);
        else {
            row(&y, 46, ST_MAIN, A_SAVE_NEW, 0, "Use on this 3DS", NULL);
            row(&y, 34, ST_ROW, A_NEW_SD, 0, "Keep on SD card for later", NULL);
        }
        add(8, 198, 304, 34, ST_PLAIN, A_SCAN, 0, "Scan again", NULL);
        break;
    case S_KNOWN:
        y = 84;
        row(&y, 46, ST_MAIN, A_KNOWN_UPDATE, 0, "Update password", NULL);
        row(&y, 34, ST_ROW, A_KNOWN_NEW, 0, "Add as a separate network", NULL);
        add(8, 198, 304, 34, ST_PLAIN, A_GO, S_HOME, "Cancel", NULL);
        break;
    case S_SWAP:
        y = 80;
        for (int i = 0; i < net_count; i++)
            if (nets[i].slot >= 0) {
                slot_name(&nets[i].data, a);
                snprintf(t, sizeof t, "Connection %d", nets[i].slot + 1);
                add(8, y, 304, 34, ST_SLOT, A_EVICT, nets[i].slot, a, t)->slot = nets[i].slot;
                y += 38;
            }
        add(8, 198, 304, 34, ST_PLAIN, A_GO, S_HOME, "Cancel", NULL);
        break;
    case S_NET: {
        bool rdy = nets[cur].slot >= 0;
        if (rdy) {
            bool on = nets[cur].slot == active && !store_dirty[active];
            if (store_dirty[nets[cur].slot]) row(&y, 36, ST_MAIN, A_LIVE, 0, "Try without restart", NULL);
            else row(&y, 36, ST_MAIN, A_CONNECT, 0, on ? "Connected" : "Connect now", NULL);
            row(&y, 34, ST_ROW, A_SHARE, 0, "Share as QR code", NULL);
            add(8, y, 150, 34, ST_ROW, A_ASK_ONLY, 0, "Only use this one", NULL);
            add(162, y, 150, 34, ST_ROW, A_TEST, 0, "Test connection", NULL);
            y += 38;
            add(8, y, 150, 34, ST_ROW, A_EDIT, 0, "Edit", NULL);
            add(162, y, 150, 34, ST_ROW, A_SHOW, 0, show_pass ? "Hide password" : "Show password", NULL);
            y += 38;
            add(8, y, 150, 34, ST_ROW, A_COPY, 0, "Copy to SD card", NULL);
            add(162, y, 150, 34, ST_ROW, A_PARK, 0, "Move to SD card", NULL);
        } else {
            row(&y, 36, ST_MAIN, A_USE, 0, "Use on this 3DS", NULL);
            row(&y, 34, ST_ROW, A_SHARE, 0, "Share as QR code", NULL);
            row(&y, 34, ST_ROW, A_EDIT, 0, "Edit", NULL);
            row(&y, 34, ST_ROW, A_SHOW, 0, show_pass ? "Hide password" : "Show password", NULL);
            row(&y, 34, ST_ROW, A_COPY, 0, "Make a copy", NULL);
        }
        add(8, 200, 150, 32, ST_PLAIN, A_GO, home_of(cur), "Back", NULL);
        add(162, 200, 150, 32, ST_DANGER, A_ASK_DELETE, 0, "Delete", NULL);
        break;
    }
    case S_EDIT:
        row(&y, 42, ST_ROW, A_GO, S_BASIC, "Name and password", enc_name(eb.enc));
        row(&y, 42, ST_ROW, A_GO, S_IP, "IP address and DNS", ed.dhcp && ed.auto_dns ? "Automatic" : "Custom");
        row(&y, 42, ST_ROW, A_GO, S_PROXY, "Proxy and MTU", ed.proxy_enable ? "Proxy on" : "Proxy off");
        add(8, 198, 150, 34, ST_PLAIN, A_LEAVE_EDIT, 0, "Cancel", NULL);
        add(162, 198, 150, 34, ST_MAIN, A_SAVE_EDIT, 0, "Save", NULL);
        break;
    case S_BASIC:
        row(&y, 38, ST_ROW, A_F_NAME, 0, "Name", eb.ssid[0] ? eb.ssid : "Not set");
        if (eb.enc) row(&y, 38, ST_ROW, A_F_PASS, 0, "Password", eb.pass[0] ? "Change" : "Not set");
        row(&y, 38, ST_ROW, A_F_SEC, 0, "Security", enc_name(eb.enc));
        add(8, 198, 304, 34, ST_MAIN, A_GO, S_EDIT, "Done", NULL);
        break;
    case S_IP: {
        static const char *names[] = {"IP address", "Gateway", "Subnet mask", "DNS 1", "DNS 2"};
        row(&y, 26, ST_ROW, A_F_DHCP, 0, "Automatic IP address", onoff(ed.dhcp));
        for (int i = 0; i < 3 && !ed.dhcp; i++) {
            ip_str(ed.ip + 4 * i, a);
            row(&y, 26, ST_ROW, A_F_ADDR, i, names[i], a);
        }
        if (ed.dhcp) row(&y, 26, ST_ROW, A_F_ADNS, 0, "Automatic DNS", onoff(ed.auto_dns));
        for (int i = 3; i < 5 && !ed.auto_dns; i++) {
            ip_str(ed.ip + 4 * i, a);
            row(&y, 26, ST_ROW, A_F_ADDR, i, names[i], a);
        }
        add(8, 200, 304, 32, ST_MAIN, A_GO, S_EDIT, "Done", NULL);
        break;
    }
    case S_PROXY:
        row(&y, 23, ST_ROW, A_F_PROXY, 0, "Use a proxy", onoff(ed.proxy_enable));
        if (ed.proxy_enable) {
            snprintf(a, sizeof a, "%.22s", ed.proxy_url);
            row(&y, 23, ST_ROW, A_F_HOST, 0, "Server", a[0] ? a : "Not set");
            snprintf(a, sizeof a, "%u", ed.proxy_port);
            row(&y, 23, ST_ROW, A_F_PORT, 0, "Port", a);
            row(&y, 23, ST_ROW, A_F_AUTH, 0, "Needs a login", onoff(ed.proxy_auth));
            if (ed.proxy_auth) {
                snprintf(a, sizeof a, "%.22s", ed.proxy_user);
                row(&y, 23, ST_ROW, A_F_PUSER, 0, "User name", a[0] ? a : "Not set");
                row(&y, 23, ST_ROW, A_F_PPASS, 0, "Password", ed.proxy_pass[0] ? "Change" : "Not set");
            }
        }
        snprintf(a, sizeof a, "%u", ed.mtu);
        row(&y, 23, ST_ROW, A_F_MTU, 0, "MTU", a);
        add(8, 202, 304, 30, ST_MAIN, A_GO, S_EDIT, "Done", NULL);
        break;
    case S_TOOLS:
        row(&y, 32, ST_ROW, A_TEST_ALL, 0, "Test all 3 connections", NULL);
        row(&y, 32, ST_ROW, A_BACKUP, 0, "Back up all networks", NULL);
        row(&y, 32, ST_ROW, A_GO, S_BACKUPS, "Restore a backup", NULL);
        row(&y, 32, ST_ROW, A_IMPORT, 0, "Import from WifiManager", NULL);
        row(&y, 32, ST_ROW, A_GO, S_DNS, "Change DNS for all networks", NULL);
        add(8, 198, 304, 34, ST_PLAIN, A_GO, S_HOME, "Back", NULL);
        break;
    case S_ORDER: // same rows as the home screen, so picking one up there does not make them jump
        y = 52;
        for (int i = 0; i < SLOT_COUNT; i++) {
            place_name(order[i], a);
            snprintf(t, sizeof t, order[i] == i ? "Connection %d" : "Was Connection %d", order[i] + 1);
            add(8, y, 304, 44, ST_SLOT, A_GRAB, i, a, t)->slot = i;
            y += 48;
        }
        add(8, 200, 150, 32, ST_PLAIN, A_GO, S_HOME, "Cancel", NULL);
        add(162, 200, 150, 32, ST_MAIN, A_SAVE_ORDER, 0, "Save", NULL);
        break;
    case S_BACKUPS: {
        int pages = pages_of(backup_count, 4);
        if (page >= pages) page = pages - 1;
        for (int i = page * 4; i < backup_count && i < page * 4 + 4; i++) {
            const char *d = strchr(backups[i], '-') + 1;
            snprintf(t, sizeof t, "%.4s-%.2s-%.2s  %.2s:%.2s", d, d + 4, d + 6, d + 9, d + 11);
            row(&y, 34, ST_ROW, A_ASK_RESTORE, i, t, backups[i][0] == 'a' ? "Automatic" : "Made by you");
        }
        if (pages > 1) {
            snprintf(t, sizeof t, "More (%d/%d)", page + 1, pages);
            add(162, 198, 150, 34, ST_PLAIN, A_PAGE, 0, t, NULL);
        }
        add(8, 198, pages > 1 ? 150 : 304, 34, ST_PLAIN, A_GO, S_TOOLS, "Back", NULL);
        break;
    }
    case S_DNS:
        row(&y, 34, ST_ROW, A_DNS_SET, 0, "Automatic", NULL);
        row(&y, 34, ST_ROW, A_DNS_SET, 1, "Cloudflare", "1.1.1.1");
        row(&y, 34, ST_ROW, A_DNS_SET, 2, "Google", "8.8.8.8");
        row(&y, 34, ST_ROW, A_DNS_TYPE, 0, "Type an address", NULL);
        add(8, 198, 304, 34, ST_PLAIN, A_GO, S_TOOLS, "Back", NULL);
        break;
    case S_ASK:
        if (ask_act == A_REPAIR) add(8, 198, 150, 34, ST_PLAIN, A_KEEP, 0, "Keep as it is", NULL);
        else add(8, 198, 150, 34, ST_PLAIN, A_GO, back_screen, "Cancel", NULL);
        add(162, 198, 150, 34, ask_act == A_DELETE ? ST_DANGER : ST_MAIN, ask_act, 0, ask_yes, NULL);
        break;
    case S_LOG:
        add(8, 186, 304, 46, ST_MAIN, A_GO, next_screen, "Done", NULL);
        break;
    case S_SHARE:
        add(8, 186, 304, 46, ST_MAIN, A_GO, S_NET, "Done", NULL);
        break;
    case S_DONE:
        y = 146;
        row(&y, 46, ST_MAIN, A_RESTART, 0, "Restart now", NULL);
        add(8, 198, 304, 34, ST_PLAIN, A_GO, S_HOME, "Later", NULL);
        break;
    case S_MSG:
        if (msg_details) add(8, 148, 304, 34, ST_ROW, A_GO, S_LOG, "Show details for a photo", NULL);
        add(8, 186, 304, 46, ST_MAIN, A_GO, next_screen, "OK", NULL);
        break;
    }
    if (btn_focus >= btn_count) btn_focus = btn_count - 1;
    app_dirty = true;
}

// ---- Editing helpers -------------------------------------------------------

static void edit_load(const wifi_slot *s) {
    char n[33], p[65];
    ed = *s;
    edit_basic = false;
    slot_name(s, n); slot_pass(s, p);
    strcpy(eb.ssid, n); strcpy(eb.pass, p);
    eb.enc = slot_active(s)->enc;
}

static bool basic_allowed(void) {
    if (edit_new) return true;
    const char *why = !slot_manual(&ed) ? "This network was set up with WPS. Its name and password cannot be edited here."
                    : eb.enc >= 1 && eb.enc < ENC_WPA ? "WEP networks can be used and moved, but their password cannot be edited here."
                    : NULL;
    if (why) message("Not editable", why, S_EDIT);
    return !why;
}

static const char *edit_check(void) {
    size_t n = strlen(eb.ssid), p = strlen(eb.pass);
    static const uint8_t none[4];
    if (edit_new || edit_basic) {
        if (!n || n > 32) return "The network name must be 1 to 32 characters. Accented letters count double.";
        if (eb.enc >= ENC_WPA && (p < 8 || p > 63)) return "The password must be 8 to 63 characters.";
    }
    if (!ed.dhcp && (!memcmp(ed.ip, none, 4) || !memcmp(ed.gateway, none, 4) || !memcmp(ed.mask, none, 4)))
        return "Enter the IP address, gateway and subnet mask, or turn automatic back on.";
    if (!ed.auto_dns && !memcmp(ed.dns1, none, 4)) return "Enter at least DNS 1, or turn automatic back on.";
    if (ed.proxy_enable && !ed.proxy_url[0]) return "Enter the proxy server, or turn the proxy off.";
    return NULL;
}

static bool parse_ip(const char *t, uint8_t out[4]) {
    unsigned v[4];
    char extra;
    if (sscanf(t, "%3u.%3u.%3u.%3u%c", &v[0], &v[1], &v[2], &v[3], &extra) != 4) return false;
    for (int i = 0; i < 4; i++) if (v[i] > 255) return false;
    for (int i = 0; i < 4; i++) out[i] = v[i];
    return true;
}
static bool ask_ip(const char *hint, uint8_t ip[4]) {
    char b[24] = "";
    static const uint8_t none[4];
    if (memcmp(ip, none, 4)) ip_str(ip, b);
    if (!pl_keyboard(KB_IP, hint, b, 16)) return false;
    if (parse_ip(b, ip)) return true;
    message("Not a valid address", "An address looks like 192.168.1.20.", screen);
    return false;
}
static void ask_text(const char *hint, char *field, size_t cap) { // field keeps a trailing NUL
    char b[80];
    snprintf(b, sizeof b, "%.*s", (int)cap - 1, field);
    if (!pl_keyboard(KB_TEXT, hint, b, cap)) return;
    memset(field, 0, cap);
    memcpy(field, b, strlen(b));
}
static bool ask_num(const char *hint, uint16_t *v, int lo, int hi) {
    char b[8];
    snprintf(b, sizeof b, "%u", *v);
    if (!pl_keyboard(KB_NUMBER, hint, b, 6)) return false;
    int n = atoi(b);
    if (n >= lo && n <= hi) { *v = n; return true; }
    char m[80];
    snprintf(m, sizeof m, "Enter a number from %d to %d.", lo, hi);
    message("Out of range", m, screen);
    return false;
}

static bool locked(void) {
    if (!store_locked) return false;
    message("Not possible yet", store_locked, S_HOME);
    return true;
}

static void save_new(void) { // saves `ed` as a new network
    int slot = store_free_slot();
    if (slot < 0) { evict_for = -1; go(S_SWAP); return; }
    char t[40];
    snprintf(t, sizeof t, "Saved as Connection %d", slot + 1);
    finish(store_add_slot(&ed, slot), t, true);
}

static int sd_pages(void) { // networks to page through on the SD card screen, 0 elsewhere
    int n = 0;
    for (int i = 0; screen == S_SD && i < net_count; i++) n += nets[i].slot < 0;
    return n;
}

static bool connect_slot(const char *verb, int slot, char *msg, size_t cap) {
    char n[33], t[120];
    place_name(slot, n);
    snprintf(t, sizeof t, "%s Connection %d: %s", verb, slot + 1, n);
    say(t);
    app_draw(); pl_present();
    bool ok = pl_connect(slot, msg, cap);
    tested[slot] = ok ? WORKS : FAILS;
    active = pl_active_slot();
    *toast = 0;
    return ok;
}

// A test must not change what the 3DS is connected to.
static void switch_back(int before, char *note, size_t cap) {
    char msg[120];
    *note = 0;
    if (before < 0) { pl_disconnect(); return; }
    if (active == before) return;
    bool ok = connect_slot("Switching back to", before, msg, sizeof msg);
    snprintf(note, cap, ok ? "Switched back to Connection %d." : "Could not switch back to Connection %d.", before + 1);
}
static void ask_restart_first(int back) {
    ask("Restart first", "You changed a connection. Restart the 3DS so it uses the new settings, then test.", "Restart now",
        A_RESTART, back);
}

static void move_held(int to) { // the others close up around it
    if (held < 0 || to < 0 || to >= SLOT_COUNT || to == held) return;
    int v = order[held], d = to > held ? 1 : -1;
    for (; held != to; held += d) order[held] = order[held + d];
    order[to] = v;
    btn_focus = to;
    build();
}

static void pick_up(int slot) { // from the home screen, which turns into the order screen
    if (locked()) return;
    for (int i = 0; i < SLOT_COUNT; i++) order[i] = order_before[i] = i;
    go(S_ORDER);
    held = btn_focus = slot;
}

// ---- Actions ---------------------------------------------------------------

static void act(int a, int arg) {
    const char *e;
    char t[120], n[33];
    *toast = 0;
    switch (a) {
    case A_GO:
        if (arg == S_BASIC && !basic_allowed()) break;
        if (arg == S_SD && (!net_count || nets[net_count - 1].slot >= 0)) {
            message("Nothing on the SD card", "When all three connections are in use, extra networks are kept there.", S_HOME);
            break;
        }
        if (arg == S_BACKUPS) {
            store_list_backups();
            if (!backup_count) { message("No backups yet", "Use \"Back up all networks\" to make one.", S_TOOLS); break; }
        }
        go(arg);
        break;
    case A_EMPTY: store_want = arg; act(A_SCAN, 0); break;
    case A_SCAN: if (!locked()) go(S_SCAN); break;
    case A_TYPE:
        if (locked()) break;
        store_new(&ed, "", 0, "", ENC_WPA2_AES);
        memset(&eb, 0, sizeof eb);
        eb.enc = ENC_WPA2_AES;
        edit_new = true; edit_basic = false;
        go(S_BASIC);
        break;
    case A_PAGE: {
        int f = btn_focus, pages = pages_of(sd_pages() ? sd_pages() : backup_count, 4);
        page = (page + 1) % pages;
        build();
        for (int i = 0; i < btn_count; i++) if (btns[i].act == A_PAGE) f = i;
        btn_focus = f;
        break;
    }
    case A_NET: cur = arg; show_pass = false; go(S_NET); break;
    case A_SAVE_NEW: save_new(); break;
    case A_NEW_SD: finish(store_add_sd(&ed), "Saved on the SD card.", false); break;
    case A_EVICT:
        e = evict_for < 0 ? store_replace(&ed, arg) : store_use(evict_for, arg);
        snprintf(t, sizeof t, "Saved as Connection %d", arg + 1);
        finish(e, t, true);
        break;
    case A_USE:
        if (locked()) break;
        if (store_free_slot() < 0) { evict_for = cur; go(S_SWAP); break; }
        snprintf(t, sizeof t, "Saved as Connection %d", store_free_slot() + 1);
        finish(store_use(cur, -1), t, true);
        break;
    case A_PARK: if (!locked()) finish(store_park(cur), "Moved to the SD card", true); break;
    case A_LIVE: {
        say("Updating the 3DS, this takes a moment...");
        app_draw(); pl_present();
        int slot = nets[cur].slot;
        e = store_live(slot);
        *toast = 0;
        if (e) { message("Please restart", e, S_NET); with_details(); break; }
        bool ok = connect_slot("Connecting to", slot, t, sizeof t);
        if (!ok) store_dirty[slot] = store_changed = true; // not proven, so keep asking for a restart
        message(ok ? "It worked" : "Not sure yet", ok ? "The 3DS uses your change without a restart." : t, S_NET);
        with_details();
        break;
    }
    case A_SHARE: {
        static uint8_t tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_VERSION)];
        char text[WIFI_QR_MAX];
        e = wifi_qr_make(&nets[cur].data, text);
        if (!e) {
            memcpy(tmp, text, strlen(text));
            // Bytes, not encodeText, so that names in any script stay UTF-8
            if (!qrcodegen_encodeBinary(tmp, strlen(text), qr_code, qrcodegen_Ecc_MEDIUM, 1, QR_VERSION, qrcodegen_Mask_AUTO, true))
                e = "The name and password are too long for a code.";
        }
        if (e) message("Cannot be shared", e, S_NET);
        else go(S_SHARE);
        break;
    }
    case A_CONNECT: {
        int slot = nets[cur].slot;
        if (store_dirty[slot]) { ask_restart_first(S_NET); break; }
        bool ok = connect_slot("Connecting to", slot, t, sizeof t);
        message(ok ? "Connected" : "No connection",
                ok ? "The 3DS may choose by itself again once you close this app, or after sleep or a restart. To be sure, "
                     "pick \"Only use this one\"." : t, S_NET);
        break;
    }
    case A_TEST: {
        int slot = nets[cur].slot, before = pl_active_slot();
        char note[60], all[200];
        if (store_dirty[slot]) { ask_restart_first(S_NET); break; }
        bool ok = connect_slot("Testing", slot, t, sizeof t);
        switch_back(before, note, sizeof note);
        snprintf(all, sizeof all, "%s %s", t, note);
        message(ok ? "It works" : "No connection", all, S_NET);
        if (!ok) with_details();
        break;
    }
    case A_TEST_ALL: {
        if (store_changed) { ask_restart_first(S_TOOLS); break; }
        int before = pl_active_slot();
        char note[60], all[120];
        for (int i = 0; i < SLOT_COUNT; i++) if (in_slot(i) >= 0) connect_slot("Testing", i, t, sizeof t);
        switch_back(before, note, sizeof note);
        go(S_HOME);
        snprintf(all, sizeof all, "Test finished. %s", note);
        say(all);
        break;
    }
    case A_ASK_ONLY: {
        int others = 0;
        if (locked()) break;
        for (int i = 0; i < SLOT_COUNT; i++) others += i != nets[cur].slot && in_slot(i) >= 0;
        if (!others) { message("Already the only one", "No other connection is ready on this 3DS.", S_NET); break; }
        slot_name(&nets[cur].data, n);
        snprintf(t, sizeof t, "Only use %s?", n);
        ask(t, "The others wait on the SD card, so the 3DS cannot choose them. If this one is out of range, the 3DS stays "
               "offline. \"Use all again\" brings them back.", "Only this one", A_ONLY, S_NET);
        break;
    }
    case A_ONLY: finish(store_only(nets[cur].slot), "Only using this one", true); break;
    case A_ASK_ALL:
        ask("Use all again?", "The connections waiting on the SD card go back to their places.", "Use all", A_USE_ALL, S_HOME);
        break;
    case A_USE_ALL: {
        int left;
        e = store_use_all(&left);
        finish(e, left ? "Done, some stay on SD" : "Using all again", true);
        break;
    }
    case A_GRAB: // pick up, or put down
        if (held < 0) { held = arg; memcpy(order_before, order, sizeof order); }
        else held = -1;
        app_dirty = true;
        break;
    case A_SAVE_ORDER:
        if (order[0] == 0 && order[1] == 1) { go(S_HOME); break; }
        finish(store_reorder(order), "Order changed", true);
        break;
    case A_SHOW: show_pass = !show_pass; build(); break;
    case A_COPY: finish(store_add_sd(&nets[cur].data), "Copied to the SD card.", false); break;
    case A_EDIT: if (!locked()) { edit_new = false; edit_load(&nets[cur].data); go(S_EDIT); } break;
    case A_LEAVE_EDIT: go(edit_new ? S_HOME : S_NET); break;
    case A_SAVE_EDIT:
        if ((e = edit_check())) { message("Check this first", e, S_EDIT); break; }
        if (edit_new || edit_basic) store_edit_basic(&ed, eb.ssid, strlen(eb.ssid), eb.pass, eb.enc);
        if (edit_new) { save_new(); break; }
        finish(store_update(cur, &ed), "Changes saved", nets[cur].slot >= 0);
        break;
    case A_KNOWN_UPDATE: {
        wifi_slot s = nets[cur].data;
        bool rdy = nets[cur].slot >= 0;
        if (!slot_manual(&s)) s = ed; // WPS network: replace it with the scanned one
        else store_edit_basic(&s, found.ssid, found.ssid_len, found.pass, found.sec == SEC_WPA ? ENC_WPA2_AES : ENC_OPEN);
        finish(store_update(cur, &s), "Password updated", rdy);
        break;
    }
    case A_KNOWN_NEW: go(S_FOUND); break;

    case A_F_NAME: ask_text("Network name", eb.ssid, 65); edit_basic = true; build(); break;
    case A_F_PASS: ask_text("Password", eb.pass, 65); edit_basic = true; build(); break;
    case A_F_SEC: // only the types whose stored value is certain
        eb.enc = eb.enc == ENC_WPA2_AES ? ENC_WPA : eb.enc == ENC_WPA ? ENC_OPEN : ENC_WPA2_AES;
        edit_basic = true;
        build();
        break;
    case A_F_DHCP:
        ed.dhcp = !ed.dhcp;
        if (!ed.dhcp) {
            ed.auto_dns = 0;
            if (!ed.mask[0]) memcpy(ed.mask, "\xFF\xFF\xFF\0", 4);
        }
        build();
        break;
    case A_F_ADNS: ed.auto_dns = !ed.auto_dns; build(); break;
    case A_F_ADDR: if (ask_ip(btns[btn_focus].label, ed.ip + 4 * arg) || screen == S_IP) build(); break;
    case A_F_PROXY: ed.proxy_enable = !ed.proxy_enable; build(); break;
    case A_F_AUTH: ed.proxy_auth = !ed.proxy_auth; build(); break;
    case A_F_HOST: ask_text("Proxy server", ed.proxy_url, sizeof ed.proxy_url); build(); break;
    case A_F_PUSER: ask_text("User name", ed.proxy_user, sizeof ed.proxy_user); build(); break;
    case A_F_PPASS: ask_text("Proxy password", ed.proxy_pass, sizeof ed.proxy_pass); build(); break;
    case A_F_PORT: { uint16_t v = ed.proxy_port; ask_num("Port", &v, 1, 65535); ed.proxy_port = v; build(); break; }
    case A_F_MTU: { uint16_t v = ed.mtu; ask_num("MTU", &v, 576, 1500); ed.mtu = v; build(); break; }

    case A_DNS_SET: {
        static const uint8_t d[3][2][4] = {{{0}}, {{1,1,1,1}, {1,0,0,1}}, {{8,8,8,8}, {8,8,4,4}}};
        if (!locked()) finish(store_dns_all(arg == 0, d[arg][0], d[arg][1]), "DNS changed", true);
        break;
    }
    case A_DNS_TYPE: {
        uint8_t d1[4] = {0}, d2[4] = {0};
        if (locked() || !ask_ip("DNS address", d1)) break;
        finish(store_dns_all(false, d1, d2), "DNS changed", true);
        break;
    }
    case A_BACKUP:
        e = store_backup(false);
        message(e ? "That did not work" : "Backup made",
                e ? e : "It is on the SD card in /3ds/wifi-qr/backups. It contains your passwords, so keep it private.", S_TOOLS);
        break;
    case A_IMPORT: {
        int c;
        e = store_import(&c);
        snprintf(t, sizeof t, c == 1 ? "1 network was added to the SD card list." : "%d networks were added to the SD card list.", c);
        message(e ? "Import" : "Import finished", e ? e : t, S_HOME);
        break;
    }
    case A_ASK_DELETE:
        if (nets[cur].slot >= 0 && locked()) break;
        slot_name(&nets[cur].data, n);
        snprintf(t, sizeof t, "Delete %s?", n);
        ask(t, "The 3DS will forget its name and password.", "Delete", A_DELETE, S_NET);
        break;
    case A_DELETE: {
        bool rdy = nets[cur].slot >= 0;
        finish(store_delete(cur), rdy ? "Network deleted" : "Network deleted.", rdy);
        break;
    }
    case A_ASK_RESTORE:
        if (locked()) break;
        strcpy(restore_file, backups[arg]);
        ask("Restore this backup?", "The three networks ready on this 3DS are replaced. Networks on the SD card stay, and missing "
            "ones are added. Your current networks are backed up first.", "Restore", A_RESTORE, S_BACKUPS);
        break;
    case A_RESTORE: finish(store_restore(restore_file), "Backup restored", true); break;
    case A_REPAIR: finish(store_repair(), "Repaired", true); break;
    case A_KEEP: store_forget(); go(S_HOME); break;
    case A_RESTART:
        say("Saving and restarting...");
        app_draw(); pl_present();
        if ((e = store_before_restart())) { message("Not restarted", e, S_HOME); break; }
        if (!pl_restart()) message("Please restart by hand", "Turn the 3DS off and on again.", S_HOME);
        break;
    case A_QUIT: app_quit = true; break;
    }
}

// ---- Input -----------------------------------------------------------------

static void go_back(void) {
    if (held >= 0) { // put it back where it was
        memcpy(order, order_before, sizeof order);
        held = -1;
        build();
        return;
    }
    switch (screen) {
    case S_HOME: break;
    case S_BASIC: case S_IP: case S_PROXY: act(A_GO, S_EDIT); break;
    case S_EDIT: act(A_LEAVE_EDIT, 0); break;
    case S_BACKUPS: case S_DNS: act(A_GO, S_TOOLS); break;
    case S_NET: act(A_GO, home_of(cur)); break;
    case S_SHARE: act(A_GO, S_NET); break;
    case S_LOG: act(A_GO, next_screen); break;
    case S_ASK: act(A_GO, back_screen); break;
    case S_MSG: act(A_GO, next_screen); break;
    case S_FOUND: act(A_SCAN, 0); break;
    default: act(A_GO, S_HOME);
    }
}

void app_keys(uint32_t k) {
    if (k & K_START) { // pressing it again in the question leaves without a restart
        if (!store_changed || screen == S_ASK) app_quit = true;
        else ask("Restart before you go?", "The 3DS uses your changes after a restart. Press START again to leave without one.",
                 "Restart now", A_RESTART, S_HOME);
        return;
    }
    if (held >= 0 && k & (K_UP | K_DOWN | K_LEFT | K_RIGHT)) {
        move_held(held + (k & (K_DOWN | K_RIGHT) ? 1 : -1));
        return;
    }
    if (k & K_X && screen == S_HOME && btns[btn_focus].act == A_NET) { pick_up(btns[btn_focus].slot); return; }
    if (k & K_X && screen == S_ORDER && btn_focus < SLOT_COUNT) { act(A_GRAB, btn_focus); return; }
    if (k & (K_DOWN | K_RIGHT)) { btn_focus = (btn_focus + 1) % btn_count; app_dirty = true; }
    if (k & (K_UP | K_LEFT)) { btn_focus = (btn_focus + btn_count - 1) % btn_count; app_dirty = true; }
    if (k & (K_L | K_R) && (screen == S_SD || screen == S_BACKUPS)) {
        int pages = pages_of(sd_pages() ? sd_pages() : backup_count, 4);
        page = (page + (k & K_R ? 1 : pages - 1)) % pages;
        build();
    }
    if (k & K_SELECT && screen == S_SCAN && cam_ok) { save_photo(); return; }
    if (k & K_A) { button b = btns[btn_focus]; act(b.act, b.arg); }
    else if (k & K_B) go_back();
}

void app_touch_move(int x, int y) {
    (void)x;
    if (!dragging) return;
    int to = 0;
    for (int i = 1; i < SLOT_COUNT; i++) if (y >= btns[i].y) to = i;
    move_held(to);
}
void app_touch_up(void) {
    if (!dragging) return;
    dragging = false;
    held = -1;
    app_dirty = true;
    if (from_home && order[0] == 0 && order[1] == 1) go(S_HOME); // only touched, not moved
    from_home = false;
}

void app_touch(int x, int y) {
    held = -1; // the stylus takes over from the buttons
    for (int i = 0; i < btn_count; i++) {
        button b = btns[i];
        if (x < b.x || x >= b.x + b.w || y < b.y - 2 || y >= b.y + b.h + 2) continue;
        btn_focus = i;
        app_dirty = true;
        if (screen == S_HOME && b.act == A_NET && x >= b.x + b.w - 44) { // the handle
            pick_up(b.slot);
            dragging = from_home = held >= 0;
            return;
        }
        act(b.act, b.arg);
        dragging = held >= 0;
        return;
    }
}

void app_tick(void) {
    if (screen != S_HOME && screen != S_NET) return;
    int now = pl_active_slot();
    if (now == active) return;
    active = now;
    int f = btn_focus;
    build();
    btn_focus = f;
}

// ---- Camera ----------------------------------------------------------------

bool app_wants_camera(void) { return screen == S_SCAN; }
void app_camera_error(void) { message("Camera not available", "You can type the network in instead.", S_HOME); }

static void use_code(const char *text, int len) {
    const char *e = wifi_qr_parse(text, len, &found);
    if (e) { say(e); scan_quiet = 0; return; }
    store_new(&ed, found.ssid, found.ssid_len, found.pass, found.sec == SEC_WPA ? ENC_WPA2_AES : ENC_OPEN);
    *toast = 0;
    cur = store_find(found.ssid, found.ssid_len);
    go(cur >= 0 ? S_KNOWN : S_FOUND);
}

void app_show_picture(const uint16_t *frame) { memcpy(cam, frame, sizeof cam); cam_ok = app_dirty = true; }

void app_camera(const uint16_t *frame) {
    if (screen != S_SCAN) return;
    app_show_picture(frame);
    const char *text;
    int len;
    scan_result r = scan_frame(cam, scan_mode, &text, &len);
    scan_mode = (scan_mode + 1) % SCAN_MODES;
    if (r == SCAN_OK) { use_code(text, len); return; }
    if (r == SCAN_UNREADABLE) { say("Code seen. Hold still, or move a little closer or further away."); scan_quiet = 0; }
    if (++scan_quiet == 12) *toast = 0;
}

// Saves what the camera sees, to find out why a code is not read.
static void save_photo(void) {
    static uint8_t line[400 * 3];
    const uint32_t size = 54 + sizeof line * SCR_H;
    uint8_t h[54] = {'B', 'M', size & 255, size >> 8 & 255, size >> 16, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0,
                     400 & 255, 400 >> 8, 0, 0, SCR_H, 0, 0, 0, 1, 0, 24};
    FILE *f = fopen(SD_ROOT "/wifi-qr/camera.bmp", "wb");
    bool ok = f && fwrite(h, sizeof h, 1, f) == 1;
    for (int y = SCR_H - 1; ok && y >= 0; y--) {
        for (int x = 0; x < 400; x++) {
            uint16_t p = cam[y * 400 + x];
            line[x * 3] = (p & 31) << 3; line[x * 3 + 1] = ((p >> 5) & 63) << 2; line[x * 3 + 2] = (p >> 11) << 3;
        }
        ok = fwrite(line, sizeof line, 1, f) == 1;
    }
    if (f) ok = fclose(f) == 0 && ok;
    message(ok ? "Photo saved" : "That did not work",
            ok ? "It is on the SD card: /3ds/wifi-qr/camera.bmp. If the code is readable in it, so is the password."
               : "Could not write to the SD card.", S_SCAN);
}

// ---- Drawing ---------------------------------------------------------------

static void draw_camera(void) {
    for (int y = 0; y < SCR_H; y++)
        for (int x = 0; x < 400; x++) top.px[x * SCR_H + SCR_H - 1 - y] = cam[y * 400 + x];
    uint16_t c = screen == S_SCAN ? C_WHITE : C_GREEN;
    static const int p[4][2] = {{100, 20}, {300, 20}, {100, 220}, {300, 220}};
    for (int i = 0; i < 4; i++) {
        int r = i & 1, b = i >> 1;
        gfx_rect(&top, p[i][0] - (r ? 34 : 0), p[i][1] - (b ? 5 : 0), 34, 5, c);
        gfx_rect(&top, p[i][0] - (r ? 5 : 0), p[i][1] - (b ? 34 : 0), 5, 34, c);
    }
}

static int top_row(int y, const char *k, const char *v) {
    gfx_text(&top, &font_small, 24, y, 110, C_SOFT, k);
    gfx_text(&top, &font_small, 140, y, 240, C_PALE, v);
    return y + 20;
}

static void draw_code(void) { // as large as fits, on white for the scanner's sake
    int n = qrcodegen_getSize(qr_code), px = SCR_H / (n + 6), x0 = (400 - n * px) / 2, y0 = (SCR_H - n * px) / 2;
    gfx_fill(&top, C_WHITE);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++)
            if (qrcodegen_getModule(qr_code, x, y)) gfx_rect(&top, x0 + x * px, y0 + y * px, px, px, 0);
}

static void draw_log(void) { // the end of the log, as much as fits
    static char buf[1600];
    gfx_fill(&top, C_WHITE);
    FILE *f = fopen(SD_ROOT "/wifi-qr/connection-test.txt", "rb");
    size_t n = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        long size = ftell(f), from = size > (long)sizeof buf - 1 ? size - (long)sizeof buf + 1 : 0;
        fseek(f, from, SEEK_SET);
        n = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
    }
    buf[n] = 0;
    const char *t = n ? buf : "No details saved.";
    while (gfx_para(&top, &font_small, 8, 3, 384, 0, t) > SCR_H && strchr(t, '\n')) {
        t = strchr(t, '\n') + 1;
        gfx_fill(&top, C_WHITE);
    }
}

static void draw_top(void) {
    if (screen == S_LOG) { draw_log(); return; }
    if (screen == S_SHARE) { draw_code(); return; }
    char n[33], p[65], a[80], b[24], where[48] = "";
    if (screen == S_SCAN || screen == S_FOUND || screen == S_KNOWN) {
        if (cam_ok) { draw_camera(); return; }
        gfx_fill(&top, C_NAVY);
        gfx_text(&top, &font_small, 24, 110, 350, C_PALE, "Starting the camera...");
        return;
    }
    gfx_fill(&top, C_NAVY);
    int y = 24;
    if (screen == S_NET || screen == S_EDIT || screen == S_BASIC || screen == S_IP || screen == S_PROXY) {
        bool e = screen != S_NET;
        const wifi_slot *s = e ? &ed : &nets[cur].data;
        if (e) { snprintf(n, sizeof n, "%.32s", eb.ssid); snprintf(p, sizeof p, "%.64s", eb.pass); }
        else { slot_name(s, n); slot_pass(s, p); }
        if (!e && nets[cur].slot >= 0)
            snprintf(where, sizeof where, "Connection %d \u00b7 %s", nets[cur].slot + 1, slot_state(nets[cur].slot));
        int enc = e ? eb.enc : slot_active(s)->enc;
        gfx_text(&top, &font_big, 24, y, 352, C_PALE, n[0] ? n : "New network");
        y += 30;
        gfx_text(&top, &font_small, 24, y, 352, C_SOFT,
                 e ? (edit_new ? "Not saved yet" : "Editing") : nets[cur].slot >= 0 ? where : "Stored on the SD card");
        y += 28;
        y = top_row(y, "Security", enc_name(enc));
        if (enc) y = top_row(y, "Password", !p[0] ? "Not set" : e || show_pass ? p : "••••••••");
        if (s->dhcp) y = top_row(y, "IP address", "Automatic");
        else { ip_str(s->ip, b); y = top_row(y, "IP address", b); }
        if (s->auto_dns) y = top_row(y, "DNS", "Automatic");
        else { ip_str(s->dns1, b); y = top_row(y, "DNS", b); }
        if (s->proxy_enable) { snprintf(a, sizeof a, "%.40s:%u", s->proxy_url, s->proxy_port); y = top_row(y, "Proxy", a); }
    } else {
        gfx_text(&top, &font_big, 24, y, 352, C_PALE, "My connections");
        int on = active >= 0 ? in_slot(active) : -1;
        if (on >= 0) {
            slot_name(&nets[on].data, n);
            if (store_dirty[active]) snprintf(a, sizeof a, "Online. Your changes apply after a restart.");
            else snprintf(a, sizeof a, "Online through Connection %d: %s", active + 1, n);
        } else snprintf(a, sizeof a, "Not connected right now");
        y = gfx_para(&top, &font_small, 24, y + 34, 352, on >= 0 ? C_GREEN : C_PALE, a);
        if (screen == S_HOME)
            gfx_para(&top, &font_small, 24, y + 14, 352, C_SOFT,
                     store_locked ? store_locked : store_only_active() ?
                         "The other connections wait on the SD card, so the 3DS cannot choose them. \"Use all again\" brings them back." :
                         "The same three connections, in the same order, as in System Settings. The 3DS picks one by itself. "
                         "To choose, tap one. To change the order, drag the handle or press X.");
        gfx_text(&top, &font_small, 24, 212, 250, C_SOFT, "START: exit");
        gfx_text(&top, &font_small, 306, 212, 92, C_SOFT, "WiFi QR test 3");
    }
    if (*toast) {
        gfx_rect(&top, 0, 176, 400, 30, C_BLUE);
        gfx_text(&top, &font_small, 24, 182, 352, C_WHITE, toast);
    }
}

static void draw_button(const button *b, bool focus) {
    uint16_t line = focus ? C_BLUE : C_LINE, fill = C_WHITE, ink = C_INK;
    if (b->style == ST_MAIN) { fill = C_BLUE; ink = C_WHITE; line = focus ? C_NAVY : C_BLUE; }
    if (b->style == ST_PLAIN) { fill = C_BG; }
    if (b->style == ST_DANGER) { ink = C_RED; line = focus ? C_RED : C_LINE; }
    int t = focus ? 2 : 1, ty = b->y + (b->h - font_small.line) / 2;
    gfx_round(&bottom, b->x, b->y, b->w, b->h, 6, line);
    gfx_round(&bottom, b->x + t, b->y + t, b->w - 2 * t, b->h - 2 * t, 6 - t, fill);
    if (b->style == ST_SLOT) {
        bool sorting = b->act == A_GRAB, tall = b->h >= 40;
        bool used = sorting ? in_slot(order[b->slot]) >= 0 : b->act != A_EMPTY && b->act != A_ASK_ALL;
        uint16_t c = sorting || !tall || !used || store_dirty[b->slot] ? C_GREY : b->slot == active || tested[b->slot] == WORKS ? C_DKGREEN
                   : tested[b->slot] == FAILS ? C_RED : C_GREY;
        char num[2] = {'1' + b->slot, 0};
        int cy = b->y + b->h / 2;
        if (sorting && held == b->slot) gfx_round(&bottom, b->x + 2, b->y + 2, b->w - 4, b->h - 4, 4, C_SOFT);
        if (sorting || b->act == A_NET) for (int i = 0; i < 3; i++) gfx_rect(&bottom, b->x + b->w - 26, cy - 5 + i * 4, 14, 2, C_GREY); // handle
        gfx_round(&bottom, b->x + 10, cy - 12, 24, 24, 12, used ? C_NAVY : C_LINE);
        gfx_text(&bottom, &font_small, b->x + 22 - gfx_width(&font_small, num) / 2, cy - 9, 20, C_WHITE, num);
        if (tall) {
            gfx_text(&bottom, &font_small, b->x + 44, b->y + 5, b->w - 80, used ? C_INK : C_GREY, b->label);
            gfx_text(&bottom, &font_small, b->x + 44, b->y + 22, b->w - 56, c, b->sub);
        } else {
            int sw = gfx_width(&font_small, b->sub);
            gfx_text(&bottom, &font_small, b->x + 44, ty, b->w - 66 - sw, C_INK, b->label);
            gfx_text(&bottom, &font_small, b->x + b->w - 12 - sw, ty, 150, C_GREY, b->sub);
        }
    } else if (b->style == ST_ROW) {
        int sw = gfx_width(&font_small, b->sub);
        if (sw > 150) sw = 150;
        gfx_text(&bottom, &font_small, b->x + 12, ty, b->w - 34 - sw, ink, b->label);
        gfx_text(&bottom, &font_small, b->x + b->w - 12 - sw, ty, 150, C_GREY, b->sub);
    } else {
        int w = gfx_width(&font_small, b->label);
        gfx_text(&bottom, &font_small, b->x + (b->w - w) / 2, ty, b->w - 8, ink, b->label);
    }
}

void app_draw(void) {
    draw_top();
    gfx_fill(&bottom, C_BG);
    const char *h = NULL, *t = "";
    char n[33];
    memcpy(n, found.ssid, 33);
    switch (screen) {
    case S_SCAN:
        h = "Scan a Wi-Fi code";
        t = *toast ? toast : "Hold the 3DS straight, about 25 cm from the phone. Move slowly until the code looks sharp. "
                                "It can be smaller than the frame.\nSELECT: save a photo if it does not work.";
        break;
    case S_FOUND: h = n; t = store_free_slot() < 0 ? "All three connections are in use." : "Network found"; break;
    case S_KNOWN: h = n; t = "You already have a network with this name."; break;
    case S_SWAP: h = "Make room"; t = "All three connections are in use. Which one should move to the SD card?"; break;
    case S_ASK: case S_MSG: h = title; t = body; break;
    case S_LOG: h = "Details"; t = "Take a photo of the top screen. It shows no names or passwords."; break;
    case S_SHARE:
        slot_name(&nets[cur].data, n);
        h = n;
        t = "Scan the code on the top screen with a phone or another 3DS. It contains the password, so only show it to people who may use this network.";
        break;
    case S_DONE: h = title; t = "Restart your 3DS so it uses the change."; break;
    }
    if (h) {
        int y = 12;
        gfx_text(&bottom, &font_big, 12, y, 296, C_INK, h);
        gfx_para(&bottom, &font_small, 12, y + font_big.line + (4), 296, C_GREY, t);
    }
    if (screen == S_ORDER)
        gfx_para(&bottom, &font_small, 12, 10, 296, C_GREY,
                 held >= 0 && !dragging ? "Move it with the D-pad.\nA: put down   B: put back" : "Change order\nDrag a connection, or press X to pick it up");
    for (int i = 0; i < btn_count; i++) draw_button(&btns[i], i == btn_focus);
    app_dirty = false;
}

bool app_init(void) {
    if (!scan_init()) return false;
    store_init();
    *toast = 0;
    go(S_HOME);
    char meant[33], is[33], t[200];
    int undone = store_locked ? -1 : store_undone(meant, is);
    if (undone >= 0) {
        snprintf(t, sizeof t, "Connection %d should be %s, but the 3DS has changed it to %s. Put it right? It needs one more restart.",
                 undone + 1, meant[0] ? meant : "empty", is[0] ? is : "empty");
        ask("The 3DS undid a change", t, "Repair", A_REPAIR, S_HOME);
    }
    return true;
}
void app_free(void) { scan_free(); }

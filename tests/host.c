// Runs the real app code against a simulated 3DS. See README for the command.
#undef NDEBUG
#include "app.h"
#include "gfx.h"
#include "platform.h"
#include "store.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static wifi_slot nand[3], pending[3];
static int live = -1, bad_slot = -1;
int pl_active_slot(void) { return live; }
static int strength[3] = {3, 2, 1};
int pl_signal(void) { return live < 0 ? 0 : strength[live]; }
static int fail_write, corrupt, fail_commit, restarts, writes;
static const char *typed;
bool pl_slot_read(int i, void *o) { memcpy(o, &pending[i], 0xC00); return true; }
bool pl_slot_write(int i, const void *in) {
    writes++;
    if (fail_write) return false;
    memcpy(&pending[i], in, 0xC00);
    if (corrupt) { pending[i].net.ssid[0] ^= 1; corrupt = 0; }
    return true;
}
bool pl_commit(void) { if (fail_commit) return false; memcpy(nand, pending, sizeof nand); return true; }
bool pl_keyboard(kb_kind k, const char *h, char *b, size_t cap) {
    (void)k; (void)h;
    if (!typed || strlen(typed) >= cap) return false;
    strcpy(b, typed); return true;
}
static int switches;
uint32_t pl_error;
bool pl_connect(int s, char *m, size_t cap) {
    switches++;
    live = s == bad_slot ? -1 : s;
    snprintf(m, cap, "Result for %d.", s + 1);
    if (s == bad_slot) *m = 0;
    return s != bad_slot;
}
void pl_disconnect(void) { live = -1; }
// The network service keeps its own copy from startup. While connected, it
// saves the connection in use when the console goes down.
static wifi_slot service[3];
static void power_cycle(void) {
    if (live >= 0) nand[live] = service[live];
    memcpy(service, nand, sizeof nand);
}
bool pl_restart(void) { restarts++; power_cycle(); return true; }
void pl_present(void) {}

static void shot(const char *name) {
    char p[100];
    app_draw();
    snprintf(p, sizeof p, "shots/%s.ppm", name);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    fprintf(f, "P6 400 484 255\n");
    for (int y = 0; y < 484; y++) for (int x = 0; x < 400; x++) {
        uint16_t c = 0;
        if (y < 240) c = top.px[x * 240 + 239 - y];
        else if (y >= 244 && x >= 40 && x < 360) c = bottom.px[(x - 40) * 240 + 239 - (y - 244)];
        fputc((c >> 11) * 255 / 31, f); fputc(((c >> 5) & 63) * 255 / 63, f); fputc((c & 31) * 255 / 31, f);
    }
    fclose(f);
}
static bool has(const char *l) { for (int i = 0; i < btn_count; i++) if (!strncmp(btns[i].label, l, strlen(l))) return true; return false; }
static void tap(const char *l) { // exact label first, then prefix
    for (int i = 0; i < btn_count; i++) if (!strcmp(btns[i].label, l)) {
        app_touch(btns[i].x + btns[i].w / 2, btns[i].y + btns[i].h / 2); return; }
    for (int i = 0; i < btn_count; i++) if (!strncmp(btns[i].label, l, strlen(l))) {
        app_touch(btns[i].x + btns[i].w / 2, btns[i].y + btns[i].h / 2); return; }
    fprintf(stderr, "no button '%s'; have:", l);
    for (int i = 0; i < btn_count; i++) fprintf(stderr, " [%s]", btns[i].label);
    fprintf(stderr, "\n"); abort();
}
static wifi_slot mk(const char *ssid, const char *pass) {
    wifi_slot s = {.version = 1, .enabled = 1, .manual = 1, .dhcp = 1, .auto_dns = 1, .mtu = 1400, .proxy_port = 1};
    slot_set_basic(&s, true, ssid, strlen(ssid), pass, ENC_WPA2_AES);
    return s;
}
static void boot(void) { memcpy(pending, nand, sizeof nand); app_free(); assert(app_init()); }
static void fresh(void) { assert(!system("rm -rf testsd && mkdir -p testsd/3ds")); memset(nand, 0, sizeof nand); }
static void scan(const char *file) {
    static uint16_t f[96000];
    FILE *h = fopen(file, "rb"); assert(h && fread(f, 2, 96000, h) == 96000); fclose(h);
    for (int i = 0; i < 6 && app_wants_camera(); i++) app_camera(f); // the scanner alternates between modes
}
static void open_sd(const char *n) { tap("SD card"); while (!has(n)) tap("More"); tap(n); }
static bool on_sd(const char *n) { int i = store_find(n, strlen(n)); return i >= 0 && nets[i].slot < 0; }
static int in_slot(const char *n) { int i = store_find(n, strlen(n)); return i < 0 ? -1 : nets[i].slot; }

// Detection rate on simulated camera pictures: blurred, noisy, small, dark mode
static void rate(int n, char **f) {
    int ok = 0, dark = 0, dark_ok = 0;
    for (int i = 0; i < n; i++) {
        boot(); tap("Scan"); scan(f[i]);
        bool hit = !app_wants_camera(), d = strstr(f[i], "dark") != NULL;
        ok += hit; dark += d; dark_ok += d && hit;
    }
    printf("read %d of %d simulated pictures, %d of %d in dark mode\n", ok, n, dark_ok, dark);
    assert(ok * 10 >= n * 9 && dark_ok * 10 >= dark * 9);
}

void pl_quiet_network(const bool empty[3]) { live = -1; for (int i = 0; i < 3; i++) if (empty[i]) memset(&service[i], 0, 0xC00); }

// What the 3DS shows must be what its own scanner reads, whatever the name.
static void share(void) {
    static const char *const n[][2] = {{"Home", "secret123"}, {"a;b:c\\,\"d\"", "p;a:s\\s,\"x\""}, {"Za\u017c\u00f3\u0142\u0107 Stra\u00dfe", "pass w\u00f6rd"},
        {"12345678901234567890123456789012", "123456789012345678901234567890123456789012345678901234567890123"},
        {";;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;", ";;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;"}, {"Cafe", ""}};
    for (int i = 0; i < 6; i++) {
        fresh(); nand[0] = mk("Helper", "helperpass"); nand[1] = mk(n[i][0], n[i][1]);
        if (!n[i][1][0]) { slot_set_basic(&nand[1], true, n[i][0], strlen(n[i][0]), "", ENC_OPEN); }
        store_forget(); boot(); app_touch(160, btns[2].y + 20); tap("Share"); assert(has("Done")); app_draw();
        if (i == 2) shot("share");
        static uint16_t f[96000];
        for (int y = 0; y < 240; y++) for (int x = 0; x < 400; x++) f[y * 400 + x] = top.px[x * 240 + 239 - y];
        nand[1] = (wifi_slot){0}; store_forget(); boot(); tap("Scan");
        for (int k = 0; k < 6 && app_wants_camera(); k++) app_camera(f);
        if (i == 4 && app_wants_camera()) { puts("longest code: too fine for the 3DS camera, as expected"); continue; }
        assert(has("Save network")); tap("Save"); tap("Later");
        char a[33], b[65]; slot_name(&nand[1], a); slot_pass(&nand[1], b);
        assert(!strcmp(a, n[i][0]) && !strcmp(b, n[i][1]));
    }
    fresh(); nand[0] = mk("Helper", "helperpass"); nand[1] = mk("Old", "x"); nand[1].net.enc = 1; nand[1].crc = slot_crc(&nand[1]);
    store_forget(); boot(); app_touch(160, btns[2].y + 20); tap("Share"); assert(has("OK")); // WEP
    app_free();
}

static void grab_top(uint16_t *f) { for (int y = 0; y < 240; y++) for (int x = 0; x < 400; x++) f[y * 400 + x] = top.px[x * 240 + 239 - y]; }

// All networks from one 3DS to another, codes shown in reverse order.
static void move_all(void) {
    static wifi_slot sent[24];
    for (int count = 1; count <= 20; count += count < 7 ? 1 : 13) for (int longest = 0; longest < 2; longest++) {
        fresh(); store_forget(); nand[0] = mk("Net 0 first", "password 0"); boot();
        for (int i = 0; i < count; i++) {
            char n[40], p[70];
            if (longest) { snprintf(n, sizeof n, "%02d\u017c%028d", i, i); snprintf(p, sizeof p, "%063d", i * 7919); }
            else { snprintf(n, sizeof n, "FRITZ!Box 7590 %02d", i); snprintf(p, sizeof p, "1234567890%08d", i); }
            store_new(&sent[i], n, strlen(n), p, i == 2 ? ENC_WPA : ENC_WPA2_AES);
            if (i == 1) store_new(&sent[i], n, strlen(n), "", ENC_OPEN);
            if (!i) { nand[0] = sent[0]; boot(); } else assert(!store_add_sd(&sent[i]));
        }
        tap("Tools"); tap("Share all"); if (count == 6 && !longest) shot("all_ask"); tap("Show code"); app_draw();
        static uint16_t f[40][96000]; int parts = 0;
        do { app_draw(); grab_top(f[parts++]); if (has("Next")) tap("Next"); app_draw(); grab_top(f[39]); } while (memcmp(f[39], f[0], sizeof *f) && parts < 39);
        if (!longest) printf("%d networks: %d code%s\n", count, parts, parts == 1 ? "" : "s");
        if (!longest && count <= 6) assert(parts == 1);
        if (count == 6 && !longest) shot("all_code");
        // the other console: one network of its own, and one it already has
        fresh(); store_forget(); nand[0] = mk("Mine", "minemine1"); nand[1] = sent[0]; boot(); tap("Scan");
        for (int i = parts - 1; i >= 0; i--) {
            for (int k = 0; k < 12 && app_wants_camera(); k++) app_camera(f[i]);
            if (i && count == 20 && !longest) { shot("all_part"); for (int k = 0; k < 20; k++) app_camera((uint16_t[96000]){0}); assert(app_wants_camera()); }
        }
        assert(!app_wants_camera());
        if (count == 1) { assert(has("OK")); continue; } // nothing new
        if (count == 20 && !longest) shot("all_received");
        tap("Add all"); if (has("Later")) tap("Later"); else tap("OK");
        assert(net_count == count + 1 && nand[2].net.ssid_len);
        assert(!memcmp(&nand[2].net, &sent[1].net, sizeof sent[1].net)); // the sender's order decides
        for (int i = 0; i < count; i++) {
            bool found = false;
            for (int k = 0; k < net_count; k++) found |= !memcmp(&nets[k].data.net, &sent[i].net, sizeof sent[i].net);
            assert(found);
        }
    }
    // damaged and hostile codes are refused
    static net_info in[80]; int a, b, c; static uint8_t d[300]; net_info one; net_info_from(&sent[0], &one);
    int len = pack_part(&one, 1, 0, d); assert(unpack_part((char *)d, len, &a, &b, &c, in, 80) == 1);
    for (int i = 0; i < 200000; i++) {
        uint8_t m[300]; int l = len; memcpy(m, d, len);
        for (int k = rand() % 5; k >= 0; k--) m[4 + rand() % (len - 4)] = rand();
        if (rand() % 2) { uint16_t z = crc16_arc(m, l - 2); m[l - 2] = z; m[l - 1] = z >> 8; }
        int r = unpack_part((char *)m, rand() % 4 ? l : rand() % l, &a, &b, &c, in, 80);
        for (int k = 0; k < r; k++) assert(in[k].ssid_len && in[k].ssid_len <= 32 && strlen(in[k].pass) < 64);
    }
    const char *q; assert(strstr(connect_error(31099, &q), "range") && strstr(connect_error(31401, &q), "password") && !strcmp(q, "Wrong password?"));
    app_free();
}

static void write_back(void) {
    fresh(); nand[0] = mk("Home", "secret123"); nand[1] = mk("Cafe", "cafepass1"); memcpy(service, nand, sizeof nand);
    boot(); live = 0; app_tick();
    app_touch(290, btns[1].y + 20); app_touch_move(160, btns[2].y + 20); app_touch_up(); tap("Save");
    tap("Restart");
    printf("after restart: [%s] [%s] [%s]\n", nand[0].net.ssid, nand[1].net.ssid, nand[2].net.ssid);
    fflush(stdout);
#define GOOD (!strcmp(nand[0].net.ssid, "Cafe") && !slot_used(&nand[1]) && !strcmp(nand[2].net.ssid, "Home"))
    assert(GOOD);
    boot(); assert(has("Scan")); // nothing to repair

    // switched off by hand instead: the 3DS undoes it, and the app notices
    fresh(); nand[0] = mk("Home", "secret123"); nand[1] = mk("Cafe", "cafepass1"); memcpy(service, nand, sizeof nand);
    boot(); live = 0; app_tick();
    app_touch(290, btns[1].y + 20); app_touch_move(160, btns[2].y + 20); app_touch_up(); tap("Save"); tap("Later");
    power_cycle(); assert(!GOOD);
    boot(); assert(has("Repair")); shot("repair"); tap("Repair"); tap("Restart"); assert(GOOD);
    boot(); assert(has("Scan"));

    // the 3DS updating a channel is not an undone change, and "Keep" stops asking
    nand[2].channel = 6; nand[2].crc = slot_crc(&nand[2]); boot(); assert(has("Scan"));
    tap("SD card"); tap("OK"); live = 2; power_cycle(); boot(); app_touch(160, btns[1].y + 20); tap("Move to SD"); tap("Later");
    nand[0] = mk("Cafe", "cafepass1"); boot(); assert(has("Repair")); tap("Keep"); boot(); assert(has("Scan"));
    live = -1; restarts = writes = 0;
}

// Pictures for the README: host --screens <camera picture of a code for CafeGuest>
static void screens(const char *code) {
    fresh();
    nand[0] = mk("Home", "secret123"); nand[1] = mk("Phone hotspot", "hotspot42");
    boot(); live = 0; app_tick();
    tap("Scan");
    static uint16_t f[96000];
    FILE *h = fopen(code, "rb"); assert(h && fread(f, 2, 96000, h) == 96000); fclose(h);
    static uint16_t blank[96000];
    app_camera(blank); // shows the scan screen without reading the code yet
    app_show_picture(f); shot("1-scan");
    scan(code); tap("Save"); tap("Restart"); live = 0; boot(); app_tick();
    tap("Tools"); tap("Test all");
    app_touch(160, btns[3].y + 20); shot("4-connection"); tap("Share"); shot("2-share"); tap("Done"); tap("Back"); shot("3-home");
    app_touch(290, btns[3].y + 20); app_touch_move(290, btns[0].y + 20); shot("5-order"); app_touch_up(); tap("Cancel");
    app_touch(160, btns[1].y + 20); tap("Always use this"); tap("Always use it"); tap("Restart"); live = 0; boot(); app_tick(); shot("6-only");
    app_free();
}

int main(int argc, char **argv) {
    const char *qr = argc > 1 ? argv[1] : NULL; // 400x240 RGB565, WIFI:S:CafeGuest;T:WPA;P:flatwhite42;;
    mkdir("shots", 0777);
    if (argc > 2 && !strcmp(argv[1], "--screens")) { screens(argv[2]); return 0; }
    share(); move_all(); restarts = writes = 0;
    write_back();

    fresh(); boot(); // nothing saved: refuses to write
    assert(store_locked); tap("Scan"); assert(has("OK")); shot("locked"); assert(!writes);

    fresh(); nand[0] = mk("Home", "secret123"); nand[0].net.key[3] ^= 1; nand[0].crc = slot_crc(&nand[0]);
    boot(); assert(store_locked); // unfamiliar key: refuses to write

    fresh(); nand[0] = mk("Home", "secret123"); boot(); // normal case
    assert(!store_locked && net_count == 1); shot("home");
    if (qr) {
        tap("Scan"); assert(app_wants_camera()); scan(qr); shot("found");
        tap("Save network"); shot("done");
        assert(in_slot("CafeGuest") == 1 && !memcmp(&nand[0], &(wifi_slot[]){mk("Home", "secret123")}[0], 0xC00));
        wifi_slot w = mk("CafeGuest", "flatwhite42"); assert(!memcmp(&nand[1], &w, 0xC00));
        store_list_backups(); assert(backup_count == 1);
        tap("Restart"); assert(restarts == 1);
        boot(); tap("Scan"); scan(qr); shot("known"); tap("Update password"); assert(net_count == 2);
    }
    if (argc > 2) rate(argc - 2, argv + 2);
    boot(); tap("Scan"); // noise must never crash the scanner or look like a code
    for (int i = 0; i < 60; i++) {
        static uint16_t z[96000];
        for (int k = 0; k < 96000; k++) z[k] = i % 3 ? (rand() >> 4) : ((k / 400 / (i + 2) + k % 400 / (i + 2)) & 1) * 65535;
        app_camera(z); assert(app_wants_camera());
    }
    boot(); tap("Scan"); static uint16_t grey[96000]; app_camera(grey); shot("scan"); app_keys(K_SELECT); shot("photo");
    struct stat st; assert(!stat("testsd/3ds/wifi-qr/camera.bmp", &st) && st.st_size == 54 + 288000);
    boot();
    // type in with validation
    tap("Type"); typed = "Zażółć Straße"; tap("Name"); typed = "short"; tap("Password"); shot("basic");
    tap("Done"); tap("Save"); assert(has("OK")); tap("OK"); tap("Name and"); typed = "longenough"; tap("Password"); tap("Done");
    tap("IP"); tap("Automatic IP"); typed = "192.168.1.300"; tap("IP address"); assert(has("OK")); tap("OK");
    typed = "192.168.1.20"; tap("IP address"); typed = "192.168.1.1"; tap("Gateway"); tap("DNS 1"); shot("ip"); tap("Done");
    tap("Proxy"); tap("Use a proxy"); typed = "proxy.local"; tap("Server"); typed = "70000"; tap("Port"); tap("OK");
    typed = "3128"; tap("Port"); tap("Needs"); typed = "me"; tap("User"); tap("Password"); shot("proxy"); tap("Done"); shot("edit");
    tap("Save"); tap("Later");
    int z = store_find("Zażółć Straße", strlen("Zażółć Straße"));
    assert(z >= 0 && !nets[z].data.dhcp && nets[z].data.proxy_port == 3128 && nets[z].data.ip[3] == 20);

    // full: swap keeps everything
    if (store_free_slot() >= 0) { tap("Type"); typed = "Filler"; tap("Name"); typed = "fillerpass"; tap("Password"); tap("Done"); tap("Save"); tap("Later"); }
    assert(store_free_slot() < 0);
    tap("Type"); typed = "Office"; tap("Name"); typed = "officepass"; tap("Password"); tap("Done"); tap("Save");
    shot("swap"); wifi_slot home = nand[0]; tap("Home"); tap("Later");
    assert(on_sd("Home") && in_slot("Office") == 0 && net_count == 4);
    assert(!memcmp(&nets[store_find("Home", 4)].data, &home, 0xC00));
    boot(); live = 0; app_tick(); shot("home_full"); // numbered like System Settings, and which one is in use
    assert(btns[1].slot == 0 && !strcmp(btns[1].label, "Office") && strstr(btns[1].sub, "Connected"));
    bad_slot = 2; pl_error = 31099; tap("Tools"); tap("Test all"); shot("tested");
    assert(strstr(btns[2].sub, "Works") && strstr(btns[3].sub, "Not in range"));
    assert(live == 0); // testing switches back
    app_draw(); // bars: three for the first, two for the second, none for the one that failed
    #define BAR(row, i) (bottom.px[(8 + 304 - 54 + (i) * 6 + 1) * 240 + 239 - (btns[row].y + 22 + 4)])
    assert(BAR(1, 2) != BAR(2, 2) && BAR(2, 1) != BAR(2, 2) && BAR(3, 0) == BAR(3, 2));
    strength[0] = 1; app_tick(); app_draw(); assert(BAR(1, 1) == BAR(1, 2)); strength[0] = 3; app_tick();
    app_touch(160, btns[2].y + 20); tap("Test connection"); assert(live == 0); shot("test_one"); tap("OK");
    tap("Connect now"); assert(live == 1); shot("connect"); tap("OK"); shot("net"); tap("Back"); assert(strstr(btns[2].sub, "Connected"));
    bad_slot = live = -1; app_tick();
    // bring it back
    open_sd("Home"); shot("net_sd"); tap("Use on"); tap("Office"); tap("Later"); assert(in_slot("Home") == 0 && on_sd("Office") && net_count == 4);

    // changing the order: drag the last to the top, then with buttons
    { wifi_slot o[3]; memcpy(o, nand, sizeof o);
    app_touch(290, btns[3].y + 20); assert(!has("Scan")); app_touch_up(); assert(has("Scan")); // touched, not moved
    app_touch(290, btns[3].y + 20); app_touch_move(290, btns[1].y); app_touch_move(290, btns[0].y + 20); shot("order_drag");
    app_touch_up(); shot("order"); tap("Cancel"); assert(!memcmp(o, nand, sizeof o) && has("Scan")); // nothing written before Save
    app_touch(290, btns[3].y + 20); app_touch_move(160, 5); app_touch_up();
    for (int m = 0; m < 3; m++) { // a failure changes nothing
        int keep[3] = {2, 0, 1}; wifi_slot p[3]; memcpy(p, pending, sizeof p);
        fail_write = m == 0; corrupt = m == 1; fail_commit = m == 2;
        assert(store_reorder(keep) && !memcmp(o, nand, sizeof o) && !memcmp(p, pending, sizeof p));
        fail_write = corrupt = fail_commit = 0;
    }
    tap("Save"); tap("Later");
    assert(!memcmp(&nand[0], &o[2], 0xC00) && !memcmp(&nand[1], &o[0], 0xC00) && !memcmp(&nand[2], &o[1], 0xC00)); shot("order_done");
    while (btn_focus != 1) app_keys(K_DOWN);
    app_keys(K_X); app_keys(K_DOWN); app_keys(K_DOWN); shot("order_keys"); app_keys(K_B); // B puts it back
    app_keys(K_UP); app_keys(K_UP); while (btn_focus) app_keys(K_UP);
    app_keys(K_X); app_keys(K_DOWN); app_keys(K_DOWN); app_keys(K_A); tap("Save"); tap("Later");
    assert(!memcmp(nand, o, sizeof o)); }

    // only use one, then all again
    { wifi_slot o[3]; memcpy(o, nand, sizeof o); int total = net_count;
    for (int m = 0; m < 3; m++) {
        fail_write = m == 0; corrupt = m == 1; fail_commit = m == 2;
        assert(store_only(1) && !memcmp(o, nand, sizeof o) && !memcmp(o, pending, sizeof o) && net_count == total && !store_only_active());
        fail_write = corrupt = fail_commit = 0;
    }
    app_touch(160, btns[2].y + 20); tap("Always use this"); shot("only_ask"); tap("Always use it"); shot("only_done"); tap("Later");
    assert(!memcmp(&nand[1], &o[1], 0xC00) && !slot_used(&nand[0]) && !slot_used(&nand[2]) && net_count == total);
    boot(); live = 1; app_tick(); shot("only"); assert(store_only_active()); // survives a restart
    fail_commit = 1; int l; assert(store_use_all(&l) && store_only_active() && net_count == total); fail_commit = 0;
    { uint8_t d[4] = {9, 9, 9, 9}; assert(!store_dns_all(false, d, d) && store_only_active()); } // edits keep the link
    { uint8_t d[4] = {0}; assert(!store_dns_all(true, d, d)); }
    app_touch(160, btns[1].y + 20); tap("Cancel"); tap("Use all"); tap("Use all"); tap("Later");
    assert(!store_only_active() && net_count == total);
    for (int i = 0; i < 3; i++) assert(!strcmp(nand[i].net.ssid, o[i].net.ssid));
    // a place that was filled meanwhile keeps the new network
    assert(!store_only(1)); wifi_slot nw = mk("Newcomer", "newcomer1"); assert(!store_add_slot(&nw, 0));
    assert(!store_use_all(&l) && l == 1 && in_slot("Newcomer") == 0 && net_count == total + 1);
    assert(!store_delete(store_find("Newcomer", 8))); int h = store_find(o[0].net.ssid, strlen(o[0].net.ssid)); assert(!store_use(h, -1));
    memcpy(nand, o, sizeof o); store_forget(); boot(); live = -1; app_tick(); assert(net_count == total); }

    // failures never lose a network or change the console
    wifi_slot before[3]; memcpy(before, nand, sizeof before);
    for (int m = 0; m < 3; m++) {
        fail_write = m == 0; corrupt = m == 1; fail_commit = m == 2;
        open_sd("Office"); tap("Use on"); tap("Home"); assert(has("OK")); if (!m) shot("error"); tap("OK");
        fail_write = corrupt = fail_commit = 0;
        assert(!memcmp(before, nand, sizeof before) && !memcmp(before, pending, sizeof before));
        assert(net_count == 4 && in_slot("Home") == 0 && on_sd("Office"));
    }
    // SD card not writable: nothing changes
    assert(!system("mv testsd/3ds/wifi-qr/networks testsd/3ds/wifi-qr/gone"));
    int keep = store_find("Home", 4); tap("Home"); (void)keep; tap("Move to SD"); assert(has("OK"));
    assert(!memcmp(before, nand, sizeof before));
    assert(!system("mv testsd/3ds/wifi-qr/gone testsd/3ds/wifi-qr/networks")); store_reload(); tap("OK");

    // backup, wreck, restore
    tap("Tools"); shot("tools"); tap("Back up"); tap("OK"); tap("Back");
    tap("Home"); tap("Delete"); shot("delete"); tap("Delete"); tap("Later"); assert(store_find("Home", 4) < 0 && store_free_slot() == 0);
    tap("Tools"); tap("Change DNS"); shot("dns"); tap("Cloudflare"); tap("Later");
    for (int i = 0; i < net_count; i++) assert(nets[i].data.dns1[0] == 1 && !nets[i].data.auto_dns);
    tap("Tools"); tap("Restore"); shot("backups");
    int b = -1; for (int i = 0; i < backup_count; i++) if (backups[i][0] == 'm') b = i;
    assert(b >= 0); for (int i = 0; i < b / 4; i++) tap("More");
    app_touch(160, btns[b % 4].y + 5); tap("Restore"); tap("Later");
    assert(!memcmp(before, nand, sizeof before) && on_sd("Office"));

    // damaged backup is refused
    FILE *f = fopen("testsd/3ds/wifi-qr/backups/manual-99990101-000000-0.wqb", "wb"); fwrite("WQB1\5\0\0\0x", 1, 9, f); fclose(f);
    tap("Tools"); tap("Restore"); app_touch(160, btns[0].y + 5); tap("Restore"); assert(has("OK")); tap("OK");
    assert(!memcmp(before, nand, sizeof before));

    // WifiManager import, skips junk and duplicates
    mkdir("testsd/3ds/WifiManager", 0777);
    wifi_slot o = mk("Old hotel", "hotelpass1");
    f = fopen("testsd/3ds/WifiManager/a.bin", "wb"); fwrite(&o, 1, 0xC00, f); fclose(f);
    f = fopen("testsd/3ds/WifiManager/b.bin", "wb"); fwrite(&o, 1, 0xC00, f); fclose(f);
    f = fopen("testsd/3ds/WifiManager/c.bin", "wb"); fwrite("junk", 1, 4, f); fclose(f);
    tap("Tools"); tap("Import"); shot("import"); tap("OK"); assert(on_sd("Old hotel"));
    int cnt = net_count; tap("Tools"); tap("Import"); tap("OK"); assert(net_count == cnt);

    // WPS network: movable, not editable
    fresh(); nand[0] = mk("Home", "secret123"); wifi_slot *w = &nand[2];
    w->version = 1; w->multi_enable = 1; w->multi_type = 1; w->multi_count = 1; w->multi[0] = mk("WPSnet", "wpspass99").net; w->dhcp = w->auto_dns = 1; w->mtu = 1400; w->crc = slot_crc(w);
    wifi_slot wps = *w; boot(); assert(in_slot("WPSnet") == 2);
    tap("WPSnet"); tap("Edit"); tap("Name and"); assert(has("OK")); tap("OK"); tap("Cancel"); tap("Move to SD"); tap("Later");
    assert(on_sd("WPSnet") && !slot_used(&nand[2])); open_sd("WPSnet"); tap("Use on"); tap("Later"); assert(!memcmp(&nand[1], &wps, 0xC00));
    // tapping an empty place fills exactly that one
    if (qr) { app_touch(160, btns[3].y + 5); scan(qr); tap("Save"); shot("done3"); tap("Later"); assert(in_slot("CafeGuest") == 2); }

    // everything deleted: the stored template still allows adding
    while (net_count) {
        int k = 1; while (k < 4 && !strcmp(btns[k].label, "None")) k++;
        app_touch(160, btns[k].y + 5); tap("Delete"); tap("Delete"); if (has("Later")) tap("Later"); }
    boot(); assert(!store_locked && !net_count); shot("empty");
    // START with pending changes asks, second press leaves
    store_changed = true; app_keys(K_START); assert(!app_quit); shot("quit"); app_keys(K_START); assert(app_quit);

    // random input never crashes or leaves an invalid slot
    srand(1);
    fresh(); nand[0] = mk("Home", "secret123"); boot(); typed = "192.168.0.7";
    for (int i = 0; i < 20000; i++) {
        if (rand() % 3) app_touch(rand() % 320, rand() % 240); else app_keys(1u << rand() % 11);
        if (rand() % 2) app_touch_move(rand() % 320, rand() % 240);
        if (rand() % 2) app_touch_up();
        if (i % 50 == 0) app_draw();
        for (int s = 0; s < 3; s++) assert(!slot_used(&nand[s]) || nand[s].crc == slot_crc(&nand[s]));
    }
    app_free(); puts("all tests passed"); return 0;
}

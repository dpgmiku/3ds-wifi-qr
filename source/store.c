#include "store.h"
#include "platform.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define BASE SD_ROOT "/wifi-qr"
#define LIB BASE "/networks"
#define BAK BASE "/backups"
#define TEMPLATE BASE "/template.bin"
#define ASIDE BASE "/aside.bin"
#define INTENT BASE "/intent.bin"
#define KEEP_AUTO 5

entry nets[MAX_NETS];
int net_count;
bool store_changed, store_dirty[SLOT_COUNT];
int store_want = -1;
const char *store_locked;
char backups[MAX_BACKUPS][40];
int backup_count;

static wifi_slot raw[SLOT_COUNT], tmpl;
static bool keyed, backed_up;
static struct { char magic[4]; char file[SLOT_COUNT][40]; } aside; // library file waiting for each place

// ---- Files -----------------------------------------------------------------

static bool exists(const char *p) { struct stat st; return stat(p, &st) == 0; }

static bool read_exact(const char *path, void *buf, size_t n) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    bool ok = fread(buf, 1, n, f) == n && fgetc(f) == EOF;
    fclose(f);
    return ok;
}

// Writes a file that must not exist yet, then reads it back to be sure.
static bool write_new(const char *path, const void *a, size_t an, const void *b, size_t bn) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(a, 1, an, f) == an && (!bn || fwrite(b, 1, bn, f) == bn);
    ok = fclose(f) == 0 && ok;
    if (ok) {
        uint8_t *chk = malloc(an + bn);
        ok = chk && read_exact(path, chk, an + bn) && !memcmp(chk, a, an) && (!bn || !memcmp(chk + an, b, bn));
        free(chk);
    }
    if (!ok) remove(path);
    return ok;
}

static bool has_ext(const char *n, const char *ext) {
    size_t a = strlen(n), b = strlen(ext);
    return a > b && !strcasecmp(n + a - b, ext);
}

static void stamp(char out[20]) {
    time_t t = time(NULL);
    strftime(out, 20, "%Y%m%d-%H%M%S", localtime(&t));
}

static bool lib_write(const wifi_slot *s, char file[40]) {
    char path[160], t[20];
    stamp(t);
    for (int i = 0; i < 1000; i++) {
        snprintf(file, 40, "net-%s-%03d.bin", t, i);
        snprintf(path, sizeof path, LIB "/%s", file);
        if (!exists(path)) return write_new(path, s, sizeof *s, NULL, 0);
    }
    return false;
}
static bool lib_remove(const char *file) {
    char path[160];
    snprintf(path, sizeof path, LIB "/%s", file);
    return remove(path) == 0;
}

static bool aside_save(void) {
    bool any = false;
    for (int i = 0; i < SLOT_COUNT; i++) any |= aside.file[i][0] != 0;
    remove(ASIDE);
    memcpy(aside.magic, "WQA1", 4);
    return !any || write_new(ASIDE, &aside, sizeof aside, NULL, 0);
}
static void aside_renamed(const char *from, const char *to) { // editing a library network gives it a new file
    for (int i = 0; i < SLOT_COUNT; i++)
        if (aside.file[i][0] && !strcmp(aside.file[i], from)) { strcpy(aside.file[i], to); aside_save(); }
}
int store_aside(int slot) {
    for (int i = 0; aside.file[slot][0] && i < net_count; i++)
        if (nets[i].slot < 0 && !strcmp(nets[i].file, aside.file[slot])) return i;
    return -1;
}
bool store_only_active(void) {
    for (int i = 0; i < SLOT_COUNT; i++) if (store_aside(i) >= 0) return true;
    return false;
}

// ---- Did the 3DS keep our changes? ------------------------------------------

static struct {
    char magic[4];
    uint32_t pad;
    wifi_slot meant[SLOT_COUNT];   // what we last wrote
    wifi_slot old[2][SLOT_COUNT];  // what the 3DS may still have had in memory
} intent;
static wifi_slot at_start[SLOT_COUNT];
static bool intent_known;

// The same network? Ignores what the 3DS updates by itself, such as the channel.
static bool same_net(const wifi_slot *a, const wifi_slot *b) {
    if (!slot_used(a) || !slot_used(b)) return slot_used(a) == slot_used(b);
    const slot_net *x = slot_active(a), *y = slot_active(b);
    return x->ssid_len == y->ssid_len && x->enc == y->enc && !memcmp(x->ssid, y->ssid, x->ssid_len) &&
           !memcmp(x->pass, y->pass, sizeof x->pass);
}
static void intent_save(void) {
    if (memcmp(intent.old[0], at_start, sizeof at_start)) { // first change since the app was opened
        memcpy(intent.old[1], intent_known ? intent.old[0] : at_start, sizeof at_start);
        memcpy(intent.old[0], at_start, sizeof at_start);
    }
    memcpy(intent.meant, raw, sizeof raw);
    memcpy(intent.magic, "WQI1", 4);
    remove(INTENT);
    intent_known = write_new(INTENT, &intent, sizeof intent, NULL, 0);
}
static bool undone(int i) {
    return intent_known && !same_net(&raw[i], &intent.meant[i]) &&
           (same_net(&raw[i], &intent.old[0][i]) || same_net(&raw[i], &intent.old[1][i]));
}
int store_undone(char meant[33], char found[33]) {
    for (int i = 0; i < SLOT_COUNT; i++)
        if (undone(i)) { slot_name(&intent.meant[i], meant); slot_name(&raw[i], found); return i; }
    return -1;
}
void store_forget(void) { remove(INTENT); intent_known = false; }

// ---- Loading ---------------------------------------------------------------

static int by_name(const void *a, const void *b) {
    const entry *x = a, *y = b;
    char n[33], m[33];
    slot_name(&x->data, n); slot_name(&y->data, m);
    int c = strcasecmp(n, m);
    return c ? c : strcmp(x->file, y->file);
}

void store_reload(void) {
    net_count = 0;
    for (int i = 0; i < SLOT_COUNT; i++)
        if (slot_used(&raw[i])) {
            nets[net_count].data = raw[i];
            nets[net_count].file[0] = 0;
            nets[net_count++].slot = i;
        }
    int first = net_count;
    DIR *d = opendir(LIB);
    struct dirent *e;
    while (d && (e = readdir(d)) && net_count < MAX_NETS) {
        entry *n = &nets[net_count];
        char path[300];
        if (!has_ext(e->d_name, ".bin") || strlen(e->d_name) >= sizeof n->file) continue;
        snprintf(path, sizeof path, LIB "/%s", e->d_name);
        if (!read_exact(path, &n->data, sizeof n->data) || !slot_used(&n->data)) continue;
        strcpy(n->file, e->d_name);
        n->slot = -1;
        net_count++;
    }
    if (d) closedir(d);
    qsort(nets + first, net_count - first, sizeof *nets, by_name);
}

void store_init(void) {
    mkdir(SD_ROOT, 0777); mkdir(BASE, 0777); mkdir(LIB, 0777); mkdir(BAK, 0777);
    store_locked = NULL;
    store_changed = backed_up = false;
    memset(store_dirty, 0, sizeof store_dirty);
    store_want = -1;
    for (int i = 0; i < SLOT_COUNT; i++)
        if (!pl_slot_read(i, &raw[i])) {
            memset(&raw[i], 0, sizeof raw[i]);
            store_locked = "The 3DS would not let this app read its network settings, so nothing can be changed.";
        }
    memcpy(at_start, raw, sizeof raw);
    intent_known = read_exact(INTENT, &intent, sizeof intent) && !memcmp(intent.magic, "WQI1", 4);
    if (!intent_known) memset(&intent, 0, sizeof intent);
    if (!read_exact(ASIDE, &aside, sizeof aside) || memcmp(aside.magic, "WQA1", 4)) memset(&aside, 0, sizeof aside);
    for (int i = 0; i < SLOT_COUNT; i++) aside.file[i][39] = 0;
    store_reload();
    if (store_locked) return;

    bool ok = false;
    for (int i = 0; i < SLOT_COUNT && !ok; i++) ok = slot_make_template(&raw[i], &tmpl);
    if (ok) { // keep it, so the app still works after every network is removed
        remove(TEMPLATE);
        write_new(TEMPLATE, &tmpl, sizeof tmpl, NULL, 0);
    } else
        ok = read_exact(TEMPLATE, &tmpl, sizeof tmpl) && tmpl.crc == slot_crc(&tmpl) && tmpl.manual == 1;
    if (!ok)
        store_locked = "First add one WPA2 network by hand in System Settings. This app compares it with "
                       "what it would write, to be sure it gets the format right on your 3DS.";
    keyed = tmpl.net.key[0] != 0;
}

int store_free_slot(void) {
    if (store_want >= 0 && !slot_used(&raw[store_want])) return store_want;
    for (int i = 0; i < SLOT_COUNT; i++) if (!slot_used(&raw[i]) && store_aside(i) < 0) return i;
    for (int i = 0; i < SLOT_COUNT; i++) if (!slot_used(&raw[i])) return i; // only places that wait for a network
    return -1;
}
int store_find(const char *ssid, size_t len) {
    for (int i = 0; i < net_count; i++) {
        const slot_net *n = slot_active(&nets[i].data);
        if (n->ssid_len == len && !memcmp(n->ssid, ssid, len)) return i;
    }
    return -1;
}

// ---- Changing --------------------------------------------------------------

static const char *SD_FAIL = "Could not write to the SD card. Nothing was changed.";

static const char *slot_put(int i, const wifi_slot *in) {
    if (store_locked) return store_locked;
    if (!backed_up) { // once per session, before the first change
        const char *e = store_backup(true);
        if (e) return e;
    }
    static wifi_slot s, chk;
    s = *in;
    s.crc = slot_used(&s) ? slot_crc(&s) : s.crc;
    if (!pl_slot_write(i, &s)) return "The 3DS refused the change. Nothing was saved.";
    if (!pl_slot_read(i, &chk) || memcmp(&s, &chk, sizeof s)) {
        pl_slot_write(i, &raw[i]);
        return "The 3DS did not store the network correctly, so it was undone.";
    }
    if (!pl_commit()) {
        pl_slot_write(i, &raw[i]);
        return "The 3DS could not save its settings. The change was undone.";
    }
    raw[i] = s;
    store_changed = store_dirty[i] = true;
    intent_save();
    return NULL;
}

void store_new(wifi_slot *out, const char *ssid, size_t len, const char *pass, int enc) {
    *out = tmpl;
    slot_set_basic(out, keyed, ssid, len, pass, enc);
}
void store_edit_basic(wifi_slot *s, const char *ssid, size_t len, const char *pass, int enc) {
    slot_set_basic(s, keyed, ssid, len, pass, enc);
}

const char *store_add_sd(const wifi_slot *s) {
    char file[40];
    if (net_count >= MAX_NETS) return "The list is full. Delete a network first.";
    if (!lib_write(s, file)) return SD_FAIL;
    store_reload();
    return NULL;
}
const char *store_add_slot(const wifi_slot *s, int slot) {
    const char *e = slot_put(slot, s);
    store_reload();
    return e;
}
const char *store_replace(const wifi_slot *s, int slot) {
    char file[40];
    if (store_locked) return store_locked;
    if (!lib_write(&raw[slot], file)) return SD_FAIL; // old one is safe first
    const char *e = slot_put(slot, s);
    if (e) lib_remove(file);
    store_reload();
    return e;
}
const char *store_use(int i, int evict) {
    wifi_slot s = nets[i].data;
    char file[40];
    strcpy(file, nets[i].file);
    const char *e = evict < 0 ? store_add_slot(&s, store_free_slot()) : store_replace(&s, evict);
    if (!e) { lib_remove(file); store_reload(); }
    return e;
}

static const char *slot_clear(int slot) {
    static const wifi_slot empty;
    return slot_put(slot, &empty);
}
const char *store_park(int i) {
    char file[40];
    if (store_locked) return store_locked;
    if (!lib_write(&nets[i].data, file)) return SD_FAIL;
    const char *e = slot_clear(nets[i].slot);
    if (e) lib_remove(file);
    store_reload();
    return e;
}
const char *store_update(int i, const wifi_slot *in) {
    const char *e = NULL;
    if (nets[i].slot >= 0) e = slot_put(nets[i].slot, in);
    else {
        wifi_slot s = *in;
        char file[40];
        s.crc = slot_crc(&s);
        if (!lib_write(&s, file)) return SD_FAIL;
        aside_renamed(nets[i].file, file);
        lib_remove(nets[i].file);
    }
    store_reload();
    return e;
}
const char *store_delete(int i) {
    const char *e = NULL;
    if (nets[i].slot >= 0) e = slot_clear(nets[i].slot);
    else if (!lib_remove(nets[i].file)) e = "Could not delete the file on the SD card.";
    store_reload();
    return e;
}
// Writes and checks all three places, then saves them together, or changes none.
static const char *put_all(const wifi_slot in[SLOT_COUNT]) {
    static wifi_slot chk;
    if (store_locked) return store_locked;
    bool ok = true;
    for (int i = 0; ok && i < SLOT_COUNT; i++)
        ok = pl_slot_write(i, &in[i]) && pl_slot_read(i, &chk) && !memcmp(&chk, &in[i], sizeof chk);
    if (!ok || !pl_commit()) {
        for (int i = 0; i < SLOT_COUNT; i++) pl_slot_write(i, &raw[i]);
        return "The 3DS refused the change. Everything is as before.";
    }
    for (int i = 0; i < SLOT_COUNT; i++)
        if (memcmp(&raw[i], &in[i], sizeof raw[i])) { raw[i] = in[i]; store_changed = store_dirty[i] = true; }
    intent_save();
    return NULL;
}

const char *store_before_restart(void) {
    static wifi_slot now;
    bool empty[SLOT_COUNT];
    if (!store_changed) return NULL;
    for (int i = 0; i < SLOT_COUNT; i++) empty[i] = store_dirty[i] && !slot_used(&raw[i]);
    pl_quiet_network(empty);
    bool ok = true;
    for (int i = 0; i < SLOT_COUNT; i++)
        if (store_dirty[i] || !pl_slot_read(i, &now) || !same_net(&now, &raw[i])) ok = pl_slot_write(i, &raw[i]) && ok;
    return pl_commit() && ok ? NULL : "The 3DS could not save the change. Please try again.";
}

const char *store_live(int slot) {
    static wifi_slot now;
    for (int i = 0; i < SLOT_COUNT; i++)
        if (i != slot && store_dirty[i]) return "More than one connection was changed. This only works for a single one, so please restart.";
    if (!slot_manual(&raw[slot])) return "This does not work for networks set up with WPS. Please restart.";
    bool ok = pl_live_update(slot, &raw[slot]), moved = false;
    for (int i = 0; i < SLOT_COUNT; i++) // whatever the service did, the saved settings stay ours
        if (!pl_slot_read(i, &now) || !same_net(&now, &raw[i])) moved = pl_slot_write(i, &raw[i]) || moved;
    if (moved) pl_commit();
    if (!ok || moved) return "The 3DS did not take it over. Your change is saved and works after a restart.";
    store_dirty[slot] = store_changed = false;
    return NULL;
}

const char *store_repair(void) {
    static wifi_slot in[SLOT_COUNT];
    const char *e = store_backup(true);
    if (e) return e;
    for (int i = 0; i < SLOT_COUNT; i++) in[i] = undone(i) ? intent.meant[i] : raw[i];
    e = put_all(in);
    store_reload();
    return e;
}


const char *store_reorder(const int order[SLOT_COUNT]) {
    static wifi_slot in[SLOT_COUNT];
    char file[SLOT_COUNT][40];
    if (store_locked) return store_locked;
    const char *e = store_backup(true); // always, because every place is rewritten
    if (e) return e;
    for (int i = 0; i < SLOT_COUNT; i++) { in[i] = raw[order[i]]; strcpy(file[i], aside.file[order[i]]); }
    if ((e = put_all(in))) return e;
    memcpy(aside.file, file, sizeof file);
    aside_save();
    store_reload();
    return NULL;
}

const char *store_only(int slot) {
    static wifi_slot in[SLOT_COUNT];
    char file[SLOT_COUNT][40] = {{0}};
    if (store_locked) return store_locked;
    const char *e = store_backup(true);
    if (e) return e;
    for (int i = 0; i < SLOT_COUNT; i++) {
        in[i] = raw[i];
        if (i == slot || !slot_used(&raw[i])) continue;
        if (!e && !lib_write(&raw[i], file[i])) { file[i][0] = 0; e = SD_FAIL; }
        memset(&in[i], 0, sizeof in[i]);
    }
    char before[SLOT_COUNT][40];
    memcpy(before, aside.file, sizeof before);
    for (int i = 0; i < SLOT_COUNT; i++) if (file[i][0]) strcpy(aside.file[i], file[i]);
    if (!e && !aside_save()) e = SD_FAIL;
    if (!e) e = put_all(in);
    if (e) { // the networks never left their places, so drop the copies
        memcpy(aside.file, before, sizeof before);
        aside_save();
        for (int i = 0; i < SLOT_COUNT; i++) if (file[i][0]) lib_remove(file[i]);
    }
    store_reload();
    return e;
}

const char *store_use_all(int *left) {
    static wifi_slot in[SLOT_COUNT];
    bool back[SLOT_COUNT] = {false};
    *left = 0;
    if (store_locked) return store_locked;
    const char *e = store_backup(true);
    if (e) return e;
    for (int i = 0; i < SLOT_COUNT; i++) {
        int n = store_aside(i);
        in[i] = raw[i];
        if (n < 0) continue;
        if (slot_used(&raw[i])) { ++*left; continue; } // something new lives there now
        in[i] = nets[n].data;
        back[i] = true;
    }
    if (!(e = put_all(in))) {
        for (int i = 0; i < SLOT_COUNT; i++) if (back[i]) lib_remove(aside.file[i]);
        memset(aside.file, 0, sizeof aside.file);
        aside_save();
    }
    store_reload();
    return e;
}

const char *store_dns_all(bool automatic, const uint8_t d1[4], const uint8_t d2[4]) {
    if (store_locked) return store_locked;
    for (int s = 0; s < SLOT_COUNT; s++) {
        if (!slot_used(&raw[s]) || (automatic && !raw[s].dhcp)) continue; // fixed IP needs fixed DNS
        wifi_slot n = raw[s];
        n.auto_dns = automatic;
        memcpy(n.dns1, d1, 4); memcpy(n.dns2, d2, 4);
        const char *e = slot_put(s, &n);
        if (e) { store_reload(); return e; }
    }
    for (int i = 0; i < net_count; i++) { // edit library files without re-sorting mid-loop
        if (nets[i].slot >= 0 || (automatic && !nets[i].data.dhcp)) continue;
        wifi_slot n = nets[i].data;
        char file[40];
        n.auto_dns = automatic;
        memcpy(n.dns1, d1, 4); memcpy(n.dns2, d2, 4);
        n.crc = slot_crc(&n);
        if (!lib_write(&n, file)) { store_reload(); return "The SD card is full. Some networks keep their old DNS."; }
        aside_renamed(nets[i].file, file);
        lib_remove(nets[i].file);
    }
    store_reload();
    return NULL;
}

// ---- Backups: "WQB1", count, then count times { int32 slot, 0xC00 bytes } --

typedef struct { int32_t slot; wifi_slot data; } bak_rec;
typedef struct { char magic[4]; uint32_t count; } bak_head;

static int newest_first(const void *a, const void *b) { // names are kind-YYYYMMDD-HHMMSS-n
    return strcmp(strchr((const char *)b, '-'), strchr((const char *)a, '-'));
}
void store_list_backups(void) {
    backup_count = 0;
    DIR *d = opendir(BAK);
    struct dirent *e;
    while (d && (e = readdir(d)) && backup_count < MAX_BACKUPS)
        if (has_ext(e->d_name, ".wqb") && strlen(e->d_name) < 40 && strchr(e->d_name, '-'))
            strcpy(backups[backup_count++], e->d_name);
    if (d) closedir(d);
    qsort(backups, backup_count, sizeof *backups, newest_first);
}

const char *store_backup(bool automatic) {
    int n = SLOT_COUNT;
    for (int i = 0; i < net_count; i++) n += nets[i].slot < 0;
    bak_rec *r = malloc(n * sizeof *r);
    if (!r) return "Not enough memory for a backup. Nothing was changed.";
    for (int i = 0; i < SLOT_COUNT; i++) { r[i].slot = i; r[i].data = raw[i]; }
    for (int i = 0, k = SLOT_COUNT; i < net_count; i++)
        if (nets[i].slot < 0) { r[k].slot = -1; r[k++].data = nets[i].data; }
    bak_head h = {{'W', 'Q', 'B', '1'}, n};
    char t[20], path[128];
    stamp(t);
    bool ok = false;
    for (int i = 0; i < 10 && !ok; i++) {
        snprintf(path, sizeof path, BAK "/%s-%s-%d.wqb", automatic ? "auto" : "manual", t, i);
        if (!exists(path)) { ok = write_new(path, &h, sizeof h, r, n * sizeof *r); break; }
    }
    free(r);
    if (!ok) return "Could not write a backup to the SD card. Nothing was changed.";
    backed_up = true;
    store_list_backups();
    for (int i = 0, seen = 0; i < backup_count; i++)
        if (!strncmp(backups[i], "auto-", 5) && ++seen > KEEP_AUTO) {
            snprintf(path, sizeof path, BAK "/%s", backups[i]);
            remove(path);
        }
    store_list_backups();
    return NULL;
}

static bool have_same(const wifi_slot *s) {
    for (int i = 0; i < net_count; i++)
        if (!memcmp(&nets[i].data.enabled, &s->enabled, 0x410)) return true;
    return false;
}

const char *store_restore(const char *file) {
    if (store_locked) return store_locked;
    char path[160];
    snprintf(path, sizeof path, BAK "/%s", file);
    FILE *f = fopen(path, "rb");
    bak_head h;
    if (!f) return "Could not open the backup.";
    bool ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, "WQB1", 4) && h.count >= SLOT_COUNT &&
              h.count <= MAX_NETS + SLOT_COUNT;
    bak_rec *r = ok ? malloc(h.count * sizeof *r) : NULL;
    ok = r && fread(r, sizeof *r, h.count, f) == h.count;
    fclose(f);
    for (int i = 0; ok && i < SLOT_COUNT; i++) ok = r[i].slot == i;
    if (!ok) { free(r); return "This backup is damaged. Nothing was changed."; }
    const char *e = store_backup(true); // so a restore can be undone
    for (int i = 0; !e && i < SLOT_COUNT; i++)
        if (memcmp(&raw[i], &r[i].data, sizeof raw[i])) e = slot_put(i, &r[i].data);
    if (!e) { memset(aside.file, 0, sizeof aside.file); aside_save(); }
    store_reload();
    for (uint32_t i = SLOT_COUNT; !e && i < h.count; i++)
        if (!have_same(&r[i].data)) e = store_add_sd(&r[i].data);
    free(r);
    return e;
}

const char *store_import(int *added) {
    *added = 0;
    DIR *d = opendir(SD_ROOT "/WifiManager");
    if (!d) return "No WifiManager backups found in /3ds/WifiManager.";
    struct dirent *e;
    const char *err = NULL;
    while (!err && (e = readdir(d))) {
        char path[400];
        static wifi_slot s;
        if (!has_ext(e->d_name, ".bin")) continue;
        snprintf(path, sizeof path, SD_ROOT "/WifiManager/%s", e->d_name);
        if (!read_exact(path, &s, sizeof s) || !slot_used(&s) || s.crc != slot_crc(&s) || have_same(&s)) continue;
        if (!(err = store_add_sd(&s))) ++*added;
    }
    closedir(d);
    return err;
}

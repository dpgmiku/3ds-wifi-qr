// Networks in the three console slots plus an unlimited library on the SD card.
// Library files are raw 0xC00-byte slots, the same format WifiManager uses.
#pragma once
#include "net.h"

#define MAX_NETS 128
typedef struct {
    wifi_slot data;
    int slot;       // 0..2, or -1 when stored on the SD card
    char file[40];  // library file name when slot is -1
} entry;

extern entry nets[MAX_NETS];
extern int net_count;
extern bool store_changed;       // a console slot was changed in this session
extern bool store_dirty[SLOT_COUNT]; // which ones: the 3DS uses them after a restart
extern int store_want;           // place to fill first if it is free, or -1
extern const char *store_locked; // why nothing may be written, or NULL

// Functions returning const char* give NULL on success or a message to show.
void store_init(void);
void store_reload(void);
int store_free_slot(void); // -1 if all three are used
int store_find(const char *ssid, size_t len);

void store_new(wifi_slot *out, const char *ssid, size_t len, const char *pass, int enc);
void store_edit_basic(wifi_slot *s, const char *ssid, size_t len, const char *pass, int enc);

const char *store_add_slot(const wifi_slot *s, int slot);  // slot must be free
const char *store_add_sd(const wifi_slot *s);
const char *store_replace(const wifi_slot *s, int slot);   // old one moves to SD
const char *store_use(int i, int evict);                   // SD -> slot; evict -1 = free slot
const char *store_park(int i);                             // slot -> SD
const char *store_update(int i, const wifi_slot *s);
const char *store_delete(int i);
// Place i gets what is now in place order[i]. All three change, or none.
const char *store_reorder(const int order[SLOT_COUNT]);
const char *store_dns_all(bool automatic, const uint8_t d1[4], const uint8_t d2[4]);

// "Only use this one": the other two wait on the SD card and remember their
// places. A 3DS can only join what is saved on it, so this is a sure choice.
const char *store_only(int slot);
const char *store_use_all(int *left); // left = how many stay on the SD card because their place was taken
int store_aside(int slot);            // index in nets of the network waiting for this place, or -1
bool store_only_active(void);

// EXPERIMENT: uses one changed place without a restart.
const char *store_live(int slot);

// Makes sure our changes are the last thing written before a restart.
const char *store_before_restart(void);
// After a start: a place where the 3DS put an earlier network back over our
// change, or -1. Repair writes what was meant, forget accepts what is there.
int store_undone(char meant[33], char found[33]);
const char *store_repair(void);
void store_forget(void);

#define MAX_BACKUPS 64
extern char backups[MAX_BACKUPS][40]; // newest first
extern int backup_count;
void store_list_backups(void);
const char *store_backup(bool automatic);
const char *store_restore(const char *file);
const char *store_import(int *added);

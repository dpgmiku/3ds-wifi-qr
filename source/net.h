// Platform-independent logic: QR text parsing, key derivation, slot layout.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { SEC_OPEN, SEC_WPA } wifi_sec;

typedef struct {
    char ssid[33];
    size_t ssid_len;
    char pass[64];
    wifi_sec sec;
} wifi_creds;

// Returns NULL on success, otherwise a message to show the user.
const char *wifi_qr_parse(const char *text, size_t len, wifi_creds *out);

// The text of a Wi-Fi QR code for a saved network (at most WIFI_QR_MAX bytes),
// the reverse of wifi_qr_parse. Returns NULL, or why it cannot be shared.
#define WIFI_QR_MAX 220
struct wifi_slot_s;
const char *wifi_qr_make(const struct wifi_slot_s *s, char out[WIFI_QR_MAX]);

// Several networks in as few codes as possible, for another 3DS with this app.
// One code holds: "WQN1", part, parts, set, then per network: name length,
// security, password length, name, password; and a CRC-16 of it all.
#define PACK_MAX 271 // what a version 10 code holds, the densest the camera reads reliably
typedef struct { char ssid[33], pass[65]; uint8_t ssid_len, enc; } net_info;
bool net_info_from(const struct wifi_slot_s *s, net_info *out); // false if it cannot be shared
int pack_count(const net_info *n, int count);                   // how many codes are needed
int pack_part(const net_info *n, int count, int part, uint8_t out[PACK_MAX]); // returns its length
bool is_pack(const char *data, int len);
// Returns how many networks it holds, or -1 if damaged.
int unpack_part(const char *data, int len, int *part, int *parts, int *set, net_info *out, int max);

// What Nintendo's support pages say about a failed connection. `brief` fits
// next to a connection, the return value is a full sentence or two.
const char *connect_error(uint32_t code, const char **brief);

void wpa_pmk(const char *pass, const uint8_t *ssid, size_t ssid_len, uint8_t out[32]);
uint16_t crc16_arc(const uint8_t *p, size_t n);

// Slot layout: facts from LiquidFenrir's WifiManager and 3dbrew.
#define SLOT_BLK 0x00080000
#define SLOT_COUNT 3
#define ENC_OPEN 0
#define ENC_WPA 4
#define ENC_WPA2_AES 7

typedef struct {
    char ssid[0x20];
    uint8_t ssid_len;
    uint8_t enc;
    uint8_t pad1[2];
    char pass[0x40];
    uint8_t key[0x20];
    uint8_t pad2[0x20];
} __attribute__((packed)) slot_net;

typedef struct wifi_slot_s {
    uint16_t version;
    uint16_t crc; // over 0x410 bytes starting at offset 4
    uint8_t enabled;
    uint8_t manual; // 1 = set up by hand
    uint8_t pad1[2];
    slot_net net;
    uint8_t multi_enable, multi_type, multi_count, pad2;
    slot_net multi[4];
    uint8_t dhcp, auto_dns, pad3[2];
    uint8_t ip[4], gateway[4], mask[4], dns1[4], dns2[4];
    uint8_t test_ok, group_privacy, pad4[2];
    uint8_t ip_to_use[4], ap_mac[6], channel, pad5;
    uint8_t proxy_enable, proxy_auth;
    uint16_t proxy_port;
    char proxy_url[0x30];
    uint8_t pad6[0x34];
    char proxy_user[0x20], proxy_pass[0x20];
    uint16_t upnp, mtu;
    uint8_t pad7[0x7EC];
} __attribute__((packed)) wifi_slot;

_Static_assert(sizeof(wifi_slot) == 0xC00, "wifi slot must be 0xC00 bytes");

uint16_t slot_crc(const wifi_slot *s);
bool slot_used(const wifi_slot *s);
bool slot_manual(const wifi_slot *s); // false for WPS/AOSS networks
const slot_net *slot_active(const wifi_slot *s);
void slot_name(const wifi_slot *s, char out[33]);
void slot_pass(const wifi_slot *s, char out[65]);
const char *enc_name(int enc);

// Turns a network the console saved itself into a blank template, but only if
// we can reproduce its checksum and WPA key. That proves our understanding of
// the format on this exact console before anything is written.
bool slot_make_template(const wifi_slot *s, wifi_slot *out);

void slot_forget_session(wifi_slot *s);
void slot_set_basic(wifi_slot *s, bool keyed, const char *ssid, size_t ssid_len, const char *pass, int enc);

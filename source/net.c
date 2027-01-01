#include "net.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

// ---- QR text: WIFI:T:WPA;S:name;P:secret;H:false;; -------------------------

static const char *take(const char *p, const char *end, char *dst, size_t cap, size_t *n) {
    *n = 0;
    while (p < end && *p != ';') {
        if (*p == '\\' && p + 1 < end) p++;
        if (*n < cap) dst[*n] = *p;
        (*n)++; // keeps counting past cap so callers can detect overflow
        p++;
    }
    return p < end ? p + 1 : end;
}

const char *wifi_qr_parse(const char *text, size_t len, wifi_creds *out) {
    memset(out, 0, sizeof *out);
    if (len < 5 || strncasecmp(text, "WIFI:", 5)) return "Not a Wi-Fi QR code.";

    const char *p = text + 5, *end = text + len;
    char type[16] = "", skip[1];
    size_t tn = 0, pn = 0, n;
    while (p < end) {
        if (*p == ';') { p++; continue; }
        if (p + 1 >= end || p[1] != ':') { p = take(p, end, skip, 0, &n); continue; }
        char key = *p;
        p += 2;
        if (key == 'S') p = take(p, end, out->ssid, 32, &out->ssid_len);
        else if (key == 'P') p = take(p, end, out->pass, 63, &pn);
        else if (key == 'T') p = take(p, end, type, sizeof type - 1, &tn);
        else p = take(p, end, skip, 0, &n);
    }

    if (!out->ssid_len) return "The code has no network name.";
    if (out->ssid_len > 32) return "Network name is too long.";
    if (!tn || !strcasecmp(type, "nopass")) {
        if (pn) return "The code has a password but no security type.";
        out->sec = SEC_OPEN;
        return NULL;
    }
    if (!strcasecmp(type, "SAE")) return "WPA3 network: the 3DS only supports up to WPA2.";
    if (!strcasecmp(type, "WEP")) return "WEP is not supported by this app.";
    if (strcasecmp(type, "WPA") && strcasecmp(type, "WPA2")) return "Unsupported security type.";
    if (pn < 8 || pn > 63) return "WPA password must be 8 to 63 characters.";
    out->sec = SEC_WPA;
    return NULL;
}

// ---- SHA-1 / HMAC / PBKDF2 (WPA key derivation) ----------------------------

#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static void sha1_block(uint32_t h[5], const uint8_t *b) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)b[i*4] << 24 | (uint32_t)b[i*4+1] << 16 | (uint32_t)b[i*4+2] << 8 | b[i*4+3];
    for (int i = 16; i < 80; i++) w[i] = ROL(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
    uint32_t a = h[0], c = h[2], d = h[3], e = h[4], B = h[1];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (B & c) | (~B & d);          k = 0x5A827999; }
        else if (i < 40) { f = B ^ c ^ d;                   k = 0x6ED9EBA1; }
        else if (i < 60) { f = (B & c) | (B & d) | (c & d); k = 0x8F1BBCDC; }
        else             { f = B ^ c ^ d;                   k = 0xCA62C1D6; }
        uint32_t t = ROL(a, 5) + f + e + k + w[i];
        e = d; d = c; c = ROL(B, 30); B = a; a = t;
    }
    h[0] += a; h[1] += B; h[2] += c; h[3] += d; h[4] += e;
}

static const uint32_t IV[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};

// Finish a hash whose first 64-byte block is already in `start`; n <= 55.
static void sha1_tail(const uint32_t start[5], const uint8_t *m, size_t n, uint8_t out[20]) {
    uint8_t b[64] = {0};
    uint32_t h[5], bits = (64 + n) * 8;
    memcpy(h, start, 20);
    memcpy(b, m, n);
    b[n] = 0x80;
    b[62] = bits >> 8; b[63] = bits;
    sha1_block(h, b);
    for (int i = 0; i < 20; i++) out[i] = h[i/4] >> (24 - 8 * (i % 4));
}

void wpa_pmk(const char *pass, const uint8_t *ssid, size_t ssid_len, uint8_t out[32]) {
    uint8_t ipad[64], opad[64], salt[36], u[20], t[20];
    uint32_t hi[5], ho[5];
    size_t pl = strlen(pass); // always <= 63
    for (size_t i = 0; i < 64; i++) {
        uint8_t k = i < pl ? (uint8_t)pass[i] : 0;
        ipad[i] = k ^ 0x36; opad[i] = k ^ 0x5C;
    }
    memcpy(hi, IV, 20); sha1_block(hi, ipad);
    memcpy(ho, IV, 20); sha1_block(ho, opad);
    memcpy(salt, ssid, ssid_len);
    for (int blk = 1, off = 0; off < 32; blk++, off += 20) {
        memset(salt + ssid_len, 0, 3);
        salt[ssid_len + 3] = blk;
        sha1_tail(hi, salt, ssid_len + 4, u);
        sha1_tail(ho, u, 20, u);
        memcpy(t, u, 20);
        for (int i = 1; i < 4096; i++) {
            sha1_tail(hi, u, 20, u);
            sha1_tail(ho, u, 20, u);
            for (int j = 0; j < 20; j++) t[j] ^= u[j];
        }
        memcpy(out + off, t, off + 20 <= 32 ? 20 : 32 - off);
    }
}

// ---- Slots -----------------------------------------------------------------

uint16_t crc16_arc(const uint8_t *p, size_t n) {
    uint16_t c = 0;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++) c = c & 1 ? (c >> 1) ^ 0xA001 : c >> 1;
    }
    return c;
}


uint16_t slot_crc(const wifi_slot *s) { return crc16_arc((const uint8_t *)s + 4, 0x410); }

static bool has_main(const wifi_slot *s) { return s->enabled && s->net.ssid_len && s->net.ssid_len <= 32; }
static bool has_multi(const wifi_slot *s) {
    return s->multi_enable && s->multi[0].ssid_len && s->multi[0].ssid_len <= 32;
}
bool slot_used(const wifi_slot *s) { return has_main(s) || has_multi(s); }
bool slot_manual(const wifi_slot *s) { return has_main(s); }
const slot_net *slot_active(const wifi_slot *s) { return has_main(s) ? &s->net : &s->multi[0]; }

void slot_name(const wifi_slot *s, char out[33]) {
    memset(out, 0, 33);
    if (slot_used(s)) memcpy(out, slot_active(s)->ssid, slot_active(s)->ssid_len);
}
void slot_pass(const wifi_slot *s, char out[65]) {
    memcpy(out, slot_active(s)->pass, 64);
    out[64] = 0;
}

const char *enc_name(int enc) {
    static const char *n[] = {"None (open)", "WEP", "WEP", "WEP", "WPA", "WPA2 (TKIP)", "WPA (AES)", "WPA2"};
    return enc >= 0 && enc < 8 ? n[enc] : "Unknown";
}

bool slot_make_template(const wifi_slot *s, wifi_slot *out) {
    if (!slot_used(s) || s->crc != slot_crc(s)) return false;
    const slot_net *n = slot_active(s);
    if (n->enc < ENC_WPA || n->enc > ENC_WPA2_AES) return false;
    char pass[65];
    slot_pass(s, pass);
    size_t len = strlen(pass);
    if (len < 8 || len > 63) return false;
    uint8_t want[32], zero[32] = {0};
    wpa_pmk(pass, (const uint8_t *)n->ssid, n->ssid_len, want);
    bool keyed = !memcmp(want, n->key, 32);
    if (!keyed && memcmp(zero, n->key, 32)) return false;

    *out = *s;
    memset(&out->net, 0, sizeof out->net);
    memset(out->net.key, keyed ? 0xFF : 0, 32); // remembers whether this console stores keys
    out->enabled = out->manual = 1;
    out->multi_enable = out->multi_type = out->multi_count = 0;
    memset(out->multi, 0, sizeof out->multi);
    out->dhcp = out->auto_dns = 1;
    memset(out->ip, 0, 20); // ip, gateway, mask, dns1, dns2
    slot_forget_session(out);
    out->proxy_enable = out->proxy_auth = 0;
    out->proxy_port = 1;
    memset(out->proxy_url, 0, sizeof out->proxy_url);
    memset(out->proxy_user, 0, sizeof out->proxy_user);
    memset(out->proxy_pass, 0, sizeof out->proxy_pass);
    if (out->mtu < 576 || out->mtu > 1500) out->mtu = 1400;
    out->crc = slot_crc(out);
    return true;
}

void slot_forget_session(wifi_slot *s) {
    memset(s->ip_to_use, 0, sizeof s->ip_to_use);
    memset(s->ap_mac, 0, sizeof s->ap_mac);
    s->channel = 0;
}

void slot_set_basic(wifi_slot *s, bool keyed, const char *ssid, size_t ssid_len, const char *pass, int enc) {
    memset(&s->net, 0, sizeof s->net);
    memcpy(s->net.ssid, ssid, ssid_len);
    s->net.ssid_len = ssid_len;
    s->net.enc = enc;
    if (enc >= ENC_WPA) {
        memcpy(s->net.pass, pass, strlen(pass));
        if (keyed) wpa_pmk(pass, (const uint8_t *)ssid, ssid_len, s->net.key);
    }
    slot_forget_session(s);
    s->crc = slot_crc(s);
}

static char *escape(char *o, const char *t, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (strchr("\\;,:\"", t[i])) *o++ = '\\';
        *o++ = t[i];
    }
    return o;
}

const char *wifi_qr_make(const wifi_slot *s, char out[WIFI_QR_MAX]) { // longest: 2 * 32 + 2 * 63 + 18
    const slot_net *n = slot_active(s);
    char pass[65];
    slot_pass(s, pass);
    size_t len = strlen(pass);
    if (n->enc != ENC_OPEN && n->enc < ENC_WPA) return "WEP networks cannot be shared.";
    if (n->enc >= ENC_WPA && (len < 8 || len > 63)) return "The 3DS does not know this network's password, so it cannot be shared.";
    char *o = out;
    o += sprintf(o, "WIFI:T:%s;S:", n->enc >= ENC_WPA ? "WPA" : "nopass");
    o = escape(o, n->ssid, n->ssid_len);
    if (n->enc >= ENC_WPA) { o += sprintf(o, ";P:"); o = escape(o, pass, len); }
    strcpy(o, ";;");
    return NULL;
}

// ---- Several networks in one code ------------------------------------------

#define PACK_HEAD 7
#define PACK_ROOM (PACK_MAX - PACK_HEAD - 2)

bool net_info_from(const wifi_slot *s, net_info *o) {
    const slot_net *n = slot_active(s);
    memset(o, 0, sizeof *o);
    slot_name(s, o->ssid);
    slot_pass(s, o->pass);
    o->ssid_len = n->ssid_len;
    o->enc = n->enc;
    size_t len = strlen(o->pass);
    if (n->enc == ENC_OPEN) { memset(o->pass, 0, sizeof o->pass); return true; }
    return n->enc >= ENC_WPA && n->enc <= ENC_WPA2_AES && len >= 8 && len <= 63;
}

static int info_size(const net_info *n) { return 3 + n->ssid_len + (int)strlen(n->pass); }

int pack_count(const net_info *n, int count) {
    int parts = 1, used = 0;
    for (int i = 0; i < count; i++) {
        if (used + info_size(&n[i]) > PACK_ROOM) { parts++; used = 0; }
        used += info_size(&n[i]);
    }
    return parts;
}

int pack_part(const net_info *n, int count, int part, uint8_t out[PACK_MAX]) {
    int at = 0, used = 0, o = PACK_HEAD;
    memcpy(out, "WQN1", 4);
    out[4] = part;
    out[5] = pack_count(n, count);
    out[6] = crc16_arc((const uint8_t *)n, count * sizeof *n); // tells sets apart
    for (int i = 0; i < count; i++) {
        int size = info_size(&n[i]), pl = size - 3 - n[i].ssid_len;
        if (used + size > PACK_ROOM) { at++; used = 0; }
        used += size;
        if (at != part) continue;
        out[o++] = n[i].ssid_len; out[o++] = n[i].enc; out[o++] = pl;
        memcpy(out + o, n[i].ssid, n[i].ssid_len); o += n[i].ssid_len;
        memcpy(out + o, n[i].pass, pl); o += pl;
    }
    uint16_t crc = crc16_arc(out, o);
    out[o++] = crc; out[o++] = crc >> 8;
    return o;
}

bool is_pack(const char *d, int len) { return len >= 4 && !memcmp(d, "WQN", 3); }

int unpack_part(const char *data, int len, int *part, int *parts, int *set, net_info *out, int max) {
    const uint8_t *d = (const uint8_t *)data;
    if (len < PACK_HEAD + 2 || memcmp(d, "WQN1", 4) || crc16_arc(d, len - 2) != (d[len - 2] | d[len - 1] << 8)) return -1;
    *part = d[4]; *parts = d[5]; *set = d[6];
    if (*parts < 1 || *parts > 64 || *part >= *parts) return -1;
    int i = PACK_HEAD, end = len - 2, n = 0;
    while (i < end) {
        if (i + 3 > end) return -1;
        int sl = d[i], enc = d[i + 1], pl = d[i + 2];
        i += 3;
        bool open = enc == ENC_OPEN;
        if (sl < 1 || sl > 32 || i + sl + pl > end || (open ? pl != 0 : enc < ENC_WPA || enc > ENC_WPA2_AES || pl < 8 || pl > 63)) return -1;
        if (n >= max) return -1;
        net_info *o = &out[n++];
        memset(o, 0, sizeof *o);
        memcpy(o->ssid, d + i, sl); i += sl;
        memcpy(o->pass, d + i, pl); i += pl;
        if (memchr(o->ssid, 0, sl) || memchr(o->pass, 0, pl)) return -1;
        o->ssid_len = sl; o->enc = enc;
    }
    return n;
}

const char *connect_error(uint32_t code, const char **brief) {
    int c = code % 10000; // shown as 003-xxxx
    if (c == 1099 || (c >= 4000 && c <= 4199)) {
        *brief = "Not in range";
        return "The 3DS cannot find this network. It may be out of range, switched off, or only on 5 GHz, which the 3DS does not support.";
    }
    if (c >= 1400 && c <= 1403) { *brief = "Wrong password?"; return "The password is probably wrong."; }
    if (c >= 1100 && c <= 1199) {
        *brief = "Not accepted";
        return "The network is there, but did not let the 3DS in. Most likely the password is wrong. A weak signal can also cause this.";
    }
    if (c >= 2100 && c <= 2199) { *brief = "No internet"; return "The Wi-Fi itself seems to work, but it has no internet connection."; }
    if (c >= 3000 && c <= 3099) {
        *brief = "No internet";
        return "The Wi-Fi works, but the internet does not. Hotels and cafes often need you to sign in with the browser first.";
    }
    *brief = "No connection";
    return "Check that the network is in range, on 2.4 GHz, and the password is right.";
}

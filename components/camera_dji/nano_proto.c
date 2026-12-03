// nano_proto.c -- see nano_proto.h.
#include "nano_proto.h"

#include <string.h>

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// CRC8: polynomial 0x31 reflected (0x8C), seed 0x77.
uint8_t nano_crc8(const uint8_t *b, size_t n)
{
    uint8_t c = 0x77;
    for (size_t i = 0; i < n; i++) {
        c ^= b[i];
        for (int k = 0; k < 8; k++) { c = (c & 1) ? (uint8_t)((c >> 1) ^ 0x8C) : (uint8_t)(c >> 1); }
    }
    return c;
}

// CRC16: polynomial 0x1021 reflected (0x8408), seed 0x3692, no final xor.
uint16_t nano_crc16(const uint8_t *b, size_t n)
{
    uint16_t c = 0x3692;
    for (size_t i = 0; i < n; i++) {
        c ^= b[i];
        for (int k = 0; k < 8; k++) { c = (c & 1) ? (uint16_t)((c >> 1) ^ 0x8408) : (uint16_t)(c >> 1); }
    }
    return c;
}

size_t nano_build(uint8_t *out, size_t cap, uint8_t receiver, uint16_t seq, uint8_t flags,
                  uint8_t cmd_set, uint8_t cmd_id, const uint8_t *payload, uint16_t n)
{
    return nano_build_from(out, cap, NANO_ADDR_APP, receiver, seq, flags, cmd_set, cmd_id, payload, n);
}

size_t nano_build_from(uint8_t *out, size_t cap, uint8_t sender, uint8_t receiver, uint16_t seq,
                       uint8_t flags, uint8_t cmd_set, uint8_t cmd_id, const uint8_t *payload, uint16_t n)
{
    size_t len = (size_t)NANO_OVERHEAD + n;
    if (len > cap || len > 0x3FF) { return 0; }
    out[0] = NANO_SOF;
    out[1] = (uint8_t)len;
    out[2] = (uint8_t)(0x04 | ((len >> 8) & 0x03));
    out[3] = nano_crc8(out, 3);
    out[4] = sender;
    out[5] = receiver;
    out[6] = (uint8_t)(seq >> 8);
    out[7] = (uint8_t)seq;
    out[8] = flags;
    out[9] = cmd_set;
    out[10] = cmd_id;
    if (n) { memcpy(&out[NANO_HDR_LEN], payload, n); }
    uint16_t crc = nano_crc16(out, len - 2);
    out[len - 2] = (uint8_t)crc;
    out[len - 1] = (uint8_t)(crc >> 8);
    return len;
}

void nano_reasm_reset(nano_reasm_t *r) { memset(r, 0, sizeof(*r)); }
void nano_reasm_flush(nano_reasm_t *r) { r->have = 0; r->consumed = 0; r->skip = 0; }

static void drop(nano_reasm_t *r, uint16_t n)
{
    if (n >= r->have) { r->have = 0; return; }
    memmove(r->buf, r->buf + n, r->have - n);
    r->have = (uint16_t)(r->have - n);
}

// Emit every complete frame at the head of the buffer.
static void pump(nano_reasm_t *r, void (*emit)(const nano_frame_t *, void *), void *arg)
{
    for (;;) {
        uint16_t k = 0;
        while (k < r->have && r->buf[k] != NANO_SOF) { k++; }
        if (k) { r->junk += k; drop(r, k); }
        if (r->have < 4) { return; }
        uint16_t len = (uint16_t)(r->buf[1] | ((r->buf[2] & 0x03) << 8));
        if (nano_crc8(r->buf, 3) != r->buf[3] || len < NANO_OVERHEAD) {
            r->junk++; drop(r, 1);                       // a false start byte costs one byte only
            continue;
        }
        if (len > NANO_FRAME_MAX) {
            r->too_long++;
            r->skip = (uint16_t)(len - r->have);         // len > buffer >= have
            r->have = 0;
            return;
        }
        if (r->have < len) { return; }
        uint16_t crc = nano_crc16(r->buf, (size_t)len - 2);
        if (le16(&r->buf[len - 2]) != crc) {
            r->bad_crc++; drop(r, 1);
            continue;
        }
        nano_frame_t f = {
            .sender = r->buf[4], .receiver = r->buf[5],
            .seq = (uint16_t)((r->buf[6] << 8) | r->buf[7]),
            .flags = r->buf[8], .cmd_set = r->buf[9], .cmd_id = r->buf[10],
            .payload = &r->buf[NANO_HDR_LEN], .payload_len = (uint16_t)(len - NANO_OVERHEAD),
        };
        emit(&f, arg);
        drop(r, len);
    }
}

void nano_reasm_feed(nano_reasm_t *r, const uint8_t *data, uint16_t len,
                     void (*emit)(const nano_frame_t *f, void *arg), void *arg)
{
    while (len) {
        if (r->skip) {
            uint16_t s = r->skip < len ? r->skip : len;
            r->skip = (uint16_t)(r->skip - s); data += s; len = (uint16_t)(len - s);
            continue;
        }
        uint16_t room = (uint16_t)(NANO_FRAME_MAX - r->have);
        uint16_t c = len < room ? len : room;
        memcpy(r->buf + r->have, data, c);
        r->have = (uint16_t)(r->have + c); data += c; len = (uint16_t)(len - c);
        pump(r, emit, arg);
        if (r->have == NANO_FRAME_MAX) { r->junk++; drop(r, 1); }   // cannot happen; never loop forever
    }
}

bool nano_mode_known(uint8_t mode)
{
    switch (mode) {
    case 0x00:      // slow motion
    case 0x01:      // video
    case 0x02:      // timelapse
    case 0x05:      // photo
    case 0x0A:      // hyperlapse
    case 0x28:      // SuperNight
        return true;
    default:
        return false;
    }
}

// Status push offsets (payload): 0 flags word (bits 6-7 record state), 4 work mode,
// 9 SD free MB u32, 17 time left s u16, 29 clip time s u16, 57 shooting mode.
// verified: KonradIT/osmosis MEDIA_PROTOCOL.md:877-889 @ 858c302210a813fd76b7aa0cc98e424f271fa991;
// KonradIT/DJI-ESP32-Remote mediaprotocol/osmo_duml.h:230-243 @ 354dd83e2afb31e329bb41189ab8c93561eecafb;
// FPVShutter/FPVShutter src/dji_nano_camera.cpp:325 @ ca0a7d7173de12a5ab10f6075ee7c39fb4c007e9 (2026-12-03)
bool nano_parse_status(const uint8_t *p, uint16_t n, nano_status_t *o)
{
    memset(o, 0, sizeof(*o));
    if (n < NANO_STATUS_MIN) { return false; }
    o->rec_state = (uint8_t)((p[0] >> 6) & 0x03);
    o->work_mode = p[4];
    if (n >= 13) { o->has_sd = true; o->sd_free_mb = le32(&p[9]); }
    if (n >= 19) { o->has_left = true; o->left_s = le16(&p[17]); }
    if (n >= 31) { o->has_clip = true; o->clip_s = le16(&p[29]); }
    if (n >= 58 && nano_mode_known(p[57])) { o->has_mode = true; o->mode = p[57]; }
    return true;
}

bool nano_parse_battery(const uint8_t *p, uint16_t n, uint8_t *pct)
{
    if (n < 21 || p[20] > 100) { return false; }
    *pct = p[20];
    return true;
}

bool nano_parse_format_reply(const uint8_t *p, uint16_t n, uint8_t *res, uint8_t *fps)
{
    if (n < 6 || p[0] != 0x00) { return false; }
    *res = p[1];
    *fps = p[2];
    return true;
}

// Subscribe payload: 02 02 00 00 | id u32 | 00 00 00 | (name+6) u16 | name u16 | name | 00 x4
size_t nano_param_subscribe(uint8_t *out, size_t cap, const char *name, uint32_t id)
{
    size_t nl = strlen(name);
    size_t len = 15 + nl + 4;
    if (len > cap || nl > 200) { return 0; }
    memset(out, 0, len);
    out[0] = 0x02;
    out[1] = 0x02;                                   // subscribe
    out[4] = (uint8_t)id; out[5] = (uint8_t)(id >> 8); out[6] = (uint8_t)(id >> 16); out[7] = (uint8_t)(id >> 24);
    out[11] = (uint8_t)(nl + 6); out[12] = (uint8_t)((nl + 6) >> 8);
    out[13] = (uint8_t)nl; out[14] = (uint8_t)(nl >> 8);
    memcpy(&out[15], name, nl);
    return len;
}

// Push: [1]=06, name length u16 at 13, name at 15, 6 bytes, value length u16, value.
bool nano_param_value(const uint8_t *p, uint16_t n, const char *name,
                      const uint8_t **val, uint16_t *val_len)
{
    if (n < 15 || p[1] != 0x06) { return false; }
    size_t nl = le16(&p[13]);
    size_t want = strlen(name);
    size_t vo = 15 + nl + 6;
    if (nl != want || vo + 2 > n || memcmp(&p[15], name, want) != 0) { return false; }
    size_t vl = le16(&p[vo]);
    if (vo + 2 + vl > n) { return false; }
    *val = &p[vo + 2];
    *val_len = (uint16_t)vl;
    return true;
}

uint16_t nano_reply_payload(const nano_frame_t *req, uint8_t *out, uint16_t cap)
{
    if (req->cmd_set == NANO_SET_WIFI && req->cmd_id == NANO_ID_PAIR_OK) {
        if (cap < 1) { return 0; }
        out[0] = 0x00;
        return 1;
    }
    if (req->cmd_set == NANO_SET_GENERAL && req->cmd_id == NANO_ID_WHO) {
        if (cap < NANO_IDENTITY_LEN) { return 0; }
        memset(out, 0, NANO_IDENTITY_LEN);
        memcpy(&out[1], "APP", 3);
        out[41] = 0x02; out[50] = 0x02; out[51] = 0x08;
        return NANO_IDENTITY_LEN;
    }
    if (!req->payload_len || req->payload_len > cap) { return 0; }
    memcpy(out, req->payload, req->payload_len);
    return req->payload_len;
}

size_t nano_pair_payload(uint8_t *out, size_t cap, const char *identifier, const char *token)
{
    size_t a = strlen(identifier), b = strlen(token);
    if (a > 255 || b > 255 || a + b + 2 > cap) { return 0; }
    out[0] = (uint8_t)a; memcpy(&out[1], identifier, a);
    out[1 + a] = (uint8_t)b; memcpy(&out[2 + a], token, b);
    return a + b + 2;
}

// Classic advert:  AA 08 | 19 00 | 00 | camera MAC (6) | state (02 on, 03 off)
// Newer layout:    byte 7 bit 2 set and product type 222 at bytes 12..13
static bool classic(const uint8_t *m, uint8_t n)
{
    return n >= 5 && m[0] == 0xAA && m[1] == 0x08 && m[2] == 0x19 && m[3] == 0x00 && m[4] != 0xFA;
}

bool nano_adv_is_nano(const uint8_t *m, uint8_t n, const char *name)
{
    if (classic(m, n)) { return true; }
    if (n >= 14 && m[0] == 0xAA && m[1] == 0x08 && (m[7] & 0x04) && le16(&m[12]) == 222) { return true; }
    return name && strncmp(name, "OsmoNano", 8) == 0;
}

int nano_adv_awake(const uint8_t *m, uint8_t n)
{
    if (!classic(m, n) || n < 12) { return -1; }
    if (m[11] == 0x02) { return 1; }
    if (m[11] == 0x03) { return 0; }
    return -1;
}

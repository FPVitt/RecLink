// nano_proto.h -- the DJI Osmo Nano wire protocol (classic DUML, 0x55 frames).
// Pure logic: no ESP-IDF, no NimBLE, no state outside the caller's structs, so the
// host tests exercise exactly what ships (test/host/test_nano.c).
//
// Frame:  [0]=0x55 [1]=len lo [2]=0x04 | len bits 8-9 [3]=CRC8 of [0..2]
//         [4]=sender [5]=receiver [6..7]=seq (echoed in the reply) [8]=flags
//         [9]=cmd set [10]=cmd id [11..]=payload, then CRC16 (LE) of all before it.
//         len = whole frame, CRC16 included = 13 + payload.
//
// Sources (pinned): Gnzlt/GarminOsmoNano @ 8369691f558020d236f7d6cd0ffa7a91612362bc (MIT; layout,
// checksums, reference frames, advert, status offsets) and FPVShutter/FPVShutter @
// ca0a7d7173de12a5ab10f6075ee7c39fb4c007e9 (MIT; record, status / battery offsets, video format
// query). Cross-checked 2026-12-03 (VERIFY.md) against KonradIT/osmosis @
// 858c302210a813fd76b7aa0cc98e424f271fa991 and KonradIT/DJI-ESP32-Remote (branch side-by-side) @
// 354dd83e2afb31e329bb41189ab8c93561eecafb (both MIT; named-value subscribe, offsets, frames).
// VERIFY NANO-*: nothing here has been confirmed against a Nano on our bench.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NANO_SOF        0x55
#define NANO_HDR_LEN    11
#define NANO_OVERHEAD   13            // header + CRC16
#define NANO_FRAME_MAX  256           // longer frames from the camera are skipped (and counted)
#define NANO_TX_MAX     80            // the longest frame we send (the identity reply is 75 B)

// addresses
#define NANO_ADDR_CAMERA   0x01
#define NANO_ADDR_APP      0x02
#define NANO_ADDR_BATTERY  0x05
#define NANO_ADDR_WIFI     0x07       // pairing
#define NANO_ADDR_SYSTEM   0x1C       // wake
#define NANO_ADDR_PARAM    0x28       // named camera values
#define NANO_ADDR_SESSION  0xF0       // session open / keepalive

// flags
#define NANO_FL_PUSH     0x00
#define NANO_FL_QUERY    0x20         // a query answered by a short ack, then the data
#define NANO_FL_REQUEST  0x40
#define NANO_FL_REPLY    0xC0

// command sets / ids
#define NANO_SET_GENERAL     0x00
#define NANO_ID_SESSION      0x2B     // [04 00] open, [01 01] keepalive
#define NANO_ID_PARAM        0x99     // subscribe to / push of a named value
#define NANO_ID_WHO          0x81     // request from the camera: who are you
#define NANO_SET_CAMERA      0x02
#define NANO_ID_RECORD       0x02     // [01] start, [00] stop; not a toggle
#define NANO_ID_FORMAT_GET   0x19
#define NANO_ID_STATUS       0x80     // push, about 10 Hz, 60 B (verified: KonradIT/osmosis MEDIA_PROTOCOL.md:878 @ 858c3022, 2026-12-03)
#define NANO_ID_MODE_SET     0xE1     // [mode]
#define NANO_SET_WIFI        0x07
#define NANO_ID_PAIR         0x45
#define NANO_ID_PAIR_OK      0x46     // request from the camera once the user approves
#define NANO_SET_BATTERY     0x0D
#define NANO_ID_BATTERY      0x02
#define NANO_SET_SYSTEM      0x53
#define NANO_ID_WAKE         0x10

// pairing reply, second payload byte
#define NANO_PAIR_KNOWN      0x01
#define NANO_PAIR_APPROVE    0x02

// shooting modes. These are the only values that may ever be sent: unknown ones have been
// reported to freeze a Nano. They are the same numbers as DJI's R SDK camera modes.
bool nano_mode_known(uint8_t mode);

typedef struct {
    uint8_t  sender, receiver, flags, cmd_set, cmd_id;
    uint16_t seq;
    const uint8_t *payload;
    uint16_t payload_len;
} nano_frame_t;

uint8_t  nano_crc8(const uint8_t *b, size_t n);
uint16_t nano_crc16(const uint8_t *b, size_t n);

// Build one frame into out. Returns its length, or 0 if it does not fit.
size_t nano_build(uint8_t *out, size_t cap, uint8_t receiver, uint16_t seq, uint8_t flags,
                  uint8_t cmd_set, uint8_t cmd_id, const uint8_t *payload, uint16_t n);
// As nano_build with an explicit sender: a reply swaps the request's two addresses.
// verified: Gnzlt/GarminOsmoNano source/camera/NanoSession.mc:500 @ 8369691f558020d236f7d6cd0ffa7a91612362bc;
// KonradIT/DJI-ESP32-Remote data/data.c:1023-1031 @ 354dd83e2afb31e329bb41189ab8c93561eecafb (2026-12-03)
size_t nano_build_from(uint8_t *out, size_t cap, uint8_t sender, uint8_t receiver, uint16_t seq,
                       uint8_t flags, uint8_t cmd_set, uint8_t cmd_id, const uint8_t *payload, uint16_t n);

// Streaming reassembly: a notification may carry part of a frame, a frame, or several.
typedef struct {
    uint8_t  buf[NANO_FRAME_MAX];
    uint16_t have;
    uint16_t consumed;      // bytes of the frame just returned, dropped on the next call
    uint16_t skip;          // bytes of an over-long frame still to discard
    uint32_t junk;          // bytes thrown away while looking for a frame
    uint32_t bad_crc;       // frames with a good header and a wrong CRC16
    uint32_t too_long;      // frames longer than NANO_FRAME_MAX
} nano_reasm_t;

void nano_reasm_reset(nano_reasm_t *r);      // keeps nothing, counters included
void nano_reasm_flush(nano_reasm_t *r);      // drop a half frame, keep the counters
// Feed bytes; calls emit() once for every complete, checked frame. f->payload is only valid
// inside emit().
void nano_reasm_feed(nano_reasm_t *r, const uint8_t *data, uint16_t len,
                     void (*emit)(const nano_frame_t *f, void *arg), void *arg);

// ---- decoders ------------------------------------------------------
typedef struct {
    uint8_t  rec_state;     // 0 idle, 1 starting, 2 recording, 3 saving
    uint8_t  work_mode;     // 0 photo, 1 video, 2.. playback / power save / ...
    bool     has_sd;        uint32_t sd_free_mb;
    bool     has_left;      uint32_t left_s;
    bool     has_clip;      uint16_t clip_s;
    bool     has_mode;      uint8_t  mode;       // shooting mode, only a known value
} nano_status_t;

// Only the full status form says whether the camera records: in a shorter (34-36 B) form bit 0x40
// means dock / external power. verified: Gnzlt/GarminOsmoNano source/duml/Nano.mc:44-52,146-154
// @ 8369691f558020d236f7d6cd0ffa7a91612362bc (2026-12-03)
#define NANO_STATUS_MIN  37
bool nano_parse_status(const uint8_t *p, uint16_t n, nano_status_t *out);

bool nano_parse_battery(const uint8_t *p, uint16_t n, uint8_t *pct);

// Reply to the video format query: 00 | resolution | fps index | ...  (DJI R SDK numbering).
// The one-byte short ack that comes first returns false.
bool nano_parse_format_reply(const uint8_t *p, uint16_t n, uint8_t *res, uint8_t *fps);

// Subscribe to a named camera value, and decode its push. build returns the payload length.
#define NANO_PARAM_VIDEO "cam_video_param_v2"
size_t nano_param_subscribe(uint8_t *out, size_t cap, const char *name, uint32_t id);
bool   nano_param_value(const uint8_t *p, uint16_t n, const char *name,
                        const uint8_t **val, uint16_t *val_len);

// The payload that answers a request from the camera: [00] to the pairing approval, our "APP"
// identity to 00/81, otherwise the request's own payload echoed (empty if it does not fit cap).
// Returns the length written to out.
// verified: KonradIT/osmosis app/.../ui/MainActivity.kt:2205-2209 and duml/OsmoCommands.kt
// (APP_DEVICE_INFO) @ 858c302210a813fd76b7aa0cc98e424f271fa991; KonradIT/DJI-ESP32-Remote
// data/data.c:1000-1031 @ 354dd83e2afb31e329bb41189ab8c93561eecafb (2026-12-03). The sources
// disagree on where the identity's three non-zero bytes sit; this follows osmosis.
#define NANO_IDENTITY_LEN 62
uint16_t nano_reply_payload(const nano_frame_t *req, uint8_t *out, uint16_t cap);

// Pairing payload: two length-prefixed strings. Returns the payload length, 0 if too long.
size_t nano_pair_payload(uint8_t *out, size_t cap, const char *identifier, const char *token);

// ---- advertisement -------------------------------------------------
// mfg = the manufacturer data INCLUDING the company id (AA 08). name may be "".
bool nano_adv_is_nano(const uint8_t *mfg, uint8_t mfg_len, const char *name);
// 1 awake, 0 asleep (switched off but still advertising), -1 the advert does not say.
int  nano_adv_awake(const uint8_t *mfg, uint8_t mfg_len);

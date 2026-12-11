// dl_handshake.h -- "reboot into the ROM download mode" asked over the flight controller's serial link.
//
// Why: the chip is flashed through Betaflight's serial passthrough, and the ROM only listens when the
// chip was reset with GPIO0 held low. With this handshake the running firmware does the reset itself,
// so the next flash needs no BOOT pad. The host sends two text lines and reads the answer between them:
//
//     host -> RLDL?\n            ask
//     chip -> RLDL:<8 hex>\n     a one-time code
//     host -> RLDL!<8 hex>\n     send the code back within 5 s
//     chip -> RLDL:GO\n          the chip restarts into the ROM download mode
//
// Safe by construction: it is answered only when the flight controller has been silent for a while
// (passthrough: the FC no longer talks MSP on this port) and the aircraft cannot be flying; in every
// other case the lines are ignored without a reply. Pure logic, no hardware: host-tested.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum { DL_NONE = 0, DL_SEND, DL_GO } dl_action_t;

typedef struct {
    char     line[16];      // the line being read
    uint8_t  len;           // 0xFF: the line was too long, ignore it up to its end
    bool     open;          // a code is waiting for its answer
    uint32_t code;
    uint32_t t_open_ms;
    char     out[16];       // what to send back for DL_SEND / DL_GO, NUL terminated
} dl_hs_t;

#define DL_CODE_WINDOW_MS  5000

void        dl_hs_init(dl_hs_t *h);

// Feed one received byte. allowed: a restart into download mode would be fine right now.
// rnd: a fresh random number (only used when a code is issued).
dl_action_t dl_hs_feed(dl_hs_t *h, uint8_t b, uint32_t now_ms, bool allowed, uint32_t rnd);

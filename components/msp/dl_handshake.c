// dl_handshake.c -- see dl_handshake.h.
#include "dl_handshake.h"
#include <string.h>

void dl_hs_init(dl_hs_t *h) { memset(h, 0, sizeof *h); }

static void put_hex8(char *dst, uint32_t v)
{
    for (int i = 0; i < 8; i++) { dst[i] = "0123456789abcdef"[(v >> (28 - 4 * i)) & 0xF]; }
}

static bool hex8_equals(const char *s, uint32_t v)
{
    char t[8];
    put_hex8(t, v);
    return memcmp(s, t, 8) == 0;
}

dl_action_t dl_hs_feed(dl_hs_t *h, uint8_t b, uint32_t now_ms, bool allowed, uint32_t rnd)
{
    if (b != '\n' && b != '\r') {
        if (h->len == 0xFF) { return DL_NONE; }                       // over-long line: skip to its end
        if (h->len >= sizeof h->line - 1) { h->len = 0xFF; return DL_NONE; }
        h->line[h->len++] = (char)b;
        return DL_NONE;
    }
    // end of a line
    uint8_t n = h->len;
    h->len = 0;
    if (n == 0xFF || n == 0) { return DL_NONE; }
    h->line[n] = 0;

    if (n == 5 && memcmp(h->line, "RLDL?", 5) == 0) {
        if (!allowed) { h->open = false; return DL_NONE; }            // silent: the FC may be talking to us
        h->code = rnd | 1u;                                           // never 0
        h->open = true;
        h->t_open_ms = now_ms;
        memcpy(h->out, "RLDL:", 5);
        put_hex8(h->out + 5, h->code);
        h->out[13] = '\n';
        h->out[14] = 0;
        return DL_SEND;
    }
    if (n == 13 && memcmp(h->line, "RLDL!", 5) == 0) {
        bool ok = h->open && allowed && (uint32_t)(now_ms - h->t_open_ms) <= DL_CODE_WINDOW_MS &&
                  hex8_equals(h->line + 5, h->code);
        h->open = false;                                              // one try per code
        if (!ok) { return DL_NONE; }
        memcpy(h->out, "RLDL:GO\n", 9);
        return DL_GO;
    }
    return DL_NONE;
}

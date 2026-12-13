// batbar.c -- battery bar logic, see batbar.h. No hardware access, so it runs in the host tests.
#include "batbar.h"

static const uint8_t k_boot[] = { 0x1, 0x3, 0x7, 0xF, 0xF, 0xE, 0xC, 0x8,     // fill, drain
                                  0x1, 0x3, 0x7, 0xF, 0xF, 0xE, 0xC, 0x8, 0x0 };

uint8_t batbar_boot_mask(uint32_t since_ms)
{
    uint32_t i = since_ms / BATBAR_STEP_MS;
    return i < sizeof k_boot ? k_boot[i] : 0xFF;
}

uint8_t batbar_cells_from_mv(uint32_t pack_mv)
{
    static const uint32_t max_mv[7] = { 6599, 9899, 13199, 17499, 21999, 25999, 30999 };
    uint8_t n = 0;
    while (n < 7 && pack_mv > max_mv[n]) { n++; }
    return (uint8_t)(n + 1);
}

uint8_t batbar_pack_step(batbar_pack_t *p, uint32_t pack_mv)
{
    if (pack_mv < BATBAR_PRESENT_MV) { p->seen = 0; p->cells = 0; return 0; }
    if (p->cells == 0 && ++p->seen >= BATBAR_SETTLE) { p->cells = batbar_cells_from_mv(pack_mv); }
    return p->cells;
}

// Per-cell millivolts from which the 1st .. 4th LED lights.
static const uint16_t k_mv[4] = { 3751, 3841, 3951, 4051 };
#define BATBAR_HYST_MV  25

uint8_t batbar_level(uint8_t cells, uint32_t pack_mv, uint8_t prev)
{
    if (cells == 0) { return 0; }
    uint32_t mv = pack_mv / cells;
    if (prev == BATBAR_NO_LEVEL) {
        uint8_t l = 0;
        while (l < 4 && mv >= k_mv[l]) { l++; }
        return l;
    }
    uint8_t l = prev > 4 ? 4 : prev;
    while (l < 4 && mv >= (uint32_t)k_mv[l] + BATBAR_HYST_MV) { l++; }
    while (l > 0 && mv + BATBAR_HYST_MV < k_mv[l - 1]) { l--; }
    return l;
}

uint8_t batbar_mask(uint8_t level, uint32_t now_ms)
{
    if (level == 0) { return ((now_ms / 500u) & 1u) ? 0x0 : 0x1; }
    return level >= 4 ? 0xF : (uint8_t)((1u << level) - 1u);
}

// batbar.c -- battery bar logic, see batbar.h. No hardware access, so it runs in the host tests.
#include "batbar.h"

static const uint8_t k_boot[] = { 0x1, 0x3, 0x7, 0xF, 0xF, 0xE, 0xC, 0x8,     // fill, drain
                                  0x1, 0x3, 0x7, 0xF, 0xF, 0xE, 0xC, 0x8, 0x0 };

uint8_t batbar_boot_mask(uint32_t since_ms)
{
    uint32_t i = since_ms / BATBAR_STEP_MS;
    return i < sizeof k_boot ? k_boot[i] : 0xFF;
}

// Per-cell millivolts at which the 1st .. 4th LED lights (a LiPo is full at 4.20 V, 4.35 V for LiHV).
static const uint16_t k_mv[4] = { 3500, 3650, 3800, 3950 };
#define BATBAR_HYST_MV  25
#define BATBAR_CRIT_MV  3300

static uint32_t cell_mv(uint8_t cells, uint16_t vbat_cv)
{
    return cells ? (uint32_t)vbat_cv * 10u / cells : 0;
}

uint8_t batbar_level(uint8_t cells, uint16_t vbat_cv, uint8_t prev)
{
    if (cells == 0) { return 0; }
    uint32_t mv = cell_mv(cells, vbat_cv);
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

bool batbar_critical(uint8_t cells, uint16_t vbat_cv)
{
    return cells != 0 && cell_mv(cells, vbat_cv) < BATBAR_CRIT_MV;
}

uint8_t batbar_mask(uint8_t level, bool critical, uint32_t now_ms)
{
    if (critical) { return ((now_ms / 500u) & 1u) ? 0x0 : 0x1; }
    return level >= 4 ? 0xF : (uint8_t)((1u << level) - 1u);
}

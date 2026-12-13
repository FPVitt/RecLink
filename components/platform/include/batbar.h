// batbar.h -- the four battery-level LEDs of a board that has them (SpeedyBee F7 V3, F405 Mini: BAT1..BAT4).
// Pure logic, no hardware: the pins are batbar_hw_set() (led.c), the voltage is vbat_read_mv()
// (vbat.c), the caller is housekeeping.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define BATBAR_STEP_MS      100     // one boot-animation frame
#define BATBAR_NO_LEVEL     0xFF    // "nothing shown yet": the next level is taken without hysteresis
#define BATBAR_PRESENT_MV   5500    // below this there is no flight battery (USB power only)
#define BATBAR_SETTLE       5       // readings with a battery present before its cells are counted

// Boot animation: the bar fills up and drains, twice. Returns the 4-bit mask (bit 0 = BAT1 ..
// bit 3 = BAT4) for the time since the animation started, or 0xFF once it is over.
uint8_t batbar_boot_mask(uint32_t since_ms);

// Cell count of a pack of this voltage, with the same limits as the board's original firmware.
uint8_t batbar_cells_from_mv(uint32_t pack_mv);

// The pack as measured by the board: its cell count is taken once, shortly after it is plugged in,
// and kept until it is gone, so a discharging pack is not mistaken for one with a cell less.
typedef struct { uint8_t seen, cells; } batbar_pack_t;
uint8_t batbar_pack_step(batbar_pack_t *p, uint32_t pack_mv);      // 0 = no pack (yet)

// Number of LEDs to light (0..4) from cells and pack voltage, per cell as the original firmware
// does (above 3.75 / 3.84 / 3.95 / 4.05 V), with a little hysteresis around `prev`.
uint8_t batbar_level(uint8_t cells, uint32_t pack_mv, uint8_t prev);

// Mask to show for a level; level 0 (nearly empty) blinks BAT1 at 1 Hz.
uint8_t batbar_mask(uint8_t level, uint32_t now_ms);

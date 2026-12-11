// batbar.h -- the four battery-level LEDs of a board that has them (SpeedyBee F7 V3: BAT1..BAT4).
// Pure logic, no hardware: the hardware side is batbar_hw_set() in led.c, the caller is housekeeping.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define BATBAR_STEP_MS    100       // one boot-animation frame
#define BATBAR_NO_LEVEL   0xFF      // "nothing shown yet": the next level is taken without hysteresis

// Boot animation: the bar fills up and drains, twice. Returns the 4-bit mask (bit 0 = BAT1 ..
// bit 3 = BAT4) for the time since the animation started, or 0xFF once it is over.
uint8_t batbar_boot_mask(uint32_t since_ms);

// Number of LEDs to light (0..4) from what the flight controller reports: cells and pack voltage in
// 0.01 V. The thresholds are per cell and have a little hysteresis around `prev` so a sagging pack
// does not flicker. 0 cells (no battery, or not known) is level 0.
uint8_t batbar_level(uint8_t cells, uint16_t vbat_cv, uint8_t prev);

// True when the pack is nearly empty (below 3.30 V per cell): the bar then blinks BAT1 only.
bool    batbar_critical(uint8_t cells, uint16_t vbat_cv);

// Mask to show for a level; a critical pack blinks BAT1 at 1 Hz instead of the bar.
uint8_t batbar_mask(uint8_t level, bool critical, uint32_t now_ms);

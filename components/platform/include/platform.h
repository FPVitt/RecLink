// platform.h -- board wiring, LED, button, watchdog aggregation, RTC-retained
// crash counters. The only file that knows GPIO numbers.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

// ---------------------------------------------------------------------------
// LED patterns (spec 10.6). housekeeping owns the LED and picks the highest
// pattern that applies; callers just report facts via led_set_*.
// ---------------------------------------------------------------------------
typedef enum {
    LED_BOOT = 0,        // solid
    LED_FC_DOWN,         // 2 short blinks / 2 s
    LED_CAM_SEARCHING,   // slow breathe
    LED_CAM_IDLE,        // 1 short blink / 3 s (camera ready)
    LED_RECORDING,       // solid (green)
    LED_CAM_LOST,        // fast blink
    LED_FAULT,           // 5 fast blinks once
    LED_NO_CAMERA,       // 3 short blinks / 3 s: no camera is paired
    LED_CAM_ASLEEP,      // 1 long blink / 3 s: the paired camera is switched off
    LED_ACK,             // solid 0.4 s: a button tap was taken (override)
    LED_RESET_WARN,      // fast strobe: the button has been held 7 s, factory reset at 10 s (override)
    LED_RESET_FIRE,      // solid: factory reset running (override)
    LED_PATTERN_COUNT,
} led_pattern_t;

void platform_init(void);

// LED --------------------------------------------------------------------
void led_service(void);                 // called from housekeeping @ 5 Hz+
void led_request(led_pattern_t p);      // set the "base" pattern
void led_override(led_pattern_t p, uint32_t ms);   // show p for ms, over the base pattern
void platform_reboot_to_download(void);   // restart into the ROM download mode (CONFIG_BRIDGE_DOWNLOAD_COMMAND), else does nothing
void led2_set(bool on);
void batbar_hw_set(uint8_t mask);        // 4 battery LEDs (bit 0 = BAT1); does nothing on a board without them
bool batbar_hw_present(void);
bool     vbat_hw_present(void);        // the board measures the flight battery itself (CONFIG_BRIDGE_VBAT_ADC_GPIO)
uint32_t vbat_read_mv(void);           // pack voltage in mV, 0 = unreadable                  // optional second LED; does nothing on a board without one

// Button ----------------------------------------------------------------
typedef enum {
    BTN_NONE = 0,
    BTN_TAP,             // < 1 s, on release
    BTN_LONG,            // held >= 3 s -- fires once, while still held
    BTN_FACTORY,         // held >= 10 s -- fires once, while still held (supersedes BTN_LONG)
} btn_event_t;

// Poll from housekeeping, at runtime only -- never sampled at boot. GPIO9 is
// the ROM download-mode strap on this board, so a boot-time hold isn't a safe
// gesture to build a feature on: a user holding the button through power-up
// (exactly the gesture a boot-time check would want to see) risks the chip
// dropping into the ROM bootloader instead of running firmware at all. Both
// "force portal" (BTN_LONG, via portal_supervise) and "factory reset"
// (BTN_FACTORY, in housekeeping) are runtime-only as a result.
btn_event_t button_poll(void);
uint32_t    button_held_ms(void);   // how long the button has been held now (0 = not pressed)

// Task Watchdog aggregation (spec 3.5) --------------------------------
typedef enum {
    WDT_MSP = 0,
    WDT_CAM,
    WDT_CTRL,
    WDT_HOUSEKEEPING,
    WDT_OSD,             // a hung OSD task would leave the last text (e.g. REC) frozen on the goggles
    WDT_TASK_COUNT,
} wdt_task_t;

void twdt_register(wdt_task_t which);   // call from each subscribed task once
void twdt_feed(wdt_task_t which);       // call once per loop

// RTC-retained counters -- survive a watchdog/brown-out reboot (spec 12.6).
typedef struct {
    uint32_t boot_count;
    uint32_t wdt_recoveries;
    uint32_t brownout_recoveries;
    uint32_t last_reset_reason;   // esp_reset_reason_t
    char     last_disconnect[24];
} crash_stats_t;

void         rtcnv_boot_update(void);          // bump counters based on reset reason
crash_stats_t rtcnv_get(void);
void         rtcnv_set_last_disconnect(const char *why);
void         rtcnv_note_wdt_recovered_ack(void);
bool         rtcnv_wdt_recovered_unacked(void);   // -> FLAG_WDT_RECOVERED

// "The aircraft may be in the air" hint (spec 13.3). housekeeping reports every decoded
// arm state; the answer also survives a warm reboot (silent-hang esp_restart, brown-out,
// watchdog) in RTC memory, so a mid-flight reboot cannot be mistaken for a fresh bench boot.
// It clears only when a DISARMED state has been decoded, or on a true power cycle.
void         flight_note_armed(bool armed);       // housekeeping only; call with a decoded state
bool         flight_may_be_airborne(void);        // any task

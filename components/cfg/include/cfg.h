// cfg.h -- versioned configuration blob in NVS (spec 11).
//
// Persistence contract (spec 11.0):
//  * cfg_t lives in NVS namespace "cfg", key "blob", CRC32-checked.
//  * NimBLE bond keys live in their own namespace ("nimble_bond"), stack-managed.
//  * user-initiated writes (/api/config, pair, forget) commit SYNCHRONOUSLY.
//  * version mismatch -> migrate, NEVER wipe. Corrupt -> defaults + FLAG_CFG_RESET
//    + erase orphan bond.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "gp_preset.h"

#define CFG_MAGIC   0x43424247u   // "CBBG"
#define CFG_VERSION 7u           // v6 -> v7: Remote ID receiver (rid.*, spec 8.8.9)

// Radio-switch zones (preset.bands). Zones 1-3 live in the original head fields;
// zones 4..PRESET_ZONES_MAX in the v6 tail. Use the cfg_zone_* accessors below.
#define PRESET_ZONES_MAX 6
#define PRESET_ZONES_DEFAULT 3

// Max simultaneously-bonded cameras (spec 7.1). One connected at a time; the
// rest are candidates the reconnect scan picks from by RSSI.
#define CAM_MAX_BONDS 4

// Per-camera BLE telemetry poll interval, in DECISECONDS (100 ms units). The
// driver re-pulls camera status (recording / battery / SD / ...) this often
// while connected. Portal offers three presets: fast 0.5 s / normal 1 s /
// slow 1.5 s. Faster congests the BLE link + notify queue; slower makes the
// OSD stale.
#define CAM_POLL_DS_MIN     5u    // 0.5 s ("fast")
#define CAM_POLL_DS_MAX     15u   // 1.5 s ("slow")
#define CAM_POLL_DS_DEFAULT 10u   // 1.0 s ("normal")
// cam_poll_ds[i] bit 7 (the poll rate uses the low bits): wake this camera at power-up if it is
// asleep (GoPro). Global, not per-camera settings, so it can be on for ONE bond at most: a
// camera's Cam control settings are copied to a newly paired one. No CFG_VERSION bump.
#define CAM_POLL_WAKE       0x80u

#define CFG_DEFAULT_WIFI_PW "reclinkfpv"   // AP password on factory defaults

// Remote ID receiver (spec 8.8.9): own-aircraft UAS IDs the receiver ignores.
#define RID_IGNORE_MAX 4
#define RID_ID_LEN     21                    // ODID_ID_SIZE (20) + NUL

// -------- status flags (spec 3.6). Runtime, surfaced in /api/status.flags -----
typedef enum {
    FLAG_CFG_RESET        = 1u << 0,
    FLAG_REPAIR_NEEDED    = 1u << 1,
    FLAG_OSD_UNSUPPORTED  = 1u << 2,
    FLAG_FC_OFFLINE       = 1u << 3,
    FLAG_CLOCK_SYNC_FAIL  = 1u << 4,
    FLAG_WDT_RECOVERED    = 1u << 5,
    FLAG_RID_FAULT        = 1u << 6,   // rid_task hung: Remote ID disabled until reboot (spec 8.8.8)
} bridge_flag_t;

// Runtime flag store (flags.c). Not persisted -- recomputed each boot.
void     bridge_flag_set(bridge_flag_t f);
void     bridge_flag_clear(bridge_flag_t f);
bool     bridge_flag_get(bridge_flag_t f);
uint32_t bridge_flags_all(void);

// -------- record modes -------------------------------------------------------
// REC_ARM_AND_SWITCH: despite the name (kept for on-flash compatibility), this
// is OR-with-override, not a strict AND -- records while armed OR while the
// switch is on; flipping the switch OFF while armed cuts the clip and it stays
// cut (even though still armed) until the switch goes back ON (spec 8.1 combi
// "cut & restart"). REC_STRICT_AND is the literal AND: recording tracks
// `armed && switch` live, no latch -- both conditions true at once, no more.
enum { REC_OFF = 0, REC_ARM = 1, REC_SWITCH = 2, REC_ARM_AND_SWITCH = 3, REC_STRICT_AND = 4 };
// record.sw.mode: how the assigned AUX channel drives the record trigger.
//   SWITCH -- a real 2-position switch. Above threshold = recording, below =
//             not, mirrored live (spec 8.2 hysteresis). Release stops the clip.
//   BUTTON -- a momentary / spring-loaded control. Each press (crossing the
//             threshold) TOGGLES the desired state once; letting go does
//             nothing, so a non-latching control can still start AND stop.
enum { RECSW_SWITCH = 0, RECSW_BUTTON = 1 };
// record.sw.flags: reserved, kept 0. Bit 0 was WAKE_ON_BOOT until 2026-11-28 (unreleased); that
// choice now lives in cam_poll_ds bit 7 (CAM_POLL_WAKE), one camera at most.
// Only until the first camera connection after power-up; a camera switched off later stays off.
// -------- portal trigger ----------------------------------------------------
enum { PORTAL_TRIG_BUTTON = 0, PORTAL_TRIG_ALWAYS_DISARMED = 1 };
// -------- RF transmit power presets (wifi_tx_power / ble_tx_power) ----------
// Applied to esp_wifi_set_max_tx_power() / esp_ble_tx_power_set() -- see
// portal_task.c / ble_central.c for the actual dBm mapping per radio. Default
// is MAX on both, matching the prior (implicit, unconfigurable) behaviour.
enum { RF_PWR_LOW = 0, RF_PWR_MEDIUM = 1, RF_PWR_MAX = 2 };
// -------- Remote ID (cfg.rid, spec 8.8.9) --------------------------------------
enum { RID_MODE_BLE = 0, RID_MODE_WIFI = 1, RID_MODE_BOTH = 2 };
enum { RID_DUTY_LOW = 0, RID_DUTY_NORMAL = 1, RID_DUTY_HIGH = 2 };

// One stored camera bond.
typedef struct __attribute__((packed)) {
    char     brand[6];       // "gopro" | "dji" | "nano" (DJI Osmo Nano); "" = empty slot
    uint8_t  addr[6];
    char     name[32];
    uint32_t dji_device_id;
} cam_bond_t;

// ---------------------------------------------------------------------------
// The blob. Layout is frozen per CFG_VERSION; changes require a bump + migration.
// __attribute__((packed)) so the on-flash image is portable across compilers.
// ---------------------------------------------------------------------------
// One zone's GoPro settings: (setting id, option value) pairs, n of them.
//
// Two kinds of GoPro zone ("advanced" / "simple"), told apart by n so the blob layout is unchanged:
//   n = 0..GP_PSET_MAX   advanced: push these settings to the camera's active preset;
//   n = GP_ZONE_PRESET   simple: switch the camera to ITS OWN preset whose id is the zone's
//                        preset.bands[i].id (a u32, what Open GoPro "Load Preset" takes) and push
//                        nothing -- the same idea as a DJI zone's mode id.
// An older firmware that meets 0xFF in a blob reads it as an out-of-range n and drops the list.
#define GP_ZONE_PRESET 0xFF
typedef struct __attribute__((packed)) {
    uint8_t n;
    struct { uint8_t id; uint8_t val; } s[GP_PSET_MAX];
} cfg_gp_zone_t;
static inline bool cfg_gp_zone_is_preset(const cfg_gp_zone_t *g) { return g->n == GP_ZONE_PRESET; }
// Number of pushed settings (0 for a simple zone), always <= GP_PSET_MAX.
static inline int cfg_gp_zone_n(const cfg_gp_zone_t *g) { return g->n <= GP_PSET_MAX ? g->n : 0; }

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t size;

    // The *active* camera: the one currently connected, or the one the reconnect
    // scan should prefer. Mirrors one entry of cams[] (below). `bonded` == "an
    // active camera is set". Kept at this offset so v1 blobs stay CRC-valid.
    struct {
        char     brand[6];        // "gopro" | "dji" | "nano" | ""
        uint8_t  bonded;
        uint8_t  addr[6];
        char     name[32];
        uint32_t dji_device_id;   // persistent DUML controller id (active cam)
    } camera;

    struct {
        uint8_t  mode;            // REC_*
        uint16_t arm_delay_ms;
        uint16_t stop_delay_ms;
        uint16_t verify_timeout_ms;
        uint8_t  retry_count;
        struct {
            uint8_t  channel;     // AUX 1..14 (0 = none)
            uint16_t threshold_us;
            uint8_t  mode;        // RECSW_* -- was the low byte of a removed
                                   // debounce_ms (2026-08-30); same 2-byte size,
                                   // so old blobs load as mode=0 (switch).
            uint8_t  flags;       // reserved, kept 0 (cfg_validate); the high byte of the old
                                   // debounce_ms. Wake at power-up lives in cam_poll_ds (CAM_POLL_WAKE)
        } sw;
    } record;

    struct {
        uint8_t  enabled;
        uint8_t  channel;
        uint16_t dwell_ms;
        uint8_t  allow_during_record;
        struct { uint16_t max_us; uint32_t id; } bands[3];
    } preset;

    struct {
        uint8_t  refresh_hz;
        uint8_t  type;            // 0 analog (full charset) / 1 digital (DJI-goggle-safe subset)
        uint8_t  corner;          // 0 TL 1 TR 2 BL 3 BR
        char     line[4][24];
        uint32_t fields_mask;
        struct {
            uint8_t batt_pct;
            uint8_t sd_low_min;
            uint8_t blink;
            uint8_t show_on_lost;
        } warn;
        uint8_t  units;           // 0 metric 1 imperial
    } osd;

    struct {
        uint8_t  enabled;
        uint8_t  require_gps;
        uint8_t  min_sats;
        uint16_t threshold_s;
        int16_t  utc_offset_min;
        uint8_t  dst;
        uint8_t  check_period_min;
        uint16_t resync_period_min;
        uint8_t  retry_count;
    } clock;

    struct {
        uint8_t  enabled;
        uint8_t  rate_hz;
    } gps_push;

    struct {
        uint8_t  channel;
    } hilight;

    // was `interlock` -- removed (passenger-only, spec 1.2.1). One byte reclaimed
    // for msp.swap_pins; layout/offsets unchanged so old blobs stay CRC-valid.
    uint8_t  msp_swap_pins;      // 1 = feed TX_GPIO as RX and RX_GPIO as TX
    uint8_t  ui_flags;           // portal prefs: bit0 advanced mode, bit1 suppress default-password nag

    struct {
        uint32_t baud;
    } msp;

    struct {
        char     ssid[20];
        char     password[32];
        uint8_t  channel;
        uint8_t  portal_trigger;  // PORTAL_TRIG_*
        uint8_t  portal_timeout_min;
    } wifi;

    uint8_t  led_brightness;
    uint32_t crc32;              // over [magic .. led_brightness]

    // ---- v2+ tail: appended AFTER crc32, so v1 blobs still validate and just
    // migrate. Not covered by crc32 -- a corrupt entry only costs a failed
    // connect attempt, and the real bond keys live in the nimble_bond store.
    cam_bond_t cams[CAM_MAX_BONDS];

    // ---- v3+ tail: per-camera BLE poll interval (deciseconds), indexed like
    // cams[]. 0 == use default. Appended at the very end; cams[] layout is
    // unchanged so v2 blobs migrate without re-spacing.
    uint8_t  cam_poll_ds[CAM_MAX_BONDS];

    // ---- v4+ tail: RF transmit power presets (RF_PWR_*), one per radio.
    uint8_t  wifi_tx_power;      // portal AP -- applied every time it comes up
    uint8_t  ble_tx_power;       // camera link -- applied at boot; reboot to change

    // ---- v5+ tail: GoPro zone presets as SETTINGS. Zone N (preset.bands[N]) pushes
    // these (id, option value) pairs to the camera's active preset instead of
    // loading a GoPro preset. n == 0: the zone leaves the camera alone. IDs are
    // restricted to gp_preset.h's list (cfg_validate drops anything else).
    cfg_gp_zone_t gp_preset[3];

    // ---- v6+ tail: more than 3 zones. n_zones (0 in an older blob == 3) is how many
    // zones exist, 2..PRESET_ZONES_MAX; the LAST zone's upper edge is fixed at 2100 us,
    // every other zone has an editable edge. Zones 4.. are stored here (zones 1-3 stay
    // in preset.bands[] / gp_preset[] above).
    uint8_t  n_zones;
    struct { uint16_t max_us; uint32_t id; } bands_x[PRESET_ZONES_MAX - 3];
    cfg_gp_zone_t gp_preset_x[PRESET_ZONES_MAX - 3];

    // ---- v7+ tail: Remote ID receiver (spec 8.8.9). migrate_6_to_7 writes the defaults with
    // enabled = 0 (NOT a zero-fill: that would leave the feature on-but-silent once the user
    // enables it). The tail has its OWN rid_crc32: it sits outside the main crc32, and a bit-flip
    // must not be able to turn on in-flight Wi-Fi reception -- a mismatch loads the (disabled)
    // defaults. Distances are metres whatever osd.units says. rid.ignore is the only Remote
    // ID-derived value ever persisted (spec 8.8.4).
    struct __attribute__((packed)) {
        uint8_t  enabled;            // 0 (off until bench-proven)
        uint8_t  mode;               // RID_MODE_* (BLE default)
        uint8_t  ble_duty;           // RID_DUTY_* (NORMAL default)
        uint8_t  ble_coded;          // reserved; must be 0 in v1
        uint8_t  stale_s;            // 5, range 2..30 (LOW duty forces >= 10)
        uint8_t  min_sats;           // 6, range 5..12 -- the GPS gate (spec 8.8.5)
        struct __attribute__((packed)) {
            uint8_t  enabled;        // proximity warning master (default 1)
            uint16_t notice_m;       // 1000
            uint16_t warn_m;         // 300
            uint16_t alert_m;        // 100
            uint8_t  blink;          // 1
            uint8_t  takeover;       // RESERVED, ignored since 2026-11-18 (no separate takeover
                                     // slot); kept so the v7 layout / rid_crc32 are unchanged
            uint8_t  takeover_slot;  // RESERVED, ignored (as above)
            uint8_t  takeover_level; // RESERVED, ignored since 2026-11-18 (ALERT always takes the
                                     // whole %rp line; WARN / NOTICE alternate with the normal line)
            uint8_t  bearing;        // 0 auto / 1 glyph / 2 compass / 3 degrees
            uint8_t  ground;         // 0: aircraft reporting "ground" never exceed NOTICE
        } warn;
        char     ignore[RID_IGNORE_MAX][RID_ID_LEN];   // UAS IDs of your own aircraft, "" = empty
        uint32_t rid_crc32;          // over the rid tail above (enabled .. ignore)
    } rid;
} cfg_t;

// ---- per-camera settings ("profiles") ----------------------------------------------------
// The Cam control (record, zones, highlight), OSD, Remote ID and Clock pages are per camera. The
// head fields of cfg_t ALWAYS hold the settings of the ACTIVE camera (cfg.camera), so every
// consumer keeps reading cfg_get()->record / ->osd / ->clock / ->rid / ->preset unchanged. When a
// different bonded camera becomes active, the outgoing camera's settings are saved to its own NVS
// key ("p<addr>" in namespace "cfg") and the incoming camera's are loaded into the head fields.
// A camera without a stored profile inherits what is in the head (a freshly paired camera starts
// as a copy of the camera before it). Profiles have their own magic/version/CRC; one that does not
// validate is treated as absent -- the camera inherits, nothing else is touched.
#define CFG_PROF_MAGIC   0x43505246u   // "CPRF"
#define CFG_PROF_VERSION 1u
#define CFG_PROF_FIELD(f) __typeof__(((cfg_t *)0)->f) f
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    CFG_PROF_FIELD(record);
    CFG_PROF_FIELD(preset);
    CFG_PROF_FIELD(hilight);
    CFG_PROF_FIELD(osd);
    CFG_PROF_FIELD(clock);
    CFG_PROF_FIELD(n_zones);
    CFG_PROF_FIELD(bands_x);
    CFG_PROF_FIELD(gp_preset);
    CFG_PROF_FIELD(gp_preset_x);
    CFG_PROF_FIELD(rid);                  // carries its own rid_crc32 (spec 8.8.9)
    uint32_t crc32;                       // over [magic .. rid]
} cfg_profile_t;

// Pure helpers (cfg_profile.c, host-tested). extract: head fields -> profile (sealed, with CRC).
// apply: profile -> head fields; false (and *c untouched) if the profile does not validate.
// Remove the retired OSD tokens (%bb %cn %gs %gf %fb %sp) from the four saved lines, in place,
// and turn the retired %rt into %sd, which shows the same time left.
void cfg_osd_retire_tokens(cfg_t *c);

void cfg_profile_extract(const cfg_t *c, cfg_profile_t *p);
bool cfg_profile_apply(cfg_t *c, const cfg_profile_t *p);
bool cfg_profile_valid(const cfg_profile_t *p);

// ---- zone accessors (hide the head/tail split) -----------------------------------
static inline int cfg_zones(const cfg_t *c)
{
    int n = c->n_zones;
    return (n < 2 || n > PRESET_ZONES_MAX) ? PRESET_ZONES_DEFAULT : n;
}
static inline uint16_t cfg_zone_max_us(const cfg_t *c, int i)
{
    return i < 3 ? c->preset.bands[i].max_us : c->bands_x[i - 3].max_us;
}
static inline uint32_t cfg_zone_id(const cfg_t *c, int i)       // DJI mode value
{
    return i < 3 ? c->preset.bands[i].id : c->bands_x[i - 3].id;
}
static inline void cfg_zone_set(cfg_t *c, int i, uint16_t max_us, uint32_t id)
{
    if (i < 3) { c->preset.bands[i].max_us = max_us; c->preset.bands[i].id = id; }
    else       { c->bands_x[i - 3].max_us = max_us;  c->bands_x[i - 3].id = id; }
}
static inline const cfg_gp_zone_t *cfg_zone_gp(const cfg_t *c, int i)
{
    return i < 3 ? &c->gp_preset[i] : &c->gp_preset_x[i - 3];
}
static inline cfg_gp_zone_t *cfg_zone_gp_mut(cfg_t *c, int i)
{
    return i < 3 ? &c->gp_preset[i] : &c->gp_preset_x[i - 3];
}

// -------- OSD token bit positions for cfg.osd.fields_mask --------------------
enum {
    // Bit positions are stored in saved masks, so they never move. Tokens retired in 0.3.3 (%bb battery
    // bar, %cn craft name, %gs GPS sats, %gf GPS fix, %fb FC battery, %sp speed) keep their bit as
    // OSD_TOK_RETIRED_*: not offered, not formatted, and stripped from saved lines by
    // cfg_osd_retire_tokens(). OSD_TOK_CM reuses the %bb bit and OSD_TOK_PN the %cn bit, so a saved all-on
    // mask already has them on. %rt (time left) was retired in 0.4.2: it said the same as %sd, which a
    // saved line now gets instead.
    OSD_TOK_ST = 0, OSD_TOK_ET, OSD_TOK_RETIRED_RT, OSD_TOK_BT,
    OSD_TOK_CM,          // %cm  camera model, short ("GP11", "A6")  -- was %bb (bit 4)
    OSD_TOK_RS, OSD_TOK_FP, OSD_TOK_LN, OSD_TOK_SD, OSD_TOK_MD,
    OSD_TOK_PN,          // %pn  GoPro: current preset name ("POV", "Custom 2") -- was %cn (bit 10)
    OSD_TOK_WR,
    OSD_TOK_AR, OSD_TOK_PR, OSD_TOK_BD, OSD_TOK_CR, OSD_TOK_RETIRED_GS, OSD_TOK_RETIRED_GF,
    OSD_TOK_RETIRED_FB, OSD_TOK_RETIRED_SP, OSD_TOK_SG,
    OSD_TOK_BI,
    OSD_TOK_RP,          // Remote ID proximity warning (spec 8.8.7). NOT OR-ed back in by
                         // cfg_validate (that would make it impossible to switch off): set once
                         // by migrate_6_to_7 and in the factory defaults.
    // GoPro Protune settings (video presets only; blank when the camera has not confirmed them).
    // cfg_validate turns the whole group on once, for a blob that has every older token on and
    // none of these (an upgrade); a blob with any of them on is left alone.
    OSD_TOK_IX,          // %ix  ISO max      (setting 13)
    OSD_TOK_IN,          // %in  ISO min      (setting 102)
    OSD_TOK_SH,          // %sh  shutter      (setting 145)
    OSD_TOK_WB,          // %wb  white balance(setting 115)
    OSD_TOK_CO,          // %co  colour       (setting 116)
    OSD_TOK_SA,          // %sa  sharpness    (setting 117)
    OSD_TOK_EV,          // %ev  EV comp      (setting 118)
    OSD_TOK_PT,          // %pt  Protune ON/OFF (setting 114)
    OSD_TOK_COUNT
};
#define OSD_TOK_PROTUNE_MASK (((1u << OSD_TOK_COUNT) - 1u) & ~((1u << OSD_TOK_IX) - 1u))

// ---------------------------------------------------------------------------
// API. cfg_init() must run first in app_main (spec 3.6 step 1).
// ---------------------------------------------------------------------------

// Load + validate + migrate. Sets *reset_flag if defaults were substituted.
// Also reports whether the caller must erase the orphan NimBLE bond.
esp_err_t cfg_init(bool *out_cfg_reset, bool *out_erase_orphan_bond);

// Pointer to the live, in-RAM last-good blob. Read-only for callers other than
// the portal. Never NULL after cfg_init().
const cfg_t *cfg_get(void);

// Copy the live blob for editing.
void cfg_snapshot(cfg_t *dst);

// Validate + clamp a candidate blob in place. Returns ESP_ERR_INVALID_ARG with
// a human message in err_buf if a field is unrecoverably wrong.
esp_err_t cfg_validate(cfg_t *cand, char *err_buf, size_t err_len);

// Synchronous commit (spec 11.0): validate -> recompute size/crc -> nvs_set_blob
// -> nvs_commit -> swap into RAM. Returns only after the write is durable.
esp_err_t cfg_commit(const cfg_t *cand);

// Camera bond helpers -- each is a synchronous commit.
//
// Add or update a bond and make it the active camera. If addr already known,
// its entry is refreshed. Returns ESP_ERR_NO_MEM when all CAM_MAX_BONDS slots
// are full and addr is new.
esp_err_t cfg_set_camera_bond(const char *brand, const uint8_t addr[6],
                              const char *name, uint32_t dji_device_id);
// Forget one bond by address; packs the list. If it was the active camera, the
// active slot moves to cams[0] (or clears when the list is now empty).
esp_err_t cfg_forget_camera(const uint8_t addr[6]);
esp_err_t cfg_clear_camera(void);          // forget ALL bonds + clear active
// Make an already-bonded camera the active one (reconnect picked it). No-op if
// addr is not in the list. Cheap commit.
esp_err_t cfg_set_active_camera(const uint8_t addr[6]);

// Set the BLE telemetry poll interval (deciseconds) for a bonded camera. Clamped
// to [CAM_POLL_DS_MIN, CAM_POLL_DS_MAX]. ESP_ERR_NOT_FOUND if addr is not bonded.
esp_err_t cfg_cam_set_poll(const uint8_t addr[6], uint8_t poll_ds);
// User-given camera names (nicknames). Stored apart from the main blob (NVS key "nicks", one small
// blob for all bonded cameras) so no layout changes: a camera without one shows its own name.
// Printable ASCII, trimmed, at most CAM_NICK_LEN-1 chars; "" clears it. ESP_ERR_NOT_FOUND if addr is
// not bonded. Forgetting a camera drops its nickname.
#define CAM_NICK_LEN 24
esp_err_t cfg_cam_nick_set(const uint8_t addr[6], const char *nick);
bool      cfg_cam_nick_get(const uint8_t addr[6], char out[CAM_NICK_LEN]);   // false: none set

// Poll interval (ms) for the *active* camera, always clamped/defaulted. For drivers.
uint16_t  cfg_active_poll_ms(void);

// Bond list access. Copies slot i into *out (and *poll_ds if non-NULL); returns
// false if oob/empty.
int  cfg_cam_count(void);                         // number of non-empty slots
bool cfg_cam_at(int i, cam_bond_t *out, uint8_t *poll_ds);

// ---- per-camera settings API (NVS-backed; see the cfg_profile_t comment above) ----------
// Fill *out with the full config as it would be for camera `addr`: the live config with that
// camera's Cam control / OSD / Remote ID / Clock settings in place. For the active camera that is
// just the live config. *stored = whether the camera has its own saved copy (false: it inherits
// the active camera's settings until its first save). ESP_ERR_NOT_FOUND if addr is not bonded.
esp_err_t cfg_cam_settings_get(const uint8_t addr[6], cfg_t *out, bool *stored);
// Commit an edited config on behalf of camera `addr`. The camera-specific sections of cand are
// stored for that camera; everything else in cand (Wi-Fi, MSP, LED, ...) is global and is
// committed to the live config. When addr is the active camera this is exactly cfg_commit().
// ESP_ERR_NOT_FOUND if addr is not bonded.
esp_err_t cfg_cam_settings_commit(const uint8_t addr[6], const cfg_t *cand);
// True if Remote ID is enabled in the live config or in ANY bonded camera's stored settings:
// the Remote ID RAM is allocated at boot only then, so a camera that is switched to later can
// start it without a reboot (spec 8.8.8).
bool cfg_rid_any_enabled(void);
// Wake at power-up (CAM_POLL_WAKE): is it on for bonded camera addr? Set it for addr (clearing it
// on every other camera) or clear it. ESP_ERR_NOT_FOUND if addr is not bonded.
bool cfg_cam_wake_on_boot(const uint8_t addr[6]);
esp_err_t cfg_cam_set_wake(const uint8_t addr[6], bool on);

// Factory reset: erase cfg + caller erases nimble_bond, then reboot.
esp_err_t cfg_factory_erase(void);

void cfg_load_defaults(cfg_t *dst);

// ---- Remote ID tail helpers (cfg_rid.c; pure, host-tested) --------------------------------
void     cfg_rid_defaults(cfg_t *c);         // the spec 8.8.9 defaults, enabled = 0
uint32_t cfg_rid_crc(const cfg_t *c);        // CRC-32 over rid.enabled .. rid.ignore
void     cfg_rid_seal(cfg_t *c);             // rid.rid_crc32 = cfg_rid_crc(c)
// true if rid_crc32 matched; on a mismatch the tail is replaced by the disabled defaults
// (and sealed) and false is returned -- the caller logs it and re-commits.
bool     cfg_rid_check(cfg_t *c);
void     cfg_rid_validate(cfg_t *c);         // clamp / re-order / sanitise (never rejects)

// -------- deferred runtime counters: namespace "stats" (spec 11.1) ----------
typedef struct {
    uint32_t reconnects;
    uint32_t msp_crc_errors;
    uint32_t clock_sync_fail;
} cfg_stats_t;

void cfg_stats_load(cfg_stats_t *dst);
void cfg_stats_bump_reconnect(void);
void cfg_stats_bump_msp_crc(void);
void cfg_stats_flush(void);                 // housekeeping, <= 1 / 30 s

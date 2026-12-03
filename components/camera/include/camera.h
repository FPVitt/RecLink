// camera.h -- brand-agnostic camera layer (spec 5).
//
// One owner rule: cam_task is the ONLY task that touches the BLE link. Drivers
// run entirely in cam_task context (directly or via the NimBLE host callback,
// which cam_task serialises through cam_events). Other tasks submit work via
// cam_submit() -> cam_cmdq and read cam_state.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "host/ble_uuid.h"        // ble_uuid_t for brand_gatt_t
#include "bridge_types.h"
#include "cam_state.h"

// ---- advertisement seen by the scanner -------------------------------
typedef struct {
    uint8_t  addr[6];
    uint8_t  addr_type;
    int8_t   rssi;
    char     name[32];
    uint8_t  mfg[31];
    uint8_t  mfg_len;
    uint16_t svc_uuid16;      // primary 16-bit service UUID if advertised (0 = none)
} ble_adv_t;

// ---- callbacks the driver may invoke (spec 5.1) ---------------------
// All of these run in cam_task context and just update cam_state / post events.
typedef struct {
    void (*on_link_state)(cam_link_state_t s);
    void (*on_state_dirty)(void);              // wake osd_task
    void (*on_ack)(cam_op_t op, bool ok);      // record/preset verify
    void (*on_paired)(const uint8_t addr[6], const char *name, uint32_t dji_id);
    void (*on_camera_off)(void);               // the camera reports it is asleep / switched off while its BLE link is still up
    void (*on_link_fault)(const char *why);     // the driver gives up on this link: drop it and reconnect
    void (*on_pair_code)(uint16_t code);        // a first pairing: the 4-digit code the camera shows on its screen
} camera_cbs_t;

// GATT characteristics a brand needs. cam_task owns the generic BLE sequence
// (scan -> connect -> bond -> discover -> subscribe, spec 3.3); the driver only
// declares which characteristics to subscribe and drives the protocol on top.
typedef struct {
    const ble_uuid_t *sub[4];      // value-handle chars to subscribe (NULL-term)
    uint8_t           sub_n;
} brand_gatt_t;

// ---- the driver interface (spec 5.1) --------------------------------
// Note vs spec wording: spec's `connect(addr, first_pair)` is split -- cam_task
// performs the BLE connect/bond, then calls link_up(first_pair) so the driver
// can resolve handles and run its initial protocol sync (GoPro get-all /
// DUML handshake). `disconnect` -> link_down.
typedef struct {
    const char *name;                          // "gopro" / "dji" / "nano"

    // Optional, for a driver that is picked automatically while pairing under another brand (the
    // Osmo Nano is found by "Pair DJI" and speaks its own protocol): that brand's name.
    const char *pair_as;
    bool     no_connect_security;              // cam_task does not initiate BLE security at connect
    bool     keyless_ok;                       // a bond without a stored BLE key is not a lost bond
    uint32_t sync_timeout_ms;                  // reconnect budget from CONNECTED to READY; 0 = default

    bool (*adv_match)(const ble_adv_t *adv);
    // Optional: the camera's power state as its advert reports it. 1 = awake, 0 = asleep (still
    // advertising and connectable; connecting wakes it), -1 = this advert does not say.
    int  (*adv_awake)(const ble_adv_t *adv);
    const brand_gatt_t *(*gatt)(void);

    esp_err_t (*link_up)(bool first_pair);     // post-discovery protocol sync
    void      (*link_down)(void);

    esp_err_t (*record)(bool start);
    esp_err_t (*select_preset)(uint8_t slot);
    esp_err_t (*set_setting)(uint8_t id, uint8_t val);   // optional (GoPro): one setting, now
    esp_err_t (*set_datetime)(int64_t utc_ms, int16_t utc_off_min, bool dst);
    esp_err_t (*get_datetime)(void);
    esp_err_t (*push_gps)(const gps_fix_t *fix, int64_t utc_ms);
    esp_err_t (*hilight)(void);

    esp_err_t (*tick_1s)(void);
    void      (*tick_fast)(void);                // optional: every cam_task pass (<= 100 ms) while READY
    esp_err_t (*refresh)(void);                 // re-pull all state (optional)

    // Optional: every cam_task pass while SYNCING, after link_up (age = ms since SYNCING began).
    void (*sync_tick)(uint32_t age_ms);
    // Optional: BLE encryption came up (ok) or failed on this link. Return true to keep the link:
    // cam_task then does not treat a failure as a lost bond.
    bool (*on_security)(bool ok, int status);

    // GATT notification fan-in (cam_task routes every notify here).
    void (*on_notify)(uint16_t attr_handle, const uint8_t *data, uint16_t len);
} camera_driver_t;

// ---- registry (cam_registry.c) ------------------------------------
void camera_register(const camera_driver_t *drv);
const camera_driver_t *camera_by_name(const char *name);
const camera_driver_t *camera_match_adv(const ble_adv_t *adv);
// While pairing under `base`: the driver that claims this advert as a special case of it, else base.
const camera_driver_t *camera_refine(const camera_driver_t *base, const ble_adv_t *adv);
// While pairing under `base`: is this advert for base or for one of its special cases?
bool camera_pair_match(const camera_driver_t *base, const ble_adv_t *adv);

// Drivers install their cbs pointer at register time via this getter.
const camera_cbs_t *camera_cbs(void);

// ---- cam_task control (cam_task.c) -------------------------------
void cam_start(void);        // create cam_task; call after NimBLE init

// Submit a control op (thread-safe). Policy: drop-duplicate else drop-oldest.
typedef struct { uint8_t op; int32_t arg; int64_t arg64; } cam_cmd_t;
esp_err_t cam_submit(cam_op_t op, int32_t arg);
esp_err_t cam_submit_datetime(int64_t utc_ms, int16_t utc_off_min, bool dst);
esp_err_t cam_submit_gps(const gps_fix_t *fix, int64_t utc_ms);

// Portal actions.
esp_err_t cam_pair_begin(const char *brand);   // start discovery (scan, list, don't connect)
esp_err_t cam_pair_select(const char *brand, const uint8_t addr[6]);  // bond to a discovered camera
esp_err_t cam_forget(void);                    // delete ALL bonds + cfg + go IDLE
esp_err_t cam_forget_one(const uint8_t addr[6]);  // delete one bond; keep the rest

// The code of the first pairing now waiting to be approved on the camera, 0 if there is none.
uint16_t  cam_pair_code(void);

// Discovered-camera list (populated while cam_pair_begin discovery is running).
typedef struct { uint8_t addr[6]; uint8_t addr_type; int8_t rssi; char name[20]; } cam_found_t;
int  cam_found_list(cam_found_t *out, int max);   // returns count copied
esp_err_t cam_refresh(void);                    // portal: re-pull all camera state
void      cam_ble_suspend(void);                // drop the BLE link (for OTA)
void      cam_throttle(bool on);                // slow driver polling (portal up)
bool      cam_portal_up(void);                  // the portal AP is up (set by cam_throttle)
void      cam_ble_pause_scan(bool on);          // pause the camera hunt (portal AP up; keeps a READY link)
void      cam_rid_scan_update(void);            // Remote ID listening changed: re-apply the scan (8.8.3)
void      cam_wake_for_record(bool on);         // ctrl: recording was asked for while not connected -> may wake an asleep camera
bool      cam_is_asleep(const uint8_t addr[6]);  // portal: this bonded camera's advert says asleep (recent)
void      cam_wake_now(void);                   // portal: wake an asleep camera (allowed for 30 s or until READY)
void      cam_connect_now(void);                // button tap: wake it, skip the reconnect wait, scan now
uint32_t  cam_notify_drops(void);              // BLE notifications lost to a full queue (monotonic)
uint32_t  cam_link_age_ms(void);              // time in the current link state
const char *cam_scan_state(void);             // "off" / "active" / "gentle" / "rid"
void      cam_erase_all_bonds(void);           // factory reset path (spec 11.0)
bool      cam_reconcile_bonds(bool erase_orphan_bond);  // boot; -> FLAG_REPAIR_NEEDED

// ---- cam_events: to ctrl_task + osd_task -------------------------
typedef enum {
    CAM_EV_LINK = 0,         // value = cam_link_state_t
    CAM_EV_STATE_DIRTY,
    CAM_EV_ACK,              // value hi16 = cam_op_t, lo16 = ok
    CAM_EV_RECORDING,        // value = tribool_t
    CAM_EV_PAIRED,
} cam_ev_type_t;

typedef struct { uint8_t type; int32_t value; } cam_event_t;
QueueHandle_t cam_events(void);

// housekeeping liveness check (spec 3.5): READY but silent 30 s -> force relink.
void cam_liveness_check(void);

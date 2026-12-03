// nano_driver.c -- DJI Osmo Nano (classic DUML over BLE), spec 7.8. cam_task context only.
//
// EXPERIMENTAL: written from open-source protocol work, never run against a Nano on our bench
// (VERIFY NANO-*). nano_debug.h switches the extended bring-up logging on and off.
//
// Link bring-up (all fire-and-forget, driven by sync_tick):
//   t=0      write [01 00] to FFF4
//   t=200ms  session open 00/2B; from here a keepalive every second
//   +150ms   pairing request 07/45 (identifier + 4-digit code, both derived from this board)
//   t=2s     if the camera has not started encryption itself, we ask for it (also when the link
//            is already READY by then). A refusal keeps the link; after two refusals in a row
//            that camera is not asked again until a reboot.
//   READY    on the first status push, once the camera has accepted the pairing (07/45 reply
//            "known", or its 07/46 after the user approves)
// Every request from the camera is answered. A camera whose advert says "off" is only connected
// when cam_task allows a wake; that link also sends the wake (53/10).
// Writes to FFF5 are spaced out (TX_GAP_MS): back-to-back frames are reported to be dropped.
#include "camera_dji.h"
#include "nano_proto.h"
#include "nano_debug.h"
#include "dji_enums.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "cam_state.h"
#include "ble_central.h"
#include "monoclock.h"
#include "applog.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "host/ble_uuid.h"

static const char *TAG = "nano";

// Bring-up timing. ARM_TO_OPEN, OPEN_TO_PAIR, TX_GAP, KEEPALIVE and WAKE_DELAY are inside the
// ranges the sources report; the other values are our own.
// verified: Gnzlt/GarminOsmoNano source/camera/NanoSession.mc:61-68,179-193, source/ble/BleLink.mc:46,51
// @ 8369691f558020d236f7d6cd0ffa7a91612362bc; KonradIT/osmosis MEDIA_PROTOCOL.md:16-17,968-989
// @ 858c302210a813fd76b7aa0cc98e424f271fa991; KonradIT/DJI-ESP32-Remote ble/ble.c:1621-1635,
// logic/connect_logic.c:560-640 @ 354dd83e2afb31e329bb41189ab8c93561eecafb (2026-12-03)
#define ARM_TO_OPEN_MS        200
#define OPEN_TO_PAIR_MS       150
#define TX_GAP_MS             100
#define TXQ_N                   6
#define SECURE_AFTER_MS      2000    // give the camera this long to start encryption itself
#define PAIR_RESEND_MS       4000    // no pairing reply by then: send it once more
#define KNOWN_NO_REPLY_MS    1500    // reconnect: status flows and no pairing reply: carry on
#define FIRST_NO_REPLY_MS   10000    // first pairing: same, but only after a long wait
#define KEEPALIVE_MS         1000
#define WAKE_DELAY_MS         800    // after the pairing request, if no reply came first
#define WAKE_RETRY_MS        3000
#define STATUS_STALE_MS      2500    // older than this: blank, never shown as current
#define STATUS_DEAD_MS      12000    // no status for this long: relink
#define BATT_STALE_MS       30000
#define FORMAT_FALLBACK_MS   5000    // no pushed video format by then: query it
#define FORMAT_POLL_MS       3000
#define ASLEEP_FRESH_MS     30000
#define SUMMARY_MS          10000    // while syncing; three times as long once ready (6 KB log)
#define REFUSALS_MAX            2

static const ble_uuid16_t U_NOTIFY = BLE_UUID16_INIT(0xFFF4);
static const ble_uuid16_t U_WRITE  = BLE_UUID16_INIT(0xFFF5);

typedef enum { PH_ARM, PH_OPEN, PH_PAIR, PH_LIVE } phase_t;
typedef enum { PEND_NONE = 0, PEND_PAIR, PEND_REC_START, PEND_REC_STOP, PEND_MODE, PEND_WAKE, PEND_PARAM, PEND_FORMAT } pend_t;
#define PEND_N 8

static const camera_cbs_t *CB;
static uint16_t h_write, h_notify;
static nano_reasm_t rz4, rz5;
static struct { uint16_t seq; uint8_t op; } s_pend[PEND_N];
static uint8_t  s_pend_i;
static uint16_t s_seq = 0x2000;

static bool     s_up, s_ready, s_first_pair, s_approved, s_resent;
static phase_t  s_phase;
static uint8_t  s_pair_reply;                 // 0 none, NANO_PAIR_KNOWN, NANO_PAIR_APPROVE, 0xFF other
static uint32_t s_t0, s_open_ms, s_pair_ms;
static bool     s_session;                    // the session is open: keepalives run
static struct { uint8_t len; uint8_t f[NANO_TX_MAX]; } s_txq[TXQ_N];
static uint8_t  s_txq_head, s_txq_n;
static uint32_t s_tx_ms;
static bool     s_tx_any;
static bool     s_enc_asked, s_enc_ok, s_enc_failed;
static uint8_t  s_refused_addr[6];            // the last camera that refused our encryption request,
static uint8_t  s_refused_n;                  // and how often in a row
static bool     s_waking, s_wake_ok;
static uint32_t s_wake_ms, s_keepalive_ms;
static bool     s_no_secure;                  // do not ask on this link
static bool     s_have_status;
static uint32_t s_status_ms, s_batt_ms;
static bool     s_stale;
static uint8_t  s_rec_state, s_work_mode, s_mode;
static bool     s_mode_known;
static bool     s_fmt_known, s_fmt_pushed;
static uint8_t  s_res, s_fps;                 // the camera's last reported video format
static uint32_t s_fmt_query_ms, s_sub_id = 0x5200;
static uint8_t  s_fmt_queries;                // on this link (only the first ones are logged)

static struct { uint8_t addr[6]; int8_t awake; uint32_t ms; } s_adv_last;   // newest advert power state

#if NANO_DEBUG
static uint32_t s_rx_frames, s_tx_frames, s_rx_status, s_rx_batt, s_rx_param, s_rx_other, s_rx_notif;
static uint32_t s_seen[32]; static uint8_t s_seen_n;
static uint32_t s_summary_ms;
#define DBG(...) ESP_LOGW(TAG, __VA_ARGS__)          // portal log + serial
static void hex_str(char *out, size_t cap, const uint8_t *p, size_t n, size_t max)
{
    size_t k = 0;
    out[0] = '\0';
    for (size_t i = 0; i < n && i < max && k + 4 < cap; i++) { k += (size_t)snprintf(out + k, cap - k, "%02x", p[i]); }
    if (n > max && k + 3 < cap) { memcpy(out + k, "..", 3); }
}
// Full traffic, serial only: printf does not pass through the portal's log hook.
static void serial_hex(const char *dir, const uint8_t *p, size_t n)
{
    printf("nano %s %7lu [%u]", dir, (unsigned long)now_ms(), (unsigned)n);
    for (size_t i = 0; i < n; i++) { printf(" %02x", p[i]); }
    printf("\n");
}
#else
#define DBG(...) do { } while (0)
#endif

// ---- tx ------------------------------------------------------------
static void pend_add(uint16_t seq, pend_t op)
{
    s_pend[s_pend_i].seq = seq; s_pend[s_pend_i].op = (uint8_t)op;
    s_pend_i = (uint8_t)((s_pend_i + 1) % PEND_N);
}
static pend_t pend_take(uint16_t seq)
{
    for (int i = 0; i < PEND_N; i++) {
        if (s_pend[i].op != PEND_NONE && s_pend[i].seq == seq) {
            pend_t op = (pend_t)s_pend[i].op; s_pend[i].op = PEND_NONE; return op;
        }
    }
    return PEND_NONE;
}

// One frame at most per TX_GAP_MS. Called after every queueing and from the timers.
static void tx_pump(void)
{
    if (!s_txq_n || !h_write) { return; }
    uint32_t now = now_ms();
    if (s_tx_any && now - s_tx_ms < TX_GAP_MS) { return; }
    const uint8_t *f = s_txq[s_txq_head].f;
    uint8_t len = s_txq[s_txq_head].len;
    s_txq_head = (uint8_t)((s_txq_head + 1) % TXQ_N);
    s_txq_n--;
    s_tx_ms = now;
    s_tx_any = true;
    esp_err_t e = ble_central_write(h_write, f, len, false);
#if NANO_DEBUG
    s_tx_frames++;
    serial_hex("tx", f, len);
#endif
    if (e != ESP_OK) { ESP_LOGW(TAG, "write failed: %s", esp_err_to_name(e)); }
}

static void send_frame(const uint8_t *f, size_t len, const char *what, bool quiet)
{
    if (!h_write || !len || len > NANO_TX_MAX) { return; }
    if (s_txq_n >= TXQ_N) { ESP_LOGW(TAG, "send queue full: %s dropped", what); return; }
    uint8_t i = (uint8_t)((s_txq_head + s_txq_n) % TXQ_N);
    memcpy(s_txq[i].f, f, len);
    s_txq[i].len = (uint8_t)len;
    s_txq_n++;
#if NANO_DEBUG
    if (!quiet) {
        char hx[2 * 24 + 3];
        hex_str(hx, sizeof(hx), f + 4, len - 6, 24);      // from the sender byte, without the checksums
        DBG("tx %s %s", what, hx);
    }
#else
    (void)quiet;
#endif
    tx_pump();
}

static uint16_t request(uint8_t receiver, uint8_t flags, uint8_t set, uint8_t id,
                        const uint8_t *pl, uint16_t n, pend_t op, const char *what, bool quiet)
{
    uint8_t f[NANO_TX_MAX];
    uint16_t seq = s_seq++;
    size_t len = nano_build(f, sizeof(f), receiver, seq, flags, set, id, pl, n);
    if (!len) { ESP_LOGE(TAG, "%s: frame too long", what); return seq; }
    if (op != PEND_NONE) { pend_add(seq, op); }
    send_frame(f, len, what, quiet);
    return seq;
}

static void reply_to(const nano_frame_t *in, const char *what, bool quiet)
{
    uint8_t pl[NANO_TX_MAX - NANO_OVERHEAD], f[NANO_TX_MAX];
    uint16_t n = nano_reply_payload(in, pl, sizeof(pl));
    // addresses swapped: we answer from whatever address the camera asked
    size_t len = nano_build_from(f, sizeof(f), in->receiver, in->sender, in->seq, NANO_FL_REPLY,
                                 in->cmd_set, in->cmd_id, pl, n);
    send_frame(f, len, what, quiet);
}

// ---- pairing identity ------------------------------------------------
// The camera remembers an approval under the identifier, so it must be the same on every boot
// and differ between boards: both strings come from this board's Bluetooth address.
static void identity(char id[17], char code[5])
{
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_BT);
    uint64_t v = 0;
    for (int i = 0; i < 6; i++) { v = (v << 8) | mac[i]; }
    snprintf(id, 17, "%015llu", (unsigned long long)v);
    snprintf(code, 5, "%04u", (unsigned)(1000u + nano_crc16(mac, 6) % 9000u));
}

static void send_pairing(void)
{
    char id[17], code[5];
    identity(id, code);
    uint8_t pl[32];
    size_t n = nano_pair_payload(pl, sizeof(pl), id, code);
    request(NANO_ADDR_WIFI, NANO_FL_REQUEST, NANO_SET_WIFI, NANO_ID_PAIR, pl, (uint16_t)n,
            PEND_PAIR, "pair", false);
    s_pair_ms = now_ms();
    if (!s_ready) { s_phase = PH_PAIR; }
    if (s_first_pair && !s_ready && CB->on_pair_code) { CB->on_pair_code((uint16_t)atoi(code)); }
    applog_note("nano: pairing sent, code %s%s", code, s_first_pair ? " (approve it on the camera / Vision Dock)" : "");
}

// ---- state -----------------------------------------------------------
static void blank_live_values(cam_state_t *s)
{
    s->recording = TRIBOOL_UNKNOWN;
    s->pre_record = TRIBOOL_UNKNOWN;
    s->busy = TRIBOOL_UNKNOWN;
    s->rec_elapsed_s.valid = false;
    s->rec_remaining_s.valid = false;
    s->sd_remaining_kb.valid = false;
    s->mode.valid = false;
    s->mode_name.valid = false;
    s->resolution.valid = false;
    s->framerate.valid = false;
}

// The named video value keeps reporting the video setting in other modes, so it is shown only
// while a fresh status says the camera is in a video work mode (spec 9.4).
static void publish_format(void)
{
    cam_state_t *s = cam_scratch();
    bool show = s_fmt_known && s_have_status && !s_stale && s_work_mode == 1;
    const char *r = show ? dji_resolution_str(s_res) : "", *f = show ? dji_fps_str(s_fps) : "";
    if (*r) { val_str_set(&s->resolution, r); } else { s->resolution.valid = false; }
    if (*f) { val_str_set(&s->framerate, f); } else { s->framerate.valid = false; }
}

static void subscribe_format(void)
{
    uint8_t pl[48];
    size_t n = nano_param_subscribe(pl, sizeof(pl), NANO_PARAM_VIDEO, s_sub_id++);
    request(NANO_ADDR_PARAM, NANO_FL_REQUEST, NANO_SET_GENERAL, NANO_ID_PARAM, pl, (uint16_t)n,
            PEND_PARAM, "subscribe video format", false);
}

static void go_ready(const char *why)
{
    if (s_ready) { return; }
    s_ready = true;
    s_phase = PH_LIVE;
    cam_state_t *s = cam_scratch();
    strlcpy(s->model, "Osmo Nano", sizeof(s->model));
    applog_note("nano: ready after %lu ms (%s, link %s)", (unsigned long)(now_ms() - s_t0), why,
                s_enc_ok ? "encrypted" : "NOT encrypted");
    if (s_first_pair && CB->on_paired) {
        CB->on_paired(s->addr, s->name[0] ? s->name : "Osmo Nano", 0);
        s_first_pair = false;
    }
    if (CB->on_link_state) { CB->on_link_state(CAM_LINK_READY); }
    s_fmt_query_ms = now_ms();
    subscribe_format();
}

static void set_format(uint8_t res, uint8_t fps, const char *src)
{
    bool changed = !s_fmt_known || res != s_res || fps != s_fps;
    s_fmt_known = true;
    s_res = res;
    s_fps = fps;
    publish_format();
    if (changed) {
        ESP_LOGI(TAG, "video format (%s): res code %u '%s', fps code %u '%s'", src, res, dji_resolution_str(res),
                 fps, dji_fps_str(fps));
        if (CB->on_state_dirty) { CB->on_state_dirty(); }
    }
}

static void handle_status(const uint8_t *p, uint16_t n)
{
    nano_status_t st;
    if (!nano_parse_status(p, n, &st)) { DBG("status too short: %u bytes", n); return; }
    uint32_t now = now_ms();
    cam_state_t *s = cam_scratch();
    bool changed = !s_have_status || s_stale || st.rec_state != s_rec_state || st.work_mode != s_work_mode ||
                   st.has_mode != s_mode_known || (st.has_mode && st.mode != s_mode);
#if NANO_DEBUG
    if (changed) {
        DBG("status len=%u rec=%u work=%u mode=%s%02x sd=%luMB left=%lus clip=%us b0..4=%02x%02x%02x%02x%02x", n,
            st.rec_state, st.work_mode, st.has_mode ? "0x" : "none ", st.has_mode ? st.mode : (n > 57 ? p[57] : 0),
            (unsigned long)(st.has_sd ? st.sd_free_mb : 0), (unsigned long)(st.has_left ? st.left_s : 0),
            st.has_clip ? st.clip_s : 0, p[0], p[1], p[2], p[3], p[4]);
    }
#endif
    // A new shooting mode brings its own resolution: forget the old one until it is reported again.
    if (s_have_status && st.has_mode && s_mode_known && st.mode != s_mode) {
        s_fmt_known = false;
        s_fmt_pushed = false;                  // the same format may not be pushed again: ask
        s_fmt_query_ms = now - FORMAT_POLL_MS;
    }
    s_have_status = true;
    s_stale = false;
    s_status_ms = now;
    s_rec_state = st.rec_state;
    s_work_mode = st.work_mode;
    s_mode_known = st.has_mode;
    s_mode = st.mode;

    tribool_t rec = TRIBOOL_UNKNOWN;
    if (st.work_mode == 1) {                        // video work mode
        rec = (st.rec_state == 1 || st.rec_state == 2) ? TRIBOOL_TRUE : TRIBOOL_FALSE;
    } else if (st.work_mode == 0 && st.has_mode && st.mode == 0x05) {
        rec = TRIBOOL_FALSE;                        // photo mode. Timelapse also runs in this work
    }                                               // mode and says nothing about a capture: unknown
    s->recording = rec;
    s->pre_record = TRIBOOL_UNKNOWN;
    s->busy = (st.rec_state == 1 || st.rec_state == 3) ? TRIBOOL_TRUE : TRIBOOL_FALSE;
    s->rec_elapsed_s.valid = st.has_clip && rec != TRIBOOL_UNKNOWN;
    s->rec_elapsed_s.v = st.has_clip ? st.clip_s : 0;
    s->rec_remaining_s.valid = st.has_left;
    s->rec_remaining_s.v = st.left_s;
    s->sd_remaining_kb.valid = st.has_sd;
    s->sd_remaining_kb.v = st.sd_free_mb < 0x3FFFFF ? st.sd_free_mb * 1024u : 0xFFFFFFFFu;
    s->mode.valid = st.has_mode;
    s->mode.v = st.mode;
    const char *mn = st.has_mode ? dji_mode_str(st.mode) : "";
    if (*mn) { val_str_set(&s->mode_name, mn); } else { s->mode_name.valid = false; }
    publish_format();

    if (!s_ready) {
        uint32_t since = s_pair_ms ? now - s_pair_ms : 0;
        if (s_approved) { go_ready("pairing accepted"); }
        else if (s_phase == PH_PAIR && s_pair_reply == 0 &&
                 since >= (s_first_pair ? FIRST_NO_REPLY_MS : KNOWN_NO_REPLY_MS)) {
            go_ready("status flowing, pairing never answered");
        }
    }
    if (s_ready && CB->on_state_dirty) { CB->on_state_dirty(); }
    (void)changed;
}

static void handle_reply(const nano_frame_t *f)
{
    pend_t op = pend_take(f->seq);
    uint8_t code = f->payload_len ? f->payload[0] : 0xFF;
    if (op == PEND_NONE && f->cmd_set == NANO_SET_WIFI && f->cmd_id == NANO_ID_PAIR) { op = PEND_PAIR; }
    switch (op) {
    case PEND_PAIR: {
        uint8_t r = f->payload_len >= 2 ? f->payload[1] : 0xFF;
        s_pair_reply = (r == NANO_PAIR_KNOWN || r == NANO_PAIR_APPROVE) ? r : 0xFF;
        if (r == NANO_PAIR_KNOWN) { s_approved = true; applog_note("nano: camera already knows this RecLink"); }
        else if (r == NANO_PAIR_APPROVE) { applog_note("nano: WAITING -- approve the request on the camera / Vision Dock"); }
        else { applog_note("nano: unexpected pairing reply %02x %02x", code, r); }
        break;
    }
    case PEND_REC_START:
    case PEND_REC_STOP: {
        static const struct { uint8_t c; const char *t; } k[] = {
            { 0x00, "OK" }, { 0xD8, "not ready" }, { 0xD9, "wrong state" }, { 0xDF, "not in this mode" },
            { 0xE0, "unsupported" }, { 0xE3, "bad parameter" } };
        const char *t = "?";
        for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) { if (k[i].c == code) { t = k[i].t; } }
        applog_note("nano: record %s reply %02x (%s)", op == PEND_REC_START ? "start" : "stop", code, t);
        if (CB->on_ack) { CB->on_ack(op == PEND_REC_START ? CAM_OP_RECORD_START : CAM_OP_RECORD_STOP, code == 0); }
        break;
    }
    case PEND_MODE:
        applog_note("nano: mode reply %02x", code);
        if (CB->on_ack) { CB->on_ack(CAM_OP_SELECT_PRESET, code == 0); }
        break;
    case PEND_PARAM:
        DBG("video format subscription reply %02x len=%u", code, f->payload_len);
        break;
    default:
        break;
    }
}

static void on_frame(const nano_frame_t *f, void *arg)
{
    (void)arg;
    bool is_reply = (f->flags & 0x80) != 0;
    bool is_request = !is_reply && (f->flags & 0x40) != 0;
#if NANO_DEBUG
    s_rx_frames++;
    {   // the first frame of each (kind, command), and every reply, in the portal log
        uint32_t key = ((uint32_t)(f->flags & 0xE0) << 16) | ((uint32_t)f->cmd_set << 8) | f->cmd_id;
        bool seen = false;
        for (int i = 0; i < s_seen_n; i++) { if (s_seen[i] == key) { seen = true; break; } }
        if (!seen) { if (s_seen_n < 32) { s_seen[s_seen_n++] = key; } else { seen = true; } }
        bool polled = f->cmd_set == NANO_SET_CAMERA && f->cmd_id == NANO_ID_FORMAT_GET;
        if (!seen || (is_reply && f->cmd_set != NANO_SET_GENERAL && !polled)) {
            char hx[2 * 24 + 3];
            hex_str(hx, sizeof(hx), f->payload, f->payload_len, 24);
            DBG("rx%s %02x>%02x fl=%02x %02x/%02x seq=%04x len=%u %s", seen ? "" : " NEW",
                f->sender, f->receiver, f->flags, f->cmd_set, f->cmd_id, f->seq, f->payload_len, hx);
        }
    }
#endif
    if (is_request) {
        // an unanswered request is reported to cost the connection
        if (f->cmd_set == NANO_SET_WIFI && f->cmd_id == NANO_ID_PAIR_OK) {
            reply_to(f, "ack approval", false);
            s_approved = true;
            s_wake_ms = 0;                          // a wake link: wake again now that we are let in
            s_wake_ok = false;
            applog_note("nano: pairing approved on the camera");
            return;
        }
        reply_to(f, "ack request", true);
        return;
    }
    if (f->cmd_set == NANO_SET_CAMERA && f->cmd_id == NANO_ID_STATUS) {
#if NANO_DEBUG
        s_rx_status++;
#endif
        handle_status(f->payload, f->payload_len);
    } else if (f->cmd_set == NANO_SET_BATTERY && f->cmd_id == NANO_ID_BATTERY) {
        uint8_t pct;
#if NANO_DEBUG
        s_rx_batt++;
#endif
        if (nano_parse_battery(f->payload, f->payload_len, &pct)) {
            cam_state_t *s = cam_scratch();
            bool ch = !s->battery_pct.valid || s->battery_pct.v != pct;
            s->battery_pct.valid = true; s->battery_pct.v = pct;
            s_batt_ms = now_ms();
            if (ch) { DBG("battery %u%%", pct); if (s_ready && CB->on_state_dirty) { CB->on_state_dirty(); } }
        }
    } else if (f->cmd_set == NANO_SET_GENERAL && f->cmd_id == NANO_ID_PARAM && !is_reply) {
        const uint8_t *v; uint16_t vl;
#if NANO_DEBUG
        s_rx_param++;
#endif
        if (nano_param_value(f->payload, f->payload_len, NANO_PARAM_VIDEO, &v, &vl) && vl >= 2) {
            s_fmt_pushed = true;
            set_format(v[0], v[1], "pushed");
        }
    } else if (f->cmd_set == NANO_SET_CAMERA && f->cmd_id == NANO_ID_FORMAT_GET) {
        uint8_t res, fps;
        if (nano_parse_format_reply(f->payload, f->payload_len, &res, &fps)) { set_format(res, fps, "queried"); }
    } else if (f->cmd_set == NANO_SET_SYSTEM && f->cmd_id == NANO_ID_WAKE && is_reply) {
        (void)pend_take(f->seq);
        s_wake_ok = f->payload_len && f->payload[0] <= 0x01;
        applog_note("nano: wake reply %02x", f->payload_len ? f->payload[0] : 0xFF);
    } else if (is_reply) {
        handle_reply(f);
    } else {
#if NANO_DEBUG
        s_rx_other++;
#endif
    }
}

static void nano_on_notify(uint16_t handle, const uint8_t *data, uint16_t len)
{
    nano_reasm_t *r = (handle == h_notify) ? &rz4 : (h_write && handle == h_write) ? &rz5 : NULL;
    if (!r) { DBG("notify on unknown handle %u len=%u", handle, len); return; }
#if NANO_DEBUG
    s_rx_notif++;
    serial_hex(r == &rz4 ? "rx4" : "rx5", data, len);
    if (s_rx_notif <= 4) {
        char hx[2 * 24 + 3];
        hex_str(hx, sizeof(hx), data, len, 24);
        DBG("notify %s len=%u %s", r == &rz4 ? "fff4" : "fff5", len, hx);
    }
#endif
    nano_reasm_feed(r, data, len, on_frame, NULL);
    tx_pump();
}

// ---- timers ------------------------------------------------------------
static void session_timers(uint32_t now)
{
    if (!s_session) { return; }
    if (now - s_keepalive_ms >= KEEPALIVE_MS && !s_txq_n) {       // any queued frame keeps it up too
        static const uint8_t ka[2] = { 0x01, 0x01 };
        s_keepalive_ms = now;
        request(NANO_ADDR_SESSION, NANO_FL_REQUEST, NANO_SET_GENERAL, NANO_ID_SESSION, ka, 2,
                PEND_NONE, "keepalive", true);
    }
    if (!s_waking || !s_pair_ms || s_wake_ok) { return; }
    // first wake: on the pairing reply, or WAKE_DELAY_MS after the request. Then retried until
    // answered, unless the status already shows a camera that is up.
    bool awake = s_have_status && !s_stale && s_work_mode <= 1;
    bool due = !s_wake_ms ? (s_pair_reply != 0 || now - s_pair_ms >= WAKE_DELAY_MS)
                          : (!awake && now - s_wake_ms >= WAKE_RETRY_MS);
    if (due) {
        static const uint8_t w[4] = { 0 };
        s_wake_ms = now;
        request(NANO_ADDR_SYSTEM, NANO_FL_REQUEST, NANO_SET_SYSTEM, NANO_ID_WAKE, w, 4,
                PEND_WAKE, "wake", false);
    }
}

#if NANO_DEBUG
static void summary(uint32_t now)
{
    if (now - s_summary_ms < (s_ready ? 3u * SUMMARY_MS : SUMMARY_MS)) { return; }
    s_summary_ms = now;
    DBG("sum %lus %s enc=%d pair=%02x notif=%lu rx=%lu tx=%lu status=%lu(age %ld ms) batt=%lu param=%lu other=%lu junk=%lu crc=%lu long=%lu rssi=%d",
        (unsigned long)((now - s_t0) / 1000), s_ready ? "ready" : "syncing", s_enc_ok, s_pair_reply,
        (unsigned long)s_rx_notif, (unsigned long)s_rx_frames, (unsigned long)s_tx_frames,
        (unsigned long)s_rx_status, s_have_status ? (long)(now - s_status_ms) : -1L,
        (unsigned long)s_rx_batt, (unsigned long)s_rx_param, (unsigned long)s_rx_other,
        (unsigned long)(rz4.junk + rz5.junk), (unsigned long)(rz4.bad_crc + rz5.bad_crc),
        (unsigned long)(rz4.too_long + rz5.too_long), ble_central_last_rssi());
}
#endif

static void security_timer(uint32_t now)
{
    if (s_enc_ok || s_enc_asked || s_enc_failed || s_no_secure || now - s_t0 < SECURE_AFTER_MS) { return; }
    s_enc_asked = true;
    esp_err_t e = ble_central_secure();
    applog_note("nano: camera did not start encryption in %u ms -> asking (%s)", SECURE_AFTER_MS,
                e == ESP_OK ? "sent" : "failed to send");
}

static void nano_sync_tick(uint32_t age_ms)
{
    (void)age_ms;
    if (!s_up || s_ready) { return; }
    uint32_t now = now_ms(), t = now - s_t0;
    if (s_phase == PH_ARM && t >= ARM_TO_OPEN_MS) {
        static const uint8_t open[2] = { 0x04, 0x00 };
        request(NANO_ADDR_SESSION, NANO_FL_REQUEST, NANO_SET_GENERAL, NANO_ID_SESSION, open, 2,
                PEND_NONE, "session open", false);
        s_session = true;
        s_open_ms = s_keepalive_ms = now;
        s_phase = PH_OPEN;
    } else if (s_phase == PH_OPEN && now - s_open_ms >= OPEN_TO_PAIR_MS) {
        send_pairing();
    }
    security_timer(now);
    if (s_phase == PH_PAIR && s_pair_reply == 0 && !s_resent && now - s_pair_ms >= PAIR_RESEND_MS) {
        s_resent = true;
        DBG("no pairing reply in %u ms -> sending it again", PAIR_RESEND_MS);
        send_pairing();
    }
    session_timers(now);
    tx_pump();
#if NANO_DEBUG
    summary(now);
#endif
}

static void nano_tick_fast(void)
{
    if (!s_ready) { return; }
    uint32_t now = now_ms();
    cam_state_t *s = cam_scratch();
    security_timer(now);
    session_timers(now);
    tx_pump();
    if (s_have_status && !s_stale && (int32_t)(now - s_status_ms) > STATUS_STALE_MS) {
        s_stale = true;
        blank_live_values(s);
        DBG("status stale (> %u ms): values blanked", STATUS_STALE_MS);
        if (CB->on_state_dirty) { CB->on_state_dirty(); }
    }
    if (s->battery_pct.valid && (int32_t)(now - s_batt_ms) > BATT_STALE_MS) {
        s->battery_pct.valid = false;
        if (CB->on_state_dirty) { CB->on_state_dirty(); }
    }
    if (s_have_status && (int32_t)(now - s_status_ms) > STATUS_DEAD_MS) {
        s_status_ms = now;
        if (CB->on_link_fault) { CB->on_link_fault("nano: no status for 12 s"); }
        return;
    }
    // No pushed format: ask for it, in a video mode, but never while recording (it cannot
    // change then).
    if (!s_fmt_pushed && s_have_status && !s_stale && s_work_mode == 1 && s->recording != TRIBOOL_TRUE &&
        (int32_t)(now - s_fmt_query_ms) >= (s_fmt_known ? FORMAT_POLL_MS : FORMAT_FALLBACK_MS)) {
        s_fmt_query_ms = now;
        bool quiet = s_fmt_known || s_fmt_queries >= 2;
        if (s_fmt_queries < 255) { s_fmt_queries++; }
        request(NANO_ADDR_CAMERA, NANO_FL_QUERY, NANO_SET_CAMERA, NANO_ID_FORMAT_GET, NULL, 0,
                PEND_NONE, "query video format", quiet);
    }
#if NANO_DEBUG
    summary(now);
#endif
}

static esp_err_t nano_tick_1s(void) { return ESP_OK; }   // the camera pushes its state

// ---- commands -------------------------------------------------------------
static bool status_fresh(void) { return s_have_status && !s_stale; }

static esp_err_t nano_record(bool start)
{
    if (!s_ready) { return ESP_ERR_INVALID_STATE; }
    if (start && status_fresh() && s_work_mode > 1) {
        // Reported to wake the camera erratically: leave it alone.
        applog_note("nano: record start not sent, camera is not in a shooting mode (work %u)", s_work_mode);
        if (CB->on_ack) { CB->on_ack(CAM_OP_RECORD_START, false); }
        return ESP_ERR_INVALID_STATE;
    }
    if (start && status_fresh() && (s_rec_state == 1 || s_rec_state == 2)) {
        DBG("record start not sent: already recording (state %u)", s_rec_state);
        return ESP_OK;
    }
    if (!start && status_fresh() && s_rec_state == 3) {
        DBG("record stop not sent: camera is already saving the clip");
        return ESP_OK;
    }
    uint8_t p = start ? 0x01 : 0x00;
    request(NANO_ADDR_CAMERA, NANO_FL_REQUEST, NANO_SET_CAMERA, NANO_ID_RECORD, &p, 1,
            start ? PEND_REC_START : PEND_REC_STOP, start ? "record start" : "record stop", false);
    return ESP_OK;
}

static esp_err_t nano_select_preset(uint8_t slot)
{
    const cfg_t *c = cfg_get();
    if (!s_ready) { return ESP_ERR_INVALID_STATE; }
    if (slot >= cfg_zones(c)) { return ESP_ERR_INVALID_ARG; }
    uint32_t zid = cfg_zone_id(c, slot);             // as on the other DJIs: zone id == mode value
    if (zid > 0xFF || !nano_mode_known((uint8_t)zid)) {
        // Unknown values have been reported to freeze a Nano: only the known list is ever sent.
        applog_note("nano zone %u: %lu is not a Nano mode (0, 1, 2, 5, 10, 40) -- not sent", slot + 1,
                    (unsigned long)zid);
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t m = (uint8_t)zid;
    request(NANO_ADDR_CAMERA, NANO_FL_REQUEST, NANO_SET_CAMERA, NANO_ID_MODE_SET, &m, 1,
            PEND_MODE, "set mode", false);
    return ESP_OK;
}

static esp_err_t nano_set_datetime(int64_t utc_ms, int16_t off_min, bool dst)
{
    (void)utc_ms; (void)off_min; (void)dst;
    return ESP_ERR_NOT_SUPPORTED;      // no clock command is known for the Nano
}
static esp_err_t nano_get_datetime(void) { return ESP_ERR_NOT_SUPPORTED; }
static esp_err_t nano_push_gps(const gps_fix_t *fix, int64_t utc_ms) { (void)fix; (void)utc_ms; return ESP_ERR_NOT_SUPPORTED; }
static esp_err_t nano_hilight(void) { return ESP_ERR_NOT_SUPPORTED; }

static esp_err_t nano_refresh(void)
{
    if (!s_ready) { return ESP_ERR_INVALID_STATE; }
    s_fmt_pushed = false;
    s_fmt_known = false;
    publish_format();
    subscribe_format();
    s_fmt_query_ms = now_ms();
    return ESP_OK;
}

// ---- link -------------------------------------------------------------
static const brand_gatt_t *nano_gatt(void)
{
    static const brand_gatt_t g = { .sub = { &U_NOTIFY.u, NULL, NULL, NULL }, .sub_n = 1 };
    return &g;
}

static void log_gatt_table(void)
{
#if NANO_DEBUG
    ble_uuid_any_t u; uint16_t h; uint8_t pr;
    DBG("MTU %u; characteristics (uuid@handle:properties):", ble_central_mtu());
    char line[120]; size_t k = 0;
    for (int i = 0; ble_central_chr_info(i, &u, &h, &pr); i++) {
        char us[BLE_UUID_STR_LEN];
        ble_uuid_to_str(&u.u, us);
        k += (size_t)snprintf(line + k, sizeof(line) - k, " %.10s@%u:%02x", us, h, pr);
        if (k > 80) { DBG("%s", line); k = 0; }
    }
    if (k) { DBG("%s", line); }
#endif
}

static esp_err_t nano_link_up(bool first_pair)
{
    CB = camera_cbs();
    h_write = ble_central_val_handle(&U_WRITE.u);
    h_notify = ble_central_val_handle(&U_NOTIFY.u);
    log_gatt_table();
    if (!h_write || !h_notify) {
        applog_note("nano: FFF4 / FFF5 not found (fff4=%u fff5=%u)", h_notify, h_write);
        return ESP_FAIL;
    }
    uint8_t props = 0;
    {
        ble_uuid_any_t u; uint16_t h; uint8_t pr;
        for (int i = 0; ble_central_chr_info(i, &u, &h, &pr); i++) { if (h == h_write) { props = pr; } }
    }
    if (props & (0x10 | 0x20)) { ble_central_subscribe(h_write, true); }   // notify / indicate on FFF5 too

    nano_reasm_reset(&rz4);
    nano_reasm_reset(&rz5);
    memset(s_pend, 0, sizeof(s_pend));
    s_txq_head = s_txq_n = 0;
    s_tx_any = false;
    s_session = false;
    s_up = true; s_ready = false; s_first_pair = first_pair; s_approved = false; s_resent = false;
    s_phase = PH_ARM; s_pair_reply = 0; s_pair_ms = 0;
    s_have_status = false; s_stale = false; s_mode_known = false; s_rec_state = 0; s_work_mode = 0;
    s_fmt_known = false; s_fmt_pushed = false; s_fmt_queries = 0;
    s_t0 = now_ms();
#if NANO_DEBUG
    s_rx_frames = s_tx_frames = s_rx_status = s_rx_batt = s_rx_param = s_rx_other = s_rx_notif = 0;
    s_seen_n = 0; s_summary_ms = s_t0;
#endif
    const cam_state_t *s = cam_scratch();
    s_no_secure = s_refused_n >= REFUSALS_MAX && memcmp(s_refused_addr, s->addr, 6) == 0;
    s_waking = s_adv_last.awake == 0 && memcmp(s_adv_last.addr, s->addr, 6) == 0 &&
               s_t0 - s_adv_last.ms < ASLEEP_FRESH_MS;
    s_wake_ok = false; s_wake_ms = 0; s_open_ms = s_keepalive_ms = s_t0;
    applog_note("nano: link up '%s' first_pair=%d wake=%d mtu=%u", s->name, first_pair, s_waking, ble_central_mtu());
    static const uint8_t arm[2] = { 0x01, 0x00 };
    ble_central_write(h_notify, arm, sizeof(arm), true);
    DBG("armed: wrote 0100 to FFF4");
    return ESP_OK;                                  // stays SYNCING until go_ready()
}

static bool nano_on_security(bool ok, int status)
{
    applog_note("nano: encryption %s (status %d, %s asked, %lu ms)", ok ? "on" : "FAILED", status,
                s_enc_asked ? "we" : "camera", (unsigned long)(now_ms() - s_t0));
    if (ok) {
        s_enc_ok = true;
        s_refused_n = 0;
        if (s_up && s_pair_ms && s_pair_reply == 0) { send_pairing(); }   // it may have ignored a clear one
    } else {
        s_enc_failed = true;
        if (s_enc_asked) {
            const uint8_t *a = cam_scratch()->addr;
            if (memcmp(s_refused_addr, a, 6) != 0) { memcpy(s_refused_addr, a, 6); s_refused_n = 0; }
            if (s_refused_n < 255) { s_refused_n++; }
        }
    }
    return true;                                    // handled: the link stays up either way
}

static void nano_link_down(void)
{
    if (s_up) {
#if NANO_DEBUG
        s_summary_ms = 0;
        summary(now_ms());
#endif
        applog_note("nano: link down after %lu ms (%s, enc=%d, pair reply %02x, status %s)",
                    (unsigned long)(now_ms() - s_t0), s_ready ? "was ready" : "never ready", s_enc_ok,
                    s_pair_reply, s_have_status ? "seen" : "never seen");
    }
    s_up = s_ready = s_session = false;
    s_txq_head = s_txq_n = 0;
    s_enc_asked = s_enc_ok = s_enc_failed = false;
    h_write = h_notify = 0;
}

// ---- adverts ----------------------------------------------------------
static bool nano_adv_match(const ble_adv_t *a)
{
    bool m = nano_adv_is_nano(a->mfg, a->mfg_len, a->name);
#if NANO_DEBUG
    static uint32_t last;
    if (m && (!last || now_ms() - last > 5000)) {
        last = now_ms();
        char hx[2 * 24 + 3];
        hex_str(hx, sizeof(hx), a->mfg, a->mfg_len, 24);
        DBG("advert %02x:%02x:%02x:%02x:%02x:%02x type=%u rssi=%d '%s' mfg=%s svc=%04x", a->addr[5], a->addr[4],
            a->addr[3], a->addr[2], a->addr[1], a->addr[0], a->addr_type, a->rssi, a->name, hx, a->svc_uuid16);
    }
#endif
    return m;
}

static int nano_advert_awake(const ble_adv_t *a)
{
    int v = nano_adv_awake(a->mfg, a->mfg_len);
    if (v < 0) { return v; }
    bool changed = memcmp(s_adv_last.addr, a->addr, 6) != 0 || s_adv_last.awake != v;
    memcpy(s_adv_last.addr, a->addr, 6);
    s_adv_last.awake = (int8_t)v;
    s_adv_last.ms = now_ms();
#if NANO_DEBUG
    if (changed) {
        char hx[2 * 24 + 3];
        hex_str(hx, sizeof(hx), a->mfg, a->mfg_len, 24);
        DBG("advert says %s, rssi=%d mfg=%s", v ? "awake" : "off", a->rssi, hx);
    }
#else
    (void)changed;
#endif
    return v;
}

const camera_driver_t *dji_nano_driver(void)
{
    static const camera_driver_t d = {
        .name = "nano",
        .pair_as = "dji",
        .no_connect_security = true,
        .keyless_ok = true,
        .sync_timeout_ms = 15000,
        .adv_match = nano_adv_match,
        .adv_awake = nano_advert_awake,
        .gatt = nano_gatt,
        .link_up = nano_link_up,
        .link_down = nano_link_down,
        .record = nano_record,
        .select_preset = nano_select_preset,
        .set_datetime = nano_set_datetime,
        .get_datetime = nano_get_datetime,
        .push_gps = nano_push_gps,
        .hilight = nano_hilight,
        .tick_1s = nano_tick_1s,
        .tick_fast = nano_tick_fast,
        .refresh = nano_refresh,
        .sync_tick = nano_sync_tick,
        .on_security = nano_on_security,
        .on_notify = nano_on_notify,
    };
    return &d;
}

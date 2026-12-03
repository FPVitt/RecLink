// DJI Osmo Nano wire protocol: checksums, frame build / reassembly, decoders, adverts.
#include "test.h"
#include "nano_proto.h"

static size_t unhex(uint8_t *out, const char *s)
{
    size_t n = 0;
    for (; s[0] && s[1]; s += 2) { unsigned v; sscanf(s, "%2x", &v); out[n++] = (uint8_t)v; }
    return n;
}

static void expect_frame(uint8_t receiver, uint16_t seq, uint8_t set, uint8_t id,
                         const void *pl, uint16_t n, const char *hex)
{
    uint8_t f[96], want[96];
    size_t len = nano_build(f, sizeof f, receiver, seq, NANO_FL_REQUEST, set, id, pl, n);
    size_t wl = unhex(want, hex);
    CHECK_EQ(len, wl);
    CHECK(len == wl && memcmp(f, want, wl) == 0);
}

// Reference frames published with Gnzlt/GarminOsmoNano's tests (@ 8369691f, MIT).
static void test_reference_frames(void)
{
    expect_frame(NANO_ADDR_SESSION, 0x1BCB, 0x00, 0x2B, "\x04\x00", 2, "550f04a202f01bcb40002b04009ab9");
    expect_frame(NANO_ADDR_SESSION, 0x1BCB, 0x00, 0x2B, "\x01\x01", 2, "550f04a202f01bcb40002b0101abd6");
    uint8_t pl[64];
    size_t n = nano_pair_payload(pl, sizeof pl, "284ae5b8d76b3375a04a6417ad71bea3", "osmo");
    CHECK_EQ(n, 38);
    expect_frame(NANO_ADDR_WIFI, 0x00A0, NANO_SET_WIFI, NANO_ID_PAIR, pl, (uint16_t)n,
        "553304c2020700a0400745203238346165356238643736623333373561303461363431376164373162656133046f736d6f8c02");
    expect_frame(NANO_ADDR_PARAM, 0x15C7, 0x00, NANO_ID_PARAM, "\x01\x00\x06\x00" "camera", 10,
        "55170438022815c74000990100060063616d657261e5af");
    CHECK_EQ(nano_pair_payload(pl, 4, "abcd", "e"), 0);
    // Record start as published in KonradIT/osmosis MEDIA_PROTOCOL.md (@ 858c3022, MIT).
    expect_frame(NANO_ADDR_CAMERA, 0x0204, NANO_SET_CAMERA, NANO_ID_RECORD, "\x01", 1,
                 "550e046602010204400202014e61");
    // A reply swaps the request's addresses.
    uint8_t f[32];
    CHECK_EQ(nano_build_from(f, sizeof f, 0x22, NANO_ADDR_WIFI, 5, NANO_FL_REPLY, NANO_SET_WIFI,
                             NANO_ID_PAIR_OK, (const uint8_t *)"", 1), 14);
    CHECK_EQ(f[4], 0x22); CHECK_EQ(f[5], NANO_ADDR_WIFI);
}

typedef struct { int n; uint8_t set, id, flags; uint16_t seq, len; uint8_t first; } got_t;
static void on_frame(const nano_frame_t *f, void *arg)
{
    got_t *g = arg;
    g->n++; g->set = f->cmd_set; g->id = f->cmd_id; g->flags = f->flags; g->seq = f->seq;
    g->len = f->payload_len; g->first = f->payload_len ? f->payload[0] : 0;
}

static size_t status_frame(uint8_t *f, size_t cap, uint8_t b0)
{
    uint8_t pl[60] = { 0 };
    pl[0] = b0;
    return nano_build(f, cap, NANO_ADDR_APP, 9, NANO_FL_PUSH, NANO_SET_CAMERA, NANO_ID_STATUS, pl, sizeof pl);
}

static void test_split_across_notifications(void)
{
    uint8_t f[96];
    size_t n = status_frame(f, sizeof f, 0x81);
    for (size_t chunk = 1; chunk <= n; chunk++) {
        nano_reasm_t r; nano_reasm_reset(&r);
        got_t g = { 0 };
        for (size_t off = 0; off < n; off += chunk) {
            size_t k = (n - off < chunk) ? n - off : chunk;
            nano_reasm_feed(&r, f + off, (uint16_t)k, on_frame, &g);
        }
        CHECK_EQ(g.n, 1); CHECK_EQ(g.len, 60); CHECK_EQ(g.first, 0x81); CHECK_EQ(g.seq, 9);
        CHECK_EQ(r.junk, 0); CHECK_EQ(r.bad_crc, 0);
    }
}

static void test_junk_crc_and_several(void)
{
    uint8_t f[96], stream[512];
    size_t n = status_frame(f, sizeof f, 0x01), k = 0;
    const uint8_t junk[] = { 0x00, 0x55, 0x55, 0xAA, 0x08 };        // false start bytes
    memcpy(stream + k, junk, sizeof junk); k += sizeof junk;
    memcpy(stream + k, f, n); k += n;
    memcpy(stream + k, f, n); stream[k + 20] ^= 0xFF; k += n;       // broken CRC16
    memcpy(stream + k, f, n); k += n;
    memcpy(stream + k, f, n); k += n;
    nano_reasm_t r; nano_reasm_reset(&r);
    got_t g = { 0 };
    nano_reasm_feed(&r, stream, (uint16_t)k, on_frame, &g);
    CHECK_EQ(g.n, 3);
    CHECK(r.bad_crc >= 1);
    CHECK(r.junk >= sizeof junk);
}

static void test_over_long_frame_is_skipped(void)
{
    uint8_t big[420] = { NANO_SOF, 400 & 0xFF, 0x04 | (400 >> 8), 0 };
    big[3] = nano_crc8(big, 3);
    uint8_t f[96];
    size_t n = status_frame(f, sizeof f, 0x01);
    nano_reasm_t r; nano_reasm_reset(&r);
    got_t g = { 0 };
    nano_reasm_feed(&r, big, 20, on_frame, &g);                      // header, then the rest in pieces
    nano_reasm_feed(&r, big + 20, 300, on_frame, &g);
    nano_reasm_feed(&r, big + 320, 80, on_frame, &g);
    nano_reasm_feed(&r, f, (uint16_t)n, on_frame, &g);
    CHECK_EQ(r.too_long, 1);
    CHECK_EQ(g.n, 1);
}

static void test_random_input(void)
{
    nano_reasm_t r; nano_reasm_reset(&r);
    got_t g = { 0 };
    srand(7);
    for (int i = 0; i < 20000; i++) {
        uint8_t b[64]; uint16_t n = (uint16_t)(rand() % 64);
        for (int j = 0; j < n; j++) { b[j] = (rand() % 6) ? (uint8_t)rand() : NANO_SOF; }
        nano_reasm_feed(&r, b, n, on_frame, &g);
        CHECK(r.have < NANO_FRAME_MAX);
        // the same with a good header in front, so the length path is walked too
        uint8_t h[4] = { NANO_SOF, (uint8_t)rand(), (uint8_t)(0x04 | (rand() & 3)), 0 };
        h[3] = nano_crc8(h, 3);
        if (!(i % 7)) { nano_reasm_feed(&r, h, 4, on_frame, &g); }
    }
}

static void test_status(void)
{
    uint8_t p[60] = { 0 };
    p[0] = 0x81;                                        // recording
    p[4] = 1;
    p[9] = 0x00; p[10] = 0x20; p[11] = 0x00;            // 8192 MB
    p[17] = 0x10; p[18] = 0x0E;                         // 3600 s
    p[29] = 42;
    p[57] = 0x01;
    nano_status_t s;
    CHECK(nano_parse_status(p, sizeof p, &s));
    CHECK_EQ(s.rec_state, 2); CHECK_EQ(s.work_mode, 1);
    CHECK(s.has_sd && s.has_left && s.has_clip && s.has_mode);
    CHECK_EQ(s.sd_free_mb, 8192); CHECK_EQ(s.left_s, 3600); CHECK_EQ(s.clip_s, 42); CHECK_EQ(s.mode, 1);
    p[0] = 0x41; CHECK(nano_parse_status(p, sizeof p, &s)); CHECK_EQ(s.rec_state, 1);
    p[0] = 0xC1; CHECK(nano_parse_status(p, sizeof p, &s)); CHECK_EQ(s.rec_state, 3);
    p[0] = 0x01; CHECK(nano_parse_status(p, sizeof p, &s)); CHECK_EQ(s.rec_state, 0);
    p[57] = 0x77; CHECK(nano_parse_status(p, sizeof p, &s)); CHECK(!s.has_mode);     // unknown mode: blank
    p[19] = 0xFF; p[20] = 0xFF;                         // time left is 16 bits wide
    CHECK(nano_parse_status(p, sizeof p, &s)); CHECK_EQ(s.left_s, 3600);
    CHECK(nano_parse_status(p, 37, &s)); CHECK(s.has_sd && s.has_left && s.has_clip && !s.has_mode);
    CHECK(!nano_parse_status(p, 36, &s));               // compact form: says nothing about recording
}

static void test_battery_and_format(void)
{
    uint8_t p[32] = { 0 }, pct = 0;
    p[20] = 87;
    CHECK(nano_parse_battery(p, 21, &pct)); CHECK_EQ(pct, 87);
    CHECK(!nano_parse_battery(p, 20, &pct));
    p[20] = 101; CHECK(!nano_parse_battery(p, 21, &pct));
    const uint8_t ack[] = { 0x01 }, data[] = { 0x00, 0x10, 0x06, 0, 0, 0 };
    uint8_t res, fps;
    CHECK(!nano_parse_format_reply(ack, 1, &res, &fps));
    CHECK(nano_parse_format_reply(data, sizeof data, &res, &fps)); CHECK_EQ(res, 16); CHECK_EQ(fps, 6);
}

static void test_param(void)
{
    uint8_t s[64];
    size_t nl = strlen(NANO_PARAM_VIDEO);
    size_t n = nano_param_subscribe(s, sizeof s, NANO_PARAM_VIDEO, 0x01020304);
    CHECK_EQ(n, 15 + nl + 4);
    CHECK_EQ(s[4], 0x04); CHECK_EQ(s[7], 0x01); CHECK_EQ(s[13], nl); CHECK_EQ(s[11], nl + 6);
    CHECK_EQ(nano_param_subscribe(s, 10, NANO_PARAM_VIDEO, 1), 0);

    uint8_t p[64] = { 0 };
    p[1] = 0x06; p[13] = (uint8_t)nl;
    memcpy(&p[15], NANO_PARAM_VIDEO, nl);
    size_t vo = 15 + nl + 6;
    p[vo] = 3; p[vo + 2] = 16; p[vo + 3] = 3; p[vo + 4] = 9;
    const uint8_t *v; uint16_t vl;
    CHECK(nano_param_value(p, (uint16_t)(vo + 5), NANO_PARAM_VIDEO, &v, &vl));
    CHECK_EQ(vl, 3); CHECK_EQ(v[0], 16); CHECK_EQ(v[1], 3);
    CHECK(!nano_param_value(p, (uint16_t)(vo + 4), NANO_PARAM_VIDEO, &v, &vl));   // value cut short
    CHECK(!nano_param_value(p, (uint16_t)(vo + 5), "cam_other", &v, &vl));
    for (uint16_t k = 0; k < vo + 5; k++) { (void)nano_param_value(p, k, NANO_PARAM_VIDEO, &v, &vl); }
}

static void test_adverts(void)
{
    uint8_t nano[12] = { 0xAA, 0x08, 0x19, 0x00, 0x00, 1, 2, 3, 4, 5, 6, 0x02 };
    CHECK(nano_adv_is_nano(nano, 12, ""));
    CHECK_EQ(nano_adv_awake(nano, 12), 1);
    nano[11] = 0x03; CHECK_EQ(nano_adv_awake(nano, 12), 0);
    nano[11] = 0x07; CHECK_EQ(nano_adv_awake(nano, 12), -1);
    CHECK_EQ(nano_adv_awake(nano, 11), -1);
    const uint8_t action[8] = { 0xAA, 0x08, 0x15, 0x00, 0xFA, 0, 0, 0 };
    CHECK(!nano_adv_is_nano(action, 8, "OsmoAction6-1234"));
    CHECK_EQ(nano_adv_awake(action, 8), -1);
    CHECK(nano_adv_is_nano(NULL, 0, "OsmoNano-673E"));
    CHECK(!nano_adv_is_nano(NULL, 0, "Osmo360-8ED9"));
    uint8_t newer[14] = { 0xAA, 0x08, 0, 0, 0, 0, 0, 0x04, 0, 0, 0, 0, 222, 0 };
    CHECK(nano_adv_is_nano(newer, 14, ""));
    CHECK_EQ(nano_adv_awake(newer, 14), -1);
}

static void test_replies(void)
{
    uint8_t out[NANO_TX_MAX - NANO_OVERHEAD], frame[NANO_TX_MAX], body[100];
    for (int i = 0; i < (int)sizeof body; i++) { body[i] = (uint8_t)(i + 1); }
    nano_frame_t q = { .sender = 0x28, .receiver = 0x02, .flags = NANO_FL_REQUEST,
                       .cmd_set = NANO_SET_WIFI, .cmd_id = NANO_ID_PAIR_OK, .payload = body, .payload_len = 1 };
    CHECK_EQ(nano_reply_payload(&q, out, sizeof out), 1); CHECK_EQ(out[0], 0);            // approval: [00]
    q.cmd_set = NANO_SET_GENERAL; q.cmd_id = NANO_ID_WHO; q.payload_len = 3;
    uint16_t n = nano_reply_payload(&q, out, sizeof out);                                  // who are you
    CHECK_EQ(n, NANO_IDENTITY_LEN);
    CHECK(out[0] == 0 && memcmp(&out[1], "APP", 3) == 0 && out[41] == 2 && out[50] == 2 && out[51] == 8);
    int zeros = 0; for (int i = 0; i < n; i++) { zeros += out[i] == 0; }
    CHECK_EQ(zeros, NANO_IDENTITY_LEN - 6);
    CHECK(nano_build_from(frame, sizeof frame, q.receiver, q.sender, 7, NANO_FL_REPLY,
                          q.cmd_set, q.cmd_id, out, n) == NANO_IDENTITY_LEN + NANO_OVERHEAD);
    q.cmd_id = 0x74; q.payload_len = 20;                                                   // anything else: echo
    CHECK_EQ(nano_reply_payload(&q, out, sizeof out), 20); CHECK(memcmp(out, body, 20) == 0);
    q.payload_len = sizeof out;     CHECK_EQ(nano_reply_payload(&q, out, sizeof out), sizeof out);
    q.payload_len = sizeof out + 1; CHECK_EQ(nano_reply_payload(&q, out, sizeof out), 0); // too long: empty
}

static void test_modes(void)
{
    int known = 0;
    for (int m = 0; m < 256; m++) { known += nano_mode_known((uint8_t)m); }
    CHECK_EQ(known, 6);
    CHECK(nano_mode_known(0x28) && !nano_mode_known(0x34));
}

int main(void)
{
    RUN(test_reference_frames);
    RUN(test_split_across_notifications);
    RUN(test_junk_crc_and_several);
    RUN(test_over_long_frame_is_skipped);
    RUN(test_random_input);
    RUN(test_status);
    RUN(test_battery_and_format);
    RUN(test_param);
    RUN(test_adverts);
    RUN(test_replies);
    RUN(test_modes);
    TEST_MAIN_END();
}

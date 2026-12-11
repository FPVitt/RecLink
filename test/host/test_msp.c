// MSPv2 codec (encode + streaming RX parser) and the response payload parsers.
#include "test.h"
#include "msp.h"
#include "msp_codec.h"
#include "msp_parse.h"

uint32_t now_ms(void) { return 12345; }     // stub for monoclock.c

static void to_response(uint8_t *frame) { frame[2] = '>'; }   // the CRC does not cover the direction byte

static void test_encode_known_frames(void)
{
    uint8_t out[16];
    size_t n = msp_encode(out, sizeof out, MSP_API_VERSION, NULL, 0);
    const uint8_t want_api[] = { '$', 'X', '<', 0x00, 0x01, 0x00, 0x00, 0x00, 0x45 };
    CHECK_EQ(n, sizeof want_api);
    CHECK(memcmp(out, want_api, sizeof want_api) == 0);

    n = msp_encode(out, sizeof out, MSP_STATUS, NULL, 0);
    const uint8_t want_status[] = { '$', 'X', '<', 0x00, 0x65, 0x00, 0x00, 0x00, 0xCA };
    CHECK_EQ(n, sizeof want_status);
    CHECK(memcmp(out, want_status, sizeof want_status) == 0);
}

static void test_encode_limits(void)
{
    uint8_t out[MSP_MAX_PAYLOAD + 16], pl[MSP_MAX_PAYLOAD + 1] = { 0 };
    CHECK_EQ(msp_encode(out, sizeof out, 1, pl, MSP_MAX_PAYLOAD), MSP_MAX_PAYLOAD + 9);
    CHECK_EQ(msp_encode(out, sizeof out, 1, pl, MSP_MAX_PAYLOAD + 1), 0);   // payload too large
    CHECK_EQ(msp_encode(out, 8, 1, NULL, 0), 0);                            // output buffer too small
    CHECK_EQ(msp_encode(out, 9, 1, NULL, 0), 9);                            // exactly fits
}

static void test_rx_round_trip_bytewise(void)
{
    uint8_t pl[40], f[64];
    for (int i = 0; i < 40; i++) { pl[i] = (uint8_t)(i * 5 + 1); }
    size_t n = msp_encode(f, sizeof f, 0x3007, pl, 40);      // a two-byte function id
    to_response(f);
    msp_rx_t rx; msp_rx_reset(&rx);
    msp_frame_t fr; bool crc = false; int got = 0;
    for (size_t i = 0; i < n; i++) { if (msp_rx_byte(&rx, f[i], &fr, &crc)) { got++; } }
    CHECK_EQ(got, 1); CHECK(!crc);
    CHECK_EQ(fr.func, 0x3007); CHECK_EQ(fr.len, 40); CHECK_EQ(fr.dir, '>');
    CHECK(memcmp(fr.payload, pl, 40) == 0);
}

static void test_rx_bad_crc_and_resync(void)
{
    uint8_t good[32], bad[32], pl[4] = { 1, 2, 3, 4 };
    size_t n = msp_encode(good, sizeof good, MSP_RC, pl, 4); to_response(good);
    memcpy(bad, good, n); bad[n - 2] ^= 0x01;                // corrupt one payload byte
    msp_rx_t rx; msp_rx_reset(&rx);
    msp_frame_t fr; bool crc = false; int got = 0;
    for (size_t i = 0; i < n; i++) { if (msp_rx_byte(&rx, bad[i], &fr, &crc)) { got++; } }
    CHECK_EQ(got, 0); CHECK(crc);                            // rejected, and reported as a CRC error
    crc = false;
    // garbage, then a good frame, then another good frame back to back
    const uint8_t noise[] = { 0x00, '$', 'M', 0xFF, '$', '$', 'X' };
    for (size_t i = 0; i < sizeof noise; i++) { msp_rx_byte(&rx, noise[i], &fr, &crc); }
    msp_rx_reset(&rx); crc = false; got = 0;
    for (int rep = 0; rep < 2; rep++) {
        for (size_t i = 0; i < n; i++) { if (msp_rx_byte(&rx, good[i], &fr, &crc)) { got++; } }
    }
    CHECK_EQ(got, 2); CHECK(!crc);
}

static void test_rx_oversize_rejected(void)
{
    // A length field above MSP_MAX_PAYLOAD must be refused before any byte is buffered.
    uint8_t hdr[] = { '$', 'X', '>', 0x00, 0x69, 0x00, 0x01, 0x01 /* len 257 */ };
    msp_rx_t rx; msp_rx_reset(&rx);
    msp_frame_t fr; bool crc = false;
    for (size_t i = 0; i < sizeof hdr; i++) { CHECK(!msp_rx_byte(&rx, hdr[i], &fr, &crc)); }
    for (int i = 0; i < 600; i++) { CHECK(!msp_rx_byte(&rx, 0xAA, &fr, &crc)); }   // stays out of the payload state
    uint8_t good[16]; size_t n = msp_encode(good, sizeof good, MSP_API_VERSION, NULL, 0); to_response(good);
    int got = 0;
    for (size_t i = 0; i < n; i++) { if (msp_rx_byte(&rx, good[i], &fr, &crc)) { got++; } }
    CHECK_EQ(got, 1);                                        // and the parser recovered
}

static msp_frame_t resp(uint16_t func, const uint8_t *pl, uint16_t len)
{
    msp_frame_t f; memset(&f, 0, sizeof f);
    f.func = func; f.len = len; f.dir = '>';
    if (len) { memcpy(f.payload, pl, len); }
    return f;
}

static void test_parse_battery_state(void)
{
    fc_state_t s; memset(&s, 0, sizeof s);
    msp_parse_ctx_t ctx; msp_parse_ctx_init(&ctx, 6);
    // cells 4, capacity 1300, 15.9 V (0.1 V), 250 mAh, 12.50 A, state OK, 15.87 V (0.01 V)
    uint8_t full[11] = { 4, 0x14, 0x05, 159, 250, 0, 0xE2, 0x04, 0, 0x33, 0x06 };
    msp_frame_t f = resp(MSP_BATTERY_STATE, full, 11);
    CHECK(msp_parse_frame(&f, &s, &ctx));
    CHECK_EQ(s.batt_cells, 4); CHECK_EQ(s.batt_cv, 1587); CHECK_EQ(s.batt_state, 0);
    // a reply without the 0.01 V field falls back to the whole 0.1 V
    f = resp(MSP_BATTERY_STATE, full, 9);
    msp_parse_frame(&f, &s, &ctx);
    CHECK_EQ(s.batt_cells, 4); CHECK_EQ(s.batt_cv, 1590);
    // no battery: zero cells
    uint8_t none[11] = { 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0 };
    f = resp(MSP_BATTERY_STATE, none, 11);
    msp_parse_frame(&f, &s, &ctx);
    CHECK_EQ(s.batt_cells, 0); CHECK_EQ(s.batt_cv, 0); CHECK_EQ(s.batt_state, 3);
    // a short reply changes nothing
    f = resp(MSP_BATTERY_STATE, full, 8);
    s.batt_cells = 6;
    CHECK(!msp_parse_frame(&f, &s, &ctx)); CHECK_EQ(s.batt_cells, 6);
}

static void test_parse_api_version(void)
{
    fc_state_t s; memset(&s, 0, sizeof s);
    msp_parse_ctx_t ctx; msp_parse_ctx_init(&ctx, 6);
    uint8_t ok[3] = { 0, 1, 47 }, old[3] = { 0, 1, 46 }, newer[3] = { 0, 2, 0 };
    msp_frame_t f = resp(MSP_API_VERSION, ok, 3);
    CHECK(msp_parse_frame(&f, &s, &ctx)); CHECK(s.osd_supported);                 // 1.47: custom OSD messages exist
    f = resp(MSP_API_VERSION, old, 3);   msp_parse_frame(&f, &s, &ctx); CHECK(!s.osd_supported);
    f = resp(MSP_API_VERSION, newer, 3); msp_parse_frame(&f, &s, &ctx); CHECK(s.osd_supported);
    f = resp(MSP_API_VERSION, ok, 2);    CHECK(!msp_parse_frame(&f, &s, &ctx));   // short payload ignored
}

static void test_parse_arm_state(void)
{
    fc_state_t s; memset(&s, 0, sizeof s);
    msp_parse_ctx_t ctx; msp_parse_ctx_init(&ctx, 6);
    uint8_t status[25] = { 0 };
    status[4] = 0x08;                                        // sensors: GPS present
    // Before MSP_BOXIDS the arm bit index is unknown: armed must stay UNKNOWN, never "disarmed".
    status[6] = 0x02;                                        // flightModeFlags bit 1
    msp_frame_t f = resp(MSP_STATUS, status, 25);
    msp_parse_frame(&f, &s, &ctx);
    CHECK(!s.armed_valid); CHECK(s.gps_present);
    // BOXIDS: permanent id 0 (BOXARM) is at bit 1
    uint8_t boxids[4] = { 3, 0, 1, 2 };
    f = resp(MSP_BOXIDS, boxids, 4); msp_parse_frame(&f, &s, &ctx);
    CHECK_EQ(s.arm_bit_index, 1);
    f = resp(MSP_STATUS, status, 25); msp_parse_frame(&f, &s, &ctx);
    CHECK(s.armed_valid); CHECK(s.armed);
    status[6] = 0x00;
    f = resp(MSP_STATUS, status, 25); msp_parse_frame(&f, &s, &ctx);
    CHECK(s.armed_valid); CHECK(!s.armed);
    // BOXARM missing from the list: stays unresolved
    uint8_t nobox[3] = { 3, 4, 5 };
    f = resp(MSP_BOXIDS, nobox, 3); msp_parse_frame(&f, &s, &ctx);
    CHECK_EQ(s.arm_bit_index, -1);
}

static void test_parse_status_lengths(void)
{
    fc_state_t s; memset(&s, 0, sizeof s);
    msp_parse_ctx_t ctx; msp_parse_ctx_init(&ctx, 6);
    uint8_t boxids[1] = { 0 };
    msp_frame_t f = resp(MSP_BOXIDS, boxids, 1); msp_parse_frame(&f, &s, &ctx);
    uint8_t st[32] = { 0 };
    st[6] = 0x01;
    // too short: nothing is decoded
    f = resp(MSP_STATUS, st, 12); msp_parse_frame(&f, &s, &ctx); CHECK(!s.armed_valid);
    // armingDisableFlags forward walk: bc = p[15]; flags u32 at 17+bc
    memset(st, 0, sizeof st); st[6] = 0x01;
    st[15] = 0; st[16] = 0;  st[17] = 0x78; st[18] = 0x56; st[19] = 0x34; st[20] = 0x12;
    f = resp(MSP_STATUS, st, 25); msp_parse_frame(&f, &s, &ctx);
    CHECK_EQ(s.arming_disable_flags, 0x12345678u);
    // a 15-byte frame has no p[15]: the flags must be left alone (previously a length off-by-one)
    s.arming_disable_flags = 0xDEADBEEF;
    f = resp(MSP_STATUS, st, 15); msp_parse_frame(&f, &s, &ctx);
    CHECK_EQ(s.arming_disable_flags, 0xDEADBEEFu);
    // a byte-count that points past the end is ignored, not read
    st[15] = 200;
    f = resp(MSP_STATUS, st, 25); msp_parse_frame(&f, &s, &ctx);
    CHECK_EQ(s.arming_disable_flags, 0xDEADBEEFu);
}

static void test_parse_variant_rc_and_errors(void)
{
    fc_state_t s; memset(&s, 0, sizeof s);
    msp_parse_ctx_t ctx; msp_parse_ctx_init(&ctx, 6);
    msp_frame_t f = resp(MSP_FC_VARIANT, (const uint8_t *)"BTFL", 4);
    CHECK(msp_parse_frame(&f, &s, &ctx)); CHECK(strcmp(s.fc_variant, "BTFL") == 0);
    uint8_t rc[12];
    for (int i = 0; i < 6; i++) { rc[i * 2] = (uint8_t)(1500 + i * 100); rc[i * 2 + 1] = (uint8_t)((1500 + i * 100) >> 8); }
    f = resp(MSP_RC, rc, 12); msp_parse_frame(&f, &s, &ctx);
    CHECK_EQ(s.rc_channel_count, 6); CHECK_EQ(s.rc[0], 1500); CHECK_EQ(s.rc[5], 2000);
    uint8_t big[200] = { 0 };
    f = resp(MSP_RC, big, 200); msp_parse_frame(&f, &s, &ctx);
    CHECK(s.rc_channel_count <= 18);                          // never past the rc[] array
    f = resp(MSP_STATUS, big, 25); f.dir = '!';               // an FC error reply changes nothing
    CHECK(!msp_parse_frame(&f, &s, &ctx));
}

// Remote ID additions (spec 8.8.6): MSP_ATTITUDE yaw (whole degrees, reduced mod 360), the
// MSP_STATUS compass bit, and the RAW_GPS receive time for the GPS gate.
static void test_parse_attitude_mag_gps_rx(void)
{
    fc_state_t s; memset(&s, 0, sizeof s);
    msp_parse_ctx_t ctx; msp_parse_ctx_init(&ctx, 6);
    uint8_t att[6] = { 0x10, 0x00, 0xF0, 0xFF, 45, 0 };          // roll 1.6, pitch -1.6, yaw 45
    msp_frame_t f = resp(MSP_ATTITUDE, att, 6);
    CHECK(msp_parse_frame(&f, &s, &ctx)); CHECK_EQ(s.yaw_deg, 45); CHECK_EQ(s.att_rx_ms, 12345);
    att[4] = (uint8_t)(-10 & 0xFF); att[5] = (uint8_t)((-10 >> 8) & 0xFF);
    f = resp(MSP_ATTITUDE, att, 6); msp_parse_frame(&f, &s, &ctx); CHECK_EQ(s.yaw_deg, 350);
    att[4] = 370 & 0xFF; att[5] = 370 >> 8;
    f = resp(MSP_ATTITUDE, att, 6); msp_parse_frame(&f, &s, &ctx); CHECK_EQ(s.yaw_deg, 10);
    s.att_rx_ms = 0;
    f = resp(MSP_ATTITUDE, att, 5); msp_parse_frame(&f, &s, &ctx); CHECK_EQ(s.att_rx_ms, 0);  // truncated
    uint8_t st[25] = { 0 }; st[4] = (1u << 2) | (1u << 3);       // MAG | GPS sensor bits
    f = resp(MSP_STATUS, st, 25); msp_parse_frame(&f, &s, &ctx);
    CHECK(s.mag_present); CHECK(s.gps_present);
    uint8_t gps[16] = { 2, 9 };
    f = resp(MSP_RAW_GPS, gps, 16); msp_parse_frame(&f, &s, &ctx);
    CHECK_EQ(s.gps_rx_ms, 12345); CHECK_EQ(s.gps.fix, 3); CHECK_EQ(s.gps.sats, 9);
}

// '<' frames are requests: RecLink's own TX heard back on a floating or shorted RX. They must
// neither count as the flight controller nor be parsed.
static void test_own_requests_ignored(void)
{
    fc_state_t s; memset(&s, 0, sizeof s);
    msp_parse_ctx_t ctx; msp_parse_ctx_init(&ctx, 6);
    uint8_t boxids[1] = { 0 };
    msp_frame_t f = resp(MSP_BOXIDS, boxids, 1); msp_parse_frame(&f, &s, &ctx);
    uint8_t out[16];
    size_t n = msp_encode(out, sizeof out, MSP_BOXIDS, NULL, 0);
    msp_rx_t rx; msp_rx_reset(&rx);
    msp_frame_t fr; bool crc = false; int got = 0;
    for (size_t i = 0; i < n; i++) { if (msp_rx_byte(&rx, out[i], &fr, &crc)) { got++; } }
    CHECK_EQ(got, 1); CHECK_EQ(fr.dir, '<');                 // a well-formed frame ...
    CHECK(!msp_frame_from_fc(&fr));                          // ... that is not from the FC
    CHECK(!msp_parse_frame(&fr, &s, &ctx));
    CHECK_EQ(s.arm_bit_index, 0); CHECK(ctx.boxids_ok);      // the resolved arm bit survives
    fr.dir = '>'; CHECK(msp_frame_from_fc(&fr));
    fr.dir = '!'; CHECK(msp_frame_from_fc(&fr));
}

// "Connected" means the arm state was decoded recently, not merely that bytes arrive.
static void test_link_eval(void)
{
    fc_state_t s; memset(&s, 0, sizeof s);
    msp_parse_ctx_t ctx; msp_parse_ctx_init(&ctx, 6);
    bool alive, up;
    msp_link_eval(&s, 100, &alive, &up); CHECK(!alive); CHECK(!up);          // nothing heard yet
    s.last_rx_ms = 12345;                                                    // some reply, no arm state
    msp_link_eval(&s, 12345, &alive, &up); CHECK(alive); CHECK(!up);
    uint8_t status[25] = { 0 };
    msp_frame_t f = resp(MSP_STATUS, status, 25); msp_parse_frame(&f, &s, &ctx);
    msp_link_eval(&s, 12345, &alive, &up); CHECK(!up);                       // STATUS before BOXIDS
    uint8_t boxids[1] = { 0 };
    f = resp(MSP_BOXIDS, boxids, 1); msp_parse_frame(&f, &s, &ctx);
    msp_link_eval(&s, 12345, &alive, &up); CHECK(!up);                       // BOXIDS alone is not enough
    f = resp(MSP_STATUS, status, 12); msp_parse_frame(&f, &s, &ctx);
    msp_link_eval(&s, 12345, &alive, &up); CHECK(!up);                       // truncated STATUS
    f = resp(MSP_STATUS, status, 25); msp_parse_frame(&f, &s, &ctx);
    CHECK_EQ(s.armed_rx_ms, 12345);
    msp_link_eval(&s, 12345, &alive, &up); CHECK(alive); CHECK(up); CHECK(!s.armed);
    // arm state goes stale while other replies keep coming: not connected any more
    s.last_rx_ms = 12345 + FC_LINK_TIMEOUT_MS;
    msp_link_eval(&s, 12345 + FC_LINK_TIMEOUT_MS, &alive, &up); CHECK(alive); CHECK(!up);
    // silence
    s.last_rx_ms = 12345;
    msp_link_eval(&s, 12345 + FC_LINK_TIMEOUT_MS - 1, &alive, &up); CHECK(alive); CHECK(up);
    msp_link_eval(&s, 12345 + FC_LINK_TIMEOUT_MS, &alive, &up); CHECK(!alive); CHECK(!up);
}

int main(void)
{
    RUN(test_encode_known_frames);
    RUN(test_encode_limits);
    RUN(test_rx_round_trip_bytewise);
    RUN(test_rx_bad_crc_and_resync);
    RUN(test_rx_oversize_rejected);
    RUN(test_parse_api_version);
    RUN(test_parse_battery_state);
    RUN(test_parse_arm_state);
    RUN(test_parse_status_lengths);
    RUN(test_parse_variant_rc_and_errors);
    RUN(test_parse_attitude_mag_gps_rx);
    RUN(test_own_requests_ignored);
    RUN(test_link_eval);
    TEST_MAIN_END();
}

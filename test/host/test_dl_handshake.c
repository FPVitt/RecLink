// The "reboot into download mode" handshake: both lines, the code, and every way it must stay quiet.
#include "test.h"
#include "dl_handshake.h"

static dl_action_t feed_str(dl_hs_t *h, const char *s, uint32_t t, bool allowed, uint32_t rnd)
{
    dl_action_t a = DL_NONE;
    for (; *s; s++) {
        dl_action_t x = dl_hs_feed(h, (uint8_t)*s, t, allowed, rnd);
        if (x != DL_NONE) { a = x; }
    }
    return a;
}

static void test_happy_path(void)
{
    dl_hs_t h; dl_hs_init(&h);
    CHECK_EQ(feed_str(&h, "RLDL?\n", 1000, true, 0x1234ABCD), DL_SEND);
    CHECK(strcmp(h.out, "RLDL:1234abcd\n") == 0);
    CHECK_EQ(feed_str(&h, "RLDL!1234abcd\n", 2000, true, 0), DL_GO);
    CHECK(strcmp(h.out, "RLDL:GO\n") == 0);
    // CR, LF or CRLF all end a line; noise before the line does not matter
    dl_hs_init(&h);
    CHECK_EQ(feed_str(&h, "\x01$X<\xff\r\nRLDL?\r\n", 0, true, 0xDEADBEEF), DL_SEND);
    CHECK(strcmp(h.out, "RLDL:deadbeef\n") == 0);
    CHECK_EQ(feed_str(&h, "RLDL!deadbeef\r\n", 10, true, 0), DL_GO);
}

static void test_stays_quiet_when_not_allowed(void)
{
    dl_hs_t h; dl_hs_init(&h);
    CHECK_EQ(feed_str(&h, "RLDL?\n", 0, false, 0x11111111), DL_NONE);      // the FC is talking, or airborne
    // a code issued while allowed is no good once it is no longer allowed
    CHECK_EQ(feed_str(&h, "RLDL?\n", 0, true, 0x22222222), DL_SEND);
    CHECK_EQ(feed_str(&h, "RLDL!22222223\n", 1, false, 0), DL_NONE);
    CHECK_EQ(feed_str(&h, "RLDL!22222223\n", 1, true, 0), DL_NONE);        // the code is gone after one try
    CHECK_EQ(feed_str(&h, "RLDL?\n", 0, true, 0x22222222), DL_SEND);
    CHECK_EQ(feed_str(&h, "RLDL!22222223\n", 1, false, 0), DL_NONE);
}

static void test_wrong_code_late_and_replay(void)
{
    dl_hs_t h; dl_hs_init(&h);
    feed_str(&h, "RLDL?\n", 100, true, 0xAAAAAAAA);
    CHECK_EQ(feed_str(&h, "RLDL!aaaaaaac\n", 200, true, 0), DL_NONE);      // wrong code
    CHECK_EQ(feed_str(&h, "RLDL!aaaaaaac\n", 200, true, 0), DL_NONE);
    feed_str(&h, "RLDL?\n", 100, true, 0xAAAAAAAA);
    CHECK_EQ(feed_str(&h, "RLDL!aaaaaaac\n", 100 + DL_CODE_WINDOW_MS + 1, true, 0), DL_NONE);   // late
    feed_str(&h, "RLDL?\n", 100, true, 0xAAAAAAAA);
    CHECK_EQ(feed_str(&h, "RLDL!aaaaaaac\n", 100 + DL_CODE_WINDOW_MS, true, 0), DL_NONE);      // still the wrong code
    feed_str(&h, "RLDL?\n", 100, true, 0xAAAAAAAA);
    CHECK_EQ(feed_str(&h, "RLDL!aaaaaaab\n", 100 + DL_CODE_WINDOW_MS, true, 0), DL_GO);        // right code, last moment
    CHECK_EQ(feed_str(&h, "RLDL!aaaaaaab\n", 100, true, 0), DL_NONE);                          // replay
    // an answer with no question
    dl_hs_init(&h);
    CHECK_EQ(feed_str(&h, "RLDL!00000001\n", 0, true, 0), DL_NONE);
}

static void test_malformed_lines(void)
{
    dl_hs_t h; dl_hs_init(&h);
    CHECK_EQ(feed_str(&h, "RLDL\n", 0, true, 1), DL_NONE);
    CHECK_EQ(feed_str(&h, "RLDL??\n", 0, true, 1), DL_NONE);
    CHECK_EQ(feed_str(&h, "xRLDL?\n", 0, true, 1), DL_NONE);               // must be the whole line
    CHECK_EQ(feed_str(&h, "rldl?\n", 0, true, 1), DL_NONE);
    CHECK_EQ(feed_str(&h, "RLDL?RLDL?RLDL?RLDL?RLDL?\n", 0, true, 1), DL_NONE);   // over-long
    CHECK_EQ(feed_str(&h, "RLDL?\n", 0, true, 7), DL_SEND);                // and it recovers on the next line
    CHECK_EQ(feed_str(&h, "RLDL!0000000\n", 0, true, 0), DL_NONE);         // short code
    // rnd 0 still gives a non-zero code
    dl_hs_init(&h);
    CHECK_EQ(feed_str(&h, "RLDL?\n", 0, true, 0), DL_SEND);
    CHECK(strcmp(h.out, "RLDL:00000001\n") == 0);
}

static void test_random_bytes_never_fire(void)
{
    dl_hs_t h; dl_hs_init(&h);
    uint32_t x = 12345; int fired = 0;
    for (int i = 0; i < 3000000; i++) {
        x = x * 1664525u + 1013904223u;
        if (dl_hs_feed(&h, (uint8_t)(x >> 24), (uint32_t)i, true, x) == DL_GO) { fired++; }
    }
    CHECK_EQ(fired, 0);
}

int main(void)
{
    RUN(test_happy_path);
    RUN(test_stays_quiet_when_not_allowed);
    RUN(test_wrong_code_late_and_replay);
    RUN(test_malformed_lines);
    RUN(test_random_bytes_never_fire);
    TEST_MAIN_END();
}

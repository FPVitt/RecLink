// The four battery LEDs: boot animation, level from the flight controller's reading, hysteresis.
#include "test.h"
#include "batbar.h"

static void test_boot_animation(void)
{
    CHECK_EQ(batbar_boot_mask(0), 0x1);
    CHECK_EQ(batbar_boot_mask(99), 0x1);
    CHECK_EQ(batbar_boot_mask(100), 0x3);
    CHECK_EQ(batbar_boot_mask(300), 0xF);
    CHECK_EQ(batbar_boot_mask(700), 0x8);
    // it ends dark and then reports "over"
    uint32_t t = 0; uint8_t last = 0, m;
    while ((m = batbar_boot_mask(t)) != 0xFF) { last = m; t += BATBAR_STEP_MS; }
    CHECK_EQ(last, 0x0);
    CHECK_EQ(t, 17 * BATBAR_STEP_MS);
    CHECK_EQ(batbar_boot_mask(100000), 0xFF);
}

static void test_cells_from_voltage(void)
{
    CHECK_EQ(batbar_cells_from_mv(6599), 1);
    CHECK_EQ(batbar_cells_from_mv(6600), 2);
    CHECK_EQ(batbar_cells_from_mv(8400), 2);
    CHECK_EQ(batbar_cells_from_mv(12600), 3);
    CHECK_EQ(batbar_cells_from_mv(16800), 4);
    CHECK_EQ(batbar_cells_from_mv(21000), 5);
    CHECK_EQ(batbar_cells_from_mv(25200), 6);
    CHECK_EQ(batbar_cells_from_mv(40000), 8);
}

static void test_pack_cells_are_latched(void)
{
    batbar_pack_t p = { 0, 0 };
    for (int i = 0; i < BATBAR_SETTLE - 1; i++) { CHECK_EQ(batbar_pack_step(&p, 25000), 0); }
    CHECK_EQ(batbar_pack_step(&p, 25000), 6);
    CHECK_EQ(batbar_pack_step(&p, 19800), 6);      // a discharged 6S stays 6S, not 5S
    CHECK_EQ(batbar_pack_step(&p, 300), 0);        // unplugged
    for (int i = 0; i < BATBAR_SETTLE - 1; i++) { CHECK_EQ(batbar_pack_step(&p, 16400), 0); }
    CHECK_EQ(batbar_pack_step(&p, 16400), 4);
    // USB power only never counts as a battery
    batbar_pack_t q = { 0, 0 };
    for (int i = 0; i < 300; i++) { CHECK_EQ(batbar_pack_step(&q, BATBAR_PRESENT_MV - 1), 0); }
}

static void test_level_by_cell_voltage(void)
{
    // 4S pack: per cell above 3.75 / 3.84 / 3.95 / 4.05 V
    CHECK_EQ(batbar_level(4, 16800, BATBAR_NO_LEVEL), 4);
    CHECK_EQ(batbar_level(4, 16204, BATBAR_NO_LEVEL), 4);
    CHECK_EQ(batbar_level(4, 16200, BATBAR_NO_LEVEL), 3);    // 4.050 V: not above
    CHECK_EQ(batbar_level(4, 15800, BATBAR_NO_LEVEL), 2);
    CHECK_EQ(batbar_level(4, 15360, BATBAR_NO_LEVEL), 1);
    CHECK_EQ(batbar_level(4, 15000, BATBAR_NO_LEVEL), 0);
    CHECK_EQ(batbar_level(6, 25200, BATBAR_NO_LEVEL), 4);
    CHECK_EQ(batbar_level(0, 16800, BATBAR_NO_LEVEL), 0);
}

static void test_hysteresis(void)
{
    CHECK_EQ(batbar_level(1, 4051, 3), 3);          // needs 4.076 V to go up
    CHECK_EQ(batbar_level(1, 4076, 3), 4);
    CHECK_EQ(batbar_level(1, 4030, 4), 4);          // stays until below 4.026 V
    CHECK_EQ(batbar_level(1, 4025, 4), 3);
    CHECK_EQ(batbar_level(1, 3500, 4), 0);          // a big sag walks all the way down
    CHECK_EQ(batbar_level(1, 3900, 0), 2);          // and back up
    CHECK_EQ(batbar_level(1, 3000, 9), 0);          // a stray previous value is clamped
}

static void test_mask(void)
{
    CHECK_EQ(batbar_mask(1, 0), 0x1);
    CHECK_EQ(batbar_mask(2, 0), 0x3);
    CHECK_EQ(batbar_mask(3, 0), 0x7);
    CHECK_EQ(batbar_mask(4, 500), 0xF);
    CHECK_EQ(batbar_mask(0, 0), 0x1);               // nearly empty: BAT1 blinks
    CHECK_EQ(batbar_mask(0, 500), 0x0);
    CHECK_EQ(batbar_mask(0, 1000), 0x1);
}

int main(void)
{
    RUN(test_boot_animation);
    RUN(test_cells_from_voltage);
    RUN(test_pack_cells_are_latched);
    RUN(test_level_by_cell_voltage);
    RUN(test_hysteresis);
    RUN(test_mask);
    TEST_MAIN_END();
}

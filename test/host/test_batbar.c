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

static void test_level_by_cell_voltage(void)
{
    // 4S: 16.80 V full, 14.80 V = 3.70 V per cell, 12.00 V = 3.00 V per cell
    CHECK_EQ(batbar_level(4, 1680, BATBAR_NO_LEVEL), 4);
    CHECK_EQ(batbar_level(4, 1580, BATBAR_NO_LEVEL), 4);    // 3.95 V per cell: the 4th LED lights
    CHECK_EQ(batbar_level(4, 1576, BATBAR_NO_LEVEL), 3);
    CHECK_EQ(batbar_level(4, 1480, BATBAR_NO_LEVEL), 2);
    CHECK_EQ(batbar_level(4, 1400, BATBAR_NO_LEVEL), 1);
    CHECK_EQ(batbar_level(4, 1396, BATBAR_NO_LEVEL), 0);
    CHECK_EQ(batbar_level(6, 2520, BATBAR_NO_LEVEL), 4);    // 6S full
    CHECK_EQ(batbar_level(6, 2220, BATBAR_NO_LEVEL), 2);    // 3.70 V per cell
    CHECK_EQ(batbar_level(0, 1680, BATBAR_NO_LEVEL), 0);    // no cells counted: nothing to show
    CHECK_EQ(batbar_level(0, 0, 3), 0);
}

static void test_hysteresis(void)
{
    // standing at 3 LEDs (3.80 V per cell on a 4S pack is 15.20 V)
    CHECK_EQ(batbar_level(4, 1520, 3), 3);
    CHECK_EQ(batbar_level(4, 1580, 3), 3);          // 3.95 V: not yet 3.975 V
    CHECK_EQ(batbar_level(4, 1592, 3), 4);          // 3.98 V: up
    CHECK_EQ(batbar_level(4, 1592, 4), 4);
    CHECK_EQ(batbar_level(4, 1580, 4), 4);          // 3.95 V: stays until below 3.925 V
    CHECK_EQ(batbar_level(4, 1568, 4), 3);          // 3.92 V: down
    // a sagging pack walks down one threshold at a time, a recovering one back up
    CHECK_EQ(batbar_level(4, 1400, 4), 1);
    CHECK_EQ(batbar_level(4, 1480, 1), 2);
    CHECK_EQ(batbar_level(4, 1000, 9), 0);          // a stray previous value is clamped
}

static void test_critical_and_mask(void)
{
    CHECK(!batbar_critical(4, 1320));               // 3.30 V per cell exactly: not yet
    CHECK(batbar_critical(4, 1316));
    CHECK(!batbar_critical(0, 0));                  // no battery is not a critical battery
    CHECK_EQ(batbar_mask(0, false, 0), 0x0);
    CHECK_EQ(batbar_mask(1, false, 0), 0x1);
    CHECK_EQ(batbar_mask(2, false, 0), 0x3);
    CHECK_EQ(batbar_mask(3, false, 0), 0x7);
    CHECK_EQ(batbar_mask(4, false, 0), 0xF);
    CHECK_EQ(batbar_mask(2, true, 0), 0x1);         // critical: BAT1 blinks 500 ms on, 500 ms off
    CHECK_EQ(batbar_mask(2, true, 500), 0x0);
    CHECK_EQ(batbar_mask(2, true, 1000), 0x1);
}

int main(void)
{
    RUN(test_boot_animation);
    RUN(test_level_by_cell_voltage);
    RUN(test_hysteresis);
    RUN(test_critical_and_mask);
    TEST_MAIN_END();
}

// app_main.c -- init order, task creation, event wiring (spec 3.6).
#include <string.h>

#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "applog.h"
#include "monoclock.h"
#include "platform.h"
#include "cfg.h"
#include "msp.h"
#include "fc_state.h"
#include "camera.h"
#include "ble_central.h"
#include "camera_gopro.h"
#include "camera_dji.h"
#include "control.h"
#include "osd.h"
#include "portal.h"
#include "rid.h"

static const char *TAG = "app";

void housekeeping_start(void);

void app_main(void)
{
    applog_init();
    ESP_LOGI(TAG, "RecLink starting");

    platform_init();                       // samples boot button, RTC counters, LED
    led_request(LED_BOOT);                 // solid = booting (spec 3.6 step 2)

    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_netif_init());

    // --- step 1: NVS + cfg + bond reconcile ---------------------------
    bool cfg_reset = false, erase_orphan = false;
    ESP_ERROR_CHECK(cfg_init(&cfg_reset, &erase_orphan));
    if (cfg_reset) { bridge_flag_set(FLAG_CFG_RESET); }
    cfg_stats_load(NULL);

    if (rtcnv_wdt_recovered_unacked()) { bridge_flag_set(FLAG_WDT_RECOVERED); led_request(LED_FAULT); }

    // Remote ID receiver (spec 8.8): its RAM (task stack, message buffers, table) is allocated
    // here, once, before steady state -- and ONLY if it is enabled in the stored config. Disabled
    // at boot: nothing is reserved; switching it on later takes effect at the next reboot.
    rid_boot_init(cfg_rid_any_enabled());

    // --- BLE host up, then reconcile cfg vs bond store ---------------
    ble_central_init();
    ble_central_set_tx_power(cfg_get()->ble_tx_power);
    vTaskDelay(pdMS_TO_TICKS(100));         // let the host sync
    camera_register(gopro_driver());
    camera_register(dji_nano_driver());   // before dji_driver(): its matcher accepts any "Osmo" advert
    camera_register(dji_driver());
    if (cam_reconcile_bonds(erase_orphan)) { bridge_flag_set(FLAG_REPAIR_NEEDED); }

    // --- step 3-6: msp_task, then camera + control + osd + housekeeping --
    // No boot-time wait for the FC link here any more: cam_task's BLE scan
    // and osd_task's rendering don't depend on MSP at all (independent
    // resources per spec 1.2 -- one owner each, no cross-blocking), so
    // starting them immediately rather than behind an up-to-2s MSP wait
    // directly shortens how long OSD content (almost all of it camera
    // -sourced by default) takes to show up. FLAG_FC_OFFLINE and
    // FLAG_OSD_UNSUPPORTED are both judged continuously by housekeeping off
    // live fc_state (see housekeeping.c) -- not a boot-time snapshot -- so
    // nothing here needs to wait for a result to act on.
    msp_start();
    cam_start();
    ctrl_start();
    osd_start();
    housekeeping_start();

    // --- step 7: portal ------------------------------------------------
    // Deliberately NOT started here. At this point the arm state is unknown
    // (fc.armed is just its zero default), so starting the AP now would put Wi-Fi
    // on the air for a few hundred ms after an in-flight reboot -- spec 13.3
    // forbids it. housekeeping opens the portal once the arm state is KNOWN
    // (fc.armed_valid) and disarmed, or on the bench case with no FC. Force-open
    // via the button is runtime-only too (BTN_LONG -> portal_supervise), since
    // GPIO9 can't be sampled safely at boot -- see platform.h.

    // init got this far cleanly -> tell the bootloader this image is good, so an
    // OTA-installed build isn't rolled back on the next reboot.
    portal_ota_mark_valid();

    ESP_LOGI(TAG, "init complete (%lu ms)", (unsigned long)now_ms());
}

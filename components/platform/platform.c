#include "platform.h"

#include "esp_log.h"
#include "driver/gpio.h"
#include "sdkconfig.h"
#include "esp_system.h"
#include "soc/rtc_cntl_reg.h"
#include "led_internal.h"

static const char *TAG = "platform";

#if CONFIG_BRIDGE_USB_SWITCH_GPIO >= 0
#if CONFIG_BRIDGE_USB_SWITCH_GPIO == CONFIG_BRIDGE_LED_GPIO_NUM || \
    CONFIG_BRIDGE_USB_SWITCH_GPIO == CONFIG_BRIDGE_LED2_GPIO_NUM
#error "An LED cannot use the USB switch pin: blinking it disconnects the computer"
#endif
// This pin switches a shared USB port away from the computer when high. Hold it low for good.
static void usb_switch_hold(void)
{
    gpio_set_level(CONFIG_BRIDGE_USB_SWITCH_GPIO, 0);     // latched before the output is enabled
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << CONFIG_BRIDGE_USB_SWITCH_GPIO,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&io);
}
#endif

void platform_reboot_to_download(void)
{
#if CONFIG_BRIDGE_DOWNLOAD_COMMAND
    // The ROM looks at this RTC bit after a software reset and then waits for esptool on UART0.
    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    esp_restart();
#endif
}

void platform_init(void)
{
#if CONFIG_BRIDGE_USB_SWITCH_GPIO >= 0
    usb_switch_hold();
#endif
    rtcnv_boot_update();
    led_hw_init();
    batbar_hw_init();
    vbat_hw_init();
    button_hw_init();
    crash_stats_t s = rtcnv_get();
    ESP_LOGI(TAG, "boot #%lu reset=%lu wdt_recov=%lu brownout_recov=%lu",
             (unsigned long)s.boot_count, (unsigned long)s.last_reset_reason,
             (unsigned long)s.wdt_recoveries, (unsigned long)s.brownout_recoveries);
}

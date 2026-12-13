// vbat.c -- the flight battery as seen by the board's own divider on an ADC pin (SpeedyBee F7 V3, F405 Mini:
// GPIO10 = ADC1 channel 9, divider 11:1, both as the original firmware uses them). Read only.
#include "platform.h"
#include "sdkconfig.h"

#if CONFIG_BRIDGE_VBAT_ADC_GPIO >= 0
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"

static const char *TAG = "vbat";
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t         s_cali;
static adc_channel_t             s_ch;
static bool                      s_ok;

void vbat_hw_init(void)
{
    adc_unit_t unit;
    if (adc_oneshot_io_to_channel(CONFIG_BRIDGE_VBAT_ADC_GPIO, &unit, &s_ch) != ESP_OK ||
        unit != ADC_UNIT_1) {                                    // ADC2 is not usable with Wi-Fi on
        ESP_LOGE(TAG, "GPIO%d is not an ADC1 pin", CONFIG_BRIDGE_VBAT_ADC_GPIO);
        return;
    }
    adc_oneshot_unit_init_cfg_t ucfg = { .unit_id = ADC_UNIT_1 };
    adc_oneshot_chan_cfg_t ccfg = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12 };
    adc_cali_curve_fitting_config_t cal = { .unit_id = ADC_UNIT_1, .chan = s_ch,
                                            .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12 };
    s_ok = adc_oneshot_new_unit(&ucfg, &s_adc) == ESP_OK &&
           adc_oneshot_config_channel(s_adc, s_ch, &ccfg) == ESP_OK &&
           adc_cali_create_scheme_curve_fitting(&cal, &s_cali) == ESP_OK;
    if (!s_ok) { ESP_LOGE(TAG, "ADC setup failed: using the flight controller's reading"); }
}

bool vbat_hw_present(void) { return s_ok; }

uint32_t vbat_read_mv(void)
{
    if (!s_ok) { return 0; }
    int sum = 0, lo = 4095, hi = 0;
    for (int i = 0; i < 16; i++) {                               // mean of 16 without the extremes
        int raw = 0;
        if (adc_oneshot_read(s_adc, s_ch, &raw) != ESP_OK) { return 0; }
        sum += raw;
        if (raw < lo) { lo = raw; }
        if (raw > hi) { hi = raw; }
    }
    int pin_mv = 0;
    if (adc_cali_raw_to_voltage(s_cali, (sum - lo - hi + 7) / 14, &pin_mv) != ESP_OK) { return 0; }
    return (uint32_t)pin_mv * CONFIG_BRIDGE_VBAT_DIVIDER_X10 / 10u;
}
#else
void     vbat_hw_init(void)    {}
bool     vbat_hw_present(void) { return false; }
uint32_t vbat_read_mv(void)    { return 0; }
#endif

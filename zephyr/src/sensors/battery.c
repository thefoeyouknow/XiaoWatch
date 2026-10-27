#include <zephyr/kernel.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/logging/log.h>
#include "battery.h"

LOG_MODULE_REGISTER(battery, LOG_LEVEL_INF);

static const struct adc_dt_spec batt_channel = ADC_DT_SPEC_GET(DT_PATH(zephyr_user));
static int16_t sample_buffer[1];

/* XIAO nRF52840 BQ25101 CHG status: P0.17, open-drain, LOW while charging */
#define CHG_PIN 17
static const struct device *const gpio0_dev = DEVICE_DT_GET(DT_NODELABEL(gpio0));

bool battery_is_charging(void) {
    if (!device_is_ready(gpio0_dev)) return false;
    return gpio_pin_get_raw(gpio0_dev, CHG_PIN) == 0;
}

int battery_init(void) {
    if (device_is_ready(gpio0_dev)) {
        gpio_pin_configure(gpio0_dev, CHG_PIN, GPIO_INPUT | GPIO_PULL_UP);
    }
    if (!adc_is_ready_dt(&batt_channel)) {
        LOG_ERR("ADC device not ready");
        return -ENODEV;
    }
    int ret = adc_channel_setup_dt(&batt_channel);
    if (ret != 0) {
        LOG_ERR("Failed to setup ADC channel (err %d)", ret);
        return ret;
    }
    LOG_INF("Battery ADC initialized successfully via Devicetree");
    return 0;
}

int battery_read(uint16_t *voltage_mv, uint8_t *soc_pct) {
    if (!adc_is_ready_dt(&batt_channel)) {
        return -ENODEV;
    }

    struct adc_sequence sequence = {
        .buffer = sample_buffer,
        .buffer_size = sizeof(sample_buffer),
    };

    int ret = adc_sequence_init_dt(&batt_channel, &sequence);
    if (ret != 0) {
        return ret;
    }

    ret = adc_read_dt(&batt_channel, &sequence);
    if (ret != 0) {
        LOG_ERR("ADC read error (%d)", ret);
        return ret;
    }

    int32_t val_mv = (int32_t)sample_buffer[0];
    ret = adc_raw_to_millivolts_dt(&batt_channel, &val_mv);
    if (ret != 0) {
        LOG_ERR("ADC raw to mV conversion error (%d)", ret);
        return ret;
    }

    /* Xiao Round display voltage divider uses 100k / 100k -> multiply by 2 */
    int32_t batt_mv = val_mv * 2;
    if (batt_mv < 0) batt_mv = 0;

    *voltage_mv = (uint16_t)batt_mv;

    /* Calculate LiPo State of Charge (SoC) % */
    if (batt_mv >= 4200) {
        *soc_pct = 100;
    } else if (batt_mv <= 3300) {
        *soc_pct = 0;
    } else {
        *soc_pct = (uint8_t)(((batt_mv - 3300) * 100) / 900);
    }

    return 0;
}

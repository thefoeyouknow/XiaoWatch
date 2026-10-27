#include <zephyr/kernel.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/logging/log.h>
#include "battery.h"

LOG_MODULE_REGISTER(battery, LOG_LEVEL_INF);

#define ADC_NODE DT_NODELABEL(adc)

static const struct device *adc_dev = DEVICE_DT_GET(ADC_NODE);

#define ADC_RESOLUTION      12
#define ADC_GAIN            ADC_GAIN_1_6
#define ADC_REFERENCE       ADC_REF_INTERNAL
#define ADC_ACQUISITION_TIME ADC_ACQ_TIME_DEFAULT
#define ADC_CHANNEL_ID      0

static struct adc_channel_cfg channel_cfg = {
    .gain = ADC_GAIN,
    .reference = ADC_REFERENCE,
    .acquisition_time = ADC_ACQUISITION_TIME,
    .channel_id = ADC_CHANNEL_ID,
    .differential = 0
};

static int16_t sample_buffer[1];

int battery_init(void) {
    if (!device_is_ready(adc_dev)) {
        LOG_ERR("ADC device not ready");
        return -ENODEV;
    }
    int ret = adc_channel_setup(adc_dev, &channel_cfg);
    if (ret != 0) {
        LOG_ERR("Failed to setup ADC channel (err %d)", ret);
        return ret;
    }
    LOG_INF("Battery ADC initialized on AIN0");
    return 0;
}

int battery_read(uint16_t *voltage_mv, uint8_t *soc_pct) {
    if (!device_is_ready(adc_dev)) {
        return -ENODEV;
    }

    struct adc_sequence sequence = {
        .channels = BIT(ADC_CHANNEL_ID),
        .buffer = sample_buffer,
        .buffer_size = sizeof(sample_buffer),
        .resolution = ADC_RESOLUTION,
    };

    int ret = adc_read(adc_dev, &sequence);
    if (ret != 0) {
        LOG_ERR("ADC read error (%d)", ret);
        return ret;
    }

    int32_t val_mv = sample_buffer[0];
    /* Internal reference is 600mV, gain is 1/6 -> full scale is 3600mV */
    /* 12-bit ADC -> 4096 counts */
    int32_t pin_mv = (val_mv * 3600) / 4096;

    /* Xiao Round display voltage divider uses 100k / 100k -> multiply by 2 */
    int32_t batt_mv = pin_mv * 2;
    if (batt_mv < 0) batt_mv = 0;

    *voltage_mv = (uint16_t)batt_mv;

    /* Calculate LiPo State of Charge (SoC) % */
    if (batt_mv >= 4200) {
        *soc_pct = 100;
    } else if (batt_mv <= 3300) {
        *soc_pct = 0;
    } else {
        /* Approximate linear percentage between 3.3V and 4.2V (900mV window) */
        *soc_pct = (uint8_t)(((batt_mv - 3300) * 100) / 900);
    }

    return 0;
}

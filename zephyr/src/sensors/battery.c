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

/*
 * 21-point resting 1S LiPo (3.7V LiCoO2 pouch cell) OCV-to-SoC lookup table
 * at exact 5% SoC intervals (0%, 5%, 10%, ..., 95%, 100%).
 * Calibrated for low-current (~0.01C-0.05C) resting wearable discharge.
 */
static const uint16_t lipo_ocv_mv[21] = {
    3270, /*   0% */
    3610, /*   5% */
    3690, /*  10% */
    3710, /*  15% */
    3730, /*  20% */
    3750, /*  25% */
    3770, /*  30% */
    3790, /*  35% */
    3800, /*  40% */
    3820, /*  45% */
    3840, /*  50% */
    3850, /*  55% */
    3870, /*  60% */
    3910, /*  65% */
    3950, /*  70% */
    3980, /*  75% */
    4020, /*  80% */
    4080, /*  85% */
    4110, /*  90% */
    4150, /*  95% */
    4200, /* 100% */
};

uint16_t battery_mv_to_soc_x10(uint16_t batt_mv) {
    if (batt_mv >= lipo_ocv_mv[20]) {
        return 1000U;
    }
    if (batt_mv <= lipo_ocv_mv[0]) {
        return 0U;
    }

    for (uint8_t i = 0U; i < 20U; i++) {
        uint16_t lo = lipo_ocv_mv[i];
        uint16_t hi = lipo_ocv_mv[i + 1U];
        if (batt_mv <= hi) {
            uint32_t span = (uint32_t)(hi - lo);
            uint32_t frac = (span > 0U) ? (((uint32_t)(batt_mv - lo) * 50U) / span) : 0U;
            return (uint16_t)((uint32_t)i * 50U + frac);
        }
    }
    return 1000U;
}

static uint16_t g_ema_mv = 0U;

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

    /* Take 5 quick SAADC samples and pick median to reject transient BLE/SPI load sag */
    uint16_t samples[5];
    uint8_t valid_n = 0U;
    for (uint8_t i = 0U; i < 5U; i++) {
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
        int32_t mv = val_mv * 2;
        if (mv < 2500 || mv > 4350) {
            continue;
        }
        samples[valid_n++] = (uint16_t)mv;
        if (i < 4U) {
            k_msleep(1);
        }
    }
    if (valid_n == 0U) {
        return -EIO;
    }

    /* Simple insertion sort for 5-sample median */
    for (uint8_t i = 1U; i < valid_n; i++) {
        uint16_t key = samples[i];
        int8_t j = (int8_t)i - 1;
        while (j >= 0 && samples[j] > key) {
            samples[j + 1] = samples[j];
            j--;
        }
        samples[j + 1] = key;
    }
    uint16_t med_mv = samples[valid_n / 2U];

    /* Gentle 1/4 EMA on small fluctuations; snap immediately on USB plug/unplug (>=120 mV jump) */
    if (g_ema_mv == 0U ||
        (med_mv > g_ema_mv ? (med_mv - g_ema_mv) : (g_ema_mv - med_mv)) >= 120U) {
        g_ema_mv = med_mv;
    } else {
        g_ema_mv = (uint16_t)(((uint32_t)g_ema_mv * 3U + (uint32_t)med_mv + 2U) / 4U);
    }

    *voltage_mv = g_ema_mv;

    /* Piecewise-linear 21-point (5% SoC) resting LiPo OCV curve */
    uint16_t soc_x10 = battery_mv_to_soc_x10(g_ema_mv);
    *soc_pct = (uint8_t)((soc_x10 + 5U) / 10U);

    return 0;
}

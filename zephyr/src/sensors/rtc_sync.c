/*
 * rtc_sync.c - Hardware PCF8563 RTC driver wrapper via direct I2C1 (0x51)
 *
 * Uses direct BCD register access (0x02..0x08) to avoid Zephyr 3.7's upstream
 * rtc_pcf8563.c bug where 0-based tm_mon was written directly to the 1-based
 * PCF8563 month register (causing 30-day months like Nov to roll to Nov 31).
 */
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/sys/util.h>
#include <zephyr/logging/log.h>
#include "rtc_sync.h"

LOG_MODULE_REGISTER(rtc_sync, LOG_LEVEL_INF);

#define PCF8563_ADDR            0x51U
#define PCF8563_REG_VL_SECONDS  0x02U
#define PCF8563_REG_CLKOUT      0x0DU
#define PCF8563_REG_TIMER_CTL   0x0EU

static const struct device *const i2c1_dev = DEVICE_DT_GET(DT_NODELABEL(i2c1));
static bool rtc_hw_ok = false;
static bool rtc_time_trusted = false;

static int write_rtc_regs(const struct tm *time_in);

/* Sakamoto's algorithm: day of week (0 = Sunday .. 6 = Saturday) for Gregorian dates */
static int calc_wday(int y, int m_1_12, int d) {
    static const int t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m_1_12 < 1 || m_1_12 > 12) return 0;
    if (m_1_12 < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m_1_12 - 1] + d) % 7;
}

static uint8_t to_bcd(int v) {
    if (v < 0) v = 0;
    if (v > 99) v = 99;
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

static int from_bcd(uint8_t b) {
    return ((int)(b >> 4) * 10) + (int)(b & 0x0FU);
}

int rtc_sync_init(void) {
    if (!device_is_ready(i2c1_dev)) {
        LOG_WRN("I2C1 not ready for PCF8563, using uptime fallback");
        return 0;
    }

    /* Disable PCF8563 default 32.768 kHz CLKOUT (0x0D) and countdown timer (0x0E) */
    (void)i2c_reg_write_byte(i2c1_dev, PCF8563_ADDR, PCF8563_REG_CLKOUT, 0x00U);
    (void)i2c_reg_write_byte(i2c1_dev, PCF8563_ADDR, PCF8563_REG_TIMER_CTL, 0x00U);

    uint8_t reg = PCF8563_REG_VL_SECONDS;
    uint8_t raw[7];
    int ret = i2c_write_read(i2c1_dev, PCF8563_ADDR, &reg, 1, raw, sizeof(raw));
    if (ret != 0) {
        LOG_WRN("PCF8563 not responding on I2C1 (%d)", ret);
        return 0;
    }

    rtc_hw_ok = true;
    LOG_INF("Hardware PCF8563 RTC ready (direct 1-based month BCD)");

    bool vl_lost = (raw[0] & 0x80U) != 0U;
    int mon_hw = from_bcd(raw[5] & 0x1FU);
    int day_hw = from_bcd(raw[3] & 0x3FU);
    if (vl_lost || mon_hw < 1 || mon_hw > 12 || day_hw < 1 || day_hw > 31) {
        LOG_WRN("PCF8563 integrity/date invalid (vl=%d, m=%d, d=%d) -> seeding untrusted default",
                vl_lost ? 1 : 0, mon_hw, day_hw);
        rtc_time_trusted = false;
        struct tm def_tm = {
            .tm_sec = 0,
            .tm_min = 0,
            .tm_hour = 12,
            .tm_mday = 1,
            .tm_mon = 11,  /* Dec */
            .tm_year = 126, /* 2026 */
        };
        (void)write_rtc_regs(&def_tm);
    } else {
        rtc_time_trusted = true;
    }

    return 0;
}

bool rtc_sync_is_time_trusted(void) {
    return rtc_time_trusted;
}

int rtc_sync_get_time(struct tm *time_out) {
    if (!time_out) return -EINVAL;

    if (rtc_hw_ok && device_is_ready(i2c1_dev)) {
        uint8_t reg = PCF8563_REG_VL_SECONDS;
        uint8_t raw[7];
        if (i2c_write_read(i2c1_dev, PCF8563_ADDR, &reg, 1, raw, sizeof(raw)) == 0) {
            int sec = from_bcd(raw[0] & 0x7FU);
            int min = from_bcd(raw[1] & 0x7FU);
            int hr  = from_bcd(raw[2] & 0x3FU);
            int day = from_bcd(raw[3] & 0x3FU);
            int mon_1_12 = from_bcd(raw[5] & 0x1FU);
            int yr_2d = from_bcd(raw[6]);

            if (mon_1_12 >= 1 && mon_1_12 <= 12 && day >= 1 && day <= 31 &&
                hr <= 23 && min <= 59 && sec <= 59) {
                time_out->tm_sec  = sec;
                time_out->tm_min  = min;
                time_out->tm_hour = hr;
                time_out->tm_mday = day;
                time_out->tm_mon  = mon_1_12 - 1;       /* 0..11 */
                time_out->tm_year = 100 + yr_2d;        /* 2000..2099 */
                time_out->tm_wday = calc_wday(2000 + yr_2d, mon_1_12, day);
                return 0;
            }
        }
    }

    /* Fallback: use Zephyr uptime */
    int64_t uptime_sec = k_uptime_get() / 1000;
    time_out->tm_hour = (int)((uptime_sec / 3600) % 24);
    time_out->tm_min  = (int)((uptime_sec / 60) % 60);
    time_out->tm_sec  = (int)(uptime_sec % 60);
    time_out->tm_mday = 1;
    time_out->tm_mon  = 0;
    time_out->tm_year = 126;
    time_out->tm_wday = 4;
    return 0;
}

static int write_rtc_regs(const struct tm *time_in) {
    if (!time_in) return -EINVAL;

    if (rtc_hw_ok && device_is_ready(i2c1_dev)) {
        int mon_1_12 = time_in->tm_mon + 1;
        int yr_2d = time_in->tm_year - 100;
        if (mon_1_12 < 1 || mon_1_12 > 12 || time_in->tm_mday < 1 || time_in->tm_mday > 31) {
            return -EINVAL;
        }
        if (yr_2d < 0) yr_2d = 0;
        if (yr_2d > 99) yr_2d = 99;
        int wday = calc_wday(2000 + yr_2d, mon_1_12, time_in->tm_mday);

        uint8_t tx[8];
        tx[0] = PCF8563_REG_VL_SECONDS;
        tx[1] = to_bcd(time_in->tm_sec) & 0x7FU; /* Clear VL integrity bit */
        tx[2] = to_bcd(time_in->tm_min);
        tx[3] = to_bcd(time_in->tm_hour);
        tx[4] = to_bcd(time_in->tm_mday);
        tx[5] = (uint8_t)(wday & 0x07);
        tx[6] = to_bcd(mon_1_12);                /* Hardware expects 1..12! */
        tx[7] = to_bcd(yr_2d);                   /* Hardware expects 00..99! */

        return i2c_write(i2c1_dev, tx, sizeof(tx), PCF8563_ADDR);
    }
    return 0;
}

int rtc_sync_set_time(const struct tm *time_in) {
    int ret = write_rtc_regs(time_in);
    if (ret == 0) {
        rtc_time_trusted = true;
    }
    return ret;
}

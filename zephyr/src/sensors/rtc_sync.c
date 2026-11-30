#include <zephyr/kernel.h>
#include <zephyr/drivers/rtc.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/logging/log.h>
#include "rtc_sync.h"

LOG_MODULE_REGISTER(rtc_sync, LOG_LEVEL_INF);

#define RTC_NODE DT_NODELABEL(pcf8563)

#if DT_NODE_EXISTS(RTC_NODE)
static const struct device *rtc_dev = DEVICE_DT_GET(RTC_NODE);
#else
static const struct device *rtc_dev = NULL;
#endif

int rtc_sync_init(void) {
    if (rtc_dev && device_is_ready(rtc_dev)) {
        const struct device *i2c1_dev = DEVICE_DT_GET(DT_NODELABEL(i2c1));
        if (device_is_ready(i2c1_dev)) {
            /* Disable PCF8563 default 32.768 kHz CLKOUT (0x0D) and countdown timer (0x0E) */
            (void)i2c_reg_write_byte(i2c1_dev, 0x51, 0x0D, 0x00);
            (void)i2c_reg_write_byte(i2c1_dev, 0x51, 0x0E, 0x00);
        }

        LOG_INF("Hardware PCF8563 RTC ready");
        struct rtc_time rtc_tm;
        int ret = rtc_get_time(rtc_dev, &rtc_tm);
        if (ret != 0) {
            LOG_WRN("PCF8563 clock integrity lost (first boot), initializing default time...");
            struct rtc_time default_tm = {
                .tm_sec = 0,
                .tm_min = 0,
                .tm_hour = 12,
                .tm_mday = 1,
                .tm_mon = 0,
                .tm_year = 126, /* 2026 */
            };
            rtc_set_time(rtc_dev, &default_tm);
        }
        return 0;
    }
    LOG_WRN("PCF8563 RTC not available, using system timer");
    return 0;
}

int rtc_sync_get_time(struct tm *time_out) {
    if (!time_out) return -EINVAL;

    if (rtc_dev && device_is_ready(rtc_dev)) {
        struct rtc_time rtc_tm;
        int ret = rtc_get_time(rtc_dev, &rtc_tm);
        if (ret == 0) {
            time_out->tm_sec = rtc_tm.tm_sec;
            time_out->tm_min = rtc_tm.tm_min;
            time_out->tm_hour = rtc_tm.tm_hour;
            time_out->tm_mday = rtc_tm.tm_mday;
            time_out->tm_mon = rtc_tm.tm_mon;
            time_out->tm_year = rtc_tm.tm_year;
            return 0;
        }
    }

    /* Fallback: use Zephyr uptime */
    int64_t uptime_sec = k_uptime_get() / 1000;
    time_out->tm_hour = (uptime_sec / 3600) % 24;
    time_out->tm_min = (uptime_sec / 60) % 60;
    time_out->tm_sec = uptime_sec % 60;
    time_out->tm_mday = 1;
    time_out->tm_mon = 0;
    time_out->tm_year = 126; /* 2026 */
    return 0;
}

int rtc_sync_set_time(const struct tm *time_in) {
    if (!time_in) return -EINVAL;

    if (rtc_dev && device_is_ready(rtc_dev)) {
        struct rtc_time rtc_tm = {
            .tm_sec = time_in->tm_sec,
            .tm_min = time_in->tm_min,
            .tm_hour = time_in->tm_hour,
            .tm_mday = time_in->tm_mday,
            .tm_mon = time_in->tm_mon,
            .tm_year = time_in->tm_year,
        };
        return rtc_set_time(rtc_dev, &rtc_tm);
    }
    return 0;
}

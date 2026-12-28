/*
 * power_track.h - Uptime Since Last Charge & 5-Day Rolling SoC Discharge Rate Tracker
 *
 * Maintains a 120-hour (5-day) rolling table of rested on-battery time vs. 0.1% LiPo OCV
 * SoC drop in RAM + NVS ("xw/batt"), immune to brief USB flashes, load sag, and post-charge
 * surface-charge bounce, to project remaining runtime in D-HH:MM format.
 */
#ifndef POWER_TRACK_H
#define POWER_TRACK_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define POWER_RING_HOURS        120U /* 5 days x 24 hours */
#define POWER_SPARK_BINS        60U  /* 60 x 2-hour display bins covering 5 days */

#define XW_POWER_MAGIC          0x58574254UL /* "XWBT" */
#define XW_POWER_VER            1U

/* Seeded fallback from verified 59.1h battery soak (0.78%/hr) used until >= 2h live data exist */
#define POWER_BASELINE_RATE_X100 78U

typedef struct __packed {
    uint8_t on_batt_min;   /* Rested on-battery minutes in this hour (0..60) */
    uint8_t end_soc_pct;   /* Resting SoC % at end of hour (0..100, 0xFF = empty) */
    int16_t drop_x10;      /* SoC drop in 0.1% units during on-battery time */
} power_hr_bucket_t;

typedef struct __packed {
    uint32_t magic;
    uint8_t  version;
    uint8_t  head;                /* Most recent hour slot index (0..119) */
    uint16_t last_charge_soc_x10; /* SoC x10 at last full charge unplug */
    uint16_t rested_soc_x10;      /* Last rested SoC x10 */
    uint16_t reserved;
    int64_t  last_charge_epoch;   /* Local RTC epoch seconds of last full charge */
    int64_t  cur_hour_idx;        /* floor(epoch / 3600) of ring[head] */
    power_hr_bucket_t ring[POWER_RING_HOURS]; /* 480 B */
} power_nvs_blob_t; /* 508 bytes total */

typedef struct {
    uint32_t uptime_min;          /* Minutes since last qualifying charge (0 if unset) */
    uint32_t rem_min;             /* Projected remaining runtime in minutes */
    uint32_t valid_batt_min;      /* Total valid on-battery minutes in 5-day ring (0..7200) */
    uint16_t avg_rate_x100;       /* Rolling average drain rate in 0.01%/hr (e.g. 78 = 0.78%/hr) */
    uint16_t soc_x10;             /* Rested SoC in 0.1% units (0..1000) */
    uint16_t batt_mv;             /* Latest battery voltage in mV */
    uint8_t  soc_pct;             /* Rounded SoC % (0..100) */
    bool     charging;
    bool     vbus_active;
    bool     is_estimate;         /* True when < 2h live rested discharge data exist */
    uint8_t  spark[POWER_SPARK_BINS]; /* Oldest..newest 2-hour SoC % (0..100 or 0xFF empty) */
} power_summary_t;

/* Feed a sensor sample (call from sensor_thread whenever battery ADC + RTC are read).
 * Returns true if NVS persistence should be scheduled (hourly roll or charge complete). */
bool power_track_on_sample(const struct tm *t, uint16_t batt_mv,
                           bool charging, bool vbus_active, bool is_sleeping);

/* Retrieve thread-safe snapshot for Power UI rendering */
void power_track_get_summary(power_summary_t *out);

/* Thread-safe filtered display SoC (0..100%) and full-charge flag for UI / BLE */
uint8_t power_track_get_soc_pct(void);
bool    power_track_is_full(void);

/* NVS export/restore hooks (called by slot_mode.c) */
void power_track_export_nvs(power_nvs_blob_t *out);
void power_track_restore_nvs(const power_nvs_blob_t *in);

/* Format minutes into "D-HH:MM" (e.g. 7076 -> "4-21:56") */
void power_format_d_hhmm(uint32_t total_min, char *buf, size_t buf_sz);

#ifdef __cplusplus
}
#endif

#endif /* POWER_TRACK_H */

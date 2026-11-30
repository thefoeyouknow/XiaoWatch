/*
 * health_log.h - 24-Hour Rolling 10-Minute Health Ring Buffer, NVS Persistence,
 *                SD CSV Ledger (/SD:/HEALTH.CSV & /SD:/DAILY.CSV), and
 *                Gadgetbridge Historical Activity Sync (actfetch).
 *
 * Design:
 *   - 144 x 10-minute buckets (24 hours), matching Bangle.js / Gadgetbridge native health format.
 *   - Each bucket carries its own packed 16-bit date_code so yesterday's unflushed slots survive
 *     midnight rollovers (e.g. while USB MSC owns D:\ or in uSonicSD mode) without data loss.
 *   - Piggybacks on flight_log's single FatFS mount burst & usb_owns_sd lock (zero extra SD wakes).
 *   - Strict 8.3 filenames (/SD:/HEALTH.CSV, /SD:/DAILY.CSV), max 1 open file at a time.
 */
#ifndef HEALTH_LOG_H
#define HEALTH_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HEALTH_SLOTS_PER_DAY    144U /* 24 hours x 6 (10-min intervals) */
#define HEALTH_DAILY_QUEUE_CAP  4U   /* Buffered daily rollups awaiting SD flush */

#define XW_HEALTH_MAGIC         0x5857484CUL /* "XWHL" */
#define XW_HEALTH_VER           1U

/* Bit flags returned by health_log_on_time() */
#define HEALTH_EVT_NONE         0U
#define HEALTH_EVT_SLOT_ROLLED  (1U << 0)
#define HEALTH_EVT_DAY_ROLLED   (1U << 1)

/* Pending daily summary record queued at midnight rollover for /SD:/DAILY.CSV */
typedef struct __packed {
    uint16_t date_code;      /* Packed ((tm_year-100)<<9)|(tm_mon<<5)|tm_mday (0 = empty) */
    uint32_t total_steps;    /* Authoritative daily step total */
    uint32_t step_goal;      /* Active step goal on that day */
    uint16_t peak_hr_steps;  /* Steps in the busiest hour */
    uint16_t end_batt_mv;    /* Battery mV at end of day */
    uint8_t  peak_hr;        /* Busiest hour (0..23) */
    uint8_t  active_slots;   /* Number of 10-min slots with steps > 0 (0..144) */
    uint8_t  end_batt_pct;   /* Battery % at end of day */
    uint8_t  reserved;
} health_daily_rec_t;

/* Compact NVS persistence blob ("xw/health", ~844 bytes — fits cleanly inside 4 KB NVS sector) */
typedef struct __packed {
    uint32_t magic;
    uint8_t  version;
    uint8_t  daily_pending_cnt;
    uint16_t cur_date_code;
    uint8_t  cur_slot;                        /* 0..143, or 0xFF if unset */
    uint8_t  reserved;
    int16_t  tz_min;                          /* Cached timezone offset in minutes from UTC */
    uint32_t today_steps;                     /* Authoritative today step count */
    uint16_t slot_steps[HEALTH_SLOTS_PER_DAY];
    uint16_t slot_date[HEALTH_SLOTS_PER_DAY];
    uint8_t  slot_batt_pct[HEALTH_SLOTS_PER_DAY];
    uint8_t  slot_flushed[HEALTH_SLOTS_PER_DAY / 8U]; /* 18 B bitmask: 1 = flushed to SD */
    uint8_t  slot_legacy[HEALTH_SLOTS_PER_DAY / 8U];  /* 18 B bitmask: 1 = migrated legacy */
    health_daily_rec_t daily_q[HEALTH_DAILY_QUEUE_CAP];
} health_nvs_blob_t;

/* Pack/unpack helpers (tm_year = years since 1900, tm_mon = 0..11, tm_mday = 1..31) */
uint16_t health_pack_date(int tm_year, int tm_mon, int tm_mday);
void     health_unpack_date(uint16_t date_code, int *year_full, int *mon_1_12, int *mday_1_31);

/* Update active 10-min slot & detect slot/day rollovers. Returns HEALTH_EVT_* bitmask. */
uint8_t health_log_on_time(const struct tm *t, uint32_t step_goal);

/* Record latest battery telemetry into the currently-active 10-min slot. */
void health_log_on_battery(uint16_t batt_mv, uint8_t batt_pct, bool charging);

/* Add pedometer step delta into the currently-active 10-min slot & today's total. */
void health_log_add_steps(uint16_t delta);

/* Set/get cached timezone offset (minutes from UTC, e.g. -360 for CST). */
void    health_log_set_tz_min(int16_t tz_min);
int16_t health_log_get_tz_min(void);

/* Aggregate today's 10-min buckets into 24 hourly totals for the Activity UI chart. */
void health_log_get_today_hourly(uint16_t out[24]);

/* Get today's authoritative step total and packed date. */
uint32_t health_log_get_today_steps(void);
uint16_t health_log_get_cur_date_code(void);

/* NVS serialize / restore / legacy xw/steps migration */
void health_log_export_nvs(health_nvs_blob_t *out);
void health_log_restore_nvs(const health_nvs_blob_t *in);
void health_log_migrate_legacy(uint32_t total_steps, const uint16_t hourly_in[24],
                               int16_t tm_year, int16_t mon_day);

/*
 * SD Card CSV Flush Hooks (called ONLY from flight_log.c inside its existing mount burst):
 *   - health_log_has_pending_sd(): true if >= 1 completed 10-min bucket or daily rollup awaits SD
 *   - health_log_should_batch_flush(): true if a daily rollup or >= 3 completed buckets await SD
 *   - health_log_flush_mounted_sd(): appends to /SD:/HEALTH.CSV & /SD:/DAILY.CSV while /SD: is mounted
 *     Returns total number of rows written (>= 0).
 */
bool health_log_has_pending_sd(void);
bool health_log_should_batch_flush(void);
int  health_log_flush_mounted_sd(void);

/*
 * Cursor iterator for Gadgetbridge historical activity fetch (actfetch):
 * Finds the chronologically earliest completed, non-legacy bucket with steps > 0
 * whose UTC Unix timestamp is strictly greater than after_utc_sec.
 * Returns true and populates *epoch_sec_out and *steps_out if found.
 */
bool health_log_next_actfetch(int64_t after_utc_sec, int64_t *epoch_sec_out, uint16_t *steps_out);

#ifdef __cplusplus
}
#endif

#endif /* HEALTH_LOG_H */

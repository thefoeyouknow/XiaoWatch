/*
 * health_log.c - 24-Hour Rolling 10-Minute Health Ring Buffer & SD CSV Ledger
 */
#include <zephyr/kernel.h>
#include <zephyr/fs/fs.h>
#include <zephyr/logging/log.h>
#include <stdio.h>
#include <string.h>

#include "health_log.h"
#include "slot_mode.h"

LOG_MODULE_REGISTER(health_log, LOG_LEVEL_INF);

#define HEALTH_CSV_PATH  "/SD:/HEALTH.CSV"
#define DAILY_CSV_PATH   "/SD:/DAILY.CSV"

#define HEALTH_FLAG_VALID    (1U << 0)
#define HEALTH_FLAG_FLUSHED  (1U << 1)
#define HEALTH_FLAG_CHARGING (1U << 2)
#define HEALTH_FLAG_LEGACY   (1U << 3)

typedef struct __packed {
    uint16_t date_code;
    uint16_t steps;
    uint16_t batt_mv;
    uint8_t  batt_pct;
    uint8_t  flags;
} health_bucket_t;

static K_MUTEX_DEFINE(hl_lock);

static health_bucket_t buckets[HEALTH_SLOTS_PER_DAY];
static health_daily_rec_t daily_q[HEALTH_DAILY_QUEUE_CAP];
static uint8_t daily_q_cnt = 0U;

static uint16_t cur_date_code = 0U;
static uint8_t  cur_slot = 0xFFU; /* 0..143 when active */
static uint32_t today_steps = 0U;
static int16_t  cached_tz_min = 0;

static uint16_t last_batt_mv = 0U;
static uint8_t  last_batt_pct = 0U;
static bool     last_charging = false;

/* ============================================================================
 * Date Packing & Pure-Integer UTC Epoch Conversion (No FPU, 2000..2127)
 * ============================================================================ */
uint16_t health_pack_date(int tm_year, int tm_mon, int tm_mday) {
    /* Accept 2020..2127 (tm_year 120..227) to reject uninitialized RTC dates */
    if (tm_year < 120 || tm_year > 227 ||
        tm_mon < 0 || tm_mon > 11 ||
        tm_mday < 1 || tm_mday > 31) {
        return 0U;
    }
    uint16_t y_off = (uint16_t)(tm_year - 100); /* 20..127 -> 7 bits */
    return (uint16_t)(((y_off & 0x7FU) << 9) |
                      (((uint16_t)tm_mon & 0x0FU) << 5) |
                      ((uint16_t)tm_mday & 0x1FU));
}

void health_unpack_date(uint16_t date_code, int *year_full, int *mon_1_12, int *mday_1_31) {
    int y = 2000 + (int)((date_code >> 9) & 0x7FU);
    int m = (int)((date_code >> 5) & 0x0FU) + 1;
    int d = (int)(date_code & 0x1FU);
    if (year_full) *year_full = y;
    if (mon_1_12)  *mon_1_12  = m;
    if (mday_1_31) *mday_1_31 = d;
}

/* Howard Hinnant days-from-civil algorithm: exact Gregorian days since 1970-01-01 */
static int64_t slot_to_utc_epoch_sec(uint16_t date_code, uint8_t slot, int16_t tz_min) {
    int y, m, d;
    health_unpack_date(date_code, &y, &m, &d);
    if (m <= 2) {
        y -= 1;
    }
    int32_t era = (y >= 0 ? y : y - 399) / 400;
    uint32_t yoe = (uint32_t)(y - era * 400);
    uint32_t doy = (153U * (uint32_t)(m + (m > 2 ? -3 : 9)) + 2U) / 5U + (uint32_t)d - 1U;
    uint32_t doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
    int64_t days = (int64_t)era * 146097LL + (int64_t)doe - 719468LL;

    return days * 86400LL + (int64_t)slot * 600LL - (int64_t)tz_min * 60LL;
}

static inline bool is_active_slot_locked(uint8_t slot) {
    return (cur_date_code != 0U &&
            cur_slot < HEALTH_SLOTS_PER_DAY &&
            slot == cur_slot &&
            buckets[slot].date_code == cur_date_code);
}

static inline bool is_flushable_bucket_locked(uint8_t slot) {
    const health_bucket_t *b = &buckets[slot];
    if (b->date_code == 0U) {
        return false;
    }
    if ((b->flags & HEALTH_FLAG_VALID) == 0U) {
        return false;
    }
    if ((b->flags & (HEALTH_FLAG_FLUSHED | HEALTH_FLAG_LEGACY)) != 0U) {
        return false;
    }
    if (is_active_slot_locked(slot)) {
        return false;
    }
    return true;
}

/* Compute and queue a daily summary for date_code (caller holds hl_lock) */
static void enqueue_daily_rollup_locked(uint16_t dc, uint32_t total_steps_val, uint32_t step_goal) {
    if (dc == 0U) {
        return;
    }

    uint32_t hr_sum[24] = {0};
    uint8_t active_slots = 0U;
    uint8_t valid_slots = 0U;
    uint16_t end_mv = (last_charging || last_batt_mv > 4350U) ? 0U : last_batt_mv;
    uint8_t end_pct = end_mv > 0U ? last_batt_pct : 0U;
    uint16_t fallback_mv = (last_batt_mv <= 4350U) ? last_batt_mv : 0U;
    uint8_t fallback_pct = last_batt_pct;
    int last_uncharged_slot = -1;
    int last_slot_seen = -1;

    for (uint8_t s = 0U; s < HEALTH_SLOTS_PER_DAY; s++) {
        const health_bucket_t *b = &buckets[s];
        if (b->date_code == dc && (b->flags & HEALTH_FLAG_VALID)) {
            valid_slots++;
            if (b->steps > 0U) {
                active_slots++;
                hr_sum[s / 6U] += b->steps;
            }
            if ((int)s > last_slot_seen && (b->batt_mv > 0U || b->batt_pct > 0U)) {
                last_slot_seen = (int)s;
                if (b->batt_mv >= 2500U && b->batt_mv <= 4350U) fallback_mv = b->batt_mv;
                if (b->batt_pct > 0U) fallback_pct = b->batt_pct;
            }
            if (!(b->flags & HEALTH_FLAG_CHARGING) && (int)s > last_uncharged_slot &&
                b->batt_mv >= 2500U && b->batt_mv <= 4350U) {
                last_uncharged_slot = (int)s;
                end_mv = b->batt_mv;
                end_pct = b->batt_pct;
            }
        }
    }

    if (valid_slots == 0U && total_steps_val == 0U) {
        /* Skip phantom empty day rollups from pre-sync RTC transitions */
        return;
    }
    if (end_mv == 0U) {
        end_mv = fallback_mv;
        if (end_pct == 0U) end_pct = fallback_pct;
    }

    uint8_t peak_hr = 0U;
    uint16_t peak_steps = 0U;
    for (uint8_t h = 0U; h < 24U; h++) {
        uint16_t clamped = (hr_sum[h] > 65535U) ? 65535U : (uint16_t)hr_sum[h];
        if (clamped > peak_steps) {
            peak_steps = clamped;
            peak_hr = h;
        }
    }

    health_daily_rec_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.date_code = dc;
    rec.total_steps = total_steps_val;
    rec.step_goal = (step_goal > 0U) ? step_goal : 10000U;
    rec.peak_hr_steps = peak_steps;
    rec.end_batt_mv = end_mv;
    rec.peak_hr = peak_hr;
    rec.active_slots = active_slots;
    rec.end_batt_pct = end_pct;

    /* Deduplicate if same date already queued; otherwise append (dropping oldest if full) */
    for (uint8_t i = 0U; i < daily_q_cnt; i++) {
        if (daily_q[i].date_code == dc) {
            daily_q[i] = rec;
            return;
        }
    }
    if (daily_q_cnt >= HEALTH_DAILY_QUEUE_CAP) {
        memmove(&daily_q[0], &daily_q[1],
                (HEALTH_DAILY_QUEUE_CAP - 1U) * sizeof(health_daily_rec_t));
        daily_q_cnt = HEALTH_DAILY_QUEUE_CAP - 1U;
    }
    daily_q[daily_q_cnt++] = rec;

    int y, m, d;
    health_unpack_date(dc, &y, &m, &d);
    LOG_INF("[Health] Daily rollup queued: %04d-%02d-%02d steps=%u active=%u peak=%02u:00(%u)",
            y, m, d, rec.total_steps, rec.active_slots, rec.peak_hr, rec.peak_hr_steps);
}

/* ============================================================================
 * Live Sensor / Time / Battery Hooks
 * ============================================================================ */
uint8_t health_log_on_time(const struct tm *t, uint32_t step_goal) {
    if (!t) {
        return HEALTH_EVT_NONE;
    }
    uint16_t new_dc = health_pack_date(t->tm_year, t->tm_mon, t->tm_mday);
    if (new_dc == 0U || t->tm_hour < 0 || t->tm_hour > 23 || t->tm_min < 0 || t->tm_min > 59) {
        return HEALTH_EVT_NONE;
    }
    uint8_t new_slot = (uint8_t)(t->tm_hour * 6 + (t->tm_min / 10));
    uint8_t evts = HEALTH_EVT_NONE;

    k_mutex_lock(&hl_lock, K_FOREVER);

    if (cur_date_code != 0U && cur_date_code != new_dc) {
        /* Calendar day rolled over: archive yesterday's daily summary before clearing today_steps */
        enqueue_daily_rollup_locked(cur_date_code, today_steps, step_goal);
        today_steps = 0U;
        evts |= HEALTH_EVT_DAY_ROLLED;
    }

    if (cur_date_code != new_dc || cur_slot != new_slot) {
        if (cur_slot < HEALTH_SLOTS_PER_DAY) {
            evts |= HEALTH_EVT_SLOT_ROLLED;
        }
        cur_date_code = new_dc;
        cur_slot = new_slot;

        health_bucket_t *b = &buckets[new_slot];
        if (b->date_code != new_dc || (b->flags & HEALTH_FLAG_LEGACY)) {
            /* If a migrated legacy hourly total occupies this exact slot, shift it to an adjacent
             * slot in the same hour so the 24h Activity chart keeps it while this live 10m slot starts clean. */
            if (b->date_code == new_dc && (b->flags & HEALTH_FLAG_LEGACY) && b->steps > 0U) {
                uint8_t hr_base = (uint8_t)((new_slot / 6U) * 6U);
                uint8_t sib = (uint8_t)(hr_base + ((new_slot + 1U) % 6U));
                if (buckets[sib].date_code != new_dc) {
                    buckets[sib] = *b;
                }
            }
            /* Fresh 10-minute window on this date */
            b->date_code = new_dc;
            b->steps = 0U;
            b->batt_mv = last_batt_mv;
            b->batt_pct = last_batt_pct;
            b->flags = HEALTH_FLAG_VALID | (last_charging ? HEALTH_FLAG_CHARGING : 0U);
        } else {
            /* Resuming same 10-min slot (e.g. after reboot/DFU): preserve steps, ensure active */
            b->flags |= HEALTH_FLAG_VALID;
            b->flags &= (uint8_t)~HEALTH_FLAG_FLUSHED;
            if (last_batt_mv > 0U) {
                b->batt_mv = last_batt_mv;
                b->batt_pct = last_batt_pct;
            }
            if (last_charging) {
                b->flags |= HEALTH_FLAG_CHARGING;
            } else {
                b->flags &= (uint8_t)~HEALTH_FLAG_CHARGING;
            }
        }
    }

    k_mutex_unlock(&hl_lock);
    return evts;
}

void health_log_on_battery(uint16_t batt_mv, uint8_t batt_pct, bool charging) {
    if (batt_mv < 2500U || batt_mv > 4350U) {
        return;
    }
    k_mutex_lock(&hl_lock, K_FOREVER);
    last_batt_mv = batt_mv;
    last_batt_pct = batt_pct;
    last_charging = charging;

    if (cur_date_code != 0U && cur_slot < HEALTH_SLOTS_PER_DAY) {
        health_bucket_t *b = &buckets[cur_slot];
        if (b->date_code == cur_date_code) {
            b->batt_mv = batt_mv;
            b->batt_pct = batt_pct;
            if (charging) {
                b->flags |= HEALTH_FLAG_CHARGING;
            } else {
                b->flags &= (uint8_t)~HEALTH_FLAG_CHARGING;
            }
        }
    }
    k_mutex_unlock(&hl_lock);
}

void health_log_add_steps(uint16_t delta) {
    if (delta == 0U) {
        return;
    }
    k_mutex_lock(&hl_lock, K_FOREVER);
    today_steps += delta;
    if (cur_date_code != 0U && cur_slot < HEALTH_SLOTS_PER_DAY) {
        health_bucket_t *b = &buckets[cur_slot];
        if (b->date_code != cur_date_code) {
            b->date_code = cur_date_code;
            b->steps = 0U;
            b->batt_mv = last_batt_mv;
            b->batt_pct = last_batt_pct;
            b->flags = HEALTH_FLAG_VALID | (last_charging ? HEALTH_FLAG_CHARGING : 0U);
        }
        uint32_t s = (uint32_t)b->steps + (uint32_t)delta;
        b->steps = (s > 65535U) ? 65535U : (uint16_t)s;
        b->flags |= HEALTH_FLAG_VALID;
        b->flags &= (uint8_t)~(HEALTH_FLAG_FLUSHED | HEALTH_FLAG_LEGACY);
    }
    k_mutex_unlock(&hl_lock);
}

void health_log_set_tz_min(int16_t tz_min) {
    k_mutex_lock(&hl_lock, K_FOREVER);
    cached_tz_min = tz_min;
    k_mutex_unlock(&hl_lock);
}

int16_t health_log_get_tz_min(void) {
    k_mutex_lock(&hl_lock, K_FOREVER);
    int16_t tz = cached_tz_min;
    k_mutex_unlock(&hl_lock);
    return tz;
}

void health_log_get_today_hourly(uint16_t out[24]) {
    if (!out) {
        return;
    }
    uint32_t sum[24] = {0};

    k_mutex_lock(&hl_lock, K_FOREVER);
    if (cur_date_code != 0U) {
        for (uint8_t s = 0U; s < HEALTH_SLOTS_PER_DAY; s++) {
            const health_bucket_t *b = &buckets[s];
            if (b->date_code == cur_date_code && (b->flags & HEALTH_FLAG_VALID)) {
                sum[s / 6U] += b->steps;
            }
        }
    }
    k_mutex_unlock(&hl_lock);

    for (uint8_t h = 0U; h < 24U; h++) {
        out[h] = (sum[h] > 65535U) ? 65535U : (uint16_t)sum[h];
    }
}

uint32_t health_log_get_today_steps(void) {
    k_mutex_lock(&hl_lock, K_FOREVER);
    uint32_t s = today_steps;
    k_mutex_unlock(&hl_lock);
    return s;
}

uint16_t health_log_get_cur_date_code(void) {
    k_mutex_lock(&hl_lock, K_FOREVER);
    uint16_t dc = cur_date_code;
    k_mutex_unlock(&hl_lock);
    return dc;
}

/* ============================================================================
 * NVS Persistence & Legacy xw/steps Migration
 * ============================================================================ */
void health_log_export_nvs(health_nvs_blob_t *out) {
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->magic = XW_HEALTH_MAGIC;
    out->version = XW_HEALTH_VER;

    k_mutex_lock(&hl_lock, K_FOREVER);
    out->daily_pending_cnt = (daily_q_cnt <= HEALTH_DAILY_QUEUE_CAP) ? daily_q_cnt : HEALTH_DAILY_QUEUE_CAP;
    out->cur_date_code = cur_date_code;
    out->cur_slot = cur_slot;
    out->tz_min = cached_tz_min;
    out->today_steps = today_steps;

    for (uint8_t s = 0U; s < HEALTH_SLOTS_PER_DAY; s++) {
        const health_bucket_t *b = &buckets[s];
        if (b->date_code != 0U && (b->flags & HEALTH_FLAG_VALID)) {
            out->slot_date[s] = b->date_code;
            out->slot_steps[s] = b->steps;
            out->slot_batt_pct[s] = b->batt_pct;
            if (b->flags & HEALTH_FLAG_FLUSHED) {
                out->slot_flushed[s >> 3] |= (uint8_t)(1U << (s & 7U));
            }
            if (b->flags & HEALTH_FLAG_LEGACY) {
                out->slot_legacy[s >> 3] |= (uint8_t)(1U << (s & 7U));
            }
        }
    }

    if (out->daily_pending_cnt > 0U) {
        memcpy(out->daily_q, daily_q, out->daily_pending_cnt * sizeof(health_daily_rec_t));
    }
    k_mutex_unlock(&hl_lock);
}

void health_log_restore_nvs(const health_nvs_blob_t *in) {
    if (!in || in->magic != XW_HEALTH_MAGIC || in->version != XW_HEALTH_VER) {
        return;
    }

    k_mutex_lock(&hl_lock, K_FOREVER);
    memset(buckets, 0, sizeof(buckets));
    memset(daily_q, 0, sizeof(daily_q));

    cur_date_code = in->cur_date_code;
    cur_slot = (in->cur_slot < HEALTH_SLOTS_PER_DAY) ? in->cur_slot : 0xFFU;
    cached_tz_min = in->tz_min;
    today_steps = in->today_steps;

    for (uint8_t s = 0U; s < HEALTH_SLOTS_PER_DAY; s++) {
        if (in->slot_date[s] != 0U) {
            health_bucket_t *b = &buckets[s];
            b->date_code = in->slot_date[s];
            b->steps = in->slot_steps[s];
            b->batt_pct = in->slot_batt_pct[s];
            b->batt_mv = 0U;
            b->flags = HEALTH_FLAG_VALID;
            if (in->slot_flushed[s >> 3] & (uint8_t)(1U << (s & 7U))) {
                b->flags |= HEALTH_FLAG_FLUSHED;
            }
            if (in->slot_legacy[s >> 3] & (uint8_t)(1U << (s & 7U))) {
                b->flags |= HEALTH_FLAG_LEGACY;
            }
        }
    }

    daily_q_cnt = (in->daily_pending_cnt <= HEALTH_DAILY_QUEUE_CAP)
                      ? in->daily_pending_cnt
                      : HEALTH_DAILY_QUEUE_CAP;
    if (daily_q_cnt > 0U) {
        memcpy(daily_q, in->daily_q, daily_q_cnt * sizeof(health_daily_rec_t));
    }
    k_mutex_unlock(&hl_lock);
}

void health_log_migrate_legacy(uint32_t total_steps, const uint16_t hourly_in[24],
                               int16_t tm_year, int16_t mon_day) {
    int tm_mon = (mon_day >> 8) & 0xFF;
    int tm_mday = mon_day & 0xFF;
    uint16_t dc = health_pack_date(tm_year, tm_mon, tm_mday);

    k_mutex_lock(&hl_lock, K_FOREVER);
    memset(buckets, 0, sizeof(buckets));
    memset(daily_q, 0, sizeof(daily_q));
    daily_q_cnt = 0U;

    cur_date_code = dc;
    cur_slot = 0xFFU;
    today_steps = total_steps;

    if (dc != 0U && hourly_in != NULL) {
        for (uint8_t h = 0U; h < 24U; h++) {
            if (hourly_in[h] > 0U) {
                uint8_t s = (uint8_t)(h * 6U);
                buckets[s].date_code = dc;
                buckets[s].steps = hourly_in[h];
                /* Mark LEGACY+FLUSHED so Activity chart keeps today's bars without polluting 10m CSV */
                buckets[s].flags = HEALTH_FLAG_VALID | HEALTH_FLAG_FLUSHED | HEALTH_FLAG_LEGACY;
            }
        }
    }
    k_mutex_unlock(&hl_lock);
}

/* ============================================================================
 * SD Card CSV Flush (/SD:/HEALTH.CSV & /SD:/DAILY.CSV)
 * Called ONLY from flight_log.c while /SD: is already mounted!
 * ============================================================================ */
bool health_log_has_pending_sd(void) {
    bool pending = false;
    k_mutex_lock(&hl_lock, K_FOREVER);
    if (daily_q_cnt > 0U) {
        pending = true;
    } else {
        for (uint8_t s = 0U; s < HEALTH_SLOTS_PER_DAY; s++) {
            if (is_flushable_bucket_locked(s)) {
                pending = true;
                break;
            }
        }
    }
    k_mutex_unlock(&hl_lock);
    return pending;
}

bool health_log_should_batch_flush(void) {
    bool flush = false;
    k_mutex_lock(&hl_lock, K_FOREVER);
    if (daily_q_cnt > 0U) {
        flush = true;
    } else {
        uint8_t count = 0U;
        for (uint8_t s = 0U; s < HEALTH_SLOTS_PER_DAY; s++) {
            if (is_flushable_bucket_locked(s)) {
                count++;
                if (count >= 3U) {
                    /* >= 30 min of completed 10-min buckets */
                    flush = true;
                    break;
                }
            }
        }
    }
    k_mutex_unlock(&hl_lock);
    return flush;
}

static int append_csv_file(const char *path, const char *header,
                           const char *data, size_t len) {
    struct fs_dirent ent;
    bool need_header = (fs_stat(path, &ent) != 0 || ent.size == 0U);

    struct fs_file_t f;
    fs_file_t_init(&f);
    int rc = fs_open(&f, path, FS_O_CREATE | FS_O_WRITE | FS_O_APPEND);
    if (rc != 0) {
        LOG_WRN("[Health] fs_open(%s) failed (%d)", path, rc);
        return rc;
    }

    if (need_header && header) {
        size_t hlen = strlen(header);
        ssize_t w = fs_write(&f, header, hlen);
        if (w != (ssize_t)hlen) {
            rc = (w < 0) ? (int)w : -EIO;
        }
    }

    if (rc == 0 && len > 0U) {
        ssize_t w = fs_write(&f, data, len);
        if (w != (ssize_t)len) {
            rc = (w < 0) ? (int)w : -EIO;
        }
    }

    if (rc == 0) {
        rc = fs_sync(&f);
    }
    (void)fs_close(&f);
    return rc;
}

typedef struct {
    uint8_t  slot;
    uint16_t date_code;
    uint16_t steps;
    uint16_t batt_mv;
    uint8_t  batt_pct;
    uint8_t  charging;
} flush_slot_snap_t;

int health_log_flush_mounted_sd(void) {
    int total_written = 0;

    /* --- 1. Flush completed 10-minute buckets to /SD:/HEALTH.CSV --- */
    /* Process in batches of up to 8 rows at a time to keep stack usage < 512 B */
    while (1) {
        flush_slot_snap_t batch[8];
        uint8_t n = 0U;

        k_mutex_lock(&hl_lock, K_FOREVER);
        /* Find up to 8 oldest flushable buckets in strict chronological (date_code, slot) order */
        for (uint8_t pass = 0U; pass < 8U; pass++) {
            uint32_t best_key = 0xFFFFFFFFUL;
            int best_idx = -1;
            for (uint8_t s = 0U; s < HEALTH_SLOTS_PER_DAY; s++) {
                if (!is_flushable_bucket_locked(s)) {
                    continue;
                }
                uint32_t key = ((uint32_t)buckets[s].date_code << 8) | (uint32_t)s;
                /* Skip any already picked in this batch */
                bool dup = false;
                for (uint8_t k = 0U; k < n; k++) {
                    if (batch[k].slot == s && batch[k].date_code == buckets[s].date_code) {
                        dup = true;
                        break;
                    }
                }
                if (dup) {
                    continue;
                }
                if (key < best_key) {
                    best_key = key;
                    best_idx = (int)s;
                }
            }
            if (best_idx < 0) {
                break;
            }
            const health_bucket_t *b = &buckets[best_idx];
            batch[n].slot = (uint8_t)best_idx;
            batch[n].date_code = b->date_code;
            batch[n].steps = b->steps;
            batch[n].batt_mv = b->batt_mv;
            batch[n].batt_pct = b->batt_pct;
            batch[n].charging = (b->flags & HEALTH_FLAG_CHARGING) ? 1U : 0U;
            n++;
        }
        k_mutex_unlock(&hl_lock);

        if (n == 0U) {
            break;
        }

        char csv_buf[384];
        size_t pos = 0U;
        for (uint8_t i = 0U; i < n; i++) {
            int y, m, d;
            health_unpack_date(batch[i].date_code, &y, &m, &d);
            uint8_t hr = batch[i].slot / 6U;
            uint8_t mn = (uint8_t)((batch[i].slot % 6U) * 10U);
            int len = snprintf(csv_buf + pos, sizeof(csv_buf) - pos,
                               "%04d-%02d-%02d,%02u:%02u,%u,%u,%u,%u,%u\n",
                               y, m, d, hr, mn, batch[i].slot,
                               batch[i].steps, batch[i].batt_mv,
                               batch[i].batt_pct, batch[i].charging);
            if (len > 0 && pos + (size_t)len < sizeof(csv_buf)) {
                pos += (size_t)len;
            }
        }

        int rc = append_csv_file(HEALTH_CSV_PATH,
                                 "date,time,slot,steps,batt_mv,batt_pct,charging\n",
                                 csv_buf, pos);
        if (rc != 0) {
            break;
        }

        /* Mark ONLY the exact (slot, date_code) entries written above as FLUSHED */
        k_mutex_lock(&hl_lock, K_FOREVER);
        for (uint8_t i = 0U; i < n; i++) {
            health_bucket_t *b = &buckets[batch[i].slot];
            if (b->date_code == batch[i].date_code) {
                b->flags |= HEALTH_FLAG_FLUSHED;
            }
        }
        k_mutex_unlock(&hl_lock);

        total_written += (int)n;
    }

    /* --- 2. Flush pending daily rollups to /SD:/DAILY.CSV --- */
    health_daily_rec_t d_snap[HEALTH_DAILY_QUEUE_CAP];
    uint8_t d_cnt = 0U;

    k_mutex_lock(&hl_lock, K_FOREVER);
    d_cnt = (daily_q_cnt <= HEALTH_DAILY_QUEUE_CAP) ? daily_q_cnt : HEALTH_DAILY_QUEUE_CAP;
    if (d_cnt > 0U) {
        memcpy(d_snap, daily_q, d_cnt * sizeof(health_daily_rec_t));
    }
    k_mutex_unlock(&hl_lock);

    if (d_cnt > 0U) {
        char d_buf[320];
        size_t d_pos = 0U;
        for (uint8_t i = 0U; i < d_cnt; i++) {
            int y, m, d;
            health_unpack_date(d_snap[i].date_code, &y, &m, &d);
            uint32_t goal = (d_snap[i].step_goal > 0U) ? d_snap[i].step_goal : 10000U;
            uint32_t goal_pct = (d_snap[i].total_steps * 100U) / goal;
            int len = snprintf(d_buf + d_pos, sizeof(d_buf) - d_pos,
                               "%04d-%02d-%02d,%u,%u,%u,%u,%u,%u,%u,%u\n",
                               y, m, d,
                               d_snap[i].total_steps, goal, goal_pct,
                               d_snap[i].active_slots, d_snap[i].peak_hr,
                               d_snap[i].peak_hr_steps, d_snap[i].end_batt_mv,
                               d_snap[i].end_batt_pct);
            if (len > 0 && d_pos + (size_t)len < sizeof(d_buf)) {
                d_pos += (size_t)len;
            }
        }

        int rc = append_csv_file(
            DAILY_CSV_PATH,
            "date,steps,goal,goal_pct,active_slots,peak_hr,peak_hr_steps,end_mv,end_pct\n",
            d_buf, d_pos);
        if (rc == 0) {
            k_mutex_lock(&hl_lock, K_FOREVER);
            if (daily_q_cnt >= d_cnt) {
                uint8_t rem = (uint8_t)(daily_q_cnt - d_cnt);
                if (rem > 0U) {
                    memmove(&daily_q[0], &daily_q[d_cnt], rem * sizeof(health_daily_rec_t));
                }
                daily_q_cnt = rem;
            } else {
                daily_q_cnt = 0U;
            }
            k_mutex_unlock(&hl_lock);
            total_written += (int)d_cnt;
        }
    }

    if (total_written > 0) {
        LOG_INF("[Health] Flushed %d CSV row(s) to SD", total_written);
        slot_mode_schedule_steps_save();
    }

    return total_written;
}

/* ============================================================================
 * Gadgetbridge Historical Activity Fetch Cursor (actfetch)
 * ============================================================================ */
bool health_log_next_actfetch(int64_t after_utc_sec, int64_t *epoch_sec_out, uint16_t *steps_out) {
    bool found = false;
    int64_t best_ts = 0;
    uint16_t best_steps = 0U;

    k_mutex_lock(&hl_lock, K_FOREVER);
    for (uint8_t s = 0U; s < HEALTH_SLOTS_PER_DAY; s++) {
        const health_bucket_t *b = &buckets[s];
        if (b->date_code == 0U ||
            (b->flags & HEALTH_FLAG_VALID) == 0U ||
            (b->flags & HEALTH_FLAG_LEGACY) != 0U ||
            b->steps == 0U ||
            is_active_slot_locked(s)) {
            continue;
        }
        int64_t ts = slot_to_utc_epoch_sec(b->date_code, s, cached_tz_min);
        if (ts > after_utc_sec && (!found || ts < best_ts)) {
            found = true;
            best_ts = ts;
            best_steps = b->steps;
        }
    }
    k_mutex_unlock(&hl_lock);

    if (found) {
        if (epoch_sec_out) *epoch_sec_out = best_ts;
        if (steps_out)     *steps_out     = best_steps;
    }
    return found;
}

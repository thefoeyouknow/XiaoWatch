/*
 * power_track.c - Uptime Since Last Charge & 5-Day Rolling SoC Discharge Rate Tracker
 */
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <stdio.h>
#include <string.h>

#include "power_track.h"
#include "sensors/battery.h"

LOG_MODULE_REGISTER(power_track, LOG_LEVEL_INF);

static K_MUTEX_DEFINE(pt_lock);

static power_hr_bucket_t ring[POWER_RING_HOURS];
static bool     ring_inited = false;
static uint8_t  ring_head = 0U;
static int64_t  cur_hour_idx = 0;

static int64_t  last_charge_epoch = 0;
static uint16_t last_charge_soc_x10 = 1000U;

static uint16_t rested_soc_x10 = 0U;
static bool     rested_valid = false;
static uint16_t latest_mv = 0U;
static bool     latest_charging = false;
static bool     latest_vbus = false;
static int64_t  latest_epoch = 0;

/* Discharge integration & charge-session state (RAM-only) */
static bool     was_vbus = false;
static uint16_t usb_start_soc_x10 = 0U;
static uint16_t usb_peak_soc_x10 = 0U;
static bool     usb_charge_done = false;
static int64_t  settle_until_epoch = 0;
static int64_t  prev_sample_epoch = 0;
static uint16_t prev_sample_soc_x10 = 0U;
static uint32_t accum_sec = 0U;
static int64_t  last_sleep_sample_epoch = 0;

/* Pure-integer Gregorian local-RTC epoch seconds (valid 2020..2127, zero FPU) */
static int64_t tm_to_epoch_sec(const struct tm *t) {
    if (!t || t->tm_year < 120 || t->tm_year > 227 ||
        t->tm_mon < 0 || t->tm_mon > 11 ||
        t->tm_mday < 1 || t->tm_mday > 31) {
        return 0;
    }
    int y = t->tm_year + 1900;
    int m = t->tm_mon + 1;
    int d = t->tm_mday;
    if (m <= 2) {
        y -= 1;
    }
    int32_t era = (y >= 0 ? y : y - 399) / 400;
    uint32_t yoe = (uint32_t)(y - era * 400);
    uint32_t doy = (153U * (uint32_t)(m + (m > 2 ? -3 : 9)) + 2U) / 5U + (uint32_t)d - 1U;
    uint32_t doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
    int64_t days = (int64_t)era * 146097LL + (int64_t)doe - 719468LL;

    return days * 86400LL +
           (int64_t)t->tm_hour * 3600LL +
           (int64_t)t->tm_min * 60LL +
           (int64_t)t->tm_sec;
}

static void clear_ring_locked(void) {
    for (uint8_t i = 0U; i < POWER_RING_HOURS; i++) {
        ring[i].on_batt_min = 0U;
        ring[i].end_soc_pct = 0xFFU;
        ring[i].drop_x10 = 0;
    }
    ring_head = 0U;
    cur_hour_idx = 0;
    ring_inited = true;
}

static void advance_hour_locked(int64_t new_hr, bool *need_save) {
    if (cur_hour_idx == 0) {
        cur_hour_idx = new_hr;
        ring[ring_head].on_batt_min = 0U;
        ring[ring_head].end_soc_pct = (uint8_t)((rested_soc_x10 + 5U) / 10U);
        ring[ring_head].drop_x10 = 0;
        return;
    }
    if (new_hr <= cur_hour_idx) {
        return;
    }

    int64_t step = new_hr - cur_hour_idx;
    if (step >= (int64_t)POWER_RING_HOURS) {
        clear_ring_locked();
        cur_hour_idx = new_hr;
    } else {
        for (int64_t i = 0; i < step; i++) {
            ring_head = (uint8_t)((ring_head + 1U) % POWER_RING_HOURS);
            ring[ring_head].on_batt_min = 0U;
            ring[ring_head].end_soc_pct = 0xFFU;
            ring[ring_head].drop_x10 = 0;
        }
        cur_hour_idx = new_hr;
    }
    if (need_save) {
        *need_save = true;
    }
}

bool power_track_on_sample(const struct tm *t, uint16_t batt_mv,
                           bool charging, bool vbus_active, bool is_sleeping) {
    if (batt_mv < 2500U || batt_mv > 4350U) {
        return false;
    }

    int64_t now_ep = tm_to_epoch_sec(t);
    uint16_t raw_soc_x10 = battery_mv_to_soc_x10(batt_mv);
    bool need_save = false;

    k_mutex_lock(&pt_lock, K_FOREVER);
    if (!ring_inited) {
        clear_ring_locked();
    }

    latest_mv = batt_mv;
    latest_charging = charging;
    latest_vbus = vbus_active;
    if (now_ep > 0) {
        latest_epoch = now_ep;
        if (last_charge_epoch == 0 || last_charge_epoch > now_ep + 3600LL) {
            /* First boot ever or clock moved backwards past anchor: seed cleanly */
            last_charge_epoch = now_ep;
            last_charge_soc_x10 = raw_soc_x10;
            need_save = true;
        }
    }

    /* Update rested SoC estimate:
     * - Sleep reads (display + SPI3 OFF) are true resting OCV -> 1/4 EMA
     * - USB reads update live for charging progress display
     * - Awake battery reads ignore temporary backlight IR sag unless asleep >10m ago ("Timeout=Off") */
    if (!rested_valid || vbus_active) {
        rested_soc_x10 = raw_soc_x10;
        rested_valid = true;
    } else if (is_sleeping) {
        rested_soc_x10 = (uint16_t)(((uint32_t)rested_soc_x10 * 3U + (uint32_t)raw_soc_x10 + 2U) / 4U);
        if (now_ep > 0) {
            last_sleep_sample_epoch = now_ep;
        }
    } else if (!charging && raw_soc_x10 > rested_soc_x10 &&
               (now_ep == 0 || now_ep >= settle_until_epoch)) {
        /* Gentle upward recovery if terminal voltage rose back up after post-charge settle */
        rested_soc_x10 = (uint16_t)(((uint32_t)rested_soc_x10 * 3U + (uint32_t)raw_soc_x10 + 2U) / 4U);
    } else if (now_ep > 0 && last_sleep_sample_epoch > 0 && (now_ep - last_sleep_sample_epoch) > 600LL) {
        /* Always-on display mode (>10 min awake without sleep): gentle 1/8 EMA so active drain is still tracked */
        rested_soc_x10 = (uint16_t)(((uint32_t)rested_soc_x10 * 7U + (uint32_t)raw_soc_x10 + 4U) / 8U);
    }

    /* USB / Charge session state machine */
    if (vbus_active) {
        if (!was_vbus) {
            was_vbus = true;
            usb_start_soc_x10 = rested_soc_x10;
            usb_peak_soc_x10 = raw_soc_x10;
            usb_charge_done = false;
        }
        if (raw_soc_x10 > usb_peak_soc_x10) {
            usb_peak_soc_x10 = raw_soc_x10;
        }
        if (!charging && raw_soc_x10 >= 900U) {
            usb_charge_done = true;
        }
        /* Pause discharge integration while on USB */
        prev_sample_epoch = 0;
        accum_sec = 0U;
    } else {
        if (was_vbus) {
            was_vbus = false;
            if (now_ep > 0) {
                /* 15-minute post-charge surface-charge relaxation guard */
                settle_until_epoch = now_ep + 900LL;
                /* Reset "Since Last Charge" ONLY for a real charge (not a brief DFU/log plug-in) */
                bool real_charge = usb_charge_done ||
                                   (usb_peak_soc_x10 >= 950U) ||
                                   (usb_peak_soc_x10 >= usb_start_soc_x10 + 150U);
                if (real_charge) {
                    last_charge_epoch = now_ep;
                    last_charge_soc_x10 = rested_soc_x10;
                    need_save = true;
                    LOG_INF("[PowerTrack] Charge complete (peak=%u.%u%%) -> uptime reset",
                            usb_peak_soc_x10 / 10U, usb_peak_soc_x10 % 10U);
                }
            }
            prev_sample_epoch = 0;
            accum_sec = 0U;
        }

        /* Integrate rested on-battery discharge into the 120-hour (5-day) rolling ring */
        if (now_ep > 0 && now_ep >= settle_until_epoch) {
            int64_t now_hr = now_ep / 3600LL;
            if (cur_hour_idx == 0 || now_hr > cur_hour_idx) {
                advance_hour_locked(now_hr, &need_save);
            }

            if (prev_sample_epoch == 0) {
                prev_sample_epoch = now_ep;
                prev_sample_soc_x10 = rested_soc_x10;
                accum_sec = 0U;
                ring[ring_head].end_soc_pct = (uint8_t)((rested_soc_x10 + 5U) / 10U);
            } else {
                int64_t dt = now_ep - prev_sample_epoch;
                if (dt > 0 && dt <= 3600LL) {
                    accum_sec += (uint32_t)dt;
                    prev_sample_epoch = now_ep;

                    if (accum_sec >= 60U) {
                        uint32_t mins = accum_sec / 60U;
                        accum_sec %= 60U;

                        int32_t delta = (int32_t)prev_sample_soc_x10 - (int32_t)rested_soc_x10;
                        /* Reject impossible glitch jumps while preserving noise cancellation */
                        if (delta > 200) delta = 200;
                        if (delta < -50) delta = -50;

                        uint16_t new_m = (uint16_t)ring[ring_head].on_batt_min + (uint16_t)mins;
                        ring[ring_head].on_batt_min = (new_m > 60U) ? 60U : (uint8_t)new_m;

                        int32_t new_drop = (int32_t)ring[ring_head].drop_x10 + delta;
                        if (new_drop > 1000) new_drop = 1000;
                        if (new_drop < -200) new_drop = -200;
                        ring[ring_head].drop_x10 = (int16_t)new_drop;
                        ring[ring_head].end_soc_pct = (uint8_t)((rested_soc_x10 + 5U) / 10U);

                        prev_sample_soc_x10 = rested_soc_x10;
                    }
                } else if (dt < 0 || dt > 3600LL) {
                    /* Clock jump or long gap -> re-anchor cleanly without skewing rate */
                    prev_sample_epoch = now_ep;
                    prev_sample_soc_x10 = rested_soc_x10;
                    accum_sec = 0U;
                }
            }
        }
    }

    k_mutex_unlock(&pt_lock);
    return need_save;
}

void power_track_get_summary(power_summary_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));

    k_mutex_lock(&pt_lock, K_FOREVER);

    out->batt_mv = latest_mv;
    out->soc_x10 = rested_valid ? rested_soc_x10 : battery_mv_to_soc_x10(latest_mv);
    out->soc_pct = (uint8_t)((out->soc_x10 + 5U) / 10U);
    out->charging = latest_charging;
    out->vbus_active = latest_vbus;

    if (latest_epoch > 0 && last_charge_epoch > 0 && latest_epoch >= last_charge_epoch) {
        out->uptime_min = (uint32_t)((latest_epoch - last_charge_epoch) / 60LL);
    } else {
        out->uptime_min = 0U;
    }

    /* Sum valid on-battery minutes & net SoC drop across the 5-day (120h) rolling ring */
    uint32_t tot_min = 0U;
    int32_t  tot_drop_x10 = 0;
    for (uint8_t i = 0U; i < POWER_RING_HOURS; i++) {
        if (ring[i].on_batt_min > 0U) {
            tot_min += ring[i].on_batt_min;
            tot_drop_x10 += ring[i].drop_x10;
        }
    }
    out->valid_batt_min = tot_min;

    /* Compute 5-day rolling average discharge rate in 0.01%/hr units */
    if (tot_min >= 120U && tot_drop_x10 > 0) {
        uint32_t rate = ((uint32_t)tot_drop_x10 * 600U) / tot_min;
        if (rate < 15U)   rate = 15U;    /* Min 0.15%/hr (~27 days cap) */
        if (rate > 2500U) rate = 2500U;  /* Max 25.0%/hr (~4 hours floor) */
        out->avg_rate_x100 = (uint16_t)rate;
        out->is_estimate = false;
    } else {
        out->avg_rate_x100 = POWER_BASELINE_RATE_X100;
        out->is_estimate = true;
    }

    /* Projected remaining runtime in minutes: (soc_x10 * 600) / rate_x100 */
    uint32_t rem = ((uint32_t)out->soc_x10 * 600U) / (uint32_t)out->avg_rate_x100;
    if (rem > 99U * 1440U) {
        rem = 99U * 1440U;
    }
    out->rem_min = rem;

    /* Build 60 compressed 2-hour sparkline bins ordered oldest (0) -> newest (59) */
    uint8_t oldest = (uint8_t)((ring_head + 1U) % POWER_RING_HOURS);
    for (uint8_t b = 0U; b < POWER_SPARK_BINS; b++) {
        if (!ring_inited) {
            out->spark[b] = 0xFFU;
            continue;
        }
        uint8_t i0 = (uint8_t)((oldest + b * 2U) % POWER_RING_HOURS);
        uint8_t i1 = (uint8_t)((oldest + b * 2U + 1U) % POWER_RING_HOURS);
        bool ok1 = (ring[i1].end_soc_pct <= 100U) &&
                   (ring[i1].on_batt_min > 0U || (i1 == ring_head && cur_hour_idx > 0));
        bool ok0 = (ring[i0].end_soc_pct <= 100U) &&
                   (ring[i0].on_batt_min > 0U || (i0 == ring_head && cur_hour_idx > 0));
        if (ok1) {
            out->spark[b] = ring[i1].end_soc_pct;
        } else if (ok0) {
            out->spark[b] = ring[i0].end_soc_pct;
        } else {
            out->spark[b] = 0xFFU;
        }
    }

    k_mutex_unlock(&pt_lock);
}

void power_track_export_nvs(power_nvs_blob_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->magic = XW_POWER_MAGIC;
    out->version = XW_POWER_VER;

    k_mutex_lock(&pt_lock, K_FOREVER);
    out->head = ring_head;
    out->last_charge_soc_x10 = last_charge_soc_x10;
    out->rested_soc_x10 = rested_valid ? rested_soc_x10 : 0U;
    out->last_charge_epoch = last_charge_epoch;
    out->cur_hour_idx = cur_hour_idx;
    memcpy(out->ring, ring, sizeof(ring));
    k_mutex_unlock(&pt_lock);
}

void power_track_restore_nvs(const power_nvs_blob_t *in) {
    if (!in || in->magic != XW_POWER_MAGIC || in->version != XW_POWER_VER) {
        return;
    }

    k_mutex_lock(&pt_lock, K_FOREVER);
    ring_head = (in->head < POWER_RING_HOURS) ? in->head : 0U;
    last_charge_soc_x10 = in->last_charge_soc_x10;
    if (in->rested_soc_x10 > 0U && in->rested_soc_x10 <= 1000U) {
        rested_soc_x10 = in->rested_soc_x10;
        rested_valid = true;
    }
    last_charge_epoch = in->last_charge_epoch;
    cur_hour_idx = in->cur_hour_idx;
    memcpy(ring, in->ring, sizeof(ring));
    ring_inited = true;
    k_mutex_unlock(&pt_lock);
}

void power_format_d_hhmm(uint32_t total_min, char *buf, size_t buf_sz) {
    if (!buf || buf_sz == 0U) return;
    uint32_t days = total_min / 1440U;
    uint32_t rem  = total_min % 1440U;
    uint32_t hrs  = rem / 60U;
    uint32_t mins = rem % 60U;
    snprintf(buf, buf_sz, "%u-%02u:%02u", days, hrs, mins);
}

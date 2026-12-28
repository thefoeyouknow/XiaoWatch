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
static uint32_t cv_dwell_sec = 0U;
static int64_t  last_chg_tick_ms = 0;
static int64_t  last_awake_dec_ms = 0;
static int64_t  settle_until_epoch = 0;
static int64_t  settle_until_ms = 0;
static int64_t  prev_sample_epoch = 0;
static uint16_t prev_sample_soc_x10 = 0U;
static uint32_t accum_sec = 0U;
static int64_t  last_sleep_sample_epoch = 0;

/* v1 Round Display + 120-150 mAh LiPo IR compensation & filter constants */
#define PT_AWAKE_IR_COMP_MV     35U   /* Backlight + BLE active IR sag compensation */
#define PT_CHG_IR_OFFSET_MV     190U  /* ETA4054 charging polarization offset */
#define PT_BOOT_SETTLE_MS       120000LL /* 2 min post-boot / post-OTA sag guard */
#define PT_UNPLUG_SETTLE_MS     900000LL /* 15 min post-charge surface-charge guard */
#define PT_CV_THRESH_MV         4165U /* Constant-voltage ceiling threshold */
#define PT_CV_RESET_MV          4130U /* Hysteresis reset below CV */
#define PT_CV_FULL_DWELL_SEC    900U  /* 15 min at >=4.165 V => 100% full */
#define PT_CRIT_LOW_MV          3450U /* Bypass heavy damping near cutoff */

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
    int64_t now_ms = k_uptime_get();
    bool ext_pwr = vbus_active || charging;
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
            last_charge_soc_x10 = rested_valid ? rested_soc_x10 : raw_soc_x10;
            need_save = true;
        }
    }

    /*
     * Filtered monotonic SoC estimator:
     * 1) Plugged in (ext_pwr): anchor at pre-plug rested_soc_x10 instead of snapping to
     *    the +190 mV charging terminal voltage. Ramp smoothly upward (CC ~2.4%/min below
     *    85%, CV taper ~0.9%/min 85..99%), capped at 99% until CV dwell / CHG_PIN done.
     * 2) Discharging (!ext_pwr): strict monotonic downward tracking (eliminates OTA/load
     *    sag-then-recover bounces). Deep-sleep reads are true resting OCV (1/4 EMA, max
     *    -1.5% per 30s tick). Awake reads add +35 mV active-load IR compensation and are
     *    slew-limited (max -0.5%/min, frozen during 2-min post-boot/OTA settle) unless
     *    voltage hits critical low (<=3450 mV).
     */
    if (ext_pwr) {
        uint16_t comp_chg_mv = (batt_mv > PT_CHG_IR_OFFSET_MV)
                             ? (uint16_t)(batt_mv - PT_CHG_IR_OFFSET_MV)
                             : batt_mv;
        uint16_t chg_est_x10 = battery_mv_to_soc_x10(comp_chg_mv);

        if (!was_vbus) {
            was_vbus = true;
            if (!rested_valid) {
                /* Cold boot while already on USB: seed from IR-compensated voltage, cap 99% */
                rested_soc_x10 = (chg_est_x10 > 990U) ? 990U : chg_est_x10;
                rested_valid = true;
            }
            usb_start_soc_x10 = rested_soc_x10;
            usb_peak_soc_x10 = rested_soc_x10;
            usb_charge_done = false;
            cv_dwell_sec = 0U;
            last_chg_tick_ms = now_ms;
        } else {
            int64_t dt_ms = now_ms - last_chg_tick_ms;
            if (dt_ms < 0) dt_ms = 0;
            uint32_t dt_sec = (uint32_t)(dt_ms / 1000LL);
            if (dt_sec > 120U) dt_sec = 120U;

            if (dt_sec >= 5U) {
                last_chg_tick_ms = now_ms;

                if (batt_mv >= PT_CV_THRESH_MV) {
                    cv_dwell_sec += dt_sec;
                } else if (batt_mv < PT_CV_RESET_MV) {
                    cv_dwell_sec = 0U;
                }

                if ((!charging && batt_mv >= 4150U && cv_dwell_sec >= 60U) ||
                    (cv_dwell_sec >= PT_CV_FULL_DWELL_SEC) ||
                    (usb_start_soc_x10 >= 940U && cv_dwell_sec >= 180U)) {
                    usb_charge_done = true;
                }

                if (usb_charge_done) {
                    uint32_t step = (dt_sec * 10U + 5U) / 10U; /* +1%/10s to 100% */
                    if (step < 1U) step = 1U;
                    uint32_t next = (uint32_t)rested_soc_x10 + step;
                    rested_soc_x10 = (next > 1000U) ? 1000U : (uint16_t)next;
                } else if (batt_mv >= 3950U) {
                    uint32_t step;
                    if (rested_soc_x10 < 850U) {
                        /* CC phase: ~2.4%/min (up to ~3.0%/min if IR-compensated est is well ahead) */
                        uint32_t mult = (chg_est_x10 > rested_soc_x10 + 120U) ? 5U : 4U;
                        step = (dt_sec * mult + 5U) / 10U;
                    } else {
                        /* CV taper phase (85..99%): ~0.9%/min */
                        step = (dt_sec * 15U + 50U) / 100U;
                    }
                    if (step == 0U && dt_sec >= 15U) {
                        step = 1U;
                    }
                    uint32_t next = (uint32_t)rested_soc_x10 + step;
                    if (next > 990U) {
                        next = 990U; /* Hold at 99% until CV termination / dwell completes */
                    }
                    rested_soc_x10 = (uint16_t)next;
                }
            }
        }

        if (rested_soc_x10 > usb_peak_soc_x10) {
            usb_peak_soc_x10 = rested_soc_x10;
        }
        /* Pause discharge integration while on USB */
        prev_sample_epoch = 0;
        accum_sec = 0U;
    } else {
        if (was_vbus) {
            was_vbus = false;
            cv_dwell_sec = 0U;
            settle_until_ms = now_ms + PT_UNPLUG_SETTLE_MS;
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
                } else if (usb_peak_soc_x10 >= usb_start_soc_x10 + 20U) {
                    need_save = true;
                }
            } else if (usb_peak_soc_x10 >= usb_start_soc_x10 + 20U) {
                need_save = true;
            }
            usb_charge_done = false;
            prev_sample_epoch = 0;
            accum_sec = 0U;
        }

        bool in_settle = (now_ms < PT_BOOT_SETTLE_MS) ||
                         (settle_until_ms > 0 && now_ms < settle_until_ms) ||
                         (now_ep > 0 && now_ep < settle_until_epoch);

        if (!rested_valid) {
            /* True first boot ever with no NVS state: apply active IR compensation if awake */
            uint16_t init_mv = is_sleeping ? batt_mv : (uint16_t)(batt_mv + PT_AWAKE_IR_COMP_MV);
            if (init_mv > 4200U) init_mv = 4200U;
            rested_soc_x10 = battery_mv_to_soc_x10(init_mv);
            rested_valid = true;
            last_awake_dec_ms = now_ms;
        } else if (batt_mv <= PT_CRIT_LOW_MV) {
            /* Critical low battery: bypass heavy damping so low-battery alerts are prompt */
            if (raw_soc_x10 < rested_soc_x10) {
                rested_soc_x10 = (uint16_t)(((uint32_t)rested_soc_x10 * 3U + (uint32_t)raw_soc_x10 + 2U) / 4U);
            }
        } else if (is_sleeping) {
            /* Sleeping sample = true resting OCV (display + SPI + radio quiet) */
            if (now_ep > 0) {
                last_sleep_sample_epoch = now_ep;
            }
            if (!in_settle) {
                if (raw_soc_x10 < rested_soc_x10) {
                    /* Monotonic downward 1/4 EMA, slew-limited to -1.5% (15 x10) per 30s sleep tick */
                    uint16_t ema = (uint16_t)(((uint32_t)rested_soc_x10 * 3U + (uint32_t)raw_soc_x10 + 2U) / 4U);
                    uint16_t floor_x10 = (rested_soc_x10 > 15U) ? (uint16_t)(rested_soc_x10 - 15U) : 0U;
                    rested_soc_x10 = (ema < floor_x10) ? floor_x10 : ema;
                } else if (raw_soc_x10 >= rested_soc_x10 + 200U) {
                    /* >= +20% resting jump (e.g. battery physically swapped / charged while off) */
                    rested_soc_x10 = (uint16_t)(((uint32_t)rested_soc_x10 * 7U + (uint32_t)raw_soc_x10 + 4U) / 8U);
                }
                /* Otherwise hold steady: never bounce upward on battery after load recovery */
            }
        } else {
            /* Awake battery sample: add +35 mV active-load IR compensation and strictly slew-limit */
            uint16_t comp_mv = (uint16_t)(batt_mv + PT_AWAKE_IR_COMP_MV);
            if (comp_mv > 4200U) comp_mv = 4200U;
            uint16_t comp_soc_x10 = battery_mv_to_soc_x10(comp_mv);

            if (!in_settle && comp_soc_x10 < rested_soc_x10 &&
                (now_ms - last_awake_dec_ms) >= 60000LL) {
                /* Cap awake downward movement to at most -0.5% (5 x10) per minute */
                uint16_t diff = (uint16_t)(rested_soc_x10 - comp_soc_x10);
                uint16_t drop = (diff + 7U) / 8U;
                if (drop > 5U) drop = 5U;
                if (drop == 0U) drop = 1U;
                rested_soc_x10 = (rested_soc_x10 > drop) ? (uint16_t)(rested_soc_x10 - drop) : 0U;
                last_awake_dec_ms = now_ms;
            } else if (raw_soc_x10 >= rested_soc_x10 + 250U) {
                /* Huge upward jump while awake off-USB (fresh battery swapped while powered off) */
                rested_soc_x10 = (uint16_t)(((uint32_t)rested_soc_x10 * 7U + (uint32_t)raw_soc_x10 + 4U) / 8U);
            }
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

uint8_t power_track_get_soc_pct(void) {
    k_mutex_lock(&pt_lock, K_FOREVER);
    uint16_t soc_x10 = rested_valid ? rested_soc_x10 : battery_mv_to_soc_x10(latest_mv);
    uint8_t pct = (uint8_t)((soc_x10 + 5U) / 10U);
    if (pct > 100U) pct = 100U;
    k_mutex_unlock(&pt_lock);
    return pct;
}

bool power_track_is_full(void) {
    k_mutex_lock(&pt_lock, K_FOREVER);
    bool full = (was_vbus && (usb_charge_done || rested_soc_x10 >= 1000U));
    k_mutex_unlock(&pt_lock);
    return full;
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

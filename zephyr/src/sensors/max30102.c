/*
 * max30102.c - On-demand MAX30102 Optical Heart Rate & SpO2 Driver (I2C1 @ 0x57)
 *
 * Features:
 *   - Graceful boot-time PART_ID (0xFF == 0x15) auto-detection so watches without
 *     the sensor incur zero errors or power overhead.
 *   - Strict hardware shutdown (MODE_CFG = 0x80, <1 uA) whenever idle or sleeping.
 *   - Pure-integer DC removal, 3-sample smoothing, adaptive peak-interval BPM,
 *     and ratio-of-ratios SpO2 over 25-sample windows (zero FPU).
 *   - 45-second safety auto-stop timer so LEDs can never stay stuck on.
 */
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/logging/log.h>
#include <string.h>
#include <stdlib.h>

#include "max30102.h"
#include "watch_state.h"

LOG_MODULE_REGISTER(max30102, LOG_LEVEL_INF);

#define MAX30102_ADDR           0x57U
#define MAX30102_PART_ID_VAL    0x15U

#define REG_FIFO_WR_PTR         0x04U
#define REG_OVF_CNT             0x05U
#define REG_FIFO_RD_PTR         0x06U
#define REG_FIFO_DATA           0x07U
#define REG_FIFO_CFG            0x08U
#define REG_MODE_CFG            0x09U
#define REG_SPO2_CFG            0x0AU
#define REG_LED1_PA             0x0CU /* Red LED */
#define REG_LED2_PA             0x0DU /* IR LED */
#define REG_REV_ID              0xFEU
#define REG_PART_ID             0xFFU

#define CONTACT_IR_MIN          50000U
#define MAX_MEAS_DURATION_MS    45000LL
#define SPO2_WIN_SAMPLES        25U
#define IBI_MIN_MS              300LL   /* 200 BPM max */
#define IBI_MAX_MS              1500LL  /* 40 BPM min */

static const struct device *const i2c1_dev = DEVICE_DT_GET(DT_NODELABEL(i2c1));

static bool g_present = false;
static bool g_active = false;
static int64_t g_start_ms = 0;

/* DSP state (accessed only from sensor thread except wave buffer) */
static int32_t g_ir_dc = 0;
static int32_t g_red_dc = 0;
static int32_t g_ac_hist[3];
static uint8_t g_ac_idx = 0;
static int32_t g_prev_ac = 0;
static int32_t g_prev2_ac = 0;
static int32_t g_peak_env = 400;
static int64_t g_last_peak_ms = 0;
static uint32_t g_sample_idx = 0;
static uint32_t g_ibi_buf[4];
static uint8_t g_ibi_cnt = 0;
static uint8_t g_ibi_pos = 0;

/* SpO2 rolling window accumulators */
static uint32_t g_win_cnt = 0;
static int32_t g_ir_ac_min = 0, g_ir_ac_max = 0;
static int32_t g_red_ac_min = 0, g_red_ac_max = 0;
static uint64_t g_ir_dc_sum = 0, g_red_dc_sum = 0;
static uint8_t g_spo2_hist[3];
static uint8_t g_spo2_cnt = 0;
static uint8_t g_spo2_pos = 0;

/* Cached last valid values preserved across stop/start */
static uint8_t g_last_bpm = 0;
static uint8_t g_last_spo2 = 0;
static uint8_t g_last_conf = 0;
static int64_t g_last_meas_ms = 0;
static bool g_last_contact = false;

/* Normalized PPG waveform ring buffer (-100..+100) for UI sparkline */
static K_MUTEX_DEFINE(g_wave_lock);
static int8_t g_wave[MAX30102_WAVE_LEN];
static uint8_t g_wave_head = 0;

static void wave_clear(void) {
    k_mutex_lock(&g_wave_lock, K_FOREVER);
    memset(g_wave, 0, sizeof(g_wave));
    g_wave_head = 0;
    k_mutex_unlock(&g_wave_lock);
}

static void wave_push(int8_t v) {
    k_mutex_lock(&g_wave_lock, K_FOREVER);
    g_wave[g_wave_head] = v;
    g_wave_head = (uint8_t)((g_wave_head + 1U) % MAX30102_WAVE_LEN);
    k_mutex_unlock(&g_wave_lock);
}

void max30102_get_wave(int8_t out[MAX30102_WAVE_LEN]) {
    if (!out) return;
    k_mutex_lock(&g_wave_lock, K_FOREVER);
    for (uint8_t i = 0U; i < MAX30102_WAVE_LEN; i++) {
        out[i] = g_wave[(g_wave_head + i) % MAX30102_WAVE_LEN];
    }
    k_mutex_unlock(&g_wave_lock);
}

static void reset_dsp(void) {
    g_ir_dc = 0;
    g_red_dc = 0;
    memset(g_ac_hist, 0, sizeof(g_ac_hist));
    g_ac_idx = 0;
    g_prev_ac = 0;
    g_prev2_ac = 0;
    g_peak_env = 400;
    g_last_peak_ms = 0;
    g_sample_idx = 0;
    memset(g_ibi_buf, 0, sizeof(g_ibi_buf));
    g_ibi_cnt = 0;
    g_ibi_pos = 0;

    g_win_cnt = 0;
    g_ir_ac_min = g_ir_ac_max = 0;
    g_red_ac_min = g_red_ac_max = 0;
    g_ir_dc_sum = g_red_dc_sum = 0;
    memset(g_spo2_hist, 0, sizeof(g_spo2_hist));
    g_spo2_cnt = 0;
    g_spo2_pos = 0;

    g_last_contact = false;
    wave_clear();
}

static void publish_state(bool contact, bool measuring, uint8_t conf) {
    ws_hr_t st = {
        .present = g_present,
        .measuring = measuring,
        .contact = contact,
        .bpm = g_last_bpm,
        .spo2 = g_last_spo2,
        .confidence = conf,
        .measured_ms = g_last_meas_ms,
    };
    ws_set_hr(&st);
}

static int wr_reg(uint8_t reg, uint8_t val) {
    return i2c_reg_write_byte(i2c1_dev, MAX30102_ADDR, reg, val);
}

static int rd_reg(uint8_t reg, uint8_t *val) {
    return i2c_reg_read_byte(i2c1_dev, MAX30102_ADDR, reg, val);
}

int max30102_init(void) {
    if (!device_is_ready(i2c1_dev)) {
        g_present = false;
        g_active = false;
        LOG_WRN("[MAX30102] I2C1 not ready");
        publish_state(false, false, 0);
        return -ENODEV;
    }

    uint8_t part_id = 0;
    int err = rd_reg(REG_PART_ID, &part_id);
    if (err != 0 || part_id != MAX30102_PART_ID_VAL) {
        g_present = false;
        g_active = false;
        LOG_INF("[MAX30102] Not detected on I2C1 (0x57) [err=%d id=0x%02x]", err, part_id);
        publish_state(false, false, 0);
        return -ENODEV;
    }

    uint8_t rev_id = 0;
    (void)rd_reg(REG_REV_ID, &rev_id);

    /* Soft reset then immediately enter hardware shutdown (<1 uA) */
    (void)wr_reg(REG_MODE_CFG, 0x40U);
    k_msleep(10);
    (void)wr_reg(REG_LED1_PA, 0x00U);
    (void)wr_reg(REG_LED2_PA, 0x00U);
    (void)wr_reg(REG_MODE_CFG, 0x80U);

    g_present = true;
    g_active = false;
    LOG_INF("[MAX30102] Ready (part=0x%02x rev=0x%02x, shutdown mode)", part_id, rev_id);
    publish_state(false, false, g_last_conf);
    return 0;
}

bool max30102_is_present(void) {
    return g_present;
}

bool max30102_is_active(void) {
    return g_active;
}

int max30102_start(void) {
    if (!g_present || !device_is_ready(i2c1_dev)) {
        return -ENODEV;
    }

    reset_dsp();

    /* Reset FIFO pointers */
    int err = wr_reg(REG_FIFO_WR_PTR, 0x00U);
    err |= wr_reg(REG_OVF_CNT, 0x00U);
    err |= wr_reg(REG_FIFO_RD_PTR, 0x00U);

    /* FIFO: 4x sample averaging, rollover enabled, almost-full=17 */
    err |= wr_reg(REG_FIFO_CFG, 0x4FU);

    /* SpO2: 4096 nA ADC range, 100 Hz sample rate (25 Hz after 4x avg), 411 us 18-bit */
    err |= wr_reg(REG_SPO2_CFG, 0x27U);

    /* LED current: ~7.2 mA each (0x24 * 0.2 mA) */
    err |= wr_reg(REG_LED1_PA, 0x24U);
    err |= wr_reg(REG_LED2_PA, 0x24U);

    /* Dual Red + IR SpO2 mode */
    err |= wr_reg(REG_MODE_CFG, 0x03U);
    if (err != 0) {
        LOG_ERR("[MAX30102] Start failed (%d)", err);
        max30102_stop();
        return err;
    }

    g_active = true;
    g_start_ms = k_uptime_get();
    LOG_INF("[MAX30102] Started Red+IR sampling (45s safety timeout)");
    publish_state(false, true, 0);
    return 0;
}

void max30102_stop(void) {
    if (g_present && device_is_ready(i2c1_dev)) {
        (void)wr_reg(REG_LED1_PA, 0x00U);
        (void)wr_reg(REG_LED2_PA, 0x00U);
        (void)wr_reg(REG_MODE_CFG, 0x80U);
    }
    bool was_active = g_active;
    g_active = false;
    g_last_contact = false;
    if (was_active) {
        LOG_INF("[MAX30102] Stopped (hardware shutdown <1 uA)");
    }
    publish_state(false, false, g_last_conf);
}

static uint32_t avg_ibi_ms(void) {
    if (g_ibi_cnt == 0U) return 0U;
    uint32_t sum = 0U;
    for (uint8_t i = 0U; i < g_ibi_cnt; i++) {
        sum += g_ibi_buf[i];
    }
    return sum / g_ibi_cnt;
}

static uint8_t avg_spo2(void) {
    if (g_spo2_cnt == 0U) return 0U;
    uint32_t sum = 0U;
    for (uint8_t i = 0U; i < g_spo2_cnt; i++) {
        sum += g_spo2_hist[i];
    }
    return (uint8_t)(sum / g_spo2_cnt);
}

bool max30102_poll(void) {
    if (!g_present || !g_active || !device_is_ready(i2c1_dev)) {
        return false;
    }

    int64_t now_ms = k_uptime_get();
    if ((now_ms - g_start_ms) >= MAX_MEAS_DURATION_MS) {
        LOG_INF("[MAX30102] 45s safety timeout reached -> auto-stopping LEDs");
        ws_hr_request_measure(false);
        max30102_stop();
        return false;
    }

    uint8_t wr_ptr = 0, rd_ptr = 0;
    if (rd_reg(REG_FIFO_WR_PTR, &wr_ptr) != 0 || rd_reg(REG_FIFO_RD_PTR, &rd_ptr) != 0) {
        return false;
    }

    uint8_t avail = (uint8_t)((wr_ptr - rd_ptr) & 0x1FU);
    if (avail == 0U) {
        return false;
    }
    if (avail > 16U) {
        avail = 16U;
    }

    uint8_t fifo_reg = REG_FIFO_DATA;
    uint8_t raw_buf[16 * 6];
    if (i2c_write_read(i2c1_dev, MAX30102_ADDR, &fifo_reg, 1, raw_buf, (size_t)avail * 6U) != 0) {
        return false;
    }

    bool fresh_bpm = false;
    bool any_contact = false;
    bool state_dirty = false;

    for (uint8_t i = 0U; i < avail; i++) {
        const uint8_t *b = &raw_buf[i * 6U];
        uint32_t red = ((uint32_t)(b[0] & 0x03U) << 16) | ((uint32_t)b[1] << 8) | b[2];
        uint32_t ir  = ((uint32_t)(b[3] & 0x03U) << 16) | ((uint32_t)b[4] << 8) | b[5];

        if (ir < CONTACT_IR_MIN) {
            if (g_last_contact) {
                reset_dsp();
                state_dirty = true;
            }
            continue;
        }
        any_contact = true;

        /* Seed DC tracker immediately on contact acquisition */
        if (g_ir_dc == 0) {
            g_ir_dc = (int32_t)ir;
            g_red_dc = (int32_t)red;
        }
        g_ir_dc += ((int32_t)ir - g_ir_dc) >> 4;
        g_red_dc += ((int32_t)red - g_red_dc) >> 4;

        int32_t ir_ac_raw = (int32_t)ir - g_ir_dc;
        int32_t red_ac_raw = (int32_t)red - g_red_dc;

        /* 3-sample moving average for smooth AC pulse waveform */
        g_ac_hist[g_ac_idx] = ir_ac_raw;
        g_ac_idx = (uint8_t)((g_ac_idx + 1U) % 3U);
        int32_t ac = (g_ac_hist[0] + g_ac_hist[1] + g_ac_hist[2]) / 3;

        /* Adaptive peak envelope tracker */
        int32_t abs_ac = abs(ac);
        if (abs_ac > g_peak_env) {
            g_peak_env = abs_ac;
        } else {
            g_peak_env = (g_peak_env * 31 + abs_ac) >> 5;
        }
        if (g_peak_env < 180) {
            g_peak_env = 180;
        }

        /* Normalized waveform sample (-100..+100) */
        int32_t scaled = (ac * 90) / g_peak_env;
        if (scaled > 100) scaled = 100;
        if (scaled < -100) scaled = -100;
        wave_push((int8_t)scaled);

        /* Peak detection using sample timestamp (25 Hz -> 40 ms per sample) */
        int64_t sample_ms = (int64_t)g_sample_idx * 40LL;
        g_sample_idx++;

        int32_t ths = (g_peak_env * 55) / 100;
        if (ths < 140) ths = 140;

        if (g_prev_ac > g_prev2_ac && g_prev_ac >= ac && g_prev_ac > ths) {
            if (g_last_peak_ms > 0) {
                int64_t ibi = sample_ms - g_last_peak_ms;
                if (ibi >= IBI_MIN_MS && ibi <= IBI_MAX_MS) {
                    g_ibi_buf[g_ibi_pos] = (uint32_t)ibi;
                    g_ibi_pos = (uint8_t)((g_ibi_pos + 1U) % 4U);
                    if (g_ibi_cnt < 4U) {
                        g_ibi_cnt++;
                    }
                    uint32_t avg_ms = avg_ibi_ms();
                    if (avg_ms > 0U) {
                        uint32_t bpm = (60000U + avg_ms / 2U) / avg_ms;
                        if (bpm >= 40U && bpm <= 200U) {
                            g_last_bpm = (uint8_t)bpm;
                            g_last_conf = (uint8_t)(25U * g_ibi_cnt);
                            g_last_meas_ms = now_ms;
                            fresh_bpm = true;
                            state_dirty = true;
                        }
                    }
                }
            }
            g_last_peak_ms = sample_ms;
        }
        g_prev2_ac = g_prev_ac;
        g_prev_ac = ac;

        /* SpO2 ratio-of-ratios over 25-sample (1.0 s) window */
        if (g_win_cnt == 0U) {
            g_ir_ac_min = g_ir_ac_max = ir_ac_raw;
            g_red_ac_min = g_red_ac_max = red_ac_raw;
            g_ir_dc_sum = 0;
            g_red_dc_sum = 0;
        } else {
            if (ir_ac_raw < g_ir_ac_min) g_ir_ac_min = ir_ac_raw;
            if (ir_ac_raw > g_ir_ac_max) g_ir_ac_max = ir_ac_raw;
            if (red_ac_raw < g_red_ac_min) g_red_ac_min = red_ac_raw;
            if (red_ac_raw > g_red_ac_max) g_red_ac_max = red_ac_raw;
        }
        g_ir_dc_sum += (uint64_t)(g_ir_dc > 0 ? g_ir_dc : 1);
        g_red_dc_sum += (uint64_t)(g_red_dc > 0 ? g_red_dc : 1);
        g_win_cnt++;

        if (g_win_cnt >= SPO2_WIN_SAMPLES) {
            uint64_t ir_ac_pp = (uint64_t)(g_ir_ac_max - g_ir_ac_min);
            uint64_t red_ac_pp = (uint64_t)(g_red_ac_max - g_red_ac_min);
            uint64_t ir_dc_avg = g_ir_dc_sum / SPO2_WIN_SAMPLES;
            uint64_t red_dc_avg = g_red_dc_sum / SPO2_WIN_SAMPLES;

            if (ir_ac_pp > 120U && red_ac_pp > 40U && ir_dc_avg > 10000U && red_dc_avg > 10000U) {
                uint64_t num = red_ac_pp * ir_dc_avg * 1000ULL;
                uint64_t den = red_dc_avg * ir_ac_pp;
                if (den > 0U) {
                    uint32_t r_x1000 = (uint32_t)(num / den);
                    if (r_x1000 >= 300U && r_x1000 <= 1200U) {
                        int32_t sp = 110 - (int32_t)((25U * r_x1000 + 500U) / 1000U);
                        if (sp < 85) sp = 85;
                        if (sp > 100) sp = 100;
                        g_spo2_hist[g_spo2_pos] = (uint8_t)sp;
                        g_spo2_pos = (uint8_t)((g_spo2_pos + 1U) % 3U);
                        if (g_spo2_cnt < 3U) {
                            g_spo2_cnt++;
                        }
                        g_last_spo2 = avg_spo2();
                        g_last_meas_ms = now_ms;
                        state_dirty = true;
                    }
                }
            }
            g_win_cnt = 0U;
        }
    }

    if (any_contact != g_last_contact) {
        g_last_contact = any_contact;
        state_dirty = true;
    }

    /* Always bump UI generation while contact is active so live PPG waveform scrolls smoothly */
    if (state_dirty || any_contact) {
        publish_state(any_contact, true, g_last_conf);
    }

    return fresh_bpm;
}

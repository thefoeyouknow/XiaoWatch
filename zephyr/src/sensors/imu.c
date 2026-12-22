/*
 * imu.c - LSM6DS3TR-C (XIAO nRF52840 Sense onboard IMU) via raw I2C.
 *
 * Uses the chip's embedded hardware pedometer and hardware wake-up interrupt
 * on INT1 (P0.11) in Low-Power accelerometer mode (26 Hz, ~24 uA).
 *
 * Bus: i2c0 (SDA P0.07, SCL P0.27), addr 0x6A. Powered by the board's
 * "lsm6ds3tr-c-en" fixed regulator on P1.08 (needs CONFIG_REGULATOR=y).
 */
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/logging/log.h>
#include <stdlib.h>
#include "imu.h"
#include "watch_state.h"

LOG_MODULE_REGISTER(imu, LOG_LEVEL_INF);

#define REG_FUNC_CFG_ACCESS 0x01
#define REG_WHO_AM_I        0x0F
#define REG_CTRL1_XL        0x10
#define REG_CTRL2_G         0x11
#define REG_CTRL3_C         0x12
#define REG_CTRL6_C         0x15
#define REG_CTRL7_G         0x16
#define REG_CTRL10_C        0x19
#define REG_WAKE_UP_SRC     0x1B
#define REG_OUTX_L_XL       0x28
#define REG_STEP_COUNTER_L  0x4B
#define REG_TAP_CFG         0x58
#define REG_WAKE_UP_THS     0x5B
#define REG_WAKE_UP_DUR     0x5C
#define REG_MD1_CFG         0x5E

/* Embedded Functions Bank A registers (accessible when FUNC_CFG_ACCESS = 0x80) */
#define FUNC_CFG_EN_BANK_A  0x80
#define REG_PEDO_THS_MIN    0x0F  /* [7]=PEDO_FS (1=+/-4g, 62.5mg/LSB), [4:0]=THS_MIN */
#define REG_PEDO_DEB_REG    0x14  /* [7:3]=DEB_TIME (80ms/LSB), [2:0]=DEB_STEP (0..7) */

#define WHO_AM_I_VAL        0x6A

#define CTRL1_XL_26HZ_4G    0x28  /* ODR 26 Hz (pedometer minimum), +/-4 g (ST AN5130 wrist pedo) */
#define CTRL2_G_OFF         0x00  /* Gyro powered down (saves ~0.5 mA) */
#define CTRL3_C_BDU_INC     0x44  /* Block data update + register auto-increment */
#define CTRL3_C_SW_RESET    0x01
#define CTRL6_C_XL_LP_MODE  0x10  /* XL_HM_MODE = 1: Accelerometer Low-Power mode (~24 uA at 26Hz) */
#define CTRL7_G_LP_MODE     0x80  /* G_HM_MODE = 1: Gyro High-Performance disabled */
#define CTRL10_FUNC_EN      0x04
#define CTRL10_PEDO_RST     0x02
#define CTRL10_PEDO_EN      0x10

/* Wrist-tuned pedometer (AN5130/AN5040): +/-4g avoids wrist-swing clipping and sets
 * threshold above 1g gravity (19 * 62.5 mg = 1.1875 g) so gentle cart/hand-holding strides
 * still register, while requiring 7 consecutive rhythmic steps to filter desk/arm gestures. */
#define PEDO_THS_WRIST_4G   (0x80U | 19U)             /* 0x93: PEDO_FS=1 (+/-4g), THS_MIN=1.1875g */
#define PEDO_DEB_WRIST      ((13U << 3) | 6U)         /* 0x6E: DEB_TIME=1040ms, DEB_STEP=6 (7 steps) */

#define TAP_CFG_INTERRUPTS_EN 0x80 /* INTERRUPTS_ENABLE (bit 7) + slope filter (SLOPE_FDS=0) */
#define WAKE_UP_DUR_1SAMPLE   0x20 /* WAKE_DUR = 1 ODR (~38.5 ms sustained slope @ 26Hz) to filter bumps */
#define WAKE_UP_THS_125MG     0x02 /* 2 * (4g / 64) = 125.0 mg default slope threshold */
#define MD1_CFG_INT1_WU       0x20 /* Route hardware Wake-Up interrupt to INT1 (P0.11) */

#if DT_NODE_EXISTS(DT_NODELABEL(lsm6ds3tr_c))
static const struct i2c_dt_spec imu_i2c = I2C_DT_SPEC_GET(DT_NODELABEL(lsm6ds3tr_c));
static const struct gpio_dt_spec imu_int1 = GPIO_DT_SPEC_GET_OR(DT_NODELABEL(lsm6ds3tr_c), irq_gpios, {0});
static struct gpio_callback imu_int1_cb_data;
#define IMU_PRESENT 1
#else
#define IMU_PRESENT 0
#endif

static bool imu_ok;
static atomic_t imu_wake_pending = ATOMIC_INIT(0);
static uint8_t consecutive_untouched_imu = 0;
static int64_t imu_cooldown_until_ms = 0;
static int64_t last_untouched_imu_ms = 0;

static imu_wake_cal_t wake_cal = {
    .magic = IMU_WAKE_CAL_MAGIC,
    .version = IMU_WAKE_CAL_VER,
    .wake_ths = WAKE_UP_THS_125MG,
    .face_up_az_mg = -480,
    .min_z_lift_mg = 90,
    .min_net_shift_mg = 360,
};

static void clamp_wake_cal(imu_wake_cal_t *c) {
    c->magic = IMU_WAKE_CAL_MAGIC;
    c->version = IMU_WAKE_CAL_VER;
    if (c->wake_ths < 1U) c->wake_ths = 1U;
    if (c->wake_ths > 4U) c->wake_ths = 4U;
    if (c->face_up_az_mg < -680) c->face_up_az_mg = -680;
    if (c->face_up_az_mg > -360) c->face_up_az_mg = -360;
    if (c->min_z_lift_mg < 60)   c->min_z_lift_mg = 60;
    if (c->min_z_lift_mg > 200)  c->min_z_lift_mg = 200;
    if (c->min_net_shift_mg < 200) c->min_net_shift_mg = 200;
    if (c->min_net_shift_mg > 480) c->min_net_shift_mg = 480;
}

#if IMU_PRESENT
static int wr(uint8_t reg, uint8_t val) {
    return i2c_reg_write_byte_dt(&imu_i2c, reg, val);
}

static void imu_int1_isr(const struct device *dev, struct gpio_callback *cb, uint32_t pins) {
    ARG_UNUSED(dev);
    ARG_UNUSED(cb);
    ARG_UNUSED(pins);
    /* One-shot LEVEL wake IRQ: disarm immediately so a 38.5ms HIGH INT1 pulse cannot re-enter or latch PORT DETECT */
    gpio_pin_interrupt_configure_dt(&imu_int1, GPIO_INT_DISABLE);
    if (ws_is_sleeping() && ws_get_wrist_wake_en()) {
        atomic_set(&imu_wake_pending, 1);
        ws_notify_ui_wake();
    }
}
#endif

int imu_init(void) {
#if IMU_PRESENT
    if (!i2c_is_ready_dt(&imu_i2c)) {
        LOG_ERR("IMU I2C bus not ready");
        return -ENODEV;
    }

    uint8_t who = 0;
    int ret = -EIO;
    /* Regulator has a 3 ms startup delay; retry a few times */
    for (int i = 0; i < 5; i++) {
        ret = i2c_reg_read_byte_dt(&imu_i2c, REG_WHO_AM_I, &who);
        if (ret == 0) break;
        k_msleep(10);
    }
    if (ret != 0 || who != WHO_AM_I_VAL) {
        LOG_ERR("IMU not found (ret %d, WHO_AM_I 0x%02x)", ret, who);
        return -ENODEV;
    }

    wr(REG_CTRL3_C, CTRL3_C_SW_RESET);
    k_msleep(20);

    ret  = wr(REG_CTRL3_C, CTRL3_C_BDU_INC);
    ret |= wr(REG_CTRL2_G, CTRL2_G_OFF);
    ret |= wr(REG_CTRL6_C, CTRL6_C_XL_LP_MODE);
    ret |= wr(REG_CTRL7_G, CTRL7_G_LP_MODE);
    ret |= wr(REG_CTRL1_XL, CTRL1_XL_26HZ_4G);

    /* Program wrist-tuned pedometer threshold (+/-4g, 1.3125g) & debounce (8 steps) in Bank A */
    ret |= wr(REG_FUNC_CFG_ACCESS, FUNC_CFG_EN_BANK_A);
    ret |= wr(REG_PEDO_THS_MIN, PEDO_THS_WRIST_4G);
    ret |= wr(REG_PEDO_DEB_REG, PEDO_DEB_WRIST);
    ret |= wr(REG_FUNC_CFG_ACCESS, 0x00);

    ret |= wr(REG_CTRL10_C, CTRL10_FUNC_EN | CTRL10_PEDO_EN | CTRL10_PEDO_RST);
    k_msleep(5);
    ret |= wr(REG_CTRL10_C, CTRL10_FUNC_EN | CTRL10_PEDO_EN);

    /* Configure Hardware Wrist-Wake Interrupt on INT1 (P0.11) */
    ret |= wr(REG_TAP_CFG, TAP_CFG_INTERRUPTS_EN);
    ret |= wr(REG_WAKE_UP_DUR, WAKE_UP_DUR_1SAMPLE);
    ret |= wr(REG_WAKE_UP_THS, wake_cal.wake_ths);
    ret |= wr(REG_MD1_CFG, MD1_CFG_INT1_WU);

    if (ret != 0) {
        LOG_ERR("IMU configuration failed");
        return -EIO;
    }

    if (imu_int1.port && device_is_ready(imu_int1.port)) {
        gpio_pin_configure_dt(&imu_int1, GPIO_INPUT);
        gpio_init_callback(&imu_int1_cb_data, imu_int1_isr, BIT(imu_int1.pin));
        gpio_add_callback(imu_int1.port, &imu_int1_cb_data);
        gpio_pin_interrupt_configure_dt(&imu_int1, GPIO_INT_DISABLE);
    }

    imu_ok = true;
    LOG_INF("LSM6DS3TR-C ready: 26Hz +/-4g LP, wrist pedo (ths=0x%02x deb=0x%02x) + INT1 wake",
            PEDO_THS_WRIST_4G, PEDO_DEB_WRIST);
    return 0;
#else
    LOG_WRN("No IMU in devicetree (build for xiao_ble/nrf52840/sense)");
    return -ENODEV;
#endif
}

bool imu_is_ok(void) {
    return imu_ok;
}

int imu_read_steps(uint16_t *steps) {
#if IMU_PRESENT
    if (!imu_ok) return -ENODEV;
    uint8_t buf[2];
    int ret = i2c_burst_read_dt(&imu_i2c, REG_STEP_COUNTER_L, buf, 2);
    if (ret == 0) {
        *steps = (uint16_t)(buf[0] | (buf[1] << 8));
    }
    return ret;
#else
    return -ENODEV;
#endif
}

int imu_reset_steps(void) {
#if IMU_PRESENT
    if (!imu_ok) return -ENODEV;
    int ret = wr(REG_CTRL10_C, CTRL10_FUNC_EN | CTRL10_PEDO_EN | CTRL10_PEDO_RST);
    k_msleep(2);
    ret |= wr(REG_CTRL10_C, CTRL10_FUNC_EN | CTRL10_PEDO_EN);
    return ret;
#else
    return -ENODEV;
#endif
}

int imu_read_accel_mg(int16_t *x, int16_t *y, int16_t *z) {
#if IMU_PRESENT
    if (!imu_ok) return -ENODEV;
    uint8_t buf[6];
    int ret = i2c_burst_read_dt(&imu_i2c, REG_OUTX_L_XL, buf, 6);
    if (ret != 0) return ret;
    /* +/-4 g full scale: 0.122 mg/LSB -> raw * 122 / 1000 */
    *x = (int16_t)(((int32_t)(int16_t)(buf[0] | (buf[1] << 8)) * 122) / 1000);
    *y = (int16_t)(((int32_t)(int16_t)(buf[2] | (buf[3] << 8)) * 122) / 1000);
    *z = (int16_t)(((int32_t)(int16_t)(buf[4] | (buf[5] << 8)) * 122) / 1000);
    return 0;
#else
    return -ENODEV;
#endif
}

void imu_enable_wake_irq(bool enable) {
#if IMU_PRESENT
    if (!imu_int1.port || !device_is_ready(imu_int1.port)) {
        return;
    }

    if (!enable || !imu_ok || !ws_get_wrist_wake_en()) {
        gpio_pin_interrupt_configure_dt(&imu_int1, GPIO_INT_DISABLE);
        atomic_set(&imu_wake_pending, 0);
        return;
    }

    atomic_set(&imu_wake_pending, 0);
    uint8_t src = 0;
    (void)i2c_reg_read_byte_dt(&imu_i2c, REG_WAKE_UP_SRC, &src);

    /* Wait briefly if an earlier 38.5ms INT1 pulse is still HIGH before arming LEVEL_ACTIVE */
    for (int i = 0; i < 10; i++) {
        if (gpio_pin_get_dt(&imu_int1) <= 0) {
            break;
        }
        k_msleep(5);
    }

    gpio_pin_interrupt_configure_dt(&imu_int1, GPIO_INT_LEVEL_ACTIVE);
#else
    ARG_UNUSED(enable);
#endif
}

void imu_note_sleep_enter(bool was_untouched_imu_wake) {
    int64_t now = k_uptime_get();
    if (was_untouched_imu_wake) {
        if (last_untouched_imu_ms > 0 && (now - last_untouched_imu_ms) > 300000LL) {
            consecutive_untouched_imu = 1U;
        } else if (consecutive_untouched_imu < 10U) {
            consecutive_untouched_imu++;
        }
        last_untouched_imu_ms = now;
        int64_t cd_ms = 10000LL;
        if (consecutive_untouched_imu >= 4U) {
            cd_ms = 60000LL;
        } else if (consecutive_untouched_imu == 3U) {
            cd_ms = 45000LL;
        } else if (consecutive_untouched_imu == 2U) {
            cd_ms = 25000LL;
        }
        imu_cooldown_until_ms = now + cd_ms;
    } else {
        consecutive_untouched_imu = 0;
        imu_cooldown_until_ms = 0;
        last_untouched_imu_ms = 0;
    }
}

bool imu_check_wake_gesture(void) {
#if IMU_PRESENT
    if (!atomic_cas(&imu_wake_pending, 1, 0)) {
        return false;
    }
    if (!imu_ok || !ws_get_wrist_wake_en()) {
        return false;
    }

    uint8_t src = 0;
    (void)i2c_reg_read_byte_dt(&imu_i2c, REG_WAKE_UP_SRC, &src);

    if (imu_cooldown_until_ms > 0 && k_uptime_get() < imu_cooldown_until_ms) {
        ws_record_imu_filtered();
        if (ws_is_sleeping()) {
            imu_enable_wake_irq(true);
        }
        return false;
    }

    /*
     * Orientation-aware wrist-raise qualifier (calibrated for XIAO Sense on Round Display):
     *   The XIAO nRF52840 Sense mounts component-side-down behind the display glass, so:
     *     - Display FACE-UP (viewing angle): az is NEGATIVE (-560..-1000 mg)
     *     - Display FACE-DOWN (inside sleeve / arm resting): az is POSITIVE (+300..+1000 mg)
     *   Requires BOTH a real lift/shift AND 2 consecutive steady face-up samples (8 x 70 ms)
     *   so hover-angle wobble and walking arm swings are rejected cleanly.
     */
    int16_t x0 = 0, y0 = 0, z0 = 0;
    bool have_init = (imu_read_accel_mg(&x0, &y0, &z0) == 0);
    int16_t prev_x = x0, prev_y = y0, prev_z = z0;
    int32_t last_delta = 0;
    uint8_t steady_up_hits = 0;
    bool qualified = false;

    int16_t last_az = z0;
    int32_t max_zl = 0, max_sh = 0;

    for (int step = 0; step < 8; step++) {
        k_msleep(70);
        int16_t ax = 0, ay = 0, az = 0;
        if (imu_read_accel_mg(&ax, &ay, &az) != 0) {
            break;
        }
        int32_t step_delta = have_init
                                 ? (abs(ax - prev_x) + abs(ay - prev_y) + abs(az - prev_z))
                                 : 0;
        int32_t net_shift = have_init
                                ? (abs(ax - x0) + abs(ay - y0) + abs(az - z0))
                                : 0;
        int32_t z_lift = (int32_t)z0 - (int32_t)az;
        last_az = az;
        if (z_lift > max_zl) max_zl = z_lift;
        if (net_shift > max_sh) max_sh = net_shift;

        if (az <= wake_cal.face_up_az_mg && step_delta <= 280) {
            steady_up_hits++;
        } else {
            steady_up_hits = 0;
        }

        if (steady_up_hits >= 2U) {
            /*
             * INT1 fires ~40-100ms AFTER the lift begins, so z0 may already be mid-swing.
             * Accept either:
             *   1) Clear rotation from below viewing angle into steady face-up, OR
             *   2) Already-tilted deliberate check (disabled once driving chatter >= 3 untouched wakes).
             */
            bool rotated_up = (!have_init || (z0 > wake_cal.face_up_az_mg + 80 && z_lift >= wake_cal.min_z_lift_mg));
            bool deliberate_check = (consecutive_untouched_imu < 3U && have_init &&
                                     z0 <= wake_cal.face_up_az_mg + 80 &&
                                     az <= (wake_cal.face_up_az_mg - 80) &&
                                     z_lift >= wake_cal.min_z_lift_mg &&
                                     net_shift >= ((wake_cal.min_net_shift_mg * 3) / 4) &&
                                     step_delta <= 220);
            if (rotated_up || deliberate_check) {
                prev_x = ax; prev_y = ay; prev_z = az; last_delta = step_delta;
                qualified = true;
                break;
            }
        }
        prev_x = ax;
        prev_y = ay;
        prev_z = az;
        last_delta = step_delta;
    }

    if (!qualified) {
        ws_record_imu_filtered();
        LOG_INF("[IMU] Filtered (ths=%u z0=%d az=%d zl=%d sh=%d)",
                wake_cal.wake_ths, z0, last_az, max_zl, max_sh);
        if (ws_is_sleeping()) {
            imu_enable_wake_irq(true);
        }
        return false;
    }

    LOG_INF("[IMU] Wake qualified (z0=%d -> x=%d y=%d z=%d d=%d)",
            z0, prev_x, prev_y, prev_z, last_delta);
    return true;
#else
    return false;
#endif
}

void imu_get_wake_cal(imu_wake_cal_t *out) {
    if (out) {
        *out = wake_cal;
    }
}

void imu_set_wake_cal(const imu_wake_cal_t *cal) {
    if (!cal) return;
    imu_wake_cal_t next = *cal;
    clamp_wake_cal(&next);
    wake_cal = next;
#if IMU_PRESENT
    if (imu_ok) {
        (void)wr(REG_WAKE_UP_THS, wake_cal.wake_ths);
    }
#endif
    LOG_INF("[IMU] Wake cal: ths=%u (%umg) az<=%dmg lift>=%d shift>=%d",
            wake_cal.wake_ths, (unsigned)wake_cal.wake_ths * 62U,
            wake_cal.face_up_az_mg, wake_cal.min_z_lift_mg, wake_cal.min_net_shift_mg);
}

void imu_reset_wake_cal(void) {
    imu_wake_cal_t def = {
        .magic = IMU_WAKE_CAL_MAGIC,
        .version = IMU_WAKE_CAL_VER,
        .wake_ths = WAKE_UP_THS_125MG,
        .face_up_az_mg = -480,
        .min_z_lift_mg = 90,
        .min_net_shift_mg = 360,
    };
    imu_set_wake_cal(&def);
}

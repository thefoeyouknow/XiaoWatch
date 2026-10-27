/*
 * imu.c - LSM6DS3TR-C (XIAO nRF52840 Sense onboard IMU) via raw I2C.
 *
 * Uses the chip's embedded hardware pedometer so steps are counted with the
 * MCU asleep. Bypasses the Zephyr lsm6dsl sensor driver (no pedometer channel).
 *
 * Bus: i2c0 (SDA P0.07, SCL P0.27), addr 0x6A. Powered by the board's
 * "lsm6ds3tr-c-en" fixed regulator on P1.08 (needs CONFIG_REGULATOR=y).
 */
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/logging/log.h>
#include "imu.h"

LOG_MODULE_REGISTER(imu, LOG_LEVEL_INF);

#define REG_WHO_AM_I        0x0F
#define REG_CTRL1_XL        0x10
#define REG_CTRL2_G         0x11
#define REG_CTRL3_C         0x12
#define REG_CTRL10_C        0x19
#define REG_OUTX_L_XL       0x28
#define REG_STEP_COUNTER_L  0x4B

#define WHO_AM_I_VAL        0x6A

#define CTRL1_XL_26HZ_2G    0x20  /* ODR 26 Hz (pedometer minimum), +/-2 g */
#define CTRL2_G_OFF         0x00  /* Gyro powered down (saves ~0.5 mA) */
#define CTRL3_C_BDU_INC     0x44  /* Block data update + register auto-increment */
#define CTRL3_C_SW_RESET    0x01
#define CTRL10_FUNC_EN      0x04
#define CTRL10_PEDO_RST     0x02
#define CTRL10_PEDO_EN      0x10

#if DT_NODE_EXISTS(DT_NODELABEL(lsm6ds3tr_c))
static const struct i2c_dt_spec imu_i2c = I2C_DT_SPEC_GET(DT_NODELABEL(lsm6ds3tr_c));
#define IMU_PRESENT 1
#else
#define IMU_PRESENT 0
#endif

static bool imu_ok;

#if IMU_PRESENT
static int wr(uint8_t reg, uint8_t val) {
    return i2c_reg_write_byte_dt(&imu_i2c, reg, val);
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
    ret |= wr(REG_CTRL1_XL, CTRL1_XL_26HZ_2G);
    ret |= wr(REG_CTRL10_C, CTRL10_FUNC_EN | CTRL10_PEDO_EN | CTRL10_PEDO_RST);
    k_msleep(5);
    ret |= wr(REG_CTRL10_C, CTRL10_FUNC_EN | CTRL10_PEDO_EN);
    if (ret != 0) {
        LOG_ERR("IMU configuration failed");
        return -EIO;
    }

    imu_ok = true;
    LOG_INF("LSM6DS3TR-C ready: accel 26Hz, hardware pedometer enabled");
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
    /* +/-2 g full scale: 0.061 mg/LSB -> raw * 61 / 1000 */
    *x = (int16_t)(((int32_t)(int16_t)(buf[0] | (buf[1] << 8)) * 61) / 1000);
    *y = (int16_t)(((int32_t)(int16_t)(buf[2] | (buf[3] << 8)) * 61) / 1000);
    *z = (int16_t)(((int32_t)(int16_t)(buf[4] | (buf[5] << 8)) * 61) / 1000);
    return 0;
#else
    return -ENODEV;
#endif
}

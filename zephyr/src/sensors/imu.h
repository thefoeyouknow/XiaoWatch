#ifndef IMU_H
#define IMU_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int imu_init(void);
bool imu_is_ok(void);
/* Hardware pedometer step count since last reset */
int imu_read_steps(uint16_t *steps);
int imu_reset_steps(void);
/* Acceleration in milli-g */
int imu_read_accel_mg(int16_t *x, int16_t *y, int16_t *z);
/* Arm/disarm low-power one-shot INT1 level wake interrupt for sleep */
void imu_enable_wake_irq(bool enable);
/* Qualify pending INT1 wrist-wake event in thread context */
bool imu_check_wake_gesture(void);
/* Record sleep entry so consecutive untouched IMU wakes apply an escalating cooldown */
void imu_note_sleep_enter(bool was_untouched_imu_wake);

#define IMU_WAKE_CAL_MAGIC 0x58574943UL /* "XWIC" */
#define IMU_WAKE_CAL_VER   2U

typedef struct __packed {
    uint32_t magic;
    uint8_t  version;
    uint8_t  wake_ths;          /* REG_WAKE_UP_THS: 1..4 (62.5mg/LSB -> 62.5..250 mg) */
    int16_t  face_up_az_mg;     /* Steady face-up az threshold (-680..-360 mg) */
    int16_t  min_z_lift_mg;     /* Min z_lift for deliberate check (60..200 mg) */
    int16_t  min_net_shift_mg;  /* Min net_shift for deliberate check (200..480 mg) */
} imu_wake_cal_t;

void imu_get_wake_cal(imu_wake_cal_t *out);
void imu_set_wake_cal(const imu_wake_cal_t *cal);
void imu_reset_wake_cal(void);

#ifdef __cplusplus
}
#endif

#endif /* IMU_H */

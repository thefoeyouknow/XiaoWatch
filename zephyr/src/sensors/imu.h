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

#ifdef __cplusplus
}
#endif

#endif /* IMU_H */

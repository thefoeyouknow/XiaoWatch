#ifndef BATTERY_H
#define BATTERY_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

int battery_init(void);
int battery_read(uint16_t *voltage_mv, uint8_t *soc_pct);
uint16_t battery_mv_to_soc_x10(uint16_t batt_mv); /* 0..1000 (0.0%..100.0% via 21-pt 5% LiPo OCV LUT) */
bool battery_is_charging(void);

#ifdef __cplusplus
}
#endif

#endif /* BATTERY_H */

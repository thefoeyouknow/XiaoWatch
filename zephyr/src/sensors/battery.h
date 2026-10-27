#ifndef BATTERY_H
#define BATTERY_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

int battery_init(void);
int battery_read(uint16_t *voltage_mv, uint8_t *soc_pct);
bool battery_is_charging(void);

#ifdef __cplusplus
}
#endif

#endif /* BATTERY_H */

#ifndef BLE_NUS_H
#define BLE_NUS_H

#include <zephyr/types.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ble_nus_received_cb_t)(const uint8_t *data, size_t len);

int ble_nus_init(ble_nus_received_cb_t rx_callback);
int ble_nus_send(const uint8_t *data, size_t len);
bool ble_nus_is_connected(void);
void ble_nus_set_low_power_adv(bool low_power);
void ble_nus_set_enabled(bool enable);
bool ble_nus_is_enabled(void);

#ifdef __cplusplus
}
#endif

#endif /* BLE_NUS_H */

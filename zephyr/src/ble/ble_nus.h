#ifndef BLE_NUS_H
#define BLE_NUS_H

#include <zephyr/types.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ble_nus_received_cb_t)(const uint8_t *data, size_t len);

int ble_nus_init(ble_nus_received_cb_t rx_callback);
int ble_nus_send(const uint8_t *data, size_t len);
bool ble_nus_is_connected(void);

#ifdef __cplusplus
}
#endif

#endif /* BLE_NUS_H */

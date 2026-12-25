#ifndef GADGETBRIDGE_H
#define GADGETBRIDGE_H

#include <zephyr/types.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XW_FW_VERSION "2.2.2"

typedef struct {
    char sender[64];
    char title[64];
    char body[128];
    uint32_t id;
} gb_notification_t;

typedef void (*gb_notif_cb_t)(const gb_notification_t *notif);

void gadgetbridge_init(gb_notif_cb_t notif_cb);
void gadgetbridge_process_rx(const uint8_t *data, size_t len);

void gadgetbridge_tx_status(int battery_pct, bool charging);
void gadgetbridge_tx_version(void);
int  gadgetbridge_tx_activity(uint32_t step_delta);
int  gadgetbridge_tx_hr(uint8_t bpm, uint8_t spo2);
void gadgetbridge_tx_music_cmd(const char *command);
void gadgetbridge_tx_notify_action(uint32_t id, const char *action);
void gadgetbridge_tx_find_phone(bool ring);
void gadgetbridge_tx_call_action(const char *action);
void gadgetbridge_tx_force_calendar_sync(void);

/* Optional historical health sync (actfetch): bind wakeup sem & service pending fetches from ble_thread */
struct k_sem;
void gadgetbridge_set_actfetch_sem(struct k_sem *sem);
void gadgetbridge_service_actfetch(void);

#ifdef __cplusplus
}
#endif

#endif /* GADGETBRIDGE_H */

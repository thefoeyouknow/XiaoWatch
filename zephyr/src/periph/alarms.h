/*
 * alarms.h - 3-Slot NVS-Persisted Alarm Engine with +5 min Snooze & Deep-Sleep Wake
 */
#ifndef ALARMS_H
#define ALARMS_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ALARM_COUNT         3U
#define XW_ALARM_MAGIC      0x5857414CUL /* "XWAL" */
#define XW_ALARM_VER        1U
#define ALARM_SNOOZE_SEC    300U         /* +5 minutes */
#define ALARM_TIMEOUT_SEC   60U          /* Auto-stop ringing after 60s unattended */

typedef struct __packed {
    uint8_t hour;    /* 0..23 */
    uint8_t min;     /* 0..59 */
    uint8_t enabled; /* 0/1 */
    uint8_t repeat;  /* 0 = Once (auto-disables), 1 = Daily */
} xw_alarm_t;

typedef struct __packed {
    uint32_t   magic;
    uint8_t    version;
    uint8_t    pad[3];
    xw_alarm_t items[ALARM_COUNT];
} alarm_nvs_blob_t;

typedef struct {
    bool    ringing;
    bool    from_snooze;
    bool    is_test;
    bool    snooze_active;
    uint8_t alarm_idx;
    uint8_t hour;
    uint8_t min;
    uint8_t snooze_rem_min;
} alarm_ring_state_t;

void alarms_get(uint8_t idx, xw_alarm_t *out);
void alarms_set(uint8_t idx, uint8_t hour, uint8_t min, bool enabled, bool repeat);
bool alarms_toggle(uint8_t idx);

/* Poll from sensor thread (1s awake / 30s deep sleep). Returns true if newly triggered. */
bool alarms_check_tick(const struct tm *now);

/* Trigger a live preview ring without mutating a Once alarm's enabled flag. */
void alarms_trigger_test(uint8_t idx);

/* Snooze (+5 min) or dismiss active alarm. */
void alarms_snooze(void);
void alarms_dismiss(void);

bool alarms_is_ringing(void);
void alarms_get_ring_state(alarm_ring_state_t *out);
uint32_t alarms_get_gen(void);

/* Format short launcher subtitle ("7:00 AM", "Snooze 4m", "Off"). */
void alarms_format_summary(char *buf, size_t len, bool is_12h);

/* Format a single alarm time ("7:00 AM" or "07:00"). */
void alarms_format_time(uint8_t hour, uint8_t min, bool is_12h, char *buf, size_t len);

/* NVS export/restore hooks called by slot_mode.c ("xw/alm"). */
void alarms_export_nvs(alarm_nvs_blob_t *out);
void alarms_restore_nvs(const alarm_nvs_blob_t *in);

#ifdef __cplusplus
}
#endif

#endif /* ALARMS_H */

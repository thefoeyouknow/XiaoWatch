/*
 * slot_mode.h - MicroSD Slot Mode Manager (SD Card + USB MSC vs uSonicSD Haptic/Audio)
 *               + NVS Settings Persistence
 */
#ifndef SLOT_MODE_H
#define SLOT_MODE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SLOT_MODE_SD_CARD   = 0, /* microSD on SPI3 (CS=D2, MISO=D9) + USB CDC+MSC composite */
    SLOT_MODE_USONIC_SD = 1, /* uSonicSD Haptic (D2/PWM1) + Audio (D9/PWM2) + AMP_SD (P0.09) */
} slot_mode_t;

/*
 * Initialize NVS settings, load persisted preferences into watch_state,
 * configure D2/D9/NFC1/SPI3/PWM1/PWM2 for the active slot mode,
 * and bring up USB Device Stack Next (CDC-only or CDC+MSC).
 * Call once at the start of main().
 */
int slot_mode_init(void);

/* Active slot mode for this boot session. */
slot_mode_t slot_mode_get_active(void);

/* True if microSD initialized cleanly in SD Card mode; optionally writes capacity in MB. */
bool slot_mode_is_sd_ready(uint32_t *size_mb_out);

/* Retry initializing the microSD card (no-op in uSonicSD mode). Returns true if ready. */
bool slot_mode_retry_sd(void);

/* True when 5V USB VBUS is currently attached. */
bool slot_mode_usb_vbus_active(void);

/*
 * Call right after SPI3 is resumed from PM_DEVICE_ACTION_SUSPEND:
 * re-attaches P1.14 (D9) to SPIM3 MISO in SD Card mode, or keeps it detached in uSonicSD mode.
 */
void slot_mode_on_spi3_resumed(void);

/* Schedule a debounced (1s) NVS write of all current watch settings. */
void slot_mode_schedule_save(void);

/* Schedule a debounced (30s) NVS write of today's step count & hourly history. */
void slot_mode_schedule_steps_save(void);

/* Synchronously persist today's steps to NVS immediately (e.g. before reboot/DFU). */
void slot_mode_save_steps_now(void);

/* Schedule / flush NVS write of the 5-day rolling power/uptime tracker ("xw/batt"). */
void slot_mode_schedule_power_save(void);
void slot_mode_save_power_now(void);

/* Schedule / flush NVS write of the 3-slot alarm list ("xw/alm"). */
void slot_mode_schedule_alarms_save(void);
void slot_mode_save_alarms_now(void);

/* Schedule NVS write of calibrated IMU wrist-wake thresholds ("xw/imucal"). */
void slot_mode_schedule_imucal_save(void);

/*
 * Persist new slot mode immediately to NVS, cleanly shut down USB, and reboot (~250 ms)
 * so GPIO/SPI/PWM muxing and Windows USB descriptors re-enumerate cleanly.
 */
void slot_mode_request_switch(slot_mode_t new_mode);

/*
 * Reboot directly into Adafruit nRF52 UF2 bootloader (XIAO-BOOT / XIAO-SENSE)
 * via GPREGRET = 0x57 + cold reset. Triggered by 1200-baud USB touch or Settings DFU button.
 */
void slot_mode_enter_dfu(void);

/*
 * Reboot directly into Adafruit nRF52 BLE OTA DFU mode (AdaDFU) via GPREGRET = 0xA8 + cold reset.
 * Triggered remotely by {"t":"xw_ota"} over BLE NUS.
 */
void slot_mode_enter_ota_dfu(void);

#ifdef __cplusplus
}
#endif

#endif /* SLOT_MODE_H */

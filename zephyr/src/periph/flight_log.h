/*
 * flight_log.h - Persistent SD Card Flight Recorder (/SD:/WATCH.LOG) +
 *                Retained .noinit Crash/Hang Breadcrumbs + Hardware Watchdog
 *
 * Safe USB MSC handoff:
 *   - On battery in SD mode, mounts /SD: ONLY for the ~15 ms append+sync+unmount burst.
 *   - Before USB enables MSC (VBUS_READY), flight_log_usb_acquire() flushes any pending
 *     lines and locks out FatFS so Windows owns the FAT32 volume with zero corruption.
 *   - After USB unplug (VBUS_REMOVED), flight_log_usb_release() re-enables SD flushing.
 */
#ifndef FLIGHT_LOG_H
#define FLIGHT_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FL_STAGE_BOOT = 0,
    FL_STAGE_AWAKE,
    FL_STAGE_SLEEP_ENTER,
    FL_STAGE_SLEEP_DISP_OFF,
    FL_STAGE_SLEEP_SPI_OFF,
    FL_STAGE_SLEEP_LOOP,
    FL_STAGE_WAKE_SPI_ON,
    FL_STAGE_WAKE_DISP_ON,
    FL_STAGE_WAKE_LVGL,
    FL_STAGE_WAKE_DONE,
    FL_STAGE_SD_FLUSH,
} flight_stage_t;

/* Initialize retained .noinit diagnostics, log previous reset/fault info, and start WDT0. */
void flight_log_init(uint32_t resetreas);

/* Update retained breadcrumb stage & live diagnostics (fast, RAM-only). */
void flight_log_set_stage(flight_stage_t stage);
void flight_log_update_diag(uint16_t batt_mv, uint8_t tch_pin, uint8_t imu_pin, uint32_t sleep_ticks);

/* Feed hardware watchdog (call from ui_thread while awake and every 5s in sleep loop). */
void flight_log_wdt_feed(void);

/* Append a timestamped line to RAM staging buffer (and COM console if DTR active). */
void flight_log_printf(const char *fmt, ...);

/* Return bytes currently queued in the RAM staging buffer. */
size_t flight_log_pending_bytes(void);

/*
 * Flush RAM staging buffer to /SD:/WATCH.LOG (mount -> append -> sync -> close -> unmount).
 * If allow_spi_wake is true, temporarily resumes SPI3 for the flush and re-suspends it after.
 * Safe no-op in uSonicSD mode or while USB owns the SD card.
 */
void flight_log_flush_sd(bool allow_spi_wake);

/* Call BEFORE usbd_enable() on VBUS_READY: final flush to SD and lock out FatFS. */
void flight_log_usb_acquire(void);

/* Call AFTER usbd_disable() on VBUS_REMOVED: re-allow battery FatFS flushes. */
void flight_log_usb_release(void);

/*
 * Run a short synchronous FatFS operation against the shared /SD: mount under fl_sd_lock.
 * Reuses the single FATFS volume (zero extra static RAM) and respects USB MSC ownership.
 * Returns -EBUSY if USB owns the SD card, -ENODEV in uSonicSD mode or if no SD card is ready.
 */
typedef int (*flight_sd_op_t)(void *ctx);
int flight_log_sd_exec(flight_sd_op_t op, void *ctx);

#ifdef __cplusplus
}
#endif

#endif /* FLIGHT_LOG_H */

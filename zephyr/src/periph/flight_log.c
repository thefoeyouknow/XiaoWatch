/*
 * flight_log.c - SD Flight Recorder (/SD:/WATCH.LOG), Retained .noinit Crash Breadcrumbs,
 *                and 45s Hardware Watchdog (WDT0) for XiaoWatch.
 */
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/fs/fs.h>
#include <zephyr/pm/device.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/logging/log.h>
#include <ff.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "flight_log.h"
#include "health_log.h"
#include "slot_mode.h"
#include "watch_state.h"

LOG_MODULE_REGISTER(flight_log, LOG_LEVEL_INF);

/* ============================================================================
 * Retained .noinit SRAM Record (survives WDT / Fault / Soft Reset)
 * ============================================================================ */
#define FL_NOINIT_MAGIC 0x5857464CUL /* "XWFL" */

typedef struct {
    uint32_t magic;
    uint32_t boot_seq;
    uint32_t last_stage;
    int64_t  last_uptime_ms;
    uint16_t last_batt_mv;
    uint8_t  last_tch_pin;
    uint8_t  last_imu_pin;
    uint32_t sleep_ticks;
    uint32_t fault_valid;
    uint32_t fault_reason;
    uint32_t fault_pc;
    uint32_t fault_lr;
    char     fault_thr[16];
} flight_noinit_t;

static __noinit flight_noinit_t g_noinit;

static const char *stage_name(uint32_t s) {
    switch ((flight_stage_t)s) {
    case FL_STAGE_BOOT:           return "BOOT";
    case FL_STAGE_AWAKE:          return "AWAKE";
    case FL_STAGE_SLEEP_ENTER:    return "SLEEP_ENTER";
    case FL_STAGE_SLEEP_DISP_OFF: return "SLEEP_DISP_OFF";
    case FL_STAGE_SLEEP_SPI_OFF:  return "SLEEP_SPI_OFF";
    case FL_STAGE_SLEEP_LOOP:     return "SLEEP_LOOP";
    case FL_STAGE_WAKE_SPI_ON:    return "WAKE_SPI_ON";
    case FL_STAGE_WAKE_DISP_ON:   return "WAKE_DISP_ON";
    case FL_STAGE_WAKE_LVGL:      return "WAKE_LVGL";
    case FL_STAGE_WAKE_DONE:      return "WAKE_DONE";
    case FL_STAGE_SD_FLUSH:       return "SD_FLUSH";
    default:                      return "UNKNOWN";
    }
}

/* Override Zephyr's weak fatal error handler to snapshot crash PC/LR/thread into .noinit and reboot */
void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf) {
    g_noinit.magic = FL_NOINIT_MAGIC;
    g_noinit.fault_valid = 1U;
    g_noinit.fault_reason = reason;
    g_noinit.last_uptime_ms = k_uptime_get();
    const char *tname = k_thread_name_get(k_current_get());
    if (tname) {
        strncpy(g_noinit.fault_thr, tname, sizeof(g_noinit.fault_thr) - 1U);
        g_noinit.fault_thr[sizeof(g_noinit.fault_thr) - 1U] = '\0';
    } else {
        strncpy(g_noinit.fault_thr, "?", sizeof(g_noinit.fault_thr));
    }
#if defined(CONFIG_ARM)
    if (esf != NULL) {
        g_noinit.fault_pc = esf->basic.pc;
        g_noinit.fault_lr = esf->basic.lr;
    }
#else
    ARG_UNUSED(esf);
#endif
    sys_reboot(SYS_REBOOT_COLD);
}

/* ============================================================================
 * Hardware Watchdog (WDT0 - 45s window, active during sleep, paused in debugger)
 * ============================================================================ */
static const struct device *const wdt_dev = DEVICE_DT_GET_OR_NULL(DT_ALIAS(watchdog0));
static int wdt_channel_id = -1;
static bool wdt_started = false;

static void wdt_init_start(void) {
    if (!wdt_dev || !device_is_ready(wdt_dev)) {
        LOG_WRN("[FL] WDT device not ready");
        return;
    }
    struct wdt_timeout_cfg cfg = {
        .window.min = 0U,
        .window.max = 120000U, /* 120s timeout so WDT surviving SYSRESETREQ never kills AdaDFU BLE OTA */
        .callback = NULL,
        .flags = WDT_FLAG_RESET_SOC,
    };
    wdt_channel_id = wdt_install_timeout(wdt_dev, &cfg);
    if (wdt_channel_id < 0) {
        LOG_WRN("[FL] wdt_install_timeout failed (%d)", wdt_channel_id);
        return;
    }
    /* Keep WDT running in sleep so a sleep deadlock is caught & recovered cleanly */
    int err = wdt_setup(wdt_dev, WDT_OPT_PAUSE_HALTED_BY_DBG);
    if (err != 0) {
        LOG_WRN("[FL] wdt_setup failed (%d)", err);
        return;
    }
    wdt_started = true;
}

void flight_log_wdt_feed(void) {
    if (wdt_started && wdt_channel_id >= 0) {
        (void)wdt_feed(wdt_dev, wdt_channel_id);
    }
}

/* ============================================================================
 * RAM Staging Buffer & Exclusive FatFS (/SD:/WATCH.LOG) Flush
 * ============================================================================ */
#define FL_BUF_SIZE       3072U
#define FL_MAX_FILE_BYTES (512U * 1024U)
#define FL_MOUNT_POINT    "/SD:"
#define FL_LOG_PATH       "/SD:/WATCH.LOG"
#define FL_OLD_PATH       "/SD:/WATCH.OLD"

static char fl_buf[FL_BUF_SIZE];
static size_t fl_len = 0U;
static K_MUTEX_DEFINE(fl_buf_lock);
static K_MUTEX_DEFINE(fl_sd_lock);
static atomic_t usb_owns_sd = ATOMIC_INIT(0);

static FATFS sd_fat_fs;
static struct fs_mount_t sd_mnt = {
    .type = FS_FATFS,
    .mnt_point = FL_MOUNT_POINT,
    .fs_data = &sd_fat_fs,
};

static void append_raw(const char *s, size_t n) {
    if (!s || n == 0) return;

    k_mutex_lock(&fl_buf_lock, K_FOREVER);
    if (n >= FL_BUF_SIZE) {
        /* Keep the tail if a single message somehow exceeds the buffer */
        s += (n - (FL_BUF_SIZE - 1U));
        n = FL_BUF_SIZE - 1U;
        fl_len = 0U;
    }
    if (fl_len + n >= FL_BUF_SIZE) {
        /* Drop oldest half cleanly to make room */
        size_t drop = (fl_len + n) - (FL_BUF_SIZE - 1U);
        if (drop > fl_len) {
            drop = fl_len;
        }
        memmove(fl_buf, fl_buf + drop, fl_len - drop);
        fl_len -= drop;
    }
    memcpy(fl_buf + fl_len, s, n);
    fl_len += n;
    k_mutex_unlock(&fl_buf_lock);
}

void flight_log_printf(const char *fmt, ...) {
    char line[128];
    int64_t up_s = k_uptime_get() / 1000;

    int hr = 0, mn = 0, sc = 0;
    int hdr_len;
    if (ws_get_hms(&hr, &mn, &sc)) {
        hdr_len = snprintf(line, sizeof(line), "[%02d:%02d:%02d +%llds] ", hr, mn, sc, up_s);
    } else {
        hdr_len = snprintf(line, sizeof(line), "[--:--:-- +%llds] ", up_s);
    }
    if (hdr_len < 0) {
        hdr_len = 0;
    }
    if ((size_t)hdr_len >= sizeof(line) - 2U) {
        hdr_len = (int)(sizeof(line) - 2U);
    }

    va_list ap;
    va_start(ap, fmt);
    int body_len = vsnprintf(line + hdr_len, sizeof(line) - (size_t)hdr_len - 2U, fmt, ap);
    va_end(ap);

    size_t total = (size_t)hdr_len + (body_len > 0 ? (size_t)body_len : 0U);
    if (total > sizeof(line) - 2U) {
        total = sizeof(line) - 2U;
    }
    line[total++] = '\n';
    line[total] = '\0';

    append_raw(line, total);
    printk("[FL] %s", line);
}

void flight_log_set_stage(flight_stage_t stage) {
    g_noinit.last_stage = (uint32_t)stage;
    g_noinit.last_uptime_ms = k_uptime_get();
}

void flight_log_update_diag(uint16_t batt_mv, uint8_t tch_pin, uint8_t imu_pin, uint32_t sleep_ticks) {
    g_noinit.last_batt_mv = batt_mv;
    g_noinit.last_tch_pin = tch_pin;
    g_noinit.last_imu_pin = imu_pin;
    g_noinit.sleep_ticks = sleep_ticks;
    g_noinit.last_uptime_ms = k_uptime_get();
}

void flight_log_init(uint32_t resetreas) {
    bool valid_prev = (g_noinit.magic == FL_NOINIT_MAGIC);
    flight_noinit_t prev = g_noinit;

    /* Reset .noinit for the new boot session */
    memset(&g_noinit, 0, sizeof(g_noinit));
    g_noinit.magic = FL_NOINIT_MAGIC;
    g_noinit.boot_seq = valid_prev ? (prev.boot_seq + 1U) : 1U;
    g_noinit.last_stage = (uint32_t)FL_STAGE_BOOT;
    g_noinit.last_uptime_ms = k_uptime_get();

    /* Decode nRF52840 RESETREAS bitmask */
    const char *reas_str = "POR";
    if (resetreas & 0x02U) {
        reas_str = "WDT_DOG";
    } else if (resetreas & 0x04U) {
        reas_str = "SREQ";
    } else if (resetreas & 0x08U) {
        reas_str = "LOCKUP";
    } else if (resetreas & 0x01U) {
        reas_str = "RESETPIN";
    }

    flight_log_printf("=== BOOT #%u RESETREAS=0x%08x (%s) ===",
                      g_noinit.boot_seq, resetreas, reas_str);

    if (valid_prev) {
        flight_log_printf("PREV: stage=%s up=%lldms slp_ticks=%u batt=%umV tch=%u imu=%u",
                          stage_name(prev.last_stage), prev.last_uptime_ms,
                          prev.sleep_ticks, prev.last_batt_mv,
                          prev.last_tch_pin, prev.last_imu_pin);
        if (prev.fault_valid) {
            flight_log_printf("PREV FAULT: thr=%s reason=%u pc=0x%08x lr=0x%08x",
                              prev.fault_thr[0] ? prev.fault_thr : "?",
                              prev.fault_reason, prev.fault_pc, prev.fault_lr);
        }
    }

    wdt_init_start();
}

static void flush_sd_locked(bool allow_spi_wake) {
    if (slot_mode_get_active() != SLOT_MODE_SD_CARD) {
        return;
    }
    if (!slot_mode_is_sd_ready(NULL)) {
        return;
    }

    /* Snapshot & clear staging buffer under short mutex */
    static char tx_snap[FL_BUF_SIZE];
    size_t snap_len = 0U;

    k_mutex_lock(&fl_buf_lock, K_FOREVER);
    if (fl_len > 0U) {
        memcpy(tx_snap, fl_buf, fl_len);
        snap_len = fl_len;
        fl_len = 0U;
    }
    k_mutex_unlock(&fl_buf_lock);

    bool health_pending = health_log_has_pending_sd();
    if (snap_len == 0U && !health_pending) {
        return;
    }

    uint32_t prev_stage = g_noinit.last_stage;
    g_noinit.last_stage = (uint32_t)FL_STAGE_SD_FLUSH;

    const struct device *spi3_dev = DEVICE_DT_GET(DT_NODELABEL(spi3));
    if (allow_spi_wake && device_is_ready(spi3_dev)) {
        (void)pm_device_action_run(spi3_dev, PM_DEVICE_ACTION_RESUME);
        slot_mode_on_spi3_resumed();
    }

    int rc = fs_mount(&sd_mnt);
    if (rc == 0) {
        if (snap_len > 0U) {
            /* Rotate log if > 512 KB */
            struct fs_dirent ent;
            if (fs_stat(FL_LOG_PATH, &ent) == 0 && ent.size >= FL_MAX_FILE_BYTES) {
                (void)fs_unlink(FL_OLD_PATH);
                (void)fs_rename(FL_LOG_PATH, FL_OLD_PATH);
            }

            struct fs_file_t f;
            fs_file_t_init(&f);
            rc = fs_open(&f, FL_LOG_PATH, FS_O_CREATE | FS_O_WRITE | FS_O_APPEND);
            if (rc == 0) {
                (void)fs_write(&f, tx_snap, snap_len);
                (void)fs_sync(&f);
                (void)fs_close(&f);
            } else {
                LOG_WRN("[FL] fs_open failed (%d)", rc);
            }
        }

        /* Piggyback completed 10-min health buckets & midnight daily rollups on the same SD mount */
        if (health_pending) {
            (void)health_log_flush_mounted_sd();
        }

        (void)fs_unmount(&sd_mnt);
    } else {
        /* Re-queue unsaved bytes if mount failed transiently */
        if (snap_len > 0U) {
            append_raw(tx_snap, snap_len);
        }
        LOG_WRN("[FL] fs_mount failed (%d)", rc);
    }

    if (allow_spi_wake && !slot_mode_usb_vbus_active() && device_is_ready(spi3_dev)) {
        (void)pm_device_action_run(spi3_dev, PM_DEVICE_ACTION_SUSPEND);
        *(volatile uint32_t *)0x4002F004 = 1;
    }

    g_noinit.last_stage = prev_stage;
}

size_t flight_log_pending_bytes(void) {
    k_mutex_lock(&fl_buf_lock, K_FOREVER);
    size_t n = fl_len;
    k_mutex_unlock(&fl_buf_lock);
    return n;
}

void flight_log_flush_sd(bool allow_spi_wake) {
    if (atomic_get(&usb_owns_sd) != 0) {
        return;
    }
    k_mutex_lock(&fl_sd_lock, K_FOREVER);
    if (atomic_get(&usb_owns_sd) == 0) {
        flush_sd_locked(allow_spi_wake);
    }
    k_mutex_unlock(&fl_sd_lock);
}

void flight_log_usb_acquire(void) {
    k_mutex_lock(&fl_sd_lock, K_FOREVER);
    /* Perform one final flush + clean unmount BEFORE Windows mounts USB MSC */
    if (atomic_get(&usb_owns_sd) == 0) {
        flush_sd_locked(false);
        atomic_set(&usb_owns_sd, 1);
    }
    k_mutex_unlock(&fl_sd_lock);
}

void flight_log_usb_release(void) {
    k_mutex_lock(&fl_sd_lock, K_FOREVER);
    atomic_set(&usb_owns_sd, 0);
    k_mutex_unlock(&fl_sd_lock);
}

int flight_log_sd_exec(flight_sd_op_t op, void *ctx) {
    if (!op) {
        return -EINVAL;
    }
    if (slot_mode_get_active() != SLOT_MODE_SD_CARD) {
        return -ENODEV;
    }
    if (atomic_get(&usb_owns_sd) != 0) {
        return -EBUSY;
    }
    if (!slot_mode_is_sd_ready(NULL)) {
        return -ENODEV;
    }

    k_mutex_lock(&fl_sd_lock, K_FOREVER);
    if (atomic_get(&usb_owns_sd) != 0) {
        k_mutex_unlock(&fl_sd_lock);
        return -EBUSY;
    }

    int rc = fs_mount(&sd_mnt);
    if (rc == 0) {
        rc = op(ctx);
        (void)fs_unmount(&sd_mnt);
    } else {
        LOG_WRN("[FL] sd_exec fs_mount failed (%d)", rc);
    }
    k_mutex_unlock(&fl_sd_lock);
    return rc;
}

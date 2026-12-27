/*
 * slot_mode.c - NVS Persistence, Safe SPI3/PWM Pin-Muxing, microSD & USB Device Stack Next
 */
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/pm/device.h>
#include <zephyr/settings/settings.h>
#include <zephyr/storage/disk_access.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/usb/usbd.h>
#include <zephyr/usb/class/usbd_msc.h>
#include <zephyr/logging/log.h>
#include <hal/nrf_gpio.h>
#include <nrfx.h>
#include <string.h>

#include "slot_mode.h"
#include "usonic.h"
#include "flight_log.h"
#include "health_log.h"
#include "power_track.h"
#include "alarms.h"
#include "sensors/imu.h"
#include "ble/gadgetbridge.h"
#include "watch_state.h"

LOG_MODULE_REGISTER(slot_mode, LOG_LEVEL_INF);

/* ============================================================================
 * DTR-Gated CDC Console Hook
 *
 * Zephyr 3.7's usbd_cdc_acm.c re-submits tx_fifo_work in a tight zero-delay
 * loop on its cooperative workqueue (prio -1) whenever cdc_acm_buf_alloc()
 * returns NULL (i.e. USB is plugged in with COM port closed so host isn't
 * draining Bulk IN). Gating uart_poll_out() on DTR == 1 eliminates that
 * livelock completely while buffering the last 1 KB of logs for instant replay
 * when a serial terminal connects.
 * ============================================================================ */
extern void __printk_hook_install(int (*fn)(int c));

#define XW_LOG_RING_SIZE 1024U
static char log_ring[XW_LOG_RING_SIZE];
static uint32_t log_ring_head = 0U;
static uint32_t log_ring_count = 0U;
static atomic_t cdc_dtr_active = ATOMIC_INIT(0);
static const struct device *const cdc_uart_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

static int xw_console_char_out(int c) {
    unsigned int key = irq_lock();
    log_ring[log_ring_head] = (char)c;
    log_ring_head = (log_ring_head + 1U) % XW_LOG_RING_SIZE;
    if (log_ring_count < XW_LOG_RING_SIZE) {
        log_ring_count++;
    }
    irq_unlock(key);

    if (atomic_get(&cdc_dtr_active) != 0 && device_is_ready(cdc_uart_dev)) {
        if (c == '\n') {
            uart_poll_out(cdc_uart_dev, '\r');
        }
        uart_poll_out(cdc_uart_dev, (unsigned char)c);
    }
    return c;
}

static void log_flush_work_fn(struct k_work *work) {
    ARG_UNUSED(work);
    if (atomic_get(&cdc_dtr_active) == 0 || !device_is_ready(cdc_uart_dev)) {
        return;
    }

    static char snap[XW_LOG_RING_SIZE];
    uint32_t len = 0U;
    unsigned int key = irq_lock();
    len = log_ring_count;
    uint32_t start = (log_ring_head + XW_LOG_RING_SIZE - len) % XW_LOG_RING_SIZE;
    for (uint32_t i = 0; i < len; i++) {
        snap[i] = log_ring[(start + i) % XW_LOG_RING_SIZE];
    }
    irq_unlock(key);

    for (uint32_t i = 0; i < len; i++) {
        if (atomic_get(&cdc_dtr_active) == 0) {
            break;
        }
        if (snap[i] == '\n') {
            uart_poll_out(cdc_uart_dev, '\r');
        }
        uart_poll_out(cdc_uart_dev, (unsigned char)snap[i]);
        if ((i & 0x1FU) == 0x1FU) {
            k_msleep(2);
        }
    }
}
static K_WORK_DEFINE(log_flush_work, log_flush_work_fn);

static int xw_console_early_init(void) {
    __printk_hook_install(xw_console_char_out);
    return 0;
}
SYS_INIT(xw_console_early_init, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT);

/* ============================================================================
 * Persisted NVS Configuration (subtree "xw", key "xw/cfg")
 * ============================================================================ */
#define XW_CFG_MAGIC    0x58574346UL /* "XWCF" */
#define XW_CFG_VERSION  3U
#define XW_STEPS_MAGIC  0x58575354UL /* "XWST" */
#define XW_STEPS_VER    1U

typedef struct __packed {
    uint32_t magic;
    uint8_t  version;
    uint8_t  slot_mode;         /* slot_mode_t */
    uint8_t  watch_face;        /* 0..2 */
    uint8_t  brightness_pct;    /* 25..100 */
    uint32_t sleep_timeout_sec; /* 0, 15, 30, 60 */
    uint8_t  time_format_12h;   /* 0/1 */
    uint8_t  wrist_wake_en;     /* 0/1 */
    uint8_t  alert_mode;        /* 0=Both, 1=Haptic Only, 2=Silent */
    uint8_t  ble_disabled;      /* 0=BLE enabled (default), 1=BLE disabled by user */
    uint32_t step_goal;
    /* v2 style & travel extensions (backward-compatible with v1 length) */
    uint8_t  accent_theme;      /* 0..4 */
    int8_t   dual_tz_offset_h;  /* -12..+12 */
    uint8_t  night_red_mode;    /* 0=Off, 1=Auto, 2=On */
    /* v3 Desk / Nightstand Mode (backward-compatible with v1 & v2 length) */
    uint8_t  desk_mode;         /* 0=Off, 1=Nightstand, 2=Always-On */
} xw_persisted_cfg_t;
#define XW_CFG_V1_SIZE  offsetof(xw_persisted_cfg_t, accent_theme)
#define XW_CFG_V2_SIZE  offsetof(xw_persisted_cfg_t, desk_mode)

typedef struct {
    uint32_t magic;
    uint8_t  version;
    uint8_t  reserved;
    int16_t  year;              /* tm_year, -1 if unset */
    int16_t  yday;              /* tm_yday, -1 if unset */
    uint16_t pad;
    uint32_t total_steps;
    uint16_t hourly_steps[24];
} xw_persisted_steps_t;

static xw_persisted_cfg_t loaded_cfg;
static bool cfg_loaded = false;
static xw_persisted_steps_t loaded_steps;
static bool steps_loaded = false;
static health_nvs_blob_t health_nvs_scratch;
static bool health_loaded = false;
static power_nvs_blob_t power_nvs_scratch;
static bool power_loaded = false;
static alarm_nvs_blob_t alarm_nvs_scratch;
static bool alarm_loaded = false;
static imu_wake_cal_t loaded_imucal;
static bool imucal_loaded = false;
static char loaded_fwver[16];
static bool fwver_loaded = false;
static K_MUTEX_DEFINE(nvs_health_lock);
static bool nvs_ready = false;

static slot_mode_t active_mode = SLOT_MODE_SD_CARD;
static atomic_t sd_ready = ATOMIC_INIT(0);
static atomic_t sd_size_mb = ATOMIC_INIT(0);
static atomic_t usb_vbus_present = ATOMIC_INIT(0);
static bool usb_inited = false;
static bool usb_enabled = false;
static K_MUTEX_DEFINE(usb_lock);

/* ============================================================================
 * USB Device Stack Next (Runtime-selectable CDC-only vs CDC + MSC Composite)
 * ============================================================================ */
#define XW_USB_VID            0x2886U /* Seeed Studio VID */
#define XW_USB_PID_USONIC     0x8045U /* CDC ACM Serial only */
#define XW_USB_PID_SD_MSC     0x8046U /* Distinct PID for CDC ACM + MSC Composite */

USBD_DEFINE_MSC_LUN(SD, "XiaoWtch", "XiaoWatch SD", "1.00");

USBD_DEVICE_DEFINE(xw_usbd,
                   DEVICE_DT_GET(DT_NODELABEL(zephyr_udc0)),
                   XW_USB_VID, XW_USB_PID_USONIC);

USBD_DESC_LANG_DEFINE(xw_lang);
USBD_DESC_MANUFACTURER_DEFINE(xw_mfr, "Seeed / XiaoWatch");
USBD_DESC_PRODUCT_DEFINE(xw_prod_usonic, "XiaoWatch uSonicSD");
USBD_DESC_PRODUCT_DEFINE(xw_prod_sd, "XiaoWatch SD+USB");
USBD_DESC_SERIAL_NUMBER_DEFINE(xw_sn);

USBD_CONFIGURATION_DEFINE(xw_fs_config, USB_SCD_SELF_POWERED, 250);

static void usb_vbus_work_fn(struct k_work *work);
static K_WORK_DEFINE(usb_vbus_work, usb_vbus_work_fn);

static void sd_probe_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(sd_probe_work, sd_probe_work_fn);

static void cfg_save_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(cfg_save_work, cfg_save_work_fn);

static void steps_save_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(steps_save_work, steps_save_work_fn);

static void power_save_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(power_save_work, power_save_work_fn);

static void alarms_save_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(alarms_save_work, alarms_save_work_fn);

static void imucal_save_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(imucal_save_work, imucal_save_work_fn);

static void reboot_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(reboot_work, reboot_work_fn);

static void dfu_reboot_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(dfu_reboot_work, dfu_reboot_work_fn);

static void ota_dfu_reboot_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(ota_dfu_reboot_work, ota_dfu_reboot_work_fn);

/* ============================================================================
 * Settings Subsystem Handler
 * ============================================================================ */
static int xw_settings_set(const char *name, size_t len,
                           settings_read_cb read_cb, void *cb_arg) {
    if (strcmp(name, "cfg") == 0 &&
        (len == sizeof(xw_persisted_cfg_t) || len == XW_CFG_V2_SIZE || len == XW_CFG_V1_SIZE)) {
        xw_persisted_cfg_t tmp;
        memset(&tmp, 0, sizeof(tmp));
        ssize_t rc = read_cb(cb_arg, &tmp, len);
        if (rc == (ssize_t)len &&
            tmp.magic == XW_CFG_MAGIC &&
            (tmp.version == XW_CFG_VERSION || tmp.version == 2U || tmp.version == 1U)) {
            if (len < sizeof(xw_persisted_cfg_t)) {
                tmp.desk_mode = 1U;
            }
            loaded_cfg = tmp;
            cfg_loaded = true;
            return 0;
        }
    } else if (strcmp(name, "health") == 0 && len == sizeof(health_nvs_blob_t)) {
        ssize_t rc = read_cb(cb_arg, &health_nvs_scratch, sizeof(health_nvs_scratch));
        if (rc == (ssize_t)sizeof(health_nvs_scratch) &&
            health_nvs_scratch.magic == XW_HEALTH_MAGIC &&
            health_nvs_scratch.version == XW_HEALTH_VER) {
            health_loaded = true;
            return 0;
        }
        memset(&health_nvs_scratch, 0, sizeof(health_nvs_scratch));
    } else if (strcmp(name, "batt") == 0 && len == sizeof(power_nvs_blob_t)) {
        ssize_t rc = read_cb(cb_arg, &power_nvs_scratch, sizeof(power_nvs_scratch));
        if (rc == (ssize_t)sizeof(power_nvs_scratch) &&
            power_nvs_scratch.magic == XW_POWER_MAGIC &&
            power_nvs_scratch.version == XW_POWER_VER) {
            power_loaded = true;
            return 0;
        }
        memset(&power_nvs_scratch, 0, sizeof(power_nvs_scratch));
    } else if (strcmp(name, "alm") == 0 && len == sizeof(alarm_nvs_blob_t)) {
        ssize_t rc = read_cb(cb_arg, &alarm_nvs_scratch, sizeof(alarm_nvs_scratch));
        if (rc == (ssize_t)sizeof(alarm_nvs_scratch) &&
            alarm_nvs_scratch.magic == XW_ALARM_MAGIC &&
            alarm_nvs_scratch.version == XW_ALARM_VER) {
            alarm_loaded = true;
            return 0;
        }
        memset(&alarm_nvs_scratch, 0, sizeof(alarm_nvs_scratch));
    } else if (strcmp(name, "imucal") == 0 && len == sizeof(imu_wake_cal_t)) {
        imu_wake_cal_t tmp;
        ssize_t rc = read_cb(cb_arg, &tmp, sizeof(tmp));
        if (rc == (ssize_t)sizeof(tmp) &&
            tmp.magic == IMU_WAKE_CAL_MAGIC &&
            tmp.version == IMU_WAKE_CAL_VER) {
            loaded_imucal = tmp;
            imucal_loaded = true;
            return 0;
        }
    } else if (strcmp(name, "fwver") == 0 && len > 0U && len < sizeof(loaded_fwver)) {
        ssize_t rc = read_cb(cb_arg, loaded_fwver, len);
        if (rc == (ssize_t)len) {
            loaded_fwver[len] = '\0';
            fwver_loaded = true;
            return 0;
        }
    } else if (strcmp(name, "steps") == 0 && len == sizeof(xw_persisted_steps_t)) {
        xw_persisted_steps_t tmp;
        ssize_t rc = read_cb(cb_arg, &tmp, sizeof(tmp));
        if (rc == (ssize_t)sizeof(tmp) &&
            tmp.magic == XW_STEPS_MAGIC &&
            tmp.version == XW_STEPS_VER) {
            loaded_steps = tmp;
            steps_loaded = true;
            return 0;
        }
    }
    return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(xw_cfg_handler, "xw", NULL, xw_settings_set, NULL, NULL);

static void build_cfg_from_state(xw_persisted_cfg_t *out, slot_mode_t mode_override) {
    watch_state_t s;
    ws_get(&s);

    memset(out, 0, sizeof(*out));
    out->magic = XW_CFG_MAGIC;
    out->version = XW_CFG_VERSION;
    out->slot_mode = (uint8_t)mode_override;
    out->watch_face = s.watch_face;
    out->brightness_pct = s.brightness_pct;
    out->sleep_timeout_sec = s.sleep_timeout_sec;
    out->time_format_12h = s.time_format_12h ? 1U : 0U;
    out->wrist_wake_en = s.wrist_wake_en ? 1U : 0U;
    out->alert_mode = s.alert_mode;
    out->ble_disabled = s.ble_enabled ? 0U : 1U;
    out->step_goal = s.step_goal;
    out->accent_theme = s.accent_theme;
    out->dual_tz_offset_h = s.dual_tz_offset_h;
    out->night_red_mode = s.night_red_mode;
    out->desk_mode = s.desk_mode;
}

static int save_cfg_now(slot_mode_t mode_to_save) {
    if (!nvs_ready) {
        return -ENODEV;
    }
    xw_persisted_cfg_t cfg;
    build_cfg_from_state(&cfg, mode_to_save);
    int err = settings_save_one("xw/cfg", &cfg, sizeof(cfg));
    if (err != 0) {
        LOG_ERR("[NVS] settings_save_one failed (%d)", err);
    } else {
        LOG_INF("[NVS] Saved cfg (mode=%u, face=%u, bl=%u%%, to=%us)",
                cfg.slot_mode, cfg.watch_face, cfg.brightness_pct, cfg.sleep_timeout_sec);
    }
    return err;
}

static void cfg_save_work_fn(struct k_work *work) {
    ARG_UNUSED(work);
    save_cfg_now(active_mode);
}

void slot_mode_schedule_save(void) {
    if (!nvs_ready) {
        return;
    }
    k_work_reschedule(&cfg_save_work, K_SECONDS(1));
}

void slot_mode_save_steps_now(void) {
    if (!nvs_ready) {
        return;
    }

    k_mutex_lock(&nvs_health_lock, K_FOREVER);
    health_log_export_nvs(&health_nvs_scratch);
    uint32_t saved_steps = health_nvs_scratch.today_steps;
    uint16_t saved_dc = health_nvs_scratch.cur_date_code;
    uint8_t saved_slot = health_nvs_scratch.cur_slot;
    int err = settings_save_one("xw/health", &health_nvs_scratch, sizeof(health_nvs_scratch));
    k_mutex_unlock(&nvs_health_lock);

    if (err == 0) {
        ws_mark_steps_saved(saved_steps);
        int y = 0, m = 0, d = 0;
        if (saved_dc != 0U) {
            health_unpack_date(saved_dc, &y, &m, &d);
        }
        LOG_INF("[NVS] Saved health: %u steps (%04d-%02d-%02d slot=%u)",
                saved_steps, y, m, d, saved_slot);
    } else {
        LOG_ERR("[NVS] Failed to save health (%d)", err);
    }
}

static void steps_save_work_fn(struct k_work *work) {
    ARG_UNUSED(work);
    slot_mode_save_steps_now();
}

void slot_mode_schedule_steps_save(void) {
    if (!nvs_ready) {
        return;
    }
    k_work_reschedule(&steps_save_work, K_SECONDS(30));
}

void slot_mode_save_power_now(void) {
    if (!nvs_ready) {
        return;
    }

    k_mutex_lock(&nvs_health_lock, K_FOREVER);
    power_track_export_nvs(&power_nvs_scratch);
    int err = settings_save_one("xw/batt", &power_nvs_scratch, sizeof(power_nvs_scratch));
    k_mutex_unlock(&nvs_health_lock);

    if (err == 0) {
        LOG_INF("[NVS] Saved power tracker (head=%u, rested=%u.%u%%)",
                power_nvs_scratch.head,
                power_nvs_scratch.rested_soc_x10 / 10U,
                power_nvs_scratch.rested_soc_x10 % 10U);
    } else {
        LOG_ERR("[NVS] Failed to save power tracker (%d)", err);
    }
}

static void power_save_work_fn(struct k_work *work) {
    ARG_UNUSED(work);
    slot_mode_save_power_now();
}

void slot_mode_schedule_power_save(void) {
    if (!nvs_ready) {
        return;
    }
    k_work_reschedule(&power_save_work, K_SECONDS(15));
}

void slot_mode_save_alarms_now(void) {
    if (!nvs_ready) {
        return;
    }

    k_mutex_lock(&nvs_health_lock, K_FOREVER);
    alarms_export_nvs(&alarm_nvs_scratch);
    int err = settings_save_one("xw/alm", &alarm_nvs_scratch, sizeof(alarm_nvs_scratch));
    k_mutex_unlock(&nvs_health_lock);

    if (err == 0) {
        LOG_INF("[NVS] Saved alarms");
    } else {
        LOG_ERR("[NVS] Failed to save alarms (%d)", err);
    }
}

static void alarms_save_work_fn(struct k_work *work) {
    ARG_UNUSED(work);
    slot_mode_save_alarms_now();
}

void slot_mode_schedule_alarms_save(void) {
    if (!nvs_ready) {
        return;
    }
    k_work_reschedule(&alarms_save_work, K_SECONDS(1));
}

static void imucal_save_work_fn(struct k_work *work) {
    ARG_UNUSED(work);
    if (!nvs_ready) {
        return;
    }
    imu_wake_cal_t cal;
    imu_get_wake_cal(&cal);
    int err = settings_save_one("xw/imucal", &cal, sizeof(cal));
    if (err == 0) {
        LOG_INF("[NVS] Saved IMU wake cal (ths=%u, az<=%d)", cal.wake_ths, cal.face_up_az_mg);
    } else {
        LOG_ERR("[NVS] Failed to save IMU wake cal (%d)", err);
    }
}

void slot_mode_schedule_imucal_save(void) {
    if (!nvs_ready) {
        return;
    }
    k_work_reschedule(&imucal_save_work, K_MSEC(500));
}

/* ============================================================================
 * Hardware Pin-Muxing: SPI3 MISO (D9 / P1.14) & SD CS (D2 / P0.28)
 * ============================================================================ */
void slot_mode_on_spi3_resumed(void) {
    const uint32_t target_sck  = NRF_GPIO_PIN_MAP(1, 13);
    const uint32_t target_mosi = NRF_GPIO_PIN_MAP(1, 15);
    const uint32_t target_miso = (active_mode == SLOT_MODE_SD_CARD)
                                     ? NRF_GPIO_PIN_MAP(1, 14)
                                     : 0xFFFFFFFFUL;

    if (active_mode == SLOT_MODE_SD_CARD) {
        /* Configure P1.14 (D9) as input with pull-up for SD MISO */
        nrf_gpio_cfg_input(NRF_GPIO_PIN_MAP(1, 14), NRF_GPIO_PIN_PULLUP);
    }

    if (NRF_SPIM3->PSEL.SCK != target_sck ||
        NRF_SPIM3->PSEL.MOSI != target_mosi ||
        NRF_SPIM3->PSEL.MISO != target_miso) {
        /* nRF52840 requires SPIM->ENABLE == 0 for PSEL writes to latch */
        unsigned int key = irq_lock();
        uint32_t prev_en = NRF_SPIM3->ENABLE;
        if (prev_en != 0U) {
            NRF_SPIM3->ENABLE = 0U;
        }
        NRF_SPIM3->PSEL.SCK  = target_sck;
        NRF_SPIM3->PSEL.MOSI = target_mosi;
        NRF_SPIM3->PSEL.MISO = target_miso;
        if (prev_en != 0U) {
            NRF_SPIM3->ENABLE = prev_en;
        }
        irq_unlock(key);
    }
}

static bool sd_try_init_internal(void) {
    if (active_mode != SLOT_MODE_SD_CARD) {
        return false;
    }

    /* Make sure SPI3 is awake and MISO is attached before probing the SD card */
    const struct device *spi3_dev = DEVICE_DT_GET(DT_NODELABEL(spi3));
    if (device_is_ready(spi3_dev)) {
        (void)pm_device_action_run(spi3_dev, PM_DEVICE_ACTION_RESUME);
    }
    slot_mode_on_spi3_resumed();

    /*
     * Only call DEINIT if the disk was previously initialized (DISK_STATUS_OK).
     * Calling DISK_IOCTL_CTRL_DEINIT on an uninitialized sdmmc_disk crashes inside
     * card_ioctl() because card->lock and card->sdhc are zeroed until sd_init() runs.
     * When disk_access_init() fails, refcnt stays 0 so calling it again retries cleanly.
     */
    if (disk_access_status("SD") == DISK_STATUS_OK) {
        bool force = true;
        (void)disk_access_ioctl("SD", DISK_IOCTL_CTRL_DEINIT, &force);
    }

    int rc = disk_access_init("SD");
    if (rc != 0) {
        /* Some 64GB+ SDXC cards need a second CMD0 wake-up pulse after power-on */
        k_msleep(50);
        rc = disk_access_init("SD");
    }
    if (rc != 0) {
        atomic_set(&sd_ready, 0);
        atomic_set(&sd_size_mb, 0);
        LOG_WRN("[SD] No card detected or init failed (%d)", rc);
        return false;
    }

    uint32_t sectors = 0;
    uint32_t sector_sz = 512;
    (void)disk_access_ioctl("SD", DISK_IOCTL_GET_SECTOR_COUNT, &sectors);
    (void)disk_access_ioctl("SD", DISK_IOCTL_GET_SECTOR_SIZE, &sector_sz);

    uint32_t mb = (uint32_t)(((uint64_t)sectors * (uint64_t)sector_sz) / (1024ULL * 1024ULL));
    atomic_set(&sd_size_mb, (atomic_val_t)mb);
    atomic_set(&sd_ready, 1);
    LOG_INF("[SD] Card ready: %u sectors x %u B (%u MB)", sectors, sector_sz, mb);
    flight_log_printf("SD ready: %u MB", mb);
    return true;
}

static void sd_probe_work_fn(struct k_work *work) {
    ARG_UNUSED(work);
    if (atomic_get(&sd_ready) == 0) {
        (void)sd_try_init_internal();
    }
    if (atomic_get(&sd_ready) != 0 && !slot_mode_usb_vbus_active()) {
        flight_log_flush_sd(false);
    }
}

bool slot_mode_retry_sd(void) {
    return sd_try_init_internal();
}

bool slot_mode_is_sd_ready(uint32_t *size_mb_out) {
    bool ok = (atomic_get(&sd_ready) != 0);
    if (size_mb_out) {
        *size_mb_out = ok ? (uint32_t)atomic_get(&sd_size_mb) : 0U;
    }
    return ok;
}

/* ============================================================================
 * USB Device Stack Next Initialization & VBUS Power Gating
 * ============================================================================ */
static void usb_vbus_work_fn(struct k_work *work) {
    ARG_UNUSED(work);

    k_mutex_lock(&usb_lock, K_FOREVER);
    if (!usb_inited) {
        k_mutex_unlock(&usb_lock);
        return;
    }

    bool vbus = (atomic_get(&usb_vbus_present) != 0);
    if (vbus && !usb_enabled) {
        if (active_mode == SLOT_MODE_SD_CARD) {
            /* Keep SPI3 awake while USB is connected and probe card if not mounted yet */
            const struct device *spi3_dev = DEVICE_DT_GET(DT_NODELABEL(spi3));
            if (device_is_ready(spi3_dev)) {
                (void)pm_device_action_run(spi3_dev, PM_DEVICE_ACTION_RESUME);
            }
            slot_mode_on_spi3_resumed();
            if (atomic_get(&sd_ready) == 0) {
                sd_try_init_internal();
            }
            /* Flush any buffered flight logs to /SD:/WATCH.LOG and unmount FatFS BEFORE Windows mounts MSC */
            flight_log_printf("USB attached (mode=%s)",
                              active_mode == SLOT_MODE_SD_CARD ? "SD+USB" : "uSonicSD");
            flight_log_usb_acquire();
        }
        int err = usbd_enable(&xw_usbd);
        if (err == 0 || err == -EALREADY) {
            usb_enabled = true;
            LOG_INF("[USB] VBUS ready -> USBD enabled (mode=%s)",
                    active_mode == SLOT_MODE_SD_CARD ? "CDC+MSC" : "CDC-only");
        } else {
            LOG_ERR("[USB] usbd_enable failed (%d)", err);
        }
    } else if (!vbus && usb_enabled) {
        int err = usbd_disable(&xw_usbd);
        usb_enabled = false;
        flight_log_usb_release();
        flight_log_printf("USB detached (err=%d)", err);
        LOG_INF("[USB] VBUS removed -> USBD disabled (%d), HFXO released", err);
    }
    k_mutex_unlock(&usb_lock);
}

static void xw_usbd_msg_cb(struct usbd_context *const ctx,
                           const struct usbd_msg *const msg) {
    ARG_UNUSED(ctx);
    switch (msg->type) {
    case USBD_MSG_VBUS_READY:
        atomic_set(&usb_vbus_present, 1);
        ws_activity_tagged("usb_vbus");
        k_work_submit(&usb_vbus_work);
        break;
    case USBD_MSG_VBUS_REMOVED:
        atomic_set(&cdc_dtr_active, 0);
        atomic_set(&usb_vbus_present, 0);
        k_work_submit(&usb_vbus_work);
        break;
    case USBD_MSG_CDC_ACM_CONTROL_LINE_STATE: {
        uint32_t dtr = 0U;
        if (msg->dev &&
            uart_line_ctrl_get(msg->dev, UART_LINE_CTRL_DTR, &dtr) == 0) {
            bool was = (atomic_get(&cdc_dtr_active) != 0);
            atomic_set(&cdc_dtr_active, dtr ? 1 : 0);
            if (dtr && !was) {
                k_work_submit(&log_flush_work);
            }
        }
        break;
    }
    case USBD_MSG_CDC_ACM_LINE_CODING: {
        uint32_t baud = 0;
        if (msg->dev &&
            uart_line_ctrl_get(msg->dev, UART_LINE_CTRL_BAUD_RATE, &baud) == 0 &&
            baud == 1200U) {
            LOG_INF("[DFU] 1200-baud touch detected -> entering UF2 bootloader");
            slot_mode_enter_dfu();
        }
        break;
    }
    default:
        break;
    }
}

static int usb_stack_init_for_mode(slot_mode_t mode) {
    int err;

    err = usbd_add_descriptor(&xw_usbd, &xw_lang);
    if (err) return err;
    err = usbd_add_descriptor(&xw_usbd, &xw_mfr);
    if (err) return err;
    err = usbd_add_descriptor(&xw_usbd,
                              mode == SLOT_MODE_SD_CARD ? &xw_prod_sd : &xw_prod_usonic);
    if (err) return err;
    err = usbd_add_descriptor(&xw_usbd, &xw_sn);
    if (err) return err;

    err = usbd_add_configuration(&xw_usbd, USBD_SPEED_FS, &xw_fs_config);
    if (err) return err;

    /* Distinct PID per mode prevents Windows from caching stale CDC vs CDC+MSC descriptors */
    (void)usbd_device_set_pid(&xw_usbd,
                              mode == SLOT_MODE_SD_CARD ? XW_USB_PID_SD_MSC : XW_USB_PID_USONIC);

    err = usbd_register_class(&xw_usbd, "cdc_acm_0", USBD_SPEED_FS, 1);
    if (err) {
        LOG_ERR("[USB] Failed to register cdc_acm_0 (%d)", err);
        return err;
    }

    if (mode == SLOT_MODE_SD_CARD) {
        err = usbd_register_class(&xw_usbd, "msc_0", USBD_SPEED_FS, 1);
        if (err) {
            LOG_ERR("[USB] Failed to register msc_0 (%d)", err);
            return err;
        }
    }

    /* IAD composite device triple */
    (void)usbd_device_set_code_triple(&xw_usbd, USBD_SPEED_FS,
                                      USB_BCC_MISCELLANEOUS, 0x02, 0x01);

    err = usbd_msg_register_cb(&xw_usbd, xw_usbd_msg_cb);
    if (err) return err;

    err = usbd_init(&xw_usbd);
    if (err) {
        LOG_ERR("[USB] usbd_init failed (%d)", err);
        return err;
    }

    k_mutex_lock(&usb_lock, K_FOREVER);
    usb_inited = true;
    k_mutex_unlock(&usb_lock);

    /* If VBUS is already plugged in at boot (e.g. post-reboot), enable USBD right away */
    if (!usbd_can_detect_vbus(&xw_usbd) ||
        (NRF_POWER->USBREGSTATUS & POWER_USBREGSTATUS_VBUSDETECT_Msk)) {
        atomic_set(&usb_vbus_present, 1);
        k_work_submit(&usb_vbus_work);
    }

    return 0;
}

bool slot_mode_usb_vbus_active(void) {
    return (atomic_get(&usb_vbus_present) != 0) ||
           ((NRF_POWER->USBREGSTATUS & POWER_USBREGSTATUS_VBUSDETECT_Msk) != 0);
}

/* ============================================================================
 * Public Boot Init & Reboot Switcher
 * ============================================================================ */
int slot_mode_init(void) {
    uint32_t resetreas = NRF_POWER->RESETREAS;
    NRF_POWER->RESETREAS = resetreas;
    LOG_INF("[Boot] RESETREAS=0x%08x", resetreas);
    flight_log_init(resetreas);

    /* 1. Initialize NVS settings subsystem and load persisted configuration */
    int err = settings_subsys_init();
    if (err == 0) {
        nvs_ready = true;
        err = settings_load_subtree("xw");
        if (err != 0) {
            LOG_WRN("[NVS] settings_load_subtree failed (%d)", err);
        }
        if ((fwver_loaded && strcmp(loaded_fwver, XW_FW_VERSION) != 0) ||
            (!fwver_loaded && cfg_loaded)) {
            ws_set_just_updated(true);
            LOG_INF("[OTA] Firmware updated (%s -> %s)",
                    fwver_loaded ? loaded_fwver : "pre-2.1.2", XW_FW_VERSION);
        }
        if (!fwver_loaded || strcmp(loaded_fwver, XW_FW_VERSION) != 0) {
            (void)settings_save_one("xw/fwver", XW_FW_VERSION, strlen(XW_FW_VERSION) + 1U);
        }
    } else {
        LOG_ERR("[NVS] settings_subsys_init failed (%d)", err);
    }

    if (cfg_loaded) {
        active_mode = (loaded_cfg.slot_mode == SLOT_MODE_USONIC_SD)
                          ? SLOT_MODE_USONIC_SD
                          : SLOT_MODE_SD_CARD;
        ws_restore_persisted(active_mode,
                             loaded_cfg.watch_face,
                             loaded_cfg.brightness_pct,
                             loaded_cfg.sleep_timeout_sec,
                             loaded_cfg.time_format_12h != 0,
                             loaded_cfg.wrist_wake_en != 0,
                             loaded_cfg.step_goal,
                             loaded_cfg.alert_mode,
                             loaded_cfg.ble_disabled == 0U);
        ws_restore_style(loaded_cfg.accent_theme,
                         loaded_cfg.dual_tz_offset_h,
                         loaded_cfg.night_red_mode);
        ws_restore_desk_mode(loaded_cfg.desk_mode);
        usonic_set_alert_mode((usonic_alert_mode_t)ws_get_alert_mode());
        LOG_INF("[Slot] Loaded NVS config: mode=%s, face=%u, bl=%u%%, to=%us, alert=%u",
                active_mode == SLOT_MODE_USONIC_SD ? "uSonicSD" : "SD+USB",
                loaded_cfg.watch_face, loaded_cfg.brightness_pct,
                loaded_cfg.sleep_timeout_sec, ws_get_alert_mode());
    } else {
        active_mode = SLOT_MODE_SD_CARD;
        ws_set_slot_mode(active_mode);
        LOG_INF("[Slot] No NVS config yet -> defaulting to SD+USB mode");
    }

    if (health_loaded) {
        health_log_restore_nvs(&health_nvs_scratch);
        uint16_t restored_hourly[24];
        health_log_get_today_hourly(restored_hourly);
        uint16_t dc = health_log_get_cur_date_code();
        int16_t ry = -1, rmd = -1;
        if (dc != 0U) {
            int y, m, d;
            health_unpack_date(dc, &y, &m, &d);
            ry = (int16_t)(y - 1900);
            rmd = (int16_t)((((m - 1) & 0xFF) << 8) | (d & 0xFF));
        }
        uint32_t tot = health_log_get_today_steps();
        ws_restore_persisted_steps(tot, restored_hourly, ry, rmd);
        LOG_INF("[NVS] Restored 24h health ring: %u steps (dc=0x%04x, daily_q=%u)",
                tot, dc, health_nvs_scratch.daily_pending_cnt);
        flight_log_printf("NVS health restored: %u steps (dc=0x%04x dq=%u)",
                          tot, dc, health_nvs_scratch.daily_pending_cnt);
    } else if (steps_loaded) {
        health_log_migrate_legacy(loaded_steps.total_steps,
                                  loaded_steps.hourly_steps,
                                  loaded_steps.year,
                                  loaded_steps.yday);
        ws_restore_persisted_steps(loaded_steps.total_steps,
                                   loaded_steps.hourly_steps,
                                   loaded_steps.year,
                                   loaded_steps.yday);
        LOG_INF("[NVS] Migrated legacy steps -> 24h health ring: %u (y=%d, d=%d)",
                loaded_steps.total_steps, loaded_steps.year, loaded_steps.yday);
        flight_log_printf("NVS legacy steps migrated: %u (y=%d d=%d)",
                          loaded_steps.total_steps, loaded_steps.year, loaded_steps.yday);
    }

    if (power_loaded) {
        power_track_restore_nvs(&power_nvs_scratch);
        LOG_INF("[NVS] Restored 5d power tracker (head=%u, rested=%u.%u%%)",
                power_nvs_scratch.head,
                power_nvs_scratch.rested_soc_x10 / 10U,
                power_nvs_scratch.rested_soc_x10 % 10U);
    }

    if (alarm_loaded) {
        alarms_restore_nvs(&alarm_nvs_scratch);
        LOG_INF("[NVS] Restored 3 alarms");
    }

    if (imucal_loaded) {
        imu_set_wake_cal(&loaded_imucal);
        LOG_INF("[NVS] Restored IMU wake cal (ths=%u, az<=%d)",
                loaded_imucal.wake_ths, loaded_imucal.face_up_az_mg);
    }

    /* 2. Apply mode-specific GPIO / PWM / SPI3 hardware ownership */
    if (active_mode == SLOT_MODE_SD_CARD) {
        /* Release PWM1 (D2) and PWM2 (D9) so SPI3 & SD_CS have exclusive control */
        const struct device *pwm1_dev = DEVICE_DT_GET(DT_NODELABEL(pwm1));
        const struct device *pwm2_dev = DEVICE_DT_GET(DT_NODELABEL(pwm2));
        if (device_is_ready(pwm1_dev)) {
            (void)pm_device_action_run(pwm1_dev, PM_DEVICE_ACTION_SUSPEND);
        }
        if (device_is_ready(pwm2_dev)) {
            (void)pm_device_action_run(pwm2_dev, PM_DEVICE_ACTION_SUSPEND);
        }

        /* Keep AMP_SD (NFC1 / P0.09) Hi-Z (0 uA) */
        const struct gpio_dt_spec amp_sd = GPIO_DT_SPEC_GET_OR(DT_ALIAS(amp_sd), gpios, {0});
        if (amp_sd.port && device_is_ready(amp_sd.port)) {
            gpio_pin_configure_dt(&amp_sd, GPIO_DISCONNECTED);
        }

        /* Deassert SD CS (D2 / P0.28 = HIGH) while preserving GPIO_ACTIVE_LOW invert flag! */
        const struct device *gpio0_dev = DEVICE_DT_GET(DT_NODELABEL(gpio0));
        if (device_is_ready(gpio0_dev)) {
            gpio_pin_configure(gpio0_dev, 28, GPIO_OUTPUT_INACTIVE | GPIO_ACTIVE_LOW);
        }
        slot_mode_on_spi3_resumed();

        /* Probe microSD card asynchronously right after UI boots so boot never blocks */
        k_work_reschedule(&sd_probe_work, K_MSEC(300));
    } else {
        /* uSonicSD Mode: detach SPIM3 MISO forever and claim D2/PWM1, D9/PWM2, P0.09 */
        slot_mode_on_spi3_resumed();
        usonic_init();
    }

    /* 3. Bring up USB Device Stack Next (CDC-only in uSonicSD, CDC+MSC in SD mode) */
    err = usb_stack_init_for_mode(active_mode);
    if (err != 0) {
        LOG_ERR("[Slot] USB stack init failed (%d)", err);
    }

    return 0;
}

slot_mode_t slot_mode_get_active(void) {
    return active_mode;
}

static void reboot_work_fn(struct k_work *work) {
    ARG_UNUSED(work);

    k_mutex_lock(&usb_lock, K_FOREVER);
    if (usb_enabled) {
        (void)usbd_disable(&xw_usbd);
        usb_enabled = false;
    }
    k_mutex_unlock(&usb_lock);

    k_msleep(80);
    sys_reboot(SYS_REBOOT_COLD);
}

void slot_mode_request_switch(slot_mode_t new_mode) {
    if (new_mode == active_mode) {
        return;
    }
    LOG_INF("[Slot] Switching mode to %s -> saving NVS & rebooting...",
            new_mode == SLOT_MODE_USONIC_SD ? "uSonicSD" : "SD+USB");

    k_work_cancel_delayable(&cfg_save_work);
    k_work_cancel_delayable(&steps_save_work);
    k_work_cancel_delayable(&power_save_work);
    k_work_cancel_delayable(&alarms_save_work);
    usonic_stop_all();
    ws_set_slot_mode(new_mode);
    save_cfg_now(new_mode);
    slot_mode_save_steps_now();
    slot_mode_save_power_now();
    slot_mode_save_alarms_now();

    /* Give LVGL 250 ms to render the "Rebooting..." overlay before cold reset */
    k_work_reschedule(&reboot_work, K_MSEC(250));
}

static void dfu_reboot_work_fn(struct k_work *work) {
    ARG_UNUSED(work);

    slot_mode_save_steps_now();
    slot_mode_save_power_now();

    k_mutex_lock(&usb_lock, K_FOREVER);
    if (usb_enabled) {
        (void)usbd_disable(&xw_usbd);
        usb_enabled = false;
    }
    k_mutex_unlock(&usb_lock);

    k_msleep(60);

    /* Adafruit nRF52 Bootloader DFU_MAGIC_UF2_RESET (0x57) -> mounts XIAO-SENSE/XIAO-BOOT */
    NRF_POWER->GPREGRET = 0x57U;
    __DSB();
    sys_reboot(SYS_REBOOT_COLD);
}

void slot_mode_enter_dfu(void) {
    usonic_stop_all();
    k_work_reschedule(&dfu_reboot_work, K_MSEC(150));
}

static void ota_dfu_reboot_work_fn(struct k_work *work) {
    ARG_UNUSED(work);

    slot_mode_save_steps_now();
    slot_mode_save_power_now();
    slot_mode_save_alarms_now();

    k_mutex_lock(&usb_lock, K_FOREVER);
    if (usb_enabled) {
        (void)usbd_disable(&xw_usbd);
        usb_enabled = false;
    }
    k_mutex_unlock(&usb_lock);

    k_msleep(60);

    /* Feed WDT right before soft reset so AdaDFU starts with full 120s budget */
    flight_log_wdt_feed();

    /* Adafruit nRF52 Bootloader DFU_MAGIC_OTA_RESET (0xA8) -> cold-boot into BLE AdaDFU */
    NRF_POWER->GPREGRET = 0xA8U;
    __DSB();
    sys_reboot(SYS_REBOOT_COLD);
}

void slot_mode_enter_ota_dfu(void) {
    usonic_stop_all();
    k_work_reschedule(&ota_dfu_reboot_work, K_MSEC(1000));
}

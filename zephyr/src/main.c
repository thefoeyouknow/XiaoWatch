#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/usb/usb_device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/printk.h>
#include <zephyr/version.h>
#include <lvgl.h>

#include "ui/ui.h"
#include "ble/ble_nus.h"
#include "ble/gadgetbridge.h"
#include "sensors/battery.h"
#include "sensors/rtc_sync.h"

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

/* Backlight GPIO (D6 / P1.11 on Seeed Round Display) */
static const struct gpio_dt_spec bl = GPIO_DT_SPEC_GET_OR(DT_ALIAS(backlight), gpios, {0});

/* Hardware Onboard LEDs (Seeed XIAO nRF52840 Sense) */
static const struct gpio_dt_spec led_red = GPIO_DT_SPEC_GET_OR(DT_ALIAS(led0), gpios, {0});
static const struct gpio_dt_spec led_green = GPIO_DT_SPEC_GET_OR(DT_ALIAS(led1), gpios, {0});
static const struct gpio_dt_spec led_blue = GPIO_DT_SPEC_GET_OR(DT_ALIAS(led2), gpios, {0});

static void leds_init(void) {
    if (led_red.port && device_is_ready(led_red.port)) {
        gpio_pin_configure_dt(&led_red, GPIO_OUTPUT_INACTIVE);
    }
    if (led_green.port && device_is_ready(led_green.port)) {
        gpio_pin_configure_dt(&led_green, GPIO_OUTPUT_INACTIVE);
    }
    if (led_blue.port && device_is_ready(led_blue.port)) {
        gpio_pin_configure_dt(&led_blue, GPIO_OUTPUT_INACTIVE);
    }
}

static void backlight_init(void) {
    if (bl.port && device_is_ready(bl.port)) {
        int ret = gpio_pin_configure_dt(&bl, GPIO_OUTPUT_ACTIVE);
        if (ret == 0) {
            gpio_pin_set_dt(&bl, 1);
            printk("[Backlight] Display backlight initialized & turned ON (P1.11 / D6)\n");
            return;
        }
        printk("[Backlight] Failed to configure backlight pin (%d)\n", ret);
    } else {
        printk("[Backlight] Backlight GPIO device not ready\n");
    }
}

/* Thread Stacks & Priorities */
#define UI_STACK_SIZE       4096
#define UI_PRIORITY         5

#define BLE_STACK_SIZE      2048
#define BLE_PRIORITY        6

#define SENSOR_STACK_SIZE   2048
#define SENSOR_PRIORITY     7

/* State */
static uint16_t current_voltage_mv = 3800;
static uint8_t current_soc_pct = 75;
static uint32_t current_step_count = 0;

/* Notification callback from Gadgetbridge */
static void on_notification_received(const gb_notification_t *notif) {
    printk("[GB] Notification from: %s: %s\n", notif->sender, notif->body);
    ui_show_notification(notif->sender, notif->title, notif->body);
}

/* BLE NUS RX Callback */
static void on_ble_rx(const uint8_t *data, size_t len) {
    gadgetbridge_process_rx(data, len);
}

/* -------------------------------------------------------------------------- */
/* UI Thread: Drives LVGL rendering and touch event processing                 */
/* -------------------------------------------------------------------------- */
void ui_thread_entry(void *p1, void *p2, void *p3) {
    printk("[UI] UI thread started\n");

    /* Ensure backlight is ON immediately */
    backlight_init();

    const struct device *display_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
    if (!device_is_ready(display_dev)) {
        printk("[UI] ERROR: Display device not ready!\n");
        if (led_red.port && device_is_ready(led_red.port)) {
            gpio_pin_set_dt(&led_red, 1); /* Red ON: Display init failed */
        }
    } else {
        printk("[UI] Display device ready, turning blanking off...\n");
        int ret = display_blanking_off(display_dev);
        printk("[UI] display_blanking_off returned: %d\n", ret);
        if (led_blue.port && device_is_ready(led_blue.port)) {
            gpio_pin_set_dt(&led_blue, 1); /* Blue ON: Display initialized successfully */
        }
    }

    ui_init();

    /* Force immediate display refresh */
    lv_refr_now(NULL);

    printk("[UI] Entering LVGL main loop\n");
    while (1) {
        lv_timer_handler();
        k_msleep(5);
    }
}
K_THREAD_DEFINE(ui_thread_id, UI_STACK_SIZE, ui_thread_entry, NULL, NULL, NULL,
                UI_PRIORITY, 0, 0);

/* -------------------------------------------------------------------------- */
/* BLE Thread: Periodic telemetry and keep-alive with Gadgetbridge             */
/* -------------------------------------------------------------------------- */
void ble_thread_entry(void *p1, void *p2, void *p3) {
    gadgetbridge_init(on_notification_received);
    ble_nus_init(on_ble_rx);

    while (1) {
        if (ble_nus_is_connected()) {
            /* Sync battery and status every 30 seconds */
            gadgetbridge_tx_status(current_soc_pct, false);
            gadgetbridge_tx_activity(current_step_count);
        }
        k_sleep(K_SECONDS(30));
    }
}
K_THREAD_DEFINE(ble_thread_id, BLE_STACK_SIZE, ble_thread_entry, NULL, NULL, NULL,
                BLE_PRIORITY, 0, 0);

/* -------------------------------------------------------------------------- */
/* Sensor Thread: RTC time and battery monitoring                             */
/* -------------------------------------------------------------------------- */
void sensor_thread_entry(void *p1, void *p2, void *p3) {
    battery_init();
    rtc_sync_init();

    while (1) {
        /* Read Battery */
        uint16_t v_mv = 0;
        uint8_t soc = 0;
        if (battery_read(&v_mv, &soc) == 0) {
            current_voltage_mv = v_mv;
            current_soc_pct = soc;
            ui_update_battery(soc, false);
        }

        /* Read RTC Time */
        struct tm timeinfo;
        if (rtc_sync_get_time(&timeinfo) == 0) {
            ui_update_time(timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
        }

        k_sleep(K_SECONDS(1));
    }
}
K_THREAD_DEFINE(sensor_thread_id, SENSOR_STACK_SIZE, sensor_thread_entry, NULL, NULL, NULL,
                SENSOR_PRIORITY, 0, 0);

int main(void) {
    leds_init();

    if (IS_ENABLED(CONFIG_USB_DEVICE_STACK)) {
        usb_enable(NULL);
        const struct device *const console_dev = DEVICE_DT_GET_OR_NULL(DT_CHOSEN(zephyr_console));
        if (console_dev && device_is_ready(console_dev)) {
            uint32_t dtr = 0;
            for (int i = 0; i < 10; i++) {
                uart_line_ctrl_get(console_dev, UART_LINE_CTRL_DTR, &dtr);
                if (dtr) break;
                k_msleep(100);
            }
        }
    }

    printk("\n=========================================\n");
    printk(" --- XiaoWatch Zephyr RTOS Starting ---  \n");
    printk(" Board: Seeed XIAO nRF52840 (xiao_ble)   \n");
    printk(" Target Display: GC9A01A 240x240 Circular\n");
    printk(" Kernel version: %s\n", KERNEL_VERSION_STRING);
    printk("=========================================\n\n");

    uint32_t uptime_sec = 0;
    while (1) {
        k_sleep(K_SECONDS(1));
        uptime_sec++;
        if (led_green.port && device_is_ready(led_green.port)) {
            gpio_pin_toggle_dt(&led_green);
        }
        printk("[Heartbeat %u] Up: %us | Bat: %d%% (%dmV) | BLE: %s\n",
               uptime_sec, uptime_sec, current_soc_pct, current_voltage_mv,
               ble_nus_is_connected() ? "Connected" : "Advertising");
    }

    return 0;
}

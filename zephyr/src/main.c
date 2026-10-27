#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/usb/usb_device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/printk.h>
#include <zephyr/version.h>
#include <lvgl.h>

#include "watch_state.h"
#include "ui/ui.h"
#include "ble/ble_nus.h"
#include "ble/gadgetbridge.h"
#include "sensors/battery.h"
#include "sensors/rtc_sync.h"
#include "sensors/imu.h"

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
            printk("[Backlight] Display backlight ON (P1.11 / D6)\n");
            return;
        }
        printk("[Backlight] Failed to configure pin (%d)\n", ret);
    }
}

/* Thread Stacks & Priorities */
#define UI_STACK_SIZE       4096
#define UI_PRIORITY         5

#define BLE_STACK_SIZE      2048
#define BLE_PRIORITY        6

#define SENSOR_STACK_SIZE   2048
#define SENSOR_PRIORITY     7

/* Notification callback from Gadgetbridge */
static void on_notification_received(const gb_notification_t *notif) {
    printk("[GB] Notification from %s: %s\n", notif->sender, notif->body);
    ws_post_notification(notif);
}

/* BLE NUS RX Callback */
static void on_ble_rx(const uint8_t *data, size_t len) {
    gadgetbridge_process_rx(data, len);
}

/* -------------------------------------------------------------------------- */
/* UI Thread: Exclusively drives LVGL rendering and sleep/wake management     */
/* -------------------------------------------------------------------------- */
void ui_thread_entry(void *p1, void *p2, void *p3) {
    printk("[UI] UI thread started\n");
    backlight_init();

    const struct device *display_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
    if (!device_is_ready(display_dev)) {
        printk("[UI] ERROR: Display device not ready!\n");
        if (led_red.port && device_is_ready(led_red.port)) {
            gpio_pin_set_dt(&led_red, 1);
        }
    } else {
        printk("[UI] Display ready, turning blanking off...\n");
        display_blanking_off(display_dev);
        if (led_blue.port && device_is_ready(led_blue.port)) {
            gpio_pin_set_dt(&led_blue, 1);
        }
    }

    ui_init();
    lv_refr_now(NULL);

    /* Record start activity */
    ws_activity();

    bool is_sleeping = false;
    uint32_t last_sec = 99;

    while (1) {
        /* Check Wake Request */
        if (ws_take_wake_request()) {
            if (is_sleeping) {
                printk("[Power] Waking display from sleep\n");
                if (bl.port && device_is_ready(bl.port)) {
                    gpio_pin_set_dt(&bl, 1);
                }
                is_sleeping = false;
            }
        }

        /* Check Sleep Inactivity (configurable timeout) */
        uint32_t timeout_sec = ws_get_sleep_timeout_sec();
        if (timeout_sec > 0) {
            int64_t idle_time = k_uptime_get() - ws_last_activity_ms();
            if (idle_time > ((int64_t)timeout_sec * 1000) && !is_sleeping) {
                printk("[Power] %us inactivity: Dimming display to sleep\n", timeout_sec);
                if (bl.port && device_is_ready(bl.port)) {
                    gpio_pin_set_dt(&bl, 0);
                }
                is_sleeping = true;
            }
        }

        /* Check Incoming Notifications */
        gb_notification_t n;
        if (ws_get_notification(&n)) {
            ui_show_notification(n.sender, n.title, n.body);
            ui_refresh_notifications();
        }

        /* Update UI from shared state */
        watch_state_t s;
        ws_get(&s);

        static int last_day = -1;
        static int last_batt = -1;
        static bool last_charging = false;
        static uint32_t last_steps = 0xFFFFFFFF;
        static uint32_t last_goal = 0;
        static bool last_ble = false;

        if (s.time_valid && s.time.tm_sec != last_sec) {
            last_sec = s.time.tm_sec;
            ui_update_time(s.time.tm_hour, s.time.tm_min, s.time.tm_sec);

            if (s.time.tm_mday != last_day) {
                last_day = s.time.tm_mday;
                ui_update_date(s.time.tm_year + 1900, s.time.tm_mon + 1,
                               s.time.tm_mday, s.time.tm_wday);
            }
            if (s.batt_pct != last_batt || s.charging != last_charging) {
                last_batt = s.batt_pct;
                last_charging = s.charging;
                ui_update_battery(s.batt_pct, s.charging);
            }
            if (s.steps != last_steps || s.step_goal != last_goal) {
                last_steps = s.steps;
                last_goal = s.step_goal;
                ui_update_steps(s.steps, s.step_goal);
            }
            if (s.ble_connected != last_ble) {
                last_ble = s.ble_connected;
                ui_update_ble(s.ble_connected);
            }
        }

        lv_timer_handler();
        k_msleep(is_sleeping ? 150 : 10);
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
            watch_state_t s;
            ws_get(&s);
            gadgetbridge_tx_status(s.batt_pct, s.charging);
            k_msleep(100);
            gadgetbridge_tx_activity(s.steps);
        }
        k_sleep(K_SECONDS(30));
    }
}
K_THREAD_DEFINE(ble_thread_id, BLE_STACK_SIZE, ble_thread_entry, NULL, NULL, NULL,
                BLE_PRIORITY, 0, 0);

/* -------------------------------------------------------------------------- */
/* Sensor Thread: RTC time, battery monitoring, and IMU pedometer             */
/* -------------------------------------------------------------------------- */
void sensor_thread_entry(void *p1, void *p2, void *p3) {
    battery_init();
    rtc_sync_init();
    int imu_ret = imu_init();
    if (imu_ret == 0) {
        printk("[Sensors] IMU initialized successfully\n");
    } else {
        printk("[Sensors] IMU init warning (code %d)\n", imu_ret);
    }

    uint32_t loop_count = 0;

    while (1) {
        loop_count++;

        /* 1. Fast path: IMU accelerometer for Wrist-Raise Wake (every 100ms) */
        if (imu_is_ok() && ws_get_wrist_wake_en()) {
            int16_t ax = 0, ay = 0, az = 0;
            if (imu_read_accel_mg(&ax, &ay, &az) == 0) {
                int32_t mag_sq = (int32_t)ax * ax + (int32_t)ay * ay + (int32_t)az * az;
                /* 1.4g -> mag_sq > 1,960,000, 0.6g -> mag_sq < 360,000 */
                if (mag_sq > 1960000 || mag_sq < 360000) {
                    ws_activity();
                }
            }
        }

        /* 2. Slower path: RTC, Battery, and Steps (every 1 second) */
        if (loop_count % 10 == 0) {
            /* RTC Time */
            struct tm timeinfo;
            uint8_t cur_hour = 0;
            if (rtc_sync_get_time(&timeinfo) == 0) {
                ws_set_time(&timeinfo);
                cur_hour = timeinfo.tm_hour;
            }

            /* Battery */
            uint16_t v_mv = 0;
            uint8_t soc = 0;
            if (battery_read(&v_mv, &soc) == 0) {
                bool charging = battery_is_charging();
                ws_set_battery(v_mv, soc, charging);
            }

            /* IMU Steps */
            if (imu_is_ok()) {
                uint16_t steps = 0;
                if (imu_read_steps(&steps) == 0) {
                    ws_record_step_increment(cur_hour, (uint32_t)steps);
                    ws_set_steps((uint32_t)steps, true);
                }
            }
        }

        k_msleep(100);
    }
}
K_THREAD_DEFINE(sensor_thread_id, SENSOR_STACK_SIZE, sensor_thread_entry, NULL, NULL, NULL,
                SENSOR_PRIORITY, 0, 0);

/* -------------------------------------------------------------------------- */
/* Main: System startup, USB line control, and Heartbeat Loop                 */
/* -------------------------------------------------------------------------- */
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
    printk(" Watch Face: Authentic Pilot Face        \n");
    printk("=========================================\n\n");

    uint32_t uptime_sec = 0;
    while (1) {
        k_sleep(K_SECONDS(1));
        uptime_sec++;
        if (led_green.port && device_is_ready(led_green.port)) {
            gpio_pin_toggle_dt(&led_green);
        }

        watch_state_t s;
        ws_get(&s);

        printk("[Heartbeat %u] Up: %us | Bat: %d%% (%dmV, %s) | Steps: %u | IMU: %s | BLE: %s\n",
               uptime_sec, uptime_sec, s.batt_pct, s.batt_mv,
               s.charging ? "CHG" : "DISCHG", s.steps,
               s.imu_ok ? "OK" : "NO_INIT",
               s.ble_connected ? "Connected" : "Adv");
    }

    return 0;
}

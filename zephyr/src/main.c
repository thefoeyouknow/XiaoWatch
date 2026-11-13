#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/pm/device.h>
#include <zephyr/usb/usb_device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/printk.h>
#include <zephyr/logging/log.h>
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

/* Backlight PWM (PWM0 on D6 / P1.11) and fallback GPIO */
static const struct pwm_dt_spec bl_pwm = PWM_DT_SPEC_GET_OR(DT_ALIAS(pwm_backlight), {0});
static const struct gpio_dt_spec bl_gpio = GPIO_DT_SPEC_GET_OR(DT_ALIAS(backlight), gpios, {0});
static bool use_pwm_bl = false;
static uint8_t current_bl_pct = 255;

/* Hardware Onboard LEDs (Seeed XIAO nRF52840 Sense) - kept strictly OFF to save ~7.5mA */
static const struct gpio_dt_spec led_red = GPIO_DT_SPEC_GET_OR(DT_ALIAS(led0), gpios, {0});
static const struct gpio_dt_spec led_green = GPIO_DT_SPEC_GET_OR(DT_ALIAS(led1), gpios, {0});
static const struct gpio_dt_spec led_blue = GPIO_DT_SPEC_GET_OR(DT_ALIAS(led2), gpios, {0});

static void leds_init_off(void) {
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

static void suspend_unused_peripherals(void) {
#if DT_NODE_EXISTS(DT_NODELABEL(p25q16h))
    /* Put onboard 2MB QSPI NOR flash into Deep Power-Down (<0.5 uA) */
    const struct device *qspi_flash = DEVICE_DT_GET(DT_NODELABEL(p25q16h));
    if (device_is_ready(qspi_flash)) {
        pm_device_action_run(qspi_flash, PM_DEVICE_ACTION_SUSPEND);
    }
#endif
}

static void backlight_set_pct(uint8_t pct) {
    if (pct > 100) {
        pct = 100;
    }
    if (pct == current_bl_pct) {
        return;
    }
    current_bl_pct = pct;

    if (use_pwm_bl) {
        if (pct == 0) {
            /* Duty 0%: pwm_nrfx_set_cycles sets pin LOW and stops PWM peripheral (0 uA) */
            pwm_set_pulse_dt(&bl_pwm, 0);
            return;
        }

        /*
         * Map percentage to discrete duty cycle steps for smooth visual dimming.
         * Keep duty_pct strictly in 20..99 so 0 < pulse < period is always true.
         */
        uint32_t duty_pct = pct;
        if (pct <= 25) {
            duty_pct = 20;
        } else if (pct <= 50) {
            duty_pct = 45;
        } else if (pct <= 75) {
            duty_pct = 75;
        } else {
            duty_pct = 99;
        }
        uint32_t pulse = (bl_pwm.period * duty_pct) / 100U;
        int pwm_err = pwm_set_pulse_dt(&bl_pwm, pulse);
        if (pwm_err != 0) {
            LOG_ERR("[Power] pwm_set_pulse_dt failed (%d)", pwm_err);
        }
    } else if (bl_gpio.port && device_is_ready(bl_gpio.port)) {
        gpio_pin_set_dt(&bl_gpio, pct > 0 ? 1 : 0);
    }
}

static void backlight_init(void) {
    if (bl_pwm.dev && pwm_is_ready_dt(&bl_pwm)) {
        use_pwm_bl = true;
        backlight_set_pct(ws_get_brightness_pct());
        return;
    }
    if (bl_gpio.port && device_is_ready(bl_gpio.port)) {
        gpio_pin_configure_dt(&bl_gpio, GPIO_OUTPUT_ACTIVE);
        backlight_set_pct(ws_get_brightness_pct());
    }
}

static uint8_t compute_effective_brightness(const watch_state_t *s) {
    uint8_t target = s->brightness_pct;
    /* Automatic low-battery power saver: cap brightness at 25% when below 20% and discharging */
    if (s->batt_pct > 0 && s->batt_pct < 20 && !s->charging && target > 25) {
        target = 25;
    }
    return target;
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
    ws_post_notification(notif);
}

/* BLE NUS RX Callback */
static void on_ble_rx(const uint8_t *data, size_t len) {
    gadgetbridge_process_rx(data, len);
}

/* -------------------------------------------------------------------------- */
/* UI Thread: Event-driven LVGL rendering & deep display sleep management     */
/* -------------------------------------------------------------------------- */
void ui_thread_entry(void *p1, void *p2, void *p3) {
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    const struct device *display_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));

    if (device_is_ready(display_dev)) {
        display_blanking_off(display_dev);
    }

    ui_init();
    lv_refr_now(NULL);
    backlight_init();

    /* Record initial activity */
    ws_activity();

    bool is_sleeping = false;
    int last_sec = -1;
    int last_day = -1;
    int last_batt = -1;
    bool last_charging = false;
    uint32_t last_steps = 0xFFFFFFFF;
    uint32_t last_goal = 0;
    bool last_ble = false;

    while (1) {
        /* Consume any wake requests that occurred while already awake */
        ws_take_wake_request();

        /* Check Incoming Notifications */
        gb_notification_t n;
        if (ws_get_notification(&n)) {
            ui_show_notification(n.sender, n.title, n.body);
            ui_refresh_notifications();
        }

        /* Update UI from shared state */
        watch_state_t s;
        ws_get(&s);

        backlight_set_pct(compute_effective_brightness(&s));

        if (s.time_valid && s.time.tm_sec != last_sec) {
            last_sec = s.time.tm_sec;
            ui_update_time(s.time.tm_hour, s.time.tm_min, s.time.tm_sec);

            if (s.time.tm_mday != last_day) {
                last_day = s.time.tm_mday;
                ui_update_date(s.time.tm_year + 1900, s.time.tm_mon + 1,
                               s.time.tm_mday, s.time.tm_wday);
            }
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

        lv_timer_handler();

        /* Check Sleep Inactivity (configurable timeout) */
        uint32_t timeout_sec = s.sleep_timeout_sec;
        if (timeout_sec > 0) {
            int64_t idle_time = k_uptime_get() - ws_last_activity_ms();
            if (idle_time >= ((int64_t)timeout_sec * 1000)) {
                LOG_INF("[Power] Entering sleep (idle %lld ms)", idle_time);

                /* 1. Turn off backlight PWM (suspends PWM0 peripheral & drives P1.11 LOW) */
                backlight_set_pct(0);

                /* 2. Blank and suspend GC9A01A panel (DISPOFF 0x28 + SLPIN 0x10 -> ~15 uA) */
                if (device_is_ready(display_dev)) {
                    int b_err = display_blanking_on(display_dev);
                    int p_err = pm_device_action_run(display_dev, PM_DEVICE_ACTION_SUSPEND);
                    if (b_err != 0 || (p_err != 0 && p_err != -EALREADY)) {
                        LOG_ERR("[Power] Display sleep failed (blank=%d, pm=%d)", b_err, p_err);
                    }
                }

                /* 3. Switch BLE advertising to slow low-power interval if disconnected */
                ble_nus_set_low_power_adv(true);

                is_sleeping = true;
                ws_set_sleeping(true);

                /* Flush any pending touch interrupt so P1.12 is deasserted before sleep */
                ui_touch_flush();
                ws_clear_wake_state();

                /*
                 * Dedicated low-power sleep loop: zero LVGL redraws and zero SPI traffic.
                 * Wakes immediately on touch ISR, IMU wrist-raise ISR, BLE notification,
                 * or direct touch INT pin level check.
                 */
                while (is_sleeping) {
                    ws_wait_for_ui_wake(K_MSEC(500));

                    bool req = ws_take_wake_request();
                    bool tch = ui_is_touch_pressed();
                    if (req || tch) {
                        LOG_INF("[Power] Waking (req=%d, touch=%d)", req, tch);
                        ws_activity_tagged("ui_wake");
                        ws_clear_wake_state();
                        ui_touch_flush();
                        is_sleeping = false;
                        break;
                    }
                }

                /* 4. Resume GC9A01A panel (SLPOUT 0x11 + DISPON 0x29) */
                ws_set_sleeping(false);
                ble_nus_set_low_power_adv(false);

                if (device_is_ready(display_dev)) {
                    int p_err = pm_device_action_run(display_dev, PM_DEVICE_ACTION_RESUME);
                    if (p_err != 0 && p_err != -EALREADY) {
                        LOG_ERR("[Power] Display resume failed (%d)", p_err);
                    }
                }

                /* Sync time & redraw frame buffer before turning backlight on */
                last_sec = -1;
                watch_state_t wake_s;
                ws_get(&wake_s);
                if (wake_s.time_valid) {
                    last_sec = wake_s.time.tm_sec;
                    ui_update_time(wake_s.time.tm_hour, wake_s.time.tm_min, wake_s.time.tm_sec);
                    if (wake_s.time.tm_mday != last_day) {
                        last_day = wake_s.time.tm_mday;
                        ui_update_date(wake_s.time.tm_year + 1900, wake_s.time.tm_mon + 1,
                                       wake_s.time.tm_mday, wake_s.time.tm_wday);
                    }
                }
                lv_obj_invalidate(lv_scr_act());
                lv_refr_now(NULL);

                if (device_is_ready(display_dev)) {
                    int b_err = display_blanking_off(display_dev);
                    if (b_err != 0) {
                        LOG_ERR("[Power] Display unblank failed (%d)", b_err);
                    }
                }
                uint8_t wake_bl = compute_effective_brightness(&wake_s);
                backlight_set_pct(wake_bl);
                LOG_INF("[Power] Wake complete (bl=%u%%)", wake_bl);
                continue;
            }
        }

        /* 30ms frame pacing (~33 FPS) when active */
        k_msleep(30);
    }
}
K_THREAD_DEFINE(ui_thread_id, UI_STACK_SIZE, ui_thread_entry, NULL, NULL, NULL,
                UI_PRIORITY, 0, 0);

/* -------------------------------------------------------------------------- */
/* BLE Thread: Delta-only telemetry to minimize radio TX power                */
/* -------------------------------------------------------------------------- */
void ble_thread_entry(void *p1, void *p2, void *p3) {
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    gadgetbridge_init(on_notification_received);
    ble_nus_init(on_ble_rx);

    int last_tx_batt = -1;
    bool last_tx_chg = false;
    uint32_t last_tx_steps = 0xFFFFFFFF;
    uint32_t keepalive_cycles = 0;

    while (1) {
        k_sleep(K_SECONDS(60));

        if (ble_nus_is_connected()) {
            watch_state_t s;
            ws_get(&s);
            keepalive_cycles++;

            /* Only transmit battery status when changed or every 10 minutes */
            if (s.batt_pct != last_tx_batt || s.charging != last_tx_chg || keepalive_cycles >= 10) {
                last_tx_batt = s.batt_pct;
                last_tx_chg = s.charging;
                keepalive_cycles = 0;
                gadgetbridge_tx_status(s.batt_pct, s.charging);
                k_msleep(100);
            }

            /* Only transmit step count when steps actually changed */
            if (s.steps != last_tx_steps) {
                last_tx_steps = s.steps;
                gadgetbridge_tx_activity(s.steps);
            }
        } else {
            last_tx_batt = -1;
            last_tx_steps = 0xFFFFFFFF;
        }
    }
}
K_THREAD_DEFINE(ble_thread_id, BLE_STACK_SIZE, ble_thread_entry, NULL, NULL, NULL,
                BLE_PRIORITY, 0, 0);

/* -------------------------------------------------------------------------- */
/* Sensor Thread: Low-power wrist-wake, RTC, Battery, and Pedometer sync      */
/* -------------------------------------------------------------------------- */
void sensor_thread_entry(void *p1, void *p2, void *p3) {
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    battery_init();
    rtc_sync_init();
    imu_init();

    uint32_t tick_250ms = 0;

    while (1) {
        bool sleeping = ws_is_sleeping();

        if (sleeping) {
            /*
             * While sleeping, hardware INT1 on LSM6DS3TR-C (motion wake) and CST816S touch
             * handle waking the system with zero polling overhead.
             * Sensor thread sleeps up to 30s to update steps/battery in the background.
             */
            ws_wait_for_sensor_wake(K_SECONDS(30));
            tick_250ms = 0;
            sleeping = ws_is_sleeping();
            if (sleeping) {
                /* Update steps and battery once per background cycle */
                if (imu_is_ok()) {
                    uint16_t steps = 0;
                    if (imu_read_steps(&steps) == 0) {
                        ws_set_steps((uint32_t)steps, true);
                    }
                }
                uint16_t v_mv = 0;
                uint8_t soc = 0;
                if (battery_read(&v_mv, &soc) == 0) {
                    ws_set_battery(v_mv, soc, battery_is_charging());
                }
                continue;
            }
        }

        /* RTC Time & Steps: every 1s (4 ticks) when awake */
        if (tick_250ms % 4 == 0) {
            struct tm timeinfo;
            uint8_t cur_hour = 0;
            if (rtc_sync_get_time(&timeinfo) == 0) {
                ws_set_time(&timeinfo);
                cur_hour = timeinfo.tm_hour;
            }

            if (imu_is_ok()) {
                uint16_t steps = 0;
                if (imu_read_steps(&steps) == 0) {
                    ws_record_step_increment(cur_hour, (uint32_t)steps);
                    ws_set_steps((uint32_t)steps, true);
                }
            }
        }

        /* Battery ADC: every 15s (60 ticks) when awake */
        if (tick_250ms % 60 == 0) {
            uint16_t v_mv = 0;
            uint8_t soc = 0;
            if (battery_read(&v_mv, &soc) == 0) {
                bool charging = battery_is_charging();
                ws_set_battery(v_mv, soc, charging);
            }
        }

        tick_250ms++;
        k_msleep(250);
    }
}
K_THREAD_DEFINE(sensor_thread_id, SENSOR_STACK_SIZE, sensor_thread_entry, NULL, NULL, NULL,
                SENSOR_PRIORITY, 0, 0);

/* -------------------------------------------------------------------------- */
/* Main: System startup & deep peripheral power-down                          */
/* -------------------------------------------------------------------------- */
int main(void) {
    leds_init_off();
    suspend_unused_peripherals();

    if (IS_ENABLED(CONFIG_USB_DEVICE_STACK)) {
        /* nRF52840 USBD only activates HFXO when VBUS (5V USB) is physically attached */
        usb_enable(NULL);
    }

    /* Main thread sleeps forever; worker threads and hardware interrupts drive the watch */
    while (1) {
        k_sleep(K_FOREVER);
    }

    return 0;
}

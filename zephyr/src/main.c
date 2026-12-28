#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/pm/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/printk.h>
#include <zephyr/logging/log.h>
#include <zephyr/version.h>
#include <stdlib.h>
#include <nrfx.h>
#include <lvgl.h>

#include "watch_state.h"
#include "ui/ui.h"
#include "ble/ble_nus.h"
#include "ble/gadgetbridge.h"
#include "sensors/battery.h"
#include "sensors/rtc_sync.h"
#include "sensors/imu.h"
#include "sensors/max30102.h"
#include "periph/slot_mode.h"
#include "periph/usonic.h"
#include "periph/flight_log.h"
#include "periph/health_log.h"
#include "periph/power_track.h"
#include "periph/alarms.h"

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
        int rc = pm_device_action_run(qspi_flash, PM_DEVICE_ACTION_SUSPEND);
        LOG_INF("[Power] QSPI flash DPD suspend: %d", rc);
    }
#endif
}

static void backlight_set_pct(uint8_t pct) {
    if (pct > 100U) {
        pct = 100U;
    }
    if (pct == current_bl_pct) {
        return;
    }
    current_bl_pct = pct;

    if (use_pwm_bl) {
        if (pct == 0U) {
            /* Duty 0%: pwm_nrfx_set_cycles sets pin LOW and stops PWM peripheral (0 uA) */
            pwm_set_pulse_dt(&bl_pwm, 0);
            return;
        }

        /*
         * Smooth piecewise-linear gamma map (1..100% -> 3..99% PWM duty):
         * preserves exact user presets (25->20%, 50->45%, 75->75%, 100->99%)
         * while allowing silky continuous fade-in, fade-out, and pre-sleep dimming.
         */
        uint32_t duty_pct;
        if (pct <= 25U) {
            duty_pct = 3U + ((uint32_t)pct * 17U) / 25U;
        } else if (pct <= 50U) {
            duty_pct = 20U + ((uint32_t)(pct - 25U) * 25U) / 25U;
        } else if (pct <= 75U) {
            duty_pct = 45U + ((uint32_t)(pct - 50U) * 30U) / 25U;
        } else {
            duty_pct = 75U + ((uint32_t)(pct - 75U) * 24U) / 25U;
        }
        if (duty_pct < 3U) duty_pct = 3U;
        if (duty_pct > 99U) duty_pct = 99U;

        uint32_t pulse = (bl_pwm.period * duty_pct) / 100U;
        int pwm_err = pwm_set_pulse_dt(&bl_pwm, pulse);
        if (pwm_err != 0) {
            LOG_ERR("[Power] pwm_set_pulse_dt failed (%d)", pwm_err);
        }
    } else if (bl_gpio.port && device_is_ready(bl_gpio.port)) {
        gpio_pin_set_dt(&bl_gpio, pct > 0U ? 1 : 0);
    }
}

static void backlight_ramp_to(uint8_t target_pct, uint16_t dur_ms) {
    if (target_pct > 100U) {
        target_pct = 100U;
    }
    if (!use_pwm_bl || dur_ms < 20U) {
        backlight_set_pct(target_pct);
        return;
    }
    int start = (current_bl_pct <= 100U) ? (int)current_bl_pct : 0;
    int end = (int)target_pct;
    if (start == end) {
        return;
    }
    int steps = (int)(dur_ms / 10U);
    if (steps < 2) steps = 2;
    if (steps > 25) steps = 25;

    for (int i = 1; i <= steps; i++) {
        int val = start + ((end - start) * i) / steps;
        if (val < 0) val = 0;
        if (val > 100) val = 100;
        backlight_set_pct((uint8_t)val);
        if (i < steps) {
            k_msleep(10);
        }
    }
    flight_log_wdt_feed();
}

static void backlight_init(void) {
    if (bl_pwm.dev && pwm_is_ready_dt(&bl_pwm)) {
        use_pwm_bl = true;
        backlight_set_pct(0);
        backlight_ramp_to(ws_get_brightness_pct(), 140);
        return;
    }
    if (bl_gpio.port && device_is_ready(bl_gpio.port)) {
        gpio_pin_configure_dt(&bl_gpio, GPIO_OUTPUT_ACTIVE);
        backlight_set_pct(ws_get_brightness_pct());
    }
}

static uint8_t compute_effective_brightness(const watch_state_t *s, bool desk_active) {
    uint8_t target = s->brightness_pct;
    if (desk_active) {
        uint8_t desk_bl = 20U;
        if (s->time_valid) {
            int mins = s->time.tm_hour * 60 + s->time.tm_min;
            if (mins >= (22 * 60 + 30) || mins < (6 * 60 + 30)) {
                desk_bl = 15U;
            }
        }
        return (desk_bl < target) ? desk_bl : target;
    }
    /* Night-time auto-dim (22:30 - 06:30): cap at 25% unless user explicitly chose 100% max */
    if (s->time_valid && target <= 75U && target > 25U) {
        int mins = s->time.tm_hour * 60 + s->time.tm_min;
        if (mins >= (22 * 60 + 30) || mins < (6 * 60 + 30)) {
            target = 25U;
        }
    }
    /* Automatic low-battery power saver: cap brightness at 25% when below 20% and discharging */
    if (s->batt_pct > 0 && s->batt_pct < 20 && !s->charging && target > 25) {
        target = 25;
    }
    return target;
}

/* Thread Stacks & Priorities */
#define UI_STACK_SIZE       4096
#define UI_PRIORITY         1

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

/* Wait until LVGL's background flush thread finishes its last SPI3 transfer */
static void wait_for_lvgl_flush_idle(void) {
    lv_disp_t *disp = lv_disp_get_default();
    if (!disp || !disp->driver || !disp->driver->draw_buf) {
        return;
    }
    int i;
    for (i = 0; i < 60 && disp->driver->draw_buf->flushing; i++) {
        k_msleep(5);
    }
    if (disp->driver->draw_buf->flushing) {
        LOG_ERR("[UI] LVGL flush timeout! (flushing=1, PSEL=%08x/%08x/%08x)",
                NRF_SPIM3->PSEL.SCK, NRF_SPIM3->PSEL.MOSI, NRF_SPIM3->PSEL.MISO);
        flight_log_printf("ERR lvgl_flush_to psel=%x/%x/%x",
                          NRF_SPIM3->PSEL.SCK, NRF_SPIM3->PSEL.MOSI, NRF_SPIM3->PSEL.MISO);
    }
}

/* -------------------------------------------------------------------------- */
/* UI Thread: Event-driven LVGL rendering & deep display sleep management     */
/* -------------------------------------------------------------------------- */
void ui_thread_entry(void *p1, void *p2, void *p3) {
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    const struct device *display_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
    const struct device *spi3_dev = DEVICE_DT_GET(DT_NODELABEL(spi3));

    ui_init();
    lv_refr_now(NULL);
    wait_for_lvgl_flush_idle();
    if (device_is_ready(display_dev)) {
        int b_err = display_blanking_off(display_dev);
        LOG_INF("[UI] Display boot ready (unblank=%d, PSEL=%02x/%02x/%02x)",
                b_err, NRF_SPIM3->PSEL.SCK & 0xFFU,
                NRF_SPIM3->PSEL.MOSI & 0xFFU, NRF_SPIM3->PSEL.MISO & 0xFFU);
    }
    backlight_init();

    /* Record initial activity */
    ws_activity();

    bool is_sleeping = false;
    bool quick_glance = false;
    bool last_wake_was_imu = false;
    bool last_wake_was_touch = false;
    bool pre_dim_active = false;
    bool touch_wake_quarantined = false;
    uint8_t touch_loop_streak = 0;
    uint8_t touch_quarantine_lvl = 0;
    uint32_t last_sleep_sec = 0;
    int64_t touch_quarantine_until_ms = 0;
    int64_t touch_last_release_ms = 0;
    int64_t glance_start_ms = 0;
    int last_sec = -1;
    int last_day = -1;
    int last_batt = -1;
    bool last_charging = false;
    bool last_vbus = slot_mode_usb_vbus_active();
    uint8_t last_desk_mode = ws_get_desk_mode();
    uint32_t last_steps = 0xFFFFFFFF;
    uint32_t last_goal = 0;
    bool last_ble = false;
    uint32_t last_notif_gen = ws_notif_get_gen();
    uint32_t last_wx_gen = ws_weather_get_gen();
    uint32_t last_med_gen = ws_media_get_gen();
    uint32_t last_cal_gen = ws_cal_get_gen();
    uint32_t last_cfg_gen = ws_cfg_get_gen();
    uint32_t last_hr_gen = ws_hr_get_gen();
    uint32_t last_call_gen = ws_call_get_gen();
    uint32_t last_alm_gen = alarms_get_gen();
    int64_t last_alm_pulse_ms = 0;
    int64_t last_call_pulse_ms = 0;

    while (1) {
        flight_log_wdt_feed();
        flight_log_set_stage(FL_STAGE_AWAKE);

        /* Consume any wake requests that occurred while already awake */
        ws_take_wake_request();

        /* Show BLE OTA bookend modals immediately */
        if (ws_take_ota_entering()) {
            ui_show_ota_entering();
            lv_refr_now(NULL);
            wait_for_lvgl_flush_idle();
            backlight_set_pct(80U);
        }
        if (ws_take_just_updated()) {
            ui_show_update_complete(XW_FW_VERSION);
        }

        /* Check Incoming Notifications */
        gb_notification_t n;
        if (ws_get_notification(&n)) {
            ui_show_notification(n.sender, n.title, n.body);
            ui_refresh_notifications();
            last_notif_gen = ws_notif_get_gen();
            usonic_play_pattern(USONIC_PAT_NOTIF);
        }

        /* Sync phone-side notification updates/removals (notify~ / notify-) */
        uint32_t cur_ng = ws_notif_get_gen();
        if (cur_ng != last_notif_gen) {
            last_notif_gen = cur_ng;
            ui_refresh_notifications();
        }

        /* Sync incoming/ended phone calls immediately (even over watch face) */
        uint32_t cur_cg = ws_call_get_gen();
        if (cur_cg != last_call_gen) {
            last_call_gen = cur_cg;
            ui_refresh_call();
            ws_call_t c_chk;
            ws_get_call(&c_chk);
            if (c_chk.active && c_chk.incoming) {
                usonic_play_pattern(USONIC_PAT_CALL);
                last_call_pulse_ms = k_uptime_get();
            } else {
                usonic_stop_all();
            }
        }

        /* Sync alarms / ringing modal immediately */
        uint32_t cur_ag = alarms_get_gen();
        if (cur_ag != last_alm_gen) {
            last_alm_gen = cur_ag;
            ui_refresh_alarm();
            if (alarms_is_ringing()) {
                usonic_play_pattern(USONIC_PAT_ALARM);
                last_alm_pulse_ms = k_uptime_get();
            }
        }

        /* Check countdown timer expiry while awake */
        if (ui_timer_check_expired()) {
            ui_refresh_timer_modal();
            usonic_play_pattern(USONIC_PAT_ALARM);
            last_alm_pulse_ms = k_uptime_get();
        }

        /* Repeat haptic/audio cadence while alarm, countdown timer, or incoming call is actively ringing */
        bool alm_ring = alarms_is_ringing();
        bool tmr_ring = ui_timer_is_ringing();
        ws_call_t cur_call;
        ws_get_call(&cur_call);
        bool call_ring = cur_call.active && cur_call.incoming;

        int64_t now_ui_ms = k_uptime_get();
        if ((alm_ring || tmr_ring) && (now_ui_ms - last_alm_pulse_ms) >= 1600LL) {
            last_alm_pulse_ms = now_ui_ms;
            usonic_play_pattern(USONIC_PAT_ALARM);
        } else if (!alm_ring && !tmr_ring && call_ring && (now_ui_ms - last_call_pulse_ms) >= 2200LL) {
            last_call_pulse_ms = now_ui_ms;
            usonic_play_pattern(USONIC_PAT_CALL);
        }

        /* Update UI from shared state (skip mid-swipe so 1Hz ticks never stall a panel slide) */
        watch_state_t s;
        ws_get(&s);

        /* Fast <100 ms USB 5V VBUS tracking for Desk / Nightstand Mode */
        bool vbus_now = slot_mode_usb_vbus_active();
        if (vbus_now && !last_vbus) {
            ui_desk_clear_dismissed();
            if (s.desk_mode > 0U) {
                ui_desk_show();
            }
        } else if (!vbus_now && last_vbus) {
            ui_desk_hide();
            ui_desk_clear_dismissed();
            ui_hide_charging_status();
        }
        if (s.desk_mode != last_desk_mode) {
            last_desk_mode = s.desk_mode;
            if (s.desk_mode == 0U) {
                ui_desk_hide();
            } else if (vbus_now) {
                ui_desk_clear_dismissed();
                ui_desk_show();
            }
        }
        last_vbus = vbus_now;
        if (ui_desk_is_active() && (!vbus_now || s.desk_mode == 0U)) {
            ui_desk_hide();
        }
        bool desk_keep_awake = ui_desk_is_active() && (s.desk_mode == 2U);

        /* Compute idle / pre-sleep dim state ahead of backlight update */
        uint32_t timeout_sec = s.sleep_timeout_sec;
        int64_t last_act = ws_last_activity_ms();
        if (quick_glance && last_act > glance_start_ms) {
            quick_glance = false;
        }
        uint32_t eff_timeout_sec = (quick_glance && timeout_sec > 6U) ? 6U : timeout_sec;
        int64_t idle_time = k_uptime_get() - last_act;
        bool pre_dim_now = (timeout_sec >= 10U && !quick_glance && !alm_ring && !tmr_ring && !call_ring &&
                            !desk_keep_awake &&
                            idle_time >= ((int64_t)(eff_timeout_sec - 2U) * 1000LL) &&
                            idle_time < ((int64_t)eff_timeout_sec * 1000LL));

        if (!ui_is_sliding()) {
            uint8_t eff_bl = compute_effective_brightness(&s, ui_desk_is_active());
            if (pre_dim_now) {
                uint8_t dim_bl = (eff_bl > 18U) ? 18U : ((eff_bl > 10U) ? 10U : eff_bl);
                if (!pre_dim_active) {
                    pre_dim_active = true;
                    backlight_ramp_to(dim_bl, 80);
                } else {
                    backlight_set_pct(dim_bl);
                }
            } else {
                pre_dim_active = false;
                backlight_set_pct(eff_bl);
            }

            uint32_t cur_wg = ws_weather_get_gen();
            if (cur_wg != last_wx_gen) {
                last_wx_gen = cur_wg;
                ui_refresh_weather();
            }

            uint32_t cur_mg = ws_media_get_gen();
            if (cur_mg != last_med_gen) {
                last_med_gen = cur_mg;
                ui_refresh_media();
            }

            uint32_t cur_calg = ws_cal_get_gen();
            if (cur_calg != last_cal_gen) {
                last_cal_gen = cur_calg;
                ui_refresh_calendar();
            }

            uint32_t cur_cfgg = ws_cfg_get_gen();
            if (cur_cfgg != last_cfg_gen) {
                last_cfg_gen = cur_cfgg;
                ui_refresh_style();
                ui_refresh_settings();
            }

            uint32_t cur_hrg = ws_hr_get_gen();
            if (cur_hrg != last_hr_gen) {
                last_hr_gen = cur_hrg;
                ui_refresh_hr();
            }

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
                bool was_boot = (last_batt < 0);
                bool was_chg = last_charging;
                last_batt = s.batt_pct;
                last_charging = s.charging;
                ui_update_battery(s.batt_pct, s.charging);
                if (!was_boot && !was_chg && s.charging && s.desk_mode == 0U) {
                    bool full = power_track_is_full();
                    ui_show_charging_status(s.batt_pct, s.batt_mv, full);
                } else if (!was_boot && was_chg && !s.charging) {
                    ui_hide_charging_status();
                }
            }

            if (ui_desk_is_active()) {
                ui_desk_update();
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

        uint32_t next_ms = lv_timer_handler();

        /* Stream direct-to-LCD RGB565 SD Photo AFTER LVGL's SPI3 flush is completely idle */
        if (ui_consume_photo_draw_req()) {
            wait_for_lvgl_flush_idle();
            ui_draw_active_photo(display_dev);
        }

        /* Check Sleep Inactivity (configurable timeout; suppressed while alarm, timer, call, or Always-On Desk Mode) */
        if (timeout_sec > 0 && !alm_ring && !tmr_ring && !call_ring && !desk_keep_awake) {
            if (idle_time >= ((int64_t)eff_timeout_sec * 1000)) {
                bool untouched_imu_sleep = last_wake_was_imu && quick_glance;
                bool had_touch_pts = ui_consume_touch_had_pts();
                if (last_wake_was_touch) {
                    if (last_sleep_sec <= 2U && !had_touch_pts) {
                        if (touch_loop_streak < 255U) {
                            touch_loop_streak++;
                        }
                    } else if (last_sleep_sec <= 2U && idle_time >= ((int64_t)eff_timeout_sec * 1000) &&
                               touch_loop_streak < 255U) {
                        /* Rapid slp<=2s loop that timed out (even with phantom pts) still increments streak */
                        touch_loop_streak++;
                    } else if (last_sleep_sec > 5U) {
                        touch_loop_streak = 0;
                    }
                    if (touch_loop_streak >= 2U && !touch_wake_quarantined) {
                        int64_t now_q = k_uptime_get();
                        if (touch_last_release_ms > 0 && (now_q - touch_last_release_ms) < 600000LL) {
                            if (touch_quarantine_lvl < 2U) {
                                touch_quarantine_lvl++;
                            }
                        } else {
                            touch_quarantine_lvl = 0U;
                        }
                        static const uint32_t q_hold_s[3] = { 30U, 120U, 300U };
                        uint32_t hold_s = q_hold_s[touch_quarantine_lvl];
                        touch_wake_quarantined = true;
                        touch_quarantine_until_ms = now_q + ((int64_t)hold_s * 1000LL);
                        flight_log_printf("TOUCH_GUARD quarantine lvl=%u hold=%us streak=%u pts=%d",
                                          touch_quarantine_lvl, hold_s,
                                          touch_loop_streak, had_touch_pts ? 1 : 0);
                    }
                } else {
                    touch_loop_streak = 0;
                }
                quick_glance = false;
                last_wake_was_imu = false;
                last_wake_was_touch = false;
                pre_dim_active = false;
                LOG_INF("[Power] Entering sleep (idle %lld ms)", idle_time);
                flight_log_set_stage(FL_STAGE_SLEEP_ENTER);
                flight_log_printf("SLEEP enter idle=%lldms batt=%umV(%u%%) steps=%u ble=%d vbus=%d tch=%d",
                                  idle_time, s.batt_mv, s.batt_pct, s.steps,
                                  s.ble_connected ? 1 : 0,
                                  slot_mode_usb_vbus_active() ? 1 : 0,
                                  ui_is_touch_pressed() ? 1 : 0);

                /* 1. Smoothly fade out backlight PWM, silence uSonicSD, stop HR LEDs, and drain async LVGL SPI flush */
                ws_hr_request_measure(false);
                backlight_ramp_to(0, 150);
                usonic_stop_all();
                wait_for_lvgl_flush_idle();

                /* Batch SD card flushes (>=2.5 KB log, >=3 completed health slots, or daily rollup) */
                if (flight_log_pending_bytes() >= 2560U || health_log_should_batch_flush()) {
                    flight_log_flush_sd(false);
                }

                /* 2. Blank and suspend GC9A01A panel (DISPOFF 0x28 + SLPIN 0x10 -> ~15 uA) */
                flight_log_set_stage(FL_STAGE_SLEEP_DISP_OFF);
                if (device_is_ready(display_dev)) {
                    int b_err = display_blanking_on(display_dev);
                    int p_err = pm_device_action_run(display_dev, PM_DEVICE_ACTION_SUSPEND);
                    if (b_err != 0 || (p_err != 0 && p_err != -EALREADY)) {
                        LOG_ERR("[Power] Display sleep failed (blank=%d, pm=%d)", b_err, p_err);
                        flight_log_printf("ERR disp_sleep blank=%d pm=%d", b_err, p_err);
                    }
                }

                /* Suspend SPI3 peripheral (and apply Errata 195 to save ~1.4 mA) UNLESS
                 * USB VBUS is attached in SD Card mode (host may be accessing USB MSC). */
                flight_log_set_stage(FL_STAGE_SLEEP_SPI_OFF);
                bool keep_spi3_for_usb =
                    (slot_mode_get_active() == SLOT_MODE_SD_CARD) && slot_mode_usb_vbus_active();
                if (!keep_spi3_for_usb && device_is_ready(spi3_dev)) {
                    int s_err = pm_device_action_run(spi3_dev, PM_DEVICE_ACTION_SUSPEND);
                    if (s_err != 0 && s_err != -EALREADY) {
                        LOG_ERR("[Power] SPI3 suspend failed (%d)", s_err);
                    }
                    /* Power-cycle SPIM3 for Errata 195 (0 uA in sleep); PM RESUME restores PSEL */
                    *(volatile uint32_t *)0x4002F004 = 1;
                }

                /* 3. Switch BLE advertising to slow low-power interval if disconnected */
                ble_nus_set_low_power_adv(true);

                int64_t sleep_start_ms = k_uptime_get();
                ws_record_sleep_enter(s.batt_mv);

                /* Flush any pending touch interrupt and clear wake state BEFORE arming wake IRQs */
                bool touch_pin_clean = ui_touch_flush();
                if (!touch_pin_clean && !touch_wake_quarantined) {
                    int64_t now_q = k_uptime_get();
                    if (touch_last_release_ms > 0 && (now_q - touch_last_release_ms) < 600000LL) {
                        if (touch_quarantine_lvl < 2U) {
                            touch_quarantine_lvl++;
                        }
                    } else {
                        touch_quarantine_lvl = 0U;
                    }
                    static const uint32_t q_hold_s[3] = { 30U, 120U, 300U };
                    uint32_t hold_s = q_hold_s[touch_quarantine_lvl];
                    touch_wake_quarantined = true;
                    touch_quarantine_until_ms = now_q + ((int64_t)hold_s * 1000LL);
                    flight_log_printf("TOUCH_GUARD stuck_low_enter lvl=%u hold=%us streak=%u",
                                      touch_quarantine_lvl, hold_s, touch_loop_streak);
                }
                ws_clear_wake_state();

                is_sleeping = true;
                ws_set_sleeping(true);

                /* Arm one-shot low-power LEVEL wake interrupts (<1 uA PORT SENSE, no GPIOTE IN channels) */
                imu_note_sleep_enter(untouched_imu_sleep);
                ui_touch_enable_wake_irq(!touch_wake_quarantined);
                imu_enable_wake_irq(true);
                flight_log_set_stage(FL_STAGE_SLEEP_LOOP);

                /*
                 * Dedicated low-power sleep loop: zero LVGL redraws and zero SPI traffic.
                 * Wakes immediately on touch ISR, qualified IMU wrist-raise, or BLE notification.
                 */
                uint32_t sleep_ticks = 0;
                uint32_t touch_clean_ticks = 0;
                last_sleep_sec = 0;
                bool wake_is_glance = false;
                while (is_sleeping) {
                    flight_log_wdt_feed();
                    ws_wait_for_ui_wake(K_SECONDS(5));
                    flight_log_wdt_feed();
                    sleep_ticks++;

                    bool req = ws_take_wake_request();
                    bool tmr_exp = ui_timer_check_expired();
                    bool tch_irq = ui_consume_touch_wake_pending();
                    bool tch = ui_is_touch_pressed();
                    if (touch_wake_quarantined) {
                        if (!tch) {
                            touch_clean_ticks++;
                            if (touch_clean_ticks >= 3U && k_uptime_get() >= touch_quarantine_until_ms &&
                                ui_touch_flush()) {
                                touch_wake_quarantined = false;
                                touch_loop_streak = 0;
                                touch_clean_ticks = 0;
                                touch_last_release_ms = k_uptime_get();
                                ws_clear_wake_state();
                                ui_touch_enable_wake_irq(true);
                                flight_log_printf("TOUCH_GUARD released ticks=%u lvl=%u",
                                                  sleep_ticks, touch_quarantine_lvl);
                            }
                        } else {
                            touch_clean_ticks = 0;
                        }
                        tch = false;
                        tch_irq = false;
                    } else if (tch_irq) {
                        tch = true;
                    }
                    bool imu_wake = (!req && !tch) ? imu_check_wake_gesture() : false;

                    watch_state_t slp_s;
                    ws_get(&slp_s);
                    flight_log_update_diag(slp_s.batt_mv, tch ? 1U : 0U,
                                           imu_wake ? 1U : 0U, sleep_ticks);

                    if (req || tmr_exp || tch || imu_wake) {
                        uint32_t sleep_sec = (uint32_t)((k_uptime_get() - sleep_start_ms) / 1000);
                        last_sleep_sec = sleep_sec;
                        const char *reason = tmr_exp ? "timer" : (tch ? "touch" : (imu_wake ? "imu" : "ble/req"));
                        wake_is_glance = (!tch && !tmr_exp);
                        last_wake_was_imu = imu_wake;
                        last_wake_was_touch = tch;

                        /* Refresh PCF8563 immediately so log timestamps and first wake frame are exact */
                        struct tm wake_tm = {0};
                        if (rtc_sync_get_time(&wake_tm) == 0) {
                            ws_set_time(&wake_tm);
                        }

                        ws_record_sleep_exit(sleep_sec, reason);
                        ws_power_diag_t diag;
                        ws_get_power_diag(&diag);
                        LOG_INF("[Power] Waking (%s) after %u s (tot_slp=%u s, tch=%u, imu=%u, filt=%u, enter=%u mV)",
                                reason, sleep_sec, diag.total_sleep_sec,
                                diag.wakes_touch, diag.wakes_imu, diag.imu_filtered, diag.sleep_enter_mv);
                        flight_log_printf("WAKE (%s) slp=%us tot=%us tch=%u imu=%u filt=%u batt=%umV",
                                          reason, sleep_sec, diag.total_sleep_sec,
                                          diag.wakes_touch, diag.wakes_imu,
                                          diag.imu_filtered, slp_s.batt_mv);
                        ws_activity_tagged("ui_wake");
                        ws_clear_wake_state();
                        (void)ui_touch_flush();
                        (void)ui_consume_touch_had_pts();
                        is_sleeping = false;
                        break;
                    }

                    /* Every 30 minutes (360 x 5s ticks) in sleep, append a heartbeat & flush to /SD:/WATCH.LOG */
                    if ((sleep_ticks % 360U) == 0U) {
                        ws_power_diag_t diag;
                        ws_get_power_diag(&diag);
                        flight_log_printf("SLEEP_HB ticks=%u batt=%umV(%u%%) steps=%u ble=%d filt=%u tch=%d",
                                          sleep_ticks, slp_s.batt_mv, slp_s.batt_pct,
                                          slp_s.steps, slp_s.ble_connected ? 1 : 0,
                                          diag.imu_filtered, tch ? 1 : 0);
                        flight_log_flush_sd(!slot_mode_usb_vbus_active());
                    }
                }

                /* Disarm wake interrupts while awake */
                ui_touch_enable_wake_irq(false);
                imu_enable_wake_irq(false);

                /* 4. Resume SPI3 peripheral before GC9A01A panel (SLPOUT 0x11 + DISPON 0x29) */
                ws_set_sleeping(false);
                ble_nus_set_low_power_adv(false);

                flight_log_set_stage(FL_STAGE_WAKE_SPI_ON);
                int s_err = 0;
                if (device_is_ready(spi3_dev)) {
                    s_err = pm_device_action_run(spi3_dev, PM_DEVICE_ACTION_RESUME);
                    if (s_err != 0 && s_err != -EALREADY) {
                        LOG_ERR("[Power] SPI3 resume failed (%d)", s_err);
                    }
                    slot_mode_on_spi3_resumed();
                }

                flight_log_set_stage(FL_STAGE_WAKE_DISP_ON);
                int p_err = 0;
                if (device_is_ready(display_dev)) {
                    p_err = pm_device_action_run(display_dev, PM_DEVICE_ACTION_RESUME);
                    if (p_err != 0 && p_err != -EALREADY) {
                        LOG_ERR("[Power] Display resume failed (%d)", p_err);
                    }
                }

                /* Sync time & redraw frame buffer before turning backlight on */
                flight_log_set_stage(FL_STAGE_WAKE_LVGL);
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
                if (alarms_is_ringing()) {
                    last_alm_gen = alarms_get_gen();
                    ui_refresh_alarm();
                    usonic_play_pattern(USONIC_PAT_ALARM);
                    last_alm_pulse_ms = k_uptime_get();
                }
                if (ui_timer_is_ringing()) {
                    ui_refresh_timer_modal();
                    usonic_play_pattern(USONIC_PAT_ALARM);
                    last_alm_pulse_ms = k_uptime_get();
                }
                ui_refresh_style();
                ui_refresh_settings();
                last_cfg_gen = ws_cfg_get_gen();
                if (ws_take_ota_entering()) {
                    ui_show_ota_entering();
                }
                /* Auto-return to center watch face after >= 60 s of sleep (unless alarm/timer/call active) */
                ws_call_t wake_call;
                ws_get_call(&wake_call);
                bool wake_call_ring = wake_call.active && wake_call.incoming;
                if (last_sleep_sec >= 60U && !alarms_is_ringing() && !ui_timer_is_ringing() && !wake_call_ring) {
                    ui_return_home_instant();
                }
                bool wake_vbus = slot_mode_usb_vbus_active();
                last_vbus = wake_vbus;
                last_desk_mode = wake_s.desk_mode;
                if (wake_vbus && wake_s.desk_mode > 0U &&
                    !alarms_is_ringing() && !ui_timer_is_ringing() && !wake_call_ring) {
                    ui_desk_clear_dismissed();
                    ui_desk_show();
                } else if (!wake_vbus || wake_s.desk_mode == 0U) {
                    ui_desk_hide();
                    ui_desk_clear_dismissed();
                }
                lv_obj_invalidate(lv_scr_act());
                lv_refr_now(NULL);
                wait_for_lvgl_flush_idle();
                if (ui_is_photo_active()) {
                    (void)ui_consume_photo_draw_req();
                    ui_draw_active_photo(display_dev);
                }

                int b_err = 0;
                if (device_is_ready(display_dev)) {
                    b_err = display_blanking_off(display_dev);
                    if (b_err != 0) {
                        LOG_ERR("[Power] Display unblank failed (%d)", b_err);
                    }
                }
                uint8_t wake_bl = compute_effective_brightness(&wake_s, ui_desk_is_active());
                backlight_ramp_to(wake_bl, 140);
                /* Start glance timer right as the screen becomes visible; any later touch extends it */
                ws_activity();
                quick_glance = wake_is_glance;
                glance_start_ms = ws_last_activity_ms();
                flight_log_set_stage(FL_STAGE_WAKE_DONE);
                if ((s_err != 0 && s_err != -EALREADY) ||
                    (p_err != 0 && p_err != -EALREADY) || b_err != 0) {
                    flight_log_printf("WAKE_ERR spi=%d disp_pm=%d unblank=%d", s_err, p_err, b_err);
                }
                LOG_INF("[Power] Wake complete (bl=%u%%)", wake_bl);
                continue;
            }
        }

        /* Dynamic frame pacing: zero-stall yield during active animations/swipes, up to 30ms idle */
        if (next_ms == 0U) {
            k_yield();
        } else {
            uint32_t sleep_ms = (next_ms > 30U) ? 30U : next_ms;
            k_msleep(sleep_ms);
        }
    }
}
K_THREAD_DEFINE(ui_thread_id, UI_STACK_SIZE, ui_thread_entry, NULL, NULL, NULL,
                UI_PRIORITY, 0, 0);

/* -------------------------------------------------------------------------- */
/* BLE Thread: Delta-only telemetry to minimize radio TX power                */
/* -------------------------------------------------------------------------- */
static K_SEM_DEFINE(ble_wake_sem, 0, 1);

void ble_thread_entry(void *p1, void *p2, void *p3) {
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    gadgetbridge_init(on_notification_received);
    gadgetbridge_set_actfetch_sem(&ble_wake_sem);
    ble_nus_init(on_ble_rx);

    int last_tx_batt = -1;
    bool last_tx_chg = false;
    watch_state_t boot_s;
    ws_get(&boot_s);
    /* Seed from NVS-restored steps so a reboot never re-transmits already-synced steps */
    uint32_t last_tx_steps = boot_s.steps;
    int64_t last_step_tx_ms = -900000LL;
    int64_t last_hr_tx_ms = -5000LL;
    uint32_t last_hr_tx_gen = ws_hr_get_gen();
    int64_t last_poll_ms = k_uptime_get();
    uint32_t keepalive_cycles = 0;

    while (1) {
        (void)k_sem_take(&ble_wake_sem, K_SECONDS(300));

        /* Service on-demand Gadgetbridge historical health fetch immediately if requested */
        gadgetbridge_service_actfetch();

        /* Forward fresh MAX30102 HR/SpO2 sample immediately (rate-limited >= 5 s) */
        if (ble_nus_is_connected()) {
            uint32_t cur_hg = ws_hr_get_gen();
            int64_t now_hr_ms = k_uptime_get();
            if (cur_hg != last_hr_tx_gen && (now_hr_ms - last_hr_tx_ms) >= 5000LL) {
                ws_hr_t hr;
                ws_get_hr(&hr);
                if (hr.bpm > 0U && hr.measured_ms > 0) {
                    if (gadgetbridge_tx_hr(hr.bpm, hr.spo2) == 0) {
                        last_hr_tx_ms = now_hr_ms;
                        last_hr_tx_gen = cur_hg;
                    }
                }
            }
        }

        int64_t now_ms = k_uptime_get();
        if ((now_ms - last_poll_ms) < 290000LL) {
            continue;
        }
        last_poll_ms = now_ms;

        if (ble_nus_is_connected()) {
            watch_state_t s;
            ws_get(&s);
            keepalive_cycles++;

            /* Only transmit battery status on >=2% change, charge toggle, or 30-min keepalive */
            int batt_diff = (last_tx_batt < 0) ? 100 : abs((int)s.batt_pct - last_tx_batt);
            if (batt_diff >= 2 || s.charging != last_tx_chg || keepalive_cycles >= 6) {
                last_tx_batt = s.batt_pct;
                last_tx_chg = s.charging;
                keepalive_cycles = 0;
                gadgetbridge_tx_status(s.batt_pct, s.charging);
                k_msleep(100);
            }

            /*
             * Gadgetbridge BangleJSSampleProvider.upsertSample() overwrites any sample within
             * +/-2 minutes (120 s) instead of adding to it, and sums distinct samples for the day.
             * Enforce >= 15 minutes (900 s) between "act" transmissions, send ONLY the
             * incremental delta, and NEVER reset last_tx_steps across BLE disconnects.
             */
            if ((now_ms - last_step_tx_ms) >= 900000LL) {
                uint32_t step_delta = 0U;
                if (s.steps > last_tx_steps) {
                    step_delta = s.steps - last_tx_steps;
                } else if (s.steps < last_tx_steps) {
                    /* True midnight rollover reset ws.steps to 0 */
                    step_delta = s.steps;
                    last_tx_steps = 0U;
                }
                if (step_delta > 0U && gadgetbridge_tx_activity(step_delta) == 0) {
                    last_tx_steps = s.steps;
                    last_step_tx_ms = now_ms;
                }
            }
        } else {
            last_tx_batt = -1;
            /* Keep last_tx_steps and last_step_tx_ms intact across disconnects */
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
    bool prev_ext_pwr = false;
    {
        uint16_t init_mv = 0;
        uint8_t init_soc = 0;
        if (battery_read(&init_mv, &init_soc) == 0) {
            bool chg = battery_is_charging();
            bool vbus = slot_mode_usb_vbus_active();
            bool init_chg = chg || vbus;
            struct tm init_tm = {0};
            (void)rtc_sync_get_time(&init_tm);
            (void)power_track_on_sample(&init_tm, init_mv, chg, vbus, false);
            uint8_t filt_soc = power_track_get_soc_pct();
            prev_ext_pwr = init_chg;
            ws_set_battery(init_mv, filt_soc, init_chg);
        }
    }
    imu_init();
    max30102_init();

    int64_t last_rtc_ms = 0;
    int64_t last_batt_ms = 0;
    int64_t last_hr_keep_ms = 0;
    int64_t last_hr_ble_ms = 0;

    while (1) {
        bool sleeping = ws_is_sleeping();

        if (sleeping) {
            if (max30102_is_active()) {
                max30102_stop();
                ws_hr_request_measure(false);
            }
            /*
             * While sleeping, hardware INT1 on LSM6DS3TR-C (motion wake) and CST816S touch
             * handle waking the system with zero polling overhead.
             * Sensor thread sleeps up to 30s to update steps/battery in the background.
             */
            ws_wait_for_sensor_wake(K_SECONDS(30));
            sleeping = ws_is_sleeping();
            if (sleeping) {
                /* Update RTC, steps, and battery once per 30s background cycle */
                struct tm timeinfo = {0};
                if (rtc_sync_get_time(&timeinfo) == 0) {
                    ws_set_time(&timeinfo);
                    (void)alarms_check_tick(&timeinfo);
                } else {
                    (void)alarms_check_tick(NULL);
                }
                if (imu_is_ok()) {
                    uint16_t steps = 0;
                    if (imu_read_steps(&steps) == 0) {
                        ws_update_hw_steps(steps, true);
                    }
                }
                uint16_t v_mv = 0;
                uint8_t soc = 0;
                if (battery_read(&v_mv, &soc) == 0) {
                    bool chg = battery_is_charging();
                    bool vbus = slot_mode_usb_vbus_active();
                    bool ext_pwr = chg || vbus;
                    if (power_track_on_sample(&timeinfo, v_mv, chg, vbus, true)) {
                        slot_mode_schedule_power_save();
                    }
                    uint8_t filt_soc = power_track_get_soc_pct();
                    ws_set_battery(v_mv, filt_soc, ext_pwr);
                    if (ext_pwr && !prev_ext_pwr) {
                        ws_activity_tagged("chg_plug");
                    }
                    prev_ext_pwr = ext_pwr;
                }
                continue;
            }
        }

        /* Handle on-demand MAX30102 re-probe & active 25 Hz sampling */
        if (ws_hr_take_reprobe_request()) {
            max30102_init();
        }
        bool hr_want = ws_hr_is_measure_requested() && max30102_is_present();
        if (hr_want && !max30102_is_active()) {
            (void)max30102_start();
            last_hr_keep_ms = k_uptime_get();
        } else if (!hr_want && max30102_is_active()) {
            max30102_stop();
        }

        int64_t now_s_ms = k_uptime_get();
        if (max30102_is_active()) {
            if (max30102_poll() && ble_nus_is_connected() && (now_s_ms - last_hr_ble_ms) >= 5000LL) {
                last_hr_ble_ms = now_s_ms;
                k_sem_give(&ble_wake_sem);
            }
            if ((now_s_ms - last_hr_keep_ms) >= 3000LL) {
                last_hr_keep_ms = now_s_ms;
                ws_activity_tagged("hr_meas");
            }
        }

        /* RTC Time & Steps: every 1s when awake */
        if ((now_s_ms - last_rtc_ms) >= 1000LL) {
            last_rtc_ms = now_s_ms;
            struct tm timeinfo = {0};
            if (rtc_sync_get_time(&timeinfo) == 0) {
                ws_set_time(&timeinfo);
                (void)alarms_check_tick(&timeinfo);
            } else {
                (void)alarms_check_tick(NULL);
            }

            if (imu_is_ok()) {
                uint16_t steps = 0;
                if (imu_read_steps(&steps) == 0) {
                    ws_update_hw_steps(steps, true);
                }
            }
        }

        /* Battery ADC: every 15s when awake */
        if ((now_s_ms - last_batt_ms) >= 15000LL) {
            last_batt_ms = now_s_ms;
            uint16_t v_mv = 0;
            uint8_t soc = 0;
            if (battery_read(&v_mv, &soc) == 0) {
                bool charging = battery_is_charging();
                bool vbus = slot_mode_usb_vbus_active();
                bool ext_pwr = charging || vbus;
                struct tm now_tm = {0};
                (void)rtc_sync_get_time(&now_tm);
                if (power_track_on_sample(&now_tm, v_mv, charging, vbus, false)) {
                    slot_mode_schedule_power_save();
                }
                uint8_t filt_soc = power_track_get_soc_pct();
                ws_set_battery(v_mv, filt_soc, ext_pwr);
                if (ext_pwr && !prev_ext_pwr) {
                    ws_activity_tagged("chg_plug");
                }
                prev_ext_pwr = ext_pwr;
            }
        }

        k_msleep(max30102_is_active() ? 40 : 250);
    }
}
K_THREAD_DEFINE(sensor_thread_id, SENSOR_STACK_SIZE, sensor_thread_entry, NULL, NULL, NULL,
                SENSOR_PRIORITY, 0, 0);

/* -------------------------------------------------------------------------- */
/* Main: System startup & deep peripheral power-down                          */
/* -------------------------------------------------------------------------- */
int main(void) {
    /* Load NVS settings, configure SD vs uSonicSD pin-muxing, and start USBD before worker threads */
    slot_mode_init();
    leds_init_off();
    suspend_unused_peripherals();

    /* Main thread sleeps forever; worker threads and hardware interrupts drive the watch */
    while (1) {
        k_sleep(K_FOREVER);
    }

    return 0;
}

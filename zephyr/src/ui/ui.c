/*
 * ui.c - XiaoWatch Pilot Face Implementation for Zephyr OS & LVGL v8
 * Faithfully ported from Arduino XiaoWatch v1.1.023
 *
 * Target: Seeed Round GC9A01A 240x240 Display
 * Features:
 *   - Outer 12 radial ticks (white)
 *   - 12 Hour numbers (montserrat_20, white)
 *   - Analog Hands: Hour (blue), Minute (green), Second (red)
 *   - Complication 9 o'clock: Day of Week (green)
 *   - Complication 3 o'clock: Month & Date Box (green border, white number)
 *   - Complication 12 o'clock: Digital Clock (grey, centered on colon)
 *   - Complication 6 o'clock: 5-Segment Battery Gauge (dynamic colors)
 *   - Center/Subdial: Steps Counter and BLE status
 *   - Modal Notification Card for incoming Gadgetbridge alerts
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/gpio.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "ui.h"
#include "watch_state.h"

LOG_MODULE_REGISTER(ui, LOG_LEVEL_INF);

/* Direct Hardware CST816S specs from Devicetree */
static const struct i2c_dt_spec touch_i2c = I2C_DT_SPEC_GET(DT_NODELABEL(cst816s));
static const struct gpio_dt_spec touch_int = GPIO_DT_SPEC_GET(DT_NODELABEL(cst816s), irq_gpios);

#ifndef PI
#define PI 3.14159265358979323846f
#endif

/* UI Objects (5-Tile Navigation Cross) */
static lv_obj_t *tv;
static lv_obj_t *tile_center;  /* (1,1): Pilot Clock Face */
static lv_obj_t *tile_top;     /* (1,0): Notification Drawer */
static lv_obj_t *tile_bottom;  /* (1,2): Activity & Health */
static lv_obj_t *tile_left;    /* (0,1): Settings & System Info */
static lv_obj_t *tile_right;   /* (2,1): Quick Controls */
static lv_obj_t *g_current_tile = NULL;

/* Satellite Tile Widgets */
static lv_obj_t *g_notif_sender_lbl = NULL;
static lv_obj_t *g_notif_body_lbl = NULL;
static lv_obj_t *g_act_steps_lbl = NULL;
static lv_obj_t *g_act_bar = NULL;
static lv_obj_t *g_settings_ble_lbl = NULL;
static lv_obj_t *g_settings_bat_lbl = NULL;

/* Debounced Gesture Detection State */
static int16_t gesture_start_x = -1;
static int16_t gesture_start_y = -1;
static bool gesture_active = false;

/* Analog Face Elements */
static lv_obj_t *g_line_hour;
static lv_obj_t *g_line_min;
static lv_obj_t *g_line_sec;
static lv_point_t p_hour[2];
static lv_point_t p_min[2];
static lv_point_t p_sec[2];

/* Date Complications */
static lv_obj_t *g_label_dotw;
static lv_obj_t *g_label_month;
static lv_obj_t *g_cont_date_box;
static lv_obj_t *g_label_date_num;

/* Digital Clock Complication */
static lv_obj_t *g_digital_colon;
static lv_obj_t *g_digital_clock;
static lv_obj_t *g_digital_minutes;

/* Battery Complication (5 segments) */
static lv_obj_t *g_bat_outline;
static lv_obj_t *g_bat_nub;
static lv_obj_t *g_bat_bars[5];

/* Steps & Status Complications */
static lv_obj_t *g_label_steps;
static lv_obj_t *g_label_ble;

/* Notification Popup */
static lv_obj_t *notif_modal = NULL;

static const char *const day_names[7] = {
    "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"
};

static const char *const month_names[12] = {
    "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
    "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"
};

/* --- Build Battery Display (5 Segment Bars) --- */
static void build_battery_display(lv_obj_t *parent) {
    g_bat_outline = lv_obj_create(parent);
    lv_obj_set_size(g_bat_outline, 34, 18);
    lv_obj_align(g_bat_outline, LV_ALIGN_CENTER, 0, 62);
    lv_obj_set_style_bg_color(g_bat_outline, lv_color_black(), 0);
    lv_obj_set_style_border_color(g_bat_outline, lv_color_white(), 0);
    lv_obj_set_style_border_width(g_bat_outline, 2, 0);
    lv_obj_set_style_pad_all(g_bat_outline, 2, 0);
    lv_obj_set_style_radius(g_bat_outline, 2, 0);
    lv_obj_clear_flag(g_bat_outline, LV_OBJ_FLAG_SCROLLABLE);

    /* Battery Nub */
    g_bat_nub = lv_obj_create(parent);
    lv_obj_set_size(g_bat_nub, 4, 8);
    lv_obj_align_to(g_bat_nub, g_bat_outline, LV_ALIGN_OUT_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_color(g_bat_nub, lv_color_white(), 0);
    lv_obj_set_style_border_width(g_bat_nub, 0, 0);
    lv_obj_clear_flag(g_bat_nub, LV_OBJ_FLAG_SCROLLABLE);

    /* 5 Internal Segments */
    for (int i = 0; i < 5; i++) {
        g_bat_bars[i] = lv_obj_create(g_bat_outline);
        lv_obj_set_size(g_bat_bars[i], 4, 10);
        lv_obj_set_pos(g_bat_bars[i], i * 6, 0);
        lv_obj_set_style_border_width(g_bat_bars[i], 0, 0);
        lv_obj_set_style_radius(g_bat_bars[i], 0, 0);
        lv_obj_set_style_bg_color(g_bat_bars[i], lv_color_hex(0x444444), 0);
        lv_obj_clear_flag(g_bat_bars[i], LV_OBJ_FLAG_SCROLLABLE);
    }
}

/* --- Build Pilot Face (Ticks, Numbers, Complications, Hands) --- */
static void build_pilot_face(lv_obj_t *parent) {
    /* 1. Dial Ticks (12 radial tick marks) */
    static lv_point_t tick_points[12][2];
    static lv_style_t style_tick;
    lv_style_init(&style_tick);
    lv_style_set_line_width(&style_tick, 3);
    lv_style_set_line_color(&style_tick, lv_color_white());

    for (int i = 0; i < 12; i++) {
        float angle = (i * 30.0f - 90.0f) * (PI / 180.0f);
        tick_points[i][0].x = 120 + (int16_t)(cosf(angle) * 119.0f);
        tick_points[i][0].y = 120 + (int16_t)(sinf(angle) * 119.0f);
        tick_points[i][1].x = 120 + (int16_t)(cosf(angle) * 110.0f);
        tick_points[i][1].y = 120 + (int16_t)(sinf(angle) * 110.0f);

        lv_obj_t *line = lv_line_create(parent);
        lv_line_set_points(line, tick_points[i], 2);
        lv_obj_add_style(line, &style_tick, 0);
    }

    /* 2. Hour Numbers 1..12 */
    for (int i = 1; i <= 12; i++) {
        float angle = (i * 30.0f - 90.0f) * (PI / 180.0f);
        int x = 120 + (int)(cosf(angle) * 100.0f);
        int y = 120 + (int)(sinf(angle) * 100.0f);

        lv_obj_t *label = lv_label_create(parent);
        lv_label_set_text_fmt(label, "%d", i);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(label, lv_color_white(), 0);
        lv_obj_set_pos(label, x - ((i >= 10) ? 12 : 6), y - 10);
    }

    /* 3. Day of Week at 9 o'clock (Left Mid) */
    g_label_dotw = lv_label_create(parent);
    lv_label_set_text(g_label_dotw, "---");
    lv_obj_set_style_text_font(g_label_dotw, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_label_dotw, lv_color_hex(0x00FF00), 0);
    lv_obj_align(g_label_dotw, LV_ALIGN_LEFT_MID, 45, 0);

    /* 4. Month + Date Box at 3 o'clock (Right Mid) */
    g_label_month = lv_label_create(parent);
    lv_label_set_text(g_label_month, "---");
    lv_obj_set_style_text_font(g_label_month, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_label_month, lv_color_hex(0x00FF00), 0);
    lv_obj_align(g_label_month, LV_ALIGN_RIGHT_MID, -65, 0);

    g_cont_date_box = lv_obj_create(parent);
    lv_obj_set_size(g_cont_date_box, 30, 24);
    lv_obj_align(g_cont_date_box, LV_ALIGN_RIGHT_MID, -30, 0);
    lv_obj_set_style_bg_opa(g_cont_date_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_cont_date_box, 2, 0);
    lv_obj_set_style_border_color(g_cont_date_box, lv_color_hex(0x00FF00), 0);
    lv_obj_set_style_radius(g_cont_date_box, 4, 0);
    lv_obj_clear_flag(g_cont_date_box, LV_OBJ_FLAG_SCROLLABLE);

    g_label_date_num = lv_label_create(g_cont_date_box);
    lv_obj_set_style_text_font(g_label_date_num, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_label_date_num, lv_color_white(), 0);
    lv_obj_center(g_label_date_num);
    lv_label_set_text(g_label_date_num, "--");

    /* 5. Digital Clock Complication (y=48, balanced top spacing) */
    g_digital_colon = lv_label_create(parent);
    lv_obj_set_style_text_font(g_digital_colon, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_digital_colon, lv_color_hex(0x888888), 0);
    lv_label_set_text(g_digital_colon, ":");
    lv_obj_align(g_digital_colon, LV_ALIGN_TOP_MID, 0, 48);

    g_digital_clock = lv_label_create(parent);
    lv_obj_set_style_text_font(g_digital_clock, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_digital_clock, lv_color_hex(0x888888), 0);
    lv_label_set_text(g_digital_clock, "12");
    lv_obj_align_to(g_digital_clock, g_digital_colon, LV_ALIGN_OUT_LEFT_MID, 0, 0);

    g_digital_minutes = lv_label_create(parent);
    lv_obj_set_style_text_font(g_digital_minutes, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_digital_minutes, lv_color_hex(0x888888), 0);
    lv_label_set_text(g_digital_minutes, "00");
    lv_obj_align_to(g_digital_minutes, g_digital_colon, LV_ALIGN_OUT_RIGHT_MID, 0, 0);

    /* 6. Steps & BLE Status Indicator (Between center and battery) */
    g_label_steps = lv_label_create(parent);
    lv_obj_set_style_text_font(g_label_steps, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_label_steps, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(g_label_steps, "Steps: 0");
    lv_obj_align(g_label_steps, LV_ALIGN_CENTER, 0, 40);

    g_label_ble = lv_label_create(parent);
    lv_obj_set_style_text_font(g_label_ble, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_label_ble, lv_color_hex(0x666666), 0);
    lv_label_set_text(g_label_ble, "BLE: ADV");
    lv_obj_align(g_label_ble, LV_ALIGN_CENTER, 0, -22);

    /* 8. 5-Segment Battery Gauge at 6 o'clock */
    build_battery_display(parent);

    /* 9. Analog Hands */
    /* Hour Hand (Blue, 6px wide, length 60) */
    static lv_style_t style_hour;
    lv_style_init(&style_hour);
    lv_style_set_line_width(&style_hour, 6);
    lv_style_set_line_color(&style_hour, lv_color_hex(0x2196F3));
    lv_style_set_line_rounded(&style_hour, true);
    g_line_hour = lv_line_create(parent);
    lv_obj_add_style(g_line_hour, &style_hour, 0);

    /* Minute Hand (Green, 4px wide, length 90) */
    static lv_style_t style_min;
    lv_style_init(&style_min);
    lv_style_set_line_width(&style_min, 4);
    lv_style_set_line_color(&style_min, lv_color_hex(0x00E676));
    lv_style_set_line_rounded(&style_min, true);
    g_line_min = lv_line_create(parent);
    lv_obj_add_style(g_line_min, &style_min, 0);

    /* Second Hand (Red, 2px wide, length 110) */
    static lv_style_t style_sec;
    lv_style_init(&style_sec);
    lv_style_set_line_width(&style_sec, 2);
    lv_style_set_line_color(&style_sec, lv_color_hex(0xFF1744));
    g_line_sec = lv_line_create(parent);
    lv_obj_add_style(g_line_sec, &style_sec, 0);

    /* Center Pivot Dot */
    lv_obj_t *pivot = lv_obj_create(parent);
    lv_obj_set_size(pivot, 8, 8);
    lv_obj_set_style_radius(pivot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(pivot, lv_color_white(), 0);
    lv_obj_set_style_border_width(pivot, 0, 0);
    lv_obj_align(pivot, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(pivot, LV_OBJ_FLAG_SCROLLABLE);
}

/* Callback to return to center Pilot Watch Face from any satellite drawer */
void ui_navigate_to(lv_obj_t *target) {
    if (!tv || !target) return;
    g_current_tile = target;
    lv_obj_set_tile(tv, target, LV_ANIM_ON);
}

static void return_to_clock_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    ui_navigate_to(tile_center);
}

/* Direct hardware read from CST816S matching Seeed Xiao Round Display specs:
 * INT pin (D7 / P1.12) is held LOW while finger is touching the screen.
 * Registers 0x02-0x06 return:
 *   data[0]: finger_num (>0 if touching)
 *   data[1..2]: X position (12-bit)
 *   data[3..4]: Y position (12-bit)
 */
static bool touch_hw_read(int16_t *x, int16_t *y) {
    if (!device_is_ready(touch_int.port) || !device_is_ready(touch_i2c.bus)) {
        return false;
    }

    /* Check physical pin D7 (P1.12).
     * Physical LOW (0) means touch is detected.
     * Physical HIGH (1) means no touch / released.
     */
    if (gpio_pin_get_raw(touch_int.port, touch_int.pin) != 0) {
        return false;
    }

    uint8_t reg = 0x02;
    uint8_t data[6];
    int ret = i2c_write_read_dt(&touch_i2c, &reg, 1, data, sizeof(data));
    if (ret != 0) {
        return false;
    }

    /* data[0] is finger_num */
    if ((data[0] & 0x0F) > 0) {
        if (x) *x = ((data[1] & 0x0F) << 8) | data[2];
        if (y) *y = ((data[3] & 0x0F) << 8) | data[4];
        return true;
    }

    return false;
}

/* Dedicated LVGL pointer input driver reading hardware directly */
static void my_touchpad_read(lv_indev_drv_t *drv, lv_indev_data_t *data) {
    ARG_UNUSED(drv);
    int16_t tx = 0, ty = 0;

    if (touch_hw_read(&tx, &ty)) {
        ws_activity();
        data->state = LV_INDEV_STATE_PRESSED;
        data->point.x = tx;
        data->point.y = ty;

        /* Gesture detection for smooth drawer navigation */
        if (!gesture_active) {
            gesture_start_x = tx;
            gesture_start_y = ty;
            gesture_active = true;
        } else {
            int16_t delta_x = tx - gesture_start_x;
            int16_t delta_y = ty - gesture_start_y;
            const int16_t GESTURE_THRESHOLD = 35;

            if (abs(delta_x) > GESTURE_THRESHOLD || abs(delta_y) > GESTURE_THRESHOLD) {
                if (notif_modal == NULL) {
                    if (abs(delta_x) > abs(delta_y)) {
                        /* Horizontal gesture */
                        if (delta_x > 0) {
                            /* Swipe right */
                            if (g_current_tile == tile_center && tile_left) {
                                ui_navigate_to(tile_left);
                            } else if (g_current_tile == tile_right && tile_center) {
                                ui_navigate_to(tile_center);
                            }
                        } else {
                            /* Swipe left */
                            if (g_current_tile == tile_center && tile_right) {
                                ui_navigate_to(tile_right);
                            } else if (g_current_tile == tile_left && tile_center) {
                                ui_navigate_to(tile_center);
                            }
                        }
                    } else {
                        /* Vertical gesture */
                        if (delta_y > 0) {
                            /* Swipe down */
                            if (g_current_tile == tile_center && tile_top) {
                                ui_navigate_to(tile_top);
                            } else if (g_current_tile == tile_bottom && tile_center) {
                                ui_navigate_to(tile_center);
                            }
                        } else {
                            /* Swipe up */
                            if (g_current_tile == tile_center && tile_bottom) {
                                ui_navigate_to(tile_bottom);
                            } else if (g_current_tile == tile_top && tile_center) {
                                ui_navigate_to(tile_center);
                            }
                        }
                    }
                }

                gesture_active = false;
                gesture_start_x = -1;
                gesture_start_y = -1;
            }
        }
    } else {
        /* Touch physically released */
        data->state = LV_INDEV_STATE_RELEASED;
        gesture_active = false;
        gesture_start_x = -1;
        gesture_start_y = -1;
    }
}

/* --- Build Satellite Tile: Top (Notifications Drawer) --- */
static void build_notif_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(title, "NOTIFICATIONS");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 24);

    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 204, 110);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, 6);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x181822), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x2A2A3C), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 8, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    g_notif_sender_lbl = lv_label_create(card);
    lv_obj_set_style_text_font(g_notif_sender_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_notif_sender_lbl, lv_color_hex(0x00FF88), 0);
    lv_label_set_text(g_notif_sender_lbl, "No New Alerts");
    lv_obj_align(g_notif_sender_lbl, LV_ALIGN_TOP_LEFT, 0, 0);

    g_notif_body_lbl = lv_label_create(card);
    lv_obj_set_style_text_font(g_notif_body_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_notif_body_lbl, lv_color_hex(0xCCCCCC), 0);
    lv_label_set_long_mode(g_notif_body_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_notif_body_lbl, 180);
    lv_label_set_text(g_notif_body_lbl, "Notifications from Gadgetbridge will appear here.");
    lv_obj_align(g_notif_body_lbl, LV_ALIGN_TOP_LEFT, 0, 24);

    /* Tap card to return to clock */
    lv_obj_add_event_cb(card, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    /* Clickable return button / banner */
    lv_obj_t *back_btn = lv_btn_create(parent);
    lv_obj_set_size(back_btn, 140, 32);
    lv_obj_align(back_btn, LV_ALIGN_BOTTOM_MID, 0, -18);
    lv_obj_set_style_bg_color(back_btn, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(back_btn, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(back_btn, 1, 0);
    lv_obj_set_style_radius(back_btn, 16, 0);
    lv_obj_add_event_cb(back_btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(back_lbl, "^ Return to Clock ^");
    lv_obj_center(back_lbl);
}

/* --- Build Satellite Tile: Bottom (Activity & Health) --- */
static void build_activity_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(title, "ACTIVITY & HEALTH");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 24);

    g_act_steps_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_act_steps_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(g_act_steps_lbl, lv_color_white(), 0);
    lv_label_set_text(g_act_steps_lbl, "0");
    lv_obj_align(g_act_steps_lbl, LV_ALIGN_CENTER, 0, -20);

    lv_obj_t *sub = lv_label_create(parent);
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(0x888888), 0);
    lv_label_set_text(sub, "Steps / Goal: 10,000");
    lv_obj_align(sub, LV_ALIGN_CENTER, 0, 10);

    g_act_bar = lv_bar_create(parent);
    lv_obj_set_size(g_act_bar, 160, 8);
    lv_obj_align(g_act_bar, LV_ALIGN_CENTER, 0, 28);
    lv_bar_set_range(g_act_bar, 0, 10000);
    lv_bar_set_value(g_act_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(g_act_bar, lv_color_hex(0x222233), LV_PART_MAIN);
    lv_obj_set_style_bg_color(g_act_bar, lv_color_hex(0x00E5FF), LV_PART_INDICATOR);

    /* Clickable return button / banner */
    lv_obj_t *back_btn = lv_btn_create(parent);
    lv_obj_set_size(back_btn, 140, 32);
    lv_obj_align(back_btn, LV_ALIGN_BOTTOM_MID, 0, -18);
    lv_obj_set_style_bg_color(back_btn, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(back_btn, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(back_btn, 1, 0);
    lv_obj_set_style_radius(back_btn, 16, 0);
    lv_obj_add_event_cb(back_btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(back_lbl, "v Return to Clock v");
    lv_obj_center(back_lbl);
}

/* --- Build Satellite Tile: Left (Settings & About) --- */
static void build_settings_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x00FF88), 0);
    lv_label_set_text(title, "SETTINGS & ABOUT");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 24);

    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 204, 120);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, 8);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x181822), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x2A2A3C), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 8, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(card, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(card, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *info = lv_label_create(card);
    lv_obj_set_style_text_font(info, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(info, lv_color_white(), 0);
    lv_label_set_text(info,
        "Firmware: XiaoWatch v2.0\n"
        "OS: Zephyr RTOS\n"
        "SoC: nRF52840 (64MHz)\n"
        "Display: 32MHz EasyDMA\n"
        "BLE: Gadgetbridge NUS");
    lv_obj_align(info, LV_ALIGN_TOP_LEFT, 0, 0);

    /* Clickable return button / banner */
    lv_obj_t *back_btn = lv_btn_create(parent);
    lv_obj_set_size(back_btn, 140, 32);
    lv_obj_align(back_btn, LV_ALIGN_BOTTOM_MID, 0, -18);
    lv_obj_set_style_bg_color(back_btn, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(back_btn, lv_color_hex(0x00FF88), 0);
    lv_obj_set_style_border_width(back_btn, 1, 0);
    lv_obj_set_style_radius(back_btn, 16, 0);
    lv_obj_add_event_cb(back_btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(0x00FF88), 0);
    lv_label_set_text(back_lbl, "> Return to Clock >");
    lv_obj_center(back_lbl);
}

/* --- Build Satellite Tile: Right (Quick Controls & System Info) --- */
static void build_controls_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(title, "QUICK CONTROLS");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 24);

    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 204, 120);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, 8);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x181822), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x2A2A3C), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 8, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(card, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(card, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    g_settings_ble_lbl = lv_label_create(card);
    lv_obj_set_style_text_font(g_settings_ble_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_settings_ble_lbl, lv_color_white(), 0);
    lv_label_set_text(g_settings_ble_lbl, "BLE: Advertising");
    lv_obj_align(g_settings_ble_lbl, LV_ALIGN_TOP_LEFT, 0, 0);

    g_settings_bat_lbl = lv_label_create(card);
    lv_obj_set_style_text_font(g_settings_bat_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_settings_bat_lbl, lv_color_white(), 0);
    lv_label_set_text(g_settings_bat_lbl, "Battery: --");
    lv_obj_align(g_settings_bat_lbl, LV_ALIGN_TOP_LEFT, 0, 22);

    lv_obj_t *info2 = lv_label_create(card);
    lv_obj_set_style_text_font(info2, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(info2, lv_color_hex(0xAAAAAA), 0);
    lv_label_set_text(info2,
        "RTC: PCF8563 (Active)\n"
        "Touch: CST816S (Hardware)\n"
        "Sleep Inactivity: 30s");
    lv_obj_align(info2, LV_ALIGN_TOP_LEFT, 0, 44);

    /* Clickable return button / banner */
    lv_obj_t *back_btn = lv_btn_create(parent);
    lv_obj_set_size(back_btn, 140, 32);
    lv_obj_align(back_btn, LV_ALIGN_BOTTOM_MID, 0, -18);
    lv_obj_set_style_bg_color(back_btn, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(back_btn, lv_color_hex(0xFFB300), 0);
    lv_obj_set_style_border_width(back_btn, 1, 0);
    lv_obj_set_style_radius(back_btn, 16, 0);
    lv_obj_add_event_cb(back_btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(back_lbl, "< Return to Clock <");
    lv_obj_center(back_lbl);
}

void ui_init(void) {
    LOG_INF("Initializing XiaoWatch Authentic Pilot Face & Gesture Navigation...");

    /* Active screen: solid black, non-scrollable */
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), 0);
    lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, 0);
    lv_obj_clear_flag(lv_scr_act(), LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(lv_scr_act(), LV_SCROLLBAR_MODE_OFF);

    /* Hardware touch interrupt pin init (P1.12 / D7 input with pull-up) */
    if (touch_int.port && device_is_ready(touch_int.port)) {
        gpio_pin_configure(touch_int.port, touch_int.pin, GPIO_INPUT | GPIO_PULL_UP);
    }

    /* Style to permanently hide scrollbars across all states */
    static lv_style_t style_no_sb;
    lv_style_init(&style_no_sb);
    lv_style_set_bg_opa(&style_no_sb, LV_OPA_0);
    lv_style_set_width(&style_no_sb, 0);
    lv_style_set_height(&style_no_sb, 0);
    lv_style_set_pad_all(&style_no_sb, 0);

    /* Create 5-direction Cross Tileview with NO scrollbars */
    tv = lv_tileview_create(lv_scr_act());
    lv_obj_set_style_bg_color(tv, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(tv, LV_OPA_COVER, 0);

    /* Hide scroll bars completely across default and scrolled states */
    lv_obj_set_scrollbar_mode(tv, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_style(tv, &style_no_sb, LV_PART_SCROLLBAR);
    lv_obj_add_style(tv, &style_no_sb, LV_PART_SCROLLBAR | LV_STATE_SCROLLED);

    /* Snap to center */
    lv_obj_set_scroll_snap_x(tv, LV_SCROLL_SNAP_CENTER);
    lv_obj_set_scroll_snap_y(tv, LV_SCROLL_SNAP_CENTER);
    lv_obj_set_scroll_dir(tv, LV_DIR_NONE);

    /* Cross Tile Grid matching Arduino XiaoWatch baseline:
     * Center: Pilot Clock Face (1,1)
     * Top:    Notifications Drawer (1,0)
     * Bottom: Activity & Health (1,2)
     * Left:   Settings & About (0,1)
     * Right:  Quick Controls (2,1)
     */
    tile_left   = lv_tileview_add_tile(tv, 0, 1, LV_DIR_RIGHT);
    tile_top    = lv_tileview_add_tile(tv, 1, 0, LV_DIR_BOTTOM);
    tile_center = lv_tileview_add_tile(tv, 1, 1, LV_DIR_ALL);
    tile_bottom = lv_tileview_add_tile(tv, 1, 2, LV_DIR_TOP);
    tile_right  = lv_tileview_add_tile(tv, 2, 1, LV_DIR_LEFT);

    /* Ensure every individual tile has scrollbars off */
    lv_obj_t *tiles[] = {tile_top, tile_center, tile_bottom, tile_left, tile_right};
    for (int i = 0; i < 5; i++) {
        lv_obj_add_style(tiles[i], &style_no_sb, LV_PART_SCROLLBAR);
        lv_obj_add_style(tiles[i], &style_no_sb, LV_PART_SCROLLBAR | LV_STATE_SCROLLED);
        lv_obj_set_scrollbar_mode(tiles[i], LV_SCROLLBAR_MODE_OFF);
    }

    /* Build tile content */
    build_pilot_face(tile_center);
    build_notif_tile(tile_top);
    build_activity_tile(tile_bottom);
    build_settings_tile(tile_left);
    build_controls_tile(tile_right);

    /* Start at center watch face */
    g_current_tile = tile_center;
    lv_obj_set_tile(tv, tile_center, LV_ANIM_OFF);

    /* Register direct hardware LVGL pointer indev driver */
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = my_touchpad_read;
    lv_indev_drv_register(&indev_drv);

    LOG_INF("Pilot Face UI & Direct Touch InDev Initialized successfully");
}



void ui_update_time(int hour, int min, int sec) {
    if (!g_line_sec || !g_line_min || !g_line_hour) return;

    /* Update Second Hand */
    float s_angle = (sec * 6.0f - 90.0f) * (PI / 180.0f);
    p_sec[0].x = 120;
    p_sec[0].y = 120;
    p_sec[1].x = 120 + (int16_t)(cosf(s_angle) * 110.0f);
    p_sec[1].y = 120 + (int16_t)(sinf(s_angle) * 110.0f);
    lv_line_set_points(g_line_sec, p_sec, 2);

    static int last_min = -1;
    if (min != last_min) {
        last_min = min;

        /* Update Minute Hand */
        float m_angle = (min * 6.0f - 90.0f) * (PI / 180.0f);
        p_min[0].x = 120;
        p_min[0].y = 120;
        p_min[1].x = 120 + (int16_t)(cosf(m_angle) * 90.0f);
        p_min[1].y = 120 + (int16_t)(sinf(m_angle) * 90.0f);
        lv_line_set_points(g_line_min, p_min, 2);

        /* Update Hour Hand */
        float h_val = (hour % 12) + (min / 60.0f);
        float h_angle = (h_val * 30.0f - 90.0f) * (PI / 180.0f);
        p_hour[0].x = 120;
        p_hour[0].y = 120;
        p_hour[1].x = 120 + (int16_t)(cosf(h_angle) * 60.0f);
        p_hour[1].y = 120 + (int16_t)(sinf(h_angle) * 60.0f);
        lv_line_set_points(g_line_hour, p_hour, 2);

        /* Update Digital Clock (12-hour format) */
        if (g_digital_clock && g_digital_colon && g_digital_minutes) {
            char buf_h[8];
            char buf_m[8];
            int h12 = (hour % 12) ? (hour % 12) : 12;
            snprintf(buf_h, sizeof(buf_h), "%d", h12);
            snprintf(buf_m, sizeof(buf_m), "%02d", min);
            lv_label_set_text(g_digital_clock, buf_h);
            lv_label_set_text(g_digital_minutes, buf_m);
            lv_obj_align_to(g_digital_clock, g_digital_colon, LV_ALIGN_OUT_LEFT_MID, 0, 0);
            lv_obj_align_to(g_digital_minutes, g_digital_colon, LV_ALIGN_OUT_RIGHT_MID, 0, 0);
        }
    }
}

void ui_update_date(int year, int mon, int day, int wday) {
    if (g_label_dotw && wday >= 0 && wday < 7) {
        lv_label_set_text(g_label_dotw, day_names[wday]);
    }
    if (g_label_month && mon >= 1 && mon <= 12) {
        lv_label_set_text(g_label_month, month_names[mon - 1]);
    }
    if (g_label_date_num) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%d", day);
        lv_label_set_text(g_label_date_num, buf);
    }
}

void ui_update_battery(int pct, bool charging) {
    if (!g_bat_outline) return;

    /* Outline color: Cyan when charging, White when discharging */
    lv_color_t outline_color = charging ? lv_color_hex(0x00FFFF) : lv_color_white();
    lv_obj_set_style_border_color(g_bat_outline, outline_color, 0);
    if (g_bat_nub) {
        lv_obj_set_style_bg_color(g_bat_nub, outline_color, 0);
    }

    /* Bar color based on charge status / percentage */
    lv_color_t bar_color;
    if (charging) {
        bar_color = lv_color_hex(0x00FF00); /* Green charging */
    } else if (pct > 80) {
        bar_color = lv_color_hex(0x00FF00); /* Green (>=80%) */
    } else if (pct < 20) {
        bar_color = lv_color_hex(0xFF1744); /* Red (<20%) */
    } else {
        bar_color = lv_color_white();       /* White (20-80%) */
    }

    /* 5 Segment bars */
    for (int i = 0; i < 5; i++) {
        if (!g_bat_bars[i]) continue;
        if (pct > (i * 20)) {
            lv_obj_set_style_bg_color(g_bat_bars[i], bar_color, 0);
        } else {
            lv_obj_set_style_bg_color(g_bat_bars[i], lv_color_hex(0x444444), 0);
        }
    }

    if (g_settings_bat_lbl) {
        char buf[32];
        snprintf(buf, sizeof(buf), "Battery: %d%% (%s)", pct, charging ? "Chg" : "Dischg");
        lv_label_set_text(g_settings_bat_lbl, buf);
    }
}

void ui_update_steps(uint32_t steps, uint32_t goal) {
    if (g_label_steps) {
        char buf[32];
        snprintf(buf, sizeof(buf), "Steps: %u", steps);
        lv_label_set_text(g_label_steps, buf);
    }
    if (g_act_steps_lbl) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%u", steps);
        lv_label_set_text(g_act_steps_lbl, buf);
    }
    if (g_act_bar && goal > 0) {
        lv_bar_set_value(g_act_bar, steps > goal ? goal : steps, LV_ANIM_OFF);
    }
}

void ui_update_ble(bool connected) {
    if (g_label_ble) {
        if (connected) {
            lv_obj_set_style_text_color(g_label_ble, lv_color_hex(0x00E676), 0);
            lv_label_set_text(g_label_ble, "BLE: SYNC");
        } else {
            lv_obj_set_style_text_color(g_label_ble, lv_color_hex(0x888888), 0);
            lv_label_set_text(g_label_ble, "BLE: ADV");
        }
    }
    if (g_settings_ble_lbl) {
        lv_label_set_text(g_settings_ble_lbl, connected ? "BLE: Connected (NUS)" : "BLE: Advertising");
    }
}

static void notif_dismiss_cb(lv_event_t *e) {
    if (notif_modal) {
        lv_obj_del(notif_modal);
        notif_modal = NULL;
    }
}

void ui_show_notification(const char *sender, const char *title, const char *body) {
    /* Update persistent drawer on tile_top */
    if (g_notif_sender_lbl) {
        lv_label_set_text(g_notif_sender_lbl, sender ? sender : "Notification");
    }
    if (g_notif_body_lbl) {
        char buf[128];
        snprintf(buf, sizeof(buf), "%s\n%s", title ? title : "", body ? body : "");
        lv_label_set_text(g_notif_body_lbl, buf);
    }

    /* Show modal popup card on top layer */
    if (notif_modal) {
        lv_obj_del(notif_modal);
        notif_modal = NULL;
    }

    notif_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(notif_modal, 210, 140);
    lv_obj_align(notif_modal, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(notif_modal, lv_color_hex(0x1A1A24), 0);
    lv_obj_set_style_border_color(notif_modal, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(notif_modal, 2, 0);
    lv_obj_set_style_radius(notif_modal, 14, 0);
    lv_obj_clear_flag(notif_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(notif_modal, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(notif_modal, notif_dismiss_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_from = lv_label_create(notif_modal);
    lv_obj_set_style_text_color(lbl_from, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_text_font(lbl_from, &lv_font_montserrat_14, 0);
    lv_label_set_text(lbl_from, sender ? sender : "Notification");
    lv_obj_align(lbl_from, LV_ALIGN_TOP_LEFT, 2, 2);

    lv_obj_t *lbl_subj = lv_label_create(notif_modal);
    lv_obj_set_style_text_color(lbl_subj, lv_color_white(), 0);
    lv_obj_set_style_text_font(lbl_subj, &lv_font_montserrat_12, 0);
    lv_label_set_long_mode(lbl_subj, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl_subj, 180);
    lv_label_set_text(lbl_subj, title ? title : "");
    lv_obj_align(lbl_subj, LV_ALIGN_TOP_LEFT, 2, 22);

    lv_obj_t *lbl_msg = lv_label_create(notif_modal);
    lv_obj_set_style_text_color(lbl_msg, lv_color_hex(0xCCCCCC), 0);
    lv_obj_set_style_text_font(lbl_msg, &lv_font_montserrat_12, 0);
    lv_label_set_long_mode(lbl_msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_msg, 180);
    lv_label_set_text(lbl_msg, body ? body : "");
    lv_obj_align(lbl_msg, LV_ALIGN_TOP_LEFT, 2, 42);

    lv_obj_t *lbl_tap = lv_label_create(notif_modal);
    lv_obj_set_style_text_color(lbl_tap, lv_color_hex(0x666666), 0);
    lv_obj_set_style_text_font(lbl_tap, &lv_font_montserrat_12, 0);
    lv_label_set_text(lbl_tap, "Tap card to dismiss");
    lv_obj_align(lbl_tap, LV_ALIGN_BOTTOM_MID, 0, -2);

}

/*
 * ui.c - XiaoWatch Authentic Pilot Face & Drawer Navigation for Zephyr OS & LVGL v8
 *
 * Target: Seeed Round GC9A01A 240x240 Display
 * Features:
 *   - Center (1,1): Authentic Pilot Watch Face (ticks, numbers, complications, analog hands)
 *   - Top Drawer (1,0): Non-transparent Notification Card with Horizontal Multi-Notification Paging & Dismissal
 *   - Bottom Drawer (1,2): Activity & Health Tracker with Goal Adjustment & 24-Hour Hourly Bar History Chart
 *   - Left Drawer (0,1): Settings Panel (Brightness, Sleep Timeout, 12h/24h Format, Wrist Wake, System Status)
 *   - Right Drawer (2,1): Quick Controls & Connectivity Info
 *   - Direct Hardware CST816S Touch Driver with debounced gesture navigation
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
static struct gpio_callback touch_int_cb_data;

static void touch_int_isr(const struct device *dev, struct gpio_callback *cb, uint32_t pins) {
    ARG_UNUSED(dev);
    ARG_UNUSED(cb);
    ARG_UNUSED(pins);
    ws_activity_tagged("touch_int_isr");
}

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

/* Debounced Gesture Detection State */
static int16_t gesture_start_x = -1;
static int16_t gesture_start_y = -1;
static bool gesture_active = false;

/* --- Notification Tile Widgets --- */
static lv_obj_t *g_notif_card = NULL;
static lv_obj_t *g_notif_sender_lbl = NULL;
static lv_obj_t *g_notif_page_lbl = NULL;
static lv_obj_t *g_notif_title_lbl = NULL;
static lv_obj_t *g_notif_body_lbl = NULL;
static lv_obj_t *g_notif_btn_prev = NULL;
static lv_obj_t *g_notif_btn_next = NULL;
static lv_obj_t *g_notif_btn_dismiss = NULL;
static uint8_t g_notif_cur_idx = 0;

/* --- Activity Tile Widgets --- */
static lv_obj_t *g_act_summary_view = NULL;
static lv_obj_t *g_act_hourly_view = NULL;
static lv_obj_t *g_act_toggle_btn = NULL;
static lv_obj_t *g_act_toggle_lbl = NULL;
static bool g_act_show_hourly = false;

static lv_obj_t *g_act_steps_lbl = NULL;
static lv_obj_t *g_act_pct_lbl = NULL;
static lv_obj_t *g_act_bar = NULL;
static lv_obj_t *g_act_dist_lbl = NULL;
static lv_obj_t *g_act_cal_lbl = NULL;
static lv_obj_t *g_act_goal_lbl = NULL;

static lv_obj_t *g_hourly_bars[24] = {NULL};
static lv_obj_t *g_hourly_stat_lbl = NULL;

/* --- Settings Tile Widgets --- */
static lv_obj_t *g_btn_timeout[4] = {NULL};
static lv_obj_t *g_btn_bright[4] = {NULL};
static lv_obj_t *g_lbl_format = NULL;
static lv_obj_t *g_lbl_wrist = NULL;
static lv_obj_t *g_lbl_settings_info = NULL;

static const uint32_t timeout_vals[4] = {15, 30, 60, 0};
static const uint8_t bright_vals[4] = {25, 50, 75, 100};

/* --- Quick Controls Widgets --- */
static lv_obj_t *g_settings_ble_lbl = NULL;
static lv_obj_t *g_settings_bat_lbl = NULL;

/* --- Analog Face Elements --- */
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

/* Notification Popup Modal */
static lv_obj_t *notif_modal = NULL;

static const char *const day_names[7] = {
    "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"
};

static const char *const month_names[12] = {
    "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
    "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"
};

/* Forward declarations */
static void notif_page_prev(void);
static void notif_page_next(void);
static void act_toggle_view(void);

/* --- Navigation & Return Callbacks --- */
void ui_navigate_to(lv_obj_t *target) {
    if (!tv || !target) return;
    g_current_tile = target;
    lv_obj_set_tile(tv, target, LV_ANIM_ON);
}

static void return_to_clock_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    ui_navigate_to(tile_center);
}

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

    /* 2. Hour Numbers (12, 1, 2, ... 11) using Montserrat 20 */
    static const int16_t num_radii[12] = {
        97,  /* 12 o'clock */
        96,  /* 1 o'clock */
        96,  /* 2 o'clock */
        94,  /* 3 o'clock */
        96,  /* 4 o'clock */
        96,  /* 5 o'clock */
        96,  /* 6 o'clock */
        96,  /* 7 o'clock */
        96,  /* 8 o'clock */
        94,  /* 9 o'clock */
        97,  /* 10 o'clock */
        96   /* 11 o'clock */
    };

    static const char *const hour_labels[12] = {
        "12", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11"
    };

    for (int i = 0; i < 12; i++) {
        float angle = (i * 30.0f - 90.0f) * (PI / 180.0f);
        int16_t r = num_radii[i];
        int16_t nx = 120 + (int16_t)(cosf(angle) * r);
        int16_t ny = 120 + (int16_t)(sinf(angle) * r);

        lv_obj_t *lbl = lv_label_create(parent);
        lv_label_set_text(lbl, hour_labels[i]);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
        lv_obj_align(lbl, LV_ALIGN_CENTER, nx - 120, ny - 120);
    }

    /* 3. Complication: Day of the Week (9 o'clock) */
    g_label_dotw = lv_label_create(parent);
    lv_label_set_text(g_label_dotw, "SUN");
    lv_obj_set_style_text_font(g_label_dotw, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(g_label_dotw, lv_color_hex(0x00FF00), 0);
    lv_obj_align(g_label_dotw, LV_ALIGN_CENTER, -60, 0);

    /* 4. Complication: Month & Date Box (3 o'clock) */
    g_label_month = lv_label_create(parent);
    lv_label_set_text(g_label_month, "JAN");
    lv_obj_set_style_text_font(g_label_month, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_label_month, lv_color_white(), 0);
    lv_obj_align(g_label_month, LV_ALIGN_CENTER, 48, -16);

    g_cont_date_box = lv_obj_create(parent);
    lv_obj_set_size(g_cont_date_box, 26, 20);
    lv_obj_align(g_cont_date_box, LV_ALIGN_CENTER, 56, 0);
    lv_obj_set_style_bg_color(g_cont_date_box, lv_color_black(), 0);
    lv_obj_set_style_border_color(g_cont_date_box, lv_color_hex(0x00FF00), 0);
    lv_obj_set_style_border_width(g_cont_date_box, 2, 0);
    lv_obj_set_style_pad_all(g_cont_date_box, 0, 0);
    lv_obj_set_style_radius(g_cont_date_box, 2, 0);
    lv_obj_clear_flag(g_cont_date_box, LV_OBJ_FLAG_SCROLLABLE);

    g_label_date_num = lv_label_create(g_cont_date_box);
    lv_label_set_text(g_label_date_num, "1");
    lv_obj_set_style_text_font(g_label_date_num, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_label_date_num, lv_color_white(), 0);
    lv_obj_center(g_label_date_num);

    /* 5. Complication: Digital Clock (12 o'clock, 52px above center) */
    g_digital_colon = lv_label_create(parent);
    lv_label_set_text(g_digital_colon, ":");
    lv_obj_set_style_text_font(g_digital_colon, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(g_digital_colon, lv_color_hex(0x888888), 0);
    lv_obj_align(g_digital_colon, LV_ALIGN_CENTER, 0, -52);

    g_digital_clock = lv_label_create(parent);
    lv_label_set_text(g_digital_clock, "12");
    lv_obj_set_style_text_font(g_digital_clock, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(g_digital_clock, lv_color_hex(0x888888), 0);
    lv_obj_align_to(g_digital_clock, g_digital_colon, LV_ALIGN_OUT_LEFT_MID, 0, 0);

    g_digital_minutes = lv_label_create(parent);
    lv_label_set_text(g_digital_minutes, "00");
    lv_obj_set_style_text_font(g_digital_minutes, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(g_digital_minutes, lv_color_hex(0x888888), 0);
    lv_obj_align_to(g_digital_minutes, g_digital_colon, LV_ALIGN_OUT_RIGHT_MID, 0, 0);

    /* 6. Complication: Battery Gauge (6 o'clock) */
    build_battery_display(parent);

    /* 7. Complication: Subdial Steps & BLE Status */
    g_label_steps = lv_label_create(parent);
    lv_label_set_text(g_label_steps, "Steps: 0");
    lv_obj_set_style_text_font(g_label_steps, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_label_steps, lv_color_hex(0x00E5FF), 0);
    lv_obj_align(g_label_steps, LV_ALIGN_CENTER, 0, -22);

    g_label_ble = lv_label_create(parent);
    lv_label_set_text(g_label_ble, "BLE: ADV");
    lv_obj_set_style_text_font(g_label_ble, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_label_ble, lv_color_hex(0x888888), 0);
    lv_obj_align(g_label_ble, LV_ALIGN_CENTER, 0, 22);

    /* 8. Analog Hands */
    static lv_style_t style_hour;
    lv_style_init(&style_hour);
    lv_style_set_line_width(&style_hour, 6);
    lv_style_set_line_color(&style_hour, lv_color_hex(0x2979FF));
    g_line_hour = lv_line_create(parent);
    lv_obj_add_style(g_line_hour, &style_hour, 0);

    static lv_style_t style_min;
    lv_style_init(&style_min);
    lv_style_set_line_width(&style_min, 4);
    lv_style_set_line_color(&style_min, lv_color_hex(0x00E676));
    g_line_min = lv_line_create(parent);
    lv_obj_add_style(g_line_min, &style_min, 0);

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

/* --- Direct Hardware CST816S Touch Read --- */
bool ui_is_touch_pressed(void) {
    if (!touch_int.port || !device_is_ready(touch_int.port)) {
        return false;
    }
    return gpio_pin_get_raw(touch_int.port, touch_int.pin) == 0;
}

static bool touch_hw_read(int16_t *x, int16_t *y);

void ui_touch_flush(void) {
    if (ui_is_touch_pressed()) {
        int16_t dummy_x = 0, dummy_y = 0;
        touch_hw_read(&dummy_x, &dummy_y);
    }
}

static bool touch_hw_read(int16_t *x, int16_t *y) {
    if (!device_is_ready(touch_int.port) || !device_is_ready(touch_i2c.bus)) {
        return false;
    }

    /* Pin D7 (P1.12): LOW (0) means touched, HIGH (1) released */
    if (gpio_pin_get_raw(touch_int.port, touch_int.pin) != 0) {
        return false;
    }

    uint8_t reg = 0x02;
    uint8_t data[6];
    int ret = i2c_write_read_dt(&touch_i2c, &reg, 1, data, sizeof(data));
    if (ret != 0) {
        return false;
    }

    if ((data[0] & 0x0F) > 0) {
        if (x) *x = ((data[1] & 0x0F) << 8) | data[2];
        if (y) *y = ((data[3] & 0x0F) << 8) | data[4];
        return true;
    }

    return false;
}

/* --- Dedicated LVGL pointer indev reading hardware directly & handling gestures --- */
static void my_touchpad_read(lv_indev_drv_t *drv, lv_indev_data_t *data) {
    ARG_UNUSED(drv);
    int16_t tx = 0, ty = 0;

    if (touch_hw_read(&tx, &ty)) {
        data->state = LV_INDEV_STATE_PRESSED;
        data->point.x = tx;
        data->point.y = ty;

        if (!gesture_active) {
            ws_activity_tagged("touchpad_press");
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
                            if (g_current_tile == tile_top) {
                                notif_page_prev();
                            } else if (g_current_tile == tile_bottom) {
                                act_toggle_view();
                            } else if (g_current_tile == tile_center && tile_left) {
                                ui_navigate_to(tile_left);
                            } else if (g_current_tile == tile_right && tile_center) {
                                ui_navigate_to(tile_center);
                            }
                        } else {
                            /* Swipe left */
                            if (g_current_tile == tile_top) {
                                notif_page_next();
                            } else if (g_current_tile == tile_bottom) {
                                act_toggle_view();
                            } else if (g_current_tile == tile_center && tile_right) {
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
        data->state = LV_INDEV_STATE_RELEASED;
        gesture_active = false;
        gesture_start_x = -1;
        gesture_start_y = -1;
    }
}

/* ============================================================================== */
/* TOP DRAWER: Overhauled Solid Notification Card & Horizontal Multi-Paging       */
/* ============================================================================== */
static void notif_page_prev(void) {
    if (g_notif_cur_idx > 0) {
        g_notif_cur_idx--;
        ui_refresh_notifications();
    }
}

static void notif_page_next(void) {
    uint8_t count = ws_notif_count();
    if (count > 0 && g_notif_cur_idx + 1 < count) {
        g_notif_cur_idx++;
        ui_refresh_notifications();
    }
}

static void notif_prev_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    notif_page_prev();
}

static void notif_next_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    notif_page_next();
}

static void notif_dismiss_item_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    uint8_t count = ws_notif_count();
    if (count > 0) {
        ws_notif_dismiss_at(g_notif_cur_idx);
        uint8_t new_count = ws_notif_count();
        if (g_notif_cur_idx >= new_count && g_notif_cur_idx > 0) {
            g_notif_cur_idx = new_count - 1;
        }
        ui_refresh_notifications();
    }
}

static void build_notif_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(title, "NOTIFICATIONS");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 16);

    /* Solid Opaque Card (fits perfectly inside circular chord) */
    g_notif_card = lv_obj_create(parent);
    lv_obj_set_size(g_notif_card, 204, 130);
    lv_obj_align(g_notif_card, LV_ALIGN_CENTER, 0, 6);
    lv_obj_set_style_bg_color(g_notif_card, lv_color_hex(0x141824), 0);
    lv_obj_set_style_bg_opa(g_notif_card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_notif_card, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(g_notif_card, 2, 0);
    lv_obj_set_style_radius(g_notif_card, 12, 0);
    lv_obj_set_style_pad_all(g_notif_card, 6, 0);
    lv_obj_clear_flag(g_notif_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(g_notif_card, LV_SCROLLBAR_MODE_OFF);

    /* Sender Label */
    g_notif_sender_lbl = lv_label_create(g_notif_card);
    lv_obj_set_style_text_font(g_notif_sender_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_notif_sender_lbl, lv_color_hex(0x00FF88), 0);
    lv_label_set_text(g_notif_sender_lbl, "No New Alerts");
    lv_obj_align(g_notif_sender_lbl, LV_ALIGN_TOP_LEFT, 2, 2);

    /* Paging Indicator (e.g. "1 / 3") */
    g_notif_page_lbl = lv_label_create(g_notif_card);
    lv_obj_set_style_text_font(g_notif_page_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_notif_page_lbl, lv_color_hex(0xFFD54F), 0);
    lv_label_set_text(g_notif_page_lbl, "");
    lv_obj_align(g_notif_page_lbl, LV_ALIGN_TOP_RIGHT, -2, 2);

    /* Title / Subject Label */
    g_notif_title_lbl = lv_label_create(g_notif_card);
    lv_obj_set_style_text_font(g_notif_title_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_notif_title_lbl, lv_color_white(), 0);
    lv_label_set_long_mode(g_notif_title_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(g_notif_title_lbl, 188);
    lv_label_set_text(g_notif_title_lbl, "");
    lv_obj_align(g_notif_title_lbl, LV_ALIGN_TOP_LEFT, 2, 22);

    /* Body Text Label */
    g_notif_body_lbl = lv_label_create(g_notif_card);
    lv_obj_set_style_text_font(g_notif_body_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_notif_body_lbl, lv_color_hex(0xC5CAE9), 0);
    lv_label_set_long_mode(g_notif_body_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_notif_body_lbl, 188);
    lv_label_set_text(g_notif_body_lbl, "Notifications from Gadgetbridge will appear here. Swipe left/right to browse.");
    lv_obj_align(g_notif_body_lbl, LV_ALIGN_TOP_LEFT, 2, 38);

    /* Navigation Action Buttons Row */
    g_notif_btn_prev = lv_btn_create(g_notif_card);
    lv_obj_set_size(g_notif_btn_prev, 38, 26);
    lv_obj_align(g_notif_btn_prev, LV_ALIGN_BOTTOM_LEFT, 2, -2);
    lv_obj_set_style_bg_color(g_notif_btn_prev, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(g_notif_btn_prev, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(g_notif_btn_prev, 1, 0);
    lv_obj_set_style_radius(g_notif_btn_prev, 13, 0);
    lv_obj_add_event_cb(g_notif_btn_prev, notif_prev_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_prev = lv_label_create(g_notif_btn_prev);
    lv_label_set_text(lbl_prev, "<");
    lv_obj_set_style_text_font(lbl_prev, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_prev, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(lbl_prev);

    g_notif_btn_dismiss = lv_btn_create(g_notif_card);
    lv_obj_set_size(g_notif_btn_dismiss, 68, 26);
    lv_obj_align(g_notif_btn_dismiss, LV_ALIGN_BOTTOM_MID, 0, -2);
    lv_obj_set_style_bg_color(g_notif_btn_dismiss, lv_color_hex(0x281B24), 0);
    lv_obj_set_style_border_color(g_notif_btn_dismiss, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(g_notif_btn_dismiss, 1, 0);
    lv_obj_set_style_radius(g_notif_btn_dismiss, 13, 0);
    lv_obj_add_event_cb(g_notif_btn_dismiss, notif_dismiss_item_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_dismiss = lv_label_create(g_notif_btn_dismiss);
    lv_label_set_text(lbl_dismiss, "Dismiss");
    lv_obj_set_style_text_font(lbl_dismiss, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_dismiss, lv_color_hex(0xFF5252), 0);
    lv_obj_center(lbl_dismiss);

    g_notif_btn_next = lv_btn_create(g_notif_card);
    lv_obj_set_size(g_notif_btn_next, 38, 26);
    lv_obj_align(g_notif_btn_next, LV_ALIGN_BOTTOM_RIGHT, -2, -2);
    lv_obj_set_style_bg_color(g_notif_btn_next, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(g_notif_btn_next, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(g_notif_btn_next, 1, 0);
    lv_obj_set_style_radius(g_notif_btn_next, 13, 0);
    lv_obj_add_event_cb(g_notif_btn_next, notif_next_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_next = lv_label_create(g_notif_btn_next);
    lv_label_set_text(lbl_next, ">");
    lv_obj_set_style_text_font(lbl_next, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_next, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(lbl_next);

    /* Clickable Return Button positioned safely within circular chord */
    lv_obj_t *back_btn = lv_btn_create(parent);
    lv_obj_set_size(back_btn, 136, 28);
    lv_obj_align(back_btn, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_set_style_bg_color(back_btn, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(back_btn, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(back_btn, 1, 0);
    lv_obj_set_style_radius(back_btn, 14, 0);
    lv_obj_add_event_cb(back_btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(back_lbl, "^ Return to Clock ^");
    lv_obj_center(back_lbl);
}

void ui_refresh_notifications(void) {
    if (!g_notif_sender_lbl || !g_notif_body_lbl) return;

    uint8_t count = ws_notif_count();
    if (count == 0) {
        lv_label_set_text(g_notif_sender_lbl, "No Active Alerts");
        lv_obj_set_style_text_color(g_notif_sender_lbl, lv_color_hex(0x00FF88), 0);
        if (g_notif_page_lbl) lv_label_set_text(g_notif_page_lbl, "");
        if (g_notif_title_lbl) lv_label_set_text(g_notif_title_lbl, "All Caught Up");
        lv_label_set_text(g_notif_body_lbl, "Notifications from Gadgetbridge will appear here. Swipe left/right to browse multiple alerts.");
        if (g_notif_btn_prev) lv_obj_add_state(g_notif_btn_prev, LV_STATE_DISABLED);
        if (g_notif_btn_next) lv_obj_add_state(g_notif_btn_next, LV_STATE_DISABLED);
        if (g_notif_btn_dismiss) lv_obj_add_state(g_notif_btn_dismiss, LV_STATE_DISABLED);
        return;
    }

    if (g_notif_cur_idx >= count) {
        g_notif_cur_idx = count - 1;
    }

    gb_notification_t n;
    if (ws_notif_get_at(g_notif_cur_idx, &n)) {
        lv_label_set_text(g_notif_sender_lbl, n.sender[0] ? n.sender : "Notification");
        lv_obj_set_style_text_color(g_notif_sender_lbl, lv_color_hex(0x00E5FF), 0);

        if (g_notif_page_lbl) {
            char page_buf[16];
            snprintf(page_buf, sizeof(page_buf), "%u / %u", g_notif_cur_idx + 1, count);
            lv_label_set_text(g_notif_page_lbl, page_buf);
        }

        if (g_notif_title_lbl) {
            lv_label_set_text(g_notif_title_lbl, n.title);
        }

        lv_label_set_text(g_notif_body_lbl, n.body);

        if (g_notif_btn_prev) {
            if (g_notif_cur_idx > 0) {
                lv_obj_clear_state(g_notif_btn_prev, LV_STATE_DISABLED);
            } else {
                lv_obj_add_state(g_notif_btn_prev, LV_STATE_DISABLED);
            }
        }
        if (g_notif_btn_next) {
            if (g_notif_cur_idx + 1 < count) {
                lv_obj_clear_state(g_notif_btn_next, LV_STATE_DISABLED);
            } else {
                lv_obj_add_state(g_notif_btn_next, LV_STATE_DISABLED);
            }
        }
        if (g_notif_btn_dismiss) {
            lv_obj_clear_state(g_notif_btn_dismiss, LV_STATE_DISABLED);
        }
    }
}

/* ============================================================================== */
/* BOTTOM DRAWER: Overhauled Activity Tracker, Goal Setting & Hourly Bar Graphs   */
/* ============================================================================== */
static void act_set_view(bool hourly) {
    g_act_show_hourly = hourly;
    if (g_act_show_hourly) {
        lv_obj_add_flag(g_act_summary_view, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(g_act_hourly_view, LV_OBJ_FLAG_HIDDEN);
        if (g_act_toggle_lbl) lv_label_set_text(g_act_toggle_lbl, "Hourly Bars");
        if (g_act_toggle_btn) {
            lv_obj_set_style_bg_color(g_act_toggle_btn, lv_color_hex(0x00E5FF), 0);
            lv_obj_set_style_text_color(g_act_toggle_lbl, lv_color_black(), 0);
        }
    } else {
        lv_obj_clear_flag(g_act_summary_view, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_act_hourly_view, LV_OBJ_FLAG_HIDDEN);
        if (g_act_toggle_lbl) lv_label_set_text(g_act_toggle_lbl, "Summary");
        if (g_act_toggle_btn) {
            lv_obj_set_style_bg_color(g_act_toggle_btn, lv_color_hex(0x1F2438), 0);
            lv_obj_set_style_text_color(g_act_toggle_lbl, lv_color_hex(0x00E5FF), 0);
        }
    }
    ui_refresh_activity();
}

static void act_toggle_view(void) {
    act_set_view(!g_act_show_hourly);
}

static void act_toggle_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    act_toggle_view();
}

static void act_goal_down_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    uint32_t goal = ws_get_step_goal();
    if (goal > 1000) {
        ws_set_step_goal(goal - 1000);
        ui_refresh_activity();
    }
}

static void act_goal_up_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    uint32_t goal = ws_get_step_goal();
    if (goal < 50000) {
        ws_set_step_goal(goal + 1000);
        ui_refresh_activity();
    }
}

static void build_activity_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);

    /* View Switcher Pill in Top Chord */
    g_act_toggle_btn = lv_btn_create(parent);
    lv_obj_set_size(g_act_toggle_btn, 130, 24);
    lv_obj_align(g_act_toggle_btn, LV_ALIGN_TOP_MID, 0, 16);
    lv_obj_set_style_bg_color(g_act_toggle_btn, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(g_act_toggle_btn, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(g_act_toggle_btn, 1, 0);
    lv_obj_set_style_radius(g_act_toggle_btn, 12, 0);
    lv_obj_add_event_cb(g_act_toggle_btn, act_toggle_cb, LV_EVENT_CLICKED, NULL);

    g_act_toggle_lbl = lv_label_create(g_act_toggle_btn);
    lv_obj_set_style_text_font(g_act_toggle_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_act_toggle_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(g_act_toggle_lbl, "Summary");
    lv_obj_center(g_act_toggle_lbl);

    /* ---------------------------------------------------- */
    /* VIEW 1: Summary View (Steps, Bar, Dist/Cal, Goal Set) */
    /* ---------------------------------------------------- */
    g_act_summary_view = lv_obj_create(parent);
    lv_obj_set_size(g_act_summary_view, 204, 134);
    lv_obj_align(g_act_summary_view, LV_ALIGN_CENTER, 0, 8);
    lv_obj_set_style_bg_color(g_act_summary_view, lv_color_hex(0x141824), 0);
    lv_obj_set_style_bg_opa(g_act_summary_view, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_act_summary_view, lv_color_hex(0x2C3550), 0);
    lv_obj_set_style_border_width(g_act_summary_view, 1, 0);
    lv_obj_set_style_radius(g_act_summary_view, 10, 0);
    lv_obj_clear_flag(g_act_summary_view, LV_OBJ_FLAG_SCROLLABLE);

    /* Steps Count (Large White) */
    g_act_steps_lbl = lv_label_create(g_act_summary_view);
    lv_obj_set_style_text_font(g_act_steps_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(g_act_steps_lbl, lv_color_white(), 0);
    lv_label_set_text(g_act_steps_lbl, "0");
    lv_obj_align(g_act_steps_lbl, LV_ALIGN_TOP_MID, 0, 2);

    /* Goal % Subtitle */
    g_act_pct_lbl = lv_label_create(g_act_summary_view);
    lv_obj_set_style_text_font(g_act_pct_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_act_pct_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(g_act_pct_lbl, "0% of Goal");
    lv_obj_align(g_act_pct_lbl, LV_ALIGN_TOP_MID, 0, 36);

    /* Progress Bar */
    g_act_bar = lv_bar_create(g_act_summary_view);
    lv_obj_set_size(g_act_bar, 156, 6);
    lv_obj_align(g_act_bar, LV_ALIGN_TOP_MID, 0, 52);
    lv_bar_set_range(g_act_bar, 0, 10000);
    lv_bar_set_value(g_act_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(g_act_bar, lv_color_hex(0x222638), LV_PART_MAIN);
    lv_obj_set_style_bg_color(g_act_bar, lv_color_hex(0x00E5FF), LV_PART_INDICATOR);
    lv_obj_set_style_radius(g_act_bar, 3, LV_PART_INDICATOR);

    /* Metrics: Distance & Calories Row */
    g_act_dist_lbl = lv_label_create(g_act_summary_view);
    lv_obj_set_style_text_font(g_act_dist_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_act_dist_lbl, lv_color_hex(0x00FF88), 0);
    lv_label_set_text(g_act_dist_lbl, "0.00 km");
    lv_obj_align(g_act_dist_lbl, LV_ALIGN_TOP_LEFT, 18, 64);

    g_act_cal_lbl = lv_label_create(g_act_summary_view);
    lv_obj_set_style_text_font(g_act_cal_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_act_cal_lbl, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(g_act_cal_lbl, "0 kcal");
    lv_obj_align(g_act_cal_lbl, LV_ALIGN_TOP_RIGHT, -18, 64);

    /* Interactive Goal Adjust Controls: [-] Goal [+] */
    lv_obj_t *btn_down = lv_btn_create(g_act_summary_view);
    lv_obj_set_size(btn_down, 30, 24);
    lv_obj_align(btn_down, LV_ALIGN_BOTTOM_LEFT, 14, -6);
    lv_obj_set_style_bg_color(btn_down, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(btn_down, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(btn_down, 1, 0);
    lv_obj_set_style_radius(btn_down, 12, 0);
    lv_obj_add_event_cb(btn_down, act_goal_down_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_d = lv_label_create(btn_down);
    lv_label_set_text(lbl_d, "-");
    lv_obj_set_style_text_font(lbl_d, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_d, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(lbl_d);

    g_act_goal_lbl = lv_label_create(g_act_summary_view);
    lv_obj_set_style_text_font(g_act_goal_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_act_goal_lbl, lv_color_white(), 0);
    lv_label_set_text(g_act_goal_lbl, "Goal: 10,000");
    lv_obj_align(g_act_goal_lbl, LV_ALIGN_BOTTOM_MID, 0, -10);

    lv_obj_t *btn_up = lv_btn_create(g_act_summary_view);
    lv_obj_set_size(btn_up, 30, 24);
    lv_obj_align(btn_up, LV_ALIGN_BOTTOM_RIGHT, -14, -6);
    lv_obj_set_style_bg_color(btn_up, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(btn_up, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(btn_up, 1, 0);
    lv_obj_set_style_radius(btn_up, 12, 0);
    lv_obj_add_event_cb(btn_up, act_goal_up_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_u = lv_label_create(btn_up);
    lv_label_set_text(lbl_u, "+");
    lv_obj_set_style_text_font(lbl_u, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_u, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(lbl_u);

    /* ---------------------------------------------------- */
    /* VIEW 2: Hourly Bar Graphs (Current Day History)       */
    /* ---------------------------------------------------- */
    g_act_hourly_view = lv_obj_create(parent);
    lv_obj_set_size(g_act_hourly_view, 204, 134);
    lv_obj_align(g_act_hourly_view, LV_ALIGN_CENTER, 0, 8);
    lv_obj_set_style_bg_color(g_act_hourly_view, lv_color_hex(0x141824), 0);
    lv_obj_set_style_bg_opa(g_act_hourly_view, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_act_hourly_view, lv_color_hex(0x2C3550), 0);
    lv_obj_set_style_border_width(g_act_hourly_view, 1, 0);
    lv_obj_set_style_radius(g_act_hourly_view, 10, 0);
    lv_obj_clear_flag(g_act_hourly_view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_act_hourly_view, LV_OBJ_FLAG_HIDDEN); /* Initially hidden */

    g_hourly_stat_lbl = lv_label_create(g_act_hourly_view);
    lv_obj_set_style_text_font(g_hourly_stat_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hourly_stat_lbl, lv_color_hex(0xFFD54F), 0);
    lv_label_set_text(g_hourly_stat_lbl, "Hourly Steps (Today)");
    lv_obj_align(g_hourly_stat_lbl, LV_ALIGN_TOP_MID, 0, 4);

    /* 24-Hour Bar Graph Canvas Container (172 x 58 px) */
    lv_obj_t *chart_card = lv_obj_create(g_act_hourly_view);
    lv_obj_set_size(chart_card, 174, 60);
    lv_obj_align(chart_card, LV_ALIGN_TOP_MID, 0, 24);
    lv_obj_set_style_bg_color(chart_card, lv_color_hex(0x10131D), 0);
    lv_obj_set_style_border_color(chart_card, lv_color_hex(0x23293D), 0);
    lv_obj_set_style_border_width(chart_card, 1, 0);
    lv_obj_set_style_radius(chart_card, 4, 0);
    lv_obj_set_style_pad_all(chart_card, 2, 0);
    lv_obj_clear_flag(chart_card, LV_OBJ_FLAG_SCROLLABLE);

    /* 24 Individual Hourly Vertical Bars (5px wide + 2px gap = 166px total) */
    for (int i = 0; i < 24; i++) {
        g_hourly_bars[i] = lv_obj_create(chart_card);
        lv_obj_set_size(g_hourly_bars[i], 5, 4);
        lv_obj_set_pos(g_hourly_bars[i], i * 7, 50);
        lv_obj_set_style_bg_color(g_hourly_bars[i], lv_color_hex(0x282D3E), 0);
        lv_obj_set_style_border_width(g_hourly_bars[i], 0, 0);
        lv_obj_set_style_radius(g_hourly_bars[i], 1, 0);
        lv_obj_clear_flag(g_hourly_bars[i], LV_OBJ_FLAG_SCROLLABLE);
    }

    /* Hour Axis Labels (0h, 6h, 12h, 18h, 23h) */
    lv_obj_t *lbl_0h = lv_label_create(g_act_hourly_view);
    lv_obj_set_style_text_font(lbl_0h, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_0h, lv_color_hex(0x78849E), 0);
    lv_label_set_text(lbl_0h, "0h");
    lv_obj_align(lbl_0h, LV_ALIGN_BOTTOM_LEFT, 16, -6);

    lv_obj_t *lbl_6h = lv_label_create(g_act_hourly_view);
    lv_obj_set_style_text_font(lbl_6h, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_6h, lv_color_hex(0x78849E), 0);
    lv_label_set_text(lbl_6h, "6h");
    lv_obj_align(lbl_6h, LV_ALIGN_BOTTOM_LEFT, 56, -6);

    lv_obj_t *lbl_12h = lv_label_create(g_act_hourly_view);
    lv_obj_set_style_text_font(lbl_12h, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_12h, lv_color_hex(0x78849E), 0);
    lv_label_set_text(lbl_12h, "12h");
    lv_obj_align(lbl_12h, LV_ALIGN_BOTTOM_MID, 0, -6);

    lv_obj_t *lbl_18h = lv_label_create(g_act_hourly_view);
    lv_obj_set_style_text_font(lbl_18h, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_18h, lv_color_hex(0x78849E), 0);
    lv_label_set_text(lbl_18h, "18h");
    lv_obj_align(lbl_18h, LV_ALIGN_BOTTOM_RIGHT, -56, -6);

    lv_obj_t *lbl_23h = lv_label_create(g_act_hourly_view);
    lv_obj_set_style_text_font(lbl_23h, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_23h, lv_color_hex(0x78849E), 0);
    lv_label_set_text(lbl_23h, "23h");
    lv_obj_align(lbl_23h, LV_ALIGN_BOTTOM_RIGHT, -16, -6);

    /* Clickable Return Button in Bottom Chord */
    lv_obj_t *back_btn = lv_btn_create(parent);
    lv_obj_set_size(back_btn, 136, 28);
    lv_obj_align(back_btn, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_set_style_bg_color(back_btn, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(back_btn, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(back_btn, 1, 0);
    lv_obj_set_style_radius(back_btn, 14, 0);
    lv_obj_add_event_cb(back_btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(back_lbl, "v Return to Clock v");
    lv_obj_center(back_lbl);
}

void ui_refresh_activity(void) {
    watch_state_t s;
    ws_get(&s);

    uint32_t steps = s.steps;
    uint32_t goal = s.step_goal > 0 ? s.step_goal : 10000;

    /* Update Summary View */
    if (g_act_steps_lbl) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%u", steps);
        lv_label_set_text(g_act_steps_lbl, buf);
    }
    if (g_act_pct_lbl) {
        uint32_t pct = (steps * 100) / goal;
        char buf[32];
        snprintf(buf, sizeof(buf), "%u%% of Daily Goal", pct);
        lv_label_set_text(g_act_pct_lbl, buf);
    }
    if (g_act_bar) {
        lv_bar_set_range(g_act_bar, 0, goal);
        lv_bar_set_value(g_act_bar, steps > goal ? goal : steps, LV_ANIM_OFF);
    }
    if (g_act_dist_lbl) {
        float km = (steps * 0.75f) / 1000.0f;
        char buf[24];
        snprintf(buf, sizeof(buf), "%.2f km", (double)km);
        lv_label_set_text(g_act_dist_lbl, buf);
    }
    if (g_act_cal_lbl) {
        uint32_t kcal = (uint32_t)(steps * 0.04f);
        char buf[24];
        snprintf(buf, sizeof(buf), "%u kcal", kcal);
        lv_label_set_text(g_act_cal_lbl, buf);
    }
    if (g_act_goal_lbl) {
        char buf[24];
        snprintf(buf, sizeof(buf), "Goal: %u", goal);
        lv_label_set_text(g_act_goal_lbl, buf);
    }

    /* Update Hourly View */
    uint16_t hourly[24];
    ws_get_hourly_steps(hourly);
    uint16_t max_hourly = 100;
    for (int i = 0; i < 24; i++) {
        if (hourly[i] > max_hourly) {
            max_hourly = hourly[i];
        }
    }

    uint8_t cur_hour = s.current_hour;
    if (g_hourly_stat_lbl) {
        char buf[40];
        snprintf(buf, sizeof(buf), "Now (%02dh): %u | Peak: %u", cur_hour, hourly[cur_hour % 24], max_hourly);
        lv_label_set_text(g_hourly_stat_lbl, buf);
    }

    const int max_bar_h = 46;
    for (int i = 0; i < 24; i++) {
        if (!g_hourly_bars[i]) continue;
        int h = 3;
        if (max_hourly > 0 && hourly[i] > 0) {
            h = 3 + (hourly[i] * (max_bar_h - 3)) / max_hourly;
            if (h > max_bar_h) h = max_bar_h;
        }
        lv_obj_set_size(g_hourly_bars[i], 5, h);
        lv_obj_set_pos(g_hourly_bars[i], i * 7, max_bar_h - h + 6);

        if (i == cur_hour) {
            lv_obj_set_style_bg_color(g_hourly_bars[i], lv_color_hex(0xFFD54F), 0);
        } else if (hourly[i] > 0) {
            lv_obj_set_style_bg_color(g_hourly_bars[i], lv_color_hex(0x00E5FF), 0);
        } else {
            lv_obj_set_style_bg_color(g_hourly_bars[i], lv_color_hex(0x282D3E), 0);
        }
    }
}

/* ============================================================================== */
/* LEFT DRAWER: Settings Panel (Brightness, Timeout, Format, Wrist Wake, Status)  */
/* ============================================================================== */
static void settings_timeout_cb(lv_event_t *e) {
    uintptr_t idx = (uintptr_t)lv_event_get_user_data(e);
    if (idx < 4) {
        ws_set_sleep_timeout_sec(timeout_vals[idx]);
        ui_refresh_settings();
    }
}

static void settings_bright_cb(lv_event_t *e) {
    uintptr_t idx = (uintptr_t)lv_event_get_user_data(e);
    if (idx < 4) {
        ws_set_brightness_pct(bright_vals[idx]);
        ui_refresh_settings();
    }
}

static void settings_format_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    bool is_12h = ws_get_time_format_12h();
    ws_set_time_format_12h(!is_12h);
    ui_refresh_settings();
}

static void settings_wrist_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    bool en = ws_get_wrist_wake_en();
    ws_set_wrist_wake_en(!en);
    ui_refresh_settings();
}

static void build_settings_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x00FF88), 0);
    lv_label_set_text(title, "SETTINGS");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 16);

    /* Solid Settings Card */
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 206, 136);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, 6);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x141824), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x2C3550), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 10, 0);
    lv_obj_set_style_pad_all(card, 4, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    /* --- Row 1: Timeout Control --- */
    lv_obj_t *lbl_to = lv_label_create(card);
    lv_obj_set_style_text_font(lbl_to, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_to, lv_color_hex(0x8892B0), 0);
    lv_label_set_text(lbl_to, "TIMEOUT");
    lv_obj_align(lbl_to, LV_ALIGN_TOP_LEFT, 4, 2);

    static const char *const to_labels[4] = {"15s", "30s", "60s", "Never"};
    for (int i = 0; i < 4; i++) {
        g_btn_timeout[i] = lv_btn_create(card);
        lv_obj_set_size(g_btn_timeout[i], 42, 20);
        lv_obj_set_pos(g_btn_timeout[i], 4 + i * 48, 16);
        lv_obj_set_style_bg_color(g_btn_timeout[i], lv_color_hex(0x1F2438), 0);
        lv_obj_set_style_border_width(g_btn_timeout[i], 0, 0);
        lv_obj_set_style_radius(g_btn_timeout[i], 4, 0);
        lv_obj_set_style_pad_all(g_btn_timeout[i], 0, 0);
        lv_obj_add_event_cb(g_btn_timeout[i], settings_timeout_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *l = lv_label_create(g_btn_timeout[i]);
        lv_label_set_text(l, to_labels[i]);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(l, lv_color_white(), 0);
        lv_obj_center(l);
    }

    /* --- Row 2: Brightness Control --- */
    lv_obj_t *lbl_br = lv_label_create(card);
    lv_obj_set_style_text_font(lbl_br, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_br, lv_color_hex(0x8892B0), 0);
    lv_label_set_text(lbl_br, "BRIGHTNESS");
    lv_obj_align(lbl_br, LV_ALIGN_TOP_LEFT, 4, 38);

    static const char *const br_labels[4] = {"25%", "50%", "75%", "100%"};
    for (int i = 0; i < 4; i++) {
        g_btn_bright[i] = lv_btn_create(card);
        lv_obj_set_size(g_btn_bright[i], 42, 20);
        lv_obj_set_pos(g_btn_bright[i], 4 + i * 48, 52);
        lv_obj_set_style_bg_color(g_btn_bright[i], lv_color_hex(0x1F2438), 0);
        lv_obj_set_style_border_width(g_btn_bright[i], 0, 0);
        lv_obj_set_style_radius(g_btn_bright[i], 4, 0);
        lv_obj_set_style_pad_all(g_btn_bright[i], 0, 0);
        lv_obj_add_event_cb(g_btn_bright[i], settings_bright_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *l = lv_label_create(g_btn_bright[i]);
        lv_label_set_text(l, br_labels[i]);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(l, lv_color_white(), 0);
        lv_obj_center(l);
    }

    /* --- Row 3: Format & Wrist Wake Toggles --- */
    lv_obj_t *btn_fmt = lv_btn_create(card);
    lv_obj_set_size(btn_fmt, 92, 22);
    lv_obj_set_pos(btn_fmt, 4, 76);
    lv_obj_set_style_bg_color(btn_fmt, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(btn_fmt, lv_color_hex(0x2C3550), 0);
    lv_obj_set_style_border_width(btn_fmt, 1, 0);
    lv_obj_set_style_radius(btn_fmt, 4, 0);
    lv_obj_add_event_cb(btn_fmt, settings_format_cb, LV_EVENT_CLICKED, NULL);

    g_lbl_format = lv_label_create(btn_fmt);
    lv_label_set_text(g_lbl_format, "Clock: 12H");
    lv_obj_set_style_text_font(g_lbl_format, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_lbl_format, lv_color_hex(0x00FF88), 0);
    lv_obj_center(g_lbl_format);

    lv_obj_t *btn_wri = lv_btn_create(card);
    lv_obj_set_size(btn_wri, 94, 22);
    lv_obj_set_pos(btn_wri, 100, 76);
    lv_obj_set_style_bg_color(btn_wri, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(btn_wri, lv_color_hex(0x2C3550), 0);
    lv_obj_set_style_border_width(btn_wri, 1, 0);
    lv_obj_set_style_radius(btn_wri, 4, 0);
    lv_obj_add_event_cb(btn_wri, settings_wrist_cb, LV_EVENT_CLICKED, NULL);

    g_lbl_wrist = lv_label_create(btn_wri);
    lv_label_set_text(g_lbl_wrist, "Wake: ON");
    lv_obj_set_style_text_font(g_lbl_wrist, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_lbl_wrist, lv_color_hex(0x00FF88), 0);
    lv_obj_center(g_lbl_wrist);

    /* --- Row 4: Status Metrics Label --- */
    g_lbl_settings_info = lv_label_create(card);
    lv_obj_set_style_text_font(g_lbl_settings_info, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_lbl_settings_info, lv_color_hex(0xFFD54F), 0);
    lv_label_set_text(g_lbl_settings_info, "Bat: -- | BLE: Adv");
    lv_obj_align(g_lbl_settings_info, LV_ALIGN_BOTTOM_MID, 0, -2);

    /* Return Button */
    lv_obj_t *back_btn = lv_btn_create(parent);
    lv_obj_set_size(back_btn, 136, 28);
    lv_obj_align(back_btn, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_set_style_bg_color(back_btn, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(back_btn, lv_color_hex(0x00FF88), 0);
    lv_obj_set_style_border_width(back_btn, 1, 0);
    lv_obj_set_style_radius(back_btn, 14, 0);
    lv_obj_add_event_cb(back_btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(0x00FF88), 0);
    lv_label_set_text(back_lbl, "> Return to Clock >");
    lv_obj_center(back_lbl);
}

void ui_refresh_settings(void) {
    uint32_t cur_timeout = ws_get_sleep_timeout_sec();
    for (int i = 0; i < 4; i++) {
        if (!g_btn_timeout[i]) continue;
        lv_obj_t *lbl = lv_obj_get_child(g_btn_timeout[i], 0);
        if (cur_timeout == timeout_vals[i]) {
            lv_obj_set_style_bg_color(g_btn_timeout[i], lv_color_hex(0x00E5FF), 0);
            if (lbl) lv_obj_set_style_text_color(lbl, lv_color_black(), 0);
        } else {
            lv_obj_set_style_bg_color(g_btn_timeout[i], lv_color_hex(0x1F2438), 0);
            if (lbl) lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
        }
    }

    uint8_t cur_bright = ws_get_brightness_pct();
    for (int i = 0; i < 4; i++) {
        if (!g_btn_bright[i]) continue;
        lv_obj_t *lbl = lv_obj_get_child(g_btn_bright[i], 0);
        if (cur_bright == bright_vals[i]) {
            lv_obj_set_style_bg_color(g_btn_bright[i], lv_color_hex(0x00FF88), 0);
            if (lbl) lv_obj_set_style_text_color(lbl, lv_color_black(), 0);
        } else {
            lv_obj_set_style_bg_color(g_btn_bright[i], lv_color_hex(0x1F2438), 0);
            if (lbl) lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
        }
    }

    if (g_lbl_format) {
        bool is_12h = ws_get_time_format_12h();
        lv_label_set_text(g_lbl_format, is_12h ? "Clock: 12H" : "Clock: 24H");
    }

    if (g_lbl_wrist) {
        bool en = ws_get_wrist_wake_en();
        lv_label_set_text(g_lbl_wrist, en ? "Wake: ON" : "Wake: OFF");
    }

    if (g_lbl_settings_info) {
        watch_state_t s;
        ws_get(&s);
        char buf[48];
        snprintf(buf, sizeof(buf), "Bat: %umV (%u%%) | %s", s.batt_mv, s.batt_pct, s.ble_connected ? "NUS Synced" : "BLE Adv");
        lv_label_set_text(g_lbl_settings_info, buf);
    }
}

/* ============================================================================== */
/* RIGHT DRAWER: Quick Controls & Hardware Diagnostics                             */
/* ============================================================================== */
static void build_controls_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(title, "QUICK CONTROLS");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 16);

    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 206, 134);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, 6);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x141824), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x2C3550), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 10, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    g_settings_ble_lbl = lv_label_create(card);
    lv_obj_set_style_text_font(g_settings_ble_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_settings_ble_lbl, lv_color_hex(0x00FF88), 0);
    lv_label_set_text(g_settings_ble_lbl, "BLE: Advertising");
    lv_obj_align(g_settings_ble_lbl, LV_ALIGN_TOP_LEFT, 4, 4);

    g_settings_bat_lbl = lv_label_create(card);
    lv_obj_set_style_text_font(g_settings_bat_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_settings_bat_lbl, lv_color_white(), 0);
    lv_label_set_text(g_settings_bat_lbl, "Battery: --");
    lv_obj_align(g_settings_bat_lbl, LV_ALIGN_TOP_LEFT, 4, 24);

    lv_obj_t *info2 = lv_label_create(card);
    lv_obj_set_style_text_font(info2, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(info2, lv_color_hex(0x8892B0), 0);
    lv_label_set_text(info2,
        "RTC: PCF8563 (Active)\n"
        "Touch: CST816S (Active)\n"
        "IMU: LSM6DS3TR-C (Active)\n"
        "SoC: nRF52840 (64MHz)");
    lv_obj_align(info2, LV_ALIGN_TOP_LEFT, 4, 44);

    /* Clickable return button in bottom chord */
    lv_obj_t *back_btn = lv_btn_create(parent);
    lv_obj_set_size(back_btn, 136, 28);
    lv_obj_align(back_btn, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_set_style_bg_color(back_btn, lv_color_hex(0x1F2438), 0);
    lv_obj_set_style_border_color(back_btn, lv_color_hex(0xFFB300), 0);
    lv_obj_set_style_border_width(back_btn, 1, 0);
    lv_obj_set_style_radius(back_btn, 14, 0);
    lv_obj_add_event_cb(back_btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(back_lbl, "< Return to Clock <");
    lv_obj_center(back_lbl);
}

/* ============================================================================== */
/* UI Initialization                                                              */
/* ============================================================================== */
void ui_init(void) {
    LOG_INF("Initializing XiaoWatch Authentic Pilot Face & 5-Tile Drawer System...");

    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), 0);
    lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, 0);
    lv_obj_clear_flag(lv_scr_act(), LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(lv_scr_act(), LV_SCROLLBAR_MODE_OFF);

    /* Hardware touch interrupt pin init (P1.12 / D7 input with pull-up + falling-edge wake ISR) */
    if (touch_int.port && device_is_ready(touch_int.port)) {
        gpio_pin_configure(touch_int.port, touch_int.pin, GPIO_INPUT | GPIO_PULL_UP);
        gpio_init_callback(&touch_int_cb_data, touch_int_isr, BIT(touch_int.pin));
        gpio_add_callback(touch_int.port, &touch_int_cb_data);
        gpio_pin_interrupt_configure(touch_int.port, touch_int.pin, GPIO_INT_EDGE_FALLING);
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

    lv_obj_set_scrollbar_mode(tv, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_style(tv, &style_no_sb, LV_PART_SCROLLBAR);
    lv_obj_add_style(tv, &style_no_sb, LV_PART_SCROLLBAR | LV_STATE_SCROLLED);

    lv_obj_set_scroll_snap_x(tv, LV_SCROLL_SNAP_CENTER);
    lv_obj_set_scroll_snap_y(tv, LV_SCROLL_SNAP_CENTER);
    lv_obj_set_scroll_dir(tv, LV_DIR_NONE);

    /* Cross Tile Grid:
     * Center: Pilot Clock Face (1,1)
     * Top:    Notifications Drawer (1,0)
     * Bottom: Activity & Health (1,2)
     * Left:   Settings & System Info (0,1)
     * Right:  Quick Controls (2,1)
     */
    tile_left   = lv_tileview_add_tile(tv, 0, 1, LV_DIR_RIGHT);
    tile_top    = lv_tileview_add_tile(tv, 1, 0, LV_DIR_BOTTOM);
    tile_center = lv_tileview_add_tile(tv, 1, 1, LV_DIR_ALL);
    tile_bottom = lv_tileview_add_tile(tv, 1, 2, LV_DIR_TOP);
    tile_right  = lv_tileview_add_tile(tv, 2, 1, LV_DIR_LEFT);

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

    /* Refresh all drawer states */
    ui_refresh_notifications();
    ui_refresh_activity();
    ui_refresh_settings();

    /* Register direct hardware LVGL pointer indev driver */
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = my_touchpad_read;
    lv_indev_drv_register(&indev_drv);

    LOG_INF("Authentic Pilot Face UI & Drawer Navigation initialized successfully");
}

/* ============================================================================== */
/* UI Dynamic Complication Updates                                                */
/* ============================================================================== */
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

        /* Update Digital Clock (Respecting 12h / 24h Setting) */
        if (g_digital_clock && g_digital_colon && g_digital_minutes) {
            char buf_h[8];
            char buf_m[8];
            bool is_12h = ws_get_time_format_12h();
            if (is_12h) {
                int h12 = (hour % 12) ? (hour % 12) : 12;
                snprintf(buf_h, sizeof(buf_h), "%d", h12);
            } else {
                snprintf(buf_h, sizeof(buf_h), "%02d", hour);
            }
            snprintf(buf_m, sizeof(buf_m), "%02d", min);
            lv_label_set_text(g_digital_clock, buf_h);
            lv_label_set_text(g_digital_minutes, buf_m);
            lv_obj_align_to(g_digital_clock, g_digital_colon, LV_ALIGN_OUT_LEFT_MID, 0, 0);
            lv_obj_align_to(g_digital_minutes, g_digital_colon, LV_ALIGN_OUT_RIGHT_MID, 0, 0);
        }

        /* Refresh activity hourly bars on minute roll */
        ui_refresh_activity();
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

    lv_color_t outline_color = charging ? lv_color_hex(0x00FFFF) : lv_color_white();
    lv_obj_set_style_border_color(g_bat_outline, outline_color, 0);
    if (g_bat_nub) {
        lv_obj_set_style_bg_color(g_bat_nub, outline_color, 0);
    }

    lv_color_t bar_color;
    if (charging) {
        bar_color = lv_color_hex(0x00FF00);
    } else if (pct > 80) {
        bar_color = lv_color_hex(0x00FF00);
    } else if (pct < 20) {
        bar_color = lv_color_hex(0xFF1744);
    } else {
        bar_color = lv_color_white();
    }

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

    ui_refresh_settings();
}

void ui_update_steps(uint32_t steps, uint32_t goal) {
    if (g_label_steps) {
        char buf[32];
        snprintf(buf, sizeof(buf), "Steps: %u", steps);
        lv_label_set_text(g_label_steps, buf);
    }
    ui_refresh_activity();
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
    ui_refresh_settings();
}

static void notif_dismiss_cb(lv_event_t *e) {
    if (notif_modal) {
        lv_obj_del(notif_modal);
        notif_modal = NULL;
    }
}

void ui_show_notification(const char *sender, const char *title, const char *body) {
    /* Update persistent drawer state */
    ui_refresh_notifications();

    /* Show modal popup card on top layer */
    if (notif_modal) {
        lv_obj_del(notif_modal);
        notif_modal = NULL;
    }

    notif_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(notif_modal, 210, 140);
    lv_obj_align(notif_modal, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(notif_modal, lv_color_hex(0x141824), 0);
    lv_obj_set_style_bg_opa(notif_modal, LV_OPA_COVER, 0);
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
    lv_obj_set_style_text_color(lbl_tap, lv_color_hex(0x8892B0), 0);
    lv_obj_set_style_text_font(lbl_tap, &lv_font_montserrat_12, 0);
    lv_label_set_text(lbl_tap, "Tap card to dismiss");
    lv_obj_align(lbl_tap, LV_ALIGN_BOTTOM_MID, 0, -2);
}

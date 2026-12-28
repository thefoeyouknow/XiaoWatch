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
#include <nrfx.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "ui.h"
#include "watch_faces.h"
#include "watch_state.h"
#include "ble/ble_nus.h"
#include "ble/gadgetbridge.h"
#include "periph/slot_mode.h"
#include "periph/usonic.h"
#include "periph/power_track.h"
#include "periph/alarms.h"
#include "periph/sd_media.h"
#include "sensors/battery.h"
#include "sensors/imu.h"
#include "sensors/max30102.h"

extern const lv_font_t font_din_58;

LOG_MODULE_REGISTER(ui, LOG_LEVEL_INF);

/* Direct Hardware CST816S specs from Devicetree */
static const struct i2c_dt_spec touch_i2c = I2C_DT_SPEC_GET(DT_NODELABEL(cst816s));
static const struct gpio_dt_spec touch_int = GPIO_DT_SPEC_GET(DT_NODELABEL(cst816s), irq_gpios);
static struct gpio_callback touch_int_cb_data;

static atomic_t g_touch_wake_pending = ATOMIC_INIT(0);
static atomic_t g_touch_had_pts = ATOMIC_INIT(0);
static bool g_touch_stuck_lockout = false;
static int64_t g_touch_released_since_ms = 0;

static void touch_int_isr(const struct device *dev, struct gpio_callback *cb, uint32_t pins) {
    ARG_UNUSED(dev);
    ARG_UNUSED(cb);
    ARG_UNUSED(pins);
    /* One-shot LEVEL wake IRQ: disarm immediately so a held LOW pin cannot re-enter or latch PORT DETECT */
    gpio_pin_interrupt_configure(touch_int.port, touch_int.pin, GPIO_INT_DISABLE);
    atomic_set(&g_touch_wake_pending, 1);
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

/* --- Notification Tile Widgets (Round Frameless Layout) --- */
static lv_obj_t *g_notif_badge_pill = NULL;
static lv_obj_t *g_notif_dot_accent = NULL;
static lv_obj_t *g_notif_sender_lbl = NULL;
static lv_obj_t *g_notif_page_lbl = NULL;
static lv_obj_t *g_notif_page_dots[6] = {NULL};
static lv_obj_t *g_notif_title_lbl = NULL;
static lv_obj_t *g_notif_body_lbl = NULL;
static lv_obj_t *g_notif_btn_prev = NULL;
static lv_obj_t *g_notif_btn_next = NULL;
static lv_obj_t *g_notif_btn_dismiss = NULL;
static lv_obj_t *g_notif_btn_clear_all = NULL;
static lv_obj_t *g_notif_badge_dot = NULL;
static uint8_t g_notif_cur_idx = 0;

/* Shared Commercial UI Styles (Capsule Troughs & Tactile Press States) */
static lv_style_t style_trough;
static lv_style_t style_btn_base;
static lv_style_t style_btn_pressed;

static lv_color_t g_drawer_grad[240];

static void init_ui_styles(void) {
    /* Precompute 240-row drawer vertical depth gradient (#111C33 -> #04070F) */
    for (int y = 0; y < 240; y++) {
        uint8_t r = (uint8_t)(0x11 + (((0x04 - 0x11) * y) / 239));
        uint8_t g = (uint8_t)(0x1C + (((0x07 - 0x1C) * y) / 239));
        uint8_t b = (uint8_t)(0x33 + (((0x0F - 0x33) * y) / 239));
        g_drawer_grad[y] = lv_color_make(r, g, b);
    }

    /* Dark recessed capsule trough for segmented pill selectors */
    lv_style_init(&style_trough);
    lv_style_set_bg_color(&style_trough, lv_color_hex(0x0E1626));
    lv_style_set_bg_opa(&style_trough, LV_OPA_COVER);
    lv_style_set_border_color(&style_trough, lv_color_hex(0x223250));
    lv_style_set_border_width(&style_trough, 1);
    lv_style_set_radius(&style_trough, LV_RADIUS_CIRCLE);
    lv_style_set_pad_all(&style_trough, 0);

    lv_style_init(&style_btn_base);
    lv_style_set_bg_color(&style_btn_base, lv_color_hex(0x222F4A));
    lv_style_set_bg_grad_color(&style_btn_base, lv_color_hex(0x161F33));
    lv_style_set_bg_grad_dir(&style_btn_base, LV_GRAD_DIR_VER);
    lv_style_set_bg_opa(&style_btn_base, LV_OPA_COVER);
    lv_style_set_shadow_width(&style_btn_base, 0);

    lv_style_init(&style_btn_pressed);
    lv_style_set_bg_color(&style_btn_pressed, lv_color_hex(0x121A2C));
    lv_style_set_bg_grad_color(&style_btn_pressed, lv_color_hex(0x0D1422));
    lv_style_set_bg_grad_dir(&style_btn_pressed, LV_GRAD_DIR_VER);
    lv_style_set_border_color(&style_btn_pressed, lv_color_hex(0x78A9FF));
    lv_style_set_border_width(&style_btn_pressed, 1);
    lv_style_set_translate_y(&style_btn_pressed, 1);
}

static void apply_btn_polish(lv_obj_t *btn) {
    lv_obj_add_style(btn, &style_btn_base, 0);
    lv_obj_add_style(btn, &style_btn_pressed, LV_STATE_PRESSED);
}

/* Segmented capsule item inside a dark trough: transparent when inactive, glowing capsule when active */
static void set_seg_active(lv_obj_t *btn, bool active, uint32_t top_hex, uint32_t bot_hex) {
    if (!btn) return;
    lv_obj_t *lbl = lv_obj_get_child(btn, 0);
    if (active) {
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(top_hex), 0);
        lv_obj_set_style_bg_grad_color(btn, lv_color_hex(bot_hex ? bot_hex : top_hex), 0);
        lv_obj_set_style_bg_grad_dir(btn, LV_GRAD_DIR_VER, 0);
        if (lbl) lv_obj_set_style_text_color(lbl, lv_color_hex(0x050810), 0);
    } else {
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_grad_dir(btn, LV_GRAD_DIR_NONE, 0);
        if (lbl) lv_obj_set_style_text_color(lbl, lv_color_hex(0xB7C4DC), 0);
    }
}

typedef struct {
    lv_color_t accent;
    uint16_t start_deg;
    uint16_t end_deg;
} drawer_rim_cfg_t;

static void drawer_cover_cb(lv_event_t *e) {
    lv_event_set_cover_res(e, LV_COVER_RES_COVER);
}

/* Fast direct 1px midpoint circle plotter for subtle concentric inner bezel hairline (<0.05 ms) */
static inline void plot_px_clip(lv_color_t *buf, lv_coord_t stride,
                                int16_t bx, int16_t by,
                                const lv_area_t *clip,
                                int16_t x, int16_t y, lv_color_t col) {
    if (x >= clip->x1 && x <= clip->x2 && y >= clip->y1 && y <= clip->y2) {
        buf[(int32_t)(y - by) * stride + (x - bx)] = col;
    }
}

static void draw_circle_1px(lv_draw_ctx_t *draw_ctx, int16_t cx, int16_t cy,
                            int16_t r, lv_color_t col) {
    const lv_area_t *clip = draw_ctx->clip_area;
    lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
    lv_color_t *buf = (lv_color_t *)draw_ctx->buf;
    int16_t bx = draw_ctx->buf_area->x1;
    int16_t by = draw_ctx->buf_area->y1;

    int16_t x = r, y = 0, err = 1 - r;
    while (x >= y) {
        plot_px_clip(buf, stride, bx, by, clip, cx + x, cy + y, col);
        plot_px_clip(buf, stride, bx, by, clip, cx + y, cy + x, col);
        plot_px_clip(buf, stride, bx, by, clip, cx - y, cy + x, col);
        plot_px_clip(buf, stride, bx, by, clip, cx - x, cy + y, col);
        plot_px_clip(buf, stride, bx, by, clip, cx - x, cy - y, col);
        plot_px_clip(buf, stride, bx, by, clip, cx - y, cy - x, col);
        plot_px_clip(buf, stride, bx, by, clip, cx + y, cy - x, col);
        plot_px_clip(buf, stride, bx, by, clip, cx + x, cy - y, col);
        y++;
        if (err < 0) {
            err += (int16_t)(2 * y + 1);
        } else {
            x--;
            err += (int16_t)(2 * (y - x + 1));
        }
    }
}

static void drawer_rim_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    const drawer_rim_cfg_t *cfg = (const drawer_rim_cfg_t *)lv_event_get_user_data(e);
    if (!obj || !draw_ctx || !cfg || !draw_ctx->buf || !draw_ctx->clip_area) return;

    /* Zero-cost 32-bit vertical depth gradient backdrop (#111C33 -> #04070F) */
    const lv_area_t *clip = draw_ctx->clip_area;
    int16_t x1 = clip->x1, x2 = clip->x2;
    int16_t y1 = clip->y1, y2 = clip->y2;
    if (x1 <= x2 && y1 <= y2) {
        lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
        lv_color_t *buf = (lv_color_t *)draw_ctx->buf;
        int16_t bx = draw_ctx->buf_area->x1;
        int16_t by = draw_ctx->buf_area->y1;
        int16_t oy = obj->coords.y1;
        int16_t w = (int16_t)(x2 - x1 + 1);
        for (int16_t y = y1; y <= y2; y++) {
            int16_t ly = (int16_t)(y - oy);
            if (ly < 0) ly = 0;
            else if (ly > 239) ly = 239;
            lv_color_t col = g_drawer_grad[ly];
            lv_color_t *row = buf + (int32_t)(y - by) * stride + (x1 - bx);
            int16_t i = 0;
            if (((uintptr_t)row & 3U) == 0U && w >= 2) {
                uint32_t pair = (uint32_t)col.full | ((uint32_t)col.full << 16);
                uint32_t *r32 = (uint32_t *)row;
                int16_t n32 = w >> 1;
                for (int16_t k = 0; k < n32; k++) r32[k] = pair;
                i = (int16_t)(n32 << 1);
            }
            for (; i < w; i++) row[i] = col;
        }
    }

    lv_point_t c = { (lv_coord_t)(obj->coords.x1 + 120), (lv_coord_t)(obj->coords.y1 + 120) };

    /* Subtle concentric 1px inner bezel hairline around the entire circular display */
    draw_circle_1px(draw_ctx, (int16_t)c.x, (int16_t)c.y, 117, lv_color_hex(0x1E2C46));

    /* Skip 3 of 4 VDB strips that don't intersect this drawer's 44-deg rim arc */
    if (cfg->start_deg == 248 && clip->y1 > c.y - 96) return;      /* Top rim only */
    if (cfg->start_deg ==  68 && clip->y2 < c.y + 96) return;      /* Bottom rim only */
    if ((cfg->start_deg == 158 || cfg->start_deg == 338) &&
        (clip->y2 < c.y - 52 || clip->y1 > c.y + 52)) return;      /* Side rim band only */

    /* Colored spatial orientation arc along the circular rim */
    lv_draw_arc_dsc_t adsc;
    lv_draw_arc_dsc_init(&adsc);
    adsc.opa = LV_OPA_COVER;
    adsc.width = 3;
    adsc.rounded = 1;
    adsc.color = cfg->accent;
    lv_draw_arc(draw_ctx, &adsc, &c, 118, cfg->start_deg, cfg->end_deg);
}

/* Spatial rim halo: dir_idx 0=Top(N), 1=Bottom(S), 2=Left(W), 3=Right(E) */
static void add_drawer_rim(lv_obj_t *parent, uint8_t dir_idx) {
    static const drawer_rim_cfg_t cfgs[4] = {
        { .accent = { .full = 0 }, .start_deg = 248, .end_deg = 292 }, /* Top: Cyan */
        { .accent = { .full = 0 }, .start_deg =  68, .end_deg = 112 }, /* Bottom: Emerald */
        { .accent = { .full = 0 }, .start_deg = 158, .end_deg = 202 }, /* Left: Mint */
        { .accent = { .full = 0 }, .start_deg = 338, .end_deg =  22 }, /* Right: Amber */
    };
    static drawer_rim_cfg_t live_cfgs[4];
    static bool cfgs_init = false;
    if (!cfgs_init) {
        for (int i = 0; i < 4; i++) live_cfgs[i] = cfgs[i];
        live_cfgs[0].accent = lv_color_hex(0x00E5FF);
        live_cfgs[1].accent = lv_color_hex(0x00E676);
        live_cfgs[2].accent = lv_color_hex(0x00FF88);
        live_cfgs[3].accent = lv_color_hex(0xFFB300);
        cfgs_init = true;
    }
    if (dir_idx >= 4) return;

    lv_obj_t *rim = lv_obj_create(parent);
    lv_obj_set_size(rim, 240, 240);
    lv_obj_center(rim);
    lv_obj_set_style_bg_opa(rim, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(rim, 0, 0);
    lv_obj_set_style_border_width(rim, 0, 0);
    lv_obj_set_style_pad_all(rim, 0, 0);
    lv_obj_clear_flag(rim, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(rim, drawer_cover_cb, LV_EVENT_COVER_CHECK, NULL);
    lv_obj_add_event_cb(rim, drawer_rim_draw_cb, LV_EVENT_DRAW_MAIN, &live_cfgs[dir_idx]);
}

/* App-colored accent helper for notification stripes */
static lv_color_t notif_accent_for_sender(const char *sender) {
    if (!sender || !sender[0]) return lv_color_hex(0x00E5FF);
    if (strstr(sender, "Team") || strstr(sender, "Slack") || strstr(sender, "Discord")) {
        return lv_color_hex(0x8C7BFF);
    }
    if (strstr(sender, "Mail") || strstr(sender, "Gmail") || strstr(sender, "Outlook")) {
        return lv_color_hex(0xFFB300);
    }
    if (strstr(sender, "Phone") || strstr(sender, "Call") || strstr(sender, "WhatsApp")) {
        return lv_color_hex(0x00E676);
    }
    if (strstr(sender, "Calendar") || strstr(sender, "Alarm")) {
        return lv_color_hex(0xFF6E40);
    }
    return lv_color_hex(0x00E5FF);
}

/* --- Activity Tile Widgets (Round Concentric Ring + 24H + 7D History Bars) --- */
static lv_obj_t *g_act_summary_view = NULL;
static lv_obj_t *g_act_hourly_view = NULL;
static lv_obj_t *g_act_7d_view = NULL;
static lv_obj_t *g_act_seg_today = NULL;
static lv_obj_t *g_act_seg_24h = NULL;
static lv_obj_t *g_act_seg_7d = NULL;
static uint8_t   g_act_view_idx = 0U; /* 0=Today, 1=24H, 2=7D */

static lv_obj_t *g_act_ring = NULL;
static lv_obj_t *g_act_steps_lbl = NULL;
static lv_obj_t *g_act_pct_lbl = NULL;
static lv_obj_t *g_act_dist_lbl = NULL;
static lv_obj_t *g_act_cal_lbl = NULL;
static lv_obj_t *g_act_goal_lbl = NULL;

static lv_obj_t *g_hourly_chart = NULL;
static uint16_t  g_hourly_data[24] = {0};
static uint16_t  g_hourly_max = 100;
static uint8_t   g_hourly_cur = 0;
static lv_obj_t *g_hourly_stat_lbl = NULL;
static lv_obj_t *g_hourly_now_lbl = NULL;

static lv_obj_t *g_7d_chart = NULL;
static lv_obj_t *g_7d_stat_lbl = NULL;
static lv_obj_t *g_7d_pill_lbl = NULL;
static sd_daily_rec_t g_7d_bars[SD_MEDIA_MAX_DAYS];
static uint8_t   g_7d_count = 0U;
static uint32_t  g_7d_max = 10000U;
static uint32_t  g_7d_goal = 10000U;
static int       g_7d_sd_rc = 0;
static int64_t   g_7d_last_load_ms = -60000LL;

/* --- Settings & Power Tracker Tile Widgets --- */
static lv_obj_t *g_set_cfg_view = NULL;
static lv_obj_t *g_set_pwr_view = NULL;
static lv_obj_t *g_set_seg_cfg = NULL;
static lv_obj_t *g_set_seg_pwr = NULL;
static bool g_set_show_power = false;

static lv_obj_t *g_btn_timeout[4] = {NULL};
static lv_obj_t *g_btn_bright[4] = {NULL};
static lv_obj_t *g_btn_wrist = NULL;
static lv_obj_t *g_btn_ble = NULL;
static lv_obj_t *g_lbl_format = NULL;
static lv_obj_t *g_lbl_wrist = NULL;
static lv_obj_t *g_lbl_ble = NULL;
static lv_obj_t *g_lbl_settings_info = NULL;

static lv_obj_t *g_pwr_ring = NULL;
static lv_obj_t *g_pwr_cap_lbl = NULL;
static lv_obj_t *g_pwr_rem_lbl = NULL;
static lv_obj_t *g_pwr_rate_lbl = NULL;
static lv_obj_t *g_pwr_up_lbl = NULL;
static lv_obj_t *g_pwr_spark = NULL;
static power_summary_t g_pwr_snap;

static const uint32_t timeout_vals[4] = {15, 30, 60, 0};
static const uint8_t bright_vals[4] = {25, 50, 75, 100};

/* --- ZeppOS Curved App Launcher (Right Panel) & Lazy-Mounted Single Applet Host --- */
typedef enum {
    APPLET_NONE = 0,
    APPLET_WEATHER,
    APPLET_HR,
    APPLET_SPO2,
    APPLET_ALARMS,
    APPLET_TIMER,
    APPLET_CALENDAR,
    APPLET_MEDIA,
    APPLET_FIND_PHONE,
    APPLET_FACES,
    APPLET_SLOT,
    APPLET_PHOTOS,
    APPLET_NOTES,
} applet_id_t;

#define LAUNCHER_APP_COUNT 12U
#define LAUNCHER_ROW_PITCH 50
#define LAUNCHER_MAX_SCROLL ((int32_t)(LAUNCHER_APP_COUNT - 1U) * LAUNCHER_ROW_PITCH)

static const applet_id_t g_app_ids[LAUNCHER_APP_COUNT] = {
    APPLET_WEATHER,
    APPLET_HR,
    APPLET_SPO2,
    APPLET_ALARMS,
    APPLET_TIMER,
    APPLET_CALENDAR,
    APPLET_MEDIA,
    APPLET_FIND_PHONE,
    APPLET_FACES,
    APPLET_SLOT,
    APPLET_PHOTOS,
    APPLET_NOTES,
};

static lv_obj_t *g_launcher_sb = NULL;
static lv_obj_t *g_app_rows[LAUNCHER_APP_COUNT] = {NULL};
static lv_obj_t *g_app_subs[LAUNCHER_APP_COUNT] = {NULL};
static int32_t   g_launcher_scroll_y = 50; /* Start centered on row 1 (rows 0, 1, 2 visible!) */
static int32_t   g_launcher_drag_start_y = 50;
static int8_t    g_launcher_center_idx = -1;
static bool      g_launcher_anim_active = false;
static bool      g_touch_was_drag = false;
static int16_t   g_touch_max_travel = 0;
static int16_t   g_last_touch_x = 120;
static int16_t   g_last_touch_y = 120;
static int64_t   g_last_touch_seen_ms = 0;

static lv_obj_t *g_applet_screen = NULL;
static applet_id_t g_active_applet = APPLET_NONE;

/* Lazy Applet Widget Handles (zeroed cleanly whenever g_applet_screen is destroyed) */
static bool g_wx_metric = false; /* Imperial default (F / mph); tap temp in Weather to toggle */
static lv_obj_t *g_wx_loc_lbl = NULL;
static lv_obj_t *g_wx_icon_box = NULL;
static lv_obj_t *g_wx_temp_lbl = NULL;
static lv_obj_t *g_wx_unit_lbl = NULL;
static lv_obj_t *g_wx_cond_lbl = NULL;
static lv_obj_t *g_wx_hi_lbl = NULL;
static lv_obj_t *g_wx_lo_lbl = NULL;
static lv_obj_t *g_wx_hum_lbl = NULL;
static lv_obj_t *g_wx_rain_lbl = NULL;
static lv_obj_t *g_wx_wind_lbl = NULL;
static uint16_t  g_wx_icon_code = 800U;

static lv_obj_t *g_med_state_lbl = NULL;
static lv_obj_t *g_med_track_lbl = NULL;
static lv_obj_t *g_med_artist_lbl = NULL;
static lv_obj_t *g_med_play_lbl = NULL;
static lv_obj_t *g_med_vol_arc = NULL;
static lv_obj_t *g_med_vol_lbl = NULL;
static uint8_t   g_med_vol_pct = 70U;

static bool      g_find_ringing = false;
static lv_obj_t *g_fp_btn = NULL;
static lv_obj_t *g_fp_icon_lbl = NULL;
static lv_obj_t *g_fp_lbl = NULL;
static lv_obj_t *g_fp_status_lbl = NULL;

static lv_obj_t *g_btn_faces[WF_COUNT] = {NULL};
static lv_obj_t *g_btn_accents[5] = {NULL};
static lv_obj_t *g_btn_nred[3] = {NULL};
static lv_obj_t *g_lbl_tz_val = NULL;
static lv_obj_t *g_btn_slot_sd = NULL;
static lv_obj_t *g_btn_slot_usonic = NULL;
static lv_obj_t *g_btn_alert_mode[3] = {NULL};
static lv_obj_t *g_lbl_slot_status = NULL;
static lv_obj_t *g_settings_ble_lbl = NULL;
static lv_obj_t *g_settings_bat_lbl = NULL;

/* Lazy Alarm Applet Widget Handles */
static bool      g_alm_editing = false;
static uint8_t   g_alm_edit_idx = 0;
static uint8_t   g_alm_edit_h = 7;
static uint8_t   g_alm_edit_m = 0;
static bool      g_alm_edit_rep = true;
static lv_obj_t *g_alm_time_lbl[ALARM_COUNT] = {NULL};
static lv_obj_t *g_alm_tag_lbl[ALARM_COUNT] = {NULL};
static lv_obj_t *g_alm_sw_btn[ALARM_COUNT] = {NULL};
static lv_obj_t *g_alm_sw_lbl[ALARM_COUNT] = {NULL};
static lv_obj_t *g_alm_ed_h_lbl = NULL;
static lv_obj_t *g_alm_ed_m_lbl = NULL;
static lv_obj_t *g_alm_ed_ampm_lbl = NULL;
static lv_obj_t *g_alm_ed_rep_btn = NULL;
static lv_obj_t *g_alm_ed_rep_lbl = NULL;

/* Lazy SD Photo Album & Pocket Notes Applet State (zero static pixel buffers!) */
static char      g_photo_names[SD_MEDIA_MAX_PHOTOS][13];
static uint8_t   g_photo_count = 0U;
static uint8_t   g_photo_idx = 0U;
static bool      g_photo_showing_img = false;
static bool      g_photo_redraw_req = false;

static uint8_t   g_note_idx = 0U;
static uint8_t   g_note_total = 0U;
static lv_obj_t *g_note_title_lbl = NULL;
static lv_obj_t *g_note_body_lbl = NULL;
static lv_obj_t *g_note_page_lbl = NULL;
static lv_obj_t *g_note_btn_prev = NULL;
static lv_obj_t *g_note_btn_next = NULL;

/* Persistent Stopwatch & Countdown Timer State (survives applet close & sleep) */
static uint8_t     g_tmr_mode = 0U;          /* 0 = Stopwatch, 1 = Countdown Timer */
static bool        g_sw_running = false;
static int64_t     g_sw_start_ms = 0;
static int64_t     g_sw_accum_ms = 0;
static int64_t     g_sw_lap_ms = 0;
static bool        g_cd_running = false;
static int64_t     g_cd_end_ms = 0;
static int64_t     g_cd_rem_ms = 300000LL;   /* Default 5m */
static uint32_t    g_cd_preset_sec = 300U;
static bool        g_cd_ringing = false;
static lv_timer_t *g_tmr_ui_timer = NULL;
static lv_obj_t   *g_tmr_seg_sw = NULL;
static lv_obj_t   *g_tmr_seg_cd = NULL;
static lv_obj_t   *g_tmr_arc = NULL;
static lv_obj_t   *g_tmr_time_lbl = NULL;
static lv_obj_t   *g_tmr_lap_lbl = NULL;
static lv_obj_t   *g_tmr_presets_row = NULL;
static lv_obj_t   *g_tmr_preset_btns[5] = {NULL};
static lv_obj_t   *g_tmr_pri_btn = NULL;
static lv_obj_t   *g_tmr_pri_lbl = NULL;
static lv_obj_t   *g_tmr_sec_btn = NULL;
static lv_obj_t   *g_tmr_sec_lbl = NULL;

/* Lazy Calendar / Agenda Applet State (Outlook 365-style Day / Week / Month) */
static uint8_t     g_cal_view_mode = 0U;      /* 0=Day, 1=Week, 2=Month */
static int16_t     g_cal_sel_y = 2026;
static uint8_t     g_cal_sel_m = 12U;
static uint8_t     g_cal_sel_d = 23U;
static bool        g_cal_date_inited = false;
static lv_obj_t   *g_cal_seg_day = NULL;
static lv_obj_t   *g_cal_seg_wk = NULL;
static lv_obj_t   *g_cal_seg_mo = NULL;
static lv_obj_t   *g_cal_day_view = NULL;
static lv_obj_t   *g_cal_week_view = NULL;
static lv_obj_t   *g_cal_month_view = NULL;
static lv_obj_t   *g_cal_hdr_lbl = NULL;
static lv_obj_t   *g_cal_day_canvas = NULL;
static lv_obj_t   *g_cal_wk_canvas = NULL;
static lv_obj_t   *g_cal_wk_sum_lbl = NULL;
static lv_obj_t   *g_cal_mo_canvas = NULL;
static lv_obj_t   *g_cal_btn_prev = NULL;
static lv_obj_t   *g_cal_btn_next = NULL;

/* Notification, Incoming Call, Alarm Ringing, Timer Done & IMU Wake Calibration Modals */
static lv_obj_t *notif_modal = NULL;
static uint32_t g_notif_modal_id = 0U;
static lv_obj_t *g_chg_modal = NULL;
static lv_obj_t *g_chg_arc = NULL;
static lv_obj_t *g_chg_kicker = NULL;
static lv_obj_t *g_chg_pct_lbl = NULL;
static lv_obj_t *g_chg_mv_lbl = NULL;
static lv_timer_t *g_chg_tmr = NULL;
/* Desk / Nightstand Charging Mode Overlay (below priority modals on lv_layer_top) */
static lv_obj_t *g_desk_modal = NULL;
static lv_obj_t *g_desk_arc = NULL;
static lv_obj_t *g_desk_chg_lbl = NULL;
static lv_obj_t *g_desk_time_lbl = NULL;
static lv_obj_t *g_desk_date_lbl = NULL;
static lv_obj_t *g_desk_alm_pill = NULL;
static lv_obj_t *g_desk_alm_lbl = NULL;
static lv_obj_t *g_desk_hint_lbl = NULL;
static bool      g_desk_dismissed = false;
static int       g_desk_last_min = -1;
static int       g_desk_last_hour = -1;
static int       g_desk_last_day = -1;
static int       g_desk_last_pct = -1;
static int       g_desk_last_mv10 = -1;
static int       g_desk_last_full = -1;
static int       g_desk_last_nred = -1;
static int       g_desk_last_h12 = -1;
static int       g_desk_last_tvalid = -1;
static uint32_t  g_desk_last_alm_gen = 0xFFFFFFFFU;
static lv_obj_t *g_call_modal = NULL;
static lv_obj_t *g_alarm_modal = NULL;
static lv_obj_t *g_timer_modal = NULL;
static lv_obj_t *g_cal_modal = NULL;
static lv_timer_t *g_alarm_pulse_tmr = NULL;
static lv_timer_t *g_timer_pulse_tmr = NULL;
static bool g_alarm_pulse_phase = false;
static bool g_timer_pulse_phase = false;
static void imu_cal_modal_open(void);

/* Forward declarations */
static void notif_page_prev(void);
static void notif_page_next(void);
static void act_step_view(int8_t delta);
static void act_refresh_7d(bool force_sd_reload);
static void ui_refresh_face_buttons(uint8_t active_face);
static void ui_refresh_slot_status(void);
static void ui_refresh_power(void);
static void set_left_subview(bool show_power);
static void cal_set_view(uint8_t mode);
static void ui_refresh_launcher_subs(void);
static void launcher_set_scroll(int32_t y);
static void launcher_snap_to_nearest(int16_t flick_dy);
static void applet_open(applet_id_t id);
static void applet_close(void);
static void return_to_clock_cb(lv_event_t *e);

/* Generous 30x30 circular return chevron (58x58 extended hitbox) tucked cleanly in bottom chord */
static void add_return_chevron(lv_obj_t *parent, uint32_t accent_hex, const char *symbol) {
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 30, 30);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_set_ext_click_area(btn, 14);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x142036), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_70, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_style(btn, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(accent_hex), 0);
    lv_label_set_text(lbl, symbol);
    lv_obj_center(lbl);
}

/* --- Zero-Overhead 2-Tile Direct Compositor (hides all 3-4 inactive tiles!) --- */
static lv_obj_t *g_slide_from = NULL;
static lv_obj_t *g_slide_to = NULL;
static lv_coord_t g_slide_dx = 0, g_slide_dy = 0; /* Neighbor offset relative to g_slide_from (+/-240) */
static lv_coord_t g_slide_x = 0,  g_slide_y = 0;  /* Current offset of g_slide_from */
static lv_coord_t g_anim_sx = 0,  g_anim_sy = 0;
static lv_coord_t g_anim_ex = 0,  g_anim_ey = 0;
static lv_obj_t *g_anim_target = NULL;
static int64_t g_anim_start_ms = 0;
static uint32_t g_anim_frames = 0;
static uint32_t g_last_refr_ms = 0;
static uint32_t g_last_refr_px = 0;
static bool g_anim_active = false;
static bool g_drag_sliding = false;

bool ui_is_sliding(void) {
    return g_anim_active || g_drag_sliding;
}

static void ui_perf_monitor_cb(lv_disp_drv_t *disp_drv, uint32_t time_ms, uint32_t px) {
    ARG_UNUSED(disp_drv);
    g_last_refr_ms = time_ms;
    g_last_refr_px = px;
}

static void tile_hide_all_except(lv_obj_t *keep1, lv_obj_t *keep2) {
    lv_obj_t *all[5] = { tile_center, tile_top, tile_bottom, tile_left, tile_right };
    for (int i = 0; i < 5; i++) {
        if (!all[i]) continue;
        if (all[i] == keep1 || all[i] == keep2) {
            lv_obj_clear_flag(all[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(all[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void tile_neighbor_delta(lv_obj_t *from, lv_obj_t *to, lv_coord_t *dx, lv_coord_t *dy) {
    *dx = 0; *dy = 0;
    if (from == tile_center) {
        if (to == tile_left)        *dx = -240;
        else if (to == tile_right)  *dx =  240;
        else if (to == tile_top)    *dy = -240;
        else if (to == tile_bottom) *dy =  240;
    } else if (to == tile_center) {
        if (from == tile_left)        *dx =  240;
        else if (from == tile_right)  *dx = -240;
        else if (from == tile_top)    *dy =  240;
        else if (from == tile_bottom) *dy = -240;
    }
}

static void slide_apply_offset(lv_coord_t ox, lv_coord_t oy) {
    g_slide_x = ox;
    g_slide_y = oy;
    if (g_slide_from) {
        lv_obj_set_pos(g_slide_from, ox, oy);
    }
    if (g_slide_to && g_slide_to != g_slide_from) {
        lv_obj_set_pos(g_slide_to, (lv_coord_t)(ox + g_slide_dx), (lv_coord_t)(oy + g_slide_dy));
    }
}

static void tile_settle(lv_obj_t *active) {
    if (!active) active = tile_center;
    g_current_tile = active;
    g_slide_from = active;
    g_slide_to = NULL;
    g_slide_dx = 0;
    g_slide_dy = 0;
    g_slide_x = 0;
    g_slide_y = 0;
    g_anim_active = false;
    g_drag_sliding = false;
    wf_set_sliding(false);
    lv_obj_set_pos(active, 0, 0);
    tile_hide_all_except(active, NULL);
}

static void tile_anim_exec_cb(void *var, int32_t prog) {
    ARG_UNUSED(var);
    lv_coord_t nx = (lv_coord_t)(g_anim_sx + (((int32_t)(g_anim_ex - g_anim_sx) * prog) >> 8));
    lv_coord_t ny = (lv_coord_t)(g_anim_sy + (((int32_t)(g_anim_ey - g_anim_sy) * prog) >> 8));
    slide_apply_offset(nx, ny);
    g_anim_frames++;
}

static void tile_anim_ready_cb(lv_anim_t *a) {
    ARG_UNUSED(a);
    tile_settle(g_anim_target);
    int64_t dt = k_uptime_get() - g_anim_start_ms;
    if (dt > 0 && g_anim_frames > 0) {
        LOG_DBG("[UI] Slide: %u frames in %lld ms (~%u fps | last=%ums)",
                g_anim_frames, dt, (uint32_t)((g_anim_frames * 1000LL) / dt),
                g_last_refr_ms);
    }
}

void ui_navigate_to(lv_obj_t *target) {
    if (!tv || !target) return;
    lv_anim_del(tv, tile_anim_exec_cb);

    if (target == tile_right) {
        ui_refresh_launcher_subs();
    } else if (target == tile_left) {
        ui_refresh_settings();
    } else if (target == tile_bottom && g_act_view_idx == 2U) {
        act_refresh_7d(false);
    }

    /* Determine whether we are completing an active drag/slide or starting fresh from (0,0) */
    if (g_slide_from == g_current_tile && g_slide_to != NULL) {
        if (target == g_slide_to) {
            /* Commit transition to incoming neighbor */
            g_anim_sx = g_slide_x;
            g_anim_sy = g_slide_y;
            g_anim_ex = (lv_coord_t)(-g_slide_dx);
            g_anim_ey = (lv_coord_t)(-g_slide_dy);
        } else {
            /* Snap back to outgoing tile */
            target = g_slide_from;
            g_anim_sx = g_slide_x;
            g_anim_sy = g_slide_y;
            g_anim_ex = 0;
            g_anim_ey = 0;
        }
    } else {
        if (target == g_current_tile) {
            tile_settle(target);
            return;
        }
        lv_coord_t ndx = 0, ndy = 0;
        tile_neighbor_delta(g_current_tile, target, &ndx, &ndy);
        if (ndx == 0 && ndy == 0) {
            tile_settle(target);
            return;
        }
        g_slide_from = g_current_tile;
        g_slide_to = target;
        g_slide_dx = ndx;
        g_slide_dy = ndy;
        tile_hide_all_except(g_slide_from, g_slide_to);
        slide_apply_offset(0, 0);
        g_anim_sx = 0;
        g_anim_sy = 0;
        g_anim_ex = (lv_coord_t)(-ndx);
        g_anim_ey = (lv_coord_t)(-ndy);
    }

    g_anim_target = target;
    g_drag_sliding = false;

    int32_t dist = abs(g_anim_ex - g_anim_sx) + abs(g_anim_ey - g_anim_sy);
    if (dist <= 2) {
        tile_settle(target);
        return;
    }

    /* Proportional snappy ease-out: 85 ms for short snap-back, 155 ms for full 240 px slide */
    uint32_t dur_ms = (uint32_t)(80 + (dist * 75) / 240);
    if (dur_ms > 160U) dur_ms = 160U;

    g_anim_active = true;
    wf_set_sliding(true);
    g_anim_start_ms = k_uptime_get();
    g_anim_frames = 0;

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, tv);
    lv_anim_set_exec_cb(&a, tile_anim_exec_cb);
    lv_anim_set_ready_cb(&a, tile_anim_ready_cb);
    lv_anim_set_values(&a, 0, 256);
    lv_anim_set_time(&a, dur_ms);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

void ui_return_home_instant(void) {
    if (!tv || !tile_center) return;
    if (g_applet_screen != NULL) {
        applet_close();
    }
    lv_anim_del(tv, tile_anim_exec_cb);
    lv_anim_del(tile_right, NULL);
    g_launcher_anim_active = false;
    tile_settle(tile_center);
}

bool ui_is_photo_active(void) {
    return (g_active_applet == APPLET_PHOTOS && g_photo_showing_img &&
            notif_modal == NULL && g_call_modal == NULL && g_alarm_modal == NULL &&
            g_desk_modal == NULL);
}

bool ui_consume_photo_draw_req(void) {
    if (!g_photo_redraw_req) {
        return false;
    }
    g_photo_redraw_req = false;
    return ui_is_photo_active();
}

void ui_draw_active_photo(const struct device *disp) {
    if (!ui_is_photo_active() || g_photo_count == 0U || g_photo_idx >= g_photo_count) {
        return;
    }
    int rc = sd_media_draw_photo(g_photo_names[g_photo_idx], disp, g_photo_idx, g_photo_count);
    if (rc != 0) {
        LOG_WRN("[UI] Photo draw '%s' failed (%d)", g_photo_names[g_photo_idx], rc);
    }
}

static void return_to_clock_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    if (g_touch_was_drag || ui_is_sliding()) return;
    usonic_play_pattern(USONIC_PAT_CLICK);
    ui_navigate_to(tile_center);
}

/* --- Direct Hardware CST816S Touch Read --- */
bool ui_is_touch_pressed(void) {
    if (!touch_int.port || !device_is_ready(touch_int.port)) {
        return false;
    }
    return gpio_pin_get_raw(touch_int.port, touch_int.pin) == 0;
}

static bool touch_hw_read(int16_t *x, int16_t *y);

void ui_touch_enable_wake_irq(bool enable) {
    if (!touch_int.port || !device_is_ready(touch_int.port)) {
        return;
    }
    if (!enable) {
        atomic_set(&g_touch_wake_pending, 0);
    }
    /*
     * Use GPIO_INT_LEVEL_LOW (one-shot, disarmed in ISR) instead of edge triggers:
     * natively uses <1 uA nRF52840 PORT SENSE without GPIOTE IN channels or
     * edge-sense polarity-flip lockups.
     */
    gpio_pin_interrupt_configure(touch_int.port, touch_int.pin,
                                 enable ? GPIO_INT_LEVEL_LOW : GPIO_INT_DISABLE);
}

bool ui_consume_touch_wake_pending(void) {
    return atomic_cas(&g_touch_wake_pending, 1, 0);
}

bool ui_consume_touch_had_pts(void) {
    return atomic_cas(&g_touch_had_pts, 1, 0);
}

bool ui_touch_flush(void) {
    for (int i = 0; i < 8; i++) {
        if (!ui_is_touch_pressed()) {
            return true;
        }
        int16_t dummy_x = 0, dummy_y = 0;
        (void)touch_hw_read(&dummy_x, &dummy_y);
        k_msleep(2);
    }
    return !ui_is_touch_pressed();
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
    if (i2c_write_read_dt(&touch_i2c, &reg, 1, data, sizeof(data)) != 0) {
        return false;
    }

    uint8_t pts = (data[0] & 0x0F);
    if (pts > 0) {
        if (x) *x = ((data[1] & 0x0F) << 8) | data[2];
        if (y) *y = ((data[3] & 0x0F) << 8) | data[4];
        return true;
    }

    return false;
}

/* --- Dedicated LVGL pointer indev with 1:1 live finger-tracking drag & snappy snap --- */
static int8_t  drag_axis = 0;        /* 0 = undecided, 1 = horiz tile drag, 2 = vert tile drag, 3 = in-tile horiz swipe */
static int16_t drag_last_dx = 0;
static int16_t drag_last_dy = 0;
static int64_t gesture_start_ms = 0;

static void drag_update_pair(lv_obj_t *neighbor, lv_coord_t ox, lv_coord_t oy) {
    if (!neighbor) {
        if (g_slide_to != NULL) {
            g_slide_to = NULL;
            tile_hide_all_except(g_current_tile, NULL);
        }
        g_slide_from = g_current_tile;
        slide_apply_offset(0, 0);
        return;
    }
    if (g_slide_from != g_current_tile || g_slide_to != neighbor) {
        g_slide_from = g_current_tile;
        g_slide_to = neighbor;
        tile_neighbor_delta(g_slide_from, g_slide_to, &g_slide_dx, &g_slide_dy);
        tile_hide_all_except(g_slide_from, g_slide_to);
        if (neighbor == tile_right) {
            ui_refresh_launcher_subs();
        } else if (neighbor == tile_left) {
            ui_refresh_settings();
        }
    }
    slide_apply_offset(ox, oy);
}

static void my_touchpad_read(lv_indev_drv_t *drv, lv_indev_data_t *data) {
    ARG_UNUSED(drv);
    int16_t tx = 0, ty = 0;
    int64_t now_ms = k_uptime_get();

    bool hw_pressed = touch_hw_read(&tx, &ty);
    if (hw_pressed) {
        atomic_set(&g_touch_had_pts, 1);
    }
    if (g_touch_stuck_lockout) {
        if (!hw_pressed && !ui_is_touch_pressed()) {
            if (g_touch_released_since_ms == 0) {
                g_touch_released_since_ms = now_ms;
            } else if ((now_ms - g_touch_released_since_ms) >= 100LL) {
                g_touch_stuck_lockout = false;
                g_touch_released_since_ms = 0;
            }
        } else {
            g_touch_released_since_ms = 0;
        }
        hw_pressed = false;
    }

    if (hw_pressed) {
        g_last_touch_x = tx;
        g_last_touch_y = ty;
        g_last_touch_seen_ms = now_ms;
    } else if (gesture_active && !g_touch_stuck_lockout && (now_ms - g_last_touch_seen_ms) < 55LL) {
        /* Bridge brief CST816S INT pulse-HIGH gaps (~10-25ms) during continuous drags
         * so a scroll gesture NEVER splits into phantom finger-up taps mid-drag! */
        hw_pressed = true;
        tx = g_last_touch_x;
        ty = g_last_touch_y;
    }

    if (hw_pressed) {
        data->point.x = tx;
        data->point.y = ty;

        if (!gesture_active) {
            ws_activity_tagged("touchpad_press");
            gesture_start_x = tx;
            gesture_start_y = ty;
            gesture_start_ms = now_ms;
            drag_axis = 0;
            drag_last_dx = 0;
            drag_last_dy = 0;
            g_touch_was_drag = false;
            g_touch_max_travel = 0;
            gesture_active = true;
            /* On the App Launcher wheel or full-bleed SD Photo viewer, handle taps on verified lift */
            if (notif_modal == NULL && g_call_modal == NULL && g_alarm_modal == NULL &&
                g_timer_modal == NULL && g_cal_modal == NULL && g_desk_modal == NULL &&
                ((g_current_tile == tile_right && g_applet_screen == NULL && ty < 194) ||
                 (g_active_applet == APPLET_PHOTOS && g_photo_showing_img))) {
                data->state = LV_INDEV_STATE_RELEASED;
                return;
            }
            data->state = LV_INDEV_STATE_PRESSED;
            return;
        }

        int16_t dx = tx - gesture_start_x;
        int16_t dy = ty - gesture_start_y;
        drag_last_dx = dx;
        drag_last_dy = dy;

        int16_t travel = (abs(dx) > abs(dy)) ? (int16_t)abs(dx) : (int16_t)abs(dy);
        if (travel > g_touch_max_travel) {
            g_touch_max_travel = travel;
        }
        if (g_touch_max_travel >= 8) {
            g_touch_was_drag = true;
        }

        /* Release LVGL pointer if a rim pinch / stuck CST816S coordinate holds indefinitely */
        int64_t hold_ms = now_ms - gesture_start_ms;
        if ((g_touch_max_travel < 6 && hold_ms >= 8000LL) || hold_ms >= 15000LL) {
            g_touch_stuck_lockout = true;
            g_touch_released_since_ms = 0;
            gesture_active = false;
            drag_axis = 0;
            gesture_start_x = -1;
            gesture_start_y = -1;
            if (ui_is_sliding()) {
                lv_anim_del(tv, tile_anim_exec_cb);
                tile_settle(g_current_tile);
            }
            data->state = LV_INDEV_STATE_RELEASED;
            LOG_WRN("[Touch] Stuck touch released after %lld ms (travel=%d)",
                    hold_ms, g_touch_max_travel);
            return;
        }

        if (notif_modal != NULL || g_call_modal != NULL || g_alarm_modal != NULL ||
            g_timer_modal != NULL || g_cal_modal != NULL || g_desk_modal != NULL) {
            data->state = LV_INDEV_STATE_PRESSED;
            return;
        }

        /* Lock gesture axis once finger moves >= 8 px (14 px on Config/Power button rows; ignore invalid directions!) */
        int16_t lock_th = (g_current_tile == tile_left) ? 14 : 8;
        if (drag_axis == 0 && (abs(dx) >= lock_th || abs(dy) >= lock_th)) {
            if (g_applet_screen != NULL) {
                /* Inside an open applet: right swipe closes back to App Launcher */
                if (dx >= 8 && abs(dx) >= abs(dy)) {
                    drag_axis = 4;
                } else if (g_active_applet == APPLET_CALENDAR && abs(dy) >= 12 && abs(dy) > abs(dx)) {
                    /* Vertical swipe in Calendar cycles Day <-> Week <-> Month */
                    drag_axis = 6;
                }
            } else if (abs(dx) >= abs(dy)) {
                if (g_current_tile == tile_top || g_current_tile == tile_bottom) {
                    drag_axis = 3; /* In-tile horizontal paging / chart toggle */
                } else if (g_current_tile == tile_left && dx > 0) {
                    /* No panel left of tile_left: ignore rightward roll so Config/Power taps never cancel */
                } else if (g_current_tile == tile_right && dx < 0) {
                    /* No panel right of tile_right: ignore leftward roll */
                } else {
                    drag_axis = 1; /* Live 1:1 horizontal tile drag */
                    lv_anim_del(tv, tile_anim_exec_cb);
                    g_anim_active = false;
                    g_drag_sliding = true;
                    wf_set_sliding(true);
                }
            } else {
                if (g_current_tile == tile_right) {
                    /* Direct 1:1 vertical App Launcher scroll (zero flex/layer lag, zero accidental taps!) */
                    drag_axis = 5;
                    lv_anim_del(tile_right, NULL);
                    g_launcher_anim_active = false;
                    g_launcher_drag_start_y = g_launcher_scroll_y;
                } else if (g_current_tile == tile_left) {
                    /* Vertical swipe on Settings/Power flips cleanly between Config <-> Power */
                    drag_axis = 6;
                } else if (g_current_tile == tile_center || g_current_tile == tile_top ||
                    g_current_tile == tile_bottom) {
                    drag_axis = 2; /* Live 1:1 vertical tile drag */
                    lv_anim_del(tv, tile_anim_exec_cb);
                    g_anim_active = false;
                    g_drag_sliding = true;
                    wf_set_sliding(true);
                }
            }
        }

        if (drag_axis == 1 && tv) {
            lv_coord_t ox = dx;
            if (ox < -240) ox = -240;
            if (ox >  240) ox =  240;
            lv_obj_t *nb = NULL;
            if (g_current_tile == tile_center) {
                nb = (ox > 0) ? tile_left : ((ox < 0) ? tile_right : NULL);
            } else if (g_current_tile == tile_right) {
                if (ox < 0) ox = 0;
                nb = (ox > 0) ? tile_center : NULL;
            } else if (g_current_tile == tile_left) {
                if (ox > 0) ox = 0;
                nb = (ox < 0) ? tile_center : NULL;
            }
            drag_update_pair(nb, ox, 0);
            /* Suppress button clicks / long-press while dragging a panel */
            data->state = LV_INDEV_STATE_RELEASED;
            return;
        } else if (drag_axis == 2 && tv) {
            lv_coord_t oy = dy;
            if (oy < -240) oy = -240;
            if (oy >  240) oy =  240;
            lv_obj_t *nb = NULL;
            if (g_current_tile == tile_center) {
                nb = (oy > 0) ? tile_top : ((oy < 0) ? tile_bottom : NULL);
            } else if (g_current_tile == tile_bottom) {
                if (oy < 0) oy = 0;
                nb = (oy > 0) ? tile_center : NULL;
            } else if (g_current_tile == tile_top) {
                if (oy > 0) oy = 0;
                nb = (oy < 0) ? tile_center : NULL;
            }
            drag_update_pair(nb, 0, oy);
            data->state = LV_INDEV_STATE_RELEASED;
            return;
        } else if (drag_axis == 5) {
            launcher_set_scroll(g_launcher_drag_start_y - dy);
            /* Release LVGL pointer immediately so dragging a row NEVER triggers LV_EVENT_CLICKED! */
            data->state = LV_INDEV_STATE_RELEASED;
            return;
        } else if (drag_axis == 3 || drag_axis == 4 || drag_axis == 6) {
            data->state = LV_INDEV_STATE_RELEASED;
            return;
        }

        if ((g_current_tile == tile_right && g_applet_screen == NULL && gesture_start_y < 194) ||
            (g_active_applet == APPLET_PHOTOS && g_photo_showing_img)) {
            data->state = LV_INDEV_STATE_RELEASED;
            return;
        }

        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        if (gesture_active && notif_modal == NULL && g_call_modal == NULL &&
            g_alarm_modal == NULL && g_timer_modal == NULL && g_cal_modal == NULL &&
            g_desk_modal == NULL) {
            int64_t dt_ms = now_ms - gesture_start_ms;
            /* Fast flick (>= 18 px in < 220 ms) or deliberate drag (>= 42 px) commits transition */
            int16_t commit_px = (dt_ms < 220) ? 18 : 42;

            if (drag_axis == 5) {
                launcher_snap_to_nearest((dt_ms < 260) ? drag_last_dy : 0);
            } else if (drag_axis == 0 && !g_touch_was_drag && g_touch_max_travel < 8 &&
                       g_active_applet == APPLET_PHOTOS && g_photo_showing_img) {
                /* Full-bleed Photo Viewer tap zones: bottom = close, right = next, left = prev */
                if (gesture_start_y >= 194) {
                    usonic_play_pattern(USONIC_PAT_CLICK);
                    applet_close();
                } else if (g_photo_count > 1U) {
                    usonic_play_pattern(USONIC_PAT_CLICK);
                    if (gesture_start_x >= 120) {
                        g_photo_idx = (uint8_t)((g_photo_idx + 1U) % g_photo_count);
                    } else {
                        g_photo_idx = (uint8_t)((g_photo_idx + g_photo_count - 1U) % g_photo_count);
                    }
                    g_photo_redraw_req = true;
                }
            } else if (drag_axis == 0 && !g_touch_was_drag && g_touch_max_travel < 8 &&
                       g_current_tile == tile_right && g_applet_screen == NULL &&
                       !g_launcher_anim_active && !ui_is_sliding() && gesture_start_y < 194) {
                /* Verified stationary tap on App Launcher wheel -> hit-test visible rows directly! */
                for (uint8_t i = 0; i < LAUNCHER_APP_COUNT; i++) {
                    lv_obj_t *row = g_app_rows[i];
                    if (!row || lv_obj_has_flag(row, LV_OBJ_FLAG_HIDDEN)) continue;
                    if (gesture_start_x >= row->coords.x1 - 4 && gesture_start_x <= row->coords.x2 + 4 &&
                        gesture_start_y >= row->coords.y1 - 2 && gesture_start_y <= row->coords.y2 + 2) {
                        usonic_play_pattern(USONIC_PAT_CLICK);
                        applet_open(g_app_ids[i]);
                        break;
                    }
                }
            } else if (drag_axis == 4 && drag_last_dx >= commit_px) {
                usonic_play_pattern(USONIC_PAT_CLICK);
                applet_close();
            } else if (drag_axis == 1) {
                lv_obj_t *target = g_current_tile;
                if (drag_last_dx >= commit_px) {
                    if (g_current_tile == tile_center && tile_left) target = tile_left;
                    else if (g_current_tile == tile_right && tile_center) target = tile_center;
                } else if (drag_last_dx <= -commit_px) {
                    if (g_current_tile == tile_center && tile_right) target = tile_right;
                    else if (g_current_tile == tile_left && tile_center) target = tile_center;
                }
                ui_navigate_to(target);
            } else if (drag_axis == 2) {
                lv_obj_t *target = g_current_tile;
                if (drag_last_dy >= commit_px) {
                    if (g_current_tile == tile_center && tile_top) target = tile_top;
                    else if (g_current_tile == tile_bottom && tile_center) target = tile_center;
                } else if (drag_last_dy <= -commit_px) {
                    if (g_current_tile == tile_center && tile_bottom) target = tile_bottom;
                    else if (g_current_tile == tile_top && tile_center) target = tile_center;
                }
                ui_navigate_to(target);
            } else if (drag_axis == 3 && abs(drag_last_dx) >= 24) {
                if (g_current_tile == tile_top) {
                    if (drag_last_dx > 0) notif_page_prev();
                    else notif_page_next();
                } else if (g_current_tile == tile_bottom) {
                    act_step_view((drag_last_dx < 0) ? 1 : -1);
                }
            } else if (drag_axis == 6 && abs(drag_last_dy) >= 24) {
                if (g_active_applet == APPLET_CALENDAR) {
                    usonic_play_pattern(USONIC_PAT_CLICK);
                    uint8_t next = (drag_last_dy < 0)
                                       ? (uint8_t)((g_cal_view_mode + 1U) % 3U)
                                       : (uint8_t)((g_cal_view_mode + 2U) % 3U);
                    cal_set_view(next);
                } else if (g_current_tile == tile_left) {
                    usonic_play_pattern(USONIC_PAT_CLICK);
                    set_left_subview(!g_set_show_power);
                }
            }
        }

        data->state = LV_INDEV_STATE_RELEASED;
        gesture_active = false;
        drag_axis = 0;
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
        gb_notification_t cur;
        if (ws_notif_get_at(g_notif_cur_idx, &cur) && cur.id != 0U) {
            /* Two-way sync: clear this notification on the Android phone too */
            gadgetbridge_tx_notify_action(cur.id, "DISMISS");
        }
        ws_notif_dismiss_at(g_notif_cur_idx);
        uint8_t new_count = ws_notif_count();
        if (g_notif_cur_idx >= new_count && g_notif_cur_idx > 0) {
            g_notif_cur_idx = new_count - 1;
        }
        ui_refresh_notifications();
    }
}

static void notif_clear_all_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    uint8_t count = ws_notif_count();
    for (uint8_t i = 0; i < count; i++) {
        gb_notification_t cur;
        if (ws_notif_get_at(i, &cur) && cur.id != 0U) {
            gadgetbridge_tx_notify_action(cur.id, "DISMISS");
        }
    }
    ws_notif_clear_all();
    g_notif_cur_idx = 0;
    ui_refresh_notifications();
}

static void build_notif_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);
    add_drawer_rim(parent, 0);

    /* Top Page Indicator Dots (up to 6 dots dynamically centered in refresh) */
    for (int i = 0; i < 6; i++) {
        g_notif_page_dots[i] = lv_obj_create(parent);
        lv_obj_set_size(g_notif_page_dots[i], 4, 4);
        lv_obj_set_style_radius(g_notif_page_dots[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(g_notif_page_dots[i], lv_color_hex(0x314262), 0);
        lv_obj_set_style_border_width(g_notif_page_dots[i], 0, 0);
        lv_obj_clear_flag(g_notif_page_dots[i], LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(g_notif_page_dots[i], LV_OBJ_FLAG_HIDDEN);
    }

    /* Colored Sender Badge Pill in Upper Chord */
    g_notif_badge_pill = lv_obj_create(parent);
    lv_obj_set_size(g_notif_badge_pill, 134, 22);
    lv_obj_align(g_notif_badge_pill, LV_ALIGN_TOP_MID, 0, 32);
    lv_obj_set_style_bg_color(g_notif_badge_pill, lv_color_hex(0x131E33), 0);
    lv_obj_set_style_bg_opa(g_notif_badge_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_notif_badge_pill, lv_color_hex(0x00E676), 0);
    lv_obj_set_style_border_opa(g_notif_badge_pill, LV_OPA_60, 0);
    lv_obj_set_style_border_width(g_notif_badge_pill, 1, 0);
    lv_obj_set_style_radius(g_notif_badge_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_notif_badge_pill, 0, 0);
    lv_obj_clear_flag(g_notif_badge_pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_notif_dot_accent = lv_obj_create(g_notif_badge_pill);
    lv_obj_set_size(g_notif_dot_accent, 7, 7);
    lv_obj_align(g_notif_dot_accent, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_style_bg_color(g_notif_dot_accent, lv_color_hex(0x00E676), 0);
    lv_obj_set_style_border_width(g_notif_dot_accent, 0, 0);
    lv_obj_set_style_radius(g_notif_dot_accent, LV_RADIUS_CIRCLE, 0);
    lv_obj_clear_flag(g_notif_dot_accent, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_notif_sender_lbl = lv_label_create(g_notif_badge_pill);
    lv_obj_set_style_text_font(g_notif_sender_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_notif_sender_lbl, lv_color_hex(0x00E676), 0);
    lv_label_set_long_mode(g_notif_sender_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_size(g_notif_sender_lbl, 82, 16);
    lv_label_set_text(g_notif_sender_lbl, "CAUGHT UP");
    lv_obj_align(g_notif_sender_lbl, LV_ALIGN_LEFT_MID, 19, 0);

    g_notif_page_lbl = lv_label_create(g_notif_badge_pill);
    lv_obj_set_style_text_font(g_notif_page_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_notif_page_lbl, lv_color_hex(0x8D9BB8), 0);
    lv_label_set_text(g_notif_page_lbl, "");
    lv_obj_align(g_notif_page_lbl, LV_ALIGN_RIGHT_MID, -8, 0);

    /* Full-Bleed Equator Typography (Strict 1-line title height prevents overlap with body!) */
    g_notif_title_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_notif_title_lbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(g_notif_title_lbl, lv_color_white(), 0);
    lv_obj_set_style_text_align(g_notif_title_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(g_notif_title_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_size(g_notif_title_lbl, 196, 20);
    lv_label_set_text(g_notif_title_lbl, "No Active Alerts");
    lv_obj_align(g_notif_title_lbl, LV_ALIGN_TOP_MID, 0, 66);

    g_notif_body_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_notif_body_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_notif_body_lbl, lv_color_hex(0xC7D2E8), 0);
    lv_obj_set_style_text_align(g_notif_body_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(g_notif_body_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_size(g_notif_body_lbl, 198, 54);
    lv_label_set_text(g_notif_body_lbl, "Notifications from your phone appear here.");
    lv_obj_align(g_notif_body_lbl, LV_ALIGN_TOP_MID, 0, 92);

    /* Curved Lower Action Arc (Prev | Dismiss | Next) + Clear All Pill */
    g_notif_btn_prev = lv_btn_create(parent);
    lv_obj_set_size(g_notif_btn_prev, 34, 34);
    lv_obj_set_pos(g_notif_btn_prev, 30, 155);
    apply_btn_polish(g_notif_btn_prev);
    lv_obj_set_style_border_color(g_notif_btn_prev, lv_color_hex(0x2C4973), 0);
    lv_obj_set_style_border_width(g_notif_btn_prev, 1, 0);
    lv_obj_set_style_radius(g_notif_btn_prev, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_notif_btn_prev, 0, 0);
    lv_obj_add_event_cb(g_notif_btn_prev, notif_prev_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_prev = lv_label_create(g_notif_btn_prev);
    lv_label_set_text(lbl_prev, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(lbl_prev, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_prev, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(lbl_prev);

    g_notif_btn_dismiss = lv_btn_create(parent);
    lv_obj_set_size(g_notif_btn_dismiss, 96, 28);
    lv_obj_set_pos(g_notif_btn_dismiss, 72, 160);
    apply_btn_polish(g_notif_btn_dismiss);
    lv_obj_set_style_bg_color(g_notif_btn_dismiss, lv_color_hex(0x321822), 0);
    lv_obj_set_style_bg_grad_color(g_notif_btn_dismiss, lv_color_hex(0x211017), 0);
    lv_obj_set_style_border_color(g_notif_btn_dismiss, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(g_notif_btn_dismiss, 1, 0);
    lv_obj_set_style_radius(g_notif_btn_dismiss, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_notif_btn_dismiss, 0, 0);
    lv_obj_add_event_cb(g_notif_btn_dismiss, notif_dismiss_item_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_dismiss = lv_label_create(g_notif_btn_dismiss);
    lv_label_set_text(lbl_dismiss, "Dismiss");
    lv_obj_set_style_text_font(lbl_dismiss, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_dismiss, lv_color_hex(0xFF8A80), 0);
    lv_obj_center(lbl_dismiss);

    g_notif_btn_next = lv_btn_create(parent);
    lv_obj_set_size(g_notif_btn_next, 34, 34);
    lv_obj_set_pos(g_notif_btn_next, 176, 155);
    apply_btn_polish(g_notif_btn_next);
    lv_obj_set_style_border_color(g_notif_btn_next, lv_color_hex(0x2C4973), 0);
    lv_obj_set_style_border_width(g_notif_btn_next, 1, 0);
    lv_obj_set_style_radius(g_notif_btn_next, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_notif_btn_next, 0, 0);
    lv_obj_add_event_cb(g_notif_btn_next, notif_next_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_next = lv_label_create(g_notif_btn_next);
    lv_label_set_text(lbl_next, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(lbl_next, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_next, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(lbl_next);

    g_notif_btn_clear_all = lv_btn_create(parent);
    lv_obj_set_size(g_notif_btn_clear_all, 86, 22);
    lv_obj_align(g_notif_btn_clear_all, LV_ALIGN_TOP_MID, 0, 194);
    apply_btn_polish(g_notif_btn_clear_all);
    lv_obj_set_style_bg_color(g_notif_btn_clear_all, lv_color_hex(0x162238), 0);
    lv_obj_set_style_bg_grad_color(g_notif_btn_clear_all, lv_color_hex(0x0E1626), 0);
    lv_obj_set_style_border_color(g_notif_btn_clear_all, lv_color_hex(0x3B537A), 0);
    lv_obj_set_style_border_width(g_notif_btn_clear_all, 1, 0);
    lv_obj_set_style_radius(g_notif_btn_clear_all, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_notif_btn_clear_all, 0, 0);
    lv_obj_set_ext_click_area(g_notif_btn_clear_all, 6);
    lv_obj_add_event_cb(g_notif_btn_clear_all, notif_clear_all_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(g_notif_btn_clear_all, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *lbl_clr = lv_label_create(g_notif_btn_clear_all);
    lv_label_set_text(lbl_clr, "Clear All");
    lv_obj_set_style_text_font(lbl_clr, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_clr, lv_color_hex(0xA3B8D8), 0);
    lv_obj_center(lbl_clr);

    add_return_chevron(parent, 0x00E5FF, LV_SYMBOL_UP);
}

void ui_refresh_notifications(void) {
    if (!g_notif_sender_lbl || !g_notif_body_lbl) return;

    uint8_t count = ws_notif_count();

    /* Auto-close popup modal if the phone already dismissed that alert (notify-) */
    if (notif_modal && g_notif_modal_id != 0U) {
        bool still_present = false;
        for (uint8_t i = 0; i < count; i++) {
            gb_notification_t tmp;
            if (ws_notif_get_at(i, &tmp) && tmp.id == g_notif_modal_id) {
                still_present = true;
                break;
            }
        }
        if (!still_present) {
            lv_obj_del(notif_modal);
            notif_modal = NULL;
            g_notif_modal_id = 0U;
            if (g_active_applet == APPLET_PHOTOS && g_photo_showing_img) {
                g_photo_redraw_req = true;
            }
        }
    }

    if (g_notif_badge_dot) {
        if (count > 0) {
            lv_obj_clear_flag(g_notif_badge_dot, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(g_notif_badge_dot, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* Update top page dots */
    uint8_t shown_dots = (count > 6U) ? 6U : count;
    for (int i = 0; i < 6; i++) {
        if (!g_notif_page_dots[i]) continue;
        if (i < shown_dots && shown_dots > 1U) {
            bool active = (i == (int)(g_notif_cur_idx % shown_dots));
            lv_coord_t sz = active ? 6 : 4;
            lv_coord_t total_w = (lv_coord_t)((shown_dots - 1) * 10);
            lv_coord_t cx = (lv_coord_t)(120 - total_w / 2 + i * 10);
            lv_obj_set_size(g_notif_page_dots[i], sz, sz);
            lv_obj_set_pos(g_notif_page_dots[i], (lv_coord_t)(cx - sz / 2), (lv_coord_t)(21 - sz / 2));
            lv_obj_set_style_bg_color(g_notif_page_dots[i],
                active ? lv_color_hex(0x00E5FF) : lv_color_hex(0x314262), 0);
            lv_obj_clear_flag(g_notif_page_dots[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(g_notif_page_dots[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (count == 0) {
        lv_color_t em = lv_color_hex(0x00E676);
        lv_label_set_text(g_notif_sender_lbl, "CAUGHT UP");
        lv_obj_set_style_text_color(g_notif_sender_lbl, em, 0);
        if (g_notif_dot_accent) lv_obj_set_style_bg_color(g_notif_dot_accent, em, 0);
        if (g_notif_badge_pill) lv_obj_set_style_border_color(g_notif_badge_pill, em, 0);
        if (g_notif_page_lbl) lv_label_set_text(g_notif_page_lbl, "");
        if (g_notif_title_lbl) lv_label_set_text(g_notif_title_lbl, "No Active Alerts");
        lv_label_set_text(g_notif_body_lbl, "Notifications from your phone appear here.");
        if (g_notif_btn_prev) lv_obj_add_state(g_notif_btn_prev, LV_STATE_DISABLED);
        if (g_notif_btn_next) lv_obj_add_state(g_notif_btn_next, LV_STATE_DISABLED);
        if (g_notif_btn_dismiss) lv_obj_add_state(g_notif_btn_dismiss, LV_STATE_DISABLED);
        if (g_notif_btn_clear_all) lv_obj_add_flag(g_notif_btn_clear_all, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    if (g_notif_btn_clear_all) lv_obj_clear_flag(g_notif_btn_clear_all, LV_OBJ_FLAG_HIDDEN);

    if (g_notif_cur_idx >= count) {
        g_notif_cur_idx = count - 1;
    }

    gb_notification_t n;
    if (ws_notif_get_at(g_notif_cur_idx, &n)) {
        lv_color_t accent = notif_accent_for_sender(n.sender);
        lv_label_set_text(g_notif_sender_lbl, n.sender[0] ? n.sender : "Alert");
        lv_obj_set_style_text_color(g_notif_sender_lbl, accent, 0);
        if (g_notif_dot_accent) lv_obj_set_style_bg_color(g_notif_dot_accent, accent, 0);
        if (g_notif_badge_pill) lv_obj_set_style_border_color(g_notif_badge_pill, accent, 0);

        if (g_notif_page_lbl) {
            char page_buf[16];
            snprintf(page_buf, sizeof(page_buf), "%u/%u", g_notif_cur_idx + 1, count);
            lv_label_set_text(g_notif_page_lbl, page_buf);
        }

        if (g_notif_title_lbl) {
            lv_label_set_text(g_notif_title_lbl, n.title[0] ? n.title : n.sender);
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
/* BOTTOM DRAWER: Activity Ring, 24H Hourly Bars & 7-Day SD History Chart         */
/* ============================================================================== */
static void act_set_view(uint8_t idx) {
    if (idx > 2U) idx = 0U;
    g_act_view_idx = idx;

    if (g_act_summary_view) {
        if (idx == 0U) lv_obj_clear_flag(g_act_summary_view, LV_OBJ_FLAG_HIDDEN);
        else           lv_obj_add_flag(g_act_summary_view, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_act_hourly_view) {
        if (idx == 1U) lv_obj_clear_flag(g_act_hourly_view, LV_OBJ_FLAG_HIDDEN);
        else           lv_obj_add_flag(g_act_hourly_view, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_act_7d_view) {
        if (idx == 2U) lv_obj_clear_flag(g_act_7d_view, LV_OBJ_FLAG_HIDDEN);
        else           lv_obj_add_flag(g_act_7d_view, LV_OBJ_FLAG_HIDDEN);
    }

    set_seg_active(g_act_seg_today, idx == 0U, 0x26ECFF, 0x00B8D4);
    set_seg_active(g_act_seg_24h,   idx == 1U, 0x26ECFF, 0x00B8D4);
    set_seg_active(g_act_seg_7d,    idx == 2U, 0x33FF9E, 0x00C86B);

    if (idx == 2U) {
        act_refresh_7d(true);
    }
    ui_refresh_activity();
}

static void act_step_view(int8_t delta) {
    int next = (int)g_act_view_idx + (int)delta;
    if (next < 0) next = 2;
    if (next > 2) next = 0;
    act_set_view((uint8_t)next);
}

/* Shared zero-gap segmented-trough hit-tester (eliminates tiny per-pill dead borders) */
static int trough_hit_idx(lv_obj_t *obj, int count) {
    lv_point_t pt = { g_last_touch_x, g_last_touch_y };
    lv_indev_t *ind = lv_indev_get_act();
    if (ind) {
        lv_indev_get_point(ind, &pt);
    }
    int16_t w = (int16_t)lv_area_get_width(&obj->coords);
    int16_t rel_x = (int16_t)(pt.x - obj->coords.x1);
    int idx = (w > 0) ? ((rel_x * count) / w) : 0;
    if (idx < 0) idx = 0;
    if (idx >= count) idx = count - 1;
    return idx;
}

static void act_trough_click_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    act_set_view((uint8_t)trough_hit_idx(obj, 3));
}

static void act_refresh_7d(bool force_sd_reload) {
    watch_state_t s;
    ws_get(&s);

    int64_t now_ms = k_uptime_get();
    if (force_sd_reload || (now_ms - g_7d_last_load_ms) >= 15000LL) {
        sd_daily_rec_t hist[SD_MEDIA_MAX_DAYS];
        uint8_t hcnt = 0U;
        g_7d_sd_rc = sd_media_load_daily_history(hist, &hcnt);
        g_7d_last_load_ms = now_ms;
        g_7d_count = 0U;
        if (g_7d_sd_rc == 0 && hcnt > 0U) {
            memcpy(g_7d_bars, hist, hcnt * sizeof(sd_daily_rec_t));
            g_7d_count = hcnt;
        }
    }

    uint32_t goal = (s.step_goal > 0U) ? s.step_goal : 10000U;
    g_7d_goal = goal;

    /* Merge live today's steps as the rightmost bar */
    sd_daily_rec_t today_rec;
    today_rec.year  = s.time_valid ? (uint16_t)(s.time.tm_year + 1900) : 2026U;
    today_rec.mon   = s.time_valid ? (uint8_t)(s.time.tm_mon + 1) : 12U;
    today_rec.day   = s.time_valid ? (uint8_t)s.time.tm_mday : 1U;
    today_rec.wday  = s.time_valid ? (uint8_t)(s.time.tm_wday % 7) : 0U;
    today_rec.steps = s.steps;
    today_rec.goal  = goal;

    bool merged = false;
    if (g_7d_count > 0U && s.time_valid) {
        sd_daily_rec_t *last = &g_7d_bars[g_7d_count - 1U];
        if (last->year == today_rec.year && last->mon == today_rec.mon && last->day == today_rec.day) {
            if (today_rec.steps >= last->steps) {
                last->steps = today_rec.steps;
            }
            last->goal = goal;
            merged = true;
        }
    }
    if (!merged) {
        if (g_7d_count >= SD_MEDIA_MAX_DAYS) {
            memmove(&g_7d_bars[0], &g_7d_bars[1],
                    (SD_MEDIA_MAX_DAYS - 1U) * sizeof(sd_daily_rec_t));
            g_7d_count = SD_MEDIA_MAX_DAYS - 1U;
        }
        g_7d_bars[g_7d_count++] = today_rec;
    }

    uint64_t sum = 0U;
    uint32_t best = 0U;
    uint32_t max_v = goal;
    for (uint8_t i = 0U; i < g_7d_count; i++) {
        sum += g_7d_bars[i].steps;
        if (g_7d_bars[i].steps > best) best = g_7d_bars[i].steps;
        if (g_7d_bars[i].steps > max_v) max_v = g_7d_bars[i].steps;
    }
    g_7d_max = (max_v > 1000U) ? max_v : 1000U;
    uint32_t avg = (g_7d_count > 0U) ? (uint32_t)(sum / g_7d_count) : 0U;

    if (g_7d_stat_lbl) {
        char buf[36];
        if (g_7d_sd_rc == -EBUSY) {
            snprintf(buf, sizeof(buf), "USB Mounted - Today Only");
        } else if (g_7d_sd_rc != 0) {
            snprintf(buf, sizeof(buf), "No SD - Today Only");
        } else if (avg >= 1000U) {
            snprintf(buf, sizeof(buf), "%u-Day Avg: %u,%03u/d",
                     g_7d_count, avg / 1000U, avg % 1000U);
        } else {
            snprintf(buf, sizeof(buf), "%u-Day Avg: %u/d", g_7d_count, avg);
        }
        lv_label_set_text(g_7d_stat_lbl, buf);
    }

    if (g_7d_pill_lbl) {
        char buf[32];
        if (best >= 1000U) {
            snprintf(buf, sizeof(buf), "Best: %u,%03u", best / 1000U, best % 1000U);
        } else {
            snprintf(buf, sizeof(buf), "Best: %u", best);
        }
        lv_label_set_text(g_7d_pill_lbl, buf);
    }

    if (g_7d_chart && g_act_7d_view && !lv_obj_has_flag(g_act_7d_view, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_invalidate(g_7d_chart);
    }
}

static void chart_7d_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area) return;

    const lv_area_t *clip = draw_ctx->clip_area;
    int16_t ox = (int16_t)(obj->coords.x1 + 2);
    int16_t oy = (int16_t)(obj->coords.y1 + 2);
    lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
    lv_color_t *buf = (lv_color_t *)draw_ctx->buf;
    int16_t bx0 = draw_ctx->buf_area->x1;
    int16_t by0 = draw_ctx->buf_area->y1;

    int16_t base_y = (int16_t)(oy + 70);
    const int max_bar_h = 64;

    /* Dashed horizontal Goal Line */
    if (g_7d_max > 0U && g_7d_goal > 0U) {
        int gh = (int)(((uint64_t)g_7d_goal * (uint64_t)max_bar_h) / g_7d_max);
        if (gh > max_bar_h) gh = max_bar_h;
        if (gh < 4) gh = 4;
        int16_t gy = (int16_t)(base_y - gh);
        if (gy >= clip->y1 && gy <= clip->y2) {
            lv_color_t gc = lv_color_hex(0x1E5E48);
            lv_color_t *row = buf + (int32_t)(gy - by0) * stride;
            for (int16_t x = ox; x <= ox + 190; x++) {
                if (((x - ox) % 6) < 3 && x >= clip->x1 && x <= clip->x2) {
                    row[x - bx0] = gc;
                }
            }
        }
    }

    /* Crisp bottom baseline */
    if (base_y >= clip->y1 && base_y <= clip->y2) {
        int16_t x1 = (ox > clip->x1) ? ox : clip->x1;
        int16_t x2 = ((ox + 190) < clip->x2) ? (int16_t)(ox + 190) : clip->x2;
        lv_color_t bc = lv_color_hex(0x293B5E);
        lv_color_t *row = buf + (int32_t)(base_y - by0) * stride;
        for (int16_t x = x1; x <= x2; x++) row[x - bx0] = bc;
    }

    /* 7 Wide Rounded-Cap Bars (18px wide + 9px gap = 27px pitch, centered inside 192px) */
    lv_color_t c_today = lv_color_hex(0xFFD54F);
    lv_color_t c_hit   = lv_color_hex(0x00E676);
    lv_color_t c_past  = lv_color_hex(0x00E5FF);
    lv_color_t c_dim   = lv_color_hex(0x1E2A40);

    uint8_t pad = (uint8_t)(SD_MEDIA_MAX_DAYS - g_7d_count);
    for (uint8_t slot = 0U; slot < SD_MEDIA_MAX_DAYS; slot++) {
        int16_t bx1 = (int16_t)(ox + 6 + (int16_t)slot * 27);
        int16_t bx2 = (int16_t)(bx1 + 17);
        int h = 4;
        lv_color_t col = c_dim;

        if (slot >= pad) {
            uint8_t bi = (uint8_t)(slot - pad);
            uint32_t st = g_7d_bars[bi].steps;
            uint32_t gl = g_7d_bars[bi].goal > 0U ? g_7d_bars[bi].goal : g_7d_goal;
            if (st > 0U && g_7d_max > 0U) {
                h = 5 + (int)(((uint64_t)st * (uint64_t)(max_bar_h - 5)) / g_7d_max);
                if (h > max_bar_h) h = max_bar_h;
            }
            bool is_today = (slot == SD_MEDIA_MAX_DAYS - 1U);
            if (st >= gl && gl > 0U) {
                col = c_hit;
            } else if (is_today) {
                col = c_today;
            } else if (st > 0U) {
                col = c_past;
            }
        }

        int16_t by2 = (int16_t)(base_y - 1);
        int16_t by1 = (int16_t)(by2 - h + 1);
        if (bx2 < clip->x1 || bx1 > clip->x2 || by2 < clip->y1 || by1 > clip->y2) continue;

        int16_t cy1 = (by1 > clip->y1) ? by1 : clip->y1;
        int16_t cy2 = (by2 < clip->y2) ? by2 : clip->y2;
        for (int16_t y = cy1; y <= cy2; y++) {
            int16_t rx1 = bx1, rx2 = bx2;
            if (h >= 5) {
                if (y == by1)          { rx1 += 2; rx2 -= 2; }
                else if (y == by1 + 1) { rx1 += 1; rx2 -= 1; }
            }
            if (rx1 < clip->x1) rx1 = clip->x1;
            if (rx2 > clip->x2) rx2 = clip->x2;
            if (rx1 > rx2) continue;
            lv_color_t *row = buf + (int32_t)(y - by0) * stride;
            for (int16_t x = rx1; x <= rx2; x++) row[x - bx0] = col;
        }
    }

    /* Direct-drawn 7 weekday labels beneath baseline (zero extra lv_label widgets!) */
    int16_t lbl_y = (int16_t)(base_y + 4);
    if (lbl_y + 14 >= clip->y1 && lbl_y <= clip->y2) {
        static const char *const wday_2c[7] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
        lv_draw_label_dsc_t ldsc;
        lv_draw_label_dsc_init(&ldsc);
        ldsc.font = &lv_font_montserrat_12;
        ldsc.align = LV_TEXT_ALIGN_CENTER;

        for (uint8_t slot = pad; slot < SD_MEDIA_MAX_DAYS; slot++) {
            uint8_t bi = (uint8_t)(slot - pad);
            uint8_t wd = g_7d_bars[bi].wday % 7U;
            bool is_today = (slot == SD_MEDIA_MAX_DAYS - 1U);
            ldsc.color = is_today ? lv_color_hex(0xFFD54F) : lv_color_hex(0x7D8CA8);
            int16_t cx = (int16_t)(ox + 6 + (int16_t)slot * 27 + 9);
            lv_area_t ta = {
                .x1 = (lv_coord_t)(cx - 12),
                .y1 = lbl_y,
                .x2 = (lv_coord_t)(cx + 12),
                .y2 = (lv_coord_t)(lbl_y + 14),
            };
            lv_draw_label(draw_ctx, &ldsc, &ta, wday_2c[wd], NULL);
        }
    }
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

static void hourly_chart_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area) return;

    const lv_area_t *clip = draw_ctx->clip_area;
    int16_t ox = (int16_t)(obj->coords.x1 + 2);
    int16_t oy = (int16_t)(obj->coords.y1 + 2);
    lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
    lv_color_t *buf = (lv_color_t *)draw_ctx->buf;
    int16_t bx0 = draw_ctx->buf_area->x1;
    int16_t by0 = draw_ctx->buf_area->y1;

    /* Subtle dotted 50% midline across the wide equator */
    int16_t my = (int16_t)(oy + 35);
    if (my >= clip->y1 && my <= clip->y2) {
        lv_color_t mc = lv_color_hex(0x1E2C47);
        lv_color_t *row = buf + (int32_t)(my - by0) * stride;
        for (int16_t x = ox; x <= ox + 190; x++) {
            if (((x - ox) & 3) < 2 && x >= clip->x1 && x <= clip->x2) {
                row[x - bx0] = mc;
            }
        }
    }

    /* Crisp bottom baseline */
    int16_t base_y = (int16_t)(oy + 70);
    if (base_y >= clip->y1 && base_y <= clip->y2) {
        int16_t x1 = (ox > clip->x1) ? ox : clip->x1;
        int16_t x2 = ((ox + 190) < clip->x2) ? (int16_t)(ox + 190) : clip->x2;
        lv_color_t bc = lv_color_hex(0x293B5E);
        lv_color_t *row = buf + (int32_t)(base_y - by0) * stride;
        for (int16_t x = x1; x <= x2; x++) row[x - bx0] = bc;
    }

    /* 24 Direct-Drawn Rounded-Cap Vertical Bars (6px wide + 2px gap = 192px wide!) */
    const int max_bar_h = 66;
    lv_color_t c_cur = lv_color_hex(0xFFD54F);
    lv_color_t c_act = lv_color_hex(0x00E5FF);
    lv_color_t c_dim = lv_color_hex(0x24314A);
    for (int i = 0; i < 24; i++) {
        int h = 4;
        if (g_hourly_max > 0 && g_hourly_data[i] > 0) {
            h = 5 + (g_hourly_data[i] * (max_bar_h - 5)) / g_hourly_max;
            if (h > max_bar_h) h = max_bar_h;
        }
        int16_t bx1 = (int16_t)(ox + i * 8);
        int16_t bx2 = (int16_t)(bx1 + 5);
        int16_t by2 = (int16_t)(base_y - 1);
        int16_t by1 = (int16_t)(by2 - h + 1);
        if (bx2 < clip->x1 || bx1 > clip->x2 || by2 < clip->y1 || by1 > clip->y2) continue;
        lv_color_t col = (i == g_hourly_cur) ? c_cur : ((g_hourly_data[i] > 0) ? c_act : c_dim);
        int16_t cy1 = (by1 > clip->y1) ? by1 : clip->y1;
        int16_t cy2 = (by2 < clip->y2) ? by2 : clip->y2;
        for (int16_t y = cy1; y <= cy2; y++) {
            int16_t rx1 = bx1, rx2 = bx2;
            if (y == by1 && h >= 4) { rx1++; rx2--; }
            if (rx1 < clip->x1) rx1 = clip->x1;
            if (rx2 > clip->x2) rx2 = clip->x2;
            if (rx1 > rx2) continue;
            lv_color_t *row = buf + (int32_t)(y - by0) * stride;
            for (int16_t x = rx1; x <= rx2; x++) row[x - bx0] = col;
        }
    }
}

static void build_activity_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);
    add_drawer_rim(parent, 1);

    /* ---------------------------------------------------- */
    /* VIEW 1: Concentric 270-Deg Progress Ring Summary      */
    /* ---------------------------------------------------- */
    g_act_summary_view = lv_obj_create(parent);
    lv_obj_set_size(g_act_summary_view, 240, 240);
    lv_obj_set_pos(g_act_summary_view, 0, 0);
    lv_obj_set_style_bg_opa(g_act_summary_view, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_act_summary_view, 0, 0);
    lv_obj_set_style_pad_all(g_act_summary_view, 0, 0);
    lv_obj_clear_flag(g_act_summary_view, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    /* 270-deg Bezel Progress Ring (135 deg -> 45 deg, bottom opening for goal/chevron) */
    g_act_ring = lv_arc_create(g_act_summary_view);
    lv_obj_set_size(g_act_ring, 222, 222);
    lv_obj_center(g_act_ring);
    lv_arc_set_bg_angles(g_act_ring, 135, 45);
    lv_arc_set_range(g_act_ring, 0, 10000);
    lv_arc_set_value(g_act_ring, 0);
    lv_obj_remove_style(g_act_ring, NULL, LV_PART_KNOB);
    lv_obj_set_style_arc_width(g_act_ring, 7, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_act_ring, 7, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(g_act_ring, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(g_act_ring, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_act_ring, lv_color_hex(0x18253C), LV_PART_MAIN);
    lv_obj_set_style_arc_color(g_act_ring, lv_color_hex(0x00E676), LV_PART_INDICATOR);
    lv_obj_clear_flag(g_act_ring, LV_OBJ_FLAG_CLICKABLE);

    /* Hero Step Count Centered Inside Ring */
    g_act_steps_lbl = lv_label_create(g_act_summary_view);
    lv_obj_set_style_text_font(g_act_steps_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(g_act_steps_lbl, lv_color_white(), 0);
    lv_label_set_text(g_act_steps_lbl, "0");
    lv_obj_align(g_act_steps_lbl, LV_ALIGN_TOP_MID, 0, 68);

    /* Goal % Subtitle */
    g_act_pct_lbl = lv_label_create(g_act_summary_view);
    lv_obj_set_style_text_font(g_act_pct_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_act_pct_lbl, 1, 0);
    lv_obj_set_style_text_color(g_act_pct_lbl, lv_color_hex(0x00E676), 0);
    lv_label_set_text(g_act_pct_lbl, "0% OF GOAL");
    lv_obj_align(g_act_pct_lbl, LV_ALIGN_TOP_MID, 0, 102);

    /* Distance | Calories Capsule Pill */
    lv_obj_t *met_pill = lv_obj_create(g_act_summary_view);
    lv_obj_set_size(met_pill, 146, 24);
    lv_obj_align(met_pill, LV_ALIGN_TOP_MID, 0, 124);
    lv_obj_set_style_bg_color(met_pill, lv_color_hex(0x111B2E), 0);
    lv_obj_set_style_bg_opa(met_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(met_pill, lv_color_hex(0x1E2D49), 0);
    lv_obj_set_style_border_width(met_pill, 1, 0);
    lv_obj_set_style_radius(met_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(met_pill, 0, 0);
    lv_obj_clear_flag(met_pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_act_dist_lbl = lv_label_create(met_pill);
    lv_obj_set_style_text_font(g_act_dist_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_act_dist_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(g_act_dist_lbl, "0.00 km");
    lv_obj_align(g_act_dist_lbl, LV_ALIGN_LEFT_MID, 12, 0);

    lv_obj_t *m_sep = lv_obj_create(met_pill);
    lv_obj_set_size(m_sep, 1, 12);
    lv_obj_center(m_sep);
    lv_obj_set_style_bg_color(m_sep, lv_color_hex(0x2A3A5A), 0);
    lv_obj_set_style_border_width(m_sep, 0, 0);
    lv_obj_clear_flag(m_sep, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_act_cal_lbl = lv_label_create(met_pill);
    lv_obj_set_style_text_font(g_act_cal_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_act_cal_lbl, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(g_act_cal_lbl, "0 kcal");
    lv_obj_align(g_act_cal_lbl, LV_ALIGN_RIGHT_MID, -12, 0);

    /* Circular Goal Stepper Buttons Curving in Lower Chord */
    lv_obj_t *btn_down = lv_btn_create(g_act_summary_view);
    lv_obj_set_size(btn_down, 28, 28);
    lv_obj_set_pos(btn_down, 46, 162);
    apply_btn_polish(btn_down);
    lv_obj_set_style_border_color(btn_down, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_opa(btn_down, LV_OPA_70, 0);
    lv_obj_set_style_border_width(btn_down, 1, 0);
    lv_obj_set_style_radius(btn_down, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_down, 0, 0);
    lv_obj_add_event_cb(btn_down, act_goal_down_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_d = lv_label_create(btn_down);
    lv_label_set_text(lbl_d, LV_SYMBOL_MINUS);
    lv_obj_set_style_text_font(lbl_d, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_d, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(lbl_d);

    g_act_goal_lbl = lv_label_create(g_act_summary_view);
    lv_obj_set_style_text_font(g_act_goal_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_act_goal_lbl, lv_color_hex(0xD5DFF2), 0);
    lv_label_set_text(g_act_goal_lbl, "10k goal");
    lv_obj_align(g_act_goal_lbl, LV_ALIGN_TOP_MID, 0, 169);

    lv_obj_t *btn_up = lv_btn_create(g_act_summary_view);
    lv_obj_set_size(btn_up, 28, 28);
    lv_obj_set_pos(btn_up, 166, 162);
    apply_btn_polish(btn_up);
    lv_obj_set_style_border_color(btn_up, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_opa(btn_up, LV_OPA_70, 0);
    lv_obj_set_style_border_width(btn_up, 1, 0);
    lv_obj_set_style_radius(btn_up, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_up, 0, 0);
    lv_obj_add_event_cb(btn_up, act_goal_up_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_u = lv_label_create(btn_up);
    lv_label_set_text(lbl_u, LV_SYMBOL_PLUS);
    lv_obj_set_style_text_font(lbl_u, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_u, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(lbl_u);

    /* ---------------------------------------------------- */
    /* VIEW 2: Floating Wide-Equator 24-Hour Bar Graph       */
    /* ---------------------------------------------------- */
    g_act_hourly_view = lv_obj_create(parent);
    lv_obj_set_size(g_act_hourly_view, 240, 240);
    lv_obj_set_pos(g_act_hourly_view, 0, 0);
    lv_obj_set_style_bg_opa(g_act_hourly_view, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_act_hourly_view, 0, 0);
    lv_obj_set_style_pad_all(g_act_hourly_view, 0, 0);
    lv_obj_clear_flag(g_act_hourly_view, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_act_hourly_view, LV_OBJ_FLAG_HIDDEN);

    g_hourly_stat_lbl = lv_label_create(g_act_hourly_view);
    lv_obj_set_style_text_font(g_hourly_stat_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hourly_stat_lbl, lv_color_hex(0xFFD54F), 0);
    lv_label_set_text(g_hourly_stat_lbl, "Peak: 0 steps");
    lv_obj_align(g_hourly_stat_lbl, LV_ALIGN_TOP_MID, 0, 58);

    /* Frameless 24-Hour Direct-Drawn Bar Canvas Across Wide Equator (196 x 74 px) */
    g_hourly_chart = lv_obj_create(g_act_hourly_view);
    lv_obj_set_size(g_hourly_chart, 196, 74);
    lv_obj_align(g_hourly_chart, LV_ALIGN_TOP_MID, 0, 76);
    lv_obj_set_style_bg_opa(g_hourly_chart, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_hourly_chart, 0, 0);
    lv_obj_set_style_pad_all(g_hourly_chart, 0, 0);
    lv_obj_clear_flag(g_hourly_chart, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_hourly_chart, hourly_chart_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    /* Hour Axis Ticks (0h, 6h, 12h, 18h, 23h) */
    static const char *const hr_lbls[5] = {"0h", "6h", "12h", "18h", "23h"};
    static const lv_coord_t hr_xs[5] = {24, 68, 111, 155, 197};
    for (int i = 0; i < 5; i++) {
        lv_obj_t *hl = lv_label_create(g_act_hourly_view);
        lv_obj_set_style_text_font(hl, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(hl, lv_color_hex(0x7D8CA8), 0);
        lv_label_set_text(hl, hr_lbls[i]);
        lv_obj_set_pos(hl, hr_xs[i], 153);
    }

    /* Current Hour Capsule Pill */
    lv_obj_t *now_pill = lv_obj_create(g_act_hourly_view);
    lv_obj_set_size(now_pill, 126, 22);
    lv_obj_align(now_pill, LV_ALIGN_TOP_MID, 0, 174);
    lv_obj_set_style_bg_color(now_pill, lv_color_hex(0x111B2E), 0);
    lv_obj_set_style_bg_opa(now_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(now_pill, lv_color_hex(0x1F304D), 0);
    lv_obj_set_style_border_width(now_pill, 1, 0);
    lv_obj_set_style_radius(now_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(now_pill, 0, 0);
    lv_obj_clear_flag(now_pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_hourly_now_lbl = lv_label_create(now_pill);
    lv_obj_set_style_text_font(g_hourly_now_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hourly_now_lbl, lv_color_hex(0xD5DFF2), 0);
    lv_label_set_text(g_hourly_now_lbl, "Now: 0");
    lv_obj_center(g_hourly_now_lbl);

    /* ---------------------------------------------------- */
    /* VIEW 3: 7-Day microSD History Bar Chart (/DAILY.CSV) */
    /* ---------------------------------------------------- */
    g_act_7d_view = lv_obj_create(parent);
    lv_obj_set_size(g_act_7d_view, 240, 240);
    lv_obj_set_pos(g_act_7d_view, 0, 0);
    lv_obj_set_style_bg_opa(g_act_7d_view, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_act_7d_view, 0, 0);
    lv_obj_set_style_pad_all(g_act_7d_view, 0, 0);
    lv_obj_clear_flag(g_act_7d_view, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_act_7d_view, LV_OBJ_FLAG_HIDDEN);

    g_7d_stat_lbl = lv_label_create(g_act_7d_view);
    lv_obj_set_style_text_font(g_7d_stat_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_7d_stat_lbl, lv_color_hex(0x33FF9E), 0);
    lv_label_set_text(g_7d_stat_lbl, "7-Day Steps");
    lv_obj_align(g_7d_stat_lbl, LV_ALIGN_TOP_MID, 0, 58);

    g_7d_chart = lv_obj_create(g_act_7d_view);
    lv_obj_set_size(g_7d_chart, 196, 94);
    lv_obj_align(g_7d_chart, LV_ALIGN_TOP_MID, 0, 76);
    lv_obj_set_style_bg_opa(g_7d_chart, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_7d_chart, 0, 0);
    lv_obj_set_style_pad_all(g_7d_chart, 0, 0);
    lv_obj_clear_flag(g_7d_chart, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_7d_chart, chart_7d_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    lv_obj_t *best_pill = lv_obj_create(g_act_7d_view);
    lv_obj_set_size(best_pill, 134, 22);
    lv_obj_align(best_pill, LV_ALIGN_TOP_MID, 0, 174);
    lv_obj_set_style_bg_color(best_pill, lv_color_hex(0x111B2E), 0);
    lv_obj_set_style_bg_opa(best_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(best_pill, lv_color_hex(0x1F304D), 0);
    lv_obj_set_style_border_width(best_pill, 1, 0);
    lv_obj_set_style_radius(best_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(best_pill, 0, 0);
    lv_obj_clear_flag(best_pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_7d_pill_lbl = lv_label_create(best_pill);
    lv_obj_set_style_text_font(g_7d_pill_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_7d_pill_lbl, lv_color_hex(0xD5DFF2), 0);
    lv_label_set_text(g_7d_pill_lbl, "Best: 0");
    lv_obj_center(g_7d_pill_lbl);

    /* Top Segmented Capsule Switcher: [ Today | 24H | 7D ] nudged down inside live touch zone */
    lv_obj_t *act_trough = lv_obj_create(parent);
    lv_obj_set_size(act_trough, 146, 26);
    lv_obj_align(act_trough, LV_ALIGN_TOP_MID, 0, 28);
    lv_obj_add_style(act_trough, &style_trough, 0);
    lv_obj_clear_flag(act_trough, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(act_trough, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(act_trough, 12);
    lv_obj_add_event_cb(act_trough, act_trough_click_cb, LV_EVENT_CLICKED, NULL);

    g_act_seg_today = lv_btn_create(act_trough);
    lv_obj_set_size(g_act_seg_today, 46, 20);
    lv_obj_set_pos(g_act_seg_today, 2, 2);
    lv_obj_set_style_radius(g_act_seg_today, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_act_seg_today, 0, 0);
    lv_obj_set_style_shadow_width(g_act_seg_today, 0, 0);
    lv_obj_set_style_pad_all(g_act_seg_today, 0, 0);
    lv_obj_clear_flag(g_act_seg_today, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l_td = lv_label_create(g_act_seg_today);
    lv_obj_set_style_text_font(l_td, &lv_font_montserrat_12, 0);
    lv_label_set_text(l_td, "Today");
    lv_obj_center(l_td);

    g_act_seg_24h = lv_btn_create(act_trough);
    lv_obj_set_size(g_act_seg_24h, 46, 20);
    lv_obj_set_pos(g_act_seg_24h, 49, 2);
    lv_obj_set_style_radius(g_act_seg_24h, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_act_seg_24h, 0, 0);
    lv_obj_set_style_shadow_width(g_act_seg_24h, 0, 0);
    lv_obj_set_style_pad_all(g_act_seg_24h, 0, 0);
    lv_obj_clear_flag(g_act_seg_24h, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l_24 = lv_label_create(g_act_seg_24h);
    lv_obj_set_style_text_font(l_24, &lv_font_montserrat_12, 0);
    lv_label_set_text(l_24, "24H");
    lv_obj_center(l_24);

    g_act_seg_7d = lv_btn_create(act_trough);
    lv_obj_set_size(g_act_seg_7d, 46, 20);
    lv_obj_set_pos(g_act_seg_7d, 96, 2);
    lv_obj_set_style_radius(g_act_seg_7d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_act_seg_7d, 0, 0);
    lv_obj_set_style_shadow_width(g_act_seg_7d, 0, 0);
    lv_obj_set_style_pad_all(g_act_seg_7d, 0, 0);
    lv_obj_clear_flag(g_act_seg_7d, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l_7d = lv_label_create(g_act_seg_7d);
    lv_obj_set_style_text_font(l_7d, &lv_font_montserrat_12, 0);
    lv_label_set_text(l_7d, "7D");
    lv_obj_center(l_7d);

    set_seg_active(g_act_seg_today, true, 0x26ECFF, 0x00B8D4);
    set_seg_active(g_act_seg_24h, false, 0, 0);
    set_seg_active(g_act_seg_7d, false, 0, 0);

    add_return_chevron(parent, 0x00E676, LV_SYMBOL_DOWN);
}

void ui_refresh_activity(void) {
    watch_state_t s;
    ws_get(&s);

    uint32_t steps = s.steps;
    uint32_t goal = s.step_goal > 0 ? s.step_goal : 10000;

    /* Update Summary View */
    if (g_act_steps_lbl) {
        char buf[16];
        if (steps >= 1000U) {
            snprintf(buf, sizeof(buf), "%u,%03u", steps / 1000U, steps % 1000U);
        } else {
            snprintf(buf, sizeof(buf), "%u", steps);
        }
        lv_label_set_text(g_act_steps_lbl, buf);
    }
    if (g_act_pct_lbl) {
        uint32_t pct = (steps * 100) / goal;
        char buf[24];
        snprintf(buf, sizeof(buf), "%u%% OF GOAL", pct);
        lv_label_set_text(g_act_pct_lbl, buf);
    }
    if (g_act_ring) {
        lv_arc_set_range(g_act_ring, 0, (int16_t)(goal > 32000U ? 32000U : goal));
        uint32_t val = (steps > goal) ? goal : steps;
        if (goal > 32000U) {
            val = (val * 32000U) / goal;
        }
        lv_arc_set_value(g_act_ring, (int16_t)val);
    }
    if (g_act_dist_lbl) {
        float km = (steps * 0.75f) / 1000.0f;
        char buf[20];
        snprintf(buf, sizeof(buf), "%.2f km", (double)km);
        lv_label_set_text(g_act_dist_lbl, buf);
    }
    if (g_act_cal_lbl) {
        uint32_t kcal = (uint32_t)(steps * 0.04f);
        char buf[20];
        snprintf(buf, sizeof(buf), "%u kcal", kcal);
        lv_label_set_text(g_act_cal_lbl, buf);
    }
    if (g_act_goal_lbl) {
        char buf[20];
        if ((goal % 1000U) == 0U) {
            snprintf(buf, sizeof(buf), "%uk goal", goal / 1000U);
        } else {
            snprintf(buf, sizeof(buf), "%u goal", goal);
        }
        lv_label_set_text(g_act_goal_lbl, buf);
    }

    /* Update Hourly View (direct-drawn bar chart: zero child widget resize/restyle!) */
    ws_get_hourly_steps(g_hourly_data);
    uint16_t max_hourly = 0;
    uint8_t peak_hr = 0;
    for (int i = 0; i < 24; i++) {
        if (g_hourly_data[i] > max_hourly) {
            max_hourly = g_hourly_data[i];
            peak_hr = (uint8_t)i;
        }
    }
    g_hourly_max = (max_hourly > 100U) ? max_hourly : 100U;
    g_hourly_cur = s.current_hour;

    if (g_hourly_stat_lbl) {
        char buf[36];
        if (max_hourly > 0U) {
            snprintf(buf, sizeof(buf), "Peak %02dh - %u steps", peak_hr, max_hourly);
        } else {
            snprintf(buf, sizeof(buf), "Hourly Steps (Today)");
        }
        lv_label_set_text(g_hourly_stat_lbl, buf);
    }
    if (g_hourly_now_lbl) {
        char buf[32];
        snprintf(buf, sizeof(buf), "Now (%02dh): %u",
                 g_hourly_cur, g_hourly_data[g_hourly_cur % 24]);
        lv_label_set_text(g_hourly_now_lbl, buf);
    }
    if (g_hourly_chart && !lv_obj_has_flag(g_act_hourly_view, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_invalidate(g_hourly_chart);
    }
    if (g_act_view_idx == 2U) {
        act_refresh_7d(false);
    }
}

/* ============================================================================== */
/* LEFT DRAWER: Settings Panel (Brightness, Timeout, Format, Wrist Wake, Status)  */
/* ============================================================================== */
static void settings_timeout_trough_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    int idx = trough_hit_idx(obj, 4);
    usonic_play_pattern(USONIC_PAT_CLICK);
    ws_set_sleep_timeout_sec(timeout_vals[idx]);
    ui_refresh_settings();
}

static void settings_bright_trough_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    int idx = trough_hit_idx(obj, 4);
    usonic_play_pattern(USONIC_PAT_CLICK);
    ws_set_brightness_pct(bright_vals[idx]);
    ui_refresh_settings();
}

static void settings_format_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    bool is_12h = ws_get_time_format_12h();
    ws_set_time_format_12h(!is_12h);
    wf_refresh_format();
    ui_refresh_settings();
}

static void settings_wrist_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    bool en = ws_get_wrist_wake_en();
    ws_set_wrist_wake_en(!en);
    ui_refresh_settings();
}

static void settings_wrist_hold_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    imu_cal_modal_open();
}

static void settings_ble_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    bool next = !ws_get_ble_enabled();
    ble_nus_set_enabled(next);
    usonic_play_pattern(USONIC_PAT_CLICK);
    wf_update_ble(ble_nus_is_connected());
    ui_refresh_settings();
}

static void settings_dfu_click_cb(lv_event_t *e) {
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *lbl = lv_obj_get_child(btn, 0);
    if (lbl) {
        lv_label_set_text(lbl, "Hold!");
    }
}

static void settings_dfu_hold_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    lv_obj_t *scrim = lv_obj_create(lv_layer_top());
    lv_obj_set_size(scrim, 240, 240);
    lv_obj_set_pos(scrim, 0, 0);
    lv_obj_set_style_bg_color(scrim, lv_color_hex(0x04070F), 0);
    lv_obj_set_style_bg_opa(scrim, 195, 0);
    lv_obj_set_style_border_width(scrim, 0, 0);
    lv_obj_set_style_radius(scrim, LV_RADIUS_CIRCLE, 0);
    lv_obj_clear_flag(scrim, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ov = lv_obj_create(scrim);
    lv_obj_set_size(ov, 194, 108);
    lv_obj_center(ov);
    lv_obj_set_style_bg_color(ov, lv_color_hex(0x181018), 0);
    lv_obj_set_style_bg_opa(ov, 240, 0);
    lv_obj_set_style_border_color(ov, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(ov, 2, 0);
    lv_obj_set_style_radius(ov, 26, 0);
    lv_obj_clear_flag(ov, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *l1 = lv_label_create(ov);
    lv_obj_set_style_text_font(l1, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(l1, lv_color_hex(0xFF5252), 0);
    lv_label_set_text(l1, "UF2 BOOTLOADER");
    lv_obj_align(l1, LV_ALIGN_TOP_MID, 0, 16);

    lv_obj_t *l2 = lv_label_create(ov);
    lv_obj_set_style_text_font(l2, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(l2, lv_color_hex(0xCCCCCC), 0);
    lv_label_set_text(l2, "Entering XIAO-BOOT...");
    lv_obj_align(l2, LV_ALIGN_BOTTOM_MID, 0, -16);

    slot_mode_enter_dfu();
}

static void set_left_subview(bool show_power) {
    g_set_show_power = show_power;
    if (g_set_cfg_view && g_set_pwr_view) {
        if (show_power) {
            lv_obj_add_flag(g_set_cfg_view, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(g_set_pwr_view, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_clear_flag(g_set_cfg_view, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(g_set_pwr_view, LV_OBJ_FLAG_HIDDEN);
        }
    }
    set_seg_active(g_set_seg_cfg, !show_power, 0x33FF9E, 0x00C86B);
    set_seg_active(g_set_seg_pwr, show_power, 0x26ECFF, 0x00B8D4);
    if (show_power) {
        ui_refresh_power();
    }
}

static void set_trough_click_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    set_left_subview(trough_hit_idx(obj, 2) == 1);
}

static void set_open_power_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    set_left_subview(true);
}

/* Direct-drawn 5-day (60 x 2h bins) SoC history sparkline — zero child widgets */
static void power_spark_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area) return;

    const lv_area_t *clip = draw_ctx->clip_area;
    int16_t ox = (int16_t)(obj->coords.x1 + 4);
    int16_t oy = (int16_t)(obj->coords.y1 + 2);
    lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
    lv_color_t *buf = (lv_color_t *)draw_ctx->buf;
    int16_t bx0 = draw_ctx->buf_area->x1;
    int16_t by0 = draw_ctx->buf_area->y1;

    const int16_t chart_h = 30;
    const int16_t base_y = (int16_t)(oy + chart_h);

    /* Dotted 50% SoC reference line */
    int16_t mid_y = (int16_t)(oy + chart_h / 2);
    if (mid_y >= clip->y1 && mid_y <= clip->y2) {
        lv_color_t mc = lv_color_hex(0x1E2C47);
        lv_color_t *row = buf + (int32_t)(mid_y - by0) * stride;
        for (int16_t x = ox; x < ox + 120; x++) {
            if (((x - ox) & 3) < 2 && x >= clip->x1 && x <= clip->x2) {
                row[x - bx0] = mc;
            }
        }
    }

    /* Crisp bottom baseline */
    if (base_y >= clip->y1 && base_y <= clip->y2) {
        int16_t x1 = (ox > clip->x1) ? ox : clip->x1;
        int16_t x2 = ((ox + 119) < clip->x2) ? (int16_t)(ox + 119) : clip->x2;
        lv_color_t bc = lv_color_hex(0x293B5E);
        lv_color_t *row = buf + (int32_t)(base_y - by0) * stride;
        for (int16_t x = x1; x <= x2; x++) row[x - bx0] = bc;
    }

    /* 60 bins x 2px wide = 120px spanning the rolling 5-day SoC history */
    lv_color_t c_hi = lv_color_hex(0x00E676);
    lv_color_t c_md = lv_color_hex(0x00E5FF);
    lv_color_t c_lo = lv_color_hex(0xFFB300);
    lv_color_t c_cr = lv_color_hex(0xFF5252);
    lv_color_t c_mt = lv_color_hex(0x1D283E);

    for (int i = 0; i < (int)POWER_SPARK_BINS; i++) {
        uint8_t v = g_pwr_snap.spark[i];
        int16_t bx1 = (int16_t)(ox + i * 2);
        int16_t bx2 = (int16_t)(bx1 + 1);
        if (bx2 < clip->x1 || bx1 > clip->x2) continue;

        int16_t h;
        lv_color_t col;
        if (v > 100U) {
            h = 2;
            col = c_mt;
        } else {
            h = (int16_t)(2 + ((int)v * (chart_h - 3)) / 100);
            if (v >= 60U)      col = c_hi;
            else if (v >= 35U) col = c_md;
            else if (v >= 18U) col = c_lo;
            else               col = c_cr;
        }
        int16_t by2 = (int16_t)(base_y - 1);
        int16_t by1 = (int16_t)(by2 - h + 1);
        if (by2 < clip->y1 || by1 > clip->y2) continue;

        int16_t cy1 = (by1 > clip->y1) ? by1 : clip->y1;
        int16_t cy2 = (by2 < clip->y2) ? by2 : clip->y2;
        int16_t rx1 = (bx1 > clip->x1) ? bx1 : clip->x1;
        int16_t rx2 = (bx2 < clip->x2) ? bx2 : clip->x2;
        for (int16_t y = cy1; y <= cy2; y++) {
            lv_color_t *row = buf + (int32_t)(y - by0) * stride;
            for (int16_t x = rx1; x <= rx2; x++) row[x - bx0] = col;
        }
    }
}

static void build_settings_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);
    add_drawer_rim(parent, 2);

    /* ---------------------------------------------------- */
    /* SUB-VIEW 1: Settings Config                           */
    /* ---------------------------------------------------- */
    g_set_cfg_view = lv_obj_create(parent);
    lv_obj_set_size(g_set_cfg_view, 240, 240);
    lv_obj_set_pos(g_set_cfg_view, 0, 0);
    lv_obj_set_style_bg_opa(g_set_cfg_view, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_set_cfg_view, 0, 0);
    lv_obj_set_style_pad_all(g_set_cfg_view, 0, 0);
    lv_obj_clear_flag(g_set_cfg_view, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    /* --- Row 1: Sleep Timeout Capsule Trough (shifted down cleanly below top-right bezel chord) --- */
    lv_obj_t *lbl_to = lv_label_create(g_set_cfg_view);
    lv_obj_set_style_text_font(lbl_to, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(lbl_to, 1, 0);
    lv_obj_set_style_text_color(lbl_to, lv_color_hex(0x7D8DA9), 0);
    lv_label_set_text(lbl_to, "SLEEP TIMEOUT");
    lv_obj_align(lbl_to, LV_ALIGN_TOP_MID, 0, 58);

    lv_obj_t *to_trough = lv_obj_create(g_set_cfg_view);
    lv_obj_set_size(to_trough, 184, 28);
    lv_obj_align(to_trough, LV_ALIGN_TOP_MID, 0, 72);
    lv_obj_add_style(to_trough, &style_trough, 0);
    lv_obj_clear_flag(to_trough, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(to_trough, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(to_trough, 5);
    lv_obj_add_event_cb(to_trough, settings_timeout_trough_cb, LV_EVENT_CLICKED, NULL);

    static const char *const to_labels[4] = {"15s", "30s", "60s", "Off"};
    for (int i = 0; i < 4; i++) {
        g_btn_timeout[i] = lv_btn_create(to_trough);
        lv_obj_set_size(g_btn_timeout[i], 44, 22);
        lv_obj_set_pos(g_btn_timeout[i], 2 + i * 45, 2);
        lv_obj_set_style_border_width(g_btn_timeout[i], 0, 0);
        lv_obj_set_style_shadow_width(g_btn_timeout[i], 0, 0);
        lv_obj_set_style_radius(g_btn_timeout[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(g_btn_timeout[i], 0, 0);
        lv_obj_clear_flag(g_btn_timeout[i], LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *l = lv_label_create(g_btn_timeout[i]);
        lv_label_set_text(l, to_labels[i]);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
        lv_obj_center(l);
    }

    /* --- Row 2: Brightness Capsule Trough (width 204px right at widest equator) --- */
    lv_obj_t *lbl_br = lv_label_create(g_set_cfg_view);
    lv_obj_set_style_text_font(lbl_br, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(lbl_br, 1, 0);
    lv_obj_set_style_text_color(lbl_br, lv_color_hex(0x7D8DA9), 0);
    lv_label_set_text(lbl_br, "BRIGHTNESS");
    lv_obj_align(lbl_br, LV_ALIGN_TOP_MID, 0, 104);

    lv_obj_t *br_trough = lv_obj_create(g_set_cfg_view);
    lv_obj_set_size(br_trough, 204, 28);
    lv_obj_align(br_trough, LV_ALIGN_TOP_MID, 0, 118);
    lv_obj_add_style(br_trough, &style_trough, 0);
    lv_obj_clear_flag(br_trough, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(br_trough, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(br_trough, 5);
    lv_obj_add_event_cb(br_trough, settings_bright_trough_cb, LV_EVENT_CLICKED, NULL);

    static const char *const br_labels[4] = {"25%", "50%", "75%", "100%"};
    for (int i = 0; i < 4; i++) {
        g_btn_bright[i] = lv_btn_create(br_trough);
        lv_obj_set_size(g_btn_bright[i], 49, 22);
        lv_obj_set_pos(g_btn_bright[i], 2 + i * 50, 2);
        lv_obj_set_style_border_width(g_btn_bright[i], 0, 0);
        lv_obj_set_style_shadow_width(g_btn_bright[i], 0, 0);
        lv_obj_set_style_radius(g_btn_bright[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(g_btn_bright[i], 0, 0);
        lv_obj_clear_flag(g_btn_bright[i], LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *l = lv_label_create(g_btn_bright[i]);
        lv_label_set_text(l, br_labels[i]);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
        lv_obj_center(l);
    }

    /* --- Row 3: Tapered Lower Chord 3-Pill Toggles (12H/24H | Wake | BLE) --- */
    lv_obj_t *btn_fmt = lv_btn_create(g_set_cfg_view);
    lv_obj_set_size(btn_fmt, 58, 26);
    lv_obj_set_pos(btn_fmt, 29, 152);
    apply_btn_polish(btn_fmt);
    lv_obj_set_style_border_color(btn_fmt, lv_color_hex(0x2C446B), 0);
    lv_obj_set_style_border_width(btn_fmt, 1, 0);
    lv_obj_set_style_radius(btn_fmt, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_fmt, 0, 0);
    lv_obj_add_event_cb(btn_fmt, settings_format_cb, LV_EVENT_CLICKED, NULL);

    g_lbl_format = lv_label_create(btn_fmt);
    lv_label_set_text(g_lbl_format, "12H");
    lv_obj_set_style_text_font(g_lbl_format, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_lbl_format, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(g_lbl_format);

    g_btn_wrist = lv_btn_create(g_set_cfg_view);
    lv_obj_set_size(g_btn_wrist, 58, 26);
    lv_obj_set_pos(g_btn_wrist, 91, 152);
    apply_btn_polish(g_btn_wrist);
    lv_obj_set_style_border_color(g_btn_wrist, lv_color_hex(0x00E676), 0);
    lv_obj_set_style_border_width(g_btn_wrist, 1, 0);
    lv_obj_set_style_radius(g_btn_wrist, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_btn_wrist, 0, 0);
    lv_obj_add_event_cb(g_btn_wrist, settings_wrist_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(g_btn_wrist, settings_wrist_hold_cb, LV_EVENT_LONG_PRESSED, NULL);

    g_lbl_wrist = lv_label_create(g_btn_wrist);
    lv_label_set_text(g_lbl_wrist, "Wake");
    lv_obj_set_style_text_font(g_lbl_wrist, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_lbl_wrist, lv_color_hex(0x33FF9E), 0);
    lv_obj_center(g_lbl_wrist);

    g_btn_ble = lv_btn_create(g_set_cfg_view);
    lv_obj_set_size(g_btn_ble, 58, 26);
    lv_obj_set_pos(g_btn_ble, 153, 152);
    apply_btn_polish(g_btn_ble);
    lv_obj_set_style_border_color(g_btn_ble, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(g_btn_ble, 1, 0);
    lv_obj_set_style_radius(g_btn_ble, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_btn_ble, 0, 0);
    lv_obj_add_event_cb(g_btn_ble, settings_ble_cb, LV_EVENT_CLICKED, NULL);

    g_lbl_ble = lv_label_create(g_btn_ble);
    lv_label_set_text(g_lbl_ble, LV_SYMBOL_BLUETOOTH " ON");
    lv_obj_set_style_text_font(g_lbl_ble, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_lbl_ble, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(g_lbl_ble);

    /* --- Row 4: Tappable Telemetry (jumps to Power view) + Hold-to-DFU Capsule --- */
    g_lbl_settings_info = lv_label_create(g_set_cfg_view);
    lv_obj_set_style_text_font(g_lbl_settings_info, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_lbl_settings_info, lv_color_hex(0xFFD54F), 0);
    lv_label_set_text(g_lbl_settings_info, "--V | --%");
    lv_obj_set_pos(g_lbl_settings_info, 48, 183);
    lv_obj_add_flag(g_lbl_settings_info, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(g_lbl_settings_info, 10);
    lv_obj_add_event_cb(g_lbl_settings_info, set_open_power_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *dfu_btn = lv_btn_create(g_set_cfg_view);
    lv_obj_set_size(dfu_btn, 44, 20);
    lv_obj_set_pos(dfu_btn, 148, 180);
    apply_btn_polish(dfu_btn);
    lv_obj_set_style_bg_color(dfu_btn, lv_color_hex(0x321820), 0);
    lv_obj_set_style_bg_grad_color(dfu_btn, lv_color_hex(0x211015), 0);
    lv_obj_set_style_border_color(dfu_btn, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(dfu_btn, 1, 0);
    lv_obj_set_style_radius(dfu_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(dfu_btn, 0, 0);
    lv_obj_add_event_cb(dfu_btn, settings_dfu_click_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(dfu_btn, settings_dfu_hold_cb, LV_EVENT_LONG_PRESSED, NULL);

    lv_obj_t *dfu_lbl = lv_label_create(dfu_btn);
    lv_obj_set_style_text_font(dfu_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(dfu_lbl, lv_color_hex(0xFF8A80), 0);
    lv_label_set_text(dfu_lbl, "DFU");
    lv_obj_center(dfu_lbl);

    /* ---------------------------------------------------- */
    /* SUB-VIEW 2: Round Power & 5-Day Uptime Projection     */
    /* ---------------------------------------------------- */
    g_set_pwr_view = lv_obj_create(parent);
    lv_obj_set_size(g_set_pwr_view, 240, 240);
    lv_obj_set_pos(g_set_pwr_view, 0, 0);
    lv_obj_set_style_bg_opa(g_set_pwr_view, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_set_pwr_view, 0, 0);
    lv_obj_set_style_pad_all(g_set_pwr_view, 0, 0);
    lv_obj_clear_flag(g_set_pwr_view, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_set_pwr_view, LV_OBJ_FLAG_HIDDEN);

    /* 270-deg Concentric Battery SoC Ring */
    g_pwr_ring = lv_arc_create(g_set_pwr_view);
    lv_obj_set_size(g_pwr_ring, 222, 222);
    lv_obj_center(g_pwr_ring);
    lv_arc_set_bg_angles(g_pwr_ring, 135, 45);
    lv_arc_set_range(g_pwr_ring, 0, 100);
    lv_arc_set_value(g_pwr_ring, 0);
    lv_obj_remove_style(g_pwr_ring, NULL, LV_PART_KNOB);
    lv_obj_set_style_arc_width(g_pwr_ring, 7, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_pwr_ring, 7, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(g_pwr_ring, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(g_pwr_ring, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_pwr_ring, lv_color_hex(0x18253C), LV_PART_MAIN);
    lv_obj_set_style_arc_color(g_pwr_ring, lv_color_hex(0x00E676), LV_PART_INDICATOR);
    lv_obj_clear_flag(g_pwr_ring, LV_OBJ_FLAG_CLICKABLE);

    g_pwr_cap_lbl = lv_label_create(g_set_pwr_view);
    lv_obj_set_style_text_font(g_pwr_cap_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_pwr_cap_lbl, 1, 0);
    lv_obj_set_style_text_color(g_pwr_cap_lbl, lv_color_hex(0x7D8DA9), 0);
    lv_label_set_text(g_pwr_cap_lbl, "EST REMAINING");
    lv_obj_align(g_pwr_cap_lbl, LV_ALIGN_TOP_MID, 0, 54);

    /* Hero Projected Runtime in D-HH:MM format */
    g_pwr_rem_lbl = lv_label_create(g_set_pwr_view);
    lv_obj_set_style_text_font(g_pwr_rem_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(g_pwr_rem_lbl, lv_color_white(), 0);
    lv_label_set_text(g_pwr_rem_lbl, "--:--");
    lv_obj_align(g_pwr_rem_lbl, LV_ALIGN_TOP_MID, 0, 68);

    /* SoC % + 5-Day Rolling Average Drain Rate */
    g_pwr_rate_lbl = lv_label_create(g_set_pwr_view);
    lv_obj_set_style_text_font(g_pwr_rate_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_pwr_rate_lbl, lv_color_hex(0x00E676), 0);
    lv_label_set_text(g_pwr_rate_lbl, "--% | --%/h");
    lv_obj_align(g_pwr_rate_lbl, LV_ALIGN_TOP_MID, 0, 100);

    /* Uptime Since Last Charge Capsule Pill (D-HH:MM) */
    lv_obj_t *up_pill = lv_obj_create(g_set_pwr_view);
    lv_obj_set_size(up_pill, 160, 24);
    lv_obj_align(up_pill, LV_ALIGN_TOP_MID, 0, 120);
    lv_obj_set_style_bg_color(up_pill, lv_color_hex(0x111B2E), 0);
    lv_obj_set_style_bg_opa(up_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(up_pill, lv_color_hex(0x1E2D49), 0);
    lv_obj_set_style_border_width(up_pill, 1, 0);
    lv_obj_set_style_radius(up_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(up_pill, 0, 0);
    lv_obj_clear_flag(up_pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_pwr_up_lbl = lv_label_create(up_pill);
    lv_obj_set_style_text_font(g_pwr_up_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_pwr_up_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(g_pwr_up_lbl, "Up 0-00:00");
    lv_obj_center(g_pwr_up_lbl);

    /* 5-Day Rolling SoC Sparkline (direct RGB565, 128 x 34 px) */
    g_pwr_spark = lv_obj_create(g_set_pwr_view);
    lv_obj_set_size(g_pwr_spark, 128, 34);
    lv_obj_align(g_pwr_spark, LV_ALIGN_TOP_MID, 0, 150);
    lv_obj_set_style_bg_opa(g_pwr_spark, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_pwr_spark, 0, 0);
    lv_obj_set_style_pad_all(g_pwr_spark, 0, 0);
    lv_obj_clear_flag(g_pwr_spark, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_pwr_spark, power_spark_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    lv_obj_t *lbl_5d = lv_label_create(g_set_pwr_view);
    lv_obj_set_style_text_font(lbl_5d, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_5d, lv_color_hex(0x7D8DA9), 0);
    lv_label_set_text(lbl_5d, "5d");
    lv_obj_set_pos(lbl_5d, 58, 186);

    lv_obj_t *lbl_now = lv_label_create(g_set_pwr_view);
    lv_obj_set_style_text_font(lbl_now, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_now, lv_color_hex(0x7D8DA9), 0);
    lv_label_set_text(lbl_now, "Now");
    lv_obj_set_pos(lbl_now, 155, 186);

    /* On-watch firmware version badge tucked into the 270-deg arc's bottom gap */
    lv_obj_t *fw_lbl = lv_label_create(g_set_pwr_view);
    lv_obj_set_style_text_font(fw_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(fw_lbl, lv_color_hex(0x5E728A), 0);
    lv_label_set_text(fw_lbl, "v" XW_FW_VERSION);
    lv_obj_align(fw_lbl, LV_ALIGN_BOTTOM_MID, 0, -20);

    /* Shared Top Segmented Capsule Switcher: [ Config | Power ] nudged down inside live touch zone */
    lv_obj_t *set_trough = lv_obj_create(parent);
    lv_obj_set_size(set_trough, 132, 26);
    lv_obj_align(set_trough, LV_ALIGN_TOP_MID, 0, 26);
    lv_obj_add_style(set_trough, &style_trough, 0);
    lv_obj_clear_flag(set_trough, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(set_trough, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(set_trough, 12);
    lv_obj_add_event_cb(set_trough, set_trough_click_cb, LV_EVENT_CLICKED, NULL);

    g_set_seg_cfg = lv_btn_create(set_trough);
    lv_obj_set_size(g_set_seg_cfg, 63, 20);
    lv_obj_set_pos(g_set_seg_cfg, 2, 2);
    lv_obj_set_style_radius(g_set_seg_cfg, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_set_seg_cfg, 0, 0);
    lv_obj_set_style_shadow_width(g_set_seg_cfg, 0, 0);
    lv_obj_set_style_pad_all(g_set_seg_cfg, 0, 0);
    lv_obj_clear_flag(g_set_seg_cfg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l_cfg = lv_label_create(g_set_seg_cfg);
    lv_obj_set_style_text_font(l_cfg, &lv_font_montserrat_12, 0);
    lv_label_set_text(l_cfg, "Config");
    lv_obj_center(l_cfg);

    g_set_seg_pwr = lv_btn_create(set_trough);
    lv_obj_set_size(g_set_seg_pwr, 63, 20);
    lv_obj_set_pos(g_set_seg_pwr, 65, 2);
    lv_obj_set_style_radius(g_set_seg_pwr, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_set_seg_pwr, 0, 0);
    lv_obj_set_style_shadow_width(g_set_seg_pwr, 0, 0);
    lv_obj_set_style_pad_all(g_set_seg_pwr, 0, 0);
    lv_obj_clear_flag(g_set_seg_pwr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l_pwr = lv_label_create(g_set_seg_pwr);
    lv_obj_set_style_text_font(l_pwr, &lv_font_montserrat_12, 0);
    lv_label_set_text(l_pwr, "Power");
    lv_obj_center(l_pwr);

    set_seg_active(g_set_seg_cfg, true, 0x33FF9E, 0x00C86B);
    set_seg_active(g_set_seg_pwr, false, 0, 0);

    add_return_chevron(parent, 0x00FF88, LV_SYMBOL_RIGHT);
}

static void ui_refresh_power(void) {
    power_track_get_summary(&g_pwr_snap);

    if (g_pwr_ring) {
        lv_arc_set_value(g_pwr_ring, g_pwr_snap.soc_pct);
        lv_color_t ring_col;
        if (g_pwr_snap.vbus_active) {
            ring_col = lv_color_hex(0x00E5FF);
        } else if (g_pwr_snap.soc_pct > 40U) {
            ring_col = lv_color_hex(0x00E676);
        } else if (g_pwr_snap.soc_pct > 20U) {
            ring_col = lv_color_hex(0xFFB300);
        } else {
            ring_col = lv_color_hex(0xFF5252);
        }
        lv_obj_set_style_arc_color(g_pwr_ring, ring_col, LV_PART_INDICATOR);
    }

    if (g_pwr_cap_lbl) {
        if (g_pwr_snap.vbus_active) {
            lv_label_set_text(g_pwr_cap_lbl, g_pwr_snap.charging ? "USB CHARGING" : "USB FULL");
        } else {
            lv_label_set_text(g_pwr_cap_lbl, g_pwr_snap.is_estimate ? "EST REMAINING" : "5D REMAINING");
        }
    }

    if (g_pwr_rem_lbl) {
        char rbuf[24];
        if (g_pwr_snap.vbus_active) {
            bool full = power_track_is_full();
            if (full) {
                snprintf(rbuf, sizeof(rbuf), LV_SYMBOL_CHARGE " FULL");
                lv_obj_set_style_text_color(g_pwr_rem_lbl, lv_color_hex(0x00E676), 0);
            } else {
                snprintf(rbuf, sizeof(rbuf), LV_SYMBOL_CHARGE " %u%%", g_pwr_snap.soc_pct);
                lv_obj_set_style_text_color(g_pwr_rem_lbl, lv_color_hex(0x00E5FF), 0);
            }
        } else {
            power_format_d_hhmm(g_pwr_snap.rem_min, rbuf, sizeof(rbuf));
            lv_obj_set_style_text_color(g_pwr_rem_lbl, lv_color_white(), 0);
        }
        lv_label_set_text(g_pwr_rem_lbl, rbuf);
    }

    if (g_pwr_rate_lbl) {
        char buf[36];
        uint16_t r = g_pwr_snap.avg_rate_x100;
        if (g_pwr_snap.vbus_active) {
            bool full = power_track_is_full();
            snprintf(buf, sizeof(buf), "%u.%02uV | %s",
                     g_pwr_snap.batt_mv / 1000U,
                     (g_pwr_snap.batt_mv % 1000U) / 10U,
                     full ? "Charged" : "Charging");
            lv_obj_set_style_text_color(g_pwr_rate_lbl,
                full ? lv_color_hex(0x00E676) : lv_color_hex(0x00E5FF), 0);
        } else {
            snprintf(buf, sizeof(buf), "%u%% | %s%u.%02u%%/h",
                     g_pwr_snap.soc_pct,
                     g_pwr_snap.is_estimate ? "~" : "",
                     r / 100U, r % 100U);
            lv_obj_set_style_text_color(g_pwr_rate_lbl,
                g_pwr_snap.soc_pct > 20U ? lv_color_hex(0x00E676) : lv_color_hex(0xFF8A80), 0);
        }
        lv_label_set_text(g_pwr_rate_lbl, buf);
    }

    if (g_pwr_up_lbl) {
        char up_str[16];
        char buf[36];
        power_format_d_hhmm(g_pwr_snap.uptime_min, up_str, sizeof(up_str));
        uint32_t vh = g_pwr_snap.valid_batt_min / 60U;
        if (vh >= 24U) {
            snprintf(buf, sizeof(buf), "Up %s | %ud", up_str, vh / 24U);
        } else if (vh > 0U) {
            snprintf(buf, sizeof(buf), "Up %s | %uh", up_str, vh);
        } else {
            snprintf(buf, sizeof(buf), "Up %s", up_str);
        }
        lv_label_set_text(g_pwr_up_lbl, buf);
    }

    if (g_pwr_spark && g_set_show_power) {
        lv_obj_invalidate(g_pwr_spark);
    }
}

void ui_refresh_settings(void) {
    uint32_t cur_timeout = ws_get_sleep_timeout_sec();
    for (int i = 0; i < 4; i++) {
        set_seg_active(g_btn_timeout[i], cur_timeout == timeout_vals[i], 0x26ECFF, 0x00B8D4);
    }

    uint8_t cur_bright = ws_get_brightness_pct();
    for (int i = 0; i < 4; i++) {
        set_seg_active(g_btn_bright[i], cur_bright == bright_vals[i], 0x33FF9E, 0x00C86B);
    }

    if (g_lbl_format) {
        bool is_12h = ws_get_time_format_12h();
        lv_label_set_text(g_lbl_format, is_12h ? "12H" : "24H");
    }

    if (g_lbl_wrist && g_btn_wrist) {
        bool en = ws_get_wrist_wake_en();
        lv_label_set_text(g_lbl_wrist, "Wake");
        if (en) {
            lv_obj_set_style_bg_color(g_btn_wrist, lv_color_hex(0x16382C), 0);
            lv_obj_set_style_bg_grad_color(g_btn_wrist, lv_color_hex(0x0E251D), 0);
            lv_obj_set_style_border_color(g_btn_wrist, lv_color_hex(0x00E676), 0);
            lv_obj_set_style_text_color(g_lbl_wrist, lv_color_hex(0x33FF9E), 0);
        } else {
            lv_obj_remove_local_style_prop(g_btn_wrist, LV_STYLE_BG_COLOR, 0);
            lv_obj_remove_local_style_prop(g_btn_wrist, LV_STYLE_BG_GRAD_COLOR, 0);
            lv_obj_set_style_border_color(g_btn_wrist, lv_color_hex(0x2C446B), 0);
            lv_obj_set_style_text_color(g_lbl_wrist, lv_color_hex(0x9AA8C2), 0);
        }
    }

    if (g_lbl_ble && g_btn_ble) {
        bool ble_en = ws_get_ble_enabled();
        lv_label_set_text(g_lbl_ble, ble_en ? LV_SYMBOL_BLUETOOTH " ON" : LV_SYMBOL_BLUETOOTH " OFF");
        if (ble_en) {
            lv_obj_set_style_bg_color(g_btn_ble, lv_color_hex(0x102A3A), 0);
            lv_obj_set_style_bg_grad_color(g_btn_ble, lv_color_hex(0x0A1C28), 0);
            lv_obj_set_style_border_color(g_btn_ble, lv_color_hex(0x00E5FF), 0);
            lv_obj_set_style_text_color(g_lbl_ble, lv_color_hex(0x26ECFF), 0);
        } else {
            lv_obj_set_style_bg_color(g_btn_ble, lv_color_hex(0x2A1419), 0);
            lv_obj_set_style_bg_grad_color(g_btn_ble, lv_color_hex(0x1A0C10), 0);
            lv_obj_set_style_border_color(g_btn_ble, lv_color_hex(0x6E2C35), 0);
            lv_obj_set_style_text_color(g_lbl_ble, lv_color_hex(0xFF8A80), 0);
        }
    }

    if (g_lbl_settings_info) {
        watch_state_t s;
        ws_get(&s);
        char buf[32];
        snprintf(buf, sizeof(buf), "%u.%02uV | %u%%",
                 s.batt_mv / 1000U, (s.batt_mv % 1000U) / 10U, s.batt_pct);
        lv_label_set_text(g_lbl_settings_info, buf);
    }

    if (g_set_show_power) {
        ui_refresh_power();
    }
}

/* ============================================================================== */
/* RIGHT DRAWER: ZeppOS-Style Curved App Launcher + Lazy-Mounted Applet Host      */
/* ============================================================================== */

static const uint32_t g_app_colors[LAUNCHER_APP_COUNT] = {
    0x00E5FF, /* 0: Weather */
    0xFF5252, /* 1: Heart Rate */
    0x29B6F6, /* 2: SpO2 */
    0xFF7043, /* 3: Alarms */
    0x26C6DA, /* 4: Timer */
    0x42A5F5, /* 5: Calendar */
    0x9D8CFF, /* 6: Media */
    0x00E676, /* 7: Find Phone */
    0xFFB300, /* 8: Faces & Style */
    0x26ECFF, /* 9: Slot & SD */
    0xFF4081, /* 10: Photos */
    0x1DE9B6, /* 11: Notes */
};

static const uint32_t g_app_icon_bgs[LAUNCHER_APP_COUNT] = {
    0x0E2E3F, /* Weather */
    0x3A141A, /* Heart Rate */
    0x0F2B3D, /* SpO2 */
    0x381D14, /* Alarms */
    0x0E2D36, /* Timer */
    0x10263D, /* Calendar */
    0x221C42, /* Media */
    0x103125, /* Find Phone */
    0x33250E, /* Faces & Style */
    0x102A3A, /* Slot & SD */
    0x361426, /* Photos */
    0x0E302C, /* Notes */
};

static const char *const g_app_names[LAUNCHER_APP_COUNT] = {
    "Weather",
    "Heart Rate",
    "SpO2",
    "Alarms",
    "Timer",
    "Calendar",
    "Media",
    "Find Phone",
    "Faces & Style",
    "Slot & SD",
    "Photos",
    "Notes",
};

static const char *const g_app_icons[LAUNCHER_APP_COUNT] = {
    NULL,             /* Weather: custom crisp mini sun */
    NULL,             /* Heart Rate: custom crisp heart */
    NULL,             /* SpO2: custom crisp droplet */
    LV_SYMBOL_BELL,   /* Alarms */
    NULL,             /* Timer: custom crisp mini stopwatch */
    LV_SYMBOL_LIST,   /* Calendar */
    LV_SYMBOL_AUDIO,  /* Media */
    LV_SYMBOL_GPS,    /* Find Phone */
    NULL,             /* Faces & Style: custom crisp mini dial */
    LV_SYMBOL_SD_CARD,/* Slot & SD */
    LV_SYMBOL_IMAGE,  /* Photos */
    LV_SYMBOL_FILE,   /* Notes */
};

/* Pure-integer Kelvin -> Fahrenheit / Celsius helpers (Imperial default, zero FPU) */
static int16_t temp_k_to_disp(int16_t k, bool metric) {
    int32_t c = (int32_t)k - 273;
    if (metric) {
        return (int16_t)c;
    }
    int32_t num = c * 9;
    int32_t f = ((num >= 0) ? (num + 2) : (num - 2)) / 5 + 32;
    return (int16_t)f;
}

static uint16_t wind_kph_to_disp(uint16_t kph, bool metric) {
    if (metric) return kph;
    return (uint16_t)(((uint32_t)kph * 62U + 50U) / 100U);
}

static void add_applet_close_chevron(lv_obj_t *parent, uint32_t accent_hex);

static void applet_close_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    if (g_touch_was_drag || ui_is_sliding()) return;
    usonic_play_pattern(USONIC_PAT_CLICK);
    applet_close();
}

static void add_applet_close_chevron(lv_obj_t *parent, uint32_t accent_hex) {
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 30, 30);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_set_ext_click_area(btn, 14);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x142036), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_70, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_style(btn, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn, applet_close_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(accent_hex), 0);
    lv_label_set_text(lbl, LV_SYMBOL_LEFT);
    lv_obj_center(lbl);
}

static void add_applet_backdrop(lv_obj_t *parent, uint32_t accent_hex) {
    static drawer_rim_cfg_t app_rim_cfg;
    app_rim_cfg.accent = lv_color_hex(accent_hex);
    app_rim_cfg.start_deg = 248;
    app_rim_cfg.end_deg = 292;

    lv_obj_t *rim = lv_obj_create(parent);
    lv_obj_set_size(rim, 240, 240);
    lv_obj_center(rim);
    lv_obj_set_style_bg_opa(rim, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(rim, 0, 0);
    lv_obj_set_style_border_width(rim, 0, 0);
    lv_obj_set_style_pad_all(rim, 0, 0);
    lv_obj_clear_flag(rim, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(rim, drawer_cover_cb, LV_EVENT_COVER_CHECK, NULL);
    lv_obj_add_event_cb(rim, drawer_rim_draw_cb, LV_EVENT_DRAW_MAIN, &app_rim_cfg);
}

/* Custom mini sun / mini watch-dial glyphs for the circular launcher medallions */
static void launcher_medallion_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    uintptr_t idx = (uintptr_t)lv_event_get_user_data(e);
    if (!obj || !draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area) return;

    const lv_area_t *clip = draw_ctx->clip_area;
    lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
    lv_color_t *buf = (lv_color_t *)draw_ctx->buf;
    int16_t bx = draw_ctx->buf_area->x1, by = draw_ctx->buf_area->y1;
    int16_t cx = (int16_t)((obj->coords.x1 + obj->coords.x2) / 2);
    int16_t cy = (int16_t)((obj->coords.y1 + obj->coords.y2) / 2);

    applet_id_t app = (idx < LAUNCHER_APP_COUNT) ? g_app_ids[idx] : APPLET_NONE;
    if (app == APPLET_WEATHER) {
        /* Weather: crisp glowing sun disk + 8 rays */
        lv_color_t sun = lv_color_hex(0xFFD54F);
        for (int16_t dy = -4; dy <= 4; dy++) {
            for (int16_t dx = -4; dx <= 4; dx++) {
                if (dx * dx + dy * dy <= 18) {
                    plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx + dx), (int16_t)(cy + dy), sun);
                }
            }
        }
        static const int8_t rx[8] = {0, 0, -7, 7, -5, 5, -5, 5};
        static const int8_t ry[8] = {-7, 7, 0, 0, -5, -5, 5, 5};
        for (int i = 0; i < 8; i++) {
            plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx + rx[i]), (int16_t)(cy + ry[i]), sun);
            plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx + rx[i] + (rx[i] > 0 ? 1 : (rx[i] < 0 ? -1 : 0))),
                         (int16_t)(cy + ry[i] + (ry[i] > 0 ? 1 : (ry[i] < 0 ? -1 : 0))), sun);
        }
    } else if (app == APPLET_HR) {
        /* Heart Rate: crisp crimson heart glyph */
        lv_color_t hc = lv_color_hex(0xFF5252);
        for (int16_t dy = -5; dy <= 6; dy++) {
            for (int16_t dx = -6; dx <= 6; dx++) {
                bool l = ((dx + 3) * (dx + 3) + (dy + 2) * (dy + 2) <= 10);
                bool r = ((dx - 3) * (dx - 3) + (dy + 2) * (dy + 2) <= 10);
                bool b = (dy >= -1 && dy <= 6 && abs(dx) <= (6 - dy));
                if (l || r || b) {
                    plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx + dx), (int16_t)(cy + dy), hc);
                }
            }
        }
    } else if (app == APPLET_SPO2) {
        /* SpO2: crisp sky-blue water/O2 droplet */
        lv_color_t dc = lv_color_hex(0x29B6F6);
        for (int16_t dy = -6; dy <= 6; dy++) {
            for (int16_t dx = -5; dx <= 5; dx++) {
                bool bulb = (dy >= 0 && dx * dx + (dy - 1) * (dy - 1) <= 25);
                bool tip = (dy < 0 && dy >= -6 && abs(dx) <= ((dy + 6) * 4) / 6);
                if (bulb || tip) {
                    plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx + dx), (int16_t)(cy + dy), dc);
                }
            }
        }
        plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx - 2), (int16_t)(cy + 2), lv_color_white());
        plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx - 2), (int16_t)(cy + 3), lv_color_white());
    } else if (app == APPLET_TIMER) {
        /* Timer: crisp circular stopwatch case + top crown + diagonal sweep hand */
        lv_color_t cy_col = lv_color_hex(0x26C6DA);
        draw_circle_1px(draw_ctx, cx, (int16_t)(cy + 1), 6, cy_col);
        for (int16_t dx = -2; dx <= 2; dx++) {
            plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx + dx), (int16_t)(cy - 7), cy_col);
        }
        plot_px_clip(buf, stride, bx, by, clip, cx, (int16_t)(cy - 6), cy_col);
        for (int16_t k = 0; k <= 4; k++) {
            plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx + k), (int16_t)(cy + 1 - k), lv_color_white());
        }
    } else if (app == APPLET_FACES) {
        /* Watch Faces: crisp circular dial + 12:20 hands */
        lv_color_t am = lv_color_hex(0xFFB300);
        draw_circle_1px(draw_ctx, cx, cy, 7, am);
        for (int16_t dy = -5; dy <= 0; dy++) {
            plot_px_clip(buf, stride, bx, by, clip, cx, (int16_t)(cy + dy), lv_color_white());
        }
        for (int16_t dx = 0; dx <= 4; dx++) {
            plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx + dx), (int16_t)(cy + dx / 2), am);
        }
    }
}

/* ---------- APPLET 1: WEATHER ---------- */
static void wx_icon_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area) return;

    const lv_area_t *clip = draw_ctx->clip_area;
    lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
    lv_color_t *buf = (lv_color_t *)draw_ctx->buf;
    int16_t bx = draw_ctx->buf_area->x1, by = draw_ctx->buf_area->y1;
    int16_t cx = (int16_t)((obj->coords.x1 + obj->coords.x2) / 2);
    int16_t cy = (int16_t)((obj->coords.y1 + obj->coords.y2) / 2);

    bool is_rain  = (g_wx_icon_code >= 200U && g_wx_icon_code < 600U);
    bool is_cloud = (g_wx_icon_code >= 600U && g_wx_icon_code != 800U);

    if (!is_rain) {
        /* Sun disk (offset upper-left when partly cloudy) */
        int16_t sx = is_cloud ? (int16_t)(cx - 5) : cx;
        int16_t sy = is_cloud ? (int16_t)(cy - 4) : cy;
        int16_t sr = is_cloud ? 7 : 9;
        lv_color_t sun = lv_color_hex(0xFFD54F);
        for (int16_t dy = -sr; dy <= sr; dy++) {
            for (int16_t dx = -sr; dx <= sr; dx++) {
                if (dx * dx + dy * dy <= sr * sr) {
                    plot_px_clip(buf, stride, bx, by, clip, (int16_t)(sx + dx), (int16_t)(sy + dy), sun);
                }
            }
        }
        if (!is_cloud) {
            for (int16_t k = 12; k <= 15; k++) {
                plot_px_clip(buf, stride, bx, by, clip, sx, (int16_t)(sy - k), sun);
                plot_px_clip(buf, stride, bx, by, clip, sx, (int16_t)(sy + k), sun);
                plot_px_clip(buf, stride, bx, by, clip, (int16_t)(sx - k), sy, sun);
                plot_px_clip(buf, stride, bx, by, clip, (int16_t)(sx + k), sy, sun);
                int16_t d = (int16_t)((k * 7) / 10);
                plot_px_clip(buf, stride, bx, by, clip, (int16_t)(sx - d), (int16_t)(sy - d), sun);
                plot_px_clip(buf, stride, bx, by, clip, (int16_t)(sx + d), (int16_t)(sy - d), sun);
                plot_px_clip(buf, stride, bx, by, clip, (int16_t)(sx - d), (int16_t)(sy + d), sun);
                plot_px_clip(buf, stride, bx, by, clip, (int16_t)(sx + d), (int16_t)(sy + d), sun);
            }
        }
    }

    if (is_rain || is_cloud) {
        /* Cloud puff */
        lv_color_t cld = is_rain ? lv_color_hex(0x8FA7C7) : lv_color_hex(0xD4E0F2);
        int16_t cy0 = is_rain ? (int16_t)(cy - 2) : (int16_t)(cy + 3);
        for (int16_t dy = -6; dy <= 5; dy++) {
            for (int16_t dx = -12; dx <= 12; dx++) {
                bool in_base = (dy >= -1 && dy <= 5 && dx >= -11 && dx <= 11);
                bool in_l = ((dx + 5) * (dx + 5) + (dy + 2) * (dy + 2) <= 28);
                bool in_r = ((dx - 4) * (dx - 4) + (dy + 3) * (dy + 3) <= 36);
                if (in_base || in_l || in_r) {
                    plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx + dx), (int16_t)(cy0 + dy), cld);
                }
            }
        }
        if (is_rain) {
            lv_color_t drop = lv_color_hex(0x00E5FF);
            for (int16_t d = 0; d < 3; d++) {
                int16_t rx = (int16_t)(cx - 7 + d * 7);
                for (int16_t k = 0; k < 5; k++) {
                    plot_px_clip(buf, stride, bx, by, clip, (int16_t)(rx - k / 2), (int16_t)(cy0 + 8 + k), drop);
                    plot_px_clip(buf, stride, bx, by, clip, (int16_t)(rx - k / 2 + 1), (int16_t)(cy0 + 8 + k), drop);
                }
            }
        }
    }
}

static void wx_unit_toggle_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    g_wx_metric = !g_wx_metric;
    ui_refresh_weather();
}

void ui_refresh_weather(void) {
    ws_weather_t w;
    ws_get_weather(&w);
    wf_update_weather(&w, g_wx_metric);
    ui_refresh_launcher_subs();
    if (g_active_applet != APPLET_WEATHER || !g_wx_temp_lbl) return;

    if (!w.valid) {
        if (g_wx_loc_lbl)  lv_label_set_text(g_wx_loc_lbl, "WEATHER");
        if (g_wx_temp_lbl) lv_label_set_text(g_wx_temp_lbl, "--");
        if (g_wx_unit_lbl) lv_label_set_text(g_wx_unit_lbl, g_wx_metric ? "C" : "F");
        if (g_wx_cond_lbl) lv_label_set_text(g_wx_cond_lbl, "Waiting for phone sync");
        if (g_wx_hi_lbl)   lv_label_set_text(g_wx_hi_lbl, LV_SYMBOL_UP " --");
        if (g_wx_lo_lbl)   lv_label_set_text(g_wx_lo_lbl, LV_SYMBOL_DOWN " --");
        if (g_wx_hum_lbl)  lv_label_set_text(g_wx_hum_lbl, "--%");
        if (g_wx_rain_lbl) lv_label_set_text(g_wx_rain_lbl, "--%");
        if (g_wx_wind_lbl) lv_label_set_text(g_wx_wind_lbl, "--");
        return;
    }

    g_wx_icon_code = w.code ? w.code : 800U;
    if (g_wx_icon_box) lv_obj_invalidate(g_wx_icon_box);

    if (g_wx_loc_lbl) {
        lv_label_set_text(g_wx_loc_lbl, w.loc[0] ? w.loc : "LOCAL");
    }

    char buf[24];
    snprintf(buf, sizeof(buf), "%d", temp_k_to_disp(w.temp_k, g_wx_metric));
    lv_label_set_text(g_wx_temp_lbl, buf);
    if (g_wx_unit_lbl) {
        lv_label_set_text(g_wx_unit_lbl, g_wx_metric ? "C" : "F");
    }
    if (g_wx_cond_lbl) {
        lv_label_set_text(g_wx_cond_lbl, w.cond[0] ? w.cond : "Synced");
    }
    if (g_wx_hi_lbl) {
        if (w.hi_k > 0) snprintf(buf, sizeof(buf), LV_SYMBOL_UP " %d", temp_k_to_disp(w.hi_k, g_wx_metric));
        else snprintf(buf, sizeof(buf), LV_SYMBOL_UP " --");
        lv_label_set_text(g_wx_hi_lbl, buf);
    }
    if (g_wx_lo_lbl) {
        if (w.lo_k > 0) snprintf(buf, sizeof(buf), LV_SYMBOL_DOWN " %d", temp_k_to_disp(w.lo_k, g_wx_metric));
        else snprintf(buf, sizeof(buf), LV_SYMBOL_DOWN " --");
        lv_label_set_text(g_wx_lo_lbl, buf);
    }
    if (g_wx_hum_lbl) {
        snprintf(buf, sizeof(buf), "%u%%", w.hum);
        lv_label_set_text(g_wx_hum_lbl, buf);
    }
    if (g_wx_rain_lbl) {
        snprintf(buf, sizeof(buf), "%u%%", w.rain);
        lv_label_set_text(g_wx_rain_lbl, buf);
    }
    if (g_wx_wind_lbl) {
        snprintf(buf, sizeof(buf), "%u%s",
                 wind_kph_to_disp(w.wind_kph, g_wx_metric),
                 g_wx_metric ? "k" : "m");
        lv_label_set_text(g_wx_wind_lbl, buf);
    }
}

static void build_weather_applet(lv_obj_t *parent) {
    add_applet_backdrop(parent, 0x00E5FF);

    g_wx_loc_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_wx_loc_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_wx_loc_lbl, 2, 0);
    lv_obj_set_style_text_color(g_wx_loc_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(g_wx_loc_lbl, "WEATHER");
    lv_obj_align(g_wx_loc_lbl, LV_ALIGN_TOP_MID, 0, 22);

    /* Clickable Icon + Temp Hero (tap to toggle F / C) */
    lv_obj_t *hero = lv_btn_create(parent);
    lv_obj_set_size(hero, 152, 50);
    lv_obj_align(hero, LV_ALIGN_TOP_MID, 0, 48);
    lv_obj_set_style_bg_opa(hero, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hero, 0, 0);
    lv_obj_set_style_shadow_width(hero, 0, 0);
    lv_obj_set_style_pad_all(hero, 0, 0);
    lv_obj_add_event_cb(hero, wx_unit_toggle_cb, LV_EVENT_CLICKED, NULL);

    g_wx_icon_box = lv_obj_create(hero);
    lv_obj_set_size(g_wx_icon_box, 38, 38);
    lv_obj_align(g_wx_icon_box, LV_ALIGN_LEFT_MID, 6, 0);
    lv_obj_set_style_bg_opa(g_wx_icon_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_wx_icon_box, 0, 0);
    lv_obj_clear_flag(g_wx_icon_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_wx_icon_box, wx_icon_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    g_wx_temp_lbl = lv_label_create(hero);
    lv_obj_set_style_text_font(g_wx_temp_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(g_wx_temp_lbl, lv_color_white(), 0);
    lv_label_set_text(g_wx_temp_lbl, "--");
    lv_obj_align(g_wx_temp_lbl, LV_ALIGN_CENTER, 10, 0);

    g_wx_unit_lbl = lv_label_create(hero);
    lv_obj_set_style_text_font(g_wx_unit_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_wx_unit_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(g_wx_unit_lbl, "F");
    lv_obj_align(g_wx_unit_lbl, LV_ALIGN_TOP_RIGHT, -16, 8);

    g_wx_cond_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_wx_cond_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_wx_cond_lbl, lv_color_hex(0xD5E0F5), 0);
    lv_obj_set_style_text_align(g_wx_cond_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(g_wx_cond_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_size(g_wx_cond_lbl, 196, 18);
    lv_label_set_text(g_wx_cond_lbl, "Waiting for phone sync");
    lv_obj_align(g_wx_cond_lbl, LV_ALIGN_TOP_MID, 0, 102);

    /* Hi / Lo Capsule */
    lv_obj_t *hilo = lv_obj_create(parent);
    lv_obj_set_size(hilo, 124, 22);
    lv_obj_align(hilo, LV_ALIGN_TOP_MID, 0, 122);
    lv_obj_set_style_bg_color(hilo, lv_color_hex(0x111B2E), 0);
    lv_obj_set_style_bg_opa(hilo, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(hilo, lv_color_hex(0x1E304F), 0);
    lv_obj_set_style_border_width(hilo, 1, 0);
    lv_obj_set_style_radius(hilo, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(hilo, 0, 0);
    lv_obj_clear_flag(hilo, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_wx_hi_lbl = lv_label_create(hilo);
    lv_obj_set_style_text_font(g_wx_hi_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_wx_hi_lbl, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(g_wx_hi_lbl, LV_SYMBOL_UP " --");
    lv_obj_align(g_wx_hi_lbl, LV_ALIGN_LEFT_MID, 14, 0);

    lv_obj_t *sep = lv_obj_create(hilo);
    lv_obj_set_size(sep, 1, 12);
    lv_obj_center(sep);
    lv_obj_set_style_bg_color(sep, lv_color_hex(0x283959), 0);
    lv_obj_set_style_border_width(sep, 0, 0);
    lv_obj_clear_flag(sep, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_wx_lo_lbl = lv_label_create(hilo);
    lv_obj_set_style_text_font(g_wx_lo_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_wx_lo_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(g_wx_lo_lbl, LV_SYMBOL_DOWN " --");
    lv_obj_align(g_wx_lo_lbl, LV_ALIGN_RIGHT_MID, -14, 0);

    /* Three Lower Chord Metric Pills (HUM / RAIN / WIND) */
    static const char *const m_caps[3] = {"HUM", "RAIN", "WIND"};
    static const lv_coord_t m_xs[3] = {34, 93, 152};
    static const lv_coord_t m_ys[3] = {154, 159, 154};
    static const uint32_t m_cols[3] = {0xFFFFFF, 0x00E5FF, 0x00E676};
    lv_obj_t **m_vals[3] = {&g_wx_hum_lbl, &g_wx_rain_lbl, &g_wx_wind_lbl};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *p = lv_obj_create(parent);
        lv_obj_set_size(p, 54, 34);
        lv_obj_set_pos(p, m_xs[i], m_ys[i]);
        lv_obj_set_style_bg_color(p, lv_color_hex(0x0E1729), 0);
        lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(p, lv_color_hex(0x20314F), 0);
        lv_obj_set_style_border_width(p, 1, 0);
        lv_obj_set_style_radius(p, 16, 0);
        lv_obj_set_style_pad_all(p, 0, 0);
        lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *c = lv_label_create(p);
        lv_obj_set_style_text_font(c, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(c, lv_color_hex(0x7D8DA9), 0);
        lv_label_set_text(c, m_caps[i]);
        lv_obj_align(c, LV_ALIGN_TOP_MID, 0, 2);

        *m_vals[i] = lv_label_create(p);
        lv_obj_set_style_text_font(*m_vals[i], &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(*m_vals[i], lv_color_hex(m_cols[i]), 0);
        lv_label_set_text(*m_vals[i], "--");
        lv_obj_align(*m_vals[i], LV_ALIGN_BOTTOM_MID, 0, -2);
    }

    add_applet_close_chevron(parent, 0x00E5FF);
    ui_refresh_weather();
}

/* ---------- APPLET 2: ALARMS (3 NVS-Persisted Slots + Inline HH:MM Editor) ---------- */
static void build_alarms_list_view(lv_obj_t *parent);
static void build_alarm_edit_view(lv_obj_t *parent, uint8_t idx);

static void ui_refresh_alarms_list(void) {
    bool is_12h = ws_get_time_format_12h();
    for (uint8_t i = 0; i < ALARM_COUNT; i++) {
        xw_alarm_t a;
        alarms_get(i, &a);
        if (g_alm_time_lbl[i]) {
            char tbuf[14];
            alarms_format_time(a.hour, a.min, is_12h, tbuf, sizeof(tbuf));
            lv_label_set_text(g_alm_time_lbl[i], tbuf);
            lv_obj_set_style_text_color(g_alm_time_lbl[i],
                a.enabled ? lv_color_white() : lv_color_hex(0x7D8DA9), 0);
        }
        if (g_alm_tag_lbl[i]) {
            lv_label_set_text(g_alm_tag_lbl[i], a.repeat ? "Daily" : "Once");
            lv_obj_set_style_text_color(g_alm_tag_lbl[i],
                a.enabled ? lv_color_hex(0xFFAB91) : lv_color_hex(0x52617A), 0);
        }
        if (g_alm_sw_btn[i] && g_alm_sw_lbl[i]) {
            lv_obj_set_style_bg_color(g_alm_sw_btn[i],
                a.enabled ? lv_color_hex(0xFF7043) : lv_color_hex(0x182238), 0);
            lv_obj_set_style_border_color(g_alm_sw_btn[i],
                a.enabled ? lv_color_hex(0xFFAB91) : lv_color_hex(0x2A3B5C), 0);
            lv_label_set_text(g_alm_sw_lbl[i], a.enabled ? "ON" : "OFF");
            lv_obj_set_style_text_color(g_alm_sw_lbl[i],
                a.enabled ? lv_color_hex(0x0B101D) : lv_color_hex(0x7D8DA9), 0);
        }
    }
}

static void alm_toggle_cb(lv_event_t *e) {
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    (void)alarms_toggle(idx);
    usonic_play_pattern(USONIC_PAT_CLICK);
    ui_refresh_alarms_list();
    ui_refresh_launcher_subs();
}

static void alm_open_edit_cb(lv_event_t *e) {
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (!g_applet_screen || g_active_applet != APPLET_ALARMS) return;
    usonic_play_pattern(USONIC_PAT_CLICK);
    build_alarm_edit_view(g_applet_screen, idx);
}

static void alm_edit_refresh_labels(void) {
    bool is_12h = ws_get_time_format_12h();
    char buf[8];
    if (g_alm_ed_h_lbl) {
        uint8_t h = g_alm_edit_h;
        if (is_12h) {
            h %= 12U;
            if (h == 0U) h = 12U;
            snprintf(buf, sizeof(buf), "%u", h);
        } else {
            snprintf(buf, sizeof(buf), "%02u", h);
        }
        lv_label_set_text(g_alm_ed_h_lbl, buf);
    }
    if (g_alm_ed_m_lbl) {
        snprintf(buf, sizeof(buf), "%02u", g_alm_edit_m);
        lv_label_set_text(g_alm_ed_m_lbl, buf);
    }
    if (g_alm_ed_ampm_lbl) {
        if (is_12h) {
            lv_label_set_text(g_alm_ed_ampm_lbl, (g_alm_edit_h >= 12U) ? "PM" : "AM");
            lv_obj_clear_flag(g_alm_ed_ampm_lbl, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(g_alm_ed_ampm_lbl, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (g_alm_ed_rep_btn && g_alm_ed_rep_lbl) {
        lv_label_set_text(g_alm_ed_rep_lbl, g_alm_edit_rep ? "Daily" : "Once");
        lv_obj_set_style_border_color(g_alm_ed_rep_btn,
            g_alm_edit_rep ? lv_color_hex(0xFFB300) : lv_color_hex(0x2E4366), 0);
        lv_obj_set_style_text_color(g_alm_ed_rep_lbl,
            g_alm_edit_rep ? lv_color_hex(0xFFD54F) : lv_color_hex(0x9AA8C2), 0);
    }
}

static void alm_adj_cb(lv_event_t *e) {
    intptr_t code = (intptr_t)lv_event_get_user_data(e);
    bool is_rep = (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED_REPEAT);
    int step = is_rep ? 5 : 1;
    if (code == 1) {
        g_alm_edit_h = (uint8_t)((g_alm_edit_h + 1U) % 24U);
    } else if (code == -1) {
        g_alm_edit_h = (uint8_t)((g_alm_edit_h + 23U) % 24U);
    } else if (code == 2) {
        g_alm_edit_m = (uint8_t)((g_alm_edit_m + (uint8_t)step) % 60U);
    } else if (code == -2) {
        g_alm_edit_m = (uint8_t)((g_alm_edit_m + 60U - (uint8_t)step) % 60U);
    }
    usonic_play_pattern(USONIC_PAT_CLICK);
    alm_edit_refresh_labels();
}

static void alm_rep_toggle_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    g_alm_edit_rep = !g_alm_edit_rep;
    usonic_play_pattern(USONIC_PAT_CLICK);
    alm_edit_refresh_labels();
}

static void alm_save_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    alarms_set(g_alm_edit_idx, g_alm_edit_h, g_alm_edit_m, true, g_alm_edit_rep);
    usonic_play_pattern(USONIC_PAT_CLICK);
    ui_refresh_launcher_subs();
    if (g_applet_screen && g_active_applet == APPLET_ALARMS) {
        build_alarms_list_view(g_applet_screen);
    }
}

static void alm_test_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    alarms_trigger_test(g_alm_edit_idx);
}

static void alm_back_to_list_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    if (g_applet_screen && g_active_applet == APPLET_ALARMS) {
        build_alarms_list_view(g_applet_screen);
    }
}

static void build_alarm_edit_view(lv_obj_t *parent, uint8_t idx) {
    lv_obj_clean(parent);
    for (uint8_t i = 0; i < ALARM_COUNT; i++) {
        g_alm_time_lbl[i] = g_alm_tag_lbl[i] = g_alm_sw_btn[i] = g_alm_sw_lbl[i] = NULL;
    }
    g_alm_editing = true;
    g_alm_edit_idx = idx;

    xw_alarm_t a;
    alarms_get(idx, &a);
    g_alm_edit_h = a.hour;
    g_alm_edit_m = a.min;
    g_alm_edit_rep = (a.repeat != 0U);

    add_applet_backdrop(parent, 0xFF7043);

    char hdr[16];
    snprintf(hdr, sizeof(hdr), "ALARM #%u", (unsigned)(idx + 1U));
    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(title, 2, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFF7043), 0);
    lv_label_set_text(title, hdr);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 22);

    /* Hour & Minute + / - Steppers */
    static const int16_t col_x[2] = { 56, 134 };
    static const intptr_t up_code[2] = { 1, 2 };
    static const intptr_t dn_code[2] = { -1, -2 };
    for (int c = 0; c < 2; c++) {
        lv_obj_t *bup = lv_btn_create(parent);
        lv_obj_set_size(bup, 50, 28);
        lv_obj_set_pos(bup, col_x[c], 50);
        apply_btn_polish(bup);
        lv_obj_set_style_border_color(bup, lv_color_hex(0x2D4266), 0);
        lv_obj_set_style_border_width(bup, 1, 0);
        lv_obj_set_style_radius(bup, 14, 0);
        lv_obj_set_ext_click_area(bup, 6);
        lv_obj_add_event_cb(bup, alm_adj_cb, LV_EVENT_SHORT_CLICKED, (void *)up_code[c]);
        lv_obj_add_event_cb(bup, alm_adj_cb, LV_EVENT_LONG_PRESSED_REPEAT, (void *)up_code[c]);
        lv_obj_t *lu = lv_label_create(bup);
        lv_obj_set_style_text_font(lu, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(lu, lv_color_hex(0xE8EEF5), 0);
        lv_label_set_text(lu, "+");
        lv_obj_center(lu);

        lv_obj_t *bdn = lv_btn_create(parent);
        lv_obj_set_size(bdn, 50, 28);
        lv_obj_set_pos(bdn, col_x[c], 124);
        apply_btn_polish(bdn);
        lv_obj_set_style_border_color(bdn, lv_color_hex(0x2D4266), 0);
        lv_obj_set_style_border_width(bdn, 1, 0);
        lv_obj_set_style_radius(bdn, 14, 0);
        lv_obj_set_ext_click_area(bdn, 6);
        lv_obj_add_event_cb(bdn, alm_adj_cb, LV_EVENT_SHORT_CLICKED, (void *)dn_code[c]);
        lv_obj_add_event_cb(bdn, alm_adj_cb, LV_EVENT_LONG_PRESSED_REPEAT, (void *)dn_code[c]);
        lv_obj_t *ld = lv_label_create(bdn);
        lv_obj_set_style_text_font(ld, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(ld, lv_color_hex(0xE8EEF5), 0);
        lv_label_set_text(ld, "-");
        lv_obj_center(ld);
    }

    /* Big 28px HH : MM Readout */
    g_alm_ed_h_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_alm_ed_h_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(g_alm_ed_h_lbl, lv_color_white(), 0);
    lv_obj_set_style_text_align(g_alm_ed_h_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(g_alm_ed_h_lbl, 52);
    lv_obj_set_pos(g_alm_ed_h_lbl, 55, 86);

    lv_obj_t *colon = lv_label_create(parent);
    lv_obj_set_style_text_font(colon, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(colon, lv_color_hex(0xFF7043), 0);
    lv_label_set_text(colon, ":");
    lv_obj_align(colon, LV_ALIGN_TOP_MID, 0, 84);

    g_alm_ed_m_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_alm_ed_m_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(g_alm_ed_m_lbl, lv_color_white(), 0);
    lv_obj_set_style_text_align(g_alm_ed_m_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(g_alm_ed_m_lbl, 52);
    lv_obj_set_pos(g_alm_ed_m_lbl, 133, 86);

    g_alm_ed_ampm_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_alm_ed_ampm_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_alm_ed_ampm_lbl, lv_color_hex(0xFFB300), 0);
    lv_obj_set_pos(g_alm_ed_ampm_lbl, 189, 95);

    /* Repeat | Test | Save Row (all placed safely below upper dead crescent) */
    g_alm_ed_rep_btn = lv_btn_create(parent);
    lv_obj_set_size(g_alm_ed_rep_btn, 62, 28);
    lv_obj_set_pos(g_alm_ed_rep_btn, 26, 162);
    apply_btn_polish(g_alm_ed_rep_btn);
    lv_obj_set_style_border_width(g_alm_ed_rep_btn, 1, 0);
    lv_obj_set_style_radius(g_alm_ed_rep_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_event_cb(g_alm_ed_rep_btn, alm_rep_toggle_cb, LV_EVENT_CLICKED, NULL);
    g_alm_ed_rep_lbl = lv_label_create(g_alm_ed_rep_btn);
    lv_obj_set_style_text_font(g_alm_ed_rep_lbl, &lv_font_montserrat_12, 0);
    lv_obj_center(g_alm_ed_rep_lbl);

    lv_obj_t *btn_tst = lv_btn_create(parent);
    lv_obj_set_size(btn_tst, 52, 28);
    lv_obj_set_pos(btn_tst, 94, 162);
    apply_btn_polish(btn_tst);
    lv_obj_set_style_bg_color(btn_tst, lv_color_hex(0x2E1A16), 0);
    lv_obj_set_style_bg_grad_color(btn_tst, lv_color_hex(0x1C0E0C), 0);
    lv_obj_set_style_border_color(btn_tst, lv_color_hex(0xFF7043), 0);
    lv_obj_set_style_border_width(btn_tst, 1, 0);
    lv_obj_set_style_radius(btn_tst, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_event_cb(btn_tst, alm_test_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lt = lv_label_create(btn_tst);
    lv_obj_set_style_text_font(lt, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lt, lv_color_hex(0xFFAB91), 0);
    lv_label_set_text(lt, "Test");
    lv_obj_center(lt);

    lv_obj_t *btn_save = lv_btn_create(parent);
    lv_obj_set_size(btn_save, 62, 28);
    lv_obj_set_pos(btn_save, 152, 162);
    apply_btn_polish(btn_save);
    lv_obj_set_style_bg_color(btn_save, lv_color_hex(0x103626), 0);
    lv_obj_set_style_bg_grad_color(btn_save, lv_color_hex(0x0A2419), 0);
    lv_obj_set_style_border_color(btn_save, lv_color_hex(0x00E676), 0);
    lv_obj_set_style_border_width(btn_save, 1, 0);
    lv_obj_set_style_radius(btn_save, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_event_cb(btn_save, alm_save_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ls = lv_label_create(btn_save);
    lv_obj_set_style_text_font(ls, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(ls, lv_color_hex(0x33FF9E), 0);
    lv_label_set_text(ls, LV_SYMBOL_OK " Save");
    lv_obj_center(ls);

    /* Enlarged bottom chevron returns to Alarm List */
    lv_obj_t *btn_bk = lv_btn_create(parent);
    lv_obj_set_size(btn_bk, 30, 30);
    lv_obj_align(btn_bk, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_bg_color(btn_bk, lv_color_hex(0x162035), 0);
    lv_obj_set_style_bg_opa(btn_bk, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(btn_bk, lv_color_hex(0xFF7043), 0);
    lv_obj_set_style_border_width(btn_bk, 1, 0);
    lv_obj_set_style_radius(btn_bk, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(btn_bk, 0, 0);
    lv_obj_set_style_pad_all(btn_bk, 0, 0);
    lv_obj_set_ext_click_area(btn_bk, 14);
    lv_obj_add_event_cb(btn_bk, alm_back_to_list_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbk = lv_label_create(btn_bk);
    lv_obj_set_style_text_font(lbk, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbk, lv_color_hex(0xFF7043), 0);
    lv_label_set_text(lbk, LV_SYMBOL_LEFT);
    lv_obj_center(lbk);

    alm_edit_refresh_labels();
}

static void build_alarms_list_view(lv_obj_t *parent) {
    lv_obj_clean(parent);
    g_alm_editing = false;
    g_alm_ed_h_lbl = g_alm_ed_m_lbl = g_alm_ed_ampm_lbl = NULL;
    g_alm_ed_rep_btn = g_alm_ed_rep_lbl = NULL;

    add_applet_backdrop(parent, 0xFF7043);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(title, 2, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFF7043), 0);
    lv_label_set_text(title, "ALARMS");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 20);

    static const int16_t row_w[ALARM_COUNT] = { 176, 196, 176 };
    static const int16_t row_y[ALARM_COUNT] = { 46, 94, 142 };

    for (uint8_t i = 0; i < ALARM_COUNT; i++) {
        lv_obj_t *row = lv_obj_create(parent);
        lv_obj_set_size(row, row_w[i], 42);
        lv_obj_align(row, LV_ALIGN_TOP_MID, 0, row_y[i]);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x0E1626), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(0x223352), 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_radius(row, 21, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, alm_open_edit_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        g_alm_time_lbl[i] = lv_label_create(row);
        lv_obj_set_style_text_font(g_alm_time_lbl[i], &lv_font_montserrat_16, 0);
        lv_obj_set_pos(g_alm_time_lbl[i], 14, 5);
        lv_obj_clear_flag(g_alm_time_lbl[i], LV_OBJ_FLAG_CLICKABLE);

        g_alm_tag_lbl[i] = lv_label_create(row);
        lv_obj_set_style_text_font(g_alm_tag_lbl[i], &lv_font_montserrat_12, 0);
        lv_obj_set_pos(g_alm_tag_lbl[i], 15, 23);
        lv_obj_clear_flag(g_alm_tag_lbl[i], LV_OBJ_FLAG_CLICKABLE);

        g_alm_sw_btn[i] = lv_btn_create(row);
        lv_obj_set_size(g_alm_sw_btn[i], 46, 26);
        lv_obj_align(g_alm_sw_btn[i], LV_ALIGN_RIGHT_MID, -8, 0);
        lv_obj_set_style_border_width(g_alm_sw_btn[i], 1, 0);
        lv_obj_set_style_radius(g_alm_sw_btn[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_shadow_width(g_alm_sw_btn[i], 0, 0);
        lv_obj_set_style_pad_all(g_alm_sw_btn[i], 0, 0);
        lv_obj_set_ext_click_area(g_alm_sw_btn[i], 6);
        lv_obj_add_event_cb(g_alm_sw_btn[i], alm_toggle_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        g_alm_sw_lbl[i] = lv_label_create(g_alm_sw_btn[i]);
        lv_obj_set_style_text_font(g_alm_sw_lbl[i], &lv_font_montserrat_12, 0);
        lv_obj_center(g_alm_sw_lbl[i]);
    }

    add_applet_close_chevron(parent, 0xFF7043);
    ui_refresh_alarms_list();
}

static void build_alarms_applet(lv_obj_t *parent) {
    build_alarms_list_view(parent);
}

/* ---------- APPLET 2: MEDIA ---------- */
static void media_cmd_cb(lv_event_t *e) {
    const char *cmd = (const char *)lv_event_get_user_data(e);
    if (!cmd) return;
    usonic_play_pattern(USONIC_PAT_CLICK);
    if (strcmp(cmd, "toggle") == 0) {
        ws_media_t m;
        ws_get_media(&m);
        bool next_play = !m.playing;
        ws_set_media_playing(next_play);
        gadgetbridge_tx_music_cmd(next_play ? "play" : "pause");
    } else if (strcmp(cmd, "volumeup") == 0) {
        if (g_med_vol_pct <= 90U) g_med_vol_pct += 10U;
        else g_med_vol_pct = 100U;
        gadgetbridge_tx_music_cmd("volumeup");
    } else if (strcmp(cmd, "volumedown") == 0) {
        if (g_med_vol_pct >= 10U) g_med_vol_pct -= 10U;
        else g_med_vol_pct = 0U;
        gadgetbridge_tx_music_cmd("volumedown");
    } else {
        gadgetbridge_tx_music_cmd(cmd);
    }
    ui_refresh_media();
}

void ui_refresh_media(void) {
    ws_media_t m;
    ws_get_media(&m);
    wf_update_media(&m);
    ui_refresh_launcher_subs();
    if (g_active_applet != APPLET_MEDIA || !g_med_track_lbl) return;

    if (g_med_state_lbl) {
        lv_label_set_text(g_med_state_lbl, m.playing ? "NOW PLAYING" : "PAUSED");
    }
    if (g_med_track_lbl) {
        lv_label_set_text(g_med_track_lbl, m.track[0] ? m.track : "No Media Info");
    }
    if (g_med_artist_lbl) {
        lv_label_set_text(g_med_artist_lbl, m.artist[0] ? m.artist : "Play on phone");
    }
    if (g_med_play_lbl) {
        lv_label_set_text(g_med_play_lbl, m.playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    }
    if (g_med_vol_arc) {
        lv_arc_set_value(g_med_vol_arc, g_med_vol_pct);
    }
    if (g_med_vol_lbl) {
        char buf[16];
        snprintf(buf, sizeof(buf), "Vol %u%%", g_med_vol_pct);
        lv_label_set_text(g_med_vol_lbl, buf);
    }
}

static void build_media_applet(lv_obj_t *parent) {
    add_applet_backdrop(parent, 0x9D8CFF);

    /* Top 120-deg Volume Arc (210..330) */
    g_med_vol_arc = lv_arc_create(parent);
    lv_obj_set_size(g_med_vol_arc, 218, 218);
    lv_obj_center(g_med_vol_arc);
    lv_arc_set_bg_angles(g_med_vol_arc, 210, 330);
    lv_arc_set_range(g_med_vol_arc, 0, 100);
    lv_arc_set_value(g_med_vol_arc, g_med_vol_pct);
    lv_obj_remove_style(g_med_vol_arc, NULL, LV_PART_KNOB);
    lv_obj_set_style_arc_width(g_med_vol_arc, 5, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_med_vol_arc, 5, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(g_med_vol_arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(g_med_vol_arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_med_vol_arc, lv_color_hex(0x1C2842), LV_PART_MAIN);
    lv_obj_set_style_arc_color(g_med_vol_arc, lv_color_hex(0x9D8CFF), LV_PART_INDICATOR);
    lv_obj_clear_flag(g_med_vol_arc, LV_OBJ_FLAG_CLICKABLE);

    g_med_state_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_med_state_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_med_state_lbl, 1, 0);
    lv_obj_set_style_text_color(g_med_state_lbl, lv_color_hex(0x9D8CFF), 0);
    lv_label_set_text(g_med_state_lbl, "PAUSED");
    lv_obj_align(g_med_state_lbl, LV_ALIGN_TOP_MID, 0, 32);

    g_med_track_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_med_track_lbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(g_med_track_lbl, lv_color_white(), 0);
    lv_obj_set_style_text_align(g_med_track_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(g_med_track_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_size(g_med_track_lbl, 194, 20);
    lv_label_set_text(g_med_track_lbl, "No Media Info");
    lv_obj_align(g_med_track_lbl, LV_ALIGN_TOP_MID, 0, 50);

    g_med_artist_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_med_artist_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_med_artist_lbl, lv_color_hex(0x8D9BB8), 0);
    lv_obj_set_style_text_align(g_med_artist_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(g_med_artist_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_size(g_med_artist_lbl, 180, 16);
    lv_label_set_text(g_med_artist_lbl, "Play on phone");
    lv_obj_align(g_med_artist_lbl, LV_ALIGN_TOP_MID, 0, 72);

    /* Circular Transport Row: Prev | Hero Play/Pause | Next */
    lv_obj_t *btn_prev = lv_btn_create(parent);
    lv_obj_set_size(btn_prev, 40, 40);
    lv_obj_set_pos(btn_prev, 32, 104);
    apply_btn_polish(btn_prev);
    lv_obj_set_style_border_color(btn_prev, lv_color_hex(0x2C3F66), 0);
    lv_obj_set_style_border_width(btn_prev, 1, 0);
    lv_obj_set_style_radius(btn_prev, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_prev, 0, 0);
    lv_obj_add_event_cb(btn_prev, media_cmd_cb, LV_EVENT_CLICKED, (void *)"previous");
    lv_obj_t *lp = lv_label_create(btn_prev);
    lv_obj_set_style_text_font(lp, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lp, lv_color_hex(0xD5E0F5), 0);
    lv_label_set_text(lp, LV_SYMBOL_PREV);
    lv_obj_center(lp);

    lv_obj_t *btn_play = lv_btn_create(parent);
    lv_obj_set_size(btn_play, 58, 58);
    lv_obj_set_pos(btn_play, 91, 95);
    lv_obj_set_style_bg_color(btn_play, lv_color_hex(0xA494FF), 0);
    lv_obj_set_style_bg_grad_color(btn_play, lv_color_hex(0x6B5CE7), 0);
    lv_obj_set_style_bg_grad_dir(btn_play, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(btn_play, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(btn_play, 0, 0);
    lv_obj_set_style_shadow_width(btn_play, 0, 0);
    lv_obj_set_style_radius(btn_play, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_play, 0, 0);
    lv_obj_add_style(btn_play, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn_play, media_cmd_cb, LV_EVENT_CLICKED, (void *)"toggle");
    g_med_play_lbl = lv_label_create(btn_play);
    lv_obj_set_style_text_font(g_med_play_lbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_med_play_lbl, lv_color_hex(0x060812), 0);
    lv_label_set_text(g_med_play_lbl, LV_SYMBOL_PLAY);
    lv_obj_center(g_med_play_lbl);

    lv_obj_t *btn_next = lv_btn_create(parent);
    lv_obj_set_size(btn_next, 40, 40);
    lv_obj_set_pos(btn_next, 168, 104);
    apply_btn_polish(btn_next);
    lv_obj_set_style_border_color(btn_next, lv_color_hex(0x2C3F66), 0);
    lv_obj_set_style_border_width(btn_next, 1, 0);
    lv_obj_set_style_radius(btn_next, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_next, 0, 0);
    lv_obj_add_event_cb(btn_next, media_cmd_cb, LV_EVENT_CLICKED, (void *)"next");
    lv_obj_t *ln = lv_label_create(btn_next);
    lv_obj_set_style_text_font(ln, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(ln, lv_color_hex(0xD5E0F5), 0);
    lv_label_set_text(ln, LV_SYMBOL_NEXT);
    lv_obj_center(ln);

    /* Lower Chord Volume Stepper: [-] Vol 70% [+] */
    lv_obj_t *btn_vdn = lv_btn_create(parent);
    lv_obj_set_size(btn_vdn, 30, 30);
    lv_obj_set_pos(btn_vdn, 48, 164);
    apply_btn_polish(btn_vdn);
    lv_obj_set_style_border_color(btn_vdn, lv_color_hex(0x2C3F66), 0);
    lv_obj_set_style_border_width(btn_vdn, 1, 0);
    lv_obj_set_style_radius(btn_vdn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_vdn, 0, 0);
    lv_obj_add_event_cb(btn_vdn, media_cmd_cb, LV_EVENT_CLICKED, (void *)"volumedown");
    lv_obj_t *lvd = lv_label_create(btn_vdn);
    lv_obj_set_style_text_font(lvd, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lvd, lv_color_hex(0x9D8CFF), 0);
    lv_label_set_text(lvd, LV_SYMBOL_MINUS);
    lv_obj_center(lvd);

    g_med_vol_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_med_vol_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_med_vol_lbl, lv_color_hex(0xB7C4DC), 0);
    lv_label_set_text(g_med_vol_lbl, "Vol 70%");
    lv_obj_align(g_med_vol_lbl, LV_ALIGN_TOP_MID, 0, 172);

    lv_obj_t *btn_vup = lv_btn_create(parent);
    lv_obj_set_size(btn_vup, 30, 30);
    lv_obj_set_pos(btn_vup, 162, 164);
    apply_btn_polish(btn_vup);
    lv_obj_set_style_border_color(btn_vup, lv_color_hex(0x2C3F66), 0);
    lv_obj_set_style_border_width(btn_vup, 1, 0);
    lv_obj_set_style_radius(btn_vup, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_vup, 0, 0);
    lv_obj_add_event_cb(btn_vup, media_cmd_cb, LV_EVENT_CLICKED, (void *)"volumeup");
    lv_obj_t *lvu = lv_label_create(btn_vup);
    lv_obj_set_style_text_font(lvu, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lvu, lv_color_hex(0x9D8CFF), 0);
    lv_label_set_text(lvu, LV_SYMBOL_PLUS);
    lv_obj_center(lvu);

    add_applet_close_chevron(parent, 0x9D8CFF);
    ui_refresh_media();
}

/* ---------- APPLET 3: FIND PHONE ---------- */
static void refresh_find_phone_ui(void) {
    if (g_active_applet != APPLET_FIND_PHONE || !g_fp_btn) return;
    watch_state_t s;
    ws_get(&s);

    if (g_find_ringing) {
        lv_obj_set_style_bg_color(g_fp_btn, lv_color_hex(0x381620), 0);
        lv_obj_set_style_bg_grad_color(g_fp_btn, lv_color_hex(0x230D14), 0);
        lv_obj_set_style_border_color(g_fp_btn, lv_color_hex(0xFF5252), 0);
        if (g_fp_icon_lbl) {
            lv_label_set_text(g_fp_icon_lbl, LV_SYMBOL_STOP);
            lv_obj_set_style_text_color(g_fp_icon_lbl, lv_color_hex(0xFF8A80), 0);
        }
        if (g_fp_lbl) {
            lv_label_set_text(g_fp_lbl, "STOP");
            lv_obj_set_style_text_color(g_fp_lbl, lv_color_hex(0xFF8A80), 0);
        }
        if (g_fp_status_lbl) {
            lv_label_set_text(g_fp_status_lbl, "Ringing phone...");
            lv_obj_set_style_text_color(g_fp_status_lbl, lv_color_hex(0x33FF9E), 0);
        }
    } else {
        lv_obj_set_style_bg_color(g_fp_btn, lv_color_hex(0x33FF9E), 0);
        lv_obj_set_style_bg_grad_color(g_fp_btn, lv_color_hex(0x00C86B), 0);
        lv_obj_set_style_border_color(g_fp_btn, lv_color_hex(0x78FFBE), 0);
        if (g_fp_icon_lbl) {
            lv_label_set_text(g_fp_icon_lbl, LV_SYMBOL_BELL);
            lv_obj_set_style_text_color(g_fp_icon_lbl, lv_color_hex(0x050810), 0);
        }
        if (g_fp_lbl) {
            lv_label_set_text(g_fp_lbl, "RING");
            lv_obj_set_style_text_color(g_fp_lbl, lv_color_hex(0x050810), 0);
        }
        if (g_fp_status_lbl) {
            lv_label_set_text(g_fp_status_lbl, s.ble_connected ? "BLE Connected - Ready" : "Phone Not Connected");
            lv_obj_set_style_text_color(g_fp_status_lbl,
                s.ble_connected ? lv_color_hex(0x8A9BB8) : lv_color_hex(0xFFB300), 0);
        }
    }
}

static void find_phone_toggle_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    g_find_ringing = !g_find_ringing;
    gadgetbridge_tx_find_phone(g_find_ringing);
    refresh_find_phone_ui();
    ui_refresh_launcher_subs();
}

static void build_find_phone_applet(lv_obj_t *parent) {
    add_applet_backdrop(parent, 0x00E676);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(title, 2, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x00E676), 0);
    lv_label_set_text(title, "FIND PHONE");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 24);

    /* Decorative subtle concentric radar ring */
    lv_obj_t *halo = lv_obj_create(parent);
    lv_obj_set_size(halo, 118, 118);
    lv_obj_align(halo, LV_ALIGN_CENTER, 0, -4);
    lv_obj_set_style_bg_opa(halo, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(halo, lv_color_hex(0x183A2E), 0);
    lv_obj_set_style_border_width(halo, 2, 0);
    lv_obj_set_style_radius(halo, LV_RADIUS_CIRCLE, 0);
    lv_obj_clear_flag(halo, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_fp_btn = lv_btn_create(parent);
    lv_obj_set_size(g_fp_btn, 84, 84);
    lv_obj_align(g_fp_btn, LV_ALIGN_CENTER, 0, -4);
    lv_obj_set_style_bg_opa(g_fp_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_grad_dir(g_fp_btn, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_border_width(g_fp_btn, 2, 0);
    lv_obj_set_style_shadow_width(g_fp_btn, 0, 0);
    lv_obj_set_style_radius(g_fp_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_fp_btn, 0, 0);
    lv_obj_add_style(g_fp_btn, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(g_fp_btn, find_phone_toggle_cb, LV_EVENT_CLICKED, NULL);

    g_fp_icon_lbl = lv_label_create(g_fp_btn);
    lv_obj_set_style_text_font(g_fp_icon_lbl, &lv_font_montserrat_20, 0);
    lv_obj_align(g_fp_icon_lbl, LV_ALIGN_TOP_MID, 0, 16);

    g_fp_lbl = lv_label_create(g_fp_btn);
    lv_obj_set_style_text_font(g_fp_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_fp_lbl, 1, 0);
    lv_obj_align(g_fp_lbl, LV_ALIGN_BOTTOM_MID, 0, -16);

    g_fp_status_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_fp_status_lbl, &lv_font_montserrat_12, 0);
    lv_obj_align(g_fp_status_lbl, LV_ALIGN_TOP_MID, 0, 176);

    add_applet_close_chevron(parent, 0x00E676);
    refresh_find_phone_ui();
}

/* ---------- APPLET 6: FACES & STYLE (Face, Accent Theme, Night Red, Dual TZ) ---------- */
static void face_select_cb(lv_event_t *e) {
    uintptr_t face_id = (uintptr_t)lv_event_get_user_data(e);
    if (face_id < WF_COUNT) {
        usonic_play_pattern(USONIC_PAT_CLICK);
        wf_set_face((uint8_t)face_id);
        ui_refresh_face_buttons(wf_get_face());
    }
}

static void accent_select_cb(lv_event_t *e) {
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    ws_set_accent_theme(idx);
    wf_refresh_style();
    ui_refresh_face_buttons(wf_get_face());
}

static void nred_trough_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    int idx = trough_hit_idx(obj, 3);
    usonic_play_pattern(USONIC_PAT_CLICK);
    ws_set_night_red_mode((uint8_t)idx);
    ui_refresh_style();
}

static void dual_tz_step_cb(lv_event_t *e) {
    int8_t delta = (int8_t)(intptr_t)lv_event_get_user_data(e);
    int8_t cur = ws_get_dual_tz_offset_h();
    int8_t next = (int8_t)(cur + delta);
    if (next < -12) next = -12;
    if (next > 12) next = 12;
    if (next != cur) {
        usonic_play_pattern(USONIC_PAT_CLICK);
        ws_set_dual_tz_offset_h(next);
        wf_refresh_style();
        ui_refresh_face_buttons(wf_get_face());
    }
}

static void ui_refresh_face_buttons(uint8_t active_face) {
    ui_refresh_launcher_subs();
    uint32_t acc_hex = wf_get_accent_hex(ws_get_accent_theme());
    for (uint8_t i = 0; i < WF_COUNT; i++) {
        lv_obj_t *btn = g_btn_faces[i];
        if (!btn) continue;
        bool act = (i == active_face);
        lv_obj_set_style_bg_color(btn, act ? lv_color_hex(0x241E12) : lv_color_hex(0x111A2C), 0);
        lv_obj_set_style_bg_grad_color(btn, act ? lv_color_hex(0x18130B) : lv_color_hex(0x0C1322), 0);
        lv_obj_set_style_border_color(btn, act ? lv_color_hex(acc_hex) : lv_color_hex(0x263858), 0);
        lv_obj_set_style_border_width(btn, act ? 2 : 1, 0);
        lv_obj_t *ch = lv_obj_get_child(btn, 0);
        if (ch) {
            lv_obj_set_style_text_color(ch, act ? lv_color_hex(acc_hex) : lv_color_hex(0x9AA8C2), 0);
        }
    }

    uint8_t cur_acc = ws_get_accent_theme();
    for (uint8_t i = 0; i < 5U; i++) {
        if (!g_btn_accents[i]) continue;
        bool sel = (i == cur_acc);
        lv_obj_set_style_border_color(g_btn_accents[i], sel ? lv_color_white() : lv_color_hex(0x1E2C47), 0);
        lv_obj_set_style_border_width(g_btn_accents[i], sel ? 2 : 1, 0);
    }

    uint8_t cur_nr = ws_get_night_red_mode();
    for (uint8_t i = 0; i < 3U; i++) {
        set_seg_active(g_btn_nred[i], i == cur_nr,
                       (i == 0U) ? 0x26ECFF : 0xFF5252,
                       (i == 0U) ? 0x00B8D4 : 0xB71C1C);
    }

    if (g_lbl_tz_val) {
        int8_t tz = ws_get_dual_tz_offset_h();
        char buf[20];
        if (tz == 0) {
            snprintf(buf, sizeof(buf), "Dual TZ: Off");
        } else {
            snprintf(buf, sizeof(buf), "Dual TZ: %+dh", (int)tz);
        }
        lv_label_set_text(g_lbl_tz_val, buf);
    }
}

void ui_refresh_style(void) {
    wf_refresh_style();
    if (g_notif_badge_dot) {
        watch_state_t s;
        ws_get(&s);
        lv_obj_set_style_bg_color(g_notif_badge_dot,
            ws_is_night_red_active(&s) ? lv_color_hex(0xFF2828) : lv_color_hex(0x00E5FF), 0);
    }
    if (g_active_applet == APPLET_FACES) {
        ui_refresh_face_buttons(wf_get_face());
    } else {
        ui_refresh_launcher_subs();
    }
}

static void build_faces_applet(lv_obj_t *parent) {
    add_applet_backdrop(parent, 0xFFB300);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(title, 2, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(title, "FACES & STYLE");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 20);

    /* Row 1: 3 Compact Face Selector Pills (Pilot | Digital | Orbital) */
    static const lv_coord_t face_xs[WF_COUNT] = {24, 90, 156};
    for (uint8_t i = 0; i < WF_COUNT; i++) {
        g_btn_faces[i] = lv_btn_create(parent);
        lv_obj_set_size(g_btn_faces[i], 60, 32);
        lv_obj_set_pos(g_btn_faces[i], face_xs[i], 46);
        lv_obj_set_style_bg_opa(g_btn_faces[i], LV_OPA_COVER, 0);
        lv_obj_set_style_bg_grad_dir(g_btn_faces[i], LV_GRAD_DIR_VER, 0);
        lv_obj_set_style_shadow_width(g_btn_faces[i], 0, 0);
        lv_obj_set_style_radius(g_btn_faces[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(g_btn_faces[i], 0, 0);
        lv_obj_add_style(g_btn_faces[i], &style_btn_pressed, LV_STATE_PRESSED);
        lv_obj_add_event_cb(g_btn_faces[i], face_select_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *l = lv_label_create(g_btn_faces[i]);
        lv_label_set_text(l, wf_get_face_name(i));
        lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
        lv_obj_center(l);
    }

    /* Row 2: 5 Accent Theme Color Dots (Cyan, Amber, Emerald, Crimson, Ice) */
    for (uint8_t i = 0; i < 5U; i++) {
        g_btn_accents[i] = lv_btn_create(parent);
        lv_obj_set_size(g_btn_accents[i], 26, 26);
        lv_obj_set_pos(g_btn_accents[i], 35 + i * 36, 88);
        lv_obj_set_ext_click_area(g_btn_accents[i], 5);
        lv_obj_set_style_bg_color(g_btn_accents[i], lv_color_hex(wf_get_accent_hex(i)), 0);
        lv_obj_set_style_bg_opa(g_btn_accents[i], LV_OPA_COVER, 0);
        lv_obj_set_style_shadow_width(g_btn_accents[i], 0, 0);
        lv_obj_set_style_radius(g_btn_accents[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(g_btn_accents[i], 0, 0);
        lv_obj_add_event_cb(g_btn_accents[i], accent_select_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
    }

    /* Row 3: Night-Time Red-Light Mode [ Off | Auto | Red ] */
    lv_obj_t *nr_trough = lv_obj_create(parent);
    lv_obj_set_size(nr_trough, 174, 26);
    lv_obj_align(nr_trough, LV_ALIGN_TOP_MID, 0, 124);
    lv_obj_add_style(nr_trough, &style_trough, 0);
    lv_obj_clear_flag(nr_trough, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(nr_trough, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(nr_trough, 6);
    lv_obj_add_event_cb(nr_trough, nred_trough_cb, LV_EVENT_CLICKED, NULL);

    static const char *const nr_lbls[3] = {"Red Off", "Auto", "Red On"};
    for (uint8_t i = 0; i < 3U; i++) {
        g_btn_nred[i] = lv_btn_create(nr_trough);
        lv_obj_set_size(g_btn_nred[i], 55, 20);
        lv_obj_set_pos(g_btn_nred[i], 3 + i * 56, 2);
        lv_obj_set_style_border_width(g_btn_nred[i], 0, 0);
        lv_obj_set_style_shadow_width(g_btn_nred[i], 0, 0);
        lv_obj_set_style_radius(g_btn_nred[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(g_btn_nred[i], 0, 0);
        lv_obj_clear_flag(g_btn_nred[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *ln = lv_label_create(g_btn_nred[i]);
        lv_obj_set_style_text_font(ln, &lv_font_montserrat_12, 0);
        lv_label_set_text(ln, nr_lbls[i]);
        lv_obj_center(ln);
    }

    /* Row 4: Travel / Dual-Timezone Offset Stepper ([-] Dual TZ: Off [+]) */
    lv_obj_t *btn_tz_dn = lv_btn_create(parent);
    lv_obj_set_size(btn_tz_dn, 28, 28);
    lv_obj_set_pos(btn_tz_dn, 44, 160);
    lv_obj_set_ext_click_area(btn_tz_dn, 8);
    apply_btn_polish(btn_tz_dn);
    lv_obj_set_style_border_color(btn_tz_dn, lv_color_hex(0xFFB300), 0);
    lv_obj_set_style_border_opa(btn_tz_dn, LV_OPA_70, 0);
    lv_obj_set_style_border_width(btn_tz_dn, 1, 0);
    lv_obj_set_style_radius(btn_tz_dn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_tz_dn, 0, 0);
    lv_obj_add_event_cb(btn_tz_dn, dual_tz_step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    lv_obj_t *ltm = lv_label_create(btn_tz_dn);
    lv_obj_set_style_text_font(ltm, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(ltm, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(ltm, LV_SYMBOL_MINUS);
    lv_obj_center(ltm);

    g_lbl_tz_val = lv_label_create(parent);
    lv_obj_set_style_text_font(g_lbl_tz_val, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_lbl_tz_val, lv_color_hex(0xD5DFF2), 0);
    lv_label_set_text(g_lbl_tz_val, "Dual TZ: Off");
    lv_obj_align(g_lbl_tz_val, LV_ALIGN_TOP_MID, 0, 167);

    lv_obj_t *btn_tz_up = lv_btn_create(parent);
    lv_obj_set_size(btn_tz_up, 28, 28);
    lv_obj_set_pos(btn_tz_up, 168, 160);
    lv_obj_set_ext_click_area(btn_tz_up, 8);
    apply_btn_polish(btn_tz_up);
    lv_obj_set_style_border_color(btn_tz_up, lv_color_hex(0xFFB300), 0);
    lv_obj_set_style_border_opa(btn_tz_up, LV_OPA_70, 0);
    lv_obj_set_style_border_width(btn_tz_up, 1, 0);
    lv_obj_set_style_radius(btn_tz_up, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_tz_up, 0, 0);
    lv_obj_add_event_cb(btn_tz_up, dual_tz_step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)1);
    lv_obj_t *ltp = lv_label_create(btn_tz_up);
    lv_obj_set_style_text_font(ltp, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(ltp, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(ltp, LV_SYMBOL_PLUS);
    lv_obj_center(ltp);

    add_applet_close_chevron(parent, 0xFFB300);
    ui_refresh_face_buttons(wf_get_face());
}

/* ---------- APPLET 5: SLOT & STORAGE ---------- */
static void ui_refresh_slot_status(void) {
    slot_mode_t mode = slot_mode_get_active();
    ui_refresh_launcher_subs();

    if (g_btn_slot_sd)     set_seg_active(g_btn_slot_sd, mode == SLOT_MODE_SD_CARD, 0x26ECFF, 0x00B8D4);
    if (g_btn_slot_usonic) set_seg_active(g_btn_slot_usonic, mode == SLOT_MODE_USONIC_SD, 0x33FF9E, 0x00C86B);

    if (g_lbl_slot_status && mode == SLOT_MODE_SD_CARD) {
        uint32_t mb = 0;
        char buf[32];
        if (slot_mode_is_sd_ready(&mb)) {
            if (mb >= 1024) {
                snprintf(buf, sizeof(buf), "microSD %u.%u GB", mb / 1024U, ((mb % 1024U) * 10U) / 1024U);
            } else {
                snprintf(buf, sizeof(buf), "microSD %u MB", mb);
            }
            lv_obj_set_style_text_color(g_lbl_slot_status, lv_color_hex(0x00FF88), 0);
        } else {
            snprintf(buf, sizeof(buf), "SD: No Card");
            lv_obj_set_style_text_color(g_lbl_slot_status, lv_color_hex(0xFFB300), 0);
        }
        lv_label_set_text(g_lbl_slot_status, buf);
    }
}

static void show_reboot_overlay(slot_mode_t target_mode) {
    lv_obj_t *scrim = lv_obj_create(lv_layer_top());
    lv_obj_set_size(scrim, 240, 240);
    lv_obj_set_pos(scrim, 0, 0);
    lv_obj_set_style_bg_color(scrim, lv_color_hex(0x04070F), 0);
    lv_obj_set_style_bg_opa(scrim, 195, 0);
    lv_obj_set_style_border_width(scrim, 0, 0);
    lv_obj_set_style_radius(scrim, LV_RADIUS_CIRCLE, 0);
    lv_obj_clear_flag(scrim, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ov = lv_obj_create(scrim);
    lv_obj_set_size(ov, 196, 108);
    lv_obj_center(ov);
    lv_obj_set_style_bg_color(ov, lv_color_hex(0x101829), 0);
    lv_obj_set_style_bg_opa(ov, 240, 0);
    lv_obj_set_style_border_color(ov,
        target_mode == SLOT_MODE_USONIC_SD ? lv_color_hex(0x00FF88) : lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(ov, 2, 0);
    lv_obj_set_style_radius(ov, 26, 0);
    lv_obj_clear_flag(ov, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *l1 = lv_label_create(ov);
    lv_obj_set_style_text_font(l1, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(l1, lv_color_white(), 0);
    lv_label_set_text(l1, target_mode == SLOT_MODE_USONIC_SD
                          ? "Enabling uSonicSD"
                          : "Enabling SD + USB");
    lv_obj_align(l1, LV_ALIGN_TOP_MID, 0, 16);

    lv_obj_t *l2 = lv_label_create(ov);
    lv_obj_set_style_text_font(l2, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(l2, lv_color_hex(0x8892B0), 0);
    lv_label_set_text(l2, "Saving & Rebooting...");
    lv_obj_align(l2, LV_ALIGN_BOTTOM_MID, 0, -16);
}

static void slot_mode_select_cb(lv_event_t *e) {
    slot_mode_t target = (slot_mode_t)(uintptr_t)lv_event_get_user_data(e);
    if (target == slot_mode_get_active()) {
        return;
    }
    show_reboot_overlay(target);
    slot_mode_request_switch(target);
}

static void usonic_test_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    usonic_play_pattern(USONIC_PAT_TEST);
}

static void usonic_test_vibe_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    usonic_play_pattern(USONIC_PAT_TEST_VIBE);
}

static void ui_refresh_alert_mode_btns(void) {
    uint8_t cur = ws_get_alert_mode();
    for (uint8_t i = 0; i < 3U; i++) {
        if (!g_btn_alert_mode[i]) continue;
        bool sel = (i == cur);
        lv_color_t ac = (i == 0U) ? lv_color_hex(0x00FF88)
                      : ((i == 1U) ? lv_color_hex(0xFFB300) : lv_color_hex(0xFF5252));
        lv_obj_set_style_bg_color(g_btn_alert_mode[i], sel ? ac : lv_color_hex(0x131D30), 0);
        lv_obj_t *lbl = lv_obj_get_child(g_btn_alert_mode[i], 0);
        if (lbl) {
            lv_obj_set_style_text_color(lbl, sel ? lv_color_hex(0x080D18) : lv_color_hex(0x94A3B8), 0);
        }
    }
}

static void alert_mode_cb(lv_event_t *e) {
    uint8_t mode = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    ws_set_alert_mode(mode);
    usonic_set_alert_mode((usonic_alert_mode_t)mode);
    if (mode != USONIC_ALERT_SILENT) {
        usonic_play_pattern(USONIC_PAT_CLICK);
    }
    ui_refresh_alert_mode_btns();
}

static void sd_remount_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    (void)slot_mode_retry_sd();
    ui_refresh_slot_status();
}

static void build_slot_applet(lv_obj_t *parent) {
    add_applet_backdrop(parent, 0x26ECFF);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(title, 2, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x26ECFF), 0);
    lv_label_set_text(title, "SLOT & HAPTICS");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 22);

    /* Row 1: Slot Mode Switcher (SD+USB vs uSonic), slightly narrower/lower to clear 1:30 dead rim */
    lv_obj_t *slot_trough = lv_obj_create(parent);
    lv_obj_set_size(slot_trough, 168, 28);
    lv_obj_align(slot_trough, LV_ALIGN_TOP_MID, 0, 52);
    lv_obj_add_style(slot_trough, &style_trough, 0);
    lv_obj_clear_flag(slot_trough, LV_OBJ_FLAG_SCROLLABLE);

    g_btn_slot_sd = lv_btn_create(slot_trough);
    lv_obj_set_size(g_btn_slot_sd, 80, 22);
    lv_obj_set_pos(g_btn_slot_sd, 3, 2);
    lv_obj_set_style_border_width(g_btn_slot_sd, 0, 0);
    lv_obj_set_style_shadow_width(g_btn_slot_sd, 0, 0);
    lv_obj_set_style_radius(g_btn_slot_sd, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_btn_slot_sd, 0, 0);
    lv_obj_add_event_cb(g_btn_slot_sd, slot_mode_select_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)SLOT_MODE_SD_CARD);
    lv_obj_t *l_sd = lv_label_create(g_btn_slot_sd);
    lv_label_set_text(l_sd, LV_SYMBOL_SD_CARD " SD+USB");
    lv_obj_set_style_text_font(l_sd, &lv_font_montserrat_12, 0);
    lv_obj_center(l_sd);

    g_btn_slot_usonic = lv_btn_create(slot_trough);
    lv_obj_set_size(g_btn_slot_usonic, 80, 22);
    lv_obj_set_pos(g_btn_slot_usonic, 84, 2);
    lv_obj_set_style_border_width(g_btn_slot_usonic, 0, 0);
    lv_obj_set_style_shadow_width(g_btn_slot_usonic, 0, 0);
    lv_obj_set_style_radius(g_btn_slot_usonic, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_btn_slot_usonic, 0, 0);
    lv_obj_add_event_cb(g_btn_slot_usonic, slot_mode_select_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)SLOT_MODE_USONIC_SD);
    lv_obj_t *l_us = lv_label_create(g_btn_slot_usonic);
    lv_label_set_text(l_us, LV_SYMBOL_VOLUME_MAX " uSonic");
    lv_obj_set_style_text_font(l_us, &lv_font_montserrat_12, 0);
    lv_obj_center(l_us);

    /* Row 2: Alert Mode Capsule (Both | Vibe | Mute) persisted to NVS */
    lv_obj_t *am_trough = lv_obj_create(parent);
    lv_obj_set_size(am_trough, 186, 28);
    lv_obj_align(am_trough, LV_ALIGN_TOP_MID, 0, 86);
    lv_obj_add_style(am_trough, &style_trough, 0);
    lv_obj_clear_flag(am_trough, LV_OBJ_FLAG_SCROLLABLE);

    static const char *const am_names[3] = { "Both", "Vibe", "Mute" };
    for (uint8_t i = 0; i < 3U; i++) {
        g_btn_alert_mode[i] = lv_btn_create(am_trough);
        lv_obj_set_size(g_btn_alert_mode[i], 58, 22);
        lv_obj_set_pos(g_btn_alert_mode[i], 3 + i * 60, 2);
        lv_obj_set_style_border_width(g_btn_alert_mode[i], 0, 0);
        lv_obj_set_style_shadow_width(g_btn_alert_mode[i], 0, 0);
        lv_obj_set_style_radius(g_btn_alert_mode[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(g_btn_alert_mode[i], 0, 0);
        lv_obj_add_event_cb(g_btn_alert_mode[i], alert_mode_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_t *la = lv_label_create(g_btn_alert_mode[i]);
        lv_label_set_text(la, am_names[i]);
        lv_obj_set_style_text_font(la, &lv_font_montserrat_12, 0);
        lv_obj_center(la);
    }

    if (slot_mode_get_active() == SLOT_MODE_USONIC_SD) {
        lv_obj_t *l1 = lv_label_create(parent);
        lv_obj_set_style_text_font(l1, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(l1, lv_color_hex(0x33FF9E), 0);
        lv_label_set_text(l1, "uSonicSD Active (D2 + D9)");
        lv_obj_align(l1, LV_ALIGN_TOP_MID, 0, 124);

        /* Independent Motor-Only & Full Chime Hardware Test Buttons */
        lv_obj_t *btn_vibe = lv_btn_create(parent);
        lv_obj_set_size(btn_vibe, 82, 30);
        lv_obj_set_pos(btn_vibe, 34, 150);
        apply_btn_polish(btn_vibe);
        lv_obj_set_style_bg_color(btn_vibe, lv_color_hex(0x2B210E), 0);
        lv_obj_set_style_bg_grad_color(btn_vibe, lv_color_hex(0x1C1508), 0);
        lv_obj_set_style_border_color(btn_vibe, lv_color_hex(0xFFB300), 0);
        lv_obj_set_style_border_width(btn_vibe, 1, 0);
        lv_obj_set_style_radius(btn_vibe, LV_RADIUS_CIRCLE, 0);
        lv_obj_add_event_cb(btn_vibe, usonic_test_vibe_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lv = lv_label_create(btn_vibe);
        lv_label_set_text(lv, LV_SYMBOL_CHARGE " Vibe");
        lv_obj_set_style_text_font(lv, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(lv, lv_color_hex(0xFFD54F), 0);
        lv_obj_center(lv);

        lv_obj_t *btn_test = lv_btn_create(parent);
        lv_obj_set_size(btn_test, 82, 30);
        lv_obj_set_pos(btn_test, 124, 150);
        apply_btn_polish(btn_test);
        lv_obj_set_style_bg_color(btn_test, lv_color_hex(0x16382C), 0);
        lv_obj_set_style_bg_grad_color(btn_test, lv_color_hex(0x0E241C), 0);
        lv_obj_set_style_border_color(btn_test, lv_color_hex(0x00FF88), 0);
        lv_obj_set_style_border_width(btn_test, 1, 0);
        lv_obj_set_style_radius(btn_test, LV_RADIUS_CIRCLE, 0);
        lv_obj_add_event_cb(btn_test, usonic_test_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lt = lv_label_create(btn_test);
        lv_label_set_text(lt, LV_SYMBOL_AUDIO " Chime");
        lv_obj_set_style_text_font(lt, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(lt, lv_color_hex(0x33FF9E), 0);
        lv_obj_center(lt);
    } else {
        lv_obj_t *sd_pill = lv_obj_create(parent);
        lv_obj_set_size(sd_pill, 174, 30);
        lv_obj_align(sd_pill, LV_ALIGN_TOP_MID, 0, 122);
        lv_obj_set_style_bg_color(sd_pill, lv_color_hex(0x101B2D), 0);
        lv_obj_set_style_bg_opa(sd_pill, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(sd_pill, lv_color_hex(0x1E354A), 0);
        lv_obj_set_style_border_width(sd_pill, 1, 0);
        lv_obj_set_style_radius(sd_pill, 15, 0);
        lv_obj_set_style_pad_all(sd_pill, 0, 0);
        lv_obj_clear_flag(sd_pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

        g_lbl_slot_status = lv_label_create(sd_pill);
        lv_obj_set_style_text_font(g_lbl_slot_status, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(g_lbl_slot_status, lv_color_hex(0x00FF88), 0);
        lv_label_set_text(g_lbl_slot_status, "microSD Check...");
        lv_obj_center(g_lbl_slot_status);

        lv_obj_t *btn_mnt = lv_btn_create(parent);
        lv_obj_set_size(btn_mnt, 118, 28);
        lv_obj_align(btn_mnt, LV_ALIGN_TOP_MID, 0, 160);
        apply_btn_polish(btn_mnt);
        lv_obj_set_style_border_color(btn_mnt, lv_color_hex(0x00E5FF), 0);
        lv_obj_set_style_border_width(btn_mnt, 1, 0);
        lv_obj_set_style_radius(btn_mnt, LV_RADIUS_CIRCLE, 0);
        lv_obj_add_event_cb(btn_mnt, sd_remount_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *lm = lv_label_create(btn_mnt);
        lv_label_set_text(lm, LV_SYMBOL_REFRESH " Remount SD");
        lv_obj_set_style_text_font(lm, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(lm, lv_color_hex(0x00E5FF), 0);
        lv_obj_center(lm);
    }

    add_applet_close_chevron(parent, 0x26ECFF);
    ui_refresh_slot_status();
    ui_refresh_alert_mode_btns();
}

/* ---------- APPLET 7: FULL-SCREEN SD PHOTO ALBUM (/SD:/PHOTOS) ---------- */
static void photos_retry_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    if (g_touch_was_drag || ui_is_sliding()) return;
    usonic_play_pattern(USONIC_PAT_CLICK);
    applet_open(APPLET_PHOTOS);
}

static void build_photos_applet(lv_obj_t *parent) {
    g_photo_showing_img = false;
    g_photo_redraw_req = false;

    int rc = sd_media_list_photos(g_photo_names, SD_MEDIA_MAX_PHOTOS, &g_photo_count);
    if (rc == 0 && g_photo_count > 0U) {
        if (g_photo_idx >= g_photo_count) {
            g_photo_idx = 0U;
        }
        /* Solid black canvas once; ui_thread streams full 240x240 RGB565 directly over SPI3 */
        lv_obj_set_style_bg_color(parent, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);
        g_photo_showing_img = true;
        g_photo_redraw_req = true;
        return;
    }

    /* Fallback status card when USB MSC owns SD, uSonicSD is active, or /PHOTOS is empty */
    add_applet_backdrop(parent, 0xFF4081);

    lv_obj_t *hdr = lv_label_create(parent);
    lv_obj_set_style_text_font(hdr, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(hdr, 2, 0);
    lv_obj_set_style_text_color(hdr, lv_color_hex(0xFF4081), 0);
    lv_label_set_text(hdr, "PHOTOS");
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 22);

    lv_obj_t *ic = lv_label_create(parent);
    lv_obj_set_style_text_font(ic, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(ic, lv_color_hex(0xFF4081), 0);
    lv_label_set_text(ic, LV_SYMBOL_IMAGE);
    lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 50);

    lv_obj_t *msg = lv_label_create(parent);
    lv_obj_set_style_text_font(msg, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(msg, lv_color_hex(0xD5DFF2), 0);
    lv_obj_set_style_text_align(msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(msg, 186);
    if (rc == -EBUSY) {
        lv_label_set_text(msg, "USB Connected\n\nUnplug USB cable to\nview SD photo album.");
    } else if (rc != 0) {
        lv_label_set_text(msg, "microSD Not Ready\n\nSwitch to SD Mode in\nSlot & SD to view photos.");
    } else {
        lv_label_set_text(msg, "No Photos Found\n\nCopy 240x240 .BIN files\nto /PHOTOS/ on microSD.");
    }
    lv_obj_align(msg, LV_ALIGN_TOP_MID, 0, 84);

    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 96, 28);
    lv_obj_align(btn, LV_ALIGN_TOP_MID, 0, 164);
    apply_btn_polish(btn);
    lv_obj_set_style_border_color(btn, lv_color_hex(0xFF4081), 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_event_cb(btn, photos_retry_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *bl = lv_label_create(btn);
    lv_obj_set_style_text_font(bl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(bl, lv_color_hex(0xFF80AB), 0);
    lv_label_set_text(bl, LV_SYMBOL_REFRESH " Retry");
    lv_obj_center(bl);

    add_applet_close_chevron(parent, 0xFF4081);
}

/* ---------- APPLET 8: POCKET CARDS / TRAVEL NOTES (/SD:/NOTES.TXT) ---------- */
static void notes_refresh_view(void) {
    char title[48];
    char body[256];
    uint8_t total = 0U;

    int rc = sd_media_load_note_card(g_note_idx, title, sizeof(title),
                                     body, sizeof(body), &total);
    if (rc == 0 && total > 0U && g_note_idx >= total) {
        g_note_idx = 0U;
        rc = sd_media_load_note_card(g_note_idx, title, sizeof(title),
                                     body, sizeof(body), &total);
    }
    g_note_total = total;

    if (rc == -EBUSY) {
        if (g_note_page_lbl)  lv_label_set_text(g_note_page_lbl, "NOTES");
        if (g_note_title_lbl) lv_label_set_text(g_note_title_lbl, "USB Connected");
        if (g_note_body_lbl)  lv_label_set_text(g_note_body_lbl,
            "Unplug USB cable to read\n/NOTES.TXT cards from\nyour microSD card.");
    } else if (rc != 0) {
        if (g_note_page_lbl)  lv_label_set_text(g_note_page_lbl, "NOTES");
        if (g_note_title_lbl) lv_label_set_text(g_note_title_lbl, "microSD Not Ready");
        if (g_note_body_lbl)  lv_label_set_text(g_note_body_lbl,
            "Switch to SD Mode in\nSlot & SD to read\n/NOTES.TXT cards.");
    } else if (total == 0U) {
        if (g_note_page_lbl)  lv_label_set_text(g_note_page_lbl, "NOTES");
        if (g_note_title_lbl) lv_label_set_text(g_note_title_lbl, "No Notes Found");
        if (g_note_body_lbl)  lv_label_set_text(g_note_body_lbl,
            "Create /NOTES.TXT on SD\nwith cards split by\n--- separator lines.");
    } else {
        if (g_note_page_lbl) {
            char pbuf[20];
            snprintf(pbuf, sizeof(pbuf), "NOTES  %u/%u", g_note_idx + 1U, total);
            lv_label_set_text(g_note_page_lbl, pbuf);
        }
        if (g_note_title_lbl) {
            lv_label_set_text(g_note_title_lbl, title[0] ? title : "Note");
        }
        if (g_note_body_lbl) {
            lv_label_set_text(g_note_body_lbl, body[0] ? body : "(empty card)");
        }
    }

    if (g_note_btn_prev) {
        if (total > 1U && g_note_idx > 0U) lv_obj_clear_state(g_note_btn_prev, LV_STATE_DISABLED);
        else                               lv_obj_add_state(g_note_btn_prev, LV_STATE_DISABLED);
    }
    if (g_note_btn_next) {
        if (total > 1U && g_note_idx + 1U < total) lv_obj_clear_state(g_note_btn_next, LV_STATE_DISABLED);
        else                                       lv_obj_add_state(g_note_btn_next, LV_STATE_DISABLED);
    }
}

static void notes_prev_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    if (g_touch_was_drag || ui_is_sliding()) return;
    if (g_note_idx > 0U) {
        g_note_idx--;
        usonic_play_pattern(USONIC_PAT_CLICK);
        notes_refresh_view();
    }
}

static void notes_next_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    if (g_touch_was_drag || ui_is_sliding()) return;
    if (g_note_idx + 1U < g_note_total) {
        g_note_idx++;
        usonic_play_pattern(USONIC_PAT_CLICK);
        notes_refresh_view();
    }
}

static void build_notes_applet(lv_obj_t *parent) {
    add_applet_backdrop(parent, 0x1DE9B6);

    g_note_page_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_note_page_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_note_page_lbl, 2, 0);
    lv_obj_set_style_text_color(g_note_page_lbl, lv_color_hex(0x1DE9B6), 0);
    lv_label_set_text(g_note_page_lbl, "NOTES");
    lv_obj_align(g_note_page_lbl, LV_ALIGN_TOP_MID, 0, 20);

    g_note_title_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_note_title_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_note_title_lbl, lv_color_white(), 0);
    lv_obj_set_style_text_align(g_note_title_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(g_note_title_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_size(g_note_title_lbl, 172, 18);
    lv_label_set_text(g_note_title_lbl, "");
    lv_obj_align(g_note_title_lbl, LV_ALIGN_TOP_MID, 0, 42);

    /* Crisp dark note card panel across the wide equator */
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 196, 108);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 64);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x0E1929), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x1D4047), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_pad_all(card, 8, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_note_body_lbl = lv_label_create(card);
    lv_obj_set_style_text_font(g_note_body_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_note_body_lbl, lv_color_hex(0xD5E2F5), 0);
    lv_obj_set_style_text_line_space(g_note_body_lbl, 2, 0);
    lv_label_set_long_mode(g_note_body_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_size(g_note_body_lbl, 178, 90);
    lv_label_set_text(g_note_body_lbl, "");
    lv_obj_align(g_note_body_lbl, LV_ALIGN_TOP_LEFT, 0, 0);

    /* Flanking Prev / Next Circular Buttons */
    g_note_btn_prev = lv_btn_create(parent);
    lv_obj_set_size(g_note_btn_prev, 32, 32);
    lv_obj_set_pos(g_note_btn_prev, 48, 178);
    lv_obj_set_ext_click_area(g_note_btn_prev, 10);
    apply_btn_polish(g_note_btn_prev);
    lv_obj_set_style_border_color(g_note_btn_prev, lv_color_hex(0x1DE9B6), 0);
    lv_obj_set_style_border_opa(g_note_btn_prev, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_note_btn_prev, 1, 0);
    lv_obj_set_style_radius(g_note_btn_prev, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_note_btn_prev, 0, 0);
    lv_obj_set_style_opa(g_note_btn_prev, LV_OPA_30, LV_STATE_DISABLED);
    lv_obj_add_event_cb(g_note_btn_prev, notes_prev_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lp = lv_label_create(g_note_btn_prev);
    lv_obj_set_style_text_font(lp, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lp, lv_color_hex(0x1DE9B6), 0);
    lv_label_set_text(lp, LV_SYMBOL_LEFT);
    lv_obj_center(lp);

    g_note_btn_next = lv_btn_create(parent);
    lv_obj_set_size(g_note_btn_next, 32, 32);
    lv_obj_set_pos(g_note_btn_next, 160, 178);
    lv_obj_set_ext_click_area(g_note_btn_next, 10);
    apply_btn_polish(g_note_btn_next);
    lv_obj_set_style_border_color(g_note_btn_next, lv_color_hex(0x1DE9B6), 0);
    lv_obj_set_style_border_opa(g_note_btn_next, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_note_btn_next, 1, 0);
    lv_obj_set_style_radius(g_note_btn_next, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_note_btn_next, 0, 0);
    lv_obj_set_style_opa(g_note_btn_next, LV_OPA_30, LV_STATE_DISABLED);
    lv_obj_add_event_cb(g_note_btn_next, notes_next_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ln = lv_label_create(g_note_btn_next);
    lv_obj_set_style_text_font(ln, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(ln, lv_color_hex(0x1DE9B6), 0);
    lv_label_set_text(ln, LV_SYMBOL_RIGHT);
    lv_obj_center(ln);

    add_applet_close_chevron(parent, 0x1DE9B6);
    notes_refresh_view();
}

/* ---------- APPLET 2: STOPWATCH & COUNTDOWN TIMER ---------- */
static const uint32_t g_cd_presets[5] = { 60U, 180U, 300U, 600U, 900U };
static const char *const g_cd_preset_lbls[5] = { "1m", "3m", "5m", "10m", "15m" };

int64_t ui_timer_remaining_ms(void) {
    if (!g_cd_running) return g_cd_rem_ms;
    int64_t rem = g_cd_end_ms - k_uptime_get();
    return (rem > 0) ? rem : 0;
}

bool ui_timer_check_expired(void) {
    if (g_cd_running && !g_cd_ringing && k_uptime_get() >= g_cd_end_ms) {
        g_cd_running = false;
        g_cd_rem_ms = 0;
        g_cd_ringing = true;
        return true;
    }
    return false;
}

bool ui_timer_is_ringing(void) {
    return g_cd_ringing;
}

static void timer_modal_close(void) {
    if (g_timer_pulse_tmr) {
        lv_timer_del(g_timer_pulse_tmr);
        g_timer_pulse_tmr = NULL;
    }
    if (g_timer_modal) {
        lv_obj_del(g_timer_modal);
        g_timer_modal = NULL;
        if (g_active_applet == APPLET_PHOTOS && g_photo_showing_img) {
            g_photo_redraw_req = true;
        }
    }
}

static void timer_pulse_tmr_cb(lv_timer_t *t) {
    ARG_UNUSED(t);
    if (!g_timer_modal) return;
    g_timer_pulse_phase = !g_timer_pulse_phase;
    lv_obj_set_style_border_color(g_timer_modal,
        g_timer_pulse_phase ? lv_color_hex(0x26C6DA) : lv_color_hex(0xFFB300), 0);
    lv_obj_set_style_border_width(g_timer_modal, g_timer_pulse_phase ? 5 : 3, 0);
}

static void timer_refresh_ui(void);

static void timer_dismiss_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    g_cd_ringing = false;
    g_cd_rem_ms = (int64_t)g_cd_preset_sec * 1000LL;
    usonic_stop_all();
    timer_modal_close();
    ws_activity_tagged("timer_dismiss");
    if (g_active_applet == APPLET_TIMER) {
        timer_refresh_ui();
    }
    ui_refresh_launcher_subs();
}

void ui_refresh_timer_modal(void) {
    if (!g_cd_ringing) {
        timer_modal_close();
        return;
    }
    if (g_timer_modal) {
        return;
    }

    g_timer_pulse_phase = false;
    g_timer_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(g_timer_modal, 240, 240);
    lv_obj_set_pos(g_timer_modal, 0, 0);
    lv_obj_set_style_bg_color(g_timer_modal, lv_color_hex(0x050810), 0);
    lv_obj_set_style_bg_opa(g_timer_modal, 224, 0);
    lv_obj_set_style_border_color(g_timer_modal, lv_color_hex(0x26C6DA), 0);
    lv_obj_set_style_border_width(g_timer_modal, 4, 0);
    lv_obj_set_style_radius(g_timer_modal, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_timer_modal, 0, 0);
    lv_obj_clear_flag(g_timer_modal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *pill = lv_obj_create(g_timer_modal);
    lv_obj_set_size(pill, 124, 24);
    lv_obj_align(pill, LV_ALIGN_TOP_MID, 0, 32);
    lv_obj_set_style_bg_color(pill, lv_color_hex(0x0E2B35), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(pill, lv_color_hex(0x26C6DA), 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(pill, 0, 0);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *pl = lv_label_create(pill);
    lv_obj_set_style_text_font(pl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(pl, 1, 0);
    lv_obj_set_style_text_color(pl, lv_color_hex(0x80DEEA), 0);
    lv_label_set_text(pl, "TIMER DONE");
    lv_obj_center(pl);

    lv_obj_t *lbl_t = lv_label_create(g_timer_modal);
    lv_obj_set_style_text_font(lbl_t, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(lbl_t, lv_color_white(), 0);
    lv_label_set_text(lbl_t, "00:00");
    lv_obj_align(lbl_t, LV_ALIGN_TOP_MID, 0, 78);

    lv_obj_t *btn_dis = lv_btn_create(g_timer_modal);
    lv_obj_set_size(btn_dis, 112, 44);
    lv_obj_align(btn_dis, LV_ALIGN_TOP_MID, 0, 140);
    lv_obj_set_style_bg_color(btn_dis, lv_color_hex(0x10363C), 0);
    lv_obj_set_style_bg_opa(btn_dis, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(btn_dis, lv_color_hex(0x26C6DA), 0);
    lv_obj_set_style_border_width(btn_dis, 2, 0);
    lv_obj_set_style_radius(btn_dis, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(btn_dis, 0, 0);
    lv_obj_set_ext_click_area(btn_dis, 10);
    lv_obj_add_style(btn_dis, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn_dis, timer_dismiss_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *ld = lv_label_create(btn_dis);
    lv_obj_set_style_text_font(ld, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(ld, lv_color_hex(0x80DEEA), 0);
    lv_label_set_text(ld, "Dismiss");
    lv_obj_center(ld);

    g_timer_pulse_tmr = lv_timer_create(timer_pulse_tmr_cb, 450, NULL);
}

static void timer_refresh_ui(void) {
    if (g_active_applet != APPLET_TIMER || !g_tmr_time_lbl) return;

    set_seg_active(g_tmr_seg_sw, g_tmr_mode == 0U, 0x26ECFF, 0x00B8D4);
    set_seg_active(g_tmr_seg_cd, g_tmr_mode == 1U, 0xFFB300, 0xF57C00);

    char buf[24];
    if (g_tmr_mode == 0U) {
        int64_t el_ms = g_sw_accum_ms + (g_sw_running ? (k_uptime_get() - g_sw_start_ms) : 0);
        uint32_t mins = (uint32_t)(el_ms / 60000LL);
        uint32_t secs = (uint32_t)((el_ms / 1000LL) % 60LL);
        uint32_t tenths = (uint32_t)((el_ms / 100LL) % 10LL);
        snprintf(buf, sizeof(buf), "%02u:%02u.%u", mins, secs, tenths);
        lv_label_set_text(g_tmr_time_lbl, buf);

        if (g_tmr_arc) {
            lv_obj_set_style_arc_color(g_tmr_arc, lv_color_hex(0x26C6DA), LV_PART_INDICATOR);
            lv_arc_set_value(g_tmr_arc, (int16_t)(((el_ms % 60000LL) * 100LL) / 60000LL));
        }
        if (g_tmr_lap_lbl) {
            lv_obj_clear_flag(g_tmr_lap_lbl, LV_OBJ_FLAG_HIDDEN);
            if (g_sw_lap_ms > 0) {
                uint32_t lm = (uint32_t)(g_sw_lap_ms / 60000LL);
                uint32_t ls = (uint32_t)((g_sw_lap_ms / 1000LL) % 60LL);
                uint32_t lt = (uint32_t)((g_sw_lap_ms / 100LL) % 10LL);
                snprintf(buf, sizeof(buf), "Lap %02u:%02u.%u", lm, ls, lt);
                lv_label_set_text(g_tmr_lap_lbl, buf);
            } else {
                lv_label_set_text(g_tmr_lap_lbl, g_sw_running ? "Running..." : "Ready");
            }
        }
        if (g_tmr_presets_row) lv_obj_add_flag(g_tmr_presets_row, LV_OBJ_FLAG_HIDDEN);
        if (g_tmr_pri_lbl) lv_label_set_text(g_tmr_pri_lbl, g_sw_running ? "Pause" : "Start");
        if (g_tmr_sec_lbl) lv_label_set_text(g_tmr_sec_lbl, g_sw_running ? "Lap" : "Reset");
    } else {
        int64_t rem_ms = ui_timer_remaining_ms();
        uint32_t rem_s = (uint32_t)((rem_ms + 999LL) / 1000LL);
        snprintf(buf, sizeof(buf), "%02u:%02u", rem_s / 60U, rem_s % 60U);
        lv_label_set_text(g_tmr_time_lbl, buf);

        if (g_tmr_arc) {
            int64_t tot_ms = (int64_t)g_cd_preset_sec * 1000LL;
            int16_t pct = (tot_ms > 0) ? (int16_t)((rem_ms * 100LL) / tot_ms) : 0;
            lv_obj_set_style_arc_color(g_tmr_arc, lv_color_hex(0xFFB300), LV_PART_INDICATOR);
            lv_arc_set_value(g_tmr_arc, pct);
        }
        if (g_tmr_lap_lbl) lv_obj_add_flag(g_tmr_lap_lbl, LV_OBJ_FLAG_HIDDEN);
        if (g_tmr_presets_row) {
            lv_obj_clear_flag(g_tmr_presets_row, LV_OBJ_FLAG_HIDDEN);
            for (uint8_t i = 0; i < 5U; i++) {
                if (!g_tmr_preset_btns[i]) continue;
                bool sel = (g_cd_preset_sec == g_cd_presets[i]);
                lv_obj_set_style_bg_color(g_tmr_preset_btns[i],
                    sel ? lv_color_hex(0x33250E) : lv_color_hex(0x101A2C), 0);
                lv_obj_set_style_border_color(g_tmr_preset_btns[i],
                    sel ? lv_color_hex(0xFFB300) : lv_color_hex(0x223250), 0);
                lv_obj_t *ch = lv_obj_get_child(g_tmr_preset_btns[i], 0);
                if (ch) {
                    lv_obj_set_style_text_color(ch, sel ? lv_color_hex(0xFFD54F) : lv_color_hex(0x94A3B8), 0);
                }
            }
        }
        if (g_tmr_pri_lbl) lv_label_set_text(g_tmr_pri_lbl, g_cd_running ? "Pause" : "Start");
        if (g_tmr_sec_lbl) lv_label_set_text(g_tmr_sec_lbl, "Reset");
    }

    if (g_tmr_pri_btn) {
        bool running = (g_tmr_mode == 0U) ? g_sw_running : g_cd_running;
        lv_obj_set_style_bg_color(g_tmr_pri_btn, running ? lv_color_hex(0x33220A) : lv_color_hex(0x103626), 0);
        lv_obj_set_style_border_color(g_tmr_pri_btn, running ? lv_color_hex(0xFFB300) : lv_color_hex(0x00E676), 0);
        if (g_tmr_pri_lbl) {
            lv_obj_set_style_text_color(g_tmr_pri_lbl, running ? lv_color_hex(0xFFD54F) : lv_color_hex(0x33FF9E), 0);
        }
    }
}

static void timer_ui_tick_cb(lv_timer_t *t) {
    ARG_UNUSED(t);
    if (ui_timer_check_expired()) {
        ui_refresh_timer_modal();
        usonic_play_pattern(USONIC_PAT_ALARM);
    }
    timer_refresh_ui();
}

static void timer_mode_trough_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    g_tmr_mode = (uint8_t)trough_hit_idx(obj, 2);
    timer_refresh_ui();
}

static void timer_preset_cb(lv_event_t *e) {
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= 5U) return;
    usonic_play_pattern(USONIC_PAT_CLICK);
    g_cd_running = false;
    g_cd_ringing = false;
    g_cd_preset_sec = g_cd_presets[idx];
    g_cd_rem_ms = (int64_t)g_cd_preset_sec * 1000LL;
    timer_refresh_ui();
}

static void timer_pri_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    int64_t now = k_uptime_get();
    if (g_tmr_mode == 0U) {
        if (g_sw_running) {
            g_sw_accum_ms += (now - g_sw_start_ms);
            g_sw_running = false;
        } else {
            g_sw_start_ms = now;
            g_sw_running = true;
        }
    } else {
        if (g_cd_running) {
            g_cd_rem_ms = ui_timer_remaining_ms();
            g_cd_running = false;
        } else {
            if (g_cd_rem_ms <= 0) {
                g_cd_rem_ms = (int64_t)g_cd_preset_sec * 1000LL;
            }
            g_cd_end_ms = now + g_cd_rem_ms;
            g_cd_running = true;
            g_cd_ringing = false;
        }
    }
    timer_refresh_ui();
}

static void timer_sec_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    if (g_tmr_mode == 0U) {
        if (g_sw_running) {
            g_sw_lap_ms = g_sw_accum_ms + (k_uptime_get() - g_sw_start_ms);
        } else {
            g_sw_accum_ms = 0;
            g_sw_lap_ms = 0;
        }
    } else {
        g_cd_running = false;
        g_cd_ringing = false;
        g_cd_rem_ms = (int64_t)g_cd_preset_sec * 1000LL;
    }
    timer_refresh_ui();
}

static void build_timer_applet(lv_obj_t *parent) {
    add_applet_backdrop(parent, 0x26C6DA);

    g_tmr_arc = lv_arc_create(parent);
    lv_obj_set_size(g_tmr_arc, 222, 222);
    lv_obj_center(g_tmr_arc);
    lv_arc_set_bg_angles(g_tmr_arc, 0, 360);
    lv_arc_set_rotation(g_tmr_arc, 270);
    lv_arc_set_range(g_tmr_arc, 0, 100);
    lv_arc_set_value(g_tmr_arc, 0);
    lv_obj_remove_style(g_tmr_arc, NULL, LV_PART_KNOB);
    lv_obj_set_style_arc_width(g_tmr_arc, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_tmr_arc, 4, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_tmr_arc, lv_color_hex(0x16243D), LV_PART_MAIN);
    lv_obj_set_style_arc_color(g_tmr_arc, lv_color_hex(0x26C6DA), LV_PART_INDICATOR);
    lv_obj_clear_flag(g_tmr_arc, LV_OBJ_FLAG_CLICKABLE);

    /* Top Mode Trough: [ Stopw | Timer ] */
    lv_obj_t *trough = lv_obj_create(parent);
    lv_obj_set_size(trough, 146, 26);
    lv_obj_align(trough, LV_ALIGN_TOP_MID, 0, 28);
    lv_obj_add_style(trough, &style_trough, 0);
    lv_obj_clear_flag(trough, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(trough, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(trough, 10);
    lv_obj_add_event_cb(trough, timer_mode_trough_cb, LV_EVENT_CLICKED, NULL);

    g_tmr_seg_sw = lv_btn_create(trough);
    lv_obj_set_size(g_tmr_seg_sw, 69, 20);
    lv_obj_set_pos(g_tmr_seg_sw, 3, 2);
    lv_obj_set_style_radius(g_tmr_seg_sw, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_tmr_seg_sw, 0, 0);
    lv_obj_set_style_shadow_width(g_tmr_seg_sw, 0, 0);
    lv_obj_set_style_pad_all(g_tmr_seg_sw, 0, 0);
    lv_obj_clear_flag(g_tmr_seg_sw, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *ls = lv_label_create(g_tmr_seg_sw);
    lv_obj_set_style_text_font(ls, &lv_font_montserrat_12, 0);
    lv_label_set_text(ls, "Stopw");
    lv_obj_center(ls);

    g_tmr_seg_cd = lv_btn_create(trough);
    lv_obj_set_size(g_tmr_seg_cd, 69, 20);
    lv_obj_set_pos(g_tmr_seg_cd, 73, 2);
    lv_obj_set_style_radius(g_tmr_seg_cd, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_tmr_seg_cd, 0, 0);
    lv_obj_set_style_shadow_width(g_tmr_seg_cd, 0, 0);
    lv_obj_set_style_pad_all(g_tmr_seg_cd, 0, 0);
    lv_obj_clear_flag(g_tmr_seg_cd, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *lc = lv_label_create(g_tmr_seg_cd);
    lv_obj_set_style_text_font(lc, &lv_font_montserrat_12, 0);
    lv_label_set_text(lc, "Timer");
    lv_obj_center(lc);

    /* Hero Time Display */
    g_tmr_time_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_tmr_time_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(g_tmr_time_lbl, lv_color_white(), 0);
    lv_label_set_text(g_tmr_time_lbl, "00:00.0");
    lv_obj_align(g_tmr_time_lbl, LV_ALIGN_TOP_MID, 0, 68);

    /* Stopwatch Lap Subtitle */
    g_tmr_lap_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_tmr_lap_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_tmr_lap_lbl, lv_color_hex(0x80DEEA), 0);
    lv_label_set_text(g_tmr_lap_lbl, "Ready");
    lv_obj_align(g_tmr_lap_lbl, LV_ALIGN_TOP_MID, 0, 106);

    /* Timer Presets Row (1m | 3m | 5m | 10m | 15m) */
    g_tmr_presets_row = lv_obj_create(parent);
    lv_obj_set_size(g_tmr_presets_row, 198, 28);
    lv_obj_align(g_tmr_presets_row, LV_ALIGN_TOP_MID, 0, 104);
    lv_obj_set_style_bg_opa(g_tmr_presets_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_tmr_presets_row, 0, 0);
    lv_obj_set_style_pad_all(g_tmr_presets_row, 0, 0);
    lv_obj_clear_flag(g_tmr_presets_row, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    for (uint8_t i = 0; i < 5U; i++) {
        g_tmr_preset_btns[i] = lv_btn_create(g_tmr_presets_row);
        lv_obj_set_size(g_tmr_preset_btns[i], 36, 24);
        lv_obj_set_pos(g_tmr_preset_btns[i], 3 + i * 39, 2);
        lv_obj_set_style_bg_opa(g_tmr_preset_btns[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(g_tmr_preset_btns[i], 1, 0);
        lv_obj_set_style_radius(g_tmr_preset_btns[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_shadow_width(g_tmr_preset_btns[i], 0, 0);
        lv_obj_set_style_pad_all(g_tmr_preset_btns[i], 0, 0);
        lv_obj_add_event_cb(g_tmr_preset_btns[i], timer_preset_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_t *lp = lv_label_create(g_tmr_preset_btns[i]);
        lv_obj_set_style_text_font(lp, &lv_font_montserrat_12, 0);
        lv_label_set_text(lp, g_cd_preset_lbls[i]);
        lv_obj_center(lp);
    }

    /* Action Buttons: [ Start/Pause ] [ Lap/Reset ] */
    g_tmr_pri_btn = lv_btn_create(parent);
    lv_obj_set_size(g_tmr_pri_btn, 80, 34);
    lv_obj_set_pos(g_tmr_pri_btn, 36, 144);
    lv_obj_set_style_bg_opa(g_tmr_pri_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_tmr_pri_btn, 1, 0);
    lv_obj_set_style_radius(g_tmr_pri_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(g_tmr_pri_btn, 0, 0);
    lv_obj_add_style(g_tmr_pri_btn, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(g_tmr_pri_btn, timer_pri_cb, LV_EVENT_CLICKED, NULL);
    g_tmr_pri_lbl = lv_label_create(g_tmr_pri_btn);
    lv_obj_set_style_text_font(g_tmr_pri_lbl, &lv_font_montserrat_14, 0);
    lv_obj_center(g_tmr_pri_lbl);

    g_tmr_sec_btn = lv_btn_create(parent);
    lv_obj_set_size(g_tmr_sec_btn, 80, 34);
    lv_obj_set_pos(g_tmr_sec_btn, 124, 144);
    apply_btn_polish(g_tmr_sec_btn);
    lv_obj_set_style_border_color(g_tmr_sec_btn, lv_color_hex(0x2C446B), 0);
    lv_obj_set_style_border_width(g_tmr_sec_btn, 1, 0);
    lv_obj_set_style_radius(g_tmr_sec_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_tmr_sec_btn, 0, 0);
    lv_obj_add_event_cb(g_tmr_sec_btn, timer_sec_cb, LV_EVENT_CLICKED, NULL);
    g_tmr_sec_lbl = lv_label_create(g_tmr_sec_btn);
    lv_obj_set_style_text_font(g_tmr_sec_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_tmr_sec_lbl, lv_color_hex(0xB7C4DC), 0);
    lv_obj_center(g_tmr_sec_lbl);

    add_applet_close_chevron(parent, 0x26C6DA);
    timer_refresh_ui();
    g_tmr_ui_timer = lv_timer_create(timer_ui_tick_cb, 100, NULL);
}

/* ---------- APPLET 3: CALENDAR (Outlook 365-Style Day / Week / Month) ---------- */
static bool cal_is_leap(int y) {
    return ((y % 4 == 0) && (y % 100 != 0)) || (y % 400 == 0);
}

static uint8_t cal_days_in_month(int y, int m) {
    static const uint8_t dim[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m < 1 || m > 12) return 30U;
    if (m == 2 && cal_is_leap(y)) return 29U;
    return dim[m - 1];
}

/* Sakamoto's algorithm: 0=Sun..6=Sat */
static int cal_weekday(int y, int m, int d) {
    static const uint8_t t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

static void cal_step_days(int *y, int *m, int *d, int delta) {
    while (delta > 0) {
        (*d)++;
        if (*d > (int)cal_days_in_month(*y, *m)) {
            *d = 1;
            (*m)++;
            if (*m > 12) { *m = 1; (*y)++; }
        }
        delta--;
    }
    while (delta < 0) {
        (*d)--;
        if (*d < 1) {
            (*m)--;
            if (*m < 1) { *m = 12; (*y)--; }
            *d = (int)cal_days_in_month(*y, *m);
        }
        delta++;
    }
}

static void cal_step_months(int *y, int *m, int *d, int delta) {
    *m += delta;
    while (*m > 12) { *m -= 12; (*y)++; }
    while (*m < 1)  { *m += 12; (*y)--; }
    int maxd = (int)cal_days_in_month(*y, *m);
    if (*d > maxd) *d = maxd;
}

static void cal_get_today(int *y, int *m, int *d, int *hour, int *min) {
    watch_state_t s;
    ws_get(&s);
    if (s.time_valid) {
        *y = s.time.tm_year + 1900;
        *m = s.time.tm_mon + 1;
        *d = s.time.tm_mday;
        if (hour) *hour = s.time.tm_hour;
        if (min)  *min  = s.time.tm_min;
    } else {
        *y = 2026; *m = 12; *d = 23;
        if (hour) *hour = 12;
        if (min)  *min  = 0;
    }
}

static void cal_ev_ymd(const ws_cal_event_t *ev, int *y, int *m, int *d, int *hm) {
    time_t t = (time_t)ev->local_ts;
    struct tm tm_ev;
    gmtime_r(&t, &tm_ev);
    *y = tm_ev.tm_year + 1900;
    *m = tm_ev.tm_mon + 1;
    *d = tm_ev.tm_mday;
    if (hm) *hm = tm_ev.tm_hour * 60 + tm_ev.tm_min;
}

static bool cal_same_ymd(int y1, int m1, int d1, int y2, int m2, int d2) {
    return (y1 == y2 && m1 == m2 && d1 == d2);
}

static uint8_t cal_count_events_on(int y, int m, int d, bool *has_all_day) {
    uint8_t total = ws_cal_count();
    uint8_t found = 0U;
    if (has_all_day) *has_all_day = false;
    for (uint8_t i = 0; i < total; i++) {
        ws_cal_event_t ev;
        if (!ws_cal_get_at(i, &ev)) continue;
        int ey, em, ed;
        cal_ev_ymd(&ev, &ey, &em, &ed, NULL);
        if (cal_same_ymd(ey, em, ed, y, m, d)) {
            found++;
            if (ev.all_day && has_all_day) *has_all_day = true;
        }
    }
    return found;
}

static void cal_fmt_time_short(int hm, bool is_12h, char *out, size_t cap) {
    int hh = (hm / 60) % 24;
    int mm = hm % 60;
    if (is_12h) {
        int h12 = hh % 12;
        if (h12 == 0) h12 = 12;
        if (mm == 0) {
            snprintf(out, cap, "%d%c", h12, (hh >= 12) ? 'P' : 'A');
        } else {
            snprintf(out, cap, "%d:%02d%c", h12, mm, (hh >= 12) ? 'P' : 'A');
        }
    } else {
        snprintf(out, cap, "%02d:%02d", hh, mm);
    }
}

/* Direct-drawn Outlook 365 Day View: pinned All-Day banner + stacked left-bar event cards */
static void cal_day_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx) return;

    int16_t ox = (int16_t)obj->coords.x1;
    int16_t oy = (int16_t)obj->coords.y1;
    int16_t ow = (int16_t)(obj->coords.x2 - obj->coords.x1 + 1);
    int16_t oh = (int16_t)(obj->coords.y2 - obj->coords.y1 + 1);

    uint8_t total = ws_cal_count();
    bool is_12h = ws_get_time_format_12h();
    ws_cal_event_t allday[2];
    uint8_t n_ad = 0U;
    ws_cal_event_t timed[4];
    uint8_t n_tm = 0U;
    uint8_t total_today = 0U;

    for (uint8_t i = 0; i < total; i++) {
        ws_cal_event_t ev;
        if (!ws_cal_get_at(i, &ev)) continue;
        int ey, em, ed;
        cal_ev_ymd(&ev, &ey, &em, &ed, NULL);
        if (!cal_same_ymd(ey, em, ed, g_cal_sel_y, g_cal_sel_m, g_cal_sel_d)) continue;
        total_today++;
        if (ev.all_day) {
            if (n_ad < 2U) allday[n_ad++] = ev;
        } else {
            if (n_tm < 4U) timed[n_tm++] = ev;
        }
    }

    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    lv_draw_label_dsc_t ld;
    lv_draw_label_dsc_init(&ld);
    ld.font = &lv_font_montserrat_12;
    ld.flag = LV_TEXT_FLAG_NONE;

    if (total_today == 0U) {
        ld.align = LV_TEXT_ALIGN_CENTER;
        ld.color = lv_color_hex(0x6D82A3);
        lv_area_t ta = { ox, (lv_coord_t)(oy + 22), (lv_coord_t)(ox + ow - 1), (lv_coord_t)(oy + 40) };
        lv_draw_label(draw_ctx, &ld, &ta, "No events scheduled", NULL);
        ld.color = lv_color_hex(0x4E6280);
        lv_area_t tb = { ox, (lv_coord_t)(oy + 44), (lv_coord_t)(ox + ow - 1), (lv_coord_t)(oy + 62) };
        lv_draw_label(draw_ctx, &ld, &tb, (total == 0U) ? "Tap Sync to pull from phone" : "Free day", NULL);
        return;
    }

    int16_t cur_y = oy;

    /* Pinned Outlook All-Day Banner */
    if (n_ad > 0U) {
        rd.radius = 5;
        rd.bg_color = lv_color_hex(0x102A44);
        rd.border_width = 0;
        lv_area_t ad_area = { (lv_coord_t)(ox + 4), cur_y, (lv_coord_t)(ox + ow - 5), (lv_coord_t)(cur_y + 18) };
        lv_draw_rect(draw_ctx, &rd, &ad_area);

        rd.radius = 2;
        rd.bg_color = lv_color_hex(0x42A5F5);
        lv_area_t bar = { (lv_coord_t)(ox + 4), cur_y, (lv_coord_t)(ox + 7), (lv_coord_t)(cur_y + 18) };
        lv_draw_rect(draw_ctx, &rd, &bar);

        char ad_txt[48];
        if (n_ad > 1U) {
            snprintf(ad_txt, sizeof(ad_txt), "ALL DAY: %.20s (+%u)", allday[0].title, (unsigned)(n_ad - 1U));
        } else {
            snprintf(ad_txt, sizeof(ad_txt), "ALL DAY: %.24s", allday[0].title[0] ? allday[0].title : "(Untitled)");
        }
        ld.align = LV_TEXT_ALIGN_LEFT;
        ld.color = lv_color_hex(0xBBDEFB);
        lv_area_t ta = { (lv_coord_t)(ox + 12), (lv_coord_t)(cur_y + 2), (lv_coord_t)(ox + ow - 8), (lv_coord_t)(cur_y + 17) };
        lv_draw_label(draw_ctx, &ld, &ta, ad_txt, NULL);
        cur_y += 23;
    }

    /* Stacked Outlook-style Timed Event Cards with Left Accent Bar */
    uint8_t max_cards = (n_ad > 0U) ? 2U : 3U;
    int16_t card_h = (n_ad > 0U) ? 28 : 26;
    static const uint32_t bar_cols[3] = { 0x00B8D4, 0xFFB300, 0x7C4DFF };

    for (uint8_t i = 0; i < n_tm && i < max_cards; i++) {
        if (cur_y + card_h > oy + oh) break;
        int ey, em, ed, hm = 0;
        cal_ev_ymd(&timed[i], &ey, &em, &ed, &hm);

        rd.radius = 5;
        rd.bg_color = lv_color_hex(0x0E1A2E);
        rd.border_color = lv_color_hex(0x1E3252);
        rd.border_width = 1;
        lv_area_t ca = { (lv_coord_t)(ox + 4), cur_y, (lv_coord_t)(ox + ow - 5), (lv_coord_t)(cur_y + card_h - 1) };
        lv_draw_rect(draw_ctx, &rd, &ca);

        rd.radius = 2;
        rd.bg_color = lv_color_hex(bar_cols[i % 3U]);
        rd.border_width = 0;
        lv_area_t bar = { (lv_coord_t)(ox + 4), cur_y, (lv_coord_t)(ox + 7), (lv_coord_t)(cur_y + card_h - 1) };
        lv_draw_rect(draw_ctx, &rd, &bar);

        char tbuf[10];
        cal_fmt_time_short(hm, is_12h, tbuf, sizeof(tbuf));
        ld.align = LV_TEXT_ALIGN_LEFT;
        ld.color = lv_color_hex(0x64B5F6);
        lv_area_t tm_a = { (lv_coord_t)(ox + 12), (lv_coord_t)(cur_y + 5), (lv_coord_t)(ox + 54), (lv_coord_t)(cur_y + 20) };
        lv_draw_label(draw_ctx, &ld, &tm_a, tbuf, NULL);

        ld.color = lv_color_white();
        lv_area_t ti_a = { (lv_coord_t)(ox + 56), (lv_coord_t)(cur_y + 5), (lv_coord_t)(ox + ow - 8), (lv_coord_t)(cur_y + 20) };
        lv_draw_label(draw_ctx, &ld, &ti_a, timed[i].title[0] ? timed[i].title : "(Untitled)", NULL);

        cur_y += (int16_t)(card_h + 4);
    }

    if (n_tm > max_cards) {
        char more[20];
        snprintf(more, sizeof(more), "+%u more", (unsigned)(n_tm - max_cards));
        ld.align = LV_TEXT_ALIGN_CENTER;
        ld.color = lv_color_hex(0x7D96BA);
        lv_area_t ma = { ox, (lv_coord_t)(oy + oh - 15), (lv_coord_t)(ox + ow - 1), (lv_coord_t)(oy + oh) };
        lv_draw_label(draw_ctx, &ld, &ma, more, NULL);
    }
}

/* Direct-drawn Outlook 365 Week View: 7-col time-block grid (06:00-22:00) + all-day band + now-line */
static void cal_week_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx) return;

    int16_t ox = (int16_t)obj->coords.x1;
    int16_t oy = (int16_t)obj->coords.y1;
    const int16_t col_w = 28; /* 7 * 28 = 196 */
    const int16_t hdr_h = 28;
    const int16_t ad_y  = (int16_t)(oy + hdr_h + 1);
    const int16_t grid_y = (int16_t)(ad_y + 6);
    const int16_t grid_h = 48; /* 06:00..22:00 = 16h -> 3 px/hour */

    int ty, tm, td, now_h, now_m;
    cal_get_today(&ty, &tm, &td, &now_h, &now_m);

    /* Find Sunday of selected week */
    int wy = g_cal_sel_y, wm = g_cal_sel_m, wd = g_cal_sel_d;
    int swd = cal_weekday(wy, wm, wd);
    cal_step_days(&wy, &wm, &wd, -swd);

    static const char *const wletters[7] = { "S", "M", "T", "W", "T", "F", "S" };
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    lv_draw_label_dsc_t ld;
    lv_draw_label_dsc_init(&ld);
    ld.font = &lv_font_montserrat_12;
    ld.align = LV_TEXT_ALIGN_CENTER;

    /* Subtle horizontal hour reference lines (06:00, 12:00, 18:00, 22:00) */
    lv_color_t line_c = lv_color_hex(0x18263D);
    rd.radius = 0;
    rd.border_width = 0;
    rd.bg_color = line_c;
    static const int16_t hr_offs[4] = { 0, 18, 36, 47 };
    for (int i = 0; i < 4; i++) {
        lv_area_t la = { ox, (lv_coord_t)(grid_y + hr_offs[i]), (lv_coord_t)(ox + 195), (lv_coord_t)(grid_y + hr_offs[i]) };
        lv_draw_rect(draw_ctx, &rd, &la);
    }

    int cy = wy, cm = wm, cd = wd;
    uint8_t total = ws_cal_count();
    for (int col = 0; col < 7; col++) {
        int16_t cx0 = (int16_t)(ox + col * col_w);
        bool is_today = cal_same_ymd(cy, cm, cd, ty, tm, td);
        bool is_sel   = cal_same_ymd(cy, cm, cd, g_cal_sel_y, g_cal_sel_m, g_cal_sel_d);

        /* Subtle selected column wash */
        if (is_sel) {
            rd.radius = 4;
            rd.bg_color = lv_color_hex(0x0E1F38);
            rd.border_width = 0;
            lv_area_t sc = { (lv_coord_t)(cx0 + 1), oy, (lv_coord_t)(cx0 + col_w - 2), (lv_coord_t)(grid_y + grid_h - 1) };
            lv_draw_rect(draw_ctx, &rd, &sc);
        }

        /* Weekday initial */
        ld.color = is_today ? lv_color_hex(0x64B5F6) : lv_color_hex(0x7084A4);
        lv_area_t wl = { cx0, oy, (lv_coord_t)(cx0 + col_w - 1), (lv_coord_t)(oy + 12) };
        lv_draw_label(draw_ctx, &ld, &wl, wletters[col], NULL);

        /* Day number badge (today = filled blue pill, selected = outline ring) */
        if (is_today) {
            rd.radius = LV_RADIUS_CIRCLE;
            rd.bg_color = lv_color_hex(0x1E88E5);
            rd.border_width = 0;
            lv_area_t ba = { (lv_coord_t)(cx0 + 5), (lv_coord_t)(oy + 12), (lv_coord_t)(cx0 + col_w - 6), (lv_coord_t)(oy + 27) };
            lv_draw_rect(draw_ctx, &rd, &ba);
        } else if (is_sel) {
            rd.radius = LV_RADIUS_CIRCLE;
            rd.bg_color = lv_color_hex(0x0E1F38);
            rd.border_color = lv_color_hex(0x64B5F6);
            rd.border_width = 1;
            lv_area_t ba = { (lv_coord_t)(cx0 + 5), (lv_coord_t)(oy + 12), (lv_coord_t)(cx0 + col_w - 6), (lv_coord_t)(oy + 27) };
            lv_draw_rect(draw_ctx, &rd, &ba);
        }
        char db[4];
        snprintf(db, sizeof(db), "%d", cd);
        ld.color = is_today ? lv_color_white() : (is_sel ? lv_color_hex(0xBBDEFB) : lv_color_hex(0xC5D1E5));
        lv_area_t dl = { cx0, (lv_coord_t)(oy + 13), (lv_coord_t)(cx0 + col_w - 1), (lv_coord_t)(oy + 27) };
        lv_draw_label(draw_ctx, &ld, &dl, db, NULL);

        /* Column events: all-day band + proportional timed Outlook blocks */
        for (uint8_t i = 0; i < total; i++) {
            ws_cal_event_t ev;
            if (!ws_cal_get_at(i, &ev)) continue;
            int ey, em, ed, hm = 0;
            cal_ev_ymd(&ev, &ey, &em, &ed, &hm);
            if (!cal_same_ymd(ey, em, ed, cy, cm, cd)) continue;

            if (ev.all_day) {
                rd.radius = 2;
                rd.bg_color = lv_color_hex(0x42A5F5);
                rd.border_width = 0;
                lv_area_t ab = { (lv_coord_t)(cx0 + 3), ad_y, (lv_coord_t)(cx0 + col_w - 4), (lv_coord_t)(ad_y + 3) };
                lv_draw_rect(draw_ctx, &rd, &ab);
            } else {
                int s_min = hm - 360; /* relative to 06:00 */
                if (s_min < 0) s_min = 0;
                if (s_min > 930) s_min = 930;
                int dur_m = (ev.duration_sec >= 900U) ? (int)(ev.duration_sec / 60U) : 60;
                int16_t y1 = (int16_t)(grid_y + (s_min * grid_h) / 960);
                int16_t h = (int16_t)((dur_m * grid_h) / 960);
                if (h < 5) h = 5;
                int16_t y2 = (int16_t)(y1 + h);
                if (y2 > grid_y + grid_h - 1) y2 = (int16_t)(grid_y + grid_h - 1);

                rd.radius = 2;
                rd.bg_color = lv_color_hex(0x00B8D4);
                rd.border_width = 0;
                lv_area_t eb = { (lv_coord_t)(cx0 + 5), y1, (lv_coord_t)(cx0 + col_w - 6), y2 };
                lv_draw_rect(draw_ctx, &rd, &eb);
            }
        }

        /* Current time horizontal bar on today's column */
        if (is_today) {
            int nm = (now_h * 60 + now_m) - 360;
            if (nm >= 0 && nm <= 960) {
                int16_t ny = (int16_t)(grid_y + (nm * grid_h) / 960);
                rd.radius = 0;
                rd.bg_color = lv_color_hex(0xFF5252);
                rd.border_width = 0;
                lv_area_t nl = { (lv_coord_t)(cx0 + 2), ny, (lv_coord_t)(cx0 + col_w - 3), (lv_coord_t)(ny + 1) };
                lv_draw_rect(draw_ctx, &rd, &nl);
            }
        }

        /* Subtle vertical column divider */
        if (col > 0) {
            rd.radius = 0;
            rd.bg_color = lv_color_hex(0x132033);
            rd.border_width = 0;
            lv_area_t vl = { cx0, grid_y, cx0, (lv_coord_t)(grid_y + grid_h - 1) };
            lv_draw_rect(draw_ctx, &rd, &vl);
        }

        cal_step_days(&cy, &cm, &cd, 1);
    }
}

/* Direct-drawn Month View: 7x6 grid with today circle & event-day indicator dots */
static void cal_month_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx) return;

    int16_t ox = (int16_t)obj->coords.x1;
    int16_t oy = (int16_t)obj->coords.y1;
    const int16_t col_w = 28; /* 7 * 28 = 196 */
    const int16_t row_h = 13;

    int ty, tm, td;
    cal_get_today(&ty, &tm, &td, NULL, NULL);

    static const char *const wletters[7] = { "S", "M", "T", "W", "T", "F", "S" };
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    lv_draw_label_dsc_t ld;
    lv_draw_label_dsc_init(&ld);
    ld.font = &lv_font_montserrat_12;
    ld.align = LV_TEXT_ALIGN_CENTER;

    ld.color = lv_color_hex(0x6C82A4);
    for (int c = 0; c < 7; c++) {
        lv_area_t wa = { (lv_coord_t)(ox + c * col_w), oy, (lv_coord_t)(ox + (c + 1) * col_w - 1), (lv_coord_t)(oy + 12) };
        lv_draw_label(draw_ctx, &ld, &wa, wletters[c], NULL);
    }

    int first_wd = cal_weekday(g_cal_sel_y, g_cal_sel_m, 1);
    int dim = (int)cal_days_in_month(g_cal_sel_y, g_cal_sel_m);

    for (int day = 1; day <= dim; day++) {
        int slot = first_wd + (day - 1);
        int row = slot / 7;
        int col = slot % 7;
        if (row >= 6) break;

        int16_t cx0 = (int16_t)(ox + col * col_w);
        int16_t ry0 = (int16_t)(oy + 14 + row * row_h);
        bool is_today = cal_same_ymd(g_cal_sel_y, g_cal_sel_m, day, ty, tm, td);
        bool is_sel = (day == g_cal_sel_d);
        bool has_ad = false;
        uint8_t ev_cnt = cal_count_events_on(g_cal_sel_y, g_cal_sel_m, day, &has_ad);

        if (is_today) {
            rd.radius = LV_RADIUS_CIRCLE;
            rd.bg_color = lv_color_hex(0x1E88E5);
            rd.border_width = 0;
            lv_area_t ba = { (lv_coord_t)(cx0 + 5), ry0, (lv_coord_t)(cx0 + col_w - 6), (lv_coord_t)(ry0 + row_h - 1) };
            lv_draw_rect(draw_ctx, &rd, &ba);
        } else if (is_sel) {
            rd.radius = LV_RADIUS_CIRCLE;
            rd.bg_color = lv_color_hex(0x0E1F38);
            rd.border_color = lv_color_hex(0x64B5F6);
            rd.border_width = 1;
            lv_area_t ba = { (lv_coord_t)(cx0 + 5), ry0, (lv_coord_t)(cx0 + col_w - 6), (lv_coord_t)(ry0 + row_h - 1) };
            lv_draw_rect(draw_ctx, &rd, &ba);
        }

        char db[4];
        snprintf(db, sizeof(db), "%d", day);
        ld.color = is_today ? lv_color_white() : ((ev_cnt > 0U) ? lv_color_hex(0x90CAF9) : lv_color_hex(0xB8C6DC));
        lv_area_t da = { cx0, ry0, (lv_coord_t)(cx0 + col_w - 1), (lv_coord_t)(ry0 + row_h) };
        lv_draw_label(draw_ctx, &ld, &da, db, NULL);

        if (ev_cnt > 0U) {
            rd.radius = 1;
            rd.bg_color = has_ad ? lv_color_hex(0x42A5F5) : lv_color_hex(0x00E5FF);
            rd.border_width = 0;
            lv_area_t dot = { (lv_coord_t)(cx0 + 11), (lv_coord_t)(ry0 + row_h - 1),
                              (lv_coord_t)(cx0 + 16), (lv_coord_t)(ry0 + row_h) };
            lv_draw_rect(draw_ctx, &rd, &dot);
        }
    }
}

static void cal_set_view(uint8_t mode) {
    g_cal_view_mode = (mode <= 2U) ? mode : 0U;
    if (g_cal_day_view)   { if (g_cal_view_mode == 0U) lv_obj_clear_flag(g_cal_day_view, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(g_cal_day_view, LV_OBJ_FLAG_HIDDEN); }
    if (g_cal_week_view)  { if (g_cal_view_mode == 1U) lv_obj_clear_flag(g_cal_week_view, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(g_cal_week_view, LV_OBJ_FLAG_HIDDEN); }
    if (g_cal_month_view) { if (g_cal_view_mode == 2U) lv_obj_clear_flag(g_cal_month_view, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(g_cal_month_view, LV_OBJ_FLAG_HIDDEN); }
    set_seg_active(g_cal_seg_day, g_cal_view_mode == 0U, 0x42A5F5, 0x1E88E5);
    set_seg_active(g_cal_seg_wk,  g_cal_view_mode == 1U, 0x42A5F5, 0x1E88E5);
    set_seg_active(g_cal_seg_mo,  g_cal_view_mode == 2U, 0x42A5F5, 0x1E88E5);
    ui_refresh_calendar();
}

static void cal_trough_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    cal_set_view((uint8_t)trough_hit_idx(obj, 3));
}

static void cal_wk_click_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_indev_t *indev = lv_indev_get_act();
    if (!obj || !indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    int col = (pt.x - obj->coords.x1) / 28;
    if (col < 0) col = 0;
    if (col > 6) col = 6;

    int wy = g_cal_sel_y, wm = g_cal_sel_m, wd = g_cal_sel_d;
    int swd = cal_weekday(wy, wm, wd);
    cal_step_days(&wy, &wm, &wd, col - swd);
    usonic_play_pattern(USONIC_PAT_CLICK);
    if (cal_same_ymd(wy, wm, wd, g_cal_sel_y, g_cal_sel_m, g_cal_sel_d)) {
        cal_set_view(0U); /* Second tap on selected day opens Outlook Day view */
    } else {
        g_cal_sel_y = (int16_t)wy;
        g_cal_sel_m = (uint8_t)wm;
        g_cal_sel_d = (uint8_t)wd;
        ui_refresh_calendar();
    }
}

static void cal_wk_sum_click_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    cal_set_view(0U);
}

static void cal_mo_click_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_indev_t *indev = lv_indev_get_act();
    if (!obj || !indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    int col = (pt.x - obj->coords.x1) / 28;
    int row = (pt.y - obj->coords.y1 - 14) / 13;
    if (col < 0 || col > 6 || row < 0 || row > 5) return;
    int first_wd = cal_weekday(g_cal_sel_y, g_cal_sel_m, 1);
    int day = row * 7 + col - first_wd + 1;
    int dim = (int)cal_days_in_month(g_cal_sel_y, g_cal_sel_m);
    if (day < 1 || day > dim) return;
    usonic_play_pattern(USONIC_PAT_CLICK);
    g_cal_sel_d = (uint8_t)day;
    cal_set_view(0U);
}

static void cal_prev_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    int y = g_cal_sel_y, m = g_cal_sel_m, d = g_cal_sel_d;
    if (g_cal_view_mode == 0U)      cal_step_days(&y, &m, &d, -1);
    else if (g_cal_view_mode == 1U) cal_step_days(&y, &m, &d, -7);
    else                            cal_step_months(&y, &m, &d, -1);
    g_cal_sel_y = (int16_t)y; g_cal_sel_m = (uint8_t)m; g_cal_sel_d = (uint8_t)d;
    ui_refresh_calendar();
}

static void cal_next_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    int y = g_cal_sel_y, m = g_cal_sel_m, d = g_cal_sel_d;
    if (g_cal_view_mode == 0U)      cal_step_days(&y, &m, &d, 1);
    else if (g_cal_view_mode == 1U) cal_step_days(&y, &m, &d, 7);
    else                            cal_step_months(&y, &m, &d, 1);
    g_cal_sel_y = (int16_t)y; g_cal_sel_m = (uint8_t)m; g_cal_sel_d = (uint8_t)d;
    ui_refresh_calendar();
}

static void cal_sync_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    gadgetbridge_tx_force_calendar_sync();
    if (g_cal_hdr_lbl) {
        lv_label_set_text(g_cal_hdr_lbl, "Syncing...");
    }
}

void ui_refresh_calendar(void) {
    ui_refresh_launcher_subs();
    if (g_active_applet != APPLET_CALENDAR || !g_cal_hdr_lbl) return;

    static const char *const mons[12] = {
        "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
        "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"
    };
    static const char *const wdays[7] = { "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
    int mi = (g_cal_sel_m >= 1U && g_cal_sel_m <= 12U) ? (g_cal_sel_m - 1U) : 0;
    char buf[40];

    if (g_cal_view_mode == 0U) {
        int wd = cal_weekday(g_cal_sel_y, g_cal_sel_m, g_cal_sel_d);
        int ty, tm, td;
        cal_get_today(&ty, &tm, &td, NULL, NULL);
        if (cal_same_ymd(g_cal_sel_y, g_cal_sel_m, g_cal_sel_d, ty, tm, td)) {
            snprintf(buf, sizeof(buf), "TODAY  %s %d", mons[mi], (int)g_cal_sel_d);
        } else {
            snprintf(buf, sizeof(buf), "%s  %s %d", wdays[wd], mons[mi], (int)g_cal_sel_d);
        }
        lv_label_set_text(g_cal_hdr_lbl, buf);
        if (g_cal_day_canvas) lv_obj_invalidate(g_cal_day_canvas);
    } else if (g_cal_view_mode == 1U) {
        int wy = g_cal_sel_y, wm = g_cal_sel_m, wd = g_cal_sel_d;
        cal_step_days(&wy, &wm, &wd, -cal_weekday(wy, wm, wd));
        int ey = wy, em = wm, ed = wd;
        cal_step_days(&ey, &em, &ed, 6);
        snprintf(buf, sizeof(buf), "%s %d - %s %d", mons[wm - 1], wd, mons[em - 1], ed);
        lv_label_set_text(g_cal_hdr_lbl, buf);
        if (g_cal_wk_canvas) lv_obj_invalidate(g_cal_wk_canvas);

        if (g_cal_wk_sum_lbl) {
            uint8_t total = ws_cal_count();
            uint8_t cnt = 0U;
            const char *first_title = NULL;
            for (uint8_t i = 0; i < total; i++) {
                ws_cal_event_t ev;
                if (!ws_cal_get_at(i, &ev)) continue;
                int evy, evm, evd;
                cal_ev_ymd(&ev, &evy, &evm, &evd, NULL);
                if (cal_same_ymd(evy, evm, evd, g_cal_sel_y, g_cal_sel_m, g_cal_sel_d)) {
                    if (!first_title) first_title = ev.title;
                    cnt++;
                }
            }
            if (cnt == 0U) {
                snprintf(buf, sizeof(buf), "%s %d: Free", wdays[cal_weekday(g_cal_sel_y, g_cal_sel_m, g_cal_sel_d)], (int)g_cal_sel_d);
            } else if (cnt == 1U && first_title && first_title[0]) {
                snprintf(buf, sizeof(buf), "%d: %.20s", (int)g_cal_sel_d, first_title);
            } else {
                snprintf(buf, sizeof(buf), "%d: %u events (tap)", (int)g_cal_sel_d, (unsigned)cnt);
            }
            lv_label_set_text(g_cal_wk_sum_lbl, buf);
        }
    } else {
        snprintf(buf, sizeof(buf), "%s %d", mons[mi], (int)g_cal_sel_y);
        lv_label_set_text(g_cal_hdr_lbl, buf);
        if (g_cal_mo_canvas) lv_obj_invalidate(g_cal_mo_canvas);
    }
}

static void build_calendar_applet(lv_obj_t *parent) {
    add_applet_backdrop(parent, 0x42A5F5);

    if (!g_cal_date_inited) {
        int ty, tm, td;
        cal_get_today(&ty, &tm, &td, NULL, NULL);
        g_cal_sel_y = (int16_t)ty;
        g_cal_sel_m = (uint8_t)tm;
        g_cal_sel_d = (uint8_t)td;
        g_cal_date_inited = true;
    }

    /* Top Segmented Capsule Switcher: [ Day | Wk | Mo ] */
    lv_obj_t *cal_trough = lv_obj_create(parent);
    lv_obj_set_size(cal_trough, 146, 26);
    lv_obj_align(cal_trough, LV_ALIGN_TOP_MID, 0, 26);
    lv_obj_add_style(cal_trough, &style_trough, 0);
    lv_obj_clear_flag(cal_trough, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(cal_trough, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(cal_trough, 12);
    lv_obj_add_event_cb(cal_trough, cal_trough_cb, LV_EVENT_CLICKED, NULL);

    static const char *const seg_lbls[3] = { "Day", "Wk", "Mo" };
    lv_obj_t **seg_ptrs[3] = { &g_cal_seg_day, &g_cal_seg_wk, &g_cal_seg_mo };
    for (int i = 0; i < 3; i++) {
        *seg_ptrs[i] = lv_btn_create(cal_trough);
        lv_obj_set_size(*seg_ptrs[i], 46, 20);
        lv_obj_set_pos(*seg_ptrs[i], 2 + i * 47, 2);
        lv_obj_set_style_radius(*seg_ptrs[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(*seg_ptrs[i], 0, 0);
        lv_obj_set_style_shadow_width(*seg_ptrs[i], 0, 0);
        lv_obj_set_style_pad_all(*seg_ptrs[i], 0, 0);
        lv_obj_clear_flag(*seg_ptrs[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *l = lv_label_create(*seg_ptrs[i]);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
        lv_label_set_text(l, seg_lbls[i]);
        lv_obj_center(l);
    }

    /* Date / Range Header */
    g_cal_hdr_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_cal_hdr_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_cal_hdr_lbl, 1, 0);
    lv_obj_set_style_text_color(g_cal_hdr_lbl, lv_color_hex(0x64B5F6), 0);
    lv_obj_align(g_cal_hdr_lbl, LV_ALIGN_TOP_MID, 0, 56);

    /* VIEW 0: Outlook 365 Day View */
    g_cal_day_view = lv_obj_create(parent);
    lv_obj_set_size(g_cal_day_view, 200, 92);
    lv_obj_align(g_cal_day_view, LV_ALIGN_TOP_MID, 0, 72);
    lv_obj_set_style_bg_opa(g_cal_day_view, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_cal_day_view, 0, 0);
    lv_obj_set_style_pad_all(g_cal_day_view, 0, 0);
    lv_obj_clear_flag(g_cal_day_view, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_cal_day_canvas = lv_obj_create(g_cal_day_view);
    lv_obj_set_size(g_cal_day_canvas, 200, 92);
    lv_obj_set_pos(g_cal_day_canvas, 0, 0);
    lv_obj_set_style_bg_opa(g_cal_day_canvas, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_cal_day_canvas, 0, 0);
    lv_obj_set_style_pad_all(g_cal_day_canvas, 0, 0);
    lv_obj_clear_flag(g_cal_day_canvas, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_cal_day_canvas, cal_day_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    /* VIEW 1: Outlook 365 Week View */
    g_cal_week_view = lv_obj_create(parent);
    lv_obj_set_size(g_cal_week_view, 196, 102);
    lv_obj_align(g_cal_week_view, LV_ALIGN_TOP_MID, 0, 70);
    lv_obj_set_style_bg_opa(g_cal_week_view, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_cal_week_view, 0, 0);
    lv_obj_set_style_pad_all(g_cal_week_view, 0, 0);
    lv_obj_clear_flag(g_cal_week_view, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_cal_wk_canvas = lv_obj_create(g_cal_week_view);
    lv_obj_set_size(g_cal_wk_canvas, 196, 84);
    lv_obj_set_pos(g_cal_wk_canvas, 0, 0);
    lv_obj_set_style_bg_opa(g_cal_wk_canvas, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_cal_wk_canvas, 0, 0);
    lv_obj_set_style_pad_all(g_cal_wk_canvas, 0, 0);
    lv_obj_clear_flag(g_cal_wk_canvas, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_cal_wk_canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_cal_wk_canvas, cal_week_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(g_cal_wk_canvas, cal_wk_click_cb, LV_EVENT_CLICKED, NULL);

    g_cal_wk_sum_lbl = lv_label_create(g_cal_week_view);
    lv_obj_set_style_text_font(g_cal_wk_sum_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_cal_wk_sum_lbl, lv_color_hex(0xBBDEFB), 0);
    lv_obj_set_style_text_align(g_cal_wk_sum_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(g_cal_wk_sum_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_size(g_cal_wk_sum_lbl, 190, 16);
    lv_obj_align(g_cal_wk_sum_lbl, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(g_cal_wk_sum_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_cal_wk_sum_lbl, cal_wk_sum_click_cb, LV_EVENT_CLICKED, NULL);

    /* VIEW 2: Compact Month Grid */
    g_cal_month_view = lv_obj_create(parent);
    lv_obj_set_size(g_cal_month_view, 196, 94);
    lv_obj_align(g_cal_month_view, LV_ALIGN_TOP_MID, 0, 72);
    lv_obj_set_style_bg_opa(g_cal_month_view, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_cal_month_view, 0, 0);
    lv_obj_set_style_pad_all(g_cal_month_view, 0, 0);
    lv_obj_clear_flag(g_cal_month_view, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_cal_mo_canvas = lv_obj_create(g_cal_month_view);
    lv_obj_set_size(g_cal_mo_canvas, 196, 94);
    lv_obj_set_pos(g_cal_mo_canvas, 0, 0);
    lv_obj_set_style_bg_opa(g_cal_mo_canvas, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_cal_mo_canvas, 0, 0);
    lv_obj_set_style_pad_all(g_cal_mo_canvas, 0, 0);
    lv_obj_clear_flag(g_cal_mo_canvas, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_cal_mo_canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_cal_mo_canvas, cal_month_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(g_cal_mo_canvas, cal_mo_click_cb, LV_EVENT_CLICKED, NULL);

    /* Action Row: [<] [ Sync ] [>] */
    g_cal_btn_prev = lv_btn_create(parent);
    lv_obj_set_size(g_cal_btn_prev, 32, 26);
    lv_obj_set_pos(g_cal_btn_prev, 44, 172);
    lv_obj_set_ext_click_area(g_cal_btn_prev, 8);
    apply_btn_polish(g_cal_btn_prev);
    lv_obj_set_style_border_color(g_cal_btn_prev, lv_color_hex(0x42A5F5), 0);
    lv_obj_set_style_border_width(g_cal_btn_prev, 1, 0);
    lv_obj_set_style_radius(g_cal_btn_prev, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_cal_btn_prev, 0, 0);
    lv_obj_add_event_cb(g_cal_btn_prev, cal_prev_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lp = lv_label_create(g_cal_btn_prev);
    lv_obj_set_style_text_font(lp, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lp, lv_color_hex(0x64B5F6), 0);
    lv_label_set_text(lp, LV_SYMBOL_LEFT);
    lv_obj_center(lp);

    lv_obj_t *btn_sync = lv_btn_create(parent);
    lv_obj_set_size(btn_sync, 72, 26);
    lv_obj_set_pos(btn_sync, 84, 172);
    lv_obj_set_ext_click_area(btn_sync, 6);
    apply_btn_polish(btn_sync);
    lv_obj_set_style_border_color(btn_sync, lv_color_hex(0x42A5F5), 0);
    lv_obj_set_style_border_width(btn_sync, 1, 0);
    lv_obj_set_style_radius(btn_sync, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_sync, 0, 0);
    lv_obj_add_event_cb(btn_sync, cal_sync_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lsy = lv_label_create(btn_sync);
    lv_obj_set_style_text_font(lsy, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lsy, lv_color_hex(0x90CAF9), 0);
    lv_label_set_text(lsy, LV_SYMBOL_REFRESH " Sync");
    lv_obj_center(lsy);

    g_cal_btn_next = lv_btn_create(parent);
    lv_obj_set_size(g_cal_btn_next, 32, 26);
    lv_obj_set_pos(g_cal_btn_next, 164, 172);
    lv_obj_set_ext_click_area(g_cal_btn_next, 8);
    apply_btn_polish(g_cal_btn_next);
    lv_obj_set_style_border_color(g_cal_btn_next, lv_color_hex(0x42A5F5), 0);
    lv_obj_set_style_border_width(g_cal_btn_next, 1, 0);
    lv_obj_set_style_radius(g_cal_btn_next, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_cal_btn_next, 0, 0);
    lv_obj_add_event_cb(g_cal_btn_next, cal_next_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ln = lv_label_create(g_cal_btn_next);
    lv_obj_set_style_text_font(ln, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(ln, lv_color_hex(0x64B5F6), 0);
    lv_label_set_text(ln, LV_SYMBOL_RIGHT);
    lv_obj_center(ln);

    add_applet_close_chevron(parent, 0x42A5F5);
    cal_set_view(g_cal_view_mode);
}

/* MAX30102 HR / SpO2 applet handles (cleared in clear_applet_handles) */
static lv_obj_t *g_hr_val_lbl = NULL;
static lv_obj_t *g_hr_sec_lbl = NULL;
static lv_obj_t *g_hr_status_lbl = NULL;
static lv_obj_t *g_hr_btn_lbl = NULL;
static lv_obj_t *g_hr_wave_box = NULL;
static lv_obj_t *g_spo2_arc = NULL;
static bool      g_hr_built_present = false;

/* ---------- LAZY APPLET LIFECYCLE ---------- */
static void clear_applet_handles(void) {
    if (g_tmr_ui_timer) {
        lv_timer_del(g_tmr_ui_timer);
        g_tmr_ui_timer = NULL;
    }
    g_tmr_seg_sw = g_tmr_seg_cd = g_tmr_arc = NULL;
    g_tmr_time_lbl = g_tmr_lap_lbl = g_tmr_presets_row = NULL;
    for (uint8_t i = 0; i < 5U; i++) g_tmr_preset_btns[i] = NULL;
    g_tmr_pri_btn = g_tmr_pri_lbl = g_tmr_sec_btn = g_tmr_sec_lbl = NULL;

    g_cal_seg_day = g_cal_seg_wk = g_cal_seg_mo = NULL;
    g_cal_day_view = g_cal_week_view = g_cal_month_view = NULL;
    g_cal_hdr_lbl = g_cal_day_canvas = g_cal_wk_canvas = NULL;
    g_cal_wk_sum_lbl = g_cal_mo_canvas = NULL;
    g_cal_btn_prev = g_cal_btn_next = NULL;

    g_wx_loc_lbl = g_wx_icon_box = g_wx_temp_lbl = g_wx_unit_lbl = NULL;
    g_wx_cond_lbl = g_wx_hi_lbl = g_wx_lo_lbl = NULL;
    g_wx_hum_lbl = g_wx_rain_lbl = g_wx_wind_lbl = NULL;

    g_med_state_lbl = g_med_track_lbl = g_med_artist_lbl = NULL;
    g_med_play_lbl = g_med_vol_arc = g_med_vol_lbl = NULL;

    g_fp_btn = g_fp_icon_lbl = g_fp_lbl = g_fp_status_lbl = NULL;

    for (uint8_t i = 0; i < WF_COUNT; i++) g_btn_faces[i] = NULL;
    for (uint8_t i = 0; i < 5U; i++) g_btn_accents[i] = NULL;
    for (uint8_t i = 0; i < 3U; i++) g_btn_nred[i] = NULL;
    g_lbl_tz_val = NULL;
    g_btn_slot_sd = g_btn_slot_usonic = g_lbl_slot_status = NULL;
    for (uint8_t i = 0; i < 3U; i++) g_btn_alert_mode[i] = NULL;

    g_alm_editing = false;
    for (uint8_t i = 0; i < ALARM_COUNT; i++) {
        g_alm_time_lbl[i] = g_alm_tag_lbl[i] = g_alm_sw_btn[i] = g_alm_sw_lbl[i] = NULL;
    }
    g_alm_ed_h_lbl = g_alm_ed_m_lbl = g_alm_ed_ampm_lbl = NULL;
    g_alm_ed_rep_btn = g_alm_ed_rep_lbl = NULL;

    g_photo_showing_img = false;
    g_photo_redraw_req = false;
    g_note_title_lbl = g_note_body_lbl = g_note_page_lbl = NULL;
    g_note_btn_prev = g_note_btn_next = NULL;

    g_hr_val_lbl = g_hr_sec_lbl = g_hr_status_lbl = g_hr_btn_lbl = NULL;
    g_hr_wave_box = g_spo2_arc = NULL;
    g_hr_built_present = false;
}

/* ============================================================================== */
/* HEART RATE & SpO2 APPLETS (MAX30102 @ I2C1 0x57, graceful missing-HW fallback) */
/* ============================================================================== */
static void hr_retry_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    ws_hr_request_reprobe();
}

static void hr_toggle_meas_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    ws_hr_request_measure(!ws_hr_is_measure_requested());
}

static void hr_switch_mode_cb(lv_event_t *e) {
    applet_id_t target = (applet_id_t)(uintptr_t)lv_event_get_user_data(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    applet_open(target);
}

static void hr_wave_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area) return;

    int8_t wave[MAX30102_WAVE_LEN];
    max30102_get_wave(wave);

    int16_t x0 = obj->coords.x1;
    int16_t y0 = obj->coords.y1;
    int16_t w = (int16_t)(obj->coords.x2 - obj->coords.x1);
    int16_t h = (int16_t)(obj->coords.y2 - obj->coords.y1);
    int16_t mid_y = (int16_t)(y0 + h / 2);

    const lv_area_t *clip = draw_ctx->clip_area;
    lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
    lv_color_t *buf = (lv_color_t *)draw_ctx->buf;
    int16_t bx = draw_ctx->buf_area->x1, by = draw_ctx->buf_area->y1;

    /* Baseline grid rule */
    lv_color_t grid = lv_color_hex(0x2A1A22);
    for (int16_t x = x0; x <= x0 + w; x += 3) {
        plot_px_clip(buf, stride, bx, by, clip, x, mid_y, grid);
    }

    lv_color_t line_col = lv_color_hex(0xFF5252);
    int16_t prev_x = x0;
    int16_t prev_y = (int16_t)(mid_y - ((int32_t)wave[0] * (h / 2 - 2)) / 100);
    for (uint8_t i = 1U; i < MAX30102_WAVE_LEN; i++) {
        int16_t nx = (int16_t)(x0 + ((int32_t)i * w) / (MAX30102_WAVE_LEN - 1U));
        int16_t ny = (int16_t)(mid_y - ((int32_t)wave[i] * (h / 2 - 2)) / 100);
        int16_t dx = nx - prev_x;
        int16_t dy = ny - prev_y;
        int16_t steps = (abs(dx) > abs(dy)) ? abs(dx) : abs(dy);
        if (steps == 0) steps = 1;
        for (int16_t s = 0; s <= steps; s++) {
            int16_t px = (int16_t)(prev_x + (dx * s) / steps);
            int16_t py = (int16_t)(prev_y + (dy * s) / steps);
            plot_px_clip(buf, stride, bx, by, clip, px, py, line_col);
            plot_px_clip(buf, stride, bx, by, clip, px, (int16_t)(py + 1), line_col);
        }
        prev_x = nx;
        prev_y = ny;
    }
}

static void build_hr_missing_view(lv_obj_t *parent, const char *title_txt, uint32_t accent_hex) {
    add_applet_backdrop(parent, accent_hex);

    lv_obj_t *hdr = lv_label_create(parent);
    lv_obj_set_style_text_font(hdr, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(hdr, 2, 0);
    lv_obj_set_style_text_color(hdr, lv_color_hex(accent_hex), 0);
    lv_label_set_text(hdr, title_txt);
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 26);

    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 186, 108);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, -4);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x0E1626), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x283A57), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *t = lv_label_create(card);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(t, lv_color_white(), 0);
    lv_label_set_text(t, "MAX30102 Not Found");
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 6);

    lv_obj_t *msg = lv_label_create(card);
    lv_obj_set_style_text_font(msg, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(msg, lv_color_hex(0x94A3B8), 0);
    lv_obj_set_style_text_align(msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(msg, 162);
    lv_label_set_text(msg, "Wire sensor to:\n3V3, GND, D4, D5");
    lv_obj_align(msg, LV_ALIGN_CENTER, 0, 12);

    lv_obj_t *retry = lv_btn_create(parent);
    lv_obj_set_size(retry, 112, 32);
    lv_obj_align(retry, LV_ALIGN_CENTER, 0, 72);
    lv_obj_set_style_bg_color(retry, lv_color_hex(0x132238), 0);
    lv_obj_set_style_border_color(retry, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_border_width(retry, 1, 0);
    lv_obj_set_style_radius(retry, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(retry, 0, 0);
    lv_obj_add_style(retry, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(retry, hr_retry_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *rl = lv_label_create(retry);
    lv_obj_set_style_text_font(rl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(rl, lv_color_hex(accent_hex), 0);
    lv_label_set_text(rl, "Retry Scan");
    lv_obj_center(rl);

    add_applet_close_chevron(parent, accent_hex);
}

static void build_hr_applet(lv_obj_t *parent) {
    ws_hr_t hr;
    ws_get_hr(&hr);
    g_hr_built_present = hr.present;
    if (!hr.present) {
        build_hr_missing_view(parent, "HEART RATE", 0xFF5252);
        return;
    }

    add_applet_backdrop(parent, 0xFF5252);
    ws_hr_request_measure(true);

    lv_obj_t *hdr = lv_label_create(parent);
    lv_obj_set_style_text_font(hdr, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(hdr, 2, 0);
    lv_obj_set_style_text_color(hdr, lv_color_hex(0xFF5252), 0);
    lv_label_set_text(hdr, "HEART RATE");
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 22);

    g_hr_val_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_hr_val_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(g_hr_val_lbl, lv_color_white(), 0);
    lv_label_set_text(g_hr_val_lbl, "--");
    lv_obj_align(g_hr_val_lbl, LV_ALIGN_CENTER, -10, -40);

    lv_obj_t *unit = lv_label_create(parent);
    lv_obj_set_style_text_font(unit, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(unit, lv_color_hex(0xFF8A80), 0);
    lv_label_set_text(unit, "BPM");
    lv_obj_align(unit, LV_ALIGN_CENTER, 46, -26);

    g_hr_sec_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_hr_sec_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hr_sec_lbl, lv_color_hex(0x29B6F6), 0);
    lv_label_set_text(g_hr_sec_lbl, "SpO2: --%");
    lv_obj_align(g_hr_sec_lbl, LV_ALIGN_CENTER, 0, -6);

    /* Live PPG Pulse Waveform Canvas */
    g_hr_wave_box = lv_obj_create(parent);
    lv_obj_set_size(g_hr_wave_box, 152, 30);
    lv_obj_align(g_hr_wave_box, LV_ALIGN_CENTER, 0, 20);
    lv_obj_set_style_bg_color(g_hr_wave_box, lv_color_hex(0x14080C), 0);
    lv_obj_set_style_bg_opa(g_hr_wave_box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_hr_wave_box, lv_color_hex(0x4D1E26), 0);
    lv_obj_set_style_border_width(g_hr_wave_box, 1, 0);
    lv_obj_set_style_radius(g_hr_wave_box, 6, 0);
    lv_obj_set_style_pad_all(g_hr_wave_box, 0, 0);
    lv_obj_clear_flag(g_hr_wave_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_hr_wave_box, hr_wave_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    g_hr_status_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_hr_status_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hr_status_lbl, lv_color_hex(0x94A3B8), 0);
    lv_label_set_text(g_hr_status_lbl, "Measuring...");
    lv_obj_align(g_hr_status_lbl, LV_ALIGN_CENTER, 0, 48);

    lv_obj_t *btn_toggle = lv_btn_create(parent);
    lv_obj_set_size(btn_toggle, 76, 28);
    lv_obj_set_pos(btn_toggle, 40, 178);
    lv_obj_set_style_bg_color(btn_toggle, lv_color_hex(0x36141A), 0);
    lv_obj_set_style_border_color(btn_toggle, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(btn_toggle, 1, 0);
    lv_obj_set_style_radius(btn_toggle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(btn_toggle, 0, 0);
    lv_obj_add_style(btn_toggle, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn_toggle, hr_toggle_meas_cb, LV_EVENT_CLICKED, NULL);
    g_hr_btn_lbl = lv_label_create(btn_toggle);
    lv_obj_set_style_text_font(g_hr_btn_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hr_btn_lbl, lv_color_hex(0xFF8A80), 0);
    lv_label_set_text(g_hr_btn_lbl, "Stop");
    lv_obj_center(g_hr_btn_lbl);

    lv_obj_t *btn_sw = lv_btn_create(parent);
    lv_obj_set_size(btn_sw, 76, 28);
    lv_obj_set_pos(btn_sw, 124, 178);
    lv_obj_set_style_bg_color(btn_sw, lv_color_hex(0x0F2B3D), 0);
    lv_obj_set_style_border_color(btn_sw, lv_color_hex(0x29B6F6), 0);
    lv_obj_set_style_border_width(btn_sw, 1, 0);
    lv_obj_set_style_radius(btn_sw, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(btn_sw, 0, 0);
    lv_obj_add_style(btn_sw, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn_sw, hr_switch_mode_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)APPLET_SPO2);
    lv_obj_t *sl = lv_label_create(btn_sw);
    lv_obj_set_style_text_font(sl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(sl, lv_color_hex(0x81D4FA), 0);
    lv_label_set_text(sl, "SpO2");
    lv_obj_center(sl);

    add_applet_close_chevron(parent, 0xFF5252);
    ui_refresh_hr();
}

static void build_spo2_applet(lv_obj_t *parent) {
    ws_hr_t hr;
    ws_get_hr(&hr);
    g_hr_built_present = hr.present;
    if (!hr.present) {
        build_hr_missing_view(parent, "BLOOD OXYGEN", 0x29B6F6);
        return;
    }

    add_applet_backdrop(parent, 0x29B6F6);
    ws_hr_request_measure(true);

    g_spo2_arc = lv_arc_create(parent);
    lv_obj_set_size(g_spo2_arc, 224, 224);
    lv_obj_center(g_spo2_arc);
    lv_arc_set_bg_angles(g_spo2_arc, 135, 45);
    lv_arc_set_range(g_spo2_arc, 85, 100);
    lv_arc_set_value(g_spo2_arc, 85);
    lv_obj_remove_style(g_spo2_arc, NULL, LV_PART_KNOB);
    lv_obj_set_style_arc_width(g_spo2_arc, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_spo2_arc, 6, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_spo2_arc, lv_color_hex(0x132638), LV_PART_MAIN);
    lv_obj_set_style_arc_color(g_spo2_arc, lv_color_hex(0x29B6F6), LV_PART_INDICATOR);
    lv_obj_clear_flag(g_spo2_arc, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *hdr = lv_label_create(parent);
    lv_obj_set_style_text_font(hdr, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(hdr, 2, 0);
    lv_obj_set_style_text_color(hdr, lv_color_hex(0x29B6F6), 0);
    lv_label_set_text(hdr, "BLOOD OXYGEN");
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 28);

    g_hr_val_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_hr_val_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(g_hr_val_lbl, lv_color_white(), 0);
    lv_label_set_text(g_hr_val_lbl, "--%");
    lv_obj_align(g_hr_val_lbl, LV_ALIGN_CENTER, 0, -24);

    lv_obj_t *unit = lv_label_create(parent);
    lv_obj_set_style_text_font(unit, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(unit, 1, 0);
    lv_obj_set_style_text_color(unit, lv_color_hex(0x81D4FA), 0);
    lv_label_set_text(unit, "SpO2");
    lv_obj_align(unit, LV_ALIGN_CENTER, 0, 8);

    g_hr_sec_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_hr_sec_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hr_sec_lbl, lv_color_hex(0xFF8A80), 0);
    lv_label_set_text(g_hr_sec_lbl, "HR: -- BPM");
    lv_obj_align(g_hr_sec_lbl, LV_ALIGN_CENTER, 0, 28);

    g_hr_status_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_hr_status_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hr_status_lbl, lv_color_hex(0x94A3B8), 0);
    lv_label_set_text(g_hr_status_lbl, "Keep wrist still...");
    lv_obj_align(g_hr_status_lbl, LV_ALIGN_CENTER, 0, 48);

    lv_obj_t *btn_toggle = lv_btn_create(parent);
    lv_obj_set_size(btn_toggle, 76, 28);
    lv_obj_set_pos(btn_toggle, 40, 178);
    lv_obj_set_style_bg_color(btn_toggle, lv_color_hex(0x0F2B3D), 0);
    lv_obj_set_style_border_color(btn_toggle, lv_color_hex(0x29B6F6), 0);
    lv_obj_set_style_border_width(btn_toggle, 1, 0);
    lv_obj_set_style_radius(btn_toggle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(btn_toggle, 0, 0);
    lv_obj_add_style(btn_toggle, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn_toggle, hr_toggle_meas_cb, LV_EVENT_CLICKED, NULL);
    g_hr_btn_lbl = lv_label_create(btn_toggle);
    lv_obj_set_style_text_font(g_hr_btn_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hr_btn_lbl, lv_color_hex(0x81D4FA), 0);
    lv_label_set_text(g_hr_btn_lbl, "Stop");
    lv_obj_center(g_hr_btn_lbl);

    lv_obj_t *btn_sw = lv_btn_create(parent);
    lv_obj_set_size(btn_sw, 76, 28);
    lv_obj_set_pos(btn_sw, 124, 178);
    lv_obj_set_style_bg_color(btn_sw, lv_color_hex(0x36141A), 0);
    lv_obj_set_style_border_color(btn_sw, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(btn_sw, 1, 0);
    lv_obj_set_style_radius(btn_sw, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(btn_sw, 0, 0);
    lv_obj_add_style(btn_sw, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn_sw, hr_switch_mode_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)APPLET_HR);
    lv_obj_t *sl = lv_label_create(btn_sw);
    lv_obj_set_style_text_font(sl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(sl, lv_color_hex(0xFF8A80), 0);
    lv_label_set_text(sl, "HR");
    lv_obj_center(sl);

    add_applet_close_chevron(parent, 0x29B6F6);
    ui_refresh_hr();
}

void ui_refresh_hr(void) {
    ws_hr_t hr;
    ws_get_hr(&hr);
    wf_update_hr(&hr);
    ui_refresh_launcher_subs();

    if (g_active_applet != APPLET_HR && g_active_applet != APPLET_SPO2) {
        return;
    }
    if (hr.present != g_hr_built_present) {
        applet_open(g_active_applet);
        return;
    }
    if (!hr.present || !g_hr_val_lbl) {
        return;
    }

    char buf[32];
    if (g_active_applet == APPLET_HR) {
        if (hr.bpm > 0U) snprintf(buf, sizeof(buf), "%u", (unsigned)hr.bpm);
        else snprintf(buf, sizeof(buf), "--");
        lv_label_set_text(g_hr_val_lbl, buf);
        if (g_hr_sec_lbl) {
            if (hr.spo2 > 0U) snprintf(buf, sizeof(buf), "SpO2: %u%%", (unsigned)hr.spo2);
            else snprintf(buf, sizeof(buf), "SpO2: --%%");
            lv_label_set_text(g_hr_sec_lbl, buf);
        }
        if (g_hr_wave_box) {
            lv_obj_invalidate(g_hr_wave_box);
        }
    } else {
        if (hr.spo2 > 0U) snprintf(buf, sizeof(buf), "%u%%", (unsigned)hr.spo2);
        else snprintf(buf, sizeof(buf), "--%%");
        lv_label_set_text(g_hr_val_lbl, buf);
        if (g_spo2_arc) {
            int32_t av = (hr.spo2 >= 85U) ? (int32_t)hr.spo2 : 85;
            if (av > 100) av = 100;
            lv_arc_set_value(g_spo2_arc, av);
        }
        if (g_hr_sec_lbl) {
            if (hr.bpm > 0U) snprintf(buf, sizeof(buf), "HR: %u BPM", (unsigned)hr.bpm);
            else snprintf(buf, sizeof(buf), "HR: -- BPM");
            lv_label_set_text(g_hr_sec_lbl, buf);
        }
    }

    if (g_hr_status_lbl) {
        if (!hr.measuring) {
            lv_label_set_text(g_hr_status_lbl, "Paused");
        } else if (!hr.contact) {
            lv_label_set_text(g_hr_status_lbl, "Place snugly on wrist");
        } else if (g_active_applet == APPLET_SPO2 && hr.spo2 >= 95U) {
            lv_label_set_text(g_hr_status_lbl, "Normal");
        } else if (g_active_applet == APPLET_HR) {
            lv_label_set_text(g_hr_status_lbl, "Measuring...");
        } else {
            lv_label_set_text(g_hr_status_lbl, "Keep wrist still...");
        }
    }
    if (g_hr_btn_lbl) {
        lv_label_set_text(g_hr_btn_lbl, ws_hr_is_measure_requested() ? "Stop" : "Start");
    }
}

static void applet_close(void) {
    if (g_active_applet == APPLET_FIND_PHONE && g_find_ringing) {
        g_find_ringing = false;
        gadgetbridge_tx_find_phone(false);
    }
    if (g_active_applet == APPLET_HR || g_active_applet == APPLET_SPO2) {
        ws_hr_request_measure(false);
    }
    clear_applet_handles();
    g_active_applet = APPLET_NONE;
    if (g_applet_screen) {
        lv_obj_del(g_applet_screen);
        g_applet_screen = NULL;
    }
    lv_obj_t *ret_tile = g_current_tile ? g_current_tile : tile_right;
    if (ret_tile) {
        lv_obj_clear_flag(ret_tile, LV_OBJ_FLAG_HIDDEN);
    }
    if (ret_tile == tile_right) {
        ui_refresh_launcher_subs();
    }
}

static void applet_open(applet_id_t id) {
    if (!tv || id == APPLET_NONE) return;
    if (g_applet_screen) {
        applet_close();
    }

    g_active_applet = id;
    g_applet_screen = lv_obj_create(tv);
    lv_obj_set_size(g_applet_screen, 240, 240);
    lv_obj_set_pos(g_applet_screen, 0, 0);
    lv_obj_set_style_bg_opa(g_applet_screen, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_applet_screen, 0, 0);
    lv_obj_set_style_pad_all(g_applet_screen, 0, 0);
    lv_obj_set_style_radius(g_applet_screen, 0, 0);
    lv_obj_clear_flag(g_applet_screen, LV_OBJ_FLAG_SCROLLABLE);

    /* Hide underlying tile behind the active applet so only 1 panel renders (constant 30ms speed!) */
    if (g_current_tile) {
        lv_obj_add_flag(g_current_tile, LV_OBJ_FLAG_HIDDEN);
    }

    usonic_play_pattern(USONIC_PAT_CLICK);

    switch (id) {
    case APPLET_WEATHER:    build_weather_applet(g_applet_screen);    break;
    case APPLET_HR:         build_hr_applet(g_applet_screen);         break;
    case APPLET_SPO2:       build_spo2_applet(g_applet_screen);       break;
    case APPLET_ALARMS:     build_alarms_applet(g_applet_screen);     break;
    case APPLET_TIMER:      build_timer_applet(g_applet_screen);      break;
    case APPLET_CALENDAR:   build_calendar_applet(g_applet_screen);   break;
    case APPLET_MEDIA:      build_media_applet(g_applet_screen);      break;
    case APPLET_FIND_PHONE: build_find_phone_applet(g_applet_screen); break;
    case APPLET_FACES:      build_faces_applet(g_applet_screen);      break;
    case APPLET_SLOT:       build_slot_applet(g_applet_screen);       break;
    case APPLET_PHOTOS:     build_photos_applet(g_applet_screen);     break;
    case APPLET_NOTES:      build_notes_applet(g_applet_screen);      break;
    default:                applet_close();                           break;
    }
}

/* ---------- ZERO-LAG DIRECT 1:1 ZEPPOS LAUNCHER WHEEL & SCROLLBAR ---------- */
static void launcher_set_scroll(int32_t y) {
    if (y < -14) y = -14;
    if (y > LAUNCHER_MAX_SCROLL + 14) y = LAUNCHER_MAX_SCROLL + 14;
    g_launcher_scroll_y = y;

    /* Find closest row to center (y=120) */
    int32_t best_idx = (y + LAUNCHER_ROW_PITCH / 2) / LAUNCHER_ROW_PITCH;
    if (best_idx < 0) best_idx = 0;
    if (best_idx >= (int32_t)LAUNCHER_APP_COUNT) best_idx = (int32_t)LAUNCHER_APP_COUNT - 1;

    bool center_changed = ((int8_t)best_idx != g_launcher_center_idx);
    g_launcher_center_idx = (int8_t)best_idx;

    for (uint8_t i = 0; i < LAUNCHER_APP_COUNT; i++) {
        lv_obj_t *row = g_app_rows[i];
        if (!row) continue;

        /* Row center y = 120 + i*50 - scroll_y -> top y = 98 + i*50 - scroll_y */
        int32_t cy = 120 + (int32_t)i * LAUNCHER_ROW_PITCH - y;
        int32_t ry = cy - 22;
        if (ry <= -44 || ry >= 240) {
            lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(row, LV_OBJ_FLAG_HIDDEN);

        /* Direct curved-chord X positioning (zero flex relayout, zero LV_STYLE_OPA layer blending!) */
        int32_t dy = abs(cy - 120);
        int32_t shift = (dy * dy) / 480;
        if (shift > 18) shift = 18;
        int32_t rx = 25 - shift;
        lv_obj_set_pos(row, (lv_coord_t)rx, (lv_coord_t)ry);

        if (center_changed) {
            bool is_c = ((int32_t)i == best_idx);
            lv_obj_set_style_bg_color(row, is_c ? lv_color_hex(0x16243D) : lv_color_hex(0x0E1626), 0);
            lv_obj_set_style_border_color(row,
                is_c ? lv_color_hex(g_app_colors[i]) : lv_color_hex(0x1E2C47), 0);
        }
    }

    if (g_launcher_sb) {
        lv_obj_invalidate(g_launcher_sb);
    }
}

static void launcher_anim_exec_cb(void *var, int32_t val) {
    ARG_UNUSED(var);
    launcher_set_scroll(val);
}

static void launcher_anim_ready_cb(lv_anim_t *a) {
    ARG_UNUSED(a);
    g_launcher_anim_active = false;
}

static void launcher_snap_to_nearest(int16_t flick_dy) {
    int32_t cur = g_launcher_scroll_y;
    int32_t target_idx = (cur + LAUNCHER_ROW_PITCH / 2) / LAUNCHER_ROW_PITCH;
    if (flick_dy <= -28 && target_idx < (int32_t)LAUNCHER_APP_COUNT - 1) {
        /* Quick flick up -> advance one row if not already past midpoint */
        int32_t start_idx = (g_launcher_drag_start_y + LAUNCHER_ROW_PITCH / 2) / LAUNCHER_ROW_PITCH;
        if (target_idx == start_idx) target_idx++;
    } else if (flick_dy >= 28 && target_idx > 0) {
        int32_t start_idx = (g_launcher_drag_start_y + LAUNCHER_ROW_PITCH / 2) / LAUNCHER_ROW_PITCH;
        if (target_idx == start_idx) target_idx--;
    }
    if (target_idx < 0) target_idx = 0;
    if (target_idx >= (int32_t)LAUNCHER_APP_COUNT) target_idx = (int32_t)LAUNCHER_APP_COUNT - 1;
    int32_t target_y = target_idx * LAUNCHER_ROW_PITCH;

    if (abs(target_y - cur) <= 1) {
        launcher_set_scroll(target_y);
        return;
    }

    g_launcher_anim_active = true;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, tile_right);
    lv_anim_set_exec_cb(&a, launcher_anim_exec_cb);
    lv_anim_set_ready_cb(&a, launcher_anim_ready_cb);
    lv_anim_set_values(&a, cur, target_y);
    lv_anim_set_time(&a, 110);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

static void launcher_sb_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx) return;

    lv_point_t c = { (lv_coord_t)(obj->coords.x1 + 120), (lv_coord_t)(obj->coords.y1 + 120) };
    if (draw_ctx->clip_area->y2 < c.y - 75 || draw_ctx->clip_area->y1 > c.y + 75) return;

    int32_t frac = (LAUNCHER_MAX_SCROLL > 0)
                       ? ((g_launcher_scroll_y * 100) / LAUNCHER_MAX_SCROLL)
                       : 0;
    if (frac < 0) frac = 0;
    if (frac > 100) frac = 100;

    /* Curved right-bezel scrollbar track (-34..+34 deg) + amber thumb (22 deg) */
    lv_draw_arc_dsc_t adsc;
    lv_draw_arc_dsc_init(&adsc);
    adsc.opa = LV_OPA_COVER;
    adsc.width = 3;
    adsc.rounded = 1;
    adsc.color = lv_color_hex(0x1B2942);
    lv_draw_arc(draw_ctx, &adsc, &c, 111, 326, 34);

    int32_t start = 326 + (frac * 46) / 100;
    int32_t end   = start + 22;
    if (start >= 360) start -= 360;
    if (end >= 360)   end -= 360;
    adsc.color = lv_color_hex(0xFFB300);
    lv_draw_arc(draw_ctx, &adsc, &c, 111, (uint16_t)start, (uint16_t)end);
}

static void ui_refresh_launcher_subs(void) {
    char buf[36];

    /* 0: Weather subtitle */
    if (g_app_subs[0]) {
        ws_weather_t w;
        ws_get_weather(&w);
        if (w.valid) {
            snprintf(buf, sizeof(buf), "%d%s | %.16s",
                     temp_k_to_disp(w.temp_k, g_wx_metric),
                     g_wx_metric ? "C" : "F",
                     w.cond[0] ? w.cond : "Synced");
            lv_label_set_text(g_app_subs[0], buf);
        } else {
            lv_label_set_text(g_app_subs[0], "Tap to view");
        }
    }

    /* 1: Heart Rate & 2: SpO2 subtitles */
    ws_hr_t hr_sub;
    ws_get_hr(&hr_sub);
    if (g_app_subs[1]) {
        if (!hr_sub.present) {
            lv_label_set_text(g_app_subs[1], "No sensor");
        } else if (hr_sub.bpm > 0U) {
            snprintf(buf, sizeof(buf), "%u BPM", (unsigned)hr_sub.bpm);
            lv_label_set_text(g_app_subs[1], buf);
        } else {
            lv_label_set_text(g_app_subs[1], "Tap to measure");
        }
    }
    if (g_app_subs[2]) {
        if (!hr_sub.present) {
            lv_label_set_text(g_app_subs[2], "No sensor");
        } else if (hr_sub.spo2 > 0U) {
            snprintf(buf, sizeof(buf), "%u%% SpO2", (unsigned)hr_sub.spo2);
            lv_label_set_text(g_app_subs[2], buf);
        } else {
            lv_label_set_text(g_app_subs[2], "Tap to measure");
        }
    }

    /* 3: Alarms subtitle */
    if (g_app_subs[3]) {
        alarms_format_summary(buf, sizeof(buf), ws_get_time_format_12h());
        lv_label_set_text(g_app_subs[3], buf);
    }

    /* 4: Timer subtitle */
    if (g_app_subs[4]) {
        if (g_cd_running) {
            uint32_t rem_s = (uint32_t)((ui_timer_remaining_ms() + 999LL) / 1000LL);
            snprintf(buf, sizeof(buf), "Timer %02u:%02u", rem_s / 60U, rem_s % 60U);
            lv_label_set_text(g_app_subs[4], buf);
        } else if (g_sw_running) {
            lv_label_set_text(g_app_subs[4], "Stopwatch running");
        } else {
            lv_label_set_text(g_app_subs[4], "Stopwatch & Timer");
        }
    }

    /* 5: Calendar subtitle */
    if (g_app_subs[5]) {
        uint8_t cc = ws_cal_count();
        if (cc > 0U) {
            ws_cal_event_t ev;
            if (ws_cal_get_at(0, &ev) && ev.title[0]) {
                snprintf(buf, sizeof(buf), "(%u) %.14s", (unsigned)cc, ev.title);
                lv_label_set_text(g_app_subs[5], buf);
            } else {
                snprintf(buf, sizeof(buf), "%u upcoming", (unsigned)cc);
                lv_label_set_text(g_app_subs[5], buf);
            }
        } else {
            lv_label_set_text(g_app_subs[5], "Tap to sync");
        }
    }

    /* 6: Media subtitle */
    if (g_app_subs[6]) {
        ws_media_t m;
        ws_get_media(&m);
        if (m.valid && m.artist[0]) {
            snprintf(buf, sizeof(buf), "%s | %.14s", m.playing ? "Play" : "Pause", m.artist);
            lv_label_set_text(g_app_subs[6], buf);
        } else {
            lv_label_set_text(g_app_subs[6], m.playing ? "Playing" : "Paused");
        }
    }

    /* 7: Find Phone subtitle */
    if (g_app_subs[7]) {
        lv_label_set_text(g_app_subs[7], g_find_ringing ? "Ringing..." : "Tap to ring");
    }

    /* 8: Faces & Style subtitle */
    if (g_app_subs[8]) {
        lv_label_set_text(g_app_subs[8], wf_get_face_name(wf_get_face()));
    }

    /* 9: Slot & SD subtitle */
    if (g_app_subs[9]) {
        if (slot_mode_get_active() == SLOT_MODE_USONIC_SD) {
            static const char *const am_sub[3] = { "uSonic | Both", "uSonic | Vibe", "uSonic | Mute" };
            uint8_t am = ws_get_alert_mode();
            lv_label_set_text(g_app_subs[9], am_sub[(am < 3U) ? am : 0U]);
        } else {
            uint32_t mb = 0;
            if (slot_mode_is_sd_ready(&mb)) {
                if (mb >= 1024U) {
                    snprintf(buf, sizeof(buf), "SD %u.%u GB", mb / 1024U, ((mb % 1024U) * 10U) / 1024U);
                } else {
                    snprintf(buf, sizeof(buf), "SD %u MB", mb);
                }
                lv_label_set_text(g_app_subs[9], buf);
            } else {
                lv_label_set_text(g_app_subs[9], "SD: No Card");
            }
        }
    }

    /* 10: Photos & 11: Notes subtitles (RAM-only check so launcher swipe stays zero-lag) */
    bool sd_ok = (slot_mode_get_active() == SLOT_MODE_SD_CARD && slot_mode_is_sd_ready(NULL));
    if (g_app_subs[10]) {
        lv_label_set_text(g_app_subs[10], sd_ok ? "SD Photo Album" : "Needs SD Mode");
    }
    if (g_app_subs[11]) {
        lv_label_set_text(g_app_subs[11], sd_ok ? "Pocket Cards" : "Needs SD Mode");
    }
}

static void build_controls_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);
    add_drawer_rim(parent, 3);

    /* Direct-positioned ZeppOS App Wheel rows (taps handled on verified stationary lift only!) */
    for (uint8_t i = 0; i < LAUNCHER_APP_COUNT; i++) {
        lv_obj_t *row = lv_obj_create(parent);
        lv_obj_set_size(row, 184, 44);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x0E1626), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(0x1E2C47), 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_radius(row, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_shadow_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        g_app_rows[i] = row;

        /* Colored Circular Icon Medallion */
        lv_obj_t *med = lv_obj_create(row);
        lv_obj_set_size(med, 32, 32);
        lv_obj_align(med, LV_ALIGN_LEFT_MID, 6, 0);
        lv_obj_set_style_bg_color(med, lv_color_hex(g_app_icon_bgs[i]), 0);
        lv_obj_set_style_bg_opa(med, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(med, lv_color_hex(g_app_colors[i]), 0);
        lv_obj_set_style_border_opa(med, LV_OPA_70, 0);
        lv_obj_set_style_border_width(med, 1, 0);
        lv_obj_set_style_radius(med, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(med, 0, 0);
        lv_obj_clear_flag(med, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        if (g_app_icons[i]) {
            lv_obj_t *ic = lv_label_create(med);
            lv_obj_set_style_text_font(ic, &lv_font_montserrat_14, 0);
            lv_obj_set_style_text_color(ic, lv_color_hex(g_app_colors[i]), 0);
            lv_label_set_text(ic, g_app_icons[i]);
            lv_obj_center(ic);
        } else {
            lv_obj_add_event_cb(med, launcher_medallion_draw_cb, LV_EVENT_DRAW_MAIN,
                                (void *)(uintptr_t)i);
        }

        /* Bold App Title + Live Status Subtitle */
        lv_obj_t *name = lv_label_create(row);
        lv_obj_set_style_text_font(name, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(name, lv_color_white(), 0);
        lv_label_set_text(name, g_app_names[i]);
        lv_obj_align(name, LV_ALIGN_TOP_LEFT, 44, 6);

        lv_obj_t *sub = lv_label_create(row);
        lv_obj_set_style_text_font(sub, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(sub, lv_color_hex(0x8A9BB8), 0);
        lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
        lv_obj_set_size(sub, 118, 15);
        lv_label_set_text(sub, "");
        lv_obj_align(sub, LV_ALIGN_BOTTOM_LEFT, 44, -5);
        g_app_subs[i] = sub;

        lv_obj_t *chev = lv_label_create(row);
        lv_obj_set_style_text_font(chev, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(chev, lv_color_hex(0x5F7294), 0);
        lv_label_set_text(chev, LV_SYMBOL_RIGHT);
        lv_obj_align(chev, LV_ALIGN_RIGHT_MID, -10, 0);
    }

    /* Floating Top "APPS" Header + Right-Bezel Curved Scrollbar Overlay */
    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(title, 2, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(title, "APPS");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 17);

    g_launcher_sb = lv_obj_create(parent);
    lv_obj_set_size(g_launcher_sb, 240, 240);
    lv_obj_set_pos(g_launcher_sb, 0, 0);
    lv_obj_set_style_bg_opa(g_launcher_sb, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_launcher_sb, 0, 0);
    lv_obj_clear_flag(g_launcher_sb, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_launcher_sb, launcher_sb_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    add_return_chevron(parent, 0xFFB300, LV_SYMBOL_LEFT);

    ui_refresh_launcher_subs();
    g_launcher_center_idx = -1;
    launcher_set_scroll(50);
}

/* ============================================================================== */
/* UI Initialization                                                              */
/* ============================================================================== */
static lv_obj_t *create_panel_tile(lv_obj_t *parent) {
    lv_obj_t *t = lv_obj_create(parent);
    lv_obj_set_size(t, 240, 240);
    lv_obj_set_pos(t, 0, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(t, 0, 0);
    lv_obj_set_style_pad_all(t, 0, 0);
    lv_obj_set_style_radius(t, 0, 0);
    lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(t, LV_SCROLLBAR_MODE_OFF);
    return t;
}

/* Tappable watchface complication dispatcher */
static void on_wf_comp_clicked(wf_comp_id_t comp) {
    if (g_touch_was_drag || ui_is_sliding() || g_current_tile != tile_center || g_applet_screen != NULL) {
        return;
    }
    switch (comp) {
    case WF_COMP_WEATHER:
        applet_open(APPLET_WEATHER);
        break;
    case WF_COMP_MEDIA:
        applet_open(APPLET_MEDIA);
        break;
    case WF_COMP_CALENDAR:
        g_cal_date_inited = false; /* Always open on today when jumping from watchface date pill */
        applet_open(APPLET_CALENDAR);
        break;
    case WF_COMP_STEPS:
        usonic_play_pattern(USONIC_PAT_CLICK);
        ui_navigate_to(tile_bottom);
        break;
    case WF_COMP_BATTERY:
        usonic_play_pattern(USONIC_PAT_CLICK);
        set_left_subview(true);
        ui_navigate_to(tile_left);
        break;
    case WF_COMP_HR:
        applet_open(APPLET_HR);
        break;
    default:
        break;
    }
}

void ui_init(void) {
    LOG_INF("Initializing XiaoWatch Multi-Face UI & Zero-Overhead 5-Panel Compositor...");

    lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(lv_scr_act(), LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(lv_scr_act(), LV_SCROLLBAR_MODE_OFF);

    lv_disp_t *disp = lv_disp_get_default();
    if (disp && disp->driver) {
        disp->driver->monitor_cb = ui_perf_monitor_cb;
    }

    /* Hardware touch interrupt pin init (P1.12 / D7 input with pull-up; armed only during sleep) */
    if (touch_int.port && device_is_ready(touch_int.port)) {
        gpio_pin_configure(touch_int.port, touch_int.pin, GPIO_INPUT | GPIO_PULL_UP);
        gpio_init_callback(&touch_int_cb_data, touch_int_isr, BIT(touch_int.pin));
        gpio_add_callback(touch_int.port, &touch_int_cb_data);
        gpio_pin_interrupt_configure(touch_int.port, touch_int.pin, GPIO_INT_DISABLE);
    }

    /* Plain 240x240 non-scrollable root viewport: moves only 2 visible panels during slides! */
    tv = create_panel_tile(lv_scr_act());
    lv_obj_clear_flag(tv, LV_OBJ_FLAG_CLICKABLE);

    tile_left   = create_panel_tile(tv);
    tile_top    = create_panel_tile(tv);
    tile_center = create_panel_tile(tv);
    tile_bottom = create_panel_tile(tv);
    tile_right  = create_panel_tile(tv);

    /* Initialize shared commercial depth & press styles */
    init_ui_styles();

    /* Build tile content */
    build_controls_tile(tile_right);
    wf_init(tile_center, ui_refresh_face_buttons);
    wf_set_comp_cb(on_wf_comp_clicked);
    build_notif_tile(tile_top);
    build_activity_tile(tile_bottom);
    build_settings_tile(tile_left);

    /* Subtle glowing unread notification dot at 12 o'clock rim (hidden when 0 alerts) */
    g_notif_badge_dot = lv_obj_create(lv_scr_act());
    lv_obj_set_size(g_notif_badge_dot, 6, 6);
    lv_obj_align(g_notif_badge_dot, LV_ALIGN_TOP_MID, 0, 4);
    lv_obj_set_style_radius(g_notif_badge_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_notif_badge_dot, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(g_notif_badge_dot, 0, 0);
    lv_obj_clear_flag(g_notif_badge_dot, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_notif_badge_dot, LV_OBJ_FLAG_HIDDEN);

    /* Start settled on center watch face (other 4 panels HIDDEN for zero overhead!) */
    tile_settle(tile_center);

    /* Refresh all drawer states */
    ui_refresh_notifications();
    ui_refresh_activity();
    ui_refresh_settings();
    ui_refresh_style();

    /* Register direct hardware LVGL pointer indev driver */
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = my_touchpad_read;
    lv_indev_drv_register(&indev_drv);

    LOG_INF("XiaoWatch Multi-Face UI & Drawer Navigation initialized successfully");
}

/* ============================================================================== */
/* UI Dynamic Complication Updates                                                */
/* ============================================================================== */
void ui_update_time(int hour, int min, int sec) {
    wf_update_time(hour, min, sec);

    static int last_min = -1;
    if (min != last_min) {
        last_min = min;
        /* Check Auto Night-Red schedule transition (22:30 / 06:30) */
        wf_refresh_style();
        /* Refresh activity hourly bars & power D-HH:MM uptime/estimate on minute roll */
        ui_refresh_activity();
        if (g_set_show_power) {
            ui_refresh_power();
        }
    }
}

void ui_update_date(int year, int mon, int day, int wday) {
    wf_update_date(year, mon, day, wday);
}

void ui_update_battery(int pct, bool charging) {
    wf_update_battery(pct, charging);

    if (g_settings_bat_lbl) {
        char buf[32];
        snprintf(buf, sizeof(buf), "Battery: %d%% (%s)", pct, charging ? "Chg" : "Dischg");
        lv_label_set_text(g_settings_bat_lbl, buf);
    }

    if (g_chg_modal && charging) {
        watch_state_t s;
        ws_get(&s);
        bool full = power_track_is_full();
        if (g_chg_arc) {
            lv_arc_set_value(g_chg_arc, pct < 0 ? 0 : (pct > 100 ? 100 : pct));
            lv_obj_set_style_arc_color(g_chg_arc,
                full ? lv_color_hex(0x00E676) : lv_color_hex(0x00E5FF), LV_PART_INDICATOR);
        }
        if (g_chg_kicker) {
            lv_label_set_text(g_chg_kicker, full ? "FULLY CHARGED" : "CHARGING");
            lv_obj_set_style_text_color(g_chg_kicker,
                full ? lv_color_hex(0x00E676) : lv_color_hex(0x00E5FF), 0);
        }
        if (g_chg_pct_lbl) {
            char pbuf[16];
            snprintf(pbuf, sizeof(pbuf), "%d%%", pct < 0 ? 0 : pct);
            lv_label_set_text(g_chg_pct_lbl, pbuf);
        }
        if (g_chg_mv_lbl) {
            char vbuf[20];
            snprintf(vbuf, sizeof(vbuf), "%u.%02u V",
                     s.batt_mv / 1000U, (s.batt_mv % 1000U) / 10U);
            lv_label_set_text(g_chg_mv_lbl, vbuf);
        }
    }

    ui_refresh_settings();
}

void ui_update_steps(uint32_t steps, uint32_t goal) {
    wf_update_steps(steps, goal);
    ui_refresh_activity();
}

void ui_update_ble(bool connected) {
    wf_update_ble(connected);

    if (g_settings_ble_lbl) {
        lv_label_set_text(g_settings_ble_lbl, connected ? "BLE: Connected (NUS)" : "BLE: Advertising");
    }
    ui_refresh_settings();
    if (g_active_applet == APPLET_FIND_PHONE) {
        refresh_find_phone_ui();
    }
}

static void notif_dismiss_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    g_notif_modal_id = 0U;
    if (notif_modal) {
        lv_obj_del(notif_modal);
        notif_modal = NULL;
    }
    if (g_active_applet == APPLET_PHOTOS && g_photo_showing_img) {
        g_photo_redraw_req = true;
    }
}

static void notif_modal_dismiss_both_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    uint32_t id = g_notif_modal_id;
    g_notif_modal_id = 0U;
    if (id != 0U) {
        gadgetbridge_tx_notify_action(id, "DISMISS");
        (void)ws_notif_remove_by_id(id);
    }
    if (notif_modal) {
        lv_obj_del(notif_modal);
        notif_modal = NULL;
    }
    ui_refresh_notifications();
    if (g_active_applet == APPLET_PHOTOS && g_photo_showing_img) {
        g_photo_redraw_req = true;
    }
}

void ui_show_notification(const char *sender, const char *title, const char *body) {
    /* Point Top Notification drawer at the newest incoming alert and refresh */
    uint8_t count = ws_notif_count();
    uint32_t newest_id = 0U;
    if (count > 0U) {
        g_notif_cur_idx = (uint8_t)(count - 1U);
        gb_notification_t tmp;
        if (ws_notif_get_at(g_notif_cur_idx, &tmp)) {
            newest_id = tmp.id;
        }
    }
    ui_refresh_notifications();

    /* Always clear any existing popup first so multiple alerts NEVER layer over one another */
    if (notif_modal) {
        lv_obj_del(notif_modal);
        notif_modal = NULL;
    }
    g_notif_modal_id = 0U;

    /* If the user is already viewing the Top Notification drawer, updating it in-place avoids double layering */
    if (g_current_tile == tile_top) {
        return;
    }
    g_notif_modal_id = newest_id;

    lv_color_t accent = notif_accent_for_sender(sender);

    /* Full-circle dark scrim on lv_layer_top() so underlying dial never muddles text */
    notif_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(notif_modal, 240, 240);
    lv_obj_set_pos(notif_modal, 0, 0);
    lv_obj_set_style_bg_color(notif_modal, lv_color_hex(0x04070F), 0);
    lv_obj_set_style_bg_opa(notif_modal, 215, 0);
    lv_obj_set_style_border_width(notif_modal, 0, 0);
    lv_obj_set_style_radius(notif_modal, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(notif_modal, 0, 0);
    lv_obj_clear_flag(notif_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(notif_modal, notif_dismiss_cb, LV_EVENT_CLICKED, NULL);

    /* Centered round-pill opaque notification card (zero background bleed-through) */
    lv_obj_t *sheet = lv_obj_create(notif_modal);
    lv_obj_set_size(sheet, 198, 154);
    lv_obj_center(sheet);
    lv_obj_set_style_bg_color(sheet, lv_color_hex(0x111C33), 0);
    lv_obj_set_style_bg_grad_color(sheet, lv_color_hex(0x09101F), 0);
    lv_obj_set_style_bg_grad_dir(sheet, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(sheet, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(sheet, accent, 0);
    lv_obj_set_style_border_width(sheet, 2, 0);
    lv_obj_set_style_radius(sheet, 28, 0);
    lv_obj_set_style_pad_all(sheet, 0, 0);
    lv_obj_clear_flag(sheet, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    /* Top app-colored sender pill inside sheet */
    lv_obj_t *pill = lv_obj_create(sheet);
    lv_obj_set_size(pill, 146, 20);
    lv_obj_align(pill, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_style_bg_color(pill, lv_color_hex(0x162440), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(pill, accent, 0);
    lv_obj_set_style_border_opa(pill, LV_OPA_60, 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(pill, 0, 0);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *dot = lv_obj_create(pill);
    lv_obj_set_size(dot, 6, 6);
    lv_obj_align(dot, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_style_bg_color(dot, accent, 0);
    lv_obj_set_style_border_width(dot, 0, 0);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_clear_flag(dot, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    char from_buf[40];
    const char *src = (sender && sender[0]) ? sender : "Alert";
    if (count > 1U) {
        snprintf(from_buf, sizeof(from_buf), "%.18s (+%u)", src, count - 1U);
    } else {
        snprintf(from_buf, sizeof(from_buf), "%.24s", src);
    }
    lv_obj_t *lbl_from = lv_label_create(pill);
    lv_obj_set_style_text_color(lbl_from, accent, 0);
    lv_obj_set_style_text_font(lbl_from, &lv_font_montserrat_12, 0);
    lv_label_set_long_mode(lbl_from, LV_LABEL_LONG_DOT);
    lv_obj_set_size(lbl_from, 120, 15);
    lv_label_set_text(lbl_from, from_buf);
    lv_obj_align(lbl_from, LV_ALIGN_LEFT_MID, 18, 0);

    /* Title (strictly 1-line clipped so it NEVER wraps over body text!) */
    lv_obj_t *lbl_subj = lv_label_create(sheet);
    lv_obj_set_style_text_color(lbl_subj, lv_color_white(), 0);
    lv_obj_set_style_text_font(lbl_subj, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_align(lbl_subj, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(lbl_subj, LV_LABEL_LONG_DOT);
    lv_obj_set_size(lbl_subj, 174, 18);
    lv_label_set_text(lbl_subj, (title && title[0]) ? title : src);
    lv_obj_align(lbl_subj, LV_ALIGN_TOP_MID, 0, 36);

    /* Body (height strictly clipped to 48px so long messages NEVER overlap the Dismiss pill) */
    lv_obj_t *lbl_msg = lv_label_create(sheet);
    lv_obj_set_style_text_color(lbl_msg, lv_color_hex(0xC7D2E8), 0);
    lv_obj_set_style_text_font(lbl_msg, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_align(lbl_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(lbl_msg, LV_LABEL_LONG_DOT);
    lv_obj_set_size(lbl_msg, 174, 48);
    lv_label_set_text(lbl_msg, body ? body : "");
    lv_obj_align(lbl_msg, LV_ALIGN_TOP_MID, 0, 56);

    /* Bidirectional Dismiss pill (clears alert on both watch and phone) */
    lv_obj_t *btn_dis = lv_btn_create(sheet);
    lv_obj_set_size(btn_dis, 82, 24);
    lv_obj_align(btn_dis, LV_ALIGN_BOTTOM_MID, 0, -10);
    apply_btn_polish(btn_dis);
    lv_obj_set_style_bg_color(btn_dis, lv_color_hex(0x321822), 0);
    lv_obj_set_style_bg_grad_color(btn_dis, lv_color_hex(0x211017), 0);
    lv_obj_set_style_border_color(btn_dis, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(btn_dis, 1, 0);
    lv_obj_set_style_radius(btn_dis, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_dis, 0, 0);
    lv_obj_add_event_cb(btn_dis, notif_modal_dismiss_both_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_dis = lv_label_create(btn_dis);
    lv_obj_set_style_text_color(lbl_dis, lv_color_hex(0xFF8A80), 0);
    lv_obj_set_style_text_font(lbl_dis, &lv_font_montserrat_12, 0);
    lv_label_set_text(lbl_dis, "Dismiss");
    lv_obj_center(lbl_dis);
}

static void chg_modal_close(void) {
    if (g_chg_tmr) {
        lv_timer_del(g_chg_tmr);
        g_chg_tmr = NULL;
    }
    if (g_chg_modal) {
        lv_obj_del(g_chg_modal);
        g_chg_modal = NULL;
    }
    g_chg_arc = NULL;
    g_chg_kicker = NULL;
    g_chg_pct_lbl = NULL;
    g_chg_mv_lbl = NULL;
}

static void chg_modal_tmr_cb(lv_timer_t *t) {
    ARG_UNUSED(t);
    g_chg_tmr = NULL; /* 1-shot timer auto-deletes after callback */
    chg_modal_close();
}

static void chg_modal_tap_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    chg_modal_close();
}

void ui_hide_charging_status(void) {
    chg_modal_close();
}

void ui_show_charging_status(uint8_t pct, uint16_t mv, bool full) {
    lv_color_t accent = full ? lv_color_hex(0x00E676) : lv_color_hex(0x00E5FF);
    if (g_chg_modal) {
        if (g_chg_arc) {
            lv_arc_set_value(g_chg_arc, pct > 100U ? 100 : (int)pct);
            lv_obj_set_style_arc_color(g_chg_arc, accent, LV_PART_INDICATOR);
        }
        if (g_chg_kicker) {
            lv_label_set_text(g_chg_kicker, full ? "FULLY CHARGED" : "CHARGING");
            lv_obj_set_style_text_color(g_chg_kicker, accent, 0);
        }
        if (g_chg_pct_lbl) {
            char pbuf[16];
            snprintf(pbuf, sizeof(pbuf), "%u%%", (unsigned)pct);
            lv_label_set_text(g_chg_pct_lbl, pbuf);
        }
        if (g_chg_mv_lbl) {
            char vbuf[20];
            snprintf(vbuf, sizeof(vbuf), "%u.%02u V", mv / 1000U, (mv % 1000U) / 10U);
            lv_label_set_text(g_chg_mv_lbl, vbuf);
        }
        return;
    }

    chg_modal_close();
    g_chg_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(g_chg_modal, 240, 240);
    lv_obj_set_pos(g_chg_modal, 0, 0);
    lv_obj_set_style_bg_color(g_chg_modal, full ? lv_color_hex(0x04110B) : lv_color_hex(0x050C17), 0);
    lv_obj_set_style_bg_opa(g_chg_modal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_chg_modal, 0, 0);
    lv_obj_set_style_radius(g_chg_modal, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_chg_modal, 0, 0);
    lv_obj_clear_flag(g_chg_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(g_chg_modal, chg_modal_tap_cb, LV_EVENT_CLICKED, NULL);

    g_chg_arc = lv_arc_create(g_chg_modal);
    lv_obj_set_size(g_chg_arc, 222, 222);
    lv_obj_center(g_chg_arc);
    lv_arc_set_bg_angles(g_chg_arc, 135, 45);
    lv_arc_set_range(g_chg_arc, 0, 100);
    lv_arc_set_value(g_chg_arc, pct > 100U ? 100 : (int)pct);
    lv_obj_remove_style(g_chg_arc, NULL, LV_PART_KNOB);
    lv_obj_set_style_arc_width(g_chg_arc, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_chg_arc, 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(g_chg_arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(g_chg_arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_chg_arc, lv_color_hex(0x16243A), LV_PART_MAIN);
    lv_obj_set_style_arc_color(g_chg_arc, accent, LV_PART_INDICATOR);
    lv_obj_clear_flag(g_chg_arc, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *bolt = lv_label_create(g_chg_modal);
    lv_obj_set_style_text_font(bolt, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(bolt, accent, 0);
    lv_label_set_text(bolt, LV_SYMBOL_CHARGE);
    lv_obj_align(bolt, LV_ALIGN_CENTER, 0, -52);

    g_chg_kicker = lv_label_create(g_chg_modal);
    lv_obj_set_style_text_font(g_chg_kicker, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_chg_kicker, 2, 0);
    lv_obj_set_style_text_color(g_chg_kicker, accent, 0);
    lv_label_set_text(g_chg_kicker, full ? "FULLY CHARGED" : "CHARGING");
    lv_obj_align(g_chg_kicker, LV_ALIGN_CENTER, 0, -18);

    char pbuf[16];
    snprintf(pbuf, sizeof(pbuf), "%u%%", (unsigned)pct);
    g_chg_pct_lbl = lv_label_create(g_chg_modal);
    lv_obj_set_style_text_font(g_chg_pct_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(g_chg_pct_lbl, lv_color_white(), 0);
    lv_label_set_text(g_chg_pct_lbl, pbuf);
    lv_obj_align(g_chg_pct_lbl, LV_ALIGN_CENTER, 0, 14);

    char vbuf[20];
    snprintf(vbuf, sizeof(vbuf), "%u.%02u V", mv / 1000U, (mv % 1000U) / 10U);
    g_chg_mv_lbl = lv_label_create(g_chg_modal);
    lv_obj_set_style_text_font(g_chg_mv_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_chg_mv_lbl, lv_color_hex(0x94A3B8), 0);
    lv_label_set_text(g_chg_mv_lbl, vbuf);
    lv_obj_align(g_chg_mv_lbl, LV_ALIGN_CENTER, 0, 44);

    lv_obj_t *tap = lv_label_create(g_chg_modal);
    lv_obj_set_style_text_font(tap, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(tap, lv_color_hex(0x5E728A), 0);
    lv_label_set_text(tap, "Tap to dismiss");
    lv_obj_align(tap, LV_ALIGN_BOTTOM_MID, 0, -22);

    g_chg_tmr = lv_timer_create(chg_modal_tmr_cb, 3500, NULL);
    if (g_chg_tmr) {
        lv_timer_set_repeat_count(g_chg_tmr, 1);
    }
}

/* ============================================================================== */
/* DESK / NIGHTSTAND CHARGING MODE (Minimal dimmed clock + charging arc + alarm)  */
/* ============================================================================== */
bool ui_desk_is_active(void) {
    return (g_desk_modal != NULL);
}

bool ui_desk_was_dismissed(void) {
    return g_desk_dismissed;
}

void ui_desk_clear_dismissed(void) {
    g_desk_dismissed = false;
}

void ui_desk_hide(void) {
    if (g_desk_modal) {
        lv_obj_del(g_desk_modal);
        g_desk_modal = NULL;
    }
    g_desk_arc = NULL;
    g_desk_chg_lbl = NULL;
    g_desk_time_lbl = NULL;
    g_desk_date_lbl = NULL;
    g_desk_alm_pill = NULL;
    g_desk_alm_lbl = NULL;
    g_desk_hint_lbl = NULL;
    if (g_active_applet == APPLET_PHOTOS && g_photo_showing_img) {
        g_photo_redraw_req = true;
    }
}

static void desk_modal_tap_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    g_desk_dismissed = true;
    ui_desk_hide();
    ws_activity_tagged("desk_tap");
}

void ui_desk_update(void) {
    if (!g_desk_modal) {
        return;
    }

    static const char *const k_dow[7] = { "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
    static const char *const k_mon[12] = { "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                                           "JUL", "AUG", "SEP", "OCT", "NOV", "DEC" };

    watch_state_t s;
    ws_get(&s);
    int full = power_track_is_full() ? 1 : 0;
    int nred = ws_is_night_red_active(&s) ? 1 : 0;
    int h12 = s.time_format_12h ? 1 : 0;
    int tvalid = s.time_valid ? 1 : 0;
    int hour = tvalid ? s.time.tm_hour : -1;
    int min = tvalid ? s.time.tm_min : -1;
    int day = tvalid ? s.time.tm_mday : -1;
    int pct = (s.batt_pct > 100U) ? 100 : (int)s.batt_pct;
    int mv10 = (int)(s.batt_mv / 10U);
    uint32_t ag = alarms_get_gen();

    if (hour == g_desk_last_hour && min == g_desk_last_min &&
        day == g_desk_last_day && pct == g_desk_last_pct &&
        mv10 == g_desk_last_mv10 &&
        full == g_desk_last_full && nred == g_desk_last_nred &&
        h12 == g_desk_last_h12 && tvalid == g_desk_last_tvalid &&
        ag == g_desk_last_alm_gen) {
        return;
    }

    g_desk_last_hour = hour;
    g_desk_last_min = min;
    g_desk_last_day = day;
    g_desk_last_pct = pct;
    g_desk_last_mv10 = mv10;
    g_desk_last_full = full;
    g_desk_last_nred = nred;
    g_desk_last_h12 = h12;
    g_desk_last_tvalid = tvalid;
    g_desk_last_alm_gen = ag;

    lv_color_t bg_col, track_col, accent_col, time_col, date_col, hint_col;
    lv_color_t alm_bg, alm_bdr, alm_txt;
    if (nred) {
        bg_col     = lv_color_hex(0x080101);
        track_col  = lv_color_hex(0x240808);
        accent_col = lv_color_hex(0xFF2828);
        time_col   = lv_color_hex(0xFF3B3B);
        date_col   = lv_color_hex(0xB83232);
        hint_col   = lv_color_hex(0x7A2020);
        alm_bg     = lv_color_hex(0x1C0606);
        alm_bdr    = lv_color_hex(0x992020);
        alm_txt    = lv_color_hex(0xFF5252);
    } else if (full) {
        bg_col     = lv_color_hex(0x030E08);
        track_col  = lv_color_hex(0x10241A);
        accent_col = lv_color_hex(0x00E676);
        time_col   = lv_color_white();
        date_col   = lv_color_hex(0x8FA4C2);
        hint_col   = lv_color_hex(0x4B5E78);
        alm_bg     = lv_color_hex(0x0B1E18);
        alm_bdr    = lv_color_hex(0x00E676);
        alm_txt    = lv_color_hex(0x80F0B8);
    } else {
        bg_col     = lv_color_hex(0x02060C);
        track_col  = lv_color_hex(0x101C2E);
        accent_col = lv_color_hex(0x00E5FF);
        time_col   = lv_color_white();
        date_col   = lv_color_hex(0x8FA4C2);
        hint_col   = lv_color_hex(0x4B5E78);
        alm_bg     = lv_color_hex(0x0A1628);
        alm_bdr    = lv_color_hex(0x00E5FF);
        alm_txt    = lv_color_hex(0x80D8FF);
    }

    lv_obj_set_style_bg_color(g_desk_modal, bg_col, 0);

    if (g_desk_arc) {
        lv_obj_set_style_arc_color(g_desk_arc, track_col, LV_PART_MAIN);
        lv_obj_set_style_arc_color(g_desk_arc, accent_col, LV_PART_INDICATOR);
        lv_arc_set_value(g_desk_arc, pct);
    }

    if (g_desk_chg_lbl) {
        char cbuf[32];
        unsigned int v_whole = s.batt_mv / 1000U;
        unsigned int v_frac = (s.batt_mv % 1000U) / 10U;
        if (full) {
            if (s.batt_mv >= 2500U) {
                snprintf(cbuf, sizeof(cbuf), LV_SYMBOL_CHARGE " FULL  %u.%02uV", v_whole, v_frac);
            } else {
                snprintf(cbuf, sizeof(cbuf), LV_SYMBOL_CHARGE " FULL");
            }
        } else {
            if (s.batt_mv >= 2500U) {
                snprintf(cbuf, sizeof(cbuf), LV_SYMBOL_CHARGE " %d%%  %u.%02uV", pct, v_whole, v_frac);
            } else {
                snprintf(cbuf, sizeof(cbuf), LV_SYMBOL_CHARGE " %d%%", pct);
            }
        }
        lv_obj_set_style_text_color(g_desk_chg_lbl, accent_col, 0);
        lv_label_set_text(g_desk_chg_lbl, cbuf);
    }

    if (g_desk_time_lbl) {
        lv_obj_set_style_text_color(g_desk_time_lbl, time_col, 0);
        if (tvalid) {
            int disp_h = hour;
            char tbuf[12];
            if (h12) {
                disp_h = hour % 12;
                if (disp_h == 0) disp_h = 12;
                snprintf(tbuf, sizeof(tbuf), "%d:%02d", disp_h, min);
            } else {
                snprintf(tbuf, sizeof(tbuf), "%02d:%02d", hour, min);
            }
            lv_obj_set_style_text_font(g_desk_time_lbl, &font_din_58, 0);
            lv_label_set_text(g_desk_time_lbl, tbuf);
        } else {
            lv_obj_set_style_text_font(g_desk_time_lbl, &lv_font_montserrat_28, 0);
            lv_label_set_text(g_desk_time_lbl, "--:--");
        }
        lv_obj_align(g_desk_time_lbl, LV_ALIGN_CENTER, 0, -14);
    }

    if (g_desk_date_lbl) {
        lv_obj_set_style_text_color(g_desk_date_lbl, date_col, 0);
        if (tvalid) {
            const char *dow = k_dow[(s.time.tm_wday >= 0 && s.time.tm_wday < 7) ? s.time.tm_wday : 0];
            const char *mon = k_mon[(s.time.tm_mon >= 0 && s.time.tm_mon < 12) ? s.time.tm_mon : 0];
            char dbuf[32];
            if (h12) {
                snprintf(dbuf, sizeof(dbuf), "%s  %s %d  |  %s",
                         dow, mon, s.time.tm_mday, (hour >= 12) ? "PM" : "AM");
            } else {
                snprintf(dbuf, sizeof(dbuf), "%s  %s %d", dow, mon, s.time.tm_mday);
            }
            lv_label_set_text(g_desk_date_lbl, dbuf);
        } else {
            lv_label_set_text(g_desk_date_lbl, "SYNC TIME");
        }
    }

    if (g_desk_alm_pill && g_desk_alm_lbl) {
        bool found = false;
        int best_delta = 2000;
        uint8_t best_h = 0, best_m = 0;
        int now_mins = tvalid ? (hour * 60 + min) : 0;
        for (uint8_t i = 0; i < ALARM_COUNT; i++) {
            xw_alarm_t a;
            alarms_get(i, &a);
            if (!a.enabled) continue;
            int am = (int)a.hour * 60 + (int)a.min;
            int delta = am - now_mins;
            if (delta <= 0) delta += 1440;
            if (!found || delta < best_delta) {
                found = true;
                best_delta = delta;
                best_h = a.hour;
                best_m = a.min;
            }
        }
        if (found) {
            char abuf[24];
            if (h12) {
                int ah = best_h % 12;
                if (ah == 0) ah = 12;
                snprintf(abuf, sizeof(abuf), LV_SYMBOL_BELL " %d:%02d %s",
                         ah, (int)best_m, (best_h >= 12) ? "PM" : "AM");
            } else {
                snprintf(abuf, sizeof(abuf), LV_SYMBOL_BELL " %02d:%02d",
                         (int)best_h, (int)best_m);
            }
            lv_obj_set_style_bg_color(g_desk_alm_pill, alm_bg, 0);
            lv_obj_set_style_border_color(g_desk_alm_pill, alm_bdr, 0);
            lv_obj_set_style_text_color(g_desk_alm_lbl, alm_txt, 0);
            lv_label_set_text(g_desk_alm_lbl, abuf);
            lv_obj_clear_flag(g_desk_alm_pill, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(g_desk_alm_pill, LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (g_desk_hint_lbl) {
        lv_obj_set_style_text_color(g_desk_hint_lbl, hint_col, 0);
    }
}

void ui_desk_show(void) {
    ui_hide_charging_status();
    if (g_desk_modal) {
        ui_desk_update();
        return;
    }

    g_desk_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(g_desk_modal, 240, 240);
    lv_obj_set_pos(g_desk_modal, 0, 0);
    lv_obj_set_style_bg_color(g_desk_modal, lv_color_hex(0x02060C), 0);
    lv_obj_set_style_bg_opa(g_desk_modal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_desk_modal, 0, 0);
    lv_obj_set_style_radius(g_desk_modal, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_desk_modal, 0, 0);
    lv_obj_clear_flag(g_desk_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(g_desk_modal, desk_modal_tap_cb, LV_EVENT_CLICKED, NULL);
    /* Keep Desk Mode below priority modals (call, alarm, timer, notification, OTA) */
    lv_obj_move_background(g_desk_modal);

    g_desk_arc = lv_arc_create(g_desk_modal);
    lv_obj_set_size(g_desk_arc, 228, 228);
    lv_obj_center(g_desk_arc);
    lv_arc_set_bg_angles(g_desk_arc, 135, 45);
    lv_arc_set_range(g_desk_arc, 0, 100);
    lv_arc_set_value(g_desk_arc, 0);
    lv_obj_remove_style(g_desk_arc, NULL, LV_PART_KNOB);
    lv_obj_set_style_arc_width(g_desk_arc, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_desk_arc, 6, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(g_desk_arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(g_desk_arc, true, LV_PART_INDICATOR);
    lv_obj_clear_flag(g_desk_arc, LV_OBJ_FLAG_CLICKABLE);

    g_desk_chg_lbl = lv_label_create(g_desk_modal);
    lv_obj_set_style_text_font(g_desk_chg_lbl, &lv_font_montserrat_14, 0);
    lv_obj_align(g_desk_chg_lbl, LV_ALIGN_TOP_MID, 0, 26);

    g_desk_time_lbl = lv_label_create(g_desk_modal);
    lv_obj_set_style_text_font(g_desk_time_lbl, &font_din_58, 0);
    lv_obj_set_style_text_align(g_desk_time_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(g_desk_time_lbl, LV_ALIGN_CENTER, 0, -14);

    g_desk_date_lbl = lv_label_create(g_desk_modal);
    lv_obj_set_style_text_font(g_desk_date_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_desk_date_lbl, 1, 0);
    lv_obj_align(g_desk_date_lbl, LV_ALIGN_CENTER, 0, 28);

    g_desk_alm_pill = lv_obj_create(g_desk_modal);
    lv_obj_set_size(g_desk_alm_pill, 108, 22);
    lv_obj_align(g_desk_alm_pill, LV_ALIGN_CENTER, 0, 56);
    lv_obj_set_style_bg_opa(g_desk_alm_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_desk_alm_pill, 1, 0);
    lv_obj_set_style_radius(g_desk_alm_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_desk_alm_pill, 0, 0);
    lv_obj_clear_flag(g_desk_alm_pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_desk_alm_pill, LV_OBJ_FLAG_HIDDEN);

    g_desk_alm_lbl = lv_label_create(g_desk_alm_pill);
    lv_obj_set_style_text_font(g_desk_alm_lbl, &lv_font_montserrat_12, 0);
    lv_obj_center(g_desk_alm_lbl);

    g_desk_hint_lbl = lv_label_create(g_desk_modal);
    lv_obj_set_style_text_font(g_desk_hint_lbl, &lv_font_montserrat_12, 0);
    lv_label_set_text(g_desk_hint_lbl, "Tap for watch");
    lv_obj_align(g_desk_hint_lbl, LV_ALIGN_BOTTOM_MID, 0, -16);

    /* Force full initial render */
    g_desk_last_min = -1;
    g_desk_last_hour = -1;
    g_desk_last_day = -1;
    g_desk_last_pct = -1;
    g_desk_last_mv10 = -1;
    g_desk_last_full = -1;
    g_desk_last_nred = -1;
    g_desk_last_h12 = -1;
    g_desk_last_tvalid = -1;
    g_desk_last_alm_gen = 0xFFFFFFFFU;
    ui_desk_update();
}

/* ============================================================================== */
/* TRANSLUCENT FULL-CIRCLE INCOMING CALL MODAL (Gadgetbridge t:"call")            */
/* ============================================================================== */
static void call_modal_close(void) {
    if (g_call_modal) {
        lv_obj_del(g_call_modal);
        g_call_modal = NULL;
        if (g_active_applet == APPLET_PHOTOS && g_photo_showing_img) {
            g_photo_redraw_req = true;
        }
    }
}

static void call_action_cb(lv_event_t *e) {
    const char *act = (const char *)lv_event_get_user_data(e);
    usonic_play_pattern(USONIC_PAT_CLICK);
    if (act) {
        gadgetbridge_tx_call_action(act);
    }
    ws_set_call(false, false, NULL, NULL);
    call_modal_close();
}

void ui_refresh_call(void) {
    ws_call_t c;
    ws_get_call(&c);

    call_modal_close();
    if (!c.active || !c.incoming) {
        return;
    }

    /* Full-circle translucent dark scrim over the live watch face / active panel */
    g_call_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(g_call_modal, 240, 240);
    lv_obj_set_pos(g_call_modal, 0, 0);
    lv_obj_set_style_bg_color(g_call_modal, lv_color_hex(0x04070F), 0);
    lv_obj_set_style_bg_opa(g_call_modal, 195, 0);
    lv_obj_set_style_border_color(g_call_modal, lv_color_hex(0x00E676), 0);
    lv_obj_set_style_border_width(g_call_modal, 3, 0);
    lv_obj_set_style_radius(g_call_modal, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_call_modal, 0, 0);
    lv_obj_clear_flag(g_call_modal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *pill = lv_obj_create(g_call_modal);
    lv_obj_set_size(pill, 126, 22);
    lv_obj_align(pill, LV_ALIGN_TOP_MID, 0, 32);
    lv_obj_set_style_bg_color(pill, lv_color_hex(0x102C22), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(pill, lv_color_hex(0x00E676), 0);
    lv_obj_set_style_border_opa(pill, LV_OPA_70, 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(pill, 0, 0);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *pl = lv_label_create(pill);
    lv_obj_set_style_text_font(pl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(pl, 1, 0);
    lv_obj_set_style_text_color(pl, lv_color_hex(0x33FF9E), 0);
    lv_label_set_text(pl, "INCOMING CALL");
    lv_obj_center(pl);

    lv_obj_t *lbl_name = lv_label_create(g_call_modal);
    lv_obj_set_style_text_font(lbl_name, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(lbl_name, lv_color_white(), 0);
    lv_obj_set_style_text_align(lbl_name, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(lbl_name, LV_LABEL_LONG_DOT);
    lv_obj_set_size(lbl_name, 198, 24);
    lv_label_set_text(lbl_name, c.name[0] ? c.name : (c.number[0] ? c.number : "Unknown Caller"));
    lv_obj_align(lbl_name, LV_ALIGN_TOP_MID, 0, 74);

    if (c.number[0] && c.name[0]) {
        lv_obj_t *lbl_num = lv_label_create(g_call_modal);
        lv_obj_set_style_text_font(lbl_num, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(lbl_num, lv_color_hex(0x9AA8C2), 0);
        lv_obj_set_style_text_align(lbl_num, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(lbl_num, c.number);
        lv_obj_align(lbl_num, LV_ALIGN_TOP_MID, 0, 102);
    }

    /* Big Circular Reject (Red) & Accept (Green) Buttons */
    lv_obj_t *btn_rej = lv_btn_create(g_call_modal);
    lv_obj_set_size(btn_rej, 52, 52);
    lv_obj_set_pos(btn_rej, 46, 142);
    lv_obj_set_style_bg_color(btn_rej, lv_color_hex(0x38161E), 0);
    lv_obj_set_style_bg_opa(btn_rej, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(btn_rej, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(btn_rej, 2, 0);
    lv_obj_set_style_radius(btn_rej, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(btn_rej, 0, 0);
    lv_obj_add_style(btn_rej, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn_rej, call_action_cb, LV_EVENT_CLICKED, (void *)"REJECT");
    lv_obj_t *lr = lv_label_create(btn_rej);
    lv_obj_set_style_text_font(lr, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(lr, lv_color_hex(0xFF6B6B), 0);
    lv_label_set_text(lr, LV_SYMBOL_CLOSE);
    lv_obj_center(lr);

    lv_obj_t *btn_acc = lv_btn_create(g_call_modal);
    lv_obj_set_size(btn_acc, 52, 52);
    lv_obj_set_pos(btn_acc, 142, 142);
    lv_obj_set_style_bg_color(btn_acc, lv_color_hex(0x103626), 0);
    lv_obj_set_style_bg_opa(btn_acc, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(btn_acc, lv_color_hex(0x00E676), 0);
    lv_obj_set_style_border_width(btn_acc, 2, 0);
    lv_obj_set_style_radius(btn_acc, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(btn_acc, 0, 0);
    lv_obj_add_style(btn_acc, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn_acc, call_action_cb, LV_EVENT_CLICKED, (void *)"ACCEPT");
    lv_obj_t *la = lv_label_create(btn_acc);
    lv_obj_set_style_text_font(la, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(la, lv_color_hex(0x33FF9E), 0);
    lv_label_set_text(la, LV_SYMBOL_OK);
    lv_obj_center(la);
}

/* ============================================================================== */
/* FULL-SCREEN ALARM RINGING MODAL (Pulsing Visual Ring + Snooze +5m / Dismiss)   */
/* ============================================================================== */
static void alarm_modal_close(void) {
    if (g_alarm_pulse_tmr) {
        lv_timer_del(g_alarm_pulse_tmr);
        g_alarm_pulse_tmr = NULL;
    }
    if (g_alarm_modal) {
        lv_obj_del(g_alarm_modal);
        g_alarm_modal = NULL;
        if (g_active_applet == APPLET_PHOTOS && g_photo_showing_img) {
            g_photo_redraw_req = true;
        }
    }
}

static void alarm_pulse_tmr_cb(lv_timer_t *t) {
    ARG_UNUSED(t);
    if (!g_alarm_modal) return;
    g_alarm_pulse_phase = !g_alarm_pulse_phase;
    lv_obj_set_style_border_color(g_alarm_modal,
        g_alarm_pulse_phase ? lv_color_hex(0xFFB300) : lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(g_alarm_modal, g_alarm_pulse_phase ? 5 : 3, 0);
}

static void alarm_snooze_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    alarms_snooze();
    ui_refresh_alarm();
    ws_activity_tagged("alarm_snooze");
}

static void alarm_dismiss_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    alarms_dismiss();
    ui_refresh_alarm();
    ws_activity_tagged("alarm_dismiss");
}

void ui_refresh_alarm(void) {
    alarm_ring_state_t st;
    alarms_get_ring_state(&st);

    if (g_active_applet == APPLET_ALARMS && !g_alm_editing) {
        ui_refresh_alarms_list();
    }
    ui_refresh_launcher_subs();

    if (!st.ringing) {
        alarm_modal_close();
        return;
    }

    if (g_alarm_modal) {
        return; /* Already displaying ringing overlay */
    }

    g_alarm_pulse_phase = false;
    g_alarm_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(g_alarm_modal, 240, 240);
    lv_obj_set_pos(g_alarm_modal, 0, 0);
    lv_obj_set_style_bg_color(g_alarm_modal, lv_color_hex(0x05070E), 0);
    lv_obj_set_style_bg_opa(g_alarm_modal, 220, 0);
    lv_obj_set_style_border_color(g_alarm_modal, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(g_alarm_modal, 4, 0);
    lv_obj_set_style_radius(g_alarm_modal, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_alarm_modal, 0, 0);
    lv_obj_clear_flag(g_alarm_modal, LV_OBJ_FLAG_SCROLLABLE);

    /* Top Badge Pill */
    lv_obj_t *pill = lv_obj_create(g_alarm_modal);
    lv_obj_set_size(pill, 122, 24);
    lv_obj_align(pill, LV_ALIGN_TOP_MID, 0, 30);
    lv_obj_set_style_bg_color(pill, lv_color_hex(0x361816), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(pill, lv_color_hex(0xFF7043), 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(pill, 0, 0);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *pl = lv_label_create(pill);
    lv_obj_set_style_text_font(pl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(pl, 1, 0);
    lv_obj_set_style_text_color(pl, lv_color_hex(0xFFAB91), 0);
    lv_label_set_text(pl, st.is_test ? LV_SYMBOL_BELL " TEST"
                        : (st.from_snooze ? LV_SYMBOL_BELL " SNOOZE" : LV_SYMBOL_BELL " ALARM"));
    lv_obj_center(pl);

    /* Hero Alarm Time */
    char tbuf[16];
    alarms_format_time(st.hour, st.min, ws_get_time_format_12h(), tbuf, sizeof(tbuf));
    lv_obj_t *lbl_t = lv_label_create(g_alarm_modal);
    lv_obj_set_style_text_font(lbl_t, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(lbl_t, lv_color_white(), 0);
    lv_label_set_text(lbl_t, tbuf);
    lv_obj_align(lbl_t, LV_ALIGN_TOP_MID, 0, 74);

    /* Mode Hint (shows uSonicSD vs Visual fallback in SD+USB mode) */
    lv_obj_t *lbl_sub = lv_label_create(g_alarm_modal);
    lv_obj_set_style_text_font(lbl_sub, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_sub, lv_color_hex(0x94A3B8), 0);
    lv_label_set_text(lbl_sub, usonic_is_enabled() ? "Haptic + Chime" : "Visual Mode (SD+USB)");
    lv_obj_align(lbl_sub, LV_ALIGN_TOP_MID, 0, 110);

    /* Big Snooze (+5m) & Dismiss Action Pills */
    lv_obj_t *btn_snz = lv_btn_create(g_alarm_modal);
    lv_obj_set_size(btn_snz, 84, 42);
    lv_obj_set_pos(btn_snz, 30, 142);
    lv_obj_set_style_bg_color(btn_snz, lv_color_hex(0x2F210A), 0);
    lv_obj_set_style_bg_opa(btn_snz, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(btn_snz, lv_color_hex(0xFFB300), 0);
    lv_obj_set_style_border_width(btn_snz, 2, 0);
    lv_obj_set_style_radius(btn_snz, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(btn_snz, 0, 0);
    lv_obj_set_ext_click_area(btn_snz, 8);
    lv_obj_add_style(btn_snz, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn_snz, alarm_snooze_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lsn = lv_label_create(btn_snz);
    lv_obj_set_style_text_font(lsn, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lsn, lv_color_hex(0xFFD54F), 0);
    lv_label_set_text(lsn, "+5 min");
    lv_obj_center(lsn);

    lv_obj_t *btn_dis = lv_btn_create(g_alarm_modal);
    lv_obj_set_size(btn_dis, 84, 42);
    lv_obj_set_pos(btn_dis, 126, 142);
    lv_obj_set_style_bg_color(btn_dis, lv_color_hex(0x38161E), 0);
    lv_obj_set_style_bg_opa(btn_dis, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(btn_dis, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(btn_dis, 2, 0);
    lv_obj_set_style_radius(btn_dis, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(btn_dis, 0, 0);
    lv_obj_set_ext_click_area(btn_dis, 8);
    lv_obj_add_style(btn_dis, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn_dis, alarm_dismiss_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lds = lv_label_create(btn_dis);
    lv_obj_set_style_text_font(lds, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lds, lv_color_hex(0xFF8A80), 0);
    lv_label_set_text(lds, "Dismiss");
    lv_obj_center(lds);

    g_alarm_pulse_tmr = lv_timer_create(alarm_pulse_tmr_cb, 450, NULL);
}

/* ============================================================================== */
/* GUIDED MOTION-TRIGGERED WRIST-WAKE CALIBRATION MODAL (Long-Press "Wake")       */
/* ============================================================================== */
typedef enum {
    CAL_IDLE = 0,
    CAL_WAIT_REST,
    CAL_WAIT_LIFT,
    CAL_DONE,
} cal_phase_t;

static lv_timer_t *g_cal_tmr = NULL;
static lv_obj_t *g_cal_arc = NULL;
static lv_obj_t *g_cal_sub_lbl = NULL;
static lv_obj_t *g_cal_msg_lbl = NULL;
static lv_obj_t *g_cal_btn_pri = NULL;
static lv_obj_t *g_cal_btn_pri_lbl = NULL;
static lv_obj_t *g_cal_btn_sec = NULL;
static lv_obj_t *g_cal_btn_sec_lbl = NULL;

static cal_phase_t g_cal_phase = CAL_IDLE;
static uint8_t g_cal_rep = 0U;
static uint8_t g_cal_steady = 0U;
static uint16_t g_cal_ticks = 0U;
static int16_t g_cal_px = 0, g_cal_py = 0, g_cal_pz = 0;
static bool g_cal_have_prev = false;
static int32_t g_cal_sx = 0, g_cal_sy = 0, g_cal_sz = 0;
static int16_t g_cal_rx = 0, g_cal_ry = 0, g_cal_rz = 0;
static int32_t g_cal_peak_axis = 0;
static int32_t g_cal_sum_az = 0;
static int16_t g_cal_rep_az[2];
static int32_t g_cal_rep_slope[2];
static int32_t g_cal_rep_zlift[2];
static int32_t g_cal_rep_shift[2];
static imu_wake_cal_t g_cal_pending;

static void imu_cal_modal_close(void) {
    if (g_cal_tmr) {
        lv_timer_del(g_cal_tmr);
        g_cal_tmr = NULL;
    }
    if (g_cal_modal) {
        lv_obj_del(g_cal_modal);
        g_cal_modal = NULL;
    }
    g_cal_arc = g_cal_sub_lbl = g_cal_msg_lbl = NULL;
    g_cal_btn_pri = g_cal_btn_pri_lbl = NULL;
    g_cal_btn_sec = g_cal_btn_sec_lbl = NULL;
}

static void imu_cal_sync_ui(void) {
    if (!g_cal_modal) return;
    if (g_cal_phase == CAL_IDLE) {
        imu_wake_cal_t cur;
        imu_get_wake_cal(&cur);
        char msg[112];
        snprintf(msg, sizeof(msg),
                 "Tap Start, lower arm ~2s,\nthen lift wrist to read.\n\nCurrent: %umg | %dmg",
                 (unsigned)cur.wake_ths * 62U, (int)cur.face_up_az_mg);
        lv_label_set_text(g_cal_sub_lbl, "READY");
        lv_label_set_text(g_cal_msg_lbl, msg);
        lv_arc_set_value(g_cal_arc, 0);
        lv_obj_set_style_arc_color(g_cal_arc, lv_color_hex(0x00E5FF), LV_PART_INDICATOR);
        lv_label_set_text(g_cal_btn_pri_lbl, "Start");
        lv_label_set_text(g_cal_btn_sec_lbl, "Default");
        lv_obj_clear_flag(g_cal_btn_pri, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(g_cal_btn_sec, LV_OBJ_FLAG_HIDDEN);
    } else if (g_cal_phase == CAL_WAIT_REST || g_cal_phase == CAL_WAIT_LIFT) {
        char sub[20];
        snprintf(sub, sizeof(sub), "REP %u / 2", (unsigned)(g_cal_rep + 1U));
        lv_label_set_text(g_cal_sub_lbl, sub);
        if (g_cal_rep == 0U && g_cal_phase == CAL_WAIT_REST) {
            lv_label_set_text(g_cal_msg_lbl, "Lower arm ~2s,\nthen lift wrist\nnaturally to read.");
            lv_arc_set_value(g_cal_arc, 15);
        } else if (g_cal_phase == CAL_WAIT_LIFT) {
            lv_label_set_text(g_cal_msg_lbl,
                (g_cal_rep == 0U) ? "Rest locked.\nLift wrist to read!"
                                  : "Rest 2 locked.\nLift wrist to read!");
            lv_arc_set_value(g_cal_arc, (g_cal_rep == 0U) ? 35 : 80);
        } else {
            lv_label_set_text(g_cal_msg_lbl, "Lift 1/2 Got It!\nLower arm ~2s,\nthen lift again (2/2)");
            lv_arc_set_value(g_cal_arc, 55);
        }
        lv_obj_set_style_arc_color(g_cal_arc, lv_color_hex(0x00E5FF), LV_PART_INDICATOR);
        lv_obj_add_flag(g_cal_btn_pri, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(g_cal_btn_sec_lbl, "Cancel");
        lv_obj_clear_flag(g_cal_btn_sec, LV_OBJ_FLAG_HIDDEN);
    } else if (g_cal_phase == CAL_DONE) {
        char msg[112];
        snprintf(msg, sizeof(msg),
                 "Measured Profile:\nTHS: %umg | Tilt: %dmg\nLift: %dmg | Shift: %dmg",
                 (unsigned)g_cal_pending.wake_ths * 62U,
                 (int)g_cal_pending.face_up_az_mg,
                 (int)g_cal_pending.min_z_lift_mg,
                 (int)g_cal_pending.min_net_shift_mg);
        lv_label_set_text(g_cal_sub_lbl, "COMPLETE");
        lv_label_set_text(g_cal_msg_lbl, msg);
        lv_arc_set_value(g_cal_arc, 100);
        lv_obj_set_style_arc_color(g_cal_arc, lv_color_hex(0x00E676), LV_PART_INDICATOR);
        lv_label_set_text(g_cal_btn_pri_lbl, "Save");
        lv_label_set_text(g_cal_btn_sec_lbl, "Retry");
        lv_obj_clear_flag(g_cal_btn_pri, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(g_cal_btn_sec, LV_OBJ_FLAG_HIDDEN);
    }
}

static void imu_cal_finish_compute(void) {
    int32_t avg_slope = (g_cal_rep_slope[0] + g_cal_rep_slope[1]) / 2;
    int32_t avg_az    = (g_cal_rep_az[0] + g_cal_rep_az[1]) / 2;
    int32_t avg_zl    = (g_cal_rep_zlift[0] + g_cal_rep_zlift[1]) / 2;
    int32_t avg_sh    = (g_cal_rep_shift[0] + g_cal_rep_shift[1]) / 2;

    /* Account for LSM6DS3TR-C /2 hardware slope filter + 70% comfort margin */
    int32_t ths = (avg_slope * 35 / 100 + 31) / 62;
    if (ths < 1) ths = 1;
    if (ths > 4) ths = 4;

    int32_t face_up = avg_az + 120;
    if (face_up < -680) face_up = -680;
    if (face_up > -360) face_up = -360;

    int32_t min_zl = (avg_zl * 45) / 100;
    if (min_zl < 60)  min_zl = 60;
    if (min_zl > 200) min_zl = 200;

    int32_t min_sh = (avg_sh * 45) / 100;
    if (min_sh < 220) min_sh = 220;
    if (min_sh > 480) min_sh = 480;

    g_cal_pending.magic = IMU_WAKE_CAL_MAGIC;
    g_cal_pending.version = IMU_WAKE_CAL_VER;
    g_cal_pending.wake_ths = (uint8_t)ths;
    g_cal_pending.face_up_az_mg = (int16_t)face_up;
    g_cal_pending.min_z_lift_mg = (int16_t)min_zl;
    g_cal_pending.min_net_shift_mg = (int16_t)min_sh;
}

static void imu_cal_tmr_cb(lv_timer_t *t) {
    ARG_UNUSED(t);
    if (!g_cal_modal || (g_cal_phase != CAL_WAIT_REST && g_cal_phase != CAL_WAIT_LIFT)) {
        return;
    }

    g_cal_ticks++;
    if ((g_cal_ticks % 25U) == 0U) {
        ws_activity_tagged("imu_cal");
    }

    int16_t ax = 0, ay = 0, az = 0;
    if (imu_read_accel_mg(&ax, &ay, &az) != 0) {
        g_cal_phase = CAL_IDLE;
        if (g_cal_tmr) {
            lv_timer_del(g_cal_tmr);
            g_cal_tmr = NULL;
        }
        imu_cal_sync_ui();
        lv_label_set_text(g_cal_msg_lbl, "IMU read error.\nCheck sensor.");
        return;
    }

    if (!g_cal_have_prev) {
        g_cal_px = ax; g_cal_py = ay; g_cal_pz = az;
        g_cal_have_prev = true;
        return;
    }

    int32_t dx = abs(ax - g_cal_px);
    int32_t dy = abs(ay - g_cal_py);
    int32_t dz = abs(az - g_cal_pz);
    int32_t step_delta = dx + dy + dz;
    int32_t axis_delta = (dx > dy) ? dx : dy;
    if (dz > axis_delta) axis_delta = dz;

    g_cal_px = ax; g_cal_py = ay; g_cal_pz = az;

    if (g_cal_phase == CAL_WAIT_REST) {
        /* Wait for ~0.4s still at lowered / resting angle */
        if (step_delta <= 140 && (az > -420 || g_cal_ticks > 20U)) {
            g_cal_steady++;
            g_cal_sx += ax;
            g_cal_sy += ay;
            g_cal_sz += az;
            if (g_cal_steady >= 10U) {
                g_cal_rx = (int16_t)(g_cal_sx / 10);
                g_cal_ry = (int16_t)(g_cal_sy / 10);
                g_cal_rz = (int16_t)(g_cal_sz / 10);
                g_cal_phase = CAL_WAIT_LIFT;
                g_cal_steady = 0U;
                g_cal_peak_axis = 0;
                g_cal_sum_az = 0;
                imu_cal_sync_ui();
            }
        } else {
            g_cal_steady = 0U;
            g_cal_sx = g_cal_sy = g_cal_sz = 0;
        }
    } else if (g_cal_phase == CAL_WAIT_LIFT) {
        if (axis_delta > g_cal_peak_axis) {
            g_cal_peak_axis = axis_delta;
        }
        int32_t z_lift = (int32_t)g_cal_rz - (int32_t)az;
        int32_t net_shift = abs(ax - g_cal_rx) + abs(ay - g_cal_ry) + abs(az - g_cal_rz);

        if (az <= -320 && step_delta <= 160 && (z_lift >= 100 || net_shift >= 220)) {
            g_cal_steady++;
            g_cal_sum_az += az;
            if (g_cal_steady >= 8U) {
                int16_t avg_az = (int16_t)(g_cal_sum_az / 8);
                g_cal_rep_az[g_cal_rep] = avg_az;
                g_cal_rep_slope[g_cal_rep] = g_cal_peak_axis;
                g_cal_rep_zlift[g_cal_rep] = (int32_t)g_cal_rz - (int32_t)avg_az;
                g_cal_rep_shift[g_cal_rep] = net_shift;

                if (g_cal_rep == 0U) {
                    g_cal_rep = 1U;
                    g_cal_phase = CAL_WAIT_REST;
                    g_cal_steady = 0U;
                    g_cal_ticks = 0U;
                    g_cal_sx = g_cal_sy = g_cal_sz = 0;
                    imu_cal_sync_ui();
                } else {
                    imu_cal_finish_compute();
                    g_cal_phase = CAL_DONE;
                    if (g_cal_tmr) {
                        lv_timer_del(g_cal_tmr);
                        g_cal_tmr = NULL;
                    }
                    imu_cal_sync_ui();
                }
            }
        } else {
            g_cal_steady = 0U;
            g_cal_sum_az = 0;
        }
    }
}

static void imu_cal_start_sampling(void) {
    g_cal_rep = 0U;
    g_cal_phase = CAL_WAIT_REST;
    g_cal_steady = 0U;
    g_cal_ticks = 0U;
    g_cal_have_prev = false;
    g_cal_sx = g_cal_sy = g_cal_sz = 0;
    g_cal_peak_axis = 0;
    g_cal_sum_az = 0;
    ws_activity_tagged("imu_cal");
    if (!g_cal_tmr) {
        g_cal_tmr = lv_timer_create(imu_cal_tmr_cb, 40, NULL);
    }
    imu_cal_sync_ui();
}

static void imu_cal_pri_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    if (g_cal_phase == CAL_IDLE) {
        imu_cal_start_sampling();
    } else if (g_cal_phase == CAL_DONE) {
        imu_set_wake_cal(&g_cal_pending);
        if (!ws_get_wrist_wake_en()) {
            ws_set_wrist_wake_en(true);
            ui_refresh_settings();
        }
        slot_mode_schedule_imucal_save();
        imu_cal_modal_close();
    }
}

static void imu_cal_sec_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    if (g_cal_phase == CAL_IDLE) {
        imu_reset_wake_cal();
        slot_mode_schedule_imucal_save();
        imu_cal_modal_close();
    } else if (g_cal_phase == CAL_WAIT_REST || g_cal_phase == CAL_WAIT_LIFT) {
        if (g_cal_tmr) {
            lv_timer_del(g_cal_tmr);
            g_cal_tmr = NULL;
        }
        g_cal_phase = CAL_IDLE;
        imu_cal_sync_ui();
    } else if (g_cal_phase == CAL_DONE) {
        imu_cal_start_sampling();
    }
}

static void imu_cal_close_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    imu_cal_modal_close();
}

static void imu_cal_modal_open(void) {
    if (g_cal_modal) return;

    g_cal_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(g_cal_modal, 240, 240);
    lv_obj_set_pos(g_cal_modal, 0, 0);
    lv_obj_set_style_bg_color(g_cal_modal, lv_color_hex(0x060B16), 0);
    lv_obj_set_style_bg_opa(g_cal_modal, 242, 0);
    lv_obj_set_style_border_width(g_cal_modal, 0, 0);
    lv_obj_set_style_radius(g_cal_modal, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_cal_modal, 0, 0);
    lv_obj_clear_flag(g_cal_modal, LV_OBJ_FLAG_SCROLLABLE);

    g_cal_arc = lv_arc_create(g_cal_modal);
    lv_obj_set_size(g_cal_arc, 226, 226);
    lv_obj_center(g_cal_arc);
    lv_arc_set_bg_angles(g_cal_arc, 0, 360);
    lv_arc_set_rotation(g_cal_arc, 270);
    lv_arc_set_range(g_cal_arc, 0, 100);
    lv_arc_set_value(g_cal_arc, 0);
    lv_obj_remove_style(g_cal_arc, NULL, LV_PART_KNOB);
    lv_obj_set_style_arc_width(g_cal_arc, 5, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_cal_arc, 5, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_cal_arc, lv_color_hex(0x16243D), LV_PART_MAIN);
    lv_obj_set_style_arc_color(g_cal_arc, lv_color_hex(0x00E5FF), LV_PART_INDICATOR);
    lv_obj_clear_flag(g_cal_arc, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *hdr = lv_label_create(g_cal_modal);
    lv_obj_set_style_text_font(hdr, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(hdr, 2, 0);
    lv_obj_set_style_text_color(hdr, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(hdr, "WRIST WAKE CAL");
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 26);

    g_cal_sub_lbl = lv_label_create(g_cal_modal);
    lv_obj_set_style_text_font(g_cal_sub_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_cal_sub_lbl, 1, 0);
    lv_obj_set_style_text_color(g_cal_sub_lbl, lv_color_hex(0x33FF9E), 0);
    lv_label_set_text(g_cal_sub_lbl, "READY");
    lv_obj_align(g_cal_sub_lbl, LV_ALIGN_TOP_MID, 0, 44);

    g_cal_msg_lbl = lv_label_create(g_cal_modal);
    lv_obj_set_style_text_font(g_cal_msg_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_cal_msg_lbl, lv_color_hex(0xE0ECFF), 0);
    lv_obj_set_style_text_align(g_cal_msg_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(g_cal_msg_lbl, 186);
    lv_obj_align(g_cal_msg_lbl, LV_ALIGN_TOP_MID, 0, 68);

    g_cal_btn_pri = lv_btn_create(g_cal_modal);
    lv_obj_set_size(g_cal_btn_pri, 80, 32);
    lv_obj_set_pos(g_cal_btn_pri, 36, 146);
    lv_obj_set_style_bg_color(g_cal_btn_pri, lv_color_hex(0x103626), 0);
    lv_obj_set_style_bg_opa(g_cal_btn_pri, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_cal_btn_pri, lv_color_hex(0x00E676), 0);
    lv_obj_set_style_border_width(g_cal_btn_pri, 1, 0);
    lv_obj_set_style_radius(g_cal_btn_pri, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(g_cal_btn_pri, 0, 0);
    lv_obj_add_style(g_cal_btn_pri, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(g_cal_btn_pri, imu_cal_pri_cb, LV_EVENT_CLICKED, NULL);
    g_cal_btn_pri_lbl = lv_label_create(g_cal_btn_pri);
    lv_obj_set_style_text_font(g_cal_btn_pri_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_cal_btn_pri_lbl, lv_color_hex(0x33FF9E), 0);
    lv_obj_center(g_cal_btn_pri_lbl);

    g_cal_btn_sec = lv_btn_create(g_cal_modal);
    lv_obj_set_size(g_cal_btn_sec, 80, 32);
    lv_obj_set_pos(g_cal_btn_sec, 124, 146);
    lv_obj_set_style_bg_color(g_cal_btn_sec, lv_color_hex(0x132036), 0);
    lv_obj_set_style_bg_opa(g_cal_btn_sec, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_cal_btn_sec, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(g_cal_btn_sec, 1, 0);
    lv_obj_set_style_radius(g_cal_btn_sec, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(g_cal_btn_sec, 0, 0);
    lv_obj_add_style(g_cal_btn_sec, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(g_cal_btn_sec, imu_cal_sec_cb, LV_EVENT_CLICKED, NULL);
    g_cal_btn_sec_lbl = lv_label_create(g_cal_btn_sec);
    lv_obj_set_style_text_font(g_cal_btn_sec_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_cal_btn_sec_lbl, lv_color_hex(0x80D8FF), 0);
    lv_obj_center(g_cal_btn_sec_lbl);

    lv_obj_t *btn_x = lv_btn_create(g_cal_modal);
    lv_obj_set_size(btn_x, 30, 30);
    lv_obj_align(btn_x, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_ext_click_area(btn_x, 12);
    apply_btn_polish(btn_x);
    lv_obj_set_style_border_color(btn_x, lv_color_hex(0x5F7294), 0);
    lv_obj_set_style_border_width(btn_x, 1, 0);
    lv_obj_set_style_radius(btn_x, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_x, 0, 0);
    lv_obj_add_event_cb(btn_x, imu_cal_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lx = lv_label_create(btn_x);
    lv_obj_set_style_text_font(lx, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lx, lv_color_hex(0x94A3B8), 0);
    lv_label_set_text(lx, LV_SYMBOL_CLOSE);
    lv_obj_center(lx);

    g_cal_phase = CAL_IDLE;
    imu_cal_sync_ui();
}

/* ============================================================================== */
/* BLE OTA Transition & Post-Update Confirmation Bookend Modals                   */
/* ============================================================================== */
static lv_obj_t *g_ota_modal = NULL;
static lv_obj_t *g_ota_done_modal = NULL;
static lv_timer_t *g_ota_done_tmr = NULL;

static void ota_done_close(void) {
    if (g_ota_done_tmr) {
        lv_timer_del(g_ota_done_tmr);
        g_ota_done_tmr = NULL;
    }
    if (g_ota_done_modal) {
        lv_obj_del(g_ota_done_modal);
        g_ota_done_modal = NULL;
    }
}

static void ota_done_tmr_cb(lv_timer_t *t) {
    ARG_UNUSED(t);
    g_ota_done_tmr = NULL; /* 1-shot timer auto-deletes after callback */
    if (g_ota_done_modal) {
        lv_obj_del(g_ota_done_modal);
        g_ota_done_modal = NULL;
    }
}

static void ota_done_tap_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    ota_done_close();
}

void ui_show_ota_entering(void) {
    ui_desk_hide();
    ota_done_close();
    if (g_ota_modal) {
        lv_obj_del(g_ota_modal);
        g_ota_modal = NULL;
    }

    g_ota_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(g_ota_modal, 240, 240);
    lv_obj_set_pos(g_ota_modal, 0, 0);
    lv_obj_set_style_bg_color(g_ota_modal, lv_color_hex(0x050A14), 0);
    lv_obj_set_style_bg_opa(g_ota_modal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_ota_modal, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(g_ota_modal, 3, 0);
    lv_obj_set_style_radius(g_ota_modal, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_ota_modal, 0, 0);
    lv_obj_clear_flag(g_ota_modal, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *icon = lv_label_create(g_ota_modal);
    lv_obj_set_style_text_font(icon, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(icon, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(icon, LV_SYMBOL_DOWNLOAD);
    lv_obj_align(icon, LV_ALIGN_CENTER, 0, -58);

    lv_obj_t *kicker = lv_label_create(g_ota_modal);
    lv_obj_set_style_text_font(kicker, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(kicker, 2, 0);
    lv_obj_set_style_text_color(kicker, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(kicker, "WATCH UPDATE");
    lv_obj_align(kicker, LV_ALIGN_CENTER, 0, -28);

    lv_obj_t *title = lv_label_create(g_ota_modal);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_label_set_text(title, "UPDATING...");
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -6);

    lv_obj_t *sub = lv_label_create(g_ota_modal);
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(0x94A3B8), 0);
    lv_obj_set_style_text_align(sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(sub, 186);
    lv_label_set_text(sub, "Takes ~1-5 minutes.\nScreen turns off while updating.\nKeep your phone nearby.");
    lv_obj_align(sub, LV_ALIGN_CENTER, 0, 38);

    lv_obj_t *pill = lv_obj_create(g_ota_modal);
    lv_obj_set_size(pill, 72, 22);
    lv_obj_align(pill, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_obj_set_style_bg_color(pill, lv_color_hex(0x0B1A2E), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(pill, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(pill, 0, 0);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *ver = lv_label_create(pill);
    lv_obj_set_style_text_font(ver, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(ver, lv_color_hex(0x80D8FF), 0);
    lv_label_set_text(ver, "v" XW_FW_VERSION);
    lv_obj_center(ver);
}

void ui_show_update_complete(const char *ver) {
    if (g_ota_modal) {
        lv_obj_del(g_ota_modal);
        g_ota_modal = NULL;
    }
    ota_done_close();

    g_ota_done_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(g_ota_done_modal, 240, 240);
    lv_obj_set_pos(g_ota_done_modal, 0, 0);
    lv_obj_set_style_bg_color(g_ota_done_modal, lv_color_hex(0x05100C), 0);
    lv_obj_set_style_bg_opa(g_ota_done_modal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_ota_done_modal, lv_color_hex(0x00E676), 0);
    lv_obj_set_style_border_width(g_ota_done_modal, 3, 0);
    lv_obj_set_style_radius(g_ota_done_modal, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_ota_done_modal, 0, 0);
    lv_obj_clear_flag(g_ota_done_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(g_ota_done_modal, ota_done_tap_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *icon = lv_label_create(g_ota_done_modal);
    lv_obj_set_style_text_font(icon, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(icon, lv_color_hex(0x00E676), 0);
    lv_label_set_text(icon, LV_SYMBOL_OK);
    lv_obj_align(icon, LV_ALIGN_CENTER, 0, -56);

    lv_obj_t *kicker = lv_label_create(g_ota_done_modal);
    lv_obj_set_style_text_font(kicker, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(kicker, 2, 0);
    lv_obj_set_style_text_color(kicker, lv_color_hex(0x00E676), 0);
    lv_label_set_text(kicker, "UPDATE COMPLETE");
    lv_obj_align(kicker, LV_ALIGN_CENTER, 0, -20);

    char vbuf[24];
    snprintf(vbuf, sizeof(vbuf), "v%s", (ver && ver[0]) ? ver : XW_FW_VERSION);
    lv_obj_t *vlbl = lv_label_create(g_ota_done_modal);
    lv_obj_set_style_text_font(vlbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(vlbl, lv_color_white(), 0);
    lv_label_set_text(vlbl, vbuf);
    lv_obj_align(vlbl, LV_ALIGN_CENTER, 0, 12);

    lv_obj_t *sub = lv_label_create(g_ota_done_modal);
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(0x94A3B8), 0);
    lv_label_set_text(sub, "Ready to use");
    lv_obj_align(sub, LV_ALIGN_CENTER, 0, 44);

    lv_obj_t *tap = lv_label_create(g_ota_done_modal);
    lv_obj_set_style_text_font(tap, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(tap, lv_color_hex(0x5E728A), 0);
    lv_label_set_text(tap, "Tap to dismiss");
    lv_obj_align(tap, LV_ALIGN_BOTTOM_MID, 0, -22);

    g_ota_done_tmr = lv_timer_create(ota_done_tmr_cb, 4000, NULL);
    if (g_ota_done_tmr) {
        lv_timer_set_repeat_count(g_ota_done_tmr, 1);
    }
}

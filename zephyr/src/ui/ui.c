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
#include "ui.h"
#include "watch_faces.h"
#include "watch_state.h"
#include "periph/slot_mode.h"
#include "periph/usonic.h"

LOG_MODULE_REGISTER(ui, LOG_LEVEL_INF);

/* Direct Hardware CST816S specs from Devicetree */
static const struct i2c_dt_spec touch_i2c = I2C_DT_SPEC_GET(DT_NODELABEL(cst816s));
static const struct gpio_dt_spec touch_int = GPIO_DT_SPEC_GET(DT_NODELABEL(cst816s), irq_gpios);
static struct gpio_callback touch_int_cb_data;

static void touch_int_isr(const struct device *dev, struct gpio_callback *cb, uint32_t pins) {
    ARG_UNUSED(dev);
    ARG_UNUSED(cb);
    ARG_UNUSED(pins);
    /* One-shot LEVEL wake IRQ: disarm immediately so a held LOW pin cannot re-enter or latch PORT DETECT */
    gpio_pin_interrupt_configure(touch_int.port, touch_int.pin, GPIO_INT_DISABLE);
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
static lv_obj_t *g_notif_stripe = NULL;
static lv_obj_t *g_notif_sender_lbl = NULL;
static lv_obj_t *g_notif_page_lbl = NULL;
static lv_obj_t *g_notif_title_lbl = NULL;
static lv_obj_t *g_notif_body_lbl = NULL;
static lv_obj_t *g_notif_btn_prev = NULL;
static lv_obj_t *g_notif_btn_next = NULL;
static lv_obj_t *g_notif_btn_dismiss = NULL;
static lv_obj_t *g_notif_badge_dot = NULL;
static uint8_t g_notif_cur_idx = 0;

/* Shared Commercial UI Styles (Gradient Depth Cards + Tactile Press States) */
static lv_style_t style_card;
static lv_style_t style_btn_base;
static lv_style_t style_btn_pressed;

static lv_color_t g_drawer_grad[240];

static void init_ui_styles(void) {
    /* Precompute 240-row drawer vertical depth gradient (#0F172A -> #04070F) */
    for (int y = 0; y < 240; y++) {
        uint8_t r = (uint8_t)(0x0F + (((0x04 - 0x0F) * y) / 239));
        uint8_t g = (uint8_t)(0x17 + (((0x07 - 0x17) * y) / 239));
        uint8_t b = (uint8_t)(0x2A + (((0x0F - 0x2A) * y) / 239));
        g_drawer_grad[y] = lv_color_make(r, g, b);
    }

    /* Subtle gradient depth cards & tactile buttons */
    lv_style_init(&style_card);
    lv_style_set_bg_color(&style_card, lv_color_hex(0x18233B));
    lv_style_set_bg_grad_color(&style_card, lv_color_hex(0x0E1526));
    lv_style_set_bg_grad_dir(&style_card, LV_GRAD_DIR_VER);
    lv_style_set_bg_opa(&style_card, LV_OPA_COVER);
    lv_style_set_border_color(&style_card, lv_color_hex(0x2B3D60));
    lv_style_set_border_width(&style_card, 1);
    lv_style_set_radius(&style_card, 10);

    lv_style_init(&style_btn_base);
    lv_style_set_bg_color(&style_btn_base, lv_color_hex(0x243150));
    lv_style_set_bg_grad_color(&style_btn_base, lv_color_hex(0x161F36));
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

static void set_pill_active(lv_obj_t *btn, bool active, uint32_t top_hex, uint32_t bot_hex) {
    if (!btn) return;
    lv_obj_t *lbl = lv_obj_get_child(btn, 0);
    if (active) {
        lv_obj_set_style_bg_color(btn, lv_color_hex(top_hex), 0);
        lv_obj_set_style_bg_grad_color(btn, lv_color_hex(bot_hex ? bot_hex : top_hex), 0);
        lv_obj_set_style_bg_grad_dir(btn, LV_GRAD_DIR_VER, 0);
        if (lbl) lv_obj_set_style_text_color(lbl, lv_color_hex(0x050810), 0);
    } else {
        lv_obj_remove_local_style_prop(btn, LV_STYLE_BG_COLOR, 0);
        lv_obj_remove_local_style_prop(btn, LV_STYLE_BG_GRAD_COLOR, 0);
        lv_obj_remove_local_style_prop(btn, LV_STYLE_BG_GRAD_DIR, 0);
        if (lbl) lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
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

static void drawer_rim_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    const drawer_rim_cfg_t *cfg = (const drawer_rim_cfg_t *)lv_event_get_user_data(e);
    if (!obj || !draw_ctx || !cfg || !draw_ctx->buf || !draw_ctx->clip_area) return;

    /* Zero-cost 32-bit vertical depth gradient backdrop (#0F172A -> #04070F) */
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

static lv_obj_t *g_hourly_chart = NULL;
static uint16_t  g_hourly_data[24] = {0};
static uint16_t  g_hourly_max = 100;
static uint8_t   g_hourly_cur = 0;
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
static lv_obj_t *g_btn_faces[WF_COUNT] = {NULL};
static lv_obj_t *g_btn_slot_sd = NULL;
static lv_obj_t *g_btn_slot_usonic = NULL;
static lv_obj_t *g_lbl_slot_status = NULL;
static lv_obj_t *g_settings_ble_lbl = NULL;
static lv_obj_t *g_settings_bat_lbl = NULL;

/* Notification Popup Modal */
static lv_obj_t *notif_modal = NULL;

/* Forward declarations */
static void notif_page_prev(void);
static void notif_page_next(void);
static void act_toggle_view(void);
static void ui_refresh_face_buttons(uint8_t active_face);
static void ui_refresh_slot_status(void);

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
        ui_refresh_slot_status();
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

static void return_to_clock_cb(lv_event_t *e) {
    ARG_UNUSED(e);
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
    /*
     * Use GPIO_INT_LEVEL_LOW (one-shot, disarmed in ISR) instead of edge triggers:
     * natively uses <1 uA nRF52840 PORT SENSE without GPIOTE IN channels or
     * edge-sense polarity-flip lockups.
     */
    gpio_pin_interrupt_configure(touch_int.port, touch_int.pin,
                                 enable ? GPIO_INT_LEVEL_LOW : GPIO_INT_DISABLE);
}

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
            ui_refresh_slot_status();
        }
    }
    slide_apply_offset(ox, oy);
}

static void my_touchpad_read(lv_indev_drv_t *drv, lv_indev_data_t *data) {
    ARG_UNUSED(drv);
    int16_t tx = 0, ty = 0;

    if (touch_hw_read(&tx, &ty)) {
        data->point.x = tx;
        data->point.y = ty;

        if (!gesture_active) {
            ws_activity_tagged("touchpad_press");
            gesture_start_x = tx;
            gesture_start_y = ty;
            gesture_start_ms = k_uptime_get();
            drag_axis = 0;
            drag_last_dx = 0;
            drag_last_dy = 0;
            gesture_active = true;
            data->state = LV_INDEV_STATE_PRESSED;
            return;
        }

        int16_t dx = tx - gesture_start_x;
        int16_t dy = ty - gesture_start_y;
        drag_last_dx = dx;
        drag_last_dy = dy;

        if (notif_modal != NULL) {
            data->state = LV_INDEV_STATE_PRESSED;
            return;
        }

        /* Lock gesture axis once finger moves >= 10 px */
        if (drag_axis == 0 && (abs(dx) >= 10 || abs(dy) >= 10)) {
            if (abs(dx) >= abs(dy)) {
                if (g_current_tile == tile_top || g_current_tile == tile_bottom) {
                    drag_axis = 3; /* In-tile horizontal paging / chart toggle */
                } else {
                    drag_axis = 1; /* Live 1:1 horizontal tile drag */
                    lv_anim_del(tv, tile_anim_exec_cb);
                    g_anim_active = false;
                    g_drag_sliding = true;
                    wf_set_sliding(true);
                }
            } else {
                if (g_current_tile == tile_center || g_current_tile == tile_top ||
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
        } else if (drag_axis == 3) {
            data->state = LV_INDEV_STATE_RELEASED;
            return;
        }

        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        if (gesture_active && notif_modal == NULL) {
            int64_t dt_ms = k_uptime_get() - gesture_start_ms;
            /* Fast flick (>= 18 px in < 220 ms) or deliberate drag (>= 42 px) commits transition */
            int16_t commit_px = (dt_ms < 220) ? 18 : 42;

            if (drag_axis == 1) {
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
                    act_toggle_view();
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
    add_drawer_rim(parent, 0);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(title, 2, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(title, "NOTIFICATIONS");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 17);

    /* Gradient Depth Notification Card with App-Colored Left Accent Stripe */
    g_notif_card = lv_obj_create(parent);
    lv_obj_set_size(g_notif_card, 204, 132);
    lv_obj_align(g_notif_card, LV_ALIGN_CENTER, 0, 5);
    lv_obj_add_style(g_notif_card, &style_card, 0);
    lv_obj_set_style_border_color(g_notif_card, lv_color_hex(0x28436B), 0);
    lv_obj_set_style_pad_all(g_notif_card, 6, 0);
    lv_obj_clear_flag(g_notif_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(g_notif_card, LV_SCROLLBAR_MODE_OFF);

    g_notif_stripe = lv_obj_create(g_notif_card);
    lv_obj_set_size(g_notif_stripe, 3, 78);
    lv_obj_align(g_notif_stripe, LV_ALIGN_TOP_LEFT, 0, 2);
    lv_obj_set_style_bg_color(g_notif_stripe, lv_color_hex(0x00E676), 0);
    lv_obj_set_style_border_width(g_notif_stripe, 0, 0);
    lv_obj_set_style_radius(g_notif_stripe, 2, 0);
    lv_obj_clear_flag(g_notif_stripe, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    /* Sender Label */
    g_notif_sender_lbl = lv_label_create(g_notif_card);
    lv_obj_set_style_text_font(g_notif_sender_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_notif_sender_lbl, 1, 0);
    lv_obj_set_style_text_color(g_notif_sender_lbl, lv_color_hex(0x00E676), 0);
    lv_label_set_text(g_notif_sender_lbl, "NO NEW ALERTS");
    lv_obj_align(g_notif_sender_lbl, LV_ALIGN_TOP_LEFT, 8, 2);

    /* Paging Indicator (e.g. "1 / 3") */
    g_notif_page_lbl = lv_label_create(g_notif_card);
    lv_obj_set_style_text_font(g_notif_page_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_notif_page_lbl, lv_color_hex(0xFFD54F), 0);
    lv_label_set_text(g_notif_page_lbl, "");
    lv_obj_align(g_notif_page_lbl, LV_ALIGN_TOP_RIGHT, -2, 2);

    /* Title / Subject Label */
    g_notif_title_lbl = lv_label_create(g_notif_card);
    lv_obj_set_style_text_font(g_notif_title_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_notif_title_lbl, lv_color_white(), 0);
    lv_label_set_long_mode(g_notif_title_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(g_notif_title_lbl, 180);
    lv_label_set_text(g_notif_title_lbl, "");
    lv_obj_align(g_notif_title_lbl, LV_ALIGN_TOP_LEFT, 8, 19);

    /* Body Text Label */
    g_notif_body_lbl = lv_label_create(g_notif_card);
    lv_obj_set_style_text_font(g_notif_body_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_notif_body_lbl, lv_color_hex(0xB8C4DC), 0);
    lv_label_set_long_mode(g_notif_body_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_notif_body_lbl, 180);
    lv_label_set_text(g_notif_body_lbl, "Notifications from Gadgetbridge will appear here.");
    lv_obj_align(g_notif_body_lbl, LV_ALIGN_TOP_LEFT, 8, 39);

    /* Subtle Divider above Action Buttons */
    lv_obj_t *div = lv_obj_create(g_notif_card);
    lv_obj_set_size(div, 184, 1);
    lv_obj_align(div, LV_ALIGN_BOTTOM_MID, 0, -32);
    lv_obj_set_style_bg_color(div, lv_color_hex(0x23314D), 0);
    lv_obj_set_style_border_width(div, 0, 0);
    lv_obj_clear_flag(div, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    /* Navigation Action Buttons Row */
    g_notif_btn_prev = lv_btn_create(g_notif_card);
    lv_obj_set_size(g_notif_btn_prev, 38, 25);
    lv_obj_align(g_notif_btn_prev, LV_ALIGN_BOTTOM_LEFT, 2, -2);
    apply_btn_polish(g_notif_btn_prev);
    lv_obj_set_style_border_color(g_notif_btn_prev, lv_color_hex(0x2D4E7A), 0);
    lv_obj_set_style_border_width(g_notif_btn_prev, 1, 0);
    lv_obj_set_style_radius(g_notif_btn_prev, 12, 0);
    lv_obj_add_event_cb(g_notif_btn_prev, notif_prev_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_prev = lv_label_create(g_notif_btn_prev);
    lv_label_set_text(lbl_prev, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(lbl_prev, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_prev, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(lbl_prev);

    g_notif_btn_dismiss = lv_btn_create(g_notif_card);
    lv_obj_set_size(g_notif_btn_dismiss, 72, 25);
    lv_obj_align(g_notif_btn_dismiss, LV_ALIGN_BOTTOM_MID, 0, -2);
    apply_btn_polish(g_notif_btn_dismiss);
    lv_obj_set_style_bg_color(g_notif_btn_dismiss, lv_color_hex(0x321B24), 0);
    lv_obj_set_style_bg_grad_color(g_notif_btn_dismiss, lv_color_hex(0x211118), 0);
    lv_obj_set_style_border_color(g_notif_btn_dismiss, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(g_notif_btn_dismiss, 1, 0);
    lv_obj_set_style_radius(g_notif_btn_dismiss, 12, 0);
    lv_obj_add_event_cb(g_notif_btn_dismiss, notif_dismiss_item_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_dismiss = lv_label_create(g_notif_btn_dismiss);
    lv_label_set_text(lbl_dismiss, "Dismiss");
    lv_obj_set_style_text_font(lbl_dismiss, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_dismiss, lv_color_hex(0xFF8A80), 0);
    lv_obj_center(lbl_dismiss);

    g_notif_btn_next = lv_btn_create(g_notif_card);
    lv_obj_set_size(g_notif_btn_next, 38, 25);
    lv_obj_align(g_notif_btn_next, LV_ALIGN_BOTTOM_RIGHT, -2, -2);
    apply_btn_polish(g_notif_btn_next);
    lv_obj_set_style_border_color(g_notif_btn_next, lv_color_hex(0x2D4E7A), 0);
    lv_obj_set_style_border_width(g_notif_btn_next, 1, 0);
    lv_obj_set_style_radius(g_notif_btn_next, 12, 0);
    lv_obj_add_event_cb(g_notif_btn_next, notif_next_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_next = lv_label_create(g_notif_btn_next);
    lv_label_set_text(lbl_next, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(lbl_next, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_next, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(lbl_next);

    /* Clickable Return Button positioned safely within circular chord */
    lv_obj_t *back_btn = lv_btn_create(parent);
    lv_obj_set_size(back_btn, 108, 26);
    lv_obj_align(back_btn, LV_ALIGN_BOTTOM_MID, 0, -14);
    apply_btn_polish(back_btn);
    lv_obj_set_style_border_color(back_btn, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(back_btn, 1, 0);
    lv_obj_set_style_radius(back_btn, 13, 0);
    lv_obj_add_event_cb(back_btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(back_lbl, 1, 0);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(back_lbl, LV_SYMBOL_UP " CLOCK");
    lv_obj_center(back_lbl);
}

void ui_refresh_notifications(void) {
    if (!g_notif_sender_lbl || !g_notif_body_lbl) return;

    uint8_t count = ws_notif_count();
    if (g_notif_badge_dot) {
        if (count > 0) {
            lv_obj_clear_flag(g_notif_badge_dot, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(g_notif_badge_dot, LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (count == 0) {
        lv_label_set_text(g_notif_sender_lbl, "ALL CAUGHT UP");
        lv_obj_set_style_text_color(g_notif_sender_lbl, lv_color_hex(0x00E676), 0);
        if (g_notif_stripe) lv_obj_set_style_bg_color(g_notif_stripe, lv_color_hex(0x00E676), 0);
        if (g_notif_page_lbl) lv_label_set_text(g_notif_page_lbl, "");
        if (g_notif_title_lbl) lv_label_set_text(g_notif_title_lbl, "No Active Alerts");
        lv_label_set_text(g_notif_body_lbl, "Notifications from Gadgetbridge will appear here. Swipe left/right to browse.");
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
        lv_color_t accent = notif_accent_for_sender(n.sender);
        lv_label_set_text(g_notif_sender_lbl, n.sender[0] ? n.sender : "Notification");
        lv_obj_set_style_text_color(g_notif_sender_lbl, accent, 0);
        if (g_notif_stripe) lv_obj_set_style_bg_color(g_notif_stripe, accent, 0);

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
        set_pill_active(g_act_toggle_btn, true, 0x26ECFF, 0x00B8D4);
    } else {
        lv_obj_clear_flag(g_act_summary_view, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_act_hourly_view, LV_OBJ_FLAG_HIDDEN);
        if (g_act_toggle_lbl) lv_label_set_text(g_act_toggle_lbl, "Summary");
        set_pill_active(g_act_toggle_btn, false, 0, 0);
        if (g_act_toggle_lbl) lv_obj_set_style_text_color(g_act_toggle_lbl, lv_color_hex(0x00E5FF), 0);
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

static void hourly_chart_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area) return;

    const lv_area_t *clip = draw_ctx->clip_area;
    int16_t ox = (int16_t)(obj->coords.x1 + 3);
    int16_t oy = (int16_t)(obj->coords.y1 + 3);
    lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
    lv_color_t *buf = (lv_color_t *)draw_ctx->buf;
    int16_t bx0 = draw_ctx->buf_area->x1;
    int16_t by0 = draw_ctx->buf_area->y1;

    /* 50% Midline hairline */
    int16_t my = (int16_t)(oy + 27);
    if (my >= clip->y1 && my <= clip->y2) {
        int16_t x1 = (ox > clip->x1) ? ox : clip->x1;
        int16_t x2 = ((ox + 165) < clip->x2) ? (int16_t)(ox + 165) : clip->x2;
        lv_color_t mc = lv_color_hex(0x1D283E);
        lv_color_t *row = buf + (int32_t)(my - by0) * stride;
        for (int16_t x = x1; x <= x2; x++) row[x - bx0] = mc;
    }

    /* 24 Direct-Drawn Vertical Bars (5px wide + 2px gap -> 0 child widgets!) */
    const int max_bar_h = 46;
    lv_color_t c_cur = lv_color_hex(0xFFD54F);
    lv_color_t c_act = lv_color_hex(0x00E5FF);
    lv_color_t c_dim = lv_color_hex(0x282D3E);
    for (int i = 0; i < 24; i++) {
        int h = 3;
        if (g_hourly_max > 0 && g_hourly_data[i] > 0) {
            h = 3 + (g_hourly_data[i] * (max_bar_h - 3)) / g_hourly_max;
            if (h > max_bar_h) h = max_bar_h;
        }
        int16_t bx1 = (int16_t)(ox + i * 7);
        int16_t bx2 = (int16_t)(bx1 + 4);
        int16_t by1 = (int16_t)(oy + (max_bar_h - h) + 5);
        int16_t by2 = (int16_t)(by1 + h - 1);
        if (bx2 < clip->x1 || bx1 > clip->x2 || by2 < clip->y1 || by1 > clip->y2) continue;
        lv_color_t col = (i == g_hourly_cur) ? c_cur : ((g_hourly_data[i] > 0) ? c_act : c_dim);
        int16_t cy1 = (by1 > clip->y1) ? by1 : clip->y1;
        int16_t cy2 = (by2 < clip->y2) ? by2 : clip->y2;
        for (int16_t y = cy1; y <= cy2; y++) {
            /* Subtle 1px rounded/chamfered top cap on bars >= 4px tall */
            int16_t rx1 = (y == by1 && h >= 4) ? (int16_t)(bx1 + 1) : bx1;
            int16_t rx2 = (y == by1 && h >= 4) ? (int16_t)(bx2 - 1) : bx2;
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

    /* View Switcher Pill in Top Chord */
    g_act_toggle_btn = lv_btn_create(parent);
    lv_obj_set_size(g_act_toggle_btn, 130, 24);
    lv_obj_align(g_act_toggle_btn, LV_ALIGN_TOP_MID, 0, 16);
    apply_btn_polish(g_act_toggle_btn);
    lv_obj_set_style_border_color(g_act_toggle_btn, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(g_act_toggle_btn, 1, 0);
    lv_obj_set_style_radius(g_act_toggle_btn, 12, 0);
    lv_obj_add_event_cb(g_act_toggle_btn, act_toggle_cb, LV_EVENT_CLICKED, NULL);

    g_act_toggle_lbl = lv_label_create(g_act_toggle_btn);
    lv_obj_set_style_text_font(g_act_toggle_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_act_toggle_lbl, 1, 0);
    lv_obj_set_style_text_color(g_act_toggle_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(g_act_toggle_lbl, "Summary");
    lv_obj_center(g_act_toggle_lbl);

    /* ---------------------------------------------------- */
    /* VIEW 1: Summary View (Steps, Bar, Dist/Cal, Goal Set) */
    /* ---------------------------------------------------- */
    g_act_summary_view = lv_obj_create(parent);
    lv_obj_set_size(g_act_summary_view, 204, 134);
    lv_obj_align(g_act_summary_view, LV_ALIGN_CENTER, 0, 6);
    lv_obj_add_style(g_act_summary_view, &style_card, 0);
    lv_obj_set_style_pad_all(g_act_summary_view, 6, 0);
    lv_obj_clear_flag(g_act_summary_view, LV_OBJ_FLAG_SCROLLABLE);

    /* Steps Count (Large White) */
    g_act_steps_lbl = lv_label_create(g_act_summary_view);
    lv_obj_set_style_text_font(g_act_steps_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(g_act_steps_lbl, lv_color_white(), 0);
    lv_label_set_text(g_act_steps_lbl, "0");
    lv_obj_align(g_act_steps_lbl, LV_ALIGN_TOP_MID, 0, 0);

    /* Goal % Subtitle */
    g_act_pct_lbl = lv_label_create(g_act_summary_view);
    lv_obj_set_style_text_font(g_act_pct_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_act_pct_lbl, 1, 0);
    lv_obj_set_style_text_color(g_act_pct_lbl, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(g_act_pct_lbl, "0% of Goal");
    lv_obj_align(g_act_pct_lbl, LV_ALIGN_TOP_MID, 0, 32);

    /* Cyan-to-Emerald Gradient Progress Bar */
    g_act_bar = lv_bar_create(g_act_summary_view);
    lv_obj_set_size(g_act_bar, 162, 7);
    lv_obj_align(g_act_bar, LV_ALIGN_TOP_MID, 0, 50);
    lv_bar_set_range(g_act_bar, 0, 10000);
    lv_bar_set_value(g_act_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(g_act_bar, lv_color_hex(0x1E273B), LV_PART_MAIN);
    lv_obj_set_style_bg_color(g_act_bar, lv_color_hex(0x00B0FF), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_color(g_act_bar, lv_color_hex(0x00E676), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_dir(g_act_bar, LV_GRAD_DIR_HOR, LV_PART_INDICATOR);
    lv_obj_set_style_radius(g_act_bar, 3, LV_PART_MAIN);
    lv_obj_set_style_radius(g_act_bar, 3, LV_PART_INDICATOR);

    /* Metrics: Distance & Calories Row */
    g_act_dist_lbl = lv_label_create(g_act_summary_view);
    lv_obj_set_style_text_font(g_act_dist_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_act_dist_lbl, lv_color_hex(0x00E676), 0);
    lv_label_set_text(g_act_dist_lbl, "0.00 km");
    lv_obj_align(g_act_dist_lbl, LV_ALIGN_TOP_LEFT, 14, 64);

    g_act_cal_lbl = lv_label_create(g_act_summary_view);
    lv_obj_set_style_text_font(g_act_cal_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_act_cal_lbl, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(g_act_cal_lbl, "0 kcal");
    lv_obj_align(g_act_cal_lbl, LV_ALIGN_TOP_RIGHT, -14, 64);

    /* Interactive Goal Adjust Controls: [-] Goal [+] */
    lv_obj_t *btn_down = lv_btn_create(g_act_summary_view);
    lv_obj_set_size(btn_down, 32, 24);
    lv_obj_align(btn_down, LV_ALIGN_BOTTOM_LEFT, 10, -4);
    apply_btn_polish(btn_down);
    lv_obj_set_style_border_color(btn_down, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(btn_down, 1, 0);
    lv_obj_set_style_radius(btn_down, 12, 0);
    lv_obj_add_event_cb(btn_down, act_goal_down_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_d = lv_label_create(btn_down);
    lv_label_set_text(lbl_d, LV_SYMBOL_MINUS);
    lv_obj_set_style_text_font(lbl_d, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_d, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(lbl_d);

    g_act_goal_lbl = lv_label_create(g_act_summary_view);
    lv_obj_set_style_text_font(g_act_goal_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_act_goal_lbl, lv_color_white(), 0);
    lv_label_set_text(g_act_goal_lbl, "Goal: 10,000");
    lv_obj_align(g_act_goal_lbl, LV_ALIGN_BOTTOM_MID, 0, -9);

    lv_obj_t *btn_up = lv_btn_create(g_act_summary_view);
    lv_obj_set_size(btn_up, 32, 24);
    lv_obj_align(btn_up, LV_ALIGN_BOTTOM_RIGHT, -10, -4);
    apply_btn_polish(btn_up);
    lv_obj_set_style_border_color(btn_up, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(btn_up, 1, 0);
    lv_obj_set_style_radius(btn_up, 12, 0);
    lv_obj_add_event_cb(btn_up, act_goal_up_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_u = lv_label_create(btn_up);
    lv_label_set_text(lbl_u, LV_SYMBOL_PLUS);
    lv_obj_set_style_text_font(lbl_u, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_u, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(lbl_u);

    /* ---------------------------------------------------- */
    /* VIEW 2: Hourly Bar Graphs (Current Day History)       */
    /* ---------------------------------------------------- */
    g_act_hourly_view = lv_obj_create(parent);
    lv_obj_set_size(g_act_hourly_view, 204, 134);
    lv_obj_align(g_act_hourly_view, LV_ALIGN_CENTER, 0, 6);
    lv_obj_add_style(g_act_hourly_view, &style_card, 0);
    lv_obj_set_style_pad_all(g_act_hourly_view, 4, 0);
    lv_obj_clear_flag(g_act_hourly_view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_act_hourly_view, LV_OBJ_FLAG_HIDDEN); /* Initially hidden */

    g_hourly_stat_lbl = lv_label_create(g_act_hourly_view);
    lv_obj_set_style_text_font(g_hourly_stat_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hourly_stat_lbl, lv_color_hex(0xFFD54F), 0);
    lv_label_set_text(g_hourly_stat_lbl, "Hourly Steps (Today)");
    lv_obj_align(g_hourly_stat_lbl, LV_ALIGN_TOP_MID, 0, 4);

    /* 24-Hour Direct-Drawn Bar Graph Canvas Container (174 x 60 px, zero child bar widgets!) */
    g_hourly_chart = lv_obj_create(g_act_hourly_view);
    lv_obj_set_size(g_hourly_chart, 174, 60);
    lv_obj_align(g_hourly_chart, LV_ALIGN_TOP_MID, 0, 24);
    lv_obj_set_style_bg_color(g_hourly_chart, lv_color_hex(0x0B0F1A), 0);
    lv_obj_set_style_border_color(g_hourly_chart, lv_color_hex(0x23314D), 0);
    lv_obj_set_style_border_width(g_hourly_chart, 1, 0);
    lv_obj_set_style_radius(g_hourly_chart, 6, 0);
    lv_obj_set_style_pad_all(g_hourly_chart, 0, 0);
    lv_obj_clear_flag(g_hourly_chart, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_hourly_chart, hourly_chart_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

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
    lv_obj_set_size(back_btn, 108, 26);
    lv_obj_align(back_btn, LV_ALIGN_BOTTOM_MID, 0, -14);
    apply_btn_polish(back_btn);
    lv_obj_set_style_border_color(back_btn, lv_color_hex(0x00E676), 0);
    lv_obj_set_style_border_width(back_btn, 1, 0);
    lv_obj_set_style_radius(back_btn, 13, 0);
    lv_obj_add_event_cb(back_btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(back_lbl, 1, 0);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(0x00E676), 0);
    lv_label_set_text(back_lbl, LV_SYMBOL_DOWN " CLOCK");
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
        if (steps >= 1000U) {
            snprintf(buf, sizeof(buf), "%u,%03u", steps / 1000U, steps % 1000U);
        } else {
            snprintf(buf, sizeof(buf), "%u", steps);
        }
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

    /* Update Hourly View (direct-drawn bar chart: zero child widget resize/restyle!) */
    ws_get_hourly_steps(g_hourly_data);
    uint16_t max_hourly = 100;
    for (int i = 0; i < 24; i++) {
        if (g_hourly_data[i] > max_hourly) {
            max_hourly = g_hourly_data[i];
        }
    }
    g_hourly_max = max_hourly;
    g_hourly_cur = s.current_hour;

    if (g_hourly_stat_lbl) {
        char buf[40];
        snprintf(buf, sizeof(buf), "Now (%02dh): %u | Peak: %u",
                 g_hourly_cur, g_hourly_data[g_hourly_cur % 24], max_hourly);
        lv_label_set_text(g_hourly_stat_lbl, buf);
    }
    if (g_hourly_chart && !lv_obj_has_flag(g_act_hourly_view, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_invalidate(g_hourly_chart);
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
    wf_refresh_format();
    ui_refresh_settings();
}

static void settings_wrist_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    bool en = ws_get_wrist_wake_en();
    ws_set_wrist_wake_en(!en);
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
    lv_obj_t *ov = lv_obj_create(lv_layer_top());
    lv_obj_set_size(ov, 210, 110);
    lv_obj_align(ov, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(ov, lv_color_hex(0x181018), 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ov, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(ov, 2, 0);
    lv_obj_set_style_radius(ov, 14, 0);
    lv_obj_clear_flag(ov, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *l1 = lv_label_create(ov);
    lv_obj_set_style_text_font(l1, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(l1, lv_color_hex(0xFF5252), 0);
    lv_label_set_text(l1, "UF2 BOOTLOADER");
    lv_obj_align(l1, LV_ALIGN_TOP_MID, 0, 18);

    lv_obj_t *l2 = lv_label_create(ov);
    lv_obj_set_style_text_font(l2, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(l2, lv_color_hex(0xCCCCCC), 0);
    lv_label_set_text(l2, "Entering XIAO-BOOT...");
    lv_obj_align(l2, LV_ALIGN_BOTTOM_MID, 0, -18);

    slot_mode_enter_dfu();
}

static void build_settings_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);
    add_drawer_rim(parent, 2);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(title, 2, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x00FF88), 0);
    lv_label_set_text(title, "SETTINGS");
    lv_obj_align(title, LV_ALIGN_TOP_MID, -26, 17);

    /* Hold-to-DFU pill button (avoids wearing out the tiny XIAO hardware reset button) */
    lv_obj_t *dfu_btn = lv_btn_create(parent);
    lv_obj_set_size(dfu_btn, 48, 20);
    lv_obj_align(dfu_btn, LV_ALIGN_TOP_MID, 46, 14);
    apply_btn_polish(dfu_btn);
    lv_obj_set_style_bg_color(dfu_btn, lv_color_hex(0x321820), 0);
    lv_obj_set_style_bg_grad_color(dfu_btn, lv_color_hex(0x211015), 0);
    lv_obj_set_style_border_color(dfu_btn, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(dfu_btn, 1, 0);
    lv_obj_set_style_radius(dfu_btn, 10, 0);
    lv_obj_set_style_pad_all(dfu_btn, 0, 0);
    lv_obj_add_event_cb(dfu_btn, settings_dfu_click_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(dfu_btn, settings_dfu_hold_cb, LV_EVENT_LONG_PRESSED, NULL);

    lv_obj_t *dfu_lbl = lv_label_create(dfu_btn);
    lv_obj_set_style_text_font(dfu_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(dfu_lbl, lv_color_hex(0xFF8A80), 0);
    lv_label_set_text(dfu_lbl, "DFU");
    lv_obj_center(dfu_lbl);

    /* Gradient Depth Settings Card */
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 206, 136);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, 5);
    lv_obj_add_style(card, &style_card, 0);
    lv_obj_set_style_pad_all(card, 4, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    /* --- Row 1: Timeout Control --- */
    lv_obj_t *lbl_to = lv_label_create(card);
    lv_obj_set_style_text_font(lbl_to, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(lbl_to, 1, 0);
    lv_obj_set_style_text_color(lbl_to, lv_color_hex(0x8892B0), 0);
    lv_label_set_text(lbl_to, "TIMEOUT");
    lv_obj_align(lbl_to, LV_ALIGN_TOP_LEFT, 4, 2);

    static const char *const to_labels[4] = {"15s", "30s", "60s", "Never"};
    for (int i = 0; i < 4; i++) {
        g_btn_timeout[i] = lv_btn_create(card);
        lv_obj_set_size(g_btn_timeout[i], 44, 20);
        lv_obj_set_pos(g_btn_timeout[i], 3 + i * 48, 16);
        apply_btn_polish(g_btn_timeout[i]);
        lv_obj_set_style_border_width(g_btn_timeout[i], 0, 0);
        lv_obj_set_style_radius(g_btn_timeout[i], 6, 0);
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
    lv_obj_set_style_text_letter_space(lbl_br, 1, 0);
    lv_obj_set_style_text_color(lbl_br, lv_color_hex(0x8892B0), 0);
    lv_label_set_text(lbl_br, "BRIGHTNESS");
    lv_obj_align(lbl_br, LV_ALIGN_TOP_LEFT, 4, 38);

    static const char *const br_labels[4] = {"25%", "50%", "75%", "100%"};
    for (int i = 0; i < 4; i++) {
        g_btn_bright[i] = lv_btn_create(card);
        lv_obj_set_size(g_btn_bright[i], 44, 20);
        lv_obj_set_pos(g_btn_bright[i], 3 + i * 48, 52);
        apply_btn_polish(g_btn_bright[i]);
        lv_obj_set_style_border_width(g_btn_bright[i], 0, 0);
        lv_obj_set_style_radius(g_btn_bright[i], 6, 0);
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
    lv_obj_set_pos(btn_fmt, 3, 76);
    apply_btn_polish(btn_fmt);
    lv_obj_set_style_border_color(btn_fmt, lv_color_hex(0x2C3D5E), 0);
    lv_obj_set_style_border_width(btn_fmt, 1, 0);
    lv_obj_set_style_radius(btn_fmt, 6, 0);
    lv_obj_add_event_cb(btn_fmt, settings_format_cb, LV_EVENT_CLICKED, NULL);

    g_lbl_format = lv_label_create(btn_fmt);
    lv_label_set_text(g_lbl_format, "Clock: 12H");
    lv_obj_set_style_text_font(g_lbl_format, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_lbl_format, lv_color_hex(0x00FF88), 0);
    lv_obj_center(g_lbl_format);

    lv_obj_t *btn_wri = lv_btn_create(card);
    lv_obj_set_size(btn_wri, 94, 22);
    lv_obj_set_pos(btn_wri, 99, 76);
    apply_btn_polish(btn_wri);
    lv_obj_set_style_border_color(btn_wri, lv_color_hex(0x2C3D5E), 0);
    lv_obj_set_style_border_width(btn_wri, 1, 0);
    lv_obj_set_style_radius(btn_wri, 6, 0);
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
    lv_obj_set_size(back_btn, 108, 26);
    lv_obj_align(back_btn, LV_ALIGN_BOTTOM_MID, 0, -14);
    apply_btn_polish(back_btn);
    lv_obj_set_style_border_color(back_btn, lv_color_hex(0x00FF88), 0);
    lv_obj_set_style_border_width(back_btn, 1, 0);
    lv_obj_set_style_radius(back_btn, 13, 0);
    lv_obj_add_event_cb(back_btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(back_lbl, 1, 0);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(0x00FF88), 0);
    lv_label_set_text(back_lbl, "CLOCK " LV_SYMBOL_RIGHT);
    lv_obj_center(back_lbl);
}

void ui_refresh_settings(void) {
    uint32_t cur_timeout = ws_get_sleep_timeout_sec();
    for (int i = 0; i < 4; i++) {
        set_pill_active(g_btn_timeout[i], cur_timeout == timeout_vals[i], 0x26ECFF, 0x00B8D4);
    }

    uint8_t cur_bright = ws_get_brightness_pct();
    for (int i = 0; i < 4; i++) {
        set_pill_active(g_btn_bright[i], cur_bright == bright_vals[i], 0x33FF9E, 0x00C86B);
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
/* RIGHT DRAWER: Quick Controls, Watch Face Switcher & Slot Mode (SD vs uSonicSD) */
/* ============================================================================== */
static void face_select_cb(lv_event_t *e) {
    uintptr_t face_id = (uintptr_t)lv_event_get_user_data(e);
    if (face_id < WF_COUNT) {
        usonic_play_pattern(USONIC_PAT_CLICK);
        wf_set_face((uint8_t)face_id);
        ui_navigate_to(tile_center);
    }
}

static void ui_refresh_face_buttons(uint8_t active_face) {
    for (uint8_t i = 0; i < WF_COUNT; i++) {
        set_pill_active(g_btn_faces[i], i == active_face, 0xFFC940, 0xE69500);
    }
}

static void ui_refresh_slot_status(void) {
    slot_mode_t mode = slot_mode_get_active();

    set_pill_active(g_btn_slot_sd, mode == SLOT_MODE_SD_CARD, 0x26ECFF, 0x00B8D4);
    set_pill_active(g_btn_slot_usonic, mode == SLOT_MODE_USONIC_SD, 0x33FF9E, 0x00C86B);

    if (g_lbl_slot_status && mode == SLOT_MODE_SD_CARD) {
        uint32_t mb = 0;
        char buf[32];
        if (slot_mode_is_sd_ready(&mb)) {
            if (mb >= 1024) {
                snprintf(buf, sizeof(buf), "SD: %u.%u GB", mb / 1024U, ((mb % 1024U) * 10U) / 1024U);
            } else {
                snprintf(buf, sizeof(buf), "SD: %u MB", mb);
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
    lv_obj_t *ov = lv_obj_create(lv_layer_top());
    lv_obj_set_size(ov, 210, 110);
    lv_obj_align(ov, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(ov, lv_color_hex(0x101420), 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ov,
        target_mode == SLOT_MODE_USONIC_SD ? lv_color_hex(0x00FF88) : lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(ov, 2, 0);
    lv_obj_set_style_radius(ov, 14, 0);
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

static void sd_remount_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    (void)slot_mode_retry_sd();
    ui_refresh_slot_status();
}

static void build_controls_tile(lv_obj_t *parent) {
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);
    add_drawer_rim(parent, 3);

    lv_obj_t *title = lv_label_create(parent);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(title, 2, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(title, "CONTROLS");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 17);

    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 206, 136);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, 5);
    lv_obj_add_style(card, &style_card, 0);
    lv_obj_set_style_pad_all(card, 6, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    /* Row 1: Watch Face Selector */
    lv_obj_t *wf_lbl = lv_label_create(card);
    lv_obj_set_style_text_font(wf_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(wf_lbl, 1, 0);
    lv_obj_set_style_text_color(wf_lbl, lv_color_hex(0x8892B0), 0);
    lv_label_set_text(wf_lbl, "WATCH FACE");
    lv_obj_align(wf_lbl, LV_ALIGN_TOP_LEFT, 2, 0);

    for (uint8_t i = 0; i < WF_COUNT; i++) {
        g_btn_faces[i] = lv_btn_create(card);
        lv_obj_set_size(g_btn_faces[i], 60, 24);
        lv_obj_set_pos(g_btn_faces[i], 2 + i * 64, 16);
        apply_btn_polish(g_btn_faces[i]);
        lv_obj_set_style_border_width(g_btn_faces[i], 0, 0);
        lv_obj_set_style_radius(g_btn_faces[i], 6, 0);
        lv_obj_set_style_pad_all(g_btn_faces[i], 0, 0);
        lv_obj_add_event_cb(g_btn_faces[i], face_select_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *l = lv_label_create(g_btn_faces[i]);
        lv_label_set_text(l, wf_get_face_name(i));
        lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(l, lv_color_white(), 0);
        lv_obj_center(l);
    }

    /* Row 2: MicroSD Slot Mode Switcher (SD + USB MSC vs uSonicSD) */
    lv_obj_t *slot_lbl = lv_label_create(card);
    lv_obj_set_style_text_font(slot_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(slot_lbl, 1, 0);
    lv_obj_set_style_text_color(slot_lbl, lv_color_hex(0x8892B0), 0);
    lv_label_set_text(slot_lbl, "SLOT MODE");
    lv_obj_align(slot_lbl, LV_ALIGN_TOP_LEFT, 2, 44);

    g_btn_slot_sd = lv_btn_create(card);
    lv_obj_set_size(g_btn_slot_sd, 92, 24);
    lv_obj_set_pos(g_btn_slot_sd, 2, 60);
    apply_btn_polish(g_btn_slot_sd);
    lv_obj_set_style_border_width(g_btn_slot_sd, 0, 0);
    lv_obj_set_style_radius(g_btn_slot_sd, 6, 0);
    lv_obj_set_style_pad_all(g_btn_slot_sd, 0, 0);
    lv_obj_add_event_cb(g_btn_slot_sd, slot_mode_select_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)SLOT_MODE_SD_CARD);
    lv_obj_t *l_sd = lv_label_create(g_btn_slot_sd);
    lv_label_set_text(l_sd, LV_SYMBOL_SD_CARD " SD+USB");
    lv_obj_set_style_text_font(l_sd, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(l_sd, lv_color_white(), 0);
    lv_obj_center(l_sd);

    g_btn_slot_usonic = lv_btn_create(card);
    lv_obj_set_size(g_btn_slot_usonic, 94, 24);
    lv_obj_set_pos(g_btn_slot_usonic, 98, 60);
    apply_btn_polish(g_btn_slot_usonic);
    lv_obj_set_style_border_width(g_btn_slot_usonic, 0, 0);
    lv_obj_set_style_radius(g_btn_slot_usonic, 6, 0);
    lv_obj_set_style_pad_all(g_btn_slot_usonic, 0, 0);
    lv_obj_add_event_cb(g_btn_slot_usonic, slot_mode_select_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)SLOT_MODE_USONIC_SD);
    lv_obj_t *l_us = lv_label_create(g_btn_slot_usonic);
    lv_label_set_text(l_us, LV_SYMBOL_VOLUME_MAX " uSonic");
    lv_obj_set_style_text_font(l_us, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(l_us, lv_color_white(), 0);
    lv_obj_center(l_us);

    /* Row 3: Mode-Specific Hardware Action / Live Status */
    if (slot_mode_get_active() == SLOT_MODE_USONIC_SD) {
        lv_obj_t *btn_test = lv_btn_create(card);
        lv_obj_set_size(btn_test, 190, 26);
        lv_obj_set_pos(btn_test, 2, 92);
        apply_btn_polish(btn_test);
        lv_obj_set_style_bg_color(btn_test, lv_color_hex(0x1B3A2F), 0);
        lv_obj_set_style_bg_grad_color(btn_test, lv_color_hex(0x11251E), 0);
        lv_obj_set_style_border_color(btn_test, lv_color_hex(0x00FF88), 0);
        lv_obj_set_style_border_width(btn_test, 1, 0);
        lv_obj_set_style_radius(btn_test, 7, 0);
        lv_obj_set_style_pad_all(btn_test, 0, 0);
        lv_obj_add_event_cb(btn_test, usonic_test_cb, LV_EVENT_CLICKED, NULL);

        lv_obj_t *l_tst = lv_label_create(btn_test);
        lv_label_set_text(l_tst, LV_SYMBOL_AUDIO " Test Buzz + Chime");
        lv_obj_set_style_text_font(l_tst, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(l_tst, lv_color_hex(0x00FF88), 0);
        lv_obj_center(l_tst);
    } else {
        g_lbl_slot_status = lv_label_create(card);
        lv_obj_set_style_text_font(g_lbl_slot_status, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(g_lbl_slot_status, lv_color_hex(0x00FF88), 0);
        lv_label_set_text(g_lbl_slot_status, "SD: Checking...");
        lv_obj_set_pos(g_lbl_slot_status, 4, 97);

        lv_obj_t *btn_mnt = lv_btn_create(card);
        lv_obj_set_size(btn_mnt, 62, 24);
        lv_obj_set_pos(btn_mnt, 130, 92);
        apply_btn_polish(btn_mnt);
        lv_obj_set_style_border_color(btn_mnt, lv_color_hex(0x00E5FF), 0);
        lv_obj_set_style_border_width(btn_mnt, 1, 0);
        lv_obj_set_style_radius(btn_mnt, 6, 0);
        lv_obj_set_style_pad_all(btn_mnt, 0, 0);
        lv_obj_add_event_cb(btn_mnt, sd_remount_cb, LV_EVENT_CLICKED, NULL);

        lv_obj_t *l_m = lv_label_create(btn_mnt);
        lv_label_set_text(l_m, LV_SYMBOL_REFRESH " SD");
        lv_obj_set_style_text_font(l_m, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(l_m, lv_color_hex(0x00E5FF), 0);
        lv_obj_center(l_m);
    }

    ui_refresh_face_buttons(wf_get_face());
    ui_refresh_slot_status();

    /* Clickable return button in bottom chord */
    lv_obj_t *back_btn = lv_btn_create(parent);
    lv_obj_set_size(back_btn, 108, 26);
    lv_obj_align(back_btn, LV_ALIGN_BOTTOM_MID, 0, -14);
    apply_btn_polish(back_btn);
    lv_obj_set_style_border_color(back_btn, lv_color_hex(0xFFB300), 0);
    lv_obj_set_style_border_width(back_btn, 1, 0);
    lv_obj_set_style_radius(back_btn, 13, 0);
    lv_obj_add_event_cb(back_btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *back_lbl = lv_label_create(back_btn);
    lv_obj_set_style_text_font(back_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(back_lbl, 1, 0);
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(0xFFB300), 0);
    lv_label_set_text(back_lbl, LV_SYMBOL_LEFT " CLOCK");
    lv_obj_center(back_lbl);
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
        /* Refresh activity hourly bars on minute roll */
        ui_refresh_activity();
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

    lv_color_t accent = notif_accent_for_sender(sender);

    notif_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(notif_modal, 210, 140);
    lv_obj_align(notif_modal, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_style(notif_modal, &style_card, 0);
    lv_obj_set_style_border_color(notif_modal, accent, 0);
    lv_obj_set_style_border_width(notif_modal, 2, 0);
    lv_obj_set_style_radius(notif_modal, 14, 0);
    lv_obj_set_style_pad_all(notif_modal, 8, 0);
    lv_obj_clear_flag(notif_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(notif_modal, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(notif_modal, notif_dismiss_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *m_stripe = lv_obj_create(notif_modal);
    lv_obj_set_size(m_stripe, 3, 94);
    lv_obj_align(m_stripe, LV_ALIGN_TOP_LEFT, 0, 2);
    lv_obj_set_style_bg_color(m_stripe, accent, 0);
    lv_obj_set_style_border_width(m_stripe, 0, 0);
    lv_obj_set_style_radius(m_stripe, 2, 0);
    lv_obj_clear_flag(m_stripe, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *lbl_from = lv_label_create(notif_modal);
    lv_obj_set_style_text_color(lbl_from, accent, 0);
    lv_obj_set_style_text_font(lbl_from, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(lbl_from, 1, 0);
    lv_label_set_text(lbl_from, sender ? sender : "Notification");
    lv_obj_align(lbl_from, LV_ALIGN_TOP_LEFT, 8, 2);

    lv_obj_t *lbl_subj = lv_label_create(notif_modal);
    lv_obj_set_style_text_color(lbl_subj, lv_color_white(), 0);
    lv_obj_set_style_text_font(lbl_subj, &lv_font_montserrat_14, 0);
    lv_label_set_long_mode(lbl_subj, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl_subj, 178);
    lv_label_set_text(lbl_subj, title ? title : "");
    lv_obj_align(lbl_subj, LV_ALIGN_TOP_LEFT, 8, 20);

    lv_obj_t *lbl_msg = lv_label_create(notif_modal);
    lv_obj_set_style_text_color(lbl_msg, lv_color_hex(0xB8C4DC), 0);
    lv_obj_set_style_text_font(lbl_msg, &lv_font_montserrat_12, 0);
    lv_label_set_long_mode(lbl_msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_msg, 178);
    lv_label_set_text(lbl_msg, body ? body : "");
    lv_obj_align(lbl_msg, LV_ALIGN_TOP_LEFT, 8, 42);

    lv_obj_t *lbl_tap = lv_label_create(notif_modal);
    lv_obj_set_style_text_color(lbl_tap, lv_color_hex(0x7888A6), 0);
    lv_obj_set_style_text_font(lbl_tap, &lv_font_montserrat_12, 0);
    lv_label_set_text(lbl_tap, "Tap to dismiss");
    lv_obj_align(lbl_tap, LV_ALIGN_BOTTOM_MID, 0, -2);
}

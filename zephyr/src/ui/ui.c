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
#include "periph/power_track.h"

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

/* --- Activity Tile Widgets (Round Concentric Ring + Floating Equatorial Bars) --- */
static lv_obj_t *g_act_summary_view = NULL;
static lv_obj_t *g_act_hourly_view = NULL;
static lv_obj_t *g_act_seg_today = NULL;
static lv_obj_t *g_act_seg_24h = NULL;
static bool g_act_show_hourly = false;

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

/* --- Settings & Power Tracker Tile Widgets --- */
static lv_obj_t *g_set_cfg_view = NULL;
static lv_obj_t *g_set_pwr_view = NULL;
static lv_obj_t *g_set_seg_cfg = NULL;
static lv_obj_t *g_set_seg_pwr = NULL;
static bool g_set_show_power = false;

static lv_obj_t *g_btn_timeout[4] = {NULL};
static lv_obj_t *g_btn_bright[4] = {NULL};
static lv_obj_t *g_btn_wrist = NULL;
static lv_obj_t *g_lbl_format = NULL;
static lv_obj_t *g_lbl_wrist = NULL;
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

/* --- Quick Controls Widgets --- */
static lv_obj_t *g_btn_faces[WF_COUNT] = {NULL};
static lv_obj_t *g_btn_slot_sd = NULL;
static lv_obj_t *g_btn_slot_usonic = NULL;
static lv_obj_t *g_lbl_slot_status = NULL;
static lv_obj_t *g_settings_ble_lbl = NULL;
static lv_obj_t *g_settings_bat_lbl = NULL;

/* Notification Popup Modal (Single Translucent Full-Circle Overlay) */
static lv_obj_t *notif_modal = NULL;

/* Forward declarations */
static void notif_page_prev(void);
static void notif_page_next(void);
static void act_toggle_view(void);
static void ui_refresh_face_buttons(uint8_t active_face);
static void ui_refresh_slot_status(void);
static void ui_refresh_power(void);
static void return_to_clock_cb(lv_event_t *e);

/* Subtle 22x22 circular return chevron tucked cleanly into the bottom chord */
static void add_return_chevron(lv_obj_t *parent, uint32_t accent_hex, const char *symbol) {
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 22, 22);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -7);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x131D30), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_60, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_style(btn, &style_btn_pressed, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn, return_to_clock_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_12, 0);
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
        ui_refresh_slot_status();
    } else if (target == tile_left) {
        ui_refresh_settings();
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
        } else if (neighbor == tile_left) {
            ui_refresh_settings();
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
    lv_obj_set_width(g_notif_sender_lbl, 82);
    lv_label_set_text(g_notif_sender_lbl, "CAUGHT UP");
    lv_obj_align(g_notif_sender_lbl, LV_ALIGN_LEFT_MID, 19, 0);

    g_notif_page_lbl = lv_label_create(g_notif_badge_pill);
    lv_obj_set_style_text_font(g_notif_page_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_notif_page_lbl, lv_color_hex(0x8D9BB8), 0);
    lv_label_set_text(g_notif_page_lbl, "");
    lv_obj_align(g_notif_page_lbl, LV_ALIGN_RIGHT_MID, -8, 0);

    /* Full-Bleed Equator Typography (Frameless, Wider Than Old Box!) */
    g_notif_title_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_notif_title_lbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(g_notif_title_lbl, lv_color_white(), 0);
    lv_obj_set_style_text_align(g_notif_title_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(g_notif_title_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(g_notif_title_lbl, 196);
    lv_label_set_text(g_notif_title_lbl, "No Active Alerts");
    lv_obj_align(g_notif_title_lbl, LV_ALIGN_TOP_MID, 0, 66);

    g_notif_body_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_notif_body_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_notif_body_lbl, lv_color_hex(0xC7D2E8), 0);
    lv_obj_set_style_text_align(g_notif_body_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(g_notif_body_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_size(g_notif_body_lbl, 198, 54);
    lv_label_set_text(g_notif_body_lbl, "Notifications from Gadgetbridge appear here.");
    lv_obj_align(g_notif_body_lbl, LV_ALIGN_TOP_MID, 0, 92);

    /* Curved Lower 3-Button Action Arc (Side Circles 6px Higher Than Center Capsule!) */
    g_notif_btn_prev = lv_btn_create(parent);
    lv_obj_set_size(g_notif_btn_prev, 34, 34);
    lv_obj_set_pos(g_notif_btn_prev, 33, 157);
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
    lv_obj_set_size(g_notif_btn_dismiss, 84, 30);
    lv_obj_set_pos(g_notif_btn_dismiss, 78, 169);
    apply_btn_polish(g_notif_btn_dismiss);
    lv_obj_set_style_bg_color(g_notif_btn_dismiss, lv_color_hex(0x321822), 0);
    lv_obj_set_style_bg_grad_color(g_notif_btn_dismiss, lv_color_hex(0x211017), 0);
    lv_obj_set_style_border_color(g_notif_btn_dismiss, lv_color_hex(0xFF5252), 0);
    lv_obj_set_style_border_width(g_notif_btn_dismiss, 1, 0);
    lv_obj_set_style_radius(g_notif_btn_dismiss, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_event_cb(g_notif_btn_dismiss, notif_dismiss_item_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_dismiss = lv_label_create(g_notif_btn_dismiss);
    lv_label_set_text(lbl_dismiss, "Dismiss");
    lv_obj_set_style_text_font(lbl_dismiss, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_dismiss, lv_color_hex(0xFF8A80), 0);
    lv_obj_center(lbl_dismiss);

    g_notif_btn_next = lv_btn_create(parent);
    lv_obj_set_size(g_notif_btn_next, 34, 34);
    lv_obj_set_pos(g_notif_btn_next, 173, 157);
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

    add_return_chevron(parent, 0x00E5FF, LV_SYMBOL_UP);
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
        lv_label_set_text(g_notif_body_lbl, "Notifications from Gadgetbridge will appear here.");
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
/* BOTTOM DRAWER: Round Concentric Activity Ring & Floating 24h Equatorial Bars   */
/* ============================================================================== */
static void act_set_view(bool hourly) {
    g_act_show_hourly = hourly;
    if (g_act_show_hourly) {
        lv_obj_add_flag(g_act_summary_view, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(g_act_hourly_view, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(g_act_summary_view, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_act_hourly_view, LV_OBJ_FLAG_HIDDEN);
    }
    set_seg_active(g_act_seg_today, !g_act_show_hourly, 0x26ECFF, 0x00B8D4);
    set_seg_active(g_act_seg_24h, g_act_show_hourly, 0x26ECFF, 0x00B8D4);
    ui_refresh_activity();
}

static void act_toggle_view(void) {
    act_set_view(!g_act_show_hourly);
}

static void act_seg_today_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    act_set_view(false);
}

static void act_seg_24h_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    act_set_view(true);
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

    /* Top Segmented Capsule Switcher: [ TODAY | 24H ] (always on top of both views) */
    lv_obj_t *act_trough = lv_obj_create(parent);
    lv_obj_set_size(act_trough, 102, 24);
    lv_obj_align(act_trough, LV_ALIGN_TOP_MID, 0, 28);
    lv_obj_add_style(act_trough, &style_trough, 0);
    lv_obj_clear_flag(act_trough, LV_OBJ_FLAG_SCROLLABLE);

    g_act_seg_today = lv_btn_create(act_trough);
    lv_obj_set_size(g_act_seg_today, 48, 18);
    lv_obj_set_pos(g_act_seg_today, 2, 2);
    lv_obj_set_style_radius(g_act_seg_today, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_act_seg_today, 0, 0);
    lv_obj_set_style_shadow_width(g_act_seg_today, 0, 0);
    lv_obj_set_style_pad_all(g_act_seg_today, 0, 0);
    lv_obj_add_event_cb(g_act_seg_today, act_seg_today_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l_td = lv_label_create(g_act_seg_today);
    lv_obj_set_style_text_font(l_td, &lv_font_montserrat_12, 0);
    lv_label_set_text(l_td, "Today");
    lv_obj_center(l_td);

    g_act_seg_24h = lv_btn_create(act_trough);
    lv_obj_set_size(g_act_seg_24h, 48, 18);
    lv_obj_set_pos(g_act_seg_24h, 50, 2);
    lv_obj_set_style_radius(g_act_seg_24h, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_act_seg_24h, 0, 0);
    lv_obj_set_style_shadow_width(g_act_seg_24h, 0, 0);
    lv_obj_set_style_pad_all(g_act_seg_24h, 0, 0);
    lv_obj_add_event_cb(g_act_seg_24h, act_seg_24h_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l_24 = lv_label_create(g_act_seg_24h);
    lv_obj_set_style_text_font(l_24, &lv_font_montserrat_12, 0);
    lv_label_set_text(l_24, "24H");
    lv_obj_center(l_24);

    set_seg_active(g_act_seg_today, true, 0x26ECFF, 0x00B8D4);
    set_seg_active(g_act_seg_24h, false, 0, 0);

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

static void set_seg_cfg_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    set_left_subview(false);
}

static void set_seg_pwr_cb(lv_event_t *e) {
    ARG_UNUSED(e);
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

    /* --- Row 1: Sleep Timeout Capsule Trough (width 196px at upper-mid chord) --- */
    lv_obj_t *lbl_to = lv_label_create(g_set_cfg_view);
    lv_obj_set_style_text_font(lbl_to, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(lbl_to, 1, 0);
    lv_obj_set_style_text_color(lbl_to, lv_color_hex(0x7D8DA9), 0);
    lv_label_set_text(lbl_to, "SLEEP TIMEOUT");
    lv_obj_align(lbl_to, LV_ALIGN_TOP_MID, 0, 52);

    lv_obj_t *to_trough = lv_obj_create(g_set_cfg_view);
    lv_obj_set_size(to_trough, 196, 28);
    lv_obj_align(to_trough, LV_ALIGN_TOP_MID, 0, 66);
    lv_obj_add_style(to_trough, &style_trough, 0);
    lv_obj_clear_flag(to_trough, LV_OBJ_FLAG_SCROLLABLE);

    static const char *const to_labels[4] = {"15s", "30s", "60s", "Off"};
    for (int i = 0; i < 4; i++) {
        g_btn_timeout[i] = lv_btn_create(to_trough);
        lv_obj_set_size(g_btn_timeout[i], 46, 22);
        lv_obj_set_pos(g_btn_timeout[i], 3 + i * 47, 2);
        lv_obj_set_style_border_width(g_btn_timeout[i], 0, 0);
        lv_obj_set_style_shadow_width(g_btn_timeout[i], 0, 0);
        lv_obj_set_style_radius(g_btn_timeout[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(g_btn_timeout[i], 0, 0);
        lv_obj_add_event_cb(g_btn_timeout[i], settings_timeout_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *l = lv_label_create(g_btn_timeout[i]);
        lv_label_set_text(l, to_labels[i]);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
        lv_obj_center(l);
    }

    /* --- Row 2: Brightness Capsule Trough (width 208px right at widest equator!) --- */
    lv_obj_t *lbl_br = lv_label_create(g_set_cfg_view);
    lv_obj_set_style_text_font(lbl_br, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(lbl_br, 1, 0);
    lv_obj_set_style_text_color(lbl_br, lv_color_hex(0x7D8DA9), 0);
    lv_label_set_text(lbl_br, "BRIGHTNESS");
    lv_obj_align(lbl_br, LV_ALIGN_TOP_MID, 0, 99);

    lv_obj_t *br_trough = lv_obj_create(g_set_cfg_view);
    lv_obj_set_size(br_trough, 208, 28);
    lv_obj_align(br_trough, LV_ALIGN_TOP_MID, 0, 113);
    lv_obj_add_style(br_trough, &style_trough, 0);
    lv_obj_clear_flag(br_trough, LV_OBJ_FLAG_SCROLLABLE);

    static const char *const br_labels[4] = {"25%", "50%", "75%", "100%"};
    for (int i = 0; i < 4; i++) {
        g_btn_bright[i] = lv_btn_create(br_trough);
        lv_obj_set_size(g_btn_bright[i], 49, 22);
        lv_obj_set_pos(g_btn_bright[i], 3 + i * 50, 2);
        lv_obj_set_style_border_width(g_btn_bright[i], 0, 0);
        lv_obj_set_style_shadow_width(g_btn_bright[i], 0, 0);
        lv_obj_set_style_radius(g_btn_bright[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(g_btn_bright[i], 0, 0);
        lv_obj_add_event_cb(g_btn_bright[i], settings_bright_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *l = lv_label_create(g_btn_bright[i]);
        lv_label_set_text(l, br_labels[i]);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
        lv_obj_center(l);
    }

    /* --- Row 3: Tapered Lower Chord Capsule Toggles (total width 176px) --- */
    lv_obj_t *btn_fmt = lv_btn_create(g_set_cfg_view);
    lv_obj_set_size(btn_fmt, 84, 26);
    lv_obj_set_pos(btn_fmt, 32, 149);
    apply_btn_polish(btn_fmt);
    lv_obj_set_style_border_color(btn_fmt, lv_color_hex(0x2C446B), 0);
    lv_obj_set_style_border_width(btn_fmt, 1, 0);
    lv_obj_set_style_radius(btn_fmt, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(btn_fmt, 0, 0);
    lv_obj_add_event_cb(btn_fmt, settings_format_cb, LV_EVENT_CLICKED, NULL);

    g_lbl_format = lv_label_create(btn_fmt);
    lv_label_set_text(g_lbl_format, "12H Clock");
    lv_obj_set_style_text_font(g_lbl_format, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_lbl_format, lv_color_hex(0x00E5FF), 0);
    lv_obj_center(g_lbl_format);

    g_btn_wrist = lv_btn_create(g_set_cfg_view);
    lv_obj_set_size(g_btn_wrist, 84, 26);
    lv_obj_set_pos(g_btn_wrist, 124, 149);
    apply_btn_polish(g_btn_wrist);
    lv_obj_set_style_border_color(g_btn_wrist, lv_color_hex(0x00E676), 0);
    lv_obj_set_style_border_width(g_btn_wrist, 1, 0);
    lv_obj_set_style_radius(g_btn_wrist, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_btn_wrist, 0, 0);
    lv_obj_add_event_cb(g_btn_wrist, settings_wrist_cb, LV_EVENT_CLICKED, NULL);

    g_lbl_wrist = lv_label_create(g_btn_wrist);
    lv_label_set_text(g_lbl_wrist, "Wake ON");
    lv_obj_set_style_text_font(g_lbl_wrist, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_lbl_wrist, lv_color_hex(0x33FF9E), 0);
    lv_obj_center(g_lbl_wrist);

    /* --- Row 4: Telemetry + Hold-to-DFU Capsule --- */
    g_lbl_settings_info = lv_label_create(g_set_cfg_view);
    lv_obj_set_style_text_font(g_lbl_settings_info, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_lbl_settings_info, lv_color_hex(0xFFD54F), 0);
    lv_label_set_text(g_lbl_settings_info, "--V | --%");
    lv_obj_set_pos(g_lbl_settings_info, 48, 185);

    lv_obj_t *dfu_btn = lv_btn_create(g_set_cfg_view);
    lv_obj_set_size(dfu_btn, 44, 20);
    lv_obj_set_pos(dfu_btn, 148, 182);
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

    /* Shared Top Segmented Capsule Switcher: [ Config | Power ] */
    lv_obj_t *set_trough = lv_obj_create(parent);
    lv_obj_set_size(set_trough, 110, 22);
    lv_obj_align(set_trough, LV_ALIGN_TOP_MID, 0, 26);
    lv_obj_add_style(set_trough, &style_trough, 0);
    lv_obj_clear_flag(set_trough, LV_OBJ_FLAG_SCROLLABLE);

    g_set_seg_cfg = lv_btn_create(set_trough);
    lv_obj_set_size(g_set_seg_cfg, 52, 16);
    lv_obj_set_pos(g_set_seg_cfg, 2, 2);
    lv_obj_set_style_radius(g_set_seg_cfg, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_set_seg_cfg, 0, 0);
    lv_obj_set_style_shadow_width(g_set_seg_cfg, 0, 0);
    lv_obj_set_style_pad_all(g_set_seg_cfg, 0, 0);
    lv_obj_add_event_cb(g_set_seg_cfg, set_seg_cfg_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l_cfg = lv_label_create(g_set_seg_cfg);
    lv_obj_set_style_text_font(l_cfg, &lv_font_montserrat_12, 0);
    lv_label_set_text(l_cfg, "Config");
    lv_obj_center(l_cfg);

    g_set_seg_pwr = lv_btn_create(set_trough);
    lv_obj_set_size(g_set_seg_pwr, 52, 16);
    lv_obj_set_pos(g_set_seg_pwr, 54, 2);
    lv_obj_set_style_radius(g_set_seg_pwr, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_set_seg_pwr, 0, 0);
    lv_obj_set_style_shadow_width(g_set_seg_pwr, 0, 0);
    lv_obj_set_style_pad_all(g_set_seg_pwr, 0, 0);
    lv_obj_add_event_cb(g_set_seg_pwr, set_seg_pwr_cb, LV_EVENT_CLICKED, NULL);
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
        char rbuf[20];
        power_format_d_hhmm(g_pwr_snap.rem_min, rbuf, sizeof(rbuf));
        lv_label_set_text(g_pwr_rem_lbl, rbuf);
    }

    if (g_pwr_rate_lbl) {
        char buf[36];
        uint16_t r = g_pwr_snap.avg_rate_x100;
        if (g_pwr_snap.vbus_active) {
            snprintf(buf, sizeof(buf), "%u%% | %u.%02uV",
                     g_pwr_snap.soc_pct,
                     g_pwr_snap.batt_mv / 1000U,
                     (g_pwr_snap.batt_mv % 1000U) / 10U);
            lv_obj_set_style_text_color(g_pwr_rate_lbl, lv_color_hex(0x00E5FF), 0);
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
        lv_label_set_text(g_lbl_format, is_12h ? "12H Clock" : "24H Clock");
    }

    if (g_lbl_wrist && g_btn_wrist) {
        bool en = ws_get_wrist_wake_en();
        lv_label_set_text(g_lbl_wrist, en ? "Wake ON" : "Wake OFF");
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
/* RIGHT DRAWER: Round Circular Face Tokens & Unified Capsule Slot Mode Switch    */
/* ============================================================================== */
static void face_select_cb(lv_event_t *e) {
    uintptr_t face_id = (uintptr_t)lv_event_get_user_data(e);
    if (face_id < WF_COUNT) {
        usonic_play_pattern(USONIC_PAT_CLICK);
        wf_set_face((uint8_t)face_id);
        ui_navigate_to(tile_center);
    }
}

/* Draw crisp miniature face glyphs inside the 56x56 circular watch-face tokens */
static void face_token_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    uintptr_t face_id = (uintptr_t)lv_event_get_user_data(e);
    if (!obj || !draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area) return;

    bool active = (wf_get_face() == (uint8_t)face_id);
    int16_t cx = (int16_t)((obj->coords.x1 + obj->coords.x2) / 2);
    int16_t cy = (int16_t)(obj->coords.y1 + 22);
    lv_color_t ring_col = active ? lv_color_hex(0xFFC940) : lv_color_hex(0x7D8CA8);
    lv_color_t hand_col = active ? lv_color_white() : lv_color_hex(0xB7C4DC);

    if (face_id == 0U) {
        /* Pilot: miniature circular dial + 10:10 / 12:20 hands */
        draw_circle_1px(draw_ctx, cx, cy, 10, ring_col);
        const lv_area_t *clip = draw_ctx->clip_area;
        lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
        lv_color_t *buf = (lv_color_t *)draw_ctx->buf;
        int16_t bx = draw_ctx->buf_area->x1, by = draw_ctx->buf_area->y1;
        /* Vertical minute hand up */
        for (int16_t dy = -7; dy <= 0; dy++) {
            plot_px_clip(buf, stride, bx, by, clip, cx, (int16_t)(cy + dy), hand_col);
            plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx + 1), (int16_t)(cy + dy), hand_col);
        }
        /* Short hour hand right-down */
        for (int16_t dx = 0; dx <= 5; dx++) {
            int16_t dy = (int16_t)(dx / 2);
            plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx + dx), (int16_t)(cy + dy), ring_col);
            plot_px_clip(buf, stride, bx, by, clip, (int16_t)(cx + dx), (int16_t)(cy + dy + 1), ring_col);
        }
    } else if (face_id == 2U) {
        /* Orbital: concentric ring + glowing cyan planet dot at 2 o'clock */
        draw_circle_1px(draw_ctx, cx, cy, 10, ring_col);
        draw_circle_1px(draw_ctx, cx, cy, 6, lv_color_hex(0x2B3F66));
        const lv_area_t *clip = draw_ctx->clip_area;
        lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
        lv_color_t *buf = (lv_color_t *)draw_ctx->buf;
        int16_t bx = draw_ctx->buf_area->x1, by = draw_ctx->buf_area->y1;
        lv_color_t dot = active ? lv_color_hex(0x00E5FF) : lv_color_hex(0x7D8CA8);
        int16_t px = (int16_t)(cx + 7), py = (int16_t)(cy - 7);
        for (int16_t dy = -2; dy <= 2; dy++) {
            for (int16_t dx = -2; dx <= 2; dx++) {
                if (dx * dx + dy * dy <= 5) {
                    plot_px_clip(buf, stride, bx, by, clip, (int16_t)(px + dx), (int16_t)(py + dy), dot);
                }
            }
        }
    }
}

static void ui_refresh_face_buttons(uint8_t active_face) {
    for (uint8_t i = 0; i < WF_COUNT; i++) {
        lv_obj_t *btn = g_btn_faces[i];
        if (!btn) continue;
        bool act = (i == active_face);
        lv_obj_set_style_bg_color(btn, act ? lv_color_hex(0x241E12) : lv_color_hex(0x111A2C), 0);
        lv_obj_set_style_bg_grad_color(btn, act ? lv_color_hex(0x18130B) : lv_color_hex(0x0C1322), 0);
        lv_obj_set_style_border_color(btn, act ? lv_color_hex(0xFFB300) : lv_color_hex(0x263858), 0);
        lv_obj_set_style_border_width(btn, act ? 2 : 1, 0);
        uint32_t cnt = lv_obj_get_child_cnt(btn);
        for (uint32_t c = 0; c < cnt; c++) {
            lv_obj_t *ch = lv_obj_get_child(btn, c);
            lv_obj_set_style_text_color(ch, act ? lv_color_hex(0xFFC940) : lv_color_hex(0x9AA8C2), 0);
        }
        lv_obj_invalidate(btn);
    }
}

static void ui_refresh_slot_status(void) {
    slot_mode_t mode = slot_mode_get_active();

    set_seg_active(g_btn_slot_sd, mode == SLOT_MODE_SD_CARD, 0x26ECFF, 0x00B8D4);
    set_seg_active(g_btn_slot_usonic, mode == SLOT_MODE_USONIC_SD, 0x33FF9E, 0x00C86B);

    if (g_lbl_slot_status && mode == SLOT_MODE_SD_CARD) {
        uint32_t mb = 0;
        char buf[32];
        if (slot_mode_is_sd_ready(&mb)) {
            if (mb >= 1024) {
                snprintf(buf, sizeof(buf), "SD %u.%u GB", mb / 1024U, ((mb % 1024U) * 10U) / 1024U);
            } else {
                snprintf(buf, sizeof(buf), "SD %u MB", mb);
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
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 19);

    lv_obj_t *wf_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(wf_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(wf_lbl, 1, 0);
    lv_obj_set_style_text_color(wf_lbl, lv_color_hex(0x7D8DA9), 0);
    lv_label_set_text(wf_lbl, "WATCH FACE");
    lv_obj_align(wf_lbl, LV_ALIGN_TOP_MID, 0, 36);

    /* Row 1: 3 Circular Watch-Face Dial Tokens (56x56 circles gently arced across upper equator) */
    static const lv_coord_t face_xs[WF_COUNT] = {24, 92, 160};
    static const lv_coord_t face_ys[WF_COUNT] = {57, 53, 57};
    for (uint8_t i = 0; i < WF_COUNT; i++) {
        g_btn_faces[i] = lv_btn_create(parent);
        lv_obj_set_size(g_btn_faces[i], 56, 56);
        lv_obj_set_pos(g_btn_faces[i], face_xs[i], face_ys[i]);
        lv_obj_set_style_bg_opa(g_btn_faces[i], LV_OPA_COVER, 0);
        lv_obj_set_style_bg_grad_dir(g_btn_faces[i], LV_GRAD_DIR_VER, 0);
        lv_obj_set_style_shadow_width(g_btn_faces[i], 0, 0);
        lv_obj_set_style_radius(g_btn_faces[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(g_btn_faces[i], 0, 0);
        lv_obj_add_style(g_btn_faces[i], &style_btn_pressed, LV_STATE_PRESSED);
        lv_obj_add_event_cb(g_btn_faces[i], face_select_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        if (i != 1U) {
            lv_obj_add_event_cb(g_btn_faces[i], face_token_draw_cb, LV_EVENT_DRAW_MAIN, (void *)(uintptr_t)i);
        } else {
            /* Digital token mini "12:30" preview */
            lv_obj_t *dig = lv_label_create(g_btn_faces[i]);
            lv_label_set_text(dig, "12:30");
            lv_obj_set_style_text_font(dig, &lv_font_montserrat_14, 0);
            lv_obj_align(dig, LV_ALIGN_TOP_MID, 0, 12);
        }

        lv_obj_t *l = lv_label_create(g_btn_faces[i]);
        lv_label_set_text(l, wf_get_face_name(i));
        lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
        lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -8);
    }

    /* Row 2: Unified Capsule Segmented Switch for Slot Mode */
    lv_obj_t *slot_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(slot_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(slot_lbl, 1, 0);
    lv_obj_set_style_text_color(slot_lbl, lv_color_hex(0x7D8DA9), 0);
    lv_label_set_text(slot_lbl, "SLOT MODE");
    lv_obj_align(slot_lbl, LV_ALIGN_TOP_MID, 0, 118);

    lv_obj_t *slot_trough = lv_obj_create(parent);
    lv_obj_set_size(slot_trough, 192, 30);
    lv_obj_align(slot_trough, LV_ALIGN_TOP_MID, 0, 134);
    lv_obj_add_style(slot_trough, &style_trough, 0);
    lv_obj_clear_flag(slot_trough, LV_OBJ_FLAG_SCROLLABLE);

    g_btn_slot_sd = lv_btn_create(slot_trough);
    lv_obj_set_size(g_btn_slot_sd, 92, 24);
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
    lv_obj_set_size(g_btn_slot_usonic, 92, 24);
    lv_obj_set_pos(g_btn_slot_usonic, 96, 2);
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

    /* Row 3: Compact Lower-Chord Status Capsule + Circular Action Icon */
    if (slot_mode_get_active() == SLOT_MODE_USONIC_SD) {
        lv_obj_t *btn_test = lv_btn_create(parent);
        lv_obj_set_size(btn_test, 148, 26);
        lv_obj_align(btn_test, LV_ALIGN_TOP_MID, 0, 173);
        apply_btn_polish(btn_test);
        lv_obj_set_style_bg_color(btn_test, lv_color_hex(0x16382C), 0);
        lv_obj_set_style_bg_grad_color(btn_test, lv_color_hex(0x0E241C), 0);
        lv_obj_set_style_border_color(btn_test, lv_color_hex(0x00FF88), 0);
        lv_obj_set_style_border_width(btn_test, 1, 0);
        lv_obj_set_style_radius(btn_test, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(btn_test, 0, 0);
        lv_obj_add_event_cb(btn_test, usonic_test_cb, LV_EVENT_CLICKED, NULL);

        lv_obj_t *l_tst = lv_label_create(btn_test);
        lv_label_set_text(l_tst, LV_SYMBOL_AUDIO " Test Buzz + Chime");
        lv_obj_set_style_text_font(l_tst, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(l_tst, lv_color_hex(0x33FF9E), 0);
        lv_obj_center(l_tst);
    } else {
        lv_obj_t *sd_pill = lv_obj_create(parent);
        lv_obj_set_size(sd_pill, 114, 26);
        lv_obj_set_pos(sd_pill, 46, 173);
        lv_obj_set_style_bg_color(sd_pill, lv_color_hex(0x101B2D), 0);
        lv_obj_set_style_bg_opa(sd_pill, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(sd_pill, lv_color_hex(0x1E354A), 0);
        lv_obj_set_style_border_width(sd_pill, 1, 0);
        lv_obj_set_style_radius(sd_pill, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(sd_pill, 0, 0);
        lv_obj_clear_flag(sd_pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *sd_dot = lv_obj_create(sd_pill);
        lv_obj_set_size(sd_dot, 6, 6);
        lv_obj_align(sd_dot, LV_ALIGN_LEFT_MID, 10, 0);
        lv_obj_set_style_bg_color(sd_dot, lv_color_hex(0x00FF88), 0);
        lv_obj_set_style_border_width(sd_dot, 0, 0);
        lv_obj_set_style_radius(sd_dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_clear_flag(sd_dot, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

        g_lbl_slot_status = lv_label_create(sd_pill);
        lv_obj_set_style_text_font(g_lbl_slot_status, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(g_lbl_slot_status, lv_color_hex(0x00FF88), 0);
        lv_label_set_text(g_lbl_slot_status, "SD Check...");
        lv_obj_align(g_lbl_slot_status, LV_ALIGN_LEFT_MID, 20, 0);

        lv_obj_t *btn_mnt = lv_btn_create(parent);
        lv_obj_set_size(btn_mnt, 26, 26);
        lv_obj_set_pos(btn_mnt, 168, 173);
        apply_btn_polish(btn_mnt);
        lv_obj_set_style_border_color(btn_mnt, lv_color_hex(0x00E5FF), 0);
        lv_obj_set_style_border_width(btn_mnt, 1, 0);
        lv_obj_set_style_radius(btn_mnt, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(btn_mnt, 0, 0);
        lv_obj_add_event_cb(btn_mnt, sd_remount_cb, LV_EVENT_CLICKED, NULL);

        lv_obj_t *l_m = lv_label_create(btn_mnt);
        lv_label_set_text(l_m, LV_SYMBOL_REFRESH);
        lv_obj_set_style_text_font(l_m, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(l_m, lv_color_hex(0x00E5FF), 0);
        lv_obj_center(l_m);
    }

    ui_refresh_face_buttons(wf_get_face());
    ui_refresh_slot_status();

    add_return_chevron(parent, 0xFFB300, LV_SYMBOL_LEFT);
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
    ARG_UNUSED(e);
    if (notif_modal) {
        lv_obj_del(notif_modal);
        notif_modal = NULL;
    }
}

void ui_show_notification(const char *sender, const char *title, const char *body) {
    /* Point Top Notification drawer at the newest incoming alert and refresh */
    uint8_t count = ws_notif_count();
    if (count > 0U) {
        g_notif_cur_idx = (uint8_t)(count - 1U);
    }
    ui_refresh_notifications();

    /* Always clear any existing popup first so multiple alerts NEVER layer over one another */
    if (notif_modal) {
        lv_obj_del(notif_modal);
        notif_modal = NULL;
    }

    /* If the user is already viewing the Top Notification drawer, updating it in-place avoids double layering */
    if (g_current_tile == tile_top) {
        return;
    }

    lv_color_t accent = notif_accent_for_sender(sender);

    /* Full-circle translucent scrim on lv_layer_top() so the underlying dial softly shows through */
    notif_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(notif_modal, 240, 240);
    lv_obj_set_pos(notif_modal, 0, 0);
    lv_obj_set_style_bg_color(notif_modal, lv_color_hex(0x04070F), 0);
    lv_obj_set_style_bg_opa(notif_modal, 185, 0); /* ~72% translucent backdrop scrim */
    lv_obj_set_style_border_width(notif_modal, 0, 0);
    lv_obj_set_style_radius(notif_modal, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(notif_modal, 0, 0);
    lv_obj_clear_flag(notif_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(notif_modal, notif_dismiss_cb, LV_EVENT_CLICKED, NULL);

    /* Centered round-pill frosted glass notification card */
    lv_obj_t *sheet = lv_obj_create(notif_modal);
    lv_obj_set_size(sheet, 198, 152);
    lv_obj_center(sheet);
    lv_obj_set_style_bg_color(sheet, lv_color_hex(0x111C33), 0);
    lv_obj_set_style_bg_grad_color(sheet, lv_color_hex(0x09101F), 0);
    lv_obj_set_style_bg_grad_dir(sheet, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(sheet, 238, 0); /* Crisp yet subtly translucent glass sheet */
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
    lv_obj_set_width(lbl_from, 120);
    lv_label_set_text(lbl_from, from_buf);
    lv_obj_align(lbl_from, LV_ALIGN_LEFT_MID, 18, 0);

    /* Title (1-line clipped) */
    lv_obj_t *lbl_subj = lv_label_create(sheet);
    lv_obj_set_style_text_color(lbl_subj, lv_color_white(), 0);
    lv_obj_set_style_text_font(lbl_subj, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_align(lbl_subj, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(lbl_subj, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl_subj, 174);
    lv_label_set_text(lbl_subj, (title && title[0]) ? title : src);
    lv_obj_align(lbl_subj, LV_ALIGN_TOP_MID, 0, 36);

    /* Body (height strictly clipped to 54px so long messages NEVER overlap dismiss prompt) */
    lv_obj_t *lbl_msg = lv_label_create(sheet);
    lv_obj_set_style_text_color(lbl_msg, lv_color_hex(0xC7D2E8), 0);
    lv_obj_set_style_text_font(lbl_msg, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_align(lbl_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(lbl_msg, LV_LABEL_LONG_DOT);
    lv_obj_set_size(lbl_msg, 174, 54);
    lv_label_set_text(lbl_msg, body ? body : "");
    lv_obj_align(lbl_msg, LV_ALIGN_TOP_MID, 0, 58);

    /* Dismiss hint pill at bottom of sheet */
    lv_obj_t *lbl_tap = lv_label_create(sheet);
    lv_obj_set_style_text_color(lbl_tap, lv_color_hex(0x7888A6), 0);
    lv_obj_set_style_text_font(lbl_tap, &lv_font_montserrat_12, 0);
    lv_label_set_text(lbl_tap, "Tap to dismiss");
    lv_obj_align(lbl_tap, LV_ALIGN_BOTTOM_MID, 0, -10);
}

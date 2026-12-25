/*
 * watch_faces.c - Modular Watch Face Engine for XiaoWatch (240x240 Round GC9A01A)
 *
 * Implements 3 distinct faces with custom LVGL v8 vector polygon hands, drop shadows,
 * concentric telemetry arcs, and shared tap-to-toggle battery icon/percentage:
 *   0: PILOT   - Upgraded Authentic Pilot dial with Flieger Sword hands + Super-LumiNova inlay
 *   1: DIGITAL - Bold 48pt Digital Tactical face with Calendar, Steps bar, and tappable Battery
 *   2: ORBITAL - Radical Aerospace Telemetry face with 3 live concentric arcs + 3D faceted Dauphine hands
 */

#include <zephyr/kernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "watch_faces.h"
#include "watch_state.h"

/* 53px cap-height 4-bpp Tabular DIN Numeric Font (zephyr/src/ui/font_din_58.c) */
extern const lv_font_t font_din_58;

#ifndef PI
#define PI 3.14159265358979323846f
#endif

/* Face metadata */
static const char *const face_names[WF_COUNT] = {
    "Pilot",
    "Digital",
    "Orbital",
};

static const char *const face_names_upper[WF_COUNT] = {
    "PILOT",
    "DIGITAL",
    "ORBITAL",
};

static const char *const day_names[7] = {
    "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"
};

static const char *const month_names[12] = {
    "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
    "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"
};

/* Cached live watch data so face switching is instant and synchronized */
static lv_obj_t *g_root = NULL;
static wf_changed_cb_t g_on_change = NULL;
static uint8_t g_active_face = WF_PILOT;
static bool g_bat_show_pct = false;

static int g_hour = 12, g_min = 0, g_sec = 0;
static int g_year = 2026, g_mon = 1, g_day = 1, g_wday = 4;
static int g_batt_pct = 0;
static bool g_charging = false;
static uint32_t g_steps = 0;
static uint32_t g_goal = 10000;
static bool g_ble_conn = false;
static ws_weather_t g_wx;
static bool g_wx_metric = false;
static ws_media_t g_media;
static ws_hr_t g_hr;
static wf_comp_cb_t g_on_comp = NULL;
static uint8_t g_applied_theme = 0;
static int8_t g_applied_dual_tz = 0;
static bool g_applied_night_red = false;

static const uint32_t accent_palette[5] = {
    0x00E5FF, /* 0: Cyan */
    0xFFB300, /* 1: Amber */
    0x00E676, /* 2: Emerald */
    0xFF5252, /* 3: Crimson */
    0x90CAF9, /* 4: Ice */
};

static inline uint32_t wf_active_accent_hex(void) {
    if (g_applied_night_red) {
        return 0xFF2828;
    }
    return accent_palette[g_applied_theme < 5U ? g_applied_theme : 0U];
}

static inline lv_color_t wf_accent_col(void) {
    return lv_color_hex(wf_active_accent_hex());
}

static inline lv_color_t wf_text_col(void) {
    return g_applied_night_red ? lv_color_hex(0xFF4040) : lv_color_hex(0xF4F7FC);
}

static inline lv_color_t wf_muted_col(void) {
    return g_applied_night_red ? lv_color_hex(0x992020) : lv_color_hex(0x78909C);
}

static inline lv_color_t wf_border_col(uint32_t normal_hex) {
    return g_applied_night_red ? lv_color_hex(0x4D1010) : lv_color_hex(normal_hex);
}

/* Shared Active-Face Widget Pointers (cleared on every face switch) */
static lv_obj_t *g_canvas_layer = NULL;   /* Custom LV_EVENT_DRAW_MAIN vector layer */
static bool g_wf_sliding = false;
static lv_obj_t *g_dual_tz_lbl = NULL;    /* Travel / Dual-Time secondary clock */
static lv_obj_t *g_media_pill = NULL;     /* Bottom "Now Playing" quick-jump pill */
static lv_obj_t *g_media_lbl = NULL;
static lv_obj_t *g_hr_cont = NULL;        /* Tappable HR telemetry (hidden if no MAX30102) */
static lv_obj_t *g_hr_lbl = NULL;
static bool      g_hr_show_unit = false;

static void comp_click_cb(lv_event_t *e) {
    wf_comp_id_t comp = (wf_comp_id_t)(uintptr_t)lv_event_get_user_data(e);
    if (g_wf_sliding) return;
    if (g_on_comp) {
        g_on_comp(comp);
    }
}

/* Shared Battery Toggle Widgets (direct-drawn icon -> 2 widgets instead of 9!) */
static lv_obj_t *g_bat_touch_btn = NULL;
static lv_obj_t *g_bat_pct_lbl = NULL;

/* Pilot Face Widgets */
static lv_obj_t *g_p_dotw = NULL;
static lv_obj_t *g_p_month = NULL;
static lv_obj_t *g_p_date_num = NULL;
static lv_obj_t *g_p_wx_pill = NULL;
static lv_obj_t *g_p_steps = NULL;
static lv_obj_t *g_p_ble = NULL;

/* Digital Face Widgets */
static lv_obj_t *g_d_bg = NULL;
static lv_obj_t *g_d_calendar = NULL;
static lv_obj_t *g_d_time_hm = NULL;
static lv_obj_t *g_d_time_sec = NULL;
static lv_obj_t *g_d_ampm = NULL;
static lv_obj_t *g_d_steps_val = NULL;
static lv_obj_t *g_d_ble_pill = NULL;
static lv_obj_t *g_d_ble_lbl = NULL;
static int g_d_last_hr = -1;
static int g_d_last_min = -1;
static int8_t g_d_last_12h = -1;

/* Orbital Face Widgets */
static lv_obj_t *g_o_bg = NULL;
static lv_obj_t *g_o_date_lbl = NULL;
static lv_obj_t *g_o_steps_lbl = NULL;
static lv_obj_t *g_o_wx_pill = NULL;
static lv_obj_t *g_o_ble_dot = NULL;

/* Transient Face-Switch Toast Pill */
static lv_obj_t *g_face_toast = NULL;
static lv_timer_t *g_face_toast_tmr = NULL;

/* ============================================================================== */
/* Fast Integer Q14 Trigonometry (Zero Soft-Float sinf/cosf in Render Loops!)     */
/* ============================================================================== */

/* Precomputed sin(i * 6 deg) * 16384 for i = 0..59 (exact 1-minute / 1-second steps) */
static const int16_t sin60_q14[60] = {
        0,  1713,  3407,  5063,  6664,  8192,  9630, 10963, 12176, 13255,
    14189, 14968, 15582, 16026, 16294, 16384, 16294, 16026, 15582, 14968,
    14189, 13255, 12176, 10963,  9630,  8192,  6664,  5063,  3407,  1713,
        0, -1713, -3407, -5063, -6664, -8192, -9630,-10963,-12176,-13255,
   -14189,-14968,-15582,-16026,-16294,-16384,-16294,-16026,-15582,-14968,
   -14189,-13255,-12176,-10963, -9630, -8192, -6664, -5063, -3407, -1713
};

static inline int16_t fast_sin60_q14(int idx) {
    idx %= 60;
    if (idx < 0) idx += 60;
    return sin60_q14[idx];
}

static inline int16_t fast_cos60_q14(int idx) {
    return fast_sin60_q14(idx + 15);
}

/* Linear-interpolated Q14 sin/cos for 0.1-degree units (0..3599 -> ~0.02 deg accuracy) */
static int16_t fast_sin_deg10_q14(int deg10) {
    deg10 %= 3600;
    if (deg10 < 0) deg10 += 3600;
    int idx = deg10 / 60;       /* 6.0 deg = 60 tenths */
    int rem = deg10 - idx * 60; /* 0..59 */
    int16_t a = sin60_q14[idx];
    int16_t b = sin60_q14[(idx + 1) % 60];
    return (int16_t)(a + (((int32_t)(b - a) * rem) / 60));
}

static inline int16_t fast_cos_deg10_q14(int deg10) {
    return fast_sin_deg10_q14(deg10 + 900);
}

static inline int16_t q14_mul(int16_t val, int16_t q14) {
    int32_t p = (int32_t)val * (int32_t)q14;
    return (int16_t)((p >= 0 ? (p + 8192) : (p - 8192)) >> 14);
}

/* ============================================================================== */
/* Vector Horology Drawing Helpers (Integer Rotations + Clip-Area Culling)        */
/* ============================================================================== */

static void rotate_pts_deg10(const int16_t (*src)[2], int n, int deg10,
                             int16_t cx, int16_t cy, lv_point_t *dst) {
    int16_t c = fast_cos_deg10_q14(deg10);
    int16_t s = fast_sin_deg10_q14(deg10);
    for (int i = 0; i < n; i++) {
        int32_t px = src[i][0];
        int32_t py = src[i][1];
        dst[i].x = (lv_coord_t)(cx + (int16_t)((px * c - py * s + 8192) >> 14));
        dst[i].y = (lv_coord_t)(cy + (int16_t)((px * s + py * c + 8192) >> 14));
    }
}

/* ============================================================================== */
/* Direct RGB565 Buffer Rasterizers (50-150x faster than LVGL line-mask polygons) */
/* ============================================================================== */

/* ============================================================================== */
/* Direct RGB565 Anti-Aliased Rasterizers & Zero-Cost Vertical Gradient LUT       */
/* ============================================================================== */

static lv_color_t g_dial_grad[240];

static void build_grad_lut(lv_color_t *lut, uint32_t top_hex, uint32_t bot_hex) {
    uint8_t r0 = (top_hex >> 16) & 0xFFU, g0 = (top_hex >> 8) & 0xFFU, b0 = top_hex & 0xFFU;
    uint8_t r1 = (bot_hex >> 16) & 0xFFU, g1 = (bot_hex >> 8) & 0xFFU, b1 = bot_hex & 0xFFU;
    for (int y = 0; y < 240; y++) {
        uint8_t r = (uint8_t)(r0 + (((int32_t)(r1 - r0) * y) / 239));
        uint8_t g = (uint8_t)(g0 + (((int32_t)(g1 - g0) * y) / 239));
        uint8_t b = (uint8_t)(b0 + (((int32_t)(b1 - b0) * y) / 239));
        lut[y] = lv_color_make(r, g, b);
    }
}

static void cover_always_cb(lv_event_t *e) {
    lv_event_set_cover_res(e, LV_COVER_RES_COVER);
}

static void dial_grad_fill(lv_draw_ctx_t *draw_ctx, const lv_obj_t *obj, const lv_color_t *lut) {
    if (!draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area || !obj) return;
    const lv_area_t *clip = draw_ctx->clip_area;
    int16_t x1 = clip->x1, x2 = clip->x2;
    int16_t y1 = clip->y1, y2 = clip->y2;
    if (x1 > x2 || y1 > y2) return;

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
        lv_color_t c = lut[ly];
        lv_color_t *row = buf + (int32_t)(y - by) * stride + (x1 - bx);
        int16_t i = 0;
        if (((uintptr_t)row & 3U) == 0U && w >= 2) {
            uint32_t pair = (uint32_t)c.full | ((uint32_t)c.full << 16);
            uint32_t *r32 = (uint32_t *)row;
            int16_t n32 = w >> 1;
            for (int16_t k = 0; k < n32; k++) r32[k] = pair;
            i = (int16_t)(n32 << 1);
        }
        for (; i < w; i++) row[i] = c;
    }
}

static inline uint16_t fast_isqrt(uint32_t v) {
    uint32_t r = 0;
    uint32_t b = 1U << 22;
    while (b > v) b >>= 2;
    while (b != 0U) {
        if (v >= r + b) {
            v -= r + b;
            r = (r >> 1) + b;
        } else {
            r >>= 1;
        }
        b >>= 2;
    }
    return (uint16_t)r;
}

static inline lv_color_t fast_darken50(lv_color_t c) {
    uint16_t v = __builtin_bswap16(c.full);
    v = (v >> 1) & 0x7BEFU;
    lv_color_t out;
    out.full = __builtin_bswap16(v);
    return out;
}

/* Overflow/borrow-free 5-bit alpha blend for byte-swapped RGB565 (a5 in 0..31) */
static inline lv_color_t fast_blend5(lv_color_t fg, lv_color_t bg, uint8_t a5) {
    if (a5 == 0U) return bg;
    if (a5 >= 31U) return fg;
    uint32_t f = __builtin_bswap16(fg.full);
    uint32_t b = __builtin_bswap16(bg.full);
    f = (f | (f << 16)) & 0x07E0F81FU;
    b = (b | (b << 16)) & 0x07E0F81FU;
    uint32_t res = ((f * a5 + b * (32U - a5)) >> 5) & 0x07E0F81FU;
    lv_color_t out;
    out.full = __builtin_bswap16((uint16_t)(res | (res >> 16)));
    return out;
}

static inline void fast_blend_px(lv_draw_ctx_t *draw_ctx, int16_t x, int16_t y,
                                 lv_color_t color, uint8_t a5) {
    const lv_area_t *clip = draw_ctx->clip_area;
    if (a5 == 0U || x < clip->x1 || x > clip->x2 || y < clip->y1 || y > clip->y2) return;
    lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
    lv_color_t *dst = ((lv_color_t *)draw_ctx->buf) +
                      (int32_t)(y - draw_ctx->buf_area->y1) * stride +
                      (x - draw_ctx->buf_area->x1);
    *dst = (a5 >= 31U) ? color : fast_blend5(color, *dst, a5);
}

static inline void fast_hline(lv_draw_ctx_t *draw_ctx, int16_t x1, int16_t x2,
                              int16_t y, lv_color_t color, lv_opa_t opa) {
    const lv_area_t *clip = draw_ctx->clip_area;
    if (y < clip->y1 || y > clip->y2) return;
    if (x1 < clip->x1) x1 = clip->x1;
    if (x2 > clip->x2) x2 = clip->x2;
    if (x1 > x2) return;

    lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
    lv_color_t *row = ((lv_color_t *)draw_ctx->buf) +
                      (int32_t)(y - draw_ctx->buf_area->y1) * stride +
                      (x1 - draw_ctx->buf_area->x1);
    int16_t n = (int16_t)(x2 - x1 + 1);
    if (opa >= LV_OPA_MAX) {
        for (int16_t i = 0; i < n; i++) row[i] = color;
    } else if (color.full == 0U) {
        for (int16_t i = 0; i < n; i++) row[i] = fast_darken50(row[i]);
    } else {
        uint8_t a5 = (uint8_t)(opa >> 3);
        for (int16_t i = 0; i < n; i++) row[i] = fast_blend5(color, row[i], a5);
    }
}

static void fast_fill_rect(lv_draw_ctx_t *draw_ctx, int16_t x1, int16_t y1,
                           int16_t x2, int16_t y2, lv_color_t color) {
    const lv_area_t *clip = draw_ctx->clip_area;
    if (y2 < clip->y1 || y1 > clip->y2 || x2 < clip->x1 || x1 > clip->x2) return;
    if (y1 < clip->y1) y1 = clip->y1;
    if (y2 > clip->y2) y2 = clip->y2;
    if (x1 < clip->x1) x1 = clip->x1;
    if (x2 > clip->x2) x2 = clip->x2;
    lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
    lv_color_t *base = ((lv_color_t *)draw_ctx->buf) +
                       (int32_t)(y1 - draw_ctx->buf_area->y1) * stride +
                       (x1 - draw_ctx->buf_area->x1);
    int16_t w = (int16_t)(x2 - x1 + 1);
    for (int16_t y = y1; y <= y2; y++) {
        for (int16_t i = 0; i < w; i++) base[i] = color;
        base += stride;
    }
}

/* Wu-style Q8 Anti-Aliased Thick Line (blends only the 2 outer fringe pixels per step!) */
static void fast_draw_line(lv_draw_ctx_t *draw_ctx, int16_t x0, int16_t y0,
                           int16_t x1, int16_t y1, int16_t width,
                           lv_color_t color, lv_opa_t opa) {
    const lv_area_t *clip = draw_ctx->clip_area;
    int16_t min_y = (y0 < y1) ? y0 : y1;
    int16_t max_y = (y0 > y1) ? y0 : y1;
    int16_t min_x = (x0 < x1) ? x0 : x1;
    int16_t max_x = (x0 > x1) ? x0 : x1;
    if (max_y + width + 1 < clip->y1 || min_y - width - 1 > clip->y2 ||
        max_x + width + 1 < clip->x1 || min_x - width - 1 > clip->x2) {
        return;
    }

    int16_t dx = abs(x1 - x0);
    int16_t dy = abs(y1 - y0);
    bool use_aa = (!g_wf_sliding && opa >= LV_OPA_MAX && dx > 0 && dy > 0);

    if (use_aa) {
        bool horiz = (dx >= dy);
        if (horiz) {
            if (x0 > x1) { int16_t t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
            int32_t step_q8 = ((int32_t)(y1 - y0) << 8) / (int32_t)(x1 - x0);
            int32_t y_q8 = (int32_t)y0 << 8;
            for (int16_t x = x0; x <= x1; x++, y_q8 += step_q8) {
                int16_t yi = (int16_t)(y_q8 >> 8);
                uint8_t f5 = (uint8_t)((y_q8 & 0xFF) >> 3);
                uint8_t i5 = (uint8_t)(31U - f5);
                if (width <= 1) {
                    fast_blend_px(draw_ctx, x, yi, color, i5);
                    fast_blend_px(draw_ctx, x, (int16_t)(yi + 1), color, f5);
                } else if (width == 2) {
                    fast_blend_px(draw_ctx, x, (int16_t)(yi - 1), color, i5);
                    fast_blend_px(draw_ctx, x, yi, color, 31U);
                    fast_blend_px(draw_ctx, x, (int16_t)(yi + 1), color, f5);
                } else {
                    fast_blend_px(draw_ctx, x, (int16_t)(yi - 1), color, i5);
                    fast_blend_px(draw_ctx, x, yi, color, 31U);
                    fast_blend_px(draw_ctx, x, (int16_t)(yi + 1), color, 31U);
                    fast_blend_px(draw_ctx, x, (int16_t)(yi + 2), color, f5);
                }
            }
        } else {
            if (y0 > y1) { int16_t t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
            int32_t step_q8 = ((int32_t)(x1 - x0) << 8) / (int32_t)(y1 - y0);
            int32_t x_q8 = (int32_t)x0 << 8;
            for (int16_t y = y0; y <= y1; y++, x_q8 += step_q8) {
                int16_t xi = (int16_t)(x_q8 >> 8);
                uint8_t f5 = (uint8_t)((x_q8 & 0xFF) >> 3);
                uint8_t i5 = (uint8_t)(31U - f5);
                if (width <= 1) {
                    fast_blend_px(draw_ctx, xi, y, color, i5);
                    fast_blend_px(draw_ctx, (int16_t)(xi + 1), y, color, f5);
                } else if (width == 2) {
                    fast_blend_px(draw_ctx, (int16_t)(xi - 1), y, color, i5);
                    fast_blend_px(draw_ctx, xi, y, color, 31U);
                    fast_blend_px(draw_ctx, (int16_t)(xi + 1), y, color, f5);
                } else {
                    fast_blend_px(draw_ctx, (int16_t)(xi - 1), y, color, i5);
                    fast_blend_px(draw_ctx, xi, y, color, 31U);
                    fast_blend_px(draw_ctx, (int16_t)(xi + 1), y, color, 31U);
                    fast_blend_px(draw_ctx, (int16_t)(xi + 2), y, color, f5);
                }
            }
        }
        return;
    }

    int16_t sx = (x0 < x1) ? 1 : -1;
    int16_t sy = (y0 < y1) ? 1 : -1;
    int16_t err = dx - dy;
    bool horiz_major = (dx >= dy);
    lv_coord_t stride = lv_area_get_width(draw_ctx->buf_area);
    lv_color_t *buf = (lv_color_t *)draw_ctx->buf;
    int16_t bx = draw_ctx->buf_area->x1;
    int16_t by = draw_ctx->buf_area->y1;
    uint8_t a5 = (uint8_t)(opa >> 3);

    while (1) {
        int16_t k0 = (width >= 3) ? -1 : 0;
        int16_t k1 = (width >= 2) ? 1 : 0;
        for (int16_t k = k0; k <= k1; k++) {
            int16_t px = horiz_major ? x0 : (int16_t)(x0 + k);
            int16_t py = horiz_major ? (int16_t)(y0 + k) : y0;
            if (px >= clip->x1 && px <= clip->x2 && py >= clip->y1 && py <= clip->y2) {
                lv_color_t *dst = buf + (int32_t)(py - by) * stride + (px - bx);
                if (opa >= LV_OPA_MAX) *dst = color;
                else if (color.full == 0U) *dst = fast_darken50(*dst);
                else *dst = fast_blend5(color, *dst, a5);
            }
        }
        if (x0 == x1 && y0 == y1) break;
        int16_t e2 = err << 1;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

/* Subpixel Q12 Anti-Aliased Scanline Convex Polygon Rasterizer */
static void draw_filled_poly(lv_draw_ctx_t *draw_ctx, const lv_point_t *pts,
                             uint16_t cnt, lv_color_t color, lv_opa_t opa) {
    if (cnt < 3 || cnt > 8 || !draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area) return;
    const lv_area_t *clip = draw_ctx->clip_area;

    int16_t min_y = pts[0].y, max_y = pts[0].y;
    for (uint16_t i = 1; i < cnt; i++) {
        if (pts[i].y < min_y) min_y = pts[i].y;
        if (pts[i].y > max_y) max_y = pts[i].y;
    }
    if (max_y < clip->y1 || min_y > clip->y2) return;
    if (min_y < clip->y1) min_y = clip->y1;
    if (max_y > clip->y2) max_y = clip->y2;

    int16_t ey0[8], ey1[8], ex0[8], ex1[8];
    int32_t eslope[8];
    uint16_t ne = 0;
    for (uint16_t i = 0; i < cnt; i++) {
        uint16_t j = (i + 1U < cnt) ? (i + 1U) : 0U;
        int16_t y0 = pts[i].y, y1 = pts[j].y;
        int16_t x0 = pts[i].x, x1 = pts[j].x;
        if (y0 > y1) {
            int16_t t;
            t = y0; y0 = y1; y1 = t;
            t = x0; x0 = x1; x1 = t;
        }
        if (y1 < min_y || y0 > max_y) continue;
        ey0[ne] = y0; ey1[ne] = y1; ex0[ne] = x0; ex1[ne] = x1;
        eslope[ne] = (y1 != y0) ? (((int32_t)(x1 - x0) << 12) / (int32_t)(y1 - y0)) : 0;
        ne++;
    }

    bool do_aa = (!g_wf_sliding && opa >= LV_OPA_MAX);
    for (int16_t y = min_y; y <= max_y; y++) {
        int32_t xmin_q = 0x7FFFFFFF, xmax_q = -0x7FFFFFFF;
        for (uint16_t i = 0; i < ne; i++) {
            if (y < ey0[i] || y > ey1[i]) continue;
            if (ey0[i] == ey1[i]) {
                int32_t q0 = (int32_t)ex0[i] << 12;
                int32_t q1 = (int32_t)ex1[i] << 12;
                if (q0 < xmin_q) xmin_q = q0;
                if (q0 > xmax_q) xmax_q = q0;
                if (q1 < xmin_q) xmin_q = q1;
                if (q1 > xmax_q) xmax_q = q1;
            } else {
                int32_t xq = ((int32_t)ex0[i] << 12) + eslope[i] * (int32_t)(y - ey0[i]);
                if (xq < xmin_q) xmin_q = xq;
                if (xq > xmax_q) xmax_q = xq;
            }
        }
        if (xmin_q > xmax_q) continue;

        int16_t xl = (int16_t)(xmin_q >> 12);
        int16_t xr = (int16_t)(xmax_q >> 12);
        if (!do_aa) {
            fast_hline(draw_ctx, xl, xr, y, color, opa);
        } else if (xr <= xl) {
            uint8_t cov = (uint8_t)((xmax_q - xmin_q) >> 7);
            if (cov < 10U) cov = 10U;
            if (cov > 31U) cov = 31U;
            fast_blend_px(draw_ctx, xl, y, color, cov);
        } else {
            uint8_t al = (uint8_t)((4096 - (xmin_q & 4095)) >> 7);
            uint8_t ar = (uint8_t)((xmax_q & 4095) >> 7);
            if (al > 31U) al = 31U;
            fast_blend_px(draw_ctx, xl, y, color, al);
            if (xl + 1 <= xr) {
                fast_hline(draw_ctx, (int16_t)(xl + 1), xr, y, color, LV_OPA_COVER);
            }
            if (ar > 0U) {
                fast_blend_px(draw_ctx, (int16_t)(xr + 1), y, color, ar);
            }
        }
    }
}

/* Subpixel Q4 Anti-Aliased Circle / Ring Dot Rasterizer */
static void draw_circle_dot(lv_draw_ctx_t *draw_ctx, int16_t cx, int16_t cy,
                            int16_t r, lv_color_t bg, lv_opa_t bg_opa,
                            int16_t border_w, lv_color_t border_col) {
    if (!draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area || r <= 0) return;
    const lv_area_t *clip = draw_ctx->clip_area;
    if (cy + r + 1 < clip->y1 || cy - r - 1 > clip->y2 ||
        cx + r + 1 < clip->x1 || cx - r - 1 > clip->x2) {
        return;
    }

    int16_t y_start = (cy - r > clip->y1) ? (int16_t)(cy - r) : clip->y1;
    int16_t y_end   = (cy + r < clip->y2) ? (int16_t)(cy + r) : clip->y2;
    uint32_t r2 = (uint32_t)r * (uint32_t)r;
    int16_t r_in = (border_w > 0 && r > border_w) ? (int16_t)(r - border_w) : 0;
    uint32_t rin2 = (uint32_t)r_in * (uint32_t)r_in;
    bool do_aa = !g_wf_sliding;

    for (int16_t y = y_start; y <= y_end; y++) {
        int32_t dy = (int32_t)(y - cy);
        uint32_t dy2 = (uint32_t)(dy * dy);
        if (dy2 > r2) continue;
        uint16_t hw_q4 = fast_isqrt((r2 - dy2) << 8);
        int16_t hw = (int16_t)(hw_q4 >> 4);
        uint8_t aa5 = (uint8_t)((hw_q4 & 15U) << 1);
        lv_color_t edge_col = (border_w > 0) ? border_col : bg;

        if (border_w > 0) {
            if (r_in > 0 && dy2 <= rin2) {
                int16_t ihw = (int16_t)(fast_isqrt((rin2 - dy2) << 8) >> 4);
                fast_hline(draw_ctx, (int16_t)(cx - hw), (int16_t)(cx - ihw - 1), y, border_col, LV_OPA_COVER);
                if (bg_opa > LV_OPA_MIN) {
                    fast_hline(draw_ctx, (int16_t)(cx - ihw), (int16_t)(cx + ihw), y, bg, bg_opa);
                }
                fast_hline(draw_ctx, (int16_t)(cx + ihw + 1), (int16_t)(cx + hw), y, border_col, LV_OPA_COVER);
            } else {
                fast_hline(draw_ctx, (int16_t)(cx - hw), (int16_t)(cx + hw), y, border_col, LV_OPA_COVER);
            }
        } else if (bg_opa > LV_OPA_MIN) {
            fast_hline(draw_ctx, (int16_t)(cx - hw), (int16_t)(cx + hw), y, bg, bg_opa);
        }
        if (do_aa && aa5 > 0U && (border_w > 0 || bg_opa >= LV_OPA_MAX)) {
            fast_blend_px(draw_ctx, (int16_t)(cx - hw - 1), y, edge_col, aa5);
            fast_blend_px(draw_ctx, (int16_t)(cx + hw + 1), y, edge_col, aa5);
        }
    }
}

/* Draw subtle radial scale tick notches across a telemetry arc (direct RGB565) */
static void draw_arc_scale_ticks(lv_draw_ctx_t *draw_ctx, int16_t cx, int16_t cy,
                                 int16_t r_in, int16_t r_out,
                                 int16_t start_deg, int16_t span_deg, int divisions,
                                 lv_color_t col) {
    for (int i = 1; i < divisions; i++) {
        int deg10 = (start_deg * 10) + ((span_deg * 10 * i) / divisions);
        int16_t c = fast_cos_deg10_q14(deg10);
        int16_t s = fast_sin_deg10_q14(deg10);
        int16_t x1 = (int16_t)(cx + q14_mul(r_in, c));
        int16_t y1 = (int16_t)(cy + q14_mul(r_in, s));
        int16_t x2 = (int16_t)(cx + q14_mul(r_out, c));
        int16_t y2 = (int16_t)(cy + q14_mul(r_out, s));
        fast_draw_line(draw_ctx, x1, y1, x2, y2, 2, col, LV_OPA_80);
    }
}

/*
 * Pilot / Flieger Sword (Lozenge) Hand:
 *   - Floating drop shadow (+2, +3)
 *   - Tapered outer metallic blade
 *   - Inset Super-LumiNova luminous core
 */
static void draw_pilot_sword_hand(lv_draw_ctx_t *draw_ctx, int16_t cx, int16_t cy,
                                  int deg10, int16_t len, int16_t tail, int16_t hw,
                                  lv_color_t blade_col, lv_color_t lume_col) {
    int16_t shoulder_y = (int16_t)(-(len * 72) / 100);
    int16_t base_y = (int16_t)(-(len * 14) / 100);
    int16_t tail_hw = (hw > 3) ? (hw - 2) : 2;

    const int16_t outer_src[6][2] = {
        { 0,        -len       },
        { hw,       shoulder_y },
        { tail_hw,  tail       },
        { 0,        (int16_t)(tail + 3) },
        { -tail_hw, tail       },
        { -hw,      shoulder_y },
    };

    lv_point_t pts[6];
    /* 1. Cast drop shadow (skipped during fast finger drags/slides for max FPS) */
    if (!g_wf_sliding) {
        rotate_pts_deg10(outer_src, 6, deg10, cx + 2, cy + 3, pts);
        draw_filled_poly(draw_ctx, pts, 6, lv_color_black(), LV_OPA_40);
    }

    /* 2. Outer blade silhouette */
    rotate_pts_deg10(outer_src, 6, deg10, cx, cy, pts);
    draw_filled_poly(draw_ctx, pts, 6, blade_col, LV_OPA_COVER);

    /* 3. Inset luminous Super-LumiNova sword inlay */
    int16_t ihw = (hw > 3) ? (hw - 2) : 1;
    const int16_t lume_src[4][2] = {
        { 0,    (int16_t)(-len + 7)      },
        { ihw,  (int16_t)(shoulder_y + 2) },
        { 0,    base_y                    },
        { -ihw, (int16_t)(shoulder_y + 2) },
    };
    lv_point_t lume_pts[4];
    rotate_pts_deg10(lume_src, 4, deg10, cx, cy, lume_pts);
    draw_filled_poly(draw_ctx, lume_pts, 4, lume_col, LV_OPA_COVER);
}

/*
 * 3D Faceted Dauphine Hand (Grand Seiko / Luxury Aerospace style):
 *   - Split vertically down the spine into 2 triangles:
 *     left lit silver facet + right shaded titanium facet + floating shadow.
 */
static void draw_dauphine_hand(lv_draw_ctx_t *draw_ctx, int16_t cx, int16_t cy,
                               int deg10, int16_t len, int16_t tail, int16_t hw,
                               lv_color_t lit_col, lv_color_t shade_col) {
    const int16_t full_src[4][2] = {
        { 0,   -len },
        { hw,  0    },
        { 0,   tail },
        { -hw, 0    },
    };
    const int16_t left_src[3][2] = {
        { 0,   -len },
        { -hw, 0    },
        { 0,   tail },
    };
    const int16_t right_src[3][2] = {
        { 0,   -len },
        { 0,   tail },
        { hw,  0    },
    };

    if (!g_wf_sliding) {
        lv_point_t shadow_pts[4];
        rotate_pts_deg10(full_src, 4, deg10, cx + 2, cy + 3, shadow_pts);
        draw_filled_poly(draw_ctx, shadow_pts, 4, lv_color_black(), LV_OPA_40);
    }

    lv_point_t tri[3];
    rotate_pts_deg10(left_src, 3, deg10, cx, cy, tri);
    draw_filled_poly(draw_ctx, tri, 3, lit_col, LV_OPA_COVER);

    rotate_pts_deg10(right_src, 3, deg10, cx, cy, tri);
    draw_filled_poly(draw_ctx, tri, 3, shade_col, LV_OPA_COVER);
}

/* Precision Second Hand with Shadow, Counterweight & Lollipop Pip (integer Q14) */
static void draw_second_hand(lv_draw_ctx_t *draw_ctx, int16_t cx, int16_t cy,
                             int sec_idx, int16_t len, int16_t tail,
                             lv_color_t col, int16_t lollipop_dist,
                             int16_t lollipop_r, lv_color_t lollipop_fill) {
    int16_t s = fast_sin60_q14(sec_idx);
    int16_t c = fast_cos60_q14(sec_idx);

    lv_point_t p1 = {
        .x = (lv_coord_t)(cx - q14_mul(tail, s)),
        .y = (lv_coord_t)(cy + q14_mul(tail, c)),
    };
    lv_point_t p2 = {
        .x = (lv_coord_t)(cx + q14_mul(len, s)),
        .y = (lv_coord_t)(cy - q14_mul(len, c)),
    };

    if (!g_wf_sliding) {
        fast_draw_line(draw_ctx, (int16_t)(p1.x + 2), (int16_t)(p1.y + 2),
                       (int16_t)(p2.x + 2), (int16_t)(p2.y + 2),
                       2, lv_color_black(), LV_OPA_30);
    }
    fast_draw_line(draw_ctx, p1.x, p1.y, p2.x, p2.y, 2, col, LV_OPA_COVER);

    draw_circle_dot(draw_ctx, p1.x, p1.y, 3, col, LV_OPA_COVER, 0, col);

    if (lollipop_r > 0 && lollipop_dist > 0) {
        int16_t lx = (int16_t)(cx + q14_mul(lollipop_dist, s));
        int16_t ly = (int16_t)(cy - q14_mul(lollipop_dist, c));
        draw_circle_dot(draw_ctx, lx, ly, lollipop_r, lollipop_fill, LV_OPA_COVER, 2, col);
    }
}

/* ============================================================================== */
/* Shared Battery Icon / Percentage Tap-Toggle Complication                       */
/* ============================================================================== */

static lv_color_t battery_color_for(int pct, bool charging) {
    if (g_applied_night_red) {
        if (charging) return lv_color_hex(0xFF4040);
        if (pct < 20) return lv_color_hex(0xFF1744);
        return lv_color_hex(0xCC2222);
    }
    if (charging) return lv_color_hex(0x00FFFF);
    if (pct > 80) return lv_color_hex(0x00FF88);
    if (pct < 20) return lv_color_hex(0xFF1744);
    return lv_color_white();
}

static void bat_icon_draw_cb(lv_event_t *e) {
    if (g_bat_show_pct) return;
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area) return;

    int16_t cx = (int16_t)((obj->coords.x1 + obj->coords.x2) / 2) - 2;
    int16_t cy = (int16_t)((obj->coords.y1 + obj->coords.y2) / 2);
    int16_t x0 = (int16_t)(cx - 17);
    int16_t y0 = (int16_t)(cy - 9);

    lv_color_t outline_col = g_applied_night_red
                                 ? (g_charging ? lv_color_hex(0xFF4040) : lv_color_hex(0xCC2222))
                                 : (g_charging ? lv_color_hex(0x00FFFF) : lv_color_white());
    lv_color_t bar_col = g_applied_night_red
                             ? (g_charging ? lv_color_hex(0xFF4040)
                                           : (g_batt_pct < 20 ? lv_color_hex(0xFF1744) : lv_color_hex(0xCC2222)))
                             : (g_charging ? lv_color_hex(0x00FF00)
                                           : (g_batt_pct > 80 ? lv_color_hex(0x00FF00)
                                           : (g_batt_pct < 20 ? lv_color_hex(0xFF1744) : lv_color_white())));
    lv_color_t dim_col = g_applied_night_red ? lv_color_hex(0x330808) : lv_color_hex(0x444444);

    /* Outer 34x18 frame with subtle 1px rounded corners + interior fill + 4x8 terminal nub */
    fast_fill_rect(draw_ctx, (int16_t)(x0 + 1), y0, (int16_t)(x0 + 32), (int16_t)(y0 + 17), outline_col);
    fast_fill_rect(draw_ctx, x0, (int16_t)(y0 + 1), (int16_t)(x0 + 33), (int16_t)(y0 + 16), outline_col);
    fast_fill_rect(draw_ctx, (int16_t)(x0 + 2), (int16_t)(y0 + 2),
                   (int16_t)(x0 + 31), (int16_t)(y0 + 15), lv_color_black());
    fast_fill_rect(draw_ctx, (int16_t)(x0 + 34), (int16_t)(y0 + 5),
                   (int16_t)(x0 + 36), (int16_t)(y0 + 12), outline_col);
    fast_fill_rect(draw_ctx, (int16_t)(x0 + 37), (int16_t)(y0 + 6),
                   (int16_t)(x0 + 37), (int16_t)(y0 + 11), outline_col);

    /* 5 charge bars (4x10 px each, 2px gap) */
    for (int i = 0; i < 5; i++) {
        int16_t bx = (int16_t)(x0 + 3 + i * 6);
        fast_fill_rect(draw_ctx, bx, (int16_t)(y0 + 4),
                       (int16_t)(bx + 3), (int16_t)(y0 + 13),
                       (g_batt_pct > i * 20) ? bar_col : dim_col);
    }
}

static void apply_battery_mode(void) {
    if (!g_bat_touch_btn || !g_bat_pct_lbl) return;
    if (g_bat_show_pct) {
        lv_obj_clear_flag(g_bat_pct_lbl, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(g_bat_pct_lbl, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_invalidate(g_bat_touch_btn);
}

static void refresh_battery_widgets(void) {
    if (!g_bat_touch_btn) return;
    if (g_bat_pct_lbl) {
        char buf[12];
        snprintf(buf, sizeof(buf), "%d%%%s", g_batt_pct, g_charging ? "+" : "");
        lv_label_set_text(g_bat_pct_lbl, buf);
        lv_obj_set_style_text_color(g_bat_pct_lbl, battery_color_for(g_batt_pct, g_charging), 0);
    }
    if (!g_bat_show_pct) {
        lv_obj_invalidate(g_bat_touch_btn);
    }
}

static void bat_toggle_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    if (g_wf_sliding) return;
    if (g_on_comp) {
        g_on_comp(WF_COMP_BATTERY);
        return;
    }
    g_bat_show_pct = !g_bat_show_pct;
    apply_battery_mode();
    ws_activity_tagged("bat_toggle");
}

static void bat_long_press_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    g_bat_show_pct = !g_bat_show_pct;
    apply_battery_mode();
    ws_activity_tagged("bat_toggle");
}

static void build_tappable_battery(lv_obj_t *parent, lv_coord_t x_ofs, lv_coord_t y_ofs,
                                   const lv_font_t *pct_font) {
    g_bat_touch_btn = lv_obj_create(parent);
    lv_obj_set_size(g_bat_touch_btn, 68, 30);
    lv_obj_align(g_bat_touch_btn, LV_ALIGN_CENTER, x_ofs, y_ofs);
    lv_obj_set_style_bg_opa(g_bat_touch_btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_bat_touch_btn, 0, 0);
    lv_obj_set_style_pad_all(g_bat_touch_btn, 0, 0);
    lv_obj_clear_flag(g_bat_touch_btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_bat_touch_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_bat_touch_btn, bat_toggle_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(g_bat_touch_btn, bat_long_press_cb, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(g_bat_touch_btn, bat_icon_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    g_bat_pct_lbl = lv_label_create(g_bat_touch_btn);
    lv_label_set_text(g_bat_pct_lbl, "--%");
    lv_obj_set_style_text_font(g_bat_pct_lbl, pct_font, 0);
    lv_obj_set_style_text_color(g_bat_pct_lbl, wf_text_col(), 0);
    lv_obj_center(g_bat_pct_lbl);
    lv_obj_clear_flag(g_bat_pct_lbl, LV_OBJ_FLAG_CLICKABLE);

    apply_battery_mode();
    refresh_battery_widgets();
}

static void hr_heart_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx) return;
    int16_t cx = (int16_t)((obj->coords.x1 + obj->coords.x2) / 2);
    int16_t cy = (int16_t)((obj->coords.y1 + obj->coords.y2) / 2);
    lv_color_t hc = g_applied_night_red ? lv_color_hex(0xFF3333) : lv_color_hex(0xFF5252);
    draw_circle_dot(draw_ctx, (int16_t)(cx - 2), (int16_t)(cy - 2), 2, hc, LV_OPA_COVER, 0, hc);
    draw_circle_dot(draw_ctx, (int16_t)(cx + 2), (int16_t)(cy - 2), 2, hc, LV_OPA_COVER, 0, hc);
    lv_point_t tri[3] = {
        { (lv_coord_t)(cx - 4), (lv_coord_t)(cy - 1) },
        { (lv_coord_t)(cx + 4), (lv_coord_t)(cy - 1) },
        { (lv_coord_t)cx,       (lv_coord_t)(cy + 4) },
    };
    draw_filled_poly(draw_ctx, tri, 3, hc, LV_OPA_COVER);
}

static void build_tappable_hr(lv_obj_t *parent, lv_coord_t dx, lv_coord_t dy, bool show_unit) {
    g_hr_show_unit = show_unit;
    g_hr_cont = lv_obj_create(parent);
    lv_obj_set_size(g_hr_cont, LV_SIZE_CONTENT, 16);
    lv_obj_set_style_bg_opa(g_hr_cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_hr_cont, 0, 0);
    lv_obj_set_style_pad_all(g_hr_cont, 0, 0);
    lv_obj_set_style_pad_column(g_hr_cont, 3, 0);
    lv_obj_set_flex_flow(g_hr_cont, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(g_hr_cont, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_align(g_hr_cont, LV_ALIGN_CENTER, dx, dy);
    lv_obj_clear_flag(g_hr_cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_hr_cont, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(g_hr_cont, 10);
    lv_obj_add_event_cb(g_hr_cont, comp_click_cb, LV_EVENT_SHORT_CLICKED,
                        (void *)(uintptr_t)WF_COMP_HR);

    lv_obj_t *heart = lv_obj_create(g_hr_cont);
    lv_obj_set_size(heart, 10, 10);
    lv_obj_set_style_bg_opa(heart, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(heart, 0, 0);
    lv_obj_set_style_pad_all(heart, 0, 0);
    lv_obj_clear_flag(heart, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(heart, hr_heart_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    g_hr_lbl = lv_label_create(g_hr_cont);
    lv_obj_set_style_text_font(g_hr_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hr_lbl, g_applied_night_red ? lv_color_hex(0xFF4040) : lv_color_hex(0xFF8A80), 0);
    lv_label_set_text(g_hr_lbl, "--");
    lv_obj_clear_flag(g_hr_lbl, LV_OBJ_FLAG_CLICKABLE);

    if (!g_hr.present) {
        lv_obj_add_flag(g_hr_cont, LV_OBJ_FLAG_HIDDEN);
    }
}

static void build_shared_overlays(lv_obj_t *parent, lv_coord_t dual_tz_y) {
    /* Optional Travel / Dual-Time readout (hidden when dual_tz_offset_h == 0) */
    g_dual_tz_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_dual_tz_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_dual_tz_lbl, wf_accent_col(), 0);
    lv_obj_align(g_dual_tz_lbl, LV_ALIGN_CENTER, 0, dual_tz_y);
    lv_obj_clear_flag(g_dual_tz_lbl, LV_OBJ_FLAG_CLICKABLE);
    if (g_applied_dual_tz == 0) {
        lv_obj_add_flag(g_dual_tz_lbl, LV_OBJ_FLAG_HIDDEN);
    }

    /* Subtle "Now Playing" Music Pill at bottom rim (shown only when media is actively playing) */
    g_media_pill = lv_obj_create(parent);
    lv_obj_set_size(g_media_pill, 114, 20);
    lv_obj_align(g_media_pill, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_bg_color(g_media_pill, g_applied_night_red ? lv_color_hex(0x1C0404) : lv_color_hex(0x0E182B), 0);
    lv_obj_set_style_bg_opa(g_media_pill, LV_OPA_90, 0);
    lv_obj_set_style_border_color(g_media_pill, wf_accent_col(), 0);
    lv_obj_set_style_border_width(g_media_pill, 1, 0);
    lv_obj_set_style_radius(g_media_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_media_pill, 0, 0);
    lv_obj_clear_flag(g_media_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_media_pill, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(g_media_pill, 8);
    lv_obj_add_event_cb(g_media_pill, comp_click_cb, LV_EVENT_SHORT_CLICKED,
                        (void *)(uintptr_t)WF_COMP_MEDIA);

    g_media_lbl = lv_label_create(g_media_pill);
    lv_obj_set_style_text_font(g_media_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_media_lbl, wf_text_col(), 0);
    lv_label_set_long_mode(g_media_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_size(g_media_lbl, 98, 15);
    lv_obj_set_style_text_align(g_media_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(g_media_lbl);
    lv_obj_clear_flag(g_media_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_media_pill, LV_OBJ_FLAG_HIDDEN);
}

/* ============================================================================== */
/* Shared Direct-RGB565 Mini Meteocon & Weather Pill Complication                 */
/* ============================================================================== */

static int16_t wf_temp_k_to_disp(int16_t k, bool metric) {
    int32_t c = (int32_t)k - 273;
    if (metric) {
        return (int16_t)c;
    }
    int32_t num = c * 9;
    return (int16_t)(((num >= 0) ? (num + 2) : (num - 2)) / 5 + 32);
}

/*
 * Compact 16x14 direct-RGB565 meteocon centered at (cx, cy).
 * Covers OpenWeather condition codes:
 *   200..299 Storm | 300..599 Rain | 600..699 Snow | 700..799 Fog/Mist
 *   800 Clear Sun  | 801..802 Partly Cloudy | 803..804 Overcast | !valid Muted Cloud
 */
static void draw_mini_meteocon(lv_draw_ctx_t *draw_ctx, int16_t cx, int16_t cy,
                               uint16_t code, bool valid) {
    if (!valid) {
        lv_color_t muted = g_applied_night_red ? lv_color_hex(0x661414) : lv_color_hex(0x4E5C78);
        fast_fill_rect(draw_ctx, (int16_t)(cx - 6), (int16_t)(cy - 1),
                       (int16_t)(cx + 6), (int16_t)(cy + 3), muted);
        draw_circle_dot(draw_ctx, (int16_t)(cx - 3), (int16_t)(cy - 1), 3,
                        muted, LV_OPA_COVER, 0, muted);
        draw_circle_dot(draw_ctx, (int16_t)(cx + 2), (int16_t)(cy - 2), 4,
                        muted, LV_OPA_COVER, 0, muted);
        return;
    }

    bool is_storm  = (code >= 200U && code < 300U);
    bool is_rain   = (code >= 300U && code < 600U);
    bool is_snow   = (code >= 600U && code < 700U);
    bool is_fog    = (code >= 700U && code < 800U);
    bool is_clear  = (code == 800U || code == 0U);
    bool is_partly = (code == 801U || code == 802U);

    if (is_clear) {
        lv_color_t sun = g_applied_night_red ? lv_color_hex(0xFF3333) : lv_color_hex(0xFFD54F);
        draw_circle_dot(draw_ctx, cx, cy, 4, sun, LV_OPA_COVER, 0, sun);
        /* 8 crisp radial sun rays */
        fast_draw_line(draw_ctx, cx, (int16_t)(cy - 6), cx, (int16_t)(cy - 7), 1, sun, LV_OPA_COVER);
        fast_draw_line(draw_ctx, cx, (int16_t)(cy + 6), cx, (int16_t)(cy + 7), 1, sun, LV_OPA_COVER);
        fast_draw_line(draw_ctx, (int16_t)(cx - 6), cy, (int16_t)(cx - 7), cy, 1, sun, LV_OPA_COVER);
        fast_draw_line(draw_ctx, (int16_t)(cx + 6), cy, (int16_t)(cx + 7), cy, 1, sun, LV_OPA_COVER);
        fast_draw_line(draw_ctx, (int16_t)(cx - 4), (int16_t)(cy - 4), (int16_t)(cx - 5), (int16_t)(cy - 5), 1, sun, LV_OPA_COVER);
        fast_draw_line(draw_ctx, (int16_t)(cx + 4), (int16_t)(cy - 4), (int16_t)(cx + 5), (int16_t)(cy - 5), 1, sun, LV_OPA_COVER);
        fast_draw_line(draw_ctx, (int16_t)(cx - 4), (int16_t)(cy + 4), (int16_t)(cx - 5), (int16_t)(cy + 5), 1, sun, LV_OPA_COVER);
        fast_draw_line(draw_ctx, (int16_t)(cx + 4), (int16_t)(cy + 4), (int16_t)(cx + 5), (int16_t)(cy + 5), 1, sun, LV_OPA_COVER);
        return;
    }

    if (is_partly) {
        lv_color_t sun = g_applied_night_red ? lv_color_hex(0xFF3333) : lv_color_hex(0xFFD54F);
        draw_circle_dot(draw_ctx, (int16_t)(cx - 3), (int16_t)(cy - 3), 4,
                        sun, LV_OPA_COVER, 0, sun);
    }

    /* Cloud body (shifted slightly up when rain/storm/snow/fog sits beneath) */
    int16_t cy0 = (is_storm || is_rain || is_snow || is_fog) ? (int16_t)(cy - 2) : (int16_t)(cy + 1);
    lv_color_t cld = g_applied_night_red
                         ? ((is_storm || is_rain) ? lv_color_hex(0x991C1C) : lv_color_hex(0xCC2828))
                         : ((is_storm || is_rain) ? lv_color_hex(0x8FA7C7)
                                                  : (is_fog ? lv_color_hex(0x90A4AE) : lv_color_hex(0xD4E0F2)));

    fast_fill_rect(draw_ctx, (int16_t)(cx - 6), (int16_t)(cy0 - 1),
                   (int16_t)(cx + 6), (int16_t)(cy0 + 2), cld);
    draw_circle_dot(draw_ctx, (int16_t)(cx - 4), cy0, 2, cld, LV_OPA_COVER, 0, cld);
    draw_circle_dot(draw_ctx, (int16_t)(cx + 5), cy0, 2, cld, LV_OPA_COVER, 0, cld);
    draw_circle_dot(draw_ctx, (int16_t)(cx - 2), (int16_t)(cy0 - 2), 3, cld, LV_OPA_COVER, 0, cld);
    draw_circle_dot(draw_ctx, (int16_t)(cx + 2), (int16_t)(cy0 - 3), 4, cld, LV_OPA_COVER, 0, cld);

    if (is_rain) {
        lv_color_t drop = g_applied_night_red ? lv_color_hex(0xFF3333) : lv_color_hex(0x00E5FF);
        for (int16_t d = -4; d <= 4; d += 4) {
            fast_draw_line(draw_ctx, (int16_t)(cx + d), (int16_t)(cy0 + 4),
                           (int16_t)(cx + d - 1), (int16_t)(cy0 + 7), 1, drop, LV_OPA_COVER);
        }
    } else if (is_storm) {
        lv_color_t drop = g_applied_night_red ? lv_color_hex(0xCC2222) : lv_color_hex(0x00E5FF);
        lv_color_t bolt = g_applied_night_red ? lv_color_hex(0xFF4040) : lv_color_hex(0xFFD54F);
        fast_draw_line(draw_ctx, (int16_t)(cx - 5), (int16_t)(cy0 + 4),
                       (int16_t)(cx - 6), (int16_t)(cy0 + 7), 1, drop, LV_OPA_COVER);
        fast_draw_line(draw_ctx, (int16_t)(cx + 5), (int16_t)(cy0 + 4),
                       (int16_t)(cx + 4), (int16_t)(cy0 + 7), 1, drop, LV_OPA_COVER);
        fast_draw_line(draw_ctx, (int16_t)(cx + 1), (int16_t)(cy0 + 2),
                       (int16_t)(cx - 1), (int16_t)(cy0 + 5), 2, bolt, LV_OPA_COVER);
        fast_draw_line(draw_ctx, (int16_t)(cx - 1), (int16_t)(cy0 + 5),
                       (int16_t)(cx + 1), (int16_t)(cy0 + 5), 1, bolt, LV_OPA_COVER);
        fast_draw_line(draw_ctx, (int16_t)(cx + 1), (int16_t)(cy0 + 5),
                       (int16_t)(cx - 1), (int16_t)(cy0 + 8), 1, bolt, LV_OPA_COVER);
    } else if (is_snow) {
        lv_color_t ice = g_applied_night_red ? lv_color_hex(0xFF4040) : lv_color_hex(0xB3E5FC);
        fast_fill_rect(draw_ctx, (int16_t)(cx - 5), (int16_t)(cy0 + 4), (int16_t)(cx - 4), (int16_t)(cy0 + 5), ice);
        fast_fill_rect(draw_ctx, (int16_t)(cx - 1), (int16_t)(cy0 + 6), (int16_t)(cx + 0), (int16_t)(cy0 + 7), ice);
        fast_fill_rect(draw_ctx, (int16_t)(cx + 4), (int16_t)(cy0 + 4), (int16_t)(cx + 5), (int16_t)(cy0 + 5), ice);
    } else if (is_fog) {
        lv_color_t mist = g_applied_night_red ? lv_color_hex(0x881A1A) : lv_color_hex(0x78909C);
        fast_hline(draw_ctx, (int16_t)(cx - 6), (int16_t)(cx + 5), (int16_t)(cy0 + 5), mist, LV_OPA_COVER);
        fast_hline(draw_ctx, (int16_t)(cx - 4), (int16_t)(cx + 6), (int16_t)(cy0 + 7), mist, LV_OPA_COVER);
    }
}

/* Draw centered [16px meteocon] + 4px gap + 16px live temp + crisp hollow degree ring */
static void draw_wx_icon_and_temp(lv_draw_ctx_t *draw_ctx, int16_t cx, int16_t cy) {
    char tbuf[8];
    if (g_wx.valid) {
        snprintf(tbuf, sizeof(tbuf), "%d", wf_temp_k_to_disp(g_wx.temp_k, g_wx_metric));
    } else {
        snprintf(tbuf, sizeof(tbuf), "--");
    }

    const lv_font_t *font = &lv_font_montserrat_16;
    lv_point_t tsz;
    lv_txt_get_size(&tsz, tbuf, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);

    int16_t icon_w = 16;
    int16_t gap = 4;
    int16_t deg_w = g_wx.valid ? 5 : 0;
    int16_t total_w = (int16_t)(icon_w + gap + tsz.x + deg_w);
    int16_t x0 = (int16_t)(cx - total_w / 2);

    draw_mini_meteocon(draw_ctx, (int16_t)(x0 + icon_w / 2), cy, g_wx.code, g_wx.valid);

    lv_color_t tcol = g_wx.valid
                          ? (g_applied_night_red ? wf_text_col() : lv_color_hex(0xE8EEF5))
                          : (g_applied_night_red ? wf_muted_col() : lv_color_hex(0x5A6A85));
    lv_draw_label_dsc_t ldsc;
    lv_draw_label_dsc_init(&ldsc);
    ldsc.font = font;
    ldsc.color = tcol;
    ldsc.align = LV_TEXT_ALIGN_LEFT;

    int16_t tx = (int16_t)(x0 + icon_w + gap);
    int16_t ty = (int16_t)(cy - tsz.y / 2);
    lv_area_t ta = {
        .x1 = tx,
        .y1 = ty,
        .x2 = (lv_coord_t)(tx + tsz.x + 2),
        .y2 = (lv_coord_t)(ty + tsz.y),
    };
    lv_draw_label(draw_ctx, &ldsc, &ta, tbuf, NULL);

    if (g_wx.valid) {
        draw_circle_dot(draw_ctx, (int16_t)(tx + tsz.x + 3), (int16_t)(ty + 4),
                        2, lv_color_black(), LV_OPA_TRANSP, 1, tcol);
    }
}

/* Pilot Option C Recessed Weather Sub-Dial: Icon + Live Temp over Color-Coded Hi / Lo */
static void pilot_wx_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area) return;

    int16_t cx = (int16_t)((obj->coords.x1 + obj->coords.x2) / 2);
    int16_t cy = (int16_t)((obj->coords.y1 + obj->coords.y2) / 2);

    /* Row 1: Meteocon + Live Temp */
    draw_wx_icon_and_temp(draw_ctx, cx, (int16_t)(cy - 7));

    /* Row 2: Color-coded Hi / Lo in 12px Montserrat */
    const lv_font_t *hfont = &lv_font_montserrat_12;
    lv_draw_label_dsc_t ldsc;
    lv_draw_label_dsc_init(&ldsc);
    ldsc.font = hfont;
    ldsc.align = LV_TEXT_ALIGN_LEFT;

    int16_t row2_y = (int16_t)(cy + 9);

    if (!g_wx.valid || g_wx.hi_k <= 0 || g_wx.lo_k <= 0) {
        const char *nd = "-- / --";
        lv_point_t sz;
        lv_txt_get_size(&sz, nd, hfont, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        ldsc.color = g_applied_night_red ? wf_muted_col() : lv_color_hex(0x5A6A85);
        lv_area_t a = {
            .x1 = (lv_coord_t)(cx - sz.x / 2),
            .y1 = (lv_coord_t)(row2_y - sz.y / 2),
            .x2 = (lv_coord_t)(cx + sz.x / 2 + 2),
            .y2 = (lv_coord_t)(row2_y + sz.y / 2 + 1),
        };
        lv_draw_label(draw_ctx, &ldsc, &a, nd, NULL);
        return;
    }

    char hi_s[8], lo_s[8];
    const char *sep = " / ";
    snprintf(hi_s, sizeof(hi_s), "%d", wf_temp_k_to_disp(g_wx.hi_k, g_wx_metric));
    snprintf(lo_s, sizeof(lo_s), "%d", wf_temp_k_to_disp(g_wx.lo_k, g_wx_metric));

    lv_point_t sz_hi, sz_sep, sz_lo;
    lv_txt_get_size(&sz_hi,  hi_s, hfont, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&sz_sep, sep,  hfont, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&sz_lo,  lo_s, hfont, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);

    int16_t total_w = (int16_t)(sz_hi.x + sz_sep.x + sz_lo.x);
    int16_t x0 = (int16_t)(cx - total_w / 2);
    int16_t y0 = (int16_t)(row2_y - sz_hi.y / 2);

    ldsc.color = g_applied_night_red ? lv_color_hex(0xFF4040) : lv_color_hex(0xFFB74D); /* Warm Amber High */
    lv_area_t a_hi = { x0, y0, (lv_coord_t)(x0 + sz_hi.x + 2), (lv_coord_t)(y0 + sz_hi.y) };
    lv_draw_label(draw_ctx, &ldsc, &a_hi, hi_s, NULL);

    ldsc.color = g_applied_night_red ? lv_color_hex(0x771616) : lv_color_hex(0x546E7A); /* Muted Slash */
    int16_t x1 = (int16_t)(x0 + sz_hi.x);
    lv_area_t a_sep = { x1, y0, (lv_coord_t)(x1 + sz_sep.x + 2), (lv_coord_t)(y0 + sz_sep.y) };
    lv_draw_label(draw_ctx, &ldsc, &a_sep, sep, NULL);

    ldsc.color = g_applied_night_red ? lv_color_hex(0xBB2222) : lv_color_hex(0x64B5F6); /* Cool Sky Low */
    int16_t x2 = (int16_t)(x1 + sz_sep.x);
    lv_area_t a_lo = { x2, y0, (lv_coord_t)(x2 + sz_lo.x + 2), (lv_coord_t)(y0 + sz_lo.y) };
    lv_draw_label(draw_ctx, &ldsc, &a_lo, lo_s, NULL);
}

/* Orbital Compact Aerospace Pill: Live Meteocon + 16px Temp Only (No Hi/Lo for max legibility) */
static void orbital_wx_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx || !draw_ctx->buf || !draw_ctx->clip_area) return;

    int16_t cx = (int16_t)((obj->coords.x1 + obj->coords.x2) / 2);
    int16_t cy = (int16_t)((obj->coords.y1 + obj->coords.y2) / 2);
    draw_wx_icon_and_temp(draw_ctx, cx, cy);
}

/* ============================================================================== */
/* FACE 0: PILOT (Authentic Aviation Dial + Flieger Sword Hands + Super-LumiNova) */
/* ============================================================================== */

static void pilot_hands_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx) return;

    int16_t cx = (int16_t)(obj->coords.x1 + 120);
    int16_t cy = (int16_t)(obj->coords.y1 + 120);

    int h_deg10 = ((g_hour % 12) * 300) + (g_min * 5);
    int m_deg10 = (g_min * 60) + g_sec;

    /* Hour sword hand */
    draw_pilot_sword_hand(draw_ctx, cx, cy, h_deg10, 62, 16, 7,
                          g_applied_night_red ? lv_color_hex(0x991111) : wf_accent_col(),
                          g_applied_night_red ? lv_color_hex(0xFF3333) : lv_color_hex(0xDCFFF0));

    /* Minute sword hand */
    draw_pilot_sword_hand(draw_ctx, cx, cy, m_deg10, 92, 18, 5,
                          g_applied_night_red ? lv_color_hex(0xCC2222) : lv_color_hex(0xD8E2F0),
                          g_applied_night_red ? lv_color_hex(0xFF4444) : lv_color_hex(0xE8FFF4));

    /* Aviation-red lollipop second hand */
    draw_second_hand(draw_ctx, cx, cy, g_sec, 108, 24,
                     g_applied_night_red ? lv_color_hex(0xFF1A1A) : lv_color_hex(0xFF2A44),
                     76, 4, g_applied_night_red ? lv_color_hex(0xFF5555) : lv_color_hex(0xFFF3E0));

    /* Layered machined center pinion */
    draw_circle_dot(draw_ctx, cx, cy, 7, g_applied_night_red ? lv_color_hex(0x2A0606) : lv_color_hex(0x1E2536),
                    LV_OPA_COVER, 1, g_applied_night_red ? lv_color_hex(0xAA2222) : lv_color_hex(0x90A4AE));
    draw_circle_dot(draw_ctx, cx, cy, 4, g_applied_night_red ? lv_color_hex(0xFF3333) : lv_color_hex(0xE0E8F0),
                    LV_OPA_COVER, 0, lv_color_black());
    draw_circle_dot(draw_ctx, cx, cy, 1, wf_accent_col(), LV_OPA_COVER, 0, lv_color_black());
}

static void pilot_bg_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx) return;

    /* Zero-cost 32-bit vertical depth gradient backdrop (#121C32 -> #050811) */
    dial_grad_fill(draw_ctx, obj, g_dial_grad);

    int16_t cx = (int16_t)(obj->coords.x1 + 120);
    int16_t cy = (int16_t)(obj->coords.y1 + 120);
    const lv_area_t *clip = draw_ctx->clip_area;

    /* Recessed circular 6 o'clock battery subdial well (clip-culled: only draws on bottom strip) */
    draw_circle_dot(draw_ctx, cx, cy + 60, 26,
                    g_applied_night_red ? lv_color_hex(0x100202) : lv_color_hex(0x060A14),
                    LV_OPA_COVER, 1, wf_border_col(0x243450));

    /* 60 minute ticks + 12 bold hour ticks (direct RGB565 integer Bresenham!) */
    for (int i = 1; i < 60; i++) {
        int16_t s = fast_sin60_q14(i);
        int16_t c = fast_cos60_q14(i);
        bool major = (i % 5 == 0);
        bool cardinal = (i % 15 == 0);

        int16_t r_out = 117;
        int16_t r_in = cardinal ? 105 : (major ? 107 : 112);

        int16_t x1 = (int16_t)(cx + q14_mul(r_out, s));
        int16_t y1 = (int16_t)(cy - q14_mul(r_out, c));
        int16_t x2 = (int16_t)(cx + q14_mul(r_in, s));
        int16_t y2 = (int16_t)(cy - q14_mul(r_in, c));

        int16_t w = cardinal ? 3 : (major ? 2 : 1);
        lv_color_t col = g_applied_night_red
                             ? (cardinal ? lv_color_hex(0xFF4040)
                                         : (major ? lv_color_hex(0xCC2828) : lv_color_hex(0x551212)))
                             : (cardinal ? lv_color_hex(0xDCFFF0)
                                         : (major ? lv_color_hex(0xE8EEF5) : lv_color_hex(0x4E5C78)));
        fast_draw_line(draw_ctx, x1, y1, x2, y2, w, col, LV_OPA_COVER);
    }

    /* Classic Pilot 12 o'clock luminous triangle + subtle lume halo + flanking dots (top strip only) */
    if (!clip || (cy - 104 >= clip->y1 && cy - 120 <= clip->y2)) {
        lv_color_t lume = g_applied_night_red ? lv_color_hex(0xFF3333) : lv_color_hex(0xDCFFF0);
        if (!g_wf_sliding) {
            lv_point_t halo[3] = {
                { (lv_coord_t)cx,       (lv_coord_t)(cy - 119) },
                { (lv_coord_t)(cx - 9), (lv_coord_t)(cy - 105) },
                { (lv_coord_t)(cx + 9), (lv_coord_t)(cy - 105) },
            };
            draw_filled_poly(draw_ctx, halo, 3, lume, LV_OPA_20);
        }

        lv_point_t tri[3] = {
            { (lv_coord_t)cx,       (lv_coord_t)(cy - 117) },
            { (lv_coord_t)(cx - 7), (lv_coord_t)(cy - 107) },
            { (lv_coord_t)(cx + 7), (lv_coord_t)(cy - 107) },
        };
        draw_filled_poly(draw_ctx, tri, 3, lume, LV_OPA_COVER);
        draw_circle_dot(draw_ctx, cx - 12, cy - 112, 2, lume, LV_OPA_COVER, 0, lv_color_black());
        draw_circle_dot(draw_ctx, cx + 12, cy - 112, 2, lume, LV_OPA_COVER, 0, lv_color_black());
    }

    /* Direct-drawn 12 hour numerals (eliminates 12 lv_label widgets -> 48 redraws/frame!) */
    static const int8_t hour_ofs[12][2] = {
        {   0, -93 }, {  47, -81 }, {  81, -47 }, {  92,   0 },
        {  81,  47 }, {  47,  81 }, {   0,  94 }, { -47,  81 },
        { -81,  47 }, { -92,   0 }, { -82, -48 }, { -47, -81 },
    };
    static const char *const hour_labels[12] = {
        "12", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11"
    };
    lv_draw_label_dsc_t tdsc;
    lv_draw_label_dsc_init(&tdsc);
    tdsc.font = &lv_font_montserrat_20;
    tdsc.color = wf_text_col();
    tdsc.align = LV_TEXT_ALIGN_CENTER;

    for (int i = 0; i < 12; i++) {
        int16_t nx = (int16_t)(cx + hour_ofs[i][0]);
        int16_t ny = (int16_t)(cy + hour_ofs[i][1]);
        if (clip && (ny + 12 < clip->y1 || ny - 12 > clip->y2 ||
                     nx + 16 < clip->x1 || nx - 16 > clip->x2)) {
            continue;
        }
        lv_area_t ta = {
            .x1 = (lv_coord_t)(nx - 16),
            .y1 = (lv_coord_t)(ny - 11),
            .x2 = (lv_coord_t)(nx + 16),
            .y2 = (lv_coord_t)(ny + 11),
        };
        lv_draw_label(draw_ctx, &tdsc, &ta, hour_labels[i], NULL);
    }
}

static void build_face_pilot(lv_obj_t *parent) {
    /* Zero-cost 32-bit vertical gradient backdrop (COVER_CHECK tells LVGL we paint all pixels) */
    build_grad_lut(g_dial_grad,
                   g_applied_night_red ? 0x160202 : 0x121C32,
                   g_applied_night_red ? 0x040000 : 0x050811);
    lv_obj_t *bg = lv_obj_create(parent);
    lv_obj_set_size(bg, 240, 240);
    lv_obj_center(bg);
    lv_obj_set_style_bg_opa(bg, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(bg, 0, 0);
    lv_obj_set_style_border_width(bg, 0, 0);
    lv_obj_set_style_pad_all(bg, 0, 0);
    lv_obj_clear_flag(bg, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(bg, cover_always_cb, LV_EVENT_COVER_CHECK, NULL);
    lv_obj_add_event_cb(bg, pilot_bg_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    /* Day of Week (9 o'clock, tracked uppercase) */
    g_p_dotw = lv_label_create(parent);
    lv_obj_set_style_text_font(g_p_dotw, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_letter_space(g_p_dotw, 1, 0);
    lv_obj_set_style_text_color(g_p_dotw, g_applied_night_red ? lv_color_hex(0xFF3333) : lv_color_hex(0x00E676), 0);
    lv_obj_align(g_p_dotw, LV_ALIGN_CENTER, -56, 0);
    lv_obj_clear_flag(g_p_dotw, LV_OBJ_FLAG_CLICKABLE);

    /* Month & Beveled Date Aperture (3 o'clock) */
    g_p_month = lv_label_create(parent);
    lv_obj_set_style_text_font(g_p_month, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_p_month, 1, 0);
    lv_obj_set_style_text_color(g_p_month, wf_muted_col(), 0);
    lv_obj_align(g_p_month, LV_ALIGN_CENTER, 54, -19);
    lv_obj_clear_flag(g_p_month, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *date_box = lv_obj_create(parent);
    lv_obj_set_size(date_box, 28, 22);
    lv_obj_align(date_box, LV_ALIGN_CENTER, 54, 0);
    lv_obj_set_style_bg_color(date_box, g_applied_night_red ? lv_color_hex(0x100202) : lv_color_hex(0x070B14), 0);
    lv_obj_set_style_bg_grad_color(date_box, g_applied_night_red ? lv_color_hex(0x1E0404) : lv_color_hex(0x131D30), 0);
    lv_obj_set_style_bg_grad_dir(date_box, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_border_color(date_box, g_applied_night_red ? wf_accent_col() : lv_color_hex(0x00E676), 0);
    lv_obj_set_style_border_width(date_box, 1, 0);
    lv_obj_set_style_outline_color(date_box, wf_border_col(0x2B3E5E), 0);
    lv_obj_set_style_outline_width(date_box, 1, 0);
    lv_obj_set_style_outline_pad(date_box, 1, 0);
    lv_obj_set_style_pad_all(date_box, 0, 0);
    lv_obj_set_style_radius(date_box, 4, 0);
    lv_obj_clear_flag(date_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(date_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(date_box, 10);
    lv_obj_add_event_cb(date_box, comp_click_cb, LV_EVENT_SHORT_CLICKED,
                        (void *)(uintptr_t)WF_COMP_CALENDAR);

    g_p_date_num = lv_label_create(date_box);
    lv_obj_set_style_text_font(g_p_date_num, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_p_date_num, wf_text_col(), 0);
    lv_obj_center(g_p_date_num);
    lv_obj_clear_flag(g_p_date_num, LV_OBJ_FLAG_CLICKABLE);

    /* Recessed 12 o'clock Weather Sub-Dial Pill (tappable -> Weather applet) */
    g_p_wx_pill = lv_obj_create(parent);
    lv_obj_set_size(g_p_wx_pill, 88, 36);
    lv_obj_align(g_p_wx_pill, LV_ALIGN_CENTER, 0, -54);
    lv_obj_set_style_bg_color(g_p_wx_pill, g_applied_night_red ? lv_color_hex(0x120202) : lv_color_hex(0x060A14), 0);
    lv_obj_set_style_bg_opa(g_p_wx_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_p_wx_pill, wf_border_col(0x243450), 0);
    lv_obj_set_style_border_width(g_p_wx_pill, 1, 0);
    lv_obj_set_style_radius(g_p_wx_pill, 14, 0);
    lv_obj_set_style_pad_all(g_p_wx_pill, 0, 0);
    lv_obj_clear_flag(g_p_wx_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_p_wx_pill, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(g_p_wx_pill, 6);
    lv_obj_add_event_cb(g_p_wx_pill, comp_click_cb, LV_EVENT_SHORT_CLICKED,
                        (void *)(uintptr_t)WF_COMP_WEATHER);
    lv_obj_add_event_cb(g_p_wx_pill, pilot_wx_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    /* Subdial Steps (tappable -> Activity tile) & BLE Icon Status */
    g_p_steps = lv_label_create(parent);
    lv_obj_set_style_text_font(g_p_steps, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_p_steps, wf_accent_col(), 0);
    lv_obj_align(g_p_steps, LV_ALIGN_CENTER, 0, -24);
    lv_obj_add_flag(g_p_steps, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(g_p_steps, 10);
    lv_obj_add_event_cb(g_p_steps, comp_click_cb, LV_EVENT_SHORT_CLICKED,
                        (void *)(uintptr_t)WF_COMP_STEPS);

    g_p_ble = lv_label_create(parent);
    lv_obj_set_style_text_font(g_p_ble, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_p_ble, wf_muted_col(), 0);
    lv_obj_align(g_p_ble, LV_ALIGN_CENTER, 0, 22);
    lv_obj_clear_flag(g_p_ble, LV_OBJ_FLAG_CLICKABLE);

    /* Tappable Battery Gauge inside Recessed 6 o'clock Subdial Well */
    build_tappable_battery(parent, 0, 60, &lv_font_montserrat_14);
    build_tappable_hr(parent, -56, 19, false);
    build_shared_overlays(parent, 38);

    /* Top transparent vector hands layer (non-clickable so taps pass through to battery!) */
    g_canvas_layer = lv_obj_create(parent);
    lv_obj_set_size(g_canvas_layer, 240, 240);
    lv_obj_center(g_canvas_layer);
    lv_obj_set_style_bg_opa(g_canvas_layer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_canvas_layer, 0, 0);
    lv_obj_set_style_pad_all(g_canvas_layer, 0, 0);
    lv_obj_clear_flag(g_canvas_layer, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_canvas_layer, pilot_hands_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
}

/* ============================================================================== */
/* FACE 1: DIGITAL (Garmin/Ultra Bezel Arcs + 53px Tabular DIN Hero Clock)        */
/* ============================================================================== */

static void digital_bg_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx) return;

    /* Zero-cost 32-bit vertical depth gradient backdrop (#101A30 -> #050912) */
    dial_grad_fill(draw_ctx, obj, g_dial_grad);

    int16_t cx = (int16_t)(obj->coords.x1 + 120);
    int16_t cy = (int16_t)(obj->coords.y1 + 120);
    lv_point_t center = { (lv_coord_t)cx, (lv_coord_t)cy };
    const lv_area_t *clip = draw_ctx->clip_area;

    /* Skip arc rasterization completely on strips outside the side-arc vertical band (y: cy-82..cy+82) */
    if (clip && (clip->y2 < cy - 86 || clip->y1 > cy + 86)) {
        return;
    }

    lv_draw_arc_dsc_t adsc;
    lv_draw_arc_dsc_init(&adsc);
    adsc.opa = LV_OPA_COVER;
    adsc.width = 6;
    adsc.rounded = 1;

    /* 1. Left Bezel Arc: Steps Goal Progress (135 deg -> 225 deg, r = 113, width 6) */
    adsc.color = g_applied_night_red ? lv_color_hex(0x2A0808) : lv_color_hex(0x132238);
    lv_draw_arc(draw_ctx, &adsc, &center, 113, 135, 225);

    uint32_t step_pct = (g_goal > 0) ? ((g_steps * 100U) / g_goal) : 0U;
    if (step_pct > 100U) step_pct = 100U;
    if (step_pct > 0U) {
        uint16_t step_end = (uint16_t)(135U + (step_pct * 90U) / 100U);
        adsc.color = wf_accent_col();
        lv_draw_arc(draw_ctx, &adsc, &center, 113, 135, step_end);
    }
    draw_arc_scale_ticks(draw_ctx, cx, cy, 108, 116, 135, 90, 4, lv_color_hex(0x050912));

    /* 2. Right Bezel Arc: Battery Level (315 deg -> 45 deg, r = 113, width 6, fills upward) */
    adsc.color = g_applied_night_red ? lv_color_hex(0x2A0808) : lv_color_hex(0x132238);
    lv_draw_arc(draw_ctx, &adsc, &center, 113, 315, 45);

    int bp = (g_batt_pct < 0) ? 0 : (g_batt_pct > 100 ? 100 : g_batt_pct);
    if (bp > 0) {
        uint16_t span = (uint16_t)((bp * 90) / 100);
        if (span < 1U) span = 1U;
        uint16_t start_ang = (uint16_t)((45 + 360 - span) % 360);
        adsc.color = g_applied_night_red ? lv_color_hex(0xCC2020) : battery_color_for(bp, g_charging);
        lv_draw_arc(draw_ctx, &adsc, &center, 113, start_ang, 45);
    }
    draw_arc_scale_ticks(draw_ctx, cx, cy, 108, 116, 315, 90, 4, lv_color_hex(0x050912));
}

static void build_face_digital(lv_obj_t *parent) {
    /* Zero-cost 32-bit vertical depth gradient backdrop */
    build_grad_lut(g_dial_grad,
                   g_applied_night_red ? 0x160202 : 0x101A30,
                   g_applied_night_red ? 0x040000 : 0x050912);
    g_d_bg = lv_obj_create(parent);
    lv_obj_set_size(g_d_bg, 240, 240);
    lv_obj_center(g_d_bg);
    lv_obj_set_style_bg_opa(g_d_bg, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(g_d_bg, 0, 0);
    lv_obj_set_style_border_width(g_d_bg, 0, 0);
    lv_obj_set_style_pad_all(g_d_bg, 0, 0);
    lv_obj_clear_flag(g_d_bg, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_d_bg, cover_always_cb, LV_EVENT_COVER_CHECK, NULL);
    lv_obj_add_event_cb(g_d_bg, digital_bg_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    /* Top Beveled Calendar Pill ("SUN  NOV 29", tappable -> Calendar applet) */
    lv_obj_t *cal_pill = lv_obj_create(parent);
    lv_obj_set_size(cal_pill, 134, 24);
    lv_obj_align(cal_pill, LV_ALIGN_CENTER, 0, -72);
    lv_obj_set_style_bg_color(cal_pill, g_applied_night_red ? lv_color_hex(0x1E0404) : lv_color_hex(0x18233A), 0);
    lv_obj_set_style_bg_grad_color(cal_pill, g_applied_night_red ? lv_color_hex(0x0E0202) : lv_color_hex(0x0E1526), 0);
    lv_obj_set_style_bg_grad_dir(cal_pill, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(cal_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(cal_pill, wf_border_col(0x2E4B73), 0);
    lv_obj_set_style_border_width(cal_pill, 1, 0);
    lv_obj_set_style_radius(cal_pill, 12, 0);
    lv_obj_set_style_pad_all(cal_pill, 0, 0);
    lv_obj_clear_flag(cal_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(cal_pill, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(cal_pill, 8);
    lv_obj_add_event_cb(cal_pill, comp_click_cb, LV_EVENT_SHORT_CLICKED,
                        (void *)(uintptr_t)WF_COMP_CALENDAR);

    g_d_calendar = lv_label_create(cal_pill);
    lv_obj_set_style_text_font(g_d_calendar, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_d_calendar, 1, 0);
    lv_obj_set_style_text_color(g_d_calendar, wf_accent_col(), 0);
    lv_obj_center(g_d_calendar);
    lv_obj_clear_flag(g_d_calendar, LV_OBJ_FLAG_CLICKABLE);

    /* Massive 53px Tabular DIN Hero Clock ("12:48" - zero horizontal jitter!) */
    g_d_time_hm = lv_label_create(parent);
    lv_obj_set_style_text_font(g_d_time_hm, &font_din_58, 0);
    lv_obj_set_style_text_color(g_d_time_hm, wf_text_col(), 0);
    lv_obj_align(g_d_time_hm, LV_ALIGN_CENTER, 0, -16);
    lv_obj_clear_flag(g_d_time_hm, LV_OBJ_FLAG_CLICKABLE);

    /* Centered Seconds + AM/PM Strip flanked by thin tactical rules */
    lv_obj_t *rule_l = lv_obj_create(parent);
    lv_obj_set_size(rule_l, 34, 1);
    lv_obj_align(rule_l, LV_ALIGN_CENTER, -54, 24);
    lv_obj_set_style_bg_color(rule_l, wf_border_col(0x243654), 0);
    lv_obj_set_style_border_width(rule_l, 0, 0);
    lv_obj_clear_flag(rule_l, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *rule_r = lv_obj_create(parent);
    lv_obj_set_size(rule_r, 34, 1);
    lv_obj_align(rule_r, LV_ALIGN_CENTER, 54, 24);
    lv_obj_set_style_bg_color(rule_r, wf_border_col(0x243654), 0);
    lv_obj_set_style_border_width(rule_r, 0, 0);
    lv_obj_clear_flag(rule_r, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_d_ampm = lv_label_create(parent);
    lv_obj_set_style_text_font(g_d_ampm, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_d_ampm, 1, 0);
    lv_obj_set_style_text_color(g_d_ampm, g_applied_night_red ? lv_color_hex(0xCC2222) : lv_color_hex(0xFFB300), 0);
    lv_obj_align(g_d_ampm, LV_ALIGN_CENTER, -16, 24);
    lv_obj_clear_flag(g_d_ampm, LV_OBJ_FLAG_CLICKABLE);

    g_d_time_sec = lv_label_create(parent);
    lv_obj_set_style_text_font(g_d_time_sec, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_d_time_sec, wf_accent_col(), 0);
    lv_obj_align(g_d_time_sec, LV_ALIGN_CENTER, 16, 24);
    lv_obj_clear_flag(g_d_time_sec, LV_OBJ_FLAG_CLICKABLE);

    /* Lower Left Metric: Steps (tappable -> Activity tile) */
    lv_obj_t *st_dot = lv_obj_create(parent);
    lv_obj_set_size(st_dot, 6, 6);
    lv_obj_align(st_dot, LV_ALIGN_CENTER, -68, 50);
    lv_obj_set_style_radius(st_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(st_dot, wf_accent_col(), 0);
    lv_obj_set_style_border_width(st_dot, 0, 0);
    lv_obj_clear_flag(st_dot, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *st_hdr = lv_label_create(parent);
    lv_label_set_text(st_hdr, "STEPS");
    lv_obj_set_style_text_font(st_hdr, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(st_hdr, 1, 0);
    lv_obj_set_style_text_color(st_hdr, wf_muted_col(), 0);
    lv_obj_align(st_hdr, LV_ALIGN_CENTER, -38, 50);
    lv_obj_clear_flag(st_hdr, LV_OBJ_FLAG_CLICKABLE);

    g_d_steps_val = lv_label_create(parent);
    lv_obj_set_style_text_font(g_d_steps_val, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(g_d_steps_val, wf_text_col(), 0);
    lv_obj_align(g_d_steps_val, LV_ALIGN_CENTER, -44, 68);
    lv_obj_add_flag(g_d_steps_val, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(g_d_steps_val, 14);
    lv_obj_add_event_cb(g_d_steps_val, comp_click_cb, LV_EVENT_SHORT_CLICKED,
                        (void *)(uintptr_t)WF_COMP_STEPS);

    /* Subtle Vertical Center Divider between Steps & Power */
    lv_obj_t *v_div = lv_obj_create(parent);
    lv_obj_set_size(v_div, 1, 30);
    lv_obj_align(v_div, LV_ALIGN_CENTER, 0, 58);
    lv_obj_set_style_bg_color(v_div, wf_border_col(0x22334F), 0);
    lv_obj_set_style_border_width(v_div, 0, 0);
    lv_obj_clear_flag(v_div, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    /* Lower Right Metric: Tappable Battery (paired with Right Bezel Arc) */
    lv_obj_t *bt_hdr = lv_label_create(parent);
    lv_label_set_text(bt_hdr, "POWER");
    lv_obj_set_style_text_font(bt_hdr, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(bt_hdr, 1, 0);
    lv_obj_set_style_text_color(bt_hdr, wf_muted_col(), 0);
    lv_obj_align(bt_hdr, LV_ALIGN_CENTER, 44, 50);
    lv_obj_clear_flag(bt_hdr, LV_OBJ_FLAG_CLICKABLE);

    build_tappable_battery(parent, 44, 68, &lv_font_montserrat_16);

    /* Bottom BLE Sync Pill */
    g_d_ble_pill = lv_obj_create(parent);
    lv_obj_set_size(g_d_ble_pill, 78, 19);
    lv_obj_align(g_d_ble_pill, LV_ALIGN_CENTER, 0, 94);
    lv_obj_set_style_bg_color(g_d_ble_pill, g_applied_night_red ? lv_color_hex(0x160202) : lv_color_hex(0x101828), 0);
    lv_obj_set_style_bg_opa(g_d_ble_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_d_ble_pill, 1, 0);
    lv_obj_set_style_border_color(g_d_ble_pill, wf_border_col(0x263856), 0);
    lv_obj_set_style_radius(g_d_ble_pill, 10, 0);
    lv_obj_set_style_pad_all(g_d_ble_pill, 0, 0);
    lv_obj_clear_flag(g_d_ble_pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    g_d_ble_lbl = lv_label_create(g_d_ble_pill);
    lv_obj_set_style_text_font(g_d_ble_lbl, &lv_font_montserrat_12, 0);
    lv_obj_center(g_d_ble_lbl);

    build_shared_overlays(parent, -50);
    if (g_applied_dual_tz == 0) {
        build_tappable_hr(parent, 0, -50, true);
    } else {
        if (g_dual_tz_lbl) {
            lv_obj_align(g_dual_tz_lbl, LV_ALIGN_CENTER, -38, -50);
        }
        build_tappable_hr(parent, 44, -50, false);
    }
}

/* ============================================================================== */
/* FACE 2: ORBITAL (Radical Showcase: 3 Live Telemetry Arcs + 3D Dauphine Hands)  */
/* ============================================================================== */

static void orbital_bg_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx) return;

    /* Zero-cost 32-bit vertical depth gradient backdrop (#0F172B -> #040710) */
    dial_grad_fill(draw_ctx, obj, g_dial_grad);

    lv_point_t center = {
        .x = (lv_coord_t)(obj->coords.x1 + 120),
        .y = (lv_coord_t)(obj->coords.y1 + 120),
    };
    const lv_area_t *clip = draw_ctx->clip_area;

    lv_draw_arc_dsc_t adsc;
    lv_draw_arc_dsc_init(&adsc);
    adsc.opa = LV_OPA_COVER;

    /* 1 & 2. Left Steps Arc + Right Battery Arc (skip on top/bottom strips outside y: cy-86..cy+86) */
    if (!clip || (clip->y2 >= center.y - 86 && clip->y1 <= center.y + 86)) {
        lv_color_t trk = g_applied_night_red ? lv_color_hex(0x2A0808) : lv_color_hex(0x122238);
        lv_color_t cut = g_applied_night_red ? lv_color_hex(0x040000) : lv_color_hex(0x040710);
        adsc.width = 6;
        adsc.rounded = 1;
        adsc.color = trk;
        lv_draw_arc(draw_ctx, &adsc, &center, 107, 130, 230);

        uint32_t step_pct = (g_goal > 0) ? ((g_steps * 100U) / g_goal) : 0U;
        if (step_pct > 100U) step_pct = 100U;
        if (step_pct > 0U) {
            uint16_t step_end = (uint16_t)(130U + (step_pct * 100U) / 100U);
            adsc.color = g_applied_night_red ? wf_accent_col() : lv_color_hex(0x00E676);
            lv_draw_arc(draw_ctx, &adsc, &center, 107, 130, step_end);
        }
        draw_arc_scale_ticks(draw_ctx, center.x, center.y, 102, 110, 130, 100, 4, cut);

        adsc.color = trk;
        lv_draw_arc(draw_ctx, &adsc, &center, 107, 310, 50);

        int bp = (g_batt_pct < 0) ? 0 : (g_batt_pct > 100 ? 100 : g_batt_pct);
        if (bp > 0) {
            uint16_t start_ang = (uint16_t)((50 + 360 - bp) % 360);
            adsc.color = battery_color_for(bp, g_charging);
            lv_draw_arc(draw_ctx, &adsc, &center, 107, start_ang, 50);
        }
        draw_arc_scale_ticks(draw_ctx, center.x, center.y, 102, 110, 310, 100, 4, cut);
    }

    /* 4. Inner Precision Chapter Ring Ticks (direct RGB565 integer Bresenham) */
    for (int i = 0; i < 60; i++) {
        int16_t s = fast_sin60_q14(i);
        int16_t c = fast_cos60_q14(i);
        bool cardinal = (i % 15 == 0);
        bool hour_mk = (i % 5 == 0);

        int16_t r_out = 92;
        int16_t r_in = cardinal ? 80 : (hour_mk ? 85 : 89);

        int16_t x1 = (int16_t)(center.x + q14_mul(r_out, s));
        int16_t y1 = (int16_t)(center.y - q14_mul(r_out, c));
        int16_t x2 = (int16_t)(center.x + q14_mul(r_in, s));
        int16_t y2 = (int16_t)(center.y - q14_mul(r_in, c));

        int16_t w = cardinal ? 3 : (hour_mk ? 2 : 1);
        lv_color_t col = cardinal ? wf_accent_col()
                       : (hour_mk ? (g_applied_night_red ? lv_color_hex(0x992020) : lv_color_hex(0xB0C4DE))
                                  : (g_applied_night_red ? lv_color_hex(0x3D0A0A) : lv_color_hex(0x2A3B5C)));
        fast_draw_line(draw_ctx, x1, y1, x2, y2, w, col, LV_OPA_COVER);
    }

    /* 12 o'clock glowing diamond index */
    lv_point_t d12[4] = {
        { center.x,                   (lv_coord_t)(center.y - 98) },
        { (lv_coord_t)(center.x + 5), (lv_coord_t)(center.y - 91) },
        { center.x,                   (lv_coord_t)(center.y - 84) },
        { (lv_coord_t)(center.x - 5), (lv_coord_t)(center.y - 91) },
    };
    draw_filled_poly(draw_ctx, d12, 4, wf_accent_col(), LV_OPA_COVER);
}

static void orbital_hands_draw_cb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx) return;

    int16_t cx = (int16_t)(obj->coords.x1 + 120);
    int16_t cy = (int16_t)(obj->coords.y1 + 120);

    /* Outer Live Seconds Telemetry Sweep Arc (r = 117, 12 o'clock = 270 deg) on dynamic layer */
    if (g_sec > 0) {
        lv_point_t center = { (lv_coord_t)cx, (lv_coord_t)cy };
        lv_draw_arc_dsc_t adsc;
        lv_draw_arc_dsc_init(&adsc);
        adsc.opa = LV_OPA_COVER;
        adsc.width = 3;
        adsc.rounded = 1;
        adsc.color = wf_accent_col();
        uint16_t end_ang = (uint16_t)((270 + g_sec * 6) % 360);
        lv_draw_arc(draw_ctx, &adsc, &center, 117, 270, end_ang);
    }

    int h_deg10 = ((g_hour % 12) * 300) + (g_min * 5);
    int m_deg10 = (g_min * 60) + g_sec;

    /* 3D Faceted Dauphine Hour Hand */
    draw_dauphine_hand(draw_ctx, cx, cy, h_deg10, 54, 15, 7,
                       g_applied_night_red ? lv_color_hex(0xFF3333) : lv_color_hex(0xF2F7FF),
                       g_applied_night_red ? lv_color_hex(0x881414) : lv_color_hex(0x4F658A));

    /* 3D Faceted Dauphine Minute Hand */
    draw_dauphine_hand(draw_ctx, cx, cy, m_deg10, 82, 18, 5,
                       g_applied_night_red ? lv_color_hex(0xFF4444) : lv_color_hex(0xFFFFFF),
                       g_applied_night_red ? lv_color_hex(0x991818) : lv_color_hex(0x5E78A3));

    /* Precision Second Hand + Leading Orbital Pip on outer ring */
    draw_second_hand(draw_ctx, cx, cy, g_sec, 90, 22,
                     g_applied_night_red ? lv_color_hex(0xFF1A1A) : lv_color_hex(0xFF5722), 0, 0, lv_color_black());

    int16_t pip_x = (int16_t)(cx + q14_mul(115, fast_sin60_q14(g_sec)));
    int16_t pip_y = (int16_t)(cy - q14_mul(115, fast_cos60_q14(g_sec)));
    draw_circle_dot(draw_ctx, pip_x, pip_y, 3, wf_text_col(), LV_OPA_COVER, 1, wf_accent_col());

    /* Machined Multi-Ring Center Jewel Pinion */
    draw_circle_dot(draw_ctx, cx, cy, 8, g_applied_night_red ? lv_color_hex(0x240404) : lv_color_hex(0x0B1324),
                    LV_OPA_COVER, 2, g_applied_night_red ? lv_color_hex(0xAA2222) : lv_color_hex(0x8FA8CC));
    draw_circle_dot(draw_ctx, cx, cy, 3, wf_accent_col(), LV_OPA_COVER, 0, lv_color_black());
}

static void build_face_orbital(lv_obj_t *parent) {
    /* Zero-cost 32-bit vertical depth gradient aerospace backdrop */
    build_grad_lut(g_dial_grad,
                   g_applied_night_red ? 0x160202 : 0x0F172B,
                   g_applied_night_red ? 0x040000 : 0x040710);
    g_o_bg = lv_obj_create(parent);
    lv_obj_set_size(g_o_bg, 240, 240);
    lv_obj_center(g_o_bg);
    lv_obj_set_style_bg_opa(g_o_bg, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(g_o_bg, 0, 0);
    lv_obj_set_style_border_width(g_o_bg, 0, 0);
    lv_obj_set_style_pad_all(g_o_bg, 0, 0);
    lv_obj_clear_flag(g_o_bg, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_o_bg, cover_always_cb, LV_EVENT_COVER_CHECK, NULL);
    lv_obj_add_event_cb(g_o_bg, orbital_bg_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    /* Top Beveled Recessed Date Aperture ("SUN NOV 29", tappable -> Calendar applet) */
    lv_obj_t *date_pill = lv_obj_create(parent);
    lv_obj_set_size(date_pill, 94, 18);
    lv_obj_align(date_pill, LV_ALIGN_CENTER, 0, -59);
    lv_obj_set_style_bg_color(date_pill, g_applied_night_red ? lv_color_hex(0x120202) : lv_color_hex(0x070C18), 0);
    lv_obj_set_style_bg_opa(date_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(date_pill, wf_border_col(0x233859), 0);
    lv_obj_set_style_border_width(date_pill, 1, 0);
    lv_obj_set_style_radius(date_pill, 9, 0);
    lv_obj_set_style_pad_all(date_pill, 0, 0);
    lv_obj_clear_flag(date_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(date_pill, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(date_pill, 8);
    lv_obj_add_event_cb(date_pill, comp_click_cb, LV_EVENT_SHORT_CLICKED,
                        (void *)(uintptr_t)WF_COMP_CALENDAR);

    g_o_date_lbl = lv_label_create(date_pill);
    lv_obj_set_style_text_font(g_o_date_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(g_o_date_lbl, 1, 0);
    lv_obj_set_style_text_color(g_o_date_lbl, g_applied_night_red ? wf_accent_col() : lv_color_hex(0xFFD54F), 0);
    lv_obj_center(g_o_date_lbl);
    lv_obj_clear_flag(g_o_date_lbl, LV_OBJ_FLAG_CLICKABLE);

    /* Compact Matched Weather Pill beneath Date (tappable -> Weather applet) */
    g_o_wx_pill = lv_obj_create(parent);
    lv_obj_set_size(g_o_wx_pill, 70, 22);
    lv_obj_align(g_o_wx_pill, LV_ALIGN_CENTER, 0, -34);
    lv_obj_set_style_bg_color(g_o_wx_pill, g_applied_night_red ? lv_color_hex(0x120202) : lv_color_hex(0x070C18), 0);
    lv_obj_set_style_bg_opa(g_o_wx_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(g_o_wx_pill, wf_border_col(0x233859), 0);
    lv_obj_set_style_border_width(g_o_wx_pill, 1, 0);
    lv_obj_set_style_radius(g_o_wx_pill, 11, 0);
    lv_obj_set_style_pad_all(g_o_wx_pill, 0, 0);
    lv_obj_clear_flag(g_o_wx_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_o_wx_pill, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(g_o_wx_pill, 6);
    lv_obj_add_event_cb(g_o_wx_pill, comp_click_cb, LV_EVENT_SHORT_CLICKED,
                        (void *)(uintptr_t)WF_COMP_WEATHER);
    lv_obj_add_event_cb(g_o_wx_pill, orbital_wx_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    /* BLE Sync Beveled Micro-Indicator Dot at 9 o'clock inside inner ring */
    g_o_ble_dot = lv_obj_create(parent);
    lv_obj_set_size(g_o_ble_dot, 10, 10);
    lv_obj_align(g_o_ble_dot, LV_ALIGN_CENTER, -46, 0);
    lv_obj_set_style_radius(g_o_ble_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_o_ble_dot, 2, 0);
    lv_obj_set_style_border_color(g_o_ble_dot, wf_border_col(0x1D2F4D), 0);
    lv_obj_clear_flag(g_o_ble_dot, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    /* Steps Micro-Readout at 3 o'clock inside inner ring (tappable -> Activity tile) */
    g_o_steps_lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(g_o_steps_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_o_steps_lbl, wf_accent_col(), 0);
    lv_obj_align(g_o_steps_lbl, LV_ALIGN_CENTER, 44, 0);
    lv_obj_add_flag(g_o_steps_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(g_o_steps_lbl, 10);
    lv_obj_add_event_cb(g_o_steps_lbl, comp_click_cb, LV_EVENT_SHORT_CLICKED,
                        (void *)(uintptr_t)WF_COMP_STEPS);

    /* Tappable Battery Toggle inside lower inner dial */
    build_tappable_battery(parent, 0, 48, &lv_font_montserrat_14);
    build_tappable_hr(parent, -44, 22, false);
    build_shared_overlays(parent, 26);

    /* Top transparent 3D Dauphine hands layer */
    g_canvas_layer = lv_obj_create(parent);
    lv_obj_set_size(g_canvas_layer, 240, 240);
    lv_obj_center(g_canvas_layer);
    lv_obj_set_style_bg_opa(g_canvas_layer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_canvas_layer, 0, 0);
    lv_obj_set_style_pad_all(g_canvas_layer, 0, 0);
    lv_obj_clear_flag(g_canvas_layer, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_canvas_layer, orbital_hands_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
}

/* ============================================================================== */
/* Face Lifecycle, Long-Press Switcher & Live Data Updates                        */
/* ============================================================================== */

static void face_toast_hide(void) {
    if (g_face_toast_tmr) {
        lv_timer_del(g_face_toast_tmr);
        g_face_toast_tmr = NULL;
    }
    if (g_face_toast) {
        lv_obj_del(g_face_toast);
        g_face_toast = NULL;
    }
}

static void face_toast_tmr_cb(lv_timer_t *t) {
    ARG_UNUSED(t);
    g_face_toast_tmr = NULL; /* 1-shot timer auto-deletes after callback */
    if (g_face_toast) {
        lv_obj_del(g_face_toast);
        g_face_toast = NULL;
    }
}

static void show_face_toast(uint8_t face_id) {
    if (!g_root) return;
    face_toast_hide();
    if (face_id >= WF_COUNT) face_id = WF_PILOT;

    g_face_toast = lv_obj_create(g_root);
    lv_obj_set_size(g_face_toast, 96, 24);
    lv_obj_align(g_face_toast, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_set_style_bg_color(g_face_toast, g_applied_night_red ? lv_color_hex(0x180303) : lv_color_hex(0x0B1528), 0);
    lv_obj_set_style_bg_opa(g_face_toast, LV_OPA_90, 0);
    lv_obj_set_style_border_color(g_face_toast, wf_accent_col(), 0);
    lv_obj_set_style_border_width(g_face_toast, 1, 0);
    lv_obj_set_style_radius(g_face_toast, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(g_face_toast, 0, 0);
    lv_obj_clear_flag(g_face_toast, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *lbl = lv_label_create(g_face_toast);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_letter_space(lbl, 2, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xE8F4FF), 0);
    lv_label_set_text(lbl, face_names_upper[face_id]);
    lv_obj_center(lbl);

    g_face_toast_tmr = lv_timer_create(face_toast_tmr_cb, 1100, NULL);
    if (g_face_toast_tmr) {
        lv_timer_set_repeat_count(g_face_toast_tmr, 1);
    }
}

static void clear_widget_ptrs(void) {
    face_toast_hide();
    g_canvas_layer = NULL;
    g_bat_touch_btn = NULL;
    g_bat_pct_lbl = NULL;
    g_dual_tz_lbl = NULL;
    g_media_pill = NULL;
    g_media_lbl = NULL;
    g_hr_cont = NULL;
    g_hr_lbl = NULL;

    g_p_dotw = g_p_month = g_p_date_num = NULL;
    g_p_wx_pill = NULL;
    g_p_steps = g_p_ble = NULL;

    g_d_bg = g_d_calendar = g_d_time_hm = g_d_time_sec = g_d_ampm = NULL;
    g_d_steps_val = g_d_ble_pill = g_d_ble_lbl = NULL;
    g_d_last_hr = -1;
    g_d_last_min = -1;
    g_d_last_12h = -1;

    g_o_bg = g_o_date_lbl = g_o_steps_lbl = g_o_wx_pill = g_o_ble_dot = NULL;
}

static void root_long_press_cb(lv_event_t *e) {
    ARG_UNUSED(e);
    wf_set_face((uint8_t)((g_active_face + 1U) % WF_COUNT));
    show_face_toast(g_active_face);
    ws_activity_tagged("face_cycle");
}

static void sync_all_face_data(void) {
    wf_update_time(g_hour, g_min, g_sec);
    wf_update_date(g_year, g_mon, g_day, g_wday);
    wf_update_battery(g_batt_pct, g_charging);
    wf_update_steps(g_steps, g_goal);
    wf_update_ble(g_ble_conn);
    wf_update_weather(&g_wx, g_wx_metric);
    wf_update_media(&g_media);
    wf_update_hr(&g_hr);
}

void wf_set_comp_cb(wf_comp_cb_t on_comp) {
    g_on_comp = on_comp;
}

uint32_t wf_get_accent_hex(uint8_t theme_idx) {
    return accent_palette[(theme_idx < 5U) ? theme_idx : 0U];
}

void wf_init(lv_obj_t *parent, wf_changed_cb_t on_change) {
    g_root = parent;
    g_on_change = on_change;
    ws_get_weather(&g_wx);
    ws_get_media(&g_media);
    ws_get_hr(&g_hr);
    watch_state_t s;
    ws_get(&s);
    g_applied_theme = s.accent_theme;
    g_applied_dual_tz = s.dual_tz_offset_h;
    g_applied_night_red = ws_is_night_red_active(&s);
    g_active_face = s.watch_face;
    if (g_active_face >= WF_COUNT) {
        g_active_face = WF_PILOT;
    }

    lv_obj_add_flag(g_root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_root, root_long_press_cb, LV_EVENT_LONG_PRESSED, NULL);

    wf_set_face(g_active_face);
}

void wf_refresh_style(void) {
    watch_state_t s;
    ws_get(&s);
    uint8_t target_face = (s.watch_face < WF_COUNT) ? s.watch_face : WF_PILOT;
    bool face_changed = (target_face != g_active_face);
    bool red = ws_is_night_red_active(&s);
    if (face_changed ||
        s.accent_theme != g_applied_theme ||
        s.dual_tz_offset_h != g_applied_dual_tz ||
        red != g_applied_night_red) {
        g_active_face = target_face;
        g_applied_theme = s.accent_theme;
        g_applied_dual_tz = s.dual_tz_offset_h;
        g_applied_night_red = red;
        if (g_root) {
            clear_widget_ptrs();
            lv_obj_clean(g_root);
            switch (g_active_face) {
            case WF_DIGITAL: build_face_digital(g_root); break;
            case WF_ORBITAL: build_face_orbital(g_root); break;
            case WF_PILOT:
            default:         build_face_pilot(g_root);   break;
            }
            sync_all_face_data();
            lv_obj_invalidate(g_root);
        }
        if (face_changed && g_on_change) {
            g_on_change(g_active_face);
        }
    } else {
        wf_refresh_format();
    }
}

void wf_update_media(const ws_media_t *m) {
    if (m) {
        g_media = *m;
    }
    if (!g_media_pill || !g_media_lbl) return;
    if (g_media.valid && g_media.playing) {
        char buf[44];
        const char *label = g_media.track[0] ? g_media.track
                          : (g_media.artist[0] ? g_media.artist : "Playing");
        snprintf(buf, sizeof(buf), LV_SYMBOL_AUDIO " %.32s", label);
        lv_label_set_text(g_media_lbl, buf);
        lv_obj_clear_flag(g_media_pill, LV_OBJ_FLAG_HIDDEN);
        if (g_d_ble_pill) {
            lv_obj_add_flag(g_d_ble_pill, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        lv_obj_add_flag(g_media_pill, LV_OBJ_FLAG_HIDDEN);
        if (g_d_ble_pill) {
            lv_obj_clear_flag(g_d_ble_pill, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void wf_update_hr(const ws_hr_t *hr) {
    if (hr) {
        g_hr = *hr;
    }
    if (!g_hr_cont || !g_hr_lbl) return;
    if (!g_hr.present) {
        lv_obj_add_flag(g_hr_cont, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_clear_flag(g_hr_cont, LV_OBJ_FLAG_HIDDEN);
    char buf[16];
    if (g_hr.bpm > 0U) {
        snprintf(buf, sizeof(buf), g_hr_show_unit ? "%u BPM" : "%u", (unsigned)g_hr.bpm);
    } else {
        snprintf(buf, sizeof(buf), "--");
    }
    lv_label_set_text(g_hr_lbl, buf);
}

void wf_set_face(uint8_t face_id) {
    if (!g_root) return;
    if (face_id >= WF_COUNT) face_id = WF_PILOT;

    g_active_face = face_id;
    ws_set_watch_face(face_id);

    clear_widget_ptrs();
    lv_obj_clean(g_root);

    switch (face_id) {
    case WF_DIGITAL:
        build_face_digital(g_root);
        break;
    case WF_ORBITAL:
        build_face_orbital(g_root);
        break;
    case WF_PILOT:
    default:
        build_face_pilot(g_root);
        break;
    }

    sync_all_face_data();
    lv_obj_invalidate(g_root);

    if (g_on_change) {
        g_on_change(g_active_face);
    }
}

uint8_t wf_get_face(void) {
    return g_active_face;
}

const char *wf_get_face_name(uint8_t face_id) {
    if (face_id >= WF_COUNT) return face_names[0];
    return face_names[face_id];
}

void wf_update_time(int hour, int min, int sec) {
    g_hour = hour;
    g_min = min;
    g_sec = sec;

    bool is_12h = ws_get_time_format_12h();
    int disp_hr = hour;
    if (is_12h) {
        disp_hr = hour % 12;
        if (disp_hr == 0) disp_hr = 12;
    }

    if (g_active_face == WF_PILOT) {
        if (g_canvas_layer) {
            lv_obj_invalidate(g_canvas_layer);
        }
    } else if (g_active_face == WF_DIGITAL) {
        if (hour != g_d_last_hr || min != g_d_last_min || (int8_t)is_12h != g_d_last_12h) {
            g_d_last_hr = hour;
            g_d_last_min = min;
            g_d_last_12h = (int8_t)is_12h;
            if (g_d_time_hm) {
                char hm[8];
                snprintf(hm, sizeof(hm), is_12h ? "%d:%02d" : "%02d:%02d", disp_hr, min);
                lv_label_set_text(g_d_time_hm, hm);
            }
            if (g_d_ampm) {
                lv_label_set_text(g_d_ampm, is_12h ? ((hour >= 12) ? "PM" : "AM") : "24H");
            }
        }
        if (g_d_time_sec) {
            char ss[8];
            snprintf(ss, sizeof(ss), "%02d", sec);
            lv_label_set_text(g_d_time_sec, ss);
        }
    } else if (g_active_face == WF_ORBITAL) {
        /* Outer cyan seconds arc and Dauphine hands both live on g_canvas_layer */
        if (g_canvas_layer) {
            lv_obj_invalidate(g_canvas_layer);
        }
    }

    if (g_dual_tz_lbl && g_applied_dual_tz != 0) {
        int h2 = (hour + (int)g_applied_dual_tz + 24) % 24;
        char dz[20];
        if (is_12h) {
            int dh = h2 % 12;
            if (dh == 0) dh = 12;
            snprintf(dz, sizeof(dz), "%+dh %d:%02d%c", (int)g_applied_dual_tz,
                     dh, min, (h2 >= 12) ? 'P' : 'A');
        } else {
            snprintf(dz, sizeof(dz), "%+dh %02d:%02d", (int)g_applied_dual_tz, h2, min);
        }
        lv_label_set_text(g_dual_tz_lbl, dz);
    }
}

void wf_update_weather(const ws_weather_t *w, bool metric) {
    if (w) {
        g_wx = *w;
    }
    g_wx_metric = metric;

    if (g_active_face == WF_PILOT && g_p_wx_pill) {
        lv_obj_invalidate(g_p_wx_pill);
    } else if (g_active_face == WF_ORBITAL && g_o_wx_pill) {
        lv_obj_invalidate(g_o_wx_pill);
    }
}

void wf_refresh_format(void) {
    wf_update_time(g_hour, g_min, g_sec);
}

void wf_set_sliding(bool sliding) {
    if (g_wf_sliding == sliding) return;
    g_wf_sliding = sliding;
    if (!sliding && g_canvas_layer) {
        lv_obj_invalidate(g_canvas_layer);
    }
}

void wf_update_date(int year, int mon, int day, int wday) {
    g_year = year;
    g_mon = mon;
    g_day = day;
    g_wday = wday;

    const char *dn = (wday >= 0 && wday < 7) ? day_names[wday] : "---";
    const char *mn = (mon >= 1 && mon <= 12) ? month_names[mon - 1] : "---";

    if (g_active_face == WF_PILOT) {
        if (g_p_dotw) lv_label_set_text(g_p_dotw, dn);
        if (g_p_month) lv_label_set_text(g_p_month, mn);
        if (g_p_date_num) {
            char buf[8];
            snprintf(buf, sizeof(buf), "%d", day);
            lv_label_set_text(g_p_date_num, buf);
        }
    } else if (g_active_face == WF_DIGITAL) {
        if (g_d_calendar) {
            char buf[24];
            snprintf(buf, sizeof(buf), "%s  %s %d", dn, mn, day);
            lv_label_set_text(g_d_calendar, buf);
        }
    } else if (g_active_face == WF_ORBITAL) {
        if (g_o_date_lbl) {
            char buf[16];
            snprintf(buf, sizeof(buf), "%s %s %d", dn, mn, day);
            lv_label_set_text(g_o_date_lbl, buf);
        }
    }
}

void wf_update_battery(int pct, bool charging) {
    g_batt_pct = pct;
    g_charging = charging;
    refresh_battery_widgets();
    if (g_active_face == WF_DIGITAL && g_d_bg) {
        lv_obj_invalidate(g_d_bg);
    } else if (g_active_face == WF_ORBITAL && g_o_bg) {
        lv_obj_invalidate(g_o_bg);
    }
}

void wf_update_steps(uint32_t steps, uint32_t goal) {
    g_steps = steps;
    g_goal = (goal > 0) ? goal : 10000U;

    if (g_active_face == WF_PILOT) {
        if (g_p_steps) {
            char buf[20];
            if (steps >= 1000U) {
                snprintf(buf, sizeof(buf), "%u,%03u", steps / 1000U, steps % 1000U);
            } else {
                snprintf(buf, sizeof(buf), "%u", steps);
            }
            lv_label_set_text(g_p_steps, buf);
        }
    } else if (g_active_face == WF_DIGITAL) {
        if (g_d_steps_val) {
            char buf[16];
            if (steps >= 1000U) {
                snprintf(buf, sizeof(buf), "%u,%03u", steps / 1000U, steps % 1000U);
            } else {
                snprintf(buf, sizeof(buf), "%u", steps);
            }
            lv_label_set_text(g_d_steps_val, buf);
        }
        if (g_d_bg) {
            lv_obj_invalidate(g_d_bg);
        }
    } else if (g_active_face == WF_ORBITAL) {
        if (g_o_steps_lbl) {
            char buf[12];
            if (steps >= 1000U) {
                snprintf(buf, sizeof(buf), "%u.%uk", steps / 1000U, (steps % 1000U) / 100U);
            } else {
                snprintf(buf, sizeof(buf), "%u", steps);
            }
            lv_label_set_text(g_o_steps_lbl, buf);
        }
        if (g_o_bg) {
            lv_obj_invalidate(g_o_bg);
        }
    }
}

void wf_update_ble(bool connected) {
    g_ble_conn = connected;
    bool en = ws_get_ble_enabled();

    if (g_active_face == WF_PILOT) {
        if (g_p_ble) {
            if (!en) {
                lv_obj_set_style_text_color(g_p_ble, g_applied_night_red ? lv_color_hex(0x661414) : lv_color_hex(0x8E4A52), 0);
                lv_label_set_text(g_p_ble, LV_SYMBOL_BLUETOOTH " OFF");
            } else {
                lv_color_t c = g_applied_night_red
                                   ? (connected ? lv_color_hex(0xFF3333) : lv_color_hex(0x771818))
                                   : (connected ? lv_color_hex(0x00E676) : lv_color_hex(0x5A6A85));
                lv_obj_set_style_text_color(g_p_ble, c, 0);
                lv_label_set_text(g_p_ble, connected ? LV_SYMBOL_BLUETOOTH " SYNC" : LV_SYMBOL_BLUETOOTH);
            }
        }
    } else if (g_active_face == WF_DIGITAL) {
        if (g_d_ble_lbl && g_d_ble_pill) {
            if (!en) {
                lv_obj_set_style_text_color(g_d_ble_lbl, g_applied_night_red ? lv_color_hex(0x881A1A) : lv_color_hex(0xFF8A80), 0);
                lv_obj_set_style_border_color(g_d_ble_pill, g_applied_night_red ? lv_color_hex(0x4D1010) : lv_color_hex(0x5E2A32), 0);
                lv_label_set_text(g_d_ble_lbl, LV_SYMBOL_BLUETOOTH " OFF");
            } else {
                lv_color_t c = g_applied_night_red
                                   ? (connected ? lv_color_hex(0xFF3333) : lv_color_hex(0x881A1A))
                                   : (connected ? lv_color_hex(0x00E676) : lv_color_hex(0x6D7E9A));
                lv_color_t b = g_applied_night_red
                                   ? (connected ? lv_color_hex(0xCC2222) : lv_color_hex(0x4D1010))
                                   : (connected ? lv_color_hex(0x00E676) : lv_color_hex(0x263856));
                lv_obj_set_style_text_color(g_d_ble_lbl, c, 0);
                lv_obj_set_style_border_color(g_d_ble_pill, b, 0);
                lv_label_set_text(g_d_ble_lbl, connected ? LV_SYMBOL_BLUETOOTH " SYNC" : LV_SYMBOL_BLUETOOTH " ADV");
            }
        }
    } else if (g_active_face == WF_ORBITAL) {
        if (g_o_ble_dot) {
            if (!en) {
                lv_obj_set_style_bg_color(g_o_ble_dot, g_applied_night_red ? lv_color_hex(0x200404) : lv_color_hex(0x2E1418), 0);
                lv_obj_set_style_border_color(g_o_ble_dot, g_applied_night_red ? lv_color_hex(0x661212) : lv_color_hex(0xFF5252), 0);
            } else {
                lv_color_t bg = g_applied_night_red
                                    ? (connected ? lv_color_hex(0xFF3333) : lv_color_hex(0x4D1010))
                                    : (connected ? lv_color_hex(0x00E676) : lv_color_hex(0x3B4E6B));
                lv_color_t bd = g_applied_night_red ? lv_color_hex(0x2A0606) : lv_color_hex(0x1D2F4D);
                lv_obj_set_style_bg_color(g_o_ble_dot, bg, 0);
                lv_obj_set_style_border_color(g_o_ble_dot, bd, 0);
            }
        }
    }
}

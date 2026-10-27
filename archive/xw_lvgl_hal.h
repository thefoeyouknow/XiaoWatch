/**
 * xw_lvgl_hal.h - LVGL Hardware Abstraction Layer for XiaoWatch
 * 
 * PURPOSE: Isolate all LVGL version-specific display/input driver code.
 * When migrating to LVGL 9.x, ONLY this file needs driver API changes.
 * 
 * LVGL 8.x uses: lv_disp_drv_t, lv_indev_drv_t, lv_disp_draw_buf_t
 * LVGL 9.x uses: lv_display_create(), lv_indev_create(), lv_display_set_buffers()
 */
#ifndef XW_LVGL_HAL_H
#define XW_LVGL_HAL_H

#include <lvgl.h>

// ============================================================================
// Display Constants
// ============================================================================
#define XW_HOR_RES  240
#define XW_VER_RES  240
#define XW_BUF_ROWS 40   // Partial buffer: 40 rows * 240px * 2 bytes = 19.2KB

// ============================================================================
// LVGL Version Detection
// ============================================================================
#if (LVGL_VERSION_MAJOR >= 9)
  #define XW_LVGL_V9 1
#else
  #define XW_LVGL_V9 0
#endif

// ============================================================================
// Display & Input Driver Abstraction
// ============================================================================

#if XW_LVGL_V9
// ---- LVGL 9.x display/input setup ----
// When migrating, replace the v8 block below with:
//   lv_display_t * disp = lv_display_create(XW_HOR_RES, XW_VER_RES);
//   lv_display_set_flush_cb(disp, flush_cb);
//   lv_display_set_buffers(disp, buf, NULL, sizeof(buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
//   lv_indev_t * indev = lv_indev_create();
//   lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
//   lv_indev_set_read_cb(indev, read_cb);

// Flush callback signature changes in v9:
//   void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
// Input callback signature changes in v9:
//   void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
// Also: lv_disp_flush_ready() → lv_display_flush_ready()

#else
// ---- LVGL 8.x display/input setup (CURRENT) ----

static lv_disp_draw_buf_t xw_draw_buf;
static lv_color_t xw_buf[XW_HOR_RES * XW_BUF_ROWS];

static inline void xw_hal_init_display(lv_disp_drv_t *disp_drv,
                                        void (*flush_cb)(lv_disp_drv_t*, const lv_area_t*, lv_color_t*)) {
    lv_disp_draw_buf_init(&xw_draw_buf, xw_buf, NULL, XW_HOR_RES * XW_BUF_ROWS);
    lv_disp_drv_init(disp_drv);
    disp_drv->hor_res = XW_HOR_RES;
    disp_drv->ver_res = XW_VER_RES;
    disp_drv->flush_cb = flush_cb;
    disp_drv->draw_buf = &xw_draw_buf;
    lv_disp_drv_register(disp_drv);
}

static inline lv_indev_t* xw_hal_init_input(lv_indev_drv_t *indev_drv,
                                              void (*read_cb)(lv_indev_drv_t*, lv_indev_data_t*)) {
    lv_indev_drv_init(indev_drv);
    indev_drv->type = LV_INDEV_TYPE_POINTER;
    indev_drv->read_cb = read_cb;
    return lv_indev_drv_register(indev_drv);
}
#endif

// ============================================================================
// Screen / Layer Abstraction
// ============================================================================
// LVGL 9.x renames: lv_scr_act() → lv_screen_active()
//                    lv_layer_top() → lv_layer_top() (unchanged)
//                    lv_disp_get_default() → lv_display_get_default()

#if XW_LVGL_V9
  #define XW_SCREEN_ACTIVE()    lv_screen_active()
  #define XW_LAYER_TOP()        lv_layer_top()
  #define XW_DISPLAY_DEFAULT()  lv_display_get_default()
#else
  #define XW_SCREEN_ACTIVE()    lv_scr_act()
  #define XW_LAYER_TOP()        lv_layer_top()
  #define XW_DISPLAY_DEFAULT()  lv_disp_get_default()
#endif

// ============================================================================
// Flush Ready Abstraction  
// ============================================================================
// LVGL 9.x: lv_display_flush_ready(disp)
// LVGL 8.x: lv_disp_flush_ready(disp_drv)

#if XW_LVGL_V9
  #define XW_FLUSH_READY(drv)   lv_display_flush_ready(drv)
#else
  #define XW_FLUSH_READY(drv)   lv_disp_flush_ready(drv)
#endif

// ============================================================================
// Object Deletion Abstraction
// ============================================================================
// LVGL 9.x: lv_obj_del() → lv_obj_delete(), lv_obj_del_async() → lv_obj_delete_async()
//           lv_obj_clean() → lv_obj_clean() (unchanged)

#if XW_LVGL_V9
  #define XW_OBJ_DEL(obj)       lv_obj_delete(obj)
  #define XW_OBJ_DEL_ASYNC(obj) lv_obj_delete_async(obj)
#else
  #define XW_OBJ_DEL(obj)       lv_obj_del(obj)
  #define XW_OBJ_DEL_ASYNC(obj) lv_obj_del_async(obj)
#endif

// ============================================================================
// Display Type Abstraction
// ============================================================================
// LVGL 9.x: lv_disp_t → lv_display_t
// Use XW_DISP_T for local variables that hold a display pointer.

#if XW_LVGL_V9
  typedef lv_display_t xw_disp_t;
#else
  typedef lv_disp_t    xw_disp_t;
#endif

// ============================================================================
// Display Invalidation Abstraction
// ============================================================================
// LVGL 9.x: lv_display_enable_invalidation() (renamed from lv_disp_)

#if XW_LVGL_V9
  #define XW_DISP_ENABLE_INVALIDATION(d, en) lv_display_enable_invalidation(d, en)
#else  
  #define XW_DISP_ENABLE_INVALIDATION(d, en) lv_disp_enable_invalidation(d, en)
#endif

// ============================================================================
// Input State Abstraction
// ============================================================================
// LVGL 9.x: LV_INDEV_STATE_PRESSED / LV_INDEV_STATE_RELEASED  
// LVGL 8.x: LV_INDEV_STATE_PR / LV_INDEV_STATE_REL

#if XW_LVGL_V9
  #define XW_INDEV_PRESSED   LV_INDEV_STATE_PRESSED
  #define XW_INDEV_RELEASED  LV_INDEV_STATE_RELEASED
#else
  #define XW_INDEV_PRESSED   LV_INDEV_STATE_PR
  #define XW_INDEV_RELEASED  LV_INDEV_STATE_REL
#endif

#endif // XW_LVGL_HAL_H

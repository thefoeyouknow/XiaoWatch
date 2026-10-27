# LVGL 9.x Migration Guide — XiaoWatch

**Current Version:** LVGL 8.3.11  
**Target Version:** LVGL 9.x  
**Firmware:** XiaoWatch v1.1.023  
**Build Size:** 652KB/811KB flash (80%), 92KB/256KB RAM (39%)

---

## Executive Summary

XiaoWatch uses **2,134 `lv_` API calls across 1,405 lines** (27.2% of the 5,489-line firmware). A pre-migration HAL abstraction layer (`xw_lvgl_hal.h`) has been created and all v8-specific breaking APIs have been wrapped with version-conditional macros. The remaining migration work is **mechanical** — no architectural changes needed.

**Estimated Migration Effort:**
| Category | Calls | Effort | Status |
|---|---|---|---|
| Display/Input Driver Init | 12 | **DONE** — wrapped in HAL | ✅ Abstracted |
| `lv_scr_act()` → `lv_screen_active()` | 13 | **DONE** — `XW_SCREEN_ACTIVE()` | ✅ Abstracted |
| `lv_obj_del/del_async` → `lv_obj_delete` | 23 | **DONE** — `XW_OBJ_DEL()` | ✅ Abstracted |
| `lv_disp_flush_ready` → `lv_display_flush_ready` | 1 | **DONE** — `XW_FLUSH_READY()` | ✅ Abstracted |
| `lv_disp_enable_invalidation` → `lv_display_enable_invalidation` | 4 | **DONE** — `XW_DISP_ENABLE_INVALIDATION()` | ✅ Abstracted |
| `lv_disp_get_default()` → `lv_display_get_default()` | 2 | **DONE** — `XW_DISPLAY_DEFAULT()` | ✅ Abstracted |
| `lv_disp_t` → `lv_display_t` | 2 | **DONE** — `xw_disp_t` typedef | ✅ Abstracted |
| `lv_layer_top()` | 2 | **DONE** — `XW_LAYER_TOP()` | ✅ Abstracted |
| `LV_INDEV_STATE_PR/REL` → `PRESSED/RELEASED` | 2 | **DONE** — `XW_INDEV_*` | ✅ Abstracted |
| Flush callback signature | 1 | Update param type | ⏳ HAL documents |
| Touch callback signature | 1 | Update param type | ⏳ HAL documents |
| Widget creation (`lv_obj_create`, etc.) | 173 | **No change** in v9 | ✅ Compatible |
| Style calls (`lv_obj_set_style_*`) | 393 | **No change** in v9 | ✅ Compatible |
| Color API (`lv_color_hex`, etc.) | 122 | **No change** in v9 | ✅ Compatible |
| Event callbacks (`lv_obj_add_event_cb`) | 50 | **No change** in v9 | ✅ Compatible |
| Flag operations (`lv_obj_add/clear_flag`) | 42 | **No change** in v9 | ✅ Compatible |
| Font references (`lv_font_montserrat_*`) | 78 | **No change** in v9 | ✅ Compatible |
| Timers (`lv_timer_create/del`) | ~10 | **No change** in v9 | ✅ Compatible |

---

## What Was Done (Pre-Migration Optimizations)

### 1. Created `xw_lvgl_hal.h` — LVGL Version Abstraction Layer

A new header file that isolates ALL version-specific LVGL API calls behind conditional macros:

```
#if XW_LVGL_V9          →  uses LVGL 9.x API names
#else (current)         →  uses LVGL 8.x API names
```

**When migrating to LVGL 9.x**, only this ONE file needs to change at the driver level. The rest of the codebase uses `XW_*` macros that auto-resolve to the correct API.

#### Macros Provided:
| Macro | LVGL 8.x | LVGL 9.x |
|---|---|---|
| `XW_SCREEN_ACTIVE()` | `lv_scr_act()` | `lv_screen_active()` |
| `XW_LAYER_TOP()` | `lv_layer_top()` | `lv_layer_top()` |
| `XW_DISPLAY_DEFAULT()` | `lv_disp_get_default()` | `lv_display_get_default()` |
| `XW_FLUSH_READY(drv)` | `lv_disp_flush_ready(drv)` | `lv_display_flush_ready(drv)` |
| `XW_OBJ_DEL(obj)` | `lv_obj_del(obj)` | `lv_obj_delete(obj)` |
| `XW_OBJ_DEL_ASYNC(obj)` | `lv_obj_del_async(obj)` | `lv_obj_delete_async(obj)` |
| `XW_DISP_ENABLE_INVALIDATION(d,en)` | `lv_disp_enable_invalidation()` | `lv_display_enable_invalidation()` |
| `XW_INDEV_PRESSED` | `LV_INDEV_STATE_PR` | `LV_INDEV_STATE_PRESSED` |
| `XW_INDEV_RELEASED` | `LV_INDEV_STATE_REL` | `LV_INDEV_STATE_RELEASED` |
| `xw_disp_t` | `lv_disp_t` | `lv_display_t` |

#### HAL Functions (display/input init):
| Function | Replaces |
|---|---|
| `xw_hal_init_display()` | 5-line `lv_disp_drv_t` setup block |
| `xw_hal_init_input()` | 3-line `lv_indev_drv_t` setup block |

### 2. Replaced All v8-Specific API Calls in XiaoWatch.ino

- **13** `lv_scr_act()` → `XW_SCREEN_ACTIVE()`
- **8** `lv_obj_del()` → `XW_OBJ_DEL()`
- **15** `lv_obj_del_async()` → `XW_OBJ_DEL_ASYNC()`
- **1** `lv_disp_flush_ready()` → `XW_FLUSH_READY()`
- **2** `lv_disp_get_default()` → `XW_DISPLAY_DEFAULT()`
- **4** `lv_disp_enable_invalidation()` → `XW_DISP_ENABLE_INVALIDATION()`
- **2** `lv_layer_top()` → `XW_LAYER_TOP()`
- **2** `lv_disp_t *` → `xw_disp_t *`
- **2** `LV_INDEV_STATE_PR/REL` → `XW_INDEV_PRESSED/RELEASED`
- **8-line driver init block** → `xw_hal_init_display()` + `xw_hal_init_input()`

**Total: 49 API call replacements, 0 remaining raw v8 calls.**

### 3. Added Modal Lifecycle Helper

`xw_create_modal_fullscreen()` — creates the standard 240×240 fullscreen circular modal used across 10+ modals. Applied to stopwatch and timer display as demonstration. Reduces 6 lines of boilerplate to 1, centralizing the style for future changes.

### 4. Fixed Arduino Preprocessor Compatibility

- Added forward declarations (`enum SaveQueueType : int; struct Settings;`) to prevent Arduino's auto-prototype generation from causing compile errors
- Made `request_deferred_save()` and `calculate_checksum()` `static` (they're file-local)

---

## Remaining Migration Steps (When Upgrading to LVGL 9.x)

### Step 1: Update `xw_lvgl_hal.h` (30 minutes)

Uncomment the LVGL 9.x driver init block and update the HAL functions:

```cpp
// In xw_hal_init_display():
static inline lv_display_t* xw_hal_init_display(
    void (*flush_cb)(lv_display_t*, const lv_area_t*, uint8_t*)) {
    lv_display_t *disp = lv_display_create(XW_HOR_RES, XW_VER_RES);
    lv_display_set_flush_cb(disp, flush_cb);
    lv_display_set_buffers(disp, xw_buf, NULL, sizeof(xw_buf),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    return disp;
}

// In xw_hal_init_input():
static inline lv_indev_t* xw_hal_init_input(
    void (*read_cb)(lv_indev_t*, lv_indev_data_t*)) {
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, read_cb);
    return indev;
}
```

### Step 2: Update Callback Signatures (10 minutes)

Two functions need parameter type changes:

```cpp
// my_disp_flush: change first param and color param
// BEFORE:
void my_disp_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p)
// AFTER:
void my_disp_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)

// my_touchpad_read: change first param
// BEFORE:
void my_touchpad_read(lv_indev_drv_t *indev_driver, lv_indev_data_t *data)
// AFTER:
void my_touchpad_read(lv_indev_t *indev, lv_indev_data_t *data)
```

### Step 3: Update `lv_conf.h` (10 minutes)

LVGL 9.x has a restructured `lv_conf.h`. Key differences:
- Font enablement macros may change names
- Color depth settings may restructure
- New features to enable (e.g., new renderers)

### Step 4: Test (30 minutes)

- Verify display renders correctly (color order, orientation)
- Verify touch input works (gesture detection, button clicks)
- Verify all modals open/close cleanly
- Verify notification popups appear on `lv_layer_top()`
- Verify sleep/wake cycle

---

## API Compatibility Notes

### Fully Compatible (No Changes Needed)
These LVGL 8.x APIs work identically in 9.x:
- `lv_obj_create()`, `lv_btn_create()`, `lv_label_create()`, `lv_arc_create()` — all widget constructors
- `lv_obj_set_size()`, `lv_obj_set_pos()`, `lv_obj_align()`, `lv_obj_center()` — layout
- `lv_obj_set_style_*()` — all 393 inline style calls
- `lv_obj_add_event_cb()`, `lv_event_get_target()` — event system
- `lv_obj_add_flag()`, `lv_obj_clear_flag()` — flag operations
- `lv_color_hex()`, `lv_color_make()`, `lv_color_black()`, `lv_color_white()` — colors
- `lv_font_montserrat_*` — built-in fonts
- `lv_timer_create()`, `lv_timer_del()` — timer system
- `lv_tileview_create()`, `lv_tileview_add_tile()` — tileview navigation
- `lv_bar_*()`, `lv_arc_*()`, `lv_switch_*()`, `lv_roller_*()` — widgets
- `lv_label_set_text()`, `lv_label_set_long_mode()` — label API
- `LV_ALIGN_*`, `LV_OBJ_FLAG_*`, `LV_PART_*`, `LV_EVENT_*` — constants

### LVGL 9.x Compatibility Header
LVGL 9.x ships `lv_api_map_v9_1.h` which provides backward-compatible defines for many renamed APIs. This can serve as a fallback if any edge cases are missed.

---

## BGR Color Order Documentation

The GC9A01A display is configured in BGR byte order. LVGL stores colors in RGB format. This causes a visual R↔B swap:

| `lv_color_hex()` Value | Standard RGB | Appears On Screen |
|---|---|---|
| `0xFF0000` | Red | **Blue** |
| `0x0000FF` | Blue | **Red** |
| `0x00FF00` | Green | **Green** (unchanged) |
| `0xFFFF00` | Yellow | **Cyan** |
| `0x00FFFF` | Cyan | **Yellow** |
| `0xFF9900` | Orange | **Blue-ish** |

Some comments in the code use "(BGR)" notation; others state the intended on-screen color. This is a display configuration issue, not an LVGL version issue. To fix permanently: either configure GC9A01A in RGB mode (via MADCTL register in `patch_display_init()`) or set `LV_COLOR_16_SWAP 1` in `lv_conf.h`.

---

## Files Modified

| File | Changes |
|---|---|
| `xw_lvgl_hal.h` | **NEW** — LVGL version abstraction layer |
| `XiaoWatch.ino` | 49 API calls wrapped, HAL integrated, modal helper added |
| `LVGL_9X_MIGRATION_GUIDE.md` | **NEW** — this document |

**Build verification:** ✅ Compiles cleanly. 652,224 bytes flash, 92,760 bytes RAM (identical to baseline).

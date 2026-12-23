# XiaoWatch Changelog

All notable firmware, UI, power, and CAD changes for XiaoWatch (Zephyr OS on Seeed XIAO nRF52840 Sense + Round GC9A01A Display).

---

## 2026-12-23 (Outlook 365-Style Calendar Views + Linked Date Pills)
### Calendar & Watch Faces
- **Linked date/calendar pills to Calendar applet** (`watch_faces.h/c`, `ui.c`): added `WF_COMP_CALENDAR` so tapping **Digital**'s `cal_pill`, **Orbital**'s `date_pill`, or **Pilot**'s 3 o'clock `date_box` jumps straight to Calendar on today's date.
- **Outlook 365-style `[ Day | Wk | Mo ]` Calendar views** (`ui.c`):
  - **Day:** Pinned `ALL DAY` banner + stacked event cards with vertical left accent bars (`start time + title`), `< / >` steps days, clean empty-state prompt.
  - **Week:** Direct-drawn 7-column schedule grid (`06:00–22:00`), `all-day` top band, proportional timed event blocks, red `now` bar on today's column, and clickable bottom summary strip.
  - **Month:** Direct-drawn `7×6` grid with today circle, selected-day outline, and event indicator dots; tapping any day opens it in **Day** view.
- **Expanded calendar buffer** (`watch_state.h`): bumped `MAX_CAL_EVENTS` from `8` to **`16`** (+704 B RAM) for better Week/Month coverage.
- **Vertical swipe view cycling** (`ui.c`): swiping up/down inside Calendar cycles **`Day ↔ Wk ↔ Mo`**, bypassing the upper touch dead crescent.

---

## 2026-12-23 (Group 1 + Group 2 UI/UX Upgrade Bundle — `a007d9b`, `23dcff6`, `e629f07`, `99d7c94`)
### Fixes & Polish (`23dcff6`, `e629f07`, `99d7c94`)
- **Calendar sync JSON & handshake (`23dcff6`):** Fixed `force_calendar_sync` to include `"ids":[]` (eliminating Gadgetbridge malformed JSON warning) and added auto-reply to `force_calendar_sync_start`.
- **All-day calendar timezone fix (`e629f07`):** Kept `allDay` event timestamps in UTC so they no longer shift one day early in negative UTC offsets (e.g., Dec 24 stays Dec 24).
- **Complete Night Red palette (`99d7c94`):** Extended dark-red monochrome styling to battery (`%` + 5-bar icon + arcs), BLE (`SYNC`/`ADV`/`OFF` pill + Orbital dot), weather meteocons/temp/Hi-Lo, date apertures, Orbital Steps arc, face-switch toast, and the unread notification dot.

### Watch Face & Glanceable Upgrades
- **Tappable Watch-Face Complications** (`watch_faces.c`, `ui.c`):
  - Tap **Weather pill** -> opens `Weather` applet directly (returns to watch face on close).
  - Tap **Steps** -> slides to `Activity` drawer.
  - Tap **Battery** -> opens `Settings -> Power` subview directly (long-press still toggles `%` vs icon).
  - Tap **"Now Playing" pill** -> opens `Media` applet directly.
- **"Now Playing" Watch-Face Pill** (`watch_faces.c`, `ui.c`): subtle bottom-rim music pill appears across all 3 faces whenever phone media is playing (temporarily hiding the Digital BLE pill to avoid overlap).
- **Accent Theme Picker** (`watch_state.c/h`, `slot_mode.c`, `watch_faces.c`, `ui.c`): 5 NVS-persisted accent themes (`Cyan`, `Amber`, `Emerald`, `Crimson`, `Ice`) in the upgraded **Faces & Style** applet, tinting watch-face hands, arcs, and accents.
- **Travel / Dual-Timezone Complication** (`watch_state.c/h`, `slot_mode.c`, `watch_faces.c`, `ui.c`): NVS-persisted `-12h .. +12h` (`Off` at `0`) offset stepper in **Faces & Style**, showing a secondary timezone readout (`-1h 09:57` / `-1h 9:57A`) on all 3 faces.

### Night-Time Red-Light Mode & Utility Applets
- **Amazfit-Style Night-Time Red-Light Mode** (`watch_state.c/h`, `slot_mode.c`, `watch_faces.c`, `ui.c`, `main.c`): NVS-persisted `Off | Auto (22:30–06:30) | On` toggle in **Faces & Style** shifting all 3 watch faces to a dark-red monochrome night-vision palette (`0xFF2828` / `0xFF4040` on `0x160202 -> 0x040000`), automatically transitioning on minute ticks and sleep wake.
- **Stopwatch & Countdown Timer Applet** (`ui.c/h`, `main.c`): dual-mode `[ Stopw | Timer ]` launcher applet with `MM:SS.d` + lap/reset, `1m / 3m / 5m / 10m / 15m` countdown presets, circular progress ring, sleep-surviving `k_uptime_get()` tracking, automatic sleep wake + `"TIMER DONE"` modal + `USONIC_PAT_ALARM` cadence on expiry.
- **Calendar / Agenda Applet** (`gadgetbridge.c/h`, `watch_state.c/h`, `ui.c/h`, `main.c`): Gadgetbridge `t:"calendar"` / `t:"calendar-"` sync, automatic `force_calendar_sync_start` handshake reply, and `{"t":"force_calendar_sync","ids":[]}` `Sync` button storing up to 8 chronologically sorted upcoming events with Prev/Next paging (requires enabling `Sync Calendar` in Gadgetbridge Bangle.js device settings).
- **NVS Config v2** (`slot_mode.c`): backward-compatible `XW_CFG_VERSION = 2` preserving all existing v1 settings while persisting `accent_theme`, `dual_tz_offset_h`, and `night_red_mode`.

---

## 2026-12-23 (`d126551`)
### Power & BLE
- **Restored `CONFIG_BT_CTLR_XTAL_ADVANCED=y`** (`zephyr/prj.conf`) and **`CONN_PARAM_SLEEP` `lat=3`** (`zephyr/src/ble/ble_nus.c`) while keeping the `20 s` sleep / `15 s` awake supervision timeouts, recovering the ~0.5–0.8%/h quiescent sleep floor.
- **Widened disconnected sleep advertising (`ADV_PARAM_SLOW`)** from `500–625 ms` to **`1000–1280 ms`** to cut overnight disconnected TX current.
- **Added `.le_param_updated` logging** in `ble_nus.c` to print actual phone-negotiated `(interval, latency, timeout)` values on serial.

### Touch Guard
- **Tightened `TOUCH_GUARD`** (`zephyr/src/main.c`): trips after **`2`** consecutive `slp <= 2 s` touch loops (down from `3`), adds exponential quarantine backoff (**`30 s -> 120 s -> 300 s`**) on repeat trips within `10 min`, and requires `15 s` (`3` sleep ticks) cleanly `HIGH` before releasing.

### Battery / SoC Display & Telemetry Behavior
- **Charging indicator now reflects USB VBUS as well as BQ25101 `/CHG`:** `ws_set_battery()` now receives `battery_is_charging() || slot_mode_usb_vbus_active()` (`zephyr/src/main.c`).
  - *Visible effect:* The watch-face charging indicator now stays active whenever USB is plugged in (including CV/float trickle near 95–100% when `/CHG` deasserts), and `HEALTH.CSV` logs `charging=1` across the entire USB-attached window. (`power_track_on_sample()` still receives raw `/CHG` + `vbus` separately.)

---

## 2026-12-21 (`f98f2c7`)
### Battery / SoC & Health Rollups
- **Clamped impossible SAADC spikes (`< 2500 mV` or `> 4350 mV`)** across `battery.c`, `power_track.c`, and `health_log.c` so USB/ADC transients (e.g., `4857 mV`) never pollute SoC or CSV files.
- **Seeded initial battery reading at boot** in `sensor_thread_entry()` (`main.c`) so SoC/voltage displays immediately on startup instead of waiting for the first 15 s poll (and prevents `end_mv=0` daily rollups).
- **Blocked upward SoC EMA drift** in `power_track_on_sample()` while charging or during the 15-minute post-charge relaxation guard (`settle_until_epoch`).
- **Hardened `DAILY.CSV` rollups** (`health_log.c`): skips phantom empty pre-sync date rollups and prefers non-charging slots for `end_mv` / `end_pct`.

### UI Ergonomics (`10:30–2:00` Touch Dead Crescent)
- Moved the **Alarm Edit `Test`** button from the top-right rim down to the lower `Repeat | Test | Save` row (`y = 162`).
- Nudged `Slot & Haptics` (`slot_trough`), `Activity` (`act_trough`), and `Settings` (`set_trough`) switchers lower / narrower with expanded click areas (`12 px`) to stay clear of the upper dead edge.

### BLE
- Increased BLE supervision timeouts (`10 s -> 15 s` awake / `20 s` sleep); temporarily disabled `BT_CTLR_XTAL_ADVANCED` (reverted in `d126551` after sleep-current profiling).

---

## 2026-12-21 (`8c539c3`)
### Reliability & Power
- **Added `TOUCH_GUARD` circuit-breaker & stuck-touch recovery** (`ui.h`, `ui.c`, `main.c`) to prevent infinite `WAKE (touch) slp=0s` loops and release wedged LVGL presses after `8 s` static hold (`15 s` max).
- **Hardened driving / road-bump IMU wake rejection** (`imu.c`): switched `REG_WAKE_UP_DUR` to `1 ODR` (`0x20`, ~38.5 ms), tightened `deliberate_check`, and added progressive untouched-IMU chatter backoff (`10 s -> 25 s -> 45 s -> 60 s`).
- **Guided 2-rep lift-to-wake IMU calibration modal** (`imu.c`, `slot_mode.c`, `ui.c`, persisted as `xw/imucal` v2).

### Features & Polish
- **SD Storage features** (`sd_media.c/h`, `scripts/img_to_watch.py`): full-screen RGB565 `/SD:/PHOTOS` viewer, `/SD:/NOTES.TXT` pocket cards, and `Today | 24H | 7D` direct-drawn Activity chart from `/SD:/DAILY.CSV`.
- **Display & backlight polish** (`main.c`, `watch_faces.c`): smooth piecewise-linear PWM wake/sleep fade ramps, 2 s pre-sleep dim warning, night-time auto-dim cap (`25%` between `22:30–06:30`), 1.1 s face-switch toast pill, and auto-return home after `>= 60 s` sleep.
- **Parametric OpenSCAD Case v2** (`cad/xiaowatch_case.scad`, `cad/xiaowatch_case_v2.stl`, `cad/xiaowatch_back_v2.stl`): localized lower strap pocket, ±45° top-lug shelf clearing XIAO headers/microSD, and lug-only spring-bar holes.

---

## Earlier Milestones
- **2026-12-06 (`7295bc2`):** Tuned IMU face-up wake, 1-line notification clipping, BLE `+4 dBm` link budget, and 5-sample battery median filter.
- **2026-12-03 (`07d407f`):** ZeppOS-style app launcher, Gadgetbridge batch 1 sync, watch-face weather complications, alarms/haptics UI, and PCF8563 1-based month BCD fix.
- **2026-12-01 (`2788704`):** Round-first drawer UI, translucent non-stacking popups, 5% LiPo OCV LUT, and 5-day power/uptime discharge tracker (`D-HH:MM`).
- **2026-11-30 (`da6d182`, `50c8775`):** 24 h 10-min health ring buffer, NVS persistence, `/SD:/HEALTH.CSV` & `/SD:/DAILY.CSV`, BLE `actfetch`, dual slot mode (`SD+USB` / `uSonicSD`), and flight recorder (`/SD:/WATCH.LOG`).
- **2026-11-12 – 2026-11-13 (`de27c1e` – `ba7b73c`):** Ultra-low-power sleep architecture, hardware wake ISRs, PWM dimming, peripheral PM, and BLE adv loop fix.
- **2026-10-27 (`d547a95`, `e482100`):** Direct hardware CST816S touch driver and initial multi-panel drawer UI.

# XiaoWatch Changelog

All notable firmware, UI, power, and CAD changes for XiaoWatch (Zephyr OS on Seeed XIAO nRF52840 Sense + Round GC9A01A Display).

---

## 2026-12-26 (Desk / Nightstand Charging Mode — `v2.2.6`)
### Firmware (`prj.conf`, `gadgetbridge.h/.c`, `watch_state.h/.c`, `slot_mode.c`, `ui.h/.c`, `main.c`)
- Added **Desk / Nightstand Mode** while charging on USB, gated on hardware-certain 5V `VBUS` detection (`slot_mode_usb_vbus_active()` / `VBUSDETECT`) polled in the UI loop for **`<100 ms`** instant entry on plug-in and instant exit on unplug.
- **3 selectable modes (persisted in NVS `xw/cfg` v3, with automatic v1/v2 → Nightstand default migration):** `0 = Off` (retains 3.5 s plug-in splash), `1 = Nightstand` (default; dims & sleeps per timeout, wakes directly into Desk Mode on tap/nudge), and `2 = Always-On` (keeps display awake while plugged in).
- **Minimal high-contrast Desk Mode UI (`lv_layer_top()`):** reuses existing `font_din_58` numeric font (zero extra Flash) for a giant centered `HH:MM` clock, 228×228 270° charging arc (cyan charging / emerald >=98% full / crimson in Night Red), top `⚡ <pct>%` / `⚡ FULL` readout, date + AM/PM line, soonest armed alarm pill (`alarms_get`), and `"Tap for watch"` hint. Moves behind priority modals (call, alarm, timer, notification, OTA) automatically.
- **Nightstand backlight cap:** softly dims Desk Mode to **20%** daytime / **15%** during `22:30-06:30`.
- Extended `xw_cfg` / `xw_cfg_set` BLE JSON protocol with `"desk":0..2` (fully backward-compatible with Gadgetbridge).
- Bumped `XW_FW_VERSION` / `CONFIG_BT_DIS_FW_REV_STR` to **`2.2.6`**.

### Android Companion App (`build.gradle.kts`, `WatchProtocol.kt`, `ControlsScreen.kt`, `WatchProtocolTest.kt`)
- Added **Desk / Nightstand Mode (On USB)** 3-chip selector (`Off`, `Nightstand`, `Always-On`) directly under Night Red Mode in the **Controls** tab.
- Extended `WatchConfig` / `WatchConfigPatch` / `WatchProtocol` with `"desk"` serialization and parsing (defaulting to `1` for older firmware), with unit test coverage.
- Bumped Android version to **`v2.2.6`** (`versionCode = 20206`).

---

## 2026-12-26 (Notification Sync, Clear All, Charging Polish & FW Badge — `v2.2.5`)
### Firmware (`prj.conf`, `gadgetbridge.h`, `ui.h/.c`, `main.c`)
- Updated watch pre-OTA splash copy from `"Takes ~10 minutes."` → **`"Takes ~1-5 minutes."`**.
- Added subtle **`v2.2.5`** firmware version badge tucked into the bottom gap of Settings → Power.
- Added **`Clear All`** pill to the top Notification Drawer (sends `DISMISS` for every active alert to the phone, clears watch queue, hides automatically when empty) and refreshed empty-state text to `"Notifications from your phone appear here."`.
- **Charging Screen Polish:** Settings → Power now displays hero `⚡ <pct>%` / `⚡ FULL` with `<V>V | Charging`/`Charged` while on USB. Added a 3.5 s auto-dismissing (or tap-to-dismiss) full-circle **plug-in charging splash** with live SoC ring, bolt icon, `%`, and voltage that wakes on plug-in and closes immediately on unplug.
- **Bidirectional Notification Popup:** Added a red **`Dismiss`** pill on the incoming notification popup to clear on both watch and phone, and auto-closed the popup immediately when the phone removes the alert (`notify-`).
- Bumped `XW_FW_VERSION` / `CONFIG_BT_DIS_FW_REV_STR` to **`2.2.5`**.

### Android Companion App (`build.gradle.kts`, `XiaoWatchBleService.kt`, `XiaoWatchNotificationListener.kt`, `WatchProtocolTest.kt`)
- Fixed watch → phone notification dismissal bug (watch sends uppercase `"DISMISS"`, previously dropped by case-sensitive `ev.action == "dismiss"`) and added `"dismiss_all"` / `dismissAllFromWatch()`.
- Bumped Android version to **`v2.2.5`** (`versionCode = 20205`) so Pixel 10a (`v2.2.4`) can test unified app + watch OTA end-to-end.

---

## 2026-12-26 (High-Speed BLE DFU Auto-Negotiation — App `v2.2.4`)
### Android Companion App (`WatchProtocol.kt`, `FirmwareUpdateRepository.kt`, `OtaUpdateController.kt`, `OtaProgressModal.kt`, `build.gradle.kts`)
- Added **automatic DFU bootloader capability probing** (`probeDfuCapabilities()`, checking DFU Packet `00001532` `PROPERTY_WRITE` and DIS `0x2A26` firmware revision with a 3.5 s timeout before launching Nordic DFU).
- **High-speed path (`>= v0.7.0` / Adafruit `v0.11.0`):** requests **`MTU 247`** (`244 B/pkt`, 12.2× larger than legacy `20 B/pkt`), `PRN = 6`, and `200 ms` prepare delay to unlock **~40–60 s** wireless updates alongside 2M PHY & `SPEEDUP_FLASH_WRITES`.
- **Legacy path (stock Seeed `v0.6.1`):** keeps `disableMtuRequest()` and raises `PRN` from `6` → **`12`** (safely under `PSTORAGE_CMD_QUEUE_SIZE = 18`) to roughly halve OTA time to **~4–5 min**.
- Decoupled `fetchLatestRelease()` from `fetchLatestAppRelease()` by scanning recent non-draft/non-prerelease GitHub Releases so app-only releases (like `app-v2.2.4`) never hide the latest watch firmware release.
- Updated `OtaProgressModal.kt` to show the active DFU speed profile badge and dynamic time estimate, and bumped Android version to **`v2.2.4`** (`versionCode = 20204`).

---

## 2026-12-26 (Disable Accidental Long-Press Face Cycling — `v2.2.3`)
### Firmware (`prj.conf`, `gadgetbridge.h`, `watch_faces.c`)
- Removed watch-face screen long-press cycling (`root_long_press_cb()` and `g_root` clickable/long-press listener) along with unused face-switch toast code (`face_names_upper`, `g_face_toast`, `g_face_toast_tmr`, `show_face_toast()`). Watch faces are now changed exclusively via on-watch **Faces & Style** or the Android companion app.
- Kept battery `%` / icon long-press toggle (`bat_long_press_cb()`) and `wf_set_face()` intact.
- Bumped `XW_FW_VERSION` / `CONFIG_BT_DIS_FW_REV_STR` to **`2.2.3`**.

### Android Companion App (`build.gradle.kts`, `AndroidManifest.xml`, `file_paths.xml`, `FirmwareUpdateRepository.kt`, `AppUpdateController.kt`, `DashboardScreen.kt`, `ControlsScreen.kt`, `GuideScreen.kt`)
- Added an in-app **Companion App OTA** pipeline backed by GitHub Releases (`thefoeyouknow/XiaoWatch`, scanning the latest non-draft/non-prerelease entries for `.apk` assets so firmware-only and app-only releases stay independent).
- Configured `REQUEST_INSTALL_PACKAGES` + scoped `FileProvider` (`cacheDir/apk/`), download integrity validation (size + `PK` header), permission-grant resume detection (`onHostResumed()`), and Dashboard/Controls update cards.
- Aligned Android versioning with firmware releases (**`v2.2.3`**, `versionCode = 20203`), ignored `xiaowatch-companion*.apk` in `.gitignore`, and added JVM unit tests (`FirmwareUpdateRepositoryTest.kt`).
- Updated the built-in User Guide navigation bullet to reflect that faces are changed in **Faces & Style** or the **Controls** tab.

---

## 2026-12-25 (Friendly OTA Screens & Time Estimate — `v2.2.2`)
### Firmware (`prj.conf`, `gadgetbridge.h`, `ui.c`)
- Reworded the watch pre-OTA splash (`ui_show_ota_entering()`) into plain English with an honest duration note based on the measured `9m 25s` `v2.2.1` BLE OTA (`"WATCH UPDATE"` / `"UPDATING..."` / `"Takes ~10 minutes.\nScreen turns off while updating.\nKeep your phone nearby."`).
- Bumped `XW_FW_VERSION` / `CONFIG_BT_DIS_FW_REV_STR` to **`2.2.2`**.

### Android Companion App (`OtaProgressModal.kt`, `OtaUpdateController.kt`)
- Updated checklist labels, info banner, and live status strings to plain English with a **`~9–10 minutes`** expectation.
- Filtered verbose `level < 5` DFU logs out of the on-screen `dfuTrace` error box (still logged to Logcat and the Console tab) so actual status/error codes stay visible.

---

## 2026-12-25 (Firmware Size Optimization `-Os` + BLE OTA Reliability — `v2.2.1`)
### Firmware (`prj.conf`, `CMakeLists.txt`, `ui.h`, `flight_log.c`, `slot_mode.c`, `gadgetbridge.h`)
- Switched `CONFIG_SPEED_OPTIMIZATIONS=y` → **`CONFIG_SIZE_OPTIMIZATIONS=y`** (`-Os`), disabled `CONFIG_LV_FONT_MONTSERRAT_48` and 30 unused LVGL widgets, and removed unused `src/ui/fontawesome.c` (zero features or pixels removed).
- **Savings:** `FLASH: 720,412 B → 564,648 B` (**`-155.8 KB` / `-21.6%`**, `176 → 138` 4 KB flash pages, `89.28% → 69.98%`); `xiaowatch_ota.zip: 467.6 KB → 363.7 KB`; `zephyr.uf2: 1,441 KB → 1,129 KB`.
- Extended hardware **`WDT0`** timeout from `45 s` → **`120 s`** and fed WDT right before soft reset into `AdaDFU` (since `NRF_WDT` persists across `SYSRESETREQ` on nRF52840).
- Bumped `XW_FW_VERSION` / `CONFIG_BT_DIS_FW_REV_STR` to **`2.2.1`**.

### Android Companion App (`OtaUpdateController.kt`, `MainViewModel.kt`, `ControlsScreen.kt`, `BleWatchManager.kt`, `OtaProgressModal.kt`) & OTA Packager (`scripts/make_ota_zip.py`)
- Added **`.disableMtuRequest()`** (keeps MTU at 23 B / 20 B Legacy DFU payload instead of Pixel 10a's `251`-byte negotiation), lowered **`PRN` to `6`**, added `.setPrepareDataObjectDelay(400L)`, and wired `DfuLogListener` (`XiaoWatchOta`).
- Enabled direct **`AdaDFU` recovery** (`Flash / Recover vX.Y.Z (AdaDFU)`) even when the watch is offline/stuck in bootloader mode.
- Fixed **`scripts/make_ota_zip.py`** default `--device-type` from `0xFFFF` → **`0x0052`** (`ADAFRUIT_DEVICE_TYPE`, required by `Adafruit_nRF52_Bootloader` `dfu_init_prevalidate()` to avoid `NRF_ERROR_FORBIDDEN` / `OPERATION FAILED`).
- Added **persistent in-app DFU trace logging** (`BleWatchManager.kt` Console `OTA` entries + `OtaUpdateController.kt` `dfuTrace` + compact dark monospace error trace box in `OtaProgressModal.kt`).

---

## 2026-12-25 (MAX30102 Optical Heart Rate & SpO₂ Support — `v2.2.0`)
### Firmware (`max30102.h/.c`, `watch_state.h/.c`, `watch_faces.h/.c`, `ui.h/.c`, `gadgetbridge.h/.c`, `main.c`, `prj.conf`)
- **Auto-Detecting MAX30102 Driver (`src/sensors/max30102.c`):** Probes `I2C1 @ 0x57` (`PART_ID == 0x15`) cleanly on boot so watches without the sensor see zero errors and zero power drain. Runs on-demand dual Red+IR FIFO sampling (~25 Hz effective after 4× averaging) with pure-integer DC removal, adaptive peak-interval BPM detection, ratio-of-ratios SpO₂ over 25-sample windows, a 48-sample PPG pulse waveform ring buffer, a 45 s safety auto-stop timeout, and strict `<1 µA` hardware shutdown (`MODE_CFG = 0x80`) whenever idle or sleeping.
- **Heart Rate & SpO₂ Applets (Launcher Expanded `10 → 12`):**
  - When **MAX30102 is present:** Auto-starts sampling on open, shows large `28 px` live BPM / SpO₂%, live PPG waveform sparkline (**HR**), perimeter SpO₂ gauge arc (**SpO₂**), cross-readout pill, `Start / Stop` toggle, and quick `HR ↔ SpO2` switch pill. Leaving either applet shuts down LEDs immediately.
  - When **sensor is absent:** Displays a clean **`MAX30102 Not Found`** card with wiring pinout (`3V3, GND, D4, D5`) and a **`Retry Scan`** button (`ws_hr_request_reprobe()`).
- **Watch Face HR Telemetry Complication (`WF_COMP_HR`):** Added a tappable mini heart icon + BPM readout on **Pilot** (`-56, +19`), **Digital** (`0, -50` centered, or `+44, -50` alongside Dual TZ), and **Orbital** (`-44, +22`). Stays **completely hidden/empty** when no MAX30102 is detected.
- **BLE & Diagnostics:** Added `gadgetbridge_tx_hr()` (`{"t":"act","stp":0,"hrm":...,"spo2":...,"rt":1}`) forwarded from `ble_thread` at `>= 5 s` cadence straight into the Android companion app's Room `heart_rate_samples` table, plus `hr_ok`/`bpm`/`spo2` in `xw_diag`. Bumped `XW_FW_VERSION` / `CONFIG_BT_DIS_FW_REV_STR` to **`2.2.0`**.
- **BLE OTA Reliability:** Lowered Nordic DFU Packet Receipt Notifications (`PRN`) from `12` → **`8`** in `OtaUpdateController.kt` (matches `Adafruit_nRF52_Bootloader` buffer limit) and expanded `make_ota_zip.py` default `--sd-req` to `0x0123,0x0100,0x00B6,0xFFFE`.

---

## 2026-12-25 (Full-Lifecycle BLE OTA Progress Modal + Watch Bookend Screens `v2.1.2`)
### Android Companion App (`OtaUpdateController.kt`, `OtaProgressModal.kt`, `MainActivity.kt`, `DashboardScreen.kt`, `ControlsScreen.kt`)
- Added **`VALIDATING`** and **`RECONNECTING`** OTA stages so the app stays active after the DFU transfer finishes until the watch actually reboots, reconnects over BLE, and confirms its new `xw_ver` (25 s timeout fallback).
- Added a dedicated dark-horology **`OtaProgressModal`** with a `136 dp` circular radial gauge (percentage + live `kB/s` speed during download/upload, spinning indeterminate arc during reboot/scan/verify/reconnect), a 6-step visual checklist, and a clear note explaining why the watch screen stays dark during `AdaDFU` flash writes.
- Added `overlayVisible` / **View Progress** controls so hiding the modal never loses status; Dashboard and Controls cards now use `otaState.isActive` and indeterminate progress bars on non-percentage stages.

### Firmware (`v2.1.2` — `watch_state.h/.c`, `slot_mode.c`, `gadgetbridge.c/.h`, `ui.h/.c`, `main.c`, `prj.conf`)
- Added atomic `ws_set/take_ota_entering()` and `ws_set/take_just_updated()` flags.
- **`xw_ota`** now wakes the watch and renders a full-circle **"BLE UPDATE / ENTERING DFU"** splash (`1000 ms` delay before cold-booting into `AdaDFU`).
- Persisted firmware version in NVS (`"xw/fwver"`); on the first boot after an upgrade, the watch automatically displays an emerald **"UPDATE COMPLETE — v2.1.2 ✓"** confirmation modal (auto-dismisses after 4 s or tap to close).
- Bumped `XW_FW_VERSION` and `CONFIG_BT_DIS_FW_REV_STR` to **`2.1.2`** and packaged `zephyr.uf2` + `xiaowatch_ota.zip`.

---

## 2026-12-25 (Live Remote BLE Config Refresh `v2.1.1` + 1:1 Watch Face Previews)
### Firmware (`v2.1.1` — `watch_state.h/.c`, `gadgetbridge.c/.h`, `watch_faces.c`, `main.c`, `prj.conf`)
- Added atomic **`ws_cfg_get_gen()`** configuration generation counter incremented whenever any watch setting changes (`watch_face`, `accent_theme`, `night_red_mode`, `dual_tz_offset_h`, `time_format_12h`, `brightness_pct`, `sleep_timeout_sec`, `wrist_wake_en`, `alert_mode`, `step_goal`, `ble_enabled`).
- Updated `xw_cfg_set` to wake the watch UI immediately (`ws_activity_tagged("ble_cfg")`) when remote changes arrive from the Android companion app.
- Updated `wf_refresh_style()` to rebuild immediately on remote `watch_face` switches (notifying `g_on_change` for the Faces applet) and refresh 12H/24H formatting live, polled on the LVGL UI thread and on wake from sleep.
- Bumped `XW_FW_VERSION` and `CONFIG_BT_DIS_FW_REV_STR` to **`2.1.1`** (keeping Gadgetbridge's `{"t":"ver","fw":"1.1.023","hw":"BANGLEJS"}` intact) and packaged `zephyr.uf2` + `xiaowatch_ota.zip`.

### Android Companion App (`WatchFacePreview.kt`)
- Rebuilt **Digital**, **Pilot**, and **Orbital** Canvas previews on exact `240×240` GC9A01A firmware coordinates (`u = r / 120f`) with `fontMetrics` vertical centering (`drawCenteredTextMiddle`).
- **Digital** now faithfully matches `build_face_digital()` + `digital_bg_draw_cb()`: dual side bezel arcs (left Steps, right Battery filling upward with radial ticks), top beveled calendar pill, dead-centered bold `HH:MM`, flanked `AM/PM` + `SS` tactical rule strip, split `STEPS | POWER` row with vertical divider, and bottom bordered `BLE SYNC` / `BLE ADV` pill.
- Aligned **Pilot** (hour numerals, 12 o'clock lume triangle + halo, recessed weather pill, emerald day-of-week, beveled date aperture, 6 o'clock battery subdial well, sword hands + red lollipop second hand) and **Orbital** (side Steps/Battery arcs, outer live seconds sweep + orbital pip, 60-tick chapter ring, 12 o'clock diamond, top date/weather pills, 9 o'clock BLE dot, 3 o'clock steps, 6 o'clock battery, Dauphine hands).

---

## 2026-12-25 (Native Android Companion App + Backward-Compatible `xw_*` BLE Extensions)
### Android Companion App (`android/` — Kotlin + Jetpack Compose, Material 3, Pixel 10a / API 36)
- **Full Gadgetbridge-Compatible BLE NUS Engine (`BleWatchManager`, `WatchProtocol`, `XiaoWatchBleService`):**
  - Coroutine-serialized GATT write queue with `requestMtu(247)`, dynamic chunking, line-buffered RX, and auto-reconnect tuned for the watch's slow-advertising sleep (`1000–1280 ms`).
  - `CompanionDeviceManager` pairing + persistent `connectedDevice` foreground service + `BootReceiver`.
  - Automatic on-connect sync (`setTime`/`E.setTimeZone` → `actfetch` → Open-Meteo weather → Android Calendar → `xw_*` probe) + 30-min weather / 60-min time & calendar refresh loop.
- **Complete Gadgetbridge Replacement Bridges:**
  - Notifications (`XiaoWatchNotificationListener`) with per-app allowlist/all-apps toggle, emoji-to-ASCII sanitization, updates (`notify~`), and two-way dismissal (`notify-`).
  - Active `MediaSessionManager` bridge (`musicinfo`/`musicstate` + play/pause/next/prev/volume controls).
  - Incoming Call bridge (`CallBridge`) with contact-name lookup and `TelecomManager` accept/reject.
  - Built-in **Open-Meteo Weather** (GPS or manual city search via geocoding API, °F/°C toggle, WMO→OWM code mapping — no Breezy Weather needed).
  - Direct **Android CalendarContract** reader (per-calendar picker, next 16 events, exact UTC midnight preservation for all-day events).
  - **Find Watch** / **Find Phone** (alarm ringtone + vibration + Stop notification).
- **Local Health & Activity DB (`XiaoWatchDatabase` — Room):** Stores 10-minute `actfetch` + live `act` buckets and MAX30102-ready `heart_rate_samples` with 24-hour and 7-day charts.
- **5-Tab Dark Horology Compose UI:** Watch Dashboard (live round watch face preview hero, quick actions, 2×2 glance cards, scanner sheet, User Guide shortcut), Health, Controls (live 3-face Watch Face Gallery, 5 accent themes, Night Red, Dual TZ, brightness, timeout, 12h/24h, lift-to-wake, Alert Mode, 3-slot alarms, Weather/Calendar), Alerts (Pixel permissions checklist + app filter), and live BLE NUS Console + Power Diagnostics.
- **Built-In Searchable User Guide (`GuideScreen.kt`):** Accessible from the top-bar `?` icon and Dashboard card, featuring a visual 5-panel navigation cross diagram, category chips, searchable accordions, safety warnings (LiPo polarity, side power switch, Rev 1.1+ DIP switches), assembly/printing tips, and troubleshooting reference.
- **Unit Tests:** `WatchProtocolTest` covers time/TZ formatting, JSON escaping, emoji stripping, UTC all-day calendar preservation, WMO weather mapping, and Gadgetbridge/`xw_*` parsing.

### Firmware (`zephyr/src/ble/gadgetbridge.c`, `slot_mode.h/.c`, `prj.conf` — `v2.1.0`)
- Added strictly additive, backward-compatible `xw_cfg_get`, `xw_cfg_set`, `xw_alarm_get`, `xw_alarm_set`, and `xw_diag_get` JSON handlers over NUS so the Android app can remotely edit watch settings/alarms and inspect power diagnostics. Zero unsolicited traffic — **100% compatible with Gadgetbridge**.
- Added **`xw_ota` remote BLE DFU reboot trigger** (`NRF_POWER->GPREGRET = 0xA8U`, `DFU_MAGIC_OTA_RESET` → cold-boots straight into Adafruit's `AdaDFU` BLE bootloader after sending `{"t":"xw_ota_ack"}` and saving NVS state).
- Added semver reporting (`XW_FW_VERSION = "2.1.0"`, `CONFIG_BT_DIS_FW_REV_STR="2.1.0"`) in `xw_cfg` and `xw_diag` `"ver"` fields while keeping Gadgetbridge's `{"t":"ver","fw":"1.1.023","hw":"BANGLEJS"}` unchanged.
- Added pure-Python **`scripts/make_ota_zip.py`** packager (Nordic Legacy DFU `.zip` with CRC-16-CCITT `zephyr.dat` + `manifest.json`).

### Android BLE OTA & GitHub Release Checker (`android/.../ota/`)
- Added `FirmwareUpdateRepository` (checks `thefoeyouknow/XiaoWatch` `/releases/latest`, compares semver, downloads `.zip` OTA asset to cache).
- Integrated **`no.nordicsemi.android:dfu:2.9.0`** (`XiaoWatchDfuService` + `OtaUpdateController`) with automatic `xw_ota` reboot → `AdaDFU` scan → progress bar → automatic reconnect.
- Auto-checks GitHub Releases once when a connected watch reports its `xw_ver`, surfaces an update card on **Dashboard** and a full **Firmware & BLE OTA** card on **Controls**, and always asks for explicit user confirmation before downloading/flashing.

---

## 2026-12-25 (MAX30102 Optical HR Back Cover + Curved-Horn Ergonomic Case & Bambu P1S Configs)
### 3D CAD (`cad/xiaowatch_case_AI.scad`, `cad/xiaowatch_case_hr.stl`, `cad/xiaowatch_back_hr_pod.stl`, `cad/xiaowatch_case_AI.3mf`)
- **Single-Piece Centered MAX30102 Optical Pod Back Cover (`max_layout = "center_pod"`):**
  - Added drop-in pocket (`15.96 × 20.86 mm` with `0.18 mm/side` clearance) for the **MH-ET LIVE MAX30102** HR/SpO2 board (`cad/MAX30102_MH_ET_LIVE_BOARD_v8.step/.stl`), seating bare PCB edges dead-flat so the optical IC and `2.49 mm` SOT-23 regulators carry zero compressive load.
  - Added unified `14.20 × 15.70 mm` SMD/pad relief well shielded behind `0.40 mm` solid PETG skin (`max_ldo_skin = 0.40 mm`), plus a chamfered `6.10 × 3.80 mm` optical window dead-centered at `(0, 0)`.
  - Sculpted 3-stage soft-shoulder ergonomic wrist pod (`max_pod_h = 1.55 mm`) keeps outer visible case rim slim at **`15.77 mm`** (`17.32 mm` pod apex over glass; preserves full clearance for unmodified Round Display + stock XIAO + `501522` LiPo over microSD).
  - Also includes selectable presets for `offcenter_flat`, `center_flat`, `none` (standard v2), and `part = "cutaway_hr"` X-Z cross-section with ghost reference parts.
- **Flush M2 Screw Counterbores:** Widened to `Ø4.50 mm`, deepened to `1.55 mm` inside the pod flange (preserving `5.60 mm` boss pass-through for existing **M2 × 10 mm** screws), and added `0.20 mm × 45°` wrist-side comfort chamfers.
- **Dress/Sport Curved-Horn Integrated Lugs:** Replaced boxy lug ears with a 16-station `G1`-tangent cubic Bezier loft emerging smoothly from the round mid-case (`~49°` off 12/6 o'clock) right below the bezel, tapering to a refined `3.40 mm` chamfered nose, with spring bars lowered `1.05 mm` (`lug_pin_from_rear = 3.15 mm`) for wrist stability and MAX30102 optical lock while remaining **100% support-free on the lugs** (`Z = 0` flat heels, `<= 45°` lift).
- **Continuous Wrist-Tuck Profile & 2-Stage Bezel:** Paired `bottom_chamfer = 0.90 mm` with an inward-tapered back-cover flange (`R = 23.05 → 22.35 mm`) to eliminate the seam step, refined the top bezel into a 2-stage machined-style chamfer (`1.60 mm`), lowered `strap_pocket_h` to `6.00 mm`, and aligned 3 o'clock crown guards cleanly to the lower bevel. Verified zero interference via CGAL `check_overlap`.
- **Bambu Studio Print Profiles (`cad/bambu_studio/`):** Added directly importable Bambu Lab P1S (`0.4 mm` nozzle) Process + Filament JSON configs for **PETG** (low-gloss `245 °C`, `0.12 mm` precision / `0.16 mm` first layer = exact 3-layer `0.40 mm` LDO skin, `0.20 mm` support Z-gap) and **ABS** (`99.5%` shrinkage compensation for exact `43.50 mm` glass bore fit, `5 mm` brim, `100 °C` bed, aux fan OFF).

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

# XiaoWatch Zephyr Roadmap

Hardware target: Seeed XIAO nRF52840 Sense + Seeed 1.28" Round Display (`GC9A01A` 240×240, `0x2E` touch, `PCF8563` RTC, `LSM6DS3TR-C` IMU, 64 GB FAT32 microSD / `µSonicSD` dual-mode slot).

---

## Phase 1 — Slot Mode, Persistence, Safety, Power & UI Polish *(Complete & Hardware-Verified)*
- [x] Runtime-selectable microSD slot mode (`SD + USB` PID `0x8046` ↔ `µSonicSD` PID `0x8045`) with safe `SPI3`/`PWM1`/`PWM2`/`NFC1` pin-muxing
- [x] Non-blocking `µSonicSD` haptic + PAM8302AAS audio tone sequencer (`<1 µA` idle)
- [x] NVS persistence for watch settings (`xw/cfg`) and daily steps (`xw/steps`)
- [x] USB Device Stack Next (`usbd_cdc_acm` + `usbd_msc`), VBUS-gated enable, DTR-gated console ring buffer
- [x] Buttonless 1200-baud DFU (`scripts/flash_zephyr.py`) + Settings hold-to-DFU button
- [x] 45 s hardware `WDT0`, `.noinit` crash breadcrumbs, and FatFS flight recorder (`/SD:/WATCH.LOG`) with clean USB MSC handoff
- [x] 59.1 h battery soak verified (0 faults, `99.2%` deep sleep, `0.78%/hr` ≈ 5.3 days/charge), 6 s quick-glance wake, batched SD flushes, tuned wrist-wake/pedometer, and 1:1 Gadgetbridge step sync
- [x] Commercial UI polish (53 px tabular DIN clock, anti-aliased direct RGB565 horology, zero-cost vertical gradients) + zero-overhead 2-panel compositor (`128 ms → ~45 ms` USB / `~30 ms` battery)
- [x] Committed on `zephyr-migration`

---

## Phase 2 — Alarms & Haptics *(Firmware Complete; Ready for `µSonicSD` PCB Bring-Up)*
- [x] 3 configurable alarms persisted in NVS (`xw/alm`: `hour`, `minute`, `enabled`, `daily/once`)
- [x] On-watch Alarm Manager applet in ZeppOS App Launcher (instant ON/OFF switches + inline `HH:MM` editor + live `Test` ring preview)
- [x] Deep-sleep RTC wake on alarm minute match (reuses existing 30 s sensor sleep tick, zero extra sleep power) + 60 s unattended auto-timeout
- [x] Full-screen **Snooze (+5 min) / Dismiss** modal with pulsing concentric coral/amber ring (visual fallback in `SD + USB` mode)
- [x] Expanded `µSonicSD` haptic + audio engine (`USONIC_PAT_ALARM`, `USONIC_PAT_CALL`, `USONIC_PAT_FIND`, `USONIC_PAT_CLICK`, `USONIC_PAT_TEST_VIBE`), NVS-persisted Alert Mode (`Both` / `Vibe` / `Mute`), and independent **Vibe** & **Chime** bench-test buttons in Slot & Haptics applet

---

## Phase 3 — Health Metrics Maintenance *(Complete & Hardware-Verified)*
- [x] Upgrade live step storage in RAM + NVS (`xw/health`, seamless `xw/steps` legacy migration) to a **timestamped 24-hour rolling ring buffer** (144 × 10-minute buckets, matching Gadgetbridge's native Bangle.js Health format while aggregating into the 24-hour UI chart)
- [x] In `SD + USB` mode, flush completed buckets alongside `/SD:/WATCH.LOG` (reusing the single FatFS mount burst & `usb_owns_sd` lock) to `/SD:/HEALTH.CSV` (plus midnight daily rollups to `/SD:/DAILY.CSV`)
- [x] Preserve seamless offline buffering in RAM/NVS when USB MSC owns `D:\` or when running in `µSonicSD` mode
- [x] Optional Gadgetbridge historical health sync (`GB({"t":"actfetch","ts":...})`) over BLE NUS + `scripts/analyze_watch_log.py --health` CLI summary

---

## Phase 4 — Native Android Companion App (`android/`) *(In Progress — v1 Built)*
- [x] Kotlin + Jetpack Compose (Material 3) companion app under `android/` (`minSdk 26`, `targetSdk 36`, Pixel 10a ready)
- [x] Full Gadgetbridge BLE NUS parity: Time/TZ, Notifications (per-app filter + two-way dismiss), MediaSession bridge, Incoming Calls, built-in Open-Meteo Weather, native CalendarContract sync (16 events, UTC all-day safe), Find Watch/Phone, and `actfetch` Room DB with 24h/7d charts + MAX30102 HR readiness
- [x] Backward-compatible `xw_*` firmware extensions (`xw_cfg_get/set`, `xw_alarm_get/set`, `xw_diag_get`) for phone-side settings, 3-slot alarms, and live power diagnostics + NUS console
- [ ] Optional Android Health Connect export (steps & MAX30102 HR/SpO2)
- [ ] Favorite Contacts sync + wrist-initiated outbound calling (`TelecomManager`)
- [ ] Wireless BLE log pull (`/SD:/WATCH.LOG`) & custom watchface background image uploader
- [x] Wireless BLE DFU (`xw_ota` → Adafruit `AdaDFU` `0xA8` + Nordic Android DFU library + GitHub Releases auto-check with user confirmation + `scripts/make_ota_zip.py`)

## Phase 5 — Future / Exploratory Ideas
- [ ] On-demand PDM microphone utilities (strictly power-gated OFF in sleep):
  - Voice memo recorder to `/SD:/MEMOS/*.WAV` (16 kHz / 16-bit mono PCM)
  - Round-bezel chromatic instrument tuner (integer pitch detection, no FPU)
  - Calibrated relative dB / ambient noise meter
  - Case-knock / whistle trigger while awake or alarm ringing
  - Overnight room-noise / snore logger while on USB power
  - Empirical chest-contact stethoscope / IMU seismocardiography test

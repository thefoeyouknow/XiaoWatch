# XiaoWatch Zephyr OS Migration Guide

## 1. Executive Summary

This guide outlines the complete migration plan from the legacy Arduino/PlatformIO architecture to **Zephyr OS** for the **XiaoWatch** (Seeed XIAO nRF52840 Sense + Seeed 240x240 Round Display).

### Why Zephyr OS?

| Feature | Legacy Arduino / Adafruit nRF52 | Zephyr RTOS |
| :--- | :--- | :--- |
| **Architecture** | Monolithic `setup()` and 5,486-line `loop()` | Clean, preemptive multi-threading (UI, BLE, Sensors) |
| **Power Management** | Manual sleep hacks, ~15-20 mA average, prone to missed watchdog kicks | Native kernel power management (`CONFIG_PM`), automatic tickless idle, sub-50 µA deep sleep |
| **Display & UI** | Adafruit GFX + custom display patch, synchronous SPI transfer | Native Zephyr display subsystem with direct LVGL module integration (`CONFIG_LVGL=y`) |
| **Touch Input** | Manual I2C polling in loop | Event-driven Zephyr Input subsystem (`CONFIG_INPUT_CST816S=y`) |
| **Bluetooth LE** | Adafruit Bluefruit library | Production-grade Zephyr Bluetooth LE stack with native NUS support |
| **Hardware Config** | Hardcoded `#define` pin numbers across multiple files | Standardized Devicetree overlay (`.overlay`) |

---

## 2. Source Code Preservation Summary

The original, working Arduino firmware (version **v1.1.023**) has been preserved across multiple redundant layers:

1. **Git Baseline Branch (`arduino-baseline`)**:
   - Frozen initial commit `cfee0a6`: *"feat: Baseline snapshot of XiaoWatch v1.1.023 (Arduino/PlatformIO)"*
   - Permanent Git Tag: `v1.1.023-arduino-baseline`
   - You can return to this exact Arduino baseline at any time with:
     ```bash
     git checkout arduino-baseline
     ```
2. **Standalone Full Backup Archive**:
   - Located at: `archive/XiaoWatch_v1.1.023_Arduino_FullBackup.zip` (1.63 MB)
   - Contains the exact snapshot of all sources, fonts, scripts, and configurations prior to migration.
3. **Dedicated Migration Branch**:
   - Active migration work is isolated on git branch: `zephyr-migration`.

---

## 3. Hardware Mapping Matrix

| Peripheral | Board Function | Arduino Pin | Nordic nRF52840 Pin | Zephyr Devicetree Node |
| :--- | :--- | :--- | :--- | :--- |
| **GC9A01 Display** | Chip Select (CS) | `D1` | `P0.03` | `&spi2 { cs-gpios = <&gpio0 3 ...>; };` |
| | Data/Command (DC) | `D3` | `P0.29` | `cmd-data-gpios = <&gpio0 29 ...>;` |
| | SPI Clock (SCK) | `D8` | `P1.13` | `&spi2 { ... };` (default pin) |
| | SPI MOSI | `D10` | `P1.15` | `&spi2 { ... };` (default pin) |
| | Backlight (BL) | `D6` | `P1.11` | `disp_bl: <&gpio1 11 ...>;` |
| **CST816S Touch** | I2C Data (SDA) | `D4` | `P0.04` | `&i2c0 { ... };` |
| | I2C Clock (SCL) | `D5` | `P0.05` | `&i2c0 { ... };` |
| | Touch Interrupt | `D7` | `P1.12` | `irq-gpios = <&gpio1 12 ...>;` |
| **PCF8563 RTC** | Shared I2C (0x51) | `D4 / D5` | `P0.04 / P0.05` | `pcf8563: pcf8563@51 { ... };` |
| **Battery Monitor** | Round Display AIN | `D0` | `P0.02` (AIN0) | `&adc { channel@0 { ... NRF_SAADC_AIN0 }; };` |
| **LSM6DS3 IMU** | Onboard Sense I2C | Internal | `P0.07 (SDA), P0.27 (SCL)` | `&i2c1 { lsm6ds3tr_c@6a { ... }; };` |

---

## 4. Zephyr Project Structure

The Zephyr application is organized into modular components under `zephyr/`:

```
zephyr/
├── CMakeLists.txt              # Application build configuration
├── prj.conf                    # Kconfig options (BLE, LVGL, Drivers, PM)
├── boards/
│   ├── seeed_xiao_ble.overlay  # Devicetree hardware definitions
│   └── seeed_xiao_ble_sense.overlay
└── src/
    ├── main.c                  # RTOS entry point & thread orchestrator
    ├── ui/                     # LVGL UI subsystem
    │   ├── ui.h
    │   ├── ui.c                # Clock face, tiles, notification popups
    │   ├── fontawesome.c       # FontAwesome 7 glyphs
    │   └── Teams.c             # Microsoft Teams status icons
    ├── ble/                    # Bluetooth subsystem
    │   ├── ble_nus.h / .c      # Nordic UART Service (NUS) GATT implementation
    │   └── gadgetbridge.h / .c # Bangle.js JSON parser & transmitter
    └── sensors/                # Hardware sensor drivers
        ├── battery.h / .c      # SAADC battery voltage divider reader & SoC LUT
        └── rtc_sync.h / .c     # PCF8563 RTC synchronization
```

---

## 5. RTOS Thread Architecture

Instead of running everything sequentially inside a blocking `loop()`, XiaoWatch on Zephyr uses three dedicated, preemptive threads:

```mermaid
graph TD
    subgraph Zephyr RTOS Kernel
        T1[UI Thread - Priority 5] -->|Drives| LVGL[LVGL lv_timer_handler]
        T2[BLE Thread - Priority 6] -->|Dispatches| GB[Gadgetbridge JSON Protocol]
        T3[Sensor Thread - Priority 7] -->|Samples| SENSORS[Battery SAADC & RTC Sync]
    end

    LVGL -->|Renders| GC9A01[GC9A01 Display via SPIM]
    CST816S[CST816S Touch] -->|Interrupt Events| LVGL
    GB -->|Notifications| LVGL
    SENSORS -->|State of Charge %| LVGL
    SENSORS -->|Time Updates| LVGL
```

- **`ui_thread` (Priority 5, 4KB stack)**: Handles LVGL timers, dirty area rendering, touch input processing, and screen sleep/wake transitions.
- **`ble_thread` (Priority 6, 2KB stack)**: Manages Gadgetbridge telemetry (periodic status, battery level, step counts) and incoming notifications.
- **`sensor_thread` (Priority 7, 2KB stack)**: Reads SAADC voltage divider every second, calculates LiPo battery SoC %, and syncs time with PCF8563 RTC.

---

## 6. Development Environment Setup & Build Instructions

### Prerequisites
1. **West & Python**: Already installed (`west v1.5.0` at `C:\Users\MikeS\AppData\Local\Programs\Python\Python313\Scripts\west.exe`).
2. **Zephyr SDK**:
   If not yet installed, download the Zephyr SDK bundle (v0.16.x or newer):
   ```powershell
   # Install Zephyr SDK (ARM toolchain)
   cd C:\
   # Extract zephyr-sdk-<version> to C:\zephyr-sdk
   # Run setup:
   cd C:\zephyr-sdk
   setup.cmd
   ```

### Building & Flashing with `scripts/build_zephyr.py`

A dedicated build and flash pipeline has been provided:

```powershell
# In project root:
py -3 scripts/build_zephyr.py seeed_xiao_ble
```

This automated script will:
1. Execute `west build -b seeed_xiao_ble zephyr -d zephyr/build`
2. Automatically locate the generated `zephyr.hex` or `zephyr.bin`
3. Convert the binary to `zephyr.uf2` using `scripts/uf2conv.py` with family code `0xADA52840` (nRF52840)
4. Scan for the mounted Xiao drive (or trigger 1200-baud touch to enter bootloader) and flash the device automatically.

### Manual Build Commands

If you prefer building directly with `west`:

```powershell
# 1. Compile
west build -b seeed_xiao_ble zephyr -d zephyr/build

# 2. Convert to UF2
py -3 scripts/uf2conv.py zephyr/build/zephyr/zephyr.hex -c -f 0xADA52840 -o zephyr/build/zephyr/zephyr.uf2

# 3. Flash
# Copy zephyr.uf2 to the XIAO-BOOT USB drive
```

---

## 7. Migration Roadmap

- [x] **Phase 0: Preservation**
  - Git repository initialized.
  - Frozen baseline commit and tag (`v1.1.023-arduino-baseline`).
  - Standalone zip archive (`archive/XiaoWatch_v1.1.023_Arduino_FullBackup.zip`).
- [x] **Phase 1: Zephyr Skeleton & Hardware Abstraction**
  - Devicetree overlay for GC9A01, CST816S, PCF8563, and Battery ADC.
  - Complete `prj.conf` with LVGL, BLE, Sensors, and Power Management configs.
  - RTOS thread structure in `zephyr/src/main.c`.
- [x] **Phase 2: Core Subsystems Porting**
  - Nordic UART Service (NUS) GATT implementation.
  - Gadgetbridge protocol parser & telemetry.
  - Battery ADC driver with LiPo SoC curve.
  - PCF8563 RTC time synchronization.
  - LVGL 240x240 tileview layout with FontAwesome and Teams icons.
- [ ] **Phase 3: Hardware Verification on Device**
  - Connect Xiao BLE Sense to PC via USB.
  - Run `py -3 scripts/build_zephyr.py`.
  - Validate display rendering and touch gestures.
- [ ] **Phase 4: Low-Power Optimization & Pedometer**
  - Enable hardware pedometer interrupt on LSM6DS3 (`CONFIG_LSM6DS3_TRIGGER_GLOBAL_THREAD=y`).
  - Enable tickless idle power profiling (target < 50 µA during sleep).

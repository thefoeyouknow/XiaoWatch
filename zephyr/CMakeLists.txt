cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(xiaowatch_zephyr)

# Disable nrfx_spim_uninit() Errata 195 reset (0x4002F004=1) during runtime bus sharing:
# spi_nrfx_spim.c calls nrfx_spim_uninit() on every Display (32MHz) <-> SD (8MHz) switch,
# which otherwise wipes SPIM3->PSEL.* to 0xFFFFFFFF! Instead, main.c applies Errata 195
# explicitly when suspending SPI3 for sleep, and PM_DEVICE_ACTION_RESUME restores pinctrl.
zephyr_compile_definitions(USE_WORKAROUND_FOR_ANOMALY_195=0)

target_include_directories(app PRIVATE
    src
    src/ui
    src/ble
    src/sensors
    src/periph
)

target_sources(app PRIVATE
    src/main.c
    src/watch_state.c
    src/ui/ui.c
    src/ui/watch_faces.c
    src/ui/font_din_58.c
    src/ui/fontawesome.c
    src/ble/ble_nus.c
    src/ble/gadgetbridge.c
    src/sensors/battery.c
    src/sensors/rtc_sync.c
    src/sensors/imu.c
    src/sensors/max30102.c
    src/periph/slot_mode.c
    src/periph/usonic.c
    src/periph/flight_log.c
    src/periph/health_log.c
    src/periph/power_track.c
    src/periph/alarms.c
    src/periph/sd_media.c
)

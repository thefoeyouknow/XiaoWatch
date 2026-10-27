cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(xiaowatch_zephyr)

target_include_directories(app PRIVATE
    src
    src/ui
    src/ble
    src/sensors
)

target_sources(app PRIVATE
    src/main.c
    src/watch_state.c
    src/ui/ui.c
    src/ui/fontawesome.c
    src/ui/Teams.c
    src/ble/ble_nus.c
    src/ble/gadgetbridge.c
    src/sensors/battery.c
    src/sensors/rtc_sync.c
    src/sensors/imu.c
)

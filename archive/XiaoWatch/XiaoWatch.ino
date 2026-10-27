#include <Adafruit_LittleFS.h>
#include <InternalFileSystem.h>

/*
 * XiaoWatch v1.1.023 - Complete Gadgetbridge Protocol
 * Hardware: Seeed Xiao nRF52840 Sense + Xiao Round Display
 * Features: Pilot Face, Battery Monitor, Sleep Mode, Status Icons
 *
 * HARDWARE RESTRICTIONS (CRITICAL):
 * - NO Neopixels are used.
 * - NO IO16 is used.
 * - NO GPS hardware
 * - NO heart rate sensor (yet)
 *
 * UPDATES:
 * - VERSION: Bumped to v1.1.023.
 * - NAVIGATION: Implemented custom gesture detection system to fix unreliable tile switching (first swipe failures).
 * - GADGETBRIDGE: Fixed BLE transmission timing and RX parsing capacity to resolve malformed message errors.
 * - SD CARD: Removed all SD card functionality, freeing pins D2, D8, D9, D10 for other uses (e.g., vibration motor, buzzer).
 * - GADGETBRIDGE: Complete Bangle.js protocol implementation
 *   - Full TX functions: status, version, activity, findPhone, music, call, notify, info/warn/error
 *   - Full RX handlers: notify, music, call, alarm, find, vibrate, weather, act, actfetch, calendar, nav
 *   - Realtime activity support with configurable interval
 *   - Navigation messages parsed and stored
 *   - Calendar events stored (up to 10)
 * - Protocol reference: https://www.espruino.com/Gadgetbridge
 */

// Battery Charging LUT Logging
#define MAX_LOG_ENTRIES 100
struct ChargeLogEntry {
  unsigned long timestamp;
  float voltage;
  int soc;
};
ChargeLogEntry charge_log[MAX_LOG_ENTRIES];
int log_index = 0;
bool is_logging = false;
unsigned long last_log_time = 0;


#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_GC9A01A.h>
#include <lvgl.h>
#include "xw_lvgl_hal.h"  // LVGL v8/v9 portability layer
#include <LSM6DS3.h> // Requires "Seeed Arduino LSM6DS3" library
#include <bluefruit.h>
#include <nrf_wdt.h>  // Watchdog timer for stability
#include <ArduinoJson.h>  // For Bangle.js/Gadgetbridge JSON protocol
#include <time.h>

// ========== LVGL Image Assets ==========
// Using Font Awesome composite font from OTF
// Glyphs are mapped to ASCII characters in fontawesome.c

extern const lv_font_t fontawesome;
extern const lv_font_t Teams;

// Glyph character mappings from fontawesome.c (FontForge remapped to ASCII)
#define GLYPH_WALKING    "1"    // E554
#define GLYPH_LIST       "1"    // E554 (same as walking - update if different glyph needed)
#define GLYPH_HOURGLASS  "2"    // 23F3
#define GLYPH_STOPWATCH  "3"    // 23F1
#define GLYPH_BULLSEYE   "0"    // F8D9
#define GLYPH_TEAMS      "9"    // Teams icon from Teams.c
#define GLYPH_ALARM      "6"    // 23F0

// ==========================================
//               CONFIGURATION
// ==========================================

// --- PINS (Xiao nRF52840) ---
#define DISP_CS    D1
#define DISP_DC    D3
#define DISP_RST   -1
#define DISP_BL    D6 

#define TOUCH_SDA  D4
#define TOUCH_SCL  D5
#define TOUCH_INT  D7
#define TOUCH_RST  -1 

// Round Display battery voltage pin (NOT the XIAO's internal VBAT)
// Board defines PIN_VBAT as 32 (internal), but Round Display uses D0
#define ROUND_DISPLAY_VBAT_PIN  D0  // Round Display voltage divider output

// --- ADDRESSES ---
#define TOUCH_I2C_ADDR 0x2E  // CST816S
#define RTC_I2C_ADDR   0x51  // PCF8563
#define IMU_ADDR       0x6A  // LSM6DS3

// --- CONSTANTS ---
#ifndef PI
#define PI 3.1415926535f
#endif

// ==========================================
//           FORWARD DECLARATIONS
// ==========================================
void setup_ui();
void update_ui(bool full_update);
void check_battery();
void wake_up();

// Forward declarations for types used before their full definitions.
// Required because Arduino auto-generates function prototypes at the top
// of the compiled .cpp file, before these types are defined.
enum SaveQueueType : int;
struct Settings;

// ============================================================================
// Modal Helper — Fullscreen circular modal (most common pattern)
// Creates a 240x240 black, borderless, circular modal centered on screen.
// Use for all fullscreen overlays. Centralizes style for v9 migration.
// ============================================================================
static inline lv_obj_t * xw_create_modal_fullscreen() {
    lv_obj_t *modal = lv_obj_create(XW_SCREEN_ACTIVE());
    lv_obj_set_size(modal, XW_HOR_RES, XW_VER_RES);
    lv_obj_set_style_bg_color(modal, lv_color_black(), 0);
    lv_obj_set_style_border_width(modal, 0, 0);
    lv_obj_set_style_radius(modal, LV_RADIUS_CIRCLE, 0);
    lv_obj_center(modal);
    return modal;
}

// ============================================================================
// Gadgetbridge BLE Protocol (Bangle.js compatible - JSON over UART)
// Full protocol spec: https://www.espruino.com/Gadgetbridge
// ============================================================================

// TX: Watch → Phone
void gb_tx_status();                         // Battery status: bat, volt, chg
void gb_tx_version();                        // Firmware/hardware version (on connect)
void gb_tx_activity(bool realtime);          // Activity: ts, stp, hrm, mov, rt, act
void gb_tx_actfetch_state(const char* state);// Activity fetch: "start" or "end"
void gb_tx_find_phone(bool start);           // Find phone request
void gb_tx_music(const char* action);        // Music: play/pause/next/previous/volumeup/volumedown
void gb_tx_call(const char* action);         // Call: ACCEPT/REJECT/IGNORE
void gb_tx_notify(int id, const char* action, const char* msg);  // Notification response: DISMISS/OPEN/REPLY
void gb_tx_info(const char* msg);            // Info popup on phone
void gb_tx_warn(const char* msg);            // Warning popup on phone
void gb_tx_error(const char* msg);           // Error popup on phone
void gb_tx_gps_power(bool active);           // GPS power status
void gb_tx_alarm();                          // Send current alarm settings to phone

// RX: Phone → Watch
void gb_rx_parse(const char* json);          // Parse incoming GB({json}) messages

// Persistence
void queue_settings_save();
void save_settings_to_eeprom();
void queue_steps_save();

// UI Components
void build_diagnostics_modal();
void show_notification_popup(const char *text);
void show_alert_modal(bool is_alarm);
void check_alarm_trigger(uint8_t current_hour, uint8_t current_minute);
void update_alert_flash(); 

// ==========================================
//               GLOBAL OBJECTS
// ==========================================

// System State
uint32_t step_count = 0;
uint32_t step_goal = 5000;
bool is_sleeping = false;

// Notification System
#define MAX_NOTIFICATIONS 20
#define NOTIF_PAGE_WIDTH 220
enum NotificationType {
    NOTIF_GENERIC = 0,
    NOTIF_CALL = 1,
    NOTIF_MESSAGE = 2,
    NOTIF_REMINDER = 3,
    NOTIF_EMAIL = 4
};
struct Notification {
    char text[128];
    char sender[64];
    uint32_t timestamp;
    uint8_t color_r, color_g, color_b;
    NotificationType type;
};
Notification notification_history[MAX_NOTIFICATIONS];
uint8_t notification_count = 0;
uint8_t g_notif_current_index = 0;  // For navigation

char notif_buffer[256] = "No Notifications";
unsigned long last_input_time = 0; // For sleep timer

// Stopwatch State
bool sw_running = false;
unsigned long sw_start_time = 0;
unsigned long sw_elapsed_time = 0;
#define MAX_LAPS 20
unsigned long sw_lap_times[MAX_LAPS];
uint8_t sw_lap_count = 0;
unsigned long sw_last_lap_time = 0;

// Timer State
bool timer_running = false;
unsigned long timer_end_time = 0;
unsigned long timer_duration = 5 * 60 * 1000; // Default 5 mins
unsigned long timer_initial_duration = 5 * 60 * 1000;

// Alarm State
bool alarm_enabled = false;
uint8_t alarm_h = 7;
uint8_t alarm_m = 0;
bool alarm_is_pm = false;
bool alarm_fired_today = false;  // Prevents re-triggering same alarm
uint8_t alarm_fired_minute = 255; // Track which minute alarm fired
bool showing_alarm_preview = false;  // When true, digital clock shows alarm time
unsigned long alarm_preview_start = 0; // When preview started

// Alert State (for alarm/timer popups)
bool alert_active = false;
bool alert_is_alarm = false;  // true=alarm, false=timer
unsigned long alert_start_time = 0;
static lv_obj_t *g_alert_modal = NULL;

// Timezone offset (hours from UTC, set by Gadgetbridge)
int timezone_offset_hours = -6;

// Battery State
float bat_voltage = 0.0;
int bat_pct = 0;
bool is_charging = false;

// Charging LUT Logging State
enum ChargingLogState {
    LOG_IDLE,
    LOG_STARTING,
    LOG_LOGGING,
    LOG_FINISHED
};
static ChargingLogState g_charging_log_state = LOG_IDLE;
static unsigned long g_charging_log_start_time = 0;
static int g_charging_log_initial_soc = 0;
static unsigned long g_charging_log_last_log_time = 0;
static float g_last_stable_voltage = 0.0; // Voltage before charging started



// Flash Memory Settings Structure
#define EEPROM_ADDR_SETTINGS 0
#define EEPROM_ADDR_DAILY_STEPS 20
#define MAX_DAILY_HISTORY 30  // ~30 days of history

#pragma pack(1)
struct Settings {
    uint8_t brightness_level;
    uint16_t sleep_timeout_seconds;
    uint8_t use_24h_format;
    uint8_t alarm_enabled;
    uint8_t alarm_h;
    uint8_t alarm_m;
    uint8_t alarm_is_pm;
    uint16_t step_goal;
    uint16_t checksum;
} current_settings = {200, 30, 0, 0, 7, 0, 0, 5000, 0};
#pragma pack()

struct DailyStep {
    uint16_t date;  // Days since epoch (can calculate from RTC)
    uint16_t steps;
};

DailyStep daily_history[MAX_DAILY_HISTORY];
uint8_t daily_history_count = 0;

// Step persistence tracking
uint16_t step_count_date = 0;  // Date when step_count was started (for midnight reset)
unsigned long step_last_save = 0;  // Last time step_count was saved to flash
uint32_t step_count_at_last_save = 0;  // Value at last save (to detect changes)

// Gadgetbridge sync timers
unsigned long last_battery_sync = 0;  // For status (battery) sync
unsigned long last_steps_sync = 0;    // For activity (steps) sync

// ========== DEFERRED SAVE QUEUE (prevents blocking I/O freezes) ==========
enum SaveQueueType : int {
    SAVE_NONE = 0,
    SAVE_SETTINGS = 1,
    SAVE_STEPS = 2
};

struct DeferredSave {
    SaveQueueType type;
    unsigned long request_time;
};

static DeferredSave pending_save = {SAVE_NONE, 0};
static unsigned long last_deferred_save_check = 0;

static void request_deferred_save(SaveQueueType type) {
    // Only queue if nothing pending, or if this is higher priority
    if (pending_save.type == SAVE_NONE) {
        pending_save.type = type;
        pending_save.request_time = millis();
    }
}

// ========== WATCHDOG TIMER (for sealed device stability) ==========
static unsigned long last_watchdog_kick = 0;
const unsigned long WATCHDOG_KICK_INTERVAL = 5000;  // Kick every 5 seconds

void setup_watchdog() {
    // Enable watchdog with ~10 second timeout
    // Prevents indefinite I2C hangs from bricking the device
    nrf_wdt_behaviour_t behavior = NRF_WDT_BEHAVIOUR_RUN_SLEEP;
    nrf_wdt_reload_value_set(NRF_WDT, 10 * 32768);  // ~10 seconds
    nrf_wdt_task_trigger(NRF_WDT, NRF_WDT_TASK_START);
    last_watchdog_kick = millis();
    Serial.println("[WDT] Watchdog enabled (10s timeout)");
}

void kick_watchdog() {
    // Reload watchdog to reset timeout counter
    // Must be called regularly from main loop
    nrf_wdt_reload_request_set(NRF_WDT, NRF_WDT_RR0);
    last_watchdog_kick = millis();
}

// Temp State for Setup Modals
static lv_obj_t * g_timer_modal = NULL;
static lv_obj_t * g_alarm_modal = NULL;
static lv_obj_t * g_stepgoal_modal = NULL;
static lv_obj_t * g_settings_modal = NULL;
static lv_obj_t * g_sw_modal = NULL;  // Stopwatch modal
static unsigned long g_last_button_press = 0; // Debounce for modal buttons
static bool editing_alarm_hour = true;
static uint32_t temp_step_goal = 5000; 
static int temp_h = 0, temp_m = 0, temp_s = 0;
static bool temp_alarm_enabled = false;

// Diagnostics Modal State
static lv_obj_t * g_diagnostics_modal = NULL;
static uint8_t diag_unlock_step = 0;  // 0=idle, 1=tapped 12, 2=tapped 4, 3=tapped 8, 4=tapped 12, 5=tapped 12 again (unlocked)
static unsigned long diag_sequence_reset_time = 0;  // Timer for 5-second reset
static unsigned long diag_modal_tap_start_time = 0;  // Timer for triple-tap dismiss
static uint8_t diag_modal_tap_count = 0;  // Count taps within 2 seconds
static unsigned long diag_last_update_time = 0;  // Timer for live data updates

// Diagnostic label pointers for live updates
static lv_obj_t * diag_lbl_battery = NULL;
static lv_obj_t * diag_lbl_usb = NULL;
static lv_obj_t * diag_lbl_brightness = NULL;
static lv_obj_t * diag_lbl_imu_x = NULL;
static lv_obj_t * diag_lbl_imu_y = NULL;
static lv_obj_t * diag_lbl_imu_z = NULL;
static lv_obj_t * diag_lbl_touch_x = NULL;
static lv_obj_t * diag_lbl_touch_y = NULL;
static lv_obj_t * diag_lbl_rtc_batt = NULL;

// Settings State
uint8_t brightness_level = 200;  // 0-255
uint16_t sleep_timeout_seconds = 30;  // 5-120 seconds
bool use_24h_format = false;
bool return_to_clock = true;

// Hardware Objects
LSM6DS3 myIMU(I2C_MODE, IMU_ADDR);
BLEUart bleuart;
BLEDis bledis;  // Device Information Service
Adafruit_GC9A01A tft(DISP_CS, DISP_DC, DISP_RST);

// Teams Status Integration
#define TEAMS_STATUS_AVAILABLE     0
#define TEAMS_STATUS_IN_MEETING    1
#define TEAMS_STATUS_APPEAR_OFFLINE 2
#define TEAMS_STATUS_DND           3

static lv_obj_t *g_teams_modal = NULL;
static lv_obj_t *teams_status_buttons[4] = {NULL, NULL, NULL, NULL};
static uint8_t teams_current_status = TEAMS_STATUS_AVAILABLE;
static unsigned long teams_last_sync = 0;
const unsigned long TEAMS_SYNC_INTERVAL = 30000;  // 30 seconds

const char *teams_status_names[] = {"Available", "In Meeting", "Appear Offline", "Do Not Disturb"};

// UI Objects (Pointers)
lv_obj_t *tv = NULL;
lv_obj_t *tile_center = NULL;
lv_obj_t *tile_left = NULL;   
lv_obj_t *tile_right = NULL;  
lv_obj_t *tile_top = NULL;
lv_obj_t *tile_bottom = NULL;

// Widgets
lv_obj_t *g_digital_clock = NULL;      // Left part (hours + optional icon)
lv_obj_t *g_digital_colon = NULL;      // Colon, centered
lv_obj_t *g_digital_minutes = NULL;    // Right part (minutes)
lv_obj_t *g_digital_ampm = NULL;       // Separate AM/PM label (smaller font)
lv_obj_t *g_step_count_label = NULL;
lv_obj_t *g_step_arc = NULL;
lv_obj_t *g_notif_tile_scroller = NULL;  // Horizontal scroller in top tile
static lv_obj_t *g_notif_empty_label = NULL;  // "No Notifications" label

// Face Elements
lv_obj_t *g_line_hour = NULL;
lv_obj_t *g_line_min = NULL;
lv_obj_t *g_line_sec = NULL;
lv_obj_t *g_icon_alarm = NULL;
lv_obj_t *g_icon_timer = NULL;
lv_obj_t *g_numbers[12] = {NULL};  // Hour numbers (index 0=12, 1=1, 2=2, etc) for flashing

// Battery Display (Segmented)
lv_obj_t *g_bat_outline = NULL;
lv_obj_t *g_bat_bars[5] = {NULL, NULL, NULL, NULL, NULL};  // 5 segments

// Date Complication Widgets
lv_obj_t *g_label_dotw = NULL;   // 9 o'clock
lv_obj_t *g_label_month = NULL;  // 3 o'clock
lv_obj_t *g_cont_date_box = NULL;// 3 o'clock box
lv_obj_t *g_label_date_num = NULL; // Inside box

// Stopwatch/Timer Widgets
lv_obj_t *g_sw_label = NULL; 
lv_obj_t *g_sw_btn_label = NULL;
static lv_obj_t *g_sw_lap_btn_label = NULL;
lv_obj_t *g_sw_lap_list = NULL;  // Lap times list 
lv_obj_t *g_timer_label = NULL;
lv_obj_t *g_timer_btn_label = NULL;
lv_obj_t *g_timer_button = NULL;  // Button object for START/PAUSE
lv_obj_t *g_timer_bar = NULL;
lv_obj_t *g_alarm_sw = NULL;
lv_obj_t *g_alarm_time_label = NULL;
lv_obj_t *g_stepgoal_label = NULL;

// LVGL Buffer — declared in xw_lvgl_hal.h (xw_draw_buf, xw_buf)

const char* month_names[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
const char* day_names[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};

// ==========================================
//               DRIVER CLASSES
// ==========================================

class TouchDriver {
  public:
    TouchDriver() : x(0), y(0) {}
    bool begin() {
        pinMode(TOUCH_INT, INPUT_PULLUP); 
        Wire.beginTransmission(TOUCH_I2C_ADDR);
        uint8_t ret = Wire.endTransmission();
        if (ret != 0) {
            Serial.printf("[TOUCH] Begin failed with error: %d\n", ret);
            return false;
        }
        return true;
    }
    bool read() {
        if (digitalRead(TOUCH_INT) != LOW) return false;
        if (getPoint(&x, &y)) return true;
        return false;
    } 
    bool getPoint(int16_t *x, int16_t *y) {
        if (!x || !y) return false;
        
        // Write register request with error checking
        Wire.beginTransmission(TOUCH_I2C_ADDR);
        Wire.write(0x02);
        uint8_t ret = Wire.endTransmission(false);  // Repeated start
        if (ret != 0) {
            Serial.printf("[TOUCH] Write failed: %d\n", ret);
            return false;
        }
        
        // Request data with error checking
        int avail = Wire.requestFrom((uint8_t)TOUCH_I2C_ADDR, (uint8_t)6, 1);  // stop=1
        if (avail != 6) {
            Serial.printf("[TOUCH] Read failed: got %d bytes, need 6\n", avail);
            return false;
        }
        
        uint8_t data[6];
        for (int i = 0; i < 6; i++) data[i] = Wire.read();
        
        if ((data[0] & 0x0F) > 0) {
            *x = ((data[1] & 0x0F) << 8) | data[2];
            *y = ((data[3] & 0x0F) << 8) | data[4];
            return true;
        }
        return false;
    }
    int16_t x, y;
};

class ClockDriver {
  public:
    bool begin() {
        Wire.beginTransmission(RTC_I2C_ADDR);
        uint8_t ret = Wire.endTransmission();
        if (ret != 0) {
            Serial.printf("[RTC] Begin failed with error: %d\n", ret);
            return false;
        }
        return true;
    }
    void getDateTime(uint16_t* year, uint8_t* month, uint8_t* day, uint8_t* hour, uint8_t* minute, uint8_t* second) {
        if (!year) return;
        
        // Write register request with error checking
        Wire.beginTransmission(RTC_I2C_ADDR);
        Wire.write(0x02);
        uint8_t ret = Wire.endTransmission(false);  // Repeated start
        if (ret != 0) {
            Serial.printf("[RTC] Write failed: %d\n", ret);
            return;
        }
        
        // Request 7 bytes with error checking
        int avail = Wire.requestFrom((uint8_t)RTC_I2C_ADDR, (uint8_t)7, 1);  // stop=1
        if (avail != 7) {
            Serial.printf("[RTC] Read failed: got %d bytes, need 7\n", avail);
            return;
        }
        
        *second = bcdToDec(Wire.read() & 0x7F);
        *minute = bcdToDec(Wire.read() & 0x7F);
        *hour   = bcdToDec(Wire.read() & 0x3F);
        *day    = bcdToDec(Wire.read() & 0x3F);
        Wire.read(); 
        *month  = bcdToDec(Wire.read() & 0x1F);
        *year   = bcdToDec(Wire.read()) + 2000;
    }
    void setDateTime(uint16_t year, uint8_t month, uint8_t day, uint8_t hour, uint8_t minute, uint8_t second) {
        // Convert to BCD
        uint8_t sec_bcd = decToBcd(second);
        uint8_t min_bcd = decToBcd(minute);
        uint8_t hour_bcd = decToBcd(hour);
        uint8_t day_bcd = decToBcd(day);
        uint8_t month_bcd = decToBcd(month);
        uint8_t year_bcd = decToBcd(year - 2000);
        
        Wire.beginTransmission(RTC_I2C_ADDR);
        Wire.write(0x02); // Start at seconds register
        Wire.write(sec_bcd);
        Wire.write(min_bcd);
        Wire.write(hour_bcd);
        Wire.write(day_bcd);
        Wire.write(0x00); // Day of week (not used)
        Wire.write(month_bcd);
        Wire.write(year_bcd);
        uint8_t ret = Wire.endTransmission();
        if (ret != 0) {
            Serial.printf("[RTC] Set time failed: %d\n", ret);
        } else {
            Serial.println("[RTC] Time set successfully");
        }
    }
    void getLocalDateTime(uint16_t* year, uint8_t* month, uint8_t* day, uint8_t* hour, uint8_t* minute, uint8_t* second) {
        // Get UTC time from RTC
        getDateTime(year, month, day, hour, minute, second);
        
        // Apply timezone offset (assuming external timezone_offset_hours is accessible)
        // For simplicity, we'll handle this in the calling code
    }
  private:
    uint8_t bcdToDec(uint8_t val) { return ((val / 16 * 10) + (val % 16)); }
    uint8_t decToBcd(uint8_t val) { return ((val / 10 * 16) + (val % 10)); }
};

TouchDriver touch;
ClockDriver rtc;

// Helper to calc Day of Week (0=Sun, 6=Sat)
uint8_t getDayOfWeek(int y, int m, int d) {
    static int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    y -= m < 3;
    return (y + y/4 - y/100 + y/400 + t[m-1] + d) % 7;
}

// ==========================================
//           SETUP MODALS LOGIC
// ==========================================

// --- WAKE UP IMPL ---
void wake_up() {
    is_sleeping = false;
    last_input_time = millis();
    pinMode(DISP_BL, OUTPUT);
    update_ui(true);     // Update UI data
    lv_refr_now(NULL);   // Force complete display refresh
    delay(100);          // Allow refresh to settle
    // Ramp up backlight for smooth wake
    uint8_t target_brightness = brightness_level;
    if (bat_pct < 20 && !is_charging) {
        target_brightness = 30;
    }
    uint8_t step = target_brightness / 25;
    if (step == 0) step = 1;
    for (uint8_t b = 0; b < target_brightness; b += step) {
        analogWrite(DISP_BL, b);
        delay(10);
    }
    analogWrite(DISP_BL, target_brightness); // Ensure final value
    // Restart BLE advertising if we're not connected
    if (!Bluefruit.connected() && !Bluefruit.Advertising.isRunning()) {
        Bluefruit.Advertising.start(0);
    }
}

// --- TIMER SETUP ---
static void timer_save_event_cb(lv_event_t * e) {
    wake_up();
    lv_obj_t * parent = (lv_obj_t *)lv_event_get_user_data(e);
    lv_obj_t * roller_h = lv_obj_get_child(parent, 4); 
    lv_obj_t * roller_m = lv_obj_get_child(parent, 5); 
    lv_obj_t * roller_s = lv_obj_get_child(parent, 6); 

    uint16_t h = lv_roller_get_selected(roller_h);
    uint16_t m = lv_roller_get_selected(roller_m);
    uint16_t s = lv_roller_get_selected(roller_s);
    
    timer_initial_duration = (h * 3600000UL) + (m * 60000UL) + (s * 1000UL);
    if (timer_initial_duration == 0) timer_initial_duration = 1000; 
    timer_duration = timer_initial_duration;

    timer_running = false;
    char buf[16];
    if (h > 0) snprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, m, s);
    else snprintf(buf, sizeof(buf), "%02d:%02d", m, s);
    
    if(g_timer_label) lv_label_set_text(g_timer_label, buf);
    if(g_timer_btn_label) lv_label_set_text(g_timer_btn_label, "START");
    if(g_timer_bar) lv_bar_set_value(g_timer_bar, 100, LV_ANIM_OFF);

    // Close setup modal and show timer display modal
    XW_OBJ_DEL_ASYNC(g_timer_modal);
    g_timer_modal = NULL;
    
    // Show the timer countdown display
    show_timer_display();
}

static void show_timer_display() {
    // Create timer display modal
    if (g_timer_modal) return;  // Prevent duplicates
    
    g_timer_modal = xw_create_modal_fullscreen();

    // Circular progress bar
    g_timer_bar = lv_arc_create(g_timer_modal);
    lv_obj_set_size(g_timer_bar, 220, 220);
    lv_arc_set_rotation(g_timer_bar, 270);
    lv_arc_set_bg_angles(g_timer_bar, 0, 360);
    lv_obj_remove_style(g_timer_bar, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(g_timer_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(g_timer_bar);
    lv_arc_set_value(g_timer_bar, 100);
    
    // Title
    lv_obj_t *title = lv_label_create(g_timer_modal);
    lv_label_set_text(title, "Timer");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFF9900), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 20);
    
    // Time display (this will be updated in main loop)
    g_timer_label = lv_label_create(g_timer_modal);
    char buf[16];
    unsigned long h = timer_duration / 3600000;
    unsigned long m = (timer_duration / 60000) % 60;
    unsigned long s = (timer_duration / 1000) % 60;
    if (h > 0) snprintf(buf, sizeof(buf), "%02lu:%02lu:%02lu", h, m, s);
    else snprintf(buf, sizeof(buf), "%02lu:%02lu", m, s);
    lv_label_set_text(g_timer_label, buf);
    lv_obj_set_style_text_font(g_timer_label, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(g_timer_label, lv_color_white(), 0);
    lv_obj_center(g_timer_label);
    
    // START/PAUSE button
    lv_obj_t *btn_start = lv_btn_create(g_timer_modal);
    lv_obj_set_size(btn_start, 80, 40);
    lv_obj_align(btn_start, LV_ALIGN_BOTTOM_LEFT, 20, -20);
    lv_obj_set_style_bg_color(btn_start, lv_color_hex(0xFF9900), 0);
    g_timer_btn_label = lv_label_create(btn_start);
    lv_label_set_text(g_timer_btn_label, "START");
    lv_obj_set_style_text_color(g_timer_btn_label, lv_color_black(), 0);
    lv_obj_center(g_timer_btn_label);
    lv_obj_add_event_cb(btn_start, [](lv_event_t *e) {
        if (millis() - g_last_button_press < 500) return;
        g_last_button_press = millis();
        
        wake_up();
        if (timer_running) {
            timer_running = false;
            timer_duration = timer_end_time - millis(); // Save remaining time
            if (g_timer_btn_label) lv_label_set_text(g_timer_btn_label, "START");
        } else {
            timer_running = true;
            timer_end_time = millis() + timer_duration;
            if (g_timer_btn_label) lv_label_set_text(g_timer_btn_label, "PAUSE");
        }
    }, LV_EVENT_CLICKED, NULL);
    
    // RESET button
    lv_obj_t *btn_reset = lv_btn_create(g_timer_modal);
    lv_obj_set_size(btn_reset, 80, 40);
    lv_obj_align(btn_reset, LV_ALIGN_BOTTOM_RIGHT, -20, -20);
    lv_obj_set_style_bg_color(btn_reset, lv_color_hex(0xAAAAAA), 0);
    lv_obj_t *btn_reset_label = lv_label_create(btn_reset);
    lv_label_set_text(btn_reset_label, "RESET");
    lv_obj_set_style_text_color(btn_reset_label, lv_color_black(), 0);
    lv_obj_center(btn_reset_label);
    lv_obj_add_event_cb(btn_reset, [](lv_event_t *e) {
        if (millis() - g_last_button_press < 500) return;
        g_last_button_press = millis();

        wake_up();
        timer_running = false;
        timer_duration = timer_initial_duration; // Reset to original duration
        if (g_timer_btn_label) lv_label_set_text(g_timer_btn_label, "START");
        if (g_timer_label) {
            unsigned long h = timer_duration / 3600000;
            unsigned long m = (timer_duration / 60000) % 60;
            unsigned long s = (timer_duration / 1000) % 60;
            char buf[16];
            if (h > 0) snprintf(buf, sizeof(buf), "%02lu:%02lu:%02lu", h, m, s);
            else snprintf(buf, sizeof(buf), "%02lu:%02lu", m, s);
            lv_label_set_text(g_timer_label, buf);
        }
        if (g_timer_bar) {
            lv_arc_set_value(g_timer_bar, 100);
        }
    }, LV_EVENT_CLICKED, NULL);
    
    // Close button
    lv_obj_t *btn_close = lv_btn_create(g_timer_modal);
    lv_obj_set_size(btn_close, 30, 30);
    lv_obj_set_style_radius(btn_close, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(btn_close, lv_color_hex(0xFF3333), 0);
    lv_obj_align(btn_close, LV_ALIGN_TOP_RIGHT, -15, 15);
    lv_obj_t *lbl_close = lv_label_create(btn_close);
    lv_label_set_text(lbl_close, LV_SYMBOL_CLOSE);
    lv_obj_center(lbl_close);
    lv_obj_add_event_cb(btn_close, [](lv_event_t *e) {
        if (g_timer_modal) {
            XW_OBJ_DEL_ASYNC(g_timer_modal);
            g_timer_modal = NULL;
        }
        // Don't stop the timer - let it run in background and show on watch face
    }, LV_EVENT_CLICKED, NULL);
}

static void show_timer_setup(lv_event_t * e) {
    wake_up();
    if (g_timer_modal) return;
    
    g_timer_modal = lv_obj_create(XW_SCREEN_ACTIVE());
    lv_obj_set_size(g_timer_modal, 240, 240);
    lv_obj_set_style_bg_color(g_timer_modal, lv_color_black(), 0);
    lv_obj_set_style_border_width(g_timer_modal, 0, 0);
    lv_obj_set_style_radius(g_timer_modal, LV_RADIUS_CIRCLE, 0);
    lv_obj_center(g_timer_modal);

    lv_obj_t * label = lv_label_create(g_timer_modal);
    lv_label_set_text(label, "Set Timer");
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, 15);

    lv_obj_t * l_h = lv_label_create(g_timer_modal);
    lv_label_set_text(l_h, "Hr");
    lv_obj_set_style_text_color(l_h, lv_color_hex(0xAAAAAA), 0);
    lv_obj_align(l_h, LV_ALIGN_TOP_MID, -55, 60);

    lv_obj_t * l_m = lv_label_create(g_timer_modal);
    lv_label_set_text(l_m, "Min");
    lv_obj_set_style_text_color(l_m, lv_color_hex(0xAAAAAA), 0);
    lv_obj_align(l_m, LV_ALIGN_TOP_MID, 0, 60);

    lv_obj_t * l_s = lv_label_create(g_timer_modal);
    lv_label_set_text(l_s, "Sec");
    lv_obj_set_style_text_color(l_s, lv_color_hex(0xAAAAAA), 0);
    lv_obj_align(l_s, LV_ALIGN_TOP_MID, 55, 60);

    static char opts_60[256];
    static char opts_24[128];
    if (opts_60[0] == 0) {
        opts_60[0] = '\0';
        for(int i=0; i<60; i++) { char buf[4]; sprintf(buf, "%02d", i); strcat(opts_60, buf); if(i<59) strcat(opts_60, "\n"); }
        opts_24[0] = '\0';
        for(int i=0; i<24; i++) { char buf[4]; sprintf(buf, "%02d", i); strcat(opts_24, buf); if(i<23) strcat(opts_24, "\n"); }
    }

    lv_obj_t * roller_h = lv_roller_create(g_timer_modal);
    lv_roller_set_options(roller_h, opts_24, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(roller_h, 3);
    lv_obj_set_width(roller_h, 45);
    lv_obj_align(roller_h, LV_ALIGN_CENTER, -55, 10);

    lv_obj_t * roller_m = lv_roller_create(g_timer_modal);
    lv_roller_set_options(roller_m, opts_60, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(roller_m, 3);
    lv_obj_set_width(roller_m, 45);
    lv_obj_align(roller_m, LV_ALIGN_CENTER, 0, 10);
    lv_roller_set_selected(roller_m, 5, LV_ANIM_OFF);

    lv_obj_t * roller_s = lv_roller_create(g_timer_modal);
    lv_roller_set_options(roller_s, opts_60, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(roller_s, 3);
    lv_obj_set_width(roller_s, 45);
    lv_obj_align(roller_s, LV_ALIGN_CENTER, 55, 10);

    lv_obj_t * btn = lv_btn_create(g_timer_modal);
    lv_obj_set_size(btn, 50, 50);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -15);
    lv_obj_add_event_cb(btn, timer_save_event_cb, LV_EVENT_CLICKED, g_timer_modal);
    lv_obj_t * lbl = lv_label_create(btn);
    lv_label_set_text(lbl, LV_SYMBOL_OK);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(lbl);
}


// --- ALARM SETUP ---
static lv_obj_t * arc_alarm = NULL;
static lv_obj_t * lbl_alarm_h = NULL;
static lv_obj_t * lbl_alarm_m = NULL;
static lv_obj_t * sw_ampm = NULL;

static void update_alarm_modal_ui() {
    if (!arc_alarm) return;
    if (editing_alarm_hour) {
        lv_arc_set_range(arc_alarm, 1, 12);
        lv_arc_set_value(arc_alarm, temp_h);
        lv_obj_set_style_text_color(lbl_alarm_h, lv_color_hex(0xFF0000), 0); 
        lv_obj_set_style_text_color(lbl_alarm_m, lv_color_white(), 0);
    } else {
        lv_arc_set_range(arc_alarm, 0, 59);
        lv_arc_set_value(arc_alarm, temp_m);
        lv_obj_set_style_text_color(lbl_alarm_h, lv_color_white(), 0);
        lv_obj_set_style_text_color(lbl_alarm_m, lv_color_hex(0xFF0000), 0); 
    }
    char buf[4];
    sprintf(buf, "%02d", temp_h); lv_label_set_text(lbl_alarm_h, buf);
    sprintf(buf, "%02d", temp_m); lv_label_set_text(lbl_alarm_m, buf);
}

static void alarm_arc_cb(lv_event_t * e) {
    wake_up();
    lv_obj_t * arc = lv_event_get_target(e);
    int val = lv_arc_get_value(arc);
    if (editing_alarm_hour) temp_h = val; else temp_m = val;
    update_alarm_modal_ui();
}

static void alarm_text_click_cb(lv_event_t * e) {
    wake_up();
    lv_obj_t * clicked = lv_event_get_target(e);
    if (clicked == lbl_alarm_h) editing_alarm_hour = true;
    else editing_alarm_hour = false;
    update_alarm_modal_ui();
}

static void alarm_modal_switch_cb(lv_event_t * e) {
    wake_up();
    lv_obj_t * obj = lv_event_get_target(e);
    temp_alarm_enabled = lv_obj_has_state(obj, LV_STATE_CHECKED);
    Serial.print("[ALARM MODAL] Temp enabled toggled: ");
    Serial.println(temp_alarm_enabled ? "ON" : "OFF");
}

static void alarm_save_event_cb(lv_event_t * e) {
    wake_up();
    alarm_h = temp_h;
    alarm_m = temp_m;
    if(sw_ampm) alarm_is_pm = lv_obj_has_state(sw_ampm, LV_STATE_CHECKED);
    
    // Apply the temp enabled state
    alarm_enabled = temp_alarm_enabled;
    
    // Update settings struct and save to EEPROM (queued for non-blocking)
    current_settings.alarm_h = alarm_h;
    current_settings.alarm_m = alarm_m;
    current_settings.alarm_is_pm = alarm_is_pm;
    current_settings.alarm_enabled = alarm_enabled;
    queue_settings_save();
    
    // Sync the watch face alarm switch state
    if (g_alarm_sw) {
        if (alarm_enabled) {
            lv_obj_add_state(g_alarm_sw, LV_STATE_CHECKED);
        } else {
            lv_obj_clear_state(g_alarm_sw, LV_STATE_CHECKED);
        }
    }
    
    char buf[16];
    snprintf(buf, sizeof(buf), "%02d:%02d %s", alarm_h, alarm_m, alarm_is_pm ? "PM" : "AM");
    if(g_alarm_time_label) lv_label_set_text(g_alarm_time_label, buf);

    Serial.printf("Saving alarm: %02d:%02d %s (Enabled: %s)\n", alarm_h, alarm_m, alarm_is_pm ? "PM" : "AM", alarm_enabled ? "YES" : "NO");

    // Send updated alarm settings to Gadgetbridge
    gb_tx_alarm();

    XW_OBJ_DEL_ASYNC(g_alarm_modal);
    g_alarm_modal = NULL;
}

static void show_alarm_setup(lv_event_t * e) {
    wake_up();
    if (g_alarm_modal) return;
    
    temp_h = alarm_h; temp_m = alarm_m; editing_alarm_hour = true;
    temp_alarm_enabled = alarm_enabled;

    g_alarm_modal = lv_obj_create(XW_SCREEN_ACTIVE());
    lv_obj_set_size(g_alarm_modal, 240, 240);
    lv_obj_set_style_bg_color(g_alarm_modal, lv_color_black(), 0);
    lv_obj_set_style_border_width(g_alarm_modal, 0, 0);
    lv_obj_center(g_alarm_modal);

    arc_alarm = lv_arc_create(g_alarm_modal);
    lv_obj_set_size(arc_alarm, 200, 200);
    lv_obj_align(arc_alarm, LV_ALIGN_TOP_MID, 0, 0);
    lv_arc_set_rotation(arc_alarm, 135);
    lv_arc_set_bg_angles(arc_alarm, 0, 270);
    lv_obj_add_event_cb(arc_alarm, alarm_arc_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lbl_alarm_h = lv_label_create(g_alarm_modal);
    lv_obj_set_style_text_font(lbl_alarm_h, &lv_font_montserrat_20, 0);
    lv_obj_add_flag(lbl_alarm_h, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(lbl_alarm_h, alarm_text_click_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_align(lbl_alarm_h, LV_ALIGN_CENTER, -20, -40);

    lv_obj_t * colon = lv_label_create(g_alarm_modal);
    lv_label_set_text(colon, ":");
    lv_obj_set_style_text_font(colon, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(colon, lv_color_white(), 0);
    lv_obj_align(colon, LV_ALIGN_CENTER, 0, -42);

    lbl_alarm_m = lv_label_create(g_alarm_modal);
    lv_obj_set_style_text_font(lbl_alarm_m, &lv_font_montserrat_20, 0);
    lv_obj_add_flag(lbl_alarm_m, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(lbl_alarm_m, alarm_text_click_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_align(lbl_alarm_m, LV_ALIGN_CENTER, 20, -40);

    update_alarm_modal_ui();

    // AM/PM switch (left side)
    sw_ampm = lv_switch_create(g_alarm_modal);
    lv_obj_align(sw_ampm, LV_ALIGN_CENTER, -50, 50);  // Left side, lower
    if(alarm_is_pm) lv_obj_add_state(sw_ampm, LV_STATE_CHECKED);
    
    lv_obj_t * lbl_ampm = lv_label_create(g_alarm_modal);
    lv_label_set_text(lbl_ampm, "AM/PM");
    lv_obj_set_style_text_font(lbl_ampm, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_ampm, lv_color_white(), 0);
    lv_obj_align_to(lbl_ampm, sw_ampm, LV_ALIGN_OUT_TOP_MID, 0, -8);
    
    lv_obj_t * l_am = lv_label_create(g_alarm_modal);
    lv_label_set_text(l_am, "AM");
    lv_obj_set_style_text_font(l_am, &lv_font_montserrat_12, 0); 
    lv_obj_align_to(l_am, sw_ampm, LV_ALIGN_OUT_LEFT_MID, -5, 0);
    
    lv_obj_t * l_pm = lv_label_create(g_alarm_modal);
    lv_label_set_text(l_pm, "PM");
    lv_obj_set_style_text_font(l_pm, &lv_font_montserrat_12, 0); 
    lv_obj_align_to(l_pm, sw_ampm, LV_ALIGN_OUT_RIGHT_MID, 5, 0);

    // Enable/Disable switch (right side)
    lv_obj_t * sw_enable = lv_switch_create(g_alarm_modal);
    lv_obj_align(sw_enable, LV_ALIGN_CENTER, 50, 50);  // Right side, same height as AM/PM
    if(temp_alarm_enabled) lv_obj_add_state(sw_enable, LV_STATE_CHECKED);
    // Add event to update temp_alarm_enabled when toggled (transactional)
    lv_obj_add_event_cb(sw_enable, alarm_modal_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);
    
    lv_obj_t * l_enable = lv_label_create(g_alarm_modal);
    lv_label_set_text(l_enable, "Enabled");
    lv_obj_set_style_text_font(l_enable, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(l_enable, lv_color_white(), 0);
    lv_obj_align_to(l_enable, sw_enable, LV_ALIGN_OUT_TOP_MID, 0, -8);

    lv_obj_t * btn = lv_btn_create(g_alarm_modal);
    lv_obj_set_size(btn, 40, 40);
    lv_obj_set_style_radius(btn, 20, 0);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -10);  // Bottom with padding
    lv_obj_add_event_cb(btn, alarm_save_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl = lv_label_create(btn);
    lv_label_set_text(lbl, "OK");
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(lbl);
}

// ==========================================
//               STEP GOAL SETTER
// ==========================================

static lv_obj_t * arc_stepgoal = NULL;
static lv_obj_t * lbl_stepgoal = NULL;

static void stepgoal_arc_cb(lv_event_t * e) {
    wake_up();
    lv_obj_t * arc = lv_event_get_target(e);
    int val = lv_arc_get_value(arc);
    // Map arc value (0-100) to step_goal (1000-50000)
    temp_step_goal = 1000 + (val * 490); // 1000 + (val/100 * 49000)
    // Round to nearest 1000
    temp_step_goal = ((temp_step_goal + 500) / 1000) * 1000;
    
    char buf[10];
    snprintf(buf, sizeof(buf), "%u", (unsigned int)temp_step_goal);
    if(lbl_stepgoal) lv_label_set_text(lbl_stepgoal, buf);
}

static void stepgoal_save_event_cb(lv_event_t * e) {
    wake_up();
    step_goal = temp_step_goal;
    
    // Update settings struct and save to EEPROM
    current_settings.step_goal = step_goal;
    queue_settings_save();
    
    // Update the goal label on the tile
    if(g_stepgoal_label) {
        char buf[20];
        snprintf(buf, sizeof(buf), "Goal: %u", (unsigned int)step_goal);
        lv_label_set_text(g_stepgoal_label, buf);
    }
    
    XW_OBJ_DEL_ASYNC(g_stepgoal_modal);
    g_stepgoal_modal = NULL;
}

static void show_stepgoal_setup(lv_event_t * e) {
    wake_up();
    if (g_stepgoal_modal) return;
    
    temp_step_goal = step_goal;

    g_stepgoal_modal = lv_obj_create(XW_SCREEN_ACTIVE());
    lv_obj_set_size(g_stepgoal_modal, 240, 240);
    lv_obj_set_style_bg_color(g_stepgoal_modal, lv_color_black(), 0);
    lv_obj_set_style_border_width(g_stepgoal_modal, 0, 0);
    lv_obj_center(g_stepgoal_modal);

    arc_stepgoal = lv_arc_create(g_stepgoal_modal);
    lv_obj_set_size(arc_stepgoal, 200, 200);
    lv_obj_align(arc_stepgoal, LV_ALIGN_TOP_MID, 0, 0);
    lv_arc_set_rotation(arc_stepgoal, 135);
    lv_arc_set_bg_angles(arc_stepgoal, 0, 270);
    // Set arc color to red
    lv_obj_set_style_arc_color(arc_stepgoal, lv_color_hex(0x0000FF), LV_PART_INDICATOR); // Red (BGR)
    lv_obj_set_style_arc_color(arc_stepgoal, lv_color_hex(0x333333), LV_PART_MAIN); // Dark gray background
    // Set knob color to white
    lv_obj_set_style_bg_color(arc_stepgoal, lv_color_white(), LV_PART_KNOB);
    
    // Map current step_goal to arc value (0-100)
    int arc_val = ((step_goal - 1000) * 100) / 49000;
    if (arc_val < 0) arc_val = 0;
    if (arc_val > 100) arc_val = 100;
    lv_arc_set_value(arc_stepgoal, arc_val);
    lv_obj_add_flag(arc_stepgoal, LV_OBJ_FLAG_CLICKABLE);
    
    lv_obj_add_event_cb(arc_stepgoal, stepgoal_arc_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lbl_stepgoal = lv_label_create(g_stepgoal_modal);
    lv_obj_set_style_text_font(lbl_stepgoal, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(lbl_stepgoal, lv_color_white(), 0);
    lv_obj_center(lbl_stepgoal);
    lv_obj_align(lbl_stepgoal, LV_ALIGN_CENTER, 0, -50);

    char buf[10];
    snprintf(buf, sizeof(buf), "%u", (unsigned int)temp_step_goal);
    lv_label_set_text(lbl_stepgoal, buf);

    lv_obj_t * l_unit = lv_label_create(g_stepgoal_modal);
    lv_label_set_text(l_unit, "Steps");
    lv_obj_set_style_text_font(l_unit, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(l_unit, lv_color_hex(0xFFFF00), 0); // Cyan
    lv_obj_align(l_unit, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t * btn = lv_btn_create(g_stepgoal_modal);
    lv_obj_set_size(btn, 40, 40);
    lv_obj_set_style_radius(btn, 20, 0);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -5);
    lv_obj_add_event_cb(btn, stepgoal_save_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl = lv_label_create(btn);
    lv_label_set_text(lbl, "OK");
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(lbl);
}

// ==========================================
//               SETTINGS MODAL
// ==========================================

static lv_obj_t * arc_brightness = NULL;
static lv_obj_t * arc_timeout = NULL;
static lv_obj_t * sw_24h = NULL;
static lv_obj_t * sw_return_clock = NULL;
static lv_obj_t * lbl_brightness = NULL;
static lv_obj_t * lbl_timeout = NULL;

static uint8_t temp_brightness = 200;
static uint16_t temp_timeout = 30;  // in seconds
static bool temp_use_24h = false;
static bool temp_return_to_clock = true;

static void brightness_arc_cb(lv_event_t * e) {
    lv_obj_t * arc = lv_event_get_target(e);
    int val = lv_arc_get_value(arc);
    // Map arc value (0-100) to brightness (50-150) - Phase 1: capped at 150 for power savings
    temp_brightness = 50 + (val * 100 / 100);  // 50-150 range instead of 50-255
    if(temp_brightness < 50) temp_brightness = 50;   // Safety minimum
    if(temp_brightness > 150) temp_brightness = 150;  // Phase 1: Power optimization cap
    
    char buf[8];
    snprintf(buf, sizeof(buf), "%d%%", (int)((temp_brightness - 50) * 100 / 100));
    if(lbl_brightness) lv_label_set_text(lbl_brightness, buf);
}

static void timeout_arc_cb(lv_event_t * e) {
    lv_obj_t * roller = lv_event_get_target(e);
    uint16_t idx = lv_roller_get_selected(roller);
    // Map roller index (0-23) to timeout (5-120 seconds in 5s increments)
    temp_timeout = 5 + (idx * 5);
    if(temp_timeout > 120) temp_timeout = 120;
}

static void settings_save_event_cb(lv_event_t * e) {
    wake_up();
    brightness_level = temp_brightness;
    // Ensure brightness range (50-150) - Phase 1: capped at 150 for power savings
    if(brightness_level < 50) brightness_level = 50;
    if(brightness_level > 150) brightness_level = 150;
    sleep_timeout_seconds = temp_timeout;  // Keep as seconds (5-120)
    use_24h_format = lv_obj_has_state(sw_24h, LV_STATE_CHECKED);
    return_to_clock = true;  // Always return to tools menu
    
    // Update settings struct and save to EEPROM
    current_settings.brightness_level = brightness_level;
    current_settings.sleep_timeout_seconds = sleep_timeout_seconds;
    current_settings.use_24h_format = use_24h_format;
    queue_settings_save();
    
    // Apply brightness
    apply_brightness();
    
    Serial.print("[SETTINGS] Brightness=");
    Serial.print(brightness_level);
    Serial.print("(");
    Serial.print((brightness_level - 50) * 100 / 100);
    Serial.print("%), Sleep=");
    Serial.print(sleep_timeout_seconds);
    Serial.print("s, 24H=");
    Serial.println(use_24h_format ? "ON" : "OFF");
    
    XW_OBJ_DEL_ASYNC(g_settings_modal);
    g_settings_modal = NULL;
}

// ==========================================
//               STEP COUNTER MODAL
// ==========================================

static lv_obj_t * g_stepcount_modal = NULL;
static lv_obj_t * g_stepcount_arc = NULL;
static lv_obj_t * g_stepcount_label = NULL;

static void stepcount_close_cb(lv_event_t * e) {
    if(g_stepcount_modal) {
        XW_OBJ_DEL(g_stepcount_modal);
        g_stepcount_modal = NULL;
    }
    Serial.println("[Steps] Modal closed");
}

static void show_stepcount_modal(lv_event_t * e) {
    wake_up();
    if (g_stepcount_modal) return;
    
    Serial.println("[STEP] Opening step counter modal...");

    g_stepcount_modal = lv_obj_create(XW_SCREEN_ACTIVE());
    lv_obj_set_size(g_stepcount_modal, 240, 240);
    lv_obj_set_style_bg_color(g_stepcount_modal, lv_color_black(), 0);
    lv_obj_set_style_border_width(g_stepcount_modal, 0, 0);
    lv_obj_center(g_stepcount_modal);

    // Green arc showing progress (grey foreground, green indicator fills)
    g_stepcount_arc = lv_arc_create(g_stepcount_modal);
    lv_obj_set_size(g_stepcount_arc, 200, 200);
    lv_obj_center(g_stepcount_arc);
    lv_arc_set_rotation(g_stepcount_arc, 135);
    lv_arc_set_bg_angles(g_stepcount_arc, 0, 270);
    lv_obj_set_style_arc_width(g_stepcount_arc, 4, 0);
    lv_obj_set_style_arc_color(g_stepcount_arc, lv_color_hex(0x2D2D2D), 0);  // Grey foreground
    lv_obj_set_style_arc_color(g_stepcount_arc, lv_color_hex(0x00FF00), LV_PART_INDICATOR);  // Green background/fill
    lv_obj_set_style_bg_opa(g_stepcount_arc, LV_OPA_0, 0);
    lv_obj_clear_flag(g_stepcount_arc, LV_OBJ_FLAG_CLICKABLE);
    
    // Calculate progress (clamped to 100%)
    uint16_t progress = (step_count * 100) / step_goal;
    if(progress > 100) progress = 100;
    lv_arc_set_value(g_stepcount_arc, progress);

    // Step count label (large, center)
    g_stepcount_label = lv_label_create(g_stepcount_modal);
    lv_obj_set_style_text_font(g_stepcount_label, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(g_stepcount_label, lv_color_white(), 0);
    lv_obj_center(g_stepcount_label);
    char buf[12];
    snprintf(buf, sizeof(buf), "%u", (unsigned int)step_count);
    lv_label_set_text(g_stepcount_label, buf);

    // Goal label below count
    lv_obj_t * l_goal = lv_label_create(g_stepcount_modal);
    char goal_text[24];
    snprintf(goal_text, sizeof(goal_text), "/ %u", (unsigned int)step_goal);
    lv_label_set_text(l_goal, goal_text);
    lv_obj_set_style_text_font(l_goal, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l_goal, lv_color_hex(0x00FF00), 0);  // Green
    lv_obj_align(l_goal, LV_ALIGN_CENTER, 0, 25);

    // Close button (X)
    lv_obj_t * btn = lv_btn_create(g_stepcount_modal);
    lv_obj_set_size(btn, 40, 40);
    lv_obj_set_style_radius(btn, 20, 0);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -5);
    lv_obj_add_event_cb(btn, stepcount_close_cb, LV_EVENT_CLICKED, NULL);
    
    lv_obj_t * lbl = lv_label_create(btn);
    lv_label_set_text(lbl, "X");
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(lbl);
    
    Serial.println("[STEP] Step counter modal opened");
}

static void show_settings(lv_event_t * e) {
    wake_up();
    if (g_settings_modal) return;
    
    Serial.println("[SETTINGS] Opening settings modal...");
    
    temp_brightness = brightness_level;
    temp_timeout = sleep_timeout_seconds;  // Keep as seconds
    temp_use_24h = use_24h_format;

    g_settings_modal = lv_obj_create(XW_SCREEN_ACTIVE());
    lv_obj_set_size(g_settings_modal, 240, 240);
    lv_obj_set_style_bg_color(g_settings_modal, lv_color_black(), 0);
    lv_obj_set_style_border_width(g_settings_modal, 0, 0);
    lv_obj_center(g_settings_modal);

    // ===== OUTER ARC: Brightness (grey foreground, cyan background) =====
    arc_brightness = lv_arc_create(g_settings_modal);
    lv_obj_set_size(arc_brightness, 220, 220);
    lv_obj_align(arc_brightness, LV_ALIGN_CENTER, 0, 0);
    lv_arc_set_rotation(arc_brightness, 135);
    lv_arc_set_bg_angles(arc_brightness, 0, 270);
    lv_obj_set_style_arc_width(arc_brightness, 3, 0);
    lv_obj_set_style_arc_color(arc_brightness, lv_color_hex(0x2D2D2D), 0);  // Grey foreground
    lv_obj_set_style_arc_color(arc_brightness, lv_color_hex(0xFFFF00), LV_PART_INDICATOR);  // Cyan background
    lv_obj_set_style_bg_color(arc_brightness, lv_color_hex(0xFFFF00), LV_PART_KNOB);  // Cyan knob
    lv_obj_set_style_bg_opa(arc_brightness, LV_OPA_0, 0);
    lv_obj_set_ext_click_area(arc_brightness, 0);
    lv_arc_set_value(arc_brightness, (brightness_level - 50) * 100 / 205);
    lv_obj_add_event_cb(arc_brightness, brightness_arc_cb, LV_EVENT_VALUE_CHANGED, NULL);

    // ===== INNER: Sleep Timeout Roller (5-120 seconds in 5s increments) =====
    arc_timeout = lv_roller_create(g_settings_modal);
    lv_obj_set_size(arc_timeout, 80, 80);
    lv_obj_align(arc_timeout, LV_ALIGN_CENTER, -30, 0);  // Shifted left 30px
    lv_obj_set_style_text_font(arc_timeout, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(arc_timeout, lv_color_hex(0x0080FF), 0);  // Orange text
    
    // Build roller options: 5s, 10s, 15s, ... 120s
    char roller_options[512] = "";
    for(int i = 5; i <= 120; i += 5) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%ds\n", i);
        strcat(roller_options, buf);
    }
    // Remove trailing newline
    if(strlen(roller_options) > 0) roller_options[strlen(roller_options)-1] = '\0';
    
    lv_roller_set_options(arc_timeout, roller_options, LV_ROLLER_MODE_INFINITE);
    // Set to current timeout value
    int roller_idx = (temp_timeout - 5) / 5;
    lv_roller_set_selected(arc_timeout, roller_idx, LV_ANIM_OFF);
    lv_obj_add_event_cb(arc_timeout, timeout_arc_cb, LV_EVENT_VALUE_CHANGED, NULL);

    // ===== BRIGHTNESS VALUE LABEL (at top, replaces timeout label) =====
    lbl_brightness = lv_label_create(g_settings_modal);
    lv_obj_set_style_text_font(lbl_brightness, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_brightness, lv_color_hex(0xFFFF00), 0);  // Cyan
    lv_obj_set_style_bg_opa(lbl_brightness, LV_OPA_TRANSP, 0);
    lv_obj_align(lbl_brightness, LV_ALIGN_TOP_MID, 0, 5);
    char buf_brightness[8];
    snprintf(buf_brightness, sizeof(buf_brightness), "%d%%", (int)((temp_brightness - 50) * 100 / 205));
    lv_label_set_text(lbl_brightness, buf_brightness);

    // ===== 24H FORMAT TOGGLE (centered in right space) =====
    sw_24h = lv_switch_create(g_settings_modal);
    lv_obj_align(sw_24h, LV_ALIGN_CENTER, 65, 0);  // Centered in right space
    if(use_24h_format) lv_obj_add_state(sw_24h, LV_STATE_CHECKED);
    
    lv_obj_t * lbl_24h_label = lv_label_create(g_settings_modal);
    lv_label_set_text(lbl_24h_label, "24H");
    lv_obj_set_style_text_font(lbl_24h_label, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_24h_label, lv_color_white(), 0);
    lv_obj_align_to(lbl_24h_label, sw_24h, LV_ALIGN_OUT_TOP_MID, 0, -8);

    // ===== OK BUTTON =====
    lv_obj_t * btn = lv_btn_create(g_settings_modal);
    lv_obj_set_size(btn, 40, 40);
    lv_obj_set_style_radius(btn, 20, 0);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -5);
    lv_obj_add_event_cb(btn, settings_save_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl = lv_label_create(btn);
    lv_label_set_text(lbl, "OK");
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(lbl);
    
    Serial.println("[SETTINGS] Modal created successfully");
}

// ==========================================
//               UI LOGIC (CONT)
// ==========================================

// --- STOPWATCH CALLBACK ---
// --- STOPWATCH START/PAUSE ---
static void sw_start_pause_handler(lv_event_t * e) {
    if (millis() - g_last_button_press < 500) return;
    g_last_button_press = millis();

    wake_up();
    if (sw_running) {
        sw_running = false;
        sw_elapsed_time += (millis() - sw_start_time);
        if (g_sw_btn_label) lv_label_set_text(g_sw_btn_label, "START");
        if (g_sw_lap_btn_label) lv_label_set_text(g_sw_lap_btn_label, "RESET");
    } else {
        sw_running = true;
        sw_start_time = millis();
        if (g_sw_btn_label) lv_label_set_text(g_sw_btn_label, "PAUSE");
        if (g_sw_lap_btn_label) lv_label_set_text(g_sw_lap_btn_label, "LAP");
    }
}

// --- STOPWATCH LAP/RESET ---
static void sw_lap_reset_handler(lv_event_t * e) {
    if (millis() - g_last_button_press < 500) return;
    g_last_button_press = millis();

    wake_up();
    if (sw_running) {
        // Record lap time
        unsigned long current_time = sw_elapsed_time + (millis() - sw_start_time);
        if (sw_lap_count < MAX_LAPS) {
            sw_lap_times[sw_lap_count] = current_time;
            sw_lap_count++;
            update_lap_display();
        }
    } else {
        // Reset stopwatch
        sw_running = false;
        sw_elapsed_time = 0;
        sw_lap_count = 0;
        sw_last_lap_time = 0;
        if (g_sw_label) lv_label_set_text(g_sw_label, "00:00.0");
        if (g_sw_lap_list) lv_obj_clean(g_sw_lap_list);
        if (g_sw_btn_label) lv_label_set_text(g_sw_btn_label, "START");
        if (g_sw_lap_btn_label) lv_label_set_text(g_sw_lap_btn_label, "LAP");
    }
}

void update_lap_display() {
    if (!g_sw_lap_list) return;
    lv_obj_clean(g_sw_lap_list);
    
    // Show last 5 laps (or fewer if less laps recorded)
    int start_idx = (sw_lap_count > 5) ? (sw_lap_count - 5) : 0;
    
    for (int i = start_idx; i < sw_lap_count; i++) {
        unsigned long lap_ms = sw_lap_times[i];
        unsigned long split_ms = (i == 0) ? lap_ms : (lap_ms - sw_lap_times[i-1]);
        
        char lap_text[32];
        unsigned long m = (split_ms / 60000) % 60;
        unsigned long s = (split_ms / 1000) % 60;
        unsigned long f = (split_ms % 1000) / 100;
        
        snprintf(lap_text, sizeof(lap_text), "L%d: %02lu:%02lu.%lu", i+1, m, s, f);
        
        lv_obj_t *label = lv_label_create(g_sw_lap_list);
        lv_label_set_text(label, lap_text);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(label, lv_color_white(), 0);
    }
}

// --- TIMER CALLBACK ---
static void timer_toggle_event_handler(lv_event_t * e) {
    wake_up();
    if (timer_running) {
        timer_running = false;
        if (g_timer_btn_label) lv_label_set_text(g_timer_btn_label, "START");
        if (g_timer_bar) lv_bar_set_value(g_timer_bar, 100, LV_ANIM_ON);
        
        unsigned long h = timer_duration / 3600000;
        unsigned long m = (timer_duration / 60000) % 60;
        unsigned long s = (timer_duration / 1000) % 60;
        char buf[16];
        if (h>0) snprintf(buf, sizeof(buf), "%02lu:%02lu:%02lu", h, m, s);
        else snprintf(buf, sizeof(buf), "%02lu:%02lu", m, s);
        lv_label_set_text(g_timer_label, buf);

    } else {
        timer_running = true;
        timer_end_time = millis() + timer_duration;
        if (g_timer_btn_label) lv_label_set_text(g_timer_btn_label, "RESET");
    }
}

// --- ALARM CALLBACK ---
static void alarm_toggle_event_handler(lv_event_t * e) {
    wake_up();
    lv_obj_t * obj = lv_event_get_target(e);
    
    Serial.print("[ALARM DEBUG] Toggle called, target=");
    Serial.print((obj == g_icon_alarm) ? "icon" : (obj == g_alarm_sw) ? "switch" : "unknown");
    Serial.print(", g_alarm_sw=");
    Serial.println(g_alarm_sw != NULL ? "exists" : "NULL");
    
    // If called from icon click, toggle the switch
    if(obj == g_icon_alarm && g_alarm_sw) {
        Serial.print("[ALARM DEBUG] Icon clicked, current switch state: ");
        Serial.println(lv_obj_has_state(g_alarm_sw, LV_STATE_CHECKED) ? "CHECKED" : "UNCHECKED");
        
        if(lv_obj_has_state(g_alarm_sw, LV_STATE_CHECKED)) {
            lv_obj_clear_state(g_alarm_sw, LV_STATE_CHECKED);
            Serial.println("[ALARM DEBUG] Switch cleared");
        } else {
            lv_obj_add_state(g_alarm_sw, LV_STATE_CHECKED);
            Serial.println("[ALARM DEBUG] Switch set");
        }
        obj = g_alarm_sw;  // Treat as if the switch was toggled
    }
    
    if(lv_obj_has_state(obj, LV_STATE_CHECKED)) {
        alarm_enabled = true;
    } else {
        alarm_enabled = false;
    }
    // Update settings struct and save to EEPROM (queued for non-blocking)
    current_settings.alarm_enabled = alarm_enabled;
    queue_settings_save();
    
    // Send updated alarm settings to Gadgetbridge
    gb_tx_alarm();
    
    Serial.print("[ALARM] Alarm toggled: ");
    Serial.println(alarm_enabled ? "ON" : "OFF");
}


// Apply brightness policy based on battery level and sleep state
void apply_brightness() {
    uint8_t current_brightness = brightness_level;

    // Power Saving Mode: If battery is under 20%, dim the screen unless charging
    if (bat_pct < 20 && !is_charging) {
        // Use a dim but visible brightness level, e.g., 30
        current_brightness = 30;
    }

    if (is_sleeping) {
        // Turn off backlight completely for sleep
        analogWrite(DISP_BL, 0);
    } else {
        // Apply either user-defined or power-saving brightness
        analogWrite(DISP_BL, current_brightness);
    }
}

void build_battery_display(lv_obj_t *parent) {
    // Create battery outline container
    g_bat_outline = lv_obj_create(parent);
    lv_obj_set_size(g_bat_outline, 34, 18);
    lv_obj_align(g_bat_outline, LV_ALIGN_CENTER, 0, 60);
    lv_obj_set_style_bg_color(g_bat_outline, lv_color_black(), 0);
    lv_obj_set_style_border_color(g_bat_outline, lv_color_white(), 0);
    lv_obj_set_style_border_width(g_bat_outline, 2, 0);
    lv_obj_set_style_pad_all(g_bat_outline, 2, 0);
    lv_obj_set_style_radius(g_bat_outline, 2, 0);
    
    // Create battery nub (terminal on right)
    lv_obj_t *nub = lv_obj_create(parent);
    lv_obj_set_size(nub, 4, 8);
    lv_obj_align_to(nub, g_bat_outline, LV_ALIGN_OUT_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_color(nub, lv_color_white(), 0);
    lv_obj_set_style_border_width(nub, 0, 0);
    
    // Create 5 bar segments inside
    for (int i = 0; i < 5; i++) {
        g_bat_bars[i] = lv_obj_create(g_bat_outline);
        lv_obj_set_size(g_bat_bars[i], 4, 10);
        lv_obj_set_pos(g_bat_bars[i], i * 6, 0);  // 6px spacing (4px bar + 2px gap)
        lv_obj_set_style_border_width(g_bat_bars[i], 0, 0);
        lv_obj_set_style_radius(g_bat_bars[i], 0, 0);
        lv_obj_set_style_bg_color(g_bat_bars[i], lv_color_hex(0x444444), 0);  // Dark gray initially
    }
}

void update_battery_display(int bat_pct, bool is_charging) {
    // Determine outline color (white when discharging, cyan when charging)
    lv_color_t outline_color;
    if (is_charging) {
        outline_color = lv_color_hex(0xFFFF00);  // Cyan when charging
    } else {
        outline_color = lv_color_white();  // White when discharging
    }
    
    // Determine bar color based on charging/percentage
    lv_color_t bar_color;
    if (is_charging) {
        bar_color = lv_color_hex(0x00FF00);  // Green when charging
    } else if (bat_pct > 80) {
        bar_color = lv_color_hex(0x00FF00);  // Green (≥80%)
    } else if (bat_pct < 20) {
        bar_color = lv_color_hex(0xFF0000);  // Red (<20%)
    } else {
        bar_color = lv_color_white();  // White (20-80%)
    }
    
    // Update outline color
    if (g_bat_outline) {
        lv_obj_set_style_border_color(g_bat_outline, outline_color, 0);
        
        // Update each bar (0-5)
        for (int i = 0; i < 5; i++) {
            if (g_bat_bars[i]) {
                if (bat_pct > (i * 20)) {
                    // Filled bar
                    lv_obj_set_style_bg_color(g_bat_bars[i], bar_color, 0);
                    lv_obj_set_style_bg_opa(g_bat_bars[i], LV_OPA_COVER, 0);
                } else {
                    // Empty bar (dark gray)
                    lv_obj_set_style_bg_color(g_bat_bars[i], lv_color_hex(0x444444), 0);
                    lv_obj_set_style_bg_opa(g_bat_bars[i], LV_OPA_COVER, 0);
                }
            }
        }
    }
}

// ========== DIAGNOSTICS MODAL SYSTEM ==========

// Get RTC battery status (reads PCF8563 control register bit 7 - VL flag)
bool get_rtc_battery_status() {
    Wire.beginTransmission(RTC_I2C_ADDR);
    Wire.write(0x00);  // Read from register 0 (control register)
    Wire.endTransmission();
    Wire.requestFrom((uint8_t)RTC_I2C_ADDR, (uint8_t)1);
    if (Wire.available()) {
        uint8_t control = Wire.read();
        return !(control & 0x80);  // VL bit = 1 means low, 0 means OK
    }
    return true;  // Default to OK if read fails
}

// Flash all 12 hour numbers red (double flash)
void flash_hour_markings_red() {
    Serial.println("[FLASH] Starting flash_hour_markings_red()");
    int valid_count = 0;
    for (int i = 0; i < 12; i++) {
        if (g_numbers[i]) valid_count++;
    }
    Serial.print("[FLASH] Valid g_numbers count: ");
    Serial.println(valid_count);
    
    for (int flash = 0; flash < 2; flash++) {
        Serial.print("[FLASH] Flash #");
        Serial.print(flash + 1);
        Serial.println(" - RED");
        // Flash on (red) - BGR order: 0x0000FF
        for (int i = 0; i < 12; i++) {
            if (g_numbers[i]) {
                lv_obj_set_style_text_color(g_numbers[i], lv_color_hex(0x0000FF), 0);
            }
        }
        lv_refr_now(NULL);  // Force immediate display refresh
        delay(150);
        
        Serial.print("[FLASH] Flash #");
        Serial.print(flash + 1);
        Serial.println(" - WHITE");
        // Flash off (white)
        for (int i = 0; i < 12; i++) {
            if (g_numbers[i]) {
                lv_obj_set_style_text_color(g_numbers[i], lv_color_white(), 0);
            }
        }
        lv_refr_now(NULL);  // Force immediate display refresh
        delay(150);
    }
    Serial.println("[FLASH] flash_hour_markings_red() complete");
}

// Flash 12 o'clock position blue (2 times) to signal reset
void flash_12_blue() {
    Serial.println("[FLASH] Starting flash_12_blue()");
    if (!g_numbers[0]) {
        Serial.println("[FLASH] g_numbers[0] is NULL, aborting");
        return;  // Index 0 is 12 o'clock
    }
    
    for (int flash = 0; flash < 2; flash++) {
        lv_obj_set_style_text_color(g_numbers[0], lv_color_hex(0xFF9900), 0);  // BGR order for blue
        lv_refr_now(NULL);  // Force immediate display refresh
        delay(100);
        lv_obj_set_style_text_color(g_numbers[0], lv_color_white(), 0);
        lv_refr_now(NULL);  // Force immediate display refresh
        delay(100);
    }
    Serial.println("[FLASH] flash_12_blue() complete");
}

// Check if tap is within tolerance of a clock number (12, 4, 8)
bool is_tap_at_clock_position(int16_t x, int16_t y, uint8_t hour) {
    // Clock center
    int cx = 120, cy = 120;
    int radius = 100;  // Radius to hour numbers
    
    // Calculate angle for hour position on clock face
    // 12 o'clock = -90°, 3 o'clock = 0°, 6 o'clock = 90°, 9 o'clock = 180°
    float angle_deg = (hour == 12) ? -90 : (hour * 30 - 90);
    float angle = angle_deg * (PI / 180.0f);
    
    int target_x = cx + (int)(radius * cos(angle));
    int target_y = cy + (int)(radius * sin(angle));
    
    int dist_sq = (x - target_x) * (x - target_x) + (y - target_y) * (y - target_y);
    
    // Debug output
    Serial.print("[DIAG] Tap at (");
    Serial.print(x); Serial.print(","); Serial.print(y);
    Serial.print(") checking hour "); Serial.print(hour);
    Serial.print(" target ("); Serial.print(target_x); Serial.print(","); Serial.print(target_y);
    Serial.print(") dist="); Serial.print((int)sqrt(dist_sq)); Serial.println("px");
    
    return dist_sq < (40 * 40);  // 40px radius tolerance
}

// Process clock tap for diagnostics unlock sequence
void process_clock_tap(int16_t x, int16_t y) {
    // Check if sequence has timed out (5 seconds)
    if (diag_sequence_reset_time > 0 && millis() - diag_sequence_reset_time > 5000) {
        diag_unlock_step = 0;
        diag_sequence_reset_time = 0;
        flash_12_blue();  // Signal reset
        Serial.println("[DIAG] Sequence timeout - reset");
        return;
    }
    
    // Expected next tap positions: 12, 4, 8, 12, 12
    uint8_t expected_hours[] = {12, 4, 8, 12, 12};
    
    if (diag_unlock_step < 5 && is_tap_at_clock_position(x, y, expected_hours[diag_unlock_step])) {
        diag_unlock_step++;
        diag_sequence_reset_time = millis();  // Restart the 5-second timer
        
        Serial.print("[DIAG] Sequence step ");
        Serial.print(diag_unlock_step); Serial.print("/5 complete");
        Serial.println();
        
        if (diag_unlock_step == 5) {
            // Sequence complete! Flash red and open diagnostics immediately
            flash_hour_markings_red();
            build_diagnostics_modal();
            Serial.println("[DIAG] Unlock sequence complete! Opening diagnostics modal.");
        }
    } else if (diag_unlock_step > 0) {
        // Wrong tap - reset
        Serial.print("[DIAG] Wrong tap - expected hour ");
        Serial.print(expected_hours[diag_unlock_step]); Serial.println(", resetting");
        diag_unlock_step = 0;
        diag_sequence_reset_time = 0;
        flash_12_blue();
    }
}

// Dismiss callback for diagnostics modal (triple-tap within 2 seconds)
static void diag_modal_tap_cb(lv_event_t * e) {
    unsigned long now = millis();
    
    if (diag_modal_tap_start_time == 0 || (now - diag_modal_tap_start_time) > 2000) {
        // Reset counter if first tap or timeout
        diag_modal_tap_start_time = now;
        diag_modal_tap_count = 1;
    } else {
        // Within 2-second window
        diag_modal_tap_count++;
        
        if (diag_modal_tap_count >= 3) {
            // Close modal
            if (g_diagnostics_modal) {
                XW_OBJ_DEL_ASYNC(g_diagnostics_modal);
                g_diagnostics_modal = NULL;
            }
            diag_modal_tap_start_time = 0;
            diag_modal_tap_count = 0;
            diag_unlock_step = 0;  // Reset unlock sequence after modal closes
        }
    }
}

// Get battery color based on percentage
lv_color_t get_battery_color() {
    if (bat_pct < 30) return lv_color_hex(0xFF0000);  // Red
    if (bat_pct >= 80) return lv_color_hex(0x00FF00);  // Green
    return lv_color_hex(0xFFFF00);  // Yellow
}

// Close diagnostics modal button callback
static void diag_close_btn_cb(lv_event_t * e) {
    if (g_diagnostics_modal) {
        XW_OBJ_DEL_ASYNC(g_diagnostics_modal);
        g_diagnostics_modal = NULL;
        // Clear label pointers
        diag_lbl_battery = NULL;
        diag_lbl_usb = NULL;
        diag_lbl_brightness = NULL;
        diag_lbl_imu_x = NULL;
        diag_lbl_imu_y = NULL;
        diag_lbl_imu_z = NULL;
        diag_lbl_touch_x = NULL;
        diag_lbl_touch_y = NULL;
        diag_lbl_rtc_batt = NULL;
    }
    diag_unlock_step = 0;
}

// DFU trigger callback - enters bootloader for OTA updates
static void diag_dfu_btn_cb(lv_event_t * e) {
    Serial.println("[DFU] User triggered bootloader entry");
    Serial.println("[DFU] Entering OTA bootloader...");
    delay(500);  // Flush serial, give bootloader time to initialize
    
    // Set magic value for bootloader
    *((volatile uint32_t *)0x20007F80) = 0x5A5A5A5A;
    NVIC_SystemReset();
}

// ========== ALARM/TIMER ALERT MODAL ==========
void dismiss_alert() {
    alert_active = false;
    if (g_alert_modal) {
        XW_OBJ_DEL(g_alert_modal);
        g_alert_modal = NULL;
    }
    Serial.println("[ALERT] Dismissed");
}

static void alert_dismiss_cb(lv_event_t * e) {
    Serial.println("[ALERT] Dismiss callback triggered");
    dismiss_alert();
}

void show_alert_modal(bool is_alarm) {
    if (g_alert_modal) return;  // Already showing
    
    wake_up();
    alert_active = true;
    alert_is_alarm = is_alarm;
    alert_start_time = millis();
    
    Serial.println("[ALERT] Creating modal...");
    
    // Create full-screen alert modal on top layer
    g_alert_modal = lv_obj_create(XW_LAYER_TOP());
    lv_obj_set_size(g_alert_modal, 240, 240);
    lv_obj_set_style_bg_color(g_alert_modal, lv_color_hex(0x000033), 0);  // Dark blue (BGR: red-ish)
    lv_obj_set_style_border_width(g_alert_modal, 0, 0);
    lv_obj_set_style_radius(g_alert_modal, LV_RADIUS_CIRCLE, 0);
    lv_obj_center(g_alert_modal);
    lv_obj_add_flag(g_alert_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_alert_modal, alert_dismiss_cb, LV_EVENT_CLICKED, NULL);
    
    // Ensure modal is on top and receives input
    lv_obj_clear_flag(g_alert_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(g_alert_modal, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_clear_flag(g_alert_modal, LV_OBJ_FLAG_SCROLL_MOMENTUM);
    
    // Force refresh to ensure modal is properly rendered and interactive
    lv_obj_invalidate(g_alert_modal);
    
    Serial.println("[ALERT] Modal created and configured");
    
    // Large icon
    lv_obj_t *icon = lv_label_create(g_alert_modal);
    lv_obj_set_style_text_font(icon, &lv_font_montserrat_48, 0);
    lv_label_set_text(icon, is_alarm ? LV_SYMBOL_BELL : LV_SYMBOL_LOOP);
    lv_obj_set_style_text_color(icon, lv_color_hex(0x00FFFF), 0);  // Yellow (BGR)
    lv_obj_align(icon, LV_ALIGN_CENTER, 0, -40);
    
    // Alert text
    lv_obj_t *title = lv_label_create(g_alert_modal);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_label_set_text(title, is_alarm ? "ALARM!" : "TIMER!");
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, 20);
    
    // Tap to dismiss instruction
    lv_obj_t *hint = lv_label_create(g_alert_modal);
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_14, 0);
    lv_label_set_text(hint, "Tap to dismiss");
    lv_obj_set_style_text_color(hint, lv_color_hex(0x888888), 0);
    lv_obj_align(hint, LV_ALIGN_CENTER, 0, 60);
    
    Serial.print("[ALERT] Showing ");
    Serial.println(is_alarm ? "ALARM" : "TIMER");
}

// Flash alert modal background (called from main loop)
void update_alert_flash() {
    if (!alert_active || !g_alert_modal) return;
    
    // Flash every 500ms
    unsigned long elapsed = millis() - alert_start_time;
    bool flash_on = ((elapsed / 500) % 2) == 0;
    
    if (flash_on) {
        lv_obj_set_style_bg_color(g_alert_modal, lv_color_hex(0x0000AA), 0);  // Bright red (BGR)
    } else {
        lv_obj_set_style_bg_color(g_alert_modal, lv_color_hex(0x000033), 0);  // Dark red (BGR)
    }
}

// Check if alarm should fire (called from update_ui)
void check_alarm_trigger(uint8_t current_hour, uint8_t current_minute) {
    if (!alarm_enabled) return;
    if (alert_active) return;  // Already showing an alert
    
    // Convert alarm time to 24-hour format
    uint8_t alarm_hour_24 = alarm_h;
    if (alarm_h == 12) {
        alarm_hour_24 = alarm_is_pm ? 12 : 0;
    } else {
        alarm_hour_24 = alarm_is_pm ? (alarm_h + 12) : alarm_h;
    }
    
    // Check if current time matches alarm time
    if (current_hour == alarm_hour_24 && current_minute == alarm_m) {
        // Prevent re-triggering in the same minute
        if (alarm_fired_minute != current_minute) {
            alarm_fired_minute = current_minute;
            Serial.printf("[ALARM] FIRING! Time: %02d:%02d\n", current_hour, current_minute);
            show_alert_modal(true);
        }
    } else {
        // Reset fired flag when minute changes
        if (alarm_fired_minute != 255 && current_minute != alarm_fired_minute) {
            alarm_fired_minute = 255;
        }
    }
}

void create_teams_modal() {
    if (g_teams_modal) return;  // Already open
    
    // Create modal background
    g_teams_modal = lv_obj_create(XW_SCREEN_ACTIVE());
    lv_obj_set_size(g_teams_modal, 240, 240);
    lv_obj_set_style_bg_color(g_teams_modal, lv_color_hex(0x1A1A1A), 0);
    lv_obj_set_style_border_width(g_teams_modal, 0, 0);
    lv_obj_set_style_pad_all(g_teams_modal, 0, 0);
    lv_obj_align(g_teams_modal, LV_ALIGN_CENTER, 0, 0);
    
    // Title
    lv_obj_t *lbl_title = lv_label_create(g_teams_modal);
    lv_label_set_text(lbl_title, "Teams Status");
    lv_obj_set_style_text_font(lbl_title, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_title, lv_color_white(), 0);
    lv_obj_align(lbl_title, LV_ALIGN_TOP_MID, 0, 10);
    
    // Current status display
    lv_obj_t *lbl_status = lv_label_create(g_teams_modal);
    lv_label_set_text(lbl_status, teams_status_names[teams_current_status]);
    lv_obj_set_style_text_font(lbl_status, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_status, lv_color_white(), 0);
    lv_obj_align(lbl_status, LV_ALIGN_TOP_MID, 0, 35);
    
    // 2x2 grid of round buttons - sized for circular display
    // Available (top-left) - GREEN
    lv_obj_t *btn_available = lv_btn_create(g_teams_modal);
    lv_obj_set_size(btn_available, 55, 55);
    lv_obj_set_style_radius(btn_available, 27, 0);
    lv_obj_set_style_bg_color(btn_available, (teams_current_status == TEAMS_STATUS_AVAILABLE) ? lv_color_hex(0x00CC00) : lv_color_hex(0x004400), 0);
    lv_obj_set_style_border_width(btn_available, 2, 0);
    lv_obj_set_style_border_color(btn_available, lv_color_hex(0x00FF00), 0);
    lv_obj_align(btn_available, LV_ALIGN_CENTER, -38, -35);
    lv_obj_add_event_cb(btn_available, [](lv_event_t *e) {
        teams_current_status = TEAMS_STATUS_AVAILABLE;
        Serial.println("[TEAMS] Set to Available");
        XW_OBJ_DEL(g_teams_modal);
        g_teams_modal = NULL;
    }, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_avail = lv_label_create(btn_available);
    lv_label_set_text(lbl_avail, "Avail");
    lv_obj_set_style_text_font(lbl_avail, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_avail, lv_color_white(), 0);
    lv_obj_center(lbl_avail);
    teams_status_buttons[TEAMS_STATUS_AVAILABLE] = btn_available;
    
    // In Meeting (top-right) - RED
    lv_obj_t *btn_meeting = lv_btn_create(g_teams_modal);
    lv_obj_set_size(btn_meeting, 55, 55);
    lv_obj_set_style_radius(btn_meeting, 27, 0);
    lv_obj_set_style_bg_color(btn_meeting, (teams_current_status == TEAMS_STATUS_IN_MEETING) ? lv_color_hex(0xFF3333) : lv_color_hex(0x660000), 0);
    lv_obj_set_style_border_width(btn_meeting, 2, 0);
    lv_obj_set_style_border_color(btn_meeting, lv_color_hex(0xFF6666), 0);
    lv_obj_align(btn_meeting, LV_ALIGN_CENTER, 38, -35);
    lv_obj_add_event_cb(btn_meeting, [](lv_event_t *e) {
        teams_current_status = TEAMS_STATUS_IN_MEETING;
        Serial.println("[TEAMS] Set to In Meeting");
        XW_OBJ_DEL(g_teams_modal);
        g_teams_modal = NULL;
    }, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_meeting = lv_label_create(btn_meeting);
    lv_label_set_text(lbl_meeting, "In\nMtg");
    lv_obj_set_style_text_font(lbl_meeting, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_meeting, lv_color_white(), 0);
    lv_label_set_long_mode(lbl_meeting, LV_LABEL_LONG_WRAP);
    lv_obj_center(lbl_meeting);
    teams_status_buttons[TEAMS_STATUS_IN_MEETING] = btn_meeting;
    
    // Offline (bottom-left) - GREY
    lv_obj_t *btn_offline = lv_btn_create(g_teams_modal);
    lv_obj_set_size(btn_offline, 55, 55);
    lv_obj_set_style_radius(btn_offline, 27, 0);
    lv_obj_set_style_bg_color(btn_offline, (teams_current_status == TEAMS_STATUS_APPEAR_OFFLINE) ? lv_color_hex(0x888888) : lv_color_hex(0x333333), 0);
    lv_obj_set_style_border_width(btn_offline, 2, 0);
    lv_obj_set_style_border_color(btn_offline, lv_color_hex(0xAAAAAA), 0);
    lv_obj_align(btn_offline, LV_ALIGN_CENTER, -38, 35);
    lv_obj_add_event_cb(btn_offline, [](lv_event_t *e) {
        teams_current_status = TEAMS_STATUS_APPEAR_OFFLINE;
        Serial.println("[TEAMS] Set to Offline");
        XW_OBJ_DEL(g_teams_modal);
        g_teams_modal = NULL;
    }, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_offline = lv_label_create(btn_offline);
    lv_label_set_text(lbl_offline, "Off");
    lv_obj_set_style_text_font(lbl_offline, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_offline, lv_color_white(), 0);
    lv_obj_center(lbl_offline);
    teams_status_buttons[TEAMS_STATUS_APPEAR_OFFLINE] = btn_offline;
    
    // Do Not Disturb (bottom-right) - PURPLE
    lv_obj_t *btn_dnd = lv_btn_create(g_teams_modal);
    lv_obj_set_size(btn_dnd, 55, 55);
    lv_obj_set_style_radius(btn_dnd, 27, 0);
    lv_obj_set_style_bg_color(btn_dnd, (teams_current_status == TEAMS_STATUS_DND) ? lv_color_hex(0xAA00FF) : lv_color_hex(0x330066), 0);
    lv_obj_set_style_border_width(btn_dnd, 2, 0);
    lv_obj_set_style_border_color(btn_dnd, lv_color_hex(0xDD66FF), 0);
    lv_obj_align(btn_dnd, LV_ALIGN_CENTER, 38, 35);
    lv_obj_add_event_cb(btn_dnd, [](lv_event_t *e) {
        teams_current_status = TEAMS_STATUS_DND;
        Serial.println("[TEAMS] Set to DND");
        XW_OBJ_DEL(g_teams_modal);
        g_teams_modal = NULL;
    }, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_dnd = lv_label_create(btn_dnd);
    lv_label_set_text(lbl_dnd, "DND");
    lv_obj_set_style_text_font(lbl_dnd, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_dnd, lv_color_white(), 0);
    lv_obj_center(lbl_dnd);
    teams_status_buttons[TEAMS_STATUS_DND] = btn_dnd;
    
    // Round X close button (bottom center)
    lv_obj_t *btn_close = lv_btn_create(g_teams_modal);
    lv_obj_set_size(btn_close, 40, 40);
    lv_obj_set_style_radius(btn_close, 20, 0);
    lv_obj_set_style_bg_color(btn_close, lv_color_hex(0xFF4444), 0);
    lv_obj_set_style_border_width(btn_close, 2, 0);
    lv_obj_set_style_border_color(btn_close, lv_color_hex(0xFF8888), 0);
    lv_obj_align(btn_close, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_add_event_cb(btn_close, [](lv_event_t *e) {
        XW_OBJ_DEL(g_teams_modal);
        g_teams_modal = NULL;
    }, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_close = lv_label_create(btn_close);
    lv_label_set_text(lbl_close, "X");
    lv_obj_set_style_text_font(lbl_close, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(lbl_close, lv_color_white(), 0);
    lv_obj_center(lbl_close);
    
    Serial.println("[TEAMS] Modal created");
}

// Update live diagnostic data (call periodically while modal is open)
void update_diagnostics_display() {
    if (!g_diagnostics_modal) return;  // Modal not open
    
    // Update every 500ms
    if (millis() - diag_last_update_time < 500) return;
    diag_last_update_time = millis();
    
    char line[80];
    
    // Battery - with color coding
    if (diag_lbl_battery) {
        snprintf(line, sizeof(line), "%-12s %.2fV,%d%%", "Battery", bat_voltage, bat_pct);
        lv_label_set_text(diag_lbl_battery, line);
        lv_obj_set_style_text_color(diag_lbl_battery, get_battery_color(), 0);  // Red/Yellow/Green
    }
    
    // USB / Charging State
    if (diag_lbl_usb) {
        snprintf(line, sizeof(line), "%-12s %s", "Charge", is_charging ? "Charging" : "Discharging");
        lv_label_set_text(diag_lbl_usb, line);
        lv_obj_set_style_text_color(diag_lbl_usb, is_charging ? lv_color_hex(0x00FFFF) : lv_color_white(), 0);  // Cyan if charging
    }
    
    // Brightness
    if (diag_lbl_brightness) {
        snprintf(line, sizeof(line), "%-12s %d/255", "Brightness", brightness_level);
        lv_label_set_text(diag_lbl_brightness, line);
        lv_obj_set_style_text_color(diag_lbl_brightness, lv_color_white(), 0);
    }
    
    // IMU X - light grey
    if (diag_lbl_imu_x) {
        float imu_x = myIMU.readFloatAccelX();
        snprintf(line, sizeof(line), "%-12s %.2fG", "IMU X", imu_x);
        lv_label_set_text(diag_lbl_imu_x, line);
        lv_obj_set_style_text_color(diag_lbl_imu_x, lv_color_hex(0xAAAAAA), 0);
    }
    
    // IMU Y - light grey
    if (diag_lbl_imu_y) {
        float imu_y = myIMU.readFloatAccelY();
        snprintf(line, sizeof(line), "%-12s %.2fG", "IMU Y", imu_y);
        lv_label_set_text(diag_lbl_imu_y, line);
        lv_obj_set_style_text_color(diag_lbl_imu_y, lv_color_hex(0xAAAAAA), 0);
    }
    
    // IMU Z - light grey
    if (diag_lbl_imu_z) {
        float imu_z = myIMU.readFloatAccelZ();
        snprintf(line, sizeof(line), "%-12s %.2fG", "IMU Z", imu_z);
        lv_label_set_text(diag_lbl_imu_z, line);
        lv_obj_set_style_text_color(diag_lbl_imu_z, lv_color_hex(0xAAAAAA), 0);
    }
    
    // Touch X - light grey
    if (diag_lbl_touch_x) {
        if (touch.x == 0 && touch.y == 0) {
            snprintf(line, sizeof(line), "%-12s %d(idle)", "Touch X", touch.x);
        } else {
            snprintf(line, sizeof(line), "%-12s %d", "Touch X", touch.x);
        }
        lv_label_set_text(diag_lbl_touch_x, line);
        lv_obj_set_style_text_color(diag_lbl_touch_x, lv_color_hex(0xAAAAAA), 0);
    }
    
    // Touch Y - light grey
    if (diag_lbl_touch_y) {
        snprintf(line, sizeof(line), "%-12s %d", "Touch Y", touch.y);
        lv_label_set_text(diag_lbl_touch_y, line);
        lv_obj_set_style_text_color(diag_lbl_touch_y, lv_color_hex(0xAAAAAA), 0);
    }
    
    // RTC Battery - with color coding
    if (diag_lbl_rtc_batt) {
        bool rtc_ok = get_rtc_battery_status();
        snprintf(line, sizeof(line), "%-12s %s", "RTC Batt", rtc_ok ? "OK" : "LOW");
        lv_label_set_text(diag_lbl_rtc_batt, line);
        lv_obj_set_style_text_color(diag_lbl_rtc_batt, rtc_ok ? lv_color_hex(0x00FF00) : lv_color_hex(0xFF0000), 0);  // Green/Red
    }
}

// Build diagnostics modal content
void build_diagnostics_modal() {
    if (g_diagnostics_modal) {
        XW_OBJ_DEL_ASYNC(g_diagnostics_modal);
    }
    
    // Clear old label pointers
    diag_lbl_battery = NULL;
    diag_lbl_usb = NULL;
    diag_lbl_brightness = NULL;
    diag_lbl_imu_x = NULL;
    diag_lbl_imu_y = NULL;
    diag_lbl_imu_z = NULL;
    diag_lbl_touch_x = NULL;
    diag_lbl_touch_y = NULL;
    diag_lbl_rtc_batt = NULL;
    
    g_diagnostics_modal = lv_obj_create(XW_SCREEN_ACTIVE());
    lv_obj_set_size(g_diagnostics_modal, 220, 235);
    lv_obj_set_style_bg_color(g_diagnostics_modal, lv_color_black(), 0);
    lv_obj_set_style_border_width(g_diagnostics_modal, 2, 0);
    lv_obj_set_style_border_color(g_diagnostics_modal, lv_color_hex(0x666666), 0);
    lv_obj_set_style_radius(g_diagnostics_modal, 8, 0);
    lv_obj_set_style_pad_all(g_diagnostics_modal, 6, 0);
    lv_obj_center(g_diagnostics_modal);
    lv_obj_add_flag(g_diagnostics_modal, LV_OBJ_FLAG_CLICKABLE);
    
    // Title
    lv_obj_t *title = lv_label_create(g_diagnostics_modal);
    lv_label_set_text(title, "DIAGNOSTICS");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 4);
    
    // Scrollable container for content
    lv_obj_t *scroll = lv_obj_create(g_diagnostics_modal);
    lv_obj_set_size(scroll, 210, 180);  // Leave room for button at bottom
    lv_obj_set_style_bg_color(scroll, lv_color_hex(0x1A1A1A), 0);
    lv_obj_set_style_border_width(scroll, 0, 0);
    lv_obj_set_style_pad_all(scroll, 2, 0);
    lv_obj_align(scroll, LV_ALIGN_TOP_MID, 0, 25);
    lv_obj_set_scrollbar_mode(scroll, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_flex_flow(scroll, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(scroll, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    
    // Battery - with color coding
    {
        char line[80];
        snprintf(line, sizeof(line), "%-12s %.2fV,%d%%", "Battery", bat_voltage, bat_pct);
        diag_lbl_battery = lv_label_create(scroll);
        lv_label_set_text(diag_lbl_battery, line);
        lv_obj_set_style_text_font(diag_lbl_battery, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(diag_lbl_battery, get_battery_color(), 0);  // Color-coded
        lv_obj_set_width(diag_lbl_battery, 200);
    }
    
    // USB
    {
        char line[80];
        snprintf(line, sizeof(line), "%-12s %s", "USB", bat_voltage > 4.5 ? "Yes" : "No");
        diag_lbl_usb = lv_label_create(scroll);
        lv_label_set_text(diag_lbl_usb, line);
        lv_obj_set_style_text_font(diag_lbl_usb, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(diag_lbl_usb, lv_color_white(), 0);
        lv_obj_set_width(diag_lbl_usb, 200);
    }
    
    // Brightness
    {
        char line[80];
        snprintf(line, sizeof(line), "%-12s %d/255", "Brightness", brightness_level);
        diag_lbl_brightness = lv_label_create(scroll);
        lv_label_set_text(diag_lbl_brightness, line);
        lv_obj_set_style_text_font(diag_lbl_brightness, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(diag_lbl_brightness, lv_color_white(), 0);
        lv_obj_set_width(diag_lbl_brightness, 200);
    }
    
    // IMU X
    {
        float imu_x = myIMU.readFloatAccelX();
        char line[80];
        snprintf(line, sizeof(line), "%-12s %.2fG", "IMU X", imu_x);
        diag_lbl_imu_x = lv_label_create(scroll);
        lv_label_set_text(diag_lbl_imu_x, line);
        lv_obj_set_style_text_font(diag_lbl_imu_x, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(diag_lbl_imu_x, lv_color_hex(0xAAAAAA), 0);  // Light grey
        lv_obj_set_width(diag_lbl_imu_x, 200);
    }
    
    // IMU Y
    {
        float imu_y = myIMU.readFloatAccelY();
        char line[80];
        snprintf(line, sizeof(line), "%-12s %.2fG", "IMU Y", imu_y);
        diag_lbl_imu_y = lv_label_create(scroll);
        lv_label_set_text(diag_lbl_imu_y, line);
        lv_obj_set_style_text_font(diag_lbl_imu_y, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(diag_lbl_imu_y, lv_color_hex(0xAAAAAA), 0);
        lv_obj_set_width(diag_lbl_imu_y, 200);
    }
    
    // IMU Z
    {
        float imu_z = myIMU.readFloatAccelZ();
        char line[80];
        snprintf(line, sizeof(line), "%-12s %.2fG", "IMU Z", imu_z);
        diag_lbl_imu_z = lv_label_create(scroll);
        lv_label_set_text(diag_lbl_imu_z, line);
        lv_obj_set_style_text_font(diag_lbl_imu_z, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(diag_lbl_imu_z, lv_color_hex(0xAAAAAA), 0);
        lv_obj_set_width(diag_lbl_imu_z, 200);
    }
    
    // Touch X
    {
        char line[80];
        if (touch.x == 0 && touch.y == 0) {
            snprintf(line, sizeof(line), "%-12s %d(idle)", "Touch X", touch.x);
        } else {
            snprintf(line, sizeof(line), "%-12s %d", "Touch X", touch.x);
        }
        diag_lbl_touch_x = lv_label_create(scroll);
        lv_label_set_text(diag_lbl_touch_x, line);
        lv_obj_set_style_text_font(diag_lbl_touch_x, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(diag_lbl_touch_x, lv_color_hex(0xAAAAAA), 0);
        lv_obj_set_width(diag_lbl_touch_x, 200);
    }
    
    // Touch Y
    {
        char line[80];
        snprintf(line, sizeof(line), "%-12s %d", "Touch Y", touch.y);
        diag_lbl_touch_y = lv_label_create(scroll);
        lv_label_set_text(diag_lbl_touch_y, line);
        lv_obj_set_style_text_font(diag_lbl_touch_y, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(diag_lbl_touch_y, lv_color_hex(0xAAAAAA), 0);
        lv_obj_set_width(diag_lbl_touch_y, 200);
    }
    
    // RTC Battery - with color coding
    {
        bool rtc_ok = get_rtc_battery_status();
        char line[80];
        snprintf(line, sizeof(line), "%-12s %s", "RTC Batt", rtc_ok ? "OK" : "LOW");
        diag_lbl_rtc_batt = lv_label_create(scroll);
        lv_label_set_text(diag_lbl_rtc_batt, line);
        lv_obj_set_style_text_font(diag_lbl_rtc_batt, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(diag_lbl_rtc_batt, rtc_ok ? lv_color_hex(0x00FF00) : lv_color_hex(0xFF0000), 0);  // Green/Red
        lv_obj_set_width(diag_lbl_rtc_batt, 200);
    }
    
    // Add spacing before buttons
    lv_obj_t *spacer = lv_obj_create(scroll);
    lv_obj_set_size(spacer, 200, 5);
    lv_obj_set_style_bg_color(spacer, lv_color_hex(0x1A1A1A), 0);
    lv_obj_set_style_border_width(spacer, 0, 0);
    
    // Close Button - centered at bottom of scrollable data
    lv_obj_t *btn_close = lv_btn_create(scroll);
    lv_obj_set_size(btn_close, 100, 30);
    lv_obj_set_style_bg_color(btn_close, lv_color_hex(0x0080FF), 0);  // Blue
    lv_obj_set_style_radius(btn_close, 4, 0);
    lv_obj_set_style_border_width(btn_close, 1, 0);
    lv_obj_set_style_border_color(btn_close, lv_color_white(), 0);
    lv_obj_add_flag(btn_close, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(btn_close, diag_close_btn_cb, LV_EVENT_CLICKED, NULL);
    
    lv_obj_t *lbl_btn = lv_label_create(btn_close);
    lv_label_set_text(lbl_btn, "Close");
    lv_obj_set_style_text_font(lbl_btn, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_btn, lv_color_white(), 0);
    lv_obj_center(lbl_btn);
    
    // Spacing between Close and DFU
    lv_obj_t *spacer2 = lv_obj_create(scroll);
    lv_obj_set_size(spacer2, 200, 20);
    lv_obj_set_style_bg_color(spacer2, lv_color_hex(0x1A1A1A), 0);
    lv_obj_set_style_border_width(spacer2, 0, 0);
    
    // DFU Button - centered further down in scrollable list
    lv_obj_t *btn_dfu = lv_btn_create(scroll);
    lv_obj_set_size(btn_dfu, 100, 30);
    lv_obj_set_style_bg_color(btn_dfu, lv_color_hex(0xFF6600), 0);  // Orange for DFU
    lv_obj_set_style_radius(btn_dfu, 4, 0);
    lv_obj_set_style_border_width(btn_dfu, 1, 0);
    lv_obj_set_style_border_color(btn_dfu, lv_color_white(), 0);
    lv_obj_add_flag(btn_dfu, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(btn_dfu, diag_dfu_btn_cb, LV_EVENT_CLICKED, NULL);
    
    lv_obj_t *lbl_dfu = lv_label_create(btn_dfu);
    lv_label_set_text(lbl_dfu, "DFU");
    lv_obj_set_style_text_font(lbl_dfu, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_dfu, lv_color_white(), 0);
    lv_obj_center(lbl_dfu);
    
    // Initialize update timer
    diag_last_update_time = millis();
    
    Serial.println("[DIAG] Diagnostics modal opened");
}

// Clock face tap callback for diagnostics unlock sequence and battery long-press
static void clock_face_tap_cb(lv_event_t * e) {
    lv_event_code_t code = lv_event_get_code(e);
    
    if (code == LV_EVENT_CLICKED) {
        // Get tap coordinates
        lv_indev_t * indev = lv_indev_get_act();
        lv_point_t point;
        lv_indev_get_point(indev, &point);
        
        Serial.print("[DIAG] Clock tap at (");
        Serial.print(point.x); Serial.print(","); Serial.print(point.y);
        Serial.print(") - Step "); Serial.println(diag_unlock_step);
        
        // Process clock position tap for unlock sequence
        process_clock_tap(point.x, point.y);
    } 
    else if (code == LV_EVENT_LONG_PRESSED) {
        // Sequence detection now happens on tap, not long-press
        // This was the old method - keeping for other functionality if needed
    }
}

void build_face_pilot(lv_obj_t *parent) {
    // 1. Ticks
    static lv_point_t tick_points[12][2]; 
    static lv_style_t style_tick;
    lv_style_init(&style_tick);
    lv_style_set_line_width(&style_tick, 3);
    lv_style_set_line_color(&style_tick, lv_color_white());

    for (int i = 0; i < 12; i++) {
        float angle = (i * 30 - 90) * (PI / 180.0f);
        tick_points[i][0].x = 120 + (int)(cos(angle) * 119);
        tick_points[i][0].y = 120 + (int)(sin(angle) * 119);
        tick_points[i][1].x = 120 + (int)(cos(angle) * 110); // Changed from 105 to 110 to make room
        tick_points[i][1].y = 120 + (int)(sin(angle) * 110); // Changed from 105 to 110
        
        lv_obj_t *line = lv_line_create(parent);
        lv_line_set_points(line, tick_points[i], 2);
        lv_obj_add_style(line, &style_tick, 0);
    }
    
    // 2. Numbers
    for (int i = 1; i <= 12; i++) {
        float angle = (i * 30 - 90) * (PI / 180.0f);
        int x = 120 + (int)(cos(angle) * 100); // Changed from 92 to 100 (Closer to edge)
        int y = 120 + (int)(sin(angle) * 100); // Changed from 92 to 100
        lv_obj_t *label = lv_label_create(parent);
        lv_label_set_text_fmt(label, "%d", i);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_20, 0); 
        lv_obj_set_style_text_color(label, lv_color_white(), 0);
        lv_obj_set_pos(label, x - 8, y - 10);
        // Store number reference for flashing (index 0 = 12, 1 = 1, 2 = 2, etc)
        int idx = (i == 12) ? 0 : i;
        g_numbers[idx] = label;
    }

    // 3. Hands - Swapped Colors
    // HOUR = BLUE (0xFF0000 in BGR)
    static lv_style_t style_hour;
    lv_style_init(&style_hour);
    lv_style_set_line_width(&style_hour, 6);
    lv_style_set_line_color(&style_hour, lv_color_hex(0xFF0000)); // Blue
    lv_style_set_line_rounded(&style_hour, true);
    g_line_hour = lv_line_create(parent);
    lv_obj_add_style(g_line_hour, &style_hour, 0);

    // MINUTE = GREEN (0x00FF00)
    static lv_style_t style_min;
    lv_style_init(&style_min);
    lv_style_set_line_width(&style_min, 4);
    lv_style_set_line_color(&style_min, lv_color_hex(0x00FF00)); // Green
    lv_style_set_line_rounded(&style_min, true);
    g_line_min = lv_line_create(parent);
    lv_obj_add_style(g_line_min, &style_min, 0);

    // SECOND = RED (0x0000FF in BGR)
    static lv_style_t style_sec;
    lv_style_init(&style_sec);
    lv_style_set_line_width(&style_sec, 2);
    lv_style_set_line_color(&style_sec, lv_color_hex(0x0000FF)); // Red
    g_line_sec = lv_line_create(parent);
    lv_obj_add_style(g_line_sec, &style_sec, 0);

    // 4. Day of Week at 9 o'clock (Left)
    g_label_dotw = lv_label_create(parent);
    lv_label_set_text(g_label_dotw, "---");
    lv_obj_set_style_text_font(g_label_dotw, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_label_dotw, lv_color_hex(0x00FF00), 0); // Green
    lv_obj_align(g_label_dotw, LV_ALIGN_LEFT_MID, 45, 0); // Shifted in from edge

    // 5. Month + Date Box at 3 o'clock (Right)
    // Month Label
    g_label_month = lv_label_create(parent);
    lv_label_set_text(g_label_month, "---");
    lv_obj_set_style_text_font(g_label_month, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_label_month, lv_color_hex(0x00FF00), 0); // Green
    lv_obj_align(g_label_month, LV_ALIGN_RIGHT_MID, -65, 0);

    // Date Box
    g_cont_date_box = lv_obj_create(parent);
    lv_obj_set_size(g_cont_date_box, 30, 24);
    lv_obj_align(g_cont_date_box, LV_ALIGN_RIGHT_MID, -30, 0);
    
    // CHANGED: Outline style
    lv_obj_set_style_bg_opa(g_cont_date_box, LV_OPA_TRANSP, 0); // Transparent BG
    lv_obj_set_style_border_width(g_cont_date_box, 2, 0); // 2px Border
    lv_obj_set_style_border_color(g_cont_date_box, lv_color_hex(0x00FF00), 0); // Green Border
    
    lv_obj_set_style_radius(g_cont_date_box, 4, 0); // Slight radius
    lv_obj_set_scrollbar_mode(g_cont_date_box, LV_SCROLLBAR_MODE_OFF);
    
    // Prevent date box from being dragged with tile
    lv_obj_clear_flag(g_cont_date_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_cont_date_box, LV_OBJ_FLAG_IGNORE_LAYOUT);

    g_label_date_num = lv_label_create(g_cont_date_box);
    lv_obj_set_style_text_font(g_label_date_num, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_label_date_num, lv_color_white(), 0); // White Text
    lv_obj_center(g_label_date_num);
    lv_label_set_text(g_label_date_num, "--");

    // 6. Battery Display (Segmented)
    build_battery_display(parent);

    // 7. Status Icons
    // Alarm Bell (Near 8 o'clock position)
    g_icon_alarm = lv_label_create(parent);
    lv_label_set_text(g_icon_alarm, LV_SYMBOL_BELL);
    lv_obj_set_style_text_color(g_icon_alarm, lv_color_hex(0x0080FF), 0); // Orange (BGR)
    lv_obj_align(g_icon_alarm, LV_ALIGN_CENTER, -50, 50);  // 8 o'clock area
    lv_obj_add_flag(g_icon_alarm, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_icon_alarm, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_icon_alarm, alarm_toggle_event_handler, LV_EVENT_CLICKED, NULL);
    // Also add a hidden switch to track state (will be toggled when icon is clicked)
    lv_obj_t * hidden_alarm_sw = lv_switch_create(parent);
    lv_obj_add_flag(hidden_alarm_sw, LV_OBJ_FLAG_HIDDEN);
    if(alarm_enabled) lv_obj_add_state(hidden_alarm_sw, LV_STATE_CHECKED);
    // Store pointer so toggle handler can access it
    g_alarm_sw = hidden_alarm_sw;
    lv_obj_add_event_cb(hidden_alarm_sw, alarm_toggle_event_handler, LV_EVENT_VALUE_CHANGED, NULL); 

// Timer Display and Control - REMOVED (use timer modal instead)

    // Timer Loop Icon (Near 4 o'clock)
    g_icon_timer = lv_label_create(parent);
    lv_label_set_text(g_icon_timer, LV_SYMBOL_LOOP); 
    lv_obj_set_style_text_color(g_icon_timer, lv_color_white(), 0);
    lv_obj_align(g_icon_timer, LV_ALIGN_CENTER, 50, 50); 
    lv_obj_add_flag(g_icon_timer, LV_OBJ_FLAG_HIDDEN); 
    
    // Digital Clock - split into 3 parts to center on colon
    // Colon (centered on watch face)
    g_digital_colon = lv_label_create(parent);
    lv_obj_set_style_text_font(g_digital_colon, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_digital_colon, lv_color_hex(0x888888), 0);
    lv_label_set_text(g_digital_colon, ":");
    lv_obj_align(g_digital_colon, LV_ALIGN_TOP_MID, 0, 55);
    
    // Hours (right-aligned, to the left of colon)
    g_digital_clock = lv_label_create(parent);
    lv_obj_set_style_text_font(g_digital_clock, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_digital_clock, lv_color_hex(0x888888), 0);
    lv_obj_align_to(g_digital_clock, g_digital_colon, LV_ALIGN_OUT_LEFT_MID, 0, 0);
    lv_obj_add_flag(g_digital_clock, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_digital_clock, [](lv_event_t *e) {
        // Only show alarm preview if not showing timer and alarm is set
        if (!timer_running && alarm_enabled) {
            showing_alarm_preview = true;
            alarm_preview_start = millis();
            Serial.println("[CLOCK] Showing alarm preview");
        }
    }, LV_EVENT_CLICKED, NULL);
    
    // Minutes (left-aligned, to the right of colon)
    g_digital_minutes = lv_label_create(parent);
    lv_obj_set_style_text_font(g_digital_minutes, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_digital_minutes, lv_color_hex(0x888888), 0);
    lv_obj_align_to(g_digital_minutes, g_digital_colon, LV_ALIGN_OUT_RIGHT_MID, 0, 0);
    lv_obj_add_flag(g_digital_minutes, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_digital_minutes, [](lv_event_t *e) {
        if (!timer_running && alarm_enabled) {
            showing_alarm_preview = true;
            alarm_preview_start = millis();
        }
    }, LV_EVENT_CLICKED, NULL);
    
    // AM/PM indicator (smaller font)
    g_digital_ampm = lv_label_create(parent);
    lv_obj_set_style_text_font(g_digital_ampm, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_digital_ampm, lv_color_hex(0x888888), 0);
    lv_obj_align_to(g_digital_ampm, g_digital_minutes, LV_ALIGN_OUT_RIGHT_BOTTOM, 2, -2);
    lv_obj_add_flag(g_digital_ampm, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_digital_ampm, [](lv_event_t *e) {
        // Same behavior as clock tap
        if (!timer_running && alarm_enabled) {
            showing_alarm_preview = true;
            alarm_preview_start = millis();
        }
    }, LV_EVENT_CLICKED, NULL);
    
    // Make colon clickable too
    lv_obj_add_flag(g_digital_colon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_digital_colon, [](lv_event_t *e) {
        if (!timer_running && alarm_enabled) {
            showing_alarm_preview = true;
            alarm_preview_start = millis();
        }
    }, LV_EVENT_CLICKED, NULL);
    
    // Enable tap and long-press detection on parent (clock face)
    lv_obj_add_flag(parent, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(parent, clock_face_tap_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(parent, clock_face_tap_cb, LV_EVENT_LONG_PRESSED, NULL);
}

// ==========================================
//         TOOLS LAUNCHER (Left Tile)
// ==========================================

static void launcher_alarm_cb(lv_event_t * e) {
    wake_up();
    show_alarm_setup(e);
}

static void launcher_stopwatch_cb(lv_event_t * e) {
    wake_up();
    if (g_sw_modal) return;  // Already open
    
    Serial.println("Stopwatch launcher clicked");
    
    // Create stopwatch modal - circular design
    g_sw_modal = xw_create_modal_fullscreen();
    
    // Title
    lv_obj_t *title = lv_label_create(g_sw_modal);
    lv_label_set_text(title, "Stopwatch");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x00FF00), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 15);
    
    // Time display
    g_sw_label = lv_label_create(g_sw_modal);
    lv_label_set_text(g_sw_label, "00:00.0");
    lv_obj_set_style_text_font(g_sw_label, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(g_sw_label, lv_color_white(), 0);
    lv_obj_align(g_sw_label, LV_ALIGN_TOP_MID, 0, 50);

    // Lap times list
    g_sw_lap_list = lv_list_create(g_sw_modal);
    lv_obj_set_size(g_sw_lap_list, 180, 80);
    lv_obj_align(g_sw_lap_list, LV_ALIGN_CENTER, 0, 35);
    lv_obj_set_style_bg_color(g_sw_lap_list, lv_color_black(), 0);
    lv_obj_set_style_border_width(g_sw_lap_list, 0, 0);
    update_lap_display();
    
    // START/PAUSE button
    lv_obj_t *btn_play = lv_btn_create(g_sw_modal);
    lv_obj_set_size(btn_play, 80, 40);
    lv_obj_align(btn_play, LV_ALIGN_BOTTOM_LEFT, 20, -20);
    lv_obj_add_event_cb(btn_play, sw_start_pause_handler, LV_EVENT_CLICKED, NULL);
    g_sw_btn_label = lv_label_create(btn_play);
    lv_label_set_text(g_sw_btn_label, sw_running ? "PAUSE" : "START");
    lv_obj_set_style_text_color(g_sw_btn_label, lv_color_black(), 0);
    lv_obj_center(g_sw_btn_label);
    
    // LAP/RESET button
    lv_obj_t *btn_lap = lv_btn_create(g_sw_modal);
    lv_obj_set_size(btn_lap, 80, 40);
    lv_obj_align(btn_lap, LV_ALIGN_BOTTOM_RIGHT, -20, -20);
    lv_obj_add_event_cb(btn_lap, sw_lap_reset_handler, LV_EVENT_CLICKED, NULL);
    g_sw_lap_btn_label = lv_label_create(btn_lap);
    lv_label_set_text(g_sw_lap_btn_label, sw_running ? "LAP" : "RESET");
    lv_obj_set_style_text_color(g_sw_lap_btn_label, lv_color_black(), 0);
    lv_obj_center(g_sw_lap_btn_label);
    
    // Close button
    lv_obj_t *btn_close = lv_btn_create(g_sw_modal);
    lv_obj_set_size(btn_close, 30, 30);
    lv_obj_set_style_radius(btn_close, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(btn_close, lv_color_hex(0xFF3333), 0);
    lv_obj_align(btn_close, LV_ALIGN_TOP_RIGHT, -15, 15);
    lv_obj_t *lbl_close = lv_label_create(btn_close);
    lv_label_set_text(lbl_close, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_color(lbl_close, lv_color_white(), 0);
    lv_obj_center(lbl_close);
    lv_obj_add_event_cb(btn_close, [](lv_event_t *e) {
        if (g_sw_modal) {
            XW_OBJ_DEL_ASYNC(g_sw_modal);
            g_sw_modal = NULL;
        }
    }, LV_EVENT_CLICKED, NULL);
}

static void launcher_timer_cb(lv_event_t * e) {
    wake_up();
    show_timer_setup(e);
}

static void launcher_settings_cb(lv_event_t * e) {
    wake_up();
    show_settings(e);
}

// --- RIGHT LAUNCHER CALLBACKS ---
static void launcher_stepcount_cb(lv_event_t * e) {
    wake_up();
    show_stepcount_modal(e);
}

static lv_obj_t * g_history_modal = NULL;

static void history_close_cb(lv_event_t * e) {
    if (g_history_modal) {
        XW_OBJ_DEL_ASYNC(g_history_modal);
        g_history_modal = NULL;
    }
}

static void show_history_modal(lv_event_t * e) {
    if (g_history_modal) return;
    
    g_history_modal = lv_obj_create(XW_SCREEN_ACTIVE());
    lv_obj_set_size(g_history_modal, 240, 240);
    lv_obj_set_style_bg_color(g_history_modal, lv_color_black(), 0);
    lv_obj_set_style_border_width(g_history_modal, 0, 0);
    lv_obj_center(g_history_modal);
    
    // Draw horizontal lines like lined paper (every 20px)
    for (int y = 20; y < 240; y += 20) {
        lv_obj_t *line = lv_line_create(g_history_modal);
        lv_point_t line_points[] = {{0, (lv_coord_t)y}, {240, (lv_coord_t)y}};
        lv_line_set_points(line, line_points, 2);
        
        lv_obj_t *style_line = lv_line_create(g_history_modal);
        static lv_style_t style_paper_line;
        lv_style_init(&style_paper_line);
        lv_style_set_line_width(&style_paper_line, 1);
        lv_style_set_line_color(&style_paper_line, lv_color_hex(0x333333)); // Dark gray
        lv_obj_add_style(line, &style_paper_line, 0);
    }
    
    // Placeholder text
    lv_obj_t *lbl_placeholder = lv_label_create(g_history_modal);
    lv_label_set_text(lbl_placeholder, "No data yet");
    lv_obj_set_style_text_font(lbl_placeholder, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(lbl_placeholder, lv_color_hex(0x888888), 0); // Gray
    lv_obj_align(lbl_placeholder, LV_ALIGN_CENTER, 0, -30);
    
    lv_obj_t *lbl_hint = lv_label_create(g_history_modal);
    lv_label_set_text(lbl_hint, "Step data coming soon");
    lv_obj_set_style_text_font(lbl_hint, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_hint, lv_color_hex(0x666666), 0); // Darker gray
    lv_obj_align(lbl_hint, LV_ALIGN_CENTER, 0, 10);
    
    // Close button
    lv_obj_t *btn_close = lv_btn_create(g_history_modal);
    lv_obj_set_size(btn_close, 60, 40);
    lv_obj_align(btn_close, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_bg_color(btn_close, lv_color_hex(0xFF0000), 0); // Red (BGR)
    lv_obj_set_style_radius(btn_close, 8, 0);
    lv_obj_add_event_cb(btn_close, history_close_cb, LV_EVENT_CLICKED, NULL);
    
    lv_obj_t *lbl_btn = lv_label_create(btn_close);
    lv_label_set_text(lbl_btn, "OK");
    lv_obj_set_style_text_color(lbl_btn, lv_color_white(), 0);
    lv_obj_center(lbl_btn);
}

static void launcher_history_cb(lv_event_t * e) {
    wake_up();
    Serial.println("History viewer clicked");
    show_history_modal(e);
}

static void launcher_stepgoal_cb(lv_event_t * e) {
    wake_up();
    show_stepgoal_setup(e);
}

static void launcher_teams_cb(lv_event_t * e) {
    wake_up();
    Serial.println("[TEAMS] Status switcher clicked");
    create_teams_modal();
}

void build_tools_launcher_right(lv_obj_t * parent) {
    // 2x2 grid of circular icon buttons - outline only, no fill
    Serial.println("Building right launcher...");
    
    // Top-left: Step Counter
    lv_obj_t * btn_steps = lv_btn_create(parent);
    lv_obj_set_size(btn_steps, 60, 60);
    lv_obj_set_style_radius(btn_steps, 30, 0);
    lv_obj_set_style_bg_opa(btn_steps, LV_OPA_0, 0);  // Transparent background
    lv_obj_set_style_border_width(btn_steps, 2, 0);
    lv_obj_set_style_border_color(btn_steps, lv_color_hex(0xFFFF00), 0);  // Cyan
    lv_obj_align(btn_steps, LV_ALIGN_CENTER, -45, -45);
    lv_obj_add_event_cb(btn_steps, launcher_stepcount_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * icon_steps = lv_label_create(btn_steps);
    lv_label_set_text(icon_steps, GLYPH_WALKING);
    lv_obj_set_style_text_font(icon_steps, &fontawesome, 0);
    lv_obj_set_style_text_color(icon_steps, lv_color_white(), 0);
    lv_obj_center(icon_steps);

    // Top-right: History Viewer
    lv_obj_t * btn_history = lv_btn_create(parent);
    lv_obj_set_size(btn_history, 60, 60);
    lv_obj_set_style_radius(btn_history, 30, 0);
    lv_obj_set_style_bg_opa(btn_history, LV_OPA_0, 0);  // Transparent background
    lv_obj_set_style_border_width(btn_history, 2, 0);
    lv_obj_set_style_border_color(btn_history, lv_color_hex(0x00FF00), 0);  // Green
    lv_obj_align(btn_history, LV_ALIGN_CENTER, 45, -45);
    lv_obj_add_event_cb(btn_history, launcher_history_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * icon_history = lv_label_create(btn_history);
    lv_label_set_text(icon_history, "5");  // Chart-line icon
    lv_obj_set_style_text_font(icon_history, &fontawesome, 0);
    lv_obj_set_style_text_color(icon_history, lv_color_white(), 0);
    lv_obj_center(icon_history);

    // Bottom-left: Goal Setter
    lv_obj_t * btn_goal = lv_btn_create(parent);
    lv_obj_set_size(btn_goal, 60, 60);
    lv_obj_set_style_radius(btn_goal, 30, 0);
    lv_obj_set_style_bg_opa(btn_goal, LV_OPA_0, 0);  // Transparent background
    lv_obj_set_style_border_width(btn_goal, 2, 0);
    lv_obj_set_style_border_color(btn_goal, lv_color_hex(0xFF00FF), 0);  // Magenta
    lv_obj_align(btn_goal, LV_ALIGN_CENTER, -45, 45);
    lv_obj_add_event_cb(btn_goal, launcher_stepgoal_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * icon_goal = lv_label_create(btn_goal);
    lv_label_set_text(icon_goal, GLYPH_BULLSEYE);
    lv_obj_set_style_text_font(icon_goal, &fontawesome, 0);
    lv_obj_set_style_text_color(icon_goal, lv_color_white(), 0);
    lv_obj_center(icon_goal);

    // Bottom-right: Teams Status
    lv_obj_t * btn_teams = lv_btn_create(parent);
    lv_obj_set_size(btn_teams, 60, 60);
    lv_obj_set_style_radius(btn_teams, 30, 0);
    lv_obj_set_style_bg_opa(btn_teams, LV_OPA_0, 0);  // Transparent background
    lv_obj_set_style_border_width(btn_teams, 2, 0);
    lv_obj_set_style_border_color(btn_teams, lv_color_white(), 0);  // White
    lv_obj_align(btn_teams, LV_ALIGN_CENTER, 45, 45);
    lv_obj_add_event_cb(btn_teams, launcher_teams_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * icon_teams = lv_label_create(btn_teams);
    lv_label_set_text(icon_teams, GLYPH_TEAMS);
    lv_obj_set_style_text_font(icon_teams, &Teams, 0);
    lv_obj_set_style_text_color(icon_teams, lv_color_white(), 0);
    lv_obj_center(icon_teams);
    
    Serial.println("Right launcher built successfully");
}

void build_tools_launcher(lv_obj_t * parent) {
    // 2x2 grid of circular icon buttons - outline only, no fill
    Serial.println("Building tools launcher...");
    
    // Top-left: Alarm (🔔)
    lv_obj_t * btn_alarm = lv_btn_create(parent);
    lv_obj_set_size(btn_alarm, 60, 60);
    lv_obj_set_style_radius(btn_alarm, 30, 0);
    lv_obj_set_style_bg_opa(btn_alarm, LV_OPA_0, 0);  // Transparent background
    lv_obj_set_style_border_width(btn_alarm, 2, 0);
    lv_obj_set_style_border_color(btn_alarm, lv_color_hex(0x0080FF), 0);
    lv_obj_align(btn_alarm, LV_ALIGN_CENTER, -45, -45);
    lv_obj_add_event_cb(btn_alarm, launcher_alarm_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_alarm = lv_label_create(btn_alarm);
    lv_label_set_text(lbl_alarm, GLYPH_ALARM);  // "6"
    lv_obj_set_style_text_font(lbl_alarm, &fontawesome, 0);
    lv_obj_set_style_text_color(lbl_alarm, lv_color_hex(0x0080FF), 0);
    lv_obj_center(lbl_alarm);

    // Top-right: Stopwatch (play symbol for start)
    lv_obj_t * btn_stopwatch = lv_btn_create(parent);
    lv_obj_set_size(btn_stopwatch, 60, 60);
    lv_obj_set_style_radius(btn_stopwatch, 30, 0);
    lv_obj_set_style_bg_opa(btn_stopwatch, LV_OPA_0, 0);  // Transparent background
    lv_obj_set_style_border_width(btn_stopwatch, 2, 0);
    lv_obj_set_style_border_color(btn_stopwatch, lv_color_hex(0x00FF00), 0);
    lv_obj_align(btn_stopwatch, LV_ALIGN_CENTER, 45, -45);
    lv_obj_add_event_cb(btn_stopwatch, launcher_stopwatch_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_stopwatch = lv_label_create(btn_stopwatch);
    lv_label_set_text(lbl_stopwatch, GLYPH_STOPWATCH);  // "3"
    lv_obj_set_style_text_font(lbl_stopwatch, &fontawesome, 0);
    lv_obj_set_style_text_color(lbl_stopwatch, lv_color_hex(0x00FF00), 0);
    lv_obj_center(lbl_stopwatch);

    // Bottom-left: Timer (loop/refresh symbol)
    lv_obj_t * btn_timer = lv_btn_create(parent);
    lv_obj_set_size(btn_timer, 60, 60);
    lv_obj_set_style_radius(btn_timer, 30, 0);
    lv_obj_set_style_bg_opa(btn_timer, LV_OPA_0, 0);  // Transparent background
    lv_obj_set_style_border_width(btn_timer, 2, 0);
    lv_obj_set_style_border_color(btn_timer, lv_color_hex(0x00FFFF), 0);
    lv_obj_align(btn_timer, LV_ALIGN_CENTER, -45, 45);
    lv_obj_add_event_cb(btn_timer, launcher_timer_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_timer = lv_label_create(btn_timer);
    lv_label_set_text(lbl_timer, GLYPH_HOURGLASS);  // "2"
    lv_obj_set_style_text_font(lbl_timer, &fontawesome, 0);
    lv_obj_set_style_text_color(lbl_timer, lv_color_hex(0x00FFFF), 0);
    lv_obj_center(lbl_timer);

    // Bottom-right: Settings
    lv_obj_t * btn_settings = lv_btn_create(parent);
    lv_obj_set_size(btn_settings, 60, 60);
    lv_obj_set_style_radius(btn_settings, 30, 0);
    lv_obj_set_style_bg_opa(btn_settings, LV_OPA_0, 0);  // Transparent background
    lv_obj_set_style_border_width(btn_settings, 2, 0);
    lv_obj_set_style_border_color(btn_settings, lv_color_white(), 0);
    lv_obj_align(btn_settings, LV_ALIGN_CENTER, 45, 45);
    lv_obj_add_event_cb(btn_settings, launcher_settings_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_settings = lv_label_create(btn_settings);
    lv_label_set_text(lbl_settings, LV_SYMBOL_SETTINGS);
    lv_obj_set_style_text_font(lbl_settings, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(lbl_settings, lv_color_white(), 0);
    lv_obj_center(lbl_settings);
    
    Serial.println("Tools launcher built successfully");
}

// ============================================================================
//                      GADGETBRIDGE / BANGLE.JS PROTOCOL
// ============================================================================
// 
// This implements the full Bangle.js protocol for Gadgetbridge compatibility.
// Reference: https://www.espruino.com/Gadgetbridge
// Select "Bangle.js" as device type in Gadgetbridge.
//
// Protocol: JSON messages over Nordic UART Service (NUS)
// - TX: Raw JSON terminated with \n
// - RX: Wrapped as \x10GB({json})\n or GB({json})\n
//
// ============================================================================
// MESSAGES FROM PHONE → WATCH (RX)
// ============================================================================
//   t:"notify"      - Notification: id, src, title, subject, body, sender, tel
//                     reply:true means we can send REPLY response
//   t:"notify-"     - Dismiss notification by id
//   t:"notify~"     - Notification changed (partial update)
//   t:"musicinfo"   - Track: artist, album, track, dur, c (count), n (number)
//   t:"musicstate"  - State: state (play/pause), position, shuffle, repeat
//   t:"call"        - Call: cmd (incoming/accept/reject/start/end), name, number
//   t:"alarm"       - Alarms: d:[{h, m, rep, on}] (rep=weekday bitmask 0-127)
//   t:"find"        - Find device: n (bool)
//   t:"vibrate"     - Vibrate: n (pattern/duration)
//   t:"weather"     - Weather: temp, hi, lo, hum, rain, uv, code, txt, wind, wdir, loc
//   t:"act"         - Enable realtime: hrm (bool), stp (bool), int (interval secs)
//   t:"actfetch"    - Fetch activity history: ts (last sync timestamp ms)
//   t:"calendar"    - Calendar event: id, type, timestamp, durationInSeconds, title,
//                     description, location, calName, color, allDay
//   t:"calendar-"   - Remove calendar event: id
//   t:"is_gps_active" - Query GPS status (we respond with gps_power)
//   t:"nav"         - Navigation: instr, distance, action, eta (or empty = stopped)
//   t:"force_calendar_sync_start" - Request calendar sync
//
// ============================================================================
// MESSAGES TO PHONE ← WATCH (TX)
// ============================================================================
//   t:"status"      - Battery: bat (0-100), volt (float), chg (0/1)
//   t:"ver"         - Version (on connect): fw, hw
//   t:"act"         - Activity: ts (ms), stp, hrm, mov, rt (realtime), act (type)
//                     Activity types: ACTIVITY, WALKING, RUNNING, DEEP_SLEEP, etc.
//   t:"actfetch"    - Fetch state: state ("start"/"end")
//   t:"findPhone"   - Find phone: n (bool)
//   t:"music"       - Control: n (play/pause/next/previous/volumeup/volumedown)
//   t:"call"        - Call control: n (ACCEPT/REJECT/IGNORE/END)
//   t:"notify"      - Notification action: id, n (DISMISS/DISMISS_ALL/OPEN/MUTE/REPLY), msg
//   t:"info"        - Info popup: msg
//   t:"warn"        - Warning popup: msg  
//   t:"error"       - Error popup: msg
//   t:"gps_power"   - GPS status: status (bool)
//   t:"intent"      - Android intent (advanced)
//   t:"http"        - HTTP request (requires Bangle.js Gadgetbridge app)
//
// ============================================================================
// HARDWARE LIMITATIONS (XiaoWatch)
// ============================================================================
//   - No GPS hardware (always respond false)
//   - No vibration motor (find device = screen flash only)
//   - No heart rate sensor yet (hrm always 0)
//   - No recorder app (activity tracks not supported)
//
// ============================================================================

// --- Sync Intervals ---
#define GB_STATUS_SYNC_INTERVAL    30000   // 30 seconds - battery status
#define GB_ACTIVITY_SYNC_INTERVAL  60000   // 60 seconds - steps/activity

// --- Realtime Activity Settings (from Gadgetbridge "act" message) ---
static bool gb_realtime_hrm = false;       // Heart rate monitoring enabled
static bool gb_realtime_steps = false;     // Step counting enabled  
static int gb_realtime_interval = 0;       // Report interval in seconds (0=disabled)
static unsigned long gb_last_realtime = 0; // Last realtime report time

// --- Call State ---
static bool gb_call_active = false;        // Currently in a call
static char gb_call_name[32] = "";         // Caller name
static char gb_call_number[20] = "";       // Caller number

// --- Navigation State ---
static bool gb_nav_active = false;         // Navigation active
static char gb_nav_instruction[64] = "";   // Current instruction
static char gb_nav_distance[16] = "";      // Distance to next turn
static char gb_nav_eta[16] = "";           // Estimated time of arrival

// --- Calendar State ---
#define GB_MAX_CALENDAR_EVENTS 10
struct GBCalendarEvent {
    int id;
    unsigned long timestamp;
    unsigned long duration;
    char title[32];
    char location[32];
    bool allDay;
    bool active;
};
static GBCalendarEvent gb_calendar[GB_MAX_CALENDAR_EVENTS];
static int gb_calendar_count = 0;

// --- Music Info State ---
char music_artist[64] = "";
char music_album[64] = "";
char music_track[64] = "";
int music_duration = 0;
bool music_playing = false;

// --- Weather State ---
int weather_temp = 0;
int weather_hi = 0;
int weather_lo = 0;
int weather_hum = 0;
char weather_txt[32] = "";
char weather_loc[32] = "";

// ============================================================================

static lv_obj_t * g_notif_popup = NULL;
static lv_obj_t * g_notif_detail = NULL;
static lv_timer_t * g_notif_popup_timer = NULL;
static lv_obj_t * g_popup_lbl_title = NULL;
static lv_obj_t * g_popup_lbl_text = NULL;
static lv_obj_t * g_popup_lbl_nav = NULL;

static void dismiss_notif_popup() {
    if (g_notif_popup_timer) { lv_timer_del(g_notif_popup_timer); g_notif_popup_timer = NULL; }
    if (g_notif_popup) {
        XW_OBJ_DEL_ASYNC(g_notif_popup);
        g_notif_popup = NULL;
    }
    g_popup_lbl_title = NULL;
    g_popup_lbl_text = NULL;
    g_popup_lbl_nav = NULL;
    g_notif_current_index = 0;
}

static void notif_popup_timer_cb(lv_timer_t * timer) {
    (void)timer;
    g_notif_popup_timer = NULL;
    dismiss_notif_popup();
}

// Validate and sanitize incoming notification text
void sanitize_notification(char *text, size_t max_len) {
    if (!text || max_len == 0) return;
    
    size_t j = 0;
    for (size_t i = 0; text[i] && j < max_len - 1; i++) {
        unsigned char c = (unsigned char)text[i];
        
        // Allow printable ASCII (32-126) and common whitespace
        if ((c >= 32 && c <= 126) || c == '\n' || c == '\r' || c == '\t') {
            text[j++] = c;
        }
    }
    text[j] = '\0';
}

// ----------------------------------------------------------------------------
// TX Functions (Watch → Phone) - Bangle.js JSON Protocol
// All messages are raw JSON terminated with \n
// Keep messages short to avoid BLE packet fragmentation issues
// ----------------------------------------------------------------------------

// Helper: Send JSON string over BLE UART
// Let the Bluefruit library handle packetization internally.
// Use long delays to ensure transmission completes before next message.
static void gb_tx_send(const char* json) {
    if (!Bluefruit.connected()) return;
    
    Serial.printf("[GB TX] %s", json);
    
    // WORKAROUND for Gadgetbridge bug: it strips the char before \n
    // So we add a space after } to be the sacrificial character
    // Bug is in BangleJSDeviceSupport.java line 1179:
    //   String line = receivedLine.substring(0,(p>0) ? (p-1) : 0);
    // This incorrectly takes p-1 instead of p, dropping the last char
    
    size_t len = strlen(json);
    const size_t MTU = 20;
    
    // Send in MTU-sized chunks
    size_t pos = 0;
    while (pos < len) {
        size_t chunkLen = min(MTU, len - pos);
        bleuart.write((const uint8_t*)&json[pos], chunkLen);
        pos += chunkLen;
        if (pos < len) delay(50);  // Wait between chunks
    }
    
    // Flush and wait longer for Gadgetbridge to process
    bleuart.flushTXD();
    delay(150);
}

// Send battery status
// Format: {"t":"status","bat":85,"chg":1}
// Note: Keeping message SHORT to fit in fewer BLE packets
// volt field removed - was causing fragmentation issues
void gb_tx_status() {
    char json[48];
    snprintf(json, sizeof(json), 
             "{\"t\":\"status\",\"bat\":%d,\"chg\":%d} \n",
             bat_pct, is_charging ? 1 : 0);
    gb_tx_send(json);
}

// Send firmware/hardware version (call on connect)
// Format: {"t":"ver","fw":"1.1.023","hw":"XiaoWatch"}
void gb_tx_version() {
    const char* json = "{\"t\":\"ver\",\"fw\":\"1.1.023\",\"hw\":\"BANGLEJS\"} \n";
    gb_tx_send(json);
}

// Send activity data
// Format: {"t":"act","ts":1704412800000,"stp":1234,"hrm":0,"mov":0,"rt":1}
// ts = timestamp in milliseconds since 1970
// rt = 1 for realtime (not stored), 0 for historical (stored in DB)
void gb_tx_activity(bool realtime) {
    // Get current Unix timestamp in milliseconds
    // For now, use 0 to let Gadgetbridge use current time
    // TODO: Calculate from RTC when available
    unsigned long ts = 0;  
    
    char json[80];
    snprintf(json, sizeof(json),
             "{\"t\":\"act\",\"stp\":%lu,\"hrm\":0,\"rt\":%d} \n",
             step_count, realtime ? 1 : 0);
    gb_tx_send(json);
}

// Send activity fetch state notification
// state: "start" when beginning fetch, "end" when complete
void gb_tx_actfetch_state(const char* state) {
    // Use static strings for reliable transmission
    if (strcmp(state, "start") == 0) {
        gb_tx_send("{\"t\":\"actfetch\",\"state\":\"start\"} \n");
    } else {
        gb_tx_send("{\"t\":\"actfetch\",\"state\":\"end\"} \n");
    }
}

// Send find phone request
// Format: {"t":"findPhone","n":true}
void gb_tx_find_phone(bool start) {
    char json[40];
    snprintf(json, sizeof(json), "{\"t\":\"findPhone\",\"n\":%s} \n", 
             start ? "true" : "false");
    gb_tx_send(json);
}

// Send music control command
// action: "play", "pause", "next", "previous", "volumeup", "volumedown"
// Format: {"t":"music","n":"play"}
void gb_tx_music(const char* action) {
    char json[48];
    snprintf(json, sizeof(json), "{\"t\":\"music\",\"n\":\"%s\"} \n", action);
    gb_tx_send(json);
}

// Send call control command
// action: "ACCEPT", "REJECT", "IGNORE", "END"
// Format: {"t":"call","n":"ACCEPT"}
void gb_tx_call(const char* action) {
    char json[40];
    snprintf(json, sizeof(json), "{\"t\":\"call\",\"n\":\"%s\"} \n", action);
    gb_tx_send(json);
}

// Send notification response
// action: "DISMISS", "DISMISS_ALL", "OPEN", "MUTE", "REPLY"
// msg: reply text (only used with REPLY action)
// Format: {"t":"notify","id":123,"n":"DISMISS"}
// Format: {"t":"notify","id":123,"n":"REPLY","msg":"OK"}
void gb_tx_notify(int id, const char* action, const char* msg) {
    char json[128];
    if (msg && strlen(msg) > 0) {
        snprintf(json, sizeof(json), 
                 "{\"t\":\"notify\",\"id\":%d,\"n\":\"%s\",\"msg\":\"%s\"} \n",
                 id, action, msg);
    } else {
        snprintf(json, sizeof(json), 
                 "{\"t\":\"notify\",\"id\":%d,\"n\":\"%s\"} \n",
                 id, action);
    }
    gb_tx_send(json);
}

// Send info popup to phone
// Format: {"t":"info","msg":"Hello World"}
void gb_tx_info(const char* msg) {
    JsonDocument doc;
    doc["t"] = "info";
    doc["msg"] = msg;
    
    String json;
    serializeJson(doc, json);
    json += " \n";  // Space before \n - workaround for Gadgetbridge bug
    gb_tx_send(json.c_str());
}

// Send warning popup to phone
// Format: {"t":"warn","msg":"Warning message"}
void gb_tx_warn(const char* msg) {
    JsonDocument doc;
    doc["t"] = "warn";
    doc["msg"] = msg;
    
    String json;
    serializeJson(doc, json);
    json += " \n";  // Space before \n - workaround for Gadgetbridge bug
    gb_tx_send(json.c_str());
}

// Send error popup to phone
// Format: {"t":"error","msg":"Error message"}
void gb_tx_error(const char* msg) {
    JsonDocument doc;
    doc["t"] = "error";
    doc["msg"] = msg;
    
    String json;
    serializeJson(doc, json);
    json += " \n";  // Space before \n - workaround for Gadgetbridge bug
    gb_tx_send(json.c_str());
}

// Send GPS power status
// Format: {"t":"gps_power","status":false}
void gb_tx_gps_power(bool active) {
    // Use static string for shortest possible message
    const char* json = active ? 
        "{\"t\":\"gps_power\",\"status\":true} \n" :
        "{\"t\":\"gps_power\",\"status\":false} \n";
    gb_tx_send(json);
}

void gb_tx_alarm() {
    // Convert alarm time to 24-hour format for Gadgetbridge
    uint8_t alarm_hour_24 = alarm_h;
    if (alarm_h == 12) {
        alarm_hour_24 = alarm_is_pm ? 12 : 0;
    } else {
        alarm_hour_24 = alarm_is_pm ? (alarm_h + 12) : alarm_h;
    }
    
    char json[128];
    snprintf(json, sizeof(json), 
             "{\"t\":\"alarm\",\"d\":[{\"h\":%d,\"m\":%d,\"rep\":127,\"on\":%s}]} \n",
             alarm_hour_24, alarm_m, alarm_enabled ? "true" : "false");
    gb_tx_send(json);
}

// Legacy function names for compatibility (call new functions)
void send_gb_status() { gb_tx_status(); }
void send_gb_activity() { gb_tx_activity(false); }
void send_gb_music(const char* action) { gb_tx_music(action); }
void send_gb_find_phone(bool start) { gb_tx_find_phone(start); }
void send_gb_info(const char* msg) { gb_tx_info(msg); }
void send_gb_version() { gb_tx_version(); }
void send_gb_alarm() { gb_tx_alarm(); }
void send_gb_actfetch_complete() { gb_tx_actfetch_state("end"); }
void send_gb_gps_status(bool active) { gb_tx_gps_power(active); }

// ----------------------------------------------------------------------------
// RX Functions (Phone → Watch) - Bangle.js JSON Protocol
// Messages arrive wrapped as \x10GB({json})\n or GB({json})\n
// ----------------------------------------------------------------------------

// Parse incoming GB({json}) messages from Gadgetbridge
void gb_rx_parse(const char* json) {
    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, json);
    
    if (error) {
        Serial.printf("[GB RX] JSON parse error: %s\n", error.c_str());
        return;
    }
    
    const char* type = doc["t"];
    if (!type) {
        Serial.println("[GB RX] Missing message type");
        return;
    }
    
    Serial.printf("[GB RX] Type: %s\n", type);
    
    // =========================================================================
    // NOTIFICATIONS
    // =========================================================================
    
    // --- New Notification ---
    // {"t":"notify","id":123,"src":"App","title":"Title","body":"Body","sender":"Name"}
    if (strcmp(type, "notify") == 0) {
        int id = doc["id"] | 0;
        const char* src = doc["src"] | "";
        const char* title = doc["title"] | "";
        const char* body = doc["body"] | "";
        const char* sender = doc["sender"] | "";
        const char* tel = doc["tel"] | "";
        bool canReply = doc["reply"] | false;
        
        Serial.printf("[GB RX] Notification #%d from %s: %s\n", id, src, title);
        
        // Store notification - shift history if full
        if (notification_count >= MAX_NOTIFICATIONS) {
            for (uint8_t i = 0; i < MAX_NOTIFICATIONS - 1; i++) {
                notification_history[i] = notification_history[i + 1];
            }
            notification_count = MAX_NOTIFICATIONS - 1;
        }
        {
            Notification *notif = &notification_history[notification_count++];
            snprintf(notif->text, sizeof(notif->text), "%s", body);
            snprintf(notif->sender, sizeof(notif->sender), "%s", src);
            notif->timestamp = millis();
            notif->color_r = 0;
            notif->color_g = 150;
            notif->color_b = 255;  // Default blue
            notif->type = NOTIF_GENERIC;
            
            // Set color based on app source
            if (strstr(src, "Teams") || strstr(src, "teams")) {
                notif->color_r = 88;
                notif->color_g = 86;
                notif->color_b = 214;  // Teams purple
            } else if (strstr(src, "Message") || strstr(src, "SMS")) {
                notif->color_r = 0;
                notif->color_g = 200;
                notif->color_b = 0;  // Green
                notif->type = NOTIF_MESSAGE;
            } else if (strstr(src, "Mail") || strstr(src, "Gmail") || strstr(src, "Outlook")) {
                notif->color_r = 255;
                notif->color_g = 150;
                notif->color_b = 0;  // Orange
                notif->type = NOTIF_EMAIL;
            } else if (strstr(src, "Phone") || strstr(src, "Call")) {
                notif->color_r = 50;
                notif->color_g = 205;
                notif->color_b = 50;  // Lime green
                notif->type = NOTIF_CALL;
            }
            
            snprintf(notif_buffer, sizeof(notif_buffer), "%s: %s", src, body);
            update_notification_display();
        }
        
        // Show notification popup (wake_up is called inside show_notification_popup)
        g_notif_current_index = 0;  // Show newest first
        show_notification_popup(NULL);
    }
    // --- Dismiss Notification ---
    // {"t":"notify-","id":123}
    else if (strcmp(type, "notify-") == 0) {
        int id = doc["id"] | 0;
        Serial.printf("[GB RX] Dismiss notification #%d\n", id);
        // TODO: Remove notification from history by id
    }
    // --- Notification Changed ---
    // {"t":"notify~","id":123,"body":"updated text"}
    else if (strcmp(type, "notify~") == 0) {
        int id = doc["id"] | 0;
        Serial.printf("[GB RX] Notification #%d changed\n", id);
        // TODO: Update notification in history
    }
    
    // =========================================================================
    // MUSIC
    // =========================================================================
    
    // --- Music Track Info ---
    // {"t":"musicinfo","artist":"Artist","album":"Album","track":"Track","dur":180,"c":10,"n":3}
    else if (strcmp(type, "musicinfo") == 0) {
        const char* artist = doc["artist"] | "";
        const char* album = doc["album"] | "";
        const char* track = doc["track"] | "";
        int dur = doc["dur"] | 0;
        int trackCount = doc["c"] | 0;
        int trackNum = doc["n"] | 0;
        
        strncpy(music_artist, artist, sizeof(music_artist) - 1);
        strncpy(music_album, album, sizeof(music_album) - 1);
        strncpy(music_track, track, sizeof(music_track) - 1);
        music_duration = dur;
        
        Serial.printf("[GB RX] Music: %s - %s (%d/%d, %ds)\n", 
                      artist, track, trackNum, trackCount, dur);
    }
    // --- Music Playback State ---
    // {"t":"musicstate","state":"play","position":45,"shuffle":1,"repeat":1}
    else if (strcmp(type, "musicstate") == 0) {
        const char* state = doc["state"] | "";
        int position = doc["position"] | 0;
        int shuffle = doc["shuffle"] | 0;
        int repeat = doc["repeat"] | 0;
        
        music_playing = (strcmp(state, "play") == 0);
        
        Serial.printf("[GB RX] Music: %s at %ds (shuffle=%d, repeat=%d)\n", 
                      state, position, shuffle, repeat);
    }
    
    // =========================================================================
    // PHONE CALLS
    // =========================================================================
    
    // --- Call State ---
    // {"t":"call","cmd":"incoming","name":"John","number":"+1234567890"}
    else if (strcmp(type, "call") == 0) {
        const char* cmd = doc["cmd"] | "";
        const char* name = doc["name"] | "";
        const char* number = doc["number"] | "";
        
        Serial.printf("[GB RX] Call %s: %s (%s)\n", cmd, name, number);
        
        // Store call info
        strncpy(gb_call_name, name, sizeof(gb_call_name) - 1);
        strncpy(gb_call_number, number, sizeof(gb_call_number) - 1);
        
        if (strcmp(cmd, "incoming") == 0) {
            gb_call_active = true;
            // Call notifications go through the popup system
            wake_up();
            // TODO: Show call UI with accept/reject buttons
        }
        else if (strcmp(cmd, "start") == 0 || strcmp(cmd, "accept") == 0) {
            gb_call_active = true;
            Serial.println("[GB RX] Call started/accepted");
        }
        else if (strcmp(cmd, "end") == 0 || strcmp(cmd, "reject") == 0) {
            gb_call_active = false;
            gb_call_name[0] = '\0';
            gb_call_number[0] = '\0';
            Serial.println("[GB RX] Call ended");
        }
    }
    
    // =========================================================================
    // ALARMS
    // =========================================================================
    
    // --- Set Alarms ---
    // {"t":"alarm","d":[{"h":7,"m":30,"rep":127,"on":true}]}
    // rep = weekday bitmask (bit 0=Sun, bit 1=Mon, ... bit 6=Sat), 127=every day
    else if (strcmp(type, "alarm") == 0) {
        JsonArray alarms = doc["d"];
        if (alarms && alarms.size() > 0) {
            // We only support one alarm currently
            JsonObject first = alarms[0];
            int h = first["h"] | 0;
            int m = first["m"] | 0;
            int rep = first["rep"] | 0;
            bool on = first["on"] | true;
            
            // Convert 24h to 12h format
            alarm_is_pm = (h >= 12);
            alarm_h = h % 12;
            if (alarm_h == 0) alarm_h = 12;
            alarm_m = m;
            alarm_enabled = on;
            
            queue_settings_save();
            Serial.printf("[GB RX] Alarm: %02d:%02d %s (rep=%d, %s)\n", 
                          alarm_h, alarm_m, alarm_is_pm ? "PM" : "AM",
                          rep, on ? "ON" : "OFF");
        }
    }
    
    // =========================================================================
    // DEVICE FEATURES
    // =========================================================================
    
    // --- Find Device ---
    // {"t":"find","n":true}
    else if (strcmp(type, "find") == 0) {
        bool start = doc["n"] | false;
        Serial.printf("[GB RX] Find device: %s\n", start ? "START" : "STOP");
        
        if (start) {
            wake_up();
            // TODO: Flash screen or pattern, vibrate if motor available
            // For now, just wake the screen
        }
    }
    // --- Vibrate ---
    // {"t":"vibrate","n":200}
    else if (strcmp(type, "vibrate") == 0) {
        int duration = doc["n"] | 200;
        Serial.printf("[GB RX] Vibrate: %dms (no motor)\n", duration);
        // XiaoWatch has no vibration motor - log and ignore
    }
    
    // =========================================================================
    // WEATHER
    // =========================================================================
    
    // --- Weather Update ---
    // {"t":"weather","temp":72,"hi":78,"lo":65,"hum":45,"txt":"Sunny","loc":"City"}
    else if (strcmp(type, "weather") == 0) {
        weather_temp = doc["temp"] | 0;
        weather_hi = doc["hi"] | 0;
        weather_lo = doc["lo"] | 0;
        weather_hum = doc["hum"] | 0;
        const char* txt = doc["txt"] | "";
        const char* loc = doc["loc"] | "";
        int code = doc["code"] | 0;
        int wind = doc["wind"] | 0;
        const char* wdir = doc["wdir"] | "";
        
        strncpy(weather_txt, txt, sizeof(weather_txt) - 1);
        strncpy(weather_loc, loc, sizeof(weather_loc) - 1);
        
        Serial.printf("[GB RX] Weather: %d°F (%d-%d) %s at %s\n", 
                      weather_temp, weather_lo, weather_hi, txt, loc);
    }
    
    // =========================================================================
    // ACTIVITY / FITNESS
    // =========================================================================
    
    // --- Enable Realtime Activity ---
    // {"t":"act","hrm":true,"stp":true,"int":10}
    else if (strcmp(type, "act") == 0) {
        // Check if this is a realtime enable request or data request
        if (!doc["hrm"].isNull() || !doc["stp"].isNull() || !doc["int"].isNull()) {
            gb_realtime_hrm = doc["hrm"] | false;
            gb_realtime_steps = doc["stp"] | false;
            gb_realtime_interval = doc["int"] | 0;
            
            Serial.printf("[GB RX] Realtime: hrm=%d, stp=%d, int=%ds\n",
                          gb_realtime_hrm, gb_realtime_steps, gb_realtime_interval);
        } else {
            // Simple activity request - send current data
            gb_tx_activity(false);
        }
    }
    // --- Activity Fetch (historical sync) ---
    // {"t":"actfetch","ts":1704412800000}
    else if (strcmp(type, "actfetch") == 0) {
        unsigned long ts = doc["ts"] | 0;
        Serial.printf("[GB RX] Activity fetch from ts=%lu\n", ts);
        
        // Send start notification - gb_tx_send has 150ms delay built in
        gb_tx_actfetch_state("start");
        
        // Send current activity (we don't store historical data yet)
        gb_tx_activity(false);
        
        // Send end notification
        gb_tx_actfetch_state("end");
    }
    
    // =========================================================================
    // CALENDAR
    // =========================================================================
    
    // --- Add Calendar Event ---
    // {"t":"calendar","id":1,"timestamp":1704412800,"durationInSeconds":3600,
    //  "title":"Meeting","description":"...","location":"Room 1","allDay":false}
    else if (strcmp(type, "calendar") == 0) {
        int id = doc["id"] | 0;
        unsigned long timestamp = doc["timestamp"] | 0;
        unsigned long duration = doc["durationInSeconds"] | 0;
        const char* title = doc["title"] | "";
        const char* location = doc["location"] | "";
        bool allDay = doc["allDay"] | false;
        
        Serial.printf("[GB RX] Calendar: %s at %lu (%lus)\n", title, timestamp, duration);
        
        // Store if we have room
        if (gb_calendar_count < GB_MAX_CALENDAR_EVENTS) {
            GBCalendarEvent* evt = &gb_calendar[gb_calendar_count++];
            evt->id = id;
            evt->timestamp = timestamp;
            evt->duration = duration;
            strncpy(evt->title, title, sizeof(evt->title) - 1);
            strncpy(evt->location, location, sizeof(evt->location) - 1);
            evt->allDay = allDay;
            evt->active = true;
        }
    }
    // --- Remove Calendar Event ---
    // {"t":"calendar-","id":1}
    else if (strcmp(type, "calendar-") == 0) {
        int id = doc["id"] | 0;
        Serial.printf("[GB RX] Calendar remove: #%d\n", id);
        
        // Mark as inactive
        for (int i = 0; i < gb_calendar_count; i++) {
            if (gb_calendar[i].id == id) {
                gb_calendar[i].active = false;
                break;
            }
        }
    }
    // --- Force Calendar Sync ---
    // {"t":"force_calendar_sync_start"}
    else if (strcmp(type, "force_calendar_sync_start") == 0) {
        Serial.println("[GB RX] Calendar sync requested");
        // We don't have stored calendar IDs to send back
        // Gadgetbridge will send all events
    }
    
    // --- Set Time ---
    // {"t":"setTime","ts":unix_timestamp}
    else if (strcmp(type, "setTime") == 0) {
        long ts = doc["ts"] | 0;
        if (ts > 0) {
            // Convert Unix timestamp to date/time
            struct tm *timeinfo;
            time_t rawtime = ts;
            timeinfo = gmtime(&rawtime);
            
            uint16_t year = timeinfo->tm_year + 1900;
            uint8_t month = timeinfo->tm_mon + 1;
            uint8_t day = timeinfo->tm_mday;
            uint8_t hour = timeinfo->tm_hour;
            uint8_t minute = timeinfo->tm_min;
            uint8_t second = timeinfo->tm_sec;
            
            rtc.setDateTime(year, month, day, hour, minute, second);
            Serial.printf("[GB RX] Time set to %04d-%02d-%02d %02d:%02d:%02d\n", year, month, day, hour, minute, second);
        }
    }
    
    // =========================================================================
    // GPS & NAVIGATION
    // =========================================================================
    
    // --- GPS Status Query ---
    // {"t":"is_gps_active"}
    else if (strcmp(type, "is_gps_active") == 0) {
        Serial.println("[GB RX] GPS status query");
        gb_tx_gps_power(false);  // XiaoWatch has no GPS
    }
    // --- GPS Data ---
    // {"t":"gps","lat":51.5,"lon":-0.1,"alt":42,"speed":0,"course":123,"time":...}
    else if (strcmp(type, "gps") == 0) {
        // We don't have GPS hardware, but log if received
        float lat = doc["lat"] | 0.0f;
        float lon = doc["lon"] | 0.0f;
        Serial.printf("[GB RX] GPS: %.4f, %.4f (ignored - no GPS HW)\n", lat, lon);
    }
    // --- Navigation ---
    // {"t":"nav","instr":"Turn left","distance":"100m","action":"left","eta":"12:30"}
    // or {"t":"nav"} to stop navigation
    else if (strcmp(type, "nav") == 0) {
        if (!doc["instr"].isNull()) {
            const char* instr = doc["instr"] | "";
            const char* distance = doc["distance"] | "";
            const char* action = doc["action"] | "";
            const char* eta = doc["eta"] | "";
            
            gb_nav_active = true;
            strncpy(gb_nav_instruction, instr, sizeof(gb_nav_instruction) - 1);
            strncpy(gb_nav_distance, distance, sizeof(gb_nav_distance) - 1);
            strncpy(gb_nav_eta, eta, sizeof(gb_nav_eta) - 1);
            
            Serial.printf("[GB RX] Nav: %s in %s (ETA %s)\n", instr, distance, eta);
            wake_up();
        } else {
            // Empty nav message = stop navigation
            gb_nav_active = false;
            gb_nav_instruction[0] = '\0';
            gb_nav_distance[0] = '\0';
            gb_nav_eta[0] = '\0';
            Serial.println("[GB RX] Navigation stopped");
        }
    }
    
    // =========================================================================
    // UNKNOWN
    // =========================================================================
    else {
        Serial.printf("[GB RX] Unknown message type: %s\n", type);
    }
}

// Legacy function name for compatibility
void parse_gb_json(const char* json) { gb_rx_parse(json); }

static void notif_detail_close_cb(lv_event_t * e) {
    if (g_notif_detail) {
        XW_OBJ_DEL_ASYNC(g_notif_detail);
        g_notif_detail = NULL;
    }
    g_notif_current_index = 0;
}

static void notif_scroller_cb(lv_event_t * e) {
    lv_obj_t *scroller = lv_event_get_target(e);
    lv_coord_t scroll_x = lv_obj_get_scroll_x(scroller);
    
    // Update current index based on scroll position (round to nearest page)
    int idx = (scroll_x + NOTIF_PAGE_WIDTH / 2) / NOTIF_PAGE_WIDTH;  // round to nearest page
    if (idx < 0) idx = 0;
    if (notification_count > 0 && idx >= (int)notification_count) idx = notification_count - 1;
    if (notification_count == 0) idx = 0;
    g_notif_current_index = (uint8_t)idx;
}

// Show full message detail modal with side scroller
static void show_notification_detail() {
    if (g_notif_detail) {
        XW_OBJ_DEL(g_notif_detail);  // Synchronous — safe since we're called from popup callback, not detail callback
        g_notif_detail = NULL;
    }
    
    if (notification_count == 0) return;
    
    // Suppress all redraws during construction to prevent flicker
    xw_disp_t *disp = XW_DISPLAY_DEFAULT();
    XW_DISP_ENABLE_INVALIDATION(disp, false);
    
    g_notif_detail = lv_obj_create(XW_SCREEN_ACTIVE());
    lv_obj_set_size(g_notif_detail, 230, 200);
    lv_obj_set_style_bg_color(g_notif_detail, lv_color_black(), 0);
    lv_obj_set_style_border_width(g_notif_detail, 1, 0);
    lv_obj_set_style_border_color(g_notif_detail, lv_color_white(), 0);
    lv_obj_set_style_radius(g_notif_detail, 10, 0);
    lv_obj_center(g_notif_detail);
    
    // Create horizontal scrollable container for all notifications
    lv_obj_t *scroller = lv_obj_create(g_notif_detail);
    lv_obj_set_size(scroller, NOTIF_PAGE_WIDTH, 150);
    lv_obj_align(scroller, LV_ALIGN_TOP_MID, 0, 5);
    lv_obj_set_style_bg_color(scroller, lv_color_black(), 0);
    lv_obj_set_style_border_width(scroller, 0, 0);
    lv_obj_set_style_radius(scroller, 0, 0);
    lv_obj_set_style_pad_all(scroller, 0, 0);
    lv_obj_set_scroll_dir(scroller, LV_DIR_HOR);
    lv_obj_set_scroll_snap_x(scroller, LV_SCROLL_SNAP_START);
    lv_obj_add_event_cb(scroller, notif_scroller_cb, LV_EVENT_SCROLL_END, NULL);
    lv_obj_clear_flag(scroller, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_set_style_pad_column(scroller, 0, 0);  // No gap between children
    lv_obj_set_style_pad_row(scroller, 0, 0);
    
    // Enable gestures for closing — do NOT bubble to tileview underneath
    lv_obj_clear_flag(g_notif_detail, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_clear_flag(g_notif_detail, LV_OBJ_FLAG_SCROLLABLE);  // Not a scrollable container
    lv_obj_add_event_cb(g_notif_detail, notif_detail_gesture_cb, LV_EVENT_GESTURE, NULL);
    
    // Scroller must bubble gestures so swipe-up reaches g_notif_detail for closing
    lv_obj_add_flag(scroller, LV_OBJ_FLAG_GESTURE_BUBBLE);
    
    // Create a page for each notification
    for (int i = 0; i < notification_count; i++) {
        Notification *notif = &notification_history[notification_count - 1 - i];
        
        // Create notification page - no parent scrolling, positioned absolutely
        lv_obj_t *page = lv_obj_create(scroller);
        lv_obj_set_size(page, NOTIF_PAGE_WIDTH, 150);
        lv_obj_set_style_bg_color(page, lv_color_black(), 0);
        lv_obj_set_style_border_width(page, 0, 0);
        lv_obj_set_style_radius(page, 0, 0);
        lv_obj_set_style_pad_all(page, 0, 0);
        lv_obj_set_pos(page, i * NOTIF_PAGE_WIDTH, 0);  // Absolute position side by side
        lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);  // Prevent individual page scroll
        lv_obj_add_flag(page, LV_OBJ_FLAG_GESTURE_BUBBLE);  // Pass gestures up to scroller→detail
        
        // Sender/App name
        lv_obj_t *lbl_sender = lv_label_create(page);
        lv_label_set_text_fmt(lbl_sender, "[%d] %s", notif->type, notif->sender);
        lv_obj_set_style_text_font(lbl_sender, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(lbl_sender, lv_color_make(notif->color_r, notif->color_g, notif->color_b), 0);
        lv_obj_align(lbl_sender, LV_ALIGN_TOP_LEFT, 5, 5);
        
        // Navigation indicator
        lv_obj_t *lbl_nav = lv_label_create(page);
        char nav_text[32];
        snprintf(nav_text, sizeof(nav_text), "%d/%u", i + 1, notification_count);
        lv_label_set_text(lbl_nav, nav_text);
        lv_obj_set_style_text_font(lbl_nav, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(lbl_nav, lv_color_hex(0x666666), 0);
        lv_obj_align(lbl_nav, LV_ALIGN_TOP_RIGHT, -5, 5);
        
        // Full message text
        lv_obj_t *lbl_text = lv_label_create(page);
        lv_label_set_text(lbl_text, notif->text);
        lv_obj_set_style_text_font(lbl_text, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(lbl_text, lv_color_white(), 0);
        lv_obj_set_width(lbl_text, 210);
        lv_label_set_long_mode(lbl_text, LV_LABEL_LONG_WRAP);
        lv_obj_align(lbl_text, LV_ALIGN_TOP_MID, 0, 25);
    }
    
    // Gesture hints
    lv_obj_t *lbl_hint = lv_label_create(g_notif_detail);
    lv_label_set_text(lbl_hint, "← → scroll • ↑ close");
    lv_obj_set_style_text_font(lbl_hint, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_hint, lv_color_hex(0x444444), 0);
    lv_obj_align(lbl_hint, LV_ALIGN_BOTTOM_LEFT, 5, -5);
    
    // Close button
    lv_obj_t *btn_close = lv_btn_create(g_notif_detail);
    lv_obj_set_size(btn_close, 80, 35);
    lv_obj_align(btn_close, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_bg_color(btn_close, lv_color_make(255, 100, 100), 0); // Red close button
    lv_obj_set_style_radius(btn_close, 5, 0);
    lv_obj_add_event_cb(btn_close, notif_detail_close_cb, LV_EVENT_CLICKED, NULL);
    
    lv_obj_t *lbl_btn = lv_label_create(btn_close);
    lv_label_set_text(lbl_btn, "Close");
    lv_obj_set_style_text_font(lbl_btn, &lv_font_montserrat_12, 0);
    lv_obj_center(lbl_btn);
    
    // Scroll to current notification
    lv_obj_scroll_to_x(scroller, g_notif_current_index * NOTIF_PAGE_WIDTH, LV_ANIM_OFF);

    // Re-enable invalidation and do a single redraw of the finished detail view
    XW_DISP_ENABLE_INVALIDATION(disp, true);
    lv_obj_invalidate(g_notif_detail);
}

static void notif_popup_gesture_cb(lv_event_t * e) {
    lv_event_code_t code = lv_event_get_code(e);
    lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_get_act());
    
    if (code == LV_EVENT_GESTURE) {
        if (dir == LV_DIR_LEFT && notification_count > 0 && g_notif_current_index < notification_count - 1) {
            // Navigate to older notification — update in place, no flicker
            g_notif_current_index++;
            show_notification_popup(NULL);
        } 
        else if (dir == LV_DIR_RIGHT && g_notif_current_index > 0) {
            // Navigate to newer notification — update in place, no flicker
            g_notif_current_index--;
            show_notification_popup(NULL);
        }
        else if (dir == LV_DIR_TOP) {
            // Swipe up to dismiss
            dismiss_notif_popup();
        }
        else if (dir == LV_DIR_BOTTOM) {
            // Pull down to open notification center with full message
            dismiss_notif_popup();
            show_notification_detail();
        }
    }
    else if (code == LV_EVENT_CLICKED) {
        // Tap to dismiss
        dismiss_notif_popup();
    }
}

static void notif_popup_close_cb(lv_event_t * e) {
    dismiss_notif_popup();
}

static void notif_detail_gesture_cb(lv_event_t * e) {
    lv_event_code_t code = lv_event_get_code(e);
    lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_get_act());

    if (code == LV_EVENT_GESTURE) {
        if (dir == LV_DIR_TOP) {
            // Swipe up to close
            if (g_notif_detail) {
                XW_OBJ_DEL_ASYNC(g_notif_detail);
                g_notif_detail = NULL;
            }
            g_notif_current_index = 0;
        }
        // Left/right scrolling is now handled by the LVGL scroller automatically
        // We just need to update g_notif_current_index when scrolling stops
    }
}

// Show notification popup overlay on top of current tile
void show_notification_popup(const char *text) {
    wake_up();  // Wake from sleep if needed
    
    // Get current notification to display (newest first)
    if (g_notif_current_index >= notification_count) return;
    Notification *notif = &notification_history[notification_count - 1 - g_notif_current_index];
    
    if (g_notif_popup && g_popup_lbl_title && g_popup_lbl_text && g_popup_lbl_nav) {
        // Popup already exists — update content in place (zero flicker)
        lv_obj_set_style_border_color(g_notif_popup, lv_color_make(notif->color_r, notif->color_g, notif->color_b), 0);
        lv_obj_set_style_text_color(g_popup_lbl_title, lv_color_make(notif->color_r, notif->color_g, notif->color_b), 0);
        lv_label_set_text(g_popup_lbl_text, notif->text);
        char nav_text[32];
        snprintf(nav_text, sizeof(nav_text), "%u/%u", g_notif_current_index + 1, notification_count);
        lv_label_set_text(g_popup_lbl_nav, nav_text);
        // Reset auto-dismiss timer
        if (g_notif_popup_timer) lv_timer_del(g_notif_popup_timer);
        g_notif_popup_timer = lv_timer_create(notif_popup_timer_cb, 10000, NULL);
        lv_timer_set_repeat_count(g_notif_popup_timer, 1);
        return;
    }
    
    // First-time creation — suppress redraws until fully built
    xw_disp_t *disp = XW_DISPLAY_DEFAULT();
    XW_DISP_ENABLE_INVALIDATION(disp, false);
    
    g_notif_popup = lv_obj_create(XW_LAYER_TOP());
    lv_obj_set_size(g_notif_popup, 220, 120);
    lv_obj_set_style_bg_color(g_notif_popup, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(g_notif_popup, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_notif_popup, 2, 0);
    lv_obj_set_style_border_color(g_notif_popup, lv_color_make(notif->color_r, notif->color_g, notif->color_b), 0);
    lv_obj_set_style_radius(g_notif_popup, 10, 0);
    lv_obj_center(g_notif_popup);
    lv_obj_clear_flag(g_notif_popup, LV_OBJ_FLAG_SCROLLABLE);
    
    // Enable gestures (swipe to dismiss) — do NOT bubble, so gestures stay on popup
    lv_obj_clear_flag(g_notif_popup, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_flag(g_notif_popup, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_notif_popup, notif_popup_gesture_cb, LV_EVENT_GESTURE, NULL);
    lv_obj_add_event_cb(g_notif_popup, notif_popup_gesture_cb, LV_EVENT_CLICKED, NULL);
    
    // Title
    g_popup_lbl_title = lv_label_create(g_notif_popup);
    lv_label_set_text(g_popup_lbl_title, "Notification");
    lv_obj_set_style_text_font(g_popup_lbl_title, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(g_popup_lbl_title, lv_color_make(notif->color_r, notif->color_g, notif->color_b), 0);
    lv_obj_align(g_popup_lbl_title, LV_ALIGN_TOP_MID, 0, 5);
    
    // Message text (preview)
    g_popup_lbl_text = lv_label_create(g_notif_popup);
    lv_label_set_text(g_popup_lbl_text, notif->text);
    lv_obj_set_style_text_font(g_popup_lbl_text, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_popup_lbl_text, lv_color_white(), 0);
    lv_obj_set_width(g_popup_lbl_text, 200);
    lv_label_set_long_mode(g_popup_lbl_text, LV_LABEL_LONG_WRAP);
    lv_obj_align(g_popup_lbl_text, LV_ALIGN_CENTER, 0, -10);
    
    // Navigation hint
    g_popup_lbl_nav = lv_label_create(g_notif_popup);
    char nav_text[32];
    snprintf(nav_text, sizeof(nav_text), "%u/%u", g_notif_current_index + 1, notification_count);
    lv_label_set_text(g_popup_lbl_nav, nav_text);
    lv_obj_set_style_text_font(g_popup_lbl_nav, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_popup_lbl_nav, lv_color_hex(0x666666), 0);
    lv_obj_align(g_popup_lbl_nav, LV_ALIGN_BOTTOM_RIGHT, -5, -5);
    
    // Gesture hints (static, no need to store reference)
    lv_obj_t *lbl_hint = lv_label_create(g_notif_popup);
    lv_label_set_text(lbl_hint, "↓ full • ↑ dismiss • tap dismiss");
    lv_obj_set_style_text_font(lbl_hint, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_hint, lv_color_hex(0x444444), 0);
    lv_obj_align(lbl_hint, LV_ALIGN_BOTTOM_LEFT, 5, -5);

    // Construction complete — single redraw of finished popup
    XW_DISP_ENABLE_INVALIDATION(disp, true);
    lv_obj_invalidate(g_notif_popup);

    // Auto-dismiss after 10 seconds
    if (g_notif_popup_timer) lv_timer_del(g_notif_popup_timer);
    g_notif_popup_timer = lv_timer_create(notif_popup_timer_cb, 10000, NULL);
    lv_timer_set_repeat_count(g_notif_popup_timer, 1);
}

// Add notification to history log
void add_notification(const char *text) {
    if (!text || strlen(text) == 0) return;
    
    // Shift history if full
    if (notification_count >= MAX_NOTIFICATIONS) {
        for (uint8_t i = 0; i < MAX_NOTIFICATIONS - 1; i++) {
            notification_history[i] = notification_history[i + 1];
        }
        notification_count = MAX_NOTIFICATIONS - 1;
    }
    
    // Add new notification
    strncpy(notification_history[notification_count].text, text, sizeof(notification_history[notification_count].text) - 1);
    notification_history[notification_count].text[sizeof(notification_history[notification_count].text) - 1] = '\0';
    notification_history[notification_count].timestamp = millis();
    notification_count++;
    
    Serial.print("[NOTIF] Added: ");
    Serial.println(text);
}

// Update notification center display on top tile
void update_notification_display() {
    if (!g_notif_tile_scroller) return;
    
    // Remove all existing pages (children of the scroller)
    lv_obj_clean(g_notif_tile_scroller);
    g_notif_empty_label = NULL;
    
    if (notification_count == 0) {
        // Show empty placeholder
        g_notif_empty_label = lv_label_create(g_notif_tile_scroller);
        lv_label_set_text(g_notif_empty_label, "No Notifications");
        lv_obj_set_style_text_font(g_notif_empty_label, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(g_notif_empty_label, lv_color_white(), 0);
        lv_obj_set_style_text_align(g_notif_empty_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_width(g_notif_empty_label, 240);
        lv_obj_center(g_notif_empty_label);
        return;
    }
    
    // Create one page per notification (newest first)
    for (int i = 0; i < notification_count; i++) {
        Notification *notif = &notification_history[notification_count - 1 - i];
        
        lv_obj_t *page = lv_obj_create(g_notif_tile_scroller);
        lv_obj_set_size(page, 240, 200);
        lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(page, 0, 0);
        lv_obj_set_style_pad_all(page, 0, 0);
        lv_obj_set_pos(page, i * 240, 0);
        lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
        
        // Sender
        lv_obj_t *lbl_sender = lv_label_create(page);
        lv_label_set_text(lbl_sender, notif->sender[0] ? notif->sender : "Notification");
        lv_obj_set_style_text_font(lbl_sender, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(lbl_sender, lv_color_make(notif->color_r, notif->color_g, notif->color_b), 0);
        lv_obj_align(lbl_sender, LV_ALIGN_TOP_MID, 0, 10);
        
        // Page indicator
        lv_obj_t *lbl_nav = lv_label_create(page);
        char nav_text[16];
        snprintf(nav_text, sizeof(nav_text), "%d/%u", i + 1, notification_count);
        lv_label_set_text(lbl_nav, nav_text);
        lv_obj_set_style_text_font(lbl_nav, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(lbl_nav, lv_color_hex(0x666666), 0);
        lv_obj_align(lbl_nav, LV_ALIGN_TOP_RIGHT, -10, 10);
        
        // Message body
        lv_obj_t *lbl_text = lv_label_create(page);
        lv_label_set_text(lbl_text, notif->text);
        lv_obj_set_style_text_font(lbl_text, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(lbl_text, lv_color_white(), 0);
        lv_obj_set_width(lbl_text, 220);
        lv_label_set_long_mode(lbl_text, LV_LABEL_LONG_WRAP);
        lv_obj_align(lbl_text, LV_ALIGN_TOP_MID, 0, 40);
    }
    
    // Scroll to first (newest) notification
    lv_obj_scroll_to_x(g_notif_tile_scroller, 0, LV_ANIM_OFF);
}

// Process incoming BLE notification with RGB color (format: [R][G][B][text...])
void receive_notification(const uint8_t *data, size_t len) {
    if (!data || len < 4) return;  // Need at least 3 bytes RGB + 1 byte text
    
    uint8_t r = data[0];
    uint8_t g = data[1];
    uint8_t b = data[2];
    
    // Extract text (skip first 3 RGB bytes)
    char text_buffer[256];
    size_t text_len = (len - 3 < sizeof(text_buffer) - 1) ? (len - 3) : (sizeof(text_buffer) - 1);
    memcpy(text_buffer, &data[3], text_len);
    text_buffer[text_len] = '\0';
    
    // Sanitize text
    sanitize_notification(text_buffer, sizeof(text_buffer));
    
    if (strlen(text_buffer) == 0) return;
    
    // Add to history with color
    if (notification_count >= MAX_NOTIFICATIONS) {
        for (uint8_t i = 0; i < MAX_NOTIFICATIONS - 1; i++) {
            notification_history[i] = notification_history[i + 1];
        }
        notification_count = MAX_NOTIFICATIONS - 1;
    }
    
    // Add new notification with color
    strncpy(notification_history[notification_count].text, text_buffer, sizeof(notification_history[notification_count].text) - 1);
    notification_history[notification_count].text[sizeof(notification_history[notification_count].text) - 1] = '\0';
    notification_history[notification_count].timestamp = millis();
    notification_history[notification_count].color_r = r;
    notification_history[notification_count].color_g = g;
    notification_history[notification_count].color_b = b;
    notification_count++;
    
    Serial.print("[NOTIF] Added (RGB ");
    Serial.print(r); Serial.print(",");
    Serial.print(g); Serial.print(",");
    Serial.print(b); Serial.print("): ");
    Serial.println(text_buffer);
    
    // Update display
    update_notification_display();
    g_notif_current_index = 0;  // Show newest first
    show_notification_popup(NULL);
}

// ========== CALENDAR MODAL ==========
static lv_obj_t * g_calendar_modal = NULL;
static uint8_t g_modal_day = 0;
static uint8_t g_modal_month = 0;
static uint16_t g_modal_year = 0;

static void calendar_close_cb(lv_event_t * e) {
    if (g_calendar_modal) {
        XW_OBJ_DEL_ASYNC(g_calendar_modal);
        g_calendar_modal = NULL;
    }
    
    // Save today's step count to history when closing calendar
    if (step_count > 0) {
        // Get today's date from RTC
        uint16_t year = 2025;
        uint8_t month = 12, day = 1, hour, minute, second;
        rtc.getDateTime(&year, &month, &day, &hour, &minute, &second);
        
        // Calculate date pseudo-epoch
        uint16_t today_date = (year - 2000) * 365 + month * 30 + day;
        
        // Check if we already have an entry for today
        bool found = false;
        for (uint8_t i = 0; i < daily_history_count; i++) {
            if (daily_history[i].date == today_date) {
                daily_history[i].steps = step_count;  // Update existing entry
                found = true;
                Serial.print("[Calendar] Updated today's steps: ");
                Serial.println(step_count);
                break;
            }
        }
        
        // If not found and we have space, add new entry
        if (!found && daily_history_count < MAX_DAILY_HISTORY) {
            daily_history[daily_history_count].date = today_date;
            daily_history[daily_history_count].steps = step_count;
            daily_history_count++;
            Serial.print("[Calendar] Logged new day's steps: ");
            Serial.println(step_count);
        }
        
        // Save to persistent storage
        queue_steps_save();
    }
}

// Find step count for a given day
uint16_t get_steps_for_day(uint16_t check_year, uint8_t check_month, uint8_t check_day) {
    // Simple date-to-epoch: just use (year*365 + month*30 + day) as a pseudo-epoch
    uint16_t target_date = (check_year - 2000) * 365 + check_month * 30 + check_day;
    
    for (uint8_t i = 0; i < daily_history_count; i++) {
        if (daily_history[i].date == target_date) {
            return daily_history[i].steps;
        }
    }
    return 0;
}

static void calendar_day_cb(lv_event_t * e) {
    lv_obj_t * btn = lv_event_get_target(e);
    uint32_t day = (uint32_t)lv_event_get_user_data(e);
    
    // Get steps for this day
    uint16_t steps = get_steps_for_day(g_modal_year, g_modal_month, (uint8_t)day);
    
    // Show modal with day details
    if (!g_calendar_modal) {
        g_calendar_modal = lv_obj_create(XW_SCREEN_ACTIVE());
        lv_obj_set_size(g_calendar_modal, 200, 180);
        lv_obj_set_style_bg_color(g_calendar_modal, lv_color_black(), 0);
        lv_obj_set_style_border_width(g_calendar_modal, 2, 0);
        lv_obj_set_style_border_color(g_calendar_modal, lv_color_white(), 0);
        lv_obj_center(g_calendar_modal);
        
        // Date display
        lv_obj_t *lbl_date = lv_label_create(g_calendar_modal);
        char date_str[32];
        snprintf(date_str, sizeof(date_str), "%s, %u/%u/%u", 
                 month_names[g_modal_month-1], g_modal_month, (uint8_t)day, g_modal_year);
        lv_label_set_text(lbl_date, date_str);
        lv_obj_set_style_text_font(lbl_date, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(lbl_date, lv_color_white(), 0);
        lv_obj_align(lbl_date, LV_ALIGN_TOP_MID, 0, 10);
        
        // Step count display
        lv_obj_t *lbl_steps = lv_label_create(g_calendar_modal);
        char steps_str[32];
        if (steps > 0) {
            snprintf(steps_str, sizeof(steps_str), "Steps: %u", steps);
            lv_obj_set_style_text_color(lbl_steps, lv_color_hex(0x00FF00), 0);
        } else {
            snprintf(steps_str, sizeof(steps_str), "No step data");
            lv_obj_set_style_text_color(lbl_steps, lv_color_hex(0x666666), 0);
        }
        lv_label_set_text(lbl_steps, steps_str);
        lv_obj_set_style_text_font(lbl_steps, &lv_font_montserrat_18, 0);
        lv_obj_align(lbl_steps, LV_ALIGN_CENTER, 0, -30);
        
        // Placeholder event info
        lv_obj_t *lbl_info = lv_label_create(g_calendar_modal);
        lv_label_set_text(lbl_info, "(Events coming)");
        lv_obj_set_style_text_font(lbl_info, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(lbl_info, lv_color_hex(0xAAAAAA), 0);
        lv_obj_align(lbl_info, LV_ALIGN_CENTER, 0, 10);
        
        // Close button
        lv_obj_t *btn_close = lv_btn_create(g_calendar_modal);
        lv_obj_set_size(btn_close, 80, 35);
        lv_obj_align(btn_close, LV_ALIGN_BOTTOM_MID, 0, -8);
        lv_obj_set_style_bg_color(btn_close, lv_color_hex(0xFF0000), 0);
        lv_obj_set_style_radius(btn_close, 6, 0);
        lv_obj_add_event_cb(btn_close, calendar_close_cb, LV_EVENT_CLICKED, NULL);
        
        lv_obj_t *lbl_close = lv_label_create(btn_close);
        lv_label_set_text(lbl_close, "Close");
        lv_obj_set_style_text_font(lbl_close, &lv_font_montserrat_14, 0);
        lv_obj_center(lbl_close);
    }
}

// Build calendar grid with actual RTC date
void build_calendar(lv_obj_t * parent) {
    // Get current date from RTC
    uint16_t year = 2025;
    uint8_t month = 12, day = 1, hour, minute, second;
    rtc.getDateTime(&year, &month, &day, &hour, &minute, &second);
    
    // Store for modal to use
    g_modal_year = year;
    g_modal_month = month;
    
    // Title with month/year
    lv_obj_t *lbl_title = lv_label_create(parent);
    char title_str[32];
    snprintf(title_str, sizeof(title_str), "%s %u", month_names[month-1], year);
    lv_label_set_text(lbl_title, title_str);
    lv_obj_set_style_text_font(lbl_title, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(lbl_title, lv_color_white(), 0);
    lv_obj_align(lbl_title, LV_ALIGN_TOP_MID, 0, 10);
    
    // Day labels (SUN-SAT)
    const char *day_names_short[] = {"S", "M", "T", "W", "T", "F", "S"};
    for (int i = 0; i < 7; i++) {
        lv_obj_t *lbl_day = lv_label_create(parent);
        lv_label_set_text(lbl_day, day_names_short[i]);
        lv_obj_set_style_text_font(lbl_day, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(lbl_day, lv_color_hex(0x888888), 0);
        lv_obj_align(lbl_day, LV_ALIGN_TOP_LEFT, 10 + (i * 32), 35);
    }
    
    // Days in each month
    int days_in_month[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month > 0 && month <= 12) {
        int max_days = days_in_month[month-1];
        
        // Leap year check
        if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0))) {
            max_days = 29;
        }
        
        // Get day of week for first day of month
        int first_dow = getDayOfWeek(year, month, 1);
        int col = first_dow;
        int row = 0;
        
        for (int day_num = 1; day_num <= max_days; day_num++) {
            if (col >= 7) {
                col = 0;
                row++;
            }
            
            // Check if this day has step data
            uint16_t steps = get_steps_for_day(year, month, day_num);
            
            lv_obj_t *btn_day = lv_btn_create(parent);
            lv_obj_set_size(btn_day, 28, 28);
            lv_obj_set_style_radius(btn_day, 4, 0);
            
            // Highlight current day in green, or days with step data
            if (day_num == day) {
                // Current day - always green
                lv_obj_set_style_bg_color(btn_day, lv_color_hex(0x004400), 0);
                lv_obj_set_style_border_color(btn_day, lv_color_hex(0x00FF00), 0);
            } else if (steps > 0) {
                // Days with step data - green
                lv_obj_set_style_bg_color(btn_day, lv_color_hex(0x004400), 0);
                lv_obj_set_style_border_color(btn_day, lv_color_hex(0x00FF00), 0);
            } else {
                // Other days - normal
                lv_obj_set_style_bg_color(btn_day, lv_color_hex(0x1a1a1a), 0);
                lv_obj_set_style_border_color(btn_day, lv_color_hex(0x333333), 0);
            }
            lv_obj_set_style_border_width(btn_day, 1, 0);
            lv_obj_align(btn_day, LV_ALIGN_TOP_LEFT, 10 + (col * 32), 52 + (row * 32));
            lv_obj_add_event_cb(btn_day, calendar_day_cb, LV_EVENT_CLICKED, (void*)(uintptr_t)day_num);
            
            lv_obj_t *lbl_num = lv_label_create(btn_day);
            char day_str[4];
            snprintf(day_str, sizeof(day_str), "%d", day_num);
            lv_label_set_text(lbl_num, day_str);
            lv_obj_set_style_text_font(lbl_num, &lv_font_montserrat_12, 0);
            lv_obj_set_style_text_color(lbl_num, lv_color_white(), 0);
            lv_obj_center(lbl_num);
            
            col++;
        }
    }
}

void setup_ui() {
    tv = lv_tileview_create(XW_SCREEN_ACTIVE());
    lv_obj_set_style_bg_color(tv, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_scrollbar_mode(tv, LV_SCROLLBAR_MODE_OFF);
    
    // Completely hide scroll bars
    lv_obj_set_style_bg_opa(tv, LV_OPA_0, LV_PART_SCROLLBAR);
    lv_obj_set_style_border_width(tv, 0, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(tv, 0, LV_PART_SCROLLBAR);
    lv_obj_set_style_height(tv, 0, LV_PART_SCROLLBAR);
    
    // Configure tileview for custom gesture handling
    lv_obj_set_scroll_snap_x(tv, LV_SCROLL_SNAP_CENTER);
    lv_obj_set_scroll_snap_y(tv, LV_SCROLL_SNAP_CENTER);
    
    // Disable automatic scrolling - we handle gestures manually
    lv_obj_set_scroll_dir(tv, LV_DIR_NONE);
    
    Serial.println("Tileview created");

    // Tile Grid - consolidated launcher tiles
    tile_left = lv_tileview_add_tile(tv, 0, 1, LV_DIR_RIGHT);

    tile_top    = lv_tileview_add_tile(tv, 1, 0, LV_DIR_BOTTOM); 
    tile_center = lv_tileview_add_tile(tv, 1, 1, LV_DIR_ALL);
    tile_bottom = lv_tileview_add_tile(tv, 1, 2, LV_DIR_TOP);

    tile_right  = lv_tileview_add_tile(tv, 2, 1, LV_DIR_LEFT);
    
    Serial.println("All tiles created");

    // --- CENTER: Watch Face ---
    Serial.println("Building center face...");
    build_face_pilot(tile_center);
    Serial.println("Center face built");

    // --- LEFT (0,1): Tools Launcher (2x2 grid) ---
    Serial.println("Building tools launcher...");
    build_tools_launcher(tile_left);
    Serial.println("Tools launcher built");
    // --- RIGHT (2,1): Right Launcher ---
    build_tools_launcher_right(tile_right);

    // --- TOP (1,0): Notifications (horizontal paging scroller) ---
    g_notif_tile_scroller = lv_obj_create(tile_top);
    lv_obj_set_size(g_notif_tile_scroller, 240, 200);
    lv_obj_center(g_notif_tile_scroller);
    lv_obj_set_style_bg_opa(g_notif_tile_scroller, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_notif_tile_scroller, 0, 0);
    lv_obj_set_style_pad_all(g_notif_tile_scroller, 0, 0);
    lv_obj_set_scroll_dir(g_notif_tile_scroller, LV_DIR_HOR);
    lv_obj_set_scroll_snap_x(g_notif_tile_scroller, LV_SCROLL_SNAP_START);
    lv_obj_clear_flag(g_notif_tile_scroller, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_set_style_pad_column(g_notif_tile_scroller, 0, 0);
    lv_obj_set_style_pad_row(g_notif_tile_scroller, 0, 0);

    // "No Notifications" placeholder
    g_notif_empty_label = lv_label_create(g_notif_tile_scroller);
    lv_label_set_text(g_notif_empty_label, "No Notifications");
    lv_obj_set_style_text_font(g_notif_empty_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_notif_empty_label, lv_color_white(), 0);
    lv_obj_set_style_text_align(g_notif_empty_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(g_notif_empty_label, 240);
    lv_obj_center(g_notif_empty_label);
    
    // --- BOTTOM (1,2): Calendar ---
    build_calendar(tile_bottom);

    // Start at center
    lv_obj_set_tile(tv, tile_center, LV_ANIM_OFF);
}

// Estimate State of Charge (SOC) from voltage using a non-linear lookup table
int get_soc_from_voltage(float voltage) {
    // LiPo discharge curve (non-linear) using lookup table with interpolation
    // 100% set at 4.15V for practical full-charge indication
    static const float soc_voltage_table[] = { 3.15, 3.50, 3.60, 3.70, 3.75, 3.80, 3.90, 4.00, 4.10, 4.15 };
    static const int soc_percent_table[] =   {    0,    3,    8,   20,   35,   50,   70,   85,   95,  100 };
    static const int table_size = sizeof(soc_voltage_table) / sizeof(soc_voltage_table[0]);
    
    if (voltage >= 4.15f) {
        return 100;
    }
    if (voltage <= 3.15f) {
        return 0;
    }

    // Linear interpolation between table points
    for (int i = 0; i < table_size - 1; i++) {
        if (voltage >= soc_voltage_table[i] && voltage < soc_voltage_table[i + 1]) {
            float v_range = soc_voltage_table[i + 1] - soc_voltage_table[i];
            float soc_range = soc_percent_table[i + 1] - soc_percent_table[i];
            float v_offset = voltage - soc_voltage_table[i];
            return soc_percent_table[i] + (int)((v_offset / v_range) * soc_range);
        }
    }

    // Fallback for edge cases
    return (voltage > 4.15) ? 100 : 0;
}

// Non-blocking battery check for Xiao Round Display
// Round Display has 100k/100k voltage divider on VBAT -> D0
void check_battery() {
    static unsigned long last_read_time = 0;
    static float smoothed_voltage = 0.0f;       // EMA smoothed voltage
    static float voltage_trend = 0.0f;          // Tracks voltage change over time
    static float last_trend_voltage = 0.0f;     // For trend calculation
    static unsigned long last_trend_time = 0;   // For trend calculation
    static bool first_reading = true;
    
    unsigned long now = millis();

    // Read battery voltage every 500ms
    if (now - last_read_time > 500) {
        last_read_time = now;
        
        // Ensure pin is configured as input with no pullup
        pinMode(ROUND_DISPLAY_VBAT_PIN, INPUT);
        
        // Use AR_INTERNAL_2_4 = 2.4V full scale (matches Seeed's official code)
        // Seeed's mbed code uses AR_INTERNAL2V4 which maps to same thing
        analogReference(AR_INTERNAL_2_4);
        analogReadResolution(12);  // 12-bit (0-4095)
        
        // Small delay after configuration
        delay(1);
        
        // Take 10 samples for stability
        int raw_sum = 0;
        for(int i = 0; i < 10; i++) {
            raw_sum += analogRead(ROUND_DISPLAY_VBAT_PIN);
            delayMicroseconds(500);
        }
        float raw_avg = raw_sum / 10.0f;
        
        // Seeed's formula: mvolts = 2400 * raw / 4096
        float pin_mvolts = 2400.0f * raw_avg / 4096.0f;
        
        // DEBUG: Print pin info and raw value
        static int debug_count = 0;
        if (debug_count % 6 == 0) {
            Serial.printf("[VBAT] raw=%.0f pin_mV=%.0f\n", raw_avg, pin_mvolts);
        }
        debug_count++;
        
        // Battery voltage = pin voltage * 2 (voltage divider)
        // Calibration: measured 4.1V displayed vs 4.184V actual = 1.02
        const float CALIBRATION = 1.01f;
        float vbat = pin_mvolts * 2.0f * CALIBRATION / 1000.0f;

        // --- Exponential Moving Average for smoothing ---
        // Alpha = 0.15 means ~85% old value, ~15% new value (smooth but responsive)
        const float EMA_ALPHA = 0.15f;
        if (first_reading) {
            smoothed_voltage = vbat;
            last_trend_voltage = vbat;
            last_trend_time = now;
            first_reading = false;
        } else {
            smoothed_voltage = EMA_ALPHA * vbat + (1.0f - EMA_ALPHA) * smoothed_voltage;
        }
        
        bat_voltage = smoothed_voltage;
        
        // --- Charging State Detection via USB VBUS ---
        // Read nRF52840's power register to detect USB connection
        // This is the most reliable method - directly checks if USB 5V is present
        bool usb_connected = (NRF_POWER->USBREGSTATUS & POWER_USBREGSTATUS_VBUSDETECT_Msk) != 0;
        
        // Charging = USB connected AND battery not full
        // Once battery reaches ~4.15V, charger enters trickle/CV mode
        // We still show "charging" icon while USB is connected (user expectation)
        is_charging = usb_connected;
        
        // Debug output every 30 seconds
        static unsigned long last_debug_time = 0;
        if (now - last_debug_time >= 30000) {
            last_debug_time = now;
            Serial.printf("[VBAT] V=%.3f USB=%s charging=%s\n", 
                          smoothed_voltage, usb_connected ? "YES" : "NO", is_charging ? "YES" : "NO");
        }
    }
    
    // This part runs every call - calculate SOC from smoothed voltage
    // Calculate State of Charge (SOC)
    if (is_charging) {
        // When charging, measured voltage is higher than open-circuit voltage.
        // Subtract an empirical offset to estimate the true voltage for a more accurate SOC.
        // This value might need tuning.
        const float CHARGING_VOLTAGE_OFFSET = 0.12f; // Estimated offset in Volts
        float estimated_v_ocv = bat_voltage - CHARGING_VOLTAGE_OFFSET;
        bat_pct = get_soc_from_voltage(estimated_v_ocv);
    } else {
        // When discharging, the measured voltage is a good indicator of SOC.
        bat_pct = get_soc_from_voltage(bat_voltage);
    }

    // Clamp percentage just in case
    if (bat_pct < 0) bat_pct = 0;
    if (bat_pct > 100) bat_pct = 100;

    update_battery_display(bat_pct, is_charging);
}

void update_ui(bool full_update) {
    static uint16_t year;
    static uint8_t month, day, hour, minute, second;
    
    if (full_update) {
        rtc.getDateTime(&year, &month, &day, &hour, &minute, &second);
        // Apply timezone offset to get local time
        hour = (hour + timezone_offset_hours + 24) % 24;  // +24 to handle negative offsets
        check_battery();
        
        // Update Date Complications
        if (g_label_date_num && g_label_month && g_label_dotw) {
            // Day of Week
            int dow = getDayOfWeek(year, month, day);
            lv_label_set_text(g_label_dotw, day_names[dow]);
            
            // Month
            if (month >= 1 && month <= 12) lv_label_set_text(g_label_month, month_names[month-1]);
            
            // Date
            char buf[4];
            snprintf(buf, sizeof(buf), "%d", day);
            lv_label_set_text(g_label_date_num, buf);
        }
    }

    // Update Analog Face
    if (g_line_sec) {
        float s_angle = (second * 6.0f - 90) * (PI / 180.0f);
        static lv_point_t p_sec[2];
        p_sec[0].x = 120; p_sec[0].y = 120;
        p_sec[1].x = 120 + (int)(cos(s_angle) * 110);
        p_sec[1].y = 120 + (int)(sin(s_angle) * 110);
        lv_line_set_points(g_line_sec, p_sec, 2);

        float m_angle = (minute * 6.0f - 90) * (PI / 180.0f);
        static lv_point_t p_min[2];
        p_min[0].x = 120; p_min[0].y = 120;
        p_min[1].x = 120 + (int)(cos(m_angle) * 90);
        p_min[1].y = 120 + (int)(sin(m_angle) * 90);
        lv_line_set_points(g_line_min, p_min, 2);

        float h_val = (hour % 12) + (minute / 60.0f);
        float h_angle = (h_val * 30.0f - 90) * (PI / 180.0f);
        static lv_point_t p_hour[2];
        p_hour[0].x = 120; p_hour[0].y = 120;
        p_hour[1].x = 120 + (int)(cos(h_angle) * 60);
        p_hour[1].y = 120 + (int)(sin(h_angle) * 60);
        lv_line_set_points(g_line_hour, p_hour, 2);
    }

    // Update Digital Clock (split into 3 parts centered on colon)
    if (g_digital_clock && g_digital_colon && g_digital_minutes) {
        char buf_left[16];
        char buf_right[8];
        uint32_t color;
        
        // Check if alarm preview should expire (10 seconds)
        if (showing_alarm_preview && (millis() - alarm_preview_start > 10000)) {
            showing_alarm_preview = false;
            Serial.println("[CLOCK] Alarm preview expired");
        }
        
        if (timer_running) {
            // Show timer countdown with icon on left
            long remaining = timer_end_time - millis();
            if (remaining < 0) remaining = 0;
            unsigned long tm = (remaining / 60000) % 60;
            unsigned long ts = (remaining / 1000) % 60;
            snprintf(buf_left, sizeof(buf_left), LV_SYMBOL_LOOP " %lu", tm);
            snprintf(buf_right, sizeof(buf_right), "%02lu", ts);
            color = 0x00FFFF;  // Yellow (BGR)
            // Hide AM/PM during timer
            if (g_digital_ampm) lv_obj_add_flag(g_digital_ampm, LV_OBJ_FLAG_HIDDEN);
        } else if (showing_alarm_preview && alarm_enabled) {
            // Show alarm time with bell icon
            snprintf(buf_left, sizeof(buf_left), LV_SYMBOL_BELL " %d", alarm_h);
            snprintf(buf_right, sizeof(buf_right), "%02d", alarm_m);
            color = 0x0080FF;  // Orange (BGR)
            // Show alarm AM/PM
            if (g_digital_ampm) {
                lv_obj_clear_flag(g_digital_ampm, LV_OBJ_FLAG_HIDDEN);
                lv_label_set_text(g_digital_ampm, alarm_is_pm ? "PM" : "AM");
                lv_obj_set_style_text_color(g_digital_ampm, lv_color_hex(color), 0);
            }
        } else {
            // Show normal time
            snprintf(buf_left, sizeof(buf_left), "%d", (hour%12)?(hour%12):12);
            snprintf(buf_right, sizeof(buf_right), "%02d", minute);
            color = 0x888888;  // Grey
            // Update AM/PM label
            if (g_digital_ampm) {
                lv_obj_clear_flag(g_digital_ampm, LV_OBJ_FLAG_HIDDEN);
                lv_label_set_text(g_digital_ampm, (hour < 12) ? "AM" : "PM");
                lv_obj_set_style_text_color(g_digital_ampm, lv_color_hex(color), 0);
            }
        }
        
        // Update all parts with same color
        lv_obj_set_style_text_color(g_digital_clock, lv_color_hex(color), 0);
        lv_obj_set_style_text_color(g_digital_colon, lv_color_hex(color), 0);
        lv_obj_set_style_text_color(g_digital_minutes, lv_color_hex(color), 0);
        
        // Set text
        lv_label_set_text(g_digital_clock, buf_left);
        lv_label_set_text(g_digital_minutes, buf_right);
        
        // Re-align after text change (important for centering)
        lv_obj_align_to(g_digital_clock, g_digital_colon, LV_ALIGN_OUT_LEFT_MID, 0, 0);
        lv_obj_align_to(g_digital_minutes, g_digital_colon, LV_ALIGN_OUT_RIGHT_MID, 0, 0);
        if (g_digital_ampm && !lv_obj_has_flag(g_digital_ampm, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_align_to(g_digital_ampm, g_digital_minutes, LV_ALIGN_OUT_RIGHT_BOTTOM, 2, -2);
        }
    }

    // Check if alarm should trigger
    check_alarm_trigger(hour, minute);
    
    // Update alert modal flash if active
    update_alert_flash();

    // Update Icons & Timer Display
    if (g_icon_alarm) {
        if(alarm_enabled) {
            lv_obj_clear_flag(g_icon_alarm, LV_OBJ_FLAG_HIDDEN);
            // Only blink when alarm is actively firing (alert showing)
            if (alert_active && alert_is_alarm) {
                bool blink_on = ((millis() / 500) % 2) == 0;
                lv_obj_set_style_text_color(g_icon_alarm, 
                    blink_on ? lv_color_hex(0x0080FF) : lv_color_hex(0x004080), 0); // Orange dim/bright (BGR)
            } else {
                lv_obj_set_style_text_color(g_icon_alarm, lv_color_hex(0x0080FF), 0); // Steady orange (BGR)
            }
        } else {
            lv_obj_add_flag(g_icon_alarm, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (g_icon_timer) {
        if(timer_running) lv_obj_clear_flag(g_icon_timer, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(g_icon_timer, LV_OBJ_FLAG_HIDDEN);
    }
    
    // Stopwatch update in main loop (display only in modal, not on watchface)
    if (sw_running && g_sw_label) {
        unsigned long total = sw_elapsed_time + (millis() - sw_start_time);
        unsigned long s = (total / 1000) % 60;
        unsigned long m = (total / 60000) % 60;
        unsigned long f = (total % 1000) / 100;
        char buf[16];
        snprintf(buf, sizeof(buf), "%02lu:%02lu.%lu", m, s, f);
        lv_label_set_text(g_sw_label, buf);
    }
    
    // Timer countdown update
    if (timer_running && g_timer_label) {
        long remaining = timer_end_time - millis();
        if (remaining <= 0) {
            remaining = 0;
            timer_running = false;
            if (g_timer_btn_label) lv_label_set_text(g_timer_btn_label, "DONE");
            // Show timer alert modal
            show_alert_modal(false);
        }

        if (g_timer_bar) {
            if (timer_initial_duration > 0) {
                int32_t pct = (remaining * 100) / timer_initial_duration;
                lv_arc_set_value(g_timer_bar, pct < 0 ? 0 : pct);
            }
        }
        
        unsigned long h = remaining / 3600000;
        unsigned long m = (remaining / 60000) % 60;
        unsigned long s = (remaining / 1000) % 60;
        char buf[16];
        if (h > 0) snprintf(buf, sizeof(buf), "%02lu:%02lu:%02lu", h, m, s);
        else snprintf(buf, sizeof(buf), "%02lu:%02lu", m, s);
        lv_label_set_text(g_timer_label, buf);
    }
}

void check_imu() {
    // IMU reads are critical path called every 50ms
    // If I2C hangs here, entire device locks up
    // Watchdog will reboot if this takes > 10 seconds total
    
    // IMU polling rate: 50ms awake, 300ms sleeping for power savings
    static unsigned long last_imu_check = 0;
    unsigned long poll_interval = is_sleeping ? 300 : 50;
    if (millis() - last_imu_check < poll_interval) return;
    last_imu_check = millis();
    
    unsigned long imu_start = millis();
    
    float x = myIMU.readFloatAccelX();
    float y = myIMU.readFloatAccelY();
    float z = myIMU.readFloatAccelZ();
    
    unsigned long imu_elapsed = millis() - imu_start;
    if (imu_elapsed > 100) {
        Serial.printf("[IMU] Slow read: %lu ms\n", imu_elapsed);
    }
    
    float mag = sqrt(x*x + y*y + z*z);
    
    // Check for Wake Motion (Lift to Wake) - only when sleeping
    if (is_sleeping && (mag > 1.5 || mag < 0.5)) { 
        wake_up();
    }
    
    // Step Counting
    if (!is_sleeping) {
        // Software step counting when awake
        static unsigned long last_step_time = 0;
        if (mag > 1.5 && millis() - last_step_time > 300) { 
            step_count++;
            last_step_time = millis();
            
            // Update step counter modal if open (non-blocking)
            if (g_stepcount_label) {
                char buf[16];
                snprintf(buf, sizeof(buf), "%lu", step_count);
                lv_label_set_text(g_stepcount_label, buf);
            }
            if (g_stepcount_arc) {
                int pct = (step_count * 100) / step_goal;
                lv_arc_set_value(g_stepcount_arc, (pct > 100) ? 100 : pct);
            }
        }
    } else {
        // Hardware step accumulation during sleep
        static uint16_t last_hw_steps = 0;
        uint8_t dataByte = 0;
        uint16_t hw_steps = 0;
        myIMU.readRegister(&dataByte, LSM6DS3_ACC_GYRO_STEP_COUNTER_H);
        hw_steps = (dataByte << 8) & 0xFFFF;
        myIMU.readRegister(&dataByte, LSM6DS3_ACC_GYRO_STEP_COUNTER_L);
        hw_steps |= dataByte;
        
        // Accumulate hardware steps (handle wraparound)
        if (hw_steps >= last_hw_steps) {
            step_count += (hw_steps - last_hw_steps);
        } else {
            // Assume wraparound (16-bit overflow)
            step_count += (0xFFFF - last_hw_steps + hw_steps + 1);
        }
        last_hw_steps = hw_steps;
    }
}

void check_ble() {
    // Periodic sync with Gadgetbridge (Bangle.js JSON protocol)
    unsigned long now = millis();
    
    // Only send one message per check_ble() call to prevent BLE interleaving
    
    // Check for realtime activity updates first (if enabled by Gadgetbridge)
    if (gb_realtime_interval > 0 && (gb_realtime_hrm || gb_realtime_steps)) {
        unsigned long interval_ms = gb_realtime_interval * 1000UL;
        if (now - gb_last_realtime > interval_ms) {
            gb_tx_activity(true);  // true = realtime (not stored in DB)
            gb_last_realtime = now;
            return;  // Only one message per call
        }
    }
    
    // Send battery/status every 30 seconds
    if (now - last_battery_sync > GB_STATUS_SYNC_INTERVAL) {
        gb_tx_status();
        last_battery_sync = now;
    }
    // Send activity data every 60 seconds (else-if to avoid sending both at once)
    else if (now - last_steps_sync > GB_ACTIVITY_SYNC_INTERVAL) {
        gb_tx_activity(false);  // false = historical (stored in DB)
        last_steps_sync = now;
    }
    
    // Receive messages from Gadgetbridge
    // Bangle.js protocol: Messages arrive as GB({json})\n
    // Long messages may be split across multiple BLE packets
    static char rx_buffer[1024];  // Larger buffer for long notifications
    static int rx_idx = 0;
    static unsigned long rx_timeout = 0;
    
    // Reset buffer if we haven't received data in 1000ms (message timed out)
    if (rx_idx > 0 && millis() - rx_timeout > 1000) {
        Serial.println("[GB RX] Timeout - clearing buffer");
        rx_idx = 0;
    }
    
    while (bleuart.available()) {
        char c = bleuart.read();
        rx_timeout = millis();  // Reset timeout on each byte
        
        // Skip control characters except newline
        if (c < 32 && c != '\n' && c != '\r') continue;
        
        if (c == '\n' || rx_idx >= 1020) {
            // End of message
            rx_buffer[rx_idx] = '\0';
            
            if (rx_idx > 0) {
                // Only log first 100 chars to avoid spam
                if (rx_idx > 100) {
                    char preview[104];
                    strncpy(preview, rx_buffer, 100);
                    preview[100] = '\0';
                    Serial.printf("[GB RX] %s... (%d bytes)\n", preview, rx_idx);
                } else {
                    Serial.printf("[GB RX] %s\n", rx_buffer);
                }
                
                // Check for GB(...) wrapper
                if (strncmp(rx_buffer, "\x10GB(", 4) == 0 || strncmp(rx_buffer, "GB(", 3) == 0) {
                    // Extract JSON from GB({...})
                    char* json_start = strchr(rx_buffer, '(');
                    char* json_end = strrchr(rx_buffer, ')');
                    
                    if (json_start && json_end && json_end > json_start) {
                        json_start++;  // Skip '('
                        *json_end = '\0';  // Terminate at ')'
                        
                        parse_gb_json(json_start);
                    }
                }
                // Check for bare JSON (starts with {)
                else if (rx_buffer[0] == '{') {
                    parse_gb_json(rx_buffer);
                }
                // Check for setTime command
                else if (strncmp(rx_buffer, "setTime(", 8) == 0) {
                    char* end = strchr(rx_buffer + 8, ')');
                    if (end) {
                        *end = '\0';
                        long ts = atol(rx_buffer + 8);
                        if (ts > 0) {
                            // Convert Unix timestamp to date/time
                            struct tm *timeinfo;
                            time_t rawtime = ts;
                            timeinfo = gmtime(&rawtime);
                            
                            uint16_t year = timeinfo->tm_year + 1900;
                            uint8_t month = timeinfo->tm_mon + 1;
                            uint8_t day = timeinfo->tm_mday;
                            uint8_t hour = timeinfo->tm_hour;
                            uint8_t minute = timeinfo->tm_min;
                            uint8_t second = timeinfo->tm_sec;
                            
                            rtc.setDateTime(year, month, day, hour, minute, second);
                            Serial.printf("[GB RX] Time set to %04d-%02d-%02d %02d:%02d:%02d\n", year, month, day, hour, minute, second);
                        }
                    }
                    // setTime is a background sync — don't wake screen
                }
                // Check for setTimeZone command
                // Temporarily disabled to test manual timezone setting
                // else if (strncmp(rx_buffer, "E.setTimeZone(", 14) == 0) {
                //     char* end = strchr(rx_buffer + 14, ')');
                //     if (end) {
                //         *end = '\0';
                //         int tz_offset = atoi(rx_buffer + 14);
                //         timezone_offset_hours = tz_offset;
                //         Serial.printf("[GB RX] Timezone set to %d hours\n", tz_offset);
                //     }
                //     wake_up();
                // }
                // Ignore other Espruino JS commands (require, etc.)
            }
            
            rx_idx = 0;
        } else if (c != '\r') {  // Skip \r, keep everything else
            rx_buffer[rx_idx++] = c;
        }
    }
    
    // Check for serial commands (USB monitor or debug)
    if (Serial.available()) {
        static char serial_cmd[64];
        static uint8_t serial_idx = 0;
        
        char c = Serial.read();
        
        // Build command string until newline
        if (c == '\n' || c == '\r') {
            serial_cmd[serial_idx] = '\0';
            
            // Process command
            if (strlen(serial_cmd) > 0) {
                Serial.print("[CMD] Received: ");
                Serial.println(serial_cmd);
                
                // Check for DIAG command
                if (strcmp(serial_cmd, "DIAG") == 0) {
                    Serial.println("[CMD] Opening diagnostics modal");
                    build_diagnostics_modal();
                    diag_unlock_step = 0;  // Reset sequence
                } 
                else if (strcmp(serial_cmd, "RESET") == 0) {
                    Serial.println("[CMD] Resetting device");
                    NVIC_SystemReset();
                }
                else {
                    Serial.println("[CMD] Unknown command. Try: DIAG, RESET");
                }
            }
            
            serial_idx = 0;
        } else if (serial_idx < sizeof(serial_cmd) - 1) {
            serial_cmd[serial_idx++] = c;
        }
    }
}

void my_disp_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p) {
    uint32_t w = (area->x2 - area->x1 + 1);
    uint32_t h = (area->y2 - area->y1 + 1);
    tft.startWrite();
    tft.setAddrWindow(area->x1, area->y1, w, h);
    tft.writePixels((uint16_t *)&color_p->full, w * h);
    tft.endWrite();
    XW_FLUSH_READY(disp);
}

// Simple gesture detection for tile navigation (LVGL 8.3.11 workaround)
static int16_t gesture_start_x = -1;
static int16_t gesture_start_y = -1;
static bool gesture_active = false;

void my_touchpad_read(lv_indev_drv_t *indev_driver, lv_indev_data_t *data) {
    if (touch.read()) {
        if (is_sleeping) wake_up(); // Only wake if sleeping
        last_input_time = millis(); // Always update activity time
        
        // Simple gesture detection for tile navigation
        if (!gesture_active) {
            // Start of gesture
            gesture_start_x = touch.x;
            gesture_start_y = touch.y;
            gesture_active = true;
        } else {
            // Check for significant movement
            int16_t delta_x = touch.x - gesture_start_x;
            int16_t delta_y = touch.y - gesture_start_y;
            
            // Threshold for gesture recognition (balanced sensitivity)
            const int16_t GESTURE_THRESHOLD = 40;
            
            if (abs(delta_x) > GESTURE_THRESHOLD || abs(delta_y) > GESTURE_THRESHOLD) {
                // Determine gesture direction and switch tiles
                lv_obj_t * current_tile = lv_tileview_get_tile_act(tv);
                
                if (abs(delta_x) > abs(delta_y)) {
                    // Horizontal gesture
                    if (delta_x > 0) {
                        // Swipe right
                        if (current_tile == tile_center && tile_left) {
                            lv_obj_set_tile(tv, tile_left, LV_ANIM_ON);
                        } else if (current_tile == tile_right && tile_center) {
                            lv_obj_set_tile(tv, tile_center, LV_ANIM_ON);
                        }
                    } else {
                        // Swipe left
                        if (current_tile == tile_center && tile_right) {
                            lv_obj_set_tile(tv, tile_right, LV_ANIM_ON);
                        } else if (current_tile == tile_left && tile_center) {
                            lv_obj_set_tile(tv, tile_center, LV_ANIM_ON);
                        }
                    }
                } else {
                    // Vertical gesture
                    if (delta_y > 0) {
                        // Swipe down - go to notifications (above)
                        if (current_tile == tile_center && tile_top) {
                            lv_obj_set_tile(tv, tile_top, LV_ANIM_ON);
                        } else if (current_tile == tile_bottom && tile_center) {
                            lv_obj_set_tile(tv, tile_center, LV_ANIM_ON);
                        }
                    } else {
                        // Swipe up - go to calendar (below)
                        if (current_tile == tile_center && tile_bottom) {
                            lv_obj_set_tile(tv, tile_bottom, LV_ANIM_ON);
                        } else if (current_tile == tile_top && tile_center) {
                            lv_obj_set_tile(tv, tile_center, LV_ANIM_ON);
                        }
                    }
                }
                
                // Reset gesture detection
                gesture_active = false;
                gesture_start_x = -1;
                gesture_start_y = -1;
            }
        }
        
        data->state = XW_INDEV_PRESSED;
        data->point.x = touch.x;
        data->point.y = touch.y;
    } else {
        // Touch released - reset gesture detection
        gesture_active = false;
        gesture_start_x = -1;
        gesture_start_y = -1;
        data->state = XW_INDEV_RELEASED;
    }
}

void patch_display_init() {
    Serial.println("GFX: Applying Magic Initialization Sequence...");
    const uint8_t init_cmds[] = {
        0xEF, 0, 0xEB, 1, 0x14, 0xFE, 0, 0xEF, 0,
        0xEB, 1, 0x14, 0x84, 1, 0x40, 0x85, 1, 0xFF,
        0x86, 1, 0xFF, 0x87, 1, 0xFF, 0x88, 1, 0x0A,
        0x89, 1, 0x21, 0x8A, 1, 0x00, 0x8B, 1, 0x80,
        0x8C, 1, 0x01, 0x8D, 1, 0x01, 0x8E, 1, 0xFF,
        0x8F, 1, 0xFF, 0xB6, 2, 0x00, 0x20, 
        0x36, 1, 0x90, 
        0x3A, 1, 0x05, 0x90, 4, 0x08, 0x08, 0x08, 0x08,
        0xBD, 1, 0x06, 0xBC, 1, 0x00, 0xFF, 3, 0x60, 0x01, 0x04,
        0xC3, 1, 0x13, 0xC4, 1, 0x13, 0xC9, 1, 0x22, 0xBE, 1, 0x11,
        0xE1, 2, 0x10, 0x0E, 0xDF, 3, 0x21, 0x0c, 0x02, 0xF0, 6,
        0x45, 0x09, 0x08, 0x08, 0x26, 0x2A, 0xF1, 6, 0x43, 0x70,
        0x72, 0x36, 0x37, 0x6F, 0xF2, 6, 0x45, 0x09, 0x08, 0x08,
        0x26, 0x2A, 0xF3, 6, 0x43, 0x70, 0x72, 0x36, 0x37, 0x6F,
        0xED, 2, 0x1B, 0x0B, 0xAE, 1, 0x77, 0xCD, 1, 0x63, 0x70,
        9, 0x07, 0x07, 0x04, 0x0E, 0x0F, 0x09, 0x07, 0x08, 0x03,
        0xE8, 1, 0x34, 0x62, 12, 0x18, 0x0D, 0x71, 0xED, 0x70, 0x70,
        0x18, 0x0F, 0x71, 0xEF, 0x70, 0x70, 0x63, 12, 0x18, 0x11,
        0x71, 0xF1, 0x70, 0x70, 0x18, 0x13, 0x71, 0xF3, 0x70, 0x70,
        0x64, 7, 0x28, 0x29, 0xF1, 0x01, 0xF1, 0x00, 0x07, 0x66,
        10, 0x3C, 0x00, 0xCD, 0x67, 0x45, 0x45, 0x10, 0x00, 0x00, 0x00,
        0x67, 10, 0x00, 0x3C, 0x00, 0x00, 0x00, 0x01, 0x54, 0x10,
        0x32, 0x98, 0x74, 7, 0x10, 0x85, 0x80, 0x00, 0x00, 0x4E, 0x00,
        0x98, 2, 0x3e, 0x07, 0x35, 0, 0x21, 0, 0x11, 0x80|120,
        0x29, 0x80|20 
    };
    const uint8_t *p = init_cmds;
    while(p < init_cmds + sizeof(init_cmds)) {
        uint8_t cmd = *p++; uint8_t count = *p++;
        if(count & 0x80) delay(count & 0x7F);
        else { tft.sendCommand(cmd, p, count); p += count; }
    }
}

// ==========================================
//         RAM-BASED PERSISTENCE
// ==========================================
// Store settings in RAM only for now
// (Flash writes cause resets - needs investigation)

static uint32_t calculate_checksum(const Settings& s) {
    uint32_t sum = 0;
    sum += s.alarm_h + s.alarm_m + s.alarm_enabled + s.alarm_is_pm;
    sum += (s.step_goal >> 16) + (s.step_goal & 0xFFFF);
    return sum;
}

void load_settings() {
    Serial.println("Settings loaded from RAM");
}

void save_settings() {
    Serial.println("Saving settings to RAM...");
    
    Settings s;
    s.alarm_h = alarm_h;
    s.alarm_m = alarm_m;
    s.alarm_enabled = alarm_enabled;
    s.alarm_is_pm = alarm_is_pm;
    s.step_goal = step_goal;
    s.checksum = calculate_checksum(s);
    
    current_settings = s;
    Serial.println("Settings saved to RAM");
}

// ========== LittleFS PERSISTENCE ==========
using namespace Adafruit_LittleFS_Namespace;

void clear_all_settings() {
    Serial.println("[LittleFS] Clearing all saved settings...");
    InternalFS.remove("/settings.bin");
    InternalFS.remove("/daily_steps.bin");
    Serial.println("[LittleFS] All settings cleared");
}

uint16_t compute_settings_checksum() {
    uint16_t sum = 0;
    sum += current_settings.brightness_level;
    sum += current_settings.sleep_timeout_seconds;
    sum += current_settings.use_24h_format;
    sum += current_settings.alarm_enabled;
    sum += current_settings.alarm_h;
    sum += current_settings.alarm_m;
    sum += current_settings.alarm_is_pm;
    sum += current_settings.step_goal;
    return sum & 0xFFFF;
}

void save_settings_to_eeprom() {
    current_settings.checksum = compute_settings_checksum();
    
    Serial.print("[DEBUG] Saving: alarm_enabled=");
    Serial.print(current_settings.alarm_enabled);
    Serial.print(", checksum=");
    Serial.print(current_settings.checksum);
    Serial.print(", struct size=");
    Serial.println(sizeof(current_settings));
    
    // Delete old file to ensure clean write
    InternalFS.remove("/settings.bin");
    
    // Use InternalFS.open() with FILE_O_WRITE (truncates existing file)
    Adafruit_LittleFS_Namespace::File file = InternalFS.open("/settings.bin", Adafruit_LittleFS_Namespace::FILE_O_WRITE);
    if (!file) {
        Serial.println("[LittleFS] ERROR: Failed to save settings (open failed)");
        return;
    }
    
    size_t bytes_written = file.write((const uint8_t*)&current_settings, sizeof(current_settings));
    Serial.print("[DEBUG] Bytes written: ");
    Serial.println(bytes_written);
    
    file.close();
    
    Serial.println("[LittleFS] File closed");
    
    if (bytes_written != sizeof(current_settings)) {
        Serial.print("[LittleFS] ERROR: Write incomplete (");
        Serial.print(bytes_written);
        Serial.print(" of ");
        Serial.print(sizeof(current_settings));
        Serial.println(" bytes)");
    } else {
        Serial.println("[LittleFS] Settings saved to flash");
    }
}

// Non-blocking wrapper - queues save for deferred execution
void queue_settings_save() {
    request_deferred_save(SAVE_SETTINGS);
}

void load_settings_from_eeprom() {
    Adafruit_LittleFS_Namespace::File file = InternalFS.open("/settings.bin", Adafruit_LittleFS_Namespace::FILE_O_READ);
    if (!file) {
        Serial.println("[LittleFS] No saved settings, using defaults");
        Serial.print("[DEBUG] Default alarm_enabled: ");
        Serial.println(alarm_enabled);
        return;
    }
    
    Settings loaded;
    size_t bytes_read = file.read((uint8_t*)&loaded, sizeof(loaded));
    Serial.print("[DEBUG] Bytes read: ");
    Serial.print(bytes_read);
    Serial.print(" of ");
    Serial.println(sizeof(loaded));
    
    file.close();
    
    if (bytes_read != sizeof(loaded)) {
        Serial.print("[LittleFS] Corrupted settings file, using defaults (read only ");
        Serial.print(bytes_read);
        Serial.println(" bytes)");
        return;
    }
    
    // Verify checksum by computing from loaded struct
    uint16_t sum = 0;
    sum += loaded.brightness_level;
    sum += loaded.sleep_timeout_seconds;
    sum += loaded.use_24h_format;
    sum += loaded.alarm_enabled;
    sum += loaded.alarm_h;
    sum += loaded.alarm_m;
    sum += loaded.alarm_is_pm;
    sum += loaded.step_goal;
    uint16_t expected = sum & 0xFFFF;
    
    Serial.print("[DEBUG] Loaded checksum: ");
    Serial.print(loaded.checksum);
    Serial.print(", computed: ");
    Serial.println(expected);
    
    // Load all values
    current_settings = loaded;
    brightness_level = current_settings.brightness_level;
    sleep_timeout_seconds = current_settings.sleep_timeout_seconds;
    use_24h_format = current_settings.use_24h_format;
    alarm_enabled = current_settings.alarm_enabled;
    alarm_h = current_settings.alarm_h;
    alarm_m = current_settings.alarm_m;
    alarm_is_pm = current_settings.alarm_is_pm;
    step_goal = current_settings.step_goal;
    
    Serial.print("[LittleFS] Settings loaded: Alarm=");
    Serial.print(alarm_h);
    Serial.print(":");
    Serial.print(alarm_m);
    Serial.print(" (");
    Serial.print(alarm_is_pm ? "PM" : "AM");
    Serial.print("), StepGoal=");
    Serial.println(step_goal);
}

void save_daily_step(uint16_t steps) {
    // Find today's entry or create new one
    // Simple approach: append to history if today not found
    uint16_t today = 0; // Would calculate from RTC in production
    
    for (int i = 0; i < daily_history_count; i++) {
        if (daily_history[i].date == today) {
            daily_history[i].steps = steps;
            break;
        }
    }
    
    // Add new entry if not found and room available
    if (daily_history_count < MAX_DAILY_HISTORY) {
        daily_history[daily_history_count].date = today;
        daily_history[daily_history_count].steps = steps;
        daily_history_count++;
    }
    
    // Save to LittleFS (FILE_O_WRITE truncates existing)
    Adafruit_LittleFS_Namespace::File file = InternalFS.open("/daily_steps.bin", Adafruit_LittleFS_Namespace::FILE_O_WRITE);
    if (!file) {
        Serial.println("[LittleFS] ERROR: Failed to save daily steps");
        return;
    }
    
    file.write((const uint8_t*)&daily_history, sizeof(daily_history));
    file.write(&daily_history_count, 1);
    file.close();
    Serial.print("[LittleFS] Daily step saved: ");
    Serial.println(steps);
}

void load_daily_steps_from_eeprom() {
    Adafruit_LittleFS_Namespace::File file = InternalFS.open("/daily_steps.bin", Adafruit_LittleFS_Namespace::FILE_O_READ);
    if (!file) {
        Serial.println("[LittleFS] No daily steps history");
        daily_history_count = 0;
        return;
    }
    
    size_t bytes_read = file.read((uint8_t*)&daily_history, sizeof(daily_history));
    file.read(&daily_history_count, 1);
    file.close();
    
    Serial.print("[LittleFS] Loaded ");
    Serial.print(daily_history_count);
    Serial.println(" daily step records");
}

void save_daily_steps_to_eeprom() {
    Adafruit_LittleFS_Namespace::File file = InternalFS.open("/daily_steps.bin", 
        Adafruit_LittleFS_Namespace::FILE_O_WRITE);
    if (!file) {
        Serial.println("[LittleFS] Failed to save daily steps");
        return;
    }
    
    size_t written = file.write((uint8_t*)&daily_history, sizeof(daily_history));
    written += file.write(&daily_history_count, 1);
    file.flush();
    file.close();
    
    Serial.print("[LittleFS] Saved ");
    Serial.print(daily_history_count);
    Serial.print(" records (");
    Serial.print(written);
    Serial.println(" bytes)");
}

// ========== CURRENT STEP COUNT PERSISTENCE ==========
// Saves/loads today's running step count (separate from daily history)

uint16_t get_today_date() {
    uint16_t year = 2025;
    uint8_t month = 1, day = 1, hour, minute, second;
    rtc.getDateTime(&year, &month, &day, &hour, &minute, &second);
    // Simple date encoding: days since 2000 (good until ~2179)
    return (year - 2000) * 365 + month * 30 + day;
}

void save_step_count() {
    Adafruit_LittleFS_Namespace::File file = InternalFS.open("/step_count.bin", 
        Adafruit_LittleFS_Namespace::FILE_O_WRITE);
    if (!file) {
        Serial.println("[Steps] Failed to save step count");
        return;
    }
    
    uint16_t today = get_today_date();
    file.write((uint8_t*)&step_count, sizeof(step_count));
    file.write((uint8_t*)&today, sizeof(today));
    file.flush();
    file.close();
    
    step_count_at_last_save = step_count;
    step_last_save = millis();
    Serial.printf("[Steps] Saved: %lu steps (date=%u)\n", step_count, today);
}

void load_step_count() {
    Adafruit_LittleFS_Namespace::File file = InternalFS.open("/step_count.bin", 
        Adafruit_LittleFS_Namespace::FILE_O_READ);
    if (!file) {
        Serial.println("[Steps] No saved step count, starting at 0");
        step_count = 0;
        step_count_date = get_today_date();
        return;
    }
    
    uint32_t saved_steps = 0;
    uint16_t saved_date = 0;
    file.read((uint8_t*)&saved_steps, sizeof(saved_steps));
    file.read((uint8_t*)&saved_date, sizeof(saved_date));
    file.close();
    
    uint16_t today = get_today_date();
    
    if (saved_date == today) {
        // Same day - restore the step count
        step_count = saved_steps;
        step_count_date = today;
        Serial.printf("[Steps] Restored: %lu steps from today\n", step_count);
    } else {
        // New day - archive yesterday's steps and start fresh
        Serial.printf("[Steps] New day! Archiving %lu steps from date %u\n", saved_steps, saved_date);
        
        // Add yesterday's steps to history
        if (saved_steps > 0 && daily_history_count < MAX_DAILY_HISTORY) {
            daily_history[daily_history_count].date = saved_date;
            daily_history[daily_history_count].steps = (uint16_t)min(saved_steps, (uint32_t)65535);
            daily_history_count++;
            save_daily_steps_to_eeprom();
        }
        
        step_count = 0;
        step_count_date = today;
    }
    
    step_count_at_last_save = step_count;
    step_last_save = millis();
}

// Check if we need to save or reset steps (called from main loop)
void check_step_persistence() {
    static unsigned long last_check = 0;
    unsigned long now = millis();
    
    // Only check every 30 seconds
    if (now - last_check < 30000) return;
    last_check = now;
    
    uint16_t today = get_today_date();
    
    // Check for midnight rollover
    if (step_count_date != today && step_count_date != 0) {
        Serial.printf("[Steps] Midnight! Archiving %lu steps, resetting for new day\n", step_count);
        
        // Archive today's steps to history
        if (step_count > 0 && daily_history_count < MAX_DAILY_HISTORY) {
            daily_history[daily_history_count].date = step_count_date;
            daily_history[daily_history_count].steps = (uint16_t)min(step_count, (uint32_t)65535);
            daily_history_count++;
            save_daily_steps_to_eeprom();
        }
        
        step_count = 0;
        step_count_date = today;
        step_count_at_last_save = 0;
    }
    
    // Save if steps changed significantly (every 100 steps) or every 5 minutes
    bool significant_change = (step_count >= step_count_at_last_save + 100);
    bool time_to_save = (now - step_last_save > 300000);  // 5 minutes
    
    if ((significant_change || time_to_save) && step_count != step_count_at_last_save) {
        save_step_count();
    }
}

// Non-blocking wrapper - queues save for deferred execution
void queue_steps_save() {
    request_deferred_save(SAVE_STEPS);
}

// Process deferred saves in main loop (batches them to reduce I/O)
void process_deferred_saves() {
    unsigned long now = millis();
    
    // Only process saves after a small delay to batch requests
    if (now - last_deferred_save_check < 100) {
        return;  // Too soon, wait longer
    }
    
    if (pending_save.type == SAVE_NONE) {
        return;  // Nothing to save
    }
    
    // Execute the pending save
    switch (pending_save.type) {
        case SAVE_SETTINGS:
            Serial.println("[DEFER] Executing settings save");
            save_settings_to_eeprom();
            break;
        case SAVE_STEPS:
            Serial.println("[DEFER] Executing steps save");
            save_daily_steps_to_eeprom();
            break;
        default:
            break;
    }
    
    pending_save.type = SAVE_NONE;
    last_deferred_save_check = now;
}

// ========== END LittleFS ==========

// ========== END LittleFS ==========

void setup() {
    Serial.begin(115200);
    long timeout = millis();
    while (!Serial && (millis() - timeout < 2000));
    Serial.println("--- XiaoWatch v1.1.023 Starting ---");
    
    // Don't touch VBAT_ENABLE - it controls internal VBAT, not the expansion board
    
    Wire.begin();
    Wire.setClock(400000);
    Wire.setTimeout(100);  // CRITICAL: Prevent I2C from hanging indefinitely
    
    // CRITICAL: Enable watchdog for sealed device (no reset button)
    // Prevents dead battery from I2C hangs
    setup_watchdog();
    
    // Initialize LittleFS for settings persistence
    InternalFS.begin();
    
    // Load settings from LittleFS and daily step history
    load_settings_from_eeprom();
    load_daily_steps_from_eeprom();
    load_step_count();  // Restore today's step count
    
    tft.begin(); tft.setRotation(0); 
    patch_display_init();
    
    touch.begin(); // Touch init is flaky at startup, will work in loop
    if (!rtc.begin()) Serial.println("RTC Failed!");
    if (myIMU.begin() != 0) Serial.println("IMU Failed!");
    // Hardware pedometer disabled for stability - using software step counting
    Bluefruit.begin(); 
    Bluefruit.setName("Bangle.js XiaoWatch");
    
    // BLE connect/disconnect callbacks
    Bluefruit.Periph.setConnectCallback([](uint16_t conn_handle) {
        Serial.println("[BLE] Connected");
        // Wait for connection to fully stabilize and MTU negotiation
        delay(500);
        send_gb_version();  // Send version info per Bangle.js protocol
        send_gb_status();   // Send initial battery status
        send_gb_alarm();    // Send current alarm settings
    });
    Bluefruit.Periph.setDisconnectCallback([](uint16_t conn_handle, uint8_t reason) {
        Serial.printf("[BLE] Disconnected, reason=0x%02X\n", reason);
    });
    
    // Device Information Service - identifies watch to Gadgetbridge
    bledis.setManufacturer("Mike Schader");
    bledis.setModel("Xiao nRF52840 Round Display");
    bledis.setFirmwareRev("1.0.0");
    bledis.setHardwareRev("v1.1");
    bledis.setSerialNum("XW26A4K7M9S3");  // XW=XiaoWatch, 26=2026, random alphanumeric
    bledis.begin();
    
    bleuart.begin();
    bleuart.bufferTXD(true);  // Enable TX buffering for efficiency
    Bluefruit.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE);
    Bluefruit.Advertising.addName();  // Explicitly add the name to advertisement packet
    Bluefruit.Advertising.addService(bleuart); 
    Bluefruit.Advertising.start(0);
  
    lv_init();
    // Display & input drivers — abstracted via xw_lvgl_hal.h for v9 migration
    static lv_disp_drv_t disp_drv;
    xw_hal_init_display(&disp_drv, my_disp_flush);
    static lv_indev_drv_t indev_drv;
    lv_indev_t * indev = xw_hal_init_input(&indev_drv, my_touchpad_read);
    
    // Configure input device for better responsiveness (LVGL 8.3.11 compatible)
    // Note: lv_indev_set_gesture_limit/scroll_limit not available in 8.3.11
    // Using alternative approach with scroll configuration
    
    pinMode(DISP_BL, OUTPUT);
    digitalWrite(DISP_BL, HIGH);
    
    setup_ui(); wake_up();
    Serial.println("System Ready.");
}

void loop() {
    // Always process LVGL input (including touch and gestures) even when sleeping
    // This ensures we can wake on touch and swipe
    lv_timer_handler();
    
    static unsigned long last_fast_check = 0;
    static unsigned long last_slow_check = 0;
    unsigned long now = millis();
    
    // Check for Sleep (using settings timeout in milliseconds)
    unsigned long timeout_ms = sleep_timeout_seconds * 1000UL;
    if (!is_sleeping && (now - last_input_time > timeout_ms)) {
            // Dismiss any active notification popups before sleeping
            dismiss_notif_popup();
            if (g_notif_detail) {
                XW_OBJ_DEL_ASYNC(g_notif_detail);
                g_notif_detail = NULL;
                g_notif_current_index = 0;
            }
            
            is_sleeping = true;
            // tft.fillScreen(0);  // Remove - causing display sync issues
            // Stop BLE advertising to save power during sleep
            if (Bluefruit.Advertising.isRunning()) {
                Bluefruit.Advertising.stop();
            }
            // Ramp down backlight for smooth sleep
            uint8_t current_brightness = brightness_level;
            if (bat_pct < 20 && !is_charging) {
                current_brightness = 30;
            }
            uint8_t step = current_brightness / 25;
            if (step == 0) step = 1;
            uint8_t b = current_brightness;
            while (b > 0) {
                analogWrite(DISP_BL, b);
                delay(10);
                if (b > step) b -= step; else b = 0;
            }
            analogWrite(DISP_BL, 0); // Ensure off
    }
    
    // Process any pending file saves (deferred, non-blocking)
    process_deferred_saves();

    if (now - last_fast_check > 50) {
        check_imu();  // Always run IMU for motion detection and step counting
        check_ble();
        check_battery();  // Update battery reading every 50ms (for diag display)
        update_diagnostics_display();
        if (!is_sleeping) {
            update_ui(false);  // Only update UI when not sleeping
            apply_brightness();
        }
        last_fast_check = now;
    }

    if (now - last_slow_check > 1000) {
        if (!is_sleeping) {
            update_ui(true);
            apply_brightness();
        }
        check_step_persistence();  // Check for midnight reset and periodic saves
        last_slow_check = now;
    }
    
    // Kick watchdog periodically to show device is alive
    // If main loop hangs for 10 seconds, watchdog triggers reset
    if (now - last_watchdog_kick > WATCHDOG_KICK_INTERVAL) {
        kick_watchdog();
    }
    
    delay(5);
}
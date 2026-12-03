/*
 * usonic.h - uSonicSD MicroSD-Slot Haptic + PAM8302AAS Class-D Audio Driver
 *
 * Hardware mapping (active ONLY when booted in SLOT_MODE_USONIC_SD):
 *   - D2 (P0.28, microSD Pin 2 / CS)   -> PWM1 Haptic N-MOSFET gate (0% duty = LOW = 0 uA)
 *   - D9 (P1.14, microSD Pin 7 / MISO) -> PWM2 Audio tone synth -> PAM8302AAS IN+
 *   - NFC1 (P0.09, rear flywire pad)   -> PAM8302AAS /SD (LOW = <1 uA shutdown, HIGH = active)
 *
 * All functions are guaranteed no-ops if usonic_init() was not called (i.e. SD Card mode).
 */
#ifndef USONIC_H
#define USONIC_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    USONIC_ALERT_BOTH   = 0, /* Haptic + PAM8302AAS audio chime (default) */
    USONIC_ALERT_HAPTIC = 1, /* Vibrate only (AMP_SD stays LOW, <1 uA) */
    USONIC_ALERT_SILENT = 2, /* Visual only (all non-test patterns muted) */
} usonic_alert_mode_t;

typedef enum {
    USONIC_PAT_CLICK = 0,  /* Short 30 ms haptic tap (silent) */
    USONIC_PAT_NOTIF,      /* Double haptic + gentle two-tone chime */
    USONIC_PAT_CALL,       /* Urgent twin-pulse incoming call cadence */
    USONIC_PAT_ALARM,      /* Escalating chime + strong haptic cadence */
    USONIC_PAT_FIND,       /* Crisp 3-pulse burst for Find My Watch */
    USONIC_PAT_TEST,       /* 3-note arpeggio + synced haptic (bypasses mute) */
    USONIC_PAT_TEST_VIBE,  /* 3-step ramped haptic test (silent, bypasses mute) */
} usonic_pattern_t;

/* Initialize uSonicSD GPIOs/PWMs (call ONLY in SLOT_MODE_USONIC_SD). */
int usonic_init(void);

/* True when uSonicSD hardware is active in this boot session. */
bool usonic_is_enabled(void);

/* Configure runtime alert mode (Both / Haptic-only / Silent). */
void usonic_set_alert_mode(usonic_alert_mode_t mode);
usonic_alert_mode_t usonic_get_alert_mode(void);

/* Play a preset non-blocking haptic/audio pattern. */
void usonic_play_pattern(usonic_pattern_t pat);

/* Trigger a single non-blocking haptic pulse (strength 0..100%). */
void usonic_haptic_pulse(uint16_t duration_ms, uint8_t strength_pct);

/* Immediately stop all PWM outputs and pull AMP_SD LOW (<1 uA idle). */
void usonic_stop_all(void);

#ifdef __cplusplus
}
#endif

#endif /* USONIC_H */

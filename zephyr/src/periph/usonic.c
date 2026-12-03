/*
 * usonic.c - Non-blocking PWM Haptic + PAM8302AAS Tone Engine for uSonicSD
 */
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/logging/log.h>
#include "usonic.h"

LOG_MODULE_REGISTER(usonic, LOG_LEVEL_INF);

static const struct pwm_dt_spec haptic_pwm = PWM_DT_SPEC_GET_OR(DT_ALIAS(pwm_haptic), {0});
static const struct pwm_dt_spec audio_pwm  = PWM_DT_SPEC_GET_OR(DT_ALIAS(pwm_audio), {0});
static const struct gpio_dt_spec amp_sd    = GPIO_DT_SPEC_GET_OR(DT_ALIAS(amp_sd), gpios, {0});

#define HAPTIC_PERIOD_NS  PWM_USEC(1000) /* 1 kHz carrier for smooth ERM/LRA drive */
#define AMP_WAKE_MS       15             /* PAM8302AAS wake-up time from shutdown (~10 ms) */

typedef struct {
    uint16_t freq_hz;     /* 0 = silence */
    uint8_t  haptic_pct;  /* 0..100 */
    uint16_t duration_ms; /* step length */
} usonic_step_t;

static const usonic_step_t pat_click[] = {
    { 0, 75, 30 },
};

static const usonic_step_t pat_notif[] = {
    { 880,  80, 90  },
    { 0,    0,  60  },
    { 1319, 80, 110 },
};

static const usonic_step_t pat_call[] = {
    { 1568, 95, 160 }, /* G6 */
    { 0,    0,  80  },
    { 1976, 95, 160 }, /* B6 */
    { 0,    0,  120 },
    { 1568, 95, 160 }, /* G6 */
    { 0,    0,  80  },
    { 1976, 95, 180 }, /* B6 */
};

static const usonic_step_t pat_find[] = {
    { 1760, 100, 110 }, /* A6 */
    { 0,    0,   60  },
    { 2093, 100, 110 }, /* C7 */
    { 0,    0,   60  },
    { 2637, 100, 160 }, /* E7 */
};

static const usonic_step_t pat_test[] = {
    { 1047, 75, 110 }, /* C6 */
    { 0,    0,  40  },
    { 1319, 0,  110 }, /* E6 */
    { 0,    0,  40  },
    { 1568, 90, 160 }, /* G6 */
};

static const usonic_step_t pat_test_vibe[] = {
    { 0, 50,  80 },
    { 0, 0,   60 },
    { 0, 75,  90 },
    { 0, 0,   60 },
    { 0, 100, 120 },
};

static const usonic_step_t pat_alarm[] = {
    { 2093, 100, 140 }, /* C7 */
    { 0,    0,   70  },
    { 2637, 100, 140 }, /* E7 */
    { 0,    0,   70  },
    { 2093, 100, 140 },
    { 0,    0,   70  },
    { 2637, 100, 180 },
};

static K_MUTEX_DEFINE(usonic_lock);
static bool usonic_enabled = false;
static bool amp_powered = false;
static usonic_alert_mode_t g_alert_mode = USONIC_ALERT_BOTH;
static bool cur_allow_audio = true;

static const usonic_step_t *cur_seq = NULL;
static size_t cur_len = 0;
static size_t cur_idx = 0;
static bool waiting_amp_wake = false;
static usonic_step_t single_step_buf[1];

static void usonic_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(usonic_work, usonic_work_fn);

static void amp_set_power(bool on) {
    if (amp_powered == on) {
        return;
    }
    amp_powered = on;
    if (amp_sd.port && device_is_ready(amp_sd.port)) {
        gpio_pin_set_dt(&amp_sd, on ? 1 : 0);
    }
}

static void hw_set_haptic(uint8_t pct) {
    if (!haptic_pwm.dev || !pwm_is_ready_dt(&haptic_pwm)) {
        return;
    }
    if (pct == 0) {
        pwm_set_dt(&haptic_pwm, HAPTIC_PERIOD_NS, 0);
        return;
    }
    if (pct > 100) {
        pct = 100;
    }
    /* Keep pulse strictly < period so nRF PWM never glitches at 100% */
    uint32_t duty = (pct >= 100) ? 99U : pct;
    uint32_t pulse_ns = (uint32_t)(((uint64_t)HAPTIC_PERIOD_NS * duty) / 100ULL);
    pwm_set_dt(&haptic_pwm, HAPTIC_PERIOD_NS, pulse_ns);
}

static void hw_set_audio(uint16_t freq_hz) {
    if (!audio_pwm.dev || !pwm_is_ready_dt(&audio_pwm)) {
        return;
    }
    if (freq_hz < 100 || freq_hz > 10000) {
        pwm_set_dt(&audio_pwm, PWM_USEC(500), 0);
        return;
    }
    uint32_t period_ns = 1000000000U / (uint32_t)freq_hz;
    pwm_set_dt(&audio_pwm, period_ns, period_ns / 2U);
}

static void hw_silence_outputs(void) {
    hw_set_haptic(0);
    hw_set_audio(0);
    amp_set_power(false);
}

static void usonic_work_fn(struct k_work *work) {
    ARG_UNUSED(work);

    k_mutex_lock(&usonic_lock, K_FOREVER);
    if (!usonic_enabled || cur_seq == NULL || cur_idx >= cur_len) {
        cur_seq = NULL;
        cur_len = 0;
        cur_idx = 0;
        waiting_amp_wake = false;
        hw_silence_outputs();
        k_mutex_unlock(&usonic_lock);
        return;
    }

    if (waiting_amp_wake) {
        waiting_amp_wake = false;
    }

    const usonic_step_t step = cur_seq[cur_idx++];
    hw_set_haptic(step.haptic_pct);
    hw_set_audio(cur_allow_audio ? step.freq_hz : 0U);

    uint16_t dur = step.duration_ms > 0 ? step.duration_ms : 10;
    k_work_reschedule(&usonic_work, K_MSEC(dur));
    k_mutex_unlock(&usonic_lock);
}

static void start_sequence(const usonic_step_t *seq, size_t len, bool force_unmuted) {
    if (!usonic_enabled || seq == NULL || len == 0) {
        return;
    }

    k_mutex_lock(&usonic_lock, K_FOREVER);
    usonic_alert_mode_t mode = g_alert_mode;
    if (!force_unmuted && mode == USONIC_ALERT_SILENT) {
        k_mutex_unlock(&usonic_lock);
        return;
    }

    bool allow_audio = force_unmuted || (mode == USONIC_ALERT_BOTH);
    bool needs_amp = false;
    if (allow_audio) {
        for (size_t i = 0; i < len; i++) {
            if (seq[i].freq_hz > 0) {
                needs_amp = true;
                break;
            }
        }
    }

    cur_seq = seq;
    cur_len = len;
    cur_idx = 0;
    cur_allow_audio = allow_audio;

    if (needs_amp && !amp_powered) {
        hw_set_audio(0);
        amp_set_power(true);
        waiting_amp_wake = true;
        k_work_reschedule(&usonic_work, K_MSEC(AMP_WAKE_MS));
    } else {
        if (!needs_amp) {
            amp_set_power(false);
        }
        waiting_amp_wake = false;
        k_work_reschedule(&usonic_work, K_NO_WAIT);
    }
    k_mutex_unlock(&usonic_lock);
}

int usonic_init(void) {
    if (amp_sd.port && device_is_ready(amp_sd.port)) {
        /* Start with PAM8302AAS firmly in <1 uA shutdown */
        gpio_pin_configure_dt(&amp_sd, GPIO_OUTPUT_INACTIVE);
        amp_powered = false;
    }

    if (haptic_pwm.dev && pwm_is_ready_dt(&haptic_pwm)) {
        pwm_set_dt(&haptic_pwm, HAPTIC_PERIOD_NS, 0);
    } else {
        LOG_WRN("[uSonicSD] PWM1 (haptic) not ready");
    }

    if (audio_pwm.dev && pwm_is_ready_dt(&audio_pwm)) {
        pwm_set_dt(&audio_pwm, PWM_USEC(500), 0);
    } else {
        LOG_WRN("[uSonicSD] PWM2 (audio) not ready");
    }

    usonic_enabled = true;
    LOG_INF("[uSonicSD] Ready (Haptic=D2/PWM1, Audio=D9/PWM2, AMP_SD=NFC1/P0.09)");
    return 0;
}

bool usonic_is_enabled(void) {
    return usonic_enabled;
}

void usonic_set_alert_mode(usonic_alert_mode_t mode) {
    if (mode > USONIC_ALERT_SILENT) {
        mode = USONIC_ALERT_BOTH;
    }
    k_mutex_lock(&usonic_lock, K_FOREVER);
    g_alert_mode = mode;
    k_mutex_unlock(&usonic_lock);
}

usonic_alert_mode_t usonic_get_alert_mode(void) {
    k_mutex_lock(&usonic_lock, K_FOREVER);
    usonic_alert_mode_t m = g_alert_mode;
    k_mutex_unlock(&usonic_lock);
    return m;
}

void usonic_play_pattern(usonic_pattern_t pat) {
    if (!usonic_enabled) {
        return;
    }
    switch (pat) {
    case USONIC_PAT_CLICK:
        start_sequence(pat_click, ARRAY_SIZE(pat_click), false);
        break;
    case USONIC_PAT_NOTIF:
        start_sequence(pat_notif, ARRAY_SIZE(pat_notif), false);
        break;
    case USONIC_PAT_CALL:
        start_sequence(pat_call, ARRAY_SIZE(pat_call), false);
        break;
    case USONIC_PAT_ALARM:
        start_sequence(pat_alarm, ARRAY_SIZE(pat_alarm), false);
        break;
    case USONIC_PAT_FIND:
        start_sequence(pat_find, ARRAY_SIZE(pat_find), false);
        break;
    case USONIC_PAT_TEST:
        start_sequence(pat_test, ARRAY_SIZE(pat_test), true);
        break;
    case USONIC_PAT_TEST_VIBE:
        start_sequence(pat_test_vibe, ARRAY_SIZE(pat_test_vibe), true);
        break;
    default:
        break;
    }
}

void usonic_haptic_pulse(uint16_t duration_ms, uint8_t strength_pct) {
    if (!usonic_enabled || duration_ms == 0 || strength_pct == 0) {
        return;
    }
    k_mutex_lock(&usonic_lock, K_FOREVER);
    single_step_buf[0].freq_hz = 0;
    single_step_buf[0].haptic_pct = strength_pct;
    single_step_buf[0].duration_ms = duration_ms;
    k_mutex_unlock(&usonic_lock);
    start_sequence(single_step_buf, 1, false);
}

void usonic_stop_all(void) {
    if (!usonic_enabled) {
        return;
    }
    k_work_cancel_delayable(&usonic_work);
    k_mutex_lock(&usonic_lock, K_FOREVER);
    cur_seq = NULL;
    cur_len = 0;
    cur_idx = 0;
    waiting_amp_wake = false;
    hw_silence_outputs();
    k_mutex_unlock(&usonic_lock);
}

#ifndef MAX30102_H
#define MAX30102_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAX30102_WAVE_LEN 48U

int  max30102_init(void);
bool max30102_is_present(void);
int  max30102_start(void);
void max30102_stop(void);
bool max30102_is_active(void);
bool max30102_poll(void);
void max30102_get_wave(int8_t out[MAX30102_WAVE_LEN]);

#ifdef __cplusplus
}
#endif

#endif /* MAX30102_H */

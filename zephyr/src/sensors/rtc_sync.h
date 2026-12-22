#ifndef RTC_SYNC_H
#define RTC_SYNC_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

int rtc_sync_init(void);
int rtc_sync_get_time(struct tm *time_out);
int rtc_sync_set_time(const struct tm *time_in);
bool rtc_sync_is_time_trusted(void);

#ifdef __cplusplus
}
#endif

#endif /* RTC_SYNC_H */

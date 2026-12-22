/*
 * sd_media.h - Zero-Static-RAM On-Demand microSD Media & History Reader
 *
 * All FatFS calls execute through flight_log_sd_exec() using the shared /SD:
 * mount and mutex, respecting USB MSC ownership (-EBUSY) and uSonicSD mode (-ENODEV).
 * Strict 8.3 filenames only (CONFIG_FS_FATFS_LFN=n):
 *   - /SD:/DAILY.CSV       -> 7-Day Activity History
 *   - /SD:/PHOTOS/P01.BIN  -> 240x240 Big-Endian RGB565 Photo Album (115,200 B each)
 *   - /SD:/NOTES.TXT       -> Pocket Cards / Travel Notes split on "---" lines
 */
#ifndef SD_MEDIA_H
#define SD_MEDIA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/device.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SD_MEDIA_MAX_DAYS    7U
#define SD_MEDIA_MAX_PHOTOS  16U
#define SD_PHOTO_WIDTH       240U
#define SD_PHOTO_HEIGHT      240U
#define SD_PHOTO_BYTES       (SD_PHOTO_WIDTH * SD_PHOTO_HEIGHT * 2U)

typedef struct {
    uint16_t year;
    uint8_t  mon;   /* 1..12 */
    uint8_t  day;   /* 1..31 */
    uint8_t  wday;  /* 0=Sun..6=Sat */
    uint32_t steps;
    uint32_t goal;
} sd_daily_rec_t;

/*
 * Load up to the latest 7 valid daily summaries from /SD:/DAILY.CSV (oldest -> newest).
 * Deduplicates identical dates (keeping latest row) and skips invalid/fallback zero rows.
 * Returns 0 on success (count_out may be 0 if file is missing), -EBUSY if USB owns SD,
 * or -ENODEV in uSonicSD mode / no SD card.
 */
int sd_media_load_daily_history(sd_daily_rec_t out[SD_MEDIA_MAX_DAYS], uint8_t *count_out);

/*
 * Scan /SD:/PHOTOS for valid 240x240 RGB565 *.BIN files (size == 115,200 B), sorted A-Z.
 * Returns 0 on success (count_out = 0 if folder missing/empty), -EBUSY, or -ENODEV.
 */
int sd_media_list_photos(char names[][13], uint8_t max_n, uint8_t *count_out);

/*
 * Stream /SD:/PHOTOS/<name> directly to disp in 8-row RGB565 strips using a transient
 * 3,840 B k_malloc() buffer (zero static RAM when closed).
 * Stamps minimalist bottom page dots and subtle home-bar hint on rows 215..232.
 * MUST be called from ui_thread AFTER wait_for_lvgl_flush_idle().
 */
int sd_media_draw_photo(const char *name, const struct device *disp,
                        uint8_t cur_idx, uint8_t total_cnt);

/*
 * Load note card `idx` (0-based) from /SD:/NOTES.TXT (cards split on "---" lines).
 * First non-empty line becomes title; subsequent lines become body (ASCII-sanitized).
 * Returns 0 on success (*total_out = total cards; 0 if file missing/empty), -EBUSY, or -ENODEV.
 */
int sd_media_load_note_card(uint8_t idx, char *title, size_t tsz,
                            char *body, size_t bsz, uint8_t *total_out);

#ifdef __cplusplus
}
#endif

#endif /* SD_MEDIA_H */

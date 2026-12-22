/*
 * sd_media.c - Zero-Static-RAM On-Demand microSD Media & History Reader
 */
#include <zephyr/kernel.h>
#include <zephyr/drivers/display.h>
#include <zephyr/fs/fs.h>
#include <zephyr/logging/log.h>
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sd_media.h"
#include "flight_log.h"

LOG_MODULE_REGISTER(sd_media, LOG_LEVEL_INF);

#define DAILY_CSV_PATH  "/SD:/DAILY.CSV"
#define PHOTOS_DIR_PATH "/SD:/PHOTOS"
#define NOTES_TXT_PATH  "/SD:/NOTES.TXT"

#define PHOTO_STRIP_ROWS  8U
#define PHOTO_STRIP_BYTES (SD_PHOTO_WIDTH * PHOTO_STRIP_ROWS * 2U) /* 3840 B */

/* Sakamoto pure-integer day-of-week: 0=Sun..6=Sat */
static uint8_t calc_wday(int y, int m, int d) {
    static const uint8_t t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) {
        y -= 1;
    }
    return (uint8_t)((y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7);
}

/* ============================================================================
 * 1. 7-Day Activity History (/SD:/DAILY.CSV)
 * ============================================================================ */
typedef struct {
    sd_daily_rec_t *out;
    uint8_t count;
} daily_load_ctx_t;

static bool parse_u32_field(const char **p, uint32_t *val_out) {
    const char *s = *p;
    if (!s || !isdigit((unsigned char)*s)) {
        return false;
    }
    uint32_t v = 0;
    while (isdigit((unsigned char)*s)) {
        v = v * 10U + (uint32_t)(*s - '0');
        s++;
    }
    *val_out = v;
    *p = s;
    return true;
}

static void parse_daily_line(const char *line, daily_load_ctx_t *ctx) {
    /* Expected: YYYY-MM-DD,steps,goal,... */
    if (!line || !isdigit((unsigned char)line[0])) {
        return;
    }
    const char *p = line;
    uint32_t y = 0, m = 0, d = 0, steps = 0, goal = 10000;

    if (!parse_u32_field(&p, &y) || *p != '-') return;
    p++;
    if (!parse_u32_field(&p, &m) || *p != '-') return;
    p++;
    if (!parse_u32_field(&p, &d) || *p != ',') return;
    p++;
    if (!parse_u32_field(&p, &steps)) return;
    if (*p == ',') {
        p++;
        if (!parse_u32_field(&p, &goal) || goal == 0U) {
            goal = 10000U;
        }
    }

    if (y < 2020U || y > 2127U || m < 1U || m > 12U || d < 1U || d > 31U) {
        return;
    }
    /* Skip obvious cold-POR fallback 2026-12-01 zero-step row if present */
    if (y == 2026U && m == 12U && d == 1U && steps == 0U) {
        return;
    }

    sd_daily_rec_t rec;
    rec.year  = (uint16_t)y;
    rec.mon   = (uint8_t)m;
    rec.day   = (uint8_t)d;
    rec.wday  = calc_wday((int)y, (int)m, (int)d);
    rec.steps = steps;
    rec.goal  = goal;

    /* Deduplicate identical dates by updating in place with latest row */
    for (uint8_t i = 0; i < ctx->count; i++) {
        if (ctx->out[i].year == rec.year &&
            ctx->out[i].mon  == rec.mon &&
            ctx->out[i].day  == rec.day) {
            ctx->out[i] = rec;
            return;
        }
    }

    if (ctx->count < SD_MEDIA_MAX_DAYS) {
        ctx->out[ctx->count++] = rec;
    } else {
        memmove(&ctx->out[0], &ctx->out[1],
                (SD_MEDIA_MAX_DAYS - 1U) * sizeof(sd_daily_rec_t));
        ctx->out[SD_MEDIA_MAX_DAYS - 1U] = rec;
    }
}

static int daily_load_op(void *vctx) {
    daily_load_ctx_t *ctx = (daily_load_ctx_t *)vctx;
    ctx->count = 0U;

    struct fs_file_t f;
    fs_file_t_init(&f);
    int rc = fs_open(&f, DAILY_CSV_PATH, FS_O_READ);
    if (rc == -ENOENT) {
        return 0; /* File not created yet -> 0 historical days, not an error */
    }
    if (rc != 0) {
        return rc;
    }

    char chunk[128];
    char line[96];
    size_t lpos = 0U;

    while (1) {
        ssize_t n = fs_read(&f, chunk, sizeof(chunk));
        if (n <= 0) {
            break;
        }
        for (ssize_t i = 0; i < n; i++) {
            char c = chunk[i];
            if (c == '\r') {
                continue;
            }
            if (c == '\n') {
                line[lpos] = '\0';
                parse_daily_line(line, ctx);
                lpos = 0U;
            } else if (lpos < sizeof(line) - 1U) {
                line[lpos++] = c;
            }
        }
    }
    if (lpos > 0U) {
        line[lpos] = '\0';
        parse_daily_line(line, ctx);
    }

    (void)fs_close(&f);
    return 0;
}

int sd_media_load_daily_history(sd_daily_rec_t out[SD_MEDIA_MAX_DAYS], uint8_t *count_out) {
    if (!out || !count_out) {
        return -EINVAL;
    }
    *count_out = 0U;
    daily_load_ctx_t ctx = {
        .out = out,
        .count = 0U,
    };
    int rc = flight_log_sd_exec(daily_load_op, &ctx);
    if (rc == 0) {
        *count_out = ctx.count;
    }
    return rc;
}

/* ============================================================================
 * 2. Photo Album Scanner & Direct-to-LCD RGB565 Streamer (/SD:/PHOTOS)
 * ============================================================================ */
typedef struct {
    char (*names)[13];
    uint8_t max_n;
    uint8_t count;
} photo_list_ctx_t;

static bool ends_with_bin(const char *name) {
    size_t len = strlen(name);
    if (len < 5U || len > 12U) {
        return false;
    }
    return (name[len - 4U] == '.' &&
            toupper((unsigned char)name[len - 3U]) == 'B' &&
            toupper((unsigned char)name[len - 2U]) == 'I' &&
            toupper((unsigned char)name[len - 1U]) == 'N');
}

static int photo_list_op(void *vctx) {
    photo_list_ctx_t *ctx = (photo_list_ctx_t *)vctx;
    ctx->count = 0U;

    struct fs_dir_t dir;
    fs_dir_t_init(&dir);
    int rc = fs_opendir(&dir, PHOTOS_DIR_PATH);
    if (rc == -ENOENT) {
        return 0; /* Folder does not exist yet */
    }
    if (rc != 0) {
        return rc;
    }

    struct fs_dirent ent;
    while (ctx->count < ctx->max_n) {
        rc = fs_readdir(&dir, &ent);
        if (rc != 0 || ent.name[0] == '\0') {
            break;
        }
        if (ent.type == FS_DIR_ENTRY_FILE &&
            ent.size == SD_PHOTO_BYTES &&
            ends_with_bin(ent.name)) {
            strncpy(ctx->names[ctx->count], ent.name, 12);
            ctx->names[ctx->count][12] = '\0';
            ctx->count++;
        }
    }
    (void)fs_closedir(&dir);

    /* Insertion sort A-Z for deterministic album order */
    for (uint8_t i = 1U; i < ctx->count; i++) {
        char key[13];
        memcpy(key, ctx->names[i], sizeof(key));
        int j = (int)i - 1;
        while (j >= 0 && strcmp(ctx->names[j], key) > 0) {
            memcpy(ctx->names[j + 1], ctx->names[j], sizeof(key));
            j--;
        }
        memcpy(ctx->names[j + 1], key, sizeof(key));
    }

    return 0;
}

int sd_media_list_photos(char names[][13], uint8_t max_n, uint8_t *count_out) {
    if (!names || max_n == 0U || !count_out) {
        return -EINVAL;
    }
    *count_out = 0U;
    photo_list_ctx_t ctx = {
        .names = names,
        .max_n = max_n,
        .count = 0U,
    };
    int rc = flight_log_sd_exec(photo_list_op, &ctx);
    if (rc == 0) {
        *count_out = ctx.count;
    }
    return rc;
}

typedef struct {
    const char *name;
    const struct device *disp;
    uint8_t cur_idx;
    uint8_t total_cnt;
} photo_draw_ctx_t;

static inline void put_px_be565(uint8_t *strip, uint16_t row_ofs, uint16_t x, uint16_t rgb565) {
    size_t idx = ((size_t)row_ofs * SD_PHOTO_WIDTH + (size_t)x) * 2U;
    strip[idx]     = (uint8_t)(rgb565 >> 8);
    strip[idx + 1] = (uint8_t)(rgb565 & 0xFFU);
}

static inline void darken_px_be565(uint8_t *strip, uint16_t row_ofs, uint16_t x) {
    size_t idx = ((size_t)row_ofs * SD_PHOTO_WIDTH + (size_t)x) * 2U;
    uint16_t c = ((uint16_t)strip[idx] << 8) | (uint16_t)strip[idx + 1];
    /* Fast RGB565 50% darken: mask LSB of each channel before shifting right 1 */
    c = (uint16_t)((c & 0xF7DEU) >> 1);
    strip[idx]     = (uint8_t)(c >> 8);
    strip[idx + 1] = (uint8_t)(c & 0xFFU);
}

static void stamp_photo_overlay(uint8_t *strip, uint16_t y0, uint8_t cur_idx, uint8_t total_cnt) {
    if (y0 + PHOTO_STRIP_ROWS <= 212U || y0 >= 234U) {
        return;
    }

    uint8_t dots = total_cnt;
    if (dots > 9U) dots = 9U;
    int16_t pill_half = (dots > 1U) ? (int16_t)(dots * 5 + 6) : 0;

    for (uint16_t r = 0U; r < PHOTO_STRIP_ROWS; r++) {
        uint16_t y = (uint16_t)(y0 + r);

        /* Subtle translucent dark pill behind page dots (y = 214..224) */
        if (dots > 1U && y >= 214U && y <= 224U) {
            int16_t trim = (y == 214U || y == 224U) ? 3 : ((y == 215U || y == 223U) ? 1 : 0);
            int16_t x1 = (int16_t)(120 - pill_half + trim);
            int16_t x2 = (int16_t)(120 + pill_half - trim);
            if (x1 < 0) x1 = 0;
            if (x2 >= (int16_t)SD_PHOTO_WIDTH) x2 = (int16_t)SD_PHOTO_WIDTH - 1;
            for (int16_t x = x1; x <= x2; x++) {
                darken_px_be565(strip, r, (uint16_t)x);
            }

            /* Crisp 4x4 pagination dots centered at y=219 */
            if (y >= 218U && y <= 221U) {
                uint8_t active_dot = (total_cnt <= 9U)
                                         ? cur_idx
                                         : (uint8_t)(((uint32_t)cur_idx * 9U) / total_cnt);
                int16_t start_x = (int16_t)(120 - ((int16_t)(dots - 1U) * 10) / 2);
                for (uint8_t d = 0U; d < dots; d++) {
                    int16_t cx = (int16_t)(start_x + (int16_t)d * 10);
                    uint16_t col = (d == active_dot) ? 0x073FU /* 0x00E5FF cyan */
                                                     : 0x528AU /* muted slate */;
                    for (int16_t dx = -1; dx <= 2; dx++) {
                        if ((y == 218U || y == 221U) && (dx == -1 || dx == 2)) {
                            continue; /* 1px rounded corners */
                        }
                        int16_t px = (int16_t)(cx + dx);
                        if (px >= 0 && px < (int16_t)SD_PHOTO_WIDTH) {
                            put_px_be565(strip, r, (uint16_t)px, col);
                        }
                    }
                }
            }
        }

        /* Minimalist bottom home-bar exit cue (y = 229..230, x = 104..136) */
        if (y == 229U || y == 230U) {
            for (uint16_t x = 104U; x <= 136U; x++) {
                put_px_be565(strip, r, x, 0x7BEF /* clean silver-gray */);
            }
        }
    }
}

static int photo_draw_op(void *vctx) {
    photo_draw_ctx_t *ctx = (photo_draw_ctx_t *)vctx;
    if (!ctx->name || !ctx->disp || !device_is_ready(ctx->disp)) {
        return -EINVAL;
    }

    uint8_t *strip = k_malloc(PHOTO_STRIP_BYTES);
    if (!strip) {
        LOG_ERR("[SDMedia] k_malloc(%u) failed", PHOTO_STRIP_BYTES);
        return -ENOMEM;
    }

    char path[32];
    snprintf(path, sizeof(path), PHOTOS_DIR_PATH "/%.12s", ctx->name);

    struct fs_file_t f;
    fs_file_t_init(&f);
    int rc = fs_open(&f, path, FS_O_READ);
    if (rc != 0) {
        k_free(strip);
        return rc;
    }

    struct display_buffer_descriptor desc = {
        .buf_size = PHOTO_STRIP_BYTES,
        .width    = SD_PHOTO_WIDTH,
        .height   = PHOTO_STRIP_ROWS,
        .pitch    = SD_PHOTO_WIDTH,
    };

    for (uint16_t y = 0U; y < SD_PHOTO_HEIGHT; y += PHOTO_STRIP_ROWS) {
        size_t got = 0U;
        while (got < PHOTO_STRIP_BYTES) {
            ssize_t n = fs_read(&f, strip + got, PHOTO_STRIP_BYTES - got);
            if (n <= 0) {
                rc = (n < 0) ? (int)n : -EIO;
                break;
            }
            got += (size_t)n;
        }
        if (rc != 0) {
            break;
        }

        stamp_photo_overlay(strip, y, ctx->cur_idx, ctx->total_cnt);

        rc = display_write(ctx->disp, 0, y, &desc, strip);
        if (rc != 0) {
            LOG_ERR("[SDMedia] display_write y=%u failed (%d)", y, rc);
            break;
        }

        if ((y % 80U) == 0U) {
            flight_log_wdt_feed();
        }
    }

    (void)fs_close(&f);
    k_free(strip);
    return rc;
}

int sd_media_draw_photo(const char *name, const struct device *disp,
                        uint8_t cur_idx, uint8_t total_cnt) {
    photo_draw_ctx_t ctx = {
        .name = name,
        .disp = disp,
        .cur_idx = cur_idx,
        .total_cnt = total_cnt,
    };
    return flight_log_sd_exec(photo_draw_op, &ctx);
}

/* ============================================================================
 * 3. Pocket Cards / Travel Notes Reader (/SD:/NOTES.TXT)
 * ============================================================================ */
typedef struct {
    uint8_t target_idx;
    char   *title;
    size_t  tsz;
    char   *body;
    size_t  bsz;
    uint8_t total;
    /* Streaming parse state */
    bool    card_has_content;
    bool    card_has_title;
    size_t  body_len;
} note_load_ctx_t;

static bool is_card_separator(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    int dashes = 0;
    while (*s == '-') {
        dashes++;
        s++;
    }
    while (*s == ' ' || *s == '\t') s++;
    return (dashes >= 3 && *s == '\0');
}

static void trim_trailing_ws(char *s) {
    size_t len = strlen(s);
    while (len > 0U && (s[len - 1U] == ' ' || s[len - 1U] == '\t' || s[len - 1U] == '\n')) {
        s[--len] = '\0';
    }
}

static void handle_note_line(char *raw, note_load_ctx_t *ctx) {
    /* Strip leading spaces on title/separator check, sanitize to printable ASCII */
    char clean[128];
    size_t out_i = 0U;
    for (size_t i = 0U; raw[i] != '\0' && out_i < sizeof(clean) - 1U; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (c == '\t') {
            clean[out_i++] = ' ';
        } else if (c >= 0x20U && c <= 0x7EU) {
            clean[out_i++] = (char)c;
        }
    }
    clean[out_i] = '\0';
    trim_trailing_ws(clean);

    if (is_card_separator(clean)) {
        if (ctx->card_has_content) {
            ctx->total++;
            ctx->card_has_content = false;
            ctx->card_has_title = false;
        }
        return;
    }

    const char *p = clean;
    while (*p == ' ') p++;
    if (*p == '\0') {
        /* Blank line: ignore before title or at start of body; preserve paragraph break inside body */
        if (ctx->card_has_title && ctx->total == ctx->target_idx &&
            ctx->body_len > 0U && ctx->body_len + 1U < ctx->bsz &&
            ctx->body[ctx->body_len - 1U] != '\n') {
            ctx->body[ctx->body_len++] = '\n';
            ctx->body[ctx->body_len] = '\0';
        }
        return;
    }

    ctx->card_has_content = true;

    if (!ctx->card_has_title) {
        ctx->card_has_title = true;
        if (ctx->total == ctx->target_idx && ctx->title && ctx->tsz > 1U) {
            strncpy(ctx->title, p, ctx->tsz - 1U);
            ctx->title[ctx->tsz - 1U] = '\0';
        }
        return;
    }

    if (ctx->total == ctx->target_idx && ctx->body && ctx->bsz > 1U) {
        if (ctx->body_len > 0U && ctx->body_len + 1U < ctx->bsz) {
            ctx->body[ctx->body_len++] = '\n';
        }
        size_t plen = strlen(p);
        size_t avail = (ctx->bsz - 1U) - ctx->body_len;
        if (plen > avail) {
            plen = avail;
        }
        if (plen > 0U) {
            memcpy(ctx->body + ctx->body_len, p, plen);
            ctx->body_len += plen;
        }
        ctx->body[ctx->body_len] = '\0';
    }
}

static int note_load_op(void *vctx) {
    note_load_ctx_t *ctx = (note_load_ctx_t *)vctx;
    ctx->total = 0U;
    ctx->card_has_content = false;
    ctx->card_has_title = false;
    ctx->body_len = 0U;
    if (ctx->title && ctx->tsz > 0U) ctx->title[0] = '\0';
    if (ctx->body && ctx->bsz > 0U)  ctx->body[0]  = '\0';

    struct fs_file_t f;
    fs_file_t_init(&f);
    int rc = fs_open(&f, NOTES_TXT_PATH, FS_O_READ);
    if (rc == -ENOENT) {
        return 0; /* File not created yet */
    }
    if (rc != 0) {
        return rc;
    }

    char chunk[128];
    char line[128];
    size_t lpos = 0U;

    while (1) {
        ssize_t n = fs_read(&f, chunk, sizeof(chunk));
        if (n <= 0) {
            break;
        }
        for (ssize_t i = 0; i < n; i++) {
            char c = chunk[i];
            if (c == '\r') {
                continue;
            }
            if (c == '\n') {
                line[lpos] = '\0';
                handle_note_line(line, ctx);
                lpos = 0U;
            } else if (lpos < sizeof(line) - 1U) {
                line[lpos++] = c;
            }
        }
    }
    if (lpos > 0U) {
        line[lpos] = '\0';
        handle_note_line(line, ctx);
    }
    if (ctx->card_has_content) {
        ctx->total++;
    }
    if (ctx->body && ctx->bsz > 0U) {
        trim_trailing_ws(ctx->body);
    }

    (void)fs_close(&f);
    return 0;
}

int sd_media_load_note_card(uint8_t idx, char *title, size_t tsz,
                            char *body, size_t bsz, uint8_t *total_out) {
    if (!title || !body || !total_out) {
        return -EINVAL;
    }
    *total_out = 0U;
    note_load_ctx_t ctx = {
        .target_idx = idx,
        .title = title,
        .tsz = tsz,
        .body = body,
        .bsz = bsz,
    };
    int rc = flight_log_sd_exec(note_load_op, &ctx);
    if (rc == 0) {
        *total_out = ctx.total;
    }
    return rc;
}

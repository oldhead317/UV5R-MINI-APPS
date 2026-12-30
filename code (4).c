/*
 * dvd.c - Bouncing "UV5R MINI" DVD-style Screensaver
 * Target: Baofeng UV-5R Mini (Open-UV5R-Mini firmware)
 * Freestanding C: no <string.h>, no memcpy/memset, no printf, no floats.
 */

#include "app/userapp.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define SCR_W 128
#define SCR_H 128
#define BOX_W 48   /* "UV5R" = 4 chars * 12 px (scale 2) */
#define BOX_H 32   /* 2 lines * 16 px (scale 2) */
#define MAX_X (SCR_W - BOX_W) /* 80 */
#define MAX_Y (SCR_H - BOX_H) /* 96 */

static const uint16_t k_day_cols[7] = {
    RGB565(255, 70, 70),
    RGB565(255, 190, 40),
    RGB565(90, 240, 110),
    RGB565(70, 210, 255),
    RGB565(120, 130, 255),
    RGB565(240, 95, 255),
    RGB565(255, 255, 255)
};

static const uint16_t k_nv_cols[4] = {
    RGB565(255, 50, 50),
    RGB565(255, 110, 40),
    RGB565(210, 30, 30),
    RGB565(255, 150, 70)
};

static const uint16_t k_flash_day[6] = {
    RGB565(255, 255, 255),
    RGB565(255, 70, 70),
    RGB565(255, 220, 40),
    RGB565(60, 255, 120),
    RGB565(60, 180, 255),
    RGB565(230, 80, 255)
};

static const uint16_t k_flash_nv[4] = {
    RGB565(180, 0, 0),
    RGB565(0, 0, 0),
    RGB565(255, 60, 0),
    RGB565(80, 0, 0)
};

static const uint32_t k_speeds[3] = { 45u, 25u, 12u };

static int s_x;
static int s_y;
static int s_vx;
static int s_vy;
static int s_col_idx;
static int s_speed_idx;
static int s_red_nv;
static int s_dirty;

static uint32_t s_next_ms;
static uint32_t s_flash_until;
static uint32_t s_flash_next;
static int      s_flash_idx;
static int      s_flashing;

static void next_color(void)
{
    int count = s_red_nv ? 4 : 7;
    s_col_idx = (s_col_idx + 1) % count;
}

static uint16_t current_fg(void)
{
    return s_red_nv ? k_nv_cols[s_col_idx % 4] : k_day_cols[s_col_idx % 7];
}

static void draw_frame(uint16_t bg, uint16_t fg)
{
    ST7735S_FillRect(0, 0, SCR_W, SCR_H, bg);
    UI_PrintString("UV5R", (uint8_t)s_x, (uint8_t)s_y, fg, bg, 2);
    UI_PrintString("MINI", (uint8_t)s_x, (uint8_t)(s_y + 16), fg, bg, 2);
}

static void enter(void)
{
    s_x           = 16;   /* Start so (s_x - s_y) % gcd(80, 96) == 0 */
    s_y           = 0;
    s_vx          = 1;
    s_vy          = 1;
    s_col_idx     = 0;
    s_speed_idx   = 1;    /* Medium (25 ms/step) */
    s_flashing    = 0;
    s_flash_idx   = 0;
    s_flash_until = 0u;
    s_flash_next  = 0u;
    s_next_ms     = gAppsUptimeMs + k_speeds[s_speed_idx];
    s_dirty       = 1;
}

static AppsResult_t key(KEY_Code_t k)
{
    if (k == KEY_ACT_EXIT) {
        return APPS_EXIT;
    }
    if (k == KEY_STAR) {
        s_red_nv  = s_red_nv ? 0 : 1;
        s_col_idx = 0;
        s_dirty   = 1;
    } else if (k == KEY_ACT_UP && s_speed_idx < 2) {
        s_speed_idx++;
    } else if (k == KEY_ACT_DOWN && s_speed_idx > 0) {
        s_speed_idx--;
    }
    return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
    uint32_t now = gAppsUptimeMs;

    if (s_flashing) {
        if ((int32_t)(now - s_flash_until) >= 0) {
            s_flashing = 0;
            next_color();
            s_next_ms  = now + k_speeds[s_speed_idx];
            s_dirty    = 1;
        } else if ((int32_t)(now - s_flash_next) >= 0) {
            s_flash_next = now + 90u;
            s_flash_idx++;
            s_dirty = 1;
        }
    } else if ((int32_t)(now - s_next_ms) >= 0) {
        s_next_ms = now + k_speeds[s_speed_idx];
        int hit_x = 0;
        int hit_y = 0;

        s_x += s_vx;
        s_y += s_vy;

        if (s_x <= 0) {
            s_x   = 0;
            s_vx  = 1;
            hit_x = 1;
        } else if (s_x >= MAX_X) {
            s_x   = MAX_X;
            s_vx  = -1;
            hit_x = 1;
        }

        if (s_y <= 0) {
            s_y   = 0;
            s_vy  = 1;
            hit_y = 1;
        } else if (s_y >= MAX_Y) {
            s_y   = MAX_Y;
            s_vy  = -1;
            hit_y = 1;
        }

        if (hit_x && hit_y) {
            s_flashing    = 1;
            s_flash_idx   = 0;
            s_flash_until = now + 3000u;
            s_flash_next  = now + 90u;
        } else if (hit_x || hit_y) {
            next_color();
        }
        s_dirty = 1;
    }

    if (full || s_dirty) {
        if (s_flashing) {
            uint16_t fbg = s_red_nv ? k_flash_nv[s_flash_idx % 4]
                                    : k_flash_day[s_flash_idx % 6];
            uint16_t ffg = s_red_nv ? RGB565(255, 190, 120)
                                    : RGB565(0, 0, 0);
            if (!s_red_nv && (s_flash_idx % 6) == 1) {
                ffg = RGB565(255, 255, 255);
            }
            draw_frame(fbg, ffg);
        } else {
            draw_frame(RGB565(0, 0, 0), current_fg());
        }
        s_dirty = 0;
    }

    return APPS_STAY;
}

static void leave(void)
{
}

USER_APP("DVD", enter, key, tick, leave, "BOUNCING LOGO SCREENSAVER");

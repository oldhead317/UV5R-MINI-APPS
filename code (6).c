/*
 * radiobot.c - Animated Virtual Radio Pet ("RADBOT")
 * Target: Baofeng UV-5R Mini (Open-UV5R-Mini firmware)
 * Freestanding C: no <string.h>, no memcpy/memset, no printf, no floats.
 */

#include "app/userapp.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define APP_VERSION       "1.0"
#define STORE_KEY         0x52424F54u /* "RBOT" */
#define STORE_MAGIC       0x50455431u /* "PET1" */
#define STORE_COOLDOWN_MS 5000u

enum {
    MOOD_IDLE = 0,
    MOOD_RX,
    MOOD_TX,
    MOOD_HAPPY,
    MOOD_SLEEP,
    MOOD_LOW
};

typedef struct {
    uint32_t magic;
    uint32_t rx_count;
    uint32_t tx_count;
    uint32_t xp;
    uint16_t level;
    uint8_t  happy;
    uint8_t  charge;
} BotSave_t;

typedef struct {
    uint16_t bg, bar, body, body_hi, visor, eye, text, dim, accent, warn;
} Pal_t;

static Pal_t get_pal(bool nv)
{
    Pal_t p;
    if (nv) {
        p.bg      = RGB565(0, 0, 0);
        p.bar     = RGB565(56, 0, 0);
        p.body    = RGB565(96, 18, 18);
        p.body_hi = RGB565(150, 32, 32);
        p.visor   = RGB565(24, 0, 0);
        p.eye     = RGB565(255, 88, 72);
        p.text    = RGB565(255, 68, 68);
        p.dim     = RGB565(145, 28, 28);
        p.accent  = RGB565(255, 130, 90);
        p.warn    = RGB565(255, 180, 90);
    } else {
        p.bg      = RGB565(10, 14, 18);
        p.bar     = RGB565(34, 46, 56);
        p.body    = RGB565(190, 165, 42);
        p.body_hi = RGB565(235, 210, 82);
        p.visor   = RGB565(16, 26, 32);
        p.eye     = RGB565(96, 240, 210);
        p.text    = RGB565(236, 242, 232);
        p.dim     = RGB565(132, 148, 158);
        p.accent  = RGB565(120, 232, 136);
        p.warn    = RGB565(255, 198, 72);
    }
    return p;
}

/* --- Freestanding helpers --- */
static void c_zero(void *dst, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    while (n-- > 0) { *d++ = 0; }
}

static void c_cpy(char *dst, const char *src, size_t max_n)
{
    size_t i = 0;
    while (i + 1 < max_n && src[i] != '\0') { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static char *c_add(char *o, const char *s)
{
    while (*s != '\0') { *o++ = *s++; }
    *o = '\0';
    return o;
}

static char *c_u32(char *o, uint32_t v)
{
    char t[11];
    int n = 0;
    if (v == 0u) { *o++ = '0'; *o = '\0'; return o; }
    while (v > 0u && n < 10) { t[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n > 0) { *o++ = t[--n]; }
    *o = '\0';
    return o;
}

static char *c_i32(char *o, int32_t v)
{
    if (v < 0) { *o++ = '-'; v = -v; }
    return c_u32(o, (uint32_t)v);
}

/* --- State --- */
static const StorageFeature_t *s_api;
static BotSave_t s_sv;
static uint8_t   s_save_dirty;
static uint32_t  s_last_save_ms;

static uint8_t   s_red_nv;
static uint8_t   s_show_stats;
static uint8_t   s_sleeping;
static uint8_t   s_prev_sq;
static uint8_t   s_mood;
static uint8_t   s_frame;
static uint8_t   s_dirty;
static uint32_t  s_mood_until_ms;
static uint32_t  s_anim_ms;
static uint32_t  s_decay_ms;
static uint32_t  s_sq_ms;
static char      s_msg[22];

/* --- Persistence --- */
static void flush_save(uint32_t now, bool force)
{
    if (!s_save_dirty || !s_api) { return; }
    if (!force && s_last_save_ms != 0u && (now - s_last_save_ms) < STORE_COOLDOWN_MS) { return; }
    s_sv.magic = STORE_MAGIC;
    s_api->save(STORE_KEY, &s_sv, sizeof(s_sv));
    s_save_dirty   = 0;
    s_last_save_ms = now;
}

static uint32_t xp_need(uint16_t lv)
{
    return (uint32_t)lv * 50u;
}

static void add_xp(uint32_t gain, uint32_t now)
{
    s_sv.xp += gain;
    if (s_sv.xp >= xp_need(s_sv.level)) {
        s_sv.xp -= xp_need(s_sv.level);
        s_sv.level++;
        s_sv.happy  = 100;
        s_sv.charge = 100;
        c_cpy(s_msg, "LEVEL UP! FULL PWR", sizeof(s_msg));
        s_save_dirty = 1;
        flush_save(now, false);
    }
}

static void clamp_add(uint8_t *v, int delta)
{
    int n = (int)(*v) + delta;
    if (n < 0) { n = 0; }
    if (n > 100) { n = 100; }
    *v = (uint8_t)n;
}

static void set_mood(uint8_t m, uint32_t dur_ms, const char *msg, uint32_t now)
{
    s_mood = m;
    s_mood_until_ms = now + dur_ms;
    c_cpy(s_msg, msg, sizeof(s_msg));
    s_dirty = 1;
}

/* --- Drawing --- */
static void draw_bar(const char *l, const char *r, const Pal_t *p)
{
    ST7735S_FillRect(0, 0, 128, 12, p->bar);
    UI_PrintString(l, 2, 2, p->text, p->bar, 1);
    if (r[0] != '\0') {
        int len = 0;
        while (r[len] != '\0') { len++; }
        int x = 126 - len * 6;
        UI_PrintString(r, (uint8_t)(x < 2 ? 2 : x), 2, p->accent, p->bar, 1);
    }
}

static void draw_meter(uint8_t x, uint8_t y, const char *lbl, uint8_t val, const Pal_t *p)
{
    UI_PrintString(lbl, x, y, p->dim, p->bg, 1);
    ST7735S_FillRect((uint8_t)(x + 24), (uint8_t)(y + 1), 34, 6, p->bar);
    uint8_t fw = (uint8_t)(((uint32_t)val * 34u) / 100u);
    if (fw > 0) {
        uint16_t c = (val < 25) ? p->warn : p->accent;
        ST7735S_FillRect((uint8_t)(x + 24), (uint8_t)(y + 1), fw, 6, c);
    }
}

static void draw_bot(const Pal_t *p)
{
    uint8_t bob = (s_mood == MOOD_SLEEP) ? 1 : (uint8_t)(s_frame & 1);
    uint8_t by = (uint8_t)(34 + bob);

    /* Antenna + tip */
    int ax_off = 0;
    if (s_mood == MOOD_RX || s_mood == MOOD_TX || s_mood == MOOD_HAPPY) {
        ax_off = (s_frame & 1) ? 2 : -2;
    }
    ST7735S_FillRect((uint8_t)(62 + ax_off), (uint8_t)(by - 14), 4, 14, p->dim);
    uint16_t tip_c = (s_mood == MOOD_RX || s_mood == MOOD_TX) ? p->warn :
                     ((s_frame & 1) ? p->accent : p->body_hi);
    ST7735S_FillRect((uint8_t)(61 + ax_off), (uint8_t)(by - 17), 6, 4, tip_c);

    /* Signal waves on RX / TX */
    if (s_mood == MOOD_RX || s_mood == MOOD_TX) {
        uint16_t wc = (s_mood == MOOD_RX) ? p->accent : p->warn;
        if (s_frame & 1) {
            ST7735S_FillRect(48, (uint8_t)(by - 16), 3, 6, wc);
            ST7735S_FillRect(77, (uint8_t)(by - 16), 3, 6, wc);
        } else {
            ST7735S_FillRect(42, (uint8_t)(by - 18), 3, 10, wc);
            ST7735S_FillRect(83, (uint8_t)(by - 18), 3, 10, wc);
        }
    }

    /* Rounded chassis */
    ST7735S_FillRect(40, by, 48, 36, p->body);
    ST7735S_FillRect(38, (uint8_t)(by + 2), 52, 32, p->body);
    ST7735S_FillRect(42, (uint8_t)(by + 1), 44, 3, p->body_hi);

    /* Arms (raise when excited) */
    uint8_t ay = (s_mood == MOOD_RX || s_mood == MOOD_TX || s_mood == MOOD_HAPPY)
                     ? (uint8_t)(by + 8 - (s_frame & 1) * 4)
                     : (uint8_t)(by + 14);
    ST7735S_FillRect(31, ay, 7, 10, p->dim);
    ST7735S_FillRect(90, ay, 7, 10, p->dim);

    /* Feet */
    ST7735S_FillRect(46, (uint8_t)(by + 36), 12, 6, p->bar);
    ST7735S_FillRect(70, (uint8_t)(by + 36), 12, 6, p->bar);

    /* Visor */
    ST7735S_FillRect(45, (uint8_t)(by + 7), 38, 17, p->visor);

    /* Expressive visor eyes */
    if (s_mood == MOOD_SLEEP) {
        ST7735S_FillRect(51, (uint8_t)(by + 15), 8, 2, p->dim);
        ST7735S_FillRect(69, (uint8_t)(by + 15), 8, 2, p->dim);
        UI_PrintString((s_frame & 1) ? "Z" : "ZZ", 92, (uint8_t)(by - 4), p->dim, p->bg, 1);
    } else if (s_mood == MOOD_RX) {
        ST7735S_FillRect(50, (uint8_t)(by + 10), 9, 9, p->accent);
        ST7735S_FillRect(69, (uint8_t)(by + 10), 9, 9, p->accent);
        ST7735S_FillRect(53, (uint8_t)(by + 13), 3, 3, p->visor);
        ST7735S_FillRect(72, (uint8_t)(by + 13), 3, 3, p->visor);
    } else if (s_mood == MOOD_TX) {
        ST7735S_FillRect(51, (uint8_t)(by + 10), 8, 4, p->warn);
        ST7735S_FillRect(69, (uint8_t)(by + 10), 8, 4, p->warn);
        ST7735S_FillRect(55, (uint8_t)(by + 18), 18, (uint8_t)(2 + (s_frame & 1) * 2), p->warn);
    } else if (s_mood == MOOD_HAPPY) {
        ST7735S_FillRect(51, (uint8_t)(by + 13), 8, 2, p->eye);
        ST7735S_FillRect(52, (uint8_t)(by + 11), 6, 2, p->eye);
        ST7735S_FillRect(69, (uint8_t)(by + 13), 8, 2, p->eye);
        ST7735S_FillRect(70, (uint8_t)(by + 11), 6, 2, p->eye);
    } else if (s_mood == MOOD_LOW) {
        ST7735S_FillRect(51, (uint8_t)(by + 13), 8, 4, p->warn);
        ST7735S_FillRect(69, (uint8_t)(by + 13), 8, 4, p->warn);
        ST7735S_FillRect(58, (uint8_t)(by + 20), 12, 2, p->warn);
    } else {
        /* Idle with occasional blink */
        if ((s_frame % 7) == 0) {
            ST7735S_FillRect(51, (uint8_t)(by + 15), 8, 2, p->eye);
            ST7735S_FillRect(69, (uint8_t)(by + 15), 8, 2, p->eye);
        } else {
            ST7735S_FillRect(52, (uint8_t)(by + 11), 6, 8, p->eye);
            ST7735S_FillRect(70, (uint8_t)(by + 11), 6, 8, p->eye);
        }
    }

    /* Speaker grille strip */
    ST7735S_FillRect(49, (uint8_t)(by + 27), 30, 2, p->visor);
    ST7735S_FillRect(49, (uint8_t)(by + 31), 30, 2, p->visor);
}

static void draw_screen(const Pal_t *p)
{
    char b[24];
    char *o;
    ST7735S_FillRect(0, 0, 128, 128, p->bg);

    o = c_add(b, "LV");
    c_u32(o, s_sv.level);
    draw_bar("RADBOT", b, p);

    if (s_show_stats) {
        char fb[12];
        int32_t dbm = (int32_t)RADIO_Rssi() / 2 - 160;
        o = c_add(b, "LEVEL: "); c_u32(o, s_sv.level); UI_PrintString(b, 6, 20, p->accent, p->bg, 1);
        o = c_add(b, "XP:    "); o = c_u32(o, s_sv.xp);
        o = c_add(o, "/"); c_u32(o, xp_need(s_sv.level));
        UI_PrintString(b, 6, 32, p->text, p->bg, 1);
        o = c_add(b, "RX HITS: "); c_u32(o, s_sv.rx_count); UI_PrintString(b, 6, 46, p->text, p->bg, 1);
        o = c_add(b, "TX PING: "); c_u32(o, s_sv.tx_count); UI_PrintString(b, 6, 58, p->warn, p->bg, 1);
        APPS_FormatMhz(fb, gVfo.freq);
        o = c_add(b, "VFO: "); c_add(o, fb); UI_PrintString(b, 6, 74, p->dim, p->bg, 1);
        o = c_add(b, "RSSI: "); o = c_i32(o, dbm); c_add(o, " DBM");
        UI_PrintString(b, 6, 86, p->dim, p->bg, 1);
        ST7735S_FillRect(0, 117, 128, 11, p->bar);
        UI_PrintString("5:BACK  *:NV  EX:SV", 2, 119, p->text, p->bar, 1);
        return;
    }

    draw_bot(p);

    UI_PrintString(s_msg, 4, 82, (s_mood == MOOD_RX || s_mood == MOOD_TX) ? p->warn : p->accent, p->bg, 1);
    draw_meter(2, 95, "CHG", s_sv.charge, p);
    draw_meter(66, 95, "HAP", s_sv.happy, p);

    o = c_add(b, "RX:"); o = c_u32(o, s_sv.rx_count);
    o = c_add(o, " TX:"); o = c_u32(o, s_sv.tx_count);
    UI_PrintString(b, 4, 106, p->dim, p->bg, 1);

    ST7735S_FillRect(0, 117, 128, 11, p->bar);
    UI_PrintString("1FD 2PL 3SL 4TX 5ST", 2, 119, p->text, p->bar, 1);
}

/* --- USER_APP_RX callbacks --- */
static void enter(void)
{
    s_api = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
    c_zero(&s_sv, sizeof(s_sv));

    if (s_api &&
        (uint32_t)s_api->load(STORE_KEY, &s_sv, sizeof(s_sv)) == (uint32_t)sizeof(s_sv) &&
        s_sv.magic == STORE_MAGIC && s_sv.level > 0) {
        /* Loaded existing pet */
    } else {
        c_zero(&s_sv, sizeof(s_sv));
        s_sv.magic  = STORE_MAGIC;
        s_sv.level  = 1;
        s_sv.happy  = 75;
        s_sv.charge = 80;
    }

    s_save_dirty    = 0;
    s_last_save_ms  = 0u;
    s_show_stats    = 0;
    s_sleeping      = 0;
    s_prev_sq       = RADIO_Carrier() ? 1 : 0;
    s_mood          = (s_sv.charge < 25) ? MOOD_LOW : MOOD_IDLE;
    s_mood_until_ms = 0u;
    s_frame         = 0;
    s_anim_ms       = gAppsUptimeMs + 420u;
    s_decay_ms      = gAppsUptimeMs + 45000u;
    s_sq_ms         = gAppsUptimeMs + 100u;
    c_cpy(s_msg, "LISTENING...", sizeof(s_msg));
    s_dirty         = 1;
}

static AppsResult_t key(KEY_Code_t k)
{
    uint32_t now = gAppsUptimeMs;

    if (k == KEY_STAR) {
        s_red_nv = s_red_nv ? 0 : 1;
        s_dirty  = 1;
        return APPS_STAY;
    }
    if (k == KEY_ACT_EXIT) {
        s_save_dirty = 1;
        flush_save(now, true);
        return APPS_EXIT;
    }
    if (k == KEY_5) {
        s_show_stats = s_show_stats ? 0 : 1;
        s_dirty      = 1;
        return APPS_STAY;
    }
    if (s_show_stats) {
        return APPS_STAY;
    }

    if (k == KEY_1) {
        s_sleeping = 0;
        clamp_add(&s_sv.charge, 20);
        clamp_add(&s_sv.happy, 4);
        add_xp(2u, now);
        set_mood(MOOD_HAPPY, 1800u, "CHARGED! +20 CHG", now);
    } else if (k == KEY_2) {
        s_sleeping = 0;
        clamp_add(&s_sv.happy, 18);
        clamp_add(&s_sv.charge, -4);
        add_xp(3u, now);
        set_mood(MOOD_HAPPY, 2000u, "PLAYING! +18 HAP", now);
    } else if (k == KEY_3) {
        s_sleeping = s_sleeping ? 0 : 1;
        if (s_sleeping) {
            set_mood(MOOD_SLEEP, 0u, "Zzz... SLEEP MODE", now);
        } else {
            set_mood(MOOD_IDLE, 0u, "AWAKE & READY!", now);
        }
    } else if (k == KEY_4) {
        s_sleeping = 0;
        s_sv.tx_count++;
        clamp_add(&s_sv.happy, 8);
        add_xp(10u, now);
        set_mood(MOOD_TX, 2200u, "TX PING! +10 XP", now);
        s_save_dirty = 1;
        flush_save(now, false);
    }

    s_dirty = 1;
    return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
    uint32_t now = gAppsUptimeMs;
    flush_save(now, false);

    /* Live squelch-break detection (~100 ms poll) */
    if ((int32_t)(now - s_sq_ms) >= 0) {
        s_sq_ms = now + 100u;
        uint8_t sq = RADIO_Carrier() ? 1 : 0;
        if (sq && !s_prev_sq) {
            s_sleeping = 0;
            s_sv.rx_count++;
            clamp_add(&s_sv.charge, 6);
            clamp_add(&s_sv.happy, 8);
            add_xp(8u, now);
            const char *rxm = (Random(2u) == 0u) ? "RX DETECTED! +8 XP" : "YUM SIGNAL! +8 XP";
            set_mood(MOOD_RX, 2400u, rxm, now);
            s_save_dirty = 1;
            flush_save(now, false);
        }
        s_prev_sq = sq;
    }

    /* Gentle decay every 45 s */
    if ((int32_t)(now - s_decay_ms) >= 0) {
        s_decay_ms = now + 45000u;
        clamp_add(&s_sv.charge, s_sleeping ? 1 : -2);
        clamp_add(&s_sv.happy, s_sleeping ? 0 : -1);
        s_dirty = 1;
    }

    /* Mood expiry back to idle / sleep / low */
    if (s_mood != MOOD_SLEEP && s_mood_until_ms != 0u && (int32_t)(now - s_mood_until_ms) >= 0) {
        s_mood_until_ms = 0u;
        s_mood = (s_sv.charge < 25) ? MOOD_LOW : MOOD_IDLE;
        c_cpy(s_msg, (s_mood == MOOD_LOW) ? "NEED CHARGE!" : "LISTENING...", sizeof(s_msg));
        s_dirty = 1;
    }

    /* Animation frame step */
    if ((int32_t)(now - s_anim_ms) >= 0) {
        s_anim_ms = now + ((s_mood == MOOD_RX || s_mood == MOOD_TX) ? 180u : 450u);
        s_frame++;
        s_dirty = 1;
    }

    if (full || s_dirty) {
        Pal_t p = get_pal(s_red_nv != 0);
        draw_screen(&p);
        s_dirty = 0;
    }
    return APPS_STAY;
}

static void leave(void)
{
    s_save_dirty = 1;
    flush_save(gAppsUptimeMs, true);
}

USER_APP_RX("RADBOT", enter, key, tick, leave, "RADIO PET GAME");

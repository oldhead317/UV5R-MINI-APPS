/*
 * indy500.c — 2026 Indy 500 Scanner & Priority Dual-Watch v1.1 ("INDY500")
 * Target: Baofeng UV-5R Mini (Open-UV5R-Mini firmware)
 * Note: 2026 pre-populated frequencies; teams can shift channels in May.
 * Freestanding C: no <string.h>, no memcpy/memset, no printf, no floats.
 */

#include "app/userapp.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define APP_VERSION       "1.1"
#define STORE_KEY         0x494E4459u /* "INDY" */
#define STORE_MAGIC       0x32303237u /* "2027" (v1.1 layout with 4 presets) */
#define STORE_COOLDOWN_MS 5000u

#define DW_POLL_MS        400u
#define CAR_POLL_MS       100u
#define CAR_HANG_MS       1800u
#define STE_MUTE_MS       150u
#define BL_TIMEOUT_MS     10000u
#define CAR_SQ_DBM        (-105)
#define CAR_COUNT         33
#define ANN_COUNT         4
#define FAV_COUNT         4

typedef struct {
    const char *num;
    const char *name;
    uint32_t    pri;
    uint32_t    bkup;
} Car_t;

typedef struct {
    const char *name;
    uint32_t    freq;
} Ann_t;

/* 2026 IndyCar / Indy 500 public scanner listings (10 Hz units) */
static const Car_t k_cars[CAR_COUNT] = {
    { "#2",  "NEWGARDEN",   46492500u, 46960000u },
    { "#3",  "MCLAUGHLIN",  46682500u, 46467500u },
    { "#4",  "COLLET",      46301250u, 46768750u },
    { "#5",  "OWARD",       46060000u, 46943750u },
    { "#06", "CASTRONEVES", 46033750u, 45676250u },
    { "#6",  "SIEGEL",      46066250u, 46382500u },
    { "#7",  "LUNDGAARD",   46076250u, 45985000u },
    { "#8",  "SIMPSON",     45702500u, 46111250u },
    { "#9",  "DIXON",       45658750u, 46118750u },
    { "#10", "PALOU",       46698750u, 46403750u },
    { "#11", "LEGGE",       46010000u, 46797500u },
    { "#12", "MALUKAS",     46621250u, 46460000u },
    { "#14", "FERRUCCI",    46707500u, 45891250u },
    { "#15", "RAHAL",       46691250u, 46902500u },
    { "#18", "GROSJEAN",    46720000u, 46993750u },
    { "#19", "HAUGER",      46360000u, 46493750u },
    { "#20", "ROSSI",       46907500u, 45432500u },
    { "#21", "RASMUSSEN",   46977500u, 46596250u },
    { "#23", "DALY",        45337500u, 45837500u },
    { "#24", "HARVEY",      46101250u, 46601250u },
    { "#26", "POWER",       46430000u, 46321250u },
    { "#27", "KIRKWOOD",    46848750u, 46788750u },
    { "#28", "ERICSSON",    46930000u, 46975000u },
    { "#31", "HUNTER-REAY", 46045000u, 45613750u },
    { "#33", "CARPENTER",   46771250u, 46503750u },
    { "#45", "FOSTER",      46631250u, 46783750u },
    { "#47", "SCHUMACHER",  46826250u, 46920000u },
    { "#51", "ABEL",        46723750u, 45372500u },
    { "#60", "ROSENQVIST",  46108750u, 45450000u },
    { "#66", "ARMSTRONG",   45276250u, 46172500u },
    { "#75", "SATO",        46042500u, 45717500u },
    { "#76", "VEEKAY",      45810000u, 46807500u },
    { "#77", "ROBB",        45965000u, 45465000u }
};

static const Ann_t k_ann[ANN_COUNT] = {
    { "INDY RADIO",  45075000u },
    { "IMS PA PRI",  45072500u },
    { "IMS RADIO 1", 45400000u },
    { "RACE CTRL 1", 46882500u }
};

typedef struct {
    uint32_t magic;
    uint8_t  car_idx;
    uint8_t  ann_idx;
    uint8_t  backup;
    uint8_t  dw_on;
    uint8_t  solo_car;
    uint8_t  fav[FAV_COUNT];
    uint8_t  pad[3];
} IndySave_t;

typedef struct {
    uint16_t bg, bar, bar_tx, text, dim, accent, warn, live, line, pill;
} Pal_t;

/* Default Daylight = high-contrast matte cream / dark ink for direct sun */
static Pal_t get_pal(bool nv)
{
    Pal_t p;
    if (nv) {
        p.bg     = RGB565(0, 0, 0);
        p.bar    = RGB565(56, 0, 0);
        p.bar_tx = RGB565(255, 84, 84);
        p.text   = RGB565(255, 68, 68);
        p.dim    = RGB565(145, 28, 28);
        p.accent = RGB565(255, 130, 90);
        p.warn   = RGB565(255, 180, 90);
        p.live   = RGB565(255, 48, 48);
        p.line   = RGB565(88, 0, 0);
        p.pill   = RGB565(32, 4, 4);
    } else {
        p.bg     = RGB565(234, 232, 220); /* low-glare matte cream */
        p.bar    = RGB565(24, 30, 38);    /* crisp dark slate bar */
        p.bar_tx = RGB565(244, 242, 232);
        p.text   = RGB565(16, 18, 22);    /* high-contrast charcoal ink */
        p.dim    = RGB565(78, 84, 92);
        p.accent = RGB565(16, 128, 48);   /* crisp track green */
        p.warn   = RGB565(200, 118, 0);   /* sunlit amber */
        p.live   = RGB565(196, 30, 24);   /* bold race red */
        p.line   = RGB565(168, 166, 152);
        p.pill   = RGB565(212, 210, 196);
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

static int c_len(const char *s)
{
    int n = 0;
    while (s[n] != '\0') { n++; }
    return n;
}

/* --- State --- */
static const StorageFeature_t *s_api;
static const LightFeature_t   *s_light;
static IndySave_t s_sv;
static uint8_t    s_save_dirty;
static uint32_t   s_last_save_ms;

static uint8_t    s_red_nv;
static uint8_t    s_dirty;
static uint8_t    s_save_mode;   /* 1 = next press 6-9 saves current car */
static uint8_t    s_on_car;      /* 1 = locked on car, 0 = announcer */
static uint8_t    s_in_hang;     /* 1 = waiting 1.8 s hang timer */
static uint8_t    s_in_ste;      /* 1 = 150 ms squelch-tail mute window */
static uint8_t    s_bl_on;       /* 1 = backlight lit */
static uint32_t   s_bl_until;
static uint32_t   s_hang_until;
static uint32_t   s_ste_until;
static uint32_t   s_poll_ms;
static int32_t    s_last_dbm;
static char       s_note[22];

static uint32_t car_freq(void)
{
    return s_sv.backup ? k_cars[s_sv.car_idx].bkup : k_cars[s_sv.car_idx].pri;
}

static uint32_t ann_freq(void)
{
    return k_ann[s_sv.ann_idx].freq;
}

static void wake_bl(uint32_t now)
{
    s_bl_until = now + BL_TIMEOUT_MS;
    if (!s_bl_on) {
        s_bl_on = 1;
        if (s_light && s_light->backlight) {
            s_light->backlight(true);
        }
    }
}

static void tune_active(void)
{
    s_in_ste = 0;
    uint32_t f = s_sv.dw_on ? (s_on_car ? car_freq() : ann_freq())
                            : (s_sv.solo_car ? car_freq() : ann_freq());
    RADIO_ProbeListen(f);
    s_dirty = 1;
}

static void flush_save(uint32_t now, bool force)
{
    if (!s_save_dirty || !s_api) { return; }
    if (!force && s_last_save_ms != 0u && (now - s_last_save_ms) < STORE_COOLDOWN_MS) { return; }
    s_sv.magic = STORE_MAGIC;
    s_api->save(STORE_KEY, &s_sv, sizeof(s_sv));
    s_save_dirty   = 0;
    s_last_save_ms = now;
}

/* --- Drawing --- */
static void draw_screen(uint32_t now, const Pal_t *p)
{
    char b[24];
    char fb[12];
    char *o;

    ST7735S_FillRect(0, 0, 128, 128, p->bg);

    /* Top bar: title + live status badge */
    const char *badge = "SOLO";
    uint16_t bc = p->accent;
    if (s_sv.dw_on) {
        if (s_in_ste)              { badge = "STE";  bc = p->bar_tx; }
        else if (s_on_car && s_in_hang) { badge = "HOLD"; bc = p->warn; }
        else if (s_on_car)         { badge = "CAR!"; bc = p->live; }
        else                       { badge = "DW";   bc = p->accent; }
    }
    ST7735S_FillRect(0, 0, 128, 12, p->bar);
    UI_PrintString("INDY500", 2, 2, p->bar_tx, p->bar, 1);
    UI_PrintString(badge, (uint8_t)(126 - c_len(badge) * 6), 2, bc, p->bar, 1);

    /* Top-row 4 favorite driver preset pills (keys 6-9) */
    for (int i = 0; i < FAV_COUNT; i++) {
        uint8_t x = (uint8_t)(2 + i * 31);
        uint8_t fi = s_sv.fav[i];
        bool act = (fi == s_sv.car_idx);
        uint16_t pbg = s_save_mode ? p->warn : (act ? p->bar : p->pill);
        uint16_t pfg = s_save_mode ? p->bar  : (act ? p->bar_tx : p->text);
        ST7735S_FillRect(x, 13, 30, 10, pbg);
        const char *num = k_cars[fi].num;
        UI_PrintString(num, (uint8_t)(x + 15 - c_len(num) * 3), 14, pfg, pbg, 1);
    }

    /* Live TX banner */
    bool car_live = s_sv.dw_on ? (s_on_car != 0 && !s_in_ste) : (s_sv.solo_car != 0);
    if (s_save_mode) {
        ST7735S_FillRect(4, 25, 120, 11, p->warn);
        UI_PrintString("SAVE: PRESS 6-9", 19, 27, p->bar, p->warn, 1);
    } else if (s_in_ste) {
        ST7735S_FillRect(4, 25, 120, 11, p->pill);
        UI_PrintString("MUTE TAIL (STE)", 19, 27, p->dim, p->pill, 1);
    } else if (s_sv.dw_on && s_on_car) {
        uint16_t lbg = s_in_hang ? p->warn : p->live;
        ST7735S_FillRect(4, 25, 120, 11, lbg);
        const char *bt = s_in_hang ? "CAR HOLD 1.8S" : "ON AIR - CAR TX";
        UI_PrintString(bt, (uint8_t)(64 - c_len(bt) * 3), 27, p->bar_tx, lbg, 1);
    } else {
        const char *mt = s_sv.dw_on ? "DUAL WATCH ACTIVE" :
                         (s_sv.solo_car ? "SOLO: CAR LOCK" : "SOLO: ANN LOCK");
        UI_PrintString(mt, (uint8_t)(64 - c_len(mt) * 3), 27, p->dim, p->bg, 1);
    }

    /* Big scale-2 Car # centered */
    const Car_t *c = &k_cars[s_sv.car_idx];
    int nx = 64 - c_len(c->num) * 6;
    if (nx < 2) { nx = 2; }
    UI_PrintString(c->num, (uint8_t)nx, 38, car_live ? p->live : p->text, p->bg, 2);

    /* Driver name + freq */
    int dx = 64 - c_len(c->name) * 3;
    if (dx < 2) { dx = 2; }
    UI_PrintString(c->name, (uint8_t)dx, 56, car_live ? p->accent : p->text, p->bg, 1);

    APPS_FormatMhz(fb, car_freq());
    o = c_add(b, fb);
    c_add(o, s_sv.backup ? " BKUP" : " PRI");
    UI_PrintString(b, (uint8_t)(64 - c_len(b) * 3), 66, car_live ? p->warn : p->dim, p->bg, 1);

    ST7735S_FillRect(4, 76, 120, 1, p->line);

    /* Announcer / Track channel block */
    bool ann_live = !car_live && !s_in_ste;
    APPS_FormatMhz(fb, ann_freq());
    o = c_add(b, "ANN: ");
    c_add(o, fb);
    UI_PrintString(b, 4, 79, ann_live ? p->accent : p->dim, p->bg, 1);
    UI_PrintString(k_ann[s_sv.ann_idx].name, 4, 88, ann_live ? p->text : p->dim, p->bg, 1);

    /* RSSI bar or 1.8 s hang-time bar */
    if (s_sv.dw_on && s_on_car && s_in_hang && !s_in_ste) {
        int32_t rem = (int32_t)(s_hang_until - now);
        if (rem < 0) { rem = 0; }
        uint8_t hw = (uint8_t)(((uint32_t)rem * 120u) / CAR_HANG_MS);
        ST7735S_FillRect(4, 99, 120, 6, p->line);
        if (hw > 0) { ST7735S_FillRect(4, 99, hw, 6, p->warn); }
    } else {
        int32_t pct = (s_last_dbm + 130) * 100 / 70;
        if (pct < 0) { pct = 0; }
        if (pct > 100) { pct = 100; }
        uint8_t rw = (uint8_t)(((uint32_t)pct * 72u) / 100u);
        ST7735S_FillRect(4, 100, 72, 5, p->line);
        if (rw > 0) { ST7735S_FillRect(4, 100, rw, 5, car_live ? p->live : p->accent); }
        o = c_i32(b, s_last_dbm);
        c_add(o, "DBM");
        UI_PrintString(b, 80, 98, p->dim, p->bg, 1);
    }

    UI_PrintString(s_note, 4, 107, p->dim, p->bg, 1);

    /* Footer */
    ST7735S_FillRect(0, 117, 128, 11, p->bar);
    UI_PrintString("1DW 2AN 3PB 4+5 6-9", 2, 119, p->bar_tx, p->bar, 1);
}

/* --- USER_APP_RX callbacks --- */
static void enter(void)
{
    s_api   = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
    s_light = (const LightFeature_t *)SYS_Feature(SYS_FEATURE_LIGHT, 1);
    c_zero(&s_sv, sizeof(s_sv));

    if (s_api &&
        (uint32_t)s_api->load(STORE_KEY, &s_sv, sizeof(s_sv)) == (uint32_t)sizeof(s_sv) &&
        s_sv.magic == STORE_MAGIC &&
        s_sv.car_idx < CAR_COUNT && s_sv.ann_idx < ANN_COUNT) {
        for (int i = 0; i < FAV_COUNT; i++) {
            if (s_sv.fav[i] >= CAR_COUNT) { s_sv.fav[i] = 0; }
        }
    } else {
        c_zero(&s_sv, sizeof(s_sv));
        s_sv.magic    = STORE_MAGIC;
        s_sv.car_idx  = 0;  /* #2 Newgarden */
        s_sv.ann_idx  = 0;  /* 450.7500 Indy Radio */
        s_sv.backup   = 0;
        s_sv.dw_on    = 1;
        s_sv.solo_car = 1;
        s_sv.fav[0]   = 0;  /* #2  Newgarden */
        s_sv.fav[1]   = 3;  /* #5  O'Ward */
        s_sv.fav[2]   = 9;  /* #10 Palou */
        s_sv.fav[3]   = 20; /* #26 Power */
    }

    s_save_dirty   = 0;
    s_last_save_ms = 0u;
    s_save_mode    = 0;
    s_on_car       = 0;
    s_in_hang      = 0;
    s_in_ste       = 0;
    s_bl_on        = 1;
    s_bl_until     = gAppsUptimeMs + BL_TIMEOUT_MS;
    s_hang_until   = 0u;
    s_ste_until    = 0u;
    s_poll_ms      = gAppsUptimeMs + DW_POLL_MS;
    s_last_dbm     = -120;
    c_cpy(s_note, "0/M:SAVE FAV  *:NV", sizeof(s_note));
    s_dirty        = 1;

    RADIO_ProbeBegin();
    wake_bl(gAppsUptimeMs);
    tune_active();
}

static AppsResult_t key(KEY_Code_t k)
{
    uint32_t now = gAppsUptimeMs;
    wake_bl(now);

    if (k == KEY_STAR) {
        s_red_nv = s_red_nv ? 0 : 1;
        s_dirty  = 1;
        return APPS_STAY;
    }

    if (k == KEY_ACT_EXIT) {
        if (s_save_mode) {
            s_save_mode = 0;
            c_cpy(s_note, "0/M:SAVE FAV  *:NV", sizeof(s_note));
            s_dirty = 1;
            return APPS_STAY;
        }
        s_save_dirty = 1;
        flush_save(now, true);
        return APPS_EXIT;
    }

    if (k == KEY_0 || k == KEY_ACT_MENU) {
        s_save_mode = s_save_mode ? 0 : 1;
        c_cpy(s_note, s_save_mode ? "PICK 6-9 TO SAVE" : "0/M:SAVE FAV  *:NV", sizeof(s_note));
        s_dirty = 1;
        return APPS_STAY;
    }

    int d = KEY_Digit(k);
    if (d >= 6 && d <= 9) {
        int slot = d - 6;
        if (s_save_mode) {
            s_sv.fav[slot] = s_sv.car_idx;
            s_save_mode    = 0;
            s_save_dirty   = 1;
            char *o = c_add(s_note, "SAVED ");
            *o++ = (char)('0' + d);
            *o++ = ':';
            c_add(o, k_cars[s_sv.car_idx].num);
        } else {
            s_sv.car_idx = s_sv.fav[slot];
            s_on_car     = 0;
            s_in_hang    = 0;
            s_save_dirty = 1;
            c_cpy(s_note, "0/M:SAVE FAV  *:NV", sizeof(s_note));
            tune_active();
        }
        flush_save(now, false);
        s_dirty = 1;
        return APPS_STAY;
    }

    if (k == KEY_ACT_UP) {
        s_sv.car_idx = (s_sv.car_idx == 0) ? (uint8_t)(CAR_COUNT - 1) : (uint8_t)(s_sv.car_idx - 1);
        s_in_hang = 0; s_save_dirty = 1; tune_active();
    } else if (k == KEY_ACT_DOWN) {
        s_sv.car_idx = (uint8_t)((s_sv.car_idx + 1) % CAR_COUNT);
        s_in_hang = 0; s_save_dirty = 1; tune_active();
    } else if (k == KEY_4) {
        s_sv.car_idx = (uint8_t)((s_sv.car_idx + 5) % CAR_COUNT);
        s_in_hang = 0; s_save_dirty = 1; tune_active();
    } else if (k == KEY_1) {
        s_sv.dw_on = s_sv.dw_on ? 0 : 1;
        s_on_car   = 0;
        s_in_hang  = 0;
        s_save_dirty = 1;
        tune_active();
    } else if (k == KEY_2) {
        s_sv.ann_idx = (uint8_t)((s_sv.ann_idx + 1) % ANN_COUNT);
        s_save_dirty = 1;
        tune_active();
    } else if (k == KEY_3) {
        s_sv.backup = s_sv.backup ? 0 : 1;
        s_save_dirty = 1;
        tune_active();
    } else if (k == KEY_5) {
        s_sv.solo_car = s_sv.solo_car ? 0 : 1;
        s_save_dirty  = 1;
        if (!s_sv.dw_on) { tune_active(); }
    }

    flush_save(now, false);
    s_dirty = 1;
    return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
    uint32_t now = gAppsUptimeMs;
    flush_save(now, false);

    /* 10-second backlight auto-dim/off to save battery */
    if (s_bl_on && (int32_t)(now - s_bl_until) >= 0) {
        s_bl_on = 0;
        if (s_light && s_light->backlight) {
            s_light->backlight(false);
        }
    }

    /* 150 ms STE mute window completing return to announcer */
    if (s_in_ste) {
        if ((int32_t)(now - s_ste_until) >= 0) {
            s_in_ste = 0;
            s_on_car = 0;
            RADIO_ProbeListen(ann_freq());
            s_dirty = 1;
        }
    } else if (s_sv.dw_on) {
        if (s_on_car) {
            if ((int32_t)(now - s_poll_ms) >= 0) {
                s_poll_ms = now + CAR_POLL_MS;
                int32_t dbm = (int32_t)RADIO_ProbeLevel() / 2 - 160;
                s_last_dbm = dbm;
                if (dbm >= CAR_SQ_DBM) {
                    s_in_hang    = 0;
                    s_hang_until = now + CAR_HANG_MS;
                } else if (!s_in_hang) {
                    s_in_hang    = 1;
                    s_hang_until = now + CAR_HANG_MS;
                } else if ((int32_t)(now - s_hang_until) >= 0) {
                    /* Drop to silence for 150 ms STE before returning to announcer */
                    s_in_hang   = 0;
                    s_in_ste    = 1;
                    s_ste_until = now + STE_MUTE_MS;
                    RADIO_ProbeListen(0);
                }
                s_dirty = 1;
            }
        } else if ((int32_t)(now - s_poll_ms) >= 0) {
            s_poll_ms = now + DW_POLL_MS;
            int32_t dbm = (int32_t)RADIO_ProbeRssi(car_freq(), 10000) / 2 - 160;
            if (dbm >= CAR_SQ_DBM) {
                s_on_car     = 1;
                s_in_hang    = 0;
                s_hang_until = now + CAR_HANG_MS;
                s_last_dbm   = dbm;
                wake_bl(now);
                RADIO_ProbeListen(car_freq());
            } else {
                RADIO_ProbeListen(ann_freq());
                s_last_dbm = (int32_t)RADIO_ProbeLevel() / 2 - 160;
            }
            s_dirty = 1;
        }
    } else if ((int32_t)(now - s_poll_ms) >= 0) {
        s_poll_ms = now + 250u;
        s_last_dbm = (int32_t)RADIO_ProbeLevel() / 2 - 160;
        s_dirty = 1;
    }

    if (full || s_dirty) {
        Pal_t p = get_pal(s_red_nv != 0);
        draw_screen(now, &p);
        s_dirty = 0;
    }
    return APPS_STAY;
}

static void leave(void)
{
    if (s_light && s_light->backlight) {
        s_light->backlight(true);
    }
    s_save_dirty = 1;
    flush_save(gAppsUptimeMs, true);
    RADIO_ProbeEnd();
}

USER_APP_RX("INDY500", enter, key, tick, leave, "INDY 500 DUAL WATCH");

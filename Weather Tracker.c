// NOAA WATCH: Receive-only 7-channel NOAA WX tower finder & drop monitor.
#include "app/userapp.h"

#define APP_VERSION   "1.0"

#define WX_COUNT      7
#define DWELL_MS      200u     /* ms between RSSI probes */
#define SETTLE_US     10000    /* 10 ms BK4819 settle per probe */
#define DBM_MIN       (-125)
#define DBM_MAX       (-45)
#define BAR_X         46
#define BAR_W         48
#define DROP_DB       15       /* dB below baseline to trigger drop */
#define DROP_FLOOR    (-105)   /* absolute dBm floor for drop alert */
#define DROP_STREAK   3        /* consecutive low samples to debounce */
#define BEEP_EVERY_MS 10000u   /* repeat drop beep every 10 s */

typedef struct {
    uint32_t    freq;          /* 10 Hz units */
    const char *short_f;       /* 4 chars: ".400" */
    const char *full_f;        /* 7 chars: "162.400" */
} WxCh_t;

static const WxCh_t s_wx[WX_COUNT] = {
    { 16240000u, ".400", "162.400" },
    { 16242500u, ".425", "162.425" },
    { 16245000u, ".450", "162.450" },
    { 16247500u, ".475", "162.475" },
    { 16250000u, ".500", "162.500" },
    { 16252500u, ".525", "162.525" },
    { 16255000u, ".550", "162.550" }
};

typedef struct {
    int32_t  sum_dbm;
    int16_t  cur_dbm;
    int16_t  peak_dbm;
    uint16_t count;
} WxStat_t;

typedef struct {
    uint16_t bg;
    uint16_t bar;
    uint16_t bar_bg;
    uint16_t hdr_fg;
    uint16_t text_fg;
    uint16_t dim_fg;
    uint16_t ok_fg;
    uint16_t warn_fg;
    uint16_t alert_fg;
    uint16_t info_fg;
} Pal_t;

/* App state (~115 bytes RAM total) */
static WxStat_t s_stat[WX_COUNT];
static uint32_t s_next_probe_ms;
static uint32_t s_last_beep_ms;
static int16_t  s_base_dbm;
static uint8_t  s_probe_idx;
static uint8_t  s_sel_idx;
static uint8_t  s_best_idx;
static uint8_t  s_monitor;
static uint8_t  s_mute;
static uint8_t  s_drop_streak;
static uint8_t  s_drop_alert;
static uint8_t  s_flash_on;
static uint8_t  s_night;
static uint8_t  s_redraw_full;
static uint8_t  s_redraw_dyn;

static void get_pal(Pal_t *p)
{
    if (s_night) {
        p->bg       = RGB565(0, 0, 0);
        p->bar      = RGB565(56, 0, 0);
        p->bar_bg   = RGB565(28, 0, 0);
        p->hdr_fg   = RGB565(215, 0, 0);
        p->text_fg  = RGB565(155, 0, 0);
        p->dim_fg   = RGB565(110, 0, 0);
        p->ok_fg    = RGB565(180, 0, 0);
        p->warn_fg  = RGB565(235, 20, 0);
        p->alert_fg = RGB565(255, 0, 0);
        p->info_fg  = RGB565(200, 0, 0);
    } else {
        p->bg       = RGB565(8, 10, 8);
        p->bar      = RGB565(42, 54, 34);
        p->bar_bg   = RGB565(24, 28, 24);
        p->hdr_fg   = RGB565(255, 255, 255);
        p->text_fg  = COLOR_TEXT;
        p->dim_fg   = COLOR_DIM;
        p->ok_fg    = COLOR_RX;
        p->warn_fg  = COLOR_WARN;
        p->alert_fg = COLOR_TX;
        p->info_fg  = COLOR_INFO;
    }
}

static void fmt_dbm(char *out, int16_t dbm)
{
    int v = dbm;
    if (v < 0) {
        out[0] = '-';
        v = -v;
    } else {
        out[0] = ' ';
    }
    if (v > 999) v = 999;
    out[1] = (char)('0' + (v / 100));
    out[2] = (char)('0' + ((v / 10) % 10));
    out[3] = (char)('0' + (v % 10));
    out[4] = '\0';
}

static uint16_t dbm_to_px(int16_t dbm)
{
    int v = dbm;
    if (v <= DBM_MIN) return 0u;
    if (v >= DBM_MAX) return BAR_W;
    return (uint16_t)(((v - DBM_MIN) * BAR_W) / (DBM_MAX - DBM_MIN));
}

static void reset_stats(void)
{
    int i;
    for (i = 0; i < WX_COUNT; i++) {
        s_stat[i].sum_dbm  = 0;
        s_stat[i].cur_dbm  = -160;
        s_stat[i].peak_dbm = -160;
        s_stat[i].count    = 0;
    }
    s_probe_idx     = 0;
    s_best_idx      = 0;
    s_monitor       = 0;
    s_drop_streak   = 0;
    s_drop_alert    = 0;
    s_last_beep_ms  = 0;
    s_base_dbm      = -160;
    s_next_probe_ms = gAppsUptimeMs;
    s_redraw_full   = 1;
}

static void update_best(void)
{
    int i;
    int16_t best_val = -200;
    uint8_t best_i = s_best_idx;
    for (i = 0; i < WX_COUNT; i++) {
        int16_t avg;
        if (s_stat[i].count == 0u) continue;
        avg = (int16_t)(s_stat[i].sum_dbm / (int32_t)s_stat[i].count);
        if (avg > best_val) {
            best_val = avg;
            best_i = (uint8_t)i;
        }
    }
    s_best_idx = best_i;
}

static void lock_monitor(uint8_t idx)
{
    s_sel_idx = idx;
    s_monitor = 1;
    s_drop_streak = 0;
    s_drop_alert  = 0;
    s_last_beep_ms = 0;
    if (s_stat[idx].count > 0u) {
        s_base_dbm = (int16_t)(s_stat[idx].sum_dbm / (int32_t)s_stat[idx].count);
    } else {
        s_base_dbm = -100;
    }
    s_redraw_full = 1;
}

static void probe_step(uint32_t now_ms)
{
    uint8_t idx = s_monitor ? s_sel_idx : s_probe_idx;
    int raw = RADIO_ProbeRssi(s_wx[idx].freq, SETTLE_US);
    int dbm = raw / 2 - 160;
    if (dbm < -160) dbm = -160;
    if (dbm > 0) dbm = 0;

    s_stat[idx].cur_dbm = (int16_t)dbm;
    if (s_stat[idx].count < 60000u) {
        s_stat[idx].sum_dbm += (int32_t)dbm;
        s_stat[idx].count++;
    }
    if ((int16_t)dbm > s_stat[idx].peak_dbm)
        s_stat[idx].peak_dbm = (int16_t)dbm;

    if (s_monitor) {
        int16_t drop_thr = (int16_t)(s_base_dbm - DROP_DB);
        if (s_stat[idx].count == 1u)
            s_base_dbm = (int16_t)dbm;

        if (dbm <= drop_thr || dbm <= DROP_FLOOR) {
            if (s_drop_streak < 255u)
                s_drop_streak++;
            if (s_drop_streak >= DROP_STREAK) {
                s_drop_alert = 1;
                if (!s_mute && (s_last_beep_ms == 0 ||
                    (uint32_t)(now_ms - s_last_beep_ms) >= BEEP_EVERY_MS)) {
                    RADIO_Beep(1400, 100);
                    s_last_beep_ms = now_ms;
                }
            }
        } else {
            s_drop_streak = 0;
            s_drop_alert  = 0;
            s_last_beep_ms = 0;
        }
    } else {
        update_best();
        s_probe_idx = (uint8_t)((s_probe_idx + 1u) % WX_COUNT);
    }

    s_redraw_dyn = 1;
}

static void draw_chrome(const Pal_t *p)
{
    char hdr_r[8];
    hdr_r[0] = s_monitor ? 'M' : 'S';
    hdr_r[1] = s_monitor ? 'O' : 'W';
    hdr_r[2] = s_monitor ? 'N' : 'P';
    hdr_r[3] = ' ';
    hdr_r[4] = s_mute ? 'O' : 'S';
    hdr_r[5] = s_mute ? 'F' : 'N';
    hdr_r[6] = s_mute ? 'F' : 'D';
    hdr_r[7] = '\0';

    ST7735S_FillRect(0, 0, 128, 128, p->bg);
    ST7735S_FillRect(0, 0, 128, 12, p->bar);
    UI_PrintString("NOAA WATCH", 2, 2, p->hdr_fg, p->bar, 1);
    UI_PrintString(hdr_r, 84, 2, s_monitor ? p->ok_fg : p->warn_fg, p->bar, 1);

    ST7735S_FillRect(0, 22, 128, 1, p->bar);
    ST7735S_FillRect(0, 95, 128, 1, p->bar);
    ST7735S_FillRect(0, 115, 128, 1, p->bar);

    UI_PrintString(s_monitor ? (s_night ? "M:SWP U/D:W #:C *:DY"
                                        : "M:SWP U/D:W #:C *:NV")
                             : (s_night ? "M:MON U/D:W #:C *:DY"
                                        : "M:MON U/D:W #:C *:NV"),
                   1, 117, p->dim_fg, p->bg, 1);
}

static void draw_dynamic(const Pal_t *p)
{
    char line[22], dbuf[5], bbuf[5];
    uint16_t ban_bg, ban_fg;
    int i;

    /* Status / drop-alert banner */
    if (s_monitor && s_drop_alert) {
        ban_bg = s_flash_on ? p->alert_fg : p->bg;
        ban_fg = s_flash_on ? p->bg : p->alert_fg;
        Put(line, "!! SIG DROP WX");
        line[14] = (char)('1' + s_sel_idx);
        Put(line + 15, " !!");
    } else if (s_monitor) {
        ban_bg = p->bg;
        ban_fg = p->ok_fg;
        Put(line, "MON:WX");
        line[6] = (char)('1' + s_sel_idx);
        line[7] = ' ';
        Put(line + 8, s_wx[s_sel_idx].full_f);
        Put(line + 15, " OK");
    } else if (s_stat[s_best_idx].count == 0u) {
        ban_bg = p->bg;
        ban_fg = p->info_fg;
        Put(line, "SWEEPING 7 WX CH...");
    } else {
        fmt_dbm(dbuf, s_stat[s_best_idx].cur_dbm);
        ban_bg = p->bg;
        ban_fg = p->ok_fg;
        Put(line, "BEST:WX");
        line[7] = (char)('1' + s_best_idx);
        line[8] = ' ';
        line[9]  = dbuf[0]; line[10] = dbuf[1]; line[11] = dbuf[2]; line[12] = dbuf[3];
        Put(line + 13, " DBM");
    }
    ST7735S_FillRect(0, 13, 128, 9, ban_bg);
    UI_PrintString(line, 2, 13, ban_fg, ban_bg, 1);

    /* 7 WX rows with horizontal signal bars */
    for (i = 0; i < WX_COUNT; i++) {
        uint16_t y = (uint16_t)(24 + i * 10);
        uint16_t lbl_col = p->text_fg;
        uint16_t bar_col = p->info_fg;
        uint16_t fill_w = 0u;
        char lbl[8];

        lbl[0] = (i == s_sel_idx) ? '>' :
                 ((!s_monitor && i == s_probe_idx) ? '*' : ' ');
        lbl[1] = (char)('1' + i);
        lbl[2] = ' ';
        lbl[3] = s_wx[i].short_f[0];
        lbl[4] = s_wx[i].short_f[1];
        lbl[5] = s_wx[i].short_f[2];
        lbl[6] = s_wx[i].short_f[3];
        lbl[7] = '\0';

        if (i == s_sel_idx)
            lbl_col = p->info_fg;
        else if (i == s_best_idx && s_stat[i].count > 0u)
            lbl_col = p->ok_fg;

        UI_PrintString(lbl, 1, y, lbl_col, p->bg, 1);

        ST7735S_FillRect(BAR_X, (uint16_t)(y + 1), BAR_W, 6, p->bar_bg);
        if (s_stat[i].count > 0u) {
            fill_w = dbm_to_px(s_stat[i].cur_dbm);
            if (s_monitor && i == s_sel_idx && s_drop_alert)
                bar_col = p->alert_fg;
            else if (i == s_best_idx)
                bar_col = p->ok_fg;
            else if (s_stat[i].cur_dbm >= -85)
                bar_col = p->warn_fg;
            if (fill_w > 0u)
                ST7735S_FillRect(BAR_X, (uint16_t)(y + 1), fill_w, 6, bar_col);

            fmt_dbm(dbuf, s_stat[i].cur_dbm);
            UI_PrintString(dbuf, 96, y, lbl_col, p->bg, 1);
            UI_PrintString((i == s_best_idx) ? "*" : " ", 121, y, p->ok_fg, p->bg, 1);
        } else {
            UI_PrintString(" ---", 96, y, p->dim_fg, p->bg, 1);
            UI_PrintString(" ", 121, y, p->bg, p->bg, 1);
        }
    }

    /* Bottom detail block (selected / monitored tower) */
    ST7735S_FillRect(0, 97, 128, 17, p->bg);
    if (s_stat[s_sel_idx].count > 0u) {
        int16_t avg = (int16_t)(s_stat[s_sel_idx].sum_dbm / (int32_t)s_stat[s_sel_idx].count);
        fmt_dbm(dbuf, s_stat[s_sel_idx].peak_dbm);
        fmt_dbm(bbuf, s_monitor ? s_base_dbm : avg);

        Put(line, "WX");
        line[2] = (char)('1' + s_sel_idx);
        line[3] = ' ';
        Put(line + 4, s_wx[s_sel_idx].full_f);
        Put(line + 11, " PK:");
        line[15] = dbuf[0]; line[16] = dbuf[1]; line[17] = dbuf[2]; line[18] = dbuf[3];
        line[19] = '\0';
        UI_PrintString(line, 2, 97, p->info_fg, p->bg, 1);

        if (s_monitor) {
            Put(line, "BASE:");
            line[5] = bbuf[0]; line[6] = bbuf[1]; line[7] = bbuf[2]; line[8] = bbuf[3];
            Put(line + 9, s_drop_alert ? "  DROP ALERT" : "  SIGNAL OK ");
        } else {
            Put(line, "AVG:");
            line[4] = bbuf[0]; line[5] = bbuf[1]; line[6] = bbuf[2]; line[7] = bbuf[3];
            Put(line + 8, "  9:BEEP");
        }
        UI_PrintString(line, 2, 106, s_drop_alert ? p->alert_fg : p->dim_fg, p->bg, 1);
    } else {
        Put(line, "WX");
        line[2] = (char)('1' + s_sel_idx);
        line[3] = ' ';
        Put(line + 4, s_wx[s_sel_idx].full_f);
        Put(line + 11, " NO DATA");
        UI_PrintString(line, 2, 97, p->dim_fg, p->bg, 1);
        UI_PrintString("9:BEEP ON/OFF", 2, 106, p->dim_fg, p->bg, 1);
    }
}

static void enter(void)
{
    s_sel_idx = 0;
    s_night   = 0;
    s_mute    = 0;
    s_flash_on = 0;
    s_redraw_dyn = 1;
    reset_stats();
    RADIO_ProbeBegin();
}

static void leave(void)
{
    RADIO_ProbeEnd();
}

static AppsResult_t key(KEY_Code_t k)
{
    int d = KEY_Digit(k);

    if (k == KEY_ACT_EXIT)
        return APPS_EXIT;

    if (k == KEY_ACT_MENU) {
        if (s_monitor) {
            s_monitor     = 0;
            s_drop_streak = 0;
            s_drop_alert  = 0;
            s_redraw_full = 1;
        } else {
            lock_monitor((s_stat[s_best_idx].count > 0u) ? s_best_idx : s_sel_idx);
        }
        s_next_probe_ms = gAppsUptimeMs;
        return APPS_STAY;
    }

    if (k == KEY_ACT_UP) {
        s_sel_idx = (s_sel_idx == 0u) ? (WX_COUNT - 1u) : (uint8_t)(s_sel_idx - 1u);
        if (s_monitor) lock_monitor(s_sel_idx);
        else s_redraw_dyn = 1;
        return APPS_STAY;
    }

    if (k == KEY_ACT_DOWN) {
        s_sel_idx = (uint8_t)((s_sel_idx + 1u) % WX_COUNT);
        if (s_monitor) lock_monitor(s_sel_idx);
        else s_redraw_dyn = 1;
        return APPS_STAY;
    }

    if (d == 9) {
        s_mute = !s_mute;
        s_redraw_full = 1;
        return APPS_STAY;
    }

    if (k == KEY_HASH) {
        reset_stats();
        return APPS_STAY;
    }

    if (k == KEY_STAR) {
        s_night = !s_night;
        s_redraw_full = 1;
        return APPS_STAY;
    }

    return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
    uint32_t now_ms = gAppsUptimeMs;
    uint8_t flash_now = (uint8_t)((now_ms / 500u) & 1u);
    Pal_t p;

    if (now_ms >= s_next_probe_ms) {
        s_next_probe_ms = now_ms + DWELL_MS;
        probe_step(now_ms);
    }

    if (full || s_redraw_full || s_redraw_dyn ||
        (s_monitor && s_drop_alert && flash_now != s_flash_on)) {
        s_flash_on = flash_now;
        get_pal(&p);
        if (full || s_redraw_full) {
            draw_chrome(&p);
            s_redraw_full = 0;
        }
        draw_dynamic(&p);
        s_redraw_dyn = 0;
    }

    return APPS_STAY;
}

USER_APP_RX("NOAA WATCH", enter, key, tick, leave,
            "MENU  SWP/MONITOR\n"
            "UP/DN  SELECT WX\n"
            "9  BEEP ON/OFF\n"
            "#  RESET & RESWEEP\n"
            "*  DAY / RED NV\n"
            "EXIT  LEAVE\n"
            "RX ONLY - NO TX\n"
            "ALERT: -15DB/-105DBM");

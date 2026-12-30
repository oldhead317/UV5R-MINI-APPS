// JUMP RUN: Endless pixel runner with cacti, low drones, duck/fast-fall & speed ramp.
#include "app/userapp.h"

#define APP_VERSION  "1.0"

#define FRAME_MS     40u     /* 25 FPS fixed timestep */
#define GROUND_Y     98
#define RUNNER_X     18
#define RUNNER_W     10
#define STAND_H      16
#define DUCK_H       9
#define JUMP_VY      (-96)   /* fixed-point /16 px per frame */
#define FAST_VY      112
#define GRAVITY      9
#define MAX_OBS      2
#define DUCK_HOLD_MS 350u

#define ST_TITLE     0
#define ST_RUN       1
#define ST_OVER      2

typedef struct {
    int16_t x;
    uint8_t type;    /* 0=small cactus, 1=tall cactus, 2=low drone */
    uint8_t active;
    uint8_t passed;
} Obs_t;

typedef struct {
    uint16_t bg;
    uint16_t bar;
    uint16_t hdr_fg;
    uint16_t ground;
    uint16_t runner;
    uint16_t obs;
    uint16_t drone;
    uint16_t warn;
    uint16_t dim;
    uint16_t text;
} Pal_t;

/* App state (~48 bytes RAM total) */
static Obs_t    s_obs[MAX_OBS];
static int16_t  s_y16;       /* runner bottom y * 16 */
static int16_t  s_vy16;
static uint32_t s_next_frame_ms;
static uint32_t s_duck_until_ms;
static uint16_t s_score;
static uint16_t s_best;
static uint8_t  s_state;
static uint8_t  s_mute;
static uint8_t  s_night;
static uint8_t  s_leg;
static uint8_t  s_redraw_chrome;
static uint8_t  s_spawn_cd;

static void get_pal(Pal_t *p)
{
    if (s_night) {
        p->bg     = RGB565(0, 0, 0);
        p->bar    = RGB565(56, 0, 0);
        p->hdr_fg = RGB565(215, 0, 0);
        p->ground = RGB565(130, 0, 0);
        p->runner = RGB565(235, 20, 0);
        p->obs    = RGB565(180, 0, 0);
        p->drone  = RGB565(255, 0, 0);
        p->warn   = RGB565(255, 30, 30);
        p->dim    = RGB565(105, 0, 0);
        p->text   = RGB565(175, 0, 0);
    } else {
        p->bg     = RGB565(8, 10, 8);
        p->bar    = RGB565(42, 54, 34);
        p->hdr_fg = RGB565(255, 255, 255);
        p->ground = RGB565(110, 120, 90);
        p->runner = COLOR_RX;
        p->obs    = COLOR_WARN;
        p->drone  = COLOR_TX;
        p->warn   = COLOR_TX;
        p->dim    = COLOR_DIM;
        p->text   = COLOR_TEXT;
    }
}

static void fmt_4(char *out, uint16_t v)
{
    if (v > 9999u) v = 9999u;
    out[0] = (char)('0' + (v / 1000u));
    out[1] = (char)('0' + ((v / 100u) % 10u));
    out[2] = (char)('0' + ((v / 10u) % 10u));
    out[3] = (char)('0' + (v % 10u));
    out[4] = '\0';
}

static void obs_box(const Obs_t *o, int *ox, int *oy, int *ow, int *oh)
{
    *ox = o->x;
    if (o->type == 0) {
        *ow = 6;  *oh = 12; *oy = GROUND_Y - 12;
    } else if (o->type == 1) {
        *ow = 10; *oh = 16; *oy = GROUND_Y - 16;
    } else {
        *ow = 12; *oh = 8;  *oy = GROUND_Y - 20;
    }
}

static void start_run(void)
{
    int i;
    for (i = 0; i < MAX_OBS; i++) {
        s_obs[i].active = 0;
        s_obs[i].passed = 0;
        s_obs[i].x = 0;
    }
    s_y16           = (int16_t)(GROUND_Y * 16);
    s_vy16          = 0;
    s_score         = 0;
    s_spawn_cd      = 14;
    s_duck_until_ms = 0;
    s_state         = ST_RUN;
    s_next_frame_ms = gAppsUptimeMs + FRAME_MS;
    s_redraw_chrome = 1;
}

static void do_jump(void)
{
    if (s_state != ST_RUN) {
        start_run();
        if (!s_mute) RADIO_Beep(1300, 30);
        return;
    }
    if (s_y16 >= (int16_t)(GROUND_Y * 16)) {
        s_vy16 = JUMP_VY;
        s_duck_until_ms = 0;
        if (!s_mute) RADIO_Beep(1300, 30);
    }
}

static void draw_header(const Pal_t *p)
{
    char sbuf[5], bbuf[5], line[15];
    fmt_4(sbuf, s_score);
    fmt_4(bbuf, s_best);

    ST7735S_FillRect(0, 0, 128, 12, p->bar);
    UI_PrintString("JUMP RUN", 2, 2, p->hdr_fg, p->bar, 1);

    line[0] = sbuf[0]; line[1] = sbuf[1]; line[2] = sbuf[2]; line[3] = sbuf[3];
    line[4] = '/';
    line[5] = bbuf[0]; line[6] = bbuf[1]; line[7] = bbuf[2]; line[8] = bbuf[3];
    line[9] = '\0';
    UI_PrintString(line, 70, 2, p->obs, p->bar, 1);
}

static void draw_chrome(const Pal_t *p)
{
    ST7735S_FillRect(0, 0, 128, 128, p->bg);
    draw_header(p);

    /* Ground line and soil dots */
    ST7735S_FillRect(0, GROUND_Y, 128, 2, p->ground);
    ST7735S_FillRect(10, GROUND_Y + 5, 12, 1, p->dim);
    ST7735S_FillRect(48, GROUND_Y + 7, 16, 1, p->dim);
    ST7735S_FillRect(94, GROUND_Y + 5, 14, 1, p->dim);

    ST7735S_FillRect(0, 114, 128, 1, p->bar);
    UI_PrintString(s_night ? "U/M:JMP D:DCK 9:S *:D"
                           : "U/M:JMP D:DCK 9:S *:N",
                   1, 117, p->dim, p->bg, 1);
}

static void draw_frame(const Pal_t *p, uint32_t now_ms)
{
    int ry, rh, i;
    uint8_t ducking = (s_y16 >= (int16_t)(GROUND_Y * 16) && now_ms < s_duck_until_ms);

    /* Clear playfield above ground */
    ST7735S_FillRect(0, 13, 128, GROUND_Y - 13, p->bg);

    /* Runner sprite */
    rh = ducking ? DUCK_H : STAND_H;
    ry = (s_y16 / 16) - rh;
    if (ry < 13) ry = 13;

    if (ducking) {
        ST7735S_FillRect(RUNNER_X, ry, 12, rh - 2, p->runner);
        ST7735S_FillRect(RUNNER_X + 9, ry + 1, 2, 2, p->bg); /* eye */
    } else {
        /* Head + body + animated legs */
        ST7735S_FillRect(RUNNER_X + 3, ry, 7, 6, p->runner);
        ST7735S_FillRect(RUNNER_X + 7, ry + 2, 2, 1, p->bg); /* eye */
        ST7735S_FillRect(RUNNER_X, ry + 6, 8, 6, p->runner);
        if (s_leg) {
            ST7735S_FillRect(RUNNER_X + 1, ry + 12, 2, 4, p->runner);
            ST7735S_FillRect(RUNNER_X + 5, ry + 12, 2, 2, p->runner);
        } else {
            ST7735S_FillRect(RUNNER_X + 1, ry + 12, 2, 2, p->runner);
            ST7735S_FillRect(RUNNER_X + 5, ry + 12, 2, 4, p->runner);
        }
    }

    /* Obstacles */
    for (i = 0; i < MAX_OBS; i++) {
        int ox, oy, ow, oh;
        if (!s_obs[i].active) continue;
        obs_box(&s_obs[i], &ox, &oy, &ow, &oh);
        if (ox >= 128 || ox + ow <= 0) continue;

        if (ox < 0) { ow += ox; ox = 0; }
        if (ox + ow > 128) ow = 128 - ox;

        if (s_obs[i].type == 2) {
            /* Low-flying drone */
            ST7735S_FillRect((uint16_t)ox, (uint16_t)(oy + 2), (uint16_t)ow, 4, p->drone);
            ST7735S_FillRect((uint16_t)(ox + 2), (uint16_t)(s_leg ? oy : oy + 5),
                             (uint16_t)(ow > 4 ? ow - 4 : ow), 2, p->drone);
        } else {
            /* Cactus hurdle */
            ST7735S_FillRect((uint16_t)ox, (uint16_t)oy, (uint16_t)ow, (uint16_t)oh, p->obs);
        }
    }

    if (s_state == ST_TITLE) {
        UI_PrintString("PRESS UP/MENU/5", 19, 36, p->text, p->bg, 1);
        UI_PrintString("TO JUMP & START", 19, 46, p->dim, p->bg, 1);
    } else if (s_state == ST_OVER) {
        UI_PrintString("!! CRASHED !!", 25, 32, p->warn, p->bg, 1);
        UI_PrintString("MENU/UP: RETRY", 22, 46, p->text, p->bg, 1);
    }
}

static void step_sim(uint32_t now_ms)
{
    int speed = 3 + (int)(s_score / 10u);
    int rx = RUNNER_X, rw, rh, ry;
    uint8_t ducking;
    int i;

    if (speed > 7) speed = 7;

    /* Runner vertical physics */
    s_vy16 = (int16_t)(s_vy16 + GRAVITY);
    s_y16  = (int16_t)(s_y16 + s_vy16);
    if (s_y16 >= (int16_t)(GROUND_Y * 16)) {
        s_y16  = (int16_t)(GROUND_Y * 16);
        s_vy16 = 0;
    }

    s_leg ^= 1u;
    ducking = (s_y16 >= (int16_t)(GROUND_Y * 16) && now_ms < s_duck_until_ms);
    rw = ducking ? 12 : (RUNNER_W - 2);
    rh = ducking ? DUCK_H : STAND_H;
    ry = (s_y16 / 16) - rh;

    /* Spawn obstacles */
    if (s_spawn_cd > 0u) {
        s_spawn_cd--;
    } else {
        for (i = 0; i < MAX_OBS; i++) {
            if (!s_obs[i].active) {
                int r = Random(s_score >= 5u ? 3 : 2);
                s_obs[i].active = 1;
                s_obs[i].passed = 0;
                s_obs[i].type   = (uint8_t)r;
                s_obs[i].x      = 128;
                s_spawn_cd      = (uint8_t)(16 + Random(14));
                break;
            }
        }
    }

    /* Advance obstacles & check collision */
    for (i = 0; i < MAX_OBS; i++) {
        int ox, oy, ow, oh;
        if (!s_obs[i].active) continue;

        s_obs[i].x = (int16_t)(s_obs[i].x - speed);
        obs_box(&s_obs[i], &ox, &oy, &ow, &oh);

        if (!s_obs[i].passed && ox + ow < rx) {
            s_obs[i].passed = 1;
            if (s_score < 9999u) s_score++;
            if (s_score > s_best) s_best = s_score;
            if (!s_mute && (s_score % 10u) == 0u)
                RADIO_Beep(1800, 35);
        }

        /* Axis-aligned bounding box collision (1px forgiving margin) */
        if (rx + rw - 1 > ox && rx + 1 < ox + ow &&
            ry + rh - 1 > oy && ry + 1 < oy + oh) {
            s_state = ST_OVER;
            if (!s_mute) RADIO_Beep(280, 90);
            s_redraw_chrome = 1;
            return;
        }

        if (ox + ow < -4)
            s_obs[i].active = 0;
    }
}

static void enter(void)
{
    int i;
    for (i = 0; i < MAX_OBS; i++) s_obs[i].active = 0;
    s_y16           = (int16_t)(GROUND_Y * 16);
    s_vy16          = 0;
    s_score         = 0;
    s_best          = 0;
    s_state         = ST_TITLE;
    s_mute          = 0;
    s_night         = 0;
    s_leg           = 0;
    s_duck_until_ms = 0;
    s_next_frame_ms = gAppsUptimeMs;
    s_redraw_chrome = 1;
}

static void leave(void)
{
}

static AppsResult_t key(KEY_Code_t k)
{
    int d = KEY_Digit(k);

    if (k == KEY_ACT_EXIT)
        return APPS_EXIT;

    if (k == KEY_ACT_UP || k == KEY_ACT_MENU || d == 5) {
        do_jump();
        return APPS_STAY;
    }

    if (k == KEY_ACT_DOWN) {
        if (s_state == ST_RUN) {
            if (s_y16 < (int16_t)(GROUND_Y * 16))
                s_vy16 = FAST_VY;
            else
                s_duck_until_ms = gAppsUptimeMs + DUCK_HOLD_MS;
        }
        return APPS_STAY;
    }

    if (d == 9) {
        s_mute = !s_mute;
        s_redraw_chrome = 1;
        return APPS_STAY;
    }

    if (k == KEY_STAR) {
        s_night = !s_night;
        s_redraw_chrome = 1;
        return APPS_STAY;
    }

    return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
    uint32_t now_ms = gAppsUptimeMs;
    Pal_t p;

    if (s_state == ST_RUN && (int32_t)(now_ms - s_next_frame_ms) >= 0) {
        s_next_frame_ms = now_ms + FRAME_MS;
        step_sim(now_ms);
        get_pal(&p);
        if (full || s_redraw_chrome) {
            draw_chrome(&p);
            s_redraw_chrome = 0;
        } else {
            draw_header(&p);
        }
        draw_frame(&p, now_ms);
        return APPS_STAY;
    }

    if (full || s_redraw_chrome) {
        get_pal(&p);
        draw_chrome(&p);
        draw_frame(&p, now_ms);
        s_redraw_chrome = 0;
    }

    return APPS_STAY;
}

USER_APP("JUMP RUN", enter, key, tick, leave,
         "UP/MENU  JUMP/START\n"
         "5  JUMP/START\n"
         "DOWN  DUCK/DROP\n"
         "9  BEEP ON/OFF\n"
         "*  DAY / RED NV\n"
         "EXIT  LEAVE\n"
         "DODGE CACTI & DRONES");

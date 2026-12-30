/*
 * ashrun.c - Dystopian Road Survival Game ("ASHRUN")
 * Target: Baofeng UV-5R Mini (Open-UV5R-Mini firmware)
 * Freestanding C: no <string.h>, no memcpy/memset, no printf, no floats.
 */

#include "app/userapp.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define APP_VERSION       "1.0"
#define STORE_KEY         0x41534852u /* "ASHR" */
#define STORE_MAGIC       0x52554E31u /* "RUN1" */
#define STORE_COOLDOWN_MS 5000u
#define GOAL_MILES        1500

enum {
    SCR_TITLE = 0,
    SCR_ROLE,
    SCR_DRIVE,
    SCR_GEAR,
    SCR_SCAV,
    SCR_OUTPOST,
    SCR_HAZARD,
    SCR_EVENT,
    SCR_WIN,
    SCR_OVER
};

enum { LM_SCENIC = 0, LM_OUTPOST, LM_HAZARD, LM_WIN };

typedef struct {
    uint16_t miles;
    uint8_t  type;
    const char *name;
} Stop_t;

static const Stop_t k_stops[10] = {
    {  140, LM_HAZARD,  "COLLAPSED OVPASS" },
    {  290, LM_HAZARD,  "SECTOR 4 CHKPT" },
    {  440, LM_HAZARD,  "DEAD BRIDGE" },
    {  590, LM_SCENIC,  "DUST BOWL HWY" },
    {  750, LM_OUTPOST, "FORT MESA" },
    {  910, LM_HAZARD,  "FLOODED TUNNEL" },
    { 1070, LM_OUTPOST, "RUST YARD MKT" },
    { 1220, LM_HAZARD,  "DRY WASH XING" },
    { 1360, LM_SCENIC,  "RADIO TOWER 7" },
    { 1500, LM_WIN,     "SAFE ZONE 9" }
};

static const char *const k_pace_n[3] = { "CRUISE", "PUSH", "REDLN" };
static const char *const k_rat_n[3]  = { "FULL", "LEAN", "BARE" };
static const char *const k_role_n[3] = { "BROKER", "MECHANIC", "SCAV" };

typedef struct {
    uint32_t magic;
    uint8_t  active;
    uint8_t  role;     /* 0=Broker(1x), 1=Mechanic(2x), 2=Scavenger(3x) */
    uint8_t  health;   /* 0..100 */
    uint8_t  pace;     /* 0..2 */
    uint8_t  rations;  /* 0..2 */
    uint8_t  next_st;  /* 0..10 */
    uint8_t  parts;
    uint8_t  meds;
    uint16_t day;
    uint16_t miles;
    uint16_t fuel;
    uint16_t food;
    uint16_t ammo;
    uint16_t cred;
} AshSave_t;

typedef struct {
    uint16_t bg, bar, sky, road, dash, text, dim, accent, warn, bad;
} Pal_t;

static Pal_t get_pal(bool nv)
{
    Pal_t p;
    if (nv) {
        p.bg     = RGB565(0, 0, 0);
        p.bar    = RGB565(56, 0, 0);
        p.sky    = RGB565(22, 0, 0);
        p.road   = RGB565(40, 8, 8);
        p.dash   = RGB565(130, 24, 24);
        p.text   = RGB565(255, 68, 68);
        p.dim    = RGB565(145, 28, 28);
        p.accent = RGB565(255, 130, 90);
        p.warn   = RGB565(255, 180, 90);
        p.bad    = RGB565(255, 36, 36);
    } else {
        p.bg     = RGB565(12, 12, 14);
        p.bar    = RGB565(46, 38, 32);
        p.sky    = RGB565(72, 48, 42);
        p.road   = RGB565(52, 52, 56);
        p.dash   = RGB565(210, 175, 70);
        p.text   = RGB565(238, 236, 224);
        p.dim    = RGB565(148, 142, 132);
        p.accent = RGB565(122, 220, 132);
        p.warn   = RGB565(255, 192, 68);
        p.bad    = RGB565(240, 82, 72);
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

/* --- State --- */
static const StorageFeature_t *s_api;
static AshSave_t s_sv;
static uint8_t  s_has_save;
static uint8_t  s_save_dirty;
static uint32_t s_last_save_ms;

static uint8_t  s_scr;
static uint8_t  s_red_nv;
static uint8_t  s_dirty;
static uint8_t  s_ret_scr;
static uint8_t  s_rig_x;
static uint32_t s_anim_ms;

/* Scavenge timing mini-game */
static uint8_t  s_scav_pos;
static int8_t   s_scav_dir;
static uint8_t  s_scav_tgt;
static uint8_t  s_scav_tries;
static uint32_t s_scav_ms;

/* Messages */
static char s_ev1[22];
static char s_ev2[22];
static char s_ev3[22];
static char s_msg[22];

/* --- Save helpers --- */
static void flush_save(uint32_t now, bool force)
{
    if (!s_save_dirty || !s_api) { return; }
    if (!force && s_last_save_ms != 0u && (now - s_last_save_ms) < STORE_COOLDOWN_MS) { return; }
    s_sv.magic = STORE_MAGIC;
    s_api->save(STORE_KEY, &s_sv, sizeof(s_sv));
    s_save_dirty   = 0;
    s_last_save_ms = now;
    s_has_save     = s_sv.active;
}

static void show_ev(const char *a, const char *b, const char *c, uint8_t after)
{
    c_cpy(s_ev1, a, sizeof(s_ev1));
    c_cpy(s_ev2, b, sizeof(s_ev2));
    c_cpy(s_ev3, c, sizeof(s_ev3));
    s_ret_scr = after;
    s_scr     = SCR_EVENT;
}

static void start_new_run(uint8_t role)
{
    c_zero(&s_sv, sizeof(s_sv));
    s_sv.magic   = STORE_MAGIC;
    s_sv.active  = 1;
    s_sv.role    = role;
    s_sv.health  = 100;
    s_sv.day     = 1;
    s_sv.fuel    = (role == 1) ? 75 : 60;
    s_sv.food    = (role == 2) ? 240 : 180;
    s_sv.ammo    = (role == 2) ? 30 : 20;
    s_sv.parts   = (role == 1) ? 4 : 2;
    s_sv.meds    = 2;
    s_sv.cred    = (role == 0) ? 500 : (role == 1 ? 260 : 140);
    s_save_dirty = 1;
    s_has_save   = 1;
    c_cpy(s_msg, "LEAVING DEAD CITY", sizeof(s_msg));
    s_scr = SCR_DRIVE;
}

static const char *hp_str(void)
{
    if (s_sv.health >= 70) { return "OK"; }
    if (s_sv.health >= 45) { return "FAIR"; }
    if (s_sv.health >= 20) { return "LOW"; }
    return "CRIT";
}

static void check_fail(uint32_t now)
{
    if (s_sv.health == 0) {
        s_sv.active = 0;
        s_save_dirty = 1;
        flush_save(now, false);
        c_cpy(s_ev1, "CREW DID NOT SURVIVE", sizeof(s_ev1));
        s_scr = SCR_OVER;
    } else if (s_sv.fuel == 0 && s_sv.ammo < 2) {
        s_sv.active = 0;
        s_save_dirty = 1;
        flush_save(now, false);
        c_cpy(s_ev1, "DRY TANK & NO AMMO", sizeof(s_ev1));
        s_scr = SCR_OVER;
    }
}

static void consume_turn(uint8_t days, uint8_t fuel_cost)
{
    uint16_t eat = (uint16_t)(days * (s_sv.rations == 0 ? 12 : (s_sv.rations == 1 ? 8 : 5)));
    s_sv.day = (uint16_t)(s_sv.day + days);
    s_sv.fuel = (s_sv.fuel > fuel_cost) ? (uint16_t)(s_sv.fuel - fuel_cost) : 0;

    if (s_sv.food >= eat) {
        s_sv.food = (uint16_t)(s_sv.food - eat);
        if (s_sv.rations == 0 && s_sv.health < 100) {
            s_sv.health = (uint8_t)((s_sv.health + 2 > 100) ? 100 : s_sv.health + 2);
        }
    } else {
        s_sv.food = 0;
        uint8_t d = (uint8_t)(days * 6);
        s_sv.health = (s_sv.health > d) ? (uint8_t)(s_sv.health - d) : 0;
    }
    if (s_sv.pace == 2) {
        uint8_t d = (uint8_t)(days * 2);
        s_sv.health = (s_sv.health > d) ? (uint8_t)(s_sv.health - d) : 0;
    }
    if (s_sv.rations == 2 && s_sv.health > 2) {
        s_sv.health -= 2;
    }
}

static void random_event(void)
{
    uint32_t r = (uint32_t)Random(100);
    if (r < 26u) { return; }
    if (r < 36u) {
        if (s_sv.parts > 0) {
            s_sv.parts--;
            show_ev("BLOWN TIRE!", "USED 1 SPARE PART", "BACK ON HIGHWAY", SCR_DRIVE);
        } else {
            s_sv.day += 2;
            uint8_t dmg = (s_sv.role == 1) ? 5 : 10;
            s_sv.health = (s_sv.health > dmg) ? (uint8_t)(s_sv.health - dmg) : 0;
            show_ev("BLOWN TIRE!", "NO SPARE PARTS", "DELAYED 2 DAYS", SCR_DRIVE);
        }
    } else if (r < 46u) {
        s_sv.day += 1;
        s_sv.health = (s_sv.health > 9) ? (uint8_t)(s_sv.health - 9) : 0;
        show_ev("RAD DUST STORM!", "FILTERS CLOGGED", "-9 HEALTH  +1 DAY", SCR_DRIVE);
    } else if (r < 55u) {
        uint16_t lf = (s_sv.fuel > 8) ? 8 : s_sv.fuel;
        s_sv.fuel -= lf;
        show_ev("FUEL LEAK!", "CRACKED LINE", "LOST UP TO 8 GAL", SCR_DRIVE);
    } else if (r < 65u) {
        if (s_sv.ammo >= 5) {
            s_sv.ammo -= 5;
            show_ev("RAIDER AMBUSH!", "FIRED 5 ROUNDS", "DROVE THEM OFF", SCR_DRIVE);
        } else {
            uint16_t lc = (s_sv.cred > 30) ? 30 : s_sv.cred;
            uint16_t lf = (s_sv.food > 25) ? 25 : s_sv.food;
            s_sv.cred -= lc; s_sv.food -= lf;
            show_ev("RAIDER AMBUSH!", "OUT OF AMMO", "LOST CRED & RATIONS", SCR_DRIVE);
        }
    } else if (r < 73u) {
        s_sv.health = (s_sv.health > 12) ? (uint8_t)(s_sv.health - 12) : 0;
        show_ev("TAINTED WATER!", "BAD CISTERN FIND", "-12 HEALTH", SCR_DRIVE);
    } else if (r < 81u) {
        if (s_sv.meds > 0) {
            s_sv.meds--;
            show_ev("FEVER/INFECTION!", "USED 1 MEDKIT", "CREW STABILIZED", SCR_DRIVE);
        } else {
            s_sv.health = (s_sv.health > 18) ? (uint8_t)(s_sv.health - 18) : 0;
            show_ev("FEVER/INFECTION!", "NO MEDS LEFT", "-18 HEALTH", SCR_DRIVE);
        }
    } else if (r < 89u) {
        s_sv.fuel += 10; s_sv.food += 30;
        show_ev("SUPPLY CACHE!", "ABANDONED VAN", "+10 FUEL +30 FOOD", SCR_DRIVE);
    } else if (r < 95u) {
        s_sv.day += 1;
        show_ev("EMP BLACKOUT!", "ENGINE STALLED", "REBOOTED +1 DAY", SCR_DRIVE);
    } else {
        if (s_sv.parts > 0) { s_sv.parts--; }
        s_sv.day += (s_sv.role == 1) ? 1 : 2;
        show_ev("BROKEN AXLE!", "WELDED ON SHOULDER", "TOUGH REPAIR", SCR_DRIVE);
    }
}

static void do_drive(uint32_t now)
{
    if (s_sv.fuel == 0) {
        c_cpy(s_msg, "NO FUEL! 3:SCAVENGE", sizeof(s_msg));
        check_fail(now);
        return;
    }
    uint8_t days = 2;
    uint16_t step = (uint16_t)(s_sv.pace == 0 ? 65 : (s_sv.pace == 1 ? 85 : 110));
    uint8_t fcost = (uint8_t)(s_sv.pace == 0 ? 6 : (s_sv.pace == 1 ? 9 : 12));
    if (s_sv.role == 1 && fcost > 1) { fcost--; }

    consume_turn(days, fcost);
    s_rig_x = (uint8_t)((s_rig_x + 14) % 128);

    uint16_t target = k_stops[s_sv.next_st].miles;
    if ((int)s_sv.miles + (int)step >= (int)target) {
        s_sv.miles = target;
        s_save_dirty = 1;
        flush_save(now, false);

        uint8_t t = k_stops[s_sv.next_st].type;
        if (t == LM_WIN) {
            s_sv.active = 0;
            s_save_dirty = 1;
            flush_save(now, false);
            s_scr = SCR_WIN;
            return;
        } else if (t == LM_OUTPOST) {
            c_cpy(s_msg, k_stops[s_sv.next_st].name, sizeof(s_msg));
            s_sv.next_st++;
            s_scr = SCR_OUTPOST;
            return;
        } else if (t == LM_HAZARD) {
            c_cpy(s_msg, k_stops[s_sv.next_st].name, sizeof(s_msg));
            s_sv.next_st++;
            s_scr = SCR_HAZARD;
            return;
        } else {
            show_ev("CHECKPOINT REACHED", k_stops[s_sv.next_st].name, "PRESS ANY KEY", SCR_DRIVE);
            s_sv.next_st++;
            check_fail(now);
            return;
        }
    }

    s_sv.miles = (uint16_t)(s_sv.miles + step);
    c_cpy(s_msg, "INTERSTATE OPEN...", sizeof(s_msg));
    random_event();
    check_fail(now);
}

static void start_scav(uint32_t now)
{
    if (s_sv.ammo < 2) {
        c_cpy(s_msg, "NEED 2 AMMO TO SCAV", sizeof(s_msg));
        return;
    }
    s_scav_pos   = 0;
    s_scav_dir   = 1;
    s_scav_tgt   = (uint8_t)(4 + (int)Random(11));
    s_scav_tries = 3;
    s_scav_ms    = now + 75u;
    c_cpy(s_msg, "M/1:GRAB ON TARGET", sizeof(s_msg));
    s_scr        = SCR_SCAV;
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

static void draw_footer(const char *t, const Pal_t *p)
{
    ST7735S_FillRect(0, 117, 128, 11, p->bar);
    UI_PrintString(t, 2, 119, p->text, p->bar, 1);
}

static void draw_highway_strip(const Pal_t *p)
{
    ST7735S_FillRect(0, 12, 128, 22, p->sky);
    ST7735S_FillRect(100, 16, 8, 8, p->warn); /* hazy sun */
    /* Ruined skyline silhouettes */
    ST7735S_FillRect(10, 22, 10, 12, p->bar);
    ST7735S_FillRect(22, 26, 8, 8, p->bar);
    ST7735S_FillRect(60, 20, 12, 14, p->bar);
    ST7735S_FillRect(74, 27, 10, 7, p->bar);
    /* Cracked highway */
    ST7735S_FillRect(0, 34, 128, 12, p->road);
    for (int i = 0; i < 128; i += 16) {
        ST7735S_FillRect((uint8_t)((i + 128 - ((int)s_rig_x % 16)) % 128), 40, 7, 1, p->dash);
    }
    /* Tiny overland rig/truck */
    uint8_t rx = s_rig_x;
    ST7735S_FillRect(rx, 31, 14, 7, p->dim);               /* cargo box */
    ST7735S_FillRect((uint8_t)(rx + 2), 29, 8, 2, p->text);/* roof rack */
    ST7735S_FillRect((uint8_t)(rx + 14), 33, 6, 5, p->warn);/* cab */
    ST7735S_FillRect((uint8_t)(rx + 2), 38, 4, 3, p->bg);  /* rear wheel */
    ST7735S_FillRect((uint8_t)(rx + 15), 38, 4, 3, p->bg); /* front wheel */
}

static void draw_screen(const Pal_t *p)
{
    char b[24];
    char *o;
    ST7735S_FillRect(0, 0, 128, 128, p->bg);

    if (s_scr == SCR_TITLE) {
        draw_bar("ASHRUN", "*:NV", p);
        draw_highway_strip(p);
        UI_PrintString("1. NEW RUN", 6, 54, p->text, p->bg, 1);
        if (s_has_save) {
            o = c_add(b, "2. CONTINUE ");
            c_u32(o, s_sv.miles);
            UI_PrintString(b, 6, 66, p->accent, p->bg, 1);
        } else {
            UI_PrintString("2. NO SAVED RUN", 6, 66, p->dim, p->bg, 1);
        }
        UI_PrintString("GOAL: 1500 MILES", 6, 84, p->warn, p->bg, 1);
        UI_PrintString("TO SAFE ZONE 9", 6, 94, p->dim, p->bg, 1);
        draw_footer("1-2:START  EX:EXIT", p);
    } else if (s_scr == SCR_ROLE) {
        draw_bar("PICK ROLE", "*:NV", p);
        UI_PrintString("1. BROKER   $500 1X", 4, 26, p->text, p->bg, 1);
        UI_PrintString("   HIGH TRADE CRED", 4, 36, p->dim, p->bg, 1);
        UI_PrintString("2. MECHANIC $260 2X", 4, 52, p->text, p->bg, 1);
        UI_PrintString("   4 PRT -1 FUEL/DR", 4, 62, p->dim, p->bg, 1);
        UI_PrintString("3. SCAV     $140 3X", 4, 78, p->text, p->bg, 1);
        UI_PrintString("   BEST LOOT YIELD", 4, 88, p->dim, p->bg, 1);
        draw_footer("1-3:PICK   EX:BACK", p);
    } else if (s_scr == SCR_DRIVE) {
        o = c_add(b, "M:");
        o = c_u32(o, s_sv.miles);
        o = c_add(o, " D:");
        c_u32(o, s_sv.day);
        draw_bar(b, hp_str(), p);
        draw_highway_strip(p);
        UI_PrintString(s_msg, 2, 49, p->accent, p->bg, 1);
        UI_PrintString("1:DRIVE   2:CAMP", 4, 61, p->text, p->bg, 1);
        UI_PrintString("3:SCAV    4:PACE", 4, 72, p->text, p->bg, 1);
        UI_PrintString("5:GEAR    0:SAVE", 4, 83, p->text, p->bg, 1);
        o = c_add(b, k_pace_n[s_sv.pace]);
        o = c_add(o, "/");
        o = c_add(o, k_rat_n[s_sv.rations]);
        o = c_add(o, " G:");
        c_u32(o, s_sv.fuel);
        UI_PrintString(b, 4, 97, p->warn, p->bg, 1);
        o = c_add(b, "F:"); o = c_u32(o, s_sv.food);
        o = c_add(o, " A:"); o = c_u32(o, s_sv.ammo);
        o = c_add(o, " N:"); c_u32(o, k_stops[s_sv.next_st].miles);
        UI_PrintString(b, 4, 107, p->dim, p->bg, 1);
        draw_footer("1-5:ACT 0:SV *:NV", p);
    } else if (s_scr == SCR_GEAR) {
        draw_bar("RIG GEAR", hp_str(), p);
        o = c_add(b, "FUEL:   "); c_u32(o, s_sv.fuel);  UI_PrintString(b, 6, 20, p->text, p->bg, 1);
        o = c_add(b, "RATION: "); c_u32(o, s_sv.food);  UI_PrintString(b, 6, 32, p->text, p->bg, 1);
        o = c_add(b, "AMMO:   "); c_u32(o, s_sv.ammo);  UI_PrintString(b, 6, 44, p->text, p->bg, 1);
        o = c_add(b, "PARTS:  "); c_u32(o, s_sv.parts); UI_PrintString(b, 6, 56, p->text, p->bg, 1);
        o = c_add(b, "MEDS:   "); c_u32(o, s_sv.meds);  UI_PrintString(b, 6, 68, p->text, p->bg, 1);
        o = c_add(b, "CRED:  $"); c_u32(o, s_sv.cred);  UI_PrintString(b, 6, 80, p->warn, p->bg, 1);
        o = c_add(b, "ROLE: ");   c_add(o, k_role_n[s_sv.role]); UI_PrintString(b, 6, 94, p->accent, p->bg, 1);
        draw_footer("ANY KEY: BACK", p);
    } else if (s_scr == SCR_SCAV) {
        draw_bar("SCAVENGE", "*:NV", p);
        UI_PrintString("HIT M IN GREEN ZONE", 6, 22, p->warn, p->bg, 1);
        ST7735S_FillRect(6, 50, 116, 12, p->bar);
        ST7735S_FillRect((uint8_t)(6 + s_scav_tgt * 6), 50, 16, 12, p->accent);
        ST7735S_FillRect((uint8_t)(6 + s_scav_pos * 6), 46, 6, 20, p->warn);
        o = c_add(b, "TRIES: "); c_u32(o, s_scav_tries);
        UI_PrintString(b, 6, 76, p->text, p->bg, 1);
        o = c_add(b, "AMMO:  "); c_u32(o, s_sv.ammo);
        UI_PrintString(b, 6, 88, p->dim, p->bg, 1);
        UI_PrintString(s_msg, 6, 102, p->accent, p->bg, 1);
        draw_footer("M/1:SCAV   EX:DONE", p);
    } else if (s_scr == SCR_OUTPOST) {
        o = c_add(b, "$"); c_u32(o, s_sv.cred);
        draw_bar(s_msg, b, p);
        UI_PrintString("1. FUEL +15G   $25", 4, 22, p->text, p->bg, 1);
        UI_PrintString("2. RATION +60  $20", 4, 34, p->text, p->bg, 1);
        UI_PrintString("3. AMMO +15    $15", 4, 46, p->text, p->bg, 1);
        UI_PrintString("4. PARTS +1    $30", 4, 58, p->text, p->bg, 1);
        UI_PrintString("5. MEDS +1     $25", 4, 70, p->text, p->bg, 1);
        o = c_add(b, "G:"); o = c_u32(o, s_sv.fuel);
        o = c_add(o, " F:"); o = c_u32(o, s_sv.food);
        o = c_add(o, " P:"); c_u32(o, s_sv.parts);
        UI_PrintString(b, 4, 92, p->dim, p->bg, 1);
        draw_footer("1-5:BUY    EX:ROAD", p);
    } else if (s_scr == SCR_HAZARD) {
        draw_bar(s_msg, "*:NV", p);
        UI_PrintString("ROAD BLOCKED:", 6, 22, p->warn, p->bg, 1);
        UI_PrintString("1. PUSH / CROSS", 6, 40, p->text, p->bg, 1);
        UI_PrintString("2. DETOUR (-8 FUEL)", 6, 54, p->text, p->bg, 1);
        UI_PrintString("3. BRIBE / TOLL $35", 6, 68, p->text, p->bg, 1);
        o = c_add(b, "CRED: $"); c_u32(o, s_sv.cred);
        UI_PrintString(b, 6, 90, p->accent, p->bg, 1);
        draw_footer("1-3:CHOOSE", p);
    } else if (s_scr == SCR_EVENT) {
        draw_bar("ROAD EVENT", "*:NV", p);
        UI_PrintString(s_ev1, 6, 34, p->warn, p->bg, 1);
        UI_PrintString(s_ev2, 6, 52, p->text, p->bg, 1);
        UI_PrintString(s_ev3, 6, 70, p->accent, p->bg, 1);
        draw_footer("PRESS ANY KEY", p);
    } else if (s_scr == SCR_WIN) {
        uint32_t mult = (uint32_t)(s_sv.role + 1);
        uint32_t score = ((uint32_t)s_sv.fuel * 4u + (uint32_t)s_sv.food + (uint32_t)s_sv.ammo * 2u +
                          (uint32_t)s_sv.parts * 35u + (uint32_t)s_sv.meds * 40u + (uint32_t)s_sv.cred +
                          (uint32_t)s_sv.health * 6u) * mult;
        draw_bar("SAFE ZONE 9", "1500MI", p);
        UI_PrintString("MADE IT ALIVE!", 6, 22, p->accent, p->bg, 1);
        o = c_add(b, "ROLE: "); c_add(o, k_role_n[s_sv.role]);
        UI_PrintString(b, 6, 40, p->text, p->bg, 1);
        o = c_add(b, "MULT: "); c_u32(o, mult); c_add(o, "X");
        UI_PrintString(b, 6, 52, p->dim, p->bg, 1);
        o = c_add(b, "SCORE: "); c_u32(o, score);
        UI_PrintString(b, 6, 72, p->warn, p->bg, 1);
        draw_footer("M/EX: TITLE MENU", p);
    } else {
        draw_bar("GAME OVER", "*:NV", p);
        UI_PrintString(s_ev1, 6, 36, p->bad, p->bg, 1);
        o = c_add(b, "MILES: "); c_u32(o, s_sv.miles);
        UI_PrintString(b, 6, 56, p->text, p->bg, 1);
        UI_PrintString("SAVE CLEARED", 6, 76, p->dim, p->bg, 1);
        draw_footer("M/EX: TITLE MENU", p);
    }
}

/* --- USER_APP callbacks --- */
static void enter(void)
{
    s_api = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
    c_zero(&s_sv, sizeof(s_sv));
    if (s_api && (uint32_t)s_api->load(STORE_KEY, &s_sv, sizeof(s_sv)) == (uint32_t)sizeof(s_sv) &&
        s_sv.magic == STORE_MAGIC && s_sv.active) {
        s_has_save = 1;
    } else {
        c_zero(&s_sv, sizeof(s_sv));
        s_has_save = 0;
    }
    s_save_dirty   = 0;
    s_last_save_ms = 0u;
    s_scr          = SCR_TITLE;
    s_rig_x        = 20;
    s_anim_ms      = gAppsUptimeMs + 300u;
    s_msg[0]       = '\0';
    s_dirty        = 1;
}

static AppsResult_t key(KEY_Code_t k)
{
    uint32_t now = gAppsUptimeMs;
    if (k == KEY_STAR) {
        s_red_nv = s_red_nv ? 0 : 1;
        s_dirty = 1;
        return APPS_STAY;
    }

    if (s_scr == SCR_TITLE) {
        if (k == KEY_ACT_EXIT) { return APPS_EXIT; }
        if (k == KEY_1) { s_scr = SCR_ROLE; }
        else if (k == KEY_2 && s_has_save) {
            c_cpy(s_msg, "BACK ON THE ROAD", sizeof(s_msg));
            s_scr = SCR_DRIVE;
        }
    } else if (s_scr == SCR_ROLE) {
        if (k == KEY_ACT_EXIT) { s_scr = SCR_TITLE; }
        else if (k == KEY_1) { start_new_run(0); }
        else if (k == KEY_2) { start_new_run(1); }
        else if (k == KEY_3) { start_new_run(2); }
    } else if (s_scr == SCR_DRIVE) {
        if (k == KEY_1) { do_drive(now); }
        else if (k == KEY_2) {
            consume_turn(2, 0);
            s_sv.health = (uint8_t)((s_sv.health + 12 > 100) ? 100 : s_sv.health + 12);
            c_cpy(s_msg, "CAMPED 2 DAYS +HP", sizeof(s_msg));
            check_fail(now);
        } else if (k == KEY_3) { start_scav(now); }
        else if (k == KEY_4) {
            s_sv.pace = (uint8_t)((s_sv.pace + 1) % 3);
            if (s_sv.pace == 0) { s_sv.rations = (uint8_t)((s_sv.rations + 1) % 3); }
            c_cpy(s_msg, "PACE/RATION CHANGED", sizeof(s_msg));
        } else if (k == KEY_5) { s_scr = SCR_GEAR; }
        else if (k == KEY_0 || k == KEY_ACT_EXIT) {
            s_save_dirty = 1;
            flush_save(now, false);
            s_scr = SCR_TITLE;
        }
    } else if (s_scr == SCR_GEAR) {
        s_scr = SCR_DRIVE;
    } else if (s_scr == SCR_SCAV) {
        if (k == KEY_ACT_EXIT || s_scav_tries == 0) {
            s_scr = SCR_DRIVE;
        } else if ((k == KEY_ACT_MENU || k == KEY_1) && s_sv.ammo >= 2) {
            s_sv.ammo -= 2;
            s_scav_tries--;
            if (s_scav_pos >= s_scav_tgt && s_scav_pos <= (uint8_t)(s_scav_tgt + 2)) {
                uint8_t bonus = (s_sv.role == 2) ? 1 : 0;
                uint32_t loot = (uint32_t)Random(3);
                if (loot == 0u) { s_sv.fuel += (uint16_t)(8 + bonus * 4); c_cpy(s_msg, "FOUND FUEL!", sizeof(s_msg)); }
                else if (loot == 1u) { s_sv.food += (uint16_t)(30 + bonus * 20); c_cpy(s_msg, "FOUND RATIONS!", sizeof(s_msg)); }
                else { s_sv.parts++; c_cpy(s_msg, "FOUND SPARE PART!", sizeof(s_msg)); }
            } else {
                c_cpy(s_msg, "NOTHING FOUND", sizeof(s_msg));
            }
            if (s_scav_tries == 0) { s_scr = SCR_DRIVE; check_fail(now); }
        }
    } else if (s_scr == SCR_OUTPOST) {
        if (k == KEY_ACT_EXIT) { s_scr = SCR_DRIVE; }
        else if (k == KEY_1 && s_sv.cred >= 25) { s_sv.cred -= 25; s_sv.fuel += 15; }
        else if (k == KEY_2 && s_sv.cred >= 20) { s_sv.cred -= 20; s_sv.food += 60; }
        else if (k == KEY_3 && s_sv.cred >= 15) { s_sv.cred -= 15; s_sv.ammo += 15; }
        else if (k == KEY_4 && s_sv.cred >= 30) { s_sv.cred -= 30; s_sv.parts++; }
        else if (k == KEY_5 && s_sv.cred >= 25) { s_sv.cred -= 25; s_sv.meds++; }
    } else if (s_scr == SCR_HAZARD) {
        if (k == KEY_1) {
            if ((uint32_t)Random(100) < 38u) {
                if (s_sv.parts > 0) { s_sv.parts--; }
                else { s_sv.health = (s_sv.health > 14) ? (uint8_t)(s_sv.health - 14) : 0; }
                show_ev("ROUGH CROSSING!", "RIG TOOK DAMAGE", "CHECK GEAR/HP", SCR_DRIVE);
                check_fail(now);
            } else { show_ev("CLEARED HAZARD!", "GOOD DRIVING", "NO LOSSES", SCR_DRIVE); }
        } else if (k == KEY_2) {
            s_sv.fuel = (s_sv.fuel > 8) ? (uint16_t)(s_sv.fuel - 8) : 0;
            s_sv.day += 2;
            show_ev("DETOUR TAKEN", "-8 FUEL  +2 DAYS", "SAFE ROUTE", SCR_DRIVE);
            check_fail(now);
        } else if (k == KEY_3 && s_sv.cred >= 35) {
            s_sv.cred -= 35;
            show_ev("TOLL PAID ($35)", "WAVED RIGHT THRU", "SAFE PASSAGE", SCR_DRIVE);
        }
    } else if (s_scr == SCR_EVENT) {
        s_scr = s_ret_scr;
        check_fail(now);
    } else if (s_scr == SCR_WIN || s_scr == SCR_OVER) {
        if (k == KEY_ACT_MENU || k == KEY_ACT_EXIT) { s_scr = SCR_TITLE; }
    }

    s_dirty = 1;
    return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
    uint32_t now = gAppsUptimeMs;
    flush_save(now, false);

    if (s_scr == SCR_SCAV && (int32_t)(now - s_scav_ms) >= 0) {
        s_scav_ms = now + 75u;
        int np = (int)s_scav_pos + (int)s_scav_dir;
        if (np <= 0) { np = 0; s_scav_dir = 1; }
        else if (np >= 18) { np = 18; s_scav_dir = -1; }
        s_scav_pos = (uint8_t)np;
        s_dirty = 1;
    } else if (s_scr == SCR_DRIVE && (int32_t)(now - s_anim_ms) >= 0) {
        s_anim_ms = now + 450u;
        s_rig_x = (uint8_t)((s_rig_x + 2) % 128);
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
    if (s_sv.active) { s_save_dirty = 1; }
    flush_save(gAppsUptimeMs, true);
}

USER_APP("ASHRUN", enter, key, tick, leave, "DYSTOPIAN ROAD SURVIVAL");

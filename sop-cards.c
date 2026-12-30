// SOP CARDS: Offline pocket flip-cards with DAY / RED NIGHT-VISION toggle.
#include "app/userapp.h"

#define APP_VERSION "1.0"

#define CARD_COUNT 6
#define CARD_ROWS  10

typedef struct {
    const char *title;
    const char *rows[CARD_ROWS];
    uint8_t     accent[CARD_ROWS]; /* 0=body, 1=heading/key, 2=warn/alert */
} SopCard_t;

static const SopCard_t s_cards[CARD_COUNT] = {
    {
        "WATER FM 21-76",
        {
            "1. PRE-FILTER CLOTH",
            "   SETTLE SILT FIRST",
            "2. BOIL: 1 MIN FULL",
            "   3 MIN IF >6500 FT",
            "3. BLEACH UNSCENTED:",
            "   2 DROPS/L CLEAR",
            "   4 DROPS/L CLOUDY",
            "   OR COLD; WAIT 30M",
            "4. 0.1-0.2 UM FILTER",
            "5. SODIS: 6H SUN PET"
        },
        { 1, 0, 1, 0, 1, 0, 0, 0, 1, 1 }
    },
    {
        "MARCH TRAUMA",
        {
            "M: MASSIVE BLEED",
            "   HIGH+TIGHT TQ/PACK",
            "   NOTE TQ TIME!",
            "A: AIRWAY",
            "   TILT/JAW, CLEAR",
            "R: RESPIRATION",
            "   SEAL CHEST WOUNDS",
            "C: CIRCULATION/SHOCK",
            "   STOP BLEED, FLAT",
            "H: HYPOTHERMIA/HEAD"
        },
        { 2, 0, 2, 1, 0, 1, 0, 1, 0, 1 }
    },
    {
        "3D ALERT",
        {
            "CONTACT PROCEDURE:",
            "1. COVER FIRST!",
            "   ASSESS & STAY LOW",
            "2. SHORT BURST <10S:",
            "   - WHO (CALLSIGN)",
            "   - LOC & DIRECTION",
            "   - WHAT (THREAT)",
            "   - NEEDS (MED/HELP)",
            "3. BREAK CONTACT ->",
            "   RP: [SET OFFLINE]"
        },
        { 2, 2, 0, 1, 0, 0, 0, 0, 1, 2 }
    },
    {
        "PATROL / SLLS",
        {
            "BRIEF BEFORE MOVE:",
            "  ROLES / TIME / RP",
            "  GMRS: CH 2-3-4",
            "  + CH 1 HQ DUAL-WCH",
            "SLLS PAUSE:",
            "  S-STOP   L-LOOK",
            "  L-LISTEN S-SMELL",
            "CHALLENGE / PASS:",
            "  [SET OFFLINE]",
            "  NO CODES IN RADIO"
        },
        { 1, 0, 0, 0, 1, 0, 0, 1, 2, 2 }
    },
    {
        "GMRS ON-BASE",
        {
            "CH1 HQ   462.5500",
            "CH2 P-A  462.5750",
            "CH3 P-B  462.6000",
            "CH4 SUP  462.6250",
            "CH5 MNT  462.5625",
            "CH6 LPI  467.5625",
            "CH7 FAM  467.6375",
            "CH8 COR  462.6750",
            "TONES: [SET OFFLINE]",
            "TX ONLY IF LICENSED"
        },
        { 1, 0, 0, 0, 0, 2, 0, 0, 1, 2 }
    },
    {
        "PACE / COLD",
        {
            "COLDER LAYERING:",
            "  CLEAN, OVERHEAT NO",
            "  LAYERS, DRY, REPAIR",
            "CO SAFETY:",
            "  VENT ANY FLAME HEAT",
            "CHECK-IN CADENCE:",
            "  [SET OFFLINE]",
            "MISSED CALL:",
            "  ALT CH / RETRY +15M",
            "  ESCALATE PER PLAN"
        },
        { 1, 0, 0, 2, 2, 1, 2, 1, 0, 0 }
    }
};

static uint8_t s_card;
static bool    s_night;
static bool    s_redraw;

static void draw_card(void)
{
    const SopCard_t *c = &s_cards[s_card];
    uint16_t bg, bar, hdr_fg, body_fg, acc_fg, warn_fg, foot_fg;
    char idx[4];
    int i;

    if (s_night) {
        /* Dim tactical red night-vision palette */
        bg      = RGB565(0, 0, 0);
        bar     = RGB565(56, 0, 0);
        hdr_fg  = RGB565(210, 0, 0);
        body_fg = RGB565(150, 0, 0);
        acc_fg  = RGB565(235, 0, 0);
        warn_fg = RGB565(255, 24, 24);
        foot_fg = RGB565(110, 0, 0);
    } else {
        /* High-contrast daylight / tactical dark palette */
        bg      = RGB565(8, 10, 8);
        bar     = RGB565(42, 54, 34);
        hdr_fg  = RGB565(255, 255, 255);
        body_fg = COLOR_TEXT;
        acc_fg  = COLOR_WARN;
        warn_fg = COLOR_RX;
        foot_fg = COLOR_DIM;
    }

    if ((s_card == 1 || s_card == 2) && !s_night)
        warn_fg = COLOR_TX;

    ST7735S_FillRect(0, 0, 128, 128, bg);

    /* Top header bar (12 px tall) */
    ST7735S_FillRect(0, 0, 128, 12, bar);
    UI_PrintString(c->title, 2, 2, hdr_fg, bar, 1);

    idx[0] = (char)('1' + s_card);
    idx[1] = '/';
    idx[2] = (char)('0' + CARD_COUNT);
    idx[3] = '\0';
    UI_PrintString(idx, 108, 2, acc_fg, bar, 1);

    /* 10 card body lines (up to 21 chars each, 6x8 font) */
    for (i = 0; i < CARD_ROWS; i++) {
        uint16_t col = body_fg;
        if (c->accent[i] == 1)
            col = acc_fg;
        else if (c->accent[i] == 2)
            col = warn_fg;

        UI_PrintString(c->rows[i], 1, 15 + i * 10, col, bg, 1);
    }

    /* Bottom hint bar (12 px tall) */
    ST7735S_FillRect(0, 115, 128, 1, bar);
    ST7735S_FillRect(0, 116, 128, 12, bg);
    UI_PrintString(s_night ? "UP/DN:CARD *:DAY EXIT" : "UP/DN:CARD *:NV  EXIT",
                   1, 118, foot_fg, bg, 1);
}

static void enter(void)
{
    s_card = 0;
    s_night = false;
    s_redraw = true;
}

static void leave(void)
{
}

static AppsResult_t key(KEY_Code_t k)
{
    int d = KEY_Digit(k);

    if (k == KEY_ACT_EXIT)
        return APPS_EXIT;

    if (d >= 1 && d <= CARD_COUNT) {
        if ((uint8_t)(d - 1) != s_card) {
            s_card = (uint8_t)(d - 1);
            s_redraw = true;
        }
        return APPS_STAY;
    }

    if (k == KEY_ACT_UP) {
        s_card = (s_card == 0) ? (CARD_COUNT - 1) : (uint8_t)(s_card - 1);
        s_redraw = true;
        return APPS_STAY;
    }

    if (k == KEY_ACT_DOWN || k == KEY_ACT_MENU) {
        s_card = (uint8_t)((s_card + 1) % CARD_COUNT);
        s_redraw = true;
        return APPS_STAY;
    }

    if (k == KEY_STAR) {
        s_night = !s_night;
        s_redraw = true;
        return APPS_STAY;
    }

    return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
    if (full || s_redraw) {
        draw_card();
        s_redraw = false;
    }
    return APPS_STAY;
}

USER_APP("SOP CARDS", enter, key, tick, leave,
         "UP/DN  PREV/NEXT\n"
         "MENU  NEXT CARD\n"
         "1-6  JUMP TO CARD\n"
         "*  DAY / RED NV\n"
         "EXIT  LEAVE\n"
         "NO CODES OR ADDRESSES");

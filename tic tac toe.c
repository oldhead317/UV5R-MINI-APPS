// TIC TAC TOE: 1P (CPU) & 2P pass-and-play on keys 1-9 with DAY/RED NV modes.
#include "app/userapp.h"

#define APP_VERSION "1.0"

#define GRID_X      25
#define GRID_Y      14
#define CELL_SZ     24
#define GAP_SZ      3
#define CPU_WAIT_MS 320u

static const uint8_t s_wins[8][3] = {
    { 0, 1, 2 }, { 3, 4, 5 }, { 6, 7, 8 }, /* rows */
    { 0, 3, 6 }, { 1, 4, 7 }, { 2, 5, 8 }, /* cols */
    { 0, 4, 8 }, { 2, 4, 6 }               /* diags */
};

/* App state (~24 bytes RAM total) */
static uint8_t  s_board[9];    /* 0=empty, 1=X, 2=O */
static uint8_t  s_turn;        /* 1=X, 2=O */
static uint8_t  s_winner;      /* 0=none, 1=X, 2=O, 3=draw */
static uint8_t  s_win_line;    /* 0..7 when s_winner is 1 or 2 */
static uint8_t  s_vs_cpu;      /* 1=1P CPU, 0=2P */
static uint8_t  s_sc_x;
static uint8_t  s_sc_o;
static uint8_t  s_sc_d;
static uint8_t  s_mute;
static uint8_t  s_night;
static uint8_t  s_redraw;
static uint32_t s_cpu_at_ms;

static void fmt_2(char *out, uint8_t v)
{
    if (v > 99u) v = 99u;
    out[0] = (char)('0' + (v / 10u));
    out[1] = (char)('0' + (v % 10u));
    out[2] = '\0';
}

static void reset_round(void)
{
    int i;
    for (i = 0; i < 9; i++) s_board[i] = 0;
    s_turn      = 1; /* X goes first */
    s_winner    = 0;
    s_win_line  = 0;
    s_cpu_at_ms = 0;
    s_redraw    = 1;
}

static void check_winner(void)
{
    int i;
    for (i = 0; i < 8; i++) {
        uint8_t a = s_board[s_wins[i][0]];
        uint8_t b = s_board[s_wins[i][1]];
        uint8_t c = s_board[s_wins[i][2]];
        if (a != 0u && a == b && b == c) {
            s_winner   = a;
            s_win_line = (uint8_t)i;
            if (a == 1u && s_sc_x < 99u) s_sc_x++;
            if (a == 2u && s_sc_o < 99u) s_sc_o++;
            if (!s_mute) RADIO_Beep((a == 1u) ? 1600 : 1100, 90);
            return;
        }
    }
    for (i = 0; i < 9; i++) {
        if (s_board[i] == 0u) return;
    }
    s_winner = 3; /* draw */
    if (s_sc_d < 99u) s_sc_d++;
    if (!s_mute) RADIO_Beep(620, 80);
}

static uint8_t find_winning_move(uint8_t who)
{
    int i;
    for (i = 0; i < 8; i++) {
        uint8_t c0 = s_board[s_wins[i][0]];
        uint8_t c1 = s_board[s_wins[i][1]];
        uint8_t c2 = s_board[s_wins[i][2]];
        if (c0 == who && c1 == who && c2 == 0u) return s_wins[i][2];
        if (c0 == who && c2 == who && c1 == 0u) return s_wins[i][1];
        if (c1 == who && c2 == who && c0 == 0u) return s_wins[i][0];
    }
    return 255u;
}

static void cpu_move(void)
{
    uint8_t mv;
    static const uint8_t corners[4] = { 0, 2, 6, 8 };
    int i;

    if (s_winner != 0u || s_turn != 2u) return;

    /* 1. Take winning move if available */
    mv = find_winning_move(2u);
    /* 2. Block X winning move */
    if (mv == 255u) mv = find_winning_move(1u);
    /* 3. Center */
    if (mv == 255u && s_board[4] == 0u) mv = 4u;
    /* 4. Any open corner */
    if (mv == 255u) {
        int start = Random(4);
        for (i = 0; i < 4; i++) {
            uint8_t idx = corners[(start + i) % 4];
            if (s_board[idx] == 0u) { mv = idx; break; }
        }
    }
    /* 5. Any remaining square */
    if (mv == 255u) {
        for (i = 0; i < 9; i++) {
            if (s_board[i] == 0u) { mv = (uint8_t)i; break; }
        }
    }

    if (mv < 9u) {
        s_board[mv] = 2u;
        if (!s_mute) RADIO_Beep(900, 35);
        check_winner();
        if (s_winner == 0u) s_turn = 1u;
        s_redraw = 1;
    }
}

static uint8_t is_win_cell(uint8_t idx)
{
    if (s_winner != 1u && s_winner != 2u) return 0u;
    return (idx == s_wins[s_win_line][0] ||
            idx == s_wins[s_win_line][1] ||
            idx == s_wins[s_win_line][2]);
}

static void draw_screen(void)
{
    uint16_t bg, bar, grid_col, hdr_fg, text_fg, dim_fg, x_col, o_col, win_bg;
    char hdr_r[5], n1[3], n2[3], n3[3], line[22];
    int r, c;

    if (s_night) {
        bg       = RGB565(0, 0, 0);
        bar      = RGB565(56, 0, 0);
        grid_col = RGB565(130, 0, 0);
        hdr_fg   = RGB565(215, 0, 0);
        text_fg  = RGB565(175, 0, 0);
        dim_fg   = RGB565(90, 0, 0);
        x_col    = RGB565(255, 24, 24);
        o_col    = RGB565(190, 0, 0);
        win_bg   = RGB565(70, 0, 0);
    } else {
        bg       = RGB565(8, 10, 8);
        bar      = RGB565(42, 54, 34);
        grid_col = RGB565(130, 145, 115);
        hdr_fg   = RGB565(255, 255, 255);
        text_fg  = COLOR_TEXT;
        dim_fg   = COLOR_DIM;
        x_col    = COLOR_TX;
        o_col    = COLOR_INFO;
        win_bg   = RGB565(22, 70, 28);
    }

    ST7735S_FillRect(0, 0, 128, 128, bg);
    ST7735S_FillRect(0, 0, 128, 12, bar);
    UI_PrintString("TIC TAC TOE", 2, 2, hdr_fg, bar, 1);

    hdr_r[0] = s_vs_cpu ? '1' : '2';
    hdr_r[1] = 'P';
    hdr_r[2] = ' ';
    hdr_r[3] = s_mute ? 'M' : 'S';
    hdr_r[4] = '\0';
    UI_PrintString(hdr_r, 100, 2, s_night ? x_col : COLOR_WARN, bar, 1);

    /* Draw 3x3 grid dividers */
    ST7735S_FillRect(GRID_X + CELL_SZ, GRID_Y, GAP_SZ, CELL_SZ * 3 + GAP_SZ * 2, grid_col);
    ST7735S_FillRect(GRID_X + CELL_SZ * 2 + GAP_SZ, GRID_Y, GAP_SZ, CELL_SZ * 3 + GAP_SZ * 2, grid_col);
    ST7735S_FillRect(GRID_X, GRID_Y + CELL_SZ, CELL_SZ * 3 + GAP_SZ * 2, GAP_SZ, grid_col);
    ST7735S_FillRect(GRID_X, GRID_Y + CELL_SZ * 2 + GAP_SZ, CELL_SZ * 3 + GAP_SZ * 2, GAP_SZ, grid_col);

    /* Draw cells */
    for (r = 0; r < 3; r++) {
        for (c = 0; c < 3; c++) {
            uint8_t idx = (uint8_t)(r * 3 + c);
            uint16_t cx = (uint16_t)(GRID_X + c * (CELL_SZ + GAP_SZ));
            uint16_t cy = (uint16_t)(GRID_Y + r * (CELL_SZ + GAP_SZ));
            uint16_t cbg = is_win_cell(idx) ? win_bg : bg;
            char ch[2];

            ST7735S_FillRect(cx, cy, CELL_SZ, CELL_SZ, cbg);
            if (s_board[idx] == 1u) {
                UI_PrintString("X", (uint16_t)(cx + 6), (uint16_t)(cy + 4), x_col, cbg, 2);
            } else if (s_board[idx] == 2u) {
                UI_PrintString("O", (uint16_t)(cx + 6), (uint16_t)(cy + 4), o_col, cbg, 2);
            } else {
                ch[0] = (char)('1' + idx);
                ch[1] = '\0';
                UI_PrintString(ch, (uint16_t)(cx + 9), (uint16_t)(cy + 8), dim_fg, cbg, 1);
            }
        }
    }

    /* Status line */
    if (s_winner == 1u) {
        UI_PrintString("X WINS!  MENU=NEW", 13, 95, x_col, bg, 1);
    } else if (s_winner == 2u) {
        UI_PrintString(s_vs_cpu ? "CPU WINS! MENU=NEW" : "O WINS!  MENU=NEW",
                       10, 95, o_col, bg, 1);
    } else if (s_winner == 3u) {
        UI_PrintString("DRAW!    MENU=NEW", 13, 95, text_fg, bg, 1);
    } else if (s_turn == 1u) {
        UI_PrintString("TURN: X  (0=BEEP)", 13, 95, x_col, bg, 1);
    } else {
        UI_PrintString(s_vs_cpu ? "CPU THINKING..." : "TURN: O  (0=BEEP)",
                       13, 95, o_col, bg, 1);
    }

    /* Score tally */
    fmt_2(n1, s_sc_x);
    fmt_2(n2, s_sc_o);
    fmt_2(n3, s_sc_d);
    Put(line, "X:");
    line[2] = n1[0]; line[3] = n1[1];
    Put(line + 4, "  O:");
    line[8] = n2[0]; line[9] = n2[1];
    Put(line + 10, "  DRW:");
    line[16] = n3[0]; line[17] = n3[1];
    line[18] = '\0';
    UI_PrintString(line, 10, 105, dim_fg, bg, 1);

    /* Footer */
    ST7735S_FillRect(0, 114, 128, 1, bar);
    UI_PrintString(s_night ? "1-9:MV U/D:1P/2P *:D"
                           : "1-9:MV U/D:1P/2P *:N",
                   4, 117, dim_fg, bg, 1);
}

static void enter(void)
{
    s_vs_cpu = 1; /* Default 1P vs CPU */
    s_sc_x   = 0;
    s_sc_o   = 0;
    s_sc_d   = 0;
    s_mute   = 0;
    s_night  = 0;
    reset_round();
}

static void leave(void)
{
}

static AppsResult_t key(KEY_Code_t k)
{
    int d = KEY_Digit(k);

    if (k == KEY_ACT_EXIT)
        return APPS_EXIT;

    if (d >= 1 && d <= 9) {
        uint8_t idx = (uint8_t)(d - 1);
        if (s_winner == 0u && s_board[idx] == 0u) {
            if (!s_vs_cpu || s_turn == 1u) {
                s_board[idx] = s_turn;
                if (!s_mute) RADIO_Beep((s_turn == 1u) ? 1200 : 900, 35);
                check_winner();
                if (s_winner == 0u) {
                    s_turn = (s_turn == 1u) ? 2u : 1u;
                    if (s_vs_cpu && s_turn == 2u)
                        s_cpu_at_ms = gAppsUptimeMs + CPU_WAIT_MS;
                }
                s_redraw = 1;
            }
        }
        return APPS_STAY;
    }

    if (d == 0) {
        s_mute = !s_mute;
        s_redraw = 1;
        return APPS_STAY;
    }

    if (k == KEY_ACT_MENU) {
        reset_round();
        return APPS_STAY;
    }

    if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
        s_vs_cpu = !s_vs_cpu;
        reset_round();
        return APPS_STAY;
    }

    if (k == KEY_HASH) {
        s_sc_x = 0;
        s_sc_o = 0;
        s_sc_d = 0;
        reset_round();
        return APPS_STAY;
    }

    if (k == KEY_STAR) {
        s_night = !s_night;
        s_redraw = 1;
        return APPS_STAY;
    }

    return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
    if (s_vs_cpu && s_winner == 0u && s_turn == 2u && s_cpu_at_ms != 0u &&
        (int32_t)(gAppsUptimeMs - s_cpu_at_ms) >= 0) {
        s_cpu_at_ms = 0u;
        cpu_move();
    }

    if (full || s_redraw) {
        draw_screen();
        s_redraw = 0;
    }

    return APPS_STAY;
}

USER_APP("TIC TAC TOE", enter, key, tick, leave,
         "1-9  PLACE MARK\n"
         "MENU  NEW ROUND\n"
         "UP/DN  1P/2P MODE\n"
         "0  BEEP ON/OFF\n"
         "#  RESET SCORES\n"
         "*  DAY / RED NV\n"
         "EXIT  LEAVE\n"
         "1=TOP-L .. 9=BOT-R");

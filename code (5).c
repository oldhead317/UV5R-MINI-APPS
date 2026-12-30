/*
 * tetris.c - Classic 10x20 Tetris for Baofeng UV-5R Mini
 * Target: Open-UV5R-Mini firmware
 * Freestanding C: no <string.h>, no memcpy/memset, no printf, no floats.
 */

#include "app/userapp.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define STORE_KEY   0x54455452u /* "TETR" */
#define STORE_MAGIC 0x48495343u /* "HISC" */

#define BOARD_W 10
#define BOARD_H 20
#define CELL_PX 6
#define BX      4
#define BY      4

typedef struct {
    uint32_t magic;
    uint32_t best;
} TetrisSave_t;

/* 7 pieces x 4 rotations x 4 cells (packed x in high nibble, y in low nibble) */
static const uint8_t k_shapes[7][4][4] = {
    /* I */ { {0x01,0x11,0x21,0x31}, {0x20,0x21,0x22,0x23}, {0x02,0x12,0x22,0x32}, {0x10,0x11,0x12,0x13} },
    /* O */ { {0x10,0x20,0x11,0x21}, {0x10,0x20,0x11,0x21}, {0x10,0x20,0x11,0x21}, {0x10,0x20,0x11,0x21} },
    /* T */ { {0x10,0x01,0x11,0x21}, {0x10,0x11,0x21,0x12}, {0x01,0x11,0x21,0x12}, {0x10,0x01,0x11,0x12} },
    /* S */ { {0x10,0x20,0x01,0x11}, {0x10,0x11,0x21,0x22}, {0x11,0x21,0x02,0x12}, {0x00,0x01,0x11,0x12} },
    /* Z */ { {0x00,0x10,0x11,0x21}, {0x20,0x11,0x21,0x12}, {0x01,0x11,0x12,0x22}, {0x10,0x01,0x11,0x02} },
    /* J */ { {0x00,0x01,0x11,0x21}, {0x10,0x20,0x11,0x12}, {0x01,0x11,0x21,0x22}, {0x10,0x11,0x02,0x12} },
    /* L */ { {0x20,0x01,0x11,0x21}, {0x10,0x11,0x12,0x22}, {0x01,0x11,0x21,0x02}, {0x00,0x10,0x11,0x12} }
};

static const uint16_t k_day_cols[8] = {
    RGB565(12, 14, 18),   /* empty */
    RGB565(70, 225, 240), /* I */
    RGB565(250, 220, 60), /* O */
    RGB565(190, 90, 245), /* T */
    RGB565(85, 230, 95),  /* S */
    RGB565(240, 75, 75),  /* Z */
    RGB565(80, 125, 250), /* J */
    RGB565(250, 150, 50)  /* L */
};

static const uint16_t k_nv_cols[8] = {
    RGB565(0, 0, 0),
    RGB565(255, 130, 70),
    RGB565(255, 95, 45),
    RGB565(220, 60, 40),
    RGB565(180, 40, 30),
    RGB565(255, 50, 50),
    RGB565(150, 25, 25),
    RGB565(255, 160, 90)
};

static const uint32_t k_drop_ms[10] = {
    620u, 520u, 440u, 370u, 310u, 250u, 200u, 160u, 130u, 100u
};

static const StorageFeature_t *s_api;
static TetrisSave_t s_save;
static int s_save_dirty;

static uint8_t s_board[BOARD_H][BOARD_W];
static int s_cur_type;
static int s_cur_rot;
static int s_cur_x;
static int s_cur_y;
static int s_next_type;

static uint32_t s_score;
static int      s_lines;
static int      s_level;
static int      s_game_over;
static int      s_red_nv;
static int      s_dirty;
static uint32_t s_drop_at;

/* --- Freestanding helpers --- */
static void t_zero(void *dst, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    while (n-- > 0) { *d++ = 0; }
}

static void t_u32(char *out, uint32_t v)
{
    char tmp[11];
    int n = 0;
    if (v == 0u) { out[0] = '0'; out[1] = '\0'; return; }
    while (v > 0u && n < 10) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    for (int i = 0; i < n; i++) { out[i] = tmp[n - 1 - i]; }
    out[n] = '\0';
}

static void save_best_if_needed(void)
{
    if (s_score > s_save.best) {
        s_save.best  = s_score;
        s_save_dirty = 1;
    }
}

static void flush_save(void)
{
    if (s_save_dirty && s_api) {
        s_save.magic = STORE_MAGIC;
        s_api->save(STORE_KEY, &s_save, sizeof(s_save));
        s_save_dirty = 0;
    }
}

static uint16_t piece_col(int id)
{
    if (id < 0 || id > 7) { id = 0; }
    return s_red_nv ? k_nv_cols[id] : k_day_cols[id];
}

static int collides(int type, int rot, int ox, int oy)
{
    for (int i = 0; i < 4; i++) {
        uint8_t c = k_shapes[type][rot][i];
        int x = ox + (int)(c >> 4);
        int y = oy + (int)(c & 0x0F);
        if (x < 0 || x >= BOARD_W || y >= BOARD_H) {
            return 1;
        }
        if (y >= 0 && s_board[y][x] != 0) {
            return 1;
        }
    }
    return 0;
}

static void spawn_piece(void)
{
    s_cur_type  = s_next_type;
    s_next_type = (int)Random(7);
    s_cur_rot   = 0;
    s_cur_x     = 3;
    s_cur_y     = 0;

    if (collides(s_cur_type, s_cur_rot, s_cur_x, s_cur_y)) {
        s_game_over = 1;
        save_best_if_needed();
        flush_save();
    }
}

static void clear_lines(void)
{
    int cleared = 0;
    for (int y = BOARD_H - 1; y >= 0; y--) {
        int full = 1;
        for (int x = 0; x < BOARD_W; x++) {
            if (s_board[y][x] == 0) { full = 0; break; }
        }
        if (full) {
            cleared++;
            for (int ry = y; ry > 0; ry--) {
                for (int x = 0; x < BOARD_W; x++) {
                    s_board[ry][x] = s_board[ry - 1][x];
                }
            }
            for (int x = 0; x < BOARD_W; x++) {
                s_board[0][x] = 0;
            }
            y++; /* recheck shifted row */
        }
    }

    if (cleared > 0) {
        static const uint32_t k_pts[5] = { 0u, 100u, 300u, 500u, 800u };
        int idx = (cleared > 4) ? 4 : cleared;
        s_score += k_pts[idx] * (uint32_t)(s_level + 1);
        s_lines += cleared;
        s_level  = s_lines / 10;
        if (s_level > 9) { s_level = 9; }
        save_best_if_needed();
    }
}

static void lock_piece(void)
{
    for (int i = 0; i < 4; i++) {
        uint8_t c = k_shapes[s_cur_type][s_cur_rot][i];
        int x = s_cur_x + (int)(c >> 4);
        int y = s_cur_y + (int)(c & 0x0F);
        if (y >= 0 && y < BOARD_H && x >= 0 && x < BOARD_W) {
            s_board[y][x] = (uint8_t)(s_cur_type + 1);
        }
    }
    clear_lines();
    spawn_piece();
}

static void reset_game(void)
{
    t_zero(s_board, sizeof(s_board));
    s_score     = 0u;
    s_lines     = 0;
    s_level     = 0;
    s_game_over = 0;
    s_next_type = (int)Random(7);
    spawn_piece();
    s_drop_at   = gAppsUptimeMs + k_drop_ms[s_level];
    s_dirty     = 1;
}

static void draw_cell(int x, int y, uint16_t col, uint16_t bg)
{
    int px = BX + x * CELL_PX;
    int py = BY + y * CELL_PX;
    if (col == bg) {
        ST7735S_FillRect((uint8_t)px, (uint8_t)py, CELL_PX, CELL_PX, bg);
    } else {
        ST7735S_FillRect((uint8_t)px, (uint8_t)py, CELL_PX, CELL_PX, bg);
        ST7735S_FillRect((uint8_t)px, (uint8_t)py, CELL_PX - 1, CELL_PX - 1, col);
    }
}

static void draw_screen(void)
{
    uint16_t bg     = s_red_nv ? RGB565(0, 0, 0) : RGB565(8, 10, 14);
    uint16_t board_bg = piece_col(0);
    uint16_t border = s_red_nv ? RGB565(130, 24, 24) : RGB565(80, 92, 110);
    uint16_t txt    = s_red_nv ? RGB565(255, 68, 68) : RGB565(235, 240, 245);
    uint16_t dim    = s_red_nv ? RGB565(145, 28, 28) : RGB565(140, 152, 170);
    uint16_t acc    = s_red_nv ? RGB565(255, 160, 90) : RGB565(250, 210, 70);
    char buf[14];

    ST7735S_FillRect(0, 0, 128, 128, bg);

    /* Board frame */
    ST7735S_FillRect(BX - 1, BY - 1, BOARD_W * CELL_PX + 2, BOARD_H * CELL_PX + 2, border);
    for (int y = 0; y < BOARD_H; y++) {
        for (int x = 0; x < BOARD_W; x++) {
            draw_cell(x, y, piece_col((int)s_board[y][x]), board_bg);
        }
    }

    /* Active falling piece */
    if (!s_game_over) {
        uint16_t col = piece_col(s_cur_type + 1);
        for (int i = 0; i < 4; i++) {
            uint8_t c = k_shapes[s_cur_type][s_cur_rot][i];
            int x = s_cur_x + (int)(c >> 4);
            int y = s_cur_y + (int)(c & 0x0F);
            if (y >= 0 && y < BOARD_H && x >= 0 && x < BOARD_W) {
                draw_cell(x, y, col, board_bg);
            }
        }
    }

    /* Right panel */
    UI_PrintString("SCORE", 70, 6, dim, bg, 1);
    t_u32(buf, s_score);
    UI_PrintString(buf, 70, 16, acc, bg, 1);

    UI_PrintString("BEST", 70, 30, dim, bg, 1);
    t_u32(buf, s_save.best);
    UI_PrintString(buf, 70, 40, txt, bg, 1);

    UI_PrintString("LINES", 70, 54, dim, bg, 1);
    t_u32(buf, (uint32_t)s_lines);
    UI_PrintString(buf, 70, 64, txt, bg, 1);

    UI_PrintString("NEXT", 70, 79, dim, bg, 1);
    uint16_t ncol = piece_col(s_next_type + 1);
    for (int i = 0; i < 4; i++) {
        uint8_t c = k_shapes[s_next_type][0][i];
        int nx = 72 + (int)(c >> 4) * 5;
        int ny = 90 + (int)(c & 0x0F) * 5;
        ST7735S_FillRect((uint8_t)nx, (uint8_t)ny, 4, 4, ncol);
    }

    UI_PrintString("4/6 MV", 70, 111, dim, bg, 1);
    UI_PrintString("*:NV", 70, 119, dim, bg, 1);

    if (s_game_over) {
        ST7735S_FillRect(6, 44, 56, 36, bg);
        ST7735S_FillRect(6, 44, 56, 1, border);
        ST7735S_FillRect(6, 79, 56, 1, border);
        UI_PrintString("GAME", 22, 49, acc, bg, 1);
        UI_PrintString("OVER", 22, 59, acc, bg, 1);
        UI_PrintString("M:RETRY", 13, 70, txt, bg, 1);
    }
}

static void enter(void)
{
    s_api = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
    t_zero(&s_save, sizeof(s_save));
    if (s_api && (uint32_t)s_api->load(STORE_KEY, &s_save, sizeof(s_save)) == (uint32_t)sizeof(s_save) &&
        s_save.magic == STORE_MAGIC) {
        /* loaded high score */
    } else {
        t_zero(&s_save, sizeof(s_save));
        s_save.magic = STORE_MAGIC;
    }
    s_save_dirty = 0;
    reset_game();
}

static AppsResult_t key(KEY_Code_t k)
{
    if (k == KEY_ACT_EXIT) {
        return APPS_EXIT;
    }
    if (k == KEY_STAR) {
        s_red_nv = s_red_nv ? 0 : 1;
        s_dirty  = 1;
        return APPS_STAY;
    }

    if (s_game_over) {
        if (k == KEY_ACT_MENU || k == KEY_5) {
            reset_game();
        }
        return APPS_STAY;
    }

    if (k == KEY_4) {
        if (!collides(s_cur_type, s_cur_rot, s_cur_x - 1, s_cur_y)) {
            s_cur_x--;
            s_dirty = 1;
        }
    } else if (k == KEY_6) {
        if (!collides(s_cur_type, s_cur_rot, s_cur_x + 1, s_cur_y)) {
            s_cur_x++;
            s_dirty = 1;
        }
    } else if (k == KEY_ACT_UP || k == KEY_2 || k == KEY_5) {
        int nr = (s_cur_rot + 1) & 3;
        if (!collides(s_cur_type, nr, s_cur_x, s_cur_y)) {
            s_cur_rot = nr;
            s_dirty   = 1;
        } else if (!collides(s_cur_type, nr, s_cur_x - 1, s_cur_y)) {
            s_cur_x--;
            s_cur_rot = nr;
            s_dirty   = 1;
        } else if (!collides(s_cur_type, nr, s_cur_x + 1, s_cur_y)) {
            s_cur_x++;
            s_cur_rot = nr;
            s_dirty   = 1;
        }
    } else if (k == KEY_ACT_DOWN || k == KEY_8) {
        if (!collides(s_cur_type, s_cur_rot, s_cur_x, s_cur_y + 1)) {
            s_cur_y++;
            s_score += 1u;
            save_best_if_needed();
        } else {
            lock_piece();
        }
        s_drop_at = gAppsUptimeMs + k_drop_ms[s_level];
        s_dirty   = 1;
    } else if (k == KEY_ACT_MENU || k == KEY_0) {
        while (!collides(s_cur_type, s_cur_rot, s_cur_x, s_cur_y + 1)) {
            s_cur_y++;
            s_score += 2u;
        }
        save_best_if_needed();
        lock_piece();
        s_drop_at = gAppsUptimeMs + k_drop_ms[s_level];
        s_dirty   = 1;
    }

    return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
    uint32_t now = gAppsUptimeMs;
    if (!s_game_over && (int32_t)(now - s_drop_at) >= 0) {
        s_drop_at = now + k_drop_ms[s_level];
        if (!collides(s_cur_type, s_cur_rot, s_cur_x, s_cur_y + 1)) {
            s_cur_y++;
        } else {
            lock_piece();
        }
        s_dirty = 1;
    }

    if (full || s_dirty) {
        draw_screen();
        s_dirty = 0;
    }
    return APPS_STAY;
}

static void leave(void)
{
    save_best_if_needed();
    flush_save();
}

USER_APP("TETRIS", enter, key, tick, leave, "CLASSIC BLOCK PUZZLE");

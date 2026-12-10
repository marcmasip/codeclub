#include "term.h"
#include "emoji_atlas.h"

#include <stdlib.h>
#include <string.h>

#define ATTR_BOLD      (1u << 0)
#define ATTR_DIM       (1u << 1)
#define ATTR_UNDERLINE (1u << 2)
#define ATTR_REVERSE   (1u << 3)
#define ATTR_WIDE      (1u << 4)
#define ATTR_CONT      (1u << 5)

#define CELL_FX_MS     220u

typedef struct {
    uint32_t cp;
    uint32_t fg;
    uint32_t bg;
    uint64_t born_ms;
    uint8_t  attr;
} cell_t;

typedef enum {
    ST_GROUND = 0,
    ST_ESC,
    ST_CSI,
    ST_OSC,
    ST_OSC_ESC,
    ST_CHARSET
} vt_state_t;

struct vt {
    int cols, rows;
    int cx, cy;
    int saved_cx, saved_cy;
    int top, bot;            /* scroll region [top..bot] inclusive */
    bool wrap_pending;
    bool cursor_show;
    bool alt_active;
    bool dirty;

    /* Current SGR attributes */
    uint32_t fg, bg;
    uint8_t  attr;

    /* Main + alternate screen grids */
    cell_t *cells;
    cell_t *alt_cells;
    int alt_saved_cx, alt_saved_cy;

    /* Ring-buffer scrollback (each line = scroll_cols cells) */
    cell_t *sb_buf;
    int     sb_cap;          /* max scrollback lines */
    int     sb_cols;
    int     sb_head;         /* next write slot */
    int     sb_count;        /* stored lines */
    int     view_offset;     /* 0 = live bottom, >0 = scrolled up N lines */

    /* Streaming UTF-8 decoder */
    uint32_t utf8_cp;
    int      utf8_rem;

    /* Escape / CSI parser */
    vt_state_t state;
    bool       csi_priv;
    int        csi_params[16];
    int        csi_nparam;
    int        csi_cur;
    bool       csi_has_val;

    /* FX timing & emoji/signal callbacks */
    uint64_t      cur_now_ms;
    uint64_t      last_write_ms;
    vt_emoji_cb_t emoji_cb;
    void         *emoji_ud;
    vt_line_cb_t  line_cb;
    void         *line_ud;
    char          line_buf[256];
    size_t        line_len;
};

/* Crisp retro 16-color ANSI palette */
static const uint32_t g_ansi16[16] = {
    0x121622u, /* 0 black */
    0xFF4B64u, /* 1 red */
    0x2EE56Eu, /* 2 green */
    0xFFD84Du, /* 3 yellow */
    0x4C9BFFu, /* 4 blue */
    0xC07BFFu, /* 5 magenta */
    0x38D9FFu, /* 6 cyan */
    0xD4DCECu, /* 7 white */
    0x5B6882u, /* 8 bright black */
    0xFF6E84u, /* 9 bright red */
    0x5BF592u, /* 10 bright green */
    0xFFE680u, /* 11 bright yellow */
    0x78B6FFu, /* 12 bright blue */
    0xD9A3FFu, /* 13 bright magenta */
    0x7CEAFFu, /* 14 bright cyan */
    0xF7FAFFu, /* 15 bright white */
};

static uint32_t ansi256_color(int idx) {
    if (idx < 0) idx = 0;
    if (idx < 16) return g_ansi16[idx];
    if (idx < 232) {
        int v = idx - 16;
        int r = (v / 36) % 6;
        int g = (v / 6) % 6;
        int b = v % 6;
        static const uint8_t cube[6] = { 0, 95, 135, 175, 215, 255 };
        return ((uint32_t)cube[r] << 16) | ((uint32_t)cube[g] << 8) | cube[b];
    }
    uint32_t gray = (uint32_t)(8 + (idx - 232) * 10);
    return (gray << 16) | (gray << 8) | gray;
}

static inline cell_t blank_cell(uint32_t fg, uint32_t bg) {
    cell_t c = { ' ', fg, bg, 0, 0 };
    return c;
}

static inline cell_t *row_ptr(vt_t *vt, int y) {
    return vt->cells + (size_t)y * (size_t)vt->cols;
}

static void clear_row(vt_t *vt, int y, int x0, int x1) {
    if (y < 0 || y >= vt->rows) return;
    if (x0 < 0) x0 = 0;
    if (x1 > vt->cols) x1 = vt->cols;
    cell_t *r = row_ptr(vt, y);
    cell_t b = blank_cell(vt->fg, vt->bg);
    for (int x = x0; x < x1; x++) r[x] = b;
}

static void push_scrollback(vt_t *vt, const cell_t *line) {
    if (!vt->sb_buf || vt->sb_cap <= 0 || vt->alt_active) return;
    cell_t *dst = vt->sb_buf + (size_t)vt->sb_head * (size_t)vt->sb_cols;
    int copy_n = vt->cols < vt->sb_cols ? vt->cols : vt->sb_cols;
    memcpy(dst, line, (size_t)copy_n * sizeof(cell_t));
    cell_t b = blank_cell(COL_TEXT, COL_TERM_BG);
    for (int i = copy_n; i < vt->sb_cols; i++) dst[i] = b;
    vt->sb_head = (vt->sb_head + 1) % vt->sb_cap;
    if (vt->sb_count < vt->sb_cap) vt->sb_count++;
    if (vt->view_offset > 0 && vt->view_offset < vt->sb_count) vt->view_offset++;
}

static void scroll_up(vt_t *vt, int top, int bot, int n) {
    if (n <= 0 || top >= bot) return;
    int span = bot - top + 1;
    if (n > span) n = span;
    if (top == 0 && bot == vt->rows - 1) {
        for (int i = 0; i < n; i++) push_scrollback(vt, row_ptr(vt, i));
    }
    for (int y = top; y <= bot - n; y++) {
        memcpy(row_ptr(vt, y), row_ptr(vt, y + n), (size_t)vt->cols * sizeof(cell_t));
    }
    for (int y = bot - n + 1; y <= bot; y++) clear_row(vt, y, 0, vt->cols);
    vt->dirty = true;
}

static void scroll_down(vt_t *vt, int top, int bot, int n) {
    if (n <= 0 || top >= bot) return;
    int span = bot - top + 1;
    if (n > span) n = span;
    for (int y = bot; y >= top + n; y--) {
        memcpy(row_ptr(vt, y), row_ptr(vt, y - n), (size_t)vt->cols * sizeof(cell_t));
    }
    for (int y = top; y < top + n; y++) clear_row(vt, y, 0, vt->cols);
    vt->dirty = true;
}

static void enter_alt_screen(vt_t *vt) {
    if (vt->alt_active) return;
    memcpy(vt->alt_cells, vt->cells, (size_t)vt->cols * (size_t)vt->rows * sizeof(cell_t));
    vt->alt_saved_cx = vt->cx;
    vt->alt_saved_cy = vt->cy;
    vt->alt_active = true;
    vt->view_offset = 0;
    for (int y = 0; y < vt->rows; y++) clear_row(vt, y, 0, vt->cols);
    vt->cx = 0; vt->cy = 0; vt->wrap_pending = false;
    vt->dirty = true;
}

static void leave_alt_screen(vt_t *vt) {
    if (!vt->alt_active) return;
    memcpy(vt->cells, vt->alt_cells, (size_t)vt->cols * (size_t)vt->rows * sizeof(cell_t));
    vt->cx = vt->alt_saved_cx;
    vt->cy = vt->alt_saved_cy;
    vt->alt_active = false;
    vt->wrap_pending = false;
    vt->dirty = true;
}

vt_t *vt_create(int cols, int rows, int scrollback_lines) {
    if (cols < 10) cols = 10;
    if (rows < 4)  rows = 4;
    vt_t *vt = calloc(1, sizeof(*vt));
    if (!vt) return NULL;
    vt->cols = cols;
    vt->rows = rows;
    vt->top = 0;
    vt->bot = rows - 1;
    vt->fg = COL_TEXT;
    vt->bg = COL_TERM_BG;
    vt->cursor_show = true;
    vt->dirty = true;

    size_t n = (size_t)cols * (size_t)rows;
    vt->cells = malloc(n * sizeof(cell_t));
    vt->alt_cells = malloc(n * sizeof(cell_t));
    for (size_t i = 0; i < n; i++) {
        vt->cells[i] = blank_cell(vt->fg, vt->bg);
        vt->alt_cells[i] = blank_cell(vt->fg, vt->bg);
    }

    vt->sb_cap = scrollback_lines;
    vt->sb_cols = cols > 256 ? cols : 256;
    if (vt->sb_cap > 0) {
        vt->sb_buf = calloc((size_t)vt->sb_cap * (size_t)vt->sb_cols, sizeof(cell_t));
    }
    return vt;
}

void vt_destroy(vt_t *vt) {
    if (!vt) return;
    free(vt->cells);
    free(vt->alt_cells);
    free(vt->sb_buf);
    free(vt);
}

void vt_set_emoji_cb(vt_t *vt, vt_emoji_cb_t cb, void *ud) {
    if (!vt) return;
    vt->emoji_cb = cb;
    vt->emoji_ud = ud;
}

void vt_set_line_cb(vt_t *vt, vt_line_cb_t cb, void *ud) {
    if (!vt) return;
    vt->line_cb = cb;
    vt->line_ud = ud;
}

static void flush_line_observer(vt_t *vt) {
    if (vt->line_len == 0) return;
    if (vt->line_cb && !vt->alt_active) {
        vt->line_buf[vt->line_len] = '\0';
        vt->line_cb(vt->line_ud, vt->line_buf, vt->cur_now_ms);
    }
    vt->line_len = 0;
}

static void append_line_cp(vt_t *vt, uint32_t cp) {
    if (!vt->line_cb || vt->alt_active) return;
    if (vt->line_len + 4 >= sizeof(vt->line_buf)) return;
    if (cp < 0x80) {
        vt->line_buf[vt->line_len++] = (char)cp;
    } else if (cp < 0x800) {
        vt->line_buf[vt->line_len++] = (char)(0xC0u | (cp >> 6));
        vt->line_buf[vt->line_len++] = (char)(0x80u | (cp & 0x3Fu));
    } else if (cp < 0x10000) {
        vt->line_buf[vt->line_len++] = (char)(0xE0u | (cp >> 12));
        vt->line_buf[vt->line_len++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        vt->line_buf[vt->line_len++] = (char)(0x80u | (cp & 0x3Fu));
    } else if (cp <= 0x10FFFF) {
        vt->line_buf[vt->line_len++] = (char)(0xF0u | (cp >> 18));
        vt->line_buf[vt->line_len++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        vt->line_buf[vt->line_len++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        vt->line_buf[vt->line_len++] = (char)(0x80u | (cp & 0x3Fu));
    }
}

void vt_resize(vt_t *vt, int cols, int rows) {
    if (!vt || cols < 10 || rows < 4) return;
    if (cols == vt->cols && rows == vt->rows) return;

    size_t n = (size_t)cols * (size_t)rows;
    cell_t *nc = malloc(n * sizeof(cell_t));
    cell_t *na = malloc(n * sizeof(cell_t));
    if (!nc || !na) { free(nc); free(na); return; }

    for (size_t i = 0; i < n; i++) {
        nc[i] = blank_cell(COL_TEXT, COL_TERM_BG);
        na[i] = blank_cell(COL_TEXT, COL_TERM_BG);
    }

    int copy_r = rows < vt->rows ? rows : vt->rows;
    int copy_c = cols < vt->cols ? cols : vt->cols;
    for (int y = 0; y < copy_r; y++) {
        memcpy(nc + (size_t)y * (size_t)cols, vt->cells + (size_t)y * (size_t)vt->cols, (size_t)copy_c * sizeof(cell_t));
        memcpy(na + (size_t)y * (size_t)cols, vt->alt_cells + (size_t)y * (size_t)vt->cols, (size_t)copy_c * sizeof(cell_t));
    }

    free(vt->cells);
    free(vt->alt_cells);
    vt->cells = nc;
    vt->alt_cells = na;
    vt->cols = cols;
    vt->rows = rows;
    vt->top = 0;
    vt->bot = rows - 1;
    if (vt->cx >= cols) vt->cx = cols - 1;
    if (vt->cy >= rows) vt->cy = rows - 1;
    vt->wrap_pending = false;
    vt->view_offset = 0;
    vt->dirty = true;
}

static void handle_sgr(vt_t *vt) {
    int n = vt->csi_nparam;
    if (n == 0) {
        vt->fg = COL_TEXT;
        vt->bg = COL_TERM_BG;
        vt->attr = 0;
        return;
    }
    for (int i = 0; i < n; i++) {
        int p = vt->csi_params[i];
        if (p == 0) {
            vt->fg = COL_TEXT;
            vt->bg = COL_TERM_BG;
            vt->attr = 0;
        } else if (p == 1) vt->attr |= ATTR_BOLD;
        else if (p == 2)   vt->attr |= ATTR_DIM;
        else if (p == 4)   vt->attr |= ATTR_UNDERLINE;
        else if (p == 7)   vt->attr |= ATTR_REVERSE;
        else if (p == 21 || p == 22) vt->attr &= (uint8_t)~(ATTR_BOLD | ATTR_DIM);
        else if (p == 24)  vt->attr &= (uint8_t)~ATTR_UNDERLINE;
        else if (p == 27)  vt->attr &= (uint8_t)~ATTR_REVERSE;
        else if (p >= 30 && p <= 37) vt->fg = g_ansi16[p - 30];
        else if (p == 39)  vt->fg = COL_TEXT;
        else if (p >= 40 && p <= 47) vt->bg = g_ansi16[p - 40];
        else if (p == 49)  vt->bg = COL_TERM_BG;
        else if (p >= 90 && p <= 97) vt->fg = g_ansi16[p - 90 + 8];
        else if (p >= 100 && p <= 107) vt->bg = g_ansi16[p - 100 + 8];
        else if ((p == 38 || p == 48) && i + 1 < n) {
            int mode = vt->csi_params[i + 1];
            uint32_t col = COL_TEXT;
            if (mode == 5 && i + 2 < n) {
                col = ansi256_color(vt->csi_params[i + 2]);
                i += 2;
            } else if (mode == 2 && i + 4 < n) {
                int r = vt->csi_params[i + 2] & 0xFF;
                int g = vt->csi_params[i + 3] & 0xFF;
                int b = vt->csi_params[i + 4] & 0xFF;
                col = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
                i += 4;
            }
            if (p == 38) vt->fg = col; else vt->bg = col;
        }
    }
}

static int csi_p(const vt_t *vt, int idx, int def) {
    if (idx >= vt->csi_nparam || vt->csi_params[idx] == 0) return def;
    return vt->csi_params[idx];
}

static void handle_csi(vt_t *vt, uint8_t ch) {
    if (vt->csi_has_val && vt->csi_nparam < 16) {
        vt->csi_params[vt->csi_nparam++] = vt->csi_cur;
    }

    if (vt->csi_priv) {
        for (int i = 0; i < vt->csi_nparam; i++) {
            int p = vt->csi_params[i];
            if (p == 25) {
                vt->cursor_show = (ch == 'h');
                vt->dirty = true;
            } else if (p == 1049 || p == 47 || p == 1047) {
                if (ch == 'h') enter_alt_screen(vt);
                else if (ch == 'l') leave_alt_screen(vt);
            }
        }
        return;
    }

    switch (ch) {
        case 'A': /* CUU */
            vt->cy -= csi_p(vt, 0, 1);
            if (vt->cy < vt->top) vt->cy = vt->top;
            vt->wrap_pending = false;
            break;
        case 'B': /* CUD */
            vt->cy += csi_p(vt, 0, 1);
            if (vt->cy > vt->bot) vt->cy = vt->bot;
            vt->wrap_pending = false;
            break;
        case 'C': /* CUF */
            vt->cx += csi_p(vt, 0, 1);
            if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
            vt->wrap_pending = false;
            break;
        case 'D': /* CUB */
            vt->cx -= csi_p(vt, 0, 1);
            if (vt->cx < 0) vt->cx = 0;
            vt->wrap_pending = false;
            break;
        case 'E': /* CNL */
            vt->cy += csi_p(vt, 0, 1);
            if (vt->cy > vt->bot) vt->cy = vt->bot;
            vt->cx = 0; vt->wrap_pending = false;
            break;
        case 'F': /* CPL */
            vt->cy -= csi_p(vt, 0, 1);
            if (vt->cy < vt->top) vt->cy = vt->top;
            vt->cx = 0; vt->wrap_pending = false;
            break;
        case 'G': /* CHA */
            vt->cx = csi_p(vt, 0, 1) - 1;
            if (vt->cx < 0) vt->cx = 0;
            if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
            vt->wrap_pending = false;
            break;
        case 'd': /* VPA */
            vt->cy = csi_p(vt, 0, 1) - 1;
            if (vt->cy < 0) vt->cy = 0;
            if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
            vt->wrap_pending = false;
            break;
        case 'H':
        case 'f': /* CUP */
            vt->cy = csi_p(vt, 0, 1) - 1;
            vt->cx = csi_p(vt, 1, 1) - 1;
            if (vt->cy < 0) vt->cy = 0;
            if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
            if (vt->cx < 0) vt->cx = 0;
            if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
            vt->wrap_pending = false;
            break;
        case 'J': { /* ED */
            int m = vt->csi_nparam ? vt->csi_params[0] : 0;
            if (m == 0) {
                clear_row(vt, vt->cy, vt->cx, vt->cols);
                for (int y = vt->cy + 1; y < vt->rows; y++) clear_row(vt, y, 0, vt->cols);
            } else if (m == 1) {
                for (int y = 0; y < vt->cy; y++) clear_row(vt, y, 0, vt->cols);
                clear_row(vt, vt->cy, 0, vt->cx + 1);
            } else if (m == 2 || m == 3) {
                for (int y = 0; y < vt->rows; y++) clear_row(vt, y, 0, vt->cols);
                if (m == 3) { vt->sb_count = 0; vt->sb_head = 0; vt->view_offset = 0; }
            }
            break;
        }
        case 'K': { /* EL */
            int m = vt->csi_nparam ? vt->csi_params[0] : 0;
            if (m == 0) clear_row(vt, vt->cy, vt->cx, vt->cols);
            else if (m == 1) clear_row(vt, vt->cy, 0, vt->cx + 1);
            else if (m == 2) clear_row(vt, vt->cy, 0, vt->cols);
            break;
        }
        case 'X': { /* ECH */
            int n = csi_p(vt, 0, 1);
            clear_row(vt, vt->cy, vt->cx, vt->cx + n);
            break;
        }
        case 'L': /* IL */
            if (vt->cy >= vt->top && vt->cy <= vt->bot)
                scroll_down(vt, vt->cy, vt->bot, csi_p(vt, 0, 1));
            break;
        case 'M': /* DL */
            if (vt->cy >= vt->top && vt->cy <= vt->bot)
                scroll_up(vt, vt->cy, vt->bot, csi_p(vt, 0, 1));
            break;
        case 'S': /* SU */
            scroll_up(vt, vt->top, vt->bot, csi_p(vt, 0, 1));
            break;
        case 'T': /* SD */
            scroll_down(vt, vt->top, vt->bot, csi_p(vt, 0, 1));
            break;
        case 'P': { /* DCH */
            int n = csi_p(vt, 0, 1);
            cell_t *r = row_ptr(vt, vt->cy);
            if (n > vt->cols - vt->cx) n = vt->cols - vt->cx;
            memmove(r + vt->cx, r + vt->cx + n, (size_t)(vt->cols - vt->cx - n) * sizeof(cell_t));
            clear_row(vt, vt->cy, vt->cols - n, vt->cols);
            break;
        }
        case '@': { /* ICH */
            int n = csi_p(vt, 0, 1);
            cell_t *r = row_ptr(vt, vt->cy);
            if (n > vt->cols - vt->cx) n = vt->cols - vt->cx;
            memmove(r + vt->cx + n, r + vt->cx, (size_t)(vt->cols - vt->cx - n) * sizeof(cell_t));
            clear_row(vt, vt->cy, vt->cx, vt->cx + n);
            break;
        }
        case 'r': { /* DECSTBM */
            int t = csi_p(vt, 0, 1) - 1;
            int b = csi_p(vt, 1, vt->rows) - 1;
            if (t < 0) t = 0;
            if (b >= vt->rows) b = vt->rows - 1;
            if (t < b) { vt->top = t; vt->bot = b; }
            vt->cx = 0; vt->cy = 0; vt->wrap_pending = false;
            break;
        }
        case 's':
            vt->saved_cx = vt->cx; vt->saved_cy = vt->cy;
            break;
        case 'u':
            vt->cx = vt->saved_cx; vt->cy = vt->saved_cy;
            vt->wrap_pending = false;
            break;
        case 'm':
            handle_sgr(vt);
            break;
        default:
            break;
    }
    vt->dirty = true;
}

static void newline(vt_t *vt) {
    vt->wrap_pending = false;
    if (vt->cy == vt->bot) {
        scroll_up(vt, vt->top, vt->bot, 1);
    } else if (vt->cy < vt->rows - 1) {
        vt->cy++;
    }
    vt->dirty = true;
}

static void put_codepoint(vt_t *vt, uint32_t cp) {
    /* Ignore variation selectors & ZWJ so color emojis don't spawn ghost chars */
    if (cp == 0xFE0Fu || cp == 0xFE0Eu || cp == 0x200Du) return;

    append_line_cp(vt, cp);

    bool is_wide = (emoji_atlas_find(cp) != NULL);

    if (vt->wrap_pending) {
        vt->cx = 0;
        newline(vt);
    }
    if (is_wide && vt->cx == vt->cols - 1) {
        /* Wrap wide emoji cleanly to next line */
        cell_t *r = row_ptr(vt, vt->cy);
        r[vt->cx] = blank_cell(vt->fg, vt->bg);
        vt->cx = 0;
        newline(vt);
    }

    cell_t *r = row_ptr(vt, vt->cy);

    /* If overwriting right half of a wide glyph, blank its left half */
    if ((r[vt->cx].attr & ATTR_CONT) && vt->cx > 0) {
        r[vt->cx - 1] = blank_cell(vt->fg, vt->bg);
    }
    /* If overwriting left half of a wide glyph, blank its right half */
    if ((r[vt->cx].attr & ATTR_WIDE) && vt->cx + 1 < vt->cols) {
        r[vt->cx + 1] = blank_cell(vt->fg, vt->bg);
    }

    r[vt->cx].cp      = cp;
    r[vt->cx].fg      = vt->fg;
    r[vt->cx].bg      = vt->bg;
    r[vt->cx].attr    = vt->attr | (is_wide ? ATTR_WIDE : 0);
    r[vt->cx].born_ms = (cp > ' ') ? vt->cur_now_ms : 0;
    if (cp > ' ' && vt->cur_now_ms > 0) {
        vt->last_write_ms = vt->cur_now_ms;
    }

    if (is_wide && vt->emoji_cb) {
        vt->emoji_cb(vt->emoji_ud, vt->cx, vt->cy, cp);
    }

    if (is_wide && vt->cx + 1 < vt->cols) {
        r[vt->cx + 1].cp      = ' ';
        r[vt->cx + 1].fg      = vt->fg;
        r[vt->cx + 1].bg      = vt->bg;
        r[vt->cx + 1].born_ms = 0;
        r[vt->cx + 1].attr    = vt->attr | ATTR_CONT;
        vt->cx += 2;
    } else {
        vt->cx += 1;
    }

    if (vt->cx >= vt->cols) {
        vt->cx = vt->cols - 1;
        vt->wrap_pending = true;
    }
    vt->dirty = true;
}

static void feed_byte(vt_t *vt, uint8_t b) {
    /* State machine for escape sequences */
    if (vt->state == ST_OSC) {
        if (b == 0x07) vt->state = ST_GROUND;
        else if (b == 0x1B) vt->state = ST_OSC_ESC;
        return;
    }
    if (vt->state == ST_OSC_ESC) {
        vt->state = (b == '\\') ? ST_GROUND : ST_OSC;
        return;
    }
    if (vt->state == ST_CHARSET) {
        vt->state = ST_GROUND;
        return;
    }
    if (vt->state == ST_ESC) {
        if (b == '[') {
            vt->state = ST_CSI;
            vt->csi_priv = false;
            vt->csi_nparam = 0;
            vt->csi_cur = 0;
            vt->csi_has_val = false;
        } else if (b == ']') {
            vt->state = ST_OSC;
        } else if (b == '(' || b == ')') {
            vt->state = ST_CHARSET;
        } else if (b == '7') {
            vt->saved_cx = vt->cx; vt->saved_cy = vt->cy;
            vt->state = ST_GROUND;
        } else if (b == '8') {
            vt->cx = vt->saved_cx; vt->cy = vt->saved_cy;
            vt->state = ST_GROUND;
        } else if (b == 'M') { /* Reverse Index */
            if (vt->cy == vt->top) scroll_down(vt, vt->top, vt->bot, 1);
            else if (vt->cy > 0) vt->cy--;
            vt->state = ST_GROUND;
        } else if (b == 'c') { /* RIS full reset */
            vt->fg = COL_TEXT; vt->bg = COL_TERM_BG; vt->attr = 0;
            vt->cx = 0; vt->cy = 0; vt->top = 0; vt->bot = vt->rows - 1;
            for (int y = 0; y < vt->rows; y++) clear_row(vt, y, 0, vt->cols);
            vt->state = ST_GROUND;
        } else {
            vt->state = ST_GROUND;
        }
        return;
    }
    if (vt->state == ST_CSI) {
        if (b == '?' || b == '>' || b == '=') {
            vt->csi_priv = (b == '?');
        } else if (b >= '0' && b <= '9') {
            vt->csi_cur = vt->csi_cur * 10 + (b - '0');
            vt->csi_has_val = true;
        } else if (b == ';') {
            if (vt->csi_nparam < 16) vt->csi_params[vt->csi_nparam++] = vt->csi_has_val ? vt->csi_cur : 0;
            vt->csi_cur = 0;
            vt->csi_has_val = false;
        } else if (b >= 0x40 && b <= 0x7E) {
            handle_csi(vt, b);
            vt->state = ST_GROUND;
        } else if (b == 0x1B) {
            vt->state = ST_ESC;
        }
        return;
    }

    /* Ground state: control characters */
    if (b == 0x1B) { vt->state = ST_ESC; vt->utf8_rem = 0; return; }
    if (b == '\r') { flush_line_observer(vt); vt->cx = 0; vt->wrap_pending = false; vt->dirty = true; return; }
    if (b == '\n' || b == '\v' || b == '\f') { flush_line_observer(vt); newline(vt); return; }
    if (b == '\b') {
        vt->wrap_pending = false;
        if (vt->cx > 0) vt->cx--;
        if (vt->line_len > 0) vt->line_len--;
        vt->dirty = true;
        return;
    }
    if (b == '\t') {
        int next = (vt->cx + 8) & ~7;
        if (next >= vt->cols) next = vt->cols - 1;
        vt->cx = next;
        vt->wrap_pending = false;
        vt->dirty = true;
        return;
    }
    if (b < 0x20) return;

    /* Streaming UTF-8 decoder */
    if (vt->utf8_rem > 0) {
        if ((b & 0xC0) == 0x80) {
            vt->utf8_cp = (vt->utf8_cp << 6) | (b & 0x3Fu);
            vt->utf8_rem--;
            if (vt->utf8_rem == 0) put_codepoint(vt, vt->utf8_cp);
            return;
        }
        vt->utf8_rem = 0;
    }

    if (b < 0x80) {
        put_codepoint(vt, b);
    } else if ((b & 0xE0) == 0xC0) {
        vt->utf8_cp = b & 0x1Fu; vt->utf8_rem = 1;
    } else if ((b & 0xF0) == 0xE0) {
        vt->utf8_cp = b & 0x0Fu; vt->utf8_rem = 2;
    } else if ((b & 0xF8) == 0xF0) {
        vt->utf8_cp = b & 0x07u; vt->utf8_rem = 3;
    }
}

void vt_feed(vt_t *vt, const uint8_t *data, size_t len, uint64_t now_ms) {
    if (!vt) return;
    vt->cur_now_ms = now_ms;
    for (size_t i = 0; i < len; i++) feed_byte(vt, data[i]);
}

void vt_scroll_view(vt_t *vt, int delta_lines) {
    if (!vt || vt->alt_active) return;
    vt->view_offset += delta_lines;
    if (vt->view_offset < 0) vt->view_offset = 0;
    if (vt->view_offset > vt->sb_count) vt->view_offset = vt->sb_count;
    vt->dirty = true;
}

void vt_scroll_reset(vt_t *vt) {
    if (!vt) return;
    if (vt->view_offset != 0) {
        vt->view_offset = 0;
        vt->dirty = true;
    }
}

bool vt_is_dirty(const vt_t *vt) { return vt ? vt->dirty : false; }
void vt_clear_dirty(vt_t *vt) { if (vt) vt->dirty = false; }
bool vt_has_active_anim(const vt_t *vt, uint64_t now_ms) {
    if (!vt || vt->last_write_ms == 0 || now_ms < vt->last_write_ms) return false;
    return (now_ms - vt->last_write_ms) < (CELL_FX_MS + 30u);
}
bool vt_is_alt_screen(const vt_t *vt) { return vt ? vt->alt_active : false; }
int  vt_view_offset(const vt_t *vt) { return vt ? vt->view_offset : 0; }
void vt_cursor_pos(const vt_t *vt, int *cx, int *cy) {
    if (cx) *cx = vt ? vt->cx : 0;
    if (cy) *cy = vt ? vt->cy : 0;
}
int  vt_cols(const vt_t *vt) { return vt ? vt->cols : 0; }
int  vt_rows(const vt_t *vt) { return vt ? vt->rows : 0; }

static const cell_t *get_visible_row(const vt_t *vt, int screen_y) {
    if (vt->view_offset <= 0 || vt->alt_active) {
        return vt->cells + (size_t)screen_y * (size_t)vt->cols;
    }
    int sb_idx = vt->view_offset - 1 - screen_y;
    if (sb_idx >= 0) {
        /* 0 = most recent scrollback line */
        int pos = (vt->sb_head - 1 - sb_idx + vt->sb_cap * 2) % vt->sb_cap;
        return vt->sb_buf + (size_t)pos * (size_t)vt->sb_cols;
    }
    int live_y = screen_y - vt->view_offset;
    if (live_y >= 0 && live_y < vt->rows) {
        return vt->cells + (size_t)live_y * (size_t)vt->cols;
    }
    return vt->cells;
}

static uint32_t dim_color(uint32_t c) {
    uint32_t r = ((c >> 16) & 0xFFu) * 2 / 3;
    uint32_t g = ((c >>  8) & 0xFFu) * 2 / 3;
    uint32_t b = ( c        & 0xFFu) * 2 / 3;
    return (r << 16) | (g << 8) | b;
}

void vt_render(const vt_t *vt, surface_t *s, rect_t inner, bool cursor_visible, fx_mode_t fx_mode, uint64_t now_ms) {
    if (!vt) return;
    gfx_fill_rect(s, inner.x, inner.y, inner.w, inner.h, COL_TERM_BG);

    for (int y = 0; y < vt->rows; y++) {
        const cell_t *row = get_visible_row(vt, y);
        int py = inner.y + y * CELL_H;
        for (int x = 0; x < vt->cols; x++) {
            const cell_t *c = &row[x];
            if (c->attr & ATTR_CONT) continue;

            int px = inner.x + x * CELL_W;
            uint32_t fg = c->fg;
            uint32_t bg = c->bg;
            if (c->attr & ATTR_DIM) fg = dim_color(fg);
            if (c->attr & ATTR_REVERSE) { uint32_t t = fg; fg = bg; bg = t; }

            bool is_cur = cursor_visible && vt->cursor_show && vt->view_offset == 0 &&
                          x == vt->cx && y == vt->cy;

            /* Newly-written cell phosphor decay & arcade pop shader */
            int y_off = 0;
            if (fx_mode != FX_OFF && !is_cur && c->born_ms > 0 && now_ms >= c->born_ms) {
                uint64_t age = now_ms - c->born_ms;
                if (age < CELL_FX_MS) {
                    uint8_t k = (uint8_t)(((CELL_FX_MS - age) * 255u) / CELL_FX_MS);
                    if (c->attr & ATTR_WIDE) {
                        if (age < 70) y_off = -2;
                        else if (age < 130) y_off = -1;
                        bg = gfx_lerp_color(bg, COL_ACCENT, (uint8_t)(k / 5u));
                    } else {
                        fg = gfx_lerp_color(fg, 0xCCF7FFu, (uint8_t)((k * 200u) / 255u));
                        bg = gfx_lerp_color(bg, COL_ACCENT, (uint8_t)(k / 6u));
                        if (age < 45 && fx_mode == FX_FULL) y_off = -1;
                    }
                }
            }

            if (is_cur) {
                bg = COL_ACCENT;
                fg = COL_TERM_BG;
            }

            if (c->attr & ATTR_WIDE) {
                if (bg != COL_TERM_BG) {
                    gfx_fill_rect(s, px, py, EMOJI_W, EMOJI_H, bg);
                }
                if (!gfx_draw_emoji(s, px, py + y_off, c->cp, bg, false)) {
                    gfx_draw_glyph(s, px, py + y_off, '?', fg, bg, true, false);
                }
            } else {
                if (y_off != 0) {
                    gfx_fill_rect(s, px, py, CELL_W, CELL_H, bg);
                    gfx_draw_glyph(s, px, py + y_off, c->cp, fg, bg, false, (c->attr & ATTR_BOLD) != 0);
                } else {
                    gfx_draw_glyph(s, px, py, c->cp, fg, bg, true, (c->attr & ATTR_BOLD) != 0);
                }
                if (c->attr & ATTR_UNDERLINE) {
                    gfx_hline(s, px, py + CELL_H - 2, CELL_W, fg);
                }
            }
        }
    }

    /* Scrollback indicator pill at bottom-right when viewing history */
    if (vt->view_offset > 0) {
        char buf[32];
        int n = vt->view_offset;
        int bx = inner.x + inner.w - 116;
        int by = inner.y + inner.h - 20;
        buf[0] = '+';
        int len = 1;
        char num[16]; int nl = 0;
        do { num[nl++] = (char)('0' + (n % 10)); n /= 10; } while (n > 0 && nl < 12);
        while (nl > 0) buf[len++] = num[--nl];
        memcpy(buf + len, " LINES", 7);
        gfx_fill_rect(s, bx - 4, by - 2, 114, 20, COL_PANEL_BG2);
        gfx_hline(s, bx - 4, by - 2, 114, COL_GOLD);
        gfx_draw_text(s, bx, by, buf, COL_GOLD, COL_PANEL_BG2, false, true);
    }
}

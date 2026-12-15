#include "xterm.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    ST_GROUND = 0,
    ST_ESC,
    ST_CSI,
    ST_OSC,
    ST_OSC_ESC,
    ST_CHARSET,
    ST_DCS,
    ST_DCS_ESC
} vt_state_t;

typedef struct {
    int abs_y;
    int col_start;
    int col_end;   /* exclusive */
} vt_match_t;

#define VT_MAX_MATCHES  2048
#define VT_CSI_MAX_PAR  32
#define VT_KBD_STACK    8
#define VT_SYNC_TIMEOUT 150u

struct vt {
    int cols, rows;
    int cx, cy;
    int saved_cx, saved_cy;
    bool saved_wrap;
    uint32_t saved_fg, saved_bg;
    uint16_t saved_attr;
    int8_t   saved_fg_ansi_idx;
    int top, bot;
    bool autowrap;
    bool wrap_pending;
    bool zwj_pending;
    uint32_t last_cp;
    bool cursor_show;
    bool alt_active;
    bool dirty;
    int  dirty_y0;
    int  dirty_y1;

    const catlas_t *atlas;

    /* Terminal modes */
    bool app_cursor;
    bool bracketed_paste;
    bool sync_update;
    uint64_t sync_start_ms;
    int  mouse_mode;
    bool mouse_sgr;
    int  cursor_style;   /* 0=block, 1=bar, 2=underline (DECSCUSR) */
    bool cursor_blink;
    bool has_blink_cells;

    /* Enhanced keyboard modes (Kitty keyboard protocol + xterm modifyOtherKeys) */
    uint8_t kbd_stack[VT_KBD_STACK];
    int     kbd_sp;
    uint8_t alt_kbd_stack[VT_KBD_STACK];
    int     alt_kbd_sp;
    int     modify_other_keys;

    /* Current SGR attributes */
    uint32_t fg, bg;
    uint16_t attr;
    int8_t   fg_ansi_idx;

    /* Grids + per-row soft-wrap flags */
    vt_cell_t *cells;
    vt_cell_t *alt_cells;
    uint8_t   *row_wrapped;
    uint8_t   *alt_row_wrapped;
    uint8_t   *row_has_blink;
    int alt_saved_cx, alt_saved_cy;

    /* Ring-buffer scrollback */
    vt_cell_t *sb_buf;
    uint8_t   *sb_wrapped;
    int        sb_cap;
    int        sb_cols;
    int        sb_head;
    int        sb_count;
    int        view_offset;

    /* Selection in absolute line coords (0 = oldest scrollback, sb_count = live row 0) */
    vt_sel_mode_t sel_mode;
    bool          sel_active;
    int           sel_ax, sel_ay;
    int           sel_bx, sel_by;
    int           sel_word_ax0, sel_word_ax1;
    int           sel_chars;
    bool          sel_stats_valid;

    /* Scrollback search */
    char       search_query[128];
    vt_match_t matches[VT_MAX_MATCHES];
    int        match_count;
    int        match_cur;

    /* Streaming UTF-8 decoder */
    uint32_t utf8_cp;
    int      utf8_rem;

    /* Escape / CSI / OSC parser */
    vt_state_t state;
    char       csi_prefix;
    char       csi_interm;
    int        csi_params[VT_CSI_MAX_PAR];
    uint8_t    csi_sub[VT_CSI_MAX_PAR]; /* 1 if preceded by ':' subparam separator */
    int        csi_nparam;
    int        csi_cur;
    bool       csi_has_val;
    bool       csi_cur_sub;

    char       osc_buf[8192];
    size_t     osc_len;

    /* Timing & callbacks */
    uint64_t      cur_now_ms;
    uint64_t      last_write_ms;
    vt_title_cb_t on_title;
    vt_cwd_cb_t   on_cwd;
    vt_reply_cb_t on_reply;
    vt_bell_cb_t  on_bell;
    vt_osc52_cb_t on_osc52;
    void         *cb_ud;
};

static uint32_t ansi256_color(int idx) {
    if (idx < 0) idx = 0;
    if (idx < 16) return CFG_ANSI16[idx];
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

static inline vt_cell_t blank_cell(uint32_t fg, uint32_t bg, uint16_t def_flags) {
    vt_cell_t c = { ' ', fg, bg, 0, def_flags, -1 };
    return c;
}

static inline vt_cell_t *row_ptr(vt_t *vt, int y) {
    return vt->cells + (size_t)y * (size_t)vt->cols;
}

static inline void mark_all_dirty(vt_t *vt) {
    vt->dirty    = true;
    vt->dirty_y0 = 0;
    vt->dirty_y1 = vt->rows - 1;
    if (vt->sel_active) vt->sel_stats_valid = false;
}

static inline void mark_row_dirty(vt_t *vt, int y) {
    vt->dirty = true;
    if (vt->sel_active) vt->sel_stats_valid = false;
    if (vt->view_offset > 0) {
        vt->dirty_y0 = 0;
        vt->dirty_y1 = vt->rows - 1;
        return;
    }
    if (y < 0) y = 0;
    if (y >= vt->rows) y = vt->rows - 1;
    if (y < vt->dirty_y0) vt->dirty_y0 = y;
    if (y > vt->dirty_y1) vt->dirty_y1 = y;
}

static inline void mark_rows_dirty(vt_t *vt, int y0, int y1) {
    vt->dirty = true;
    if (vt->sel_active) vt->sel_stats_valid = false;
    if (vt->view_offset > 0) {
        vt->dirty_y0 = 0;
        vt->dirty_y1 = vt->rows - 1;
        return;
    }
    if (y0 < 0) y0 = 0;
    if (y1 >= vt->rows) y1 = vt->rows - 1;
    if (y0 > y1) return;
    if (y0 < vt->dirty_y0) vt->dirty_y0 = y0;
    if (y1 > vt->dirty_y1) vt->dirty_y1 = y1;
}

static inline void mark_cursor_dirty(vt_t *vt) {
    vt->dirty = true;
}

/* Absolute line lookup: 0..sb_count-1 in scrollback, sb_count..sb_count+rows-1 live */
static const vt_cell_t *get_abs_row(const vt_t *vt, int abs_y, int *out_cols, uint8_t *out_wrapped) {
    if (vt->alt_active) {
        if (abs_y < 0) abs_y = 0;
        if (abs_y >= vt->rows) abs_y = vt->rows - 1;
        if (out_cols) *out_cols = vt->cols;
        if (out_wrapped) *out_wrapped = vt->row_wrapped[abs_y];
        return vt->cells + (size_t)abs_y * (size_t)vt->cols;
    }
    int total = vt->sb_count + vt->rows;
    if (abs_y < 0) abs_y = 0;
    if (abs_y >= total) abs_y = total - 1;

    if (abs_y < vt->sb_count) {
        /* 0 = oldest stored line */
        int age = vt->sb_count - 1 - abs_y;
        int pos = (vt->sb_head - 1 - age + vt->sb_cap * 2) % vt->sb_cap;
        if (out_cols) *out_cols = vt->sb_cols < vt->cols ? vt->sb_cols : vt->cols;
        if (out_wrapped) *out_wrapped = vt->sb_wrapped[pos];
        return vt->sb_buf + (size_t)pos * (size_t)vt->sb_cols;
    }
    int live_y = abs_y - vt->sb_count;
    if (out_cols) *out_cols = vt->cols;
    if (out_wrapped) *out_wrapped = vt->row_wrapped[live_y];
    return vt->cells + (size_t)live_y * (size_t)vt->cols;
}

static int screen_to_abs_y(const vt_t *vt, int screen_y) {
    if (screen_y < 0) screen_y = 0;
    if (screen_y >= vt->rows) screen_y = vt->rows - 1;
    if (vt->alt_active) return screen_y;
    int ay = vt->sb_count - vt->view_offset + screen_y;
    if (ay < 0) ay = 0;
    if (ay >= vt->sb_count + vt->rows) ay = vt->sb_count + vt->rows - 1;
    return ay;
}

static void clear_row(vt_t *vt, int y, int x0, int x1) {
    if (y < 0 || y >= vt->rows) return;
    if (x0 < 0) x0 = 0;
    if (x1 > vt->cols) x1 = vt->cols;
    if (x0 >= x1) return;
    vt_cell_t *r = row_ptr(vt, y);
    uint16_t def_flag = (uint16_t)(vt->attr & (ATTR_DEFAULT_FG | ATTR_DEFAULT_BG));
    vt_cell_t b = blank_cell(vt->fg, vt->bg, def_flag);
    /* Clean orphan wide/cont halves at erase boundaries */
    if (x0 > 0 && (r[x0].attr & ATTR_CONT)) r[x0 - 1] = b;
    if (x1 < vt->cols && (r[x1 - 1].attr & ATTR_WIDE)) r[x1] = b;
    for (int x = x0; x < x1; x++) r[x] = b;
    if (x1 >= vt->cols && vt->row_wrapped) {
        vt->row_wrapped[y] = 0;
    }
    mark_row_dirty(vt, y);
}

static void push_scrollback(vt_t *vt, const vt_cell_t *line, uint8_t wrapped) {
    if (!vt->sb_buf || vt->sb_cap <= 0 || vt->alt_active) return;
    vt_cell_t *dst = vt->sb_buf + (size_t)vt->sb_head * (size_t)vt->sb_cols;
    int copy_n = vt->cols < vt->sb_cols ? vt->cols : vt->sb_cols;
    memcpy(dst, line, (size_t)copy_n * sizeof(vt_cell_t));
    vt_cell_t b = blank_cell(CFG_COL_FG, CFG_COL_BG, ATTR_DEFAULT_FG | ATTR_DEFAULT_BG);
    for (int i = copy_n; i < vt->sb_cols; i++) dst[i] = b;
    vt->sb_wrapped[vt->sb_head] = wrapped;
    vt->sb_head = (vt->sb_head + 1) % vt->sb_cap;
    if (vt->sb_count < vt->sb_cap) {
        vt->sb_count++;
    } else if (vt->sel_active) {
        /* Scrollback ring wrapped: shift selection absolute Y up by 1 */
        vt->sel_ay--;
        vt->sel_by--;
        if (vt->sel_ay < 0 && vt->sel_by < 0) vt->sel_active = false;
        if (vt->sel_ay < 0) vt->sel_ay = 0;
        if (vt->sel_by < 0) vt->sel_by = 0;
        vt->sel_stats_valid = false;
    }
    if (vt->view_offset > 0 && vt->view_offset < vt->sb_count) vt->view_offset++;
}

static void scroll_up(vt_t *vt, int top, int bot, int n) {
    if (n <= 0 || top >= bot) return;
    int span = bot - top + 1;
    if (n > span) n = span;
    if (top == 0 && bot == vt->rows - 1) {
        for (int i = 0; i < n; i++) {
            push_scrollback(vt, row_ptr(vt, i), vt->row_wrapped[i]);
        }
    }
    for (int y = top; y <= bot - n; y++) {
        memcpy(row_ptr(vt, y), row_ptr(vt, y + n), (size_t)vt->cols * sizeof(vt_cell_t));
        vt->row_wrapped[y] = vt->row_wrapped[y + n];
    }
    for (int y = bot - n + 1; y <= bot; y++) clear_row(vt, y, 0, vt->cols);
    mark_rows_dirty(vt, top, bot);
}

static void scroll_down(vt_t *vt, int top, int bot, int n) {
    if (n <= 0 || top >= bot) return;
    int span = bot - top + 1;
    if (n > span) n = span;
    for (int y = bot; y >= top + n; y--) {
        memcpy(row_ptr(vt, y), row_ptr(vt, y - n), (size_t)vt->cols * sizeof(vt_cell_t));
        vt->row_wrapped[y] = vt->row_wrapped[y - n];
    }
    for (int y = top; y < top + n; y++) clear_row(vt, y, 0, vt->cols);
    mark_rows_dirty(vt, top, bot);
}

static void enter_alt_screen(vt_t *vt) {
    if (vt->alt_active) return;
    memcpy(vt->alt_cells, vt->cells, (size_t)vt->cols * (size_t)vt->rows * sizeof(vt_cell_t));
    memcpy(vt->alt_row_wrapped, vt->row_wrapped, (size_t)vt->rows);
    vt->alt_saved_cx = vt->cx;
    vt->alt_saved_cy = vt->cy;
    vt->alt_active = true;
    vt->view_offset = 0;
    vt->sel_active = false;
    for (int y = 0; y < vt->rows; y++) clear_row(vt, y, 0, vt->cols);
    vt->cx = 0; vt->cy = 0; vt->wrap_pending = false;
    mark_all_dirty(vt);
}

static void leave_alt_screen(vt_t *vt) {
    if (!vt->alt_active) return;
    memcpy(vt->cells, vt->alt_cells, (size_t)vt->cols * (size_t)vt->rows * sizeof(vt_cell_t));
    memcpy(vt->row_wrapped, vt->alt_row_wrapped, (size_t)vt->rows);
    vt->cx = vt->alt_saved_cx;
    vt->cy = vt->alt_saved_cy;
    vt->alt_active = false;
    vt->sel_active = false;
    vt->wrap_pending = false;
    mark_all_dirty(vt);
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
    vt->fg = CFG_COL_FG;
    vt->bg = CFG_COL_BG;
    vt->attr = ATTR_DEFAULT_FG | ATTR_DEFAULT_BG;
    vt->fg_ansi_idx = -1;
    vt->saved_fg = vt->fg;
    vt->saved_bg = vt->bg;
    vt->saved_attr = vt->attr;
    vt->saved_fg_ansi_idx = -1;
    vt->autowrap = true;
    vt->cursor_show = true;
    vt->cursor_style = CFG_CURSOR_STYLE;
    vt->cursor_blink = true;
    mark_all_dirty(vt);

    size_t n = (size_t)cols * (size_t)rows;
    vt->cells           = malloc(n * sizeof(vt_cell_t));
    vt->alt_cells       = malloc(n * sizeof(vt_cell_t));
    vt->row_wrapped     = calloc((size_t)rows, 1);
    vt->alt_row_wrapped = calloc((size_t)rows, 1);
    vt->row_has_blink   = calloc((size_t)rows, 1);
    for (size_t i = 0; i < n; i++) {
        vt->cells[i]     = blank_cell(vt->fg, vt->bg, ATTR_DEFAULT_FG | ATTR_DEFAULT_BG);
        vt->alt_cells[i] = blank_cell(vt->fg, vt->bg, ATTR_DEFAULT_FG | ATTR_DEFAULT_BG);
    }

    vt->sb_cap  = scrollback_lines;
    vt->sb_cols = cols > 256 ? cols : 256;
    if (vt->sb_cap > 0) {
        vt->sb_buf     = calloc((size_t)vt->sb_cap * (size_t)vt->sb_cols, sizeof(vt_cell_t));
        vt->sb_wrapped = calloc((size_t)vt->sb_cap, 1);
    }
    return vt;
}

void vt_destroy(vt_t *vt) {
    if (!vt) return;
    free(vt->cells);
    free(vt->alt_cells);
    free(vt->row_wrapped);
    free(vt->alt_row_wrapped);
    free(vt->row_has_blink);
    free(vt->sb_buf);
    free(vt->sb_wrapped);
    free(vt);
}

void vt_set_atlas(vt_t *vt, const catlas_t *atlas) {
    if (vt) vt->atlas = atlas;
}

void vt_set_callbacks(vt_t *vt, vt_title_cb_t on_title, vt_cwd_cb_t on_cwd,
                      vt_reply_cb_t on_reply, vt_bell_cb_t on_bell,
                      vt_osc52_cb_t on_osc52, void *ud) {
    if (!vt) return;
    vt->on_title = on_title;
    vt->on_cwd   = on_cwd;
    vt->on_reply = on_reply;
    vt->on_bell  = on_bell;
    vt->on_osc52 = on_osc52;
    vt->cb_ud    = ud;
}

void vt_reset(vt_t *vt) {
    if (!vt) return;
    vt->fg = CFG_COL_FG;
    vt->bg = CFG_COL_BG;
    vt->attr = ATTR_DEFAULT_FG | ATTR_DEFAULT_BG;
    vt->fg_ansi_idx = -1;
    vt->saved_cx = 0; vt->saved_cy = 0; vt->saved_wrap = false;
    vt->saved_fg = vt->fg; vt->saved_bg = vt->bg;
    vt->saved_attr = vt->attr; vt->saved_fg_ansi_idx = -1;
    vt->cx = 0; vt->cy = 0;
    vt->top = 0; vt->bot = vt->rows - 1;
    vt->autowrap = true;
    vt->wrap_pending = false;
    vt->zwj_pending = false;
    vt->last_cp = 0;
    vt->cursor_show = true;
    vt->cursor_style = CFG_CURSOR_STYLE;
    vt->cursor_blink = true;
    vt->app_cursor = false;
    vt->bracketed_paste = false;
    vt->sync_update = false;
    vt->sync_start_ms = 0;
    vt->mouse_mode = 0;
    vt->mouse_sgr = false;
    vt->kbd_sp = 0;
    vt->alt_kbd_sp = 0;
    vt->modify_other_keys = 0;
    vt->alt_active = false;
    vt->view_offset = 0;
    vt->sel_active = false;
    for (int y = 0; y < vt->rows; y++) clear_row(vt, y, 0, vt->cols);
    if (vt->row_has_blink) memset(vt->row_has_blink, 0, (size_t)vt->rows);
    vt->has_blink_cells = false;
    mark_all_dirty(vt);
}

void vt_clear_scrollback(vt_t *vt) {
    if (!vt) return;
    vt->sb_count = 0;
    vt->sb_head = 0;
    vt->view_offset = 0;
    vt->sel_active = false;
    vt->match_count = 0;
    mark_all_dirty(vt);
}

void vt_resize(vt_t *vt, int cols, int rows) {
    if (!vt || cols < 10 || rows < 4) return;
    if (cols == vt->cols && rows == vt->rows) return;

    size_t n = (size_t)cols * (size_t)rows;
    vt_cell_t *nc = malloc(n * sizeof(vt_cell_t));
    vt_cell_t *na = malloc(n * sizeof(vt_cell_t));
    uint8_t   *nw = calloc((size_t)rows, 1);
    uint8_t   *naw = calloc((size_t)rows, 1);
    uint8_t   *nb = calloc((size_t)rows, 1);
    if (!nc || !na || !nw || !naw || !nb) {
        free(nc); free(na); free(nw); free(naw); free(nb);
        return;
    }

    for (size_t i = 0; i < n; i++) {
        nc[i] = blank_cell(CFG_COL_FG, CFG_COL_BG, ATTR_DEFAULT_FG | ATTR_DEFAULT_BG);
        na[i] = blank_cell(CFG_COL_FG, CFG_COL_BG, ATTR_DEFAULT_FG | ATTR_DEFAULT_BG);
    }

    int copy_r = rows < vt->rows ? rows : vt->rows;
    int copy_c = cols < vt->cols ? cols : vt->cols;
    for (int y = 0; y < copy_r; y++) {
        memcpy(nc + (size_t)y * (size_t)cols, vt->cells + (size_t)y * (size_t)vt->cols,
               (size_t)copy_c * sizeof(vt_cell_t));
        memcpy(na + (size_t)y * (size_t)cols, vt->alt_cells + (size_t)y * (size_t)vt->cols,
               (size_t)copy_c * sizeof(vt_cell_t));
        nw[y]  = vt->row_wrapped[y];
        naw[y] = vt->alt_row_wrapped[y];
    }

    free(vt->cells);
    free(vt->alt_cells);
    free(vt->row_wrapped);
    free(vt->alt_row_wrapped);
    free(vt->row_has_blink);
    vt->cells           = nc;
    vt->alt_cells       = na;
    vt->row_wrapped     = nw;
    vt->alt_row_wrapped = naw;
    vt->row_has_blink   = nb;
    vt->has_blink_cells = false;
    vt->cols = cols;
    vt->rows = rows;
    vt->top = 0;
    vt->bot = rows - 1;
    if (vt->cx >= cols) vt->cx = cols - 1;
    if (vt->cy >= rows) vt->cy = rows - 1;
    vt->wrap_pending = false;
    vt->view_offset = 0;
    vt->sel_active = false;
    mark_all_dirty(vt);
}

static void handle_sgr(vt_t *vt) {
    int n = vt->csi_nparam;
    if (n == 0) {
        vt->fg = CFG_COL_FG;
        vt->bg = CFG_COL_BG;
        vt->attr = ATTR_DEFAULT_FG | ATTR_DEFAULT_BG;
        vt->fg_ansi_idx = -1;
        return;
    }
    for (int i = 0; i < n; i++) {
        if (vt->csi_sub[i]) continue; /* handled as subparam of preceding code */
        int p = vt->csi_params[i];
        if (p == 0) {
            vt->fg = CFG_COL_FG;
            vt->bg = CFG_COL_BG;
            vt->attr = ATTR_DEFAULT_FG | ATTR_DEFAULT_BG;
            vt->fg_ansi_idx = -1;
        } else if (p == 1)  vt->attr |= ATTR_BOLD;
        else if (p == 2)    vt->attr |= ATTR_DIM;
        else if (p == 3)    vt->attr |= ATTR_ITALIC;
        else if (p == 4) {
            vt->attr &= (uint16_t)~(ATTR_UNDERLINE | ATTR_DOUBLE_UNDER | ATTR_UNDERCURL);
            if (i + 1 < n && vt->csi_sub[i + 1]) {
                int sub = vt->csi_params[++i];
                if (sub == 1)      vt->attr |= ATTR_UNDERLINE;
                else if (sub == 2) vt->attr |= ATTR_DOUBLE_UNDER;
                else if (sub == 3) vt->attr |= ATTR_UNDERCURL;
                else if (sub == 4 || sub == 5) vt->attr |= ATTR_UNDERLINE;
            } else {
                vt->attr |= ATTR_UNDERLINE;
            }
        }
        else if (p == 5 || p == 6) vt->attr |= ATTR_BLINK;
        else if (p == 7)    vt->attr |= ATTR_REVERSE;
        else if (p == 8)    vt->attr |= ATTR_HIDDEN;
        else if (p == 9)    vt->attr |= ATTR_STRIKE;
        else if (p == 21)   { vt->attr &= (uint16_t)~(ATTR_UNDERLINE | ATTR_UNDERCURL); vt->attr |= ATTR_DOUBLE_UNDER; }
        else if (p == 22)   vt->attr &= (uint16_t)~(ATTR_BOLD | ATTR_DIM);
        else if (p == 23)   vt->attr &= (uint16_t)~ATTR_ITALIC;
        else if (p == 24)   vt->attr &= (uint16_t)~(ATTR_UNDERLINE | ATTR_DOUBLE_UNDER | ATTR_UNDERCURL);
        else if (p == 25)   vt->attr &= (uint16_t)~ATTR_BLINK;
        else if (p == 27)   vt->attr &= (uint16_t)~ATTR_REVERSE;
        else if (p == 28)   vt->attr &= (uint16_t)~ATTR_HIDDEN;
        else if (p == 29)   vt->attr &= (uint16_t)~ATTR_STRIKE;
        else if (p == 53)   vt->attr |= ATTR_OVERLINE;
        else if (p == 55)   vt->attr &= (uint16_t)~ATTR_OVERLINE;
        else if (p >= 30 && p <= 37) {
            vt->fg = CFG_ANSI16[p - 30];
            vt->fg_ansi_idx = (int8_t)(p - 30);
            vt->attr &= (uint16_t)~ATTR_DEFAULT_FG;
        } else if (p == 39) {
            vt->fg = CFG_COL_FG;
            vt->fg_ansi_idx = -1;
            vt->attr |= ATTR_DEFAULT_FG;
        } else if (p >= 40 && p <= 47) {
            vt->bg = CFG_ANSI16[p - 40];
            vt->attr &= (uint16_t)~ATTR_DEFAULT_BG;
        } else if (p == 49) {
            vt->bg = CFG_COL_BG;
            vt->attr |= ATTR_DEFAULT_BG;
        } else if (p >= 90 && p <= 97) {
            vt->fg = CFG_ANSI16[p - 90 + 8];
            vt->fg_ansi_idx = -1;
            vt->attr &= (uint16_t)~ATTR_DEFAULT_FG;
        } else if (p >= 100 && p <= 107) {
            vt->bg = CFG_ANSI16[p - 100 + 8];
            vt->attr &= (uint16_t)~ATTR_DEFAULT_BG;
        } else if ((p == 38 || p == 48 || p == 58) && i + 1 < n) {
            int mode = vt->csi_params[i + 1];
            uint32_t col = CFG_COL_FG;
            if (mode == 5 && i + 2 < n) {
                col = ansi256_color(vt->csi_params[i + 2]);
                i += 2;
            } else if (mode == 2 && i + 4 < n) {
                int off = (i + 5 < n && vt->csi_sub[i + 2] && vt->csi_sub[i + 5]) ? 1 : 0; /* optional colorspace id */
                int r = vt->csi_params[i + 2 + off] & 0xFF;
                int g = vt->csi_params[i + 3 + off] & 0xFF;
                int b = vt->csi_params[i + 4 + off] & 0xFF;
                col = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
                i += 4 + off;
            }
            if (p == 38) {
                vt->fg = col;
                vt->fg_ansi_idx = -1;
                vt->attr &= (uint16_t)~ATTR_DEFAULT_FG;
            } else if (p == 48) {
                vt->bg = col;
                vt->attr &= (uint16_t)~ATTR_DEFAULT_BG;
            }
            /* p == 58 (underline color): parameters consumed cleanly above */
        } else if (p == 59) {
            /* default underline color: no-op */
        }
    }
}

static size_t b64_decode(const char *src, char *dst, size_t dst_cap) {
    static const int8_t T[256] = {
        ['A']=0,['B']=1,['C']=2,['D']=3,['E']=4,['F']=5,['G']=6,['H']=7,['I']=8,['J']=9,
        ['K']=10,['L']=11,['M']=12,['N']=13,['O']=14,['P']=15,['Q']=16,['R']=17,['S']=18,['T']=19,
        ['U']=20,['V']=21,['W']=22,['X']=23,['Y']=24,['Z']=25,['a']=26,['b']=27,['c']=28,['d']=29,
        ['e']=30,['f']=31,['g']=32,['h']=33,['i']=34,['j']=35,['k']=36,['l']=37,['m']=38,['n']=39,
        ['o']=40,['p']=41,['q']=42,['r']=43,['s']=44,['t']=45,['u']=46,['v']=47,['w']=48,['x']=49,
        ['y']=50,['z']=51,['0']=52,['1']=53,['2']=54,['3']=55,['4']=56,['5']=57,['6']=58,['7']=59,
        ['8']=60,['9']=61,['+']=62,['/']=63
    };
    uint32_t acc = 0;
    int bits = 0;
    size_t out = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && *p != '='; p++) {
        unsigned char c = *p;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/'))
            continue;
        acc = (acc << 6) | (uint32_t)T[c];
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (out + 1 < dst_cap) dst[out++] = (char)((acc >> bits) & 0xFFu);
        }
    }
    if (dst_cap > 0) dst[out] = '\0';
    return out;
}

static int csi_p(const vt_t *vt, int idx, int def) {
    if (idx >= vt->csi_nparam || vt->csi_params[idx] == 0) return def;
    return vt->csi_params[idx];
}

static void handle_osc(vt_t *vt) {
    vt->osc_buf[vt->osc_len] = '\0';
    char *sep = strchr(vt->osc_buf, ';');
    if (!sep) return;
    *sep = '\0';
    int code = atoi(vt->osc_buf);
    const char *val = sep + 1;

    if ((code == 0 || code == 2) && vt->on_title) {
        vt->on_title(vt->cb_ud, val);
    } else if (code == 7 && vt->on_cwd) {
        const char *p = strstr(val, "file://");
        if (p) {
            p = strchr(p + 7, '/');
            if (p) {
                char decoded[512];
                size_t j = 0;
                for (size_t i = 0; p[i] && j + 1 < sizeof(decoded); i++) {
                    if (p[i] == '%' && isxdigit((unsigned char)p[i + 1]) && isxdigit((unsigned char)p[i + 2])) {
                        char hex[3] = { p[i + 1], p[i + 2], '\0' };
                        decoded[j++] = (char)strtol(hex, NULL, 16);
                        i += 2;
                    } else {
                        decoded[j++] = p[i];
                    }
                }
                decoded[j] = '\0';
                vt->on_cwd(vt->cb_ud, decoded);
            }
        }
    } else if (code == 52 && vt->on_osc52) {
        const char *b64 = strchr(val, ';');
        if (b64 && b64[1] && b64[1] != '?') {
            char decoded[6144];
            size_t dlen = b64_decode(b64 + 1, decoded, sizeof(decoded));
            if (dlen > 0) vt->on_osc52(vt->cb_ud, decoded, dlen);
        }
    }
}

static void put_codepoint(vt_t *vt, uint32_t cp);

static void save_cursor(vt_t *vt) {
    vt->saved_cx          = vt->cx;
    vt->saved_cy          = vt->cy;
    vt->saved_wrap        = vt->wrap_pending;
    vt->saved_fg          = vt->fg;
    vt->saved_bg          = vt->bg;
    vt->saved_attr        = vt->attr;
    vt->saved_fg_ansi_idx = vt->fg_ansi_idx;
}

static void restore_cursor(vt_t *vt) {
    vt->cx           = vt->saved_cx;
    vt->cy           = vt->saved_cy;
    if (vt->cx < 0) vt->cx = 0;
    if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
    if (vt->cy < 0) vt->cy = 0;
    if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
    vt->wrap_pending = vt->saved_wrap && (vt->cx == vt->cols - 1);
    vt->fg           = vt->saved_fg;
    vt->bg           = vt->saved_bg;
    vt->attr         = vt->saved_attr;
    vt->fg_ansi_idx  = vt->saved_fg_ansi_idx;
    mark_cursor_dirty(vt);
}

static void handle_csi(vt_t *vt, uint8_t ch) {
    if (vt->csi_has_val && vt->csi_nparam < VT_CSI_MAX_PAR) {
        vt->csi_sub[vt->csi_nparam] = vt->csi_cur_sub ? 1 : 0;
        vt->csi_params[vt->csi_nparam++] = vt->csi_cur;
    }

    /* DECSCUSR: CSI Ps SP q (cursor shape: block/underline/bar + blink) */
    if (vt->csi_prefix == 0 && vt->csi_interm == ' ' && ch == 'q') {
        int ps = vt->csi_nparam ? vt->csi_params[0] : 0;
        if (ps == 0 || ps == 1)      { vt->cursor_style = 0; vt->cursor_blink = true;  }
        else if (ps == 2)            { vt->cursor_style = 0; vt->cursor_blink = false; }
        else if (ps == 3)            { vt->cursor_style = 2; vt->cursor_blink = true;  }
        else if (ps == 4)            { vt->cursor_style = 2; vt->cursor_blink = false; }
        else if (ps == 5)            { vt->cursor_style = 1; vt->cursor_blink = true;  }
        else if (ps == 6)            { vt->cursor_style = 1; vt->cursor_blink = false; }
        mark_cursor_dirty(vt);
        return;
    }

    /* DECSTR: CSI ! p (soft terminal reset) */
    if (vt->csi_prefix == 0 && vt->csi_interm == '!' && ch == 'p') {
        vt->cursor_show = true;
        vt->autowrap = true;
        vt->app_cursor = false;
        vt->top = 0; vt->bot = vt->rows - 1;
        vt->fg = CFG_COL_FG; vt->bg = CFG_COL_BG;
        vt->attr = ATTR_DEFAULT_FG | ATTR_DEFAULT_BG;
        vt->fg_ansi_idx = -1;
        vt->wrap_pending = false;
        mark_cursor_dirty(vt);
        return;
    }

    /* Kitty Keyboard Protocol: CSI ? u (query), CSI > flags u (push), CSI < n u (pop), CSI = flags;mode u */
    if (vt->csi_interm == 0 && ch == 'u' &&
        (vt->csi_prefix == '?' || vt->csi_prefix == '>' || vt->csi_prefix == '<' || vt->csi_prefix == '=')) {
        uint8_t *stk = vt->alt_active ? vt->alt_kbd_stack : vt->kbd_stack;
        int     *sp  = vt->alt_active ? &vt->alt_kbd_sp   : &vt->kbd_sp;
        if (vt->csi_prefix == '?') {
            if (vt->on_reply) {
                char reply[32];
                unsigned fl = (*sp > 0) ? (unsigned)stk[*sp - 1] : 0u;
                int len = snprintf(reply, sizeof(reply), "\x1b[?%uu", fl);
                if (len > 0) vt->on_reply(vt->cb_ud, (const uint8_t *)reply, (size_t)len);
            }
        } else if (vt->csi_prefix == '>') {
            uint8_t fl = (uint8_t)(vt->csi_nparam ? (vt->csi_params[0] & 0x1F) : 0);
            if (*sp >= VT_KBD_STACK) {
                memmove(stk, stk + 1, (size_t)(VT_KBD_STACK - 1));
                *sp = VT_KBD_STACK - 1;
            }
            stk[(*sp)++] = fl;
        } else if (vt->csi_prefix == '<') {
            int pop_n = csi_p(vt, 0, 1);
            *sp -= pop_n;
            if (*sp < 0) *sp = 0;
        } else if (vt->csi_prefix == '=') {
            uint8_t fl   = (uint8_t)(vt->csi_nparam ? (vt->csi_params[0] & 0x1F) : 0);
            int     mode = (vt->csi_nparam >= 2) ? vt->csi_params[1] : 1;
            if (*sp == 0) stk[(*sp)++] = 0;
            if (mode == 1)      stk[*sp - 1] = fl;
            else if (mode == 2) stk[*sp - 1] |= fl;
            else if (mode == 3) stk[*sp - 1] &= (uint8_t)~fl;
        }
        return;
    }

    /* xterm modifyOtherKeys: CSI > 4 ; m (set) and CSI ? 4 m (query) */
    if (vt->csi_interm == 0 && ch == 'm' && (vt->csi_prefix == '>' || vt->csi_prefix == '?')) {
        if (vt->csi_prefix == '>') {
            if (vt->csi_nparam == 0) {
                vt->modify_other_keys = 0;
            } else if (vt->csi_params[0] == 4) {
                vt->modify_other_keys = (vt->csi_nparam >= 2) ? vt->csi_params[1] : 0;
            }
        } else if (vt->csi_prefix == '?' && vt->csi_nparam >= 1 && vt->csi_params[0] == 4 && vt->on_reply) {
            char reply[32];
            int len = snprintf(reply, sizeof(reply), "\x1b[>4;%dm", vt->modify_other_keys);
            if (len > 0) vt->on_reply(vt->cb_ud, (const uint8_t *)reply, (size_t)len);
        }
        return;
    }

    if (vt->csi_prefix == '?') {
        /* DECRQM: CSI ? Pm $ p (query DEC private mode support) */
        if (vt->csi_interm == '$' && ch == 'p' && vt->on_reply && vt->csi_nparam >= 1) {
            int p = vt->csi_params[0];
            int st = 0; /* 0 = not recognized, 1 = set, 2 = reset */
            if (p == 1)         st = vt->app_cursor ? 1 : 2;
            else if (p == 7)    st = vt->autowrap ? 1 : 2;
            else if (p == 25)   st = vt->cursor_show ? 1 : 2;
            else if (p == 1000 || p == 1002 || p == 1003) st = (vt->mouse_mode == p) ? 1 : 2;
            else if (p == 1006) st = vt->mouse_sgr ? 1 : 2;
            else if (p == 1049 || p == 47 || p == 1047) st = vt->alt_active ? 1 : 2;
            else if (p == 2004) st = vt->bracketed_paste ? 1 : 2;
            else if (p == 2026) st = vt->sync_update ? 1 : 2;
            char reply[32];
            int len = snprintf(reply, sizeof(reply), "\x1b[?%d;%d$y", p, st);
            if (len > 0) vt->on_reply(vt->cb_ud, (const uint8_t *)reply, (size_t)len);
            return;
        }
        if (vt->csi_interm != 0 || (ch != 'h' && ch != 'l')) return;
        bool set = (ch == 'h');
        for (int i = 0; i < vt->csi_nparam; i++) {
            int p = vt->csi_params[i];
            if (p == 1) vt->app_cursor = set;
            else if (p == 7) vt->autowrap = set;
            else if (p == 25) { vt->cursor_show = set; mark_cursor_dirty(vt); }
            else if (p == 1000 || p == 1002 || p == 1003) vt->mouse_mode = set ? p : 0;
            else if (p == 1006) vt->mouse_sgr = set;
            else if (p == 1049 || p == 47 || p == 1047) {
                if (set) enter_alt_screen(vt); else leave_alt_screen(vt);
            } else if (p == 2004) vt->bracketed_paste = set;
            else if (p == 2026) {
                vt->sync_update = set;
                vt->sync_start_ms = set ? vt->cur_now_ms : 0;
                if (!set) vt->dirty = true;
            }
        }
        return;
    }

    if (vt->csi_prefix != 0 || vt->csi_interm != 0) return;

    switch (ch) {
        case 'A':
            vt->cy -= csi_p(vt, 0, 1);
            if (vt->cy < vt->top) vt->cy = vt->top;
            vt->wrap_pending = false;
            break;
        case 'B':
        case 'e':
            vt->cy += csi_p(vt, 0, 1);
            if (vt->cy > vt->bot) vt->cy = vt->bot;
            vt->wrap_pending = false;
            break;
        case 'C':
        case 'a':
            vt->cx += csi_p(vt, 0, 1);
            if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
            vt->wrap_pending = false;
            break;
        case 'D':
            vt->cx -= csi_p(vt, 0, 1);
            if (vt->cx < 0) vt->cx = 0;
            vt->wrap_pending = false;
            break;
        case 'E':
            vt->cy += csi_p(vt, 0, 1);
            if (vt->cy > vt->bot) vt->cy = vt->bot;
            vt->cx = 0; vt->wrap_pending = false;
            break;
        case 'F':
            vt->cy -= csi_p(vt, 0, 1);
            if (vt->cy < vt->top) vt->cy = vt->top;
            vt->cx = 0; vt->wrap_pending = false;
            break;
        case 'G':
        case '`':
            vt->cx = csi_p(vt, 0, 1) - 1;
            if (vt->cx < 0) vt->cx = 0;
            if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
            vt->wrap_pending = false;
            break;
        case 'I': {
            int n = csi_p(vt, 0, 1);
            for (int k = 0; k < n; k++) {
                int next = (vt->cx + 8) & ~7;
                if (next >= vt->cols) { vt->cx = vt->cols - 1; break; }
                vt->cx = next;
            }
            vt->wrap_pending = false;
            break;
        }
        case 'Z': {
            int n = csi_p(vt, 0, 1);
            for (int k = 0; k < n; k++) {
                if (vt->cx <= 0) break;
                vt->cx = (vt->cx - 1) & ~7;
            }
            vt->wrap_pending = false;
            break;
        }
        case 'b': {
            if (vt->last_cp >= 0x20) {
                int n = csi_p(vt, 0, 1);
                if (n > vt->cols * 4) n = vt->cols * 4;
                for (int k = 0; k < n; k++) put_codepoint(vt, vt->last_cp);
            }
            break;
        }
        case 'd':
            vt->cy = csi_p(vt, 0, 1) - 1;
            if (vt->cy < 0) vt->cy = 0;
            if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
            vt->wrap_pending = false;
            break;
        case 'H':
        case 'f':
            vt->cy = csi_p(vt, 0, 1) - 1;
            vt->cx = csi_p(vt, 1, 1) - 1;
            if (vt->cy < 0) vt->cy = 0;
            if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
            if (vt->cx < 0) vt->cx = 0;
            if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
            vt->wrap_pending = false;
            break;
        case 'J': {
            int m = vt->csi_nparam ? vt->csi_params[0] : 0;
            if (m == 0) {
                clear_row(vt, vt->cy, vt->cx, vt->cols);
                for (int y = vt->cy + 1; y < vt->rows; y++) clear_row(vt, y, 0, vt->cols);
            } else if (m == 1) {
                for (int y = 0; y < vt->cy; y++) clear_row(vt, y, 0, vt->cols);
                clear_row(vt, vt->cy, 0, vt->cx + 1);
            } else if (m == 2) {
                for (int y = 0; y < vt->rows; y++) clear_row(vt, y, 0, vt->cols);
            } else if (m == 3) {
                vt_clear_scrollback(vt);
            }
            break;
        }
        case 'K': {
            int m = vt->csi_nparam ? vt->csi_params[0] : 0;
            if (m == 0) clear_row(vt, vt->cy, vt->cx, vt->cols);
            else if (m == 1) clear_row(vt, vt->cy, 0, vt->cx + 1);
            else if (m == 2) clear_row(vt, vt->cy, 0, vt->cols);
            break;
        }
        case 'X': {
            int n = csi_p(vt, 0, 1);
            clear_row(vt, vt->cy, vt->cx, vt->cx + n);
            break;
        }
        case 'L':
            if (vt->cy >= vt->top && vt->cy <= vt->bot) {
                scroll_down(vt, vt->cy, vt->bot, csi_p(vt, 0, 1));
                vt->cx = 0;
                vt->wrap_pending = false;
            }
            break;
        case 'M':
            if (vt->cy >= vt->top && vt->cy <= vt->bot) {
                scroll_up(vt, vt->cy, vt->bot, csi_p(vt, 0, 1));
                vt->cx = 0;
                vt->wrap_pending = false;
            }
            break;
        case 'S':
            scroll_up(vt, vt->top, vt->bot, csi_p(vt, 0, 1));
            break;
        case 'T':
            scroll_down(vt, vt->top, vt->bot, csi_p(vt, 0, 1));
            break;
        case 'P': {
            int n = csi_p(vt, 0, 1);
            vt_cell_t *r = row_ptr(vt, vt->cy);
            if (n > vt->cols - vt->cx) n = vt->cols - vt->cx;
            memmove(r + vt->cx, r + vt->cx + n, (size_t)(vt->cols - vt->cx - n) * sizeof(vt_cell_t));
            clear_row(vt, vt->cy, vt->cols - n, vt->cols);
            mark_row_dirty(vt, vt->cy);
            break;
        }
        case '@': {
            int n = csi_p(vt, 0, 1);
            vt_cell_t *r = row_ptr(vt, vt->cy);
            if (n > vt->cols - vt->cx) n = vt->cols - vt->cx;
            memmove(r + vt->cx + n, r + vt->cx, (size_t)(vt->cols - vt->cx - n) * sizeof(vt_cell_t));
            clear_row(vt, vt->cy, vt->cx, vt->cx + n);
            mark_row_dirty(vt, vt->cy);
            break;
        }
        case 'r': {
            int t = csi_p(vt, 0, 1) - 1;
            int b = csi_p(vt, 1, vt->rows) - 1;
            if (t < 0) t = 0;
            if (b >= vt->rows) b = vt->rows - 1;
            if (t < b) { vt->top = t; vt->bot = b; }
            vt->cx = 0; vt->cy = 0; vt->wrap_pending = false;
            mark_cursor_dirty(vt);
            break;
        }
        case 's':
            save_cursor(vt);
            return;
        case 'u':
            vt->cx = vt->saved_cx;
            vt->cy = vt->saved_cy;
            if (vt->cx < 0) vt->cx = 0;
            if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
            if (vt->cy < 0) vt->cy = 0;
            if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
            vt->wrap_pending = false;
            mark_cursor_dirty(vt);
            break;
        case 'm':
            handle_sgr(vt);
            return;
        case 'c':
            if (vt->on_reply) {
                static const uint8_t da1[] = "\x1b[?62;22c";
                vt->on_reply(vt->cb_ud, da1, sizeof(da1) - 1);
            }
            return;
        case 'n':
            if (vt->on_reply && vt->csi_nparam >= 1) {
                char reply[32];
                if (vt->csi_params[0] == 5) {
                    vt->on_reply(vt->cb_ud, (const uint8_t *)"\x1b[0n", 4);
                } else if (vt->csi_params[0] == 6) {
                    int len = snprintf(reply, sizeof(reply), "\x1b[%d;%dR", vt->cy + 1, vt->cx + 1);
                    if (len > 0) vt->on_reply(vt->cb_ud, (const uint8_t *)reply, (size_t)len);
                }
            }
            return;
        default:
            return;
    }
    mark_cursor_dirty(vt);
}

static void newline(vt_t *vt, bool is_wrap) {
    if (is_wrap && vt->cy >= 0 && vt->cy < vt->rows) {
        vt->row_wrapped[vt->cy] = 1;
    }
    vt->wrap_pending = false;
    if (vt->cy == vt->bot) {
        scroll_up(vt, vt->top, vt->bot, 1);
    } else if (vt->cy < vt->rows - 1) {
        vt->cy++;
    }
    mark_cursor_dirty(vt);
}

static bool is_zero_width_cp(uint32_t cp) {
    return cp == 0x00ADu ||
           (cp >= 0x0300u && cp <= 0x036Fu) ||
           (cp >= 0x1AB0u && cp <= 0x1AFFu) ||
           (cp >= 0x1DC0u && cp <= 0x1DFFu) ||
           (cp >= 0x200Bu && cp <= 0x200Fu) ||
           (cp >= 0x202Au && cp <= 0x202Eu) ||
           (cp >= 0x2060u && cp <= 0x206Fu) ||
           (cp >= 0x20D0u && cp <= 0x20FFu) ||
           (cp >= 0xFE00u && cp <= 0xFE0Fu) ||
           (cp >= 0xFE20u && cp <= 0xFE2Fu) ||
           cp == 0xFEFFu ||
           (cp >= 0x1F3FBu && cp <= 0x1F3FFu) ||
           (cp >= 0xE0000u && cp <= 0xE01EFu);
}

/* Matches POSIX wcwidth / Unicode East Asian Width + Emoji_Presentation=Yes
 * so line wrapping stays in lockstep with TUI apps (Ink, Bubbletea, Neovim). */
static bool is_wide_cp(uint32_t cp) {
    if (cp < 0x1100u) return false;
    if (cp >= 0x1F000u && cp <= 0x1FAFFu) return true; /* SMP emojis */
    if (cp >= 0x20000u && cp <= 0x3FFFDu) return true; /* CJK Ext B..G */
    if (cp >= 0x1100u  && cp <= 0x115Fu)  return true; /* Hangul Jamo */
    if (cp >= 0x2E80u  && cp <= 0xA4CFu)  return true; /* CJK Radicals..Yi */
    if (cp >= 0xAC00u  && cp <= 0xD7A3u)  return true; /* Hangul Syllables */
    if (cp >= 0xF900u  && cp <= 0xFAFFu)  return true; /* CJK Compat Ideographs */
    if (cp >= 0xFE10u  && cp <= 0xFE19u)  return true;
    if (cp >= 0xFE30u  && cp <= 0xFE6Bu)  return true;
    if (cp >= 0xFF01u  && cp <= 0xFF60u)  return true; /* Fullwidth Forms */
    if (cp >= 0xFFE0u  && cp <= 0xFFE6u)  return true;
    /* BMP Emoji_Presentation=Yes (default width 2 in Unicode / string-width) */
    switch (cp) {
        case 0x231Au: case 0x231Bu:
        case 0x23E9u: case 0x23EAu: case 0x23EBu: case 0x23ECu:
        case 0x23F0u: case 0x23F3u:
        case 0x25FDu: case 0x25FEu:
        case 0x2614u: case 0x2615u:
        case 0x267Fu: case 0x2693u: case 0x26A1u:
        case 0x26AAu: case 0x26ABu: case 0x26BDu: case 0x26BEu:
        case 0x26C4u: case 0x26C5u: case 0x26CEu: case 0x26D4u:
        case 0x26EAu: case 0x26F2u: case 0x26F3u: case 0x26F5u:
        case 0x26FAu: case 0x26FDu:
        case 0x2705u: case 0x270Au: case 0x270Bu: case 0x2728u:
        case 0x274Cu: case 0x274Eu:
        case 0x2753u: case 0x2754u: case 0x2755u: case 0x2757u:
        case 0x2795u: case 0x2796u: case 0x2797u: case 0x27B0u: case 0x27BFu:
        case 0x2B1Bu: case 0x2B1Cu: case 0x2B50u: case 0x2B55u:
            return true;
        default:
            return (cp >= 0x2648u && cp <= 0x2653u);
    }
}

static void put_codepoint(vt_t *vt, uint32_t cp) {
    if (cp == 0x200Du) {
        vt->zwj_pending = true;
        return;
    }
    if (cp == 0xFE0Fu) {
        /* Emoji presentation selector: widen previous cell if atlas has a wide color glyph */
        int px = vt->wrap_pending ? (vt->cols - 1) : (vt->cx - 1);
        if (px >= 0 && px + 1 < vt->cols && vt->atlas) {
            vt_cell_t *r = row_ptr(vt, vt->cy);
            if (!(r[px].attr & (ATTR_WIDE | ATTR_CONT)) && atlas_is_wide(vt->atlas, r[px].cp)) {
                if ((r[px + 1].attr & ATTR_WIDE) && px + 2 < vt->cols) {
                    r[px + 2] = blank_cell(vt->fg, vt->bg, (uint16_t)(vt->attr & (ATTR_DEFAULT_FG | ATTR_DEFAULT_BG)));
                }
                r[px].attr |= ATTR_WIDE;
                r[px + 1] = r[px];
                r[px + 1].attr = (uint16_t)((r[px].attr & ~ATTR_WIDE) | ATTR_CONT);
                if (!vt->wrap_pending) {
                    vt->cx = px + 2;
                    if (vt->cx >= vt->cols) {
                        vt->cx = vt->cols - 1;
                        vt->wrap_pending = true;
                    }
                }
                mark_row_dirty(vt, vt->cy);
            }
        }
        return;
    }
    if (is_zero_width_cp(cp)) return;

    if (vt->zwj_pending) {
        vt->zwj_pending = false;
        return;
    }

    vt->last_cp = cp;
    bool wide = is_wide_cp(cp);

    if (vt->wrap_pending) {
        if (vt->autowrap) {
            vt->cx = 0;
            newline(vt, true);
        } else {
            vt->wrap_pending = false;
        }
    }
    if (wide && vt->cx == vt->cols - 1 && vt->autowrap) {
        vt_cell_t *r = row_ptr(vt, vt->cy);
        r[vt->cx] = blank_cell(vt->fg, vt->bg, (uint16_t)(vt->attr & (ATTR_DEFAULT_FG | ATTR_DEFAULT_BG)));
        vt->cx = 0;
        newline(vt, true);
    }

    vt_cell_t *r = row_ptr(vt, vt->cy);
    if ((r[vt->cx].attr & ATTR_CONT) && vt->cx > 0) {
        r[vt->cx - 1] = blank_cell(vt->fg, vt->bg, (uint16_t)(vt->attr & (ATTR_DEFAULT_FG | ATTR_DEFAULT_BG)));
    }
    if ((r[vt->cx].attr & ATTR_WIDE) && vt->cx + 1 < vt->cols) {
        r[vt->cx + 1] = blank_cell(vt->fg, vt->bg, (uint16_t)(vt->attr & (ATTR_DEFAULT_FG | ATTR_DEFAULT_BG)));
    }

    r[vt->cx].cp          = cp;
    r[vt->cx].fg          = vt->fg;
    r[vt->cx].bg          = vt->bg;
    r[vt->cx].attr        = (uint16_t)(vt->attr | (wide ? ATTR_WIDE : 0));
    r[vt->cx].fg_ansi_idx = vt->fg_ansi_idx;
    r[vt->cx].born_ms     = (cp > ' ') ? vt->cur_now_ms : 0;
    if (cp > ' ' && vt->cur_now_ms > 0) {
        vt->last_write_ms = vt->cur_now_ms;
    }

    if (wide && vt->cx + 1 < vt->cols) {
        if ((r[vt->cx + 1].attr & ATTR_WIDE) && vt->cx + 2 < vt->cols) {
            r[vt->cx + 2] = blank_cell(vt->fg, vt->bg, (uint16_t)(vt->attr & (ATTR_DEFAULT_FG | ATTR_DEFAULT_BG)));
        }
        r[vt->cx + 1].cp          = cp;
        r[vt->cx + 1].fg          = vt->fg;
        r[vt->cx + 1].bg          = vt->bg;
        r[vt->cx + 1].born_ms     = r[vt->cx].born_ms;
        r[vt->cx + 1].attr        = (uint16_t)(vt->attr | ATTR_CONT);
        r[vt->cx + 1].fg_ansi_idx = vt->fg_ansi_idx;
        vt->cx += 2;
    } else {
        vt->cx += 1;
    }

    if (vt->cx >= vt->cols) {
        vt->cx = vt->cols - 1;
        if (vt->autowrap) vt->wrap_pending = true;
    }
    mark_row_dirty(vt, vt->cy);
}

static void feed_byte(vt_t *vt, uint8_t b) {
    if (vt->state == ST_OSC) {
        if (b == 0x07) { handle_osc(vt); vt->state = ST_GROUND; }
        else if (b == 0x1B) vt->state = ST_OSC_ESC;
        else if (b == 0x18 || b == 0x1A) vt->state = ST_GROUND;
        else if (vt->osc_len + 1 < sizeof(vt->osc_buf)) vt->osc_buf[vt->osc_len++] = (char)b;
        return;
    }
    if (vt->state == ST_OSC_ESC) {
        if (b == '\\') { handle_osc(vt); vt->state = ST_GROUND; }
        else if (b != 0x1B) vt->state = ST_OSC;
        return;
    }
    if (vt->state == ST_DCS) {
        if (b == 0x1B) vt->state = ST_DCS_ESC;
        else if (b == 0x18 || b == 0x1A) vt->state = ST_GROUND;
        return;
    }
    if (vt->state == ST_DCS_ESC) {
        if (b == '\\') vt->state = ST_GROUND;
        else if (b != 0x1B) vt->state = ST_DCS;
        return;
    }
    if (vt->state == ST_CHARSET) {
        vt->state = ST_GROUND;
        return;
    }
    if (vt->state == ST_ESC) {
        if (b == '[') {
            vt->state = ST_CSI;
            vt->csi_prefix = 0;
            vt->csi_interm = 0;
            vt->csi_nparam = 0;
            vt->csi_cur = 0;
            vt->csi_has_val = false;
            vt->csi_cur_sub = false;
        } else if (b == ']') {
            vt->state = ST_OSC;
            vt->osc_len = 0;
        } else if (b == 'P' || b == '_' || b == '^' || b == 'X') {
            vt->state = ST_DCS;
        } else if (b == '(' || b == ')' || b == '*' || b == '+') {
            vt->state = ST_CHARSET;
        } else if (b == '7') {
            save_cursor(vt);
            vt->state = ST_GROUND;
        } else if (b == '8') {
            restore_cursor(vt);
            vt->state = ST_GROUND;
        } else if (b == 'D') {
            newline(vt, false);
            vt->state = ST_GROUND;
        } else if (b == 'E') {
            vt->cx = 0;
            newline(vt, false);
            vt->state = ST_GROUND;
        } else if (b == 'M') {
            if (vt->cy == vt->top) scroll_down(vt, vt->top, vt->bot, 1);
            else if (vt->cy > 0) vt->cy--;
            vt->wrap_pending = false;
            mark_cursor_dirty(vt);
            vt->state = ST_GROUND;
        } else if (b == 'c') {
            vt_reset(vt);
            vt->state = ST_GROUND;
        } else {
            vt->state = ST_GROUND;
        }
        return;
    }
    if (vt->state == ST_CSI) {
        if ((b == '?' || b == '>' || b == '=' || b == '<') && vt->csi_nparam == 0 && !vt->csi_has_val) {
            vt->csi_prefix = (char)b;
        } else if (b >= 0x20 && b <= 0x2F) {
            vt->csi_interm = (char)b;
        } else if (b >= '0' && b <= '9') {
            vt->csi_cur = vt->csi_cur * 10 + (b - '0');
            vt->csi_has_val = true;
        } else if (b == ';' || b == ':') {
            if (vt->csi_nparam < VT_CSI_MAX_PAR) {
                vt->csi_sub[vt->csi_nparam] = vt->csi_cur_sub ? 1 : 0;
                vt->csi_params[vt->csi_nparam++] = vt->csi_has_val ? vt->csi_cur : 0;
            }
            vt->csi_cur = 0;
            vt->csi_has_val = false;
            vt->csi_cur_sub = (b == ':');
        } else if (b >= 0x40 && b <= 0x7E) {
            handle_csi(vt, b);
            vt->state = ST_GROUND;
        } else if (b == 0x1B) {
            vt->state = ST_ESC;
        } else if (b == 0x18 || b == 0x1A) {
            vt->state = ST_GROUND;
        }
        return;
    }

    if (b == 0x07) { if (vt->on_bell) vt->on_bell(vt->cb_ud); return; }
    if (b == 0x1B) { vt->state = ST_ESC; vt->utf8_rem = 0; return; }
    if (b == '\r') { vt->cx = 0; vt->wrap_pending = false; mark_cursor_dirty(vt); return; }
    if (b == '\n' || b == '\v' || b == '\f') { newline(vt, false); return; }
    if (b == '\b') {
        vt->wrap_pending = false;
        if (vt->cx > 0) vt->cx--;
        mark_cursor_dirty(vt);
        return;
    }
    if (b == '\t') {
        int next = (vt->cx + 8) & ~7;
        if (next >= vt->cols) next = vt->cols - 1;
        vt->cx = next;
        vt->wrap_pending = false;
        mark_cursor_dirty(vt);
        return;
    }
    if (b < 0x20) return;

    if (vt->utf8_rem > 0) {
        if ((b & 0xC0) == 0x80) {
            vt->utf8_cp = (vt->utf8_cp << 6) | (b & 0x3Fu);
            vt->utf8_rem--;
            if (vt->utf8_rem == 0) put_codepoint(vt, vt->utf8_cp);
            return;
        }
        vt->utf8_rem = 0;
    }

    if (b < 0x80) put_codepoint(vt, b);
    else if ((b & 0xE0) == 0xC0) { vt->utf8_cp = b & 0x1Fu; vt->utf8_rem = 1; }
    else if ((b & 0xF0) == 0xE0) { vt->utf8_cp = b & 0x0Fu; vt->utf8_rem = 2; }
    else if ((b & 0xF8) == 0xF0) { vt->utf8_cp = b & 0x07u; vt->utf8_rem = 3; }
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
    mark_all_dirty(vt);
}

void vt_scroll_reset(vt_t *vt) {
    if (vt && vt->view_offset != 0) {
        vt->view_offset = 0;
        mark_all_dirty(vt);
    }
}

bool vt_is_dirty(const vt_t *vt)          { return vt ? vt->dirty : false; }
bool vt_dirty_rows(const vt_t *vt, int *out_y0, int *out_y1) {
    if (!vt || vt->dirty_y0 > vt->dirty_y1) return false;
    int y0 = vt->dirty_y0 < 0 ? 0 : vt->dirty_y0;
    int y1 = vt->dirty_y1 >= vt->rows ? (vt->rows - 1) : vt->dirty_y1;
    if (y0 > y1) return false;
    if (out_y0) *out_y0 = y0;
    if (out_y1) *out_y1 = y1;
    return true;
}
void vt_clear_dirty(vt_t *vt) {
    if (vt) {
        vt->dirty    = false;
        vt->dirty_y0 = vt->rows;
        vt->dirty_y1 = -1;
    }
}
bool vt_is_sync_updating(const vt_t *vt, uint64_t now_ms) {
    if (!vt || !vt->sync_update) return false;
    if (vt->sync_start_ms > 0 && now_ms >= vt->sync_start_ms &&
        (now_ms - vt->sync_start_ms) >= VT_SYNC_TIMEOUT) {
        return false;
    }
    return true;
}
bool vt_is_alt_screen(const vt_t *vt)     { return vt ? vt->alt_active : false; }
bool vt_app_cursor_mode(const vt_t *vt)   { return vt ? vt->app_cursor : false; }
bool vt_bracketed_paste(const vt_t *vt)   { return vt ? vt->bracketed_paste : false; }
int  vt_kitty_kbd_flags(const vt_t *vt) {
    if (!vt) return 0;
    const uint8_t *stk = vt->alt_active ? vt->alt_kbd_stack : vt->kbd_stack;
    int sp = vt->alt_active ? vt->alt_kbd_sp : vt->kbd_sp;
    return (sp > 0) ? (int)stk[sp - 1] : 0;
}
int  vt_modify_other_keys(const vt_t *vt) { return vt ? vt->modify_other_keys : 0; }
int  vt_mouse_mode(const vt_t *vt)        { return vt ? vt->mouse_mode : 0; }
bool vt_mouse_sgr(const vt_t *vt)         { return vt ? vt->mouse_sgr : false; }
int  vt_cursor_style(const vt_t *vt)      { return vt ? vt->cursor_style : CFG_CURSOR_STYLE; }
bool vt_cursor_blink(const vt_t *vt)      { return vt ? vt->cursor_blink : true; }
bool vt_has_blink(const vt_t *vt)         { return vt ? vt->has_blink_cells : false; }
int  vt_view_offset(const vt_t *vt)       { return vt ? vt->view_offset : 0; }
int  vt_scrollback_count(const vt_t *vt)  { return vt ? vt->sb_count : 0; }
bool vt_cursor_visible(const vt_t *vt)    { return vt ? vt->cursor_show : false; }
int  vt_cols(const vt_t *vt)              { return vt ? vt->cols : 0; }
int  vt_rows(const vt_t *vt)              { return vt ? vt->rows : 0; }

void vt_cursor_pos(const vt_t *vt, int *cx, int *cy) {
    if (cx) *cx = vt ? vt->cx : 0;
    if (cy) *cy = vt ? vt->cy : 0;
}

bool vt_has_active_anim(const vt_t *vt, uint64_t now_ms) {
    if (!vt || vt->last_write_ms == 0 || now_ms < vt->last_write_ms) return false;
    return (now_ms - vt->last_write_ms) < (CFG_CELL_FX_MS + 30u);
}

/* ============================================================================
 * Selection, Token/URL Detection, Search & Scrollback Export
 * ============================================================================ */

static bool is_delim(uint32_t cp) {
    if (cp <= 0x20) return true;
    if (cp < 0x80 && strchr(CFG_WORD_DELIMITERS, (int)cp) != NULL) return true;
    return false;
}

static void expand_word(const vt_t *vt, int abs_y, int col, int *out_x0, int *out_x1) {
    int rcols = 0;
    const vt_cell_t *row = get_abs_row(vt, abs_y, &rcols, NULL);
    if (col < 0) col = 0;
    if (col >= rcols) col = rcols - 1;
    bool d = is_delim(row[col].cp);
    int x0 = col, x1 = col;
    while (x0 > 0 && is_delim(row[x0 - 1].cp) == d) x0--;
    while (x1 + 1 < rcols && is_delim(row[x1 + 1].cp) == d) x1++;
    *out_x0 = x0;
    *out_x1 = x1;
}

static void expand_logical_line(const vt_t *vt, int abs_y, int *out_y0, int *out_y1) {
    int total = vt->alt_active ? vt->rows : (vt->sb_count + vt->rows);
    int y0 = abs_y, y1 = abs_y;
    while (y0 > 0) {
        uint8_t prev_wrap = 0;
        (void)get_abs_row(vt, y0 - 1, NULL, &prev_wrap);
        if (!prev_wrap) break;
        y0--;
    }
    while (y1 + 1 < total) {
        uint8_t cur_wrap = 0;
        (void)get_abs_row(vt, y1, NULL, &cur_wrap);
        if (!cur_wrap) break;
        y1++;
    }
    *out_y0 = y0;
    *out_y1 = y1;
}

static inline int abs_to_screen_y(const vt_t *vt, int abs_y) {
    int top_abs = vt->alt_active ? 0 : (vt->sb_count - vt->view_offset);
    return abs_y - top_abs;
}

static void mark_abs_range_dirty(vt_t *vt, int ay0, int ay1) {
    if (ay0 > ay1) { int t = ay0; ay0 = ay1; ay1 = t; }
    int sy0 = abs_to_screen_y(vt, ay0);
    int sy1 = abs_to_screen_y(vt, ay1);
    if (sy1 < 0 || sy0 >= vt->rows) {
        vt->dirty = true;
        return;
    }
    if (sy0 < 0) sy0 = 0;
    if (sy1 >= vt->rows) sy1 = vt->rows - 1;
    vt->dirty = true;
    if (sy0 < vt->dirty_y0) vt->dirty_y0 = sy0;
    if (sy1 > vt->dirty_y1) vt->dirty_y1 = sy1;
}

void vt_sel_start(vt_t *vt, int col, int screen_y, vt_sel_mode_t mode) {
    if (!vt) return;
    if (col < 0) col = 0;
    if (col >= vt->cols) col = vt->cols - 1;
    int ay = screen_to_abs_y(vt, screen_y);

    if (vt->sel_active) {
        mark_abs_range_dirty(vt, vt->sel_ay, vt->sel_by);
    }

    vt->sel_mode        = mode;
    vt->sel_active      = true;
    vt->sel_stats_valid = false;
    if (mode == SEL_WORD) {
        int x0 = col, x1 = col;
        expand_word(vt, ay, col, &x0, &x1);
        vt->sel_ax       = x0; vt->sel_ay = ay;
        vt->sel_bx       = x1; vt->sel_by = ay;
        vt->sel_word_ax0 = x0; vt->sel_word_ax1 = x1;
    } else if (mode == SEL_LINE) {
        int y0 = ay, y1 = ay;
        expand_logical_line(vt, ay, &y0, &y1);
        vt->sel_ax = 0;            vt->sel_ay = y0;
        vt->sel_bx = vt->cols - 1; vt->sel_by = y1;
    } else {
        vt->sel_ax = col; vt->sel_ay = ay;
        vt->sel_bx = col; vt->sel_by = ay;
    }
    mark_abs_range_dirty(vt, vt->sel_ay, vt->sel_by);
}

void vt_sel_update(vt_t *vt, int col, int screen_y) {
    if (!vt || !vt->sel_active) return;
    if (col < 0) col = 0;
    if (col >= vt->cols) col = vt->cols - 1;
    int ay = screen_to_abs_y(vt, screen_y);

    int new_ax = vt->sel_ax;
    int new_bx = col;
    int new_by = ay;

    if (vt->sel_mode == SEL_WORD) {
        int wx0 = col, wx1 = col;
        expand_word(vt, ay, col, &wx0, &wx1);
        if (ay < vt->sel_ay || (ay == vt->sel_ay && wx0 < vt->sel_word_ax0)) {
            new_ax = vt->sel_word_ax1;
            new_bx = wx0;
        } else {
            new_ax = vt->sel_word_ax0;
            new_bx = wx1;
        }
    } else if (vt->sel_mode == SEL_LINE) {
        int y0 = ay, y1 = ay;
        expand_logical_line(vt, ay, &y0, &y1);
        if (ay < vt->sel_ay) {
            new_ax = vt->cols - 1;
            new_bx = 0;
            new_by = y0;
        } else {
            new_ax = 0;
            new_bx = vt->cols - 1;
            new_by = y1;
        }
    }

    if (new_ax == vt->sel_ax && new_bx == vt->sel_bx && new_by == vt->sel_by) return;

    int old_y0 = vt->sel_ay < vt->sel_by ? vt->sel_ay : vt->sel_by;
    int old_y1 = vt->sel_ay > vt->sel_by ? vt->sel_ay : vt->sel_by;

    vt->sel_ax          = new_ax;
    vt->sel_bx          = new_bx;
    vt->sel_by          = new_by;
    vt->sel_stats_valid = false;

    int new_y0 = vt->sel_ay < vt->sel_by ? vt->sel_ay : vt->sel_by;
    int new_y1 = vt->sel_ay > vt->sel_by ? vt->sel_ay : vt->sel_by;
    mark_abs_range_dirty(vt, old_y0 < new_y0 ? old_y0 : new_y0,
                             old_y1 > new_y1 ? old_y1 : new_y1);
}

void vt_sel_set_mode(vt_t *vt, vt_sel_mode_t mode) {
    if (!vt || !vt->sel_active || vt->sel_mode == mode) return;
    vt->sel_mode        = mode;
    vt->sel_stats_valid = false;
    mark_abs_range_dirty(vt, vt->sel_ay, vt->sel_by);
}

void vt_sel_clear(vt_t *vt) {
    if (vt && vt->sel_active) {
        int ay0 = vt->sel_ay, ay1 = vt->sel_by;
        vt->sel_active      = false;
        vt->sel_stats_valid = false;
        mark_abs_range_dirty(vt, ay0, ay1);
    }
}

void vt_sel_select_all(vt_t *vt) {
    if (!vt) return;
    int total = vt->alt_active ? vt->rows : (vt->sb_count + vt->rows);
    vt->sel_mode        = SEL_LINE;
    vt->sel_active      = true;
    vt->sel_stats_valid = false;
    vt->sel_ax = 0;            vt->sel_ay = 0;
    vt->sel_bx = vt->cols - 1; vt->sel_by = total - 1;
    mark_all_dirty(vt);
}

bool vt_sel_active(const vt_t *vt) {
    return vt ? vt->sel_active : false;
}

static void sel_bounds(const vt_t *vt, int *x0, int *y0, int *x1, int *y1) {
    if (vt->sel_mode == SEL_RECT) {
        *x0 = vt->sel_ax < vt->sel_bx ? vt->sel_ax : vt->sel_bx;
        *x1 = vt->sel_ax > vt->sel_bx ? vt->sel_ax : vt->sel_bx;
        *y0 = vt->sel_ay < vt->sel_by ? vt->sel_ay : vt->sel_by;
        *y1 = vt->sel_ay > vt->sel_by ? vt->sel_ay : vt->sel_by;
    } else if (vt->sel_ay < vt->sel_by || (vt->sel_ay == vt->sel_by && vt->sel_ax <= vt->sel_bx)) {
        *x0 = vt->sel_ax; *y0 = vt->sel_ay;
        *x1 = vt->sel_bx; *y1 = vt->sel_by;
    } else {
        *x0 = vt->sel_bx; *y0 = vt->sel_by;
        *x1 = vt->sel_ax; *y1 = vt->sel_ay;
    }
}

static int sel_count_chars(const vt_t *vt, int x0, int y0, int x1, int y1) {
    int count = 0;
    for (int y = y0; y <= y1; y++) {
        int rcols = 0;
        uint8_t wrapped = 0;
        const vt_cell_t *row = get_abs_row(vt, y, &rcols, &wrapped);

        int c0 = (vt->sel_mode == SEL_RECT || y == y0) ? x0 : 0;
        int c1 = (vt->sel_mode == SEL_RECT || y == y1) ? x1 : (rcols - 1);
        if (c0 < 0) c0 = 0;
        if (c1 >= rcols) c1 = rcols - 1;

        bool keep_tail = (wrapped != 0) && (y < y1) && (vt->sel_mode != SEL_RECT);
        int last = c1;
        if (!keep_tail) {
            while (last >= c0 && (row[last].cp <= ' ' && !(row[last].attr & ATTR_CONT))) last--;
        }

        for (int c = c0; c <= last; c++) {
            if (row[c].attr & ATTR_CONT) continue;
            count++;
        }
        if (y < y1 && !keep_tail) {
            count++; /* newline */
        }
    }
    return count;
}

bool vt_sel_info(vt_t *vt, bool dragging, vt_sel_info_t *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!vt || !vt->sel_active || !out) return false;

    int x0, y0, x1, y1;
    sel_bounds(vt, &x0, &y0, &x1, &y1);
    if (!vt->sel_stats_valid) {
        vt->sel_chars       = sel_count_chars(vt, x0, y0, x1, y1);
        vt->sel_stats_valid = true;
    }

    out->active    = true;
    out->dragging  = dragging;
    out->mode      = vt->sel_mode;
    out->x0        = x0;
    out->x1        = x1;
    out->sy0       = abs_to_screen_y(vt, y0);
    out->sy1       = abs_to_screen_y(vt, y1);
    out->lines     = y1 - y0 + 1;
    out->chars     = vt->sel_chars;
    out->cols_span = (vt->sel_mode == SEL_RECT) ? (x1 - x0 + 1) : 0;
    out->term_cols = vt->cols;
    out->term_rows = vt->rows;
    return true;
}

static size_t encode_utf8_cp(uint32_t cp, char *out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    if (cp <= 0x10FFFF) {
        out[0] = (char)(0xF0u | (cp >> 18));
        out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[3] = (char)(0x80u | (cp & 0x3Fu));
        return 4;
    }
    return 0;
}

char *vt_sel_extract_utf8(const vt_t *vt, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!vt || !vt->sel_active) return NULL;

    int x0, y0, x1, y1;
    sel_bounds(vt, &x0, &y0, &x1, &y1);

    size_t cap = (size_t)(y1 - y0 + 1) * (size_t)(vt->cols * 4 + 2) + 16;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    size_t len = 0;

    for (int y = y0; y <= y1; y++) {
        int rcols = 0;
        uint8_t wrapped = 0;
        const vt_cell_t *row = get_abs_row(vt, y, &rcols, &wrapped);

        int c0 = (vt->sel_mode == SEL_RECT || y == y0) ? x0 : 0;
        int c1 = (vt->sel_mode == SEL_RECT || y == y1) ? x1 : (rcols - 1);
        if (c0 < 0) c0 = 0;
        if (c1 >= rcols) c1 = rcols - 1;

        /* Trim trailing spaces unless line soft-wrapped onto next selected line */
        bool keep_tail = (wrapped != 0) && (y < y1) && (vt->sel_mode != SEL_RECT);
        int last = c1;
        if (!keep_tail) {
            while (last >= c0 && (row[last].cp <= ' ' && !(row[last].attr & ATTR_CONT))) last--;
        }

        for (int c = c0; c <= last; c++) {
            if (row[c].attr & ATTR_CONT) continue;
            uint32_t cp = row[c].cp ? row[c].cp : ' ';
            if (len + 8 >= cap) {
                cap *= 2;
                char *nb = realloc(buf, cap);
                if (!nb) { free(buf); return NULL; }
                buf = nb;
            }
            len += encode_utf8_cp(cp, buf + len);
        }

        if (y < y1 && !keep_tail) {
            buf[len++] = '\n';
        }
    }
    buf[len] = '\0';
    if (out_len) *out_len = len;
    return buf;
}

bool vt_extract_token_at(const vt_t *vt, int col, int screen_y,
                         char *out_buf, size_t out_sz, bool *out_is_url) {
    if (out_is_url) *out_is_url = false;
    if (out_buf && out_sz > 0) out_buf[0] = '\0';
    if (!vt || !out_buf || out_sz < 4) return false;

    int ay = screen_to_abs_y(vt, screen_y);
    int rcols = 0;
    const vt_cell_t *row = get_abs_row(vt, ay, &rcols, NULL);
    if (col < 0 || col >= rcols) return false;
    if (row[col].cp <= ' ') return false;

    int x0 = col, x1 = col;
    /* Expand across non-whitespace first to catch full URLs & paths */
    while (x0 > 0 && row[x0 - 1].cp > ' ' && row[x0 - 1].cp != '"' && row[x0 - 1].cp != '\'' &&
           row[x0 - 1].cp != '<' && row[x0 - 1].cp != '>' && row[x0 - 1].cp != '(' && row[x0 - 1].cp != ')') {
        x0--;
    }
    while (x1 + 1 < rcols && row[x1 + 1].cp > ' ' && row[x1 + 1].cp != '"' && row[x1 + 1].cp != '\'' &&
           row[x1 + 1].cp != '<' && row[x1 + 1].cp != '>' && row[x1 + 1].cp != '(' && row[x1 + 1].cp != ')') {
        x1++;
    }
    /* Strip trailing punctuation like .,;: from URLs/words */
    while (x1 > x0 && (row[x1].cp == '.' || row[x1].cp == ',' || row[x1].cp == ';' || row[x1].cp == ':')) {
        x1--;
    }

    size_t len = 0;
    for (int c = x0; c <= x1 && len + 5 < out_sz; c++) {
        if (row[c].attr & ATTR_CONT) continue;
        len += encode_utf8_cp(row[c].cp, out_buf + len);
    }
    out_buf[len] = '\0';
    if (len == 0) return false;

    bool url = (strncmp(out_buf, "http://", 7) == 0 ||
                strncmp(out_buf, "https://", 8) == 0 ||
                strncmp(out_buf, "file://", 7) == 0);
    if (out_is_url) *out_is_url = url;
    return true;
}

static uint32_t fold_ascii(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z') return cp + ('a' - 'A');
    return cp;
}

void vt_search_set(vt_t *vt, const char *query) {
    if (!vt) return;
    vt->match_count = 0;
    vt->match_cur   = 0;
    if (!query || !query[0]) {
        vt->search_query[0] = '\0';
        mark_all_dirty(vt);
        return;
    }
    snprintf(vt->search_query, sizeof(vt->search_query), "%s", query);
    size_t qlen = strlen(vt->search_query);
    int total = vt->alt_active ? vt->rows : (vt->sb_count + vt->rows);

    for (int y = 0; y < total && vt->match_count < VT_MAX_MATCHES; y++) {
        int rcols = 0;
        const vt_cell_t *row = get_abs_row(vt, y, &rcols, NULL);
        for (int x = 0; x + (int)qlen <= rcols && vt->match_count < VT_MAX_MATCHES; x++) {
            bool ok = true;
            for (size_t k = 0; k < qlen; k++) {
                if (fold_ascii(row[x + (int)k].cp) != fold_ascii((uint8_t)vt->search_query[k])) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                vt->matches[vt->match_count].abs_y     = y;
                vt->matches[vt->match_count].col_start = x;
                vt->matches[vt->match_count].col_end   = x + (int)qlen;
                vt->match_count++;
                x += (int)qlen - 1;
            }
        }
    }

    /* Jump to newest match (closest to bottom) */
    if (vt->match_count > 0) {
        vt->match_cur = vt->match_count - 1;
        vt_search_step(vt, 0);
    }
    mark_all_dirty(vt);
}

void vt_search_clear(vt_t *vt) {
    if (!vt) return;
    vt->search_query[0] = '\0';
    vt->match_count = 0;
    vt->match_cur   = 0;
    mark_all_dirty(vt);
}

bool vt_search_step(vt_t *vt, int delta) {
    if (!vt || vt->match_count <= 0) return false;
    vt->match_cur = (vt->match_cur + delta + vt->match_count) % vt->match_count;
    if (!vt->alt_active) {
        int target_y = vt->matches[vt->match_cur].abs_y;
        int want_top = target_y - vt->rows / 2;
        int voff = vt->sb_count - want_top;
        if (voff < 0) voff = 0;
        if (voff > vt->sb_count) voff = vt->sb_count;
        vt->view_offset = voff;
    }
    mark_all_dirty(vt);
    return true;
}

void vt_search_stats(const vt_t *vt, int *out_cur_idx, int *out_total) {
    if (out_cur_idx) *out_cur_idx = (vt && vt->match_count > 0) ? (vt->match_cur + 1) : 0;
    if (out_total)   *out_total   = vt ? vt->match_count : 0;
}

bool vt_dump_scrollback(const vt_t *vt, const char *path) {
    if (!vt || !path) return false;
    FILE *f = fopen(path, "wb");
    if (!f) return false;

    int total = vt->alt_active ? vt->rows : (vt->sb_count + vt->rows);
    char utf[8];
    for (int y = 0; y < total; y++) {
        int rcols = 0;
        uint8_t wrapped = 0;
        const vt_cell_t *row = get_abs_row(vt, y, &rcols, &wrapped);
        int last = rcols - 1;
        if (!wrapped) {
            while (last >= 0 && row[last].cp <= ' ' && !(row[last].attr & ATTR_CONT)) last--;
        }
        for (int c = 0; c <= last; c++) {
            if (row[c].attr & ATTR_CONT) continue;
            size_t n = encode_utf8_cp(row[c].cp ? row[c].cp : ' ', utf);
            if (n > 0) fwrite(utf, 1, n, f);
        }
        if (!wrapped) fputc('\n', f);
    }
    fclose(f);
    return true;
}

/* ============================================================================
 * GPU Packing (RGBA32UI staging buffer)
 * ============================================================================ */

static uint32_t dim_rgb(uint32_t c) {
    uint32_t r = ((c >> 16) & 0xFFu) * 2 / 3;
    uint32_t g = ((c >>  8) & 0xFFu) * 2 / 3;
    uint32_t b = ( c        & 0xFFu) * 2 / 3;
    return (r << 16) | (g << 8) | b;
}

static int cell_search_hit(const vt_t *vt, int col, int abs_y) {
    if (vt->match_count <= 0) return 0;
    /* Binary search first match with abs_y >= target */
    int lo = 0, hi = vt->match_count - 1, idx = vt->match_count;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        if (vt->matches[mid].abs_y >= abs_y) { idx = mid; hi = mid - 1; }
        else lo = mid + 1;
    }
    for (int i = idx; i < vt->match_count && vt->matches[i].abs_y == abs_y; i++) {
        if (col >= vt->matches[i].col_start && col < vt->matches[i].col_end) {
            return (i == vt->match_cur) ? 2 : 1;
        }
    }
    return 0;
}

static inline bool cell_in_sel(const vt_t *vt, int col, int abs_y,
                               int sx0, int sy0, int sx1, int sy1) {
    if (vt->sel_mode == SEL_RECT) return col >= sx0 && col <= sx1;
    if (sy0 == sy1) return col >= sx0 && col <= sx1;
    if (abs_y == sy0) return col >= sx0;
    if (abs_y == sy1) return col <= sx1;
    return true;
}

void vt_pack_gpu_cells_rows(const vt_t *vt, const catlas_t *atlas, uint32_t *out,
                            int y0, int y1, uint64_t now_ms, fx_mode_t fx_mode) {
    int cols = vt->cols, rows = vt->rows;
    if (y0 < 0) y0 = 0;
    if (y1 >= rows) y1 = rows - 1;
    if (y0 > y1) return;

    bool has_sel = vt->sel_active;
    int sx0 = 0, sy0 = 0, sx1 = 0, sy1 = 0;
    if (has_sel) sel_bounds(vt, &sx0, &sy0, &sx1, &sy1);
    bool has_matches = (vt->match_count > 0);
    bool want_fx     = (fx_mode != FX_OFF);
    uint8_t *row_blink = ((vt_t *)vt)->row_has_blink;

    vt_cell_t blank = blank_cell(CFG_COL_FG, CFG_COL_BG, ATTR_DEFAULT_FG | ATTR_DEFAULT_BG);

    for (int y = y0; y <= y1; y++) {
        int abs_y = screen_to_abs_y(vt, y);
        int rcols = 0;
        const vt_cell_t *row = get_abs_row(vt, abs_y, &rcols, NULL);
        uint32_t *dst = out + (size_t)y * (size_t)cols * 4u;
        bool row_sel = has_sel && (abs_y >= sy0 && abs_y <= sy1);
        uint8_t rblink = 0;

        for (int x = 0; x < cols; x++) {
            const vt_cell_t *c = (x < rcols) ? &row[x] : &blank;

            /* Fast path: default blank space with no selection, search, or FX */
            if (!row_sel && !has_matches && c->cp <= ' ' &&
                c->attr == (ATTR_DEFAULT_FG | ATTR_DEFAULT_BG) &&
                (!want_fx || c->born_ms == 0)) {
                dst[0] = GPU_GID_EMPTY;
                dst[1] = 0xFF000000u | CFG_COL_FG;
                dst[2] = CFG_COL_BG;
                dst[3] = 0u;
                dst += 4;
                continue;
            }

            bool is_sel = row_sel && cell_in_sel(vt, x, abs_y, sx0, sy0, sx1, sy1);
            int  s_hit  = has_matches ? cell_search_hit(vt, x, abs_y) : 0;

            uint32_t fg = c->fg & 0xFFFFFFu;
            uint32_t bg = c->bg & 0xFFFFFFu;
            bool is_block_art = (c->cp >= 0x2580u && c->cp <= 0x259Fu);
            uint32_t bg_a = (c->attr & ATTR_DEFAULT_BG) ? 0x00u
                          : (is_block_art ? 0xFF000000u : 0xEB000000u);

            /* Classic Bold-is-bright boost for crisp visual pop */
            if (CFG_BOLD_IS_BRIGHT && (c->attr & ATTR_BOLD)) {
                if (c->fg_ansi_idx >= 0 && c->fg_ansi_idx < 8) {
                    fg = CFG_ANSI16[c->fg_ansi_idx + 8];
                } else if (c->attr & ATTR_DEFAULT_FG) {
                    fg = CFG_COL_FG_BOLD;
                }
            }

            if (c->attr & ATTR_DIM) fg = dim_rgb(fg);
            if (c->attr & ATTR_REVERSE) {
                uint32_t tmp = fg; fg = bg; bg = tmp;
                bg_a = 0xFF000000u;
            }
            if (s_hit == 1) {
                bg = CFG_COL_SEARCH_BG;
                bg_a = 0xEE000000u;
            } else if (s_hit == 2) {
                bg = CFG_COL_SEARCH_CUR_BG;
                fg = CFG_COL_SEARCH_CUR_FG;
                bg_a = 0xFF000000u;
            }
            if (is_sel) {
                bg = CFG_COL_SEL_BG;
                fg = CFG_COL_SEL_FG;
                bg_a = 0xF2000000u;
            }

            uint32_t flags = 0;
            if (c->attr & ATTR_UNDERLINE)    flags |= GPU_FLAG_UNDERLINE;
            if (c->attr & ATTR_DOUBLE_UNDER) flags |= GPU_FLAG_DOUBLE_UNDER;
            if (c->attr & ATTR_UNDERCURL)    flags |= GPU_FLAG_UNDERCURL;
            if (c->attr & ATTR_OVERLINE)     flags |= GPU_FLAG_OVERLINE;
            if (c->attr & ATTR_STRIKE)       flags |= GPU_FLAG_STRIKE;
            if (c->attr & ATTR_BLINK)        { flags |= GPU_FLAG_BLINK; rblink = 1; }
            if (c->attr & ATTR_HIDDEN)       flags |= GPU_FLAG_HIDDEN;
            if (is_sel)                      flags |= GPU_FLAG_SELECTED;

            uint16_t gid = GPU_GID_EMPTY;
            bool is_color = false, is_wide = false;
            bool want_bold   = (c->attr & ATTR_BOLD) != 0;
            bool want_italic = (c->attr & ATTR_ITALIC) != 0;
            if (c->attr & ATTR_CONT) {
                gid = atlas_lookup(atlas, c->cp, false, false, &is_color, &is_wide);
                gid = is_wide ? (uint16_t)(gid + 1u) : GPU_GID_EMPTY;
            } else if (c->cp > ' ') {
                gid = atlas_lookup(atlas, c->cp, want_bold, want_italic, &is_color, &is_wide);
            }
            if (is_color) flags |= GPU_FLAG_COLOR_GLYPH;

            uint32_t fx_k = 0;
            if (want_fx && !is_sel && s_hit == 0 &&
                c->born_ms > 0 && now_ms >= c->born_ms) {
                uint64_t age = now_ms - c->born_ms;
                if (age < CFG_CELL_FX_MS) {
                    fx_k = (uint32_t)(((CFG_CELL_FX_MS - age) * 65535u) / CFG_CELL_FX_MS);
                }
            }

            dst[0] = (uint32_t)gid | (flags << 16);
            dst[1] = 0xFF000000u | fg;
            dst[2] = bg_a | bg;
            dst[3] = fx_k;
            dst += 4;
        }
        if (row_blink) row_blink[y] = rblink;
    }

    bool any_blink = false;
    if (row_blink) {
        for (int y = 0; y < rows; y++) {
            if (row_blink[y]) { any_blink = true; break; }
        }
    }
    ((vt_t *)vt)->has_blink_cells = any_blink;
}

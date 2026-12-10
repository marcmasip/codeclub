#include "term.h"
#include "font8x16.h"
#include "emoji_atlas.h"

#include <stdio.h>
#include <string.h>

static inline void put_px(surface_t *s, int x, int y, uint32_t col) {
    if ((unsigned)x < (unsigned)s->w && (unsigned)y < (unsigned)s->h) {
        s->px[y * s->w + x] = col & 0x00FFFFFFu;
    }
}

static inline uint32_t alpha_blend(uint32_t dst, uint32_t src, uint8_t a) {
    if (a == 255) return src & 0x00FFFFFFu;
    if (a == 0)   return dst & 0x00FFFFFFu;
    uint32_t inv = 255u - a;
    uint32_t r = (((src >> 16) & 0xFFu) * a + ((dst >> 16) & 0xFFu) * inv) / 255u;
    uint32_t g = (((src >>  8) & 0xFFu) * a + ((dst >>  8) & 0xFFu) * inv) / 255u;
    uint32_t b = (( src        & 0xFFu) * a + ( dst        & 0xFFu) * inv) / 255u;
    return (r << 16) | (g << 8) | b;
}

uint32_t gfx_lerp_color(uint32_t c0, uint32_t c1, uint8_t t) {
    return alpha_blend(c0, c1, t);
}

void gfx_clear(surface_t *s, uint32_t col) {
    uint32_t c = col & 0x00FFFFFFu;
    size_t n = (size_t)s->w * (size_t)s->h;
    for (size_t i = 0; i < n; i++) s->px[i] = c;
}

void gfx_fill_rect(surface_t *s, int x, int y, int w, int h, uint32_t col) {
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w; if (x1 > s->w) x1 = s->w;
    int y1 = y + h; if (y1 > s->h) y1 = s->h;
    uint32_t c = col & 0x00FFFFFFu;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = s->px + yy * s->w;
        for (int xx = x0; xx < x1; xx++) row[xx] = c;
    }
}

void gfx_blend_rect(surface_t *s, int x, int y, int w, int h, uint32_t col, uint8_t alpha) {
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w; if (x1 > s->w) x1 = s->w;
    int y1 = y + h; if (y1 > s->h) y1 = s->h;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = s->px + yy * s->w;
        for (int xx = x0; xx < x1; xx++) row[xx] = alpha_blend(row[xx], col, alpha);
    }
}

void gfx_hline(surface_t *s, int x, int y, int len, uint32_t col) {
    gfx_fill_rect(s, x, y, len, 1, col);
}

void gfx_vline(surface_t *s, int x, int y, int len, uint32_t col) {
    gfx_fill_rect(s, x, y, 1, len, col);
}

/* Crisp retro game 9-slice beveled pixel-art frame */
static void draw_frame_border(surface_t *s, rect_t r, uint32_t accent) {
    int x = r.x, y = r.y, w = r.w, h = r.h;
    if (w < 12 || h < 12) return;

    /* Outer 1px dark outline (clipped corners for retro cartridge look) */
    gfx_hline(s, x + 2, y, w - 4, COL_FRAME_OUT);
    gfx_hline(s, x + 2, y + h - 1, w - 4, COL_FRAME_OUT);
    gfx_vline(s, x, y + 2, h - 4, COL_FRAME_OUT);
    gfx_vline(s, x + w - 1, y + 2, h - 4, COL_FRAME_OUT);
    put_px(s, x + 1, y + 1, COL_FRAME_OUT);
    put_px(s, x + w - 2, y + 1, COL_FRAME_OUT);
    put_px(s, x + 1, y + h - 2, COL_FRAME_OUT);
    put_px(s, x + w - 2, y + h - 2, COL_FRAME_OUT);

    /* Main metallic bevel (top/left highlight, bottom/right shadow) */
    gfx_hline(s, x + 2, y + 1, w - 4, COL_FRAME_HI);
    gfx_vline(s, x + 1, y + 2, h - 4, COL_FRAME_HI);
    gfx_hline(s, x + 2, y + h - 2, w - 4, COL_FRAME_SHAD);
    gfx_vline(s, x + w - 2, y + 2, h - 4, COL_FRAME_SHAD);

    /* Mid bevel body (2px thick frame) */
    gfx_hline(s, x + 2, y + 2, w - 4, COL_FRAME_MID);
    gfx_hline(s, x + 2, y + h - 3, w - 4, COL_FRAME_MID);
    gfx_vline(s, x + 2, y + 2, h - 4, COL_FRAME_MID);
    gfx_vline(s, x + w - 3, y + 2, h - 4, COL_FRAME_MID);

    /* Inner recess shadow */
    gfx_hline(s, x + 3, y + 3, w - 6, COL_FRAME_OUT);
    gfx_hline(s, x + 3, y + h - 4, w - 6, COL_FRAME_OUT);
    gfx_vline(s, x + 3, y + 3, h - 6, COL_FRAME_OUT);
    gfx_vline(s, x + w - 4, y + 3, h - 6, COL_FRAME_OUT);

    /* Corner pixel-art rivets / accent brackets */
    gfx_hline(s, x + 2, y + 1, 7, accent);
    gfx_vline(s, x + 1, y + 2, 6, accent);
    gfx_hline(s, x + w - 9, y + 1, 7, accent);
    gfx_vline(s, x + w - 2, y + 2, 6, accent);
    gfx_hline(s, x + 2, y + h - 2, 6, accent);
    gfx_vline(s, x + 1, y + h - 8, 6, accent);
    gfx_hline(s, x + w - 8, y + h - 2, 6, accent);
    gfx_vline(s, x + w - 2, y + h - 8, 6, accent);

    put_px(s, x + 2, y + 2, COL_TEXT);
    put_px(s, x + w - 3, y + 2, COL_TEXT);
    put_px(s, x + 2, y + h - 3, COL_FRAME_HI);
    put_px(s, x + w - 3, y + h - 3, COL_FRAME_HI);
}

void gfx_draw_frame(surface_t *s, rect_t r, uint32_t bg, uint32_t accent, const char *title, uint32_t title_emoji) {
    if (r.w < 12 || r.h < 12) return;
    gfx_fill_rect(s, r.x + 3, r.y + 3, r.w - 6, r.h - 6, bg);
    draw_frame_border(s, r, accent);

    if (title && title[0]) {
        int tx = r.x + 14;
        int ty = r.y - 4;
        if (ty < 1) ty = r.y + 4;
        int tlen = (int)strlen(title) * CELL_W + (title_emoji ? 20 : 0) + 12;
        if (tx + tlen < r.x + r.w - 10) {
            gfx_fill_rect(s, tx - 4, ty, tlen, 18, COL_PANEL_BG);
            gfx_hline(s, tx - 4, ty, tlen, accent);
            gfx_hline(s, tx - 4, ty + 17, tlen, COL_FRAME_SHAD);
            gfx_vline(s, tx - 4, ty, 18, accent);
            gfx_vline(s, tx - 4 + tlen - 1, ty, 18, COL_FRAME_SHAD);
            int cx = tx + 2;
            if (title_emoji) {
                gfx_draw_emoji(s, cx, ty + 1, title_emoji, COL_PANEL_BG, false);
                cx += 20;
            }
            gfx_draw_text(s, cx, ty + 1, title, COL_TEXT, COL_PANEL_BG, false, true);
        }
    }
}

void gfx_draw_frame_alpha(surface_t *s, rect_t r, uint32_t bg, uint8_t bg_alpha, uint32_t accent, const char *title) {
    if (r.w < 12 || r.h < 12) return;
    gfx_blend_rect(s, r.x + 3, r.y + 3, r.w - 6, r.h - 6, bg, bg_alpha);
    draw_frame_border(s, r, accent);
    if (title && title[0]) {
        int tx = r.x + 12;
        int ty = r.y + 5;
        gfx_draw_text(s, tx, ty, title, accent, bg, false, true);
    }
}

/* 9x9 pixel-art status LED with bezel + core + specular glint */
void gfx_draw_led(surface_t *s, int x, int y, led_state_t st, bool pulse) {
    uint32_t core = COL_OFF;
    uint32_t rim  = 0x1A2030u;
    uint32_t glint = 0x556078u;

    switch (st) {
        case LED_OK:
            core = pulse ? 0x3EF27Du : 0x24C95Du;
            rim  = 0x0F5C2Cu;
            glint = 0xD8FFE5u;
            break;
        case LED_WARN:
            core = pulse ? 0xFFD24Cu : 0xD9961Cu;
            rim  = 0x7A4F08u;
            glint = 0xFFF5D0u;
            break;
        case LED_FAIL:
            core = pulse ? 0xFF4D6Du : 0xBD1E3Au;
            rim  = 0x6B0F20u;
            glint = 0xFFD9E0u;
            break;
        case LED_OFF:
        default:
            break;
    }

    static const char *led_map[9] = {
        "..KKKKK..",
        ".KRRRRRK.",
        "KRGGCCCCK",
        "KRGCCCCCK",
        "KRCCCCCCK",
        "KRCCCCCCK",
        "KRCCCCCRK",
        ".KRRRRRK.",
        "..KKKKK..",
    };

    for (int dy = 0; dy < 9; dy++) {
        for (int dx = 0; dx < 9; dx++) {
            char m = led_map[dy][dx];
            if (m == '.') continue;
            uint32_t c = COL_FRAME_OUT;
            if (m == 'R') c = rim;
            else if (m == 'C') c = core;
            else if (m == 'G') c = glint;
            put_px(s, x + dx, y + dy, c);
        }
    }
}

/* Segmented RPG-style pixel-art bar gauge */
void gfx_draw_gauge(surface_t *s, int x, int y, int w, int h, int pct, uint32_t fill_col) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    gfx_fill_rect(s, x, y, w, h, COL_FRAME_OUT);
    gfx_hline(s, x + 1, y, w - 2, COL_FRAME_HI);
    gfx_hline(s, x + 1, y + h - 1, w - 2, COL_FRAME_SHAD);
    gfx_vline(s, x, y + 1, h - 2, COL_FRAME_HI);
    gfx_vline(s, x + w - 1, y + 1, h - 2, COL_FRAME_SHAD);

    int iw = w - 4;
    int ih = h - 4;
    if (iw <= 0 || ih <= 0) return;
    gfx_fill_rect(s, x + 2, y + 2, iw, ih, 0x0B0F1Au);

    int fw = (iw * pct) / 100;
    if (pct > 0 && fw == 0) fw = 1;

    /* Draw segmented ticks every 4px */
    for (int dx = 0; dx < fw; dx++) {
        if ((dx % 4) == 3 && iw >= 16) continue;
        uint32_t top_hi = alpha_blend(fill_col, 0xFFFFFFu, 70);
        put_px(s, x + 2 + dx, y + 2, top_hi);
        for (int dy = 1; dy < ih; dy++) {
            put_px(s, x + 2 + dx, y + 2 + dy, fill_col);
        }
    }
}

/* Pixel-art oscilloscope sparkline (draws up to DIAG_HIST_LEN samples) */
void gfx_draw_sparkline(surface_t *s, int x, int y, int w, int h, const uint8_t *hist, int head, int count, uint32_t col) {
    if (w < 8 || h < 6) return;
    gfx_fill_rect(s, x, y, w, h, 0x080B14u);
    gfx_hline(s, x, y, w, COL_FRAME_SHAD);
    gfx_hline(s, x, y + h - 1, w, COL_FRAME_HI);
    gfx_vline(s, x, y, h, COL_FRAME_SHAD);
    gfx_vline(s, x + w - 1, y, h, COL_FRAME_HI);

    int iw = w - 2;
    int ih = h - 2;
    /* Subtle 50% gridline */
    for (int gx = 0; gx < iw; gx += 3) {
        put_px(s, x + 1 + gx, y + 1 + ih / 2, 0x182136u);
    }

    if (!hist || count <= 0) return;
    int bar_w = iw / DIAG_HIST_LEN;
    if (bar_w < 1) bar_w = 1;
    int max_bars = iw / bar_w;
    if (max_bars > DIAG_HIST_LEN) max_bars = DIAG_HIST_LEN;
    int show = count < max_bars ? count : max_bars;
    int total_w = max_bars * bar_w;
    int start_x = x + 1 + (iw - total_w) / 2 + (max_bars - show) * bar_w;
    int draw_w = (bar_w >= 4) ? (bar_w - 1) : bar_w;

    uint32_t body_col = alpha_blend(0x080B14u, col, 150);
    uint32_t cap_col  = alpha_blend(col, 0xFFFFFFu, 110);

    for (int i = 0; i < show; i++) {
        int idx = (head - show + i + DIAG_HIST_LEN * 2) % DIAG_HIST_LEN;
        int val = hist[idx];
        if (val > 100) val = 100;
        int bh = (val * ih) / 100;
        if (val > 0 && bh == 0) bh = 1;
        int bx = start_x + i * bar_w;
        int by = y + 1 + ih - bh;
        if (bh > 1) {
            gfx_fill_rect(s, bx, by + 1, draw_w, bh - 1, body_col);
        }
        if (bh > 0) {
            gfx_fill_rect(s, bx, by, draw_w, 1, cap_col);
        }
    }
}

void gfx_draw_glyph(surface_t *s, int x, int y, uint32_t cp, uint32_t fg, uint32_t bg, bool draw_bg, bool bold) {
    const uint8_t *rows = font8x16_lookup(cp);
    uint32_t c_fg = fg & 0x00FFFFFFu;
    uint32_t c_bg = bg & 0x00FFFFFFu;

    for (int row = 0; row < CELL_H; row++) {
        int py = y + row;
        if ((unsigned)py >= (unsigned)s->h) continue;
        uint8_t bits = rows[row];
        if (bold) bits |= (uint8_t)(bits >> 1);
        uint32_t *dst = s->px + py * s->w;
        for (int col = 0; col < CELL_W; col++) {
            int px = x + col;
            if ((unsigned)px >= (unsigned)s->w) continue;
            if (bits & (0x80u >> col)) {
                dst[px] = c_fg;
            } else if (draw_bg) {
                dst[px] = c_bg;
            }
        }
    }
}

bool gfx_draw_emoji(surface_t *s, int x, int y, uint32_t cp, uint32_t bg, bool draw_bg) {
    const uint32_t *epx = emoji_atlas_find(cp);
    if (!epx) return false;

    if (draw_bg) {
        gfx_fill_rect(s, x, y, EMOJI_W, EMOJI_H, bg);
    }

    for (int dy = 0; dy < EMOJI_H; dy++) {
        int py = y + dy;
        if ((unsigned)py >= (unsigned)s->h) continue;
        uint32_t *dst = s->px + py * s->w;
        const uint32_t *src = epx + dy * EMOJI_W;
        for (int dx = 0; dx < EMOJI_W; dx++) {
            int px = x + dx;
            if ((unsigned)px >= (unsigned)s->w) continue;
            uint32_t sp = src[dx];
            uint8_t a = (uint8_t)(sp >> 24);
            if (a == 255) dst[px] = sp & 0x00FFFFFFu;
            else if (a > 0) dst[px] = alpha_blend(dst[px], sp, a);
        }
    }
    return true;
}

bool gfx_draw_emoji_alpha(surface_t *s, int x, int y, uint32_t cp, uint8_t alpha, bool half_size) {
    const uint32_t *epx = emoji_atlas_find(cp);
    if (!epx || alpha == 0) return false;

    int step = half_size ? 2 : 1;
    int out_w = EMOJI_W / step;
    int out_h = EMOJI_H / step;

    for (int dy = 0; dy < out_h; dy++) {
        int py = y + dy;
        if ((unsigned)py >= (unsigned)s->h) continue;
        uint32_t *dst = s->px + py * s->w;
        const uint32_t *src = epx + (dy * step) * EMOJI_W;
        for (int dx = 0; dx < out_w; dx++) {
            int px = x + dx;
            if ((unsigned)px >= (unsigned)s->w) continue;
            uint32_t sp = src[dx * step];
            uint8_t sa = (uint8_t)(((sp >> 24) * alpha) / 255u);
            if (sa == 255) dst[px] = sp & 0x00FFFFFFu;
            else if (sa > 0) dst[px] = alpha_blend(dst[px], sp, sa);
        }
    }
    return true;
}

/* Decode next UTF-8 codepoint from a NUL-terminated string */
static uint32_t utf8_next(const char **p) {
    const uint8_t *s = (const uint8_t *)*p;
    if (!*s) return 0;
    uint32_t cp;
    if (s[0] < 0x80) {
        cp = s[0]; *p += 1;
    } else if ((s[0] & 0xE0) == 0xC0 && s[1]) {
        cp = ((uint32_t)(s[0] & 0x1F) << 6) | (s[1] & 0x3F); *p += 2;
    } else if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
        cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F); *p += 3;
    } else if ((s[0] & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        cp = ((uint32_t)(s[0] & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
             ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F); *p += 4;
    } else {
        cp = '?'; *p += 1;
    }
    return cp;
}

int gfx_draw_text(surface_t *s, int x, int y, const char *utf8, uint32_t fg, uint32_t bg, bool draw_bg, bool bold) {
    int cx = x;
    const char *p = utf8;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        if (cp == 0xFE0Fu || cp == 0xFE0Eu) continue; /* variation selector */
        if (gfx_draw_emoji(s, cx, y, cp, bg, draw_bg)) {
            cx += EMOJI_W;
        } else {
            gfx_draw_glyph(s, cx, y, cp, fg, bg, draw_bg, bold);
            cx += CELL_W;
        }
    }
    return cx - x;
}

void gfx_apply_scanlines(surface_t *s, uint8_t darken_alpha) {
    if (darken_alpha == 0) return;
    uint32_t keep = 255u - darken_alpha;
    for (int y = 1; y < s->h; y += 2) {
        uint32_t *row = s->px + (size_t)y * (size_t)s->w;
        for (int x = 0; x < s->w; x++) {
            uint32_t p = row[x];
            uint32_t r = (((p >> 16) & 0xFFu) * keep) >> 8;
            uint32_t g = (((p >>  8) & 0xFFu) * keep) >> 8;
            uint32_t b = (( p        & 0xFFu) * keep) >> 8;
            row[x] = (r << 16) | (g << 8) | b;
        }
    }
}

int gfx_save_ppm(const surface_t *s, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", s->w, s->h);
    for (int i = 0; i < s->w * s->h; i++) {
        uint32_t p = s->px[i];
        uint8_t rgb[3] = {
            (uint8_t)((p >> 16) & 0xFFu),
            (uint8_t)((p >>  8) & 0xFFu),
            (uint8_t)( p        & 0xFFu),
        };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    return 0;
}

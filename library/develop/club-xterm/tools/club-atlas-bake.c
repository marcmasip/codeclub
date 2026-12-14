/*
 * club-atlas-bake — Offline CLI FreeType2 -> .catlas font & color-emoji baker
 * Supports Hack (or any mono TTF) Regular + Bold + Noto Color Emoji (CBDT/BGRA)
 * with automatic fallback to club-term's built-in 16x16 color emojis.
 *
 * NOTE: Only this offline tool links FreeType; club-xterm itself has ZERO FT deps.
 */
#define _POSIX_C_SOURCE 200809L
#include "../src/xterm.h"
#include "emoji_atlas.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#ifdef HAVE_CAIRO
#include <cairo.h>
#include <cairo-ft.h>
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t cp;
    bool     is_emoji;
} cp_item_t;

static int cmp_cp_item(const void *a, const void *b) {
    uint32_t x = ((const cp_item_t *)a)->cp;
    uint32_t y = ((const cp_item_t *)b)->cp;
    return (x > y) - (x < y);
}

/* Curated daily-driver + dev + system + UI color emoji set */
static const uint32_t g_emoji_cps[] = {
    /* Status, checks, alerts, clocks */
    0x231A, 0x231B, 0x23E9, 0x23EA, 0x23F0, 0x23F1, 0x23F3,
    0x2600, 0x2601, 0x2614, 0x2615, 0x2620, 0x2622, 0x2623,
    0x267B, 0x2699, 0x26A0, 0x26A1, 0x26AA, 0x26AB, 0x26D4,
    0x2702, 0x2705, 0x2708, 0x2709, 0x270A, 0x270B, 0x270C, 0x270D, 0x270F,
    0x2714, 0x2716, 0x2728, 0x2733, 0x2734, 0x2744, 0x2747, 0x274C, 0x274E,
    0x2753, 0x2754, 0x2755, 0x2757, 0x2764, 0x27A1, 0x2B05, 0x2B06, 0x2B07,
    0x2B50, 0x2B55,
    /* Faces & hands */
    0x1F440, 0x1F446, 0x1F447, 0x1F448, 0x1F449, 0x1F44A, 0x1F44B, 0x1F44C,
    0x1F44D, 0x1F44E, 0x1F44F, 0x1F450, 0x1F4AA, 0x1F4AF,
    0x1F600, 0x1F601, 0x1F602, 0x1F603, 0x1F604, 0x1F605, 0x1F606, 0x1F609,
    0x1F60A, 0x1F60E, 0x1F60F, 0x1F610, 0x1F614, 0x1F615, 0x1F618, 0x1F61C,
    0x1F620, 0x1F621, 0x1F622, 0x1F624, 0x1F628, 0x1F62D, 0x1F631, 0x1F633,
    0x1F634, 0x1F635, 0x1F642, 0x1F643, 0x1F644, 0x1F648, 0x1F64C, 0x1F64F,
    0x1F914, 0x1F916, 0x1F917, 0x1F91D, 0x1F923, 0x1F926, 0x1F928, 0x1F929,
    0x1F92A, 0x1F92B, 0x1F92C, 0x1F92D, 0x1F92F, 0x1F970, 0x1F973, 0x1F97A,
    0x1F9D0, 0x1F9E0,
    /* Nature, animals, symbols, energy */
    0x1F300, 0x1F308, 0x1F30A, 0x1F30D, 0x1F30E, 0x1F30F, 0x1F310, 0x1F319,
    0x1F31F, 0x1F321, 0x1F331, 0x1F332, 0x1F340, 0x1F355, 0x1F37A, 0x1F381,
    0x1F389, 0x1F38A, 0x1F393, 0x1F3A4, 0x1F3A7, 0x1F3A8, 0x1F3AC, 0x1F3AE,
    0x1F3AF, 0x1F3B5, 0x1F3C1, 0x1F3C6, 0x1F3E0, 0x1F3ED,
    0x1F40D, 0x1F41B, 0x1F41D, 0x1F41E, 0x1F41F, 0x1F422, 0x1F427, 0x1F431,
    0x1F433, 0x1F436, 0x1F438, 0x1F43A, 0x1F47B, 0x1F47D, 0x1F47E, 0x1F480,
    /* Tech, dev, files, tools, charts, locks, circles */
    0x1F4A1, 0x1F4A3, 0x1F4A5, 0x1F4A8, 0x1F4AB, 0x1F4AC, 0x1F4AD,
    0x1F4BB, 0x1F4BC, 0x1F4BD, 0x1F4BE, 0x1F4BF, 0x1F4C0, 0x1F4C1, 0x1F4C2,
    0x1F4C4, 0x1F4C5, 0x1F4C8, 0x1F4C9, 0x1F4CA, 0x1F4CB, 0x1F4CC, 0x1F4CD,
    0x1F4CE, 0x1F4CF, 0x1F4D0, 0x1F4D1, 0x1F4D6, 0x1F4DA, 0x1F4DC, 0x1F4DD,
    0x1F4E1, 0x1F4E2, 0x1F4E4, 0x1F4E5, 0x1F4E6, 0x1F4E7, 0x1F4EC, 0x1F4F1,
    0x1F4F6, 0x1F4F7, 0x1F4F9, 0x1F4FA, 0x1F4FB,
    0x1F500, 0x1F501, 0x1F504, 0x1F507, 0x1F508, 0x1F50A, 0x1F50B, 0x1F50C,
    0x1F50D, 0x1F50E, 0x1F50F, 0x1F510, 0x1F511, 0x1F512, 0x1F513, 0x1F514,
    0x1F515, 0x1F516, 0x1F517, 0x1F525, 0x1F527, 0x1F528, 0x1F529, 0x1F52C,
    0x1F52E, 0x1F534, 0x1F535, 0x1F536, 0x1F537, 0x1F538, 0x1F539,
    0x1F575, 0x1F5A5, 0x1F5A8, 0x1F5B1, 0x1F5C2, 0x1F5C3, 0x1F5C4, 0x1F5D1,
    0x1F5DD, 0x1F5E1, 0x1F5F3,
    0x1F680, 0x1F682, 0x1F697, 0x1F6A2, 0x1F6A7, 0x1F6A8, 0x1F6AB, 0x1F6D1,
    0x1F6E0, 0x1F6E1, 0x1F6F0, 0x1F6F8,
    0x1F7E0, 0x1F7E1, 0x1F7E2, 0x1F7E3, 0x1F7E4, 0x1F7E5, 0x1F7E6, 0x1F7E7,
    0x1F7E8, 0x1F7E9, 0x1F7EA,
    0x1F9EA, 0x1F9EB, 0x1F9EC, 0x1F9ED, 0x1F9EE, 0x1F9EF, 0x1F9F0, 0x1F9F1,
    0x1F9F2, 0x1F9F9, 0x1FA79, 0x1FA84, 0x1FA99, 0x1FAA8, 0x1FAB6
};

static size_t build_codepoint_list(cp_item_t *out, size_t cap, bool want_emojis, FT_Face face_emoji) {
    size_t n = 0;
    for (uint32_t cp = 0x20; cp <= 0x7E && n < cap; cp++) { out[n].cp = cp; out[n++].is_emoji = false; }
    for (uint32_t cp = 0xA0; cp <= 0xFF && n < cap; cp++) { out[n].cp = cp; out[n++].is_emoji = false; }
    for (uint32_t cp = 0x100; cp <= 0x17F && n < cap; cp++) { out[n].cp = cp; out[n++].is_emoji = false; }

    static const uint32_t extras[] = {
        0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026,
        0x20AC, 0x2122, 0x2190, 0x2191, 0x2192, 0x2193, 0x2194, 0x2195,
        0x21B5, 0x21D0, 0x21D2, 0x2202, 0x2206, 0x2211, 0x221A, 0x221E,
        0x2248, 0x2260, 0x2264, 0x2265, 0x2302, 0x2318, 0x2328, 0x23CE,
        0x23F5, 0x23F8, 0x25A0, 0x25A1, 0x25AA, 0x25AB, 0x25AC,
        0x25B2, 0x25B3, 0x25B6, 0x25B7, 0x25B8, 0x25B9, 0x25BC, 0x25BD,
        0x25C0, 0x25C1, 0x25C6, 0x25C7, 0x25C9, 0x25CB, 0x25CE, 0x25CF,
        0x25E2, 0x25E3, 0x25E4, 0x25E5, 0x25E6, 0x25FB, 0x25FC, 0x25FD, 0x25FE,
        0x2605, 0x2606, 0x2611,
        0x2713, 0x2717, 0x2718, 0x276F, 0x279C, 0xFFFD,
        0xE0A0, 0xE0A1, 0xE0A2, 0xE0B0, 0xE0B1, 0xE0B2, 0xE0B3
    };
    for (size_t i = 0; i < sizeof(extras) / sizeof(extras[0]) && n < cap; i++) {
        out[n].cp = extras[i]; out[n++].is_emoji = false;
    }
    for (uint32_t cp = 0x2500; cp <= 0x257F && n < cap; cp++) { out[n].cp = cp; out[n++].is_emoji = false; }
    for (uint32_t cp = 0x2580; cp <= 0x259F && n < cap; cp++) { out[n].cp = cp; out[n++].is_emoji = false; }
    for (uint32_t cp = 0x2800; cp <= 0x28FF && n < cap; cp++) { out[n].cp = cp; out[n++].is_emoji = false; }

    if (want_emojis) {
        /* 1. Curated BMP emoji codepoints (U+2300..U+2BFF) + club-term built-ins */
        for (size_t i = 0; i < sizeof(g_emoji_cps) / sizeof(g_emoji_cps[0]) && n < cap; i++) {
            out[n].cp = g_emoji_cps[i]; out[n++].is_emoji = true;
        }
        for (int i = 0; i < EMOJI_ATLAS_COUNT && n < cap; i++) {
            out[n].cp = g_emoji_atlas[i].cp; out[n++].is_emoji = true;
        }
        /* 2. Auto-discover ALL SMP emojis (>= U+1F000) directly from NotoColorEmoji! */
        if (face_emoji) {
            FT_UInt gidx = 0;
            FT_ULong ch = FT_Get_First_Char(face_emoji, &gidx);
            while (gidx != 0 && n < cap) {
                if (ch >= 0x1F000 && ch <= 0x1FAFF && !(ch >= 0x1F1E6 && ch <= 0x1F1FF)) {
                    out[n].cp = (uint32_t)ch;
                    out[n++].is_emoji = true;
                }
                ch = FT_Get_Next_Char(face_emoji, ch, &gidx);
            }
        }
    }

    qsort(out, n, sizeof(cp_item_t), cmp_cp_item);

    /* Deduplicate (prefer is_emoji = true if both present) */
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        if (w > 0 && out[i].cp == out[w - 1].cp) {
            if (out[i].is_emoji) out[w - 1].is_emoji = true;
        } else {
            out[w++] = out[i];
        }
    }
    return w;
}

static inline void set_atlas_px(uint8_t *atlas, int atlas_w, int cell_w, int cell_h,
                                int slot_x, int slot_y, int x, int y, uint8_t v, bool rgba) {
    if (x < 0 || x >= cell_w || y < 0 || y >= cell_h || v == 0) return;
    int ax = slot_x * cell_w + x;
    int ay = slot_y * cell_h + y;
    size_t idx = (size_t)ay * (size_t)atlas_w + (size_t)ax;
    if (rgba) {
        if (v > atlas[idx * 4 + 3]) {
            atlas[idx * 4 + 0] = 255;
            atlas[idx * 4 + 1] = 255;
            atlas[idx * 4 + 2] = 255;
            atlas[idx * 4 + 3] = v;
        }
    } else {
        if (v > atlas[idx]) atlas[idx] = v;
    }
}

static void fill_rect(uint8_t *atlas, int atlas_w, int cell_w, int cell_h,
                      int slot_x, int slot_y, int x0, int y0, int x1, int y1, uint8_t v, bool rgba) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > cell_w) x1 = cell_w;
    if (y1 > cell_h) y1 = cell_h;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            set_atlas_px(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, x, y, v, rgba);
        }
    }
}

/* Pixel-exact procedural Block Elements (U+2580..U+259F): zero seams, zero AA fringe */
static bool render_block_glyph(uint32_t cp, uint8_t *atlas, int atlas_w, int cell_w, int cell_h,
                               int slot_x, int slot_y, bool rgba) {
    if (cp < 0x2580 || cp > 0x259F) return false;

    int hx = cell_w / 2;
    int hy = cell_h / 2;

    if (cp == 0x2580) { /* ▀ UPPER HALF */
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, 0, 0, cell_w, hy, 255, rgba);
        return true;
    }
    if (cp >= 0x2581 && cp <= 0x2587) { /* ▁..▇ LOWER 1/8 .. 7/8 */
        int k = (int)(cp - 0x2580);
        int y0;
        if (k == 4) {
            y0 = hy; /* ▄ exact complement of ▀ */
        } else {
            int h = (k * cell_h + 4) / 8;
            if (h < 1) h = 1;
            if (h >= cell_h) h = cell_h - 1;
            y0 = cell_h - h;
        }
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, 0, y0, cell_w, cell_h, 255, rgba);
        return true;
    }
    if (cp == 0x2588) { /* █ FULL BLOCK */
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, 0, 0, cell_w, cell_h, 255, rgba);
        return true;
    }
    if (cp >= 0x2589 && cp <= 0x258F) { /* ▉..▏ LEFT 7/8 .. 1/8 */
        int k = 8 - (int)(cp - 0x2588);
        int w;
        if (k == 4) {
            w = hx; /* ▌ exact complement of ▐ */
        } else {
            w = (k * cell_w + 4) / 8;
            if (w < 1) w = 1;
            if (w >= cell_w) w = cell_w - 1;
        }
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, 0, 0, w, cell_h, 255, rgba);
        return true;
    }
    if (cp == 0x2590) { /* ▐ RIGHT HALF */
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, hx, 0, cell_w, cell_h, 255, rgba);
        return true;
    }
    if (cp == 0x2591 || cp == 0x2592 || cp == 0x2593) { /* ░ ▒ ▓ SHADES (seamless uniform fill) */
        uint8_t cov = (cp == 0x2591) ? 64u : (cp == 0x2592 ? 128u : 192u);
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, 0, 0, cell_w, cell_h, cov, rgba);
        return true;
    }
    if (cp == 0x2594) { /* ▔ UPPER ONE EIGHTH */
        int h = (cell_h + 4) / 8;
        if (h < 1) h = 1;
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, 0, 0, cell_w, h, 255, rgba);
        return true;
    }
    if (cp == 0x2595) { /* ▕ RIGHT ONE EIGHTH */
        int w = (cell_w + 4) / 8;
        if (w < 1) w = 1;
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, cell_w - w, 0, cell_w, cell_h, 255, rgba);
        return true;
    }

    /* Quadrants U+2596..U+259F: bit0=UL, bit1=UR, bit2=LL, bit3=LR */
    static const uint8_t qmask[10] = {
        0x4, /* 2596 ▖ LL */
        0x8, /* 2597 ▗ LR */
        0x1, /* 2598 ▘ UL */
        0xD, /* 2599 ▙ UL|LL|LR */
        0x9, /* 259A ▚ UL|LR */
        0x7, /* 259B ▛ UL|UR|LL */
        0xB, /* 259C ▜ UL|UR|LR */
        0x2, /* 259D ▝ UR */
        0x6, /* 259E ▞ UR|LL */
        0xE  /* 259F ▟ UR|LL|LR */
    };
    uint8_t m = qmask[cp - 0x2596];
    if (m & 0x1) fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, 0,  0,  hx,     hy,     255, rgba);
    if (m & 0x2) fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, hx, 0,  cell_w, hy,     255, rgba);
    if (m & 0x4) fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, 0,  hy, hx,     cell_h, 255, rgba);
    if (m & 0x8) fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, hx, hy, cell_w, cell_h, 255, rgba);
    return true;
}

/* Pixel-exact procedural Box Drawing (U+2500..U+257F): crisp edge-to-edge joins */
#define BOX_PACK(u, r, d, l) ((uint8_t)(((u) << 6) | ((r) << 4) | ((d) << 2) | (l)))

static bool render_box_glyph(uint32_t cp, uint8_t *atlas, int atlas_w, int cell_w, int cell_h,
                             int slot_x, int slot_y, bool rgba) {
    if (cp < 0x2500 || cp > 0x257F) return false;

    int t1 = (cell_w >= 14) ? 2 : 1;
    int t2 = t1 * 2;
    int cx = (cell_w - t1) / 2;
    int cy = (cell_h - t1) / 2;
    int lx0 = cx - t1, lx1 = cx + t1;
    int ly0 = cy - t1, ly1 = cy + t1;

    /* Dashed lines: 2504..250B (3/4 dashes) and 254C..254F (2 dashes) */
    if ((cp >= 0x2504 && cp <= 0x250B) || (cp >= 0x254C && cp <= 0x254F)) {
        bool horiz = (cp == 0x2504 || cp == 0x2505 || cp == 0x2508 || cp == 0x2509 ||
                      cp == 0x254C || cp == 0x254D);
        bool heavy = ((cp & 1u) != 0);
        int dashes = (cp >= 0x254C) ? 2 : ((cp >= 0x2508) ? 4 : 3);
        int th = heavy ? t2 : t1;
        if (horiz) {
            for (int d = 0; d < dashes; d++) {
                int x0 = (d * cell_w) / dashes;
                int x1 = ((d * 2 + 1) * cell_w + dashes) / (dashes * 2);
                if (x1 <= x0) x1 = x0 + 1;
                fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, x0, cy, x1, cy + th, 255, rgba);
            }
        } else {
            for (int d = 0; d < dashes; d++) {
                int y0 = (d * cell_h) / dashes;
                int y1 = ((d * 2 + 1) * cell_h + dashes) / (dashes * 2);
                if (y1 <= y0) y1 = y0 + 1;
                fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, cx, y0, cx + th, y1, 255, rgba);
            }
        }
        return true;
    }

    /* Rounded corners ╭ ╮ ╯ ╰ (U+256D..U+2570) */
    if (cp >= 0x256D && cp <= 0x2570) {
        int rad = cx < cy ? cx : cy;
        if (rad > 3) rad = 3;
        if (rad < 1) rad = 1;
        bool go_r = (cp == 0x256D || cp == 0x2570);
        bool go_d = (cp == 0x256D || cp == 0x256E);
        if (go_r) fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, cx + rad, cy, cell_w, cy + t1, 255, rgba);
        else      fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, 0, cy, cx - rad + t1, cy + t1, 255, rgba);
        if (go_d) fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, cx, cy + rad, cx + t1, cell_h, 255, rgba);
        else      fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, cx, 0, cx + t1, cy - rad + t1, 255, rgba);

        float acx = (float)cx + (go_r ? (float)rad : -(float)rad);
        float acy = (float)cy + (go_d ? (float)rad : -(float)rad);
        int x0 = go_r ? cx : cx - rad;
        int x1 = go_r ? cx + rad : cx;
        int y0 = go_d ? cy : cy - rad;
        int y1 = go_d ? cy + rad : cy;
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++) {
                float dist = hypotf((float)x - acx, (float)y - acy);
                float err = fabsf(dist - (float)rad);
                if (err < 0.75f) {
                    uint8_t v = (err < 0.35f) ? 255u : (uint8_t)((1.0f - (err - 0.35f) / 0.40f) * 255.0f);
                    set_atlas_px(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, x, y, v, rgba);
                }
            }
        }
        return true;
    }

    /* Diagonals ╱ ╲ ╳ (U+2571..U+2573) */
    if (cp >= 0x2571 && cp <= 0x2573) {
        bool up_r = (cp == 0x2571 || cp == 0x2573);
        bool dn_r = (cp == 0x2572 || cp == 0x2573);
        float dx = (float)(cell_w - 1);
        float dy = (float)(cell_h - 1);
        float len = hypotf(dx, dy);
        for (int y = 0; y < cell_h; y++) {
            for (int x = 0; x < cell_w; x++) {
                float dmin = 10.0f;
                if (up_r) {
                    float d = fabsf(dy * (float)x + dx * (float)y - dx * dy) / len;
                    if (d < dmin) dmin = d;
                }
                if (dn_r) {
                    float d = fabsf(dy * (float)x - dx * (float)y) / len;
                    if (d < dmin) dmin = d;
                }
                if (dmin < 0.9f) {
                    uint8_t v = (dmin < 0.4f) ? 255u : (uint8_t)((1.0f - (dmin - 0.4f) / 0.5f) * 255.0f);
                    set_atlas_px(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, x, y, v, rgba);
                }
            }
        }
        return true;
    }

    /* Arm-weight table for U+2500..U+257F: 0=none, 1=light, 2=heavy, 3=double */
    static const uint8_t arms[128] = {
        /* 2500..2503 */ BOX_PACK(0,1,0,1), BOX_PACK(0,2,0,2), BOX_PACK(1,0,1,0), BOX_PACK(2,0,2,0),
        /* 2504..250B */ 0,0,0,0, 0,0,0,0,
        /* 250C..250F */ BOX_PACK(0,1,1,0), BOX_PACK(0,2,1,0), BOX_PACK(0,1,2,0), BOX_PACK(0,2,2,0),
        /* 2510..2513 */ BOX_PACK(0,0,1,1), BOX_PACK(0,0,1,2), BOX_PACK(0,0,2,1), BOX_PACK(0,0,2,2),
        /* 2514..2517 */ BOX_PACK(1,1,0,0), BOX_PACK(1,2,0,0), BOX_PACK(2,1,0,0), BOX_PACK(2,2,0,0),
        /* 2518..251B */ BOX_PACK(1,0,0,1), BOX_PACK(1,0,0,2), BOX_PACK(2,0,0,1), BOX_PACK(2,0,0,2),
        /* 251C..2523 */ BOX_PACK(1,1,1,0), BOX_PACK(1,2,1,0), BOX_PACK(2,1,1,0), BOX_PACK(1,1,2,0),
                         BOX_PACK(2,1,2,0), BOX_PACK(2,2,1,0), BOX_PACK(1,2,2,0), BOX_PACK(2,2,2,0),
        /* 2524..252B */ BOX_PACK(1,0,1,1), BOX_PACK(1,0,1,2), BOX_PACK(2,0,1,1), BOX_PACK(1,0,2,1),
                         BOX_PACK(2,0,2,1), BOX_PACK(2,0,1,2), BOX_PACK(1,0,2,2), BOX_PACK(2,0,2,2),
        /* 252C..2533 */ BOX_PACK(0,1,1,1), BOX_PACK(0,1,1,2), BOX_PACK(0,2,1,1), BOX_PACK(0,2,1,2),
                         BOX_PACK(0,1,2,1), BOX_PACK(0,1,2,2), BOX_PACK(0,2,2,1), BOX_PACK(0,2,2,2),
        /* 2534..253B */ BOX_PACK(1,1,0,1), BOX_PACK(1,1,0,2), BOX_PACK(1,2,0,1), BOX_PACK(1,2,0,2),
                         BOX_PACK(2,1,0,1), BOX_PACK(2,1,0,2), BOX_PACK(2,2,0,1), BOX_PACK(2,2,0,2),
        /* 253C..254B */ BOX_PACK(1,1,1,1), BOX_PACK(1,1,1,2), BOX_PACK(1,2,1,1), BOX_PACK(1,2,1,2),
                         BOX_PACK(2,1,1,1), BOX_PACK(1,1,2,1), BOX_PACK(2,1,2,1), BOX_PACK(2,1,1,2),
                         BOX_PACK(2,2,1,1), BOX_PACK(1,1,2,2), BOX_PACK(1,2,2,1), BOX_PACK(2,2,1,2),
                         BOX_PACK(1,2,2,2), BOX_PACK(2,1,2,2), BOX_PACK(2,2,2,1), BOX_PACK(2,2,2,2),
        /* 254C..254F */ 0,0,0,0,
        /* 2550..2551 */ BOX_PACK(0,3,0,3), BOX_PACK(3,0,3,0),
        /* 2552..2554 */ BOX_PACK(0,3,1,0), BOX_PACK(0,1,3,0), BOX_PACK(0,3,3,0),
        /* 2555..2557 */ BOX_PACK(0,0,1,3), BOX_PACK(0,0,3,1), BOX_PACK(0,0,3,3),
        /* 2558..255A */ BOX_PACK(1,3,0,0), BOX_PACK(3,1,0,0), BOX_PACK(3,3,0,0),
        /* 255B..255D */ BOX_PACK(1,0,0,3), BOX_PACK(3,0,0,1), BOX_PACK(3,0,0,3),
        /* 255E..2560 */ BOX_PACK(1,3,1,0), BOX_PACK(3,1,3,0), BOX_PACK(3,3,3,0),
        /* 2561..2563 */ BOX_PACK(1,0,1,3), BOX_PACK(3,0,3,1), BOX_PACK(3,0,3,3),
        /* 2564..2566 */ BOX_PACK(0,3,1,3), BOX_PACK(0,1,3,1), BOX_PACK(0,3,3,3),
        /* 2567..2569 */ BOX_PACK(1,3,0,3), BOX_PACK(3,1,0,1), BOX_PACK(3,3,0,3),
        /* 256A..256C */ BOX_PACK(1,3,1,3), BOX_PACK(3,1,3,1), BOX_PACK(3,3,3,3),
        /* 256D..2573 */ 0,0,0,0, 0,0,0,
        /* 2574..2577 */ BOX_PACK(0,0,0,1), BOX_PACK(1,0,0,0), BOX_PACK(0,1,0,0), BOX_PACK(0,0,1,0),
        /* 2578..257B */ BOX_PACK(0,0,0,2), BOX_PACK(2,0,0,0), BOX_PACK(0,2,0,0), BOX_PACK(0,0,2,0),
        /* 257C..257F */ BOX_PACK(0,2,0,1), BOX_PACK(1,0,2,0), BOX_PACK(0,1,0,2), BOX_PACK(2,0,1,0)
    };

    uint8_t a = arms[cp - 0x2500];
    if (!a) return false;
    int up = (a >> 6) & 3, rt = (a >> 4) & 3, dn = (a >> 2) & 3, lt = a & 3;
    bool dbl_v = (up == 3 || dn == 3);
    bool dbl_h = (lt == 3 || rt == 3);
    int tv = (up == 2 || dn == 2) ? t2 : t1;
    int th = (lt == 2 || rt == 2) ? t2 : t1;

    /* Single / Heavy arms */
    if (lt == 1 || lt == 2) {
        int t = (lt == 2) ? t2 : t1;
        int x1 = (up == 3 && dn == 3 && rt == 0) ? (lx0 + t1) : (dbl_v ? (lx1 + t1) : (cx + tv));
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, 0, cy, x1, cy + t, 255, rgba);
    }
    if (rt == 1 || rt == 2) {
        int t = (rt == 2) ? t2 : t1;
        int x0 = (up == 3 && dn == 3 && lt == 0) ? lx1 : (dbl_v ? lx0 : cx);
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, x0, cy, cell_w, cy + t, 255, rgba);
    }
    if (up == 1 || up == 2) {
        int t = (up == 2) ? t2 : t1;
        int y1 = (lt == 3 && rt == 3 && dn == 0) ? (ly0 + t1) : (dbl_h ? (ly1 + t1) : (cy + th));
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, cx, 0, cx + t, y1, 255, rgba);
    }
    if (dn == 1 || dn == 2) {
        int t = (dn == 2) ? t2 : t1;
        int y0 = (lt == 3 && rt == 3 && up == 0) ? ly1 : (dbl_h ? ly0 : cy);
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, cx, y0, cx + t, cell_h, 255, rgba);
    }

    /* Double arms */
    if (lt == 3) {
        int x1_top = (up == 3) ? (lx0 + t1) : (dbl_v ? (lx1 + t1) : (cx + t1));
        int x1_bot = (dn == 3) ? (lx0 + t1) : (dbl_v ? (lx1 + t1) : (cx + t1));
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, 0, ly0, x1_top, ly0 + t1, 255, rgba);
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, 0, ly1, x1_bot, ly1 + t1, 255, rgba);
    }
    if (rt == 3) {
        int x0_top = (up == 3) ? lx1 : (dbl_v ? lx0 : cx);
        int x0_bot = (dn == 3) ? lx1 : (dbl_v ? lx0 : cx);
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, x0_top, ly0, cell_w, ly0 + t1, 255, rgba);
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, x0_bot, ly1, cell_w, ly1 + t1, 255, rgba);
    }
    if (up == 3) {
        int y1_l = (lt == 3) ? (ly0 + t1) : (dbl_h ? (ly1 + t1) : (cy + t1));
        int y1_r = (rt == 3) ? (ly0 + t1) : (dbl_h ? (ly1 + t1) : (cy + t1));
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, lx0, 0, lx0 + t1, y1_l, 255, rgba);
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, lx1, 0, lx1 + t1, y1_r, 255, rgba);
    }
    if (dn == 3) {
        int y0_l = (lt == 3) ? ly1 : (dbl_h ? ly0 : cy);
        int y0_r = (rt == 3) ? ly1 : (dbl_h ? ly0 : cy);
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, lx0, y0_l, lx0 + t1, cell_h, 255, rgba);
        fill_rect(atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, lx1, y0_r, lx1 + t1, cell_h, 255, rgba);
    }
    return true;
}

static void render_mono_glyph(FT_Face face, uint32_t cp, uint8_t *atlas,
                              int atlas_w, int cell_w, int cell_h, int baseline,
                              int slot_x, int slot_y, float gamma_val, int embolden_str, bool rgba) {
    if (render_block_glyph(cp, atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, rgba)) return;
    if (render_box_glyph(cp, atlas, atlas_w, cell_w, cell_h, slot_x, slot_y, rgba)) return;

    FT_UInt gi = FT_Get_Char_Index(face, cp);
    if (gi == 0 && cp != 0x20) {
        gi = FT_Get_Char_Index(face, 0xFFFD);
        if (gi == 0) gi = FT_Get_Char_Index(face, '?');
    }
    if (FT_Load_Glyph(face, gi, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) != 0) return;
    if (embolden_str > 0 && face->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
        FT_Outline_Embolden(&face->glyph->outline, embolden_str);
    }
    if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_LIGHT) != 0) return;

    FT_GlyphSlot g = face->glyph;
    FT_Bitmap *bm = &g->bitmap;
    int gx = g->bitmap_left;
    int gy = baseline - g->bitmap_top;

    for (unsigned int y = 0; y < bm->rows; y++) {
        int dy = gy + (int)y;
        if (dy < 0 || dy >= cell_h) continue;
        for (unsigned int x = 0; x < bm->width; x++) {
            int dx = gx + (int)x;
            if (dx < 0 || dx >= cell_w) continue;
            uint8_t v = bm->buffer[y * (unsigned int)bm->pitch + x];
            if (gamma_val != 1.0f && v > 0 && v < 255) {
                float f = powf((float)v / 255.0f, 1.0f / gamma_val);
                int iv = (int)(f * 255.0f + 0.5f);
                v = (uint8_t)(iv > 255 ? 255 : (iv < 0 ? 0 : iv));
            }
            int ax = slot_x * cell_w + dx;
            int ay = slot_y * cell_h + dy;
            size_t idx = (size_t)ay * (size_t)atlas_w + (size_t)ax;
            if (rgba) {
                if (v > atlas[idx * 4 + 3]) {
                    atlas[idx * 4 + 0] = 255;
                    atlas[idx * 4 + 1] = 255;
                    atlas[idx * 4 + 2] = 255;
                    atlas[idx * 4 + 3] = v;
                }
            } else {
                if (v > atlas[idx]) atlas[idx] = v;
            }
        }
    }
}

/* Area-averaged downscale from BGRA premultiplied FreeType emoji bitmap into 2*cell_w x cell_h */
static bool render_ft_color_emoji(FT_Face face, uint32_t cp, uint8_t *atlas,
                                  int atlas_w, int cell_w, int cell_h,
                                  int slot_x, int slot_y) {
    if (!face) return false;
    FT_UInt gi = FT_Get_Char_Index(face, cp);
    if (gi == 0) return false;

#ifdef HAVE_CAIRO
    /* Cairo 1.18+ natively renders COLRv0/COLRv1/CBDT/SVG color emojis cleanly! */
    {
        int box_w = cell_w * 2;
        int box_h = cell_h;
        cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, box_w, box_h);
        cairo_t *cr = cairo_create(surf);
        cairo_font_face_t *cf = cairo_ft_font_face_create_for_ft_face(face, FT_LOAD_COLOR);
        cairo_set_font_face(cr, cf);
        cairo_set_font_size(cr, (double)cell_h * 0.88);

        cairo_glyph_t glyph;
        glyph.index = gi;
        glyph.x = 0.0;
        glyph.y = 0.0;
        cairo_text_extents_t ext;
        cairo_glyph_extents(cr, &glyph, 1, &ext);
        if (ext.width > 0.5 && ext.height > 0.5) {
            /* Scale slightly if wider/taller than box */
            double max_w = (double)box_w - 1.0;
            double max_h = (double)box_h - 1.0;
            double sx = ext.width  > max_w ? (max_w / ext.width)  : 1.0;
            double sy = ext.height > max_h ? (max_h / ext.height) : 1.0;
            double sc = sx < sy ? sx : sy;
            if (sc < 0.99) {
                cairo_set_font_size(cr, (double)cell_h * 0.88 * sc);
                cairo_glyph_extents(cr, &glyph, 1, &ext);
            }
            glyph.x = ((double)box_w - ext.width)  * 0.5 - ext.x_bearing;
            glyph.y = ((double)box_h - ext.height) * 0.5 - ext.y_bearing;
            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 1.0);
            cairo_show_glyphs(cr, &glyph, 1);
            cairo_surface_flush(surf);

            const uint8_t *src = cairo_image_surface_get_data(surf);
            int stride = cairo_image_surface_get_stride(surf);
            bool any_px = false;
            for (int y = 0; y < box_h; y++) {
                const uint32_t *srow = (const uint32_t *)(src + y * stride);
                for (int x = 0; x < box_w; x++) {
                    uint32_t p = srow[x]; /* premultiplied native ARGB32 */
                    uint8_t a8 = (uint8_t)((p >> 24) & 0xFFu);
                    if (a8 == 0) continue;
                    any_px = true;
                    uint8_t r8 = (uint8_t)((p >> 16) & 0xFFu);
                    uint8_t g8 = (uint8_t)((p >>  8) & 0xFFu);
                    uint8_t b8 = (uint8_t)( p        & 0xFFu);
                    if (a8 < 255) {
                        /* Un-premultiply for straight RGBA shader blending */
                        int ir = (r8 * 255 + a8 / 2) / a8;
                        int ig = (g8 * 255 + a8 / 2) / a8;
                        int ib = (b8 * 255 + a8 / 2) / a8;
                        r8 = (uint8_t)(ir > 255 ? 255 : ir);
                        g8 = (uint8_t)(ig > 255 ? 255 : ig);
                        b8 = (uint8_t)(ib > 255 ? 255 : ib);
                    }
                    int ax = slot_x * cell_w + x;
                    int ay = slot_y * cell_h + y;
                    size_t idx = ((size_t)ay * (size_t)atlas_w + (size_t)ax) * 4u;
                    atlas[idx + 0] = r8;
                    atlas[idx + 1] = g8;
                    atlas[idx + 2] = b8;
                    atlas[idx + 3] = a8;
                }
            }
            cairo_font_face_destroy(cf);
            cairo_destroy(cr);
            cairo_surface_destroy(surf);
            if (any_px) return true;
        } else {
            cairo_font_face_destroy(cf);
            cairo_destroy(cr);
            cairo_surface_destroy(surf);
        }
    }
#endif

    if (FT_Load_Glyph(face, gi, FT_LOAD_COLOR | FT_LOAD_RENDER) != 0) return false;

    FT_Bitmap *bm = &face->glyph->bitmap;
    if (bm->pixel_mode != FT_PIXEL_MODE_BGRA || bm->width == 0 || bm->rows == 0) return false;

    int box_w = cell_w * 2;
    int box_h = cell_h;
    int target = box_h - 1;
    if (target > box_w) target = box_w;
    if (target < 8) target = 8;

    int dst_w = target;
    int dst_h = target;
    if (bm->width > bm->rows) dst_h = (int)((long)target * bm->rows / bm->width);
    else if (bm->rows > bm->width) dst_w = (int)((long)target * bm->width / bm->rows);
    if (dst_w < 1) dst_w = 1;
    if (dst_h < 1) dst_h = 1;

    int off_x = (box_w - dst_w) / 2;
    int off_y = (box_h - dst_h) / 2;

    for (int dy = 0; dy < dst_h; dy++) {
        float sy0 = (float)dy * (float)bm->rows / (float)dst_h;
        float sy1 = (float)(dy + 1) * (float)bm->rows / (float)dst_h;
        int iy0 = (int)floorf(sy0);
        int iy1 = (int)ceilf(sy1);
        if (iy1 > (int)bm->rows) iy1 = (int)bm->rows;
        if (iy1 <= iy0) iy1 = iy0 + 1;

        for (int dx = 0; dx < dst_w; dx++) {
            float sx0 = (float)dx * (float)bm->width / (float)dst_w;
            float sx1 = (float)(dx + 1) * (float)bm->width / (float)dst_w;
            int ix0 = (int)floorf(sx0);
            int ix1 = (int)ceilf(sx1);
            if (ix1 > (int)bm->width) ix1 = (int)bm->width;
            if (ix1 <= ix0) ix1 = ix0 + 1;

            float sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
            for (int sy = iy0; sy < iy1; sy++) {
                const uint8_t *row = bm->buffer + (size_t)sy * (size_t)bm->pitch;
                for (int sx = ix0; sx < ix1; sx++) {
                    /* FreeType FT_PIXEL_MODE_BGRA is premultiplied BGRA */
                    sb += row[sx * 4 + 0];
                    sg += row[sx * 4 + 1];
                    sr += row[sx * 4 + 2];
                    sa += row[sx * 4 + 3];
                    cnt += 1.0f;
                }
            }
            if (cnt <= 0.0f) continue;
            float a = sa / cnt;
            uint8_t r8 = 0, g8 = 0, b8 = 0, a8 = (uint8_t)(a + 0.5f);
            if (a > 1.0f) {
                /* Un-premultiply to straight RGBA for shader mix() */
                float inv = 255.0f / a;
                float fr = (sr / cnt) * inv;
                float fg = (sg / cnt) * inv;
                float fb = (sb / cnt) * inv;
                r8 = (uint8_t)(fr > 255.0f ? 255 : fr + 0.5f);
                g8 = (uint8_t)(fg > 255.0f ? 255 : fg + 0.5f);
                b8 = (uint8_t)(fb > 255.0f ? 255 : fb + 0.5f);
            }
            int ax = slot_x * cell_w + off_x + dx;
            int ay = slot_y * cell_h + off_y + dy;
            size_t idx = ((size_t)ay * (size_t)atlas_w + (size_t)ax) * 4u;
            atlas[idx + 0] = r8;
            atlas[idx + 1] = g8;
            atlas[idx + 2] = b8;
            atlas[idx + 3] = a8;
        }
    }
    return true;
}

static bool render_builtin_emoji(uint32_t cp, uint8_t *atlas,
                                 int atlas_w, int cell_w, int cell_h,
                                 int slot_x, int slot_y) {
    const uint32_t *px = emoji_atlas_find(cp);
    if (!px) return false;
    int box_w = cell_w * 2;
    int target = cell_h < box_w ? cell_h : box_w;
    int off_x = (box_w - target) / 2;
    int off_y = (cell_h - target) / 2;

    for (int dy = 0; dy < target; dy++) {
        int sy = (dy * EMOJI_H) / target;
        for (int dx = 0; dx < target; dx++) {
            int sx = (dx * EMOJI_W) / target;
            uint32_t c = px[sy * EMOJI_W + sx];
            int ax = slot_x * cell_w + off_x + dx;
            int ay = slot_y * cell_h + off_y + dy;
            size_t idx = ((size_t)ay * (size_t)atlas_w + (size_t)ax) * 4u;
            atlas[idx + 0] = (uint8_t)((c >> 16) & 0xFFu);
            atlas[idx + 1] = (uint8_t)((c >>  8) & 0xFFu);
            atlas[idx + 2] = (uint8_t)( c        & 0xFFu);
            atlas[idx + 3] = (uint8_t)((c >> 24) & 0xFFu);
        }
    }
    return true;
}

int main(int argc, char **argv) {
    const char *reg_path    = "/usr/share/fonts/Hack/Hack-Regular.ttf";
    const char *bold_path   = "/usr/share/fonts/Hack/Hack-Bold.ttf";
    const char *italic_path = "/usr/share/fonts/Hack/Hack-Italic.ttf";
    const char *emoji_path  = "/usr/share/fonts/Noto_Color_Emoji/NotoColorEmoji-Regular.ttf";
    const char *out_path    = "assets/hack15.catlas";
    int         px_size     = 15;
    float       gamma_val   = 1.00f;
    bool        with_emoji  = true;
    bool        stem_dark   = true;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--font") == 0 && i + 1 < argc) reg_path = argv[++i];
        else if (strcmp(argv[i], "--bold") == 0 && i + 1 < argc) bold_path = argv[++i];
        else if (strcmp(argv[i], "--italic") == 0 && i + 1 < argc) italic_path = argv[++i];
        else if (strcmp(argv[i], "--emoji-font") == 0 && i + 1 < argc) emoji_path = argv[++i];
        else if (strcmp(argv[i], "--no-emoji") == 0) with_emoji = false;
        else if (strcmp(argv[i], "--no-darken") == 0) stem_dark = false;
        else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) px_size = atoi(argv[++i]);
        else if (strcmp(argv[i], "--gamma") == 0 && i + 1 < argc) gamma_val = (float)atof(argv[++i]);
        else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) out_path = argv[++i];
    }

    FT_Library ft;
    if (FT_Init_FreeType(&ft) != 0) { fprintf(stderr, "FreeType init failed\n"); return 1; }

    FT_Face face_reg = NULL, face_bold = NULL, face_italic = NULL, face_emoji = NULL;
    if (FT_New_Face(ft, reg_path, 0, &face_reg) != 0) {
        fprintf(stderr, "Cannot open regular font: %s\n", reg_path);
        return 1;
    }
    FT_Set_Pixel_Sizes(face_reg, 0, (FT_UInt)px_size);

    bool has_bold = false;
    if (bold_path && bold_path[0] && FT_New_Face(ft, bold_path, 0, &face_bold) == 0) {
        FT_Set_Pixel_Sizes(face_bold, 0, (FT_UInt)px_size);
        has_bold = true;
    }

    bool has_italic = false;
    if (italic_path && italic_path[0] && FT_New_Face(ft, italic_path, 0, &face_italic) == 0) {
        FT_Set_Pixel_Sizes(face_italic, 0, (FT_UInt)px_size);
        has_italic = true;
    }

    if (with_emoji && emoji_path && emoji_path[0] && FT_New_Face(ft, emoji_path, 0, &face_emoji) == 0) {
        if (face_emoji->num_fixed_sizes > 0) {
            FT_Select_Size(face_emoji, 0);
        } else {
            FT_Set_Pixel_Sizes(face_emoji, 0, (FT_UInt)px_size);
        }
    }

    FT_Load_Char(face_reg, 'M', FT_LOAD_DEFAULT);
    int cell_w    = (int)((face_reg->glyph->advance.x + 32) >> 6);
    int ascender  = (int)((face_reg->size->metrics.ascender + 32) >> 6);
    int descender = (int)((-face_reg->size->metrics.descender + 32) >> 6);
    int line_h    = (int)((face_reg->size->metrics.height + 32) >> 6);
    int cell_h    = line_h > (ascender + descender) ? line_h : (ascender + descender);
    if (cell_w < 6) cell_w = px_size / 2 + 1;
    if (cell_h < px_size) cell_h = px_size + 2;
    if (cell_h & 1) cell_h++; /* Even cell height: exact half-blocks (▀/▄) & quadrants with zero 1px mismatch */
    int baseline = ascender + (cell_h - (ascender + descender)) / 2;

    cp_item_t items[4096];
    size_t n_cp = build_codepoint_list(items, 4096, with_emoji, face_emoji);

    int cols = 64;
    size_t max_slots = 0;
    for (size_t i = 0; i < n_cp; i++) {
        if (items[i].is_emoji) {
            if ((max_slots % (size_t)cols) == (size_t)(cols - 1)) max_slots++;
            max_slots += 2;
        } else {
            max_slots += 1;
            if (has_bold && items[i].cp <= 0x17F) max_slots += 1;
            if (has_italic && items[i].cp <= 0x17F) max_slots += 1;
        }
    }

    int rows = (int)((max_slots + (size_t)cols - 1) / (size_t)cols);
    int atlas_w = cols * cell_w;
    int atlas_h = rows * cell_h;
    size_t bpp = with_emoji ? 4u : 1u;
    size_t pixel_bytes = (size_t)atlas_w * (size_t)atlas_h * bpp;

    uint8_t *pixels = calloc(1, pixel_bytes);
    catlas_entry_t *entries = calloc(n_cp, sizeof(catlas_entry_t));
    if (!pixels || !entries) { fprintf(stderr, "OOM\n"); return 1; }

    uint16_t next_slot = 0;
    int emoji_ok = 0;

    for (size_t i = 0; i < n_cp; i++) {
        uint32_t cp = items[i].cp;
        if (items[i].is_emoji && with_emoji) {
            if ((next_slot % cols) == cols - 1) next_slot++;
            uint16_t slot = next_slot;
            bool ok = render_ft_color_emoji(face_emoji, cp, pixels, atlas_w, cell_w, cell_h,
                                            slot % cols, slot / cols);
            if (!ok) {
                ok = render_builtin_emoji(cp, pixels, atlas_w, cell_w, cell_h,
                                          slot % cols, slot / cols);
            }
            if (ok) {
                next_slot += 2;
                entries[i].cp        = cp;
                entries[i].glyph_id  = slot;
                entries[i].bold_id   = (uint16_t)(slot | CATLAS_ENTRY_COLOR | CATLAS_ENTRY_WIDE);
                entries[i].italic_id = slot;
                emoji_ok++;
                continue;
            }
            /* Fallback to monochrome glyph if emoji missing in both sources */
        }

        uint16_t reg_id = next_slot++;
        bool is_box = (cp >= 0x2500 && cp <= 0x259F);
        int reg_dark  = (stem_dark && !is_box && px_size <= 16) ? 10 : 0; /* subtle ~0.16px stem darkening */
        int bold_dark = (stem_dark && !is_box) ? 12 : 0; /* crisp pop on Hack-Bold */
        render_mono_glyph(face_reg, cp, pixels, atlas_w, cell_w, cell_h, baseline,
                          reg_id % cols, reg_id / cols, gamma_val, reg_dark, with_emoji);

        uint16_t bold_id = reg_id;
        if (has_bold && cp <= 0x17F) {
            bold_id = next_slot++;
            render_mono_glyph(face_bold, cp, pixels, atlas_w, cell_w, cell_h, baseline,
                              bold_id % cols, bold_id / cols, gamma_val, bold_dark, with_emoji);
        }

        uint16_t italic_id = reg_id;
        if (has_italic && cp <= 0x17F) {
            italic_id = next_slot++;
            render_mono_glyph(face_italic, cp, pixels, atlas_w, cell_w, cell_h, baseline,
                              italic_id % cols, italic_id / cols, gamma_val, reg_dark, with_emoji);
        }

        entries[i].cp        = cp;
        entries[i].glyph_id  = reg_id;
        entries[i].bold_id   = bold_id;
        entries[i].italic_id = italic_id;
    }

    catlas_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic        = CATLAS_MAGIC;
    hdr.version      = CATLAS_VERSION;
    hdr.cell_w       = (uint16_t)cell_w;
    hdr.cell_h       = (uint16_t)cell_h;
    hdr.baseline     = (uint16_t)baseline;
    hdr.cols         = (uint16_t)cols;
    hdr.rows         = (uint16_t)rows;
    hdr.atlas_w      = (uint16_t)atlas_w;
    hdr.atlas_h      = (uint16_t)atlas_h;
    hdr.flags        = (uint16_t)((has_bold   ? CATLAS_FLAG_BOLD   : 0) |
                                  (with_emoji ? CATLAS_FLAG_RGBA   : 0) |
                                  (has_italic ? CATLAS_FLAG_ITALIC : 0));
    hdr.glyph_count  = (uint32_t)n_cp;
    hdr.pixel_offset = (uint32_t)(sizeof(catlas_header_t) + n_cp * sizeof(catlas_entry_t));
    hdr.pixel_bytes  = (uint32_t)pixel_bytes;

    FILE *f = fopen(out_path, "wb");
    if (!f) { perror("fopen"); return 1; }
    fwrite(&hdr, sizeof(hdr), 1, f);
    fwrite(entries, sizeof(catlas_entry_t), n_cp, f);
    fwrite(pixels, 1, pixel_bytes, f);
    fclose(f);

    printf("Baked %s (v%u): %ux%u cell (px=%d, base=%u), %zu glyphs (%d emojis, bold=%s, italic=%s), %.1f KB\n",
           out_path, hdr.version, hdr.cell_w, hdr.cell_h, px_size, hdr.baseline, n_cp, emoji_ok,
           has_bold ? "yes" : "no", has_italic ? "yes" : "no",
           (double)(hdr.pixel_offset + hdr.pixel_bytes) / 1024.0);

    free(pixels);
    free(entries);
    if (face_emoji)  FT_Done_Face(face_emoji);
    if (face_italic) FT_Done_Face(face_italic);
    if (face_bold)   FT_Done_Face(face_bold);
    FT_Done_Face(face_reg);
    FT_Done_FreeType(ft);
    return 0;
}

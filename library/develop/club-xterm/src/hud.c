#include "xterm.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * Low-level HUD Quad & Atlas-Text Batcher (1 single GPU draw call in Pass 3)
 * ============================================================================ */

static void rgb_to_f(uint32_t c, float *r, float *g, float *b) {
    *r = (float)((c >> 16) & 0xFFu) / 255.0f;
    *g = (float)((c >>  8) & 0xFFu) / 255.0f;
    *b = (float)( c        & 0xFFu) / 255.0f;
}

static void batch_rect(hud_batch_t *b, float x, float y, float w, float h, uint32_t rgb, float a) {
    if (!b || !b->verts || b->count + 6 > b->cap || w <= 0.0f || h <= 0.0f) return;
    float r, g, bl;
    rgb_to_f(rgb, &r, &g, &bl);
    float x1 = x + w, y1 = y + h;
    hud_vert_t q[6] = {
        {x,  y,  -1.0f, -1.0f, r, g, bl, a, 0.0f},
        {x1, y,  -1.0f, -1.0f, r, g, bl, a, 0.0f},
        {x1, y1, -1.0f, -1.0f, r, g, bl, a, 0.0f},
        {x,  y,  -1.0f, -1.0f, r, g, bl, a, 0.0f},
        {x1, y1, -1.0f, -1.0f, r, g, bl, a, 0.0f},
        {x,  y1, -1.0f, -1.0f, r, g, bl, a, 0.0f},
    };
    memcpy(b->verts + b->count, q, sizeof(q));
    b->count += 6;
}

static void batch_border(hud_batch_t *b, float x, float y, float w, float h, uint32_t rgb, float a) {
    batch_rect(b, x, y, w, 1.0f, rgb, a);
    batch_rect(b, x, y + h - 1.0f, w, 1.0f, rgb, a);
    batch_rect(b, x, y, 1.0f, h, rgb, a);
    batch_rect(b, x + w - 1.0f, y, 1.0f, h, rgb, a);
}

static void batch_glyph_slot(hud_batch_t *b, const catlas_t *atlas,
                             float x, float y, uint16_t gid, int width_cells,
                             uint32_t rgb, float a, bool is_color) {
    if (!b || !b->verts || !atlas || b->count + 6 > b->cap) return;
    int cw = atlas->hdr.cell_w;
    int ch = atlas->hdr.cell_h;
    int cols = atlas->hdr.cols;
    float u0 = (float)((gid % cols) * cw);
    float v0 = (float)((gid / cols) * ch);
    float gw = (float)(cw * width_cells);
    float gh = (float)ch;
    float u1 = u0 + gw;
    float v1 = v0 + gh;
    float r, g, bl;
    rgb_to_f(rgb, &r, &g, &bl);
    float mode = is_color ? 2.0f : 1.0f;

    hud_vert_t q[6] = {
        {x,      y,      u0, v0, r, g, bl, a, mode},
        {x + gw, y,      u1, v0, r, g, bl, a, mode},
        {x + gw, y + gh, u1, v1, r, g, bl, a, mode},
        {x,      y,      u0, v0, r, g, bl, a, mode},
        {x + gw, y + gh, u1, v1, r, g, bl, a, mode},
        {x,      y + gh, u0, v1, r, g, bl, a, mode},
    };
    memcpy(b->verts + b->count, q, sizeof(q));
    b->count += 6;
}

static uint32_t decode_utf8_next(const char **p) {
    const uint8_t *s = (const uint8_t *)(*p);
    if (!s || !*s) return 0;
    uint8_t c = s[0];
    if (c < 0x80) { *p += 1; return c; }
    if ((c & 0xE0) == 0xC0 && s[1]) {
        *p += 2;
        return ((uint32_t)(c & 0x1Fu) << 6) | (uint32_t)(s[1] & 0x3Fu);
    }
    if ((c & 0xF0) == 0xE0 && s[1] && s[2]) {
        *p += 3;
        return ((uint32_t)(c & 0x0Fu) << 12) | ((uint32_t)(s[1] & 0x3Fu) << 6) | (uint32_t)(s[2] & 0x3Fu);
    }
    if ((c & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        *p += 4;
        return ((uint32_t)(c & 0x07u) << 18) | ((uint32_t)(s[1] & 0x3Fu) << 12) |
               ((uint32_t)(s[2] & 0x3Fu) << 6) | (uint32_t)(s[3] & 0x3Fu);
    }
    *p += 1;
    return '?';
}

static float batch_text(hud_batch_t *b, const catlas_t *atlas,
                        float x, float y, const char *utf8,
                        uint32_t rgb, float a, bool bold, int mnemonic_idx, uint32_t mn_rgb) {
    if (!utf8 || !atlas) return x;
    int cw = atlas->hdr.cell_w;
    int ch = atlas->hdr.cell_h;
    const char *p = utf8;
    int idx = 0;
    while (*p) {
        uint32_t cp = decode_utf8_next(&p);
        if (cp == 0xFE0Fu || cp == 0xFE0Eu || cp == 0x200Du) continue;
        bool is_col = false, is_wide = false;
        uint16_t gid = atlas_lookup(atlas, cp, bold || (idx == mnemonic_idx), false, &is_col, &is_wide);
        int wcells = is_wide ? 2 : 1;
        uint32_t col = (idx == mnemonic_idx) ? mn_rgb : rgb;
        if (cp > ' ') {
            batch_glyph_slot(b, atlas, x, y, gid, wcells, col, a, is_col);
        }
        if (idx == mnemonic_idx) {
            batch_rect(b, x, y + (float)(ch - 2), (float)(cw * wcells), 1.0f, mn_rgb, a);
        }
        x += (float)(cw * wcells);
        idx++;
    }
    return x;
}

/* ============================================================================
 * Context Menu + Automatic Name-Based Shortcut Assignment
 * ============================================================================ */

static void menu_add(hud_menu_t *m, const char *label, const char *hint,
                     menu_action_t act, bool enabled, bool sep_before) {
    if (m->count >= HUD_MENU_MAX_ITEMS) return;
    hud_menu_item_t *it = &m->items[m->count++];
    memset(it, 0, sizeof(*it));
    it->action       = act;
    it->enabled      = enabled;
    it->sep_before   = sep_before;
    it->mnemonic     = 0;
    it->mnemonic_idx = -1;
    if (hint) snprintf(it->hint, sizeof(it->hint), "%s", hint);

    /* Strip optional explicit '&' marker into mnemonic */
    size_t j = 0;
    for (size_t i = 0; label[i] && j + 1 < sizeof(it->label); i++) {
        if (label[i] == '&' && label[i + 1] && it->mnemonic == 0) {
            char c = label[i + 1];
            if (isalpha((unsigned char)c)) {
                it->mnemonic     = (char)toupper((unsigned char)c);
                it->mnemonic_idx = (int)j;
            }
            continue;
        }
        it->label[j++] = label[i];
    }
    it->label[j] = '\0';
}

static void menu_assign_auto_shortcuts(hud_menu_t *m) {
    if (!CFG_MENU_AUTO_SHORTCUT) return;
    bool used[26];
    memset(used, 0, sizeof(used));

    /* Reserve explicit '&' shortcuts first */
    for (int i = 0; i < m->count; i++) {
        if (m->items[i].enabled && m->items[i].mnemonic >= 'A' && m->items[i].mnemonic <= 'Z') {
            used[m->items[i].mnemonic - 'A'] = true;
        }
    }

    /* Pass 1: First character of label */
    for (int i = 0; i < m->count; i++) {
        hud_menu_item_t *it = &m->items[i];
        if (!it->enabled || it->mnemonic != 0) continue;
        unsigned char c = (unsigned char)it->label[0];
        if (isalpha(c)) {
            int k = toupper(c) - 'A';
            if (!used[k]) {
                used[k] = true;
                it->mnemonic     = (char)('A' + k);
                it->mnemonic_idx = 0;
            }
        }
    }

    /* Pass 2: Initial of any subsequent word */
    for (int i = 0; i < m->count; i++) {
        hud_menu_item_t *it = &m->items[i];
        if (!it->enabled || it->mnemonic != 0) continue;
        for (int p = 1; it->label[p]; p++) {
            if (it->label[p - 1] == ' ' && isalpha((unsigned char)it->label[p])) {
                int k = toupper((unsigned char)it->label[p]) - 'A';
                if (!used[k]) {
                    used[k] = true;
                    it->mnemonic     = (char)('A' + k);
                    it->mnemonic_idx = p;
                    break;
                }
            }
        }
    }

    /* Pass 3: Any remaining unused letter in label */
    for (int i = 0; i < m->count; i++) {
        hud_menu_item_t *it = &m->items[i];
        if (!it->enabled || it->mnemonic != 0) continue;
        for (int p = 0; it->label[p]; p++) {
            if (isalpha((unsigned char)it->label[p])) {
                int k = toupper((unsigned char)it->label[p]) - 'A';
                if (!used[k]) {
                    used[k] = true;
                    it->mnemonic     = (char)('A' + k);
                    it->mnemonic_idx = p;
                    break;
                }
            }
        }
    }
}

static int menu_item_y_offset(const hud_menu_t *m, int idx, int row_h) {
    int y = 6;
    for (int i = 0; i < idx && i < m->count; i++) {
        if (m->items[i].sep_before && i > 0) y += 7;
        y += row_h;
    }
    if (idx < m->count && m->items[idx].sep_before && idx > 0) y += 7;
    return y;
}

void hud_menu_open(hud_menu_t *m, int px, int py, int fb_w, int fb_h,
                   const catlas_t *atlas, bool has_sel, bool scrolled_up,
                   const char *token, bool is_url) {
    memset(m, 0, sizeof(*m));
    m->open      = true;
    m->hover_idx = -1;
    m->ctx_is_url = is_url;
    if (token && token[0]) snprintf(m->ctx_token, sizeof(m->ctx_token), "%s", token);

    bool has_tok = (m->ctx_token[0] != '\0');
    if (has_tok && is_url) {
        menu_add(m, "Open URL", "", ACT_OPEN_URL, true, false);
    }

    if (has_sel) {
        menu_add(m, "Copy", "C-S-C", ACT_COPY, true, has_tok && is_url);
    } else if (has_tok) {
        menu_add(m, is_url ? "Copy URL" : "Copy Word", "", ACT_COPY_TOKEN, true, false);
    } else {
        menu_add(m, "Copy", "C-S-C", ACT_COPY, false, false);
    }
    menu_add(m, "Paste", "C-S-V", ACT_PASTE, true, false);

    menu_add(m, "Find", "C-S-F", ACT_FIND, true, true);
    menu_add(m, "Select All", "", ACT_SELECT_ALL, true, false);
    if (scrolled_up) {
        menu_add(m, "Scroll Bottom", "", ACT_SCROLL_BOTTOM, true, false);
    }
    menu_add(m, "Clear", "", ACT_CLEAR, true, false);

    menu_add(m, "New Window", "C-S-N", ACT_NEW_WINDOW, true, true);
    menu_add(m, "Next BG", "C-S-B", ACT_NEXT_BG, true, false);
    menu_add(m, "Dim +", "C-S-[", ACT_DIM_MORE, true, false);
    menu_add(m, "Dim -", "C-S-]", ACT_DIM_LESS, true, false);
    menu_add(m, "Cycle FX", "C-S-X", ACT_CYCLE_FX, true, false);
    menu_add(m, "Particles", "", ACT_TOGGLE_PARTICLES, true, false);
    menu_add(m, "Zoom In", "C-+", ACT_ZOOM_IN, true, false);
    menu_add(m, "Zoom Out", "C--", ACT_ZOOM_OUT, true, false);
    menu_add(m, "Reset", "", ACT_RESET, true, true);
    menu_add(m, "Save Log", "", ACT_SAVE_LOG, true, false);

    menu_assign_auto_shortcuts(m);

    int cw = atlas ? atlas->hdr.cell_w : 9;
    int ch = atlas ? atlas->hdr.cell_h : 18;
    int row_h = ch + 6;
    int max_chars = 18;
    for (int i = 0; i < m->count; i++) {
        int len = (int)strlen(m->items[i].label) + (int)strlen(m->items[i].hint) + 7;
        if (len > max_chars) max_chars = len;
    }
    m->w = max_chars * cw + 24;
    m->h = menu_item_y_offset(m, m->count, row_h) + 6;

    /* Clamp cleanly inside window bounds */
    m->x = px;
    m->y = py;
    if (m->x + m->w > fb_w - 6) m->x = fb_w - m->w - 6;
    if (m->y + m->h > fb_h - 6) m->y = fb_h - m->h - 6;
    if (m->x < 6) m->x = 6;
    if (m->y < 6) m->y = 6;

    /* Select first enabled item for immediate keyboard nav */
    for (int i = 0; i < m->count; i++) {
        if (m->items[i].enabled) { m->hover_idx = i; break; }
    }
}

void hud_menu_close(hud_menu_t *m) {
    if (m) m->open = false;
}

bool hud_menu_hit_test(hud_menu_t *m, int px, int py, int cell_h, int *out_idx) {
    if (out_idx) *out_idx = -1;
    if (!m || !m->open) return false;
    if (px < m->x || px >= m->x + m->w || py < m->y || py >= m->y + m->h) return false;

    int row_h = cell_h + 6;
    int ry = py - m->y;
    for (int i = 0; i < m->count; i++) {
        int iy = menu_item_y_offset(m, i, row_h);
        if (ry >= iy && ry < iy + row_h) {
            if (m->items[i].enabled) {
                m->hover_idx = i;
                if (out_idx) *out_idx = i;
            }
            return true;
        }
    }
    return true;
}

menu_action_t hud_menu_key(hud_menu_t *m, uint32_t keysym_ascii, bool up, bool down, bool enter, bool esc) {
    if (!m || !m->open) return ACT_NONE;
    if (esc) { m->open = false; return ACT_NONE; }

    if (up || down) {
        int dir = up ? -1 : 1;
        for (int step = 0; step < m->count; step++) {
            int next = (m->hover_idx + dir + m->count) % m->count;
            m->hover_idx = next;
            if (m->items[next].enabled) break;
        }
        return ACT_NONE;
    }

    if (enter) {
        if (m->hover_idx >= 0 && m->hover_idx < m->count && m->items[m->hover_idx].enabled) {
            menu_action_t act = m->items[m->hover_idx].action;
            m->open = false;
            return act;
        }
        m->open = false;
        return ACT_NONE;
    }

    if (keysym_ascii >= 'a' && keysym_ascii <= 'z') keysym_ascii -= ('a' - 'A');
    if (keysym_ascii >= 'A' && keysym_ascii <= 'Z') {
        for (int i = 0; i < m->count; i++) {
            if (m->items[i].enabled && m->items[i].mnemonic == (char)keysym_ascii) {
                menu_action_t act = m->items[i].action;
                m->open = false;
                return act;
            }
        }
    }
    return ACT_NONE;
}

void hud_toast_push(hud_toast_t *t, const char *msg, uint32_t col, uint64_t now_ms) {
    if (!t || !msg) return;
    snprintf(t->msg, sizeof(t->msg), "%s", msg);
    t->col      = col ? col : CFG_COL_ACCENT;
    t->until_ms = now_ms + 2200u;
}

/* ============================================================================
 * GPU Typing Particles (zero CPU blitting, batched directly in Pass 3)
 * ============================================================================ */

static uint32_t xorshift32(uint32_t *s) {
    uint32_t x = *s;
    if (x == 0) x = 0xCAFEBABEu;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *s = x;
    return x;
}

static float rng_f(uint32_t *s, float lo, float hi) {
    return lo + (hi - lo) * ((float)(xorshift32(s) & 0xFFFFu) / 65535.0f);
}

void fx_parts_init(fx_parts_t *fp) {
    memset(fp, 0, sizeof(*fp));
    fp->rng = 0x2468ACE1u;
}

static fx_part_t *alloc_part(fx_parts_t *fp) {
    for (int i = 0; i < FX_MAX_PARTS; i++) {
        if (!fp->parts[i].active) return &fp->parts[i];
    }
    int oldest = 0;
    for (int i = 1; i < FX_MAX_PARTS; i++) {
        if (fp->parts[i].life_ms < fp->parts[oldest].life_ms) oldest = i;
    }
    return &fp->parts[oldest];
}

void fx_parts_spawn_key(fx_parts_t *fp, float px, float py, uint32_t col, int count) {
    if (!fp) return;
    static const uint32_t cols[4] = { CFG_COL_ACCENT, CFG_COL_FG, CFG_COL_GOLD, CFG_COL_OK };
    for (int i = 0; i < count; i++) {
        fx_part_t *p = alloc_part(fp);
        p->active      = true;
        p->x           = px + rng_f(&fp->rng, -2.0f, 4.0f);
        p->y           = py + rng_f(&fp->rng, 0.0f, 8.0f);
        p->vx          = rng_f(&fp->rng, -95.0f, 125.0f);
        p->vy          = rng_f(&fp->rng, -150.0f, -55.0f);
        p->grav        = 260.0f;
        p->size        = rng_f(&fp->rng, 2.0f, 4.0f);
        p->col         = (i == 0 && col) ? col : cols[xorshift32(&fp->rng) & 3u];
        p->max_life_ms = 340 + (int)(xorshift32(&fp->rng) % 200u);
        p->life_ms     = p->max_life_ms;
    }
    fp->any_active = true;
}

void fx_parts_spawn_enter(fx_parts_t *fp, float px, float py) {
    fx_parts_spawn_key(fp, px, py, CFG_COL_GOLD, 11);
}

void fx_parts_update(fx_parts_t *fp, uint64_t now_ms) {
    if (!fp) return;
    if (!fp->any_active) {
        fp->last_ms = now_ms;
        return;
    }
    if (fp->last_ms == 0 || now_ms <= fp->last_ms) {
        fp->last_ms = now_ms;
        return;
    }
    uint64_t dt_ms = now_ms - fp->last_ms;
    fp->last_ms = now_ms;
    if (dt_ms > 50u) dt_ms = 50u;
    float dt = (float)dt_ms / 1000.0f;

    bool any = false;
    for (int i = 0; i < FX_MAX_PARTS; i++) {
        fx_part_t *p = &fp->parts[i];
        if (!p->active) continue;
        p->life_ms -= (int)dt_ms;
        if (p->life_ms <= 0) { p->active = false; continue; }
        p->vy += p->grav * dt;
        p->x  += p->vx * dt;
        p->y  += p->vy * dt;
        any = true;
    }
    fp->any_active = any;
}

/* ============================================================================
 * Selection Frame + Live Counter Tab ("Solapa")
 * ============================================================================ */

static void batch_corner_tl(hud_batch_t *b, float x, float y, float arm, uint32_t rgb, float a) {
    batch_rect(b, x, y, arm, 2.0f, rgb, a);
    batch_rect(b, x, y + 2.0f, 2.0f, arm - 2.0f, rgb, a);
}

static void batch_corner_tr(hud_batch_t *b, float x1, float y, float arm, uint32_t rgb, float a) {
    batch_rect(b, x1 - arm, y, arm, 2.0f, rgb, a);
    batch_rect(b, x1 - 2.0f, y + 2.0f, 2.0f, arm - 2.0f, rgb, a);
}

static void batch_corner_bl(hud_batch_t *b, float x, float y1, float arm, uint32_t rgb, float a) {
    batch_rect(b, x, y1 - 2.0f, arm, 2.0f, rgb, a);
    batch_rect(b, x, y1 - arm, 2.0f, arm - 2.0f, rgb, a);
}

static void batch_corner_br(hud_batch_t *b, float x1, float y1, float arm, uint32_t rgb, float a) {
    batch_rect(b, x1 - arm, y1 - 2.0f, arm, 2.0f, rgb, a);
    batch_rect(b, x1 - 2.0f, y1 - arm, 2.0f, arm - 2.0f, rgb, a);
}

static void hud_draw_selection(hud_batch_t *b, const catlas_t *atlas,
                               int fb_w, int fb_h, int pad_x, int pad_y,
                               int rows, const vt_sel_info_t *sel) {
    if (!sel || !sel->active || sel->term_cols <= 0 || rows <= 0) return;

    int vis_y0 = sel->sy0 < 0 ? 0 : sel->sy0;
    int vis_y1 = sel->sy1 >= rows ? (rows - 1) : sel->sy1;
    if (vis_y0 > vis_y1) return;

    int cw = atlas->hdr.cell_w;
    int ch = atlas->hdr.cell_h;
    bool is_rect = (sel->mode == SEL_RECT);
    uint32_t accent = is_rect ? CFG_COL_GOLD : CFG_COL_ACCENT;
    float border_a  = sel->dragging ? 0.90f : 0.65f;
    float corner_a  = sel->dragging ? 1.00f : 0.88f;
    float wash_a    = is_rect ? (sel->dragging ? 0.11f : 0.06f) : (sel->dragging ? 0.06f : 0.03f);

    bool top_vis = (sel->sy0 >= 0);
    bool bot_vis = (sel->sy1 < rows);

    float gx0 = (float)pad_x;
    float gx1 = (float)(pad_x + sel->term_cols * cw);
    float tab_anchor_x = gx0 - 1.0f;
    float tab_top_y    = (float)(pad_y + vis_y0 * ch) - 1.0f;
    float tab_bot_y    = (float)(pad_y + (vis_y1 + 1) * ch) + 1.0f;

    if (is_rect || vis_y0 == vis_y1) {
        int c0 = (is_rect || vis_y0 == sel->sy0) ? sel->x0 : 0;
        int c1 = (is_rect || vis_y0 == sel->sy1) ? sel->x1 : (sel->term_cols - 1);
        float rx = (float)(pad_x + c0 * cw);
        float ry = (float)(pad_y + vis_y0 * ch);
        float rw = (float)((c1 - c0 + 1) * cw);
        float rh = (float)((vis_y1 - vis_y0 + 1) * ch);

        /* Subtle inner tint wash */
        batch_rect(b, rx, ry, rw, rh, accent, wash_a);

        /* Outset 1px frame */
        float fx = rx - 1.0f, fy = ry - 1.0f, fw = rw + 2.0f, fh = rh + 2.0f;
        if (top_vis) batch_rect(b, fx, fy, fw, 1.0f, accent, border_a);
        if (bot_vis) batch_rect(b, fx, fy + fh - 1.0f, fw, 1.0f, accent, border_a);
        batch_rect(b, fx, fy, 1.0f, fh, accent, border_a);
        batch_rect(b, fx + fw - 1.0f, fy, 1.0f, fh, accent, border_a);

        /* Precision corner L-brackets */
        float arm = 6.0f;
        if (fw * 0.4f < arm) arm = fw * 0.4f;
        if (fh * 0.4f < arm) arm = fh * 0.4f;
        if (arm >= 3.0f) {
            if (top_vis) {
                batch_corner_tl(b, fx, fy, arm, accent, corner_a);
                batch_corner_tr(b, fx + fw, fy, arm, accent, corner_a);
            }
            if (bot_vis) {
                batch_corner_bl(b, fx, fy + fh, arm, accent, corner_a);
                batch_corner_br(b, fx + fw, fy + fh, arm, accent, corner_a);
            }
        }

        tab_anchor_x = fx;
        tab_top_y    = fy;
        tab_bot_y    = fy + fh;
    } else if (sel->sy1 == sel->sy0 + 1 && sel->x1 < sel->x0) {
        /* Disjoint 2-row linear selection: two clean framed spans */
        float rx0 = (float)(pad_x + sel->x0 * cw);
        float ry0 = (float)(pad_y + sel->sy0 * ch);
        float rw0 = gx1 - rx0;
        batch_rect(b, rx0, ry0, rw0, (float)ch, accent, wash_a);
        batch_border(b, rx0 - 1.0f, ry0 - 1.0f, rw0 + 2.0f, (float)ch + 2.0f, accent, border_a);
        batch_corner_tl(b, rx0 - 1.0f, ry0 - 1.0f, 5.0f, accent, corner_a);

        float rx1 = gx0;
        float ry1 = (float)(pad_y + sel->sy1 * ch);
        float rw1 = (float)((sel->x1 + 1) * cw);
        batch_rect(b, rx1, ry1, rw1, (float)ch, accent, wash_a);
        batch_border(b, rx1 - 1.0f, ry1 - 1.0f, rw1 + 2.0f, (float)ch + 2.0f, accent, border_a);
        batch_corner_br(b, rx1 + rw1 + 1.0f, ry1 + (float)ch + 1.0f, 5.0f, accent, corner_a);

        tab_anchor_x = rx0 - 1.0f;
        tab_top_y    = ry0 - 1.0f;
        tab_bot_y    = ry1 + (float)ch + 1.0f;
    } else {
        /* Contiguous multi-line linear selection polygon */
        float sx_start = (vis_y0 == sel->sy0) ? (float)(pad_x + sel->x0 * cw) : gx0;
        float sx_end   = (vis_y1 == sel->sy1) ? (float)(pad_x + (sel->x1 + 1) * cw) : gx1;
        float top_y    = (float)(pad_y + vis_y0 * ch);
        float bot_y    = (float)(pad_y + (vis_y1 + 1) * ch);
        float row0_bot = (float)(pad_y + (vis_y0 + 1) * ch);
        float row1_top = (float)(pad_y + vis_y1 * ch);

        /* Subtle inner tint wash on selected spans */
        batch_rect(b, sx_start, top_y, gx1 - sx_start, (float)ch, accent, wash_a);
        if (vis_y1 > vis_y0 + 1) {
            batch_rect(b, gx0, row0_bot, gx1 - gx0, row1_top - row0_bot, accent, wash_a);
        }
        batch_rect(b, gx0, row1_top, sx_end - gx0, (float)ch, accent, wash_a);

        /* Exact outset contour polygon */
        if (top_vis) {
            batch_rect(b, sx_start - 1.0f, top_y - 1.0f, (gx1 + 1.0f) - (sx_start - 1.0f), 1.0f, accent, border_a);
        }
        if (sx_start > gx0) {
            batch_rect(b, sx_start - 1.0f, top_y - 1.0f, 1.0f, row0_bot - (top_y - 1.0f), accent, border_a);
            batch_rect(b, gx0 - 1.0f, row0_bot - 1.0f, sx_start - (gx0 - 1.0f), 1.0f, accent, border_a);
            batch_rect(b, gx0 - 1.0f, row0_bot - 1.0f, 1.0f, (bot_y + 1.0f) - (row0_bot - 1.0f), accent, border_a);
        } else {
            batch_rect(b, gx0 - 1.0f, top_y - 1.0f, 1.0f, (bot_y + 1.0f) - (top_y - 1.0f), accent, border_a);
        }

        if (bot_vis) {
            batch_rect(b, gx0 - 1.0f, bot_y, (sx_end + 1.0f) - (gx0 - 1.0f), 1.0f, accent, border_a);
        }
        if (sx_end < gx1) {
            batch_rect(b, gx1, top_y - 1.0f, 1.0f, (row1_top + 1.0f) - (top_y - 1.0f), accent, border_a);
            batch_rect(b, sx_end, row1_top, (gx1 + 1.0f) - sx_end, 1.0f, accent, border_a);
            batch_rect(b, sx_end, row1_top, 1.0f, (bot_y + 1.0f) - row1_top, accent, border_a);
        } else {
            batch_rect(b, gx1, top_y - 1.0f, 1.0f, (bot_y + 1.0f) - (top_y - 1.0f), accent, border_a);
        }

        if (top_vis) batch_corner_tl(b, sx_start - 1.0f, top_y - 1.0f, 6.0f, accent, corner_a);
        if (bot_vis) batch_corner_br(b, sx_end + 1.0f, bot_y + 1.0f, 6.0f, accent, corner_a);

        tab_anchor_x = sx_start - 1.0f;
        tab_top_y    = top_y - 1.0f;
        tab_bot_y    = bot_y + 1.0f;
    }

    /* ── Attached Solapa (Counter Tab) ── */
    char tag[24] = "";
    char sub[24] = "";
    char cnt[24] = "";
    snprintf(cnt, sizeof(cnt), "%d ch", sel->chars);
    if (is_rect) {
        snprintf(tag, sizeof(tag), "RECT ");
        snprintf(sub, sizeof(sub), "%dx%d | ", sel->lines, sel->cols_span);
    } else if (sel->lines > 1) {
        snprintf(sub, sizeof(sub), "%dL | ", sel->lines);
    } else if (sel->mode == SEL_WORD) {
        snprintf(tag, sizeof(tag), "WORD ");
        snprintf(sub, sizeof(sub), "| ");
    } else if (sel->mode == SEL_LINE) {
        snprintf(tag, sizeof(tag), "LINE ");
        snprintf(sub, sizeof(sub), "| ");
    }

    int text_len = (int)strlen(tag) + (int)strlen(sub) + (int)strlen(cnt);
    float tab_w = (float)(text_len * cw) + 18.0f;
    float tab_h = (float)ch + 4.0f;

    float tx = tab_anchor_x;
    float ty = 0.0f;
    int attach_side = 0; /* 1 = fused above top edge, -1 = fused below bottom edge, 0 = floating */

    if (tab_top_y - tab_h >= 2.0f) {
        ty = tab_top_y - tab_h;
        attach_side = 1;
    } else if (tab_bot_y + tab_h <= (float)fb_h - 2.0f) {
        ty = tab_bot_y;
        attach_side = -1;
    } else {
        tx = (float)fb_w - tab_w - 10.0f;
        ty = 6.0f;
        attach_side = 0;
    }

    if (tx + tab_w > (float)fb_w - 4.0f) tx = (float)fb_w - tab_w - 4.0f;
    if (tx < 4.0f) tx = 4.0f;

    float tab_a = sel->dragging ? 0.96f : 0.90f;
    /* Drop shadow + dark slate body */
    batch_rect(b, tx + 2.0f, ty + 2.0f, tab_w, tab_h, 0x000000u, 0.45f * tab_a);
    batch_rect(b, tx, ty, tab_w, tab_h, CFG_COL_PANEL_BG, tab_a);

    /* Crisp tab borders fused with the selection frame */
    if (attach_side == 1) {
        batch_rect(b, tx, ty, tab_w, 2.0f, accent, corner_a);
        batch_rect(b, tx, ty, 1.0f, tab_h + 1.0f, accent, border_a);
        batch_rect(b, tx + tab_w - 1.0f, ty, 1.0f, tab_h + 1.0f, accent, border_a);
        batch_rect(b, tx, ty + tab_h, tab_w, 1.0f, accent, border_a);
    } else if (attach_side == -1) {
        batch_rect(b, tx, ty - 1.0f, tab_w, 1.0f, accent, border_a);
        batch_rect(b, tx, ty + tab_h - 2.0f, tab_w, 2.0f, accent, corner_a);
        batch_rect(b, tx, ty - 1.0f, 1.0f, tab_h + 1.0f, accent, border_a);
        batch_rect(b, tx + tab_w - 1.0f, ty - 1.0f, 1.0f, tab_h + 1.0f, accent, border_a);
    } else {
        batch_border(b, tx, ty, tab_w, tab_h, accent, border_a);
    }

    /* Inner left accent indicator bar */
    batch_rect(b, tx + 4.0f, ty + 4.0f, 2.0f, tab_h - 8.0f, accent, corner_a);

    /* Formatted counter text */
    float cx = tx + 10.0f;
    float cy = ty + 2.0f;
    if (tag[0]) cx = batch_text(b, atlas, cx, cy, tag, accent, 1.0f, true, -1, 0);
    if (sub[0]) cx = batch_text(b, atlas, cx, cy, sub, CFG_COL_MUTED, 1.0f, false, -1, 0);
    (void)batch_text(b, atlas, cx, cy, cnt, CFG_COL_FG_BOLD, 1.0f, true, -1, 0);
}

/* ============================================================================
 * Build Complete Pass-3 Overlay Batch (Particles, Selection, Scrollbar, Search, Menu, Toast)
 * ============================================================================ */

void hud_build_overlay(hud_batch_t *b, const catlas_t *atlas,
                       int fb_w, int fb_h, int pad_x, int pad_y,
                       int rows, int view_offset, int sb_count, float scroll_vis,
                       float bell_alpha,
                       const fx_parts_t *parts,
                       const vt_sel_info_t *sel,
                       const hud_menu_t *menu, const hud_search_t *search,
                       int search_cur, int search_tot,
                       const hud_toast_t *toast, uint64_t now_ms) {
    if (!b || !atlas) return;
    b->count = 0;
    int cw = atlas->hdr.cell_w;
    int ch = atlas->hdr.cell_h;

    /* Visual Bell: subtle glowing rim around window edges (zero jarring beep) */
    if (bell_alpha > 0.01f) {
        float a = bell_alpha * 0.75f;
        batch_rect(b, 0.0f, 0.0f, (float)fb_w, 3.0f, CFG_COL_ACCENT, a);
        batch_rect(b, 0.0f, (float)(fb_h - 3), (float)fb_w, 3.0f, CFG_COL_ACCENT, a);
        batch_rect(b, 0.0f, 0.0f, 3.0f, (float)fb_h, CFG_COL_ACCENT, a);
        batch_rect(b, (float)(fb_w - 3), 0.0f, 3.0f, (float)fb_h, CFG_COL_ACCENT, a);
    }

    /* 0. GPU Typing Particles (behind menus, above terminal text) */
    if (parts && parts->any_active) {
        for (int i = 0; i < FX_MAX_PARTS; i++) {
            const fx_part_t *p = &parts->parts[i];
            if (!p->active || p->max_life_ms <= 0) continue;
            float t = (float)p->life_ms / (float)p->max_life_ms;
            float sz = p->size * (0.45f + 0.55f * t);
            /* Subtle soft halo + crisp core */
            batch_rect(b, p->x - sz * 0.5f, p->y - sz * 0.5f, sz * 2.0f, sz * 2.0f, p->col, t * 0.28f);
            batch_rect(b, p->x, p->y, sz, sz, p->col, t * 0.95f);
        }
    }

    /* 0.5. Selection Frame + Live Counter Solapa (above text, below menus/search) */
    if (sel && sel->active) {
        hud_draw_selection(b, atlas, fb_w, fb_h, pad_x, pad_y, rows, sel);
    }

    /* 1. Minimal right-edge scrollbar & +N LINES pill */
    if (sb_count > 0 && (view_offset > 0 || scroll_vis > 0.01f)) {
        float alpha = (view_offset > 0) ? 0.85f : (scroll_vis * 0.65f);
        float track_h = (float)(fb_h - pad_y * 2);
        float total_lines = (float)(sb_count + rows);
        float thumb_h = track_h * ((float)rows / total_lines);
        if (thumb_h < 22.0f) thumb_h = 22.0f;
        float pos_frac = 1.0f - ((float)view_offset / (float)sb_count);
        float thumb_y = (float)pad_y + pos_frac * (track_h - thumb_h);
        float bx = (float)(fb_w - 6);
        batch_rect(b, bx, (float)pad_y, 3.0f, track_h, 0x3A4B6Eu, alpha * 0.30f);
        batch_rect(b, bx, thumb_y, 3.0f, thumb_h, CFG_COL_ACCENT, alpha);

        if (view_offset > 0) {
            char pill[32];
            snprintf(pill, sizeof(pill), "+%d LINES", view_offset);
            int pw = (int)strlen(pill) * cw + 14;
            int ph = ch + 6;
            float px = (float)(fb_w - pw - 14);
            float py = (float)(fb_h - ph - 10);
            batch_rect(b, px, py, (float)pw, (float)ph, CFG_COL_PANEL_BG, 0.92f);
            batch_border(b, px, py, (float)pw, (float)ph, CFG_COL_GOLD, 0.85f);
            batch_text(b, atlas, px + 7.0f, py + 3.0f, pill, CFG_COL_GOLD, 1.0f, true, -1, 0);
        }
    }

    /* 2. Floating Incremental Search Bar (top-right) */
    if (search && search->active) {
        char count_str[24];
        if (search->len == 0) snprintf(count_str, sizeof(count_str), "type...");
        else if (search_tot == 0) snprintf(count_str, sizeof(count_str), "0/0");
        else snprintf(count_str, sizeof(count_str), "%d/%d", search_cur, search_tot);

        int bar_w = 34 * cw + 24;
        if (bar_w > fb_w - 20) bar_w = fb_w - 20;
        int bar_h = ch + 10;
        float bx = (float)(fb_w - bar_w - 12);
        float by = 10.0f;

        batch_rect(b, bx + 3.0f, by + 3.0f, (float)bar_w, (float)bar_h, 0x000000u, 0.55f);
        batch_rect(b, bx, by, (float)bar_w, (float)bar_h, CFG_COL_PANEL_BG, 0.96f);
        batch_border(b, bx, by, (float)bar_w, (float)bar_h, CFG_COL_ACCENT, 0.95f);

        float tx = batch_text(b, atlas, bx + 8.0f, by + 5.0f, "Find: ", CFG_COL_ACCENT, 1.0f, true, -1, 0);
        tx = batch_text(b, atlas, tx, by + 5.0f, search->query, CFG_COL_FG, 1.0f, false, -1, 0);
        batch_rect(b, tx, by + 5.0f, 2.0f, (float)ch, CFG_COL_GOLD, 1.0f);

        float cx = bx + (float)bar_w - (float)((int)strlen(count_str) * cw + 10);
        uint32_t ccol = (search->len > 0 && search_tot == 0) ? CFG_COL_ERR : CFG_COL_GOLD;
        batch_text(b, atlas, cx, by + 5.0f, count_str, ccol, 1.0f, true, -1, 0);
    }

    /* 3. Transient Toast Pill (bottom-left) */
    if (toast && toast->msg[0] && now_ms < toast->until_ms) {
        uint64_t rem = toast->until_ms - now_ms;
        float alpha = (rem < 400u) ? ((float)rem / 400.0f) : 1.0f;
        int tw = (int)strlen(toast->msg) * cw + 18;
        int th = ch + 8;
        float tx = (float)pad_x + 4.0f;
        float ty = (float)(fb_h - th - pad_y - 4);
        batch_rect(b, tx + 2.0f, ty + 2.0f, (float)tw, (float)th, 0x000000u, 0.45f * alpha);
        batch_rect(b, tx, ty, (float)tw, (float)th, CFG_COL_PANEL_BG, 0.94f * alpha);
        batch_border(b, tx, ty, (float)tw, (float)th, toast->col, 0.9f * alpha);
        batch_text(b, atlas, tx + 9.0f, ty + 4.0f, toast->msg, CFG_COL_FG, alpha, false, -1, 0);
    }

    /* 4. Custom GPU HUD Context Menu */
    if (menu && menu->open) {
        float mx = (float)menu->x;
        float my = (float)menu->y;
        float mw = (float)menu->w;
        float mh = (float)menu->h;
        int row_h = ch + 6;

        /* Drop shadow + panel + crisp accent border */
        batch_rect(b, mx + 4.0f, my + 4.0f, mw, mh, 0x000000u, 0.55f);
        batch_rect(b, mx, my, mw, mh, CFG_COL_PANEL_BG, 0.96f);
        batch_border(b, mx, my, mw, mh, CFG_COL_PANEL_BORDER, 0.90f);

        for (int i = 0; i < menu->count; i++) {
            const hud_menu_item_t *it = &menu->items[i];
            float iy = my + (float)menu_item_y_offset(menu, i, row_h);

            if (it->sep_before && i > 0) {
                batch_rect(b, mx + 8.0f, iy - 4.0f, mw - 16.0f, 1.0f, 0x2A3856u, 0.90f);
            }

            bool hov = (i == menu->hover_idx && it->enabled);
            if (hov) {
                batch_rect(b, mx + 3.0f, iy, mw - 6.0f, (float)row_h, CFG_COL_PANEL_HOVER, 0.98f);
                batch_rect(b, mx + 3.0f, iy, 2.0f, (float)row_h, CFG_COL_ACCENT, 1.0f);
            }

            uint32_t fg = !it->enabled ? CFG_COL_MUTED : (hov ? 0xFFFFFFu : CFG_COL_FG);
            uint32_t mn = !it->enabled ? CFG_COL_MUTED : CFG_COL_GOLD;

            batch_text(b, atlas, mx + 12.0f, iy + 3.0f, it->label, fg, 1.0f, hov,
                       it->enabled ? it->mnemonic_idx : -1, mn);

            /* Right-aligned [Key] mnemonic badge + optional global hotkey hint */
            float rx = mx + mw - 10.0f;
            if (it->enabled && it->mnemonic) {
                char badge[4] = { '[', it->mnemonic, ']', '\0' };
                rx -= (float)(3 * cw);
                batch_text(b, atlas, rx, iy + 3.0f, badge, hov ? CFG_COL_GOLD : CFG_COL_ACCENT, 0.95f, true, -1, 0);
                rx -= (float)cw;
            }
            if (it->hint[0]) {
                int hlen = (int)strlen(it->hint);
                rx -= (float)(hlen * cw);
                batch_text(b, atlas, rx, iy + 3.0f, it->hint, CFG_COL_MUTED, 0.85f, false, -1, 0);
            }
        }
    }
}

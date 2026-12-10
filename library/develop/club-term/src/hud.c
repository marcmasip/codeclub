#define _POSIX_C_SOURCE 200809L
#include "term.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define OUTER_PAD     8
#define HUD_TOP_H    54
#define FRAME_BORDER  6
#define INNER_PAD     6

rect_t hud_term_frame_rect(int fb_w, int fb_h, hud_mode_t mode) {
    int top = OUTER_PAD;
    if (mode == HUD_TOP) top += HUD_TOP_H + 10;
    rect_t r = {
        .x = OUTER_PAD,
        .y = top,
        .w = fb_w - OUTER_PAD * 2,
        .h = fb_h - top - OUTER_PAD
    };
    if (r.w < 64) r.w = 64;
    if (r.h < 48) r.h = 48;
    return r;
}

rect_t hud_term_inner_rect(int fb_w, int fb_h, hud_mode_t mode) {
    rect_t fr = hud_term_frame_rect(fb_w, fb_h, mode);
    int pad_x = FRAME_BORDER + INNER_PAD;
    int pad_top = FRAME_BORDER + 10;
    int pad_bot = FRAME_BORDER + INNER_PAD;
    rect_t in = {
        .x = fr.x + pad_x,
        .y = fr.y + pad_top,
        .w = fr.w - pad_x * 2,
        .h = fr.h - pad_top - pad_bot
    };
    if (in.w < CELL_W * 10) in.w = CELL_W * 10;
    if (in.h < CELL_H * 4)  in.h = CELL_H * 4;
    return in;
}

static uint32_t sev_color(led_state_t st) {
    switch (st) {
        case LED_OK:   return COL_OK;
        case LED_WARN: return COL_WARN;
        case LED_FAIL: return COL_FAIL;
        default:       return COL_MUTED;
    }
}

static void draw_led_labeled(surface_t *s, int x, int y, const char *lbl, led_state_t st, bool pulse) {
    gfx_draw_led(s, x + 7, y, st, pulse);
    gfx_draw_text(s, x, y + 11, lbl, (st == LED_FAIL) ? COL_FAIL : (st == LED_WARN ? COL_WARN : COL_MUTED), 0, false, false);
}

static void draw_kpi_spark(surface_t *s, int x, int y, const char *lbl, const char *val,
                           const uint8_t *hist, int head, int count, uint32_t col) {
    gfx_draw_text(s, x, y, lbl, COL_MUTED, 0, false, true);
    gfx_draw_text(s, x + 32, y, val, COL_TEXT, 0, false, false);
    gfx_draw_sparkline(s, x, y + 17, 68, 16, hist, head, count, col);
}

static void draw_kpi_pill(surface_t *s, int x, int y, const char *lbl, const char *val, int pct, uint32_t col) {
    gfx_draw_text(s, x, y, lbl, COL_MUTED, 0, false, true);
    gfx_draw_text(s, x + 32, y, val, COL_TEXT, 0, false, false);
    gfx_draw_gauge(s, x, y + 19, 68, 12, pct, col);
}

static void draw_top_hud(surface_t *s, const diag_data_t *d, uint64_t now_ms) {
    rect_t bar = { OUTER_PAD, OUTER_PAD, s->w - OUTER_PAD * 2, HUD_TOP_H };
    bool pulse = ((now_ms / 500) & 1) == 0;
    uint32_t accent = (d->led_sys == LED_FAIL) ? COL_FAIL :
                      (d->led_sys == LED_WARN) ? COL_WARN : COL_ACCENT;

    gfx_draw_frame(s, bar, COL_PANEL_BG, accent, NULL, 0);

    int x = bar.x + 12;
    int y = bar.y + 8;

    /* Left: System icon + host/kernel badge */
    gfx_draw_emoji(s, x, y + 3, 0x1F5A5u, COL_PANEL_BG, false); /* 🖥️ */
    gfx_draw_text(s, x + 22, y + 1, d->host[0] ? d->host : "codeclub", COL_TEXT, 0, false, true);
    char sub[40];
    snprintf(sub, sizeof(sub), "%.18s", d->kernel[0] ? d->kernel : "linux");
    gfx_draw_text(s, x + 22, y + 20, sub, COL_MUTED, 0, false, false);
    x += 174;

    gfx_vline(s, x, bar.y + 8, bar.h - 16, COL_FRAME_MID);
    x += 10;

    /* Center-left: 8 Subsystem pixel LEDs (coordinated with club-diag) */
    if (x + 240 < bar.x + bar.w - 100) {
        const struct { const char *lbl; led_state_t st; } leds[8] = {
            {"SYS", d->led_sys},
            {"CPU", d->led_cpu},
            {"MEM", d->led_mem},
            {"TMP", d->led_tmp},
            {"FAN", d->led_fan},
            {"DSK", d->led_dsk},
            {"CLK", d->led_clk},
            {"GPU", d->led_gpu},
        };
        for (int i = 0; i < 8; i++) {
            draw_led_labeled(s, x + i * 29, y + 5, leds[i].lbl, leds[i].st, pulse);
        }
        x += 8 * 29 + 6;
        gfx_vline(s, x, bar.y + 8, bar.h - 16, COL_FRAME_MID);
        x += 10;
    }

    /* Center-right: Live Sparklines (CPU & TMP) + Segmented Gauges (RAM & DSK) */
    char vbuf[16];
    int ram_used_pct = d->valid ? (100 - d->ram_avail_pct) : 0;
    int dsk_used_pct = d->valid ? (100 - d->root_free_pct) : 0;

    if (x + 74 < bar.x + bar.w - 100) {
        snprintf(vbuf, sizeof(vbuf), "%3d%%", d->cpu_pct);
        draw_kpi_spark(s, x, y + 2, "CPU", vbuf, d->hist_cpu, d->hist_head, d->hist_count, sev_color(d->led_cpu));
        x += 78;
    }
    if (x + 74 < bar.x + bar.w - 100 && d->temp_max_c > -99.0) {
        snprintf(vbuf, sizeof(vbuf), "%2.0fC", d->temp_max_c);
        draw_kpi_spark(s, x, y + 2, "TMP", vbuf, d->hist_tmp, d->hist_head, d->hist_count, sev_color(d->led_tmp));
        x += 78;
    }
    if (x + 74 < bar.x + bar.w - 100) {
        snprintf(vbuf, sizeof(vbuf), "%3d%%", ram_used_pct);
        draw_kpi_pill(s, x, y + 2, "RAM", vbuf, ram_used_pct, sev_color(d->led_mem));
        x += 78;
    }
    if (x + 74 < bar.x + bar.w - 100) {
        snprintf(vbuf, sizeof(vbuf), "%3d%%", dsk_used_pct);
        draw_kpi_pill(s, x, y + 2, "DSK", vbuf, dsk_used_pct, sev_color(d->led_dsk));
        x += 78;
    }

    /* Far right: Clock + Issues / F12 hint */
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char clk[16];
    snprintf(clk, sizeof(clk), "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    int rx = bar.x + bar.w - 86;
    gfx_draw_text(s, rx, y + 2, clk, COL_ACCENT, 0, false, true);

    if (d->error_reports > 0) {
        char iss[24];
        snprintf(iss, sizeof(iss), "%d ERR!", d->error_reports);
        gfx_draw_text(s, rx, y + 21, iss, pulse ? COL_FAIL : COL_WARN, 0, false, true);
    } else if (d->issues > 0) {
        char iss[24];
        snprintf(iss, sizeof(iss), "%d WARN", d->issues);
        gfx_draw_text(s, rx, y + 21, iss, (d->led_sys == LED_FAIL) ? COL_FAIL : COL_WARN, 0, false, true);
    } else {
        gfx_draw_text(s, rx, y + 21, "F10:DIAG", COL_MUTED, 0, false, false);
    }
}

static void draw_floating_hud(surface_t *s, const diag_data_t *d, uint64_t now_ms) {
    bool pulse = ((now_ms / 500) & 1) == 0;
    int cw = 224;
    int ch = 176;
    rect_t card = { s->w - cw - 20, 24, cw, ch };
    if (card.x < 16 || s->h < ch + 40) return;

    uint32_t accent = (d->led_sys == LED_FAIL) ? COL_FAIL :
                      (d->led_sys == LED_WARN) ? COL_WARN : COL_ACCENT;

    gfx_draw_frame_alpha(s, card, COL_PANEL_BG, 218, accent, "HUD · club-diag");

    int x = card.x + 12;
    int y = card.y + 24;

    /* Compact 6-LED strip */
    const struct { const char *lbl; led_state_t st; } leds[6] = {
        {"SYS", d->led_sys},
        {"CPU", d->led_cpu},
        {"MEM", d->led_mem},
        {"TMP", d->led_tmp},
        {"DSK", d->led_dsk},
        {"CLK", d->led_clk},
    };
    for (int i = 0; i < 6; i++) {
        draw_led_labeled(s, x + i * 33, y, leds[i].lbl, leds[i].st, pulse);
    }

    y += 32;
    int ram_used_pct = d->valid ? (100 - d->ram_avail_pct) : 0;
    int tmp_pct = (d->temp_max_c > -99.0) ? (int)d->temp_max_c : 0;
    if (tmp_pct > 100) tmp_pct = 100;

    char vbuf[32];
    snprintf(vbuf, sizeof(vbuf), "%3d%%", d->cpu_pct);
    gfx_draw_text(s, x, y, "CPU", COL_MUTED, 0, false, true);
    gfx_draw_gauge(s, x + 32, y + 3, 120, 10, d->cpu_pct, sev_color(d->led_cpu));
    gfx_draw_text(s, x + 158, y, vbuf, COL_TEXT, 0, false, false);

    y += 18;
    snprintf(vbuf, sizeof(vbuf), "%3d%%", ram_used_pct);
    gfx_draw_text(s, x, y, "RAM", COL_MUTED, 0, false, true);
    gfx_draw_gauge(s, x + 32, y + 3, 120, 10, ram_used_pct, sev_color(d->led_mem));
    gfx_draw_text(s, x + 158, y, vbuf, COL_TEXT, 0, false, false);

    y += 18;
    if (d->temp_max_c > -99.0) {
        snprintf(vbuf, sizeof(vbuf), "%2.0fC", d->temp_max_c);
        gfx_draw_text(s, x, y, "TMP", COL_MUTED, 0, false, true);
        gfx_draw_gauge(s, x + 32, y + 3, 120, 10, tmp_pct, sev_color(d->led_tmp));
        gfx_draw_text(s, x + 158, y, vbuf, COL_TEXT, 0, false, false);
    } else {
        snprintf(vbuf, sizeof(vbuf), "%3d%%", 100 - d->root_free_pct);
        gfx_draw_text(s, x, y, "DSK", COL_MUTED, 0, false, true);
        gfx_draw_gauge(s, x + 32, y + 3, 120, 10, 100 - d->root_free_pct, sev_color(d->led_dsk));
        gfx_draw_text(s, x + 158, y, vbuf, COL_TEXT, 0, false, false);
    }

    /* Dual mini sparkline oscilloscope inside floating card */
    y += 22;
    gfx_draw_sparkline(s, x, y, 96, 26, d->hist_cpu, d->hist_head, d->hist_count, sev_color(d->led_cpu));
    gfx_draw_text(s, x + 4, y + 2, "CPU", COL_MUTED, 0, false, false);
    gfx_draw_sparkline(s, x + 102, y, 96, 26, d->hist_tmp, d->hist_head, d->hist_count, sev_color(d->led_tmp));
    gfx_draw_text(s, x + 106, y + 2, "TMP", COL_MUTED, 0, false, false);

    y += 32;
    if (d->fan_max_rpm >= 0) {
        snprintf(vbuf, sizeof(vbuf), "FAN %dRPM  [F12]", d->fan_max_rpm);
    } else {
        snprintf(vbuf, sizeof(vbuf), "ISS:%d      [F12]", d->issues);
    }
    gfx_draw_text(s, x, y, vbuf, COL_MUTED, 0, false, false);
}

void hud_draw_backdrop_and_frame(surface_t *s, hud_mode_t mode, fx_mode_t fx_mode,
                                 const diag_data_t *d, const vt_t *vt, bool booting, uint64_t now_ms) {
    /* Subtle pixel-art dithered desktop backdrop */
    gfx_clear(s, COL_DESKTOP_BG);
    for (int y = 0; y < s->h; y += 4) {
        for (int x = (y & 4) ? 2 : 0; x < s->w; x += 4) {
            s->px[y * s->w + x] = 0x0E1320u;
        }
    }

    if (mode == HUD_TOP) {
        draw_top_hud(s, d, now_ms);
    }

    /* Context-reactive frame accent & title */
    uint32_t frame_accent = COL_ACCENT;
    uint32_t title_emoji  = 0x1F3AEu; /* 🎮 */
    const char *ctx_tag   = "";

    if (booting) {
        frame_accent = COL_GOLD;
        title_emoji  = 0x1F680u; /* 🚀 */
        ctx_tag      = " · BOOT";
    } else if (vt && vt_view_offset(vt) > 0) {
        frame_accent = COL_GOLD;
        ctx_tag = " · SCROLL";
    } else if (vt && vt_is_alt_screen(vt)) {
        frame_accent = COL_ALT_APP;
        ctx_tag = " · APP";
    } else if (d && d->led_sys == LED_FAIL) {
        frame_accent = COL_FAIL;
        title_emoji = 0x26A0u; /* ⚠️ */
    }

    const char *fx_tag = (fx_mode == FX_FULL) ? "FX" : (fx_mode == FX_SUBTLE ? "FX~" : "");
    char title[64];
    if (ctx_tag[0]) {
        snprintf(title, sizeof(title), "CLUB-TERM%s", ctx_tag);
    } else if (mode == HUD_OFF) {
        snprintf(title, sizeof(title), "CLUB-TERM [F12:HUD]");
    } else if (fx_tag[0]) {
        snprintf(title, sizeof(title), "CLUB-TERM · %s", fx_tag);
    } else {
        snprintf(title, sizeof(title), "CLUB-TERM");
    }

    rect_t fr = hud_term_frame_rect(s->w, s->h, mode);
    gfx_draw_frame(s, fr, COL_TERM_BG, frame_accent, title, title_emoji);
}

void hud_draw_overlay(surface_t *s, hud_mode_t mode, const diag_data_t *d, uint64_t now_ms) {
    if (mode == HUD_FLOAT) {
        draw_floating_hud(s, d, now_ms);
    }
}

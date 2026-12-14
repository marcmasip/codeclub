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

static uint32_t pct_color(int pct) {
    if (pct >= 82) return COL_FAIL;
    if (pct >= 60) return COL_WARN;
    return COL_OK;
}

static void draw_led_labeled(surface_t *s, int x, int y, const char *lbl, led_state_t st, bool pulse) {
    gfx_draw_led(s, x + 7, y, st, pulse);
    gfx_draw_text(s, x, y + 11, lbl, (st == LED_FAIL) ? COL_FAIL : (st == LED_WARN ? COL_WARN : COL_MUTED), 0, false, false);
}

static void draw_kpi_spark(surface_t *s, int x, int y, const char *lbl, const char *val,
                           const uint8_t *hist, int head, int count, uint32_t col) {
    gfx_draw_text(s, x, y, lbl, COL_MUTED, 0, false, true);
    gfx_draw_text(s, x + 28, y, val, COL_TEXT, 0, false, false);
    gfx_draw_sparkline(s, x, y + 17, 64, 16, hist, head, count, col);
}

static void draw_kpi_pill(surface_t *s, int x, int y, const char *lbl, const char *val, int pct, uint32_t col) {
    gfx_draw_text(s, x, y, lbl, COL_MUTED, 0, false, true);
    gfx_draw_text(s, x + 28, y, val, COL_TEXT, 0, false, false);
    gfx_draw_gauge(s, x, y + 19, 64, 12, pct, col);
}

static void draw_top_hud(surface_t *s, const diag_data_t *d, uint64_t now_ms) {
    rect_t bar = { OUTER_PAD, OUTER_PAD, s->w - OUTER_PAD * 2, HUD_TOP_H };
    bool pulse = ((now_ms / 500) & 1) == 0;
    uint32_t accent = (d->led_sys == LED_FAIL) ? COL_FAIL :
                      (d->led_sys == LED_WARN) ? COL_WARN : COL_ACCENT;

    gfx_draw_frame(s, bar, COL_PANEL_BG, accent, NULL, 0);

    int x = bar.x + 10;
    int y = bar.y + 8;
    int right_limit = bar.x + bar.w - 92;

    /* Left: System icon + host/kernel badge */
    gfx_draw_emoji(s, x, y + 3, 0x1F5A5u, COL_PANEL_BG, false); /* 🖥️ */
    char hbuf[20];
    snprintf(hbuf, sizeof(hbuf), "%.14s", d->host[0] ? d->host : "codeclub");
    gfx_draw_text(s, x + 20, y + 1, hbuf, COL_TEXT, 0, false, true);
    char sub[24];
    snprintf(sub, sizeof(sub), "%.15s", d->kernel[0] ? d->kernel : "linux");
    gfx_draw_text(s, x + 20, y + 20, sub, COL_MUTED, 0, false, false);
    x += 144;

    gfx_vline(s, x, bar.y + 8, bar.h - 16, COL_FRAME_MID);
    x += 8;

    /* Center-left: 8 Subsystem pixel LEDs */
    if (x + 220 < right_limit) {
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
            draw_led_labeled(s, x + i * 27, y + 5, leds[i].lbl, leds[i].st, pulse);
        }
        x += 8 * 27 + 4;
        gfx_vline(s, x, bar.y + 8, bar.h - 16, COL_FRAME_MID);
        x += 8;
    }

    /* Classic 32x32 Analog Needle Meter: Aggregate CPU + I/O (live needle + 1m gold pip) */
    if (x + 80 < right_limit) {
        gfx_draw_needle_meter(s, x, bar.y + 11, 32, d->agg_live_pct, d->agg_1m_pct,
                              "AGG", pct_color(d->agg_live_pct));
        char l1[16], l2[16];
        snprintf(l1, sizeof(l1), "%3d%%", d->agg_live_pct);
        snprintf(l2, sizeof(l2), "1m%2d", d->agg_1m_pct);
        gfx_draw_text(s, x + 35, y + 3,  l1, pct_color(d->agg_live_pct), 0, false, true);
        gfx_draw_text(s, x + 35, y + 20, l2, COL_GOLD, 0, false, false);
        x += 72;

        /* Optional second 32px needle dial (I/O) on wider screens (>= 1080px) */
        if (x + 340 < right_limit) {
            gfx_draw_needle_meter(s, x, bar.y + 11, 32, d->io_util_pct, d->io_1m_pct,
                                  "I/O", sev_color(d->led_io));
            x += 38;
        }

        gfx_vline(s, x, bar.y + 8, bar.h - 16, COL_FRAME_MID);
        x += 8;
    }

    /* Center-right: Live Sparklines (CPU & TMP) + Segmented Gauges (RAM & DSK) */
    char vbuf[16];
    int ram_used_pct = d->valid ? (100 - d->ram_avail_pct) : 0;
    int dsk_used_pct = d->valid ? (100 - d->root_free_pct) : 0;
    bool temp_manual = false;
    double active_tc = diag_active_temp(d, NULL, &temp_manual);

    if (x + 68 <= right_limit) {
        snprintf(vbuf, sizeof(vbuf), "%3d%%", d->cpu_pct);
        draw_kpi_spark(s, x, y + 2, "CPU", vbuf, d->hist_cpu, d->hist_head, d->hist_count, sev_color(d->led_cpu));
        x += 70;
    }
    if (x + 68 <= right_limit && active_tc > -99.0) {
        snprintf(vbuf, sizeof(vbuf), "%2.0fC", active_tc);
        draw_kpi_spark(s, x, y + 2, temp_manual ? "T* " : "TMP", vbuf,
                       d->hist_tmp, d->hist_head, d->hist_count, sev_color(d->led_tmp));
        x += 70;
    }
    if (x + 68 <= right_limit) {
        snprintf(vbuf, sizeof(vbuf), "%3d%%", ram_used_pct);
        draw_kpi_pill(s, x, y + 2, "RAM", vbuf, ram_used_pct, sev_color(d->led_mem));
        x += 70;
    }
    if (x + 68 <= right_limit) {
        snprintf(vbuf, sizeof(vbuf), "%3d%%", dsk_used_pct);
        draw_kpi_pill(s, x, y + 2, "DSK", vbuf, dsk_used_pct, sev_color(d->led_dsk));
        x += 70;
    }

    /* Far right: Clock + Issues / F10 hint */
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char clk[16];
    snprintf(clk, sizeof(clk), "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    int rx = bar.x + bar.w - 84;
    gfx_draw_text(s, rx, y + 2, clk, COL_ACCENT, 0, false, true);

    if (d->error_reports > 0) {
        char iss[24];
        snprintf(iss, sizeof(iss), "%d ERR!", d->error_reports);
        gfx_draw_text(s, rx, y + 21, iss, pulse ? COL_FAIL : COL_WARN, 0, false, true);
    } else if (d->proj_fail > 0) {
        char iss[24];
        snprintf(iss, sizeof(iss), "%d PFAIL", d->proj_fail);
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
    int cw = 236;
    int ch = 204;
    rect_t card = { s->w - cw - 20, 24, cw, ch };
    if (card.x < 16 || s->h < ch + 40) return;

    uint32_t accent = (d->led_sys == LED_FAIL) ? COL_FAIL :
                      (d->led_sys == LED_WARN) ? COL_WARN : COL_ACCENT;

    gfx_draw_frame_alpha(s, card, COL_PANEL_BG, 218, accent, "HUD · club-diag");

    int x = card.x + 12;
    int y = card.y + 24;

    /* Top row: 32px Classic Aggregate Needle Dial + 6-LED strip & 1m readout */
    gfx_draw_needle_meter(s, x, y, 32, d->agg_live_pct, d->agg_1m_pct,
                          "AGG", pct_color(d->agg_live_pct));

    int lx = x + 38;
    const struct { const char *lbl; led_state_t st; } leds[6] = {
        {"SYS", d->led_sys},
        {"CPU", d->led_cpu},
        {"MEM", d->led_mem},
        {"TMP", d->led_tmp},
        {"I/O", d->led_io},
        {"DSK", d->led_dsk},
    };
    for (int i = 0; i < 6; i++) {
        draw_led_labeled(s, lx + i * 29, y + 3, leds[i].lbl, leds[i].st, pulse);
    }

    y += 38;
    int ram_used_pct = d->valid ? (100 - d->ram_avail_pct) : 0;
    double active_tc = diag_active_temp(d, NULL, NULL);
    int tmp_pct = (active_tc > -99.0) ? (int)active_tc : 0;
    if (tmp_pct > 100) tmp_pct = 100;

    char vbuf[32];
    snprintf(vbuf, sizeof(vbuf), "%3d%%", d->cpu_pct);
    gfx_draw_text(s, x, y, "CPU", COL_MUTED, 0, false, true);
    gfx_draw_gauge(s, x + 32, y + 3, 132, 10, d->cpu_pct, sev_color(d->led_cpu));
    gfx_draw_text(s, x + 170, y, vbuf, COL_TEXT, 0, false, false);

    y += 18;
    snprintf(vbuf, sizeof(vbuf), "%3d%%", d->io_util_pct);
    gfx_draw_text(s, x, y, "I/O", COL_MUTED, 0, false, true);
    gfx_draw_gauge(s, x + 32, y + 3, 132, 10, d->io_util_pct, sev_color(d->led_io));
    gfx_draw_text(s, x + 170, y, vbuf, COL_TEXT, 0, false, false);

    y += 18;
    snprintf(vbuf, sizeof(vbuf), "%3d%%", ram_used_pct);
    gfx_draw_text(s, x, y, "RAM", COL_MUTED, 0, false, true);
    gfx_draw_gauge(s, x + 32, y + 3, 132, 10, ram_used_pct, sev_color(d->led_mem));
    gfx_draw_text(s, x + 170, y, vbuf, COL_TEXT, 0, false, false);

    y += 18;
    if (active_tc > -99.0) {
        snprintf(vbuf, sizeof(vbuf), "%2.0fC", active_tc);
        gfx_draw_text(s, x, y, "TMP", COL_MUTED, 0, false, true);
        gfx_draw_gauge(s, x + 32, y + 3, 132, 10, tmp_pct, sev_color(d->led_tmp));
        gfx_draw_text(s, x + 170, y, vbuf, COL_TEXT, 0, false, false);
    } else {
        snprintf(vbuf, sizeof(vbuf), "%3d%%", 100 - d->root_free_pct);
        gfx_draw_text(s, x, y, "DSK", COL_MUTED, 0, false, true);
        gfx_draw_gauge(s, x + 32, y + 3, 132, 10, 100 - d->root_free_pct, sev_color(d->led_dsk));
        gfx_draw_text(s, x + 170, y, vbuf, COL_TEXT, 0, false, false);
    }

    /* Dual mini sparkline oscilloscope (CPU + I/O) */
    y += 22;
    gfx_draw_sparkline(s, x, y, 102, 26, d->hist_cpu, d->hist_head, d->hist_count, sev_color(d->led_cpu));
    gfx_draw_text(s, x + 4, y + 2, "CPU", COL_MUTED, 0, false, false);
    gfx_draw_sparkline(s, x + 108, y, 102, 26, d->hist_io, d->hist_head, d->hist_count, sev_color(d->led_io));
    gfx_draw_text(s, x + 112, y + 2, "I/O", COL_MUTED, 0, false, false);

    y += 32;
    snprintf(vbuf, sizeof(vbuf), "1m C:%d%% IO:%d%%  [F12]", d->cpu_1m_pct, d->io_1m_pct);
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

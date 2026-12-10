#define _POSIX_C_SOURCE 200809L
#include "term.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define PANEL_MAX_STAGES   14
#define PANEL_MAX_SVCS     14
#define PANEL_MAX_PROJS    10
#define PANEL_MAX_REPORTS  8

typedef struct {
    char name[32];
    char state[16];
    char detail[64];
} club_stage_t;

typedef struct {
    char name[32];
    char state[16];
    int  pid;
    int  fails;
} club_svc_t;

typedef struct {
    char name[40];
    char state[16];
} club_proj_t;

typedef struct {
    char fname[64];
    char time_str[24];
    char scope[16];
    char unit[32];
    char summary[96];
} club_report_t;

struct panel_state {
    bool     open;
    int      tab;              /* 0=HW&SYS, 1=PR-200, 2=ERR&LOG */
    uint64_t last_refresh_ms;

    char     boot_state[24];
    char     uptime_str[32];
    char     loadavg_str[32];

    club_stage_t  stages[PANEL_MAX_STAGES];
    int           n_stages;

    club_svc_t    svcs[PANEL_MAX_SVCS];
    int           n_svcs;

    club_proj_t   projs[PANEL_MAX_PROJS];
    int           n_projs;

    club_report_t reports[PANEL_MAX_REPORTS];
    int           n_reports;
};

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void trim_nl(char *s) {
    size_t l = strlen(s);
    while (l > 0 && (s[l - 1] == '\n' || s[l - 1] == '\r' || s[l - 1] == ' ')) {
        s[--l] = '\0';
    }
}

static bool read_first_line(const char *path, char *out, size_t cap) {
    out[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) return false;
    bool ok = (fgets(out, (int)cap, f) != NULL);
    fclose(f);
    if (ok) trim_nl(out);
    return ok;
}

static int cmp_stage(const void *a, const void *b) {
    return strcmp(((const club_stage_t *)a)->name, ((const club_stage_t *)b)->name);
}

static int cmp_svc(const void *a, const void *b) {
    return strcmp(((const club_svc_t *)a)->name, ((const club_svc_t *)b)->name);
}

static int cmp_proj(const void *a, const void *b) {
    return strcmp(((const club_proj_t *)a)->name, ((const club_proj_t *)b)->name);
}

static int cmp_report_desc(const void *a, const void *b) {
    return strcmp(((const club_report_t *)b)->fname, ((const club_report_t *)a)->fname);
}

static void read_uptime_and_load(panel_state_t *p) {
    char buf[128];
    if (read_first_line("/proc/uptime", buf, sizeof(buf))) {
        double up = atof(buf);
        long sec = (long)up;
        long days = sec / 86400;
        long hrs  = (sec % 86400) / 3600;
        long mins = (sec % 3600) / 60;
        if (days > 0) snprintf(p->uptime_str, sizeof(p->uptime_str), "%ldd %02ldh%02ldm", days, hrs, mins);
        else snprintf(p->uptime_str, sizeof(p->uptime_str), "%02ldh%02ldm", hrs, mins);
    } else {
        snprintf(p->uptime_str, sizeof(p->uptime_str), "n/a");
    }

    if (read_first_line("/proc/loadavg", buf, sizeof(buf))) {
        char a[12] = "", b[12] = "", c[12] = "";
        if (sscanf(buf, "%11s %11s %11s", a, b, c) == 3) {
            snprintf(p->loadavg_str, sizeof(p->loadavg_str), "%s %s %s", a, b, c);
        } else {
            snprintf(p->loadavg_str, sizeof(p->loadavg_str), "n/a");
        }
    } else {
        snprintf(p->loadavg_str, sizeof(p->loadavg_str), "n/a");
    }
}

static void scan_reports_dir(panel_state_t *p, const char *dir_path) {
    DIR *dir = opendir(dir_path);
    if (!dir) return;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL && p->n_reports < PANEL_MAX_REPORTS) {
        const char *n = de->d_name;
        size_t l = strlen(n);
        if (l <= 7 || strcmp(n + l - 7, ".report") != 0) continue;

        char full[512];
        snprintf(full, sizeof(full), "%s/%s", dir_path, n);
        FILE *f = fopen(full, "r");
        if (!f) continue;

        club_report_t *rep = &p->reports[p->n_reports];
        memset(rep, 0, sizeof(*rep));
        copy_str(rep->fname, sizeof(rep->fname), n);
        copy_str(rep->scope, sizeof(rep->scope), "err");
        snprintf(rep->unit, sizeof(rep->unit), "%.*s", (int)(l - 7 < 31 ? l - 7 : 31), n);

        char line[160];
        int lines_read = 0;
        while (fgets(line, sizeof(line), f) && lines_read < 12) {
            lines_read++;
            trim_nl(line);
            if (strncmp(line, "time: ", 6) == 0)
                copy_str(rep->time_str, sizeof(rep->time_str), line + 6);
            else if (strncmp(line, "scope: ", 7) == 0)
                copy_str(rep->scope, sizeof(rep->scope), line + 7);
            else if (strncmp(line, "unit: ", 6) == 0)
                copy_str(rep->unit, sizeof(rep->unit), line + 6);
            else if (strncmp(line, "summary: ", 9) == 0)
                copy_str(rep->summary, sizeof(rep->summary), line + 9);
        }
        fclose(f);
        p->n_reports++;
    }
    closedir(dir);
}

void panel_refresh(panel_state_t *p, uint64_t now_ms) {
    if (!p) return;
    p->last_refresh_ms = now_ms;

    read_uptime_and_load(p);

    if (!read_first_line("/run/club/boot.state", p->boot_state, sizeof(p->boot_state))) {
        snprintf(p->boot_state, sizeof(p->boot_state), "host");
    }

    /* 1. Boot stages (/run/club/boot .state -> state|epoch|detail) */
    p->n_stages = 0;
    DIR *bdir = opendir("/run/club/boot");
    if (bdir) {
        struct dirent *de;
        while ((de = readdir(bdir)) != NULL && p->n_stages < PANEL_MAX_STAGES) {
            const char *n = de->d_name;
            size_t l = strlen(n);
            if (l <= 6 || strcmp(n + l - 6, ".state") != 0) continue;

            char full[512], line[160];
            snprintf(full, sizeof(full), "/run/club/boot/%s", n);
            if (!read_first_line(full, line, sizeof(line))) continue;

            club_stage_t *st = &p->stages[p->n_stages++];
            memset(st, 0, sizeof(*st));
            snprintf(st->name, sizeof(st->name), "%.*s", (int)(l - 6 < 31 ? l - 6 : 31), n);

            char *bar1 = strchr(line, '|');
            if (bar1) {
                *bar1 = '\0';
                copy_str(st->state, sizeof(st->state), line);
                char *bar2 = strchr(bar1 + 1, '|');
                if (bar2) copy_str(st->detail, sizeof(st->detail), bar2 + 1);
            } else {
                copy_str(st->state, sizeof(st->state), line);
            }
        }
        closedir(bdir);
        if (p->n_stages > 1) qsort(p->stages, (size_t)p->n_stages, sizeof(club_stage_t), cmp_stage);
    }

    /* 2. Services (/run/club/svc/<key>/{state,pid,fails}) */
    p->n_svcs = 0;
    DIR *sdir = opendir("/run/club/svc");
    if (sdir) {
        struct dirent *de;
        while ((de = readdir(sdir)) != NULL && p->n_svcs < PANEL_MAX_SVCS) {
            if (de->d_name[0] == '.') continue;
            char path[512];
            snprintf(path, sizeof(path), "/run/club/svc/%s/state", de->d_name);
            char stbuf[32];
            if (!read_first_line(path, stbuf, sizeof(stbuf))) continue;

            club_svc_t *sv = &p->svcs[p->n_svcs++];
            memset(sv, 0, sizeof(*sv));
            copy_str(sv->name, sizeof(sv->name), de->d_name);
            copy_str(sv->state, sizeof(sv->state), stbuf);

            char tmp[32];
            snprintf(path, sizeof(path), "/run/club/svc/%s/pid", de->d_name);
            if (read_first_line(path, tmp, sizeof(tmp))) sv->pid = atoi(tmp);
            snprintf(path, sizeof(path), "/run/club/svc/%s/fails", de->d_name);
            if (read_first_line(path, tmp, sizeof(tmp))) sv->fails = atoi(tmp);
        }
        closedir(sdir);
        if (p->n_svcs > 1) qsort(p->svcs, (size_t)p->n_svcs, sizeof(club_svc_t), cmp_svc);
    }

    /* 3. Projects (/run/club/project .state) */
    p->n_projs = 0;
    DIR *pdir = opendir("/run/club/project");
    if (pdir) {
        struct dirent *de;
        while ((de = readdir(pdir)) != NULL && p->n_projs < PANEL_MAX_PROJS) {
            const char *n = de->d_name;
            size_t l = strlen(n);
            if (l <= 6 || strcmp(n + l - 6, ".state") != 0) continue;

            char full[512], stbuf[32];
            snprintf(full, sizeof(full), "/run/club/project/%s", n);
            if (!read_first_line(full, stbuf, sizeof(stbuf))) continue;

            club_proj_t *pr = &p->projs[p->n_projs++];
            memset(pr, 0, sizeof(*pr));
            snprintf(pr->name, sizeof(pr->name), "%.*s", (int)(l - 6 < 39 ? l - 6 : 39), n);
            copy_str(pr->state, sizeof(pr->state), stbuf);
        }
        closedir(pdir);
        if (p->n_projs > 1) qsort(p->projs, (size_t)p->n_projs, sizeof(club_proj_t), cmp_proj);
    }

    /* 4. Error reports (/var/club/error + /run/club/error) */
    p->n_reports = 0;
    scan_reports_dir(p, "/var/club/error");
    scan_reports_dir(p, "/run/club/error");
    if (p->n_reports > 1) qsort(p->reports, (size_t)p->n_reports, sizeof(club_report_t), cmp_report_desc);
}

panel_state_t *panel_create(void) {
    panel_state_t *p = calloc(1, sizeof(*p));
    if (p) {
        snprintf(p->boot_state, sizeof(p->boot_state), "host");
        snprintf(p->uptime_str, sizeof(p->uptime_str), "n/a");
        snprintf(p->loadavg_str, sizeof(p->loadavg_str), "n/a");
    }
    return p;
}

void panel_destroy(panel_state_t *p) {
    free(p);
}

bool panel_is_open(const panel_state_t *p) {
    return p ? p->open : false;
}

void panel_toggle(panel_state_t *p, uint64_t now_ms) {
    if (!p) return;
    p->open = !p->open;
    if (p->open) panel_refresh(p, now_ms);
}

void panel_open_tab(panel_state_t *p, int tab, uint64_t now_ms) {
    if (!p) return;
    if (tab < 0) tab = 0;
    if (tab > 2) tab = 2;
    p->tab = tab;
    p->open = true;
    panel_refresh(p, now_ms);
}

void panel_close(panel_state_t *p) {
    if (p) p->open = false;
}

void panel_poll(panel_state_t *p, uint64_t now_ms) {
    if (!p || !p->open) return;
    if (now_ms - p->last_refresh_ms >= 2000ULL) {
        panel_refresh(p, now_ms);
    }
}

bool panel_handle_input(panel_state_t *p, const uint8_t *bytes, size_t len,
                        uint64_t now_ms, bool *want_diag_refresh) {
    if (!p || !p->open) return false;
    if (want_diag_refresh) *want_diag_refresh = false;
    if (!bytes || len == 0) return true;

    /* Arrow keys: Left (\033[D) / Right (\033[C) switch tabs */
    if (len >= 3 && bytes[0] == 0x1B && bytes[1] == '[') {
        if (bytes[2] == 'C') { p->tab = (p->tab + 1) % 3; return true; }
        if (bytes[2] == 'D') { p->tab = (p->tab + 2) % 3; return true; }
        return true;
    }

    uint8_t c = bytes[0];
    if (c == 0x1B || c == 'q' || c == 'Q') {
        p->open = false;
    } else if (c == '\t') {
        p->tab = (p->tab + 1) % 3;
    } else if (c == '1') {
        p->tab = 0;
    } else if (c == '2') {
        p->tab = 1;
    } else if (c == '3') {
        p->tab = 2;
    } else if (c == 'r' || c == 'R') {
        panel_refresh(p, now_ms);
        if (want_diag_refresh) *want_diag_refresh = true;
    }
    return true;
}

/* ── Rendering helpers ────────────────────────────────────────────────────── */

static uint32_t sev_col(led_state_t st) {
    switch (st) {
        case LED_OK:   return COL_OK;
        case LED_WARN: return COL_WARN;
        case LED_FAIL: return COL_FAIL;
        default:       return COL_MUTED;
    }
}

static led_state_t state_str_to_led(const char *s) {
    if (!s || !s[0]) return LED_OFF;
    if (strcmp(s, "ok") == 0 || strcmp(s, "up") == 0 || strcmp(s, "running") == 0) return LED_OK;
    if (strcmp(s, "warn") == 0 || strcmp(s, "degraded") == 0 ||
        strcmp(s, "offline") == 0 || strcmp(s, "restarting") == 0 ||
        strcmp(s, "stopping") == 0 || strcmp(s, "booting") == 0) return LED_WARN;
    if (strcmp(s, "fail") == 0 || strcmp(s, "failed") == 0 || strcmp(s, "error") == 0) return LED_FAIL;
    return LED_OFF;
}

static uint32_t state_str_to_emoji(const char *s) {
    led_state_t l = state_str_to_led(s);
    if (l == LED_OK)   return 0x2705u; /* ✅ */
    if (l == LED_WARN) return 0x26A0u; /* ⚠️ */
    if (l == LED_FAIL) return 0x274Cu; /* ❌ */
    return 0x23F3u;                    /* ⏳ */
}

static void draw_subcard(surface_t *s, rect_t r, uint32_t accent, uint32_t emoji, const char *title) {
    gfx_fill_rect(s, r.x, r.y, r.w, r.h, 0x0C101Du);
    gfx_hline(s, r.x, r.y, r.w, COL_FRAME_MID);
    gfx_hline(s, r.x, r.y + r.h - 1, r.w, COL_FRAME_SHAD);
    gfx_vline(s, r.x, r.y, r.h, COL_FRAME_MID);
    gfx_vline(s, r.x + r.w - 1, r.y, r.h, COL_FRAME_SHAD);
    /* Top accent strip */
    gfx_hline(s, r.x + 1, r.y + 1, r.w - 2, accent);
    gfx_fill_rect(s, r.x + 1, r.y + 2, r.w - 2, 20, COL_PANEL_BG2);
    gfx_hline(s, r.x + 1, r.y + 22, r.w - 2, COL_FRAME_SHAD);

    int tx = r.x + 8;
    if (emoji) {
        gfx_draw_emoji(s, tx, r.y + 4, emoji, COL_PANEL_BG2, false);
        tx += 20;
    }
    gfx_draw_text(s, tx, r.y + 4, title, accent, 0, false, true);
}

static void draw_clipped(surface_t *s, int x, int y, int max_w, const char *txt, uint32_t fg, bool bold) {
    if (!txt || max_w < CELL_W) return;
    int max_c = max_w / CELL_W;
    char buf[128];
    if (max_c >= (int)sizeof(buf)) max_c = (int)sizeof(buf) - 1;
    snprintf(buf, sizeof(buf), "%.*s", max_c, txt);
    gfx_draw_text(s, x, y, buf, fg, 0, false, bold);
}

/* ── Tab 0: Hardware & System (club-diag --env) ───────────────────────────── */
static void render_tab_hw(const panel_state_t *p, surface_t *s, rect_t area,
                          const diag_data_t *d, bool pulse) {
    char buf[128];

    /* Top summary strip */
    rect_t strip = { area.x, area.y, area.w, 30 };
    gfx_fill_rect(s, strip.x, strip.y, strip.w, strip.h, COL_PANEL_BG2);
    gfx_hline(s, strip.x, strip.y, strip.w, COL_FRAME_MID);
    gfx_hline(s, strip.x, strip.y + strip.h - 1, strip.w, COL_FRAME_SHAD);

    int sx = strip.x + 8;
    int sy = strip.y + 7;
    gfx_draw_emoji(s, sx, sy, 0x1F5A5u, COL_PANEL_BG2, false); /* 🖥️ */
    sx += 20;
    snprintf(buf, sizeof(buf), "%s (%s/%s)",
             d->host[0] ? d->host : "codeclub",
             d->role[0] ? d->role : "host",
             d->arch[0] ? d->arch : "x86_64");
    sx += gfx_draw_text(s, sx, sy, buf, COL_TEXT, 0, false, true) + 14;

    if (sx + 180 < strip.x + strip.w) {
        gfx_draw_emoji(s, sx, sy, 0x1F427u, COL_PANEL_BG2, false); /* 🐧 */
        sx += 20;
        draw_clipped(s, sx, sy, strip.x + strip.w - sx - 180, d->kernel[0] ? d->kernel : "linux", COL_ACCENT, false);
    }

    snprintf(buf, sizeof(buf), "UP %s · %s", p->uptime_str, p->boot_state);
    int rw = (int)strlen(buf) * CELL_W;
    gfx_draw_text(s, strip.x + strip.w - rw - 10, sy, buf,
                  sev_col(state_str_to_led(p->boot_state)), 0, false, true);

    /* 2x2 grid */
    int gap = 10;
    int y0 = area.y + 38;
    int rem_h = area.h - 38;
    int col_w = (area.w - gap) / 2;
    int top_h = (rem_h - gap) * 47 / 100;
    int bot_h = rem_h - gap - top_h;

    rect_t c_cpu  = { area.x, y0, col_w, top_h };
    rect_t c_thm  = { area.x + col_w + gap, y0, area.w - col_w - gap, top_h };
    rect_t c_mem  = { area.x, y0 + top_h + gap, col_w, bot_h };
    rect_t c_sub  = { area.x + col_w + gap, y0 + top_h + gap, area.w - col_w - gap, bot_h };

    /* ── CPU Card ── */
    draw_subcard(s, c_cpu, sev_col(d->led_cpu), 0x26A1u, "CPU & LOAD"); /* ⚡ */
    int x = c_cpu.x + 10, y = c_cpu.y + 28;
    gfx_draw_led(s, x, y + 3, d->led_cpu, pulse);
    int gw = c_cpu.w - 160;
    if (gw < 60) gw = 60;
    gfx_draw_gauge(s, x + 16, y + 2, gw, 12, d->cpu_pct, sev_col(d->led_cpu));
    snprintf(buf, sizeof(buf), "%3d%% %dMHz", d->cpu_pct, d->cpu_freq_mhz);
    gfx_draw_text(s, x + 22 + gw, y, buf, COL_TEXT, 0, false, true);

    y += 22;
    snprintf(buf, sizeof(buf), "Cores: %d/%d   Gov: %s",
             d->cpus_online, d->cpus_total > 0 ? d->cpus_total : d->cpus_online,
             d->cpu_gov[0] ? d->cpu_gov : "n/a");
    draw_clipped(s, x, y, c_cpu.w - 20, buf, COL_TEXT, false);

    y += 18;
    snprintf(buf, sizeof(buf), "Drv: %s   Throttle: %d",
             d->cpu_driver[0] ? d->cpu_driver : "n/a", d->cpu_throttle);
    draw_clipped(s, x, y, c_cpu.w - 20, buf, d->cpu_throttle > 0 ? COL_WARN : COL_MUTED, false);

    y += 20;
    int sp_h = c_cpu.y + c_cpu.h - y - 8;
    if (sp_h >= 20) {
        gfx_draw_sparkline(s, x, y, c_cpu.w - 20, sp_h, d->hist_cpu, d->hist_head, d->hist_count, sev_col(d->led_cpu));
        gfx_draw_text(s, x + 5, y + 3, "CPU%", COL_MUTED, 0, false, false);
    }

    /* ── Thermal & Fans Card ── */
    draw_subcard(s, c_thm, sev_col(d->led_tmp), 0x1F321u, "THERMAL & FANS"); /* 🌡️ */
    x = c_thm.x + 10; y = c_thm.y + 28;
    gfx_draw_led(s, x, y + 3, d->led_tmp, pulse);
    int tmp_pct = (d->temp_max_c > -99.0) ? (int)d->temp_max_c : 0;
    if (tmp_pct > 100) tmp_pct = 100;
    int tgw = c_thm.w - 130;
    if (tgw < 60) tgw = 60;
    gfx_draw_gauge(s, x + 16, y + 2, tgw, 12, tmp_pct, sev_col(d->led_tmp));
    if (d->temp_max_c > -99.0) snprintf(buf, sizeof(buf), "%4.1f C", d->temp_max_c);
    else snprintf(buf, sizeof(buf), "  n/a");
    gfx_draw_text(s, x + 22 + tgw, y, buf, COL_TEXT, 0, false, true);

    y += 22;
    snprintf(buf, sizeof(buf), "Src: %s", d->temp_max_src[0] ? d->temp_max_src : "n/a");
    draw_clipped(s, x, y, c_thm.w - 20, buf, COL_TEXT, false);

    y += 18;
    gfx_draw_led(s, x, y + 3, d->led_fan, pulse);
    if (d->fan_max_rpm >= 0) snprintf(buf, sizeof(buf), "Fans: %d   Max: %d RPM", d->fans, d->fan_max_rpm);
    else snprintf(buf, sizeof(buf), "Fans: n/a");
    draw_clipped(s, x + 16, y, c_thm.w - 36, buf, COL_MUTED, false);

    y += 20;
    sp_h = c_thm.y + c_thm.h - y - 8;
    if (sp_h >= 20) {
        gfx_draw_sparkline(s, x, y, c_thm.w - 20, sp_h, d->hist_tmp, d->hist_head, d->hist_count, sev_col(d->led_tmp));
        gfx_draw_text(s, x + 5, y + 3, "TMP C", COL_MUTED, 0, false, false);
    }

    /* ── Memory & Storage Card ── */
    draw_subcard(s, c_mem, sev_col(d->led_mem), 0x1F4BEu, "MEMORY & DISK"); /* 💾 */
    x = c_mem.x + 10; y = c_mem.y + 28;
    int ram_used_pct = d->valid ? (100 - d->ram_avail_pct) : 0;
    int dsk_used_pct = d->valid ? (100 - d->root_free_pct) : 0;
    int mgw = c_mem.w - 135;
    if (mgw < 60) mgw = 60;

    gfx_draw_led(s, x, y + 3, d->led_mem, pulse);
    gfx_draw_text(s, x + 16, y, "RAM", COL_MUTED, 0, false, true);
    gfx_draw_gauge(s, x + 48, y + 2, mgw, 12, ram_used_pct, sev_col(d->led_mem));
    snprintf(buf, sizeof(buf), "%3d%%", ram_used_pct);
    gfx_draw_text(s, x + 54 + mgw, y, buf, COL_TEXT, 0, false, true);

    y += 20;
    snprintf(buf, sizeof(buf), "Avail: %ld / %ld MB", d->ram_avail_mb, d->ram_total_mb);
    draw_clipped(s, x, y, c_mem.w - 20, buf, COL_TEXT, false);

    y += 18;
    snprintf(buf, sizeof(buf), "Swap: %ld MB   OOM kills: %d", d->swap_used_mb, d->oom_kills);
    draw_clipped(s, x, y, c_mem.w - 20, buf, d->oom_kills > 0 ? COL_FAIL : COL_MUTED, false);

    y += 22;
    gfx_hline(s, c_mem.x + 8, y, c_mem.w - 16, COL_FRAME_MID);
    y += 8;

    gfx_draw_led(s, x, y + 3, d->led_dsk, pulse);
    gfx_draw_text(s, x + 16, y, "DSK", COL_MUTED, 0, false, true);
    gfx_draw_gauge(s, x + 48, y + 2, mgw, 12, dsk_used_pct, sev_col(d->led_dsk));
    snprintf(buf, sizeof(buf), "%3d%%", dsk_used_pct);
    gfx_draw_text(s, x + 54 + mgw, y, buf, COL_TEXT, 0, false, true);

    y += 20;
    snprintf(buf, sizeof(buf), "Root /: %ld MB free   FS: %s", d->root_free_mb, d->ro_fs ? "RO!" : "RW");
    draw_clipped(s, x, y, c_mem.w - 20, buf, d->ro_fs ? COL_FAIL : COL_TEXT, false);

    y += 18;
    snprintf(buf, sizeof(buf), "cgroup2: %s   Load: %s", d->cgroup2_ok ? "yes" : "no", p->loadavg_str);
    draw_clipped(s, x, y, c_mem.w - 20, buf, COL_MUTED, false);

    /* ── Subsystems Card ── */
    draw_subcard(s, c_sub, COL_ACCENT, 0x1FA7Au, "SUBSYSTEMS"); /* 🩺 */
    x = c_sub.x + 10; y = c_sub.y + 28;
    int row_step = (c_sub.h - 36) / 6;
    if (row_step < 18) row_step = 18;
    if (row_step > 25) row_step = 25;

    /* GPU */
    gfx_draw_led(s, x, y + 3, d->led_gpu, pulse);
    snprintf(buf, sizeof(buf), "GPU: %s (%s)", d->gpu_driver[0] ? d->gpu_driver : "none", d->gpu_ok ? "render OK" : "no render");
    draw_clipped(s, x + 16, y, c_sub.w - 28, buf, COL_TEXT, false);
    y += row_step;

    /* Clock */
    gfx_draw_led(s, x, y + 3, d->led_clk, pulse);
    snprintf(buf, sizeof(buf), "CLK: %s · RTC:%s · NTP:%s",
             d->clocksource[0] ? d->clocksource : "n/a",
             d->rtc_ok ? "ok" : "no", d->ntp_sync ? "sync" : "unsync");
    draw_clipped(s, x + 16, y, c_sub.w - 28, buf, d->ntp_sync ? COL_TEXT : COL_WARN, false);
    y += row_step;

    /* Power */
    gfx_draw_emoji(s, x - 3, y, 0x1F50Bu, 0x0C101Du, false); /* 🔋 */
    if (d->bat_pct >= 0) {
        snprintf(buf, sizeof(buf), "PWR: BAT %d%% · AC:%s · %sW",
                 d->bat_pct, d->power_ac[0] ? d->power_ac : "?", d->power_w[0] ? d->power_w : "na");
    } else {
        snprintf(buf, sizeof(buf), "PWR: AC/Desktop (%s)", d->power_w[0] && strcmp(d->power_w, "na") != 0 ? d->power_w : "no bat");
    }
    draw_clipped(s, x + 16, y, c_sub.w - 28, buf, COL_TEXT, false);
    y += row_step;

    /* Kernel */
    gfx_draw_emoji(s, x - 3, y, 0x1F427u, 0x0C101Du, false); /* 🐧 */
    snprintf(buf, sizeof(buf), "KRN: taint=%d · dmesg_errs=%d", d->taint, d->dmesg_errs);
    draw_clipped(s, x + 16, y, c_sub.w - 28, buf, d->dmesg_errs > 0 ? COL_WARN : COL_TEXT, false);
    y += row_step;

    /* Procs */
    gfx_draw_emoji(s, x - 3, y, 0x1F527u, 0x0C101Du, false); /* 🔧 */
    snprintf(buf, sizeof(buf), "PRC: zombie=%d · D-state=%d", d->procs_z, d->procs_d);
    draw_clipped(s, x + 16, y, c_sub.w - 28, buf, (d->procs_z > 0 || d->procs_d > 0) ? COL_WARN : COL_TEXT, false);
    y += row_step;

    /* Summary Issues & Reports */
    gfx_draw_emoji(s, x - 3, y, (d->issues > 0 || d->error_reports > 0) ? 0x26A0u : 0x2705u, 0x0C101Du, false);
    snprintf(buf, sizeof(buf), "ISSUES: %d · REPORTS: %d · PRE:%s",
             d->issues, d->error_reports, d->preflight[0] ? d->preflight : "n/a");
    draw_clipped(s, x + 16, y, c_sub.w - 28, buf,
                 d->error_reports > 0 ? COL_FAIL : (d->issues > 0 ? COL_WARN : COL_OK), true);
}

/* ── Tab 1: PR-200 Boot, Services & Projects ──────────────────────────────── */
static void render_tab_pr200(const panel_state_t *p, surface_t *s, rect_t area, bool pulse) {
    char buf[128];

    rect_t strip = { area.x, area.y, area.w, 30 };
    gfx_fill_rect(s, strip.x, strip.y, strip.w, strip.h, COL_PANEL_BG2);
    gfx_hline(s, strip.x, strip.y, strip.w, COL_FRAME_MID);
    gfx_hline(s, strip.x, strip.y + strip.h - 1, strip.w, COL_FRAME_SHAD);

    gfx_draw_emoji(s, strip.x + 8, strip.y + 7, 0x1F680u, COL_PANEL_BG2, false); /* 🚀 */
    snprintf(buf, sizeof(buf), "PR-200 Runtime · boot.state=%s · stages=%d · svc=%d · proj=%d",
             p->boot_state, p->n_stages, p->n_svcs, p->n_projs);
    draw_clipped(s, strip.x + 28, strip.y + 7, strip.w - 36, buf, COL_TEXT, true);

    int gap = 10;
    int y0 = area.y + 38;
    int rem_h = area.h - 38;
    int col_w = (area.w - gap) / 2;

    rect_t c_boot = { area.x, y0, col_w, rem_h };
    int svc_h = (rem_h - gap) * 62 / 100;
    rect_t c_svc  = { area.x + col_w + gap, y0, area.w - col_w - gap, svc_h };
    rect_t c_proj = { area.x + col_w + gap, y0 + svc_h + gap, area.w - col_w - gap, rem_h - gap - svc_h };

    /* Boot Stages */
    draw_subcard(s, c_boot, COL_ACCENT, 0x1F680u, "BOOT STAGES (/run/club/boot)");
    int x = c_boot.x + 10, y = c_boot.y + 30;
    if (p->n_stages == 0) {
        draw_clipped(s, x, y, c_boot.w - 20, "Sin /run/club/boot/*.state", COL_MUTED, false);
        draw_clipped(s, x, y + 20, c_boot.w - 20, "(visible al arrancar con PR-200)", COL_MUTED, false);
    } else {
        for (int i = 0; i < p->n_stages && y + 18 <= c_boot.y + c_boot.h - 6; i++) {
            const club_stage_t *st = &p->stages[i];
            gfx_draw_emoji(s, x, y, state_str_to_emoji(st->state), 0x0C101Du, false);
            snprintf(buf, sizeof(buf), "%-12s %s", st->name, st->detail[0] ? st->detail : st->state);
            draw_clipped(s, x + 22, y, c_boot.w - 34, buf, sev_col(state_str_to_led(st->state)), false);
            y += 22;
        }
    }

    /* Services */
    draw_subcard(s, c_svc, COL_GOLD, 0x1F527u, "SERVICES (/run/club/svc)");
    x = c_svc.x + 10; y = c_svc.y + 30;
    if (p->n_svcs == 0) {
        draw_clipped(s, x, y, c_svc.w - 20, "Sin servicios supervisados activos", COL_MUTED, false);
    } else {
        for (int i = 0; i < p->n_svcs && y + 18 <= c_svc.y + c_svc.h - 6; i++) {
            const club_svc_t *sv = &p->svcs[i];
            led_state_t led = state_str_to_led(sv->state);
            gfx_draw_led(s, x, y + 3, led, pulse);
            if (sv->pid > 0) snprintf(buf, sizeof(buf), "%-15s %-8s pid=%d", sv->name, sv->state, sv->pid);
            else if (sv->fails > 0) snprintf(buf, sizeof(buf), "%-15s %-8s fails=%d", sv->name, sv->state, sv->fails);
            else snprintf(buf, sizeof(buf), "%-15s %s", sv->name, sv->state);
            draw_clipped(s, x + 16, y, c_svc.w - 28, buf, sev_col(led), false);
            y += 22;
        }
    }

    /* Projects */
    draw_subcard(s, c_proj, COL_ALT_APP, 0x1F4C1u, "PROJECTS (/run/club/project)");
    x = c_proj.x + 10; y = c_proj.y + 30;
    if (p->n_projs == 0) {
        draw_clipped(s, x, y, c_proj.w - 20, "Sin proyectos PR-200 activos", COL_MUTED, false);
    } else {
        for (int i = 0; i < p->n_projs && y + 18 <= c_proj.y + c_proj.h - 6; i++) {
            const club_proj_t *pr = &p->projs[i];
            led_state_t led = state_str_to_led(pr->state);
            gfx_draw_led(s, x, y + 3, led, pulse);
            snprintf(buf, sizeof(buf), "%-22s %s", pr->name, pr->state);
            draw_clipped(s, x + 16, y, c_proj.w - 28, buf, sev_col(led), false);
            y += 20;
        }
    }
}

/* ── Tab 2: Error Reports & Toast Signal History ──────────────────────────── */
static void render_tab_errlog(const panel_state_t *p, surface_t *s, rect_t area,
                              const diag_data_t *d, const fx_state_t *fx) {
    char buf[160];
    int gap = 10;
    int rep_h = (area.h - gap) * 44 / 100;
    int log_h = area.h - gap - rep_h;

    rect_t c_rep = { area.x, area.y, area.w, rep_h };
    rect_t c_log = { area.x, area.y + rep_h + gap, area.w, log_h };

    /* Error reports */
    char hdr[64];
    snprintf(hdr, sizeof(hdr), "ERROR REPORTS (%d) · DMESG ERRS: %d", p->n_reports, d->dmesg_errs);
    draw_subcard(s, c_rep, p->n_reports > 0 ? COL_FAIL : COL_OK,
                 p->n_reports > 0 ? 0x274Cu : 0x2705u, hdr);

    int x = c_rep.x + 10, y = c_rep.y + 30;
    if (p->n_reports == 0) {
        gfx_draw_emoji(s, x, y, 0x2705u, 0x0C101Du, false);
        draw_clipped(s, x + 22, y, c_rep.w - 36, "Sin reportes pendientes en /var/club/error/ ni /run/club/error/", COL_OK, false);
        draw_clipped(s, x + 22, y + 22, c_rep.w - 36, "Usa 'club errors' en consola para ver/limpiar reportes completos.", COL_MUTED, false);
    } else {
        for (int i = 0; i < p->n_reports && y + 32 <= c_rep.y + c_rep.h - 4; i++) {
            const club_report_t *r = &p->reports[i];
            gfx_draw_emoji(s, x, y, 0x274Cu, 0x0C101Du, false);
            snprintf(buf, sizeof(buf), "[%s/%s] %s", r->scope, r->unit, r->time_str);
            draw_clipped(s, x + 22, y, c_rep.w - 34, buf, COL_FAIL, true);
            draw_clipped(s, x + 22, y + 16, c_rep.w - 34,
                         r->summary[0] ? r->summary : r->fname, COL_TEXT, false);
            y += 34;
        }
    }

    /* Recent toast/signal history */
    int nlog = fx_toast_log_count(fx);
    snprintf(hdr, sizeof(hdr), "RECENT TOASTS & SIGNALS (%d)", nlog);
    draw_subcard(s, c_log, COL_ACCENT, 0x1F9FEu, hdr); /* 🧾 */

    x = c_log.x + 10; y = c_log.y + 30;
    if (nlog == 0) {
        draw_clipped(s, x, y, c_log.w - 20, "Sin notificaciones recientes.", COL_MUTED, false);
        draw_clipped(s, x, y + 20, c_log.w - 20, "Prueba: echo \"club-term-toast:ok,Hola,desde script\"", COL_ACCENT, false);
    } else {
        for (int i = 0; i < nlog && y + 18 <= c_log.y + c_log.h - 6; i++) {
            toast_log_entry_t e;
            if (!fx_toast_log_get(fx, i, &e)) break;
            int rx = x;
            gfx_draw_text(s, rx, y, e.time_str, COL_MUTED, 0, false, false);
            rx += 9 * CELL_W;
            if (e.emoji_cp) {
                gfx_draw_emoji(s, rx, y, e.emoji_cp, 0x0C101Du, false);
                rx += 20;
            }
            int tw = gfx_draw_text(s, rx, y, e.title, e.accent, 0, false, true);
            rx += tw + 10;
            if (e.msg[0] && rx < c_log.x + c_log.w - 24) {
                draw_clipped(s, rx, y, c_log.x + c_log.w - rx - 10, e.msg, COL_TEXT, false);
            }
            y += 22;
        }
    }
}

void panel_render(const panel_state_t *p, surface_t *s,
                  const diag_data_t *d, const fx_state_t *fx, uint64_t now_ms) {
    if (!p || !p->open || !s || !d) return;

    bool pulse = ((now_ms / 500) & 1) == 0;

    /* Dim background behind modal */
    gfx_blend_rect(s, 0, 0, s->w, s->h, 0x03050Au, 168);

    int mw = s->w - 64;
    if (mw > 840) mw = 840;
    if (mw < 560) mw = s->w - 20;
    int mh = s->h - 54;
    if (mh > 476) mh = 476;
    if (mh < 340) mh = s->h - 20;

    rect_t modal = { (s->w - mw) / 2, (s->h - mh) / 2, mw, mh };
    uint32_t accent = (d->error_reports > 0 || d->led_sys == LED_FAIL) ? COL_FAIL :
                      (d->led_sys == LED_WARN) ? COL_WARN : COL_ACCENT;

    gfx_draw_frame(s, modal, COL_PANEL_BG, accent, "CODECLUB DIAGNOSTICS", 0x1FA7Au);

    /* Tab bar */
    const struct { const char *key; uint32_t emoji; const char *lbl; } tabs[3] = {
        { "1", 0x1FA7Au, "HW & SYS"  },
        { "2", 0x1F680u, "PR-200"    },
        { "3", 0x1F9FEu, "ERR & LOG" },
    };

    int ty = modal.y + 20;
    int tx = modal.x + 14;
    for (int i = 0; i < 3; i++) {
        bool active = (p->tab == i);
        char lbl[32];
        if (i == 2 && p->n_reports > 0) snprintf(lbl, sizeof(lbl), "[%s] %s (%d)", tabs[i].key, tabs[i].lbl, p->n_reports);
        else snprintf(lbl, sizeof(lbl), "[%s] %s", tabs[i].key, tabs[i].lbl);

        int tw = (int)strlen(lbl) * CELL_W + 32;
        uint32_t bg = active ? COL_PANEL_BG2 : 0x0B0F1Cu;
        uint32_t fg = active ? COL_TEXT : COL_MUTED;
        uint32_t tc = active ? accent : COL_FRAME_MID;

        gfx_fill_rect(s, tx, ty, tw, 24, bg);
        gfx_hline(s, tx, ty, tw, tc);
        if (active) gfx_hline(s, tx, ty + 1, tw, tc);
        gfx_vline(s, tx, ty, 24, tc);
        gfx_vline(s, tx + tw - 1, ty, 24, tc);
        gfx_draw_emoji(s, tx + 6, ty + 4, tabs[i].emoji, bg, false);
        gfx_draw_text(s, tx + 26, ty + 4, lbl, fg, 0, false, active);
        tx += tw + 8;
    }

    /* Divider under tabs */
    gfx_hline(s, modal.x + 10, ty + 24, modal.w - 20, COL_FRAME_MID);

    /* Content area */
    rect_t area = {
        .x = modal.x + 14,
        .y = ty + 32,
        .w = modal.w - 28,
        .h = modal.h - 86
    };

    if (p->tab == 0) render_tab_hw(p, s, area, d, pulse);
    else if (p->tab == 1) render_tab_pr200(p, s, area, pulse);
    else render_tab_errlog(p, s, area, d, fx);

    /* Footer controls hint */
    int fy = modal.y + modal.h - 24;
    gfx_hline(s, modal.x + 10, fy - 4, modal.w - 20, COL_FRAME_MID);
    draw_clipped(s, modal.x + 14, fy, modal.w - 28,
                 "Tab / 1-3: Vista · R: Refrescar · F8: Captura PPM · Esc / F10: Cerrar",
                 COL_MUTED, false);
}

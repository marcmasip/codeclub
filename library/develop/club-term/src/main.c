#define _GNU_SOURCE
#include "term.h"
#include "backend.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    surface_t      surf;
    vt_t          *vt;
    fx_state_t    *fx;
    panel_state_t *panel;
    pty_t          pty;
    diag_data_t    diag;
    hud_mode_t     hud_mode;
    fx_mode_t      fx_mode;
    bool           scanlines;
    bool           running;
    bool           need_redraw;
    uint64_t       last_emoji_fx_ms;

    /* Control FIFO for out-of-band signals (/run/club/term.fifo) */
    const char    *ctl_fifo_path;
    int            ctl_fifo_fd;
    char           ctl_buf[512];
    size_t         ctl_len;

    /* Early-boot follow & session lifecycle */
    bool           booting;
    bool           boot_skip_req;
    bool           respawn;
    const char    *shell;
    const char    *boot_log_path;
    const char    *boot_state_path;
    off_t          boot_log_off;
    uint64_t       boot_start_ms;
    uint64_t       last_boot_poll_ms;
} app_t;

static volatile sig_atomic_t g_sig_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_sig_stop = 1;
}

static uint64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static const char *resolve_session_shell(const char *explicit_shell, bool is_boot_session) {
    if (explicit_shell && explicit_shell[0]) return explicit_shell;
    if (is_boot_session && geteuid() == 0) {
        if (access("/bin/login", X_OK) == 0) return "/bin/login";
        if (access("/usr/bin/login", X_OK) == 0) return "/usr/bin/login";
    }
    const char *env_sh = getenv("SHELL");
    if (env_sh && env_sh[0] && access(env_sh, X_OK) == 0) return env_sh;
    return "/bin/sh";
}

static void resize_layout(app_t *app, int new_w, int new_h) {
    if (new_w < 320) new_w = 320;
    if (new_h < 200) new_h = 200;

    if (new_w != app->surf.w || new_h != app->surf.h) {
        uint32_t *npx = realloc(app->surf.px, (size_t)new_w * (size_t)new_h * sizeof(uint32_t));
        if (!npx) return;
        app->surf.px = npx;
        app->surf.w = new_w;
        app->surf.h = new_h;
    }

    rect_t in = hud_term_inner_rect(app->surf.w, app->surf.h, app->hud_mode);
    int cols = in.w / CELL_W;
    int rows = in.h / CELL_H;
    if (cols < 10) cols = 10;
    if (rows < 4)  rows = 4;

    vt_resize(app->vt, cols, rows);
    if (app->pty.master_fd >= 0) pty_resize(&app->pty, cols, rows);
    app->need_redraw = true;
}

static void on_vt_emoji(void *ud, int col, int row, uint32_t cp) {
    app_t *app = (app_t *)ud;
    if (!app || app->fx_mode != FX_FULL) return;
    uint64_t now = monotonic_ms();
    if (now - app->last_emoji_fx_ms < 65) return;
    app->last_emoji_fx_ms = now;

    rect_t in = hud_term_inner_rect(app->surf.w, app->surf.h, app->hud_mode);
    int px = in.x + col * CELL_W;
    int py = in.y + row * CELL_H;
    fx_spawn_emoji_burst(app->fx, px, py, cp);
}

static uint32_t decode_first_utf8(const char *s) {
    const uint8_t *u = (const uint8_t *)s;
    if (!u || !u[0]) return 0;
    if (u[0] < 0x80) return u[0];
    if ((u[0] & 0xE0) == 0xC0 && u[1])
        return ((uint32_t)(u[0] & 0x1F) << 6) | (u[1] & 0x3F);
    if ((u[0] & 0xF0) == 0xE0 && u[1] && u[2])
        return ((uint32_t)(u[0] & 0x0F) << 12) | ((uint32_t)(u[1] & 0x3F) << 6) | (u[2] & 0x3F);
    if ((u[0] & 0xF8) == 0xF0 && u[1] && u[2] && u[3])
        return ((uint32_t)(u[0] & 0x07) << 18) | ((uint32_t)(u[1] & 0x3F) << 12) |
               ((uint32_t)(u[2] & 0x3F) << 6) | (u[3] & 0x3F);
    return 0;
}

static void resolve_toast_icon(const char *tok, uint32_t *out_cp, uint32_t *out_col, const char **out_def_title) {
    *out_cp = 0x1F680u; /* 🚀 */
    *out_col = COL_ACCENT;
    *out_def_title = "CLUB-TERM";
    if (!tok || !tok[0]) return;

    /* Direct UTF-8 emoji from atlas */
    uint32_t cp = decode_first_utf8(tok);
    if (cp >= 0x80) {
        *out_cp = cp;
        if (cp == 0x2705u || cp == 0x1F7E2u) { *out_col = COL_OK; *out_def_title = "OK"; }
        else if (cp == 0x26A0u || cp == 0x1F7E1u) { *out_col = COL_WARN; *out_def_title = "WARNING"; }
        else if (cp == 0x274Cu || cp == 0x1F534u || cp == 0x1F6D1u || cp == 0x1F480u) { *out_col = COL_FAIL; *out_def_title = "ERROR"; }
        else if (cp == 0x1F525u || cp == 0x26A1u || cp == 0x2B50u) { *out_col = COL_GOLD; }
        else if (cp == 0x1F3AEu || cp == 0x1F389u) { *out_col = COL_ALT_APP; }
        return;
    }

    /* ASCII icon/level aliases for clean POSIX scripts */
    static const struct {
        const char *name; uint32_t cp; uint32_t col; const char *title;
    } aliases[] = {
        { "ok",    0x2705u,  COL_OK,      "OK"        },
        { "warn",  0x26A0u,  COL_WARN,    "WARNING"   },
        { "fail",  0x274Cu,  COL_FAIL,    "ERROR"     },
        { "err",   0x274Cu,  COL_FAIL,    "ERROR"     },
        { "error", 0x274Cu,  COL_FAIL,    "ERROR"     },
        { "stop",  0x1F6D1u, COL_FAIL,    "STOP"      },
        { "skull", 0x1F480u, COL_FAIL,    "CRITICAL"  },
        { "info",  0x1F5A5u, COL_ACCENT,  "INFO"      },
        { "boot",  0x1F680u, COL_ACCENT,  "BOOT"      },
        { "net",   0x1F4E1u, COL_ACCENT,  "NETWORK"   },
        { "disk",  0x1F4BEu, COL_ACCENT,  "STORAGE"   },
        { "temp",  0x1F321u, COL_WARN,    "THERMAL"   },
        { "fire",  0x1F525u, COL_GOLD,    "HOT"       },
        { "cpu",   0x26A1u,  COL_GOLD,    "CPU"       },
        { "bat",   0x1F50Bu, COL_OK,      "POWER"     },
        { "tool",  0x1F527u, COL_ACCENT,  "SYSTEM"    },
        { "lock",  0x1F512u, COL_ALT_APP, "SECURITY"  },
        { "diag",  0x1FA7Au, COL_ACCENT,  "DIAG"      },
        { "log",   0x1F9FEu, COL_ACCENT,  "LOG"       },
        { "pkg",   0x1F4C1u, COL_ACCENT,  "PACKAGE"   },
        { "party", 0x1F389u, COL_GOLD,    "DONE"      },
        { "wait",  0x23F3u,  COL_GOLD,    "WAIT"      },
    };
    for (size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++) {
        if (strcmp(tok, aliases[i].name) == 0) {
            *out_cp = aliases[i].cp;
            *out_col = aliases[i].col;
            *out_def_title = aliases[i].title;
            return;
        }
    }
}

/* Parse `club-term-toast:<icon>,<title>,<msg>` or `club-term-toast:<icon>,<msg>` */
static bool dispatch_signal_line(app_t *app, const char *raw, uint64_t now) {
    if (!app || !raw) return false;
    while (*raw == ' ' || *raw == '\t') raw++;

    const char *payload = NULL;
    if (strncmp(raw, "club-term-toast:", 16) == 0) payload = raw + 16;
    else if (strncmp(raw, "club-term:toast:", 16) == 0) payload = raw + 16;
    else return false;

    char copy[240];
    snprintf(copy, sizeof(copy), "%s", payload);
    size_t l = strlen(copy);
    while (l > 0 && (copy[l - 1] == '\r' || copy[l - 1] == '\n' || copy[l - 1] == ' ')) copy[--l] = '\0';
    if (!copy[0]) return true;

    char *icon_tok = copy;
    char *c1 = strchr(icon_tok, ',');
    if (!c1) {
        fx_push_toast(app->fx, 0x1F680u, COL_ACCENT, "CLUB-TERM", icon_tok, now);
        app->need_redraw = true;
        return true;
    }
    *c1 = '\0';
    char *rest = c1 + 1;
    while (*rest == ' ') rest++;

    uint32_t cp = 0, col = 0;
    const char *def_title = "CLUB-TERM";
    resolve_toast_icon(icon_tok, &cp, &col, &def_title);

    char *c2 = strchr(rest, ',');
    if (c2) {
        *c2 = '\0';
        char *msg = c2 + 1;
        while (*msg == ' ') msg++;
        fx_push_toast(app->fx, cp, col, rest[0] ? rest : def_title, msg, now);
    } else {
        fx_push_toast(app->fx, cp, col, def_title, rest, now);
    }
    app->need_redraw = true;
    return true;
}

static void on_vt_line(void *ud, const char *line, uint64_t now) {
    app_t *app = (app_t *)ud;
    dispatch_signal_line(app, line, now);
}

static void ctl_fifo_init(app_t *app) {
    app->ctl_fifo_fd = -1;
    const char *path = app->ctl_fifo_path;
    if (!path || !path[0]) {
        struct stat st;
        if (stat("/run/club", &st) == 0 && S_ISDIR(st.st_mode) && access("/run/club", W_OK) == 0) {
            path = "/run/club/term.fifo";
            app->ctl_fifo_path = path;
        } else {
            return;
        }
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        if (mkfifo(path, 0622) != 0 && errno != EEXIST) return;
    } else if (!S_ISFIFO(st.st_mode)) {
        return;
    }
    /* Open O_RDWR|O_NONBLOCK so poll/read never spins on EOF when no writer is connected */
    app->ctl_fifo_fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
}

static void ctl_fifo_poll(app_t *app, uint64_t now) {
    if (!app || app->ctl_fifo_fd < 0) return;
    char tmp[256];
    ssize_t n = read(app->ctl_fifo_fd, tmp, sizeof(tmp));
    if (n <= 0) return;

    for (ssize_t i = 0; i < n; i++) {
        char c = tmp[i];
        if (c == '\n' || c == '\r') {
            if (app->ctl_len > 0) {
                app->ctl_buf[app->ctl_len] = '\0';
                dispatch_signal_line(app, app->ctl_buf, now);
                app->ctl_len = 0;
            }
        } else if (app->ctl_len + 1 < sizeof(app->ctl_buf)) {
            app->ctl_buf[app->ctl_len++] = c;
        }
    }
}

static void ctl_fifo_shutdown(app_t *app) {
    if (app && app->ctl_fifo_fd >= 0) {
        close(app->ctl_fifo_fd);
        app->ctl_fifo_fd = -1;
    }
}

static void cb_input(void *ud, const uint8_t *bytes, size_t len) {
    app_t *app = (app_t *)ud;

    /* Modal diagnostic panel captures input while open */
    if (panel_is_open(app->panel)) {
        bool want_refresh = false;
        int want_temp_cycle = 0;
        uint64_t now = monotonic_ms();
        panel_handle_input(app->panel, bytes, len, now, &want_refresh, &want_temp_cycle);
        if (want_temp_cycle != 0) {
            diag_feed_cycle_temp(&app->diag, want_temp_cycle);
            const char *src = "n/a";
            bool manual = false;
            double tc = diag_active_temp(&app->diag, &src, &manual);
            char msg[64];
            if (tc > -99.0)
                snprintf(msg, sizeof(msg), "%s %.1fC (%s)", src, tc, manual ? "MANUAL" : "AUTO");
            else
                snprintf(msg, sizeof(msg), "%s (%s)", src, manual ? "MANUAL" : "AUTO");
            fx_push_toast(app->fx, 0x1F321u, manual ? COL_GOLD : COL_ACCENT, "TEMP SENSOR", msg, now);
        }
        if (want_refresh) {
            diag_feed_force_refresh(now);
            fx_push_toast(app->fx, 0x1FA7Au, COL_ACCENT, "DIAG REFRESH", "Actualizando club-diag...", now);
        }
        app->need_redraw = true;
        return;
    }

    vt_scroll_reset(app->vt);

    /* During boot-follow, pressing Enter skips directly to login/shell */
    if (app->booting) {
        if (len > 0 && (bytes[0] == '\r' || bytes[0] == '\n' || bytes[0] == ' ')) {
            app->boot_skip_req = true;
        }
        return;
    }

    if (app->fx_mode == FX_FULL && !vt_is_alt_screen(app->vt) && len > 0) {
        rect_t in = hud_term_inner_rect(app->surf.w, app->surf.h, app->hud_mode);
        int cx = 0, cy = 0;
        vt_cursor_pos(app->vt, &cx, &cy);
        int px = in.x + cx * CELL_W + 4;
        int py = in.y + cy * CELL_H + 4;

        if (bytes[0] == '\r' || bytes[0] == '\n') {
            fx_spawn_enter_burst(app->fx, px, py, true);
        } else if (bytes[0] >= 0x20 && bytes[0] != 0x7F) {
            fx_spawn_key_sparks(app->fx, px, py, COL_ACCENT, 2);
        }
    }

    pty_write(&app->pty, bytes, len);
    app->need_redraw = true;
}

static void cb_toggle_panel(void *ud) {
    app_t *app = (app_t *)ud;
    uint64_t now = monotonic_ms();
    panel_toggle(app->panel, now);
    if (panel_is_open(app->panel)) {
        diag_feed_force_refresh(now);
    }
    app->need_redraw = true;
}

static void cb_screenshot(void *ud) {
    app_t *app = (app_t *)ud;
    uint64_t now = monotonic_ms();
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char path[96];
    snprintf(path, sizeof(path), "/tmp/club-term-%04d%02d%02d-%02d%02d%02d.ppm",
             tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
             tm.tm_hour, tm.tm_min, tm.tm_sec);
    if (gfx_save_ppm(&app->surf, path) == 0) {
        fx_push_toast(app->fx, 0x1F4BEu, COL_OK, "SCREENSHOT", path, now);
    } else {
        fx_push_toast(app->fx, 0x274Cu, COL_FAIL, "SCREENSHOT ERR", path, now);
    }
    app->need_redraw = true;
}

static void cb_toggle_hud(void *ud) {
    app_t *app = (app_t *)ud;
    app->hud_mode = (hud_mode_t)((app->hud_mode + 1) % 3);
    resize_layout(app, app->surf.w, app->surf.h);
    const char *names[3] = { "TOP BAR", "FLOATING CARD", "HIDDEN" };
    fx_push_toast(app->fx, 0x1F5A5u, COL_ACCENT, "HUD MODE", names[app->hud_mode], monotonic_ms());
}

static void cb_toggle_fx(void *ud) {
    app_t *app = (app_t *)ud;
    app->fx_mode = (fx_mode_t)((app->fx_mode + 1) % 3);
    const char *names[3] = { "FULL (Shader + Sparks + Emojis)", "SUBTLE (Phosphor Shader)", "OFF" };
    fx_push_toast(app->fx, 0x26A1u, COL_GOLD, "FX ENGINE", names[app->fx_mode], monotonic_ms());
    app->need_redraw = true;
}

static void cb_toggle_scanlines(void *ud) {
    app_t *app = (app_t *)ud;
    app->scanlines = !app->scanlines;
    fx_push_toast(app->fx, 0x1F3AEu, COL_ALT_APP, "CRT SCANLINES",
                  app->scanlines ? "ENABLED (Subtle)" : "DISABLED", monotonic_ms());
    app->need_redraw = true;
}

static void cb_scroll(void *ud, int delta) {
    app_t *app = (app_t *)ud;
    vt_scroll_view(app->vt, delta);
    app->need_redraw = true;
}

static void cb_resize(void *ud, int nw, int nh) {
    app_t *app = (app_t *)ud;
    resize_layout(app, nw, nh);
}

static void cb_quit(void *ud) {
    app_t *app = (app_t *)ud;
    app->running = false;
}

/* Parse `[time] ⚠️ | title :: detail` from PR-200 boot.log for auto-toast */
static void boot_auto_toast(app_t *app, const char *line, bool is_err, uint64_t now) {
    const char *p = strchr(line, '|');
    if (p) {
        p++;
        while (*p == ' ') p++;
    } else {
        p = line;
    }
    char title[32] = "";
    char msg[64]   = "";
    const char *sep = strstr(p, " :: ");
    if (sep) {
        size_t tlen = (size_t)(sep - p);
        if (tlen >= sizeof(title)) tlen = sizeof(title) - 1;
        memcpy(title, p, tlen);
        title[tlen] = '\0';
        snprintf(msg, sizeof(msg), "%s", sep + 4);
    } else {
        snprintf(title, sizeof(title), "%s", is_err ? "BOOT ERROR" : "BOOT WARN");
        snprintf(msg, sizeof(msg), "%s", p);
    }
    fx_push_toast(app->fx,
                  is_err ? 0x274Cu : 0x26A0u,
                  is_err ? COL_FAIL : COL_WARN,
                  title[0] ? title : (is_err ? "BOOT ERROR" : "BOOT WARN"),
                  msg, now);
}

/* Colorize a single PR-200 boot.log line and feed it into the VT */
static void feed_boot_line(app_t *app, const char *line, uint64_t now) {
    if (!line || !line[0]) return;

    /* Check explicit club-term-toast:... signal inside boot.log first */
    const char *sig = strstr(line, "club-term-toast:");
    if (!sig) sig = strstr(line, "club-term:toast:");
    bool explicit_sig = sig ? dispatch_signal_line(app, sig, now) : false;

    const char *col = "\033[37m";
    bool is_err  = (strstr(line, "\xE2\x9D\x8C") != NULL); /* ❌ */
    bool is_warn = (strstr(line, "\xE2\x9A\xA0") != NULL); /* ⚠️ */
    if (strstr(line, "\xE2\x9C\x85"))          col = "\033[1;32m"; /* ✅ */
    else if (is_warn)                          col = "\033[1;33m"; /* ⚠️ */
    else if (is_err)                           col = "\033[1;31m"; /* ❌ */
    else if (strstr(line, "\xE2\x8F\xB3"))     col = "\033[36m";   /* ⏳ */
    else if (strstr(line, "\xF0\x9F\x9A\x80")) col = "\033[1;36m"; /* 🚀 */

    /* Auto-react with toast on boot errors (❌) and warnings (⚠️) */
    if (!explicit_sig && (is_err || is_warn)) {
        boot_auto_toast(app, line, is_err, now);
    }

    char out[512];
    int n = snprintf(out, sizeof(out), " %s%s\033[0m\r\n", col, line);
    if (n > 0) {
        size_t len = (size_t)n < sizeof(out) ? (size_t)n : sizeof(out) - 1;
        vt_feed(app->vt, (const uint8_t *)out, len, now);
        app->need_redraw = true;
    }
}

static void poll_boot_log(app_t *app, uint64_t now) {
    if (!app->boot_log_path) return;
    struct stat st;
    if (stat(app->boot_log_path, &st) != 0) return;

    /* Handle club_persist_sync truncating /run/club/log/boot.log cleanly */
    if (st.st_size < app->boot_log_off) {
        app->boot_log_off = 0;
    }
    if (st.st_size == app->boot_log_off) return;

    int fd = open(app->boot_log_path, O_RDONLY);
    if (fd < 0) return;
    if (lseek(fd, app->boot_log_off, SEEK_SET) < 0) { close(fd); return; }

    char buf[2048];
    ssize_t r = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (r <= 0) return;
    buf[r] = '\0';

    /* Advance only through complete lines so we never split UTF-8/lines */
    char *last_nl = strrchr(buf, '\n');
    if (!last_nl) return;
    size_t consumed = (size_t)(last_nl - buf) + 1;
    app->boot_log_off += (off_t)consumed;
    *last_nl = '\0';

    char *save = NULL;
    for (char *ln = strtok_r(buf, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
        size_t l = strlen(ln);
        while (l > 0 && (ln[l - 1] == '\r' || ln[l - 1] == ' ')) ln[--l] = '\0';
        feed_boot_line(app, ln, now);
    }
}

/* Returns 0=still booting, 1=running, 2=degraded */
static int read_boot_state(const char *path) {
    if (!path) return 1;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char buf[64] = {0};
    if (!fgets(buf, sizeof(buf), f)) { fclose(f); return 0; }
    fclose(f);
    if (strncmp(buf, "running", 7) == 0) return 1;
    if (strncmp(buf, "degraded", 8) == 0) return 2;
    return 0;
}

static bool start_session_pty(app_t *app, bool is_boot_session) {
    const char *sh = resolve_session_shell(app->shell, is_boot_session);
    if (pty_spawn(&app->pty, sh, vt_cols(app->vt), vt_rows(app->vt)) != 0) {
        fprintf(stderr, "club-term: failed to spawn session '%s'\n", sh);
        return false;
    }
    return true;
}

static void render_frame(app_t *app, uint64_t now) {
    rect_t cur_in = hud_term_inner_rect(app->surf.w, app->surf.h, app->hud_mode);
    bool blink_on = ((now / 500) & 1) == 0;
    hud_draw_backdrop_and_frame(&app->surf, app->hud_mode, app->fx_mode, &app->diag, app->vt, app->booting, now);
    vt_render(app->vt, &app->surf, cur_in, blink_on && !app->booting && !panel_is_open(app->panel), app->fx_mode, now);
    if (app->fx_mode == FX_FULL) {
        fx_render_particles(app->fx, &app->surf);
    }
    hud_draw_overlay(&app->surf, app->hud_mode, &app->diag, now);
    if (panel_is_open(app->panel)) {
        panel_render(app->panel, &app->surf, &app->diag, app->fx, now);
    }
    fx_render_toast(app->fx, &app->surf, now);
    if (app->scanlines) {
        gfx_apply_scanlines(&app->surf, 36);
    }
}

static void feed_demo_content(vt_t *vt, uint64_t base_ms) {
    const char *banner =
        "\033[1;36m  ██████╗██╗     ██╗   ██╗██████╗     ████████╗███████╗██████╗ ███╗   ███╗\033[0m\r\n"
        "\033[1;36m ██╔════╝██║     ██║   ██║██╔══██╗    ╚══██╔══╝██╔════╝██╔══██╗████╗ ████║\033[0m\r\n"
        "\033[1;34m ██║     ██║     ██║   ██║██████╔╝       ██║   █████╗  ██████╔╝██╔████╔██║\033[0m\r\n"
        "\033[1;34m ╚██████╗███████╗╚██████╔╝██████╔╝       ██║   ███████╗██║  ██║██║ ╚═╝ ██║\033[0m\r\n"
        "\033[2;37m  Pixel-Art Framebuffer Console v" CLUB_TERM_VERSION " · FX Shader + Particles · Live Diagnostics\033[0m\r\n\r\n"
        " \033[1;32m✅\033[0m Teclas: \033[1;33mF12\033[0m HUD · \033[1;33mF11\033[0m FX · \033[1;33mF10\033[0m Diag · \033[1;33mF9\033[0m CRT · \033[1;33mF8\033[0m Captura\r\n"
        " \033[1;33m⚡\033[0m Atlas RGBA: 🔥 🚀 ⚡ ❤️ ⭐ ✅ ❌ ⚠️ 🐧 🟢 🟡 🔴 🖥️ 💻 📁 🔧 🌡️ 🎮 💀 🎉 📡 🔒 🔋 ⏳ 🩺 🔌 🛑 💾 🧾\r\n\r\n"
        "\033[1;32mmarc@codeclub\033[0m:\033[1;34m~/club-term\033[0m$ \033[37mls --color=auto\033[0m\r\n"
        " 📁 \033[1;34msrc/\033[0m   📁 \033[1;34mtools/\033[0m   🔧 \033[33mMakefile\033[0m   🚀 \033[1;32mclub-term\033[0m\r\n\r\n"
        "\033[1;32mmarc@codeclub\033[0m:\033[1;34m~/club-term\033[0m$ ";
    vt_feed(vt, (const uint8_t *)banner, strlen(banner), base_ms - 600);

    const char *fresh = "echo \"club-term-toast:ok,codeclub,FX y panel F10 listos!\"";
    vt_feed(vt, (const uint8_t *)fresh, strlen(fresh), base_ms - 55);
}

static void usage(const char *prog) {
    printf("club-term %s — Retro Pixel-Art Framebuffer Console\n\n", CLUB_TERM_VERSION);
    printf("Uso: %s [opciones]\n", prog);
    printf("  --window              Modo ventana de depuracion (SDL2, defecto si hay GUI)\n");
    printf("  --fb [dev]            Modo framebuffer Linux directo (defecto: /dev/fb0)\n");
    printf("  --tty <dev>           VT a vincular en modo fb (ej. /dev/tty2)\n");
    printf("  --chvt <N>            Activa la VT N al iniciar (ej. 2)\n");
    printf("  --fallback-vt <N>     Vuelve a la VT N al salir/parar (ej. 1)\n");
    printf("  --size WxH            Resolucion logica en modo ventana (defecto: 960x540)\n");
    printf("  --scale N             Escalado entero pixel-art en ventana (defecto: 1)\n");
    printf("  --hud <modo>          top | float | off (defecto: top; F12 alterna en vivo)\n");
    printf("  --fx <modo>           full | subtle | off (defecto: full; F11 alterna en vivo)\n");
    printf("  --scanlines           Activa scanlines CRT sutiles (F9 alterna en vivo)\n");
    printf("  --boot-log <ruta>     Sigue boot.log (PR-200) y luego abre sesion\n");
    printf("  --boot-state <ruta>   Fichero boot.state (defecto: /run/club/boot.state)\n");
    printf("  --ctl-fifo <ruta>     FIFO de señales club-term-toast (defecto: /run/club/term.fifo)\n");
    printf("  --respawn             Relanza la sesion/login al hacer exit (modo tty)\n");
    printf("  --shell <ruta>        Shell/login a lanzar en la PTY\n");
    printf("  --diag-bin <ruta>     Ruta a club-diag para los LEDs/KPIs\n");
    printf("  --demo-ppm <ruta>     Renderiza 1 frame de demostracion a PPM y sale\n");
    printf("  --demo-panel <1|2|3>  Abre la pestaña 1..3 del panel F10 en modo --demo-ppm\n");
    printf("  -h, --help            Muestra esta ayuda\n");
    printf("\nAtajos en vivo:\n");
    printf("  F12: HUD (Top/Float/Off) · F11: FX · F10/Alt+D: Panel Diag · F9: CRT · F8: Captura PPM\n");
    printf("  Señal inline o FIFO: club-term-toast:<icono|ok|warn|fail>,<titulo>,<mensaje>\n");
}

int main(int argc, char **argv) {
    backend_cfg_t bcfg = {
        .fb_dev = "/dev/fb0", .tty_dev = NULL,
        .chvt = 0, .fallback_vt = 0,
        .req_w = 960, .req_h = 540, .scale = 1
    };
    int force_mode = 0; /* 0=auto, 1=window, 2=fb */
    hud_mode_t hud_mode = HUD_TOP;
    fx_mode_t  fx_mode  = FX_FULL;
    bool scanlines = false;
    bool respawn   = false;
    const char *shell = NULL;
    const char *diag_bin = NULL;
    const char *demo_ppm = NULL;
    int         demo_panel = 0;
    const char *boot_log = NULL;
    const char *boot_state = "/run/club/boot.state";
    const char *ctl_fifo = NULL;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            usage(argv[0]);
            return 0;
        } else if (strcmp(a, "--window") == 0) {
            force_mode = 1;
        } else if (strcmp(a, "--fb") == 0) {
            force_mode = 2;
            if (i + 1 < argc && argv[i + 1][0] != '-') bcfg.fb_dev = argv[++i];
        } else if (strcmp(a, "--tty") == 0 && i + 1 < argc) {
            bcfg.tty_dev = argv[++i];
        } else if (strcmp(a, "--chvt") == 0 && i + 1 < argc) {
            bcfg.chvt = atoi(argv[++i]);
        } else if (strcmp(a, "--fallback-vt") == 0 && i + 1 < argc) {
            bcfg.fallback_vt = atoi(argv[++i]);
        } else if (strcmp(a, "--size") == 0 && i + 1 < argc) {
            sscanf(argv[++i], "%dx%d", &bcfg.req_w, &bcfg.req_h);
        } else if (strcmp(a, "--scale") == 0 && i + 1 < argc) {
            bcfg.scale = atoi(argv[++i]);
            if (bcfg.scale < 1) bcfg.scale = 1;
            if (bcfg.scale > 4) bcfg.scale = 4;
        } else if (strcmp(a, "--hud") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (strcmp(m, "top") == 0) hud_mode = HUD_TOP;
            else if (strcmp(m, "float") == 0) hud_mode = HUD_FLOAT;
            else if (strcmp(m, "off") == 0) hud_mode = HUD_OFF;
        } else if (strcmp(a, "--fx") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (strcmp(m, "full") == 0) fx_mode = FX_FULL;
            else if (strcmp(m, "subtle") == 0) fx_mode = FX_SUBTLE;
            else if (strcmp(m, "off") == 0) fx_mode = FX_OFF;
        } else if (strcmp(a, "--scanlines") == 0) {
            scanlines = true;
        } else if (strcmp(a, "--respawn") == 0) {
            respawn = true;
        } else if (strcmp(a, "--boot-log") == 0 && i + 1 < argc) {
            boot_log = argv[++i];
        } else if (strcmp(a, "--boot-state") == 0 && i + 1 < argc) {
            boot_state = argv[++i];
        } else if (strcmp(a, "--ctl-fifo") == 0 && i + 1 < argc) {
            ctl_fifo = argv[++i];
        } else if (strcmp(a, "--shell") == 0 && i + 1 < argc) {
            shell = argv[++i];
        } else if (strcmp(a, "--diag-bin") == 0 && i + 1 < argc) {
            diag_bin = argv[++i];
        } else if (strcmp(a, "--demo-ppm") == 0 && i + 1 < argc) {
            demo_ppm = argv[++i];
        } else if (strcmp(a, "--demo-panel") == 0 && i + 1 < argc) {
            demo_panel = atoi(argv[++i]);
        } else {
            fprintf(stderr, "club-term: opcion desconocida '%s'\n", a);
            return 2;
        }
    }

    /* Offline single-frame PPM render */
    if (demo_ppm) {
        app_t app;
        memset(&app, 0, sizeof(app));
        app.pty.master_fd = -1;
        app.hud_mode  = hud_mode;
        app.fx_mode   = fx_mode;
        app.scanlines = scanlines;
        app.surf.w    = bcfg.req_w;
        app.surf.h    = bcfg.req_h;
        app.surf.px   = calloc((size_t)app.surf.w * (size_t)app.surf.h, sizeof(uint32_t));
        app.fx        = fx_create();
        app.panel     = panel_create();
        app.ctl_fifo_fd = -1;

        diag_feed_init(&app.diag, diag_bin);
        for (int k = 0; k < 25 && !app.diag.valid; k++) {
            usleep(20000);
            diag_feed_poll(&app.diag, monotonic_ms());
        }

        int base_cpu = app.diag.cpu_pct > 5 ? app.diag.cpu_pct : 28;
        double atemp = diag_active_temp(&app.diag, NULL, NULL);
        int base_tmp = (atemp > -99.0) ? (int)atemp : 45;
        int base_io  = app.diag.io_util_pct > 5 ? app.diag.io_util_pct : 34;
        static const int wave[32] = {
            -6,-4,-2,0,4,10,18,24,16,8,3,-2,-5,-3,2,9,15,28,34,22,12,5,0,-4,-2,4,11,16,10,4,1,0
        };
        for (int i = 0; i < DIAG_HIST_LEN; i++) {
            int c = base_cpu + wave[i]; if (c < 2) c = 2; if (c > 98) c = 98;
            int t = base_tmp + wave[i] / 3; if (t < 20) t = 20; if (t > 95) t = 95;
            int io = base_io + wave[(i + 11) % 32]; if (io < 2) io = 2; if (io > 96) io = 96;
            app.diag.hist_cpu[i] = (uint8_t)c;
            app.diag.hist_tmp[i] = (uint8_t)t;
            app.diag.hist_io[i]  = (uint8_t)io;
        }
        app.diag.cpu_pct       = 42;
        app.diag.cpu_1m_pct    = 29;
        app.diag.io_util_pct   = 64;
        app.diag.io_1m_pct     = 38;
        app.diag.io_read_kbps  = 14800.0;
        app.diag.io_write_kbps = 6200.0;
        app.diag.io_1m_kbps    = 9400.0;
        app.diag.agg_live_pct  = 74;
        app.diag.agg_1m_pct    = 45;
        app.diag.led_io        = LED_WARN;
        app.diag.hist_head     = 0;
        app.diag.hist_count    = DIAG_HIST_LEN;

        /* Populate illustrative PR-200 projects for offline demo screenshot if none on dev host */
        if (app.diag.proj_count == 0) {
            app.diag.proj_count = 4;
            app.diag.proj_up = 3;
            app.diag.proj_fail = 0;
            snprintf(app.diag.projs[0].name, sizeof(app.diag.projs[0].name), "vhosts/traefik");
            snprintf(app.diag.projs[0].state, sizeof(app.diag.projs[0].state), "up");
            app.diag.projs[0].containers = 1; app.diag.projs[0].cpu_live_pct = 3.2; app.diag.projs[0].cpu_1m_pct = 2.8;
            app.diag.projs[0].io_live_kbps = 180.0; app.diag.projs[0].io_1m_kbps = 120.0;
            app.diag.projs[0].mem_mb = 94; app.diag.projs[0].disk_used_mb = 420; app.diag.projs[0].disk_used_pct = 4;

            snprintf(app.diag.projs[1].name, sizeof(app.diag.projs[1].name), "clubapi");
            snprintf(app.diag.projs[1].state, sizeof(app.diag.projs[1].state), "up");
            app.diag.projs[1].containers = 3; app.diag.projs[1].cpu_live_pct = 24.5; app.diag.projs[1].cpu_1m_pct = 16.2;
            app.diag.projs[1].io_live_kbps = 12800.0; app.diag.projs[1].io_1m_kbps = 5400.0;
            app.diag.projs[1].mem_mb = 1240; app.diag.projs[1].disk_used_mb = 18432; app.diag.projs[1].disk_used_pct = 22;

            snprintf(app.diag.projs[2].name, sizeof(app.diag.projs[2].name), "media");
            snprintf(app.diag.projs[2].state, sizeof(app.diag.projs[2].state), "up");
            app.diag.projs[2].containers = 2; app.diag.projs[2].cpu_live_pct = 11.8; app.diag.projs[2].cpu_1m_pct = 8.4;
            app.diag.projs[2].io_live_kbps = 6400.0; app.diag.projs[2].io_1m_kbps = 3100.0;
            app.diag.projs[2].mem_mb = 680; app.diag.projs[2].disk_used_mb = 124928; app.diag.projs[2].disk_used_pct = 61;

            snprintf(app.diag.projs[3].name, sizeof(app.diag.projs[3].name), "staging");
            snprintf(app.diag.projs[3].state, sizeof(app.diag.projs[3].state), "stopped");
            app.diag.projs[3].containers = 0; app.diag.projs[3].cpu_live_pct = 0.0; app.diag.projs[3].cpu_1m_pct = 0.0;
            app.diag.projs[3].io_live_kbps = 0.0; app.diag.projs[3].io_1m_kbps = 0.0;
            app.diag.projs[3].mem_mb = 0; app.diag.projs[3].disk_used_mb = 3072; app.diag.projs[3].disk_used_pct = 6;
        }

        rect_t in = hud_term_inner_rect(app.surf.w, app.surf.h, app.hud_mode);
        app.vt = vt_create(in.w / CELL_W, in.h / CELL_H, 200);
        uint64_t now = monotonic_ms();
        feed_demo_content(app.vt, now);

        int cx = 0, cy = 0;
        vt_cursor_pos(app.vt, &cx, &cy);
        fx_spawn_enter_burst(app.fx, in.x + cx * CELL_W, in.y + cy * CELL_H, true);
        fx_spawn_emoji_burst(app.fx, in.x + (cx - 3) * CELL_W, in.y + cy * CELL_H, 0x1F525u);
        fx_push_toast(app.fx, 0x26A0u, COL_WARN, "club-diag WARN", "NTP unsynced · TMP 44C", now - 900);
        fx_push_toast(app.fx, 0x2705u, COL_OK, "PR-200 SIGNAL", "club-term-toast activo", now - 400);
        if (demo_panel >= 1 && demo_panel <= 3) {
            panel_open_tab(app.panel, demo_panel - 1, now);
        }
        fx_update(app.fx, now - 120);
        fx_update(app.fx, now - 80);
        fx_update(app.fx, now - 40);
        fx_update(app.fx, now);

        render_frame(&app, now);

        int rc = gfx_save_ppm(&app.surf, demo_ppm);
        if (rc == 0) printf("club-term: demo render guardado en %s (%dx%d)\n", demo_ppm, app.surf.w, app.surf.h);
        else fprintf(stderr, "club-term: error guardando %s\n", demo_ppm);

        vt_destroy(app.vt);
        panel_destroy(app.panel);
        fx_destroy(app.fx);
        diag_feed_shutdown();
        free(app.surf.px);
        return rc == 0 ? 0 : 1;
    }

    /* Pick backend */
    backend_t *be = NULL;
#ifdef HAVE_SDL2
    bool has_gui = (getenv("DISPLAY") != NULL || getenv("WAYLAND_DISPLAY") != NULL);
    if (force_mode == 1 || (force_mode == 0 && has_gui)) {
        be = backend_sdl_create();
    }
#endif
    if (!be) {
        if (force_mode == 1) {
            fprintf(stderr, "club-term: compilado sin soporte SDL2 (recompila sin NO_SDL=1)\n");
            return 1;
        }
        be = backend_fb_create();
    }

    int fb_w = 0, fb_h = 0;
    if (be->init(be, &bcfg, &fb_w, &fb_h) != 0) {
        free(be);
        return 1;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    app_t app;
    memset(&app, 0, sizeof(app));
    app.pty.master_fd   = -1;
    app.pty.child_pid   = -1;
    app.hud_mode        = hud_mode;
    app.fx_mode         = fx_mode;
    app.scanlines       = scanlines;
    app.respawn         = respawn;
    app.shell           = shell;
    app.boot_log_path   = boot_log;
    app.boot_state_path = boot_state;
    app.ctl_fifo_path   = ctl_fifo;
    app.ctl_fifo_fd     = -1;
    app.running         = true;
    app.need_redraw     = true;
    app.surf.w          = fb_w;
    app.surf.h          = fb_h;
    app.surf.px         = calloc((size_t)fb_w * (size_t)fb_h, sizeof(uint32_t));
    app.fx              = fx_create();
    app.panel           = panel_create();

    ctl_fifo_init(&app);
    diag_feed_init(&app.diag, diag_bin);

    rect_t in = hud_term_inner_rect(fb_w, fb_h, app.hud_mode);
    app.vt = vt_create(in.w / CELL_W, in.h / CELL_H, 1000);
    vt_set_emoji_cb(app.vt, on_vt_emoji, &app);
    vt_set_line_cb(app.vt, on_vt_line, &app);

    uint64_t start_now = monotonic_ms();
    bool is_boot_mode = (boot_log != NULL && boot_log[0] != '\0');

    if (is_boot_mode && read_boot_state(boot_state) == 0) {
        app.booting = true;
        app.boot_start_ms = start_now;
        const char *hdr =
            "\033[1;36m 🚀 codeclub PR-200 · arranque en vivo\033[0m\r\n"
            "\033[2m    Alt+F1: tty1 rescate · Enter: ir a sesion · F10: Diag · F12: HUD · F11: FX\033[0m\r\n"
            "\033[2;34m ────────────────────────────────────────────────────────────────────────\033[0m\r\n";
        vt_feed(app.vt, (const uint8_t *)hdr, strlen(hdr), start_now);
        poll_boot_log(&app, start_now);
    } else {
        if (!start_session_pty(&app, is_boot_mode)) {
            ctl_fifo_shutdown(&app);
            be->shutdown(be);
            free(be);
            vt_destroy(app.vt);
            panel_destroy(app.panel);
            fx_destroy(app.fx);
            free(app.surf.px);
            return 1;
        }
        const char *welcome = "\033[1;36m🎮 club-term " CLUB_TERM_VERSION "\033[0m · "
                              "\033[2mF12:HUD · F11:FX · F10:Diag · F9:CRT · F8:Captura · 🔥🚀🐧\033[0m\r\n";
        vt_feed(app.vt, (const uint8_t *)welcome, strlen(welcome), start_now);
    }

    backend_cb_t cb = {
        .on_input            = cb_input,
        .on_toggle_hud       = cb_toggle_hud,
        .on_toggle_fx        = cb_toggle_fx,
        .on_toggle_scanlines = cb_toggle_scanlines,
        .on_toggle_panel     = cb_toggle_panel,
        .on_screenshot       = cb_screenshot,
        .on_scroll           = cb_scroll,
        .on_resize           = cb_resize,
        .on_quit             = cb_quit,
        .ud                  = &app,
    };

    uint64_t last_hud_tick = 0;
    uint8_t  io_buf[4096];

    while (app.running && !g_sig_stop) {
        uint64_t pre_now = monotonic_ms();
        bool animating = fx_is_active(app.fx, pre_now) ||
                         (app.fx_mode != FX_OFF && vt_has_active_anim(app.vt, pre_now));

        be->poll_events(be, &cb, animating ? 14 : 28);
        uint64_t now = monotonic_ms();

        /* Phase 1: early-boot log follower -> automatic handoff to login/shell */
        if (app.booting) {
            if (now - app.last_boot_poll_ms >= 80) {
                app.last_boot_poll_ms = now;
                poll_boot_log(&app, now);
                int bst = read_boot_state(app.boot_state_path);
                if (bst > 0 || app.boot_skip_req || (now - app.boot_start_ms) > 90000ULL) {
                    poll_boot_log(&app, now);
                    app.booting = false;
                    const char *ready_msg = (bst == 2)
                        ? "\r\n\033[1;33m ⚠️  Sistema listo (degradado) — iniciando sesion...\033[0m\r\n\r\n"
                        : "\r\n\033[1;32m ✅  Sistema listo — iniciando sesion...\033[0m\r\n\r\n";
                    vt_feed(app.vt, (const uint8_t *)ready_msg, strlen(ready_msg), now);

                    if (app.fx_mode == FX_FULL) {
                        rect_t cur_in = hud_term_inner_rect(app.surf.w, app.surf.h, app.hud_mode);
                        int cx = 0, cy = 0;
                        vt_cursor_pos(app.vt, &cx, &cy);
                        fx_spawn_enter_burst(app.fx, cur_in.x + 120, cur_in.y + cy * CELL_H, true);
                    }
                    fx_push_toast(app.fx, bst == 2 ? 0x26A0u : 0x1F680u,
                                  bst == 2 ? COL_WARN : COL_OK,
                                  bst == 2 ? "BOOT DEGRADED" : "BOOT COMPLETE",
                                  "Alt+F1: tty1 rescate", now);

                    if (!start_session_pty(&app, true)) {
                        app.running = false;
                    }
                    app.need_redraw = true;
                }
            }
        } else {
            /* Phase 2: live PTY session (with optional respawn on logout) */
            for (int iter = 0; iter < 16; iter++) {
                int n = pty_read(&app.pty, io_buf, sizeof(io_buf));
                if (n > 0) {
                    vt_feed(app.vt, io_buf, (size_t)n, now);
                    app.need_redraw = true;
                } else if (n < 0) {
                    if (!pty_child_alive(&app.pty)) {
                        pty_close(&app.pty);
                        if (app.respawn && !g_sig_stop) {
                            usleep(300000);
                            const char *clr = "\033[2J\033[H\033[1;36m🔒 Sesion cerrada — nuevo login\033[0m\r\n\r\n";
                            vt_feed(app.vt, (const uint8_t *)clr, strlen(clr), monotonic_ms());
                            if (!start_session_pty(&app, is_boot_mode)) app.running = false;
                            app.need_redraw = true;
                        } else {
                            app.running = false;
                        }
                    }
                    break;
                } else {
                    break;
                }
            }
        }

        ctl_fifo_poll(&app, now);
        panel_poll(app.panel, now);
        diag_feed_poll(&app.diag, now);
        if (app.diag.alert_pending) {
            app.diag.alert_pending = false;
            fx_push_toast(app.fx, app.diag.alert_emoji, app.diag.alert_col,
                          app.diag.alert_title, app.diag.alert_msg, now);
            app.need_redraw = true;
        }

        fx_update(app.fx, now);
        if (fx_is_active(app.fx, now) || (app.fx_mode != FX_OFF && vt_has_active_anim(app.vt, now))) {
            app.need_redraw = true;
        }

        if (now - last_hud_tick >= 500) {
            last_hud_tick = now;
            app.need_redraw = true;
        }

        if ((app.need_redraw || vt_is_dirty(app.vt)) && be->is_active(be)) {
            render_frame(&app, now);
            be->present(be, &app.surf);
            vt_clear_dirty(app.vt);
            app.need_redraw = false;
        }
    }

    pty_close(&app.pty);
    ctl_fifo_shutdown(&app);
    diag_feed_shutdown();
    be->shutdown(be);
    free(be);
    vt_destroy(app.vt);
    panel_destroy(app.panel);
    fx_destroy(app.fx);
    free(app.surf.px);
    return 0;
}

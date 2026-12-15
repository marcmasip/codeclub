#define _POSIX_C_SOURCE 200809L
#include "xterm.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void opts_init_defaults(win_opts_t *o) {
    memset(o, 0, sizeof(*o));
    o->cols       = CFG_DEFAULT_COLS;
    o->rows       = CFG_DEFAULT_ROWS;
    o->opacity    = CFG_BG_OPACITY;
    o->parallax   = CFG_PARALLAX_STRENGTH;
    o->bg_dim     = CFG_BG_DIM;
    o->font_gamma = CFG_FONT_GAMMA;
    o->font_boost = CFG_FONT_BOOST;
    o->fx_mode    = (fx_mode_t)CFG_FX_DEFAULT;
    o->particles  = (CFG_PARTICLES_DEFAULT != 0);
    o->bg_pause_unfocused = (CFG_BG_PAUSE_UNFOCUSED != 0);
    o->cursor_blink       = (CFG_CURSOR_BLINK != 0);
    o->bg_idle_ms         = CFG_BG_IDLE_PAUSE_MS;
    o->standalone = false;
    snprintf(o->bg_spec, sizeof(o->bg_spec), "%s", CFG_BG_DEFAULT);
    snprintf(o->icon_spec, sizeof(o->icon_spec), "logo");
    snprintf(o->title, sizeof(o->title), "%s", CLUB_XTERM_DEFAULT_TITLE);
}

static void print_usage(const char *prog) {
    fprintf(stderr,
            "club-xterm %s — Lightweight GPU-accelerated X11 terminal\n"
            "Usage: %s [options] [-e command args...]\n"
            "Options:\n"
            "  --helpnice                   Full-color overview & quick reference\n"
            "  --atlas <file.catlas>        Load baked font+emoji atlas\n"
            "  --bg <spec>                  Background: none | shader:nebula|aurora|grid|matrix | file.gif | file.glsl\n"
            "  --dim / --bg-dim <0..0.96>   Darken background for text contrast (default %.2f)\n"
            "  --icon <logo|emoji>          Window taskbar icon (baked logo.png or emoji e.g. 🚀 🐳 🔥)\n"
            "  --font-gamma <0.6..2.2>      Font stem darkening gamma (default %.2f)\n"
            "  --font-boost <0.8..1.5>      Font contrast boost (default %.2f)\n"
            "  --particles / --no-particles Toggle GPU typing sparks (default %s)\n"
            "  --bg-idle <ms>               Pause animated BG after N ms idle, 0=never (default %u)\n"
            "  --no-cursor-blink            Use steady non-blinking cursor\n"
            "  --cols <N> / --rows <N>      Initial grid size (default %dx%d)\n"
            "  --opacity <0..1>             Window opacity under compositor (default %.2f)\n"
            "  --parallax <0..1>            Parallax strength (default %.2f)\n"
            "  --fx <off|subtle|full|crt>   Optional visual FX preset (default off)\n"
            "  --title <str>                Window title\n"
            "  --cwd <dir>                  Initial working directory\n"
            "  --standalone                 Force separate process (skip shared-VRAM daemon)\n"
            "  -e <cmd ...>                 Execute command instead of $SHELL\n"
            "Hotkeys:\n"
            "  Right-Click                  GPU HUD Context Menu (auto [Key] shortcuts)\n"
            "  Ctrl+Shift+C / V             Copy / Paste (CLIPBOARD + bracketed paste)\n"
            "  Ctrl+Shift+F                 Incremental search across scrollback\n"
            "  Ctrl+Shift+N                 Open new window (shared EGL/VRAM context)\n"
            "  Ctrl+Shift+B                 Cycle built-in shader backgrounds\n"
            "  Ctrl+Shift+[ / ]             Darken / brighten background dim live\n"
            "  Ctrl+Shift+X                 Cycle FX preset (off/subtle/full/crt)\n"
            "  Ctrl+ / Ctrl- / Ctrl+0       Live crisp font zoom (12/14/15/16/18px) or Ctrl+Wheel\n"
            "  Ctrl+Left-Click              Open URL under cursor directly\n"
            "  Alt+Drag                     Rectangular block selection\n"
            "  Shift+Mouse                  Bypass app mouse capture (tmux/vim)\n"
            "  Shift+PgUp / PgDn            Scroll history\n",
            CLUB_XTERM_VERSION, prog,
            (double)CFG_BG_DIM, (double)CFG_FONT_GAMMA, (double)CFG_FONT_BOOST,
            CFG_PARTICLES_DEFAULT ? "on" : "off",
            CFG_BG_IDLE_PAUSE_MS,
            CFG_DEFAULT_COLS, CFG_DEFAULT_ROWS,
            (double)CFG_BG_OPACITY, (double)CFG_PARALLAX_STRENGTH);
}

static void print_help_nice(void) {
    printf(
        "\n"
        "  \x1b[38;2;86;227;159m╔════════════════════════════════════════════════════════════════════════╗\x1b[0m\n"
        "  \x1b[38;2;86;227;159m║\x1b[0m  \x1b[1;38;2;86;227;159m   ___\x1b[0m     \x1b[1;38;2;56;217;255mCLUB-XTERM %s\x1b[0m  \x1b[38;2;255;216;77m·  Lightweight GPU X11 Terminal\x1b[0m          \x1b[38;2;86;227;159m║\x1b[0m\n"
        "  \x1b[38;2;86;227;159m║\x1b[0m  \x1b[1;38;2;86;227;159m  (o_>\x1b[0m     \x1b[3;38;2;148;163;184m\"Understanding over abstraction · Intent over excess\"\x1b[0m      \x1b[38;2;86;227;159m║\x1b[0m\n"
        "  \x1b[38;2;86;227;159m║\x1b[0m  \x1b[1;38;2;56;217;255m  />_\\\x1b[0m     \x1b[38;2;226;232;240mPure C11 · X11 / EGL / GLES 3.0 · <200 KB · 3 draw calls\x1b[0m   \x1b[38;2;86;227;159m║\x1b[0m\n"
        "  \x1b[38;2;86;227;159m╚════════════════════════════════════════════════════════════════════════╝\x1b[0m\n"
        "\n"
        "  \x1b[1;38;2;255;216;77mTHE IDEA\x1b[0m\n"
        "  \x1b[38;2;226;232;240mA lightweight sidequest for a fast, practical, good-looking X11 shell.\x1b[0m\n"
        "  \x1b[1;38;2;86;227;159mclub-xterm\x1b[0m\x1b[38;2;226;232;240m builds in \x1b[1m<1s\x1b[0m\x1b[38;2;226;232;240m, links only \x1b[1;38;2;56;217;255mX11/EGL/GLESv2\x1b[0m\x1b[38;2;226;232;240m, shares one EGL\x1b[0m\n"
        "  \x1b[38;2;226;232;240mcontext (\x1b[1;38;2;86;227;159m~2 ms\x1b[0m\x1b[38;2;226;232;240m handoff), and bakes Hack + \x1b[1m1,273 color emojis\x1b[0m\x1b[38;2;226;232;240m.\x1b[0m 🐧 🚀 🐳 🦜\n"
        "\n"
        "  \x1b[1;38;2;56;217;255mENGINE & VISUALS\x1b[0m\n"
        "  \x1b[38;2;86;227;159m●\x1b[0m \x1b[1mCell-Grid Shader\x1b[0m  \x1b[1mBold\x1b[0m · \x1b[3mItalic\x1b[0m · \x1b[4:2mDouble\x1b[0m · \x1b[4:3;31mUndercurl\x1b[0m · \x1b[53mOverline\x1b[0m · \x1b[9mStrike\x1b[0m\n"
        "  \x1b[38;2;86;227;159m●\x1b[0m \x1b[1mBackdrops & Idle\x1b[0m  4 GLSL shaders · cached FBO · \x1b[1m~2 MB\x1b[0m GIF · \x1b[1m0%%\x1b[0m idle\n"
        "  \x1b[38;2;86;227;159m●\x1b[0m \x1b[1mShared Daemon\x1b[0m     1 process, N windows sharing atlas, BG cache & EGL\n"
        "  \x1b[38;2;86;227;159m●\x1b[0m \x1b[1mGPU HUD & FX\x1b[0m      \x1b[38;2;255;216;77m[K]\x1b[0mey menu · Selection HUD · typing sparks · OSC 52\n"
        "\n"
        "  \x1b[1;38;2;56;217;255mQUICK CONTROLS\x1b[0m\n"
        "  \x1b[1;38;2;255;216;77mRight-Click\x1b[0m       GPU HUD menu (press the \x1b[4;38;2;255;216;77munderlined\x1b[0m letter to fire)\n"
        "  \x1b[1;38;2;255;216;77mCtrl+Shift+C / V\x1b[0m  Copy / Paste (CLIPBOARD + Bracketed Paste)\n"
        "  \x1b[1;38;2;255;216;77mCtrl+Shift+F / N\x1b[0m  Search 10k scrollback  ·  New shared-VRAM window\n"
        "  \x1b[1;38;2;255;216;77mCtrl+Shift+B / X\x1b[0m  Cycle GLSL shaders  ·  Optional FX (off/subtle/full/crt)\n"
        "  \x1b[1;38;2;255;216;77mCtrl+Shift+[ / ]\x1b[0m  Adjust background dim (\x1b[3m--dim\x1b[0m) live\n"
        "  \x1b[1;38;2;255;216;77mCtrl+ / - / 0\x1b[0m     Crisp font zoom (12/14/15/16/18 px) or Ctrl+Wheel\n"
        "  \x1b[1;38;2;255;216;77mCtrl+Left-Click\x1b[0m   Open URL under cursor  ·  \x1b[1;38;2;255;216;77mAlt+Drag\x1b[0m block select\n"
        "\n"
        "  \x1b[1;38;2;56;217;255mEXAMPLES\x1b[0m                                                  "
        "\x1b[90;40m▀▀\x1b[91;41m▀▀\x1b[92;42m▀▀\x1b[93;43m▀▀\x1b[94;44m▀▀\x1b[95;45m▀▀\x1b[96;46m▀▀\x1b[97;47m▀▀\x1b[0m\n"
        "  \x1b[38;2;148;163;184m$\x1b[0m club-xterm --bg shader:grid --dim 0.58 --icon 🚀\n"
        "  \x1b[38;2;148;163;184m$\x1b[0m club-xterm --bg shader:aurora --icon 🐳 --title Docker\n"
        "  \x1b[38;2;148;163;184m$\x1b[0m club-xterm --bg /usr/share/club/backgrounds-term/molino.gif --dim 0.72\n",
        CLUB_XTERM_VERSION
    );
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);

    win_opts_t opts;
    opts_init_defaults(&opts);
    conf_load_user_file(&opts);

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--helpnice") == 0) {
            print_help_nice();
            return 0;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--atlas") == 0 && i + 1 < argc) {
            snprintf(opts.atlas_path, sizeof(opts.atlas_path), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--bg") == 0 && i + 1 < argc) {
            snprintf(opts.bg_spec, sizeof(opts.bg_spec), "%s", argv[++i]);
        } else if ((strcmp(argv[i], "--bg-dim") == 0 || strcmp(argv[i], "--dim") == 0) && i + 1 < argc) {
            opts.bg_dim = (float)atof(argv[++i]);
            if (opts.bg_dim < 0.0f) opts.bg_dim = 0.0f;
            if (opts.bg_dim > 0.96f) opts.bg_dim = 0.96f;
        } else if (strcmp(argv[i], "--icon") == 0 && i + 1 < argc) {
            snprintf(opts.icon_spec, sizeof(opts.icon_spec), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--font-gamma") == 0 && i + 1 < argc) {
            opts.font_gamma = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--font-boost") == 0 && i + 1 < argc) {
            opts.font_boost = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--particles") == 0) {
            opts.particles = true;
        } else if (strcmp(argv[i], "--no-particles") == 0) {
            opts.particles = false;
        } else if (strcmp(argv[i], "--bg-idle") == 0 && i + 1 < argc) {
            int ms = atoi(argv[++i]);
            opts.bg_idle_ms = (ms > 0) ? (uint32_t)ms : 0u;
        } else if (strcmp(argv[i], "--no-cursor-blink") == 0) {
            opts.cursor_blink = false;
        } else if (strcmp(argv[i], "--standalone") == 0) {
            opts.standalone = true;
        } else if (strcmp(argv[i], "--cols") == 0 && i + 1 < argc) {
            opts.cols = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--rows") == 0 && i + 1 < argc) {
            opts.rows = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--opacity") == 0 && i + 1 < argc) {
            opts.opacity = (float)atof(argv[++i]);
            if (opts.opacity < 0.1f) opts.opacity = 0.1f;
            if (opts.opacity > 1.0f) opts.opacity = 1.0f;
        } else if (strcmp(argv[i], "--parallax") == 0 && i + 1 < argc) {
            opts.parallax = (float)atof(argv[++i]);
            if (opts.parallax < 0.0f) opts.parallax = 0.0f;
            if (opts.parallax > 2.0f) opts.parallax = 2.0f;
        } else if (strcmp(argv[i], "--fx") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "off") == 0) opts.fx_mode = FX_OFF;
            else if (strcmp(v, "subtle") == 0) opts.fx_mode = FX_SUBTLE;
            else if (strcmp(v, "full") == 0) opts.fx_mode = FX_FULL;
            else if (strcmp(v, "crt") == 0) opts.fx_mode = FX_CRT;
        } else if (strcmp(argv[i], "--title") == 0 && i + 1 < argc) {
            snprintf(opts.title, sizeof(opts.title), "%s", argv[++i]);
            opts.title_locked = (opts.title[0] != '\0');
        } else if (strcmp(argv[i], "--cwd") == 0 && i + 1 < argc) {
            snprintf(opts.cwd, sizeof(opts.cwd), "%s", argv[++i]);
        } else if (strcmp(argv[i], "-e") == 0 && i + 1 < argc) {
            for (int j = i + 1; j < argc && opts.exec_argc < 31; j++) {
                opts.exec_argv[opts.exec_argc++] = argv[j];
            }
            opts.exec_argv[opts.exec_argc] = NULL;
            break;
        }
    }

    int ipc_fd = -1;
    if (!opts.standalone && opts.atlas_path[0] == '\0') {
        if (ipc_try_send_spawn(&opts)) {
            return 0;
        }
        ipc_fd = ipc_server_listen();
    }

    app_state_t *app = x11_app_create(opts.atlas_path, ipc_fd);
    if (!app) {
        ipc_server_close(ipc_fd);
        return 1;
    }

    if (!x11_win_open(app, &opts)) {
        x11_app_destroy(app);
        return 1;
    }

    int rc = x11_app_run(app);
    x11_app_destroy(app);
    return rc;
}

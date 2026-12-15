#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "xterm.h"
#include "logo_icon.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>

#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAX_WINDOWS 64

struct win_state {
    app_state_t *app;
    Window       xwin;
    XIC          xic;
    EGLSurface   egl_surf;
    gpu_win_t    gpu;
    vt_t        *vt;
    pty_t        pty;
    win_opts_t   opts;

    int          fb_w, fb_h;
    int          atlas_idx;
    int          font_px;
    bool         focused;
    bool         mapped;
    bool         obscured;
    bool         hidden;
    bool         pointer_motion_on;
    bool         last_cursor_blink_on;
    bool         need_redraw;
    bool         cwd_dirty;
    uint64_t     last_input_ms;
    uint64_t     last_activity_ms;
    uint64_t     last_scroll_ms;
    uint64_t     bell_until_ms;
    uint64_t     last_draw_ms;
    uint64_t     next_bg_ms;
    uint64_t     bg_anim_ms;
    uint64_t     bg_last_tick_ms;
    int          last_gif_frame;

    /* Smooth mouse + scroll parallax state */
    float        target_px, target_py;
    float        cur_px, cur_py;

    /* Mouse selection & click timing */
    bool          selecting;
    bool          sel_moved;
    int           sel_down_px, sel_down_py;
    int           sel_anchor_col, sel_anchor_row;
    vt_sel_mode_t sel_anchor_mode;
    uint64_t      last_click_ms;
    int           last_click_col, last_click_row;
    int           click_count;

    /* INCR clipboard paste accumulator */
    bool         incr_active;
    char        *incr_buf;
    size_t       incr_len;
    size_t       incr_cap;

    /* HUD overlays (context menu, search bar, toast), BG asset & GPU particles */
    bg_asset_t  *bg_asset;
    fx_parts_t   parts;
    hud_menu_t   menu;
    hud_search_t search;
    hud_toast_t  toast;

    char         cur_cwd[512];
    char         cur_title[256];
    uint64_t     last_osc_title_ms;
    uint64_t     last_cwd_poll_ms;
};

struct app_state {
    Display      *dpy;
    int           screen;
    int           ipc_listen_fd;
    XIM           xim;

    Atom          atom_wm_delete;
    Atom          atom_net_wm_name;
    Atom          atom_net_wm_icon_name;
    Atom          atom_net_wm_icon;
    Atom          atom_net_wm_state;
    Atom          atom_net_wm_state_hidden;
    Atom          atom_utf8_string;
    Atom          atom_clipboard;
    Atom          atom_primary;
    Atom          atom_targets;
    Atom          atom_incr;
    Atom          atom_sel_prop;

    /* Owned selection buffers (shared across all windows in this process) */
    char         *clip_buf;
    size_t        clip_len;
    char         *prim_buf;
    size_t        prim_len;

    XVisualInfo  *vis_info;
    Colormap      colormap;
    bool          has_alpha;

    EGLDisplay    egl_dpy;
    EGLConfig     egl_cfg;
    EGLContext    egl_ctx;
    EGLSurface    cur_egl_surf;

    Cursor        cur_ibeam;
    Cursor        cur_arrow;
    char          initial_atlas_path[512];
    gpu_shared_t  gpu;
    uint64_t      start_ms;

    win_state_t  *wins[MAX_WINDOWS];
    int           win_count;
};

uint64_t club_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000u);
}

static const long WIN_BASE_EVENT_MASK =
    ExposureMask | StructureNotifyMask | VisibilityChangeMask |
    KeyPressMask | FocusChangeMask | ButtonPressMask |
    ButtonReleaseMask | ButtonMotionMask | PropertyChangeMask;

static void win_sync_pointer_mask(app_state_t *app, win_state_t *w) {
    if (!app || !w || !w->xwin) return;
    bool want = (w->opts.parallax > 0.0f) || w->menu.open ||
                (w->vt && vt_mouse_mode(w->vt) >= 1003);
    if (want == w->pointer_motion_on) return;
    w->pointer_motion_on = want;
    XSelectInput(app->dpy, w->xwin, WIN_BASE_EVENT_MASK | (want ? PointerMotionMask : 0));
}

static void win_note_activity(win_state_t *w, uint64_t now) {
    if (!w) return;
    if (w->opts.bg_idle_ms > 0u && now >= w->last_activity_ms &&
        (now - w->last_activity_ms) >= (uint64_t)w->opts.bg_idle_ms) {
        /* Waking from idle pause: reset tick anchor so animation resumes without a jump */
        w->bg_last_tick_ms = now;
    }
    w->last_activity_ms = now;
}

static void ensure_egl_current(app_state_t *app, EGLSurface surf) {
    if (app->cur_egl_surf == surf) return;
    eglMakeCurrent(app->egl_dpy, surf, surf, app->egl_ctx);
    app->cur_egl_surf = surf;
}

static bool strip_home_prefix(const char *cwd, const char *home, char *out, size_t sz) {
    if (!home || !home[0]) return false;
    size_t hlen = strlen(home);
    while (hlen > 1 && home[hlen - 1] == '/') hlen--;
    if (strncmp(cwd, home, hlen) == 0 && (cwd[hlen] == '\0' || cwd[hlen] == '/')) {
        if (cwd[hlen] == '\0') snprintf(out, sz, "~");
        else                   snprintf(out, sz, "~%s", cwd + hlen);
        return true;
    }
    return false;
}

static void format_cwd_title(const char *cwd, char *out, size_t sz) {
    if (!cwd || !cwd[0]) {
        snprintf(out, sz, "%s", CLUB_XTERM_DEFAULT_TITLE);
        return;
    }
    const char *home = getenv("HOME");
    if (home && home[0]) {
        if (strip_home_prefix(cwd, home, out, sz)) return;
        char real_home[PATH_MAX];
        if (realpath(home, real_home) && strip_home_prefix(cwd, real_home, out, sz)) return;
    }
    snprintf(out, sz, "%s", cwd);
}

static void set_window_title(app_state_t *app, win_state_t *w, const char *title) {
    if (!title || !title[0]) title = CLUB_XTERM_DEFAULT_TITLE;
    if (strcmp(w->cur_title, title) == 0) return;
    snprintf(w->cur_title, sizeof(w->cur_title), "%s", title);
    XStoreName(app->dpy, w->xwin, w->cur_title);
    XSetIconName(app->dpy, w->xwin, w->cur_title);
    XChangeProperty(app->dpy, w->xwin, app->atom_net_wm_name, app->atom_utf8_string,
                    8, PropModeReplace, (const unsigned char *)w->cur_title, (int)strlen(w->cur_title));
    XChangeProperty(app->dpy, w->xwin, app->atom_net_wm_icon_name, app->atom_utf8_string,
                    8, PropModeReplace, (const unsigned char *)w->cur_title, (int)strlen(w->cur_title));
    XFlush(app->dpy);
}

static uint32_t utf8_first_cp(const char *s) {
    const uint8_t *p = (const uint8_t *)s;
    if (!p || !*p) return 0;
    if (p[0] < 0x80) return p[0];
    if ((p[0] & 0xE0) == 0xC0 && p[1]) return ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
    if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2])
        return ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
    if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3])
        return ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
               ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
    return 0;
}

static void set_window_icon(app_state_t *app, win_state_t *w, const catlas_t *atlas, const char *icon_spec) {
    /* Optional emoji window icon directly from our baked .catlas RGBA emojis! */
    if (icon_spec && icon_spec[0] && strcmp(icon_spec, "logo") != 0 &&
        atlas && (atlas->hdr.flags & CATLAS_FLAG_RGBA) && atlas->pixels) {
        uint32_t cp = utf8_first_cp(icon_spec);
        bool is_col = false, is_wide = false;
        uint16_t gid = atlas_lookup(atlas, cp, false, false, &is_col, &is_wide);
        if (cp >= 0x80 && is_col) {
            const int sz = 32;
            unsigned long prop[2 + 32 * 32];
            prop[0] = (unsigned long)sz;
            prop[1] = (unsigned long)sz;
            int cw = atlas->hdr.cell_w;
            int ch = atlas->hdr.cell_h;
            int sw = is_wide ? cw * 2 : cw;
            int sh = ch;
            int sx0 = (gid % atlas->hdr.cols) * cw;
            int sy0 = (gid / atlas->hdr.cols) * ch;

            for (int y = 0; y < sz; y++) {
                float dy = (float)y - 15.5f;
                for (int x = 0; x < sz; x++) {
                    float dx = (float)x - 15.5f;
                    float r = sqrtf(dx * dx + dy * dy);
                    uint32_t bg = 0;
                    if (r < 15.5f) {
                        bg = (r > 13.8f) ? 0xFF56E39Fu : 0xF00B1C28u;
                    }
                    uint32_t out = bg;
                    if (x >= 4 && x < 28 && y >= 4 && y < 28) {
                        int ex = ((x - 4) * sw) / 24;
                        int ey = ((y - 4) * sh) / 24;
                        if (ex >= 0 && ex < sw && ey >= 0 && ey < sh) {
                            size_t off = ((size_t)(sy0 + ey) * (size_t)atlas->hdr.atlas_w + (size_t)(sx0 + ex)) * 4u;
                            uint8_t er = atlas->pixels[off + 0];
                            uint8_t eg = atlas->pixels[off + 1];
                            uint8_t eb = atlas->pixels[off + 2];
                            uint8_t ea = atlas->pixels[off + 3];
                            if (ea > 0) {
                                uint8_t br  = (uint8_t)((bg >> 16) & 0xFFu);
                                uint8_t bgc = (uint8_t)((bg >>  8) & 0xFFu);
                                uint8_t bb  = (uint8_t)( bg        & 0xFFu);
                                uint8_t rr  = (uint8_t)((er * ea + br  * (255 - ea)) / 255);
                                uint8_t rg  = (uint8_t)((eg * ea + bgc * (255 - ea)) / 255);
                                uint8_t rb  = (uint8_t)((eb * ea + bb  * (255 - ea)) / 255);
                                uint8_t ra  = (uint8_t)(ea > ((bg >> 24) & 0xFFu) ? ea : ((bg >> 24) & 0xFFu));
                                out = ((uint32_t)ra << 24) | ((uint32_t)rr << 16) | ((uint32_t)rg << 8) | rb;
                            }
                        }
                    }
                    prop[2 + y * sz + x] = (unsigned long)out;
                }
            }
            XChangeProperty(app->dpy, w->xwin, app->atom_net_wm_icon, XA_CARDINAL, 32,
                            PropModeReplace, (const unsigned char *)prop, 2 + sz * sz);
            return;
        }
    }

    /* Default: baked club-xterm logo.png (48x48 + 24x24 ARGB) */
    const size_t n48 = 48 * 48, n24 = 24 * 24;
    const size_t total = 2 + n48 + 2 + n24;
    unsigned long *prop = malloc(total * sizeof(unsigned long));
    if (!prop) return;
    size_t k = 0;
    prop[k++] = 48; prop[k++] = 48;
    for (size_t i = 0; i < n48; i++) prop[k++] = (unsigned long)g_logo_icon_48[i];
    prop[k++] = 24; prop[k++] = 24;
    for (size_t i = 0; i < n24; i++) prop[k++] = (unsigned long)g_logo_icon_24[i];
    XChangeProperty(app->dpy, w->xwin, app->atom_net_wm_icon, XA_CARDINAL, 32,
                    PropModeReplace, (const unsigned char *)prop, (int)total);
    free(prop);
}

static void on_vt_title(void *ud, const char *title) {
    win_state_t *w = (win_state_t *)ud;
    if (w->opts.title_locked) return;
    w->last_osc_title_ms = club_now_ms();
    set_window_title(w->app, w, title);
}

static void on_vt_cwd(void *ud, const char *cwd) {
    win_state_t *w = (win_state_t *)ud;
    if (!cwd || !cwd[0]) return;
    snprintf(w->cur_cwd, sizeof(w->cur_cwd), "%s", cwd);
    w->cwd_dirty = false;
    if (!w->opts.title_locked) {
        uint64_t now = club_now_ms();
        if (w->last_osc_title_ms == 0 || now - w->last_osc_title_ms > 500u) {
            char tbuf[256];
            format_cwd_title(w->cur_cwd, tbuf, sizeof(tbuf));
            set_window_title(w->app, w, tbuf);
        }
    }
}

static void sync_child_cwd(app_state_t *app, win_state_t *w, uint64_t now, bool force) {
    if (!w || w->pty.child_pid <= 0) return;
    if (!force && (w->opts.title_locked || !w->cwd_dirty)) {
        if (!force && w->opts.title_locked) w->cwd_dirty = false;
        return;
    }
    if (!force && now - w->last_cwd_poll_ms < 750u) return;
    w->last_cwd_poll_ms = now;
    w->cwd_dirty = false;

    char linkpath[64], buf[512];
    snprintf(linkpath, sizeof(linkpath), "/proc/%d/cwd", w->pty.child_pid);
    ssize_t n = readlink(linkpath, buf, sizeof(buf) - 1);
    if (n <= 0) return;
    buf[n] = '\0';
    if (strcmp(buf, w->cur_cwd) == 0) return;

    snprintf(w->cur_cwd, sizeof(w->cur_cwd), "%s", buf);
    if (!w->opts.title_locked &&
        (w->last_osc_title_ms == 0 || now - w->last_osc_title_ms > 1500u)) {
        char tbuf[256];
        format_cwd_title(w->cur_cwd, tbuf, sizeof(tbuf));
        set_window_title(app, w, tbuf);
    }
}

static const catlas_t *win_atlas(const app_state_t *app, const win_state_t *w) {
    int idx = (w && w->atlas_idx >= 0 && w->atlas_idx < GPU_MAX_ATLAS_SLOTS && app->gpu.atlases[w->atlas_idx].loaded)
              ? w->atlas_idx : app->gpu.default_atlas_idx;
    return &app->gpu.atlases[idx].atlas;
}

static void on_vt_bell(void *ud) {
    win_state_t *w = (win_state_t *)ud;
    w->bell_until_ms = club_now_ms() + 180u;
    w->need_redraw = true;
}

static void set_selection_owner(app_state_t *app, win_state_t *w, Atom sel_atom,
                                const char *text, size_t len);

static void on_vt_osc52(void *ud, const char *utf8, size_t len) {
    win_state_t *w = (win_state_t *)ud;
    if (!utf8 || len == 0) return;
    set_selection_owner(w->app, w, w->app->atom_clipboard, utf8, len);
    char msg[64];
    snprintf(msg, sizeof(msg), "OSC 52: Copied %zu chars", len);
    hud_toast_push(&w->toast, msg, CFG_COL_OK, club_now_ms());
    w->need_redraw = true;
}

static void win_apply_zoom(app_state_t *app, win_state_t *w, int delta_step, bool reset) {
    static const int sizes[] = { 12, 14, 15, 16, 18 };
    const int n = (int)(sizeof(sizes) / sizeof(sizes[0]));
    int target_px = CFG_DEFAULT_FONT_SIZE;
    if (!reset) {
        int cur_idx = 1;
        for (int i = 0; i < n; i++) {
            if (sizes[i] == w->font_px) { cur_idx = i; break; }
        }
        int next = cur_idx + delta_step;
        if (next < 0) next = 0;
        if (next >= n) next = n - 1;
        target_px = sizes[next];
    }

    ensure_egl_current(app, w->egl_surf);
    int slot = gpu_shared_load_size(&app->gpu, target_px);
    if (slot < 0) {
        hud_toast_push(&w->toast, "Atlas size not baked (run make atlas)", CFG_COL_GOLD, club_now_ms());
        w->need_redraw = true;
        return;
    }

    w->atlas_idx = slot;
    w->font_px   = target_px;
    const catlas_t *a = win_atlas(app, w);
    vt_set_atlas(w->vt, a);

    int cols = (w->fb_w - CFG_PAD_X * 2) / a->hdr.cell_w;
    int rows = (w->fb_h - CFG_PAD_Y * 2) / a->hdr.cell_h;
    if (cols < 10) cols = 10;
    if (rows < 4)  rows = 4;
    if (cols != vt_cols(w->vt) || rows != vt_rows(w->vt)) {
        vt_resize(w->vt, cols, rows);
        pty_resize(&w->pty, cols, rows, a->hdr.cell_w, a->hdr.cell_h);
    }

    char msg[64];
    snprintf(msg, sizeof(msg), "Font: %dpx (%ux%u)", target_px, a->hdr.cell_w, a->hdr.cell_h);
    hud_toast_push(&w->toast, msg, CFG_COL_ACCENT, club_now_ms());
    w->need_redraw = true;
}

static void on_vt_reply(void *ud, const uint8_t *data, size_t len) {
    win_state_t *w = (win_state_t *)ud;
    pty_write(&w->pty, data, len);
}

/* ============================================================================
 * Clipboard (CLIPBOARD + PRIMARY + TARGETS + UTF8_STRING + INCR + Bracketed)
 * ============================================================================ */

static void paste_text_to_pty(win_state_t *w, const char *data, size_t len) {
    if (!w || !data || len == 0) return;
    vt_scroll_reset(w->vt);
    bool bp = vt_bracketed_paste(w->vt);
    if (bp) pty_write(&w->pty, "\x1b[200~", 6);

    /* Sanitize ESC[201~ inside bracketed paste; map \n -> \r when not bracketed */
    const size_t chunk = 4096;
    char tmp[4096];
    size_t out = 0;
    for (size_t i = 0; i < len; i++) {
        char c = data[i];
        if (bp && c == '\x1b' && i + 5 < len && memcmp(data + i, "\x1b[201~", 6) == 0) {
            i += 5; /* drop embedded paste terminator */
            continue;
        }
        if (!bp && c == '\n') c = '\r';
        tmp[out++] = c;
        if (out >= chunk) {
            pty_write(&w->pty, tmp, out);
            out = 0;
        }
    }
    if (out > 0) pty_write(&w->pty, tmp, out);
    if (bp) pty_write(&w->pty, "\x1b[201~", 6);
}

static void set_selection_owner(app_state_t *app, win_state_t *w, Atom sel_atom,
                                const char *text, size_t len) {
    if (!text || len == 0) return;
    char *copy = malloc(len + 1);
    if (!copy) return;
    memcpy(copy, text, len);
    copy[len] = '\0';

    if (sel_atom == app->atom_clipboard) {
        free(app->clip_buf);
        app->clip_buf = copy;
        app->clip_len = len;
    } else {
        free(app->prim_buf);
        app->prim_buf = copy;
        app->prim_len = len;
    }
    XSetSelectionOwner(app->dpy, sel_atom, w->xwin, CurrentTime);
    XFlush(app->dpy);
}

static void request_paste(app_state_t *app, win_state_t *w, Atom sel_atom) {
    /* Fast path: if we own the selection, paste instantly without X11 roundtrip */
    Window owner = XGetSelectionOwner(app->dpy, sel_atom);
    for (int i = 0; i < app->win_count; i++) {
        if (owner == app->wins[i]->xwin) {
            if (sel_atom == app->atom_clipboard && app->clip_buf && app->clip_len > 0) {
                paste_text_to_pty(w, app->clip_buf, app->clip_len);
            } else if (sel_atom == app->atom_primary && app->prim_buf && app->prim_len > 0) {
                paste_text_to_pty(w, app->prim_buf, app->prim_len);
            }
            return;
        }
    }
    if (owner == None) return;
    w->incr_active = false;
    w->incr_len    = 0;
    XConvertSelection(app->dpy, sel_atom, app->atom_utf8_string, app->atom_sel_prop,
                      w->xwin, CurrentTime);
    XFlush(app->dpy);
}

static void handle_selection_request(app_state_t *app, XSelectionRequestEvent *req) {
    XEvent resp;
    memset(&resp, 0, sizeof(resp));
    resp.xselection.type      = SelectionNotify;
    resp.xselection.display   = req->display;
    resp.xselection.requestor = req->requestor;
    resp.xselection.selection = req->selection;
    resp.xselection.target    = req->target;
    resp.xselection.time      = req->time;
    resp.xselection.property  = None;

    const char *buf = (req->selection == app->atom_clipboard) ? app->clip_buf : app->prim_buf;
    size_t      len = (req->selection == app->atom_clipboard) ? app->clip_len : app->prim_len;
    Atom prop = (req->property != None) ? req->property : req->target;

    if (req->target == app->atom_targets) {
        Atom targets[3] = { app->atom_targets, app->atom_utf8_string, XA_STRING };
        XChangeProperty(app->dpy, req->requestor, prop, XA_ATOM, 32, PropModeReplace,
                        (const unsigned char *)targets, 3);
        resp.xselection.property = prop;
    } else if (buf && (req->target == app->atom_utf8_string || req->target == XA_STRING)) {
        XChangeProperty(app->dpy, req->requestor, prop, req->target, 8, PropModeReplace,
                        (const unsigned char *)buf, (int)len);
        resp.xselection.property = prop;
    }

    XSendEvent(app->dpy, req->requestor, False, 0, &resp);
    XFlush(app->dpy);
}

static void append_incr_chunk(win_state_t *w, const unsigned char *data, size_t n) {
    if (n == 0) return;
    if (w->incr_len + n + 1 > w->incr_cap) {
        size_t ncap = w->incr_cap ? w->incr_cap * 2 : 8192;
        while (ncap < w->incr_len + n + 1) ncap *= 2;
        char *nb = realloc(w->incr_buf, ncap);
        if (!nb) return;
        w->incr_buf = nb;
        w->incr_cap = ncap;
    }
    memcpy(w->incr_buf + w->incr_len, data, n);
    w->incr_len += n;
}

static void handle_selection_notify(app_state_t *app, win_state_t *w, XSelectionEvent *ev) {
    if (ev->property == None) {
        /* Fallback from UTF8_STRING to XA_STRING if remote app doesn't support UTF8_STRING */
        if (ev->target == app->atom_utf8_string) {
            XConvertSelection(app->dpy, ev->selection, XA_STRING, app->atom_sel_prop,
                              w->xwin, CurrentTime);
            XFlush(app->dpy);
        }
        return;
    }

    Atom actual_type = None;
    int actual_fmt = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(app->dpy, w->xwin, ev->property, 0, 1024 * 1024, True,
                           AnyPropertyType, &actual_type, &actual_fmt,
                           &nitems, &bytes_after, &data) != Success) {
        return;
    }

    if (actual_type == app->atom_incr) {
        w->incr_active = true;
        w->incr_len    = 0;
    } else if (data && nitems > 0) {
        paste_text_to_pty(w, (const char *)data, (size_t)nitems);
    }
    if (data) XFree(data);
}

static void handle_property_notify(app_state_t *app, win_state_t *w, XPropertyEvent *ev) {
    if (ev->atom == app->atom_net_wm_state) {
        Atom actual_type = None;
        int actual_fmt = 0;
        unsigned long nitems = 0, bytes_after = 0;
        unsigned char *data = NULL;
        bool is_hidden = false;
        if (XGetWindowProperty(app->dpy, w->xwin, app->atom_net_wm_state, 0, 64, False,
                               XA_ATOM, &actual_type, &actual_fmt,
                               &nitems, &bytes_after, &data) == Success && data) {
            if (actual_type == XA_ATOM && actual_fmt == 32) {
                const Atom *atoms = (const Atom *)(const void *)data;
                for (unsigned long i = 0; i < nitems; i++) {
                    if (atoms[i] == app->atom_net_wm_state_hidden) {
                        is_hidden = true;
                        break;
                    }
                }
            }
            XFree(data);
        }
        if (w->hidden && !is_hidden) {
            uint64_t now = club_now_ms();
            w->need_redraw     = true;
            w->next_bg_ms      = 0;
            w->bg_last_tick_ms = now;
        }
        w->hidden = is_hidden;
        return;
    }

    if (!w->incr_active || ev->atom != app->atom_sel_prop || ev->state != PropertyNewValue) return;
    Atom actual_type = None;
    int actual_fmt = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(app->dpy, w->xwin, app->atom_sel_prop, 0, 1024 * 1024, True,
                           AnyPropertyType, &actual_type, &actual_fmt,
                           &nitems, &bytes_after, &data) != Success) {
        return;
    }
    if (nitems == 0) {
        w->incr_active = false;
        if (w->incr_buf && w->incr_len > 0) {
            paste_text_to_pty(w, w->incr_buf, w->incr_len);
        }
        w->incr_len = 0;
    } else if (data) {
        append_incr_chunk(w, data, (size_t)nitems);
    }
    if (data) XFree(data);
}

/* ============================================================================
 * Action Execution (shared between hotkeys and HUD context menu)
 * ============================================================================ */

static void open_url_detached(const char *url) {
    if (!url || !url[0]) return;
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        execlp("xdg-open", "xdg-open", url, (char *)NULL);
        _exit(127);
    }
}

static void execute_action(app_state_t *app, win_state_t *w, menu_action_t act) {
    uint64_t now = club_now_ms();
    char msg[96];

    switch (act) {
        case ACT_OPEN_URL:
            if (w->menu.ctx_token[0]) {
                open_url_detached(w->menu.ctx_token);
                hud_toast_push(&w->toast, "Opening URL...", CFG_COL_ACCENT, now);
            }
            break;

        case ACT_COPY_TOKEN:
            if (w->menu.ctx_token[0]) {
                size_t l = strlen(w->menu.ctx_token);
                set_selection_owner(app, w, app->atom_clipboard, w->menu.ctx_token, l);
                if (CFG_SELECT_TO_PRIMARY) {
                    set_selection_owner(app, w, app->atom_primary, w->menu.ctx_token, l);
                }
                snprintf(msg, sizeof(msg), "Copied %zu chars", l);
                hud_toast_push(&w->toast, msg, CFG_COL_OK, now);
            }
            break;

        case ACT_COPY: {
            size_t len = 0;
            vt_sel_info_t si;
            bool has_si = vt_sel_info(w->vt, false, &si);
            char *txt = vt_sel_extract_utf8(w->vt, &len);
            if (txt && len > 0) {
                set_selection_owner(app, w, app->atom_clipboard, txt, len);
                if (CFG_SELECT_TO_PRIMARY) {
                    set_selection_owner(app, w, app->atom_primary, txt, len);
                }
                int nch = has_si ? si.chars : (int)len;
                snprintf(msg, sizeof(msg), "Copied %d chars", nch);
                hud_toast_push(&w->toast, msg, CFG_COL_OK, now);
            }
            free(txt);
            break;
        }

        case ACT_PASTE:
            request_paste(app, w, app->atom_clipboard);
            break;

        case ACT_FIND:
            w->search.active = !w->search.active;
            if (!w->search.active) {
                vt_search_clear(w->vt);
                w->search.query[0] = '\0';
                w->search.len = 0;
            }
            break;

        case ACT_SELECT_ALL:
            vt_sel_select_all(w->vt);
            break;

        case ACT_SCROLL_BOTTOM:
            vt_scroll_reset(w->vt);
            break;

        case ACT_CLEAR:
            vt_clear_scrollback(w->vt);
            pty_write(&w->pty, "\x0c", 1); /* Ctrl-L redraw prompt */
            hud_toast_push(&w->toast, "Scrollback cleared", CFG_COL_ACCENT, now);
            break;

        case ACT_NEW_WINDOW: {
            sync_child_cwd(app, w, now, true);
            win_opts_t nopt = w->opts;
            nopt.exec_argc = 0;
            if (w->cur_cwd[0]) snprintf(nopt.cwd, sizeof(nopt.cwd), "%s", w->cur_cwd);
            x11_win_open(app, &nopt);
            break;
        }

        case ACT_NEXT_BG: {
            const char *next = bg_next_builtin_spec(w->opts.bg_spec);
            snprintf(w->opts.bg_spec, sizeof(w->opts.bg_spec), "%s", next);
            ensure_egl_current(app, w->egl_surf);
            bg_cache_release(&app->gpu.bg_cache, w->bg_asset);
            w->bg_asset = bg_cache_acquire(&app->gpu.bg_cache, w->opts.bg_spec);
            w->next_bg_ms = 0;
            w->bg_anim_ms = 0;
            w->bg_last_tick_ms = now;
            w->last_gif_frame = -1;
            snprintf(msg, sizeof(msg), "BG: %s", next);
            hud_toast_push(&w->toast, msg, CFG_COL_ACCENT, now);
            break;
        }

        case ACT_DIM_MORE:
            w->opts.bg_dim += 0.08f;
            if (w->opts.bg_dim > 0.96f) w->opts.bg_dim = 0.96f;
            snprintf(msg, sizeof(msg), "BG Dim: %d%%", (int)(w->opts.bg_dim * 100.0f + 0.5f));
            hud_toast_push(&w->toast, msg, CFG_COL_ACCENT, now);
            break;

        case ACT_DIM_LESS:
            w->opts.bg_dim -= 0.08f;
            if (w->opts.bg_dim < 0.0f) w->opts.bg_dim = 0.0f;
            snprintf(msg, sizeof(msg), "BG Dim: %d%%", (int)(w->opts.bg_dim * 100.0f + 0.5f));
            hud_toast_push(&w->toast, msg, CFG_COL_ACCENT, now);
            break;

        case ACT_CYCLE_FX: {
            static const char *fx_names[4] = { "FX: OFF", "FX: SUBTLE", "FX: FULL", "FX: CRT" };
            w->opts.fx_mode = (fx_mode_t)(((int)w->opts.fx_mode + 1) % 4);
            hud_toast_push(&w->toast, fx_names[w->opts.fx_mode], CFG_COL_GOLD, now);
            break;
        }

        case ACT_TOGGLE_PARTICLES:
            w->opts.particles = !w->opts.particles;
            hud_toast_push(&w->toast, w->opts.particles ? "Particles: ON" : "Particles: OFF",
                           CFG_COL_GOLD, now);
            break;

        case ACT_ZOOM_IN:
            win_apply_zoom(app, w, +1, false);
            break;

        case ACT_ZOOM_OUT:
            win_apply_zoom(app, w, -1, false);
            break;

        case ACT_RESET:
            vt_reset(w->vt);
            win_sync_pointer_mask(app, w);
            hud_toast_push(&w->toast, "Terminal reset", CFG_COL_GOLD, now);
            break;

        case ACT_SAVE_LOG: {
            char path[64];
            snprintf(path, sizeof(path), "/tmp/club-xterm-%d.log", (int)getpid());
            if (vt_dump_scrollback(w->vt, path)) {
                snprintf(msg, sizeof(msg), "Saved %s", path);
                hud_toast_push(&w->toast, msg, CFG_COL_OK, now);
            } else {
                hud_toast_push(&w->toast, "Save log failed", CFG_COL_ERR, now);
            }
            break;
        }

        default:
            break;
    }
    win_note_activity(w, now);
    w->need_redraw = true;
}

/* ============================================================================
 * EGL / Visual / App & Window Lifecycle
 * ============================================================================ */

static bool choose_egl_and_visual(app_state_t *app) {
    static const EGLint cfg_attrs[] = {
        EGL_SURFACE_TYPE,    EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE,        8,
        EGL_GREEN_SIZE,      8,
        EGL_BLUE_SIZE,       8,
        EGL_ALPHA_SIZE,      8,
        EGL_NONE
    };

    EGLConfig configs[64];
    EGLint ncfg = 0;
    if (!eglChooseConfig(app->egl_dpy, cfg_attrs, configs, 64, &ncfg) || ncfg == 0) {
        fprintf(stderr, "club-xterm: no EGL GLES3 config found\n");
        return false;
    }

    for (int pass = 0; pass < 2; pass++) {
        for (EGLint i = 0; i < ncfg; i++) {
            EGLint vid = 0;
            if (!eglGetConfigAttrib(app->egl_dpy, configs[i], EGL_NATIVE_VISUAL_ID, &vid)) continue;
            XVisualInfo tmpl;
            memset(&tmpl, 0, sizeof(tmpl));
            tmpl.visualid = (VisualID)vid;
            int nvis = 0;
            XVisualInfo *vi = XGetVisualInfo(app->dpy, VisualIDMask, &tmpl, &nvis);
            if (!vi) continue;
            if (pass == 0 && vi->depth == 32 && vi->class == TrueColor) {
                app->egl_cfg   = configs[i];
                app->vis_info  = vi;
                app->has_alpha = true;
                return true;
            }
            if (pass == 1) {
                app->egl_cfg   = configs[i];
                app->vis_info  = vi;
                app->has_alpha = (vi->depth == 32);
                return true;
            }
            XFree(vi);
        }
    }
    return false;
}

app_state_t *x11_app_create(const char *atlas_path, int ipc_listen_fd) {
    setlocale(LC_ALL, "");
    XSetLocaleModifiers("");

    app_state_t *app = calloc(1, sizeof(*app));
    if (!app) return NULL;
    app->start_ms      = club_now_ms();
    app->ipc_listen_fd = ipc_listen_fd;

    app->dpy = XOpenDisplay(NULL);
    if (!app->dpy) {
        fprintf(stderr, "club-xterm: cannot open X11 DISPLAY\n");
        free(app);
        return NULL;
    }
    app->screen           = DefaultScreen(app->dpy);
    app->atom_wm_delete        = XInternAtom(app->dpy, "WM_DELETE_WINDOW", False);
    app->atom_net_wm_name      = XInternAtom(app->dpy, "_NET_WM_NAME", False);
    app->atom_net_wm_icon_name = XInternAtom(app->dpy, "_NET_WM_ICON_NAME", False);
    app->atom_net_wm_icon      = XInternAtom(app->dpy, "_NET_WM_ICON", False);
    app->atom_net_wm_state     = XInternAtom(app->dpy, "_NET_WM_STATE", False);
    app->atom_net_wm_state_hidden = XInternAtom(app->dpy, "_NET_WM_STATE_HIDDEN", False);
    app->atom_utf8_string = XInternAtom(app->dpy, "UTF8_STRING", False);
    app->atom_clipboard   = XInternAtom(app->dpy, "CLIPBOARD", False);
    app->atom_primary     = XA_PRIMARY;
    app->atom_targets     = XInternAtom(app->dpy, "TARGETS", False);
    app->atom_incr        = XInternAtom(app->dpy, "INCR", False);
    app->atom_sel_prop    = XInternAtom(app->dpy, "CLUB_XTERM_SEL", False);

    app->xim = XOpenIM(app->dpy, NULL, NULL, NULL);

    app->egl_dpy = eglGetDisplay((EGLNativeDisplayType)app->dpy);
    if (app->egl_dpy == EGL_NO_DISPLAY || !eglInitialize(app->egl_dpy, NULL, NULL)) {
        fprintf(stderr, "club-xterm: eglInitialize failed\n");
        x11_app_destroy(app);
        return NULL;
    }
    eglBindAPI(EGL_OPENGL_ES_API);

    if (!choose_egl_and_visual(app)) {
        x11_app_destroy(app);
        return NULL;
    }

    app->colormap = XCreateColormap(app->dpy, RootWindow(app->dpy, app->screen),
                                    app->vis_info->visual, AllocNone);
    app->cur_ibeam = XCreateFontCursor(app->dpy, XC_xterm);
    app->cur_arrow = XCreateFontCursor(app->dpy, XC_left_ptr);

    static const EGLint ctx_attrs[] = {
        EGL_CONTEXT_MAJOR_VERSION, 3,
        EGL_CONTEXT_MINOR_VERSION, 0,
        EGL_NONE
    };
    app->egl_ctx = eglCreateContext(app->egl_dpy, app->egl_cfg, EGL_NO_CONTEXT, ctx_attrs);
    if (app->egl_ctx == EGL_NO_CONTEXT) {
        fprintf(stderr, "club-xterm: eglCreateContext (GLES 3.0) failed\n");
        x11_app_destroy(app);
        return NULL;
    }

    if (atlas_path && atlas_path[0]) {
        snprintf(app->initial_atlas_path, sizeof(app->initial_atlas_path), "%s", atlas_path);
    }
    return app;
}

void x11_win_close(app_state_t *app, win_state_t *w) {
    if (!app || !w) return;
    int idx = -1;
    for (int i = 0; i < app->win_count; i++) {
        if (app->wins[i] == w) { idx = i; break; }
    }
    if (idx < 0) return;

    if (w->egl_surf != EGL_NO_SURFACE) {
        ensure_egl_current(app, w->egl_surf);
        bg_cache_release(&app->gpu.bg_cache, w->bg_asset);
        w->bg_asset = NULL;
        gpu_win_destroy(&w->gpu);
        eglMakeCurrent(app->egl_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        app->cur_egl_surf = EGL_NO_SURFACE;
        eglDestroySurface(app->egl_dpy, w->egl_surf);
    }
    free(w->incr_buf);
    pty_close(&w->pty);
    vt_destroy(w->vt);
    if (w->xic) XDestroyIC(w->xic);
    if (w->xwin) XDestroyWindow(app->dpy, w->xwin);
    free(w);

    for (int i = idx; i + 1 < app->win_count; i++) {
        app->wins[i] = app->wins[i + 1];
    }
    app->win_count--;
    XFlush(app->dpy);
}

void x11_app_destroy(app_state_t *app) {
    if (!app) return;
    while (app->win_count > 0) {
        x11_win_close(app, app->wins[app->win_count - 1]);
    }
    ipc_server_close(app->ipc_listen_fd);
    app->ipc_listen_fd = -1;
    free(app->clip_buf);
    free(app->prim_buf);
    if (app->egl_dpy != EGL_NO_DISPLAY) {
        if (app->egl_ctx != EGL_NO_CONTEXT) {
            eglDestroyContext(app->egl_dpy, app->egl_ctx);
        }
        eglTerminate(app->egl_dpy);
    }
    if (app->dpy) {
        if (app->cur_ibeam) XFreeCursor(app->dpy, app->cur_ibeam);
        if (app->cur_arrow) XFreeCursor(app->dpy, app->cur_arrow);
    }
    if (app->colormap && app->dpy) XFreeColormap(app->dpy, app->colormap);
    if (app->vis_info) XFree(app->vis_info);
    if (app->xim) XCloseIM(app->xim);
    if (app->dpy) XCloseDisplay(app->dpy);
    free(app);
}

win_state_t *x11_win_open(app_state_t *app, const win_opts_t *opts) {
    if (!app || app->win_count >= MAX_WINDOWS) return NULL;
    win_state_t *w = calloc(1, sizeof(*w));
    if (!w) return NULL;
    w->app  = app;
    w->opts = *opts;

    int cw = app->gpu.prog_grid ? app->gpu.atlases[app->gpu.default_atlas_idx].atlas.hdr.cell_w : 9;
    int ch = app->gpu.prog_grid ? app->gpu.atlases[app->gpu.default_atlas_idx].atlas.hdr.cell_h : 18;
    w->fb_w = w->opts.cols * cw + CFG_PAD_X * 2;
    w->fb_h = w->opts.rows * ch + CFG_PAD_Y * 2;

    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.colormap         = app->colormap;
    swa.border_pixel     = 0;
    swa.background_pixel = 0;
    w->pointer_motion_on = (w->opts.parallax > 0.0f);
    swa.event_mask       = WIN_BASE_EVENT_MASK | (w->pointer_motion_on ? PointerMotionMask : 0);

    w->xwin = XCreateWindow(app->dpy, RootWindow(app->dpy, app->screen),
                            0, 0, (unsigned int)w->fb_w, (unsigned int)w->fb_h,
                            0, app->vis_info->depth, InputOutput, app->vis_info->visual,
                            CWColormap | CWBorderPixel | CWBackPixel | CWEventMask, &swa);
    if (!w->xwin) { free(w); return NULL; }

    XDefineCursor(app->dpy, w->xwin, app->cur_ibeam);
    XSetWMProtocols(app->dpy, w->xwin, &app->atom_wm_delete, 1);

    XClassHint chint = { CLUB_XTERM_APP_CLASS, CLUB_XTERM_APP_CLASS };
    XSetClassHint(app->dpy, w->xwin, &chint);
    if (w->opts.title_locked) {
        set_window_title(app, w, w->opts.title);
    } else {
        char init_cwd[512] = "";
        if (w->opts.cwd[0]) snprintf(init_cwd, sizeof(init_cwd), "%s", w->opts.cwd);
        else if (!getcwd(init_cwd, sizeof(init_cwd))) init_cwd[0] = '\0';
        if (init_cwd[0]) {
            snprintf(w->cur_cwd, sizeof(w->cur_cwd), "%s", init_cwd);
            char tbuf[256];
            format_cwd_title(init_cwd, tbuf, sizeof(tbuf));
            set_window_title(app, w, tbuf);
        } else {
            set_window_title(app, w, w->opts.title);
        }
    }

    if (app->xim) {
        w->xic = XCreateIC(app->xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                           XNClientWindow, w->xwin, XNFocusWindow, w->xwin, NULL);
    }

    w->egl_surf = eglCreateWindowSurface(app->egl_dpy, app->egl_cfg,
                                         (EGLNativeWindowType)w->xwin, NULL);
    if (w->egl_surf == EGL_NO_SURFACE) {
        fprintf(stderr, "club-xterm: eglCreateWindowSurface failed\n");
        if (w->xic) XDestroyIC(w->xic);
        XDestroyWindow(app->dpy, w->xwin);
        free(w);
        return NULL;
    }

    ensure_egl_current(app, w->egl_surf);
    eglSwapInterval(app->egl_dpy, 0);

    if (app->gpu.prog_grid == 0) {
        if (!gpu_shared_init(&app->gpu, app->initial_atlas_path)) {
            fprintf(stderr, "club-xterm: gpu_shared_init failed\n");
            eglDestroySurface(app->egl_dpy, w->egl_surf);
            if (w->xic) XDestroyIC(w->xic);
            XDestroyWindow(app->dpy, w->xwin);
            free(w);
            return NULL;
        }
        /* Match exact initial window size to loaded atlas metrics */
        const catlas_t *a0 = &app->gpu.atlases[app->gpu.default_atlas_idx].atlas;
        cw = a0->hdr.cell_w;
        ch = a0->hdr.cell_h;
        w->fb_w = w->opts.cols * cw + CFG_PAD_X * 2;
        w->fb_h = w->opts.rows * ch + CFG_PAD_Y * 2;
        XResizeWindow(app->dpy, w->xwin, (unsigned int)w->fb_w, (unsigned int)w->fb_h);
    }

    w->atlas_idx = app->gpu.default_atlas_idx;
    w->font_px   = app->gpu.atlases[w->atlas_idx].px_size ? app->gpu.atlases[w->atlas_idx].px_size : CFG_DEFAULT_FONT_SIZE;
    const catlas_t *wa = win_atlas(app, w);
    set_window_icon(app, w, wa, w->opts.icon_spec);
    cw = wa->hdr.cell_w;
    ch = wa->hdr.cell_h;

    gpu_win_init(&w->gpu);
    fx_parts_init(&w->parts);
    w->bg_asset = bg_cache_acquire(&app->gpu.bg_cache, w->opts.bg_spec);

    w->vt = vt_create(w->opts.cols, w->opts.rows, CFG_SCROLLBACK_LINES);
    vt_set_atlas(w->vt, wa);
    vt_set_callbacks(w->vt, on_vt_title, on_vt_cwd, on_vt_reply, on_vt_bell, on_vt_osc52, w);

    if (pty_spawn(&w->pty, &w->opts, w->opts.cols, w->opts.rows, cw, ch) != 0) {
        fprintf(stderr, "club-xterm: pty_spawn failed\n");
        vt_destroy(w->vt);
        gpu_win_destroy(&w->gpu);
        eglDestroySurface(app->egl_dpy, w->egl_surf);
        if (w->xic) XDestroyIC(w->xic);
        XDestroyWindow(app->dpy, w->xwin);
        free(w);
        return NULL;
    }

    XMapWindow(app->dpy, w->xwin);
    XFlush(app->dpy);

    uint64_t init_now = club_now_ms();
    w->mapped               = true;
    w->obscured             = false;
    w->hidden               = false;
    w->focused              = true;
    w->last_cursor_blink_on = true;
    w->need_redraw          = true;
    w->cwd_dirty            = !w->opts.title_locked;
    w->last_gif_frame       = -1;
    w->last_input_ms        = init_now;
    w->last_activity_ms     = init_now;
    w->bg_last_tick_ms      = init_now;
    app->wins[app->win_count++] = w;
    return w;
}

static win_state_t *find_win(app_state_t *app, Window xw) {
    for (int i = 0; i < app->win_count; i++) {
        if (app->wins[i]->xwin == xw) return app->wins[i];
    }
    return NULL;
}

static void px_to_cell(const app_state_t *app, const win_state_t *w, int px, int py,
                       int *out_col, int *out_row) {
    const catlas_t *a = win_atlas(app, w);
    int cw = a->hdr.cell_w;
    int ch = a->hdr.cell_h;
    int col = (px - CFG_PAD_X) / cw;
    int row = (py - CFG_PAD_Y) / ch;
    int mc = vt_cols(w->vt);
    int mr = vt_rows(w->vt);
    if (col < 0) col = 0;
    if (col >= mc) col = mc - 1;
    if (row < 0) row = 0;
    if (row >= mr) row = mr - 1;
    *out_col = col;
    *out_row = row;
}

static void send_sgr_mouse(win_state_t *w, int btn_code, int col, int row,
                           unsigned int state, bool release) {
    int b = btn_code;
    if (state & ShiftMask)   b |= 4;
    if (state & Mod1Mask)    b |= 8;
    if (state & ControlMask) b |= 16;

    char seq[32];
    if (vt_mouse_sgr(w->vt)) {
        int n = snprintf(seq, sizeof(seq), "\x1b[<%d;%d;%d%c", b, col + 1, row + 1,
                         release ? 'm' : 'M');
        if (n > 0) pty_write(&w->pty, seq, (size_t)n);
    } else if (!release || btn_code < 64) {
        int cb = release ? 3 : b;
        if (col < 223 && row < 223) {
            seq[0] = '\x1b'; seq[1] = '['; seq[2] = 'M';
            seq[3] = (char)(32 + cb);
            seq[4] = (char)(33 + col);
            seq[5] = (char)(33 + row);
            pty_write(&w->pty, seq, 6);
        }
    }
}

/* ============================================================================
 * Keyboard Handling (Menu -> Search Bar -> Hotkeys -> PTY)
 * ============================================================================ */

static int xterm_mod_param(unsigned int state) {
    int m = 1;
    if (state & ShiftMask)   m += 1;
    if (state & Mod1Mask)    m += 2;
    if (state & ControlMask) m += 4;
    return m;
}

static void handle_keypress(app_state_t *app, win_state_t *w, XKeyEvent *ev) {
    KeySym ks = NoSymbol;
    char buf[64];
    int len = 0;

    if (w->xic) {
        Status st = 0;
        len = Xutf8LookupString(w->xic, ev, buf, (int)sizeof(buf) - 1, &ks, &st);
    } else {
        len = XLookupString(ev, buf, (int)sizeof(buf) - 1, &ks, NULL);
    }
    if (len < 0) len = 0;
    buf[len] = '\0';

    /* Ignore pure modifier presses */
    if (ks == XK_Shift_L || ks == XK_Shift_R || ks == XK_Control_L || ks == XK_Control_R ||
        ks == XK_Alt_L || ks == XK_Alt_R || ks == XK_Super_L || ks == XK_Super_R ||
        ks == XK_Caps_Lock || ks == XK_ISO_Level3_Shift) {
        return;
    }

    uint64_t k_now = club_now_ms();
    win_note_activity(w, k_now);

    /* 1. If HUD Context Menu is open, route keys to menu (including auto-shortcuts!) */
    if (w->menu.open) {
        uint32_t asc = (len == 1 && (unsigned char)buf[0] < 128) ? (uint32_t)(unsigned char)buf[0] : 0;
        menu_action_t act = hud_menu_key(&w->menu, asc,
                                         ks == XK_Up || ks == XK_k,
                                         ks == XK_Down || ks == XK_j,
                                         ks == XK_Return || ks == XK_KP_Enter,
                                         ks == XK_Escape);
        if (!w->menu.open) {
            XDefineCursor(app->dpy, w->xwin, app->cur_ibeam);
            win_sync_pointer_mask(app, w);
        }
        w->need_redraw = true;
        if (act != ACT_NONE) execute_action(app, w, act);
        return;
    }

    bool shift = (ev->state & ShiftMask) != 0;
    bool ctrl  = (ev->state & ControlMask) != 0;
    bool alt   = (ev->state & Mod1Mask) != 0;

    /* 2. If Search Bar is active, route keys to incremental scrollback search */
    if (w->search.active) {
        if (ks == XK_Escape || (ctrl && (ks == XK_f || ks == XK_F || ks == XK_g || ks == XK_c))) {
            w->search.active = false;
            w->search.query[0] = '\0';
            w->search.len = 0;
            vt_search_clear(w->vt);
        } else if (ks == XK_Return || ks == XK_KP_Enter) {
            vt_search_step(w->vt, shift ? 1 : -1);
        } else if (ks == XK_BackSpace) {
            if (w->search.len > 0) {
                w->search.query[--w->search.len] = '\0';
                vt_search_set(w->vt, w->search.query);
            }
        } else if (!ctrl && !alt && len > 0 && (unsigned char)buf[0] >= 0x20) {
            if (w->search.len + len < (int)sizeof(w->search.query) - 1) {
                memcpy(w->search.query + w->search.len, buf, (size_t)len);
                w->search.len += len;
                w->search.query[w->search.len] = '\0';
                vt_search_set(w->vt, w->search.query);
            }
        }
        w->need_redraw = true;
        return;
    }

    /* 3. Terminal hotkeys */
    if (shift && !ctrl && !alt) {
        if (ks == XK_Page_Up) {
            vt_scroll_view(w->vt, vt_rows(w->vt) / 2);
            w->last_scroll_ms = club_now_ms();
            w->need_redraw = true;
            return;
        }
        if (ks == XK_Page_Down) {
            vt_scroll_view(w->vt, -(vt_rows(w->vt) / 2));
            w->last_scroll_ms = club_now_ms();
            w->need_redraw = true;
            return;
        }
        if (ks == XK_Insert) {
            request_paste(app, w, app->atom_primary);
            return;
        }
    }

    if (ctrl && !alt) {
        if (ks == XK_plus || ks == XK_equal || ks == XK_KP_Add) {
            win_apply_zoom(app, w, +1, false); return;
        }
        if (ks == XK_minus || ks == XK_KP_Subtract) {
            win_apply_zoom(app, w, -1, false); return;
        }
        if (ks == XK_0 || ks == XK_KP_0) {
            win_apply_zoom(app, w, 0, true); return;
        }
    }

    if (ctrl && shift) {
        if (ks == XK_C || ks == XK_c) { execute_action(app, w, ACT_COPY); return; }
        if (ks == XK_V || ks == XK_v) { execute_action(app, w, ACT_PASTE); return; }
        if (ks == XK_F || ks == XK_f) { execute_action(app, w, ACT_FIND); return; }
        if (ks == XK_N || ks == XK_n) { execute_action(app, w, ACT_NEW_WINDOW); return; }
        if (ks == XK_B || ks == XK_b) { execute_action(app, w, ACT_NEXT_BG); return; }
        if (ks == XK_X || ks == XK_x) { execute_action(app, w, ACT_CYCLE_FX); return; }
        if (ks == XK_bracketleft  || ks == XK_braceleft)  { execute_action(app, w, ACT_DIM_MORE); return; }
        if (ks == XK_bracketright || ks == XK_braceright) { execute_action(app, w, ACT_DIM_LESS); return; }
    }

    /* Clear selection & snap scrollback to bottom on typing */
    vt_sel_clear(w->vt);
    vt_scroll_reset(w->vt);
    w->last_input_ms = k_now;

    /* Spawn GPU typing particles right at cursor position if enabled */
    if (w->opts.particles && !vt_is_alt_screen(w->vt)) {
        const catlas_t *a = win_atlas(app, w);
        int cx = 0, cy = 0;
        vt_cursor_pos(w->vt, &cx, &cy);
        float px = (float)(CFG_PAD_X + cx * a->hdr.cell_w + a->hdr.cell_w / 2);
        float py = (float)(CFG_PAD_Y + cy * a->hdr.cell_h + a->hdr.cell_h / 2);
        if (ks == XK_Return || ks == XK_KP_Enter) {
            fx_parts_spawn_enter(&w->parts, px, py);
        } else if (!ctrl && !alt && len > 0 && (unsigned char)buf[0] >= 0x20) {
            fx_parts_spawn_key(&w->parts, px, py, CFG_COL_ACCENT, 4);
        }
    }

    char seq[32];
    int slen = 0;
    int mod = xterm_mod_param(ev->state);
    bool app_cur = vt_app_cursor_mode(w->vt);
    int kbd = vt_kitty_kbd_flags(w->vt);
    int mok = vt_modify_other_keys(w->vt);

    switch (ks) {
        case XK_Up:    slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[1;%dA", mod)
                                        : snprintf(seq, sizeof(seq), app_cur ? "\x1bOA" : "\x1b[A"); break;
        case XK_Down:  slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[1;%dB", mod)
                                        : snprintf(seq, sizeof(seq), app_cur ? "\x1bOB" : "\x1b[B"); break;
        case XK_Right: slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[1;%dC", mod)
                                        : snprintf(seq, sizeof(seq), app_cur ? "\x1bOC" : "\x1b[C"); break;
        case XK_Left:  slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[1;%dD", mod)
                                        : snprintf(seq, sizeof(seq), app_cur ? "\x1bOD" : "\x1b[D"); break;
        case XK_Home:  slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[1;%dH", mod)
                                        : snprintf(seq, sizeof(seq), app_cur ? "\x1bOH" : "\x1b[H"); break;
        case XK_End:   slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[1;%dF", mod)
                                        : snprintf(seq, sizeof(seq), app_cur ? "\x1bOF" : "\x1b[F"); break;
        case XK_Insert:    slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[2;%d~", mod) : snprintf(seq, sizeof(seq), "\x1b[2~"); break;
        case XK_Delete:    slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[3;%d~", mod) : snprintf(seq, sizeof(seq), "\x1b[3~"); break;
        case XK_Page_Up:   slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[5;%d~", mod) : snprintf(seq, sizeof(seq), "\x1b[5~"); break;
        case XK_Page_Down: slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[6;%d~", mod) : snprintf(seq, sizeof(seq), "\x1b[6~"); break;
        case XK_F1:  slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[1;%dP", mod) : snprintf(seq, sizeof(seq), "\x1bOP"); break;
        case XK_F2:  slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[1;%dQ", mod) : snprintf(seq, sizeof(seq), "\x1bOQ"); break;
        case XK_F3:  slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[1;%dR", mod) : snprintf(seq, sizeof(seq), "\x1bOR"); break;
        case XK_F4:  slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[1;%dS", mod) : snprintf(seq, sizeof(seq), "\x1bOS"); break;
        case XK_F5:  slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[15;%d~", mod) : snprintf(seq, sizeof(seq), "\x1b[15~"); break;
        case XK_F6:  slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[17;%d~", mod) : snprintf(seq, sizeof(seq), "\x1b[17~"); break;
        case XK_F7:  slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[18;%d~", mod) : snprintf(seq, sizeof(seq), "\x1b[18~"); break;
        case XK_F8:  slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[19;%d~", mod) : snprintf(seq, sizeof(seq), "\x1b[19~"); break;
        case XK_F9:  slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[20;%d~", mod) : snprintf(seq, sizeof(seq), "\x1b[20~"); break;
        case XK_F10: slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[21;%d~", mod) : snprintf(seq, sizeof(seq), "\x1b[21~"); break;
        case XK_F11: slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[23;%d~", mod) : snprintf(seq, sizeof(seq), "\x1b[23~"); break;
        case XK_F12: slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[24;%d~", mod) : snprintf(seq, sizeof(seq), "\x1b[24~"); break;
        case XK_Tab:
        case XK_ISO_Left_Tab:
            if (kbd & 1) {
                if (mod > 1)      slen = snprintf(seq, sizeof(seq), "\x1b[9;%du", mod);
                else if (kbd & 8) slen = snprintf(seq, sizeof(seq), "\x1b[9u");
                else              { seq[0] = '\t'; slen = 1; }
            } else if (ks == XK_ISO_Left_Tab) {
                slen = snprintf(seq, sizeof(seq), "\x1b[Z");
            } else if (mok >= 1 && (ctrl || alt)) {
                slen = snprintf(seq, sizeof(seq), "\x1b[27;%d;9~", mod);
            } else if (alt) {
                seq[0] = '\x1b'; seq[1] = '\t'; slen = 2;
            } else {
                seq[0] = '\t'; slen = 1;
            }
            break;
        case XK_BackSpace:
            if (kbd & 1) {
                if (mod > 1)      slen = snprintf(seq, sizeof(seq), "\x1b[127;%du", mod);
                else if (kbd & 8) slen = snprintf(seq, sizeof(seq), "\x1b[127u");
                else              { seq[0] = '\x7f'; slen = 1; }
            } else if (mok >= 1 && (ctrl || shift)) {
                slen = snprintf(seq, sizeof(seq), "\x1b[27;%d;127~", mod);
            } else if (alt) {
                seq[0] = '\x1b'; seq[1] = '\x7f'; slen = 2;
            } else {
                seq[0] = '\x7f'; slen = 1;
            }
            break;
        case XK_Return:
        case XK_KP_Enter:
            if (kbd & 1) {
                if (mod > 1)      slen = snprintf(seq, sizeof(seq), "\x1b[13;%du", mod);
                else if (kbd & 8) slen = snprintf(seq, sizeof(seq), "\x1b[13u");
                else              { seq[0] = '\r'; slen = 1; }
            } else if (mok >= 1 && mod > 1) {
                slen = snprintf(seq, sizeof(seq), "\x1b[27;%d;13~", mod);
            } else if (alt && !ctrl && !shift) {
                seq[0] = '\x1b'; seq[1] = '\r'; slen = 2;
            } else {
                seq[0] = '\r'; slen = 1;
            }
            break;
        case XK_Escape:
            if (kbd & 1) {
                slen = (mod > 1) ? snprintf(seq, sizeof(seq), "\x1b[27;%du", mod)
                                 : snprintf(seq, sizeof(seq), "\x1b[27u");
            } else {
                seq[0] = '\x1b'; slen = 1;
            }
            break;
        default: break;
    }

    if (slen > 0) {
        pty_write(&w->pty, seq, (size_t)slen);
        return;
    }

    /* Kitty disambiguate mode: Ctrl/Alt + printable ASCII uses CSI u */
    if ((kbd & 1) && (ctrl || alt)) {
        KeySym base_ks = XLookupKeysym(ev, 0);
        if (base_ks >= 'A' && base_ks <= 'Z') base_ks += ('a' - 'A');
        if (base_ks >= 0x20 && base_ks <= 0x7E) {
            slen = snprintf(seq, sizeof(seq), "\x1b[%u;%du", (unsigned)base_ks, mod);
            if (slen > 0) {
                pty_write(&w->pty, seq, (size_t)slen);
                return;
            }
        }
    }

    if (len > 0) {
        if (alt) {
            uint8_t esc = 0x1B;
            pty_write(&w->pty, &esc, 1);
        }
        pty_write(&w->pty, buf, (size_t)len);
    }
}

/* ============================================================================
 * X11 Event Loop
 * ============================================================================ */

static void handle_x11_events(app_state_t *app) {
    while (XPending(app->dpy) > 0) {
        XEvent ev;
        XNextEvent(app->dpy, &ev);
        if (XFilterEvent(&ev, None)) continue;

        if (ev.type == SelectionRequest) {
            handle_selection_request(app, &ev.xselectionrequest);
            continue;
        }
        if (ev.type == SelectionClear) {
            continue;
        }

        win_state_t *w = find_win(app, ev.xany.window);
        if (!w) continue;

        switch (ev.type) {
            case ClientMessage:
                if ((Atom)ev.xclient.data.l[0] == app->atom_wm_delete) {
                    x11_win_close(app, w);
                }
                break;

            case SelectionNotify:
                handle_selection_notify(app, w, &ev.xselection);
                break;

            case PropertyNotify:
                handle_property_notify(app, w, &ev.xproperty);
                break;

            case ConfigureNotify: {
                int nw = ev.xconfigure.width;
                int nh = ev.xconfigure.height;
                if (nw != w->fb_w || nh != w->fb_h) {
                    w->fb_w = nw;
                    w->fb_h = nh;
                    hud_menu_close(&w->menu);
                    XDefineCursor(app->dpy, w->xwin, app->cur_ibeam);
                    win_sync_pointer_mask(app, w);
                    const catlas_t *a = win_atlas(app, w);
                    int cw = a->hdr.cell_w;
                    int ch = a->hdr.cell_h;
                    int cols = (nw - CFG_PAD_X * 2) / cw;
                    int rows = (nh - CFG_PAD_Y * 2) / ch;
                    if (cols < 10) cols = 10;
                    if (rows < 4)  rows = 4;
                    if (cols != vt_cols(w->vt) || rows != vt_rows(w->vt)) {
                        vt_resize(w->vt, cols, rows);
                        pty_resize(&w->pty, cols, rows, cw, ch);
                    }
                    w->need_redraw = true;
                }
                break;
            }

            case MapNotify: {
                uint64_t now = club_now_ms();
                w->mapped          = true;
                w->obscured        = false;
                w->hidden          = false;
                w->need_redraw     = true;
                w->next_bg_ms      = 0;
                w->bg_last_tick_ms = now;
                win_note_activity(w, now);
                break;
            }

            case UnmapNotify:
                w->mapped = false;
                break;

            case VisibilityNotify: {
                bool obs = (ev.xvisibility.state == VisibilityFullyObscured);
                if (w->obscured && !obs) {
                    w->need_redraw     = true;
                    w->next_bg_ms      = 0;
                    w->bg_last_tick_ms = club_now_ms();
                }
                w->obscured = obs;
                break;
            }

            case Expose:
                w->mapped      = true;
                w->obscured    = false;
                w->need_redraw = true;
                break;

            case FocusIn: {
                uint64_t now = club_now_ms();
                w->focused         = true;
                w->need_redraw     = true;
                w->next_bg_ms      = 0;
                w->bg_last_tick_ms = now;
                win_note_activity(w, now);
                if (w->xic) XSetICFocus(w->xic);
                break;
            }

            case FocusOut:
                w->focused   = false;
                w->selecting = false;
                hud_menu_close(&w->menu);
                XDefineCursor(app->dpy, w->xwin, app->cur_ibeam);
                win_sync_pointer_mask(app, w);
                w->need_redraw = true;
                if (w->xic) XUnsetICFocus(w->xic);
                break;

            case KeyPress:
                handle_keypress(app, w, &ev.xkey);
                break;

            case MotionNotify: {
                if (vt_mouse_mode(w->vt) < 1002) {
                    XEvent next;
                    while (XCheckTypedWindowEvent(app->dpy, w->xwin, MotionNotify, &next)) {
                        ev = next;
                    }
                }
                int mx = ev.xmotion.x, my = ev.xmotion.y;
                if (w->opts.parallax > 0.0f && w->fb_w > 0 && w->fb_h > 0) {
                    w->target_px = (((float)mx / (float)w->fb_w) * 2.0f - 1.0f) * w->opts.parallax;
                    w->target_py = (((float)my / (float)w->fb_h) * 2.0f - 1.0f) * w->opts.parallax;
                }

                if (w->menu.open) {
                    int prev = w->menu.hover_idx;
                    hud_menu_hit_test(&w->menu, mx, my, win_atlas(app, w)->hdr.cell_h, NULL);
                    if (w->menu.hover_idx != prev) w->need_redraw = true;
                    break;
                }

                int col, row;
                px_to_cell(app, w, mx, my, &col, &row);

                if (w->selecting) {
                    bool alt = (ev.xmotion.state & Mod1Mask) != 0;
                    if (!w->sel_moved) {
                        int dx = mx - w->sel_down_px;
                        int dy = my - w->sel_down_py;
                        if (dx < 0) dx = -dx;
                        if (dy < 0) dy = -dy;
                        if (dx >= 3 || dy >= 3 || col != w->sel_anchor_col || row != w->sel_anchor_row) {
                            w->sel_moved = true;
                            vt_sel_mode_t mode = alt ? SEL_RECT : w->sel_anchor_mode;
                            vt_sel_start(w->vt, w->sel_anchor_col, w->sel_anchor_row, mode);
                            vt_sel_update(w->vt, col, row);
                            w->need_redraw = true;
                        }
                    } else {
                        if (w->click_count == 1) {
                            vt_sel_set_mode(w->vt, alt ? SEL_RECT : SEL_CHAR);
                        }
                        vt_sel_update(w->vt, col, row);
                        if (vt_is_dirty(w->vt)) w->need_redraw = true;
                    }
                } else if (vt_mouse_mode(w->vt) >= 1002 && !(ev.xmotion.state & ShiftMask)) {
                    int mm = vt_mouse_mode(w->vt);
                    bool b1 = (ev.xmotion.state & Button1Mask) != 0;
                    bool b2 = (ev.xmotion.state & Button2Mask) != 0;
                    bool b3 = (ev.xmotion.state & Button3Mask) != 0;
                    if (mm == 1003 || b1 || b2 || b3) {
                        int code = 32 + (b1 ? 0 : (b2 ? 1 : (b3 ? 2 : 3)));
                        send_sgr_mouse(w, code, col, row, ev.xmotion.state, false);
                    }
                }
                break;
            }

            case ButtonPress: {
                uint64_t b_now = club_now_ms();
                win_note_activity(w, b_now);
                unsigned int btn = ev.xbutton.button;
                int mx = ev.xbutton.x, my = ev.xbutton.y;
                bool shift = (ev.xbutton.state & ShiftMask) != 0;
                bool alt   = (ev.xbutton.state & Mod1Mask) != 0;

                /* 1. Context Menu Interaction */
                if (w->menu.open) {
                    int hit = -1;
                    if (hud_menu_hit_test(&w->menu, mx, my, win_atlas(app, w)->hdr.cell_h, &hit)) {
                        if (btn == 1 && hit >= 0) {
                            menu_action_t act = w->menu.items[hit].action;
                            hud_menu_close(&w->menu);
                            XDefineCursor(app->dpy, w->xwin, app->cur_ibeam);
                            win_sync_pointer_mask(app, w);
                            execute_action(app, w, act);
                        }
                    } else {
                        hud_menu_close(&w->menu);
                        XDefineCursor(app->dpy, w->xwin, app->cur_ibeam);
                        win_sync_pointer_mask(app, w);
                        w->need_redraw = true;
                        if (btn == 3) goto open_ctx_menu;
                    }
                    break;
                }

                int col, row;
                px_to_cell(app, w, mx, my, &col, &row);
                bool ctrl = (ev.xbutton.state & ControlMask) != 0;

                /* Ctrl+Wheel -> Live Font Zoom! */
                if (ctrl && (btn == 4 || btn == 5)) {
                    win_apply_zoom(app, w, (btn == 4) ? +1 : -1, false);
                    break;
                }

                /* Ctrl+Left-Click on URL -> Open immediately! */
                if (ctrl && btn == 1) {
                    char url[512];
                    bool is_url = false;
                    if (vt_extract_token_at(w->vt, col, row, url, sizeof(url), &is_url) && is_url) {
                        open_url_detached(url);
                        hud_toast_push(&w->toast, "Opening URL...", CFG_COL_ACCENT, club_now_ms());
                        w->need_redraw = true;
                        break;
                    }
                }

                /* 2. Forward mouse to TUI apps (tmux/vim/btop) unless Shift held */
                if (vt_mouse_mode(w->vt) > 0 && !shift) {
                    if (btn == 1 || btn == 2 || btn == 3) {
                        send_sgr_mouse(w, (int)(btn - 1), col, row, ev.xbutton.state, false);
                        break;
                    }
                    if (btn == 4 || btn == 5) {
                        send_sgr_mouse(w, (btn == 4) ? 64 : 65, col, row, ev.xbutton.state, false);
                        break;
                    }
                }

                /* 3. Right-click -> Open GPU HUD Context Menu */
                if (btn == 3) {
                open_ctx_menu: {
                    px_to_cell(app, w, mx, my, &col, &row);
                    char token[512];
                    bool is_url = false;
                    vt_extract_token_at(w->vt, col, row, token, sizeof(token), &is_url);
                    hud_menu_open(&w->menu, mx, my, w->fb_w, w->fb_h, win_atlas(app, w),
                                  vt_sel_active(w->vt), vt_view_offset(w->vt) > 0,
                                  token, is_url);
                    XDefineCursor(app->dpy, w->xwin, app->cur_arrow);
                    win_sync_pointer_mask(app, w);
                    w->need_redraw = true;
                    break;
                }}

                /* 4. Left-click -> Char / Word / Line / Rect Selection */
                if (btn == 1) {
                    uint64_t now = b_now;
                    if (now - w->last_click_ms < 360u && col == w->last_click_col && row == w->last_click_row) {
                        w->click_count = (w->click_count % 3) + 1;
                    } else {
                        w->click_count = 1;
                    }
                    w->last_click_ms   = now;
                    w->last_click_col  = col;
                    w->last_click_row  = row;
                    w->sel_down_px     = mx;
                    w->sel_down_py     = my;
                    w->sel_anchor_col  = col;
                    w->sel_anchor_row  = row;

                    vt_sel_mode_t mode = SEL_CHAR;
                    if (alt)                      mode = SEL_RECT;
                    else if (w->click_count == 2) mode = SEL_WORD;
                    else if (w->click_count == 3) mode = SEL_LINE;
                    w->sel_anchor_mode = mode;

                    if (w->click_count > 1) {
                        vt_sel_start(w->vt, col, row, mode);
                        w->sel_moved = true;
                    } else {
                        vt_sel_clear(w->vt);
                        w->sel_moved = false;
                    }
                    w->selecting   = true;
                    w->need_redraw = true;
                    break;
                }

                /* 5. Middle-click -> Paste PRIMARY */
                if (btn == 2) {
                    request_paste(app, w, app->atom_primary);
                    break;
                }

                /* 6. Scroll Wheel */
                if (btn == 4 || btn == 5) {
                    int dir = (btn == 4) ? 1 : -1;
                    if (vt_is_alt_screen(w->vt)) {
                        const char *seq = (dir > 0) ? "\x1b[A\x1b[A\x1b[A" : "\x1b[B\x1b[B\x1b[B";
                        pty_write(&w->pty, seq, 9);
                    } else {
                        vt_scroll_view(w->vt, dir * 3);
                        w->last_scroll_ms = club_now_ms();
                        w->need_redraw = true;
                    }
                }
                break;
            }

            case ButtonRelease: {
                unsigned int btn = ev.xbutton.button;
                bool shift = (ev.xbutton.state & ShiftMask) != 0;
                if (btn == 1 && w->selecting) {
                    w->selecting   = false;
                    w->need_redraw = true;
                    if (w->sel_moved && CFG_SELECT_TO_PRIMARY && vt_sel_active(w->vt)) {
                        size_t len = 0;
                        char *txt = vt_sel_extract_utf8(w->vt, &len);
                        if (txt && len > 0) {
                            set_selection_owner(app, w, app->atom_primary, txt, len);
                        }
                        free(txt);
                    }
                } else if (vt_mouse_mode(w->vt) > 0 && !shift && !w->menu.open &&
                           (btn == 1 || btn == 2 || btn == 3)) {
                    int col, row;
                    px_to_cell(app, w, ev.xbutton.x, ev.xbutton.y, &col, &row);
                    send_sgr_mouse(w, (int)(btn - 1), col, row, ev.xbutton.state, true);
                }
                break;
            }

            default:
                break;
        }
    }
}

static void min_timeout_ms(int *cur, int cand) {
    if (cand < 0) return;
    if (*cur < 0 || cand < *cur) *cur = cand;
}

static short find_fd_revents(const struct pollfd *fds, int nfds, int fd) {
    for (int i = 0; i < nfds; i++) {
        if (fds[i].fd == fd) return fds[i].revents;
    }
    return 0;
}

static bool win_bg_anim_active(const win_state_t *w, uint64_t now) {
    if (!w || !w->bg_asset) return false;
    if ((w->bg_asset->kind == BG_KIND_GIF || w->bg_asset->kind == BG_KIND_GIF_STREAM) &&
        w->bg_asset->frame_count <= 1) {
        return false;
    }
    if (!w->focused && w->opts.bg_pause_unfocused) return false;
    if (w->opts.bg_idle_ms > 0u && now >= w->last_activity_ms &&
        (now - w->last_activity_ms) >= (uint64_t)w->opts.bg_idle_ms) {
        return false;
    }
    return true;
}

static bool win_bg_coalesces_cursor(const win_state_t *w, uint64_t now) {
    return win_bg_anim_active(w, now) && w->bg_asset->kind == BG_KIND_SHADER && w->focused;
}

static bool win_cursor_blink_active(const win_state_t *w, uint64_t now) {
    if (!w || !w->focused || !w->opts.cursor_blink) return false;
    if (!vt_cursor_visible(w->vt) || !vt_cursor_blink(w->vt) || vt_view_offset(w->vt) > 0) return false;
    if (CFG_CURSOR_BLINK_IDLE_MS > 0u && now >= w->last_activity_ms &&
        (now - w->last_activity_ms) >= (uint64_t)CFG_CURSOR_BLINK_IDLE_MS) {
        return false;
    }
    return true;
}

static bool win_cursor_want_on(const win_state_t *w, uint64_t now, uint64_t start_ms) {
    if (!w || !w->focused) return true;
    if (!win_cursor_blink_active(w, now)) return true;
    if (now >= w->last_input_ms && (now - w->last_input_ms) < 600u) return true;
    uint64_t phase = (now - start_ms) / (uint64_t)CFG_CURSOR_BLINK_MS;
    return (phase & 1u) == 0u;
}

int x11_app_run(app_state_t *app) {
    if (!app) return 1;
    int x11_fd = ConnectionNumber(app->dpy);
    uint8_t io_buf[16384];

    while (app->win_count > 0) {
        uint64_t now = club_now_ms();

        /* Compute exact sleep duration until the next needed visual or timer tick (-1 = sleep forever!) */
        int timeout_ms = -1;
        for (int i = 0; i < app->win_count; i++) {
            win_state_t *w = app->wins[i];
            if (w->cwd_dirty && !w->opts.title_locked) {
                uint64_t due = w->last_cwd_poll_ms + 750u;
                min_timeout_ms(&timeout_ms, (due > now) ? (int)(due - now) : 0);
            }
            if (!w->mapped || w->obscured || w->hidden) continue;

            if (vt_is_sync_updating(w->vt, now)) {
                min_timeout_ms(&timeout_ms, 16);
                continue;
            }

            bool moving = (fabsf(w->target_px - w->cur_px) > 0.002f ||
                           fabsf(w->target_py - w->cur_py) > 0.002f);
            int sb_cnt = vt_scrollback_count(w->vt);
            int voff   = vt_view_offset(w->vt);
            bool scroll_fade = (w->last_scroll_ms > 0 && sb_cnt > 0 && voff == 0);
            bool scroll_expired = scroll_fade && (now >= w->last_scroll_ms + 1200u);
            bool toast_expired  = (w->toast.msg[0] != '\0' && now >= w->toast.until_ms);
            bool toast_fading   = (w->toast.msg[0] != '\0' && !toast_expired &&
                                   (w->toast.until_ms - now) <= 400u);
            bool bell_expired   = (w->bell_until_ms > 0 && now >= w->bell_until_ms);
            bool bell_active    = (w->bell_until_ms > 0 && !bell_expired);

            if (scroll_expired || toast_expired || bell_expired) {
                min_timeout_ms(&timeout_ms, 0);
            } else if (w->toast.msg[0] != '\0' && !toast_fading) {
                /* Static toast: sleep cleanly until fade-out starts */
                uint64_t fade_start = w->toast.until_ms - 400u;
                if (fade_start > now) min_timeout_ms(&timeout_ms, (int)(fade_start - now));
            }

            bool fast_anim = w->parts.any_active || moving ||
                             (w->opts.fx_mode != FX_OFF && vt_has_active_anim(w->vt, now)) ||
                             (scroll_fade && !scroll_expired) ||
                             toast_fading || bell_active;

            if (w->need_redraw) {
                uint64_t cap = w->selecting ? 16u : 4u;
                uint64_t due = w->last_draw_ms + cap;
                min_timeout_ms(&timeout_ms, (w->last_draw_ms == 0 || now >= due) ? 0 : (int)(due - now));
            } else if (vt_is_dirty(w->vt) || fast_anim) {
                uint64_t cap = (now - w->last_input_ms < 50u && vt_is_dirty(w->vt)) ? 8u : 16u;
                uint64_t due = w->last_draw_ms + cap;
                min_timeout_ms(&timeout_ms, (w->last_draw_ms == 0 || now >= due) ? 0 : (int)(due - now));
            }

            if (vt_has_blink(w->vt)) {
                uint64_t due = w->last_draw_ms + 66u;
                min_timeout_ms(&timeout_ms, (w->last_draw_ms == 0 || now >= due) ? 0 : (int)(due - now));
            }

            bool want_cur = win_cursor_want_on(w, now, app->start_ms);
            if (!win_bg_coalesces_cursor(w, now)) {
                if (want_cur != w->last_cursor_blink_on) {
                    min_timeout_ms(&timeout_ms, 0);
                } else if (win_cursor_blink_active(w, now)) {
                    uint64_t cur_phase  = (now - app->start_ms) / (uint64_t)CFG_CURSOR_BLINK_MS;
                    uint64_t next_event = app->start_ms + (cur_phase + 1u) * (uint64_t)CFG_CURSOR_BLINK_MS;
                    if (now >= w->last_input_ms && (now - w->last_input_ms) < 600u) {
                        uint64_t hold_end = w->last_input_ms + 600u;
                        if (hold_end < next_event) next_event = hold_end;
                    }
                    if (CFG_CURSOR_BLINK_IDLE_MS > 0u) {
                        uint64_t idle_end = w->last_activity_ms + (uint64_t)CFG_CURSOR_BLINK_IDLE_MS;
                        if (idle_end < next_event) next_event = idle_end;
                    }
                    int rem = (next_event > now) ? (int)(next_event - now) : 1;
                    min_timeout_ms(&timeout_ms, rem);
                }
            }

            if (win_bg_anim_active(w, now)) {
                if (w->bg_asset->kind == BG_KIND_SHADER) {
                    int rem = (w->next_bg_ms > now) ? (int)(w->next_bg_ms - now) : 0;
                    min_timeout_ms(&timeout_ms, rem);
                } else if (w->bg_asset->kind == BG_KIND_GIF) {
                    uint64_t anim_now = w->bg_anim_ms +
                                        (now > w->bg_last_tick_ms ? (now - w->bg_last_tick_ms) : 0u);
                    uint32_t rem = bg_asset_ms_until_next(w->bg_asset, now, anim_now);
                    min_timeout_ms(&timeout_ms, (int)rem);
                } else if (w->bg_asset->kind == BG_KIND_GIF_STREAM) {
                    if (w->last_gif_frame != w->bg_asset->stream_cur_frame) {
                        min_timeout_ms(&timeout_ms, 0);
                    } else {
                        uint32_t rem = bg_asset_ms_until_next(w->bg_asset, now, 0);
                        min_timeout_ms(&timeout_ms, (int)rem);
                    }
                }
            }
        }

        struct pollfd fds[MAX_WINDOWS + 2];
        int nfds = 0;
        fds[nfds].fd = x11_fd; fds[nfds].events = POLLIN; fds[nfds].revents = 0; nfds++;
        int ipc_slot = -1;
        if (app->ipc_listen_fd >= 0) {
            ipc_slot = nfds;
            fds[nfds].fd = app->ipc_listen_fd; fds[nfds].events = POLLIN; fds[nfds].revents = 0; nfds++;
        }
        for (int i = 0; i < app->win_count; i++) {
            fds[nfds].fd = app->wins[i]->pty.master_fd;
            fds[nfds].events = POLLIN;
            fds[nfds].revents = 0;
            nfds++;
        }

        int poll_ms = (XPending(app->dpy) > 0) ? 0 : timeout_ms;
        (void)poll(fds, (nfds_t)nfds, poll_ms);

        /* Accept new shared-VRAM window requests from CLI invocations! */
        if (ipc_slot >= 0 && (fds[ipc_slot].revents & POLLIN)) {
            win_opts_t new_opts;
            while (ipc_server_accept_opts(app->ipc_listen_fd, &new_opts)) {
                (void)x11_win_open(app, &new_opts);
            }
        }

        now = club_now_ms();
        handle_x11_events(app);

        for (int i = app->win_count - 1; i >= 0; i--) {
            win_state_t *w = app->wins[i];
            short rev = find_fd_revents(fds, nfds, w->pty.master_fd);
            bool dead = false;
            bool got_pty = false;
            if (rev & (POLLIN | POLLHUP | POLLERR)) {
                for (int r = 0; r < 32; r++) {
                    int n = pty_read(&w->pty, io_buf, sizeof(io_buf));
                    if (n > 0) {
                        vt_feed(w->vt, io_buf, (size_t)n, now);
                        got_pty = true;
                        if (!w->opts.title_locked) w->cwd_dirty = true;
                    } else if (n < 0) {
                        dead = true;
                        break;
                    } else {
                        break;
                    }
                }
                if (got_pty) {
                    win_note_activity(w, now);
                    win_sync_pointer_mask(app, w);
                }
                if (!dead && ((rev & (POLLHUP | POLLERR)) || !pty_child_alive(&w->pty))) {
                    dead = true;
                }
            }
            if (dead) {
                x11_win_close(app, w);
            } else if (w->cwd_dirty) {
                sync_child_cwd(app, w, now, false);
            }
        }

        for (int i = 0; i < app->win_count; i++) {
            win_state_t *w = app->wins[i];
            if (!w->mapped || w->obscured || w->hidden) continue;
            if (vt_is_sync_updating(w->vt, now)) continue;

            float dpx = w->target_px - w->cur_px;
            float dpy = w->target_py - w->cur_py;
            bool moving = (fabsf(dpx) > 0.002f || fabsf(dpy) > 0.002f);

            int sb_cnt = vt_scrollback_count(w->vt);
            int voff   = vt_view_offset(w->vt);

            float scroll_vis = 0.0f;
            bool scroll_anim = false;
            if (w->last_scroll_ms > 0) {
                if (sb_cnt == 0 || voff > 0) {
                    w->last_scroll_ms = 0;
                } else if (now >= w->last_scroll_ms + 1200u) {
                    w->last_scroll_ms = 0;
                    w->need_redraw = true;
                } else if (now >= w->last_scroll_ms) {
                    scroll_vis = 1.0f - (float)(now - w->last_scroll_ms) / 1200.0f;
                    scroll_anim = true;
                }
            }

            bool toast_fading = false;
            if (w->toast.msg[0] != '\0') {
                if (now >= w->toast.until_ms) {
                    w->toast.msg[0] = '\0';
                    w->need_redraw = true;
                } else if ((w->toast.until_ms - now) <= 400u) {
                    toast_fading = true;
                }
            }

            float bell_alpha = 0.0f;
            bool bell_anim = false;
            if (w->bell_until_ms > 0) {
                if (now < w->bell_until_ms) {
                    bell_alpha = (float)(w->bell_until_ms - now) / 180.0f;
                    bell_anim = true;
                } else {
                    w->bell_until_ms = 0;
                    w->need_redraw = true;
                }
            }

            bool parts_was = w->parts.any_active;
            fx_parts_update(&w->parts, now);
            if (parts_was && !w->parts.any_active) w->need_redraw = true;

            uint64_t elapsed_ms = now - app->start_ms;
            bool bg_active = win_bg_anim_active(w, now);
            bool bg_due = false;
            uint64_t bg_anim_now = w->bg_anim_ms;
            int gif_frame = w->last_gif_frame;
            if (bg_active) {
                bg_anim_now = w->bg_anim_ms +
                              (now > w->bg_last_tick_ms ? (now - w->bg_last_tick_ms) : 0u);
                if (w->bg_asset->kind == BG_KIND_SHADER) {
                    bg_due = (w->next_bg_ms == 0 || now >= w->next_bg_ms);
                } else if (w->bg_asset->kind == BG_KIND_GIF) {
                    gif_frame = bg_asset_frame_at(w->bg_asset, bg_anim_now);
                    bg_due = (gif_frame != w->last_gif_frame);
                } else if (w->bg_asset->kind == BG_KIND_GIF_STREAM) {
                    bg_due = (w->last_gif_frame != w->bg_asset->stream_cur_frame ||
                              now >= w->bg_asset->stream_next_ms);
                }
            } else {
                w->bg_last_tick_ms = now;
            }

            bool anim = (w->opts.fx_mode != FX_OFF && vt_has_active_anim(w->vt, now));
            bool fast_anim = moving || anim || w->parts.any_active ||
                             bell_anim || scroll_anim || toast_fading;
            bool want_cur = win_cursor_want_on(w, now, app->start_ms);
            bool cursor_blink_due = !win_bg_coalesces_cursor(w, now) &&
                                    (want_cur != w->last_cursor_blink_on);
            bool blink_cell_due = vt_has_blink(w->vt) &&
                                  (w->last_draw_ms == 0 || now - w->last_draw_ms >= 66u);

            uint64_t since_draw = (w->last_draw_ms == 0) ? 1000u : (now - w->last_draw_ms);
            bool redraw_due = w->need_redraw && (since_draw >= (w->selecting ? 16u : 4u));
            bool vt_due = vt_is_dirty(w->vt) &&
                          (since_draw >= ((now - w->last_input_ms < 50u) ? 8u : 16u));
            bool anim_due = fast_anim && (since_draw >= 16u);

            bool should_draw = redraw_due || vt_due || anim_due ||
                               cursor_blink_due || blink_cell_due || bg_due;
            if (!should_draw) continue;

            if (moving) {
                w->cur_px += dpx * 0.18f;
                w->cur_py += dpy * 0.18f;
            }

            ensure_egl_current(app, w->egl_surf);

            if (bg_due && w->bg_asset) {
                if (w->bg_asset->kind == BG_KIND_SHADER) {
                    w->bg_anim_ms      = bg_anim_now;
                    w->bg_last_tick_ms = now;
                    w->next_bg_ms      = now + bg_asset_interval_ms(w->bg_asset, w->focused);
                } else if (w->bg_asset->kind == BG_KIND_GIF) {
                    w->bg_anim_ms      = bg_anim_now;
                    w->bg_last_tick_ms = now;
                    w->last_gif_frame  = gif_frame;
                } else if (w->bg_asset->kind == BG_KIND_GIF_STREAM) {
                    if (now >= w->bg_asset->stream_next_ms) {
                        bg_asset_sync_stream(w->bg_asset, now);
                    }
                    w->last_gif_frame = w->bg_asset->stream_cur_frame;
                }
            }

            float sfrac = (sb_cnt > 0) ? ((float)voff / (float)sb_cnt) : 0.0f;
            int s_cur = 0, s_tot = 0;
            vt_search_stats(w->vt, &s_cur, &s_tot);
            vt_sel_info_t sel_info;
            bool has_sel_info = vt_sel_info(w->vt, w->selecting, &sel_info);

            render_params_t rp;
            memset(&rp, 0, sizeof(rp));
            rp.fb_w            = w->fb_w;
            rp.fb_h            = w->fb_h;
            rp.pad_x           = CFG_PAD_X;
            rp.pad_y           = CFG_PAD_Y;
            rp.atlas_idx       = w->atlas_idx;
            rp.elapsed_ms      = elapsed_ms;
            rp.bg_time_ms      = w->bg_anim_ms;
            rp.time_sec        = (float)rp.elapsed_ms / 1000.0f;
            rp.opacity         = app->has_alpha ? w->opts.opacity : 1.0f;
            rp.bg_dim          = w->opts.bg_dim;
            rp.font_gamma      = w->opts.font_gamma;
            rp.font_boost      = w->opts.font_boost;
            rp.parallax_x      = w->cur_px;
            rp.parallax_y      = w->cur_py + sfrac * w->opts.parallax * 0.6f;
            rp.scroll_frac     = sfrac;
            rp.scroll_vis      = scroll_vis;
            rp.bell_alpha      = bell_alpha;
            rp.view_offset     = voff;
            rp.sb_count        = sb_cnt;
            rp.cursor_style    = vt_cursor_style(w->vt);
            rp.fx_mode         = w->opts.fx_mode;
            rp.focused         = w->focused;
            rp.cursor_blink_on = want_cur;
            rp.bg_asset        = w->bg_asset;
            rp.parts           = &w->parts;
            rp.sel             = has_sel_info ? &sel_info : NULL;
            rp.menu            = &w->menu;
            rp.search          = &w->search;
            rp.search_cur      = s_cur;
            rp.search_tot      = s_tot;
            rp.toast           = &w->toast;

            gpu_render_frame(&app->gpu, &w->gpu, w->vt, &rp, now);
            eglSwapBuffers(app->egl_dpy, w->egl_surf);

            vt_clear_dirty(w->vt);
            w->need_redraw          = false;
            w->last_draw_ms         = now;
            w->last_cursor_blink_on = want_cur;
        }
    }
    return 0;
}

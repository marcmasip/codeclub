#ifndef CLUB_BACKEND_H
#define CLUB_BACKEND_H

#include "term.h"

typedef struct {
    void (*on_input)(void *ud, const uint8_t *bytes, size_t len);
    void (*on_toggle_hud)(void *ud);
    void (*on_toggle_fx)(void *ud);
    void (*on_toggle_scanlines)(void *ud);
    void (*on_toggle_panel)(void *ud);
    void (*on_screenshot)(void *ud);
    void (*on_scroll)(void *ud, int delta_lines);
    void (*on_resize)(void *ud, int new_w, int new_h);
    void (*on_quit)(void *ud);
    void *ud;
} backend_cb_t;

typedef struct {
    const char *fb_dev;   /* default "/dev/fb0" */
    const char *tty_dev;  /* optional, e.g. "/dev/tty2" (NULL = STDIN_FILENO) */
    int chvt;             /* >0: activate this VT on startup (e.g. 2) */
    int fallback_vt;      /* >0: switch back to this VT on exit (e.g. 1) */
    int req_w, req_h;     /* window logical resolution (default 960x540) */
    int scale;            /* desktop window integer scale (default 1 or 2) */
} backend_cfg_t;

typedef struct backend {
    const char *name;
    int  (*init)(struct backend *b, const backend_cfg_t *cfg, int *out_w, int *out_h);
    void (*present)(struct backend *b, const surface_t *s);
    void (*poll_events)(struct backend *b, const backend_cb_t *cb, int wait_ms);
    bool (*is_active)(struct backend *b);
    void (*shutdown)(struct backend *b);
    void *priv;
} backend_t;

#ifdef HAVE_SDL2
backend_t *backend_sdl_create(void);
#endif
backend_t *backend_fb_create(void);

#endif /* CLUB_BACKEND_H */

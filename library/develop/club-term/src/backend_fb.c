#define _GNU_SOURCE
#include "backend.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <termios.h>
#include <unistd.h>

/* Linux /dev/fb0 + safe VT_SETMODE/KD_GRAPHICS backend (yields cleanly to tty1!) */

static volatile sig_atomic_t g_vt_release = 0;
static volatile sig_atomic_t g_vt_acquire = 0;

static void on_vt_rel(int sig) { (void)sig; g_vt_release = 1; }
static void on_vt_acq(int sig) { (void)sig; g_vt_acquire = 1; }

typedef struct {
    int fb_fd;
    int tty_fd;
    bool owns_tty_fd;
    int fallback_vt;
    uint8_t *fb_map;
    size_t   fb_size;
    int w, h;
    int stride;
    int bpp;
    bool active;
    bool has_tty;
    bool has_termios;
    struct termios orig_tio;
    struct vt_mode orig_vtm;
} fb_priv_t;

static void restore_tty(fb_priv_t *p) {
    if (!p) return;
    if (p->has_termios && p->tty_fd >= 0) {
        tcsetattr(p->tty_fd, TCSANOW, &p->orig_tio);
        p->has_termios = false;
    }
    if (p->has_tty && p->tty_fd >= 0) {
        ioctl(p->tty_fd, KDSETMODE, KD_TEXT);
        ioctl(p->tty_fd, VT_SETMODE, &p->orig_vtm);
        if (p->fallback_vt > 0) {
            ioctl(p->tty_fd, VT_ACTIVATE, p->fallback_vt);
        }
        p->has_tty = false;
    }
    if (p->owns_tty_fd && p->tty_fd >= 0) {
        close(p->tty_fd);
        p->tty_fd = -1;
        p->owns_tty_fd = false;
    }
}

static int fb_init(backend_t *b, const backend_cfg_t *cfg, int *out_w, int *out_h) {
    const char *dev = (cfg->fb_dev && cfg->fb_dev[0]) ? cfg->fb_dev : "/dev/fb0";
    int fd = open(dev, O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "club-term(fb): cannot open %s: %s\n", dev, strerror(errno));
        return -1;
    }

    struct fb_fix_screeninfo finfo;
    struct fb_var_screeninfo vinfo;
    if (ioctl(fd, FBIOGET_FSCREENINFO, &finfo) < 0 ||
        ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) < 0) {
        fprintf(stderr, "club-term(fb): ioctl fb info failed: %s\n", strerror(errno));
        close(fd);
        return -1;
    }

    if (vinfo.bits_per_pixel != 32 && vinfo.bits_per_pixel != 16) {
        fprintf(stderr, "club-term(fb): unsupported bpp=%u (need 32 or 16)\n", vinfo.bits_per_pixel);
        close(fd);
        return -1;
    }

    size_t map_size = finfo.smem_len;
    if (map_size < (size_t)finfo.line_length * vinfo.yres) {
        map_size = (size_t)finfo.line_length * vinfo.yres;
    }

    uint8_t *map = mmap(NULL, map_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) {
        fprintf(stderr, "club-term(fb): mmap failed: %s\n", strerror(errno));
        close(fd);
        return -1;
    }

    fb_priv_t *p = calloc(1, sizeof(*p));
    if (!p) { munmap(map, map_size); close(fd); return -1; }

    p->fb_fd       = fd;
    p->fb_map      = map;
    p->fb_size     = map_size;
    p->w           = (int)vinfo.xres;
    p->h           = (int)vinfo.yres;
    p->stride      = (int)finfo.line_length;
    p->bpp         = (int)vinfo.bits_per_pixel;
    p->fallback_vt = cfg->fallback_vt;
    p->tty_fd      = STDIN_FILENO;
    p->owns_tty_fd = false;
    p->active      = true;

    /* Explicit VT attachment (e.g. --tty /dev/tty2 --chvt 2 from 05_term.sh) */
    if (cfg->tty_dev && cfg->tty_dev[0]) {
        setsid();
        int tfd = open(cfg->tty_dev, O_RDWR | O_NOCTTY);
        if (tfd >= 0) {
            ioctl(tfd, TIOCSCTTY, 0);
            p->tty_fd = tfd;
            p->owns_tty_fd = true;
        } else {
            fprintf(stderr, "club-term(fb): cannot open tty %s: %s\n", cfg->tty_dev, strerror(errno));
            munmap(map, map_size);
            close(fd);
            free(p);
            return -1;
        }
    }

    /* Switch active VT if requested (no external chvt binary required) */
    if (cfg->chvt > 0 && p->tty_fd >= 0 && isatty(p->tty_fd)) {
        if (ioctl(p->tty_fd, VT_ACTIVATE, cfg->chvt) == 0) {
            ioctl(p->tty_fd, VT_WAITACTIVE, cfg->chvt);
        }
    }

    /* Put controlling VT into raw + KD_GRAPHICS + VT_PROCESS (safe Alt+F1 switch) */
    if (p->tty_fd >= 0 && isatty(p->tty_fd)) {
        if (tcgetattr(p->tty_fd, &p->orig_tio) == 0) {
            struct termios raw = p->orig_tio;
            cfmakeraw(&raw);
            raw.c_cc[VMIN] = 0;
            raw.c_cc[VTIME] = 0;
            if (tcsetattr(p->tty_fd, TCSANOW, &raw) == 0) p->has_termios = true;
        }

        if (ioctl(p->tty_fd, VT_GETMODE, &p->orig_vtm) == 0) {
            struct sigaction sa_rel, sa_acq;
            memset(&sa_rel, 0, sizeof(sa_rel));
            memset(&sa_acq, 0, sizeof(sa_acq));
            sa_rel.sa_handler = on_vt_rel;
            sa_acq.sa_handler = on_vt_acq;
            sigaction(SIGUSR1, &sa_rel, NULL);
            sigaction(SIGUSR2, &sa_acq, NULL);

            struct vt_mode vtm;
            memset(&vtm, 0, sizeof(vtm));
            vtm.mode   = VT_PROCESS;
            vtm.relsig = SIGUSR1;
            vtm.acqsig = SIGUSR2;
            if (ioctl(p->tty_fd, VT_SETMODE, &vtm) == 0) {
                ioctl(p->tty_fd, KDSETMODE, KD_GRAPHICS);
                p->has_tty = true;
            }
        }
    }

    b->priv = p;
    *out_w = p->w;
    *out_h = p->h;
    return 0;
}

static void fb_present(backend_t *b, const surface_t *s) {
    fb_priv_t *p = (fb_priv_t *)b->priv;
    if (!p || !p->active || !p->fb_map) return;

    int copy_w = s->w < p->w ? s->w : p->w;
    int copy_h = s->h < p->h ? s->h : p->h;

    if (p->bpp == 32) {
        for (int y = 0; y < copy_h; y++) {
            memcpy(p->fb_map + (size_t)y * (size_t)p->stride,
                   s->px + (size_t)y * (size_t)s->w,
                   (size_t)copy_w * 4);
        }
    } else if (p->bpp == 16) {
        for (int y = 0; y < copy_h; y++) {
            uint16_t *dst = (uint16_t *)(p->fb_map + (size_t)y * (size_t)p->stride);
            const uint32_t *src = s->px + (size_t)y * (size_t)s->w;
            for (int x = 0; x < copy_w; x++) {
                uint32_t c = src[x];
                uint16_t r = (uint16_t)(((c >> 16) & 0xFFu) >> 3);
                uint16_t g = (uint16_t)(((c >>  8) & 0xFFu) >> 2);
                uint16_t bl = (uint16_t)((c & 0xFFu) >> 3);
                dst[x] = (uint16_t)((r << 11) | (g << 5) | bl);
            }
        }
    }
}

static void fb_poll(backend_t *b, const backend_cb_t *cb, int wait_ms) {
    fb_priv_t *p = (fb_priv_t *)b->priv;
    if (!p) return;

    /* Handle kernel VT switch requests cleanly so Alt+F1 always rescues to tty1 */
    if (g_vt_release) {
        g_vt_release = 0;
        p->active = false;
        if (p->has_tty) {
            ioctl(p->tty_fd, KDSETMODE, KD_TEXT);
            ioctl(p->tty_fd, VT_RELDISP, 1);
        }
    }
    if (g_vt_acquire) {
        g_vt_acquire = 0;
        if (p->has_tty) {
            ioctl(p->tty_fd, VT_RELDISP, VT_ACKACQ);
            ioctl(p->tty_fd, KDSETMODE, KD_GRAPHICS);
        }
        p->active = true;
    }

    if (!p->active) {
        usleep(30000);
        return;
    }

    struct pollfd pfd = { .fd = p->tty_fd, .events = POLLIN };
    int pr = poll(&pfd, 1, wait_ms);
    if (pr > 0 && (pfd.revents & POLLIN)) {
        uint8_t buf[128];
        ssize_t n = read(p->tty_fd, buf, sizeof(buf));
        if (n > 0) {
            /* Intercept F12 / F11 / F10 / F9 / F8 for HUD / FX / Panel / CRT / Screenshot */
            if (n == 5 && memcmp(buf, "\033[24~", 5) == 0) {
                if (cb->on_toggle_hud) cb->on_toggle_hud(cb->ud);
                return;
            }
            if (n == 5 && memcmp(buf, "\033[23~", 5) == 0) {
                if (cb->on_toggle_fx) cb->on_toggle_fx(cb->ud);
                return;
            }
            if (n == 5 && memcmp(buf, "\033[21~", 5) == 0) {
                if (cb->on_toggle_panel) cb->on_toggle_panel(cb->ud);
                return;
            }
            if (n == 5 && memcmp(buf, "\033[20~", 5) == 0) {
                if (cb->on_toggle_scanlines) cb->on_toggle_scanlines(cb->ud);
                return;
            }
            if (n == 5 && memcmp(buf, "\033[19~", 5) == 0) {
                if (cb->on_screenshot) cb->on_screenshot(cb->ud);
                return;
            }
            if (cb->on_input) cb->on_input(cb->ud, buf, (size_t)n);
        }
    }
}

static bool fb_is_active(backend_t *b) {
    fb_priv_t *p = (fb_priv_t *)b->priv;
    return p ? p->active : false;
}

static void fb_shutdown(backend_t *b) {
    fb_priv_t *p = (fb_priv_t *)b->priv;
    if (!p) return;
    restore_tty(p);
    if (p->fb_map && p->fb_map != MAP_FAILED) munmap(p->fb_map, p->fb_size);
    if (p->fb_fd >= 0) close(p->fb_fd);
    free(p);
    b->priv = NULL;
}

backend_t *backend_fb_create(void) {
    backend_t *b = calloc(1, sizeof(*b));
    if (!b) return NULL;
    b->name        = "fb0";
    b->init        = fb_init;
    b->present     = fb_present;
    b->poll_events = fb_poll;
    b->is_active   = fb_is_active;
    b->shutdown    = fb_shutdown;
    return b;
}

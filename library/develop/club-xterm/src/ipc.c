#define _POSIX_C_SOURCE 200809L
#include "xterm.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define IPC_MAGIC   0x43585432u /* "CXT2" */
#define IPC_ACK_OK  0x4F4Bu

typedef struct {
    uint32_t magic;
    int32_t  cols;
    int32_t  rows;
    float    opacity;
    float    parallax;
    float    bg_dim;
    float    font_gamma;
    float    font_boost;
    int32_t  fx_mode;
    uint32_t bg_idle_ms;
    uint8_t  particles;
    uint8_t  title_locked;
    uint8_t  bg_pause_unfocused;
    uint8_t  cursor_blink;
    char     bg_spec[512];
    char     icon_spec[64];
    char     title[256];
    char     cwd[512];
    int32_t  exec_argc;
    uint32_t exec_bytes;
    char     exec_buf[1024]; /* NUL-separated argv strings */
} ipc_spawn_pkt_t;

void ipc_socket_path(char *out, size_t sz) {
    const char *xdg = getenv("XDG_RUNTIME_DIR");
    const char *dpy = getenv("DISPLAY");
    char clean_dpy[32] = "0";
    if (dpy && dpy[0]) {
        size_t j = 0;
        for (size_t i = 0; dpy[i] && j + 1 < sizeof(clean_dpy); i++) {
            char c = dpy[i];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-') {
                clean_dpy[j++] = c;
            }
        }
        if (j > 0) clean_dpy[j] = '\0';
    }
    if (xdg && xdg[0]) {
        snprintf(out, sz, "%s/club-xterm-%s.sock", xdg, clean_dpy);
    } else {
        snprintf(out, sz, "/tmp/club-xterm-%u-%s.sock", (unsigned)getuid(), clean_dpy);
    }
}

static bool write_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, p + sent, len - sent);
        if (n > 0) sent += (size_t)n;
        else if (n < 0 && errno == EINTR) continue;
        else return false;
    }
    return true;
}

static bool read_all(int fd, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, p + got, len - got);
        if (n > 0) got += (size_t)n;
        else if (n < 0 && errno == EINTR) continue;
        else return false;
    }
    return true;
}

bool ipc_try_send_spawn(const win_opts_t *opts) {
    if (!opts) return false;
    char spath[108];
    ipc_socket_path(spath, sizeof(spath));

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", spath);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return false;
    }

    ipc_spawn_pkt_t pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.magic      = IPC_MAGIC;
    pkt.cols       = opts->cols;
    pkt.rows       = opts->rows;
    pkt.opacity    = opts->opacity;
    pkt.parallax   = opts->parallax;
    pkt.bg_dim     = opts->bg_dim;
    pkt.font_gamma = opts->font_gamma;
    pkt.font_boost = opts->font_boost;
    pkt.fx_mode            = (int32_t)opts->fx_mode;
    pkt.bg_idle_ms         = opts->bg_idle_ms;
    pkt.particles          = opts->particles ? 1 : 0;
    pkt.title_locked       = opts->title_locked ? 1 : 0;
    pkt.bg_pause_unfocused = opts->bg_pause_unfocused ? 1 : 0;
    pkt.cursor_blink       = opts->cursor_blink ? 1 : 0;
    snprintf(pkt.bg_spec, sizeof(pkt.bg_spec), "%s", opts->bg_spec);
    snprintf(pkt.icon_spec, sizeof(pkt.icon_spec), "%s", opts->icon_spec);
    snprintf(pkt.title, sizeof(pkt.title), "%s", opts->title);
    if (opts->cwd[0]) {
        snprintf(pkt.cwd, sizeof(pkt.cwd), "%s", opts->cwd);
    } else if (!getcwd(pkt.cwd, sizeof(pkt.cwd))) {
        pkt.cwd[0] = '\0';
    }

    /* Pack NUL-separated exec_argv */
    size_t off = 0;
    int packed = 0;
    for (int i = 0; i < opts->exec_argc && i < 31 && opts->exec_argv[i]; i++) {
        size_t alen = strlen(opts->exec_argv[i]) + 1;
        if (off + alen > sizeof(pkt.exec_buf)) break;
        memcpy(pkt.exec_buf + off, opts->exec_argv[i], alen);
        off += alen;
        packed++;
    }
    pkt.exec_argc  = packed;
    pkt.exec_bytes = (uint32_t)off;

    bool ok = write_all(fd, &pkt, sizeof(pkt));
    uint16_t ack = 0;
    if (ok) ok = read_all(fd, &ack, sizeof(ack)) && (ack == IPC_ACK_OK);
    close(fd);
    return ok;
}

int ipc_server_listen(void) {
    char spath[108];
    ipc_socket_path(spath, sizeof(spath));

    /* Clean stale socket if no daemon is listening */
    unlink(spath);

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", spath);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 16) != 0) {
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    return fd;
}

bool ipc_server_accept_opts(int listen_fd, win_opts_t *out_opts) {
    if (listen_fd < 0 || !out_opts) return false;
    int cfd = accept(listen_fd, NULL, NULL);
    if (cfd < 0) return false;

    /* Blocking short read for single small packet */
    struct timeval tv = { 0, 200000 };
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    ipc_spawn_pkt_t pkt;
    bool ok = read_all(cfd, &pkt, sizeof(pkt)) && pkt.magic == IPC_MAGIC;
    if (ok) {
        opts_init_defaults(out_opts);
        out_opts->cols       = pkt.cols > 10 ? pkt.cols : CFG_DEFAULT_COLS;
        out_opts->rows       = pkt.rows > 4  ? pkt.rows : CFG_DEFAULT_ROWS;
        out_opts->opacity    = pkt.opacity;
        out_opts->parallax   = pkt.parallax;
        out_opts->bg_dim     = pkt.bg_dim;
        out_opts->font_gamma = pkt.font_gamma > 0.4f ? pkt.font_gamma : CFG_FONT_GAMMA;
        out_opts->font_boost = pkt.font_boost > 0.4f ? pkt.font_boost : CFG_FONT_BOOST;
        out_opts->fx_mode            = (fx_mode_t)(pkt.fx_mode >= 0 && pkt.fx_mode <= 3 ? pkt.fx_mode : CFG_FX_DEFAULT);
        out_opts->bg_idle_ms         = pkt.bg_idle_ms;
        out_opts->particles          = pkt.particles != 0;
        out_opts->title_locked       = pkt.title_locked != 0;
        out_opts->bg_pause_unfocused = pkt.bg_pause_unfocused != 0;
        out_opts->cursor_blink       = pkt.cursor_blink != 0;
        pkt.bg_spec[sizeof(pkt.bg_spec) - 1] = '\0';
        pkt.icon_spec[sizeof(pkt.icon_spec) - 1] = '\0';
        pkt.title[sizeof(pkt.title) - 1]     = '\0';
        pkt.cwd[sizeof(pkt.cwd) - 1]         = '\0';
        snprintf(out_opts->bg_spec, sizeof(out_opts->bg_spec), "%s", pkt.bg_spec);
        snprintf(out_opts->icon_spec, sizeof(out_opts->icon_spec), "%s", pkt.icon_spec);
        snprintf(out_opts->title, sizeof(out_opts->title), "%s", pkt.title);
        snprintf(out_opts->cwd, sizeof(out_opts->cwd), "%s", pkt.cwd);

        memcpy(out_opts->exec_buf, pkt.exec_buf, sizeof(out_opts->exec_buf));
        out_opts->exec_buf[sizeof(out_opts->exec_buf) - 1] = '\0';
        out_opts->exec_argc = 0;
        size_t pos = 0;
        size_t limit = pkt.exec_bytes < sizeof(out_opts->exec_buf) ? pkt.exec_bytes : sizeof(out_opts->exec_buf);
        for (int i = 0; i < pkt.exec_argc && i < 31 && pos < limit; i++) {
            out_opts->exec_argv[out_opts->exec_argc++] = out_opts->exec_buf + pos;
            size_t slen = strnlen(out_opts->exec_buf + pos, limit - pos);
            pos += slen + 1;
        }
        out_opts->exec_argv[out_opts->exec_argc] = NULL;

        uint16_t ack = IPC_ACK_OK;
        (void)write_all(cfd, &ack, sizeof(ack));
    }
    close(cfd);
    return ok;
}

void ipc_server_close(int listen_fd) {
    if (listen_fd >= 0) {
        close(listen_fd);
        char spath[108];
        ipc_socket_path(spath, sizeof(spath));
        unlink(spath);
    }
}

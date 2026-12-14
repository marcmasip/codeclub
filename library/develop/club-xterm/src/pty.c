#define _GNU_SOURCE
#include "xterm.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

int pty_spawn(pty_t *p, const win_opts_t *opts, int cols, int rows, int cell_w, int cell_h) {
    memset(p, 0, sizeof(*p));
    p->master_fd = -1;
    p->child_pid = -1;

    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0) return -1;
    if (grantpt(master) < 0 || unlockpt(master) < 0) {
        close(master);
        return -1;
    }

    char slave_name[128];
    if (ptsname_r(master, slave_name, sizeof(slave_name)) != 0) {
        close(master);
        return -1;
    }

    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_col    = (unsigned short)(cols > 0 ? cols : 80);
    ws.ws_row    = (unsigned short)(rows > 0 ? rows : 24);
    ws.ws_xpixel = (unsigned short)(ws.ws_col * (cell_w > 0 ? cell_w : 8));
    ws.ws_ypixel = (unsigned short)(ws.ws_row * (cell_h > 0 ? cell_h : 16));
    ioctl(master, TIOCSWINSZ, &ws);

    pid_t pid = fork();
    if (pid < 0) {
        close(master);
        return -1;
    }

    if (pid == 0) {
        setsid();
        int slave = open(slave_name, O_RDWR);
        if (slave < 0) _exit(126);
        ioctl(slave, TIOCSCTTY, 0);
        dup2(slave, STDIN_FILENO);
        dup2(slave, STDOUT_FILENO);
        dup2(slave, STDERR_FILENO);
        if (slave > 2) close(slave);
        close(master);

        if (opts && opts->cwd[0]) {
            (void)chdir(opts->cwd);
        }

        setenv("TERM", "xterm-256color", 1);
        setenv("COLORTERM", "truecolor", 1);
        setenv("CLUB_XTERM", CLUB_XTERM_VERSION, 1);

        if (opts && opts->exec_argc > 0 && opts->exec_argv[0]) {
            execvp(opts->exec_argv[0], opts->exec_argv);
            _exit(127);
        }

        const char *sh = getenv("SHELL");
        if (!sh || !sh[0]) sh = "/bin/sh";
        execl(sh, sh, (char *)NULL);
        execl("/bin/sh", "sh", (char *)NULL);
        _exit(127);
    }

    fcntl(master, F_SETFL, O_NONBLOCK);
    fcntl(master, F_SETFD, FD_CLOEXEC);
    p->master_fd = master;
    p->child_pid = (int)pid;
    return 0;
}

void pty_resize(pty_t *p, int cols, int rows, int cell_w, int cell_h) {
    if (!p || p->master_fd < 0 || cols <= 0 || rows <= 0) return;
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_col    = (unsigned short)cols;
    ws.ws_row    = (unsigned short)rows;
    ws.ws_xpixel = (unsigned short)(cols * (cell_w > 0 ? cell_w : 8));
    ws.ws_ypixel = (unsigned short)(rows * (cell_h > 0 ? cell_h : 16));
    ioctl(p->master_fd, TIOCSWINSZ, &ws);
}

int pty_write(pty_t *p, const void *buf, size_t len) {
    if (!p || p->master_fd < 0 || !buf || len == 0) return 0;
    const uint8_t *ptr = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(p->master_fd, ptr + sent, len - sent);
        if (n > 0) {
            sent += (size_t)n;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            break;
        } else {
            return -1;
        }
    }
    return (int)sent;
}

int pty_read(pty_t *p, void *buf, size_t len) {
    if (!p || p->master_fd < 0) return -1;
    ssize_t n = read(p->master_fd, buf, len);
    if (n > 0) return (int)n;
    if (n == 0) return -1;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
    return -1;
}

bool pty_child_alive(pty_t *p) {
    if (!p || p->child_pid <= 0) return false;
    int status = 0;
    pid_t r = waitpid((pid_t)p->child_pid, &status, WNOHANG);
    if (r == (pid_t)p->child_pid) {
        p->child_pid = -1;
        return false;
    }
    return true;
}

void pty_close(pty_t *p) {
    if (!p) return;
    if (p->master_fd >= 0) {
        close(p->master_fd);
        p->master_fd = -1;
    }
    if (p->child_pid > 0) {
        kill((pid_t)p->child_pid, SIGHUP);
        waitpid((pid_t)p->child_pid, NULL, WNOHANG);
        p->child_pid = -1;
    }
}

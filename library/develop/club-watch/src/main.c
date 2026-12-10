#include "watch.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_sig      = 0;
static volatile sig_atomic_t g_winch    = 0;
static volatile pid_t        g_child_pg = 0;

static void on_term_sig(int sig) {
    g_sig = sig;
    if (g_child_pg > 0) {
        kill(-g_child_pg, sig);
    }
}

static void on_winch(int sig) {
    (void)sig;
    g_winch = 1;
}

uint64_t cw_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static void set_nonblock(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static void sample_metrics(cw_state_t *st, const cw_cfg_t *cfg, int is_init) {
    /* 1. Espacio en disco O(1) con statvfs */
    const char *dir = (cfg->watch_dir && cfg->watch_dir[0]) ? cfg->watch_dir : ".";
    struct statvfs vfs;
    if (statvfs(dir, &vfs) == 0) {
        uint64_t bsize = (uint64_t)(vfs.f_frsize ? vfs.f_frsize : vfs.f_bsize);
        uint64_t avail_kb = (uint64_t)vfs.f_bavail * (bsize / 1024ULL);
        if (bsize < 1024ULL && bsize > 0) {
            avail_kb = ((uint64_t)vfs.f_bavail * bsize) / 1024ULL;
        }
        st->has_disk = 1;
        if (is_init) {
            st->disk_start_avail_kb = avail_kb;
        }
        st->disk_avail_kb = avail_kb;
        st->disk_delta_kb = (int64_t)st->disk_start_avail_kb - (int64_t)avail_kb;
        if (avail_kb < 64ULL * 1024ULL) {
            st->suspected_nospace = 1;
        }
    }

    /* 2. RAM del sistema (sysinfo) */
    struct sysinfo si;
    if (sysinfo(&si) == 0) {
        uint64_t unit = si.mem_unit ? (uint64_t)si.mem_unit : 1ULL;
        uint64_t total_mb = ((uint64_t)si.totalram * unit) / (1024ULL * 1024ULL);
        uint64_t free_mb  = (((uint64_t)si.freeram + (uint64_t)si.bufferram) * unit) / (1024ULL * 1024ULL);
        /* Mejor precision si /proc/meminfo tiene MemAvailable */
        FILE *mf = fopen("/proc/meminfo", "r");
        if (mf) {
            char line[128];
            while (fgets(line, sizeof(line), mf)) {
                unsigned long long avail_kb = 0;
                if (sscanf(line, "MemAvailable: %llu kB", &avail_kb) == 1) {
                    free_mb = avail_kb / 1024ULL;
                    break;
                }
            }
            fclose(mf);
        }
        st->ram_total_mb = total_mb;
        st->ram_used_mb  = (total_mb > free_mb) ? (total_mb - free_mb) : 0;
    }

    /* 3. Load average 1m */
    FILE *lf = fopen("/proc/loadavg", "r");
    if (lf) {
        double l1 = 0.0;
        if (fscanf(lf, "%lf", &l1) == 1) st->load1 = l1;
        fclose(lf);
    }
}

typedef struct {
    int    fd;
    int    is_stderr;
    int    eof;
    char   line[CW_LINE_MAX * 2];
    size_t len;
} cw_stream_t;

static void stream_flush_line(cw_stream_t *s, cw_state_t *st, uint64_t now_ms) {
    if (s->len == 0) return;
    cw_parser_feed_line(st, s->line, s->len, s->is_stderr, now_ms);
    s->len = 0;
}

static void stream_read(cw_stream_t *s, cw_state_t *st, uint64_t now_ms) {
    char buf[32768];
    for (;;) {
        ssize_t n = read(s->fd, buf, sizeof(buf));
        if (n > 0) {
            for (ssize_t i = 0; i < n; i++) {
                char c = buf[i];
                if (c == '\n') {
                    stream_flush_line(s, st, now_ms);
                } else if (c == '\r') {
                    /* Si el siguiente caracter es '\n', ignorar el '\r'; si no, es barra inline (curl/ninja) */
                    if (i + 1 < n && buf[i + 1] == '\n') continue;
                    stream_flush_line(s, st, now_ms);
                } else {
                    if (s->len + 1 < sizeof(s->line)) {
                        s->line[s->len++] = c;
                    } else {
                        /* Linea descomunal: volcar y seguir */
                        stream_flush_line(s, st, now_ms);
                        s->line[s->len++] = c;
                    }
                }
            }
        } else if (n == 0) {
            stream_flush_line(s, st, now_ms);
            s->eof = 1;
            break;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            stream_flush_line(s, st, now_ms);
            s->eof = 1;
            break;
        }
    }
}

static void usage(const char *prog) {
    printf("club-watch %s - Parser rapido de compilacion, UI en vivo y contexto de error para IA\n\n",
           CLUB_WATCH_VERSION);
    printf("Uso:\n");
    printf("  %s [opciones] -- <comando> [args...]    Modo wrapper (recomendado)\n", prog);
    printf("  <comando> 2>&1 | %s [opciones]          Modo filtro por stdin\n\n", prog);
    printf("Opciones:\n");
    printf("  -c, --cap <capitulo>   Capitulo actual (env: CLUB_CAP)\n");
    printf("  -p, --pkg <proyecto>   Nombre del proyecto/paquete (env: CLUB_PKG)\n");
    printf("  -v, --ver <version>    Version del proyecto (env: CLUB_VER)\n");
    printf("  -s, --stage <tag>      Etiqueta de perfil/fase (ej. 'lvl 3', 'stage1')\n");
    printf("  -o, --op <operacion>   Operacion inicial (download|extract|patch|configure|build|install|package)\n");
    printf("  -n, --lines <X>        Lineas de salida visibles en el panel (defecto: 6, 0=ocultar)\n");
    printf("  -d, --dir <ruta>       Directorio para medir delta de disco con statvfs (defecto: .)\n");
    printf("  -l, --log <ruta>       Guardar log completo limpio en este fichero\n");
    printf("  -r, --report <ruta>    Ruta del reporte IA en caso de error (defecto: /var/club/error o /tmp)\n");
    printf("      --fps <N>          Refresco maximo por segundo (defecto: 10)\n");
    printf("      --keep             No colapsar el panel al terminar correctamente\n");
    printf("      --plain            Sin redibujado ANSI (auto si stdout no es TTY)\n");
    printf("      --no-color         Desactiva colores ANSI\n");
    printf("      --raw              Ejecuta el comando directamente sin parsear\n");
    printf("  -V, --version          Muestra version\n");
    printf("  -h, --help             Muestra esta ayuda\n");
}

int main(int argc, char **argv) {
    cw_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.cap        = getenv("CLUB_CAP");
    cfg.pkg        = getenv("CLUB_PKG");
    cfg.ver        = getenv("CLUB_VER");
    cfg.stage      = getenv("CLUB_STAGE");
    cfg.watch_dir  = ".";
    cfg.view_lines = 6;
    cfg.fps        = 10;
    cfg.color      = isatty(STDOUT_FILENO);
    cfg.plain      = !isatty(STDOUT_FILENO);

    const char *env_raw = getenv("CLUB_RAW");
    if (env_raw && strcmp(env_raw, "1") == 0) cfg.raw = 1;

    const char *env_lines = getenv("CLUB_WATCH_LINES");
    if (env_lines && env_lines[0]) {
        int v = atoi(env_lines);
        if (v >= 0 && v <= CW_VIEWPORT_MAX) cfg.view_lines = v;
    }

    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--") == 0) {
            i++;
            break;
        } else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            usage(argv[0]);
            return 0;
        } else if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            printf("club-watch %s\n", CLUB_WATCH_VERSION);
            return 0;
        } else if ((strcmp(a, "-c") == 0 || strcmp(a, "--cap") == 0) && i + 1 < argc) {
            cfg.cap = argv[++i];
        } else if ((strcmp(a, "-p") == 0 || strcmp(a, "--pkg") == 0) && i + 1 < argc) {
            cfg.pkg = argv[++i];
        } else if ((strcmp(a, "-v") == 0 || strcmp(a, "--ver") == 0) && i + 1 < argc) {
            cfg.ver = argv[++i];
        } else if ((strcmp(a, "-s") == 0 || strcmp(a, "--stage") == 0) && i + 1 < argc) {
            cfg.stage = argv[++i];
        } else if ((strcmp(a, "-o") == 0 || strcmp(a, "--op") == 0) && i + 1 < argc) {
            cfg.op_hint = argv[++i];
        } else if ((strcmp(a, "-n") == 0 || strcmp(a, "--lines") == 0) && i + 1 < argc) {
            cfg.view_lines = atoi(argv[++i]);
            if (cfg.view_lines < 0) cfg.view_lines = 0;
            if (cfg.view_lines > CW_VIEWPORT_MAX) cfg.view_lines = CW_VIEWPORT_MAX;
        } else if ((strcmp(a, "-d") == 0 || strcmp(a, "--dir") == 0) && i + 1 < argc) {
            cfg.watch_dir = argv[++i];
        } else if ((strcmp(a, "-l") == 0 || strcmp(a, "--log") == 0) && i + 1 < argc) {
            cfg.log_path = argv[++i];
        } else if ((strcmp(a, "-r") == 0 || strcmp(a, "--report") == 0) && i + 1 < argc) {
            cfg.report_path = argv[++i];
        } else if (strcmp(a, "--fps") == 0 && i + 1 < argc) {
            cfg.fps = atoi(argv[++i]);
            if (cfg.fps < 1) cfg.fps = 1;
            if (cfg.fps > 30) cfg.fps = 30;
        } else if (strcmp(a, "--keep") == 0) {
            cfg.keep = 1;
        } else if (strcmp(a, "--plain") == 0) {
            cfg.plain = 1;
        } else if (strcmp(a, "--no-color") == 0) {
            cfg.color = 0;
        } else if (strcmp(a, "--raw") == 0) {
            cfg.raw = 1;
        } else if (a[0] == '-') {
            fprintf(stderr, "club-watch: opcion desconocida '%s'\n", a);
            usage(argv[0]);
            return 2;
        } else {
            /* Primer argumento no-flag tratado como inicio de comando */
            break;
        }
    }

    if (i < argc) {
        cfg.cmd_argc = argc - i;
        cfg.cmd_argv = &argv[i];
        if (!cfg.pkg || !cfg.pkg[0]) cfg.pkg = cfg.cmd_argv[0];
    }

    /* Passthrough puro si --raw o CLUB_RAW=1 */
    if (cfg.raw) {
        if (cfg.cmd_argc > 0) {
            execvp(cfg.cmd_argv[0], cfg.cmd_argv);
            perror("club-watch: execvp");
            return 127;
        }
        /* Modo stdin passthrough */
        char buf[16384];
        ssize_t n;
        while ((n = read(STDIN_FILENO, buf, sizeof(buf))) > 0) {
            ssize_t off = 0;
            while (off < n) {
                ssize_t w = write(STDOUT_FILENO, buf + off, (size_t)(n - off));
                if (w <= 0) break;
                off += w;
            }
        }
        return 0;
    }

    /* Estado en heap porque contiene ring buffers de lineas (~120 KB) */
    cw_state_t *st = calloc(1, sizeof(*st));
    if (!st) {
        perror("club-watch: calloc");
        return 1;
    }

    st->start_ms = cw_now_ms();
    st->last_out_ms = st->start_ms;
    st->rate_prev_ms = st->start_ms;

    if (cfg.log_path && cfg.log_path[0]) {
        st->log_fp = fopen(cfg.log_path, "w");
    }

    cw_parser_init(st, &cfg);
    sample_metrics(st, &cfg, 1);

    /* Instalar manejadores de senales */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_term_sig;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sa.sa_handler = on_winch;
    sigaction(SIGWINCH, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    cw_stream_t streams[2];
    memset(streams, 0, sizeof(streams));
    int nstreams = 0;
    pid_t child = -1;

    if (cfg.cmd_argc > 0) {
        int out_p[2], err_p[2];
        if (pipe(out_p) != 0 || pipe(err_p) != 0) {
            perror("club-watch: pipe");
            free(st);
            return 1;
        }

        child = fork();
        if (child < 0) {
            perror("club-watch: fork");
            free(st);
            return 1;
        }
        if (child == 0) {
            setpgid(0, 0);
            dup2(out_p[1], STDOUT_FILENO);
            dup2(err_p[1], STDERR_FILENO);
            close(out_p[0]); close(out_p[1]);
            close(err_p[0]); close(err_p[1]);

            /* Forzar flush por linea en herramientas Python/Ninja cuando sea posible */
            setenv("PYTHONUNBUFFERED", "1", 0);

            execvp(cfg.cmd_argv[0], cfg.cmd_argv);
            fprintf(stderr, "club-watch: no se pudo ejecutar '%s': %s\n",
                    cfg.cmd_argv[0], strerror(errno));
            _exit(127);
        }

        g_child_pg = child;
        close(out_p[1]);
        close(err_p[1]);
        set_nonblock(out_p[0]);
        set_nonblock(err_p[0]);

        streams[0].fd = out_p[0];
        streams[0].is_stderr = 0;
        streams[1].fd = err_p[0];
        streams[1].is_stderr = 1;
        nstreams = 2;
    } else {
        /* Modo filtro por stdin */
        set_nonblock(STDIN_FILENO);
        streams[0].fd = STDIN_FILENO;
        streams[0].is_stderr = 0;
        nstreams = 1;
    }

    cw_ui_init(st, &cfg);

    uint64_t frame_ms = (uint64_t)(1000 / (cfg.fps > 0 ? cfg.fps : 10));
    uint64_t last_render_ms = 0;
    uint64_t last_metric_ms = st->start_ms;

    if (!cfg.plain) {
        cw_ui_render(st, &cfg, st->start_ms);
        last_render_ms = st->start_ms;
    }

    for (;;) {
        struct pollfd pfds[2];
        int active = 0;
        int map[2];

        for (int s = 0; s < nstreams; s++) {
            if (!streams[s].eof) {
                pfds[active].fd = streams[s].fd;
                pfds[active].events = POLLIN | POLLHUP | POLLERR;
                pfds[active].revents = 0;
                map[active] = s;
                active++;
            }
        }
        if (active == 0) break;

        uint64_t now = cw_now_ms();
        int timeout_ms = (int)frame_ms;
        if (!cfg.plain && now >= last_render_ms) {
            uint64_t elapsed = now - last_render_ms;
            timeout_ms = (elapsed >= frame_ms) ? 0 : (int)(frame_ms - elapsed);
        } else if (cfg.plain) {
            timeout_ms = 250;
        }

        int rc = poll(pfds, (nfds_t)active, timeout_ms);
        now = cw_now_ms();

        if (rc > 0) {
            for (int k = 0; k < active; k++) {
                if (pfds[k].revents & (POLLIN | POLLHUP | POLLERR)) {
                    stream_read(&streams[map[k]], st, now);
                }
            }
        }

        if (g_winch) {
            g_winch = 0;
            cw_ui_update_winsize(st);
        }

        /* Muestrear metricas del sistema y velocidad cada 500ms */
        if (now - last_metric_ms >= 500) {
            sample_metrics(st, &cfg, 0);
            uint64_t dt = now - st->rate_prev_ms;
            if (dt > 0) {
                double inst = (double)(st->lines_total - st->rate_prev_lines) * 1000.0 / (double)dt;
                st->lines_per_sec = (st->lines_per_sec <= 0.1) ? inst : (0.6 * inst + 0.4 * st->lines_per_sec);
            }
            st->rate_prev_ms = now;
            st->rate_prev_lines = st->lines_total;
            last_metric_ms = now;
        }

        /* Redibujar a tasa acotada (max --fps) */
        if (!cfg.plain && (now - last_render_ms >= frame_ms)) {
            cw_ui_render(st, &cfg, now);
            last_render_ms = now;
        }
    }

    for (int s = 0; s < nstreams; s++) {
        if (streams[s].fd != STDIN_FILENO && streams[s].fd >= 0) {
            close(streams[s].fd);
        }
    }

    /* Recoger exit code y pico de RAM del hijo */
    if (child > 0) {
        int status = 0;
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
            /* esperar al hijo tras reenviar senal */
        }
        g_child_pg = 0;

        struct rusage ru;
        if (getrusage(RUSAGE_CHILDREN, &ru) == 0 && ru.ru_maxrss > 0) {
            st->child_peak_rss_kb = (uint64_t)ru.ru_maxrss;
        }

        if (WIFEXITED(status)) {
            st->exit_code = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            st->term_sig = WTERMSIG(status);
            st->exit_code = 128 + st->term_sig;
            if (st->term_sig == SIGKILL && !g_sig) {
                st->suspected_oom = 1;
            }
        } else {
            st->exit_code = 1;
        }
    } else {
        /* Modo filtro stdin: exit 1 si se detecto error explicito y se pidio reporte, o 0 si solo visualizacion */
        st->exit_code = (st->first_err_found && cfg.report_path) ? 1 : 0;
    }

    uint64_t end_ms = cw_now_ms();
    sample_metrics(st, &cfg, 0);

    if (st->log_fp) {
        fclose(st->log_fp);
        st->log_fp = NULL;
    }

    if (st->exit_code == 0) {
        cw_ui_finish_ok(st, &cfg, end_ms);
    } else {
        char rep_path[CW_PATH_MAX] = "";
        if (g_sig != SIGINT) {
            cw_report_write(st, &cfg, end_ms, rep_path, sizeof(rep_path));
        }
        cw_ui_finish_fail(st, &cfg, end_ms, rep_path);
    }

    int rc_out = st->exit_code;
    free(st);
    return rc_out;
}

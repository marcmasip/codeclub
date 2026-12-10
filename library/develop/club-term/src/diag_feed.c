#define _GNU_SOURCE
#include "term.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* Async non-blocking collector for `club-diag --env` + live /proc/stat CPU% */

static char     g_diag_bin[256] = "";
static int      g_pipe_fd = -1;
static pid_t    g_child_pid = -1;
static char     g_buf[8192];
static size_t   g_buf_len = 0;
static uint64_t g_last_diag_ms = 0;
static uint64_t g_last_cpu_ms = 0;

static uint64_t g_prev_total = 0;
static uint64_t g_prev_idle = 0;
static bool        g_have_prev_diag = false;
static led_state_t g_prev_sys = LED_OK;
static int         g_prev_issues = 0;
static int         g_prev_dmesg = 0;
static int         g_prev_reports = 0;

static int count_reports_in(const char *dir_path) {
    DIR *dir = opendir(dir_path);
    if (!dir) return 0;
    int count = 0;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        const char *n = de->d_name;
        size_t l = strlen(n);
        if (l > 7 && strcmp(n + l - 7, ".report") == 0) count++;
    }
    closedir(dir);
    return count;
}

static int count_club_error_reports(void) {
    return count_reports_in("/var/club/error") + count_reports_in("/run/club/error");
}

static void push_history(diag_data_t *d) {
    int c = d->cpu_pct;
    if (c < 0) c = 0;
    if (c > 100) c = 100;
    int t = (d->temp_max_c > -99.0) ? (int)d->temp_max_c : 0;
    if (t < 0) t = 0;
    if (t > 100) t = 100;

    d->hist_cpu[d->hist_head] = (uint8_t)c;
    d->hist_tmp[d->hist_head] = (uint8_t)t;
    d->hist_head = (d->hist_head + 1) % DIAG_HIST_LEN;
    if (d->hist_count < DIAG_HIST_LEN) d->hist_count++;
}

static void sample_cpu_procstat(diag_data_t *d) {
    FILE *f = fopen("/proc/stat", "r");
    if (!f) return;
    unsigned long long u, n, s, idle, iow = 0, irq = 0, sirq = 0, steal = 0;
    if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
               &u, &n, &s, &idle, &iow, &irq, &sirq, &steal) >= 4) {
        uint64_t idle_all = idle + iow;
        uint64_t total = u + n + s + idle_all + irq + sirq + steal;
        if (g_prev_total > 0 && total > g_prev_total) {
            uint64_t dt = total - g_prev_total;
            uint64_t di = idle_all - g_prev_idle;
            int pct = (int)(((dt - di) * 100ULL) / dt);
            if (pct < 0) pct = 0;
            if (pct > 100) pct = 100;
            d->cpu_pct = pct;
        }
        g_prev_total = total;
        g_prev_idle = idle_all;
    }
    fclose(f);
}

static void find_diag_binary(const char *override_path) {
    if (override_path && override_path[0] && access(override_path, X_OK) == 0) {
        snprintf(g_diag_bin, sizeof(g_diag_bin), "%s", override_path);
        return;
    }
    const char *candidates[] = {
        "/usr/bin/club-diag",
        "/usr/local/bin/club-diag",
        "/sbin/club-diag",
        "../club-diag/club-diag",
        "/home/marc/Proyectos/codeclub/library/develop/club-diag/club-diag",
        NULL
    };
    for (int i = 0; candidates[i]; i++) {
        if (access(candidates[i], X_OK) == 0) {
            snprintf(g_diag_bin, sizeof(g_diag_bin), "%s", candidates[i]);
            return;
        }
    }
    g_diag_bin[0] = '\0';
}

static void parse_env_text(diag_data_t *d, char *text) {
    d->temp_max_c = -100.0;
    d->fans = 0;
    d->fan_max_rpm = -1;
    d->bat_pct = -1;
    d->ro_fs = false;
    d->gpu_ok = false;
    d->ntp_sync = false;
    d->rtc_ok = false;
    d->cgroup2_ok = false;
    d->led_sys = LED_OK;
    d->temp_max_src[0] = '\0';
    d->power_ac[0] = '\0';
    d->power_w[0] = '\0';

    char *save = NULL;
    for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line;
        const char *v = eq + 1;

        if (strcmp(k, "HOST") == 0) snprintf(d->host, sizeof(d->host), "%s", v);
        else if (strcmp(k, "ROLE") == 0) snprintf(d->role, sizeof(d->role), "%s", v);
        else if (strcmp(k, "ARCH") == 0) snprintf(d->arch, sizeof(d->arch), "%s", v);
        else if (strcmp(k, "KERNEL") == 0) snprintf(d->kernel, sizeof(d->kernel), "%s", v);
        else if (strcmp(k, "CPU_DRIVER") == 0) snprintf(d->cpu_driver, sizeof(d->cpu_driver), "%s", v);
        else if (strcmp(k, "CPU_GOV") == 0) snprintf(d->cpu_gov, sizeof(d->cpu_gov), "%s", v);
        else if (strcmp(k, "CPUS") == 0) d->cpus_total = atoi(v);
        else if (strcmp(k, "CPU_ONLINE") == 0) d->cpus_online = atoi(v);
        else if (strcmp(k, "CPU_FREQ_MHZ") == 0) d->cpu_freq_mhz = atoi(v);
        else if (strcmp(k, "CPU_THROTTLE") == 0) d->cpu_throttle = atoi(v);
        else if (strcmp(k, "RAM_TOTAL_MB") == 0) d->ram_total_mb = atol(v);
        else if (strcmp(k, "RAM_AVAIL_MB") == 0) d->ram_avail_mb = atol(v);
        else if (strcmp(k, "RAM_AVAIL_PCT") == 0) d->ram_avail_pct = atoi(v);
        else if (strcmp(k, "SWAP_USED_MB") == 0) d->swap_used_mb = atol(v);
        else if (strcmp(k, "OOM_KILLS") == 0) d->oom_kills = atoi(v);
        else if (strcmp(k, "ROOT_FREE_MB") == 0) d->root_free_mb = atol(v);
        else if (strcmp(k, "ROOT_FREE_PCT") == 0) d->root_free_pct = atoi(v);
        else if (strcmp(k, "RO_FS") == 0) d->ro_fs = (atoi(v) > 0);
        else if (strcmp(k, "CGROUP2") == 0) d->cgroup2_ok = (strcmp(v, "yes") == 0);
        else if (strcmp(k, "CLOCKSOURCE") == 0) snprintf(d->clocksource, sizeof(d->clocksource), "%s", v);
        else if (strcmp(k, "RTC") == 0) d->rtc_ok = (strcmp(v, "yes") == 0);
        else if (strcmp(k, "NTP_SYNC") == 0) d->ntp_sync = (strcmp(v, "yes") == 0);
        else if (strcmp(k, "GPU_DRIVER") == 0) snprintf(d->gpu_driver, sizeof(d->gpu_driver), "%s", v);
        else if (strcmp(k, "GPU_RENDER") == 0) d->gpu_ok = (atoi(v) > 0);
        else if (strcmp(k, "TEMP_MAX_C") == 0 && strcmp(v, "na") != 0) d->temp_max_c = atof(v);
        else if (strcmp(k, "TEMP_MAX_SRC") == 0 && strcmp(v, "na") != 0) snprintf(d->temp_max_src, sizeof(d->temp_max_src), "%s", v);
        else if (strcmp(k, "FANS") == 0) d->fans = atoi(v);
        else if (strcmp(k, "FAN_MAX_RPM") == 0) d->fan_max_rpm = atoi(v);
        else if (strcmp(k, "POWER_AC") == 0) snprintf(d->power_ac, sizeof(d->power_ac), "%s", v);
        else if (strcmp(k, "POWER_W") == 0) snprintf(d->power_w, sizeof(d->power_w), "%s", v);
        else if (strcmp(k, "BAT_PCT") == 0 && strcmp(v, "na") != 0) d->bat_pct = atoi(v);
        else if (strcmp(k, "TAINT") == 0) d->taint = atoi(v);
        else if (strcmp(k, "DMESG_ERRS") == 0) d->dmesg_errs = atoi(v);
        else if (strcmp(k, "PROCS_Z") == 0) d->procs_z = atoi(v);
        else if (strcmp(k, "PROCS_D") == 0) d->procs_d = atoi(v);
        else if (strcmp(k, "DIAG_ISSUES") == 0) d->issues = atoi(v);
        else if (strcmp(k, "PREFLIGHT") == 0) snprintf(d->preflight, sizeof(d->preflight), "%s", v);
        else if (strcmp(k, "DIAG_STATUS") == 0) {
            if (strcmp(v, "ok") == 0) d->led_sys = LED_OK;
            else if (strcmp(v, "warn") == 0) d->led_sys = LED_WARN;
            else d->led_sys = LED_FAIL;
        }
    }

    d->error_reports = count_club_error_reports();

    /* Derive per-subsystem pixel LEDs */
    d->led_cpu = (d->cpu_pct >= 92 || d->cpu_throttle > 0) ? LED_FAIL : (d->cpu_pct >= 75 ? LED_WARN : LED_OK);
    d->led_mem = (d->ram_avail_pct <= 5 || d->oom_kills > 0) ? LED_FAIL : (d->ram_avail_pct <= 15 ? LED_WARN : LED_OK);
    if (d->temp_max_c < -99.0) d->led_tmp = LED_OFF;
    else d->led_tmp = (d->temp_max_c >= 90.0) ? LED_FAIL : (d->temp_max_c >= 78.0 ? LED_WARN : LED_OK);

    d->led_fan = (d->fan_max_rpm < 0) ? LED_OFF : (d->fan_max_rpm > 0 ? LED_OK : LED_WARN);
    d->led_dsk = d->ro_fs ? LED_FAIL : ((d->root_free_pct <= 5) ? LED_FAIL : (d->root_free_pct <= 15 ? LED_WARN : LED_OK));
    d->led_clk = d->ntp_sync ? LED_OK : LED_WARN;
    d->led_gpu = d->gpu_ok ? LED_OK : LED_OFF;
    d->valid = true;

    /* Edge-detect club-diag status changes for live toast notifications */
    if (g_have_prev_diag) {
        if (d->error_reports > g_prev_reports) {
            d->alert_pending = true;
            d->alert_emoji   = 0x274Cu;
            d->alert_col     = COL_FAIL;
            snprintf(d->alert_title, sizeof(d->alert_title), "CLUB ERROR REPORT");
            snprintf(d->alert_msg, sizeof(d->alert_msg), "%d reporte(s) · Pulsa F10", d->error_reports);
        } else if (d->led_sys > g_prev_sys || d->issues > g_prev_issues) {
            d->alert_pending = true;
            d->alert_emoji   = (d->led_sys == LED_FAIL) ? 0x1F534u : 0x26A0u;
            d->alert_col     = (d->led_sys == LED_FAIL) ? COL_FAIL : COL_WARN;
            snprintf(d->alert_title, sizeof(d->alert_title), "club-diag %s",
                     d->led_sys == LED_FAIL ? "FAIL" : "WARN");
            snprintf(d->alert_msg, sizeof(d->alert_msg), "%d issue(s) · TMP %.0fC",
                     d->issues, d->temp_max_c > -99.0 ? d->temp_max_c : 0.0);
        } else if (d->dmesg_errs > g_prev_dmesg && g_prev_dmesg >= 0) {
            d->alert_pending = true;
            d->alert_emoji   = 0x1F525u;
            d->alert_col     = COL_WARN;
            snprintf(d->alert_title, sizeof(d->alert_title), "KERNEL DMESG");
            snprintf(d->alert_msg, sizeof(d->alert_msg), "%d kernel error(s) detected", d->dmesg_errs);
        } else if (g_prev_sys != LED_OK && d->led_sys == LED_OK) {
            d->alert_pending = true;
            d->alert_emoji   = 0x2705u;
            d->alert_col     = COL_OK;
            snprintf(d->alert_title, sizeof(d->alert_title), "club-diag OK");
            snprintf(d->alert_msg, sizeof(d->alert_msg), "Todos los subsistemas OK");
        }
    }
    g_have_prev_diag = true;
    g_prev_sys = d->led_sys;
    g_prev_issues = d->issues;
    g_prev_dmesg = d->dmesg_errs;
    g_prev_reports = d->error_reports;
}

static void start_diag_child(void) {
    if (!g_diag_bin[0] || g_pipe_fd >= 0) return;

    int fds[2];
    if (pipe(fds) < 0) return;

    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return;
    }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
        close(fds[1]);
        execl(g_diag_bin, "club-diag", "--env", "--fast", (char *)NULL);
        _exit(127);
    }

    close(fds[1]);
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    g_pipe_fd = fds[0];
    g_child_pid = pid;
    g_buf_len = 0;
}

void diag_feed_init(diag_data_t *d, const char *diag_bin) {
    memset(d, 0, sizeof(*d));
    snprintf(d->host, sizeof(d->host), "codeclub");
    snprintf(d->kernel, sizeof(d->kernel), "linux");
    d->temp_max_c = -100.0;
    d->fan_max_rpm = -1;
    d->bat_pct = -1;
    find_diag_binary(diag_bin);
    sample_cpu_procstat(d);

    /* Fast initial read from /run/club/diag.env if present, then kick async refresh */
    FILE *f = fopen("/run/club/diag.env", "r");
    if (f) {
        char tmp[4096];
        size_t n = fread(tmp, 1, sizeof(tmp) - 1, f);
        tmp[n] = '\0';
        fclose(f);
        if (n > 0) parse_env_text(d, tmp);
    }
    start_diag_child();
}

void diag_feed_poll(diag_data_t *d, uint64_t now_ms) {
    /* Smooth 1Hz /proc/stat CPU% + sparkline history update */
    if (now_ms - g_last_cpu_ms >= 900) {
        g_last_cpu_ms = now_ms;
        sample_cpu_procstat(d);
        push_history(d);
        if (d->valid) {
            d->led_cpu = (d->cpu_pct >= 92) ? LED_FAIL : (d->cpu_pct >= 75 ? LED_WARN : LED_OK);
        }
    }

    /* Drain non-blocking pipe from club-diag --env */
    if (g_pipe_fd >= 0) {
        for (;;) {
            if (g_buf_len >= sizeof(g_buf) - 1) break;
            ssize_t n = read(g_pipe_fd, g_buf + g_buf_len, sizeof(g_buf) - 1 - g_buf_len);
            if (n > 0) {
                g_buf_len += (size_t)n;
            } else if (n == 0) {
                g_buf[g_buf_len] = '\0';
                close(g_pipe_fd);
                g_pipe_fd = -1;
                if (g_child_pid > 0) {
                    waitpid(g_child_pid, NULL, WNOHANG);
                    g_child_pid = -1;
                }
                if (g_buf_len > 0) parse_env_text(d, g_buf);
                g_last_diag_ms = now_ms;
                break;
            } else {
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                close(g_pipe_fd);
                g_pipe_fd = -1;
                break;
            }
        }
    } else if (now_ms - g_last_diag_ms >= 3000) {
        g_last_diag_ms = now_ms;
        start_diag_child();
    }
}

void diag_feed_force_refresh(uint64_t now_ms) {
    g_last_diag_ms = now_ms;
    start_diag_child();
}

void diag_feed_shutdown(void) {
    if (g_pipe_fd >= 0) {
        close(g_pipe_fd);
        g_pipe_fd = -1;
    }
    if (g_child_pid > 0) {
        kill(g_child_pid, SIGTERM);
        waitpid(g_child_pid, NULL, WNOHANG);
        g_child_pid = -1;
    }
}

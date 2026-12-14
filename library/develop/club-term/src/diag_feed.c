#define _GNU_SOURCE
#include "term.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* Async non-blocking collector for `club-diag --env` + 1Hz /proc/stat + /proc/diskstats */

static char     g_diag_bin[256] = "";
static int      g_pipe_fd = -1;
static pid_t    g_child_pid = -1;
static char     g_buf[16384];
static size_t   g_buf_len = 0;
static uint64_t g_last_diag_ms = 0;
static uint64_t g_last_1hz_ms = 0;

static uint64_t g_prev_total = 0;
static uint64_t g_prev_idle = 0;
static uint64_t g_prev_iow = 0;

static uint64_t g_prev_io_rbytes = 0;
static uint64_t g_prev_io_wbytes = 0;
static uint64_t g_prev_io_ms_max = 0;
static uint64_t g_prev_io_ts_ms  = 0;

static bool        g_have_prev_diag = false;
static led_state_t g_prev_sys = LED_OK;
static int         g_prev_issues = 0;
static int         g_prev_dmesg = 0;
static int         g_prev_reports = 0;

static int clamp_pct(int v) {
    if (v < 0) return 0;
    if (v > 100) return 100;
    return v;
}

static int calc_agg_pct(int cpu_pct, int io_pct) {
    cpu_pct = clamp_pct(cpu_pct);
    io_pct  = clamp_pct(io_pct);
    int hi = (cpu_pct > io_pct) ? cpu_pct : io_pct;
    int lo = (cpu_pct > io_pct) ? io_pct : cpu_pct;
    return clamp_pct(hi + lo / 4);
}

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

double diag_active_temp(const diag_data_t *d, const char **out_src, bool *out_manual) {
    if (out_manual) *out_manual = false;
    if (!d) {
        if (out_src) *out_src = "n/a";
        return -100.0;
    }
    if (d->temp_sel_idx >= 0 && d->temp_sel_idx < d->temp_sensor_count) {
        if (out_src) *out_src = d->temp_sensors[d->temp_sel_idx].label;
        if (out_manual) *out_manual = true;
        return d->temp_sensors[d->temp_sel_idx].temp_c;
    }
    if (d->temp_primary_c > -99.0) {
        if (out_src) *out_src = d->temp_primary_src[0] ? d->temp_primary_src : "cpu";
        return d->temp_primary_c;
    }
    if (d->temp_max_c > -99.0) {
        if (out_src) *out_src = d->temp_max_src[0] ? d->temp_max_src : "max";
        return d->temp_max_c;
    }
    if (out_src) *out_src = "n/a";
    return -100.0;
}

static void refresh_temp_led(diag_data_t *d) {
    double tc = diag_active_temp(d, NULL, NULL);
    if (tc < -99.0) d->led_tmp = LED_OFF;
    else d->led_tmp = (tc >= 90.0) ? LED_FAIL : (tc >= 78.0 ? LED_WARN : LED_OK);
}

static void load_saved_temp_pref(diag_data_t *d) {
    const char *paths[2] = { "/run/club/term.temp_sensor", "/tmp/club-term.temp_sensor" };
    for (int i = 0; i < 2; i++) {
        FILE *f = fopen(paths[i], "r");
        if (!f) continue;
        char buf[64] = "";
        if (fgets(buf, sizeof(buf), f)) {
            size_t l = strlen(buf);
            while (l > 0 && (buf[l - 1] == '\n' || buf[l - 1] == '\r' || buf[l - 1] == ' '))
                buf[--l] = '\0';
            if (buf[0] && strcmp(buf, "auto") != 0) {
                snprintf(d->temp_sel_label, sizeof(d->temp_sel_label), "%.39s", buf);
            }
        }
        fclose(f);
        return;
    }
}

static void save_temp_pref(const char *label) {
    const char *path = (access("/run/club", W_OK) == 0)
        ? "/run/club/term.temp_sensor"
        : "/tmp/club-term.temp_sensor";
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "%s\n", (label && label[0]) ? label : "auto");
    fclose(f);
}

void diag_feed_cycle_temp(diag_data_t *d, int delta) {
    if (!d || d->temp_sensor_count <= 0) return;
    int total = d->temp_sensor_count + 1; /* -1 (AUTO) + 0..N-1 */
    int pos = (d->temp_sel_idx < 0) ? 0 : (d->temp_sel_idx + 1);
    pos = (pos + delta) % total;
    if (pos < 0) pos += total;

    if (pos == 0) {
        d->temp_sel_idx = -1;
        d->temp_sel_label[0] = '\0';
        save_temp_pref("auto");
    } else {
        d->temp_sel_idx = pos - 1;
        snprintf(d->temp_sel_label, sizeof(d->temp_sel_label), "%s",
                 d->temp_sensors[d->temp_sel_idx].label);
        save_temp_pref(d->temp_sel_label);
    }
    refresh_temp_led(d);
}

static void push_history(diag_data_t *d) {
    int c = clamp_pct(d->cpu_pct);
    double tc = diag_active_temp(d, NULL, NULL);
    int t = (tc > -99.0) ? clamp_pct((int)tc) : 0;
    int io = clamp_pct(d->io_util_pct);

    d->hist_cpu[d->hist_head] = (uint8_t)c;
    d->hist_tmp[d->hist_head] = (uint8_t)t;
    d->hist_io[d->hist_head]  = (uint8_t)io;
    d->hist_head = (d->hist_head + 1) % DIAG_HIST_LEN;
    if (d->hist_count < DIAG_HIST_LEN) d->hist_count++;

    /* 60-second (1-minute) rolling ring buffer */
    d->ring_cpu[d->ring_head]  = (uint8_t)c;
    d->ring_io[d->ring_head]   = (uint8_t)io;
    d->ring_iokb[d->ring_head] = (float)(d->io_read_kbps + d->io_write_kbps);
    d->ring_head = (d->ring_head + 1) % DIAG_1M_LEN;
    if (d->ring_count < DIAG_1M_LEN) d->ring_count++;

    if (d->ring_count > 0) {
        long sc = 0, sio = 0;
        double skb = 0.0;
        for (int i = 0; i < d->ring_count; i++) {
            sc  += d->ring_cpu[i];
            sio += d->ring_io[i];
            skb += (double)d->ring_iokb[i];
        }
        d->cpu_1m_pct = (int)(sc / d->ring_count);
        d->io_1m_pct  = (int)(sio / d->ring_count);
        d->io_1m_kbps = skb / (double)d->ring_count;
    }
    d->agg_live_pct = calc_agg_pct(d->cpu_pct, d->io_util_pct);
    d->agg_1m_pct   = calc_agg_pct(d->cpu_1m_pct, d->io_1m_pct);
    d->led_io = (d->io_util_pct >= 85) ? LED_FAIL : (d->io_util_pct >= 55 ? LED_WARN : LED_OK);
}

static void sample_cpu_procstat(diag_data_t *d) {
    FILE *f = fopen("/proc/stat", "r");
    if (!f) return;
    unsigned long long u = 0, n = 0, s = 0, idle = 0, iow = 0, irq = 0, sirq = 0, steal = 0;
    if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
               &u, &n, &s, &idle, &iow, &irq, &sirq, &steal) >= 4) {
        uint64_t idle_all = idle + iow;
        uint64_t total = u + n + s + idle_all + irq + sirq + steal;
        if (g_prev_total > 0 && total > g_prev_total) {
            uint64_t dt = total - g_prev_total;
            uint64_t di = (idle_all >= g_prev_idle) ? (idle_all - g_prev_idle) : 0;
            uint64_t dw = (iow >= g_prev_iow) ? (iow - g_prev_iow) : 0;
            d->cpu_pct     = clamp_pct((int)(((dt - di) * 100ULL) / dt));
            d->cpu_iow_pct = clamp_pct((int)((dw * 100ULL) / dt));
        }
        g_prev_total = total;
        g_prev_idle  = idle_all;
        g_prev_iow   = iow;
    }
    fclose(f);
}

static bool is_whole_phys_disk(const char *dev) {
    size_t l = strlen(dev);
    if (l < 3) return false;
    if (strncmp(dev, "nvme", 4) == 0)
        return (strchr(dev + 4, 'n') != NULL && strchr(dev + 4, 'p') == NULL);
    if (strncmp(dev, "mmcblk", 6) == 0)
        return (strchr(dev + 6, 'p') == NULL && strstr(dev, "boot") == NULL && strstr(dev, "rpmb") == NULL);
    if ((strncmp(dev, "sd", 2) == 0 || strncmp(dev, "vd", 2) == 0 ||
         strncmp(dev, "hd", 2) == 0 || strncmp(dev, "xvd", 3) == 0) &&
        !isdigit((unsigned char)dev[l - 1]))
        return true;
    return false;
}

static void sample_disk_io(diag_data_t *d, uint64_t now_ms) {
    FILE *f = fopen("/proc/diskstats", "r");
    if (!f) return;
    uint64_t rb = 0, wb = 0, max_ms = 0;
    int disks = 0;
    char line[384];
    while (fgets(line, sizeof(line), f)) {
        unsigned int maj = 0, min = 0;
        char dev[64] = "";
        unsigned long long r_ios = 0, r_mer = 0, r_sec = 0, r_ms = 0;
        unsigned long long w_ios = 0, w_mer = 0, w_sec = 0, w_ms = 0;
        unsigned long long in_flt = 0, io_ms = 0;
        if (sscanf(line, " %u %u %63s %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
                   &maj, &min, dev, &r_ios, &r_mer, &r_sec, &r_ms,
                   &w_ios, &w_mer, &w_sec, &w_ms, &in_flt, &io_ms) < 13)
            continue;
        if (!is_whole_phys_disk(dev)) continue;
        rb += r_sec * 512ULL;
        wb += w_sec * 512ULL;
        if (io_ms > max_ms) max_ms = io_ms;
        disks++;
    }
    fclose(f);
    if (disks == 0) return;

    if (g_prev_io_ts_ms > 0 && now_ms > g_prev_io_ts_ms) {
        double dt = (double)(now_ms - g_prev_io_ts_ms) / 1000.0;
        if (dt >= 0.2) {
            uint64_t dr  = (rb >= g_prev_io_rbytes) ? (rb - g_prev_io_rbytes) : 0;
            uint64_t dw  = (wb >= g_prev_io_wbytes) ? (wb - g_prev_io_wbytes) : 0;
            uint64_t dms = (max_ms >= g_prev_io_ms_max) ? (max_ms - g_prev_io_ms_max) : 0;
            d->io_read_kbps  = ((double)dr / 1024.0) / dt;
            d->io_write_kbps = ((double)dw / 1024.0) / dt;
            int util = (int)(((double)dms / (dt * 1000.0)) * 100.0);
            d->io_util_pct = clamp_pct(util);
        }
    }
    g_prev_io_rbytes = rb;
    g_prev_io_wbytes = wb;
    g_prev_io_ms_max = max_ms;
    g_prev_io_ts_ms  = now_ms;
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

static void parse_temp_sensors_list(diag_data_t *d, const char *val) {
    d->temp_sensor_count = 0;
    char copy[1024];
    snprintf(copy, sizeof(copy), "%s", val);
    char *save = NULL;
    for (char *tok = strtok_r(copy, "|", &save); tok && d->temp_sensor_count < DIAG_MAX_TERM_TEMPS;
         tok = strtok_r(NULL, "|", &save)) {
        char *c1 = strchr(tok, ',');
        if (!c1) continue;
        *c1 = '\0';
        char *c2 = strchr(c1 + 1, ',');
        if (!c2) continue;
        *c2 = '\0';
        term_temp_sensor_t *ts = &d->temp_sensors[d->temp_sensor_count++];
        snprintf(ts->label, sizeof(ts->label), "%.39s", tok);
        snprintf(ts->kind, sizeof(ts->kind), "%.7s", c1 + 1);
        ts->temp_c = atof(c2 + 1);
    }

    /* Re-resolve manual sensor selection by sticky label */
    d->temp_sel_idx = -1;
    if (d->temp_sel_label[0]) {
        for (int i = 0; i < d->temp_sensor_count; i++) {
            if (strcmp(d->temp_sensors[i].label, d->temp_sel_label) == 0) {
                d->temp_sel_idx = i;
                break;
            }
        }
    }
}

/* Parse PROJ_i=name|state|ctrs|pids|cpu|cpu1m|io|io1m|mem|dused|davail|dpct|cpu_usec|io_bytes */
static void parse_proj_record(diag_data_t *d, const char *val, uint64_t now_ms,
                              term_proj_kpi_t *next_arr, int *next_cnt) {
    if (*next_cnt >= DIAG_MAX_TERM_PROJS) return;
    char copy[256];
    snprintf(copy, sizeof(copy), "%s", val);

    char *f[14] = {0};
    int nf = 0;
    char *p = copy;
    while (nf < 14) {
        f[nf++] = p;
        char *bar = strchr(p, '|');
        if (!bar) break;
        *bar = '\0';
        p = bar + 1;
    }
    if (nf < 12) return;

    term_proj_kpi_t *pr = &next_arr[*next_cnt];
    memset(pr, 0, sizeof(*pr));
    snprintf(pr->name, sizeof(pr->name), "%.39s", f[0]);
    snprintf(pr->state, sizeof(pr->state), "%.15s", f[1]);
    pr->containers    = atoi(f[2]);
    pr->pids          = atoi(f[3]);
    pr->cpu_live_pct  = atof(f[4]);
    pr->cpu_1m_pct    = atof(f[5]);
    pr->io_live_kbps  = atof(f[6]);
    pr->io_1m_kbps    = atof(f[7]);
    pr->mem_mb        = atol(f[8]);
    pr->disk_used_mb  = atol(f[9]);
    pr->disk_avail_mb = atol(f[10]);
    pr->disk_used_pct = atoi(f[11]);

    uint64_t cur_cu = (nf >= 13) ? strtoull(f[12], NULL, 10) : 0;
    uint64_t cur_io = (nf >= 14) ? strtoull(f[13], NULL, 10) : 0;

    /* Preserve in-memory delta & 1m EWMA across polls (works even without writable /run/club) */
    const term_proj_kpi_t *old = NULL;
    for (int i = 0; i < d->proj_count; i++) {
        if (strcmp(d->projs[i].name, pr->name) == 0) { old = &d->projs[i]; break; }
    }
    if (old && old->have_prev && now_ms > old->prev_ms && nf >= 14) {
        double dt = (double)(now_ms - old->prev_ms) / 1000.0;
        if (dt >= 0.5 && dt <= 60.0) {
            double ncpus = (d->cpus_online > 0) ? (double)d->cpus_online : 1.0;
            uint64_t dcu = (cur_cu >= old->prev_cpu_usec) ? (cur_cu - old->prev_cpu_usec) : 0;
            uint64_t dio = (cur_io >= old->prev_io_bytes) ? (cur_io - old->prev_io_bytes) : 0;
            double live_c = ((double)dcu / (dt * 1e6 * ncpus)) * 100.0;
            if (live_c > 100.0) live_c = 100.0;
            double live_io = ((double)dio / 1024.0) / dt;
            if (pr->cpu_live_pct <= 0.01 && live_c > 0.0) pr->cpu_live_pct = live_c;
            if (pr->io_live_kbps <= 0.01 && live_io > 0.0) pr->io_live_kbps = live_io;
            double alpha = dt / (60.0 + dt);
            if (old->have_1m) {
                pr->cpu_1m_pct = old->cpu_1m_pct + alpha * (pr->cpu_live_pct - old->cpu_1m_pct);
                pr->io_1m_kbps = old->io_1m_kbps + alpha * (pr->io_live_kbps - old->io_1m_kbps);
            } else {
                pr->cpu_1m_pct = pr->cpu_live_pct;
                pr->io_1m_kbps = pr->io_live_kbps;
            }
            pr->have_1m = true;
        }
    }
    if (nf >= 14) {
        pr->prev_cpu_usec = cur_cu;
        pr->prev_io_bytes = cur_io;
        pr->prev_ms = now_ms;
        pr->have_prev = true;
    }
    (*next_cnt)++;
}

static void parse_env_text(diag_data_t *d, char *text, uint64_t now_ms) {
    d->temp_primary_c = -100.0;
    d->temp_cpu_c     = -100.0;
    d->temp_gpu_c     = -100.0;
    d->temp_disk_c    = -100.0;
    d->temp_max_c     = -100.0;
    d->fans = 0;
    d->fan_max_rpm = -1;
    d->bat_pct = -1;
    d->ro_fs = false;
    d->gpu_ok = false;
    d->ntp_sync = false;
    d->rtc_ok = false;
    d->cgroup2_ok = false;
    d->led_sys = LED_OK;
    d->temp_primary_src[0] = '\0';
    d->temp_primary_kind[0] = '\0';
    d->temp_max_src[0] = '\0';
    d->power_ac[0] = '\0';
    d->power_w[0] = '\0';
    d->proj_up = 0;
    d->proj_fail = 0;

    term_proj_kpi_t next_projs[DIAG_MAX_TERM_PROJS];
    int next_proj_cnt = 0;
    bool saw_proj_keys = false;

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
        else if (strcmp(k, "TEMP_PRIMARY_C") == 0 && strcmp(v, "na") != 0) d->temp_primary_c = atof(v);
        else if (strcmp(k, "TEMP_PRIMARY_SRC") == 0 && strcmp(v, "na") != 0) snprintf(d->temp_primary_src, sizeof(d->temp_primary_src), "%.39s", v);
        else if (strcmp(k, "TEMP_PRIMARY_KIND") == 0) snprintf(d->temp_primary_kind, sizeof(d->temp_primary_kind), "%.7s", v);
        else if (strcmp(k, "TEMP_CPU_C") == 0 && strcmp(v, "na") != 0) d->temp_cpu_c = atof(v);
        else if (strcmp(k, "TEMP_GPU_C") == 0 && strcmp(v, "na") != 0) d->temp_gpu_c = atof(v);
        else if (strcmp(k, "TEMP_DISK_C") == 0 && strcmp(v, "na") != 0) d->temp_disk_c = atof(v);
        else if (strcmp(k, "TEMP_MAX_C") == 0 && strcmp(v, "na") != 0) d->temp_max_c = atof(v);
        else if (strcmp(k, "TEMP_MAX_SRC") == 0 && strcmp(v, "na") != 0) snprintf(d->temp_max_src, sizeof(d->temp_max_src), "%.39s", v);
        else if (strcmp(k, "TEMP_SENSORS") == 0) parse_temp_sensors_list(d, v);
        else if (strcmp(k, "PROJ_COUNT") == 0) saw_proj_keys = true;
        else if (strcmp(k, "PROJ_UP") == 0) d->proj_up = atoi(v);
        else if (strcmp(k, "PROJ_FAIL") == 0) d->proj_fail = atoi(v);
        else if (strncmp(k, "PROJ_", 5) == 0 && isdigit((unsigned char)k[5])) {
            saw_proj_keys = true;
            parse_proj_record(d, v, now_ms, next_projs, &next_proj_cnt);
        }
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

    if (saw_proj_keys) {
        d->proj_count = next_proj_cnt;
        if (next_proj_cnt > 0)
            memcpy(d->projs, next_projs, (size_t)next_proj_cnt * sizeof(term_proj_kpi_t));
    }

    /* Backward compatibility if older club-diag lacked TEMP_PRIMARY_C */
    if (d->temp_primary_c < -99.0 && d->temp_max_c > -99.0) {
        d->temp_primary_c = d->temp_max_c;
        snprintf(d->temp_primary_src, sizeof(d->temp_primary_src), "%s", d->temp_max_src);
    }

    d->error_reports = count_club_error_reports();

    /* Derive per-subsystem pixel LEDs */
    d->led_cpu = (d->cpu_pct >= 92 || d->cpu_throttle > 0) ? LED_FAIL : (d->cpu_pct >= 75 ? LED_WARN : LED_OK);
    d->led_mem = (d->ram_avail_pct <= 5 || d->oom_kills > 0) ? LED_FAIL : (d->ram_avail_pct <= 15 ? LED_WARN : LED_OK);
    refresh_temp_led(d);
    d->led_fan = (d->fan_max_rpm < 0) ? LED_OFF : (d->fan_max_rpm > 0 ? LED_OK : LED_WARN);
    d->led_dsk = d->ro_fs ? LED_FAIL : ((d->root_free_pct <= 5) ? LED_FAIL : (d->root_free_pct <= 15 ? LED_WARN : LED_OK));
    d->led_clk = d->ntp_sync ? LED_OK : LED_WARN;
    d->led_gpu = d->gpu_ok ? LED_OK : LED_OFF;
    d->led_io  = (d->io_util_pct >= 85) ? LED_FAIL : (d->io_util_pct >= 55 ? LED_WARN : LED_OK);
    d->valid = true;

    /* Edge-detect club-diag status changes for live toast notifications */
    if (g_have_prev_diag) {
        double tc = diag_active_temp(d, NULL, NULL);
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
                     d->issues, tc > -99.0 ? tc : 0.0);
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
    d->temp_primary_c = -100.0;
    d->temp_cpu_c     = -100.0;
    d->temp_gpu_c     = -100.0;
    d->temp_disk_c    = -100.0;
    d->temp_max_c     = -100.0;
    d->temp_sel_idx   = -1;
    d->fan_max_rpm    = -1;
    d->bat_pct        = -1;

    load_saved_temp_pref(d);
    find_diag_binary(diag_bin);
    sample_cpu_procstat(d);
    sample_disk_io(d, 0);

    /* Fast initial read from /run/club/diag.env if present, then kick async refresh */
    FILE *f = fopen("/run/club/diag.env", "r");
    if (f) {
        char tmp[8192];
        size_t n = fread(tmp, 1, sizeof(tmp) - 1, f);
        tmp[n] = '\0';
        fclose(f);
        if (n > 0) parse_env_text(d, tmp, 0);
    }
    start_diag_child();
}

void diag_feed_poll(diag_data_t *d, uint64_t now_ms) {
    /* Smooth 1Hz /proc/stat + /proc/diskstats + 1m rolling ring update */
    if (now_ms - g_last_1hz_ms >= 950) {
        g_last_1hz_ms = now_ms;
        sample_cpu_procstat(d);
        sample_disk_io(d, now_ms);
        push_history(d);
        if (d->valid) {
            d->led_cpu = (d->cpu_pct >= 92 || d->cpu_throttle > 0) ? LED_FAIL : (d->cpu_pct >= 75 ? LED_WARN : LED_OK);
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
                if (g_buf_len > 0) parse_env_text(d, g_buf, now_ms);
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

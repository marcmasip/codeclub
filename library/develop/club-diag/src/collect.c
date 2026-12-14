#include "diag.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/klog.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/timex.h>
#include <sys/utsname.h>
#include <unistd.h>

/* ── Low-level helpers ─────────────────────────────────────────────────────── */

static int read_file_str(const char *path, char *buf, size_t sz) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, sz - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' '))
        buf[--n] = '\0';
    return 0;
}

static int read_file_ll(const char *path, long long *out) {
    char buf[64];
    if (read_file_str(path, buf, sizeof(buf)) < 0) return -1;
    char *end = NULL;
    errno = 0;
    long long v = strtoll(buf, &end, 10);
    if (errno != 0 || end == buf) return -1;
    *out = v;
    return 0;
}

static void trim_ws(char *s) {
    char *p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
}

static void strip_quotes(char *s) {
    size_t len = strlen(s);
    if (len >= 2 && ((s[0] == '"' && s[len - 1] == '"') ||
                     (s[0] == '\'' && s[len - 1] == '\''))) {
        memmove(s, s + 1, len - 2);
        s[len - 2] = '\0';
    }
}

static int parse_cpulist_count(const char *s) {
    int total = 0;
    const char *p = s;
    while (*p) {
        while (*p == ',' || isspace((unsigned char)*p)) p++;
        if (!*p) break;
        char *end = NULL;
        long a = strtol(p, &end, 10);
        if (end == p) break;
        p = end;
        if (*p == '-') {
            p++;
            long b = strtol(p, &end, 10);
            if (end == p) break;
            if (b >= a) total += (int)(b - a + 1);
            p = end;
        } else {
            total += 1;
        }
    }
    return total;
}

static int match_pipe_list(const char *val, const char *pattern) {
    if (!pattern || !pattern[0]) return 1;
    if (!val || !val[0]) return 0;
    char copy[128];
    snprintf(copy, sizeof(copy), "%s", pattern);
    char *save = NULL;
    for (char *tok = strtok_r(copy, "|", &save); tok; tok = strtok_r(NULL, "|", &save)) {
        trim_ws(tok);
        if (strcmp(val, tok) == 0) return 1;
    }
    return 0;
}

static int match_substr_list(const char *val, const char *pattern) {
    if (!pattern || !pattern[0] || strcmp(pattern, "none") == 0) return 0;
    if (!val || !val[0]) return 0;
    char copy[128];
    snprintf(copy, sizeof(copy), "%s", pattern);
    char *save = NULL;
    for (char *tok = strtok_r(copy, "|", &save); tok; tok = strtok_r(NULL, "|", &save)) {
        trim_ws(tok);
        if (tok[0] && strstr(val, tok) != NULL) return 1;
    }
    return 0;
}

static void add_issue(diag_snap_t *s, diag_sev_t *area_sev, const char *area,
                      diag_sev_t sev, const char *msg) {
    if (sev > *area_sev) *area_sev = sev;
    if (sev > s->overall) s->overall = sev;
    if (s->issue_count < DIAG_MAX_ISSUES) {
        diag_issue_t *it = &s->issues[s->issue_count++];
        it->sev = sev;
        snprintf(it->area, sizeof(it->area), "%s", area);
        snprintf(it->msg, sizeof(it->msg), "%s", msg);
    }
}

/* ── Config loading ────────────────────────────────────────────────────────── */

void diag_conf_defaults(diag_conf_t *c) {
    memset(c, 0, sizeof(*c));
    c->expect_fans_min = -1;
    c->expect_battery  = -1;
    c->expect_taint_max = -1;
    c->expect_cgroup2  = -1;
    c->expect_ntp_sync = -1;
    c->expect_year_min = 2025;

    c->temp_warn_c   = 80;
    c->temp_crit_c   = 92;
    c->mem_warn_pct  = 15;
    c->mem_crit_pct  = 5;
    c->disk_warn_pct = 15;
    c->disk_crit_pct = 5;
    c->psi_warn      = 20.0;
    c->psi_crit      = 50.0;
    c->bat_warn_pct  = 20;
    c->bat_crit_pct  = 10;
    c->min_ram_mb    = 0;
    c->min_root_mb   = 50;
    snprintf(c->disk_paths, sizeof(c->disk_paths), "/");
    snprintf(c->temp_ignore, sizeof(c->temp_ignore), "AUXTIN");
    snprintf(c->temp_sensor, sizeof(c->temp_sensor), "auto");

    /* Pull existing PR-200 host.conf env vars if exported */
    const char *ev;
    if ((ev = getenv("CLUB_MIN_RAM_MB")) && ev[0])    c->min_ram_mb = atol(ev);
    if ((ev = getenv("CLUB_MIN_ROOT_MB")) && ev[0])   c->min_root_mb = atol(ev);
    if ((ev = getenv("CLUB_TIME_MIN_YEAR")) && ev[0]) c->expect_year_min = atoi(ev);
    if ((ev = getenv("CLUB_NET_IFACE")) && ev[0])     snprintf(c->net_iface, sizeof(c->net_iface), "%s", ev);
    if ((ev = getenv("CLUB_TEMP_SENSOR")) && ev[0])   snprintf(c->temp_sensor, sizeof(c->temp_sensor), "%s", ev);
    if ((ev = getenv("CLUB_DATA_MOUNTS")) && ev[0]) {
        snprintf(c->disk_paths, sizeof(c->disk_paths), "/ %s", ev);
    }
}

int diag_conf_load(diag_conf_t *c, const char *path) {
    if (!path || !path[0]) return -1;
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;

    char line[384];
    while (fgets(line, sizeof(line), fp)) {
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        trim_ws(line);
        if (!line[0]) continue;

        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = line;
        char *v = eq + 1;
        trim_ws(k);
        trim_ws(v);
        strip_quotes(v);

        if (strcmp(k, "EXPECT_CLOCKSOURCE") == 0)       snprintf(c->expect_clocksource, sizeof(c->expect_clocksource), "%s", v);
        else if (strcmp(k, "EXPECT_CPU_DRIVER") == 0)   snprintf(c->expect_cpu_driver, sizeof(c->expect_cpu_driver), "%s", v);
        else if (strcmp(k, "EXPECT_CPU_GOVERNOR") == 0) snprintf(c->expect_cpu_governor, sizeof(c->expect_cpu_governor), "%s", v);
        else if (strcmp(k, "EXPECT_GPU_DRIVER") == 0)   snprintf(c->expect_gpu_driver, sizeof(c->expect_gpu_driver), "%s", v);
        else if (strcmp(k, "EXPECT_FANS_MIN") == 0)     c->expect_fans_min = atoi(v);
        else if (strcmp(k, "EXPECT_BATTERY") == 0)      c->expect_battery = atoi(v);
        else if (strcmp(k, "EXPECT_TAINT_MAX") == 0)    c->expect_taint_max = atoi(v);
        else if (strcmp(k, "EXPECT_CGROUP2") == 0)      c->expect_cgroup2 = atoi(v);
        else if (strcmp(k, "EXPECT_NTP_SYNC") == 0)     c->expect_ntp_sync = atoi(v);
        else if (strcmp(k, "EXPECT_YEAR_MIN") == 0)     c->expect_year_min = atoi(v);
        else if (strcmp(k, "TEMP_WARN") == 0)           c->temp_warn_c = atoi(v);
        else if (strcmp(k, "TEMP_CRIT") == 0)           c->temp_crit_c = atoi(v);
        else if (strcmp(k, "MEM_AVAIL_WARN_PCT") == 0)  c->mem_warn_pct = atoi(v);
        else if (strcmp(k, "MEM_AVAIL_CRIT_PCT") == 0)  c->mem_crit_pct = atoi(v);
        else if (strcmp(k, "DISK_FREE_WARN_PCT") == 0)  c->disk_warn_pct = atoi(v);
        else if (strcmp(k, "DISK_FREE_CRIT_PCT") == 0)  c->disk_crit_pct = atoi(v);
        else if (strcmp(k, "PSI_WARN") == 0)            c->psi_warn = atof(v);
        else if (strcmp(k, "PSI_CRIT") == 0)            c->psi_crit = atof(v);
        else if (strcmp(k, "BAT_WARN_PCT") == 0)        c->bat_warn_pct = atoi(v);
        else if (strcmp(k, "BAT_CRIT_PCT") == 0)        c->bat_crit_pct = atoi(v);
        else if (strcmp(k, "MIN_RAM_MB") == 0)          c->min_ram_mb = atol(v);
        else if (strcmp(k, "MIN_ROOT_MB") == 0)         c->min_root_mb = atol(v);
        else if (strcmp(k, "DISK_PATHS") == 0)          snprintf(c->disk_paths, sizeof(c->disk_paths), "%s", v);
        else if (strcmp(k, "NET_IFACE") == 0)           snprintf(c->net_iface, sizeof(c->net_iface), "%s", v);
        else if (strcmp(k, "TEMP_IGNORE") == 0)         snprintf(c->temp_ignore, sizeof(c->temp_ignore), "%s", v);
        else if (strcmp(k, "TEMP_SENSOR") == 0 || strcmp(k, "TEMP_PRIMARY") == 0)
            snprintf(c->temp_sensor, sizeof(c->temp_sensor), "%s", v);
    }
    fclose(fp);
    return 0;
}

/* ── CPU / RAPL / Proc delta sampling ──────────────────────────────────────── */

typedef struct {
    uint64_t total;
    uint64_t idle;
    uint64_t iowait;
} cpu_ticks_t;

static int read_cpu_ticks(cpu_ticks_t *t) {
    FILE *fp = fopen("/proc/stat", "r");
    if (!fp) return -1;
    char line[256];
    int ok = -1;
    if (fgets(line, sizeof(line), fp) && strncmp(line, "cpu ", 4) == 0) {
        unsigned long long u=0, ni=0, sy=0, id=0, io=0, irq=0, sirq=0, st=0;
        int n = sscanf(line + 4, "%llu %llu %llu %llu %llu %llu %llu %llu",
                       &u, &ni, &sy, &id, &io, &irq, &sirq, &st);
        if (n >= 4) {
            t->idle   = id + io;
            t->iowait = io;
            t->total  = u + ni + sy + id + io + irq + sirq + st;
            ok = 0;
        }
    }
    fclose(fp);
    return ok;
}

static int read_rapl_uj(uint64_t *out) {
    long long v = 0;
    if (read_file_ll("/sys/class/powercap/intel-rapl:0/energy_uj", &v) == 0 && v >= 0) {
        *out = (uint64_t)v;
        return 0;
    }
    return -1;
}

typedef struct {
    int      pid;
    uint64_t ticks;
    uint64_t rss_kb;
    char     state;
    char     comm[32];
} pid_sample_t;

static int read_proc_stat(int pid, pid_sample_t *out, long page_kb) {
    char path[64], buf[512];
    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    if (read_file_str(path, buf, sizeof(buf)) < 0) return -1;

    char *lp = strchr(buf, '(');
    char *rp = strrchr(buf, ')');
    if (!lp || !rp || rp <= lp) return -1;

    size_t clen = (size_t)(rp - lp - 1);
    if (clen >= sizeof(out->comm)) clen = sizeof(out->comm) - 1;
    memcpy(out->comm, lp + 1, clen);
    out->comm[clen] = '\0';

    char *p = rp + 2;
    if (!*p) return -1;
    out->pid = pid;
    out->state = *p;

    /* Fields after state (field 3):
       4:ppid 5:pgrp 6:session 7:tty 8:tpgid 9:flags 10:minflt 11:cminflt
       12:majflt 13:cmajflt 14:utime 15:stime 16:cutime 17:cstime 18:prio
       19:nice 20:threads 21:itreal 22:starttime 23:vsize 24:rss */
    unsigned long long utime = 0, stime = 0;
    long long rss = 0;
    char *tok = p + 1;
    int field = 4;
    while (*tok && field <= 24) {
        while (*tok == ' ') tok++;
        if (!*tok) break;
        char *end = tok;
        while (*end && *end != ' ') end++;
        if (field == 14) utime = strtoull(tok, NULL, 10);
        else if (field == 15) stime = strtoull(tok, NULL, 10);
        else if (field == 24) rss = strtoll(tok, NULL, 10);
        tok = end;
        field++;
    }
    out->ticks = utime + stime;
    out->rss_kb = (rss > 0) ? (uint64_t)rss * (uint64_t)page_kb : 0;
    return 0;
}

static size_t scan_all_procs(pid_sample_t **arr_out) {
    DIR *d = opendir("/proc");
    if (!d) { *arr_out = NULL; return 0; }
    long page_kb = sysconf(_SC_PAGESIZE) / 1024;
    if (page_kb <= 0) page_kb = 4;

    size_t cap = 256, n = 0;
    pid_sample_t *arr = malloc(cap * sizeof(*arr));
    if (!arr) { closedir(d); *arr_out = NULL; return 0; }

    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!isdigit((unsigned char)de->d_name[0])) continue;
        int pid = atoi(de->d_name);
        if (pid <= 0) continue;
        if (n == cap) {
            cap *= 2;
            pid_sample_t *na = realloc(arr, cap * sizeof(*na));
            if (!na) break;
            arr = na;
        }
        if (read_proc_stat(pid, &arr[n], page_kb) == 0) n++;
    }
    closedir(d);
    *arr_out = arr;
    return n;
}

static int cmp_proc_cpu_desc(const void *a, const void *b) {
    const proc_entry_t *pa = a, *pb = b;
    if (pb->cpu_pct > pa->cpu_pct) return 1;
    if (pb->cpu_pct < pa->cpu_pct) return -1;
    return (pb->rss_kb > pa->rss_kb) - (pb->rss_kb < pa->rss_kb);
}

static int cmp_proc_mem_desc(const void *a, const void *b) {
    const proc_entry_t *pa = a, *pb = b;
    if (pb->rss_kb > pa->rss_kb) return 1;
    if (pb->rss_kb < pa->rss_kb) return -1;
    return (pb->cpu_pct > pa->cpu_pct) - (pb->cpu_pct < pa->cpu_pct);
}

/* ── Individual subsystem collectors ───────────────────────────────────────── */

static void collect_meta_and_kernel(diag_snap_t *s) {
    s->now_epoch = time(NULL);
    struct tm tm_now;
    if (localtime_r(&s->now_epoch, &tm_now)) {
        strftime(s->now_iso, sizeof(s->now_iso), "%Y-%m-%dT%H:%M:%S", &tm_now);
        s->year = tm_now.tm_year + 1900;
    }

    struct utsname u;
    if (uname(&u) == 0) {
        snprintf(s->hostname, sizeof(s->hostname), "%.63s", u.nodename);
        snprintf(s->kernel, sizeof(s->kernel), "%.63s", u.release);
        snprintf(s->arch, sizeof(s->arch), "%.31s", u.machine);
    }
    const char *env_host = getenv("CLUB_HOSTNAME");
    if (env_host && env_host[0] && (!s->hostname[0] || strcmp(s->hostname, "(none)") == 0))
        snprintf(s->hostname, sizeof(s->hostname), "%s", env_host);
    const char *env_role = getenv("CLUB_ROLE");
    snprintf(s->role, sizeof(s->role), "%s", (env_role && env_role[0]) ? env_role : "host");

    char buf[128];
    if (read_file_str("/proc/uptime", buf, sizeof(buf)) == 0)
        sscanf(buf, "%lf", &s->uptime_sec);
    if (read_file_str("/proc/loadavg", buf, sizeof(buf)) == 0)
        sscanf(buf, "%lf %lf %lf", &s->load1, &s->load5, &s->load15);

    long long t = 0;
    if (read_file_ll("/proc/sys/kernel/tainted", &t) == 0)
        s->tainted = (int)t;

    /* Check cgroup2 mount & read-only mounts */
    FILE *mp = fopen("/proc/mounts", "r");
    if (mp) {
        char mline[512];
        while (fgets(mline, sizeof(mline), mp)) {
            char dev[128], mnt[128], fst[64], opts[256];
            if (sscanf(mline, "%127s %127s %63s %255s", dev, mnt, fst, opts) == 4) {
                if (strcmp(mnt, "/sys/fs/cgroup") == 0 && strcmp(fst, "cgroup2") == 0)
                    s->cgroup2 = 1;
            }
        }
        fclose(mp);
    }

    /* Kernel ring buffer scan for critical patterns */
    int ksz = klogctl(10, NULL, 0); /* SYSLOG_ACTION_SIZE_BUFFER */
    if (ksz > 0) {
        if (ksz > 512 * 1024) ksz = 512 * 1024;
        char *kbuf = malloc((size_t)ksz + 1);
        if (kbuf) {
            int n = klogctl(3, kbuf, ksz); /* SYSLOG_ACTION_READ_ALL */
            if (n > 0) {
                s->dmesg_checked = 1;
                kbuf[n] = '\0';
                static const char *const needles[] = {
                    "firmware: failed",
                    "Direct firmware load",
                    "I/O error",
                    "EXT4-fs error",
                    "BTRFS error",
                    "Machine Check",
                    "Hardware Error",
                    "Out of memory",
                    "oom-killer",
                    "Call Trace",
                    "kernel panic",
                    "Oops:",
                    "temperature above threshold",
                    NULL
                };
                char *save = NULL;
                for (char *ln = strtok_r(kbuf, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
                    int hit = 0;
                    for (int i = 0; needles[i]; i++) {
                        if (strstr(ln, needles[i])) { hit = 1; break; }
                    }
                    if (hit) {
                        s->dmesg_err_count++;
                        /* Keep last DIAG_MAX_DMESG matching lines */
                        char *clean = ln;
                        if (clean[0] == '<') {
                            char *gt = strchr(clean, '>');
                            if (gt) clean = gt + 1;
                        }
                        if (s->dmesg_sample_count < DIAG_MAX_DMESG) {
                            snprintf(s->dmesg_samples[s->dmesg_sample_count++], 128, "%s", clean);
                        } else {
                            for (int j = 1; j < DIAG_MAX_DMESG; j++)
                                memcpy(s->dmesg_samples[j - 1], s->dmesg_samples[j], 128);
                            snprintf(s->dmesg_samples[DIAG_MAX_DMESG - 1], 128, "%s", clean);
                        }
                    }
                }
            }
            free(kbuf);
        }
    }
}

static void collect_cpu(diag_snap_t *s) {
    char buf[128];
    if (read_file_str("/sys/devices/system/cpu/present", buf, sizeof(buf)) == 0)
        s->cpus_present = parse_cpulist_count(buf);
    if (read_file_str("/sys/devices/system/cpu/online", buf, sizeof(buf)) == 0)
        s->cpus_online = parse_cpulist_count(buf);
    if (s->cpus_online <= 0) {
        long n = sysconf(_SC_NPROCESSORS_ONLN);
        s->cpus_online = (n > 0) ? (int)n : 1;
    }
    if (s->cpus_present <= 0) s->cpus_present = s->cpus_online;

    read_file_str("/sys/devices/system/cpu/cpu0/cpufreq/scaling_driver",
                  s->cpu_driver, sizeof(s->cpu_driver));
    read_file_str("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor",
                  s->cpu_governor, sizeof(s->cpu_governor));

    int fmin = INT_MAX, fmax = 0, fcnt = 0;
    long long fsum = 0;
    uint64_t thr = 0;
    int max_cpu = (s->cpus_present < 256) ? s->cpus_present : 256;
    for (int i = 0; i < max_cpu; i++) {
        char path[128];
        long long khz = 0;
        snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", i);
        if (read_file_ll(path, &khz) == 0 && khz > 0) {
            int mhz = (int)(khz / 1000);
            if (mhz < fmin) fmin = mhz;
            if (mhz > fmax) fmax = mhz;
            fsum += mhz;
            fcnt++;
        }
        long long tc = 0;
        snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/thermal_throttle/core_throttle_count", i);
        if (read_file_ll(path, &tc) == 0 && tc > 0) thr += (uint64_t)tc;
    }
    if (fcnt > 0) {
        s->cpu_freq_min_mhz = fmin;
        s->cpu_freq_max_mhz = fmax;
        s->cpu_freq_avg_mhz = (int)(fsum / fcnt);
    }
    s->cpu_throttle_count = thr;
}

static void collect_mem_and_psi(diag_snap_t *s) {
    FILE *fp = fopen("/proc/meminfo", "r");
    if (fp) {
        long long mem_tot = 0, mem_av = -1, mem_free = 0, sw_tot = 0, sw_free = 0;
        char line[128];
        while (fgets(line, sizeof(line), fp)) {
            long long v = 0;
            if (sscanf(line, "MemTotal: %lld", &v) == 1) mem_tot = v;
            else if (sscanf(line, "MemAvailable: %lld", &v) == 1) mem_av = v;
            else if (sscanf(line, "MemFree: %lld", &v) == 1) mem_free = v;
            else if (sscanf(line, "SwapTotal: %lld", &v) == 1) sw_tot = v;
            else if (sscanf(line, "SwapFree: %lld", &v) == 1) sw_free = v;
        }
        fclose(fp);
        if (mem_av < 0) mem_av = mem_free;
        s->mem_total_mb  = (long)(mem_tot / 1024);
        s->mem_avail_mb  = (long)(mem_av / 1024);
        s->mem_avail_pct = (mem_tot > 0) ? (int)((mem_av * 100) / mem_tot) : 0;
        s->swap_total_mb = (long)(sw_tot / 1024);
        s->swap_used_mb  = (sw_tot >= sw_free) ? (long)((sw_tot - sw_free) / 1024) : 0;
    }

    fp = fopen("/proc/vmstat", "r");
    if (fp) {
        char line[128];
        while (fgets(line, sizeof(line), fp)) {
            unsigned long long v = 0;
            if (sscanf(line, "oom_kill %llu", &v) == 1) {
                s->oom_kills = v;
                break;
            }
        }
        fclose(fp);
    }

    /* PSI */
    struct { const char *path; double *some10; double *some60; double *full10; } psi_map[3] = {
        { "/proc/pressure/cpu",    &s->psi_cpu_avg10, &s->psi_cpu_avg60, NULL },
        { "/proc/pressure/memory", &s->psi_mem_avg10, NULL, &s->psi_mem_full10 },
        { "/proc/pressure/io",     &s->psi_io_avg10,  NULL, &s->psi_io_full10  },
    };
    for (int i = 0; i < 3; i++) {
        fp = fopen(psi_map[i].path, "r");
        if (!fp) continue;
        s->psi_avail = 1;
        char line[192];
        while (fgets(line, sizeof(line), fp)) {
            double a10 = 0.0, a60 = 0.0;
            if (strncmp(line, "some ", 5) == 0) {
                if (sscanf(line, "some avg10=%lf avg60=%lf", &a10, &a60) >= 1) {
                    if (psi_map[i].some10) *psi_map[i].some10 = a10;
                    if (psi_map[i].some60) *psi_map[i].some60 = a60;
                }
            } else if (strncmp(line, "full ", 5) == 0) {
                if (sscanf(line, "full avg10=%lf", &a10) == 1) {
                    if (psi_map[i].full10) *psi_map[i].full10 = a10;
                }
            }
        }
        fclose(fp);
    }
}

static void collect_power(diag_snap_t *s) {
    s->ac_present = -1;
    s->power_total_w = -1.0;

    DIR *d = opendir("/sys/class/power_supply");
    if (!d) return;

    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char p[512], type[32];
        snprintf(p, sizeof(p), "/sys/class/power_supply/%.128s/type", de->d_name);
        if (read_file_str(p, type, sizeof(type)) < 0) continue;

        if (strcmp(type, "Mains") == 0) {
            long long on = 0;
            snprintf(p, sizeof(p), "/sys/class/power_supply/%.128s/online", de->d_name);
            if (read_file_ll(p, &on) == 0)
                s->ac_present = (on > 0) ? 1 : 0;
        } else if (strcmp(type, "Battery") == 0 && s->bat_count < DIAG_MAX_BATS) {
            bat_info_t *b = &s->bats[s->bat_count++];
            memset(b, 0, sizeof(*b));
            b->capacity_pct = -1;
            b->health_pct = -1;
            b->power_w = -1.0;
            snprintf(b->name, sizeof(b->name), "%.31s", de->d_name);

            snprintf(p, sizeof(p), "/sys/class/power_supply/%.128s/status", de->d_name);
            read_file_str(p, b->status, sizeof(b->status));

            long long v = 0;
            snprintf(p, sizeof(p), "/sys/class/power_supply/%.128s/capacity", de->d_name);
            if (read_file_ll(p, &v) == 0) b->capacity_pct = (int)v;

            snprintf(p, sizeof(p), "/sys/class/power_supply/%.128s/power_now", de->d_name);
            if (read_file_ll(p, &v) == 0 && v >= 0) {
                b->power_w = (double)v / 1000000.0;
            } else {
                long long cur = 0, volt = 0;
                snprintf(p, sizeof(p), "/sys/class/power_supply/%.128s/current_now", de->d_name);
                int has_c = (read_file_ll(p, &cur) == 0);
                snprintf(p, sizeof(p), "/sys/class/power_supply/%.128s/voltage_now", de->d_name);
                int has_v = (read_file_ll(p, &volt) == 0);
                if (has_c && has_v) {
                    if (cur < 0) cur = -cur;
                    b->power_w = ((double)cur * (double)volt) / 1e12;
                }
            }

            long long ef = 0, ed = 0;
            snprintf(p, sizeof(p), "/sys/class/power_supply/%.128s/energy_full", de->d_name);
            int ok1 = (read_file_ll(p, &ef) == 0);
            snprintf(p, sizeof(p), "/sys/class/power_supply/%.128s/energy_full_design", de->d_name);
            int ok2 = (read_file_ll(p, &ed) == 0);
            if (!(ok1 && ok2 && ed > 0)) {
                snprintf(p, sizeof(p), "/sys/class/power_supply/%.128s/charge_full", de->d_name);
                ok1 = (read_file_ll(p, &ef) == 0);
                snprintf(p, sizeof(p), "/sys/class/power_supply/%.128s/charge_full_design", de->d_name);
                ok2 = (read_file_ll(p, &ed) == 0);
            }
            if (ok1 && ok2 && ed > 0)
                b->health_pct = (int)((ef * 100) / ed);

            if (b->power_w >= 0.0) {
                if (s->power_total_w < 0.0) s->power_total_w = 0.0;
                s->power_total_w += b->power_w;
            }
        }
    }
    closedir(d);

    if (s->power_total_w < 0.0 && s->rapl_power_w >= 0.0)
        s->power_total_w = s->rapl_power_w;
}

static void classify_temp_sensor(const char *chip, const char *lbl,
                                 temp_kind_t *out_kind, int *out_prio) {
    *out_kind = TEMP_KIND_OTHER;
    *out_prio = 10;

    /* CPU / SoC sensors */
    if (strcmp(chip, "coretemp") == 0) {
        *out_kind = TEMP_KIND_CPU;
        if (strstr(lbl, "Package") || strstr(lbl, "Pkg")) *out_prio = 100;
        else if (strstr(lbl, "Core")) *out_prio = 86;
        else *out_prio = 82;
        return;
    }
    if (strcmp(chip, "k10temp") == 0 || strcmp(chip, "zenpower") == 0 ||
        strcmp(chip, "fam15h_power") == 0) {
        *out_kind = TEMP_KIND_CPU;
        if (strcasecmp(lbl, "Tdie") == 0) *out_prio = 100;
        else if (strcasecmp(lbl, "Tctl") == 0) *out_prio = 98;
        else if (strncasecmp(lbl, "Tccd", 4) == 0) *out_prio = 90;
        else *out_prio = 85;
        return;
    }
    if (strcmp(chip, "applesmc") == 0) {
        if (lbl[0] == 'T' && lbl[1] == 'C') {
            *out_kind = TEMP_KIND_CPU;
            if (strcmp(lbl, "TC0P") == 0 || strcmp(lbl, "TC0D") == 0 || strcmp(lbl, "TC0E") == 0)
                *out_prio = 98;
            else
                *out_prio = 88;
            return;
        }
        if (lbl[0] == 'T' && lbl[1] == 'G') {
            *out_kind = TEMP_KIND_GPU;
            *out_prio = 55;
            return;
        }
        *out_kind = TEMP_KIND_BOARD;
        *out_prio = 30;
        return;
    }
    if (strstr(chip, "cpu_thermal") || strstr(chip, "cpu-thermal") ||
        strstr(chip, "soc_thermal") || strstr(chip, "bcm2835_thermal") ||
        strcmp(chip, "x86_pkg_temp") == 0) {
        *out_kind = TEMP_KIND_CPU;
        *out_prio = (strcmp(chip, "x86_pkg_temp") == 0) ? 94 : 96;
        return;
    }
    if (strcmp(chip, "acpitz") == 0 || strncmp(chip, "INT3400", 7) == 0 ||
        strcmp(chip, "TCPU") == 0) {
        *out_kind = TEMP_KIND_CPU;
        *out_prio = 65;
        return;
    }

    /* GPU sensors */
    if (strcmp(chip, "amdgpu") == 0 || strcmp(chip, "radeon") == 0 ||
        strcmp(chip, "nouveau") == 0 || strcmp(chip, "i915") == 0 ||
        strcmp(chip, "xe") == 0 || strncmp(chip, "nvidia", 6) == 0) {
        *out_kind = TEMP_KIND_GPU;
        if (strcasecmp(lbl, "edge") == 0) *out_prio = 56;
        else if (strcasecmp(lbl, "junction") == 0) *out_prio = 54;
        else *out_prio = 50;
        return;
    }

    /* Storage / NVMe sensors */
    if (strcmp(chip, "nvme") == 0 || strcmp(chip, "drivetemp") == 0 ||
        strncmp(chip, "nvme", 4) == 0) {
        *out_kind = TEMP_KIND_DISK;
        *out_prio = 20;
        return;
    }

    /* SuperIO / Motherboard / Laptop EC chips */
    if (strcasestr(lbl, "CPUTIN") || strcasestr(lbl, "CPU") ||
        strcasestr(lbl, "TSI0") || strcasestr(lbl, "PECI")) {
        *out_kind = TEMP_KIND_CPU;
        *out_prio = 78;
        return;
    }
    if (strcasestr(lbl, "GPU")) {
        *out_kind = TEMP_KIND_GPU;
        *out_prio = 50;
        return;
    }
    if (strncmp(chip, "nct", 3) == 0 || strncmp(chip, "it87", 4) == 0 ||
        strncmp(chip, "f718", 4) == 0 || strncmp(chip, "w83", 3) == 0 ||
        strncmp(chip, "asus", 4) == 0 || strncmp(chip, "thinkpad", 8) == 0 ||
        strncmp(chip, "dell", 4) == 0 || strncmp(chip, "pch", 3) == 0 ||
        strncmp(chip, "spd", 3) == 0 || strncmp(chip, "iwlwifi", 7) == 0 ||
        strcasestr(lbl, "SYSTIN") || strcasestr(lbl, "SMBUS")) {
        *out_kind = TEMP_KIND_BOARD;
        *out_prio = 35;
        return;
    }
}

static void record_temp_sensor(diag_snap_t *s, const char *full_lbl, const char *chip,
                               const char *sub_lbl, double temp_c, double crit_c) {
    if (s->temp_count >= DIAG_MAX_TEMPS) return;
    /* Avoid duplicate labels */
    for (int i = 0; i < s->temp_count; i++) {
        if (strcmp(s->temps[i].label, full_lbl) == 0) return;
    }
    temp_sensor_t *ts = &s->temps[s->temp_count++];
    snprintf(ts->label, sizeof(ts->label), "%s", full_lbl);
    ts->temp_c = temp_c;
    ts->crit_c = crit_c;
    classify_temp_sensor(chip, sub_lbl, &ts->kind, &ts->priority);
}

static int cmp_temp_prio_desc(const void *a, const void *b) {
    const temp_sensor_t *ta = a, *tb = b;
    if (tb->priority != ta->priority) return tb->priority - ta->priority;
    if (tb->temp_c > ta->temp_c) return 1;
    if (tb->temp_c < ta->temp_c) return -1;
    return strcmp(ta->label, tb->label);
}

static void collect_thermal_and_fans(diag_snap_t *s, const diag_conf_t *c) {
    s->temp_primary_c = -999.0;
    s->temp_cpu_c     = -999.0;
    s->temp_gpu_c     = -999.0;
    s->temp_disk_c    = -999.0;
    s->temp_max_c     = -999.0;
    s->fan_min_rpm    = INT_MAX;
    s->fan_max_rpm    = -1;

    int found_cpu_hwmon = 0;

    DIR *d = opendir("/sys/class/hwmon");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (strncmp(de->d_name, "hwmon", 5) != 0) continue;
            char base[256], name[32] = "";
            snprintf(base, sizeof(base), "/sys/class/hwmon/%.64s", de->d_name);
            char p[320];
            snprintf(p, sizeof(p), "%s/name", base);
            if (read_file_str(p, name, sizeof(name)) < 0)
                snprintf(name, sizeof(name), "%.31s", de->d_name);

            /* Temperatures */
            for (int i = 1; i <= 16 && s->temp_count < DIAG_MAX_TEMPS; i++) {
                long long mc = 0;
                snprintf(p, sizeof(p), "%s/temp%d_input", base, i);
                if (read_file_ll(p, &mc) < 0) continue;
                if (mc < -30000 || mc > 160000) continue;

                char lbl[32] = "", full_lbl[48] = "";
                snprintf(p, sizeof(p), "%s/temp%d_label", base, i);
                if (read_file_str(p, lbl, sizeof(lbl)) == 0 && lbl[0])
                    snprintf(full_lbl, sizeof(full_lbl), "%.18s:%.27s", name, lbl);
                else
                    snprintf(full_lbl, sizeof(full_lbl), "%.32s:t%d", name, i);

                /* Filter unpopulated 0.0C PCH/board registers and configured ignores */
                if (mc == 0 && (strstr(lbl, "PCH_") || strstr(lbl, "AUXTIN"))) continue;
                if (match_substr_list(full_lbl, c->temp_ignore)) continue;

                double crit_c = 0.0;
                long long crit = 0;
                snprintf(p, sizeof(p), "%s/temp%d_crit", base, i);
                if (read_file_ll(p, &crit) == 0 && crit > 0 && crit < 200000)
                    crit_c = (double)crit / 1000.0;

                int prev_n = s->temp_count;
                record_temp_sensor(s, full_lbl, name, lbl[0] ? lbl : name,
                                   (double)mc / 1000.0, crit_c);
                if (s->temp_count > prev_n && s->temps[prev_n].kind == TEMP_KIND_CPU)
                    found_cpu_hwmon = 1;
            }

            /* Fans */
            for (int i = 1; i <= 8 && s->fan_count < DIAG_MAX_FANS; i++) {
                long long rpm = 0;
                snprintf(p, sizeof(p), "%s/fan%d_input", base, i);
                if (read_file_ll(p, &rpm) < 0) continue;
                if (rpm < 0 || rpm > 50000) continue;

                fan_sensor_t *fs = &s->fans[s->fan_count++];
                fs->rpm = (int)rpm;
                fs->pwm_pct = -1;

                char lbl[32] = "";
                snprintf(p, sizeof(p), "%s/fan%d_label", base, i);
                if (read_file_str(p, lbl, sizeof(lbl)) == 0 && lbl[0])
                    snprintf(fs->label, sizeof(fs->label), "%.18s:%.27s", name, lbl);
                else
                    snprintf(fs->label, sizeof(fs->label), "%.32s:fan%d", name, i);

                long long pwm = 0;
                snprintf(p, sizeof(p), "%s/pwm%d", base, i);
                if (read_file_ll(p, &pwm) == 0 && pwm >= 0 && pwm <= 255)
                    fs->pwm_pct = (int)((pwm * 100) / 255);

                if (fs->rpm < s->fan_min_rpm) s->fan_min_rpm = fs->rpm;
                if (fs->rpm > s->fan_max_rpm) s->fan_max_rpm = fs->rpm;
            }
        }
        closedir(d);
    }

    /* Also scan /sys/class/thermal/thermal_zone* whenever no CPU hwmon sensor was found
       (fixes bare-metal hosts where hwmon only exposes nvme while x86_pkg_temp/acpitz is in thermal_zone!) */
    if (!found_cpu_hwmon || s->temp_count == 0) {
        d = opendir("/sys/class/thermal");
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL && s->temp_count < DIAG_MAX_TEMPS) {
                if (strncmp(de->d_name, "thermal_zone", 12) != 0) continue;
                char p[320], ztype[32] = "";
                long long mc = 0;
                snprintf(p, sizeof(p), "/sys/class/thermal/%.64s/temp", de->d_name);
                if (read_file_ll(p, &mc) < 0 || mc < -30000 || mc > 160000 || mc == 0) continue;
                snprintf(p, sizeof(p), "/sys/class/thermal/%.64s/type", de->d_name);
                if (read_file_str(p, ztype, sizeof(ztype)) < 0)
                    snprintf(ztype, sizeof(ztype), "%.31s", de->d_name);
                if (match_substr_list(ztype, c->temp_ignore)) continue;

                record_temp_sensor(s, ztype, ztype, ztype, (double)mc / 1000.0, 0.0);
            }
            closedir(d);
        }
    }

    if (s->temp_count > 1)
        qsort(s->temps, (size_t)s->temp_count, sizeof(temp_sensor_t), cmp_temp_prio_desc);

    /* Aggregate category leaders & smart primary temperature selection */
    int best_cpu_idx = -1, best_cpu_prio = -1;
    int best_non_disk_idx = -1;
    int best_override_idx = -1;
    int want_override = (c->temp_sensor[0] && strcasecmp(c->temp_sensor, "auto") != 0);

    for (int i = 0; i < s->temp_count; i++) {
        const temp_sensor_t *ts = &s->temps[i];
        if (ts->temp_c > s->temp_max_c) {
            s->temp_max_c = ts->temp_c;
            snprintf(s->temp_max_src, sizeof(s->temp_max_src), "%s", ts->label);
        }
        if (ts->kind == TEMP_KIND_CPU) {
            if (ts->priority > best_cpu_prio ||
                (ts->priority == best_cpu_prio && ts->temp_c > s->temps[best_cpu_idx].temp_c)) {
                best_cpu_prio = ts->priority;
                best_cpu_idx = i;
            }
            if (ts->temp_c > s->temp_cpu_c) {
                s->temp_cpu_c = ts->temp_c;
                snprintf(s->temp_cpu_src, sizeof(s->temp_cpu_src), "%s", ts->label);
            }
        } else if (ts->kind == TEMP_KIND_GPU) {
            if (ts->temp_c > s->temp_gpu_c) {
                s->temp_gpu_c = ts->temp_c;
                snprintf(s->temp_gpu_src, sizeof(s->temp_gpu_src), "%s", ts->label);
            }
        } else if (ts->kind == TEMP_KIND_DISK) {
            if (ts->temp_c > s->temp_disk_c) {
                s->temp_disk_c = ts->temp_c;
                snprintf(s->temp_disk_src, sizeof(s->temp_disk_src), "%s", ts->label);
            }
        }
        if (ts->kind != TEMP_KIND_DISK) {
            if (best_non_disk_idx < 0 ||
                ts->priority > s->temps[best_non_disk_idx].priority ||
                (ts->priority == s->temps[best_non_disk_idx].priority &&
                 ts->temp_c > s->temps[best_non_disk_idx].temp_c)) {
                best_non_disk_idx = i;
            }
        }
        if (want_override && best_override_idx < 0) {
            if (strcasecmp(ts->label, c->temp_sensor) == 0 ||
                strcasestr(ts->label, c->temp_sensor) != NULL) {
                best_override_idx = i;
            }
        }
    }

    int primary_idx = -1;
    if (best_override_idx >= 0) primary_idx = best_override_idx;
    else if (best_cpu_idx >= 0) primary_idx = best_cpu_idx;
    else if (best_non_disk_idx >= 0) primary_idx = best_non_disk_idx;
    else if (s->temp_count > 0) {
        /* fallback to hottest overall */
        for (int i = 0; i < s->temp_count; i++) {
            if (primary_idx < 0 || s->temps[i].temp_c > s->temps[primary_idx].temp_c)
                primary_idx = i;
        }
    }

    if (primary_idx >= 0) {
        s->temp_primary_c    = s->temps[primary_idx].temp_c;
        s->temp_primary_kind = s->temps[primary_idx].kind;
        snprintf(s->temp_primary_src, sizeof(s->temp_primary_src), "%s", s->temps[primary_idx].label);
    }

    if (s->fan_count == 0) s->fan_min_rpm = -1;
}

static void collect_clock(diag_snap_t *s) {
    read_file_str("/sys/devices/system/clocksource/clocksource0/current_clocksource",
                  s->clocksource, sizeof(s->clocksource));
    struct stat st;
    s->rtc_present = (stat("/sys/class/rtc/rtc0", &st) == 0 || stat("/dev/rtc0", &st) == 0) ? 1 : 0;

    struct timex tx;
    memset(&tx, 0, sizeof(tx));
    int rc = adjtimex(&tx);
    if (rc < 0) {
        s->ntp_synced = -1;
    } else {
        s->ntp_synced = (tx.status & STA_UNSYNC) ? 0 : 1;
        if (tx.status & STA_NANO)
            s->ntp_offset_ms = (double)tx.offset / 1e6;
        else
            s->ntp_offset_ms = (double)tx.offset / 1e3;
    }
}

static void collect_gpu(diag_snap_t *s) {
    /* Count /dev/dri/renderD* */
    DIR *dri = opendir("/dev/dri");
    if (dri) {
        struct dirent *de;
        while ((de = readdir(dri)) != NULL) {
            if (strncmp(de->d_name, "renderD", 7) == 0)
                s->gpu_render_nodes++;
        }
        closedir(dri);
    }

    DIR *d = opendir("/sys/class/drm");
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && s->gpu_count < DIAG_MAX_GPUS) {
        if (strncmp(de->d_name, "card", 4) != 0) continue;
        if (!isdigit((unsigned char)de->d_name[4])) continue;
        if (strchr(de->d_name, '-') != NULL) continue; /* skip connectors */

        gpu_info_t *g = &s->gpus[s->gpu_count++];
        memset(g, 0, sizeof(*g));
        g->busy_pct = -1;
        g->freq_mhz = -1;
        g->vram_used_mb = -1;
        g->vram_total_mb = -1;
        g->temp_c = -999.0;
        g->power_w = -1.0;
        snprintf(g->card, sizeof(g->card), "%.15s", de->d_name);

        char p[320];
        snprintf(p, sizeof(p), "/sys/class/drm/%.32s/device/uevent", de->d_name);
        FILE *fp = fopen(p, "r");
        if (fp) {
            char line[128];
            while (fgets(line, sizeof(line), fp)) {
                if (strncmp(line, "DRIVER=", 7) == 0) {
                    trim_ws(line + 7);
                    snprintf(g->driver, sizeof(g->driver), "%.31s", line + 7);
                    break;
                }
            }
            fclose(fp);
        }

        long long v = 0;
        /* AMD / generic DRM sysfs */
        snprintf(p, sizeof(p), "/sys/class/drm/%.32s/device/gpu_busy_percent", de->d_name);
        if (read_file_ll(p, &v) == 0 && v >= 0 && v <= 100) g->busy_pct = (int)v;

        snprintf(p, sizeof(p), "/sys/class/drm/%.32s/device/mem_info_vram_used", de->d_name);
        if (read_file_ll(p, &v) == 0 && v >= 0) g->vram_used_mb = (long)(v / (1024 * 1024));
        snprintf(p, sizeof(p), "/sys/class/drm/%.32s/device/mem_info_vram_total", de->d_name);
        if (read_file_ll(p, &v) == 0 && v > 0) g->vram_total_mb = (long)(v / (1024 * 1024));

        /* Intel i915 / xe GT frequency */
        snprintf(p, sizeof(p), "/sys/class/drm/%.32s/gt_cur_freq_mhz", de->d_name);
        if (read_file_ll(p, &v) == 0 && v >= 0) {
            g->freq_mhz = (int)v;
        } else {
            snprintf(p, sizeof(p), "/sys/class/drm/%.32s/device/tile0/gt0/freq0/cur_freq", de->d_name);
            if (read_file_ll(p, &v) == 0 && v >= 0) g->freq_mhz = (int)v;
        }

        /* Associated GPU hwmon (temp + power) */
        snprintf(p, sizeof(p), "/sys/class/drm/%.32s/device/hwmon", de->d_name);
        DIR *hd = opendir(p);
        if (hd) {
            struct dirent *hde;
            while ((hde = readdir(hd)) != NULL) {
                if (strncmp(hde->d_name, "hwmon", 5) != 0) continue;
                char hp[384];
                snprintf(hp, sizeof(hp), "%s/%.32s/temp1_input", p, hde->d_name);
                if (read_file_ll(hp, &v) == 0 && v > -40000 && v < 200000)
                    g->temp_c = (double)v / 1000.0;
                snprintf(hp, sizeof(hp), "%s/%.32s/power1_average", p, hde->d_name);
                if (read_file_ll(hp, &v) == 0 && v >= 0)
                    g->power_w = (double)v / 1000000.0;
                else {
                    snprintf(hp, sizeof(hp), "%s/%.32s/power1_input", p, hde->d_name);
                    if (read_file_ll(hp, &v) == 0 && v >= 0)
                        g->power_w = (double)v / 1000000.0;
                }
                break;
            }
            closedir(hd);
        }
    }
    closedir(d);
}

static int is_mount_ro(const char *target) {
    FILE *fp = fopen("/proc/mounts", "r");
    if (!fp) return 0;
    char line[512];
    size_t best_len = 0;
    int best_ro = 0;
    size_t tlen = strlen(target);
    while (fgets(line, sizeof(line), fp)) {
        char dev[128], mnt[128], fst[64], opts[256];
        if (sscanf(line, "%127s %127s %63s %255s", dev, mnt, fst, opts) != 4) continue;
        size_t mlen = strlen(mnt);
        int match = 0;
        if (strcmp(mnt, "/") == 0) match = 1;
        else if (tlen >= mlen && strncmp(target, mnt, mlen) == 0 &&
                 (target[mlen] == '\0' || target[mlen] == '/')) match = 1;
        if (match && mlen >= best_len) {
            best_len = mlen;
            best_ro = 0;
            char *save = NULL;
            for (char *o = strtok_r(opts, ",", &save); o; o = strtok_r(NULL, ",", &save)) {
                if (strcmp(o, "ro") == 0) { best_ro = 1; break; }
            }
        }
    }
    fclose(fp);
    return best_ro;
}

static void collect_disks(diag_snap_t *s, const diag_conf_t *c) {
    char paths[256];
    snprintf(paths, sizeof(paths), "%s", c->disk_paths[0] ? c->disk_paths : "/");
    char *save = NULL;
    for (char *p = strtok_r(paths, " \t,", &save); p && s->disk_count < DIAG_MAX_DISKS;
         p = strtok_r(NULL, " \t,", &save)) {
        /* Deduplicate */
        int dup = 0;
        for (int i = 0; i < s->disk_count; i++) {
            if (strcmp(s->disks[i].path, p) == 0) { dup = 1; break; }
        }
        if (dup) continue;

        struct statvfs vfs;
        if (statvfs(p, &vfs) != 0 || vfs.f_blocks == 0) continue;

        disk_info_t *dk = &s->disks[s->disk_count++];
        snprintf(dk->path, sizeof(dk->path), "%s", p);
        unsigned long long bsz = vfs.f_frsize ? vfs.f_frsize : vfs.f_bsize;
        unsigned long long tot = (unsigned long long)vfs.f_blocks * bsz;
        unsigned long long av  = (unsigned long long)vfs.f_bavail * bsz;
        dk->total_mb = (long)(tot / (1024ULL * 1024ULL));
        dk->free_mb  = (long)(av  / (1024ULL * 1024ULL));
        dk->free_pct = (tot > 0) ? (int)((av * 100ULL) / tot) : 0;
        if (vfs.f_files > 0)
            dk->inodes_free_pct = (int)(((unsigned long long)vfs.f_favail * 100ULL) / (unsigned long long)vfs.f_files);
        else
            dk->inodes_free_pct = -1;
        dk->read_only = is_mount_ro(p);
        if (dk->read_only) {
            s->ro_fs_count++;
            if (!s->ro_fs_sample[0]) snprintf(s->ro_fs_sample, sizeof(s->ro_fs_sample), "%s", p);
        }
    }
}

static void collect_net(diag_snap_t *s, const diag_conf_t *c) {
    DIR *d = opendir("/sys/class/net");
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && s->net_count < DIAG_MAX_NETS) {
        const char *n = de->d_name;
        if (n[0] == '.') continue;
        if (strcmp(n, "lo") == 0) continue;
        /* Skip virtual/tunnel interfaces unless explicitly requested */
        if (c->net_iface[0]) {
            if (strcmp(n, c->net_iface) != 0) continue;
        } else {
            if (strncmp(n, "veth", 4) == 0 || strncmp(n, "docker", 6) == 0 ||
                strncmp(n, "br-", 3) == 0 || strncmp(n, "virbr", 5) == 0 ||
                strcmp(n, "sit0") == 0 || strcmp(n, "tunl0") == 0 ||
                strcmp(n, "ip6tnl0") == 0 || strcmp(n, "gre0") == 0 ||
                strcmp(n, "gretap0") == 0 || strcmp(n, "erspan0") == 0)
                continue;
        }

        net_info_t *ni = &s->nets[s->net_count++];
        memset(ni, 0, sizeof(*ni));
        ni->carrier = -1;
        ni->speed_mbps = -1;
        snprintf(ni->name, sizeof(ni->name), "%.31s", n);

        char p[320];
        snprintf(p, sizeof(p), "/sys/class/net/%.32s/operstate", n);
        if (read_file_str(p, ni->operstate, sizeof(ni->operstate)) < 0)
            snprintf(ni->operstate, sizeof(ni->operstate), "unknown");

        long long v = 0;
        snprintf(p, sizeof(p), "/sys/class/net/%.32s/carrier", n);
        if (read_file_ll(p, &v) == 0) ni->carrier = (int)v;
        snprintf(p, sizeof(p), "/sys/class/net/%.32s/speed", n);
        if (read_file_ll(p, &v) == 0 && v > 0 && v < 1000000) ni->speed_mbps = (int)v;

        snprintf(p, sizeof(p), "/sys/class/net/%.32s/statistics/rx_errors", n);
        if (read_file_ll(p, &v) == 0 && v >= 0) ni->rx_errors = (uint64_t)v;
        snprintf(p, sizeof(p), "/sys/class/net/%.32s/statistics/tx_errors", n);
        if (read_file_ll(p, &v) == 0 && v >= 0) ni->tx_errors = (uint64_t)v;
        snprintf(p, sizeof(p), "/sys/class/net/%.32s/statistics/rx_dropped", n);
        if (read_file_ll(p, &v) == 0 && v >= 0) ni->rx_dropped = (uint64_t)v;
        snprintf(p, sizeof(p), "/sys/class/net/%.32s/statistics/tx_dropped", n);
        if (read_file_ll(p, &v) == 0 && v >= 0) ni->tx_dropped = (uint64_t)v;
    }
    closedir(d);
}

static void collect_cgroups(diag_snap_t *s) {
    DIR *d = opendir("/sys/fs/cgroup/club");
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && s->svc_count < DIAG_MAX_SVCS) {
        if (de->d_name[0] == '.') continue;
        char base[256];
        snprintf(base, sizeof(base), "/sys/fs/cgroup/club/%.64s", de->d_name);
        struct stat st;
        if (stat(base, &st) != 0 || !S_ISDIR(st.st_mode)) continue;

        svc_cgroup_t *sv = &s->svcs[s->svc_count++];
        memset(sv, 0, sizeof(*sv));
        snprintf(sv->name, sizeof(sv->name), "%.47s", de->d_name);

        char p[320];
        long long v = 0;
        snprintf(p, sizeof(p), "%s/memory.current", base);
        if (read_file_ll(p, &v) == 0 && v >= 0) sv->mem_cur_kb = (uint64_t)v / 1024ULL;
        snprintf(p, sizeof(p), "%s/memory.peak", base);
        if (read_file_ll(p, &v) == 0 && v >= 0) sv->mem_peak_kb = (uint64_t)v / 1024ULL;

        snprintf(p, sizeof(p), "%s/cpu.stat", base);
        FILE *fp = fopen(p, "r");
        if (fp) {
            char line[128];
            while (fgets(line, sizeof(line), fp)) {
                unsigned long long us = 0;
                if (sscanf(line, "usage_usec %llu", &us) == 1) { sv->cpu_usec = us; break; }
            }
            fclose(fp);
        }

        snprintf(p, sizeof(p), "%s/memory.events", base);
        fp = fopen(p, "r");
        if (fp) {
            char line[128];
            while (fgets(line, sizeof(line), fp)) {
                unsigned long long ok = 0;
                if (sscanf(line, "oom_kill %llu", &ok) == 1) { sv->oom_kills = ok; break; }
            }
            fclose(fp);
        }

        snprintf(p, sizeof(p), "%s/cgroup.procs", base);
        fp = fopen(p, "r");
        if (fp) {
            char line[64];
            while (fgets(line, sizeof(line), fp)) {
                if (isdigit((unsigned char)line[0])) sv->pids++;
            }
            fclose(fp);
        }

        snprintf(p, sizeof(p), "/run/club/svc/%.64s/state", de->d_name);
        if (read_file_str(p, sv->state, sizeof(sv->state)) < 0)
            snprintf(sv->state, sizeof(sv->state), sv->pids > 0 ? "up" : "idle");
    }
    closedir(d);
}

static void collect_fds(diag_snap_t *s) {
    char buf[128];
    if (read_file_str("/proc/sys/fs/file-nr", buf, sizeof(buf)) == 0) {
        unsigned long long alloc = 0, unused = 0, maxf = 0;
        if (sscanf(buf, "%llu %llu %llu", &alloc, &unused, &maxf) == 3) {
            s->fd_open = (alloc >= unused) ? (alloc - unused) : alloc;
            s->fd_max  = maxf;
        }
    }
}

/* ── Global Block I/O (/proc/diskstats) ────────────────────────────────────── */

typedef struct {
    uint64_t rbytes;
    uint64_t wbytes;
    uint64_t io_ms_max;
    int      disks;
} disk_io_raw_t;

static int is_whole_phys_disk(const char *dev) {
    size_t l = strlen(dev);
    if (l < 3) return 0;
    if (strncmp(dev, "nvme", 4) == 0) {
        /* nvme0n1 is whole disk; nvme0n1p1 is partition */
        return (strchr(dev + 4, 'n') != NULL && strchr(dev + 4, 'p') == NULL);
    }
    if (strncmp(dev, "mmcblk", 6) == 0) {
        return (strchr(dev + 6, 'p') == NULL && strstr(dev, "boot") == NULL && strstr(dev, "rpmb") == NULL);
    }
    if ((strncmp(dev, "sd", 2) == 0 || strncmp(dev, "vd", 2) == 0 ||
         strncmp(dev, "hd", 2) == 0 || strncmp(dev, "xvd", 3) == 0) &&
        !isdigit((unsigned char)dev[l - 1])) {
        return 1;
    }
    return 0;
}

static int read_disk_io_raw(disk_io_raw_t *out) {
    memset(out, 0, sizeof(*out));
    FILE *fp = fopen("/proc/diskstats", "r");
    if (!fp) return -1;
    char line[384];
    while (fgets(line, sizeof(line), fp)) {
        unsigned int maj = 0, min = 0;
        char dev[64] = "";
        unsigned long long r_ios = 0, r_mer = 0, r_sec = 0, r_ms = 0;
        unsigned long long w_ios = 0, w_mer = 0, w_sec = 0, w_ms = 0;
        unsigned long long in_flt = 0, io_ms = 0;
        int n = sscanf(line, " %u %u %63s %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
                       &maj, &min, dev, &r_ios, &r_mer, &r_sec, &r_ms,
                       &w_ios, &w_mer, &w_sec, &w_ms, &in_flt, &io_ms);
        if (n < 13) continue;
        if (!is_whole_phys_disk(dev)) continue;
        out->rbytes += r_sec * 512ULL;
        out->wbytes += w_sec * 512ULL;
        if (io_ms > out->io_ms_max) out->io_ms_max = io_ms;
        out->disks++;
    }
    fclose(fp);
    return (out->disks > 0) ? 0 : -1;
}

static double calc_agg_pct(double cpu_pct, double io_pct) {
    if (cpu_pct < 0.0) cpu_pct = 0.0;
    if (io_pct < 0.0) io_pct = 0.0;
    double hi = (cpu_pct > io_pct) ? cpu_pct : io_pct;
    double lo = (cpu_pct > io_pct) ? io_pct : cpu_pct;
    double v = hi + lo * 0.25;
    if (v > 100.0) v = 100.0;
    return v;
}

/* ── PR-200 Projects KPI Collector (cgroup2 + Docker + UID + ZFS statvfs) ──── */

static int proj_find_or_add(diag_snap_t *s, const char *name, const char *state) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < s->proj_count; i++) {
        if (strcmp(s->projs[i].name, name) == 0) {
            /* Keep higher-priority runtime state: failed > up > stopped > unknown */
            if (state && state[0]) {
                if (strcmp(state, "failed") == 0 ||
                    (strcmp(s->projs[i].state, "failed") != 0 && strcmp(state, "up") == 0) ||
                    strcmp(s->projs[i].state, "unknown") == 0) {
                    snprintf(s->projs[i].state, sizeof(s->projs[i].state), "%.15s", state);
                }
            }
            return i;
        }
    }
    if (s->proj_count >= DIAG_MAX_PROJS) return -1;
    proj_kpi_t *pr = &s->projs[s->proj_count++];
    memset(pr, 0, sizeof(*pr));
    snprintf(pr->name, sizeof(pr->name), "%.47s", name);
    snprintf(pr->state, sizeof(pr->state), "%.15s", (state && state[0]) ? state : "unknown");
    pr->disk_used_mb = -1;
    pr->disk_avail_mb = -1;
    pr->disk_used_pct = -1;
    return s->proj_count - 1;
}

static int read_cgroup_path_for_pid(int pid, char *out, size_t sz) {
    char p[64];
    snprintf(p, sizeof(p), "/proc/%d/cgroup", pid);
    FILE *fp = fopen(p, "r");
    if (!fp) return -1;
    char line[384];
    int ok = -1;
    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, "0::", 3) == 0) {
            char *rel = line + 3;
            trim_ws(rel);
            snprintf(out, sz, "%.*s", (int)(sz > 0 ? sz - 1 : 0), rel);
            ok = 0;
            break;
        }
    }
    fclose(fp);
    return ok;
}

static void add_cgroup_stats_to_proj(proj_kpi_t *pr, const char *cg_rel) {
    char base[384], p[448];
    snprintf(base, sizeof(base), "/sys/fs/cgroup%s", cg_rel);

    /* CPU usage_usec */
    snprintf(p, sizeof(p), "%s/cpu.stat", base);
    FILE *fp = fopen(p, "r");
    if (fp) {
        char line[128];
        while (fgets(line, sizeof(line), fp)) {
            unsigned long long us = 0;
            if (sscanf(line, "usage_usec %llu", &us) == 1) {
                pr->cpu_usec += us;
                break;
            }
        }
        fclose(fp);
    }

    /* Block I/O rbytes + wbytes across all devices in io.stat */
    snprintf(p, sizeof(p), "%s/io.stat", base);
    fp = fopen(p, "r");
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            const char *rb = strstr(line, "rbytes=");
            if (rb) pr->io_rbytes += strtoull(rb + 7, NULL, 10);
            const char *wb = strstr(line, "wbytes=");
            if (wb) pr->io_wbytes += strtoull(wb + 7, NULL, 10);
        }
        fclose(fp);
    }

    /* Memory current */
    long long mv = 0;
    snprintf(p, sizeof(p), "%s/memory.current", base);
    if (read_file_ll(p, &mv) == 0 && mv > 0)
        pr->mem_kb += (uint64_t)mv / 1024ULL;

    /* PID count */
    snprintf(p, sizeof(p), "%s/cgroup.procs", base);
    fp = fopen(p, "r");
    if (fp) {
        char line[64];
        while (fgets(line, sizeof(line), fp)) {
            if (isdigit((unsigned char)line[0])) pr->pids++;
        }
        fclose(fp);
    }
}

static int cmp_proj_name(const void *a, const void *b) {
    return strcmp(((const proj_kpi_t *)a)->name, ((const proj_kpi_t *)b)->name);
}

static void collect_projects_disk(diag_snap_t *s) {
    if (s->proj_count == 0) return;

    typedef struct { char mnt[160]; char fst[32]; } mnt_rec_t;
    mnt_rec_t mnts[128];
    int nmnt = 0;

    FILE *fp = fopen("/proc/mounts", "r");
    if (!fp) return;
    char line[512];
    while (fgets(line, sizeof(line), fp) && nmnt < 128) {
        char dev[128], mnt[160], fst[32];
        if (sscanf(line, "%127s %159s %31s", dev, mnt, fst) != 3) continue;
        if (strncmp(mnt, "/home/", 6) != 0) continue;
        if (strcmp(fst, "tmpfs") == 0) continue;
        snprintf(mnts[nmnt].mnt, sizeof(mnts[nmnt].mnt), "%s", mnt);
        snprintf(mnts[nmnt].fst, sizeof(mnts[nmnt].fst), "%s", fst);
        nmnt++;
    }
    fclose(fp);

    for (int i = 0; i < s->proj_count; i++) {
        proj_kpi_t *pr = &s->projs[i];
        char prefix[96];
        snprintf(prefix, sizeof(prefix), "/home/%s", pr->name);
        size_t plen = strlen(prefix);

        unsigned long long used_b = 0;
        unsigned long long avail_b = 0;
        int matched_ds = 0;

        for (int m = 0; m < nmnt; m++) {
            if (strncmp(mnts[m].mnt, prefix, plen) == 0 &&
                (mnts[m].mnt[plen] == '\0' || mnts[m].mnt[plen] == '/')) {
                struct statvfs vfs;
                if (statvfs(mnts[m].mnt, &vfs) != 0 || vfs.f_blocks == 0) continue;
                unsigned long long bsz = vfs.f_frsize ? vfs.f_frsize : vfs.f_bsize;
                unsigned long long used = (vfs.f_blocks >= vfs.f_bfree)
                    ? (unsigned long long)(vfs.f_blocks - vfs.f_bfree) * bsz : 0;
                used_b += used;
                if (strcmp(mnts[m].mnt, prefix) == 0 || matched_ds == 0) {
                    avail_b = (unsigned long long)vfs.f_bavail * bsz;
                }
                matched_ds++;
            }
        }

        if (matched_ds > 0) {
            pr->disk_used_mb  = (long)(used_b / (1024ULL * 1024ULL));
            pr->disk_avail_mb = (long)(avail_b / (1024ULL * 1024ULL));
            unsigned long long tot = used_b + avail_b;
            pr->disk_used_pct = (tot > 0) ? (int)((used_b * 100ULL) / tot) : 0;
        }
    }
}

static void collect_projects(diag_snap_t *s) {
    /* 1. Discover from /home/<proj>/checkout (PR-200 convention) */
    DIR *hd = opendir("/home");
    if (hd) {
        struct dirent *de;
        while ((de = readdir(hd)) != NULL) {
            if (de->d_name[0] == '.') continue;
            char ck[256];
            snprintf(ck, sizeof(ck), "/home/%.40s/checkout", de->d_name);
            struct stat st;
            if (stat(ck, &st) != 0 || !S_ISDIR(st.st_mode)) continue;

            /* Check if any /run/club/project/<proj>_*.state exists */
            char best_st[16] = "stopped";
            int found_state = 0;
            DIR *cd = opendir(ck);
            if (cd) {
                struct dirent *cde;
                while ((cde = readdir(cd)) != NULL) {
                    if (cde->d_name[0] == '.') continue;
                    char ps[320], stp[256], sv[32];
                    snprintf(ps, sizeof(ps), "%s/%.40s/prod.sh", ck, cde->d_name);
                    if (access(ps, X_OK) != 0) continue;
                    snprintf(stp, sizeof(stp), "/run/club/project/%.40s_%.40s.state",
                             de->d_name, cde->d_name);
                    if (read_file_str(stp, sv, sizeof(sv)) == 0 && sv[0]) {
                        found_state = 1;
                        if (strcmp(sv, "failed") == 0) snprintf(best_st, sizeof(best_st), "failed");
                        else if (strcmp(best_st, "failed") != 0 && strcmp(sv, "up") == 0)
                            snprintf(best_st, sizeof(best_st), "up");
                        else if (!found_state)
                            snprintf(best_st, sizeof(best_st), "%.15s", sv);
                    }
                }
                closedir(cd);
            }
            proj_find_or_add(s, de->d_name, found_state ? best_st : "idle");
        }
        closedir(hd);
    }

    /* 2. Discover any additional projects from /run/club/project (.state files) */
    DIR *rd = opendir("/run/club/project");
    if (rd) {
        struct dirent *de;
        while ((de = readdir(rd)) != NULL) {
            size_t l = strlen(de->d_name);
            if (l <= 6 || strcmp(de->d_name + l - 6, ".state") != 0) continue;
            char key[64], stbuf[32], full[256];
            snprintf(key, sizeof(key), "%.*s", (int)(l - 6 < 63 ? l - 6 : 63), de->d_name);
            snprintf(full, sizeof(full), "/run/club/project/%.128s", de->d_name);
            if (read_file_str(full, stbuf, sizeof(stbuf)) < 0)
                snprintf(stbuf, sizeof(stbuf), "unknown");

            /* Map <proj>_<subproj> back to <proj> if /home/<proj> exists */
            char pname[48];
            snprintf(pname, sizeof(pname), "%.47s", key);
            char *us = strchr(pname, '_');
            if (us) {
                char cand[48], hpath[96];
                size_t cl = (size_t)(us - pname);
                if (cl > 0 && cl < sizeof(cand)) {
                    memcpy(cand, pname, cl);
                    cand[cl] = '\0';
                    snprintf(hpath, sizeof(hpath), "/home/%s", cand);
                    struct stat st;
                    if (stat(hpath, &st) == 0 && S_ISDIR(st.st_mode))
                        snprintf(pname, sizeof(pname), "%s", cand);
                }
            }
            proj_find_or_add(s, pname, stbuf);
        }
        closedir(rd);
    }

    if (s->proj_count > 1)
        qsort(s->projs, (size_t)s->proj_count, sizeof(proj_kpi_t), cmp_proj_name);

    if (s->proj_count == 0) return;

    /* 3. Track seen container cgroups to avoid double-counting host UID scans */
    char seen_cg[64][192];
    int n_seen_cg = 0;

    /* Map running Docker containers via /var/lib/docker/containers/<cid>/config.v2.json */
    DIR *dd = opendir("/var/lib/docker/containers");
    if (dd) {
        char *jbuf = malloc(65536);
        if (jbuf) {
            struct dirent *de;
            while ((de = readdir(dd)) != NULL) {
                if (de->d_name[0] == '.') continue;
                char jp[320];
                snprintf(jp, sizeof(jp), "/var/lib/docker/containers/%.96s/config.v2.json", de->d_name);
                int fd = open(jp, O_RDONLY);
                if (fd < 0) continue;
                ssize_t nr = read(fd, jbuf, 65535);
                close(fd);
                if (nr <= 0) continue;
                jbuf[nr] = '\0';

                if (!strstr(jbuf, "\"Running\":true")) continue;
                const char *pp = strstr(jbuf, "\"Pid\":");
                if (!pp) continue;
                int cpid = atoi(pp + 6);
                if (cpid <= 1) continue;

                /* Extract container name if available */
                char cname[64] = "";
                const char *np = strstr(jbuf, "\"Name\":\"/");
                if (np) {
                    np += 9;
                    size_t ci = 0;
                    while (np[ci] && np[ci] != '"' && ci + 1 < sizeof(cname)) {
                        cname[ci] = np[ci];
                        ci++;
                    }
                    cname[ci] = '\0';
                }

                /* Match container against a PR-200 project */
                int matched = -1;
                for (int i = 0; i < s->proj_count; i++) {
                    char needle1[96], needle2[96];
                    snprintf(needle1, sizeof(needle1), "/home/%s/", s->projs[i].name);
                    snprintf(needle2, sizeof(needle2), "/home/%s\"", s->projs[i].name);
                    if (strstr(jbuf, needle1) || strstr(jbuf, needle2)) {
                        matched = i;
                        break;
                    }
                }
                if (matched < 0 && cname[0]) {
                    for (int i = 0; i < s->proj_count; i++) {
                        size_t pl = strlen(s->projs[i].name);
                        if (strncmp(cname, s->projs[i].name, pl) == 0 &&
                            (cname[pl] == '\0' || cname[pl] == '-' || cname[pl] == '_' || cname[pl] == '.')) {
                            matched = i;
                            break;
                        }
                    }
                }
                if (matched < 0) continue;

                char cg_rel[192];
                if (read_cgroup_path_for_pid(cpid, cg_rel, sizeof(cg_rel)) != 0 || !cg_rel[0])
                    continue;
                int dup = 0;
                for (int k = 0; k < n_seen_cg; k++) {
                    if (strcmp(seen_cg[k], cg_rel) == 0) { dup = 1; break; }
                }
                if (dup) continue;
                if (n_seen_cg < 64)
                    snprintf(seen_cg[n_seen_cg++], sizeof(seen_cg[0]), "%s", cg_rel);

                proj_kpi_t *pr = &s->projs[matched];
                pr->containers++;
                if (strcmp(pr->state, "idle") == 0 || strcmp(pr->state, "stopped") == 0 ||
                    strcmp(pr->state, "unknown") == 0) {
                    snprintf(pr->state, sizeof(pr->state), "up");
                }
                add_cgroup_stats_to_proj(pr, cg_rel);
            }
            free(jbuf);
        }
        closedir(dd);
    }

    /* 4. Include host processes owned by /home/<proj> UID (skipping already-counted container cgroups) */
    uid_t proj_uids[DIAG_MAX_PROJS];
    int any_uid = 0;
    for (int i = 0; i < s->proj_count; i++) {
        char hp[96];
        struct stat st;
        snprintf(hp, sizeof(hp), "/home/%s", s->projs[i].name);
        if (stat(hp, &st) == 0 && st.st_uid >= 1000) {
            proj_uids[i] = st.st_uid;
            any_uid = 1;
        } else {
            proj_uids[i] = (uid_t)-1;
        }
    }

    if (any_uid) {
        long clk = sysconf(_SC_CLK_TCK);
        if (clk <= 0) clk = 100;
        long page_kb = sysconf(_SC_PAGESIZE) / 1024;
        if (page_kb <= 0) page_kb = 4;

        DIR *pd = opendir("/proc");
        if (pd) {
            struct dirent *de;
            while ((de = readdir(pd)) != NULL) {
                if (!isdigit((unsigned char)de->d_name[0])) continue;
                int pid = atoi(de->d_name);
                if (pid <= 1) continue;
                char ppath[64];
                struct stat pst;
                snprintf(ppath, sizeof(ppath), "/proc/%d", pid);
                if (stat(ppath, &pst) != 0) continue;

                int matched = -1;
                for (int i = 0; i < s->proj_count; i++) {
                    if (proj_uids[i] != (uid_t)-1 && pst.st_uid == proj_uids[i]) {
                        matched = i;
                        break;
                    }
                }
                if (matched < 0) continue;

                /* Skip if this PID is already accounted via a container cgroup */
                if (n_seen_cg > 0) {
                    char cg_rel[192];
                    if (read_cgroup_path_for_pid(pid, cg_rel, sizeof(cg_rel)) == 0) {
                        int in_cg = 0;
                        for (int k = 0; k < n_seen_cg; k++) {
                            if (strcmp(seen_cg[k], cg_rel) == 0) { in_cg = 1; break; }
                        }
                        if (in_cg) continue;
                    }
                }

                pid_sample_t ps;
                if (read_proc_stat(pid, &ps, page_kb) == 0) {
                    proj_kpi_t *pr = &s->projs[matched];
                    pr->pids++;
                    pr->cpu_usec += (ps.ticks * 1000000ULL) / (uint64_t)clk;
                    pr->mem_kb   += ps.rss_kb;

                    char iop[64];
                    snprintf(iop, sizeof(iop), "/proc/%d/io", pid);
                    FILE *iof = fopen(iop, "r");
                    if (iof) {
                        char iline[128];
                        while (fgets(iline, sizeof(iline), iof)) {
                            unsigned long long v = 0;
                            if (sscanf(iline, "read_bytes: %llu", &v) == 1) pr->io_rbytes += v;
                            else if (sscanf(iline, "write_bytes: %llu", &v) == 1) pr->io_wbytes += v;
                        }
                        fclose(iof);
                    }
                }
            }
            closedir(pd);
        }
    }

    /* 5. Per-project disk usage via ZFS/dedicated mountpoints */
    collect_projects_disk(s);
}

/* ── Persistent KPI delta & 1-minute EWMA state ────────────────────────────── */

static void kpi_state_path(char *out, size_t sz) {
    struct stat st;
    if (stat("/run/club", &st) == 0 && S_ISDIR(st.st_mode) && access("/run/club", W_OK) == 0)
        snprintf(out, sz, "/run/club/diag_kpi.state");
    else
        snprintf(out, sz, "/tmp/club-diag-%u.state", (unsigned)geteuid());
}

typedef struct {
    char     name[48];
    uint64_t cpu_usec;
    uint64_t io_bytes;
    double   cpu_1m;
    double   io_1m_kbps;
} prev_proj_kpi_t;

static void apply_and_save_kpi_state(diag_snap_t *s, const cpu_ticks_t *ct_now, int has_ct,
                                     const disk_io_raw_t *io_now, int has_io,
                                     double mono_now) {
    char path[128], tmp[144];
    kpi_state_path(path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());

    double prev_mono = -1.0;
    cpu_ticks_t prev_ct = {0};
    disk_io_raw_t prev_io = {0};
    double prev_cpu_1m = 0.0, prev_iou_1m = 0.0, prev_iokb_1m = 0.0;
    int has_prev_sys = 0;

    prev_proj_kpi_t pprojs[DIAG_MAX_PROJS];
    int n_pprojs = 0;

    FILE *fp = fopen(path, "r");
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "ts ", 3) == 0) {
                sscanf(line + 3, "%lf", &prev_mono);
            } else if (strncmp(line, "sys ", 4) == 0) {
                unsigned long long ctot = 0, cid = 0, ciow = 0, ir = 0, iw = 0, ims = 0;
                if (sscanf(line + 4, "%llu %llu %llu %llu %llu %llu %lf %lf %lf",
                           &ctot, &cid, &ciow, &ir, &iw, &ims,
                           &prev_cpu_1m, &prev_iou_1m, &prev_iokb_1m) == 9) {
                    prev_ct.total = ctot; prev_ct.idle = cid; prev_ct.iowait = ciow;
                    prev_io.rbytes = ir; prev_io.wbytes = iw; prev_io.io_ms_max = ims;
                    has_prev_sys = 1;
                }
            } else if (strncmp(line, "proj ", 5) == 0 && n_pprojs < DIAG_MAX_PROJS) {
                unsigned long long cu = 0, iob = 0;
                prev_proj_kpi_t *pp = &pprojs[n_pprojs];
                if (sscanf(line + 5, "%47s %llu %llu %lf %lf",
                           pp->name, &cu, &iob, &pp->cpu_1m, &pp->io_1m_kbps) == 5) {
                    pp->cpu_usec = cu;
                    pp->io_bytes = iob;
                    n_pprojs++;
                }
            }
        }
        fclose(fp);
    }

    double dt = (prev_mono > 0.0 && mono_now > prev_mono) ? (mono_now - prev_mono) : -1.0;
    int usable_dt = (dt >= 0.3 && dt <= 180.0);
    double alpha = usable_dt ? (dt / (60.0 + dt)) : 1.0;

    if (usable_dt && has_prev_sys) {
        if (!s->cpu_sampled && has_ct && ct_now->total > prev_ct.total) {
            uint64_t dtc = ct_now->total - prev_ct.total;
            uint64_t di = (ct_now->idle >= prev_ct.idle) ? (ct_now->idle - prev_ct.idle) : 0;
            uint64_t dw = (ct_now->iowait >= prev_ct.iowait) ? (ct_now->iowait - prev_ct.iowait) : 0;
            s->cpu_pct = 100.0 * (double)(dtc - di) / (double)dtc;
            s->cpu_iowait_pct = 100.0 * (double)dw / (double)dtc;
            s->cpu_sampled = 1;
        }
        if (!s->io_sampled && has_io) {
            uint64_t dr = (io_now->rbytes >= prev_io.rbytes) ? (io_now->rbytes - prev_io.rbytes) : 0;
            uint64_t dw = (io_now->wbytes >= prev_io.wbytes) ? (io_now->wbytes - prev_io.wbytes) : 0;
            uint64_t dms = (io_now->io_ms_max >= prev_io.io_ms_max) ? (io_now->io_ms_max - prev_io.io_ms_max) : 0;
            s->io_read_kbps  = ((double)dr / 1024.0) / dt;
            s->io_write_kbps = ((double)dw / 1024.0) / dt;
            s->io_util_pct   = ((double)dms / (dt * 1000.0)) * 100.0;
            if (s->io_util_pct > 100.0) s->io_util_pct = 100.0;
            s->io_sampled = 1;
        }
        double live_iokb = s->io_read_kbps + s->io_write_kbps;
        s->cpu_1m_pct     = prev_cpu_1m  + alpha * (s->cpu_pct - prev_cpu_1m);
        s->io_1m_util_pct = prev_iou_1m  + alpha * (s->io_util_pct - prev_iou_1m);
        s->io_1m_kbps     = prev_iokb_1m + alpha * (live_iokb - prev_iokb_1m);
        s->kpi_1m_valid   = 1;
    } else {
        s->cpu_1m_pct     = s->cpu_pct;
        s->io_1m_util_pct = s->io_util_pct;
        s->io_1m_kbps     = s->io_read_kbps + s->io_write_kbps;
        s->kpi_1m_valid   = (s->cpu_sampled || s->io_sampled) ? 1 : 0;
    }

    s->agg_live_pct = calc_agg_pct(s->cpu_pct, s->io_util_pct);
    s->agg_1m_pct   = calc_agg_pct(s->cpu_1m_pct, s->io_1m_util_pct);

    /* Per-project live & 1m EWMA */
    double ncpus = (s->cpus_online > 0) ? (double)s->cpus_online : 1.0;
    for (int i = 0; i < s->proj_count; i++) {
        proj_kpi_t *pr = &s->projs[i];
        uint64_t cur_iob = pr->io_rbytes + pr->io_wbytes;
        const prev_proj_kpi_t *pp = NULL;
        for (int j = 0; j < n_pprojs; j++) {
            if (strcmp(pprojs[j].name, pr->name) == 0) { pp = &pprojs[j]; break; }
        }
        if (usable_dt && pp) {
            if (!pr->live_valid) {
                uint64_t dcu = (pr->cpu_usec >= pp->cpu_usec) ? (pr->cpu_usec - pp->cpu_usec) : 0;
                uint64_t dio = (cur_iob >= pp->io_bytes) ? (cur_iob - pp->io_bytes) : 0;
                pr->cpu_pct = ((double)dcu / (dt * 1e6 * ncpus)) * 100.0;
                if (pr->cpu_pct > 100.0) pr->cpu_pct = 100.0;
                pr->io_kbps = ((double)dio / 1024.0) / dt;
                pr->live_valid = 1;
            }
            pr->cpu_1m_pct = pp->cpu_1m + alpha * (pr->cpu_pct - pp->cpu_1m);
            pr->io_1m_kbps = pp->io_1m_kbps + alpha * (pr->io_kbps - pp->io_1m_kbps);
            pr->m1_valid = 1;
        } else {
            pr->cpu_1m_pct = pr->cpu_pct;
            pr->io_1m_kbps = pr->io_kbps;
            pr->m1_valid = pr->live_valid;
        }
    }

    /* Persist state if >= 0.4s elapsed or no previous state existed */
    if (!has_prev_sys || dt < 0.0 || dt >= 0.4) {
        FILE *wf = fopen(tmp, "w");
        if (wf) {
            fprintf(wf, "ts %.3f\n", mono_now);
            fprintf(wf, "sys %llu %llu %llu %llu %llu %llu %.3f %.3f %.3f\n",
                    (unsigned long long)(has_ct ? ct_now->total : 0),
                    (unsigned long long)(has_ct ? ct_now->idle : 0),
                    (unsigned long long)(has_ct ? ct_now->iowait : 0),
                    (unsigned long long)(has_io ? io_now->rbytes : 0),
                    (unsigned long long)(has_io ? io_now->wbytes : 0),
                    (unsigned long long)(has_io ? io_now->io_ms_max : 0),
                    s->cpu_1m_pct, s->io_1m_util_pct, s->io_1m_kbps);
            for (int i = 0; i < s->proj_count; i++) {
                const proj_kpi_t *pr = &s->projs[i];
                fprintf(wf, "proj %s %llu %llu %.3f %.3f\n",
                        pr->name,
                        (unsigned long long)pr->cpu_usec,
                        (unsigned long long)(pr->io_rbytes + pr->io_wbytes),
                        pr->cpu_1m_pct, pr->io_1m_kbps);
            }
            fclose(wf);
            if (rename(tmp, path) != 0) unlink(tmp);
        }
    }
}

/* ── Main collector orchestrator ───────────────────────────────────────────── */

int diag_collect(diag_snap_t *s, const diag_conf_t *c, int sample_ms, int want_procs) {
    memset(s, 0, sizeof(*s));
    s->rapl_power_w   = -1.0;
    s->power_total_w  = -1.0;
    s->temp_primary_c = -999.0;
    s->temp_cpu_c     = -999.0;
    s->temp_gpu_c     = -999.0;
    s->temp_disk_c    = -999.0;
    s->temp_max_c     = -999.0;
    s->ac_present     = -1;
    s->ntp_synced     = -1;

    cpu_ticks_t ct0 = {0}, ct1 = {0};
    disk_io_raw_t io0 = {0}, io1 = {0};
    uint64_t rapl0 = 0, rapl1 = 0;
    int has_ct0 = 0, has_ct1 = 0, has_io0 = 0, has_io1 = 0, has_rapl0 = 0;
    pid_sample_t *p0 = NULL, *p1 = NULL;
    size_t n0 = 0, n1 = 0;

    typedef struct { char name[48]; uint64_t cpu_usec; uint64_t io_bytes; } p0_snap_t;
    p0_snap_t proj0[DIAG_MAX_PROJS];
    int n_proj0 = 0;

    struct timespec ts0 = {0}, ts1 = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts0);
    if (sample_ms > 0) {
        has_ct0 = (read_cpu_ticks(&ct0) == 0);
        has_io0 = (read_disk_io_raw(&io0) == 0);
        has_rapl0 = (read_rapl_uj(&rapl0) == 0);
        if (want_procs) n0 = scan_all_procs(&p0);
        /* Early project counter snapshot for immediate live delta when sample_ms > 0 */
        collect_projects(s);
        n_proj0 = s->proj_count;
        for (int i = 0; i < n_proj0; i++) {
            snprintf(proj0[i].name, sizeof(proj0[i].name), "%s", s->projs[i].name);
            proj0[i].cpu_usec = s->projs[i].cpu_usec;
            proj0[i].io_bytes = s->projs[i].io_rbytes + s->projs[i].io_wbytes;
        }
        s->proj_count = 0;
    }

    collect_meta_and_kernel(s);
    collect_cpu(s);
    collect_mem_and_psi(s);
    collect_thermal_and_fans(s, c);
    collect_clock(s);
    collect_gpu(s);
    collect_disks(s, c);
    collect_net(s, c);
    collect_fds(s);
    collect_cgroups(s);

    if (sample_ms > 0) {
        clock_gettime(CLOCK_MONOTONIC, &ts1);
        double elapsed_ms = ((double)(ts1.tv_sec - ts0.tv_sec) * 1000.0) +
                            ((double)(ts1.tv_nsec - ts0.tv_nsec) / 1e6);
        if (elapsed_ms < (double)sample_ms) {
            long rem_ms = (long)((double)sample_ms - elapsed_ms);
            struct timespec req = { rem_ms / 1000, (rem_ms % 1000) * 1000000L };
            nanosleep(&req, NULL);
            clock_gettime(CLOCK_MONOTONIC, &ts1);
        }
        double dt_sec = (double)(ts1.tv_sec - ts0.tv_sec) +
                        (double)(ts1.tv_nsec - ts0.tv_nsec) / 1e9;

        has_ct1 = (read_cpu_ticks(&ct1) == 0);
        if (has_ct0 && has_ct1 && ct1.total > ct0.total) {
            uint64_t dt = ct1.total - ct0.total;
            uint64_t di = (ct1.idle >= ct0.idle) ? (ct1.idle - ct0.idle) : 0;
            uint64_t dw = (ct1.iowait >= ct0.iowait) ? (ct1.iowait - ct0.iowait) : 0;
            s->cpu_pct = 100.0 * (double)(dt - di) / (double)dt;
            s->cpu_iowait_pct = 100.0 * (double)dw / (double)dt;
            s->cpu_sampled = 1;
        }
        has_io1 = (read_disk_io_raw(&io1) == 0);
        if (has_io0 && has_io1 && dt_sec > 0.01) {
            uint64_t dr = (io1.rbytes >= io0.rbytes) ? (io1.rbytes - io0.rbytes) : 0;
            uint64_t dw = (io1.wbytes >= io0.wbytes) ? (io1.wbytes - io0.wbytes) : 0;
            uint64_t dms = (io1.io_ms_max >= io0.io_ms_max) ? (io1.io_ms_max - io0.io_ms_max) : 0;
            s->io_read_kbps  = ((double)dr / 1024.0) / dt_sec;
            s->io_write_kbps = ((double)dw / 1024.0) / dt_sec;
            s->io_util_pct   = ((double)dms / (dt_sec * 1000.0)) * 100.0;
            if (s->io_util_pct > 100.0) s->io_util_pct = 100.0;
            s->io_sampled = 1;
        }
        if (has_rapl0 && read_rapl_uj(&rapl1) == 0 && dt_sec > 0.01 && rapl1 >= rapl0) {
            s->rapl_power_w = ((double)(rapl1 - rapl0) / 1e6) / dt_sec;
        }

        collect_projects(s);
        if (dt_sec > 0.01 && n_proj0 > 0) {
            double ncpus = (s->cpus_online > 0) ? (double)s->cpus_online : 1.0;
            for (int i = 0; i < s->proj_count; i++) {
                proj_kpi_t *pr = &s->projs[i];
                for (int j = 0; j < n_proj0; j++) {
                    if (strcmp(proj0[j].name, pr->name) == 0) {
                        uint64_t dcu = (pr->cpu_usec >= proj0[j].cpu_usec) ? (pr->cpu_usec - proj0[j].cpu_usec) : 0;
                        uint64_t cur_iob = pr->io_rbytes + pr->io_wbytes;
                        uint64_t dio = (cur_iob >= proj0[j].io_bytes) ? (cur_iob - proj0[j].io_bytes) : 0;
                        pr->cpu_pct = ((double)dcu / (dt_sec * 1e6 * ncpus)) * 100.0;
                        if (pr->cpu_pct > 100.0) pr->cpu_pct = 100.0;
                        pr->io_kbps = ((double)dio / 1024.0) / dt_sec;
                        pr->live_valid = 1;
                        break;
                    }
                }
            }
        }
    } else {
        clock_gettime(CLOCK_MONOTONIC, &ts1);
        has_ct1 = (read_cpu_ticks(&ct1) == 0);
        has_io1 = (read_disk_io_raw(&io1) == 0);
        collect_projects(s);
    }

    double mono_now = (double)ts1.tv_sec + (double)ts1.tv_nsec / 1e9;
    apply_and_save_kpi_state(s, &ct1, has_ct1, &io1, has_io1, mono_now);

    /* Collect power after RAPL so fallback works cleanly */
    collect_power(s);

    /* Process summary & top N */
    n1 = scan_all_procs(&p1);
    s->procs_total = (int)n1;
    uint64_t dt_cpu = (has_ct0 && ct1.total > ct0.total) ? (ct1.total - ct0.total) : 0;

    proc_entry_t *all = (want_procs && n1 > 0) ? calloc(n1, sizeof(*all)) : NULL;
    size_t all_n = 0;

    for (size_t i = 0; i < n1; i++) {
        char st = p1[i].state;
        if (st == 'R') s->procs_running++;
        else if (st == 'Z') s->procs_zombie++;
        else if (st == 'D') s->procs_dstate++;

        if ((st == 'Z' || st == 'D') && s->bad_proc_count < DIAG_MAX_PROCS) {
            proc_entry_t *bp = &s->bad_procs[s->bad_proc_count++];
            bp->pid = p1[i].pid;
            bp->state = st;
            bp->rss_kb = p1[i].rss_kb;
            snprintf(bp->comm, sizeof(bp->comm), "%s", p1[i].comm);
        }

        if (all) {
            double pct = 0.0;
            if (p0 && dt_cpu > 0) {
                for (size_t j = 0; j < n0; j++) {
                    if (p0[j].pid == p1[i].pid) {
                        if (p1[i].ticks >= p0[j].ticks) {
                            pct = 100.0 * (double)(p1[i].ticks - p0[j].ticks) / (double)dt_cpu *
                                  (double)(s->cpus_online > 0 ? s->cpus_online : 1);
                        }
                        break;
                    }
                }
            }
            all[all_n].pid = p1[i].pid;
            all[all_n].state = st;
            all[all_n].cpu_pct = pct;
            all[all_n].rss_kb = p1[i].rss_kb;
            snprintf(all[all_n].comm, sizeof(all[all_n].comm), "%s", p1[i].comm);
            all_n++;
        }
    }

    if (all && all_n > 0) {
        qsort(all, all_n, sizeof(*all), cmp_proc_cpu_desc);
        size_t lim = (all_n < 10) ? all_n : 10;
        for (size_t i = 0; i < lim; i++) s->top_cpu[s->top_cpu_count++] = all[i];

        qsort(all, all_n, sizeof(*all), cmp_proc_mem_desc);
        for (size_t i = 0; i < lim; i++) s->top_mem[s->top_mem_count++] = all[i];
    }

    free(all);
    free(p0);
    free(p1);
    return 0;
}

/* ── Evaluation against hardware contract & thresholds ─────────────────────── */

void diag_evaluate(diag_snap_t *s, const diag_conf_t *c) {
    char msg[160];

    /* 1. Kernel */
    if (c->expect_cgroup2 == 1 && !s->cgroup2)
        add_issue(s, &s->sev_kernel, "kernel", SEV_FAIL, "cgroup2 no montado en /sys/fs/cgroup");
    if (c->expect_taint_max >= 0 && s->tainted > c->expect_taint_max) {
        snprintf(msg, sizeof(msg), "kernel tainted=%d (esperado <=%d)", s->tainted, c->expect_taint_max);
        add_issue(s, &s->sev_kernel, "kernel", SEV_WARN, msg);
    }
    if (s->dmesg_checked && s->dmesg_err_count > 0) {
        snprintf(msg, sizeof(msg), "dmesg contiene %d error(es) critico(s) (ej: %.90s)",
                 s->dmesg_err_count, s->dmesg_samples[0]);
        add_issue(s, &s->sev_kernel, "kernel", SEV_WARN, msg);
    }

    /* 2. CPU */
    if (s->cpus_online < s->cpus_present) {
        snprintf(msg, sizeof(msg), "CPUs online %d/%d", s->cpus_online, s->cpus_present);
        add_issue(s, &s->sev_cpu, "cpu", SEV_WARN, msg);
    }
    if (c->expect_cpu_driver[0] && !match_pipe_list(s->cpu_driver, c->expect_cpu_driver)) {
        snprintf(msg, sizeof(msg), "cpufreq driver='%s' (esperado '%s')",
                 s->cpu_driver[0] ? s->cpu_driver : "none", c->expect_cpu_driver);
        add_issue(s, &s->sev_cpu, "cpu", SEV_FAIL, msg);
    }
    if (c->expect_cpu_governor[0] && !match_pipe_list(s->cpu_governor, c->expect_cpu_governor)) {
        snprintf(msg, sizeof(msg), "governor='%s' (esperado '%s')",
                 s->cpu_governor[0] ? s->cpu_governor : "none", c->expect_cpu_governor);
        add_issue(s, &s->sev_cpu, "cpu", SEV_WARN, msg);
    }
    if (s->cpu_throttle_count > 0) {
        snprintf(msg, sizeof(msg), "thermal throttling detectado (%llu eventos)",
                 (unsigned long long)s->cpu_throttle_count);
        add_issue(s, &s->sev_cpu, "cpu", SEV_WARN, msg);
    }
    if (s->psi_avail && s->psi_cpu_avg10 >= c->psi_crit) {
        snprintf(msg, sizeof(msg), "PSI CPU critico (avg10=%.1f%%)", s->psi_cpu_avg10);
        add_issue(s, &s->sev_cpu, "cpu", SEV_FAIL, msg);
    } else if (s->psi_avail && s->psi_cpu_avg10 >= c->psi_warn) {
        snprintf(msg, sizeof(msg), "PSI CPU elevado (avg10=%.1f%%)", s->psi_cpu_avg10);
        add_issue(s, &s->sev_cpu, "cpu", SEV_WARN, msg);
    }

    /* 3. Memory */
    if (c->min_ram_mb > 0 && s->mem_total_mb < c->min_ram_mb) {
        snprintf(msg, sizeof(msg), "RAM total %ldMB < minimo %ldMB", s->mem_total_mb, c->min_ram_mb);
        add_issue(s, &s->sev_mem, "mem", SEV_FAIL, msg);
    }
    if (s->mem_avail_pct <= c->mem_crit_pct) {
        snprintf(msg, sizeof(msg), "RAM disponible critica: %ldMB (%d%%)", s->mem_avail_mb, s->mem_avail_pct);
        add_issue(s, &s->sev_mem, "mem", SEV_FAIL, msg);
    } else if (s->mem_avail_pct <= c->mem_warn_pct) {
        snprintf(msg, sizeof(msg), "RAM disponible baja: %ldMB (%d%%)", s->mem_avail_mb, s->mem_avail_pct);
        add_issue(s, &s->sev_mem, "mem", SEV_WARN, msg);
    }
    if (s->oom_kills > 0) {
        snprintf(msg, sizeof(msg), "OOM killer activo (%llu procesos terminados)",
                 (unsigned long long)s->oom_kills);
        add_issue(s, &s->sev_mem, "mem", SEV_WARN, msg);
    }
    if (s->psi_avail && s->psi_mem_avg10 >= c->psi_crit) {
        snprintf(msg, sizeof(msg), "PSI memoria critico (avg10=%.1f%%)", s->psi_mem_avg10);
        add_issue(s, &s->sev_mem, "mem", SEV_FAIL, msg);
    } else if (s->psi_avail && s->psi_mem_avg10 >= c->psi_warn) {
        snprintf(msg, sizeof(msg), "PSI memoria elevado (avg10=%.1f%%)", s->psi_mem_avg10);
        add_issue(s, &s->sev_mem, "mem", SEV_WARN, msg);
    }

    /* 4. Power & Battery */
    if (c->expect_battery == 1 && s->bat_count == 0)
        add_issue(s, &s->sev_power, "power", SEV_FAIL, "bateria esperada pero no detectada");
    for (int i = 0; i < s->bat_count; i++) {
        const bat_info_t *b = &s->bats[i];
        if (b->capacity_pct >= 0 && strcmp(b->status, "Discharging") == 0) {
            if (b->capacity_pct <= c->bat_crit_pct) {
                snprintf(msg, sizeof(msg), "bateria %s critica (%d%% descargando)", b->name, b->capacity_pct);
                add_issue(s, &s->sev_power, "power", SEV_FAIL, msg);
            } else if (b->capacity_pct <= c->bat_warn_pct) {
                snprintf(msg, sizeof(msg), "bateria %s baja (%d%% descargando)", b->name, b->capacity_pct);
                add_issue(s, &s->sev_power, "power", SEV_WARN, msg);
            }
        }
    }

    /* 5. Thermal (evaluate primary CPU/SoC sensor + storage/NVMe separately) */
    if (s->temp_count > 0 && s->temp_primary_c > -99.0) {
        if (s->temp_primary_c >= (double)c->temp_crit_c) {
            snprintf(msg, sizeof(msg), "temperatura critica %.1fC (%s)", s->temp_primary_c, s->temp_primary_src);
            add_issue(s, &s->sev_thermal, "thermal", SEV_FAIL, msg);
        } else if (s->temp_primary_c >= (double)c->temp_warn_c) {
            snprintf(msg, sizeof(msg), "temperatura alta %.1fC (%s)", s->temp_primary_c, s->temp_primary_src);
            add_issue(s, &s->sev_thermal, "thermal", SEV_WARN, msg);
        }
        /* Also check NVMe/storage sensors against hardware crit or 70/80C */
        for (int i = 0; i < s->temp_count; i++) {
            const temp_sensor_t *ts = &s->temps[i];
            if (strcmp(ts->label, s->temp_primary_src) == 0) continue;
            double crit = (ts->crit_c > 30.0) ? ts->crit_c : (ts->kind == TEMP_KIND_DISK ? 80.0 : (double)c->temp_crit_c);
            double warn = (ts->kind == TEMP_KIND_DISK) ? (crit - 10.0) : (double)c->temp_warn_c;
            if (ts->temp_c >= crit) {
                snprintf(msg, sizeof(msg), "sensor %s critico %.1fC (>=%.0fC)", ts->label, ts->temp_c, crit);
                add_issue(s, &s->sev_thermal, "thermal", SEV_FAIL, msg);
                break;
            } else if (ts->temp_c >= warn) {
                snprintf(msg, sizeof(msg), "sensor %s alto %.1fC (>=%.0fC)", ts->label, ts->temp_c, warn);
                add_issue(s, &s->sev_thermal, "thermal", SEV_WARN, msg);
                break;
            }
        }
    }

    /* 6. Fans */
    if (c->expect_fans_min > 0 && s->fan_count < c->expect_fans_min) {
        snprintf(msg, sizeof(msg), "ventiladores detectados=%d < esperado=%d", s->fan_count, c->expect_fans_min);
        add_issue(s, &s->sev_fan, "fan", SEV_FAIL, msg);
    }
    if (s->fan_count > 0 && s->fan_max_rpm == 0 && s->temp_primary_c >= 65.0) {
        snprintf(msg, sizeof(msg), "ventiladores a 0 RPM con temperatura %.1fC (%s)", s->temp_primary_c, s->temp_primary_src);
        add_issue(s, &s->sev_fan, "fan", SEV_FAIL, msg);
    }

    /* 7. Clock */
    if (c->expect_clocksource[0] && !match_pipe_list(s->clocksource, c->expect_clocksource)) {
        snprintf(msg, sizeof(msg), "clocksource='%s' (esperado '%s')",
                 s->clocksource[0] ? s->clocksource : "none", c->expect_clocksource);
        add_issue(s, &s->sev_clock, "clock", SEV_WARN, msg);
    }
    if (c->expect_year_min > 0 && s->year > 0 && s->year < c->expect_year_min) {
        snprintf(msg, sizeof(msg), "reloj fuera de rango (year=%d < %d)", s->year, c->expect_year_min);
        add_issue(s, &s->sev_clock, "clock", SEV_FAIL, msg);
    }
    if (c->expect_ntp_sync == 1 && s->ntp_synced == 0)
        add_issue(s, &s->sev_clock, "clock", SEV_WARN, "reloj kernel sin sincronizar (NTP STA_UNSYNC)");

    /* 8. GPU */
    if (c->expect_gpu_driver[0]) {
        int matched = 0;
        for (int i = 0; i < s->gpu_count; i++) {
            if (match_pipe_list(s->gpus[i].driver, c->expect_gpu_driver)) { matched = 1; break; }
        }
        if (!matched) {
            snprintf(msg, sizeof(msg), "driver GPU esperado '%s' no activo (detectado: %s)",
                     c->expect_gpu_driver, (s->gpu_count > 0 && s->gpus[0].driver[0]) ? s->gpus[0].driver : "none");
            add_issue(s, &s->sev_gpu, "gpu", SEV_FAIL, msg);
        }
    }

    /* 9. Disks */
    for (int i = 0; i < s->disk_count; i++) {
        const disk_info_t *dk = &s->disks[i];
        if (dk->read_only) {
            snprintf(msg, sizeof(msg), "filesystem %s montado en solo lectura (ro)", dk->path);
            add_issue(s, &s->sev_disk, "disk", SEV_FAIL, msg);
        }
        if (strcmp(dk->path, "/") == 0 && c->min_root_mb > 0 && dk->free_mb < c->min_root_mb) {
            snprintf(msg, sizeof(msg), "espacio libre en / (%ldMB) < minimo (%ldMB)", dk->free_mb, c->min_root_mb);
            add_issue(s, &s->sev_disk, "disk", SEV_WARN, msg);
        }
        if (dk->free_pct <= c->disk_crit_pct) {
            snprintf(msg, sizeof(msg), "disco %s critico: %ldMB libres (%d%%)", dk->path, dk->free_mb, dk->free_pct);
            add_issue(s, &s->sev_disk, "disk", SEV_FAIL, msg);
        } else if (dk->free_pct <= c->disk_warn_pct) {
            snprintf(msg, sizeof(msg), "disco %s bajo: %ldMB libres (%d%%)", dk->path, dk->free_mb, dk->free_pct);
            add_issue(s, &s->sev_disk, "disk", SEV_WARN, msg);
        }
    }
    if (s->psi_avail && s->psi_io_avg10 >= c->psi_crit) {
        snprintf(msg, sizeof(msg), "PSI I/O critico (avg10=%.1f%%)", s->psi_io_avg10);
        add_issue(s, &s->sev_disk, "disk", SEV_FAIL, msg);
    } else if (s->psi_avail && s->psi_io_avg10 >= c->psi_warn) {
        snprintf(msg, sizeof(msg), "PSI I/O elevado (avg10=%.1f%%)", s->psi_io_avg10);
        add_issue(s, &s->sev_disk, "disk", SEV_WARN, msg);
    }

    /* 10. Network */
    for (int i = 0; i < s->net_count; i++) {
        const net_info_t *ni = &s->nets[i];
        if (ni->rx_errors > 100 || ni->tx_errors > 100) {
            snprintf(msg, sizeof(msg), "interfaz %s con errores (rx=%llu tx=%llu)",
                     ni->name, (unsigned long long)ni->rx_errors, (unsigned long long)ni->tx_errors);
            add_issue(s, &s->sev_net, "net", SEV_WARN, msg);
        }
    }

    /* 11. Processes & cgroup OOM */
    if (s->procs_dstate >= 5) {
        snprintf(msg, sizeof(msg), "%d procesos bloqueados en I/O (estado D)", s->procs_dstate);
        add_issue(s, &s->sev_proc, "proc", SEV_WARN, msg);
    }
    if (s->procs_zombie >= 10) {
        snprintf(msg, sizeof(msg), "%d procesos zombie (estado Z)", s->procs_zombie);
        add_issue(s, &s->sev_proc, "proc", SEV_WARN, msg);
    }
    for (int i = 0; i < s->svc_count; i++) {
        if (s->svcs[i].oom_kills > 0) {
            snprintf(msg, sizeof(msg), "servicio %s sufrio OOM (%llu kills)",
                     s->svcs[i].name, (unsigned long long)s->svcs[i].oom_kills);
            add_issue(s, &s->sev_proc, "proc", SEV_WARN, msg);
        }
    }

    /* 12. PR-200 Projects */
    for (int i = 0; i < s->proj_count; i++) {
        const proj_kpi_t *pr = &s->projs[i];
        if (strcmp(pr->state, "failed") == 0) {
            snprintf(msg, sizeof(msg), "proyecto PR-200 '%s' en estado failed", pr->name);
            add_issue(s, &s->sev_proj, "project", SEV_FAIL, msg);
        }
    }
}

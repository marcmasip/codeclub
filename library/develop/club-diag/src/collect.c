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

    /* Pull existing PR-200 host.conf env vars if exported */
    const char *ev;
    if ((ev = getenv("CLUB_MIN_RAM_MB")) && ev[0])    c->min_ram_mb = atol(ev);
    if ((ev = getenv("CLUB_MIN_ROOT_MB")) && ev[0])   c->min_root_mb = atol(ev);
    if ((ev = getenv("CLUB_TIME_MIN_YEAR")) && ev[0]) c->expect_year_min = atoi(ev);
    if ((ev = getenv("CLUB_NET_IFACE")) && ev[0])     snprintf(c->net_iface, sizeof(c->net_iface), "%s", ev);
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

static void collect_thermal_and_fans(diag_snap_t *s, const diag_conf_t *c) {
    s->temp_max_c = -999.0;
    s->fan_min_rpm = INT_MAX;
    s->fan_max_rpm = -1;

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
                if (mc < -40000 || mc > 200000) continue;

                char lbl[32] = "", full_lbl[48] = "";
                snprintf(p, sizeof(p), "%s/temp%d_label", base, i);
                if (read_file_str(p, lbl, sizeof(lbl)) == 0 && lbl[0])
                    snprintf(full_lbl, sizeof(full_lbl), "%.18s:%.27s", name, lbl);
                else
                    snprintf(full_lbl, sizeof(full_lbl), "%.32s:t%d", name, i);

                if (match_substr_list(full_lbl, c->temp_ignore)) continue;

                temp_sensor_t *ts = &s->temps[s->temp_count++];
                ts->temp_c = (double)mc / 1000.0;
                ts->crit_c = 0.0;
                snprintf(ts->label, sizeof(ts->label), "%s", full_lbl);

                long long crit = 0;
                snprintf(p, sizeof(p), "%s/temp%d_crit", base, i);
                if (read_file_ll(p, &crit) == 0 && crit > 0 && crit < 200000)
                    ts->crit_c = (double)crit / 1000.0;

                if (ts->temp_c > s->temp_max_c) {
                    s->temp_max_c = ts->temp_c;
                    snprintf(s->temp_max_src, sizeof(s->temp_max_src), "%s", ts->label);
                }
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

    /* Fallback to thermal_zone* if no hwmon temperatures were found */
    if (s->temp_count == 0) {
        d = opendir("/sys/class/thermal");
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL && s->temp_count < DIAG_MAX_TEMPS) {
                if (strncmp(de->d_name, "thermal_zone", 12) != 0) continue;
                char p[320], ztype[32] = "";
                long long mc = 0;
                snprintf(p, sizeof(p), "/sys/class/thermal/%.64s/temp", de->d_name);
                if (read_file_ll(p, &mc) < 0 || mc < -40000 || mc > 200000) continue;
                snprintf(p, sizeof(p), "/sys/class/thermal/%.64s/type", de->d_name);
                if (read_file_str(p, ztype, sizeof(ztype)) < 0)
                    snprintf(ztype, sizeof(ztype), "%.31s", de->d_name);

                temp_sensor_t *ts = &s->temps[s->temp_count++];
                snprintf(ts->label, sizeof(ts->label), "%s", ztype);
                ts->temp_c = (double)mc / 1000.0;
                ts->crit_c = 0.0;
                if (ts->temp_c > s->temp_max_c) {
                    s->temp_max_c = ts->temp_c;
                    snprintf(s->temp_max_src, sizeof(s->temp_max_src), "%s", ts->label);
                }
            }
            closedir(d);
        }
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

/* ── Main collector orchestrator ───────────────────────────────────────────── */

int diag_collect(diag_snap_t *s, const diag_conf_t *c, int sample_ms, int want_procs) {
    memset(s, 0, sizeof(*s));
    s->rapl_power_w = -1.0;
    s->power_total_w = -1.0;
    s->temp_max_c = -999.0;
    s->ac_present = -1;
    s->ntp_synced = -1;

    cpu_ticks_t ct0 = {0}, ct1 = {0};
    uint64_t rapl0 = 0, rapl1 = 0;
    int has_ct0 = 0, has_rapl0 = 0;
    pid_sample_t *p0 = NULL, *p1 = NULL;
    size_t n0 = 0, n1 = 0;

    struct timespec ts0 = {0}, ts1 = {0};
    if (sample_ms > 0) {
        clock_gettime(CLOCK_MONOTONIC, &ts0);
        has_ct0 = (read_cpu_ticks(&ct0) == 0);
        has_rapl0 = (read_rapl_uj(&rapl0) == 0);
        if (want_procs) n0 = scan_all_procs(&p0);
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

        if (has_ct0 && read_cpu_ticks(&ct1) == 0 && ct1.total > ct0.total) {
            uint64_t dt = ct1.total - ct0.total;
            uint64_t di = (ct1.idle >= ct0.idle) ? (ct1.idle - ct0.idle) : 0;
            uint64_t dw = (ct1.iowait >= ct0.iowait) ? (ct1.iowait - ct0.iowait) : 0;
            s->cpu_pct = 100.0 * (double)(dt - di) / (double)dt;
            s->cpu_iowait_pct = 100.0 * (double)dw / (double)dt;
            s->cpu_sampled = 1;
        }
        if (has_rapl0 && read_rapl_uj(&rapl1) == 0 && dt_sec > 0.01 && rapl1 >= rapl0) {
            s->rapl_power_w = ((double)(rapl1 - rapl0) / 1e6) / dt_sec;
        }
    }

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

    /* 5. Thermal */
    if (s->temp_count > 0) {
        if (s->temp_max_c >= (double)c->temp_crit_c) {
            snprintf(msg, sizeof(msg), "temperatura critica %.1fC (%s)", s->temp_max_c, s->temp_max_src);
            add_issue(s, &s->sev_thermal, "thermal", SEV_FAIL, msg);
        } else if (s->temp_max_c >= (double)c->temp_warn_c) {
            snprintf(msg, sizeof(msg), "temperatura alta %.1fC (%s)", s->temp_max_c, s->temp_max_src);
            add_issue(s, &s->sev_thermal, "thermal", SEV_WARN, msg);
        }
    }

    /* 6. Fans */
    if (c->expect_fans_min > 0 && s->fan_count < c->expect_fans_min) {
        snprintf(msg, sizeof(msg), "ventiladores detectados=%d < esperado=%d", s->fan_count, c->expect_fans_min);
        add_issue(s, &s->sev_fan, "fan", SEV_FAIL, msg);
    }
    if (s->fan_count > 0 && s->fan_max_rpm == 0 && s->temp_max_c >= 65.0) {
        snprintf(msg, sizeof(msg), "ventiladores a 0 RPM con temperatura %.1fC", s->temp_max_c);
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
}

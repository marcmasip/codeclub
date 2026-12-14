#include "diag.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static const char *sev_str(diag_sev_t s) {
    switch (s) {
        case SEV_OK:   return "OK";
        case SEV_WARN: return "WARN";
        case SEV_FAIL: return "FAIL";
    }
    return "?";
}

static const char *sev_lower(diag_sev_t s) {
    switch (s) {
        case SEV_OK:   return "ok";
        case SEV_WARN: return "warn";
        case SEV_FAIL: return "fail";
    }
    return "unknown";
}

static const char *sev_badge(diag_sev_t s, int color) {
    if (!color) {
        switch (s) {
            case SEV_OK:   return "[ OK ]";
            case SEV_WARN: return "[WARN]";
            case SEV_FAIL: return "[FAIL]";
        }
        return "[ ?? ]";
    }
    switch (s) {
        case SEV_OK:   return "\033[32m[ OK ]\033[0m";
        case SEV_WARN: return "\033[33m[WARN]\033[0m";
        case SEV_FAIL: return "\033[31m[FAIL]\033[0m";
    }
    return "[ ?? ]";
}

static void fmt_uptime(double sec, char *buf, size_t sz) {
    long total = (long)sec;
    long d = total / 86400;
    long h = (total % 86400) / 3600;
    long m = (total % 3600) / 60;
    if (d > 0) snprintf(buf, sz, "%ldd %ldh %ldm", d, h, m);
    else if (h > 0) snprintf(buf, sz, "%ldh %ldm", h, m);
    else snprintf(buf, sz, "%ldm %lds", m, total % 60);
}

const char *diag_temp_kind_str(temp_kind_t k) {
    switch (k) {
        case TEMP_KIND_CPU:   return "cpu";
        case TEMP_KIND_GPU:   return "gpu";
        case TEMP_KIND_DISK:  return "disk";
        case TEMP_KIND_BOARD: return "sys";
        default:              return "oth";
    }
}

static void fmt_rate_kbps(double kbps, char *buf, size_t sz) {
    if (kbps >= 1024.0 * 1024.0)
        snprintf(buf, sz, "%.1fG/s", kbps / (1024.0 * 1024.0));
    else if (kbps >= 1024.0)
        snprintf(buf, sz, "%.1fM/s", kbps / 1024.0);
    else if (kbps >= 10.0)
        snprintf(buf, sz, "%.0fK/s", kbps);
    else if (kbps > 0.05)
        snprintf(buf, sz, "%.1fK/s", kbps);
    else
        snprintf(buf, sz, "0K/s");
}

static void fmt_mb_compact(long mb, char *buf, size_t sz) {
    if (mb < 0) { snprintf(buf, sz, "n/a"); return; }
    if (mb >= 10240) snprintf(buf, sz, "%.1fG", (double)mb / 1024.0);
    else if (mb >= 1024) snprintf(buf, sz, "%.2fG", (double)mb / 1024.0);
    else snprintf(buf, sz, "%ldM", mb);
}

static void print_safe_env_val(const char *s) {
    if (!s || !s[0]) { printf("none"); return; }
    for (const char *p = s; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (isalnum(ch) || ch == '.' || ch == '_' || ch == '-' || ch == '/' || ch == ':' || ch == ',')
            putchar(ch);
        else
            putchar('_');
    }
}

/* ── Human readable report ─────────────────────────────────────────────────── */

void diag_print_human(const diag_snap_t *s, int color) {
    const char *b_on  = color ? "\033[1m" : "";
    const char *dim   = color ? "\033[2m" : "";
    const char *rst   = color ? "\033[0m" : "";

    char up[32];
    fmt_uptime(s->uptime_sec, up, sizeof(up));

    printf("%s %s%s (%s)%s  kernel=%s (%s)  up=%s  load=%.2f %.2f %.2f\n",
           sev_badge(s->overall, color), b_on, s->hostname, s->role, rst,
           s->kernel, s->arch, up, s->load1, s->load5, s->load15);

    /* Kernel */
    printf("  %s %-8s cgroup2=%s  tainted=%d  dmesg_errs=%s",
           sev_badge(s->sev_kernel, color), "kernel",
           s->cgroup2 ? "yes" : "no", s->tainted,
           s->dmesg_checked ? "" : "n/a");
    if (s->dmesg_checked) printf("%d", s->dmesg_err_count);
    printf("\n");

    /* CPU */
    printf("  %s %-8s %d/%d cores  drv=%s  gov=%s",
           sev_badge(s->sev_cpu, color), "cpu",
           s->cpus_online, s->cpus_present,
           s->cpu_driver[0] ? s->cpu_driver : "none",
           s->cpu_governor[0] ? s->cpu_governor : "none");
    if (s->cpu_freq_max_mhz > 0)
        printf("  freq=%d..%dMHz", s->cpu_freq_min_mhz, s->cpu_freq_max_mhz);
    if (s->cpu_sampled) {
        printf("  use=%.1f%%", s->cpu_pct);
        if (s->kpi_1m_valid) printf("(1m=%.1f%%)", s->cpu_1m_pct);
        printf(" iow=%.1f%%", s->cpu_iowait_pct);
    }
    if (s->cpu_throttle_count > 0)
        printf("  throttle=%llu", (unsigned long long)s->cpu_throttle_count);
    printf("\n");

    /* Memory & PSI */
    printf("  %s %-8s avail=%ld/%ldMB (%d%%)",
           sev_badge(s->sev_mem, color), "mem",
           s->mem_avail_mb, s->mem_total_mb, s->mem_avail_pct);
    if (s->swap_total_mb > 0)
        printf("  swap=%ld/%ldMB", s->swap_used_mb, s->swap_total_mb);
    if (s->oom_kills > 0)
        printf("  oom=%llu", (unsigned long long)s->oom_kills);
    if (s->psi_avail)
        printf("  psi=%.1f/%.1f/%.1f%%", s->psi_cpu_avg10, s->psi_mem_avg10, s->psi_io_avg10);
    printf("\n");

    /* Power / Energy */
    printf("  %s %-8s ", sev_badge(s->sev_power, color), "power");
    if (s->ac_present >= 0) printf("ac=%s", s->ac_present ? "online" : "offline");
    else printf("ac=n/a");
    if (s->bat_count > 0) {
        for (int i = 0; i < s->bat_count; i++) {
            const bat_info_t *b = &s->bats[i];
            printf("  %s=%d%%(%s", b->name, b->capacity_pct, b->status[0] ? b->status : "?");
            if (b->health_pct >= 0) printf(",hlth=%d%%", b->health_pct);
            printf(")");
        }
    }
    if (s->power_total_w >= 0.0)
        printf("  draw=%.1fW%s", s->power_total_w, (s->bat_count == 0 && s->rapl_power_w >= 0.0) ? "(rapl)" : "");
    printf("\n");

    /* Thermal */
    printf("  %s %-8s ", sev_badge(s->sev_thermal, color), "thermal");
    if (s->temp_count > 0 && s->temp_primary_c > -99.0) {
        printf("%s=%.1fC (%s)", diag_temp_kind_str(s->temp_primary_kind),
               s->temp_primary_c, s->temp_primary_src);
        if (s->temp_gpu_c > -99.0 && strcmp(s->temp_gpu_src, s->temp_primary_src) != 0)
            printf("  gpu=%.0fC", s->temp_gpu_c);
        if (s->temp_disk_c > -99.0 && strcmp(s->temp_disk_src, s->temp_primary_src) != 0)
            printf("  nvme=%.0fC", s->temp_disk_c);
        if (s->temp_max_c > s->temp_primary_c + 1.0 &&
            strcmp(s->temp_max_src, s->temp_primary_src) != 0 &&
            strcmp(s->temp_max_src, s->temp_disk_src) != 0 &&
            strcmp(s->temp_max_src, s->temp_gpu_src) != 0)
            printf("  max=%.0fC(%s)", s->temp_max_c, s->temp_max_src);
        printf("  [%d sensores: --sensors]", s->temp_count);
    } else {
        printf("sin sensores hwmon/thermal");
    }
    printf("\n");

    /* Fans (show active spinning fans first) */
    printf("  %s %-8s ", sev_badge(s->sev_fan, color), "fan");
    if (s->fan_count > 0) {
        int shown = 0, active = 0;
        for (int i = 0; i < s->fan_count; i++) if (s->fans[i].rpm > 0) active++;
        for (int i = 0; i < s->fan_count && shown < 4; i++) {
            if (active > 0 && s->fans[i].rpm == 0) continue;
            if (shown > 0) printf("  ");
            printf("%s=%dRPM", s->fans[i].label, s->fans[i].rpm);
            if (s->fans[i].pwm_pct >= 0) printf("(%d%%)", s->fans[i].pwm_pct);
            shown++;
        }
        if (active > 4) printf(" (+%d)", active - 4);
        else if (active < s->fan_count) printf(" (%d/%d activos)", active, s->fan_count);
    } else {
        printf("sin ventiladores reportados");
    }
    printf("\n");

    /* Clock */
    printf("  %s %-8s src=%s  rtc=%s  ntp=%s",
           sev_badge(s->sev_clock, color), "clock",
           s->clocksource[0] ? s->clocksource : "none",
           s->rtc_present ? "yes" : "no",
           s->ntp_synced == 1 ? "synced" : (s->ntp_synced == 0 ? "unsync" : "n/a"));
    if (s->ntp_synced == 1) printf(" (off=%.2fms)", s->ntp_offset_ms);
    printf("  now=%s\n", s->now_iso);

    /* GPU */
    printf("  %s %-8s ", sev_badge(s->sev_gpu, color), "gpu");
    if (s->gpu_count > 0) {
        for (int i = 0; i < s->gpu_count; i++) {
            const gpu_info_t *g = &s->gpus[i];
            if (i > 0) printf("  |  ");
            printf("%s:%s", g->card, g->driver[0] ? g->driver : "none");
            if (g->busy_pct >= 0) printf(" busy=%d%%", g->busy_pct);
            if (g->freq_mhz >= 0) printf(" %dMHz", g->freq_mhz);
            if (g->vram_total_mb > 0) printf(" vram=%ld/%ldMB", g->vram_used_mb, g->vram_total_mb);
            if (g->temp_c > -99.0) printf(" %.0fC", g->temp_c);
            if (g->power_w >= 0.0) printf(" %.1fW", g->power_w);
        }
        printf("  renderD=%d", s->gpu_render_nodes);
    } else {
        printf("sin dispositivos DRM");
    }
    printf("\n");

    /* Disk & Block I/O */
    printf("  %s %-8s ", sev_badge(s->sev_disk, color), "disk");
    if (s->disk_count > 0) {
        for (int i = 0; i < s->disk_count && i < 4; i++) {
            const disk_info_t *dk = &s->disks[i];
            if (i > 0) printf("  ");
            printf("%s=%ldMB(%d%%%s)", dk->path, dk->free_mb, dk->free_pct,
                   dk->read_only ? ",RO!" : "");
        }
    } else {
        printf("n/a");
    }
    if (s->io_sampled) {
        char rb[16], wb[16];
        fmt_rate_kbps(s->io_read_kbps, rb, sizeof(rb));
        fmt_rate_kbps(s->io_write_kbps, wb, sizeof(wb));
        printf("  io=%.0f%%(1m=%.0f%% R:%s W:%s)  agg=%.0f%%",
               s->io_util_pct, s->io_1m_util_pct, rb, wb, s->agg_live_pct);
    }
    printf("\n");

    /* Net */
    printf("  %s %-8s ", sev_badge(s->sev_net, color), "net");
    if (s->net_count > 0) {
        for (int i = 0; i < s->net_count && i < 4; i++) {
            const net_info_t *ni = &s->nets[i];
            if (i > 0) printf("  ");
            printf("%s=%s", ni->name, ni->operstate);
            if (ni->speed_mbps > 0) printf("(%dM)", ni->speed_mbps);
            if (ni->rx_errors + ni->tx_errors > 0)
                printf("[err=%llu/%llu]", (unsigned long long)ni->rx_errors,
                       (unsigned long long)ni->tx_errors);
        }
    } else {
        printf("sin interfaces");
    }
    printf("\n");

    /* Procs & FDs & cgroups */
    printf("  %s %-8s tasks=%d (R=%d D=%d Z=%d)  fds=%llu/%llu  cgroups=%d\n",
           sev_badge(s->sev_proc, color), "proc",
           s->procs_total, s->procs_running, s->procs_dstate, s->procs_zombie,
           (unsigned long long)s->fd_open, (unsigned long long)s->fd_max,
           s->svc_count);

    /* PR-200 Projects summary */
    if (s->proj_count > 0) {
        int n_up = 0, n_fail = 0;
        for (int i = 0; i < s->proj_count; i++) {
            if (strcmp(s->projs[i].state, "up") == 0) n_up++;
            else if (strcmp(s->projs[i].state, "failed") == 0) n_fail++;
        }
        printf("  %s %-8s total=%d (up=%d fail=%d)  ",
               sev_badge(s->sev_proj, color), "projects", s->proj_count, n_up, n_fail);
        for (int i = 0; i < s->proj_count && i < 4; i++) {
            const proj_kpi_t *pr = &s->projs[i];
            char iob[16];
            fmt_rate_kbps(pr->io_kbps, iob, sizeof(iob));
            if (i > 0) printf("  ");
            printf("%s[%s cpu=%.0f%% io=%s]", pr->name, pr->state, pr->cpu_pct, iob);
        }
        if (s->proj_count > 4) printf(" (+%d: --projects)", s->proj_count - 4);
        printf("\n");
    }

    /* Issues list */
    if (s->issue_count > 0) {
        printf("\n  %sHallazgos (%d):%s\n", b_on, s->issue_count, rst);
        for (int i = 0; i < s->issue_count; i++) {
            printf("    %s %-8s %s\n",
                   sev_badge(s->issues[i].sev, color),
                   s->issues[i].area, s->issues[i].msg);
        }
    }

    if (s->dmesg_sample_count > 0) {
        printf("\n  %sUltimos errores dmesg (%d total):%s\n", dim, s->dmesg_err_count, rst);
        for (int i = 0; i < s->dmesg_sample_count; i++)
            printf("    %s%s%s\n", dim, s->dmesg_samples[i], rst);
    }
}

/* ── KEY=VALUE env format (/run/club/diag.env) ─────────────────────────────── */

void diag_print_env(const diag_snap_t *s) {
    printf("HOST=");          print_safe_env_val(s->hostname); putchar('\n');
    printf("ROLE=");          print_safe_env_val(s->role); putchar('\n');
    printf("KERNEL=");        print_safe_env_val(s->kernel); putchar('\n');
    printf("ARCH=");          print_safe_env_val(s->arch); putchar('\n');
    printf("CPUS=%d\n", s->cpus_present);
    printf("CPU_ONLINE=%d\n", s->cpus_online);
    printf("CPU_DRIVER=");    print_safe_env_val(s->cpu_driver); putchar('\n');
    printf("CPU_GOV=");       print_safe_env_val(s->cpu_governor); putchar('\n');
    printf("CPU_FREQ_MHZ=%d\n", s->cpu_freq_avg_mhz);
    printf("CPU_THROTTLE=%llu\n", (unsigned long long)s->cpu_throttle_count);
    printf("RAM_TOTAL_MB=%ld\n", s->mem_total_mb);
    printf("RAM_AVAIL_MB=%ld\n", s->mem_avail_mb);
    printf("RAM_AVAIL_PCT=%d\n", s->mem_avail_pct);
    printf("SWAP_USED_MB=%ld\n", s->swap_used_mb);
    printf("OOM_KILLS=%llu\n", (unsigned long long)s->oom_kills);

    long root_free_mb = 0;
    int root_free_pct = 0;
    for (int i = 0; i < s->disk_count; i++) {
        if (strcmp(s->disks[i].path, "/") == 0) {
            root_free_mb = s->disks[i].free_mb;
            root_free_pct = s->disks[i].free_pct;
            break;
        }
    }
    printf("ROOT_FREE_MB=%ld\n", root_free_mb);
    printf("ROOT_FREE_PCT=%d\n", root_free_pct);
    printf("RO_FS=%d\n", s->ro_fs_count);
    printf("CGROUP2=%s\n", s->cgroup2 ? "yes" : "no");
    printf("CLOCKSOURCE=");   print_safe_env_val(s->clocksource); putchar('\n');
    printf("RTC=%s\n", s->rtc_present ? "yes" : "no");
    printf("NTP_SYNC=%s\n", s->ntp_synced == 1 ? "yes" : (s->ntp_synced == 0 ? "no" : "na"));
    printf("GPU_DRIVER=");    print_safe_env_val(s->gpu_count > 0 ? s->gpus[0].driver : "none"); putchar('\n');
    printf("GPU_RENDER=%d\n", s->gpu_render_nodes);

    if (s->temp_count > 0 && s->temp_primary_c > -99.0) {
        printf("TEMP_PRIMARY_C=%.1f\n", s->temp_primary_c);
        printf("TEMP_PRIMARY_SRC="); print_safe_env_val(s->temp_primary_src); putchar('\n');
        printf("TEMP_PRIMARY_KIND=%s\n", diag_temp_kind_str(s->temp_primary_kind));
        printf("TEMP_MAX_C=%.1f\n", s->temp_max_c);
        printf("TEMP_MAX_SRC="); print_safe_env_val(s->temp_max_src); putchar('\n');
        if (s->temp_cpu_c > -99.0) {
            printf("TEMP_CPU_C=%.1f\n", s->temp_cpu_c);
            printf("TEMP_CPU_SRC="); print_safe_env_val(s->temp_cpu_src); putchar('\n');
        }
        if (s->temp_gpu_c > -99.0) printf("TEMP_GPU_C=%.1f\n", s->temp_gpu_c);
        if (s->temp_disk_c > -99.0) printf("TEMP_DISK_C=%.1f\n", s->temp_disk_c);

        /* Compact pipe-separated sensor list for club-term selector (top 12 by priority/temp) */
        printf("TEMP_SENSORS=");
        int emitted = 0;
        for (int i = 0; i < s->temp_count && emitted < 12; i++) {
            const temp_sensor_t *ts = &s->temps[i];
            if (emitted > 0) putchar('|');
            print_safe_env_val(ts->label);
            printf(",%s,%.1f", diag_temp_kind_str(ts->kind), ts->temp_c);
            emitted++;
        }
        putchar('\n');
    } else {
        printf("TEMP_PRIMARY_C=na\n");
        printf("TEMP_MAX_C=na\n");
    }
    printf("CPU_PCT=%.1f\n", s->cpu_sampled ? s->cpu_pct : -1.0);
    printf("CPU_IOW_PCT=%.1f\n", s->cpu_sampled ? s->cpu_iowait_pct : -1.0);
    printf("CPU_1M_PCT=%.1f\n", s->kpi_1m_valid ? s->cpu_1m_pct : -1.0);
    printf("IO_READ_KBPS=%.1f\n", s->io_sampled ? s->io_read_kbps : -1.0);
    printf("IO_WRITE_KBPS=%.1f\n", s->io_sampled ? s->io_write_kbps : -1.0);
    printf("IO_UTIL_PCT=%.1f\n", s->io_sampled ? s->io_util_pct : -1.0);
    printf("IO_1M_UTIL_PCT=%.1f\n", s->kpi_1m_valid ? s->io_1m_util_pct : -1.0);
    printf("IO_1M_KBPS=%.1f\n", s->kpi_1m_valid ? s->io_1m_kbps : -1.0);
    printf("AGG_LIVE_PCT=%.1f\n", (s->cpu_sampled || s->io_sampled) ? s->agg_live_pct : -1.0);
    printf("AGG_1M_PCT=%.1f\n", s->kpi_1m_valid ? s->agg_1m_pct : -1.0);

    int p_up = 0, p_fail = 0;
    for (int i = 0; i < s->proj_count; i++) {
        if (strcmp(s->projs[i].state, "up") == 0) p_up++;
        else if (strcmp(s->projs[i].state, "failed") == 0) p_fail++;
    }
    printf("PROJ_COUNT=%d\n", s->proj_count);
    printf("PROJ_UP=%d\n", p_up);
    printf("PROJ_FAIL=%d\n", p_fail);
    for (int i = 0; i < s->proj_count && i < 12; i++) {
        const proj_kpi_t *pr = &s->projs[i];
        printf("PROJ_%d=", i);
        print_safe_env_val(pr->name);
        printf("|%s|%d|%d|%.1f|%.1f|%.1f|%.1f|%lu|%ld|%ld|%d|%llu|%llu\n",
               pr->state, pr->containers, pr->pids,
               pr->cpu_pct, pr->cpu_1m_pct,
               pr->io_kbps, pr->io_1m_kbps,
               (unsigned long)(pr->mem_kb / 1024ULL),
               pr->disk_used_mb, pr->disk_avail_mb, pr->disk_used_pct,
               (unsigned long long)pr->cpu_usec,
               (unsigned long long)(pr->io_rbytes + pr->io_wbytes));
    }
    printf("FANS=%d\n", s->fan_count);
    printf("FAN_MAX_RPM=%d\n", s->fan_max_rpm);
    printf("POWER_AC=%s\n", s->ac_present == 1 ? "online" : (s->ac_present == 0 ? "offline" : "na"));
    if (s->bat_count > 0) {
        printf("BAT_PCT=%d\n", s->bats[0].capacity_pct);
        printf("BAT_STATUS="); print_safe_env_val(s->bats[0].status); putchar('\n');
    } else {
        printf("BAT_PCT=na\n");
    }
    if (s->power_total_w >= 0.0) printf("POWER_W=%.1f\n", s->power_total_w);
    else printf("POWER_W=na\n");

    if (s->psi_avail) {
        printf("PSI_CPU=%.1f\n", s->psi_cpu_avg10);
        printf("PSI_MEM=%.1f\n", s->psi_mem_avg10);
        printf("PSI_IO=%.1f\n", s->psi_io_avg10);
    }
    printf("TAINT=%d\n", s->tainted);
    printf("DMESG_ERRS=%d\n", s->dmesg_checked ? s->dmesg_err_count : -1);
    printf("PROCS_Z=%d\n", s->procs_zombie);
    printf("PROCS_D=%d\n", s->procs_dstate);
    printf("DIAG_STATUS=%s\n", sev_lower(s->overall));
    printf("DIAG_ISSUES=%d\n", s->issue_count);
    printf("PREFLIGHT=%s\n", sev_lower(s->overall));
}

/* -- Compact snapshot for error reports -- */

void diag_print_compact(const diag_snap_t *s) {
    printf("status=%s kernel=%s load=%.2f,%.2f,%.2f taint=%d dmesg_errs=%d\n",
           sev_str(s->overall), s->kernel, s->load1, s->load5, s->load15,
           s->tainted, s->dmesg_checked ? s->dmesg_err_count : -1);
    printf("cpu=%d/%d drv=%s gov=%s", s->cpus_online, s->cpus_present,
           s->cpu_driver[0] ? s->cpu_driver : "none",
           s->cpu_governor[0] ? s->cpu_governor : "none");
    if (s->cpu_sampled) printf(" use=%.1f%% iow=%.1f%%", s->cpu_pct, s->cpu_iowait_pct);
    printf("  mem=%ld/%ldMB(%d%%) swap=%ldMB oom=%llu\n",
           s->mem_avail_mb, s->mem_total_mb, s->mem_avail_pct,
           s->swap_used_mb, (unsigned long long)s->oom_kills);

    printf("temp=");
    if (s->temp_count > 0 && s->temp_primary_c > -99.0)
        printf("%.1fC(%s)", s->temp_primary_c, s->temp_primary_src);
    else printf("na");
    printf("  fan=%d(%dRPM)  pwr=", s->fan_count, s->fan_max_rpm);
    if (s->power_total_w >= 0.0) printf("%.1fW", s->power_total_w);
    else printf("na");
    if (s->psi_avail)
        printf("  psi=%.1f/%.1f/%.1f", s->psi_cpu_avg10, s->psi_mem_avg10, s->psi_io_avg10);
    printf("  tasks=%d(D=%d,Z=%d)\n", s->procs_total, s->procs_dstate, s->procs_zombie);

    for (int i = 0; i < s->disk_count && i < 4; i++) {
        printf("%sdisk[%s]=%ldMB(%d%%%s)", i ? " " : "",
               s->disks[i].path, s->disks[i].free_mb, s->disks[i].free_pct,
               s->disks[i].read_only ? ",RO" : "");
    }
    if (s->disk_count > 0) putchar('\n');

    for (int i = 0; i < s->issue_count && i < 6; i++) {
        printf("issue[%s/%s]: %s\n", sev_str(s->issues[i].sev),
               s->issues[i].area, s->issues[i].msg);
    }
}

/* ── Single-line logfmt for /var/log/club/metrics.log ──────────────────────── */

void diag_print_log(const diag_snap_t *s) {
    uint64_t rx_err = 0, tx_err = 0;
    for (int i = 0; i < s->net_count; i++) {
        rx_err += s->nets[i].rx_errors;
        tx_err += s->nets[i].tx_errors;
    }
    int root_pct = -1;
    for (int i = 0; i < s->disk_count; i++) {
        if (strcmp(s->disks[i].path, "/") == 0) { root_pct = s->disks[i].free_pct; break; }
    }

    printf("ts=%s epoch=%lld st=%s", s->now_iso, (long long)s->now_epoch, sev_lower(s->overall));
    if (s->cpu_sampled)
        printf(" cpu=%.1f iow=%.1f", s->cpu_pct, s->cpu_iowait_pct);
    else
        printf(" cpu=-1 iow=-1");
    printf(" load=%.2f mem_av=%d mem_mb=%ld swap_mb=%ld",
           s->load1, s->mem_avail_pct, s->mem_avail_mb, s->swap_used_mb);

    if (s->psi_avail)
        printf(" psi_c=%.1f psi_m=%.1f psi_i=%.1f", s->psi_cpu_avg10, s->psi_mem_avg10, s->psi_io_avg10);
    else
        printf(" psi_c=-1 psi_m=-1 psi_i=-1");

    if (s->temp_count > 0 && s->temp_primary_c > -99.0) printf(" temp=%.1f", s->temp_primary_c);
    else printf(" temp=-1");

    printf(" fan=%d", s->fan_max_rpm);

    if (s->power_total_w >= 0.0) printf(" pwr=%.1f", s->power_total_w);
    else printf(" pwr=-1");

    if (s->bat_count > 0) printf(" bat=%d", s->bats[0].capacity_pct);
    else printf(" bat=-1");

    if (s->gpu_count > 0 && s->gpus[0].busy_pct >= 0) printf(" gpu=%d", s->gpus[0].busy_pct);
    else printf(" gpu=-1");

    if (s->io_sampled)
        printf(" io_u=%.1f io_kb=%.1f agg=%.1f", s->io_util_pct, s->io_read_kbps + s->io_write_kbps, s->agg_live_pct);
    else
        printf(" io_u=-1 io_kb=-1 agg=-1");

    printf(" root=%d projs=%d rx_err=%llu tx_err=%llu oom=%llu dmesg=%d z=%d d=%d\n",
           root_pct, s->proj_count, (unsigned long long)rx_err, (unsigned long long)tx_err,
           (unsigned long long)s->oom_kills, s->dmesg_checked ? s->dmesg_err_count : -1,
           s->procs_zombie, s->procs_dstate);
}

/* ── Top & PR-200 cgroup2 view ─────────────────────────────────────────────── */

void diag_print_top(const diag_snap_t *s, int color) {
    const char *b_on = color ? "\033[1m" : "";
    const char *dim  = color ? "\033[2m" : "";
    const char *rst  = color ? "\033[0m" : "";

    printf("%s %s%s%s  %s  load=%.2f %.2f %.2f",
           sev_badge(s->overall, color), b_on, s->hostname, rst, s->now_iso,
           s->load1, s->load5, s->load15);
    if (s->cpu_sampled)
        printf("  cpu=%.1f%%(iow=%.1f%%)", s->cpu_pct, s->cpu_iowait_pct);
    printf("  mem=%ld/%ldMB(%d%%)", s->mem_avail_mb, s->mem_total_mb, s->mem_avail_pct);
    if (s->temp_count > 0 && s->temp_primary_c > -99.0)
        printf("  temp=%.0fC(%s)", s->temp_primary_c, diag_temp_kind_str(s->temp_primary_kind));
    if (s->io_sampled)
        printf("  io=%.0f%%", s->io_util_pct);
    if (s->fan_max_rpm >= 0) printf("  fan=%dRPM", s->fan_max_rpm);
    if (s->power_total_w >= 0.0) printf("  pwr=%.1fW", s->power_total_w);
    printf("\n");

    if (s->psi_avail) {
        printf("  %sPSI(10s): cpu=%.1f%%  mem=%.1f%% (full=%.1f%%)  io=%.1f%% (full=%.1f%%)  tasks=%d (R=%d D=%d Z=%d)%s\n",
               dim, s->psi_cpu_avg10, s->psi_mem_avg10, s->psi_mem_full10,
               s->psi_io_avg10, s->psi_io_full10,
               s->procs_total, s->procs_running, s->procs_dstate, s->procs_zombie, rst);
    }

    if (s->proj_count > 0) {
        printf("\n  %sProyectos PR-200 (live / 1m):%s\n", b_on, rst);
        printf("  %-18s %-8s %3s %12s %16s %8s %11s\n",
               "PROYECTO", "ESTADO", "CTR", "CPU live/1m", "I/O live/1m", "RAM", "DISCO");
        for (int i = 0; i < s->proj_count; i++) {
            const proj_kpi_t *pr = &s->projs[i];
            char iol[16], io1[16], dsk[16];
            fmt_rate_kbps(pr->io_kbps, iol, sizeof(iol));
            fmt_rate_kbps(pr->io_1m_kbps, io1, sizeof(io1));
            fmt_mb_compact(pr->disk_used_mb, dsk, sizeof(dsk));
            printf("  %-18.18s %-8.8s %3d %5.1f%%/%4.1f%% %7s/%-7s %6.0fMB %6s",
                   pr->name, pr->state, pr->containers,
                   pr->cpu_pct, pr->cpu_1m_pct, iol, io1,
                   (double)pr->mem_kb / 1024.0, dsk);
            if (pr->disk_used_pct >= 0) printf("(%2d%%)", pr->disk_used_pct);
            putchar('\n');
        }
    }

    if (s->svc_count > 0) {
        printf("\n  %sServicios PR-200 (cgroup2 /sys/fs/cgroup/club/):%s\n", b_on, rst);
        printf("  %-20s %-10s %5s %9s %9s %9s %4s\n",
               "SERVICIO", "ESTADO", "PIDS", "RAM", "PEAK", "CPU(s)", "OOM");
        for (int i = 0; i < s->svc_count; i++) {
            const svc_cgroup_t *sv = &s->svcs[i];
            printf("  %-20s %-10s %5d %7.1fMB %7.1fMB %9.1f %4llu\n",
                   sv->name, sv->state, sv->pids,
                   (double)sv->mem_cur_kb / 1024.0,
                   (double)sv->mem_peak_kb / 1024.0,
                   (double)sv->cpu_usec / 1e6,
                   (unsigned long long)sv->oom_kills);
        }
    }

    printf("\n  %sTop CPU:%s                                   %sTop RAM:%s\n", b_on, rst, b_on, rst);
    printf("  %-7s %-16s %6s %8s    %-7s %-16s %8s %6s\n",
           "PID", "COMM", "CPU%", "RSS", "PID", "COMM", "RSS", "CPU%");
    int rows = (s->top_cpu_count > s->top_mem_count) ? s->top_cpu_count : s->top_mem_count;
    for (int i = 0; i < rows; i++) {
        if (i < s->top_cpu_count) {
            const proc_entry_t *p = &s->top_cpu[i];
            printf("  %-7d %-16.16s %5.1f%% %6.1fMB", p->pid, p->comm, p->cpu_pct, (double)p->rss_kb / 1024.0);
        } else {
            printf("  %-40s", "");
        }
        printf("    ");
        if (i < s->top_mem_count) {
            const proc_entry_t *p = &s->top_mem[i];
            printf("%-7d %-16.16s %6.1fMB %5.1f%%", p->pid, p->comm, (double)p->rss_kb / 1024.0, p->cpu_pct);
        }
        putchar('\n');
    }

    if (s->bad_proc_count > 0) {
        printf("\n  %sProcesos en estado D / Z (%d):%s\n", b_on, s->bad_proc_count, rst);
        for (int i = 0; i < s->bad_proc_count; i++) {
            printf("    pid=%-7d state=%c comm=%s\n",
                   s->bad_procs[i].pid, s->bad_procs[i].state, s->bad_procs[i].comm);
        }
    }
}

/* ── Thermal sensors inventory (--sensors) ─────────────────────────────────── */

void diag_print_sensors(const diag_snap_t *s, int color) {
    const char *b_on = color ? "\033[1m" : "";
    const char *grn  = color ? "\033[32m" : "";
    const char *dim  = color ? "\033[2m" : "";
    const char *rst  = color ? "\033[0m" : "";

    printf("%s=== Sensores termicos detectados (%d) ===%s\n", b_on, s->temp_count, rst);
    if (s->temp_count == 0) {
        printf("  Sin sensores hwmon/thermal detectados.\n");
        return;
    }
    printf("  %-3s %-6s %-30s %8s %8s %5s\n", "SEL", "CLASE", "SENSOR", "TEMP", "CRIT", "PRIO");
    for (int i = 0; i < s->temp_count; i++) {
        const temp_sensor_t *ts = &s->temps[i];
        int is_pri = (strcmp(ts->label, s->temp_primary_src) == 0);
        printf("  %s%-3s%s %-6s %-30.30s %6.1f C ",
               is_pri ? grn : "", is_pri ? ">>>" : "", is_pri ? rst : "",
               diag_temp_kind_str(ts->kind), ts->label, ts->temp_c);
        if (ts->crit_c > 0.0) printf("%6.1f C ", ts->crit_c);
        else printf("     n/a ");
        printf("%5d\n", ts->priority);
    }
    printf("\n  %sPrimario activo: %s (%.1fC)%s\n",
           dim, s->temp_primary_src, s->temp_primary_c, rst);
    printf("  %sPara fijar otro sensor en /etc/club/local/diag.conf: TEMP_SENSOR=<nombre>%s\n",
           dim, rst);
}

/* ── PR-200 Projects & Global Aggregate KPI view (--projects) ──────────────── */

void diag_print_projects(const diag_snap_t *s, int color) {
    const char *b_on = color ? "\033[1m" : "";
    const char *dim  = color ? "\033[2m" : "";
    const char *rst  = color ? "\033[0m" : "";

    char rb[16], wb[16], io1[16];
    fmt_rate_kbps(s->io_read_kbps, rb, sizeof(rb));
    fmt_rate_kbps(s->io_write_kbps, wb, sizeof(wb));
    fmt_rate_kbps(s->io_1m_kbps, io1, sizeof(io1));

    printf("%s %s%s (%s)%s  PR-200 KPIs  %s\n",
           sev_badge(s->overall, color), b_on, s->hostname, s->role, rst, s->now_iso);
    printf("  %sGENERAL:%s  AGG=%.0f%%(1m=%.0f%%)  CPU=%.1f%%(1m=%.1f%% iow=%.1f%%)  I/O=%.0f%%(1m=%.0f%% R:%s W:%s 1m:%s)\n",
           b_on, rst,
           s->agg_live_pct, s->agg_1m_pct,
           s->cpu_pct, s->cpu_1m_pct, s->cpu_iowait_pct,
           s->io_util_pct, s->io_1m_util_pct, rb, wb, io1);

    printf("  %sMEM/DSK:%s  RAM=%ld/%ldMB(%d%% avail)",
           b_on, rst, s->mem_avail_mb, s->mem_total_mb, s->mem_avail_pct);
    for (int i = 0; i < s->disk_count && i < 3; i++) {
        printf("  %s=%ldMB(%d%% free)", s->disks[i].path, s->disks[i].free_mb, s->disks[i].free_pct);
    }
    if (s->temp_primary_c > -99.0)
        printf("  TMP=%.1fC(%s)", s->temp_primary_c, s->temp_primary_src);
    putchar('\n');

    printf("\n  %sProyectos PR-200 (%d):%s\n", b_on, s->proj_count, rst);
    if (s->proj_count == 0) {
        printf("  %sSin proyectos descubiertos (/home/*/checkout/*/prod.sh o /run/club/project/*.state)%s\n",
               dim, rst);
        return;
    }

    printf("  %-18s %-8s %3s %4s %13s %17s %8s %13s\n",
           "PROYECTO", "ESTADO", "CTR", "PIDS", "CPU live/1m", "I/O live/1m", "RAM", "DISCO");
    for (int i = 0; i < s->proj_count; i++) {
        const proj_kpi_t *pr = &s->projs[i];
        char iol[16], iom[16], dsk[16];
        fmt_rate_kbps(pr->io_kbps, iol, sizeof(iol));
        fmt_rate_kbps(pr->io_1m_kbps, iom, sizeof(iom));
        fmt_mb_compact(pr->disk_used_mb, dsk, sizeof(dsk));
        printf("  %-18.18s %-8.8s %3d %4d %5.1f%%/%5.1f%% %8s/%-8s %6.0fMB %7s",
               pr->name, pr->state, pr->containers, pr->pids,
               pr->cpu_pct, pr->cpu_1m_pct, iol, iom,
               (double)pr->mem_kb / 1024.0, dsk);
        if (pr->disk_used_pct >= 0) printf("(%2d%%)", pr->disk_used_pct);
        putchar('\n');
    }
}

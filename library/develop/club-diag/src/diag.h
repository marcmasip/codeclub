#ifndef CLUB_DIAG_H
#define CLUB_DIAG_H

#include <stdint.h>
#include <stddef.h>
#include <time.h>

#ifndef CLUB_DIAG_VERSION
#define CLUB_DIAG_VERSION "0.2.0"
#endif

#define DIAG_MAX_TEMPS   32
#define DIAG_MAX_FANS    16
#define DIAG_MAX_BATS    4
#define DIAG_MAX_GPUS    4
#define DIAG_MAX_DISKS   16
#define DIAG_MAX_NETS    16
#define DIAG_MAX_SVCS    64
#define DIAG_MAX_PROJS   24
#define DIAG_MAX_PROCS   16
#define DIAG_MAX_ISSUES  32
#define DIAG_MAX_DMESG   5

typedef enum {
    SEV_OK   = 0,
    SEV_WARN = 1,
    SEV_FAIL = 2
} diag_sev_t;

typedef enum {
    TEMP_KIND_OTHER = 0,
    TEMP_KIND_BOARD = 1,
    TEMP_KIND_DISK  = 2,
    TEMP_KIND_GPU   = 3,
    TEMP_KIND_CPU   = 4
} temp_kind_t;

typedef struct {
    /* Hardware / kernel contract expectations (empty or -1 = not enforced) */
    char expect_clocksource[32];
    char expect_cpu_driver[64];
    char expect_cpu_governor[64];
    char expect_gpu_driver[64];
    int  expect_fans_min;
    int  expect_battery;      /* -1 = ignore, 0 = none, 1 = required */
    int  expect_taint_max;    /* -1 = ignore, 0 = strictly untainted */
    int  expect_cgroup2;      /* -1 = ignore, 1 = required */
    int  expect_ntp_sync;     /* -1 = ignore, 1 = warn if unsynced */
    int  expect_year_min;     /* default 2025 */

    /* Thresholds */
    int    temp_warn_c;       /* default 80 */
    int    temp_crit_c;       /* default 92 */
    int    mem_warn_pct;      /* available RAM % warn, default 15 */
    int    mem_crit_pct;      /* available RAM % crit, default 5 */
    int    disk_warn_pct;     /* free disk % warn, default 15 */
    int    disk_crit_pct;     /* free disk % crit, default 5 */
    double psi_warn;          /* avg10 % warn, default 20.0 */
    double psi_crit;          /* avg10 % crit, default 50.0 */
    int    bat_warn_pct;      /* default 20 */
    int    bat_crit_pct;      /* default 10 */
    long   min_ram_mb;        /* preflight min total RAM MB */
    long   min_root_mb;       /* preflight min free / MB */

    char   disk_paths[256];   /* space-separated mount points, default "/" */
    char   net_iface[32];     /* optional preferred iface */
    char   temp_ignore[128];  /* pipe-separated substrings to ignore, default "AUXTIN" */
    char   temp_sensor[48];   /* preferred primary temp sensor ("auto" or substring) */
} diag_conf_t;

typedef struct {
    char        label[48];
    double      temp_c;
    double      crit_c;       /* <= 0 if unknown */
    temp_kind_t kind;
    int         priority;     /* higher = better primary CPU/SoC candidate */
} temp_sensor_t;

typedef struct {
    char label[48];
    int  rpm;
    int  pwm_pct;             /* -1 if unknown */
} fan_sensor_t;

typedef struct {
    char   name[32];
    char   status[24];
    int    capacity_pct;      /* -1 if unknown */
    int    health_pct;        /* -1 if unknown */
    double power_w;           /* < 0 if unknown */
} bat_info_t;

typedef struct {
    char   card[16];
    char   driver[32];
    int    busy_pct;          /* -1 if unknown */
    int    freq_mhz;          /* -1 if unknown */
    long   vram_used_mb;      /* -1 if unknown */
    long   vram_total_mb;     /* -1 if unknown */
    double temp_c;            /* < -99 if unknown */
    double power_w;           /* < 0 if unknown */
} gpu_info_t;

typedef struct {
    char   path[64];
    long   total_mb;
    long   free_mb;
    int    free_pct;
    int    inodes_free_pct;   /* -1 if unknown */
    int    read_only;
} disk_info_t;

typedef struct {
    char     name[32];
    char     operstate[16];
    int      carrier;         /* -1 unknown, 0 down, 1 up */
    int      speed_mbps;      /* -1 unknown */
    uint64_t rx_errors;
    uint64_t tx_errors;
    uint64_t rx_dropped;
    uint64_t tx_dropped;
} net_info_t;

typedef struct {
    char     name[48];
    int      pids;
    uint64_t mem_cur_kb;
    uint64_t mem_peak_kb;
    uint64_t cpu_usec;
    uint64_t oom_kills;
    char     state[16];       /* from /run/club/svc/<name>/state if present */
} svc_cgroup_t;

typedef struct {
    char     name[48];        /* project name (from /home/<proj> or /run/club/project) */
    char     state[16];       /* up, stopped, failed, unknown */
    int      containers;      /* running docker containers matched */
    int      pids;            /* total processes (containers + host UID) */
    uint64_t cpu_usec;        /* cumulative CPU microseconds */
    uint64_t io_rbytes;       /* cumulative read bytes */
    uint64_t io_wbytes;       /* cumulative write bytes */
    uint64_t mem_kb;          /* current RAM KB */
    long     disk_used_mb;    /* project dataset used MB (-1 if n/a) */
    long     disk_avail_mb;   /* project dataset avail MB (-1 if n/a) */
    int      disk_used_pct;   /* 0..100 (-1 if n/a) */
    int      live_valid;      /* 1 if live delta computed */
    double   cpu_pct;         /* live CPU % */
    double   io_kbps;         /* live R+W KB/s */
    int      m1_valid;        /* 1 if 1m EWMA available */
    double   cpu_1m_pct;      /* 1-minute EWMA CPU % */
    double   io_1m_kbps;      /* 1-minute EWMA IO KB/s */
} proj_kpi_t;

typedef struct {
    int      pid;
    char     state;
    char     comm[32];
    double   cpu_pct;
    uint64_t rss_kb;
} proc_entry_t;

typedef struct {
    diag_sev_t sev;
    char       area[16];
    char       msg[160];
} diag_issue_t;

typedef struct {
    /* Meta */
    time_t now_epoch;
    char   now_iso[32];
    char   hostname[64];
    char   role[32];
    char   kernel[64];
    char   arch[32];
    double uptime_sec;
    double load1, load5, load15;

    /* Kernel & dmesg */
    int  tainted;
    int  cgroup2;
    int  dmesg_checked;
    int  dmesg_err_count;
    int  dmesg_sample_count;
    char dmesg_samples[DIAG_MAX_DMESG][128];

    /* CPU */
    int    cpus_present;
    int    cpus_online;
    char   cpu_driver[48];
    char   cpu_governor[32];
    int    cpu_freq_min_mhz;
    int    cpu_freq_max_mhz;
    int    cpu_freq_avg_mhz;
    uint64_t cpu_throttle_count;
    int    cpu_sampled;
    double cpu_pct;
    double cpu_iowait_pct;

    /* Memory */
    long     mem_total_mb;
    long     mem_avail_mb;
    int      mem_avail_pct;
    long     swap_total_mb;
    long     swap_used_mb;
    uint64_t oom_kills;

    /* PSI */
    int    psi_avail;
    double psi_cpu_avg10;
    double psi_cpu_avg60;
    double psi_mem_avg10;
    double psi_mem_full10;
    double psi_io_avg10;
    double psi_io_full10;

    /* Power / Energy */
    int        ac_present;      /* -1 no Mains, 0 offline, 1 online */
    int        bat_count;
    bat_info_t bats[DIAG_MAX_BATS];
    double     rapl_power_w;    /* < 0 if unknown */
    double     power_total_w;   /* best available W (< 0 if unknown) */

    /* Thermal & Fans */
    int           temp_count;
    temp_sensor_t temps[DIAG_MAX_TEMPS];
    double        temp_primary_c;
    char          temp_primary_src[48];
    temp_kind_t   temp_primary_kind;
    double        temp_cpu_c;
    char          temp_cpu_src[48];
    double        temp_gpu_c;
    char          temp_gpu_src[48];
    double        temp_disk_c;
    char          temp_disk_src[48];
    double        temp_max_c;
    char          temp_max_src[48];
    int           fan_count;
    fan_sensor_t  fans[DIAG_MAX_FANS];
    int           fan_min_rpm;
    int           fan_max_rpm;

    /* Clock */
    char   clocksource[32];
    int    rtc_present;
    int    ntp_synced;          /* 1 synced, 0 unsynced, -1 error */
    double ntp_offset_ms;
    int    year;

    /* GPU */
    int        gpu_count;
    int        gpu_render_nodes;
    gpu_info_t gpus[DIAG_MAX_GPUS];

    /* Storage & Global Block I/O */
    int         disk_count;
    disk_info_t disks[DIAG_MAX_DISKS];
    int         ro_fs_count;
    char        ro_fs_sample[64];
    int         io_sampled;
    double      io_read_kbps;
    double      io_write_kbps;
    double      io_util_pct;

    /* Rolling 1-minute & Aggregate KPIs */
    int         kpi_1m_valid;
    double      cpu_1m_pct;
    double      io_1m_util_pct;
    double      io_1m_kbps;
    double      agg_live_pct;
    double      agg_1m_pct;

    /* Network */
    int        net_count;
    net_info_t nets[DIAG_MAX_NETS];

    /* Processes & FDs */
    uint64_t fd_open;
    uint64_t fd_max;
    int      procs_total;
    int      procs_running;
    int      procs_zombie;
    int      procs_dstate;
    int      top_cpu_count;
    proc_entry_t top_cpu[DIAG_MAX_PROCS];
    int      top_mem_count;
    proc_entry_t top_mem[DIAG_MAX_PROCS];
    int      bad_proc_count;
    proc_entry_t bad_procs[DIAG_MAX_PROCS];

    /* PR-200 cgroup2 services & projects */
    int          svc_count;
    svc_cgroup_t svcs[DIAG_MAX_SVCS];
    int          proj_count;
    proj_kpi_t   projs[DIAG_MAX_PROJS];

    /* Evaluation */
    diag_sev_t overall;
    diag_sev_t sev_kernel;
    diag_sev_t sev_cpu;
    diag_sev_t sev_mem;
    diag_sev_t sev_power;
    diag_sev_t sev_thermal;
    diag_sev_t sev_fan;
    diag_sev_t sev_clock;
    diag_sev_t sev_gpu;
    diag_sev_t sev_disk;
    diag_sev_t sev_net;
    diag_sev_t sev_proc;
    diag_sev_t sev_proj;

    int          issue_count;
    diag_issue_t issues[DIAG_MAX_ISSUES];
} diag_snap_t;

/* Config */
void diag_conf_defaults(diag_conf_t *c);
int  diag_conf_load(diag_conf_t *c, const char *path);

/* Collection & evaluation */
int  diag_collect(diag_snap_t *s, const diag_conf_t *c, int sample_ms, int want_procs);
void diag_evaluate(diag_snap_t *s, const diag_conf_t *c);

/* Formatters */
const char *diag_temp_kind_str(temp_kind_t k);
void diag_print_human(const diag_snap_t *s, int color);
void diag_print_env(const diag_snap_t *s);
void diag_print_compact(const diag_snap_t *s);
void diag_print_log(const diag_snap_t *s);
void diag_print_top(const diag_snap_t *s, int color);
void diag_print_sensors(const diag_snap_t *s, int color);
void diag_print_projects(const diag_snap_t *s, int color);

/* Historical report */
int  diag_print_report(const char *metrics_path, const char *boot_last_path,
                       const char *error_dir, int hours, int color);

#endif /* CLUB_DIAG_H */

#ifndef CLUB_TERM_H
#define CLUB_TERM_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define CLUB_TERM_VERSION "0.4.0"

#define CELL_W 8
#define CELL_H 16

/* Retro cyber/RPG dark palette (0x00RRGGBB) */
#define COL_DESKTOP_BG  0x0B0E17u
#define COL_TERM_BG     0x07090Fu
#define COL_PANEL_BG    0x101524u
#define COL_PANEL_BG2   0x151C30u
#define COL_FRAME_OUT   0x04060Au
#define COL_FRAME_HI    0x4C6291u
#define COL_FRAME_MID   0x283554u
#define COL_FRAME_SHAD  0x141B2Eu
#define COL_ACCENT      0x38D9FFu
#define COL_ALT_APP     0xB57BFFu
#define COL_GOLD        0xFFD84Du
#define COL_TEXT        0xE2E8F0u
#define COL_MUTED       0x7B8AA8u
#define COL_OK          0x2EE56Eu
#define COL_WARN        0xFFB830u
#define COL_FAIL        0xFF3B5Cu
#define COL_OFF         0x2A3245u

#define DIAG_HIST_LEN        32
#define DIAG_1M_LEN          60
#define DIAG_MAX_TERM_TEMPS  12
#define DIAG_MAX_TERM_PROJS  12

typedef struct {
    int x, y, w, h;
} rect_t;

typedef struct {
    uint32_t *px;
    int w, h;
} surface_t;

typedef enum {
    HUD_TOP = 0,
    HUD_FLOAT = 1,
    HUD_OFF = 2
} hud_mode_t;

typedef enum {
    FX_FULL = 0,
    FX_SUBTLE = 1,
    FX_OFF = 2
} fx_mode_t;

typedef enum {
    LED_OFF = 0,
    LED_OK,
    LED_WARN,
    LED_FAIL
} led_state_t;

typedef struct {
    char   label[40];
    char   kind[8];          /* cpu, gpu, disk, sys, oth */
    double temp_c;
} term_temp_sensor_t;

typedef struct {
    char     name[40];
    char     state[16];      /* up, stopped, failed, idle, unknown */
    int      containers;
    int      pids;
    double   cpu_live_pct;
    double   cpu_1m_pct;
    double   io_live_kbps;
    double   io_1m_kbps;
    long     mem_mb;
    long     disk_used_mb;   /* < 0 if n/a */
    long     disk_avail_mb;  /* < 0 if n/a */
    int      disk_used_pct;  /* < 0 if n/a */
    uint64_t prev_cpu_usec;
    uint64_t prev_io_bytes;
    uint64_t prev_ms;
    bool     have_prev;
    bool     have_1m;
} term_proj_kpi_t;

/* Live KPI, LED & sparkline history snapshot (from club-diag --env + /proc/stat + /proc/diskstats) */
typedef struct {
    bool   valid;
    char   host[48];
    char   role[24];
    char   arch[24];
    char   kernel[48];
    char   cpu_driver[32];
    char   cpu_gov[24];
    char   gpu_driver[24];
    char   temp_primary_src[40];
    char   temp_primary_kind[8];
    char   temp_max_src[40];
    char   clocksource[24];
    char   power_ac[12];
    char   power_w[16];
    char   preflight[16];
    int    cpus_total;
    int    cpus_online;
    int    cpu_freq_mhz;
    int    cpu_throttle;
    int    cpu_pct;          /* 0..100 live from /proc/stat delta */
    int    cpu_1m_pct;       /* 0..100 rolling 1-minute avg */
    int    cpu_iow_pct;      /* 0..100 live iowait */
    int    io_util_pct;      /* 0..100 live block I/O busy% from /proc/diskstats */
    int    io_1m_pct;        /* 0..100 rolling 1-minute avg */
    double io_read_kbps;     /* live read KB/s */
    double io_write_kbps;    /* live write KB/s */
    double io_1m_kbps;       /* rolling 1-minute R+W KB/s */
    int    agg_live_pct;     /* 0..100 aggregate CPU+IO live */
    int    agg_1m_pct;       /* 0..100 aggregate CPU+IO 1m avg */
    int    ram_avail_pct;    /* 0..100 */
    long   ram_avail_mb;
    long   ram_total_mb;
    long   swap_used_mb;
    int    oom_kills;
    long   root_free_mb;
    int    root_free_pct;    /* 0..100 */
    double temp_primary_c;   /* < -99 if n/a (CPU/SoC primary) */
    double temp_cpu_c;       /* < -99 if n/a */
    double temp_gpu_c;       /* < -99 if n/a */
    double temp_disk_c;      /* < -99 if n/a */
    double temp_max_c;       /* < -99 if n/a (hottest overall) */
    int    temp_sensor_count;
    term_temp_sensor_t temp_sensors[DIAG_MAX_TERM_TEMPS];
    int    temp_sel_idx;     /* -1 = AUTO (primary), 0..N-1 = manual sensor override */
    char   temp_sel_label[40]; /* sticky label across refreshes when manually selected */
    int    fans;
    int    fan_max_rpm;      /* < 0 if n/a */
    int    bat_pct;          /* < 0 if n/a */
    int    dmesg_errs;
    int    procs_z;
    int    procs_d;
    int    issues;
    int    taint;
    int    error_reports;    /* count of /var/club/error + /run/club/error *.report */
    bool   ntp_sync;
    bool   rtc_ok;
    bool   cgroup2_ok;
    bool   gpu_ok;
    bool   ro_fs;

    /* PR-200 Projects live/1m KPIs */
    int             proj_count;
    int             proj_up;
    int             proj_fail;
    term_proj_kpi_t projs[DIAG_MAX_TERM_PROJS];

    led_state_t led_sys;
    led_state_t led_cpu;
    led_state_t led_mem;
    led_state_t led_tmp;
    led_state_t led_fan;
    led_state_t led_dsk;
    led_state_t led_clk;
    led_state_t led_gpu;
    led_state_t led_io;

    /* Ring-buffer sparkline history (1Hz) */
    uint8_t hist_cpu[DIAG_HIST_LEN];
    uint8_t hist_tmp[DIAG_HIST_LEN];
    uint8_t hist_io[DIAG_HIST_LEN];
    int     hist_head;
    int     hist_count;

    /* 1-minute (60s) ring buffer for rolling 1m averages */
    uint8_t ring_cpu[DIAG_1M_LEN];
    uint8_t ring_io[DIAG_1M_LEN];
    float   ring_iokb[DIAG_1M_LEN];
    int     ring_head;
    int     ring_count;

    /* Alert edge detection for toasts */
    bool        alert_pending;
    uint32_t    alert_emoji;
    uint32_t    alert_col;
    char        alert_title[32];
    char        alert_msg[64];
} diag_data_t;

typedef struct {
    char     time_str[12];   /* HH:MM:SS */
    uint32_t emoji_cp;
    uint32_t accent;
    char     title[32];
    char     msg[64];
} toast_log_entry_t;

/* ── gfx.c ────────────────────────────────────────────────────────────────── */
uint32_t gfx_lerp_color(uint32_t c0, uint32_t c1, uint8_t t);
void gfx_clear(surface_t *s, uint32_t col);
void gfx_fill_rect(surface_t *s, int x, int y, int w, int h, uint32_t col);
void gfx_blend_rect(surface_t *s, int x, int y, int w, int h, uint32_t col, uint8_t alpha);
void gfx_hline(surface_t *s, int x, int y, int len, uint32_t col);
void gfx_vline(surface_t *s, int x, int y, int len, uint32_t col);
void gfx_draw_frame(surface_t *s, rect_t r, uint32_t bg, uint32_t accent, const char *title, uint32_t title_emoji);
void gfx_draw_frame_alpha(surface_t *s, rect_t r, uint32_t bg, uint8_t bg_alpha, uint32_t accent, const char *title);
void gfx_draw_led(surface_t *s, int x, int y, led_state_t st, bool pulse);
void gfx_draw_gauge(surface_t *s, int x, int y, int w, int h, int pct, uint32_t fill_col);
void gfx_draw_needle_meter(surface_t *s, int x, int y, int size, int live_pct, int avg1m_pct, const char *tag, uint32_t accent_col);
void gfx_draw_sparkline(surface_t *s, int x, int y, int w, int h, const uint8_t *hist, int head, int count, uint32_t col);
void gfx_draw_glyph(surface_t *s, int x, int y, uint32_t cp, uint32_t fg, uint32_t bg, bool draw_bg, bool bold);
bool gfx_draw_emoji(surface_t *s, int x, int y, uint32_t cp, uint32_t bg, bool draw_bg);
bool gfx_draw_emoji_alpha(surface_t *s, int x, int y, uint32_t cp, uint8_t alpha, bool half_size);
int  gfx_draw_text(surface_t *s, int x, int y, const char *utf8, uint32_t fg, uint32_t bg, bool draw_bg, bool bold);
void gfx_apply_scanlines(surface_t *s, uint8_t darken_alpha);
int  gfx_save_ppm(const surface_t *s, const char *path);

/* ── fx.c ─────────────────────────────────────────────────────────────────── */
typedef struct fx_state fx_state_t;

fx_state_t *fx_create(void);
void        fx_destroy(fx_state_t *fx);
void        fx_spawn_key_sparks(fx_state_t *fx, int px, int py, uint32_t col, int count);
void        fx_spawn_enter_burst(fx_state_t *fx, int px, int py, bool with_emoji);
void        fx_spawn_emoji_burst(fx_state_t *fx, int px, int py, uint32_t cp);
void        fx_push_toast(fx_state_t *fx, uint32_t emoji_cp, uint32_t accent, const char *title, const char *msg, uint64_t now_ms);
int         fx_toast_log_count(const fx_state_t *fx);
bool        fx_toast_log_get(const fx_state_t *fx, int idx_newest_first, toast_log_entry_t *out);
void        fx_update(fx_state_t *fx, uint64_t now_ms);
bool        fx_is_active(const fx_state_t *fx, uint64_t now_ms);
void        fx_render_particles(const fx_state_t *fx, surface_t *s);
void        fx_render_toast(const fx_state_t *fx, surface_t *s, uint64_t now_ms);

/* ── diag_feed.c ──────────────────────────────────────────────────────────── */
void   diag_feed_init(diag_data_t *d, const char *diag_bin);
void   diag_feed_poll(diag_data_t *d, uint64_t now_ms);
void   diag_feed_force_refresh(uint64_t now_ms);
void   diag_feed_shutdown(void);
double diag_active_temp(const diag_data_t *d, const char **out_src, bool *out_manual);
void   diag_feed_cycle_temp(diag_data_t *d, int delta);

/* ── panel.c (F10 Codeclub Diagnostic Modal) ──────────────────────────────── */
typedef struct panel_state panel_state_t;

panel_state_t *panel_create(void);
void           panel_destroy(panel_state_t *p);
bool           panel_is_open(const panel_state_t *p);
void           panel_toggle(panel_state_t *p, uint64_t now_ms);
void           panel_open_tab(panel_state_t *p, int tab, uint64_t now_ms);
void           panel_close(panel_state_t *p);
void           panel_refresh(panel_state_t *p, uint64_t now_ms);
/* Returns true if input was consumed; sets action flags for main loop */
bool           panel_handle_input(panel_state_t *p, const uint8_t *bytes, size_t len,
                                  uint64_t now_ms, bool *want_diag_refresh, int *want_temp_cycle);
void           panel_poll(panel_state_t *p, uint64_t now_ms);
void           panel_render(const panel_state_t *p, surface_t *s,
                            const diag_data_t *d, const fx_state_t *fx, uint64_t now_ms);

/* ── vt.c ─────────────────────────────────────────────────────────────────── */
typedef struct vt vt_t;

typedef void (*vt_emoji_cb_t)(void *ud, int col, int row, uint32_t cp);
typedef void (*vt_line_cb_t)(void *ud, const char *line, uint64_t now_ms);

vt_t *vt_create(int cols, int rows, int scrollback_lines);
void  vt_destroy(vt_t *vt);
void  vt_set_emoji_cb(vt_t *vt, vt_emoji_cb_t cb, void *ud);
void  vt_set_line_cb(vt_t *vt, vt_line_cb_t cb, void *ud);
void  vt_resize(vt_t *vt, int cols, int rows);
void  vt_feed(vt_t *vt, const uint8_t *data, size_t len, uint64_t now_ms);
void  vt_scroll_view(vt_t *vt, int delta_lines);
void  vt_scroll_reset(vt_t *vt);
bool  vt_is_dirty(const vt_t *vt);
void  vt_clear_dirty(vt_t *vt);
bool  vt_has_active_anim(const vt_t *vt, uint64_t now_ms);
bool  vt_is_alt_screen(const vt_t *vt);
int   vt_view_offset(const vt_t *vt);
void  vt_cursor_pos(const vt_t *vt, int *cx, int *cy);
void  vt_render(const vt_t *vt, surface_t *s, rect_t inner, bool cursor_visible, fx_mode_t fx_mode, uint64_t now_ms);
int   vt_cols(const vt_t *vt);
int   vt_rows(const vt_t *vt);

/* ── hud.c ────────────────────────────────────────────────────────────────── */
rect_t hud_term_frame_rect(int fb_w, int fb_h, hud_mode_t mode);
rect_t hud_term_inner_rect(int fb_w, int fb_h, hud_mode_t mode);
void   hud_draw_backdrop_and_frame(surface_t *s, hud_mode_t mode, fx_mode_t fx_mode,
                                   const diag_data_t *d, const vt_t *vt, bool booting, uint64_t now_ms);
void   hud_draw_overlay(surface_t *s, hud_mode_t mode, const diag_data_t *d, uint64_t now_ms);

/* ── pty.c ────────────────────────────────────────────────────────────────── */
typedef struct {
    int master_fd;
    int child_pid;
} pty_t;

int  pty_spawn(pty_t *p, const char *shell, int cols, int rows);
void pty_resize(pty_t *p, int cols, int rows);
int  pty_write(pty_t *p, const void *buf, size_t len);
int  pty_read(pty_t *p, void *buf, size_t len);
bool pty_child_alive(pty_t *p);
void pty_close(pty_t *p);

#endif /* CLUB_TERM_H */

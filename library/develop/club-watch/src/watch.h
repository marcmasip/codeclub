#ifndef CLUB_WATCH_H
#define CLUB_WATCH_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>

#ifndef CLUB_WATCH_VERSION
#define CLUB_WATCH_VERSION "0.1.0"
#endif

#define CW_LINE_MAX        1024
#define CW_NAME_MAX        256
#define CW_PATH_MAX        512
#define CW_VIEWPORT_MAX    32
#define CW_PRE_ERR_LINES   12
#define CW_POST_ERR_LINES  38
#define CW_ERR_WIN_MAX     (CW_PRE_ERR_LINES + 1 + CW_POST_ERR_LINES)
#define CW_TAIL_MAX        24
#define CW_STDERR_TAIL_MAX 24

typedef enum {
    OP_UNKNOWN = 0,
    OP_DOWNLOAD,
    OP_EXTRACT,
    OP_PATCH,
    OP_CONFIGURE,
    OP_GENERATE,
    OP_COMPILE,
    OP_LINK,
    OP_INSTALL,
    OP_PACKAGE
} cw_op_t;

typedef struct {
    char     text[CW_LINE_MAX];
    uint64_t line_no;
    uint8_t  is_stderr;
    uint8_t  is_error;
    uint8_t  is_warn;
} cw_line_t;

typedef struct {
    const char *cap;
    const char *pkg;
    const char *ver;
    const char *stage;
    const char *op_hint;
    const char *watch_dir;
    const char *log_path;
    const char *report_path;
    int         view_lines;
    int         fps;
    int         color;
    int         plain;
    int         keep;
    int         raw;
    int         cmd_argc;
    char      **cmd_argv;
} cw_cfg_t;

typedef struct {
    /* Identidad y estado de operacion */
    cw_op_t  op_init;
    cw_op_t  op;
    char     op_label[48];
    char     last_item[CW_NAME_MAX];
    char     last_emoji[16];

    /* Progreso */
    int      has_pct;
    int      pct;          /* 0..100 */
    int      prog_cur;
    int      prog_tot;

    /* Contadores y tiempos (monotonic ms) */
    uint64_t start_ms;
    uint64_t last_out_ms;
    uint64_t lines_total;
    uint64_t lines_stderr;
    uint64_t files_count;
    uint64_t checks_count;
    uint64_t warn_count;
    uint64_t err_count;

    /* Velocidad de lineas (l/s) */
    uint64_t rate_prev_ms;
    uint64_t rate_prev_lines;
    double   lines_per_sec;

    /* Metricas del sistema O(1) */
    int      has_disk;
    uint64_t disk_start_avail_kb;
    uint64_t disk_avail_kb;
    int64_t  disk_delta_kb;   /* >0 = espacio consumido */
    uint64_t ram_used_mb;
    uint64_t ram_total_mb;
    double   load1;
    uint64_t child_peak_rss_kb;

    /* Viewport circular de ultimas X lineas */
    cw_line_t view[CW_VIEWPORT_MAX];
    int       view_head;
    int       view_count;

    /* Ring buffer previo al primer error */
    cw_line_t pre_ring[CW_PRE_ERR_LINES];
    int       pre_head;
    int       pre_count;

    /* Ventana congelada del primer error real */
    int       first_err_found;
    int       first_err_from_stderr;
    uint64_t  first_err_line_no;
    char      first_err_trigger[128];
    cw_line_t err_win[CW_ERR_WIN_MAX];
    int       err_win_count;
    int       err_post_rem;
    int       err_post_stdout_budget;

    /* Cola final global y cola de stderr */
    cw_line_t tail[CW_TAIL_MAX];
    int       tail_head;
    int       tail_count;

    cw_line_t err_tail[CW_STDERR_TAIL_MAX];
    int       err_tail_head;
    int       err_tail_count;

    /* Resultado final */
    int       exit_code;
    int       term_sig;
    int       suspected_oom;
    int       suspected_nospace;

    /* Estado de renderizado */
    int       ui_drawn_lines;
    int       term_cols;
    int       spinner_idx;

    /* Log completo opcional */
    FILE     *log_fp;
} cw_state_t;

/* Tiempo monotono en ms */
uint64_t cw_now_ms(void);

/* parser.c */
void cw_parser_init(cw_state_t *st, const cw_cfg_t *cfg);
void cw_parser_feed_line(cw_state_t *st, const char *raw, size_t len, int is_stderr, uint64_t now_ms);
const char *cw_op_name(cw_op_t op);
const char *cw_op_emoji(cw_op_t op);

/* ui.c */
void cw_ui_init(cw_state_t *st, const cw_cfg_t *cfg);
void cw_ui_update_winsize(cw_state_t *st);
void cw_ui_render(cw_state_t *st, const cw_cfg_t *cfg, uint64_t now_ms);
void cw_ui_clear(cw_state_t *st, const cw_cfg_t *cfg);
void cw_ui_finish_ok(cw_state_t *st, const cw_cfg_t *cfg, uint64_t now_ms);
void cw_ui_finish_fail(cw_state_t *st, const cw_cfg_t *cfg, uint64_t now_ms, const char *report_written);

/* report.c */
int cw_report_write(const cw_state_t *st, const cw_cfg_t *cfg, uint64_t now_ms,
                    char *out_path, size_t out_path_sz);

#endif /* CLUB_WATCH_H */

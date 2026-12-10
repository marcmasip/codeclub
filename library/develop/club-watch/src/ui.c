#include "watch.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define C_RST    "\x1b[0m"
#define C_BOLD   "\x1b[1m"
#define C_DIM    "\x1b[2m"
#define C_RED    "\x1b[31m"
#define C_GREEN  "\x1b[32m"
#define C_YELLOW "\x1b[33m"
#define C_BLUE   "\x1b[34m"
#define C_CYAN   "\x1b[36m"

static const char *const k_spinner[] = { "⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏" };

typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
} sbuf_t;

static void sb_appendf(sbuf_t *sb, const char *fmt, ...) {
    if (sb->len + 1 >= sb->cap) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(sb->buf + sb->len, sb->cap - sb->len, fmt, ap);
    va_end(ap);
    if (n > 0) {
        size_t add = (size_t)n;
        if (sb->len + add >= sb->cap) sb->len = sb->cap - 1;
        else sb->len += add;
    }
}

static void sb_write_all(int fd, const char *data, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w <= 0) break;
        off += (size_t)w;
    }
}

/* Copia src en dst respetando codepoints UTF-8 sin exceder max_cols columnas. */
static void utf8_trunc(char *dst, size_t dst_sz, const char *src, int max_cols) {
    if (dst_sz == 0) return;
    if (max_cols < 4) max_cols = 4;

    size_t out = 0;
    int cols = 0;
    const unsigned char *p = (const unsigned char *)src;
    int truncated = 0;

    while (*p && out + 5 < dst_sz) {
        size_t clen = 1;
        int cw = 1;
        unsigned char c = *p;
        if (c < 0x80) {
            clen = 1;
            cw = 1;
        } else if ((c & 0xe0) == 0xc0) {
            clen = 2;
            cw = 1;
        } else if ((c & 0xf0) == 0xe0) {
            clen = 3;
            cw = (c == 0xe2 && p[1] >= 0x98) ? 2 : 1; /* simbolos/emojis BMP */
        } else if ((c & 0xf8) == 0xf0) {
            clen = 4;
            cw = 2; /* emojis SMP */
        } else {
            p++;
            continue;
        }

        /* Verificar que quedan clen bytes reales */
        size_t avail = 0;
        while (avail < clen && p[avail]) avail++;
        if (avail < clen) break;

        if (cols + cw > max_cols) {
            truncated = 1;
            break;
        }
        if (out + clen + 4 >= dst_sz) {
            truncated = 1;
            break;
        }
        memcpy(dst + out, p, clen);
        out += clen;
        cols += cw;
        p += clen;
    }

    if (truncated && max_cols >= 6) {
        /* Retroceder al menos 1 columna para poner "…" */
        while (out > 0 && (((unsigned char)dst[out - 1] & 0xc0) == 0x80)) out--;
        if (out > 0) out--;
        if (out + 4 < dst_sz) {
            dst[out++] = '.';
            dst[out++] = '.';
            dst[out++] = '.';
        }
    }
    dst[out] = '\0';
}

static void fmt_duration(uint64_t ms, char *dst, size_t sz) {
    uint64_t sec = ms / 1000;
    uint64_t m = sec / 60;
    uint64_t s = sec % 60;
    uint64_t h = m / 60;
    if (h > 0) {
        snprintf(dst, sz, "%02llu:%02llu:%02llu",
                 (unsigned long long)h, (unsigned long long)(m % 60), (unsigned long long)s);
    } else {
        snprintf(dst, sz, "%02llu:%02llu", (unsigned long long)m, (unsigned long long)s);
    }
}

static void fmt_mb(int64_t kb, char *dst, size_t sz, int with_sign) {
    int neg = (kb < 0);
    uint64_t akb = (uint64_t)(neg ? -kb : kb);
    const char *sign = with_sign ? (neg ? "-" : "+") : (neg ? "-" : "");

    if (akb >= 1024ULL * 1024ULL) {
        snprintf(dst, sz, "%s%.1fG", sign, (double)akb / (1024.0 * 1024.0));
    } else if (akb >= 1024ULL) {
        snprintf(dst, sz, "%s%lluM", sign, (unsigned long long)(akb / 1024ULL));
    } else {
        snprintf(dst, sz, "%s%lluK", sign, (unsigned long long)akb);
    }
}

void cw_ui_update_winsize(cw_state_t *st) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col >= 40) {
        st->term_cols = (int)ws.ws_col;
    } else {
        st->term_cols = 90;
    }
}

void cw_ui_init(cw_state_t *st, const cw_cfg_t *cfg) {
    cw_ui_update_winsize(st);
    st->ui_drawn_lines = 0;
    if (!cfg->plain && cfg->color) {
        const char *hide = "\x1b[?25l";
        sb_write_all(STDOUT_FILENO, hide, strlen(hide));
    }
}

void cw_ui_clear(cw_state_t *st, const cw_cfg_t *cfg) {
    if (cfg->plain || st->ui_drawn_lines <= 0) {
        if (!cfg->plain && cfg->color) {
            const char *show = "\x1b[?25h";
            sb_write_all(STDOUT_FILENO, show, strlen(show));
        }
        return;
    }
    char buf[1024];
    sbuf_t sb = { buf, sizeof(buf), 0 };
    sb_appendf(&sb, "\x1b[%dA\r\x1b[J", st->ui_drawn_lines);
    if (cfg->color) sb_appendf(&sb, "\x1b[?25h");
    sb_write_all(STDOUT_FILENO, sb.buf, sb.len);
    st->ui_drawn_lines = 0;
}

void cw_ui_render(cw_state_t *st, const cw_cfg_t *cfg, uint64_t now_ms) {
    if (cfg->plain) return;

    char rawbuf[32768];
    sbuf_t sb = { rawbuf, sizeof(rawbuf), 0 };

    if (st->ui_drawn_lines > 0) {
        sb_appendf(&sb, "\x1b[%dA\r", st->ui_drawn_lines);
    }

    int cols = st->term_cols > 40 ? st->term_cols : 80;
    int max_text = cols - 4;
    if (max_text < 30) max_text = 30;

    char dur[32];
    fmt_duration(now_ms >= st->start_ms ? (now_ms - st->start_ms) : 0, dur, sizeof(dur));

    const char *cap = (cfg->cap && cfg->cap[0]) ? cfg->cap : "club";
    const char *pkg = (cfg->pkg && cfg->pkg[0]) ? cfg->pkg : "cmd";
    const char *ver = (cfg->ver && cfg->ver[0]) ? cfg->ver : "";
    const char *stg = (cfg->stage && cfg->stage[0]) ? cfg->stage : "";

    const char *c_rst  = cfg->color ? C_RST    : "";
    const char *c_bold = cfg->color ? C_BOLD   : "";
    const char *c_dim  = cfg->color ? C_DIM    : "";
    const char *c_cyan = cfg->color ? C_CYAN   : "";
    const char *c_grn  = cfg->color ? C_GREEN  : "";
    const char *c_yel  = cfg->color ? C_YELLOW : "";
    const char *c_red  = cfg->color ? C_RED    : "";

    int lines = 0;

    /* Linea 1: ¿Que estamos haciendo? -> Capitulo / Proyecto / Version + reloj */
    {
        char title[256];
        if (ver[0] && stg[0]) {
            snprintf(title, sizeof(title), "%s / %s %s (%s)", cap, pkg, ver, stg);
        } else if (ver[0]) {
            snprintf(title, sizeof(title), "%s / %s %s", cap, pkg, ver);
        } else if (stg[0]) {
            snprintf(title, sizeof(title), "%s / %s (%s)", cap, pkg, stg);
        } else {
            snprintf(title, sizeof(title), "%s / %s", cap, pkg);
        }
        char t_trunc[256];
        utf8_trunc(t_trunc, sizeof(t_trunc), title, max_text - 12);
        sb_appendf(&sb, "%s┌─ %s%s%s %s(%s)%s\x1b[K\n",
                   c_cyan, c_bold, t_trunc, c_rst, c_dim, dur, c_rst);
        lines++;
    }

    /* Linea 2: ¿Como vamos? -> [Operacion] + progreso/spinner + actividad */
    {
        char prog[128] = "";
        if (st->has_pct) {
            int filled = (st->pct * 16) / 100;
            if (filled < 0) filled = 0;
            if (filled > 16) filled = 16;
            char bar[64];
            size_t bi = 0;
            for (int i = 0; i < 16; i++) {
                const char *blk = (i < filled) ? "█" : "░";
                size_t bl = strlen(blk);
                memcpy(bar + bi, blk, bl);
                bi += bl;
            }
            bar[bi] = '\0';
            if (st->prog_tot > 0) {
                snprintf(prog, sizeof(prog), "[%s] %3d%% (%d/%d)",
                         bar, st->pct, st->prog_cur, st->prog_tot);
            } else {
                snprintf(prog, sizeof(prog), "[%s] %3d%%", bar, st->pct);
            }
        } else {
            const char *sp = k_spinner[st->spinner_idx % 10];
            st->spinner_idx++;
            if (st->op == OP_CONFIGURE && st->checks_count > 0) {
                snprintf(prog, sizeof(prog), "%s %llu checks", sp, (unsigned long long)st->checks_count);
            } else if (st->files_count > 0) {
                snprintf(prog, sizeof(prog), "%s %llu items", sp, (unsigned long long)st->files_count);
            } else {
                snprintf(prog, sizeof(prog), "%s %llu lineas", sp, (unsigned long long)st->lines_total);
            }
        }

        char act[64] = "";
        uint64_t idle_s = (now_ms > st->last_out_ms) ? ((now_ms - st->last_out_ms) / 1000) : 0;
        if (idle_s >= 5) {
            snprintf(act, sizeof(act), " · ⏳ %llus sin salida", (unsigned long long)idle_s);
        } else if (st->lines_per_sec >= 1.0) {
            snprintf(act, sizeof(act), " · %.0f l/s", st->lines_per_sec);
        }

        char row[320];
        snprintf(row, sizeof(row), "[%s] %s%s", st->op_label, prog, act);
        char r_trunc[320];
        utf8_trunc(r_trunc, sizeof(r_trunc), row, max_text);
        sb_appendf(&sb, "%s│%s %s%s%s\x1b[K\n", c_cyan, c_rst, c_grn, r_trunc, c_rst);
        lines++;
    }

    /* Linea 3: [emoji] Ultimo fichero / item */
    {
        const char *item = st->last_item[0] ? st->last_item : "(esperando salida...)";
        char i_trunc[CW_NAME_MAX];
        utf8_trunc(i_trunc, sizeof(i_trunc), item, max_text - 4);
        sb_appendf(&sb, "%s│%s %s  %s%s%s\x1b[K\n",
                   c_cyan, c_rst, st->last_emoji, c_bold, i_trunc, c_rst);
        lines++;
    }

    /* Linea 4: Metricas (warnings, errores, disco delta/libre, RAM, load) */
    {
        char d_delta[32] = "n/a", d_free[32] = "";
        if (st->has_disk) {
            fmt_mb(st->disk_delta_kb, d_delta, sizeof(d_delta), 1);
            fmt_mb((int64_t)st->disk_avail_kb, d_free, sizeof(d_free), 0);
        }
        char metrics[320];
        if (st->has_disk) {
            snprintf(metrics, sizeof(metrics),
                     "warn:%llu · err:%llu · disco:%s (%s libres) · ram:%llu/%lluM · load:%.2f",
                     (unsigned long long)st->warn_count,
                     (unsigned long long)st->err_count,
                     d_delta, d_free,
                     (unsigned long long)st->ram_used_mb,
                     (unsigned long long)st->ram_total_mb,
                     st->load1);
        } else {
            snprintf(metrics, sizeof(metrics),
                     "warn:%llu · err:%llu · ram:%llu/%lluM · load:%.2f",
                     (unsigned long long)st->warn_count,
                     (unsigned long long)st->err_count,
                     (unsigned long long)st->ram_used_mb,
                     (unsigned long long)st->ram_total_mb,
                     st->load1);
        }
        char m_trunc[320];
        utf8_trunc(m_trunc, sizeof(m_trunc), metrics, max_text);
        const char *mc = (st->err_count > 0) ? c_red : (st->warn_count > 0 ? c_yel : c_dim);
        sb_appendf(&sb, "%s│%s %s%s%s\x1b[K\n", c_cyan, c_rst, mc, m_trunc, c_rst);
        lines++;
    }

    /* Bloque de salida: ultimas X lineas */
    int want = cfg->view_lines;
    if (want > CW_VIEWPORT_MAX) want = CW_VIEWPORT_MAX;
    if (want > 0) {
        sb_appendf(&sb, "%s├─ salida (%llu lineas)%s\x1b[K\n",
                   c_dim, (unsigned long long)st->lines_total, c_rst);
        lines++;

        int avail = st->view_count < want ? st->view_count : want;
        int start = (st->view_head - avail + CW_VIEWPORT_MAX) % CW_VIEWPORT_MAX;

        for (int i = 0; i < want; i++) {
            if (i < avail) {
                const cw_line_t *ln = &st->view[(start + i) % CW_VIEWPORT_MAX];
                char l_trunc[CW_LINE_MAX];
                utf8_trunc(l_trunc, sizeof(l_trunc), ln->text, max_text);
                const char *lc = c_dim;
                if (ln->is_error)       lc = c_red;
                else if (ln->is_warn)   lc = c_yel;
                else if (ln->is_stderr) lc = c_yel;
                sb_appendf(&sb, "%s│%s %s%s%s\x1b[K\n", c_dim, c_rst, lc, l_trunc, c_rst);
            } else {
                sb_appendf(&sb, "%s│%s\x1b[K\n", c_dim, c_rst);
            }
            lines++;
        }
    }

    sb_appendf(&sb, "%s└────────────────────────────────────────────────────%s\x1b[K\n",
               c_cyan, c_rst);
    lines++;

    st->ui_drawn_lines = lines;
    sb_write_all(STDOUT_FILENO, sb.buf, sb.len);
}

void cw_ui_finish_ok(cw_state_t *st, const cw_cfg_t *cfg, uint64_t now_ms) {
    if (!cfg->keep) {
        cw_ui_clear(st, cfg);
    } else if (!cfg->plain && cfg->color) {
        const char *show = "\x1b[?25h";
        sb_write_all(STDOUT_FILENO, show, strlen(show));
    }

    char dur[32], d_delta[32] = "", peak[32] = "";
    fmt_duration(now_ms >= st->start_ms ? (now_ms - st->start_ms) : 0, dur, sizeof(dur));
    if (st->has_disk) fmt_mb(st->disk_delta_kb, d_delta, sizeof(d_delta), 1);
    if (st->child_peak_rss_kb > 0) fmt_mb((int64_t)st->child_peak_rss_kb, peak, sizeof(peak), 0);

    const char *cap = (cfg->cap && cfg->cap[0]) ? cfg->cap : "club";
    const char *pkg = (cfg->pkg && cfg->pkg[0]) ? cfg->pkg : "cmd";
    const char *ver = (cfg->ver && cfg->ver[0]) ? cfg->ver : "";
    const char *c_rst  = cfg->color ? C_RST  : "";
    const char *c_bold = cfg->color ? C_BOLD : "";
    const char *c_dim  = cfg->color ? C_DIM  : "";

    const char *final_op = (st->op_init != OP_UNKNOWN) ? cw_op_name(st->op_init) : st->op_label;
    char extra[192];
    snprintf(extra, sizeof(extra), "%s · %s", final_op, dur);
    if (d_delta[0]) {
        size_t l = strlen(extra);
        snprintf(extra + l, sizeof(extra) - l, " · disco %s", d_delta);
    }
    if (peak[0]) {
        size_t l = strlen(extra);
        snprintf(extra + l, sizeof(extra) - l, " · peak %s", peak);
    }
    if (st->warn_count > 0) {
        size_t l = strlen(extra);
        snprintf(extra + l, sizeof(extra) - l, " · %llu warn", (unsigned long long)st->warn_count);
    }

    if (ver[0]) {
        printf("  ✅  | %s%s/%s %s%s %s(%s)%s\n", c_bold, cap, pkg, ver, c_rst, c_dim, extra, c_rst);
    } else {
        printf("  ✅  | %s%s/%s%s %s(%s)%s\n", c_bold, cap, pkg, c_rst, c_dim, extra, c_rst);
    }
    fflush(stdout);
}

void cw_ui_finish_fail(cw_state_t *st, const cw_cfg_t *cfg, uint64_t now_ms, const char *report_written) {
    cw_ui_clear(st, cfg);

    char dur[32];
    fmt_duration(now_ms >= st->start_ms ? (now_ms - st->start_ms) : 0, dur, sizeof(dur));

    const char *cap = (cfg->cap && cfg->cap[0]) ? cfg->cap : "club";
    const char *pkg = (cfg->pkg && cfg->pkg[0]) ? cfg->pkg : "cmd";
    const char *ver = (cfg->ver && cfg->ver[0]) ? cfg->ver : "";
    const char *c_rst  = cfg->color ? C_RST  : "";
    const char *c_bold = cfg->color ? C_BOLD : "";
    const char *c_dim  = cfg->color ? C_DIM  : "";
    const char *c_red  = cfg->color ? C_RED  : "";
    const char *c_yel  = cfg->color ? C_YELLOW : "";

    fprintf(stderr, "  ❌  | %s%s%s/%s%s%s %s(fase=%s · exit=%d · %s)%s\n",
            c_red, c_bold, cap, pkg, ver[0] ? " " : "", ver,
            c_dim, st->op_label, st->exit_code, dur, c_rst);

    if (st->suspected_oom) {
        fprintf(stderr, "  💥  | %sPosible OOM (Killed / memoria insuficiente)%s\n", c_red, c_rst);
    }
    if (st->suspected_nospace) {
        fprintf(stderr, "  💾  | %sSin espacio en disco%s\n", c_red, c_rst);
    }

    /* Imprimir bloque compacto de error en terminal (max 24 lineas) */
    if (st->first_err_found && st->err_win_count > 0) {
        fprintf(stderr, "%s── contexto primer error (%s, linea %llu) ──%s\n",
                c_yel, st->first_err_trigger, (unsigned long long)st->first_err_line_no, c_rst);
        /* Centrar alrededor del error: max 6 lineas antes + error + 16 despues */
        int err_pos = 0;
        for (int i = 0; i < st->err_win_count; i++) {
            if (st->err_win[i].line_no == st->first_err_line_no) { err_pos = i; break; }
        }
        int from = err_pos - 6;
        if (from < 0) from = 0;
        int to = err_pos + 17;
        if (to > st->err_win_count) to = st->err_win_count;

        for (int i = from; i < to; i++) {
            const cw_line_t *ln = &st->err_win[i];
            const char *mark = (ln->line_no == st->first_err_line_no) ? ">>" : "  ";
            const char *lc = (ln->line_no == st->first_err_line_no || ln->is_error) ? c_red : c_dim;
            fprintf(stderr, "%s%s %5llu | %s%s\n",
                    lc, mark, (unsigned long long)ln->line_no, ln->text, c_rst);
        }
    } else if (st->err_tail_count > 0) {
        fprintf(stderr, "%s── ultimas lineas de stderr ──%s\n", c_yel, c_rst);
        int start = (st->err_tail_count < CW_STDERR_TAIL_MAX) ? 0 : st->err_tail_head;
        for (int i = 0; i < st->err_tail_count; i++) {
            const cw_line_t *ln = &st->err_tail[(start + i) % CW_STDERR_TAIL_MAX];
            fprintf(stderr, "%s  %5llu | %s%s\n", c_red, (unsigned long long)ln->line_no, ln->text, c_rst);
        }
    } else if (st->tail_count > 0) {
        fprintf(stderr, "%s── ultimas lineas de salida ──%s\n", c_yel, c_rst);
        int start = (st->tail_count < CW_TAIL_MAX) ? 0 : st->tail_head;
        for (int i = 0; i < st->tail_count; i++) {
            const cw_line_t *ln = &st->tail[(start + i) % CW_TAIL_MAX];
            fprintf(stderr, "%s  %5llu | %s%s\n", c_dim, (unsigned long long)ln->line_no, ln->text, c_rst);
        }
    }

    if (report_written && report_written[0]) {
        fprintf(stderr, "  🤖  | %sReporte IA listo:%s %s\n", c_bold, c_rst, report_written);
    }
    fflush(stderr);
}

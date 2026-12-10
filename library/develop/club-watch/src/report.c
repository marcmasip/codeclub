#include "watch.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void sanitize_slug(const char *src, char *dst, size_t sz) {
    if (!src || !src[0]) {
        snprintf(dst, sz, "build");
        return;
    }
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < sz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.') {
            dst[j++] = (char)c;
        } else {
            dst[j++] = '_';
        }
    }
    dst[j] = '\0';
}

/* Extrae ultimas max_lines lineas de un fichero de texto auxiliar (meson-log, CMakeError). */
static void append_file_tail(FILE *out, const char *path, const char *title, int max_lines) {
    FILE *fp = fopen(path, "r");
    if (!fp) return;

    char ring[48][512];
    if (max_lines > 48) max_lines = 48;
    int head = 0, count = 0;
    char line[512];

    while (fgets(line, sizeof(line), fp)) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        snprintf(ring[head], sizeof(ring[head]), "%s", line);
        head = (head + 1) % max_lines;
        if (count < max_lines) count++;
    }
    fclose(fp);

    if (count == 0) return;

    fprintf(out, "\n## %s (`%s`)\n```text\n", title, path);
    int start = (count < max_lines) ? 0 : head;
    for (int i = 0; i < count; i++) {
        fprintf(out, "%s\n", ring[(start + i) % max_lines]);
    }
    fprintf(out, "```\n");
}

/* Extrae el bloque de error relevante de autoconf config.log (no todo el fichero). */
static void append_config_log_excerpt(FILE *out, const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) return;

    /* Guardar la ultima ventana alrededor de "configure: error:" o "failed program was:" */
    char pre[10][512];
    int pre_head = 0, pre_count = 0;
    char snap[42][512];
    int snap_count = 0;
    int capturing = 0;

    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';

        if (strstr(line, "configure: failed program was:") != NULL ||
            strstr(line, "configure: error:") != NULL) {
            /* Nuevo fallo mas reciente: reiniciar snapshot */
            snap_count = 0;
            int s = (pre_count < 10) ? 0 : pre_head;
            for (int i = 0; i < pre_count && snap_count < 42; i++) {
                snprintf(snap[snap_count++], sizeof(snap[0]), "%s", pre[(s + i) % 10]);
            }
            if (snap_count < 42) snprintf(snap[snap_count++], sizeof(snap[0]), "%s", line);
            capturing = 30;
        } else if (capturing > 0 && snap_count < 42) {
            snprintf(snap[snap_count++], sizeof(snap[0]), "%s", line);
            capturing--;
        }

        snprintf(pre[pre_head], sizeof(pre[0]), "%s", line);
        pre_head = (pre_head + 1) % 10;
        if (pre_count < 10) pre_count++;
    }
    fclose(fp);

    if (snap_count > 0) {
        fprintf(out, "\n## Extracto de `config.log`\n```text\n");
        for (int i = 0; i < snap_count; i++) {
            fprintf(out, "%s\n", snap[i]);
        }
        fprintf(out, "```\n");
    }
}

static int file_is_recent(const char *path, time_t since_epoch) {
    struct stat sb;
    if (stat(path, &sb) != 0) return 0;
    return sb.st_mtime >= (since_epoch - 5);
}

static void write_env_if_set(FILE *out, const char *name) {
    const char *v = getenv(name);
    if (v && v[0]) {
        fprintf(out, "- `%s`: `%s`\n", name, v);
    }
}

int cw_report_write(const cw_state_t *st, const cw_cfg_t *cfg, uint64_t now_ms,
                    char *out_path, size_t out_path_sz) {
    char slug[96];
    sanitize_slug(cfg->pkg, slug, sizeof(slug));

    char path[CW_PATH_MAX];
    const char *env_rep = getenv("CLUB_WATCH_REPORT");
    if (cfg->report_path && cfg->report_path[0]) {
        snprintf(path, sizeof(path), "%s", cfg->report_path);
    } else if (env_rep && env_rep[0]) {
        snprintf(path, sizeof(path), "%s", env_rep);
    } else if (access("/var/club/error", W_OK) == 0) {
        snprintf(path, sizeof(path), "/var/club/error/build-%s.md", slug);
    } else {
        snprintf(path, sizeof(path), "/tmp/club-err-%s.md", slug);
    }

    FILE *fp = fopen(path, "w");
    if (!fp) {
        /* Fallback garantizado a /tmp */
        snprintf(path, sizeof(path), "/tmp/club-err-%s.md", slug);
        fp = fopen(path, "w");
        if (!fp) return -1;
    }

    time_t now_wall = time(NULL);
    uint64_t elapsed_ms = now_ms >= st->start_ms ? (now_ms - st->start_ms) : 0;
    time_t start_wall = now_wall - (time_t)(elapsed_ms / 1000);

    char ts[64] = "";
    struct tm tm_buf;
    if (localtime_r(&now_wall, &tm_buf)) {
        strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm_buf);
    }

    char cwd[CW_PATH_MAX] = "";
    if (!getcwd(cwd, sizeof(cwd))) snprintf(cwd, sizeof(cwd), ".");

    const char *cap = (cfg->cap && cfg->cap[0]) ? cfg->cap : "club";
    const char *pkg = (cfg->pkg && cfg->pkg[0]) ? cfg->pkg : "cmd";
    const char *ver = (cfg->ver && cfg->ver[0]) ? cfg->ver : "?";

    fprintf(fp, "# Build Error Report: %s/%s %s\n\n", cap, pkg, ver);
    fprintf(fp, "## Contexto\n");
    fprintf(fp, "- **Fecha**: %s\n", ts);
    fprintf(fp, "- **Fase**: %s\n", st->op_label);
    if (cfg->stage && cfg->stage[0]) {
        fprintf(fp, "- **Perfil/Stage**: %s\n", cfg->stage);
    }
    fprintf(fp, "- **Exit code**: %d", st->exit_code);
    if (st->term_sig > 0) fprintf(fp, " (signal %d)", st->term_sig);
    fprintf(fp, "\n");
    fprintf(fp, "- **Duracion**: %.1fs | **Lineas**: %llu (stderr: %llu) | **Warnings**: %llu\n",
            (double)elapsed_ms / 1000.0,
            (unsigned long long)st->lines_total,
            (unsigned long long)st->lines_stderr,
            (unsigned long long)st->warn_count);
    if (st->last_item[0]) {
        fprintf(fp, "- **Ultimo item**: `%s`\n", st->last_item);
    }
    fprintf(fp, "- **Directorio**: `%s`\n", cwd);
    if (st->has_disk) {
        fprintf(fp, "- **Disco**: delta %+lld MB | libres %llu MB\n",
                (long long)(st->disk_delta_kb / 1024),
                (unsigned long long)(st->disk_avail_kb / 1024));
    }
    if (st->child_peak_rss_kb > 0) {
        fprintf(fp, "- **Pico RAM hijo**: %llu MB (sistema: %llu/%llu MB, load %.2f)\n",
                (unsigned long long)(st->child_peak_rss_kb / 1024),
                (unsigned long long)st->ram_used_mb,
                (unsigned long long)st->ram_total_mb,
                st->load1);
    }
    if (st->suspected_oom)     fprintf(fp, "- **Alerta**: Posible OOM (Killed / Cannot allocate memory)\n");
    if (st->suspected_nospace) fprintf(fp, "- **Alerta**: Sin espacio en disco\n");

    if (cfg->cmd_argc > 0) {
        fprintf(fp, "- **Comando**: `");
        for (int i = 0; i < cfg->cmd_argc; i++) {
            fprintf(fp, "%s%s", i > 0 ? " " : "", cfg->cmd_argv[i]);
        }
        fprintf(fp, "`\n");
    }
    if (cfg->log_path && cfg->log_path[0]) {
        fprintf(fp, "- **Log completo**: `%s`\n", cfg->log_path);
    }

    /* Variables clave del toolchain */
    write_env_if_set(fp, "CC");
    write_env_if_set(fp, "CXX");
    write_env_if_set(fp, "CFLAGS");
    write_env_if_set(fp, "CXXFLAGS");
    write_env_if_set(fp, "LDFLAGS");
    write_env_if_set(fp, "PKG_CONFIG_PATH");

    /* Bloque 1: Primer error real */
    if (st->first_err_found && st->err_win_count > 0) {
        fprintf(fp, "\n## Primer error detectado (`%s`, linea %llu)\n```text\n",
                st->first_err_trigger, (unsigned long long)st->first_err_line_no);
        for (int i = 0; i < st->err_win_count; i++) {
            const cw_line_t *ln = &st->err_win[i];
            const char *mark = (ln->line_no == st->first_err_line_no) ? ">>" : "  ";
            fprintf(fp, "%s %6llu | %s\n", mark, (unsigned long long)ln->line_no, ln->text);
        }
        fprintf(fp, "```\n");
    }

    /* Bloque 2: Ultimas lineas de stderr (si aporta info nueva) */
    if (st->err_tail_count > 0) {
        uint64_t win_last = st->err_win_count > 0
                                ? st->err_win[st->err_win_count - 1].line_no
                                : 0;
        int start = (st->err_tail_count < CW_STDERR_TAIL_MAX) ? 0 : st->err_tail_head;
        int has_new = 0;
        for (int i = 0; i < st->err_tail_count; i++) {
            if (st->err_tail[(start + i) % CW_STDERR_TAIL_MAX].line_no > win_last) {
                has_new = 1;
                break;
            }
        }
        if (!st->first_err_found || has_new) {
            fprintf(fp, "\n## Ultimas lineas de stderr\n```text\n");
            for (int i = 0; i < st->err_tail_count; i++) {
                const cw_line_t *ln = &st->err_tail[(start + i) % CW_STDERR_TAIL_MAX];
                fprintf(fp, "%6llu | %s\n", (unsigned long long)ln->line_no, ln->text);
            }
            fprintf(fp, "```\n");
        }
    }

    /* Bloque 3: Cola final global si hubo salida posterior */
    if (st->tail_count > 0) {
        uint64_t win_last = st->err_win_count > 0
                                ? st->err_win[st->err_win_count - 1].line_no
                                : 0;
        int start = (st->tail_count < CW_TAIL_MAX) ? 0 : st->tail_head;
        uint64_t tail_last = st->tail[(st->tail_head - 1 + CW_TAIL_MAX) % CW_TAIL_MAX].line_no;
        if (!st->first_err_found || tail_last > win_last) {
            fprintf(fp, "\n## Cola final de salida\n```text\n");
            for (int i = 0; i < st->tail_count; i++) {
                const cw_line_t *ln = &st->tail[(start + i) % CW_TAIL_MAX];
                fprintf(fp, "%6llu | %s\n", (unsigned long long)ln->line_no, ln->text);
            }
            fprintf(fp, "```\n");
        }
    }

    /* Bloque 4: Auto-anexo de logs de configure / meson / cmake si son de esta ejecucion */
    if (file_is_recent("config.log", start_wall)) {
        append_config_log_excerpt(fp, "config.log");
    }
    if (file_is_recent("meson-logs/meson-log.txt", start_wall)) {
        append_file_tail(fp, "meson-logs/meson-log.txt", "Extracto de meson-log.txt", 35);
    }
    if (file_is_recent("CMakeFiles/CMakeError.log", start_wall)) {
        append_file_tail(fp, "CMakeFiles/CMakeError.log", "Extracto de CMakeError.log", 35);
    }

    fclose(fp);

    if (out_path && out_path_sz > 0) {
        snprintf(out_path, out_path_sz, "%s", path);
    }
    return 0;
}

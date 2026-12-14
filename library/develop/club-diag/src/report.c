#include "diag.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    double *vals;
    size_t  len;
    size_t  cap;
    double  sum;
    double  min_v;
    double  max_v;
} series_t;

static void series_push(series_t *sr, double v) {
    if (sr->len == 0) {
        sr->min_v = v;
        sr->max_v = v;
    } else {
        if (v < sr->min_v) sr->min_v = v;
        if (v > sr->max_v) sr->max_v = v;
    }
    sr->sum += v;
    if (sr->len == sr->cap) {
        size_t ncap = sr->cap ? sr->cap * 2 : 256;
        double *nv = realloc(sr->vals, ncap * sizeof(double));
        if (!nv) return;
        sr->vals = nv;
        sr->cap = ncap;
    }
    sr->vals[sr->len++] = v;
}

static int cmp_dbl(const void *a, const void *b) {
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da > db) - (da < db);
}

static double series_p95(series_t *sr) {
    if (sr->len == 0) return 0.0;
    qsort(sr->vals, sr->len, sizeof(double), cmp_dbl);
    size_t idx = (size_t)((double)(sr->len - 1) * 0.95);
    return sr->vals[idx];
}

static void series_print(const char *label, series_t *sr, const char *unit) {
    if (sr->len == 0) {
        printf("  %-14s sin datos\n", label);
        return;
    }
    double avg = sr->sum / (double)sr->len;
    double p95 = series_p95(sr);
    printf("  %-14s min=%6.1f%-3s  avg=%6.1f%-3s  p95=%6.1f%-3s  max=%6.1f%-3s  (n=%zu)\n",
           label, sr->min_v, unit, avg, unit, p95, unit, sr->max_v, unit, sr->len);
}

static void series_free(series_t *sr) {
    free(sr->vals);
    memset(sr, 0, sizeof(*sr));
}

static int parse_kv_double(const char *line, const char *key, double *out) {
    size_t klen = strlen(key);
    const char *p = line;
    while ((p = strstr(p, key)) != NULL) {
        if ((p == line || p[-1] == ' ') && p[klen] == '=') {
            char *end = NULL;
            double v = strtod(p + klen + 1, &end);
            if (end != p + klen + 1) { *out = v; return 0; }
        }
        p += klen;
    }
    return -1;
}

static int parse_kv_str(const char *line, const char *key, char *out, size_t sz) {
    size_t klen = strlen(key);
    const char *p = line;
    while ((p = strstr(p, key)) != NULL) {
        if ((p == line || p[-1] == ' ') && p[klen] == '=') {
            const char *v = p + klen + 1;
            size_t i = 0;
            while (v[i] && v[i] != ' ' && v[i] != '\n' && v[i] != '\r' && i + 1 < sz) {
                out[i] = v[i];
                i++;
            }
            out[i] = '\0';
            return 0;
        }
        p += klen;
    }
    return -1;
}

typedef struct {
    series_t cpu, iow, io_u, io_kb, agg, load, mem_av, temp, fan, pwr, psi_c, psi_m, psi_i, root;
    long samples;
    long n_ok, n_warn, n_fail;
    char first_ts[32], last_ts[32];
} report_acc_t;

static void ingest_metrics_file(const char *path, time_t cutoff, report_acc_t *a) {
    FILE *fp = fopen(path, "r");
    if (!fp) return;
    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        double ep = 0;
        if (parse_kv_double(line, "epoch", &ep) == 0 && cutoff > 0 && (time_t)ep < cutoff)
            continue;

        char ts[32] = "", st[16] = "";
        if (parse_kv_str(line, "ts", ts, sizeof(ts)) == 0) {
            if (!a->first_ts[0]) snprintf(a->first_ts, sizeof(a->first_ts), "%s", ts);
            snprintf(a->last_ts, sizeof(a->last_ts), "%s", ts);
        }
        if (parse_kv_str(line, "st", st, sizeof(st)) == 0) {
            if (strcmp(st, "ok") == 0) a->n_ok++;
            else if (strcmp(st, "warn") == 0) a->n_warn++;
            else if (strcmp(st, "fail") == 0) a->n_fail++;
        }
        a->samples++;

        double v = 0;
        if (parse_kv_double(line, "cpu", &v) == 0 && v >= 0.0)    series_push(&a->cpu, v);
        if (parse_kv_double(line, "iow", &v) == 0 && v >= 0.0)    series_push(&a->iow, v);
        if (parse_kv_double(line, "io_u", &v) == 0 && v >= 0.0)   series_push(&a->io_u, v);
        if (parse_kv_double(line, "io_kb", &v) == 0 && v >= 0.0)  series_push(&a->io_kb, v);
        if (parse_kv_double(line, "agg", &v) == 0 && v >= 0.0)    series_push(&a->agg, v);
        if (parse_kv_double(line, "load", &v) == 0 && v >= 0.0)   series_push(&a->load, v);
        if (parse_kv_double(line, "mem_av", &v) == 0 && v >= 0.0) series_push(&a->mem_av, v);
        if (parse_kv_double(line, "temp", &v) == 0 && v >= 0.0)   series_push(&a->temp, v);
        if (parse_kv_double(line, "fan", &v) == 0 && v >= 0.0)    series_push(&a->fan, v);
        if (parse_kv_double(line, "pwr", &v) == 0 && v >= 0.0)    series_push(&a->pwr, v);
        if (parse_kv_double(line, "psi_c", &v) == 0 && v >= 0.0)  series_push(&a->psi_c, v);
        if (parse_kv_double(line, "psi_m", &v) == 0 && v >= 0.0)  series_push(&a->psi_m, v);
        if (parse_kv_double(line, "psi_i", &v) == 0 && v >= 0.0)  series_push(&a->psi_i, v);
        if (parse_kv_double(line, "root", &v) == 0 && v >= 0.0)   series_push(&a->root, v);
    }
    fclose(fp);
}

int diag_print_report(const char *metrics_path, const char *boot_last_path,
                      const char *error_dir, int hours, int color) {
    const char *b_on = color ? "\033[1m" : "";
    const char *dim  = color ? "\033[2m" : "";
    const char *rst  = color ? "\033[0m" : "";

    time_t now = time(NULL);
    time_t cutoff = (hours > 0) ? (now - (time_t)hours * 3600) : 0;

    report_acc_t acc;
    memset(&acc, 0, sizeof(acc));

    /* Include rotated .1 log first if present so 24h+ windows cross rotations smoothly */
    char prev_path[320];
    snprintf(prev_path, sizeof(prev_path), "%s.1", metrics_path);
    ingest_metrics_file(prev_path, cutoff, &acc);
    ingest_metrics_file(metrics_path, cutoff, &acc);

    printf("%s=== Informe codeclub (ultimas %dh) ===%s\n", b_on, hours, rst);

    if (acc.samples == 0) {
        printf("  %sSin muestras en %s (activa tasks/metrics.sh o ejecuta: club-diag --log)%s\n",
               dim, metrics_path, rst);
    } else {
        printf("  Ventana: %s -> %s  (%ld muestras: ok=%ld warn=%ld fail=%ld)\n\n",
               acc.first_ts, acc.last_ts, acc.samples, acc.n_ok, acc.n_warn, acc.n_fail);
        series_print("CPU uso",     &acc.cpu,    "%");
        series_print("CPU iowait",  &acc.iow,    "%");
        series_print("Disk I/O",    &acc.io_u,   "%");
        series_print("I/O rate",    &acc.io_kb,  "K/s");
        series_print("Agg CPU+IO",  &acc.agg,    "%");
        series_print("Load 1m",     &acc.load,   "");
        series_print("RAM avail",   &acc.mem_av, "%");
        series_print("Temp CPU",    &acc.temp,   "C");
        series_print("Fan max",     &acc.fan,    "RPM");
        series_print("Potencia",    &acc.pwr,    "W");
        series_print("PSI cpu",     &acc.psi_c,  "%");
        series_print("PSI mem",     &acc.psi_m,  "%");
        series_print("PSI io",      &acc.psi_i,  "%");
        series_print("Disco / free",&acc.root,   "%");
    }

    /* Last boot summary */
    if (boot_last_path && boot_last_path[0]) {
        FILE *bf = fopen(boot_last_path, "r");
        if (bf) {
            printf("\n  %sUltimo arranque (%s):%s\n", b_on, boot_last_path, rst);
            char line[256];
            while (fgets(line, sizeof(line), bf)) {
                if (strncmp(line, "BOOT_STATE=", 11) == 0 ||
                    strncmp(line, "KERNEL=", 7) == 0 ||
                    strncmp(line, "PREFLIGHT=", 10) == 0 ||
                    strncmp(line, "DIAG_STATUS=", 12) == 0 ||
                    strncmp(line, "DIAG_ISSUES=", 12) == 0 ||
                    strncmp(line, "CLOCKSOURCE=", 12) == 0 ||
                    strncmp(line, "GPU_DRIVER=", 11) == 0 ||
                    strncmp(line, "TIME_SYNC=", 10) == 0) {
                    printf("    %s", line);
                }
            }
            fclose(bf);
        }
    }

    /* Error reports count */
    if (error_dir && error_dir[0]) {
        DIR *ed = opendir(error_dir);
        if (ed) {
            int ec = 0;
            struct dirent *de;
            while ((de = readdir(ed)) != NULL) {
                size_t l = strlen(de->d_name);
                if (l > 7 && strcmp(de->d_name + l - 7, ".report") == 0) ec++;
            }
            closedir(ed);
            printf("\n  %sIncidentes en %s:%s %d\n", b_on, error_dir, rst, ec);
        }
    }

    series_free(&acc.cpu);
    series_free(&acc.iow);
    series_free(&acc.io_u);
    series_free(&acc.io_kb);
    series_free(&acc.agg);
    series_free(&acc.load);
    series_free(&acc.mem_av);
    series_free(&acc.temp);
    series_free(&acc.fan);
    series_free(&acc.pwr);
    series_free(&acc.psi_c);
    series_free(&acc.psi_m);
    series_free(&acc.psi_i);
    series_free(&acc.root);
    return (acc.n_fail > 0) ? 2 : (acc.n_warn > 0 ? 1 : 0);
}

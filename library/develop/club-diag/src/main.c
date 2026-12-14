#include "diag.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef enum {
    MODE_HUMAN = 0,
    MODE_ENV,
    MODE_COMPACT,
    MODE_LOG,
    MODE_TOP,
    MODE_SENSORS,
    MODE_PROJECTS,
    MODE_REPORT
} run_mode_t;

static volatile sig_atomic_t g_stop = 0;

static void on_sigint(int sig) {
    (void)sig;
    g_stop = 1;
}

static void usage(const char *prog) {
    printf("club-diag %s - Diagnostico unificado y telemetria ligera para codeclub\n\n", CLUB_DIAG_VERSION);
    printf("Uso: %s [opciones]\n", prog);
    printf("  (sin flags)         Diagnostico humano completo (exit: 0=OK, 1=WARN, 2=FAIL)\n");
    printf("  --env               Salida KEY=VALUE para /run/club/diag.env (rapido por defecto)\n");
    printf("  --compact           Resumen denso para /var/club/error/*.report\n");
    printf("  --log               1 linea logfmt para /var/log/club/metrics.log\n");
    printf("  --top               Servicios cgroup2 + Proyectos PR-200 + Top CPU/RAM + D/Z\n");
    printf("  --projects          KPIs live/1m de CPU, I/O, RAM y disco por proyecto PR-200 y general\n");
    printf("  --sensors           Lista todos los sensores termicos (CPU/GPU/DISK) y el primario activo\n");
    printf("  --temp-sensor <id>  Fuerza sensor termico primario (o 'auto') para esta ejecucion\n");
    printf("  --report [horas]    Informe historico min/avg/p95/max (defecto: 24h)\n");
    printf("  --watch [seg]       Refresco periodico en pantalla (humano, --top o --projects, defecto: 2s)\n");
    printf("  --fast              Sin ventana de muestreo (<5ms, ideal para boot)\n");
    printf("  --sample-ms <ms>    Ventana de muestreo CPU/RAPL en ms (defecto: 150)\n");
    printf("  -c, --conf <ruta>   Contrato de hardware (defecto: /etc/club/local/diag.conf)\n");
    printf("  --metrics <ruta>    Fichero metrics.log para --report\n");
    printf("  --no-color          Desactiva colores ANSI\n");
    printf("  -V, --version       Muestra version\n");
    printf("  -h, --help          Muestra esta ayuda\n");
}

int main(int argc, char **argv) {
    run_mode_t mode = MODE_HUMAN;
    int sample_ms = -1; /* -1 = auto per mode */
    int watch_sec = 0;
    int report_hours = 24;
    int color = isatty(STDOUT_FILENO);

    const char *conf_path = getenv("CLUB_DIAG_CONF");
    if (!conf_path || !conf_path[0]) conf_path = "/etc/club/local/diag.conf";
    const char *temp_sensor_cli = NULL;

    const char *club_log = getenv("CLUB_LOG");
    const char *club_var = getenv("CLUB_VAR");
    char default_metrics[256], default_boot_last[256], default_error_dir[256];
    snprintf(default_metrics,   sizeof(default_metrics),   "%s/metrics.log", (club_log && club_log[0]) ? club_log : "/var/log/club");
    snprintf(default_boot_last, sizeof(default_boot_last), "%s/boot.last",   (club_var && club_var[0]) ? club_var : "/var/club");
    snprintf(default_error_dir, sizeof(default_error_dir), "%s/error",       (club_var && club_var[0]) ? club_var : "/var/club");

    const char *metrics_path   = default_metrics;
    const char *boot_last_path = default_boot_last;
    const char *error_dir      = default_error_dir;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            usage(argv[0]);
            return 0;
        } else if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            printf("club-diag %s\n", CLUB_DIAG_VERSION);
            return 0;
        } else if (strcmp(a, "--env") == 0) {
            mode = MODE_ENV;
        } else if (strcmp(a, "--compact") == 0) {
            mode = MODE_COMPACT;
        } else if (strcmp(a, "--log") == 0) {
            mode = MODE_LOG;
        } else if (strcmp(a, "--top") == 0) {
            mode = MODE_TOP;
        } else if (strcmp(a, "--sensors") == 0) {
            mode = MODE_SENSORS;
        } else if (strcmp(a, "--projects") == 0) {
            mode = MODE_PROJECTS;
        } else if (strcmp(a, "--temp-sensor") == 0 && i + 1 < argc) {
            temp_sensor_cli = argv[++i];
        } else if (strcmp(a, "--check") == 0) {
            mode = MODE_HUMAN;
        } else if (strcmp(a, "--report") == 0) {
            mode = MODE_REPORT;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                report_hours = atoi(argv[++i]);
                if (report_hours <= 0) report_hours = 24;
            }
        } else if (strcmp(a, "--watch") == 0) {
            watch_sec = 2;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                watch_sec = atoi(argv[++i]);
                if (watch_sec < 1) watch_sec = 1;
            }
        } else if (strcmp(a, "--fast") == 0) {
            sample_ms = 0;
        } else if (strcmp(a, "--sample-ms") == 0 && i + 1 < argc) {
            sample_ms = atoi(argv[++i]);
            if (sample_ms < 0) sample_ms = 0;
        } else if ((strcmp(a, "-c") == 0 || strcmp(a, "--conf") == 0) && i + 1 < argc) {
            conf_path = argv[++i];
        } else if (strcmp(a, "--metrics") == 0 && i + 1 < argc) {
            metrics_path = argv[++i];
        } else if (strcmp(a, "--no-color") == 0) {
            color = 0;
        } else {
            fprintf(stderr, "club-diag: opcion desconocida '%s'\n", a);
            usage(argv[0]);
            return 2;
        }
    }

    if (mode == MODE_REPORT) {
        return diag_print_report(metrics_path, boot_last_path, error_dir, report_hours, color);
    }

    diag_conf_t conf;
    diag_conf_defaults(&conf);
    diag_conf_load(&conf, conf_path);
    if (temp_sensor_cli && temp_sensor_cli[0]) {
        snprintf(conf.temp_sensor, sizeof(conf.temp_sensor), "%s", temp_sensor_cli);
    }

    if (sample_ms < 0) {
        if (mode == MODE_ENV || mode == MODE_COMPACT || mode == MODE_SENSORS) sample_ms = 0;
        else if (mode == MODE_TOP || mode == MODE_PROJECTS) sample_ms = 250;
        else sample_ms = 150;
    }

    int want_procs = (mode == MODE_TOP);

    if (watch_sec > 0) {
        signal(SIGINT, on_sigint);
        signal(SIGTERM, on_sigint);
        while (!g_stop) {
            diag_snap_t snap;
            diag_collect(&snap, &conf, sample_ms, want_procs);
            diag_evaluate(&snap, &conf);
            if (isatty(STDOUT_FILENO)) printf("\033[2J\033[H");
            if (mode == MODE_TOP) diag_print_top(&snap, color);
            else if (mode == MODE_PROJECTS) diag_print_projects(&snap, color);
            else if (mode == MODE_SENSORS) diag_print_sensors(&snap, color);
            else diag_print_human(&snap, color);
            fflush(stdout);
            for (int t = 0; t < watch_sec && !g_stop; t++) sleep(1);
        }
        return 0;
    }

    diag_snap_t snap;
    diag_collect(&snap, &conf, sample_ms, want_procs);
    diag_evaluate(&snap, &conf);

    switch (mode) {
        case MODE_HUMAN:    diag_print_human(&snap, color); break;
        case MODE_ENV:      diag_print_env(&snap); break;
        case MODE_COMPACT:  diag_print_compact(&snap); break;
        case MODE_LOG:      diag_print_log(&snap); break;
        case MODE_TOP:      diag_print_top(&snap, color); break;
        case MODE_SENSORS:  diag_print_sensors(&snap, color); break;
        case MODE_PROJECTS: diag_print_projects(&snap, color); break;
        case MODE_REPORT:   break;
    }

    return (int)snap.overall;
}

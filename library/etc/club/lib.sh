# /etc/club/lib.sh - Utilidades mínimas POSIX para init (BusyBox ash compatible)

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
CLUB_VAR="${CLUB_VAR:-/var/club}"
CLUB_LOG="${CLUB_LOG:-/var/log/club}"

c_rst='\033[0m'
c_br='\033[1m'
c_dim='\033[2m'
c_red='\033[31m'
c_grn='\033[32m'
c_yel='\033[33m'

club_now() {
    date '+%F %T' 2>/dev/null || echo '-'
}

club_epoch() {
    date +%s 2>/dev/null || echo 0
}

say() {
    _t="$1"
    _e="${2:-🧾}"
    _d="${3:-}"
    if [ -n "$_d" ]; then
        printf "  %s  | ${c_br}%s${c_rst}\n      | ${c_dim}%s${c_rst}\n" "$_e" "$_t" "$_d"
    else
        printf "  %s  | ${c_br}%s${c_rst}\n" "$_e" "$_t"
    fi
    if [ -n "${CLUB_BOOT_LOG:-}" ] && [ -d "$(dirname "$CLUB_BOOT_LOG")" ] && [ -w "$(dirname "$CLUB_BOOT_LOG")" ]; then
        printf '[%s] %s | %s%s\n' "$(club_now)" "$_e" "$_t" "${_d:+ :: $_d}" >> "$CLUB_BOOT_LOG" 2>/dev/null || true
    fi
}

say_ok()   { say "$1" "✅" "${2:-}"; }
say_warn() { say "$1" "⚠️" "${2:-}" >&2; }
say_err()  { say "$1" "❌" "${2:-}" >&2; }

# Señal ligera hacia club-term (FIFO si está activo; fallback a traza en stdout)
# Uso: club_toast <icono|ok|warn|fail|net|...> <titulo> [mensaje]
club_toast() {
    _ti="${1:-info}"
    _tt="${2:-codeclub}"
    _tm="${3:-}"
    if [ -n "$_tm" ]; then
        _line="club-term-toast:${_ti},${_tt},${_tm}"
    else
        _line="club-term-toast:${_ti},${_tt}"
    fi
    if [ -p "$CLUB_RUN/term.fifo" ] && [ -w "$CLUB_RUN/term.fifo" ]; then
        printf '%s\n' "$_line" > "$CLUB_RUN/term.fifo" 2>/dev/null || printf '%s\n' "$_line"
    else
        printf '%s\n' "$_line"
    fi
}

club_load_conf() {
    [ -f "$CLUB_ETC/host.conf" ]       && . "$CLUB_ETC/host.conf"
    [ -f "$CLUB_ETC/local/host.conf" ] && . "$CLUB_ETC/local/host.conf"
    return 0
}

# Devuelve un directorio escribible para logs (fallback a /run si /var/log está RO o aún no montado)
club_log_dir() {
    _sub="${1:-}"
    _base="$CLUB_LOG"
    if ! ( mkdir -p "$_base" 2>/dev/null && [ -w "$_base" ] ); then
        _base="$CLUB_RUN/log"
        mkdir -p "$_base" 2>/dev/null
    fi
    if [ -n "$_sub" ]; then
        mkdir -p "$_base/$_sub" 2>/dev/null
        printf '%s' "$_base/$_sub"
    else
        printf '%s' "$_base"
    fi
}

# Registra estado de una etapa en /run/club/boot/<stage>.state
club_stage_set() {
    _st_name="$1"
    _st_val="$2"
    _st_det="${3:-}"
    mkdir -p "$CLUB_RUN/boot" 2>/dev/null || return 0
    printf '%s|%s|%s\n' "$_st_val" "$(club_epoch)" "$_st_det" > "$CLUB_RUN/boot/${_st_name}.state" 2>/dev/null || true
}

# Guarda o actualiza una clave KEY=VALUE en /run/club/diag.env
club_diag_set() {
    _dk="$1"
    _dv="$2"
    mkdir -p "$CLUB_RUN" 2>/dev/null || return 0
    _df="$CLUB_RUN/diag.env"
    if [ -f "$_df" ]; then
        grep -v "^${_dk}=" "$_df" > "${_df}.tmp" 2>/dev/null || true
        mv -f "${_df}.tmp" "$_df" 2>/dev/null || true
    fi
    printf '%s=%s\n' "$_dk" "$_dv" >> "$_df" 2>/dev/null || true
}

# Refresca /run/club/diag.env usando club-diag (conserva claves de etapas como TIME_SYNC/DATA_STATE)
# Devuelve el código de club-diag (0=ok, 1=warn, 2=fail) o 127 si no está instalado.
club_diag_refresh() {
    command -v club-diag >/dev/null 2>&1 || return 127
    mkdir -p "$CLUB_RUN" 2>/dev/null || return 0
    _df="$CLUB_RUN/diag.env"
    _new="$CLUB_RUN/diag.env.new"

    CLUB_HOSTNAME="${CLUB_HOSTNAME:-codeclub}" \
    CLUB_ROLE="${CLUB_ROLE:-server}" \
    CLUB_MIN_RAM_MB="${CLUB_MIN_RAM_MB:-0}" \
    CLUB_MIN_ROOT_MB="${CLUB_MIN_ROOT_MB:-50}" \
    CLUB_TIME_MIN_YEAR="${CLUB_TIME_MIN_YEAR:-2025}" \
    CLUB_NET_IFACE="${CLUB_NET_IFACE:-}" \
    CLUB_DATA_MOUNTS="${CLUB_DATA_MOUNTS:-}" \
    CLUB_DIAG_CONF="${CLUB_DIAG_CONF:-$CLUB_ETC/local/diag.conf}" \
        club-diag --env --fast > "$_new" 2>/dev/null
    _rc=$?

    if [ -s "$_new" ]; then
        if [ -f "$_df" ]; then
            while IFS= read -r _line; do
                [ -n "$_line" ] || continue
                _k="${_line%%=*}"
                grep -q "^${_k}=" "$_new" 2>/dev/null || printf '%s\n' "$_line" >> "$_new"
            done < "$_df"
        fi
        mv -f "$_new" "$_df" 2>/dev/null || true
    else
        rm -f "$_new" 2>/dev/null || true
    fi
    return $_rc
}

# Añade una muestra compacta a metrics.log (usa /run/club/log como fallback temprano)
club_metrics_sample() {
    [ "${CLUB_METRICS_ENABLED:-1}" = "1" ] || return 0
    command -v club-diag >/dev/null 2>&1 || return 0
    _mdir="$(club_log_dir)"
    _mfile="$_mdir/metrics.log"
    CLUB_HOSTNAME="${CLUB_HOSTNAME:-codeclub}" \
    CLUB_ROLE="${CLUB_ROLE:-server}" \
    CLUB_DIAG_CONF="${CLUB_DIAG_CONF:-$CLUB_ETC/local/diag.conf}" \
        club-diag --log >> "$_mfile" 2>/dev/null || true
    return 0
}

# Genera un reporte de incidente en /var/club/error/ (fallback a /run/club/error/ si /var aún no está listo)
club_error_report() {
    _scope="$1"
    _name="$2"
    _summary="$3"
    _src_log="${4:-}"

    _edir="$CLUB_VAR/error"
    if ! ( mkdir -p "$_edir" 2>/dev/null && [ -w "$_edir" ] ); then
        _edir="$CLUB_RUN/error"
        mkdir -p "$_edir" 2>/dev/null || return 0
    fi

    _stamp="$(date '+%Y%m%d-%H%M%S' 2>/dev/null || echo '00000000-000000')"
    _rep="$_edir/${_stamp}_${_scope}_${_name}.report"

    {
        printf 'time: %s\n' "$(club_now)"
        printf 'host: %s (%s)\n' "${CLUB_HOSTNAME:-?}" "${CLUB_ROLE:-?}"
        printf 'scope: %s\n' "$_scope"
        printf 'unit: %s\n' "$_name"
        printf 'summary: %s\n' "$_summary"
        if command -v club-diag >/dev/null 2>&1; then
            printf '\n--- club-diag ---\n'
            CLUB_DIAG_CONF="${CLUB_DIAG_CONF:-$CLUB_ETC/local/diag.conf}" \
                club-diag --compact --fast 2>/dev/null || true
        else
            printf '\n--- memory ---\n'
            grep -E '^(MemTotal|MemFree|MemAvailable):' /proc/meminfo 2>/dev/null || true
            printf '\n--- disk ---\n'
            df -h / 2>/dev/null || true
        fi
        if [ -n "$_src_log" ] && [ -r "$_src_log" ]; then
            printf '\n--- tail %s ---\n' "$_src_log"
            tail -c 16384 "$_src_log" 2>/dev/null | tail -n 50 2>/dev/null || true
        fi
    } > "$_rep" 2>/dev/null || true
}

# Vuelca logs tempranos, errores y diagnóstico de /run/club a /var/club y /var/log/club
# Seguro de llamar tras montar discos (20_data.sh) y al finalizar init
club_persist_sync() {
    # 1. Volcar boot.log y metrics.log tempranos de /run/club/log a /var/log/club
    if mkdir -p "$CLUB_LOG" 2>/dev/null && [ -w "$CLUB_LOG" ]; then
        if [ -f "$CLUB_RUN/log/boot.log" ] && [ "$CLUB_RUN/log/boot.log" != "$CLUB_LOG/boot.log" ]; then
            cat "$CLUB_RUN/log/boot.log" >> "$CLUB_LOG/boot.log" 2>/dev/null || true
            : > "$CLUB_RUN/log/boot.log" 2>/dev/null || true
        fi
        if [ -f "$CLUB_RUN/log/metrics.log" ] && [ "$CLUB_RUN/log/metrics.log" != "$CLUB_LOG/metrics.log" ]; then
            cat "$CLUB_RUN/log/metrics.log" >> "$CLUB_LOG/metrics.log" 2>/dev/null || true
            : > "$CLUB_RUN/log/metrics.log" 2>/dev/null || true
        fi
    fi

    # 2. Volcar reportes de error tempranos a /var/club/error
    if mkdir -p "$CLUB_VAR/error" 2>/dev/null && [ -w "$CLUB_VAR/error" ]; then
        for _ef in "$CLUB_RUN"/error/*.report; do
            [ -f "$_ef" ] || continue
            mv -f "$_ef" "$CLUB_VAR/error/" 2>/dev/null || cp -f "$_ef" "$CLUB_VAR/error/" 2>/dev/null || true
        done
    fi

    # 3. Guardar snapshot del diagnóstico y etapas en /var/club/boot.last
    if mkdir -p "$CLUB_VAR" 2>/dev/null && [ -w "$CLUB_VAR" ]; then
        {
            printf '# codeclub boot snapshot (%s)\n' "$(club_now)"
            printf 'BOOT_STATE=%s\n' "$(cat "$CLUB_RUN/boot.state" 2>/dev/null || echo 'booting')"
            [ -f "$CLUB_RUN/diag.env" ] && cat "$CLUB_RUN/diag.env"
            printf '\n# stages\n'
            for _sf in "$CLUB_RUN"/boot/*.state; do
                [ -f "$_sf" ] || continue
                printf '%s=%s\n' "$(basename "$_sf" .state)" "$(cat "$_sf" 2>/dev/null)"
            done
        } > "$CLUB_VAR/boot.last" 2>/dev/null || true
    fi
    return 0
}

club_is_alive() {
    [ -n "${1:-}" ] || return 1
    kill -0 "$1" 2>/dev/null || return 1
    if [ -r "/proc/$1/stat" ]; then
        case "$(cat "/proc/$1/stat" 2>/dev/null)" in
            *") Z "*) return 1 ;;
        esac
    fi
    return 0
}

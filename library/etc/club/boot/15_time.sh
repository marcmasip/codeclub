#!/bin/sh
# 15_time.sh - Sincronización horaria síncrona con timeout antes de montar datos
# Override por máquina: /etc/club/local/time.sh

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
. "$CLUB_ETC/lib.sh"
club_load_conf

# Ejecuta un comando con timeout acotado sin depender de GNU timeout (POSIX puro)
_time_run_bounded() {
    _lim="$1"
    shift
    "$@" >/dev/null 2>&1 &
    _pid=$!
    _i=0
    while kill -0 "$_pid" 2>/dev/null; do
        if [ "$_i" -ge "$_lim" ]; then
            kill -TERM "$_pid" 2>/dev/null || true
            sleep 1
            kill -KILL "$_pid" 2>/dev/null || true
            wait "$_pid" 2>/dev/null || true
            return 124
        fi
        sleep 1
        _i=$((_i + 1))
    done
    wait "$_pid"
    return $?
}

time_sync_once() {
    _host="${1:-${CLUB_NTP_HOST:-pool.ntp.org}}"
    _wait="${2:-${CLUB_TIME_WAIT:-10}}"

    if command -v chronyd >/dev/null 2>&1; then
        _time_run_bounded "$_wait" chronyd -q "server $_host iburst" && return 0
    elif command -v ntpd >/dev/null 2>&1; then
        _time_run_bounded "$_wait" ntpd -n -q -p "$_host" && return 0
    elif command -v sntp >/dev/null 2>&1; then
        _time_run_bounded "$_wait" sntp -S "$_host" && return 0
    else
        say_warn "Sin cliente NTP (chronyd/ntpd/sntp)"
        return 2
    fi
    return 1
}

start() {
    _min_y="${CLUB_TIME_MIN_YEAR:-2025}"
    _sync_mode="rtc"

    if time_sync_once "${CLUB_NTP_HOST:-pool.ntp.org}" "${CLUB_TIME_WAIT:-10}"; then
        _sync_mode="ntp"
        say_ok "Hora sincronizada (NTP)" "$(club_now)"
    else
        say_warn "NTP no disponible en arranque" "usando reloj local: $(club_now)"
    fi

    _year="$(date +%Y 2>/dev/null || echo 0)"
    club_diag_set "TIME_BOOT" "$(date '+%Y-%m-%dT%H:%M:%S' 2>/dev/null || echo '?')"

    if [ "${_year:-0}" -lt "$_min_y" ]; then
        club_diag_set "TIME_SYNC" "invalid"
        say_err "Reloj fuera de rango" "año=$_year < mínimo=$_min_y"
        return 1
    fi

    club_diag_set "TIME_SYNC" "$_sync_mode"
    return 0
}

stop() {
    return 0
}

status() {
    _ts="$(grep '^TIME_SYNC=' "$CLUB_RUN/diag.env" 2>/dev/null | cut -d= -f2)"
    printf "  now=%s sync=%s\n" "$(club_now)" "${_ts:-unknown}"
}

[ -f "$CLUB_ETC/local/time.sh" ] && . "$CLUB_ETC/local/time.sh"
. "$CLUB_ETC/unit.sh"

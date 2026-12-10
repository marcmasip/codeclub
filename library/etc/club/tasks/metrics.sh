#!/bin/sh
# /etc/club/tasks/metrics.sh - Muestreo ligero de telemetría hacia /var/log/club/metrics.log
# Invocado periódicamente vía crond (ej. cada 5 min) o manual: club start metrics

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
CLUB_VAR="${CLUB_VAR:-/var/club}"
CLUB_LOG="${CLUB_LOG:-/var/log/club}"
. "$CLUB_ETC/lib.sh"
club_load_conf

start() {
    [ "${CLUB_METRICS_ENABLED:-1}" = "1" ] || return 0
    if ! command -v club-diag >/dev/null 2>&1; then
        say_warn "club-diag no encontrado en PATH"
        return 1
    fi
    club_metrics_sample
}

stop() {
    return 0
}

status() {
    _mf="$CLUB_LOG/metrics.log"
    [ -f "$_mf" ] || _mf="$CLUB_RUN/log/metrics.log"
    if [ -f "$_mf" ]; then
        _lines="$(wc -l < "$_mf" 2>/dev/null | tr -d ' ')"
        _sz="$(wc -c < "$_mf" 2>/dev/null | tr -d ' ')"
        printf "  file=%s  samples=%s  size=%sKB\n" "$_mf" "${_lines:-0}" "$(( (${_sz:-0} + 1023) / 1024 ))"
        tail -n 3 "$_mf" 2>/dev/null | sed 's/^/  /'
    else
        printf "  sin muestras aún (%s/metrics.log)\n" "$CLUB_LOG"
    fi
}

. "$CLUB_ETC/unit.sh"

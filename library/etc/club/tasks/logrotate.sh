#!/bin/sh
# /etc/club/tasks/logrotate.sh - Rotación nativa POSIX (copytruncate) para Server Edition
# Rota /var/log/club/**/*.log, /home/*/log/*.log y /home/*/log/*/*.log sin reiniciar demonios ni contenedores.
# Override opcional por usuario o subcarpeta: /home/<user>/log/.rotate.conf (MAX_MB, KEEP, COMPRESS)

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
CLUB_VAR="${CLUB_VAR:-/var/club}"
CLUB_LOG="${CLUB_LOG:-/var/log/club}"
. "$CLUB_ETC/lib.sh"
club_load_conf

_rotate_one() {
    _file="$1"
    _max_mb="$2"
    _keep="$3"
    _comp="$4"

    [ -f "$_file" ] && [ ! -L "$_file" ] || return 0
    _max_bytes=$((_max_mb * 1024 * 1024))
    _sz="$(wc -c < "$_file" 2>/dev/null | tr -d ' ')"
    [ "${_sz:-0}" -ge "$_max_bytes" ] || return 0

    _ext=""
    [ "$_comp" = "1" ] && command -v gzip >/dev/null 2>&1 && _ext=".gz"

    # Desplazar históricos: .N-1 -> .N
    _i="$_keep"
    while [ "$_i" -gt 1 ]; do
        _prev=$((_i - 1))
        if [ -f "${_file}.${_prev}${_ext}" ]; then
            mv -f "${_file}.${_prev}${_ext}" "${_file}.${_i}${_ext}"
        fi
        _i="$_prev"
    done

    # copytruncate: preserva inodo, dueño, permisos y descriptores O_APPEND abiertos
    if cp -p "$_file" "${_file}.1" 2>/dev/null; then
        : > "$_file"
        if [ -n "$_ext" ]; then
            gzip -f "${_file}.1" 2>/dev/null || true
        fi
        _ROTATED=$((_ROTATED + 1))
    fi
}

_rotate_dir() {
    _dir="$1"
    _d_max="${2:-${CLUB_LOG_MAX_MB:-20}}"
    _d_keep="${3:-${CLUB_LOG_KEEP:-7}}"
    _d_comp="${4:-${CLUB_LOG_COMPRESS:-0}}"
    [ -d "$_dir" ] || return 0

    if [ -f "$_dir/.rotate.conf" ]; then
        MAX_MB="" KEEP="" COMPRESS=""
        # shellcheck disable=SC1090
        . "$_dir/.rotate.conf"
        [ -n "${MAX_MB:-}" ]   && _d_max="$MAX_MB"
        [ -n "${KEEP:-}" ]     && _d_keep="$KEEP"
        [ -n "${COMPRESS:-}" ] && _d_comp="$COMPRESS"
    fi

    for _f in "$_dir"/*.log; do
        [ -f "$_f" ] || continue
        _rotate_one "$_f" "$_d_max" "$_d_keep" "$_d_comp"
    done
}

start() {
    [ "${CLUB_ROLE:-server}" = "server" ] || return 0
    _ROTATED=0

    # Logs del sistema club
    _rotate_dir "$CLUB_LOG"
    _rotate_dir "$CLUB_LOG/svc"
    _rotate_dir "$CLUB_LOG/project"

    # Logs nativos de usuarios y proyectos en /home/<user>/log/ (y 1 nivel de subcarpetas)
    for _udir in /home/*/log; do
        [ -d "$_udir" ] || continue
        _rotate_dir "$_udir"
        _u_max="$_d_max"
        _u_keep="$_d_keep"
        _u_comp="$_d_comp"
        for _sdir in "$_udir"/*; do
            [ -d "$_sdir" ] && [ ! -L "$_sdir" ] || continue
            _rotate_dir "$_sdir" "$_u_max" "$_u_keep" "$_u_comp"
        done
    done

    mkdir -p "$CLUB_RUN" 2>/dev/null || true
    printf '%s rotated=%s\n' "$(club_now)" "$_ROTATED" > "$CLUB_RUN/logrotate.last" 2>/dev/null || true
    say_ok "logrotate" "rotados=$_ROTATED (max=${CLUB_LOG_MAX_MB:-20}MB keep=${CLUB_LOG_KEEP:-7} gz=${CLUB_LOG_COMPRESS:-0})"
}

stop() {
    return 0
}

status() {
    _last="$(cat "$CLUB_RUN/logrotate.last" 2>/dev/null || echo 'nunca')"
    printf "  policy: max=%sMB keep=%s compress=%s  last=%s\n" \
        "${CLUB_LOG_MAX_MB:-20}" "${CLUB_LOG_KEEP:-7}" "${CLUB_LOG_COMPRESS:-0}" "$_last"
    for _p in "$CLUB_LOG"/*.log "$CLUB_LOG"/svc/*.log "$CLUB_LOG"/project/*.log /home/*/log/*.log /home/*/log/*/*.log; do
        [ -f "$_p" ] || continue
        _sz="$(wc -c < "$_p" 2>/dev/null | tr -d ' ')"
        printf "  %8s KB  %s\n" "$(( (${_sz:-0} + 1023) / 1024 ))" "$_p"
    done
}

. "$CLUB_ETC/unit.sh"

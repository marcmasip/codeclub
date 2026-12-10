#!/bin/sh
# 50_project.sh - Arranque/parada de proyectos PR-200 (/home/<proj>/checkout/<subproj>/prod.sh)
# Override por máquina: /etc/club/local/projects.sh (o CLUB_PROJECTS en local/host.conf)

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
CLUB_VAR="${CLUB_VAR:-/var/club}"
. "$CLUB_ETC/lib.sh"
club_load_conf

_proj_list() {
    # Primero los listados explícitamente en CLUB_PROJECTS (ej. vhosts/traefik primero)
    _seen=" "
    for _p in ${CLUB_PROJECTS:-}; do
        [ -x "$_p" ] || continue
        printf '%s\n' "$_p"
        _seen="${_seen}${_p} "
    done

    # Luego autodescubrimiento de /home/*/checkout/*/prod.sh sin duplicar
    for _p in /home/*/checkout/*/prod.sh; do
        [ -x "$_p" ] || continue
        case "$_seen" in
            *" $_p "*) continue ;;
        esac
        printf '%s\n' "$_p"
        _seen="${_seen}${_p} "
    done
}

_proj_label() {
    _dir="$(dirname "$1")"
    printf '%s/%s' "$(basename "$(dirname "$(dirname "$_dir")")")" "$(basename "$_dir")"
}

_proj_key() {
    _proj_label "$1" | tr '/' '_'
}

_proj_run() {
    _p="$1"
    _act="$2"
    _dir="$(dirname "$_p")"
    _label="$(_proj_label "$_p")"
    _key="$(_proj_key "$_p")"
    _logdir="$(club_log_dir project)"
    _logfile="$_logdir/${_key}.log"
    _stdir="$CLUB_RUN/project"
    mkdir -p "$_stdir" 2>/dev/null || true

    say "project $_act" "🐳" "$_label"
    printf '[%s] === %s %s ===\n' "$(club_now)" "$_label" "$_act" >> "$_logfile"

    if ( cd "$_dir" && ./prod.sh "$_act" ) >> "$_logfile" 2>&1; then
        case "$_act" in
            start) echo "up" > "$_stdir/${_key}.state" ;;
            stop)  echo "stopped" > "$_stdir/${_key}.state" ;;
        esac
        return 0
    else
        _rc=$?
        echo "failed" > "$_stdir/${_key}.state"
        club_error_report "project" "$_key" "prod.sh $_act falló (rc=$_rc) en $_dir" "$_logfile"
        return $_rc
    fi
}

start() {
    [ "${CLUB_ROLE:-server}" = "server" ] || return 0
    _fail=0
    for _p in $(_proj_list); do
        if ! _proj_run "$_p" start; then
            say_warn "project start falló" "$_p"
            _fail=1
        fi
    done
    return $_fail
}

stop() {
    [ "${CLUB_ROLE:-server}" = "server" ] || return 0
    _rev=""
    for _p in $(_proj_list); do
        _rev="$_p $_rev"
    done
    for _p in $_rev; do
        _proj_run "$_p" stop || say_warn "project stop falló" "$_p"
    done
}

status() {
    _any=0
    for _p in $(_proj_list); do
        _any=1
        _label="$(_proj_label "$_p")"
        _key="$(_proj_key "$_p")"
        _st="$(cat "$CLUB_RUN/project/${_key}.state" 2>/dev/null || echo 'unknown')"
        printf "  %-18s %-10s %s\n" "$_label" "$_st" "$_p"
    done
    [ "$_any" -eq 0 ] && printf "  (sin proyectos descubiertos)\n"
    return 0
}

[ -f "$CLUB_ETC/local/projects.sh" ] && . "$CLUB_ETC/local/projects.sh"
. "$CLUB_ETC/unit.sh"

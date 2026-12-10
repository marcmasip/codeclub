#!/bin/sh
# 05_term.sh - Consola framebuffer retro (club-term) en arranque temprano sobre tty2
# Deja tty1 intacta como consola stock de rescate (Alt+F1 siempre operativo).
# Override por máquina: /etc/club/local/host.conf (CLUB_TERM_*)

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
. "$CLUB_ETC/lib.sh"
club_load_conf

TERM_ENABLE="${CLUB_TERM_ENABLE:-1}"
TERM_FB="${CLUB_TERM_FB:-/dev/fb0}"
TERM_VT="${CLUB_TERM_VT:-2}"
TERM_HUD="${CLUB_TERM_HUD:-top}"
TERM_FX="${CLUB_TERM_FX:-full}"
TERM_SCANLINES="${CLUB_TERM_SCANLINES:-0}"
TERM_SHELL="${CLUB_TERM_SHELL:-}"
TERM_PIDFILE="$CLUB_RUN/club-term.pid"

start() {
    [ "$TERM_ENABLE" = "1" ] || return 0
    command -v club-term >/dev/null 2>&1 || return 0
    [ -c "$TERM_FB" ] || return 0
    [ -c "/dev/tty${TERM_VT}" ] || return 0

    if [ -f "$TERM_PIDFILE" ]; then
        _old="$(cat "$TERM_PIDFILE" 2>/dev/null || true)"
        if club_is_alive "$_old"; then
            return 0
        fi
        rm -f "$TERM_PIDFILE"
    fi

    mkdir -p "$CLUB_RUN/log" 2>/dev/null || true
    _blog="${CLUB_BOOT_LOG:-$CLUB_RUN/log/boot.log}"
    [ -f "$_blog" ] || : > "$_blog" 2>/dev/null || true

    # Construir argumentos sin arrays (POSIX puro)
    set -- \
        --fb "$TERM_FB" \
        --tty "/dev/tty${TERM_VT}" \
        --chvt "$TERM_VT" \
        --fallback-vt 1 \
        --hud "$TERM_HUD" \
        --fx "$TERM_FX" \
        --boot-log "$_blog" \
        --boot-state "$CLUB_RUN/boot.state" \
        --respawn

    [ "$TERM_SCANLINES" = "1" ] && set -- "$@" --scanlines
    [ -n "$TERM_SHELL" ] && set -- "$@" --shell "$TERM_SHELL"

    club-term "$@" </dev/null >/dev/null 2>"$CLUB_RUN/log/club-term.err" &
    _pid=$!
    echo "$_pid" > "$TERM_PIDFILE" 2>/dev/null || true

    # Pequeña comprobación no bloqueante: si falla al abrir fb0, no rompe el arranque
    sleep 0.1 2>/dev/null || true
    if ! club_is_alive "$_pid"; then
        rm -f "$TERM_PIDFILE"
        say_warn "club-term no pudo iniciar en tty${TERM_VT}" "continuando en tty1 (ver $CLUB_RUN/log/club-term.err)"
        return 0
    fi

    say "club-term activo" "🎮" "fb=$TERM_FB tty=/dev/tty${TERM_VT} (Alt+F1: tty1 rescate)"
    return 0
}

stop() {
    [ -f "$TERM_PIDFILE" ] || return 0
    _pid="$(cat "$TERM_PIDFILE" 2>/dev/null || true)"
    rm -f "$TERM_PIDFILE"
    if club_is_alive "$_pid"; then
        kill -TERM "$_pid" 2>/dev/null || true
        _i=0
        while [ "$_i" -lt 20 ] && club_is_alive "$_pid"; do
            sleep 0.1 2>/dev/null || sleep 1
            _i=$((_i + 1))
        done
        club_is_alive "$_pid" && kill -KILL "$_pid" 2>/dev/null || true
    fi
    return 0
}

status() {
    if [ -f "$TERM_PIDFILE" ]; then
        _pid="$(cat "$TERM_PIDFILE" 2>/dev/null || true)"
        if club_is_alive "$_pid"; then
            printf "  club-term running pid=%s fb=%s tty=/dev/tty%s hud=%s fx=%s\n" \
                "$_pid" "$TERM_FB" "$TERM_VT" "$TERM_HUD" "$TERM_FX"
            return 0
        fi
    fi
    printf "  club-term stopped (enable=%s fb=%s)\n" "$TERM_ENABLE" "$TERM_FB"
    return 3
}

. "$CLUB_ETC/unit.sh"

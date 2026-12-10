# /etc/club/svc.sh - Supervisor ligero POSIX para servicios foreground
# Cada servicio en /etc/club/svc/<NN>_<nombre>.sh define:
#   run() { exec /ruta/al/demonio --foreground; }
# Opcionales:
#   SVC_DESC, SVC_RETRIES (5), SVC_WINDOW (60), SVC_BACKOFF (2), SVC_READY_TIMEOUT (15)
#   pre(), ready(), post_stop()

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
CLUB_VAR="${CLUB_VAR:-/var/club}"
CLUB_LOG="${CLUB_LOG:-/var/log/club}"
. "$CLUB_ETC/lib.sh"

SVC_KEY="$(basename "$0" .sh)"
SVC_NAME="${SVC_DESC:-$SVC_KEY}"
SVC_RETRIES="${SVC_RETRIES:-5}"
SVC_WINDOW="${SVC_WINDOW:-60}"
SVC_BACKOFF="${SVC_BACKOFF:-2}"
SVC_READY_TIMEOUT="${SVC_READY_TIMEOUT:-15}"

SVC_DIR="$CLUB_RUN/svc/$SVC_KEY"
SVC_SUP_PID="$SVC_DIR/sup.pid"
SVC_PID="$SVC_DIR/pid"
SVC_STATE="$SVC_DIR/state"
SVC_FAILS="$SVC_DIR/fails"
SVC_CGROUP="/sys/fs/cgroup/club/$SVC_KEY"

_svc_read() {
    [ -f "$1" ] && cat "$1" 2>/dev/null || true
}

_svc_cgroup_prepare() {
    [ -d /sys/fs/cgroup ] && [ -w /sys/fs/cgroup ] || return 0
    if [ ! -d /sys/fs/cgroup/club ]; then
        mkdir -p /sys/fs/cgroup/club 2>/dev/null || return 0
    fi
    if [ -w /sys/fs/cgroup/cgroup.subtree_control ]; then
        printf '+cpu +memory' > /sys/fs/cgroup/cgroup.subtree_control 2>/dev/null || true
    fi
    if [ -w /sys/fs/cgroup/club/cgroup.subtree_control ]; then
        printf '+cpu +memory' > /sys/fs/cgroup/club/cgroup.subtree_control 2>/dev/null || true
    fi
    mkdir -p "$SVC_CGROUP" 2>/dev/null || true
}

_svc_cgroup_cleanup() {
    [ -d "$SVC_CGROUP" ] && rmdir "$SVC_CGROUP" 2>/dev/null || true
}

_svc_supervise() {
    _logdir="$(club_log_dir svc)"
    _logfile="$_logdir/${SVC_KEY}.log"
    _fails=0
    _stopping=0

    mkdir -p "$SVC_DIR"
    echo "$$" > "$SVC_SUP_PID"
    echo "0"  > "$SVC_FAILS"

    _on_stop() {
        _stopping=1
        echo "stopping" > "$SVC_STATE"
        _cpid="$(_svc_read "$SVC_PID")"
        if club_is_alive "$_cpid"; then
            kill -TERM "$_cpid" 2>/dev/null
        fi
    }
    trap '_on_stop' TERM INT HUP

    while [ "$_stopping" -eq 0 ]; do
        command -v pre >/dev/null 2>&1 && pre >> "$_logfile" 2>&1

        _t0="$(club_epoch)"
        echo "up" > "$SVC_STATE"

        _svc_cgroup_prepare
        (
            [ -w "$SVC_CGROUP/cgroup.procs" ] && echo $$ > "$SVC_CGROUP/cgroup.procs" 2>/dev/null || true
            run
        ) >> "$_logfile" 2>&1 &
        _cpid=$!
        echo "$_cpid" > "$SVC_PID"

        wait "$_cpid"
        _rc=$?
        rm -f "$SVC_PID"

        [ "$_stopping" -eq 1 ] && break

        _t1="$(club_epoch)"
        _dt=$((_t1 - _t0))

        if [ "$_dt" -ge "$SVC_WINDOW" ]; then
            _fails=0
        fi
        _fails=$((_fails + 1))
        echo "$_fails" > "$SVC_FAILS"

        printf '[%s] %s exited (rc=%s, up=%ss, fail=%s/%s)\n' \
            "$(club_now)" "$SVC_KEY" "$_rc" "$_dt" "$_fails" "$SVC_RETRIES" \
            >> "$_logfile"

        if [ "$_fails" -ge "$SVC_RETRIES" ]; then
            echo "failed" > "$SVC_STATE"
            printf '[%s] %s alcanzó el límite de reintentos (%s)\n' \
                "$(club_now)" "$SVC_KEY" "$SVC_RETRIES" \
                >> "$_logfile"
            club_error_report "svc" "$SVC_KEY" \
                "alcanzó límite de reintentos ($SVC_RETRIES, último rc=$_rc, up=${_dt}s)" \
                "$_logfile"
            break
        fi

        echo "restarting" > "$SVC_STATE"
        _delay=$((SVC_BACKOFF * _fails))
        [ "$_delay" -gt 30 ] && _delay=30
        sleep "$_delay" &
        wait $! 2>/dev/null
    done

    command -v post_stop >/dev/null 2>&1 && post_stop >> "$_logfile" 2>&1
    _svc_cgroup_cleanup
    [ "$(_svc_read "$SVC_STATE")" != "failed" ] && echo "stopped" > "$SVC_STATE"
    rm -f "$SVC_SUP_PID" "$SVC_PID"
}

start() {
    command -v run >/dev/null 2>&1 || { say_err "$SVC_KEY: falta función run()"; return 1; }

    _spid="$(_svc_read "$SVC_SUP_PID")"
    if club_is_alive "$_spid"; then
        say "$SVC_NAME" "ℹ️" "ya activo (sup=$_spid)"
        return 0
    fi

    mkdir -p "$SVC_DIR"
    echo "starting" > "$SVC_STATE"

    # Lanza el supervisor en su propia sesión si setsid existe (evita SIGHUP al salir del tty)
    if command -v setsid >/dev/null 2>&1; then
        setsid "$0" _supervise </dev/null >/dev/null 2>&1 &
    else
        "$0" _supervise </dev/null >/dev/null 2>&1 &
    fi

    # Espera opcional de readiness (ej. docker.sock antes de arrancar proyectos)
    if command -v ready >/dev/null 2>&1; then
        _ri=0
        while [ "$_ri" -lt "$SVC_READY_TIMEOUT" ]; do
            if ready >/dev/null 2>&1; then
                say_ok "$SVC_NAME" "listo ($SVC_KEY, ${_ri}s)"
                return 0
            fi
            [ "$(_svc_read "$SVC_STATE")" = "failed" ] && {
                say_err "$SVC_NAME" "falló antes de quedar listo ($SVC_KEY)"
                return 1
            }
            sleep 1
            _ri=$((_ri + 1))
        done
        say_warn "$SVC_NAME" "lanzado pero sin readiness tras ${SVC_READY_TIMEOUT}s ($SVC_KEY)"
        return 0
    fi

    say_ok "$SVC_NAME" "lanzado ($SVC_KEY)"
}

stop() {
    _spid="$(_svc_read "$SVC_SUP_PID")"
    _cpid="$(_svc_read "$SVC_PID")"

    if ! club_is_alive "$_spid" && ! club_is_alive "$_cpid"; then
        mkdir -p "$SVC_DIR"
        echo "stopped" > "$SVC_STATE"
        rm -f "$SVC_SUP_PID" "$SVC_PID"
        return 0
    fi

    echo "stopping" > "$SVC_STATE"
    club_is_alive "$_spid" && kill -TERM "$_spid" 2>/dev/null
    club_is_alive "$_cpid" && kill -TERM "$_cpid" 2>/dev/null

    _i=0
    while [ "$_i" -lt 10 ]; do
        if ! club_is_alive "$_spid" && ! club_is_alive "$_cpid"; then
            break
        fi
        sleep 1
        _i=$((_i + 1))
    done

    club_is_alive "$_cpid" && kill -KILL "$_cpid" 2>/dev/null
    club_is_alive "$_spid" && kill -KILL "$_spid" 2>/dev/null

    echo "stopped" > "$SVC_STATE"
    rm -f "$SVC_SUP_PID" "$SVC_PID"
    _svc_cgroup_cleanup
    say "$SVC_NAME" "🛑" "detenido ($SVC_KEY)"
}

status() {
    _st="$(_svc_read "$SVC_STATE")"
    _cpid="$(_svc_read "$SVC_PID")"
    _spid="$(_svc_read "$SVC_SUP_PID")"
    _fails="$(_svc_read "$SVC_FAILS")"

    _mem_tag=""
    if [ -r "$SVC_CGROUP/memory.current" ]; then
        _mc="$(cat "$SVC_CGROUP/memory.current" 2>/dev/null || echo 0)"
        _mem_tag=" mem=$(( ${_mc:-0} / 1048576 ))MB"
    fi

    if club_is_alive "$_cpid"; then
        printf "  %-18s %-10s pid=%-6s fails=%s%s  (%s)\n" "$SVC_KEY" "up" "$_cpid" "${_fails:-0}" "$_mem_tag" "$SVC_NAME"
        return 0
    elif club_is_alive "$_spid"; then
        printf "  %-18s %-10s sup=%-6s fails=%s%s  (%s)\n" "$SVC_KEY" "${_st:-starting}" "$_spid" "${_fails:-0}" "$_mem_tag" "$SVC_NAME"
        return 0
    else
        printf "  %-18s %-10s pid=%-6s fails=%s  (%s)\n" "$SVC_KEY" "${_st:-stopped}" "-" "${_fails:-0}" "$SVC_NAME"
        return 1
    fi
}

if [ "${1:-}" = "_supervise" ]; then
    _svc_supervise
    exit 0
fi

. "$CLUB_ETC/unit.sh"

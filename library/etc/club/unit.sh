# /etc/club/unit.sh - PR-200 universal dispatcher (POSIX /bin/sh)
# Contrato: cada unidad define start()/stop()/status() o <cmd>_<target>()

_UNIT_CMD="${1:-start}"
_UNIT_TGT="${2:-}"

_unit_call() {
    _fn="$1"
    _sub="${_UNIT_TGT:-all}"
    if command -v "${_fn}_${_sub}" >/dev/null 2>&1; then
        "${_fn}_${_sub}"
    elif command -v "$_fn" >/dev/null 2>&1; then
        "$_fn" "$_UNIT_TGT"
    else
        return 127
    fi
}

case "$_UNIT_CMD" in
    start|stop|status|build)
        _unit_call "$_UNIT_CMD"
        ;;
    restart)
        _unit_call stop || true
        _unit_call start
        ;;
    *)
        printf "uso: %s <start|stop|restart|status|build> [target]\n" "$0" >&2
        exit 1
        ;;
esac

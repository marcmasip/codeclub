#!/bin/sh
# 00_sys.sh - Pseudo-FS, cgroups v2, dispositivos, hostname, sysctl y diagnóstico pre-vuelo
# Override por máquina: /etc/club/local/sys.sh

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
CLUB_VAR="${CLUB_VAR:-/var/club}"
. "$CLUB_ETC/lib.sh"
club_load_conf

sys_mount_virt() {
    mkdir -p /proc /sys /dev /run /tmp
    mountpoint -q /proc || mount -t proc proc /proc || return 1
    mountpoint -q /sys  || mount -t sysfs sysfs /sys || return 1
    mountpoint -q /dev  || mount -t devtmpfs devtmpfs /dev 2>/dev/null || true

    mkdir -p /dev/pts /dev/shm
    mountpoint -q /dev/pts || mount -t devpts devpts -o gid=5,mode=0620 /dev/pts 2>/dev/null || true
    mountpoint -q /dev/shm || mount -t tmpfs tmpfs /dev/shm 2>/dev/null || true
    mountpoint -q /run     || mount -t tmpfs tmpfs -o mode=0755,nodev,nosuid /run || return 1
    mountpoint -q /tmp     || mount -t tmpfs tmpfs -o mode=1777 /tmp || return 1

    # Asegurar raíz escribible
    mount -o remount,rw / 2>/dev/null || true

    # Cgroups v2 (necesario para dockerd / contenedores y telemetría de servicios PR-200)
    mkdir -p /sys/fs/cgroup
    if ! mountpoint -q /sys/fs/cgroup; then
        mount -t cgroup2 none /sys/fs/cgroup 2>/dev/null || true
    fi
    if mountpoint -q /sys/fs/cgroup; then
        printf '+cpu +memory' > /sys/fs/cgroup/cgroup.subtree_control 2>/dev/null || true
        mkdir -p /sys/fs/cgroup/club 2>/dev/null || true
        printf '+cpu +memory' > /sys/fs/cgroup/club/cgroup.subtree_control 2>/dev/null || true
    fi

    # Compatibilidad /var/run -> /run
    if [ ! -e /var/run ] && [ ! -L /var/run ]; then
        mkdir -p /var
        ln -s /run /var/run 2>/dev/null || true
    fi

    mkdir -p "$CLUB_RUN/boot" "$CLUB_RUN/log" "$CLUB_RUN/svc" "$CLUB_RUN/project" "$CLUB_RUN/error"
}

sys_devices() {
    if command -v udevd >/dev/null 2>&1; then
        udevd --daemon
        udevadm trigger --action=add --type=subsystems
        udevadm trigger --action=add --type=devices
        udevadm settle --timeout=10
    elif command -v mdev >/dev/null 2>&1; then
        mdev -s
    fi
}

sys_tune() {
    [ -n "${CLUB_HOSTNAME:-}" ] && hostname "$CLUB_HOSTNAME" 2>/dev/null || true
    [ -f /etc/sysctl.conf ] && sysctl -p /etc/sysctl.conf >/dev/null 2>&1 || true
    # Reducir ruido en consola
    [ -w /proc/sys/kernel/printk ] && echo "4 4 1 7" > /proc/sys/kernel/printk 2>/dev/null || true
    return 0
}

sys_diag() {
    # Si club-diag está instalado, delega la captura unificada y el contrato de hardware
    if command -v club-diag >/dev/null 2>&1; then
        club_diag_refresh
        _drc=$?

        _kver="$(awk -F= '/^KERNEL=/{print $2; exit}' "$CLUB_RUN/diag.env" 2>/dev/null || uname -r)"
        _cpus="$(awk -F= '/^CPUS=/{print $2; exit}' "$CLUB_RUN/diag.env" 2>/dev/null || echo '?')"
        _mem_mb="$(awk -F= '/^RAM_TOTAL_MB=/{print $2; exit}' "$CLUB_RUN/diag.env" 2>/dev/null || echo 0)"
        _root_free_mb="$(awk -F= '/^ROOT_FREE_MB=/{print $2; exit}' "$CLUB_RUN/diag.env" 2>/dev/null || echo 0)"
        _cg2="$(awk -F= '/^CGROUP2=/{print $2; exit}' "$CLUB_RUN/diag.env" 2>/dev/null || echo '?')"
        _clk="$(awk -F= '/^CLOCKSOURCE=/{print $2; exit}' "$CLUB_RUN/diag.env" 2>/dev/null || echo '?')"
        _gpu="$(awk -F= '/^GPU_DRIVER=/{print $2; exit}' "$CLUB_RUN/diag.env" 2>/dev/null || echo 'none')"
        _tmp="$(awk -F= '/^TEMP_MAX_C=/{print $2; exit}' "$CLUB_RUN/diag.env" 2>/dev/null || echo 'na')"
        _iss="$(awk -F= '/^DIAG_ISSUES=/{print $2; exit}' "$CLUB_RUN/diag.env" 2>/dev/null || echo 0)"

        _summary="kernel=$_kver cpu=$_cpus ram=${_mem_mb}MB root=${_root_free_mb}MB clk=$_clk gpu=$_gpu temp=${_tmp}C cg2=$_cg2"

        if [ "${CLUB_MIN_RAM_MB:-0}" -gt 0 ] && [ "${_mem_mb:-0}" -lt "$CLUB_MIN_RAM_MB" ]; then
            club_diag_set "PREFLIGHT" "fail_ram"
            say_err "RAM insuficiente" "detectada=${_mem_mb}MB < mínima=${CLUB_MIN_RAM_MB}MB"
            return 1
        fi

        if [ "$_drc" -eq 2 ]; then
            say_warn "Pre-vuelo FAIL ($_iss hallazgos)" "$_summary — revisa: club diag"
            [ "${CLUB_DIAG_STRICT:-0}" = "1" ] && return 1
            return 0
        elif [ "$_drc" -eq 1 ]; then
            say_warn "Pre-vuelo con avisos ($_iss)" "$_summary"
            return 0
        fi

        say "Pre-vuelo OK" "🩺" "$_summary"
        return 0
    fi

    # Fallback POSIX puro cuando club-diag aún no está presente
    _kver="$(uname -r 2>/dev/null || echo '?')"
    _arch="$(uname -m 2>/dev/null || echo '?')"
    _cpus="$(grep -c '^processor' /proc/cpuinfo 2>/dev/null || echo 1)"

    _mem_kb="$(awk '/^MemTotal:/ {print $2; exit}' /proc/meminfo 2>/dev/null || echo 0)"
    _mem_mb=$(( ${_mem_kb:-0} / 1024 ))
    _avail_kb="$(awk '/^MemAvailable:/ {print $2; exit}' /proc/meminfo 2>/dev/null || echo 0)"
    _avail_mb=$(( ${_avail_kb:-0} / 1024 ))

    _root_free_mb="$(df -Pm / 2>/dev/null | awk 'NR==2 {print $4}')"
    _root_free_mb="${_root_free_mb:-0}"
    _cgroup2="no"
    mountpoint -q /sys/fs/cgroup 2>/dev/null && _cgroup2="yes"

    club_diag_set "HOST" "${CLUB_HOSTNAME:-codeclub}"
    club_diag_set "ROLE" "${CLUB_ROLE:-server}"
    club_diag_set "KERNEL" "$_kver"
    club_diag_set "ARCH" "$_arch"
    club_diag_set "CPUS" "$_cpus"
    club_diag_set "RAM_TOTAL_MB" "$_mem_mb"
    club_diag_set "RAM_AVAIL_MB" "$_avail_mb"
    club_diag_set "ROOT_FREE_MB" "$_root_free_mb"
    club_diag_set "CGROUP2" "$_cgroup2"

    _ok="ok"
    if [ "${CLUB_MIN_RAM_MB:-0}" -gt 0 ] && [ "$_mem_mb" -lt "$CLUB_MIN_RAM_MB" ]; then
        _ok="fail_ram"
        club_diag_set "PREFLIGHT" "$_ok"
        say_err "RAM insuficiente" "detectada=${_mem_mb}MB < mínima=${CLUB_MIN_RAM_MB}MB"
        return 1
    fi

    if [ "${CLUB_MIN_ROOT_MB:-0}" -gt 0 ] && [ "$_root_free_mb" -lt "$CLUB_MIN_ROOT_MB" ]; then
        _ok="warn_disk"
        say_warn "Poco espacio libre en /" "libre=${_root_free_mb}MB < umbral=${CLUB_MIN_ROOT_MB}MB"
    fi

    club_diag_set "PREFLIGHT" "$_ok"
    say "Pre-vuelo OK" "🩺" "kernel=$_kver cpu=$_cpus ram=${_mem_mb}MB root_free=${_root_free_mb}MB cgroup2=$_cgroup2"
    return 0
}

start() {
    sys_mount_virt || return 1
    # Adelantar club-term en cuanto /dev y /run existen (antes de udevadm settle y club-diag)
    echo "booting" > "$CLUB_RUN/boot.state" 2>/dev/null || true
    [ -x "$CLUB_ETC/boot/05_term.sh" ] && "$CLUB_ETC/boot/05_term.sh" start || true
    
    say "codeclub init" "🚀" "host=$CLUB_HOSTNAME role=$CLUB_ROLE"
    
    sys_devices
    sys_tune
    sys_diag || return 1
}

stop() {
    if command -v udevadm >/dev/null 2>&1; then
        udevadm control --exit 2>/dev/null || true
    fi
    sync
    umount /tmp /dev/shm /dev/pts 2>/dev/null || true
}

status() {
    printf "  hostname=%s kernel=%s\n" "$(hostname 2>/dev/null || echo '?')" "$(uname -r)"
    [ -f "$CLUB_RUN/diag.env" ] && grep -E '^(RAM_|ROOT_FREE_MB|CGROUP2|PREFLIGHT)=' "$CLUB_RUN/diag.env" | sed 's/^/  /'
}

[ -f "$CLUB_ETC/local/sys.sh" ] && . "$CLUB_ETC/local/sys.sh"
. "$CLUB_ETC/unit.sh"

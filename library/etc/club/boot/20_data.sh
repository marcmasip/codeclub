#!/bin/sh
# 20_data.sh - Soportes persistentes (ZFS / fstab / verificación de mounts + volcado /var/club)
# Override por máquina: /etc/club/local/data.sh (usa data_zfs, data_mount_all, data_require)

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
CLUB_VAR="${CLUB_VAR:-/var/club}"
. "$CLUB_ETC/lib.sh"
club_load_conf

# ── Herramientas comunes de almacenamiento ───────────────────────────────────

data_mount_all() {
    [ -f /etc/fstab ] && mount -a
    return 0
}

data_zfs() {
    command -v zpool >/dev/null 2>&1 || { say_err "zpool no disponible"; return 1; }
    if [ $# -gt 0 ]; then
        for _pool in "$@"; do
            zpool list "$_pool" >/dev/null 2>&1 || zpool import -N "$_pool" || return 1
        done
    else
        zpool import -a -N || return 1
    fi
    zfs mount -a
}

data_zfs_stop() {
    command -v zpool >/dev/null 2>&1 || return 0
    zfs umount -a 2>/dev/null || true
    zpool export -a 2>/dev/null || true
}

data_require() {
    _ok=0
    for _mp in "$@"; do
        if ! mountpoint -q "$_mp"; then
            say_err "Soporte persistente ausente" "$_mp"
            _ok=1
        fi
    done
    return $_ok
}

data_project_tmpfs() {
    [ "${CLUB_PROJECT_TMPFS:-1}" = "1" ] || return 0
    for _tdir in /home/*/tmp; do
        [ -d "$_tdir" ] || continue
        mountpoint -q "$_tdir" 2>/dev/null && continue
        # shellcheck disable=SC2046
        set -- $(ls -dn "$_tdir" 2>/dev/null)
        _uid="${3:-0}"
        _gid="${4:-0}"
        mount -t tmpfs -o "size=${CLUB_PROJECT_TMP_SIZE:-512M},nosuid,nodev,mode=1777,uid=$_uid,gid=$_gid" \
            tmpfs "$_tdir" 2>/dev/null || say_warn "No se pudo montar tmpfs" "$_tdir"
    done
    return 0
}

data_project_tmpfs_stop() {
    for _tdir in /home/*/tmp; do
        [ -d "$_tdir" ] || continue
        mountpoint -q "$_tdir" 2>/dev/null && umount "$_tdir" 2>/dev/null || true
    done
    return 0
}

# ── Comportamiento por defecto (guiado por host.conf) ────────────────────────

start() {
    data_mount_all
    if [ "${CLUB_DATA_ZFS:-0}" = "1" ]; then
        # shellcheck disable=SC2086
        if ! data_zfs ${CLUB_ZFS_POOL:-}; then
            club_diag_set "DATA_STATE" "fail_zfs"
            return 1
        fi
    fi
    data_project_tmpfs
    if [ -n "${CLUB_DATA_MOUNTS:-}" ]; then
        # shellcheck disable=SC2086
        if ! data_require $CLUB_DATA_MOUNTS; then
            club_diag_set "DATA_STATE" "fail_mounts"
            return 1
        fi
    fi

    club_diag_set "DATA_STATE" "ok"
    [ "${CLUB_DATA_ZFS:-0}" = "1" ] && command -v zpool >/dev/null 2>&1 && \
        club_diag_set "ZFS_POOLS" "$(zpool list -H -o name 2>/dev/null | tr '\n' ',' | sed 's/,$//')"

    # Volcar logs tempranos (/run/club/log) y diagnóstico hacia /var/log/club y /var/club
    club_persist_sync
    return 0
}

stop() {
    club_persist_sync
    sync
    data_project_tmpfs_stop
    [ "${CLUB_DATA_ZFS:-0}" = "1" ] && data_zfs_stop
    return 0
}

status() {
    if [ "${CLUB_DATA_ZFS:-0}" = "1" ] && command -v zpool >/dev/null 2>&1; then
        zpool status -x
    fi
    if [ -n "${CLUB_DATA_MOUNTS:-}" ]; then
        # shellcheck disable=SC2086
        data_require $CLUB_DATA_MOUNTS && say_ok "Mounts OK" "$CLUB_DATA_MOUNTS"
    fi
}

[ -f "$CLUB_ETC/local/data.sh" ] && . "$CLUB_ETC/local/data.sh"
. "$CLUB_ETC/unit.sh"

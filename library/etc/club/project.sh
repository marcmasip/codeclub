#!/bin/sh
# /etc/club/project.sh - Gestión administrativa de proyectos y datasets ZFS
# Invocado vía: club project <list|create|remove|info|backup> [...]

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
CLUB_VAR="${CLUB_VAR:-/var/club}"
CLUB_LOG="${CLUB_LOG:-/var/log/club}"
. "$CLUB_ETC/lib.sh"
club_load_conf

_HOMES_DIR="/home"

usage() {
    printf "Uso: club project <accion> [argumentos]\n"
    printf "  list                                   Lista proyectos ZFS y su estado\n"
    printf "  create <nombre>                        Crea usuario y datasets ZFS (checkout,file,db,log,run + tmp)\n"
    printf "  remove <nombre> [--yes]                Detiene prod.sh, destruye datasets y borra usuario\n"
    printf "  info <nombre>                          Muestra datasets, cuotas, club:backup y prod.sh\n"
    printf "  backup <nombre> <ds|root> <on|off>     Activa/desactiva backup ZFS en un dataset del proyecto\n"
}

_require_root() {
    if [ "$(id -u)" -ne 0 ]; then
        say_err "Esta operación requiere privilegios root"
        exit 1
    fi
}

_validate_name() {
    _n="$1"
    case "$_n" in
        ''|*[!a-z0-9_-]*|[0-9_-]*)
            say_err "Nombre inválido '$_n'" "usa [a-z][a-z0-9_-]* (máx 31 caracteres)"
            exit 1
            ;;
    esac
    if [ "${#_n}" -gt 31 ]; then
        say_err "Nombre demasiado largo '$_n'" "máx 31 caracteres"
        exit 1
    fi
}

_resolve_pool() {
    if [ -n "${CLUB_ZFS_POOL:-}" ]; then
        # shellcheck disable=SC2086
        set -- $CLUB_ZFS_POOL
        printf '%s' "$1"
        return 0
    fi
    if [ -r /etc/data-pool ]; then
        _p="$(tr -d '[:space:]' < /etc/data-pool 2>/dev/null || true)"
        [ -n "$_p" ] && { printf '%s' "$_p"; return 0; }
    fi
    command -v zpool >/dev/null 2>&1 || return 1
    _hrel="${CLUB_ZFS_HOMES:-homes}"
    for _p in $(zpool list -H -o name 2>/dev/null); do
        if zfs list -H -o name "${_p}/${_hrel}" >/dev/null 2>&1; then
            printf '%s' "$_p"
            return 0
        fi
    done
    # Si solo hay un pool importado, úsalo como último recurso
    set -- $(zpool list -H -o name 2>/dev/null)
    if [ $# -eq 1 ]; then
        printf '%s' "$1"
        return 0
    fi
    return 1
}

_init_zfs() {
    command -v zfs >/dev/null 2>&1 && command -v zpool >/dev/null 2>&1 || {
        say_err "ZFS no está disponible en este host"
        exit 1
    }
    _POOL="$(_resolve_pool)" || {
        say_err "No se pudo resolver el pool ZFS" "define CLUB_ZFS_POOL en /etc/club/local/host.conf"
        exit 1
    }
    _BASE_DS="${_POOL}/${CLUB_ZFS_HOMES:-homes}"
}

_ensure_base_ds() {
    if ! zfs list -H -o name "$_BASE_DS" >/dev/null 2>&1; then
        _comp="${CLUB_ZFS_COMP:-lz4}"
        say "Creando dataset contenedor" "📦" "$_BASE_DS (compression=$_comp)"
        zfs create -p -o mountpoint=none -o "compression=$_comp" -o atime=off "$_BASE_DS" || exit 1
    fi
}

_mount_project_tmpfs() {
    _tdir="$1"
    _uid="$2"
    _gid="$3"
    [ "${CLUB_PROJECT_TMPFS:-1}" = "1" ] || return 0
    mountpoint -q "$_tdir" 2>/dev/null && return 0
    mount -t tmpfs -o "size=${CLUB_PROJECT_TMP_SIZE:-512M},nosuid,nodev,mode=1777,uid=$_uid,gid=$_gid" \
        tmpfs "$_tdir" 2>/dev/null || say_warn "No se pudo montar tmpfs" "$_tdir"
}

cmd_list() {
    _init_zfs
    if ! zfs list -H -o name "$_BASE_DS" >/dev/null 2>&1; then
        printf "  (sin dataset %s aún)\n" "$_BASE_DS"
        return 0
    fi

    printf "  %-14s %-6s %-8s %-8s %-6s %s\n" "PROYECTO" "UID" "USADO" "BACKUP" "TMPFS" "PROD.SH"
    _any=0
    for _ds in $(zfs list -H -d 1 -t filesystem -o name "$_BASE_DS" 2>/dev/null); do
        [ "$_ds" = "$_BASE_DS" ] && continue
        _any=1
        _name="${_ds##*/}"
        _home="$_HOMES_DIR/$_name"
        _uid="$(id -u "$_name" 2>/dev/null || echo '-')"
        _used="$(zfs list -H -o used "$_ds" 2>/dev/null || echo '-')"
        _bkp="$(zfs get -H -o value club:backup "$_ds" 2>/dev/null || echo '-')"
        [ "$_bkp" = "-" ] && _bkp="auto"
        if mountpoint -q "$_home/tmp" 2>/dev/null; then _tmp="si"; else _tmp="no"; fi

        _prods=0
        for _p in "$_home"/checkout/*/prod.sh; do
            [ -x "$_p" ] && _prods=$((_prods + 1))
        done

        printf "  %-14s %-6s %-8s %-8s %-6s %s\n" "$_name" "$_uid" "$_used" "$_bkp" "$_tmp" "$_prods"
    done
    [ "$_any" -eq 0 ] && printf "  (sin proyectos en %s)\n" "$_BASE_DS"
    return 0
}

cmd_info() {
    _name="${1:-}"
    [ -n "$_name" ] || { usage; exit 1; }
    _validate_name "$_name"
    _init_zfs

    _ds="$_BASE_DS/$_name"
    _home="$_HOMES_DIR/$_name"
    if ! zfs list -H -o name "$_ds" >/dev/null 2>&1; then
        say_err "Proyecto no encontrado" "$_ds"
        exit 1
    fi

    _uid="$(id -u "$_name" 2>/dev/null || echo 'ausente')"
    _gid="$(id -g "$_name" 2>/dev/null || echo 'ausente')"
    say "Proyecto $_name" "📦" "ds=$_ds  home=$_home  uid=$_uid:$_gid"

    printf "\n  %-26s %-7s %-7s %-6s %-6s %-7s %s\n" \
        "DATASET" "USED" "QUOTA" "RECSZ" "COMP" "BACKUP" "MOUNTPOINT"
    zfs list -H -r -t filesystem -o name,used,quota,recordsize,compression,club:backup,mountpoint "$_ds" 2>/dev/null | \
    while IFS='	' read -r _n _u _q _r _c _b _m; do
        printf "  %-26s %-7s %-7s %-6s %-6s %-7s %s\n" "$_n" "$_u" "$_q" "$_r" "$_c" "$_b" "$_m"
    done

    _snaps="$(zfs list -H -r -t snapshot -o name "$_ds" 2>/dev/null | wc -l | tr -d ' ')"
    _bms="$(zfs list -H -r -t bookmark -o name "$_ds" 2>/dev/null | wc -l | tr -d ' ')"
    printf "\n  snapshots=%s  bookmarks=%s\n" "${_snaps:-0}" "${_bms:-0}"

    printf "  prod.sh:\n"
    _found=0
    for _p in "$_home"/checkout/*/prod.sh; do
        [ -f "$_p" ] || continue
        _found=1
        printf "    %s\n" "$_p"
    done
    [ "$_found" -eq 0 ] && printf "    (ninguno en %s/checkout/*/prod.sh)\n" "$_home"
    return 0
}

cmd_create() {
    _require_root
    _name="${1:-}"
    [ -n "$_name" ] || { usage; exit 1; }
    _validate_name "$_name"
    _init_zfs
    _ensure_base_ds

    _home="$_HOMES_DIR/$_name"
    _ds="$_BASE_DS/$_name"
    _comp="${CLUB_ZFS_COMP:-lz4}"
    _log_quota="${CLUB_ZFS_LOG_QUOTA:-2G}"

    if id "$_name" >/dev/null 2>&1; then
        say_err "El usuario '$_name' ya existe"
        exit 1
    fi
    if zfs list -H -o name "$_ds" >/dev/null 2>&1; then
        say_err "El dataset '$_ds' ya existe"
        exit 1
    fi
    if [ -e "$_home" ]; then
        say_err "La ruta '$_home' ya existe en el sistema de ficheros"
        exit 1
    fi

    say "Creando proyecto '$_name'" "📦" "pool=$_POOL comp=$_comp"

    # Crear usuario sin crear el directorio home en rootfs (-M / -H)
    if command -v useradd >/dev/null 2>&1; then
        useradd -M -d "$_home" -s /bin/sh "$_name" || exit 1
    else
        adduser -H -D -h "$_home" -s /bin/sh "$_name" || exit 1
    fi

    # Datasets ZFS afinados por carga (propiedades heredadas desde $_ds)
    zfs create -o "mountpoint=$_home" -o "compression=$_comp" -o atime=off -o club:backup=on "$_ds" || exit 1
    zfs create -o recordsize=128k "$_ds/checkout" || exit 1
    zfs create -o recordsize=64k  "$_ds/file"     || exit 1
    zfs create -o recordsize=16k  -o atime=off "$_ds/db" || exit 1
    if [ -n "$_log_quota" ] && [ "$_log_quota" != "none" ]; then
        zfs create -o recordsize=1M -o "quota=$_log_quota" "$_ds/log" || exit 1
    else
        zfs create -o recordsize=1M "$_ds/log" || exit 1
    fi
    zfs create -o recordsize=64k -o club:backup=off "$_ds/run" || exit 1

    # Directorio temporal (tmpfs gestionado automáticamente por 20_data.sh)
    mkdir -p "$_home/tmp" "$_home/.ssh"
    touch "$_home/.ssh/authorized_keys"
    chmod 1777 "$_home/tmp"
    chmod 700  "$_home/.ssh"
    chmod 600  "$_home/.ssh/authorized_keys"
    chown -R "$_name:$_name" "$_home"
    chmod 701 "$_home"

    _uid="$(id -u "$_name")"
    _gid="$(id -g "$_name")"
    _mount_project_tmpfs "$_home/tmp" "$_uid" "$_gid"

    say_ok "Proyecto '$_name' creado" "$_home (datasets: checkout, file, db, log[quota=${_log_quota:-none}], run[backup=off] + tmp)"
}

cmd_remove() {
    _require_root
    _name="${1:-}"
    _force="${2:-}"
    [ -n "$_name" ] || { usage; exit 1; }
    _validate_name "$_name"
    _init_zfs

    _home="$_HOMES_DIR/$_name"
    _ds="$_BASE_DS/$_name"

    if ! zfs list -H -o name "$_ds" >/dev/null 2>&1 && ! id "$_name" >/dev/null 2>&1; then
        say_err "Proyecto '$_name' no existe"
        exit 1
    fi

    if [ "$_force" != "--yes" ] && [ "$_force" != "-y" ]; then
        printf "¿Destruir '%s' (%s) y TODOS sus datos/snapshots? [s/N]: " "$_name" "$_ds"
        read -r _confirm
        case "$_confirm" in
            [sS]) ;;
            *) say "Cancelado" "⏹️"; return 0 ;;
        esac
    fi

    # Detener proyectos PR-200 activos de este usuario antes de destruir datasets
    for _p in "$_home"/checkout/*/prod.sh; do
        [ -x "$_p" ] || continue
        say "Deteniendo subproyecto" "🐳" "$_p"
        ( cd "$(dirname "$_p")" && ./prod.sh stop ) || say_warn "prod.sh stop falló" "$_p"
    done

    mountpoint -q "$_home/tmp" 2>/dev/null && umount "$_home/tmp" 2>/dev/null || true

    if zfs list -H -o name "$_ds" >/dev/null 2>&1; then
        zfs destroy -r "$_ds" || exit 1
    fi

    if id "$_name" >/dev/null 2>&1; then
        if command -v userdel >/dev/null 2>&1; then
            userdel "$_name" || true
            groupdel "$_name" 2>/dev/null || true
        else
            deluser "$_name" || true
        fi
    fi

    say_ok "Proyecto '$_name' eliminado"
}

cmd_backup() {
    _require_root
    _name="${1:-}"
    _sub="${2:-}"
    _val="${3:-}"
    if [ -z "$_name" ] || [ -z "$_sub" ] || [ -z "$_val" ]; then
        usage
        exit 1
    fi
    _validate_name "$_name"
    case "$_val" in
        on|off) ;;
        *) say_err "Valor inválido '$_val'" "usa: on | off"; exit 1 ;;
    esac
    _init_zfs

    if [ "$_sub" = "root" ] || [ "$_sub" = "." ]; then
        _target="$_BASE_DS/$_name"
    else
        _target="$_BASE_DS/$_name/$_sub"
    fi

    if ! zfs list -H -o name "$_target" >/dev/null 2>&1; then
        say_err "Dataset no encontrado" "$_target"
        exit 1
    fi

    zfs set "club:backup=$_val" "$_target" || exit 1
    say_ok "Propiedad actualizada" "$_target -> club:backup=$_val"
}

_act="${1:-list}"
shift 1 2>/dev/null || true

case "$_act" in
    list)        cmd_list "$@" ;;
    create)      cmd_create "$@" ;;
    remove|rm)   cmd_remove "$@" ;;
    info|status) cmd_info "$@" ;;
    backup)      cmd_backup "$@" ;;
    -h|--help)   usage ;;
    *)           usage; exit 1 ;;
esac

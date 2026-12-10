#!/bin/sh
# /etc/club/slot.sh - Selector A/B con pivot_root, try-once y dead-man's switch
#
# Diseñado para servidores hierro con bootloader fijo en el slot A (Disco 0):
#   - En arranque temprano (PID 1, antes de 00_sys.sh): lee slot.try o slot.default
#     en el boot slot, consume slot.try ANTES de pivotar, monta el slot destino
#     y ejecuta pivot_root + chroot hacia /etc/club/init.
#   - Si el salto fue en modo try, activa un dead-man's switch (por defecto 600s)
#     que reinicia automáticamente al slot A si no se ejecuta `club slot commit`.
#
# Uso directo:
#   club slot status
#   club slot check <dev|LABEL=...|mnt>
#   club slot prepare <dev|LABEL=...> [--rootfs <tar|dir>] [--sync-only] [--no-modules] [--with-docker] [--label <lbl>] [--yes]
#   club slot try <dev|LABEL=...> [timeout_seg] [--force]
#   club slot commit
#   club slot cancel
#   club slot rollback [--reboot]
#
# Uso en un servidor A legacy (sin nuevo /etc/club/init):
#   Añadir al principio del init actual de A:
#     [ -r /etc/club/slot.sh ] && { CLUB_SLOT_SOURCED=1 . /etc/club/slot.sh; club_slot_boot_check; }

export PATH="/usr/sbin:/usr/bin:/sbin:/bin"

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
CLUB_VAR="${CLUB_VAR:-/var/club}"
CLUB_LOG="${CLUB_LOG:-/var/log/club}"

# Cargar lib.sh si existe (con fallback autónomo para hosts A legacy)
if [ -r "$CLUB_ETC/lib.sh" ]; then
    . "$CLUB_ETC/lib.sh"
    club_load_conf
else
    club_now()   { date '+%F %T' 2>/dev/null || echo '-'; }
    club_epoch() { date +%s 2>/dev/null || echo 0; }
    say()        { printf '  %s  | %s%s\n' "${2:-🧾}" "$1" "${3:+ :: $3}"; }
    say_ok()     { say "$1" "✅" "${2:-}"; }
    say_warn()   { say "$1" "⚠️" "${2:-}" >&2; }
    say_err()    { say "$1" "❌" "${2:-}" >&2; }
    club_error_report() { :; }
    club_persist_sync() { :; }
fi

_SLOT_BOOT_MNT_DEFAULT="/.club_boot"
_SLOT_NEWROOT="/.club_newroot"

# ── Helpers comunes ──────────────────────────────────────────────────────────

_slot_require_root() {
    if [ "$(id -u)" -ne 0 ]; then
        say_err "Esta operación requiere privilegios root"
        exit 1
    fi
}

# Devuelve el punto de montaje del boot slot (donde viven local/slot.{try,default})
_slot_boot_mnt() {
    if [ -r "$CLUB_RUN/slot.env" ]; then
        _bm="$(awk -F= '/^SLOT_BOOT_MNT=/{print $2; exit}' "$CLUB_RUN/slot.env" 2>/dev/null || true)"
        [ -n "$_bm" ] && { printf '%s' "$_bm"; return 0; }
    fi
    if [ -n "${CLUB_SLOT_BOOT_MNT:-}" ] && [ -d "$CLUB_SLOT_BOOT_MNT" ]; then
        printf '%s' "$CLUB_SLOT_BOOT_MNT"
        return 0
    fi
    if [ -d "$_SLOT_BOOT_MNT_DEFAULT/etc/club" ]; then
        printf '%s' "$_SLOT_BOOT_MNT_DEFAULT"
        return 0
    fi
    printf '/'
}

_slot_ctrl_dir() {
    _bm="$(_slot_boot_mnt)"
    if [ "$_bm" = "/" ]; then
        printf '%s/local' "$CLUB_ETC"
    else
        printf '%s%s/local' "$_bm" "$CLUB_ETC"
    fi
}

_slot_boot_rw() {
    _bm="$(_slot_boot_mnt)"
    [ "$_bm" = "/" ] && return 0
    mount -o remount,rw "$_bm" 2>/dev/null || return 1
}

_slot_boot_ro() {
    _bm="$(_slot_boot_mnt)"
    [ "$_bm" = "/" ] && return 0
    sync
    mount -o remount,ro "$_bm" 2>/dev/null || true
}

# Devuelve el dispositivo real montado en /
_slot_root_dev() {
    _rdev=""
    if [ -r /proc/mounts ]; then
        _rdev="$(awk '$2 == "/" && $1 != "rootfs" && $1 != "/dev/root" {dev=$1} END {print dev}' /proc/mounts 2>/dev/null || true)"
        if [ -z "$_rdev" ]; then
            _rdev="$(awk '$2 == "/" && $1 != "rootfs" {dev=$1} END {print dev}' /proc/mounts 2>/dev/null || true)"
        fi
    fi
    if [ -n "$_rdev" ] && [ -e "$_rdev" ] && command -v readlink >/dev/null 2>&1; then
        _rdev="$(readlink -f "$_rdev" 2>/dev/null || printf '%s' "$_rdev")"
    fi
    printf '%s' "$_rdev"
}

# Resuelve /dev/..., LABEL=..., UUID=..., PARTUUID=... a un block device real
_slot_resolve_once() {
    _spec="$1"
    [ -n "$_spec" ] || return 1

    case "$_spec" in
        /dev/*)
            [ -b "$_spec" ] || return 1
            if command -v readlink >/dev/null 2>&1; then
                readlink -f "$_spec" 2>/dev/null || printf '%s' "$_spec"
            else
                printf '%s' "$_spec"
            fi
            return 0
            ;;
        LABEL=*|UUID=*|PARTUUID=*)
            _k="${_spec%%=*}"
            _v="${_spec#*=}"
            # 1. Enlaces /dev/disk/by-* si existen
            _by=""
            case "$_k" in
                LABEL)    _by="/dev/disk/by-label/$_v" ;;
                UUID)     _by="/dev/disk/by-uuid/$_v" ;;
                PARTUUID) _by="/dev/disk/by-partuuid/$_v" ;;
            esac
            if [ -n "$_by" ] && [ -b "$_by" ]; then
                if command -v readlink >/dev/null 2>&1; then
                    readlink -f "$_by" 2>/dev/null || printf '%s' "$_by"
                else
                    printf '%s' "$_by"
                fi
                return 0
            fi
            # 2. findfs (util-linux / busybox)
            if command -v findfs >/dev/null 2>&1; then
                _d="$(findfs "$_spec" 2>/dev/null || true)"
                if [ -n "$_d" ] && [ -b "$_d" ]; then
                    printf '%s' "$_d"
                    return 0
                fi
            fi
            # 3. blkid -t (util-linux)
            if command -v blkid >/dev/null 2>&1; then
                _d="$(blkid -t "$_spec" -o device 2>/dev/null | head -n 1 || true)"
                if [ -n "$_d" ] && [ -b "$_d" ]; then
                    printf '%s' "$_d"
                    return 0
                fi
                # 4. Fallback compatible con BusyBox blkid (sin -t)
                _d="$(blkid 2>/dev/null | awk -v pat="${_k}=\"${_v}\"" 'index($0, pat) { sub(/:.*/, "", $1); print $1; exit }')"
                if [ -n "$_d" ] && [ -b "$_d" ]; then
                    printf '%s' "$_d"
                    return 0
                fi
            fi
            return 1
            ;;
        *)
            return 1
            ;;
    esac
}

_slot_resolve_wait() {
    _spec="$1"
    _wait="${2:-${CLUB_SLOT_WAIT:-10}}"
    _i=0
    while [ "$_i" -le "$_wait" ]; do
        _res="$(_slot_resolve_once "$_spec" 2>/dev/null || true)"
        if [ -n "$_res" ] && [ -b "$_res" ]; then
            printf '%s' "$_res"
            return 0
        fi
        [ "$_i" -eq "$_wait" ] && break
        sleep 1
        _i=$((_i + 1))
    done
    return 1
}

_slot_read_kv() {
    _file="$1"
    _key="$2"
    [ -r "$_file" ] || return 1
    awk -F= -v k="$_key" '$1 == k {
        sub(/^[^=]*=/, "")
        gsub(/^["'\'']|["'\'']$/, "")
        print
        exit
    }' "$_file" 2>/dev/null
}

_slot_dev_label() {
    _dev="$1"
    [ -n "$_dev" ] && [ -b "$_dev" ] || return 0
    if command -v blkid >/dev/null 2>&1; then
        _lbl="$(blkid -s LABEL -o value "$_dev" 2>/dev/null || true)"
        if [ -z "$_lbl" ]; then
            _lbl="$(blkid "$_dev" 2>/dev/null | sed -n 's/.*LABEL="\([^"]*\)".*/\1/p' | head -n 1)"
        fi
        printf '%s' "$_lbl"
    fi
}

# ── Fase 1: Entrypoint PID 1 (antes de 00_sys.sh) ────────────────────────────
# Se ejecuta dentro del boot slot (A). Si no hay slot.try ni slot.default,
# retorna inmediatamente en <1ms sin montar nada.

club_slot_boot_check() {
    # Evitar recursión si ya hemos pivotado al slot destino
    [ "${CLUB_SLOT_PIVOTED:-0}" = "1" ] && return 0

    _cdir="$CLUB_ETC/local"
    _f_try="$_cdir/slot.try"
    _f_def="$_cdir/slot.default"

    [ -f "$_f_try" ] || [ -f "$_f_def" ] || return 0

    _is_try=0
    _target=""
    _timeout="${CLUB_SLOT_TRY_TIMEOUT:-600}"

    if [ -f "$_f_try" ]; then
        _is_try=1
        _target="$(_slot_read_kv "$_f_try" "SLOT_TARGET" || true)"
        _to="$(_slot_read_kv "$_f_try" "SLOT_TIMEOUT" || true)"
        [ -n "$_to" ] && _timeout="$_to"
    elif [ -f "$_f_def" ]; then
        _target="$(_slot_read_kv "$_f_def" "SLOT_TARGET" || true)"
    fi

    # Si está vacío o apunta al propio boot slot, seguir normal en A
    case "$_target" in
        ""|self|boot|A|a)
            if [ "$_is_try" -eq 1 ]; then
                mount -o remount,rw / 2>/dev/null || true
                rm -f "$_f_try" 2>/dev/null || true
                sync
            fi
            return 0
            ;;
    esac

    # Montar pseudo-FS mínimos para poder descubrir discos y consumir slot.try
    mkdir -p /proc /sys /dev 2>/dev/null || true
    [ -r /proc/mounts ] || mount -t proc proc /proc 2>/dev/null || true
    grep -q ' /sys ' /proc/mounts 2>/dev/null || mount -t sysfs sysfs /sys 2>/dev/null || true
    grep -q ' /dev ' /proc/mounts 2>/dev/null || mount -t devtmpfs devtmpfs /dev 2>/dev/null || true

    # REGLA CRÍTICA TRY-ONCE: consumir slot.try ANTES de intentar pivotar.
    # Cualquier fallo o reinicio posterior volverá al boot slot A automáticamente.
    if [ "$_is_try" -eq 1 ]; then
        mount -o remount,rw / 2>/dev/null || true
        {
            printf 'SLOT_TARGET="%s"\n' "$_target"
            printf 'SLOT_TIMEOUT="%s"\n' "$_timeout"
            printf 'SLOT_TRIED_AT="%s"\n' "$(club_now)"
        } > "$_cdir/slot.last_try" 2>/dev/null || true
        rm -f "$_f_try" 2>/dev/null || true
        sync
    fi

    say "Selector A/B" "🔀" "destino=$_target (modo=$([ "$_is_try" -eq 1 ] && echo "try/${_timeout}s" || echo "default"))"

    _dev="$(_slot_resolve_wait "$_target" "${CLUB_SLOT_WAIT:-10}" || true)"
    if [ -z "$_dev" ] || [ ! -b "$_dev" ]; then
        say_err "Selector A/B: dispositivo no encontrado" "$_target — continuando en boot slot A"
        return 0
    fi

    _cur="$(_slot_root_dev)"
    if [ -n "$_cur" ] && [ "$_dev" = "$_cur" ]; then
        say "Selector A/B" "ℹ️" "$_dev ya es el root actual — continuando"
        return 0
    fi

    mount -o remount,rw / 2>/dev/null || true
    mkdir -p "$_SLOT_NEWROOT" 2>/dev/null || true

    if ! mount -o rw "$_dev" "$_SLOT_NEWROOT" 2>/dev/null; then
        say_err "Selector A/B: fallo al montar $_dev" "continuando en boot slot A"
        return 0
    fi

    if [ ! -x "$_SLOT_NEWROOT/etc/club/init" ] || [ ! -x "$_SLOT_NEWROOT/bin/sh" ]; then
        say_err "Selector A/B: destino inválido en $_dev" "falta /etc/club/init o /bin/sh — volviendo a boot slot A"
        umount "$_SLOT_NEWROOT" 2>/dev/null || true
        return 0
    fi

    mkdir -p "$_SLOT_NEWROOT$_SLOT_BOOT_MNT_DEFAULT" "$_SLOT_NEWROOT/proc" "$_SLOT_NEWROOT/sys" "$_SLOT_NEWROOT/dev" 2>/dev/null || true

    # Mover pseudo-FS ya montados hacia el nuevo root (/proc al final para mantener /proc/mounts legible)
    for _vfs in /dev /sys /proc; do
        if grep -q " $_vfs " /proc/mounts 2>/dev/null; then
            mount --move "$_vfs" "$_SLOT_NEWROOT$_vfs" 2>/dev/null || umount "$_vfs" 2>/dev/null || true
        fi
    done

    if ! cd "$_SLOT_NEWROOT"; then
        say_err "Selector A/B: cd a $_SLOT_NEWROOT falló" "continuando en boot slot A"
        return 0
    fi

    # Asegurar propagación privada si pivot_root la requiere
    if ! pivot_root . ".${_SLOT_BOOT_MNT_DEFAULT}"; then
        mount --make-rprivate / 2>/dev/null || true
        if ! pivot_root . ".${_SLOT_BOOT_MNT_DEFAULT}"; then
            cd /
            say_err "Selector A/B: pivot_root falló" "continuando en boot slot A"
            umount "$_SLOT_NEWROOT" 2>/dev/null || true
            return 0
        fi
    fi

    export CLUB_SLOT_PIVOTED=1
    export CLUB_SLOT_TRY="$_is_try"
    export CLUB_SLOT_TIMEOUT="$_timeout"
    export CLUB_SLOT_TARGET="$_target"
    export CLUB_SLOT_DEV="$_dev"
    export CLUB_SLOT_BOOT_MNT="$_SLOT_BOOT_MNT_DEFAULT"

    if [ -c /dev/console ]; then
        exec chroot . /etc/club/init </dev/console >/dev/console 2>&1
    else
        exec chroot . /etc/club/init
    fi
}

# ── Fase 2: Post-mount dentro de init (tras 00_sys.sh montar /run) ───────────

_slot_deadman_start() {
    _timeout="$1"
    _deadline="$2"
    [ "${_timeout:-0}" -gt 0 ] 2>/dev/null || return 0

    touch "$CLUB_RUN/slot.try_active" 2>/dev/null || true

    _dm_out="/dev/null"
    [ -w /dev/console ] && _dm_out="/dev/console"
    (
        trap '' HUP INT TERM
        while [ -f "$CLUB_RUN/slot.try_active" ]; do
            _now="$(club_epoch)"
            if [ "$_now" -ge "$_deadline" ] 2>/dev/null; then
                say_err "Dead-man's switch A/B expirado (${_timeout}s sin 'club slot commit')" "reiniciando hacia boot slot A"
                club_error_report "slot" "try-timeout" "expiró timeout=${_timeout}s en ${CLUB_SLOT_TARGET:-?} sin confirmación (commit)" "$CLUB_BOOT_LOG"
                club_persist_sync
                sync
                kill -INT 1 2>/dev/null || true
                sleep 15
                reboot -f 2>/dev/null || busybox reboot -f 2>/dev/null || true
                exit 0
            fi
            sleep 5
        done
    ) </dev/null >"$_dm_out" 2>&1 &
    printf '%s\n' "$!" > "$CLUB_RUN/slot.deadman.pid" 2>/dev/null || true
}

_slot_deadman_stop() {
    rm -f "$CLUB_RUN/slot.try_active" 2>/dev/null || true
    if [ -r "$CLUB_RUN/slot.deadman.pid" ]; then
        _dpid="$(cat "$CLUB_RUN/slot.deadman.pid" 2>/dev/null || true)"
        if [ -n "$_dpid" ]; then
            kill "$_dpid" 2>/dev/null || true
        fi
        rm -f "$CLUB_RUN/slot.deadman.pid" 2>/dev/null || true
    fi
}

club_slot_post_mount() {
    mkdir -p "$CLUB_RUN" 2>/dev/null || true

    if [ "${CLUB_SLOT_PIVOTED:-0}" = "1" ]; then
        # Proteger el boot slot (A) remontándolo en solo lectura
        _bm="${CLUB_SLOT_BOOT_MNT:-$_SLOT_BOOT_MNT_DEFAULT}"
        mount -o remount,ro "$_bm" 2>/dev/null || true

        _mode="default"
        _deadline=0
        if [ "${CLUB_SLOT_TRY:-0}" = "1" ]; then
            _mode="try"
            # Nunca bloquear consola en modo try remoto
            export CLUB_RESCUE_ON_FAIL=0
            if [ "${CLUB_SLOT_TIMEOUT:-0}" -gt 0 ] 2>/dev/null; then
                _deadline=$(( $(club_epoch) + CLUB_SLOT_TIMEOUT ))
            fi
        fi

        {
            printf 'SLOT_PIVOTED=1\n'
            printf 'SLOT_MODE=%s\n' "$_mode"
            printf 'SLOT_TARGET=%s\n' "${CLUB_SLOT_TARGET:-}"
            printf 'SLOT_DEV=%s\n' "${CLUB_SLOT_DEV:-$(_slot_root_dev)}"
            printf 'SLOT_BOOT_MNT=%s\n' "$_bm"
            printf 'SLOT_TIMEOUT=%s\n' "${CLUB_SLOT_TIMEOUT:-0}"
            printf 'SLOT_DEADLINE=%s\n' "$_deadline"
        } > "$CLUB_RUN/slot.env" 2>/dev/null || true

        if [ "$_mode" = "try" ]; then
            say_warn "MODO PRUEBA A/B ACTIVO" "slot=${CLUB_SLOT_TARGET:-?} — ejecuta 'club slot commit' antes de ${CLUB_SLOT_TIMEOUT:-0}s"
            _slot_deadman_start "${CLUB_SLOT_TIMEOUT:-0}" "$_deadline"
        else
            say "Slot A/B activo" "🔀" "slot=${CLUB_SLOT_TARGET:-?} (boot slot en $_bm ro)"
        fi
    else
        {
            printf 'SLOT_PIVOTED=0\n'
            printf 'SLOT_MODE=boot\n'
            printf 'SLOT_TARGET=self\n'
            printf 'SLOT_DEV=%s\n' "$(_slot_root_dev)"
            printf 'SLOT_BOOT_MNT=/\n'
            printf 'SLOT_TIMEOUT=0\n'
            printf 'SLOT_DEADLINE=0\n'
        } > "$CLUB_RUN/slot.env" 2>/dev/null || true
    fi
}

# ── Subcomandos CLI (`club slot ...`) ────────────────────────────────────────

_slot_usage() {
    printf "Uso: club slot <accion> [argumentos]\n"
    printf "  status                                  Muestra slot activo, boot slot, try/default y temporizador\n"
    printf "  check <dev|LABEL=...|dir>               Valida un slot (init, sh -n, glibc/chroot, módulos, ssh, rescue)\n"
    printf "  prepare <dev|LABEL=...> [opciones]      Prepara slot destino en caliente desde el sistema actual\n"
    printf "    --rootfs <tar.gz|dir>                   Despliega rootfs nuevo sobre el slot destino\n"
    printf "    --sync-only                             Solo sincroniza estado de máquina (no borra/despliega rootfs)\n"
    printf "    --no-modules                            No copia /lib/modules/\$(uname -r)\n"
    printf "    --with-docker                           Copia también /var/lib/docker\n"
    printf "    --label <NOMBRE>                        Etiqueta el ext4 destino (ej. CLUB_SYS_B)\n"
    printf "    --yes                                   Sin confirmación interactiva\n"
    printf "  try <dev|LABEL=...> [timeout] [--force] Arma salto de 1 solo intento (defecto: 600s; 0=sin timer)\n"
    printf "  commit                                  Confirma el slot actual como definitivo y desarma el timer\n"
    printf "  cancel                                  Cancela un 'slot.try' pendiente antes de reiniciar\n"
    printf "  rollback [--reboot]                     Vuelve el arranque por defecto al boot slot A\n"
}

_slot_cmd_status() {
    _rdev="$(_slot_root_dev)"
    _rlbl="$(_slot_dev_label "$_rdev")"
    _bm="$(_slot_boot_mnt)"
    _cdir="$(_slot_ctrl_dir)"

    _pivoted=0
    _mode="boot"
    _deadline=0
    if [ -r "$CLUB_RUN/slot.env" ]; then
        _pivoted="$(_slot_read_kv "$CLUB_RUN/slot.env" "SLOT_PIVOTED" || echo 0)"
        _mode="$(_slot_read_kv "$CLUB_RUN/slot.env" "SLOT_MODE" || echo boot)"
        _deadline="$(_slot_read_kv "$CLUB_RUN/slot.env" "SLOT_DEADLINE" || echo 0)"
    fi

    _def="$(_slot_read_kv "$_cdir/slot.default" "SLOT_TARGET" 2>/dev/null || echo 'self (boot slot A)')"
    _try="$(_slot_read_kv "$_cdir/slot.try" "SLOT_TARGET" 2>/dev/null || echo 'ninguno')"
    _try_to="$(_slot_read_kv "$_cdir/slot.try" "SLOT_TIMEOUT" 2>/dev/null || true)"

    say "Estado de slots A/B" "🔀" "modo=$_mode"
    printf "  root_actual : %s%s\n" "${_rdev:-?}" "${_rlbl:+ (LABEL=$_rlbl)}"
    printf "  pivoted     : %s\n" "$([ "$_pivoted" = "1" ] && echo "sí (boot slot en $_bm)" || echo "no (corriendo en boot slot)")"
    printf "  default     : %s\n" "$_def"
    printf "  try_next    : %s%s\n" "$_try" "${_try_to:+ (timeout=${_try_to}s)}"

    if [ -f "$CLUB_RUN/slot.try_active" ]; then
        _rem=$(( _deadline - $(club_epoch) ))
        [ "$_rem" -lt 0 ] && _rem=0
        say_warn "MODO PRUEBA ACTIVO — auto-reboot en ${_rem}s" "ejecuta: club slot commit"
    fi

    if [ -f "$_cdir/slot.last_try" ]; then
        _lt_t="$(_slot_read_kv "$_cdir/slot.last_try" "SLOT_TARGET" || true)"
        _lt_at="$(_slot_read_kv "$_cdir/slot.last_try" "SLOT_TRIED_AT" || true)"
        printf "  last_try    : %s (%s)\n" "${_lt_t:-?}" "${_lt_at:-?}"
    fi
}

_slot_check_dir() {
    _dir="$1"
    _fails=0
    _warns=0

    say "Validando slot" "🩺" "$_dir"

    # 1. init y shell
    if [ -x "$_dir/etc/club/init" ]; then
        say_ok "init ejecutable" "/etc/club/init"
    else
        say_err "Falta /etc/club/init ejecutable" "$_dir/etc/club/init"
        _fails=$((_fails + 1))
    fi

    if [ -x "$_dir/bin/sh" ] || [ -x "$_dir/usr/bin/sh" ]; then
        say_ok "shell presente" "/bin/sh"
    else
        say_err "Falta /bin/sh ejecutable" "$_dir/bin/sh"
        _fails=$((_fails + 1))
    fi

    # 2. Sintaxis POSIX de scripts clave
    _sh_bad=0
    for _sf in "$_dir/etc/club/init" "$_dir/etc/club/slot.sh" "$_dir/etc/club/lib.sh" "$_dir"/etc/club/local/*.sh; do
        [ -f "$_sf" ] || continue
        if ! sh -n "$_sf" 2>/dev/null; then
            say_err "Error de sintaxis POSIX" "$_sf"
            _sh_bad=$((_sh_bad + 1))
        fi
    done
    if [ "$_sh_bad" -gt 0 ]; then
        _fails=$((_fails + 1))
    else
        say_ok "Sintaxis POSIX válida" "init, slot.sh, lib.sh, local/*.sh"
    fi

    # 3. Configuración local y CLUB_RESCUE_ON_FAIL
    if [ -f "$_dir/etc/club/local/host.conf" ]; then
        say_ok "Config de máquina presente" "/etc/club/local/host.conf"
        _rof="$(_slot_read_kv "$_dir/etc/club/local/host.conf" "CLUB_RESCUE_ON_FAIL" || true)"
        if [ "$_rof" != "0" ]; then
            say_warn "CLUB_RESCUE_ON_FAIL no está en 0" "en server remoto pon CLUB_RESCUE_ON_FAIL=0 en local/host.conf para no bloquear consola antes de sshd"
            _warns=$((_warns + 1))
        else
            say_ok "CLUB_RESCUE_ON_FAIL=0" "arranque remoto degradado seguro"
        fi
    else
        say_warn "No existe /etc/club/local/host.conf" "el slot arrancará con valores por defecto"
        _warns=$((_warns + 1))
    fi

    # 4. Identidad SSH y usuarios
    if ls "$_dir"/etc/ssh/ssh_host_*_key >/dev/null 2>&1; then
        say_ok "Claves host SSH presentes" "/etc/ssh/ssh_host_*_key"
    else
        say_warn "Sin claves SSH host en /etc/ssh" "sshd generará claves nuevas (cambiará fingerprint)"
        _warns=$((_warns + 1))
    fi

    if [ -f "$_dir/etc/passwd" ] && [ -f "$_dir/etc/shadow" ]; then
        say_ok "passwd/shadow presentes"
    else
        say_warn "Falta /etc/passwd o /etc/shadow" "revisa UIDs de /home/* en ZFS"
        _warns=$((_warns + 1))
    fi

    # 5. Módulos del kernel actual + zfs.ko
    _kver="$(uname -r 2>/dev/null || true)"
    if [ -n "$_kver" ]; then
        if [ -d "$_dir/lib/modules/$_kver" ] || [ -d "$_dir/usr/lib/modules/$_kver" ]; then
            say_ok "Módulos del kernel actual presentes" "$_kver"
            _zfs_en="$(_slot_read_kv "$_dir/etc/club/local/host.conf" "CLUB_DATA_ZFS" 2>/dev/null || echo 0)"
            if [ "$_zfs_en" = "1" ]; then
                if find "$_dir/lib/modules/$_kver" "$_dir/usr/lib/modules/$_kver" -name 'zfs.ko*' 2>/dev/null | grep -q .; then
                    say_ok "Módulo zfs.ko encontrado" "$_kver"
                else
                    say_warn "CLUB_DATA_ZFS=1 pero no se encontró zfs.ko* en $_kver" "el pool ZFS podría no importarse"
                    _warns=$((_warns + 1))
                fi
            fi
        else
            say_warn "Sin /lib/modules/$_kver en destino" "necesario si mantienes el kernel actual con módulos/ZFS"
            _warns=$((_warns + 1))
        fi
    fi

    # 6. Prueba de ejecución ABI (chroot /bin/sh) contra el kernel actual
    if [ "$(id -u)" -eq 0 ] && [ "$_fails" -eq 0 ]; then
        if chroot "$_dir" /bin/sh -c 'true' >/dev/null 2>&1; then
            say_ok "ABI userspace compatible con kernel $_kver" "chroot /bin/sh OK"
            _zv="$(chroot "$_dir" /bin/sh -c 'command -v zpool >/dev/null 2>&1 && zpool --version 2>/dev/null | head -n 1' || true)"
            [ -n "$_zv" ] && say "ZFS userland en destino" "💾" "$_zv"
            _dv="$(chroot "$_dir" /bin/sh -c 'command -v dockerd >/dev/null 2>&1 && dockerd --version 2>/dev/null | head -n 1' || true)"
            [ -n "$_dv" ] && say "Docker en destino" "🐳" "$_dv"
        else
            say_err "chroot /bin/sh falló contra el kernel actual ($_kver)" "posible incompatibilidad glibc/kernel o librería faltante"
            _fails=$((_fails + 1))
        fi
    fi

    if [ "$_fails" -gt 0 ]; then
        say_err "Check FALLIDO" "errores=$_fails avisos=$_warns"
        return 1
    elif [ "$_warns" -gt 0 ]; then
        say_warn "Check OK con avisos" "avisos=$_warns"
        return 0
    else
        say_ok "Check OK" "listo para 'club slot try'"
        return 0
    fi
}

_slot_cmd_check() {
    _arg="${1:-}"
    [ -n "$_arg" ] || { say_err "Indica un directorio, dispositivo o LABEL=..."; exit 1; }

    if [ -d "$_arg" ]; then
        _slot_check_dir "$_arg"
        return $?
    fi

    _slot_require_root
    _dev="$(_slot_resolve_once "$_arg" || true)"
    [ -n "$_dev" ] && [ -b "$_dev" ] || { say_err "Dispositivo no encontrado" "$_arg"; exit 1; }

    _tmpmnt="/tmp/club-slot-check.$$"
    mkdir -p "$_tmpmnt"
    if ! mount -o ro "$_dev" "$_tmpmnt"; then
        rmdir "$_tmpmnt" 2>/dev/null || true
        say_err "No se pudo montar en solo lectura" "$_dev"
        exit 1
    fi

    _slot_check_dir "$_tmpmnt"
    _rc=$?
    umount "$_tmpmnt" 2>/dev/null || true
    rmdir "$_tmpmnt" 2>/dev/null || true
    return $_rc
}

_slot_cmd_prepare() {
    _slot_require_root
    _spec="${1:-}"
    [ -n "$_spec" ] || { _slot_usage; exit 1; }
    shift 1

    _rootfs=""
    _sync_only=0
    _copy_mods=1
    _copy_docker=0
    _new_label=""
    _yes=0

    while [ $# -gt 0 ]; do
        case "$1" in
            --rootfs)      _rootfs="${2:-}"; shift 2 ;;
            --sync-only)   _sync_only=1; shift 1 ;;
            --no-modules)  _copy_mods=0; shift 1 ;;
            --with-docker) _copy_docker=1; shift 1 ;;
            --label)       _new_label="${2:-}"; shift 2 ;;
            --yes|-y)      _yes=1; shift 1 ;;
            *)             say_err "Opción desconocida" "$1"; _slot_usage; exit 1 ;;
        esac
    done

    _dev="$(_slot_resolve_once "$_spec" || true)"
    [ -n "$_dev" ] && [ -b "$_dev" ] || { say_err "Dispositivo no encontrado" "$_spec"; exit 1; }

    _cur="$(_slot_root_dev)"
    if [ -n "$_cur" ] && [ "$_dev" = "$_cur" ]; then
        say_err "Operación rechazada" "$_dev es el root activo actual"
        exit 1
    fi

    if [ -n "$_rootfs" ] && [ ! -e "$_rootfs" ]; then
        say_err "No existe el origen --rootfs" "$_rootfs"
        exit 1
    fi

    if [ "$_yes" -ne 1 ]; then
        say_warn "Preparando slot destino en $_dev" "rootfs=${_rootfs:-'(mantener existente)'} modules=$_copy_mods docker=$_copy_docker"
        printf "  ¿Continuar? [s/N]: "
        read -r _ans
        case "$_ans" in
            s|S|y|Y|si|SI|yes|YES) ;;
            *) say "Cancelado" "🛑"; exit 0 ;;
        esac
    fi

    if [ -n "$_new_label" ]; then
        if command -v e2label >/dev/null 2>&1; then
            e2label "$_dev" "$_new_label" || { say_err "No se pudo etiquetar $_dev"; exit 1; }
            say_ok "Etiqueta aplicada" "$_dev -> LABEL=$_new_label"
        else
            say_warn "e2label no disponible" "omite etiquetado $_new_label"
        fi
    fi

    _mnt="/mnt/club-slot-prepare"
    mkdir -p "$_mnt"
    if mountpoint -q "$_mnt" 2>/dev/null; then
        say_err "Punto de montaje ocupado" "$_mnt"
        exit 1
    fi
    mount "$_dev" "$_mnt" || { say_err "No se pudo montar $_dev en $_mnt"; exit 1; }

    # 1. Despliegue de rootfs nuevo (si se pasó --rootfs y no --sync-only)
    if [ "$_sync_only" -eq 0 ] && [ -n "$_rootfs" ]; then
        say "Desplegando rootfs en $_dev" "📦" "$_rootfs"
        if [ -d "$_rootfs" ]; then
            if command -v rsync >/dev/null 2>&1; then
                rsync -aHAX --numeric-ids --exclude='/proc/*' --exclude='/sys/*' --exclude='/dev/*' \
                    --exclude='/run/*' --exclude='/tmp/*' --exclude='/lost+found' \
                    "$_rootfs/" "$_mnt/"
            else
                ( cd "$_rootfs" && tar --exclude='./proc/*' --exclude='./sys/*' --exclude='./dev/*' \
                    --exclude='./run/*' --exclude='./tmp/*' --exclude='./lost+found' -cf - . ) \
                    | tar -C "$_mnt" -xpf -
            fi
        else
            case "$_rootfs" in
                *.tar.gz|*.tgz)   tar -C "$_mnt" -xzpf "$_rootfs" ;;
                *.tar.xz)         tar -C "$_mnt" -xJpf "$_rootfs" ;;
                *.tar.zst)        zstd -dc "$_rootfs" | tar -C "$_mnt" -xpf - ;;
                *.tar)            tar -C "$_mnt" -xpf "$_rootfs" ;;
                *)                umount "$_mnt"; say_err "Formato rootfs no soportado" "$_rootfs"; exit 1 ;;
            esac
        fi
        mkdir -p "$_mnt/proc" "$_mnt/sys" "$_mnt/dev" "$_mnt/run" "$_mnt/tmp" "$_mnt$_SLOT_BOOT_MNT_DEFAULT"
        say_ok "Rootfs desplegado" "$_dev"
    fi

    # 2. Sincronizar identidad y estado de máquina A -> B
    say "Sincronizando identidad de máquina" "⚙️" "A -> $_mnt"
    mkdir -p "$_mnt/etc/club/local" "$_mnt/etc/ssh" "$_mnt/root/.ssh" "$_mnt/etc/docker"

    # /etc/club/local (sin copiar slot.try/slot.default al destino)
    if [ -d "$CLUB_ETC/local" ]; then
        for _lf in "$CLUB_ETC"/local/*; do
            [ -e "$_lf" ] || continue
            _bn="$(basename "$_lf")"
            case "$_bn" in
                slot.try|slot.default|slot.last_try) continue ;;
            esac
            cp -a "$_lf" "$_mnt/etc/club/local/"
        done
    fi

    # Usuarios y grupos (UIDs de proyectos en ZFS)
    for _uf in /etc/passwd /etc/group /etc/shadow /etc/fstab /etc/hostname; do
        [ -f "$_uf" ] && cp -a "$_uf" "$_mnt$_uf"
    done
    [ -f "$_mnt/etc/shadow" ] && chmod 600 "$_mnt/etc/shadow" 2>/dev/null || true

    # Claves SSH del host y root
    for _kf in /etc/ssh/ssh_host_*; do
        [ -f "$_kf" ] && cp -a "$_kf" "$_mnt/etc/ssh/"
    done
    if [ -f /root/.ssh/authorized_keys ]; then
        cp -a /root/.ssh/authorized_keys "$_mnt/root/.ssh/authorized_keys"
        chmod 700 "$_mnt/root/.ssh" 2>/dev/null || true
        chmod 600 "$_mnt/root/.ssh/authorized_keys" 2>/dev/null || true
    fi

    # Config de Docker
    [ -f /etc/docker/daemon.json ] && cp -a /etc/docker/daemon.json "$_mnt/etc/docker/daemon.json"

    # Módulos del kernel actual (clave para mantener kernel + zfs.ko)
    if [ "$_copy_mods" -eq 1 ]; then
        _kver="$(uname -r 2>/dev/null || true)"
        if [ -n "$_kver" ] && [ -d "/lib/modules/$_kver" ]; then
            say "Copiando módulos del kernel $_kver" "🧩" "/lib/modules/$_kver"
            mkdir -p "$_mnt/lib/modules"
            rm -rf "$_mnt/lib/modules/$_kver"
            cp -a "/lib/modules/$_kver" "$_mnt/lib/modules/"
        fi
    fi

    # Imágenes/capas de Docker en disco local (/var/lib/docker)
    if [ "$_copy_docker" -eq 1 ] && [ -d /var/lib/docker ]; then
        if pidof dockerd >/dev/null 2>&1; then
            say_warn "dockerd está en ejecución" "se hace pre-copia en caliente; recomienda una 2ª pasada breve tras parar dockerd o antes del reboot"
        fi
        say "Copiando /var/lib/docker" "🐳" "esto puede tardar unos segundos..."
        mkdir -p "$_mnt/var/lib/docker"
        if command -v rsync >/dev/null 2>&1; then
            rsync -aHAX --numeric-ids --delete /var/lib/docker/ "$_mnt/var/lib/docker/"
        else
            cp -a /var/lib/docker/. "$_mnt/var/lib/docker/"
        fi
        say_ok "/var/lib/docker sincronizado"
    fi

    # Asegurar punto de montaje para el boot slot A tras pivot_root
    mkdir -p "$_mnt$_SLOT_BOOT_MNT_DEFAULT"

    # 3. Validación antes de desmontar
    _slot_check_dir "$_mnt"
    _rc=$?

    sync
    umount "$_mnt" 2>/dev/null || say_warn "No se pudo desmontar $_mnt" "revísalo manualmente"
    rmdir "$_mnt" 2>/dev/null || true
    return $_rc
}

_slot_cmd_try() {
    _slot_require_root
    _target="${1:-}"
    [ -n "$_target" ] || { _slot_usage; exit 1; }
    shift 1

    _timeout="${CLUB_SLOT_TRY_TIMEOUT:-600}"
    _force=0
    while [ $# -gt 0 ]; do
        case "$1" in
            --force) _force=1; shift 1 ;;
            *[!0-9]*) say_err "Timeout inválido" "$1"; exit 1 ;;
            *)       _timeout="$1"; shift 1 ;;
        esac
    done

    _dev="$(_slot_resolve_once "$_target" || true)"
    [ -n "$_dev" ] && [ -b "$_dev" ] || { say_err "Dispositivo destino no encontrado" "$_target"; exit 1; }

    _cur="$(_slot_root_dev)"
    if [ -n "$_cur" ] && [ "$_dev" = "$_cur" ]; then
        say_err "Destino rechazado" "$_target ($_dev) ya es el root activo"
        exit 1
    fi

    if [ "$_force" -ne 1 ]; then
        _slot_cmd_check "$_dev" || {
            say_err "Abortado: el slot destino no pasó 'club slot check'" "corrige los errores o usa --force"
            exit 1
        }
    fi

    _cdir="$(_slot_ctrl_dir)"
    _slot_boot_rw || { say_err "No se pudo remontar el boot slot en escritura"; exit 1; }
    mkdir -p "$_cdir"
    {
        printf 'SLOT_TARGET="%s"\n' "$_target"
        printf 'SLOT_TIMEOUT="%s"\n' "$_timeout"
    } > "$_cdir/slot.try"
    sync
    _slot_boot_ro

    say_ok "Intento único armado (try-once)" "destino=$_target ($_dev)  timeout=${_timeout}s"
    printf "  Próximos pasos:\n"
    printf "    1. Reinicia con:  club reboot\n"
    printf "    2. Al entrar en el nuevo slot, valida con:  club status && club errors\n"
    if [ "$_timeout" -gt 0 ] 2>/dev/null; then
        printf "    3. Confirma antes de %ss con:  club slot commit\n" "$_timeout"
        printf "       (si algo falla o no confirmas, volverá solo al boot slot A)\n"
    else
        printf "    3. Confirma con:  club slot commit  (o reinicia para volver a A)\n"
    fi
}

_slot_cmd_commit() {
    _slot_require_root
    _slot_deadman_stop

    _cdir="$(_slot_ctrl_dir)"
    _pivoted=0
    _target=""
    if [ -r "$CLUB_RUN/slot.env" ]; then
        _pivoted="$(_slot_read_kv "$CLUB_RUN/slot.env" "SLOT_PIVOTED" || echo 0)"
        _target="$(_slot_read_kv "$CLUB_RUN/slot.env" "SLOT_TARGET" || true)"
    fi

    _slot_boot_rw || { say_err "No se pudo remontar el boot slot en escritura"; exit 1; }
    mkdir -p "$_cdir"
    rm -f "$_cdir/slot.try"

    if [ "$_pivoted" = "1" ]; then
        [ -n "$_target" ] || _target="$(_slot_root_dev)"
        printf 'SLOT_TARGET="%s"\n' "$_target" > "$_cdir/slot.default"
        sync
        _slot_boot_ro

        # Actualizar estado vivo en /run/club/slot.env
        if [ -r "$CLUB_RUN/slot.env" ]; then
            sed 's/^SLOT_MODE=.*/SLOT_MODE=default/; s/^SLOT_DEADLINE=.*/SLOT_DEADLINE=0/' \
                "$CLUB_RUN/slot.env" > "$CLUB_RUN/slot.env.tmp" 2>/dev/null \
                && mv -f "$CLUB_RUN/slot.env.tmp" "$CLUB_RUN/slot.env"
        fi
        say_ok "Slot confirmado como definitivo" "default=$_target (dead-man's switch desactivado)"
    else
        rm -f "$_cdir/slot.default"
        sync
        say_ok "Boot slot A confirmado como definitivo"
    fi
}

_slot_cmd_cancel() {
    _slot_require_root
    _cdir="$(_slot_ctrl_dir)"
    if [ -f "$_cdir/slot.try" ]; then
        _slot_boot_rw || { say_err "No se pudo remontar el boot slot en escritura"; exit 1; }
        rm -f "$_cdir/slot.try"
        sync
        _slot_boot_ro
        say_ok "Intento pendiente (slot.try) cancelado"
    else
        say "No había ningún slot.try pendiente" "ℹ️"
    fi
}

_slot_cmd_rollback() {
    _slot_require_root
    _do_reboot=0
    [ "${1:-}" = "--reboot" ] && _do_reboot=1

    _slot_deadman_stop
    _cdir="$(_slot_ctrl_dir)"
    _slot_boot_rw || { say_err "No se pudo remontar el boot slot en escritura"; exit 1; }
    rm -f "$_cdir/slot.try" "$_cdir/slot.default"
    sync
    _slot_boot_ro

    say_ok "Rollback preparado" "el próximo arranque volverá al boot slot A"
    if [ "$_do_reboot" -eq 1 ]; then
        say "Reiniciando hacia boot slot A..." "🔄"
        kill -INT 1 2>/dev/null || reboot
    else
        printf "  Ejecuta 'club reboot' cuando quieras volver al boot slot A.\n"
    fi
}

# ── Dispatcher cuando se ejecuta directamente ────────────────────────────────

if [ "${CLUB_SLOT_SOURCED:-0}" != "1" ]; then
    _sub="${1:-status}"
    [ $# -gt 0 ] && shift 1
    case "$_sub" in
        boot)     club_slot_boot_check ;;
        status)   _slot_cmd_status ;;
        check)    _slot_cmd_check "$@" ;;
        prepare)  _slot_cmd_prepare "$@" ;;
        try)      _slot_cmd_try "$@" ;;
        commit)   _slot_cmd_commit ;;
        cancel)   _slot_cmd_cancel ;;
        rollback) _slot_cmd_rollback "$@" ;;
        -h|--help) _slot_usage ;;
        *)        _slot_usage; exit 1 ;;
    esac
fi

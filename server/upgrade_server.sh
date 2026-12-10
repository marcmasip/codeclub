#!/usr/bin/env bash
# server/upgrade_server.sh — Upgrade quirúrgico in-place hacia PR-200 para clubserver
#
# Operación excepcional:
#   - Compila club-diag y club-term 100% estáticos (sin SDL2, cero dependencia de glibc).
#   - Empaqueta library/etc/club/, configuración local para clubserver y crontab PR-200.
#   - Envía y aplica todo en UNA sola conexión SSH (pide passphrase una única vez).
#   - Valida binarios, sintaxis POSIX (ash) y sshd -t ANTES de cambiar /sbin/init.
#   - Conserva /sbin/init.legacy + respaldo en /var/club/upgrade-backup-* para rollback inmediato.

set -euo pipefail

_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
. "$_dir/conf.sh"
. "$clib/show.sh"

STAGE_DIR="${CLUB_UPGRADE_STAGE:-/tmp/club-upgrade-stage}"
TARBALL="${STAGE_DIR}.tar.gz"
SSH_PORT="${CLUB_SSH_PORT:-}"
SSH_KEY=""
SWITCH_INIT=1
FORCE_LOCAL=0
AUTO_YES=0

usage() {
    cat <<'EOF'
Uso: ./server/upgrade_server.sh <comando> [argumentos] [opciones]

Comandos:
  build                      Compila binarios estáticos y genera el staging + tarball local
  push <alias|user@host>     Envía y aplica el upgrade en UNA sola conexión SSH (respeta ~/.ssh/config)
  rollback <alias|user@host> Restaura /sbin/init.legacy -> /sbin/init en el servidor remoto

Opciones:
  -p <puerto>                Sobreescribe puerto SSH (por defecto usa ~/.ssh/config)
  -i <clave>                 Sobreescribe clave privada SSH (por defecto usa ~/.ssh/config)
  --no-switch-init           Instala /etc/club, binarios y crontab, pero NO cambia /sbin/init aún
  --force-local              Sobreescribe /etc/club/local/* y /etc/crontabs/root si ya existen
  -y, --yes                  Sin confirmación interactiva

Ejemplos:
  ./server/upgrade_server.sh build
  ./server/upgrade_server.sh push clubserver --no-switch-init
  ./server/upgrade_server.sh push clubserver
  ./server/upgrade_server.sh push root@10.0.0.16 -p 2020
  ./server/upgrade_server.sh rollback clubserver
EOF
}

# ── Compilación estática de club-diag y club-term (/dev/fb0 sin SDL2) ────────

build_static_bins() {
    local dst="$1/usr/bin"
    mkdir -p "$dst"

    local diag_src="$ldir/develop/club-diag"
    local term_src="$ldir/develop/club-term"
    [[ -d "$diag_src/src" ]] || say_e "No encontrado" "$diag_src/src"
    [[ -d "$term_src/src" ]] || say_e "No encontrado" "$term_src/src"
    command -v gcc >/dev/null 2>&1 || say_e "Falta gcc en el host local para compilar estáticos"

    say "Compilando club-diag (estático)" "🩺" "$diag_src"
    gcc -O2 -Wall -Wextra -Wshadow -std=c11 -D_GNU_SOURCE -DCLUB_DIAG_VERSION='"0.1.0"' \
        -static -s -o "$dst/club-diag" \
        "$diag_src/src/main.c" \
        "$diag_src/src/collect.c" \
        "$diag_src/src/format.c" \
        "$diag_src/src/report.c"

    say "Compilando club-term (estático, /dev/fb0 sin SDL2)" "🎮" "$term_src"
    gcc -O2 -Wall -Wextra -Wpedantic -std=c11 -I"$term_src/src" \
        -static -s -o "$dst/club-term" \
        "$term_src/src/main.c" \
        "$term_src/src/gfx.c" \
        "$term_src/src/fx.c" \
        "$term_src/src/vt.c" \
        "$term_src/src/pty.c" \
        "$term_src/src/diag_feed.c" \
        "$term_src/src/hud.c" \
        "$term_src/src/panel.c" \
        "$term_src/src/backend_fb.c"

    local b ftype
    for b in club-diag club-term; do
        chmod 755 "$dst/$b"
        ftype="$(file "$dst/$b")"
        case "$ftype" in
            *"statically linked"*) ;;
            *) say_e "$b no se enlazó estáticamente" "$ftype" ;;
        esac
        say_ok "$b estático" "$(ls -lh "$dst/$b" | awk '{print $5}') — $(echo "$ftype" | sed 's/^[^:]*: //')"
    done
}

# ── Staging de /etc/club + /etc/club/local (perfil clubserver) ───────────────

write_local_configs() {
    local ldst="$1/etc/club/local.clubserver"
    mkdir -p "$ldst"

    cat > "$ldst/host.conf" <<'EOF'
# /etc/club/local/host.conf — clubserver (oficina, upgrade quirúrgico PR-200)

# Este host aún no tiene layout merged-/usr: garantizar /sbin en PATH de club y unidades
export PATH="/usr/sbin:/usr/bin:/sbin:/bin"

CLUB_HOSTNAME="clubserver"
CLUB_ROLE="server"

# Pre-vuelo y diagnóstico (00_sys.sh + club-diag)
CLUB_MIN_RAM_MB="512"
CLUB_MIN_ROOT_MB="50"
CLUB_DIAG_CONF="/etc/club/local/diag.conf"
CLUB_DIAG_STRICT="0"
CLUB_METRICS_ENABLED="1"

# Red y hora (10_network.sh, 15_time.sh)
CLUB_NET_IFACE="eth0"
CLUB_NET_WAIT="15"
CLUB_NTP_HOST="pool.ntp.org"
CLUB_TIME_WAIT="10"
CLUB_TIME_MIN_YEAR="2026"

# ZFS y datos (pool principal = dataclub; backupclub y backups quedan exportados)
CLUB_DATA_ZFS="1"
CLUB_ZFS_POOL="dataclub"
CLUB_ZFS_HOMES="homes"
CLUB_ZFS_COMP="lz4"
CLUB_ZFS_LOG_QUOTA="2G"
CLUB_DATA_MOUNTS="/home"

# Proyectos PR-200: vhosts (Traefik) primero, resto autodescubierto en /home/*/checkout/*/prod.sh
CLUB_PROJECTS="/home/vhosts/checkout/vhosts/prod.sh"
CLUB_PROJECT_TMPFS="1"
CLUB_PROJECT_TMP_SIZE="512M"

# Backup ZFS incremental diario al USB 'backupclub'
CLUB_BACKUP_PREFIX="daily-"
CLUB_BACKUP_KEEP_LOCAL="3"
CLUB_BACKUP_TARGETS="/etc/club/local/backup.targets"

# Rescate local (oficina con monitor y teclado físico; en Hetzner/remoto usar 0)
CLUB_RESCUE_ON_FAIL="1"

# Rotación de logs (0 = sin gzip sobre ZFS comprimido)
CLUB_LOG_MAX_MB="20"
CLUB_LOG_KEEP="7"
CLUB_LOG_COMPRESS="0"

# Consola framebuffer retro en tty2 (Alt+F1 mantiene tty1 stock de rescate)
CLUB_TERM_ENABLE="1"
CLUB_TERM_FB="/dev/fb0"
CLUB_TERM_VT="2"
CLUB_TERM_HUD="top"
CLUB_TERM_FX="full"
CLUB_TERM_SCANLINES="0"
EOF

    cat > "$ldst/sys.sh" <<'EOF'
# /etc/club/local/sys.sh — ajustes locales de clubserver (teclado ES, /var/lock, safemode)

sys_tune() {
    [ -n "${CLUB_HOSTNAME:-}" ] && hostname "$CLUB_HOSTNAME" 2>/dev/null || true
    [ -f /etc/sysctl.conf ] && sysctl -p /etc/sysctl.conf >/dev/null 2>&1 || true
    [ -w /proc/sys/kernel/printk ] && echo "4 4 1 7" > /proc/sys/kernel/printk 2>/dev/null || true

    # Compatibilidad con utilidades legacy que esperan /var/lock
    if [ ! -e /var/lock ] && [ ! -L /var/lock ]; then
        ln -s /run /var/lock 2>/dev/null || true
    fi

    # Mapa de teclado español en consola física
    if [ -r /usr/share/keymaps/es.kmap ] && command -v loadkmap >/dev/null 2>&1; then
        loadkmap < /usr/share/keymaps/es.kmap 2>/dev/null || true
    fi

    # Parámetro de kernel 'safemode' (como en el init legacy)
    if grep -q 'safemode' /proc/cmdline 2>/dev/null; then
        say_warn "MODO SEGURO (safemode)" "Sal de la shell (exit) para continuar el arranque"
        /bin/sh </dev/console >/dev/console 2>&1 || /bin/sh
    fi
    return 0
}
EOF

    cat > "$ldst/network.sh" <<'EOF'
# /etc/club/local/network.sh — red clubserver (udhcpc sobre eth0 + fallback estático de oficina)

_club_pick_iface() {
    if [ -n "${CLUB_NET_IFACE:-}" ] && [ -d "/sys/class/net/$CLUB_NET_IFACE" ]; then
        printf '%s' "$CLUB_NET_IFACE"
        return 0
    fi
    for _dev in /sys/class/net/*; do
        [ -d "$_dev/device" ] || continue
        _ifn="$(basename "$_dev")"
        [ "$_ifn" = "lo" ] && continue
        printf '%s' "$_ifn"
        return 0
    done
    printf '%s' "${CLUB_NET_IFACE:-eth0}"
}

start() {
    net_lo
    _if="$(_club_pick_iface)"
    net_wait_iface "$_if" 10 || {
        club_diag_set "NET_STATE" "no_iface"
        say_warn "Interfaz no encontrada" "$_if"
        return 1
    }

    # Levantar enlace y dar 1s al switch/NIC antes de pedir DHCP (como en init legacy)
    ip link set "$_if" up 2>/dev/null || ifconfig "$_if" up 2>/dev/null || true
    sleep 1

    if net_dhcp "$_if" && net_wait_route "$_if" "${CLUB_NET_WAIT:-15}"; then
        return 0
    fi

    # Fallback estático de oficina si DHCP no respondió
    say_warn "DHCP falló en $_if" "aplicando fallback estático 192.168.1.10/24"
    killall udhcpc 2>/dev/null || true
    net_static "$_if" "192.168.1.10/24" "192.168.1.1" "1.1.1.1"
}
EOF

    cat > "$ldst/data.sh" <<'EOF'
# /etc/club/local/data.sh — carga módulos ZFS (spl/zfs) e importa solo dataclub
# Evita ejecutar mount -a sobre el /etc/fstab legacy malformado y mantiene exportados backupclub/backups.

start() {
    _pool="${CLUB_ZFS_POOL:-dataclub}"

    # Soporte parámetro kernel datapool=<nombre|none> (compatibilidad init legacy)
    for _param in $(cat /proc/cmdline 2>/dev/null); do
        case "$_param" in
            datapool=*) _pool="${_param#datapool=}" ;;
        esac
    done

    if [ "$_pool" = "none" ]; then
        say "Inicio sin pool ZFS (datapool=none)" "💾"
        club_diag_set "DATA_STATE" "skipped"
        club_persist_sync
        return 0
    fi

    # Cargar módulos ZFS del kernel 6.16.12
    modprobe spl 2>/dev/null || true
    modprobe zfs 2>/dev/null || true

    command -v zpool >/dev/null 2>&1 || {
        say_err "zpool no disponible"
        club_diag_set "DATA_STATE" "fail_zfs"
        return 1
    }

    mkdir -p /home

    # 1. Import rápido por caché (solo pool principal, sin montar pools de backup)
    if ! zpool list "$_pool" >/dev/null 2>&1; then
        if [ -f /etc/zfs/zpool.cache ]; then
            zpool import -c /etc/zfs/zpool.cache -N -f "$_pool" >/dev/null 2>&1 || true
        fi
    fi

    # 2. Fallback: escaneo de discos solo para $_pool
    if ! zpool list "$_pool" >/dev/null 2>&1; then
        if ! zpool import -N -f "$_pool"; then
            say_err "No se pudo importar pool ZFS" "$_pool"
            club_diag_set "DATA_STATE" "fail_zfs"
            return 1
        fi
    fi

    if ! zfs mount -a; then
        say_err "Fallo en zfs mount -a" "$_pool"
        club_diag_set "DATA_STATE" "fail_zfs"
        return 1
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
    club_diag_set "ZFS_POOLS" "$(zpool list -H -o name 2>/dev/null | tr '\n' ',' | sed 's/,$//')"
    club_persist_sync
    return 0
}

stop() {
    club_persist_sync
    sync
    data_project_tmpfs_stop
    data_zfs_stop
    return 0
}
EOF

    cat > "$ldst/backup.targets" <<'EOF'
# /etc/club/local/backup.targets — clubserver
# Formato: nombre  tipo  destino  keep_dias  opciones
# El disco mecánico 'backups' (/dev/sda1) queda fuera del automatismo.
# El USB 'backupclub' (/dev/sdb1) se importa bajo demanda y se exporta al terminar.
local-usb   local   backupclub/backups   7   import=backupclub,compress=1
EOF

    cat > "$ldst/diag.conf" <<'EOF'
# /etc/club/local/diag.conf — contrato de hardware y umbrales para clubserver
# Nota: EXPECT_TAINT_MAX se deja comentado porque el módulo ZFS OOT marca taint en el kernel.

EXPECT_CGROUP2=1
EXPECT_YEAR_MIN=2025

TEMP_WARN=80
TEMP_CRIT=92
TEMP_IGNORE=AUXTIN

MEM_AVAIL_WARN_PCT=15
MEM_AVAIL_CRIT_PCT=5

DISK_FREE_WARN_PCT=15
DISK_FREE_CRIT_PCT=5
DISK_PATHS="/ /home"

PSI_WARN=20
PSI_CRIT=50

NET_IFACE=eth0
EOF
}

write_remote_applier() {
    local dst="$1/apply.sh"

    cat > "$dst" <<'EOF'
#!/bin/sh
# Script remoto ejecutado dentro de /tmp/club-upgrade.<pid>/ sobre clubserver
set -eu

export PATH="/usr/sbin:/usr/bin:/sbin:/bin"

SWITCH_INIT=1
FORCE_LOCAL=0

for _arg in "$@"; do
    case "$_arg" in
        --no-switch-init) SWITCH_INIT=0 ;;
        --force-local)    FORCE_LOCAL=1 ;;
    esac
done

if [ "$(id -u)" -ne 0 ]; then
    echo "ERROR: debe ejecutarse como root" >&2
    exit 1
fi

SRC_DIR="$(cd -- "$(dirname -- "$0")" && pwd)"
STAMP="$(date '+%Y%m%d-%H%M%S')"
BKP_DIR="/var/club/upgrade-backup-${STAMP}"

echo "=== [1/5] Respaldo previo en $BKP_DIR ==="
mkdir -p "$BKP_DIR" /var/club/error /var/log/club /etc/crontabs /etc/club/local /etc/club/svc

if [ -e /sbin/init ] && [ ! -L /sbin/init ]; then
    cp -a /sbin/init "$BKP_DIR/init.legacy"
    if [ ! -e /sbin/init.legacy ]; then
        cp -a /sbin/init /sbin/init.legacy
        chmod 755 /sbin/init.legacy
        echo "  Guardado /sbin/init.legacy (respaldo arrancable con init=/sbin/init.legacy)"
    fi
elif [ -L /sbin/init ]; then
    ls -l /sbin/init > "$BKP_DIR/init.symlink"
fi

[ -f /var/spool/cron/crontabs/root ] && cp -a /var/spool/cron/crontabs/root "$BKP_DIR/crontab.legacy"
[ -f /etc/crontabs/root ]            && cp -a /etc/crontabs/root "$BKP_DIR/crontab.etc.bak"
[ -d /etc/club ]                     && cp -a /etc/club "$BKP_DIR/etc_club.bak"

echo "=== [2/5] Instalando binarios estáticos club-diag y club-term ==="
cp -f "$SRC_DIR/usr/bin/club-diag" /usr/bin/club-diag
cp -f "$SRC_DIR/usr/bin/club-term" /usr/bin/club-term
chmod 755 /usr/bin/club-diag /usr/bin/club-term

echo "  Probando club-diag en vivo..."
_drc=0
/usr/bin/club-diag --compact --fast || _drc=$?
if [ "$_drc" -ge 126 ]; then
    echo "ERROR: club-diag no se pudo ejecutar (exit $_drc)" >&2
    exit 1
fi
echo "  club-diag ejecutado OK (rc=$_drc: 0=ok, 1=warn, 2=fail)"

echo "=== [3/5] Instalando /etc/club/, servicios y configuración local ==="
for _item in club host.conf init lib.sh project.sh slot.sh svc.sh unit.sh; do
    cp -f "$SRC_DIR/etc/club/$_item" "/etc/club/$_item"
done
for _sub in boot svc-avail tasks local.examples; do
    rm -rf "/etc/club/$_sub"
    cp -a "$SRC_DIR/etc/club/$_sub" "/etc/club/$_sub"
done

chmod 755 /etc/club/init /etc/club/club /etc/club/project.sh /etc/club/slot.sh
chmod 755 /etc/club/boot/*.sh /etc/club/svc-avail/*.sh /etc/club/tasks/*.sh

# Enlaces de servicios de servidor
for _s in 05_syslogd.sh 10_sshd.sh 20_dockerd.sh 35_crond.sh 90_tty1.sh; do
    ln -sfn "../svc-avail/$_s" "/etc/club/svc/$_s"
done

# Configs locales de clubserver (no pisa existentes salvo --force-local)
for _lf in host.conf sys.sh network.sh data.sh backup.targets diag.conf; do
    if [ "$FORCE_LOCAL" -eq 1 ] || [ ! -f "/etc/club/local/$_lf" ]; then
        cp -f "$SRC_DIR/etc/club/local.clubserver/$_lf" "/etc/club/local/$_lf"
        echo "  Instalado /etc/club/local/$_lf"
    else
        echo "  Conservado /etc/club/local/$_lf (ya existía; usa --force-local para sobreescribir)"
    fi
done

# CLI 'club' accesible tanto en /usr/sbin (PATH interactivo) como en /sbin
ln -sfn /etc/club/club /usr/sbin/club
ln -sfn /etc/club/club /sbin/club

# Crontab PR-200 (/etc/crontabs/root; el crond legacy sigue en /var/spool/cron hasta reiniciar)
if [ "$FORCE_LOCAL" -eq 1 ] || [ ! -f /etc/crontabs/root ]; then
    cp -f "$SRC_DIR/etc/crontabs/root" /etc/crontabs/root
    chmod 600 /etc/crontabs/root
    echo "  Instalado /etc/crontabs/root"
else
    echo "  Conservado /etc/crontabs/root (ya existía)"
fi

echo "=== [4/5] Validación pre-cambio con /bin/sh y binarios del servidor ==="
for _shf in \
    /etc/club/init /etc/club/club /etc/club/lib.sh /etc/club/svc.sh /etc/club/unit.sh \
    /etc/club/project.sh /etc/club/slot.sh \
    /etc/club/boot/*.sh /etc/club/svc-avail/*.sh /etc/club/tasks/*.sh \
    /etc/club/local/host.conf /etc/club/local/sys.sh /etc/club/local/network.sh /etc/club/local/data.sh
do
    [ -f "$_shf" ] || continue
    /bin/sh -n "$_shf"
done
echo "  Sintaxis POSIX (/bin/sh -n): OK"

_missing=""
for _bin in busybox sshd dockerd crond syslogd klogd udhcpc ip ntpd zpool zfs modprobe mountpoint getty club-diag club-term; do
    command -v "$_bin" >/dev/null 2>&1 || _missing="$_missing $_bin"
done
if [ -n "$_missing" ]; then
    echo "ERROR: faltan binarios requeridos en PATH:$_missing" >&2
    exit 1
fi
echo "  Binarios críticos en PATH: OK"

if [ -f /etc/sshd.conf ]; then
    /usr/sbin/sshd -t -f /etc/sshd.conf
    echo "  sshd -t -f /etc/sshd.conf: OK"
else
    /usr/sbin/sshd -t
    echo "  sshd -t: OK"
fi

echo ""
echo "  --- Vista previa: club backup status ---"
/usr/sbin/club backup status || true

echo ""
echo "=== [5/5] Activación de /sbin/init ==="
if [ "$SWITCH_INIT" -eq 1 ]; then
    if [ ! -x /sbin/init.legacy ]; then
        echo "ERROR: falta /sbin/init.legacy; abortando cambio de /sbin/init por seguridad" >&2
        exit 1
    fi
    ln -sfn /etc/club/init /sbin/init
    echo "  /sbin/init -> /etc/club/init ACTIVADO para el próximo reinicio."
    echo "  Rollback instantáneo:"
    echo "    - En caliente: cp -a /sbin/init.legacy /sbin/init"
    echo "    - En GRUB:     añadir init=/sbin/init.legacy"
else
    echo "  Modo --no-switch-init: /sbin/init NO modificado todavía."
    echo "  Cuando valides 'club diag' y 'club backup', activa con:"
    echo "    ln -sfn /etc/club/init /sbin/init"
fi

echo ""
echo "=== Upgrade quirúrgico completado ==="
EOF
    chmod 755 "$dst"
}

stage_all() {
    rm -rf "$STAGE_DIR"
    mkdir -p "$STAGE_DIR/etc/club" "$STAGE_DIR/etc/crontabs" "$STAGE_DIR/usr/bin"

    build_static_bins "$STAGE_DIR"

    say "Preparando /etc/club y /etc/club/local" "📦" "$STAGE_DIR"
    local item
    for item in club host.conf init lib.sh project.sh slot.sh svc.sh unit.sh; do
        cp -a "$ldir/etc/club/$item" "$STAGE_DIR/etc/club/$item"
    done
    for item in boot svc-avail tasks local.examples; do
        cp -a "$ldir/etc/club/$item" "$STAGE_DIR/etc/club/$item"
    done

    write_local_configs "$STAGE_DIR"
    chmod 644 "$STAGE_DIR/etc/club/local.clubserver/"*

    cat > "$STAGE_DIR/etc/crontabs/root" <<'EOF'
# codeclub server crontab (PR-200)
0 * * * * /etc/club/tasks/logrotate.sh start >/dev/null 2>&1
*/5 * * * * /etc/club/tasks/metrics.sh start >/dev/null 2>&1
30 3 * * * /etc/club/tasks/backup.sh start >/dev/null 2>&1
EOF
    chmod 600 "$STAGE_DIR/etc/crontabs/root"

    write_remote_applier "$STAGE_DIR"

    # Validación local de sintaxis POSIX antes de enviar nada
    local shf
    for shf in \
        "$STAGE_DIR/apply.sh" \
        "$STAGE_DIR/etc/club/init" "$STAGE_DIR/etc/club/club" \
        "$STAGE_DIR/etc/club/lib.sh" "$STAGE_DIR/etc/club/svc.sh" "$STAGE_DIR/etc/club/unit.sh" \
        "$STAGE_DIR/etc/club/boot/"*.sh "$STAGE_DIR/etc/club/svc-avail/"*.sh "$STAGE_DIR/etc/club/tasks/"*.sh \
        "$STAGE_DIR/etc/club/local.clubserver/"*.conf "$STAGE_DIR/etc/club/local.clubserver/"*.sh
    do
        [[ -f "$shf" ]] || continue
        [[ "$shf" == *diag.conf ]] && continue
        sh -n "$shf" || say_e "Error de sintaxis en staging" "$shf"
    done

    tar --owner=0 --group=0 -C "$STAGE_DIR" -czf "$TARBALL" .
    say_ok "Staging y paquete listos" "$TARBALL ($(ls -lh "$TARBALL" | awk '{print $5}'))"
}

# ── Parseo de argumentos ─────────────────────────────────────────────────────

cmd="${1:-}"
[[ -n "$cmd" ]] || { usage; exit 1; }
shift

target=""
if [[ "$cmd" == "push" || "$cmd" == "rollback" ]]; then
    [[ $# -ge 1 ]] || say_e "Falta destino <alias|user@host>" "Ej: $0 $cmd clubserver"
    target="$1"
    shift
fi

while [[ $# -gt 0 ]]; do
    case "$1" in
        -p)
            shift; [[ $# -ge 1 ]] || say_e "Falta valor para -p"
            SSH_PORT="$1"
            ;;
        -i)
            shift; [[ $# -ge 1 ]] || say_e "Falta valor para -i"
            SSH_KEY="$1"
            ;;
        --no-switch-init) SWITCH_INIT=0 ;;
        --force-local)    FORCE_LOCAL=1 ;;
        -y|--yes)         AUTO_YES=1 ;;
        -h|--help)        usage; exit 0 ;;
        *)                say_e "Opción desconocida" "$1" ;;
    esac
    shift
done

ssh_opts=()
[[ -n "$SSH_PORT" ]] && ssh_opts+=(-p "$SSH_PORT")
[[ -n "$SSH_KEY" ]]  && ssh_opts+=(-i "$SSH_KEY")

case "$cmd" in
    build)
        stage_all
        echo ""
        say "Puedes revisar los ficheros antes de enviar" "🔎" "$STAGE_DIR/etc/club/local.clubserver/"
        ls -la "$STAGE_DIR/usr/bin/" "$STAGE_DIR/etc/club/local.clubserver/"
        ;;

    push)
        stage_all
        echo ""
        say "Resumen del upgrade quirúrgico" "🚀" "destino=$target (${SSH_PORT:+puerto $SSH_PORT}${SSH_PORT:-~/.ssh/config})"
        echo "  - Binarios estáticos : /usr/bin/club-diag, /usr/bin/club-term"
        echo "  - Init PR-200        : /etc/club/ + /usr/sbin/club + /sbin/club"
        echo "  - Servicios activos  : 05_syslogd, 10_sshd, 20_dockerd, 35_crond, 90_tty1"
        echo "  - Config local       : /etc/club/local/{host.conf,sys.sh,network.sh,data.sh,backup.targets,diag.conf}"
        echo "  - Crontab PR-200     : /etc/crontabs/root (logrotate horario, metrics 5m, backup 03:30)"
        if [[ "$SWITCH_INIT" -eq 1 ]]; then
            echo "  - /sbin/init         : respaldo en /sbin/init.legacy y enlace -> /etc/club/init"
        else
            echo "  - /sbin/init         : SIN CAMBIOS (--no-switch-init)"
        fi
        echo "  - Transporte         : 1 sola conexión SSH desde $TARBALL (1 sola passphrase vía /dev/tty)"
        echo ""

        if [[ "$AUTO_YES" -ne 1 ]]; then
            show_confirm "¿Enviar y aplicar upgrade quirúrgico en $target?" || exit 0
        fi

        remote_flags=""
        [[ "$SWITCH_INIT" -eq 0 ]] && remote_flags="$remote_flags --no-switch-init"
        [[ "$FORCE_LOCAL" -eq 1 ]] && remote_flags="$remote_flags --force-local"

        say "Enviando y aplicando en $target (1 conexión SSH)..." "📡"
        ssh "${ssh_opts[@]}" "$target" \
            "sh -c 'set -eu; d=/tmp/club-upgrade.\$\$; trap \"rm -rf \$d\" EXIT; mkdir -p \"\$d\"; tar -xzf - -C \"\$d\"; sh \"\$d/apply.sh\"${remote_flags}'" \
            < "$TARBALL"

        say_ok "Push completado en $target"
        ;;

    rollback)
        if [[ "$AUTO_YES" -ne 1 ]]; then
            show_confirm "¿Restaurar /sbin/init.legacy -> /sbin/init en $target?" || exit 0
        fi
        ssh "${ssh_opts[@]}" "$target" \
            'sh -c "set -eu; [ -x /sbin/init.legacy ] || { echo \"ERROR: no existe /sbin/init.legacy\" >&2; exit 1; }; rm -f /sbin/init; cp -a /sbin/init.legacy /sbin/init; ls -l /sbin/init /sbin/init.legacy; echo \"Rollback OK: /sbin/init restaurado\""'
        say_ok "Rollback aplicado en $target"
        ;;

    -h|--help)
        usage
        ;;

    *)
        say_e "Comando desconocido" "$cmd"
        ;;
esac

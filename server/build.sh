#!/usr/bin/env bash
# codeclub server rootfs builder (flat pick_* API + profiles over $rootfs)

set -euo pipefail

_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
. "$_dir/conf.sh"
. "$clib/show.sh"
. "$clib/binpick.sh"
. "$_dir/picks.sh"

_list_items() {
    grep -E '^\s*pick_[a-zA-Z0-9_]+\s*\(' "$_dir/picks.sh" |
        sed -E 's/^\s*pick_([a-zA-Z0-9_]+).*/\1/'
}

_run_items() {
    local item
    for item in "$@"; do
        declare -F "pick_${item}" >/dev/null || say_e "Pieza no encontrada" "pick_${item} en $_dir/picks.sh"
        say "[server] $item" "⚙️"
        "pick_${item}"
    done
}

usage() {
    echo "Uso: $0 <comando | pieza [pieza...]>"
    echo "  list                   Lista perfiles y piezas pick_* disponibles"
    echo "  host                   Ensambla el servidor hierro completo en \$odir y verifica ELF"
    echo "  minimal                Ensambla un servidor mínimo arrancable (sin Docker ni ZFS)"
    echo "  check                  Verifica dependencias ELF y rutas críticas en \$odir"
    echo "  pick <bin> [subdir]    Copia un binario suelto y sus dependencias ELF en \$odir"
    echo "  clean                  Elimina \$odir (\$rootfs) para reconstruir desde cero"
    echo "  <pieza> [pieza...]     Ejecuta una o varias funciones pick_<pieza> de picks.sh"
    echo "  Vars: CLUB_ODIR=$odir  CLUB_SYSROOT=$sysroot  CLUB_STRIP=$pick_strip"
}

cmd="${1:-}"
case "$cmd" in
    list)
        say "Perfiles" "🖥️" "host (completo) | minimal (sin docker/zfs)"
        say "Piezas"   "📦" "$(_list_items | tr '\n' ' ')"
        ;;

    host)
        say "Construyendo perfil server hierro" "🖥️" "$odir (sysroot=$sysroot)"
        _run_items layout nss etc_base init net ssh iptables rsync disk zfs docker git busybox
        binpick_check "$odir"
        say_ok "Perfil server hierro completado" "$odir"
        ;;

    minimal)
        say "Construyendo perfil server minimal" "🖥️" "$odir (sysroot=$sysroot)"
        CLUB_SERVER_SVCS="${CLUB_SERVER_SVCS:-05_syslogd.sh 10_sshd.sh 35_crond.sh 90_tty1.sh}"
        _run_items layout nss etc_base init net ssh rsync disk busybox
        binpick_check "$odir"
        say_ok "Perfil server minimal completado" "$odir"
        ;;

    check)
        binpick_check "$odir"
        ;;

    pick)
        shift
        [[ $# -ge 1 ]] || say_e "Uso: $0 pick <binario> [subdir]"
        bin="$1"
        sub="${2:-}"
        mkdir -p "$odir"
        if [[ -n "$sub" ]]; then
            pick_bin_to "$sub" "$bin"
        else
            pick_bin "$bin"
        fi
        say_ok "Binpick completado" "$bin -> $odir"
        ;;

    clean)
        [[ -d "$odir" ]] || { say "Nada que limpiar" "🧹" "$odir"; exit 0; }
        [[ "${2:-}" == "--force" || "${2:-}" == "-f" ]] ||
            show_confirm "¿Eliminar $odir por completo?" || exit 0
        rm -rf "$odir"
        say_ok "Rootfs limpiado" "$odir"
        ;;

    ""|-h|--help)
        usage
        exit 1
        ;;

    *)
        _run_items "$@"
        ;;
esac

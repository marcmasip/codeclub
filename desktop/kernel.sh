#!/usr/bin/env bash
# codeclub kernel builder (multi-device)

set -euo pipefail

_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
. "$_dir/conf.sh"
. "$clib/show.sh"

kcdir="${CLUB_KCDIR:-${KCDIR:-${kcdir:-$ldir/kernel}}}"
if [[ -n "${CLUB_KSRC:-}" ]]; then
    ksrc="$CLUB_KSRC"
elif [[ -n "${CLUB_KNV:-${KNV:-}}" ]]; then
    ksrc="$ldir/develop/linux-${CLUB_KNV:-$KNV}"
else
    ksrc="$ldir/develop/linux"
fi
knv="${CLUB_KNV:-${KNV:-$(basename "$(realpath "$ksrc" 2>/dev/null || printf '%s' "$ksrc")")}}"
knv="${knv#linux-}"

usage() {
    echo "Uso: $0 <list|conf|save|make|modules|install> [perfil]"
    echo "  Perfiles en $kcdir (ej. desktop, server, mac, pi, work)"
    echo "  Vars: CLUB_KNV=$knv  CLUB_KSRC=$ksrc  CLUB_KDIR=$kdir  CLUB_JOBS=$jobs"
}

cmd="${1:-}"
target="${2:-}"

if [[ "$cmd" == "list" ]]; then
    for cfg in "$kcdir"/.config-linux-club-*; do
        [[ -f "$cfg" ]] || continue
        name="$(basename "$cfg")"
        say "${name#.config-linux-club-}" "🐧" "$cfg"
    done
    exit 0
fi

[[ -n "$cmd" && -n "$target" ]] || { usage; exit 1; }

kn="linux-club-$target"
kout="$bdir/$kn"

case "$cmd" in
    conf)
        say "Configurando $kn" "🐧" "src=$ksrc out=$kout"
        mkdir -p "$kout"
        if [[ ! -e "$kout/.config" ]]; then
            if [[ -f "$kcdir/.config-$kn-$knv" ]]; then
                cp "$kcdir/.config-$kn-$knv" "$kout/.config"
            elif [[ -f "$kcdir/.config-$kn" ]]; then
                cp "$kcdir/.config-$kn" "$kout/.config"
            fi
        fi
        make -C "$ksrc" O="$kout" menuconfig
        make -C "$ksrc" O="$kout" prepare
        ;;

    save)
        [[ -e "$kout/.config" ]] || say_e "No existe .config en" "$kout"
        cp "$kout/.config" "$kcdir/.config-$kn"
        say_ok "Configuración guardada" "$kcdir/.config-$kn"
        ;;

    make)
        say "Compilando $kn (bzImage)" "🔨" "-j$jobs"
        mkdir -p "$kout"
        make -j"$jobs" -C "$ksrc" O="$kout" bzImage
        saydir "$kout/arch/x86/boot/bzImage"
        ;;

    modules)
        say "Compilando módulos $kn" "🧩" "-j$jobs"
        mkdir -p "$kout/dist"
        make -j"$jobs" -C "$ksrc" O="$kout" modules &&
        make -C "$ksrc" O="$kout" INSTALL_MOD_PATH="$kout/dist" modules_install
        saydir "$kout/dist"
        ;;

    install)
        bz="$kout/arch/x86/boot/bzImage"
        [[ -f "$bz" ]] || say_e "No existe bzImage compilado" "$bz"
        mkdir -p "$kdir"
        cp -v "$bz" "$kdir/$kn"
        say_ok "Kernel instalado" "$kdir/$kn"
        ;;

    *)
        usage
        exit 1
        ;;
esac

#!/usr/bin/env bash
# codeclub desktop: rootfs, cross-tools, disk image & chroot preparation

set -euo pipefail

_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
. "$_dir/conf.sh"
. "$clib/show.sh"

# Por defecto trabajamos sobre el directorio rootfs ($rootfs).
# Para usar una imagen montada como destino: CLUB_ODIR="$mdir" ./prepare.sh ...
odir="${CLUB_ODIR:-$rootfs}"
. "$clib/disk.sh"

instalar_sistema_lfs() {
    local dir_origen="$1"
    local dir_destino="$2"

    [[ -n "$dir_origen" && -n "$dir_destino" ]] || say_e "Uso: instalar_sistema_lfs <tarballs> <destino>"
    [[ -d "$dir_origen" ]] || say_e "No existe el directorio origen" "$dir_origen"
    mkdir -p "$dir_destino"

    if [[ "$EUID" -ne 0 ]]; then
        say_warn "No estás ejecutando como root" "Es recomendable ser root para preservar UID/GID y permisos"
        show_confirm "Continuar de todos modos?" || return 1
    fi

    shopt -s nullglob
    local archivos=("$dir_origen"/*/latest.tar.* "$dir_origen"/*.tar.*)
    shopt -u nullglob

    (( ${#archivos[@]} > 0 )) || say_e "No se encontraron archivos .tar.* en" "$dir_origen"

    say "Desempaquetando paquetes base" "📦" "$dir_origen -> $dir_destino (${#archivos[@]} archivos)"
    local paquete
    for paquete in "${archivos[@]}"; do
        say "Extrayendo" "📦" "$(basename "$paquete")"
        tar -xpf "$paquete" --numeric-owner --keep-directory-symlink -C "$dir_destino" ||
            say_e "Error crítico al extraer" "$paquete"
    done

    say_ok "Instalación base completada" "$dir_destino"
}

snapshot_rootfs() {
    local dest="${1:-$fdir}"
    [[ -d "$odir" ]] || say_e "No existe rootfs" "$odir"

    if [[ "$dest" == *.tar.* ]]; then
        mkdir -p "$(dirname "$dest")"
        say "Guardando checkpoint tarball" "📸" "$odir -> $dest"
        sudo tar --numeric-owner -cpf "$dest" \
            --exclude='./proc/*' --exclude='./sys/*' --exclude='./dev/*' \
            --exclude='./run/*' --exclude='./tmp/*' --exclude='./root/club/*' \
            -C "$odir" . &&
        say_ok "Checkpoint guardado" "$dest"
    else
        mkdir -p "$dest"
        local rflags
        rflags="$(disk_rsync_flags)"
        say "Sincronizando base release lvl $lvl" "📸" "$odir -> $dest (rsync $rflags)"
        sudo rsync "$rflags" --delete \
            --exclude='/proc/*' --exclude='/sys/*' --exclude='/dev/*' \
            --exclude='/run/*' --exclude='/tmp/*' --exclude='/tools' \
            --exclude='/root/club/*' \
            "$odir/" "$dest/" &&
        say_ok "Base sincronizada" "$dest"
    fi
}

usage() {
    echo "Uso: $0 <comando> [args]"
    echo "  Fase 1 (rootfs en $odir):"
    echo "    tools|stage1 <list|all|once|item>  Alias de ./install.sh stage1 ..."
    echo "    fetch [all|cap[:hasta]...]  Pre-descarga tarballs en \$ldir/tarball (defecto: stage2 core:curl)"
    echo "    join                        Entra por chroot a \$odir (con /root/club montado)"
    echo "    quit                        Desmonta binds del chroot en \$odir"
    echo "    snapshot [ruta|.tar.gz]     Exporta \$odir a \$fdir (o checkpoint .tar.*)"
    echo "  Imagen y emulación ($oimg):"
    echo "    disk-pack [MB]              Genera \$oimg ext4 desde \$odir (mkfs.ext4 -d, sin loop)"
    echo "    disk-sync                   Sincroniza delta \$odir -> \$oimg (rápido para QEMU)"
    echo "    disk-create [MB]            Crea imagen ext4 vacía en \$oimg"
    echo "    disk-mount | disk-umount    Monta/desmonta \$oimg en \$mdir"
    echo "    disk-export|flash <dev>     Vuelca \$oimg a un disco físico (/dev/sdX)"
    echo "    disk-load                   Desempaqueta paquetes de \$pdir en \$odir"
    echo "  Vars: CLUB_ODIR=$odir  CLUB_OIMG=$oimg  CLUB_OSIZE=$osize  CLUB_LVL=$lvl"
}

case "${1:-}" in
    tools|stage1)       shift; exec "$_dir/install.sh" stage1 "${@:-list}" ;;
    fetch)
        shift
        if [[ "${1:-}" == "all" ]]; then
            exec "$_dir/install.sh" fetch stage1 stage2 core
        elif (( $# > 0 )); then
            exec "$_dir/install.sh" fetch "$@"
        else
            exec "$_dir/install.sh" fetch stage2 core:curl
        fi
        ;;
    join)               disk_join   "$odir" ;;
    quit)               disk_chroot_umount "$odir" && say_ok "join: quit" ;;
    snapshot)           snapshot_rootfs "${2:-$fdir}" ;;
    disk-pack)          disk_pack   "$odir" "$oimg" "${2:-$osize}" ;;
    disk-sync)          disk_sync   "$odir" "$oimg" "$mdir" ;;
    disk-create)        disk_create "$oimg" "${2:-$osize}" ;;
    disk-mount)         disk_mount  "$oimg" "$mdir" ;;
    disk-umount)        disk_umount "$mdir" ;;
    disk-export|flash)  disk_flash  "${2:-}" "$oimg" ;;
    disk-load)          instalar_sistema_lfs "$pdir" "$odir" ;;
    *)                  usage; exit 1 ;;
esac

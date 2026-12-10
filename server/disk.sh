#!/usr/bin/env bash
# codeclub server rootfs packing, disk image & chroot lifecycle

set -euo pipefail

_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
. "$_dir/conf.sh"
. "$clib/show.sh"
. "$clib/disk.sh"

usage() {
    echo "Uso: $0 <pack [MB]|sync|create [MB]|mount|umount|join|quit|flash <dev>>"
    echo "  pack [MB]     Genera \$oimg ext4 desde \$rootfs (mkfs.ext4 -d, sin loop)"
    echo "  sync          Sincroniza delta \$rootfs -> \$oimg (rápido para QEMU)"
    echo "  join / quit   Entra/sale por chroot en \$odir (defecto: \$rootfs)"
    echo "  create/mount/umount/flash  Operaciones sobre \$oimg (montado en \$mdir)"
    echo "  Vars: CLUB_ROOTFS=$rootfs  CLUB_OIMG=$oimg  CLUB_MDIR=$mdir  CLUB_OSIZE=$osize"
}

case "${1:-}" in
    pack)         disk_pack   "$rootfs" "$oimg" "${2:-$osize}" ;;
    sync)         disk_sync   "$rootfs" "$oimg" "$mdir" ;;
    create)       disk_create "$oimg" "${2:-$osize}" ;;
    mount)        disk_mount  "$oimg" "$mdir" ;;
    umount)       disk_umount "$mdir" ;;
    join)         disk_join   "$odir" ;;
    quit)         disk_chroot_umount "$odir" && say_ok "join: quit" ;;
    flash|export) disk_flash  "${2:-}" "$oimg" ;;
    *)            usage; exit 1 ;;
esac

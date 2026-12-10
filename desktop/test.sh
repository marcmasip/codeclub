#!/usr/bin/env bash
# codeclub desktop QEMU test runner

set -euo pipefail

_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
. "$_dir/conf.sh"
. "$clib/show.sh"
. "$clib/disk.sh"
. "$clib/qemu.sh"

usage() {
    echo "Uso: $0 <rootfs [user|bridge]|image [user|bridge]|disk [dev] [user|bridge]|usb [dev]|bridge>"
    echo "  rootfs  Sincroniza delta \$rootfs -> \$oimg (<1s) y arranca QEMU"
    echo "  image   Arranca directamente \$oimg en QEMU"
    echo "  Vars: CLUB_KIMG=$kimg  CLUB_ROOTFS=$rootfs  CLUB_OIMG=$oimg  CLUB_QEMU_MEM=$qmem"
}

_boot_desktop() {
    local net="${1:-user}"
    local cmdline="${CLUB_QEMU_APPEND:-root=/dev/vda rw quiet loglevel=3 vt.global_cursor_default=0}"
    saydir "$oimg"
    qemu_boot_vm "$net" "virtio-net-pci" "$cmdline" "desktop" \
        -drive "file=$oimg,format=raw,if=virtio"
}

case "${1:-}" in
    rootfs)
        disk_sync "$rootfs" "$oimg" "$mdir"
        _boot_desktop "${2:-user}"
        ;;

    image)
        _boot_desktop "${2:-user}"
        ;;

    disk)
        dev="${2:-/dev/sda1}"
        net="${3:-user}"
        [[ -b "$dev" ]] || say_e "No existe el dispositivo" "$dev"
        QEMU_SUDO="sudo"
        qemu_boot_vm "$net" "virtio-net-pci" \
            "${CLUB_QEMU_APPEND:-root=/dev/vda rootwait rw debug=true ipv6.disable=1 net.ifnames=0}" \
            "vga" \
            -blockdev "driver=raw,node-name=sys,file.driver=host_device,file.filename=$dev" \
            -device virtio-blk-pci,drive=sys,bootindex=1
        ;;

    usb)
        qemu_usb "${2:-/dev/sdc}"
        ;;

    setup_bridge|bridge)
        qemu_bridge_up
        ;;

    *)
        usage
        exit 1
        ;;
esac

#!/usr/bin/env bash
# codeclub server QEMU test runner

set -euo pipefail

_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
. "$_dir/conf.sh"
. "$clib/show.sh"
. "$clib/disk.sh"
. "$clib/qemu.sh"

usage() {
    echo "Uso: $0 <rootfs [user|bridge]|image [user|bridge]|ab [user|bridge]|disk [dev] [user|bridge]|usb [dev]|bridge>"
    echo "  rootfs  Sincroniza delta \$rootfs -> \$oimg (<1s) y arranca QEMU"
    echo "  image   Arranca directamente \$oimg en QEMU (alias: vm)"
    echo "  ab      Arranca con slot A (\$oimg) + slot B (CLUB_OIMG_B)"
    echo "  Vars:   CLUB_KIMG=$kimg  CLUB_ROOTFS=$rootfs  CLUB_OIMG=$oimg  CLUB_DIMG=$dimg"
    echo "          CLUB_QEMU_SSH_PORT=${CLUB_QEMU_SSH_PORT:-2020}  CLUB_QEMU_NOGFX=0  CLUB_ZFS_DEV="
}

_boot_server() {
    local mode="$1"
    local net="${2:-user}"
    local oimg_b="${CLUB_OIMG_B:-$edir/sys_b.img}"
    local ssh_port="${CLUB_QEMU_SSH_PORT:-2020}"
    local cmdline="${CLUB_QEMU_APPEND:-root=/dev/vda rw ipv6.disable=1}"

    [[ -f "$oimg" ]] || say_e "No existe imagen de sistema" "$oimg (usa: ./server/disk.sh pack o ./server/test.sh rootfs)"
    saydir "$oimg"

    # En modo user, abrir port-forward SSH por defecto para probar sin bridge/sudo
    if [[ "$net" != "bridge" && -z "${CLUB_QEMU_HOSTFWD:-}" ]]; then
        CLUB_QEMU_HOSTFWD="hostfwd=tcp::${ssh_port}-:2020"
    fi

    local -a drives=(
        -blockdev "driver=file,filename=$oimg,node-name=sys"
        -device virtio-blk-pci,drive=sys,bootindex=1
    )

    if [[ "$mode" == "ab" || -n "${CLUB_OIMG_B:-}" ]]; then
        [[ -f "$oimg_b" ]] || say_e "No existe imagen de slot B" "$oimg_b (créala o define CLUB_OIMG_B)"
        saydir "$oimg_b"
        drives+=(
            -blockdev "driver=file,filename=$oimg_b,node-name=sys_b"
            -device virtio-blk-pci,drive=sys_b,bootindex=2
        )
    fi

    if [[ -f "$dimg" ]]; then
        drives+=(
            -blockdev "driver=file,filename=$dimg,node-name=zfsimg"
            -device virtio-blk-pci,drive=zfsimg,bootindex=3
        )
    fi

    if [[ -n "${CLUB_ZFS_DEV:-}" && -b "$CLUB_ZFS_DEV" ]]; then
        drives+=(
            -blockdev "driver=host_device,filename=$CLUB_ZFS_DEV,node-name=zfsdat,cache.direct=on,cache.no-flush=off"
            -device virtio-blk-pci,drive=zfsdat,bootindex=4
        )
        QEMU_SUDO="sudo"
    fi

    qemu_boot_vm "$net" "e1000" "$cmdline" "vga" "${drives[@]}"
}

case "${1:-}" in
    rootfs)
        disk_sync "$rootfs" "$oimg" "$mdir"
        _boot_server "image" "${2:-user}"
        ;;

    image|vm|images|ab)
        _boot_server "$1" "${2:-user}"
        ;;

    disk|diskdev)
        dev="${2:-/dev/sdb}"
        net="${3:-bridge}"
        [[ -b "$dev" ]] || say_e "No existe el dispositivo" "$dev"
        [[ -f "$oimg" ]] || say_e "No existe imagen de sistema" "$oimg"
        saydir "$oimg"
        sudo umount "${dev}"* 2>/dev/null || true
        QEMU_SUDO="sudo"
        qemu_boot_vm "$net" "e1000" \
            "${CLUB_QEMU_APPEND:-root=/dev/vda rw debug=true ipv6.disable=1}" \
            "vga" \
            -blockdev "driver=file,filename=$oimg,node-name=sys" \
            -device virtio-blk-pci,drive=sys,bootindex=1 \
            -blockdev "driver=host_device,filename=$dev,node-name=diskdev,cache.direct=on,cache.no-flush=off" \
            -device virtio-blk-pci,drive=diskdev
        ;;

    usb)
        qemu_usb "${2:-/dev/sdc}"
        ;;

    bridge)
        qemu_bridge_up
        ;;

    *)
        usage
        exit 1
        ;;
esac

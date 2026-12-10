# codeclub shared QEMU helpers
# Injectable via CLUB_QEMU_*; consumes kimg, oimg, busr from conf.sh

qmem="${CLUB_QEMU_MEM:-2048}"
qovmf="${CLUB_QEMU_OVMF:-/home/marc/Descargas/OVMF.fd}"
qiface="${CLUB_QEMU_IFACE:-eth0}"
qbridge="${CLUB_QEMU_BRIDGE:-br0}"
qtap="${CLUB_QEMU_TAP:-tap0}"
qmac="${CLUB_QEMU_MAC:-52:54:00:12:34:56}"

QEMU_NET_ARGS=()
QEMU_SUDO=""

qemu_net_setup() {
    local mode="${1:-user}"
    local model="${2:-virtio-net-pci}"
    local hostfwd="${3:-${CLUB_QEMU_HOSTFWD:-}}"

    if [[ "$mode" == "bridge" ]]; then
        QEMU_NET_ARGS=(
            -netdev "tap,id=net0,ifname=$qtap,script=no,downscript=no"
            -device "${model},netdev=net0,mac=$qmac"
        )
        QEMU_SUDO="sudo"
    else
        local nic="user,model=${model}"
        [[ -n "$hostfwd" ]] && nic="${nic},${hostfwd}"
        QEMU_NET_ARGS=(-nic "$nic")
        QEMU_SUDO=""
    fi
}

# Unified kernel-boot QEMU launcher shared by desktop/test.sh and server/test.sh
# Usage: qemu_boot_vm <net_mode> <nic_model> <cmdline> <display:desktop|vga|nogfx> [extra_qemu_args...]
qemu_boot_vm() {
    local net_mode="${1:-user}"
    local nic_model="${2:-virtio-net-pci}"
    local cmdline="${3:-root=/dev/vda rw}"
    local disp="${4:-vga}"
    shift 4

    [[ -f "$kimg" ]] || say_e "No existe kernel" "$kimg"
    saydir "$kimg"

    local need_sudo="${QEMU_SUDO:-}"
    qemu_net_setup "$net_mode" "$nic_model"
    [[ -n "$need_sudo" ]] && QEMU_SUDO="$need_sudo"

    local -a args=(
        -m "$qmem"
        -kernel "$kimg"
    )

    # Auto-enable KVM when available (override with CLUB_QEMU_KVM=0)
    if [[ "${CLUB_QEMU_KVM:-auto}" != "0" && -r /dev/kvm && -w /dev/kvm ]]; then
        args+=(-enable-kvm -cpu host)
    fi

    [[ "${CLUB_QEMU_NOGFX:-0}" == "1" ]] && disp="nogfx"
    case "$disp" in
        desktop)
            args+=(-device bochs-display,xres=1280,yres=800 -display gtk,gl=on -serial stdio)
            ;;
        nogfx)
            [[ "$cmdline" == *"console="* ]] || cmdline="$cmdline console=ttyS0"
            args+=(-nographic)
            ;;
        vga|*)
            args+=(-vga virtio -serial stdio)
            ;;
    esac

    args+=(-append "$cmdline")
    args+=("$@")
    args+=("${QEMU_NET_ARGS[@]}")

    $QEMU_SUDO qemu-system-x86_64 "${args[@]}"
}

qemu_bridge_up() {
    say "Configurando bridge" "🌉" "$qbridge + $qtap ($qiface) user=$busr"
    sudo brctl addbr "$qbridge" &&
    sudo ip tuntap add dev "$qtap" mode tap user "$busr" &&
    sudo ip link set dev "$qtap" up &&
    sudo brctl addif "$qbridge" "$qtap" &&
    sudo killall dhcpcd 2>/dev/null || true
    sudo ip addr flush dev "$qiface" &&
    sudo brctl addif "$qbridge" "$qiface" &&
    sudo dhcpcd "$qbridge"
}

qemu_usb() {
    local dev="${1:-/dev/sdc}"
    [[ -b "$dev" ]] || say_e "No existe el dispositivo USB" "$dev"

    sudo umount "${dev}"* 2>/dev/null || true
    say "Arrancando USB en QEMU" "🔌" "$dev (OVMF: $qovmf)"
    sudo qemu-system-x86_64 \
        -m "${CLUB_QEMU_USB_MEM:-1G}" \
        -device virtio-vga,xres=1920,yres=1080 \
        -bios "$qovmf" \
        -nic user,model=e1000,hostfwd=tcp::2222-:2020 \
        -blockdev "driver=host_device,filename=$dev,node-name=usbdat,cache.direct=on,cache.no-flush=off" \
        -device virtio-blk-pci,drive=usbdat,bootindex=1
}

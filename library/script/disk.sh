# codeclub shared disk image, rootfs packing & chroot helpers
# Expects from conf.sh: cdir, ldir, odir, oimg, osize, busr
# Optional: edir (edition dir), mdir (loop mount dir), cshell (chroot shell cmd)

disk_create() {
    local img="${1:-$oimg}"
    local size="${2:-${osize:-1024}}"

    if [[ -f "$img" ]]; then
        show_confirm "Ya existe $img. Sobrescribir?" || return 1
        sudo rm -f "$img"
    fi

    say "Creando imagen" "💿" "$img (${size}M)"
    truncate -s "${size}M" "$img" &&
    sudo mkfs.ext4 -F "$img"
}

# Crea una imagen ext4 poblada directamente desde un directorio rootfs (sin mount loop)
disk_pack() {
    local src="${1:-$odir}"
    local img="${2:-$oimg}"
    local size="${3:-${osize:-5120}}"

    [[ -d "$src" ]] || say_e "No existe el directorio rootfs" "$src"

    # Desmontar cualquier bind-mount de chroot residual antes de medir/empaquetar
    disk_chroot_umount "$src"
    local src_real submounts=""
    src_real="$(cd -- "$src" && pwd -P)"
    if command -v findmnt >/dev/null 2>&1; then
        submounts="$(findmnt -rn -R -o TARGET "$src_real" 2>/dev/null | grep -vxF "$src_real" || true)"
    fi
    if [[ -n "$submounts" ]]; then
        say_e "Quedan puntos de montaje activos dentro de $src (desmonta antes de empaquetar)" "$submounts"
    fi

    # Asegurar que el tamaño cubre el rootfs + margen (mínimo +512MB)
    local used_mb min_mb
    used_mb="$(sudo du -sm "$src" 2>/dev/null | awk '{print $1}')"
    min_mb=$(( ${used_mb:-0} + 512 ))
    if (( size < min_mb )); then
        say_warn "Ajustando tamaño de imagen" "${size}M -> ${min_mb}M (rootfs=${used_mb}M)"
        size="$min_mb"
    fi

    local tmp_img="${img}.tmp"
    rm -f "$tmp_img"
    say "Empaquetando rootfs -> ext4" "📦" "$src -> $img (${size}M)"
    truncate -s "${size}M" "$tmp_img" &&
    sudo mkfs.ext4 -F -d "$src" "$tmp_img" &&
    mv -f "$tmp_img" "$img" &&
    say_ok "Imagen generada" "$img (${size}M)"
}

# Detecta soporte real de ACLs (-A) y xattrs (-X) en el rsync del host
disk_rsync_flags() {
    local flags="-aH"
    local caps
    caps="$(rsync --version 2>/dev/null || true)"
    case "$caps" in
        *"no ACLs"*) ;;
        *"ACLs"*)    flags="${flags}A" ;;
    esac
    case "$caps" in
        *"no xattrs"*) ;;
        *"xattrs"*)    flags="${flags}X" ;;
    esac
    printf '%s' "$flags"
}

# Sincroniza incrementalmente un rootfs sobre una imagen ext4 existente (rápido para iterar en QEMU)
disk_sync() {
    local src="${1:-$odir}"
    local img="${2:-$oimg}"
    local mnt="${3:-${mdir:-/tmp/club/mnt-sync}}"

    [[ -d "$src" ]] || say_e "No existe el directorio rootfs" "$src"

    if [[ ! -f "$img" ]]; then
        disk_pack "$src" "$img"
        return $?
    fi

    local rflags
    rflags="$(disk_rsync_flags)"

    mkdir -p "$mnt"
    say "Sincronizando delta rootfs -> imagen" "🔄" "$src -> $img (rsync $rflags)"
    sudo mount -t ext4 -o loop "$img" "$mnt" || return 1

    local rc=0
    sudo rsync "$rflags" --delete \
        --exclude=/lost+found \
        --exclude='/proc/*' \
        --exclude='/sys/*' \
        --exclude='/dev/*' \
        --exclude='/run/*' \
        --exclude='/tmp/*' \
        --exclude='/root/club/*' \
        "$src/" "$mnt/" || rc=$?

    sync
    sudo umount "$mnt" || true
    (( rc == 0 )) && say_ok "Imagen sincronizada" "$img"
    return $rc
}

disk_umount() {
    local dir="${1:-$odir}"
    say "Desmontando" "⏏️" "$dir"
    mountpoint -q "$dir/tmp" && sudo umount "$dir/tmp"
    mountpoint -q "$dir"     && sudo umount "$dir"
    return 0
}

disk_mount() {
    local img="${1:-$oimg}"
    local dir="${2:-${mdir:-$odir}}"

    [[ -f "$img" ]] || say_e "No existe la imagen" "$img"

    disk_umount "$dir"
    mkdir -p "$dir"

    say "Montando" "📂" "$img -> $dir"
    saydir "$img"
    sudo mount -v -t ext4 -o loop "$img" "$dir" || return 1
    [[ -n "${busr:-}" ]] && sudo chown "$busr" "$dir"

    sudo mkdir -p "$dir/tmp"
    sudo mount -vt tmpfs tmpfs "$dir/tmp" || return 1
    [[ -n "${busr:-}" ]] && sudo chown "$busr" "$dir/tmp"
}

disk_flash() {
    local dev="${1:-}"
    local img="${2:-$oimg}"

    [[ -n "$dev" ]] || say_e "Falta dispositivo destino" "Uso: flash /dev/sdX"
    [[ -b "$dev" ]] || say_e "No es un dispositivo de bloque" "$dev"
    [[ -f "$img" ]] || say_e "No existe la imagen" "$img"

    show_confirm "Escribir $img en $dev (destruye datos)?" || return 1

    sudo umount "${dev}"* 2>/dev/null || true
    say "Volcando imagen" "⚡" "$img -> $dev"
    sudo dd if="$img" of="$dev" bs=4M status=progress conv=fsync
}

_is_mounted() {
    sudo mountpoint -q "$1" 2>/dev/null
}

_umount_all() {
    local p="$1" tries=0
    while _is_mounted "$p" && (( tries < 10 )); do
        sudo umount "$p" 2>/dev/null || break
        tries=$(( tries + 1 ))
    done
}

disk_chroot_umount() {
    local dir="${1:-$odir}"

    _umount_all "$dir/dev/shm"
    _umount_all "$dir/dev/pts"
    _umount_all "$dir/sys"
    _umount_all "$dir/proc"
    _umount_all "$dir/run"
    _umount_all "$dir/tmp"
    _umount_all "$dir/dev"
    _umount_all "$dir/root/club"

    # Desmontar también el self-bind mount creado por disk_join (sin tocar loop mounts /dev/loop*)
    if command -v findmnt >/dev/null 2>&1; then
        local src_mnt
        src_mnt="$(findmnt -rn -o SOURCE --mountpoint "$dir" 2>/dev/null || true)"
        if [[ "$src_mnt" == *"["* ]]; then
            sudo umount "$dir" 2>/dev/null || true
        fi
    fi
    return 0
}

disk_join() {
    local dir="${1:-$odir}"
    local ed_name=""
    [[ -n "${edir:-}" ]] && ed_name="$(basename "$edir")"

    [[ -d "$dir" ]] || say_e "No existe el directorio destino" "$dir"

    sudo mkdir -p "$dir"/{proc,tmp,sys,run,dev,dev/shm,var/club/log,root/club}

    say "Preparando chroot" "🔌" "$dir"

    local self_bound=0
    if ! _is_mounted "$dir"; then
        sudo mount --bind "$dir" "$dir"
        sudo mount --make-private "$dir"
        self_bound=1
    fi

    _is_mounted "$dir/dev"       || sudo mount --bind /dev "$dir/dev"
    _is_mounted "$dir/dev/pts"   || sudo mount -vt devpts devpts -o gid=5,mode=0620 "$dir/dev/pts"
    _is_mounted "$dir/dev/shm"   || sudo mount -vt tmpfs tmpfs "$dir/dev/shm"
    _is_mounted "$dir/proc"      || sudo mount -vt proc proc "$dir/proc"
    _is_mounted "$dir/sys"       || sudo mount -vt sysfs sysfs "$dir/sys"
    _is_mounted "$dir/run"       || sudo mount -vt tmpfs tmpfs "$dir/run"
    _is_mounted "$dir/tmp"       || sudo mount -vt tmpfs tmpfs "$dir/tmp"
    # Montar todo el repo $cdir en /root/club para que conf.sh, library/ y desktop/ funcionen dentro
    _is_mounted "$dir/root/club" || sudo mount --bind "$cdir" "$dir/root/club"

    sudo mkdir -p "$dir/tmp/club/build" "$dir/tmp/club/src"

    local chroot_path="/usr/sbin:/usr/bin:/sbin:/bin"
    [[ -d "$dir/tools/bin" ]] && chroot_path="$chroot_path:/tools/bin"

    say "Entrando en chroot" "🚪" "${cshell:-/bin/sh}"

    local res=0
    if [[ -n "${CLUB_CHROOT_ENV:-}" ]]; then
        # shellcheck disable=SC2086
        sudo chroot "$dir" /usr/bin/env -i $CLUB_CHROOT_ENV ${cshell:-/bin/sh} || res=$?
    else
        # shellcheck disable=SC2086
        sudo chroot "$dir" /usr/bin/env -i \
            HOME=/root \
            TERM="${TERM:-xterm-256color}" \
            PATH="$chroot_path" \
            PS1="(${ed_name:-club} chroot) \u:\w\$ " \
            ${cshell:-/bin/sh} || res=$?
    fi

    say "Limpiando chroot" "🧹" "$dir"
    disk_chroot_umount "$dir"
    (( self_bound )) && sudo umount "$dir" 2>/dev/null || true
    say_ok "join: fin"
    return $res
}

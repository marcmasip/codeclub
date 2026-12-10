# Ejemplo: copiar a /etc/club/local/data.sh (servidor con ZFS)
# Todas las funciones data_* ya vienen cargadas desde 20_data.sh

start() {
    data_mount_all
    data_zfs || return 1
    data_require /data /home || return 1
}

stop() {
    sync
    data_zfs_stop
}

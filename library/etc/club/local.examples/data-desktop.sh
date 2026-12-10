# Ejemplo: copiar a /etc/club/local/data.sh (desktop estándar)
# Todas las funciones data_* ya vienen cargadas desde 20_data.sh

start() {
    data_mount_all
    # Ejemplo si montas un disco de proyectos concreto:
    # data_require /mnt/d1
}

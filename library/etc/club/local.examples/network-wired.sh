# Ejemplo: copiar a /etc/club/local/network.sh (servidor o desktop por cable)
# Todas las funciones net_* ya vienen cargadas desde 10_network.sh

start() {
    net_lo
    net_dhcp eth0
    # O IP fija:
    # net_static eth0 192.168.1.50/24 192.168.1.1 1.1.1.1
    net_time
}

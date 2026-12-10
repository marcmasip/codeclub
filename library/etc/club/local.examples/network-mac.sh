# Ejemplo: copiar a /etc/club/local/network.sh (MacBook / portátil con WiFi)
# Todas las funciones net_* ya vienen cargadas desde 10_network.sh

start() {
    net_lo
    if net_wifi wlan0 /etc/wpa_supplicant.conf; then
        net_dhcp wlan0
    else
        # Fallback por cable si existe adaptador Ethernet
        net_dhcp eth0 || true
    fi
    net_time
}

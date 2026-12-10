#!/bin/sh
# 10_network.sh - Herramientas comunes de red y espera acotada de IP/ruta
# Override por máquina: /etc/club/local/network.sh (define su propio start()/stop() usando net_*)

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
. "$CLUB_ETC/lib.sh"
club_load_conf

# ── Herramientas comunes de red ──────────────────────────────────────────────

net_lo() {
    ip link set lo up 2>/dev/null || ifconfig lo 127.0.0.1 up 2>/dev/null || true
}

net_wait_iface() {
    _if="$1"
    _max="${2:-10}"
    _i=0
    while [ ! -d "/sys/class/net/$_if" ] && [ "$_i" -lt "$_max" ]; do
        sleep 1
        _i=$((_i + 1))
    done
    [ -d "/sys/class/net/$_if" ]
}

# Espera acotada hasta tener IP global (o ruta default) en la interfaz
net_wait_route() {
    _if="${1:-$CLUB_NET_IFACE}"
    _max="${2:-${CLUB_NET_WAIT:-15}}"
    _i=0
    _ip=""

    while [ "$_i" -lt "$_max" ]; do
        if command -v ip >/dev/null 2>&1; then
            _ip="$(ip -4 -o addr show dev "$_if" scope global 2>/dev/null | awk '{print $4; exit}')"
            if [ -n "$_ip" ]; then
                club_diag_set "NET_IFACE" "$_if"
                club_diag_set "NET_IP" "$_ip"
                club_diag_set "NET_STATE" "up"
                say_ok "Red lista" "$_if=$_ip (${_i}s)"
                return 0
            fi
        elif command -v ifconfig >/dev/null 2>&1; then
            _ip="$(ifconfig "$_if" 2>/dev/null | awk '/inet addr:/ {sub(/addr:/,"",$2); print $2; exit}')"
            if [ -n "$_ip" ]; then
                club_diag_set "NET_IFACE" "$_if"
                club_diag_set "NET_IP" "$_ip"
                club_diag_set "NET_STATE" "up"
                say_ok "Red lista" "$_if=$_ip (${_i}s)"
                return 0
            fi
        fi
        sleep 1
        _i=$((_i + 1))
    done

    club_diag_set "NET_IFACE" "$_if"
    club_diag_set "NET_IP" "none"
    club_diag_set "NET_STATE" "timeout"
    say_warn "Sin IP tras ${_max}s" "$_if (continuando offline)"
    return 1
}

net_dhcp() {
    _if="${1:-$CLUB_NET_IFACE}"
    net_wait_iface "$_if" 10 || {
        club_diag_set "NET_STATE" "no_iface"
        say_warn "Interfaz no encontrada" "$_if"
        return 1
    }
    ip link set "$_if" up 2>/dev/null || true

    if command -v dhcpcd >/dev/null 2>&1; then
        dhcpcd -b "$_if"
    elif command -v udhcpc >/dev/null 2>&1; then
        udhcpc -i "$_if" -b -q -p "$CLUB_RUN/udhcpc.$_if.pid"
    else
        club_diag_set "NET_STATE" "no_client"
        say_warn "Sin cliente DHCP (dhcpcd/udhcpc)" "$_if"
        return 1
    fi
}

net_static() {
    _if="$1"
    _cidr="$2"
    _gw="${3:-}"
    _dns="${4:-}"
    net_wait_iface "$_if" 10 || { say_warn "Interfaz no encontrada" "$_if"; return 1; }
    ip link set "$_if" up &&
    ip addr flush dev "$_if" &&
    ip addr add "$_cidr" dev "$_if" || return 1
    [ -n "$_gw" ]  && ip route replace default via "$_gw" dev "$_if"
    [ -n "$_dns" ] && printf "nameserver %s\n" "$_dns" > /etc/resolv.conf 2>/dev/null || true
    club_diag_set "NET_IFACE" "$_if"
    club_diag_set "NET_IP" "$_cidr"
    club_diag_set "NET_STATE" "static"
    return 0
}

net_wifi() {
    _if="${1:-wlan0}"
    _conf="${2:-/etc/wpa_supplicant.conf}"
    net_wait_iface "$_if" 10 || { say_warn "WiFi no encontrada" "$_if"; return 1; }
    [ -f "$_conf" ] || { say_warn "Falta configuración WiFi" "$_conf"; return 1; }
    ip link set "$_if" up 2>/dev/null || true
    wpa_supplicant -B -i "$_if" -c "$_conf"
}

# ── Comportamiento por defecto (cable simple) ────────────────────────────────

start() {
    net_lo
    net_dhcp "${CLUB_NET_IFACE:-eth0}" &&
    net_wait_route "${CLUB_NET_IFACE:-eth0}" "${CLUB_NET_WAIT:-15}"
}

stop() {
    killall wpa_supplicant dhcpcd udhcpc 2>/dev/null || true
    return 0
}

status() {
    ip -brief addr 2>/dev/null || ifconfig 2>/dev/null
}

[ -f "$CLUB_ETC/local/network.sh" ] && . "$CLUB_ETC/local/network.sh"
. "$CLUB_ETC/unit.sh"

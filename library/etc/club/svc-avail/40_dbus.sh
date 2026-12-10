#!/bin/sh
SVC_DESC="D-Bus System Bus"
SVC_RETRIES=5

pre() {
    mkdir -p /run/dbus
    command -v dbus-uuidgen >/dev/null 2>&1 && dbus-uuidgen --ensure
}

run() {
    exec /usr/bin/dbus-daemon --system --nofork --nopidfile
}

. "${CLUB_ETC:-/etc/club}/svc.sh"

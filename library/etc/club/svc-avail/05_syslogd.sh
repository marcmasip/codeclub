#!/bin/sh
SVC_DESC="System Logger (syslogd + klogd)"
SVC_RETRIES=5

pre() {
    mkdir -p /var/log
    if command -v klogd >/dev/null 2>&1; then
        klogd 2>/dev/null || true
    fi
}

run() {
    # BusyBox syslogd con rotación nativa integrada: 1024 KB x 5 ficheros
    exec syslogd -n -O /var/log/syslog -s 1024 -b 5
}

post_stop() {
    killall klogd 2>/dev/null || true
}

. "${CLUB_ETC:-/etc/club}/svc.sh"

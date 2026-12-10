#!/bin/sh
SVC_DESC="Console TTY1"
SVC_RETRIES=999
SVC_BACKOFF=1

run() {
    if command -v agetty >/dev/null 2>&1; then
        exec agetty --noclear 38400 tty1 linux
    fi
    exec /sbin/getty 38400 tty1
}

. "${CLUB_ETC:-/etc/club}/svc.sh"

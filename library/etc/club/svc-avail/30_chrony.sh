#!/bin/sh
SVC_DESC="Chrony NTP"
SVC_RETRIES=5

run() {
    exec /usr/sbin/chronyd -d
}

. "${CLUB_ETC:-/etc/club}/svc.sh"

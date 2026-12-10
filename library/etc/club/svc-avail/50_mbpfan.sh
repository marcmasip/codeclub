#!/bin/sh
SVC_DESC="MacBook Fan Control"
SVC_RETRIES=5

run() {
    exec /usr/sbin/mbpfan -f
}

. "${CLUB_ETC:-/etc/club}/svc.sh"

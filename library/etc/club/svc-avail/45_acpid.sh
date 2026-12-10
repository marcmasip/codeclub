#!/bin/sh
SVC_DESC="ACPI Daemon"
SVC_RETRIES=5

run() {
    exec /usr/sbin/acpid -f
}

. "${CLUB_ETC:-/etc/club}/svc.sh"

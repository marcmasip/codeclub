#!/bin/sh
SVC_DESC="Cron Scheduler (crond)"
SVC_RETRIES=5

pre() {
    mkdir -p /etc/crontabs
}

run() {
    exec crond -f -l 8 -c /etc/crontabs
}

. "${CLUB_ETC:-/etc/club}/svc.sh"

#!/bin/sh
SVC_DESC="Docker Engine"
SVC_RETRIES=5
SVC_WINDOW=120
SVC_READY_TIMEOUT=20

pre() {
    mkdir -p /var/lib/docker /run/docker
}

run() {
    exec /usr/sbin/dockerd
}

ready() {
    [ -S /var/run/docker.sock ]
}

. "${CLUB_ETC:-/etc/club}/svc.sh"

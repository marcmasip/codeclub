#!/bin/sh
SVC_DESC="Secure Shell (sshd)"
SVC_RETRIES=5

pre() {
    mkdir -p /run/sshd /var/empty /etc/ssh
    if [ ! -f /etc/ssh/ssh_host_ed25519_key ] && [ ! -f /etc/ssh/ssh_host_rsa_key ]; then
        command -v ssh-keygen >/dev/null 2>&1 && ssh-keygen -A
    fi
}

run() {
    if [ -f /etc/sshd.conf ]; then
        exec /usr/sbin/sshd -D -e -f /etc/sshd.conf
    else
        exec /usr/sbin/sshd -D -e
    fi
}

. "${CLUB_ETC:-/etc/club}/svc.sh"

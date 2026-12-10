#!/bin/sh
# 30_service.sh - Arranca/para los demonios supervisados de /etc/club/svc/

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
. "$CLUB_ETC/lib.sh"
club_load_conf

start() {
    for _s in "$CLUB_ETC"/svc/[0-9][0-9]_*.sh; do
        [ -x "$_s" ] || continue
        "$_s" start
    done
}

stop() {
    _rev=""
    for _s in "$CLUB_ETC"/svc/[0-9][0-9]_*.sh; do
        [ -x "$_s" ] || continue
        _rev="$_s $_rev"
    done
    for _s in $_rev; do
        "$_s" stop
    done
}

status() {
    for _s in "$CLUB_ETC"/svc/[0-9][0-9]_*.sh; do
        [ -x "$_s" ] || continue
        "$_s" status || true
    done
}

. "$CLUB_ETC/unit.sh"

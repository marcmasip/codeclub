# codeclub server configuration
# Injectable via CLUB_* env vars

_srv_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
. "$_srv_dir/../conf.sh"

guide="server"
edir="$_srv_dir"

otar="${CLUB_OTAR:-x86_64-club-linux-gnu}"
rootfs="${CLUB_ROOTFS:-$edir/rootfs}"
mdir="${CLUB_MDIR:-$edir/mount}"
odir="${CLUB_ODIR:-$rootfs}"
oimg="${CLUB_OIMG:-$edir/sys.img}"
dimg="${CLUB_DIMG:-$edir/data.img}"
osize="${CLUB_OSIZE:-1024}"
kimg="${CLUB_KIMG:-$kdir/linux-club-server}"

# Auto-detect non-native desktop/rootfs as binpick source when running on host
if [[ -z "${CLUB_SYSROOT:-}" && -d "$cdir/desktop/rootfs/usr/bin" ]]; then
    CLUB_SYSROOT="$cdir/desktop/rootfs"
fi

cshell="${CLUB_CHROOT_SHELL:-/bin/sh}"
if [[ -z "${CLUB_DOCKER_BIN:-}" ]]; then
    if [[ -x "/opt/server/docker/docker" ]]; then
        docker_bin="/opt/server/docker/docker"
    else
        docker_bin="/opt/docker/docker"
    fi
else
    docker_bin="$CLUB_DOCKER_BIN"
fi
docker_tag="${CLUB_DOCKER_TAG:-marcmama/codeclub}"

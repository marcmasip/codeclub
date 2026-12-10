#!/usr/bin/env bash
# codeclub server artifact exporter (docker / tarball)

set -euo pipefail

_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
. "$_dir/conf.sh"
. "$clib/show.sh"

usage() {
    echo "Uso: $0 <docker [tag]|tar [archivo.tar.gz]>"
    echo "  Vars: CLUB_ODIR=$odir  CLUB_DOCKER_TAG=$docker_tag"
}

_resolve_docker() {
    if [[ -x "$docker_bin" ]]; then
        printf '%s' "$docker_bin"
    elif command -v docker >/dev/null 2>&1; then
        command -v docker
    else
        say_e "No se encontró el binario de docker" "CLUB_DOCKER_BIN=$docker_bin"
    fi
}

_tar_rootfs() {
    [[ -d "$odir" ]] || say_e "No existe odir" "$odir"
    tar -C "$odir" \
        --exclude='./boot' \
        --exclude='./lib/modules' \
        --exclude='./proc/*' \
        --exclude='./sys/*' \
        --exclude='./dev/*' \
        --exclude='./run/*' \
        --exclude='./tmp/*' \
        --exclude='./lost+found' \
        -c .
}

case "${1:-}" in
    docker)
        tag="${2:-$docker_tag}"
        dbin="$(_resolve_docker)"
        say "Exportando a Docker" "🐳" "$odir -> $tag"
        _tar_rootfs | "$dbin" import \
            --change 'ENV PATH=/usr/sbin:/usr/bin:/sbin:/bin' \
            --change 'CMD ["/bin/sh"]' \
            - "$tag"
        say_ok "Imagen Docker importada" "$tag"
        ;;
    tar)
        out="${2:-$bdir/codeclub-server.tar.gz}"
        mkdir -p "$(dirname "$out")"
        say "Exportando rootfs" "📦" "$odir -> $out"
        _tar_rootfs | gzip > "$out"
        saydir "$out"
        ;;
    *)
        usage
        exit 1
        ;;
esac

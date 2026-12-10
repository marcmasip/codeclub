# Server: Branch for Server Edition dependencies (busybox, firewall, storage, docker & optional web stack, x86_64)
# Ejecutar tras `boot` (y `dev/git`):
#   CLUB_AUTO=1 ./install.sh server once safe

# ── Server Edition core (/opt/server) ────────────────────────────────────────

ins_busybox() {
    at_desc "Static multi-call Swiss army knife for Server Edition (/opt/server)"
    at_local busybox 1.36.1 &&
    o &&
    [[ -f .config ]] || make defconfig &&
    cf_mode="make" &&
    c17 mo &&
    install -vDm755 busybox /opt/server/bin/busybox
}

ins_docker() {
    at_desc "Official static Docker Engine bundle for Server Edition (/opt/server/docker)"
    local dver="${CLUB_DOCKER_VER:-28.1.1}"
    at "https://download.docker.com/linux/static/stable/x86_64/docker-${dver}.tgz" "$dver" tgz &&
    o &&
    [[ -d docker ]] && cd docker
    install -dv /opt/server/docker &&
    install -vm755 docker dockerd containerd containerd-shim-runc-v2 ctr runc docker-proxy docker-init /opt/server/docker/
}

# ── Libraries (netfilter) ────────────────────────────────────────────────────

ins_libmnl() {
    at https://netfilter.org/projects/libmnl/files/libmnl-1.0.5.tar.bz2 &&
    oa --disable-static
}

ins_libnftnl() {
    at https://netfilter.org/projects/libnftnl/files/libnftnl-1.3.1.tar.xz &&
    oa --disable-static
}

# ── Programs (firewall, bridging & storage) ──────────────────────────────────

ins_nftables() {
    at https://www.netfilter.org/projects/nftables/files/nftables-1.1.6.tar.xz &&
    oa --sysconfdir=/etc --disable-static
}

ins_iptables() {
    at https://www.netfilter.org/projects/iptables/files/iptables-1.8.12.tar.xz &&
    oa --enable-libipq
}

ins_bridge_utils() {
    at https://www.kernel.org/pub/linux/utils/net/bridge-utils/bridge-utils-1.7.1.tar.xz &&
    o && bd && autoconf && ca --prefix=/usr
}

ins_fuse() {
    at_desc "Mounting weird stuff as a legitimate filesystem"
    at https://github.com/libfuse/libfuse/releases/download/fuse-3.18.2/fuse-3.18.2.tar.gz &&
    oa
}

ins_zfs() {
    at_desc "The filesystem that eats RAM for breakfast"
    at https://github.com/openzfs/zfs/releases/download/zfs-2.4.1/zfs-2.4.1.tar.gz &&
    local ksrc_zfs="${CLUB_ZFS_LINUX:-${ksrc:-$ldir/develop/linux}}"
    local kobj="${CLUB_ZFS_LINUX_OBJ:-$bdir/linux-club-server}"
    local -a zfs_cfg=(
        --prefix=/usr
        --sysconfdir=/etc
        --with-gnu-ld
        --disable-pyzfs
        --disable-systemd
        --disable-code-coverage
        --disable-sysvinit
        --disable-pam
    )
    if [[ "${CLUB_ZFS_MODE:-}" != "user" && -f "$kobj/.config" && -d "$ksrc_zfs" ]]; then
        zfs_cfg+=(
            --enable-linux-builtin
            --with-linux="$ksrc_zfs"
            --with-linux-obj="$kobj"
            --disable-linux-config-check
        )
    else
        zfs_cfg+=(--with-config=user)
    fi
    o && bd &&
    cf "${zfs_cfg[@]}" &&
    mo && mi
}

# ── Optional web & cache stack (/opt) ────────────────────────────────────────

ins_nginx() {
    at https://nginx.org/download/nginx-1.30.7.tar.gz &&
    oa --prefix=/opt/nginx \
        --sbin-path=/opt/nginx/sbin/nginx \
        --conf-path=/opt/nginx/etc/nginx.conf \
        --pid-path=/var/run/nginx.pid \
        --lock-path=/var/run/nginx.lock \
        --error-log-path=/dev/stderr \
        --http-log-path=/dev/stdout \
        --http-client-body-temp-path=/tmp/nginx_client_body \
        --http-proxy-temp-path=/tmp/nginx_proxy \
        --http-fastcgi-temp-path=/tmp/nginx_fastcgi \
        --user=www-data \
        --group=www-data \
        --with-threads \
        --with-file-aio \
        --with-pcre \
        --with-pcre-jit \
        --with-http_ssl_module \
        --with-http_v2_module \
        --with-http_realip_module \
        --with-http_gzip_static_module \
        --with-http_stub_status_module \
        --without-http_scgi_module \
        --without-http_uwsgi_module \
        --without-http_grpc_module \
        --without-http_memcached_module \
        --without-http_empty_gif_module \
        --without-http_browser_module \
        --without-mail_pop3_module \
        --without-mail_imap_module \
        --without-mail_smtp_module
}

ins_php() {
    at https://www.php.net/distributions/php-8.5.13.tar.gz &&
    oa --prefix=/opt/php \
        --with-config-file-path=/opt/php/etc \
        --with-config-file-scan-dir=/opt/php/etc/conf.d \
        --enable-fpm \
        --with-fpm-user=www-data \
        --with-fpm-group=www-data \
        --enable-cli \
        --disable-cgi \
        --enable-mbstring \
        --enable-sockets \
        --enable-intl \
        --enable-gd \
        --with-webp \
        --with-jpeg \
        --with-freetype \
        --with-curl \
        --with-openssl \
        --with-zlib \
        --with-zip \
        --with-mysqli=mysqlnd \
        --with-pdo-mysql=mysqlnd \
        --enable-opcache
}

ins_memcached() {
    at https://www.memcached.org/files/memcached-1.6.45.tar.gz &&
    oa
}

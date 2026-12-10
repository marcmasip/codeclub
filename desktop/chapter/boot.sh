# Boot: Milestone 1 — Bootable system with PR-200 init, network, SSH & club tools (x86_64)
# Ejecutar tras `core`:
#   CLUB_AUTO=1 ./install.sh boot once safe
# Luego desde el host:
#   ./desktop/test.sh rootfs && ./desktop/prepare.sh snapshot

# ── Init & system daemons ────────────────────────────────────────────────────

ins_club_init() {
    at_desc "Unified PR-200 POSIX init, service supervisor & /sbin/club CLI"
    at_name="club_init"
    at_ver="$(date -r "$ldir/etc/club/init" '+%Y%m%d' 2>/dev/null || echo 'local')"
    [[ "$at_action" == "desc" ]] && return 1
    if [[ "$at_action" == "fetch" ]]; then
        [[ -d "$ldir/etc/club" ]] || say_e "Falta árbol init PR-200" "$ldir/etc/club"
        say "Init PR-200 local OK" "✅" "$ldir/etc/club"
        return 0
    fi

    mkdir -p /etc/club /usr/sbin /var/club/error /var/log/club
    cp -a "$ldir/etc/club/." /etc/club/
    mkdir -p /etc/club/svc /etc/club/local
    ln -sfv /etc/club/init /usr/sbin/init
    ln -sfv /etc/club/club /usr/sbin/club

    # Servicios base de Desktop (personalizar symlinks en /etc/club/svc/)
    local s
    for s in 10_sshd.sh 30_chrony.sh 40_dbus.sh 45_acpid.sh 90_tty1.sh; do
        [[ -e "/etc/club/svc/$s" || -L "/etc/club/svc/$s" ]] ||
            ln -sv "../svc-avail/$s" "/etc/club/svc/$s"
    done

    [[ -f /etc/hostname ]] || printf 'codeclub\n' > /etc/hostname
    [[ -f /etc/fstab ]] || cat > /etc/fstab << 'EOF'
# /etc/fstab — codeclub base (personalizar por máquina)
proc     /proc     proc     nosuid,noexec,nodev  0 0
sysfs    /sys      sysfs    nosuid,noexec,nodev  0 0
devpts   /dev/pts  devpts   gid=5,mode=620       0 0
tmpfs    /run      tmpfs    defaults             0 0
EOF
    say_ok "Init PR-200 instalado" "/etc/club -> /usr/sbin/{init,club}"
}

ins_dbus() {
    at https://dbus.freedesktop.org/releases/dbus/dbus-1.16.2.tar.xz &&
    oa -Dsystemd=disabled
}

ins_acpid() {
    at https://downloads.sourceforge.net/acpid2/acpid-2.0.34.tar.xz &&
    oa
}

ins_pciutils() {
    at_desc "Figuring out what graphics card you actually bought"
    at https://git.kernel.org/pub/scm/utils/pciutils/pciutils.git/snapshot/pciutils-3.15.0.tar.gz &&
    o && bd &&
    sed -r '/INSTALL/{/PCI_IDS|update-pciids /d; s/update-pciids.8//}' -i Makefile &&
    make -j"$jobs" PREFIX=/usr SHAREDIR=/usr/share/hwdata SHARED=yes &&
    make PREFIX=/usr SHAREDIR=/usr/share/hwdata SHARED=yes install install-lib &&
    chmod -v 755 /usr/lib/libpci.so
}

ins_dosfstools() {
    at https://github.com/dosfstools/dosfstools/releases/download/v4.2/dosfstools-4.2.tar.gz &&
    oa --enable-compat-symlinks
}

# ── Networking (IP, DHCP, NTP, SSH & tools) ──────────────────────────────────

ins_iproute2() {
    at https://mirrors.edge.kernel.org/pub/linux/utils/net/iproute2/iproute2-7.0.0.tar.xz &&
    oa
}

ins_inetutils() {
    at_gnu inetutils 2.6 &&
    LIBS="-lncursesw" c17 oa --prefix=/usr \
        --disable-logger --disable-whois --disable-rcp \
        --disable-rexec --disable-rlogin --disable-rsh --disable-servers
}

ins_dhcpcd() {
    at https://github.com/NetworkConfiguration/dhcpcd/releases/download/v10.0.8/dhcpcd-10.0.8.tar.xz &&
    oa --sysconfdir=/etc \
        --libexecdir=/usr/lib/dhcpcd \
        --dbdir=/var/lib/dhcpcd \
        --runstatedir=/run \
        --disable-privsep
}

ins_chrony() {
    at https://chrony-project.org/releases/chrony-4.8.tar.gz &&
    oa --sysconfdir=/etc --localstatedir=/var
}

ins_openssh() {
    at https://ftp.openbsd.org/pub/OpenBSD/OpenSSH/portable/openssh-10.6p2.tar.gz &&
    oa --sysconfdir=/etc/ssh \
        --with-privsep-path=/var/lib/sshd \
        --with-default-path=/usr/bin \
        --with-superuser-path=/usr/sbin:/usr/bin \
        --with-pid-dir=/run
}

ins_wget() {
    at_gnu wget 1.25.0 tar.gz &&
    o &&
    # Compatibilidad con OpenSSL 4.x (SSL3_client_method / OPENSSL_NO_SSL3_METHOD)
    sed -i '/#.*OPENSSL_NO_SSL3_METHOD/c #if !defined OPENSSL_NO_SSL3_METHOD && OPENSSL_VERSION_NUMBER < 0x40000000L' src/openssl.c &&
    c17 ca --with-gnu-ld --sysconfdir=/etc --with-ssl=openssl
}

# ── Local codeclub tooling (library/develop/) ────────────────────────────────

ins_club_diag() {
    at_desc "Unified kernel/hardware diagnosis & lightweight telemetry for codeclub"
    at_local club-diag 0.1.0 &&
    o && make clean && cf_mode="make" && mo PREFIX=/usr && mi PREFIX=/usr
}

ins_club_watch() {
    at_desc "High-speed build output parser, live status UI & AI error context for codeclub"
    at_local club-watch 0.1.0 &&
    o && make clean && cf_mode="make" && mo PREFIX=/usr && mi PREFIX=/usr
}

ins_club_term() {
    at_desc "Retro pixel-art framebuffer console with color emojis & club-diag HUD"
    at_local club-term 0.2.0 &&
    o && make clean && cf_mode="make" && mo PREFIX=/usr NO_SDL=1 && mi PREFIX=/usr NO_SDL=1
}

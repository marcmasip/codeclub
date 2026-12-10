# Stage 2: Chroot initial rootfs skeleton & temporary tools (x86_64)
# Ejecutar dentro de `./desktop/prepare.sh join` con:
#   ./install.sh stage2 once

CHAPTER_DEFAULT_MODE="direct"
CHAPTER_STAMP_DIR="/var/club/stage2"
CHAPTER_ORDER=(
    files
    gettext
    perl
    python
    texinfo
    bison
    util_linux
    finish
)

ins_files() {
    [[ "$at_action" == "desc" ]] && return 1
    [[ "$at_action" == "fetch" ]] && return 0
    local base_etc="$ldir/etc/base"
    [[ -d "$base_etc" ]] || say_e "Faltan plantillas base de /etc" "$base_etc"

    mkdir -pv /{boot,home,mnt,opt,srv}
    mkdir -pv /etc/{opt,ld.so.conf.d,profile.d,ssl/certs}
    mkdir -pv /usr/lib/{firmware,locale}
    mkdir -pv /usr/{,local/}{include,src}
    mkdir -pv /usr/local/{bin,lib,sbin}
    mkdir -pv /usr/{,local/}share/{color,dict,doc,info,locale,man,misc,terminfo,zoneinfo}
    mkdir -pv /usr/{,local/}share/man/man{1..8}
    mkdir -pv /var/{cache,local,log,mail,opt,spool}
    mkdir -pv /var/lib/{color,misc,locate,hwclock}
    mkdir -pv /var/club/{pkg,stage2,error} /var/log/club

    ln -sfnv /run /var/run
    ln -sfnv /run/lock /var/lock

    install -dv -m 0750 /root
    install -dv -m 1777 /tmp /var/tmp
    install -dv -m 0755 /var/lib/sshd

    ln -sfnv /proc/self/mounts /etc/mtab

    # Capa 0: ficheros base versionados desde library/etc/base/
    local f
    for f in passwd group nsswitch.conf hosts ld.so.conf shells inputrc profile os-release; do
        install -vm644 "$base_etc/$f" "/etc/$f"
    done
    for f in shadow gshadow; do
        install -vm600 "$base_etc/$f" "/etc/$f"
    done
    if [[ ! -e /etc/resolv.conf && ! -L /etc/resolv.conf ]]; then
        install -vm644 "$base_etc/resolv.conf" /etc/resolv.conf
    fi

    touch /var/log/{btmp,lastlog,faillog,wtmp}
    chgrp -v utmp /var/log/lastlog
    chmod -v 664 /var/log/lastlog
    chmod -v 600 /var/log/btmp
}

ins_gettext() {
    ato gnu gettext 1.0 &&
    c17 cf --disable-shared &&
    mo &&
    cp -v gettext-tools/src/{msgfmt,msgmerge,xgettext} /usr/bin
}

ins_perl() {
    at https://www.cpan.org/src/5.0/perl-5.42.0.tar.gz &&
    local pp="/usr/lib/perl5/${at_ver%.*}"
    o &&
    sh Configure -des \
        -D prefix=/usr \
        -D vendorprefix=/usr \
        -D useshrplib \
        -D privlib="$pp/core_perl" \
        -D archlib="$pp/core_perl" \
        -D sitelib="$pp/site_perl" \
        -D sitearch="$pp/site_perl" \
        -D vendorlib="$pp/vendor_perl" \
        -D vendorarch="$pp/vendor_perl" &&
    sed -i \
        -e "s/d_perl_lc_all_category_positions_init=.*/d_perl_lc_all_category_positions_init='define'/g" \
        -e "s/d_perl_lc_all_separator=.*/d_perl_lc_all_separator='define'/g" \
        -e "s/d_perl_lc_all_uses_name_value_pairs=.*/d_perl_lc_all_uses_name_value_pairs='define'/g" \
        config.sh &&
    mo && mi
}

ins_python() {
    at https://www.python.org/ftp/python/3.13.7/Python-3.13.7.tar.xz &&
    oa --enable-shared --without-ensurepip
}

ins_texinfo() {
    at_gnu texinfo 7.2 &&
    c17 oa
}

ins_bison() {
    at_gnu bison 3.8.2 &&
    c17 oa
}

ins_util_linux() {
    at https://www.kernel.org/pub/linux/utils/util-linux/v2.42/util-linux-2.42.1.tar.gz &&
    mkdir -pv /var/lib/hwclock &&
    oa \
        --libdir=/usr/lib \
        --runstatedir=/run \
        --disable-chfn-chsh \
        --disable-login \
        --disable-nologin \
        --disable-su \
        --disable-setpriv \
        --disable-runuser \
        --disable-pylibmount \
        --disable-static \
        --disable-liblastlog2 \
        --without-python \
        --without-systemd \
        --without-systemdsystemunitdir \
        ADJTIME_PATH=/var/lib/hwclock/adjtime
}

ins_finish() {
    [[ "$at_action" == "desc" ]] && return 1
    [[ "$at_action" == "fetch" ]] && return 0
    rm -rf /usr/share/{info,man,doc}/*
    find /usr/{lib,libexec} -name '*.la' -delete 2>/dev/null || true
    rm -rf /tools
}

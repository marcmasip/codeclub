# Core: Self-hosted LFS base system (x86_64 pure, no PAM)
# Orden oficial de dependencias para bootstrap nativo:
#   ./install.sh core list | once [safe|once]

CHAPTER_ORDER=(
    iana_etc
    glibc
    locale
    zlib
    bzip2
    xz
    lz4
    zstd
    file
    readline
    m4
    bc
    flex
    pkgconf
    binutils
    gmp
    mpfr
    mpc
    attr
    acl
    libcap
    libxcrypt
    shadow
    gcc
    ncurses
    sed
    psmisc
    gettext
    bison
    grep
    bash
    libtool
    gdbm
    gperf
    expat
    less
    perl
    openssl
    ca_certificates
    libpsl
    curl
    class_inspector
    file_sharedir_install
    file_sharedir
    xml_parser
    intltool
    autoconf
    automake
    libelf
    libffi
    python
    flit_core
    packaging
    wheel
    setuptools
    markupsafe
    jinja2
    ninja
    meson
    kmod
    coreutils
    diffutils
    gawk
    findutils
    groff
    gzip
    kbd
    libpipeline
    make
    patch
    tar
    texinfo
    vim
    eudev
    procps_ng
    util_linux
    e2fsprogs
    sudo
    which
    cpio
    unzip
    rsync
)

# ── Base C library, IANA tables, locales & compression ───────────────────────

ins_iana_etc() {
    at_desc "Teaching the system that port 80 is HTTP and not magic"
    at https://github.com/Mic92/iana-etc/releases/download/20261124/iana-etc-20261124.tar.gz &&
    o &&
    install -vDm644 services protocols -t /etc
}

ins_glibc() {
    at_gnu glibc 2.44 &&
    o &&
    # Compatibilidad con headers Linux 7.x (OPEN_TREE_CLONE definido como (1 << 0) en linux/mount.h)
    { grep -q 'ifndef OPEN_TREE_CLONE' sysdeps/unix/sysv/linux/sys/mount.h ||
        sed -i '/^#define OPEN_TREE_CLONE/s/.*/#ifndef OPEN_TREE_CLONE\n&\n#endif/' sysdeps/unix/sysv/linux/sys/mount.h; } &&
    wbd && bd &&
    echo "rootsbindir=/usr/sbin" > configparms &&
    cf_reconf=0 cf \
        --prefix=/usr \
        --disable-werror \
        --disable-nscd \
        libc_cv_slibdir=/usr/lib \
        --enable-stack-protector=strong \
        --enable-kernel=5.4 &&
    mo &&
    sed '/test-installation/s@$(PERL)@echo not running@' -i "$sdir/$at_name/Makefile" &&
    mi &&
    sed '/RTLDLIST=/s@/usr@@g' -i /usr/bin/ldd &&
    mkdir -p /usr/lib/locale &&
    localedef -i C -f UTF-8 C.UTF-8 &&
    localedef -i en_US -f ISO-8859-1 en_US &&
    localedef -i en_US -f UTF-8 en_US.UTF-8 &&
    localedef -i es_ES -f UTF-8 es_ES.UTF-8 &&
    localedef -i es_ES -f ISO-8859-15 es_ES@euro
}

ins_locale() {
    local tz_tar=""
    if [[ -f "$ldir/tarball/tzdata-2026b.tar.gz" ]]; then
        tz_tar="$ldir/tarball/tzdata-2026b.tar.gz"
    elif [[ -f "$ldir/tzdata-2026b.tar.gz" ]]; then
        tz_tar="$ldir/tzdata-2026b.tar.gz"
    else
        at https://data.iana.org/time-zones/releases/tzdata2026f.tar.gz 2026f tar.gz &&
        o &&
        tz_tar="extracted"
    fi

    if [[ "$tz_tar" != "extracted" ]]; then
        at_name="tzdata" at_ver="2026b"
        [[ "$at_action" == "desc" ]] && return 1
        [[ "$at_action" == "fetch" ]] && { say "En caché" "✅" "$(basename "$tz_tar")"; return 0; }
        wbd && bd &&
        tar -xf "$tz_tar"
    fi

    local zoneinfo="/usr/share/zoneinfo"
    mkdir -pv "$zoneinfo"/{posix,right}
    local tz
    for tz in etcetera southamerica northamerica europe africa antarctica asia australasia backward; do
        [[ -f "$tz" ]] || continue
        zic -L /dev/null   -d "$zoneinfo"       "$tz"
        zic -L /dev/null   -d "$zoneinfo/posix" "$tz"
        zic -L leapseconds -d "$zoneinfo/right" "$tz"
    done
    cp -v zone.tab zone1970.tab iso3166.tab "$zoneinfo" &&
    zic -d "$zoneinfo" -p Europe/Madrid &&
    ln -sfv /usr/share/zoneinfo/Europe/Madrid /etc/localtime
}

ins_zlib() {
    at https://www.zlib.net/zlib-1.4.tar.gz &&
    cf_all="--prefix=/usr" oa &&
    rm -fv /usr/lib/libz.a
}

ins_bzip2() {
    at_desc "Making files smaller but taking its sweet time"
    at https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz &&
    o &&
    sed -i 's@\(ln -s -f \)$(PREFIX)/bin/@\1@' Makefile &&
    sed -i 's@(PREFIX)/man@(PREFIX)/share/man@g' Makefile &&
    make -f Makefile-libbz2_so &&
    make clean &&
    mia="PREFIX=/usr" mo && mia="PREFIX=/usr" mi &&
    cp -av libbz2.so.* /usr/lib &&
    ln -sfv libbz2.so.1.0.8 /usr/lib/libbz2.so &&
    cp -v bzip2-shared /usr/bin/bzip2 &&
    for i in /usr/bin/{bzcat,bunzip2}; do ln -sfv bzip2 "$i"; done &&
    rm -fv /usr/lib/libbz2.a
}

ins_xz() {
    at_desc "Squishing files so small they practically disappear"
    at https://github.com/tukaani-project/xz/releases/download/v5.8.5/xz-5.8.5.tar.gz &&
    cf_reconf=0 oa --disable-static
}

ins_lz4() {
    at_desc "Compressing stuff faster than you can blink"
    at https://github.com/lz4/lz4/releases/download/v1.11.1/lz4-1.11.1.tar.gz &&
    mk BUILD_STATIC=no PREFIX=/usr
}

ins_zstd() {
    at_desc "The compression algorithm that makes the others jealous"
    at https://github.com/meta/zstd/releases/download/v1.6.0/zstd-1.6.0.tar.gz &&
    mk prefix=/usr &&
    rm -fv /usr/lib/libzstd.a
}

# ── Core toolchain & compiler libraries ──────────────────────────────────────

ins_file() {
    at_desc "Telling you it's a 'text file' when you just wanted to read it"
    at http://ftp.astron.com/pub/file/file-5.48.tar.gz &&
    oa
}

ins_readline() {
    at_desc "Allowing you to press up-arrow to repeat your mistakes"
    at https://ftp.gnu.org/gnu/readline/readline-8.3.tar.gz &&
    o && bd &&
    cf --disable-static --with-curses &&
    mo SHLIB_LIBS="-lncursesw" &&
    mi
}

ins_m4() {
    at_gnu m4 1.4.21 &&
    o &&
    sed 's/\[\[__nodiscard__]]//' -i lib/config.hin &&
    sed 's/test-stdalign\$(EXEEXT) //' -i tests/Makefile.in &&
    c17 ca
}

ins_bc() {
    at_desc "A calculator for when you are too lazy to open your phone"
    at https://github.com/gavinhoward/bc/releases/download/7.0.3/bc-7.0.3.tar.xz &&
    o && cf_all="--prefix=/usr" CC="gcc -std=c99" ca
}

ins_flex() {
    at https://github.com/westes/flex/releases/download/v2.7.18/flex-2.7.18.tar.gz &&
    oa --with-gnu-ld --enable-shared --disable-static
}

ins_pkgconf() {
    at https://distfiles.ariadne.space/pkgconf/pkgconf-3.0.11.tar.xz &&
    oa --disable-static &&
    ln -sfv pkgconf /usr/bin/pkg-config
}

ins_binutils() {
    at_desc "Translating code into something the machine won't immediately reject"
    at https://sourceware.org/pub/binutils/releases/binutils-2.47.tar.gz &&
    o && wbd && bd &&
    cf_reconf=0 cf \
        --sysconfdir=/etc \
        --enable-ld=default \
        --enable-plugins \
        --enable-shared \
        --disable-werror \
        --enable-64-bit-bfd \
        --enable-new-dtags \
        --with-system-zlib \
        --disable-multilib \
        --enable-default-hash-style=gnu &&
    mo tooldir=/usr &&
    mi tooldir=/usr &&
    rm -fv /usr/lib/lib{bfd,ctf,ctf-nobfd,gprofng,opcodes,sframe}.a
}

ins_gmp() {
    at_gnu gmp 6.3.0 &&
    o &&
    sed -i '/long long t1;/,+1s/()/(...)/' configure &&
    ca --prefix=/usr --enable-cxx --disable-static
}

ins_mpfr() {
    at_gnu mpfr 4.2.2 &&
    oa --disable-static --enable-thread-safe
}

ins_mpc() {
    at_gnu mpc 1.4.1 xz&&
    oa --disable-static
}

ins_attr() {
    at_desc "Giving your files a secret personality and extended attributes"
    at https://download-mirror.savannah.gnu.org/releases/attr/attr-2.6.0.tar.xz &&
    oa --disable-static --sysconfdir=/etc
}

ins_acl() {
    at_desc "Micromanaging who gets to look at your stuff"
    at https://download-mirror.savannah.gnu.org/releases/acl/acl-2.4.0.tar.xz &&
    oa --disable-static
}

ins_libcap() {
    at https://www.kernel.org/pub/linux/libs/security/linux-privs/libcap2/libcap-2.78.tar.xz &&
    o && bd &&
    sed -i '/install -m.*STA/d' libcap/Makefile &&
    mo prefix=/usr lib=lib &&
    mi prefix=/usr lib=lib
}

ins_libxcrypt() {
    at https://github.com/besser82/libxcrypt/releases/download/v4.5.2/libxcrypt-4.5.2.tar.xz &&
    o &&
    ca --enable-hashes=strong,glibc \
        --enable-obsolete-api=no \
        --disable-static \
        --disable-failure-tokens \
        --disable-werror
}

ins_shadow() {
    at_desc "Hiding your terrible passwords since forever"
    at https://github.com/shadow-maint/shadow/releases/download/4.20.4/shadow-4.20.4.tar.xz &&
    o &&
    sed -i 's@#ENCRYPT_METHOD DES@ENCRYPT_METHOD YESCRYPT@' etc/login.defs &&
    sed -i 's@/var/spool/mail@/var/mail@' etc/login.defs &&
    ca --sysconfdir=/etc \
        --disable-static \
        --disable-logind \
        --without-libbsd \
        --without-libpam \
        --with-{b,yes}crypt
}

ins_gcc() {
    ato https://ftp.rediris.es/mirror/GNU/gcc/gcc-16.2.0/gcc-16.2.0.tar.xz &&
    sed -e '/m64=/s/lib64/lib/' -i.orig gcc/config/i386/t-linux64 &&
    wbd && bd &&
    ca --prefix=/usr \
        LD=ld \
        --build="$otar" \
        --host="$otar" \
        --target="$otar" \
        --enable-languages=c,c++ \
        --enable-default-pie \
        --enable-default-ssp \
        --enable-host-pie \
        --disable-multilib \
        --disable-bootstrap \
        --disable-fixincludes \
        --with-system-zlib &&
    ln -sfv gcc /usr/bin/cc &&
    ln -sfv /usr/bin/cpp /usr/lib/cpp
}

# ── Terminal, shell, autotools & scripting runtime ───────────────────────────

ins_ncurses() {
    at https://invisible-island.net/archives/ncurses/ncurses-6.6.tar.gz &&
    oc --prefix=/usr \
        --with-shared \
        --without-debug \
        --without-normal \
        --with-cxx-shared \
        --enable-pc-files \
        --enable-widec \
        --with-pkg-config-libdir=/usr/lib/pkgconfig &&
    mo &&
    mkdir -p dest &&
    make DESTDIR="$PWD/dest" install &&
    sed -e 's/^#if.*XOPEN.*$/#if 1/' -i dest/usr/include/curses.h &&
    cp --remove-destination -av dest/* / &&
    rm -rf dest &&
    local lib
    for lib in ncurses form panel menu; do
        ln -sfv "lib${lib}w.so" "/usr/lib/lib${lib}.so" &&
        ln -sfv "${lib}w.pc" "/usr/lib/pkgconfig/${lib}.pc" || return 1
    done &&
    ln -sfv libncursesw.so /usr/lib/libcursesw.so &&
    ln -sfv libncurses.so /usr/lib/libcurses.so
}

ins_sed() {
    at_desc "Find and replace on steroids"
    at_gnu sed 4.10 && c17 oa
}

ins_psmisc() {
    at_desc "Killing processes with extreme prejudice"
    at https://sourceforge.net/projects/psmisc/files/psmisc/psmisc-23.7.tar.xz && oa
}

ins_gettext() {
    at_gnu gettext 1.0 && c17 oa --disable-static
}

ins_bison() {
    at_gnu bison 3.8.2 && c17 oa
}

ins_grep() {
    at_desc "Staring into the text abyss until it stares back"
    at_gnu grep 3.12 && c17 oa
}

ins_bash() {
    at_desc "The shell that silently judges your typos"
    at_gnu bash 5.3 &&
    oa --without-bash-malloc --with-installed-readline &&
    ln -sfv bash /usr/bin/sh
}

ins_libtool() {
    at_gnu libtool 2.6.2 && oa --disable-static
}

ins_gdbm() {
    at_gnu gdbm 1.26 &&
    oa --disable-static --enable-libgdbm-compat
}

ins_gperf() {
    at_gnu gperf 3.3 && oa
}

ins_expat() {
    at_desc "Parsing XML so you don't have to suffer directly"
    at https://github.com/libexpat/libexpat/releases/download/R_2_11_0/expat-2.11.0.tar.xz &&
    oa --disable-static
}

ins_less() {
    at_desc "Because sometimes 'more' is just too much"
    at http://www.greenwoodsoftware.com/less/less-710.tar.gz &&
    oa --prefix=/usr --sysconfdir=/etc
}

ins_perl() {
    at https://www.cpan.org/src/5.0/perl-5.44.0.tar.gz &&
    local pp="/usr/lib/perl5/${at_ver%.*}" &&
    o && bd &&
    export BUILD_ZLIB=False BUILD_BZIP2=0 &&
    sh Configure -des \
        -D prefix=/usr \
        -D vendorprefix=/usr \
        -D privlib="$pp/core_perl" \
        -D archlib="$pp/core_perl" \
        -D sitelib="$pp/site_perl" \
        -D sitearch="$pp/site_perl" \
        -D vendorlib="$pp/vendor_perl" \
        -D vendorarch="$pp/vendor_perl" \
        -D pager="/usr/bin/less -isR" \
        -D useshrplib \
        -D usethreads &&
    sed -i \
        -e "s/d_perl_lc_all_category_positions_init=.*/d_perl_lc_all_category_positions_init='define'/g" \
        -e "s/d_perl_lc_all_separator=.*/d_perl_lc_all_separator='define'/g" \
        -e "s/d_perl_lc_all_uses_name_value_pairs=.*/d_perl_lc_all_uses_name_value_pairs='define'/g" \
        config.sh &&
    mo && mi
    local rc=$?
    unset BUILD_ZLIB BUILD_BZIP2
    return $rc
}

ins_class_inspector() {
    at https://cpan.metacpan.org/authors/id/P/PL/PLICEASE/Class-Inspector-1.36.tar.gz &&
    o && bd &&
    perl Makefile.PL &&
    mo && mi
}

ins_file_sharedir_install() {
    at https://cpan.metacpan.org/authors/id/E/ET/ETHER/File-ShareDir-Install-0.14.tar.gz &&
    o && bd &&
    perl Makefile.PL &&
    mo && mi
}

ins_file_sharedir() {
    at https://cpan.metacpan.org/authors/id/R/RE/REHSACK/File-ShareDir-1.118.tar.gz &&
    o && bd &&
    perl Makefile.PL &&
    mo && mi
}

ins_xml_parser() {
    at https://cpan.metacpan.org/authors/id/T/TO/TODDR/XML-Parser-2.61.tar.gz &&
    o && bd &&
    perl Makefile.PL &&
    mo && mi
}

ins_intltool() {
    at https://launchpad.net/intltool/trunk/0.51.0/+download/intltool-0.51.0.tar.gz &&
    oa
}

ins_autoconf() {
    at_gnu autoconf 2.73 && oa
}

ins_automake() {
    at_gnu automake 1.20 && oa
}

# ── Crypto, certificates, Python, Meson/Ninja ────────────────────────────────

ins_openssl() {
    at https://github.com/openssl/openssl/releases/download/openssl-4.1.1/openssl-4.1.1.tar.gz &&
    o && bd &&
    ./config --prefix=/usr --openssldir=/etc/ssl --libdir=lib shared zlib-dynamic &&
    mo && mi
}

ins_ca_certificates() {
    at_name="ca_certificates"
    at_ver="$(date -r "$ldir/etc/ssl/bundle.crt" '+%Y%m%d' 2>/dev/null || echo 'local')"
    [[ "$at_action" == "desc" ]] && return 1

    local src_crt="$ldir/etc/ssl/bundle.crt"
    [[ -f "$src_crt" ]] || say_e "Falta bundle CA" "$src_crt"
    if [[ "$at_action" == "fetch" ]]; then
        say "Bundle CA local OK" "✅" "$src_crt"
        return 0
    fi

    install -vDm644 "$src_crt" /etc/ssl/certs/ca-certificates.crt &&
    ln -sfv ca-certificates.crt /etc/ssl/certs/bundle.crt &&
    ln -sfv certs/ca-certificates.crt /etc/ssl/cert.pem &&
    say_ok "Certificados TLS instalados" "/etc/ssl/certs/ca-certificates.crt (desde $src_crt)"
}

ins_libpsl() {
    at_desc "Stopping sketchy websites from setting supercookies on .com"
    at https://github.com/rockdaboot/libpsl/releases/download/0.21.5/libpsl-0.21.5.tar.gz &&
    # Usamos ./configure explícito para no depender de meson (instalado más adelante en core)
    o && bd &&
    ./configure --prefix=/usr --disable-static &&
    mo && mi
}

ins_curl() {
    at_desc "Fetching the internet from the command line"
    at https://curl.se/download/curl-8.24.0.tar.xz &&
    oa --disable-static \
        --with-openssl \
        --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt \
        --with-ca-path=/etc/ssl/certs
}

ins_libelf() {
    at https://sourceware.org/ftp/elfutils/0.197/elfutils-0.197.tar.bz2 &&
    o && bd &&
    cf --prefix=/usr --disable-debuginfod --enable-libdebuginfod=dummy &&
    mo &&
    mi -C libelf &&
    install -vm644 config/libelf.pc /usr/lib/pkgconfig &&
    rm -fv /usr/lib/libelf.a
}

ins_libffi() {
    # Sin --with-gcc-arch=native para mantener portabilidad de paquetes CDN (lvl 3)
    at https://github.com/libffi/libffi/releases/download/v3.8.3/libffi-3.8.3.tar.gz &&
    oa --disable-static
}

ins_python() {
    at https://www.python.org/ftp/python/3.16.0/Python-3.16.0a2.tar.xz &&
    oa --prefix=/usr \
        --enable-shared \
        --with-system-expat \
        --with-system-ffi \
        --with-openssl=/usr \
        --without-static-libpython \
        --with-ensurepip=yes
}

ins_flit_core()  { pipi flit-core; }
ins_packaging()  { pipi packaging; }
ins_wheel()      { pipi wheel; }
ins_setuptools() { pipi setuptools; }
ins_markupsafe() { pipi MarkupSafe; }
ins_jinja2()     { pipi Jinja2; }

ins_ninja() {
    export NINJAJOBS="${jobs:-4}"
    at https://github.com/ninja-build/ninja/archive/v1.13.2/ninja-1.13.2.tar.gz &&
    o &&
    python3 configure.py --bootstrap &&
    install -vm755 ninja /usr/bin/ &&
    install -vDm644 misc/bash-completion /usr/share/bash-completion/completions/ninja
}

ins_meson() {
    pipi meson
}

# ── System utilities & userland essentials ───────────────────────────────────

ins_kmod() {
    at_desc "Jamming code into the kernel while it's running"
    at https://www.kernel.org/pub/linux/utils/kernel/kmod/kmod-34.4.tar.xz &&
    oa -Dmanpages=false
}

ins_coreutils() {
    at_desc "The commands you thought were built into the terminal but aren't"
    at_gnu coreutils 9.12 &&
    FORCE_UNSAFE_CONFIGURE=1 c17 oa \
        --enable-install-program=hostname \
        --enable-no-install-program=kill,uptime
}

ins_diffutils() {
    at_gnu diffutils 3.12 tar.xz && c17 oa
}

ins_gawk() {
    at_desc "Slicing text like a grumpy ninja"
    at_gnu gawk 5.4.2 && c17 oa
}

ins_findutils() {
    at_desc "Looking for needles in a filesystem haystack"
    at_gnu findutils 4.11.0 tar.xz &&
    c17 oa --localstatedir=/var/lib/locate
}

ins_groff() {
    at_desc "Formatting text like it's 1989"
    at_gnu groff 1.25.0 &&
    PAGE=A4 c17 oa
}

ins_gzip() {
    at_desc "The granddaddy of shrinking things"
    at_gnu gzip 1.15 && c17 oa
}

ins_kbd() {
    at_desc "Because smashing keys should actually produce characters"
    at https://mirrors.edge.kernel.org/pub/linux/utils/kbd/kbd-2.10.0.tar.gz &&
    o &&
    sed -i '/RESIZECONS_PROGS=/s/yes/no/' configure &&
    sed -i 's/resizecons.8 //' docs/man/man8/Makefile.in &&
    ca --disable-vlock
}

ins_libpipeline() {
    at https://download.savannah.nongnu.org/releases/libpipeline/libpipeline-1.5.8.tar.gz &&
    c17 oa
}

ins_make() {
    at_gnu make 4.4.1 && c17 oa --without-guile
}

ins_patch() {
    at_gnu patch 2.8.1 && c17 oa
}

ins_tar() {
    at_desc "Smashing files together and hoping they don't break"
    at_gnu tar 1.35 &&
    o &&
    # Compatibilidad con libacl 2.4+ (evita colisión con acl_*_file_at de <sys/acl.h>)
    sed -i -E 's/\b(acl_(get|set|delete_def)_file_at)\b/tar_\1/g' src/xattrs.c &&
    FORCE_UNSAFE_CONFIGURE=1 c17 ca
}

ins_texinfo() {
    at_gnu texinfo 7.3 && c17 oa
}

ins_vim() {
    at_desc "The text editor you can't exit"
    at https://github.com/vim/vim/archive/refs/tags/v9.2.1499.tar.gz 9.2.1499 tar.gz &&
    oa
}

ins_eudev() {
    at_desc "Managing devices without angering the systemd overlords"
    at https://github.com/eudev-project/eudev/releases/download/v3.3.2/eudev-3.3.2.tar.gz &&
    oa --disable-static
}

ins_procps_ng() {
    at_desc "Spying on what your CPU is actually doing"
    at https://gitlab.com/procps-ng/procps/-/archive/v4.0.6/procps-v4.0.6.tar.gz v4.0.6 &&
    cf_auto=1 oa \
        --disable-static \
        --disable-kill \
        --enable-watch8bit
}

ins_util_linux() {
    at https://www.kernel.org/pub/linux/utils/util-linux/v2.42/util-linux-2.42.4.tar.gz &&
    # Usamos ./configure explícito: util-linux trae meson.build y oa elegiría meson con flags autotools
    o && wbd no &&
    ./configure \
        --prefix=/usr \
        --bindir=/usr/bin \
        --libdir=/usr/lib \
        --runstatedir=/run \
        --sbindir=/usr/sbin \
        --disable-chfn-chsh \
        --disable-login \
        --disable-nologin \
        --disable-su \
        --disable-setpriv \
        --disable-runuser \
        --disable-pylibmount \
        --disable-liblastlog2 \
        --disable-static \
        --without-python \
        --without-systemd \
        --without-systemdsystemunitdir \
        ADJTIME_PATH=/var/lib/hwclock/adjtime &&
    mo && mi
}

ins_e2fsprogs() {
    at_desc "Keeping your ext4 filesystem from spontaneously combusting"
    at https://www.kernel.org/pub/linux/kernel/people/tytso/e2fsprogs/v1.47.4/e2fsprogs-1.47.4.tar.gz &&
    oa --sysconfdir=/etc \
        --enable-elf-shlibs \
        --disable-libblkid \
        --disable-libuuid \
        --disable-uuidd \
        --disable-fsck
}

ins_sudo() {
    at_desc "The 'Simon Says' of the Linux world"
    at https://www.sudo.ws/dist/sudo-1.9.17p2.tar.gz &&
    o &&
    # Compatibilidad con OpenSSL 4.x (ASN1_OCTET_STRING opaco en hostcheck.c)
    sed -i 's/current_name->d\.iPAddress->length/ASN1_STRING_length(current_name->d.iPAddress)/g' lib/iolog/hostcheck.c &&
    ca --libexecdir=/usr/lib --prefix=/usr --disable-pam-session --without-pam
}

ins_which() {
    at_desc "Finding exactly where you hid that binary"
    at https://ftpmirror.gnu.org/which/which-2.26.tar.gz && oa
}

ins_cpio() {
    at https://ftp.rediris.es/mirror/GNU/cpio/cpio-2.15.tar.bz2 &&
    o &&
    sed -e "/^extern int (\*xstat)/s/()/(const char * restrict, struct stat * restrict)/" -i src/extern.h &&
    sed -e "/^int (\*xstat)/s/()/(const char * restrict, struct stat * restrict)/" -i src/global.c &&
    c17 ca --enable-mt --with-rmt=/usr/libexec/rmt
}

ins_unzip() {
    at_desc "Freeing files from their zipped prisons"
    at https://downloads.sourceforge.net/infozip/unzip60.tar.gz 60 tar.gz unzip60 &&
    o && bd &&
    make -j"$jobs" -f unix/Makefile generic CC="gcc -std=gnu89" &&
    make prefix=/usr -f unix/Makefile install
}

ins_rsync() {
    at_desc "Syncing files across the planet without copying the same byte twice"
    at https://www.samba.org/ftp/rsync/src/rsync-3.5.2.tar.gz &&
    oa --disable-xxhash \
    --disable-idn \
        --without-included-zlib \
        --with-included-popt
}

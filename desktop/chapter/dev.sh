# Dev: Milestone 2 — Core libraries, Git, CMake & everyday build tools (x86_64)
# Ejecutar tras `boot`:
#   CLUB_AUTO=1 ./install.sh dev once safe

# ── Libraries (text, XML, SQL, async, archives, config & USB) ────────────────

ins_pcre2() {
    at https://github.com/PCRE2Project/pcre2/releases/download/pcre2-10.44/pcre2-10.44.tar.bz2 &&
    oa --enable-unicode \
        --enable-jit \
        --enable-pcre2-16 \
        --enable-pcre2-32 \
        --enable-pcre2grep-libz \
        --enable-pcre2grep-libbz2 \
        --enable-pcre2test-libreadline \
        --disable-static
}

ins_icu() {
    at https://github.com/unicode-org/icu/releases/download/release-77-1/icu4c-77_1-src.tgz &&
    o && bd && cd source &&
    ./configure --prefix=/usr &&
    mo && mi
}

ins_libxml2() {
    at https://download.gnome.org/sources/libxml2/2.15/libxml2-2.15.1.tar.xz &&
    oa --sysconfdir=/etc \
        --disable-static \
        --with-history \
        --with-icu \
        PYTHON=/usr/bin/python3 &&
    rm -vf /usr/lib/libxml2.la &&
    sed '/libs=/s/xml2.*/xml2"/' -i /usr/bin/xml2-config
}

ins_libxslt() {
    at https://download.gnome.org/sources/libxslt/1.1/libxslt-1.1.45.tar.xz &&
    oa --disable-static
}

ins_sqlite() {
    at https://www.sqlite.org/2025/sqlite-autoconf-3500400.tar.gz &&
    CFLAGS="-DSQLITE_ENABLE_FTS5" oa --disable-static
}

ins_onig() {
    at https://github.com/kkos/oniguruma/releases/download/v6.9.10/onig-6.9.10.tar.gz &&
    oa --disable-static
}

ins_libuv() {
    at https://dist.libuv.org/dist/v1.49.0/libuv-v1.49.0.tar.gz &&
    o && ./autogen.sh && ca --prefix=/usr --disable-static
}

ins_libevent() {
    at https://github.com/libevent/libevent/releases/download/release-2.1.13-stable/libevent-2.1.13-stable.tar.gz 2.1.13-stable &&
    o && sed -i 's/python/&3/' event_rpcgen.py &&
    ca --disable-static
}

ins_libev() {
    at https://dist.schmorp.de/libev/libev-4.33.tar.gz &&
    oa --disable-static
}

ins_libarchive() {
    at https://github.com/libarchive/libarchive/releases/download/v3.8.1/libarchive-3.8.1.tar.xz &&
    oa --disable-static
}

ins_libconfig() {
    at https://github.com/hyperrealm/libconfig/archive/refs/tags/v1.8.2.tar.gz 1.8.2 &&
    o && autoreconf -fi && ca --disable-static
}

ins_uthash() {
    at https://github.com/troydhanson/uthash/archive/refs/tags/v2.3.0.tar.gz 2.3.0 &&
    o && cp -v src/*.h /usr/include/
}

ins_libedit() {
    at https://salsa.debian.org/debian/libedit/-/archive/3.1-20251016-1/libedit-3.1-20251016-1.tar.gz 3.1-20251016-1 tar.gz libedit-3.1-20251016-1 &&
    oa --disable-static
}

ins_popt() {
    at https://ftp.osuosl.org/pub/rpm/popt/releases/popt-1.x/popt-1.19.tar.gz &&
    oa --disable-static
}

ins_libusb() {
    at https://github.com/libusb/libusb/releases/download/v1.0.29/libusb-1.0.29.tar.bz2 &&
    oa --disable-static
}

# ── Programs (VCS, build systems, assemblers, scripting & docs) ──────────────

ins_git() {
    at https://mirrors.edge.kernel.org/pub/software/scm/git/git-2.51.0.tar.gz &&
    oa --with-openssl --without-tcltk
}

ins_cmake() {
    at https://github.com/Kitware/CMake/releases/download/v4.3.0-rc1/cmake-4.3.0-rc1.tar.gz 4.3.0-rc1 &&
    o && bd &&
    sed -i '/"lib64"/s/64//' Modules/GNUInstallDirs.cmake &&
    ./bootstrap \
        --prefix=/usr \
        --system-libs \
        --mandir=/share/man \
        --no-system-jsoncpp \
        --no-system-cppdap \
        --no-system-librhash &&
    mo && mi && di
}

ins_libzip() {
    at https://libzip.org/download/libzip-1.12.1.tar.xz &&
    cm
}

ins_yasm() {
    at https://www.tortall.net/projects/yasm/releases/yasm-1.3.0.tar.gz &&
    oa
}

ins_nasm() {
    at https://www.nasm.us/pub/nasm/releasebuilds/3.01/nasm-3.01.tar.xz &&
    oa
}

ins_lua() {
    at https://lua.org/ftp/lua-5.5.0.tar.gz &&
    o && bd &&
    make -j"$jobs" all &&
    make INSTALL_TOP=/usr install
}

ins_xmlto() {
    at https://pagure.io/xmlto/archive/0.0.29/xmlto-0.0.29.tar.gz &&
    o &&
    autoreconf -fiv &&
    LINKS="/usr/bin/links" ca --prefix=/usr
}

ins_asciidoc() {
    at https://github.com/asciidoc/asciidoc-py3/releases/download/9.1.0/asciidoc-9.1.0.tar.gz &&
    oa
}

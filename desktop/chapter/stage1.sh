# Stage 1: Cross-toolchain & minimal temporary tools into $odir ($rootfs)
# Ejecutar desde el host con:
#   ./desktop/install.sh stage1 list | once | all | <item>
#   (alias: ./desktop/prepare.sh tools ...)

odir="${CLUB_ODIR:-$rootfs}"

CHAPTER_DEFAULT_MODE="direct"
CHAPTER_STAMP_DIR="$odir/var/club/stage1"
CHAPTER_NO_SUDO=1

CHAPTER_ORDER=(
    tools
    kheaders
    binutils
    gcc1
    glibc
    stdcpp
    m4
    ncurses
    bash
    coreutils
    diffutils
    file
    findutils
    gawk
    grep
    gzip
    make
    patch
    sed
    tar
    xz
    zstd
    zlib
    binutils2
    gcc2
)

export PATH="$odir/tools/bin:$PATH"
export CONFIG_SITE="$odir/usr/share/config.site"

# El triple --build (host real) DEBE diferir de --host ($otar) para activar modo cross-compile
_host_triple="$(gcc -dumpmachine 2>/dev/null || echo 'x86_64-unknown-linux-gnu')"
[[ "$_host_triple" == "$otar" ]] && _host_triple="x86_64-unknown-linux-gnu"
tbu="${CLUB_BUILD_TRIPLE:-$_host_triple}"

mia="DESTDIR=$odir"
rt="oa --prefix=$odir/tools --build=$tbu"
r="oa --prefix=/usr"
rhb="oa --prefix=/usr --host=$otar --build=$tbu"
rchb="ca --prefix=/usr --host=$otar --build=$tbu"

# ── Recetas Fase 1 (x86_64 puro) ─────────────────────────────────────────────

ins_tools() {
    [[ "$at_action" == "desc" ]] && return 1
    [[ "$at_action" == "fetch" ]] && return 0
    mkdir -pv "$odir"/{etc,var,usr/{bin,lib,sbin,include},lib64,tools/{bin,lib}}
    local d
    for d in bin lib sbin; do
        [[ -e "$odir/$d" || -L "$odir/$d" ]] || ln -sv "usr/$d" "$odir/$d"
    done
    [[ -e "$odir/tools/lib64" || -L "$odir/tools/lib64" ]] || ln -sv lib "$odir/tools/lib64"
}

ins_kheaders() {
    [[ "$at_action" == "desc" ]] && return 1
    [[ "$at_action" == "fetch" ]] && return 0
    mkdir -p "$bdir/linux64" "$odir/usr/include" &&
    make -C "${ksrc:-$ldir/develop/linux}" O="$bdir/linux64" ARCH=x86_64 headers &&
    find "$bdir/linux64/usr/include" -type f ! -name '*.h' -delete &&
    cp -rv "$bdir/linux64/usr/include/"* "$odir/usr/include/"
}

ins_binutils() {
    at_gnu binutils 2.47 &&
    wbd &&
    mia="" $rt \
        --disable-nls \
        --with-sysroot="$odir" \
        --target="$otar" \
        --enable-gprofng=no \
        --disable-werror \
        --enable-new-dtags \
        --enable-default-hash-style=gnu
}

at_gcc() {
    if [[ "$at_action" == "fetch" ]]; then
        _at_fetch_multi=1 at https://mirror.cyberbits.eu/gnu/gcc/gcc-16.2.0/gcc-16.2.0.tar.xz &&
        _at_fetch_multi=1 at_gnu gmp 6.3.0 &&
        _at_fetch_multi=1 at_gnu mpfr 4.2.0 &&
        _at_fetch_multi=1 at_gnu mpc 1.3.1
        exit $?
    fi
    at https://mirror.cyberbits.eu/gnu/gcc/gcc-16.2.0/gcc-16.2.0.tar.xz &&
    local gcc_ver="$at_ver" &&
    o &&
    ato gnu gmp 6.3.0 &&
    ato gnu mpfr 4.2.0 &&
    ato gnu mpc 1.3.1 &&
    rm -rf "$sdir/gcc/"{mpfr,gmp,mpc} &&
    mv -v "$sdir/"{mpfr,gmp,mpc} "$sdir/gcc/" &&
    at_name="gcc" src="gcc" at_ver="$gcc_ver" &&
    cd "$sdir/gcc"
}

ins_gcc1() {
    at_gcc &&
    sed -e '/m64=/s/lib64/lib/' -i.orig gcc/config/i386/t-linux64 &&
    wbd &&
    mia="" CXXCPP=/usr/bin/cpp ca \
        --prefix="$odir/tools" \
        --with-sysroot="$odir" \
        --build="$tbu" \
        --target="$otar" \
        --disable-bootstrap \
        --with-glibc-version=2.44 \
        --with-newlib \
        --without-headers \
        --enable-default-pie \
        --enable-default-ssp \
        --enable-initfini-array \
        --disable-nls \
        --disable-shared \
        --disable-multilib \
        --disable-decimal-float \
        --disable-threads \
        --disable-libatomic \
        --disable-libgomp \
        --disable-libquadmath \
        --disable-libssp \
        --disable-libvtv \
        --disable-libstdcxx \
        --enable-languages=c,c++ &&
    cd "$sdir/gcc" &&
    cat gcc/limitx.h gcc/glimits.h gcc/limity.h > \
        "$(dirname "$("$odir/tools/bin/$otar-gcc" -print-libgcc-file-name)")/include/limits.h"
}

ins_glibc() {
    at_gnu glibc 2.44 &&
    o &&
    mkdir -p "$odir/lib64" &&
    ln -sfv ../lib/ld-linux-x86-64.so.2 "$odir/lib64/ld-linux-x86-64.so.2" &&
    ln -sfv ../lib/ld-linux-x86-64.so.2 "$odir/lib64/ld-lsb-x86-64.so.3" &&
    # Compatibilidad con headers Linux 7.x (OPEN_TREE_CLONE definido como (1 << 0) en linux/mount.h)
    { grep -q 'ifndef OPEN_TREE_CLONE' sysdeps/unix/sysv/linux/sys/mount.h ||
        sed -i '/^#define OPEN_TREE_CLONE/s/.*/#ifndef OPEN_TREE_CLONE\n&\n#endif/' sysdeps/unix/sysv/linux/sys/mount.h; } &&
    wbd && bd &&
    echo "rootsbindir=/usr/sbin" > configparms &&
    ca --prefix=/usr \
        --host="$otar" \
        --build="$tbu" \
        --enable-kernel=5.4 \
        --with-headers="$odir/usr/include" \
        --disable-nscd \
        --disable-werror \
        libc_cv_slibdir=/usr/lib &&
    sed '/RTLDLIST=/s@/usr@@g' -i "$odir/usr/bin/ldd"
}

ins_stdcpp() {
    at https://ftp.rediris.es/mirror/GNU/gcc/gcc-16.2.0/gcc-16.2.0.tar.xz &&
    o && wbd && bd &&
    "$sdir/gcc/libstdc++-v3/configure" \
        --prefix=/usr \
        --disable-multilib \
        --host="$otar" \
        --build="$tbu" \
        --disable-nls \
        --disable-libstdcxx-pch \
        --with-gxx-include-dir="/tools/$otar/include/c++/$at_ver" &&
    cf_mode="configure" mo && mi &&
    rm -vf "$odir/usr/lib/lib"{stdc++{,exp,fs},supc++}.la
}

ins_m4() {
    at_gnu m4 1.4.21 &&
    c17 $rhb
}

ins_ncurses() {
    at_gnu ncurses 6.6 &&
    o && mkdir -p build &&
    (
        cd build &&
        ../configure --prefix="$odir/tools" AWK=gawk &&
        make -C include &&
        make -C progs tic &&
        install progs/tic "$odir/tools/bin"
    ) &&
    ca --prefix=/usr \
        --host="$otar" \
        --build="$tbu" \
        --mandir=/usr/share/man \
        --with-manpage-format=normal \
        --with-shared \
        --without-normal \
        --with-cxx-shared \
        --without-debug \
        --without-ada \
        --disable-stripping \
        AWK=gawk &&
    ln -sfv libncursesw.so "$odir/usr/lib/libncurses.so" &&
    sed -e 's/^#if.*XOPEN.*$/#if 1/' -i "$odir/usr/include/curses.h"
}

ins_bash() {
    at_gnu bash 5.3 &&
    $rhb --without-bash-malloc bash_cv_strtold_broken=no &&
    ln -sfv bash "$odir/bin/sh"
}

ins_coreutils() {
    at_gnu coreutils 9.12 &&
    c17 $rhb --enable-install-program=hostname \
             --enable-no-install-program=kill,uptime
}

ins_diffutils() {
    at_gnu diffutils 3.12 tar.xz &&
    c17 $rhb gl_cv_func_strcasecmp_works=y
}

ins_file() {
    at http://ftp.astron.com/pub/file/file-5.48.tar.gz &&
    o && mkdir -p build &&
    (
        cd build &&
        ../configure --disable-bzlib --disable-libseccomp --disable-xzlib --disable-zlib &&
        make -j"$jobs"
    ) &&
    cf --prefix=/usr --host="$otar" --build="$tbu" &&
    make -j"$jobs" FILE_COMPILE="$PWD/build/src/file" &&
    mi &&
    rm -vf "$odir/usr/lib/libmagic.la"
}

ins_findutils() {
    at_gnu findutils 4.11.0 tar.xz &&
    c17 $rhb --localstatedir=/var/lib/locate
}

ins_gawk() {
    at_gnu gawk 5.4.2 &&
    o && bd && sed -i 's/extras//' Makefile.in && c17 $rchb
}

ins_grep()  { at_gnu grep 3.12 && c17 $rhb; }
ins_gzip()  { at_gnu gzip 1.15 && c17 $rhb; }
ins_make()  { at_gnu make 4.4.1 && c17 $rhb --without-guile; }
ins_patch() { at_gnu patch 2.8.1 && c17 $rhb; }
ins_sed()   { at_gnu sed 4.10 && c17 $rhb; }
ins_tar()   { at_gnu tar 1.35 && c17 $rhb; }

ins_xz() {
    at https://github.com/tukaani-project/xz/releases/download/v5.8.5/xz-5.8.5.tar.gz &&
    $rhb --disable-static
}

ins_zstd() {
    at https://github.com/meta/zstd/releases/download/v1.6.0/zstd-1.6.0.tar.gz &&
    o &&
    make -j"$jobs" CC="$otar-gcc" AR="$otar-ar" prefix=/usr &&
    make DESTDIR="$odir" prefix=/usr install
}

ins_zlib() {
    at https://www.zlib.net/zlib-1.4.tar.gz &&
    o &&
    CHOST="$otar" CC="$otar-gcc" ./configure --prefix=/usr &&
    make -j"$jobs" &&
    make DESTDIR="$odir" install
}

ins_binutils2() {
    at_gnu binutils 2.47 &&
    o && wbd && bd &&
    $rchb \
        --disable-nls \
        --enable-shared \
        --enable-gprofng=no \
        --disable-werror \
        --enable-64-bit-bfd \
        --enable-new-dtags \
        --enable-default-hash-style=gnu &&
    rm -vf "$odir/usr/lib/lib"{bfd,ctf,ctf-nobfd,opcodes,sframe}.{a,la}
}

ins_gcc2() {
    at_gcc &&
    sed -e '/m64=/s/lib64/lib/' -i.orig gcc/config/i386/t-linux64 &&
    sed '/thread_header =/s/@.*@/gthr-posix.h/' \
        -i libgcc/Makefile.in libstdc++-v3/include/Makefile.in &&
    wbd && bd &&
    $rchb \
        --target="$otar" \
        --disable-bootstrap \
        --with-build-sysroot="$odir" \
        --enable-default-pie \
        --enable-default-ssp \
        --disable-nls \
        --disable-multilib \
        --disable-libatomic \
        --disable-libgomp \
        --disable-libquadmath \
        --disable-libsanitizer \
        --disable-libssp \
        --disable-libvtv \
        --enable-languages=c,c++ \
        LDFLAGS_FOR_TARGET="-L$PWD/$otar/libgcc" &&
    ln -sfv gcc "$odir/usr/bin/cc"
}

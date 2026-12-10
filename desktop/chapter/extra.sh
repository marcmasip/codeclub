# Extra: Heavy toolchains, Rust apps, virtualization, Wine & optional labs (pick on demand)
# Nunca se ejecuta por accidente en las fases base; compila lo que necesites por nombre:
#   ./install.sh extra rustc && ./install.sh extra librsvg

# ── Rust toolchain & Rust-dependent software ─────────────────────────────────

ins_libssh2() {
    at https://www.libssh2.org/download/libssh2-1.11.1.tar.gz &&
    oa --disable-docker-tests --disable-static
}

ins_rustc() {
    at https://static.rust-lang.org/dist/rustc-1.91.0-src.tar.xz 1.91.0-src &&
    o && bd &&
    export SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt
    cat << "EOF" > config.toml
change-id = 129295

[llvm]
targets = "X86"
link-shared = true

[build]
docs = false
extended = true
locked-deps = true
tools = ["cargo", "clippy", "rustdoc", "rustfmt"]
vendor = true

[install]
prefix = "/opt/rustc-1.91.0"
docdir = "share/doc/rustc-1.91.0"

[rust]
channel = "stable"
lto = "thin"
codegen-units = 1
codegen-tests = false

[target.x86_64-unknown-linux-gnu]
llvm-config = "/usr/bin/llvm-config"
EOF

    sed '/MirOpt/d' -i src/bootstrap/src/core/builder.rs &&
    sed 's/!path.ends_with("cargo")/true/' -i src/bootstrap/src/core/build_steps/tool.rs &&
    sed 's/^.*build_wasm.*$/#[allow(unreachable_code)]&return false;/' -i src/bootstrap/src/lib.rs &&
    [[ ! -e /usr/include/libssh2.h ]] || export LIBSSH2_SYS_USE_PKG_CONFIG=1
    [[ ! -e /usr/include/sqlite3.h ]] || export LIBSQLITE3_SYS_USE_PKG_CONFIG=1

    python3 x.py build &&
    python3 x.py install rustc std &&
    python3 x.py install --stage=1 cargo clippy rustfmt &&
    ln -sfn rustc-1.91.0 /opt/rustc
}

ins_cargo_c() {
    [[ ! -e /usr/include/libssh2.h ]] || export LIBSSH2_SYS_USE_PKG_CONFIG=1
    [[ ! -e /usr/include/sqlite3.h ]] || export LIBSQLITE3_SYS_USE_PKG_CONFIG=1
    at https://github.com/lu-zero/cargo-c/archive/v0.10.18/cargo-c-0.10.18.tar.gz &&
    o &&
    PATH="$PATH:/opt/rustc/bin" cargo build --release &&
    install -vm755 target/release/cargo-{capi,cbuild,cinstall,ctest} /usr/bin/
}

ins_librsvg() {
    at https://download.gnome.org/sources/librsvg/2.61/librsvg-2.61.3.tar.xz &&
    PATH="$PATH:/opt/rustc/bin" oa -Dpixbuf-loader=enabled --buildtype=release
}

ins_wezterm() {
    at https://github.com/wezterm/wezterm/releases/download/20240203-110809-5046fc22/wezterm-20240203-110809-5046fc22-src.tar.gz 20240203-110809-5046fc22 tar.gz &&
    o && bd &&
    PATH="$PATH:/opt/rustc/bin" cargo update -p time &&
    PATH="$PATH:/opt/rustc/bin" cargo build --release --no-default-features --features vendored-fonts \
        -p wezterm-gui -p wezterm -p wezterm-mux-server -p strip-ansi-escapes &&
    install -Dsm755 target/release/wezterm             -t /usr/bin &&
    install -Dsm755 target/release/wezterm-mux-server  -t /usr/bin &&
    install -Dsm755 target/release/wezterm-gui         -t /usr/bin &&
    install -Dsm755 target/release/strip-ansi-escapes  -t /usr/bin
}

# ── Cross-compilation (MinGW) & Wine WoW64 ───────────────────────────────────

ins_mingw_headers() {
    at https://github.com/mingw-w64/mingw-w64/archive/refs/tags/v13.0.0.tar.gz 13.0.0 &&
    o && wbd && bd &&
    "$sdir/$at_name/mingw-w64-headers/configure" \
        --prefix="${prefix:-/usr}" \
        --host="${mingw_host:-x86_64-w64-mingw32}" &&
    mo && mi
}

ins_mingw_w64() {
    at https://github.com/mingw-w64/mingw-w64/archive/refs/tags/v13.0.0.tar.gz 13.0.0 &&
    o && wbd && bd &&
    ca --prefix=/usr --enable-lib64 --disable-lib32 --enable-experimental --host=x86_64-w64-mingw32
}

ins_wine() {
    # Wine 11.x WoW64: abre binarios Win32 y Win64 en Linux x86_64 puro sin lib32.
    # Requiere clang/lld o mingw-w64 para construir las DLL PE de i386+x86_64.
    at https://gitlab.winehq.org/wine/wine/-/releases/wine-11.8/downloads/wine-11.8.tar.xz &&
    oa --enable-archs=i386,x86_64
}

# ── Virtualization ───────────────────────────────────────────────────────────

ins_virglrenderer() {
    at https://github.com/utmapp/virglrenderer/archive/refs/tags/rel/UTM/v5.0.0.tar.gz v5.0.0 tar.gz virglrenderer-rel-UTM-v5.0.0 &&
    CFLAGS="-Wno-error=pedantic -Wno-implicit-function-declaration" oa -Dvenus=true
}

ins_qemu() {
    at https://download.qemu.org/qemu-9.2.4.tar.xz &&
    local targets="i386-softmmu,x86_64-softmmu,arm-softmmu"
    oa --sysconfdir=/etc \
        --localstatedir=/var \
        --target-list="$targets" \
        --audio-drv-list=alsa \
        --disable-pa \
        --enable-slirp \
        --enable-opengl \
        --enable-virglrenderer \
        --enable-gtk \
        --enable-sdl
}

# ── Optional & legacy extras ─────────────────────────────────────────────────

ins_libtirpc() {
    at https://downloads.sourceforge.net/libtirpc/libtirpc-1.3.7.tar.xz &&
    oa --sysconfdir=/etc --disable-static --disable-gssapi
}

ins_libnsl() {
    at https://github.com/thkukuk/libnsl/releases/download/v2.0.1/libnsl-2.0.1.tar.xz &&
    CFLAGS="-I/usr/include/tirpc" LIBS="-ltirpc" oa --disable-static
}

ins_links() {
    at http://links.twibright.com/download/links-2.30.tar.bz2 &&
    o &&
    sed '/*strchr/s/cast_const_char //g' -i ftp.c &&
    ca
}

ins_xmms() {
    at http://www.xmms.org/files/1.2.x/xmms-1.2.10.tar.bz2 &&
    oa --sysconfdir=/etc --localstatedir=/var --disable-static
}

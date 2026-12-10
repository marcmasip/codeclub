# Xorg: Milestone 3 — Graphics stack (Fonts, X11 libs, LLVM/Mesa) & Xorg server (x86_64, pure X11)
# Ejecutar tras `dev`:
#   CLUB_AUTO=1 ./install.sh xorg once safe
# Orden acíclico: 1. Imagen/Fuentes/Input -> 2. X11 libs -> 3. Cairo/DRM/LLVM/Mesa -> 4. Xorg server/apps/fonts

at_x()  { at "https://www.x.org/pub/individual/lib/${project}-$1.tar.xz"; }
xlib()  { at_x "$1" && oa; }
xapp()  { at "https://www.x.org/pub/individual/app/${project}-$1.tar.xz" && oa; }
xfont() { at "https://www.x.org/pub/individual/font/${project}-$1.tar.xz" "$1" && oa --prefix=/usr; }

# ── 1. Imaging, typography & input libraries ─────────────────────────────────

ins_libpng() {
    at https://downloads.sourceforge.net/libpng/libpng-1.6.50.tar.xz &&
    oa --disable-static
}

ins_libjpeg_turbo() {
    at https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/3.2.0/libjpeg-turbo-3.2.0.tar.gz &&
    cm -D ENABLE_STATIC=FALSE -D CMAKE_INSTALL_DEFAULT_LIBDIR=lib -D CMAKE_SKIP_INSTALL_RPATH=ON
}

ins_libwebp() {
    at https://github.com/webmproject/libwebp/archive/refs/tags/v1.6.0.tar.gz 1.6.0 &&
    cf_auto=1 oa --disable-static
}

ins_freetype() {
    at https://downloads.sourceforge.net/freetype/freetype-2.14.1.tar.xz &&
    o && bd &&
    sed -ri "s:.*(AUX_MODULES.*valid):\1:" modules.cfg &&
    sed -r "s:.*(#.*SUBPIXEL_RENDERING) .*:\1:" -i include/freetype/config/ftoption.h &&
    ca --prefix=/usr --enable-freetype-config --disable-static
}

ins_graphite2() {
    at https://github.com/silnrsi/graphite/releases/download/1.3.14/graphite2-1.3.14.tgz &&
    o &&
    sed -i '/cmptest/d' tests/CMakeLists.txt &&
    cmc && mo && mi
}

ins_harfbuzz() {
    at https://github.com/harfbuzz/harfbuzz/releases/download/12.1.0/harfbuzz-12.1.0.tar.xz &&
    oa -Dgraphite2=enabled -Dtests=disabled
}

ins_fontconfig() {
    at https://gitlab.freedesktop.org/api/v4/projects/890/packages/generic/fontconfig/2.17.1/fontconfig-2.17.1.tar.xz &&
    oa --sysconfdir=/etc --localstatedir=/var --disable-docs
}

ins_pixman() {
    at https://www.cairographics.org/releases/pixman-0.46.4.tar.gz &&
    oa
}

ins_libevdev() {
    at https://www.freedesktop.org/software/libevdev/libevdev-1.13.4.tar.xz &&
    oa --disable-static
}

ins_mtdev() {
    at https://bitmath.org/code/mtdev/mtdev-1.1.7.tar.bz2 &&
    oa --disable-static
}

# ── 2. X11 protocols & client libraries ──────────────────────────────────────

ins_util_macros() { project="util-macros"; at https://www.x.org/pub/individual/util/util-macros-1.20.2.tar.xz && oa; }
ins_xorgproto()   { at https://xorg.freedesktop.org/archive/individual/proto/xorgproto-2024.1.tar.xz && oa; }
ins_libXau()      { at https://www.x.org/pub/individual/lib/libXau-1.0.12.tar.gz && oa; }
ins_libXdmcp()    { at https://www.x.org/pub/individual/lib/libXdmcp-1.1.5.tar.gz && oa; }
ins_xcb_proto()   { project="xcb-proto"; at https://xorg.freedesktop.org/archive/individual/proto/xcb-proto-1.17.0.tar.xz && oa; }
ins_libxcb()      { at https://xorg.freedesktop.org/archive/individual/lib/libxcb-1.17.0.tar.xz && oa --without-doxygen; }
ins_xtrans()      { at https://www.x.org/pub/individual/lib/xtrans-1.6.0.tar.gz && oa; }

ins_libX11()        { at https://www.x.org/pub/individual/lib/libX11-1.8.12.tar.gz && oa; }
ins_libXext()       { at https://www.x.org/pub/individual/lib/libXext-1.3.6.tar.gz && oa; }
ins_libFS()         { at https://www.x.org/pub/individual/lib/libFS-1.0.10.tar.gz && oa; }
ins_libICE()        { xlib 1.1.2; }
ins_libSM()         { xlib 1.2.6; }
ins_libXScrnSaver() { xlib 1.2.5; }
ins_libXt()         { xlib 1.3.1; }
ins_libXmu()        { xlib 1.2.1; }
ins_libXpm()        { xlib 3.5.17; }
ins_libXaw()        { xlib 1.0.16; }
ins_libXfixes()     { xlib 6.0.2; }
ins_libXcomposite() { xlib 0.4.6; }
ins_libXrender()    { xlib 0.9.12; }
ins_libXcursor()    { xlib 1.2.3; }
ins_libXdamage()    { xlib 1.1.6; }
ins_libfontenc()    { xlib 1.1.8; }
ins_libXfont2()     { xlib 2.0.7; }
ins_libXft()        { xlib 2.3.9; }
ins_libXi()         { xlib 1.8.2; }
ins_libXinerama()   { xlib 1.1.5; }
ins_libXrandr()     { xlib 1.5.4; }
ins_libXres()       { xlib 1.2.3; }
ins_libXtst()       { xlib 1.2.5; }
ins_libXv()         { xlib 1.0.13; }
ins_libXvMC()       { xlib 1.0.14; }
ins_libXxf86dga()   { xlib 1.1.6; }
ins_libXxf86vm()    { xlib 1.1.6; }
ins_libpciaccess()  { xlib 0.18.1; }
ins_libxkbfile()    { xlib 1.1.3; }
ins_libxshmfence()  { xlib 1.3.3; }
ins_libXpresent()   { xlib 1.0.2; }
ins_libxcvt()       { xlib 0.1.3; }

ins_xcb_util()           { project="xcb-util"; at https://xcb.freedesktop.org/dist/xcb-util-0.4.1.tar.xz && oa; }
ins_xcbutilimage()       { project="xcb-util-image"; xlib 0.4.1; }
ins_xcbutilkeysyms()     { project="xcb-util-keysyms"; xlib 0.4.1; }
ins_xcbutilrenderutil()  { project="xcb-util-renderutil"; xlib 0.3.10; }
ins_xcbutilwm()          { project="xcb-util-wm"; xlib 0.4.2; }
ins_xcbutilcursor()      { project="xcb-util-cursor"; xlib 0.1.6; }

ins_xbitmaps() {
    at https://www.x.org/pub/individual/data/xbitmaps-1.1.3.tar.xz &&
    o && cf --prefix=/usr && mi
}

# ── 3. Cairo, DRM, LLVM/Clang, SPIR-V, VAAPI, Mesa & Epoxy ──────────────────

ins_cairo() {
    at https://www.cairographics.org/releases/cairo-1.18.4.tar.xz &&
    oa
}

ins_libdrm() {
    at https://dri.freedesktop.org/libdrm/libdrm-2.4.126.tar.xz &&
    oa -Dudev=true -Dvalgrind=disabled
}

ins_llvm_project() {
    at https://github.com/llvm/llvm-project/releases/download/llvmorg-22.1.0/llvm-project-22.1.0.src.tar.xz &&
    o &&
    grep -rl '#!.*python$' | xargs -r sed -i '1s/python$/python3/' &&
    sed 's/utility/tool/' -i llvm/utils/FileCheck/CMakeLists.txt &&
    mkdir -pv llvm/build &&
    cd llvm/build &&
    CC=gcc CXX=g++ \
    cmake -G Ninja \
        -D CMAKE_INSTALL_PREFIX=/usr \
        -D CMAKE_SKIP_INSTALL_RPATH=ON \
        -D CMAKE_BUILD_TYPE=Release \
        -D LLVM_ENABLE_FFI=ON \
        -D LLVM_BUILD_LLVM_DYLIB=ON \
        -D LLVM_LINK_LLVM_DYLIB=ON \
        -D LLVM_ENABLE_RTTI=ON \
        -D LLVM_TARGETS_TO_BUILD="X86;AMDGPU;SPIRV" \
        -D LLVM_ENABLE_PROJECTS="clang" \
        -D LLVM_ENABLE_RUNTIMES="compiler-rt" \
        -D LLVM_BINUTILS_INCDIR=/usr/include \
        -D LLVM_INCLUDE_BENCHMARKS=OFF \
        -D CLANG_DEFAULT_PIE_ON_LINUX=ON \
        -D CLANG_CONFIG_FILE_SYSTEM_DIR=/etc/clang \
        -W no-dev .. &&
    ninja -j"$jobs" &&
    ninja install
}

ins_spirv_headers() {
    at https://github.com/KhronosGroup/SPIRV-Headers/archive/vulkan-sdk-1.4.350.0/SPIRV-Headers-vulkan-sdk-1.4.350.0.tar.gz &&
    cm
}

ins_spirv_tools() {
    at https://github.com/KhronosGroup/SPIRV-Tools/archive/vulkan-sdk-1.4.350.0/SPIRV-Tools-vulkan-sdk-1.4.350.0.tar.gz &&
    cm \
        -D SPIRV_WERROR=OFF \
        -D BUILD_SHARED_LIBS=ON \
        -D SPIRV_TOOLS_BUILD_STATIC=OFF \
        -D SPIRV-Headers_SOURCE_DIR=/usr
}

ins_spirv_translator() {
    at https://github.com/KhronosGroup/SPIRV-LLVM-Translator/archive/v22.1.2/SPIRV-LLVM-Translator-22.1.2.tar.gz &&
    cm \
        -D BUILD_SHARED_LIBS=ON \
        -D CMAKE_SKIP_INSTALL_RPATH=ON \
        -D LLVM_EXTERNAL_SPIRV_HEADERS_SOURCE_DIR=/usr
}

ins_glslang() {
    at https://github.com/KhronosGroup/glslang/archive/16.0.0/glslang-16.0.0.tar.gz &&
    cm \
        -D ALLOW_EXTERNAL_SPIRV_TOOLS=ON \
        -D BUILD_SHARED_LIBS=ON \
        -D GLSLANG_TESTS=OFF
}

ins_libclc() {
    at https://github.com/llvm/llvm-project/releases/download/llvmorg-22.1.0/llvm-project-22.1.0.src.tar.xz &&
    o &&
    mkdir -pv libclc/build &&
    cd libclc/build &&
    cmake -G Ninja -D CMAKE_INSTALL_PREFIX=/usr -D CMAKE_BUILD_TYPE=Release .. &&
    ninja -j"$jobs" &&
    ninja install
}

ins_libvdpau() {
    at https://gitlab.freedesktop.org/vdpau/libvdpau/-/archive/1.5/libvdpau-1.5.tar.bz2 &&
    oa
}

ins_libva() {
    at https://github.com/intel/libva/releases/download/2.23.0/libva-2.23.0.tar.bz2 &&
    oa
}

ins_libva_utils() {
    at https://github.com/intel/libva-utils/releases/download/2.23.0/libva-utils-2.23.0.tar.bz2 &&
    oa
}

ins_libglvnd() {
    at https://gitlab.freedesktop.org/glvnd/libglvnd/-/archive/v1.7.0/libglvnd-v1.7.0.tar.gz &&
    oa
}

ins_mesa() {
    export CURL_CA_BUNDLE=/etc/ssl/certs/ca-certificates.crt
    at https://mesa.freedesktop.org/archive/mesa-26.0.7.tar.xz &&
    oa \
        -D platforms=x11 \
        -D gallium-drivers=r600,softpipe,radeonsi,iris,virgl \
        -D gallium-va=enabled \
        -D vulkan-drivers=amd,swrast,intel_hasvk \
        -D glvnd=enabled \
        -D glx=dri \
        -D video-codecs=all \
        -D egl-native-platform=x11 \
        -D egl=enabled \
        -D gbm=enabled \
        -D libunwind=disabled
}

ins_libepoxy() {
    at https://download.gnome.org/sources/libepoxy/1.5/libepoxy-1.5.10.tar.xz &&
    oa
}

# ── 4. Xorg utilities, cursors, fonts, XKB & Xorg server ─────────────────────

ins_iceauth()     { xapp 1.0.10; }
ins_mkfontscale() { xapp 1.2.3; }
ins_sessreg()     { cf_mes_all="--prefix=/usr" xapp 1.1.4; }
ins_setxkbmap()   { xapp 1.3.4; }
ins_smproxy()     { xapp 1.0.8; }
ins_xauth()       { xapp 1.1.4; }
ins_xcmsdb()      { xapp 1.0.7; }
ins_xcursorgen()  { xapp 1.0.9; }
ins_xdpyinfo()    { xapp 1.4.0; }
ins_xdriinfo()    { xapp 1.0.8; }
ins_xev()         { xapp 1.2.6; }
ins_xgamma()      { xapp 1.0.8; }
ins_xhost()       { xapp 1.0.10; }
ins_xinput()      { xapp 1.6.4; }
ins_xkbcomp()     { xapp 1.4.7; }
ins_xkbevd()      { xapp 1.1.6; }
ins_xkbutils()    { xapp 1.0.6; }
ins_xkill()       { xapp 1.0.6; }
ins_xlsatoms()    { xapp 1.1.4; }
ins_xlsclients()  { xapp 1.1.5; }
ins_xmessage()    { xapp 1.0.7; }
ins_xmodmap()     { xapp 1.0.11; }
ins_xpr()         { xapp 1.2.0; }
ins_xprop()       { xapp 1.2.8; }
ins_xrandr()      { xapp 1.5.3; }
ins_xrdb()        { xapp 1.2.2; }
ins_xrefresh()    { xapp 1.1.0; }
ins_xset()        { xapp 1.2.5; }
ins_xsetroot()    { xapp 1.1.3; }
ins_xvinfo()      { xapp 1.1.5; }
ins_xwd()         { xapp 1.0.9; }
ins_xwininfo()    { xapp 1.1.6; }
ins_xwud()        { xapp 1.0.7; }

ins_luit() {
    at https://invisible-mirror.net/archives/luit/luit-20240910.tgz && oa
}

ins_xcursor_themes() {
    project="xcursor-themes"
    at https://www.x.org/pub/individual/data/xcursor-themes-1.0.7.tar.xz && oa --prefix=/usr
}

ins_font_util()               { project="font-util";               xfont 1.4.1; }
ins_encodings()               { project="encodings";               xfont 1.1.0; }
ins_font_alias()              { project="font-alias";              xfont 1.0.5; }
ins_font_adobe_utopia_type1() { project="font-adobe-utopia-type1"; xfont 1.0.5; }
ins_font_bh_ttf()             { project="font-bh-ttf";             xfont 1.0.4; }
ins_font_bh_type1()           { project="font-bh-type1";           xfont 1.0.4; }
ins_font_ibm_type1()          { project="font-ibm-type1";          xfont 1.0.4; }
ins_font_misc_ethiopic()      { project="font-misc-ethiopic";      xfont 1.0.5; }
ins_font_xfree86_type1()      { project="font-xfree86-type1";      xfont 1.0.5; }

ins_xkeyboard_config() {
    at https://www.x.org/pub/individual/data/xkeyboard-config/xkeyboard-config-2.45.tar.xz && oa
}

ins_libxkbcommon() {
    at https://github.com/lfs-book/libxkbcommon/archive/v1.12.1/libxkbcommon-1.12.1.tar.gz &&
    oa -Denable-wayland=false
}

ins_libinput() {
    at https://gitlab.freedesktop.org/libinput/libinput/-/archive/1.29.0/libinput-1.29.0.tar.gz &&
    oa -Ddocumentation=false -Dtests=false -Ddebug-gui=false -Dlibwacom=false -Dudev-dir=/usr/lib/udev
}

ins_xorg_server() {
    at https://www.x.org/pub/individual/xserver/xorg-server-21.1.18.tar.xz &&
    oa \
        --localstatedir=/var \
        -Dglamor=true \
        -Ddri3=true \
        -Dudev=true \
        -Ddtrace=false \
        -Dxkb_output_dir=/var/lib/xkb
}

ins_xf86_video_fbdev() {
    at https://www.x.org/pub/individual/driver/xf86-video-fbdev-0.5.0.tar.bz2 && oa
}

ins_xf86_input_libinput() {
    at https://www.x.org/archive/individual/driver/xf86-input-libinput-1.4.0.tar.xz && oa
}

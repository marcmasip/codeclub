# Media: Audio stack (ALSA + PulseAudio), codecs, FFmpeg & SDL (x86_64)

# ── Audio (ALSA & PulseAudio) ────────────────────────────────────────────────

ins_alsa_lib() {
    at https://www.alsa-project.org/files/pub/lib/alsa-lib-1.2.15.3.tar.bz2 &&
    oa
}

ins_alsa_conf() {
    at https://www.alsa-project.org/files/pub/lib/alsa-ucm-conf-1.2.15.3.tar.bz2 &&
    o &&
    mkdir -p /usr/share/alsa &&
    cp -a ucm ucm2 /usr/share/alsa/
}

ins_alsa_utils() {
    at https://www.alsa-project.org/files/pub/utils/alsa-utils-1.2.15.2.tar.bz2 &&
    oa --disable-alsaconf \
        --disable-bat \
        --disable-xmlto \
        --with-curses=ncursesw
}

ins_alsa_tools() {
    at https://www.alsa-project.org/files/pub/tools/alsa-tools-1.2.15.tar.bz2 &&
    oa
}

ins_flac() {
    at https://github.com/xiph/flac/releases/download/1.5.0/flac-1.5.0.tar.xz &&
    oa --sysconfdir=/etc --localstatedir=/var --disable-static --disable-thorough-tests
}

ins_libsndfile() {
    at https://github.com/libsndfile/libsndfile/releases/download/1.2.2/libsndfile-1.2.2.tar.xz &&
    o &&
    sed '/typedef enum/,/bool ;/d' -i src/ALAC/alac_{en,de}coder.c &&
    ca --prefix=/usr --disable-static
}

ins_pulseaudio() {
    at https://www.freedesktop.org/software/pulseaudio/releases/pulseaudio-17.0.tar.xz &&
    oa \
        -D database=gdbm \
        -D doxygen=false \
        -D bluez5=disabled \
        -D tests=false
}

# ── Audio & Video codecs ─────────────────────────────────────────────────────

ins_libogg() {
    at https://downloads.xiph.org/releases/ogg/libogg-1.3.6.tar.xz &&
    oa --disable-static
}

ins_libvorbis() {
    at https://downloads.xiph.org/releases/vorbis/libvorbis-1.3.7.tar.xz &&
    oa --disable-static
}

ins_opus() {
    at https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz &&
    oa --disable-static
}

ins_lame() {
    at https://downloads.sourceforge.net/lame/lame-3.100.tar.gz &&
    oa --enable-mp3rtp --disable-static
}

ins_fdk_aac() {
    at https://downloads.sourceforge.net/opencore-amr/fdk-aac-2.0.3.tar.gz &&
    oa --disable-static
}

ins_libaom() {
    at https://storage.googleapis.com/aom-releases/libaom-3.13.3.tar.gz &&
    cm -D BUILD_SHARED_LIBS=1 -D ENABLE_DOCS=no
}

ins_dav1d() {
    at https://code.videolan.org/videolan/dav1d/-/archive/1.5.3/dav1d-1.5.3.tar.gz &&
    oa
}

ins_libvpx() {
    at https://github.com/webmproject/libvpx/archive/refs/tags/v1.16.0.tar.gz 1.16.0 tar.gz &&
    o && wbd &&
    ca --prefix=/usr --enable-shared --disable-static --as=yasm
}

ins_x264() {
    at https://anduin.linuxfromscratch.org/BLFS/x264/x264-20250815.tar.xz &&
    oa --enable-shared --disable-cli
}

ins_x265() {
    at https://bitbucket.org/multicoreware/x265_git/downloads/x265_4.2.tar.gz 4.2 tar.gz x265_4.2 &&
    o && wbd && bd &&
    cmake -D CMAKE_INSTALL_PREFIX=/usr -D GIT_ARCHETYPE=1 -W no-dev "$sdir/$at_name/source" &&
    make -j"$jobs" &&
    make install &&
    rm -vf /usr/lib/libx265.a
}

ins_libass() {
    at https://github.com/libass/libass/releases/download/0.17.4/libass-0.17.4.tar.xz &&
    oa --disable-static
}

ins_ffmpeg() {
    at https://ffmpeg.org/releases/ffmpeg-8.1.tar.xz &&
    oa \
        --disable-static \
        --enable-shared \
        --enable-gpl \
        --enable-version3 \
        --enable-nonfree \
        --disable-debug \
        --enable-libaom \
        --enable-libass \
        --enable-libfdk-aac \
        --enable-libfreetype \
        --enable-libmp3lame \
        --enable-libopus \
        --enable-libvorbis \
        --enable-libvpx \
        --enable-libx264 \
        --enable-libx265 \
        --enable-openssl \
        --enable-ffmpeg \
        --ignore-tests=enhanced-flv-av1 \
        --enable-vaapi \
        --enable-vdpau \
        --enable-libdrm \
        --enable-libdav1d
}

# ── Multimedia & game libraries ──────────────────────────────────────────────

ins_sdl2() {
    at https://www.libsdl.org/release/SDL2-2.32.4.tar.gz &&
    oa --disable-static
}

ins_sdl3() {
    at https://www.libsdl.org/release/SDL3-3.4.20.tar.gz 3.4.20 tar.gz SDL3-3.4.20 &&
    cm
}

ins_imlib2() {
    at https://downloads.sourceforge.net/enlightenment/imlib2-1.12.6.tar.xz &&
    oa --disable-static
}

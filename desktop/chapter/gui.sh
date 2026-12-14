# GUI: Milestone 5 — GTK3/XFCE libraries, JWM desktop & everyday apps (x86_64, pure X11)
# Ejecutar tras `xorg` (y opcionalmente `media`):
#   CLUB_AUTO=1 ./install.sh gui once safe

# ── Libraries (GLib, GTK3, icon/MIME themes & XFCE support) ──────────────────

ins_glib() {
    at https://download.gnome.org/sources/glib/2.86/glib-2.86.1.tar.xz &&
    oa -Dglib_debug=disabled -Dsysprof=disabled
}

ins_gobject_introspection() {
    at https://download.gnome.org/sources/gobject-introspection/1.86/gobject-introspection-1.86.0.tar.xz &&
    oa -Dtests=false
}

ins_fribidi() {
    at https://github.com/fribidi/fribidi/releases/download/v1.0.16/fribidi-1.0.16.tar.xz &&
    oa
}

ins_pango() {
    at https://download.gnome.org/sources/pango/1.57/pango-1.57.0.tar.xz &&
    oa --wrap-mode=nofallback -Dintrospection=enabled
}

ins_shared_mime_info() {
    at https://gitlab.freedesktop.org/xdg/shared-mime-info/-/archive/2.4/shared-mime-info-2.4.tar.gz &&
    oa -Dupdate-mimedb=true
}

ins_gdk_pixbuf() {
    at https://download.gnome.org/sources/gdk-pixbuf/2.44/gdk-pixbuf-2.44.2.tar.xz &&
    oa -Dman=false -Dothers=enabled --wrap-mode=nofallback -Dglycin=disabled
}

ins_at_spi2_core() {
    at https://download.gnome.org/sources/at-spi2-core/2.58/at-spi2-core-2.58.1.tar.xz &&
    oa -Dgtk2_atk_adaptor=false -Dsystemd_user_dir=/tmp
}

ins_gtk() {
    at https://download.gnome.org/sources/gtk/3.24/gtk-3.24.51.tar.xz &&
    oa -Dman=false -Dbroadway_backend=true -Dwayland_backend=false
}

ins_gsettings_desktop_schemas() {
    at https://download.gnome.org/sources/gsettings-desktop-schemas/50/gsettings-desktop-schemas-50.1.tar.xz &&
    o && bd &&
    sed -i -r 's:"(/system):"/org/gnome\1:g' schemas/*.in &&
    msc && mo && mi
}

ins_hicolor_icon_theme() {
    at https://icon-theme.freedesktop.org/releases/hicolor-icon-theme-0.17.tar.xz &&
    o && cf --prefix=/usr && mi && di
}

ins_xfconf() {
    at https://archive.xfce.org/src/xfce/xfconf/4.20/xfconf-4.20.0.tar.bz2 &&
    oa --sysconfdir=/etc --localstatedir=/var --disable-static
}

ins_libxfce4util() {
    at https://archive.xfce.org/src/xfce/libxfce4util/4.20/libxfce4util-4.20.1.tar.bz2 &&
    oa --sysconfdir=/etc --localstatedir=/var --disable-static
}

ins_libxfce4ui() {
    at https://archive.xfce.org/src/xfce/libxfce4ui/4.20/libxfce4ui-4.20.2.tar.bz2 &&
    oa --sysconfdir=/etc --localstatedir=/var --disable-static
}

ins_exo() {
    at https://archive.xfce.org/src/xfce/exo/4.20/exo-4.20.0.tar.bz2 &&
    oa --sysconfdir=/etc --localstatedir=/var --disable-static
}

ins_tumbler() {
    at https://archive.xfce.org/src/xfce/tumbler/4.20/tumbler-4.20.1.tar.bz2 &&
    oa --sysconfdir=/etc --disable-static
}

# ── Programs (WM, compositor, terminal, file manager & editors) ──────────────

ins_jwm() {
    at https://github.com/joewing/jwm/releases/download/v2.4.6/jwm-2.4.6.tar.xz &&
    oa --sysconfdir=/etc --localstatedir=/var --disable-static
}

ins_picom() {
    at https://github.com/yshui/picom/archive/refs/tags/v13.tar.gz 13 &&
    oa
}

ins_xclip() {
    at https://github.com/astrand/xclip/archive/refs/tags/0.13.tar.gz 0.13 tar.gz &&
    oa
}

ins_xdotool() {
    at https://github.com/jordansissel/xdotool/releases/download/v3.20211022.1/xdotool-3.20211022.1.tar.gz &&
    mk PREFIX=/usr
}

ins_wmctrl() {
    at https://sites.google.com/site/tstyblo/wmctrl/wmctrl-1.07.tar.gz &&
    oa
}

ins_conky() {
    at https://github.com/brndnmtthws/conky/archive/refs/tags/v1.22.3.tar.gz 1.22.3 tar.gz conky-1.22.3 &&
    o && bd &&
    sed -i \
        -e 's/LUA_GCSETPAUSE/LUA_GCPPAUSE/g' \
        -e 's/LUA_GCSETSTEPMUL/LUA_GCPSTEPMUL/g' \
        src/lua/luamm.hh &&
    cmc && mo && mi
}

ins_xterm() {
    ato https://invisible-mirror.net/archives/xterm/xterm-401.tgz &&
    sed -i '/v0/{n;s/new:/new:kb=^?:/}' termcap &&
    printf '\tkbs=\\177,\n' >> terminfo &&
    TERMINFO=/usr/share/terminfo \
    ca --prefix=/usr --with-app-defaults=/etc/X11/app-defaults &&
    mkdir -pv /usr/share/applications &&
    cp -v *.desktop /usr/share/applications/
}

ins_club_xterm() {
    at_desc "Lightweight GPU-accelerated X11 terminal (EGL/GLES3, baked .catlas, shared VRAM daemon)"
    at_local club-xterm 0.2.0 &&
    o && make clean && cf_mode="make" && mo PREFIX=/usr && mi PREFIX=/usr
}

ins_thunar() {
    at https://archive.xfce.org/src/xfce/thunar/4.20/thunar-4.20.8.tar.bz2 &&
    oa --sysconfdir=/etc --localstatedir=/var --disable-static
}

ins_thunar_archive_plugin() {
    at https://github.com/xfce-mirror/thunar-archive-plugin/archive/refs/tags/thunar-archive-plugin-0.6.0.tar.gz 0.6.0 tar.gz thunar-archive-plugin-thunar-archive-plugin-0.6.0 &&
    oa
}

ins_geany() {
    at https://download.geany.org/geany-2.1.tar.gz &&
    oa
}

ins_yad() {
    at https://github.com/v1cont/yad/archive/refs/tags/v14.2.tar.gz 14.2 tar.gz &&
    o && autoreconf -ivf && ca
}

ins_ImageMagick() {
    at https://github.com/ImageMagick/ImageMagick/archive/refs/tags/7.1.2-25.tar.gz 7.1.2-25 tar.gz &&
    oa --enable-hdri --with-modules --with-perl --disable-static
}

# HW: Hardware & machine-specific recipes (pick on demand, not meant for blind `once`)
# Ejemplos por máquina:
#   MacBook EFI/WiFi: grub efivar efibootmgr libnl iw wpa_supplicant lm_sensors mbpfan powertop xf86_video_intel xf86_input_synaptics
#   BIOS clásico:     syslinux

# ── Bootloaders (BIOS / UEFI) ────────────────────────────────────────────────

ins_syslinux() {
    at_desc "Telling your BIOS how to actually start the OS"
    at https://www.kernel.org/pub/linux/utils/boot/syslinux/Testing/6.04/syslinux-6.04-pre1.tar.gz 6.04-pre1 tar.gz &&
    o && bd && make bios install
}

ins_grub() {
    at_desc "The bouncer at the club of operating systems"
    at_gnu grub 2.12 &&
    o && bd &&
    echo depends bli part_gpt > grub-core/extra_deps.lst &&
    c17 ca --prefix=/usr --sysconfdir=/etc \
        --disable-efiemu \
        --with-platform=efi \
        --target=x86_64 \
        --disable-werror
}

ins_efivar() {
    at_desc "Poking your motherboard in its NVRAM"
    at https://github.com/rhboot/efivar/archive/39/efivar-39.tar.gz &&
    o && bd &&
    mo ENABLE_DOCS=0 &&
    mi ENABLE_DOCS=0 LIBDIR=/usr/lib
}

ins_efibootmgr() {
    at_desc "Reordering boot priorities so Windows doesn't win"
    at https://github.com/rhboot/efibootmgr/archive/18/efibootmgr-18.tar.gz &&
    o && bd &&
    mo EFIDIR=LFS EFI_LOADER=grubx64.efi &&
    mi EFIDIR=LFS
}

# ── WiFi (libnl + iw + wpa_supplicant) ───────────────────────────────────────

ins_libnl() {
    at https://github.com/thom311/libnl/releases/download/libnl3_12_0/libnl-3.12.0.tar.gz &&
    oa --sysconfdir=/etc --disable-static
}

ins_iw() {
    at https://www.kernel.org/pub/software/network/iw/iw-6.17.tar.xz &&
    o &&
    sed -i "/INSTALL.*gz/s/.gz//" Makefile &&
    mo && mi
}

ins_wpa_supplicant() {
    at https://w1.fi/releases/wpa_supplicant-2.11.tar.gz &&
    o &&
    cat > wpa_supplicant/.config << "EOF"
CONFIG_BACKEND=file
CONFIG_CTRL_IFACE=y
CONFIG_DEBUG_FILE=y
CONFIG_DEBUG_SYSLOG=y
CONFIG_DEBUG_SYSLOG_FACILITY=LOG_DAEMON
CONFIG_DRIVER_NL80211=y
CONFIG_DRIVER_WEXT=y
CONFIG_DRIVER_WIRED=y
CONFIG_EAP_GTC=y
CONFIG_EAP_LEAP=y
CONFIG_EAP_MD5=y
CONFIG_EAP_MSCHAPV2=y
CONFIG_EAP_OTP=y
CONFIG_EAP_PEAP=y
CONFIG_EAP_TLS=y
CONFIG_EAP_TTLS=y
CONFIG_IEEE8021X_EAPOL=y
CONFIG_IPV6=y
CONFIG_LIBNL32=y
CONFIG_PEERKEY=y
CONFIG_PKCS12=y
CONFIG_READLINE=y
CONFIG_SMARTCARD=y
CONFIG_WPS=y
CFLAGS += -I/usr/include/libnl3
EOF
    cd wpa_supplicant &&
    make -j"$jobs" BINDIR=/usr/sbin LIBDIR=/usr/lib &&
    install -v -m755 wpa_{cli,passphrase,supplicant} /usr/sbin/
}

# ── Sensors, thermal/power & Xorg hardware drivers ───────────────────────────

ins_lm_sensors() {
    at_desc "Telling you exactly how close your CPU is to melting"
    at https://github.com/lm-sensors/lm-sensors/archive/refs/tags/V3-6-2.tar.gz 3-6-2 tar.gz lm-sensors &&
    mk PREFIX=/usr
}

ins_mbpfan() {
    at https://github.com/linux-on-mac/mbpfan/archive/refs/tags/v2.4.0.tar.gz 2.4.0 tar.gz &&
    mk PREFIX=/usr
}

ins_powertop() {
    at https://github.com/fenrus75/powertop/archive/refs/tags/v2.16-rc2.tar.gz 2.16-rc2 &&
    oa
}

ins_xf86_video_intel() {
    at https://anduin.linuxfromscratch.org/BLFS/xf86-video-intel/xf86-video-intel-20210222.tar.xz &&
    oa -Dvalgrind=false -Dkms=true -Dums=false -Dxvmc=false
}

ins_xf86_input_evdev() {
    at https://www.x.org/pub/individual/driver/xf86-input-evdev-2.11.0.tar.xz && oa
}

ins_xf86_input_synaptics() {
    at https://www.x.org/pub/individual/driver/xf86-input-synaptics-1.10.0.tar.xz && oa
}

# ── Smartcards & kernel tracing ──────────────────────────────────────────────

ins_pcsc() {
    at https://github.com/LudovicRousseau/PCSC/archive/refs/tags/2.4.1.tar.gz 2.4.1 tar.gz PCSC-2.4.1 &&
    oa -Dlibsystemd=false
}

ins_libccid() {
    at https://github.com/LudovicRousseau/CCID/archive/refs/tags/1.7.1.tar.gz 1.7.1 tar.gz CCID-1.7.1 &&
    oa
}

ins_libtraceevent() {
    at https://git.kernel.org/pub/scm/libs/libtrace/libtraceevent.git/snapshot/libtraceevent-1.9.0.tar.gz &&
    oa
}

ins_libtracefs() {
    at https://git.kernel.org/pub/scm/libs/libtrace/libtracefs.git/snapshot/libtracefs-1.8.3.tar.gz &&
    oa
}

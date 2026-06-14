

ins_inetutils(){
    # Utilidades de red como telnet, ftp, etc.
    # Deshabilitamos los servidores y herramientas obsoletas o inseguras.
    at_gnu 2.6 &&\
    LIBS="-lncursesw" oa --prefix=/usr --disable-logger --disable-whois --disable-rcp \
       --disable-rexec --disable-rlogin --disable-rsh --disable-servers
    return $?
}

ins_dhcpcd(){
	at "https://github.com/NetworkConfiguration/dhcpcd/releases/download/v10.0.8/dhcpcd-10.0.8.tar.xz" && \
	$r      --sysconfdir=/etc            \
            --libexecdir=/usr/lib/dhcpcd \
            --dbdir=/var/lib/dhcpcd      \
            --runstatedir=/run           \
            --disable-privsep
	return $?
}
ins_ntp(){
	at "https://www.eecis.udel.edu/~ntp/ntp_spool/ntp4/ntp-4.2/ntp-4.2.8p18.tar.gz" && \
	o && sed -e "s;pthread_detach(NULL);pthread_detach(0);" \
    -i configure \
       sntp/configure && ca --prefix=/usr --bindir=/usr/sbin \
            --sysconfdir=/etc  \
            --enable-linuxcaps \
            --with-lineeditlibs=readline 
	return $?
}
ins_chrony(){
	at https://chrony-project.org/releases/chrony-4.8.tar.gz
	return oa
}

ins_wpa_supplicant(){
	
	at https://w1.fi/releases/wpa_supplicant-2.11.tar.gz && o &&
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
	make BINDIR=/usr/sbin LIBDIR=/usr/lib &&
	install -v -m755 wpa_{cli,passphrase,supplicant} /usr/sbin/ 
}

ins_openssl(){
    # La librería criptográfica por excelencia. Su compilación no es estándar.
    # Se configura para 64 bits y luego para 32 bits (linux-x86).
    at https://www.openssl.org/source/openssl-3.5.2.tar.gz && o && bd &&\
    ./config --prefix=/usr --openssldir=/etc/ssl --libdir=lib shared zlib-dynamic &&\
    mo && mi &&\
    make clean &&\
    ./config --prefix=/usr --openssldir=/etc/ssl --libdir=lib32 shared zlib-dynamic linux-x86 &&\
    mo && make DESTDIR=$PWD/DESTDIR install &&\
    cp -Rv DESTDIR/usr/lib32/* /usr/lib32 && rm -rf DESTDIR
    return $?
}
ins_openssh(){
	at "https://ftp.openbsd.org/pub/OpenBSD/OpenSSH/portable/openssh-10.0p1.tar.gz" &&\
	$r --sysconfdir=/etc/ssh                    \
            --with-privsep-path=/var/lib/sshd        \
            --with-default-path=/usr/bin             \
            --with-superuser-path=/usr/sbin:/usr/bin \
            --with-pid-dir=/run 
	
	return $?
}

ins_iproute2(){
	at https://mirrors.edge.kernel.org/pub/linux/utils/net/iproute2/iproute2-7.0.0.tar.xz && oa
}


ins_wget(){
	at gnu 1.24.5 &&\
	$r --with-gnu-ld --sysconfdir=/etc --with-ssl=openssl
	return $?
}
ins_curl(){
	at https://curl.se/download/curl-8.16.0.tar.xz &&\
	$r --disable-static --with-openssl  --with-ca-path=/etc/ssl/certs --with-ca=/etc/ssl/certs
	
	return $?	
}
ins_iw(){
	 at https://www.kernel.org/pub/software/network/iw/iw-6.17.tar.xz && o &&
	 sed -i "/INSTALL.*gz/s/.gz//" Makefile &&
	 mo && mi
}


ins_nftables(){
	at https://www.netfilter.org/projects/nftables/files/nftables-1.1.6.tar.xz && $r
	return $?
}

ins_iptables(){
	at https://www.netfilter.org/projects/iptables/files/iptables-1.8.12.tar.xz &&\
	$r --enable-libipq
	return $?
}	
	
ins_bridge_utils(){
	at "https://www.kernel.org/pub/linux/utils/net/bridge-utils/bridge-utils-1.7.1.tar.xz" &&\
		o && bd && autoconf && ca --prefix=/usr
	return $?
}



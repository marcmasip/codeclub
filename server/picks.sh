# codeclub server component picks (single flat registry, consumed by server/build.sh)
# Every function pick_<name>() selects ELF binaries, libraries and configs into $odir.

# Helper: pick binary only if present in $sysroot (optional tools)
_pick_opt_bin() {
    local item
    for item in "$@"; do
        if _pick_resolve_bin "$item" >/dev/null 2>&1; then
            pick_bin "$item"
        fi
    done
}

_pick_opt_sbin() {
    local item
    for item in "$@"; do
        if _pick_resolve_bin "$item" >/dev/null 2>&1; then
            pick_sbin "$item"
        fi
    done
}

# ── Base, NSS, /etc (Capa 0 + server overrides) & PR-200 init ────────────────

pick_layout() {
    binpick_init_layout "$odir"
}

pick_nss() {
    pick_lib "libnss_files.so*" "libnss_dns.so*" "libresolv.so*" "libgcc_s.so*"
}

pick_etc_base() {
    local base_etc="$ldir/etc/base"
    [[ -d "$base_etc" ]] || say_e "Faltan plantillas base de /etc" "$base_etc"

    mkdir -p "$odir/etc/ssl/certs"

    local f
    for f in passwd group nsswitch.conf hosts resolv.conf ld.so.conf shells profile os-release; do
        install -m 644 "$base_etc/$f" "$odir/etc/$f"
    done
    for f in shadow gshadow; do
        install -m 600 "$base_etc/$f" "$odir/etc/$f"
    done

    # Server usa BusyBox ash (/bin/sh), no bash
    sed -i 's|^root:\([^:]*:[^:]*:[^:]*:[^:]*:[^:]*:\).*|root:\1/bin/sh|' "$odir/etc/passwd"

    # Tablas IANA y RPC desde $sysroot (si existen)
    local root
    root="$(_pick_root)"
    for f in services protocols rpc; do
        [[ -f "${root}/etc/$f" ]] && install -m 644 "${root}/etc/$f" "$odir/etc/$f"
    done

    # Override sysctl de servidor
    pick_etc sysctl.conf

    # Certificados TLS (rutas estándar OpenSSL/curl/git/docker)
    if [[ -f "$ldir/etc/ssl/bundle.crt" ]]; then
        install -m 644 "$ldir/etc/ssl/bundle.crt" "$odir/etc/ssl/certs/ca-certificates.crt"
        ln -sf ca-certificates.crt "$odir/etc/ssl/certs/bundle.crt"
        ln -sf certs/ca-certificates.crt "$odir/etc/ssl/cert.pem"
        say "pick ssl" "🔒" "ca-certificates.crt + cert.pem"
    fi
}

pick_init() {
    pick_etc club
    mkdir -p "$odir/etc/club/svc" "$odir/etc/club/local" "$odir/etc/crontabs" \
        "$odir/var/club/error" "$odir/var/log/club"

    ln -sf /etc/club/init "$odir/usr/sbin/init"
    ln -sf /etc/club/club "$odir/usr/sbin/club"

    # Activa servicios base de servidor (personalizable con CLUB_SERVER_SVCS)
    local svcs="${CLUB_SERVER_SVCS:-05_syslogd.sh 10_sshd.sh 20_dockerd.sh 35_crond.sh 90_tty1.sh}"
    local s
    for s in $svcs; do
        [[ -e "$odir/etc/club/svc/$s" || -L "$odir/etc/club/svc/$s" ]] ||
            ln -s "../svc-avail/$s" "$odir/etc/club/svc/$s"
    done

    # Diagnóstico unificado club-diag (compilado en desktop/boot para la misma ABI lvl)
    if _pick_resolve_bin club-diag >/dev/null 2>&1; then
        pick_bin_to usr/bin club-diag
    else
        say_warn "club-diag no encontrado en sysroot" "instala 'boot club_diag' en desktop"
    fi

    # Crontab base de servidor: logrotate horario + telemetría cada 5 min + backup ZFS diario (03:30)
    if [[ ! -f "$odir/etc/crontabs/root" ]]; then
        printf '# codeclub server crontab\n0 * * * * /etc/club/tasks/logrotate.sh start >/dev/null 2>&1\n*/5 * * * * /etc/club/tasks/metrics.sh start >/dev/null 2>&1\n30 3 * * * /etc/club/tasks/backup.sh start >/dev/null 2>&1\n' \
            > "$odir/etc/crontabs/root"
    fi
}

# ── Red, hora, SSH, firewall & rsync ─────────────────────────────────────────

pick_net() {
    pick_sbin ip dhcpcd
    _pick_opt_sbin chronyd
    _pick_opt_bin chronyc
}

pick_ssh() {
    pick_sbin sshd
    pick_bin ssh ssh-keygen ssh-agent ssh-add scp sftp
    # OpenSSH 9.8+/10+ requiere los helpers de privilegios/sesión en /usr/libexec
    pick_libexec sshd-session sshd-auth sftp-server
    mkdir -p "$odir/etc/ssh" "$odir/var/lib/sshd" "$odir/var/empty"
    pick_etc sshd.conf
}

pick_iptables() {
    pick_sbin xtables-legacy-multi
    local tool
    for tool in iptables iptables-save iptables-restore ip6tables ip6tables-save ip6tables-restore; do
        [[ -e "$odir/usr/sbin/$tool" || -L "$odir/usr/sbin/$tool" ]] ||
            ln -s xtables-legacy-multi "$odir/usr/sbin/$tool"
    done
    _pick_opt_sbin xtables-nft-multi nft
}

pick_rsync() {
    pick_bin rsync
}

# ── Almacenamiento, ZFS y soporte A/B (slot.sh) ──────────────────────────────

pick_disk() {
    pick_sbin e2fsck mke2fs resize2fs tune2fs fdisk blkid findfs pivot_root
    pick_bin lsblk mount umount mountpoint
    [[ -e "$odir/usr/sbin/mkfs.ext4" || -L "$odir/usr/sbin/mkfs.ext4" ]] ||
        ln -s mke2fs "$odir/usr/sbin/mkfs.ext4"
}

pick_zfs() {
    pick_sbin zfs zpool zed
    pick_bin fsck.zfs zdb zgenhostid zstream
    _pick_opt_bin zhack zinject zfs_ids_to_path
}

pick_modules() {
    local msrc="${CLUB_MODULES_DIR:-$bdir/linux-club-server/dist/lib/modules}"
    if [[ ! -d "$msrc" ]]; then
        say_warn "Directorio de módulos de kernel no encontrado" "$msrc (define CLUB_MODULES_DIR)"
        return 0
    fi
    say "pick modules" "🧩" "$msrc -> $odir/usr/lib/modules"
    mkdir -p "$odir/usr/lib/modules"
    cp -a "$msrc/." "$odir/usr/lib/modules/"
}

# ── Contenedores & runtime ───────────────────────────────────────────────────

pick_docker() {
    pick_bin docker
    pick_sbin dockerd containerd containerd-shim-runc-v2 ctr runc docker-proxy docker-init
    pick_etc docker
}

pick_git() {
    pick_bin git git-receive-pack git-upload-pack git-upload-archive git-shell
    # Soporte clone/pull HTTPS si está compilado en sysroot
    local root
    root="$(_pick_root)"
    if [[ -e "${root}/usr/libexec/git-core/git-remote-https" ]]; then
        pick_libexec /usr/libexec/git-core/git-remote-https
    fi
}

# ── BusyBox (siempre al final: rellena huecos sin pisar binarios dedicados) ──

pick_busybox() {
    pick_bin_to usr/bin busybox

    local bb="$odir/usr/bin/busybox"
    if [[ -x "$bb" ]]; then
        say "Instalando enlaces busybox" "🔗" "$odir/usr/bin (solo huecos)"
        # /bin/sh siempre a busybox ash en Server Edition
        ln -sf busybox "$odir/usr/bin/sh"
        local app
        while IFS= read -r app; do
            [[ -n "$app" && "$app" != "busybox" && "$app" != "sh" ]] || continue
            # No crear enlace si ya existe binario dedicado en usr/bin o usr/sbin
            if [[ -e "$odir/usr/bin/$app" || -L "$odir/usr/bin/$app" ||
                  -e "$odir/usr/sbin/$app" || -L "$odir/usr/sbin/$app" ]]; then
                continue
            fi
            ln -s busybox "$odir/usr/bin/$app"
        done < <("$bb" --list)
    fi
}

# ── Opcionales ───────────────────────────────────────────────────────────────

pick_grub() {
    pick_sbin grub-install grub-mkconfig grub-probe
}

pick_term() {
    pick_bin club-term
}

pick_lazydocker() {
    pick_bin lazydocker
}

pick_php() {
    pick_bin php
}

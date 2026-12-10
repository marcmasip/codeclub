#!/usr/bin/env bash
# codeclub project/package manager

_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
. "$_dir/conf.sh"
. "$clib/show.sh"
[[ -f "$_dir/prune.conf" ]] && . "$_dir/prune.conf"

chapter="${1:-}"
project="${2:-}"
mode="${3:-}"
arg="${4:-}"

cdn="${CLUB_CDN:-https://cdn.azestudio.net/codeclub}"
cdndir="${CLUB_CDNDIR:-/mnt/mech/live/codeclub/release/$lvl/package}"
cdnhost="${CLUB_CDNHOST:-root@club}"

pkg_reg="${CLUB_PKG_REG:-/var/club/pkg}"
etc_share="${CLUB_ETC_SHARE:-/usr/share/etc}"
etc_root="${CLUB_ETC_ROOT:-/etc}"

if [[ -v CLUB_SUDO ]]; then
    SUDO="$CLUB_SUDO"
elif (( EUID == 0 )); then
    SUDO=""
else
    SUDO="sudo"
fi

usage() {
    echo "Uso: $0 <comando | <capitulo> <proyecto|list|fetch|once|all> [modo] [arg]>"
    echo "  Comandos globales:"
    echo "    list                      Lista capítulos en orden de capa ([✅] instalado, [🛠️] develop/)"
    echo "    fetch [cap[:hasta] ...]   Pre-descarga tarballs en \$ldir/tarball (defecto: stage2 core:curl)"
    echo "    pkg [files|remove <pkg>]  Inspecciona o desinstala paquetes registrados en $pkg_reg"
    echo "    etc [pkg|promote <pkg> [f]]  Audita o promueve configs desde $etc_share/<pkg> a $etc_root"
    echo "  Comandos de capítulo (<capitulo> <accion>):"
    echo "    <cap> list                Lista recetas del capítulo (en CHAPTER_ORDER) y su estado"
    echo "    <cap> fetch [hasta]       Pre-descarga tarballs del capítulo (opcionalmente hasta <hasta>)"
    echo "    <cap> once [modo]         Ejecuta en orden solo las recetas pendientes del capítulo"
    echo "    <cap> all  [modo]         Ejecuta en orden todas las recetas del capítulo"
    echo "  Modos de receta (<capitulo> <proyecto> [modo]):"
    echo "    safe (defecto)  Compila en overlayfs, poda, inspecciona ([L]ist/[S]hell) y empaqueta/instala"
    echo "    direct          Compila e instala directo en \$odir y registra stamp (.done o .ver)"
    echo "    unsafe          Compila e instala directamente en \$odir sin registrar stamp"
    echo "    once            Igual que direct, pero salta si ya está instalado/completado"
    echo "    package [ver]   Instala paquete precompilado (local \$pdir o CDN)"
    echo "    dev             Prepara fuentes editables en library/develop/<pkg> (con base git)"
    echo "    patch           Genera library/release/patch/<pkg>.patch desde library/develop/<pkg>"
    echo "    fetch           Solo descarga fuentes en \$ldir/tarball (sin descomprimir)"
    echo "    obtain          Descarga y descomprime fuentes en \$sdir"
    echo "    clean           Limpia \$sdir, \$bdir y capa overlay del proyecto"
    echo "  Vars: CLUB_LVL=$lvl  CLUB_PDIR=$pdir  CLUB_AUTO=0  CLUB_AUTO_ACTION=a"
    echo "        CLUB_PREFER_CDN=0  CLUB_NO_PRUNE=0  CLUB_KEEP_ETC=0  CLUB_NO_DEV=1"
    echo "        CLUB_NO_PATCH=1  CLUB_GIT_FETCH=1  CLUB_JOBS=$jobs"
}

# ── Gestión de paquetes registrados (/var/club/pkg) ──────────────────────────

cmd_pkg() {
    local sub="${1:-list}"
    local target="${2:-}"

    case "$sub" in
        list|"")
            if [[ ! -d "$pkg_reg" ]]; then
                say "Sin paquetes registrados" "📦" "$pkg_reg"
                return 0
            fi
            local vf pname pver pcnt found=0
            for vf in "$pkg_reg"/*.ver; do
                [[ -f "$vf" ]] || continue
                found=1
                pname="$(basename "$vf" .ver)"
                pver="$(cat "$vf" 2>/dev/null || echo '?')"
                pcnt=0
                [[ -f "$pkg_reg/${pname}.files" ]] && pcnt="$(wc -l < "$pkg_reg/${pname}.files" | tr -d ' ')"
                printf "  %-22s %-14s (%s files)\n" "$pname" "$pver" "$pcnt"
            done
            (( found )) || say "Sin paquetes registrados" "📦" "$pkg_reg"
            ;;
        files)
            [[ -n "$target" ]] || say_e "Uso: $0 pkg files <pkg>"
            [[ -f "$pkg_reg/${target}.files" ]] || say_e "No hay manifiesto para" "$target"
            cat "$pkg_reg/${target}.files"
            ;;
        remove|rm)
            [[ -n "$target" ]] || say_e "Uso: $0 pkg remove <pkg>"
            local flist="$pkg_reg/${target}.files"
            [[ -f "$flist" ]] || say_e "No hay manifiesto para desinstalar" "$target"
            local cnt
            cnt="$(wc -l < "$flist" | tr -d ' ')"
            show_confirm "¿Eliminar $target ($cnt ficheros registrados)?" || return 0
            local f has_so=0
            while IFS= read -r f; do
                [[ -n "$f" ]] || continue
                [[ "$f" == *.so* ]] && has_so=1
                if [[ -f "$f" || -L "$f" ]]; then
                    $SUDO rm -f "$f"
                fi
            done < "$flist"
            # Limpiar directorios vacíos que hubieran quedado bajo rutas de usuario
            tac "$flist" | xargs -r -n1 dirname | sort -u | while IFS= read -r d; do
                [[ "$d" == "/" || "$d" == "/usr" || "$d" == "/usr/bin" || "$d" == "/usr/lib" || "$d" == "/etc" ]] && continue
                $SUDO rmdir -p "$d" 2>/dev/null || true
            done
            $SUDO rm -f "$pkg_reg/${target}.files" "$pkg_reg/${target}.ver"
            (( has_so )) && $SUDO ldconfig 2>/dev/null || true
            say_ok "Paquete eliminado" "$target ($cnt ficheros)"
            ;;
        *)
            say_e "Subcomando pkg desconocido" "Usa: list | files <pkg> | remove <pkg>"
            ;;
    esac
}

# ── Gestión y promoción de /etc (/usr/share/etc/<pkg> -> /etc) ───────────────

_etc_file_state() {
    local src_f="$1"
    local dst_f="$2"
    if [[ ! -e "$dst_f" && ! -L "$dst_f" ]]; then
        printf 'new'
    elif cmp -s "$src_f" "$dst_f" 2>/dev/null; then
        printf 'same'
    else
        printf 'diff'
    fi
}

cmd_etc() {
    local sub="${1:-}"
    local target="${2:-}"
    local rel_only="${3:-}"

    if [[ -z "$sub" ]]; then
        if [[ ! -d "$etc_share" ]]; then
            say "Sin defaults de paquetes" "📝" "$etc_share"
            return 0
        fi
        local d pname cnt diffs=0 st f rel
        for d in "$etc_share"/*/; do
            [[ -d "$d" ]] || continue
            pname="$(basename "$d")"
            cnt=0; diffs=0
            while IFS= read -r f; do
                [[ -n "$f" ]] || continue
                cnt=$((cnt + 1))
                rel="${f#$d}"
                st="$(_etc_file_state "$f" "$etc_root/$rel")"
                [[ "$st" != "same" ]] && diffs=$((diffs + 1))
            done < <(find "$d" -type f -o -type l | sort)
            printf "  %-22s %3d cfg  (%d pendiente/diff)\n" "$pname" "$cnt" "$diffs"
        done
        return 0
    fi

    if [[ "$sub" == "promote" ]]; then
        [[ -n "$target" ]] || say_e "Uso: $0 etc promote <pkg> [ruta_relativa]"
        local base="$etc_share/$target"
        [[ -d "$base" ]] || say_e "No existen defaults de configuración para" "$target ($base)"

        local f rel dst st ans
        while IFS= read -r -u 3 f; do
            [[ -n "$f" ]] || continue
            rel="${f#$base/}"
            [[ -n "$rel_only" && "$rel" != "$rel_only" ]] && continue
            dst="$etc_root/$rel"
            st="$(_etc_file_state "$f" "$dst")"

            case "$st" in
                same)
                    say "$rel" "✅" "ya idéntico en $etc_root"
                    ;;
                new)
                    read -rp "  🆕 Instalar $etc_root/$rel? [s/N]: " ans
                    if [[ "${ans,,}" == "s" || "${ans,,}" == "y" ]]; then
                        $SUDO mkdir -p "$(dirname "$dst")"
                        $SUDO cp -a "$f" "$dst"
                        say_ok "Promovido" "$dst"
                    fi
                    ;;
                diff)
                    say "$rel" "🔀" "difiere de $dst"
                    diff -u "$dst" "$f" || true
                    read -rp "  ¿Sobrescribir $dst con el default de $target? [s/N]: " ans
                    if [[ "${ans,,}" == "s" || "${ans,,}" == "y" ]]; then
                        $SUDO cp -a "$f" "$dst"
                        say_ok "Actualizado" "$dst"
                    fi
                    ;;
            esac
        done 3< <(find "$base" -type f -o -type l | sort)
        return 0
    fi

    # Por defecto: inspeccionar estado de un paquete concreto (`install.sh etc <pkg>`)
    local base="$etc_share/$sub"
    [[ -d "$base" ]] || say_e "No existen defaults de configuración para" "$sub ($base)"
    say "Defaults de /etc para $sub" "📝" "$base -> $etc_root"
    local f rel dst st badge
    while IFS= read -r f; do
        [[ -n "$f" ]] || continue
        rel="${f#$base/}"
        dst="$etc_root/$rel"
        st="$(_etc_file_state "$f" "$dst")"
        case "$st" in
            new)  badge="🆕 nuevo" ;;
            same) badge="✅ igual" ;;
            diff) badge="🔀 distinto" ;;
        esac
        printf "  %-14s %s\n" "$badge" "/etc/$rel"
    done < <(find "$base" -type f -o -type l | sort)
}

# ── Despacho de comandos globales ────────────────────────────────────────────

if [[ -z "$chapter" || "$chapter" == "-h" || "$chapter" == "--help" ]]; then
    usage
    exit 1
fi

# Orden lógico de hitos/capas al listar capítulos
CHAPTER_LIST_ORDER=(stage1 stage2 core boot dev xorg media gui server hw extra)

_iter_chapter_files() {
    local ch chfile
    local -A seen=()
    for ch in "${CHAPTER_LIST_ORDER[@]}"; do
        chfile="$_dir/chapter/${ch}.sh"
        if [[ -f "$chfile" ]]; then
            seen["$ch"]=1
            printf '%s\n' "$chfile"
        fi
    done
    for chfile in "$_dir"/chapter/*.sh; do
        [[ -f "$chfile" ]] || continue
        ch="$(basename "$chfile" .sh)"
        [[ -n "${seen[$ch]:-}" ]] && continue
        printf '%s\n' "$chfile"
    done
}

_chapter_stamp_dir() {
    local ch="$1"
    if [[ -n "${CHAPTER_STAMP_DIR:-}" ]]; then
        printf '%s' "$CHAPTER_STAMP_DIR"
    elif [[ "$ch" == "stage1" ]]; then
        printf '%s' "${CLUB_ODIR:-$rootfs}/var/club/stage1"
    elif [[ "$ch" == "stage2" ]]; then
        printf '%s' "/var/club/stage2"
    else
        printf ''
    fi
}

_pkg_is_installed() {
    local ch="$1"
    local fn="$2"
    local sdir_ch
    sdir_ch="$(_chapter_stamp_dir "$ch")"
    if [[ -n "$sdir_ch" ]]; then
        [[ -f "$sdir_ch/${fn}.done" ]]
    else
        [[ -f "$pkg_reg/${fn}.ver" ]]
    fi
}

case "$chapter" in
    list)
        while IFS= read -r chfile; do
            [[ -f "$chfile" ]] || continue
            ch="$(basename "$chfile" .sh)"
            items=""
            while IFS= read -r fn; do
                [[ -n "$fn" ]] || continue
                tag=""
                _pkg_is_installed "$ch" "$fn" && tag+="✅"
                [[ -d "$ldir/develop/$fn" ]]  && tag+="🛠️"
                if [[ -n "$tag" ]]; then
                    items+="${fn}[${tag}] "
                else
                    items+="${fn} "
                fi
            done < <(grep -E '^\s*ins_[a-zA-Z0-9_-]+\s*\(' "$chfile" | sed -E 's/^\s*ins_([a-zA-Z0-9_-]+).*/\1/')
            say "$ch" "📦" "$items"
        done < <(_iter_chapter_files)
        exit 0
        ;;
    fetch)
        shift
        (( $# == 0 )) && set -- stage2 core:curl
        rc_all=0
        for spec in "$@"; do
            if [[ "$spec" == *:* ]]; then
                "$0" "${spec%%:*}" fetch "${spec#*:}" || rc_all=1
            else
                "$0" "$spec" fetch || rc_all=1
            fi
        done
        exit "$rc_all"
        ;;
    pkg)
        cmd_pkg "$project" "$mode"
        exit $?
        ;;
    etc)
        cmd_etc "$project" "$mode" "$arg"
        exit $?
        ;;
esac

[[ -n "$project" ]] || { usage; exit 1; }
[[ -f "$_dir/chapter/$chapter.sh" ]] || say_e "Capítulo no encontrado" "$_dir/chapter/$chapter.sh"

# ── Funciones de instalación y empaquetado ───────────────────────────────────

_resolve_pkg_ver() {
    local v=""
    at_ver=""
    at_action="desc" "ins_$project" >/dev/null 2>&1 || true
    v="${at_ver:-local}"
    v="${v//\//-}"
    printf '%s' "$v"
}

_pkg_record_manifest() {
    local pkg="$1"
    local ver="$2"
    local src_kind="$3" # upper | tar
    local src_path="$4"

    $SUDO mkdir -p "$pkg_reg"
    printf '%s\n' "$ver" | $SUDO tee "$pkg_reg/${pkg}.ver" >/dev/null
    if [[ "$src_kind" == "upper" ]]; then
        ( cd "$src_path" && $SUDO find . -mindepth 1 \( -type f -o -type l \) | sed 's|^\./|/|' | sort ) \
            | $SUDO tee "$pkg_reg/${pkg}.files" >/dev/null
    elif [[ "$src_kind" == "tar" ]]; then
        tar -tzf "$src_path" 2>/dev/null | sed -E 's|^\./|/|; /\/$/d' | sort \
            | $SUDO tee "$pkg_reg/${pkg}.files" >/dev/null
    fi
}

_pkg_maybe_ldconfig() {
    local pkg="$1"
    if [[ -f "$pkg_reg/${pkg}.files" ]] && grep -q '\.so' "$pkg_reg/${pkg}.files"; then
        $SUDO ldconfig 2>/dev/null || true
    fi
}

_pkg_pack_upper() {
    local item="$1"
    local ver="$2"
    local upper="$3"
    local out_dir="$pdir/$item"
    local tar_name="${item}-${ver}.tar.gz"
    local out_tar="$out_dir/$tar_name"

    mkdir -p "$out_dir"
    tar -czf "$out_tar" -C "$upper" . &&
    ln -sfn "$tar_name" "$out_dir/latest.tar.gz" &&
    say_ok "Paquete guardado" "$out_tar"
}

_prune_terminfo() {
    local tdir_u="$1"
    [[ -d "$tdir_u" ]] || return 0
    [[ "${CLUB_KEEP_TERMINFO:-all}" == "all" ]] && return 0

    local f bn keep pat
    while IFS= read -r f; do
        [[ -n "$f" ]] || continue
        bn="$(basename "$f")"
        keep=0
        for pat in $CLUB_KEEP_TERMINFO; do
            # shellcheck disable=SC2053
            if [[ "$bn" == $pat ]]; then
                keep=1
                break
            fi
        done
        (( keep )) || $SUDO rm -f "$f"
    done < <($SUDO find "$tdir_u" -mindepth 2 \( -type f -o -type l \))
}

_prune_locales() {
    local ldir_u="$1"
    [[ -d "$ldir_u" ]] || return 0
    [[ "${CLUB_KEEP_LOCALES:-all}" == "all" ]] && return 0

    local d bn keep pat
    for d in "$ldir_u"/*; do
        [[ -e "$d" || -L "$d" ]] || continue
        bn="$(basename "$d")"
        keep=0
        for pat in ${CLUB_KEEP_LOCALES:-}; do
            if [[ "$bn" == "$pat" || "$bn" == "${pat}_"* || "$bn" == "${pat}@"* ]]; then
                keep=1
                break
            fi
        done
        (( keep )) || $SUDO rm -rf "$d"
    done
}

_prune_keymaps() {
    local kdir_u="$1"
    [[ -d "$kdir_u" ]] || return 0
    [[ "${CLUB_KEEP_KEYMAPS:-all}" == "all" ]] && return 0

    local f bn keep pat
    while IFS= read -r f; do
        [[ -n "$f" ]] || continue
        [[ "$f" == *"/include/"* ]] && continue
        bn="$(basename "$f")"
        keep=0
        for pat in $CLUB_KEEP_KEYMAPS; do
            if [[ "$bn" == "$pat"* || "$f" == *"/$pat/"* ]]; then
                keep=1
                break
            fi
        done
        (( keep )) || $SUDO rm -f "$f"
    done < <($SUDO find "$kdir_u" \( -type f -o -type l \))
}

_keep_etc_pkg() {
    local item="$1"
    [[ "${CLUB_KEEP_ETC:-0}" == "1" ]] && return 0
    local p
    for p in "${KEEP_ETC_PKGS[@]}"; do
        [[ "$p" == "$item" ]] && return 0
    done
    return 1
}

_prune_upper() {
    local upper="$1"
    local item="$2"

    local before_cnt before_kb after_cnt after_kb
    before_cnt="$($SUDO find "$upper" \( -type f -o -type l \) 2>/dev/null | wc -l | tr -d ' ')"
    before_kb="$($SUDO du -sk "$upper" 2>/dev/null | awk '{print $1}')"

    # 1. Whiteouts de overlayfs (character devices 0,0) y efímeros siempre fuera
    $SUDO find "$upper" -type c -delete 2>/dev/null || true
    $SUDO rm -f "$upper/etc/ld.so.cache"
    [[ "$item" != "files" ]] && $SUDO rm -rf "$upper/var/"*
    $SUDO rm -rf "$upper/tmp/"* "$upper/run/"*
    $SUDO find "$upper" -name "*.la" -delete 2>/dev/null || true
    $SUDO find "$upper" -type d -name "__pycache__" -exec rm -rf {} + 2>/dev/null || true

    # 2. Poda declarativa (prune.conf + whitelists + hook opcional clean_<pkg>)
    if [[ "${CLUB_NO_PRUNE:-0}" != "1" ]]; then
        local rp
        for rp in "${PRUNE_PATHS[@]}"; do
            [[ -e "$upper/$rp" || -L "$upper/$rp" ]] && $SUDO rm -rf "$upper/$rp"
        done
        _prune_terminfo "$upper/usr/share/terminfo"
        _prune_locales  "$upper/usr/share/locale"
        _prune_keymaps  "$upper/usr/share/keymaps"
        if declare -F "clean_$item" >/dev/null 2>&1; then
            say "Hook clean_$item" "✂️" "$upper"
            "clean_$item" "$upper"
        fi
    fi

    # 3. Mover /etc del paquete a /usr/share/etc/<pkg>/ (salvo paquetes en KEEP_ETC_PKGS)
    if ! _keep_etc_pkg "$item" && [[ -d "$upper/etc" ]] && [[ -n "$($SUDO ls -A "$upper/etc" 2>/dev/null)" ]]; then
        $SUDO mkdir -p "$upper/usr/share/etc/$item"
        $SUDO cp -a "$upper/etc/." "$upper/usr/share/etc/$item/"
        $SUDO rm -rf "$upper/etc"
    fi

    # 4. Strip binarios y librerías (LFS-safe: --strip-debug en *.a y runtime glibc; --strip-unneeded en el resto)
    $SUDO find "$upper" -type f \( -name "*.a" -o -name "ld-linux*.so*" -o -name "libc.so*" -o -name "libthread_db*.so*" \) \
        -exec strip --strip-debug {} + 2>/dev/null || true
    $SUDO find "$upper" -type f \( -executable -o -name "*.so*" \) \
        ! -name "ld-linux*.so*" ! -name "libc.so*" ! -name "libthread_db*.so*" ! -name "*.a" \
        -exec strip --strip-unneeded {} + 2>/dev/null || true

    # 5. Eliminar directorios vacíos resultantes
    $SUDO find "$upper" -type d -empty -delete 2>/dev/null || true

    after_cnt="$($SUDO find "$upper" \( -type f -o -type l \) 2>/dev/null | wc -l | tr -d ' ')"
    after_kb="$($SUDO du -sk "$upper" 2>/dev/null | awk '{print $1}')"
    local cut_cnt=$(( before_cnt - after_cnt ))
    local cut_kb=$(( ${before_kb:-0} - ${after_kb:-0} ))
    (( cut_cnt < 0 )) && cut_cnt=0
    (( cut_kb  < 0 )) && cut_kb=0
    say "Poda completada" "🧹" "eliminados=${cut_cnt} ficheros (~$(( cut_kb / 1024 ))M / ${cut_kb}K)"
}

_show_layer_summary() {
    local item="$1"
    local ver="$2"
    local upper="$3"

    local c_bin c_lib c_cfg c_tot c_ext sz_kpi
    c_bin=$($SUDO find "$upper" -type f -executable ! -name "*.so*" 2>/dev/null | wc -l | tr -d ' ')
    c_lib=$($SUDO find "$upper" -type f \( -name "*.so*" -o -path "*/lib/*" -o -path "*/lib64/*" \) 2>/dev/null | wc -l | tr -d ' ')
    c_cfg=$($SUDO find "$upper" \( -type f -o -type l \) -path "*/usr/share/etc/$item/*" 2>/dev/null | wc -l | tr -d ' ')
    c_tot=$($SUDO find "$upper" \( -type f -o -type l \) 2>/dev/null | wc -l | tr -d ' ')
    c_ext=$(( c_tot - c_bin - c_lib - c_cfg ))
    (( c_ext < 0 )) && c_ext=0

    sz_kpi=$(cd "$upper" && $SUDO du -h -d 2 2>/dev/null | awk '$2 != "." { sub(/^\.\//, "", $2); print $1, $2 }' | sort -hr | head -n 6 | awk '{printf "\033[1;33m%s\033[0m:%s  ", $2, $1}')

    echo -e "\n📊 Results $item (ver=$ver, lvl=$lvl)"
    echo -e "  ├─ 📦 ⚙️ Prog: $c_bin, 📚 Libs: $c_lib, 📝 Cfg: $c_cfg, 🧩 Ext: $c_ext (Total: $c_tot)"
    echo -e "  └─ 💾 ${sz_kpi:-None}"

    if (( c_cfg > 0 )); then
        echo -e "  📝 Defaults movidos a /usr/share/etc/$item/ (promueve luego con: install.sh etc promote $item):"
        $SUDO find "$upper/usr/share/etc/$item" \( -type f -o -type l \) 2>/dev/null \
            | sed "s|^$upper/usr/share/etc/$item|     /etc|" | sort | head -n 12
    fi
    echo ""
}

ins_direct() {
    say "[$chapter] $project" "🔨" "odir=$odir"
    "ins_$project" || return 1

    local sdir_ch s_cmd="$SUDO"
    sdir_ch="$(_chapter_stamp_dir "$chapter")"
    [[ "${CHAPTER_NO_SUDO:-0}" == "1" ]] && s_cmd=""

    if [[ -n "$sdir_ch" ]]; then
        $s_cmd mkdir -p "$sdir_ch"
        date '+%F %T' | $s_cmd tee "$sdir_ch/${project}.done" >/dev/null
    else
        $s_cmd mkdir -p "$pkg_reg"
        printf '%s\n' "${at_ver:-local}" | $s_cmd tee "$pkg_reg/${project}.ver" >/dev/null
        $s_cmd ldconfig 2>/dev/null || true
    fi
    say_ok "[$chapter] $project"
}

ins_once() {
    if _pkg_is_installed "$chapter" "$project" || [[ -f "$odir/var/club/installed/$chapter-$project.log" ]]; then
        say "[$chapter/$project] ya completado" "⏭️"
        return 0
    fi
    ins_direct
}

ins_safe() {
    local item="$project"
    local upper="$bdir/layers/$item/upper"
    local work="$bdir/layers/$item/work"

    $SUDO rm -rf "$bdir/layers/$item"
    mkdir -p "$upper" "$work"

    say "Sandboxing '$item'..." "🥪"
    $SUDO unshare --mount --propagation unchanged -- bash -c '
        set -e
        upper=$1 work=$2 cdir=$3 chapter=$4 project=$5
        mount --make-rprivate / 2>/dev/null || mount --make-private /tmp 2>/dev/null || true

        ROOTFS=$(mktemp -d)
        cleanup() {
            umount "$ROOTFS/club" "$ROOTFS/tmp" "$ROOTFS/dev/shm" "$ROOTFS/dev/pts" "$ROOTFS/dev" "$ROOTFS/sys" "$ROOTFS/proc" 2>/dev/null || true
            umount "$ROOTFS" 2>/dev/null || true
            umount "$ROOTFS" 2>/dev/null || true
            rmdir "$ROOTFS" 2>/dev/null || true
        }
        trap cleanup EXIT

        mount --bind / "$ROOTFS"
        mount --make-private "$ROOTFS"
        mount -t overlay overlay -o lowerdir="$ROOTFS",upperdir="$upper",workdir="$work" "$ROOTFS"
        mount --bind /proc "$ROOTFS/proc"
        mountpoint -q /sys     && mount --bind /sys     "$ROOTFS/sys"     || true
        mount --bind /dev  "$ROOTFS/dev"
        mountpoint -q /dev/pts && mount --bind /dev/pts "$ROOTFS/dev/pts" || true
        mountpoint -q /dev/shm && mount --bind /dev/shm "$ROOTFS/dev/shm" || true
        mount --bind /tmp  "$ROOTFS/tmp"

        mkdir -p "$ROOTFS/club"
        mount --bind "$cdir" "$ROOTFS/club"

        chroot "$ROOTFS" bash -c "cd /club/desktop && ./install.sh '\''$chapter'\'' '\''$project'\'' unsafe"
    ' _ "$upper" "$work" "$cdir" "$chapter" "$project"

    local res=$?
    if (( res == 0 )); then
        ins_safe_end "$item"
        res=$?
    else
        say "Sandbox failed ($res)" "💥"
    fi
    return $res
}

ins_safe_end() {
    local item="$1"
    local upper="$bdir/layers/$item/upper"
    local ver
    ver="$(_resolve_pkg_ver)"

    say "Cleaning layer..." "🧹"
    _prune_upper "$upper" "$item"

    local tar_name="${item}-${ver}.tar.gz"
    local out_tar="$pdir/$item/$tar_name"
    local a

    while true; do
        _show_layer_summary "$item" "$ver" "$upper"
        if [[ "${CLUB_AUTO:-0}" == "1" ]]; then
            a="${CLUB_AUTO_ACTION:-a}"
            say "Auto ($a): $item" "⚡" "$upper"
        else
            say "Layer ready: $upper" "⏸️"
            read -rp "  [A]ll / [P]ackage / [U]pload / [I]nstall / [L]ist / [S]hell / [O]mit [A]: " a
        fi
        case "${a,,}" in
            l)
                ( cd "$upper" && $SUDO find . -mindepth 1 \( -type f -o -type l \) | sed 's|^\./|/|' | sort ) | ${PAGER:-less -F -X}
                ;;
            s)
                say "Entrando en shell de inspección" "🐚" "Edita/borra en $upper y escribe 'exit' para volver"
                ( cd "$upper" && $SUDO bash )
                $SUDO find "$upper" -type d -empty -delete 2>/dev/null || true
                ;;
            p)
                _pkg_pack_upper "$item" "$ver" "$upper"
                break
                ;;
            i)
                # Sin --overwrite: GNU tar desvincula antes de crear inodo nuevo (evita SIGSEGV al reemplazar ld-linux/libc en caliente)
                tar -c -C "$upper" . | $SUDO tar -x --keep-directory-symlink -C / &&
                _pkg_record_manifest "$item" "$ver" upper "$upper" &&
                _pkg_maybe_ldconfig "$item"
                break
                ;;
            o)
                return 0
                ;;
            u)
                _pkg_pack_upper "$item" "$ver" "$upper" &&
                ssh "$cdnhost" "mkdir -p '$cdndir/$item' && cat > '$cdndir/$item/$tar_name' && ln -sfn '$tar_name' '$cdndir/$item/latest.tar.gz'" < "$out_tar" &&
                say_ok "Subido a CDN" "$cdnhost:$cdndir/$item/$tar_name"
                break
                ;;
            *)
                _pkg_pack_upper "$item" "$ver" "$upper" &&
                tar -c -C "$upper" . | $SUDO tar -x --keep-directory-symlink -C / &&
                _pkg_record_manifest "$item" "$ver" upper "$upper" &&
                _pkg_maybe_ldconfig "$item"
                break
                ;;
        esac
    done
}

ins_packages() {
    local req_ver="${1:-}"
    local legacy_file="${chapter}-${project}.tar.gz"
    local ver_file=""
    [[ -n "$req_ver" ]] && ver_file="${project}-${req_ver}.tar.gz" || ver_file="latest.tar.gz"

    local local_ver="$pdir/$project/$ver_file"
    local local_legacy="$pdir/$legacy_file"
    local remote_ver="$cdn/release/$lvl/package/$project/$ver_file"
    local remote_legacy="$cdn/${req_ver:-latest}/$legacy_file"

    local src=""
    local is_remote=0
    local found_ver="${req_ver:-latest}"

    _try_local() {
        if [[ -f "$local_ver" ]]; then
            src="$local_ver"
            local real_f
            real_f="$(basename "$(readlink -f "$local_ver")")"
            found_ver="${real_f#${project}-}"
            found_ver="${found_ver%.tar.gz}"
            echo -e "🖥️  Local: \033[1;33m$src\033[0m"
            return 0
        elif [[ -z "$req_ver" && -f "$local_legacy" ]]; then
            src="$local_legacy"
            found_ver="legacy"
            echo -e "🖥️  Local (legacy): \033[1;33m$src\033[0m"
            return 0
        elif [[ -z "$req_ver" ]]; then
            local any_legacy=""
            shopt -s nullglob
            local cands=("$pdir"/*-"${project}.tar.gz")
            shopt -u nullglob
            if (( ${#cands[@]} > 0 )); then
                any_legacy="${cands[0]}"
                src="$any_legacy"
                found_ver="legacy"
                echo -e "🖥️  Local (legacy): \033[1;33m$src\033[0m"
                return 0
            fi
        fi
        return 1
    }

    _try_remote() {
        if curl -s --head --fail "$remote_ver" >/dev/null; then
            src="$remote_ver"
            is_remote=1
            echo -e "☁️  Remote: \033[1;36m$src\033[0m"
            return 0
        elif curl -s --head --fail "$remote_legacy" >/dev/null; then
            src="$remote_legacy"
            is_remote=1
            echo -e "☁️  Remote (legacy): \033[1;36m$src\033[0m"
            return 0
        fi
        return 1
    }

    if [[ "${CLUB_PREFER_CDN:-0}" == "1" ]]; then
        _try_remote || _try_local || { echo -e "❌ Can't find \033[1;31m$project ($ver_file)\033[0m"; return 1; }
    else
        _try_local || _try_remote || { echo -e "❌ Can't find \033[1;31m$project ($ver_file)\033[0m"; return 1; }
    fi

    if [[ "${CLUB_AUTO:-0}" != "1" ]]; then
        read -rp "❓ Install $project ($found_ver)? [S/n]: " ans
        if [[ "${ans,,}" == "n" ]]; then
            echo "⏸️  Install cancelled."
            return 0
        fi
    fi

    echo "🚀 Installing $project ($found_ver)..."
    if (( is_remote )); then
        local tmp_tar
        tmp_tar="$(mktemp /tmp/club-pkg.XXXXXX.tar.gz)"
        curl -fL --progress-bar -o "$tmp_tar" "$src" &&
        $SUDO tar -xzf "$tmp_tar" --keep-directory-symlink -C / &&
        _pkg_record_manifest "$project" "$found_ver" tar "$tmp_tar" &&
        _pkg_maybe_ldconfig "$project"
        local rc=$?
        rm -f "$tmp_tar"
        (( rc == 0 )) || return $rc
    else
        $SUDO tar -xzf "$src" --keep-directory-symlink -C / &&
        _pkg_record_manifest "$project" "$found_ver" tar "$src" &&
        _pkg_maybe_ldconfig "$project" || return 1
    fi

    echo -e "✅ \033[1;32mInstall complete.\033[0m"
}

ins_patch() {
    local dev_name="$project"
    if [[ ! -d "$ldir/develop/$dev_name" ]]; then
        at_action="desc" "ins_$project" >/dev/null 2>&1 || true
        [[ -n "${at_name:-}" ]] && dev_name="$at_name"
    fi

    local dev_dir="$ldir/develop/$dev_name"
    [[ -d "$dev_dir" ]]      || say_e "No existe carpeta de desarrollo" "$dev_dir"
    [[ -d "$dev_dir/.git" ]] || say_e "Sin repositorio git en develop/" "Ejecuta git init en $dev_dir o usa modo 'dev'"

    mkdir -p "$patchdir"
    local out="$patchdir/${dev_name}.patch"
    local diff_out
    diff_out="$(git -C "$dev_dir" diff HEAD)"

    if [[ -z "$diff_out" ]]; then
        say_warn "Sin cambios pendientes en $dev_dir" "No se generó parche"
        return 0
    fi

    printf '%s\n' "$diff_out" > "$out"
    say_ok "Parche generado" "$out"
    git -C "$dev_dir" diff --stat HEAD
}

. "$_dir/macro.sh"
CHAPTER_ORDER=()
CHAPTER_DEFAULT_MODE=""
CHAPTER_STAMP_DIR=""
CHAPTER_NO_SUDO=0
. "$_dir/chapter/$chapter.sh"

_chapter_items() {
    if (( ${#CHAPTER_ORDER[@]} > 0 )); then
        printf '%s\n' "${CHAPTER_ORDER[@]}"
    else
        grep -E '^\s*ins_[a-zA-Z0-9_-]+\s*\(' "$_dir/chapter/$chapter.sh" \
            | sed -E 's/^\s*ins_([a-zA-Z0-9_-]+).*/\1/'
    fi
}

if [[ "$project" == "list" ]]; then
    sdir_ch="$(_chapter_stamp_dir "$chapter")"
    while IFS= read -r fn; do
        [[ -n "$fn" ]] || continue
        if _pkg_is_installed "$chapter" "$fn"; then
            if [[ -n "$sdir_ch" ]]; then
                say "$fn" "✅" "$(cat "$sdir_ch/${fn}.done" 2>/dev/null)"
            else
                say "$fn" "✅" "$(cat "$pkg_reg/${fn}.ver" 2>/dev/null)"
            fi
        else
            say "$fn" "⏳" "pendiente"
        fi
    done < <(_chapter_items)
    exit 0
fi

if [[ "$project" == "fetch" ]]; then
    until_pkg="${mode:-}"
    [[ "$until_pkg" == "--until" ]] && until_pkg="${arg:-}"

    mapfile -t _items < <(_chapter_items)
    if [[ -n "$until_pkg" ]]; then
        found_until=0
        for fn in "${_items[@]}"; do
            [[ "$fn" == "$until_pkg" ]] && { found_until=1; break; }
        done
        (( found_until )) || say_e "Objetivo '$until_pkg' no existe en el capítulo" "$chapter"
    fi

    ok_cnt=0
    fail_items=()
    say "Pre-descargando fuentes de $chapter${until_pkg:+ (hasta $until_pkg)}" "🚚" "$ldir/tarball"
    for fn in "${_items[@]}"; do
        [[ -n "$fn" ]] || continue
        if ( project="$fn" at_action="fetch" "ins_$fn" ); then
            ok_cnt=$((ok_cnt + 1))
        else
            say_warn "Falló fetch de $chapter/$fn"
            fail_items+=("$fn")
        fi
        [[ -n "$until_pkg" && "$fn" == "$until_pkg" ]] && break
    done

    if (( ${#fail_items[@]} > 0 )); then
        say_err "Fetch $chapter incompleto" "ok=$ok_cnt fallos=${#fail_items[@]} (${fail_items[*]})"
        exit 1
    fi
    say_ok "Fetch $chapter${until_pkg:+ (hasta $until_pkg)} completado" "$ok_cnt recetas verificadas en $ldir/tarball"
    exit 0
fi

if [[ "$project" == "once" || "$project" == "all" ]]; then
    batch_action="$project"
    batch_mode="${mode:-${CHAPTER_DEFAULT_MODE:-direct}}"
    [[ "$batch_action" == "all" && -z "$mode" && -z "$CHAPTER_DEFAULT_MODE" ]] && batch_mode="safe"

    while IFS= read -r fn; do
        [[ -n "$fn" ]] || continue
        if [[ "$batch_action" == "once" ]] && _pkg_is_installed "$chapter" "$fn"; then
            say "[$chapter/$fn] ya completado" "⏭️"
            continue
        fi
        say "[$chapter] -> $fn ($batch_mode)" "🔨"
        "$0" "$chapter" "$fn" "$batch_mode" || say_e "Falló $chapter/$fn" "modo=$batch_mode"
    done < <(_chapter_items)
    say_ok "Capítulo $chapter ($batch_action) completado"
    exit 0
fi

declare -F "ins_$project" >/dev/null || say_e "Receta no encontrada" "ins_$project en chapter/$chapter.sh"

effective_mode="${mode:-${CHAPTER_DEFAULT_MODE:-safe}}"
case "$effective_mode" in
    direct)  ins_direct ;;
    unsafe)  "ins_$project" ;;
    once)    ins_once ;;
    package) ins_packages "$arg" ;;
    dev)     at_action="dev" "ins_$project" ;;
    patch)   ins_patch ;;
    fetch)   ( at_action="fetch" "ins_$project" ) ;;
    obtain)  at_action="obtain" "ins_$project" ;;
    clean)   di "$project" ;;
    safe)    ins_safe ;;
    *)       usage; exit 1 ;;
esac

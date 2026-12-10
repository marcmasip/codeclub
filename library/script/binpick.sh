# codeclub binpick library
# Minimalist binary, library, config & package picker into $odir
# Resolves ELF dependencies purely via readelf against $sysroot (safe for non-native rootfs).
# Injectable via CLUB_SYSROOT, CLUB_BIN_PATHS, CLUB_LIB_PATHS, CLUB_STRIP

sysroot="${CLUB_SYSROOT:-/}"
pick_bin_paths="${CLUB_BIN_PATHS:-/usr/sbin:/usr/bin:/sbin:/bin:/opt/server/bin:/opt/server/docker:/opt/busybox/bin:/opt/busybox:/opt/docker}"
pick_lib_paths="${CLUB_LIB_PATHS:-/usr/lib:/usr/lib64:/lib:/lib64}"
pick_strip="${CLUB_STRIP:-1}"

declare -gA _PICK_ELF_VISITED=()

# Normalize sysroot prefix (empty string when '/')
_pick_root() {
    if [[ "$sysroot" == "/" ]]; then
        printf ''
    else
        printf '%s' "${sysroot%/}"
    fi
}

# Resolve a path inside $sysroot without escaping $sysroot on absolute symlinks
_pick_real_in_sysroot() {
    local p="$1"
    local root
    root="$(_pick_root)"
    local depth=0 target dir

    while [[ -L "$p" && $depth -lt 32 ]]; do
        target="$(readlink "$p")"
        if [[ "$target" == /* ]]; then
            p="${root}${target}"
        else
            dir="$(dirname "$p")"
            p="${dir}/${target}"
        fi
        depth=$((depth + 1))
    done

    realpath -m "$p" 2>/dev/null || printf '%s' "$p"
}

# Create minimal merged-/usr rootfs skeleton
binpick_init_layout() {
    local dst="${1:-$odir}"
    [[ -n "$dst" ]] || say_e "pick_layout: falta destino (odir)"

    say "Preparando layout merged-/usr" "🏗️" "$dst"
    mkdir -p "$dst"/{usr/{bin,sbin,lib,lib64,libexec,share},etc,var/{log,empty,lib/sshd,club/error},tmp,proc,sys,dev,run,root,home,opt,data}
    chmod 1777 "$dst/tmp" 2>/dev/null || true
    chmod 0750 "$dst/root" 2>/dev/null || true

    local pair link target
    for pair in "bin:usr/bin" "sbin:usr/sbin" "lib:usr/lib" "lib64:usr/lib64"; do
        link="${pair%%:*}"
        target="${pair#*:}"
        if [[ ! -e "$dst/$link" && ! -L "$dst/$link" ]]; then
            ln -s "$target" "$dst/$link"
        fi
    done

    if [[ ! -e "$dst/var/run" && ! -L "$dst/var/run" ]]; then
        ln -s /run "$dst/var/run"
    fi
    if [[ ! -e "$dst/etc/mtab" && ! -L "$dst/etc/mtab" ]]; then
        ln -s /proc/self/mounts "$dst/etc/mtab"
    fi
}

# Internal: copy file preserving symlink chain and stripping real ELF target
# Replaces existing symlink if it points to busybox (so real binaries always win).
_pick_copy_links() {
    local src="$1"
    local dst_dir="$2"
    local do_strip="${3:-$pick_strip}"

    mkdir -p "$dst_dir"

    local base dst_file
    base="$(basename "$src")"
    dst_file="$dst_dir/$base"

    if [[ -L "$dst_file" && "$(readlink "$dst_file")" == *"busybox" && "$base" != "busybox" ]]; then
        rm -f "$dst_file"
    elif [[ -e "$dst_file" || -L "$dst_file" ]]; then
        return 0
    fi

    if [[ -L "$src" ]]; then
        local link_target src_dir resolved next_dst_dir
        link_target="$(readlink "$src")"
        src_dir="$(dirname "$src")"

        cp -P "$src" "$dst_file" 2>/dev/null || true

        if [[ "$link_target" == /* ]]; then
            resolved="$(_pick_root)$link_target"
            local rel_dir="${link_target#/}"
            rel_dir="$(dirname "$rel_dir")"
            # Normalize merged-/usr symlink destinations
            case "$rel_dir" in
                lib)   rel_dir="usr/lib" ;;
                lib64) rel_dir="usr/lib64" ;;
                bin)   rel_dir="usr/bin" ;;
                sbin)  rel_dir="usr/sbin" ;;
            esac
            next_dst_dir="${odir}/${rel_dir}"
        else
            resolved="$src_dir/$link_target"
            if [[ "$link_target" == */* ]]; then
                next_dst_dir="$(realpath -m "$dst_dir/$(dirname "$link_target")")"
            else
                next_dst_dir="$dst_dir"
            fi
        fi

        if [[ -e "$resolved" || -L "$resolved" ]]; then
            _pick_copy_links "$resolved" "$next_dst_dir" "$do_strip"
        fi
    else
        cp -a "$src" "$dst_file"
        if [[ "$do_strip" == "1" ]]; then
            strip --strip-unneeded "$dst_file" 2>/dev/null || true
        fi
    fi
}

# Resolve a binary name or absolute path inside $sysroot
_pick_resolve_bin() {
    local item="$1"
    local root
    root="$(_pick_root)"

    if [[ "$item" == /* ]]; then
        local candidate="$item"
        # Allow passing either sysroot-prefixed path or logical path inside sysroot
        if [[ -n "$root" && "$item" != "$root"* ]]; then
            candidate="${root}${item}"
        fi
        [[ -f "$candidate" || -L "$candidate" ]] && { printf '%s' "$candidate"; return 0; }
        return 1
    fi

    local -a dirs
    local dir candidate
    IFS=':' read -ra dirs <<< "$pick_bin_paths"
    for dir in "${dirs[@]}"; do
        candidate="${root}${dir%/}/$item"
        if [[ -f "$candidate" || -L "$candidate" ]]; then
            printf '%s' "$candidate"
            return 0
        fi
    done

    return 1
}

# Resolve a shared library SONAME inside $sysroot (checking optional rpaths first)
_pick_resolve_lib() {
    local soname="$1"
    local extra_paths="${2:-}"
    local root
    root="$(_pick_root)"

    local search_paths="$pick_lib_paths"
    [[ -n "$extra_paths" ]] && search_paths="${extra_paths}:${search_paths}"

    local -a dirs
    local dir candidate
    IFS=':' read -ra dirs <<< "$search_paths"
    for dir in "${dirs[@]}"; do
        [[ -n "$dir" ]] || continue
        candidate="${root}${dir%/}/$soname"
        if [[ -f "$candidate" || -L "$candidate" ]]; then
            printf '%s' "$candidate"
            return 0
        fi
    done

    return 1
}

# Map a sysroot library path to destination lib directory inside $dst
_pick_dest_lib_dir() {
    local lib_path="$1"
    local dst="$2"
    case "$lib_path" in
        */lib64/*) printf '%s/usr/lib64' "$dst" ;;
        */lib32/*) printf '%s/usr/lib32' "$dst" ;;
        *)         printf '%s/usr/lib'   "$dst" ;;
    esac
}

# Recursively copy ELF dynamic dependencies (DT_NEEDED) and loader (PT_INTERP) using readelf
_pick_elf_deps() {
    local src_real="$1"
    local dst="${2:-$odir}"
    local root
    root="$(_pick_root)"

    [[ -r "$src_real" ]] || return 0
    local visit_key="${dst}::${src_real}"
    [[ -n "${_PICK_ELF_VISITED[$visit_key]:-}" ]] && return 0
    _PICK_ELF_VISITED["$visit_key"]=1

    local dyn_out
    dyn_out="$(readelf -d "$src_real" 2>/dev/null || true)"
    [[ -n "$dyn_out" ]] || return 0

    # Extract DT_RUNPATH / DT_RPATH (expanding $ORIGIN relative to sysroot)
    local rpaths="" raw_rp rp origin_dir
    origin_dir="$(dirname "$src_real")"
    [[ -n "$root" ]] && origin_dir="${origin_dir#$root}"
    raw_rp="$(awk '/\(RUNPATH\)|\(RPATH\)/ { if (match($0, /\[[^]]+\]/)) print substr($0, RSTART+1, RLENGTH-2) }' <<< "$dyn_out" | tr '\n' ':')"
    if [[ -n "$raw_rp" ]]; then
        rpaths="${raw_rp//\$ORIGIN/$origin_dir}"
        rpaths="${rpaths//\$\{ORIGIN\}/$origin_dir}"
    fi

    # 1. Dynamic loader (PT_INTERP, e.g. /lib64/ld-linux-x86-64.so.2)
    local interp full_interp interp_dir
    interp="$(readelf -l "$src_real" 2>/dev/null | awk '/Requesting program interpreter:/ { sub(/.*: /, ""); sub(/\].*/, ""); print; exit }')"
    if [[ -n "$interp" ]]; then
        full_interp="${root}${interp}"
        if [[ -f "$full_interp" || -L "$full_interp" ]]; then
            interp_dir="${interp#/}"
            interp_dir="$(dirname "$interp_dir")"
            [[ "$interp_dir" == "lib64" && -L "$dst/lib64" ]] && interp_dir="usr/lib64"
            [[ "$interp_dir" == "lib"   && -L "$dst/lib"   ]] && interp_dir="usr/lib"
            _pick_copy_links "$full_interp" "$dst/$interp_dir" "$pick_strip"
        else
            say_warn "Loader ELF ausente en sysroot" "$interp ($src_real)"
        fi
    fi

    # 2. DT_NEEDED shared libraries (recursive)
    local soname full_lib lib_real dest_lib_dir
    while IFS= read -r soname; do
        [[ -n "$soname" ]] || continue
        if full_lib="$(_pick_resolve_lib "$soname" "$rpaths")"; then
            dest_lib_dir="$(_pick_dest_lib_dir "$full_lib" "$dst")"
            _pick_copy_links "$full_lib" "$dest_lib_dir" "$pick_strip"
            lib_real="$(_pick_real_in_sysroot "$full_lib")"
            _pick_elf_deps "$lib_real" "$dst"
        else
            say_warn "Dependencia ELF no encontrada" "$soname (para $(basename "$src_real"), sysroot=$sysroot)"
        fi
    done < <(awk '/\(NEEDED\)/ { if (match($0, /\[[^]]+\]/)) print substr($0, RSTART+1, RLENGTH-2) }' <<< "$dyn_out")
}

# Copy binary/binaries into explicit destination subdir (e.g. usr/bin, usr/sbin, usr/libexec)
pick_bin_to() {
    local dest_sub="$1"
    shift
    local dst="${odir:?odir no definido}"

    local item src src_real
    for item in "$@"; do
        src="$(_pick_resolve_bin "$item")" || {
            say_warn "Binario no encontrado" "$item (sysroot=$sysroot)"
            return 1
        }
        src_real="$(_pick_real_in_sysroot "$src")"
        if [[ ! -x "$src_real" ]] && ! readelf -h "$src_real" >/dev/null 2>&1; then
            say_warn "No es ejecutable ni ELF" "$src"
            return 1
        fi

        say "pick $(basename "$item")" "📌" "$src -> $dest_sub"
        _pick_copy_links "$src" "$dst/$dest_sub" "$pick_strip"
        _pick_elf_deps "$src_real" "$dst"
    done
}

# Copy binary/binaries inferring usr/sbin vs usr/bin from source path
pick_bin() {
    local item src dest_sub
    for item in "$@"; do
        src="$(_pick_resolve_bin "$item")" || {
            say_warn "Binario no encontrado" "$item (sysroot=$sysroot)"
            return 1
        }
        case "$src" in
            */sbin/*) dest_sub="usr/sbin" ;;
            *)        dest_sub="usr/bin" ;;
        esac
        pick_bin_to "$dest_sub" "$src" || return 1
    done
}

# Copy binary/binaries forcing usr/sbin
pick_sbin() {
    pick_bin_to "usr/sbin" "$@"
}

# Copy helper binaries into usr/libexec (or subpath like usr/libexec/git-core)
pick_libexec() {
    local item dest_sub
    for item in "$@"; do
        if [[ "$item" == /* ]]; then
            dest_sub="$(dirname "${item#/}")"
            pick_bin_to "$dest_sub" "$item" || return 1
        else
            pick_bin_to "usr/libexec" "/usr/libexec/$item" || return 1
        fi
    done
}

# Copy libraries (including dlopen libs like libnss_*) by name/glob or path
pick_lib() {
    local dst="${odir:?odir no definido}"
    local root
    root="$(_pick_root)"

    local pat found dir match dest_lib_dir
    for pat in "$@"; do
        found=0
        if [[ "$pat" == /* ]]; then
            for match in ${root}${pat}; do
                [[ -e "$match" || -L "$match" ]] || continue
                found=1
                dest_lib_dir="$(_pick_dest_lib_dir "$match" "$dst")"
                say "pick lib" "📚" "$(basename "$match")"
                _pick_copy_links "$match" "$dest_lib_dir" "$pick_strip"
                _pick_elf_deps "$(_pick_real_in_sysroot "$match")" "$dst"
            done
        else
            local -a dirs
            IFS=':' read -ra dirs <<< "$pick_lib_paths"
            for dir in "${dirs[@]}"; do
                for match in ${root}${dir%/}/${pat}; do
                    [[ -e "$match" || -L "$match" ]] || continue
                    found=1
                    dest_lib_dir="$(_pick_dest_lib_dir "$match" "$dst")"
                    say "pick lib" "📚" "$(basename "$match")"
                    _pick_copy_links "$match" "$dest_lib_dir" "$pick_strip"
                    _pick_elf_deps "$(_pick_real_in_sysroot "$match")" "$dst"
                done
                (( found )) && break
            done
        fi

        if (( ! found )); then
            say_warn "Librería no encontrada" "$pat"
        fi
    done
}

# Copy config files/dirs from edition etc/ (fallback library/etc/) into $odir/etc/
pick_etc() {
    local dst="${odir:?odir no definido}"
    local item src

    for item in "$@"; do
        if [[ -n "${edir:-}" && -e "$edir/etc/$item" ]]; then
            src="$edir/etc/$item"
        elif [[ -e "$ldir/etc/$item" ]]; then
            src="$ldir/etc/$item"
        else
            say_warn "Config no encontrada en etc/" "$item"
            return 1
        fi

        mkdir -p "$dst/etc/$(dirname "$item")"
        cp -a "$src" "$dst/etc/$item"
        say "pick etc" "📝" "$item"
    done
}

# Copy arbitrary file or directory from $sysroot into $odir/<dest_rel>
pick_file() {
    local src="$1"
    local dest_rel="$2"
    local dst="${odir:?odir no definido}"
    local full_src="$(_pick_root)$src"

    [[ -e "$full_src" || -L "$full_src" ]] || {
        say_warn "Archivo no encontrado" "$full_src"
        return 1
    }
    mkdir -p "$dst/$(dirname "$dest_rel")"
    cp -a "$full_src" "$dst/$dest_rel"
    say "pick file" "📄" "$src -> $dest_rel"
}

# Extract a prebuilt package from $pdir (versioned or legacy flat) into $odir
pick_pkg() {
    local pkg="$1"
    local ver="${2:-}"
    local dst="${odir:?odir no definido}"
    local base_pdir="${pdir:-$ldir/release/${lvl:-3}/package}"
    local tarball=""

    if [[ -n "$ver" && -f "$base_pdir/$pkg/${pkg}-${ver}.tar.gz" ]]; then
        tarball="$base_pdir/$pkg/${pkg}-${ver}.tar.gz"
    elif [[ -f "$base_pdir/$pkg/latest.tar.gz" ]]; then
        tarball="$base_pdir/$pkg/latest.tar.gz"
    elif [[ -f "$base_pdir/${pkg}.tar.gz" ]]; then
        tarball="$base_pdir/${pkg}.tar.gz"
    else
        say_e "Paquete no encontrado en $base_pdir" "${pkg}${ver:+ ($ver)}"
    fi

    say "pick pkg" "📦" "$(basename "$tarball") -> $dst"
    tar -xzf "$tarball" --overwrite --keep-directory-symlink -C "$dst"
}

# Verify that every ELF in $dst has all DT_NEEDED libs and PT_INTERP satisfied inside $dst
binpick_check() {
    local dst="${1:-$odir}"
    [[ -d "$dst" ]] || say_e "binpick_check: no existe directorio" "$dst"

    say "Verificando integridad ELF y rootfs" "🩺" "$dst"

    local errors=0 checked=0
    local f interp soname found d
    local -a lib_dirs=("$dst/usr/lib" "$dst/usr/lib64" "$dst/lib" "$dst/lib64")

    while IFS= read -r f; do
        [[ -f "$f" && ! -L "$f" ]] || continue
        readelf -h "$f" >/dev/null 2>&1 || continue
        checked=$((checked + 1))

        interp="$(readelf -l "$f" 2>/dev/null | awk '/Requesting program interpreter:/ { sub(/.*: /, ""); sub(/\].*/, ""); print; exit }')"
        if [[ -n "$interp" && ! -e "$dst$interp" ]]; then
            say "Falta loader $interp" "❌" "${f#$dst}" >&2
            errors=$((errors + 1))
        fi

        while IFS= read -r soname; do
            [[ -n "$soname" ]] || continue
            found=0
            for d in "${lib_dirs[@]}"; do
                if [[ -e "$d/$soname" || -L "$d/$soname" ]]; then
                    found=1
                    break
                fi
            done
            if (( ! found )); then
                say "Falta librería $soname" "❌" "${f#$dst}" >&2
                errors=$((errors + 1))
            fi
        done < <(readelf -d "$f" 2>/dev/null | awk '/\(NEEDED\)/ { if (match($0, /\[[^]]+\]/)) print substr($0, RSTART+1, RLENGTH-2) }')
    done < <(find "$dst/usr/bin" "$dst/usr/sbin" "$dst/usr/libexec" "$dst/usr/lib" "$dst/usr/lib64" -type f 2>/dev/null | sort)

    local req
    for req in /sbin/init /sbin/club /bin/sh /etc/passwd /etc/group /etc/nsswitch.conf /etc/ssl/certs/ca-certificates.crt; do
        if [[ ! -e "$dst$req" && ! -L "$dst$req" ]]; then
            say_warn "Falta ruta crítica" "$req"
            errors=$((errors + 1))
        fi
    done

    if (( errors == 0 )); then
        say_ok "Rootfs íntegro" "$checked binarios/libs ELF verificados sin dependencias rotas"
        return 0
    else
        say "Verificación con $errors problema(s)" "❌" "$dst" >&2
        return 1
    fi
}

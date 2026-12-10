# codeclub package build macros
# ============================================================================
# Cheat-sheet (abreviado agresivo, 100% retrocompatible):
#   Fuentes:    at <url|git|local> [ver] [ext] [dir] | at_gnu [pkg] <ver> [ext|comp]
#               at_git <url> [ref] | at_local <path> [ver] | ato ... (at && o)
#   Universal:  o (obtain) | cf (detecta meson/configure/cmake/python/cargo/make)
#               mo (build) | mi (install) | oa (o+cf+mo+mi) | ca (cf+mo+mi) | oc (o+cf)
#   CMake:      cmc <args> (configure Ninja/Make) | cm <args> (o+cmc+mo+mi) | cm32 <args>
#               (alias legacy: cmn, cmn2, cmn32)
#   Meson:      msc <args> (meson setup) | ms <args> (o+msc+mo+mi) | ms32 <args>
#               (alias legacy: mess32, mes32, nin, nin32)
#   Makefile:   mk <args> (o + make + make install) | mk32 <args>
#   Python/Pip: py <args> / pipb (wheel local) | pipi <pkgs...> (pip3 install)
#   Cargo:      cg <args> (o + cargo build --release)
#   Multilib:   o2 / oa32 <args> (64-bit + 32-bit automático en 1 línea)
#               cf32 | mo32 | mi32 | mi32n | r32 | a32 | ro32
#   Compat:     c17 <cmd...> (fuerza -std=gnu17 para paquetes gnulib pre-C23 bajo GCC 15 + glibc 2.43)
#   Limpieza:   wbd (crea/limpia build dir) | bd (cd build/src) | di [pkg] (limpia todo)
# ============================================================================

at_action="${at_action:-make}"
at_kind=""
at_name=""
at_url=""
at_ver=""
at_ext=""
at_ref=""
at_dir=""
at_file=""
at_dev=""
at_fallbacks=""
at_title=""
at_detail=""
at_task="Waiting"
at_discover=1
src=""

at_gnu_mirror="${CLUB_GNU_MIRROR:-https://mirror.cyberbits.eu/gnu/}"
at_gnu_ext="${CLUB_GNU_EXT:-tar.xz}"

# ── 1. Helpers ───────────────────────────────────────────────────────────────

trim() {
    local var="$*"
    var="${var#"${var%%[![:space:]]*}"}"
    var="${var%"${var##*[![:space:]]}"}"
    printf '%s' "$var"
}

now_epoch() {
    printf '%(%s)T' -1
}

id_size() {
    [[ -d "$1" ]] && du -sh "$1" 2>/dev/null | cut -f1
}

at_desc() {
    at_title="${project:-$at_name}"
    at_detail="${1:-}"
    return 0
}

_pkg_name() {
    printf '%s' "${at_name:-${project:-${src:-}}}"
}

_cw_bin() {
    if command -v club-watch >/dev/null 2>&1; then
        command -v club-watch
        return 0
    fi
    if [[ -n "${ldir:-}" && -x "$ldir/develop/club-watch/club-watch" ]]; then
        printf '%s' "$ldir/develop/club-watch/club-watch"
        return 0
    fi
    return 1
}

# Ejecuta un comando de build/descarga a traves de club-watch si esta disponible.
# Desactivar con CLUB_WATCH=0 o CLUB_RAW=1.
_cw_run() {
    local op="$1"
    shift

    if [[ "${CLUB_WATCH:-1}" == "0" || "${CLUB_RAW:-0}" == "1" ]]; then
        "$@"
        return $?
    fi

    local bin
    if ! bin="$(_cw_bin)"; then
        "$@"
        return $?
    fi

    local pkg
    pkg="$(_pkg_name)"
    local -a cw_args=(-c "${chapter:-club}" -p "${pkg:-cmd}" -o "$op" -d "${bdir:-.}")
    [[ -n "${at_ver:-}" ]] && cw_args+=(-v "$at_ver")
    [[ -n "${lvl:-}" ]]    && cw_args+=(-s "lvl $lvl")
    [[ -n "${CLUB_WATCH_LOG:-}" ]] && cw_args+=(-l "$CLUB_WATCH_LOG")

    "$bin" "${cw_args[@]}" -- "$@"
}

_find_dev_dir() {
    [[ "${CLUB_NO_DEV:-0}" == "1" ]] && return 1
    local cand
    for cand in "$at_name" "${project:-}" "${src:-}"; do
        [[ -n "$cand" && -d "$ldir/develop/$cand" ]] && {
            printf '%s' "$ldir/develop/$cand"
            return 0
        }
    done
    return 1
}

# ── 2. Source declaration: at / at_gnu / at_git / at_local / ato ────────────

at() {
    # Compatibilidad con recetas antiguas que escriben: at gnu [pkg] <ver> [ext]
    if [[ "${1:-}" == "gnu" ]]; then
        shift
        at_gnu "$@"
        return $?
    fi

    at_action="${at_action:-make}"
    at_kind=""
    at_name=""
    at_url=""
    at_ver=""
    at_ext=""
    at_ref=""
    at_dir=""
    at_file=""
    at_dev=""
    at_fallbacks=""
    at_task="Waiting"

    if [[ "${project:-}" == "meta" ]]; then
        [[ "$at_action" == "make" ]] && return 0
        return 1
    fi

    local raw_u u v e d forced_name
    raw_u="$(trim "${1:-}")"
    v="${2:-}"
    e="${3:-}"
    d="${4:-}"
    forced_name="${_at_forced_name:-}"
    _at_forced_name=""
    at_fallbacks="${_at_fallbacks:-}"
    _at_fallbacks=""
    u="$raw_u"

    # 1. Detect source kind: local / git / url
    if [[ "$u" == local:* ]]; then
        at_kind="local"
        at_url="${u#local:}"
        at_ext="local"
        at_ver="${v:-local}"
        at_name="${forced_name:-${project:-$(basename "$at_url")}}"
    elif [[ "$u" == /* || "$u" == ./* || "$u" == ../* ]]; then
        at_kind="local"
        at_url="$u"
        at_ext="local"
        at_ver="${v:-local}"
        at_name="${forced_name:-${project:-$(basename "$at_url")}}"
    elif [[ "$u" == git+* || "$u" == git://* || "$u" == *.git || "$e" == "git" ]]; then
        at_kind="git"
        at_url="${u#git+}"
        at_ext="git"
        at_ref="$v"
        at_ver="${v:-head}"
        local gbn="${at_url##*/}"
        at_name="${forced_name:-${project:-${gbn%.git}}}"
    else
        at_kind="url"
        local clean_u="${u%%\?*}"
        local bn="${clean_u##*/}"
        local parsed_name=""

        # Detect archive extension
        if [[ -z "$e" ]]; then
            case "$bn" in
                *.tar.xz)  e="tar.xz" ;;
                *.tar.gz)  e="tar.gz" ;;
                *.tgz)     e="tgz" ;;
                *.tar.bz2) e="tar.bz2" ;;
                *.tbz2)    e="tbz2" ;;
                *.tar.lz)  e="tar.lz" ;;
                *.tar.zst) e="tar.zst" ;;
                *.zip)     e="zip" ;;
                *)         e="tar.xz" ;;
            esac
        fi

        # Parse package name & version from filename
        local stem="${bn%.$e}"
        if [[ "$stem" =~ ^([A-Za-z0-9][A-Za-z0-9+.]*([-_][A-Za-z][A-Za-z0-9+.]*)*)[-_](v?[0-9].*)$ ]]; then
            parsed_name="${BASH_REMATCH[1]}"
            [[ -z "$v" ]] && v="${BASH_REMATCH[3]}"
        elif [[ "$stem" =~ ^v?([0-9].*)$ ]]; then
            [[ -z "$v" ]] && v="${BASH_REMATCH[1]}"
        fi

        # Fallback if $u is a base URL prefix without filename
        if [[ "$u" != http://* && "$u" != https://* && "$u" != ftp://* ]]; then
            local fname_n="${forced_name:-${parsed_name:-${project:-$stem}}}"
            u="${u}${fname_n}-${v}.${e}"
            bn="${fname_n}-${v}.${e}"
        fi

        # Prioridad: nombre explícito (at_gnu) > nombre real del tarball > $project > $src > $stem
        # Así recetas como ins_gcc1 / ins_util_linux / at_gcc obtienen su nombre real sin colisiones
        at_name="${forced_name:-${parsed_name:-${project:-${src:-$stem}}}}"

        # Avoid filename collisions in tarball cache for bare GitHub tags (e.g. v1.0.tar.gz)
        if [[ -n "$parsed_name" ]]; then
            at_file="$bn"
        elif [[ -n "$v" ]]; then
            at_file="${at_name}-${v}.${e}"
        else
            at_file="$bn"
        fi

        at_url="$u"
        at_ver="$v"
        at_ext="$e"
        at_dir="$d"
    fi

    # Mantener alias legacy $src sincronizado con $at_name
    src="$at_name"

    # Check if active dev tree exists
    local dev_hint=""
    if at_dev="$(_find_dev_dir)"; then
        dev_hint=" [dev: $at_dev]"
    fi

    say "$at_name" "🪪" "kind=$at_kind ver=${at_ver:-?} ext=$at_ext${dev_hint}"

    case "$at_action" in
        desc)   return 1 ;;
        fetch)
            _fetch_upstream || exit $?
            [[ "${_at_fetch_multi:-0}" == "1" ]] && return 0
            exit 0
            ;;
        obtain) o; exit $? ;;
        dev)    _macro_dev_setup; exit $? ;;
    esac

    return 0
}

# Normaliza compresión/extensión corta (xz, gz, bz2, lz, zst, .tar.xz...) -> tar.<comp>
_norm_tar_ext() {
    local ext="${1#.}"
    case "$ext" in
        gz)  printf 'tar.gz' ;;
        xz)  printf 'tar.xz' ;;
        bz2) printf 'tar.bz2' ;;
        lz)  printf 'tar.lz' ;;
        zst) printf 'tar.zst' ;;
        *)   printf '%s' "$ext" ;;
    esac
}

at_gnu() {
    local n v raw_e e fallbacks=""
    if [[ "${1:-}" =~ ^[0-9] ]]; then
        n="${project:?at_gnu: project no definido}"
        v="$1"
        raw_e="${2:-}"
    else
        n="$1"
        v="$2"
        raw_e="${3:-}"
    fi

    if [[ -n "$raw_e" ]]; then
        e="$(_norm_tar_ext "$raw_e")"
    else
        e="$(_norm_tar_ext "${at_gnu_ext:-tar.xz}")"
        local cand
        for cand in tar.xz tar.gz tar.bz2 tar.lz; do
            [[ "$cand" == "$e" ]] || fallbacks="${fallbacks:+$fallbacks }$cand"
        done
    fi

    # No pisamos $project global para no romper recetas multi-tarball (ej. at_gcc)
    _at_forced_name="$n" _at_fallbacks="$fallbacks" at "${at_gnu_mirror%/}/$n/$n-$v.$e" "$v" "$e"
}

at_git() {
    local u="$1"
    local ref="${2:-}"
    at "git+${u#git+}" "$ref" "git"
}

at_local() {
    local p="$1"
    local v="${2:-local}"
    at "local:$p" "$v" "local"
}

ato() {
    if [[ "${1:-}" == "gnu" ]]; then
        shift
        at_gnu "$@" && o
    else
        at "$@" && o
    fi
}

at_r() {
    at_action="make"
    local u="$1"
    shift
    say "Regular" "🤓" "at $u && oa $*"
    at "$u" && oa "$@"
}

# ── 3. Obtain, extract, dev & patches ───────────────────────────────────────

_download_atomic() {
    local url="$1"
    local dest="$2"
    local part="${dest}.part"

    mkdir -p "$(dirname "$dest")"
    rm -f "$part"

    if command -v curl >/dev/null 2>&1; then
        _cw_run download curl -fL --insecure --progress-bar -o "$part" "$url" || { rm -f "$part"; return 1; }
    elif command -v wget >/dev/null 2>&1; then
        _cw_run download wget --no-check-certificate -O "$part" "$url" || { rm -f "$part"; return 1; }
    else
        say_e "Falta curl o wget para descargar" "$url"
    fi

    if [[ ! -s "$part" ]]; then
        rm -f "$part"
        say_warn "Descarga vacía" "$url"
        return 1
    fi

    mv -f "$part" "$dest"
}

_extract_archive() {
    local archive="$1"
    local ext="$2"
    local dest="$3"
    local explicit_dir="${4:-}"

    local tmp_ex="$sdir/.ex-${at_name}-$$"
    rm -rf "$tmp_ex" "$dest"
    mkdir -p "$tmp_ex"

    case "$ext" in
        tar.gz|tgz)   tar -xzf "$archive" -C "$tmp_ex" ;;
        tar.xz)       tar -xJf "$archive" -C "$tmp_ex" ;;
        tar.bz2|tbz2) tar -xjf "$archive" -C "$tmp_ex" ;;
        tar.lz)       tar --lzip -xf "$archive" -C "$tmp_ex" ;;
        tar.zst)      tar --zstd -xf "$archive" -C "$tmp_ex" ;;
        zip)          unzip -q "$archive" -d "$tmp_ex" ;;
        *)            rm -rf "$tmp_ex"; say_e "Extensión desconocida" "$ext ($archive)" ;;
    esac || { rm -rf "$tmp_ex"; return 1; }

    if [[ -n "$explicit_dir" && -d "$tmp_ex/$explicit_dir" ]]; then
        mv "$tmp_ex/$explicit_dir" "$dest"
        rm -rf "$tmp_ex"
    else
        shopt -s nullglob dotglob
        local entries=("$tmp_ex"/*)
        shopt -u nullglob dotglob

        if (( ${#entries[@]} == 1 )) && [[ -d "${entries[0]}" ]]; then
            mv "${entries[0]}" "$dest"
            rmdir "$tmp_ex" 2>/dev/null || rm -rf "$tmp_ex"
        else
            mv "$tmp_ex" "$dest"
        fi
    fi
}

_apply_patches() {
    [[ "${CLUB_NO_PATCH:-0}" == "1" ]] && return 0
    local pdir_p="${patchdir:-$ldir/release/patch}"
    local p

    if [[ -f "$pdir_p/${at_name}.patch" ]]; then
        say "Aplicando parche" "🩹" "${at_name}.patch"
        patch -Np1 -i "$pdir_p/${at_name}.patch" || return 1
    fi

    if [[ -d "$pdir_p/${at_name}" ]]; then
        shopt -s nullglob
        for p in "$pdir_p/${at_name}"/*.patch; do
            say "Aplicando parche" "🩹" "$(basename "$p")"
            patch -Np1 -i "$p" || return 1
        done
        shopt -u nullglob
    fi

    return 0
}

_fetch_upstream() {
    case "$at_kind" in
        local)
            local src_path="$at_url"
            [[ ! -d "$src_path" && -d "$ldir/develop/$src_path" ]] && src_path="$ldir/develop/$src_path"
            [[ -d "$src_path" ]] || say_e "Checkout local no encontrado" "$src_path"
            say "Fuente local OK" "📁" "$src_path"
            ;;

        git)
            local cache="$ldir/tarball/git/$at_name"
            mkdir -p "$ldir/tarball/git"
            if [[ ! -d "$cache/.git" ]]; then
                say "Clonando git" "🌿" "$at_url -> $cache"
                git clone "$at_url" "$cache" || return 1
            elif [[ "${CLUB_GIT_FETCH:-0}" == "1" ]]; then
                say "Actualizando git" "🌿" "$cache"
                git -C "$cache" fetch --all --tags || return 1
            else
                say "Git en caché" "✅" "$cache"
            fi
            ;;

        url)
            mkdir -p "$ldir/tarball"
            local cache="$ldir/tarball/$at_file"
            local legacy="$ldir/tarball/${at_name}-${at_ver}.${at_ext}"

            if [[ ! -f "$cache" && -f "$legacy" ]]; then
                cache="$legacy"
            fi

            if [[ -s "$cache" ]]; then
                say "En caché" "✅" "$(basename "$cache")"
            else
                local base_url="${at_url%."$at_ext"}"
                local base_file="${at_file%."$at_ext"}"
                local alt alt_url alt_file alt_cache

                # Si no se explicitó compresión (at_gnu), reutilizar primero si ya existe otra en caché
                if [[ -n "${at_fallbacks:-}" ]]; then
                    for alt in $at_fallbacks; do
                        alt_file="${base_file}.${alt}"
                        alt_cache="$ldir/tarball/$alt_file"
                        if [[ -s "$alt_cache" ]]; then
                            at_url="${base_url}.${alt}"
                            at_file="$alt_file"
                            at_ext="$alt"
                            say "En caché" "✅" "$(basename "$alt_cache")"
                            return 0
                        fi
                    done
                fi

                rm -f "$cache"
                say "Descargando" "🚚" "$at_url"
                if ! _download_atomic "$at_url" "$cache"; then
                    if [[ -n "${at_fallbacks:-}" ]]; then
                        local ok=0
                        for alt in $at_fallbacks; do
                            alt_url="${base_url}.${alt}"
                            alt_file="${base_file}.${alt}"
                            alt_cache="$ldir/tarball/$alt_file"
                            say_warn "Probando compresión alternativa" "$alt_url"
                            if _download_atomic "$alt_url" "$alt_cache"; then
                                at_url="$alt_url"
                                at_file="$alt_file"
                                at_ext="$alt"
                                ok=1
                                break
                            fi
                        done
                        (( ok )) || return 1
                    else
                        return 1
                    fi
                fi
            fi
            ;;

        *)
            say_e "Tipo de fuente desconocido" "$at_kind"
            ;;
    esac
}

_obtain_upstream() {
    local dest="$1"
    rm -rf "$dest"

    case "$at_kind" in
        local)
            local src_path="$at_url"
            [[ ! -d "$src_path" && -d "$ldir/develop/$src_path" ]] && src_path="$ldir/develop/$src_path"
            [[ -d "$src_path" ]] || say_e "Checkout local no encontrado" "$src_path"
            say "Copiando fuentes locales" "📁" "$src_path -> $dest"
            cp -a "$src_path" "$dest"
            ;;

        git)
            _fetch_upstream || return 1
            local cache="$ldir/tarball/git/$at_name"

            cp -a "$cache" "$dest"
            if [[ -n "$at_ref" ]]; then
                if ! git -C "$dest" checkout -q "$at_ref" 2>/dev/null; then
                    git -C "$cache" fetch --all --tags &&
                    cp -a "$cache/." "$dest/" &&
                    git -C "$dest" checkout -q "$at_ref" || return 1
                fi
            fi
            ;;

        url)
            _fetch_upstream || return 1
            local cache="$ldir/tarball/$at_file"
            local legacy="$ldir/tarball/${at_name}-${at_ver}.${at_ext}"
            [[ ! -f "$cache" && -f "$legacy" ]] && cache="$legacy"

            say "Descomprimiendo" "📦" "$(basename "$cache") -> $dest"
            _extract_archive "$cache" "$at_ext" "$dest" "$at_dir" || return 1
            ;;

        *)
            say_e "Tipo de fuente desconocido" "$at_kind"
            ;;
    esac
}

o() {
    mkdir -p "$sdir"
    local n
    n="$(_pkg_name)"
    local dest="$sdir/$n"
    local dev_dir=""

    # Reiniciar modo por defecto para que una receta anterior (meson/cmake) no contamine a una receta make pura
    cf_mode="configure"

    if dev_dir="$(_find_dev_dir)"; then
        at_dev="$dev_dir"
        rm -rf "$dest"
        say "Usando fuentes en desarrollo" "🛠️" "$dev_dir -> $dest"
        cp -a "$dev_dir" "$dest"
    else
        at_dev=""
        _obtain_upstream "$dest" || return 1
    fi

    cd "$dest" || say_e "No se encontraron fuentes en" "$dest"

    if [[ -z "$at_dev" ]]; then
        _apply_patches || return 1
    fi

    local inf
    inf="$(id_size "$dest")"
    say "Fuentes $n (${at_ver:-local}) listas ($inf)" "⛲" "$dest"

    if [[ "${arg0:-}" == "help" ]]; then
        say "Checking configure --help"
        ./configure --help | more
        exit 0
    fi
}

_macro_dev_setup() {
    local n
    n="$(_pkg_name)"
    local dev_dir="$ldir/develop/$n"
    mkdir -p "$ldir/develop"

    if [[ -d "$dev_dir" ]]; then
        say "Ya existe en desarrollo" "🛠️" "$dev_dir"
        [[ -d "$dev_dir/.git" ]] && git -C "$dev_dir" status -s
        return 0
    fi

    CLUB_NO_DEV=1 _obtain_upstream "$dev_dir" || return 1

    if [[ ! -d "$dev_dir/.git" ]] && command -v git >/dev/null 2>&1; then
        (
            cd "$dev_dir"
            git init -q &&
            git add -A &&
            git -c user.name="codeclub" -c user.email="dev@codeclub" commit -q -m "upstream ${at_ver:-base}"
        )
    fi

    say_ok "Listo para editar en develop/" "$dev_dir"
    say "Siguiente paso" "💡" "Edita $dev_dir y compila con install.sh; genera parche con modo 'patch'"
}

# ── 4. Cleanup & build directory helpers ────────────────────────────────────

di() {
    local w="${1:-$(_pkg_name)}"
    local cleaned=""

    if [[ -z "$w" ]]; then
        say_warn "Nombre de proyecto vacío para limpiar"
        return 1
    fi

    say "Cleaning build $w ..." "🚽"
    [[ -d "$sdir/$w" ]]        && rm -rf "$sdir/$w"        && cleaned=1
    [[ -d "$bdir/$w" ]]        && rm -rf "$bdir/$w"        && cleaned=1
    [[ -d "$bdir/layers/$w" ]] && rm -rf "$bdir/layers/$w" && cleaned=1

    [[ -z "$cleaned" ]] && say "All clean $w" "✨"
    return 0
}

bd() {
    local n
    n="$(_pkg_name)"
    if [[ -d "$bdir/$n" ]]; then
        cd "$bdir/$n" || return 1
    else
        mkdir -p "$sdir/$n"
        cd "$sdir/$n" || return 1
    fi
    say "to: $(pwd)"
}

wbd_on=""
wbd() {
    local n
    n="$(_pkg_name)"
    if [[ "${1:-}" == "no" ]]; then
        rm -rf "$bdir/$n"
        cd "$sdir/$n" || return 1
        return 0
    fi
    [[ -d "$bdir/$n" ]] && say "clean build dir" && rm -rf "$bdir/$n"
    mkdir -pv "$bdir/$n"
}

# ── 5. Universal configure / build / install (Autotools, Meson, CMake, Py, Cargo, Make) ──

ca() { cf "$@" && mo && mi; }
oc() { o && bd && cf "$@"; }
oa() { o && bd && cf "$@" && mo && mi; }

# Compatibilidad puntual con paquetes C/gnulib pre-C23 bajo GCC 15 (-std=gnu23) + glibc 2.43
c17() {
    local _old_cflags="${CFLAGS:-}"
    local _had_cflags=0
    [[ -v CFLAGS ]] && _had_cflags=1
    export CFLAGS="${CFLAGS:+$CFLAGS }-O2 -std=gnu17"
    "$@"
    local _rc=$?
    if (( _had_cflags )); then
        export CFLAGS="$_old_cflags"
    else
        unset CFLAGS
    fi
    return $_rc
}

cf_all=""
cf_mes_all=""
cf_reconf="0"
cf_auto="0"
cf_mode="configure"
mia="${mia:-}"

_has_arg_prefix() {
    local pfx="$1"
    shift
    local a
    for a in "$@"; do
        [[ "$a" == "$pfx"* ]] && return 0
    done
    return 1
}

# Meson configure (explícito o llamado desde cf)
msc() {
    local n
    n="$(_pkg_name)"
    local -a args=()
    if [[ -n "$cf_mes_all" ]]; then
        # shellcheck disable=SC2206
        args=($cf_mes_all)
    else
        _has_arg_prefix "--prefix=" "$@"    || args+=("--prefix=${opre:-/usr}")
        _has_arg_prefix "--buildtype=" "$@" || args+=("--buildtype=release")
    fi
    cf_mode="meson"
    say "Configure meson" "🪛" "${args[*]} $*"
    wbd && bd && _cw_run configure meson setup "${args[@]}" "$@" "$sdir/$n"
}

# CMake configure (usa Ninja automáticamente si está disponible)
cmc() {
    local n
    n="$(_pkg_name)"
    local -a args=()
    if command -v ninja >/dev/null 2>&1 && ! _has_arg_prefix "-G" "$@"; then
        args+=(-G Ninja)
    fi
    _has_arg_prefix "-DCMAKE_INSTALL_PREFIX=" "$@" || args+=("-DCMAKE_INSTALL_PREFIX=${opre:-/usr}")
    _has_arg_prefix "-DCMAKE_BUILD_TYPE=" "$@"     || args+=("-DCMAKE_BUILD_TYPE=Release")
    _has_arg_prefix "-DCMAKE_INSTALL_LIBDIR=" "$@" || args+=("-DCMAKE_INSTALL_LIBDIR=lib")

    cf_mode="cmake"
    say "Configure cmake" "🪛" "${args[*]} $*"
    wbd && bd && _cw_run configure cmake "${args[@]}" "$@" "$sdir/$n"
}

cf() {
    local n
    n="$(_pkg_name)"

    # 1. Meson (si meson está disponible, o si no hay ./configure como fallback en bootstrap temprano)
    if [[ -f "$sdir/$n/meson.build" ]] && { command -v meson >/dev/null 2>&1 || [[ ! -f "$sdir/$n/configure" ]]; }; then
        msc "$@"
        return $?
    fi

    # 2. Autoconf regen opcional
    if [[ "$cf_auto" == "1" ]]; then
        if [[ -f "$sdir/$n/autogen.sh" ]]; then
            ( cd "$sdir/$n" && ./autogen.sh ) || return 1
        elif [[ -f "$sdir/$n/configure.ac" ]]; then
            ( cd "$sdir/$n" && autoreconf -fi ) || return 1
        fi
    fi

    # 3. Autotools / ./configure (evaluación dinámica: no duplica --prefix ni --build en cross)
    if [[ -f "$sdir/$n/configure" ]]; then
        cf_last="$*"
        cf_mode="configure"
        local -a args=()
        if [[ -n "$cf_all" ]]; then
            # shellcheck disable=SC2206
            args=($cf_all)
        else
            _has_arg_prefix "--prefix=" "$@" || args+=("--prefix=${opre:-/usr}")
            if [[ -n "${otar:-}" ]] && ! _has_arg_prefix "--build=" "$@" && ! _has_arg_prefix "--host=" "$@" && ! _has_arg_prefix "--target=" "$@"; then
                args+=("--build=$otar")
            fi
        fi
        say "Configuring..." "🪛" "${args[*]} $*"
        bd && _cw_run configure "$sdir/$n/configure" "${args[@]}" "$@"
        return $?
    fi

    # 4. CMake
    if [[ -f "$sdir/$n/CMakeLists.txt" ]]; then
        cmc "$@"
        return $?
    fi

    # 5. Python (PEP 517)
    if [[ -f "$sdir/$n/pyproject.toml" || -f "$sdir/$n/setup.py" ]]; then
        cf_mode="python"
        say "Configure python" "🐍" "$sdir/$n"
        cd "$sdir/$n" || return 1
        return 0
    fi

    # 6. Cargo (Rust)
    if [[ -f "$sdir/$n/Cargo.toml" ]]; then
        cf_mode="cargo"
        say "Configure cargo" "🦀" "$sdir/$n"
        cd "$sdir/$n" || return 1
        return 0
    fi

    # 7. Makefile plano sin configure
    if [[ -f "$sdir/$n/Makefile" || -f "$sdir/$n/makefile" || -f "$sdir/$n/GNUmakefile" ]]; then
        cf_mode="make"
        say "Makefile detectado" "🛠️" "$sdir/$n"
        cd "$sdir/$n" || return 1
        return 0
    fi

    say_warn "No se detectó sistema de compilación en" "$sdir/$n"
    return 1
}

mo() {
    at_task="build"
    local j="${jobs:-$(nproc)}"
    say "Building..." "⚒️" "mode=$cf_mode -j$j $*"

    case "$cf_mode" in
        configure|make) _cw_run build make -j"$j" "$@" ;;
        meson)          _cw_run build ninja -j"$j" "$@" ;;
        cmake)          _cw_run build cmake --build . -j "$j" "$@" ;;
        python)         _cw_run build pip3 wheel -w dist --no-build-isolation --no-deps --no-cache-dir . "$@" ;;
        cargo)          _cw_run build cargo build --release "$@" ;;
        *)              return 1 ;;
    esac
}

mi() {
    at_task="install"
    say "Installing..." "📦" "mode=$cf_mode $* $mia"

    case "$cf_mode" in
        configure|make)
            # shellcheck disable=SC2086
            _cw_run install make "$@" $mia install
            ;;
        meson)
            if [[ -n "$mia" ]]; then
                # shellcheck disable=SC2086
                _cw_run install env $mia ninja "$@" install
            else
                _cw_run install ninja "$@" install
            fi
            ;;
        cmake)
            if [[ -n "$mia" ]]; then
                # shellcheck disable=SC2086
                _cw_run install env $mia cmake --install . "$@"
            else
                _cw_run install cmake --install . "$@"
            fi
            ;;
        python)
            _cw_run install pip3 install --no-index --find-links=dist --no-cache-dir --no-user --break-system-packages "$@"
            ;;
        cargo)
            _cw_run install cargo install --path . --root "${opre:-/usr}" --no-track "$@"
            ;;
        *)
            return 1
            ;;
    esac
}

# ── 6. Explicit builder shorthands (CMake, Meson, Make, Python, Cargo) ──────

# CMake + Ninja directo
cm()   { o && cmc "$@" && mo && mi; }
cmn()  { cm "$@"; }
cmn2() { cm "$@" && di; }

# Meson + Ninja directo
ms()   { o && msc "$@" && mo && mi; }
nin()  { ninja && ninja install; }

# Makefile plano directo: ej. at <url> && mk PREFIX=/usr
mk() {
    o && cf_mode="make" && mo "$@" && mi "$@"
}

# Python: wheel local (py / pipb) o instalación rápida PyPI (pipi)
pipb() {
    o && cf_mode="python" && mo && mi "$@"
}
py() {
    if [[ -n "${at_url:-}" ]]; then
        pipb "$@"
    else
        pipi "$@"
    fi
}
pipi() {
    [[ "$at_action" == "desc" ]] && return 1
    if [[ "$at_action" == "fetch" ]]; then
        say "PyPI (se descarga al instalar)" "🐍" "$*"
        return 0
    fi
    pip3 install --no-cache-dir --ignore-installed --break-system-packages "$@"
}

# Cargo directo
cg() {
    o && cf_mode="cargo" && mo "$@"
}

# ── 7. Multilib (32-bit) helpers & 64+32 one-liners ─────────────────────────

_install_lib32_destdir() {
    local sub="${1:-lib32}"
    local pre="${opre:-/usr}"
    local dst_dir="${pre}/lib32"
    mkdir -p "$dst_dir"
    cp -av "DESTDIR/${pre#/}/${sub}/"* "$dst_dir/"
}

# Meson 32-bit
mess32() {
    local pre="${opre:-/usr}"
    export LIBDIR32="$pre/lib32"
    PKG_CONFIG_PATH="" \
    PKG_CONFIG_LIBDIR="$LIBDIR32/pkgconfig:$pre/share/pkgconfig" \
    CC="gcc -m32" \
    CXX="g++ -m32" \
    CFLAGS="-m32" \
    CXXFLAGS="-m32" \
    LDFLAGS="-L$LIBDIR32 -Wl,-rpath-link,$LIBDIR32" \
    msc --libdir=lib32 "$@"
}

nin32() {
    ninja &&
    DESTDIR="$PWD/DESTDIR" ninja install &&
    _install_lib32_destdir lib32 &&
    rm -rf DESTDIR
}

mes32() { mess32 "$@" && nin32; }
ms32()  { mes32 "$@"; }

# CMake 32-bit
cm32() {
    local pre="${opre:-/usr}"
    local lib32="$pre/lib32"
    PKG_CONFIG_PATH="" \
    PKG_CONFIG_LIBDIR="$lib32/pkgconfig:$pre/share/pkgconfig" \
    CC="gcc -m32" \
    CXX="g++ -m32" \
    cmc \
        -DCMAKE_C_FLAGS="-m32" \
        -DCMAKE_CXX_FLAGS="-m32" \
        -DCMAKE_INSTALL_LIBDIR=lib32 \
        "$@" &&
    mo &&
    DESTDIR="$PWD/DESTDIR" cmake --install . &&
    _install_lib32_destdir lib32 &&
    rm -rf DESTDIR
}

cmn32() { o && cm32 "$@" && di; }

# Autotools / Make 32-bit
cf32() {
    local pre="${opre:-/usr}"
    PKG_CONFIG_PATH="" \
    PKG_CONFIG_LIBDIR="$pre/lib32/pkgconfig:$pre/share/pkgconfig" \
    CC="gcc -m32" \
    CXX="g++ -m32" \
    cf --libdir="$pre/lib32" "$@"
}

mo32() {
    CC="gcc -m32" CXX="g++ -m32" mo "$@"
}

mi32() {
    if [[ "$cf_mode" == "meson" ]]; then
        nin32
        return $?
    elif [[ "$cf_mode" == "cmake" ]]; then
        DESTDIR="$PWD/DESTDIR" cmake --install . &&
        _install_lib32_destdir lib32 &&
        rm -rf DESTDIR
        return $?
    fi
    mia="$* DESTDIR=$PWD/DESTDIR" mi &&
    _install_lib32_destdir lib32 &&
    rm -rf DESTDIR
}

mi32n() {
    mia="$* DESTDIR=$PWD/DESTDIR" mi &&
    _install_lib32_destdir lib &&
    rm -rf DESTDIR
}

a32()  { make clean && cf32 "$@" && mo32; }
ro32() { cf32 "$@" && mo; }

r32() {
    case "$cf_mode" in
        meson) mes32 "$@" ;;
        cmake) cm32 "$@" ;;
        *)     cf32 "$@" && mo && mi32 ;;
    esac
}

mk32() {
    make clean &&
    mo32 "$@" &&
    mi32n "$@"
}

# One-liner 64-bit + 32-bit según el sistema detectado: ej. at <url> && o2 --disable-static
oa32() {
    oa "$@" || return 1
    case "$cf_mode" in
        meson) mes32 "$@" ;;
        cmake) cm32 "$@" ;;
        make)  mk32 "$@" ;;
        *)     ( make distclean 2>/dev/null || make clean 2>/dev/null || true ) && r32 "$@" ;;
    esac
}
o2() { oa32 "$@"; }

# ── 8. Standard recipe shorthands (used across chapter/*.sh) ───────────────

r="oa --prefix=${opre:-/usr}"
ru="oa --prefix=${opre:-/usr}"
rud="oa --prefix=${opre:-/usr} --disable-static"
rx="oa --prefix=${opre:-/usr} --sysconfdir=/etc --localstatedir=/var --disable-static"
rxs="oa --prefix=${opre:-/usr} --sysconfdir=/etc --localstatedir=/var"
cx="cf --prefix=${opre:-/usr} --sysconfdir=/etc --localstatedir=/var --disable-static"
mu="oa"
mur="oa"
mu32="mes32"

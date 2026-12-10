#!/usr/bin/env bash
# codeclub upstream version discovery & safe recipe diff/patch tool
# Single source of truth: reads desktop/chapter/<chapter>.sh via at_action="desc".

set -uo pipefail

_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
. "$_dir/conf.sh"
. "$clib/show.sh"

usage() {
    cat <<EOF
Uso: $0 <capitulo | url> [proyecto|all] [check|diff|patch|apply|apply-all]

Modos:
  check (defecto)  Consulta upstream, valida HTTP HEAD (200) y muestra tabla de estado
  diff             Muestra diff unificado de las actualizaciones verificadas (sin escribir)
  patch            Guarda el diff verificado en $tdir/discover-<cap>.patch
  apply            Muestra diff por receta verificada y pregunta [s/N/t(odos)/q(uit)]
  apply-all        Aplica todas las actualizaciones verificadas [200] sin preguntar (alias: yes)

Ejemplos:
  $0 net                    # Comprueba todo el capítulo net
  $0 core bash              # Comprueba solo bash en core
  $0 net curl diff          # Muestra el diff verificado para curl
  $0 net apply              # Aplica actualizaciones verificadas interactivamente
  $0 net apply-all          # Aplica todas las verificadas de net directamente
  $0 https://.../foo-1.tar.xz   # Modo URL suelta (solo consulta)

Variables:
  CLUB_DISCOVER_PRE=0       1 para incluir prereleases (rc/alpha/beta/pre)
  CLUB_DISCOVER_REPOLOGY=1  0 para desactivar fallback a Repology API
  CLUB_YES=0                1 para aplicar sin confirmación en modo apply
  GITHUB_TOKEN              Opcional, evita límite de 60 req/h en GitHub API
EOF
}

arg1="${1:-}"
arg2="${2:-all}"
arg3="${3:-check}"

if [[ -z "$arg1" || "$arg1" == "-h" || "$arg1" == "--help" ]]; then
    usage
    exit 1
fi

# Atajo: `./discover.sh <cap> diff|patch|apply|apply-all|yes|check` (sin escribir "all")
if [[ "$arg1" != http://* && "$arg1" != https://* && "$arg1" != ftp://* ]]; then
    case "$arg2" in
        check|diff|patch|apply|apply-all|yes)
            arg3="$arg2"
            arg2="all"
            ;;
    esac
fi

case "$arg3" in
    check|diff|patch|apply) ;;
    apply-all|yes) arg3="apply"; export CLUB_YES=1 ;;
    *) say_e "Modo desconocido" "$arg3 (usa: check | diff | patch | apply | apply-all)" ;;
esac

tmp_tsv="$(mktemp /tmp/club-discover.XXXXXX.tsv)"
tmp_py="$(mktemp /tmp/club-discover.XXXXXX.py)"
trap 'rm -f "$tmp_tsv" "$tmp_py"' EXIT

chapter=""
chfile=""

if [[ "$arg1" == http://* || "$arg1" == https://* || "$arg1" == ftp://* ]]; then
    # Modo URL suelta (compatibilidad)
    (
        at_action="desc"
        say() { :; }
        . "$_dir/macro.sh"
        at "$arg1" >/dev/null 2>&1 || true
        printf '%s\t%s\t%s\t%s\t%s\t%s\n' \
            "${at_name:-url}" "${at_kind:-url}" "${at_name:-}" "${at_ver:-}" "${at_ext:-}" "${at_url:-$arg1}"
    ) > "$tmp_tsv"
    arg3="check"
else
    chapter="$arg1"
    chfile="$_dir/chapter/${chapter}.sh"
    [[ -f "$chfile" ]] || say_e "Capítulo no encontrado" "$chfile"

    if [[ "$arg2" == "all" ]]; then
        mapfile -t pkgs < <(grep -E '^\s*ins_[a-zA-Z0-9_]+\s*\(' "$chfile" | sed -E 's/^\s*ins_([a-zA-Z0-9_]+).*/\1/')
    else
        grep -Eq "^\s*ins_${arg2}\s*\(" "$chfile" || say_e "Receta no encontrada" "ins_${arg2} en $chfile"
        pkgs=("$arg2")
    fi

    (( ${#pkgs[@]} > 0 )) || say_e "Sin recetas en" "$chfile"

    say "Extrayendo metadatos de $chapter" "🔍" "${#pkgs[@]} receta(s) desde $(basename "$chfile")"

    # Extraer (pkg, kind, name, ver, ext, url) en subshell aislada con comandos de build anulados
    (
        say() { :; }
        say_ok() { :; }
        say_warn() { :; }
        say_e() { return 1; }
        . "$_dir/macro.sh"
        . "$chfile"

        # Blindaje: ningún comando con efectos secundarios puede ejecutarse durante desc
        o() { return 1; }; cf() { return 1; }; mo() { return 1; }; mi() { return 1; }
        oa() { return 1; }; ca() { return 1; }; oc() { return 1; }
        cm() { return 1; }; cmc() { return 1; }; ms() { return 1; }; msc() { return 1; }
        mk() { return 1; }; pipi() { return 1; }; py() { return 1; }; cg() { return 1; }
        mkdir() { return 1; }; rm() { return 1; }; cp() { return 1; }; ln() { return 1; }
        install() { return 1; }; make() { return 1; }; tar() { return 1; }

        # Envolver at() para registrar las líneas exactas de $chfile en el callstack (incl. helpers como at_gcc)
        eval "$(declare -f at | sed '1s/^at/_discover_real_at/')"
        at() {
            local _i _lines="" _src _ln
            for (( _i = 1; _i < ${#BASH_SOURCE[@]}; _i++ )); do
                _src="${BASH_SOURCE[$_i]}"
                if [[ "$_src" == "$chfile" ]]; then
                    _ln="${BASH_LINENO[$(( _i - 1 ))]}"
                    [[ -n "$_ln" && "$_ln" != "0" ]] && _lines="${_lines:+$_lines,}$_ln"
                fi
            done
            at_src_lines="$_lines"
            _discover_real_at "$@"
        }

        for fn in "${pkgs[@]}"; do
            (
                at_action="desc"
                at_kind="" at_name="" at_ver="" at_ext="" at_url="" at_src_lines=""
                project="$fn"
                "ins_$fn" >/dev/null 2>&1 || true
                printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
                    "$fn" "${at_kind:-}" "${at_name:-}" "${at_ver:-}" "${at_ext:-}" "${at_url:-}" "${at_src_lines:-}"
            )
        done
    ) > "$tmp_tsv"
fi

mkdir -p "$tdir"
patch_out="$tdir/discover-${chapter:-url}.patch"

cat > "$tmp_py" <<'PYEOF'
import difflib
import json
import os
import re
import subprocess
import sys
import urllib.parse

tsv_path, chfile, mode, patch_out = sys.argv[1:5]
ALLOW_PRE = os.environ.get("CLUB_DISCOVER_PRE", "0") == "1"
USE_REPOLOGY = os.environ.get("CLUB_DISCOVER_REPOLOGY", "1") == "1"
AUTO_YES = os.environ.get("CLUB_YES", "0") == "1"
GH_TOKEN = os.environ.get("GITHUB_TOKEN", "").strip()

PRE_RE = re.compile(
    r"(?i)(?:^|[-._])(alpha|beta|rc\d*|pre\d*|dev\d*|snapshot|nightly|test|post\d*)(?:[-._\d]|$)"
)
EXTS = ("tar.xz", "tar.gz", "tgz", "tar.bz2", "tbz2", "tar.zst", "tar.lz", "zip")

# Cache HTTP por ejecución para evitar repetir peticiones al mismo directorio/repo
_fetch_cache = {}
_head_cache = {}


def curl_get(url, headers=None, timeout=12):
    key = (url, tuple(headers or ()))
    if key in _fetch_cache:
        return _fetch_cache[key]
    cmd = ["curl", "-fsSL", "--max-time", str(timeout), "-A", "codeclub-discover/1.0"]
    for h in (headers or ()):
        cmd += ["-H", h]
    cmd.append(url)
    try:
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout + 3)
        out = res.stdout if res.returncode == 0 else None
    except Exception:
        out = None
    _fetch_cache[key] = out
    return out


def curl_check_url(url, timeout=10):
    if url in _head_cache:
        return _head_cache[url]
    # Intentar HEAD primero; si el servidor rechaza HEAD (405/403), probar GET 1 byte
    for extra in (["-I"], ["-r", "0-0"]):
        cmd = [
            "curl", "-fsSL", "--max-time", str(timeout),
            "-A", "codeclub-discover/1.0", "-o", "/dev/null",
        ] + extra + [url]
        try:
            res = subprocess.run(cmd, capture_output=True, timeout=timeout + 3)
            if res.returncode == 0:
                _head_cache[url] = True
                return True
        except Exception:
            pass
    _head_cache[url] = False
    return False


def is_prerelease(v):
    return bool(PRE_RE.search(v))


def ver_key(v):
    """Orden natural con semántica prerelease: 4.3.0-rc1 < 4.3.0 < 4.3.0p1."""
    m = PRE_RE.search(v)
    if m:
        base_str = v[: m.start()]
        pre_str = v[m.start() :]
        is_stable = 0
    else:
        base_str = v
        pre_str = ""
        is_stable = 1

    def tokenize(s):
        out = []
        for p in re.findall(r"\d+|[A-Za-z]+", s):
            out.append((1, int(p), "") if p.isdigit() else (0, 0, p.lower()))
        return out

    return (tokenize(base_str), is_stable, tokenize(pre_str))


def clean_version_token(raw, ref_ver=""):
    """Normaliza tags como v1.2.3, R_2_7_3, V3-6-2, zfs-2.4.1, release-77-1."""
    s = raw.strip()
    if not s:
        return None
    # Si el tag ya coincide con el estilo de ref_ver con prefijo literal, conservar estructura
    # Quitar prefijos comunes (v, V, release-, pkg-, etc.)
    # Caso especial R_2_7_3 o release-77-1 o V3-6-2
    if "_" in s and "." not in s and re.search(r"\d_\d", s):
        m = re.search(r"(\d+(?:_\d+)+)", s)
        if m:
            cand = m.group(1)
            return cand if "_" in ref_ver else cand.replace("_", ".")
    if "-" in ref_ver and "." not in ref_ver and re.search(r"\d-\d", s):
        m = re.search(r"(\d+(?:-\d+)+)", s)
        if m:
            return m.group(1)
    # Quitar prefijos conocidos tipo "v", "llvmorg-", "vulkan-sdk-", "zfs-", "curl-", "pcre2-"
    m = re.match(r"^(?:[A-Za-z][A-Za-z0-9+._-]*?[-_/])?v?(\d+(?:[._-]\d+)*(?:p\d+)?(?:-[A-Za-z0-9]+)?)$", s)
    if not m:
        return None
    v = m.group(1)
    if not ALLOW_PRE and is_prerelease(v) and not is_prerelease(ref_ver):
        return None
    return v


def same_shape(cand, ref):
    """Evita mezclar tags de series/componentes distintos (ej. 20250815 vs 1.2.3)."""
    if not ref:
        return True
    ref_nums = re.findall(r"\d+", ref)
    cand_nums = re.findall(r"\d+", cand)
    if not ref_nums or not cand_nums:
        return True
    # Si ref es fecha tipo 20240910 y cand es 1.2, o viceversa
    if (len(ref_nums[0]) >= 6) != (len(cand_nums[0]) >= 6):
        return False
    # Si ref tiene formato 3500400 (sqlite) y cand es 3.50.4
    if (len(ref_nums) == 1 and len(ref_nums[0]) >= 5) != (len(cand_nums) == 1 and len(cand_nums[0]) >= 5):
        return False
    return True


def discover_github(url, name, old_ver, ext):
    m = re.match(r"^https?://github\.com/([^/]+)/([^/]+)/(.+)$", url)
    if not m:
        return None, None, "github"
    owner, repo = m.group(1), m.group(2)
    headers = ["Accept: application/vnd.github+json"]
    if GH_TOKEN:
        headers.append(f"Authorization: Bearer {GH_TOKEN}")

    best_ver = None
    best_asset = None

    # 1. Releases
    body = curl_get(f"https://api.github.com/repos/{owner}/{repo}/releases?per_page=25", headers)
    if body:
        try:
            releases = json.loads(body)
        except Exception:
            releases = []
        if isinstance(releases, list):
            for rel in releases:
                if rel.get("draft"):
                    continue
                if rel.get("prerelease") and not ALLOW_PRE and not is_prerelease(old_ver):
                    continue
                tag = rel.get("tag_name") or ""
                v = clean_version_token(tag, old_ver)
                if not v or not same_shape(v, old_ver):
                    continue
                if best_ver is None or ver_key(v) > ver_key(best_ver):
                    best_ver = v
                    best_asset = None
                    # Buscar asset con misma extensión y nombre similar
                    for a in rel.get("assets") or []:
                        aname = a.get("name") or ""
                        aurl = a.get("browser_download_url") or ""
                        if aname.endswith(f".{ext}") and name.lower().replace("_", "-") in aname.lower():
                            best_asset = aurl
                            break
                    if not best_asset:
                        for a in rel.get("assets") or []:
                            aname = a.get("name") or ""
                            aurl = a.get("browser_download_url") or ""
                            if any(aname.endswith(f".{e}") for e in EXTS) and name.lower().replace("_", "-") in aname.lower():
                                best_asset = aurl
                                break

    # 2. Fallback a tags si no hubo releases (muy común: vim, xclip, libwebp, etc.)
    if not best_ver:
        body = curl_get(f"https://api.github.com/repos/{owner}/{repo}/tags?per_page=40", headers)
        if body:
            try:
                tags = json.loads(body)
            except Exception:
                tags = []
            if isinstance(tags, list):
                for t in tags:
                    tag = t.get("name") or ""
                    v = clean_version_token(tag, old_ver)
                    if not v or not same_shape(v, old_ver):
                        continue
                    if best_ver is None or ver_key(v) > ver_key(best_ver):
                        best_ver = v

    return best_ver, best_asset, "github"


def discover_gitlab(url, name, old_ver, ext):
    m = re.match(r"^https?://([^/]+)/(.+?)/-/(?:archive|releases)/", url)
    if not m:
        return None, None, "gitlab"
    host, proj_path = m.group(1), m.group(2)
    enc = urllib.parse.quote(proj_path, safe="")
    best_ver = None

    for ep in ("releases?per_page=25", "repository/tags?per_page=40"):
        body = curl_get(f"https://{host}/api/v4/projects/{enc}/{ep}")
        if not body:
            continue
        try:
            items = json.loads(body)
        except Exception:
            items = []
        if not isinstance(items, list):
            continue
        for it in items:
            tag = it.get("tag_name") or it.get("name") or ""
            v = clean_version_token(tag, old_ver)
            if not v or not same_shape(v, old_ver):
                continue
            if best_ver is None or ver_key(v) > ver_key(best_ver):
                best_ver = v
        if best_ver:
            break

    return best_ver, None, f"gitlab:{host}"


def _list_dir_hrefs(dir_url):
    html = curl_get(dir_url)
    if not html:
        return []
    return re.findall(r'href=["\']([^"\']+)["\']', html, flags=re.IGNORECASE)


def _find_latest_in_dir(dir_url, pkg_prefix, old_ver, ext):
    hrefs = _list_dir_hrefs(dir_url)
    if not hrefs:
        return None, None

    # Escapar prefijo del archivo (p.ej. "Python" o "util-linux" o "libX11")
    pfx_re = re.escape(pkg_prefix)
    ext_alt = "|".join(re.escape(e) for e in EXTS)
    pat = re.compile(rf"^(?:.*/)?{pfx_re}[-_]v?(\d[^/]*?)\.({ext_alt})$")

    best_ver = None
    best_url = None
    best_ext_match = False

    for h in hrefs:
        h_clean = h.split("?", 1)[0].split("#", 1)[0]
        if any(h_clean.endswith(bad) for bad in (".sig", ".asc", ".sha256", ".sha512", ".md5")):
            continue
        m = pat.match(h_clean)
        if not m:
            continue
        v, found_ext = m.group(1), m.group(2)
        if not ALLOW_PRE and is_prerelease(v) and not is_prerelease(old_ver):
            continue
        if not same_shape(v, old_ver):
            continue
        cand_url = urllib.parse.urljoin(dir_url, h_clean)
        is_same_ext = (found_ext == ext)
        if (
            best_ver is None
            or ver_key(v) > ver_key(best_ver)
            or (ver_key(v) == ver_key(best_ver) and is_same_ext and not best_ext_match)
        ):
            best_ver = v
            best_url = cand_url
            best_ext_match = is_same_ext

    return best_ver, best_url


def discover_dir(url, name, old_ver, ext):
    clean_u = url.split("?", 1)[0]
    dir_url, filename = clean_u.rsplit("/", 1)
    dir_url += "/"

    # Extraer prefijo exacto del nombre de archivo (antes de -<ver>)
    stem = filename[: -(len(ext) + 1)] if filename.endswith("." + ext) else filename
    m_pfx = re.match(r"^([A-Za-z0-9][A-Za-z0-9+.]*(?:[-_][A-Za-z][A-Za-z0-9+.]*)*)[-_]v?\d", stem)
    pkg_prefix = m_pfx.group(1) if m_pfx else name

    # Comprobar si el directorio contenedor lleva la versión (ej. /2.86/, /v2.42/, /gcc-15.2.0/, /3.13.7/)
    trimmed = dir_url.rstrip("/")
    parent_url, last_seg = trimmed.rsplit("/", 1)
    parent_url += "/"
    seg_match = re.match(r"^([A-Za-z0-9+._-]*?[-_/]?v?)(\d+(?:\.\d+)*)$", last_seg)

    if seg_match and old_ver and (seg_match.group(2) in old_ver or old_ver.startswith(seg_match.group(2))):
        seg_prefix, seg_ver = seg_match.group(1), seg_match.group(2)
        parent_hrefs = _list_dir_hrefs(parent_url)
        best_sub = None
        best_sub_ver = None
        sub_re = re.compile(rf"^(?:.*/)?({re.escape(seg_prefix)}(\d+(?:\.\d+)*))/?$")
        for h in parent_hrefs:
            h_clean = h.split("?", 1)[0]
            sm = sub_re.match(h_clean)
            if not sm:
                continue
            sv = sm.group(2)
            # En GNOME/GTK/etc., evitar ramas impares de desarrollo si old_ver es par? Solo filtrar pre.
            if not ALLOW_PRE and is_prerelease(sv):
                continue
            if not same_shape(sv, seg_ver):
                continue
            if best_sub_ver is None or ver_key(sv) > ver_key(best_sub_ver):
                best_sub_ver = sv
                best_sub = urllib.parse.urljoin(parent_url, sm.group(1).rstrip("/") + "/")

        if best_sub:
            v, u = _find_latest_in_dir(best_sub, pkg_prefix, old_ver, ext)
            if v:
                return v, u, "dir-parent"

    v, u = _find_latest_in_dir(dir_url, pkg_prefix, old_ver, ext)
    return v, u, "dir"


def discover_repology(pkg, name, old_ver):
    if not USE_REPOLOGY:
        return None, None, "repology"
    tried = []
    for cand_name in (name.lower(), pkg.lower().replace("_", "-")):
        if not cand_name or cand_name in tried:
            continue
        tried.append(cand_name)
        body = curl_get(f"https://repology.org/api/v1/project/{urllib.parse.quote(cand_name)}")
        if not body:
            continue
        try:
            items = json.loads(body)
        except Exception:
            continue
        if not isinstance(items, list):
            continue
        newest = []
        for it in items:
            if it.get("status") == "newest":
                v = it.get("version") or ""
                if v and (ALLOW_PRE or not is_prerelease(v)) and same_shape(v, old_ver):
                    newest.append(v)
        if newest:
            newest.sort(key=ver_key)
            return newest[-1], None, "repology"
    return None, None, "repology"


def majmin(v):
    parts = re.findall(r"\d+", v)
    return f"{parts[0]}.{parts[1]}" if len(parts) >= 2 else ""


def build_candidate_urls(old_url, old_ver, new_ver, ext, direct_url=None):
    cands = []
    if direct_url:
        cands.append(direct_url)

    # 1. Reemplazo directo de old_ver -> new_ver (y de major.minor si aparece en subdirectorio)
    if old_ver and old_ver in old_url:
        u = old_url.replace(old_ver, new_ver)
        old_mm, new_mm = majmin(old_ver), majmin(new_ver)
        if old_mm and new_mm and old_mm != new_mm:
            u = re.sub(rf"(/v?){re.escape(old_mm)}(/)", lambda m: f"{m.group(1)}{new_mm}{m.group(2)}", u)
        cands.append(u)
        # Variantes de extensión comunes si el upstream migró de .tar.gz a .tar.xz o viceversa
        for alt_ext in ("tar.xz", "tar.gz", "tar.bz2"):
            if alt_ext != ext and u.endswith("." + ext):
                cands.append(u[: -(len(ext))] + alt_ext)

    # 2. Caso tags con guiones bajos/medios en la URL (ej. R_2_7_3 -> R_2_7_4, V3-6-2)
    old_u = old_ver.replace(".", "_")
    new_u = new_ver.replace(".", "_")
    if old_u != old_ver and old_u in old_url:
        cands.append(old_url.replace(old_u, new_u).replace(old_ver, new_ver))

    # Deduplicar manteniendo orden
    seen = set()
    uniq = []
    for c in cands:
        if c and c not in seen:
            seen.add(c)
            uniq.append(c)
    return uniq


def discover_one(pkg, name, old_ver, ext, url):
    host = urllib.parse.urlparse(url).netloc.lower()
    new_ver = direct_url = src = None

    if host == "github.com":
        new_ver, direct_url, src = discover_github(url, name, old_ver, ext)
    elif "gitlab" in host or host in ("code.videolan.org", "salsa.debian.org"):
        new_ver, direct_url, src = discover_gitlab(url, name, old_ver, ext)
    elif "sourceforge.net" not in host and "bitbucket.org" not in host:
        new_ver, direct_url, src = discover_dir(url, name, old_ver, ext)

    if not new_ver:
        new_ver, direct_url, src = discover_repology(pkg, name, old_ver)

    if not new_ver:
        return "unknown", old_ver, None, src or "none"

    if ver_key(new_ver) <= ver_key(old_ver):
        return "ok", new_ver, url, src

    for cand_url in build_candidate_urls(url, old_ver, new_ver, ext, direct_url):
        if curl_check_url(cand_url):
            return "verified", new_ver, cand_url, src

    return "manual", new_ver, None, src


def find_func_span(lines, pkg):
    start_re = re.compile(rf"^\s*ins_{re.escape(pkg)}\s*\(\s*\)\s*\{{")
    start = None
    for i, ln in enumerate(lines):
        if start_re.match(ln):
            start = i
            break
    if start is None:
        return None
    # Receta de una sola línea: ins_foo() { xlib 1.2.3; }
    if lines[start].rstrip().endswith("}"):
        return (start, start)
    for j in range(start + 1, len(lines)):
        if re.match(r"^\}\s*$", lines[j]):
            return (start, j)
    return None


def _replace_ver_token(text, old_v, new_v):
    if not old_v or old_v == new_v:
        return text
    return re.sub(rf"(?<![0-9.]){re.escape(old_v)}(?![0-9.])", lambda _: new_v, text)


def _patch_decl_line(ln, old_ver, new_ver, old_url, new_url):
    old_u = old_ver.replace(".", "_")
    new_u = new_ver.replace(".", "_")
    upd = ln
    if old_url and old_url in upd and new_url:
        # Reemplazar URL exacta y solo aplicar reemplazo de token fuera de ella (args opcionales de `at`)
        before, after = upd.split(old_url, 1)
        after = _replace_ver_token(after, old_ver, new_ver)
        if old_u != old_ver:
            after = _replace_ver_token(after, old_u, new_u)
        upd = before + new_url + after
    else:
        # Recetas con macros cortas: at_gnu <pkg> <ver>, xlib <ver>, xapp <ver>, xfont <ver>
        upd = _replace_ver_token(upd, old_ver, new_ver)
        if old_u != old_ver:
            upd = _replace_ver_token(upd, old_u, new_u)
    return upd


def _find_enclosing_func(lines, idx):
    func_re = re.compile(r"^\s*([a-zA-Z_][a-zA-Z0-9_]*)\s*\(\s*\)\s*\{")
    for i in range(idx, -1, -1):
        m = func_re.match(lines[i])
        if m:
            name = m.group(1)
            end = i
            if not lines[i].rstrip().endswith("}"):
                for j in range(i + 1, len(lines)):
                    if re.match(r"^\}\s*$", lines[j]):
                        end = j
                        break
            if i <= idx <= end:
                return name, i, end
            return None, None, None
    return None, None, None


def patch_func_lines(lines, pkg, old_ver, new_ver, old_url, new_url, src_lines=None):
    span = find_func_span(lines, pkg)
    if not span:
        return None, [], None
    s, e = span
    new_lines = list(lines)
    decl_re = re.compile(r"\b(at|at_gnu|ato|xlib|xapp|xfont)\b")
    changed = False
    extra_mentions = []
    target_note = None

    old_mm = majmin(old_ver)

    def _scan_extra(start_i, end_i, skip_idx=None):
        for i in range(start_i, end_i + 1):
            if skip_idx is not None and i == skip_idx:
                continue
            ln = new_lines[i]
            if decl_re.search(ln):
                continue
            if (old_ver and re.search(rf"(?<![0-9.]){re.escape(old_ver)}(?![0-9.])", ln)) or (
                old_mm and len(old_mm) >= 3 and re.search(rf"(?<![0-9.]){re.escape(old_mm)}(?![0-9.])", ln)
            ):
                extra_mentions.append((i + 1, ln.rstrip()))

    # 1. Buscar primero dentro de ins_<pkg>() (cubre recetas directas y helpers tipo xlib/xapp/xfont)
    for idx in range(s, e + 1):
        ln = new_lines[idx]
        if decl_re.search(ln):
            upd = _patch_decl_line(ln, old_ver, new_ver, old_url, new_url)
            if upd != ln:
                new_lines[idx] = upd
                changed = True

    _scan_extra(s, e)

    # 2. Si no hubo cambio dentro de ins_<pkg>(), usar el callstack real capturado por BASH_LINENO
    #    (ej. at_gcc() en stage1.sh compartido por ins_gcc1 e ins_gcc2)
    if not changed and src_lines:
        for lineno in src_lines:
            idx = lineno - 1
            if idx < 0 or idx >= len(new_lines):
                continue
            if s <= idx <= e:
                continue
            ln = new_lines[idx]
            if decl_re.search(ln):
                upd = _patch_decl_line(ln, old_ver, new_ver, old_url, new_url)
                if upd != ln:
                    new_lines[idx] = upd
                    changed = True
                    fname, fs, fe = _find_enclosing_func(new_lines, idx)
                    if fname:
                        target_note = f"vía {fname}() L{lineno}"
                        _scan_extra(fs, fe, skip_idx=idx)
                    else:
                        target_note = f"vía L{lineno}"
                    break

    return (new_lines if changed else None), extra_mentions, target_note


# ── Ejecución principal ──────────────────────────────────────────────────────

rows = []
with open(tsv_path, encoding="utf-8") as fh:
    for raw in fh:
        raw = raw.rstrip("\n")
        if not raw:
            continue
        parts = raw.split("\t")
        while len(parts) < 7:
            parts.append("")
        rows.append(parts[:7])

results = []
print(f"\n{'Receta':<24} {'Actual':<14} {'Upstream':<14} {'Estado':<16} {'Fuente'}")
print("-" * 86)

for pkg, kind, name, old_ver, ext, url, src_lines_raw in rows:
    if kind != "url" or not url or not old_ver:
        print(f"{pkg:<24} {old_ver or '-':<14} {'-':<14} {'⏭️  skip/local':<16} {kind or 'none'}")
        continue

    src_lines = [int(x) for x in src_lines_raw.split(",") if x.isdigit()]
    status, new_ver, new_url, src = discover_one(pkg, name or pkg, old_ver, ext, url)
    badge = {
        "ok":       "👍 al día",
        "verified": "✅ update(200)",
        "manual":   "⚠️  manual(404)",
        "unknown":  "❓ sin datos",
    }[status]
    up_disp = new_ver if status != "unknown" else "?"
    print(f"{pkg:<24} {old_ver:<14} {up_disp:<14} {badge:<16} {src}")
    results.append({
        "pkg": pkg, "name": name, "old_ver": old_ver, "new_ver": new_ver,
        "old_url": url, "new_url": new_url, "status": status, "src": src,
        "src_lines": src_lines,
    })

verified = [r for r in results if r["status"] == "verified"]
manual = [r for r in results if r["status"] == "manual"]
print("-" * 86)
print(f"Resumen: {len(verified)} verificada(s) [200] · {len(manual)} manual(es) · {len(results) - len(verified) - len(manual)} al día/sin datos")

if manual:
    print("\n⚠️  Requieren revisión manual (URL no previsible):")
    for r in manual:
        print(f"   - {r['pkg']}: {r['old_ver']} -> {r['new_ver']}  ({r['old_url']})")

if mode == "check" or not chfile or not verified:
    sys.exit(0)

with open(chfile, encoding="utf-8") as fh:
    orig_lines = fh.readlines()

if mode in ("diff", "patch"):
    cur_lines = list(orig_lines)
    all_warnings = []
    for r in verified:
        nxt, warns, _note = patch_func_lines(
            cur_lines, r["pkg"], r["old_ver"], r["new_ver"], r["old_url"], r["new_url"], r["src_lines"]
        )
        if nxt is not None:
            cur_lines = nxt
        if warns:
            all_warnings.append((r["pkg"], warns))

    diff_txt = "".join(difflib.unified_diff(orig_lines, cur_lines, fromfile=chfile, tofile=chfile))
    if not diff_txt:
        print("\nℹ️  Sin cambios aplicables automáticamente.")
        sys.exit(0)

    if mode == "diff":
        print("\n" + diff_txt)
    else:
        with open(patch_out, "w", encoding="utf-8") as out:
            out.write(diff_txt)
        print(f"\n🩹 Parche guardado en: {patch_out}")
        print(f"   Revisa con: cat {patch_out}")
        print(f"   Aplica con: git apply {patch_out}")

    if all_warnings:
        print("\n⚠️  Atención: la versión antigua también aparece en el cuerpo de estas recetas:")
        for pkg, warns in all_warnings:
            for lineno, txt in warns:
                print(f"   - ins_{pkg}() L{lineno}: {txt.strip()}")

elif mode == "apply":
    cur_lines = list(orig_lines)
    applied = 0
    apply_rest = AUTO_YES

    def ask_user(prompt):
        try:
            if sys.stdin.isatty():
                return input(prompt).strip().lower()
            try:
                with open("/dev/tty", "r+", encoding="utf-8") as tty:
                    tty.write(prompt)
                    tty.flush()
                    return tty.readline().strip().lower()
            except OSError:
                return input(prompt).strip().lower()
        except EOFError:
            return "n"

    for r in verified:
        nxt, warns, note = patch_func_lines(
            cur_lines, r["pkg"], r["old_ver"], r["new_ver"], r["old_url"], r["new_url"], r["src_lines"]
        )
        if nxt is None:
            continue
        diff_txt = "".join(difflib.unified_diff(cur_lines, nxt, fromfile=chfile, tofile=chfile))
        label = f"{r['pkg']} ({note})" if note else r["pkg"]
        print(f"\n── {label} ({r['old_ver']} -> {r['new_ver']}) ──")
        print(diff_txt, end="")
        if warns:
            print(f"⚠️  Versión también referenciada en el cuerpo de ins_{r['pkg']}():")
            for lineno, txt in warns:
                print(f"   L{lineno}: {txt.strip()}")
        if apply_rest:
            ans = "s"
        else:
            ans = ask_user(f"¿Aplicar cambio a {label}? [s/N/t(odos)/q(uit)]: ")
        if ans in ("t", "a", "all", "todos"):
            apply_rest = True
            ans = "s"
        elif ans in ("q", "quit"):
            break
        if ans in ("s", "y"):
            cur_lines = nxt
            applied += 1

    if applied:
        with open(chfile, "w", encoding="utf-8") as fh:
            fh.writelines(cur_lines)
        print(f"\n✅ Aplicadas {applied} actualización(es) en {chfile} (revisa con git diff).")
    else:
        print("\n⏸️  Sin cambios aplicados.")
PYEOF

python3 "$tmp_py" "$tmp_tsv" "$chfile" "$arg3" "$patch_out"

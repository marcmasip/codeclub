#!/usr/bin/env bash
# Inspect package URLs & versions defined in desktop/chapter/<chapter>.sh

_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
. "$_dir/conf.sh"
. "$clib/show.sh"

chapter="${1:-}"
project="${2:-all}"

if [[ -z "$chapter" ]]; then
    echo "Uso: $0 <capitulo> [proyecto|all]"
    exit 1
fi

chfile="$_dir/chapter/${chapter}.sh"
[[ -f "$chfile" ]] || say_e "Capítulo no encontrado" "$chfile"

installs=$(grep -E '^\s*ins_[a-zA-Z0-9_]+\s*\(' "$chfile" | sed -E 's/^\s*ins_([a-zA-Z0-9_]+).*/\1/')
[[ -n "$installs" ]] || { say_warn "Sin funciones ins_*()" "$chfile"; exit 0; }

say "Loading chapter: $chapter" "📦"
at_action="desc"
at_discover=0
. "$_dir/macro.sh"
. "$chfile"

# Blindaje: ningún comando con efectos secundarios puede ejecutarse durante desc
o() { return 1; }; cf() { return 1; }; mo() { return 1; }; mi() { return 1; }
oa() { return 1; }; ca() { return 1; }; oc() { return 1; }
cm() { return 1; }; cmc() { return 1; }; ms() { return 1; }; msc() { return 1; }
mk() { return 1; }; pipi() { return 1; }; py() { return 1; }; cg() { return 1; }
mkdir() { return 1; }; rm() { return 1; }; cp() { return 1; }; ln() { return 1; }
install() { return 1; }; make() { return 1; }; tar() { return 1; }

if [[ "$project" == "all" ]]; then
    for f in $installs; do
        project="$f"
        "ins_$f" || true
    done
else
    "ins_$project" || true
fi

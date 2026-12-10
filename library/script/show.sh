#!/usr/bin/env bash

[[ -n "${_CLUB_SHOW_LOADED:-}" ]] && return 0
_CLUB_SHOW_LOADED=1

c_rst="\e[0m"    # reset
c_br="\e[1m"     # bright (bold)
c_dim="\e[2m"    # dim (grey)
c_ita="\e[3m"    # italic
c_und="\e[4m"    # underline

c_red="\e[31m"
c_green="\e[32m"
c_yellow="\e[33m"
c_blue="\e[34m"
c_magenta="\e[35m"
c_cyan="\e[36m"
c_white="\e[37m"

say() {
    local title="$1"
    local emoji="${2:-}" 
    local desc="${3:-}"
    local indent="    " 
    
   # [[ "$emoji" != "  " ]] && emoji=" $emoji "
    
    [[ -z "$emoji" ]] && emoji="🧾"

    if [[ -n "$desc" ]]; then
        # formato completo (3 args)
        echo -e "  $emoji  | $c_br$title$c_rst"
        echo -e " $indent | $c_dim$c_ita$desc$c_rst"
    else
        # formato simple (1 o 2 args)
        echo -e "  $emoji  | $c_br$title$c_rst"
    fi
}

saydir() {
    local path="${1:-.}" 
    local name emoji desc
    
    if [[ ! -e "$path" ]]; then
        say "no existe" "❌" "$path"
        return 1
    fi
    
    name=$(basename "$path")
    
    if [[ -d "$path" ]]; then
        emoji="📁"
        local items=$(ls -1A "$path" | wc -l)
        local size=$(du -sh "$path" | cut -f1)
        desc="$items items | $size"
        
    elif [[ -f "$path" ]]; then
        emoji="📄"
        local size=$(du -sh "$path" | cut -f1)
        desc="$size"
    else
        emoji="❓"
        name="$name (tipo desconocido)"
        desc="ruta: $path"
    fi
    
    say "$name" "$emoji" "$desc"
}

saydev() {
    local path="${1:-/}" 
    local emoji="💾"
    local name desc
    
    local df_out=$(df -P "$path" 2>/dev/null | tail -n 1)
    if [[ -z "$df_out" ]]; then
        say "no se pudo leer" "❌" "$path"
        return 1
    fi

    local dev_name=$(echo "$df_out" | awk '{print $1}')
    local mpoint=$(echo "$df_out" | awk '{print $6}')
    
    local df_human=$(df -hP "$path" | tail -n 1)
    local size=$(echo "$df_human" | awk '{print $2}')
    local free=$(echo "$df_human" | awk '{print $4}')
    local perc=$(echo "$df_human" | awk '{print $5}')

    name="$dev_name (en $mpoint)"
    desc="$free libres de $size ($perc usados)"
    
    local dev_base=$(basename "$dev_name")
    if [[ -b "$dev_name" && -f "/proc/diskstats" ]]; then
        local stats=$(grep -w "$dev_base" /proc/diskstats)
        if [[ -n "$stats" ]]; then
            local r_kb=$(( $(echo "$stats" | awk '{print $6}') / 2 ))
            local w_kb=$(( $(echo "$stats" | awk '{print $10}') / 2 ))
            desc="$desc | ${r_kb}K leídos / ${w_kb}K escritos (total)"
        fi
    fi

    say "$name" "$emoji" "$desc"
}

sayproc() {
    local name="$1"
    if [[ -z "$name" ]]; then
        say "uso: sayproc <nombre>" "🧠"
        return 1
    fi
    
    local emoji="⚙️"
    local procs=$(ps aux | grep "$name" | grep -v "grep")
    
    if [[ -z "$procs" ]]; then
        say "$name (0 encontrados)" "$emoji" "no hay procesos activos"
        return
    fi
    
    local count=$(echo "$procs" | wc -l)
    local stats=$(echo "$procs" | awk '{ cpu+=$3; mem+=$6 } END { print cpu, mem }')
    local cpu=$(echo "$stats" | awk '{print $1}')
    local mem_kb=$(echo "$stats" | awk '{print $2}')
    
    local mem_human
    if (( mem_kb > 1024 )); then
        mem_human="$((mem_kb / 1024)) MB"
    else
        mem_human="${mem_kb} KB"
    fi

    say "$name ($count encontrados)" "$emoji" "cpu: $cpu% | mem: $mem_human (rss total)"
}

say_ok() { say "$1" "✅" "${2:-}"; }
say_warn() { say "$1" "⚠️" "${2:-}" >&2; }
say_e() {
    say "$1" "❌" "${2:-error fatal}" >&2
    exit 1
}
say_line() {
    echo -e "\n$c_dim------------------------------------------------------$c_rst\n"
}

show_color() {
    case "$1" in
        c) echo -ne "\e[1;36m" ;; # cyan
        l) echo -ne "\e[1;35m" ;; # magenta
        u) echo -ne "\e[1;33m" ;; # yellow
        b) echo -ne "\e[1;32m" ;; # green
        *) echo -ne "$c_rst" ;;
    esac
}

show_confirm() {
    local prompt="$1"
    local response

    read -r -p "$prompt [s/N]: " response

    case "$response" in
        [sS][iI]|[sS]|[yY][eE][sS]|[yY])
            return 0 # El usuario confirmó (Sí / Yes)
            ;;
        *)
            return 1
            ;;
    esac
}
if [[ -z "${CLUB_QUIET:-}" ]]; then
    say "$0" "📜" "Codeclub level.3"
fi

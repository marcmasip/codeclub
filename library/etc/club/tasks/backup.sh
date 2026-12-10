#!/bin/sh
# /etc/club/tasks/backup.sh - Snapshots ZFS, replicación incremental multi-destino y purga
# Contrato PR-200 (unit.sh):
#   backup.sh start          Ciclo completo: snap -> sync (todos los destinos) -> purge
#   backup.sh start snap     Solo crear snapshots diarios en datasets elegibles
#   backup.sh start sync [target]   Solo replicar a todos los destinos (o uno concreto)
#   backup.sh start purge [target]  Solo purgar snapshots vencidos (origen + destinos)
#   backup.sh status         Informe de salud del pool, proyectos, snapshots y destinos
#
# Propiedad ZFS por dataset: club:backup=on|off
#   - Si no está definida ('-'): incluye todo salvo */run y */tmp.
#   - Bookmarks (0 bytes) por destino en origen: purgar tras 2-3 días nunca rompe deltas remotos.
#   - Recibe con -s -F -u -x mountpoint (reanudable tras cortes WAN, sin colisión de mountpoint).

CLUB_ETC="${CLUB_ETC:-/etc/club}"
CLUB_RUN="${CLUB_RUN:-/run/club}"
CLUB_VAR="${CLUB_VAR:-/var/club}"
CLUB_LOG="${CLUB_LOG:-/var/log/club}"
. "$CLUB_ETC/lib.sh"
club_load_conf

_BACKUP_ARG="${3:-}"
_LOCK_DIR="$CLUB_RUN/backup.lock"
_IMPORTED_POOL=""
_LOG_FILE=""

# ── Helpers generales ────────────────────────────────────────────────────────

_bkp_log() {
    _msg="$1"
    _line="[$(club_now)] $_msg"
    printf '%s\n' "$_line"
    if [ -n "$_LOG_FILE" ]; then
        printf '%s\n' "$_line" >> "$_LOG_FILE" 2>/dev/null || true
    fi
}

_bkp_init_log() {
    _ldir="$(club_log_dir)"
    _LOG_FILE="$_ldir/backup.log"
}

_bkp_resolve_pool() {
    # 1. CLUB_ZFS_POOL en host.conf (primer token si hay varios)
    if [ -n "${CLUB_ZFS_POOL:-}" ]; then
        # shellcheck disable=SC2086
        set -- $CLUB_ZFS_POOL
        printf '%s' "$1"
        return 0
    fi
    # 2. Retrocompatibilidad con /etc/data-pool
    if [ -r /etc/data-pool ]; then
        _p="$(tr -d '[:space:]' < /etc/data-pool 2>/dev/null || true)"
        if [ -n "$_p" ]; then
            printf '%s' "$_p"
            return 0
        fi
    fi
    # 3. Autodescubrimiento del pool que contenga $CLUB_ZFS_HOMES
    command -v zpool >/dev/null 2>&1 || return 1
    _homes_rel="${CLUB_ZFS_HOMES:-homes}"
    for _p in $(zpool list -H -o name 2>/dev/null); do
        if zfs list -H -o name "${_p}/${_homes_rel}" >/dev/null 2>&1; then
            printf '%s' "$_p"
            return 0
        fi
    done
    return 1
}

_bkp_require_zfs() {
    command -v zfs >/dev/null 2>&1 && command -v zpool >/dev/null 2>&1 || {
        say_warn "ZFS no disponible en este host"
        return 1
    }
    _POOL="$(_bkp_resolve_pool)" || {
        say_warn "Pool ZFS no configurado ni detectado" "define CLUB_ZFS_POOL en /etc/club/local/host.conf"
        return 1
    }
    _HOMES="${_POOL}/${CLUB_ZFS_HOMES:-homes}"
    if ! zfs list -H -o name "$_HOMES" >/dev/null 2>&1; then
        say_err "Dataset padre ausente" "$_HOMES"
        return 1
    fi
    _PREFIX="${CLUB_BACKUP_PREFIX:-daily-}"
    _TODAY="$(date +%Y-%m-%d)"
    _TAG="${_PREFIX}${_TODAY}"
    return 0
}

_bkp_export_imported() {
    if [ -n "$_IMPORTED_POOL" ]; then
        _bkp_log "Exportando pool temporal '$_IMPORTED_POOL'..."
        if zpool export "$_IMPORTED_POOL" 2>/dev/null; then
            _bkp_log "Pool '$_IMPORTED_POOL' exportada correctamente."
        else
            _bkp_log "WARN: No se pudo exportar '$_IMPORTED_POOL'."
            club_error_report "backup" "$_IMPORTED_POOL" "No se pudo exportar pool temporal tras backup" "$_LOG_FILE"
        fi
        _IMPORTED_POOL=""
    fi
}

_bkp_cleanup() {
    _bkp_export_imported
    rm -rf "$_LOCK_DIR" 2>/dev/null || true
}

_bkp_lock() {
    mkdir -p "$CLUB_RUN" 2>/dev/null || true
    if mkdir "$_LOCK_DIR" 2>/dev/null; then
        printf '%s\n' "$$" > "$_LOCK_DIR/pid"
        trap _bkp_cleanup EXIT INT TERM
        return 0
    fi
    _old_pid="$(cat "$_LOCK_DIR/pid" 2>/dev/null || true)"
    if [ -n "$_old_pid" ] && club_is_alive "$_old_pid"; then
        say_warn "Ya hay un backup en curso" "pid=$_old_pid"
        return 1
    fi
    rm -rf "$_LOCK_DIR" 2>/dev/null || true
    mkdir "$_LOCK_DIR" 2>/dev/null || return 1
    printf '%s\n' "$$" > "$_LOCK_DIR/pid"
    trap _bkp_cleanup EXIT INT TERM
    return 0
}

_bkp_state_file() {
    if mkdir -p "$CLUB_VAR" 2>/dev/null && [ -w "$CLUB_VAR" ]; then
        printf '%s/backup.state' "$CLUB_VAR"
    else
        mkdir -p "$CLUB_RUN" 2>/dev/null || true
        printf '%s/backup.state' "$CLUB_RUN"
    fi
}

# Registra estado por destino: target|status|epoch|fecha|detalle
_bkp_state_set() {
    _sk="$1"
    _sv="$2"
    _sd="${3:-}"
    _sf="$(_bkp_state_file)"
    if [ -f "$_sf" ]; then
        grep -v "^${_sk}|" "$_sf" > "${_sf}.tmp" 2>/dev/null || true
        mv -f "${_sf}.tmp" "$_sf" 2>/dev/null || true
    fi
    printf '%s|%s|%s|%s|%s\n' "$_sk" "$_sv" "$(club_epoch)" "$(club_now)" "$_sd" >> "$_sf" 2>/dev/null || true
}

# Devuelve datasets elegibles bajo $_HOMES (uno por línea), respetando club:backup=on|off
_bkp_datasets() {
    zfs list -H -r -t filesystem -o name,club:backup "$_HOMES" 2>/dev/null | \
    while IFS='	' read -r _ds _prop; do
        [ "$_ds" = "$_HOMES" ] && continue
        case "$_prop" in
            off|OFF|0|no) continue ;;
            on|ON|1|yes)  printf '%s\n' "$_ds" ;;
            *)
                case "$_ds" in
                    */run|*/tmp) continue ;;
                    *)           printf '%s\n' "$_ds" ;;
                esac
                ;;
        esac
    done
}

# ── Fase 1: Snapshots locales ────────────────────────────────────────────────

_phase_snap() {
    _bkp_log "=== FASE 1: SNAPSHOTS ($_HOMES @$_TAG) ==="
    _snap_ok=0
    _snap_skip=0
    _snap_err=0

    _ds_list="$(_bkp_datasets)"
    if [ -z "$_ds_list" ]; then
        _bkp_log "Sin datasets elegibles bajo $_HOMES"
        return 0
    fi

    for _ds in $_ds_list; do
        _snap="${_ds}@${_TAG}"
        if zfs list -H -t snapshot "$_snap" >/dev/null 2>&1; then
            _snap_skip=$((_snap_skip + 1))
        else
            if zfs snapshot "$_snap" 2>>"$_LOG_FILE"; then
                _bkp_log "  [SNAP] $_snap"
                _snap_ok=$((_snap_ok + 1))
            else
                _bkp_log "  [ERR]  Falló snapshot $_snap"
                _snap_err=$((_snap_err + 1))
            fi
        fi
    done

    _bkp_log "Snapshots: creados=$_snap_ok omitidos=$_snap_skip errores=$_snap_err"
    if [ "$_snap_err" -gt 0 ]; then
        _bkp_state_set "local-snap" "fail" "creados=$_snap_ok errores=$_snap_err"
        club_error_report "backup" "snap" "Fallaron $_snap_err snapshots en $_HOMES (@$_TAG)" "$_LOG_FILE"
        return 1
    fi
    _bkp_state_set "local-snap" "ok" "tag=$_TAG creados=$_snap_ok omitidos=$_snap_skip"
    return 0
}

# ── Helpers de destino (local o SSH, sin eval) ───────────────────────────────

_target_parse_opts() {
    _OPT_IMPORT=""
    _OPT_PORT=""
    _OPT_KEY=""
    _OPT_COMPRESS="1"

    _raw="${1:-}"
    [ -z "$_raw" ] || [ "$_raw" = "-" ] && return 0

    _old_ifs="$IFS"
    IFS=','
    for _kv in $_raw; do
        _k="${_kv%%=*}"
        _v="${_kv#*=}"
        case "$_k" in
            import)   _OPT_IMPORT="$_v" ;;
            port)     _OPT_PORT="$_v" ;;
            key)      _OPT_KEY="$_v" ;;
            compress) _OPT_COMPRESS="$_v" ;;
        esac
    done
    IFS="$_old_ifs"
}

# Helper SSH POSIX puro (sin eval ni expansiones ambiguas con comillas internas)
_t_ssh() {
    _ssh_n="$1"
    shift 1
    # shellcheck disable=SC2086
    set -- ${CLUB_BACKUP_SSH_OPTS:-} "$@"
    [ -n "$_OPT_KEY" ]  && set -- -i "$_OPT_KEY" "$@"
    [ -n "$_OPT_PORT" ] && set -- -p "$_OPT_PORT" "$@"
    [ "$_ssh_n" = "1" ] && set -- -n "$@"
    ssh "$@"
}

# Ejecuta un comando no-interactivo en el destino actual (_T_TYPE, _T_HOST)
_t_cmd() {
    if [ "$_T_TYPE" = "ssh" ]; then
        _t_ssh 1 "$_T_HOST" "$@"
    else
        "$@"
    fi
}

# Recibe stream ZFS por stdin en el destino actual
_t_recv() {
    _dest="$1"
    if [ "$_T_TYPE" = "ssh" ]; then
        _t_ssh 0 "$_T_HOST" zfs receive -s -F -u -x mountpoint "$_dest"
    else
        zfs receive -s -F -u -x mountpoint "$_dest"
    fi
}

# Tubería send -> receive comprobando código de salida de AMBOS extremos en POSIX sh
_t_send_recv() {
    _dest="$1"
    shift 1
    _rc_file="$_LOCK_DIR/send.rc"
    rm -f "$_rc_file"
    (
        zfs send "$@" 2>>"$_LOG_FILE"
        printf '%s' "$?" > "$_rc_file"
    ) | _t_recv "$_dest" 2>>"$_LOG_FILE"
    _recv_rc=$?
    _send_rc="$(cat "$_rc_file" 2>/dev/null || echo 1)"
    rm -f "$_rc_file"
    [ "$_send_rc" -eq 0 ] && [ "$_recv_rc" -eq 0 ]
}

_target_open() {
    if [ "$_T_TYPE" = "local" ] && [ -n "$_OPT_IMPORT" ]; then
        if ! zpool list -H -o name "$_OPT_IMPORT" >/dev/null 2>&1; then
            _bkp_log "  Importando pool local '$_OPT_IMPORT' (-N)..."
            if ! zpool import -N "$_OPT_IMPORT" 2>>"$_LOG_FILE"; then
                _bkp_log "  [ERR] No se pudo importar pool '$_OPT_IMPORT'"
                return 1
            fi
            _IMPORTED_POOL="$_OPT_IMPORT"
        fi
    fi
    return 0
}

_target_close() {
    _bkp_export_imported
}

_bm_update() {
    _ds="$1"
    _tname="$2"
    _tag="$3"
    _snap="${_ds}@${_tag}"
    _bm_prefix="${_ds}#bkp_${_tname}_"
    _bm_new="${_bm_prefix}${_tag}"

    if ! zfs list -H -t bookmark "$_bm_new" >/dev/null 2>&1; then
        zfs bookmark "$_snap" "$_bm_new" 2>>"$_LOG_FILE" || true
    fi

    # Limpia bookmarks antiguos de este mismo destino para este dataset
    for _old_bm in $(zfs list -H -t bookmark -d 1 -o name "$_ds" 2>/dev/null); do
        case "$_old_bm" in
            "${_bm_prefix}"*)
                [ "$_old_bm" = "$_bm_new" ] && continue
                zfs destroy "$_old_bm" 2>/dev/null || true
                ;;
        esac
    done
}

# Sincroniza un único dataset origen hacia el destino actual
_sync_one_dataset() {
    _ds="$1"
    _rel="${_ds#${_HOMES}/}"
    _dest_ds="${_T_ROOT}/${_rel}"

    # Snapshot origen a enviar: hoy o el más reciente con prefijo
    if zfs list -H -t snapshot "${_ds}@${_TAG}" >/dev/null 2>&1; then
        _src_tag="$_TAG"
    else
        _latest_src="$(zfs list -t snapshot -d 1 -H -o name -S creation "$_ds" 2>/dev/null | grep "@${_PREFIX}" | head -n 1 || true)"
        if [ -z "$_latest_src" ]; then
            _bkp_log "  [SKIP] $_ds sin snapshots '${_PREFIX}*'"
            return 0
        fi
        _src_tag="${_latest_src##*@}"
    fi
    _src_snap="${_ds}@${_src_tag}"

    _c_flag=""
    [ "$_OPT_COMPRESS" = "1" ] && _c_flag="-c"

    # 1. ¿Hay una recepción parcial reanudable en el destino?
    _token="$(_t_cmd zfs get -H -o value receive_resume_token "$_dest_ds" 2>/dev/null || true)"
    if [ -n "$_token" ] && [ "$_token" != "-" ]; then
        _bkp_log "  [RESUME] Reanudando envío interrumpido -> $_dest_ds"
        if _t_send_recv "$_dest_ds" -t "$_token"; then
            _bkp_log "  [OK] Reanudado $_dest_ds"
        else
            _bkp_log "  [WARN] Reanudación fallida; abortando estado parcial en $_dest_ds"
            _t_cmd zfs receive -A "$_dest_ds" 2>/dev/null || true
        fi
    fi

    # 2. Comprobar estado actual del dataset en destino
    if _t_cmd zfs list -H -o name "$_dest_ds" >/dev/null 2>&1; then
        _last_dest="$(_t_cmd zfs list -t snapshot -d 1 -H -o name -S creation "$_dest_ds" 2>/dev/null | grep "@${_PREFIX}" | head -n 1 || true)"
        if [ -z "$_last_dest" ]; then
            _bkp_log "  [ERR] $_dest_ds existe en destino pero no tiene snapshots '${_PREFIX}*'"
            return 1
        fi
        _base_tag="${_last_dest##*@}"
        if [ "$_base_tag" = "$_src_tag" ]; then
            _bm_update "$_ds" "$_T_NAME" "$_src_tag"
            _SYNC_SKIP=$((_SYNC_SKIP + 1))
            return 0
        fi

        # Buscar punto común en origen: primero snapshot, luego bookmark (0 bytes)
        _base_ref=""
        _base_kind="snap"
        if zfs list -H -t snapshot "${_ds}@${_base_tag}" >/dev/null 2>&1; then
            _base_ref="${_ds}@${_base_tag}"
        elif zfs list -H -t bookmark "${_ds}#bkp_${_T_NAME}_${_base_tag}" >/dev/null 2>&1; then
            _base_ref="${_ds}#bkp_${_T_NAME}_${_base_tag}"
            _base_kind="bookmark"
        else
            _bkp_log "  [ERR] Sin punto común en origen para $_ds (destino en @$_base_tag)"
            return 1
        fi

        _bkp_log "  [DELTA] $_rel : $_base_tag ($_base_kind) -> $_src_tag"
        if _t_send_recv "$_dest_ds" ${_c_flag:+$_c_flag} -i "$_base_ref" "$_src_snap"; then
            _bm_update "$_ds" "$_T_NAME" "$_src_tag"
            _SYNC_OK=$((_SYNC_OK + 1))
            return 0
        else
            _bkp_log "  [ERR] Falló delta $_ds -> $_dest_ds"
            return 1
        fi
    else
        # Envío inicial: asegurar dataset padre si es hijo
        _dest_parent="${_dest_ds%/*}"
        if [ "$_dest_parent" != "$_T_ROOT" ]; then
            if ! _t_cmd zfs list -H -o name "$_dest_parent" >/dev/null 2>&1; then
                _t_cmd zfs create -p -o canmount=off "$_dest_parent" 2>>"$_LOG_FILE" || true
            fi
        fi

        _bkp_log "  [INIT] $_rel @$_src_tag -> $_dest_ds"
        if _t_send_recv "$_dest_ds" ${_c_flag:+$_c_flag} "$_src_snap"; then
            _bm_update "$_ds" "$_T_NAME" "$_src_tag"
            _SYNC_OK=$((_SYNC_OK + 1))
            return 0
        else
            _bkp_log "  [ERR] Falló envío inicial $_ds -> $_dest_ds"
            return 1
        fi
    fi
}

_sync_target() {
    _T_NAME="$1"
    _T_TYPE="$2"
    _T_DEST="$3"
    _T_KEEP="$4"
    _T_OPTS="$5"
    _T_DO_PURGE="${6:-0}"

    _target_parse_opts "$_T_OPTS"

    if [ "$_T_TYPE" = "ssh" ]; then
        case "$_T_DEST" in
            *:*)
                _T_HOST="${_T_DEST%%:*}"
                _T_ROOT="${_T_DEST#*:}"
                ;;
            *)
                _bkp_log "[ERR] Destino SSH mal formado en '$_T_NAME': $_T_DEST (esperado user@host:pool/path)"
                _bkp_state_set "$_T_NAME" "fail" "destino mal formado"
                return 1
                ;;
        esac
    elif [ "$_T_TYPE" = "local" ]; then
        _T_HOST=""
        _T_ROOT="$_T_DEST"
    else
        _bkp_log "[ERR] Tipo desconocido '$_T_TYPE' en destino '$_T_NAME'"
        _bkp_state_set "$_T_NAME" "fail" "tipo=$_T_TYPE"
        return 1
    fi

    _bkp_log "--- Destino '$_T_NAME' ($_T_TYPE -> $_T_DEST) ---"
    if ! _target_open; then
        _bkp_state_set "$_T_NAME" "fail" "fallo import $_OPT_IMPORT"
        club_error_report "backup" "$_T_NAME" "No se pudo importar pool '$_OPT_IMPORT' para destino '$_T_NAME'" "$_LOG_FILE"
        return 1
    fi

    # Verificar/crear contenedor padre en destino (también valida conectividad SSH de golpe)
    if ! _t_cmd zfs list -H -o name "$_T_ROOT" >/dev/null 2>&1; then
        _bkp_log "  Creando contenedor destino '$_T_ROOT' (canmount=off)..."
        if ! _t_cmd zfs create -p -o canmount=off "$_T_ROOT" 2>>"$_LOG_FILE"; then
            _bkp_log "  [ERR] Destino '$_T_NAME' inaccesible o sin permisos sobre '$_T_ROOT'"
            _bkp_state_set "$_T_NAME" "fail" "destino inaccesible"
            club_error_report "backup" "$_T_NAME" "Destino '$_T_NAME' ($_T_DEST) inaccesible o sin permisos" "$_LOG_FILE"
            _target_close
            return 1
        fi
    fi

    _SYNC_OK=0
    _SYNC_SKIP=0
    _SYNC_ERR=0
    _ds_list="$(_bkp_datasets)"
    for _ds in $_ds_list; do
        if ! _sync_one_dataset "$_ds"; then
            _SYNC_ERR=$((_SYNC_ERR + 1))
        fi
    done

    # Si estamos en ciclo completo, purga el destino aprovechando la conexión/pool abierta
    if [ "$_T_DO_PURGE" = "1" ] && [ "$_SYNC_ERR" -eq 0 ]; then
        _purge_tree "$_T_NAME" "$_T_ROOT" "$_T_KEEP" || _SYNC_ERR=$((_SYNC_ERR + 1))
    fi

    _target_close

    _bkp_log "  Resultado '$_T_NAME': enviados=$_SYNC_OK al_dia=$_SYNC_SKIP errores=$_SYNC_ERR"
    if [ "$_SYNC_ERR" -gt 0 ]; then
        _bkp_state_set "$_T_NAME" "fail" "enviados=$_SYNC_OK al_dia=$_SYNC_SKIP errores=$_SYNC_ERR"
        club_error_report "backup" "$_T_NAME" "Sync/purga fallido en '$_T_NAME' (errores=$_SYNC_ERR)" "$_LOG_FILE"
        return 1
    fi
    _bkp_state_set "$_T_NAME" "ok" "tag=$_TAG enviados=$_SYNC_OK al_dia=$_SYNC_SKIP"
    return 0
}

# ── Fase 2: Replicación multi-destino ────────────────────────────────────────

_phase_sync() {
    _filter="${1:-}"
    _with_purge="${2:-0}"
    _tfile="${CLUB_BACKUP_TARGETS:-$CLUB_ETC/local/backup.targets}"

    _bkp_log "=== FASE 2: SYNC MULTI-DESTINO ==="
    if [ ! -r "$_tfile" ]; then
        _bkp_log "Sin fichero de destinos ($_tfile): solo snapshots locales."
        return 0
    fi

    _any=0
    _fail=0
    while IFS= read -r _line; do
        # Ignorar comentarios y líneas vacías
        _clean="$(printf '%s' "$_line" | sed 's/#.*$//; s/^[[:space:]]*//; s/[[:space:]]*$//')"
        [ -n "$_clean" ] || continue
        # shellcheck disable=SC2086
        set -- $_clean
        _tn="$1"
        _tt="${2:-}"
        _td="${3:-}"
        _tk="${4:-7}"
        _to="${5:--}"
        [ -n "$_filter" ] && [ "$_tn" != "$_filter" ] && continue
        _any=1
        _sync_target "$_tn" "$_tt" "$_td" "$_tk" "$_to" "$_with_purge" || _fail=1
    done < "$_tfile"

    if [ -n "$_filter" ] && [ "$_any" -eq 0 ]; then
        _bkp_log "[ERR] Destino '$_filter' no encontrado en $_tfile"
        return 1
    fi
    return $_fail
}

# ── Fase 3: Purga de snapshots (conservando siempre >=1 por dataset) ─────────

_purge_tree() {
    _label="$1"
    _root_ds="$2"
    _keep_days="$3"

    case "$_keep_days" in
        ''|*[!0-9]*)
            _bkp_log "  [WARN] Retención inválida '$_keep_days' en $_label, omitiendo purga"
            return 0
            ;;
    esac
    [ "$_keep_days" -gt 0 ] || return 0

    _now="$(club_epoch)"
    _cutoff=$(( _now - (_keep_days * 86400) ))

    _raw="$(_t_cmd zfs list -t snapshot -r -H -p -o name,creation "$_root_ds" 2>/dev/null || true)"
    [ -n "$_raw" ] || return 0

    # Selecciona snapshots con prefijo $_PREFIX anteriores a $_cutoff,
    # conservando SIEMPRE el snapshot más reciente de cada dataset.
    _to_del="$(printf '%s\n' "$_raw" | awk -v pref="@${_PREFIX}" -v cut="$_cutoff" '
        index($1, pref) > 0 {
            split($1, a, "@")
            ds = a[1]
            t = $2 + 0
            n[ds]++
            snaps[ds, n[ds]] = $1
            times[ds, n[ds]] = t
            if (!(ds in max_t) || t > max_t[ds]) max_t[ds] = t
        }
        END {
            for (ds in n) {
                for (i = 1; i <= n[ds]; i++) {
                    if (times[ds, i] < cut && times[ds, i] < max_t[ds]) {
                        print snaps[ds, i]
                    }
                }
            }
        }
    ')"

    _del_count=0
    _del_err=0
    for _snap in $_to_del; do
        if _t_cmd zfs destroy "$_snap" 2>>"$_LOG_FILE"; then
            _bkp_log "  [DEL $_label] $_snap"
            _del_count=$((_del_count + 1))
        else
            _bkp_log "  [ERR $_label] No se pudo borrar $_snap"
            _del_err=$((_del_err + 1))
        fi
    done

    _bkp_log "  Purga '$_label' (>${_keep_days}d): eliminados=$_del_count errores=$_del_err"
    [ "$_del_err" -eq 0 ]
}

_phase_purge() {
    _filter="${1:-}"
    _bkp_log "=== FASE 3: PURGA DE SNAPSHOTS ==="
    _fail=0

    # 1. Purga en origen (bookmarks protegen los deltas de destinos lentos/offline)
    if [ -z "$_filter" ] || [ "$_filter" = "local" ]; then
        _T_TYPE="local"
        _T_HOST=""
        _OPT_PORT=""
        _OPT_KEY=""
        _purge_tree "origen:$_POOL" "$_HOMES" "${CLUB_BACKUP_KEEP_LOCAL:-3}" || _fail=1
    fi

    # 2. Purga en cada destino configurado
    _tfile="${CLUB_BACKUP_TARGETS:-$CLUB_ETC/local/backup.targets}"
    if [ -r "$_tfile" ]; then
        while IFS= read -r _line; do
            _clean="$(printf '%s' "$_line" | sed 's/#.*$//; s/^[[:space:]]*//; s/[[:space:]]*$//')"
            [ -n "$_clean" ] || continue
            # shellcheck disable=SC2086
            set -- $_clean
            _tn="$1"
            _tt="${2:-}"
            _td="${3:-}"
            _tk="${4:-7}"
            _to="${5:--}"
            [ -n "$_filter" ] && [ "$_tn" != "$_filter" ] && continue

            _T_NAME="$_tn"
            _T_TYPE="$_tt"
            _target_parse_opts "$_to"
            if [ "$_T_TYPE" = "ssh" ]; then
                _T_HOST="${_td%%:*}"
                _T_ROOT="${_td#*:}"
            else
                _T_HOST=""
                _T_ROOT="$_td"
            fi

            if _target_open; then
                _purge_tree "$_tn" "$_T_ROOT" "$_tk" || _fail=1
                _target_close
            else
                _fail=1
            fi
        done < "$_tfile"
    fi

    return $_fail
}

# ── Contrato PR-200 (unit.sh) ────────────────────────────────────────────────

start_snap() {
    [ "${CLUB_DATA_ZFS:-0}" = "1" ] || [ -n "${CLUB_ZFS_POOL:-}" ] || return 0
    _bkp_init_log
    _bkp_require_zfs || return 1
    _bkp_lock || return 1
    _phase_snap
}

start_sync() {
    [ "${CLUB_DATA_ZFS:-0}" = "1" ] || [ -n "${CLUB_ZFS_POOL:-}" ] || return 0
    _bkp_init_log
    _bkp_require_zfs || return 1
    _bkp_lock || return 1
    _phase_sync "$_BACKUP_ARG"
}

start_purge() {
    [ "${CLUB_DATA_ZFS:-0}" = "1" ] || [ -n "${CLUB_ZFS_POOL:-}" ] || return 0
    _bkp_init_log
    _bkp_require_zfs || return 1
    _bkp_lock || return 1
    _phase_purge "$_BACKUP_ARG"
}

start() {
    # En equipos sin ZFS activado ni pool configurado, no-op silencioso para crond
    if [ "${CLUB_DATA_ZFS:-0}" != "1" ] && [ -z "${CLUB_ZFS_POOL:-}" ] && [ ! -r /etc/data-pool ]; then
        return 0
    fi
    _bkp_init_log
    _bkp_require_zfs || return 1
    _bkp_lock || return 1

    _bkp_log "=== BACKUP ZFS INICIADO (pool=$_POOL, tag=$_TAG) ==="
    _rc=0
    if _phase_snap; then
        # Purga cada destino en la misma apertura/sesión de sync (evita doble import/export y doble SSH)
        _phase_sync "" 1       || _rc=1
        _phase_purge "local"   || _rc=1
    else
        _rc=1
    fi

    if [ "$_rc" -eq 0 ]; then
        club_diag_set "BACKUP_LAST" "ok@$(date '+%F_%T')"
        _bkp_log "=== BACKUP ZFS COMPLETADO OK ==="
        say_ok "backup ZFS" "pool=$_POOL tag=$_TAG"
    else
        club_diag_set "BACKUP_LAST" "fail@$(date '+%F_%T')"
        _bkp_log "=== BACKUP ZFS FINALIZADO CON ERRORES ==="
        say_warn "backup ZFS con incidencias" "revisa: club errors y $_LOG_FILE"
    fi
    return $_rc
}

stop() {
    return 0
}

status() {
    if ! command -v zpool >/dev/null 2>&1; then
        printf "  ZFS no disponible\n"
        return 0
    fi
    _POOL="$(_bkp_resolve_pool)" || {
        printf "  Sin pool ZFS configurado (CLUB_ZFS_POOL)\n"
        return 0
    }
    _HOMES="${_POOL}/${CLUB_ZFS_HOMES:-homes}"
    _PREFIX="${CLUB_BACKUP_PREFIX:-daily-}"
    _now="$(club_epoch)"

    _pinfo="$(zpool list -H -o health,capacity,free,alloc "$_POOL" 2>/dev/null || true)"
    # shellcheck disable=SC2086
    set -- $_pinfo
    _health="${1:-?}" _cap="${2:-?}" _free="${3:-?}" _alloc="${4:-?}"
    if [ "$_health" = "ONLINE" ]; then _hico="🟢"; else _hico="🔴"; fi

    printf "  %s pool=%-10s estado=%-8s uso=%s (%s usados / %s libres)  retencion_local=%sd\n" \
        "$_hico" "$_POOL" "$_health" "$_cap" "$_alloc" "$_free" "${CLUB_BACKUP_KEEP_LOCAL:-3}"

    if zfs list -H -o name "$_HOMES" >/dev/null 2>&1; then
        printf "\n  %-14s %-8s %-8s %-8s %-8s %-14s\n" "PROYECTO" "TOTAL" "DB" "FILE" "LOG" "SNAP LOCAL"
        _all_snaps="$(zfs list -t snapshot -r -H -p -o name,creation "$_HOMES" 2>/dev/null | grep "@${_PREFIX}" || true)"

        for _uds in $(zfs list -H -d 1 -t filesystem -o name "$_HOMES" 2>/dev/null); do
            [ "$_uds" = "$_HOMES" ] && continue
            _uname="${_uds##*/}"
            _utot="$(zfs list -H -o used "$_uds" 2>/dev/null || echo '-')"
            _udb="$(zfs list -H -o used "$_uds/db" 2>/dev/null || echo '-')"
            _ufile="$(zfs list -H -o used "$_uds/file" 2>/dev/null || echo '-')"
            _ulog="$(zfs list -H -o used "$_uds/log" 2>/dev/null || echo '-')"

            _latest="$(printf '%s\n' "$_all_snaps" | awk -v p1="${_uds}@" -v p2="${_uds}/" '
                index($1, p1) == 1 || index($1, p2) == 1 { if ($2+0 > m) m = $2+0 }
                END { if (m > 0) print m }
            ')"

            if [ -n "$_latest" ]; then
                _diff=$(( _now - _latest ))
                _hrs=$(( _diff / 3600 ))
                _days=$(( _hrs / 24 ))
                if [ "$_hrs" -lt 25 ]; then
                    _st="✅ ${_hrs}h"
                elif [ "$_days" -lt 3 ]; then
                    _st="⚠️ ${_days}d"
                else
                    _st="❌ ${_days}d"
                fi
            else
                _st="❌ nunca"
            fi

            printf "  %-14s %-8s %-8s %-8s %-8s %s\n" \
                "$_uname" "$_utot" "$_udb" "$_ufile" "$_ulog" "$_st"
        done
    fi

    # Estado de destinos configurados
    _tfile="${CLUB_BACKUP_TARGETS:-$CLUB_ETC/local/backup.targets}"
    _sfile="$(_bkp_state_file)"
    printf "\n  %-14s %-6s %-6s %-20s %s\n" "DESTINO" "TIPO" "KEEP" "ULTIMO SYNC" "ESTADO"
    if [ -r "$_tfile" ]; then
        _tany=0
        while IFS= read -r _line; do
            _clean="$(printf '%s' "$_line" | sed 's/#.*$//; s/^[[:space:]]*//; s/[[:space:]]*$//')"
            [ -n "$_clean" ] || continue
            # shellcheck disable=SC2086
            set -- $_clean
            _tn="$1" _tt="${2:-?}" _tk="${4:-?}"
            _tany=1
            _srow="$(grep "^${_tn}|" "$_sfile" 2>/dev/null | tail -n 1 || true)"
            if [ -n "$_srow" ]; then
                IFS='|' read -r _k _sv _se _sdt _sdet <<EOF
$_srow
EOF
                if [ "$_sv" = "ok" ]; then _sico="✅ ok"; else _sico="❌ $_sv"; fi
                printf "  %-14s %-6s %-6s %-20s %s (%s)\n" "$_tn" "$_tt" "${_tk}d" "$_sdt" "$_sico" "$_sdet"
            else
                printf "  %-14s %-6s %-6s %-20s %s\n" "$_tn" "$_tt" "${_tk}d" "nunca" "⏳ pendiente"
            fi
        done < "$_tfile"
        [ "$_tany" -eq 0 ] && printf "  (sin destinos activos en %s)\n" "$_tfile"
    else
        printf "  (sin %s — solo snapshots locales)\n" "$_tfile"
    fi
    return 0
}

. "$CLUB_ETC/unit.sh"

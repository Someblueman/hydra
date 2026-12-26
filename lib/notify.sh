#!/bin/sh
# Rate-limited local lifecycle notification sinks.

notify_config_file() {
    printf '%s/notifications\n' "$(project_host_dir)"
}

notify_validate_event() {
    case "$1" in
        lifecycle.started|lifecycle.declared|lifecycle.observed|lifecycle.resumed|lifecycle.teardown-requested|lifecycle.torn-down|lifecycle.spawn-failed|lifecycle.waiting|lifecycle.turn-ended) return 0 ;;
    esac
    return 1
}

# Replace the configuration line of an event, or drop it without a new line.
# Usage: _notify_rewrite <event> [new-line]
_notify_rewrite() {
    _nr_file="$(notify_config_file)" || return 1
    hydra_private_mkdir "$(dirname "$_nr_file")" || return 1
    _nr_lock="notify_config_$(printf '%s' "$_nr_file" | cksum | cut -d' ' -f1)"
    acquire_lock "$_nr_lock" "notification configuration" || return 1
    _nr_tmp="$(mktemp_adjacent "$_nr_file")" || { release_lock "$_nr_lock"; return 1; }
    if { [ ! -f "$_nr_file" ] || awk -v event="$1" '$1 != event { print }' "$_nr_file"; } > "$_nr_tmp" &&
        { [ -z "${2:-}" ] || printf '%s\n' "$2" >> "$_nr_tmp"; } &&
        atomic_replace "$_nr_file" "$_nr_tmp"; then
        release_lock "$_nr_lock"
        return 0
    fi
    rm -f "$_nr_tmp"
    release_lock "$_nr_lock"
    return 1
}

notify_enable() {
    _ne_event="$1"
    _ne_sink="$2"
    _ne_interval="$3"
    notify_validate_event "$_ne_event" || return 1
    case "$_ne_sink" in terminal|desktop) ;; *) return 1 ;; esac
    case "$_ne_interval" in ''|*[!0-9]*) return 1 ;; esac
    _notify_rewrite "$_ne_event" "$_ne_event $_ne_sink $_ne_interval"
}

notify_disable() {
    notify_validate_event "$1" || return 1
    _nd_file="$(notify_config_file)" || return 1
    [ -f "$_nd_file" ] || return 0
    _notify_rewrite "$1"
}

notify_deliver() {
    _ndl_sink="$1"
    _ndl_message="$2"
    case "$_ndl_sink" in
        terminal) printf '[notify] %s\n' "$_ndl_message" >&2 ;;
        desktop)
            if command -v osascript >/dev/null 2>&1; then
                osascript - "$_ndl_message" >/dev/null 2>&1 <<'APPLESCRIPT'
on run argv
  display notification (item 1 of argv) with title "Hydra"
end run
APPLESCRIPT
            elif command -v notify-send >/dev/null 2>&1; then
                notify-send Hydra "$_ndl_message" >/dev/null 2>&1
            else
                printf '[notify] %s\n' "$_ndl_message" >&2
            fi
            ;;
    esac
}

# Usage: notify_event <event> <project> <head> [payload]
notify_event() {
    _nev_event="$1"
    _nev_project="$2"
    _nev_head="$3"
    notify_validate_event "$_nev_event" || return 0
    _nev_file="$(notify_config_file 2>/dev/null || true)"
    [ -f "$_nev_file" ] || return 0
    _nev_head_dir="$(state_v2_head_dir "$_nev_project" "$_nev_head" 2>/dev/null || true)"
    # Two agents that stop at the same time are two things to answer, so these
    # events are rate limited per head; the message never holds the question.
    _nev_scope="" _nev_text="$_nev_event"
    case "$_nev_event" in
        lifecycle.waiting)
            _nev_scope="|$_nev_head"
            case "${4:-}" in
                *'"kind":"question"'*) _nev_text="has a question for you" ;;
                *) _nev_text="needs your permission" ;;
            esac
            ;;
        lifecycle.turn-ended) _nev_scope="|$_nev_head" _nev_text="finished its turn" ;;
    esac
    _nev_branch="$(sed -n '1p' "$_nev_head_dir/branch" 2>/dev/null || true)"
    while IFS=' ' read -r _nev_config_event _nev_sink _nev_interval _nev_extra; do
        [ "$_nev_config_event" = "$_nev_event" ] || continue
        [ -z "$_nev_extra" ] || continue
        _nev_stamp_dir="$HYDRA_STATE_V2_ROOT/projects/$_nev_project/notifications"
        hydra_private_mkdir "$_nev_stamp_dir" || continue
        _nev_key="$(printf '%s|%s%s' "$_nev_event" "$_nev_sink" "$_nev_scope" | cksum | cut -d' ' -f1)"
        _nev_stamp="$_nev_stamp_dir/$_nev_key"
        _nev_now="$(date +%s)"
        _nev_lock="notify_${_nev_project}_${_nev_key}"
        acquire_lock "$_nev_lock" "notification rate limit" "$_nev_head" || continue
        _nev_last="$(sed -n '1p' "$_nev_stamp" 2>/dev/null || echo 0)"
        case "$_nev_last:$_nev_interval" in *[!0-9:]*) release_lock "$_nev_lock"; continue ;; esac
        [ $((_nev_now - _nev_last)) -ge "$_nev_interval" ] || { release_lock "$_nev_lock"; continue; }
        state_v2_write_scalar "$_nev_stamp" "$_nev_now" || { release_lock "$_nev_lock"; continue; }
        release_lock "$_nev_lock"
        notify_deliver "$_nev_sink" "${_nev_branch:-$_nev_head}: $_nev_text" || true
    done < "$_nev_file"
}

cmd_notify() {
    _cn_action="${1:-list}"
    [ $# -eq 0 ] || shift
    case "$_cn_action" in
        enable)
            _cn_event="${1:-}"
            [ -n "$_cn_event" ] || { echo "Usage: hydra notify enable <event> [--sink terminal|desktop] [--interval seconds]" >&2; return 1; }
            shift
            _cn_sink=desktop
            _cn_interval=60
            while [ $# -gt 0 ]; do
                case "$1" in
                    --sink) [ $# -ge 2 ] || return 1; _cn_sink="$2"; shift 2 ;;
                    --interval) [ $# -ge 2 ] || return 1; _cn_interval="$2"; shift 2 ;;
                    *) return 1 ;;
                esac
            done
            notify_enable "$_cn_event" "$_cn_sink" "$_cn_interval" || { echo "Error: invalid notification configuration" >&2; return 1; }
            echo "Enabled $_cn_event -> $_cn_sink (minimum ${_cn_interval}s)"
            ;;
        disable)
            [ $# -eq 1 ] || { echo "Usage: hydra notify disable <event>" >&2; return 1; }
            notify_disable "$1" || return 1
            echo "Disabled $1"
            ;;
        list)
            [ $# -eq 0 ] || return 1
            _cn_file="$(notify_config_file)" || return 1
            if [ -s "$_cn_file" ]; then cat "$_cn_file"; else echo "No lifecycle notifications enabled"; fi
            ;;
        test)
            [ $# -eq 1 ] || { echo "Usage: hydra notify test <terminal|desktop>" >&2; return 1; }
            case "$1" in terminal|desktop) notify_deliver "$1" "notification test" ;; *) return 1 ;; esac
            ;;
        *) echo "Usage: hydra notify <enable|disable|list|test>" >&2; return 1 ;;
    esac
}

#!/bin/sh
# State v2 and event command handlers.

cmd_state() {
    _cs_action="${1:-verify}"
    [ $# -eq 0 ] || shift
    case "$_cs_action" in
        verify)
            state_v2_verify || return 1
            echo "State is valid"
            ;;
        backup)
            _cs_backup="$(state_v2_backup)" || return 1
            echo "Backup: $_cs_backup"
            ;;
        rollback)
            [ $# -eq 1 ] || { echo "Usage: hydra state rollback <backup-path>" >&2; return 1; }
            state_v2_rollback "$1"
            ;;
        *)
            echo "Usage: hydra state <verify|backup|rollback>" >&2
            return 1
            ;;
    esac
}

_cmd_events_target() {
    _cet_project="${1:-}"
    _cet_head="${2:-}"
    if [ -z "$_cet_project" ]; then
        _cet_project="$(hydra_get_project_id)" || return 1
    fi
    if [ -z "$_cet_head" ]; then
        _cet_branch="$(git branch --show-current 2>/dev/null)" || return 1
        _cet_head="$(state_v2_find_head_by_branch "$_cet_project" "$_cet_branch")" || return 1
    fi
    printf '%s %s\n' "$_cet_project" "$_cet_head"
}

cmd_events() {
    _ce_action="${1:-tail}"
    [ $# -eq 0 ] || shift
    _ce_project=""
    _ce_head=""
    _ce_type=""
    _ce_max="1000" _ce_archive_count="32" _ce_archive_bytes="67108864" _ce_archive_seconds="2592000" _ce_dry_run=0
    while [ $# -gt 0 ]; do
        case "$1" in
            --project) [ $# -ge 2 ] || cli_invalid events "$1 requires a value" || return 1; _ce_project="$2"; shift 2 ;;
            --head) [ $# -ge 2 ] || cli_invalid events "$1 requires a value" || return 1; _ce_head="$2"; shift 2 ;;
            --type) [ $# -ge 2 ] || cli_invalid events "$1 requires a value" || return 1; _ce_type="$2"; shift 2 ;;
            --max-events) [ $# -ge 2 ] || cli_invalid events "$1 requires a value" || return 1; _ce_max="$2"; shift 2 ;;
            --archive-max-count) [ $# -ge 2 ] || cli_invalid events "$1 requires a value" || return 1; _ce_archive_count="$2"; shift 2 ;;
            --archive-max-bytes) [ $# -ge 2 ] || cli_invalid events "$1 requires a value" || return 1; _ce_archive_bytes="$2"; shift 2 ;;
            --archive-keep-seconds) [ $# -ge 2 ] || cli_invalid events "$1 requires a value" || return 1; _ce_archive_seconds="$2"; shift 2 ;;
            --dry-run) _ce_dry_run=1; shift ;;
            --apply) _ce_dry_run=0; shift ;;
            *) echo "Error: unknown events option '$1'" >&2; return 1 ;;
        esac
    done
    if ! _ce_target="$(_cmd_events_target "$_ce_project" "$_ce_head")"; then
        cli_error events not_found "no head was found for this branch and project" "name one with --head, or run hydra list"
        return 1
    fi
    # shellcheck disable=SC2086
    set -- $_ce_target
    _ce_file="$(event_file_for_head "$1" "$2")" || return 1
    case "$_ce_action" in
        verify) event_verify_file "$_ce_file" && echo "Events are valid" ;;
        tail) [ -f "$_ce_file" ] && tail -n "$_ce_max" "$_ce_file" ;;
        filter)
            [ -n "$_ce_type" ] || { echo "Usage: hydra events filter --type <type>" >&2; return 1; }
            grep -F "\"type\":\"$(json_escape "$_ce_type")\"" "$_ce_file" || true
            ;;
        repair) _ce_backup="$(event_repair_file "$_ce_file" "$1" "$2")" && echo "Corrupt input saved to $_ce_backup" ;;
        retain)
            _ce_lock="events_$1_$2"
            acquire_lock "$_ce_lock" "event retention" "$2" || return 1
            _ce_status=0
            _ce_archive="$( _event_retain_file_locked "$_ce_file" "$_ce_max" "$1" "$2" "$_ce_archive_count" "$_ce_archive_bytes" "$_ce_archive_seconds" "$_ce_dry_run" )" || _ce_status=$?
            release_lock "$_ce_lock"
            [ "$_ce_status" -eq 0 ] || return "$_ce_status"
            [ -z "$_ce_archive" ] || echo "Archive: $_ce_archive"
            # Activity events live in instance activity logs, which the
            # archive cannot hold apart from lifecycle events: they are
            # removed once a session summary or checkpoint covers them.
            if [ "$_ce_dry_run" -eq 0 ]; then
                _load_lib workflow_sessions
                session_maintain_head "$1" "$2" || echo "Warning: session summaries were not brought up to date" >&2
            fi
            ;;
        *) echo "Usage: hydra events <verify|tail|filter|repair|retain>" >&2; return 1 ;;
    esac
}

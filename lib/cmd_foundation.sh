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

cmd_events() {
    _event_native events "$@"
}

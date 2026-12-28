#!/bin/sh
# hydra adapter: what integrations report.

cmd_adapter() {
    case "${1:-}" in
        sessions|maintain-sessions) ;;
        *) cmd_fleet_dispatch adapter "$@" ;;
    esac
    _load_runtime_libs
    case "$1" in
        # From hydra events retain: summarise a head's finished sessions.
        sessions) [ $# -eq 3 ] || return 1; _load_lib workflow_sessions; session_maintain_head "$2" "$3" ;;
        # From an observer's report: bound the activity logs of the project.
        maintain-sessions) _load_lib workflow_sessions; session_maintain_due "$(hydra_get_project_id 2>/dev/null)" ;;
    esac
}

#!/bin/sh
# Outcome, adapter, notification and resume commands.

# hydra outcome, hydra notify and what adapters report are native
# (src/fleet/reports, src/fleet/events/notice.c).
cmd_outcome() {
    cmd_fleet_dispatch outcome "$@"
}
cmd_notify() {
    cmd_fleet_dispatch notify "$@"
}

cmd_adapter() {
    case "${1:-}" in
        safe-point|sessions|maintain-sessions|workflow-path|claude-hook|agent-output|agent-status) ;;
        *) cmd_fleet_dispatch adapter "$@" ;;
    esac
    _load_runtime_libs
    _load_lib operations
    case "$1" in
        safe-point) [ $# -eq 4 ] || return 1; _load_lib messages; messages_safe_point "$2" "$3" "$4" ;;
        # From hydra events retain: summarise a head's finished sessions.
        sessions) [ $# -eq 3 ] || return 1; _load_lib workflow_sessions; session_maintain_head "$2" "$3" ;;
        # From an observer's report: bound the activity logs of the project.
        maintain-sessions) _load_lib workflow_sessions; session_maintain_due "$(hydra_get_project_id 2>/dev/null)" ;;
        # From hydra pool: the file of a workflow, if this project trusts it.
        workflow-path) shift; cmd_fleet_dispatch workflow-definition path "$@" ;;
        claude-hook) shift; _load_lib agent_hooks; agent_hook_ingest "$@" ;;
        agent-output|agent-status) _load_lib agent_status; agent_status_ingest "$@" ;;
    esac
}

# hydra resume and hydra regenerate (src/fleet/head).
cmd_resume() {
    cmd_fleet_dispatch resume "$@"
}
cmd_regenerate() {
    cmd_fleet_dispatch regenerate "$@"
}

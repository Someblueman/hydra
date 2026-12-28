#!/bin/sh
# The top-level command dispatcher. What the commands are, their help and the
# shells' completions of them are one table in src/fleet/commands.

# Run the table's commands: help, completion.
_cli_table() {
    _load_libs output cmd_fleet
    fleet_native "$@"
}

# Main command dispatcher
main() {
    if [ -z "${1:-}" ]; then
        # A bare 'hydra' in a repository with a terminal opens the control centre.
        if [ -t 0 ] && [ -t 1 ] && git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
            set -- tui
        else
            _cli_table help --short
            return
        fi
    fi
    case "${2:-}" in
        -h|--help)
            # 3: the command has a help of its own.
            _main_status=0
            _cli_table help "$1" || _main_status=$?
            [ "$_main_status" -eq 3 ] || return "$_main_status"
            ;;
    esac
    case "$1" in
        help|-h|--help) _cli_table help; return ;;
        completion) shift; _cli_table completion "$@"; return ;;
    esac
    HYDRA_JSON_REQUESTED=0
    case "${1:-}" in
        remote|fleet|init|capabilities|workflow|lifecycle|wait|exec|diff|review|provenance|claim|scope|collision|resource|gate|context|du|snapshot|list|status|group|reply|recv|pr|pool|schedule|wake)
            for _main_arg in "$@"; do
                case "$_main_arg" in
                    --) break ;;
                    -j|--json) HYDRA_JSON_REQUESTED=1 ;;
                esac
            done
            ;;
    esac
    export HYDRA_JSON_REQUESTED
    init_hydra_home

    # Load only the libraries needed for this command
    _load_libs_for_cmd "${1:-}" "${2:-}"

    case "${1:-}" in
        # All of it is native.
        spawn|kill|resume|regenerate|list|status|lifecycle|wait|outcome|notify|remote|fleet|pool|schedule|wake)
            cmd_fleet_dispatch "$@" ;;
        send|recv) cmd_fleet_dispatch messages "$@" ;;
        init) shift; cmd_init "$@" ;;
        agent) shift; cmd_agent "$@" ;;
        admission) shift; cmd_admission "$@" ;;
        fleet-local) shift; cmd_fleet_local "$@" ;;
        capabilities) shift; cmd_capabilities "$@" ;;
        path) shift; cmd_path "$@" ;;
        workflow) shift; cmd_workflow "$@" ;;
        plan) shift; cmd_plan "$@" ;;
        epic) shift; cmd_epic "$@" ;;
        goal) shift; cmd_goal "$@" ;;
        adapter) shift; cmd_adapter "$@" ;;
        exec) shift; cmd_exec "$@" ;;
        diff) shift; cmd_diff "$@" ;;
        review) shift; cmd_review "$@" ;;
        provenance) shift; cmd_provenance "$@" ;;
        claim) shift; cmd_claim "$@" ;;
        scope) shift; cmd_scope "$@" ;;
        collision) shift; cmd_collision "$@" ;;
        resource) shift; cmd_resource "$@" ;;
        gate) shift; cmd_gate "$@" ;;
        context) shift; cmd_context "$@" ;;
        sync) shift; cmd_sync "$@" ;;
        land) shift; cmd_land "$@" ;;
        integrate) shift; cmd_integrate "$@" ;;
        du) shift; cmd_du "$@" ;;
        gc) shift; cmd_gc "$@" ;;
        worktree) shift; cmd_worktree "$@" ;;
        snapshot) shift; cmd_snapshot "$@" ;;
        switch) shift; cmd_switch "$@" ;;
        group) shift; cmd_group "$@" ;;
        reply) shift; cmd_reply "$@" ;;
        pr) shift; cmd_pr "$@" ;;
        template) shift; cmd_template "$@" ;;
        tail) shift; cmd_tail "$@" ;;
        broadcast) shift; cmd_broadcast "$@" ;;
        wait-idle) shift; cmd_wait_idle "$@" ;;
        state) shift; cmd_state "$@" ;;
        events) shift; cmd_events "$@" ;;
        doctor) shift; cmd_doctor "$@" ;;
        cleanup) shift; cmd_cleanup "$@" ;;
        dashboard) shift; cmd_dashboard "$@" ;;
        dashboard-exit) shift; cmd_dashboard_exit "$@" ;;
        tui) shift; cmd_tui "$@" ;;
        cycle-layout) shift; cmd_cycle_layout "$@" ;;
        version|-v|--version)
            echo "Hydra version $HYDRA_VERSION"
            ;;
        *)
            echo "Error: Unknown command '$1'" >&2
            echo "Run 'hydra help' for usage information" >&2
            exit 1
            ;;
    esac
}

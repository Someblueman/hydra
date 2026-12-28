#!/bin/sh
# Read-only, bounded projection for the native statistics view. Versioned apart
# from the graph adapter: existing graph consumers retain their wire contract.

# The feed: its header, the rows of the runs, which hydra-fleet reads in one
# process (src/fleet/workflow/workflow_statistics.c), the rows of the head
# sessions and the counts.
workflow_statistics_data() (
    _wst_now="$(date +%s)"
    printf 'HYDRA_STATISTICS\t7\t%s\n' "$_wst_now"
    _wst_root="$(workflow_runs_dir 2>/dev/null)" || { printf 'X\tProject identity unavailable\n'; printf 'Z\t0\t0\t0\n'; return; }
    _load_lib cmd_fleet
    if ! fleet_binary >/dev/null 2>&1; then
        printf 'X\tRecorded runs need hydra-fleet, which is not installed\n'
        workflow_statistics_sessions "$_wst_now" | awk '{ print } /^H\t/ { n++ } END { print "Z\t0\t0\t" n + 0 }'
        return
    fi
    workflow_statistics_sessions "$_wst_now" | fleet_native workflow-task statistics-tsv "$_wst_root" 2>/dev/null
)

# Usage: workflow_statistics_sessions <now-epoch>
workflow_statistics_sessions() {
    # Schema 6 H rows: one per head session, newest first.
    _load_lib workflow_sessions
    _wss_sessions="$(workflow_sessions_rows "$1")"
    [ -z "$_wss_sessions" ] || printf '%s\n' "$_wss_sessions"
    # Schema 7 K rows: what the agents of those sessions used.
    _load_lib agent_usage
    printf '%s\n' "$_wss_sessions" | agent_usage_rows "$1"
}

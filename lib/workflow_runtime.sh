#!/bin/sh
# Where a project keeps its workflow runs, and whether one is being driven.

workflow_runs_dir() {
    _wrd_project="$(hydra_get_project_id)" || {
        cli_error workflow not_initialized "Hydra project identity is unavailable" "run hydra init"
        return 1
    }
    _wrd_project_dir="$(state_v2_project_dir "$_wrd_project")" || return 1
    printf '%s/workflows/runs\n' "$_wrd_project_dir"
}

workflow_run_owner_active() {
    _wroa_dir="$1"
    _wroa_pid="$(sed -n '1p' "$_wroa_dir/owner-pid" 2>/dev/null || true)"
    process_same "$_wroa_pid" "$_wroa_dir/owner-start"
}

workflow_run_owner_fresh() {
    _wrof_dir="$1"
    workflow_run_owner_active "$_wrof_dir" || return 1
    _wrof_heartbeat="$(sed -n '1p' "$_wrof_dir/heartbeat-at" 2>/dev/null || true)"
    case "$_wrof_heartbeat" in ''|*[!0-9]*) return 1 ;; esac
    [ "$(($(date +%s) - _wrof_heartbeat))" -le 15 ]
}

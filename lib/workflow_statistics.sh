#!/bin/sh
# Read-only, bounded projection for the native statistics view. Versioned apart
# from the graph adapter: existing graph consumers retain their wire contract.

# The first line of a record file, "-" when there is none.
workflow_statistics_scalar() {
    if [ -f "$1" ] && [ ! -L "$1" ]; then
        _wst_value="$(dd if="$1" bs=256 count=1 2>/dev/null)"
        _wst_newline='
'
        _wst_value="${_wst_value%%"$_wst_newline"*}"
        case "$_wst_value" in *"$(printf '\t')"*|*"$(printf '\r')"*) _wst_value=- ;; esac
        [ "${#_wst_value}" -lt 256 ] || _wst_value=-
        [ -n "$_wst_value" ] && { printf '%s' "$_wst_value"; return; }
    fi
    printf '%s' '-'
}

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

# Called only after acquiring the run's drive lock. Old runs without a counter
# retain unknown recovery history. Approval continuation is not owner recovery.
workflow_statistics_begin() {
    _wsb_dir="$1"
    _wsb_state="$(workflow_statistics_scalar "$_wsb_dir/state")"
    if [ "$_wsb_state" = queued ] && [ ! -e "$_wsb_dir/started-at" ]; then
        state_v2_write_scalar "$_wsb_dir/started-at" "$(date +%s)" || return 1
    elif [ "$_wsb_state" != waiting-approval ]; then
        _wsb_count="$(workflow_statistics_scalar "$_wsb_dir/recovery-count")"
        case "$_wsb_count" in ''|*[!0-9]*) return 0 ;; esac
        if [ "${#_wsb_count}" -gt 6 ] || [ "$_wsb_count" -ge 999999 ]; then
            state_v2_write_scalar "$_wsb_dir/recovery-count" - || rm -f "$_wsb_dir/recovery-count"
            return
        fi
        # expr treats leading-zero counters as decimal on POSIX shells.
        # shellcheck disable=SC2003
        _wsb_next="$(expr "$_wsb_count" + 1)" || return 1
        if ! state_v2_write_scalar "$_wsb_dir/recovery-count" "$_wsb_next"; then
            rm -f "$_wsb_dir/recovery-count" || true
            return 1
        fi
    fi
}

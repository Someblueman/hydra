#!/bin/sh
# Dashboard integration test cases sourced by test_dashboard.sh
# shellcheck disable=SC2317

test_dashboard_creation() {
    # state_v2.sh needs HYDRA_HOME, which setup_test_repo has just set.
    for library in output locks identity state_v2 tmux state dashboard; do
        # shellcheck source=/dev/null
        . "$SCRIPT_DIR/../lib/$library.sh"
    done
    print_status "Testing dashboard creation..."
    cd "$TEST_REPO_DIR" || exit 1
    for branch in $TEST_BRANCHES; do
        if ! output="$("$HYDRA_BIN" spawn "$branch" 2>&1)"; then
            print_error "Spawn failed for $branch"
            printf '%s\n' "$output"
            return 1
        fi
    done

    # --verbose keeps the "branch -> session" rows this count relies on.
    list_output="$("$HYDRA_BIN" list --verbose 2>&1)"
    if [ "$(printf '%s\n' "$list_output" | grep -c ' -> ')" -ne 3 ]; then
        print_error "Expected the three spawned heads to be listed"
        printf '%s\n' "$list_output"
        return 1
    fi
}

# Allocate the exact test prerequisite without spinning on exhaustion or exit.
dashboard_test_ensure_panes() {
    pane_session="$1"
    pcnt=$(tmux list-panes -t "$pane_session" 2>/dev/null | wc -l | tr -d ' ')
    while [ "${pcnt:-0}" -lt 3 ]; do
        if ! tmux split-window -t "$pane_session" -d; then
            print_error "Could not allocate a test pane for $pane_session"
            return 1
        fi
        previous_pcnt="$pcnt"
        pcnt=$(tmux list-panes -t "$pane_session" 2>/dev/null | wc -l | tr -d ' ')
        if [ "${pcnt:-0}" -le "$previous_pcnt" ]; then
            print_error "Test pane count did not increase for $pane_session"
            return 1
        fi
    done
}

# test_pane_collection_and_restore [PANES_PER_SESSION]; empty means the default of one.
test_pane_collection_and_restore() {
    panes_per_session="${1:-}"
    print_status "Testing pane collection and restoration (panes per session: ${panes_per_session:-default})..."
    cd "$TEST_REPO_DIR" || exit 1

    state_rows="$(state_list_heads)"
    if [ -z "$state_rows" ]; then
        print_error "No active Hydra heads found"
        return 1
    fi

    # Ensure each source session has at least 3 panes, so that collection leaves one behind
    expected_sessions=0
    while IFS=' ' read -r branch session _ai _group _ts; do
        if tmux_session_exists "$session"; then
            expected_sessions=$((expected_sessions + 1))
            dashboard_test_ensure_panes "$session" || return 1
        fi
    done <<EOF
$state_rows
EOF
    if [ "$expected_sessions" -lt 1 ]; then
        print_error "No active sessions found"
        return 1
    fi

    # Create a new dashboard session
    if ! create_dashboard_session; then
        print_error "Failed to create dashboard session"
        return 1
    fi

    # Every pane collected halves the one before it, so a detached 80x24 window
    # has no room for a fourth; six need a taller one.
    tmux resize-window -t "$DASHBOARD_SESSION" -x 200 -y 400
    initial_panes=$(tmux list-panes -t "$DASHBOARD_SESSION" 2>/dev/null | wc -l | tr -d ' ')

    [ -z "$panes_per_session" ] || export HYDRA_DASHBOARD_PANES_PER_SESSION="$panes_per_session"
    if ! collect_session_panes; then
        print_error "collect_session_panes failed"
        tmux kill-session -t "$DASHBOARD_SESSION" 2>/dev/null || true
        return 1
    fi

    collected_lines=$(wc -l < "$DASHBOARD_RESTORE_MAP" | tr -d ' ')
    expected_collected=$((expected_sessions * ${panes_per_session:-1}))
    if [ "$collected_lines" -ne "$expected_collected" ]; then
        print_error "Expected to collect $expected_collected panes, got $collected_lines"
        tmux kill-session -t "$DASHBOARD_SESSION" 2>/dev/null || true
        return 1
    fi

    after_collect_panes=$(tmux list-panes -t "$DASHBOARD_SESSION" 2>/dev/null | wc -l | tr -d ' ')
    expected_after=$((initial_panes + collected_lines))
    if [ "$after_collect_panes" -ne "$expected_after" ]; then
        print_error "Unexpected pane count in dashboard (got $after_collect_panes, expected $expected_after)"
        tmux kill-session -t "$DASHBOARD_SESSION" 2>/dev/null || true
        return 1
    fi

    # Restore
    if ! restore_panes; then
        print_error "restore_panes reported failures"
        tmux kill-session -t "$DASHBOARD_SESSION" 2>/dev/null || true
        return 1
    fi

    # After restore, initial pane count persists
    after_restore_panes=$(tmux list-panes -t "$DASHBOARD_SESSION" 2>/dev/null | wc -l | tr -d ' ')
    if [ "$after_restore_panes" -ne "$initial_panes" ]; then
        print_error "Dashboard pane count after restore is $after_restore_panes (expected $initial_panes)"
        tmux kill-session -t "$DASHBOARD_SESSION" 2>/dev/null || true
        return 1
    fi

    # Clean up dashboard session
    tmux kill-session -t "$DASHBOARD_SESSION" 2>/dev/null || true
    unset HYDRA_DASHBOARD_PANES_PER_SESSION
    print_status "Pane collection and restoration verified"
    return 0
}

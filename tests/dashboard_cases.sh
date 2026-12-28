#!/bin/sh
# Dashboard integration test cases sourced by test_dashboard.sh
# shellcheck disable=SC2317

test_dashboard_creation() {
    DASHBOARD_RESTORE_MAP="$HYDRA_HOME/.dashboard_restore"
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

dashboard_pane_count() { tmux list-panes -s -t "=hydra-dashboard" 2>/dev/null | wc -l | tr -d ' '; }

# test_pane_collection_and_restore [PANES_PER_SESSION]; empty means the default of one.
test_pane_collection_and_restore() {
    panes_per_session="${1:-}"
    print_status "Testing pane collection and restoration (panes per session: ${panes_per_session:-default})..."
    cd "$TEST_REPO_DIR" || exit 1

    # Three panes in each session, so that collection leaves one behind.
    expected=0
    for branch in $TEST_BRANCHES; do
        expected=$((expected + ${panes_per_session:-1}))
        dashboard_test_ensure_panes "=$(printf '%s' "$branch" | tr / _):" || return 1
    done
    before="$(dashboard_pane_owners)"

    if ! output="$(HYDRA_DASHBOARD_NO_ATTACH=1 HYDRA_DASHBOARD_PANES_PER_SESSION="$panes_per_session" "$HYDRA_BIN" dashboard 2>&1)"; then
        print_error "The dashboard did not open: $output"
        return 1
    fi
    if [ "$(wc -l < "$DASHBOARD_RESTORE_MAP" | tr -d ' ')" -ne "$expected" ] || [ "$(dashboard_pane_count)" -ne $((expected + 1)) ]; then
        print_error "Expected $expected collected panes beside the dashboard's own, got $(dashboard_pane_count) panes: $output"
        return 1
    fi
    # Inside no terminal there is nothing to switch to, so only the closing counts.
    "$HYDRA_BIN" dashboard-exit > /dev/null 2>&1 || true
    if ! dashboard_gone || [ -e "$DASHBOARD_RESTORE_MAP" ] || [ "$(dashboard_pane_owners)" != "$before" ]; then
        print_error "dashboard-exit did not return every pane"
        dashboard_pane_owners
        return 1
    fi
    print_status "Pane collection and restoration verified"
}

#!/bin/sh
# Leaving the dashboard, sourced by test_dashboard.sh
# shellcheck disable=SC2317

dashboard_pane_owners() {
    tmux list-panes -a -F '#{session_name} #{pane_id} #{pane_pid}' | LC_ALL=C sort
}
dashboard_client_attached() { [ -n "$(tmux list-clients -t "=hydra-dashboard" 2>/dev/null)" ]; }
dashboard_gone() { ! tmux has-session -t "=hydra-dashboard" 2>/dev/null; }

# A real client opens the dashboard and presses q.
test_dashboard_quit_key() {
    print_status "Testing q in an attached dashboard..."
    cd "$TEST_REPO_DIR" || exit 1
    before="$(dashboard_pane_owners)"
    {
        wait_for "a client in the dashboard" dashboard_client_attached >&2
        printf 'q'
        # Ends the client too, so that a dashboard q does not close fails the case.
        test_with WAIT_FOR_TIMEOUT=10 wait_for "q to close the dashboard" dashboard_gone >&2 ||
            tmux kill-session -t "=hydra-dashboard"
    } | case "$(uname -s)" in
        Darwin) TERM=xterm script -q "$TEST_BASE_DIR/tty" "$HYDRA_BIN" dashboard ;;
        *) TERM=xterm script -q -c "'$HYDRA_BIN' dashboard" "$TEST_BASE_DIR/tty" ;;
    esac > "$TEST_BASE_DIR/client" 2>&1 || true
    if ! dashboard_gone || [ "$(dashboard_pane_owners)" != "$before" ]; then
        print_error "q did not return the panes to their sessions"
        dashboard_pane_owners
        tail -n 20 "$TEST_BASE_DIR/client"
        return 1
    fi
    print_status "q returned every pane with its process"
}

# A pane whose session is gone has nowhere to go: it keeps running in the
# dashboard, and the map still names it.
test_dashboard_keeps_unrestored_panes() {
    print_status "Testing a pane that cannot be restored..."
    cd "$TEST_REPO_DIR" || exit 1
    HYDRA_DASHBOARD_NO_ATTACH=1 "$HYDRA_BIN" dashboard >/dev/null 2>&1 || return 1
    read -r lost_pane lost_session _lost_rest < "$DASHBOARD_RESTORE_MAP"
    collected_lines=$(wc -l < "$DASHBOARD_RESTORE_MAP" | tr -d ' ')
    tmux kill-session -t "=$lost_session"
    if "$HYDRA_BIN" dashboard-exit >/dev/null 2>&1; then
        print_error "dashboard-exit reported success with a pane left"
        return 1
    fi
    if [ "$(tmux list-panes -s -t "=hydra-dashboard" -F '#{pane_id}' | grep -cFx "$lost_pane")" -ne 1 ] ||
        [ "$(cut -d' ' -f1 "$DASHBOARD_RESTORE_MAP")" != "$lost_pane" ]; then
        print_error "the pane that could not be restored was lost ($collected_lines collected)"
        return 1
    fi
    # Once it has ended there is nothing left to keep.
    tmux kill-pane -t "$lost_pane"
    "$HYDRA_BIN" dashboard-exit >/dev/null 2>&1 || true
    if ! dashboard_gone || [ -e "$DASHBOARD_RESTORE_MAP" ]; then
        print_error "the dashboard was not closed after its last pane ended"
        return 1
    fi
    print_status "An unrestored pane kept running in the dashboard"
}

#!/bin/sh
# Dashboard management functions for Hydra

# Dashboard session name and restoration tracking
DASHBOARD_SESSION="hydra-dashboard"
DASHBOARD_RESTORE_MAP="$HYDRA_HOME/.dashboard_restore"

# Create a temporary dashboard session
# Usage: create_dashboard_session
# Returns: 0 on success, 1 on failure
create_dashboard_session() {
    if [ -z "$HYDRA_HOME" ]; then
        echo "Error: HYDRA_HOME not set" >&2
        return 1
    fi
    
    if tmux_session_exists "$DASHBOARD_SESSION"; then
        echo "Error: Dashboard session already exists" >&2
        echo "Use 'hydra dashboard-exit' to restore its panes and close it" >&2
        return 1
    fi
    
    tmux new-session -d -s "$DASHBOARD_SESSION" -c "$(pwd)" || return 1
    
    # Optionally skip key bindings (demo/CI environments)
    if [ -n "${HYDRA_DISABLE_HOTKEYS:-}" ]; then
        return 0
    fi

    # q runs the whole command, not this file alone: restoring panes needs the
    # other libraries. tmux runs it with its own environment and directory, so
    # the project directory and HYDRA_HOME travel with it.
    exit_cmd="cd $(tmux_shell_quote "$(pwd)") && HYDRA_HOME=$(tmux_shell_quote "$HYDRA_HOME") $(tmux_shell_quote "${HYDRA_BIN_CMD:-hydra}") dashboard-exit"
    # tmux reads the command inside double quotes and expands "#" formats.
    exit_cmd="$(printf '%s' "$exit_cmd" | sed 's/[\\"$]/\\&/g; s/#/##/g')"

    # Set up dashboard keybinding to exit - only works when in dashboard session
    tmux bind-key -T root q if-shell '[ "#{session_name}" = "hydra-dashboard" ]' \
        "run-shell \"$exit_cmd\"" \
        'send-keys q'
    
    return 0
}

# Collect panes from all active Hydra sessions
# Usage: collect_session_panes
# Honors: HYDRA_DASHBOARD_PANES_PER_SESSION
#   - unset/empty or invalid -> 1 (current behavior)
#   - number N               -> collect up to N panes per session
#   - "all"                  -> collect all panes from each session
# Returns: 0 on success, 1 on failure
collect_session_panes() {
    if ! state_has_heads; then
        echo "Error: No active Hydra sessions found" >&2
        return 1
    fi
    
    (umask 077; : > "$DASHBOARD_RESTORE_MAP")
    
    # Determine how many panes to collect per session
    per_session_raw="${HYDRA_DASHBOARD_PANES_PER_SESSION:-1}"
    case "$per_session_raw" in
        all|ALL)
            per_session_max="all"
            ;;
        ''|*[!0-9]*)
            per_session_max=1
            ;;
        *)
            per_session_max="$per_session_raw"
            ;;
    esac

    collected=0
    
    while IFS=' ' read -r branch session _ai _group _ts; do
        if ! tmux_session_exists "$session"; then
            continue
        fi
        
        # Enumerate panes for this session across all windows and collect based on policy
        pane_count_for_session=0
        windows_list="$(tmux list-windows -t "$(tmux_exact_target "$session")" -F '#{window_id}' 2>/dev/null || true)"
        # Determine how many panes to collect (never drain last pane from a session)
        total_panes_session=0
        OLDIFS="$IFS"; IFS='
'
        for w in $windows_list; do
            [ -z "$w" ] && continue
            cnt=$(tmux list-panes -t "$w" 2>/dev/null | wc -l | tr -d ' ')
            total_panes_session=$((total_panes_session + ${cnt:-0}))
        done
        IFS="$OLDIFS"
        max_to_collect=0
        if [ "$total_panes_session" -gt 1 ]; then
            if [ "$per_session_max" = "all" ]; then
                max_to_collect=$((total_panes_session - 1))
            else
                cap=$per_session_max
                remaining=$((total_panes_session - 1))
                if [ "$cap" -lt "$remaining" ]; then max_to_collect="$cap"; else max_to_collect="$remaining"; fi
            fi
        fi
        OLDIFS="$IFS"; IFS='
'
        for win in $windows_list; do
            [ -z "$win" ] && continue
            panes_list="$(tmux list-panes -t "$win" -F '#{pane_id} #{window_id}' 2>/dev/null || true)"
            for line in $panes_list; do
                # Respect per-session maximum unless set to "all"
                if [ "$pane_count_for_session" -ge "$max_to_collect" ]; then
                    break
                fi
                # Parse "pane_id window_id" safely
                pane_id="${line%% *}"
                window_id="${line#* }"
                [ -z "$pane_id" ] && continue
                _join_attempt=0
                until tmux join-pane -s "$pane_id" -t "$(tmux_exact_target "$DASHBOARD_SESSION")" 2>/dev/null; do
                    if [ "$_join_attempt" -ge "${HYDRA_DASHBOARD_JOIN_RETRIES:-3}" ]; then
                        echo "Warning: Failed to collect pane from session '$session'" >&2
                        continue 2
                    fi
                    _join_attempt=$((_join_attempt + 1))
                    sleep 0.1
                done
                # Share the space out again, or a small window has no room for
                # the next pane.
                tmux select-layout -t "$(tmux_exact_target "$DASHBOARD_SESSION")" tiled >/dev/null 2>&1 || true
                # Record original location for restoration only on success
                echo "$pane_id $session $window_id $branch" >> "$DASHBOARD_RESTORE_MAP"
                # Set pane title to show branch name
                tmux select-pane -t "$pane_id" -T "$branch" 2>/dev/null || true
                pane_count_for_session=$((pane_count_for_session + 1))
                collected=$((collected + 1))
            done
        done
        IFS="$OLDIFS"
    done <<EOF
$(state_list_heads)
EOF
    
    if [ "$collected" -eq 0 ]; then
        echo "Error: No panes could be collected" >&2
        return 1
    fi
    
    echo "Collected $collected panes for dashboard"
    return 0
}

# Arrange dashboard layout based on pane count
# Usage: arrange_dashboard_layout
# Returns: 0 on success, 1 on failure
arrange_dashboard_layout() {
    if ! tmux_session_exists "$DASHBOARD_SESSION"; then
        echo "Error: Dashboard session does not exist" >&2
        return 1
    fi
    
    # Get pane count (target session without window specifier to use current window)
    pane_count="$(tmux list-panes -t "$(tmux_exact_target "$DASHBOARD_SESSION")" | wc -l | tr -d ' ')"

    # Apply grid layout with equal percentages
    case "$pane_count" in
        1)
            # Single pane (100%), no layout needed
            ;;
        2)
            # Two panes (50%/50%) horizontally
            tmux select-layout -t "$(tmux_exact_target "$DASHBOARD_SESSION")" even-horizontal
            ;;
        3)
            # Three panes: one on top, two on bottom; rely on main-horizontal
            tmux select-layout -t "$(tmux_exact_target "$DASHBOARD_SESSION")" main-horizontal
            tmux resize-pane -t "$(tmux_exact_target "$DASHBOARD_SESSION").0" -y 20 2>/dev/null || true
            ;;
        *)
            # Many panes, use tiled and let tmux handle it
            tmux select-layout -t "$(tmux_exact_target "$DASHBOARD_SESSION")" tiled
            ;;
    esac

    tmux rename-window -t "$(tmux_exact_target "$DASHBOARD_SESSION")" "Hydra Dashboard ($pane_count heads)"
    
    return 0
}

# Move one collected pane back to its session: to the window it came from, or
# to a window of its own when that one is gone or has no room.
# Usage: restore_pane <pane_id> <session> <window_id>
restore_pane() {
    tmux_session_exists "$2" || return 1
    tmux join-pane -d -s "$1" -t "$(tmux_exact_target "$2:$3")" 2>/dev/null && return 0
    tmux break-pane -d -s "$1" -t "$(tmux_exact_target "$2")" 2>/dev/null
}

# Restore all panes to their original sessions. Panes that could not be moved
# stay in the restoration map.
# Usage: restore_panes
# Returns: 0 on success, 1 on failure
restore_panes() {
    if [ ! -f "$DASHBOARD_RESTORE_MAP" ]; then
        return 0
    fi

    restored=0
    failed=0
    unrestored=""

    while IFS=' ' read -r pane_id session window_id branch; do
        # A pane whose process ended while it was collected has nothing to restore
        tmux list-panes -a -F '#{pane_id}' 2>/dev/null | grep -Fqx -- "$pane_id" || continue
        if restore_pane "$pane_id" "$session" "$window_id"; then
            restored=$((restored + 1))
        else
            echo "Warning: Failed to restore pane for branch '$branch' to session '$session'" >&2
            failed=$((failed + 1))
            unrestored="$unrestored$pane_id $session $window_id $branch
"
        fi
    done < "$DASHBOARD_RESTORE_MAP"

    if [ "$restored" -gt 0 ]; then
        echo "Restored $restored panes to original sessions"
    fi

    if [ "$failed" -gt 0 ]; then
        printf '%s' "$unrestored" > "$DASHBOARD_RESTORE_MAP"
        echo "Warning: Failed to restore $failed panes" >&2
        return 1
    fi

    rm -f "$DASHBOARD_RESTORE_MAP"
    return 0
}

# Clean up dashboard session and restore panes
# Usage: cleanup_dashboard
# Returns: 0 on success, 1 when panes are left, and the dashboard with them
cleanup_dashboard() {
    # Killing the session would end the processes in the panes still there
    if ! restore_panes; then
        echo "The dashboard session '$DASHBOARD_SESSION' is kept because those panes are still running in it" >&2
        echo "Next: finish or close them there, then run 'hydra dashboard-exit'" >&2
        return 1
    fi

    if tmux_session_exists "$DASHBOARD_SESSION"; then
        tmux kill-session -t "$(tmux_exact_target "$DASHBOARD_SESSION")" 2>/dev/null || true
    fi

    # Clean up the q key binding
    tmux unbind-key -T root q 2>/dev/null || true

    return 0
}

# Main dashboard entry point
# Usage: cmd_dashboard
# Returns: 0 on success, 1 on failure
cmd_dashboard() {
    # Parse options (currently: --panes-per-session|-p)
    panes_per=""
    while [ $# -gt 0 ]; do
        case "$1" in
            -p|--panes-per-session)
                shift
                panes_per="${1:-}"
                if [ -z "$panes_per" ]; then
                    echo "Error: Missing value for --panes-per-session" >&2
                    return 1
                fi
                shift
                ;;
            -h|--help)
                echo "Usage: hydra dashboard [--panes-per-session N|all]" >&2
                return 0
                ;;
            --)
                shift; break ;;
            -*)
                echo "Error: Unknown option '$1'" >&2
                echo "Usage: hydra dashboard [--panes-per-session N|all]" >&2
                return 1
                ;;
            *)
                # Ignore positional args for now
                shift
                ;;
        esac
    done
    if [ -n "$panes_per" ]; then
        HYDRA_DASHBOARD_PANES_PER_SESSION="$panes_per"
        export HYDRA_DASHBOARD_PANES_PER_SESSION
    fi
    if ! check_tmux_version; then
        exit 1
    fi
    
    if ! state_has_heads; then
        echo "No active Hydra sessions found"
        echo "Use 'hydra spawn <branch>' to create sessions first"
        exit 1
    fi
    
    active_count=0
    while IFS=' ' read -r branch session _ai _group _ts; do
        if tmux_session_exists "$session"; then
            active_count=$((active_count + 1))
        fi
    done <<EOF
$(state_list_heads)
EOF
    
    if [ "$active_count" -eq 0 ]; then
        echo "No active Hydra sessions found"
        echo "Use 'hydra regenerate' to restore sessions"
        exit 1
    fi
    
    echo "Creating dashboard for $active_count active sessions..."
    
    if ! create_dashboard_session; then
        exit 1
    fi

    # Only now: a dashboard that was already running is not this command's.
    trap 'cleanup_dashboard' EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM
    
    if ! collect_session_panes; then
        exit 1
    fi
    
    if ! arrange_dashboard_layout; then
        exit 1
    fi
    
    echo ""
    echo "Dashboard created successfully!"
    echo "Controls:"
    echo "  q - Exit dashboard and restore panes"
    echo "  Ctrl+C - Force exit (emergency cleanup)"
    echo ""
    echo "Switching to dashboard..."
    sleep 1
    
    # Optionally skip attaching (useful for demos/automation)
    if [ -z "${HYDRA_DASHBOARD_NO_ATTACH:-}" ]; then
        if ! switch_to_session "$DASHBOARD_SESSION"; then
            exit 1
        fi
    else
        echo "Attach suppressed by HYDRA_DASHBOARD_NO_ATTACH=1" >&2
    fi
    
    # Outside tmux the attach above lasted until the user left the dashboard,
    # so the trap restores the panes now. Inside tmux, or without attaching,
    # the dashboard has only just opened: q or dashboard-exit restores them.
    if [ -n "${TMUX:-}" ] || [ -n "${HYDRA_DASHBOARD_NO_ATTACH:-}" ]; then
        trap - EXIT INT TERM
    fi
    return 0
}

# Internal command to exit dashboard (called by 'q' key)
# Usage: cmd_dashboard_exit
# Returns: 0 on success, 1 on failure  
cmd_dashboard_exit() {
    echo "Exiting dashboard and restoring panes..."
    cleanup_dashboard || return 1
    
    # Try to switch back to a regular session if possible
    if state_has_heads; then
        # Find first active session to switch to
        while IFS=' ' read -r branch session _ai _group _ts; do
            if tmux_session_exists "$session"; then
                echo "Switching to session '$session' ($branch)"
                switch_to_session "$session"
                return 0
            fi
        done <<EOF
$(state_list_heads)
EOF
    fi
    
    # If no sessions available, just detach
    if [ -n "${TMUX:-}" ]; then
        tmux detach-client
    fi
    
    return 0
}

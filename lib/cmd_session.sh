#!/bin/sh
# Hydra command handlers


cmd_switch() {
    if [ "$#" -gt 1 ]; then
        cli_error switch invalid_input "Expected at most one branch" "run hydra switch [branch]"
        return 1
    fi

    # Interactive session switcher
    if ! state_has_heads; then
        echo "No active Hydra heads to switch to"
        return 1
    fi

    if [ "$#" -eq 1 ]; then
        _cs_branch="$1"
        _cs_session="$(get_session_for_branch "$_cs_branch" 2>/dev/null || true)"
        if [ -z "$_cs_session" ]; then
            cli_error switch not_found "No Hydra head found for branch '$_cs_branch'" "run hydra list"
            return 1
        fi
        if [ "$(get_terminal_mode_for_branch "$_cs_branch" 2>/dev/null || echo interactive)" = headless ]; then
            cli_error switch unavailable "Head '$_cs_branch' is headless and has no attachable terminal" "use hydra exec --branch $_cs_branch or hydra list"
            return 1
        fi
        switch_to_session "$_cs_session"
        return $?
    fi

    # If inside tmux, use tmux's interactive switcher
    if [ -n "${TMUX:-}" ]; then
        # Batch tmux observation for this command
        tmux_load_snapshot

        # Build session list for fzf or simple menu (tab-separated: branch, session)
        sessions=""
        while IFS=' ' read -r branch session _rest; do
            if tmux_snapshot_has_session "$session"; then
                sessions="${sessions}${branch}	${session}
"
            fi
        done <<EOF
$(state_list_heads)
EOF
        
        if [ -z "$sessions" ]; then
            echo "No active sessions found"
            return 1
        fi
        
        # Use fzf if available, otherwise simple menu
        if command -v fzf >/dev/null 2>&1; then
            selection="$(printf '%s' "$sessions" | fzf --prompt="Switch to: " --height=10 --with-nth=1 --delimiter="$(printf '\t')" --preview='cut -f2')"
        else
            echo "Active sessions:"
            i=1
            printf '%s' "$sessions" | while IFS='	' read -r branch session; do
                [ -z "$branch" ] && continue
                echo "$i) $branch ($session)"
                i=$((i + 1))
            done
            session_count="$(printf '%s' "$sessions" | grep -c . || true)"
            printf "Select session (1-%d): " "$session_count"
            read -r choice

            case "$choice" in
                ''|*[!0-9]*)
                    echo "Invalid selection: must be a number" >&2
                    return 1
                    ;;
            esac

            if [ "$choice" -lt 1 ] || [ "$choice" -gt "$session_count" ]; then
                echo "Invalid selection: must be between 1 and $session_count" >&2
                return 1
            fi

            selection="$(printf '%s' "$sessions" | sed -n "${choice}p")"
        fi
        
        if [ -n "$selection" ]; then
            session_name="$(printf '%s' "$selection" | cut -f2)"
            if [ -n "$session_name" ]; then
                switch_to_session "$session_name"
            fi
        fi
    else
        echo "Error: Not inside a tmux session"
        echo "Use 'tmux attach -t <session>' to attach to a session"
        return 1
    fi
}

cmd_kill() {
    _load_lib cmd_fleet
    cmd_fleet_dispatch kill "$@"
}

cmd_cycle_layout() {
    cycle_layout
}

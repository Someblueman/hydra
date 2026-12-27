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
    branch=""
    kill_all=false
    dry_run=false
    force=false
    kill_protect_untracked=false
    kill_group=""
    transcript_policy=none

    while [ $# -gt 0 ]; do
        case "$1" in
            --all)
                kill_all=true
                shift
                ;;
            --dry-run)
                dry_run=true
                shift
                ;;
            --force)
                force=true
                shift
                ;;
            --protect-untracked)
                # Consumed by the teardown preflight in lib/kill.sh.
                # shellcheck disable=SC2034
                kill_protect_untracked=true
                shift
                ;;
            --transcript)
                [ $# -ge 2 ] || { echo "Error: --transcript requires none, redacted, or full" >&2; return 1; }
                transcript_policy="$2"
                case "$transcript_policy" in none|redacted|full) ;; *) echo "Error: invalid transcript policy '$transcript_policy'" >&2; return 1 ;; esac
                shift 2
                ;;
            -g|--group)
                if [ -n "$kill_group" ]; then
                    echo "Error: Cannot specify more than one group" >&2
                    usage_command kill >&2
                    return 1
                fi
                if [ "$#" -lt 2 ]; then
                    echo "Error: $1 requires a group name" >&2
                    usage_command kill >&2
                    return 1
                fi
                shift
                case "$1" in
                    ''|-*)
                        echo "Error: --group requires a group name" >&2
                        usage_command kill >&2
                        return 1
                        ;;
                esac
                kill_group="$1"
                shift
                ;;
            -*)
                echo "Error: Unknown option '$1'" >&2
                usage_command kill >&2
                return 1
                ;;
            *)
                if [ -z "$branch" ]; then
                    branch="$1"
                else
                    echo "Error: Too many arguments" >&2
                    usage_command kill >&2
                    return 1
                fi
                shift
                ;;
        esac
    done
    if [ "$kill_all" = true ] && [ -n "$branch" ]; then
        echo "Error: Cannot specify both branch name and --all" >&2
        usage_command kill >&2
        return 1
    fi

    if [ -n "$kill_group" ] && [ -n "$branch" ]; then
        echo "Error: Cannot specify both branch name and --group" >&2
        usage_command kill >&2
        return 1
    fi

    if [ -n "$kill_group" ] && [ "$kill_all" = true ]; then
        echo "Error: Cannot specify both --all and --group" >&2
        usage_command kill >&2
        return 1
    fi

    if [ "$dry_run" = true ]; then
        if [ "$kill_all" = true ]; then
            mappings="$(state_list_heads)"
        elif [ -n "$kill_group" ]; then
            mappings="$(state_list_heads_for_group "$kill_group")"
        elif [ -n "$branch" ]; then
            mappings="$(state_list_heads | awk -v branch="$branch" '$1 == branch')"
        else
            echo "Error: Branch name required" >&2
            usage_command kill >&2
            return 1
        fi
        kill_preview_heads "$mappings"
        return $?
    fi

    HYDRA_TEARDOWN_TRANSCRIPT_POLICY="$transcript_policy"
    export HYDRA_TEARDOWN_TRANSCRIPT_POLICY

    if [ "$kill_all" = true ]; then
        kill_all_sessions "$force"
        return $?
    fi

    if [ -n "$kill_group" ]; then
        mappings="$(state_list_heads_for_group "$kill_group")"
        if [ -z "$mappings" ]; then
            echo "No sessions found in group '$kill_group'"
            return 1
        fi

        count="$(echo "$mappings" | wc -l | tr -d ' ')"

        if [ "$force" != true ] && [ -t 0 ] && [ -z "${CI:-}" ] && [ -z "${HYDRA_NONINTERACTIVE:-}" ]; then
            confirm "Kill all $count sessions in group '$kill_group'?" || { echo "Aborted"; return 0; }
        fi

        echo "Killing $count sessions in group '$kill_group'..."
        # The list is on descriptor 3, so a prompt inside the loop reads the
        # user's answer and not the next head.
        _ck_failed=0
        while IFS=' ' read -r b _s _a _g <&3; do
            echo "  Killing $b..."
            kill_single_head "$b" "$_s" || _ck_failed=$((_ck_failed + 1))
        done 3<<EOF
$mappings
EOF
        if [ "$_ck_failed" -gt 0 ]; then
            echo "Failed: $_ck_failed of $count sessions were not killed" >&2
            return 1
        fi
        echo "Done"
        return 0
    fi

    if [ -z "$branch" ]; then
        echo "Error: Branch name required" >&2
        usage_command kill >&2
        return 1
    fi
    
    session="$(get_session_for_branch "$branch" 2>/dev/null || true)"
    
    if [ -z "$session" ]; then
        echo "No session found for branch '$branch'"
        return 1
    fi
    
    # Skip confirmation in non-interactive environments (CI, tests)
    if [ "$force" != true ] && [ -t 0 ] && [ -z "${CI:-}" ] && [ -z "${HYDRA_NONINTERACTIVE:-}" ]; then
        confirm "Remove head $branch? This closes its terminal and deletes its worktree; branch $branch is kept." || {
            echo "Aborted"
            return 0
        }
    else
        echo "Removing head $branch (session: $session) [non-interactive mode]"
    fi

    if kill_single_head "$branch" "$session"; then
        echo "Removed $branch. Branch kept; 'hydra lifecycle $branch' shows its history."
    else
        echo "Failed to remove head '$branch'; see the messages above for what was left in place" >&2
        return 1
    fi
}

cmd_cycle_layout() {
    cycle_layout
}

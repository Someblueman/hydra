#!/bin/sh
# Kill session functions for Hydra
# POSIX-compliant shell script
#
# Provides session kill capabilities for single and bulk operations.
# Dependencies: paths.sh, git.sh, tmux.sh, state.sh

# Show active-head teardown targets without touching sessions, state, or the index.
# Usage: kill_preview_heads <state_list_heads rows>
kill_preview_heads() {
    _kp_mappings="$1"
    echo "Dry run: no changes will be made."
    if [ -z "$_kp_mappings" ]; then
        echo "No active Hydra heads selected"
        return 0
    fi

    while IFS=' ' read -r _kp_branch _kp_session _kp_rest; do
        [ -n "$_kp_branch" ] || continue
        _kp_path="$(_state_read_field "$_kp_branch" worktree 2>/dev/null || true)"
        _kp_tracked=unknown
        _kp_untracked=unknown
        _kp_unavailable=""
        if [ -z "$_kp_path" ] || [ ! -d "$_kp_path" ] || [ ! -r "$_kp_path" ] || [ ! -x "$_kp_path" ]; then
            _kp_unavailable="Worktree unavailable: recorded path is missing or unreadable."
        elif ! _kp_top="$(GIT_OPTIONAL_LOCKS=0 git -C "$_kp_path" rev-parse --show-toplevel 2>/dev/null)" ||
             [ "$_kp_top" != "$_kp_path" ]; then
            _kp_unavailable="Worktree unavailable: recorded path is not a readable Git worktree."
        elif ! _kp_status="$(GIT_OPTIONAL_LOCKS=0 git -C "$_kp_path" status --porcelain=v1 --untracked-files=normal 2>/dev/null)"; then
            _kp_unavailable="Worktree unavailable: Git status could not be read."
        else
            _kp_tracked=no
            _kp_untracked=no
            while IFS= read -r _kp_line; do
                case "$_kp_line" in
                    '?? '*) _kp_untracked=yes ;;
                    '') ;;
                    *) _kp_tracked=yes ;;
                esac
            done <<EOF
$_kp_status
EOF
        fi

        printf '\nBranch: %s\nSession: %s\nWorktree: %s\n' "$_kp_branch" "$_kp_session" "$_kp_path"
        [ -z "$_kp_unavailable" ] || printf '%s\n' "$_kp_unavailable"
        printf 'Uncommitted changes: %s\nUntracked changes: %s\nBranch kept.\n' "$_kp_tracked" "$_kp_untracked"
    done <<EOF
$_kp_mappings
EOF
}

# Preflight a head before destroying tmux or state.
# Usage: _kill_preflight <branch>
# Returns: 0 if teardown may proceed, 1 if the worktree is not removable
_kill_preflight() {
    _pf_branch="$1"
    _pf_path="$(_state_read_field "$_pf_branch" worktree || true)"
    if [ -n "$_pf_path" ] && [ -d "$_pf_path" ]; then
        _pf_norm="$(worktree_physical_path "$_pf_path")"
        if ! check_worktree_removable "$_pf_norm" "${kill_protect_untracked:-false}"; then
            echo "Error: Refusing to kill '$_pf_branch'; session and state left intact" >&2
            return 1
        fi
    fi
    return 0
}

# Tear down tmux, worktree, durable lifecycle state, and messages after preflight.
# Usage: _kill_teardown <branch> <session>
# Returns: 0 on success, 1 if worktree deletion failed
_kill_teardown() {
    # Held to the end, so that the head is not started again or removed twice
    # meanwhile. The project's state lock is not: removing a large worktree
    # takes seconds, and other heads report to that state.
    _td_lock=""
    if lifecycle_load_head "$1" >/dev/null 2>&1; then
        _td_lock="resume_${LIFECYCLE_PROJECT_ID}_${LIFECYCLE_HEAD_ID}"
        acquire_lock "$_td_lock" "remove head" || {
            echo "  Another command is starting or removing '$1'; it was left as it is" >&2
            return 1
        }
    fi
    if _kill_teardown_held "$1" "$2"; then _td_status=0; else _td_status=1; fi
    [ -z "$_td_lock" ] || release_lock "$_td_lock"
    return "$_td_status"
}

# True when this command runs inside a session.
# Usage: _kill_inside <session>
_kill_inside() {
    [ -n "${TMUX_PANE:-}" ] && [ "$(tmux display-message -p -t "$TMUX_PANE" '#{session_name}' 2>/dev/null)" = "$1" ]
}

_kill_teardown_held() {
    _td_branch="$1"
    _td_session="$2"

    _td_before="$(_state_read_field "$_td_branch" desired-state 2>/dev/null || true)"
    lifecycle_prepare_teardown "$_td_branch" "$_td_session" \
        "${HYDRA_TEARDOWN_TRANSCRIPT_POLICY:-none}" || return 1

    # Serialize the durable head transition before irreversible tmux teardown.
    if ! _lock_head_state; then
        echo "  Failed to acquire state lock; session left intact" >&2
        return 1
    fi

    _td_mode="$(get_terminal_mode_for_branch "$_td_branch" 2>/dev/null || echo interactive)"
    if [ "$_td_before" = stopped ]; then
        # Its terminal was closed when it stopped; the name may be another head's now.
        echo "  The head was already stopped, completing durable teardown..."
    elif [ "$_td_mode" = headless ] || [ "$_td_session" = - ]; then
        echo "  Headless execution has no tmux session; completing durable teardown..."
    elif tmux_session_exists "$_td_session"; then
        echo "  Killing tmux session '$_td_session'..."
        if _kill_inside "$_td_session"; then
            # This terminal closes now; the rest is done without it.
            trap '' HUP
            exec >/dev/null 2>&1 </dev/null
        fi
        if ! tmux kill-session -t "$(tmux_exact_target "$_td_session")" 2>/dev/null; then
            echo "  Failed to kill tmux session '$_td_session'" >&2
            _unlock_head_state
            return 1
        fi
        tmux_clear_snapshot
    else
        echo "  Session '$_td_session' not found, completing durable teardown..."
    fi
    _unlock_head_state

    _td_path="$(_state_read_field "$_td_branch" worktree || true)"
    if [ -n "$_td_path" ] && [ -d "$_td_path" ]; then
        _td_norm="$(worktree_physical_path "$_td_path")"
        # The agent could still write after the preflight, up to the end of its
        # session (a question may have been open meanwhile).
        if ! check_worktree_removable "$_td_norm" "${kill_protect_untracked:-false}" recheck; then
            echo "  The files changed while the head was being removed; worktree and state of '$_td_branch' kept" >&2
            return 1
        fi
        echo "  Removing worktree at '$_td_norm'..."
        if ! delete_worktree "$_td_norm" force; then
            echo "  Failed to remove worktree for '$_td_branch'" >&2
            return 1
        fi
    fi

    cleanup_messages_for_branch "$_td_branch"

    if ! parallel_release_head_records "$_td_branch"; then
        echo "  Parallel claims or resources remain recorded for recovery" >&2
        return 1
    fi

    lifecycle_finish_teardown "$_td_branch" "$_td_session"
}

# Kill a single Hydra head (session, worktree, and durable state)
# Usage: kill_single_head <branch> <session>
# Returns: 0 on success, 1 on failure
kill_single_head() {
    branch="$1"
    session="$2"

    if [ -z "$branch" ] || [ -z "$session" ]; then
        echo "Error: Branch and session are required" >&2
        return 1
    fi

    _kill_preflight "$branch" && _kill_teardown "$branch" "$session"
}

# Kill all active hydra sessions
# Usage: kill_all_sessions [force]
# force: "true" to skip confirmation
# Returns: 0 on success, 1 on failure
kill_all_sessions() {
    force="${1:-false}"

    if ! state_has_heads; then
        echo "No active Hydra heads to kill"
        return 0
    fi

    mappings="$(state_list_heads)"
    count="$(echo "$mappings" | wc -l | tr -d ' ')"

    echo "The following hydra heads will be killed:"
    while IFS=' ' read -r branch session _ai _group _ts; do
        if [ -n "$branch" ] && [ -n "$session" ]; then
            echo "  $branch -> $session"
        fi
    done <<EOF
$mappings
EOF

    # Handle confirmation
    if [ "$force" != "true" ]; then
        # Check if we're in interactive mode
        if [ -t 0 ] && [ -z "${CI:-}" ] && [ -z "${HYDRA_NONINTERACTIVE:-}" ]; then
            # Interactive mode - ask for confirmation
            echo ""
            confirm "Kill all $count hydra heads?" || { echo "Aborted"; return 0; }
        else
            # Non-interactive mode without force - fail safe
            echo "Error: Cannot kill all sessions in non-interactive mode without --force" >&2
            return 1
        fi
    else
        echo ""
        echo "Killing all $count hydra heads (--force specified)..."
    fi

    succeeded=0
    failed=0

    # Process each mapping. The list is on descriptor 3, so a prompt inside the
    # loop reads the user's answer and not the next head.
    while IFS=' ' read -r branch session _ai _group _ts <&3; do
        if [ -z "$branch" ] || [ -z "$session" ]; then
            continue
        fi

        echo ""
        echo "Killing hydra head '$branch' (session: $session)..."

        if kill_single_head "$branch" "$session"; then
            succeeded=$((succeeded + 1))
            echo "  Successfully killed hydra head '$branch'"
        else
            failed=$((failed + 1))
        fi
    done 3<<EOF
$mappings
EOF

    echo ""
    echo "Kill all complete:"
    echo "  Succeeded: $succeeded"
    if [ "$failed" -gt 0 ]; then
        echo "  Failed: $failed"
        return 1
    fi

    return 0
}

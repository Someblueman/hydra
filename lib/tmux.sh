#!/bin/sh
# tmux helper functions for Hydra

# Exact-match form of a tmux target that names a session.
# Usage: tmux_exact_target <session>[:<window>[.<pane>]]
# tmux resolves a bare `-t name` by exact name, then by unique prefix, then as
# an fnmatch pattern, so once session "zed" is gone `-t zed` selects "zed-two".
# A leading "=" forces an exact session match. The ":" keeps the name in the
# session position for commands whose target is a window or a pane (tmux reads
# "=zed" there as a pane called "=zed"); "=zed:" is accepted by every
# session, window and pane command. Session ids keep working ("=$3:" is the
# exact id). Window ids (@N), pane ids (%N), {tokens}, the empty string and
# targets that are already exact pass through unchanged.
# tui_attach.sh, which also runs without this file, writes the same "=<session>:" form inline.
tmux_exact_target() {
    case "$1" in
        ''|=*|@*|%*|'{'*) printf '%s\n' "$1" ;;
        *:*) printf '=%s\n' "$1" ;;
        *) printf '=%s:\n' "$1" ;;
    esac
}

# Check if a tmux session exists
# Usage: tmux_session_exists <session_name>
# Returns: 0 if exists, 1 if not. A session that Hydra started for a head of
# another project counts as absent: after tmux ended, a name on record here can
# have been taken there, and nothing of this project may act on that session.
tmux_session_exists() {
    _tse_session="$1"
    if [ -z "$_tse_session" ]; then
        return 1
    fi

    # Always live-probe. A loaded snapshot is for batch list/status/TUI
    # observation only; mutation paths (spawn, send-keys, kill) must not
    # miss a session created after the snapshot was taken.
    _tse_target="$(tmux_exact_target "$_tse_session")"
    tmux has-session -t "$_tse_target" 2>/dev/null || return 1
    # Of the session itself: a session without the variable is accepted (the
    # dashboard, a session restored by a tmux plugin).
    _tse_head="$(tmux show-environment -t "$_tse_target" HYDRA_HEAD_ID 2>/dev/null)" || return 0
    case "$_tse_head" in HYDRA_HEAD_ID=?*) _tmux_head_is_ours "${_tse_head#*=}" ;; esac
}

# True for a head of the current project, and when no project is known.
_tmux_head_is_ours() {
    [ -n "${HYDRA_STATE_V2_ROOT:-}" ] && hydra_load_project_id 2>/dev/null || return 0
    [ -d "$HYDRA_STATE_V2_ROOT/projects/$HYDRA_LOADED_PROJECT_ID/heads/$1" ]
}

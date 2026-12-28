#!/bin/sh
# tmux helper functions for Hydra

# Check if tmux is available and meets version requirement
# Usage: check_tmux_version
# Returns: 0 if tmux >= 3.0, 1 otherwise
check_tmux_version() {
    if ! command -v tmux >/dev/null 2>&1; then
        echo "Error: tmux is not installed or not on PATH" >&2
        echo "Next: install tmux 3.0 or newer (apt/brew), then run hydra doctor" >&2
        return 1
    fi
    
    # A tmux that is on PATH but cannot report a version is not usable. An
    # unparsable version must fail here: a numeric test against an empty
    # string is an error, not "old enough".
    if ! version="$(tmux -V 2>/dev/null)" || [ -z "$version" ]; then
        echo "Error: tmux is on PATH but 'tmux -V' failed" >&2
        echo "Next: install a working tmux 3.0 or newer, then run hydra doctor" >&2
        return 1
    fi
    version="$(printf '%s\n' "$version" | sed -n '1s/^[^ ]* //p')"
    major="$(printf '%s\n' "$version" | cut -d'.' -f1)"

    # Convert to number for comparison (handle versions like "3.2a")
    major_num="$(printf '%s\n' "$major" | sed 's/[^0-9]//g')"

    if [ -z "$major_num" ]; then
        echo "Error: cannot determine the tmux version from '$version'" >&2
        echo "Next: install tmux 3.0 or newer, then run hydra doctor" >&2
        return 1
    fi
    if [ "$major_num" -lt 3 ]; then
        echo "Error: tmux version $version is too old (need >= 3.0)" >&2
        echo "Next: upgrade tmux to 3.0 or newer, then run hydra doctor" >&2
        return 1
    fi

    return 0
}

# Quote one string as a single POSIX sh word.
# Usage: tmux_shell_quote <string>
tmux_shell_quote() {
    printf "'%s'" "$(printf '%s' "$1" | sed "s/'/'\\\\''/g")"
}

# Split a pane, giving the new one a percentage of the space.
# Usage: tmux_split_percent <percent> <split-window options...>
# tmux 3.4 fails `-p` in a session no client has attached to ("size missing");
# tmux 3.0 does not know a percentage for `-l`.
tmux_split_percent() {
    _tsp_percent="$1"
    shift
    tmux split-window -l "$_tsp_percent%" "$@" 2>/dev/null || tmux split-window -p "$_tsp_percent" "$@"
}

# Reduce a window to its first pane, then split it into a built-in layout:
# "dev" is two columns (70% and 30%), "full" also splits the right one.
# Usage: tmux_apply_panes <dev|full> <pane target up to the index> <cwd>
tmux_apply_panes() {
    tmux kill-pane -a -t "${2}0" 2>/dev/null || true
    tmux_split_percent 30 -t "${2}0" -h -c "$3"
    [ "$1" != full ] || tmux_split_percent 30 -t "${2}1" -v -c "$3"
    tmux select-pane -t "${2}0"
}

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
# Files that also run without this one (state.sh, tui_attach.sh) write the same "=<session>:" form inline.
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

# Snapshot lookup for observation loops that just called tmux_load_snapshot.
# Usage: tmux_snapshot_has_session <session_name>
# Returns: 0 if the snapshot lists the session, else live tmux_session_exists
tmux_snapshot_has_session() {
    _tse_session="$1"
    if [ -z "$_tse_session" ]; then
        return 1
    fi
    if [ -n "${_TMUX_SNAPSHOT_LOADED:-}" ]; then
        # A whole line of the snapshot (what grep -Fqx matched), found by the
        # shell itself: never a prefix of another session's name.
        case "
$_TMUX_SNAPSHOT_SESSIONS
" in
            *"
$_tse_session
"*) return 0 ;;
        esac
        return 1
    fi
    tmux_session_exists "$_tse_session"
}

# Load a one-shot snapshot of session names for batch observation.
# Usage: tmux_load_snapshot
# Sets: _TMUX_SNAPSHOT_LOADED, _TMUX_SNAPSHOT_SESSIONS (one name per line;
# without the sessions of other projects' heads, as in tmux_session_exists)
tmux_load_snapshot() {
    _TMUX_SNAPSHOT_SESSIONS=""
    while IFS=: read -r _tls_name _tls_head; do
        [ -n "$_tls_name" ] || continue
        [ -z "$_tls_head" ] || _tmux_head_is_ours "$_tls_head" || continue
        _TMUX_SNAPSHOT_SESSIONS="${_TMUX_SNAPSHOT_SESSIONS:+$_TMUX_SNAPSHOT_SESSIONS
}$_tls_name"
    done <<EOF
$(tmux list-sessions -F '#{session_name}:#{@hydra_head}' 2>/dev/null || true)
EOF
    _TMUX_SNAPSHOT_LOADED=1
}

# Clear a previously loaded tmux snapshot (callers fall back to live probes).
# Usage: tmux_clear_snapshot
tmux_clear_snapshot() {
    _TMUX_SNAPSHOT_LOADED=""
    _TMUX_SNAPSHOT_SESSIONS=""
}

# WARNING: SECURITY SENSITIVE
# This function executes arbitrary commands in tmux sessions.
# Only call with trusted, validated input - never with user input.
# Commands are executed with the user's shell privileges.
#
# Type one line and press Enter. The text goes in as it is, also where it is the
# name of a key; tmux takes a trailing ";" for its own command separator.
# Usage: tmux_type_line <exact-target> <text>
tmux_type_line() {
    case "$2" in *';') set -- "$1" "${2%;}\\;" ;; esac
    tmux send-keys -t "$1" -l -- "$2" && tmux send-keys -t "$1" Enter
}

# Resolve a shell pane for broadcast. Prefer a non-agent pane.
# Usage: find_broadcast_pane <session> [ai_tool]
# Prints session:window.pane on stdout. Returns 1 if only the agent pane exists.
find_broadcast_pane() {
    _fb_session="$1"
    _fb_ai="${2:-}"

    if [ -z "$_fb_session" ]; then
        return 1
    fi

    _fb_panes="$(tmux list-panes -t "$(tmux_exact_target "$_fb_session")" -F '#{window_index}.#{pane_index} #{pane_current_command}' 2>/dev/null || true)"
    if [ -z "$_fb_panes" ]; then
        return 1
    fi

    _fb_shell=""
    _fb_has_live_agent=0
    _fb_map_agent=0
    if [ -n "$_fb_ai" ] && [ "$_fb_ai" != "-" ]; then
        _fb_map_agent=1
    fi

    while IFS=' ' read -r _fb_idx _fb_cmd; do
        [ -n "$_fb_idx" ] || continue
        _fb_is_shell=0
        case "$_fb_cmd" in
            sh|bash|dash|zsh|fish|-sh|-bash|-dash|-zsh|-fish)
                _fb_is_shell=1
                ;;
        esac
        _fb_is_agent=0
        case "$_fb_cmd" in
            claude|codex|cursor|cursor-agent|agy|opencode|copilot|aider|gemini)
                _fb_is_agent=1
                ;;
        esac
        # Skip :0.0 only while a live agent occupies it. After the agent
        # exits back to a shell, that pane is a valid broadcast target even
        # if the map still records an AI tool. Unknown :0.0 commands still
        # honor stored AI so we do not type into a renamed agent process.
        if [ "$_fb_idx" = "0.0" ]; then
            if [ "$_fb_is_agent" -eq 1 ]; then
                _fb_has_live_agent=1
                continue
            fi
            if [ "$_fb_is_shell" -eq 0 ] && [ "$_fb_map_agent" -eq 1 ]; then
                _fb_has_live_agent=1
                continue
            fi
        fi
        if [ "$_fb_is_shell" -eq 1 ]; then
            _fb_shell="${_fb_session}:${_fb_idx}"
            break
        fi
    done <<EOF
$_fb_panes
EOF

    if [ -n "$_fb_shell" ]; then
        printf '%s\n' "$_fb_shell"
        return 0
    fi

    if [ "$_fb_has_live_agent" -eq 1 ]; then
        return 1
    fi

    printf '%s\n' "${_fb_session}:0.0"
    return 0
}

# Usage: _tmux_require_session <session_name>
_tmux_require_session() {
    if [ -z "$1" ]; then
        echo "Error: Session name is required" >&2
        return 1
    fi
    if ! tmux_session_exists "$1"; then
        echo "Error: Session does not exist: $1" >&2
        return 1
    fi
}

# Switch to a tmux session
# Usage: switch_to_session <session_name>
# Returns: 0 on success, 1 on failure
switch_to_session() {
    session="$1"
    
    _tmux_require_session "$session" || return 1
    
    if [ -n "${TMUX:-}" ]; then
        tmux switch-client -t "$(tmux_exact_target "$session")" || return 1
    else
        tmux attach-session -t "$(tmux_exact_target "$session")" || return 1
    fi
    
    return 0
}

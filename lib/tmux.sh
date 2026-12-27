#!/bin/sh
# tmux helper functions for Hydra

# Validate AI command against allowlist
# Usage: validate_ai_command <command>
# Returns: 0 if valid, 1 if invalid
validate_ai_command() {
    command="$1"
    
    if [ -z "$command" ]; then
        echo "Error: AI command cannot be empty" >&2
        echo "Next: pass --no-agent for a shell-only head, or name an agent with --profile" >&2
        return 1
    fi
    
    case "$command" in
        "claude"|"codex"|"cursor"|"agy"|"opencode"|"copilot"|"aider"|"gemini")
            return 0
            ;;
        *)
            echo "Error: Unsupported AI command: $command" >&2
            echo "Supported: claude, codex, cursor, agy, opencode, copilot, aider, gemini" >&2
            echo "Next: pass --no-agent for a shell-only head, or pass --ai with a supported tool" >&2
            return 1
            ;;
    esac
}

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

# Compare the running tmux version against a minimum.
# Usage: tmux_version_at_least <major> <minor>
# Returns: 0 when tmux -V reports at least major.minor; 1 when older or when
# the version cannot be parsed (callers then take the conservative path).
tmux_version_at_least() {
    _tva_parsed="$(tmux -V 2>/dev/null | sed -n '1s/^[^0-9]*\([0-9][0-9]*\)\.\([0-9][0-9]*\).*$/\1 \2/p')"
    [ -n "$_tva_parsed" ] || return 1
    _tva_major="${_tva_parsed% *}"
    _tva_minor="${_tva_parsed#* }"
    [ "$_tva_major" -gt "$1" ] && return 0
    [ "$_tva_major" -eq "$1" ] && [ "$_tva_minor" -ge "$2" ]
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

# Send keys to the primary pane (session:0.0), never "whatever is active".
# Usage: send_keys_to_session <session_name> <keys>
# Returns: 0 on success, 1 on failure
send_keys_to_session() {
    session="$1"
    keys="$2"

    if [ -z "$session" ] || [ -z "$keys" ]; then
        echo "Error: Session name and keys are required" >&2
        return 1
    fi

    if ! tmux_session_exists "$session"; then
        echo "Error: Session does not exist: $session" >&2
        return 1
    fi

    tmux_type_line "$(tmux_exact_target "${session}:0.0")" "$keys" || return 1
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

# tmux new-session -d, tried up to three times while the system has no terminal
# device to give. macOS refuses one ("fork failed: Device not configured") for a
# moment when several are opened at once; nothing is left of a refused session.
_tmux_new_session() {
    _tns_try=1
    while ! _tns_error="$(tmux new-session -d "$@" 2>&1)"; do
        case "$_tns_error" in *"fork failed: Device not configured"*) ;; *) _tns_try=3 ;; esac
        if [ "$_tns_try" -ge 3 ]; then
            [ -z "$_tns_error" ] || printf '%s\n' "$_tns_error" >&2
            return 1
        fi
        _tns_try=$((_tns_try + 1))
        sleep 1
    done
}

# Create a new tmux session
# Usage: create_session <session_name> <start_directory> [pane_command] [NAME=value ...]
# pane_command, when non-empty, runs in the first pane instead of the login
# shell. NAME=value pairs become the session environment before that pane
# starts, so every later window and pane inherits them: tmux 3.2+ receives
# them through `new-session -e`; tmux 3.0/3.1 receives `set-environment`
# immediately after creation, and the pane command must export them itself.
# Returns: 0 on success, 1 on failure
create_session() {
    session="$1"
    start_dir="$2"
    _cs_command="${3:-}"
    if [ $# -gt 3 ]; then
        shift 3
    else
        set --
    fi

    if [ -z "$session" ] || [ -z "$start_dir" ]; then
        echo "Error: Session name and directory are required" >&2
        return 1
    fi

    if ! [ -d "$start_dir" ]; then
        echo "Error: Directory does not exist: $start_dir" >&2
        return 1
    fi

    if tmux_session_exists "$session"; then
        echo "Error: Session already exists: $session" >&2
        return 1
    fi

    _cs_env_flags=0
    if [ $# -gt 0 ] && tmux_version_at_least 3 2; then
        _cs_env_flags=1
        # Rotate NAME=value into "-e NAME=value" argument pairs.
        for _cs_pair in "$@"; do
            set -- "$@" -e "$_cs_pair"
            shift
        done
    fi
    _cs_target="$(tmux_exact_target "$session")"
    if [ "$_cs_env_flags" -eq 1 ]; then
        _tmux_new_session -s "$session" -c "$start_dir" "$@" ${_cs_command:+"$_cs_command"} || return 1
    else
        _tmux_new_session -s "$session" -c "$start_dir" ${_cs_command:+"$_cs_command"} || return 1
        for _cs_pair in "$@"; do
            tmux set-environment -t "$_cs_target" "${_cs_pair%%=*}" "${_cs_pair#*=}" || {
                tmux kill-session -t "$_cs_target" 2>/dev/null || true
                return 1
            }
        done
    fi

    # Hydra's public pane-target contract is session:0.0. Normalize indexes even
    # when the user's global tmux configuration starts windows or panes at 1.
    if ! _created_window="$(tmux display-message -p -t "$_cs_target" '#{window_index}' 2>/dev/null)" ||
        ! tmux set-option -t "$_cs_target" base-index 0 >/dev/null ||
        ! tmux set-window-option -t "$_cs_target" pane-base-index 0 >/dev/null ||
        { [ "$_created_window" != "0" ] &&
            ! tmux move-window -s "$(tmux_exact_target "$session:$_created_window")" -t "$(tmux_exact_target "$session:0")"; }; then
        tmux kill-session -t "$_cs_target" 2>/dev/null || true
        return 1
    fi
    tmux_clear_snapshot
    return 0
}

# Write the POSIX sh launcher that a head session's first pane runs.
# Usage: write_session_launcher <file> <worktree> <branch> <agent_label> <repo_name> <agent_command> [NAME=value ...]
# The launcher exports the head environment, prints a short context banner,
# runs the agent command (if any) as the pane's foreground process group, and
# finally execs the user's interactive shell so the pane stays usable after the
# agent exits. Nothing is typed into the shell or recorded in its history;
# exact identities and paths stay in `hydra provenance` and the launcher file.
# Returns: 0 on success, 1 on failure
write_session_launcher() {
    _wsl_file="$1"
    _wsl_worktree="$2"
    _wsl_branch="$3"
    _wsl_agent_label="$4"
    _wsl_repo_name="$5"
    _wsl_agent_command="$6"
    if [ $# -gt 6 ]; then
        shift 6
    else
        set --
    fi
    if [ -z "$_wsl_file" ] || [ -z "$_wsl_worktree" ] || [ -z "$_wsl_branch" ]; then
        echo "Error: launcher file, worktree, and branch are required" >&2
        return 1
    fi

    # Reproduce what tmux would have started in this pane.
    _wsl_shell="$(tmux show-options -gv default-shell 2>/dev/null | sed -n '1p')"
    if [ -z "$_wsl_shell" ] || [ ! -x "$_wsl_shell" ]; then
        _wsl_shell="${SHELL:-/bin/sh}"
        [ -x "$_wsl_shell" ] || _wsl_shell=/bin/sh
    fi
    _wsl_default_command="$(tmux show-options -gqv default-command 2>/dev/null | sed -n '1p')"

    if [ -n "$_wsl_agent_label" ] && [ "$_wsl_agent_label" != none ]; then
        _wsl_label="agent $_wsl_agent_label"
    else
        _wsl_label="no agent"
    fi
    _wsl_q_worktree="$(tmux_shell_quote "$_wsl_worktree")"
    _wsl_q_branch="$(tmux_shell_quote "$_wsl_branch")"
    _wsl_q_head="$(tmux_shell_quote "Hydra head $_wsl_branch")"
    _wsl_q_label="$(tmux_shell_quote "$_wsl_label")"
    _wsl_q_repo="$(tmux_shell_quote "repo $_wsl_repo_name")"
    _wsl_q_details="$(tmux_shell_quote "Details: hydra provenance $_wsl_branch")"
    _wsl_q_shell="$(tmux_shell_quote "$_wsl_shell")"
    _wsl_banner="Hydra head $_wsl_branch | $_wsl_label | repo $_wsl_repo_name"

    _wsl_names="" _wsl_state_dir="" _wsl_instance=""
    {
        printf '#!/bin/sh\n'
        printf '# Hydra head launcher for %s. Identity and paths: hydra provenance %s\n' \
            "$_wsl_branch" "$_wsl_branch"
        for _wsl_pair in "$@"; do
            _wsl_name="${_wsl_pair%%=*}"
            printf '%s=%s\n' "$_wsl_name" "$(tmux_shell_quote "${_wsl_pair#*=}")"
            _wsl_names="$_wsl_names $_wsl_name"
            case "$_wsl_name" in
                HYDRA_STATE_DIR) _wsl_state_dir="${_wsl_pair#*=}" ;;
                HYDRA_INSTANCE_ID) _wsl_instance="${_wsl_pair#*=}" ;;
            esac
        done
        [ -z "$_wsl_names" ] || printf 'export%s\n' "$_wsl_names"
        cat <<EOF
cd $_wsl_q_worktree 2>/dev/null || printf 'Hydra: worktree %s is unavailable\\n' $_wsl_q_worktree >&2
case "\${LC_ALL:-\${LC_CTYPE:-\${LANG:-}}}" in
    *[Uu][Tt][Ff]-8*|*[Uu][Tt][Ff]8*) _hydra_sep=' · ' ;;
    *) _hydra_sep=' | ' ;;
esac
EOF
        # Keep the banner on one line at 80 columns; split it otherwise.
        if [ "${#_wsl_banner}" -le 78 ]; then
            cat <<EOF
printf '%s%s%s%s%s\\n' $_wsl_q_head "\$_hydra_sep" $_wsl_q_label "\$_hydra_sep" $_wsl_q_repo
EOF
        else
            cat <<EOF
printf '%s\\n' $_wsl_q_head
printf '%s%s%s\\n' $_wsl_q_label "\$_hydra_sep" $_wsl_q_repo
EOF
        fi
        cat <<EOF
printf '%s\\n' $_wsl_q_details
unset _hydra_sep
EOF
        if [ -n "$_wsl_agent_command" ]; then
            _wsl_q_exit="''"
            [ -z "$_wsl_state_dir" ] || [ -z "$_wsl_instance" ] || \
                _wsl_q_exit="$(tmux_shell_quote "$_wsl_state_dir/instances/$_wsl_instance/agent-exit")"
            cat <<EOF
# The agent owns the terminal: Ctrl-C reaches only the agent, Ctrl-Z is
# ignored, and this pane returns to a shell when the agent exits.
# The instance's agent-exit record ("<status> <epoch>") says that it left:
# starting clears an earlier one, and it is renamed into place when written.
_hydra_exit=$_wsl_q_exit
[ -z "\$_hydra_exit" ] || rm -f "\$_hydra_exit"
trap '' TSTP
trap : INT
set -m 2>/dev/null || :
$_wsl_agent_command
_hydra_status=\$?
trap - INT TSTP
if [ -n "\$_hydra_exit" ] && _hydra_tmp="\$(mktemp "\${_hydra_exit%/*}/.hydra-tmp.XXXXXX" 2>/dev/null)"; then
    { printf '%s %s\\n' "\$_hydra_status" "\$(date +%s)" > "\$_hydra_tmp" && mv -f "\$_hydra_tmp" "\$_hydra_exit"; } 2>/dev/null || rm -f "\$_hydra_tmp"
fi
printf 'Hydra: %s exited with status %s; this pane is now a shell for head %s.\\n' $_wsl_q_label "\$_hydra_status" $_wsl_q_branch
unset _hydra_status _hydra_exit _hydra_tmp
EOF
        fi
        if [ -n "$_wsl_default_command" ]; then
            printf 'exec %s -c %s\n' "$_wsl_q_shell" "$(tmux_shell_quote "$_wsl_default_command")"
        else
            printf 'exec %s -l\n' "$_wsl_q_shell"
        fi
    } > "$_wsl_file" || return 1
    chmod 700 "$_wsl_file" || return 1
    return 0
}

# Pane command that runs a launcher written by write_session_launcher.
# Usage: session_launcher_command <file>
session_launcher_command() {
    printf 'exec /bin/sh %s\n' "$(tmux_shell_quote "$1")"
}

# Create a head session whose first pane runs the generated launcher and
# whose session environment carries the documented HYDRA_* identity.
# Usage: create_head_session <session> <launcher_file> <agent_command> \
#            <project_id> <head_id> <instance_id> <branch> <worktree> <head_dir> <profile> <repo_root>
# Returns: 0 on success, 1 on failure (no session is left behind)
create_head_session() {
    _chsn_session="$1"
    _chsn_launcher="$2"
    _chsn_agent="$3"
    _chsn_project="$4"
    _chsn_head="$5"
    _chsn_instance="$6"
    _chsn_branch="$7"
    _chsn_worktree="$8"
    _chsn_head_dir="$9"
    _chsn_profile="${10}"
    _chsn_repo_root="${11}"
    set -- "HYDRA_PROJECT_ID=$_chsn_project" \
        "HYDRA_HEAD_ID=$_chsn_head" \
        "HYDRA_INSTANCE_ID=$_chsn_instance" \
        "HYDRA_BRANCH=$_chsn_branch" \
        "HYDRA_WORKTREE=$_chsn_worktree" \
        "HYDRA_STATE_DIR=$_chsn_head_dir" \
        "HYDRA_TASK_FILE=$_chsn_head_dir/task"
    if ! write_session_launcher "$_chsn_launcher" "$_chsn_worktree" "$_chsn_branch" "$_chsn_profile" \
        "$(basename "$_chsn_repo_root")" "$_chsn_agent" "$@"; then
        echo "Error: Failed to write head launcher $_chsn_launcher" >&2
        return 1
    fi
    create_session "$_chsn_session" "$_chsn_worktree" "$(session_launcher_command "$_chsn_launcher")" "$@" || return 1
    # Lists of sessions show an option, not the environment.
    tmux set-option -t "$(tmux_exact_target "$_chsn_session")" @hydra_head "$_chsn_head" >/dev/null 2>&1 || :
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

# Kill a tmux session
# Usage: kill_session <session_name>
# Returns: 0 on success, 1 on failure
kill_session() {
    session="$1"
    
    _tmux_require_session "$session" || return 1
    
    tmux kill-session -t "$(tmux_exact_target "$session")" || return 1
    tmux_clear_snapshot
    return 0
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

# Get current tmux session name
# Usage: get_current_session
# Returns: Session name on stdout, empty if not in tmux
get_current_session() {
    if [ -z "${TMUX:-}" ]; then
        return 1
    fi
    
    tmux display-message -p '#{session_name}' 2>/dev/null || true
}

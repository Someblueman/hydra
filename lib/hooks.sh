#!/bin/sh
# Hooks and custom session configuration for Hydra
# POSIX-compliant shell script

# =============================================================================
# Environment Setup Automation
# =============================================================================
# Runs setup commands from .hydra/config.yml BEFORE session creation.
# This enables automatic dependency installation (npm install, etc.)
#
# Config format:
# setup:
#   - npm install
#   - cp .env.example .env
#   - docker-compose up -d db
#
# Environment:
#   HYDRA_SKIP_SETUP=1      Skip all setup commands
#   HYDRA_SETUP_CONTINUE=1  Continue spawn even if setup fails

# True for a file in the user's own HYDRA_HOME, or in a repository whose exact
# .hydra content was trusted on this host.
# Usage: _hooks_trusted <entry of the config directory>
_hooks_trusted() {
    case "$1" in "$HYDRA_HOME"/*) return 0 ;; esac
    project_is_trusted "$(dirname "$(dirname "$1")")"
}

# Parse setup commands from YAML config file
# Usage: parse_setup_commands <config_path>
# Returns: One command per line on stdout
parse_setup_commands() {
    _cfg="$1"
    [ -f "$_cfg" ] || return 0

    awk '
      BEGIN { in_setup=0 }
      /^setup:/ { in_setup=1; next }
      /^[a-zA-Z_]+:/ && !/^  / { in_setup=0 }
      in_setup && /^[[:space:]]*-[[:space:]]/ {
        cmd=$0
        sub(/^[[:space:]]*-[[:space:]]*/, "", cmd)
        # Trim trailing whitespace
        sub(/[[:space:]]*$/, "", cmd)
        if (cmd != "") print cmd
      }
    ' "$_cfg"
}

# Run environment setup commands from YAML config (blocking)
# Usage: run_setup_commands <worktree_path> <repo_root>
# Returns: 0 on success, 1 on failure
# Note: Runs BEFORE session creation in worktree directory
run_setup_commands() {
    _wt="$1"
    _repo="$2"

    _cfgpath="$(locate_yaml_config "$_wt" "$_repo" || true)"
    if [ -z "$_cfgpath" ]; then
        return 0
    fi

    # Repository-controlled commands are inert until the exact config content
    # has been trusted on this host. User-owned HYDRA_HOME config remains active.
    if ! _hooks_trusted "$_cfgpath"; then
        echo "Error: repository setup config is not trusted or changed" >&2
        echo "Next: review .hydra/config.yml and run 'hydra init --trust'" >&2
        return 1
    fi

    # Skipping setup suppresses commands, not the repository trust boundary.
    if [ -n "${HYDRA_SKIP_SETUP:-}" ]; then
        return 0
    fi

    # Parse setup commands to temp file (avoids subshell issues with while loop)
    _tmpfile="$(mktemp)"
    parse_setup_commands "$_cfgpath" > "$_tmpfile"

    if [ ! -s "$_tmpfile" ]; then
        rm -f "$_tmpfile"
        return 0
    fi

    _total="$(wc -l < "$_tmpfile" | tr -d ' ')"
    _current=0

    echo "[setup] Running $_total setup command(s)..." >&2

    # Execute each command in worktree directory
    # Use file redirection instead of pipe to avoid subshell
    # shellcheck disable=SC2094
    while IFS= read -r _cmd; do
        [ -z "$_cmd" ] && continue
        _current=$((_current + 1))

        echo "[setup] ($_current/$_total) $_cmd" >&2

        # The loop reads the command list on stdin, so a command must not.
        # Stream output while a sidecar scalar preserves the command exit code.
        _statusfile="$(mktemp)"
        (if cd "$_wt" && sh -c "$_cmd"; then _setup_rc=0; else _setup_rc=$?; fi; \
            printf '%s\n' "$_setup_rc" > "$_statusfile") 2>&1 < /dev/null | \
            sed 's/^/[setup]   /' >&2
        _exit_code="$(sed -n '1p' "$_statusfile" 2>/dev/null || echo 1)"
        rm -f "$_statusfile"

        if [ "$_exit_code" -ne 0 ]; then
            echo "[setup] Command failed (exit code $_exit_code): $_cmd" >&2

            if [ -z "${HYDRA_SETUP_CONTINUE:-}" ]; then
                echo "[setup] Aborting (set HYDRA_SETUP_CONTINUE=1 to continue on failure)" >&2
                rm -f "$_tmpfile"
                return 1
            fi
            echo "[setup] Continuing despite failure (HYDRA_SETUP_CONTINUE set)" >&2
        fi
    done < "$_tmpfile"

    rm -f "$_tmpfile"

    echo "[setup] Complete ($_total command(s) executed)" >&2
    return 0
}

# =============================================================================
# Configuration Directory Discovery
# =============================================================================

# Locate the highest-precedence config directory for a worktree
# Precedence: worktree/.hydra -> repo_root/.hydra -> HYDRA_HOME
# Usage: locate_config_dir <worktree_path> <repo_root>
# Echoes the directory path or empty if none
locate_config_dir() {
    wt="$1"
    repo="$2"

    if [ -n "$wt" ] && [ -d "$wt/.hydra" ]; then
        echo "$wt/.hydra"
        return 0
    fi
    if [ -n "$repo" ] && [ -d "$repo/.hydra" ]; then
        echo "$repo/.hydra"
        return 0
    fi
    if [ -n "${HYDRA_HOME:-}" ] && [ -d "$HYDRA_HOME" ]; then
        echo "$HYDRA_HOME"
        return 0
    fi
    return 1
}

# Run a hook script if present: hooks/<name>
# Usage: run_hook <name> <worktree_path> <repo_root> <session> <branch>
# Hook runs in non-interactive shell, with env HYDRA_SESSION, HYDRA_WORKTREE, HYDRA_BRANCH
run_hook() {
    name="$1"
    wt="$2"
    repo="$3"
    hook_session="$4"
    branch="$5"

    confdir="$(locate_config_dir "$wt" "$repo" 2>/dev/null || true)"
    if [ -z "$confdir" ]; then
        return 0
    fi
    hook="$confdir/hooks/$name"
    if [ -f "$hook" ]; then
        if ! _hooks_trusted "$confdir/hooks"; then
            echo "Warning: skipped untrusted repository hook '$name'" >&2
            return 0
        fi
        HYDRA_SESSION="$hook_session" HYDRA_WORKTREE="$wt" HYDRA_BRANCH="$branch" \
            HYDRA_PROJECT_ID="${LIFECYCLE_PROJECT_ID:-${project_id:-}}" \
            HYDRA_HEAD_ID="${LIFECYCLE_HEAD_ID:-${head_id:-}}" \
            HYDRA_INSTANCE_ID="${LIFECYCLE_INSTANCE_ID:-${instance_id:-}}" sh "$hook" || true
    fi
}

# Apply custom layout if hooks/layout exists; otherwise fall back to built-in layout
# Usage: apply_custom_layout_or_default <layout> <session> <worktree_path> <repo_root>
apply_custom_layout_or_default() {
    layout="$1"
    target_session="$2"
    wt="$3"
    repo="$4"

    confdir="$(locate_config_dir "$wt" "$repo" 2>/dev/null || true)"
    if [ -n "$confdir" ] && [ -f "$confdir/hooks/layout" ]; then
        if _hooks_trusted "$confdir/hooks"; then
            HYDRA_SESSION="$target_session" HYDRA_WORKTREE="$wt" sh "$confdir/hooks/layout" || true
            return 0
        fi
        echo "Warning: skipped untrusted repository layout hook" >&2
    fi
    # Fallback to built-in layouts: split panes anchored to worktree path.
    # For "default", create_session has already made the one pane.
    case "$layout" in
        dev|full) tmux_apply_panes "$layout" "$(tmux_exact_target "$target_session:0.")" "$wt" ;;
    esac
}

# Resolve the startup command file that spawn may type into the main pane.
# Usage: resolve_startup_file <worktree_path> <repo_root>
# Sets STARTUP_FILE on success. Returns 1 (silently) when there is no file,
# or (with a warning) when the repository file is not trusted.
resolve_startup_file() {
    STARTUP_FILE=""
    _rsf_confdir="$(locate_config_dir "$1" "$2" 2>/dev/null || true)"
    [ -n "$_rsf_confdir" ] || return 1
    _rsf_file="$_rsf_confdir/startup"
    [ -f "$_rsf_file" ] || return 1
    if ! _hooks_trusted "$_rsf_file"; then
        echo "Warning: skipped untrusted repository startup commands" >&2
        return 1
    fi
    STARTUP_FILE="$_rsf_file"
}

# Report whether spawn will type startup commands into the main pane.
# Usage: has_startup_commands <worktree_path> <repo_root>
has_startup_commands() {
    resolve_startup_file "$1" "$2" 2>/dev/null || return 1
    grep -q '^[[:space:]]*[^#[:space:]]' "$STARTUP_FILE" 2>/dev/null
}

# Send startup commands from config file to the session
# File name: startup (one command per line; lines starting with # or blank are ignored)
# Usage: run_startup_commands <session> <worktree_path> <repo_root>
run_startup_commands() {
    target_session="$1"
    wt="$2"
    repo="$3"
    resolve_startup_file "$wt" "$repo" || return 0
    start_file="$STARTUP_FILE"
    # Read and send each non-empty, non-comment line
    while IFS= read -r line || [ -n "$line" ]; do
        # Trim leading/trailing whitespace
        trimmed="$(printf '%s' "$line" | sed 's/^[[:space:]]*//;s/[[:space:]]*$//')"
        # Skip blank and comment lines
        [ -z "$trimmed" ] && continue
        case "$trimmed" in
            \#*) continue ;;
        esac
        send_keys_to_session "$target_session" "$trimmed"
    done < "$start_file"
}

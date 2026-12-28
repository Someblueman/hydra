#!/bin/sh
# Instance-scoped lifecycle state and durable evidence checks.

lifecycle_load_head() {
    _llh_branch="$1"
    LIFECYCLE_PROJECT_ID=
    hydra_load_project_id 2>/dev/null || return 1
    LIFECYCLE_PROJECT_ID="$HYDRA_LOADED_PROJECT_ID"
    if ! state_v2_lookup_head "$LIFECYCLE_PROJECT_ID" "$_llh_branch"; then
        LIFECYCLE_HEAD_ID=
        echo "Error: no Hydra head for branch '$_llh_branch'" >&2
        return 1
    fi
    LIFECYCLE_HEAD_ID="$STATE_V2_HEAD_ID"
    LIFECYCLE_HEAD_DIR=
    hydra_valid_id "$LIFECYCLE_HEAD_ID" || return 1
    LIFECYCLE_HEAD_DIR="$STATE_V2_HEAD_DIR"
    state_v2_read_scalar "$LIFECYCLE_HEAD_DIR/current-instance"
    LIFECYCLE_INSTANCE_ID="$STATE_V2_SCALAR"
    hydra_valid_id "$LIFECYCLE_INSTANCE_ID" || {
        echo "Error: head '$_llh_branch' has no valid current instance" >&2
        return 1
    }
    LIFECYCLE_INSTANCE_DIR="$LIFECYCLE_HEAD_DIR/instances/$LIFECYCLE_INSTANCE_ID"
    [ -d "$LIFECYCLE_INSTANCE_DIR" ] || return 1
    LIFECYCLE_BRANCH="$_llh_branch"
    export LIFECYCLE_PROJECT_ID LIFECYCLE_HEAD_ID LIFECYCLE_HEAD_DIR
    export LIFECYCLE_INSTANCE_ID LIFECYCLE_INSTANCE_DIR LIFECYCLE_BRANCH
}

lifecycle_read() {
    state_v2_read_scalar "$LIFECYCLE_INSTANCE_DIR/$1"
    _lr_value="$STATE_V2_SCALAR"
    [ -z "$_lr_value" ] || printf '%s\n' "$_lr_value"
}

# Sets LIFECYCLE_TERMINAL_MODE to the loaded head's terminal mode. A record
# without one (written before optional terminals) is interactive.
_lifecycle_load_terminal_mode() {
    LIFECYCLE_TERMINAL_MODE=interactive
    if [ -s "$LIFECYCLE_HEAD_DIR/terminal-mode" ] && [ -r "$LIFECYCLE_HEAD_DIR/terminal-mode" ]; then
        state_v2_read_scalar "$LIFECYCLE_HEAD_DIR/terminal-mode"
        LIFECYCLE_TERMINAL_MODE="$STATE_V2_SCALAR"
    fi
}

_lifecycle_load_head_locked() {
    _llhl_branch="$1"
    _llhl_operation="$2"
    hydra_load_project_id 2>/dev/null || return 1
    _llhl_project="$HYDRA_LOADED_PROJECT_ID"
    # Resolve the head before waiting so the shared project lock is held only
    # to recheck it; a head that does not resolve yet is loaded under the lock.
    _llhl_preloaded=0
    if lifecycle_load_head "$_llhl_branch" 2>/dev/null; then _llhl_preloaded=1; fi
    LIFECYCLE_STATE_LOCK="state_${_llhl_project}"
    LIFECYCLE_STATE_LOCK_OWNED=0
    LIFECYCLE_STATE_LOCK_BUSY=0
    if [ "${HYDRA_HELD_STATE_LOCK:-}" != "$LIFECYCLE_STATE_LOCK" ]; then
        # shellcheck disable=SC2034 # read by callers that report a busy store
        acquire_lock "$LIFECYCLE_STATE_LOCK" "$_llhl_operation" || { LIFECYCLE_STATE_LOCK_BUSY=1; return 1; }
        LIFECYCLE_STATE_LOCK_OWNED=1
    fi
    if [ "$_llhl_preloaded" -eq 1 ] && _lifecycle_recheck_head "$_llhl_branch"; then
        return 0
    fi
    if ! lifecycle_load_head "$_llhl_branch"; then
        [ "$LIFECYCLE_STATE_LOCK_OWNED" -eq 0 ] || release_lock "$LIFECYCLE_STATE_LOCK"
        return 1
    fi
}

# Under the state lock: the preloaded head still carries the branch, and its
# current instance (which may have changed while waiting) is reloaded.
_lifecycle_recheck_head() {
    state_v2_read_scalar "$LIFECYCLE_HEAD_DIR/branch"
    _lrh_branch="$STATE_V2_SCALAR"
    [ "$_lrh_branch" = "$1" ] || return 1
    state_v2_read_scalar "$LIFECYCLE_HEAD_DIR/current-instance"
    _lrh_instance="$STATE_V2_SCALAR"
    hydra_valid_id "$_lrh_instance" && [ -d "$LIFECYCLE_HEAD_DIR/instances/$_lrh_instance" ] || return 1
    LIFECYCLE_INSTANCE_ID="$_lrh_instance"
    LIFECYCLE_INSTANCE_DIR="$LIFECYCLE_HEAD_DIR/instances/$_lrh_instance"
    export LIFECYCLE_INSTANCE_ID LIFECYCLE_INSTANCE_DIR
}

_lifecycle_release_head_lock() {
    [ "$LIFECYCLE_STATE_LOCK_OWNED" -eq 0 ] || release_lock "$LIFECYCLE_STATE_LOCK"
}

# Usage: lifecycle_write_head_scalar <branch> <name> <value>
lifecycle_write_head_scalar() {
    case "$2" in ''|*[!a-z0-9-]*) return 1 ;; esac
    _lifecycle_load_head_locked "$1" "update lifecycle head" || return 1
    _lws_status=0
    state_v2_write_scalar "$LIFECYCLE_HEAD_DIR/$2" "$3" || _lws_status=1
    _lifecycle_release_head_lock
    return "$_lws_status"
}

# Session summaries live with the statistics feed; the CLI loads them on use.
_lifecycle_sessions_loaded() {
    command -v session_maintain_head >/dev/null 2>&1 && return 0
    command -v _load_lib >/dev/null 2>&1 || return 1
    _load_lib workflow_sessions
    command -v session_maintain_head >/dev/null 2>&1
}

# Summarises the head's finished sessions and trims the activity they cover
# (see session_maintain_head). A session whose observer coverage may still
# grow is summarised by a later pass. Never fails the step that ended it.
# Usage: lifecycle_summarise_sessions <project-id> <head-id>
lifecycle_summarise_sessions() {
    _lifecycle_sessions_loaded || return 0
    session_maintain_head "$1" "$2" >/dev/null 2>&1 || true
}

# Records what Hydra or an adapter saw of a head's current instance, and the
# event of it. With an expected instance it is refused for any other.
# Usage: lifecycle_set_observed <branch> <status> [source] [confidence] [exit-code] [expected-instance]
lifecycle_set_observed() {
    _lso_held=
    [ -z "${HYDRA_HELD_STATE_LOCK:-}" ] || _lso_held=held
    _event_native head-report observed "$1" "$2" "${3:-hydra}" "${4:-exact}" "${5:-}" "${6:-}" ${_lso_held:+"$_lso_held"}
}

# Sets LIFECYCLE_LIVENESS (live, stopped or unavailable) for the head that
# lifecycle_load_head loaded. Prints nothing.
_lifecycle_load_liveness() {
    state_v2_read_scalar "$LIFECYCLE_INSTANCE_DIR/session"
    _ll_session="$STATE_V2_SCALAR"
    _lifecycle_load_terminal_mode
    if [ "$LIFECYCLE_TERMINAL_MODE" = headless ] || [ "$_ll_session" = - ]; then
        # A terminal-free worker is observed through its owner evidence, never
        # through tmux. A workspace-only head has no owner and is unavailable,
        # not live; missing tmux is therefore not a dead worker.
        state_v2_read_scalar "$LIFECYCLE_INSTANCE_DIR/observed-status"
        _ll_observed="$STATE_V2_SCALAR"
        state_v2_read_scalar "$LIFECYCLE_INSTANCE_DIR/pid"
        _ll_pid="$STATE_V2_SCALAR"
        case "$_ll_observed" in
            starting|running)
                if process_alive "$_ll_pid"; then LIFECYCLE_LIVENESS=live; else LIFECYCLE_LIVENESS=unavailable; fi
                ;;
            idle|unavailable) LIFECYCLE_LIVENESS=unavailable ;;
            *) LIFECYCLE_LIVENESS=stopped ;;
        esac
        return 0
    fi
    LIFECYCLE_LIVENESS=stopped
    if tmux_session_exists "$_ll_session"; then
        LIFECYCLE_LIVENESS=live
    fi
}

lifecycle_liveness() {
    lifecycle_load_head "$1" || return 1
    _lifecycle_load_liveness
    printf '%s\n' "$LIFECYCLE_LIVENESS"
}

# Sets what the loaded head's agent waits for: LIFECYCLE_WAITING_KIND
# (permission, question, turn, or empty), _SINCE, _KEY and _DETAIL.
# The oldest question comes before a finished turn. Nothing waits in a
# terminal that is gone or whose agent has exited, and a finished turn is not a
# wait once the agent declared an outcome. lib/agent_hooks.sh writes the record.
# Usage: lifecycle_load_waiting <liveness>
# shellcheck disable=SC2034 # read by hydra reply
lifecycle_load_waiting() {
    LIFECYCLE_WAITING_KIND="" LIFECYCLE_WAITING_SINCE="" LIFECYCLE_WAITING_KEY="" LIFECYCLE_WAITING_DETAIL=""
    [ "$1" = live ] && [ -s "$LIFECYCLE_INSTANCE_DIR/waiting" ] && [ ! -f "$LIFECYCLE_INSTANCE_DIR/agent-exit" ] || return 0
    _llw_tab="$(printf '\t')"
    while IFS="$_llw_tab" read -r _llw_since _llw_kind _llw_key _llw_detail; do
        case "$_llw_since" in ''|0*|*[!0-9]*) continue ;; esac
        [ "${#_llw_since}" -le 10 ] || continue
        case "$_llw_kind" in
            permission|question) ;;
            turn) [ -z "$LIFECYCLE_WAITING_KIND" ] && [ ! -s "$LIFECYCLE_INSTANCE_DIR/declared-outcome" ] || continue ;;
            *) continue ;;
        esac
        [ "$_llw_detail" != - ] || _llw_detail=""
        LIFECYCLE_WAITING_KIND="$_llw_kind" LIFECYCLE_WAITING_SINCE="$_llw_since" LIFECYCLE_WAITING_KEY="$_llw_key" LIFECYCLE_WAITING_DETAIL="$_llw_detail"
        [ "$_llw_kind" = turn ] || break
    done < "$LIFECYCLE_INSTANCE_DIR/waiting"
    [ -n "$LIFECYCLE_WAITING_KIND" ] || return 0
    lifecycle_waiting_reply "$LIFECYCLE_WAITING_KIND" "$LIFECYCLE_WAITING_SINCE" "$LIFECYCLE_WAITING_KEY"
}

# Sets LIFECYCLE_WAITING_REPLY, how `hydra reply` can answer a wait of the
# loaded head: `decision` or `answers` while the hook that announced it stays for
# an answer (lib/agent_reply.sh), `prompt` for a turn Claude Code's hooks ended,
# else `terminal`. src/tui/store_rows.c decides it the same way.
# Usage: lifecycle_waiting_reply <kind> <since> <key>
# shellcheck disable=SC2034 # read by hydra reply
lifecycle_waiting_reply() {
    LIFECYCLE_WAITING_REPLY=terminal
    if [ "$1" = turn ]; then
        [ "$3" != turn ] || LIFECYCLE_WAITING_REPLY=prompt
        return 0
    fi
    state_v2_read_scalar "$LIFECYCLE_INSTANCE_DIR/requests/$2-${3##*/}/listener" 2>/dev/null
    case "$STATE_V2_SCALAR" in ''|0*|*[!0-9]*) return 0 ;; esac
    kill -0 "$STATE_V2_SCALAR" 2>/dev/null || return 0
    if [ "$1" = question ]; then LIFECYCLE_WAITING_REPLY=answers; else LIFECYCLE_WAITING_REPLY=decision; fi
}

# True when the head that lifecycle_load_head loaded meets its completion policy.
_lifecycle_completion_loaded() {
    state_v2_read_scalar "$LIFECYCLE_HEAD_DIR/completion-policy"
    _lcs_policy="$STATE_V2_SCALAR"
    state_v2_read_scalar "$LIFECYCLE_INSTANCE_DIR/declared-outcome"
    _lcs_outcome="$STATE_V2_SCALAR"
    state_v2_read_scalar "$LIFECYCLE_INSTANCE_DIR/observed-status"
    _lcs_observed="$STATE_V2_SCALAR"
    state_v2_read_scalar "$LIFECYCLE_INSTANCE_DIR/observed-exit-code"
    _lcs_exit="$STATE_V2_SCALAR"
    case "${_lcs_policy:-declared-done}" in
        declared|declared-done) [ "$_lcs_outcome" = "done" ] ;;
        observed-exit-zero) [ "$_lcs_observed" = exited ] && [ "$_lcs_exit" = 0 ] ;;
        either) [ "$_lcs_outcome" = "done" ] || { [ "$_lcs_observed" = exited ] && [ "$_lcs_exit" = 0 ]; } ;;
        *) return 1 ;;
    esac
}

lifecycle_condition_met() {
    _lcm_branch="$1"
    _lcm_condition="${2:-complete}"
    lifecycle_load_head "$_lcm_branch" || return 1
    case "$_lcm_condition" in
        complete) _lifecycle_completion_loaded ;;
        outcome=terminal)
            case "$(lifecycle_read declared-outcome)" in done|failed|blocked|abandoned|canceled) return 0 ;; *) return 1 ;; esac
            ;;
        outcome=*) [ "$(lifecycle_read declared-outcome)" = "${_lcm_condition#outcome=}" ] ;;
        observed=*) [ "$(lifecycle_read observed-status)" = "${_lcm_condition#observed=}" ] ;;
        liveness=*) [ "$(lifecycle_liveness "$_lcm_branch")" = "${_lcm_condition#liveness=}" ] ;;
        *) echo "Error: unsupported lifecycle condition '$_lcm_condition'" >&2; return 2 ;;
    esac
}

# Gives back the place in the host's limit that an instance holds. Only for an
# instance whose agent is known to have ended.
# Usage: lifecycle_release_admission <instance-dir>
lifecycle_release_admission() {
    [ -f "$1/admission-id" ] || return 0
    state_v2_read_scalar "$1/admission-id"
    "$HYDRA_BIN_PATH" admission release "$STATE_V2_SCALAR" --confirmed >/dev/null
}

# Arguments of the commands that show one head: <head> [--json].
# Sets HEAD_ARG_BRANCH and HEAD_ARG_JSON, and loads the head.
# Usage: lifecycle_head_args <command> "$@"
lifecycle_head_args() {
    _lha_command="$1" HEAD_ARG_BRANCH="${2:-}" HEAD_ARG_JSON=0
    if [ -z "$HEAD_ARG_BRANCH" ] || [ "$HEAD_ARG_BRANCH" = --json ]; then
        cli_error "$_lha_command" invalid_input "head is required" "run hydra $_lha_command <head> --json"
        return 1
    fi
    if [ $# -eq 3 ] && [ "$3" = --json ]; then
        # shellcheck disable=SC2034 # read by the callers
        HEAD_ARG_JSON=1
    elif [ $# -gt 2 ]; then
        cli_error "$_lha_command" invalid_input "unexpected arguments" "run hydra $_lha_command <head> --json"
        return 1
    fi
    lifecycle_load_head "$HEAD_ARG_BRANCH" || { cli_error "$_lha_command" not_found "Head '$HEAD_ARG_BRANCH' is unavailable" "inspect with hydra list"; return 1; }
}

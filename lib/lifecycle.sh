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

lifecycle_write_head_scalar() {
    _lwhs_branch="$1"
    _lwhs_name="$2"
    _lwhs_value="$3"
    case "$_lwhs_name" in ''|*[!a-z0-9-]*) return 1 ;; esac
    _lifecycle_load_head_locked "$_lwhs_branch" "update lifecycle head" || return 1
    if ! state_v2_write_scalar "$LIFECYCLE_HEAD_DIR/$_lwhs_name" "$_lwhs_value"; then
        _lifecycle_release_head_lock
        return 1
    fi
    _lifecycle_release_head_lock
}

lifecycle_write_instance_scalar() {
    _lwis_branch="$1"
    _lwis_name="$2"
    _lwis_value="$3"
    case "$_lwis_name" in ''|*[!a-z0-9-]*) return 1 ;; esac
    _lifecycle_load_head_locked "$_lwis_branch" "update lifecycle instance" || return 1
    if ! state_v2_write_scalar "$LIFECYCLE_INSTANCE_DIR/$_lwis_name" "$_lwis_value"; then
        _lifecycle_release_head_lock
        return 1
    fi
    _lifecycle_release_head_lock
}

lifecycle_set_outcome() {
    _lso_branch="$1"
    _lso_outcome="$2"
    _lso_actor_kind="${3:-human}"
    _lso_actor_id="${4:-local}"
    _lso_summary="${5:-}"
    case "$_lso_outcome" in done|failed|blocked|abandoned|canceled) ;; *) return 1 ;; esac
    case "$_lso_actor_kind" in human|agent|adapter|hydra) ;; *) return 1 ;; esac
    # Parallel heads commonly finish together. Allow a bounded two-second
    # contention window for the shared project state; explicit retry policy wins.
    HYDRA_LOCK_RETRIES="${HYDRA_LOCK_RETRIES:-40}" \
        _lifecycle_load_head_locked "$_lso_branch" "declare lifecycle outcome" || return 1
    _lso_now="$(date +%s)"
    if ! state_v2_write_scalar "$LIFECYCLE_INSTANCE_DIR/declared-outcome" "$_lso_outcome" || \
       ! state_v2_write_scalar "$LIFECYCLE_INSTANCE_DIR/outcome-actor-kind" "$_lso_actor_kind" || \
       ! state_v2_write_scalar "$LIFECYCLE_INSTANCE_DIR/outcome-actor-id" "$_lso_actor_id" || \
       ! state_v2_write_scalar "$LIFECYCLE_INSTANCE_DIR/outcome-at" "$_lso_now" || \
       ! state_v2_write_text "$LIFECYCLE_INSTANCE_DIR/outcome-summary" "$_lso_summary"; then
        _lifecycle_release_head_lock
        return 1
    fi
    _lifecycle_release_head_lock
    event_emit "$LIFECYCLE_PROJECT_ID" "$LIFECYCLE_HEAD_ID" "$LIFECYCLE_INSTANCE_ID" \
        lifecycle.declared "$_lso_actor_kind" "$_lso_actor_id" \
        "{\"outcome\":\"$(json_escape "$_lso_outcome")\"}" >/dev/null || return 1
    # An outcome declared after the session was summarised updates the summary.
    if [ -f "$(state_v2_project_dir "$LIFECYCLE_PROJECT_ID")/sessions/$LIFECYCLE_INSTANCE_ID" ] &&
        _lifecycle_sessions_loaded; then
        session_summary_set_outcome "$LIFECYCLE_PROJECT_ID" "$LIFECYCLE_HEAD_ID" "$LIFECYCLE_INSTANCE_ID" \
            "$_lso_outcome" || echo "Warning: the session summary still names the earlier outcome" >&2
    fi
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

# Atomically replaces scalar files in one directory with one mktemp and one
# rename each, keeping the shared lock short. mktemp creates private (0600)
# files; callers pass only validated single-line tokens (source is checked
# here because adapters name it).
_lifecycle_write_tokens() {
    _lwt_dir="$1"
    shift
    while [ $# -ge 2 ]; do
        case "$2" in *[!a-zA-Z0-9._-]*) return 1 ;; esac
        _lwt_tmp="$(mktemp "$_lwt_dir/.hydra-tmp.XXXXXX")" || return 1
        if ! printf '%s\n' "$2" > "$_lwt_tmp" || ! mv "$_lwt_tmp" "$_lwt_dir/$1"; then
            rm -f "$_lwt_tmp"
            return 1
        fi
        shift 2
    done
}

lifecycle_set_observed() {
    _lso_branch="$1"
    _lso_status="$2"
    _lso_source="${3:-hydra}"
    _lso_confidence="${4:-exact}"
    _lso_exit_code="${5:-}"
    _lso_expected_instance="${6:-}"
    case "$_lso_status" in starting|running|idle|exited|failed|unavailable) ;; *) return 1 ;; esac
    case "$_lso_confidence" in exact|reported|inferred|unavailable) ;; *) return 1 ;; esac
    case "$_lso_exit_code" in ''|*[!0-9]*) [ -z "$_lso_exit_code" ] || return 1 ;; esac
    _lso_now="$(date +%s)"
    # Concurrent heads report status together (every supervised run finishes
    # with one), so allow the same bounded two-second window as outcomes for
    # the shared project state; explicit retry policy wins.
    HYDRA_LOCK_RETRIES="${HYDRA_LOCK_RETRIES:-40}" \
        _lifecycle_load_head_locked "$_lso_branch" "record observed lifecycle" || return 1
    if [ -n "$_lso_expected_instance" ] && [ "$_lso_expected_instance" != "$LIFECYCLE_INSTANCE_ID" ]; then
        _lifecycle_release_head_lock
        return 1
    fi
    if ! _lifecycle_write_tokens "$LIFECYCLE_INSTANCE_DIR" observed-status "$_lso_status" \
        observed-source "$_lso_source" observed-confidence "$_lso_confidence" \
        observed-at "$_lso_now" observed-exit-code "$_lso_exit_code"; then
        _lifecycle_release_head_lock
        return 1
    fi
    _lifecycle_release_head_lock
    _lso_exit_json=null
    [ -z "$_lso_exit_code" ] || _lso_exit_json="$_lso_exit_code"
    event_emit "$LIFECYCLE_PROJECT_ID" "$LIFECYCLE_HEAD_ID" "$LIFECYCLE_INSTANCE_ID" \
        lifecycle.observed adapter "$_lso_source" \
        "{\"status\":\"$(json_escape "$_lso_status")\",\"confidence\":\"$(json_escape "$_lso_confidence")\",\"exit_code\":$_lso_exit_json}" >/dev/null
}

# True when tmux has a session of exactly this name.
# Usage: _lifecycle_session_live <session> [snapshot]
# With "snapshot", a batched tmux snapshot that an observing command loaded
# (tmux_load_snapshot) answers: the name has to be one whole line of it.
# Otherwise tmux is asked, with "=name:", its exact session match. Neither
# form accepts a session that the name is only a prefix of. (Inline: fleet-local
# loads this file without lib/tmux.sh and its tmux_exact_target.)
_lifecycle_session_live() {
    if [ "${2:-}" = snapshot ] && [ -n "${_TMUX_SNAPSHOT_LOADED:-}" ]; then
        case "
${_TMUX_SNAPSHOT_SESSIONS:-}
" in
            *"
$1
"*) return 0 ;;
        esac
        return 1
    fi
    tmux has-session -t "=$1:" 2>/dev/null
}

# Sets LIFECYCLE_LIVENESS (live, stopped or unavailable) for the head that
# lifecycle_load_head loaded. Prints nothing.
# Usage: _lifecycle_load_liveness [snapshot]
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
                case "$_ll_pid" in ''|*[!0-9]*) LIFECYCLE_LIVENESS=unavailable ;; *)
                    if kill -0 "$_ll_pid" 2>/dev/null; then LIFECYCLE_LIVENESS=live; else LIFECYCLE_LIVENESS=unavailable; fi
                ;; esac
                ;;
            idle|unavailable) LIFECYCLE_LIVENESS=unavailable ;;
            *) LIFECYCLE_LIVENESS=stopped ;;
        esac
        return 0
    fi
    if [ -n "$_ll_session" ] && _lifecycle_session_live "$_ll_session" "${1:-}"; then
        LIFECYCLE_LIVENESS=live
    else
        LIFECYCLE_LIVENESS=stopped
    fi
}

lifecycle_liveness() {
    lifecycle_load_head "$1" || return 1
    _lifecycle_load_liveness
    printf '%s\n' "$LIFECYCLE_LIVENESS"
}

# Sets what the loaded head's agent waits for: LIFECYCLE_WAITING_KIND
# (permission, question, turn, or empty), _SINCE, _DETAIL and _JSON (an object
# or null). The oldest question comes before a finished turn. Nothing waits in a
# terminal that is gone or whose agent has exited, and a finished turn is not a
# wait once the agent declared an outcome. lib/agent_hooks.sh writes the record.
# Usage: lifecycle_load_waiting <liveness>
lifecycle_load_waiting() {
    LIFECYCLE_WAITING_KIND="" LIFECYCLE_WAITING_SINCE="" LIFECYCLE_WAITING_DETAIL="" LIFECYCLE_WAITING_JSON=null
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
        LIFECYCLE_WAITING_KIND="$_llw_kind" LIFECYCLE_WAITING_SINCE="$_llw_since" LIFECYCLE_WAITING_DETAIL="$_llw_detail"
        [ "$_llw_kind" = turn ] || break
    done < "$LIFECYCLE_INSTANCE_DIR/waiting"
    [ -n "$LIFECYCLE_WAITING_KIND" ] || return 0
    LIFECYCLE_WAITING_JSON="{\"kind\":\"$LIFECYCLE_WAITING_KIND\",\"since\":$LIFECYCLE_WAITING_SINCE,\"detail\":$(json_string_or_null "$LIFECYCLE_WAITING_DETAIL")}"
}

# One row's lifecycle for list and status: the head is loaded once, and an
# interactive head's liveness comes from the command's tmux snapshot when it
# loaded one (a live probe otherwise).
lifecycle_snapshot() {
    _ls_branch="$1"
    LIFECYCLE_SNAPSHOT_INSTANCE=""
    LIFECYCLE_SNAPSHOT_OUTCOME=""
    LIFECYCLE_SNAPSHOT_OBSERVED="unavailable"
    LIFECYCLE_SNAPSHOT_CONFIDENCE="unavailable"
    LIFECYCLE_SNAPSHOT_LIVENESS="unavailable"
    LIFECYCLE_SNAPSHOT_POLICY=""
    LIFECYCLE_SNAPSHOT_TERMINAL_MODE="interactive"
    LIFECYCLE_SNAPSHOT_COMPLETE=false
    # shellcheck disable=SC2034 # read by list and status
    LIFECYCLE_WAITING_KIND="" LIFECYCLE_WAITING_JSON=null
    if ! lifecycle_load_head "$_ls_branch" 2>/dev/null; then
        return 0
    fi
    LIFECYCLE_SNAPSHOT_INSTANCE="$LIFECYCLE_INSTANCE_ID"
    _lifecycle_load_terminal_mode
    LIFECYCLE_SNAPSHOT_TERMINAL_MODE="$LIFECYCLE_TERMINAL_MODE"
    state_v2_read_scalar "$LIFECYCLE_INSTANCE_DIR/declared-outcome"
    LIFECYCLE_SNAPSHOT_OUTCOME="$STATE_V2_SCALAR"
    state_v2_read_scalar "$LIFECYCLE_INSTANCE_DIR/observed-status"
    LIFECYCLE_SNAPSHOT_OBSERVED="$STATE_V2_SCALAR"
    state_v2_read_scalar "$LIFECYCLE_INSTANCE_DIR/observed-confidence"
    LIFECYCLE_SNAPSHOT_CONFIDENCE="$STATE_V2_SCALAR"
    _lifecycle_load_liveness snapshot
    LIFECYCLE_SNAPSHOT_LIVENESS="$LIFECYCLE_LIVENESS"
    lifecycle_load_waiting "$LIFECYCLE_LIVENESS"
    state_v2_read_scalar "$LIFECYCLE_HEAD_DIR/completion-policy"
    LIFECYCLE_SNAPSHOT_POLICY="$STATE_V2_SCALAR"
    if _lifecycle_completion_loaded; then LIFECYCLE_SNAPSHOT_COMPLETE=true; fi
    export LIFECYCLE_SNAPSHOT_INSTANCE LIFECYCLE_SNAPSHOT_OUTCOME
    export LIFECYCLE_SNAPSHOT_OBSERVED LIFECYCLE_SNAPSHOT_CONFIDENCE
    export LIFECYCLE_SNAPSHOT_LIVENESS LIFECYCLE_SNAPSHOT_POLICY LIFECYCLE_SNAPSHOT_COMPLETE
    export LIFECYCLE_SNAPSHOT_TERMINAL_MODE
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

_lifecycle_backup_scalar() {
    _lbs_path="$1"
    _lbs_dir="$2"
    _lbs_name="$3"
    if [ -f "$_lbs_path" ]; then
        cp "$_lbs_path" "$_lbs_dir/$_lbs_name"
    else
        hydra_private_touch "$_lbs_dir/$_lbs_name.absent"
    fi
}

_lifecycle_restore_scalar() {
    _lrs_path="$1"
    _lrs_dir="$2"
    _lrs_name="$3"
    if [ -f "$_lrs_dir/$_lrs_name.absent" ]; then
        rm -f "$_lrs_path"
    else
        state_v2_write_scalar "$_lrs_path" "$(sed -n '1p' "$_lrs_dir/$_lrs_name")"
    fi
}

_lifecycle_restore_instance_locked() {
    _lril_backup="$1"
    _lril_head_dir="$2"
    _lril_previous_dir="$3"
    _lril_new_dir="$4"
    _lifecycle_restore_scalar "$_lril_head_dir/session" "$_lril_backup" head-session || return 1
    _lifecycle_restore_scalar "$_lril_head_dir/desired-state" "$_lril_backup" head-desired || return 1
    _lifecycle_restore_scalar "$_lril_previous_dir/superseded-by" "$_lril_backup" previous-superseded || return 1
    _lifecycle_restore_scalar "$_lril_previous_dir/ended-at" "$_lril_backup" previous-ended || return 1
    _lifecycle_restore_scalar "$_lril_head_dir/current-instance" "$_lril_backup" head-current || return 1
    case "$_lril_new_dir" in
        "$_lril_head_dir"/instances/instance_*) rm -rf "$_lril_new_dir" ;;
        *) return 1 ;;
    esac
}

lifecycle_abort_new_instance() {
    _lani_branch="$1"
    _lani_backup="${LIFECYCLE_ROLLBACK_DIR:-}"
    case "$_lani_backup" in "$HYDRA_HOME"/.lifecycle-rollback.*) ;; *) return 1 ;; esac
    [ -d "$_lani_backup" ] || return 1
    lifecycle_load_head "$_lani_branch" || return 1
    _lani_new="$LIFECYCLE_INSTANCE_ID"
    _lani_new_dir="$LIFECYCLE_INSTANCE_DIR"
    _lani_previous="$(sed -n '1p' "$_lani_backup/head-current")"
    hydra_valid_id "$_lani_previous" || return 1
    _lani_previous_dir="$LIFECYCLE_HEAD_DIR/instances/$_lani_previous"
    _lani_lock="state_${LIFECYCLE_PROJECT_ID}"
    acquire_lock "$_lani_lock" "abort lifecycle instance" "$LIFECYCLE_HEAD_ID" || return 1
    if [ "$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/current-instance" 2>/dev/null || true)" != "$_lani_new" ] || \
       ! _lifecycle_restore_instance_locked "$_lani_backup" "$LIFECYCLE_HEAD_DIR" "$_lani_previous_dir" "$_lani_new_dir"; then
        release_lock "$_lani_lock"
        return 1
    fi
    release_lock "$_lani_lock"
    rm -rf "$_lani_backup"
    LIFECYCLE_INSTANCE_ID="$_lani_previous"
    LIFECYCLE_INSTANCE_DIR="$_lani_previous_dir"
    unset LIFECYCLE_ROLLBACK_DIR
    export LIFECYCLE_INSTANCE_ID LIFECYCLE_INSTANCE_DIR
}

lifecycle_commit_new_instance() {
    _lcni_backup="${LIFECYCLE_ROLLBACK_DIR:-}"
    case "$_lcni_backup" in "$HYDRA_HOME"/.lifecycle-rollback.*) ;; *) return 1 ;; esac
    [ -d "$_lcni_backup" ] || return 1
    rm -rf "$_lcni_backup"
    unset LIFECYCLE_ROLLBACK_DIR
}

lifecycle_new_instance() {
    _lni_branch="$1"
    _lni_session="$2"
    _lni_provider="$3"
    _lni_recipe="$4"
    _lni_project="$(hydra_get_project_id 2>/dev/null)" || return 1
    _lni_lock="state_${_lni_project}"
    acquire_lock "$_lni_lock" "create lifecycle instance" || return 1
    if ! lifecycle_load_head "$_lni_branch"; then
        release_lock "$_lni_lock"
        return 1
    fi
    _lni_previous="$LIFECYCLE_INSTANCE_ID"
    _lni_new="$(hydra_new_id instance "$LIFECYCLE_HEAD_ID|$_lni_session|resume")" || {
        release_lock "$_lni_lock"
        return 1
    }
    _lni_new_dir="$LIFECYCLE_HEAD_DIR/instances/$_lni_new"
    _lni_mode="$( [ -s "$LIFECYCLE_HEAD_DIR/terminal-mode" ] && sed -n '1p' "$LIFECYCLE_HEAD_DIR/terminal-mode" || echo interactive )"
    _lni_desired=running
    [ "$_lni_mode" = headless ] && _lni_desired=headless
    _lni_rollback="$(mktemp -d "$HYDRA_HOME/.lifecycle-rollback.XXXXXX")" || {
        release_lock "$_lni_lock"
        return 1
    }
    if ! _lifecycle_backup_scalar "$LIFECYCLE_HEAD_DIR/current-instance" "$_lni_rollback" head-current || \
       ! _lifecycle_backup_scalar "$LIFECYCLE_HEAD_DIR/session" "$_lni_rollback" head-session || \
       ! _lifecycle_backup_scalar "$LIFECYCLE_HEAD_DIR/desired-state" "$_lni_rollback" head-desired || \
       ! _lifecycle_backup_scalar "$LIFECYCLE_INSTANCE_DIR/superseded-by" "$_lni_rollback" previous-superseded || \
       ! _lifecycle_backup_scalar "$LIFECYCLE_INSTANCE_DIR/ended-at" "$_lni_rollback" previous-ended || \
       ! hydra_private_mkdir "$_lni_new_dir"; then
        rm -rf "$_lni_rollback"
        release_lock "$_lni_lock"
        return 1
    fi
    _lni_now="$(date +%s)"
    if ! state_v2_write_scalar "$_lni_new_dir/instance-id" "$_lni_new" || \
       ! state_v2_write_scalar "$_lni_new_dir/session" "$_lni_session" || \
       ! state_v2_write_scalar "$_lni_new_dir/terminal-mode" "$( [ -s "$LIFECYCLE_HEAD_DIR/terminal-mode" ] && sed -n '1p' "$LIFECYCLE_HEAD_DIR/terminal-mode" || echo interactive )" || \
       ! state_v2_write_scalar "$_lni_new_dir/started-at" "$_lni_now" || \
       ! state_v2_write_scalar "$_lni_new_dir/provider-session-id" "$_lni_provider" || \
       ! state_v2_write_scalar "$_lni_new_dir/resume-recipe" "$_lni_recipe" || \
       ! state_v2_write_scalar "$LIFECYCLE_INSTANCE_DIR/superseded-by" "$_lni_new" || \
       ! state_v2_write_scalar "$LIFECYCLE_INSTANCE_DIR/ended-at" "$_lni_now" || \
       ! state_v2_write_scalar "$LIFECYCLE_HEAD_DIR/current-instance" "$_lni_new" || \
       ! state_v2_write_scalar "$LIFECYCLE_HEAD_DIR/session" "$_lni_session" || \
       ! state_v2_write_scalar "$LIFECYCLE_HEAD_DIR/desired-state" "$_lni_desired"; then
        _lifecycle_restore_instance_locked "$_lni_rollback" "$LIFECYCLE_HEAD_DIR" "$LIFECYCLE_INSTANCE_DIR" "$_lni_new_dir" 2>/dev/null || true
        rm -rf "$_lni_rollback"
        release_lock "$_lni_lock"
        return 1
    fi
    release_lock "$_lni_lock"
    LIFECYCLE_PREVIOUS_INSTANCE="$_lni_previous"
    LIFECYCLE_INSTANCE_ID="$_lni_new"
    LIFECYCLE_INSTANCE_DIR="$_lni_new_dir"
    LIFECYCLE_ROLLBACK_DIR="$_lni_rollback"
    export LIFECYCLE_PREVIOUS_INSTANCE LIFECYCLE_INSTANCE_ID LIFECYCLE_INSTANCE_DIR LIFECYCLE_ROLLBACK_DIR
}

lifecycle_archive_transcript() {
    _lat_branch="$1"
    _lat_session="$2"
    _lat_policy="${3:-none}"
    case "$_lat_policy" in none) return 0 ;; redacted|full) ;; *) return 1 ;; esac
    lifecycle_load_head "$_lat_branch" || return 1
    _lat_mode="$( [ -s "$LIFECYCLE_HEAD_DIR/terminal-mode" ] && sed -n '1p' "$LIFECYCLE_HEAD_DIR/terminal-mode" || echo interactive )"
    if [ "$_lat_mode" = headless ] || [ "$_lat_session" = - ]; then
        # There is no pane to capture. Keep teardown successful and make the
        # absence explicit in lifecycle metadata.
        lifecycle_write_instance_scalar "$_lat_branch" transcript-policy none || return 1
        return 0
    fi
    _lat_max="${HYDRA_TRANSCRIPT_MAX_BYTES:-1048576}"
    _lat_keep="${HYDRA_TRANSCRIPT_KEEP:-10}"
    case "$_lat_max:$_lat_keep" in *[!0-9:]*) return 1 ;; esac
    _lat_dir="$LIFECYCLE_HEAD_DIR/transcripts"
    hydra_private_mkdir "$_lat_dir" || return 1
    chmod 700 "$_lat_dir" 2>/dev/null || true
    _lat_tmp="$(mktemp_adjacent "$_lat_dir/$LIFECYCLE_INSTANCE_ID.txt")" || return 1
    if [ "$_lat_policy" = redacted ]; then
        tmux capture-pane -p -S -2000 -t "=$_lat_session:0.0" 2>/dev/null | \
            sed -e 's/\([A-Za-z_][A-Za-z0-9_]*TOKEN=\)[^ ]*/\1[REDACTED]/g' \
                -e 's/\([A-Za-z_][A-Za-z0-9_]*SECRET=\)[^ ]*/\1[REDACTED]/g' \
                -e 's/\([A-Za-z_][A-Za-z0-9_]*PASSWORD=\)[^ ]*/\1[REDACTED]/g' \
                -e 's/\([A-Za-z_][A-Za-z0-9_]*KEY=\)[^ ]*/\1[REDACTED]/g' \
                -e 's/sk-[A-Za-z0-9_-][A-Za-z0-9_-]*/[REDACTED]/g' | tail -c "$_lat_max" > "$_lat_tmp"
    else
        tmux capture-pane -p -S -2000 -t "=$_lat_session:0.0" 2>/dev/null | tail -c "$_lat_max" > "$_lat_tmp"
    fi
    atomic_replace "$_lat_dir/$LIFECYCLE_INSTANCE_ID.txt" "$_lat_tmp" || return 1
    lifecycle_write_instance_scalar "$_lat_branch" transcript-policy "$_lat_policy" || return 1
    lifecycle_write_instance_scalar "$_lat_branch" transcript-path "$LIFECYCLE_HEAD_DIR/transcripts/$LIFECYCLE_INSTANCE_ID.txt" || return 1
    _lat_count="$(find "$_lat_dir" -type f -name 'instance_*.txt' | wc -l | tr -d ' ')"
    while [ "$_lat_count" -gt "$_lat_keep" ]; do
        # Filenames are validated opaque instance IDs; mtime ordering implements retention.
        # shellcheck disable=SC2012
        _lat_oldest="$(ls -1t "$_lat_dir"/instance_*.txt 2>/dev/null | tail -n 1)"
        [ -n "$_lat_oldest" ] || break
        rm -f "$_lat_oldest"
        _lat_count=$((_lat_count - 1))
    done
}

lifecycle_prepare_teardown() {
    _lpt_branch="$1"
    _lpt_session="$2"
    _lpt_policy="${3:-none}"
    lifecycle_load_head "$_lpt_branch" || return 0
    state_v2_read_scalar "$HYDRA_STATE_V2_ROOT/projects/$LIFECYCLE_PROJECT_ID/repo-root"
    _lpt_repo="$STATE_V2_SCALAR"
    state_v2_read_scalar "$LIFECYCLE_HEAD_DIR/worktree"
    _lpt_worktree="$STATE_V2_SCALAR"
    run_hook pre-teardown "$_lpt_worktree" "$_lpt_repo" "$_lpt_session" "$_lpt_branch"
    lifecycle_archive_transcript "$_lpt_branch" "$_lpt_session" "$_lpt_policy" || return 1
    lifecycle_write_head_scalar "$_lpt_branch" desired-state stopping || return 1
    event_emit "$LIFECYCLE_PROJECT_ID" "$LIFECYCLE_HEAD_ID" "$LIFECYCLE_INSTANCE_ID" lifecycle.teardown-requested hydra local \
        "{\"transcript_policy\":\"$(json_escape "$_lpt_policy")\"}" >/dev/null
}

lifecycle_finish_teardown() {
    _lft_branch="$1"
    _lft_session="$2"
    lifecycle_load_head "$_lft_branch" || return 0
    state_v2_read_scalar "$HYDRA_STATE_V2_ROOT/projects/$LIFECYCLE_PROJECT_ID/repo-root"
    _lft_repo="$STATE_V2_SCALAR"
    lifecycle_write_head_scalar "$_lft_branch" desired-state stopped || return 1
    lifecycle_set_observed "$_lft_branch" exited hydra exact || return 1
    if [ -f "$LIFECYCLE_INSTANCE_DIR/admission-id" ]; then
        state_v2_read_scalar "$LIFECYCLE_INSTANCE_DIR/admission-id"
        _lft_admission="$STATE_V2_SCALAR"
        "$HYDRA_BIN_PATH" admission release "$_lft_admission" --confirmed >/dev/null || return 1
    fi
    event_emit "$LIFECYCLE_PROJECT_ID" "$LIFECYCLE_HEAD_ID" "$LIFECYCLE_INSTANCE_ID" lifecycle.torn-down hydra local '{}' >/dev/null || return 1
    lifecycle_summarise_sessions "$LIFECYCLE_PROJECT_ID" "$LIFECYCLE_HEAD_ID"
    run_hook post-teardown "" "$_lft_repo" "$_lft_session" "$_lft_branch"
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

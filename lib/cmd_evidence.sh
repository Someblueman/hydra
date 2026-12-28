#!/bin/sh
# Outcome, adapter ingest, and resume commands.

cmd_outcome() {
    _co_branch="${1:-}"
    _co_status="${2:-}"
    if [ -z "$_co_branch" ] || [ -z "$_co_status" ]; then
        echo "Usage: hydra outcome <branch> <done|failed|blocked|abandoned|canceled> [--actor <human|agent>] [--summary <text>]" >&2
        return 1
    fi
    shift 2
    _co_actor=human
    _co_summary=""
    while [ $# -gt 0 ]; do
        case "$1" in
            --actor) [ $# -ge 2 ] || return 1; _co_actor="$2"; shift 2 ;;
            --summary) [ $# -ge 2 ] || return 1; _co_summary="$2"; shift 2 ;;
            *) echo "Error: unknown outcome option '$1'" >&2; return 1 ;;
        esac
    done
    lifecycle_set_outcome "$_co_branch" "$_co_status" "$_co_actor" local "$_co_summary" || {
        echo "Error: could not declare outcome '$_co_status'" >&2
        return 1
    }
    echo "Declared $_co_status for $_co_branch (current instance only)"
}

cmd_adapter() {
    if [ "${1:-}" = safe-point ]; then
        [ "$#" -eq 4 ] || return 1
        _load_lib messages
        messages_safe_point "$2" "$3" "$4"
        return $?
    fi
    case "${1:-}" in
        activity) shift; _cmd_adapter_activity "$@"; return $? ;;
        watch) shift; _cmd_adapter_watch "$@"; return $? ;;
        # From hydra events retain: summarise a head's finished sessions.
        sessions) [ $# -eq 3 ] || return 1; _load_lib workflow_sessions; session_maintain_head "$2" "$3"; return $? ;;
        # From hydra pool: the file of a workflow, if this project trusts it.
        workflow-path) [ "${3:-}" != --json ] || export HYDRA_JSON_REQUESTED=1
            _load_lib workflow; _ca_file="$(workflow_resolve "${2:-}")" || { [ -z "$_ca_file" ] || printf '%s\n' "$_ca_file"; return 1; }
            workflow_require_trust "$_ca_file" && printf '%s\n' "$_ca_file"; return $? ;;
        claude-hook) shift; _load_lib agent_hooks; agent_hook_ingest "$@"; return $? ;;
        agent-output|agent-status) _load_lib agent_status; agent_status_ingest "$@"; return $? ;;
    esac
    [ "${1:-}" = ingest ] || { echo "Usage: hydra adapter <ingest|activity> <branch> | hydra adapter watch" >&2; return 1; }
    _ca_branch="${2:-}"
    if [ -z "$_ca_branch" ] || [ $# -ne 2 ]; then
        echo "Usage: hydra adapter ingest <branch>" >&2
        return 1
    fi
    _ca_input="$(LC_ALL=C dd bs=8193 count=1 2>/dev/null)"
    _ca_bytes="$(printf '%s' "$_ca_input" | LC_ALL=C wc -c | tr -d ' ')"
    [ "$_ca_bytes" -le 8192 ] || { echo "Error: adapter input exceeds 8192 bytes" >&2; return 1; }
    _ca_compact="$(printf '%s' "$_ca_input" | tr -d ' \t\r\n')"
    _ca_instance="$(printf '%s' "$_ca_compact" | sed -n 's/^{"schema_version":1,"instance_id":"\([a-z0-9_]*\)","kind":"[a-z]*","status":"[a-z-]*"}$/\1/p')"
    _ca_kind="$(printf '%s' "$_ca_compact" | sed -n 's/^{"schema_version":1,"instance_id":"[a-z0-9_]*","kind":"\([a-z]*\)","status":"[a-z-]*"}$/\1/p')"
    _ca_status="$(printf '%s' "$_ca_compact" | sed -n 's/^{"schema_version":1,"instance_id":"[a-z0-9_]*","kind":"[a-z]*","status":"\([a-z-]*\)"}$/\1/p')"
    if [ -z "$_ca_instance" ] || [ -z "$_ca_kind" ] || [ -z "$_ca_status" ]; then
        echo "Error: malformed adapter event; use canonical adapter JSON v1" >&2
        return 1
    fi
    case "$_ca_kind:$_ca_status" in
        observed:starting|observed:running|observed:idle|observed:exited|observed:failed|observed:unavailable) ;;
        outcome:done|outcome:failed|outcome:blocked|outcome:abandoned|outcome:canceled) ;;
        observed:*|outcome:*) echo "Error: unsupported adapter status '$_ca_status'" >&2; return 1 ;;
        *) echo "Error: adapter kind must be observed or outcome" >&2; return 1 ;;
    esac
    lifecycle_load_head "$_ca_branch" || return 1
    [ "$_ca_instance" = "$LIFECYCLE_INSTANCE_ID" ] || {
        echo "Error: stale adapter event for non-current instance" >&2
        return 1
    }
    # A supervisor stops an ingest that misses its deadline: release the
    # project state and event locks this process holds rather than leave them
    # to block every later state change.
    trap '_cmd_adapter_release; exit 143' TERM
    trap '_cmd_adapter_release; exit 130' INT
    trap '_cmd_adapter_release; exit 129' HUP
    LIFECYCLE_STATE_LOCK_BUSY=0
    _ca_result=0
    case "$_ca_kind" in
        observed) lifecycle_set_observed "$_ca_branch" "$_ca_status" adapter reported "" "$_ca_instance" || _ca_result=1 ;;
        *) lifecycle_set_outcome "$_ca_branch" "$_ca_status" adapter generic-ingest || _ca_result=1 ;;
    esac
    trap - TERM INT HUP
    if [ "$_ca_result" -ne 0 ]; then
        if [ "$LIFECYCLE_STATE_LOCK_BUSY" -eq 1 ]; then
            echo "Error: project state lock is busy; adapter event for $_ca_branch was not recorded" >&2
        else
            echo "Error: failed to record adapter event for $_ca_branch (state or event store unavailable, or the instance changed)" >&2
        fi
        return 1
    fi
    echo "Accepted adapter event for $_ca_branch instance $_ca_instance"
}

# An observer's inferred activity change for an interactive head, as canonical
# JSON on stdin. Only a change is appended to the head's event log.
_cmd_adapter_activity() {
    _caa_branch="${1:-}"
    if [ -z "$_caa_branch" ] || [ $# -ne 1 ]; then
        echo "Usage: hydra adapter activity <branch>" >&2
        return 1
    fi
    _caa_input="$(LC_ALL=C dd bs=1025 count=1 2>/dev/null)"
    _caa_bytes="$(printf '%s' "$_caa_input" | LC_ALL=C wc -c | tr -d ' ')"
    [ "$_caa_bytes" -le 1024 ] || { echo "Error: activity input exceeds 1024 bytes" >&2; return 1; }
    _caa_compact="$(printf '%s' "$_caa_input" | tr -d ' \t\r\n')"
    _caa_pattern='^{"schema_version":1,"instance_id":"\(instance_[0-9a-f]*\)","kind":"activity","state":"\([a-z]*\)","since":\([1-9][0-9]*\)}$'
    _caa_instance="$(printf '%s' "$_caa_compact" | sed -n "s/$_caa_pattern/\\1/p")"
    _caa_state="$(printf '%s' "$_caa_compact" | sed -n "s/$_caa_pattern/\\2/p")"
    _caa_since="$(printf '%s' "$_caa_compact" | sed -n "s/$_caa_pattern/\\3/p")"
    if [ -z "$_caa_instance" ] || [ -z "$_caa_state" ] || [ -z "$_caa_since" ] || [ "${#_caa_since}" -gt 10 ]; then
        echo "Error: malformed activity event; use canonical activity JSON v1" >&2
        return 1
    fi
    case "$_caa_state" in
        active|quiet) ;;
        *) echo "Error: activity state must be active or quiet" >&2; return 1 ;;
    esac
    _load_lib activity
    _caa_result="$(activity_record "$_caa_branch" "$_caa_instance" "$_caa_state" "$_caa_since")" || {
        echo "Error: activity for $_caa_branch was not recorded" >&2
        return 1
    }
    if [ "$_caa_result" = unchanged ]; then
        echo "Unchanged activity for $_caa_branch instance $_caa_instance ($_caa_state)"
    else
        echo "Recorded activity for $_caa_branch instance $_caa_instance ($_caa_state, inferred from tmux)"
    fi
    _cmd_adapter_maintain_sessions
}

# The observer's recorder is the cheap moment to bound activity logs and to
# summarise sessions that ended while it watched: at most once per interval.
_cmd_adapter_maintain_sessions() {
    _cams_project="$(hydra_get_project_id 2>/dev/null)" || return 0
    _load_lib workflow_sessions
    session_maintain_due "$_cams_project" >/dev/null 2>&1 || true
}

# An observer says it is watching this project's interactive heads now.
_cmd_adapter_watch() {
    if [ $# -ne 0 ]; then
        echo "Usage: hydra adapter watch" >&2
        return 1
    fi
    _caw_project="$(hydra_get_project_id 2>/dev/null)" || {
        echo "Error: no Hydra project here" >&2
        return 1
    }
    _load_lib activity
    activity_observer_beat "$_caw_project" || {
        echo "Error: observer coverage was not recorded" >&2
        return 1
    }
    echo "Observer coverage recorded for $_caw_project"
    _cmd_adapter_maintain_sessions
}

# Releases only a lock whose recorded owner is this process: a lock another
# process has just created may not have its owner record yet.
_cmd_adapter_release() {
    for _car_lock in "state_${LIFECYCLE_PROJECT_ID}" "events_${LIFECYCLE_PROJECT_ID}_${LIFECYCLE_HEAD_ID}"; do
        [ "$(sed -n '1p' "$HYDRA_HOME/locks/$_car_lock.lock/pid" 2>/dev/null || true)" != "$$" ] ||
            release_lock "$_car_lock"
    done
}

_cmd_resume_abort() {
    _cra_branch="$1"
    _cra_session="$2"
    if [ "$_cra_session" != - ]; then
        tmux kill-session -t "$(tmux_exact_target "$_cra_session")" 2>/dev/null || true
        release_lock "$_cra_session" 2>/dev/null || true
    fi
    lifecycle_abort_new_instance "$_cra_branch" 2>/dev/null || {
        echo "Error: failed to restore the prior lifecycle instance" >&2
    }
    return 1
}

# --terminal restarts only the terminal of an interactive head whose tmux
# session is gone: it requires the recorded worktree and never creates, resets
# or cleans it, so committed and uncommitted work stay exactly as they are.
_cmd_resume_terminal_check() {
    if [ "$_cr_terminal_mode" = headless ]; then
        echo "Error: head '$_cr_branch' is headless and has no terminal to restart" >&2
        return 1
    fi
    if [ -z "$_cr_worktree" ] || [ ! -d "$_cr_worktree" ] || [ ! -e "$_cr_worktree/.git" ]; then
        echo "Error: the worktree of '$_cr_branch' is missing${_cr_worktree:+ ($_cr_worktree)}; Hydra will not recreate it when restarting a terminal. Inspect it with 'hydra lifecycle $_cr_branch', or remove the head" >&2
        return 1
    fi
}

cmd_resume() {
    _cr_terminal_only=0
    if [ "${1:-}" = --terminal ]; then
        _cr_terminal_only=1
        shift
    fi
    _cr_branch="${1:-}"
    if [ -z "$_cr_branch" ] || [ $# -ne 1 ]; then
        echo "Usage: hydra resume [--terminal] <branch>" >&2
        return 1
    fi
    _load_lib cmd_fleet
    fleet_required || return 1
    lifecycle_load_head "$_cr_branch" || return 1
    _cr_old_instance="$LIFECYCLE_INSTANCE_ID"
    _cr_old_dir="$LIFECYCLE_INSTANCE_DIR"
    _cr_old_session="$(sed -n '1p' "$_cr_old_dir/session" 2>/dev/null || true)"
    _cr_terminal_mode="$( [ -s "$LIFECYCLE_HEAD_DIR/terminal-mode" ] && sed -n '1p' "$LIFECYCLE_HEAD_DIR/terminal-mode" || echo interactive )"
    if [ "$_cr_terminal_mode" != headless ] && [ -n "$_cr_old_session" ] && tmux_session_exists "$_cr_old_session"; then
        echo "Error: head '$_cr_branch' is already live in $_cr_old_session" >&2
        return 1
    fi
    _cr_worktree="$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/worktree" 2>/dev/null || true)"
    if [ "$_cr_terminal_only" -eq 1 ]; then _cmd_resume_terminal_check || return 1; fi
    [ -n "$_cr_worktree" ] || { echo "Error: head has no stored worktree path" >&2; return 1; }
    _cr_profile="$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/profile" 2>/dev/null || true)"
    if [ -z "$_cr_profile" ] || [ "$_cr_profile" = - ]; then
        _cr_profile=none
    fi
    _cr_provider="$(sed -n '1p' "$_cr_old_dir/provider-session-id" 2>/dev/null || true)"
    _cr_recipe="" AGENT_HOOKS_VERSION=""
    if [ "$_cr_profile" != none ]; then
        _cr_executable="$(profile_executable_path "$_cr_profile")" || {
            echo "Error: profile '$_cr_profile' is unavailable; use --no-agent at initial spawn or install it" >&2
            return 1
        }
        _cr_recipe="$(profile_resume_command "$_cr_profile" "$_cr_provider" "$_cr_executable")" || {
            echo "Error: profile '$_cr_profile' has no supported resume recipe" >&2
            return 1
        }
        _load_lib agent_hooks
        agent_hooks_probe "$_cr_profile" "$_cr_terminal_mode" "$_cr_executable"
    fi
    # Its terminal is gone, so its agent is too; the new one needs that place.
    [ "$_cr_terminal_mode" = headless ] || lifecycle_release_admission "$_cr_old_dir" 2>/dev/null || true
    _cr_admission="$(hydra_new_id claim "$LIFECYCLE_PROJECT_ID|$_cr_branch|resume")" || return 1
    admission_head "$_cr_admission" "$LIFECYCLE_PROJECT_ID" "$_cr_profile" _cmd_resume_admitted
}

_cmd_resume_admitted() {
    _cr_lock="resume_${LIFECYCLE_PROJECT_ID}_${LIFECYCLE_HEAD_ID}"
    acquire_lock "$_cr_lock" "resume admitted head" || return 1
    if ! lifecycle_load_head "$_cr_branch" || [ "$LIFECYCLE_INSTANCE_ID" != "$_cr_old_instance" ] ||
        { [ "$_cr_terminal_mode" != headless ] && [ -n "$_cr_old_session" ] && tmux_session_exists "$_cr_old_session"; }; then
        echo "Error: head changed while waiting for admission; inspect its current instance" >&2
        release_lock "$_cr_lock"
        return 1
    fi
    if _cmd_resume_instance; then _cr_status=0; else _cr_status=$?; fi
    if [ "$_cr_status" -eq 0 ] && [ "$_cr_terminal_mode" = headless ]; then lifecycle_release_admission "$_cr_old_dir" 2>/dev/null || true; fi
    release_lock "$_cr_lock"
    return "$_cr_status"
}

_cmd_resume_instance() {
    if [ "$_cr_terminal_only" -eq 1 ]; then
        _cmd_resume_terminal_check || return 1
    elif [ ! -d "$_cr_worktree" ]; then
        create_worktree "$_cr_branch" "$_cr_worktree" || return 1
    fi
    if [ "$_cr_terminal_mode" = headless ]; then
        _cr_session=-
    else
        # Reserve the name now; the terminal itself is created once the new
        # instance record exists so its launcher can carry the exact identity.
        _cr_session="$(generate_session_name "$_cr_branch" "$LIFECYCLE_HEAD_ID")" || return 1
    fi
    if ! lifecycle_new_instance "$_cr_branch" "$_cr_session" "$_cr_provider" "$_cr_recipe"; then
        [ "$_cr_session" = - ] || release_lock "$_cr_session" 2>/dev/null || true
        return 1
    fi
    if ! state_v2_write_scalar "$LIFECYCLE_INSTANCE_DIR/admission-id" "$HEAD_ADMISSION_ID"; then
        _cmd_resume_abort "$_cr_branch" "$_cr_session"
        return 1
    fi
    # The settings file lives with the instance, which exists only now.
    if [ -n "$AGENT_HOOKS_VERSION" ]; then
        if ! agent_hooks_write "$LIFECYCLE_PROJECT_ID" "$LIFECYCLE_HEAD_ID" "$LIFECYCLE_HEAD_DIR" "$LIFECYCLE_INSTANCE_ID" ||
            ! _cr_recipe="$(profile_resume_command "$_cr_profile" "$_cr_provider" "$_cr_executable" \
                "$(agent_hooks_settings_file "$LIFECYCLE_HEAD_DIR" "$LIFECYCLE_INSTANCE_ID")")" ||
            ! state_v2_write_scalar "$LIFECYCLE_INSTANCE_DIR/resume-recipe" "$_cr_recipe"; then
            _cmd_resume_abort "$_cr_branch" "$_cr_session"
            return 1
        fi
    fi
    provenance_capture_instance "$_cr_branch" || {
        _cmd_resume_abort "$_cr_branch" "$_cr_session"
        return 1
    }
    if [ "$_cr_terminal_mode" = headless ]; then
        _cr_event_mode=',"terminal_mode":"headless"' _cr_observed=idle _cr_where=headlessly
    else
        # The head environment and the resume recipe reach the pane through the
        # session environment and the generated launcher; nothing is typed.
        _cr_repo_root="$(sed -n '1p' "$(state_v2_project_dir "$LIFECYCLE_PROJECT_ID")/repo-root" 2>/dev/null || true)"
        [ -n "$_cr_repo_root" ] || _cr_repo_root="$(get_repo_root 2>/dev/null || printf '%s' "$_cr_worktree")"
        _cr_launch="$_cr_recipe"
        if [ -n "$_cr_recipe" ]; then
            # Agents that report through a plugin have no resume recipe.
            _load_lib agent_status
            _cr_launch="$(agent_status_launcher_line "$_cr_profile" "$_cr_terminal_mode" "$LIFECYCLE_PROJECT_ID" "$LIFECYCLE_HEAD_ID" "$LIFECYCLE_INSTANCE_ID"
                agent_status_command "$_cr_profile" "$_cr_terminal_mode" "$_cr_recipe" "$LIFECYCLE_HEAD_DIR" "$LIFECYCLE_INSTANCE_ID")"
        fi
        if ! create_head_session "$_cr_session" "$LIFECYCLE_INSTANCE_DIR/launcher" "$_cr_launch" \
            "$LIFECYCLE_PROJECT_ID" "$LIFECYCLE_HEAD_ID" "$LIFECYCLE_INSTANCE_ID" "$_cr_branch" \
            "$_cr_worktree" "$LIFECYCLE_HEAD_DIR" "$_cr_profile" "$_cr_repo_root"; then
            _cmd_resume_abort "$_cr_branch" "$_cr_session"
            return 1
        fi
        release_lock "$_cr_session" 2>/dev/null || true
        # Read by admission_head after this callback returns.
        # shellcheck disable=SC2034
        HEAD_ADMISSION_EFFECTS=1
        _cr_event_mode='' _cr_observed=running _cr_where="in $_cr_session"
    fi
    if ! event_emit "$LIFECYCLE_PROJECT_ID" "$LIFECYCLE_HEAD_ID" "$LIFECYCLE_INSTANCE_ID" lifecycle.resumed hydra local \
        "{\"previous_instance_id\":\"$_cr_old_instance\",\"profile\":\"$(json_escape "$_cr_profile")\"$_cr_event_mode}" >/dev/null ||
        ! lifecycle_set_observed "$_cr_branch" "$_cr_observed" hydra exact; then
        _cmd_resume_abort "$_cr_branch" "$_cr_session"
        return 1
    fi
    lifecycle_commit_new_instance || echo "Warning: could not remove resume rollback metadata" >&2
    lifecycle_summarise_sessions "$LIFECYCLE_PROJECT_ID" "$LIFECYCLE_HEAD_ID"
    echo "Resumed $_cr_branch $_cr_where (instance $LIFECYCLE_INSTANCE_ID)"
}

#!/bin/sh
# Lifecycle, evidence wait, adapter ingest, and resume commands.

cmd_lifecycle() {
    lifecycle_head_args lifecycle "$@" || return 1
    _cl_branch="$HEAD_ARG_BRANCH" _cl_json="$HEAD_ARG_JSON"
    _cl_outcome="$(lifecycle_read declared-outcome)"
    _cl_observed="$(lifecycle_read observed-status)"
    _cl_confidence="$(lifecycle_read observed-confidence)"
    _cl_liveness="$(lifecycle_liveness "$_cl_branch")" || return 1
    lifecycle_load_waiting "$_cl_liveness"
    _cl_policy="$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/completion-policy" 2>/dev/null || true)"
    _cl_terminal_mode="$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/terminal-mode" 2>/dev/null || echo interactive)"
    case "$_cl_terminal_mode" in headless|interactive) ;; *) _cl_terminal_mode=interactive ;; esac
    if _lifecycle_completion_loaded; then _cl_complete=true; else _cl_complete=false; fi
    if [ "$_cl_json" -eq 1 ]; then
        json_success lifecycle "{\"project_id\":\"$LIFECYCLE_PROJECT_ID\",\"head_id\":\"$LIFECYCLE_HEAD_ID\",\"instance_id\":\"$LIFECYCLE_INSTANCE_ID\",\"branch\":\"$(json_escape "$_cl_branch")\",\"terminal_mode\":\"$_cl_terminal_mode\",\"declared_outcome\":$(json_string_or_null "$_cl_outcome"),\"observed_status\":$(json_string_or_null "$_cl_observed"),\"observed_confidence\":$(json_string_or_null "$_cl_confidence"),\"liveness\":\"$_cl_liveness\",\"waiting\":$LIFECYCLE_WAITING_JSON,\"completion_policy\":\"$(json_escape "${_cl_policy:-declared-done}")\",\"complete\":$_cl_complete}"
    else
        echo "Lifecycle for $_cl_branch"
        echo "  project: $LIFECYCLE_PROJECT_ID"
        echo "  head: $LIFECYCLE_HEAD_ID"
        echo "  instance: $LIFECYCLE_INSTANCE_ID"
        echo "  terminal mode: $_cl_terminal_mode"
        echo "  declared outcome: ${_cl_outcome:-none}"
        echo "  observed status: ${_cl_observed:-unavailable} (${_cl_confidence:-unavailable})"
        echo "  liveness: $_cl_liveness"
        if [ -n "$LIFECYCLE_WAITING_KIND" ]; then
            state_load_duration $(($(date +%s) - LIFECYCLE_WAITING_SINCE))
            case "$LIFECYCLE_WAITING_KIND" in
                permission) _cl_waiting="needs your permission" ;;
                question) _cl_waiting="has a question for you" ;;
                *) _cl_waiting="finished its turn" ;;
            esac
            echo "  waiting for you: $_cl_waiting, since $STATE_DURATION${LIFECYCLE_WAITING_DETAIL:+ ($LIFECYCLE_WAITING_DETAIL)}"
        fi
        echo "  completion policy: ${_cl_policy:-declared-done}"
        echo "  completion satisfied: $_cl_complete"
    fi
}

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

cmd_wait() {
    _cw_branch="${1:-}"
    if [ -z "$_cw_branch" ] || [ "$_cw_branch" = --json ]; then
        cli_error wait invalid_input "head is required" "run hydra wait <head> --json"
        return 1
    fi
    shift
    _cw_condition=complete
    _cw_timeout=300
    _cw_json=0
    while [ $# -gt 0 ]; do
        case "$1" in
            --for) [ $# -ge 2 ] || { cli_error wait invalid_input "--for requires a condition" "inspect hydra lifecycle <head>"; return 1; }; _cw_condition="$2"; shift 2 ;;
            --timeout) [ $# -ge 2 ] || { cli_error wait invalid_input "--timeout requires seconds" "pass a non-negative integer"; return 1; }; _cw_timeout="$2"; shift 2 ;;
            --json) _cw_json=1; shift ;;
            *) cli_error wait invalid_input "unknown wait option '$1'" "run hydra wait <head> --json"; return 1 ;;
        esac
    done
    case "$_cw_timeout" in ''|*[!0-9]*) cli_error wait invalid_input "timeout must be a non-negative integer" "pass --timeout <seconds>"; return 1 ;; esac
    lifecycle_load_head "$_cw_branch" || { cli_error wait not_found "Head '$_cw_branch' is unavailable" "inspect with hydra list"; return 1; }
    _cw_instance="$LIFECYCLE_INSTANCE_ID"
    _cw_started="$(date +%s)"
    while :; do
        lifecycle_load_head "$_cw_branch" || return 1
        if [ "$LIFECYCLE_INSTANCE_ID" != "$_cw_instance" ]; then
            if [ "$_cw_json" -eq 1 ]; then
                json_error wait instance_changed "Current instance changed while waiting" "inspect with hydra lifecycle $_cw_branch"
            else
                echo "Error: current instance changed while waiting" >&2
            fi
            return 3
        fi
        if lifecycle_condition_met "$_cw_branch" "$_cw_condition"; then
            _cw_result=0
        else
            _cw_result=$?
        fi
        if [ "$_cw_result" -eq 0 ]; then
            _cw_elapsed=$(($(date +%s) - _cw_started))
            if [ "$_cw_json" -eq 1 ]; then
                json_success wait "{\"branch\":\"$(json_escape "$_cw_branch")\",\"instance_id\":\"$_cw_instance\",\"condition\":\"$(json_escape "$_cw_condition")\",\"elapsed_seconds\":$_cw_elapsed}"
            else
                echo "Satisfied: $_cw_branch $_cw_condition (instance $_cw_instance)"
            fi
            return 0
        fi
        [ "$_cw_result" -ne 2 ] || return 1
        _cw_elapsed=$(($(date +%s) - _cw_started))
        if [ "$_cw_elapsed" -ge "$_cw_timeout" ]; then
            if [ "$_cw_json" -eq 1 ]; then
                json_error wait timeout "Timed out waiting for $_cw_condition" "inspect with hydra lifecycle $_cw_branch"
            else
                echo "Timed out waiting for $_cw_branch $_cw_condition" >&2
            fi
            return 2
        fi
        sleep 1
    done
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

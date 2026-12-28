#!/bin/sh
# Outcome, adapter, notification and resume commands.

# hydra outcome, hydra notify and what adapters report are native
# (src/fleet/reports, src/fleet/events/notice.c).
cmd_outcome() {
    cmd_fleet_dispatch outcome "$@"
}
cmd_notify() {
    cmd_fleet_dispatch notify "$@"
}

cmd_adapter() {
    case "${1:-}" in
        safe-point|sessions|maintain-sessions|workflow-path|claude-hook|agent-output|agent-status) ;;
        *) cmd_fleet_dispatch adapter "$@" ;;
    esac
    _load_runtime_libs
    _load_lib operations
    case "$1" in
        safe-point) [ $# -eq 4 ] || return 1; _load_lib messages; messages_safe_point "$2" "$3" "$4" ;;
        # From hydra events retain: summarise a head's finished sessions.
        sessions) [ $# -eq 3 ] || return 1; _load_lib workflow_sessions; session_maintain_head "$2" "$3" ;;
        # From an observer's report: bound the activity logs of the project.
        maintain-sessions) _load_lib workflow_sessions; session_maintain_due "$(hydra_get_project_id 2>/dev/null)" ;;
        # From hydra pool: the file of a workflow, if this project trusts it.
        workflow-path) [ "${3:-}" != --json ] || export HYDRA_JSON_REQUESTED=1
            _load_lib workflow; _ca_file="$(workflow_resolve "${2:-}")" || { [ -z "$_ca_file" ] || printf '%s\n' "$_ca_file"; return 1; }
            workflow_require_trust "$_ca_file" && printf '%s\n' "$_ca_file" ;;
        claude-hook) shift; _load_lib agent_hooks; agent_hook_ingest "$@" ;;
        agent-output|agent-status) _load_lib agent_status; agent_status_ingest "$@" ;;
    esac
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

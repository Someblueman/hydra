#!/bin/sh
# Spawn session functions for Hydra
#
# Provides session spawning capabilities for single and bulk operations.

# Roll back a partially created spawn (session, durable state, worktree)
# Usage: spawn_rollback_session <session> <branch> <worktree_path>
spawn_rollback_session() {
    _session="$1"
    _branch="$2"
    _worktree_path="$3"

    if [ -n "$_branch" ] && command -v lifecycle_load_head >/dev/null 2>&1 && \
       lifecycle_load_head "$_branch" >/dev/null 2>&1; then
        if ! lifecycle_write_head_scalar "$_branch" desired-state stopped 2>/dev/null; then
            echo "Error: Failed to retire durable head; session and worktree preserved" >&2
            return 1
        fi
        lifecycle_set_observed "$_branch" failed hydra exact 2>/dev/null || true
        event_emit "$LIFECYCLE_PROJECT_ID" "$LIFECYCLE_HEAD_ID" "$LIFECYCLE_INSTANCE_ID" \
            lifecycle.spawn-failed hydra local '{}' >/dev/null 2>&1 || true
    fi

    if [ -n "$_session" ] && [ "$_session" != - ]; then
        kill_session "$_session" 2>/dev/null || true
        release_lock "$_session" 2>/dev/null || true
    fi
    if [ -n "$_worktree_path" ]; then
        # Force: this is abort of a spawn we just created.
        ! delete_worktree "$_worktree_path" "force" 2>/dev/null || spawn_drop_branch
    fi
    return 0
}

# After a failed spawn, removes the branch it made. Without that a second try
# would start from the commit of the first one, and a fix made meanwhile, say to
# the setup command, would never be used. A branch that was there before, or
# that has moved on, stays.
spawn_drop_branch() {
    [ -n "${spawn_new_branch:-}" ] || return 0
    git update-ref -d "refs/heads/$branch" "$spawn_new_branch" 2>/dev/null || true
    spawn_new_branch=""
}

# Confirm an allowlisted AI command exists on PATH
# Usage: ensure_ai_on_path <command>
# Returns: 0 if found, 1 if missing
ensure_ai_on_path() {
    _ai="$1"
    if ! profile_executable_path "$_ai" >/dev/null 2>&1; then
        echo "Error: AI command '$_ai' is not installed or not on PATH" >&2
        echo "Next: pass --no-agent to spawn a shell-only head, install '$_ai', or choose another with --profile" >&2
        echo "See README Quick Start for the five-minute no-agent tour." >&2
        return 1
    fi
    return 0
}

# Print a complete, non-mutating plan for one head.
# Usage: spawn_dry_run <branch> <layout> <profile> <group> <deps> <pr> <template> <task> [policy] [scopes] [terminal_mode]
spawn_dry_run() {
    _sdr_branch="$1"
    _sdr_layout="$2"
    _sdr_profile="$3"
    _sdr_group="${4:--}"
    _sdr_deps="${5:--}"
    _sdr_pr="${6:--}"
    _sdr_template="${7:--}"
    _sdr_task="${8:-}"
    _sdr_policy="${9:-declared-done}"
    _sdr_scopes="${10:-}"
    _sdr_terminal_mode="${11:-interactive}"
    _sdr_project="$(hydra_get_project_id 2>/dev/null)" || {
        echo "Error: project is not initialized" >&2
        echo "Next: hydra init --profile $_sdr_profile   or   hydra init --no-agent" >&2
        return 1
    }
    _sdr_head="$(hydra_new_id head "$_sdr_project|$_sdr_branch|dry-run")" || return 1
    _sdr_instance="$(hydra_new_id instance "$_sdr_head|dry-run")" || return 1
    _sdr_worktree="$(project_worktree_path "$_sdr_project" "$_sdr_head")" || return 1
    _sdr_head_dir="$(state_v2_head_dir "$_sdr_project" "$_sdr_head")" || return 1
    _sdr_task_file="$_sdr_head_dir/task"
    if [ "$_sdr_profile" != none ]; then
        _sdr_provider=""
        _sdr_task_arg=""
        [ -z "$_sdr_task" ] || _sdr_task_arg="$_sdr_task_file"
        [ "$(profile_field "$_sdr_profile" resume_mode)" != session-id ] || \
            _sdr_provider="$(profile_new_provider_id "$_sdr_profile" "$_sdr_instance")"
        # Report the same absolute executable the real launch will run.
        _sdr_executable="$(profile_executable_path "$_sdr_profile" 2>/dev/null || true)"
        _load_lib agent_hooks
        agent_hooks_probe "$_sdr_profile" "$_sdr_terminal_mode" "$_sdr_executable"
        _sdr_settings=""
        [ -z "$AGENT_HOOKS_VERSION" ] || _sdr_settings="$(agent_hooks_settings_file "$_sdr_head_dir" "$_sdr_instance")"
        _sdr_launch="$(profile_launch_command "$_sdr_profile" "$_sdr_task_arg" "$_sdr_provider" "$_sdr_executable" "$_sdr_settings")" || return 1
        _load_lib agent_status
        _sdr_launch="$(agent_status_command "$_sdr_profile" "$_sdr_terminal_mode" "$_sdr_launch" "$_sdr_head_dir" "$_sdr_instance")"
    else
        _sdr_launch="(plain shell; no agent)"
    fi

    echo "Hydra spawn plan (no changes will be made)"
    echo "  project_id: $_sdr_project"
    echo "  head_id: $_sdr_head"
    echo "  instance_id: $_sdr_instance"
    echo "  branch: $_sdr_branch"
    echo "  worktree: $_sdr_worktree"
    if git_branch_exists "$_sdr_branch"; then
        echo "  git: git worktree add -- <worktree> $_sdr_branch"
    else
        echo "  git: git worktree add -b $_sdr_branch -- <worktree>"
    fi
    echo "  layout: $_sdr_layout"
    echo "  terminal_mode: $_sdr_terminal_mode"
    echo "  profile: $_sdr_profile"
    echo "  launch: $_sdr_launch"
    echo "  group: ${_sdr_group:--}"
    echo "  dependencies: ${_sdr_deps:--}"
    echo "  pr: ${_sdr_pr:--}"
    echo "  template: ${_sdr_template:--}"
    echo "  task_bytes: $(printf '%s' "$_sdr_task" | LC_ALL=C wc -c | tr -d ' ') (content redacted)"
    echo "  completion_policy: $_sdr_policy"
    if [ -n "$_sdr_scopes" ]; then
        echo "  scopes:"
        printf '%s\n' "$_sdr_scopes" | sed 's/^/    - /'
    else
        echo "  scopes: (none)"
    fi
    _sdr_config="$(project_repo_config 2>/dev/null || true)"
    if [ -f "$_sdr_config" ]; then
        if project_is_trusted; then
            echo "  setup commands (trusted):"
            _sdr_setup="$(parse_setup_commands "$_sdr_config")"
            if [ -n "$_sdr_setup" ]; then
                printf '%s\n' "$_sdr_setup" | sed 's/^/    - /'
            else
                echo "    (none)"
            fi
        else
            echo "  setup commands: blocked (repository config is not trusted or changed)"
        fi
    else
        echo "  setup commands: (none)"
    fi
    echo "  state: create head and instance, then emit lifecycle.started"
}

# Helper function to spawn a single session
# Usage: spawn_single <branch> <layout> [profile] [group] [deps] [pr_number] [template] [task] [completion_policy] [scopes] [terminal_mode]
# Returns: Session name on stdout, 1 on failure
spawn_single() {
    branch="$1"
    layout="${2:-default}"
    ai_tool="${3:-}"
    group="${4:-}"
    deps="${5:-}"
    pr_number="${6:-}"
    template="${7:-}"
    task="${8:-}"
    completion_policy="${9:-declared-done}"
    scopes="${10:-}"
    terminal_mode="${11:-interactive}"

    case "$terminal_mode" in interactive|headless) ;; *) echo "Error: invalid terminal mode '$terminal_mode'" >&2; return 1 ;; esac

    # Wait for dependencies if specified
    if [ -n "$deps" ] && [ "$deps" != "-" ]; then
        _load_lib deps
        echo "Waiting for dependencies: $deps" >&2
        if ! wait_for_deps "$deps"; then
            echo "Error: Dependency wait failed or timed out" >&2
            return 1
        fi
        echo "Dependencies complete, proceeding with spawn" >&2
    fi

    # Best-effort cleanup of stale session-name locks
    clean_stale_locks >/dev/null 2>&1 || true

    # Interactive heads require tmux; headless heads deliberately do not.
    if [ "$terminal_mode" = interactive ] && ! check_tmux_version; then
        return 1
    fi

    repo_root="$(get_repo_root)" || return 1
    project_id="$(hydra_get_project_id 2>/dev/null || true)"
    if [ -z "$project_id" ]; then
        project_id="$(hydra_ensure_project_id)" || return 1
    fi
    project_activate_state_v2 "$project_id" || return 1
    if state_v2_find_head_by_branch "$project_id" "$branch" >/dev/null 2>&1; then
        echo "Error: durable head state already exists for '$branch'" >&2
        echo "Next: use 'hydra resume $branch' to create a new instance" >&2
        return 1
    fi
    head_id="$(hydra_new_id head "$project_id|$branch")" || return 1
    instance_id="$(hydra_new_id instance "$head_id|$branch")" || return 1
    worktree_path="$(project_worktree_path "$project_id" "$head_id")" || return 1
    # Set only by a plan run's spawn step (command.c in src/fleet/steps); the setup
    # commands, hooks and agent of this head must not inherit it.
    spawn_bound_base="${HYDRA_WORKFLOW_SPAWN_BASE:-}"
    unset HYDRA_WORKFLOW_SPAWN_BASE
    base_ref="$(git rev-parse --verify "${spawn_bound_base:-HEAD}^{commit}" 2>/dev/null)" || {
        [ -z "$spawn_bound_base" ] || echo "Error: the approved commit $spawn_bound_base is not in this repository" >&2
        return 1
    }
    spawn_timestamp="$(date +%s)"
    provider_session_id=""
    if [ "$ai_tool" != none ] && [ "$(profile_field "$ai_tool" resume_mode)" = session-id ]; then
        provider_session_id="$(profile_new_provider_id "$ai_tool" "$instance_id")" || return 1
    fi
    planned_head_dir="$(state_v2_head_dir "$project_id" "$head_id")" || return 1
    planned_task_file="$planned_head_dir/task"
    launch_command="" launch_settings=""
    if [ "$ai_tool" != none ]; then
        planned_task_arg=""
        [ -z "$task" ] || planned_task_arg="$planned_task_file"
        # Launch the executable `hydra agent list` resolved, by absolute path,
        # so a login shell's PATH cannot substitute a different binary.
        launch_executable="$(profile_executable_path "$ai_tool" 2>/dev/null)" || {
            echo "Error: AI command '$ai_tool' is not installed or not on PATH" >&2
            echo "Next: pass --no-agent to spawn a shell-only head, install '$ai_tool', or choose another with --profile" >&2
            return 1
        }
        _load_lib agent_hooks
        agent_hooks_probe "$ai_tool" "$terminal_mode" "$launch_executable"
        [ -z "$AGENT_HOOKS_VERSION" ] || launch_settings="$(agent_hooks_settings_file "$planned_head_dir" "$instance_id")"
        launch_command="$(profile_launch_command "$ai_tool" "$planned_task_arg" "$provider_session_id" "$launch_executable" "$launch_settings")" || return 1
        _load_lib agent_status
        launch_command="$(agent_status_command "$ai_tool" "$terminal_mode" "$launch_command" "$planned_head_dir" "$instance_id")"
    fi

    existing_session="$(get_session_for_branch "$branch" 2>/dev/null || true)"
    if [ -n "$existing_session" ] && { [ "$(get_terminal_mode_for_branch "$branch" 2>/dev/null || echo interactive)" = headless ] || tmux_session_exists "$existing_session"; }; then
        echo "Error: Branch '$branch' already has an active session '$existing_session'" >&2
        echo "Use 'hydra switch' to switch to it" >&2
        return 1
    fi

    _load_libs admission admission_runtime
    admission_head "$instance_id" "$project_id" "$ai_tool" spawn_admitted
}

# Continues spawn_single under its receiving-host reservation.
spawn_admitted() {
    project_worktree_lock="worktree_project_${project_id}"
    # Held while another head of the project gets its worktree and runs its setup
    # commands, which can take minutes.
    if ! acquire_lock "$project_worktree_lock" "spawn worktree creation" "${HYDRA_LOCK_RETRIES:-5}"; then
        echo "Waiting for another head of this project to be set up..." >&2
        acquire_lock "$project_worktree_lock" "spawn worktree creation" "${HYDRA_WORKTREE_LOCK_TRIES:-12000}" || {
            echo "Error: another process is still changing this project's worktrees; '$branch' was not started" >&2
            echo "Next: try again when it is done" >&2
            return 1
        }
    fi
    if state_v2_find_head_by_branch "$project_id" "$branch" >/dev/null 2>&1; then
        echo "Error: head '$branch' was created while waiting for admission; use hydra resume" >&2
        release_lock "$project_worktree_lock"
        return 1
    fi
    echo "Creating worktree for branch '$branch'..." >&2
    if [ -n "$spawn_bound_base" ] && git_branch_exists "$branch"; then
        echo "Error: branch '$branch' appeared after the plan was approved; the plan creates it from its approved commit" >&2
        release_lock "$project_worktree_lock"
        return 1
    fi
    spawn_had_branch=0
    ! git show-ref --verify --quiet "refs/heads/$branch" || spawn_had_branch=1
    if ! create_worktree "$branch" "$worktree_path" "$base_ref"; then
        release_lock "$project_worktree_lock"
        return 1
    fi
    spawn_tip="$(git -C "$worktree_path" rev-parse HEAD)"
    spawn_new_branch=""
    [ "$spawn_had_branch" -eq 1 ] || spawn_new_branch="$spawn_tip"
    # A branch that existed can be behind the checkout: its own changes are
    # those since it left this line, not what others added here since.
    base_ref="$(git merge-base "$base_ref" "$spawn_tip" 2>/dev/null || printf '%s\n' "$base_ref")"

    # Run environment setup commands (blocking, before session creation)
    # Read by admission_head after this callback returns.
    # shellcheck disable=SC2034
    HEAD_ADMISSION_EFFECTS=1
    if ! run_setup_commands "$worktree_path" "$repo_root"; then
        echo "Error: Environment setup failed" >&2
        if [ -z "${HYDRA_SETUP_CONTINUE:-}" ]; then
            # Clean up worktree and abort. The setup has ended and no agent
            # started, so the place in the host's limit is free again.
            # shellcheck disable=SC2034
            HEAD_ADMISSION_EFFECTS=0
            ! delete_worktree "$worktree_path" force || spawn_drop_branch
            release_lock "$project_worktree_lock"
            return 1
        fi
        echo "Warning: Continuing despite setup failure (HYDRA_SETUP_CONTINUE set)" >&2
    fi

    # Generate a tmux session name only for interactive heads.  The durable
    # sentinel keeps the legacy scalar shape while terminal-mode identifies
    # that no terminal was requested.
    if [ "$terminal_mode" = headless ]; then
        session=-
    else
        session="$(generate_session_name "$branch")"
    fi

    # Run pre-spawn hook (best-effort)
    run_hook pre-spawn "$worktree_path" "$repo_root" "" "$branch"

    # Commit durable identity and task before any agent process sees the task.
    # The interactive terminal is created afterwards by spawn_start_session so
    # its first pane can start from the committed head record.
    committed_head="$(state_v2_create_head "$project_id" "$branch" "$session" "$ai_tool" \
        "${group:--}" "$spawn_timestamp" "${deps:--}" "${pr_number:--}" "$repo_root" \
        "$head_id" "$instance_id" "$worktree_path" "$task" "$base_ref" "$provider_session_id" \
        "$scopes" "$completion_policy" "$terminal_mode")" || {
        echo "Error: Failed to commit durable head state" >&2
        # shellcheck disable=SC2034
        HEAD_ADMISSION_EFFECTS=0
        spawn_rollback_session "$session" "$branch" "$worktree_path"
        release_lock "$project_worktree_lock"
        return 1
    }
    release_lock "$project_worktree_lock"
    head_id="$committed_head"
    head_dir="$(state_v2_head_dir "$project_id" "$head_id")" || return 1
    if ! state_v2_write_scalar "$head_dir/instances/$instance_id/admission-id" "$HEAD_ADMISSION_ID"; then
        echo "Error: could not record the admission of '$branch'; the head was removed again" >&2
        spawn_rollback_session "$session" "$branch" "$worktree_path"
        return 1
    fi
    if ! spawn_start_session; then
        echo "Error: could not start head '$branch'; it was removed again" >&2
        spawn_rollback_session "$session" "$branch" "$worktree_path"
        return 1
    fi

    echo "$session"
    return 0
}

# Finish the current spawn after its durable identity is committed and its
# project lock is released. Consumes spawn_single's command-scoped variables;
# the caller owns rollback so every failure follows the same retirement order.
spawn_start_session() {
    provenance_capture_head "$branch" || return 1
    provenance_capture_instance "$branch" || return 1

    if [ "$terminal_mode" = headless ]; then
        event_emit "$project_id" "$head_id" "$instance_id" lifecycle.started hydra local \
            "{\"profile\":\"$(json_escape "$ai_tool")\",\"terminal_mode\":\"headless\"}" >/dev/null || return 1
        # A no-agent head is ready for `hydra exec`.  Profiles that provide a
        # launch command run without a pane and retain their durable identity.
        if [ "$ai_tool" != none ]; then
            hydra_private_mkdir "$head_dir/logs" || return 1
            hydra_private_touch "$head_dir/logs/$instance_id.log" || return 1
            (
                export HYDRA_PROJECT_ID="$project_id" HYDRA_HEAD_ID="$head_id" \
                    HYDRA_INSTANCE_ID="$instance_id" HYDRA_BRANCH="$branch" \
                    HYDRA_WORKTREE="$worktree_path" HYDRA_STATE_DIR="$head_dir" \
                    HYDRA_TASK_FILE="$head_dir/task"
                cd "$worktree_path" || exit 1
                sh -c "$launch_command" >"$head_dir/logs/$instance_id.log" 2>&1
            ) &
            _headless_pid=$!
            state_v2_write_scalar "$head_dir/instances/$instance_id/pid" "$_headless_pid" || return 1
            lifecycle_set_observed "$branch" running hydra exact || return 1
        else
            # Workspace-only heads have no worker owner; do not infer liveness
            # from the existence of their worktree.
            lifecycle_set_observed "$branch" idle hydra exact || return 1
        fi
        run_hook post-spawn "$worktree_path" "$repo_root" "" "$branch"
        return 0
    fi

    # Configured startup commands and YAML pane commands are typed keys, so an
    # agent must follow them the same way. Otherwise the launcher starts it
    # directly and nothing is typed into the shell.
    typed_launch=0
    if [ -n "$launch_command" ]; then
        if [ -n "$template" ] && [ -z "${HYDRA_DISABLE_YAML:-}" ]; then
            typed_launch=1
        elif [ -z "${HYDRA_DISABLE_YAML:-}" ] && yaml_cfg="$(locate_yaml_config "$worktree_path" "$repo_root" 2>/dev/null || true)" && [ -n "$yaml_cfg" ]; then
            # A config without windows, panes, or startup entries leaves the
            # launcher pane in place, so the agent can still start cleanly.
            [ -z "$(yaml_config_records "$yaml_cfg" 2>/dev/null)" ] || typed_launch=1
        elif has_startup_commands "$worktree_path" "$repo_root"; then
            typed_launch=1
        fi
    fi
    launcher_agent=""
    if [ -n "$launch_command" ] && [ "$typed_launch" -eq 0 ]; then
        launcher_agent="$(agent_status_launcher_line "$ai_tool" "$terminal_mode" "$project_id" "$head_id" "$instance_id"; printf '%s' "$launch_command")"
    fi

    # The head environment reaches the session and every pane without being
    # typed: the session environment plus a launcher that exports it, prints a
    # short banner, runs the agent, and then execs the interactive shell.
    echo "Creating tmux session '$session'..." >&2
    [ -z "$launch_settings" ] || agent_hooks_write "$project_id" "$head_id" "$head_dir" "$instance_id" || return 1
    if [ "$ai_tool" != none ] && [ "$(agent_status_source "$ai_tool" "$terminal_mode")" = plugin ]; then
        agent_status_write_plugin "$project_id" "$head_id" "$head_dir" "$instance_id" || return 1
    fi
    launcher="$head_dir/instances/$instance_id/launcher"
    if ! create_head_session "$session" "$launcher" "$launcher_agent" "$project_id" "$head_id" \
        "$instance_id" "$branch" "$worktree_path" "$head_dir" "$ai_tool" "$repo_root"; then
        return 1
    fi
    release_lock "$session" 2>/dev/null || true
    event_emit "$project_id" "$head_id" "$instance_id" lifecycle.started hydra local \
        "{\"profile\":\"$(json_escape "$ai_tool")\"}" >/dev/null || {
        echo "Error: Failed to record lifecycle event" >&2
        return 1
    }

    # Apply YAML config if present; otherwise custom/built-in layout
    # If template specified, use it as base config (merged with session config)
    if [ -n "$template" ] && [ -z "${HYDRA_DISABLE_YAML:-}" ]; then
        _load_lib template
        merged_cfg="$(apply_template "$template" "$worktree_path" "$repo_root" "$branch" "$session")" || return 1
        if [ -n "$merged_cfg" ] && [ -f "$merged_cfg" ]; then
            # Windows the configuration describes replace the layout.
            yaml_config_records "$merged_cfg" | grep -q '^WIN' ||
                apply_custom_layout_or_default "$layout" "$session" "$worktree_path" "$repo_root"
            if ! apply_yaml_config "$merged_cfg" "$session" "$worktree_path" "$repo_root" user-template "$ai_tool"; then
                rm -f "$merged_cfg"
                return 1
            fi
            rm -f "$merged_cfg"
        fi
    elif [ -z "${HYDRA_DISABLE_YAML:-}" ] && cfgpath="$(locate_yaml_config "$worktree_path" "$repo_root" 2>/dev/null || true)" && [ -n "$cfgpath" ]; then
        apply_yaml_config "$cfgpath" "$session" "$worktree_path" "$repo_root" repository "$ai_tool" || return 1
    else
        apply_custom_layout_or_default "$layout" "$session" "$worktree_path" "$repo_root"
        # Send optional startup commands
        run_startup_commands "$session" "$worktree_path" "$repo_root"
    fi

    # Start AI tool unless explicitly skipped (e.g., demos/CI)
    if [ "$ai_tool" != none ]; then
        echo "Starting $ai_tool in session '$session'..." >&2
        if [ "$typed_launch" -eq 1 ]; then
            agent_status_attach "$session" "$ai_tool" "$terminal_mode" "$project_id" "$head_id" "$instance_id"
            send_keys_to_session "$session" "$launch_command" || return 1
        fi
    fi

    lifecycle_set_observed "$branch" running hydra exact || return 1

    # Run post-spawn hook (best-effort)
    run_hook post-spawn "$worktree_path" "$repo_root" "$session" "$branch"

    return 0
}

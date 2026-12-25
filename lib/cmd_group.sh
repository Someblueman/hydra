#!/bin/sh

cmd_group_create() {
    if [ $# -lt 2 ]; then
        echo "Error: Group name and at least one branch required" >&2
        echo "Usage: hydra group create <group-name> <branch> [branch...]" >&2
        return 1
    fi

    group_name="$1"
    shift

    group_name_valid "$group_name" || return 1

    succeeded=0
    failed=0

    for branch in "$@"; do
        session="$(get_session_for_branch "$branch" 2>/dev/null || true)"
        if [ -z "$session" ]; then
            echo "Warning: No session found for branch '$branch', skipping" >&2
            failed=$((failed + 1))
            continue
        fi

        if set_group "$branch" "$group_name"; then
            echo "Added '$branch' to group '$group_name'"
            succeeded=$((succeeded + 1))
        else
            echo "Error: Failed to add '$branch' to group" >&2
            failed=$((failed + 1))
        fi
    done

    echo ""
    echo "Group '$group_name': $succeeded added, $failed skipped"

    if [ "$succeeded" -eq 0 ]; then
        return 1
    fi
    return 0
}

cmd_group_wait() {
    # Wait for all sessions in a group to be killed/completed
    group_name=""
    timeout_seconds=3600
    poll_interval=5
    _group_wait_usage="run hydra group wait <group-name> [-t <timeout>] [-p <poll>]"

    while [ $# -gt 0 ]; do
        case "$1" in
            -t|--timeout|-p|--poll)
                case "${2:-}" in
                    ''|*[!0-9]*)
                        cli_error "group wait" invalid_input "$1 requires a whole number of seconds" "$_group_wait_usage"
                        return 1
                        ;;
                esac
                case "$1" in -t|--timeout) timeout_seconds="$2" ;; *) poll_interval="$2" ;; esac
                shift 2
                ;;
            -*)
                cli_error "group wait" invalid_input "Unknown option '$1'" "$_group_wait_usage"
                return 1
                ;;
            *)
                if [ -z "$group_name" ]; then
                    group_name="$1"
                else
                    cli_error "group wait" invalid_input "Unexpected argument '$1'" "$_group_wait_usage"
                    return 1
                fi
                shift
                ;;
        esac
    done

    if [ -z "$group_name" ]; then
        echo "Error: Group name required" >&2
        echo "Usage: hydra group wait <group-name> [-t <timeout>] [-p <poll>]" >&2
        return 1
    fi

    mappings="$(state_list_heads_for_group "$group_name")"
    if [ -z "$mappings" ]; then
        echo "No sessions found in group '$group_name'"
        return 0
    fi

    total="$(printf '%s\n' "$mappings" | wc -l | tr -d ' ')"
    echo "Waiting for $total session(s) in group '$group_name' to complete..."
    echo "Timeout: ${timeout_seconds}s, Poll interval: ${poll_interval}s"

    start_time="$(date +%s)"

    while true; do
        now="$(date +%s)"
        elapsed=$((now - start_time))

        if [ "$elapsed" -ge "$timeout_seconds" ]; then
            echo ""
            echo "Error: Timeout after ${elapsed}s" >&2
            return 1
        fi

        active=0
        pending=""
        # Re-read mappings in case sessions were killed
        mappings="$(state_list_heads_for_group "$group_name")"

        # Cache tmux sessions once per poll iteration (perf: avoid N
        # subprocess calls). Headless heads have no terminal to probe.
        _cached_tmux_sessions=""
        if state_has_interactive_heads 2>/dev/null && command -v tmux >/dev/null 2>&1; then
            _cached_tmux_sessions="$(tmux list-sessions -F '#{session_name}' 2>/dev/null || true)"
        fi
        _session_exists_cached() {
            echo "$_cached_tmux_sessions" | grep -qx "$1" 2>/dev/null
        }

        if [ -n "$mappings" ]; then
            # Use a temp file to avoid subshell variable scope issues
            tmp_active="${HYDRA_HOME}/tmp_wait_$$"
            (umask 077; : > "$tmp_active")

            printf '%s\n' "$mappings" | while IFS=' ' read -r branch session _rest; do
                if [ "$(get_terminal_mode_for_branch "$branch" 2>/dev/null || echo interactive)" = headless ] || [ "$session" = - ]; then
                    _group_head_dir="$(_state_head_dir "$branch" 2>/dev/null || true)"
                    _group_instance="$(sed -n '1p' "$_group_head_dir/current-instance" 2>/dev/null || true)"
                    _group_observed="$(sed -n '1p' "$_group_head_dir/instances/$_group_instance/observed-status" 2>/dev/null || true)"
                    case "$_group_observed" in
                        idle|exited|failed|unavailable) continue ;;
                        *) echo "$branch" >> "$tmp_active"; continue ;;
                    esac
                fi
                if _session_exists_cached "$session"; then
                    echo "$branch" >> "$tmp_active"
                fi
            done

            if [ -f "$tmp_active" ] && [ -s "$tmp_active" ]; then
                active="$(wc -l < "$tmp_active" | tr -d ' ')"
                pending="$(tr '\n' ',' < "$tmp_active" | sed 's/,$//')"
            fi
            rm -f "$tmp_active" 2>/dev/null
        fi

        if [ "$active" -eq 0 ]; then
            echo ""
            echo "All sessions in group '$group_name' have completed!"
            return 0
        fi

        printf "\r[%ds] Waiting for %d session(s): %s...    " "$elapsed" "$active" "$pending"

        sleep "$poll_interval"
    done
}

cmd_group_status() {
    group_name=""
    json_output=""

    while [ $# -gt 0 ]; do
        case "$1" in
            -j|--json)
                json_output="1"
                shift
                ;;
            -*)
                cli_error "group status" invalid_input "Unknown option '$1'" "run hydra group status <name> --json"
                return 1
                ;;
            *)
                if [ -z "$group_name" ]; then
                    group_name="$1"
                else
                    cli_error "group status" invalid_input "Unexpected argument '$1'" "run hydra group status <name> --json"
                    return 1
                fi
                shift
                ;;
        esac
    done

    if [ -z "$group_name" ]; then
        cli_error "group status" invalid_input "Group name required" "run hydra group status <name> --json"
        return 1
    fi

    mappings="$(state_list_heads_for_group "$group_name")"

    if [ -z "$mappings" ]; then
        if [ -n "$json_output" ]; then
            printf '{"schema_version":1,"ok":true,"command":"group status","data":{"group":"%s","sessions":[],"total":0,"active":0,"dead":0}}\n' \
                "$(json_escape "$group_name")"
        else
            echo "No sessions found in group '$group_name'"
        fi
        return 0
    fi

    # Count stats
    total="$(printf '%s\n' "$mappings" | wc -l | tr -d ' ')"
    active=0
    dead=0

    # Build session info using temp file to avoid subshell issues
    tmp_sessions="${HYDRA_HOME}/tmp_status_$$"
    (umask 077; : > "$tmp_sessions")

    printf '%s\n' "$mappings" | while IFS=' ' read -r branch session ai _group timestamp deps pr; do
        _group_mode="$(get_terminal_mode_for_branch "$branch" 2>/dev/null || echo interactive)"
        if [ "$_group_mode" = headless ] || [ "$session" = - ] || tmux_session_exists "$session"; then
            status="active"
        else
            status="dead"
        fi

        duration_secs=0
        if [ -n "$timestamp" ] && [ "$timestamp" != "-" ]; then
            now="$(date +%s)"
            duration_secs=$((now - timestamp))
        fi

        echo "$branch|$session|$_group_mode|$status|${ai:-"-"}|$duration_secs|${deps:-"-"}|${pr:-"-"}" >> "$tmp_sessions"
    done

    if [ -n "$json_output" ]; then
        printf '{"schema_version":1,"ok":true,"command":"group status","data":{"group":"%s","sessions":[' "$(json_escape "$group_name")"
        first=1
        while IFS='|' read -r branch session group_mode status ai duration_secs deps pr; do
            [ "$first" -eq 1 ] && first=0 || printf ','

            pr_json="null"
            [ -n "$pr" ] && [ "$pr" != "-" ] && pr_json="$pr"

            printf '{"branch": "%s", "session": "%s", "terminal_mode": "%s", "status": "%s", "ai": %s, "duration_seconds": %s, "deps": %s, "pr": %s}' \
                "$(json_escape "$branch")" \
                "$(json_escape "$session")" \
                "$(json_escape "$group_mode")" \
                "$status" \
                "$(json_field_or_null "$ai")" \
                "$duration_secs" \
                "$(json_field_or_null "$deps")" \
                "$pr_json"

            case "$status" in
                active) active=$((active + 1)) ;;
                dead) dead=$((dead + 1)) ;;
            esac
        done < "$tmp_sessions"
        printf '],"total":%d,"active":%d,"dead":%d}}\n' "$total" "$active" "$dead"
    else
        echo "Group Status: $group_name"
        echo "=========================="
        echo ""

        while IFS='|' read -r branch session group_mode status ai duration_secs deps pr; do
            case "$status" in
                active)
                    status_str="[OK]"
                    active=$((active + 1))
                    ;;
                dead)
                    status_str="[DEAD]"
                    dead=$((dead + 1))
                    ;;
            esac

            duration_str=""
            if [ "$duration_secs" -gt 0 ]; then
                duration_str="$(format_duration "$duration_secs")"
            fi

            info=""
            [ -n "$duration_str" ] && info="($duration_str)"
            [ -n "$ai" ] && [ "$ai" != "-" ] && info="$info [ai: $ai]"
            [ -n "$deps" ] && [ "$deps" != "-" ] && info="$info [deps: $deps]"
            [ -n "$pr" ] && [ "$pr" != "-" ] && info="$info [PR #$pr]"

            printf "  %-6s %s -> %s [%s] %s\n" "$status_str" "$branch" "$session" "$group_mode" "$info"
        done < "$tmp_sessions"

        echo ""
        echo "Summary: $total total, $active active, $dead dead"
    fi

    rm -f "$tmp_sessions" 2>/dev/null
}

cmd_group() {
    # Check for subcommand pattern first
    case "${1:-}" in
        create)
            shift
            cmd_group_create "$@"
            return $?
            ;;
        wait)
            shift
            cmd_group_wait "$@"
            return $?
            ;;
        status)
            shift
            cmd_group_status "$@"
            return $?
            ;;
    esac

    # Original logic: Assign or show group for a branch
    if [ $# -lt 1 ]; then
        echo "Error: Branch name or subcommand required" >&2
        echo "Usage: hydra group <branch> [<group-name>]" >&2
        echo "       hydra group <branch> --clear" >&2
        echo "       hydra group create <name> <branch> [branch...]" >&2
        echo "       hydra group wait <name> [-t <timeout>]" >&2
        echo "       hydra group status <name> [--json]" >&2
        return 1
    fi

    branch="$1"
    shift

    session="$(get_session_for_branch "$branch" 2>/dev/null || true)"
    if [ -z "$session" ]; then
        echo "Error: No session found for branch '$branch'" >&2
        return 1
    fi

    if [ $# -eq 0 ]; then
        current_group="$(get_group_for_branch "$branch" 2>/dev/null || true)"
        if [ -n "$current_group" ]; then
            echo "Group for '$branch': $current_group"
        else
            echo "No group assigned to '$branch'"
        fi
        return 0
    fi

    if [ "$1" = "--clear" ]; then
        if set_group "$branch" ""; then
            echo "Cleared group for '$branch'"
        else
            echo "Error: Failed to clear group" >&2
            return 1
        fi
        return 0
    fi

    new_group="$1"
    if set_group "$branch" "$new_group"; then
        echo "Set group for '$branch' to '$new_group'"
    else
        echo "Error: Failed to set group" >&2
        return 1
    fi
}

#!/bin/sh
# Hydra bulk spawn operations

# Ask before a large batch, and reset the counts of the loop that follows.
# Usage: spawn_bulk_start <count>
spawn_bulk_start() {
    total_count="$1"
    succeeded=0
    failed=0
    created_branches=""
    [ "$total_count" -le 3 ] || confirm "Are you sure you want to spawn $total_count sessions?" || {
        echo "Aborted" >&2
        return 1
    }
}

# Create one head of the batch. After a failed one, ask whether to go on or to
# remove the heads created so far; returns 1 once they are removed.
# Usage: spawn_bulk_one <number> <ai_tool> [message suffix]
spawn_bulk_one() {
    branch_name="$base_branch-$1"
    echo ""
    echo "[$1/$total_count] Creating head '$branch_name'${3:-}..."
    if session="$(spawn_single "$branch_name" "$layout" "$2" "$group")"; then
        succeeded=$((succeeded + 1))
        created_branches="${created_branches:+$created_branches }$branch_name"
        echo "[$1/$total_count] Successfully created session: $session"
        return 0
    fi
    failed=$((failed + 1))
    echo "[$1/$total_count] Failed to create head '$branch_name'" >&2
    if [ "$1" -ge "$total_count" ] || confirm "Continue with remaining heads?"; then return 0; fi
    echo "Rolling back created heads..."
    for b in $created_branches; do
        echo "Removing $b..."
        fleet_native kill --force "$b" >/dev/null 2>&1 || true
    done
    return 1
}

# Report the counts of the calling loop. Fails when a head failed.
spawn_bulk_finish() {
    echo ""
    echo "Bulk spawn complete:"
    echo "  Succeeded: $succeeded"
    echo "  Failed: $failed"

    # Switch to first created session if in terminal
    if [ -t 0 ] && [ -t 1 ] && [ "$succeeded" -gt 0 ]; then
        first_branch="$(echo "$created_branches" | cut -d' ' -f1)"
        first_session="$(get_session_for_branch "$first_branch" 2>/dev/null || true)"
        if [ -n "$first_session" ]; then
            echo ""
            echo "Switching to first session '$first_session'..."
            switch_to_session "$first_session"
        fi
    fi

    [ "$failed" -eq 0 ]
}

# Spawn multiple sessions with same AI tool
# Usage: spawn_bulk <base_branch> <count> <layout> [ai_tool] [group]
spawn_bulk() {
    base_branch="$1"
    count="$2"
    layout="${3:-default}"
    ai_tool="${4:-}"
    group="${5:-}"

    spawn_bulk_start "$count" || return 1
    echo "Spawning $count sessions based on '$base_branch'..."

    i=1
    while [ "$i" -le "$count" ]; do
        spawn_bulk_one "$i" "$ai_tool" || return 1
        i=$((i + 1))
    done

    spawn_bulk_finish
}

# Spawn sessions with mixed AI agents
# Usage: spawn_bulk_mixed <base_branch> <agents_spec> <layout> [group]
# agents_spec format: "claude:2,aider:1,codex:1"
spawn_bulk_mixed() {
    base_branch="$1"
    agents_spec="$2"
    layout="${3:-default}"
    group="${4:-}"

    echo "Parsing agents specification: $agents_spec"

    agent_total=0

    # Process each agent:count pair
    while [ -n "$agents_spec" ]; do
        pair="${agents_spec%%,*}"

        if [ "$pair" = "$agents_spec" ]; then
            agents_spec=""
        else
            agents_spec="${agents_spec#*,}"
        fi

        case "$pair" in
            *:*)
                agent="${pair%%:*}"
                agent_count="${pair#*:}"
                ;;
            *)
                echo "Error: Invalid agent specification: $pair" >&2
                return 1
                ;;
        esac

        if [ -z "$agent" ] || [ -z "$agent_count" ]; then
            echo "Error: Invalid agent specification: $pair" >&2
            return 1
        fi

        if ! echo "$agent_count" | grep -q '^[0-9]\+$' || [ "$agent_count" -lt 1 ]; then
            echo "Error: Invalid count for $agent: $agent_count" >&2
            return 1
        fi

        if ! validate_ai_command "$agent"; then
            return 1
        fi
        if [ -z "${HYDRA_SKIP_AI:-}" ] && ! ensure_ai_on_path "$agent"; then
            return 1
        fi

        agent_total=$((agent_total + agent_count))
    done

    spawn_bulk_start "$agent_total" || return 1
    echo "Spawning $total_count sessions with mixed agents..."

    session_num=1
    # Every pair was checked above.
    for pair in $(printf '%s' "$2" | tr , ' '); do
        agent="${pair%%:*}"
        agent_count="${pair#*:}"

        echo ""
        echo "Creating $agent_count session(s) with $agent..."

        i=1
        while [ "$i" -le "$agent_count" ]; do
            spawn_bulk_one "$session_num" "$agent" " with $agent" || return 1
            i=$((i + 1))
            session_num=$((session_num + 1))
        done
    done

    spawn_bulk_finish
}

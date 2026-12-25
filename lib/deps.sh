#!/bin/sh
# Dependency management functions for Hydra

# =============================================================================
# Dependency Validation
# =============================================================================

# Validate a dependency specification
# Usage: validate_deps_spec <deps_spec>
# deps_spec: comma-separated branch[:condition] entries. A bare branch requires
# its explicit completion policy; examples: api:outcome=done,lint:observed=exited.
# Returns: 0 if valid, 1 if invalid (prints error)
validate_deps_spec() {
    deps_spec="$1"

    if [ -z "$deps_spec" ]; then
        echo "Error: Empty dependency specification" >&2
        return 1
    fi

    # Conditions are restricted lifecycle evidence selectors, never shell input.
    case "$deps_spec" in
        *[!a-zA-Z0-9_/,.=:-]*)
            echo "Error: Invalid characters in dependency specification" >&2
            return 1
            ;;
    esac

    # Check each dependency branch exists (warning only, not error)
    remaining="$deps_spec"
    while [ -n "$remaining" ]; do
        dep="${remaining%%,*}"
        if [ "$dep" = "$remaining" ]; then
            remaining=""
        else
            remaining="${remaining#*,}"
        fi

        if [ -z "$dep" ]; then
            echo "Error: Empty dependency in specification" >&2
            return 1
        fi

        dep_branch="${dep%%:*}"
        dep_condition=complete
        [ "$dep_branch" = "$dep" ] || dep_condition="${dep#*:}"
        case "$dep_condition" in
            complete|outcome=done|outcome=failed|outcome=blocked|outcome=terminal|observed=exited|observed=failed|liveness=stopped) ;;
            *) echo "Error: Unsupported dependency evidence '$dep_condition'" >&2; return 1 ;;
        esac
        if ! state_v2_find_head_by_branch "$(hydra_get_project_id 2>/dev/null || true)" "$dep_branch" >/dev/null 2>&1; then
            echo "Warning: Dependency '$dep_branch' has no durable head state" >&2
        fi
    done

    return 0
}

# Module-level visited tracker for circular dependency detection
_DEPS_VISITED=""

# Helper for circular dependency checking (module scope)
# Usage: _check_circular_helper <deps_spec>
# Uses module-level _DEPS_VISITED variable
# Returns: 0 if no cycle, 1 if cycle detected
_check_circular_helper() {
    current_deps="$1"

    remaining="$current_deps"
    while [ -n "$remaining" ]; do
        dep="${remaining%%,*}"
        if [ "$dep" = "$remaining" ]; then
            remaining=""
        else
            remaining="${remaining#*,}"
        fi

        [ -z "$dep" ] && continue
        dep="${dep%%:*}"

        case "$_DEPS_VISITED" in
            *",$dep,"*)
                echo "Error: Circular dependency detected: '$dep' already in chain" >&2
                return 1
                ;;
        esac

        _DEPS_VISITED="${_DEPS_VISITED}${dep},"

        next_deps="$(get_deps_for_branch "$dep" 2>/dev/null || true)"
        if [ -n "$next_deps" ] && [ "$next_deps" != "-" ]; then
            _check_circular_helper "$next_deps" || return 1
        fi
    done

    return 0
}

# Check for circular dependencies
# Usage: check_circular_deps <branch> <deps_spec>
# Returns: 0 if no cycle, 1 if cycle detected (prints error)
check_circular_deps() {
    target="$1"
    deps_spec="$2"

    if [ -z "$deps_spec" ]; then
        return 0
    fi

    _DEPS_VISITED=",$target,"

    _check_circular_helper "$deps_spec"
}

# =============================================================================
# Dependency Completion
# =============================================================================

# Check if a single dependency's required durable evidence is present.
# Usage: is_dep_complete <branch[:condition]>
# Session disappearance is never completion evidence.
is_dep_complete() {
    dep_spec="$1"
    dep_branch="${dep_spec%%:*}"
    dep_condition=complete
    [ "$dep_branch" = "$dep_spec" ] || dep_condition="${dep_spec#*:}"
    command -v lifecycle_condition_met >/dev/null 2>&1 || return 1
    lifecycle_condition_met "$dep_branch" "$dep_condition" >/dev/null 2>&1
}

# Wait for all dependencies to complete
# Usage: wait_for_deps <deps_spec> [timeout_seconds] [poll_interval]
# Returns: 0 on success, 1 on timeout/failure
wait_for_deps() {
    deps_spec="$1"
    timeout="${2:-3600}"      # Default 1 hour
    poll_interval="${3:-5}"   # Default 5 seconds

    if [ -z "$deps_spec" ] || [ "$deps_spec" = "-" ]; then
        return 0
    fi

    start_time="$(date +%s)"

    while true; do
        now="$(date +%s)"
        elapsed=$((now - start_time))
        if [ "$elapsed" -ge "$timeout" ]; then
            echo "Error: Timeout waiting for dependencies after ${elapsed}s" >&2
            return 1
        fi

        all_complete=1
        pending=""
        remaining="$deps_spec"
        while [ -n "$remaining" ]; do
            dep="${remaining%%,*}"
            if [ "$dep" = "$remaining" ]; then
                remaining=""
            else
                remaining="${remaining#*,}"
            fi

            [ -z "$dep" ] && continue

            if ! is_dep_complete "$dep"; then
                all_complete=0
                if [ -n "$pending" ]; then
                    pending="$pending, $dep"
                else
                    pending="$dep"
                fi
            fi
        done

        if [ "$all_complete" -eq 1 ]; then
            return 0
        fi

        printf "\rWaiting for: %s (%ds elapsed)..." "$pending" "$elapsed" >&2

        sleep "$poll_interval"
    done
}

# =============================================================================
# Dependency Tree Display
# =============================================================================

# Build a simple dependency tree for a branch
# Usage: build_dep_tree <branch>
# Returns: Formatted tree on stdout
build_dep_tree() {
    branch="$1"

    deps="$(get_deps_for_branch "$branch" 2>/dev/null || true)"
    echo "$branch"
    if [ -z "$deps" ] || [ "$deps" = "-" ]; then
        return
    fi
    echo "  depends on:"

    remaining="$deps"
    while [ -n "$remaining" ]; do
        dep="${remaining%%,*}"
        if [ "$dep" = "$remaining" ]; then
            remaining=""
        else
            remaining="${remaining#*,}"
        fi

        [ -z "$dep" ] && continue

        if is_dep_complete "$dep"; then
            echo "    [done] $dep"
        else
            echo "    [wait] $dep"
        fi
    done
}

# Build a full dependency tree view for all sessions with dependencies
# Usage: build_full_dep_tree
# Returns: Formatted tree on stdout
build_full_dep_tree() {
    if ! state_has_heads; then
        return 0
    fi

    while IFS=' ' read -r map_branch _session _ai _group _timestamp map_deps _pr; do
        [ -z "$map_branch" ] && continue
        if [ -n "$map_deps" ] && [ "$map_deps" != "-" ]; then
            build_dep_tree "$map_branch"
            echo ""
        fi
    done <<EOF
$(state_list_heads)
EOF
}

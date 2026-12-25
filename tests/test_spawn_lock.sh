#!/bin/sh
# Spawn rolls back when the authoritative project-state lock cannot be acquired.

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HYDRA_BIN="$REPO_ROOT/bin/hydra"
export HYDRA_NONINTERACTIVE=1
export HYDRA_SKIP_AI=1
export HYDRA_LOCK_RETRIES=1

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

setup() {
    test_base_dir="$(test_mktemp_dir)"
    mkdir -p "$test_base_dir/repo"
    cd "$test_base_dir/repo" || exit 1

    export HYDRA_HOME="$test_base_dir/.hydra"
    (umask 077; mkdir -p "$HYDRA_HOME/locks")

    git init >/dev/null 2>&1
    git config user.name "Test User"
    git config user.email "test@example.com"
    echo "# Test" > README.md
    git add README.md
    git commit -m "init" >/dev/null 2>&1
    "$HYDRA_BIN" init --no-agent --trust >/dev/null
    project_id="$(sed -n '1p' .git/hydra/project-id)"
}

cleanup() {
    if [ -n "$branch" ]; then
        tmux kill-session -t "$branch" 2>/dev/null || true
    fi
    if [ -n "$test_base_dir" ] && [ -d "$test_base_dir" ]; then
        rm -rf "$test_base_dir"
    fi
}

test_spawn_rolls_back_when_state_lock_held() {
    echo "Testing spawn rolls back when the project-state lock is held..."
    setup
    branch="lockfail-spawn"
    mkdir "$HYDRA_HOME/locks/state_${project_id}.lock"

    output="$("$HYDRA_BIN" spawn "$branch" 2>&1)"
    exit_code=$?
    assert_failure "$exit_code" "spawn should fail when the project-state lock is held"

    case "$output" in
        *"Failed to acquire"*|*"Failed to persist state"*|*"Failed to commit durable head state"*)
            assert_success 0 "spawn reports state-lock failure" ;;
        *) assert_success 1 "spawn reports state-lock failure"; echo "  Output: $output" ;;
    esac

    "$HYDRA_BIN" list --json | grep -q "\"branch\": \"$branch\""
    assert_failure $? "durable state has no active head for the aborted spawn"

    tmux has-session -t "$branch" 2>/dev/null
    assert_failure $? "tmux session rolled back"

    [ -d "$test_base_dir/hydra-$branch" ]
    assert_failure $? "worktree rolled back"

    cleanup
}

test_post_commit_rollback_retires_head() {
    echo "Testing rollback after durable head commit..."
    setup
    branch="postcommit-rollback"
    "$HYDRA_BIN" spawn "$branch" --no-agent >/dev/null
    worktree_path="$("$HYDRA_BIN" path "$branch")"

    HYDRA_LIB_DIR="$REPO_ROOT/lib"
    export HYDRA_LIB_DIR
    # shellcheck disable=SC1091
    . "$HYDRA_LIB_DIR/locks.sh"
    # shellcheck disable=SC1091
    . "$HYDRA_LIB_DIR/identity.sh"
    # shellcheck disable=SC1091
    . "$HYDRA_LIB_DIR/state_v2.sh"
    # shellcheck disable=SC1091
    . "$HYDRA_LIB_DIR/state.sh"
    # shellcheck disable=SC1091
    . "$HYDRA_LIB_DIR/tmux.sh"
    # shellcheck disable=SC1091
    . "$HYDRA_LIB_DIR/git.sh"
    # shellcheck disable=SC1091
    . "$HYDRA_LIB_DIR/lifecycle.sh"
    # shellcheck disable=SC1091
    . "$HYDRA_LIB_DIR/events.sh"
    # shellcheck disable=SC1091
    . "$HYDRA_LIB_DIR/spawn.sh"

    session_name="$(get_session_for_branch "$branch")"
    spawn_rollback_session "$session_name" "$branch" "$worktree_path"
    assert_success $? "post-commit rollback succeeds"
    "$HYDRA_BIN" list --json | grep -Fq "\"branch\": \"$branch\""
    assert_failure $? "post-commit rollback removes the head from active state"
    ! tmux has-session -t "$session_name" 2>/dev/null && [ ! -d "$worktree_path" ]
    assert_success $? "post-commit rollback removes runtime resources"

    cleanup
}

echo "Running spawn lock rollback tests..."
echo "================================"
test_spawn_rolls_back_when_state_lock_held
test_post_commit_rollback_retires_head
test_summary

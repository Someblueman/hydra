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

    test_git_repo .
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
    mkdir "$test_base_dir/bin"
    # shellcheck disable=SC2016 # expanded by the stand-in
    printf '#!/bin/sh\ncase " $* " in *" new-session "*) echo "$*" > "%s/asked"; exit 1 ;; esac\nexec "%s" "$@"\n' \
        "$test_base_dir" "$(command -v tmux)" > "$test_base_dir/bin/tmux"
    chmod +x "$test_base_dir/bin/tmux"
    PATH="$test_base_dir/bin:$PATH" "$HYDRA_BIN" spawn "$branch" --no-agent >/dev/null 2>&1
    assert_failure $? "a spawn whose terminal does not open fails"
    worktree_path="$(sed -n 's/.* -c \([^ ]*\) .*/\1/p' "$test_base_dir/asked")"
    [ -n "$worktree_path" ] && [ ! -d "$worktree_path" ]
    assert_success $? "its worktree is removed"
    ! git show-ref --verify --quiet "refs/heads/$branch"
    assert_success $? "and the branch it made"
    "$HYDRA_BIN" list --json | grep -Fq "\"branch\": \"$branch\""
    assert_failure $? "no active head is left"
    grep -rq 'lifecycle.spawn-failed' "$HYDRA_HOME/state/v2/projects/$project_id"
    assert_success $? "its record says that it did not start"
    cleanup
}

test_spawn_waits_for_another_setup() {
    echo "Testing two heads started at once..."
    unset HYDRA_LOCK_RETRIES
    setup
    mkdir -p .hydra
    printf 'setup:\n  - sleep 2\n' > .hydra/config.yml
    "$HYDRA_BIN" init --no-agent --trust >/dev/null
    branch=""
    "$HYDRA_BIN" spawn first --no-agent > "$test_base_dir/first" 2>&1 &
    first=$!
    "$HYDRA_BIN" spawn second --no-agent > "$test_base_dir/second" 2>&1
    second_status=$?
    wait "$first"
    assert_equal "0 0" "$? $second_status" "both heads start, the later one after the other's setup"
    [ "$second_status" = 0 ] || cat "$test_base_dir/second"
    cat "$test_base_dir/first" "$test_base_dir/second" | grep -q 'Waiting for another head'
    assert_success $? "and says what it waits for"
    for branch in first second; do "$HYDRA_BIN" kill "$branch" >/dev/null 2>&1; done
    branch=""
    mkdir "$HYDRA_HOME/locks/worktree_project_${project_id}.lock"
    HYDRA_WORKTREE_LOCK_TRIES=1 "$HYDRA_BIN" spawn third --no-agent > "$test_base_dir/third" 2>&1
    assert_failure $? "a head that waited too long does not start"
    grep -q '^Error: another process' "$test_base_dir/third"
    assert_success $? "and says why"
    cleanup
}

# Other heads' changes hold the state lock for moments; a spawn waits for them,
# and one that gives up says so.
test_spawn_waits_for_state_lock() {
    echo "Testing spawn while the project state is busy..."
    unset HYDRA_LOCK_RETRIES
    setup
    lock="$HYDRA_HOME/locks/state_${project_id}.lock"
    mkdir "$lock"
    (sleep 1; rmdir "$lock") &
    "$HYDRA_BIN" spawn busy --headless --no-agent > "$test_base_dir/busy" 2>&1
    assert_success $? "a spawn waits for a lock that is held for a second"
    wait
    branch=""
    cleanup
}

echo "Running spawn lock rollback tests..."
echo "================================"
test_spawn_rolls_back_when_state_lock_held
test_post_commit_rollback_retires_head
test_spawn_waits_for_another_setup
test_spawn_waits_for_state_lock
test_summary

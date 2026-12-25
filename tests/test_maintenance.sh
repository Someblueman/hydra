#!/bin/sh
# Unit tests for lib/maintenance.sh
# POSIX-compliant test framework

HYDRA_HOME="${TMPDIR:-/tmp}/hydra-maintenance-unused"

HYDRA_LIB_DIR="$(cd "$(dirname "$0")/../lib" && pwd)"
# shellcheck disable=SC1091
. "$HYDRA_LIB_DIR/locks.sh"
# shellcheck disable=SC1091
. "$HYDRA_LIB_DIR/output.sh"
# shellcheck disable=SC1091
. "$HYDRA_LIB_DIR/identity.sh"
# shellcheck disable=SC1091
. "$HYDRA_LIB_DIR/state_v2.sh"
# shellcheck disable=SC1091
. "$HYDRA_LIB_DIR/tmux.sh"
# shellcheck disable=SC1091
. "$HYDRA_LIB_DIR/state.sh"
# shellcheck disable=SC1091
. "$HYDRA_LIB_DIR/messages.sh"
# shellcheck disable=SC1091
. "$HYDRA_LIB_DIR/maintenance.sh"
# shellcheck disable=SC1091
. "$HYDRA_LIB_DIR/worktree_ops.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

# Stub tmux for maintenance tests
# shellcheck disable=SC2317
# shellcheck disable=SC2329
tmux_session_exists() {
    case "$1" in
        alive-session) return 0 ;;
        *) return 1 ;;
    esac
}

setup_env() {
    TEST_DIR="$(test_mktemp_dir)"
    HYDRA_HOME="$TEST_DIR"
    HYDRA_STATE_V2_ROOT="$HYDRA_HOME/state/v2"
    TEST_PROJECT_ID=project_0123456789abcdefabcd
    export HYDRA_HOME HYDRA_STATE_V2_ROOT TEST_PROJECT_ID
    mkdir -p "$HYDRA_HOME/locks"
    state_v2_init_project "$TEST_PROJECT_ID" "$TEST_DIR/repo"
}

# shellcheck disable=SC2317,SC2329
hydra_get_project_id() { printf '%s\n' "$TEST_PROJECT_ID"; }
# The libraries resolve the project through this loader.
# shellcheck disable=SC2034,SC2317,SC2329
hydra_load_project_id() { HYDRA_LOADED_PROJECT_ID="$TEST_PROJECT_ID"; }

add_test_head() {
    state_v2_create_head "$TEST_PROJECT_ID" "$1" "$2" - - 100 - - "$TEST_DIR/repo" >/dev/null
}

cleanup_env() {
    rm -rf "$TEST_DIR"
}

test_stale_locks_require_owner_evidence() {
    echo "Testing stale locks require dead same-host owner evidence..."
    setup_env

    mkdir -p "$HYDRA_HOME/locks/fresh.lock"
    mkdir -p "$HYDRA_HOME/locks/old.lock"
    mkdir -p "$HYDRA_HOME/locks/dead.lock"
    touch -t 202001010000 "$HYDRA_HOME/locks/old.lock"
    printf '99999999\n' > "$HYDRA_HOME/locks/dead.lock/pid"
    hostname > "$HYDRA_HOME/locks/dead.lock/host"

    result="$(count_stale_locks)"
    assert_equal "1" "$result" "only dead same-host lock is stale"

    cleaned="$(clean_stale_locks)"
    assert_equal "1" "$cleaned" "clean_stale_locks removes only evidenced stale lock"

    [ -d "$HYDRA_HOME/locks/fresh.lock" ]
    assert_success $? "Fresh lock directory preserved"

    [ -d "$HYDRA_HOME/locks/old.lock" ]
    assert_success $? "Aged metadata-free lock preserved"

    [ ! -d "$HYDRA_HOME/locks/dead.lock" ]
    assert_success $? "Dead same-host lock removed"

    cleanup_env
}

test_clean_dead_heads_cleans_messages() {
    echo "Testing clean_dead_heads removes message dirs..."
    setup_env

    add_test_head dead-branch dead-session
    add_test_head live-branch alive-session
    dead_messages="$(get_message_dir dead-branch)"
    ensure_message_dir dead-branch
    ensure_message_dir live-branch
    echo "msg" > "$dead_messages/queue/1"

    result="$(clean_dead_heads)"
    assert_equal "1" "$result" "One dead head stopped"

    [ ! -f "$dead_messages/queue/1" ] && [ -f "$dead_messages/archive/1" ]
    assert_success $? "Dead-head messages archived"

    state_list_heads | grep -q '^live-branch '
    assert_success $? "Live head preserved"

    cleanup_env
}

test_describe_orphan_worktree_is_plain_language() {
    echo "Testing leftover worktree descriptions..."
    assert_equal "feature/x (/w/head_ab); 1.5 MiB; no uncommitted changes" \
        "$(describe_orphan_worktree clean feature/x 1536 /w/head_ab)" "clean leftover worktree names branch, path and size"
    assert_equal "detached HEAD (/w/head_cd); size unknown; has uncommitted changes" \
        "$(describe_orphan_worktree dirty - unknown /w/head_cd)" "dirty detached leftover worktree with an unknown size says so"
    rows="$(printf 'clean\ta\t1048576\t/w/head_ab\nclean\tb\t314573\t/w/head_cd\n')"
    assert_equal "2 leftover worktrees from removed tasks, 1.3 GiB; no uncommitted changes in 2" \
        "$(summarize_orphan_worktrees "$rows")" "summary totals reclaimable size"
    rows="$(printf 'clean\ta\t512\t/w/head_ab\ndirty\tb\tunknown\t/w/head_cd\n')"
    assert_equal "2 leftover worktrees from removed tasks, at least 512 KiB (1 size unknown); no uncommitted changes in 1, uncommitted changes in 1" \
        "$(summarize_orphan_worktrees "$rows")" "summary never counts an unknown size as zero"
    rows="$(printf 'dirty\ta\tunknown\t/w/head_ab\n')"
    assert_equal "1 leftover worktree from removed tasks, size unknown; uncommitted changes in 1" \
        "$(summarize_orphan_worktrees "$rows")" "summary reports an entirely unknown size"
}

echo "Running maintenance.sh unit tests..."
echo "================================"
test_stale_locks_require_owner_evidence
test_clean_dead_heads_cleans_messages
test_describe_orphan_worktree_is_plain_language
test_summary

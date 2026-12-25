#!/bin/sh
# shellcheck disable=SC1091
. "$(CDPATH='' cd -- "$(dirname "$0")" && pwd)/helpers.sh"
# Tests for JSON output functionality

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
HYDRA_BIN="$SCRIPT_DIR/bin/hydra"

. "$SCRIPT_DIR/lib/output.sh"

assert_envelope() {
    output="$1"
    command="$2"
    ok="$3"
    message="$4"
    if validate_json "$output" && \
       printf '%s' "$output" | grep -Fq '"schema_version":1' && \
       printf '%s' "$output" | grep -Fq "\"ok\":$ok" && \
       printf '%s' "$output" | grep -Fq "\"command\":\"$command\""; then
        assert_success 0 "$message"
    else
        echo "  Output: $output"
        assert_success 1 "$message"
    fi
}

validate_json() {
    printf '%s' "$1" | python3 -m json.tool >/dev/null
}

# assert_json_failure COMMAND ARG...: hydra exits nonzero with an error envelope.
assert_json_failure() {
    command="$1"
    shift
    code=0
    output="$("$HYDRA_BIN" "$@" --json 2>/dev/null)" || code=$?
    assert_failure "$code" "$command JSON error exits nonzero"
    assert_envelope "$output" "$command" false "$command failure uses JSON v1"
}

# shellcheck disable=SC1091
. "$SCRIPT_DIR/tests/json_output_units.sh"

# =============================================================================
# Integration Tests for hydra --json output
# =============================================================================

# Global test directory (set by each test)
_TEST_DIR=""

setup_test_env() {
    _TEST_DIR="$(test_mktemp_dir)" || {
        echo "Error: Failed to create temporary directory" >&2
        return 1
    }
    HYDRA_HOME="$_TEST_DIR/.hydra"
    HYDRA_NONINTERACTIVE=1
    HYDRA_NO_SWITCH=1
    export HYDRA_HOME HYDRA_NONINTERACTIVE HYDRA_NO_SWITCH
    (umask 077; mkdir -p "$HYDRA_HOME"); mkdir -p "$_TEST_DIR/repo"
    test_git_repo "$_TEST_DIR/repo"
    git -C "$_TEST_DIR/repo" commit --allow-empty -qm init
    cd "$_TEST_DIR/repo"
    "$HYDRA_BIN" init --no-agent --trust >/dev/null
}

cleanup_test_env() {
    # Kill any test sessions
    tmux list-sessions -F '#{session_name}' 2>/dev/null | while IFS= read -r session; do
        case "$session" in
            test-json-*)
                tmux kill-session -t "$session" 2>/dev/null || true
                ;;
        esac
    done
    if [ -n "$_TEST_DIR" ] && [ -d "$_TEST_DIR" ]; then
        cd "$SCRIPT_DIR"
        rm -rf "$_TEST_DIR"
    fi
    _TEST_DIR=""
}

test_list_json_with_sessions() {
    echo ""
    echo "Testing hydra list --json with mock sessions..."

    setup_test_env
    "$HYDRA_BIN" spawn test-json-session-1 --no-agent >/dev/null

    output="$("$HYDRA_BIN" list --json 2>&1)" || true

    code=0; validate_json "$output" || code=$?
    assert_success "$code" "list --json produces balanced JSON"

    assert_contains "$output" "branch" "JSON contains 'branch' field"
    assert_contains "$output" "session" "JSON contains 'session' field"

    cleanup_test_env
}

test_status_json_with_dead_head() {
    echo ""
    echo "Testing hydra status --json with a dead durable head..."

    setup_test_env
    "$HYDRA_BIN" spawn stat-branch --no-agent >/dev/null
    tmux kill-session -t stat-branch 2>/dev/null || true

    output="$(env HYDRA_HOME="$HYDRA_HOME" "$HYDRA_BIN" status --json 2>&1)" || true

    assert_not_contains "$output" "Illegal number" "status must not print Illegal number"
    code=0; validate_json "$output" || code=$?
    assert_success "$code" "status --json with a dead head is valid JSON"

    assert_contains "$output" "duration_seconds" "JSON contains duration_seconds"

    cleanup_test_env
}

test_versioned_command_envelopes() {
    echo ""
    echo "Testing versioned command envelopes..."

    setup_test_env

    output="$("$HYDRA_BIN" list --json)"
    assert_envelope "$output" list true "list success uses JSON v1"

    output="$("$HYDRA_BIN" status --json)"
    assert_envelope "$output" status true "status success uses JSON v1"

    output="$("$HYDRA_BIN" group status empty --json)"
    assert_envelope "$output" "group status" true "group status success uses JSON v1"

    assert_json_failure list list --bad
    TMUX='' assert_json_failure recv recv
    assert_json_failure lifecycle lifecycle absent
    assert_json_failure wait wait absent
    assert_json_failure "workflow status" workflow status run_aaaaaaaaaaaaaaaa
    assert_json_failure collision collision absent-left absent-right
    assert_json_failure "resource status" resource status absent
    assert_json_failure "gate status" gate status absent
    assert_json_failure exec exec --jobs invalid

    mkdir -p "$_TEST_DIR/not-a-repo"
    cd "$_TEST_DIR/not-a-repo"
    assert_json_failure init init

    cleanup_test_env
}

# =============================================================================
# Main test runner
# =============================================================================

main() {
    echo "=========================================="
    echo "Running JSON output tests"
    echo "=========================================="

    # Unit tests for json_escape
    test_json_escape_plain_text
    test_json_escape_double_quotes
    test_json_escape_backslashes
    test_json_escape_tabs
    test_json_escape_newlines
    test_json_escape_cr_ff_bs
    test_json_escape_other_c0
    test_json_escape_mixed_special
    test_json_escape_utf8
    test_json_escape_keeps_literal_bytes

    # Unit tests for JSON helpers
    test_json_envelopes

    # Integration tests
    echo ""
    echo "=========================================="
    echo "Integration tests"
    echo "=========================================="
    test_list_json_with_sessions
    test_status_json_with_dead_head
    test_versioned_command_envelopes

    test_summary
}

main "$@"

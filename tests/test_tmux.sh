#!/bin/sh
# Unit tests for lib/tmux.sh
# POSIX-compliant test framework

# These checks describe behaviour outside tmux. Detach from any caller's tmux
# server so running the file inside tmux neither skips them nor touches it.
unset TMUX TMUX_PANE

# Source the library under test
# shellcheck source=../lib/tmux.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/tmux.sh"

# Common test helpers
# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

test_tmux_session_exists_validation() {
    echo "Testing tmux_session_exists parameter validation..."
    
    tmux_session_exists ""
    assert_failure $? "tmux_session_exists should fail with empty session name"
    
    tmux_session_exists "hydra-test-definitely-does-not-exist-$(date +%s)"
    assert_failure $? "tmux_session_exists should fail for non-existent session"
}

# The exact-match target form every tmux call site uses for a named session.
test_tmux_exact_target() {
    echo "Testing tmux_exact_target..."

    assert_equal '=zed:' "$(tmux_exact_target zed)" "a session name becomes an exact session target"
    assert_equal '=zed:0.0' "$(tmux_exact_target zed:0.0)" "a session:window.pane target keeps its window and pane"
    assert_equal '=zed:' "$(tmux_exact_target zed:)" "a session: target stays a session target"
    assert_equal '=zed:@4' "$(tmux_exact_target zed:@4)" "a session:window-id target keeps the window id"
    # shellcheck disable=SC2016 # A literal tmux session id, not an expansion.
    assert_equal '=$3:' "$(tmux_exact_target '$3')" "a session id stays an id"
    assert_equal '=-:' "$(tmux_exact_target -)" "the headless placeholder names no session"
    assert_equal '=zed:' "$(tmux_exact_target '=zed:')" "an exact target is left alone"
    assert_equal '@4' "$(tmux_exact_target @4)" "a window id is left alone"
    assert_equal '%7' "$(tmux_exact_target %7)" "a pane id is left alone"
    assert_equal '' "$(tmux_exact_target '')" "an empty target stays empty"
}

test_switch_to_session_validation() {
    echo "Testing switch_to_session parameter validation..."
    
    switch_to_session "" 2>/dev/null
    assert_failure $? "switch_to_session should fail with empty session name"
    
    switch_to_session "hydra-test-definitely-does-not-exist-$(date +%s)" 2>/dev/null
    assert_failure $? "switch_to_session should fail for non-existent session"
}

# Run all tests
echo "Running tmux.sh unit tests (parameter validation)..."
echo "=============================================="

test_tmux_exact_target
test_tmux_session_exists_validation
test_switch_to_session_validation

test_summary

#!/bin/sh
# Unit tests for lib/deps.sh
# POSIX-compliant test framework

# Source dependencies
# shellcheck source=../lib/locks.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/locks.sh"
# shellcheck source=../lib/state.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/state.sh"
# shellcheck source=../lib/tmux.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/tmux.sh"
# shellcheck source=../lib/deps.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/deps.sh"

# Common test helpers
# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

HYDRA_HOME="$(test_mktemp_dir)"
export HYDRA_HOME
trap 'rm -rf "$HYDRA_HOME"' EXIT

# =============================================================================
# Unit Tests for validate_deps_spec
# =============================================================================

test_validate_deps_spec_empty() {
    echo ""
    echo "Testing validate_deps_spec with empty spec..."

    validate_deps_spec "" 2>/dev/null
    assert_failure $? "validate_deps_spec should fail with empty spec"
}

test_validate_deps_spec_single() {
    echo ""
    echo "Testing validate_deps_spec with single branch..."

    validate_deps_spec "feature-branch" 2>/dev/null
    assert_success $? "validate_deps_spec should succeed with single branch"
}

test_validate_deps_spec_multiple() {
    echo ""
    echo "Testing validate_deps_spec with multiple branches..."

    validate_deps_spec "branch1,branch2,branch3" 2>/dev/null
    assert_success $? "validate_deps_spec should succeed with multiple branches"
}

test_validate_deps_spec_invalid_chars() {
    echo ""
    echo "Testing validate_deps_spec with invalid characters..."

    validate_deps_spec "branch;rm -rf /" 2>/dev/null
    assert_failure $? "validate_deps_spec should fail with semicolon"

    validate_deps_spec "branch\`echo\`" 2>/dev/null
    assert_failure $? "validate_deps_spec should fail with backticks"

    validate_deps_spec "branch|cat" 2>/dev/null
    assert_failure $? "validate_deps_spec should fail with pipe"
}

test_validate_deps_spec_empty_in_list() {
    echo ""
    echo "Testing validate_deps_spec with empty entry in list..."

    validate_deps_spec "branch1,,branch2" 2>/dev/null
    assert_failure $? "validate_deps_spec should fail with empty entry"
}

# =============================================================================
# Unit Tests for check_circular_deps
# =============================================================================

test_check_circular_deps_no_deps() {
    echo ""
    echo "Testing check_circular_deps with no dependencies..."

    check_circular_deps "branch" "" 2>/dev/null
    assert_success $? "check_circular_deps should succeed with no deps"
}

test_check_circular_deps_self_reference() {
    echo ""
    echo "Testing check_circular_deps with self-reference..."

    check_circular_deps "branch1" "branch1" 2>/dev/null
    assert_failure $? "check_circular_deps should fail when branch depends on itself"
}

test_check_circular_deps_no_cycle() {
    echo ""
    echo "Testing check_circular_deps with no cycle..."

    check_circular_deps "branch3" "branch1,branch2" 2>/dev/null
    assert_success $? "check_circular_deps should succeed with no cycle"
}

# =============================================================================
# Unit Tests for is_dep_complete
# =============================================================================

test_is_dep_complete_no_session() {
    echo ""
    echo "Testing is_dep_complete with no session..."

    # Missing durable state cannot satisfy a dependency.
    is_dep_complete "nonexistent-branch" 2>/dev/null
    assert_failure $? "is_dep_complete should reject a non-existent branch"
}

# =============================================================================
# Unit Tests for wait_for_deps
# =============================================================================

test_wait_for_deps_empty() {
    echo ""
    echo "Testing wait_for_deps with empty deps..."

    wait_for_deps "" 1 1 2>/dev/null
    assert_success $? "wait_for_deps should succeed with empty deps"
}

test_wait_for_deps_dash() {
    echo ""
    echo "Testing wait_for_deps with dash (no deps)..."

    wait_for_deps "-" 1 1 2>/dev/null
    assert_success $? "wait_for_deps should succeed with dash"
}

test_wait_for_deps_nonexistent() {
    echo ""
    echo "Testing wait_for_deps with non-existent branches..."

    # A branch without durable lifecycle evidence stays pending until the
    # (one second) timeout; it is never treated as complete.
    wait_for_deps "nonexistent1,nonexistent2" 1 1 2>/dev/null
    assert_failure $? "wait_for_deps should keep non-existent branches pending"
}

# =============================================================================
# Run all tests
# =============================================================================

echo "Running deps.sh unit tests..."
echo "================================"

test_validate_deps_spec_empty
test_validate_deps_spec_single
test_validate_deps_spec_multiple
test_validate_deps_spec_invalid_chars
test_validate_deps_spec_empty_in_list
test_check_circular_deps_no_deps
test_check_circular_deps_self_reference
test_check_circular_deps_no_cycle
test_is_dep_complete_no_session
test_wait_for_deps_empty
test_wait_for_deps_dash
test_wait_for_deps_nonexistent

test_summary

#!/bin/sh
# Simple unit tests for lib/git.sh
# POSIX-compliant test framework

# Source the library under test
# shellcheck source=../lib/git.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/git.sh"

# Common test helpers
# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

# Advanced refs support (safe charset relaxed, core safety retained)
test_advanced_refs_mode() {
    echo "Testing advanced refs mode..."
    
    # Allow '+' in branch names when advanced refs enabled
    export HYDRA_ALLOW_ADVANCED_REFS=1
    validate_branch_name "feature+plus" 2>/dev/null
    assert_success $? "validate_branch_name should allow '+' when HYDRA_ALLOW_ADVANCED_REFS=1"
    
    # Still reject whitespace even in advanced mode
    validate_branch_name "feature bad" 2>/dev/null
    assert_failure $? "validate_branch_name should still reject whitespace in advanced mode"
    
    # Allow '+' in worktree path check when advanced refs enabled
    validate_worktree_path "/tmp/hydra-feature+plus" 2>/dev/null
    assert_success $? "validate_worktree_path should allow '+' when HYDRA_ALLOW_ADVANCED_REFS=1"
    
    unset HYDRA_ALLOW_ADVANCED_REFS
}

# Run all tests
echo "Running git.sh unit tests (edge cases and validation)..."
echo "================================================"

test_advanced_refs_mode

test_summary

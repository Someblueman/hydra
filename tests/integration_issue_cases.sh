#!/bin/sh
# Issue-branch integration case sourced by test_integration.sh

test_issue_branch_cleanup() {
    echo "Testing issue branch spawn and kill cycle..."
    
    # Create isolated test environment
    setup_test_env
    # TEST_DIR is assigned by the parent test runner.
    # shellcheck disable=SC2153
    test_dir="$TEST_DIR"

    repo_parent="$test_dir/project space"
    repo_root="$repo_parent/repo"
    git init -q "$repo_root"
    git -C "$repo_root" config user.email "hydra-tests@example.invalid"
    git -C "$repo_root" config user.name "Hydra Tests"
    git -C "$repo_root" commit --allow-empty -q -m "initial"
    
    # Create a test branch name that looks like an issue branch
    test_branch="issue-999-test-cleanup-$(date +%s)"
    
    # Create the branch and worktree
    echo "  Creating test branch '$test_branch'..."
    output="$(cd "$repo_root" && HYDRA_SKIP_AI=1 HYDRA_NONINTERACTIVE=1 "$HYDRA_BIN" spawn "$test_branch" 2>&1)"
    exit_code=$?
    
    assert_success "$exit_code" "an issue branch spawns"

    expected_worktree="$(cd "$repo_root" && "$HYDRA_BIN" path "$test_branch")"
    
    # Check that worktree was created
    [ -d "$expected_worktree" ]
    assert_success $? "Worktree directory was created at expected location"
    
    # Check that branch exists in worktree list
    worktree_exists="$(git -C "$repo_root" worktree list | grep -c "$test_branch" || true)"
    [ "$worktree_exists" -gt 0 ]
    assert_success $? "Branch appears in git worktree list"
    
    # Now kill the branch
    echo "  Killing test branch '$test_branch'..."
    output="$(cd "$repo_root" && HYDRA_NONINTERACTIVE=1 "$HYDRA_BIN" kill "$test_branch" 2>&1)"
    exit_code=$?
    echo "  Kill output: $output"
    echo "  Kill exit code: $exit_code"
    assert_success "$exit_code" "hydra kill should succeed"
    
    # Verify worktree was removed
    [ ! -d "$expected_worktree" ]
    assert_success $? "Worktree directory was successfully removed"
    
    # Verify branch is no longer in worktree list
    worktree_exists="$(git -C "$repo_root" worktree list | grep -c "$test_branch" || true)"
    [ "$worktree_exists" -eq 0 ]
    assert_success $? "Branch no longer appears in git worktree list"
    
    # Verify the durable head is no longer active
    ! (cd "$repo_root" && "$HYDRA_BIN" list --json | grep -Fq "\"branch\": \"$test_branch\"")
    assert_success $? "Branch was removed from active durable state"
    
    # Clean up test environment
    cleanup_test_env "$test_dir"
}

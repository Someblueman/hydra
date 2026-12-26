#!/bin/sh
# Unit tests for lib/paths.sh
# POSIX-compliant test framework

# shellcheck source=../lib/paths.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/paths.sh"

# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

test_get_repo_root() {
    echo "Testing get_repo_root..."

    result="$(get_repo_root)"
    assert_success $? "get_repo_root should succeed in git repo"

    [ -d "$result/.git" ] || [ -f "$result/.git" ]
    assert_success $? "get_repo_root should return valid git root"
}

test_worktree_physical_path() {
    echo "Testing worktree_physical_path..."

    paths_dir="$(mktemp -d "${TMPDIR:-/tmp}/hydra-paths.XXXXXX")" || exit 1
    mkdir "$paths_dir/real"
    ln -s real "$paths_dir/link"
    result="$(worktree_physical_path "$paths_dir/link")"
    assert_equal "$(cd "$paths_dir/real" && pwd -P)" "$result" "worktree_physical_path should resolve a link to a directory"
    rm -rf "$paths_dir"

    result="$(worktree_physical_path "/non/existent/path")"
    assert_equal "/non/existent/path" "$result" "worktree_physical_path should return unchanged non-existent path"
}

echo "Running paths.sh unit tests..."
echo "================================"

test_get_repo_root
test_worktree_physical_path

test_summary

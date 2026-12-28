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

echo "Running paths.sh unit tests..."
echo "================================"

test_get_repo_root

test_summary

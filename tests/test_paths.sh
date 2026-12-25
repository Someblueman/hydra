#!/bin/sh
# Unit tests for lib/paths.sh
# POSIX-compliant test framework

# Source the library under test
# shellcheck source=../lib/paths.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/paths.sh"

# Common test helpers
# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

# Test get_repo_root function
test_get_repo_root() {
    echo "Testing get_repo_root..."

    # Test in valid git repo
    result="$(get_repo_root)"
    assert_success $? "get_repo_root should succeed in git repo"

    [ -d "$result/.git" ] || [ -f "$result/.git" ]
    assert_success $? "get_repo_root should return valid git root"
}

# Test normalize_path function
test_normalize_path() {
    echo "Testing normalize_path..."

    # Test parameter validation
    normalize_path "" 2>/dev/null
    assert_failure $? "normalize_path should fail with empty path"

    # Test with existing directory
    result="$(normalize_path "/tmp")"
    assert_success $? "normalize_path should succeed with existing path"

    [ "$result" = "/tmp" ] || [ "$result" = "/private/tmp" ]
    assert_success $? "normalize_path should normalize existing path"

    # Test with non-existent path
    result="$(normalize_path "/non/existent/path")"
    assert_success $? "normalize_path should succeed with non-existent path"
    assert_equal "/non/existent/path" "$result" "normalize_path should return unchanged non-existent path"
}

# Run all tests
echo "Running paths.sh unit tests..."
echo "================================"

test_get_repo_root
test_normalize_path

test_summary

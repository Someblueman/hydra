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

test_normalize_path() {
    echo "Testing normalize_path..."

    normalize_path "" 2>/dev/null
    assert_failure $? "normalize_path should fail with empty path"

    result="$(normalize_path "/tmp")"
    assert_success $? "normalize_path should succeed with existing path"

    if [ "$result" = "/tmp" ] || [ "$result" = "/private/tmp" ]; then status=0; else status=1; fi
    assert_success "$status" "normalize_path should normalize existing path"

    result="$(normalize_path "/non/existent/path")"
    assert_success $? "normalize_path should succeed with non-existent path"
    assert_equal "/non/existent/path" "$result" "normalize_path should return unchanged non-existent path"
}

echo "Running paths.sh unit tests..."
echo "================================"

test_get_repo_root
test_normalize_path

test_summary

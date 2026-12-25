#!/bin/sh
# Test GitHub integration functions
# POSIX-compliant test script

set -u

# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

# Source the GitHub library
# shellcheck source=../lib/github.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/github.sh"

# Test validate_issue_number
test_validate_issue_number() {
    echo "Testing validate_issue_number..."
    
    # Valid numbers
    validate_issue_number "1" 2>/dev/null
    assert_success $? "Accepts valid number '1'"
    validate_issue_number "123" 2>/dev/null
    assert_success $? "Accepts valid number '123'"
    
    # Invalid numbers
    validate_issue_number "" 2>/dev/null
    assert_failure $? "Rejects empty string"
    validate_issue_number "0" 2>/dev/null
    assert_failure $? "Rejects zero"
    validate_issue_number "-1" 2>/dev/null
    assert_failure $? "Rejects negative number"
    validate_issue_number "abc" 2>/dev/null
    assert_failure $? "Rejects non-numeric string"
    validate_issue_number "12.3" 2>/dev/null
    assert_failure $? "Rejects decimal number"
}

# Test sanitize_branch_name
test_sanitize_branch_name() {
    echo "Testing sanitize_branch_name..."
    
    # Test basic sanitization
    result="$(sanitize_branch_name "Hello World")"
    assert_equal "hello-world" "$result" "Converts spaces to hyphens"
    
    # Test special character removal
    result="$(sanitize_branch_name "Feature: Add @mentions & #hashtags!")"
    assert_equal "feature-add-mentions-hashtags" "$result" "Removes special characters"
    
    # Test multiple hyphens
    result="$(sanitize_branch_name "Fix -- Multiple   Spaces")"
    assert_equal "fix-multiple-spaces" "$result" "Collapses multiple hyphens"
    
    # Test leading/trailing hyphens
    result="$(sanitize_branch_name "  Trim Me  ")"
    assert_equal "trim-me" "$result" "Trims leading/trailing spaces"
    
    # Test truncation
    long_text="This is a very long issue title that exceeds the maximum allowed length for branch names"
    result="$(sanitize_branch_name "$long_text")"
    [ ${#result} -le 50 ]
    assert_success $? "Truncates to max length (${#result} chars)"
}

# Test generate_branch_from_issue
test_generate_branch_from_issue() {
    echo "Testing generate_branch_from_issue..."
    
    # Test basic generation
    result="$(generate_branch_from_issue "123" "Fix bug in parser")"
    assert_equal "issue-123-fix-bug-in-parser" "$result" "Generates correct branch name"
    
    # Test with special characters
    result="$(generate_branch_from_issue "456" "[BUG] Can't handle & symbols")"
    assert_equal "issue-456-bug-cant-handle-symbols" "$result" "Handles special characters in title"
    
    # Test empty inputs
    generate_branch_from_issue "" "Title" 2>/dev/null
    assert_failure $? "Rejects empty issue number"
    generate_branch_from_issue "123" "" 2>/dev/null
    assert_failure $? "Rejects empty title"
}

# Test parse_json_value
test_parse_json_value() {
    echo "Testing parse_json_value..."
    
    json='{"number":10,"title":"Test Issue","state":"OPEN"}'
    
    # Test parsing different fields
    result="$(parse_json_value "$json" "number")"
    assert_equal "10" "$result" "Parses number field"
    result="$(parse_json_value "$json" "title")"
    assert_equal "Test Issue" "$result" "Parses title field"
    result="$(parse_json_value "$json" "state")"
    assert_equal "OPEN" "$result" "Parses state field"
    
    # Test missing field
    result="$(parse_json_value "$json" "missing")"
    [ -z "$result" ]
    assert_success $? "Returns empty for missing field"
}

# create_pr_for_branch prints the PR number and nothing else, although git
# push reports its tracking branch on stdout.
test_create_pr_for_branch() {
    echo "Testing create_pr_for_branch..."
    fake_bin="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
    cat > "$fake_bin/git" <<'EOF'
#!/bin/sh
case "$1" in push) echo "branch 'topic' set up to track 'origin/topic'." ;; esac
EOF
    cat > "$fake_bin/gh" <<'EOF'
#!/bin/sh
case "$1 $2" in "pr create") echo "https://github.com/acme/app/pull/42" ;; esac
EOF
    chmod +x "$fake_bin/git" "$fake_bin/gh"
    for draft in "" --draft; do
        # shellcheck disable=SC2086 # Without --draft there is no second argument.
        result="$(PATH="$fake_bin:$PATH"; set -u; create_pr_for_branch topic $draft 2>/dev/null)" || result="failed: $result"
        assert_equal 42 "$result" "Prints only the PR number (${draft:-no option})"
    done
    rm -rf "$fake_bin"
}

# Run all tests
echo "Running GitHub integration tests..."
echo "=================================="
echo ""

test_validate_issue_number
echo ""

test_sanitize_branch_name
echo ""

test_generate_branch_from_issue
echo ""

test_parse_json_value
echo ""

test_create_pr_for_branch
echo ""

test_summary

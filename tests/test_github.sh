#!/bin/sh
# Test GitHub integration functions
# POSIX-compliant test script

set -u

# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

github_lib="$(cd "$(dirname "$0")/../lib" && pwd)"
# Source the GitHub library
# shellcheck source=../lib/github.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/github.sh"

# A closed draft is closed, and two projects with the same pull request number
# do not read each other's state.
# shellcheck disable=SC2034,SC2154,SC2317,SC2329 # The library calls and reads these.
test_pr_status() (
    echo "Testing pull request states..."
    HYDRA_HOME="$(test_mktemp_dir)"
    trap 'rm -rf "$HYDRA_HOME"' EXIT
    # shellcheck source=/dev/null
    . "$github_lib/locks.sh"
    gh() {
        case "$1" in auth) return 0 ;; esac
        printf '%s' "$gh_answer" | jq -r "$7"
    }
    hydra_load_project_id() { HYDRA_LOADED_PROJECT_ID="$project"; }
    if command -v jq >/dev/null 2>&1; then
        gh_answer='{"state":"OPEN","isDraft":true}' project=project_a
        assert_equal DRAFT "$(get_pr_status_cached 7)" "an open draft is a draft"
        gh_answer='{"state":"MERGED","isDraft":true}' project=project_b
        assert_equal MERGED "$(get_pr_status_cached 7)" "a merged draft is merged, also when another project has a draft of that number"
        assert_equal DRAFT "$(project=project_a; get_pr_status_cached 7)" "and each project keeps its own state"
    fi
    [ "$fail_count" -eq 0 ]
)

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

# hydra spawn --pr puts the pull request's own commits on the branch.
# shellcheck disable=SC2329,SC2317 # The stand-ins are called by the library.
test_spawn_from_pr() (
    echo "Testing spawn_from_pr..."
    # shellcheck source=../lib/git.sh
    # shellcheck disable=SC1091
    . "$github_lib/git.sh"
    pr_root="$(test_mktemp_dir)"
    trap 'rm -rf "$pr_root"' EXIT
    git init -q --bare "$pr_root/origin.git"
    mkdir "$pr_root/repo"
    cd "$pr_root/repo" || exit 1
    test_git_repo .
    git commit -q --allow-empty -m base
    git remote add origin "$pr_root/origin.git"
    base="$(git rev-parse HEAD)"
    git checkout -q --detach
    git commit -q --allow-empty -m 'pull request work'
    commit="$(git rev-parse HEAD)"
    git push -q origin "$commit:refs/pull/12/head" "$commit:refs/heads/feature-x"
    git checkout -q -
    check_gh_cli() { return 0; }
    view_branch=feature-x view_commit="$commit" view_fork=false
    gh() { printf '%s\n%s\n%s\n' "$view_branch" "$view_commit" "$view_fork"; }

    assert_equal feature-x "$(spawn_from_pr 12 1 2>/dev/null)" "a dry run names the branch"
    git show-ref --verify --quiet refs/heads/feature-x
    assert_failure $? "and creates nothing"
    assert_equal feature-x "$(spawn_from_pr 12 2>/dev/null)" "the head's branch has the name of the pull request's"
    assert_equal "$commit" "$(git rev-parse refs/heads/feature-x)" "a branch that was never fetched holds its commits"
    git branch -qf feature-x "$base"
    spawn_from_pr 12 >/dev/null 2>&1
    assert_equal "$commit" "$(git rev-parse refs/heads/feature-x)" "a local branch that is behind moves forward"
    mine="$(git commit-tree -p "$base" -m mine "$base^{tree}")"
    git branch -qf feature-x "$mine"
    spawn_from_pr 12 > "$pr_root/out" 2>&1
    assert_failure $? "a local branch with other commits is refused"
    assert_equal "$mine" "$(git rev-parse refs/heads/feature-x)" "and stays as it was"
    view_fork=true
    assert_equal pr-12-feature-x "$(spawn_from_pr 12 2>/dev/null)" "a fork's branch of a name in use gets a name of its own"
    assert_equal "$commit" "$(git rev-parse refs/heads/pr-12-feature-x)" "with the pull request's commits"

    # hydra pr: origin has the branch, but not its newest commit.
    git branch -qf feature-x "$commit"
    newer="$(git commit-tree -p "$commit" -m newer "$base^{tree}")"
    git branch -qf feature-x "$newer"
    gh() { [ "$1 $2" != 'pr create' ] || echo https://github.com/acme/app/pull/42; }
    assert_equal 42 "$(create_pr_for_branch feature-x 2>/dev/null)" "a pull request is opened for a branch origin already has"
    assert_equal "$newer" "$(git --git-dir="$pr_root/origin.git" rev-parse refs/heads/feature-x)" "after its newer commits are pushed"
    git branch -qf feature-x "$mine"
    create_pr_for_branch feature-x >/dev/null 2>&1
    assert_failure $? "none is opened when origin has other commits"
    gh() { printf '%s\n%s\n%s\n' "$view_branch" "$view_commit" "$view_fork"; }

    view_commit="$base"
    view_branch=other
    spawn_from_pr 12 > "$pr_root/out" 2>&1
    assert_failure $? "commits other than GitHub names are refused"
    assert_equal '' "$(git for-each-ref refs/hydra)" "no helper reference is left"
    # shellcheck disable=SC2154 # Set by helpers.sh.
    [ "$fail_count" -eq 0 ]
)

# Run all tests
echo "Running GitHub integration tests..."
echo "=================================="
echo ""

test_pr_status
assert_success $? "pull request states"
echo ""

test_validate_issue_number
echo ""

test_sanitize_branch_name
echo ""

test_generate_branch_from_issue
echo ""

echo ""

test_create_pr_for_branch
echo ""

test_spawn_from_pr
assert_success $? "spawn_from_pr"

test_summary

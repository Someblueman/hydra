#!/bin/sh
# GitHub integration helper functions for Hydra
# POSIX-compliant shell script

# Check if GitHub CLI is available
# Usage: check_gh_cli
# Returns: 0 if available, 1 if not
check_gh_cli() {
    if ! command -v gh >/dev/null 2>&1; then
        echo "Error: GitHub CLI (gh) is not installed" >&2
        echo "Install it from: https://cli.github.com/" >&2
        return 1
    fi
    
    # Check if authenticated
    if ! gh auth status >/dev/null 2>&1; then
        echo "Error: GitHub CLI is not authenticated" >&2
        echo "Run: gh auth login" >&2
        return 1
    fi
    
    return 0
}

# Validate an issue or pull request number
# Usage: validate_number <label> <number>
# Returns: 0 if it is a positive integer, 1 if not
validate_number() {
    case "$2" in
        '') echo "Error: $1 number is required" >&2; return 1 ;;
        *[!0-9]*) echo "Error: $1 number must be a positive integer" >&2; return 1 ;;
        0) echo "Error: $1 number must be greater than 0" >&2; return 1 ;;
    esac
}

validate_issue_number() {
    issue_num="$1"
    validate_number Issue "$issue_num"
}

validate_pr_number() {
    pr_num="$1"
    validate_number PR "$pr_num"
}

# Fetch issue details from GitHub
# Usage: fetch_issue_details <issue_number>
# Returns: its state and title, one per line
fetch_issue_details() {
    issue_num="$1"
    
    if ! gh issue view "$issue_num" --json title,state --jq '.state, .title' 2>/dev/null; then
        echo "Error: Failed to fetch issue #$issue_num" >&2
        echo "Make sure you're in a GitHub repository and the issue exists" >&2
        return 1
    fi
}

# Fetch an issue body as task text without parsing JSON in shell.
# Usage: get_issue_body <issue_number>
get_issue_body() {
    issue_num="$1"
    validate_issue_number "$issue_num" || return 1
    check_gh_cli || return 1
    gh issue view "$issue_num" --json body --jq '.body' 2>/dev/null || {
        echo "Error: Failed to fetch issue #$issue_num body" >&2
        return 1
    }
}

# Sanitize text for use in branch names
# Usage: sanitize_branch_name <text>
# Returns: Sanitized text on stdout
sanitize_branch_name() {
    text="$1"
    
    # Convert to lowercase, replace spaces with hyphens
    # Remove special characters, keep only alphanumeric and hyphens
    # Truncate to reasonable length (50 chars)
    echo "$text" | \
        tr '[:upper:]' '[:lower:]' | \
        tr ' ' '-' | \
        sed 's/[^a-z0-9-]//g' | \
        sed 's/--*/-/g' | \
        sed 's/^-//' | \
        sed 's/-$//' | \
        cut -c1-50
}

# Generate branch name from issue
# Usage: generate_branch_from_issue <issue_number> <issue_title>
# Returns: Branch name on stdout
generate_branch_from_issue() {
    issue_num="$1"
    issue_title="$2"
    
    if [ -z "$issue_num" ] || [ -z "$issue_title" ]; then
        echo "Error: Issue number and title are required" >&2
        return 1
    fi
    
    # Sanitize the title
    sanitized_title="$(sanitize_branch_name "$issue_title")"
    
    # Create branch name in format: issue-<number>-<title>
    branch_name="issue-${issue_num}-${sanitized_title}"
    
    # Ensure it doesn't end with a hyphen
    branch_name="$(echo "$branch_name" | sed 's/-$//')"
    
    echo "$branch_name"
}

# =============================================================================
# Pull Request Functions
# =============================================================================

# Get PR status
# Usage: get_pr_status <pr_number>
# Returns: OPEN|MERGED|CLOSED|DRAFT on stdout, 1 on error
get_pr_status() {
    pr_num="$1"

    if ! validate_pr_number "$pr_num"; then
        return 1
    fi

    gh pr view "$pr_num" --json state,isDraft --jq 'if .isDraft and .state == "OPEN" then "DRAFT" else .state end' 2>/dev/null || {
        echo "Error: Failed to fetch PR #$pr_num" >&2
        return 1
    }
}

# =============================================================================
# PR Status Caching
# =============================================================================

# Get path to PR status cache file, one for each project: every repository
# counts its pull requests from 1.
# Usage: _get_pr_cache_file
# Returns: Path on stdout
_get_pr_cache_file() {
    if command -v hydra_load_project_id >/dev/null 2>&1 && hydra_load_project_id 2>/dev/null; then
        printf '%s' "${HYDRA_HOME:-$HOME/.hydra}/cache/pr-status/$HYDRA_LOADED_PROJECT_ID"
    else
        printf '%s' "${HYDRA_HOME:-$HOME/.hydra}/pr_status_cache"
    fi
}

# Get cached PR status if still valid
# Usage: get_cached_pr_status <pr_number>
# Returns: Status on stdout if cached and valid, 1 if stale/missing
get_cached_pr_status() {
    _pr_num="$1"
    _cache_file="$(_get_pr_cache_file)"
    _ttl="${HYDRA_PR_CACHE_TTL:-300}"

    [ -f "$_cache_file" ] || return 1

    # Look up PR in cache
    _cached_line="$(grep "^${_pr_num} " "$_cache_file" 2>/dev/null | head -1)"
    [ -n "$_cached_line" ] || return 1

    # Parse: pr_num status timestamp
    _cached_ts="$(echo "$_cached_line" | cut -d' ' -f3)"
    _now="$(date +%s)"
    _age=$((_now - _cached_ts))

    if [ "$_age" -lt "$_ttl" ]; then
        echo "$_cached_line" | cut -d' ' -f2
        return 0
    fi
    return 1
}

# Update PR status cache
# Usage: cache_pr_status <pr_number> <status>
cache_pr_status() {
    _pr_num="$1"
    _status="$2"
    _cache_file="$(_get_pr_cache_file)"
    _now="$(date +%s)"

    # Hydra state is private whatever the caller's umask.
    (umask 077; mkdir -p "$(dirname "$_cache_file")")
    _tmpfile="$(mktemp_adjacent "$_cache_file")" || return 1
    [ ! -f "$_cache_file" ] || grep -v "^${_pr_num} " "$_cache_file" > "$_tmpfile" 2>/dev/null || true
    echo "$_pr_num $_status $_now" >> "$_tmpfile"
    atomic_replace "$_cache_file" "$_tmpfile"
}

# Get PR status with caching
# Usage: get_pr_status_cached <pr_number> [force_refresh]
# Returns: OPEN|MERGED|CLOSED|DRAFT|UNKNOWN on stdout
get_pr_status_cached() {
    _pr_num="$1"
    _force_refresh="${2:-}"

    # Try cache first (unless force refresh)
    if [ -z "$_force_refresh" ]; then
        _cached="$(get_cached_pr_status "$_pr_num" 2>/dev/null)" && {
            echo "$_cached"
            return 0
        }
    fi

    # Check if gh is available (silent check)
    if ! command -v gh >/dev/null 2>&1; then
        echo "UNKNOWN"
        return 0
    fi

    # Check if authenticated (silent check)
    if ! gh auth status >/dev/null 2>&1; then
        echo "UNKNOWN"
        return 0
    fi

    # Fetch from API
    _status="$(get_pr_status "$_pr_num" 2>/dev/null)" || {
        # API failed - try returning stale cache
        if [ -f "$(_get_pr_cache_file)" ]; then
            _stale="$(grep "^${_pr_num} " "$(_get_pr_cache_file)" 2>/dev/null | cut -d' ' -f2)"
            [ -n "$_stale" ] && echo "$_stale" && return 0
        fi
        echo "UNKNOWN"
        return 0
    }

    cache_pr_status "$_pr_num" "$_status"
    echo "$_status"
}

# Create a new PR for branch
# Usage: create_pr_for_branch <branch> [--draft]
# Returns: PR number on stdout, 1 on error
create_pr_for_branch() {
    branch="$1"
    is_draft=""

    if [ "${2:-}" = "--draft" ]; then
        is_draft="--draft"
    fi

    if [ -z "$branch" ]; then
        echo "Error: Branch is required" >&2
        return 1
    fi

    if ! check_gh_cli; then
        return 1
    fi

    # The pull request holds what is on origin: push unless that has every
    # local commit already.
    _cpfb_local="$(git rev-parse --verify -q "refs/heads/$branch" 2>/dev/null)" || _cpfb_local=""
    _cpfb_remote="$(git ls-remote origin "refs/heads/$branch" 2>/dev/null | cut -f1)" || _cpfb_remote=""
    if [ -z "$_cpfb_remote" ] || { [ "$_cpfb_remote" != "$_cpfb_local" ] &&
        ! git merge-base --is-ancestor "$_cpfb_local" "$_cpfb_remote" 2>/dev/null; }; then
        echo "Pushing branch to origin..." >&2
        # git prints its tracking line on stdout, which carries only the PR number.
        git push -u origin "$branch" >&2 || {
            echo "Error: Failed to push branch to origin" >&2
            return 1
        }
    fi

    # Create PR using --fill to auto-fill from commit
    # shellcheck disable=SC2086
    pr_url="$(gh pr create --head "$branch" $is_draft --fill 2>&1)" || {
        echo "Error: Failed to create PR: $pr_url" >&2
        return 1
    }

    pr_num="$(echo "$pr_url" | grep -o '/pull/[0-9]*' | sed 's|/pull/||' | head -1)"

    if [ -z "$pr_num" ]; then
        echo "Error: Could not extract PR number from response" >&2
        return 1
    fi

    echo "$pr_num"
}

# Fetches a pull request's commit from the remote that has it. The commit must
# be the one GitHub named: with a fork as origin, origin has other requests
# under the same numbers. Sets PR_REMOTE and PR_COMMIT.
# Usage: _pr_fetch <pr_number> <branch> <expected commit, may be empty>
_pr_fetch() {
    _pf_ref="refs/hydra/pull-$1-$$"
    for PR_REMOTE in $({ echo origin; git remote; } | awk '!seen[$0]++'); do
        for _pf_source in "refs/pull/$1/head" "refs/heads/$2"; do
            git fetch -q --no-tags "$PR_REMOTE" "+$_pf_source:$_pf_ref" >/dev/null 2>&1 || continue
            PR_COMMIT="$(git rev-parse --verify -q "$_pf_ref^{commit}")" || PR_COMMIT=""
            git update-ref -d "$_pf_ref" 2>/dev/null || true
            [ -n "$PR_COMMIT" ] || continue
            [ -z "$3" ] || [ "$PR_COMMIT" = "$3" ] || continue
            return 0
        done
    done
    return 1
}

# Makes the local branch hold the pull request's commit: creates it, or moves
# one that is only behind. Local work is never moved.
# Usage: _pr_branch <pr_number> <branch> <commit>
_pr_branch() {
    if ! git show-ref --verify --quiet "refs/heads/$2"; then
        git branch --no-track -- "$2" "$3" >&2
        return
    fi
    ! git merge-base --is-ancestor "$3" "refs/heads/$2" 2>/dev/null || return 0
    if git merge-base --is-ancestor "refs/heads/$2" "$3" 2>/dev/null; then
        git fetch -q . "$3:refs/heads/$2" >&2 && return 0
        echo "Error: local branch '$2' is behind PR #$1 and could not be moved" >&2
        return 1
    fi
    echo "Error: local branch '$2' has other commits than PR #$1" >&2
    echo "Next: rename or merge your branch '$2', then run hydra spawn --pr $1 again" >&2
    return 1
}

# Spawn head from GitHub PR: fetches its commits and puts them on a local
# branch of the same name. The branch of a fork that has the name of a local
# branch with other work becomes pr-<number>-<name>.
# Usage: spawn_from_pr <pr_number> [dry-run]
# Returns: Branch name on stdout, 1 on error
spawn_from_pr() {
    pr_num="$1"

    # Check dependencies
    if ! check_gh_cli; then
        return 1
    fi

    # Validate PR number
    if ! validate_pr_number "$pr_num"; then
        return 1
    fi

    echo "Fetching PR #$pr_num from GitHub..." >&2

    # Get branch name from PR
    _sfp_view="$(gh pr view "$pr_num" --json headRefName,headRefOid,isCrossRepository \
        --jq '.headRefName, .headRefOid, .isCrossRepository' 2>/dev/null)" || _sfp_view=""
    branch="$(printf '%s\n' "$_sfp_view" | sed -n 1p)"
    _sfp_commit="$(printf '%s\n' "$_sfp_view" | sed -n 2p)"
    if [ -z "$branch" ] || ! validate_branch_name "$branch"; then
        echo "Error: Failed to fetch PR #$pr_num" >&2
        return 1
    fi
    echo "PR branch: $branch" >&2
    if [ -z "${2:-}" ]; then
        if ! _pr_fetch "$pr_num" "$branch" "$_sfp_commit"; then
            echo "Error: could not fetch the commits of PR #$pr_num from any remote" >&2
            echo "Next: check 'git remote -v' and 'git fetch', then try again" >&2
            return 1
        fi
        if [ "$(printf '%s\n' "$_sfp_view" | sed -n 3p)" = true ] && git show-ref --verify --quiet "refs/heads/$branch" &&
            ! git merge-base --is-ancestor "$PR_COMMIT" "refs/heads/$branch" 2>/dev/null; then
            branch="pr-$pr_num-$branch"
        fi
        _pr_branch "$pr_num" "$branch" "$PR_COMMIT" || return 1
        [ "$(printf '%s\n' "$_sfp_view" | sed -n 3p)" = true ] || git branch -q --set-upstream-to="$PR_REMOTE/$branch" "$branch" >/dev/null 2>&1 || true
    fi
    echo "$branch"
}

# =============================================================================
# Issue Functions
# =============================================================================

# Spawn head from GitHub issue
# Usage: spawn_from_issue <issue_number>
# Returns: Branch name on stdout, empty on error
spawn_from_issue() {
    issue_num="$1"
    
    if ! check_gh_cli; then
        return 1
    fi
    
    if ! validate_issue_number "$issue_num"; then
        return 1
    fi
    
    echo "Fetching issue #$issue_num from GitHub..." >&2
    
    # Fetch issue details
    issue_details="$(fetch_issue_details "$issue_num")" || return 1
    issue_state="$(printf '%s\n' "$issue_details" | sed -n '1p')"
    issue_title="$(printf '%s\n' "$issue_details" | sed -n '2p')"
    
    if [ -z "$issue_title" ]; then
        echo "Error: Could not parse issue title" >&2
        return 1
    fi
    
    if [ "$issue_state" = "CLOSED" ]; then
        echo "Warning: Issue #$issue_num is closed" >&2
        confirm "Continue anyway?" >&2 || { echo "Aborted" >&2; return 1; }
    fi
    
    branch_name="$(generate_branch_from_issue "$issue_num" "$issue_title")"
    
    if [ -z "$branch_name" ]; then
        echo "Error: Failed to generate branch name" >&2
        return 1
    fi
    
    echo "Generated branch name: $branch_name" >&2
    echo "$branch_name"
}

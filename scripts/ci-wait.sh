#!/bin/sh
# Wait for the GitHub Actions runs of one commit and stop at the first failed job,
# instead of at the end of the run: the other jobs of a failed run usually go on
# for much longer. Uses only the REST API (gh api).
# Usage: ci-wait.sh [--timeout <seconds>] [--interval <seconds>] [<commit>]
# Exit status: 0 every run passed
#              1 a job failed; its name, link and the end of its log are printed
#              2 usage, git or GitHub error, or no run was found in time
#              3 still running at the timeout; run the same command again
set -eu

usage() {
    echo 'usage: ci-wait.sh [--timeout <seconds>] [--interval <seconds>] [<commit>]' >&2
    exit 2
}

# Below the ten minutes after which agent tools stop a foreground command.
timeout=540
interval=15
commit=HEAD
while [ "$#" -gt 0 ]; do
    case $1 in
        --timeout|--interval)
            [ "$#" -ge 2 ] || usage
            case $2 in ''|*[!0-9]*) usage ;; esac
            if [ "$1" = --timeout ]; then timeout=$2; else interval=$2; fi
            shift 2
            ;;
        -*) usage ;;
        *) commit=$1; shift; [ "$#" -eq 0 ] || usage ;;
    esac
done
# A full commit id need not exist in this clone.
sha=$(git rev-parse --verify --quiet "$commit^{commit}") || sha=$(printf '%s\n' "$commit" | grep -xE '[0-9a-f]{40}') || {
    printf 'ci-wait: not a commit: %s\n' "$commit" >&2
    exit 2
}

# The newest run of each workflow for the commit: id, status, conclusion, name.
list_runs() {
    # shellcheck disable=SC2016 # $sha is not expanded in the jq program.
    gh api "repos/{owner}/{repo}/actions/runs?head_sha=$sha&per_page=100" --jq \
        '.workflow_runs | group_by(.workflow_id) | map(max_by(.id)) | .[] | [.id, .status, (.conclusion // "none"), .name] | @tsv'
}

# Jobs of run $1 that ended without passing: id, conclusion, name, link.
list_failed_jobs() {
    page=1
    while :; do
        jobs=$(gh api "repos/{owner}/{repo}/actions/runs/$1/jobs?per_page=100&page=$page" --jq \
            '(.jobs | length), (.jobs[] | select(.status == "completed" and (.conclusion | IN("success", "skipped", "neutral") | not)) | [.id, .conclusion, .name, .html_url] | @tsv)') || return 1
        printf '%s\n' "$jobs" | sed 1d
        [ "$(printf '%s\n' "$jobs" | head -n 1)" -eq 100 ] || return 0
        page=$((page + 1))
    done
}

report_failure() {
    printf '%s\n' "$2" | while IFS="$(printf '\t')" read -r id conclusion name link; do
        [ -n "$id" ] || continue
        printf 'FAIL %s: %s (%s)\n%s\n' "$1" "$name" "$conclusion" "$link"
        printf -- '--- last 60 log lines ---\n'
        gh api "repos/{owner}/{repo}/actions/jobs/$id/logs" 2>/dev/null | tail -n 60 |
            sed 's/^[0-9T:.-]*Z //' || true
    done
}

started=$(date +%s)
errors=0
while :; do
    pending=
    found=
    if runs=$(list_runs); then
        errors=0
        tab=$(printf '\t')
        while IFS="$tab" read -r id status conclusion name; do
            [ -n "$id" ] || continue
            found=1
            if [ "$status" = completed ]; then
                case $conclusion in success|skipped|neutral) continue ;; esac
            fi
            failed=$(list_failed_jobs "$id") || { pending="$pending $name"; continue; }
            if [ -n "$failed" ]; then
                report_failure "$name" "$failed"
                exit 1
            fi
            if [ "$status" = completed ]; then
                printf 'FAIL %s: the run ended as %s with no failed job\n' "$name" "$conclusion"
                exit 1
            fi
            pending="$pending $name"
        done <<EOF
$runs
EOF
    else
        errors=$((errors + 1))
        if [ "$errors" -ge 5 ]; then
            echo 'ci-wait: GitHub could not be read five times in a row' >&2
            exit 2
        fi
    fi
    if [ -n "$found" ] && [ -z "$pending" ]; then
        printf 'PASS every workflow run for %.12s:\n%s\n' "$sha" "$runs"
        exit 0
    fi
    elapsed=$(($(date +%s) - started))
    if [ "$elapsed" -ge "$timeout" ]; then
        if [ -z "$found" ]; then
            printf 'ci-wait: no workflow run for %.12s after %ss (is it pushed?)\n' "$sha" "$elapsed" >&2
            exit 2
        fi
        printf 'RUNNING after %ss, no failure so far:%s\n' "$elapsed" "$pending"
        exit 3
    fi
    sleep "$interval"
done

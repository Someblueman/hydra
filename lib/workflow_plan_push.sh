#!/bin/sh
# Pushing a plan's result, and waiting for the checks of the pushed commit.
# Both run as the command of a workflow step. What is pushed, where and when is
# fixed by the approved plan (src/fleet/plan/plan_push.c).

# How often GitHub is read, and how many reads may find no check at all.
WORKFLOW_PLAN_CHECKS_SECONDS="${HYDRA_PLAN_CHECKS_SECONDS:-20}"
WORKFLOW_PLAN_CHECKS_EMPTY=9

# Usage: workflow_plan_push <run-dir> <step> <worktree> <head> <timeout>
# Pushes the commit bound to the step to the plan's branch on origin, never by
# force, and opens the pull request the plan asks for. Hooks are off, as for
# every commit and merge Hydra makes in a plan: they may be the plan's own work.
workflow_plan_push() (
    unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_OBJECT_DIRECTORY GIT_COMMON_DIR
    _wpu_commit="$(sed -n '1p' "$HYDRA_WORKFLOW_INPUTS_DIR/subject")" || exit 1
    if [ "$(git -C "$3" rev-parse HEAD)" != "$_wpu_commit" ]; then
        echo "Branch $4 is not on commit $_wpu_commit any more. Nothing was pushed." >&2; exit 1
    fi
    _wpu_target="$(workflow_plan_tool push-target "$1" "$2" "$3")" || {
        echo "The address of origin is not the one in the plan you approved. Nothing was pushed." >&2; exit 1; }
    IFS="$(printf '\t')" read -r _wpu_branch _wpu_request _wpu_host _wpu_name <<EOF
$_wpu_target
EOF
    _wpu_tmp="$(mktemp -d "${TMPDIR:-/tmp}/hydra-plan-push.XXXXXX")" || exit 1
    trap 'rm -rf "$_wpu_tmp"' EXIT
    trap 'exit 143' HUP INT TERM
    # Whether GitHub answers for this address is known before anything is pushed.
    if [ "$_wpu_request" = draft ] && ! workflow_plan_default_branch "$_wpu_tmp" "$_wpu_host" "$_wpu_name"; then
        echo "The plan opens a pull request, which is not possible here. Nothing was pushed." >&2; exit 1
    fi
    if ! GIT_TERMINAL_PROMPT=0 hydra_run_bounded "$_wpu_tmp" "$5" git -C "$3" -c core.hooksPath=/dev/null push --no-follow-tags \
        --recurse-submodules=no origin "$_wpu_commit:refs/heads/$_wpu_branch" </dev/null; then
        echo "Git could not push commit $_wpu_commit to $_wpu_branch on origin:" >&2
        sed 's#//[^/@ ]*@#//#g' "$_wpu_tmp/stderr" >&2
        exit 1
    fi
    printf 'Pushed commit %s to %s on origin.\n' "$_wpu_commit" "$_wpu_branch"
    _wpu_number=- _wpu_url=-
    if [ "$_wpu_request" = draft ]; then
        if ! workflow_plan_pull_request "$1" "$_wpu_tmp" "$_wpu_host" "$_wpu_name" "$_wpu_branch"; then
            echo "The commit is pushed to $_wpu_branch, but no pull request was opened." >&2; exit 1
        fi
        set_pr_for_branch "$4" "$_wpu_number" || true
        printf 'Pull request %s: %s\n' "$_wpu_number" "$_wpu_url"
    fi
    workflow_plan_tool push-record "$1" "$2" "$_wpu_commit" "$_wpu_number" "$_wpu_url" > "$HYDRA_WORKFLOW_OUTPUTS_DIR/pushed"
)

# Usage: workflow_plan_github <dir> <host> <gh api arguments...>
workflow_plan_github() {
    _wpg_dir="$1" _wpg_host="$2"
    shift 2
    # One request that took too long must not spoil the next ones.
    rm -f "$_wpg_dir/timed-out"
    if hydra_run_bounded "$_wpg_dir" "${HYDRA_PR_TIMEOUT_SECONDS:-20}" gh api --hostname "$_wpg_host" "$@" </dev/null; then return 0; fi
    sed -n '1,3p' "$_wpg_dir/stderr" >&2
    return 1
}

# Usage: workflow_plan_default_branch <tmp> <host> <owner/name>
# Sets _wppr_base. Fails when the host is not one gh can ask.
workflow_plan_default_branch() {
    if [ "$2" = - ] || ! command -v gh >/dev/null 2>&1; then
        echo "A pull request needs the GitHub CLI (gh) and a repository on GitHub." >&2; return 1
    fi
    workflow_plan_github "$1" "$2" "repos/$3" --jq .default_branch || return 1
    _wppr_base="$(sed -n '1p' "$1/stdout")"
}

# Usage: workflow_plan_pull_request <run-dir> <tmp> <host> <owner/name> <branch>
# After workflow_plan_default_branch. Sets _wpu_number and _wpu_url to the open pull request of the branch, which
# it opens as a draft when there is none.
workflow_plan_pull_request() {
    if [ -z "$_wppr_base" ] || [ "$_wppr_base" = "$5" ]; then echo "$5 is the default branch of $4." >&2; return 1; fi
    workflow_plan_github "$2" "$3" "repos/$4/pulls?state=open&head=${4%%/*}:$5" --jq '.[0] // empty | [.number, .html_url] | @tsv' || return 1
    if [ ! -s "$2/stdout" ]; then
        workflow_plan_tool pull-request-text "$1" "$2" || return 1
        workflow_plan_github "$2" "$3" -X POST "repos/$4/pulls" -f "head=$5" -f "base=$_wppr_base" -F draft=true \
            -F "title=@$2/title" -F "body=@$2/body" --jq '[.number, .html_url] | @tsv' || return 1
    fi
    IFS="$(printf '\t')" read -r _wpu_number _wpu_url < "$2/stdout" || return 1
    case "$_wpu_number" in ''|*[!0-9]*) echo "GitHub's answer was not understood." >&2; return 1 ;; esac
}

# Usage: workflow_plan_checks <timeout>
# Reads the checks of the pushed commit until they are done, twice with the
# same result when they are green: a workflow may still add some. Whatever the
# result, the step succeeds, and the gate behind it asks the user unless all
# checks passed.
workflow_plan_checks() (
    _wpch_end=$(($(date +%s) + $1)) _wpch_last="" _wpch_empty=0 _wpch_confirmed=""
    _wpch_out="$HYDRA_WORKFLOW_OUTPUTS_DIR/verdict"
    _wpch_tmp="$(mktemp -d "${TMPDIR:-/tmp}/hydra-plan-checks.XXXXXX")" || exit 1
    trap 'rm -rf "$_wpch_tmp"' EXIT
    trap 'exit 143' HUP INT TERM
    _wpch_commit="$(sed -n 's/.*"commit": *"\([0-9a-f]*\)".*/\1/p' "$HYDRA_WORKFLOW_INPUTS_DIR/pushed")"
    _wpch_target="$(workflow_plan_tool checks-target "$HYDRA_WORKFLOW_INPUTS_DIR/pushed" 2>/dev/null)" || _wpch_target=""
    if [ -z "$_wpch_target" ] || ! command -v gh >/dev/null 2>&1; then
        echo "Checks need the GitHub CLI (gh) and a repository on GitHub." >&2
        workflow_plan_tool checks-verdict "$_wpch_commit" "$_wpch_tmp" > "$_wpch_out"; exit $?
    fi
    IFS="$(printf '\t')" read -r _wpch_host _wpch_name _wpch_commit <<EOF
$_wpch_target
EOF
    while :; do
        workflow_plan_checks_read "$_wpch_tmp" "$_wpch_host" "repos/$_wpch_name/commits/$_wpch_commit"
        workflow_plan_tool checks-verdict "$_wpch_commit" "$_wpch_tmp" > "$_wpch_tmp/verdict" || exit 1
        _wpch_now="$(cat "$_wpch_tmp/verdict")"
        [ "$_wpch_now" = "$_wpch_last" ] || printf '%s\n' "$_wpch_now"
        case "$_wpch_now" in
            *'"verdict":"fail"'*) break ;;
            *'"verdict":"pass"'*) [ "$_wpch_now" != "$_wpch_last" ] || { _wpch_confirmed=1; break; } ;;
            *'"verdict":"none"'*) _wpch_empty=$((_wpch_empty + 1)); [ "$_wpch_empty" -lt "$WORKFLOW_PLAN_CHECKS_EMPTY" ] || break ;;
        esac
        _wpch_last="$_wpch_now"
        [ $(($(date +%s) + WORKFLOW_PLAN_CHECKS_SECONDS)) -lt "$_wpch_end" ] || break
        sleep "$WORKFLOW_PLAN_CHECKS_SECONDS"
    done
    # One green reading at the very end is not enough.
    case "$_wpch_now" in *'"verdict":"pass"'*) [ -n "$_wpch_confirmed" ] || _wpch_now="$(printf '%s' "$_wpch_now" | sed 's/"verdict":"pass"/"verdict":"pending"/')" ;; esac
    printf '%s\n' "$_wpch_now" > "$_wpch_out"
)

# Usage: workflow_plan_checks_read <dir> <host> <commit path>
# An answer that cannot be read is left out, and never counts as green.
workflow_plan_checks_read() {
    rm -f "$1"/suites* "$1"/runs* "$1"/statuses*
    workflow_plan_checks_pages "$1" "$2" "$3/check-suites" suites \
        '{total: .total_count, rows: [.check_suites[] | {app: .app.slug, status, conclusion, runs: .latest_check_runs_count}]}'
    workflow_plan_checks_pages "$1" "$2" "$3/check-runs" runs \
        '{total: .total_count, rows: [.check_runs[] | {name: .name[0:200], status, conclusion}]}'
    workflow_plan_checks_pages "$1" "$2" "$3/status" statuses \
        '{total: .total_count, rows: [.statuses[] | {name: .context[0:200], conclusion: .state}]}'
}

# Usage: workflow_plan_checks_pages <dir> <host> <path> <name> <jq program>
# Reads up to 1000 rows, in pages <name>, <name>-2 and so on. A page that cannot
# be read leaves out all of them.
workflow_plan_checks_pages() {
    _wpcp_page=1 _wpcp_file="$4"
    while :; do
        _wpcp_path="$3?per_page=100"
        [ "$_wpcp_page" = 1 ] || _wpcp_path="$_wpcp_path&page=$_wpcp_page"
        workflow_plan_github "$1" "$2" "$_wpcp_path" --jq "$5" || { rm -f "$1/$4"*; return 0; }
        mv "$1/stdout" "$1/$_wpcp_file"
        _wpcp_total="$(sed -n 's/^{"total": *\([0-9]*\).*/\1/p' "$1/$_wpcp_file" | sed -n '1p')"
        [ "${_wpcp_total:-0}" -gt $((_wpcp_page * 100)) ] && [ "$_wpcp_page" -lt 10 ] || return 0
        _wpcp_page=$((_wpcp_page + 1)) _wpcp_file="$4-$((_wpcp_page))"
    done
}

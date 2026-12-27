#!/bin/sh
# The short planning flow: an agent proposes a short plan, the user reviews and
# approves it, follows the run and reviews its result. Nothing is copied by
# hand: Hydra finds the proposal, compiles it afresh against the project's plan
# policy and binds the approval to the exact compiled revision it showed.
# Expert planning stays under hydra workflow plan.

cmd_plan_schema() {
    cat <<'EOF'
Hydra short plan form (simple-1). Publish it with: hydra plan propose <plan.json>

{
  "plan": "simple-1",
  "objective": "Add a greeting file and a test for it",
  "steps": [
    {"id": "implement", "agent": "Create greeting.txt with a friendly greeting and tests/greeting.sh that fails unless it is non-empty."},
    {"id": "check", "run": ["make", "check"]}
  ],
  "done_when": [{"criterion": "make check passes with the new test", "check": "check"}]
}

plan        Always "simple-1".
objective   What the plan achieves, in a sentence or two.
steps       1 to 63 steps in order. Each has a unique id (lowercase letters and
            digits, separated by single - or _) and exactly one of:
              agent  the worker agent's complete instructions. When it finishes,
                     Hydra commits what it changed on the worker branch.
              run    a command as a list of strings, run in the worker's checkout.
              merge  a list of agent steps that have a branch: Hydra merges them
                     into the worker branch in order. A conflict stops the run.
              human  a question for the user, as one line. The run waits until
                     the user approves or rejects what is on the branch then; a
                     rejection ends it. Waiting does not use up the plan's time.
              review what another agent looks at in the last commit before it.
                     Name it with profile: not the one that wrote the work. When
                     it rejects, the author fixes the work and it is reviewed
                     again (see rounds); after that the user is asked.
              push   a branch on origin that the plan policy allows. Hydra
                     pushes the finished work there, once; "pull_request": true
                     also opens a draft pull request.
              checks the id of the push step: waits for GitHub's checks of that
                     commit and asks the user unless all are green.
            Optional per step:
              branch   a new branch of its own. Agent steps on different branches
                       run at the same time, and each has to be merged before the
                       checks. Use it for work that changes different files.
              needs    ids of earlier steps it waits for (default: the step
                       before; with branch, the step before on that branch)
              timeout  seconds (default 1800 for agent, 900 for review, 600 for
                       run, 300 for merge and push, 1800 for checks)
              rounds   for review: how often rejected work goes back to its
                       author, 0 to 5 (default 1, or the plan policy's). A round
                       is a fix, then the run steps before the review and the
                       review again; it counts towards the plan's time and steps.
              profile  the agent profile, to use another than the default
done_when   1 to 64 criteria: {"criterion": text, "check": id of a run step}.
            A check runs after an agent step and passes when its command exits 0
            on the commit that agent step left. Every agent step needs one after
            it. A check fails when an earlier run step changed tracked files.
host        Optional computer that does the plan: a name from hydra plan hosts, or
            "any" for whichever is free. The checked commit comes back. Leave it
            out for work that needs this computer's own files, its apps or a push.
id, worker  Optional plan name, and worker branch (default <id>-work; a new one).
context     Optional repository files the plan relies on (paths).
questions   Open questions for the user; a plan with any cannot be approved.

Steps without a branch run on the one new worker branch, which is what lands; your
checkout and other branches are not changed. hydra plan policy shows the limits on
tools and time. The full expert schema: hydra workflow plan schema.
EOF
}

# The computers a plan can run on, for whoever writes one.
cmd_plan_hosts() {
    _cph_project="$(hydra_get_project_id)" || return 1
    _cph_root="$(sed -n '1p' "$(state_v2_project_dir "$_cph_project")/repo-root" 2>/dev/null || true)"
    [ -d "$_cph_root" ] || _cph_root="$(get_repo_root)" || return 1
    workflow_plan_tool away-hosts "$_cph_root" "$@"
}

cmd_plan_usage() {
    printf '%s\n' \
        'Usage: hydra plan show [<head>] [--technical | --json]' \
        '       hydra plan approve [<head>] [--accept <sha256>] [--allow-agent-environment]' \
        '       hydra plan status [<run-id>]' \
        '       hydra plan decide approve|reject [<run-id>] [--step <step>]' \
        '       hydra plan review [<run-id>] [--json]' \
        '       hydra plan hosts [--json]' \
        '       hydra plan policy [--json | --allow-tool <tool> | --remove-tool <tool> | [--steps <n>] [--minutes <n>] [--heads <n>] | --review <profile>|off | --rounds <n> | --protect <path> | --unprotect <path> | --push <branch>|off | --reset]' \
        '       hydra plan schema' \
        '       hydra plan propose <plan.json> [--branch <head>] [--asset NAME=FILE]...' \
        'With no <head>, the plan is the current head'"'"'s, or the only head'"'"'s with a proposal.' \
        'With no <run-id>, the run is the most recent one a plan started.' \
        'propose exits 0 when the revision it published passes the plan policy, 3 when that' \
        'revision is published but fails it, 4 when it is published but could not be checked;' \
        'any other failure (1, or 2 for usage) published nothing and kept the previous draft.' \
        'Expert planning (full schema, compile, explain and compare): hydra workflow plan --help'
}

# Usage: cmd_plan_head [<head>]
# Prints the branch of the planning head whose proposal is meant.
cmd_plan_head() {
    if [ -n "${1:-}" ]; then printf '%s\n' "$1"; return 0; fi
    _cph_branch="$(git symbolic-ref --quiet --short HEAD 2>/dev/null || true)"
    if [ -n "$_cph_branch" ] && parallel_head_load "$_cph_branch" >/dev/null 2>&1 &&
        [ -f "$PARALLEL_HEAD_DIR/planning/draft.json" ]; then
        printf '%s\n' "$_cph_branch"; return 0
    fi
    _cph_project="$(hydra_get_project_id)" || { cli_error plan not_initialized 'Hydra project identity is unavailable' 'run hydra init'; return 1; }
    _cph_dir="$(state_v2_project_dir "$_cph_project")" || return 1
    _cph_found=""
    for _cph_head in "$_cph_dir"/heads/head_*; do
        if [ ! -f "$_cph_head/planning/draft.json" ] || [ ! -f "$_cph_head/current-instance" ]; then continue; fi
        _cph_found="$_cph_found$(sed -n '1p' "$_cph_head/branch")
"
    done
    case "$(printf '%s' "$_cph_found" | grep -c .)" in
        0) cli_error plan no_proposal 'no head has a proposed plan yet' 'ask the planning agent to publish one with hydra plan propose'; return 1 ;;
        1) printf '%s' "$_cph_found" ;;
        *)
            cli_error plan ambiguous_proposal "several heads have proposed plans: $(printf '%s' "$_cph_found" | tr '\n' ' ')" 'name one: hydra plan show <head>'
            return 1 ;;
    esac
}

# Usage: cmd_plan_compile <branch> <directory>
# Compiles the head's current proposal afresh, against the project's plan
# policy and the project's checkout, into <directory>/compiled.json. Sets
# _cpc_revision, _cpc_digest, _cpc_draft (draft digest) and _cpc_head_dir.
cmd_plan_compile() {
    parallel_head_load "$1" || { cli_error plan head_not_found "no head named $1" 'name a head from hydra list'; return 1; }
    _cpc_head_dir="$PARALLEL_HEAD_DIR"
    _cpc_dir="$PARALLEL_HEAD_DIR/planning"
    [ -f "$_cpc_dir/draft.json" ] || { cli_error plan no_proposal "head $1 has not proposed a plan" 'ask its agent to publish one with hydra plan propose'; return 1; }
    if workflow_plan_returned "$_cpc_dir"; then
        cli_error plan proposal_returned "you asked for changes to this revision of $1's plan" 'wait for the agent to publish a new revision'
        return 1
    fi
    _cpc_revision="$(sed -n '1p' "$_cpc_dir/revision" 2>/dev/null || true)"
    case "$_cpc_revision" in ''|*[!0-9]*) _cpc_revision=1 ;; esac
    _cpc_draft="$(_event_digest "$_cpc_dir/draft.json")" || return 1
    workflow_plan_head_policy "$_cpc_head_dir" "$_cpc_dir" || return 1
    _cpc_project="$(hydra_get_project_id)" || return 1
    _cpc_root="$(sed -n '1p' "$(state_v2_project_dir "$_cpc_project")/repo-root" 2>/dev/null || true)"
    [ -d "$_cpc_root" ] || _cpc_root="$(get_repo_root 2>/dev/null)" || return 1
    if [ -f "$_cpc_head_dir/epic" ]; then
        _load_lib epic
        _cpc_root="$(epic_head_root "$_cpc_head_dir")" || { cli_error plan epic_unavailable "the worktree of the epic that $1 plans a part of is not available" 'see hydra epic status'; return 1; }
    fi
    _cpc_plan="$_cpc_dir/draft.json"
    if [ -f "$_cpc_head_dir/epic" ]; then
        # The agents of a part planned later hear what those of the others do.
        _cpc_epic="$(sed -n '1p' "$_cpc_head_dir/epic")"
        if workflow_plan_tool epic-brief "$_cpc_plan" "$(epic_dir "${_cpc_epic%%	*}")" "${_cpc_epic#*	}" > "$2/briefed.json" 2>/dev/null; then _cpc_plan="$2/briefed.json"; fi
    fi
    if ! (cd "$_cpc_root" && workflow_plan_tool compile "$_cpc_plan" "$_cpc_dir/policy.json" "$_cpc_root" "$2/compiled.json" \
        --assets-dir "$_cpc_dir/assets") > "$2/compile.json" 2>&1; then
        printf 'Revision %s of the plan from %s cannot be approved:\n' "$_cpc_revision" "$1" >&2
        workflow_plan_diagnostics < "$2/compile.json" >&2
        return 1
    fi
    _cpc_digest="$(sed -n 's/.*"sha256":"\([0-9a-f]\{64\}\)".*/\1/p' "$2/compile.json")"
    [ "${#_cpc_digest}" -eq 64 ]
}

# A private scratch directory beside the head's planning records.
cmd_plan_scratch() {
    hydra_private_mkdir "$1/planning" || return 1
    mktemp -d "$1/planning/.review.XXXXXX"
}

cmd_plan_show() {
    _cps_head="" _cps_mode=summary
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --technical) _cps_mode=technical ;;
            --json) _cps_mode=json ;;
            -*) cli_error plan invalid_arguments "unknown option '$1'" 'run hydra plan --help'; return 1 ;;
            *) [ -z "$_cps_head" ] || { cli_error plan invalid_arguments 'name at most one head' 'run hydra plan --help'; return 1; }; _cps_head="$1" ;;
        esac
        shift
    done
    _cps_branch="$(cmd_plan_head "$_cps_head")" || return 1
    parallel_head_load "$_cps_branch" || return 1
    _cps_tmp="$(cmd_plan_scratch "$PARALLEL_HEAD_DIR")" || return 1
    if ! cmd_plan_compile "$_cps_branch" "$_cps_tmp"; then rm -rf "$_cps_tmp"; return 1; fi
    _cps_status=0
    case "$_cps_mode" in
        technical) workflow_plan_tool preview "$_cps_tmp/compiled.json" || _cps_status=$? ;;
        json) workflow_plan_tool summary "$_cps_tmp/compiled.json" --json || _cps_status=$? ;;
        *)
            printf 'Proposed by %s, revision %s\n\n' "$_cps_branch" "$_cpc_revision"
            workflow_plan_tool summary "$_cps_tmp/compiled.json" || _cps_status=$?
            [ "$_cps_status" -ne 0 ] ||
                printf '\nApprove exactly this revision with: hydra plan approve %s\n' "$_cps_branch"
            [ "$_cps_status" -ne 0 ] ||
                printf 'Request changes by telling the agent; the technical view is hydra plan show --technical.\n'
            ;;
    esac
    rm -rf "$_cps_tmp"
    return "$_cps_status"
}

# Usage: cmd_plan_launch <digest> <head-id|""> <instance-id> <compiled> <root>
# Starts the detached launch owner for an approved revision and waits for its
# run receipt. Sets _cpl_run.
cmd_plan_launch() {
    _load_lib workflow_plan_launch
    _cpl_status="$(workflow_plan_launch_status "$1" | sed -n '2p')"
    _cpl_run="$(printf '%s\n' "$_cpl_status" | cut -f4)"
    if [ -n "$_cpl_run" ] && [ "$_cpl_run" != - ]; then
        cli_error plan already_run "this revision already ran as $_cpl_run" 'review it with hydra plan review; to run the plan again, ask the agent to publish a new revision'
        return 1
    fi
    case "$(printf '%s\n' "$_cpl_status" | cut -f3)" in
        starting|unknown)
            cli_error plan launch_in_progress 'this revision is already being launched' 'follow it with hydra plan status'
            return 1 ;;
    esac
    # The owner outlives this command in a session of its own, ignoring
    # hangups and holding no terminal descriptors, so closing this terminal
    # cannot stop it. Approval from here already passed the agent-environment
    # guard, so the owner is not refused for it.
    (
        cd "$5" || exit 1
        HYDRA_PLAN_ALLOW_AGENT=1 workflow_plan_tool detach "$4" "$HYDRA_BIN_PATH" workflow plan --workspace-owner "$1" ${2:+"$2" "$3"}
    ) > /dev/null || {
        cli_error plan launch_failed 'the plan could not be started' 'approve it again'
        return 1
    }
    _cpl_tries=0
    while [ "$_cpl_tries" -lt 120 ]; do
        _cpl_status="$(workflow_plan_launch_status "$1")"
        _cpl_run="$(printf '%s\n' "$_cpl_status" | sed -n '2p' | cut -f4)"
        [ "$_cpl_run" = - ] || return 0
        case "$(printf '%s\n' "$_cpl_status" | sed -n '2p' | cut -f3)" in
            failed|finished)
                _cpl_failure="$(printf '%s\n' "$_cpl_status" | awk -F '\t' '$1 == "F" { sub(/^F\t/, ""); print }')"
                cli_error plan launch_failed "the plan did not start: $(printf '%s' "$_cpl_failure" | cut -f2)" \
                    "$(printf '%s' "$_cpl_failure" | cut -f3 | sed 's/^-$/approve it again once the cause is fixed/')"
                return 1 ;;
        esac
        _cpl_tries=$((_cpl_tries + 1))
        sleep 1
    done
    cli_error plan launch_unconfirmed 'the plan was approved but its run has not started yet' 'follow it with hydra plan status'
    return 1
}

cmd_plan_approve() {
    _cpa_head="" _cpa_accept="" _cpa_allow=0
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --accept) [ "$#" -ge 2 ] || { cli_error plan invalid_arguments '--accept needs a digest' 'run hydra plan --help'; return 1; }; _cpa_accept="$2"; shift ;;
            --allow-agent-environment) _cpa_allow=1 ;;
            -*) cli_error plan invalid_arguments "unknown option '$1'" 'run hydra plan --help'; return 1 ;;
            *) [ -z "$_cpa_head" ] || { cli_error plan invalid_arguments 'name at most one head' 'run hydra plan --help'; return 1; }; _cpa_head="$1" ;;
        esac
        shift
    done
    # The explicit expert override of the agent-environment guard.
    [ "$_cpa_allow" -eq 0 ] || export HYDRA_PLAN_ALLOW_AGENT=1
    workflow_plan_agent_guard plan 'approve a plan' || return 1
    if [ -z "$_cpa_accept" ] && [ ! -t 0 ]; then
        cli_error plan approval_required 'approving a plan needs a terminal to answer on, or --accept <sha256>' 'run hydra plan approve in your terminal; automation passes the digest hydra plan show --json printed'
        return 1
    fi
    _cpa_branch="$(cmd_plan_head "$_cpa_head")" || return 1
    parallel_head_load "$_cpa_branch" || return 1
    _cpa_head_id="$PARALLEL_HEAD_ID" _cpa_instance="$(sed -n '1p' "$PARALLEL_HEAD_DIR/current-instance" 2>/dev/null || true)"
    hydra_valid_id "$_cpa_instance" || { cli_error plan head_stopped "head $_cpa_branch has no running instance" "resume it with hydra resume $_cpa_branch"; return 1; }
    _cpa_tmp="$(cmd_plan_scratch "$PARALLEL_HEAD_DIR")" || return 1
    if ! cmd_plan_compile "$_cpa_branch" "$_cpa_tmp"; then rm -rf "$_cpa_tmp"; return 1; fi
    if [ -n "$_cpa_accept" ]; then
        if [ "$_cpa_accept" != "$_cpc_digest" ]; then
            rm -rf "$_cpa_tmp"
            cli_error plan digest_mismatch "the plan is not the revision that digest names: it changed since it was reviewed" 'review it again with hydra plan show --json and accept the digest it prints'
            return 1
        fi
    else
        printf 'Proposed by %s, revision %s\n\n' "$_cpa_branch" "$_cpc_revision"
        workflow_plan_tool summary "$_cpa_tmp/compiled.json"
        printf '\nRun revision %s of this plan? [y/N] ' "$_cpc_revision"
        IFS= read -r _cpa_answer || _cpa_answer=""
        case "$_cpa_answer" in
            y|Y|yes|YES|Yes) ;;
            *) rm -rf "$_cpa_tmp"; echo 'Not approved; nothing ran.'; return 1 ;;
        esac
    fi
    # The approval stands only for the revision just shown.
    if [ "$(_event_digest "$_cpc_head_dir/planning/draft.json" 2>/dev/null)" != "$_cpc_draft" ] ||
        workflow_plan_returned "$_cpc_head_dir/planning"; then
        rm -rf "$_cpa_tmp"
        cli_error plan proposal_changed 'the agent published a new revision while you were reviewing; nothing ran' 'review the new revision with hydra plan show'
        return 1
    fi
    if ! cmd_plan_launch "$_cpc_digest" "$_cpa_head_id" "$_cpa_instance" "$_cpa_tmp/compiled.json" "$_cpc_root"; then
        rm -rf "$_cpa_tmp"; return 1
    fi
    rm -rf "$_cpa_tmp"
    printf 'Approved revision %s of the plan from %s. Run %s started.\n' "$_cpc_revision" "$_cpa_branch" "$_cpl_run"
    printf 'Follow it with: hydra plan status %s\nWhen it finishes, review the result with: hydra plan review %s\n' "$_cpl_run" "$_cpl_run"
}

# Usage: cmd_plan_run_dir [<run-id>]
# Prints the run directory of the named run, or of the most recent plan run.
cmd_plan_run_dir() {
    _cprd_runs="$(workflow_runs_dir)" || return 1
    if [ -n "${1:-}" ]; then
        if ! hydra_valid_id "$1" || [ ! -f "$_cprd_runs/$1/compiled.json" ]; then
            cli_error plan run_not_found "no plan run $1" 'run hydra plan status for the most recent plan run'; return 1;
        fi
        printf '%s\n' "$_cprd_runs/$1"; return 0
    fi
    # Creation times are UTC timestamps, so they sort as text.
    _cprd_latest="$(for _cprd_dir in "$_cprd_runs"/run_*; do
        [ -f "$_cprd_dir/compiled.json" ] || continue
        printf '%s\t%s\n' "$(sed -n '1p' "$_cprd_dir/created-at" 2>/dev/null)" "$_cprd_dir"
    done | LC_ALL=C sort | tail -n 1 | cut -f2-)"
    [ -n "$_cprd_latest" ] || { cli_error plan no_run 'no plan has run in this project yet' 'approve a proposed plan with hydra plan approve'; return 1; }
    printf '%s\n' "$_cprd_latest"
}

cmd_plan_status() {
    [ "$#" -le 1 ] || { cli_error plan invalid_arguments 'status takes at most one run ID' 'run hydra plan --help'; return 1; }
    _cpst_dir="$(cmd_plan_run_dir "${1:-}")" || return 1
    _cpst_run="$(basename "$_cpst_dir")"
    cmd_workflow status "$_cpst_run" || return 1
    [ ! -f "$_cpst_dir/away/host" ] || printf '\nThe plan runs on %s%s.\n' "$(sed -n '1p' "$_cpst_dir/away/host")" "$(sed -n '1s/^/ as /p' "$_cpst_dir/away/run" 2>/dev/null)"
    [ ! -f "$_cpst_dir/placed" ] || printf '\nThe plan runs on this computer: %s.\n' "$(sed -n '1p' "$_cpst_dir/placed")"
    case "$(sed -n '1p' "$_cpst_dir/state")" in
        succeeded) printf '\nResult ready: hydra plan review %s\n' "$_cpst_run" ;;
        failed|cancelled|recovery-required)
            if grep -Fq '"type":"run.budget_exhausted"' "$_cpst_dir/events.jsonl" 2>/dev/null; then
                printf '\nThe plan reached its time limit, so Hydra stopped it. Give its steps a longer timeout and run it again.\n'
            fi
            printf '\nThe run did not succeed. hydra plan review %s shows each step and its log.\n' "$_cpst_run" ;;
        waiting-approval) cmd_plan_questions "$_cpst_dir" ;;
        *)
            cmd_plan_questions "$_cpst_dir"
            plan_away_question "$_cpst_dir" || true
            printf '\nStill running. Run hydra plan status %s again to follow it.\n' "$_cpst_run" ;;
    esac
}

# Usage: cmd_plan_open_questions <run-dir>
# Prints the step of each question that has no answer yet.
cmd_plan_open_questions() {
    for _cpoq_step in "$1"/steps/*; do
        [ "$(sed -n '1p' "$_cpoq_step/state" 2>/dev/null)" = waiting-approval ] || continue
        [ ! -d "$1/approvals/$(sed -n '1p' "$_cpoq_step/request-id")/decision" ] || continue
        printf '%s\n' "${_cpoq_step##*/}"
    done
}

# Usage: cmd_plan_questions <run-dir>
# Shows each open question with the commit it is about and how to answer it.
cmd_plan_questions() {
    cmd_plan_open_questions "$1" | while IFS= read -r _cpq_step; do
        _cpq_request="$1/approvals/$(sed -n '1p' "$1/steps/$_cpq_step/request-id")"
        _cpq_head="$(sed -n '1p' "$_cpq_request/head")"
        printf '\nStep %s asks you:\n  %s\n' "$_cpq_step" "$(sed -n '1p' "$_cpq_request/message")"
        printf 'It is about commit %.12s on %s; the plan started from %.12s.\n' "$(sed -n '1p' "$_cpq_request/commit")" "$_cpq_head" "$(sed -n '1p' "$1/base-commit")"
        cmd_plan_review_findings "$1" "$_cpq_step"
        printf 'Answer with: hydra plan decide approve|reject %s --step %s\n' "${1##*/}" "$_cpq_step"
    done
}

# Usage: cmd_plan_review_findings <run-dir> <gate>
# What the reviewer wrote, when the question is about a review.
cmd_plan_review_findings() {
    _cprf_review="$(workflow_plan_tool judges "$1" "$2")" || return 0
    [ -n "$_cprf_review" ] || return 0
    _cprf_file="$1/steps/$_cprf_review/attempt-$(sed -n '1p' "$1/steps/$_cprf_review/authoritative-attempt" 2>/dev/null)/artifacts/review"
    [ -f "$_cprf_file" ] || return 0
    printf 'The review:\n'
    workflow_plan_tool clean "$_cprf_file" | sed -n '1,60s/^/  /p'
    [ "$(wc -l < "$_cprf_file")" -le 60 ] || printf '  [...] (all of it: %s)\n' "$_cprf_file"
}

cmd_plan_decide() {
    _cpdc_action="" _cpdc_run="" _cpdc_step=""
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --step) [ "$#" -ge 2 ] || { cli_error plan invalid_arguments '--step needs a step' 'run hydra plan --help'; return 1; }; _cpdc_step="$2"; shift ;;
            -*) cli_error plan invalid_arguments "unknown option '$1'" 'run hydra plan --help'; return 1 ;;
            approve|reject) [ -z "$_cpdc_action" ] || { cli_error plan invalid_arguments 'give one answer' 'run hydra plan --help'; return 1; }; _cpdc_action="$1" ;;
            *) [ -z "$_cpdc_run" ] || { cli_error plan invalid_arguments 'name at most one run' 'run hydra plan --help'; return 1; }; _cpdc_run="$1" ;;
        esac
        shift
    done
    [ -n "$_cpdc_action" ] || { cli_error plan invalid_arguments 'decide needs approve or reject' 'run hydra plan --help'; return 1; }
    workflow_decision_agent_guard plan || return 1
    _cpdc_dir="$(cmd_plan_run_dir "$_cpdc_run")" || return 1
    _cpdc_run="${_cpdc_dir##*/}"
    if plan_away_question "$_cpdc_dir" >/dev/null; then plan_away_answer "$_cpdc_dir" "$_cpdc_action" "$_cpdc_step"; return; fi
    _cpdc_open="$(cmd_plan_open_questions "$_cpdc_dir")"
    [ -z "$_cpdc_step" ] || _cpdc_open="$(printf '%s\n' "$_cpdc_open" | grep -Fx -e "$_cpdc_step" || true)"
    case "$(printf '%s' "$_cpdc_open" | grep -c .)" in
        0) cli_error plan no_question "run $_cpdc_run asks nothing${_cpdc_step:+ at step $_cpdc_step}" "see hydra plan status $_cpdc_run"; return 1 ;;
        1) ;;
        *) cli_error plan ambiguous_question "several steps ask you something: $(printf '%s' "$_cpdc_open" | tr '\n' ' ')" 'name one with --step'; return 1 ;;
    esac
    _cpdc_request="$(sed -n '1p' "$_cpdc_dir/steps/$_cpdc_open/request-id")"
    _cpdc_commit="$(sed -n '1p' "$_cpdc_dir/approvals/$_cpdc_request/commit")"
    if ! workflow_approval_decide "$_cpdc_dir" "$_cpdc_request" "$_cpdc_action" ""; then
        workflow_approval_wake "$_cpdc_dir" || true
        cli_error plan question_changed "the code changed since step $_cpdc_open asked, or it was answered meanwhile; your answer was not recorded" \
            "the step asks again about the new commit: hydra plan status $_cpdc_run"
        return 1
    fi
    case "$_cpdc_action" in
        approve) printf 'Approved step %s on commit %.12s.' "$_cpdc_open" "$_cpdc_commit" ;;
        reject) printf 'Rejected step %s on commit %.12s.' "$_cpdc_open" "$_cpdc_commit" ;;
    esac
    if workflow_approval_wake "$_cpdc_dir"; then printf ' Follow the run with: hydra plan status %s\n' "$_cpdc_run"
    else printf ' The run could not be continued; resume it with: hydra workflow resume %s\n' "$_cpdc_run"; fi
}

cmd_plan_review() {
    _cpr_run="" _cpr_json=""
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --json) _cpr_json=--json ;;
            -*) cli_error plan invalid_arguments "unknown option '$1'" 'run hydra plan --help'; return 1 ;;
            *) [ -z "$_cpr_run" ] || { cli_error plan invalid_arguments 'name at most one run' 'run hydra plan --help'; return 1; }; _cpr_run="$1" ;;
        esac
        shift
    done
    _cpr_dir="$(cmd_plan_run_dir "$_cpr_run")" || return 1
    git_isolate_config
    _cpr_project="$(state_v2_project_dir "$(sed -n '1p' "$_cpr_dir/project-id")")" || return 1
    workflow_plan_tool review-text "$_cpr_dir" "$_cpr_project" $_cpr_json
}

cmd_plan_policy() {
    _cpp_file="$(workflow_plan_project_policy)" || { cli_error plan not_initialized 'Hydra project identity is unavailable' 'run hydra init'; return 1; }
    case "${1:-}" in
        '')
            [ "$#" -le 1 ] || cli_invalid plan "unexpected argument '$2'" || return 1
            printf 'Plan policy for this project (%s):\n' "$_cpp_file"
            workflow_plan_tool policy-text "$_cpp_file" || return 1
            printf '  Steps that name no agent: %s (hydra agent default --steps)\n' "$(profile_default default-step-profile || echo 'the agent that wrote the plan')"
            printf 'Every plan is checked against it when it is proposed and when you approve it.\n'
            printf 'Change it with hydra plan policy --allow-tool <tool> | --remove-tool <tool> | --steps <n> | --minutes <n> | --heads <n> | --review <profile>|off | --rounds <n> | --protect <path> | --unprotect <path> | --push <branch>|off | --reset.\n'
            ;;
        --json) [ "$#" -eq 1 ] || cli_invalid plan "unexpected argument '$2'" || return 1; cat "$_cpp_file" ;;
        --allow-tool|--remove-tool)
            [ "$#" -eq 2 ] || { cli_error plan invalid_arguments "$1 needs one tool name" 'run hydra plan --help'; return 1; }
            workflow_plan_agent_guard plan 'change the plan policy' || return 1
            if [ "$1" = --allow-tool ]; then _cpp_action=allow; else _cpp_action=remove; fi
            _cpp_new="$(workflow_plan_tool policy-tool "$_cpp_file" "$_cpp_action" "$2")" || return 1
            state_v2_write_scalar "$_cpp_file" "$_cpp_new" || return 1
            workflow_plan_tool policy-text "$_cpp_file"
            ;;
        --steps|--minutes|--heads)
            workflow_plan_agent_guard plan 'change the plan policy' || return 1
            _cpp_count=$#
            while [ "$_cpp_count" -gt 0 ]; do
                case "$1" in --steps|--minutes|--heads) ;; *) cli_invalid plan "unexpected argument '$1'" || return 1 ;; esac
                [ "$_cpp_count" -ge 2 ] || { cli_error plan invalid_arguments "$1 needs one number" 'run hydra plan --help'; return 1; }
                # Rotate the pair to the end, without the option's dashes.
                _cpp_limit="${1#--}"
                set -- "$@" "$_cpp_limit" "$2"
                shift 2
                _cpp_count=$((_cpp_count - 2))
            done
            if ! _cpp_new="$(workflow_plan_tool policy-limit "$_cpp_file" "$@")"; then
                cli_error plan invalid_arguments 'a limit is a whole number: 1 to 16 steps, 1 to 1440 minutes, 1 to 64 heads' 'run hydra plan policy'
                return 1
            fi
            state_v2_write_scalar "$_cpp_file" "$_cpp_new" || return 1
            workflow_plan_tool policy-text "$_cpp_file"
            ;;
        --review)
            [ "$#" -eq 2 ] || { cli_error plan invalid_arguments '--review needs one agent profile, or off' 'run hydra plan --help'; return 1; }
            workflow_plan_agent_guard plan 'change the plan policy' || return 1
            _cpp_new="$(workflow_plan_tool policy-review "$_cpp_file" "$2")" || return 1
            state_v2_write_scalar "$_cpp_file" "$_cpp_new" || return 1
            workflow_plan_tool policy-text "$_cpp_file"
            ;;
        --push)
            [ "$#" -eq 2 ] || { cli_error plan invalid_arguments '--push needs a branch, a pattern such as hydra/*, or off' 'run hydra plan --help'; return 1; }
            workflow_plan_agent_guard plan 'change the plan policy' || return 1
            _cpp_new="$(workflow_plan_tool policy-push "$_cpp_file" "$2")" || return 1
            state_v2_write_scalar "$_cpp_file" "$_cpp_new" || return 1
            workflow_plan_tool policy-text "$_cpp_file"
            ;;
        --rounds)
            [ "$#" -eq 2 ] || { cli_error plan invalid_arguments '--rounds needs one number' 'run hydra plan --help'; return 1; }
            workflow_plan_agent_guard plan 'change the plan policy' || return 1
            _cpp_new="$(workflow_plan_tool policy-rounds "$_cpp_file" "$2")" || return 1
            state_v2_write_scalar "$_cpp_file" "$_cpp_new" || return 1
            workflow_plan_tool policy-text "$_cpp_file"
            ;;
        --protect|--unprotect)
            [ "$#" -eq 2 ] || { cli_error plan invalid_arguments "$1 needs one path" 'run hydra plan --help'; return 1; }
            workflow_plan_agent_guard plan 'change the plan policy' || return 1
            if [ "$1" = --protect ]; then _cpp_action=add; else _cpp_action=remove; fi
            _cpp_new="$(workflow_plan_tool policy-protect "$_cpp_file" "$_cpp_action" "$2")" || return 1
            state_v2_write_scalar "$_cpp_file" "$_cpp_new" || return 1
            workflow_plan_tool policy-text "$_cpp_file"
            ;;
        --reset)
            [ "$#" -eq 1 ] || cli_invalid plan "unexpected argument '$2'" || return 1
            workflow_plan_agent_guard plan 'change the plan policy' || return 1
            state_v2_write_scalar "$_cpp_file" "$(workflow_plan_local_policy "")" || return 1
            workflow_plan_tool policy-text "$_cpp_file"
            ;;
        *) cli_error plan invalid_arguments "unknown option '$1'" 'run hydra plan --help'; return 1 ;;
    esac
}

cmd_plan() {
    _cp_action="${1:-}"
    case "$_cp_action" in
        show|approve|status|decide|review|policy) _load_lib workflow_plan_proposal; shift ;;
        hosts) shift ;;
    esac
    case "$_cp_action" in
        schema)
            [ "$#" -eq 1 ] || { cli_error plan invalid_arguments 'schema takes no arguments' 'run hydra plan schema'; return 1; }
            cmd_plan_schema
            ;;
        propose) cmd_workflow_plan "$@" ;;
        show) cmd_plan_show "$@" ;;
        approve) cmd_plan_approve "$@" ;;
        status) cmd_plan_status "$@" ;;
        decide) cmd_plan_decide "$@" ;;
        review) cmd_plan_review "$@" ;;
        policy) cmd_plan_policy "$@" ;;
        hosts) cmd_plan_hosts "$@" ;;
        ''|-h|--help)
            cmd_plan_usage
            [ -n "$_cp_action" ]
            ;;
        *)
            cli_error plan invalid_arguments "unknown plan command '$_cp_action'" 'run hydra plan --help'
            return 1
            ;;
    esac
}

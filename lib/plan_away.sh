#!/bin/sh
# Plans that another computer does (src/fleet/away). On that computer,
# cmd_fleet_away starts the plan that arrived in <dir>,
# $HYDRA_HOME/fleet/away/<id>, as an ordinary plan run of the project, and
# tells how it goes. On this one, plan_away_place chooses the computer when a
# plan is started.

# Usage: plan_away_refuse <message>
# What the other side shows the user.
plan_away_refuse() { printf 'Error: %s\n' "$1" >&2; return 1; }

# Usage: plan_away_git <argument>...
# Git in the project, without the user's own hooks.
plan_away_git() { git -c core.hooksPath=/dev/null "$@"; }

# Usage: plan_away_run <dir>
# Prints the directory of the plan's run. A run that started after the wait
# for it ended is recorded now.
plan_away_run() {
    if [ ! -f "$1/run-dir" ]; then
        [ -f "$1/launch" ] || return 1
        _par_run="$(workflow_plan_launch_status "$(sed -n '1p' "$1/launch")" | sed -n '2p' | cut -f4)"
        case "$_par_run" in run_*) ;; *) return 1 ;; esac
        state_v2_write_scalar "$1/run-dir" "$(workflow_runs_dir)/$_par_run" || return 1
    fi
    sed -n '1p' "$1/run-dir"
}

# Usage: plan_away_start <dir> <commit>
# Starting twice is starting once: a request whose answer was lost comes again.
plan_away_start() (
    ! plan_away_run "$1" >/dev/null || exit 0
    _pas_lock="${1##*/}" _pas_tree="$1/tree"
    acquire_lock "$_pas_lock" 'start a plan' 4800 || { plan_away_refuse 'this plan is already being started'; exit 1; }
    trap 'release_lock "$_pas_lock"' EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM
    ! plan_away_run "$1" >/dev/null || exit 0
    if [ -f "$1/source.bundle" ]; then
        git bundle unbundle "$1/source.bundle" >/dev/null || { plan_away_refuse 'Git could not read the commits of this plan'; exit 1; }
        rm -f "$1/source.bundle"
    fi
    # Refs keep the plan's first commit while its branches come and go.
    git update-ref "refs/hydra/away-source/$_pas_lock" "$2" || { plan_away_refuse 'the commit of this plan did not arrive'; exit 1; }
    if [ ! -d "$_pas_tree" ]; then
        plan_away_git worktree prune
        plan_away_git worktree add --quiet --detach "$_pas_tree" "$2" || { plan_away_refuse 'Git could not check out the commit of this plan'; exit 1; }
    fi
    rm -f "$1/bound.json"
    if ! _pas_digest="$(cd "$_pas_tree" && workflow_plan_tool away-rebind "$1/compiled.json" "$_pas_tree" "$1/bound.json")"; then
        plan_away_refuse "the plan does not fit this computer: $(printf '%s\n' "$_pas_digest" | sed -n 's/.*"message":"\(\([^"\\]\|\\.\)*\)".*/\1/p' | sed 's/\\//g')"
        exit 1
    fi
    state_v2_write_scalar "$1/launch" "$_pas_digest" || exit 1
    # It was placed here: it does not go on to yet another computer.
    HYDRA_PLAN_HOST=local cmd_plan_launch "$_pas_digest" "" "" "$1/bound.json" "$_pas_tree" || exit 1
    plan_away_run "$1" >/dev/null
)

# Usage: plan_away_line <text>
# Text of several lines as one: \n stands for the end of a line. Whatever a
# terminal could act on is left out.
plan_away_line() {
    LC_ALL=C tr -d '\000-\010\013-\037\177' | sed 's/\\/\\\\/g; s/	/    /g' |
        awk '{ total += length($0) + 2; if (total > 6000) exit; printf "%s%s", (NR > 1 ? "\\n" : ""), $0 }'
}

# Usage: plan_away_steps <run-dir> <state>
# The steps in that state, in one line.
plan_away_steps() {
    for _past_step in "$1"/steps/*; do
        [ "$(sed -n '1p' "$_past_step/state" 2>/dev/null)" = "$2" ] || continue
        printf '%s\n' "${_past_step##*/}"
    done | awk '{ printf "%s%s", (NR > 1 ? ", " : ""), $0 }'
}

# Usage: plan_away_problem <run-dir>
# The first failed step and the end of its output.
plan_away_problem() {
    _pap_step="$(plan_away_steps "$1" failed)"
    _pap_step="${_pap_step%%,*}"
    if [ -z "$_pap_step" ]; then
        printf 'No step failed; hydra plan review %s on that computer shows the run.' "${1##*/}"
        return 0
    fi
    _pap_attempt="$1/steps/$_pap_step/attempt-$(sed -n '1p' "$1/steps/$_pap_step/attempts" 2>/dev/null || true)"
    {
        printf 'Step %s failed there:\n' "$_pap_step"
        # Tests report on either.
        tail -n 25 "$_pap_attempt/stdout" 2>/dev/null
        tail -n 25 "$_pap_attempt/stderr" 2>/dev/null
    } | plan_away_line
}

# Usage: plan_away_status <dir>
# One "name<TAB>value" line for each thing there is to say.
plan_away_status() {
    if ! _pat_run="$(plan_away_run "$1")"; then
        case "$(workflow_plan_launch_status "$(sed -n '1p' "$1/launch" 2>/dev/null)" 2>/dev/null | sed -n '2p' | cut -f3)" in
            starting|unknown) printf 'state\tstarting\n' ;;
            *) plan_away_refuse 'this plan was never started here' ;;
        esac
        return
    fi
    _pat_state="$(sed -n '1p' "$_pat_run/state")"
    printf 'run\t%s\n' "${_pat_run##*/}"
    case "$_pat_state" in
        succeeded|cancelled) printf 'state\t%s\n' "$_pat_state"; return 0 ;;
        # Only a person at that computer can say how a run in this state goes on.
        failed|recovery-required) printf 'state\tfailed\nproblem\t%s\n' "$(plan_away_problem "$_pat_run")"; return 0 ;;
    esac
    printf 'state\trunning\n'
    _pat_steps="$(plan_away_steps "$_pat_run" running)"
    [ -z "$_pat_steps" ] || printf 'step\t%s\n' "$_pat_steps"
    _pat_question="$(cmd_plan_open_questions "$_pat_run" | sed -n '1p')"
    [ -n "$_pat_question" ] || return 0
    _pat_request="$_pat_run/approvals/$(sed -n '1p' "$_pat_run/steps/$_pat_question/request-id")"
    printf 'question_step\t%s\nquestion\t%s\n' "$_pat_question" "$(sed -n '1p' "$_pat_request/message" | tr '\t' ' ')"
    printf 'about\tcommit %.12s on branch %s\n' "$(sed -n '1p' "$_pat_request/commit")" "$(sed -n '1p' "$_pat_request/head")"
    _pat_review="$(cmd_plan_review_findings "$_pat_run" "$_pat_question" | sed 's/^  //' | plan_away_line)"
    [ -z "$_pat_review" ] || printf 'review\t%s\n' "$_pat_review"
}

# Usage: plan_away_result <dir>
# Packs the commits the checks passed on, from the plan's first commit on.
plan_away_result() {
    _pae_run="$(plan_away_run "$1")" || { plan_away_refuse 'this plan was never started here'; return 1; }
    _pae_worker="$(sed -n '1p' "$_pae_run/result-head")"
    if ! _pae_commit="$(workflow_plan_tool verified-commit "$_pae_run" "$_pae_worker")"; then
        plan_away_refuse "the plan has no checked commit; hydra plan review ${_pae_run##*/} there shows why"
        return 1
    fi
    _pae_commit="$(printf '%s\n' "$_pae_commit" | cut -f1)"
    _pae_ref="refs/hydra/away-result/${1##*/}"
    # Git refuses to pack no commits at all.
    if ! git update-ref "$_pae_ref" "$_pae_commit" ||
        { [ "$_pae_commit" != "$(git rev-parse "refs/hydra/away-source/${1##*/}")" ] &&
            ! git bundle create "$1/result.bundle" "$_pae_ref" "^refs/hydra/away-source/${1##*/}" >/dev/null 2>&1; }; then
        plan_away_refuse 'Git could not pack the result'
        return 1
    fi
    printf 'commit\t%s\n' "$_pae_commit"
}

# Usage: plan_away_decide <dir> <approve|reject> <step>
plan_away_decide() {
    _pad_run="$(plan_away_run "$1")" || { plan_away_refuse 'this plan was never started here'; return 1; }
    # The user answered on the computer the plan came from.
    HYDRA_PLAN_ALLOW_AGENT=1 cmd_plan_decide "$2" "${_pad_run##*/}" --step "$3" >/dev/null
}

plan_away_cancel() {
    _pac_run="$(plan_away_run "$1")" || return 0
    case "$(sed -n '1p' "$_pac_run/state")" in succeeded|failed|cancelled|recovery-required) return 0 ;; esac
    cmd_workflow cancel "${_pac_run##*/}" >/dev/null || true
    [ "$(sed -n '1p' "$_pac_run/state")" != running ]
}

# Usage: plan_away_done <dir>
# The other side has what it needs. A result that arrived needs no heads here;
# after a failure they stay, because they show what happened.
plan_away_done() {
    _pao_run="$(plan_away_run "$1")" || return 0
    if [ "$(sed -n '1p' "$_pao_run/state")" = succeeded ]; then
        workflow_plan_tool heads "$_pao_run/compiled.json" | while IFS= read -r _pao_head; do
            (HYDRA_NONINTERACTIVE=1 "$HYDRA_BIN_PATH" kill --force --protect-untracked "$_pao_head") >/dev/null 2>&1 </dev/null || continue
            # The next plan may use the same names; commits that are in the
            # result are kept where the plan came from.
            ! git merge-base --is-ancestor "refs/heads/$_pao_head" "refs/hydra/away-result/${1##*/}" 2>/dev/null ||
                git branch -D "$_pao_head" >/dev/null 2>&1 || true
        done
        git update-ref -d "refs/hydra/away-result/${1##*/}" || true
    fi
    [ ! -d "$1/tree" ] || plan_away_git worktree remove --force "$1/tree" >/dev/null 2>&1 || true
    git update-ref -d "refs/hydra/away-source/${1##*/}" || true
    rm -f "$1/result.bundle" "$1/source.bundle"
}

# Usage: plan_away_asked <run-dir>
# On the computer a plan came from: the plan asks the user something.
plan_away_asked() {
    [ -f "$1/away/question-step" ] || return 2
    _load_lib workflow_plan_notify
    workflow_plan_notify "$1" "$(sed -n '1p' "$1/away/question-step")" approval.requested
}

# Usage: cmd_fleet_away <operation> <dir> [<word> [<step>]]
# Internal: hydra-fleet calls it for a request from another computer, in the
# project, with a directory it checked.
cmd_fleet_away() {
    [ "$#" -ge 2 ] || return 2
    if [ "$1" = asked ]; then plan_away_asked "$2"; return; fi
    case "${2#"$HYDRA_HOME/fleet/away/away_"}" in "$2"|*/*) return 2 ;; esac
    _load_libs workflow_plan_launch
    # An agent's environment is not the reason for what the user asked for.
    unset HYDRA_HEAD_ID HYDRA_INSTANCE_ID HYDRA_WORKFLOW_STEP
    case "$1:$#" in
        start:3) plan_away_start "$2" "$3" ;;
        status:2) plan_away_status "$2" ;;
        result:2) plan_away_result "$2" ;;
        decide:4) plan_away_decide "$2" "$3" "$4" ;;
        cancel:2) plan_away_cancel "$2" ;;
        done:2) plan_away_done "$2" ;;
        *) return 2 ;;
    esac
}

# Usage: plan_away_place <launch-dir> <digest>
# Chooses the computer for the plan being started and sets _pap_plan and
# _pap_digest, the plan that runs here: the approved one, or the one that
# follows it on another computer. HYDRA_PLAN_HOST says what the plan's own
# host would, when it was looked at already.
plan_away_place() {
    _pap_plan="$1/compiled.json" _pap_digest="$2"
    _pap_host="${HYDRA_PLAN_HOST:-}"
    [ -n "$_pap_host" ] || _pap_host="$(workflow_plan_tool plan-host "$_pap_plan")" || { printf '%s\n' "$_pap_host"; return 1; }
    case "$_pap_host" in -|local) return 0 ;; esac
    _pap_root="$(get_repo_root)" || return 1
    _pap_place="$(workflow_plan_tool away-place "$_pap_plan" "$_pap_host" "$_pap_root" "$(workflow_runs_dir)")" || { printf '%s\n' "$_pap_place"; return 1; }
    case "$_pap_place" in
        "local	"*) state_v2_write_scalar "$1/placed" "$(printf '%s\n' "$_pap_place" | cut -f2-)"; return ;;
    esac
    hydra_private_mkdir "$1/away" &&
        state_v2_write_scalar "$1/away/host" "$_pap_place" &&
        state_v2_write_scalar "$1/away/plan" "$2" || return 1
    _pap_digest="$(workflow_plan_tool away-plan "$_pap_plan" "$_pap_place" "$_pap_root" "$1/away/run.json")" || { printf '%s\n' "$_pap_digest"; return 1; }
    _pap_plan="$1/away/run.json"
}

# Usage: plan_away_record <launch-dir> <run-dir>
# The run keeps the approved plan, whose digest names it to the user, and why
# a plan for any computer stayed here.
plan_away_record() {
    [ ! -f "$1/placed" ] || cp "$1/placed" "$2/placed" || return 1
    [ -d "$1/away" ] || return 0
    hydra_private_mkdir "$2/away" &&
        cp "$1/compiled.json" "$2/away/compiled.json" &&
        cp "$1/away/host" "$1/away/plan" "$2/away/"
}

# Usage: plan_away_question <run-dir>
# Shows what the plan asks on the other computer, or fails when nothing.
plan_away_question() {
    [ -f "$1/away/question" ] && [ ! -f "$1/away/decision" ] || return 1
    printf '\nStep %s asks you, on %s:\n  %s\n' "$(sed -n '1p' "$1/away/question-step")" "$(sed -n '1p' "$1/away/host")" "$(sed -n '1p' "$1/away/question")"
    printf 'It is about %s there.\n' "$(sed -n '1p' "$1/away/about")"
    [ ! -s "$1/away/review" ] || sed 's/^/  /' "$1/away/review"
    printf 'Answer with: hydra plan decide approve|reject %s\n' "${1##*/}"
}

# Usage: plan_away_answer <run-dir> <approve|reject> [<step>]
# Leaves the answer for the step that follows the plan, which passes it on.
plan_away_answer() {
    _paa_step="$(sed -n '1p' "$1/away/question-step")" _paa_host="$(sed -n '1p' "$1/away/host")"
    if [ -n "$3" ] && [ "$3" != "$_paa_step" ]; then
        cli_error plan no_question "run ${1##*/} asks nothing at step $3" "see hydra plan status ${1##*/}"
        return 1
    fi
    case "$(sed -n '1p' "$1/state")" in
        running) ;;
        *) cli_error plan no_question "run ${1##*/} has ended here" "see hydra plan status ${1##*/}"; return 1 ;;
    esac
    state_v2_write_scalar "$1/away/decision" "$2" || return 1
    case "$2" in approve) _paa_did=Approved ;; *) _paa_did=Rejected ;; esac
    printf '%s step %s; %s gets your answer now. Follow the run with: hydra plan status %s\n' "$_paa_did" "$_paa_step" "$_paa_host" "${1##*/}"
}

#!/bin/sh
# What a plan on another computer (src/fleet/away) asks the user here, for the
# commands that are still shell.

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

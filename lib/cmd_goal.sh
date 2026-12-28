#!/bin/sh
# hydra goal: standing goals. A goal is something that has to stay true of the
# project, with criteria that carry commands, as the goal of an epic has them.
# Hydra measures them on a timer on the commit the user's checkout is at, and
# an agent starts when one fails, through a wake named goal-<name>. Records
# are in the project's state directory, goals/<name>/: goal.json, every, and
# after a measurement latest ("commit<TAB>branch<TAB>time"), event (what the
# wake reads; empty when the goal holds) and goal/<commit>/ with the results.
# What is checked and printed is native (src/fleet/plan/epic_standing.c).

cmd_goal_usage() {
    printf '%s\n' \
        'Usage: hydra goal add <name> <goal.json> --every <N>m|<N>h|<N>d [--install] [--profile <profile>]' \
        '       hydra goal list' \
        '       hydra goal status <name> [--json]' \
        '       hydra goal check <name>          measure now, and wait for it' \
        '       hydra goal remove <name>' \
        '' \
        'A standing goal is something that has to stay true of the project. goal.json says what,' \
        'and how to tell:' \
        '  {"goal": "The app builds and its tests pass",' \
        '   "done_when": [{"id": "tests", "criterion": "The tests pass", "run": ["make", "test"]}]}' \
        'done_when is as in an epic (hydra epic schema): 1 to 32 criteria, each with a command' \
        'that the plan policy allows, and optionally a timeout in seconds.' \
        '' \
        'Hydra runs the commands at that interval on the commit your checkout is at, in a' \
        'checkout of its own. When one fails, an agent starts in a head of its own, finds out' \
        'why and publishes a plan or an epic that makes the goal hold again; you approve it.' \
        'The same criteria failing on the same commit start one agent, and one works at a time.' \
        '--every needs a timer: --install sets it up, or see hydra schedule status wake-goal-<name>.' \
        'hydra wake status goal-<name> shows the agents it started.'
}

# Usage: goal_dir <name>
# Sets _gd_dir to the records of the goal; refuses a name that is none.
goal_dir() {
    case "$1" in ''|*[!a-z0-9-]*|[!a-z]*|*-|*--*) cli_invalid goal 'a goal has a name of 1 to 40 lowercase letters, digits and single hyphens that starts with a letter' || return 1 ;; esac
    [ "${#1}" -le 40 ] || { cli_invalid goal 'a goal has a name of 1 to 40 lowercase letters, digits and single hyphens that starts with a letter' || return 1; }
    _gd_project="$(hydra_get_project_id)" || { cli_error goal not_initialized 'Hydra project identity is unavailable' 'run hydra init'; return 1; }
    _gd_dir="$(state_v2_project_dir "$_gd_project")/goals/$1"
}

# Usage: goal_known <name>
goal_known() {
    goal_dir "$1" || return 1
    [ -f "$_gd_dir/goal.json" ] || { cli_error goal goal_not_found "there is no goal named $1" 'see hydra goal list'; return 1; }
}

# Usage: goal_measure <goal-dir> [<lock tries>]
# Runs the criteria's commands on the commit the user's checkout is at, and
# notes the result and the event for the wake. When another measurement runs
# and the tries are used up, nothing is done and the status is 2.
goal_measure() (
    unset HYDRA_HEAD_ID HYDRA_INSTANCE_ID HYDRA_WORKFLOW_STEP HYDRA_PLAN_ALLOW_AGENT HYDRA_EPIC_PART HYDRA_PLAN_HOST
    _gm_lock="goal_$(hydra_get_project_id)_${1##*/}"
    acquire_lock "$_gm_lock" 'measure a standing goal' "${2:-20}" || exit 2
    trap 'release_lock "$_gm_lock"' EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM
    # The goal may have been removed while this waited.
    [ -f "$1/goal.json" ] || exit 0
    _gm_root="$(epic_checkout)" && _gm_commit="$(git -C "$_gm_root" rev-parse --verify --quiet 'HEAD^{commit}')" || exit 1
    _gm_branch="$(git -C "$_gm_root" branch --show-current 2>/dev/null || true)"
    [ -n "$_gm_branch" ] || _gm_branch='no branch'
    # The results of the measurement before stay until this one is complete.
    _gm_records="$1/goal/$_gm_commit" _gm_new="$1/goal/.measuring"
    rm -rf "$_gm_new"
    hydra_private_mkdir "$1/goal" && hydra_private_mkdir "$_gm_new" || exit 1
    epic_goal_tree "$1" "$_gm_commit" > "$_gm_new/.checkout.log" 2>&1 || { echo "Git could not check out commit $_gm_commit to measure the goal" >&2; exit 1; }
    workflow_plan_tool epic-measure "$1/goal.json" "$1/goal/tree" "$_gm_new" > "$_gm_new/.results" 2> "$_gm_new/.errors" < /dev/null || exit 1
    rm -rf "$_gm_records"
    mv "$_gm_new" "$_gm_records" || exit 1
    workflow_plan_tool epic-standing-event "$1/goal.json" "$_gm_records" "${1##*/}" "$_gm_commit" "$_gm_branch" > "$1/event.tmp" && mv "$1/event.tmp" "$1/event" || exit 1
    state_v2_write_scalar "$1/latest" "$(printf '%s\t%s\t%s' "$_gm_commit" "$_gm_branch" "$(date +%s)")" || exit 1
    # Only the latest measurement is kept.
    for _gm_old in "$1"/goal/*/; do
        case "${_gm_old%/}" in "$_gm_records"|"$1/goal/tree") ;; *) rm -rf "${_gm_old%/}" ;; esac
    done
)

# Usage: goal_forget <goal-dir>
# Removes the records of a goal and the checkout it was measured in. A
# measurement that runs is waited for, or it would write them again.
goal_forget() (
    _gf_lock="goal_$(hydra_get_project_id)_${1##*/}"
    acquire_lock "$_gf_lock" 'remove a standing goal' 6000 || exit 1
    trap 'release_lock "$_gf_lock"' EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM
    git -C "$(epic_checkout)" worktree remove --force "$1/goal/tree" > /dev/null 2>&1 || true
    rm -rf "$1"
    git -C "$(epic_checkout)" worktree prune > /dev/null 2>&1 || true
)

# hydra goal add <name> <goal.json> --every <interval> [--install] [--profile <profile>]
cmd_goal_add() (
    _cga_name="" _cga_file="" _cga_every="" _cga_install="" _cga_profile=""
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --every|--profile)
                [ "$#" -ge 2 ] || { cli_invalid goal "$1 needs a value" || exit 1; }
                if [ "$1" = --every ]; then _cga_every="$2"; else _cga_profile="$2"; fi
                shift ;;
            --install) _cga_install=1 ;;
            -*) cli_invalid goal "unknown option '$1'" || exit 1 ;;
            *)
                if [ -z "$_cga_name" ]; then _cga_name="$1"
                elif [ -z "$_cga_file" ]; then _cga_file="$1"
                else cli_invalid goal 'add takes a name and one file' || exit 1; fi ;;
        esac
        shift
    done
    workflow_plan_agent_guard goal 'set up a standing goal' 'add it from your own terminal' || exit 1
    [ -n "$_cga_file" ] || { cli_invalid goal 'add needs a name and the file of the goal' || exit 1; }
    [ -n "$_cga_every" ] || { cli_invalid goal '--every says how often the goal is measured, such as 1h, and is required' || exit 1; }
    goal_dir "$_cga_name" || exit 1
    [ ! -e "$_gd_dir" ] || { cli_error goal already_exists "a goal named $_cga_name exists already" "see hydra goal status $_cga_name, or remove it with hydra goal remove $_cga_name"; exit 1; }
    hydra_private_mkdir "${_gd_dir%/*}" || exit 1
    _cga_tmp="$(mktemp -d "${_gd_dir%/*}/.add.XXXXXX")" || exit 1
    trap 'rm -rf "$_cga_tmp"' EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM
    _load_lib workflow_plan_proposal
    if ! workflow_plan_tool epic-standing-read "$_cga_file" > "$_cga_tmp/goal.json"; then
        echo 'The goal was not added:' >&2
        workflow_plan_diagnostics < "$_cga_tmp/goal.json" >&2
        exit 1
    fi
    workflow_plan_head_policy "${_gd_dir%/goals/*}/heads/" "$_cga_tmp" || exit 1
    if ! workflow_plan_tool epic-tools "$_cga_tmp/goal.json" "$_cga_tmp/policy.json" > "$_cga_tmp/check.json" 2>&1; then
        echo 'The goal was not added; its criteria do not pass the project'"'"'s plan policy:' >&2
        workflow_plan_diagnostics < "$_cga_tmp/check.json" >&2
        exit 1
    fi
    rm -f "$_cga_tmp/policy.json" "$_cga_tmp/check.json"
    state_v2_write_scalar "$_cga_tmp/every" "$_cga_every" || exit 1
    mv "$_cga_tmp" "$_gd_dir" || exit 1
    _cga_do="The standing goal $_cga_name of this repository does not hold any more. Hydra measures it every $_cga_every, and the event below names the criteria that fail and their commands. First run hydra goal status $_cga_name: when every criterion holds again, say so and stop. Otherwise find out why they fail. Change nothing yourself. Publish a plan that makes them hold again with hydra plan propose, or an epic with hydra epic propose when it takes several plans, and use the failing commands as its checks. The user approves it."
    # The wake checks once when it is added, which starts the first measurement.
    if ! "$HYDRA_BIN_PATH" wake add "goal-$_cga_name" --check "'$(printf '%s' "$HYDRA_BIN_PATH" | sed "s/'/'\\\\''/g")' goal --events $_cga_name" \
        --every "$_cga_every" ${_cga_install:+--install} ${_cga_profile:+--profile "$_cga_profile"} --at-once 1 --do "$_cga_do" > "$_gd_dir/wake.log" 2>&1; then
        _cga_why="$(sed -n 's/^Error: //p' "$_gd_dir/wake.log" | sed -n '1p')"
        goal_forget "$_gd_dir"
        cli_error goal wake_failed "the goal was not added: ${_cga_why:-its timer could not be set up}" 'run hydra goal --help'
        exit 1
    fi
    rm -f "$_gd_dir/wake.log"
    printf 'Goal %s added. Hydra measures it every %s on the commit your checkout is at, and starts an agent when a criterion fails.\n' "$_cga_name" "$_cga_every"
    [ -n "$_cga_install" ] || printf 'No timer runs it yet: hydra schedule install wake-goal-%s\n' "$_cga_name"
    printf 'The first measurement runs now: hydra goal status %s\n' "$_cga_name"
)

# hydra goal status <name> [--json]
cmd_goal_status() {
    _cgs_name="" _cgs_json=0
    for _cgs_word in "$@"; do
        case "$_cgs_word" in
            --json|-j) _cgs_json=1 ;;
            -*) cli_invalid goal "unknown option '$_cgs_word'" || return 1 ;;
            *) [ -z "$_cgs_name" ] || { cli_invalid goal 'status takes one goal' || return 1; }; _cgs_name="$_cgs_word" ;;
        esac
    done
    goal_known "$_cgs_name" || return 1
    _cgs_commit="" _cgs_branch="" _cgs_at=0 _cgs_records=""
    if [ -f "$_gd_dir/latest" ]; then
        IFS="$(printf '\t')" read -r _cgs_commit _cgs_branch _cgs_at < "$_gd_dir/latest" || true
        _cgs_records="$_gd_dir/goal/$_cgs_commit"
    fi
    _cgs_every="$(sed -n '1p' "$_gd_dir/every" 2>/dev/null || true)"
    if [ "$_cgs_json" -eq 1 ]; then
        workflow_plan_tool epic-standing-json "$_gd_dir/goal.json" "$_cgs_records" "$_cgs_name" "$_cgs_commit" "$_cgs_branch" "${_cgs_at:-0}" "$_cgs_every"
        return
    fi
    workflow_plan_tool epic-standing-rows "$_gd_dir/goal.json" "$_cgs_records" > "$_gd_dir/rows.tmp" || { rm -f "$_gd_dir/rows.tmp"; return 1; }
    awk -F '\t' -v name="$_cgs_name" -v every="$_cgs_every" -v commit="$_cgs_commit" -v branch="$_cgs_branch" -v at="$_cgs_at" -v now="$(date +%s)" -v records="$_cgs_records" '
        $1 == "G" { printf "Goal %s: %s\nMeasured every %s. Its timer and the agents it started: hydra wake status goal-%s\n", name, $2, every, name; next }
        { total++; pass += $1 == "pass"; row[total] = sprintf("  %-4s  %s  %s%s", $1, $2, $4, $1 == "fail" ? " (" $3 "; its output: " records "/" $2 ".log)" : "") }
        END {
            if (commit == "") print "Not measured yet."
            else {
                age = now - at
                ago = age < 120 ? "just now" : age < 7200 ? int(age / 60) " minutes ago" : age < 172800 ? int(age / 3600) " hours ago" : int(age / 86400) " days ago"
                printf "Measured %s on %s at commit %s: %d of %d criteria hold\n", ago, branch, substr(commit, 1, 12), pass, total
            }
            for (i = 1; i <= total; i++) print row[i]
        }' "$_gd_dir/rows.tmp"
    rm -f "$_gd_dir/rows.tmp"
}

# hydra goal list [--json]
cmd_goal_list() {
    _cgl_json=0
    for _cgl_word in "$@"; do
        case "$_cgl_word" in --json|-j) _cgl_json=1 ;; *) cli_invalid goal 'list takes no arguments' || return 1 ;; esac
    done
    goal_dir x || return 1
    _cgl_names=""
    for _cgl_file in "${_gd_dir%/*}"/*/goal.json; do
        [ -f "$_cgl_file" ] || continue
        _cgl_name="${_cgl_file%/goal.json}"
        _cgl_names="$_cgl_names ${_cgl_name##*/}"
    done
    if [ "$_cgl_json" -eq 1 ]; then
        _cgl_data=""
        for _cgl_name in $_cgl_names; do _cgl_data="$_cgl_data${_cgl_data:+,}\"$_cgl_name\""; done
        json_success 'goal list' "{\"goals\":[$_cgl_data]}"
        return
    fi
    [ -n "$_cgl_names" ] || { echo 'No standing goals. Add one with hydra goal add; see hydra goal --help'; return 0; }
    for _cgl_name in $_cgl_names; do
        cmd_goal_status "$_cgl_name" | sed -n '1p;3p'
    done
}

# hydra goal check <name>
cmd_goal_check() {
    [ "$#" -eq 1 ] || { cli_invalid goal 'check takes one goal' || return 1; }
    goal_known "$1" || return 1
    # A measurement under way is waited for, for as long as its checks may take.
    if ! goal_measure "$_gd_dir" 1728000; then
        cli_error goal not_measured 'the criteria of the goal could not all be run' "see the files in $_gd_dir/goal"
        return 1
    fi
    cmd_goal_status "$1"
}

# hydra goal remove <name>
cmd_goal_remove() {
    [ "$#" -eq 1 ] || { cli_invalid goal 'remove takes one goal' || return 1; }
    workflow_plan_agent_guard goal 'remove a standing goal' 'remove it from your own terminal' || return 1
    goal_known "$1" || return 1
    "$HYDRA_BIN_PATH" wake remove "goal-$1" > /dev/null 2>&1 || true
    goal_forget "$_gd_dir" || { cli_error goal busy "the goal $1 is being measured" 'try again when hydra goal status shows the result'; return 1; }
    printf 'Removed the goal %s, its timer and its measurements. Heads its agents work in are kept.\n' "$1"
}

# Internal, hydra goal --events <name>: what the wake of the goal reads at
# each check. It prints the event of the latest measurement, and starts the
# next one in a process of its own, because a check has two minutes and the
# commands of a goal may take longer.
cmd_goal_events() {
    goal_known "$1" || return 1
    cat "$_gd_dir/event" 2>/dev/null || true
    (
        unset HYDRA_HEAD_ID HYDRA_INSTANCE_ID HYDRA_WORKFLOW_STEP HYDRA_PLAN_ALLOW_AGENT
        cd "$(epic_checkout)" && workflow_plan_tool detach /dev/null "$HYDRA_BIN_PATH" goal --measure "$1" > /dev/null
    ) || true
}

cmd_goal() {
    _cg_action="${1:-}"
    [ "$#" -eq 0 ] || shift
    case "$_cg_action" in
        add) cmd_goal_add "$@" ;;
        list) cmd_goal_list "$@" ;;
        status) cmd_goal_status "$@" ;;
        check) cmd_goal_check "$@" ;;
        remove) cmd_goal_remove "$@" ;;
        --events) [ "$#" -eq 1 ] || return 2; cmd_goal_events "$1" ;;
        # Internal: the measurement that a check of the wake starts.
        --measure) [ "$#" -eq 1 ] || return 2; goal_known "$1" && goal_measure "$_gd_dir" ;;
        ''|-h|--help) cmd_goal_usage; [ -n "$_cg_action" ] ;;
        *) cli_error goal invalid_arguments "unknown goal command '$_cg_action'" 'run hydra goal --help'; return 1 ;;
    esac
}

#!/bin/sh
# hydra epic: propose, approve, follow and land a graph of plans.

cmd_epic_schema() {
    cat <<'EOF'
Hydra epic form (epic-1). Publish it with: hydra epic propose <epic.json>

{
  "epic": "epic-1",
  "id": "notes-app",
  "goal": "A notes app with search",
  "parts": [
    {"id": "store", "plan": {"plan": "simple-1", "objective": "...", "steps": [...], "done_when": [...]}},
    {"id": "ui", "plan": {"plan": "simple-1", "...": "..."}},
    {"id": "search", "needs": ["store"], "objective": "Search all notes from the store"},
    {"id": "whole", "needs": ["ui", "search"], "plan": {"plan": "simple-1", "...": "..."}}
  ],
  "done_when": [
    {"id": "finds", "criterion": "A search finds a note by a word in it", "run": ["make", "test-search"]}
  ]
}

epic    Always "epic-1".
goal    What all the parts together achieve.
parts   1 to 63 parts. Each is one plan with one result. Each has a unique id
        (lowercase letters and digits, separated by single - or _) and:
          needs      ids of the parts whose results it builds on. It starts once
                     they are on the epic's branch. Parts that do not need each
                     other run at the same time, so let them change different
                     files. (Default: none.)
          plan       its plan in the short form (hydra plan schema), without id
                     and worker, which Hydra names. The user approves it with the
                     epic, and it starts by itself when its turn comes.
          objective  what the part achieves. Needed without a plan: the epic stops
                     there and an agent plans the part with the user on the code
                     written so far, or makes it an epic of its own. The user
                     approves that, unless plans may start alone (hydra epic
                     approve --plans). Parts that do not need it go on.
          each       a list of 1 to 32 items: the part stands for one part for
                     every item, named <id>-<item>. An item is an id, or
                     {"id": ..., "value": ...} when the text is no id, such as a
                     path. "{each}" in the objective and the plan is the item'"'"'s
                     value, and in needs its id, so "needs": ["prep-{each}"]
                     lets each copy follow the matching copy of another part.
                     A part that needs this one needs every copy. Use it for
                     the same work on many modules, files or cases.
          milestone  instead of plan and objective: what to judge at this point
                     of the epic. When the parts it needs are done, an agent
                     reviews whether the work so far leads to the goal and
                     whether the remaining parts still fit. The parts that need
                     the milestone start when it finds the epic on course, and
                     wait for the user when it does not. Put one where a wrong
                     turn would be costly; it needs at least one part.
done_when  Optional: 1 to 32 criteria of the goal itself. Each has a unique id,
        criterion (what has to hold) and run (the command that shows it, as a
        list of strings), and may have timeout (seconds, default 600). Hydra
        runs every command on the epic's branch after each merge and shows
        which pass, so write them to fail until the work is there. Their
        tools need the plan policy's leave, like a step's.
id      Optional name (default: from the goal; at most 24 characters).

Each part's checks run on that part's own work. End with a part that needs the
others and checks the whole.
Results collect on one new branch, <id>-epic. The user's checkout changes only
when the user lands the epic.
EOF
}

cmd_epic_usage() {
    printf '%s\n' \
        'Usage: hydra epic new <goal> [--profile <profile>] [--branch <head>]' \
        '       hydra epic list' \
        '       hydra epic show [<epic>]' \
        '       hydra epic approve [<epic>] [--accept <sha256>] [--parallel <n>] [--retries <n>] [--plans <n>]' \
        '       hydra epic status [<epic>] [--json]' \
        '       hydra epic pause|continue [<epic>]' \
        '       hydra epic retry|replan|done <part> [--epic <epic>]' \
        '       hydra epic measure [<epic>]' \
        '       hydra epic notes [<epic>]' \
        '       hydra epic decide <text> [--epic <epic>]' \
        '       hydra epic steer <milestone> --on-course|--off-course <text> [--epic <epic>]' \
        '       hydra epic land [<epic>] [--so-far] [--keep-head]' \
        '       hydra epic remove <epic>' \
        '       hydra epic schema' \
        '       hydra epic propose <epic.json> [--branch <head>]' \
        'With no <epic>, the one epic that is not landed is meant.' \
        'new starts an agent that divides the goal into parts with you. approve shows every' \
        'plan and starts the parts; two at a time unless --parallel says otherwise (1 to 8).' \
        'A part whose plan fails is tried once more by itself, then an agent plans it anew' \
        'with you; --retries sets how often it is tried again (0 to 3, 0 leaves it to you).' \
        'A part without a plan waits until you approved the plan its agent wrote; --plans lets' \
        'up to that many such plans (0 to 32) start without you when they pass the plan policy' \
        'and push nothing.' \
        'replan has an agent plan a part with you when its turn comes, instead of the plan' \
        'it carries; done takes a part as done whatever happened to its plan.' \
        'measure runs the commands of the goal'"'"'s criteria (done_when) now; Hydra does it by' \
        'itself after every merge, and status shows which pass.' \
        'Every agent of a part hears the goal, its criteria, what the parts it needs left for' \
        'it and the decisions so far: notes shows those, and decide adds one of your own.' \
        'At a milestone an agent reviews whether the epic is on course and gives its verdict' \
        'with steer. Off course, the parts that need the milestone wait: done lets them go on' \
        'as planned, retry has it reviewed again.' \
        'propose exits 0 when the epic it published passes the plan policy, 3 when it is' \
        'published but fails it; any other failure published nothing.'
}

# Usage: cmd_epic_dir [<epic>]
# Sets _ce_dir to the records of the epic meant.
cmd_epic_dir() {
    if [ -n "${1:-}" ]; then
        _ce_dir="$(epic_dir "$1")" && [ -f "$_ce_dir/draft.json" ] && [ ! -f "$_ce_dir/removed" ] && return 0
        cli_error epic epic_not_found "no epic named $1" 'see hydra epic list'
        return 1
    fi
    _ced_root="$(epic_dir x)" || { cli_error epic not_initialized 'Hydra project identity is unavailable' 'run hydra init'; return 1; }
    _ced_found=""
    for _ce_dir in "${_ced_root%/x}"/*; do
        [ -f "$_ce_dir/draft.json" ] || continue
        [ ! -f "$_ce_dir/landed" ] || continue
        [ ! -f "$_ce_dir/removed" ] || continue
        _ced_found="$_ced_found ${_ce_dir##*/}"
    done
    # Epic IDs have no spaces.
    # shellcheck disable=SC2086
    set -- $_ced_found
    case "$#" in
        0) cli_error epic no_epic 'there is no open epic' 'start one with hydra epic new <goal>'; return 1 ;;
        1) _ce_dir="${_ced_root%/x}/$1" ;;
        *) cli_error epic ambiguous_epic "several epics are open:$_ced_found" 'name one'; return 1 ;;
    esac
}

# Usage: cmd_epic_one <argument>...
# For commands that take only an optional epic.
cmd_epic_one() {
    [ "$#" -le 1 ] || { cli_invalid epic 'name at most one epic' || return 1; }
    case "${1:-}" in -*) cli_invalid epic "unknown option '$1'" || return 1 ;; esac
    cmd_epic_dir "${1:-}"
}

cmd_epic_new() {
    _cen_goal="" _cen_profile="" _cen_branch=""
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --profile|--branch)
                [ "$#" -ge 2 ] || { cli_invalid epic "$1 needs a value" || return 1; }
                if [ "$1" = --profile ]; then _cen_profile="$2"; else _cen_branch="$2"; fi
                shift ;;
            -*) cli_invalid epic "unknown option '$1'" || return 1 ;;
            *) [ -z "$_cen_goal" ] || { cli_invalid epic 'give the goal as one argument, in quotes' || return 1; }; _cen_goal="$1" ;;
        esac
        shift
    done
    [ -n "$_cen_goal" ] || { cli_invalid epic 'new needs a goal' || return 1; }
    [ -n "$_cen_branch" ] || _cen_branch="epic-$(printf '%s' "$_cen_goal" | LC_ALL=C tr 'A-Z\n' 'a-z ' | LC_ALL=C sed 's/[^a-z0-9][^a-z0-9]*/-/g; s/^-//' | cut -c1-24 | sed 's/-$//')"
    _cen_prompt="$(workflow_plan_tool epic-new-prompt "$_cen_branch" "$(epic_checkout)" "$_cen_goal")" || return 1
    "$HYDRA_BIN_PATH" spawn "$_cen_branch" ${_cen_profile:+--profile "$_cen_profile"} --prompt "$_cen_prompt"
}

# Usage: cmd_epic_check <document> <policy-dir> <scratch-dir>
# Says which carried plans fail the project's plan policy; 3 when one does.
cmd_epic_check() {
    _cec_status=0
    for _cec_part in $(workflow_plan_tool epic-parts "$1"); do
        workflow_plan_tool epic-plan "$1" "$_cec_part" 1 > "$3/plan.json" || return 1
        [ -s "$3/plan.json" ] || continue
        ! workflow_plan_tool check "$3/plan.json" "$2/policy.json" > "$3/check.json" 2>&1 || continue
        printf 'The plan of %s does not pass the project'"'"'s plan policy:\n' "$_cec_part"
        workflow_plan_diagnostics < "$3/check.json"
        _cec_status=3
    done
    if ! workflow_plan_tool epic-tools "$1" "$2/policy.json" > "$3/check.json" 2>&1; then
        echo 'The criteria of the goal do not pass the project'"'"'s plan policy:'
        workflow_plan_diagnostics < "$3/check.json"
        _cec_status=3
    fi
    return "$_cec_status"
}

# Usage: cmd_epic_inner <id> <epic-dir> <outer epic> <part>
# Whether the head that plans a part of an epic may publish this epic in the
# part's place.
cmd_epic_inner() {
    _cei_outer="${2%/*}/$3"
    if [ "$1" = "$3" ]; then
        cli_error epic epic_exists "the epic $3 is the one this part belongs to" 'give the epic for the part another id'
        return 1
    fi
    if [ -f "$_cei_outer/parent" ]; then
        cli_error epic too_deep "the epic $3 is itself a part of the epic $(cut -f1 "$_cei_outer/parent"), and an epic inside another holds none" "publish a plan for the part $4 with hydra plan propose"
        return 1
    fi
    if [ -f "$2/draft.json" ] && [ "$(epic_scalar "$2/parent")" != "$(printf '%s\t%s' "$3" "$4")" ]; then
        cli_error epic epic_exists "an epic named $1 exists already" 'give the epic for the part another id'
        return 1
    fi
    _cei_had="$(epic_scalar "$_cei_outer/parts/$4/child")"
    if [ -n "$_cei_had" ] && [ "$_cei_had" != "$1" ] && [ -f "${2%/*}/$_cei_had/draft.json" ] && [ ! -f "${2%/*}/$_cei_had/removed" ]; then
        cli_error epic part_has_epic "the part $4 of the epic $3 is the epic $_cei_had already" "publish it again under the id $_cei_had, or ask the user to remove it with hydra epic remove $_cei_had"
        return 1
    fi
}

cmd_epic_propose() (
    _cep_file="" _cep_branch=""
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --branch) [ "$#" -ge 2 ] || { cli_invalid epic '--branch needs a head' || exit 1; }; _cep_branch="$2"; shift ;;
            -*) cli_invalid epic "unknown option '$1'" || exit 1 ;;
            *) [ -z "$_cep_file" ] || { cli_invalid epic 'propose takes one file' || exit 1; }; _cep_file="$1" ;;
        esac
        shift
    done
    [ -n "$_cep_file" ] || { cli_invalid epic 'propose needs a file' || exit 1; }
    _cep_owner=""
    if [ -n "$_cep_branch" ]; then
        parallel_head_load "$_cep_branch" || exit 1
        _cep_owner="$PARALLEL_HEAD_ID"
    elif _cep_branch="$(git symbolic-ref --quiet --short HEAD 2>/dev/null)" && parallel_head_load "$_cep_branch" >/dev/null 2>&1; then
        _cep_owner="$PARALLEL_HEAD_ID"
    fi
    _cep_root="$(epic_dir x)" || { cli_error epic not_initialized 'Hydra project identity is unavailable' 'run hydra init'; exit 1; }
    _cep_root="${_cep_root%/x}"
    hydra_private_mkdir "$_cep_root" || exit 1
    _cep_tmp="$(mktemp -d "$_cep_root/.propose.XXXXXX")" || exit 1
    trap 'rm -rf "$_cep_tmp"' EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM
    _load_lib workflow_plan_proposal
    if ! workflow_plan_tool epic-read "$_cep_file" > "$_cep_tmp/draft.json"; then
        echo 'The epic was not published:' >&2
        workflow_plan_diagnostics < "$_cep_tmp/draft.json" >&2
        exit 1
    fi
    _cep_id="$(sed -n 's/^{"epic":"epic-1","id":"\([a-z0-9_-]*\)".*/\1/p' "$_cep_tmp/draft.json")"
    _cep_dir="$(epic_dir "$_cep_id")" || exit 1
    if [ -f "$_cep_dir/landed" ] || [ -f "$_cep_dir/removed" ]; then
        cli_error epic epic_closed "an epic named $_cep_id was landed or removed before" 'give the new one another id'
        exit 1
    fi
    if [ -n "${HYDRA_HEAD_ID:-}" ] && [ -f "$_cep_dir/draft.json" ] && [ "$(epic_scalar "$_cep_dir/owner")" != "$HYDRA_HEAD_ID" ]; then
        cli_error epic not_owner "the epic $_cep_id was proposed by another head" 'give yours another id'
        exit 1
    fi
    # The head plans a part of another epic: this epic takes the part's place.
    _cep_parent="" _cep_part=""
    if [ -n "$_cep_owner" ] && [ -f "$PARALLEL_HEAD_DIR/epic" ]; then
        _cep_parent="$(cut -f1 "$PARALLEL_HEAD_DIR/epic")" _cep_part="$(cut -f2 "$PARALLEL_HEAD_DIR/epic")"
        cmd_epic_inner "$_cep_id" "$_cep_dir" "$_cep_parent" "$_cep_part" || exit 1
    elif [ -f "$_cep_dir/parent" ]; then
        cli_error epic not_owner "the epic $_cep_id is a part of the epic $(cut -f1 "$_cep_dir/parent")" 'give yours another id'
        exit 1
    fi
    if [ -d "$_cep_dir/parts" ]; then
        # Parts that started stay part of the epic.
        # shellcheck disable=SC2046
        workflow_plan_tool epic-read "$_cep_tmp/draft.json" $(ls "$_cep_dir/parts") > "$_cep_tmp/kept.json" || {
            echo 'The epic was not published:' >&2
            workflow_plan_diagnostics < "$_cep_tmp/kept.json" >&2
            exit 1
        }
    fi
    hydra_private_mkdir "$_cep_dir" || exit 1
    mv "$_cep_tmp/draft.json" "$_cep_dir/draft.json" || exit 1
    if [ -n "$_cep_owner" ]; then
        state_v2_write_scalar "$_cep_dir/owner" "$_cep_owner" || exit 1
        state_v2_write_scalar "$_cep_dir/profile" "$(workflow_plan_local_profile "$PARALLEL_HEAD_DIR")" || exit 1
    fi
    if [ -n "$_cep_parent" ]; then
        hydra_private_mkdir "${_cep_dir%/*}/$_cep_parent/parts/$_cep_part" || exit 1
        state_v2_write_scalar "$_cep_dir/parent" "$(printf '%s\t%s' "$_cep_parent" "$_cep_part")" || exit 1
        state_v2_write_scalar "${_cep_dir%/*}/$_cep_parent/parts/$_cep_part/child" "$_cep_id" || exit 1
    fi
    epic_policy "$_cep_dir" "$_cep_tmp" || exit 1
    _cep_status=0
    cmd_epic_check "$_cep_dir/draft.json" "$_cep_tmp" "$_cep_tmp" || _cep_status=$?
    if [ "$_cep_status" -ne 0 ]; then
        printf 'Epic %s saved, but it cannot be approved as it is. Fix it and publish it again. Nothing has run.\n' "$_cep_id"
        exit "$_cep_status"
    fi
    printf 'Epic %s saved; its plans pass the project'"'"'s plan policy. The user reviews it with hydra epic show and approves it with hydra epic approve. Nothing has run.\n' "$_cep_id"
    [ -z "$_cep_parent" ] || {
        printf 'It stands for the part %s of the epic %s: its parts start from that epic'"'"'s branch, and its result goes there when they are done.\n' "$_cep_part" "$_cep_parent"
        epic_tell_owner "${_cep_dir%/*}/$_cep_parent" "Hydra: in the epic $_cep_parent, the agent that plans the part $_cep_part made it an epic of its own, $_cep_id. The user reviews it with hydra epic show $_cep_id and approves it with hydra epic approve $_cep_id. Tell the user; do not approve it yourself."
    }
)

# Usage: cmd_epic_review <epic-dir> <scratch-dir> <parallel> [<plans>]
# Prints what approving would run: every part with its plan in words. Sets
# _cer_digest to what the approval binds. Fails when a plan cannot start.
cmd_epic_review() {
    epic_policy "$1" "$2" || return 1
    _cer_root="$(epic_worktree "$1")" || _cer_root="$(epic_checkout)" || return 1
    cp "$1/draft.json" "$2/draft.json" || return 1
    printf 'Epic %s: %s\n' "${1##*/}" "$(workflow_plan_tool epic-goal "$2/draft.json")"
    echo 'Besides its own instructions, every agent of a part hears this goal, what measures it, what the parts it needs left for it and the decisions so far (hydra epic notes).'
    : > "$2/heads"
    for _cer_part in $(workflow_plan_tool epic-parts "$2/draft.json"); do
        printf '\n=== '
        workflow_plan_tool epic-heading "$2/draft.json" "$_cer_part" || return 1
        if [ -f "$1/parts/$_cer_part/launch" ] || [ -f "$1/parts/$_cer_part/head" ] || [ -f "$1/parts/$_cer_part/done" ]; then
            echo 'This part has started; approving does not change it.'
            continue
        fi
        workflow_plan_tool epic-plan "$2/draft.json" "$_cer_part" 1 > "$2/plan.json" || return 1
        if [ "$(workflow_plan_tool epic-kind "$2/draft.json" "$_cer_part")" = milestone ]; then
            echo 'A milestone: an agent reviews here whether the epic is on course. The parts that need it start when it says so, and wait for you when it does not.'
            continue
        fi
        if [ ! -s "$2/plan.json" ]; then
            if [ "${4:-0}" -gt 0 ]; then echo "An agent plans this part when its turn comes. Its plan starts without you when it passes the plan policy and pushes nothing; at most ${4} plans start so."
            else echo 'The epic stops here: an agent plans this part with you, and you approve that plan.'; fi
            continue
        fi
        if ! epic_compile "$2/draft.json" "$_cer_part" 1 "$2/policy.json" "$_cer_root" "$2"; then
            printf 'The plan of %s cannot be approved:\n' "$_cer_part" >&2
            workflow_plan_diagnostics < "$2/compile.json" >&2
            return 1
        fi
        workflow_plan_tool summary "$2/compiled.json" || return 1
        workflow_plan_tool heads "$2/compiled.json" >> "$2/heads" || return 1
    done
    workflow_plan_tool epic-criteria "$2/draft.json" > "$2/criteria" || return 1
    if [ -s "$2/criteria" ]; then
        if ! workflow_plan_tool epic-tools "$2/draft.json" "$2/policy.json" > "$2/check.json" 2>&1; then
            echo 'The criteria of the goal cannot be approved:' >&2
            workflow_plan_diagnostics < "$2/check.json" >&2
            return 1
        fi
        printf '\n=== The goal is measured by these commands, on the epic'"'"'s branch after every merge\n'
        awk -F '\t' '{ printf "  %s: %s\n      runs: %s (at most %s seconds)\n", $1, $4, $3, $2 }' "$2/criteria"
    fi
    _cer_twice="$(LC_ALL=C sort "$2/heads" | uniq -d | tr '\n' ' ')"
    if [ -n "$_cer_twice" ]; then
        cli_error epic duplicate_branch "two parts create the same branch: $_cer_twice" 'ask the agent to give them different names'
        return 1
    fi
    printf '\nAt most %s parts run at a time on each computer. Results collect on the branch %s-epic; your checkout changes only when you land it.\n' "$3" "${1##*/}"
    { cat "$2/draft.json" "$2/policy.json"; printf '%s\n' "$3"; } > "$2/bound" || return 1
    _cer_digest="$(_event_digest "$2/bound")"
}

cmd_epic_show() (
    cmd_epic_one "$@" || exit 1
    _ces_tmp="$(mktemp -d "$_ce_dir/.review.XXXXXX")" || exit 1
    trap 'rm -rf "$_ces_tmp"' EXIT
    _load_lib workflow_plan_proposal
    _ces_parallel="$(epic_scalar "$_ce_dir/parallel")"
    cmd_epic_review "$_ce_dir" "$_ces_tmp" "${_ces_parallel:-2}" || exit 1
    if [ "$(epic_scalar "$_ce_dir/approved")" = "$_cer_digest" ]; then printf 'You approved this. Follow it with: hydra epic status %s\n' "${_ce_dir##*/}"
    else printf 'Approve it with: hydra epic approve %s\nAutomation passes --accept %s\n' "${_ce_dir##*/}" "$_cer_digest"; fi
)

# Usage: cmd_epic_head <epic-dir>
# Makes the epic's branch, with a worktree of its own, at the checkout's commit.
cmd_epic_head() {
    ! epic_worktree "$1" >/dev/null || return 0
    if [ -f "$1/head" ]; then
        cli_error epic worktree_missing "the worktree of the epic ${1##*/} is not available" "bring it back with hydra resume ${1##*/}-epic"
        return 1
    fi
    # A branch left from something else would bring its commits into the epic.
    if git_branch_exists "${1##*/}-epic"; then
        cli_error epic branch_exists "a branch named ${1##*/}-epic exists already" 'rename or delete it, or ask the agent to give the epic another id'
        return 1
    fi
    _ceh_from="$(epic_checkout)" || return 1
    if [ -f "$1/parent" ]; then
        # An epic that is a part of another starts from that one's branch.
        _ceh_outer="$(cut -f1 "$1/parent")"
        if [ -f "${1%/*}/$_ceh_outer/landed" ] || [ -f "${1%/*}/$_ceh_outer/removed" ] || ! _ceh_from="$(epic_worktree "${1%/*}/$_ceh_outer")"; then
            cli_error epic outer_missing "the epic $_ceh_outer, which ${1##*/} is a part of, has no branch to start from" "see hydra epic status $_ceh_outer"
            return 1
        fi
    fi
    (cd "$_ceh_from" && HYDRA_NO_SWITCH=1 "$HYDRA_BIN_PATH" spawn "${1##*/}-epic" --headless) > "$1/spawn.log" 2>&1 < /dev/null || {
        cli_error epic branch_failed "the branch ${1##*/}-epic could not be made: $(epic_error_text "$1/spawn.log")" 'fix the cause and approve again'
        return 1
    }
    _ceh_head="$(state_v2_find_head_by_branch "$(hydra_get_project_id)" "${1##*/}-epic")" && state_v2_write_scalar "$1/head" "$_ceh_head"
}

cmd_epic_approve() (
    _cea_epic="" _cea_accept="" _cea_parallel="" _cea_retries="" _cea_plans=""
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --accept|--parallel|--retries|--plans)
                [ "$#" -ge 2 ] || { cli_invalid epic "$1 needs a value" || exit 1; }
                case "$1" in --accept) _cea_accept="$2" ;; --parallel) _cea_parallel="$2" ;; --plans) _cea_plans="$2" ;; *) _cea_retries="$2" ;; esac
                shift ;;
            -*) cli_invalid epic "unknown option '$1'" || exit 1 ;;
            *) [ -z "$_cea_epic" ] || { cli_invalid epic 'name at most one epic' || exit 1; }; _cea_epic="$1" ;;
        esac
        shift
    done
    case "$_cea_parallel" in ''|[1-8]) ;; *) cli_invalid epic '--parallel is a number from 1 to 8' || exit 1 ;; esac
    case "$_cea_retries" in ''|[0-3]) ;; *) cli_invalid epic '--retries is a number from 0 to 3' || exit 1 ;; esac
    case "$_cea_plans" in ''|[0-9]|[12][0-9]|3[0-2]) ;; *) cli_invalid epic '--plans is a number from 0 to 32' || exit 1 ;; esac
    workflow_plan_agent_guard epic 'approve an epic' 'approve it from your own terminal with hydra epic approve' || exit 1
    if [ -z "$_cea_accept" ] && [ ! -t 0 ]; then
        cli_error epic approval_required 'approving an epic needs a terminal to answer on, or --accept <sha256>' 'run hydra epic approve in your terminal; automation passes the digest hydra epic show printed'
        exit 1
    fi
    cmd_epic_dir "$_cea_epic" || exit 1
    [ ! -f "$_ce_dir/landed" ] || { cli_error epic epic_closed 'this epic is landed' 'start another with hydra epic new'; exit 1; }
    [ -n "$_cea_parallel" ] || _cea_parallel="$(epic_scalar "$_ce_dir/parallel")"
    _cea_parallel="${_cea_parallel:-2}"
    _cea_tmp="$(mktemp -d "$_ce_dir/.review.XXXXXX")" || exit 1
    trap 'rm -rf "$_cea_tmp"' EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM
    _load_lib workflow_plan_proposal
    if [ -n "$_cea_accept" ]; then
        cmd_epic_review "$_ce_dir" "$_cea_tmp" "$_cea_parallel" "${_cea_plans:-0}" > "$_cea_tmp/text" || exit 1
        [ "$_cea_accept" = "$_cer_digest" ] || { cli_error epic digest_mismatch 'this is not the epic that digest names: it changed since it was reviewed' 'review it again with hydra epic show'; exit 1; }
    else
        cmd_epic_review "$_ce_dir" "$_cea_tmp" "$_cea_parallel" "${_cea_plans:-0}" || exit 1
        printf '\nRun this epic? [y/N] '
        IFS= read -r _cea_answer || _cea_answer=""
        case "$_cea_answer" in y|Y|yes|YES|Yes) ;; *) echo 'Not approved; nothing ran.'; exit 1 ;; esac
    fi
    cmd_epic_head "$_ce_dir" || exit 1
    # What was shown is what is stored, whatever was published meanwhile.
    [ -z "$_cea_retries" ] || state_v2_write_scalar "$_ce_dir/retries" "$_cea_retries" || exit 1
    if [ -n "$_cea_plans" ]; then
        if [ "$_cea_plans" -gt 0 ]; then state_v2_write_scalar "$_ce_dir/plans" "$_cea_plans" || exit 1; else rm -f "$_ce_dir/plans"; fi
        rm -f "$_ce_dir/alone"
    fi
    state_v2_write_scalar "$_ce_dir/parallel" "$_cea_parallel" &&
        mv "$_cea_tmp/policy.json" "$_ce_dir/policy.json" &&
        mv "$_cea_tmp/draft.json" "$_ce_dir/approved.json" &&
        state_v2_write_scalar "$_ce_dir/approved" "$_cer_digest" || exit 1
    rm -f "$_ce_dir/finished" "$_ce_dir/paused"
    printf 'Approved the epic %s.\n' "${_ce_dir##*/}"
    epic_advance "$_ce_dir" || exit 1
    printf 'Follow it with: hydra epic status %s\n' "${_ce_dir##*/}"
)

cmd_epic_status() {
    _cest_epic="" _cest_view=status
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --json) _cest_view=json ;;
            -*) cli_invalid epic "unknown option '$1'" || return 1 ;;
            *) [ -z "$_cest_epic" ] || { cli_invalid epic 'name at most one epic' || return 1; }; _cest_epic="$1" ;;
        esac
        shift
    done
    cmd_epic_dir "$_cest_epic" || return 1
    epic_view "$_cest_view" "$_ce_dir" || return 1
    [ "$_cest_view" = status ] || return 0
    _cest_id="${_ce_dir##*/}"
    echo
    if [ -f "$_ce_dir/landed" ]; then printf 'Landed in %s.\n' "$(cut -f2 "$_ce_dir/landed")"
    elif [ ! -f "$_ce_dir/approved.json" ]; then printf 'Not approved yet: hydra epic show %s, then hydra epic approve %s\n' "$_cest_id" "$_cest_id"
    elif ! epic_worktree "$_ce_dir" >/dev/null; then printf 'The worktree of its branch is gone: hydra resume %s-epic\n' "$_cest_id"
    elif [ -f "$_ce_dir/finished" ]; then printf 'Every part is done. Land it with: hydra epic land %s\n' "$_cest_id"
    elif [ -f "$_ce_dir/paused" ]; then printf 'Paused: nothing new starts until hydra epic continue %s\n' "$_cest_id"
    elif ! cmp -s "$_ce_dir/draft.json" "$_ce_dir/approved.json"; then printf 'A changed version waits for you: hydra epic show %s, then hydra epic approve %s\n' "$_cest_id" "$_cest_id"; fi
}

# Usage: cmd_epic_state <epic-dir>
# One word: proposed, changed, running, paused, finished or landed.
cmd_epic_state() {
    if [ -f "$1/landed" ]; then echo landed
    elif [ ! -f "$1/approved.json" ]; then echo proposed
    elif ! cmp -s "$1/draft.json" "$1/approved.json"; then echo changed
    elif [ -f "$1/finished" ]; then echo finished
    elif [ -f "$1/paused" ]; then echo paused
    else echo running; fi
}

# What the control centre reads: every epic and its parts, one row each.
cmd_epic_tui_data() {
    printf 'HYDRA_EPICS\t1\n'
    _cetd_root="$(epic_dir x)" || { echo END; return 0; }
    for _cetd_dir in "${_cetd_root%/x}"/*; do
        [ -f "$_cetd_dir/draft.json" ] || continue
        [ ! -f "$_cetd_dir/removed" ] || continue
        # A landed epic is history once its worktree is gone.
        ! epic_over "$_cetd_dir" || continue
        _cetd_owner="$(epic_scalar "${_cetd_root%/epics/x}/heads/$(epic_scalar "$_cetd_dir/owner")/branch")"
        _cetd_branch="$(epic_scalar "${_cetd_root%/epics/x}/heads/$(epic_scalar "$_cetd_dir/head")/branch")"
        _cetd_document=approved.json
        [ -f "$_cetd_dir/approved.json" ] || _cetd_document=draft.json
        _cetd_tree="$(epic_worktree "$_cetd_dir")" || _cetd_tree="$(epic_checkout)" || continue
        # One that cannot be read must not hide the others.
        workflow_plan_tool epic-page "${_cetd_root%/epics/x}" "${_cetd_dir##*/}" "$_cetd_document" "$_cetd_tree" \
            "$(cmd_epic_state "$_cetd_dir")" "$_cetd_owner" "$_cetd_branch" 2>/dev/null | grep "^[EPGC]$(printf '\t')" || :
    done
    echo END
}

cmd_epic_list() {
    [ "$#" -eq 0 ] || { cli_invalid epic 'list takes no arguments' || return 1; }
    _cel_root="$(epic_dir x)" || { cli_error epic not_initialized 'Hydra project identity is unavailable' 'run hydra init'; return 1; }
    for _cel_dir in "${_cel_root%/x}"/*; do
        [ -f "$_cel_dir/draft.json" ] || continue
        [ ! -f "$_cel_dir/removed" ] || continue
        case "$(cmd_epic_state "$_cel_dir")" in
            proposed) _cel_state='not approved' ;;
            changed) _cel_state='new version' ;;
            finished) _cel_state='ready to land' ;;
            *) _cel_state="$(cmd_epic_state "$_cel_dir")" ;;
        esac
        epic_view rows "$_cel_dir" | awk -F '\t' -v state="$_cel_state" '$1 == "E" { printf "%-24s  %-13s  %s/%s done  %s\n", $2, state, $3, $4, substr($5, 1, 60) }'
    done
}

# Usage: cmd_epic_pause pause|continue [<epic>]
cmd_epic_pause() {
    _cepa_action="$1"; shift
    workflow_plan_agent_guard epic "$_cepa_action an epic" 'do it from your own terminal' || return 1
    cmd_epic_one "$@" || return 1
    [ -f "$_ce_dir/approved.json" ] || { cli_error epic not_approved 'this epic is not approved yet' "hydra epic approve ${_ce_dir##*/}"; return 1; }
    if [ "$_cepa_action" = pause ]; then
        state_v2_write_scalar "$_ce_dir/paused" "$(date +%s)" || return 1
        printf 'Paused %s: parts that run finish, and no other starts until hydra epic continue %s\n' "${_ce_dir##*/}" "${_ce_dir##*/}"
        return 0
    fi
    rm -f "$_ce_dir/paused"
    epic_advance "$_ce_dir" again || return 1
    cmd_epic_status "${_ce_dir##*/}"
}

# Usage: cmd_epic_part retry|replan|done <part> [--epic <epic>]
cmd_epic_part() {
    _cept_action="$1" _cept_part="" _cept_epic=""; shift
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --epic) [ "$#" -ge 2 ] || { cli_invalid epic '--epic needs an epic' || return 1; }; _cept_epic="$2"; shift ;;
            -*) cli_invalid epic "unknown option '$1'" || return 1 ;;
            *) [ -z "$_cept_part" ] || { cli_invalid epic 'name one part' || return 1; }; _cept_part="$1" ;;
        esac
        shift
    done
    [ -n "$_cept_part" ] || { cli_invalid epic "$_cept_action needs a part" || return 1; }
    workflow_plan_agent_guard epic "$_cept_action a part of an epic" 'do it from your own terminal' || return 1
    cmd_epic_dir "$_cept_epic" || return 1
    [ -f "$_ce_dir/approved.json" ] || { cli_error epic not_approved 'this epic is not approved yet' "hydra epic approve ${_ce_dir##*/}"; return 1; }
    _cept_row="$(epic_view rows "$_ce_dir" | awk -F '\t' -v id="$_cept_part" '$1 == "P" && $2 == id')"
    _cept_state="$(printf '%s\n' "$_cept_row" | cut -f3)"
    [ -n "$_cept_state" ] || { cli_error epic part_not_found "the epic ${_ce_dir##*/} has no part $_cept_part" "see hydra epic status ${_ce_dir##*/}"; return 1; }
    _cept_own="$_ce_dir/parts/$_cept_part"
    hydra_private_mkdir "$_cept_own" || return 1
    case "$_cept_action:$_cept_state" in
        retry:failed)
            # A milestone is reviewed again.
            if [ "$(printf '%s\n' "$_cept_row" | cut -f4)" = review ]; then
                rm -f "$_cept_own/problem" "$_cept_own/head"
                epic_advance "$_ce_dir" || return 1
                cmd_epic_status "${_ce_dir##*/}"
                return 0
            fi
            if [ "$(printf '%s\n' "$_cept_row" | cut -f4)" = open ] && [ -f "$_cept_own/head" ]; then
                cli_error epic no_plan "$_cept_part has no plan of its own to run again" "ask its agent for a new plan with hydra switch $(printf '%s\n' "$_cept_row" | cut -f5), or start over with hydra epic replan $_cept_part"
                return 1
            fi
            cmd_epic_again "$_cept_own" "$_cept_row" || return 1
            _cept_attempt="$(epic_scalar "$_cept_own/attempt")"
            state_v2_write_scalar "$_cept_own/attempt" "$((${_cept_attempt:-1} + 1))" || return 1 ;;
        replan:failed|replan:stopped|replan:waiting|replan:ready)
            if [ "$(printf '%s\n' "$_cept_row" | cut -f4)" = review ]; then
                cli_error epic milestone "$_cept_part is a milestone, which has no plan" "have it reviewed again with hydra epic retry $_cept_part, or pass it with hydra epic done $_cept_part"
                return 1
            fi
            state_v2_write_scalar "$_cept_own/replan" "$(date +%s)" || return 1
            cmd_epic_again "$_cept_own" "$_cept_row" || return 1 ;;
        done:done) ;;
        done:running|done:asking)
            cli_error epic part_running "$_cept_part is running" "wait for it, or cancel it with hydra workflow cancel $(printf '%s\n' "$_cept_row" | cut -f6)"
            return 1 ;;
        done:*) state_v2_write_scalar "$_cept_own/done" "$(date +%s)" || return 1 ;;
        *)
            cli_error epic part_state "$_cept_part is $_cept_state, so it cannot be ${_cept_action}ed" "see hydra epic status ${_ce_dir##*/}"
            return 1 ;;
    esac
    epic_advance "$_ce_dir" || return 1
    cmd_epic_status "${_ce_dir##*/}"
}

# Usage: cmd_epic_again <part-dir> <row>
# Sets aside what was started for a part, so that it can start again.
cmd_epic_again() {
    _ceg_run="$(printf '%s\n' "$2" | cut -f6)"
    [ "$_ceg_run" = - ] || state_v2_write_scalar "$1/retried" "$_ceg_run" || return 1
    rm -f "$1/launch" "$1/problem" "$1/head"
}

# Usage: cmd_epic_together <epic-dir> <worktree>
# Whether one part's checks ran on exactly the files the epic's branch has now.
cmd_epic_together() {
    _cet_tree="$(git -C "$2" rev-parse 'HEAD^{tree}')" || return 1
    for _cet_run in $(epic_view rows "$1" | awk -F '\t' '$1 == "P" && $6 != "-" { print $6 }'); do
        _cet_commit="$(cut -f1 "${1%/epics/*}/workflows/runs/$_cet_run/landed" 2>/dev/null)" || continue
        [ "$(git -C "$2" rev-parse "$_cet_commit^{tree}" 2>/dev/null)" != "$_cet_tree" ] || return 0
    done
    return 1
}

# Usage: cmd_epic_land_goal <epic-dir>
# Says what the goal's criteria say about the commit that lands. Succeeds when
# they were measured there, so that something did check the whole.
cmd_epic_land_goal() {
    _celg_rows="$(epic_view rows "$1")" || return 1
    _celg_goal="$(printf '%s\n' "$_celg_rows" | awk -F '\t' '$1 == "G"')"
    [ -n "$_celg_goal" ] || return 1
    if [ "$(printf '%s\n' "$_celg_goal" | cut -f5)" != current ]; then
        printf 'Note: the criteria of the goal were not measured on this commit; hydra epic measure %s does that.\n' "${1##*/}"
        return 1
    fi
    _celg_failing="$(printf '%s\n' "$_celg_rows" | awk -F '\t' '$1 == "C" && $3 != "pass" { printf "%s%s", n++ ? ", " : "", $2 }')"
    if [ -n "$_celg_failing" ]; then printf 'Note: %s of %s criteria of the goal pass on this commit. These do not: %s\n' "$(printf '%s\n' "$_celg_goal" | cut -f2)" "$(printf '%s\n' "$_celg_goal" | cut -f3)" "$_celg_failing"
    else printf 'All %s criteria of the goal pass on this commit.\n' "$(printf '%s\n' "$_celg_goal" | cut -f3)"; fi
}

# Usage: cmd_epic_measure [<epic>]
# Measures the goal now, and waits for it.
cmd_epic_measure() {
    cmd_epic_one "$@" || return 1
    [ -f "$_ce_dir/approved.json" ] || { cli_error epic not_approved 'this epic is not approved yet' "hydra epic approve ${_ce_dir##*/}"; return 1; }
    grep -q '"done_when":' "$_ce_dir/approved.json" || { cli_error epic no_criteria "the epic ${_ce_dir##*/} has no done_when" 'ask its agent to publish it again with criteria for the goal; see hydra epic schema'; return 1; }
    epic_worktree "$_ce_dir" >/dev/null || { cli_error epic worktree_missing "the worktree of the epic ${_ce_dir##*/} is not available" "bring it back with hydra resume ${_ce_dir##*/}-epic"; return 1; }
    _cem_commit="$(git -C "$(epic_worktree "$_ce_dir")" rev-parse HEAD)" || return 1
    # A measurement under way is waited for, for as long as its checks may take.
    if ! epic_measure "$_ce_dir" again 1728000 || epic_goal_due "$_ce_dir"; then
        cli_error epic not_measured 'the criteria of the goal could not all be run' "see the files in $_ce_dir/goal/$_cem_commit"
        return 1
    fi
    cmd_epic_status "${_ce_dir##*/}"
}

# hydra epic notes [<epic>]: the decisions, and what each merged part left.
cmd_epic_notes() {
    cmd_epic_one "$@" || return 1
    workflow_plan_tool epic-notes "$_ce_dir" "$_ce_dir/$([ -f "$_ce_dir/approved.json" ] && echo approved.json || echo draft.json)"
}

# hydra epic decide <text> [--epic <epic>]: every part that starts later hears it.
cmd_epic_decide() {
    _ced_text="" _ced_epic=""
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --epic) [ "$#" -ge 2 ] || { cli_invalid epic '--epic needs an epic' || return 1; }; _ced_epic="$2"; shift ;;
            -*) cli_invalid epic "unknown option '$1'" || return 1 ;;
            *) [ -z "$_ced_text" ] || { cli_invalid epic 'give the decision as one argument, in quotes' || return 1; }; _ced_text="$1" ;;
        esac
        shift
    done
    [ -n "$_ced_text" ] || { cli_invalid epic 'decide needs the decision, in quotes' || return 1; }
    workflow_plan_agent_guard epic 'decide for an epic' 'do it from your own terminal' || return 1
    cmd_epic_dir "$_ced_epic" || return 1
    _ced_lock="epic_$(hydra_get_project_id)_${_ce_dir##*/}"
    HYDRA_LOCK_RETRIES=200 acquire_lock "$_ced_lock" 'note a decision' 4800 || { cli_error epic busy "the epic ${_ce_dir##*/} is being worked on by another process" 'try again in a moment'; return 1; }
    _ced_out="$(workflow_plan_tool epic-decide "$_ce_dir" "$_ced_text" 2>&1)" && _ced_status=0 || _ced_status=1
    release_lock "$_ced_lock"
    if [ "$_ced_status" -ne 0 ]; then
        _load_lib workflow_plan_proposal
        cli_error epic invalid_decision "$(printf '%s\n' "$_ced_out" | workflow_plan_diagnostics)" 'a decision is one line of at most 300 bytes; see hydra epic notes'
        return 1
    fi
    printf 'Noted for the epic %s. The parts that start from now on hear it.\n' "${_ce_dir##*/}"
}

# hydra epic steer <milestone> --on-course|--off-course <text>: the verdict of
# the review at a milestone, from the agent that reviews it or from the user.
cmd_epic_steer() {
    _cest_part="" _cest_epic="" _cest_verdict="" _cest_text=""
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --epic) [ "$#" -ge 2 ] || { cli_invalid epic '--epic needs an epic' || return 1; }; _cest_epic="$2"; shift ;;
            --on-course|--off-course)
                if [ "$#" -lt 2 ] || [ -n "$_cest_verdict" ]; then cli_invalid epic 'give one verdict, --on-course or --off-course, with its text in quotes' || return 1; fi
                _cest_verdict="${1#--}" _cest_text="$2"; shift ;;
            -*) cli_invalid epic "unknown option '$1'" || return 1 ;;
            *) [ -z "$_cest_part" ] || { cli_invalid epic 'name one milestone' || return 1; }; _cest_part="$1" ;;
        esac
        shift
    done
    if [ -z "$_cest_part" ] || [ -z "$_cest_verdict" ]; then cli_invalid epic 'steer needs a milestone and --on-course or --off-course with its text' || return 1; fi
    cmd_epic_dir "$_cest_epic" || return 1
    [ -f "$_ce_dir/approved.json" ] || { cli_error epic not_approved 'this epic is not approved yet' "hydra epic approve ${_ce_dir##*/}"; return 1; }
    _cest_row="$(epic_view rows "$_ce_dir" | awk -F '\t' -v id="$_cest_part" '$1 == "P" && $2 == id')"
    [ "$(printf '%s\n' "$_cest_row" | cut -f4)" = review ] || { cli_error epic not_a_milestone "the epic ${_ce_dir##*/} has no milestone $_cest_part" "see hydra epic status ${_ce_dir##*/}"; return 1; }
    _cest_state="$(printf '%s\n' "$_cest_row" | cut -f3)"
    # Of the agents, only the one that reviews this milestone gives its verdict,
    # and only once: after "off course" the user decides.
    if [ -n "${HYDRA_HEAD_ID:-}${HYDRA_INSTANCE_ID:-}${HYDRA_WORKFLOW_STEP:-}" ] && [ "${HYDRA_PLAN_ALLOW_AGENT:-}" != 1 ]; then
        if [ -z "${HYDRA_HEAD_ID:-}" ] || [ "$HYDRA_HEAD_ID" != "$(epic_scalar "$_ce_dir/parts/$_cest_part/head")" ]; then
            cli_error epic agent_environment "refusing a verdict on the milestone $_cest_part from an agent that does not review it" 'the reviewing agent or the user gives it'
            return 1
        fi
        if [ "$_cest_state" = failed ]; then
            cli_error epic agent_environment "the review of the milestone $_cest_part found the epic off course, so the user decides" 'the user passes it with hydra epic done, or has it reviewed again with hydra epic retry'
            return 1
        fi
    fi
    case "$_cest_state" in
        planning|stopped|failed) ;;
        *) cli_error epic part_state "the milestone $_cest_part is $_cest_state, so it takes no verdict now" "see hydra epic status ${_ce_dir##*/}"; return 1 ;;
    esac
    _cest_lock="epic_$(hydra_get_project_id)_${_ce_dir##*/}"
    HYDRA_LOCK_RETRIES=200 acquire_lock "$_cest_lock" 'note the verdict of a review' 4800 || { cli_error epic busy "the epic ${_ce_dir##*/} is being worked on by another process" 'try again in a moment'; return 1; }
    _cest_out="$(workflow_plan_tool epic-steer "$_ce_dir" "$_cest_part" "${_cest_verdict%-course}" "$_cest_text" 2>&1)" && _cest_status=0 || _cest_status=1
    release_lock "$_cest_lock"
    if [ "$_cest_status" -ne 0 ]; then
        _load_lib workflow_plan_proposal
        cli_error epic invalid_verdict "$(printf '%s\n' "$_cest_out" | workflow_plan_diagnostics)" 'a verdict has 1 to 2000 bytes of text'
        return 1
    fi
    if [ "$_cest_verdict" = on-course ]; then
        printf 'Noted: the epic %s is on course at %s. The parts that need this milestone can start.\n' "${_ce_dir##*/}" "$_cest_part"
        epic_tell_owner "$_ce_dir" "Hydra: the review at the milestone $_cest_part of the epic ${_ce_dir##*/} found it on course; hydra epic notes ${_ce_dir##*/} shows what it said. Tell the user."
    else
        printf 'Noted: the epic %s is off course at %s. The parts that need this milestone wait for the user.\n' "${_ce_dir##*/}" "$_cest_part"
        epic_tell_owner "$_ce_dir" "Hydra: the review at the milestone $_cest_part of the epic ${_ce_dir##*/} found it off course, and the parts that need the milestone wait. hydra epic status ${_ce_dir##*/} shows why. Tell the user, who decides; do not change the epic yourself."
    fi
    # The verdict comes from an agent's head; what starts next must not inherit it.
    (
        unset HYDRA_HEAD_ID HYDRA_INSTANCE_ID HYDRA_WORKFLOW_STEP HYDRA_PLAN_ALLOW_AGENT
        cd "$(epic_checkout)" && workflow_plan_tool detach /dev/null "$HYDRA_BIN_PATH" epic --advance "${_ce_dir##*/}" - > /dev/null
    ) || true
}

cmd_epic_land() {
    _cela_epic="" _cela_partial=0 _cela_keep=0
    while [ "$#" -gt 0 ]; do
        case "$1" in
            --so-far) _cela_partial=1 ;;
            --keep-head) _cela_keep=1 ;;
            -*) cli_invalid epic "unknown option '$1'" || return 1 ;;
            *) [ -z "$_cela_epic" ] || { cli_invalid epic 'name at most one epic' || return 1; }; _cela_epic="$1" ;;
        esac
        shift
    done
    workflow_plan_agent_guard epic 'land an epic' 'land it from your own terminal with hydra epic land' || return 1
    cmd_epic_dir "$_cela_epic" || return 1
    _cela_id="${_ce_dir##*/}" _cela_branch="${_ce_dir##*/}-epic"
    [ ! -f "$_ce_dir/landed" ] || { cli_error epic epic_closed "$_cela_id is already landed" 'see hydra epic status'; return 1; }
    if [ -f "$_ce_dir/parent" ]; then
        _cela_outer="$(cut -f1 "$_ce_dir/parent")"
        cli_error epic inner_epic "$_cela_id is the part $(cut -f2 "$_ce_dir/parent") of the epic $_cela_outer: Hydra merges it onto that epic's branch when its parts are done" "land the whole with hydra epic land $_cela_outer"
        return 1
    fi
    _cela_tree="$(epic_worktree "$_ce_dir")" || { cli_error epic not_approved "$_cela_id has no branch with results" "see hydra epic status $_cela_id"; return 1; }
    _cela_open="$(epic_view rows "$_ce_dir" | awk -F '\t' '$1 == "P" && $3 != "done" { printf "%s%s", n++ ? ", " : "", $2 }')"
    if [ -n "$_cela_open" ] && [ "$_cela_partial" -eq 0 ]; then
        cli_error epic not_finished "these parts are not done: $_cela_open" "see hydra epic status $_cela_id, or land what is there with hydra epic land $_cela_id --so-far"
        return 1
    fi
    _load_libs hooks integration integration_plan kill
    if ! integration_plan_tracked_clean "$_cela_tree"; then
        cli_error epic dirty_epic "the epic's worktree $_cela_tree has uncommitted changes" 'commit them there or undo them, then land again'
        return 1
    fi
    _cela_commit="$(git -C "$_cela_tree" rev-parse HEAD)" _cela_target="$(epic_checkout)" || return 1
    _cela_into="$(git -C "$_cela_target" branch --show-current)"
    [ -n "$_cela_into" ] || { cli_error epic detached_target "your checkout at $_cela_target is not on a branch" 'switch to the branch to land into'; return 1; }
    cmd_epic_land_goal "$_ce_dir" || cmd_epic_together "$_ce_dir" "$_cela_tree" ||
        echo 'Note: the parts were checked one by one; no check ran on all of this together.'
    git_isolate_config
    parallel_head_load "$_cela_branch" || return 1
    # As for one plan's result, no lock is held while the question is open.
    integration_plan_preflight "$_cela_branch" "$_cela_commit" "$_cela_target" "$_cela_into" || return 1
    integration_plan_has "$_cela_target" "$_cela_commit" ||
        integration_plan_confirm "$_cela_branch" "$_cela_commit" "$_cela_target" "$_cela_into" epic || return 1
    _cela_locks="integration_${PARALLEL_HEAD_ID} integration_target_${LIFECYCLE_PROJECT_ID}"
    integration_land_lock "integration_${PARALLEL_HEAD_ID}" 'land source operation' || return 1
    integration_land_lock "integration_target_${LIFECYCLE_PROJECT_ID}" 'land target operation' || { release_lock "integration_${PARALLEL_HEAD_ID}"; return 1; }
    _cela_had=0
    ! integration_plan_has "$_cela_target" "$_cela_commit" || _cela_had=1
    if ! integration_plan_preflight "$_cela_branch" "$_cela_commit" "$_cela_target" "$_cela_into" || {
        [ "$_cela_had" -eq 0 ] &&
            ! integration_plan_merge "$_cela_branch" "$_cela_commit" "$_cela_target" "Land the epic $_cela_id" \
                "merge $_cela_into into the epic in $_cela_tree, commit there, and land again"
    }; then
        # shellcheck disable=SC2086
        integration_release_locks $_cela_locks
        return 1
    fi
    _cela_merge="$(git -C "$_cela_target" rev-parse HEAD)"
    [ -n "$_cela_open" ] || state_v2_write_scalar "$_ce_dir/landed" "$(printf '%s\t%s\t%s' "$_cela_commit" "$_cela_into" "$_cela_merge")" || true
    # shellcheck disable=SC2086
    integration_release_locks $_cela_locks
    if [ "$_cela_had" -eq 1 ]; then printf 'The epic %s is already merged: %s contains its commit %.12s. Nothing was changed there.\n' "$_cela_id" "$_cela_into" "$_cela_commit"
    else printf 'Landed the epic %s into %s: merge commit %.12s. Nothing was pushed.\n' "$_cela_id" "$_cela_into" "$_cela_merge"; fi
    if [ -n "$_cela_open" ]; then printf 'It goes on with: %s\n' "$_cela_open"
    else integration_plan_retire "$_cela_branch" "$_cela_keep"; fi
}

cmd_epic_remove() {
    [ "$#" -eq 1 ] || { cli_invalid epic 'remove needs one epic' || return 1; }
    workflow_plan_agent_guard epic 'remove an epic' 'do it from your own terminal' || return 1
    cmd_epic_dir "$1" || return 1
    _cerm_running="$(epic_view rows "$_ce_dir" | awk -F '\t' '$1 == "P" && ($3 == "running" || $3 == "asking") { printf "%s%s", n++ ? ", " : "", $2 }')"
    if [ -n "$_cerm_running" ]; then
        cli_error epic part_running "these parts are running: $_cerm_running" 'wait for them, or cancel their runs with hydra workflow cancel'
        return 1
    fi
    state_v2_write_scalar "$_ce_dir/removed" "$(date +%s)" || return 1
    printf 'Removed the epic %s from the list. Its branches and heads are kept.\n' "$1"
}

cmd_epic() {
    _ce_action="${1:-}"
    [ "$#" -eq 0 ] || shift
    case "$_ce_action" in
        schema) [ "$#" -eq 0 ] || { cli_invalid epic 'schema takes no arguments' || return 1; }; cmd_epic_schema ;;
        new) cmd_epic_new "$@" ;;
        propose) cmd_epic_propose "$@" ;;
        list) cmd_epic_list "$@" ;;
        show) cmd_epic_show "$@" ;;
        approve) cmd_epic_approve "$@" ;;
        status) cmd_epic_status "$@" ;;
        pause|continue) cmd_epic_pause "$_ce_action" "$@" ;;
        retry|replan|done) cmd_epic_part "$_ce_action" "$@" ;;
        land) cmd_epic_land "$@" ;;
        measure) cmd_epic_measure "$@" ;;
        notes) cmd_epic_notes "$@" ;;
        decide) cmd_epic_decide "$@" ;;
        steer) cmd_epic_steer "$@" ;;
        remove) cmd_epic_remove "$@" ;;
        --tui-data) cmd_epic_tui_data ;;
        # Internal: the end of a part's run takes the epic on.
        --advance) [ "$#" -eq 2 ] || return 2; epic_advance_after "$1" "$2" ;;
        # Internal: the goal's criteria are measured apart from the command that merged.
        --measure) [ "$#" -eq 1 ] || return 2; _ce_dir="$(epic_dir "$1")" && epic_measure "$_ce_dir" ;;
        ''|-h|--help) cmd_epic_usage; [ -n "$_ce_action" ] ;;
        *) cli_error epic invalid_arguments "unknown epic command '$_ce_action'" 'run hydra epic --help'; return 1 ;;
    esac
}

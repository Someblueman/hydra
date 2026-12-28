#!/bin/sh
# Epics: a goal and its parts, a graph of plans. Records live in the project's
# state directory, epics/<id>/: draft.json is what was proposed last,
# approved.json and policy.json what the user approved, head the epic's own
# headless head, whose branch collects the results, and parts/<part>/ what was
# started for a part. The state of a part is worked out from these, never
# stored (src/fleet/plan/epic_state.c).

# Usage: epic_dir <id>
epic_dir() {
    case "$1" in ''|*[!a-z0-9_-]*) return 1 ;; esac
    _ed_project="$(hydra_get_project_id)" || return 1
    printf '%s/epics/%s\n' "$(state_v2_project_dir "$_ed_project")" "$1"
}

# Usage: epic_scalar <file>
epic_scalar() { sed -n '1p' "$1" 2>/dev/null || true; }

# The checkout an epic starts from and lands in.
epic_checkout() {
    _ec_project="$(hydra_get_project_id)" || return 1
    _ec_root="$(epic_scalar "$(state_v2_project_dir "$_ec_project")/repo-root")"
    [ -d "$_ec_root" ] || _ec_root="$(get_repo_root)" || return 1
    printf '%s\n' "$_ec_root"
}

# Usage: epic_worktree <epic-dir>
# The worktree of an approved epic's branch.
epic_worktree() {
    _ew_head="$(epic_scalar "$1/head")"
    [ -n "$_ew_head" ] || return 1
    _ew_tree="$(epic_scalar "${1%/epics/*}/heads/$_ew_head/worktree")"
    [ -n "$_ew_tree" ] && [ -d "$_ew_tree" ] || return 1
    printf '%s\n' "$_ew_tree"
}

# Usage: epic_over <epic-dir>
# Whether an epic is landed and the worktree of its branch is gone. Only a new
# worktree there (hydra resume) can give it something to show again, so this is
# asked every time, and starts no process: a project keeps its landed epics.
epic_over() {
    [ -f "$1/landed" ] || return 1
    _eo_head="" _eo_tree=""
    { IFS= read -r _eo_head < "$1/head"; } 2>/dev/null || :
    [ -n "$_eo_head" ] || return 0
    { IFS= read -r _eo_tree < "${1%/epics/*}/heads/$_eo_head/worktree"; } 2>/dev/null || :
    [ -z "$_eo_tree" ] || [ ! -d "$_eo_tree" ]
}

# Usage: epic_head_root <head-dir>
# Where the plan of a head that plans a part starts from.
epic_head_root() {
    _ehr_epic="$(cut -f1 "$1/epic")" || return 1
    epic_worktree "${1%/heads/*}/epics/$_ehr_epic"
}

# Usage: epic_view <rows|status|json> <epic-dir>
epic_view() {
    _ev_document=approved.json
    [ -f "$2/approved.json" ] || _ev_document=draft.json
    _ev_tree="$(epic_worktree "$2")" || _ev_tree="$(epic_checkout)" || return 1
    workflow_plan_tool "epic-$1" "${2%/epics/*}" "${2##*/}" "$_ev_document" "$_ev_tree"
}

# Usage: epic_part_state <epic-dir> <part>
epic_part_state() { epic_view rows "$1" | awk -F '\t' -v id="$2" '$1 == "P" && $2 == id { print $3 }'; }

# Usage: epic_policy <epic-dir> <output-dir>
# Writes policy.json: the project's plan policy, which also authorizes the
# agent profile of the head that proposed the epic.
epic_policy() {
    _load_lib workflow_plan_proposal
    workflow_plan_head_policy "${1%/epics/*}/heads/$(epic_scalar "$1/owner")" "$2"
}

# Usage: epic_compile <document> <part> <attempt> <policy> <root> <output-dir> [<epic-dir>]
# Compiles the plan a part carries into <output-dir>/compiled.json and sets
# _epc_digest. Diagnostics are left in <output-dir>/compile.json. With the
# epic's records, its agents also hear the goal and what other parts left.
epic_compile() {
    workflow_plan_tool epic-plan "$1" "$2" "$3" ${7:+"$7"} > "$6/plan.json" || return 1
    rm -f "$6/compiled.json"
    (cd "$5" && workflow_plan_tool compile "$6/plan.json" "$4" "$5" "$6/compiled.json") > "$6/compile.json" 2>&1 || return 1
    _epc_digest="$(sed -n 's/.*"sha256":"\([0-9a-f]\{64\}\)".*/\1/p' "$6/compile.json")"
    [ "${#_epc_digest}" -eq 64 ]
}

# Usage: epic_problem <part-dir> <text>
epic_problem() { state_v2_write_scalar "$1/problem" "$(printf '%s' "$2" | tr '\n\t\r' '   ' | cut -c1-900)"; }

# Usage: epic_error_text <log>
# The last error a command printed and its next step, as one line.
epic_error_text() {
    awk '/^Error: / { error = substr($0, 8); next_step = "" } /^Next: / { next_step = "; " substr($0, 7) } NF { last = $0 }
        END { print error == "" ? last : error next_step }' "$1"
}

# Usage: epic_launch <epic-dir> <part> <worktree> <host> <slots>
# Starts the plan a part carries, from the epic's branch as it is now, and sets
# _el_host to the computer that does it. Returns 2, and starts nothing, when
# that is this one and it has no slot left.
epic_launch() {
    _el_part="$1/parts/$2"
    hydra_private_mkdir "$_el_part" || return 1
    _el_attempt="$(epic_scalar "$_el_part/attempt")"
    _el_tmp="$(mktemp -d "$1/.launch.XXXXXX")" || return 1
    if ! epic_compile "$1/approved.json" "$2" "${_el_attempt:-1}" "$1/policy.json" "$3" "$_el_tmp" "$1"; then
        _load_lib workflow_plan_proposal
        epic_problem "$_el_part" "its plan cannot start: $(workflow_plan_diagnostics < "$_el_tmp/compile.json")"
        rm -rf "$_el_tmp"
        return 1
    fi
    # A part for any computer goes to a free one with a slot left, and stays
    # here only when there is none.
    _el_host="$4"
    if [ "$_el_host" = any ]; then
        # shellcheck disable=SC2046 # Names of computers have no spaces.
        if ! _el_host="$(workflow_plan_tool away-place "$_el_tmp/compiled.json" any "$3" "${1%/epics/*}/workflows/runs" $(epic_full_hosts "$1"))"; then _el_host=local; fi
        _el_host="$(printf '%s\n' "$_el_host" | cut -f1)"
    fi
    if [ "$_el_host" = local ] && [ "$5" -le 0 ]; then rm -rf "$_el_tmp"; return 2; fi
    # Runs belong to the conversation that proposed the epic while it is there.
    _el_owner="$(epic_scalar "$1/owner")" _el_instance=""
    [ -z "$_el_owner" ] || _el_instance="$(epic_scalar "${1%/epics/*}/heads/$_el_owner/current-instance")"
    [ -n "$_el_instance" ] || _el_owner=""
    state_v2_write_scalar "$_el_part/launch" "$_epc_digest" || return 1
    _load_lib cmd_plan
    if (
        HYDRA_EPIC_PART="$(printf '%s\t%s' "${1##*/}" "$2")"
        HYDRA_PLAN_HOST="$_el_host"
        export HYDRA_EPIC_PART HYDRA_PLAN_HOST
        cmd_plan_launch "$_epc_digest" "$_el_owner" "$_el_instance" "$_el_tmp/compiled.json" "$3"
    ) > "$_el_tmp/launch.log" 2>&1; then
        if [ "$_el_host" = local ]; then printf 'Started %s.\n' "$2"; else printf 'Started %s on %s.\n' "$2" "$_el_host"; fi
        _el_status=0
    else
        epic_problem "$_el_part" "$(epic_error_text "$_el_tmp/launch.log")"
        _el_status=1
    fi
    rm -rf "$_el_tmp"
    return "$_el_status"
}

# Usage: epic_plan_part <epic-dir> <part> <worktree>
# Starts the agent that plans a part with the user, on the epic's branch.
epic_plan_part() {
    _epp_part="$1/parts/$2" _epp_project="$(hydra_get_project_id)" || return 1
    hydra_private_mkdir "$_epp_part" || return 1
    _epp_branch="${1##*/}-$2-plan" _epp_try=1
    while state_v2_find_head_by_branch "$_epp_project" "$_epp_branch" >/dev/null 2>&1 || git_branch_exists "$_epp_branch"; do
        _epp_try=$((_epp_try + 1))
        _epp_branch="${1##*/}-$2-plan-$_epp_try"
    done
    _epp_profile="$(epic_scalar "$1/profile")"
    _epp_tmp="$(mktemp -d "$1/.plan.XXXXXX")" || return 1
    if workflow_plan_tool epic-prompt "${1%/epics/*}" "${1##*/}" approved.json "$3" "$2" "$_epp_branch" "$_epp_profile" > "$_epp_tmp/prompt" &&
        (cd "$3" && HYDRA_NO_SWITCH=1 HYDRA_NONINTERACTIVE=1 "$HYDRA_BIN_PATH" spawn "$_epp_branch" ${_epp_profile:+--profile "$_epp_profile"} \
            --prompt-file "$_epp_tmp/prompt") > "$_epp_tmp/log" 2>&1 < /dev/null &&
        _epp_head="$(state_v2_find_head_by_branch "$_epp_project" "$_epp_branch")" &&
        state_v2_write_scalar "$(state_v2_head_dir "$_epp_project" "$_epp_head")/epic" "$(printf '%s\t%s' "${1##*/}" "$2")" &&
        state_v2_write_scalar "$_epp_part/head" "$_epp_head"; then
        rm -f "$_epp_part/launch" "$_epp_part/problem"
        rm -rf "$_epp_tmp"
        printf 'An agent now plans %s with you: hydra switch %s\n' "$2" "$_epp_branch"
        return 0
    fi
    epic_problem "$_epp_part" "its planning agent did not start: $(epic_error_text "$_epp_tmp/log")"
    rm -rf "$_epp_tmp"
    return 1
}

# Usage: epic_review_part <epic-dir> <part> <worktree>
# Starts the agent that reviews, at a milestone, whether the epic is on course.
# It starts from the epic's branch and ends with hydra epic steer.
epic_review_part() {
    _erp_part="$1/parts/$2" _erp_project="$(hydra_get_project_id)" || return 1
    hydra_private_mkdir "$_erp_part" || return 1
    _erp_branch="${1##*/}-$2-review" _erp_try=1
    while state_v2_find_head_by_branch "$_erp_project" "$_erp_branch" >/dev/null 2>&1 || git_branch_exists "$_erp_branch"; do
        _erp_try=$((_erp_try + 1))
        _erp_branch="${1##*/}-$2-review-$_erp_try"
    done
    _erp_profile="$(epic_scalar "$1/profile")"
    _erp_tmp="$(mktemp -d "$1/.review.XXXXXX")" || return 1
    if workflow_plan_tool epic-review-prompt "${1%/epics/*}" "${1##*/}" approved.json "$3" "$2" > "$_erp_tmp/prompt" &&
        (cd "$3" && HYDRA_NO_SWITCH=1 HYDRA_NONINTERACTIVE=1 "$HYDRA_BIN_PATH" spawn "$_erp_branch" ${_erp_profile:+--profile "$_erp_profile"} \
            --prompt-file "$_erp_tmp/prompt") > "$_erp_tmp/log" 2>&1 < /dev/null &&
        _erp_head="$(state_v2_find_head_by_branch "$_erp_project" "$_erp_branch")" &&
        state_v2_write_scalar "$_erp_part/head" "$_erp_head"; then
        rm -rf "$_erp_tmp"
        printf 'An agent now reviews the epic at the milestone %s: hydra switch %s\n' "$2" "$_erp_branch"
        epic_tell_owner "$1" "Hydra: the epic ${1##*/} reached its milestone $2, and the agent in $_erp_branch reviews whether it is on course. Tell the user."
        return 0
    fi
    epic_problem "$_erp_part" "its reviewing agent did not start: $(epic_error_text "$_erp_tmp/log")"
    rm -rf "$_erp_tmp"
    return 1
}

# Usage: epic_start_proposed <epic-dir> <part> <branch>
# Starts the plan a part's agent published, when the user allowed plans to
# start without them and this one is inside what they allowed. A plan that is
# not waits for the user, and the conversation that proposed the epic hears why.
epic_start_proposed() {
    [ -f "$1/plans" ] || return 0
    _load_libs cmd_plan workflow_plan_proposal
    parallel_head_load "$3" >/dev/null 2>&1 || return 0
    _esd_head="$PARALLEL_HEAD_ID" _esd_dir="$PARALLEL_HEAD_DIR"
    _esd_instance="$(epic_scalar "$_esd_dir/current-instance")"
    hydra_valid_id "$_esd_instance" || return 0
    _esd_tmp="$(cmd_plan_scratch "$_esd_dir")" || return 1
    cp "$_esd_dir/planning/draft.json" "$_esd_tmp/draft.json" || { rm -rf "$_esd_tmp"; return 1; }
    _esd_compiled="$_esd_tmp/compiled.json"
    # shellcheck disable=SC2154 # cmd_plan_compile sets these.
    if ! cmd_plan_compile "$3" "$_esd_tmp" > "$_esd_tmp/log" 2>&1 ||
        # The user approved the epic's policy, whatever the project's is now.
        ! (cd "$_cpc_root" && workflow_plan_tool compile "$_cpc_plan" "$1/policy.json" "$_cpc_root" "$_esd_tmp/within.json" --assets-dir "$_cpc_dir/assets") > "$_esd_tmp/log" 2>&1; then
        _esd_compiled=-
    fi
    _esd_answer="$(workflow_plan_tool epic-alone "$1" "$2" "$_esd_tmp/draft.json" "$_esd_compiled" 2>/dev/null)" || _esd_answer=""
    case "$_esd_answer" in
        start*)
            # No more parts run on a computer than the user allows there.
            if ! epic_view rows "$1" > "$1/rows.tmp2" || ! mv "$1/rows.tmp2" "$1/rows.tmp"; then rm -rf "$_esd_tmp"; return 1; fi
            _esd_host="$(printf '%s\n' "$_esd_answer" | cut -f2)"
            # What was checked is what starts, whatever was published meanwhile.
            # shellcheck disable=SC2154
            if { [ "$_esd_host" = any ] || [ "$(epic_slots "$1" "$_esd_host")" -gt 0 ]; } &&
                [ "$(_event_digest "$_esd_dir/planning/draft.json" 2>/dev/null)" = "$(_event_digest "$_esd_tmp/draft.json")" ] &&
                cmd_plan_launch "$_cpc_digest" "$_esd_head" "$_esd_instance" "$_esd_tmp/compiled.json" "$_cpc_root" > "$_esd_tmp/log" 2>&1 &&
                workflow_plan_tool epic-alone-took "$1" "$2" "$_esd_tmp/draft.json" > /dev/null; then
                printf 'Started the plan %s wrote for %s, as you allowed.\n' "$3" "$2"
                epic_tell_owner "$1" "Hydra: in the epic ${1##*/}, the plan that $3 wrote for the part $2 started without the user, as the user allowed. Tell the user."
            fi ;;
        held*)
            _esd_why="$(printf '%s\n' "$_esd_answer" | cut -f2)"
            printf 'The plan %s wrote for %s waits for you, because %s.\n' "$3" "$2" "$_esd_why"
            epic_tell_owner "$1" "Hydra: in the epic ${1##*/}, the plan that $3 wrote for the part $2 waits for the user, because $_esd_why. The user reviews it with hydra plan show $3. Tell the user; do not approve it yourself." ;;
    esac
    rm -rf "$_esd_tmp"
}

# Usage: epic_merge <epic-dir> <part> <worker> <worktree>
# Merges a part's verified result into the epic's branch, and keeps what the
# part leaves for the others.
epic_merge() {
    _em_part="$1/parts/$2"
    hydra_private_mkdir "$_em_part" || return 1
    _em_before="$(git -C "$4" rev-parse --verify --quiet 'HEAD^{commit}')" || _em_before=""
    _load_libs hooks integration integration_plan kill
    _em_log="$(mktemp "$1/.merge.XXXXXX")" || return 1
    if (HYDRA_NONINTERACTIVE=1; export HYDRA_NONINTERACTIVE; cd "$4" && integration_land_verified "$3" "" 0 0 "$4") > "$_em_log" 2>&1 < /dev/null; then
        rm -f "$_em_part/problem" "$_em_log"
        workflow_plan_tool epic-handoff "${1%/epics/*}" "${1##*/}" "$4" "$2" "${_em_before:--}" > /dev/null 2>&1 || true
        printf 'Merged %s into the epic'"'"'s branch.\n' "$2"
        return 0
    fi
    epic_problem "$_em_part" "in the epic's worktree $4: $(epic_error_text "$_em_log")"
    rm -f "$_em_log"
    return 1
}

# Usage: epic_merge_branch <branch> <commit> <worktree> <into> <message> <next step on a conflict>
# Merges an epic's branch into another epic's worktree, under the locks a
# landing holds. Run it in a subshell.
epic_merge_branch() {
    git_isolate_config
    parallel_head_load "$1" || return 1
    integration_plan_preflight "$1" "$2" "$3" "$4" || return 1
    ! integration_plan_has "$3" "$2" || return 0
    integration_land_lock "integration_${PARALLEL_HEAD_ID}" 'land source operation' || return 1
    integration_land_lock "integration_target_${LIFECYCLE_PROJECT_ID}" 'land target operation' || { release_lock "integration_${PARALLEL_HEAD_ID}"; return 1; }
    _emb_status=0
    integration_plan_has "$3" "$2" || integration_plan_merge "$1" "$2" "$3" "$5" "$6" || _emb_status=1
    integration_release_locks "integration_${PARALLEL_HEAD_ID}" "integration_target_${LIFECYCLE_PROJECT_ID}"
    return "$_emb_status"
}

# Usage: epic_merge_inner <epic-dir> <part> <inner epic> <worktree>
# Merges the branch of an epic whose parts are all done into the epic it is a
# part of, as that part's result.
epic_merge_inner() {
    _emi_part="$1/parts/$2" _emi_dir="${1%/*}/$3"
    hydra_private_mkdir "$_emi_part" || return 1
    _load_libs hooks integration integration_plan kill
    if ! _emi_tree="$(epic_worktree "$_emi_dir")"; then
        epic_problem "$_emi_part" "the worktree of the epic $3 is not available; bring it back with hydra resume $3-epic"
        return 1
    fi
    if ! integration_plan_tracked_clean "$_emi_tree"; then
        epic_problem "$_emi_part" "the worktree $_emi_tree of the epic $3 has uncommitted changes; commit them there or undo them"
        return 1
    fi
    _emi_commit="$(git -C "$_emi_tree" rev-parse --verify --quiet 'HEAD^{commit}')" && _emi_before="$(git -C "$4" rev-parse --verify --quiet 'HEAD^{commit}')" &&
        _emi_into="$(git -C "$4" branch --show-current)" && [ -n "$_emi_into" ] || return 1
    _emi_log="$(mktemp "$1/.merge.XXXXXX")" || return 1
    if (HYDRA_NONINTERACTIVE=1; export HYDRA_NONINTERACTIVE; epic_merge_branch "$3-epic" "$_emi_commit" "$4" "$_emi_into" "Merge the epic $3 as the part $2 of ${1##*/}" \
        "merge $_emi_into into the epic $3 in $_emi_tree, commit there, and go on with hydra epic continue ${1##*/}") > "$_emi_log" 2>&1 < /dev/null &&
        state_v2_write_scalar "$_emi_dir/landed" "$(printf '%s\t%s\t%s' "$_emi_commit" "$_emi_into" "$(git -C "$4" rev-parse HEAD)")"; then
        rm -f "$_emi_part/problem" "$_emi_log"
        workflow_plan_tool epic-handoff "${1%/epics/*}" "${1##*/}" "$4" "$2" "$_emi_before" > /dev/null 2>&1 || true
        printf 'Merged the epic %s into the epic'"'"'s branch as its part %s.\n' "$3" "$2"
        # Its branch has nothing left that the outer epic lacks. A goal that
        # is still to be measured there keeps the worktree it is measured from.
        if epic_goal_due "$_emi_dir"; then epic_measure_detached "$_emi_dir"
        else (parallel_head_load "$3-epic" && integration_plan_retire "$3-epic" 0) > /dev/null 2>&1 || true; fi
        return 0
    fi
    epic_problem "$_emi_part" "the epic $3 does not merge in the epic's worktree $4: $(epic_error_text "$_emi_log")"
    rm -f "$_emi_log"
    return 1
}

# Usage: epic_slots <epic-dir> <host>
# How many more parts may run on that computer now; "-" is this one. The user's
# limit holds for each computer.
epic_slots() {
    _es_limit="$(epic_scalar "$1/parallel")"
    printf '%s\n' $((${_es_limit:-2} - $(awk -F '\t' -v host="$2" '$1 == "P" && ($3 == "running" || $3 == "asking") && $10 == host { n++ } END { print n + 0 }' "$1/rows.tmp")))
}

# Usage: epic_full_hosts <epic-dir>
# The other computers that run as many parts as the user allows on each.
epic_full_hosts() {
    awk -F '\t' '$1 == "P" && $10 != "-" { print $10 }' "$1/rows.tmp" | sort -u |
        while IFS= read -r _efh_host; do [ "$(epic_slots "$1" "$_efh_host")" -gt 0 ] || printf '%s\n' "$_efh_host"; done
}

# Usage: epic_start_planned <epic-dir> <part> <worktree> <wish>
# Starts a part that is ready, if the computer it is for has a slot left.
epic_start_planned() {
    epic_view rows "$1" > "$1/rows.tmp2" && mv "$1/rows.tmp2" "$1/rows.tmp" || return 1
    case "$4" in
        -|any) _esp_slots="$(epic_slots "$1" -)" ;;
        *) _esp_slots="$(epic_slots "$1" "$4")" ;;
    esac
    [ "$4" = any ] || [ "$_esp_slots" -gt 0 ] || return 0
    epic_launch "$1" "$2" "$3" "$(printf '%s\n' "$4" | sed 's/^-$/local/')" "$_esp_slots"
}

# Usage: epic_recover <epic-dir> <worktree>
# Starts failed parts over as far as the user allows, and says what it did
# here and to the conversation that proposed the epic.
epic_recover() {
    _er_retries="$(epic_scalar "$1/retries")"
    workflow_plan_tool epic-recover "${1%/epics/*}" "${1##*/}" "$2" "${_er_retries:-1}" 2>/dev/null > "$1/recover.tmp" || { rm -f "$1/recover.tmp"; return 0; }
    while IFS="$(printf '\t')" read -r _er_kind _er_part _er_a _er_b _er_why; do
        case "$_er_kind" in
            retry) _er_text="the part $_er_part failed and is tried again, attempt $((_er_a + 1)) of $((_er_b + 1)): $_er_why" ;;
            conflict) _er_text="the result of the part $_er_part conflicts with what other parts merged, so the part is done again on the epic's branch as it is now, attempt $((_er_a + 1)) of $((_er_b + 1))" ;;
            replan) _er_text="the part $_er_part failed after $((_er_a + 1)) attempts, so an agent plans it anew with the user, who approves that plan: $_er_why" ;;
            stalled) _er_text="the part $_er_part gave no sign of life for a while; see hydra plan status $_er_a, and go on with hydra workflow resume $_er_a" ;;
            *) continue ;;
        esac
        printf 'Epic %s: %s\n' "${1##*/}" "$_er_text"
        epic_tell_owner "$1" "Hydra: in the epic ${1##*/}, $_er_text. Tell the user; do not repair it yourself."
    done < "$1/recover.tmp"
    rm -f "$1/recover.tmp"
}

# Usage: epic_advance_locked <epic-dir> <worktree> <again>
# Merges what succeeded, then starts what became ready. With again, results
# that could not be merged before are tried once more.
epic_advance_locked() {
    epic_view rows "$1" > "$1/rows.tmp" || return 1
    while IFS="$(printf '\t')" read -r _ea_kind _ea_part _ea_state _ea_planned _ea_branch _ea_run _ea_worker _ea_missing _ea_wish _ea_host; do
        [ "$_ea_kind" = P ] || continue
        case "$_ea_state:$3" in
            merging:*|conflict:1)
                if [ "$_ea_planned" = epic ]; then epic_merge_inner "$1" "$_ea_part" "${_ea_worker%-epic}" "$2" || true
                else epic_merge "$1" "$_ea_part" "$_ea_worker" "$2" || true; fi ;;
        esac
    done < "$1/rows.tmp"
    # A part that failed, or whose result did not merge, may start over.
    [ -f "$1/paused" ] || epic_recover "$1" "$2"
    # Merging can change what is ready.
    epic_view rows "$1" > "$1/rows.tmp" || return 1
    if [ ! -f "$1/paused" ]; then
        cp "$1/rows.tmp" "$1/ready.tmp" || return 1
        while IFS="$(printf '\t')" read -r _ea_kind _ea_part _ea_state _ea_planned _ea_branch _ea_run _ea_worker _ea_missing _ea_wish _ea_host; do
            if [ "$_ea_kind:$_ea_state:$_ea_planned" = P:proposed:open ]; then epic_start_proposed "$1" "$_ea_part" "$_ea_branch" || true; fi
            [ "$_ea_kind:$_ea_state" = P:ready ] || continue
            if [ "$_ea_planned" = review ]; then epic_review_part "$1" "$_ea_part" "$2" || true
            elif [ "$_ea_planned" = open ]; then epic_plan_part "$1" "$_ea_part" "$2" || true
            else epic_start_planned "$1" "$_ea_part" "$2" "$_ea_wish" || true; fi
        done < "$1/ready.tmp"
        rm -f "$1/ready.tmp"
    fi
    epic_finished "$1"
    rm -f "$1/rows.tmp"
}

# Usage: epic_finished <epic-dir>
# Tells the conversation that proposed the epic, once, that every part is done.
epic_finished() {
    awk -F '\t' '$1 == "E" { exit !($3 == $4) }' "$1/rows.tmp" || return 0
    if [ -f "$1/parent" ]; then
        # The epic this one is a part of merges it; that takes a lock of its own.
        _ef_outer="$(cut -f1 "$1/parent")"
        (cd "$(epic_checkout)" && workflow_plan_tool detach /dev/null "$HYDRA_BIN_PATH" epic --advance "$_ef_outer" - > /dev/null) || true
        [ -f "$1/finished" ] || ! state_v2_write_scalar "$1/finished" "$(date +%s)" || printf 'Every part of %s is done. Its result goes onto the branch of the epic %s.\n' "${1##*/}" "$_ef_outer"
        return 0
    fi
    [ ! -f "$1/finished" ] || return 0
    state_v2_write_scalar "$1/finished" "$(date +%s)" || return 1
    printf 'Every part of %s is done. Land it with: hydra epic land %s\n' "${1##*/}" "${1##*/}"
    epic_tell_owner "$1" "Hydra: every part of the epic ${1##*/} is done. Tell the user, who lands it with hydra epic land ${1##*/}. Do not land it yourself."
}

# Usage: epic_tell_owner <epic-dir> <message>
epic_tell_owner() {
    _eto_branch="$(epic_scalar "${1%/epics/*}/heads/$(epic_scalar "$1/owner")/branch")"
    [ -n "$_eto_branch" ] || return 0
    _load_lib messages
    send_message "$_eto_branch" "$2" hydra note inbox >/dev/null 2>&1 || true
}

# Usage: epic_goal_due <epic-dir>
# Whether the goal has criteria that were not measured, as they are approved
# now, on the commit the epic's branch is at.
epic_goal_due() {
    [ -f "$1/approved.json" ] && grep -q '"done_when":' "$1/approved.json" || return 1
    epic_worktree "$1" >/dev/null || return 1
    # Measured there, and with the criteria as they are approved now.
    [ "$(epic_view rows "$1" | awk -F '\t' '$1 == "G" { print $5 }')" != current ]
}

# Usage: epic_goal_tree <epic-dir> <commit>
# A checkout of that commit to measure in, apart from the epic's worktree,
# where parts are merged meanwhile. It is kept between measurements, with what
# builds left there that Git ignores, so that a second build is a short one.
epic_goal_tree() {
    _egt_tree="$1/goal/tree"
    if [ -e "$_egt_tree/.git" ] && git -C "$_egt_tree" -c core.hooksPath=/dev/null checkout --quiet --force --detach "$2" 2>/dev/null; then
        git -C "$_egt_tree" clean -fdq 2>/dev/null || true
        return 0
    fi
    rm -rf "$_egt_tree"
    git -C "$(epic_checkout)" worktree prune 2>/dev/null || true
    git -C "$(epic_checkout)" -c core.hooksPath=/dev/null worktree add --quiet --force --detach "$_egt_tree" "$2"
}

# Usage: epic_measure <epic-dir> [again]
# Runs the commands of the goal's criteria on the commit the epic's branch is
# at, until the branch stays where the latest measurement was. Results are in
# goal/<commit>/, and goal/latest names the commit measured last. With again,
# a commit that was measured is measured once more.
epic_measure() (
    [ -f "$1/approved.json" ] && grep -q '"done_when":' "$1/approved.json" || exit 0
    [ "${2:-}" = again ] || epic_goal_due "$1" || exit 0
    unset HYDRA_HEAD_ID HYDRA_INSTANCE_ID HYDRA_WORKFLOW_STEP HYDRA_PLAN_ALLOW_AGENT HYDRA_EPIC_PART HYDRA_PLAN_HOST
    hydra_private_mkdir "$1/goal" || exit 1
    _em_lock="epic_goal_$(hydra_get_project_id)_${1##*/}"
    # Whoever measures now looks at the branch again when it is done.
    acquire_lock "$_em_lock" 'measure the goal of an epic' "${3:-200}" || exit 0
    trap 'release_lock "$_em_lock"' EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM
    _em_again="${2:-}" _em_rounds=0
    while [ "$_em_again" = again ] || epic_goal_due "$1"; do
        _em_again="" _em_rounds=$((_em_rounds + 1))
        [ "$_em_rounds" -le 16 ] || exit 1
        _em_tree="$(epic_worktree "$1")" && _em_commit="$(git -C "$_em_tree" rev-parse --verify --quiet 'HEAD^{commit}')" || exit 1
        _em_records="$1/goal/$_em_commit"
        rm -rf "$_em_records"
        hydra_private_mkdir "$_em_records" || exit 1
        epic_goal_tree "$1" "$_em_commit" > "$_em_records/.checkout.log" 2>&1 || { echo "Git could not check out commit $_em_commit to measure the goal" >&2; exit 1; }
        workflow_plan_tool epic-measure "$1/approved.json" "$1/goal/tree" "$_em_records" > "$_em_records/.results" 2> "$_em_records/.errors" < /dev/null || exit 1
        _em_before="$(epic_scalar "$1/goal/latest")"
        [ -z "$_em_before" ] || [ "$_em_before" = "$_em_commit" ] || state_v2_write_scalar "$1/goal/before" "$_em_before" || exit 1
        state_v2_write_scalar "$1/goal/latest" "$_em_commit" || exit 1
        # The output of earlier measurements is not kept; their results are.
        for _em_log in "$1"/goal/*/*.log; do
            case "$_em_log" in "$_em_records"/*) ;; *) rm -f "$_em_log" ;; esac
        done
        epic_goal_fell "$1"
    done
)

# Usage: epic_goal_fell <epic-dir>
# Tells the conversation that proposed the epic which criteria passed before
# the latest merges and fail now.
epic_goal_fell() {
    _egf_fell="$(epic_view rows "$1" | awk -F '\t' '$1 == "C" && $4 == "fell" { printf "%s%s", n++ ? ", " : "", $2 }')"
    [ -n "$_egf_fell" ] || return 0
    epic_tell_owner "$1" "Hydra: in the epic ${1##*/}, these criteria of the goal passed before the latest merge and fail now: $_egf_fell. hydra epic status ${1##*/} shows them. Tell the user."
}

# Usage: epic_measure_detached <epic-dir>
# Measures in a process of its own, so that no command waits for the checks.
epic_measure_detached() {
    epic_goal_due "$1" || return 0
    (cd "$(epic_checkout)" && workflow_plan_tool detach /dev/null "$HYDRA_BIN_PATH" epic --measure "${1##*/}" > /dev/null) || true
}

# Usage: epic_advance <epic-dir> [again]
# Then the goal's criteria are measured on what was merged.
epic_advance() {
    epic_advance_only "$@" || return 1
    epic_measure_detached "$1"
}

# Usage: epic_advance_only <epic-dir> [again]
epic_advance_only() (
    [ -f "$1/approved.json" ] && [ ! -f "$1/landed" ] && [ ! -f "$1/removed" ] || exit 0
    _ead_tree="$(epic_worktree "$1")" || {
        cli_error epic worktree_missing "the worktree of the epic ${1##*/} is not available" "bring it back with hydra resume ${1##*/}-epic"
        exit 1
    }
    # What an agent or a step inherits must not reach what starts here.
    unset HYDRA_HEAD_ID HYDRA_INSTANCE_ID HYDRA_WORKFLOW_STEP HYDRA_PLAN_ALLOW_AGENT
    # Parts start and end side by side, so what runs here meets their locks.
    HYDRA_LOCK_RETRIES="${HYDRA_LOCK_RETRIES:-200}"
    export HYDRA_LOCK_RETRIES
    _ead_lock="epic_$(hydra_get_project_id)_${1##*/}"
    # Another end of a run may be starting parts right now: wait for it.
    acquire_lock "$_ead_lock" 'advance an epic' 4800 || { cli_error epic busy "the epic ${1##*/} is being worked on by another process" 'try again in a moment'; exit 1; }
    trap 'release_lock "$_ead_lock"' EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM
    # A launch that never got as far as a record of its own is not under way.
    for _ead_launch in "$1"/parts/*/launch; do
        [ ! -f "$_ead_launch" ] || [ -d "${1%/epics/*}/workflows/launches/$(epic_scalar "$_ead_launch")" ] || rm -f "$_ead_launch"
    done
    if [ "${2:-}" = again ]; then _ead_again=1; else _ead_again=0; fi
    epic_advance_locked "$1" "$_ead_tree" "$_ead_again"
)

# Usage: epic_advance_detached <"epic<TAB>part"> <run-dir>
# The run's driver calls this when the run ended, so a process of its own
# waits for the driver and takes the epic on.
epic_advance_detached() (
    _eav_epic="$(printf '%s\n' "$1" | cut -f1)"
    _eav_dir="$(epic_dir "$_eav_epic")" && [ -d "$_eav_dir" ] || exit 0
    unset HYDRA_HEAD_ID HYDRA_INSTANCE_ID HYDRA_WORKFLOW_STEP HYDRA_PLAN_ALLOW_AGENT
    cd "$(epic_checkout)" || exit 1
    workflow_plan_tool detach /dev/null "$HYDRA_BIN_PATH" epic --advance "$_eav_epic" "${2##*/}" > /dev/null
)

# Usage: epic_proposed <head-dir>
# A head that plans a part published its plan: the epic may start it.
epic_proposed() (
    _epd_epic="$(cut -f1 "$1/epic")" && _epd_dir="$(epic_dir "$_epd_epic")" && [ -f "$_epd_dir/plans" ] || exit 0
    unset HYDRA_HEAD_ID HYDRA_INSTANCE_ID HYDRA_WORKFLOW_STEP HYDRA_PLAN_ALLOW_AGENT
    cd "$(epic_checkout)" || exit 1
    workflow_plan_tool detach /dev/null "$HYDRA_BIN_PATH" epic --advance "$_epd_epic" - > /dev/null
)

# Usage: epic_advance_after <epic-id> <run-id>
epic_advance_after() {
    _eaa_dir="$(epic_dir "$1")" || return 1
    _eaa_run="${_eaa_dir%/epics/*}/workflows/runs/$2" _eaa_tries=0
    # The driver still retires the run's verifier heads.
    while workflow_run_owner_active "$_eaa_run" && [ "$_eaa_tries" -lt 60 ]; do
        _eaa_tries=$((_eaa_tries + 1))
        sleep 1
    done
    hydra_private_touch "$_eaa_dir/advance.log" || return 1
    epic_advance "$_eaa_dir" >> "$_eaa_dir/advance.log" 2>&1
}

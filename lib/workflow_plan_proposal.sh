#!/bin/sh
# Head-associated drafts. Proposal publication never grants execution approval.

# Usage: workflow_plan_local_profile <head-dir>
# Prints the head's recorded agent profile when a plan can name it as a tool.
workflow_plan_local_profile() {
    _wplp_profile="$(sed -n '1p' "$1/profile" 2>/dev/null || true)"
    case "$_wplp_profile" in
        ''|-|none|[!a-z]*|*[!a-z0-9_-]*|*[-_]|*[-_][-_]*) return 0 ;;
    esac
    [ "${#_wplp_profile}" -le 64 ] || return 0
    printf '%s\n' "$_wplp_profile"
}

# Usage: workflow_plan_local_policy [profile]
# The guided local policy: two steps at a time, two hours in all, writes only
# inside heads the plan itself spawns (@spawned:*), and the head's own agent
# profile when it has one.
workflow_plan_local_policy() {
    _wplpol_tools='"sh","git","make"'
    [ -z "${1:-}" ] || _wplpol_tools="$_wplpol_tools,\"profile:$1\""
    printf '{"schema_version":1,"envelope":{"hosts":["local"],"tools":[%s],"effects":["execute","worktree"],"writes":["@spawned:*"],"parallelism":2,"timeout_seconds":7200,"artifact_bytes":1048576,"max_heads":4,"disk_mb":1024,"retry_budget":0,"repair_budget":0}}' "$_wplpol_tools"
}

# Usage: workflow_plan_project_policy
# Prints the path of the project's plan policy, writing the guided policy there
# (without an agent profile) the first time. It is the standing default every
# planning head plans under; hydra plan policy shows and edits it.
workflow_plan_project_policy() {
    _wppp_project="$(hydra_get_project_id)" || return 1
    _wppp_dir="$(state_v2_project_dir "$_wppp_project")" || return 1
    _wppp_file="$_wppp_dir/plan-policy.json"
    if [ ! -f "$_wppp_file" ]; then
        state_v2_write_scalar "$_wppp_file" "$(workflow_plan_local_policy "")" || return 1
    fi
    printf '%s\n' "$_wppp_file"
}

# Usage: workflow_plan_head_policy <head-dir> <planning-dir>
# Writes <planning-dir>/policy.json: the project's plan policy, which also
# authorizes the head's own agent profile when it has one, and names the
# user's default agent for steps.
workflow_plan_head_policy() {
    _wphp_project_policy="$(workflow_plan_project_policy)" || return 1
    _wphp_profile="$(workflow_plan_local_profile "$1")"
    _wphp_policy="$(workflow_plan_tool policy-for "$_wphp_project_policy" "${_wphp_profile:--}" "$(profile_default default-step-profile || echo -)")" || {
        echo 'The project plan policy is unreadable; reset it with hydra plan policy --reset.' >&2
        return 1
    }
    state_v2_write_scalar "$2/policy.json" "$_wphp_policy"
}

# Usage: workflow_plan_diagnostics < envelope.json
# Prints each diagnostic of a planning JSON envelope as "  <path>: <message>",
# with its recovery on the next line when it has one.
workflow_plan_diagnostics() {
    awk '
        function value(text, key,   i, rest, j, c, out) {
            i = index(text, "\"" key "\":\"")
            if (!i) return ""
            rest = substr(text, i + length(key) + 4); out = ""
            for (j = 1; j <= length(rest); j++) {
                c = substr(rest, j, 1)
                if (c == "\"") break
                if (c == "\\") { j++; c = substr(rest, j, 1); if (c == "n" || c == "t") c = " " }
                out = out c
            }
            return out
        }
        {
            text = $0
            while ((i = index(text, "{\"path\":\"")) > 0) {
                text = substr(text, i + 1)
                end = index(text, "}")
                item = end ? substr(text, 1, end - 1) : text
                printf "  %s: %s\n", value(item, "path"), value(item, "message")
                if (value(item, "recovery") != "") printf "    %s\n", value(item, "recovery")
                printed++
            }
            if (!printed && value($0, "message") != "") {
                printf "  %s\n", value($0, "message")
                if (value($0, "recovery") != "") printf "    %s\n", value($0, "recovery")
            }
        }'
}

# Exit statuses of propose once the revision is published and numbered. Any
# other non-zero status (1 refused, 2 usage) means nothing was published and
# the previous draft, if any, is unchanged.
WORKFLOW_PLAN_PROPOSE_FAILS_POLICY=3
WORKFLOW_PLAN_PROPOSE_UNCHECKED=4

# Usage: workflow_plan_proposal_check <planning-dir> <scratch-dir> <saved-label>
# Tells the publishing agent whether its draft passes the project's plan policy
# and, if not, exactly what to fix. Run under the head lock after publication;
# PARALLEL_HEAD_DIR names the head. Nothing is validated against the source
# checkout here: that happens when the user reviews the plan. Returns 0 when
# the published revision passes, WORKFLOW_PLAN_PROPOSE_FAILS_POLICY when it
# fails the policy and WORKFLOW_PLAN_PROPOSE_UNCHECKED when it could not be
# checked; the revision stays published in every case.
workflow_plan_proposal_check() {
    if ! workflow_plan_head_policy "$PARALLEL_HEAD_DIR" "$2" >/dev/null 2>&1 ||
        ! workflow_plan_tool check "$1/draft.json" "$2/policy.json" --assets-dir "$1/assets" > "$2/check.json" 2>/dev/null; then
        if [ -s "$2/check.json" ] && grep -q '"diagnostics":\[{' "$2/check.json"; then
            printf 'Proposal saved for %s, but it does not pass the project'"'"'s plan policy yet:\n' "$3"
            workflow_plan_diagnostics < "$2/check.json"
            printf 'Fix the plan and publish it again; it cannot be approved as it is. Nothing has run.\n'
            return "$WORKFLOW_PLAN_PROPOSE_FAILS_POLICY"
        fi
        printf 'Proposal saved for %s. Hydra could not check it against the project'"'"'s plan policy; the user will see any problem when reviewing it. Nothing has run.\n' "$3"
        return "$WORKFLOW_PLAN_PROPOSE_UNCHECKED"
    fi
    printf 'Proposal saved for %s; it passes the project'"'"'s plan policy. The user reviews it with hydra plan show and approves it with hydra plan approve, or in the control centre. Nothing has run.\n' "$3"
}

# Usage: workflow_plan_returned <planning-dir>
# Succeeds while the current draft is the exact revision the user sent back.
workflow_plan_returned() {
    [ -f "$1/returned" ] && [ -f "$1/draft.json" ] || return 1
    [ "$(sed -n '1p' "$1/returned")" = "$(_event_digest "$1/draft.json")" ]
}

# Records that the user requested changes to the current draft. The marker binds
# that exact draft digest, so neither review nor launch can use it until the
# agent republishes; the feedback is kept beside it for the agent to read.
workflow_plan_return() {
    [ -f "$1/draft.json" ] || { echo 'No proposal to return: the agent has not published a draft for this head.' >&2; return 1; }
    [ "${#2}" -le 4096 ] || { echo 'Feedback is limited to 4096 bytes.' >&2; return 1; }
    _wpr_digest="$(_event_digest "$1/draft.json")" || return 1
    state_v2_write_text "$1/feedback" "$2
" || return 1
    state_v2_write_scalar "$1/returned" "$_wpr_digest" || return 1
    printf 'Proposal %.12s for %s returned for changes. It cannot be validated or executed until the agent publishes a revision with hydra workflow plan propose.\n' "$_wpr_digest" "$3"
}

workflow_plan_proposal() (
    _wpp_action="$1"
    shift
    _wpp_policy=false
    _wpp_return=""
    case "$_wpp_action" in
        propose)
            _wpp_usage='Usage: hydra workflow plan propose <draft.json> [--branch <head>] [--asset NAME=FILE]...'
            [ $# -ge 1 ] || { echo "$_wpp_usage" >&2; exit 2; }
            _wpp_input="$1"
            shift
            _wpp_branch="" _wpp_assets="" _wpp_asset_count=0
            while [ $# -gt 0 ]; do
                [ $# -ge 2 ] || { echo "$_wpp_usage" >&2; exit 2; }
                case "$1" in
                    --branch) [ -z "$_wpp_branch" ] || { echo "$_wpp_usage" >&2; exit 2; }; _wpp_branch="$2" ;;
                    --asset)
                        case "$2" in
                            ?*=?*) ;;
                            *) echo 'Each --asset takes NAME=FILE, where NAME is a plan ID.' >&2; exit 2 ;;
                        esac
                        case "$2" in *'
'*) echo 'Asset paths cannot contain newlines.' >&2; exit 2 ;; esac
                        _wpp_asset_count=$((_wpp_asset_count + 1))
                        [ "$_wpp_asset_count" -le 16 ] || { echo 'A proposal carries at most 16 assets.' >&2; exit 2; }
                        _wpp_assets="$_wpp_assets$2
"
                        ;;
                    *) echo "$_wpp_usage" >&2; exit 2 ;;
                esac
                shift 2
            done
            [ -n "$_wpp_branch" ] || _wpp_branch="$(git symbolic-ref --quiet --short HEAD)" || exit 1
            ;;
        proposal)
            [ $# -ge 1 ] || exit 2
            _wpp_branch="$1"
            shift
            if [ $# -eq 1 ] && [ "$1" = --local-policy ]; then _wpp_policy=true
            elif [ $# -eq 2 ] && [ "$1" = --return ] && [ -n "$2" ]; then _wpp_return="$2"
            elif [ $# -ne 0 ]; then exit 2; fi
            ;;
        *) exit 2 ;;
    esac
    parallel_head_load "$_wpp_branch" || { echo 'Select an existing head before proposing a plan.' >&2; exit 1; }
    _wpp_dir="$PARALLEL_HEAD_DIR/planning"
    case "$_wpp_dir" in *'	'*|*'
'*) echo 'Planning paths cannot contain tabs or newlines.' >&2; exit 1 ;; esac
    umask 077
    if [ "$_wpp_action" = propose ] || [ "$_wpp_policy" = true ] || [ -n "$_wpp_return" ]; then
        mkdir -p "$_wpp_dir" || exit 1
        _wpp_lock="head_${PARALLEL_HEAD_ID}"
        acquire_lock "$_wpp_lock" 'publish planning proposal' "$PARALLEL_HEAD_ID" || exit 1
        _wpp_tmp=""
        trap '[ -z "$_wpp_tmp" ] || rm -rf "$_wpp_tmp"; release_lock "$_wpp_lock"' EXIT
        trap 'exit 130' INT
        trap 'exit 143' TERM
        trap 'exit 129' HUP
        if [ "$_wpp_action" = propose ]; then
            # Re-read under the head lock so a resumed instance cannot be
            # overwritten by a stale agent from the preceding conversation.
            parallel_head_load "$_wpp_branch" || exit 1
            if { [ -n "${HYDRA_HEAD_ID:-}" ] && [ "$HYDRA_HEAD_ID" != "$PARALLEL_HEAD_ID" ]; } ||
               { [ -n "${HYDRA_INSTANCE_ID:-}" ] && [ "$HYDRA_INSTANCE_ID" != "$LIFECYCLE_INSTANCE_ID" ]; }; then
                echo 'Proposal refused: this agent no longer owns the selected head instance.' >&2
                exit 1
            fi
            _wpp_tmp="$(mktemp -d "$_wpp_dir/.proposal.XXXXXX")" || exit 1
            mkdir "$_wpp_tmp/assets" || exit 1
            # Assets are private copies beside the draft. The source checkout
            # is never read or written; a republish replaces the whole set.
            while IFS= read -r _wpp_asset; do
                [ -n "$_wpp_asset" ] || continue
                workflow_plan_tool proposal-asset "${_wpp_asset%%=*}" "${_wpp_asset#*=}" "$_wpp_tmp/assets" > "$_wpp_tmp/result.json" || {
                    printf 'Asset %s refused: ' "${_wpp_asset%%=*}" >&2
                    cat "$_wpp_tmp/result.json" >&2
                    exit 1
                }
            done <<EOF
$_wpp_assets
EOF
            workflow_plan_tool proposal-copy "$_wpp_input" "$_wpp_tmp/draft.json" "$_wpp_tmp/assets" > "$_wpp_tmp/result.json" || {
                cat "$_wpp_tmp/result.json" >&2
                exit 1
            }
            rm -rf "$_wpp_dir/.assets.previous" || exit 1
            if [ -d "$_wpp_dir/assets" ]; then mv "$_wpp_dir/assets" "$_wpp_dir/.assets.previous" || exit 1; fi
            mv "$_wpp_tmp/assets" "$_wpp_dir/assets" || exit 1
            mv "$_wpp_tmp/draft.json" "$_wpp_dir/draft.json" || exit 1
            # A republished draft answers any earlier request for changes.
            rm -f "$_wpp_dir/returned" "$_wpp_dir/feedback"
            rm -rf "$_wpp_dir/.assets.previous"
            # Each publication is a new revision; approval binds one of them.
            _wpp_revision="$(sed -n '1p' "$_wpp_dir/revision" 2>/dev/null || true)"
            case "$_wpp_revision" in ''|*[!0-9]*) _wpp_revision=0 ;; esac
            _wpp_revision=$((_wpp_revision + 1))
            state_v2_write_scalar "$_wpp_dir/revision" "$_wpp_revision" || exit 1
            _wpp_saved="$_wpp_branch as revision $_wpp_revision"
            [ "$_wpp_asset_count" -eq 0 ] || _wpp_saved="$_wpp_saved with $_wpp_asset_count asset(s)"
            _wpp_status=0
            workflow_plan_proposal_check "$_wpp_dir" "$_wpp_tmp" "$_wpp_saved" || _wpp_status=$?
            # The plan of an epic's part may start without the user.
            if [ -f "$PARALLEL_HEAD_DIR/epic" ]; then _load_lib epic; epic_proposed "$PARALLEL_HEAD_DIR" || true; fi
            exit "$_wpp_status"
        fi
        if [ -n "$_wpp_return" ]; then
            workflow_plan_return "$_wpp_dir" "$_wpp_return" "$_wpp_branch"
            exit $?
        fi
        workflow_plan_returned "$_wpp_dir" && {
            echo 'This proposal was returned for changes. Wait for the agent to publish a revision with hydra workflow plan propose.' >&2
            exit 1
        }
        _wpp_local_profile="$(workflow_plan_local_profile "$PARALLEL_HEAD_DIR")"
        workflow_plan_head_policy "$PARALLEL_HEAD_DIR" "$_wpp_dir" || exit 1
        # The versioned projection below is parsed exactly; notes go only to a terminal.
        if [ -z "$_wpp_local_profile" ] && [ -t 2 ]; then
            printf 'Local policy for %s authorizes no agent profile: the head records none. Plans can run sh, git and make only.\n' "$_wpp_branch" >&2
        fi
    fi
    [ -f "$_wpp_dir/draft.json" ] || {
        echo 'No proposal from this agent yet. Ask it to discuss the objective, use hydra workflow plan schema, and publish with hydra workflow plan propose <draft.json>.' >&2
        exit 1
    }
    if workflow_plan_returned "$_wpp_dir"; then
        echo 'This proposal was returned for changes. Wait for the agent to publish a revision with hydra workflow plan propose.' >&2
        exit 1
    fi
    [ -f "$_wpp_dir/policy.json" ] || { echo 'Choose a local execution policy in Hydra before validating this proposal.' >&2; exit 1; }
    printf 'HYDRA_PLAN_PROPOSAL\t1\nP\t%s\t%s\n' "$_wpp_dir/draft.json" "$_wpp_dir/policy.json"
)

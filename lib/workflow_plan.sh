#!/bin/sh
# Optional planning projections feed the existing workflow runtime.

workflow_plan_tool() (
    cmd_fleet_dispatch workflow-plan "$@"
)

# Usage: workflow_plan_agent_guard <command> <action> [<next>]
# Refuses what only the user does (approving, running and landing a plan, its
# policy, the answer to a run's question) from inside an agent's head, where
# Hydra sets HYDRA_HEAD_ID and HYDRA_INSTANCE_ID, and from inside a step of a
# run, where it sets HYDRA_WORKFLOW_STEP, unless HYDRA_PLAN_ALLOW_AGENT=1.
# This guards against an obedient agent approving its own plan; it is not a
# security boundary, since the agent runs as the same user with the same files.
workflow_plan_agent_guard() {
    [ -n "${HYDRA_HEAD_ID:-}${HYDRA_INSTANCE_ID:-}${HYDRA_WORKFLOW_STEP:-}" ] || return 0
    [ "${HYDRA_PLAN_ALLOW_AGENT:-}" != 1 ] || return 0
    if [ -n "${HYDRA_HEAD_ID:-}${HYDRA_INSTANCE_ID:-}" ]; then
        _wpag_where="an agent's head (HYDRA_HEAD_ID or HYDRA_INSTANCE_ID is set)"
    else _wpag_where="a step of a run (HYDRA_WORKFLOW_STEP is set)"; fi
    cli_error "$1" agent_environment "refusing to $2 from inside $_wpag_where: the user approves plans" \
        "${3:-approve it from your own terminal with hydra plan approve, or in the control centre}; experts can set HYDRA_PLAN_ALLOW_AGENT=1"
    return 1
}

# Usage: workflow_decision_agent_guard <command>
workflow_decision_agent_guard() {
    workflow_plan_agent_guard "$1" "answer a run's question" "answer it from your own terminal or in the control centre's Inbox"
}

cmd_workflow_plan() (
    _cwp_action="${1:-}"
    case "$_cwp_action" in
        propose|proposal)
            _load_lib workflow_plan_proposal
            workflow_plan_proposal "$@"
            ;;
        --workspace-owner|--workspace-status)
            _load_lib workflow_plan_launch
            shift
            if [ "$_cwp_action" = --workspace-owner ]; then workflow_plan_launch_owner "$@"
            else workflow_plan_launch_status "$@"; fi
            ;;
        validate|compile)
            if [ "$_cwp_action" = validate ]; then _cwp_count=3; else _cwp_count=4; fi
            _cwp_usage='use validate <plan.json> <policy.json> or compile <plan.json> <policy.json> <new-output.json>, each with an optional --head <head> and --assets-dir <dir>, in this order'
            [ "$#" -ge "$_cwp_count" ] || { cli_error 'workflow plan' invalid_arguments "$_cwp_usage" 'run hydra workflow plan --help'; exit 1; }
            _cwp_plan="$2" _cwp_policy="$3" _cwp_output="${4:-}"
            shift "$_cwp_count"
            # A head that plans a part of an epic plans from the epic's branch.
            _cwp_head=""
            if [ "$#" -ge 2 ] && [ "$1" = --head ]; then _cwp_head="$2"; shift 2; fi
            # Assets a plan names by data.inputs.<name>.asset come from this
            # directory, never from the source checkout.
            if [ "$#" -eq 2 ] && [ "$1" = --assets-dir ]; then set -- --assets-dir "$2"
            elif [ "$#" -ne 0 ]; then cli_error 'workflow plan' invalid_arguments "$_cwp_usage" 'run hydra workflow plan --help'; exit 1; fi
            _cwp_root="$(get_repo_root 2>/dev/null)" || {
                cli_error 'workflow plan' invalid_source "source $(pwd) is not a Git repository" "run validation from the project's main checkout"
                exit 1
            }
            if [ -n "$_cwp_head" ]; then
                parallel_head_load "$_cwp_head" || exit 1
                if [ -f "$PARALLEL_HEAD_DIR/epic" ]; then
                    _load_lib epic
                    _cwp_root="$(epic_head_root "$PARALLEL_HEAD_DIR")" || { cli_error 'workflow plan' epic_unavailable "the worktree of the epic that $_cwp_head plans a part of is not available" 'see hydra epic status'; exit 1; }
                    cd "$_cwp_root" || exit 1
                fi
            fi
            if [ "$_cwp_action" = validate ]; then workflow_plan_tool validate "$_cwp_plan" "$_cwp_policy" "$_cwp_root" "$@"
            else workflow_plan_tool compile "$_cwp_plan" "$_cwp_policy" "$_cwp_root" "$_cwp_output" "$@"; fi
            ;;
        show)
            if [ "$#" -eq 2 ]; then workflow_plan_tool preview "$2"
            elif [ "$#" -eq 3 ] && [ "$3" = --json ]; then workflow_plan_tool show "$2"
            else exit 1; fi
            ;;
        schema|obligations|explain|compare|evaluate|tui-data|check-definition|check-recipe)
            workflow_plan_tool "$@"
            ;;
        observed)
            if [ "$#" -ne 2 ] || ! hydra_valid_id "$2"; then cli_error 'workflow plan' invalid_arguments 'observed takes one run ID' 'run hydra workflow plan --help'; exit 1; fi
            workflow_plan_tool observed "$(workflow_runs_dir)/$2"
            ;;
        decision)
            _load_lib workflow_plan_decision
            shift
            workflow_plan_decision "$@"
            ;;
        expand)
            _load_lib workflow_plan_expansion
            shift
            workflow_plan_expansion "$@"
            ;;
        result)
            [ "$#" -eq 2 ] && hydra_valid_id "$2" || exit 1
            workflow_plan_tool result "$(workflow_runs_dir)/$2"
            ;;
        run)
            # A launch owner names its record of the launch.
            shift
            if [ -n "${_workflow_plan_launch:-}" ]; then set -- "$@" --launch "$_workflow_plan_launch"; fi
            workflow_native_driver > /dev/null || exit 1
            cmd_fleet_dispatch workflow-run plan "$@"
            ;;
        ''|-h|--help)
            printf '%s\n' \
                'Usage: hydra workflow plan schema' \
                '       hydra workflow plan propose <draft.json> [--branch <head>] [--asset NAME=FILE]...' \
                '       hydra workflow plan proposal <head> [--local-policy | --return <feedback>]' \
                '       hydra workflow plan validate <plan.json> <policy.json> [--assets-dir <dir>]' \
                '       hydra workflow plan compile <plan.json> <policy.json> <new-output.json> [--head <head>] [--assets-dir <dir>]' \
                '       hydra workflow plan show <compiled.json> [--json]' \
                '       hydra workflow plan obligations <compiled.json> [--json]' \
                '       hydra workflow plan explain <compiled.json> [--estimates <estimates.json>]' \
                '       hydra workflow plan compare <left.json> <right.json> [--estimates <estimates.json>]' \
                '       hydra workflow plan evaluate <left.json> <right.json> [--estimates <estimates.json>]' \
                '       hydra workflow plan observed <run-id>' \
                '       hydra workflow plan decision record <head> --select <compiled.json> <reason> [--reject <compiled.json> <reason>]... [--estimates <estimates.json>] [--json]' \
                '       hydra workflow plan decision list <head> [--json]' \
                '       hydra workflow plan decision show <head> <decision-id> [--json]' \
                '       hydra workflow plan expand <head> --run <run-id> [--proposal <expansion.json>] [--json]' \
                '       hydra workflow plan run <compiled.json> --accept <sha256>' \
                '       hydra workflow plan result <run-id>' \
                '       hydra workflow plan check-definition <compiled.json> <check-id>' \
                '       hydra workflow plan check-recipe <compiled.json> <check-id>' \
                'propose exits 0 when the revision it published passes the project'"'"'s plan policy,' \
                '3 when the revision is published but fails it, and 4 when it is published but' \
                'could not be checked; any other failure (1, or 2 for usage) published nothing.' \
                'Compile from the source repository. Keep compiled output outside it.' \
                'Plans carry inline agent prompts and --asset files in the compiled artifact;' \
                'nothing needs to be committed to the source to plan.' \
                'Execution uses the existing workflow status, cancel and resume commands.' \
                'evaluate separates decomposition, fixed-graph scheduling and placement; observed turns' \
                'a run'"'"'s recorded step durations into an estimates file; decisions replay their comparison.' \
                'expand admits a bounded hydra-plan-expansion-1 proposal over a finished run as a new version;' \
                'each round runs through plan run with its own exact digest and never enlarges the policy.'
            ;;
        *) cli_error 'workflow plan' invalid_arguments 'unknown planning command' 'run hydra workflow plan --help'; exit 1 ;;
    esac
)

# Usage: workflow_plan_ignored_left <run-dir> <head> <worktree>
# Lists the ignored files the run's agent steps made on a head that are still
# in its worktree.
workflow_plan_ignored_left() (
    cmd_fleet_dispatch workflow-run ignored-left "$@"
)

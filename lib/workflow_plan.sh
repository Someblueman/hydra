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

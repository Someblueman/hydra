#!/bin/sh
# The questions of a run to its user are native (src/fleet/approval/approval.h).
# What is here asks for them from the commands that are still shell.

workflow_approval_dispatch() {
    HYDRA_STATE_V2_ROOT="${HYDRA_STATE_V2_ROOT:-$HYDRA_HOME/state/v2}"
    export HYDRA_HOME HYDRA_STATE_V2_ROOT
    cmd_fleet_dispatch "$@"
}

# hydra workflow <requests|decide>
workflow_answers_dispatch() {
    workflow_approval_dispatch workflow-answers "$@"
}

#!/bin/sh
# Optional planning projections feed the existing workflow runtime.

workflow_plan_tool() (
    cmd_fleet_dispatch workflow-plan "$@"
)

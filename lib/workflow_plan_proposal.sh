#!/bin/sh
# Drafts of planning heads and the policy they plan under (src/fleet/launch).
# Publishing a draft never approves it.

# Usage: workflow_plan_proposal propose <draft.json> [--branch <head>] [--asset NAME=FILE]...
#        workflow_plan_proposal proposal <head> [--local-policy | --return <feedback>]
workflow_plan_proposal() ( cmd_fleet_dispatch plan-proposal "$@" )

# Usage: workflow_plan_local_profile <head-dir>
# Prints the head's recorded agent profile when a plan can name it as a tool.
workflow_plan_local_profile() ( cmd_fleet_dispatch plan-proposal head-profile "$1" )

# Usage: workflow_plan_local_policy
# Prints the guided policy, which a project's plan policy begins as.
workflow_plan_local_policy() ( cmd_fleet_dispatch plan-proposal guided-policy )

# Usage: workflow_plan_project_policy
# Prints the path of the project's plan policy, writing the guided one there
# the first time.
workflow_plan_project_policy() ( cmd_fleet_dispatch plan-proposal project-policy )

# Usage: workflow_plan_head_policy <head-dir> <planning-dir>
# Writes <planning-dir>/policy.json: the project's plan policy, which also
# authorizes the head's own agent profile when it has one, and names the
# user's default agent for steps.
workflow_plan_head_policy() ( cmd_fleet_dispatch plan-proposal head-policy "$@" )

# Usage: workflow_plan_diagnostics < envelope.json
# Prints each diagnostic of a planning JSON envelope as "  <path>: <message>",
# with its recovery on the next line when it has one.
workflow_plan_diagnostics() ( cmd_fleet_dispatch plan-proposal diagnostics )

# Usage: workflow_plan_returned <planning-dir>
# Succeeds while the current draft is the exact revision the user sent back.
workflow_plan_returned() ( cmd_fleet_dispatch plan-proposal returned "$1" )

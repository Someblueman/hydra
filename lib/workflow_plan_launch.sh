#!/bin/sh
# Starting an approved plan (src/fleet/launch).

# Usage: workflow_plan_launch_owner <digest> [<head-id> <instance-id>]
# Owns the launch of the compiled plan on standard input and drives its run.
workflow_plan_launch_owner() ( cmd_fleet_dispatch plan-launch owner "$@" )

# Usage: workflow_plan_launch_status <digest>
workflow_plan_launch_status() ( cmd_fleet_dispatch plan-launch status "$@" )

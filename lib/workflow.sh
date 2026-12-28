#!/bin/sh
# Workflow files are found and read by hydra-fleet (src/fleet/definition). What
# is here asks for them from the parts of a run that are still shell.

# Usage: workflow_path <workflow-id-or-path>
# The whole path of the file, when this project trusts it.
workflow_path() (
    cmd_fleet_dispatch workflow-definition path "$1"
)

# Usage: workflow_parse <file> normalized|runtime|data|terminal|validate
workflow_parse() (
    cmd_fleet_dispatch workflow-definition parse "$1" "$2"
)

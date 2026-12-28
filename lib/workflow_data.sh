#!/bin/sh
# The shell owns workflow sequencing; the optional helper handles bounded data.

workflow_data_tool() (
    cmd_fleet_dispatch workflow-data "$@"
)

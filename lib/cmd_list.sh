#!/bin/sh
# hydra list and hydra status: src/fleet/list.
cmd_list() { fleet_native list "$@"; }
cmd_status() { fleet_native status "$@"; }

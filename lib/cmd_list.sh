#!/bin/sh
# hydra list, status, lifecycle and wait: src/fleet/list.
cmd_list() { fleet_native list "$@"; }
cmd_status() { fleet_native status "$@"; }
cmd_lifecycle() { fleet_native lifecycle "$@"; }
cmd_wait() { fleet_native wait "$@"; }

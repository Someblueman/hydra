#!/bin/sh
# hydra wake: agents that start on outside events. All of it is native
# (src/fleet/wake/); this only finds the helper.

cmd_wake() {
    cmd_fleet_dispatch wake "$@"
}

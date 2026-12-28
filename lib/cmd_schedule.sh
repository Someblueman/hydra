#!/bin/sh
# hydra schedule: host-timer schedules that submit work once per slot. All of
# it is native (src/fleet/schedule/); this only finds the helper.

cmd_schedule() {
    HYDRA_STATE_V2_ROOT="${HYDRA_STATE_V2_ROOT:-$HYDRA_HOME/state/v2}"
    export HYDRA_HOME HYDRA_STATE_V2_ROOT
    cmd_fleet_dispatch schedule "$@"
}

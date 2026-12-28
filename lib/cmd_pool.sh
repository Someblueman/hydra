#!/bin/sh
# hydra pool: file-backed task pools with sealed bounded expansions. All of it
# is native (src/fleet/pool/); this only finds the helper. It takes this
# process's place, so a signal reaches the worker loop of `hydra pool run`.

cmd_pool() {
    HYDRA_STATE_V2_ROOT="${HYDRA_STATE_V2_ROOT:-$HYDRA_HOME/state/v2}"
    export HYDRA_HOME HYDRA_STATE_V2_ROOT
    cmd_fleet_dispatch pool "$@"
}

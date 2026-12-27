#!/bin/sh
# hydra admission: who may run on this computer now. src/fleet/admission keeps
# the records and gives out the places.

cmd_admission() (
    command -v fleet_native >/dev/null 2>&1 || _load_lib cmd_fleet
    # An execution waits longer for the lock (see admission_binding).
    HYDRA_ADMISSION_LOCK_SECONDS="${_ad_lock_seconds:-}"
    export HYDRA_ADMISSION_LOCK_SECONDS
    fleet_native admission "$@"
)

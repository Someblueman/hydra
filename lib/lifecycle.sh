#!/bin/sh
# Finds the current instance of a branch's head.

lifecycle_load_head() {
    _llh_branch="$1"
    LIFECYCLE_PROJECT_ID=
    hydra_load_project_id 2>/dev/null || return 1
    LIFECYCLE_PROJECT_ID="$HYDRA_LOADED_PROJECT_ID"
    if ! state_v2_lookup_head "$LIFECYCLE_PROJECT_ID" "$_llh_branch"; then
        LIFECYCLE_HEAD_ID=
        echo "Error: no Hydra head for branch '$_llh_branch'" >&2
        return 1
    fi
    LIFECYCLE_HEAD_ID="$STATE_V2_HEAD_ID"
    LIFECYCLE_HEAD_DIR=
    hydra_valid_id "$LIFECYCLE_HEAD_ID" || return 1
    LIFECYCLE_HEAD_DIR="$STATE_V2_HEAD_DIR"
    state_v2_read_scalar "$LIFECYCLE_HEAD_DIR/current-instance"
    LIFECYCLE_INSTANCE_ID="$STATE_V2_SCALAR"
    hydra_valid_id "$LIFECYCLE_INSTANCE_ID" || {
        echo "Error: head '$_llh_branch' has no valid current instance" >&2
        return 1
    }
    LIFECYCLE_INSTANCE_DIR="$LIFECYCLE_HEAD_DIR/instances/$LIFECYCLE_INSTANCE_ID"
    [ -d "$LIFECYCLE_INSTANCE_DIR" ] || return 1
    LIFECYCLE_BRANCH="$_llh_branch"
    export LIFECYCLE_PROJECT_ID LIFECYCLE_HEAD_ID LIFECYCLE_HEAD_DIR
    export LIFECYCLE_INSTANCE_ID LIFECYCLE_INSTANCE_DIR LIFECYCLE_BRANCH
}

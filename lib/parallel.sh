#!/bin/sh
# Hydra 1.7 parallel-safety state and evidence helpers.

parallel_validate_path_pattern() {
    _pvp_pattern="${1:-}"
    case "$_pvp_pattern" in
        ''|/*|*'	'*|*'
'*|../*|*/../*|*/..) return 1 ;;
        *) return 0 ;;
    esac
}

parallel_project_load() {
    PARALLEL_PROJECT_ID=
    hydra_load_project_id || return 1
    PARALLEL_PROJECT_ID="$HYDRA_LOADED_PROJECT_ID"
    PARALLEL_PROJECT_DIR="$(state_v2_project_dir "$PARALLEL_PROJECT_ID")" || return 1
    [ -d "$PARALLEL_PROJECT_DIR" ] || return 1
    export PARALLEL_PROJECT_ID PARALLEL_PROJECT_DIR
}

parallel_head_load() {
    lifecycle_load_head "$1" || return 1
    PARALLEL_HEAD_ID="$LIFECYCLE_HEAD_ID"
    PARALLEL_HEAD_DIR="$LIFECYCLE_HEAD_DIR"
    PARALLEL_BRANCH="$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/branch")"
    PARALLEL_WORKTREE="$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/worktree")"
    PARALLEL_BASE_REF="$(sed -n '1p' "$LIFECYCLE_HEAD_DIR/base-ref")"
    export PARALLEL_HEAD_ID PARALLEL_HEAD_DIR PARALLEL_BRANCH PARALLEL_WORKTREE PARALLEL_BASE_REF
}

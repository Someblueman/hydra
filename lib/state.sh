#!/bin/sh
# Project-scoped head queries and mutations over authoritative state v2 records.

# Sets STATE_DURATION to a duration in seconds as short text ("5m", "2h 3m").
# shellcheck disable=SC2034 # read by hydra reply
state_load_duration() {
    _fd_seconds="$1"
    case "$_fd_seconds" in ''|-|*[!0-9]*) STATE_DURATION=-; return 0 ;; esac
    if [ "$_fd_seconds" -lt 60 ]; then
        STATE_DURATION="$((_fd_seconds))s"
    elif [ "$_fd_seconds" -lt 3600 ]; then
        STATE_DURATION="$((_fd_seconds / 60))m"
    elif [ "$_fd_seconds" -lt 86400 ]; then
        STATE_DURATION="$((_fd_seconds / 3600))h $((_fd_seconds % 3600 / 60))m"
    else
        STATE_DURATION="$((_fd_seconds / 86400))d $((_fd_seconds % 86400 / 3600))h"
    fi
}

# Sets STATE_PROJECT_ID and STATE_PROJECT_DIR for this repository's project.
# Prints nothing; returns 1 outside an initialised project.
_state_load_project() {
    STATE_PROJECT_ID=
    hydra_load_project_id 2>/dev/null || return 1
    STATE_PROJECT_ID="$HYDRA_LOADED_PROJECT_ID"
    hydra_valid_id "$STATE_PROJECT_ID" || return 1
    STATE_PROJECT_DIR="$HYDRA_STATE_V2_ROOT/projects/$STATE_PROJECT_ID"
}

# Sets STATE_HEAD_DIR to the record of a branch's head. Prints nothing;
# returns 1 (and leaves it empty) when the branch has no head.
_state_load_head_dir() {
    STATE_HEAD_DIR=
    _state_load_project || return 1
    state_v2_lookup_head "$STATE_PROJECT_ID" "$1" || return 1
    hydra_valid_id "$STATE_V2_HEAD_ID" || return 1
    STATE_HEAD_DIR="$STATE_V2_HEAD_DIR"
}

_state_read_field() {
    _state_load_head_dir "$1" || return 1
    if [ ! -f "$STATE_HEAD_DIR/$2" ] || [ ! -r "$STATE_HEAD_DIR/$2" ]; then return 1; fi
    state_v2_read_scalar "$STATE_HEAD_DIR/$2"
    _srf_value="$STATE_V2_SCALAR"
    printf '%s\n' "$_srf_value"
}

_state_head_is_active() {
    state_v2_read_scalar "$1/desired-state"
    _shia_state="$STATE_V2_SCALAR"
    [ "$_shia_state" = running ] || [ "$_shia_state" = headless ] || [ "$_shia_state" = stopping ]
}

# True for a record that state_list_heads prints: an active head with a
# branch and a session. Sets STATE_ROW_BRANCH and STATE_ROW_SESSION.
_state_head_listed() {
    [ -d "$1" ] || return 1
    _state_head_is_active "$1" || return 1
    state_v2_read_scalar "$1/branch"
    STATE_ROW_BRANCH="$STATE_V2_SCALAR"
    state_v2_read_scalar "$1/session"
    STATE_ROW_SESSION="$STATE_V2_SCALAR"
    [ -n "$STATE_ROW_BRANCH" ] && [ -n "$STATE_ROW_SESSION" ]
}

# Emits active heads as: branch session profile group created-at dependencies pr
state_list_heads() {
    _state_load_project 2>/dev/null || return 0
    [ -d "$STATE_PROJECT_DIR/heads" ] || return 0
    for _slh_dir in "$STATE_PROJECT_DIR"/heads/head_*; do
        _state_head_listed "$_slh_dir" || continue
        state_v2_read_scalar "$_slh_dir/profile"
        _slh_profile="$STATE_V2_SCALAR"
        state_v2_read_scalar "$_slh_dir/group"
        _slh_group="$STATE_V2_SCALAR"
        state_v2_read_scalar "$_slh_dir/created-at"
        _slh_created="$STATE_V2_SCALAR"
        state_v2_read_scalar "$_slh_dir/dependencies"
        _slh_deps="$STATE_V2_SCALAR"
        state_v2_read_scalar "$_slh_dir/pr"
        _slh_pr="$STATE_V2_SCALAR"
        printf '%s %s %s %s %s %s %s\n' \
            "$STATE_ROW_BRANCH" "$STATE_ROW_SESSION" \
            "${_slh_profile:--}" "${_slh_group:--}" "${_slh_created:--}" \
            "${_slh_deps:--}" "${_slh_pr:--}"
    done
}

get_session_for_branch() { [ -n "${1:-}" ] && _state_read_field "$1" session; }
get_pr_for_branch() { [ -n "${1:-}" ] && _state_read_field "$1" pr; }

get_branch_for_session() {
    _gbfs_session="${1:-}"
    [ -n "$_gbfs_session" ] || return 1
    while IFS=' ' read -r _gbfs_branch _gbfs_seen _gbfs_rest; do
        [ "$_gbfs_seen" = "$_gbfs_session" ] || continue
        printf '%s\n' "$_gbfs_branch"
        return 0
    done <<EOF
$(state_list_heads)
EOF
    return 1
}

_lock_head_state() {
    _lhs_project="$(hydra_get_project_id 2>/dev/null)" || {
        echo "Error: Project identity is unavailable" >&2
        return 1
    }
    acquire_lock "state_${_lhs_project}" "head state mutation" || {
        echo "Error: Failed to acquire head state lock" >&2
        return 1
    }
    HYDRA_HELD_STATE_LOCK="state_${_lhs_project}"
}

_unlock_head_state() {
    [ -z "${HYDRA_HELD_STATE_LOCK:-}" ] || release_lock "$HYDRA_HELD_STATE_LOCK"
    HYDRA_HELD_STATE_LOCK=""
}

_state_update_field_locked() {
    _sufl_branch="$1"
    _sufl_field="$2"
    _sufl_value="$3"
    case "$_sufl_field" in session|profile|group|created-at|dependencies|pr|desired-state) ;;
        *) return 1 ;;
    esac
    _state_load_head_dir "$_sufl_branch" || {
        echo "Error: Head '$_sufl_branch' is unavailable" >&2
        return 1
    }
    state_v2_write_scalar "$STATE_HEAD_DIR/$_sufl_field" "$_sufl_value"
}

state_update_field() {
    [ -n "${1:-}" ] || { echo "Error: Branch is required" >&2; return 1; }
    _lock_head_state || return 1
    if ! _state_update_field_locked "$1" "$2" "$3"; then
        _unlock_head_state
        return 1
    fi
    _unlock_head_state
}

set_pr_for_branch() { state_update_field "$1" pr "${2:--}"; }

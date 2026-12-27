#!/bin/sh
# Commands and records that hydra-fleet, the C part of Hydra, handles.
fleet_binary() {
    _fd_binary="${HYDRA_FLEET_BIN:-}"
    if [ -z "$_fd_binary" ]; then
        for _fd_candidate in "$HYDRA_BIN_DIR/../build/hydra-fleet" "$HYDRA_BIN_DIR/../libexec/hydra/hydra-fleet"; do
            if [ -x "$_fd_candidate" ]; then _fd_binary="$_fd_candidate"; break; fi
        done
    fi
    if [ -z "$_fd_binary" ] || [ ! -x "$_fd_binary" ]; then
        cli_error fleet missing_dependency 'the hydra-fleet executable is unavailable' 'run make build-fleet with a C compiler and JSON-C development files'
        return 1
    fi
    printf '%s\n' "$_fd_binary"
}
# For a command that needs hydra-fleet halfway: refuses before anything changed.
fleet_required() {
    _fr_answer="$(fleet_binary)" && return 0
    [ -z "$_fr_answer" ] || printf '%s\n' "$_fr_answer"
    return 1
}
# Runs a hydra-fleet command on this process's state.
fleet_native() {
    _fn_binary="$(fleet_binary)" || return 1
    HYDRA_STATE_V2_ROOT="${HYDRA_STATE_V2_ROOT:-$HYDRA_HOME/state/v2}"
    export HYDRA_HOME HYDRA_STATE_V2_ROOT
    "$_fn_binary" "$@"
}
cmd_fleet_dispatch() {
    _fd_binary="$(fleet_binary)" || return 1
    exec "$_fd_binary" "$@"
}

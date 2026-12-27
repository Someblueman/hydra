#!/bin/sh
# Messages between heads. The queue, its locks and its records are
# src/fleet/messages; these are the calls other shell code makes.

# Runs hydra-fleet's message commands on this process's state.
_messages_native() {
    command -v fleet_binary >/dev/null 2>&1 || _load_lib cmd_fleet
    _mn_binary="$(fleet_binary)" || return 1
    HYDRA_HOME="$HYDRA_HOME" HYDRA_STATE_V2_ROOT="$HYDRA_STATE_V2_ROOT" "$_mn_binary" messages "$@"
}

# Queue a message for a branch's head and print the message's ID.
# Usage: send_message <target_branch> <message> <sender> [type] [delivery]
send_message() {
    _messages_native queue "$1" "$2" "$3" "${4:-note}" "${5:-inbox}"
}

# Print and take the safe-point messages addressed to this exact instance.
# Usage: messages_safe_point <branch> <instance> <bytes>
messages_safe_point() {
    _messages_native safe-point "$1" "$2" "$3"
}

# Archive what is still queued for a head that ends. Without the native
# helper there is nothing to do: no message was queued without it.
# Usage: cleanup_messages_for_branch <branch>
cleanup_messages_for_branch() {
    [ -n "$1" ] || return 0
    command -v fleet_binary >/dev/null 2>&1 || _load_lib cmd_fleet
    fleet_binary >/dev/null 2>&1 || return 0
    _messages_native archive "$1"
}

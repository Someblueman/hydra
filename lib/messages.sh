#!/bin/sh
# Messages between heads. The queue, its locks and its records are
# src/fleet/messages; these are the calls other shell code makes.

# Runs hydra-fleet's message commands on this process's state.
_messages_native() {
    command -v fleet_native >/dev/null 2>&1 || _load_lib cmd_fleet
    fleet_native messages "$@"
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

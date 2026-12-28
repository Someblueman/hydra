#!/bin/sh
# Events of heads. The logs are read and written by hydra-fleet
# (src/fleet/events); this is how the shell asks it to.

_event_native() {
    command -v fleet_native >/dev/null 2>&1 || _load_lib cmd_fleet
    fleet_native "$@"
}

event_file_for_head() {
    _effh_dir="$(state_v2_head_dir "$1" "$2")" || return 1
    printf '%s/events/events.jsonl\n' "$_effh_dir"
}

# An instance's activity log holds its activity.changed events apart from the
# head's event log: they can be removed once a session checkpoint or summary
# represents them, while lifecycle events keep the head log's retention.
event_activity_file() {
    _eaf_dir="$(state_v2_head_dir "$1" "$2")" || return 1
    hydra_valid_id "$3" || return 1
    printf '%s/instances/%s/activity.jsonl\n' "$_eaf_dir" "$3"
}

# Whether every line of a log is an event and they are numbered one after the
# other; says on stderr what is wrong.
event_verify_file() {
    _event_native event verify "$1"
}

# Records an event of a head, notifies the user when they asked for that, and
# prints the event's ID.
# Usage: event_emit <project> <head> <instance> <type> [actor-kind] [actor] [payload]
event_emit() {
    _ee_payload="${7:-}"
    [ -n "$_ee_payload" ] || _ee_payload='{}'
    _event_native event emit "$1" "$2" "$3" "$4" "${5:-hydra}" "${6:-local}" "$_ee_payload"
}

#!/bin/sh
# Quiesce this fixture's accepted receiver tasks before removing their files.
: "${root:?}"
# shellcheck source=/dev/null
. "$root/tests/tmux_fixture_cleanup.sh"

workflow_task_fixture_quiesce() {
    : "${root:?}" "${fixture:?}"
    _wtfq_home="${1:-$HYDRA_HOME}"
    for task_record in "$_wtfq_home"/fleet/tasks/task_*/acceptance.json; do
        [ -f "$task_record" ] || continue
        task_id="$(basename "$(dirname "$task_record")")"
        printf '{"protocol":1,"action":"task","operation":"cancel","task_id":"%s"}\n' "$task_id" |
            HYDRA_HOME="$_wtfq_home" "$root/bin/hydra" fleet serve >/dev/null 2>&1 || :
    done
    # The native receiver owns this flock for its full lifetime. A recorded PID
    # can be reused by an unrelated process before a long test reaches teardown.
    # shellcheck source=/dev/null
    . "$root/tests/fixture-tools.sh"
    fixture_lock wait "$_wtfq_home" && return 0
    printf 'Receiver tasks are still active; preserving fixture %s\n' "$fixture" >&2
    return 1
}

# workflow_task_fixture_kill [HOME] [PATH]: end every head the fixture's tasks started.
workflow_task_fixture_kill() {
    : "${root:?}"
    _wtfk_home="${1:-$HYDRA_HOME}" _wtfk_path="${2:-$PATH}"
    for workspace in "$_wtfk_home"/fleet/tasks/task_*/workspace; do
        [ -f "$workspace/.git/hydra/project-id" ] || continue
        (cd "$workspace" && env PATH="$_wtfk_path" HYDRA_HOME="$_wtfk_home" "$root/bin/hydra" kill --all --force) >/dev/null 2>&1 || :
    done
}

# A step that fails under set -e prints nothing itself: its JSON went to a
# file. Show the newest fixture outputs so the case log names the failure.
report_failure() {
    printf 'FAIL %s (exit %s); newest fixture outputs:\n' "$1" "$2" >&2
    # shellcheck disable=SC2012 # the test's own plain names; find cannot sort by time portably
    ls -t "$fixture" 2>/dev/null | head -n 4 | while IFS= read -r report_file; do
        [ -f "$fixture/$report_file" ] || continue
        printf -- '--- %s\n' "$report_file" >&2
        cut -c 1-600 "$fixture/$report_file" | head -n 20 >&2
    done
}

# await HOST TASK_ID PATTERN FILE: poll the task's status into FILE until it
# matches PATTERN, for about a minute. It keeps polling whatever else the
# status says: a finishing task can briefly read as outcome_unknown.
await() {
    _aw_polls=0
    while [ "$_aw_polls" -lt 300 ]; do
        task status "$1" --id "$2" > "$4"
        if grep -q "$3" "$4"; then return 0; fi
        sleep 0.2
        _aw_polls=$((_aw_polls + 1))
    done
    printf 'Task %s on %s never reported %s\n' "$2" "$1" "$3" >&2
    cat "$4" >&2
    [ ! -f "$fixture/host/fleet/tasks/$2/stderr" ] || cat "$fixture/host/fleet/tasks/$2/stderr" >&2
    return 1
}

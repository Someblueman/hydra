#!/bin/sh
# Plans on another computer when the connection drops, the run here is
# cancelled, or no computer is free.
# root, store and far come from the fixture.
# shellcheck disable=SC2154
set -u
# Every step that sets a scene must have worked: a signal that reached no
# process, or a wait that ran out, would leave the checks looking at a run in
# which nothing went wrong. must <what> <command>...
must() {
    _must_what="$1"
    shift
    "$@" && return 0
    cat "$root/log"
    assert_success 1 "$_must_what"
    test_summary
    exit 1
}
# await <what> <command>...: wait_for, and the case ends when the time is up.
await() { must "$1 within ${WAIT_FOR_TIMEOUT:-30} s" wait_for "$@"; }
REPO="$(CDPATH='' cd "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/away_fixture.sh"

# The connection drops while the agent works, and the follower dies.
must 'the held plan starts' hold_plan far e release-e
await 'the agent there' agent_there e
: > "$root/unplugged"
await 'the lost connection to show' grep -q 'No connection to far' "$(run_dir)/steps/elsewhere/attempt-1/stdout"
# The process that runs the step here dies, but not its child, the follower. The
# follower that starts after it stands still until the first has the result.
steps="$(run_dir)/steps/elsewhere"
first="$(cat "$steps/command-pid")"
must 'the process around the follower is stopped' kill -9 "$(cat "$steps/worker-pid")"
second() { [ -s "$steps/attempt-2/stdout" ] && [ "$(cat "$steps/command-pid")" != "$first" ]; }
await 'the follower to start again' second
next="$(cat "$steps/command-pid")"
must 'the first follower goes on' kill -0 "$first"
must 'the second follower is held' kill -STOP "$next"
rm "$root/unplugged"
: > "$root/release-e"
await 'the first follower to bring the result' grep -q 'Its commit' "$steps/attempt-1/stdout"
must 'the second follower goes on' kill -CONT "$next"
await 'the plan to end' run_ended
review_has 'verdict PASS (verified)' && [ "$(find "$far/home" -name run-id -path '*runs*' | wc -l)" -eq 1 ]
is 'a lost connection and a dead follower change nothing'

# The plan starts there, with a commit that had to be sent, but the answer is
# lost, so it is started twice.
echo later > later.txt && git add later.txt && git commit -qm later
: > "$root/drop-start"
must 'the plan whose start loses its answer is approved' started far 'write s.txt text' s
await 'the plan to end' run_ended
[ -f "$root/dropped" ] && review_has 'verdict PASS (verified)' && [ "$(find "$far/home" -name run-id -path '*runs*' | wc -l)" -eq 2 ]
is 'a lost answer to the start changes nothing'

# Cancelled here is cancelled there.
cancel_here() { hydra workflow cancel "$(basename "$(run_dir)")" > "$root/log" 2>&1 || { cat "$root/log"; return 1; }; }
must 'the plan to cancel starts' hold_plan far f never
await 'the agent there' agent_there f
must 'the run here takes the cancellation' cancel_here
far_states() { cat "$far"/home/state/v2/projects/*/workflows/runs/*/state; }
cancelled_there() { far_states | grep -q cancelled; }
await 'the plan there to be cancelled' cancelled_there
is 'a run cancelled here ends there'

# Nothing free, and nothing reachable.
must 'the plan that keeps far busy starts' hold_plan far g release-g
await 'the agent there' agent_there g
busy="$(run_dir)"
must 'the plan for any computer is approved' started any 'write h.txt here' h
await 'the plan here to end' run_ended
status_has 'runs on this computer: far is busy' && review_has 'verdict PASS'
is 'a plan for any computer stays here when none is free'
: > "$root/release-g"
busy_ended() { [ "$(cat "$busy/state")" = succeeded ]; }
await 'the other plan to end' busy_ended
: > "$root/unplugged"
! started far 'write i.txt x' i && grep -q 'far cannot be reached' "$root/log"
is 'a plan for a computer that is off does not start'
rm "$root/unplugged"

test_summary

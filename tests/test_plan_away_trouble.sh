#!/bin/sh
# Plans on another computer when the connection drops, the run here is
# cancelled, or no computer is free.
# root, store and far come from the fixture.
# shellcheck disable=SC2154
set -u
REPO="$(CDPATH='' cd "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/away_fixture.sh"

# The connection drops while the agent works, and the follower dies.
hold_plan far e release-e
wait_for 'the agent there' agent_there e
: > "$root/unplugged"
wait_for 'the lost connection to show' grep -q 'No connection to far' "$(run_dir)/steps/elsewhere/attempt-1/stdout"
follower="$(cat "$(run_dir)/steps/elsewhere/command-pid")"
kill -9 "$follower"
second() { [ -d "$(run_dir)/steps/elsewhere/attempt-2" ]; }
wait_for 'the follower to start again' second
rm "$root/unplugged"
: > "$root/release-e"
wait_for 'the plan to end' run_ended
review_has 'verdict PASS (verified)' && [ "$(find "$far/home" -name run-id -path '*runs*' | wc -l)" -eq 1 ]
is 'a lost connection and a dead follower change nothing'

# Cancelled here is cancelled there.
hold_plan far f never
wait_for 'the agent there' agent_there f
hydra workflow cancel "$(basename "$(run_dir)")" > "$root/log" 2>&1
far_states() { cat "$far"/home/state/v2/projects/*/workflows/runs/*/state; }
cancelled_there() { far_states | grep -q cancelled; }
wait_for 'the plan there to be cancelled' cancelled_there
is 'a run cancelled here ends there'

# Nothing free, and nothing reachable.
hold_plan far g release-g
wait_for 'the agent there' agent_there g
busy="$(run_dir)"
started any 'write h.txt here' h
wait_for 'the plan here to end' run_ended
status_has 'runs on this computer: far is busy' && review_has 'verdict PASS'
is 'a plan for any computer stays here when none is free'
: > "$root/release-g"
busy_ended() { [ "$(cat "$busy/state")" = succeeded ]; }
wait_for 'the other plan to end' busy_ended
: > "$root/unplugged"
! started far 'write i.txt x' i && grep -q 'far cannot be reached' "$root/log"
is 'a plan for a computer that is off does not start'
rm "$root/unplugged"

test_summary

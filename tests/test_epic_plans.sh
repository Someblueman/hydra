#!/bin/sh
# With hydra epic approve --plans <n>, the plan an agent writes for a part
# that had none starts without the user, when it passes the plan policy and
# pushes nothing, until n plans started so. Any other plan waits for the user.
# root, store and worktree come from the fixture.
# shellcheck disable=SC2154
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/epic_fixture.sh"

# publish <epic> <part> <plan>: what the part's planning agent does.
publish() {
    printf '%s' "$3" > "$(hydra path "$1-$2-plan")/plan.json"
    (cd "$(hydra path "$1-$2-plan")" && hydra plan propose plan.json)
}
hint() { hydra epic status "$1" | grep "^  $2 "; }

hydra epic approve x --plans 33 > "$root/out" 2>&1
assert_failure $? 'more than 32 plans are refused'
cat <<JSON | propose > "$root/out" 2>&1
{"epic":"epic-1","id":"app","goal":"An app","parts":[
{"id":"base","plan":$(plan 'hold go\nwrite base.txt base' base)},
{"id":"late","needs":["base"],"objective":"Write late.txt"},
{"id":"first","objective":"Write first.txt"},
{"id":"sends","objective":"Write sends.txt"}]}
JSON
assert_success $? 'an epic with three parts to plan later is published' || cat "$root/out"
# The approval binds how many parts run at a time as show printed it.
printf '1\n' > "$store/epics/app/parallel"
test_with EPIC_PLANS=2 accept app > "$root/out" 2>&1
assert_success $? 'and approved with two plans that may start alone, one part at a time' || cat "$root/out"
wait_part app first planning
wait_part app sends planning
hint app first | grep -q 'its agent plans it, and its plan can start without you'
assert_success $? 'status says that the plan needs no approval' || hydra epic status app
hint app late | grep -q 'then an agent plans it, and its plan can start without you'
assert_success $? 'also for a part whose turn has not come'
test_with HYDRA_TEST_ROOT="$REPO" fixture_epic plan "$store" app "$(hydra path app-epic)" first app-first-plan codex > "$root/prompt"
grep -q 'allowed this plan to start without them: ask nothing and do not wait' "$root/prompt"
assert_success $? 'the planning agent is told not to wait for the user'

publish app sends '{"plan":"simple-1","objective":"Send it","steps":[{"id":"write","agent":"write sends.txt sent"},{"id":"check","run":["make","check-sends"]},{"id":"send","push":"claude/sends"}],"done_when":[{"criterion":"sends is there","check":"check"}]}' > "$root/out" 2>&1
wait_for 'the plan that pushes to be held back' grep -q 'waits for you, because' "$store/epics/app/advance.log"
hint app sends > "$root/out"
grep -q 'proposed  its plan waits for you, because it \(would push to origin\|does not pass the plan policy the epic was approved under\): hydra plan show app-sends-plan' "$root/out"
assert_success $? 'a plan that would push waits for the user, and status says why' || cat "$root/out"
find "$store/epics/app" -name alone | grep -q .
assert_failure $? 'and it does not count as started'

# The policy the user approved counts, whatever the project's is by now.
cp "$store/epics/app/policy.json" "$root/policy.json"
sed 's/"make"/"nomake"/' "$root/policy.json" > "$store/epics/app/policy.json"
publish app first "$(plan 'write first.txt one' first)" > "$root/out" 2>&1
assert_success $? 'a planning agent publishes a plan the project allows' || cat "$root/out"
wait_for 'the plan outside the approved policy to be held back' grep -q 'for first waits for you, because it does not pass the plan policy the epic was approved under' "$store/epics/app/advance.log"
cp "$root/policy.json" "$store/epics/app/policy.json"
publish app first "$(plan 'write first.txt one' first)" > "$root/out" 2>&1
wait_for 'the plan to wait for a free slot' sh -c "'$HYDRA_BIN' epic status app | grep -q '^  first .*its plan starts without you when a part that runs ends'"
assert_equal proposed "$(state app first)" 'a plan inside the limits does not start beside more parts than the user allows' || hydra epic status app
: > "$root/go"
wait_part app first 'done'
assert_equal one "$(cat "$(hydra path app-epic)/first.txt")" 'it starts without the user, and its result is merged'
grep -q 'Started the plan app-first-plan wrote for first, as you allowed' "$store/epics/app/advance.log"
assert_success $? 'what Hydra did is written down' || cat "$store/epics/app/advance.log"

publish app sends "$(plan 'write sends.txt kept' sends)" > "$root/out" 2>&1
wait_part app sends 'done'
assert_equal 2 "$(cat "$store/epics/app/alone")" 'a new revision inside the limits starts too, and both are counted'

wait_part app late planning
hint app late | grep -q 'plan it with its agent'
assert_success $? 'with the allowed plans used up, the next part is planned with the user' || hydra epic status app
publish app late "$(plan 'write late.txt last' late)" > "$root/out" 2>&1
wait_for 'the third plan to be held back' grep -q 'for late waits for you, because the plans you let start without you are used up' "$store/epics/app/advance.log"
assert_equal proposed "$(state app late)" 'a plan beyond the number allowed waits for the user'
hydra plan approve app-late-plan --accept "$(hydra plan show app-late-plan --json | sed -n 's/.*"sha256": *"\([a-f0-9]*\)".*/\1/p' | head -n 1)" > "$root/out" 2>&1
assert_success $? 'who approves it like any other' || cat "$root/out"
wait_part app late 'done'

test_summary

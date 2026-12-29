#!/bin/sh
# The goal of an epic is measured: its criteria carry commands, which Hydra
# runs on the epic's branch after every merge, and status and landing say
# which pass. root, store and worktree come from the fixture.
# shellcheck disable=SC2154
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/epic_fixture.sh"

# write_epic <done_when>
write_epic() {
    cat <<JSON
{"epic":"epic-1","id":"notes","goal":"A notes app","parts":[
{"id":"store","plan":$(plan 'write store.txt notes' store)},
{"id":"ui","plan":$(plan 'write ui.txt list' ui)},
{"id":"wipe","needs":["store","ui"],"plan":$(plan 'hold release\nwrite store.txt gone' ui)}],
"done_when":$1}
JSON
}
criteria='[{"id":"keeps","criterion":"The store holds notes","run":["sh","-c","grep -q notes store.txt"]},
{"id":"lists","criterion":"The list is there","run":["make","check-ui"],"timeout":60},
{"id":"never","criterion":"Something nobody builds","run":["sh","-c","echo not yet; exit 3"]}]'

write_epic '[{"id":"a","criterion":"x","run":["true"]},{"id":"a","criterion":"y","run":["true"]}]' | propose > "$root/out" 2>&1
assert_failure $? 'two criteria with one name are refused'
write_epic '[{"id":"a","criterion":"x","run":"make check"}]' | propose > "$root/out" 2>&1
assert_failure $? 'a command that is not a list is refused'
grep -q 'done_when\[0\]' "$root/out"
assert_success $? 'and the refusal names the criterion'
write_epic '[{"id":"a","criterion":"x","run":["python3","check.py"]}]' | propose > "$root/out" 2>&1
assert_equal 3 $? 'a command the plan policy does not allow is published, and cannot be approved'
grep -q 'hydra plan policy --allow-tool python3' "$root/out"
assert_success $? 'and the agent reads how the user allows it'
hydra epic show notes > "$root/out" 2>&1
assert_failure $? 'such an epic is not shown for approval'

write_epic "$criteria" | propose > "$root/out" 2>&1
assert_success $? 'an epic with criteria for its goal is published'
hydra epic show notes > "$root/show"
grep -q 'keeps: The store holds notes' "$root/show" && grep -q 'runs: make check-ui (at most 60 seconds)' "$root/show"
assert_success $? 'show says what measures the goal, command by command'
hydra epic status notes | grep -q 'Goal: 3 criteria, not measured yet'
assert_success $? 'before anything ran, nothing is measured'
hydra epic measure notes > "$root/out" 2>&1
assert_failure $? 'and an epic that is not approved cannot be measured'
accept notes > "$root/out" 2>&1
assert_success $? 'the epic is approved with its criteria'
wait_part notes store 'done'
wait_part notes ui 'done'

branch_measured() { [ "$(cat "$store/epics/notes/goal/latest" 2>/dev/null)" = "$(git rev-parse notes-epic)" ]; }
test_with WAIT_FOR_TIMEOUT=60 wait_for 'the goal to be measured where the branch is' branch_measured
assert_success $? 'after the merges Hydra measures the goal by itself'
hydra epic status notes > "$root/status"
grep -q 'Goal: 2 of 3 criteria pass on commit .*, where the epic.s branch is now' "$root/status" &&
    grep -q 'keeps  pass  The store holds notes' "$root/status" && grep -q 'never  FAIL  Something nobody builds (exit 3; ' "$root/status"
assert_success $? 'status counts what passes and says why the rest fails' || cat "$root/status"
log="$(sed -n 's/.*never  FAIL.*; \(.*never\.log\)).*/\1/p' "$root/status")"
grep -q 'not yet' "$log"
assert_success $? 'what a failing command printed is kept'
hydra epic status notes --json | python3 -c '
import json, sys
goal = json.load(sys.stdin)["data"]["done_when"]
states = {c["id"]: c["state"] for c in goal["criteria"]}
sys.exit(not (goal["passing"] == 2 and goal["total"] == 3 and goal["current"] and states == {"keeps": "pass", "lists": "pass", "never": "fail"}))'
assert_success $? 'scripts read the same'
hydra epic --tui-data | grep -q "^G	2	3	$(git rev-parse notes-epic)	current"
assert_success $? 'and so does the control centre'
git -C "$(hydra path notes-epic)" status --porcelain | grep -q .
assert_failure $? 'measuring leaves the worktree of the epic alone'

: > "$root/release"
wait_part notes wipe 'done'
test_with WAIT_FOR_TIMEOUT=60 wait_for 'the goal to be measured again' branch_measured
hydra epic status notes > "$root/status"
grep -q 'Goal: 1 of 3' "$root/status" && grep -q 'keeps  FAIL  .*and it passed before' "$root/status"
assert_success $? 'a criterion that a later part broke is named as one that passed before' || cat "$root/status"
find "$store/epics/notes/goal" -name keeps | sed -n '2p' | grep -q .
assert_success $? 'the results of earlier measurements are kept'
assert_equal 3 "$(find "$store/epics/notes/goal" -name '*.log' ! -name '.*' | wc -l | tr -d ' ')" 'and only the output of the latest'

# The same criterion with another command, approved while the branch stays.
write_epic "$(printf '%s' "$criteria" | sed 's/echo not yet; exit 3/true/')" | propose > "$root/out" 2>&1
accept notes > "$root/out" 2>&1
assert_success $? 'a changed criterion is approved as a new version'
never_passes() { hydra epic status notes | grep -q 'never  pass'; }
test_with WAIT_FOR_TIMEOUT=60 wait_for 'the new command to be measured' never_passes
assert_success $? 'and measured, although the branch did not move'
hydra epic status notes | grep -q 'Goal: 2 of 3'
assert_success $? 'so the count is that of the commands approved now'
git -C "$(hydra path notes-epic)" commit -q --allow-empty -m 'by hand'
hydra epic measure notes > "$root/out" 2>&1
assert_success $? 'the user can measure at any time'
grep -q "Goal: 2 of 3 criteria pass on commit $(git rev-parse notes-epic | cut -c1-12), where" "$root/out"
assert_success $? 'and reads the result for where the branch is now'
test_with HYDRA_NONINTERACTIVE=1 hydra epic land notes > "$root/land" 2>&1
assert_success $? 'an epic whose goal is not reached still lands when the user says so'
grep -q 'Note: 2 of 3 criteria of the goal pass on this commit. These do not: keeps$' "$root/land"
assert_success $? 'and landing names the criteria that do not pass'
test_summary

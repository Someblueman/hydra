#!/bin/sh
# What an epic does when a part conflicts, fails, or should be planned again,
# and what the user can do about it.
# root and worktree come from the fixture.
# shellcheck disable=SC2154
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/epic_fixture.sh"

propose > "$root/out" <<EOF
{"epic":"epic-1","id":"app","goal":"An app","parts":[
{"id":"one","plan":$(plan 'write same.txt one' same)},
{"id":"two","plan":$(plan 'hold go\nwrite same.txt two' same)},
{"id":"bad","needs":["one"],"plan":$(plan 'write other.txt x' bad)},
{"id":"later","needs":["one"],"plan":$(plan 'write later.txt x' later)},
{"id":"last","needs":["two","bad"],"plan":$(plan 'write last.txt x' last)}]}
EOF
accept app > "$root/out"
assert_success $? 'the epic starts'
hydra epic replan later > "$root/out" 2>&1
assert_success $? 'a part that has not started can be planned with the user instead'
wait_part app one 'done'
hydra land app-two > "$root/out" 2>&1
grep -q 'hydra epic land app' "$root/out"
assert_success $? 'the result of a part does not land in the checkout on its own'
wait_part app bad failed
assert_equal waiting "$(state app last)" 'what needs a failed part waits'
wait_part app later planning
assert_success $? 'the part to plan again gets an agent when its turn comes'
(cd "$worktree" && test_with HYDRA_HEAD_ID=head_x hydra epic pause app) > "$root/out" 2>&1
assert_failure $? 'an agent cannot pause an epic'
hydra epic pause > "$root/out"
assert_success $? 'the only open epic needs no name'

: > "$root/go"
wait_part app two conflict
hydra epic status app > "$root/status"
grep -q 'git merge' "$root/status"
assert_success $? 'a conflict is reported with what to do'
tree="$(hydra path app-epic)"
assert_equal "" "$(git -C "$tree" status --porcelain)" 'the epic worktree is left clean'
commit="$(sed -n 's/.*git merge \([0-9a-f]*\).*/\1/p' "$root/status" | head -n 1)"
(cd "$tree" && git merge -q "$commit" > /dev/null 2>&1; echo both > same.txt; git add same.txt && git commit -qm 'Merge two')
hydra epic retry bad > "$root/out" 2>&1
assert_success $? 'a failed part can be run again'
assert_equal ready "$(state app bad)" 'a paused epic starts nothing'
hydra epic continue > "$root/out"
assert_success $? 'a paused epic goes on'
assert_equal "done" "$(state app two)" 'a conflict the user merged counts as done'
wait_part app bad failed
hydra epic 'done' bad > "$root/out" 2>&1
assert_success $? 'the user can take a part as done'
wait_part app last 'done'
assert_success $? 'and what needed it starts'
hydra epic remove app > "$root/out" 2>&1
hydra epic list | grep -q app
assert_failure $? 'a removed epic is not listed'
test_summary

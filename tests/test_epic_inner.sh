#!/bin/sh
# An epic inside an epic: the agent that plans a part publishes an epic in the
# part's place. The user approves it, its parts start from the outer epic's
# branch, and its result goes there as the result of the part.
# root, store and worktree come from the fixture.
# shellcheck disable=SC2154
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/epic_fixture.sh"

# inner <head> <epic json on stdin>: what the agent in that head does.
inner() { cat > "$(hydra path "$1")/epic.json"; (cd "$(hydra path "$1")" && hydra epic propose epic.json); }
hint() { hydra epic status "$1" | grep "^  $2 "; }

cat <<JSON | propose > "$root/out" 2>&1
{"epic":"epic-1","id":"app","goal":"An app","parts":[
{"id":"base","plan":$(plan 'write base.txt base' base)},
{"id":"screens","needs":["base"],"objective":"Write every screen"},
{"id":"side","plan":$(plan 'hold side\nwrite list.txt aside' list)},
{"id":"last","needs":["screens"],"plan":$(plan 'write last.txt last' last)}]}
JSON
assert_success $? 'an epic with a part to plan later is published' || cat "$root/out"
accept app > "$root/out" 2>&1
assert_success $? 'and approved' || cat "$root/out"
wait_part app screens planning
test_with HYDRA_TEST_ROOT="$REPO" fixture_epic plan "$store" app "$(hydra path app-epic)" screens app-screens-plan codex > "$root/prompt"
grep -q 'When the part is too big for one plan, publish an epic for it in its place' "$root/prompt"
assert_success $? 'the agent that plans the part hears that it can make it an epic' || cat "$root/prompt"

cat <<JSON | inner app-screens-plan > "$root/out" 2>&1
{"epic":"epic-1","id":"app","goal":"Every screen","parts":[{"id":"list","plan":$(plan 'write list.txt list' list)}]}
JSON
assert_failure $? 'the epic for a part does not take the id of the epic the part is in'
grep -q '"parts"' "$store/epics/app/draft.json" && grep -q last "$store/epics/app/draft.json"
assert_success $? 'which is left as it was'
cat <<JSON | inner app-screens-plan > "$root/out" 2>&1
{"epic":"epic-1","id":"first","goal":"Every screen","parts":[{"id":"list","plan":$(plan 'write list.txt list' list)}]}
JSON
assert_success $? 'the agent that plans the part publishes an epic in its place' || cat "$root/out"
assert_equal proposed "$(state app screens)" 'and the part waits for the user'
hydra epic remove first > "$root/out" 2>&1
assert_success $? 'the user removes that epic' || cat "$root/out"
assert_equal planning "$(state app screens)" 'so the part is planned again'
cat <<JSON | inner app-screens-plan > "$root/out" 2>&1
{"epic":"epic-1","id":"views","goal":"Every screen","parts":[
{"id":"list","plan":$(plan 'write list.txt list' list)},
{"id":"detail","plan":$(plan 'write detail.txt detail' detail)},
{"id":"more","needs":["list"],"objective":"Write what is still missing"}],
"done_when":[{"id":"lists","criterion":"The list is there","run":["make","check-list"]}]}
JSON
assert_success $? 'and its agent publishes another' || cat "$root/out"
grep -q 'It stands for the part screens of the epic app' "$root/out"
assert_success $? 'and hears what that epic stands for' || cat "$root/out"
assert_equal proposed "$(state app screens)" 'the part waits for the user'
hint app screens | grep -q 'an epic of its own, which waits for you: hydra epic show views, then hydra epic approve views'
assert_success $? 'and status says how to review and approve the epic' || hydra epic status app
cat <<JSON | inner app-screens-plan > "$root/out" 2>&1
{"epic":"epic-1","id":"other","goal":"Every screen","parts":[{"id":"list","plan":$(plan 'write list.txt list' list)}]}
JSON
assert_failure $? 'a part is one epic, not two'
cat <<JSON | propose > "$root/out" 2>&1
{"epic":"epic-1","id":"views","goal":"Something else","parts":[{"id":"list","plan":$(plan 'write list.txt list' list)}]}
JSON
assert_failure $? 'another head does not take the id of the epic for the part'

accept views > "$root/out" 2>&1
assert_success $? 'the user approves the epic for the part' || cat "$root/out"
grep -q base "$(hydra path views-epic)/base.txt"
assert_success $? 'it starts from what the outer epic has so far'
assert_equal running "$(state app screens)" 'the part now runs'
hint app screens | grep -q 'is the epic views: hydra epic status views'
assert_success $? 'and status points to the epic' || hydra epic status app
hydra epic land views > "$root/out" 2>&1
assert_failure $? 'the epic for a part is not landed by hand'
grep -q 'Hydra merges it onto that epic' "$root/out"
assert_success $? 'because Hydra merges it' || cat "$root/out"
wait_part views list 'done'
wait_part views detail 'done'
wait_part views more planning
assert_equal running "$(state app screens)" 'the part runs as long as one of its parts is open'
assert_equal waiting "$(state app last)" 'and the part that needs it waits'
cat <<JSON | inner views-more-plan > "$root/out" 2>&1
{"epic":"epic-1","id":"deeper","goal":"What is missing","parts":[{"id":"one","plan":$(plan 'write one.txt one' one)}]}
JSON
assert_failure $? 'an epic inside another holds no epic'
grep -q 'an epic inside another holds none' "$root/out"
assert_success $? 'and the agent hears to publish a plan' || cat "$root/out"
test_with HYDRA_TEST_ROOT="$REPO" fixture_epic plan "$store" views "$(hydra path views-epic)" more views-more-plan codex > "$root/prompt"
if grep -q 'publish an epic for it' "$root/prompt"; then inner_offered=1; else inner_offered=0; fi
assert_equal 0 "$inner_offered" 'so its planning agent is not offered one'
plan 'write more.txt more' more > "$(hydra path views-more-plan)/plan.json"
(cd "$(hydra path views-more-plan)" && hydra plan propose plan.json) > "$root/out" 2>&1
assert_success $? 'it publishes a plan' || cat "$root/out"
# Meanwhile another part of the outer epic writes a file the inner one wrote
# too. It has to be merged before the inner epic can end.
: > "$root/side"
wait_part app side 'done'
hydra plan approve views-more-plan --accept "$(hydra plan show views-more-plan --json | sed -n 's/.*"sha256": *"\([a-f0-9]*\)".*/\1/p' | head -n 1)" > "$root/out" 2>&1
assert_success $? 'which the user approves' || cat "$root/out"

wait_part app screens conflict
tree="$(hydra path app-epic)"
hint app screens | grep -q "merge app-epic into the epic views in .*, commit there, and go on with hydra epic continue app"
assert_success $? 'an inner epic that does not merge says what to do' || hydra epic status app
assert_equal waiting "$(state app last)" 'and what needs the part waits'
git -C "$(hydra path views-epic)" merge -q app-epic > /dev/null 2>&1
printf 'list aside\n' > "$(hydra path views-epic)/list.txt"
git -C "$(hydra path views-epic)" add list.txt && git -C "$(hydra path views-epic)" commit -qm 'Keep both lists'
hydra epic continue app > "$root/out" 2>&1
assert_success $? 'the user resolves it in the inner epic and continues' || cat "$root/out"
wait_part app screens 'done'
grep -q 'list aside' "$tree/list.txt" && grep -q detail "$tree/detail.txt" && grep -q more "$tree/more.txt"
assert_success $? 'when its parts are done, the inner epic is merged onto the outer one'"'"'s branch'
git -C "$tree" log --format=%s | grep -q 'Merge the epic views as the part screens of app'
assert_success $? 'with a merge commit that says so'
inner_measured() { [ "$(cat "$store/epics/views/goal/latest" 2>/dev/null)" = "$(cut -f1 "$store/epics/views/landed")" ]; }
test_with WAIT_FOR_TIMEOUT=60 wait_for 'the goal of the inner epic to be measured on what was merged' inner_measured
assert_success $? 'the goal of the inner epic is still measured on its last commit'
hydra epic notes app > "$root/out" 2>&1
grep -q '=== screens left for the others' "$root/out" && grep -q 'list.txt' "$root/out"
assert_success $? 'and the other parts hear what it changed' || cat "$root/out"
# Its worktree goes away now, and the checkout does not have its work yet.
hydra kill views-epic --force > /dev/null 2>&1
hydra epic status views --json | grep -q '"state": *"merging"'
assert_failure $? 'the parts of a landed epic stay done without its worktree' || hydra epic status views
wait_part app last 'done'
test_with HYDRA_NONINTERACTIVE=1 hydra epic land app > "$root/out" 2>&1
assert_success $? 'the outer epic lands' || cat "$root/out"
grep -q more "$root/repo/more.txt" && grep -q last "$root/repo/last.txt"
assert_success $? 'with the work of the inner one'
test_summary

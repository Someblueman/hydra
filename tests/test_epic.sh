#!/bin/sh
# An epic from proposal to landing: approved once, independent parts side by
# side, following parts by themselves, and a stop to plan a part in between.
# root and worktree come from the fixture.
# shellcheck disable=SC2154
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/epic_fixture.sh"

hydra epic schema > "$root/schema"
assert_success $? 'the format is documented'
awk 'END { exit NR > 60 }' "$root/schema"
assert_success $? 'an agent can read the format on one screen'

propose > "$root/out" 2>&1 <<EOF
{"epic":"epic-1","id":"notes","goal":"A notes app","parts":[
{"id":"store","needs":["ui"],"objective":"Store"},{"id":"ui","needs":["store"],"objective":"List"}]}
EOF
assert_failure $? 'parts that need each other are refused'
hydra epic list | grep -q notes
assert_failure $? 'a refused epic is not published'

write_epic() {
    cat <<EOF
{"epic":"epic-1","id":"notes","goal":"A notes app","parts":[
{"id":"store","plan":$(plan 'meet\nwrite store.txt notes' store)},
{"id":"ui","plan":$(plan 'meet\nwrite ui.txt list' ui)},
{"id":"search","needs":["store"],"objective":"Search all notes"},
{"id":"whole","needs":["ui","search"],"plan":$(plan 'write whole.txt all' search)}]}
EOF
}
write_epic | propose > "$root/out"
assert_success $? 'an epic whose plans pass the policy is published'
hydra epic show notes > "$root/show"
grep -q '=== Part whole, after ui, search' "$root/show" && grep -q 'write store.txt notes' "$root/show" && grep -q 'The epic stops here' "$root/show"
assert_success $? 'show says what every part does, what it needs, and where the epic stops'
hydra epic approve notes < /dev/null > "$root/out" 2>&1
assert_failure $? 'approving needs an answer or the digest'
hydra epic approve notes --accept "$(printf '%064d' 0)" > "$root/out" 2>&1
assert_failure $? 'another digest approves nothing'
test_with HYDRA_HEAD_ID=head_x hydra epic approve notes --accept "$(printf '%064d' 0)" 2>&1 | grep -q 'agent'
assert_success $? 'an agent cannot approve an epic'
assert_equal "" "$(git for-each-ref --format='%(refname:short)' refs/heads/notes-epic)" 'nothing ran before the approval'

git branch notes-epic
accept notes > "$root/out" 2>&1
assert_failure $? 'a branch with the name of the epic is not taken over'
git branch -D notes-epic > /dev/null
base="$(git rev-parse HEAD)"
accept notes > "$root/approve"
assert_success $? 'the digest from show approves the epic'
grep -q 'Started store' "$root/approve" && grep -q 'Started ui' "$root/approve"
assert_success $? 'both independent parts start at once'
wait_part notes ui 'done'
wait_part notes search planning
assert_success $? 'two agents that wait for each other finish, and the part without a plan gets its own agent'
assert_equal waiting "$(state notes whole)" 'what needs the unplanned part waits'
grep -q notes "$(hydra path notes-search-plan)/store.txt"
assert_success $? 'the part is planned on the code the epic has so far'
assert_equal "$base" "$(git rev-parse HEAD)" 'the checkout does not change while the epic runs'

printf '%s' "$(plan 'write search.txt find' search)" > "$(hydra path notes-search-plan)/plan.json"
(cd "$(hydra path notes-search-plan)" && hydra plan propose plan.json) > "$root/out" 2>&1
assert_success $? 'the planning agent publishes a plan for its part'
assert_equal proposed "$(state notes search)" 'the epic says that the plan waits for the user'
hydra plan approve notes-search-plan --accept "$(hydra plan show notes-search-plan --json | sed -n 's/.*"sha256": *"\([a-f0-9]*\)".*/\1/p' | head -n 1)" > "$root/out" 2>&1
assert_success $? 'the user approves that plan like any other'
hydra epic land notes > "$root/out" 2>&1
assert_failure $? 'an epic with open parts does not land'
grep -q 'search, whole' "$root/out"
assert_success $? 'and it says which parts are open'
hydra epic --tui-data > "$root/data"
grep -q "^E	notes	running	[23]	4	architect	notes-epic	" "$root/data" && grep -q '^P	whole	waiting	ui,search	' "$root/data" && [ "$(tail -n 1 "$root/data")" = END ]
assert_success $? 'the control centre reads the same epic with its graph'
wait_part notes whole 'done'
assert_success $? 'the rest runs by itself'
assert_equal "$(pwd -P)" "$(cd "$(cat "$store/repo-root")" && pwd -P)" 'working in the epic worktree does not move the project'

test_with HYDRA_NONINTERACTIVE=1 hydra epic land notes > "$root/land" 2>&1
assert_success $? 'a finished epic lands'
for file in store ui search whole; do [ -s "$file.txt" ] || missing="${missing:-} $file"; done
assert_equal "" "${missing:-}" 'the checkout has the work of every part'
grep -q 'no check ran on all of this together' "$root/land"
assert_failure $? 'the last part ran its check on everything, so landing gives no warning'
hydra epic list | grep -q 'notes .*landed .*4/4'
assert_success $? 'the epic is listed as landed'

# The control centre asks for this every few seconds for as long as it is open.
counted_rows() {
    : > "$root/processes"
    test_with PATH="$root/counted:$PATH" COUNTED="$root/processes" hydra epic --tui-data > "$root/data"
    wc -l < "$root/processes" | tr -d ' '
}
mkdir "$root/counted"
for tool in sed cut git grep cmp; do
    # shellcheck disable=SC2016
    printf '#!/bin/sh\necho %s >> "$COUNTED"\nexec "%s" "$@"\n' "$tool" "$(command -v "$tool")" > "$root/counted/$tool"
done
chmod +x "$root/counted"/*
one="$(counted_rows)"
assert_equal "HYDRA_EPICS	1
END" "$(cat "$root/data")" 'a landed epic whose worktree is gone is not shown in the control centre'
for copy in 1 2 3 4 5; do cp -R "$store/epics/notes" "$store/epics/old-$copy"; done
assert_equal "$one" "$(counted_rows)" 'and starts no process, however many there are'
for copy in 1 2 3 4 5; do rm -rf "$store/epics/old-$copy"; done
git worktree add "$(cat "$store/heads/$(cat "$store/epics/notes/head")/worktree")" notes-epic > /dev/null 2>&1
hydra epic --tui-data | grep -q '^E	notes	landed	4	4	'
assert_success $? 'with a worktree on its branch again it is shown again'
write_epic | propose > "$root/out" 2>&1
assert_failure $? 'the name of a landed epic is not used again'
test_summary

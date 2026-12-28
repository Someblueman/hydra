#!/bin/sh
# A part with "each" stands for one part for every item: the copies run like
# any other part, and what needs the part waits for all of them.
# root, store and worktree come from the fixture.
# shellcheck disable=SC2154
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/epic_fixture.sh"

# each_plan: a plan that writes the file its item names.
each_plan='{"plan":"simple-1","objective":"Write {each}","steps":[{"id":"write","agent":"write {each}.txt for {each}"},{"id":"check","run":["make","check-{each}"]}],"done_when":[{"criterion":"{each} is there","check":"check"}]}'
cat <<JSON | propose > "$root/out" 2>&1
{"epic":"epic-1","id":"ports","goal":"Port three modules","parts":[
{"id":"port","each":["auth","pay","search"],"plan":$each_plan},
{"id":"whole","needs":["port"],"plan":$(plan 'write whole.txt all' whole)}]}
JSON
assert_success $? 'an epic with a part for each of three items is published' || cat "$root/out"
hydra epic show ports > "$root/out" 2>&1
grep -q '^=== Part port-auth, starts at once' "$root/out" && grep -q '^=== Part whole, after port-auth, port-pay, port-search' "$root/out"
assert_success $? 'show lists every copy, and what needs the part needs them all' || cat "$root/out"
accept ports > "$root/out" 2>&1
assert_success $? 'and approved' || cat "$root/out"
wait_part ports whole 'done'
tree="$(hydra path ports-epic)"
assert_equal 'for auth for pay for search all' "$(cat "$tree/auth.txt" "$tree/pay.txt" "$tree/search.txt" "$tree/whole.txt" | tr '\n' ' ' | sed 's/ $//')" 'every copy did its own item, and the last part came after them'
hydra epic status ports | grep -q '4 of 4 parts done'
assert_success $? 'the epic counts four parts'

cat <<JSON | propose > "$root/out" 2>&1
{"epic":"epic-1","id":"bad","goal":"g","parts":[{"id":"port","each":["a","a"],"objective":"o"}]}
JSON
assert_failure $? 'an item named twice is refused'
grep -q 'two parts have the same id' "$root/out"
assert_success $? 'and the reason is given' || cat "$root/out"

test_summary

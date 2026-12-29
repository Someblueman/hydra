#!/bin/sh
# Parts of an epic on several computers: a part for any of them goes to a free
# one, the limit holds for each, and what comes back is merged here.
# root, store and far come from the fixture.
# shellcheck disable=SC2154
set -u
REPO="$(CDPATH='' cd "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/away_fixture.sh"

test_with HYDRA_TEST_ROOT="$REPO" fixture_epic divide b "$PWD" 'A notes app' > "$root/log"
grep -q 'besides this one, far can do whole plans' "$root/log" && grep -q '"host": "any" in the plan of each part' "$root/log"
is 'the agent that divides the goal hears of the other computer'

# One part at a time here: two run side by side only on two computers.
propose > "$root/log" <<EOF
{"epic":"epic-1","id":"notes","goal":"A notes app","parts":[
{"id":"store","plan":$(host_plan any 'meet\nwrite store.txt notes' store)},
{"id":"ui","plan":$(host_plan any 'meet\nwrite ui.txt list' ui)},
{"id":"whole","needs":["store","ui"],"plan":$(host_plan far 'write whole.txt all' whole)}]}
EOF
is 'an epic whose parts name computers is published'
echo 1 > "$store/epics/notes/parallel"
accept notes > "$root/log" 2>&1
is 'the epic starts'
wait_part notes store 'done'
wait_part notes ui 'done'
wait_part notes whole 'done'
hydra epic status notes --json > "$root/log"
python3 - "$root/log" <<'EOF'
import json, sys
parts = {p["id"]: p for p in json.load(open(sys.argv[1]))["data"]["parts"]}
assert sorted(str(parts[i]["host"]) for i in ("store", "ui")) == ["None", "far"], parts
assert parts["whole"]["host"] == "far", parts
EOF
is 'one part ran there and one here, and the last where it asked to'
hydra epic --tui-data | grep -q '^P	whole	done	.*	far	[^	]*$'
is 'the control centre gets where a part ran'
# The other computer would take two parts, but the epic allows one on each.
on_far admission configure 4 4 0 8 - > "$root/log" 2>&1
is 'the other computer takes several plans'
propose > "$root/log" <<EOF
{"epic":"epic-1","id":"many","goal":"Three files","parts":[
{"id":"one","plan":$(host_plan any 'hold go\nwrite one.txt 1' one)},
{"id":"two","plan":$(host_plan any 'hold go\nwrite two.txt 2' two)},
{"id":"three","plan":$(host_plan any 'hold go\nwrite three.txt 3' three)}]}
EOF
echo 1 > "$store/epics/many/parallel"
accept many > "$root/log" 2>&1
wait_part many one running
wait_part many two running
hydra epic status many --json > "$root/log"
python3 - "$root/log" <<'EOF'
import json, sys
parts = {p["id"]: p for p in json.load(open(sys.argv[1]))["data"]["parts"]}
assert (parts["one"]["host"], parts["two"]["host"], parts["three"]["state"]) == ("far", None, "ready"), parts
EOF
is 'the limit holds on the other computer too'
: > "$root/go"
wait_part many three 'done'

hydra epic land notes > "$root/log" 2>&1
[ -s store.txt ] && [ -s ui.txt ] && [ -s whole.txt ]
is 'the epic lands with the work of both computers'

test_summary

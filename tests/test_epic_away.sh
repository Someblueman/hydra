#!/bin/sh
# Parts of an epic on several computers: a part for any of them goes to a free
# one, the limit holds for each, and what comes back is merged here.
# root, store and far come from the fixture.
# shellcheck disable=SC2154
set -u
REPO="$(CDPATH='' cd "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/away_fixture.sh"

"$HYDRA_FLEET_BIN" workflow-plan epic-new-prompt b "$PWD" 'A notes app' > "$root/log"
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
hydra epic land notes > "$root/log" 2>&1
[ -s store.txt ] && [ -s ui.txt ] && [ -s whole.txt ]
is 'the epic lands with the work of both computers'

test_summary

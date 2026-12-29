#!/bin/sh
# A part of an epic whose plan fails is tried again by itself, and the new
# attempt hears why the one before failed. After the tries the user allows, an
# agent plans the part anew. What the user ended is left alone.
# root, store and worktree come from the fixture.
# shellcheck disable=SC2154
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/epic_fixture.sh"
export EPIC_TRIES=1

# The stand-in agent of the fixture, which keeps what it was told each time.
# "once NAME" makes it write the wrong file until $root/NAME is there, which
# its first call creates; "hold NAME" makes it wait for $root/NAME.
mkdir -p "$root/told"
cat > "$root/bin/codex" <<EOF
#!/bin/sh
case "\$*" in *--help*) printf 'Usage: codex exec [--json] resume\n'; exit 0 ;; esac
case "\${1:-}" in --version|-V) printf 'codex-cli 0.0.0-fixture\n'; exit 0 ;; esac
[ "\${1:-}" = exec ] || exec sleep 600
prompt="\$(cat)"
file="\$(printf '%s\n' "\$prompt" | sed -n 's/^write \([^ ]*\) .*/\1/p')"
calls="\$(ls "$root/told" | grep -c "^\$file\\\\.")"
printf '%s\n' "\$prompt" > "$root/told/\$file.\$((calls + 1))"
once="\$(printf '%s\n' "\$prompt" | sed -n 's/^once //p')"
target="\$file"
if [ -n "\$once" ] && [ ! -f "$root/\$once" ]; then : > "$root/\$once"; target="wrong-\$file"; fi
printf '%s\n' "\$prompt" | sed -n 's/^write [^ ]* //p' > "\$target"
hold="\$(printf '%s\n' "\$prompt" | sed -n 's/^hold //p')"
tries=0
while [ -n "\$hold" ] && [ ! -f "$root/\$hold" ]; do
    tries=\$((tries + 1)); [ "\$tries" -lt 900 ] || exit 1
    sleep 0.1
done
printf '{"type":"thread.started","thread_id":"stub"}\n{"type":"turn.started"}\n'
printf '{"type":"item.completed","item":{"type":"agent_message","text":"wrote %s"}}\n' "\$target"
printf '{"type":"turn.completed","usage":{"input_tokens":1,"output_tokens":1,"cached_input_tokens":0}}\n'
EOF

hydra epic approve nothing --retries 4 > "$root/out" 2>&1
assert_failure $? 'more than three tries are refused'

cat <<JSON | propose > "$root/out" 2>&1
{"epic":"epic-1","id":"notes","goal":"A notes app","parts":[
{"id":"store","plan":$(plan 'once first\nwrite store.txt notes' store)},
{"id":"never","plan":$(plan 'write other.txt x' never)},
{"id":"ui","needs":["store"],"plan":$(plan 'hold release\nwrite ui.txt list' ui)}]}
JSON
assert_success $? 'an epic is published' || cat "$root/out"
accept notes > "$root/out" 2>&1
assert_success $? 'and approved with one more try for a failed part'

wait_part notes store 'done'
assert_equal 1 "$(cat "$store/epics/notes/parts/store/auto")" 'a part that failed is tried again by itself'
grep -q 'The attempt before this one did not get through: its step check failed (exit 2)' "$root/told/store.txt.2"
assert_success $? 'and the new attempt hears which step failed' || cat "$root/told/store.txt.2"
grep -q 'The attempt before' "$root/told/store.txt.1"
assert_failure $? 'the first attempt hears of no failure'
grep -q 'the part store failed and is tried again, attempt 2 of 2' "$store/epics/notes/advance.log"
assert_success $? 'what Hydra did is written down' || cat "$store/epics/notes/advance.log"
grep -q . "$(hydra path notes-epic)/store.txt"
assert_success $? 'the second attempt.s work is on the epic.s branch'
git -C "$(hydra path notes-epic)" ls-files | grep -q wrong-store
assert_failure $? 'without the changes of the first, which started from the same commit'

wait_part notes never 'planning'
assert_equal 1 "$(cat "$store/epics/notes/parts/never/auto")" 'a part that keeps failing is tried again only as often as allowed'
grep -q 'the part never failed after 2 attempts, so an agent plans it anew' "$store/epics/notes/advance.log"
assert_success $? 'then an agent plans it anew with the user' || cat "$store/epics/notes/advance.log"
hydra list 2>/dev/null | grep -q 'notes-never-plan'
assert_success $? 'on a head of its own'

wait_part notes ui 'running'
# Its run exists once its agent was told.
test_with WAIT_FOR_TIMEOUT=60 wait_for 'the agent of ui to start' test -f "$root/told/ui.txt.1"
run="$(hydra epic status notes --json | python3 -c '
import json, sys
epic = json.load(sys.stdin)
epic = epic.get("data", epic)
print(next(part["run"] for part in epic["parts"] if part["id"] == "ui"))')"
hydra workflow cancel "$run" > "$root/out" 2>&1
assert_success $? 'the user cancels a part' || cat "$root/out"
: > "$root/release"
wait_part notes ui 'failed'
hydra epic status notes > "$root/out" 2>&1
assert_equal failed "$(state notes ui)" 'and Hydra does not start it again'
find "$store/epics/notes/parts/ui" -name auto -o -name replan | grep -q .
assert_failure $? 'nor hands it to an agent'

# Two parts that change the same file: the result of the second no longer
# merges, so the part is done again on the branch as the first left it.
cat <<JSON | propose > "$root/out" 2>&1
{"epic":"epic-1","id":"app","goal":"An app","parts":[
{"id":"one","plan":$(plan 'write same.txt one' same)},
{"id":"two","plan":$(plan 'hold go\nwrite same.txt two' same)}]}
JSON
accept app > "$root/out" 2>&1
assert_success $? 'an epic whose parts change the same file is approved' || cat "$root/out"
wait_part app one 'done'
: > "$root/go"
wait_part app two 'done'
assert_equal two "$(cat "$(hydra path app-epic)/same.txt")" 'a result that conflicts is done again and merged'
grep -q 'the result of the part two conflicts with what other parts merged' "$store/epics/app/advance.log"
assert_success $? 'what Hydra did is written down' || cat "$store/epics/app/advance.log"
grep -q 'no longer merges onto the epic.s branch' "$root/told/same.txt.3" && grep -q 'That work is on the branch app-two:' "$root/told/same.txt.3"
assert_success $? 'and the new attempt hears where the work that conflicted is' || cat "$root/told/same.txt.3"

# Steps of one plan can end differently. Records made by hand: one step failed
# and another was rejected by the user, which leaves no failure class.
made="$root/made"
mkdir -p "$made/epics/e/parts" "$made/workflows/runs/run_1/steps/a/attempt-1" "$made/workflows/runs/run_1/steps/b/attempt-1"
printf '{"epic":"epic-1","id":"e","goal":"g","parts":[{"id":"ui","objective":"o","needs":[],"plan":%s}]}' "$(plan 'write ui.txt x' ui)" > "$made/epics/e/approved.json"
printf 'e\tui\n' > "$made/workflows/runs/run_1/epic"
echo failed > "$made/workflows/runs/run_1/state"
for step in a b; do echo failed > "$made/workflows/runs/run_1/steps/$step/state"; echo 1 > "$made/workflows/runs/run_1/steps/$step/attempts"; done
echo failure > "$made/workflows/runs/run_1/steps/a/attempt-1/failure-class"
echo 2 > "$made/workflows/runs/run_1/steps/a/attempt-1/exit-code"
echo 'no such file' > "$made/workflows/runs/run_1/steps/a/attempt-1/stderr"
recover() { test_with HYDRA_TEST_ROOT="$REPO" fixture_epic recover "$made" e "$root/repo" "$1"; }
recover 1 | grep -q .
assert_failure $? 'a plan with a step the user rejected is not tried again, whatever else failed'
rm -rf "$made/workflows/runs/run_1/steps/b"
: > "$made/workflows/runs/run_1/cancel-requested"
recover 1 | grep -q .
assert_failure $? 'nor one the user cancelled while a step failed'
rm "$made/workflows/runs/run_1/cancel-requested"
recover 0 | grep -q .
assert_failure $? 'nor anything when the user allows no tries'
recover 1 > "$root/out"
grep -q "^retry	ui	1	1	its step a failed (exit 2); it ended with: no such file$" "$root/out"
assert_success $? 'without those, the failed step is the reason for another attempt' || cat "$root/out"

test_summary

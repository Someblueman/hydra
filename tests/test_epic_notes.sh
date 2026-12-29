#!/bin/sh
# The parts of an epic tell each other what they did: every agent hears the
# goal, its criteria, what the parts it needs left for it and the decisions.
# root, store and worktree come from the fixture.
# shellcheck disable=SC2154
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/epic_fixture.sh"

# The stand-in agent of the fixture, which also keeps what it was told and
# ends with a decision when its instructions carry a line "decide TEXT", and
# starts with one for "first TEXT".
mkdir -p "$root/told"
cat > "$root/bin/codex" <<EOF
#!/bin/sh
case "\$*" in *--help*) printf 'Usage: codex exec [--json] resume\n'; exit 0 ;; esac
case "\${1:-}" in --version|-V) printf 'codex-cli 0.0.0-fixture\n'; exit 0 ;; esac
[ "\${1:-}" = exec ] || exec sleep 600
prompt="\$(cat)"
file="\$(printf '%s\n' "\$prompt" | sed -n 's/^write \([^ ]*\) .*/\1/p')"
printf '%s\n' "\$prompt" | sed -n 's/^write [^ ]* //p' > "\$file"
printf '%s\n' "\$prompt" > "$root/told/\$file"
hold="\$(printf '%s\n' "\$prompt" | sed -n 's/^hold //p')"
tries=0
while [ -n "\$hold" ] && [ ! -f "$root/\$hold" ]; do
    tries=\$((tries + 1)); [ "\$tries" -lt 900 ] || exit 1
    sleep 0.1
done
decision="\$(printf '%s\n' "\$prompt" | sed -n 's/^decide \(.*\)/\\\\nDECISION: \1/p')"
first="\$(printf '%s\n' "\$prompt" | sed -n 's/^first \(.*\)/DECISION: \1\\\\n/p')"
printf '{"type":"thread.started","thread_id":"stub"}\n{"type":"turn.started"}\n'
printf '{"type":"item.completed","item":{"type":"agent_message","text":"%swrote %s%s"}}\n' "\$first" "\$file" "\$decision"
printf '{"type":"turn.completed","usage":{"input_tokens":1,"output_tokens":1,"cached_input_tokens":0}}\n'
EOF

cat <<JSON | propose > "$root/out" 2>&1
{"epic":"epic-1","id":"notes","goal":"A notes app","parts":[
{"id":"store","plan":$(plan 'write store.txt notes\ndecide Notes live in store.txt' store)},
{"id":"ui","needs":["store"],"plan":$(plan 'hold release\nwrite ui.txt list' ui)},
{"id":"late","needs":["ui"],"plan":$(plan 'first Ends are final\nwrite late.txt end' late)},
{"id":"open","needs":["late"],"objective":"Decide what comes last"}],
"done_when":[{"id":"lists","criterion":"The list is there","run":["make","check-ui"]}]}
JSON
assert_success $? 'an epic of three parts in a row is published' || cat "$root/out"
hydra epic notes notes > "$root/notes" 2>&1 && grep -q 'No decisions yet' "$root/notes"
assert_success $? 'before anything ran there are no notes'
accept notes > "$root/out" 2>&1
assert_success $? 'the epic is approved'
wait_part notes store 'done'
wait_part notes ui 'running'

told() { grep -q -- "$2" "$root/told/$1"; }
sed -n '1p' "$root/told/store.txt" | grep -q '^write store.txt notes$'
assert_success $? 'an agent reads its own instructions first, unchanged'
told store.txt 'This is the part store of the epic notes. The goal of the whole epic: A notes app'
assert_success $? 'then the part it works on and the goal of the whole epic'
told store.txt 'lists: The list is there (command: make check-ui)'
assert_success $? 'and what the goal is measured by'
told store.txt '^- ui: Write ui$' && ! told store.txt '^\[store\]$'
assert_success $? 'the first part hears of the others, and of no handoff'

test_with WAIT_FOR_TIMEOUT=30 wait_for 'the second part to be told' test -f "$root/told/ui.txt"
told ui.txt '^\[store\]$' && told ui.txt '^Step write said:$' && told ui.txt '^wrote store.txt$' && told ui.txt 'Files it changed: store.txt'
assert_success $? 'a part hears what the part it needs said at the end and changed' || cat "$root/told/ui.txt"
told ui.txt '^- Notes live in store.txt (store)$'
assert_success $? 'and the decision that part took'
told ui.txt '^- store (merged into the epic.s branch): Write store$'
assert_success $? 'and that its work is merged'

hydra epic decide 'Dates are written as ISO 8601' --epic notes > "$root/out" 2>&1
assert_success $? 'the user adds a decision while the epic runs' || cat "$root/out"
hydra epic decide "$(printf '%0301d' 0)" --epic notes > "$root/out" 2>&1
assert_failure $? 'a decision longer than a line is refused'
hydra epic decide > "$root/out" 2>&1
assert_failure $? 'and so is none at all'
: > "$root/release"
wait_part notes ui 'done'
wait_part notes late 'done'
told late.txt '^- Dates are written as ISO 8601 (the user)$' && told late.txt '^- Notes live in store.txt (store)$'
assert_success $? 'a part that starts later hears the decisions of the user and of earlier parts' || cat "$root/told/late.txt"
told late.txt '^\[ui\]$' && ! told late.txt '^\[store\]$'
assert_success $? 'and the handoff of the part it needs, not of every part'
test_with WAIT_FOR_TIMEOUT=30 wait_for 'the last handoff' test -f "$store/epics/notes/parts/late/handoff"
grep -q '^late	Ends are final$' "$store/epics/notes/decisions"
assert_success $? 'a summary that starts with a decision still counts as one' || cat "$store/epics/notes/decisions"
wait_part notes open planning
printf '%s' "$(plan 'write open.txt last' open)" > "$(hydra path notes-open-plan)/plan.json"
(cd "$(hydra path notes-open-plan)" && hydra plan propose plan.json) > "$root/out" 2>&1
hydra plan approve notes-open-plan --accept "$(hydra plan show notes-open-plan --json | sed -n 's/.*"sha256": *"\([a-f0-9]*\)".*/\1/p' | head -n 1)" > "$root/out" 2>&1
assert_success $? 'a part planned later is approved' || cat "$root/out"
wait_part notes open 'done'
told open.txt '^\[late\]$' && told open.txt '^- Dates are written as ISO 8601 (the user)$'
assert_success $? 'and its agents hear the handoff and the decisions too' || cat "$root/told/open.txt"
i=0; while [ "$i" -lt 20 ]; do i=$((i + 1)); printf 'ui\tDecision %s %0240d\n' "$i" 0; done >> "$store/epics/notes/decisions"
hydra epic notes notes > "$root/notes" 2>&1
grep -q 'Decision 20 ' "$root/notes"
assert_success $? 'notes shows every decision, however many'
grep -q 'Dates are written as ISO 8601 (the user)' "$root/notes" && grep -q '^=== store left for the others$' "$root/notes" &&
    grep -q '^=== late left for the others$' "$root/notes" && grep -q 'Files it changed: late.txt' "$root/notes"
assert_success $? 'notes shows the decisions and what every merged part left' || cat "$root/notes"
git -C "$(hydra path notes-epic)" ls-files | grep -q -e handoff -e decisions
assert_failure $? 'none of it is written into the repository'

test_summary

#!/bin/sh
# Standing goals: what add refuses, that a goal is measured on the commit the
# checkout is at, that an agent starts once when a criterion fails and none
# when all hold. The agent is a stand-in.

set -u
root="$(cd "$(dirname "$0")/.." && pwd)"
HYDRA_BIN="$root/bin/hydra"
# shellcheck disable=SC1091
. "$root/tests/helpers.sh"

base="$(test_mktemp_dir)"
base="$(cd "$base" && pwd -P)"
repo="$base/repo"
export HYDRA_HOME="$base/home"
export HYDRA_NONINTERACTIVE=1
unset HYDRA_HEAD_ID HYDRA_INSTANCE_ID HYDRA_WORKFLOW_STEP HYDRA_PLAN_ALLOW_AGENT
cleanup() {
    tmux kill-server 2>/dev/null
    test_stop_processes_naming "$base"
    rm -rf "$base"
}
trap cleanup EXIT
test_exit_on_signals

mkdir -p "$repo" "$base/bin" "$base/tmux"
export TMUX_TMPDIR="$base/tmux"
unset TMUX
# The agent writes down what it was told and keeps running, as a real one does.
cat > "$base/bin/claude" <<EOF
#!/bin/sh
case "\${1:-}" in --version) echo "2.1.358 (Claude Code)"; exit 0 ;; esac
for last; do :; done
head="\$(git symbolic-ref --short HEAD)"
printf '%s\n' "\$last" > "$base/told.\$head.part"
mv "$base/told.\$head.part" "$base/told.\$head"
sleep 300
EOF
cat > "$base/bin/gh" <<EOF
#!/bin/sh
case "\$*" in
    *page=2\ *) cat "$base/page2.json" 2>/dev/null || echo "[]" ;;
    *pulls*) cat "$base/pulls.json" ;;
    *issues*) cat "$base/issues.json" ;;
esac
EOF
chmod +x "$base/bin/claude" "$base/bin/gh"
export PATH="$base/bin:$PATH"

cd "$repo" || exit 1
test_git_repo .
printf 'base\n' > README
git add README
git commit -qm base
"$HYDRA_BIN" init --no-agent --trust >/dev/null 2>&1


goal() { "$HYDRA_BIN" goal "$@"; }
wake() { "$HYDRA_BIN" wake "$@"; }
# value JSON EXPRESSION: a python expression over d, the envelope's data.
value() {
    printf '%s' "$1" | python3 -c 'import json,sys; d=json.load(sys.stdin); d=d.get("data") or d.get("error"); print(eval(sys.argv[1]))' "$2"
}
told() {
    _tries=0
    while [ ! -f "$base/told.$1" ] && [ "$_tries" -lt 100 ]; do sleep 0.1; _tries=$((_tries + 1)); done
    cat "$base/told.$1" 2>/dev/null
}
store="$HYDRA_HOME/state/v2/projects/$(cat .git/hydra/project-id)"
measured() { [ -f "$store/goals/$1/latest" ]; }

printf 'ok\n' > state.txt
git add state.txt
git commit -qm state
cat > "$base/goal.json" <<'JSON'
{"goal": "The state is ok and the README is there",
 "done_when": [{"id": "state", "criterion": "The state is ok", "run": ["sh", "-c", "grep -q ok state.txt"]},
               {"id": "readme", "criterion": "The README is there", "run": ["sh", "-c", "test -s README"], "timeout": 60}]}
JSON

echo "Testing what add refuses..."
goal --help | grep -q 'hydra goal add <name> <goal.json> --every'
assert_success $? "goal --help shows the commands"
goal add "Bad Name" "$base/goal.json" --every 1h >/dev/null 2>&1
assert_failure $? "a name with a space is refused"
goal add health "$base/goal.json" >/dev/null 2>&1
assert_failure $? "a goal that is never measured is refused"
goal add health "$base/goal.json" --every soon > "$base/out" 2>&1
assert_failure $? "an interval that is none is refused"
if [ -e "$store/goals/health" ]; then left=1; else left=0; fi
assert_equal 0 "$left" "and leaves no goal behind"
printf '{"goal": "Nothing to measure"}\n' > "$base/bad.json"
goal add health "$base/bad.json" --every 1h > "$base/out" 2>&1
assert_failure $? "a goal without criteria is refused"
grep -q 'a goal without them cannot be measured' "$base/out"
assert_success $? "and says why" || cat "$base/out"
printf '{"goal": "x", "done_when": [{"id": "net", "criterion": "The site answers", "run": ["no-such-tool-here", "x"]}]}\n' > "$base/bad.json"
goal add health "$base/bad.json" --every 1h > "$base/out" 2>&1
assert_failure $? "a criterion with a tool the plan policy does not allow is refused"
grep -q 'hydra plan policy --allow-tool no-such-tool-here' "$base/out"
assert_success $? "and says how to allow it" || cat "$base/out"
test_with HYDRA_HEAD_ID=head_x goal add health "$base/goal.json" --every 1h >/dev/null 2>&1
assert_failure $? "an agent in a head adds no goal"

echo "Testing a goal that holds..."
goal add health "$base/goal.json" --every 1h --profile claude > "$base/out" 2>&1
assert_success $? "a goal is added" || cat "$base/out"
grep -q 'No timer runs it yet: hydra schedule install wake-goal-health' "$base/out"
assert_success $? "and says that its timer is not set up" || cat "$base/out"
goal add health "$base/goal.json" --every 1h >/dev/null 2>&1
assert_failure $? "the same name is not added twice"
wake status goal-health > /dev/null 2>&1
assert_success $? "its wake is there"
test_with WAIT_FOR_TIMEOUT=30 wait_for 'the first measurement' measured health
assert_success $? "adding it measures it once"
goal status health > "$base/out" 2>&1
grep -q "Measured just now on $(git branch --show-current) at commit $(git rev-parse --short=12 HEAD): 2 of 2 criteria hold" "$base/out" && grep -q '  pass  state  The state is ok' "$base/out"
assert_success $? "status says where it was measured and what holds" || cat "$base/out"
out="$(wake run goal-health --json)"
assert_equal "[]" "$(value "$out" "d['started']")" "a goal that holds starts no agent"
goal list | grep -q '^Goal health: The state is ok and the README is there'
assert_success $? "list names the goal"

echo "Testing a goal that fails..."
printf 'bad\n' > state.txt
goal check health > "$base/out" 2>&1
grep -q '2 of 2 criteria hold' "$base/out"
assert_success $? "what is not committed is not measured" || cat "$base/out"
git commit -qam 'Break the state'
goal check health > "$base/out" 2>&1
assert_success $? "check measures now" || cat "$base/out"
grep -q '1 of 2 criteria hold' "$base/out" && grep -q "  fail  state  The state is ok (exit 1; its output: $store/goals/health/goal/$(git rev-parse HEAD)/state.log)" "$base/out"
assert_success $? "and says which criterion fails and where its output is" || cat "$base/out"
out="$(goal status health --json)"
assert_equal "1 1 fail" "$(value "$out" "str(d['passing']) + ' ' + str(d['failing']) + ' ' + d['criteria'][0]['state']")" "status --json says the same"
out="$(wake run goal-health --json)"
assert_equal 1 "$(value "$out" "len(d['started'])")" "a goal that fails starts an agent"
branch="$(value "$out" "d['started'][0]['branch']")"
told "$branch" > "$base/told"
grep -q 'The standing goal health of this repository does not hold any more' "$base/told" && grep -q 'state: The state is ok (exit 1; its command: sh -c' "$base/told" &&
    grep -q 'These hold: readme' "$base/told" && grep -q 'The goal health does not hold: 1 of 2 criteria fail' "$base/told"
assert_success $? "the agent hears the goal, what fails with its command, and what holds" || cat "$base/told"
goal check health > /dev/null 2>&1
out="$(wake run goal-health --json)"
assert_equal "[]" "$(value "$out" "d['started']")" "the same failure on the same commit starts no second agent"
# A measurement that does not finish leaves the last one as it was.
mv "$store/goals/health/goal.json" "$base/kept.json"
printf '{"goal": "x", "done_when": 1}\n' > "$store/goals/health/goal.json"
goal check health > /dev/null 2>&1
assert_failure $? "a measurement that cannot run says so"
mv "$base/kept.json" "$store/goals/health/goal.json"
goal status health | grep -q '1 of 2 criteria hold'
assert_success $? "and the results of the one before are still there"
test_with HYDRA_HEAD_ID=head_x goal status health > /dev/null 2>&1
assert_success $? "an agent can read the state of a goal"

echo "Testing a goal that holds again..."
printf 'ok\n' > state.txt
git commit -qam 'Mend the state'
goal check health > "$base/out" 2>&1
grep -q '2 of 2 criteria hold' "$base/out"
assert_success $? "after the fix it holds" || cat "$base/out"
out="$(wake run goal-health --json)"
assert_equal "[]" "$(value "$out" "d['started']")" "and starts no agent"

echo "Testing remove..."
test_with HYDRA_HEAD_ID=head_x goal remove health > /dev/null 2>&1
assert_failure $? "an agent removes no goal"
goal remove health > "$base/out" 2>&1
assert_success $? "the user removes the goal" || cat "$base/out"
wake status goal-health > /dev/null 2>&1
assert_failure $? "its wake is gone"
if [ -e "$store/goals/health" ] || git worktree list | grep -q goals/health; then left=1; else left=0; fi
assert_equal 0 "$left" "and so are its records and its checkout"
goal status health > /dev/null 2>&1
assert_failure $? "a goal that is gone has no status"

test_summary

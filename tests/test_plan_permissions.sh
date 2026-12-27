#!/bin/sh
# Agents in an approved plan's steps may work without asking, and an agent step
# that changed nothing fails instead of passing its checks on the old code.
# shellcheck disable=SC2154 # The fixture sets root, worktree and run_dir.
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/plan_gate_fixture.sh"

# The stand-in author also notes how it was started.
mv "$root/bin/codex" "$root/bin/codex-author"
cat > "$root/bin/codex" <<EOF
#!/bin/sh
case "\$*" in *--help*|--version|-V) ;; *) printf '%s\n' "\$*" >> "$root/started" ;; esac
exec "$root/bin/codex-author" "\$@"
EOF
chmod +x "$root/bin/codex"

plan works > "$root/plan.in"
start_plan < "$root/plan.in"
assert_equal succeeded "$(cat "$run_dir/state")" 'a step that writes a file succeeds'
assert_equal 'exec --sandbox workspace-write --json --color never -' "$(tail -n 1 "$root/started")" 'Codex may write in its sandbox'
receipt="$(find "$store/exec" -name agent.json)"
grep -q '"permission_options":\["--sandbox","workspace-write"\]' "$receipt"
assert_success $? 'the receipt says what it was allowed'
hydra spawn by-hand --headless --no-agent >/dev/null 2>&1
echo 'write api.txt x' > "$root/prompt.in"
hydra exec --branch by-hand --profile codex --prompt-file "$root/prompt.in" >/dev/null 2>&1
assert_equal 'exec --json --color never -' "$(tail -n 1 "$root/started")" "exec keeps the agent's own settings"
hydra exec --branch by-hand --unattended -- true >/dev/null 2>&1
assert_failure $? '--unattended needs an agent'

# "make check" passes on the old code too, so only the step itself can tell.
plan idle | sed 's/write api.txt idle/write api.txt base/' > "$root/plan.in"
start_plan < "$root/plan.in"
assert_equal failed "$(cat "$run_dir/state")" 'a step that changed nothing fails the run'
grep -q '"step_id":"api","type":"step.no_changes"' "$run_dir/events.jsonl"
assert_success $? 'and the run says why'
hydra plan review > "$root/review.out" 2>&1
grep -q 'finished without changing a file' "$root/review.out" && grep -q 'trust me, it is perfect' "$root/review.out"
assert_success $? 'the review gives the reason and the answer of the agent'
hydra land idle >/dev/null 2>&1
assert_failure $? 'nothing lands'

# Files that Hydra leaves out of its commit are not work it can check.
plan secret | sed 's/write api.txt secret/write .env secret/' > "$root/plan.in"
start_plan < "$root/plan.in"
assert_equal failed "$(cat "$run_dir/state")" 'a step that only left a secret fails'
grep -q 'look like secrets' "$run_dir/steps/api/attempt-1/stderr"
assert_success $? 'and says so'
# Nor are files that Git ignores; the user has to know which ones stayed behind.
echo 'build-out' >> "$root/repo/.git/info/exclude"
plan hidden | sed 's/write api.txt hidden/write build-out hidden/' > "$root/plan.in"
start_plan < "$root/plan.in"
assert_equal failed "$(cat "$run_dir/state")" 'a step that only left ignored files fails'
sed -n '/^Git ignores these files/,$p' "$run_dir/steps/api/attempt-1/stderr" | grep -q '^  build-out$'
assert_success $? 'and names them'
cd "$root" || exit 1
test_summary

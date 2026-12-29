#!/bin/sh
# Parallel steps in a short plan: agent steps on branches of their own, a merge
# step that Hydra runs, and landing the one branch the checks covered.
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
HYDRA_BIN="$REPO/bin/hydra"
root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
export HYDRA_HOME="$root/home" HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1
# shellcheck source=/dev/null
. "$REPO/tests/helpers.sh"
cleanup() {
    if [ -x "$root/bin/tmux" ]; then
        PATH="$root/bin:$PATH" tmux kill-server >/dev/null 2>&1
    fi
    test_stop_processes_naming "$root" >/dev/null 2>&1 || :
    rm -rf "$root"
}
trap cleanup EXIT
test_exit_on_signals
mkdir -p "$root/bin" "$root/repo" "$root/meet"
printf '#!/bin/sh\nexec "%s" -S "%s" -f /dev/null "$@"\n' "$(command -v tmux)" "$root/tmux.sock" > "$root/bin/tmux"
# A stand-in agent: an instruction "write FILE TEXT" writes that file. "meet"
# makes it wait for the other agent first, which only works side by side.
cat > "$root/bin/codex" <<EOF
#!/bin/sh
case "\$*" in *--help*) printf 'Usage: codex exec [--json] resume\n'; exit 0 ;; esac
case "\${1:-}" in --version|-V) printf 'codex-cli 0.0.0-fixture\n'; exit 0 ;; esac
[ "\${1:-}" = exec ] || exec sleep 600
prompt="\$(cat)"
file="\$(printf '%s\n' "\$prompt" | sed -n 's/^write \([^ ]*\) .*/\1/p')"
printf '%s\n' "\$prompt" | sed -n 's/^write [^ ]* //p' > "\$file"
if printf '%s\n' "\$prompt" | grep -q '^meet'; then
    : > "$root/meet/\$file"
    tries=0
    while [ "\$(ls "$root/meet" | wc -l)" -lt 2 ]; do
        tries=\$((tries + 1)); [ "\$tries" -lt 300 ] || exit 1
        sleep 0.1
    done
fi
printf '{"type":"thread.started","thread_id":"stub"}\n{"type":"turn.started"}\n'
printf '{"type":"item.completed","item":{"type":"agent_message","text":"wrote %s"}}\n' "\$file"
printf '{"type":"turn.completed","usage":{"input_tokens":1,"output_tokens":1,"cached_input_tokens":0}}\n'
EOF
chmod +x "$root/bin/tmux" "$root/bin/codex"
PATH="$root/bin:$PATH"
export PATH
hydra() { "$HYDRA_BIN" "$@"; }
cd "$root/repo" || exit 1
git init -q && git config user.name Test && git config user.email test@example.invalid
printf 'check:\n\ttest -s api.txt && test -s ui.txt\n' > Makefile
printf 'base\n' > api.txt
git add . && git -c commit.gpgSign=false commit -qm base
base="$(git rev-parse HEAD)"
hydra init --no-agent --trust >/dev/null
(unset HYDRA_SKIP_AI; hydra spawn planner --profile codex >/dev/null 2>&1)
assert_success $? 'a planning head starts'
project="$(cat .git/hydra/project-id)"
store="$HYDRA_HOME/state/v2/projects/$project"
worktree="$(hydra path planner)"

# write_plan <worker> <api instruction> <ui instruction>
write_plan() {
    cat > "$worktree/plan.json" <<EOF
{"plan": "simple-1", "objective": "Add search", "worker": "$1",
 "steps": [
  {"id": "api", "branch": "$1-api", "agent": "$2"},
  {"id": "ui", "branch": "$1-ui", "agent": "$3"},
  {"id": "combine", "merge": ["ui", "api"]},
  {"id": "check", "run": ["make", "check"]}],
 "done_when": [{"criterion": "make check passes", "check": "check"}]}
EOF
}
publish() { (cd "$worktree" && hydra plan propose plan.json); }
# run_plan: approves the published plan and waits for the end of its run.
run_plan() {
    digest="$(hydra plan show planner --json | sed -n 's/.*"sha256": *"\([a-f0-9]*\)".*/\1/p' | head -n 1)"
    run="$(hydra plan approve planner --accept "$digest" 2>&1 | grep -o 'run_[0-9a-f]*' | head -n 1)"
    run_dir="$store/workflows/runs/$run"
    test_with WAIT_FOR_TIMEOUT=120 wait_for 'the run to end' grep -q 'succeeded\|failed\|cancelled' "$run_dir/state"
}

write_plan search 'meet\nwrite api.txt search api' 'meet\nwrite ui.txt search ui'
publish > "$root/publish.out"
assert_success $? 'a plan with parallel steps passes the default policy'
hydra plan show planner > "$root/show.out"
tr -s ' \n' '  ' < "$root/show.out" | grep -q 'Hydra merges search-ui, then search-api into search;'
assert_success $? 'the plan says what Hydra merges, and in which order'
run_plan
assert_equal succeeded "$(cat "$run_dir/state")" 'two agents that wait for each other finish, so they ran side by side'
assert_equal search "$(cat "$run_dir/result-head")" 'the run records its result branch'
assert_equal 'Hydra plan add-search: combine merges api
Hydra plan add-search: combine merges ui' "$(git log --merges --format=%s search)" 'the branches are merged in the listed order'
merged="$(git rev-parse search)"
assert_equal "$merged" "$(cat "$run_dir/steps/combine/attempt-1/artifacts/commit")" 'the merge step hands on the merged commit'
assert_equal "$merged" "$(cat "$run_dir/steps/check/attempt-1/head-commit")" 'the check ran on the merged commit'
hydra workflow tui-data > "$root/tui-data"
grep -q "^R	$run	search	spawn-worker	result	" "$root/tui-data" && grep -q "^R	$run	search-api	spawn-branch-1	worker	" "$root/tui-data"
assert_success $? 'the control centre gets the result branch apart from the others'
hydra land search-api > "$root/land-api.out" 2>&1
assert_failure $? 'a merged branch cannot be landed by itself'
assert_equal "$base" "$(git rev-parse HEAD)" 'the refused landing changes nothing'
hydra plan review "$run" > "$root/review.out"
grep -q 'and the heads merged into it' "$root/review.out"
assert_success $? 'the review says that landing removes the merged heads'
if grep -q 'hydra kill' "$root/review.out"; then check=1; else check=0; fi
assert_success "$check" 'and leaves nothing to remove by hand'
hydra land search > "$root/land.out" 2>&1
assert_success $? 'the merged branch lands'
assert_equal "$merged" "$(git rev-parse HEAD^2)" 'landing takes the checked commit'
assert_equal 'search api search ui' "$(cat api.txt ui.txt | tr '\n' ' ' | sed 's/ $//')" 'the checkout has the work of both agents'
hydra list > "$root/heads"
grep -q 'planner' "$root/heads"
assert_success $? 'landing leaves the planning head alone'
for head in search search-api search-ui; do
    if grep -q "The worker head $head was removed" "$root/land.out" && ! grep -qw -- "$head" "$root/heads"; then check=0; else check=1; fi
    assert_success "$check" "landing removes the head $head"
    git rev-parse --verify -q "refs/heads/$head" >/dev/null
    assert_success $? "and keeps the branch $head"
done

# A conflict stops the run and changes neither branch.
write_plan clash 'write api.txt one' 'write api.txt two'
publish >/dev/null
run_plan
assert_equal failed "$(cat "$run_dir/state")" 'a conflict fails the run'
grep -q '"type":"step.merge_conflict","detail":"api"' "$run_dir/events.jsonl"
assert_success $? 'the run records which step conflicted'
hydra plan review "$run" > "$root/clash.out"
grep -q 'Merging the work of step api into clash conflicts in:' "$root/clash.out" && grep -q '^ *api.txt$' "$root/clash.out"
assert_success $? 'the review names the conflicting file'
clash="$(hydra path clash)"
assert_equal '' "$(git -C "$clash" status --porcelain)" 'the conflicting merge is undone'
assert_equal 'one two' "$(git show clash-api:api.txt | tr '\n' ' ')$(git show clash-ui:api.txt)" 'both branches keep their work'
hydra land clash >/dev/null 2>&1
assert_failure $? 'nothing of the failed run can be landed'

hydra workflow plan schema | grep -q '"merge": {'
assert_success $? 'the published schema for expert plans has the merge step'

# The limits a user can change, one or several at a time.
hydra plan policy --steps 3 --minutes 90 --heads 8 >/dev/null
grep -q '"parallelism":3,"timeout_seconds":5400,.*"max_heads":8,' "$store/plan-policy.json"
assert_success $? 'the plan limits can be changed'
cp "$store/plan-policy.json" "$root/policy"
for limit in '--steps 0' '--steps 17' '--minutes x' '--minutes 90m' '--heads' '--steps 2 --minutes 0' '--steps 2 extra'; do
    # shellcheck disable=SC2086 # One option and its value.
    hydra plan policy $limit >/dev/null 2>&1
    assert_failure $? "refused: $limit"
done
env HYDRA_HEAD_ID=head_00000000000000000000 "$HYDRA_BIN" plan policy --steps 9 >/dev/null 2>&1
assert_failure $? 'an agent cannot raise the limits'
cmp -s "$store/plan-policy.json" "$root/policy"
assert_success $? 'refused changes leave the policy as it was'
cd "$root" || exit 1
test_summary

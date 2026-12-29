#!/bin/sh
# plan status and workflow status over run records written by hand: what they
# print, that a damaged run is said to be damaged, and that neither starts more
# programs for more runs. The runs that a driver writes are in test_plan_human.
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
HYDRA_BIN="$REPO/bin/hydra"
root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
export HYDRA_HOME="$root/home" HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1
# shellcheck source=/dev/null
. "$REPO/tests/helpers.sh"
cleanup() { rm -rf "$root"; }
trap cleanup EXIT
test_exit_on_signals
hydra() { "$HYDRA_BIN" "$@"; }
mkdir "$root/repo" && cd "$root/repo" || exit 1
git init -q && git config user.name Test && git config user.email test@example.invalid
git -c commit.gpgSign=false commit -q --allow-empty -m base
hydra init --no-agent --trust >/dev/null
runs="$(find "$HYDRA_HOME/state/v2/projects" -maxdepth 1 -name 'project_*')/workflows/runs"

# Usage: write_run <id> <created-at> <state>
write_run() {
    mkdir -p "$runs/$1/steps/look" "$runs/$1/steps/find/attempt-1/artifacts" "$runs/$1/approvals/run_a1"
    (
        cd "$runs/$1" || exit 1
        echo "$2" > created-at; echo "$3" > state; echo 0123456789abcdef > base-commit
        printf 'workflow\tx\nstep\tfind\tagent\nstep\tlook\tapproval-wait\n' > graph.tsv
        printf '%s\n' '{"plan":{"steps":[{"id":"find","kind":"agent"},{"id":"look","kind":"approval-wait","args":{"head":"h","review":"find"}}]}}' > compiled.json
        printf '%s\n' '{"type":"run.running","detail":"driver=native"}' > events.jsonl
        echo succeeded > steps/find/state; echo 1 > steps/find/attempts; echo 1 > steps/find/authoritative-attempt
        echo "$3" > steps/look/state; echo 0 > steps/look/attempts; echo run_a1 > steps/look/request-id
        echo 'Is it right?' > approvals/run_a1/message; echo 'topic|x' > approvals/run_a1/head; echo fedcba9876543210 > approvals/run_a1/commit
        printf 'one\033[31m\ntwo\n' > steps/find/attempt-1/artifacts/review
    )
}
write_run run_01 2026-01-01T00:00:00Z succeeded
write_run run_02 2026-01-03T00:00:00Z waiting-approval
echo run_01 > "$runs/run_01/steps/look/request-id"

steps='  find [agent]: succeeded (attempts=1)
  look [approval-wait]: waiting-approval (attempts=0)'
hydra workflow status run_02 > "$root/status.out"
assert_success $? 'workflow status reads a run'
assert_equal "Workflow run_02: waiting-approval (source: recorded, driver: native)
$steps" "$(cat "$root/status.out")" 'and prints its steps in the order of the graph'
hydra plan status > "$root/plan.out"
assert_success $? 'plan status finds the latest run'
grep -q '^Workflow run_02: ' "$root/plan.out"
assert_success $? 'which is the one created last'
grep -q '^  Is it right?$' "$root/plan.out" && grep -qF 'commit fedcba987654 on topic|x; the plan started from 0123456789ab.' "$root/plan.out"
assert_success $? 'it shows the question and the commit it is about'
grep -q 'hydra plan decide approve|reject run_02 --step look' "$root/plan.out"
assert_success $? 'and how to answer it'
grep -q 'two' "$root/plan.out" && ! grep -q "$(printf '\033')" "$root/plan.out"
assert_success $? 'the review is shown without its control bytes'

sleep 0.1
write_run run_00 2026-01-03T00:00:00Z succeeded
hydra plan status > "$root/tie.out"
assert_contains "$(cat "$root/tie.out")" 'Workflow run_00: ' 'of two runs of the same second it is the one that came second'
rm -r "$runs/run_00"

test_log_programs "$root/programs" sed awk grep cat basename cut tr hydra-core
test_with PATH="$root/programs:$PATH" hydra plan status >/dev/null
few="$(wc -l < "$root/programs/calls")"
number=10
while [ "$number" -lt 40 ]; do cp -R "$runs/run_01" "$runs/run_$number"; number=$((number + 1)); done
: > "$root/programs/calls"
test_with PATH="$root/programs:$PATH" hydra plan status > "$root/many.out"
assert_equal "$few" "$(wc -l < "$root/programs/calls")" '30 more runs start no more processes'
cmp -s "$root/plan.out" "$root/many.out"
assert_success $? 'and leave the answer as it was'

# A run without its state or its steps is damaged, and the answer says so.
for missing in state graph.tsv; do
    cp -R "$runs/run_01" "$runs/run_d1"
    rm "$runs/run_d1/$missing"
    hydra workflow status run_d1 > "$root/damaged.out" 2> "$root/damaged.err"
    assert_equal 1 $? "a run without its $missing is refused"
    grep -q "run_d1/$missing" "$root/damaged.err"
    assert_success $? 'the error names the file'
    hydra workflow status run_d1 --json > "$root/damaged.json"
    assert_equal 1 $? 'also as JSON'
    assert_equal '{"schema_version":1,"ok":false,"command":"workflow status","error":{"code":"run_damaged","message":"the state or the steps of the run cannot be read","recovery":"inspect the run directory"}}' \
        "$(cat "$root/damaged.json")" 'which stays whole'
    rm -rf "$runs/run_d1"
done
cd "$root" || exit 1
assert_contains "$(hydra workflow status run_01 --json)" '"code":"not_initialized"' 'outside a project the error is printed as JSON'
test_summary

#!/bin/sh
# What grows with a project must not make commands slow. Most of it is a program
# started again for each thing instead of once for all of them, so these cases
# count git and tmux for a few things and for many: the counts have to be the
# same. Two that only compute get far more work than they could finish in their
# processor time if it grew with the square of the size.
# ulimit -t is not in POSIX, but every sh that runs these tests has it.
# shellcheck disable=SC1091,SC3045
set -eu
. "$(dirname "$0")/helpers.sh"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HYDRA="$ROOT/bin/hydra"
export HYDRA_FLEET_BIN="${HYDRA_FLEET_BIN:-${BUILD_DIR:-$ROOT/build}/hydra-fleet}"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/hydra-scaling.XXXXXX")"
trap 'cd /; rm -rf "$WORK"' EXIT
export HYDRA_HOME="$WORK/home"
unset HYDRA_STATE_V2_ROOT
mkdir -p "$HYDRA_HOME" "$WORK/bin" "$WORK/repo"
. "$ROOT/tests/state_fixture.sh"

# git and tmux as they are, each call counted.
for tool in git tmux; do
    real="$(command -v "$tool" || echo false)"
    printf '#!/bin/sh\necho %s >> "%s"\nexec "%s" "$@"\n' "$tool" "$WORK/calls" "$real" > "$WORK/bin/$tool"
    chmod +x "$WORK/bin/$tool"
done
# How many of them a command starts. Its output is in $WORK/out.
calls() {
    : > "$WORK/calls"
    PATH="$WORK/bin:$PATH" "$@" > "$WORK/out" 2>&1 || true
    wc -l < "$WORK/calls" | tr -d ' '
}
# holds MESSAGE COMMAND...: the command has to succeed.
holds() {
    message="$1"
    shift
    if "$@"; then rc=0; else rc=1; fi
    assert_success "$rc" "$message"
}
same() { [ "$1" -gt 0 ] && [ "$1" -eq "$2" ]; }
# same_calls NAME EXPECTED COMMAND-FOR-3 COMMAND-FOR-30: functions of this file.
same_calls() {
    few="$(calls "$3")"
    many="$(calls "$4")"
    holds "$1: the command did its work" grep -q "$2" "$WORK/out"
    holds "$1: $few programs for 3, $many for 30" same "$few" "$many"
}

cd "$WORK/repo"
git init -q .
git -c user.name=t -c user.email=t@t commit -q --allow-empty -m start
PROJECT="$(hydra_ensure_project_id)"
i=0
FEW="" MANY="" FEW_AFTER="" MANY_AFTER=""
while [ "$i" -lt 30 ]; do
    i=$((i + 1))
    state_v2_create_head "$PROJECT" "part-$i" "part_$i" > /dev/null
    [ "$i" -gt 3 ] || { FEW="$FEW part-$i"; FEW_AFTER="$FEW_AFTER${FEW_AFTER:+,}part-$i"; }
    MANY="$MANY part-$i" MANY_AFTER="$MANY_AFTER${MANY_AFTER:+,}part-$i"
done

# The lists hold several words each.
# shellcheck disable=SC2086
group_few() { "$HYDRA" group create few $FEW; }
# shellcheck disable=SC2086
group_many() { "$HYDRA" group create many $MANY; }
same_calls "group create" "30 added" group_few group_many

after_few() { "$HYDRA" spawn new --dry-run --no-agent --after "$FEW_AFTER"; }
after_many() { "$HYDRA" spawn new --dry-run --no-agent --after "$MANY_AFTER"; }
same_calls "spawn --after" "dependencies: $MANY_AFTER" after_few after_many

workflow_files() {
    rm -rf .hydra/workflows
    mkdir -p .hydra/workflows
    n=0
    while [ "$n" -lt "$1" ]; do
        n=$((n + 1))
        printf 'version: 1\nid: flow-%s\nsteps:\n  - id: a\n    kind: spawn\n    idempotent: false\n    args:\n      branch: q\n' "$n" > ".hydra/workflows/flow-$n.yml"
    done
    "$HYDRA" init --trust --no-agent > /dev/null 2>&1
}
workflows() { "$HYDRA" workflow list; }
workflow_files 3
few="$(calls workflows)"
workflow_files 30
many="$(calls workflows)"
assert_equal 30 "$(grep -c '^flow-' "$WORK/out")" "workflow list: it lists every workflow"
holds "workflow list: $few programs for 3, $many for 30" same "$few" "$many"

# Another computer asks which of its commits are here.
have() {
    j=0 commits=""
    while [ "$j" -lt "$1" ]; do
        j=$((j + 1))
        commits="$commits\"$(printf '%040d' "$j")\","
    done
    printf '{"protocol":1,"action":"away","args":{"op":"have","project":"%s","commits":[%s"%s"]}}' \
        "$REPO" "$commits" "$HEAD_COMMIT" > "$WORK/request"
    "$HYDRA_FLEET_BIN" fleet serve < "$WORK/request"
}
REPO="$(git rev-parse --show-toplevel)"
HEAD_COMMIT="$(git rev-parse HEAD)"
have_few() { have 3; }
have_many() { have 30; }
same_calls "commits another computer asks for" "\"have\":\[\"$HEAD_COMMIT\"\]" have_few have_many

# --- work that only computes ---

LOG="$(state_v2_head_dir "$PROJECT" "$(state_v2_find_head_by_branch "$PROJECT" part-1)")/events/events.jsonl"
awk 'BEGIN { for (i = 1; i <= 80000; i++) printf "{\"schema_version\":1,\"sequence\":%d,\"type\":\"%s\",\"payload\":\"0123456789012345678901234567890123456789\"}\n", i, i == 79999 ? "rare" : "common" }' > "$LOG"
filtered="$(ulimit -t 5; "$HYDRA" events filter --head "$(basename "$(dirname "$(dirname "$LOG")")")" --type rare)" || true
assert_equal 1 "$(printf '%s\n' "$filtered" | grep -c '"sequence":79999,')" "events filter: one event among 80,000 is found in little time"

awk 'BEGIN {
    print "version: 1\nid: large\nsteps:"
    for (i = 1; i <= 24000; i++) {
        printf "  - id: a-step-of-many-%d\n    kind: wait\n    idempotent: true\n", i
        if (i > 2) printf "    needs: [a-step-of-many-%d, a-step-of-many-%d]\n", i - 1, i - 2
        print "    args:\n      head: q"
    }
}' > "$WORK/large.yml"
validate() { (ulimit -t 5; "$HYDRA" workflow validate "$WORK/large.yml") > "$WORK/out" 2>&1; }
holds "workflow validate: 24,000 steps are put in order in little time" validate

test_summary

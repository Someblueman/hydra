#!/bin/sh
set -u

SCRIPT_DIR="$(CDPATH='' cd -- "$(dirname "$0")" && pwd)"
ROOT_DIR="$(dirname "$SCRIPT_DIR")"
HYDRA_BIN="$ROOT_DIR/bin/hydra"
# shellcheck disable=SC1091
. "$SCRIPT_DIR/helpers.sh"

test_count=0
pass_count=0
fail_count=0
TEST_ROOT="$(test_mktemp_dir)"
trap 'rm -rf "$TEST_ROOT"' EXIT INT TERM HUP
export HYDRA_HOME="$TEST_ROOT/home"

valid="$TEST_ROOT/valid.yml"
# shellcheck disable=SC2016
sed -n '/^```yaml$/,/^```$/p' "$ROOT_DIR/docs/workflows.md" | sed '1d;$d' > "$valid"

"$HYDRA_BIN" workflow validate "$valid" > "$TEST_ROOT/out" 2>&1
assert_success "$?" "accepts documented schema"
"$HYDRA_BIN" workflow validate "$ROOT_DIR/examples/workflows/local-review.yml" > "$TEST_ROOT/example" 2>&1
assert_success "$?" "shipped no-agent workflow example validates"
"$HYDRA_BIN" workflow show "$valid" > "$TEST_ROOT/show1" 2>&1
"$HYDRA_BIN" workflow show "$valid" > "$TEST_ROOT/show2" 2>&1
cmp -s "$TEST_ROOT/show1" "$TEST_ROOT/show2"
assert_success "$?" "normalized view is deterministic"
"$HYDRA_BIN" workflow dry-run "$valid" > "$TEST_ROOT/dry" 2>&1
assert_success "$?" "dry-run accepts a valid DAG"
grep -q 'NON-IDEMPOTENT BOUNDARY' "$TEST_ROOT/dry"
assert_success "$?" "dry-run explains idempotency boundaries"

list_repo="$TEST_ROOT/list-repo"
mkdir -p "$list_repo/.hydra/workflows"
git -C "$list_repo" init -q
git -C "$list_repo" config user.name Test
git -C "$list_repo" config user.email test@example.com
cp "$valid" "$list_repo/.hydra/workflows/listed.yml"
(cd "$list_repo" && "$HYDRA_BIN" init --no-agent --trust >/dev/null && "$HYDRA_BIN" workflow list) > "$TEST_ROOT/list" 2>&1
assert_success "$?" "workflow list uses a POSIX directory scan"
grep -q '^review-change$' "$TEST_ROOT/list"
assert_success "$?" "workflow list reports repository definitions"

# The named rule refuses the definition: its message, not any other error.
reject() {
    _r_name="$1"
    _r_text="$2"
    _r_message="$3"
    printf '%s\n' "$_r_text" > "$TEST_ROOT/$_r_name.yml"
    "$HYDRA_BIN" workflow validate "$TEST_ROOT/$_r_name.yml" > "$TEST_ROOT/reject" 2>&1
    assert_failure "$?" "rejects $_r_name"
    grep -qF "$TEST_ROOT/$_r_name.yml: $_r_message" "$TEST_ROOT/reject"
    assert_success "$?" "$_r_name error names the definition and the rule"
}

base='version: 1
id: sample
steps:
  - id: first
    kind: wait
    needs: []
    args:
      head: one'
reject unknown_top "$base
extra: no" 'extra: unknown top-level key'
reject unknown_step 'version: 1
id: sample
steps:
  - id: first
    kind: wait
    mystery: no
    args:
      head: one' 'steps[1].mystery: unknown step key'
reject unsupported_yaml 'version: &v 1
id: sample
steps: []' 'line 1: unsupported YAML construct'
reject duplicate_id 'version: 1
id: sample
steps:
  - id: same
    kind: wait
    idempotent: true
    args:
      head: one
  - id: same
    kind: wait
    idempotent: true
    args:
      head: two' 'steps[same].id: duplicate ID'
reject missing_dependency 'version: 1
id: sample
steps:
  - id: first
    kind: wait
    idempotent: true
    needs: [absent]
    args:
      head: one' 'steps[first].needs: missing dependency absent'
reject self_dependency 'version: 1
id: sample
steps:
  - id: first
    kind: wait
    idempotent: true
    needs: [first]
    args:
      head: one' 'steps[first].needs: self-dependency'
reject cycle 'version: 1
id: sample
steps:
  - id: first
    kind: wait
    idempotent: true
    needs: [second]
    args:
      head: one
  - id: second
    kind: wait
    idempotent: true
    needs: [first]
    args:
      head: two' 'steps[first].needs: dependency cycle'
reject invalid_name 'version: 1
id: Bad Name
steps:
  - id: first
    kind: wait
    args:
      head: one' 'id: invalid workflow ID'
reject invalid_bound 'version: 1
id: sample
parallelism: 17
steps:
  - id: first
    kind: wait
    args:
      head: one' 'parallelism: must be an integer from 1 to 16'
reject ambiguous_command 'version: 1
id: sample
steps:
  - id: first
    kind: exec
    idempotent: true
    args:
      head: one
      command: make test
      argv: [make, test]' 'steps[first].args: command and argv are ambiguous'
reject unsupported_kind 'version: 1
id: sample
steps:
  - id: first
    kind: daemon
    args:
      head: one' 'steps[first].kind: unsupported step kind daemon'

retry_base='version: 1
id: retry-policy
steps:
  - id: task
    kind: exec
    idempotent: true
    retry: 2
    args:
      head: one
      argv: [true]'
reject invalid_retry_class "$retry_base
    retry_on: [guess]" 'steps[1].retry_on: unknown failure class guess'
reject invalid_retry_backoff "$retry_base
    retry_backoff: 86401" 'steps[1].retry_backoff: must be an integer from 0 to 86400'
printf '%s\n' "$retry_base
    retry_on: [failure, timeout]
    retry_backoff: 2" > "$TEST_ROOT/retry.yml"
"$HYDRA_BIN" workflow show "$TEST_ROOT/retry.yml" > "$TEST_ROOT/retry-normalized.yml"
"$HYDRA_BIN" workflow validate "$TEST_ROOT/retry-normalized.yml" >/dev/null
assert_success $? "retry policy survives normalized round trip"
grep -q 'retry_on: \[failure,timeout\]' "$TEST_ROOT/retry-normalized.yml"
assert_success $? "normalized definition retains selected classes"

before="$(find "$HYDRA_HOME" -type f -print | LC_ALL=C sort | xargs cksum 2>/dev/null || true)"
"$HYDRA_BIN" workflow dry-run "$valid" >/dev/null
after="$(find "$HYDRA_HOME" -type f -print | LC_ALL=C sort | xargs cksum 2>/dev/null || true)"
assert_equal "$before" "$after" "dry-run does not mutate initialized Hydra state"

printf '\nTests: %s, Passed: %s, Failed: %s\n' "$test_count" "$pass_count" "$fail_count"
[ "$fail_count" -eq 0 ]

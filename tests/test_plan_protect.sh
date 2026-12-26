#!/bin/sh
# Paths the user protects: a plan that changes one of them asks before it can land.
# shellcheck disable=SC2154 # The fixture sets root, worktree and run_dir.
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/plan_gate_fixture.sh"

# Protected paths ask the user only when the work changes one of them.
hydra plan policy --protect 'deploy' >/dev/null
hydra plan policy --protect '*.sql' > "$root/policy.out"
grep -q 'Protected.*: deploy, \*.sql' "$root/policy.out"
assert_success $? 'the policy names the protected paths'
for path in /etc ../up ':(exclude)x' "$(printf 'a\nb')" ''; do
    hydra plan policy --protect "$path" >/dev/null 2>&1
    assert_failure $? "refused as a protected path: $path"
done
env HYDRA_HEAD_ID=head_00000000000000000000 "$HYDRA_BIN" plan policy --unprotect deploy >/dev/null 2>&1
assert_failure $? 'an agent cannot lift the protection'
plan plain > "$root/plan.in"
start_plan < "$root/plan.in"
assert_equal succeeded "$(cat "$run_dir/state")" 'work on other files does not ask'
grep -q '"protected.unchanged"' "$run_dir/events.jsonl"
assert_success $? 'and the run says why'
hydra plan show planner | tr -s ' \n' '  ' | grep -q 'stops to ask you if the work changes deploy, \*.sql'
assert_success $? 'the plan says what is protected'
hydra land plain >/dev/null 2>&1
assert_success $? 'and the work lands'
# The first agent writes a protected file, two steps before the end.
plan guarded | sed 's|{"id": "check"|{"id": "db", "agent": "write db/Orders.SQL x"}, &|' > "$root/plan.in"
start_plan asks < "$root/plan.in"
assert_equal 'The work changes protected files: db/Orders.SQL. Accept these changes?' "$(message protected-paths)" 'a protected file asks the user, whatever its case'
hydra land guarded >/dev/null 2>&1
assert_failure $? 'nothing lands before the answer'
hydra plan decide approve >/dev/null
ended
assert_equal succeeded "$(cat "$run_dir/state")" 'the user accepts the change'
hydra land guarded >/dev/null 2>&1
assert_success $? 'and it lands'
hydra plan policy --unprotect deploy >/dev/null
hydra plan policy --unprotect '*.sql' > "$root/policy.out"
if grep -q Protected "$root/policy.out"; then check=1; else check=0; fi
assert_success "$check" 'the user can lift the protection'
cd "$root" || exit 1
test_summary

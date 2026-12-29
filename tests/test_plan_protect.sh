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
for path in /etc ../up ./db db/./x db//x ':(exclude)x' "$(printf 'a\nb')" ''; do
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
plain_run="$run_dir"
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
# Two checked branches could each land by themselves, past a gate on the other.
hydra plan policy --heads 8 --minutes 600 >/dev/null
# (Only a full plan can say so; this one is the short plan above, extended.)
python3 - "$plain_run/compiled.json" > "$worktree/plan.json" <<'EOF'
import copy, json, sys
plan = json.load(open(sys.argv[1]))["plan"]
steps, data = plan["steps"], plan["data"]["steps"]
for step in [step for step in steps if step["id"] in ("api", "check") or step["kind"] == "spawn"]:
    other = copy.deepcopy(step)
    other["id"] += "-b"
    other["needs"] = [need + "-b" for need in step["needs"]]
    for key in ("branch", "head"):
        if key in other["args"]:
            other["args"][key] += "-b"
    other["writes"] = [write.replace("plain", "plain-b") for write in step["writes"]]
    steps.append(other)
    if step["id"] in data:
        data[other["id"]] = copy.deepcopy(data[step["id"]])
        for value in data[other["id"]].get("inputs", {}).values():
            value["step"] += "-b"
for key in ("deliverables", "checks", "requirements"):
    for item in copy.deepcopy(plan[key]):
        for name in ("id", "step", "deliverable", "check"):
            if name in item:
                item[name] += "-b"
        plan[key].append(item)
plan["steps"] = [step for step in steps if "protect" not in step["args"]]
for step in plan["steps"]:
    step["needs"] = [need for need in step["needs"] if need in [other["id"] for other in plan["steps"]]]
plan["envelope"]["max_heads"] *= 2
plan["envelope"]["timeout_seconds"] *= 2
plan["envelope"]["writes"] += ["plain-b:*"]
json.dump(plan, sys.stdout)
EOF
publish > "$root/publish.out" 2>&1
assert_failure $? 'with protected paths a plan needs one result branch'
grep -q 'one result branch' "$root/publish.out"
assert_success $? 'and says so'
GIT_LITERAL_PATHSPECS=1
export GIT_LITERAL_PATHSPECS
# Other text than the plan before: where names ignore case, this is its file.
plan literal | sed 's|{"id": "check"|{"id": "db", "agent": "write db/orders.sql y"}, &|' > "$root/plan.in"
start_plan asks < "$root/plan.in"
assert_success $? "the user's Git settings do not lift the protection"
unset GIT_LITERAL_PATHSPECS
hydra plan decide reject >/dev/null 2>&1
ended
hydra plan policy --unprotect deploy >/dev/null
hydra plan policy --unprotect '*.sql' > "$root/policy.out"
if grep -q Protected "$root/policy.out"; then check=1; else check=0; fi
assert_success "$check" 'the user can lift the protection'
cd "$root" || exit 1
test_summary

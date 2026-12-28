#!/bin/sh
# Authoritative state-v2 query and mutation tests.

test_root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
repo="$test_root/repo"
HYDRA_HOME="$test_root/home"
HYDRA_STATE_V2_ROOT="$HYDRA_HOME/state/v2"
HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
export HYDRA_HOME HYDRA_STATE_V2_ROOT

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"
# shellcheck source=state_fixture.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/state_fixture.sh"

cleanup() {
    cd / 2>/dev/null || true
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

mkdir -p "$repo"
test_git_repo "$repo"
state_verify() { "$HYDRA_BIN" state verify >/dev/null; }
git -C "$repo" commit --allow-empty -qm init
cd "$repo" || exit 1
project_id="$(hydra_ensure_project_id)"

echo "Running authoritative state tests..."
echo "===================================="

state_v2_create_head "$project_id" feature-one session-one claude backend 100 dep-a 7 "$repo" >/dev/null
assert_success $? "head record is created"
state_v2_create_head "$project_id" feature-two session-two aider - 200 - - "$repo" \
    "" "" "" "" "" "" "" observed-exit-zero >/dev/null
assert_success $? "second head record is created"
head_two="$(state_v2_find_head_by_branch "$project_id" feature-two)"
assert_equal observed-exit-zero \
    "$(sed -n '1p' "$(state_v2_head_dir "$project_id" "$head_two")/completion-policy")" \
    "head creation commits the requested completion policy"

head_one="$(state_v2_find_head_by_branch "$project_id" feature-one)"
project_heads="$HYDRA_STATE_V2_ROOT/projects/$project_id/heads"
listed() { "$HYDRA_BIN" list --no-pr-status --json | grep -o '"branch": "[^"]*"' | cut -d'"' -f4 | sort | tr '\n' ' '; }
assert_equal "feature-one feature-two " "$(listed)" "active records are listed"
assert_equal "Group for 'feature-one': backend" "$("$HYDRA_BIN" group feature-one)" "group lookup uses durable state"
"$HYDRA_BIN" group feature-two frontend >/dev/null
assert_success $? "group mutation succeeds"
assert_equal frontend "$(cat "$project_heads/$head_two/group")" "group mutation persists"
assert_contains "$("$HYDRA_BIN" group status frontend)" "Summary: 1 total" "group filtering is exact"

state_v2_write_scalar "$project_heads/$head_one/desired-state" stopped
assert_equal "feature-two " "$(listed)" "stopped records are excluded"

acquire_lock "state_${project_id}" "test contention" 1
HYDRA_LOCK_RETRIES=1 "$HYDRA_BIN" group feature-two blocked >/dev/null 2>&1
assert_failure $? "mutation fails closed during state-lock contention"
assert_equal frontend "$(cat "$project_heads/$head_two/group")" "failed mutation preserves durable state"
release_lock "state_${project_id}"

state_verify
assert_success $? "mutated state remains valid"

head_two_dir="$(state_v2_head_dir "$project_id" "$head_two")"
mv "$head_two_dir/group" "$head_two_dir/group.missing"
state_verify >/dev/null 2>&1
assert_failure $? "verification rejects a missing required scalar"
mv "$head_two_dir/group.missing" "$head_two_dir/group"
printf 'declared\n' > "$head_two_dir/completion-policy"
state_verify >/dev/null 2>&1
assert_failure $? "verification rejects an unsupported completion policy"
printf 'observed-exit-zero\n' > "$head_two_dir/completion-policy"
state_verify
assert_success $? "repaired required state verifies"

# Two heads of one project on one branch: each is reported, by branch and
# project. A branch that only begins like another is not a duplicate.
head_one_dir="$(state_v2_head_dir "$project_id" "$head_one")"
project_dir="$(state_v2_project_dir "$project_id")"
printf 'feature-two\n' > "$head_one_dir/branch"
duplicate_output="$(state_verify 2>&1)"
assert_failure $? "verification rejects two heads on one branch"
duplicate_line="state v2: duplicate branch identity 'feature-two' in $project_dir"
assert_equal "$duplicate_line
$duplicate_line" "$duplicate_output" "verification names the shared branch and its project once per head"
third_head="$(state_v2_create_head "$project_id" feature-three session-three - - 300 - - "$repo")"
assert_equal "$duplicate_line
$duplicate_line" "$(state_verify 2>&1)" "a head on its own branch is not reported with the shared one"
printf 'feature-tw\n' > "$head_one_dir/branch"
state_verify
assert_success $? "a branch that begins like another is not a duplicate"
rm "$head_one_dir/branch" "$(state_v2_head_dir "$project_id" "$third_head")/branch"
assert_equal 2 "$(state_verify 2>&1 | grep -c "^state v2: duplicate branch identity '' in $project_dir\$")" \
    "heads without a branch record are reported as sharing the empty branch"
printf 'feature-one\n' > "$head_one_dir/branch"
printf 'feature-three\n' > "$(state_v2_head_dir "$project_id" "$third_head")/branch"
state_verify
assert_success $? "distinct branches verify again"

test_summary

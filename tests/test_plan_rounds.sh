#!/bin/sh
# Rounds of a review in a short plan: rejected work goes back to its author a
# limited number of times, and steps that are not needed are skipped.
# shellcheck disable=SC2154 # The fixture sets root, worktree and run_dir.
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/plan_gate_fixture.sh"

hydra plan policy --allow-tool profile:second >/dev/null
# reviewed <worker> <rounds or nothing>
reviewed() {
    plan "$1" ", {\"id\": \"review\", \"review\": \"Is api.txt sound?\", \"profile\": \"second\"${2:+, \"rounds\": $2}}" |
        sed 's/{"id": "api", /&"profile": "codex", /' > "$root/plan.in"
}
attempt() { printf '%s/steps/%s/attempt-1' "$run_dir" "$1"; }
skipped() { [ -f "$(attempt "$1")/skipped" ]; }
# The reviewer rejects until the file says what the variable names.
wants() {
    cat > "$root/review" <<EOF
grep -qx '$1' api.txt && { echo fine; echo 'VERDICT: APPROVE'; exit; }
echo 'write api.txt $2'
echo 'VERDICT: REJECT'
EOF
}

# Approved at once: the round is skipped, and says so.
wants first second
reviewed first
start_plan < "$root/plan.in"
assert_equal succeeded "$(cat "$run_dir/state")" 'work approved at once lands without a round'
for step in review-fix check-2 review-2; do
    skipped "$step"
    assert_success $? "step $step is skipped"
done
assert_equal 1 "$(git rev-list --count HEAD..first)" 'a skipped fix commits nothing'
hydra plan show planner > "$root/show.out"
tr -s ' \n' '  ' < "$root/show.out" | grep -q 'Only if review rejects the work: The codex agent works on first'
assert_success $? 'the plan shows the round before it runs'
hydra plan review "$run" > "$root/review.out"
grep -q 'review-fix .* skipped ' "$root/review.out" && grep -q 'not needed: the review review approved' "$root/review.out" &&
    grep -q 'not needed: step check passed on this commit' "$root/review.out"
assert_success $? 'the result says what was skipped and why'
hydra land first >/dev/null 2>&1
assert_success $? 'the work lands'

# Rejected once: the author gets the findings, and the checks and review run again.
wants better better
reviewed second
# Two checks that do not wait for each other.
sed -i.bak -e 's/{"id": "review"/{"id": "lint", "run": ["make", "check"], "needs": ["api"]}, &/' \
    -e 's/"profile": "second"/&, "needs": ["check", "lint"]/' \
    -e 's/"check": "check"}/&, {"criterion": "lint passes", "check": "lint"}/' "$root/plan.in"
start_plan < "$root/plan.in"
assert_equal succeeded "$(cat "$run_dir/state")" 'work that the author fixes needs no answer from the user'
assert_equal better "$(git show second:api.txt)" 'the author got the findings'
commit="$(git rev-parse second)"
assert_equal "$commit" "$(cat "$(attempt check-2)/head-commit")" 'the check runs again on the fix'
if skipped check-2; then check=1; else check=0; fi
assert_success "$check" 'and is not skipped'
grep -q "\"commit\":\"$commit\",\"subject\":\"review-fix\",\"verdict\":\"approve\"" "$(attempt review-2)/artifacts/verdict"
assert_success $? 'the second review approves the fix'
grep -q 'An earlier review of this work follows' "$root/prompt" && grep -qx 'write api.txt better' "$root/prompt"
assert_success $? 'and saw the first findings'
hydra land second >/dev/null 2>&1
assert_success $? 'the fixed work lands'
if [ -d "$(attempt lint-2)" ] && ! skipped lint-2; then check=0; else check=1; fi
assert_success "$check" 'both checks ran again'

# A schema 1 plan may name the input that holds a step's prompt.
mkdir -p "$root/named/inputs"
printf 'profile_args\tfix\t-\tinstructions\tsummary\n' > "$root/named/graph.tsv"
echo 'fix it' > "$root/named/inputs/instructions"
echo 'it is bad' > "$root/named/inputs/review"
# shellcheck source=/dev/null
(. "$REPO/lib/locks.sh" && . "$REPO/lib/workflow_plan.sh" && workflow_plan_fix_start "$root/named" fix "$root/named")
assert_equal 'fix it||The review:|it is bad||' "$(tr '\n' '|' < "$root/named/fix-prompt")" 'a fix starts from the prompt the plan names'

# The cap: after the last round the user is asked. Two rounds take more time
# than the policy allows by default.
reviewed capped 2
cp "$root/plan.in" "$worktree/plan.json"
publish > "$root/publish.out" 2>&1 || :
grep -q 'fewer rounds' "$root/publish.out"
assert_success $? 'the agent hears that its rounds do not fit the time'
hydra plan policy --minutes 240 >/dev/null
wants never worse
reviewed capped 2
start_plan asks < "$root/plan.in"
assert_equal "second (model unknown) rejects commit $(git rev-parse capped | cut -c 1-12): write api.txt worse | Accept the work anyway?" "$(message review-verdict)" 'work rejected in every round asks the user'
if skipped review-3 || [ -e "$run_dir/steps/review-4" ]; then check=1; else check=0; fi
assert_success "$check" 'after exactly two rounds'
hydra plan status "$run" | grep -q '  write api.txt worse'
assert_success $? 'with the last review'
hydra plan decide reject >/dev/null; ended

# A fix that breaks the check stops the run.
printf 'check:\n\t! grep -q bad api.txt\n' > Makefile
git -c commit.gpgSign=false commit -qam 'stricter check'
git -C "$worktree" merge -q --ff-only "$(git rev-parse HEAD)" 2>/dev/null
wants never bad
reviewed broken
start_plan < "$root/plan.in"
assert_equal failed "$(cat "$run_dir/state")" 'a fix that fails the check does not land'
assert_equal 'succeeded failed' "$(cat "$run_dir/steps/check/state") $(cat "$run_dir/steps/check-2/state")" 'it is the repeated check that stops it'

# The user sets the cap for every plan.
hydra plan policy --rounds 0 > "$root/policy.out"
grep -q 'Rejected work: you are asked at once' "$root/policy.out"
assert_success $? 'the policy says how often work goes back'
hydra plan policy --rounds 6 >/dev/null 2>&1
assert_failure $? 'five rounds are the most'
env HYDRA_HEAD_ID=head_00000000000000000000 "$HYDRA_BIN" plan policy --rounds 5 >/dev/null 2>&1
assert_failure $? 'an agent cannot change the cap'
reviewed asked
start_plan asks < "$root/plan.in"
if [ -e "$run_dir/steps/review-fix" ]; then check=1; else check=0; fi
assert_success "$check" 'without rounds the user is asked at once'
hydra plan decide reject >/dev/null; ended
cd "$root" || exit 1
test_summary

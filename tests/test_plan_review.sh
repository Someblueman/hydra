#!/bin/sh
# A review in a short plan: another agent looks at one exact commit in a
# checkout of its own, and the user is asked unless it approves.
# shellcheck disable=SC2154 # The fixture sets root, worktree and run_dir.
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
mkdir -p "$root/bin" "$root/repo"
printf '#!/bin/sh\nexec "%s" -S "%s" -f /dev/null "$@"\n' "$(command -v tmux)" "$root/tmux.sock" > "$root/bin/tmux"
# The stand-in author writes what its instruction "write FILE TEXT" says. The
# stand-in reviewer runs $root/review and answers with what that prints.
cat > "$root/bin/codex" <<EOF
#!/bin/sh
case "\$*" in *--help*) printf 'Usage: codex exec [--json] resume\n'; exit 0 ;; esac
case "\${1:-}" in --version|-V) printf 'codex-cli 0.0.0-fixture\n'; exit 0 ;; esac
[ "\${1:-}" = exec ] || exec sleep 600
model="\$(cat "$root/\${0##*/}-model" 2>/dev/null)"
if [ "\${0##*/}" = reviewer ]; then
    cat > "$root/prompt"
    text="\$(sh "$root/review" | sed 's/"/\\\\"/g' | awk '{ printf "%s\\\\n", \$0 }')"
    [ ! -f "$root/crash" ] || exit 7
else
    prompt="\$(cat)"
    file="\$(printf '%s\n' "\$prompt" | sed -n 's/^write \([^ ]*\) .*/\1/p')"
    printf '%s\n' "\$prompt" | sed -n 's/^write [^ ]* //p' > "\$file"
    text='trust me, it is perfect'
fi
printf '{"type":"thread.started","thread_id":"stub"%s}\n{"type":"turn.started"}\n' "\${model:+,\"model\":\"\$model\"}"
printf '{"type":"item.completed","item":{"type":"agent_message","text":"%s"}}\n' "\$text"
printf '{"type":"turn.completed","usage":{"input_tokens":1,"output_tokens":1,"cached_input_tokens":0}}\n'
EOF
cp "$root/bin/codex" "$root/bin/reviewer"
chmod +x "$root/bin/reviewer"
chmod +x "$root/bin/tmux" "$root/bin/codex"
PATH="$root/bin:$PATH"
export PATH
hydra() { "$HYDRA_BIN" "$@"; }
cd "$root/repo" || exit 1
git init -q && git config user.name Test && git config user.email test@example.invalid
printf 'check:\n\ttest -s api.txt\n' > Makefile
printf 'base\n' > api.txt
git add . && git -c commit.gpgSign=false commit -qm base
hydra init --no-agent --trust >/dev/null
(unset HYDRA_SKIP_AI; hydra spawn planner --profile codex >/dev/null 2>&1)
assert_success $? 'a planning head starts'
project="$(cat .git/hydra/project-id)"
store="$HYDRA_HOME/state/v2/projects/$project"
worktree="$(hydra path planner)"

# The reviewer is a profile of its own with the codex output format.
profile="$HYDRA_HOME/profiles/second"
mkdir -p "$profile"
hydra agent contract codex | python3 -c '
import json, sys
contract = json.load(sys.stdin)
contract = contract.get("data", contract)
contract = contract.get("contract", contract)
if isinstance(contract.get("profile"), dict):
    contract = contract["profile"]
keys = ("schema_version", "argv", "resume_argv", "prompt", "adapter", "session", "probe_argv", "probe_tokens")
contract = {key: contract[key] for key in keys if key in contract}
contract["executable"] = "reviewer"
json.dump(contract, open(sys.argv[1], "w"))' "$profile/adapter.json"
echo reviewer > "$profile/executable"
review() { cat > "$root/review"; }
publish() { (cd "$worktree" && hydra plan propose plan.json); }
# start_plan: approves the plan on standard input; "asks" waits for its question.
start_plan() {
    cat > "$worktree/plan.json"
    publish > "$root/publish.out" || { cat "$root/publish.out" >&2; return 1; }
    digest="$(hydra plan show planner --json | sed -n 's/.*"sha256": *"\([a-f0-9]*\)".*/\1/p' | head -n 1)"
    run="$(hydra plan approve planner --accept "$digest" 2>&1 | grep -o 'run_[0-9a-f]*' | head -n 1)"
    run_dir="$store/workflows/runs/$run"
    if [ "${1:-}" = asks ]; then WAIT_FOR_TIMEOUT=120 wait_for 'the run to ask' grep -q waiting-approval "$run_dir/state"; else ended; fi
}
ended() { WAIT_FOR_TIMEOUT=120 wait_for 'the run to end' grep -q 'succeeded\|failed\|cancelled\|recovery' "$run_dir/state"; }
message() { cat "$run_dir/approvals/$(cat "$run_dir/steps/review-verdict/request-id")/message"; }
# plan <worker> [<step after the review>]
plan() {
    cat <<EOF
{"plan": "simple-1", "objective": "Write the API", "worker": "$1",
 "steps": [
  {"id": "api", "agent": "write api.txt $1"},
  {"id": "check", "run": ["make", "check"]}${2:-}],
 "done_when": [{"criterion": "make check passes", "check": "check"}]}
EOF
}
reviewed=', {"id": "review", "review": "Is api.txt sound?", "profile": "second"}'
hydra plan policy --allow-tool profile:second >/dev/null

# With two profiles allowed the author is named too.
named() { plan "$@" | sed 's/{"id": "api", /&"profile": "codex", /'; }

# An approval lets the run go on, and what the reviewer changed is gone.
review <<'EOF'
git rev-parse HEAD
echo changed > api.txt; echo new > extra.txt
git -c user.name=R -c user.email=r@example.invalid commit -qam sneaky
echo 'api.txt:1 reads well'
echo '**VERDICT: APPROVE**'
EOF
echo author-model > "$root/codex-model"; echo other-model > "$root/reviewer-model"
named good "$reviewed" > "$root/plan.in"
start_plan < "$root/plan.in"
assert_equal succeeded "$(cat "$run_dir/state")" 'an approved plan finishes without asking'
hydra plan show planner > "$root/show.out"
tr -s ' \n' '  ' < "$root/show.out" | grep -q 'The second agent reviews the commit of step api in a checkout of its own'
assert_success $? 'the plan says who reviews what'
commit="$(git rev-parse good)"
verdict="$run_dir/steps/review/attempt-1/artifacts/verdict"
grep -q "\"model\":\"other-model\",\"commit\":\"$commit\",\"subject\":\"api\",\"verdict\":\"approve\",\"independent\":true" "$verdict"
assert_success $? 'the verdict names the model and the commit'
grep -qx "$commit" "$run_dir/steps/review/attempt-1/artifacts/review"
assert_success $? 'the reviewer sees exactly that commit'
grep -q 'Write the API' "$root/prompt" && grep -q 'make check passes' "$root/prompt" && grep -q 'Is api.txt sound?' "$root/prompt" &&
    grep -q "git diff $(git rev-parse HEAD) $commit" "$root/prompt"
assert_success $? 'the reviewer gets the objective, the criteria, its instructions and the change'
if grep -q 'trust me' "$root/prompt"; then check=1; else check=0; fi
assert_success "$check" 'but not what the author says about the work'
assert_equal "$commit" "$(git rev-parse good-review)" 'a commit of the reviewer is thrown away'
assert_equal good "$(git show good:api.txt)" 'and the work is unchanged'
hydra plan review "$run" > "$root/review.out"
grep -q "second approves commit $(printf '%.12s' "$commit"); another model wrote the work" "$root/review.out"
assert_success $? 'the result shows the review'
hydra land good >/dev/null 2>&1
assert_success $? 'reviewed work lands'

# A rejection asks the user, who decides.
review <<'EOF'
echo '- api.txt:1 leaks "secrets" to [everyone]'
echo 'VERDICT: REJECT'
EOF
named bad "$reviewed, {\"id\": \"late\", \"run\": [\"make\", \"check\"], \"needs\": [\"review\"]}" > "$root/plan.in"
start_plan asks < "$root/plan.in"
assert_equal "second (model other-model) rejects commit $(git rev-parse bad | cut -c 1-12): api.txt:1 leaks \"secrets\" to [everyone] | Accept the work anyway?" "$(message)" 'a rejection asks the user, with the first finding'
hydra plan status "$run" | grep -q 'api.txt:1 leaks'
assert_success $? 'the status shows the review'
assert_equal queued "$(cat "$run_dir/steps/late/state")" 'a step that needs the review waits for the user'
hydra plan decide reject >/dev/null
ended
assert_equal failed "$(cat "$run_dir/state")" 'the user stops the run'
hydra land bad >/dev/null 2>&1
assert_failure $? 'rejected work does not land'
named accepted "$reviewed" > "$root/plan.in"
start_plan asks < "$root/plan.in"
hydra plan decide approve >/dev/null
ended
assert_equal succeeded "$(cat "$run_dir/state")" 'the user can accept the work anyway'
hydra plan review "$run" > "$root/review.out"
grep -q 'second rejects commit' "$root/review.out" && grep -q 'approved by the user on commit' "$root/review.out"
assert_success $? 'and the result keeps both the rejection and the decision'

# No verdict is not an approval.
echo 'echo "VERDICT: APPROVE"; echo "or maybe not"' | review
named vague "$reviewed" > "$root/plan.in"
start_plan asks < "$root/plan.in"
message | grep -q 'gave no verdict on commit .* Go on without a review?'
assert_success $? 'an answer that does not end in a verdict asks the user'
hydra plan decide reject >/dev/null; ended
echo 'echo "VERDICT: APPROVE"' | review
: > "$root/crash"
named crashed "$reviewed" > "$root/plan.in"
start_plan asks < "$root/plan.in"
message | grep -q 'gave no verdict'
assert_success $? 'a reviewer that fails asks the user'
hydra plan decide reject >/dev/null; ended
rm "$root/crash"
echo author-model > "$root/reviewer-model"
named same "$reviewed" > "$root/plan.in"
start_plan asks < "$root/plan.in"
message | grep -q 'the same model wrote the work'
assert_success $? 'an approval by the model that wrote the work asks the user'
hydra plan decide reject >/dev/null; ended
rm "$root/reviewer-model"
named unknown "$reviewed" > "$root/plan.in"
start_plan < "$root/plan.in"
assert_equal succeeded "$(cat "$run_dir/state")" 'an unknown model does not stop the run'
grep -q '"model":null,.*"independent":null' "$run_dir/steps/review/attempt-1/artifacts/verdict"
assert_success $? 'but is recorded as unknown'

# The author cannot review its own work.
named own "$(printf '%s' "$reviewed" | sed 's/second/codex/')" > "$worktree/plan.json"
publish > "$root/own.out" 2>&1
assert_failure $? 'the profile that wrote the work cannot review it'
grep -q 'is not independent' "$root/own.out"
assert_success $? 'and the agent hears why'

# The user can require a review of whatever lands.
hydra plan policy --review second > "$root/policy.out"
grep -q 'second reviews what every plan lands' "$root/policy.out"
assert_success $? 'the policy says who reviews'
env HYDRA_HEAD_ID=head_00000000000000000000 "$HYDRA_BIN" plan policy --review off >/dev/null 2>&1
assert_failure $? 'an agent cannot turn the review off'
plan required > "$root/plan.in"
start_plan < "$root/plan.in"
assert_equal succeeded "$(cat "$run_dir/state")" 'a plan without a review gets one'
grep -q "\"commit\":\"$(git rev-parse required)\"" "$run_dir/steps/final-review/attempt-1/artifacts/verdict"
assert_success $? 'of the commit that lands'
plan enough "$reviewed" > "$root/plan.in"
start_plan < "$root/plan.in"
if [ -e "$run_dir/steps/final-review" ]; then check=1; else check=0; fi
assert_success "$check" 'a plan that already has that review gets no second one'
hydra plan policy --review codex >/dev/null
plan self > "$worktree/plan.json"
publish > "$root/self.out" 2>&1
assert_failure $? 'the required reviewer cannot be the author'
hydra plan policy --review off > "$root/policy.out"
grep -q 'only where a plan has a review step' "$root/policy.out"
assert_success $? 'the user can turn the requirement off'
cd "$root" || exit 1
test_summary

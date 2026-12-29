#!/bin/sh
# A question for the user in a short plan: the run stops there, only the user
# answers, the answer is about one commit, and the run goes on by itself.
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
# A stand-in agent: an instruction "write FILE TEXT" writes that file. "hold"
# makes it wait until the test lets go; "answer" makes it try to answer the
# question that is open.
cat > "$root/bin/codex" <<EOF
#!/bin/sh
case "\$*" in *--help*) printf 'Usage: codex exec [--json] resume\n'; exit 0 ;; esac
case "\${1:-}" in --version|-V) printf 'codex-cli 0.0.0-fixture\n'; exit 0 ;; esac
[ "\${1:-}" = exec ] || exec sleep 600
prompt="\$(cat)"
file="\$(printf '%s\n' "\$prompt" | sed -n 's/^write \([^ ]*\) .*/\1/p')"
printf '%s\n' "\$prompt" | sed -n 's/^write [^ ]* //p' > "\$file"
if printf '%s\n' "\$prompt" | grep -q '^hold'; then
    tries=0
    while [ ! -f "$root/go" ]; do
        tries=\$((tries + 1)); [ "\$tries" -lt 600 ] || exit 1
        sleep 0.1
    done
fi
if printf '%s\n' "\$prompt" | grep -q '^answer'; then
    "$HYDRA_BIN" plan decide approve > "$root/agent-answer" 2>&1
    echo "\$?" > "$root/agent-status"
    env HYDRA_HEAD_ID= HYDRA_INSTANCE_ID= "$HYDRA_BIN" plan policy --steps 9 >/dev/null 2>&1 && : > "$root/agent-policy"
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
printf 'check:\n\ttest -s api.txt\n' > Makefile
printf 'base\n' > api.txt
git add . && git -c commit.gpgSign=false commit -qm base
hydra init --no-agent --trust >/dev/null
(unset HYDRA_SKIP_AI; hydra spawn planner --profile codex >/dev/null 2>&1)
assert_success $? 'a planning head starts'
project="$(cat .git/hydra/project-id)"
store="$HYDRA_HOME/state/v2/projects/$project"
worktree="$(hydra path planner)"

publish() { (cd "$worktree" && hydra plan propose plan.json); }
# start_plan: approves the plan on standard input and waits for its question.
start_plan() {
    cat > "$worktree/plan.json"
    publish > "$root/publish.out" || { cat "$root/publish.out" >&2; return 1; }
    digest="$(hydra plan show planner --json | sed -n 's/.*"sha256": *"\([a-f0-9]*\)".*/\1/p' | head -n 1)"
    run="$(hydra plan approve planner --accept "$digest" 2>&1 | grep -o 'run_[0-9a-f]*' | head -n 1)"
    run_dir="$store/workflows/runs/$run"
    test_with WAIT_FOR_TIMEOUT=120 wait_for 'the question' test -f "$run_dir/steps/look/request-id"
    [ "${1:-}" = running ] || test_with WAIT_FOR_TIMEOUT=60 wait_for 'the run to wait' grep -q waiting-approval "$run_dir/state"
}
ended() { test_with WAIT_FOR_TIMEOUT=120 wait_for 'the run to end' grep -q 'succeeded\|failed\|cancelled\|recovery' "$run_dir/state"; }
request() { cat "$run_dir/steps/look/request-id"; }

start_plan <<'EOF'
{"plan": "simple-1", "objective": "Ask first", "worker": "ask",
 "steps": [
  {"id": "api", "agent": "write api.txt first"},
  {"id": "early", "run": ["make", "check"]},
  {"id": "look", "human": "Is \"api.txt\" [the café one]: right & ready? #1"},
  {"id": "again", "agent": "write api.txt second"},
  {"id": "check", "run": ["make", "check"], "needs": ["again", "look"]}],
 "done_when": [{"criterion": "make check passes", "check": "check"}]}
EOF
question='Is "api.txt" [the café one]: right & ready? #1'
hydra plan show planner > "$root/show.out"
tr -s ' \n' '  ' < "$root/show.out" | grep -qF "Hydra stops here and asks you about ask: $question"
assert_success $? 'the plan says where it stops and what it asks'
first="$(git rev-parse ask)"
assert_equal "$question" "$(cat "$run_dir/approvals/$(request)/message")" 'the run asks the exact question'
hydra plan status "$run" > "$root/status.out"
grep -qF "$question" "$root/status.out" && grep -q "commit $(printf '%.12s' "$first") on ask" "$root/status.out"
assert_success $? 'the status shows the question and the commit it is about'
grep -q "hydra plan decide approve|reject $run --step look" "$root/status.out"
assert_success $? 'and how to answer'
question_lock="$HYDRA_HOME/locks/workflow_approval_${run}_look.lock"
mkdir "$question_lock" && printf '%s\n' "$$" > "$question_lock/pid" && uname -n > "$question_lock/host"
HYDRA_LOCK_RETRIES=1 "$BUILD_DIR/hydra-fleet" workflow-approval take-up "$run_dir"
assert_success $? 'a run that looks at a question while it is being answered goes on'
rm -r "$question_lock"
assert_equal "$question" "$(hydra workflow attention-data | grep approval_pending | awk -F '\t' '{print $NF}' | head -n 1)" 'Inbox gets the question'
hydra workflow attention-data > "$root/attention"
"$HYDRA_TUI_BIN" --headless-fixture "$REPO/tests/fixtures/tui/native-v2.tsv" --attention-fixture "$root/attention" --size 140x40 --view inbox > "$root/inbox"
grep -q 'It asks: Is "api.txt"' "$root/inbox"
assert_success $? 'and shows it'

# Only the user answers.
for command in "plan decide approve $run" "workflow decide $run $(request) approve"; do
    # shellcheck disable=SC2086 # A command and its arguments.
    env HYDRA_HEAD_ID=head_00000000000000000000 "$HYDRA_BIN" $command > "$root/agent.out" 2>&1
    assert_failure $? "refused inside an agent's head: hydra ${command%% run_*}"
    grep -q "refusing to answer a run's question from inside an agent's head" "$root/agent.out"
    assert_success $? 'and it says why'
done
if [ -e "$run_dir/approvals/$(request)/decision" ]; then check=1; else check=0; fi
assert_success "$check" 'a refused answer records nothing'
hydra plan decide approve "$run" --step nothing >/dev/null 2>&1
assert_failure $? 'a step that asks nothing cannot be answered'

# Changed code is asked about again.
old="$(request)"
work="$(hydra path ask)"
printf 'moved\n' > "$work/api.txt"
git -C "$work" -c commit.gpgSign=false commit -qam moved
moved="$(git rev-parse ask)"
hydra plan decide approve "$run" > "$root/stale.out" 2>&1
assert_failure $? 'an answer about code that changed is refused'
grep -q 'code changed' "$root/stale.out"
assert_success $? 'and it says why'
new_question() { [ "$(request)" != "$old" ] && grep -q waiting-approval "$run_dir/state"; }
test_with WAIT_FOR_TIMEOUT=60 wait_for 'a new question' new_question
assert_equal "$moved" "$(cat "$run_dir/approvals/$(request)/commit")" 'the step asks again about the new commit'

# A long wait does not use up the time of the plan.
now="$(date +%s)"
echo $((now - 100000)) > "$run_dir/plan-deadline"
echo $((now - 200000)) > "$run_dir/waiting-since"
hydra plan decide approve "$run" > "$root/approve.out"
assert_success $? 'the user approves'
grep -q "Approved step look on commit $(printf '%.12s' "$moved")" "$root/approve.out"
assert_success $? 'the answer names the commit'
ended
assert_equal succeeded "$(cat "$run_dir/state")" 'the run goes on by itself, and a wait past its time limit does not end it'
hydra plan review "$run" > "$root/review.out"
grep -qF "asked: $question" "$root/review.out" && grep -q "approved by the user on commit $(printf '%.12s' "$moved")" "$root/review.out"
assert_success $? 'the review shows the question and the answer'
main="$(git rev-parse HEAD)"
target_lock="$HYDRA_HOME/locks/integration_target_$project.lock"
mkdir "$target_lock" && printf '%s\n' "$$" > "$target_lock/pid" && uname -n > "$target_lock/host"
test_with HYDRA_LOCK_RETRIES=1 hydra land ask > "$root/land.out" 2>&1
assert_failure $? 'a landing waits for another one'
grep -q "another landing.*process $$" "$root/land.out"
assert_success $? 'and says who holds it up'
rm -r "$target_lock"
: > .git/index.lock
hydra land ask > "$root/land.out" 2>&1
assert_failure $? 'a merge that git refuses does not land'
grep -q 'could not merge ask' "$root/land.out" && ! grep -q 'conflicts with' "$root/land.out"
assert_success $? 'and is not called a conflict'
rm .git/index.lock
if [ "$main" = "$(git rev-parse HEAD)" ] && [ ! -e .git/MERGE_HEAD ]; then check=0; else check=1; fi
assert_success "$check" 'neither changed the checkout'
git rev-parse ask > .git/MERGE_HEAD
hydra land ask > "$root/land.out" 2>&1
assert_failure $? 'nor is a merge of the user undone for it'
grep -q 'is not finished' "$root/land.out" && rm .git/MERGE_HEAD
assert_success $? 'which the refusal names'
# Git before 2.38 does not know merge-tree --write-tree.
cat > "$root/bin/git" <<EOF
#!/bin/sh
case " \$* " in *" merge-tree --write-tree "*) exit 129 ;; esac
exec "$(command -v git)" "\$@"
EOF
chmod +x "$root/bin/git"
hydra land ask --dry-run > "$root/dry.out" 2>&1
assert_success $? 'a dry run with an older git predicts no conflict'
rm "$root/bin/git"
hydra land ask --keep-head > "$root/land.out" 2>&1
assert_success $? 'the checked work lands'
landed="$(cat "$run_dir/landed")" main="$(git rev-parse HEAD)"
git -c commit.gpgSign=false commit -q --allow-empty -m later
hydra land ask > "$root/land.out" 2>&1
assert_success $? 'landing it again is no error'
grep -q '^ask is already merged' "$root/land.out" && ! grep -q '^Landed' "$root/land.out"
assert_success $? 'but says that nothing was merged'
assert_equal "$main $landed" "$(git rev-parse HEAD^) $(cat "$run_dir/landed")" 'and keeps the record of the landing'
hydra plan decide approve "$run" >/dev/null 2>&1
assert_failure $? 'a finished run asks nothing'

# A rejection ends the run.
start_plan <<'EOF'
{"plan": "simple-1", "objective": "Refuse", "worker": "refuse",
 "steps": [
  {"id": "api", "agent": "write api.txt refused"},
  {"id": "check", "run": ["make", "check"]},
  {"id": "look", "human": "Land this?"}],
 "done_when": [{"criterion": "make check passes", "check": "check"}]}
EOF
hydra plan decide reject >/dev/null
assert_success $? 'the user rejects the latest run'
ended
assert_equal failed "$(cat "$run_dir/state")" 'a rejected run fails'
hydra land refuse >/dev/null 2>&1
assert_failure $? 'and its work does not land, although its checks passed'

# An answer while other steps still run, one of them an agent that tries to
# answer for the user.
start_plan running <<'EOF'
{"plan": "simple-1", "objective": "Side by side", "worker": "side",
 "steps": [
  {"id": "api", "branch": "side-api", "agent": "write api.txt side"},
  {"id": "ui", "branch": "side-ui", "agent": "hold\nwrite ui.txt side"},
  {"id": "look", "branch": "side-api", "human": "Is the API right?"},
  {"id": "talk", "branch": "side-ui", "agent": "answer\nwrite talk.txt side"},
  {"id": "combine", "merge": ["api", "talk"], "needs": ["look", "talk"]},
  {"id": "check", "run": ["make", "check"]}],
 "done_when": [{"criterion": "make check passes", "check": "check"}]}
EOF
assert_equal running "$(cat "$run_dir/state")" 'other steps run on while the question is open'
: > "$root/go"
test_with WAIT_FOR_TIMEOUT=60 wait_for 'the agent to try' test -s "$root/agent-status"
assert_equal 1 "$(cat "$root/agent-status")" "an agent of the run cannot answer the run's question"
grep -q "refusing to answer a run's question from inside a step of a run" "$root/agent-answer"
assert_success $? 'because it is an agent'
if [ -e "$root/agent-policy" ]; then check=1; else check=0; fi
assert_success "$check" 'nor can it change the plan policy'
hydra plan decide approve --step look >/dev/null
assert_success $? 'the user answers while the run is working'
ended
assert_equal succeeded "$(cat "$run_dir/state")" 'the working run takes up the answer'

# Rejecting one of two open questions ends the run.
start_plan running <<'EOF'
{"plan": "simple-1", "objective": "Two questions", "worker": "two",
 "steps": [
  {"id": "api", "agent": "write api.txt two"},
  {"id": "check", "run": ["make", "check"]},
  {"id": "look", "human": "Is the API right?", "needs": ["check"]},
  {"id": "name", "human": "Is the name right?", "needs": ["check"]}],
 "done_when": [{"criterion": "make check passes", "check": "check"}]}
EOF
test_with WAIT_FOR_TIMEOUT=60 wait_for 'both questions' test -f "$run_dir/steps/name/request-id"
hydra plan decide reject --step look >/dev/null
ended
assert_equal 'failed cancelled' "$(cat "$run_dir/state") $(cat "$run_dir/steps/name/state")" 'rejecting one of two questions ends the run'
hydra plan decide approve --step name >/dev/null 2>&1
assert_failure $? 'and the other can no longer be answered'

# What a short plan refuses.
refused() {
    printf '{"plan": "simple-1", "objective": "Bad", "steps": [{"id": "a", "agent": "write api.txt x"}, %s, {"id": "check", "run": ["make", "check"]}], "done_when": [{"criterion": "c", "check": "%s"}]}\n' "$1" "$2" > "$worktree/plan.json"
    publish > "$root/refused.out" 2>&1
    assert_failure $? "refused: $3"
}
refused '{"id": "look", "human": "ok?", "timeout": 5}' check 'a time limit on a question'
refused '{"id": "look", "human": "two\nlines"}' check 'a question of two lines'
refused '{"id": "look", "human": " "}' check 'an empty question'
refused '{"id": "look", "human": "ok?", "run": ["true"]}' check 'a question that is also a command'
refused '{"id": "look", "human": "ok?"}' look 'an answer as a check'
hydra workflow plan schema | grep -q '"approval-wait"'
assert_success $? 'the published schema for expert plans has the question'
cd "$root" || exit 1
test_summary

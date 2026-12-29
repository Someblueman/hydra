# shellcheck shell=sh
# Sourced by the cases about gates in short plans, with REPO set: a repository
# with a planning head, a stand-in author and a stand-in reviewer.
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
mkdir db && : > db/README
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
    hydra plan approve planner --accept "$digest" > "$root/approve.out" 2>&1
    run="$(grep -o 'run_[0-9a-f]*' "$root/approve.out" | head -n 1)"
    [ -n "$run" ] || { cat "$root/approve.out" >&2; exit 1; }
    run_dir="$store/workflows/runs/$run"
    if [ "${1:-}" = asks ]; then test_with WAIT_FOR_TIMEOUT=120 wait_for 'the run to ask' grep -q waiting-approval "$run_dir/state"; else ended; fi
}
ended() { test_with WAIT_FOR_TIMEOUT=120 wait_for 'the run to end' grep -q 'succeeded\|failed\|cancelled\|recovery' "$run_dir/state"; }
# message <step>: what the step asked.
message() { cat "$run_dir/approvals/$(cat "$run_dir/steps/$1/request-id")/message"; }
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

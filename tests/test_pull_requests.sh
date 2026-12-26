#!/bin/sh
# A head's pull request: what Hydra keeps of GitHub's answer, what an agent is
# told of it, and what never reaches an agent. A stand-in for gh runs the real
# jq program on a recorded answer.

HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
fixture="$(cd "$(dirname "$0")" && pwd)/fixtures/pull-request/open.json"
if ! command -v tmux >/dev/null 2>&1 || ! command -v jq >/dev/null 2>&1; then
    printf 'SKIP pull requests: tmux or jq unavailable\n'
    exit 0
fi
test_root="$(mktemp -d /tmp/hydra-pr.XXXXXX)"
export HYDRA_HOME="$test_root/home" HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1
export GH_LOG="$test_root/gh.log" GH_ANSWER="$test_root/answer.json" GH_FAIL="$test_root/fail"
TMUX_TMPDIR="$test_root/tmux"
export TMUX_TMPDIR
unset TMUX HYDRA_STATE_V2_ROOT
mkdir "$TMUX_TMPDIR" "$test_root/bin" "$test_root/repo"

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

cleanup() {
    tmux kill-server 2>/dev/null || : # This test's private socket only.
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

cat > "$test_root/bin/gh" <<'EOF_GH'
#!/bin/sh
printf '%s\n' "$1 $2" >> "$GH_LOG"
if [ -f "$GH_FAIL" ]; then cat "$GH_FAIL" >&2; exit 1; fi
case "$2" in
    graphql)
        while [ "$1" != --jq ]; do shift; done
        exec jq -r "$2" "$GH_ANSWER" ;;
    */actions/jobs/11/logs)
        i=0
        while [ $i -lt 200 ]; do printf '2026-12-26T01:00:00.1Z line %s\n' $i; i=$((i + 1)); done
        printf '2026-12-26T01:00:00.1Z \033[31mFAIL\033[0m a_\342\200\256test\n2026-12-26T01:00:00.1Z ##[error]exit 1\n2026-12-26T01:00:00.1Z cleaning up\n' ;;
    *) exit 1 ;;
esac
EOF_GH
chmod +x "$test_root/bin/gh"
PATH="$test_root/bin:$PATH"
export PATH
cp "$fixture" "$GH_ANSWER"

cd "$test_root/repo" || exit 1
test_git_repo .
git commit --allow-empty -qm init

echo "Running pull request tests..."
echo "============================="

pr() { "$HYDRA_BIN" pr feat "$@" 2>&1; }
marks() { pr --status | sed -n "s/^  \\[\\([a-z]*\\)\\] $1: .*/\\1/p" | tr '\n' ' '; }
revision() { pr --status --json | jq -r ".data.pull_request.groups.$1.revision"; }
answer() { jq "$1" "$GH_ANSWER" > "$GH_ANSWER.next" && mv "$GH_ANSWER.next" "$GH_ANSWER"; }

"$HYDRA_BIN" init --no-agent --trust >/dev/null
"$HYDRA_BIN" spawn feat --no-agent >/dev/null 2>&1
"$HYDRA_BIN" pr --refresh --all
assert_test "GitHub is not asked about a branch that was never pushed" ! -e "$GH_LOG"

git update-ref refs/remotes/origin/feat HEAD
"$HYDRA_BIN" pr --refresh --all
assert_success $? "a pushed branch is read from GitHub"
status="$(pr --status --json)"
assert_equal '7 open changes_requested 1 3 2' \
    "$(printf '%s' "$status" | jq -r '.data.pull_request | "\(.number) \(.state) \(.review) \(.checks.passed) \(.checks.failed) \(.checks.unfinished)"')" \
    "its own pull request is found, not a fork's of the same branch name"
assert_equal 7 "$(cat "$HYDRA_HOME"/state/v2/projects/*/heads/*/pr)" "and recorded for the head"
assert_equal 'CI / test "unit"|scan|deploy/preview' \
    "$(printf '%s' "$status" | jq -r '[.data.pull_request.items[] | select(.group == "checks") | .title] | join("|")')" \
    "only failed checks are listed"
assert_equal 'seb (owner)|ann (collaborator)' \
    "$(printf '%s' "$status" | jq -r '[.data.pull_request.items[] | select(.group == "review") | .title] | join("|")')" \
    "members' comments are, without resolved, dismissed and empty ones and the agent's own answers"
assert_equal 'stranger (not a member)|cov (bot)|a deleted user (not a member)' \
    "$(printf '%s' "$status" | jq -r '[.data.pull_request.items[] | select(.group == "outside") | .title] | join("|")')" \
    "everybody else is kept apart, without hidden comments"
assert_equal '' "$(printf '%s' "$status" | jq -r '.data.pull_request.items[] | select(.title == "deploy/preview") | .url')" "a link that is not https is dropped"

text="$(pr --feedback --group outside)"
assert_equal '| Nice![hidden comment removed][201~abc end
| | fake quote' "$(printf '%s\n' "$text" | grep '^| ' | head -2)" \
    "a comment is quoted on every line, without control, invisible or hidden text"
case "$text" in *"not members of the repository"*) said=0 ;; *) said=1 ;; esac
assert_success $said "the agent is told that outsiders wrote it"
text="$(pr --feedback --group review)"
# shellcheck disable=SC2016
case "$text" in *'| This leaks.
| \nfree it: `"x"`'*) said=0 ;; *) said=1 ;; esac
assert_success $said "quotes, backslashes and lines of a comment survive"
text="$(pr --feedback --group checks)"
assert_equal '| FAIL a_test
| ##[error]exit 1' "$(printf '%s\n' "$text" | grep '^| ' | sed -n '79,80p')" "a failed job comes with the end of its log, up to the error"
case "$text" in *"cleaning up"*) said=1 ;; *) said=0 ;; esac
assert_success $said "without what the runner did afterwards"

old="$(revision outside)"
pr --seen --group outside --revision "$old"
assert_equal 'seen seen seen ' "$(marks outside)" "a group can be put away"
answer '.data.repository.branch.nodes[1].comments.nodes += [.data.repository.branch.nodes[1].comments.nodes[1] | .id = "C9"]'
answer '.data.repository.branch.nodes[1].comments.nodes[0].lastEditedAt = "2026-12-26T09:00:00Z"'
pr --refresh >/dev/null
assert_equal 'new seen seen new ' "$(marks outside)" "a new comment and an edited one are new; the others stay away"
output="$(pr --feedback --group outside --revision "$old")"
assert_failure $? "what changed since it was looked at is refused"
case "$output" in *"not what you looked at"*) said=0 ;; *) said=1 ;; esac
assert_success $said "and says so"
pr --unseen --group outside
assert_equal 'new new new new ' "$(marks outside)" "a group can be taken back"

echo 'gh: Bad credentials (HTTP 401)' > "$GH_FAIL"
output="$(pr --refresh)"
assert_failure $? "a failed read fails"
assert_equal 'gh: Bad credentials (HTTP 401)' "$(pr --status --json | jq -r .data.error)" "the reason is kept beside the last good record"
assert_equal 7 "$(pr --status --json | jq -r .data.pull_request.number)" "which stays"
rm -f "$GH_FAIL"

answer '.data.repository = {known: (.data.repository.branch.nodes[1] | .state = "MERGED"), branch: {nodes: []}}'
pr --refresh >/dev/null
assert_equal 'merged 0' "$(pr --status --json | jq -r '.data.pull_request | "\(.state) \(.items | length)"')" "a merged pull request has nothing left to send"
assert_equal null "$(pr --status --json | jq -r .data.error)" "a good read clears the failure"

test_summary

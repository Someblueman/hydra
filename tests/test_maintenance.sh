#!/bin/sh
# hydra cleanup and hydra doctor: what killed commands and closed terminals
# leave behind. Leftover worktrees are in test_orphan_worktrees.sh.

HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
root="$(cd "$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")" && pwd -P)"
export HYDRA_HOME="$root/home" HYDRA_NONINTERACTIVE=1 HYDRA_SKIP_AI=1 HYDRA_NO_SWITCH=1
# A tmux server of its own; macOS rejects long socket paths.
TMUX_TMPDIR="$(mktemp -d /tmp/hydra-care.XXXXXX)" || exit 1
export TMUX_TMPDIR
unset TMUX

# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

finish() {
    tmux kill-server 2>/dev/null || :
    rm -rf "$root" "$TMUX_TMPDIR"
}
trap finish EXIT
test_exit_on_signals
hydra() { "$HYDRA_BIN" "$@"; }

mkdir -p "$root/repo"
cd "$root/repo" || exit 1
test_git_repo .
git commit -q --allow-empty -m init
hydra init --no-agent --trust >/dev/null || exit 1
heads="$HYDRA_HOME/state/v2/projects/$(cat .git/hydra/project-id)/heads"

echo "Testing cleanup of locks..."
locks="$HYDRA_HOME/locks"
mkdir -p "$locks/fresh.lock" "$locks/old.lock" "$locks/dead.lock" "$locks/foreign.lock"
test_dead_pid | tee "$locks/dead.lock/pid" > "$locks/foreign.lock/pid"
hostname > "$locks/dead.lock/host"
echo different-host > "$locks/foreign.lock/host"
touch -t 202001010000 "$locks/old.lock"
hydra doctor > "$root/doctor"
grep -q 'Stale locks: 1 ' "$root/doctor"
assert_success $? "doctor counts the lock of a dead process of this computer" || cat "$root/doctor"
grep -q 'Locks without an owner: 1\.' "$root/doctor" && grep -Fq -- "- $locks/old.lock" "$root/doctor"
assert_success $? "and names one that lost its owner, but not one that was just taken"
hydra cleanup > "$root/cleanup"
grep -q 'Cleaned 1 stale lock' "$root/cleanup"
assert_success $? "cleanup removes that lock" || cat "$root/cleanup"
assert_equal "foreign.lock fresh.lock old.lock" "$(cd "$locks" && echo *)" "and no other, of another computer or without an owner"
rm -rf "$locks/foreign.lock" "$locks/fresh.lock" "$locks/old.lock"

echo "Testing cleanup of heads without a terminal..."
for branch in gone alive; do
    hydra spawn "$branch" --no-agent >/dev/null || exit 1
done
hydra spawn quiet --no-agent --headless >/dev/null || exit 1
hydra send gone 'read me' >/dev/null
tmux kill-session -t '=gone'
hydra doctor > "$root/doctor"
grep -q 'Dead sessions: 1 ' "$root/doctor"
assert_success $? "doctor counts the head whose terminal is gone" || cat "$root/doctor"
hydra cleanup > "$root/cleanup"
grep -q 'Marked 1 dead head(s) stopped' "$root/cleanup" && grep -q 'Total items cleaned: 1$' "$root/cleanup"
assert_success $? "cleanup marks it stopped" || cat "$root/cleanup"
assert_equal "alive quiet" "$(hydra list --json | grep -o '"branch": *"[a-z]*"' | cut -d'"' -f4 | sort | tr '\n' ' ' | sed 's/ $//')" "and leaves the others as they are"
for head in "$heads"/head_*; do [ "$(cat "$head/branch")" != gone ] || gone="$head"; done
assert_equal "0 1" "$(find "$gone/messages/queue" -type f | wc -l | tr -d ' ') $(find "$gone/messages/archive" -type f | wc -l | tr -d ' ')" "its messages are archived"
grep -q '"type":"lifecycle.torn-down".*"payload":{"reconciled":true}' "$gone/events/events.jsonl"
assert_success $? "and that it ended is on record"
hydra cleanup | grep -q 'Total items cleaned: 0$'
assert_success $? "a second cleanup finds nothing"

echo "Testing doctor --fix..."
tmux kill-session -t '=alive'
hydra doctor --fix > "$root/doctor" 2>&1
assert_success $? "doctor --fix succeeds" || cat "$root/doctor"
tmux has-session -t '=alive' 2>/dev/null
assert_success $? "and brings a head back whose terminal is gone"

test_summary

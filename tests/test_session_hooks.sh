#!/bin/sh
# Tests for Hydra session hooks and startup commands

# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
export HYDRA_SKIP_AI=1
export HYDRA_NONINTERACTIVE=1

setup() {
    base_dir="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")" || exit 1
    repo_dir="$base_dir/repo"
    mkdir -p "$repo_dir"
    cd "$repo_dir" || exit 1
    git init >/dev/null 2>&1
    git config user.email test@example.com
    git config user.name "Test User"
    echo hi > file.txt
    git add file.txt
    git commit -m init >/dev/null 2>&1
    export HYDRA_HOME="$base_dir/.hydra"
    (umask 077; mkdir -p "$HYDRA_HOME")
}

teardown() {
    # Kill any sessions created
    tmux list-sessions -F '#{session_name}' 2>/dev/null | grep '^hooks-' | while read -r s; do
        tmux kill-session -t "$s" 2>/dev/null || true
    done
    rm -rf "$base_dir"
}

echo "Testing session hooks and startup..."
setup

# Create project .hydra with hooks
mkdir -p .hydra/hooks
printf '%s\n' "echo pre > \"$HYDRA_HOME/pre.txt\"" > .hydra/hooks/pre-spawn
chmod +x .hydra/hooks/pre-spawn

printf '%s\n' "echo post > \"$HYDRA_HOME/post.txt\"" > .hydra/hooks/post-spawn
chmod +x .hydra/hooks/post-spawn

# Custom layout hook (should not error)
printf '%s\n' "# no-op layout" > .hydra/hooks/layout
chmod +x .hydra/hooks/layout

# Startup commands file (not asserting execution due to non-interactive)
printf '%s\n' "echo from-startup" > .hydra/startup

"$HYDRA_BIN" init --no-agent --trust >/dev/null 2>&1 || exit 1

out="$("$HYDRA_BIN" spawn hooks-test 2>&1 || true)"
assert_contains "$out" "Creating worktree for branch 'hooks-test'" "spawn started"
assert_contains "$out" "Session 'hooks-test' created successfully" "spawn completed"

# Verify hooks side-effects
[ -f "$HYDRA_HOME/pre.txt" ]; assert_success $? "pre-spawn hook executed"
[ -f "$HYDRA_HOME/post.txt" ]; assert_success $? "post-spawn hook executed"

teardown

test_summary

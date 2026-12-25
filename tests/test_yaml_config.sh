#!/bin/sh
# Tests for YAML session configuration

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
    echo hi > one.txt
    git add one.txt
    git commit -m init >/dev/null 2>&1
    mkdir -p .hydra
    export HYDRA_HOME="$base_dir/.hydra"
    (umask 077; mkdir -p "$HYDRA_HOME")
}

teardown() {
    # kill sessions created by this test
    tmux list-sessions -F '#{session_name}' 2>/dev/null | grep '^yaml-' | while read -r s; do
        tmux kill-session -t "$s" 2>/dev/null || true
    done
    rm -rf "$base_dir"
}

echo "Testing YAML session config..."
setup

# Prepare directories and YAML config
mkdir -p sub/project logs

cat > .hydra/config.yml <<'YAML'
windows:
  - name: yaml-editor
    dir: sub
    env:
      FOO: bar
    layout: even-horizontal
    panes:
      - cmd: echo editor
      - cmd: pwd
        split: v
        dir: sub/project
  - name: yaml-server
    panes:
      - cmd: sh -lc "echo $FOO"
      - cmd: echo srv
        split: h
YAML

"$HYDRA_BIN" init --no-agent --trust >/dev/null 2>&1 || exit 1
"$HYDRA_BIN" spawn yaml-test >/dev/null 2>&1 || true

# Check that windows were created
tmux list-windows -t yaml-test 2>/dev/null | grep -q yaml-editor; assert_success $? "yaml-editor window created"
tmux list-windows -t yaml-test 2>/dev/null | grep -q yaml-server; assert_success $? "yaml-server window created"

# Determine index of yaml-editor window
ed_idx="$(tmux list-windows -t yaml-test -F '#{window_index} #{window_name}' 2>/dev/null | awk '$2=="yaml-editor"{print $1; exit}')"
[ -z "$ed_idx" ] && ed_idx=0
target_ed="yaml-test:$ed_idx"

# Wait for panes to settle in the yaml-editor window (up to ~2s)
tries=0
while : ; do
  pcnt="$(tmux list-panes -t "$target_ed" 2>/dev/null | wc -l | tr -d ' ')"
  [ "${pcnt:-0}" -ge 2 ] && break
  tries=$((tries+1))
  [ "$tries" -ge 10 ] && break
  sleep 0.2
done

# Check pane counts
ed_panes="$(tmux list-panes -t "$target_ed" 2>/dev/null | wc -l | tr -d ' ')"
[ "$ed_panes" -ge 2 ]; assert_success $? "editor window has 2 panes"
# Determine index of yaml-server window
srv_idx="$(tmux list-windows -t yaml-test -F '#{window_index} #{window_name}' 2>/dev/null | awk '$2=="yaml-server"{print $1; exit}')"
[ -z "$srv_idx" ] && srv_idx=1
target_srv="yaml-test:$srv_idx"

srv_panes="$(tmux list-panes -t "$target_srv" 2>/dev/null | wc -l | tr -d ' ')"
[ "$srv_panes" -ge 2 ]; assert_success $? "server window has >=2 panes"

# Check window layout tag set
val="$(tmux show-window-options -v -t "$target_ed" @hydra_layout 2>/dev/null || true)"
assert_equal "even-horizontal" "$val" "per-window layout applied"

# Check that YAML-defined env is present at the tmux session level
sleep 0.2
envval="$(tmux show-environment -t yaml-test FOO 2>/dev/null || true)"
assert_contains "$envval" "FOO=bar" "YAML env reaches the tmux session"

# YAML guard: disable YAML and ensure no extra windows from config applied
HYDRA_DISABLE_YAML=1 "$HYDRA_BIN" spawn yaml-guard >/dev/null 2>&1 || true
assert_equal 1 "$(tmux list-windows -t yaml-guard 2>/dev/null | wc -l | tr -d ' ')" "YAML disabled guard results in single window"

teardown

test_summary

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
    # A private tmux server; macOS rejects long socket paths.
    TMUX_TMPDIR="$(mktemp -d /tmp/hydra-yaml.XXXXXX)" || exit 1
    export TMUX_TMPDIR
    unset TMUX
    mkdir -p "$repo_dir"
    cd "$repo_dir" || exit 1
    test_git_repo .
    echo hi > one.txt
    git add one.txt
    git commit -m init >/dev/null 2>&1
    mkdir -p .hydra
    export HYDRA_HOME="$base_dir/.hydra"
    (umask 077; mkdir -p "$HYDRA_HOME")
}

teardown() {
    tmux kill-server 2>/dev/null || :
    # What follows the agent's output records its end after its terminal closed.
    test_stop_processes_naming "$(cat "$repo_dir/.git/hydra/project-id")"
    rm -rf "$base_dir" "$TMUX_TMPDIR"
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
assert_test "editor window has 2 panes" "$ed_panes" -ge 2
# Determine index of yaml-server window
srv_idx="$(tmux list-windows -t yaml-test -F '#{window_index} #{window_name}' 2>/dev/null | awk '$2=="yaml-server"{print $1; exit}')"
[ -z "$srv_idx" ] && srv_idx=1
target_srv="yaml-test:$srv_idx"

srv_panes="$(tmux list-panes -t "$target_srv" 2>/dev/null | wc -l | tr -d ' ')"
assert_test "server window has >=2 panes" "$srv_panes" -ge 2

# Check window layout tag set
val="$(tmux show-window-options -v -t "$target_ed" @hydra_layout 2>/dev/null || true)"
assert_equal "even-horizontal" "$val" "per-window layout applied"

# Check that YAML-defined env is present at the tmux session level
sleep 0.2
envval="$(tmux show-environment -t yaml-test FOO 2>/dev/null || true)"
assert_contains "$envval" "FOO=bar" "YAML env reaches the tmux session"

assert_equal 0 "$ed_idx" "without an agent the first configured window is the primary one"

# An agent keeps a window of its own: the first pane runs a program that would
# swallow whatever is typed into it.
mkdir "$base_dir/bin"
# shellcheck disable=SC2016 # expanded by the stand-in
printf '#!/bin/sh\n[ "${1:-}" != --version ] || exit 0\nprintf "%%s %%s\\n" "$TMUX_PANE" "$STARTED" > "%s/agent"\nexec sleep 60\n' "$base_dir" > "$base_dir/bin/codex"
chmod +x "$base_dir/bin/codex"
cat > .hydra/config.yml <<'YAML'
windows:
  - name: yaml-editor
    panes:
      - cmd: cat
      - cmd: echo below
        split: v
startup:
  - export STARTED=first
YAML
"$HYDRA_BIN" init --no-agent --trust >/dev/null 2>&1
PATH="$base_dir/bin:$PATH" HYDRA_SKIP_AI="" "$HYDRA_BIN" spawn yaml-agent --profile codex >/dev/null 2>&1
assert_success $? "a head with an agent starts beside configured windows"
wait_for "the agent" test -s "$base_dir/agent"
assert_equal "$(tmux display-message -p -t yaml-agent:0.0 '#{pane_id}') first" "$(cat "$base_dir/agent")" "the agent runs in the primary pane, after the startup commands"
assert_equal "0 1" "$(tmux list-windows -t yaml-agent -F '#{window_index}' | tr '\n' ' ' | sed 's/ $//')" "beside the configured window"
assert_equal 2 "$(tmux list-panes -t yaml-agent:yaml-editor | wc -l | tr -d ' ')" "which has its panes"
assert_equal 0 "$(tmux display-message -p -t yaml-agent '#{window_index}')" "and the agent's window is the one shown"

# YAML guard: disable YAML and ensure no extra windows from config applied
HYDRA_DISABLE_YAML=1 "$HYDRA_BIN" spawn yaml-guard >/dev/null 2>&1 || true
assert_equal 1 "$(tmux list-windows -t yaml-guard 2>/dev/null | wc -l | tr -d ' ')" "YAML disabled guard results in single window"

teardown

test_summary

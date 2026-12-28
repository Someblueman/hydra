#!/bin/sh
# hydra cycle-layout in a real tmux window, also one that counts panes from 1.
unset TMUX TMUX_PANE
HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

test_root="$(test_mktemp_dir)"
export HYDRA_HOME="$test_root/home"
cleanup() {
    tmux kill-session -t =layout: 2>/dev/null || true
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

echo "Running layout tests..."
echo "======================="
"$HYDRA_BIN" cycle-layout >/dev/null 2>&1
assert_failure $? "cycle-layout needs a tmux session"

tmux new-session -d -s layout -x 200 -y 60 -c "$test_root" "exec sleep 600"
tmux set-option -w -t =layout: pane-base-index 1
first="$(tmux list-panes -t =layout: -F '#{pane_id}')"
TMUX="$(tmux display-message -p -t =layout: '#{socket_path},#{pid},#{s/.//:session_id}')"
sizes() { tmux list-panes -t =layout: -F '#{pane_left},#{pane_top}' | tr '\n' ' '; }
cycle() { TMUX="$TMUX" TMUX_PANE="$first" "$HYDRA_BIN" cycle-layout; }
export TMUX
cycle
assert_success $? "cycle-layout works inside tmux"
assert_equal "0,0 14_,0 " "$(sizes | sed "s/14[0-9],/14_,/")" "one pane becomes two columns"
cycle
assert_equal 3 "$(sizes | wc -w | tr -d ' ')" "then the right column is split"
cycle
assert_equal "0,0 " "$(sizes)" "then one pane is left"
assert_equal "$first" "$(tmux list-panes -t =layout: -F '#{pane_id}')" "which is the first one"
unset TMUX
test_summary

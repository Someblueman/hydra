#!/bin/sh
# Which pane hydra broadcast types into, with tests/bin/tmux as tmux.

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PATH="$SCRIPT_DIR/bin:$PATH"
HYDRA_LIB_DIR="$(cd "$SCRIPT_DIR/../lib" && pwd)"
export PATH HYDRA_LIB_DIR
HYDRA_BIN="$SCRIPT_DIR/../bin/hydra"
unset TMUX TMUX_PANE
# shellcheck disable=SC1091
. "$SCRIPT_DIR/helpers.sh"

TEST_HOME="$(test_mktemp_dir)"
trap 'rm -rf "$TEST_HOME"' EXIT
test_exit_on_signals
HYDRA_HOME="$TEST_HOME/home"
HYDRA_STATE_V2_ROOT="$HYDRA_HOME/state/v2"
HYDRA_TEST_TMUX_LOG="$TEST_HOME/tmux.log"
export HYDRA_HOME HYDRA_STATE_V2_ROOT HYDRA_TEST_TMUX_LOG
(umask 077; mkdir -p "$HYDRA_HOME")
mkdir "$TEST_HOME/repo"
cd "$TEST_HOME/repo" || exit 1
test_git_repo .
git commit --allow-empty -qm init
for library in output locks identity state_v2; do
    # shellcheck source=/dev/null
    . "$HYDRA_LIB_DIR/$library.sh"
done
project_id="$(hydra_ensure_project_id)"
state_v2_create_head "$project_id" with-agent hydra-feat claude - 100 - - "$PWD" >/dev/null

# broadcast_to "<window> <pane> <command>"...: sets target to the pane the line
# went to, or to nothing.
broadcast_to() {
    HYDRA_TEST_TMUX_SESSIONS=hydra-feat
    HYDRA_TEST_TMUX_PANES=
    for pane in "$@"; do
        # shellcheck disable=SC2086 # Three words.
        set -- $pane
        HYDRA_TEST_TMUX_PANES="$HYDRA_TEST_TMUX_PANES$(printf 'hydra-feat\t%s\t%s\t1700000000\t%s\t0' "$1" "$2" "$3")
"
    done
    export HYDRA_TEST_TMUX_SESSIONS HYDRA_TEST_TMUX_PANES
    : > "$HYDRA_TEST_TMUX_LOG"
    output="$("$HYDRA_BIN" broadcast "echo hi" 2>&1)"
    target="$(sed -n 's/^send-keys -t \([^ ]*\) -l -- echo hi$/\1/p' "$HYDRA_TEST_TMUX_LOG")"
}

echo "Running pane targeting tests..."
echo "================================"

broadcast_to "0 0 claude" "0 1 bash"
assert_equal "=hydra-feat:0.1" "$target" "broadcast prefers the shell beside the agent"
broadcast_to "0 0 claude"
assert_equal "" "$target" "broadcast does not type into an agent"
assert_contains "$output" "no shell pane" "and says why"
broadcast_to "0 0 renamed-agent"
assert_equal "" "$target" "an unknown program in a head with an agent may be the agent"
broadcast_to "0 0 bash"
assert_equal "=hydra-feat:0.0" "$target" "the first pane is a shell again once the agent exited"
broadcast_to "0 0 claude" "0 1 vim"
assert_equal "" "$target" "an editor is no shell"

printf '%s\n' - > "$(state_v2_head_dir "$project_id" "$(state_v2_find_head_by_branch "$project_id" with-agent)")/profile"
broadcast_to "0 0 claude"
assert_equal "" "$target" "a running agent is seen when none is on record"
broadcast_to "0 0 claude" "0 1 bash"
assert_equal "=hydra-feat:0.1" "$target" "and the shell beside it is used"
broadcast_to "0 0 bash"
assert_equal "=hydra-feat:0.0" "$target" "without an agent the first pane is used"

echo "Testing broadcast --pane..."
state_v2_create_head "$project_id" b1 hydra-a - - 100 - - "$PWD" >/dev/null
state_v2_create_head "$project_id" b2 hydra-b - - 100 - - "$PWD" >/dev/null
HYDRA_TEST_TMUX_SESSIONS="$(printf '%s\n%s\n' hydra-a hydra-b)"
: > "$HYDRA_TEST_TMUX_LOG"
"$HYDRA_BIN" broadcast --pane hydra-a:0.1 "echo hi" >/dev/null
assert_equal 1 "$(grep -c 'send-keys -t =hydra-a:0.1 -l -- ' "$HYDRA_TEST_TMUX_LOG")" "a pane with a session gets the line once"
grep -q 'send-keys -t =*hydra-b' "$HYDRA_TEST_TMUX_LOG"
assert_failure $? "and no other session does"

# One delivery that fails must not hide the one that worked, or succeed.
mkdir "$TEST_HOME/bin"
# shellcheck disable=SC2016 # Expanded by the script.
printf '#!/bin/sh\n[ "$1 $3" != "send-keys =hydra-b:0.1" ] || exit 1\nexec "%s/bin/tmux" "$@"\n' "$SCRIPT_DIR" > "$TEST_HOME/bin/tmux"
chmod +x "$TEST_HOME/bin/tmux"
output="$(PATH="$TEST_HOME/bin:$PATH" "$HYDRA_BIN" broadcast --pane 0.1 'echo partial' 2>/dev/null)"
assert_failure $? "a broadcast that failed for one head fails"
assert_contains "$output" 'Sent to 1 session(s)' "and counts only what was delivered"
test_summary

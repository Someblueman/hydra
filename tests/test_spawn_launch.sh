#!/bin/sh
# How hydra spawn starts a terminal and the agent in it: what the agent is
# given, what the pane says, and what is recorded when the agent ends.

# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"
PATH="$(cd "$(dirname "$0")/.." && pwd)/bin:$PATH"
root="$(test_mktemp_dir)"
# A private tmux server; macOS rejects long socket paths.
TMUX_TMPDIR="$(mktemp -d /tmp/hydra-launch.XXXXXX)" || exit 1
export HYDRA_HOME="$root/home" HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1 TMUX_TMPDIR SHELL=/bin/sh
unset TMUX TMUX_PANE HYDRA_SKIP_AI
cleanup() {
    tmux kill-server 2>/dev/null || :
    rm -rf "$root" "$TMUX_TMPDIR"
}
trap cleanup EXIT
test_exit_on_signals

real_tmux="$(command -v tmux)"
mkdir "$root/bin" "$root/repo"
export PATH="$root/bin:$PATH" SEEN="$root/seen"
# An agent that writes down how it was called, in one file for each head.
cat > "$root/bin/stand-in" <<'EOF'
#!/bin/sh
[ "${1:-}" != --version ] || { echo 1.2.3; exit 0; }
mkdir -p "$SEEN"
exit_record="$HYDRA_STATE_DIR/instances/$HYDRA_INSTANCE_ID/agent-exit"
{
    [ ! -e "$exit_record" ] || echo 'record-while-running'
    printf '%s\n' "$HYDRA_BRANCH" "$(pwd)" "$#"
} > "$SEEN/new"
rm -f "$SEEN/arguments"
for argument; do printf '%s\n' "$argument" >> "$SEEN/arguments"; done
mv "$SEEN/new" "$SEEN/$(basename "$HYDRA_WORKTREE")"
exit 7
EOF
chmod +x "$root/bin/stand-in"
cd "$root/repo" || exit 1
test_git_repo .
git commit -q --allow-empty -m init
hydra init --no-agent --trust >/dev/null 2>&1
# record BRANCH: the head's directory. seen BRANCH: what its agent wrote.
record() { dirname "$(grep -lFx "$1" "$HYDRA_HOME"/state/v2/projects/*/heads/*/branch)"; }
seen() { echo "$SEEN/$(basename "$(hydra path "$1")")"; }
ended() { test -s "$(record "$1")/instances/$(cat "$(record "$1")/current-instance")/agent-exit"; }

echo "Testing what the agent is given..."
# The literal command substitution is the injection payload under test.
# shellcheck disable=SC2016
task='--option $(touch should-not-exist); "quotes" and '"'"'single quotes'"'"'
in two lines'
mkdir "$root/with space"
ln -s "$root/bin/stand-in" "$root/with space/fake agent"
hydra agent init fixture --executable "$root/with space/fake agent" --prompt-mode task-file >/dev/null 2>&1
assert_success $? "an agent is registered by its path"
before="$(date +%s)"
hydra spawn "feature/one" --profile fixture --prompt "$task" >/dev/null 2>&1
assert_success $? "it is started"
wait_for "the agent's end" ended feature/one
assert_success $? "its end is recorded"
assert_equal "feature/one
$(hydra path feature/one)
1" "$(cat "$(seen feature/one)")" "it knows its head, runs in the worktree and gets one argument"
assert_equal "$task" "$(cat "$SEEN/arguments")" "the task arrives as it was given"
assert_test "and is not run" ! -e "$(hydra path feature/one)/should-not-exist"
instance="$(record feature/one)/instances/$(cat "$(record feature/one)/current-instance")"
read -r code at < "$instance/agent-exit"
assert_equal 7 "$code" "the record holds the agent's status"
assert_test "and when it ended" "$at" -ge "$before" -a "$at" -le "$(date +%s)"
pane_says() { tmux capture-pane -p -J -t "=$1:0.0" > "$root/pane" && grep -Fq "$2" "$root/pane"; }
wait_for "the last line" pane_says feature_one 'this pane is now a shell'
assert_contains "$(cat "$root/pane")" 'agent fixture exited with status 7; this pane is now a shell for head feature/one.' "the pane says so and stays a shell"
grep -Eq '^Hydra head feature/one [|·] agent fixture [|·] repo repo$' "$root/pane"
assert_success $? "its first line names head, agent and repository"
grep -q send-keys "$instance/launcher"
assert_failure $? "nothing was typed to start the agent"

# What the user calls agy, cursor and opencode takes the task in its own way.
for builtin in agy:agy:--prompt-interactive= cursor:cursor-agent:-- opencode:opencode:--prompt= claude:claude: codex:codex:; do
    agent="${builtin%%:*}" flag="${builtin##*:}"
    program="${builtin#*:}" program="${program%:*}"
    ln -sf stand-in "$root/bin/$program"
    hydra spawn "with-$agent" --profile "$agent" --prompt "$task" >/dev/null 2>&1
    assert_success $? "$agent starts"
    wait_for "$agent" ended "with-$agent"
    given="$(cat "$SEEN/arguments")"
    case "$agent" in
        cursor) assert_equal "--
$task" "$given" "it takes the task after --" ;;
        claude|codex) assert_contains "$given" "$task" "it takes the task as it is" ;;
        *) assert_equal "$flag$task" "$given" "it takes the task as $flag" ;;
    esac
done

echo "Testing the terminal..."
hydra spawn plain --no-agent >/dev/null 2>&1
assert_equal "HYDRA_WORKTREE=$(hydra path plain)" "$(tmux show-environment -t '=plain:' HYDRA_WORKTREE)" "the session knows its head"
tmux split-window -t '=plain:0.0' "printf %s \"\$HYDRA_BRANCH\" > '$root/split'; sleep 30"
wait_for "the new pane" test -s "$root/split"
assert_equal plain "$(cat "$root/split")" "and so do panes opened later"
tmux set-option -g base-index 1 \; set-option -g pane-base-index 1
hydra spawn counted --no-agent >/dev/null 2>&1
tmux display-message -p -t '=counted:0.0' x >/dev/null 2>&1
assert_success $? "the first pane is 0.0 whatever the user's tmux counts from"
hydra spawn pla --no-agent >/dev/null 2>&1
assert_success $? "a name another session's begins with is free"
hydra spawn a.b --no-agent >/dev/null 2>&1
hydra spawn a_b --no-agent >/dev/null 2>&1
assert_equal "a_b a_b_1" "$(cat "$(record a.b)/session") $(cat "$(record a_b)/session")" "a name in use gets a number"

# macOS refuses a terminal device for a moment when many are opened at once.
cat > "$root/bin/tmux" <<EOF
#!/bin/sh
case " \$* " in *' new-session '*)
    echo x >> "$root/tries"
    [ "\$(wc -l < "$root/tries")" -gt "\$REFUSALS" ] || { echo "create window failed: \$REASON" >&2; exit 1; } ;;
esac
exec '$real_tmux' "\$@"
EOF
chmod +x "$root/bin/tmux"
tries() { wc -l < "$root/tries" | tr -d ' '; rm "$root/tries"; }
export REASON='fork failed: Device not configured' REFUSALS=2
hydra spawn busy --no-agent >/dev/null 2>&1
assert_equal "0 3" "$? $(tries)" "a session that is refused a device is tried again"
REFUSALS=9
refused="$(hydra spawn busier --no-agent 2>&1)"
assert_equal "1 3" "$? $(tries)" "but not for ever"
assert_contains "$refused" "$REASON" "it says why"
REASON='duplicate session: busy'
hydra spawn busiest --no-agent >/dev/null 2>&1
assert_equal "1 1" "$? $(tries)" "another failure is not tried again"
hydra list --json | grep -q '"branch": "bus\(ier\|iest\)"'
assert_failure $? "and no head is left"

test_summary

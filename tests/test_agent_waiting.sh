#!/bin/sh
# What an interactive Claude Code head waits for, reported by its own hooks. A
# stand-in for Claude Code gives its version and stays in the terminal; the test
# runs the hook commands of the settings file it was started with, the way
# Claude Code does: JSON on stdin, from a directory outside the repository.

HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
if ! command -v tmux >/dev/null 2>&1; then
    printf 'SKIP agent waiting: tmux unavailable\n'
    exit 0
fi
# A short private socket path: macOS rejects long socket paths. The quote in it
# must survive every level of quoting between Hydra and the hook's shell.
# The real path, since Hydra records it and /tmp is a link there.
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"
test_root="$(test_mktemp_dir)"
test_root="$(cd "$test_root" && pwd -P)"
repo="$test_root/it's a repo"
export HYDRA_HOME="$test_root/it's home" HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1
export FAKE_CLAUDE_ARGS="$test_root/args" FAKE_CLAUDE_VERSION="2.1.358 (Claude Code)"
TMUX_TMPDIR="$test_root/tmux"
export TMUX_TMPDIR
unset TMUX HYDRA_NO_AGENT_HOOKS HYDRA_STATE_V2_ROOT
mkdir "$TMUX_TMPDIR" "$test_root/bin" "$repo"

cleanup() {
    tmux kill-server 2>/dev/null || : # This test's private socket only.
    test_stop_processes_naming "$test_root"
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

cat > "$test_root/bin/claude" <<'EOF'
#!/bin/sh
if [ "${1:-}" = --version ]; then printf '%s\n' "$FAKE_CLAUDE_VERSION"; exit 0; fi
printf '%s\n' "$@" > "$FAKE_CLAUDE_ARGS.next"
mv "$FAKE_CLAUDE_ARGS.next" "$FAKE_CLAUDE_ARGS"
exec cat
EOF
chmod +x "$test_root/bin/claude"
PATH="$test_root/bin:$PATH"
export PATH

cd "$repo" || exit 1
test_git_repo .
git commit --allow-empty -qm init

echo "Running agent waiting tests..."
echo "=============================="

# The settings file the stand-in was started with; empty when there is none.
started_with() {
    wait_for "the agent to start" test -s "$FAKE_CLAUDE_ARGS" || return 1
    settings="$(sed -n '/^--settings$/{n;p;}' "$FAKE_CLAUDE_ARGS")"
    rm -f "$FAKE_CLAUDE_ARGS"
}
command_of() { sed -n "s/.*\"$1\":\\[{\"hooks\":\\[{\"type\":\"command\",\"command\":\"\\([^\"]*\\)\".*/\\1/p" "$settings" | sed 's/\\\\/\\/g'; }
# Usage: hook_now <event> [more JSON members]
hook_now() {
    _hook_command="$(command_of "$1")"
    printf '{"session_id":"s","cwd":"/","hook_event_name":"%s"%s}' "$1" "${2:+,$2}" | (cd / && sh -c "$_hook_command")
}
# A permission hook stays until its request is answered (test_agent_reply.sh),
# so it runs beside the test.
hook() {
    [ "$1" = PermissionRequest ] || { hook_now "$@"; return $?; }
    _hook_events="$(events_of lifecycle.waiting)"
    hook_now "$@" >/dev/null &
    wait_for "the hook to record its request" hook_recorded
}
hook_recorded() { [ "$(events_of lifecycle.waiting)" != "$_hook_events" ]; }
waits() { sed -n 's/.*"waiting": \(.*\), "complete": .*/\1/p' <<EOF
$("$HYDRA_BIN" list --json --no-pr-status | tr '{' '\n' | grep -A1 "\"branch\": \"$1\"" | tr '\n' '{')
EOF
}
session_word() { "$HYDRA_BIN" list --no-pr-status | sed -n "s/^.*$1  *claude  *\\(needs you\\|your turn\\|running\\|terminal gone\\) .*/\\1/p"; }
events_of() { grep -c "\"type\":\"$1\"" "$HYDRA_HOME"/state/v2/projects/*/heads/*/events/events.jsonl; }
kind_of() { waits "$1" | sed -n 's/.*"kind":"\([a-z]*\)".*/\1/p'; }

bash_input='"tool_name":"Bash","tool_input":{"command":"make \"all\"\n  && rm -r build","description":"Build"}'
read_input='"tool_name":"Read","tool_input":{"file_path":"/etc/hosts"}'
question='"tool_name":"AskUserQuestion","tool_input":{"questions":[{"question":"Which colour\u001b[31m?","options":[{"label":"Red"}]}]'

"$HYDRA_BIN" init --profile claude --trust >/dev/null
"$HYDRA_BIN" spawn asks >/dev/null 2>&1
assert_success $? "a Claude Code head spawns"
started_with
assert_contains "$settings" "$HYDRA_HOME/state/v2/" "Claude Code is started with a settings file of the instance"
assert_equal 600 "$(test_file_mode "$settings")" "the settings file is private"
instance_dir="$(dirname "$settings")"
if command -v python3 >/dev/null 2>&1; then
    python3 -c 'import json,sys; json.load(open(sys.argv[1]))' "$settings"
    assert_success $? "the settings file is JSON"
fi

assert_equal running "$(session_word asks)" "an agent nobody heard from is running"
assert_equal null "$(waits asks)" "nothing waits before a hook says so"

hook PermissionRequest "$bash_input"
assert_success $? "a permission hook succeeds"
assert_equal "needs you" "$(session_word asks)" "list says that the head needs the user"
assert_equal permission "$(kind_of asks)" "list --json names a permission"
assert_contains "$(waits asks)" '"detail":"Bash: make \"all\" && rm -r build"' "the detail is the command on one line"
assert_contains "$("$HYDRA_BIN" lifecycle asks)" 'needs your permission' "lifecycle says what the agent needs"
assert_contains "$("$HYDRA_BIN" lifecycle asks --json)" '"waiting":{"kind":"permission"' "lifecycle --json carries the wait"
assert_contains "$("$HYDRA_BIN" status --json)" '"waiting": {"kind":"permission"' "status --json carries the wait"
assert_equal 1 "$(events_of lifecycle.waiting)" "the wait is one event"
assert_not_contains "$(cat "$HYDRA_HOME"/state/v2/projects/*/heads/*/events/events.jsonl)" 'rm -r build' "the event does not hold the command"

# A second prompt, a tool that needed none, and an identical notification.
hook PermissionRequest "$read_input,\"agent_id\":\"sub1\""
hook PostToolUse '"tool_name":"Bash","tool_input":{"command":"ls"},"tool_response":{}'
hook Notification '"message":"Claude needs your permission","notification_type":"permission_prompt"'
assert_equal 2 "$(wc -l < "$instance_dir/waiting" | tr -d ' ')" "other tools and the later notification change nothing"
hook PostToolUse "$bash_input,\"tool_response\":{\"stdout\":\"\\\"tool_name\\\":\\\"Read\\\"\"}"
assert_contains "$(waits asks)" 'Read: /etc/hosts' "a finished tool ends its own wait only"
hook PostToolUseFailure "$read_input,\"agent_id\":\"sub1\",\"error\":\"no\""
assert_equal null "$(waits asks)" "a failed tool ends its wait as well"

hook PermissionRequest "$question}"
assert_equal question "$(kind_of asks)" "a question is told from a permission"
assert_contains "$(waits asks)" '"detail":"Which colour [31m?"' "control characters do not reach the detail"
hook PostToolUse "$question,\"answers\":{\"Which colour?\":\"Red\"}}"
assert_equal null "$(waits asks)" "an answered question ends although its input now holds the answer"

hook Notification '"message":"A server asks","notification_type":"elicitation_dialog"'
assert_equal question "$(kind_of asks)" "a question from an MCP server waits"
hook Notification '"message":"","notification_type":"elicitation_complete"'
assert_equal null "$(waits asks)" "and ends when it is answered"

hook PermissionRequest "$bash_input"
hook UserPromptSubmit '"prompt":"go on"'
assert_equal null "$(waits asks)" "a new prompt ends every wait"
hook Stop '"background_tasks":[{"id":"b1","status":"running"}]'
assert_equal null "$(waits asks)" "a turn that left background work running is not the user's"
hook PermissionRequest "$bash_input"
# Refused in the terminal: no hook says so, and the subagent went on.
hook PermissionRequest "$read_input,\"agent_id\":\"sub1\""
hook Stop '"last_assistant_message":"done \"background_tasks\":[{","background_tasks":[]'
assert_equal turn "$(kind_of asks)" "a finished turn replaces the waits of the turn, also a subagent's"
assert_equal 1 "$(wc -l < "$instance_dir/waiting" | tr -d ' ')" "and leaves no other"
assert_equal "your turn" "$(session_word asks)" "list says that it is the user's turn"
assert_equal 1 "$(events_of lifecycle.turn-ended)" "a finished turn is one event"
hook PostToolUse '"tool_name":"Bash","tool_input":{"command":"ls"}'
assert_equal null "$(waits asks)" "an agent that goes on by itself is running again"
hook PermissionRequest "$bash_input"
hook Interrupt '"source":"user","reason":"permission_denied"'
assert_equal turn "$(kind_of asks)" "a refused permission leaves the turn to the user"
assert_equal 1 "$(events_of lifecycle.turn-ended)" "stopping an agent by hand is not an event"
"$HYDRA_BIN" outcome asks "done" >/dev/null
assert_equal null "$(waits asks)" "a finished turn is no news once an outcome is declared"
hook SessionEnd '"reason":"other"'
assert_test "the end of the session leaves no record" ! -e "$instance_dir/waiting"

# Large input is streamed, and what follows it is still read.
{
    printf '{"hook_event_name":"PermissionRequest","tool_name":"Write","tool_input":{"file_path":"/tmp/big","content":"'
    awk 'BEGIN { for (i = 0; i < 40000; i++) printf "line \\\"%d\\\"\\n", i }'
    printf '"},"agent_id":"late"}'
} | sh -c "$(command_of PermissionRequest)"
assert_contains "$(cat "$instance_dir/waiting")" "late/Write/" "a large tool input is read to its end"
assert_contains "$(waits asks)" '"detail":"Write: /tmp/big"' "and is not part of the detail"

# Notifications: opt-in, per head, without the command.
ids="$(command_of Stop | sed -n 's/.*claude-hook \([a-z0-9_ ]*\) request .*/\1/p')"
"$HYDRA_BIN" notify enable lifecycle.waiting --sink terminal --interval 60 >/dev/null
assert_success $? "waiting is an event that can notify"
direct() {
    # shellcheck disable=SC2086 # three IDs
    printf '{"hook_event_name":"PermissionRequest",%s}' "$1" | (cd / && "$HYDRA_BIN" adapter claude-hook $ids 2>&1)
}
assert_equal "[notify] asks: needs your permission" "$(direct "$bash_input")" "the notification names the head and what it needs"
assert_equal "" "$(direct "$read_input")" "one head notifies once per interval"

"$HYDRA_BIN" spawn second >/dev/null 2>&1
started_with
ids="$(command_of Stop | sed -n 's/.*claude-hook \([a-z0-9_ ]*\) request .*/\1/p')"
assert_equal "[notify] second: has a question for you" "$(direct "$question}")" "another head is not held back by the first"
assert_equal "question permission" "$(kind_of second) $(kind_of asks)" "each head has its own wait"

# A terminal that is gone waits for nobody, and a resumed one starts afresh.
old_settings="$settings"
tmux kill-session -t "$(sed -n 1p "$(dirname "$settings")/session")"
assert_equal null "$(waits second)" "a stopped terminal waits for nothing"
"$HYDRA_BIN" resume second >/dev/null 2>&1
assert_success $? "the head resumes"
started_with
assert_not_contains "$settings" "$old_settings" "the resumed instance has its own settings file"
assert_equal null "$(waits second)" "a resumed head waits for nothing yet"
assert_contains "$(cat "$(dirname "$settings")/resume-recipe")" "--settings" "the recorded recipe is the one that ran"
new_settings="$settings" settings="$old_settings"
hook_now PermissionRequest "$bash_input"
assert_success $? "a late hook of the earlier instance does not disturb its agent"
assert_equal null "$(waits second)" "and does not change the current instance"
settings="$new_settings"

# Agents that start as they always did.
"$HYDRA_BIN" spawn --dry-run dry | grep -q -- '--settings'
assert_success $? "a dry run shows the settings file"
HYDRA_NO_AGENT_HOOKS=1 "$HYDRA_BIN" spawn quiet >/dev/null 2>&1
started_with
assert_equal "" "$settings" "HYDRA_NO_AGENT_HOOKS starts Claude Code without hooks"
FAKE_CLAUDE_VERSION="2.0.76 (Claude Code)" "$HYDRA_BIN" spawn --dry-run older | grep -q -- '--settings'
assert_failure $? "a version without the events is started without hooks"
FAKE_CLAUDE_VERSION="2.1.334 (Claude Code)" "$HYDRA_BIN" spawn earlier >/dev/null 2>&1
started_with
assert_equal "" "$(command_of Interrupt)" "a version that would refuse Interrupt is not given it"
assert_test "but is given the other hooks" -n "$(command_of PermissionRequest)"
FAKE_CLAUDE_VERSION="not a version" "$HYDRA_BIN" spawn --dry-run unknown | grep -q -- '--settings'
assert_failure $? "an unknown version is started without hooks"

test_summary

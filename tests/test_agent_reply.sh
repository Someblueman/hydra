#!/bin/sh
# hydra reply: an answer reaches the one request it was meant for, or nothing. A
# stand-in for Claude Code draws its prompt and reports what is typed into it;
# the test runs the hook commands of its settings file, as Claude Code does.

HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
if ! command -v tmux >/dev/null 2>&1; then
    printf 'SKIP agent reply: tmux unavailable\n'
    exit 0
fi
# A short private socket path: macOS rejects long socket paths.
# The real path, since Hydra records it and /tmp is a link there.
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"
test_root="$(test_mktemp_dir)"
test_root="$(cd "$test_root" && pwd -P)"
repo="$test_root/it's a repo"
export HYDRA_HOME="$test_root/it's home" HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1
export FAKE_CLAUDE="$test_root/fake"
TMUX_TMPDIR="$test_root/tmux"
export TMUX_TMPDIR
unset TMUX HYDRA_NO_AGENT_HOOKS HYDRA_STATE_V2_ROOT
mkdir "$TMUX_TMPDIR" "$test_root/bin" "$repo" "$FAKE_CLAUDE"

cleanup() {
    tmux kill-server 2>/dev/null || : # This test's private socket only.
    test_stop_processes_naming "$test_root"
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

# Draws the prompt again whenever `screen` changes; every line typed is logged,
# and the first line of a text runs the prompt hook unless `deaf` exists.
cat > "$test_root/bin/claude" <<'EOF2'
#!/bin/sh
if [ "${1:-}" = --version ]; then echo "2.1.358 (Claude Code)"; exit 0; fi
while [ $# -gt 0 ]; do [ "$1" != --settings ] || settings="$2"; shift; done
printf '%s\n' "$settings" > "$FAKE_CLAUDE/settings.next"
mv "$FAKE_CLAUDE/settings.next" "$FAKE_CLAUDE/settings"
while :; do
    printf '\033[2J\033[H'; cat "$FAKE_CLAUDE/screen"
    IFS= read -r line || exit 0
    printf '%s\n' "$line" >> "$FAKE_CLAUDE/typed"
    [ -e "$FAKE_CLAUDE/deaf" ] || sh "$FAKE_CLAUDE/submit"
done
EOF2
chmod +x "$test_root/bin/claude"
PATH="$test_root/bin:$PATH"
export PATH
rule="$(printf '\342\224\200\342\224\200\342\224\200')" mark="$(printf '\342\235\257\302\240')"
# Usage: screen <what stands behind the prompt's mark>; the cursor stays there.
screen() { printf 'said something\n%s\n%s%b' "$rule" "$mark" "$1" > "$FAKE_CLAUDE/screen"; }
redraw() { screen "$1"; tmux send-keys -t "=$session:0.0" Enter; wait_for "the prompt" shows "$2"; : > "$FAKE_CLAUDE/typed"; }
shows() { tmux -u capture-pane -p -t "=$session:0.0" | grep -q "$1"; }
screen ''

cd "$repo" || exit 1
test_git_repo .
git commit --allow-empty -qm init

echo "Running agent reply tests..."
echo "============================"

command_of() { sed -n "s/.*\"$1\":\\[{\"hooks\":\\[{\"type\":\"command\",\"command\":\"\\([^\"]*\\)\".*/\\1/p" "$settings" | sed 's/\\\\/\\/g'; }
# Usage: hook <event> [more JSON members]
hook() {
    printf '{"session_id":"s","cwd":"/","permission_mode":"default","hook_event_name":"%s"%s}' "$1" "${2:+,$2}" |
        (cd / && sh -c "$(command_of "$1")")
}
# A permission hook runs beside the test; what it prints is Claude Code's answer.
asks() {
    rm -f "$test_root/answer" "$test_root/ended"
    { hook PermissionRequest "$1" > "$test_root/answer"; : > "$test_root/ended"; } &
    wait_for "the request to be open" reply_mode "$2"
}
reply_mode() { [ "$(field reply)" = "$1" ]; }
hook_ended() { wait_for "the permission hook to end" test -e "$test_root/ended"; cat "$test_root/answer"; }
field() { "$HYDRA_BIN" reply asks --json 2>/dev/null | sed -n "s/.*\"$1\":\"\\([^\"]*\\)\".*/\\1/p"; }
# The error code of a refused reply; empty for one that was delivered.
refusal() { "$HYDRA_BIN" reply "$@" --json | sed -n 's/.*"error":{"code":"\([a-z_]*\)".*/\1/p'; }
refusal_of() { _ro_text="$1"; shift; printf '%b' "$_ro_text" | "$HYDRA_BIN" reply "$@" --stdin --json | sed -n 's/.*"error":{"code":"\([a-z_]*\)".*/\1/p'; }
decision() { printf '{"hookSpecificOutput":{"hookEventName":"PermissionRequest","decision":%s}}' "$1"; }

bash_input='"tool_name":"Bash","tool_input":{"command":"make \"all\"\n  && rm -r build \u001b[2K","timeout":5}'
question='"tool_name":"AskUserQuestion","tool_input":{"questions":[{"question":"Which \"colour\"?","header":"C","options":[{"label":"Red","description":"warm"},{"label":"Dark \"blue\"","description":""}],"multiSelect":false},{"multiSelect":true,"options":[{"label":"Big"},{"label":"Small"}],"question":"Which sizes?"}]}'

"$HYDRA_BIN" init --profile claude --trust >/dev/null
"$HYDRA_BIN" spawn asks >/dev/null 2>&1
wait_for "the agent to start" test -s "$FAKE_CLAUDE/settings"
settings="$(cat "$FAKE_CLAUDE/settings")"
instance_dir="$(dirname "$settings")"
session="$("$HYDRA_BIN" list --json --no-pr-status | sed -n 's/.*"session": "\([^"]*\)".*/\1/p' | head -n 1)"
printf '%s' '{"hook_event_name":"UserPromptSubmit"}' > "$FAKE_CLAUDE/submit.json"
# shellcheck disable=SC2016 # expanded when the stand-in runs it
printf 'cd / && sh -c "$(cat "$FAKE_CLAUDE/submit.sh")" < "$FAKE_CLAUDE/submit.json"\n' > "$FAKE_CLAUDE/submit"
command_of UserPromptSubmit > "$FAKE_CLAUDE/submit.sh"

assert_equal wait_ended "$(refusal asks --allow)" "an agent that works cannot be answered"
assert_equal unknown_head "$(refusal nobody --allow)" "nor can a head that is not there"

# Permission.
asks "$bash_input" decision
shown="$("$HYDRA_BIN" reply asks)"
assert_contains "$shown" 'make "all"' "reply shows the whole command"
assert_contains "$shown" '&& rm -r build \u001b[2K' "with its line breaks, and escapes left visible"
assert_contains "$shown" 'timeout: 5' "and the tool's other input"
id="$(field id)"
assert_contains "$("$HYDRA_BIN" list --json --no-pr-status)" "\"id\":\"$id\",\"reply\":\"decision\"" "list --json names the wait and how to answer it"
assert_equal wait_mismatch "$(refusal_of 'go on' asks)" "a text does not answer a permission"
assert_equal wait_mismatch "$(refusal_of 'go on' asks --kind turn)" "nor does one meant for a finished turn"
assert_equal wait_mismatch "$(refusal asks --answer 1)" "nor does an answer to a question"
assert_equal stale_instance "$(refusal asks --wait "instance_0:1:turn" --allow)" "a wait of another instance is refused"
assert_equal wait_ended "$(refusal asks --wait "${id%%:*}:1:turn" --allow)" "and so is one that is not open"
assert_equal invalid_input "$(refusal asks --wait nonsense --allow)" "and an ID that is none"
assert_equal invalid_input "$(refusal asks --wait "" --allow)" "and an empty one, which would answer whatever waits"
assert_equal invalid_input "$(refusal asks --allow --deny)" "one reply says one thing"
assert_test "a refused reply leaves the agent waiting" ! -e "$test_root/ended"
assert_contains "$("$HYDRA_BIN" reply asks --wait "$id" --allow --json)" '"delivered":true' "the permission is given"
assert_equal "$(decision '{"behavior":"allow"}')" "$(hook_ended)" "and Claude Code gets it"
assert_equal wait_ended "$(refusal asks --wait "$id" --deny)" "a second reply comes too late"
assert_equal "" "$(find "$instance_dir/requests" -type f)" "nothing of the request is left"

asks "$bash_input" decision
assert_contains "$("$HYDRA_BIN" reply asks --deny -- 'use "make  check"')" "answered in its terminal first, that answer holds" "a sent refusal does not claim more than Hydra knows"
assert_equal "$(decision '{"behavior":"deny","message":"use \"make  check\""}')" "$(hook_ended)" "a refusal carries its reason"
asks "$bash_input" decision
"$HYDRA_BIN" reply asks --deny >/dev/null
assert_contains "$(hook_ended)" '"interrupt":true' "a refusal without one stops the agent, as in its terminal"
asks '"tool_name":"ExitPlanMode","tool_input":{"plan":"# Plan\n\n1. do it"}' decision
"$HYDRA_BIN" reply asks --allow >/dev/null
assert_equal "$(decision '{"behavior":"allow","updatedInput":{"plan":"# Plan\n\n1. do it"}}' | sed 's/\n/\\n/g')" "$(hook_ended)" "an approved plan is handed back whole"

# Answered in the terminal: the tool ends, or the user stops the agent.
asks "$bash_input" decision
id="$(field id)"
hook PostToolUse "$bash_input"
assert_equal "" "$(hook_ended)" "a hook whose request was answered elsewhere ends without an answer"
assert_equal wait_ended "$(refusal asks --wait "$id" --allow)" "and a late reply is refused"

# Questions.
asks "$question" answers
assert_contains "$("$HYDRA_BIN" reply asks)" '  2. Dark "blue"' "the options are numbered"
assert_contains "$("$HYDRA_BIN" reply asks --json)" '{"question":"Which sizes?","multiple":true,"options":["Big","Small"]}' "--json has each question"
assert_equal wait_mismatch "$(refusal asks --answer 1)" "every question needs its answer"
assert_equal wait_mismatch "$(refusal asks --allow)" "a question is not allowed or refused"
"$HYDRA_BIN" reply asks --answer 2 --answer "2, 1" >/dev/null
questions="$(printf '%s' "$question" | sed 's/.*"tool_input":\(.*\)}$/\1/')"
# Put together outside the command substitution: bash 3.2, the sh of macOS,
# expands the braces of a quoted argument inside "$(...)".
answers='"answers":{"Which \"colour\"?":"Dark \"blue\"","Which sizes?":"Small, Big"}'
allowed="{\"behavior\":\"allow\",\"updatedInput\":$questions,$answers}}"
assert_equal "$(decision "$allowed")" "$(hook_ended)" "numbers stand for the options, in the input Claude Code sent"
asks "$question" answers
"$HYDRA_BIN" reply asks --answer 'a "warm" one' --answer 7 >/dev/null
assert_contains "$(hook_ended)" '"answers":{"Which \"colour\"?":"a \"warm\" one","Which sizes?":"7"}' "anything else is the user's own answer"

# The hook may be slow between taking an answer and passing it on: a reply is
# delivered only once Claude Code has it. The test holds the hook and takes its
# part, as it renames the answer.
asks "$bash_input" decision
request="$(dirname "$(ls "$instance_dir"/requests/*/listener)")"
listener="$(cat "$request/listener")"
kill -STOP "$listener"
{ "$HYDRA_BIN" reply asks --allow >/dev/null 2>&1; echo $? > "$test_root/replied"; } &
wait_for "the answer" test -f "$request/answer"
mv "$request/answer" "$request.taken"
sleep 1
assert_test "a reply waits for a slow hook" ! -e "$test_root/replied"
cp "$request.taken" "$test_root/given"
mv "$request.taken" "$request.passed"
wait_for "the reply to end" test -s "$test_root/replied"
assert_equal 0 "$(cat "$test_root/replied")" "and is delivered once the answer was passed on"
assert_equal "$(decision '{"behavior":"allow"}')" "$(cat "$test_root/given")" "which is what Claude Code gets"
hook UserPromptSubmit
kill -CONT "$listener"
assert_equal "" "$(hook_ended)" "a hook whose request is over ends"
assert_test "nothing of that request is left" -z "$(ls "$instance_dir/requests")"
# One that never comes back leaves the answer to be taken back.
asks "$bash_input" decision
kill -STOP "$(cat "$instance_dir"/requests/*/listener)"
assert_equal not_delivered "$(refusal asks --allow)" "an answer that nobody takes is not delivered"
kill -CONT "$(cat "$instance_dir"/requests/*/listener)"
hook UserPromptSubmit
assert_equal "" "$(hook_ended)" "and does not reach the agent later"

# Left to the terminal.
hook PermissionRequest "$bash_input,\"agent_id\":\"sub\""
assert_equal terminal_only "$(refusal asks --allow)" "a subagent's request is, since a waiting hook would hide its prompt"
hook PostToolUse "$bash_input,\"agent_id\":\"sub\""
{
    printf '{"hook_event_name":"PermissionRequest","tool_name":"Write","tool_input":{"content":"'
    awk 'BEGIN { for (i = 0; i < 20000; i++) printf "line %d\\n", i }'
    printf '"}}'
} | sh -c "$(command_of PermissionRequest)"
assert_equal terminal_only "$(refusal asks --allow)" "and a request too long to show"
hook UserPromptSubmit
asks "$bash_input" decision
kill -9 "$(cat "$instance_dir"/requests/*/listener)"
assert_equal terminal_only "$(refusal asks --allow)" "and one whose hook is gone"
hook UserPromptSubmit

# A finished turn.
hook Stop '"last_assistant_message":"Shall I \"go on\"?\nOr stop","background_tasks":[]'
assert_contains "$("$HYDRA_BIN" reply asks)" 'Shall I "go on"?' "what the agent said last is shown"
assert_equal prompt "$(field reply)" "a finished turn takes a text"
assert_equal wait_mismatch "$(refusal asks --allow)" "and no decision"
assert_equal invalid_input "$(refusal_of ' \n' asks)" "an empty text is refused"
assert_equal invalid_input "$(refusal_of 'a\033[201~b' asks)" "and control characters"
assert_equal invalid_input "$(refusal_of '\n /clear' asks)" "and a command of the agent's"
assert_equal invalid_input "$(awk 'BEGIN { for (i = 0; i < 33000; i++) printf "x" }' | "$HYDRA_BIN" reply asks --stdin --json | sed -n 's/.*"code":"\([a-z_]*\)".*/\1/p')" "and more than 32 KiB"
assert_test "nothing was typed" ! -s "$FAKE_CLAUDE/typed"
tmux send-keys -t "=$session:0.0" -l draft
wait_for "the draft" shows draft
assert_equal terminal_only "$(refusal_of hello asks)" "a draft in the prompt is not touched"
touch "$FAKE_CLAUDE/deaf"
redraw '\n  second line' 'second line'
assert_equal terminal_only "$(refusal_of hello asks)" "nor one whose first line is empty"
id="$(field id)"
hook UserPromptSubmit
hook Stop '"background_tasks":[]'
hook UserPromptSubmit
hook Stop '"background_tasks":[]'
assert_equal wait_ended "$(refusal_of hello asks --wait "$id")" "a reply to one turn reaches no later one"
second="$(field id)"
hook UserPromptSubmit
hook Stop '"background_tasks":[]'
assert_test "turns that end in the same second have different IDs" "$second" != "$(field id)"
redraw '\033[7mT\033[0;2mry "fix it"\033[0m' 'Try'
# The text must arrive with its $ and ` as they are.
# shellcheck disable=SC2016
text="$(printf 'go on\n\twith $HOME `x`')"
assert_contains "$(printf '%s' "$text" | "$HYDRA_BIN" reply asks --kind turn --stdin 2>&1)" "did not confirm" "a text the agent does not confirm is reported"
wait_for "the text" grep -q 'with' "$FAKE_CLAUDE/typed"
assert_equal "$text" "$(cat "$FAKE_CLAUDE/typed")" "the text arrives as it is, over the prompt's suggestion"
rm "$FAKE_CLAUDE/deaf"
# The mark is on the old screen too; the suggestion goes once the prompt hook ended.
empty_prompt() { ! shows Try && shows "$mark"; }
screen ''; tmux send-keys -t "=$session:0.0" Enter
wait_for "the empty prompt" empty_prompt
: > "$FAKE_CLAUDE/typed"
hook Stop '"background_tasks":[]'
"$HYDRA_BIN" reply asks -- next step >/dev/null
assert_success $? "a text the agent confirms is delivered"
assert_equal "next step" "$(cat "$FAKE_CLAUDE/typed")" "once"
hook Stop '"background_tasks":[]'
printf 'Pick a model\n %s1. Default\n' "$mark" > "$FAKE_CLAUDE/screen"
tmux send-keys -t "=$session:0.0" Enter
wait_for "the menu" shows Default
hook Stop '"background_tasks":[]'
assert_equal terminal_only "$(refusal_of hello asks)" "a menu is not a prompt"

test_summary

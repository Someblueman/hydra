#!/bin/sh
# What Codex, Copilot, Antigravity, Gemini, OpenCode and custom agents wait for.
# Stand-ins write the sequences the real programs were recorded writing (Codex
# 0.180.0, Copilot 1.0.129, agy 1.6.4, Gemini CLI 0.74.1) into a real pane, and
# the OpenCode plugin gets the events OpenCode 1.19.6 sent.

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HYDRA_BIN="$ROOT/bin/hydra"
if ! command -v tmux >/dev/null 2>&1; then
    printf 'SKIP agent status: tmux unavailable\n'
    exit 0
fi
# A short private socket path: macOS rejects long socket paths. The rest of the
# name must survive the shell, tmux formats, strftime and a file URL.
test_root="$(mktemp -d /tmp/hydra-status.XXXXXX)"
repo="$test_root/it's a repo"
export HYDRA_HOME="$test_root/it's 100%H #{pid} home" HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1
export FAKE_AGENT="$test_root/agent"
TMUX_TMPDIR="$test_root/tmux"
export TMUX_TMPDIR
unset TMUX HYDRA_NO_AGENT_HOOKS HYDRA_STATE_V2_ROOT AGY_CLI_OSC7501 OPENCODE_CONFIG_CONTENT
mkdir "$TMUX_TMPDIR" "$test_root/bin" "$repo" "$FAKE_AGENT"

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

cleanup() {
    tmux kill-server 2>/dev/null || : # This test's private socket only.
    # The readers notice that their pane is gone a moment later.
    test_with WAIT_FOR_TIMEOUT=10 wait_for "the test directory to go" rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

# Writes what the test puts in say.<head>; the first text is there at the start,
# before anything else could begin to listen.
cat > "$test_root/bin/codex" <<'EOS'
#!/bin/sh
[ "${1:-}" != --version ] || { echo "agent 9.9.9"; exit 0; }
{ printf 'AGY_CLI_OSC7501=%s\n' "${AGY_CLI_OSC7501:-}"; printf 'OPENCODE_CONFIG_CONTENT=%s\n' "${OPENCODE_CONFIG_CONTENT:-}"; printf '%s\n' "$@"; } > "$FAKE_AGENT/started.$HYDRA_BRANCH"
[ ! -f "$FAKE_AGENT/first" ] || printf '%b' "$(cat "$FAKE_AGENT/first")"
while :; do
    if [ -f "$FAKE_AGENT/say.$HYDRA_BRANCH" ]; then
        text="$(cat "$FAKE_AGENT/say.$HYDRA_BRANCH")"
        rm -f "$FAKE_AGENT/say.$HYDRA_BRANCH"
        [ "$text" != exit ] || exit 0
        printf '%b' "$text"
    fi
    sleep 0.05
done
EOS
chmod +x "$test_root/bin/codex"
for name in copilot agy gemini opencode aider custom-agent; do cp "$test_root/bin/codex" "$test_root/bin/$name"; done
PATH="$test_root/bin:$PATH"
export PATH

cd "$repo" || exit 1
test_git_repo .
git commit --allow-empty -qm init

echo "Running agent status tests..."
echo "============================="

row() { "$HYDRA_BIN" list --json --no-pr-status | tr '{' '\n' | grep -A1 "\"branch\": \"$1\"" | tr '\n' '{'; }
waits() { row "$1" | sed -n 's/.*"waiting": \(.*\), "complete": .*/\1/p'; }
kind_of() { waits "$1" | sed -n 's/.*"kind":"\([a-z]*\)".*/\1/p'; }
events_of() { cat "$HYDRA_HOME"/state/v2/projects/*/heads/*/events/events.jsonl | grep -c "\"type\":\"$1\",.*\"id\":\"$2\""; }
is_kind() { [ "$(kind_of "$1")" = "$2" ]; }
is_events() { [ "$(events_of "$1" "$2")" = "$3" ]; }
say_to() {
    printf '%s' "$2" > "$FAKE_AGENT/next"
    mv "$FAKE_AGENT/next" "$FAKE_AGENT/say.$1"
}
# Usage: says <head> <text> <kind or empty> <description>
says() {
    say_to "$1" "$2"
    test_with WAIT_FOR_TIMEOUT=15 wait_for "$1 to be '$3'" is_kind "$1" "$3"
    assert_equal "$3" "$(kind_of "$1")" "$4"
}
start() {
    rm -f "$FAKE_AGENT/started.$1"
    "$HYDRA_BIN" spawn "$1" --profile "$2" >"$test_root/spawn.log" 2>&1 || cat "$test_root/spawn.log" >&2
    wait_for "$2 to start" test -s "$FAKE_AGENT/started.$1"
}
# One OSC 7501 report as the agents write it, after its
# drawing: nothing follows the last report of a prompt.
# shellcheck disable=SC1003
st() { printf '\\033[2K\\r\\033]7501;%s\\033\\\\' "$1"; }
bel() { printf '\\033[2K\\r\\033]7501;%s\\007' "$1"; }

"$HYDRA_BIN" init --profile codex --trust >/dev/null

# Codex: the trust question comes before the first prompt.
st 'state=blocked:app=codex:kind=permission:id=startup/trust' > "$FAKE_AGENT/first"
start codex1 codex
rm -f "$FAKE_AGENT/first"
wait_for "the trust question" is_kind codex1 permission
assert_equal permission "$(kind_of codex1)" "what an agent asks while it starts is not missed"
says codex1 "$(st 'state=clear:id=startup/trust')$(st 'state=idle:app=codex')" "" "a trusted folder leaves an empty prompt, which is no wait"
says codex1 "$(st 'state=working:app=codex')$(st 'state=blocked:app=codex:kind=permission')" permission "a Codex approval waits"
assert_contains "$("$HYDRA_BIN" list --no-pr-status)" "needs you" "list says that the head needs the user"
assert_equal null "$(waits codex1 | sed -n 's/.*"detail":\([^,}]*\).*/\1/p')" "a report without a text has no detail"
says codex1 "$(st 'state=working:app=codex')" "" "it ends as soon as the user approves"
says codex1 "$(st 'state=done:app=codex')$(st 'state=done:app=codex')" turn "a finished turn is the user's"
assert_equal terminal "$(waits codex1 | sed -n 's/.*"reply":"\([a-z]*\)".*/\1/p')" "only Claude Code confirms a prompt, so this one is answered in the terminal"
assert_equal terminal_only "$("$HYDRA_BIN" reply codex1 --json -- "go on" | sed -n 's/.*"code": *"\([a-z_]*\)".*/\1/p')" "and hydra reply types nothing"
wait_for "the event" is_events lifecycle.turn-ended codex 1
assert_equal 1 "$(events_of lifecycle.turn-ended codex)" "a repeated report is one event"
says codex1 "$(st 'state=idle:app=codex')$(st 'state=working:app=codex')" "" "the next prompt starts the turn"
says codex1 "$(st 'state=idle:app=codex')" turn "a turn the user stopped is the user's"
assert_equal 1 "$(events_of lifecycle.turn-ended codex)" "and is not an event"
assert_equal 2 "$(events_of lifecycle.waiting codex)" "each wait is one event"
say_to codex1 exit
instance_dir="$(dirname "$(ls "$HYDRA_HOME"/state/v2/projects/*/heads/*/instances/*/launcher)")"
wait_for "Codex to exit" test -f "$instance_dir/agent-exit"
assert_equal null "$(waits codex1)" "an agent that left waits for nothing"

# The same after a resume, which has its own instance.
tmux kill-session -t "$(sed -n 1p "$instance_dir/session")"
rm -f "$FAKE_AGENT/started.codex1"
"$HYDRA_BIN" resume codex1 >/dev/null 2>&1
assert_success $? "a Codex head resumes"
wait_for "Codex to start again" test -s "$FAKE_AGENT/started.codex1"
says codex1 "$(st 'state=blocked:app=codex:kind=question')" question "a resumed head reports its question"
session="$(row codex1 | sed -n 's/.*"session": "\([^"]*\)".*/\1/p')"
waiting_file="$(ls "$HYDRA_HOME"/state/v2/projects/*/heads/*/instances/*/waiting)"
tmux kill-session -t "$session"
wait_for "the reader to end" test ! -e "$waiting_file"
assert_test "a closed pane leaves no record" ! -e "$waiting_file"

# Antigravity: a text with each question, and BEL at the end of a report.
start agy1 agy
assert_contains "$(cat "$FAKE_AGENT/started.agy1")" "AGY_CLI_OSC7501=on" "agy is told that its reports are read"
says agy1 "$(bel 'state=blocked:kind=auth:app=antigravity:msg=U2lnbiBpbiByZXF1aXJlZA==')" question "a sign-in waits"
assert_contains "$(waits agy1)" '"detail":"Sign in required"' "and says so"
says agy1 "$(bel 'state=working:app=antigravity')$(bel 'state=blocked:kind=permission:app=antigravity:title=QWxsIGRvbmU=:msg=QXBwcm92ZSBCYXNoOiB0b3VjaCBtYWRlOyBzbGVlcCA0')" permission "an agy approval waits"
assert_contains "$(waits agy1)" '"detail":"Approve Bash: touch made; sleep 4"' "with the command"
says agy1 "$(bel 'state=working:app=antigravity')$(bel 'state=blocked:kind=question:app=antigravity:msg=V2hpY2ggG1szMW0gY29sb3Vy4oCmCj8=')" question "an agy question waits"
assert_contains "$(waits agy1)" '"detail":"Which [31m colour… ?"' "with its text and no control characters"

# Copilot and a custom profile use the same reports.
start copilot1 copilot
says copilot1 "$(st 'state=working:app=copilot')$(st 'state=blocked:app=copilot:kind=question')" question "a Copilot question waits"
"$HYDRA_BIN" agent init mine --executable "$test_root/bin/custom-agent" >/dev/null
start custom1 mine
says custom1 "$(st 'state=blocked:kind=permission')" permission "a custom agent that reports is heard"

# Gemini: titles, padded to a fixed width.
start gemini1 gemini
says gemini1 '\033]0;◇  Ready (repo)      \007\033[2K\033]0;✦  Working… (repo)   \007\033[2K\033]0;✋  Action Required (repo)  \007' permission "a Gemini approval waits"
says gemini1 '\033]0;✦  Working… (repo)   \007' "" "and ends when it is given"
says gemini1 '\033]0;◇  Ready (repo)      \007' turn "a Gemini turn ends"

# Text that only looks like a question, and agents that do not report.
start aider1 aider
say_to aider1 "$(st 'state=blocked:kind=permission')Allow this command? (Y)es/(N)o"
wait_for "aider to have written it" test ! -e "$FAKE_AGENT/say.aider1"
assert_equal null "$(waits aider1)" "an agent without reports is never said to wait"
HYDRA_NO_AGENT_HOOKS=1 "$HYDRA_BIN" spawn quiet --profile agy >/dev/null 2>&1
wait_for "agy to start" test -s "$FAKE_AGENT/started.quiet"
assert_contains "$(cat "$FAKE_AGENT/started.quiet")" "AGY_CLI_OSC7501=
" "HYDRA_NO_AGENT_HOOKS starts agy as it is"
assert_equal 0 "$(tmux list-panes -a -F '#{pane_pipe} #{session_name}' | grep -c '^1 .*quiet')" "and reads nothing"

# An agent typed after configured startup commands is read as well.
mkdir -p .hydra
printf 'startup:\n  - ":"\n' > .hydra/config.yml
"$HYDRA_BIN" init --profile codex --trust >/dev/null 2>&1
start typed1 codex
says typed1 "$(st 'state=blocked:app=codex:kind=permission')" permission "an agent that was typed into a shell is heard"
rm -rf .hydra

# OpenCode: the plugin, run by Node.js as OpenCode's own runtime would.
start opencode1 opencode
plugin="$(ls "$HYDRA_HOME"/state/v2/projects/*/heads/*/instances/*/opencode-plugin.js)"
assert_equal 600 "$(test_file_mode "$plugin")" "the plugin is private"
if command -v node >/dev/null 2>&1; then
    cat > "$test_root/host.mjs" <<'EOS'
import { existsSync, readFileSync, rmSync } from "node:fs";
const url = JSON.parse(process.argv[2]).plugin[0];
const hooks = await (await import(url)).HydraStatus({});
const timer = setInterval(async () => {
  const file = process.argv[3];
  if (!existsSync(file)) return;
  const text = readFileSync(file, "utf8");
  rmSync(file);
  if (text === "exit") { clearInterval(timer); return; }
  for (const [type, properties] of JSON.parse(text)) await hooks.event({ event: { type, properties } });
}, 30);
EOS
    cp "$plugin" "$plugin.mjs"
    config="$(sed -n 's/^OPENCODE_CONFIG_CONTENT=//p' "$FAKE_AGENT/started.opencode1" | sed 's/\.js"/.js.mjs"/')"
    node "$test_root/host.mjs" "$config" "$test_root/events" &
    host=$!
    # Usage: emits <events JSON> <kind or empty> <description>
    emits() {
        printf '%s' "$1" > "$test_root/events.next"
        mv "$test_root/events.next" "$test_root/events"
        test_with WAIT_FOR_TIMEOUT=15 wait_for "opencode1 to be '$2'" is_kind opencode1 "$2"
        assert_equal "$2" "$(kind_of opencode1)" "$3"
    }
    busy='["session.status",{"sessionID":"s","status":{"type":"busy"}}]'
    idle='["session.status",{"sessionID":"s","status":{"type":"idle"}}],["session.idle",{"sessionID":"s"}]'
    emits "[$busy,$busy,[\"permission.asked\",{\"id\":\"per_1\",\"sessionID\":\"s\",\"permission\":\"bash\",\"patterns\":[\"touch made\"],\"metadata\":{\"command\":\"touch \\\"made\\\";\\nsleep 4\"}}]]" permission "an OpenCode approval waits"
    assert_contains "$(waits opencode1)" '"detail":"bash: touch \"made\"; sleep 4"' "with the command"
    emits "[[\"question.asked\",{\"id\":\"que_1\",\"sessionID\":\"s\",\"questions\":[{\"question\":\"Which colour?\"}]}],[\"permission.replied\",{\"sessionID\":\"s\",\"requestID\":\"per_1\",\"reply\":\"once\"}]]" question "an answer ends its own wait only"
    emits "[[\"question.replied\",{\"sessionID\":\"s\",\"requestID\":\"que_1\"}],[\"session.created\",{\"sessionID\":\"c\",\"info\":{\"id\":\"c\",\"parentID\":\"s\"}}],[\"session.idle\",{\"sessionID\":\"c\"}]]" "" "a subagent that ends is not the end of the turn"
    emits "[$idle]" turn "an OpenCode turn ends"
    wait_for "the event" is_events lifecycle.turn-ended opencode 1
    emits "[$busy]" "" "the next prompt starts a turn"
    emits "[[\"session.error\",{\"sessionID\":\"s\",\"error\":{\"name\":\"MessageAbortedError\"}}],$idle]" turn "a stopped turn is the user's"
    assert_equal 1 "$(events_of lifecycle.turn-ended opencode)" "and is not an event"
    printf exit > "$test_root/events.next"
    mv "$test_root/events.next" "$test_root/events"
    wait "$host"
    assert_success $? "the plugin does not keep OpenCode from exiting"
    wait_for "the record to go" is_kind opencode1 ""
    assert_equal "" "$(kind_of opencode1)" "OpenCode that left waits for nothing"
else
    printf 'SKIP OpenCode plugin: node unavailable\n'
fi
OPENCODE_CONFIG_CONTENT='{}' "$HYDRA_BIN" spawn --dry-run dry --profile opencode | grep -q 'OPENCODE_CONFIG_CONTENT='
assert_failure $? "a configuration the user passes to OpenCode is not replaced"
"$HYDRA_BIN" spawn --dry-run dry --profile opencode | grep -q 'OPENCODE_CONFIG_CONTENT='
assert_success $? "a dry run shows the plugin"

# The last report arrives while the agent is silent and its pane stays open, in
# whatever pieces, and with either end.
ids="$(printf '%s\n' "$waiting_file" | sed 's|.*/projects/\([^/]*\)/heads/\([^/]*\)/instances/.*|\1 \2|')"
rm -f "$FAKE_AGENT/started.codex1"
"$HYDRA_BIN" resume codex1 >/dev/null 2>&1
wait_for "Codex to start again" test -s "$FAKE_AGENT/started.codex1"
record="$HYDRA_HOME/state/v2/projects/${ids% *}/heads/${ids#* }"
instance="$(sed -n 1p "$record/current-instance")"
record="$record/instances/$instance/waiting"
row_is() { [ "$(cut -f2- "$record" 2>/dev/null)" = "$1" ]; }
for ending in "codex st" "agy bel" "mine st" "mine bel"; do
    mkfifo "$test_root/pane"
    # shellcheck disable=SC2086 # two IDs
    "$HYDRA_BIN" adapter agent-output "${ending% *}" $ids "$instance" < "$test_root/pane" &
    exec 9> "$test_root/pane"
    rm -f "$test_root/pane"
    printf 'noise%b' "$("${ending#* }" 'state=working:app=a')\\033]0;✋  Action Required (x)\\007" >&9
    for piece in 'state=blo' 'cked:kind=question:id=a b:m' 'sg=w6k='; do printf '%s' "${opened-$(printf '\033]7501;')}$piece" >&9; opened=""; sleep 0.05; done
    unset opened
    # shellcheck disable=SC1003 # ends as Codex ends it
    if [ "${ending#* }" = st ]; then printf '\033\\' >&9; else printf '\007' >&9; fi
    test_with WAIT_FOR_TIMEOUT=10 wait_for "${ending% *} to be heard" row_is "$(printf 'question\tstatus/a_b\té')"
    assert_equal "$(printf 'question\tstatus/a_b\té')" "$(cut -f2- "$record")" "a report of ${ending% *} (${ending#* }) in pieces is heard at once"
    printf '%b' "$("${ending#* }" 'state=nonsense')$("${ending#* }" 'state=error')" >&9
    test_with WAIT_FOR_TIMEOUT=10 wait_for "the end of the turn" row_is "$(printf 'question\tstatus/a_b\té\nturn\tstatus/turn\t-')"
    assert_success $? "an error ends the turn, and what is no state is passed over"
    exec 9>&-
    wait
    assert_test "the end of the output ends every wait" ! -e "$record"
done

test_summary

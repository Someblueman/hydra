#!/bin/sh
# The Settings screen on a real repository: what `hydra tui --settings-data`
# says is set, and settings changed in the control centre that the commands
# then report, without one typed command.

HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
tui="${HYDRA_TUI_BIN:-$(cd "$(dirname "$0")/.." && pwd)/build/hydra-tui}"
if ! command -v tmux >/dev/null 2>&1 || [ ! -x "$tui" ]; then
    printf 'SKIP tui settings: tmux or the native TUI is unavailable\n'
    exit 0
fi
# A short private socket path: macOS rejects long socket paths.
test_root="$(mktemp -d /tmp/hydra-settings.XXXXXX)"
export HYDRA_HOME="$test_root/home" HYDRA_NONINTERACTIVE=1 HYDRA_TUI_BIN="$tui" TMUX_TMPDIR="$test_root/tmux"
unset TMUX HYDRA_STATE_V2_ROOT HYDRA_TUI_THEME HYDRA_TUI_MOTION HYDRA_TUI_KEYS HYDRA_PR_REFRESH_SECONDS \
    HYDRA_HEAD_ID HYDRA_INSTANCE_ID HYDRA_WORKFLOW_STEP
repo="$test_root/shop"
mkdir "$TMUX_TMPDIR" "$test_root/bin" "$repo"

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

cleanup() {
    tmux kill-server 2>/dev/null || : # This test's private socket only.
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

for agent in claude codex aider; do
    printf '#!/bin/sh\necho 1.0\n' > "$test_root/bin/$agent"
    chmod +x "$test_root/bin/$agent"
done
PATH="$test_root/bin:$PATH"
export PATH
cd "$repo" || exit 1
test_git_repo .
git commit -q --allow-empty -m init

echo "Running settings screen tests..."
echo "================================"

data() { "$HYDRA_BIN" tui --settings-data; }
row() { printf '%s\t%s\t%s' "$@"; }

fresh="$(data)"
assert_equal "$(printf 'HYDRA_SETTINGS\t1')" "$(printf '%s\n' "$fresh" | head -n 1)" "the settings are a versioned document"
assert_equal END "$(printf '%s\n' "$fresh" | tail -n 1)" "with an end, so that a cut one is noticed"
assert_contains "$fresh" "$(row P new shop)" "a repository Hydra does not know is a new project"
assert_contains "$fresh" "$(row A heads aider)" "an agent found here can start tasks"
assert_not_contains "$fresh" "$(row A steps aider)" "but one without a headless mode does no steps"
assert_contains "$fresh" "$(row A steps codex)" "and one with it does"
assert_not_contains "$fresh" "$(row A heads gemini)" "an agent that is not installed is not offered"
if [ -n "${HYDRA_FLEET_BIN:-}" ] || [ -x "$(dirname "$HYDRA_BIN")/../build/hydra-fleet" ]; then policy=yes; else policy=; fi
[ -z "$policy" ] || assert_contains "$fresh" "$(row V plan.minutes 120)" "the plan policy it would start with is shown"
assert_test "reading registers and writes nothing" ! -e .git/hydra/default-profile -a ! -e "$HYDRA_HOME/tui"
assert_not_contains "$(cd / && data)" "$(printf 'P\t')" "outside a repository there are no project settings"

"$HYDRA_BIN" tui --set theme pink >/dev/null 2>&1
assert_failure $? "a theme that does not exist is refused"
"$HYDRA_BIN" tui --set pull-requests 86401 >/dev/null 2>&1
assert_failure $? "and an interval past a day"
"$HYDRA_BIN" tui --set height 3 >/dev/null 2>&1
assert_failure $? "and a setting that does not exist"
"$HYDRA_BIN" tui --set motion off && assert_contains "$(data)" "$(row V tui.motion off)" "a saved setting is kept"
"$HYDRA_BIN" tui --set motion default && assert_contains "$(data)" "$(printf 'V\ttui.motion\t\n')" "and given back to its default"

# The control centre in a tmux window of its own.
# Each step needs the one before it, so the first that fails ends the test.
soon() { wait_for "$@" || { view; exit 1; }; }
view() { tmux -u capture-pane -p -t "=view:0.0"; }
says() { view | grep -qF -- "$1"; }
lacks() { ! says "$1"; }
press() { tmux send-keys -t "=view:0.0" "$@"; }
# select_setting <name>: moves down to it, as shown by the title beside the list.
select_setting() {
    press PgUp PgUp PgUp
    for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23; do
        sleep 0.1
        if view | sed -n 3p | grep -qF -- " $1 "; then return 0; fi
        press Down
    done
    view; echo "no setting '$1'"; exit 1
}
start() { LC_ALL=C.UTF-8 tmux -u new-session -d -s view -x 140 -y 40 "cd '$repo' && LC_ALL=C.UTF-8 '$HYDRA_BIN' tui $*"; }
start
soon "the control centre" says "5 Settings"
press 5
soon "the settings" says "Agents in shop"
soon "an agent that nobody chose" says "not chosen"

select_setting "New tasks"
press Enter
soon "the agents" says "decide each time"
press Right Right
sleep 0.2
press Enter
soon "the chosen agent" says "New tasks: claude"
assert_equal claude "$(sed -n 1p "$HYDRA_HOME/agents/default-profile")" "the agent for new tasks is the default for every project"

select_setting "Alerts on your phone"
press Enter
soon "the alerts" says "Alerts on your phone: on, https://ntfy.sh/hydra-"
assert_test "alerts are turned on" -s "$HYDRA_HOME/phone/on"
press Enter
soon "the alerts again" says "Alerts on your phone: off"
assert_test "and off, with the address kept" ! -e "$HYDRA_HOME/phone/on" -a -s "$HYDRA_HOME/phone/address"

# The first project setting registers the project.
select_setting "When an agent needs you"
press Enter
soon "the notification" says "When an agent needs you: on"
assert_equal "lifecycle.waiting desktop 60" "$(cat .git/hydra/notifications)" "a notification is turned on"
assert_contains "$(data)" "$(row P registered shop)" "and the project is registered"
press Enter
soon "the notification again" says "When an agent needs you: off"
assert_test "and turned off" ! -s .git/hydra/notifications

select_setting "Agent runs at once"
press Enter
soon "its form" says "0 to 1000"
press BSpace 3 Enter
soon "the limit" says "Agent runs at once: 3"
assert_equal 3 "$(sed -n 's/^host_limit=//p' "$HYDRA_HOME/admission/policy")" "a run limit is set"
select_setting "Disk space to keep free"
press Enter
soon "its form" says "0 to 100000"
press BSpace 5 Enter
soon "the floor" says "Disk space to keep free: 5 GB"
assert_equal "host_limit=3 disk_floor_kb=5242880 queue_limit=128 " \
    "$(grep -E '^(host_limit|disk_floor_kb|queue_limit)=' "$HYDRA_HOME/admission/policy" | tr '\n' ' ')" "and the others keep their value"

if [ -n "$policy" ]; then
    select_setting "Steps at once"
    press Enter
    soon "its form" says "1 to 16"
    press BSpace 9 9 Enter
    soon "the bound" says "A whole number from 1 to 16"
    press BSpace BSpace 4 Enter
    soon "the steps" says "Steps at once: 4"
    select_setting "Tools"
    press Enter
    soon "its form" says "Remove"
    press n p m Tab Right
    sleep 0.2
    press Enter
    soon "the tools" says "Tools: git, make, npm"
    policy_now="$("$HYDRA_BIN" plan policy)"
    assert_contains "$policy_now" "Tools: git, make, npm" "one tool is added and another removed"
    assert_contains "$policy_now" "steps at a time: 4" "and the steps at once are in the plan policy"
    # What a command refuses is said and changes nothing.
    select_setting "Tools"
    press Enter
    soon "its form" says "Remove"
    press -l 'not a tool'
    press Enter
    soon "the refusal" says "The setting was not changed"
    press Enter
    soon "the settings again" says "git, make, npm"
fi

select_setting "Colours"
press Enter
soon "the colours" says "the terminal's own"
press Right
sleep 0.2
press Enter
soon "the light theme" says "Colours: light"
select_setting "Animation"
press Enter
soon "a still screen" says "Animation: off"
press q
soon "Hydra to close" sh -c '! tmux has-session -t =view 2>/dev/null'

# They are read again the next time; an environment variable goes first.
export HYDRA_TUI_THEME=dark
tmux kill-server 2>/dev/null || :
start --view settings
soon "the settings after a restart" says "Agents in shop"
soon "the saved colours" says "light"
select_setting "Colours"
soon "what decides instead" says "HYDRA_TUI_THEME"
assert_success 0 "a variable that goes before a saved setting is named"

# A change made elsewhere shows after Ctrl-R.
"$HYDRA_BIN" agent default codex >/dev/null
press C-r
soon "the change from outside" says "codex"
press q
soon "Hydra to close again" sh -c '! tmux has-session -t =view 2>/dev/null'

test_summary

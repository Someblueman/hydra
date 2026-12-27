#!/bin/sh
# The diff page on a real repository: what `hydra tui --diff-data` says about a
# head, and notes written in the control centre that reach the agent. The agent
# is a stand-in for Claude Code that draws a prompt and logs what is typed.

HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
tui="${HYDRA_TUI_BIN:-$(cd "$(dirname "$0")/.." && pwd)/build/hydra-tui}"
if ! command -v tmux >/dev/null 2>&1 || [ ! -x "$tui" ]; then
    printf 'SKIP tui diff: tmux or the native TUI is unavailable\n'
    exit 0
fi
# A short private socket path: macOS rejects long socket paths.
test_root="$(mktemp -d /tmp/hydra-diff.XXXXXX)"
export HYDRA_HOME="$test_root/home" HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1 HYDRA_TUI_BIN="$tui" HYDRA_TUI_MOTION=off
export FAKE_CLAUDE="$test_root/fake" TMUX_TMPDIR="$test_root/tmux"
unset TMUX HYDRA_NO_AGENT_HOOKS HYDRA_STATE_V2_ROOT
repo="$test_root/repo"
mkdir "$TMUX_TMPDIR" "$test_root/bin" "$repo" "$FAKE_CLAUDE"

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

cleanup() {
    tmux kill-server 2>/dev/null || : # This test's private socket only.
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

cat > "$test_root/bin/claude" <<'EOF2'
#!/bin/sh
if [ "${1:-}" = --version ]; then echo "2.1.358 (Claude Code)"; exit 0; fi
while [ $# -gt 0 ]; do [ "$1" != --settings ] || settings="$2"; shift; done
while :; do
    printf '\033[2J\033[H'; cat "$FAKE_CLAUDE/screen"
    [ -e "$FAKE_CLAUDE/settings" ] || { printf '%s\n' "$settings" > "$FAKE_CLAUDE/settings.next"; mv "$FAKE_CLAUDE/settings.next" "$FAKE_CLAUDE/settings"; }
    IFS= read -r line || exit 0
    printf '%s\n' "$line" >> "$FAKE_CLAUDE/typed"
    sh "$FAKE_CLAUDE/submit"
done
EOF2
chmod +x "$test_root/bin/claude"
PATH="$test_root/bin:$PATH"
export PATH
rule="$(printf '\342\224\200\342\224\200\342\224\200')"
printf 'said something\n%s\n\342\235\257\302\240' "$rule" > "$FAKE_CLAUDE/screen"
: > "$FAKE_CLAUDE/submit"

cd "$repo" || exit 1
test_git_repo .
printf 'one\ntwo\nthree\n' > kept.sh
printf 'old\n' > gone.txt
printf 'ignored\n' > .gitignore
git add . && git commit -qm init
main="$(git symbolic-ref --short HEAD)"

echo "Running diff page tests..."
echo "=========================="

"$HYDRA_BIN" init --profile claude --trust >/dev/null
"$HYDRA_BIN" spawn work >/dev/null 2>&1
wait_for "the agent to start" test -s "$FAKE_CLAUDE/settings"
listed="$("$HYDRA_BIN" list --json --no-pr-status)"
session="$(printf '%s\n' "$listed" | sed -n 's/.*"session": "\([^"]*\)".*/\1/p' | head -n 1)"
tree="$(git worktree list --porcelain | sed -n 's/^worktree //p' | sed -n 2p)"

data() { "$HYDRA_BIN" tui --diff-data "$1"; }
untouched="$(data work)"
assert_contains "$untouched" "$(printf 'BASE\t%s\t%s\nPATCH\twhole' "$(git rev-parse HEAD)" "$main")" "a head without changes names what it is compared with"
assert_not_contains "$untouched" "diff --git" "and has no files"

printf 'one\ntwo changed\nthree\n' > "$tree/kept.sh"
printf 'new\n' > "$tree/a new file.txt"
printf 'x\n' > "$tree/ignored"
rm "$tree/gone.txt"
printf 'committed\n' > "$tree/done.txt"
git -C "$tree" add done.txt && git -C "$tree" commit -qm "done"
before="$(git -C "$tree" status --porcelain)"
changed="$(data work)"
assert_contains "$changed" "+two changed" "a changed line is there"
assert_contains "$changed" "+committed" "and what the agent committed"
assert_contains "$changed" "+++ b/a new file.txt" "and a file git does not know yet"
assert_contains "$changed" "deleted file mode" "and one it removed"
assert_not_contains "$changed" "b/ignored" "but nothing that is ignored"
assert_equal "$before" "$(git -C "$tree" status --porcelain)" "the agent's index stays as it was"
mkdir "$tree/nested"
git -C "$tree/nested" init -q
beside="$(data work)"
assert_contains "$beside" "+++ b/a new file.txt" "a repository without a commit in the worktree hides no other new file"
assert_contains "$beside" "$(printf 'LEFT\t1\tnested/')" "and is named as left out"
rm -rf "$tree/nested"
index="$(git -C "$tree" rev-parse --git-path index)"
cp "$index" "$test_root/index"
printf 'garbage' > "$index"
assert_contains "$(data work)" "$(printf 'ERROR\tgit could not compare the files: ')" "a git that fails is not taken for no changes"
cp "$test_root/index" "$index"
git -C "$tree" config diff.noprefix true
git -C "$tree" config color.ui always
assert_equal "$changed" "$(data work)" "the user's git settings do not change it"
assert_contains "$(data nobody)" "$(printf 'ERROR\tHydra has no record')" "an unknown head is said to be one"

# The control centre in a tmux window of its own.
# Each step needs the one before it, so the first that fails ends the test.
soon() { wait_for "$@" || { view; exit 1; }; }
view() { tmux -u capture-pane -p -t "=view:0.0"; }
says() { view | grep -qF -- "$1"; }
press() { tmux send-keys -t "=view:0.0" "$@"; }
agent_shows() { tmux -u capture-pane -p -J -t "=$session:0.0" | grep -qF -- "$1"; }
LC_ALL=C.UTF-8 tmux -u new-session -d -s view -x 140 -y 40 "cd '$repo' && LC_ALL=C.UTF-8 '$HYDRA_BIN' tui"
soon "the head on screen" says work
press d
soon "the diff" says "4 files"
press ']' ']' ']'
soon "the changed file" says "two changed"
press c
soon "the note's box" says "Your note"
press -l 'q: why this?'
press Enter
soon "the note" says "not sent"
assert_contains "$(view)" "q: why this?" "a note takes the keys of the page as text"
press q
soon "Hydra to close" sh -c '! tmux has-session -t =view 2>/dev/null'
LC_ALL=C.UTF-8 tmux -u new-session -d -s view -x 140 -y 40 "cd '$repo' && LC_ALL=C.UTF-8 '$HYDRA_BIN' tui"
soon "the head on screen again" says work
press d
soon "the note after a restart" says "1 note not sent"

# An agent at work finds the notes in its prompt, not yet sent.
press S
soon "the notes in the prompt" agent_shows "why this?"
agent_shows "kept.sh:2"
assert_success $? "the note names its file and line"
assert_test "nothing is sent without the user" ! -s "$FAKE_CLAUDE/typed"
press Enter
soon "Enter to send them" test -s "$FAKE_CLAUDE/typed"
assert_equal 1 "$(wc -l < "$FAKE_CLAUDE/typed" | tr -d ' ')" "as one message"

# An agent whose turn is over gets them at once.
settings="$(cat "$FAKE_CLAUDE/settings")"
command_of() { sed -n "s/.*\"$1\":\\[{\"hooks\":\\[{\"type\":\"command\",\"command\":\"\\([^\"]*\\)\".*/\\1/p" "$settings" | sed 's/\\\\/\\/g'; }
printf '%s' '{"hook_event_name":"UserPromptSubmit"}' > "$FAKE_CLAUDE/submit.json"
command_of UserPromptSubmit > "$FAKE_CLAUDE/submit.sh"
# shellcheck disable=SC2016 # expanded when the stand-in runs it
printf 'cd / && sh -c "$(cat "$FAKE_CLAUDE/submit.sh")" < "$FAKE_CLAUDE/submit.json"\n' > "$FAKE_CLAUDE/submit"
: > "$FAKE_CLAUDE/typed"
printf '%s' '{"session_id":"s","cwd":"/","permission_mode":"default","hook_event_name":"Stop","background_tasks":[]}' | (cd / && sh -c "$(command_of Stop)")
press 'C-]'
press d
soon "the page again" says "4 files"
press ']' ']' ']'
soon "the sent note" says "sent"
press c
soon "the sent note to edit" says "Your note"
press -l ' Now.'
press Enter
soon "the changed note to be unsent" says "1 note not sent"
soon "the finished turn to be seen" sh -c "'$HYDRA_BIN' list --json --no-pr-status | grep -q '\"reply\":\"prompt\"'"
soon "the turn in Hydra" says "Inbox 1"
press S
soon "the message" grep -q 'why this? Now.' "$FAKE_CLAUDE/typed"
soon "the note to be marked" sh -c "! tmux -u capture-pane -p -t =view:0.0 | grep -q 'not sent'"
assert_test "it keeps its lines" "$(wc -l < "$FAKE_CLAUDE/typed")" -gt 3
says "4 files"
assert_success $? "and the page stays"

test_summary

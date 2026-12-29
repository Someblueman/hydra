#!/bin/sh
# Tokens and account limits of interactive Claude Code and Codex heads: read
# from session files in the form the real programs write them, kept as sums
# when a turn ends, and shown in the statistics. Nothing here needs an account.

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HYDRA_BIN="$ROOT/bin/hydra"
core="$ROOT/build/hydra-core"
if ! command -v tmux >/dev/null 2>&1; then
    printf 'SKIP agent usage: tmux unavailable\n'
    exit 0
fi
# A short private socket path: macOS rejects long socket paths.
test_root="$(mktemp -d /tmp/hydra-usage.XXXXXX)"
test_root="$(cd "$test_root" && pwd -P)"
repo="$test_root/it's a repo"
export HYDRA_HOME="$test_root/it's home" HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1
export FAKE_AGENT="$test_root/agent" CLAUDE_CONFIG_DIR="$test_root/claude" CODEX_HOME="$test_root/codex"
TMUX_TMPDIR="$test_root/tmux"
export TMUX_TMPDIR
unset TMUX HYDRA_NO_AGENT_HOOKS HYDRA_STATE_V2_ROOT
mkdir -p "$TMUX_TMPDIR" "$test_root/bin" "$repo" "$FAKE_AGENT" "$CLAUDE_CONFIG_DIR" "$CODEX_HOME/sessions/2026"

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

cleanup() {
    tmux kill-server 2>/dev/null || : # This test's private socket only.
    # Codex's reader notices that its pane is gone a moment later.
    test_with WAIT_FOR_TIMEOUT=10 wait_for "the test directory to go" rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

echo "Running agent usage tests..."
echo "============================"
tab="$(printf '\t')"
rows() { tr '\t\n' ' /' | sed 's|/$||'; }

# ---- hydra-core: session files to sums ----
answer() { printf '{"type":"assistant","timestamp":"%s","message":{"id":"%s","content":[{"type":"text","text":"\\"usage\\":{ }]"}],"usage":{"input_tokens":%s,"cache_creation_input_tokens":%s,"cache_read_input_tokens":%s,"output_tokens":%s}}}\n' "$@"; }
{
    answer 2026-12-26T08:59:59.000Z msg_0 9 9 9 9
    printf '{"type":"user","timestamp":"2026-12-26T10:00:00.000Z","message":{"id":"msg_u","usage":{"input_tokens":5}}}\nnot json "usage"\n'
    answer 2026-12-26T10:00:01.000Z msg_1 3 10 100 1
    answer 2026-12-26T10:00:03.000Z msg_1 3 10 100 50
    answer 2026-12-26T12:30:00.000Z msg_2 1 0 200 7
    answer 2026-12-26T12:31:00.000Z msg_3 1 0 0 1 | cut -c1-120
} > "$test_root/c.jsonl"
start=1798275600 # 2026-12-26T09:00:00Z
assert_equal "D $((start + 3600)) 113 100 50/D $((start + 10800)) 201 200 7" "$("$core" agent-usage claude $start / "$test_root/c.jsonl" | rows)" \
    "Claude Code: an answer on two lines counts once, by its last; earlier use and a cut off line do not"

count() { printf '{"timestamp":"%s","type":"event_msg","payload":{"type":"token_count","info":{"total_token_usage":{"input_tokens":%s,"cached_input_tokens":%s,"output_tokens":%s}},"rate_limits":%s}}\n' "$@"; }
rollout() {
    printf '{"timestamp":"%s","type":"session_meta","payload":{"id":"a","cwd":"%s"}}\n' "$2" "$1"
    printf '{"timestamp":"%s","type":"event_msg","payload":{"type":"token_count","info":null,"rate_limits":{"primary":{"used_percent":12.6,"window_minutes":300,"resets_at":1798293600},"secondary":null}}}\n' "$2"
    count "$2" 1000 400 30 '{"primary":{"used_percent":14.0,"window_minutes":300,"resets_at":1798293600},"secondary":{"used_percent":88,"window_minutes":10080,"resets_at":1798693600}}'
    count "$3" 1500 800 40 null
}
rollout /w 2026-12-26T09:10:00.000Z 2026-12-26T10:10:00.000Z > "$test_root/x.jsonl"
assert_equal "D $start 1000 400 30/D $((start + 3600)) 500 400 10/L $((start + 600)) 300 14 1798293600/L $((start + 600)) 10080 88 1798693600" \
    "$("$core" agent-usage codex $start /w "$test_root/x.jsonl" | rows)" "Codex: running totals become what each hour used, with the newest limits"
assert_equal "D $((start + 3600)) 500 400 10" "$("$core" agent-usage codex $((start + 1800)) /w "$test_root/x.jsonl" | rows | sed 's|/L.*||')" \
    "Codex: what a resumed session used before is left out"
assert_equal "" "$("$core" agent-usage codex $start /other "$test_root/x.jsonl" | grep '^D')" "Codex: a session of another directory does not count"
# Of a long session of another directory only the end is read, for the limits.
# A window that only the middle names shows whether the middle was read.
long() { # Usage: long <directory> <limits at the beginning> <limits at the end>
    printf '{"timestamp":"2026-12-26T09:10:00.000Z","type":"session_meta","payload":{"id":"a","cwd":"%s"}}\n' "$1"
    count 2026-12-26T09:20:00.000Z 1000 400 30 "$2"
    awk 'BEGIN { for (i = 0; i < 6000; i++) printf "{\"type\":\"response_item\",\"payload\":{\"text\":\"%0100d\"}}\n", i }'
    count 2026-12-26T10:20:00.000Z 1500 800 40 "$3"
}
hour='{"primary":{"used_percent":50,"window_minutes":60,"resets_at":1798293600},"secondary":null}'
week='{"primary":{"used_percent":7,"window_minutes":10080,"resets_at":1798693600},"secondary":null}'
long /other "$hour" "$week" > "$test_root/other.jsonl"
long /other "$hour" null > "$test_root/early.jsonl"
long /w "$hour" "$week" > "$test_root/own.jsonl"
assert_equal "L $((start + 4800)) 10080 7 1798693600" "$("$core" agent-usage codex $start /w "$test_root/other.jsonl" | rows)" \
    "Codex: of a long session of another directory only the end is read"
assert_equal "L $((start + 1200)) 60 50 1798293600" "$("$core" agent-usage codex $start /w "$test_root/early.jsonl" | rows)" \
    "Codex: all of it is read when its end names no limits"
for order in "other own x" "x other own" "own x other"; do
    set --
    for name in $order; do set -- "$@" "$test_root/$name.jsonl"; done
    assert_equal "D $start 2000 800 60/D $((start + 3600)) 1000 800 20/L $((start + 4800)) 10080 7 1798693600" \
        "$("$core" agent-usage codex $start /w "$@" | rows | sed 's|/L [0-9]* 300 [^/]*||; s|/L [0-9]* 60 [^/]*||')" \
        "Codex: every session of this directory counts in full, whichever comes first ($order)"
done

"$core" agent-usage claude $start / "$test_root/none.jsonl" >/dev/null 2>&1
assert_failure $? "a file that is missing is an error"
"$core" agent-usage other $start / "$test_root/c.jsonl" >/dev/null 2>&1
assert_failure $? "so is an agent it does not know"

status='{"model":{"id":"m"},"rate_limits":{"five_hour":{"used_percentage":41.6,"resets_at":1798293600},"seven_day":{"used_percentage":130,"resets_at":1798693600}}}'
assert_equal "300 42 1798293600/10080 100 1798693600" "$(printf '%s' "$status" | "$core" agent-limits claude | cut -f3- | rows)" "Claude Code's status input gives both windows"
assert_equal "" "$(printf '{"model":{}}' | "$core" agent-limits claude)" "without limits there are no rows"

limit() { printf 'L\t%s\t%s\t%s\t%s\n' "$@"; }
assert_equal "L 200 300 95 5000/L 300 10080 7 900000" "$({ limit 200 300 95 5000; limit 100 10080 9 800000; limit 400 300 20 4998; limit 300 10080 7 900000; echo junk; } | "$core" agent-limits merge | rows)" \
    "of several reports the later window counts, and in one window the higher use"
assert_equal "L 400 300 20 5000" "$({ limit 200 300 20 5000; limit 400 300 20 5000; } | "$core" agent-limits merge | rows)" "the same report again is a newer one"

# ---- a head with Claude Code ----
for agent in claude codex; do
    cat > "$test_root/bin/$agent" <<'EOS'
#!/bin/sh
[ "${1:-}" != --version ] || { echo "2.1.358 (Claude Code)"; exit 0; }
pwd -P > "$FAKE_AGENT/cwd"
printf '%s\n' "$@" > "$FAKE_AGENT/next" && mv "$FAKE_AGENT/next" "$FAKE_AGENT/args"
while [ ! -e "$FAKE_AGENT/say" ]; do sleep 0.1; done
# shellcheck disable=SC1003 # ends as Codex ends it
printf '\033]7501;state=done\033\\'
exec cat
EOS
    chmod +x "$test_root/bin/$agent"
done
PATH="$test_root/bin:$PATH"
export PATH
cd "$repo" || exit 1
test_git_repo .
git commit --allow-empty -qm init
"$HYDRA_BIN" init --profile claude --trust >/dev/null
# shellcheck disable=SC2016 # for the status line to expand
printf '{"statusLine":{"type":"command","command":"printf \\"mine %%s\\" \\"$(cat | wc -c | tr -d \\" \\")\\"","padding":2}}' > "$CLAUDE_CONFIG_DIR/settings.json"
"$HYDRA_BIN" spawn talks >/dev/null 2>&1
assert_success $? "a Claude Code head spawns"
wait_for "the agent to start" test -s "$FAKE_AGENT/args"
settings="$(sed -n '/^--settings$/{n;p;}' "$FAKE_AGENT/args")"
if command -v python3 >/dev/null 2>&1; then
    python3 -c 'import json,sys; s=json.load(open(sys.argv[1]))["statusLine"]; assert s["type"]=="command" and s["padding"]==2' "$settings"
    assert_success $? "its settings carry a status line with the options of the user's own"
fi
line="$(sed -n 's/.*"statusLine":{"type":"command","command":"\([^"]*\)".*/\1/p' "$settings" | sed 's/\\\\/\\/g')"
status_line() { printf '%s' "$status" | sh -c "$line"; }
assert_equal "mine $((${#status} + 1))" "$(status_line)" "the status line shows the user's own, given the same input"
assert_equal "300 42 1798293600/10080 100 1798693600" "$(cut -f3- "$HYDRA_HOME/limits/claude" | rows)" "and keeps the limits"
assert_equal 600 "$(test_file_mode "$HYDRA_HOME/limits/claude")" "in a private file"
printf '%s' "$status" | sed 's/41.6/12/' | sh -c "$line" >/dev/null
assert_equal "300 42 1798293600/10080 100 1798693600" "$(cut -f3- "$HYDRA_HOME/limits/claude" | rows)" "an idle agent that still knows an older use does not put it back"
rm "$CLAUDE_CONFIG_DIR/settings.json"
assert_equal "" "$(status_line)" "without a status line of their own the user sees nothing new"
mkdir "$(cat "$FAKE_AGENT/cwd")/.claude"
printf '{"statusLine":{"type":"command","command":"echo project"}}' > "$(cat "$FAKE_AGENT/cwd")/.claude/settings.json"
assert_equal project "$(status_line)" "a status line of the project is found as well"

now="$(date -u +%Y-%m-%dT%H:%M:%S.000Z)"
transcript="$test_root/claude/projects/p/5b0c-1.jsonl"
mkdir -p "${transcript%.jsonl}/subagents"
answer "$now" msg_1 3 10 100 50 > "$transcript"
answer "$now" msg_9 7 0 0 5 > "${transcript%.jsonl}/subagents/agent-1.jsonl"
hook="$(sed -n 's/.*"Stop":\[{"hooks":\[{"type":"command","command":"\([^"]*\)".*/\1/p' "$settings" | sed 's/\\\\/\\/g')"
stop() { printf '{"session_id":"s","transcript_path":"%s","hook_event_name":"Stop","background_tasks":[]}' "$1" | (cd / && sh -c "$hook"); }
tokens() { "$HYDRA_BIN" workflow statistics-data | grep "^K$tab" | cut -f3- | rows; }
assert_equal "" "$(tokens)" "nothing is recorded before a turn ends"
stop "$transcript"
assert_success $? "the end of a turn is reported"
assert_equal "- 120 100 55/0 120 100 55" "$(tokens)" "its tokens are recorded, with those of subagents"
stop "$transcript"
assert_equal "- 120 100 55/0 120 100 55" "$(tokens)" "a second report does not count them twice"
answer "$now" msg_2 1 0 0 1 > "$test_root/claude/projects/p/other.jsonl"
stop "$test_root/claude/projects/p/other.jsonl"
assert_equal "- 121 100 56/0 121 100 56" "$(tokens)" "a new conversation in the same head adds to it"
stop "$test_root/claude/projects/p/../../gone.jsonl"
assert_success $? "a transcript that is gone does not disturb the agent"
assert_equal "" "$(grep -rl 'usage\\"' "$HYDRA_HOME")" "nothing of the conversation is kept"
"$HYDRA_BIN" workflow statistics-json | grep -q '"tokens_in":{"state":"known","eligible":1,"known":1,"sum":121}'
assert_success $? "statistics-json has the sum"

# More files than fit one argument or environment string (128 KiB on Linux).
usage_dir="$(dirname "$(find "$HYDRA_HOME" -path '*/usage/instance_*' -type f | sed -n 1p)")"
awk -v dir="$usage_dir" 'BEGIN { for (i = 0; i < 1100; i++) { file = sprintf("%s/instance_%020d.aaaaaaaa-0000-0000-0000-%012d", dir, i, i); printf "D\t1\t2\t1\t1\n" > file; close(file) } }'
assert_equal "- 121 100 56/0 121 100 56" "$(tokens)" "the usage of many old sessions does not stop the statistics"
"$HYDRA_BIN" workflow statistics-data | tail -n 1 | grep -q '^Z'
assert_success $? "which end as they should"
rm -f "$usage_dir"/instance_00000000000*

# ---- a head with Codex, in a directory reached by a link ----
mkdir "$test_root/trees" && ln -s trees "$test_root/link"
"$HYDRA_BIN" init --worktree-root "$test_root/link/w" >/dev/null
assert_success $? "worktrees can go below a link"
rm -f "$FAKE_AGENT/args"
"$HYDRA_BIN" spawn writes --profile codex >/dev/null 2>&1
assert_success $? "a Codex head spawns"
wait_for "Codex to start" test -s "$FAKE_AGENT/args"
sleep 1 # Its session file is newer than the head by the clock of the file system.
now="$(date -u +%Y-%m-%dT%H:%M:%S.000Z)"
rollout "$(cat "$FAKE_AGENT/cwd")" "$now" "$now" > "$CODEX_HOME/sessions/2026/rollout-1.jsonl"
rollout /elsewhere "$now" "$now" > "$CODEX_HOME/sessions/2026/rollout-2.jsonl"
: > "$FAKE_AGENT/say"
wait_for "the limits of Codex" test -s "$HYDRA_HOME/limits/codex"
assert_equal "- 1500 800 40/0 1500 800 40" "$(tokens | sed 's|- 121 100 56/0 121 100 56||; s|^/||; s|/$||')" "its tokens come from its own rollout only"
assert_equal "300 14 1798293600/10080 88 1798693600" "$(cut -f3- "$HYDRA_HOME/limits/codex" | rows)" "and its limits are kept"

test_summary

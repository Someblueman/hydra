#!/bin/sh
# What scripts/check-tmux-calls.sh refuses, and what it leaves alone.
set -eu
root="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
fixture="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
trap 'rm -rf "$fixture"' 0
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP
fail() { echo "FAIL: $*" >&2; exit 1; }
check() { sh "$root/scripts/check-tmux-calls.sh" "$fixture/src" > "$fixture/log" 2>&1; }

mkdir -p "$fixture/src/kettle"
cat > "$fixture/src/fine.c" <<'C'
/* tmux lists a live session as its name. */
static const char *const needed[] = {"git", "tmux", NULL};
bool ok = terminal_do(tmux_end_session(target));
C
printf 'x = getenv("TMUX");\n' > "$fixture/src/kettle/color.c"
printf 'CALL("kill-session", "-t", target);\n' > "$fixture/src/hydra_tmux.c"
check || fail 'a source without a tmux command was refused'
while IFS= read -r line; do
    printf '%s\n' "$line" > "$fixture/src/bad.c"
    if check; then fail "accepted: $line"; fi
    grep -q 'bad.c:1:' "$fixture/log" || fail "the place was not named: $line"
done <<'C'
char *argv[] = {(char *)"tmux", (char *)"-V", NULL};
run((const char *const[]){"kill-session", "-t", target, NULL});
run((const char *const[]){"list-panes", "-a", NULL});
text = "send-keys q";
system("exec tmux pipe-pane -O");
ask("#{session_name}");
if (getenv("TMUX_PANE")) return;
C
echo 'check-tmux-calls cases passed'

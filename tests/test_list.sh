#!/bin/sh
# hydra list and hydra status over recorded heads, with stand-ins for tmux and gh.

HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
test_root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
export HYDRA_HOME="$test_root/home"
export HYDRA_NONINTERACTIVE=1

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"
for list_lib in locks output identity state_v2; do
    # shellcheck source=/dev/null
    . "$(dirname "$0")/../lib/$list_lib.sh"
done
trap 'rm -rf "$test_root"' EXIT
test_exit_on_signals

echo "Running list and status tests..."
echo "================================"

mkdir -p "$test_root/repo" "$test_root/bin"
cd "$test_root/repo" || exit 1
test_git_repo .
git commit --allow-empty -qm init
"$HYDRA_BIN" init --no-agent --trust >/dev/null
assert_contains "$("$HYDRA_BIN" list)" "No active Hydra heads" "a project without heads says so"
project="$(sed -n '1p' .git/hydra/project-id)"

# tmux lists the lines of the file; gh answers from a file for each request
# and waits until all requests that the file "meet" names have come in.
cat > "$test_root/bin/tmux" <<EOF
#!/bin/sh
echo "\$1" >> "$test_root/tmux-calls"
case "\$1" in
    list-sessions) cat "$test_root/sessions" ;;
    display-message) echo now-here ;;
    *) exit 1 ;;
esac
EOF
cat > "$test_root/bin/gh" <<EOF
#!/bin/sh
echo "\$3" >> "$test_root/asked"
: > "$test_root/came-\$3"
tries=0
for other in \$(cat "$test_root/meet" 2>/dev/null); do
    while [ ! -e "$test_root/came-\$other" ]; do
        tries=\$((tries + 1)); [ "\$tries" -lt 200 ] || exit 1
        sleep 0.05
    done
done
cat "$test_root/pull-\$3" 2>/dev/null
EOF
chmod +x "$test_root/bin/tmux" "$test_root/bin/gh"
PATH="$test_root/bin:$PATH"

# add_head BRANCH SESSION [PROFILE [GROUP [DEPENDENCIES [PR [WORKTREE [BASE [MODE]]]]]]]; sets head and instance.
add_head() {
    head="$(state_v2_create_head "$project" "$1" "$2" "${3:--}" "${4:--}" 100 "${5:--}" "${6:--}" "$test_root/repo" '' '' "${7:-}" '' "${8:-}" '' '' declared-done "${9:-interactive}")"
    head="$HYDRA_HOME/state/v2/projects/$project/heads/$head"
    instance="$head/instances/$(cat "$head/current-instance")"
    echo running > "$instance/observed-status"
}
row() { "$HYDRA_BIN" list --no-pr-status "$@" | grep " $branch "; }

# A session is a head's own only when the whole name matches.
add_head zed zed claude
printf 'zed-two:\nzed_1:\n' > "$test_root/sessions"
branch=zed
assert_contains "$(row)" "terminal gone" "a longer session name is not the head's session"
echo "zed:" > "$test_root/sessions"
assert_contains "$(row)" "running" "a session of the exact name is"
echo "zed:head_00ff" > "$test_root/sessions"
assert_contains "$(row)" "terminal gone" "a session that names a head of another project is not"
printf 'zed:\nnow-here:\n' > "$test_root/sessions"

# Waits: the oldest question first, a finished turn last.
tab="$(printf '\t')"
printf '1700000000%sturn%sturn%s-\n1700000005%squestion%sq1%sWhich one?\n' "$tab" "$tab" "$tab" "$tab" "$tab" "$tab" > "$instance/waiting"
assert_contains "$(row)" "needs you" "a question comes before a finished turn"
assert_contains "$("$HYDRA_BIN" list --json --no-pr-status)" '"kind":"question","since":1700000005,"detail":"Which one?"' "and JSON says what is asked"
printf '1700000000%sturn%sturn%s-\n1700000005%squestion%sq1' "$tab" "$tab" "$tab" "$tab" "$tab" > "$instance/waiting"
assert_contains "$(row)" "your turn" "a line that is still being written is left out"
echo "done" > "$instance/declared-outcome"
row_now="$(row)"
assert_not_contains "$row_now" "your turn" "a finished turn is no wait once an outcome is declared"
assert_contains "$row_now" "done" "the outcome is shown"

# Columns line up by characters, not bytes, and the current head is marked.
add_head 'größe-éé' now-here
add_head 'plain-aaa' elsewhere
"$HYDRA_BIN" list --no-pr-status > "$test_root/table"
assert_contains "$(cat "$test_root/table")" '* größe-éé   -       running' "a name with two-byte characters keeps the column"
assert_contains "$(cat "$test_root/table")" '  plain-aaa  -       terminal gone' "as one without them does"

# Groups and dependencies.
add_head api api claude team 'zed,plain-aaa:outcome=terminal,zed:liveness=live,nobody' 12
add_head web web codex Team - 13
add_head gone gone - quiet
echo stopped > "$head/desired-state"
assert_equal "Groups:
  Team (1 sessions)
  team (1 sessions)" "$("$HYDRA_BIN" list --groups)" "groups are exact, sorted, and only those of active heads"
"$HYDRA_BIN" list --no-pr-status -g team > "$test_root/table"
assert_contains "$(cat "$test_root/table")" ' api ' "a group shows its head"
assert_not_contains "$(cat "$test_root/table")" ' web ' "and no head of another"
assert_contains "$("$HYDRA_BIN" list -g nope)" "no heads match" "a group without heads says so"
assert_equal "Session Dependencies:

api
  depends on:
    [done] zed
    [wait] plain-aaa:outcome=terminal
    [done] zed:liveness=live
    [wait] nobody" "$("$HYDRA_BIN" list --deps)" "each dependency says whether its condition holds"

# One group's status: every head is looked at, tmux only once.
add_head api-two api-two codex team - 14
add_head api-three - - team - - '' '' headless
echo "api:" >> "$test_root/sessions"
: > "$test_root/tmux-calls"
status="$("$HYDRA_BIN" group status team --json | sed 's/"duration_seconds": [0-9]*/"duration_seconds": N/g; s/{"branch"/\
&/g')"
assert_contains "$status" '{"branch": "api", "session": "api", "terminal_mode": "interactive", "status": "active", "ai": "claude", "duration_seconds": N, "deps": "zed,plain-aaa:outcome=terminal,zed:liveness=live,nobody", "pr": 12}' "group status describes a head with a terminal"
assert_contains "$status" '{"branch": "api-two", "session": "api-two", "terminal_mode": "interactive", "status": "dead", "ai": "codex", "duration_seconds": N, "deps": null, "pr": 14}' "one whose terminal is gone"
assert_contains "$status" '{"branch": "api-three", "session": "-", "terminal_mode": "headless", "status": "active", "ai": null, "duration_seconds": N, "deps": null, "pr": null}' "and one without a terminal"
assert_contains "$status" '],"total":3,"active":2,"dead":1}}' "and counts them"
assert_equal 1 "$(grep -c list-sessions "$test_root/tmux-calls")" "tmux is asked once, not once for each head"
assert_equal 0 "$(grep -c has-session "$test_root/tmux-calls")" "and never about a single session"
assert_contains "$("$HYDRA_BIN" group status team)" "  [DEAD] api-two -> api-two [interactive] (" "the text names each head"
for head in "$HYDRA_HOME/state/v2/projects/$project"/heads/head_*; do
    case "$(cat "$head/branch")" in api-two|api-three) echo stopped > "$head/desired-state" ;; esac
done
printf 'zed:\nnow-here:\n' > "$test_root/sessions"

# Pull requests: asked all at once, saved, and the last answer kept.
pulls() { "$HYDRA_BIN" list --json "$@" | tr '{' '\n' | sed -n 's/.*"pr": \([0-9]*\), "pr_status": \([^,]*\),.*/\1 \2/p' | sort; }
echo "12 13" > "$test_root/meet"
echo OPEN > "$test_root/pull-12"; echo MERGED > "$test_root/pull-13"
assert_equal '12 "OPEN"
13 "MERGED"' "$(pulls)" "each request is asked without waiting for the others"
echo CLOSED > "$test_root/pull-12"
assert_equal '12 "OPEN"
13 "MERGED"' "$(pulls)" "a saved state is used while it is new"
assert_equal 2 "$(wc -l < "$test_root/asked" | tr -d ' ')" "without asking again"
assert_equal '12 "CLOSED"
13 "MERGED"' "$(pulls --refresh-pr-status)" "a refresh asks again"
rm "$test_root/pull-12"
assert_equal '12 "CLOSED"
13 "MERGED"' "$(HYDRA_PR_CACHE_TTL=0 pulls)" "without an answer the last known state stays"
rm -r "$HYDRA_HOME/cache"
assert_equal '12 "UNKNOWN"
13 "MERGED"' "$(pulls)" "and without one it is unknown"

# Git evidence.
git worktree add -q "$test_root/tree" -b tree 2>/dev/null
git -C "$test_root/tree" commit --allow-empty -qm more
: > "$test_root/tree/new"
add_head tree tree - - - - "$test_root/tree" "$(git rev-parse HEAD)"
branch=tree
assert_contains "$(row --git)" "+1/-0 dirty=1" "Git counts the commits and changed files of a head"
branch=zed
assert_contains "$(row --git)" "unavailable" "a head without a base cannot be compared"

status="$("$HYDRA_BIN" status --json)"
assert_contains "$status" '"summary": {"active": 2, "dead": 4}' "status counts heads with and without a terminal"
assert_contains "$status" "\"path\": \"$(git rev-parse --show-toplevel)\"" "status names the repository"
assert_contains "$("$HYDRA_BIN" status)" "[DEAD] plain-aaa -> elsewhere" "the text names a head whose terminal is gone"

HYDRA_FLEET_BIN="$test_root/none" "$HYDRA_BIN" list > "$test_root/out" 2>&1
assert_failure $? "without the native helper list fails"
assert_contains "$(cat "$test_root/out")" "hydra-fleet executable is unavailable" "and says what is missing"
HYDRA_FLEET_BIN="$test_root/none" "$HYDRA_BIN" spawn unstarted --no-agent > "$test_root/out" 2>&1
assert_failure $? "without the native helper no head is started"
git rev-parse --verify --quiet refs/heads/unstarted >/dev/null
assert_failure $? "and nothing is left of it"

test_summary

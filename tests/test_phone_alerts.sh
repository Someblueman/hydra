#!/bin/sh
# Alerts on the user's phone (hydra notify phone): where they go, what they
# say, and that one is sent only for an agent that still waits. A stand-in for
# curl keeps what it is given; nothing leaves this computer.

HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"
test_root="$(test_mktemp_dir)"
test_root="$(cd "$test_root" && pwd -P)"
export HYDRA_HOME="$test_root/it's home" SENT="$test_root/sent"
unset HYDRA_STATE_V2_ROOT TMUX
mkdir "$test_root/bin" "$test_root/my shop" "$SENT"
cleanup() {
    test_stop_processes_naming "$test_root"
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

cat > "$test_root/bin/curl" <<'EOF2'
#!/bin/sh
printf '%s\n' "$*" > "$SENT/arguments"
cat > "$SENT/part.$$"
if [ -e "$SENT/refuse" ]; then rm "$SENT/part.$$"; echo "curl: (22) The requested URL returned error: 403" >&2; exit 22; fi
mv "$SENT/part.$$" "$SENT/request.$$"
EOF2
chmod +x "$test_root/bin/curl"
PATH="$test_root/bin:$PATH"
export PATH
# shellcheck disable=SC1091
. "$(dirname "$0")/state_fixture.sh"

cd "$test_root/my shop" || exit 1
test_git_repo .
git commit --allow-empty -qm init
project="$(hydra_ensure_project_id)"
head="$(state_v2_create_head "$project" fix-login fix-login claude)"
instance="$(sed -n 1p "$(state_v2_head_dir "$project" "$head")/current-instance")"
record="$(state_v2_head_dir "$project" "$head")/instances/$instance"

echo "Running phone alert tests..."
echo "============================"

phone() { "$HYDRA_BIN" notify phone "$@"; }
hook() { printf '{"hook_event_name":"%s"%s}' "$1" "${2:+,$2}" | (cd / && "$HYDRA_BIN" adapter claude-hook "$project" "$head" "$instance"); }
asks() { hook PermissionRequest '"tool_name":"Bash","tool_input":{"command":"rm -r secret-place '"$1"'"}'; }
question() { hook PermissionRequest '"tool_name":"AskUserQuestion","tool_input":{"questions":[{"question":"secret-place?","options":[]}]}'; }
requests() { find "$SENT" -name 'request.*' | wc -l | tr -d ' '; }
sent() { [ "$(requests)" = "$1" ]; }
request() { cat "$SENT"/request.*; }
# shellcheck disable=SC2009 # pgrep -f cuts long arguments on some systems
idle() { ! ps -ax -o args= | grep -F -- "--phone-wait $project" | grep -qv grep; }
clear_sent() { wait_for "the alerts to end" idle; rm -f "$SENT"/request.* "$SENT/arguments"; }

# Off until it is asked for.
assert_contains "$(phone)" "are off" "alerts are off at first"
asks 1
assert_test "and an agent that waits starts nothing" ! -e "$HYDRA_HOME/phone"
assert_failure "$("$HYDRA_BIN" notify test phone >/dev/null 2>&1; echo $?)" "nor can they be tried"

# Where they go.
shown="$(phone on --after 0)"
address="$(sed -n 1p "$HYDRA_HOME/phone/address")"
assert_test "the address is a topic nobody can guess" "$(printf '%s\n' "$address" | grep -cE '^https://ntfy\.sh/hydra-[0-9a-f]{24}$')" = 1
assert_contains "$shown" "$address" "and it is shown"
assert_equal 0 "$(find "$HYDRA_HOME/phone" -type f -perm -040 | wc -l | tr -d ' ')" "other users cannot read it"
phone off >/dev/null
phone on >/dev/null
assert_equal "$address" "$(sed -n 1p "$HYDRA_HOME/phone/address")" "off and on again keeps the address the phone knows"
for wrong in http://ntfy.example/topic https://ntfy.sh/ https://ntfy.sh https://me:pw@ntfy.sh/topic 'https://ntfy.sh/a b' 'https://ntfy.sh/a?b' 'https://ntfy.sh/a"' http://localhost.example/topic http://127.0.0.1.example/topic ftp://ntfy.sh/a; do
    phone on "$wrong" >/dev/null 2>&1
    assert_failure $? "$wrong is refused"
done
assert_equal "$address" "$(sed -n 1p "$HYDRA_HOME/phone/address")" "and changes nothing"

# What they say.
asks 2
wait_for "the alert" sent 1
assert_contains "$(request)" '\"title\":\"my shop\",\"message\":\"fix-login needs your permission\"' "an alert names the project, the head and what it needs"
assert_contains "$(request)" "\\\"topic\\\":\\\"${address##*/}\\\"" "it goes to the topic"
assert_not_contains "$(request)" secret-place "it does not hold the command"
assert_not_contains "$(cat "$SENT/arguments")" "${address##*/}" "the address is not among the arguments, which others can see"
clear_sent
question
wait_for "the next alert" sent 1
assert_contains "$(request)" "fix-login has a question for you" "the next wait has its own alert, however soon"
assert_not_contains "$(request)" secret-place "without the question"
clear_sent

# A finished turn only when it was asked for.
hook Stop
clear_sent
assert_equal 0 "$(requests)" "a finished turn is no alert"
phone on --turns yes >/dev/null
hook Stop
wait_for "the alert of a finished turn" sent 1
assert_contains "$(request)" "fix-login finished its turn" "unless the user wants it"
clear_sent
phone on --turns no >/dev/null

# Answered while the alert was held back.
phone on --after 1 >/dev/null
asks 3
hook UserPromptSubmit
clear_sent
assert_equal 0 "$(requests)" "an agent that was answered in time is no alert"
asks 4
echo 0 > "$record/agent-exit"
clear_sent
assert_equal 0 "$(requests)" "nor is one whose agent is gone"
rm "$record/agent-exit"
phone on --after 0 >/dev/null

# An agent that reports its state by itself.
printf 'blocked\tpermission\tp1\tsecret-place\n' | "$HYDRA_BIN" adapter agent-status codex "$project" "$head" "$instance"
wait_for "its reader to end" idle
rm -f "$SENT"/request.*
{ printf 'blocked\tpermission\tp1\tsecret-place\n'; wait_for "the alert of another agent" sent 1 >&2; } | "$HYDRA_BIN" adapter agent-status codex "$project" "$head" "$instance"
assert_contains "$(request)" "fix-login needs your permission" "other agents' waits reach the phone too"
clear_sent

# A token belongs to its server.
printf 'tk_secret\n' | phone on https://push.example/topic --token-stdin >/dev/null
"$HYDRA_BIN" notify test phone >/dev/null
assert_success $? "alerts can be tried"
assert_contains "$(request)" 'header = "Authorization: Bearer tk_secret"' "the server gets its token"
assert_contains "$(request)" 'url = "https://push.example/"' "at its own address"
assert_not_contains "$(cat "$SENT/arguments") $(phone)" tk_secret "which is not shown to anyone"
clear_sent
phone on https://other.example/topic >/dev/null
"$HYDRA_BIN" notify test phone >/dev/null
assert_not_contains "$(request)" tk_secret "another server does not get it"
clear_sent

# A failure is kept for the user to see.
: > "$SENT/refuse"
"$HYDRA_BIN" notify test phone >/dev/null 2>&1
assert_failure $? "a refused test fails"
assert_contains "$(phone)" "returned error: 403" "and the reason is shown"
rm "$SENT/refuse"
"$HYDRA_BIN" notify test phone >/dev/null
assert_not_contains "$(phone)" "403" "until one is sent"
clear_sent

# A program of the user's.
# shellcheck disable=SC2016 # expanded when the program runs
printf '#!/bin/sh\nprintf "%%s|%%s" "$1" "$2" > "$SENT/own"\n' > "$test_root/bin/send it"
phone on --command "$test_root/bin/send it" >/dev/null 2>&1
assert_failure $? "a file that cannot be run is refused"
chmod +x "$test_root/bin/send it"
phone on --command "$test_root/bin/send it" >/dev/null
asks 5
wait_for "the user's program" test -s "$SENT/own"
assert_equal "my shop|fix-login needs your permission" "$(cat "$SENT/own")" "it is given a title and a text"
assert_equal 0 "$(requests)" "and takes the place of ntfy"
wait_for "the alerts to end" idle
phone on https://ntfy.sh/a --command "$test_root/bin/send it" >/dev/null 2>&1
assert_failure $? "an address and a program exclude each other"
phone off >/dev/null
rm "$SENT/own"
asks 6
assert_test "off sends nothing" ! -e "$SENT/own"

test_summary

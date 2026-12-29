#!/bin/sh
# The page for the user's phone (hydra phone): who gets an answer from it, and
# that an answer given there reaches the agent. curl is the phone, a stand-in
# for tailscale says where the page is, and nothing leaves this computer.

HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
for needed in tmux curl; do
    command -v "$needed" >/dev/null 2>&1 || { printf 'SKIP phone page: %s unavailable\n' "$needed"; exit 0; }
done
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"
test_root="$(test_mktemp_dir)"
test_root="$(cd "$test_root" && pwd -P)"
repo="$test_root/my shop"
export HYDRA_HOME="$test_root/it's home" HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1
export FAKE_CLAUDE="$test_root/fake" FAKE_TAILSCALE="$test_root/tailscale"
TMUX_TMPDIR="$test_root/tmux"
export TMUX_TMPDIR
unset TMUX HYDRA_NO_AGENT_HOOKS HYDRA_STATE_V2_ROOT
mkdir "$TMUX_TMPDIR" "$test_root/bin" "$repo" "$FAKE_CLAUDE" "$FAKE_TAILSCALE"

cleanup() {
    "$HYDRA_BIN" phone stop >/dev/null 2>&1
    tmux kill-server 2>/dev/null || : # This test's private socket only.
    test_stop_processes_naming "$test_root"
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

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
    sh "$FAKE_CLAUDE/submit"
done
EOF2
cat > "$test_root/bin/tailscale" <<'EOF2'
#!/bin/sh
case "$*" in
    'status --json') cat "$FAKE_TAILSCALE/status" ;;
    'serve status --json') cat "$FAKE_TAILSCALE/serve" 2>/dev/null || echo '{}' ;;
    *) exit 64 ;;
esac
EOF2
chmod +x "$test_root/bin/claude" "$test_root/bin/tailscale"
PATH="$test_root/bin:$PATH"
export PATH
rule="$(printf '\342\224\200\342\224\200\342\224\200')" mark="$(printf '\342\235\257\302\240')"
printf 'said something\n%s\n%s' "$rule" "$mark" > "$FAKE_CLAUDE/screen"

cd "$repo" || exit 1
test_git_repo .
git commit --allow-empty -qm init

echo "Running phone page tests..."
echo "==========================="

name=mac.tail1.ts.net
connected() { printf '{"BackendState":"%s","Self":{"DNSName":"%s.","UserID":77%s},"User":{"77":{"LoginName":"me@example.com"}}}\n' "$1" "$name" "$2" > "$FAKE_TAILSCALE/status"; }
page() { "$HYDRA_BIN" phone "$@"; }

# Off, and without a way to the phone.
assert_contains "$(page)" "is off" "the page is off at first"
assert_test "and asking leaves nothing behind" ! -e "$HYDRA_HOME/phone"
connected Stopped ''
shown="$(page start 2>&1)"
assert_failure $? "without Tailscale it does not start"
assert_contains "$shown" "--url https://HOST" "and says what to do"
for wrong in http://hydra.example https://hydra.example/page https:// 'https://a b' https://me@hydra.example; do
    page start --url "$wrong" >/dev/null 2>&1
    assert_failure $? "'$wrong' is not where a phone finds it"
done
assert_failure "$(test_with HYDRA_HEAD_ID=head_1 page start >/dev/null 2>&1; echo $?)" "an agent cannot start it"

# On.
connected Running ''
port=$((20000 + $$ % 20000))
shown="$(page start --port "$port" 2>&1)"
assert_success $? "it starts"
assert_contains "$shown" "https://$name" "and says where the phone finds it"
assert_contains "$shown" "tailscale serve --bg http://127.0.0.1:$port" "and what Tailscale still has to be told"
printf '{"Web":{"%s:443":{"Handlers":{"/":{"Proxy":"http://127.0.0.1:%s"}}}}}\n' "$name" "$port" > "$FAKE_TAILSCALE/serve"
assert_not_contains "$(page)" "tailscale serve" "which it no longer says once that is done"
assert_equal 0 "$(find "$HYDRA_HOME/phone" -type f -perm -040 | wc -l | tr -d ' ')" "other users cannot read its files"
assert_failure "$(page start >/dev/null 2>&1; echo $?)" "it does not start twice"
if command -v ss >/dev/null 2>&1; then
    assert_equal "127.0.0.1:$port" "$(ss -ltnH "sport = :$port" | awk '{print $4}')" "it listens to this computer only"
fi

# What comes through Tailscale. Usage: from <login> <path> [curl arguments]
from() { _f_login="$1" _f_path="$2"; shift 2; curl -q -s --noproxy '*' --max-time 60 -H "Host: $name" -H "X-Forwarded-For: 100.1.2.3" ${_f_login:+-H "Tailscale-User-Login: $_f_login"} "$@" "http://127.0.0.1:$port$_f_path"; }
status() { from "$@" -o /dev/null -w '%{http_code}'; }
direct() { curl -q -s --noproxy '*' --max-time 10 -o /dev/null -w '%{http_code}' "$@" "http://127.0.0.1:$port/"; }
me=me@example.com
post() { _p_path="$1" _p_body="$2"; shift 2; from "$me" "$_p_path" -H "Origin: https://$name" -H 'Content-Type: application/json' --data-raw "$_p_body" "$@"; }
# The bash 3.2 of macOS splits a quoted {..,..} within "$(...)", so these build the bodies.
with_code() { printf '{"code":"%s","name":"iphone"}' "$1"; }
answering() { printf '{"head":"%s","wait":"%s",%s}' "$head" "$wait" "$1"; }
pairs_with() { post /pair "$(with_code "$1")"; }
code_of() { printf '%s\n' "$1" | sed -n 's/.*"error":{"code":"\([a-z_]*\)".*/\1/p'; }

assert_equal 200 "$(status "$me" /)" "my own devices get the page"
assert_contains "$(from "$me" / -D -)" "Content-Security-Policy: default-src 'none'" "which loads nothing from elsewhere"
assert_equal 403 "$(status you@example.com /)" "another user of the tailnet does not"
assert_equal 403 "$(status '' /)" "nor a request that Tailscale names no user for"
assert_equal 200 "$(direct)" "this computer gets it too"
assert_equal 403 "$(direct -H 'Host: evil.example')" "but not under another name"
assert_equal 403 "$(direct -H 'X-Forwarded-For: 1.2.3.4')" "nor may a proxy pretend to be this computer"
assert_equal 400 "$(direct -H "Host: $name" -H 'Tailscale-User-Login: you@example.com' -H "tailscale-user-login: $me")" "a user named twice is refused"
assert_equal 400 "$(direct -H 'Transfer-Encoding: chunked' --data-raw x)" "and so is a body of unknown length"
assert_equal 413 "$(direct -H 'Content-Length: 70000' -X POST)" "and one that is too long"

# Pairing.
assert_equal 401 "$(status "$me" /heads)" "a phone that is not paired sees no agents"
assert_equal 401 "$(post /reply '{}' -o /dev/null -w '%{http_code}')" "and answers none"
assert_equal no_code "$(code_of "$(pairs_with '')")" "there is no code before the user asks for one"
assert_failure "$(test_with HYDRA_HEAD_ID=head_1 page pair >/dev/null 2>&1; echo $?)" "an agent cannot ask for one"
code() { page pair | sed -n 's/.*minutes: //p'; }
first="$(code)"
assert_test "the code is short" "$(printf '%s\n' "$first" | grep -cE '^[A-Z2-9]{4}-[A-Z2-9]{4}$')" = 1
for _ in 1 2 3 4; do pairs_with AAAA-AAAA >/dev/null; done
assert_equal no_code "$(code_of "$(pairs_with AAAA-AAAA)")" "five wrong codes"
assert_equal no_code "$(code_of "$(pairs_with "$first")")" "use up the right one"
second="$(code)"
echo 1 > "$HYDRA_HOME/phone/page/pairing/until"
assert_equal no_code "$(code_of "$(pairs_with "$second")")" "an old code pairs nothing"
second="$(code)"
assert_equal 403 "$(from "$me" /pair -H 'Origin: https://evil.example' -H 'Content-Type: application/json' --data-raw "$(with_code "$second")" -o /dev/null -w '%{http_code}')" "another site cannot pair"
answer="$(post /pair "$(with_code "$(printf '%s' "$second" | tr 'A-Z-' 'a-z ')")" -D "$test_root/headers")"
assert_contains "$answer" '"name":"iphone"' "the code pairs the phone, however it is typed"
for flag in Secure HttpOnly SameSite=Strict; do assert_contains "$(grep -i '^set-cookie' "$test_root/headers")" "$flag" "its secret is $flag"; done
cookie="$(sed -n 's/^[Ss]et-[Cc]ookie: \([^;]*\);.*/\1/p' "$test_root/headers")"
assert_equal no_code "$(code_of "$(pairs_with "$second")")" "a code pairs one phone"
assert_equal 0 "$(grep -rcF "${cookie#*.}" "$HYDRA_HOME/phone" | grep -vc ':0$')" "the secret itself is not kept here"
assert_contains "$(page)" "iphone, paired" "the computer shows the phone"
assert_equal 200 "$(status "$me" /heads -H "Cookie: other=1; $cookie")" "the phone sees the agents"
assert_equal 401 "$(status "$me" /heads -H "Cookie: ${cookie}0")" "a wrong secret does not"
assert_equal 401 "$(status "$me" /heads -H "Cookie: __Host-hydra-phone=../phones/iphone.${cookie#*.}")" "nor does a path as a name"
assert_equal 403 "$(status you@example.com /heads -H "Cookie: $cookie")" "nor another user with the right one"

# An agent.
"$HYDRA_BIN" init --profile claude --trust >/dev/null
"$HYDRA_BIN" spawn asks >/dev/null 2>&1
wait_for "the agent to start" test -s "$FAKE_CLAUDE/settings"
settings="$(cat "$FAKE_CLAUDE/settings")"
command_of() { sed -n "s/.*\"$1\":\\[{\"hooks\":\\[{\"type\":\"command\",\"command\":\"\\([^\"]*\\)\".*/\\1/p" "$settings" | sed 's/\\\\/\\/g'; }
hook() { printf '{"session_id":"s","cwd":"/","permission_mode":"default","hook_event_name":"%s"%s}' "$1" "${2:+,$2}" | (cd / && sh -c "$(command_of "$1")"); }
printf '%s' '{"hook_event_name":"UserPromptSubmit"}' > "$FAKE_CLAUDE/submit.json"
# shellcheck disable=SC2016 # expanded when the stand-in runs it
printf 'cd / && sh -c "$(cat "$FAKE_CLAUDE/submit.sh")" < "$FAKE_CLAUDE/submit.json"\n' > "$FAKE_CLAUDE/submit"
command_of UserPromptSubmit > "$FAKE_CLAUDE/submit.sh"
get() { from "$me" "$1" -H "Cookie: $cookie"; }
unnamed() { printf '{"head":"%s","how":"allow"}' "$head"; }
answer_unnamed() { post /reply "$(unnamed)" -H "Cookie: $cookie"; }
# Usage: answer <the JSON members that say how>
answer() { post /reply "$(answering "$1")" -H "Cookie: $cookie"; }
value() { get /heads | sed -n "s/.*\"$1\":\"\\([^\"]*\\)\".*/\\1/p"; }
way() { [ "$(value reply)" = "$1" ]; }
asks() {
    rm -f "$test_root/ended"
    { hook PermissionRequest "$1" > "$test_root/answer"; : > "$test_root/ended"; } &
    wait_for "the request to be open" way "$2"
    wait="$(get /heads | sed -n 's/.*"wait":{.*"id":"\([^"]*\)".*/\1/p')"
}
told() { wait_for "the permission hook to end" test -e "$test_root/ended"; cat "$test_root/answer"; }

assert_contains "$(get /heads)" '"branch":"asks","project":"my shop"' "it sees the agent"
head="$(get /heads | sed -n 's/.*"data":\[{"id":"\([^"]*\)".*/\1/p')"
asks '"tool_name":"Bash","tool_input":{"command":"make all && rm -r build"}' decision
assert_contains "$(get "/ask/$head")" 'make all && rm -r build' "it sees the whole command"
assert_contains "$(get "/tail/$head")" 'said something' "and the agent's terminal"
assert_equal invalid_input "$(code_of "$(answer_unnamed)")" "an answer names its question"
assert_equal invalid_input "$(code_of "$(answer '"how":"run"')")" "and is one of the answers there are"
assert_equal 403 "$(from "$me" /reply -H "Cookie: $cookie" -H 'Content-Type: application/json' --data-raw "$(answering '"how":"allow"')" -o /dev/null -w '%{http_code}')" "and comes from the page"
assert_contains "$(answer '"how":"allow"')" '"delivered":true' "allowed from the phone"
assert_contains "$(told)" '"behavior":"allow"' "the agent is told"
assert_equal wait_ended "$(code_of "$(answer '"how":"allow"')")" "a late answer reaches nobody"
asks '"tool_name":"Bash","tool_input":{"command":"rm -r /"}' decision
answer '"how":"deny","text":"not \"that\""' >/dev/null
assert_contains "$(told)" '"behavior":"deny","message":"not \"that\""' "refused, with the reason"
asks '"tool_name":"AskUserQuestion","tool_input":{"questions":[{"question":"Which colour?","options":[{"label":"Red"},{"label":"Blue"}],"multiSelect":false},{"question":"Which size?","options":[{"label":"Big"},{"label":"Small"}],"multiSelect":true}]}' answers
answer '"how":"answer","answers":["2","1,2"]' >/dev/null
assert_contains "$(told)" '"answers":{"Which colour?":"Blue","Which size?":"Big, Small"}' "questions, with one answer each"
hook Stop
wait_for "the turn to end" way prompt
wait="$(get /heads | sed -n 's/.*"wait":{.*"id":"\([^"]*\)".*/\1/p')"
# shellcheck disable=SC2016 # it must arrive as it is
say='"how":"say","text":"--allow it'"'"'s fine; $(id)"'
assert_contains "$(answer "$say")" '"delivered":true' "the next message"
# shellcheck disable=SC2016 # it must arrive as it is
assert_contains "$(cat "$FAKE_CLAUDE/typed")" '--allow it'"'"'s fine; $(id)' "arrives as it was written"

# An alert opens the page.
cat > "$test_root/bin/curl" <<'EOF2'
#!/bin/sh
cat > "$FAKE_CLAUDE/alert"
EOF2
chmod +x "$test_root/bin/curl"
"$HYDRA_BIN" notify phone on >/dev/null
"$HYDRA_BIN" notify test phone >/dev/null
assert_contains "$(cat "$FAKE_CLAUDE/alert")" "\\\"click\\\":\\\"https://$name\\\"" "a tap on an alert opens the page"
rm "$test_root/bin/curl"

# Taken away, and off.
assert_failure "$(page remove nobody >/dev/null 2>&1; echo $?)" "a phone that is not there is not removed"
page remove iphone >/dev/null
assert_equal 401 "$(status "$me" /heads -H "Cookie: $cookie")" "a removed phone sees nothing more"
# A phone that connects and says nothing holds up neither the stop nor the port.
if command -v python3 >/dev/null 2>&1; then
    python3 -c 'import socket, sys, time; s = socket.create_connection(("127.0.0.1", int(sys.argv[1]))); s.send(b"GET / HTTP/1.1\r\n"); print("open", flush=True); time.sleep(30)' "$port" > "$test_root/open" &
    half=$!
    wait_for "the half request" test -s "$test_root/open"
fi
began="$(date +%s)"
page stop >/dev/null
page start >/dev/null
assert_success $? "it starts again at once, also while a phone holds a connection"
assert_test "without waiting for that phone" $(($(date +%s) - began)) -lt 6
[ -z "${half:-}" ] || kill "$half"
page stop >/dev/null
assert_equal 000 "$(status "$me" /)" "once stopped nobody gets an answer"
assert_contains "$(page)" "is off" "and it says so"

# A computer that belongs to a tag, and a proxy of the user's own.
connected Running ',"Tags":["tag:server"]'
page start >/dev/null
assert_equal 200 "$(status '' /)" "a tagged computer has no user to compare"
page stop >/dev/null
shown="$(page start --url https://hydra.example:8443)"
assert_contains "$shown" "http://127.0.0.1:$port" "another proxy is told where to go"
assert_equal 200 "$(direct -H 'Host: hydra.example:8443' -H 'X-Forwarded-For: 1.2.3.4')" "and may pass requests on"
assert_equal 403 "$(status "$me" /)" "then the name in Tailscale counts no more"

test_summary

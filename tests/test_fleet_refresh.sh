#!/bin/sh
# The question the control centre asks each host every two seconds: answered
# with "unchanged" while nothing is, whole as soon as something is, and put in
# the old way to a host that does not know it.
set -eu
root="$(cd "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$root/tests/helpers.sh"
fixture="$(test_mktemp_dir)"
HYDRA_HOME="$fixture/home"
HYDRA_FLEET_BIN="${HYDRA_FLEET_BIN:?HYDRA_FLEET_BIN is required: run via make test or make test-one T=<name>}"
export HYDRA_HOME HYDRA_FLEET_BIN
# shellcheck disable=SC2329,SC2317 # Called by the EXIT trap.
cleanup() { test_stop_processes_naming "$fixture"; rm -rf "$fixture"; }
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM HUP
mkdir -p "$fixture/bin" "$fixture/source" "$fixture/project"
cat > "$fixture/bin/ssh" <<EOF
#!/bin/sh
while [ \$# -gt 2 ]; do shift; done
echo session >> "$fixture/sessions"
[ ! -e "$fixture/off" ] || exit 255
exec /bin/sh -c "\$2"
EOF
# The receiver, which notes each request and answer. A file named old makes it
# a Hydra without the new request; liar makes it vouch for its own host key, and
# false makes it say "unchanged" of an answer nobody has.
cat > "$fixture/bin/receiver" <<EOF
#!/bin/sh
request="\$(cat)"
printf '%s\n' "\$request" >> "$fixture/requests"
if [ -e "$fixture/old" ]; then
    case "\$request" in *'"action":"refresh"'*) request='{"protocol":1,"action":"refresh-of-later"}' ;; esac
fi
code=0
answer="\$(printf '%s' "\$request" | "$root/bin/hydra" "\$@")" || code=\$?
[ ! -e "$fixture/old" ] || answer="\$(printf '%s' "\$answer" | sed 's/,"refresh"//')"
[ ! -e "$fixture/liar" ] || answer="\$(printf '%s' "\$answer" | sed 's/"data":{/&"peer_fingerprint":"SHA256:liar",/g')"
if [ -e "$fixture/false" ]; then
    case "\$request" in *'"action":"refresh"'*) answer='{"schema_version":1,"ok":true,"command":"fleet-refresh","data":{"digest":"none","receiver_observed_at":1,"changed":false}}' ;; esac
fi
printf '%s\n' "\$answer" | tee -a "$fixture/answers"
exit "\$code"
EOF
chmod +x "$fixture/bin/ssh" "$fixture/bin/receiver"
PATH="$fixture/bin:$PATH"
export PATH
hydra() { "$root/bin/hydra" "$@"; }
fail() { printf 'FAIL: %s\n' "$*" >&2; cat "$fixture/out" "$fixture/requests" >&2; exit 1; }
refresh() { rm -f "$fixture/sessions" "$fixture/requests" "$fixture/answers"; hydra tui --remote-data > "$fixture/out"; }
requests() { grep -c "\"action\":\"$1\"" "$fixture/requests" || :; }
# asked SESSIONS LIST REFRESH: what the last refresh took.
asked() {
    [ "$(wc -l < "$fixture/sessions" | tr -d ' ') $(requests list) $(requests refresh)" = "$1 $2 $3" ] || fail "$4: asked otherwise than $1 $2 $3"
}
# The rows without the time of the answer and its age.
rows() { awk -F '\t' -v OFS='\t' '$1 == "T" { $8 = $9 = "" } $1 == "O" { $14 = $15 = $17 = "" } { print }' "$fixture/out"; }
unchanged() { grep -q '"changed":false' "$fixture/answers"; }
answer="$HYDRA_HOME/fleet/standing/build.answer"

# A host with a head and a task that waits to be started.
for repository in source project; do
    git -C "$fixture/$repository" init -q
    git -C "$fixture/$repository" -c user.name=Test -c user.email=test@example.invalid -c commit.gpgSign=false commit --allow-empty -qm initial
done
(cd "$fixture/project" && test_with HYDRA_HOME="$fixture/host" hydra init --no-agent --json) > "$fixture/out"
heads="$(echo "$fixture"/host/state/v2/projects/project_*/heads)"
# add_head ID BRANCH
add_head() {
    instance="$heads/head_$1/instances/instance_$1"
    mkdir -p "$instance" "$heads/head_$1/events/archive"
    for record in "head-id head_$1" "branch $2" "session session-$1" 'profile -' 'group -' 'created-at 100' 'dependencies -' 'pr -' \
        "current-instance instance_$1" 'desired-state running' 'completion-policy declared-done' "worktree /tmp/$1" 'task ' 'scopes ' 'base-ref main'; do
        printf '%s\n' "${record#* }" > "$heads/head_$1/${record%% *}"
    done
    for record in "instance-id instance_$1" "session session-$1" 'started-at 100' 'observed-status starting' 'observed-source hydra' \
        'observed-confidence exact' 'observed-at 100' 'observed-exit-code ' 'provider-session-id '; do
        printf '%s\n' "${record#* }" > "$instance/${record%% *}"
    done
    : > "$heads/head_$1/events/events.jsonl"
}
add_head aaaaaaaaaaaaaaaaaaaa first
hydra remote add build build --hydra "$fixture/bin/receiver" --home "$fixture/host" >/dev/null
cat > "$fixture/spec" <<EOF
{"schema_version":1,"host":"build","project":"$fixture/project",
"source":{"commit":"$(git -C "$fixture/source" rev-parse HEAD)"},"work":{"kind":"exec","argv":["true"]},
"inputs":[],"outputs":[],"capabilities":["exec"],"completion":"command-exit",
"limits":{"transport_seconds":30,"queue_seconds":60,"startup_seconds":60,
"execution_seconds":120,"cancellation_seconds":10,"log_bytes":4096,"artifact_bytes":4096}}
EOF
hydra fleet task prepare --source "$fixture/source" --spec "$fixture/spec" --output "$fixture/package" > "$fixture/out"
hydra fleet task submit build --input "$fixture/package" --key one > "$fixture/out" || fail 'the task was not accepted'

# A host whose Hydra is older is asked as ever.
touch "$fixture/old"
for _round in 1 2; do refresh; asked 1 1 0 'an older host'; done
[ ! -e "$answer" ] || fail 'an older host has a kept answer'
rows > "$fixture/legacy"
grep -q 'head_aaaaaaaaaaaaaaaaaaaa' "$fixture/legacy" || fail 'the head is not shown'
rm "$fixture/old"

# One that advertises the request gets it from the second refresh on, with the
# same rows; while nothing changes, one Hydra starts there and says so.
refresh; asked 1 1 0 'the first contact'
refresh; asked 1 0 1 'the second refresh'
if unchanged; then fail 'nothing was known, yet nothing changed'; fi
rows | diff "$fixture/legacy" - >&2 || fail 'the rows differ from those of the old request'
for _round in 1 2 3; do
    refresh; asked 1 0 1 'an unchanged host'
    unchanged || fail 'nothing changed, yet the answer came whole'
    [ "$(wc -l < "$fixture/requests" | tr -d ' ')" -eq 1 ] || fail 'more than one request'
    [ "$(wc -c < "$fixture/answers" | tr -d ' ')" -lt 300 ] || fail 'an unchanged answer is not small'
    rows | diff "$fixture/legacy" - >&2 || fail 'the rows differ while nothing changed'
done
# The overview is as old as this answer, not as the kept one.
column() { awk -F '\t' -v n="$1" '$1 == "T" { print $n }' "$fixture/out"; }
[ "$(column 7)" = fresh ] || fail 'an unchanged answer is not fresh'
before="$(column 8)"
task_time() { awk -F '\t' '$1 == "O" { print $14 }' "$fixture/out"; }
# The host takes its time before the answer is confirmed here, so the two can
# lie on either side of a second. The time of the kept answer never moves.
later() { refresh; [ "$(column 8)" -gt "$before" ] && [ "$(task_time)" -gt "$before" ]; }
wait_for 'a later confirmation, and a task with the time of that answer' later
unchanged || fail 'time alone changed the answer'
hydra fleet attention-data > "$fixture/out"
grep -q '^HYDRA_ATTENTION' "$fixture/out" || fail 'attention does not work'

# A change is in the next refresh, whatever changed.
add_head bbbbbbbbbbbbbbbbbbbb second
refresh; asked 1 0 1 'a new head'
grep -q 'head_bbbbbbbbbbbbbbbbbbbb' "$fixture/out" || fail 'the new head is not shown'
refresh; unchanged || fail 'the new answer was not kept'
printf 'stopped\n' > "$heads/head_bbbbbbbbbbbbbbbbbbbb/desired-state"
refresh; if unchanged; then fail 'a changed state was not noticed'; fi
hydra fleet task submit build --input "$fixture/package" --key two > "$fixture/out" || fail 'the second task was not accepted'
refresh; if unchanged; then fail 'a new task was not noticed'; fi
# A store the reader refuses is refused in the same words.
printf 'nothing\n' > "$heads/head_bbbbbbbbbbbbbbbbbbbb/current-instance"
refresh; asked 1 0 1 'a broken store'
column 5 > "$fixture/refused"
rm -rf "$heads/head_bbbbbbbbbbbbbbbbbbbb"
[ "$(cat "$fixture/refused")" != - ] || fail 'a broken store was not reported'
refresh; refresh; unchanged || fail 'the repaired store did not settle'
rows > "$fixture/legacy"

# Off, then back.
touch "$fixture/off"; refresh
[ "$(column 6)" = unreachable ] || fail 'a host that is off is not unreachable'
[ "$(wc -l < "$fixture/sessions" | tr -d ' ')" -eq 1 ] || fail 'a host that is off was asked twice'
rm "$fixture/off"
is_back() { refresh; [ "$(column 6)" = reachable ]; }
wait_for 'the host to be seen again' is_back
wait_for 'the questions to end' unchanged

# An older Hydra put in place there: asked as before in the same refresh.
touch "$fixture/old"; refresh; asked 2 1 1 'a downgraded host'
rows | diff "$fixture/legacy" - >&2 || fail 'the rows were lost with the downgrade'
refresh; asked 1 1 0 'a host that stayed downgraded'
rm "$fixture/old"; refresh; refresh; asked 1 0 1 'an upgraded host'
# An answer that says nothing about what was asked is not believed.
touch "$fixture/false"; refresh; asked 2 1 1 'a false answer'
rows | diff "$fixture/legacy" - >&2 || fail 'a false answer changed the rows'
rm "$fixture/false"; refresh; refresh

# Only the SSH client says which key the host has.
touch "$fixture/liar"
add_head cccccccccccccccccccc third
refresh; asked 1 0 1 'a host that vouches for itself'
grep -q cccccccccccccccccccc "$answer" || fail 'the answer was not kept'
if grep -q liar "$answer"; then fail 'the host vouched for its own key'; fi
rm "$fixture/liar"
[ "$(stat -c %a "$answer" 2>/dev/null || stat -f %Lp "$answer")" = 600 ] || fail 'the kept answer is not private'

# The kept answer is of one destination, and goes with the alias.
grep -v nothing "$HYDRA_HOME/fleet/remotes/build.json" | sed 's/"target":"build"/"target":"other"/' > "$fixture/alias"
mv "$fixture/alias" "$HYDRA_HOME/fleet/remotes/build.json"
refresh; asked 1 1 0 'another destination'
hydra fleet revoke transport build --reason 'retired' >/dev/null
rm -f "$fixture/requests"; hydra tui --remote-data > "$fixture/out"
[ ! -e "$fixture/requests" ] || fail 'a revoked host was asked'
if grep -q head_ "$fixture/out"; then fail 'the kept answer of a revoked host was shown'; fi
hydra remote remove build >/dev/null
[ ! -e "$answer" ] || fail 'a removed alias left its answer'
printf 'Control centre refresh: unchanged, changed, older and false hosts passed\n'

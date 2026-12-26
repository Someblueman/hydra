#!/bin/sh
# Public fleet CLI tests with a controlled SSH transport and real C server.
set -eu
root="$(cd "$(dirname "$0")/.." && pwd)"
fixture="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
TMUX_TMPDIR="$(mktemp -d /tmp/hydra-fleet.XXXXXX)"
TMUX_SOCKET="$TMUX_TMPDIR/tmux-$(id -u)/default"
unset TMUX TMUX_PANE
cleanup() {
    if [ -S "$TMUX_SOCKET" ]; then
        tmux -S "$TMUX_SOCKET" kill-server 2>/dev/null || true
    fi
    if [ -n "${coordinator:-}" ]; then
        kill "$coordinator" 2>/dev/null || true
    fi
    if [ -n "${ssh_pid:-}" ]; then
        kill "$ssh_pid" 2>/dev/null || true
    fi
    rm -rf "$fixture"
    # The server is gone; its socket file is not removed by kill-server.
    rm -rf "$TMUX_TMPDIR"
}
trap cleanup 0
trap 'exit 130' INT
trap 'exit 143' TERM HUP
HYDRA_HOME="$fixture/home"
HYDRA_FLEET_BIN="${HYDRA_FLEET_BIN:?HYDRA_FLEET_BIN is required: run via make test or make test-one T=<name>}"
export HYDRA_HOME TMUX_TMPDIR TMUX_SOCKET HYDRA_FLEET_BIN
mkdir -p "$fixture/bin"
cat > "$fixture/bin/ssh" <<'SSH'
#!/bin/sh
set -eu
[ -z "${HYDRA_TEST_SSH_ARGV:-}" ] || printf '%s\n' "$*" >> "$HYDRA_TEST_SSH_ARGV"
while [ $# -gt 2 ]; do shift; done
if [ -n "${HYDRA_TEST_OFFLINE_FILE:-}" ] && [ -f "$HYDRA_TEST_OFFLINE_FILE" ] && [ "$1" = good ]; then exit 255; fi
case "$1" in
    key) echo 'Host key verification failed.' >&2; exit 255 ;;
    auth) echo 'Permission denied (publickey).' >&2; exit 255 ;;
    offline) echo 'Connection refused' >&2; exit 255 ;;
    slow) [ -z "${HYDRA_TEST_SSH_PID:-}" ] || echo $$ > "$HYDRA_TEST_SSH_PID"; exec sleep 30 ;;
    slowgood)
        sleep 2
        request="$(cat)"
        handshake='{"schema_version":1,"ok":true,"command":"fleet-handshake","data":{"hydra_version":"2.1.0","fleet_protocol":1,"state_schema":2,"event_schema":1,"json_schema":1,"capabilities":["list","overview"]}}'
        # An observation asks for the handshake on the command line and for
        # its action on standard input: one session, two answers.
        case "$2" in *'"action":"handshake"'*) printf '%s\n' "$handshake" ;; esac
        # The control centre asks for the listing on the command line as well.
        case "$2" in *'"action":"list"'*)
            printf '%s\n' '{"schema_version":1,"ok":true,"command":"fleet-snapshot","data":{"heads":[{"project_path":"/srv/slowgood","branch":"delayed","head_id":"head_delayed","current_instance":"instance_delayed","desired_state":"running"}]}}' ;;
        esac
        case "$request" in
            *'"action":"handshake"'*)
                printf '%s\n' "$handshake" ;;
            *'"action":"list"'*)
                printf '%s\n' '{"schema_version":1,"ok":true,"command":"fleet-snapshot","data":{"heads":[{"project_path":"/srv/slowgood","branch":"delayed","head_id":"head_delayed","current_instance":"instance_delayed","desired_state":"running"}]}}' ;;
            *)
                printf '%s\n' '{"schema_version":1,"ok":true,"command":"fleet-overview","data":{"snapshot_schema_version":1,"receiver_observed_at":1,"tasks":[]}}' ;;
        esac
        exit 0 ;;
    malformed) echo '{bad json'; exit ;;
    nocap)
        # Answers the action although its handshake does not advertise it.
        cat > /dev/null
        printf '%s\n' '{"schema_version":1,"ok":true,"command":"fleet-handshake","data":{"hydra_version":"2.1.0","fleet_protocol":1,"state_schema":2,"event_schema":1,"json_schema":1,"capabilities":[]}}'
        printf '%s\n' '{"schema_version":1,"ok":true,"command":"fleet-snapshot","data":{"heads":[]}}'
        exit 0 ;;
    nocapsolo)
        # A compatible receiver that advertises nothing, for the handshake alone.
        cat > /dev/null
        printf '%s\n' '{"schema_version":1,"ok":true,"command":"fleet-handshake","data":{"hydra_version":"2.1.0","fleet_protocol":1,"state_schema":2,"event_schema":1,"json_schema":1,"capabilities":[]}}'
        exit 0 ;;
    refusing)
        # A compatible receiver whose command fails with its own error.
        cat > /dev/null
        printf '%s\n' '{"schema_version":1,"ok":true,"command":"fleet-handshake","data":{"hydra_version":"2.1.0","fleet_protocol":1,"state_schema":2,"event_schema":1,"json_schema":1,"capabilities":["list","overview"]}}'
        printf '%s\n' '{"schema_version":1,"ok":false,"command":"fleet","error":{"code":"receiver_refused","message":"the command failed on the host","recovery":"inspect the host"}}'
        exit 1 ;;
    skew) printf '{"schema_version":1,"ok":true,"command":"fleet-handshake","data":{"hydra_version":"2.1.0","fleet_protocol":9,"capabilities":[]}}\n'; exit ;;
esac
exec /bin/sh -c "$2"
SSH
chmod +x "$fixture/bin/ssh"
PATH="$fixture/bin:$PATH"
export PATH
"$root/bin/hydra" remote add good good --hydra "$root/bin/hydra"
HYDRA_TEST_SSH_ARGV="$fixture/ssh-argv"
export HYDRA_TEST_SSH_ARGV
"$root/bin/hydra" fleet list --json > "$fixture/result"
grep -q '"heads":\[\]' "$fixture/result"
# The handshake and the listing share one SSH session per host.
[ "$(wc -l < "$fixture/ssh-argv")" -eq 1 ] || { echo "fleet list started $(wc -l < "$fixture/ssh-argv") SSH sessions for one host"; exit 1; }
# An alias shares one connection by default, or logs in for each call where the
# socket path is too long for SSH. Either way Hydra names the control path, so
# it neither starts nor reuses a ControlMaster from the user's SSH config.
grep -Eq -- '-o ControlMaster=(auto -o ControlPersist=60 -o ControlPath=/.*/fleet/sockets/[0-9a-f]{24}|no -o ControlPath=none) good ' "$fixture/ssh-argv"
grep -q -- '-o ServerAliveInterval=10 -o ServerAliveCountMax=3 ' "$fixture/ssh-argv"
# An operation that only reads on the host shares the handshake's session;
# one that changes the host is sent in a second session, after the handshake
# has been judged.
sessions() {
    : > "$fixture/ssh-argv"
    "$@" > "$fixture/sessions-out" 2>&1 || :
    wc -l < "$fixture/ssh-argv" | tr -d ' '
}
absent_task="task_0000000000000000000000000000000000000000000000000000000000000000"
[ "$(sessions "$root/bin/hydra" fleet list good --json)" -eq 1 ] || { echo 'fleet list HOST is not one SSH session'; exit 1; }
grep -q '"heads":\[\]' "$fixture/sessions-out"
[ "$(sessions "$root/bin/hydra" fleet doctor good --json)" -eq 1 ] || { echo 'fleet doctor HOST is not one SSH session'; exit 1; }
[ "$(sessions "$root/bin/hydra" fleet admission good --json -- status)" -eq 1 ] || { echo 'fleet admission HOST is not one SSH session'; exit 1; }
grep -q '"command":"admission"' "$fixture/sessions-out"
[ "$(sessions "$root/bin/hydra" fleet task status good --id "$absent_task")" -eq 1 ] || { echo 'fleet task status is not one SSH session'; exit 1; }
grep -q '"ok":false' "$fixture/sessions-out"
[ "$(sessions "$root/bin/hydra" fleet task cancel good --id "$absent_task")" -eq 2 ] || { echo 'fleet task cancel was not sent after a judged handshake'; exit 1; }
# The control centre's remote data needs a host's listing and its overview:
# both come from one session.
[ "$(sessions "$root/bin/hydra" fleet tui-visual-data)" -eq 1 ] || { echo 'the control centre data is not one SSH session per host'; exit 1; }
awk -F '\t' '$1=="T" && $2=="good" && $3=="responded" && $4==0 && $6=="reachable" {found=1} END {exit !found}' "$fixture/sessions-out"
"$root/bin/hydra" remote add separate good --hydra "$root/bin/hydra" --no-multiplex
: > "$fixture/ssh-argv"
"$root/bin/hydra" fleet list separate --json > "$fixture/separate-result"
grep -q '"heads":\[\]' "$fixture/separate-result"
grep -q -- '-o ControlMaster=no -o ControlPath=none good ' "$fixture/ssh-argv"
if grep -q -- 'ControlMaster=auto' "$fixture/ssh-argv"; then echo 'an alias with separate connections shared one'; exit 1; fi
"$root/bin/hydra" remote remove separate >/dev/null
unset HYDRA_TEST_SSH_ARGV
rm -f "$fixture/ssh-argv"
"$root/bin/hydra" fleet overview --json > "$fixture/overview"
grep -q '"snapshot_schema_version":1' "$fixture/overview"
grep -q '"state":"reachable"' "$fixture/overview"
grep -q '"state":"fresh"' "$fixture/overview"
[ -f "$HYDRA_HOME/fleet/observations/good.json" ]
"$root/bin/hydra" fleet attention --json > "$fixture/attention"
grep -q '"command":"fleet-attention"' "$fixture/attention"
grep -q '"items":\[\]' "$fixture/attention"
HYDRA_TEST_OFFLINE_FILE="$fixture/offline"
export HYDRA_TEST_OFFLINE_FILE
: > "$HYDRA_TEST_OFFLINE_FILE"
"$root/bin/hydra" fleet overview --json > "$fixture/stale-overview"
grep -q '"cached":true' "$fixture/stale-overview"
grep -q '"state":"stale"' "$fixture/stale-overview"
grep -q '"state":"unreachable"' "$fixture/stale-overview"
rm "$HYDRA_TEST_OFFLINE_FILE"
if "$root/bin/hydra" remote add bad 'host;touch nope' >/dev/null 2>&1; then exit 1; fi
for host in key auth offline slow malformed skew; do
    "$root/bin/hydra" remote add "$host" "$host" >/dev/null
done
if "$root/bin/hydra" fleet list --json --timeout 1 --jobs 8 > "$fixture/result"; then exit 1; fi
for code in host_key_failed authentication_failed offline timeout invalid_response version_mismatch; do
    grep -q "\"code\":\"$code\"" "$fixture/result"
done
grep -q '"partial":true' "$fixture/result"
# One session per host still tells a host that cannot be reached (above) from
# one without Hydra, one whose command failed, and one that does not offer
# the operation, each with the reason the host or SSH gave.
"$root/bin/hydra" remote add nohydra good --hydra /nonexistent/bin/hydra >/dev/null
"$root/bin/hydra" remote add nocap nocap >/dev/null
"$root/bin/hydra" remote add refusing refusing >/dev/null
: > "$fixture/ssh-argv"
HYDRA_TEST_SSH_ARGV="$fixture/ssh-argv"
export HYDRA_TEST_SSH_ARGV
for action in list overview; do
    "$root/bin/hydra" fleet "$action" --json --timeout 1 --jobs 16 > "$fixture/specific" || :
    grep -q '"code":"remote_failed","message":"[^"]*nonexistent[^"]*hydra' "$fixture/specific" || { echo "$action: a host without Hydra is not reported as such"; exit 1; }
    grep -q '"code":"receiver_refused","message":"the command failed on the host"' "$fixture/specific" || { echo "$action: a failed command lost its error"; exit 1; }
    grep -q '"code":"capability_unavailable"' "$fixture/specific" || { echo "$action: an unadvertised operation was accepted"; exit 1; }
    grep -q '"code":"offline"' "$fixture/specific" || { echo "$action: an unreachable host is not offline"; exit 1; }
done
unset HYDRA_TEST_SSH_ARGV
# Ten hosts, two observations: one SSH session per host and observation.
[ "$(wc -l < "$fixture/ssh-argv")" -eq 20 ] || { echo "two observations of ten hosts started $(wc -l < "$fixture/ssh-argv") SSH sessions"; exit 1; }
rm -f "$fixture/ssh-argv"
# The same holds for one named host, and a receiver that answers an
# operation it does not advertise is still refused.
if "$root/bin/hydra" fleet list nohydra --json > "$fixture/specific" 2>&1; then echo 'a host without Hydra listed'; exit 1; fi
grep -q '"code":"remote_failed","message":"[^"]*nonexistent[^"]*hydra' "$fixture/specific"
if "$root/bin/hydra" fleet list refusing --json > "$fixture/specific" 2>&1; then echo 'a failed command listed'; exit 1; fi
grep -q '"code":"receiver_refused"' "$fixture/specific"
if "$root/bin/hydra" fleet list nocap --json > "$fixture/specific" 2>&1; then echo 'an unadvertised operation was accepted'; exit 1; fi
grep -q '"code":"capability_unavailable"' "$fixture/specific"
if "$root/bin/hydra" fleet list offline --json > "$fixture/specific" 2>&1; then echo 'an unreachable host listed'; exit 1; fi
grep -q '"code":"offline"' "$fixture/specific"
if "$root/bin/hydra" fleet task status nocap --id "$absent_task" > "$fixture/specific" 2>&1; then echo 'a host without the task protocol answered'; exit 1; fi
grep -q '"code":"capability_unavailable"' "$fixture/specific"
# The handshake of a named host is the receiver's own answer: the capability
# list it returns cannot be required to contain the handshake itself.
"$root/bin/hydra" fleet handshake good --json > "$fixture/specific" || { echo 'fleet handshake HOST failed for a reachable host'; cat "$fixture/specific"; exit 1; }
grep -q '"ok":true' "$fixture/specific"
grep -q '"command":"fleet-handshake"' "$fixture/specific"
grep -q '"fleet_protocol":1' "$fixture/specific"
grep -q '"capabilities":\[' "$fixture/specific"
grep -q '"host":"good"' "$fixture/specific"
if "$root/bin/hydra" fleet handshake offline --json > "$fixture/specific" 2>&1; then echo 'an unreachable host shook hands'; exit 1; fi
grep -q '"code":"offline"' "$fixture/specific"
if "$root/bin/hydra" fleet handshake nohydra --json > "$fixture/specific" 2>&1; then echo 'a host without Hydra shook hands'; exit 1; fi
grep -q '"code":"remote_failed"' "$fixture/specific"
if "$root/bin/hydra" fleet handshake skew --json > "$fixture/specific" 2>&1; then echo 'an incompatible host shook hands'; exit 1; fi
grep -q '"code":"version_mismatch"' "$fixture/specific"
# A receiver whose handshake lists no capabilities still answers it.
"$root/bin/hydra" remote add nocapsolo nocapsolo >/dev/null
"$root/bin/hydra" fleet handshake nocapsolo --json > "$fixture/specific" || { echo 'fleet handshake HOST needs an advertised capability'; exit 1; }
grep -q '"capabilities":\[\]' "$fixture/specific"
for host in nohydra nocap nocapsolo refusing; do "$root/bin/hydra" remote remove "$host" >/dev/null; done
"$root/bin/hydra" remote add slowgood slowgood --hydra "$root/bin/hydra"
"$root/bin/hydra" fleet tui-visual-data > "$fixture/tui-v2"
awk -F '\t' '$1=="T" && $2=="good" && $3=="responded" && $4==0 {empty=1}
    $1=="T" && $2=="slowgood" && $3=="responded" && $4==1 && $6=="reachable" && $7=="fresh" {delayed=1}
    $1=="T" && $2=="offline" && $3=="failed" && $5=="offline" {failed=1}
    END {exit !(empty && delayed && failed)}' "$fixture/tui-v2"
awk -F '\t' '$1=="F" && $2=="slowgood" && $3=="/srv/slowgood" && $4=="delayed" && $5=="head_delayed" && $6=="instance_delayed" {found=1}
    END {exit !found}' "$fixture/tui-v2"
# `hydra tui` reads the same stream through the shell (--remote-data): with
# hosts registered it is the helper's own, not an error envelope.
"$root/bin/hydra" tui --remote-data > "$fixture/tui-remote"
[ "$(head -n 1 "$fixture/tui-remote")" = "$(printf 'HYDRA_FLEET_TUI\t3')" ] || { echo 'hydra tui --remote-data is not the fleet stream'; exit 1; }
awk -F '\t' '$1=="T" && $2=="good" && $3=="responded" {good=1} $1=="F" && $2=="slowgood" && $4=="delayed" {delayed=1}
    END {exit !(good && delayed)}' "$fixture/tui-remote"
# The fleet case passes the native TUI it built; a missing binary is a failure.
: "${HYDRA_TUI_BIN:?}"
"$HYDRA_TUI_BIN" --fleet --headless-fixture "$fixture/tui-v2" --view hosts --ascii --size 140x30 > "$fixture/hosts.out"
# The Hosts list gives a responded host its head count and freshness and
# a failed one no head count; the failed host's detail names its
# recorded reason.
grep -Eq '^ +\* good +0 heads / fresh' "$fixture/hosts.out"
grep -Eq '^ +! offline +disconnected / -- heads' "$fixture/hosts.out"
grep -q 'CPU / memory / load: unavailable' "$fixture/hosts.out"
"$HYDRA_TUI_BIN" --fleet --headless-fixture "$fixture/tui-v2" --view hosts --ascii --size 140x30 \
    --keys jjjj > "$fixture/hosts-offline.out"
grep -Eq '^ +>! offline +disconnected' "$fixture/hosts-offline.out"
grep -q 'Connection: disconnected; offline / never observed' "$fixture/hosts-offline.out"
for host in key auth offline malformed skew good slowgood; do "$root/bin/hydra" remote remove "$host" >/dev/null; done
HYDRA_TEST_SSH_PID="$fixture/ssh-pid"
export HYDRA_TEST_SSH_PID
"$root/bin/hydra" fleet list --json --timeout 30 > "$fixture/cancel-result" &
coordinator=$!
attempt=0
while [ ! -f "$HYDRA_TEST_SSH_PID" ] && [ "$attempt" -lt 50 ]; do sleep 0.1; attempt=$((attempt + 1)); done
[ -f "$HYDRA_TEST_SSH_PID" ] || { kill "$coordinator"; exit 1; }
ssh_pid="$(cat "$HYDRA_TEST_SSH_PID")"
kill -TERM "$coordinator"
if wait "$coordinator"; then exit 1; fi
coordinator=""
# The cancelled ssh is orphaned, so it stays visible to kill -0 until init reaps it.
attempt=0
while kill -0 "$ssh_pid" 2>/dev/null && [ "$attempt" -lt 100 ]; do sleep 0.1; attempt=$((attempt + 1)); done
if kill -0 "$ssh_pid" 2>/dev/null; then kill "$ssh_pid" 2>/dev/null || :; echo 'SSH survived cancellation'; exit 1; fi
ssh_pid=""
printf 'Fleet CLI transport, partial failures, and cancellation passed\n'

guard_repo="$fixture/guard-repo"
mkdir -p "$guard_repo"
git -C "$guard_repo" init -q
git -C "$guard_repo" config user.email hydra-test@example.invalid
git -C "$guard_repo" config user.name 'Hydra Fleet Test'
: > "$guard_repo/fixture"
git -C "$guard_repo" add fixture
git -C "$guard_repo" commit -qm fixture
(cd "$guard_repo" && "$root/bin/hydra" init --no-agent --trust >/dev/null)
(cd "$guard_repo" && HYDRA_NO_SWITCH=1 "$root/bin/hydra" spawn fleet-guard --no-agent >/dev/null)
guard_project_id="$(find "$HYDRA_HOME/state/v2/projects" -mindepth 1 -maxdepth 1 -type d -name 'project_*' -print -quit | sed 's#.*/##')"
guard_state="$HYDRA_HOME/state/v2/projects/$guard_project_id"
guard_head_dir="$(find "$guard_state/heads" -mindepth 1 -maxdepth 1 -type d -name 'head_*' -print -quit)"
guard_head_id="$(sed -n '1p' "$guard_head_dir/head-id")"
guard_instance="$(sed -n '1p' "$guard_head_dir/current-instance")"
guard_session="$(sed -n '1p' "$guard_head_dir/session")"
guard_session_id="$(tmux display-message -p -t "=$guard_session:" '#{session_id}')"

assert_attach_refused() {
    guard_output="$(cd "$guard_repo" && "$root/bin/hydra" fleet-local attach fleet-guard "$guard_instance" 2>&1)" || {
        echo "$guard_output" >&2
        echo 'fleet-local attach unexpectedly failed before identity guard' >&2
        exit 1
    }
    printf '%s\n' "$guard_output" | grep -Fq 'Hydra attach refused: session identity changed'
}

tmux set-environment -t "$guard_session" HYDRA_PROJECT_ID project_wrong
assert_attach_refused
tmux set-environment -t "$guard_session" HYDRA_PROJECT_ID "$guard_project_id"
tmux set-environment -t "$guard_session" HYDRA_HEAD_ID head_wrong
assert_attach_refused
tmux set-environment -t "$guard_session" HYDRA_HEAD_ID "$guard_head_id"
tmux set-environment -t "$guard_session" HYDRA_INSTANCE_ID instance_wrong
assert_attach_refused
tmux set-environment -t "$guard_session" HYDRA_INSTANCE_ID "$guard_instance"

guard_stale_instance=instance_stale
if (cd "$guard_repo" && "$root/bin/hydra" fleet-local attach fleet-guard "$guard_stale_instance" > "$fixture/stale-attach" 2>&1); then
    echo 'stale lifecycle instance was accepted' >&2
    exit 1
fi
grep -Fq 'head instance changed' "$fixture/stale-attach"

# Read a head on another host, leave it a message and see what its agent waits
# for, all through the request an SSH client makes.
"$root/bin/hydra" remote add guard good --hydra "$root/bin/hydra" > "$fixture/guard-add" || { cat "$fixture/guard-add"; exit 1; }
guard_expect() { grep -q "$1" "$2" || { echo "expected $1 in:"; cat "$2"; exit 1; }; }
guard_fleet() { _action=$1; shift; "$root/bin/hydra" fleet "$_action" guard --project "$guard_repo" "$@"; }
tmux send-keys -t "=$guard_session:0.0" "printf 'tail-%s \\303\\251 \"q\"\\n' marker" Enter
attempt=0
until guard_fleet tail -- fleet-guard 5 > "$fixture/tail" && grep -q "^tail-marker $(printf '\303\251') \"q\"\$" "$fixture/tail"; do
    [ "$attempt" -lt 50 ] || { cat "$fixture/tail"; echo 'fleet tail did not show the terminal'; exit 1; }
    attempt=$((attempt + 1)); sleep 0.1
done
[ "$(wc -l < "$fixture/tail")" -le 5 ] || { echo 'fleet tail ignored its line count'; exit 1; }
guard_fleet tail --json --instance "$guard_instance" -- fleet-guard > "$fixture/tail"
guard_expect '"text":".*tail-marker' "$fixture/tail"
if guard_fleet tail --instance instance_old -- fleet-guard > "$fixture/tail"; then echo 'fleet tail read a replaced instance'; exit 1; fi
guard_expect '"code":"stale_instance"' "$fixture/tail"
if guard_fleet tail -- fleet-guard 0 > "$fixture/tail"; then echo 'fleet tail accepted 0 lines'; exit 1; fi
guard_expect '"code":"invalid_input"' "$fixture/tail"
guard_message="please rerun 'make test'
then \"report\""
guard_fleet send -- fleet-guard "$guard_message" > "$fixture/send"
guard_expect '"queued":true' "$fixture/send"
guard_queued="$(find "$HYDRA_HOME" -path '*queue*' -type f | head -1)"
[ "$(cat "$guard_queued")" = "$guard_message" ] || { echo 'fleet send changed the message'; exit 1; }
if guard_fleet send -- fleet-guard > "$fixture/send"; then echo 'fleet send accepted no message'; exit 1; fi
if guard_fleet send -- no-such-head hello > "$fixture/send"; then echo 'fleet send queued for an unknown head'; exit 1; fi
guard_waiting() { "$root/bin/hydra" fleet list guard --json > "$fixture/wait"; }
guard_record="$guard_head_dir/instances/$guard_instance/waiting"
guard_waiting
if grep -q '"waiting"' "$fixture/wait"; then echo 'a working agent is reported as waiting'; exit 1; fi
printf '1700000100\tturn\tk1\t-\n1700000200\tpermission\tk2\tBash: make install\n1700000300\tquestion\tk3\tlater\n' > "$guard_record"
guard_waiting
grep -q '"waiting":{"kind":"permission","since":1700000200,"detail":"Bash: make install","id":"'"$guard_instance"':1700000200:k2","reply":"terminal"}' "$fixture/wait" || { cat "$fixture/wait"; echo 'fleet list does not say what the agent waits for'; exit 1; }
"$root/bin/hydra" fleet tui-visual-data > "$fixture/wait"
grep -q "^F	guard	.*	permission 1700000200 Bash: make install	terminal k2\$" "$fixture/wait" || { cat "$fixture/wait"; echo 'the control centre is not told what the agent waits for'; exit 1; }
printf 'nonsense\n0\tturn\tk\t-\n1700000100\tturn\tk1\t-\n' > "$guard_record"
guard_waiting
guard_expect '"waiting":{"kind":"turn","since":1700000100,"detail":null,"id":"'"$guard_instance"':1700000100:k1","reply":"terminal"}' "$fixture/wait"
# A reply travels as `hydra reply` on the host. An answer must name its wait.
guard_requests="$guard_head_dir/instances/$guard_instance/requests"
guard_wait="$guard_instance:1700000200:s/k2"
printf '1700000200\tpermission\ts/k2\tBash: make install\n' > "$guard_record"
mkdir -p "$guard_requests/1700000200-k2"
printf 'make install "all"' > "$guard_requests/1700000200-k2/text"
printf '%s\n' $$ > "$guard_requests/1700000200-k2/listener"
guard_waiting
guard_expect "\"id\":\"$guard_instance:1700000200:s.*/k2\",\"reply\":\"decision\"" "$fixture/wait"
"$root/bin/hydra" fleet tui-visual-data > "$fixture/wait"
guard_expect "	permission 1700000200 Bash: make install	decision s/k2\$" "$fixture/wait"
guard_fleet reply -- fleet-guard > "$fixture/reply"
guard_expect '"reply":"decision","text":"make install \\"all\\""' "$fixture/reply"
guard_refused() {
    _code=$1; shift
    if guard_fleet reply -- "$@" > "$fixture/reply"; then echo "fleet reply accepted: $*"; exit 1; fi
    guard_expect "\"code\":\"$_code\"" "$fixture/reply"
}
guard_refused invalid_input fleet-guard --allow
guard_refused invalid_input fleet-guard -- hello
guard_refused invalid_input fleet-guard --wait '' --allow
guard_refused invalid_input fleet-guard --wait "$guard_wait" --wait '' --allow
guard_refused invalid_input fleet-guard --wait "$guard_wait" --stdin
guard_refused invalid_input --allow
guard_refused stale_instance fleet-guard --wait "instance_old:1700000200:s/k2" --allow
guard_refused wait_ended fleet-guard --wait "$guard_instance:1700000201:s/k2" --allow
guard_refused wait_mismatch fleet-guard --wait "$guard_wait" -- go on
# The hook that waits takes the answer by renaming it, and again once passed on.
(
    until [ -e "$guard_requests/1700000200-k2/answer" ]; do sleep 0.05; done
    mv "$guard_requests/1700000200-k2/answer" "$guard_requests/1700000200-k2.taken"
    cat "$guard_requests/1700000200-k2.taken" > "$fixture/answer"
    mv "$guard_requests/1700000200-k2.taken" "$guard_requests/1700000200-k2.passed"
) &
guard_taker=$!
guard_fleet reply -- fleet-guard --wait "$guard_wait" --deny -- 'use "make  check"' > "$fixture/reply" || { kill "$guard_taker" 2>/dev/null || :; cat "$fixture/reply"; exit 1; }
wait "$guard_taker"
guard_expect '"delivered":true' "$fixture/reply"
guard_expect 'use \\"make  check\\"' "$fixture/answer"
rm -rf "$guard_requests"
: > "$guard_head_dir/instances/$guard_instance/agent-exit"
guard_waiting
if grep -q '"waiting"' "$fixture/wait"; then echo 'an agent that has exited is reported as waiting'; exit 1; fi
rm "$guard_head_dir/instances/$guard_instance/agent-exit" "$guard_record"
printf 'Fleet send, tail and waiting agents passed\n'

guard_server_pid="$(tmux -S "$TMUX_SOCKET" display-message -p '#{pid}')"
tmux -S "$TMUX_SOCKET" kill-server
# kill-server returns before the old server exits; a client that connects to
# it meanwhile fails with "server exited unexpectedly".
attempt=0
while kill -0 "$guard_server_pid" 2>/dev/null && [ "$attempt" -lt 100 ]; do sleep 0.05; attempt=$((attempt + 1)); done
if kill -0 "$guard_server_pid" 2>/dev/null; then echo 'tmux server survived kill-server' >&2; exit 1; fi
tmux -f /dev/null new-session -d -s "$guard_session" /bin/sh
[ "$(tmux display-message -p -t "=$guard_session:" '#{session_id}')" = "$guard_session_id" ]
tmux set-environment -t "$guard_session" HYDRA_PROJECT_ID replacement_project
tmux set-environment -t "$guard_session" HYDRA_HEAD_ID replacement_head
tmux set-environment -t "$guard_session" HYDRA_INSTANCE_ID replacement_instance
assert_attach_refused
printf 'Fleet attach identity guard public-route regressions passed\n'

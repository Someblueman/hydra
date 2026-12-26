#!/bin/sh
# One shared SSH connection per alias, against a private loopback OpenSSH
# daemon: how many logins calls take, and that a lost, stopped or revoked
# connection never outlives its use. Prints SKIP and exits 0 without an
# OpenSSH server. See docs/FLEET.md (Commands and state).
set -eu
root="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
HYDRA_FLEET_BIN="${HYDRA_FLEET_BIN:?HYDRA_FLEET_BIN is required: run via make test-shared-connection-ssh}"
# Short: the control socket's path has to fit in a socket address.
fixture="$(mktemp -d "${TMPDIR:-/tmp}/s.XXXXXX")"
sshd_pids="" ssh_config="" frozen=""
# shellcheck disable=SC2034 # Read by t3_distributed_ssh.sh.
receiver_path="$PATH" t3_ssh_log_level=INFO
# shellcheck source=/dev/null
. "$root/tests/t3_distributed_ssh.sh"
HYDRA_HOME="$fixture/h" HYDRA_NONINTERACTIVE=1
export HYDRA_FLEET_BIN HYDRA_HOME HYDRA_NONINTERACTIVE
# The master of an alias titles its process "ssh: <socket> [mux]".
masters() { ps -eo pid=,args= | awk -v dir="$HYDRA_HOME/fleet/sockets/" 'index($0, dir) && /\[mux\]/ { print $1 }'; }
# shellcheck disable=SC2329,SC2317 # Called by the EXIT trap.
cleanup() {
    for pid in $(masters) $sshd_pids; do kill "$pid" 2>/dev/null || :; done
    for pid in $frozen; do kill -KILL "$pid" 2>/dev/null || :; done
    rm -rf "$fixture"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM HUP
fail() { printf 'FAIL %s\n' "$*" >&2; cat "$fixture/out" >&2 2>/dev/null || :; exit 1; }

if ! t3_ssh_available; then
    printf 'SKIP fleet shared connection: OpenSSH server or client unavailable\n'
    exit 0
fi
mkdir -p "$HYDRA_HOME" "$fixture/r"
t3_ssh_start
# Holds a call open on the host while the file "slow" exists.
cat > "$fixture/ssh/host-a-force" <<EOF
#!/bin/sh
if [ -e '$fixture/slow' ]; then : > '$fixture/slow-started'; sleep 1; fi
exec /bin/sh -c "\${SSH_ORIGINAL_COMMAND:?}"
EOF
log="$fixture/ssh/host-a.log"
hydra() { "$root/bin/hydra" "$@"; }
add() { _name=$1; shift; hydra remote add "$_name" host-a --hydra "$root/bin/hydra" --home "$fixture/r" --ssh-config "$ssh_config" "$@" >/dev/null; }
logins() { grep -c 'Accepted publickey' "$log" || :; }
list() { hydra fleet list "$1" --json > "$fixture/out"; }
# Runs the rest of the arguments and expects that they logged in $1 times.
expect_logins() {
    _want=$1 _before=$(logins); shift
    "$@" || fail "command failed: $*"
    _got=$(($(logins) - _before))
    [ "$_got" -eq "$_want" ] || fail "$* logged in $_got times, not $_want"
}
reached() { grep -q '"state":"reachable"' "$fixture/out" || grep -q '"heads":\[\]' "$fixture/out"; }
wait_no_master() {
    _polls=0
    while [ -n "$(masters)" ]; do
        [ "$_polls" -lt 50 ] || fail "$1 left the connection open"
        _polls=$((_polls + 1)); sleep 0.1
    done
}
host_key=$(ssh-keygen -lf "$fixture/ssh/host-a-host.pub" | awk '{ print $2 }')
known_peer() { tr -d "\\\\" < "$fixture/out" | grep -qF "$host_key"; }

# Default alias: the first call logs in, later ones travel on its connection
# and still name the host key that was checked.
add shared
expect_logins 1 list shared
reached || fail 'the first call did not reach the host'
known_peer || fail 'the first call does not name the host key'
expect_logins 0 list shared
reached || fail 'the second call did not reach the host'
known_peer || fail 'a call on the shared connection does not name the host key'
expect_logins 0 hydra fleet doctor shared --json > "$fixture/out"
[ "$(masters | wc -l)" -eq 1 ] || fail 'the alias does not have exactly one connection'

# The key belongs to the connection that carried the call, also when another
# call replaces that connection, and its record, in the meantime.
key_file=$(find "$HYDRA_HOME/fleet/sockets" -name '*.key')
cp "$key_file" "$fixture/key"
touch "$fixture/slow"
list shared &
call=$!
polls=0
until [ -e "$fixture/slow-started" ]; do
    [ "$polls" -lt 50 ] || fail 'the slow call did not start'
    polls=$((polls + 1)); sleep 0.1
done
printf 'SHA256:replaced' > "$key_file"
wait "$call" || fail 'the slow call failed'
cp "$fixture/key" "$key_file"
rm "$fixture/slow"
known_peer || fail 'a call reports the key of the connection that replaced its own'

# Behind a jump host the key is the host's own, not the jump host's.
{ sed 's/^Host host-a$/Host jumped/' "$fixture/ssh/host-a-config"; printf ' ProxyJump host-b\n'; cat "$fixture/ssh/host-b-config"; } > "$fixture/ssh/jump-config"
hydra remote add jumped jumped --hydra "$root/bin/hydra" --home "$fixture/r" --ssh-config "$fixture/ssh/jump-config" >/dev/null
expect_logins 1 list jumped
known_peer || fail 'a login through a jump host does not name the host key'
expect_logins 0 list jumped
known_peer || fail 'a shared connection through a jump host does not name the host key'
hydra remote remove jumped >/dev/null

# Opting out logs in for every call and leaves nothing behind.
add separate --no-multiplex
expect_logins 1 list separate
expect_logins 1 list separate
[ "$(masters | wc -l)" -eq 1 ] || fail 'an alias with separate connections opened a shared one'

# A killed master leaves its socket behind; the next call logs in again.
kill -KILL "$(masters)"
expect_logins 1 list shared
reached || fail 'no answer after the master was killed'
expect_logins 0 list shared

# A connection in constant use is replaced once it is old.
touch -t 200001010000 "$HYDRA_HOME"/fleet/sockets/*.key
expect_logins 1 list shared
expect_logins 0 list shared
[ "$(masters | wc -l)" -eq 1 ] || fail 'a replaced connection stayed open'

# A connection that stops answering, as after a network cut, costs one timed
# out call: that call closes it and the next one logs in again.
frozen=$(ps -eo pid=,ppid=,args= | awk -v parent="${sshd_pids# }" '
    { pid[NR]=$1; up[NR]=$2 }
    END { split(parent, first, " "); want[first[1]]=1
          for (turn=0; turn<4; turn++) for (i=1; i<=NR; i++) if (want[up[i]]) want[pid[i]]=1
          for (i=1; i<=NR; i++) if (want[pid[i]] && pid[i] != first[1]) print pid[i] }')
[ -n "$frozen" ] || fail 'found no server process for the shared connection'
# shellcheck disable=SC2086 # One word per process.
kill -STOP $frozen
hydra fleet list shared --json --timeout 2 > "$fixture/out" 2>&1 || :
if reached; then fail 'a frozen connection answered'; fi
expect_logins 1 list shared
reached || fail 'no answer after a dead connection was dropped'
expect_logins 0 list shared
# shellcheck disable=SC2086
kill -KILL $frozen 2>/dev/null || :
frozen=""

# Replacing or removing an alias closes its connection.
add shared
wait_no_master 'remote add'
expect_logins 1 list shared
# A session in progress on it, such as an attached terminal, still finishes.
socket=$(find "$HYDRA_HOME/fleet/sockets" -type s)
ssh -F "$ssh_config" -o ControlMaster=no -o ControlPath="$socket" -o ProxyCommand=false host-a 'echo started; sleep 2; echo finished' > "$fixture/session" &
session=$!
polls=0
until grep -q started "$fixture/session"; do
    [ "$polls" -lt 50 ] || fail 'no session started on the shared connection'
    polls=$((polls + 1)); sleep 0.1
done
hydra remote remove shared >/dev/null
[ ! -S "$socket" ] || fail 'remote remove left the connection open to new calls'
wait "$session" || fail 'remote remove cut a session in progress'
grep -q finished "$fixture/session" || fail 'a session in progress did not finish'
wait_no_master 'remote remove'

# Revocation refuses the alias at once and closes its connection.
add shared
expect_logins 1 list shared
[ -n "$(masters)" ] || fail 'no shared connection to revoke'
hydra fleet revoke transport shared --reason 'test' >/dev/null
wait_no_master 'fleet revoke'
refused() { ! hydra fleet list shared --json > "$fixture/out" 2>&1; }
expect_logins 0 refused
grep -q 'revoked' "$fixture/out" || fail 'a revoked alias was not refused'

# A socket path that SSH cannot use falls back to separate logins.
long="$fixture/$(printf 'x%.0s' 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 31 32 33 34 35 36 37 38 39 40 41 42 43 44 45 46 47 48 49 50)"
mkdir "$long"
HYDRA_HOME="$long"
add shared
expect_logins 1 list shared
expect_logins 1 list shared
reached || fail 'no answer without a shared connection'
printf 'Fleet shared connection over loopback SSH passed\n'

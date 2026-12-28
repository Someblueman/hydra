#!/bin/sh
# The control centre's hosts, asked through a controlled SSH client: one that is
# off or slow does not hold up the others, is asked less often, keeps saying how
# old its data is, and is noticed when it comes back.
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
mkdir -p "$fixture/bin" "$fixture/asked"
# asked/HOST has a line for each session. A host whose file off-HOST exists
# answers nothing, like one that is switched off; slow-HOST answers late.
cat > "$fixture/bin/ssh" <<EOF
#!/bin/sh
while [ \$# -gt 2 ]; do shift; done
echo asked >> "$fixture/asked/\$1"
[ ! -e "$fixture/off-\$1" ] || exec sleep 30
[ ! -e "$fixture/slow-\$1" ] || sleep 1.4
exec /bin/sh -c "\$2"
EOF
chmod +x "$fixture/bin/ssh"
export WAIT_FOR_TIMEOUT=60
PATH="$fixture/bin:$PATH"
export PATH
fail() { printf 'FAIL: %s\n' "$*" >&2; cat "$fixture/out" >&2; exit 1; }
refresh() { "$root/bin/hydra" tui --remote-data "$@" > "$fixture/out"; }
asked() { wc -l < "$fixture/asked/$1" | tr -d ' '; }
# host NAME STATE CONNECTION FRESHNESS: what the stream says of a host.
host() {
    awk -F '\t' -v name="$1" -v state="$2" -v connection="$3" -v freshness="$4" \
        '$1 == "T" && $2 == name && $3 == state && $6 == connection && $7 == freshness { found = 1 } END { exit !found }' "$fixture/out"
}
nobody_asks() { [ -z "$(test_processes_naming "$fixture")" ]; }
column() { awk -F '\t' -v name="$1" -v n="$2" '$1 == "T" && $2 == name { print $n }' "$fixture/out"; }
for name in fast away late; do
    "$root/bin/hydra" remote add "$name" "$name" --hydra "$root/bin/hydra" --home "$fixture/receiver-$name" >/dev/null
done
refresh
for name in fast away late; do host "$name" responded reachable fresh || fail "$name did not answer"; done
[ ! -e "$HYDRA_HOME/fleet/standing/fast.json" ] || fail 'a host in good standing has a record'

# Off: the refresh that finds out waits; the next ones show the row and ask
# only the other hosts, and the host itself less and less often.
touch "$fixture/off-away"
rm -f "$fixture"/asked/*
refresh
host away responded unreachable stale || fail 'a host that is off is not unreachable'
[ "$(column away 5)" = timeout ] || fail 'the reason is lost'
confirmed="$(column away 8)"
for _round in 1 2 3 4 5 6; do
    refresh
    host fast responded reachable fresh || fail 'the host that answers lost its row'
    host away responded unreachable stale || fail 'a resting host is not shown as unreachable'
    [ "$(column away 5)" = timeout ] || fail 'a resting host lost its reason'
    [ "$(column away 8)" = "$confirmed" ] || fail 'a resting host does not say when it last answered'
done
[ "$(column away 9)" -ge 1 ] || fail 'the age of the data does not grow'
[ "$(asked fast)" -eq 7 ] || fail "the fast host was asked $(asked fast) times in 7 refreshes"
[ "$(asked away)" -le 3 ] || fail "the host that is off was asked $(asked away) times in 7 refreshes"
[ "$(asked away)" -ge 1 ] || fail 'the host that is off was forgotten'
# Attention, which Inbox reads, does not wait for it either.
wait_for 'the question to the host that is off to end' nobody_asks
rm -f "$fixture"/asked/*
"$root/bin/hydra" fleet attention-data > "$fixture/out"
grep -q '^END	0	1	0$' "$fixture/out" || fail 'attention does not say that it is partial'
[ "$(asked fast)" -eq 1 ] || fail 'attention did not ask the fast host'
# What a person types asks the host itself.
wait_for 'the question to the host that is off to end' nobody_asks
rm -f "$fixture"/asked/*
if "$root/bin/hydra" fleet list --json --timeout 1 > "$fixture/out"; then fail 'fleet list hid a host that is off'; fi
[ "$(asked away)" -eq 1 ] || fail 'fleet list did not ask the host that is off'

# Back: seen without any help, and at once by a refresh the user asks for.
rm "$fixture/off-away"
is_back() { refresh; host away responded reachable fresh; }
wait_for 'the host to be seen again' is_back
[ ! -e "$HYDRA_HOME/fleet/standing/away.json" ] || fail 'the record of a host that is back stayed'
touch "$fixture/off-away"
refresh
host away responded unreachable stale || fail 'the host is not off'
refresh; wait_for 'the question to the host that is off to end' nobody_asks
rm "$fixture/off-away"
refresh --now
host away responded reachable fresh || fail 'a refresh the user asked for did not ask the host'

# A question still open from before an answer does not replace it, and one to an
# alias that is removed meanwhile leaves nothing.
touch "$fixture/off-away"
refresh; refresh
rm "$fixture/off-away"
refresh --now
host away responded reachable fresh || fail 'the host did not answer'
wait_for 'the older question to end' nobody_asks
[ ! -e "$HYDRA_HOME/fleet/standing/away.json" ] || fail 'an older question replaced a newer answer'
"$root/bin/hydra" remote add gone gone --hydra "$root/bin/hydra" --home "$fixture/receiver-gone" >/dev/null
touch "$fixture/off-gone"
refresh; refresh
"$root/bin/hydra" remote remove gone >/dev/null
wait_for 'the question to the removed host to end' nobody_asks
for name in "$HYDRA_HOME"/fleet/standing/gone.*; do
    [ ! -e "$name" ] || fail "a removed alias has ${name##*/} again"
done

# Slow: the answer that took long is shown with its time while the next one is
# fetched, so the refresh starts no session with that host itself.
touch "$fixture/slow-late"
refresh
host late responded reachable fresh || fail 'a slow host does not answer'
confirmed="$(column late 8)"
refresh
host late responded reachable fresh || fail 'the last answer of a slow host is not shown'
[ "$(column late 8)" = "$confirmed" ] || fail 'the refresh waited for the slow host'
answered_since() { refresh; host late responded reachable fresh && [ "$(column late 8)" -gt "$confirmed" ]; }
wait_for 'a later answer of the slow host' answered_since
rm "$fixture/slow-late"
quick_again() { refresh; [ ! -e "$HYDRA_HOME/fleet/standing/late.json" ]; }
wait_for 'the slow host to be waited for again' quick_again

# A record says nothing about another destination, or once the alias is gone.
touch "$fixture/off-away"
refresh
[ -e "$HYDRA_HOME/fleet/standing/away.json" ] || fail 'no record of a host that is off'
wait_for 'the question to the host that is off to end' nobody_asks
sed 's/"target":"away"/"target":"fast"/' "$HYDRA_HOME/fleet/remotes/away.json" > "$fixture/alias"
mv "$fixture/alias" "$HYDRA_HOME/fleet/remotes/away.json"
refresh
host away responded reachable fresh || fail 'the record of another destination was used'
sed 's/"target":"fast"/"target":"away"/' "$HYDRA_HOME/fleet/remotes/away.json" > "$fixture/alias"
mv "$fixture/alias" "$HYDRA_HOME/fleet/remotes/away.json"
refresh
"$root/bin/hydra" remote remove away >/dev/null
[ ! -e "$HYDRA_HOME/fleet/standing/away.json" ] || fail 'a removed alias left its record'
wait_for 'the questions to end' nobody_asks
printf 'Control centre hosts: off, slow and back passed\n'

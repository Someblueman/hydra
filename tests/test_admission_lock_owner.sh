#!/bin/sh
# The admission lock names the process that holds it. A lock whose holder
# died on this host is taken over, by one waiter at a time; a lock held by a
# live process, by another host, or without an owner record is never broken.
# What a holder records is checked in tests/c/test_locks.c.
set -eu
ROOT="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck disable=SC1091
. "$ROOT/tests/helpers.sh"
TEST_DIR="$(test_mktemp_dir)"
trap 'test_stop_processes_naming "$TEST_DIR"; rm -rf "$TEST_DIR"' 0
test_exit_on_signals
export HYDRA_HOME="$TEST_DIR/home"
CLI="$ROOT/bin/hydra"
admit() { "$CLI" admission "$@"; }
fail() { printf 'FAIL: %s\n' "$1" >&2; exit 1; }
this_host="$(hostname 2>/dev/null || uname -n 2>/dev/null || echo unknown)"

admit configure 1 0 0 30 - >/dev/null
lock="$HYDRA_HOME/admission/lock"
[ ! -e "$lock" ] || fail 'a finished admission command releases the lock'

# Usage: plant_lock <pid|''> <host|''>: a lock as its holder leaves it.
plant_lock() {
    mkdir "$lock"
    : > "$lock/.claim"
    [ -z "$1" ] || printf '%s\n' "$1" > "$lock/pid"
    [ -z "$2" ] || printf '%s\n' "$2" > "$lock/host"
}
beside_lock() {
    for _bl_entry in "$lock".*; do
        [ ! -e "$_bl_entry" ] || printf '%s ' "${_bl_entry##*/}"
    done
}

# --- a holder that died on this host -------------------------------------
# No process can have PID 99999999: it is above every system's limit, so this
# holder is dead whatever else runs on the machine.
# A caller that could only wait for this lock would give up after about 2 s.
plant_lock 99999999 "$this_host"
admit status > "$TEST_DIR/after-dead" 2>&1 || { cat "$TEST_DIR/after-dead" >&2; fail 'an admission command takes over the lock of a holder that died on this host'; }
grep -q '"ok":true' "$TEST_DIR/after-dead" || fail 'the command that took the lock over answers'
[ ! -e "$lock" ] || fail 'the lock taken over is released'
[ -z "$(beside_lock)" ] || fail "taking the lock over leaves nothing beside it: $(beside_lock)"

# --- locks that are never broken -----------------------------------------
# This test's own shell is a live process on this host.
plant_lock "$$" "$this_host"
if admit status > "$TEST_DIR/live" 2>&1; then fail 'the lock of a live process is not broken'; fi
grep -q '"code":"state_unavailable"' "$TEST_DIR/live" || fail 'a held lock is reported as state_unavailable'
[ "$(sed -n '1p' "$lock/pid")" = "$$" ] || fail "the live holder's record is untouched"
rm -rf "$lock"

plant_lock 99999999 another-host.invalid
if admit status > "$TEST_DIR/foreign" 2>&1; then fail 'a lock held on another host is not broken'; fi
[ "$(sed -n '1p' "$lock/host")" = another-host.invalid ] || fail "the other host's record is untouched"
rm -rf "$lock"

plant_lock 99999999 ''
if admit status > "$TEST_DIR/no-host" 2>&1; then fail 'a lock without a host record is not broken'; fi
[ -d "$lock" ] || fail 'the lock without a host record is untouched'
rm -rf "$lock"

plant_lock '' ''
if admit status > "$TEST_DIR/no-owner" 2>&1; then fail 'a lock without an owner record is not broken'; fi
[ -d "$lock" ] || fail 'the lock without an owner record is untouched'
rm -rf "$lock"

# --- several waiters, one dead holder --------------------------------------
# Each caller must be serialized behind the one that broke the lock: every
# accepted request gets its own sequence number and one slot is granted.
# shellcheck source=/dev/null
. "$ROOT/tests/admission_race.sh"
plant_lock 99999999 "$this_host"
admission_race 8
[ ! -e "$lock" ] || fail 'the contended lock is released'
[ -z "$(beside_lock)" ] || fail "contended recovery leaves nothing beside the lock: $(beside_lock)"
printf 'Passed admission lock dead-holder takeover, live, foreign and unrecorded locks, and contended recovery\n'

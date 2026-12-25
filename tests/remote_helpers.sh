#!/bin/sh
# Sourced by the remote setup, provision and agent tests, which set
# remote_command: the command whose remote verbs run drives.
fail() { printf 'FAIL: %s\n' "$1" >&2; exit 1; }
# run EXPECTED_STATUS OUTPUT_FILE ARGS...: stdout to OUTPUT_FILE, stderr to OUTPUT_FILE.err.
run() {
    expected=$1 out=$2; shift 2
    code=0
    "${remote_command:?}" remote "$@" > "$out" 2> "$out.err" < /dev/null || code=$?
    [ "$expected" = any ] || [ "$code" -eq "$expected" ] || { cat "$out" "$out.err" >&2; fail "remote $* exited $code, expected $expected"; }
}
has() { grep -q -- "$2" "$1" || { cat "$1" >&2; [ ! -f "$1.err" ] || cat "$1.err" >&2; fail "$1 lacks $2"; }; }
lacks() { if grep -q -- "$2" "$1"; then cat "$1" >&2; fail "$1 unexpectedly has $2"; fi; }
# exact_mode PATH OCTAL: permission bits equal OCTAL exactly.
exact_mode() { [ -n "$(find "$1" -prune -perm "$2")" ]; }
state() { printf '%s/fleet/setup/%s.json' "$HYDRA_HOME" "$1"; }

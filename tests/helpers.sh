#!/bin/sh
# Common test helper functions for Hydra tests (POSIX)

test_count=0
pass_count=0
fail_count=0

assert_equal() {
    expected="$1"
    actual="$2"
    message="$3"

    test_count=$((test_count + 1))
    if [ "${expected}" = "${actual}" ]; then
        pass_count=$((pass_count + 1))
        echo "[PASS] ${message}"
    else
        fail_count=$((fail_count + 1))
        echo "[FAIL] ${message}"
        echo "  Expected: '${expected}'"
        echo "  Actual:   '${actual}'"
    fi
}

assert_success() {
    exit_code="$1"
    message="$2"

    test_count=$((test_count + 1))
    if [ "${exit_code}" -eq 0 ]; then
        pass_count=$((pass_count + 1))
        echo "[PASS] ${message}"
    else
        fail_count=$((fail_count + 1))
        echo "[FAIL] ${message}"
        echo "  Expected: success (exit code 0)"
        echo "  Actual:   failure (exit code ${exit_code})"
    fi
}

assert_failure() {
    exit_code="$1"
    message="$2"

    test_count=$((test_count + 1))
    if [ "${exit_code}" -ne 0 ]; then
        pass_count=$((pass_count + 1))
        echo "[PASS] ${message}"
    else
        fail_count=$((fail_count + 1))
        echo "[FAIL] ${message}"
        echo "  Expected: failure (non-zero exit code)"
        echo "  Actual:   success (exit code 0)"
    fi
}

# test_with NAME=value... COMMAND...: the command, which may be a function, with
# these variables in its environment and nowhere else. A plain `NAME=value
# function` leaves them set for the rest of the script in the sh of macOS. The
# command runs in a subshell, so what it assigns is lost.
test_with() (
    while case "$1" in *=*) true ;; *) false ;; esac; do
        export "${1?}"
        shift
    done
    "$@"
)

# assert_test MESSAGE EXPRESSION...: the expression is one that test accepts.
assert_test() {
    _at_message="$1"
    shift
    test "$@"
    assert_success "$?" "$_at_message"
}

# assert_contains TEXT NEEDLE MESSAGE; the needle is a fixed string.
assert_contains() {
    case "$1" in
        *"$2"*) assert_success 0 "$3" ;;
        *) assert_success 1 "$3"; printf "  Expected to contain: '%s'\n  Actual: '%s'\n" "$2" "$1" ;;
    esac
}

assert_not_contains() {
    case "$1" in
        *"$2"*) assert_success 1 "$3"; printf "  Expected not to contain: '%s'\n  Actual: '%s'\n" "$2" "$1" ;;
        *) assert_success 0 "$3" ;;
    esac
}

# The last command of a test: prints the totals and fails when a check failed.
test_summary() {
    printf '\nTests: %s, Passed: %s, Failed: %s\n' "$test_count" "$pass_count" "$fail_count"
    [ "$fail_count" -eq 0 ]
}

# Turns INT, TERM and HUP into an exit, so the EXIT trap cleans up once.
test_exit_on_signals() {
    trap 'exit 130' INT
    trap 'exit 143' TERM
    trap 'exit 129' HUP
}

# test_git_repo DIR: an empty repository with a commit identity.
test_git_repo() {
    git init -q "$1" && git -C "$1" config user.name Test && git -C "$1" config user.email test@example.invalid
}

# test_run_dir RUN: the state directory of a workflow run.
test_run_dir() {
    find "$HYDRA_HOME/state/v2/projects" -type d -path "*/workflows/runs/$1" -print | sed -n '1p'
}

# json_field JSON NAME: the first value of a member, without its quotes.
json_field() {
    printf '%s\n' "$1" | sed -n "s/.*\"$2\":\"\{0,1\}\([^\",}]*\)\"\{0,1\}[,}].*/\1/p" | sed -n '1p'
}

# assert_envelope JSON COMMAND OK MESSAGE
assert_envelope() {
    case "$1" in
        *'"schema_version":1'*'"ok":'"$3"*'"command":"'"$2"'"'*) assert_success 0 "$4" ;;
        *) assert_success 1 "$4"; echo "  Output: $1" ;;
    esac
}

# Stand-ins that note each call in <dir>/calls and run the real program, to
# count the processes a command starts. Put <dir> first on PATH.
# Usage: test_log_programs <dir> <name>...
test_log_programs() {
    _tlp_dir="$1"; shift
    mkdir -p "$_tlp_dir"; : > "$_tlp_dir/calls"
    for _tlp_name in "$@"; do
        printf '#!/bin/sh\necho %s >> "%s/calls"\nexec "%s" "$@"\n' "$_tlp_name" "$_tlp_dir" "$(command -v "$_tlp_name")" > "$_tlp_dir/$_tlp_name"
        chmod +x "$_tlp_dir/$_tlp_name"
    done
}

# Private temporary paths. A bare `mktemp -d` ignores TMPDIR on macOS; the test
# runner points TMPDIR at a per-case directory that it removes after the case,
# including after a failure.
test_mktemp_dir() {
    _tmd_base="${TMPDIR:-/tmp}"
    mktemp -d "${_tmd_base%/}/hydra-test.XXXXXX"
}

test_mktemp_file() {
    _tmf_base="${TMPDIR:-/tmp}"
    mktemp "${_tmf_base%/}/hydra-test.XXXXXX"
}

# Octal permission bits of a path (for example 600), on GNU and BSD userlands.
# GNU stat takes -c; BSD stat (macOS) rejects it and takes -f.
# Usage: test_file_mode <path>
test_file_mode() {
    stat -c %a "$1" 2>/dev/null || stat -f %Lp "$1"
}

# Poll until a command succeeds instead of sleeping for a fixed time.
# Usage: wait_for <description> <command> [args...]
# WAIT_FOR_TIMEOUT (seconds, default 30) and WAIT_FOR_INTERVAL (seconds,
# default 0.1) tune the loop. The command's last output is kept in
# WAIT_FOR_OUTPUT and printed on timeout so a failure shows what was observed.
wait_for() {
    _wf_description="$1"
    shift
    _wf_timeout="${WAIT_FOR_TIMEOUT:-30}"
    _wf_deadline=$(($(date +%s) + _wf_timeout))
    while :; do
        if WAIT_FOR_OUTPUT="$("$@" 2>&1)"; then
            return 0
        fi
        if [ "$(date +%s)" -ge "$_wf_deadline" ]; then
            printf 'wait_for: timed out after %ss waiting for %s\n' "$_wf_timeout" "$_wf_description" >&2
            printf 'wait_for: last output of [%s]:\n%s\n' "$*" "$WAIT_FOR_OUTPUT" >&2
            return 1
        fi
        sleep "${WAIT_FOR_INTERVAL:-0.1}"
    done
}

# The PID of a process that cannot be running. The PID of a child that has
# exited and been reaped is not that: with a small pid_max the kernel reuses
# it within seconds, and the process that gets it makes a lock owner look
# alive. 4194304 is above the highest PID Linux issues (pid_max is at most
# 4194304, so PIDs stop at 4194303) and above macOS's 99998, yet it is still
# the largest value `hydra pool claim --owner-pid` accepts, so every product
# path that validates a PID as digits within range reads it as a dead
# process, not as malformed input. `kill -0` on it fails with ESRCH.
# Usage: pid="$(test_dead_pid)"
test_dead_pid() {
    printf '%s\n' 4194304
}

# PIDs of processes whose arguments name a fixture path. The path travels in
# the environment so neither ps nor awk lists it in its own arguments.
test_processes_naming() {
    ps -eo pid=,args= 2>/dev/null | TEST_PROCESS_PATH="$1" awk 'index($0, ENVIRON["TEST_PROCESS_PATH"]) { print $1 }'
}

# Signal a process and its descendants, deepest first (default KILL).
test_signal_tree() (
    _tst_pid="$1"
    _tst_signal="${2:-KILL}"
    for _tst_child in $(ps -eo pid=,ppid= 2>/dev/null | awk -v parent="$_tst_pid" '$2 == parent { print $1 }'); do
        test_signal_tree "$_tst_child" "$_tst_signal"
    done
    kill "-$_tst_signal" "$_tst_pid" 2>/dev/null || true
)

# Cleanup for every exit path: stop whatever a fixture started (background
# CLI owners, exec workers, watchdogs and commands), descendants first.
test_stop_processes_naming() {
    for _tsp_pid in $(test_processes_naming "$1"); do
        test_signal_tree "$_tsp_pid" KILL
    done
}

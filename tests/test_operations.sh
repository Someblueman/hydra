#!/bin/sh
# Bounded execution, Git evidence, and provenance integration tests.

HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
test_root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
repo="$test_root/repo"
export HYDRA_HOME="$test_root/home"
export HYDRA_NONINTERACTIVE=1
export HYDRA_SKIP_AI=1

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

cleanup() {
    tmux kill-session -t operations-test 2>/dev/null || true
    tmux kill-session -t custom-profile-provenance 2>/dev/null || true
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

mkdir -p "$repo"
cd "$repo" || exit 1
test_git_repo .
printf 'base\n' > tracked.txt
git add tracked.txt
git commit -qm init

echo "Running operations integration tests..."
echo "======================================="

"$HYDRA_BIN" init --no-agent --trust >/dev/null
assert_success $? "project initializes with explicit trust"
"$HYDRA_BIN" spawn operations-test --no-agent --group release --prompt "Secret task text stays out of provenance" >/dev/null
assert_success $? "task-aware head spawns for operations"

project_id="$(sed -n '1p' .git/hydra/project-id)"
head_dir="$(find "$HYDRA_HOME/state/v2/projects/$project_id/heads" -type f -name branch -exec sh -c '[ "$(sed -n "1p" "$1")" = operations-test ] && dirname "$1"' sh {} \;)"
instance_id="$(sed -n '1p' "$head_dir/current-instance")"
worktree="$("$HYDRA_BIN" path operations-test)"
provenance_dir="$head_dir/provenance"

broadcast_output="$("$HYDRA_BIN" broadcast --pane 99.99 'printf undeliverable' 2> "$test_root/broadcast-error")"
assert_failure $? "broadcast fails when the real tmux pane rejects delivery"
assert_contains "$broadcast_output" 'Sent to 0 session(s)' "failed broadcast does not count a send"
grep -q 'Failed to send' "$test_root/broadcast-error"
assert_success $? "broadcast identifies failed delivery"
broadcast_output="$("$HYDRA_BIN" broadcast --pane 0.0 'printf delivered')"
assert_success $? "broadcast to an existing pane succeeds"
assert_contains "$broadcast_output" 'Sent to 1 session(s)' "broadcast counts confirmed sends"

if test -s "$provenance_dir/task-hash" && test "$(sed -n '1p' "$provenance_dir/task-bytes")" -gt 0; then status=0; else status=1; fi
assert_success "$status" "spawn records task hash and byte count provenance"
grep -R "Secret task text" "$provenance_dir" >/dev/null 2>&1
assert_failure $? "provenance excludes task content"
assert_equal none "$(sed -n '1p' "$head_dir/instances/$instance_id/resolved-profile")" "instance provenance records resolved profile"
provenance_json="$("$HYDRA_BIN" provenance operations-test --json)"
case "$provenance_json" in *'"schema_version":1'*'"command":"provenance"'*) assert_success 0 "provenance has a versioned JSON view" ;; *) assert_success 1 "provenance has a versioned JSON view" ;; esac

printf 'changed\n' >> "$worktree/tracked.txt"
diff_names="$("$HYDRA_BIN" diff operations-test --name-only)"
assert_equal tracked.txt "$diff_names" "diff uses the recorded base reference"
review_json="$("$HYDRA_BIN" review operations-test --json)"
case "$review_json" in *'"dirty_paths":1'*'"changed_files":1'*'"diff_check_passed":true'*) assert_success 0 "review reports Git porcelain evidence" ;; *) assert_success 1 "review reports Git porcelain evidence" ;; esac
list_git_json="$("$HYDRA_BIN" list --git --json)"
case "$list_git_json" in *'"git": {'*'"dirty_paths":1'*) assert_success 0 "list --git reports recorded-base evidence" ;; *) assert_success 1 "list --git reports recorded-base evidence" ;; esac

declared_before="$(sed -n '1p' "$head_dir/instances/$instance_id/declared-outcome" 2>/dev/null || true)"
observed_before="$(sed -n '1p' "$head_dir/instances/$instance_id/observed-status" 2>/dev/null || true)"
exec_json="$("$HYDRA_BIN" exec --branch operations-test --jobs 1 --timeout 5 --json -- printf '%s' 'exec-ok')"
assert_success $? "argv-safe out-of-band exec succeeds"
case "$exec_json" in *'"command":"exec"'*'"exit_code":0'*'"stdout":"exec-ok"'*) assert_success 0 "exec captures a versioned result" ;; *) assert_success 1 "exec captures a versioned result" ;; esac
bounded_json_file="$test_root/bounded-exec.json"
HYDRA_EXEC_MAX_BYTES=16 "$HYDRA_BIN" exec --branch operations-test --json -- sh -c \
    'awk '\''BEGIN { for (i = 0; i < 200000; i++) printf "x" }'\''; awk '\''BEGIN { for (i = 0; i < 200000; i++) printf "y" }'\'' >&2; sleep 2' \
    > "$bounded_json_file" &
bounded_pid=$!
# Check the bound once the running command has filled a capture to its 16-byte
# cap (the earlier exec wrote only 7 bytes), not after a fixed delay that may
# elapse before the command has written anything.
# shellcheck disable=SC2329,SC2317 # Invoked through wait_for.
exec_capture_started() {
    find "$HYDRA_HOME/state/v2/projects/$project_id/exec" -type f \
        \( -name stdout -o -name stderr -o -name '.stdout.full' -o -name '.stderr.full' \) \
        -size +15c -print 2>/dev/null | grep .
}
wait_for 'the bounded exec to capture output' exec_capture_started
assert_success $? "bounded exec captured output while running"
oversized_capture="$(find "$HYDRA_HOME/state/v2/projects/$project_id/exec" -type f \
    \( -name stdout -o -name stderr -o -name '.stdout.full' -o -name '.stderr.full' \) \
    -size +16c -print -quit)"
assert_equal "" "$oversized_capture" "exec capture remains bounded while the command is running"
wait "$bounded_pid"
assert_success $? "bounded exec completes without closing the command streams"
bounded_json="$(cat "$bounded_json_file")"
case "$bounded_json" in
    *'"stdout":"xxxxxxxxxxxxxxxx"'*'"stderr":"yyyyyyyyyyyyyyyy"'*) assert_success 0 "exec returns capped stdout and stderr" ;;
    *) assert_success 1 "exec returns capped stdout and stderr" ;;
esac
grep -q '"type":"exec.completed"' "$head_dir/events/events.jsonl"
assert_success $? "exec records a distinct non-steering event"
declared_after="$(sed -n '1p' "$head_dir/instances/$instance_id/declared-outcome" 2>/dev/null || true)"
observed_after="$(sed -n '1p' "$head_dir/instances/$instance_id/observed-status" 2>/dev/null || true)"
if [ "$declared_before" = "$declared_after" ] && [ "$observed_before" = "$observed_after" ]; then status=0; else status=1; fi
assert_success "$status" "exec does not mutate agent lifecycle channels"

group_json="$("$HYDRA_BIN" exec --group release --jobs 2 --timeout 5 --json -- printf '%s' group-ok)"
case "$group_json" in *'"branch":"operations-test"'*'"stdout":"group-ok"'*) assert_success 0 "exec selects a named group" ;; *) assert_success 1 "exec selects a named group" ;; esac
"$HYDRA_BIN" spawn retired-operations --headless --no-agent --group release >/dev/null || exit 1
"$HYDRA_BIN" kill retired-operations >/dev/null || exit 1
for selection in --all '--group release'; do
    # shellcheck disable=SC2086 # Fixed selection flags above, not user input.
    selected_json="$("$HYDRA_BIN" exec $selection --json -- printf active-only)"
    assert_success $? "$selection ignores retired heads"
    case "$selected_json" in
        *retired-operations*) assert_success 1 "$selection excludes retained history" ;;
        *'"stdout":"active-only"'*) assert_success 0 "$selection executes the remaining active head" ;;
        *) assert_success 1 "$selection executes the remaining active head" ;;
    esac
done
# One slow head must not hold up the ones that wait for a free job: the other
# worker does both quick ones and says so before the slow one may end.
for name in jobs-slow jobs-one jobs-two; do "$HYDRA_BIN" spawn "$name" --headless --no-agent --group jobs >/dev/null || exit 1; done
# shellcheck disable=SC2016 # The commands expand their own arguments.
"$HYDRA_BIN" exec --group jobs --jobs 2 --timeout 30 -- sh -c '
    if mkdir "$1/slow" 2>/dev/null; then until [ -e "$1/jobs-1" ] && [ -e "$1/jobs-2" ]; do sleep 0.05; done
    else mkdir "$1/jobs-1" 2>/dev/null || mkdir "$1/jobs-2"; fi' sh "$test_root" >/dev/null
assert_success $? "a free job takes the next head while another one still works"
for name in jobs-slow jobs-one jobs-two; do "$HYDRA_BIN" kill "$name" >/dev/null || exit 1; done
"$HYDRA_BIN" group operations-test verification >/dev/null
assert_success $? "public group mutation succeeds"
assert_equal verification "$(sed -n '1p' "$head_dir/group")" "group mutation updates authoritative state v2"
mutated_group_json="$("$HYDRA_BIN" exec --group verification --json -- printf '%s' regrouped)"
case "$mutated_group_json" in *'"branch":"operations-test"'*'"stdout":"regrouped"'*) assert_success 0 "exec observes a mutated authoritative group" ;; *) assert_success 1 "exec observes a mutated authoritative group" ;; esac
"$HYDRA_BIN" group operations-test --clear >/dev/null
assert_success $? "public group clear succeeds"
assert_equal - "$(sed -n '1p' "$head_dir/group")" "group clear updates authoritative state v2"

"$HYDRA_BIN" exec --branch operations-test --all -- true >/dev/null 2>&1
assert_failure $? "exec rejects ambiguous selection modes"
"$HYDRA_BIN" exec --branch operations-test --shell 'printf unsafe' >/dev/null 2>&1
assert_failure $? "shell-string exec requires explicit acknowledgement"
shell_json="$("$HYDRA_BIN" exec --branch operations-test --shell 'printf shell-ok' --allow-shell --json)"
assert_success $? "trusted acknowledged shell-string exec succeeds"
assert_contains "$shell_json" '"stdout":"shell-ok"' "shell-string output is captured"

child_pid_file="$test_root/timeout-child.pid"
"$HYDRA_BIN" exec --branch operations-test --exitcode -- true > /dev/null 2> "$test_root/unknown-option"
assert_failure $? "exec refuses an option it does not know"
grep -q "unknown option '--exitcode'" "$test_root/unknown-option"
assert_success $? "the refusal names the option"
own_option="$("$HYDRA_BIN" exec --branch operations-test echo --json)"
assert_contains "$own_option" "stdout: --json" "options after the first word are the command's own"
# As on a busy computer, looking for its processes takes longer than Hydra
# waits for them to end.
mkdir "$test_root/slow-ps"
printf '#!/bin/sh\nsleep 0.6\nexec "%s" "$@"\n' "$(command -v ps)" > "$test_root/slow-ps/ps"
chmod +x "$test_root/slow-ps/ps"
PATH="$test_root/slow-ps:$PATH" "$HYDRA_BIN" exec --branch operations-test --timeout 1 --exit-code -- sh -c 'trap "" TERM; sleep 20 & wait; sleep 20' > /dev/null 2>&1
assert_equal 124 "$?" "a command that ignores its timeout is killed"
assert_contains "$("$HYDRA_BIN" admission status --summary)" '"reserved":0,' "a killed command gives its place back"
"$HYDRA_BIN" exec --branch operations-test --exit-code -- sh -c 'exit 42' >/dev/null
assert_equal 42 "$?" "single-head exit-code mode returns the actual command status"
"$HYDRA_BIN" exec --group release --exit-code -- true >/dev/null 2>&1
assert_failure "$?" "exit-code mode rejects multiple selected heads before execution"
# shellcheck disable=SC2016 # $! and $1 are intentionally expanded by the child shell.
timeout_json="$("$HYDRA_BIN" exec --branch operations-test --timeout 1 --json -- sh -c 'sleep 20 & echo $! > "$1"; wait' sh "$child_pid_file" 2>/dev/null)"
timeout_code=$?
assert_failure "$timeout_code" "timed-out exec returns failure"
assert_contains "$timeout_json" '"exit_code":124' "timed-out exec records status 124"
child_pid="$(sed -n '1p' "$child_pid_file")"
# The descendant was terminated and then orphaned, so it stays visible to
# `kill -0` until init reaps it, which some inits do on a schedule rather than
# at once. The bound is far below the 20 seconds an unsignalled sleep would run.
# shellcheck disable=SC2016 # $1 is expanded by the polling shell.
test_with WAIT_FOR_TIMEOUT=5 wait_for 'the timed-out descendant to be gone' \
    sh -c '! kill -0 "$1" 2>/dev/null' sh "$child_pid"
assert_success $? "timeout terminates command descendants"

# A command can exit while its reparented child retains stdout and stderr.
drain_started="$(date +%s)"
# shellcheck disable=SC2016 # The child writes its own background process ID.
drain_json="$("$HYDRA_BIN" exec --branch operations-test --timeout 1 --json -- sh -c 'sleep 20 & echo $! > "$1"' sh "$child_pid_file" 2> "$test_root/drain-error")"
drain_status=$?
drain_elapsed=$(($(date +%s) - drain_started))
assert_failure "$drain_status" "inherited output timeout returns failure after the direct command exits"
if [ "$drain_elapsed" -lt 6 ]; then drain_bounded=0; else drain_bounded=1; fi
assert_success "$drain_bounded" "inherited output drain is bounded by deadline and cleanup grace"
assert_contains "$drain_json" '"exit_code":124' "incomplete output records timeout, not command success"
grep -q 'descendant termination is unconfirmed' "$test_root/drain-error"
assert_success $? "incomplete output explains retained ownership"
incomplete_file="$(find "$HYDRA_HOME/state/v2/projects/$project_id/exec" -name output-incomplete | head -1)"
if [ -n "$incomplete_file" ] && [ -s "$(dirname "$incomplete_file")/admission-unknown.json" ] && [ ! -e "$(dirname "$incomplete_file")/admission-release.json" ]; then status=0; else status=1; fi
assert_success "$status" "incomplete capture retains unknown admission instead of confirming release"
# Only this fixture knows and owns the escaped child; production must not guess.
kill "$(cat "$child_pid_file")" 2>/dev/null || true

# A terminated exec stops its workers and removes its head-selection file.
exec_tmp="$test_root/exec-tmp"
mkdir "$exec_tmp"
# shellcheck disable=SC2016 # $1 is expanded by the worker shell.
TMPDIR="$exec_tmp" "$HYDRA_BIN" exec --branch operations-test -- sh -c ': > "$1"; sleep 20' sh "$test_root/exec-started" >/dev/null 2>&1 &
exec_pid=$!
wait_for "exec to start its worker" test -f "$test_root/exec-started"
assert_success $? "terminated exec started its worker"
kill -TERM "$exec_pid" 2>/dev/null
wait "$exec_pid"
assert_equal 143 "$?" "terminated exec exits 143"
assert_equal "" "$(find "$exec_tmp" -name 'hydra-exec-selection.*' -print)" "terminated exec removes its selection file"

run_dir="$(find "$HYDRA_HOME/state/v2/projects/$project_id/exec" -type f -name stdout -print | head -1 | xargs dirname)"
output_mode="$(test_file_mode "$run_dir/stdout")"
assert_equal 600 "$output_mode" "captured exec output is private"

git -C "$worktree" restore -- tracked.txt
"$HYDRA_BIN" kill operations-test >/dev/null
assert_success $? "operations head tears down"

# A custom name from before a builtin was added must not gain automatic probes.
cat > "$test_root/custom-agent" <<'AGENT'
#!/bin/sh
if [ "${1:-}" = --version ]; then touch "$HYDRA_TEST_PROFILE_PROBE"; fi
AGENT
chmod +x "$test_root/custom-agent"
HYDRA_TEST_PROFILE_PROBE="$test_root/unexpected-version-probe"
export HYDRA_TEST_PROFILE_PROBE
"$HYDRA_BIN" agent init legacy-agy --executable "$test_root/custom-agent" >/dev/null
mv "$HYDRA_HOME/profiles/legacy-agy" "$HYDRA_HOME/profiles/agy"
HYDRA_SKIP_AI='' HYDRA_NO_SWITCH=1 "$HYDRA_BIN" spawn custom-profile-provenance --profile agy >/dev/null
assert_success $? "a previously registered custom agy profile still launches"
test ! -e "$HYDRA_TEST_PROFILE_PROBE"
assert_success $? "custom builtin-name provenance never runs an extra version probe"
"$HYDRA_BIN" provenance custom-profile-provenance --json > "$test_root/custom-provenance"
grep -q user-declared "$test_root/custom-provenance"
assert_success $? "custom builtin-name version remains user-declared"
"$HYDRA_BIN" kill custom-profile-provenance --force >/dev/null
assert_success $? "custom profile qualification head tears down"

test_summary

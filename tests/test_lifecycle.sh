#!/bin/sh
# Durable lifecycle, adapter correlation, wait, and resume integration.

test_count=0
pass_count=0
fail_count=0
HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
test_root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
repo="$test_root/repo"
export HYDRA_HOME="$test_root/home"
export HYDRA_NONINTERACTIVE=1

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/locks.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/output.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/identity.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/state_v2.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/events.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/lifecycle.sh"

cleanup() {
    tmux kill-session -t lifecycle-test 2>/dev/null || true
    rm -rf "$test_root"
}
trap cleanup EXIT HUP INT TERM

mkdir -p "$repo"
cd "$repo" || exit 1
git init -q
git config user.name Test
git config user.email test@example.com
git commit --allow-empty -qm init
mkdir -p .hydra/hooks
export HOOK_LOG="$test_root/teardown-hooks"
cat > .hydra/hooks/pre-teardown <<'EOF'
#!/bin/sh
printf 'pre %s %s\n' "$HYDRA_BRANCH" "$HYDRA_INSTANCE_ID" >> "$HOOK_LOG"
EOF
cat > .hydra/hooks/post-teardown <<'EOF'
#!/bin/sh
printf 'post %s %s\n' "$HYDRA_BRANCH" "$HYDRA_INSTANCE_ID" >> "$HOOK_LOG"
EOF

echo "Running lifecycle integration tests..."
echo "======================================"

"$HYDRA_BIN" init --no-agent --trust >/dev/null
assert_success $? "project initializes"
"$HYDRA_BIN" spawn lifecycle-test --no-agent --prompt "Finish safely" >/dev/null
assert_success $? "task-aware head spawns"

project_id="$(sed -n '1p' .git/hydra/project-id)"
head_dir="$(find "$HYDRA_HOME/state/v2/projects/$project_id/heads" -type f -name branch -exec sh -c '[ "$(sed -n "1p" "$1")" = lifecycle-test ] && dirname "$1"' sh {} \;)"
old_instance="$(sed -n '1p' "$head_dir/current-instance")"
observed_before="$(sed -n '1p' "$head_dir/instances/$old_instance/observed-status")"
printf '%s\n' 'not-json' | "$HYDRA_BIN" adapter ingest lifecycle-test >/dev/null 2>&1
assert_failure $? "malformed adapter input is rejected"
printf '{"schema_version":2,"instance_id":"%s","kind":"observed","status":"idle"}\n' "$old_instance" | \
    "$HYDRA_BIN" adapter ingest lifecycle-test >/dev/null 2>&1
assert_failure $? "adapter schema version skew is rejected"
assert_equal "$observed_before" "$(sed -n '1p' "$head_dir/instances/$old_instance/observed-status")" "missed or rejected adapter events leave deterministic fallback state"
lifecycle_json="$("$HYDRA_BIN" lifecycle lifecycle-test --json)"
printf '%s' "$lifecycle_json" | grep -q '^{' && printf '%s' "$lifecycle_json" | grep -q '"schema_version":1'
assert_success $? "lifecycle emits the versioned JSON envelope"
assert_equal "$old_instance" "$(printf '%s' "$lifecycle_json" | sed -n 's/.*"instance_id":"\([^"]*\)".*/\1/p')" "lifecycle reports current instance"

printf '{"schema_version":1,"instance_id":"%s","kind":"observed","status":"idle"}\n' "$old_instance" | \
    "$HYDRA_BIN" adapter ingest lifecycle-test >/dev/null
assert_success $? "canonical adapter observation is accepted"
assert_equal idle "$(sed -n '1p' "$head_dir/instances/$old_instance/observed-status")" "adapter updates observed status"

"$HYDRA_BIN" send --type handoff --delivery safe-point lifecycle-test "Implementation ready for declared outcome" >/dev/null
assert_success $? "typed handoff is queued without pane injection"
receipts_json="$("$HYDRA_BIN" recv --receipts lifecycle-test --json)"
case "$receipts_json" in *'"command":"receipts"'*'"status":"queued"'*) assert_success 0 "handoff receipt is correlated to the active instance" ;; *) assert_success 1 "handoff receipt is correlated to the active instance" ;; esac

"$HYDRA_BIN" notify enable lifecycle.declared --sink terminal --interval 60 >/dev/null
assert_success $? "local lifecycle notification is configured"
notify_output="$("$HYDRA_BIN" outcome lifecycle-test "done" --actor agent --summary "tests passed" 2>&1)"
assert_success $? "current instance declares an outcome"
case "$notify_output" in *'[notify]'*) assert_success 0 "named lifecycle event reaches the local sink" ;; *) assert_success 1 "named lifecycle event reaches the local sink" ;; esac
try_lock "state_${project_id}" "test outcome contention"
HYDRA_LOCK_RETRIES=1 "$HYDRA_BIN" outcome lifecycle-test failed --actor agent >/dev/null 2>&1
assert_failure $? "explicit short outcome contention policy remains fail closed"
release_lock "state_${project_id}"
assert_equal "done" "$(sed -n '1p' "$head_dir/instances/$old_instance/declared-outcome")" "refused outcome preserves the recorded declaration"
notify_repeat="$("$HYDRA_BIN" outcome lifecycle-test "done" --actor agent 2>&1)"
case "$notify_repeat" in *'[notify]'*) assert_success 1 "notification sink is rate limited" ;; *) assert_success 0 "notification sink is rate limited" ;; esac
"$HYDRA_BIN" wait lifecycle-test --for outcome=done --timeout 1 >/dev/null
assert_success $? "durable wait observes declared outcome"

tmux send-keys -t lifecycle-test:0.0 'echo API_TOKEN=supersecret' Enter
# shellcheck disable=SC2329,SC2317 # Invoked through wait_for.
pane_echoed_secret() {
    tmux capture-pane -p -t lifecycle-test:0.0 | grep -x 'API_TOKEN=supersecret'
}
wait_for 'the pane to print the secret before teardown' pane_echoed_secret
assert_success $? "pane output reached the terminal before teardown"
"$HYDRA_BIN" kill lifecycle-test --transcript redacted >/dev/null
assert_success $? "head tears down"
transcript="$head_dir/transcripts/$old_instance.txt"
test -f "$transcript" && grep -q 'API_TOKEN=\[REDACTED\]' "$transcript" && ! grep -q supersecret "$transcript"
assert_success $? "opt-in transcript is bounded and redacted"
transcript_mode="$(test_file_mode "$transcript")"
assert_equal 600 "$transcript_mode" "transcript permissions are private"
grep -q "pre lifecycle-test $old_instance" "$HOOK_LOG" && grep -q "post lifecycle-test $old_instance" "$HOOK_LOG"
assert_success $? "trusted pre/post teardown hooks receive instance identity"
wait_json_file="$test_root/wait-instance-change.json"
wait_code_file="$test_root/wait-instance-change.code"
(
    "$HYDRA_BIN" wait lifecycle-test --for observed=idle --timeout 10 --json > "$wait_json_file" 2>/dev/null
    printf '%s\n' "$?" > "$wait_code_file"
) &
wait_pid=$!
# The waiter records the current instance before its first poll sleep; resume
# only once it is sleeping, so it is guaranteed to observe the replacement.
# shellcheck disable=SC2329,SC2317 # Invoked through wait_for.
waiter_is_polling() {
    ps -eo pid=,ppid=,comm= | awk -v root="$wait_pid" '
        { parent[$1] = $2; name[$1] = $3 }
        END {
            for (pid in name) {
                if (name[pid] !~ /(^|\/)sleep$/) continue
                for (p = parent[pid]; p != "" && p > 1; p = parent[p]) if (p == root) exit 0
            }
            exit 1
        }'
}
wait_for 'the instance-change waiter to start polling' waiter_is_polling
assert_success $? "instance-change waiter started before resume"
"$HYDRA_BIN" resume lifecycle-test >/dev/null
assert_success $? "head resumes from durable metadata"
wait "$wait_pid"
assert_equal 3 "$(sed -n '1p' "$wait_code_file")" "JSON wait detects current-instance replacement"
case "$(sed -n '1p' "$wait_json_file")" in
    *'"schema_version":1'*'"ok":false'*'"code":"instance_changed"'*) assert_success 0 "instance-change wait failure uses JSON v1" ;;
    *) assert_success 1 "instance-change wait failure uses JSON v1" ;;
esac
new_instance="$(sed -n '1p' "$head_dir/current-instance")"
if [ "$new_instance" != "$old_instance" ]; then
    assert_success 0 "resume creates a new instance"
else
    assert_success 1 "resume creates a new instance"
fi
assert_equal "$new_instance" "$(sed -n '1p' "$head_dir/instances/$old_instance/superseded-by")" "old instance retains successor history"

printf '{"schema_version":1,"instance_id":"%s","kind":"outcome","status":"done"}\n' "$old_instance" | \
    "$HYDRA_BIN" adapter ingest lifecycle-test >/dev/null 2>&1
assert_failure $? "stale prior-instance adapter event is rejected"
"$HYDRA_BIN" wait lifecycle-test --for outcome=done --timeout 0 >/dev/null 2>&1
assert_equal 2 "$?" "prior outcome cannot satisfy the resumed instance"

event_file="$head_dir/events/events.jsonl"
grep -q '"type":"lifecycle.resumed"' "$event_file"
assert_success $? "resume is present in event history"
grep -q "\"instance_id\":\"$old_instance\"" "$event_file" && grep -q "\"instance_id\":\"$new_instance\"" "$event_file"
assert_success $? "event history correlates both instances"

hook_lines_before="$(wc -l < "$HOOK_LOG" | tr -d ' ')"
printf '%s\n' '# changed after trust' >> .hydra/hooks/pre-teardown
teardown_output="$("$HYDRA_BIN" kill lifecycle-test 2>&1)"
assert_success $? "resumed head tears down"
case "$teardown_output" in *"skipped untrusted repository hook"*) assert_success 0 "changed hook content invalidates trust" ;; *) assert_success 1 "changed hook content invalidates trust" ;; esac
assert_equal "$hook_lines_before" "$(wc -l < "$HOOK_LOG" | tr -d ' ')" "untrusted teardown hooks do not execute"
if [ ! -f "$head_dir/transcripts/$new_instance.txt" ]; then
    assert_success 0 "default teardown persists no transcript"
else
    assert_success 1 "default teardown persists no transcript"
fi

stable_instance="$(sed -n '1p' "$head_dir/current-instance")"
stable_ended="$(sed -n '1p' "$head_dir/instances/$stable_instance/ended-at" 2>/dev/null || true)"
try_lock "state_${project_id}" "test resume state failure"
HYDRA_LOCK_RETRIES=1 "$HYDRA_BIN" resume lifecycle-test >/dev/null 2>&1
assert_failure $? "resume fails when durable state cannot commit"
release_lock "state_${project_id}"
assert_equal "$stable_instance" "$(sed -n '1p' "$head_dir/current-instance")" "failed resume restores the prior current instance"
assert_equal "$stable_ended" "$(sed -n '1p' "$head_dir/instances/$stable_instance/ended-at" 2>/dev/null || true)" "failed resume restores prior lifecycle metadata"
if [ ! -f "$head_dir/instances/$stable_instance/superseded-by" ] && ! tmux has-session -t lifecycle-test 2>/dev/null; then
    assert_success 0 "failed resume leaves no ghost successor or session"
else
    assert_success 1 "failed resume leaves no ghost successor or session"
fi

replacement_instance=instance_aaaaaaaaaaaaaaaa
race_observed="$(
    cp -R "$head_dir/instances/$stable_instance" "$head_dir/instances/$replacement_instance"
    state_v2_write_scalar "$head_dir/instances/$replacement_instance/instance-id" "$replacement_instance"
    race_hook=0
    # shellcheck disable=SC2317,SC2329
    acquire_lock() {
        if [ "$race_hook" -eq 0 ]; then
            state_v2_write_scalar "$head_dir/current-instance" "$replacement_instance"
            race_hook=1
        fi
        return 0
    }
    # shellcheck disable=SC2317,SC2329
    release_lock() { :; }
    lifecycle_set_observed lifecycle-test idle race exact >/dev/null
    sed -n '1p' "$head_dir/instances/$replacement_instance/observed-status"
)"
assert_equal idle "$race_observed" "observation resolves the current instance after taking the state lock"

replacement_resume=instance_bbbbbbbbbbbbbbbb
race_previous="$(
    cp -R "$head_dir/instances/$stable_instance" "$head_dir/instances/$replacement_resume"
    state_v2_write_scalar "$head_dir/instances/$replacement_resume/instance-id" "$replacement_resume"
    state_v2_write_scalar "$head_dir/current-instance" "$stable_instance"
    race_hook=0
    # shellcheck disable=SC2317,SC2329
    acquire_lock() {
        if [ "$race_hook" -eq 0 ]; then
            state_v2_write_scalar "$head_dir/current-instance" "$replacement_resume"
            race_hook=1
        fi
        return 0
    }
    # shellcheck disable=SC2317,SC2329
    release_lock() { :; }
    lifecycle_new_instance lifecycle-test race-session '' resume >/dev/null
    printf '%s\n' "$LIFECYCLE_PREVIOUS_INSTANCE"
)"
assert_equal "$replacement_resume" "$race_previous" "resume resolves the previous instance after taking the state lock"

# lifecycle_snapshot (one list or status row) loads the head once and takes
# an interactive head's liveness from a loaded tmux snapshot by exact name.
state_v2_create_head "$project_id" snap-zed zed - - 100 - - "$repo" >/dev/null
tmux_calls="$test_root/tmux-calls"
mkdir -p "$test_root/bin"
printf '#!/bin/sh\nprintf "%%s\\n" "$*" >> "%s"\nexit 1\n' "$tmux_calls" > "$test_root/bin/tmux"
chmod +x "$test_root/bin/tmux"
saved_path="$PATH"
PATH="$test_root/bin:$PATH"
head_loads=0
# shellcheck disable=SC2034,SC2317,SC2329
hydra_load_project_id() {
    head_loads=$((head_loads + 1))
    HYDRA_LOADED_PROJECT_ID="$project_id"
}
: > "$tmux_calls"
_TMUX_SNAPSHOT_LOADED=1
_TMUX_SNAPSHOT_SESSIONS="zed-two
zed_1"
lifecycle_snapshot snap-zed
assert_equal "stopped:1" "$LIFECYCLE_SNAPSHOT_LIVENESS:$head_loads" \
    "a row loads its head once, and a session its name is only a prefix of is not its session"
_TMUX_SNAPSHOT_SESSIONS="zed-two
zed"
lifecycle_snapshot snap-zed
assert_equal "live:0" "$LIFECYCLE_SNAPSHOT_LIVENESS:$(wc -l < "$tmux_calls" | tr -d ' ')" \
    "a loaded tmux snapshot answers a row's liveness without asking tmux"
assert_equal stopped "$(lifecycle_liveness snap-zed)" "lifecycle_liveness asks tmux even when a snapshot is loaded"
assert_equal "has-session -t =zed:" "$(cat "$tmux_calls")" "the live probe names the session exactly"
_TMUX_SNAPSHOT_LOADED=""
: > "$tmux_calls"
lifecycle_snapshot snap-zed
assert_equal "stopped:has-session -t =zed:" "$LIFECYCLE_SNAPSHOT_LIVENESS:$(cat "$tmux_calls")" \
    "without a snapshot a row asks tmux, by exact name"
PATH="$saved_path"

# regenerate restores a head whose session is gone. A repository and a home of
# its own: the heads above are left in states regenerate reports as failures.
git init -q "$test_root/regenerate"
cd "$test_root/regenerate" || exit 1
git -c user.name=Test -c user.email=test@example.com commit --allow-empty -qm init
export HYDRA_HOME="$test_root/regenerate-home"
"$HYDRA_BIN" init --no-agent --trust >/dev/null
"$HYDRA_BIN" spawn regenerate-test --no-agent >/dev/null
tmux kill-session -t '=regenerate-test'
"$HYDRA_BIN" regenerate > "$test_root/regenerate.out" 2>&1
assert_success $? "regenerate restores a dead head"
grep -q 'Created: 1' "$test_root/regenerate.out"
assert_success $? "regenerate counts the restored head"
tmux has-session -t '=regenerate-test' 2>/dev/null
assert_success $? "the regenerated head has a session again"
"$HYDRA_BIN" kill regenerate-test --force >/dev/null 2>&1

echo "======================================"
echo "Test Results:"
echo "Total:  $test_count"
echo "Passed: $pass_count"
echo "Failed: $fail_count"
[ "$fail_count" -eq 0 ]

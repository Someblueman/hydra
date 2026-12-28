#!/bin/sh
# Durable lifecycle, adapter correlation, wait, and resume integration.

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
. "$(dirname "$0")/../lib/tmux.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/output.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/identity.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/state_v2.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/events.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/cmd_fleet.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/../lib/lifecycle.sh"

cleanup() {
    tmux kill-session -t lifecycle-test 2>/dev/null || true
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

mkdir -p "$repo"
cd "$repo" || exit 1
test_git_repo .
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
assert_contains "$notify_output" '[notify]' "named lifecycle event reaches the local sink"
try_lock "state_${project_id}" "test outcome contention"
HYDRA_LOCK_RETRIES=1 "$HYDRA_BIN" outcome lifecycle-test failed --actor agent >/dev/null 2>&1
assert_failure $? "explicit short outcome contention policy remains fail closed"
release_lock "state_${project_id}"
assert_equal "done" "$(sed -n '1p' "$head_dir/instances/$old_instance/declared-outcome")" "refused outcome preserves the recorded declaration"
notify_repeat="$("$HYDRA_BIN" outcome lifecycle-test "done" --actor agent 2>&1)"
assert_not_contains "$notify_repeat" '[notify]' "notification sink is rate limited"
assert_contains "$("$HYDRA_BIN" wait lifecycle-test --for never --json)" '"code":"invalid_input"' "a condition that does not exist is refused at once"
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
# The waiter asks Git and records the current instance before its first pause.
# Resume only once it sleeps without a child, so that it is certain to see the
# replacement.
# shellcheck disable=SC2329,SC2317 # Invoked through wait_for.
waiter_is_polling() {
    ps -eo pid=,ppid=,stat=,comm= | awk -v root="$wait_pid" '
        { parent[$1] = $2; state[$1] = $3; name[$1] = $4; busy[$2] = 1 }
        END {
            for (pid in name) {
                if (name[pid] !~ /(^|\/)hydra-fleet$/ || state[pid] !~ /^S/ || busy[pid]) continue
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
assert_test "resume creates a new instance" "$new_instance" != "$old_instance"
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
assert_contains "$teardown_output" "skipped untrusted repository hook" "changed hook content invalidates trust"
assert_equal "$hook_lines_before" "$(wc -l < "$HOOK_LOG" | tr -d ' ')" "untrusted teardown hooks do not execute"
assert_test "default teardown persists no transcript" ! -f "$head_dir/transcripts/$new_instance.txt"

stable_instance="$(sed -n '1p' "$head_dir/current-instance")"
stable_ended="$(sed -n '1p' "$head_dir/instances/$stable_instance/ended-at" 2>/dev/null || true)"
try_lock "state_${project_id}" "test resume state failure"
HYDRA_LOCK_RETRIES=1 "$HYDRA_BIN" resume lifecycle-test >/dev/null 2>&1
assert_failure $? "resume fails when durable state cannot commit"
release_lock "state_${project_id}"
assert_equal "$stable_instance" "$(sed -n '1p' "$head_dir/current-instance")" "failed resume restores the prior current instance"
assert_equal "$stable_ended" "$(sed -n '1p' "$head_dir/instances/$stable_instance/ended-at" 2>/dev/null || true)" "failed resume restores prior lifecycle metadata"
[ ! -f "$head_dir/instances/$stable_instance/superseded-by" ] && ! tmux has-session -t lifecycle-test 2>/dev/null
assert_success $? "failed resume leaves no ghost successor or session"

replacement_instance=instance_aaaaaaaaaaaaaaaa
cp -R "$head_dir/instances/$stable_instance" "$head_dir/instances/$replacement_instance"
state_v2_write_scalar "$head_dir/instances/$replacement_instance/instance-id" "$replacement_instance"
try_lock "state_${project_id}" "test a replaced instance"
HYDRA_LOCK_RETRIES=200 lifecycle_set_observed lifecycle-test idle race exact >/dev/null &
observer=$!
sleep 0.5
state_v2_write_scalar "$head_dir/current-instance" "$replacement_instance"
release_lock "state_${project_id}"
wait "$observer"
race_observed="$(sed -n '1p' "$head_dir/instances/$replacement_instance/observed-status")"
assert_equal idle "$race_observed" "observation resolves the current instance after taking the state lock"

# A live probe names the session exactly: a longer name is not its session.
state_v2_create_head "$project_id" snap-zed zed - - 100 - - "$repo" >/dev/null
tmux_calls="$test_root/tmux-calls"
mkdir -p "$test_root/bin"
printf '#!/bin/sh\nprintf "%%s\\n" "$*" >> "%s"\nexit 1\n' "$tmux_calls" > "$test_root/bin/tmux"
chmod +x "$test_root/bin/tmux"
saved_path="$PATH"
PATH="$test_root/bin:$PATH"
assert_equal stopped "$(lifecycle_liveness snap-zed)" "a head whose session tmux does not have is stopped"
assert_equal "has-session -t =zed:" "$(cat "$tmux_calls")" "the live probe names the session exactly"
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

# A resume that cannot open its terminal leaves the head as it was; the next one
# goes on with the agent's last conversation.
real_tmux="$(command -v tmux)"
mkdir -p "$test_root/failing"
# shellcheck disable=SC2016
printf '#!/bin/sh\ncase "$1" in new-session) echo "no room" >&2; exit 1 ;; esac\nexec "%s" "$@"\n' "$real_tmux" > "$test_root/failing/tmux"
# shellcheck disable=SC2016
printf '#!/bin/sh\n[ "$1" != --version ] || { echo codex 1.0.0; exit 0; }\nexec sleep 60\n' > "$test_root/failing/codex"
chmod +x "$test_root/failing/tmux" "$test_root/failing/codex"
"$HYDRA_BIN" spawn resumed --no-agent >/dev/null 2>&1
resumed_dir="$(dirname "$(grep -lx resumed "$HYDRA_HOME"/state/v2/projects/*/heads/*/branch)")"
printf 'codex\n' > "$resumed_dir/profile"
tmux kill-session -t '=resumed'
resumed_before="$(cat "$resumed_dir/current-instance" "$resumed_dir/session" "$resumed_dir/desired-state"; ls "$resumed_dir/instances" "$resumed_dir"/instances/*)"
output="$(PATH="$test_root/failing:$PATH" "$HYDRA_BIN" resume resumed 2>&1)"
assert_failure $? "a resume without a terminal fails"
assert_contains "$output" "no room" "it says what tmux said"
assert_equal "$resumed_before" "$(cat "$resumed_dir/current-instance" "$resumed_dir/session" "$resumed_dir/desired-state"; ls "$resumed_dir/instances" "$resumed_dir"/instances/*)" \
    "a resume that failed leaves the previous instance"
rm "$test_root/failing/tmux"
output="$(PATH="$test_root/failing:$PATH" "$HYDRA_BIN" resume resumed 2>&1)"
assert_success $? "the head can be resumed after that"
assert_contains "$(cat "$resumed_dir/instances/$(cat "$resumed_dir/current-instance")/launcher")" "'$test_root/failing/codex' resume --last" \
    "the agent goes on with its last conversation"
output="$("$HYDRA_BIN" resume resumed 2>&1)"
assert_failure $? "a live head is not resumed"
"$HYDRA_BIN" kill regenerate-test --force >/dev/null 2>&1
"$HYDRA_BIN" kill resumed --force >/dev/null 2>&1

test_summary

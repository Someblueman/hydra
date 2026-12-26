#!/bin/sh
# Tests for enhanced group workflows and cross-session messaging
# POSIX-compliant test framework
# shellcheck disable=SC1091

set -eu

. "$(dirname "$0")/helpers.sh"

# Setup test environment
setup_test_env() {
    TEST_HOME="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
    export TEST_HOME
    export HYDRA_HOME="$TEST_HOME/.hydra"
    export HYDRA_STATE_V2_ROOT="$HYDRA_HOME/state/v2"
    mkdir -p "$HYDRA_HOME"

    # Source required libraries
    SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
    . "$SCRIPT_DIR/../lib/locks.sh"
    . "$SCRIPT_DIR/../lib/output.sh"
    . "$SCRIPT_DIR/../lib/identity.sh"
    . "$SCRIPT_DIR/../lib/state_v2.sh"
    . "$SCRIPT_DIR/../lib/state.sh"
    . "$SCRIPT_DIR/../lib/messages.sh"
    TEST_PROJECT_ID=project_0123456789abcdefabcd
    # shellcheck disable=SC2317,SC2329
    hydra_get_project_id() { printf '%s\n' "$TEST_PROJECT_ID"; }
    # The libraries resolve the project through this loader.
    # shellcheck disable=SC2034,SC2317,SC2329
    hydra_load_project_id() { HYDRA_LOADED_PROJECT_ID="$TEST_PROJECT_ID"; }
    for branch in feature-a feature/test-branch test-branch target-branch recv-test \
        sender-name-test peek-test count-test empty-test target; do
        state_v2_create_head "$TEST_PROJECT_ID" "$branch" "$(printf '%s' "$branch" | tr / _)" - - 100 - - "$TEST_HOME/repo" >/dev/null
    done
}

cleanup_test_env() {
    rm -rf "$TEST_HOME" 2>/dev/null || true
}

# =============================================================================
# Message Queue Tests
# =============================================================================

test_get_message_dir() {
    echo "Testing get_message_dir..."
    setup_test_env

    result="$(get_message_dir "feature-a")"
    feature_head="$(state_v2_find_head_by_branch "$TEST_PROJECT_ID" feature-a)"
    expected="$HYDRA_STATE_V2_ROOT/projects/$TEST_PROJECT_ID/heads/$feature_head/messages"
    assert_equal "$expected" "$result" "get_message_dir returns correct path"

    # Branch labels resolve through their opaque durable head identity.
    result="$(get_message_dir "feature/test-branch")"
    slash_head="$(state_v2_find_head_by_branch "$TEST_PROJECT_ID" feature/test-branch)"
    expected="$HYDRA_STATE_V2_ROOT/projects/$TEST_PROJECT_ID/heads/$slash_head/messages"
    assert_equal "$expected" "$result" "get_message_dir resolves opaque head identity"

    # Test empty branch
    get_message_dir "" 2>/dev/null && result=0 || result=1
    assert_failure "$result" "get_message_dir fails with empty branch"

    cleanup_test_env
}

test_ensure_message_dir() {
    echo "Testing ensure_message_dir..."
    setup_test_env

    ensure_message_dir "test-branch"
    result=$?
    assert_success "$result" "ensure_message_dir succeeds"

    msg_dir="$(get_message_dir "test-branch")"
    if [ -d "$msg_dir/queue" ] && [ -d "$msg_dir/archive" ]; then
        result=0
    else
        result=1
    fi
    assert_success "$result" "Message directories created"

    cleanup_test_env
}

test_send_message() {
    echo "Testing send_message..."
    setup_test_env

    # Send a message
    send_message "target-branch" "Hello world" "sender-branch"
    result=$?
    assert_success "$result" "send_message succeeds"

    # Verify message file exists
    msg_dir="$(get_message_dir "target-branch")"
    msg_count=0
    for f in "$msg_dir/queue"/*; do
        [ -f "$f" ] && msg_count=$((msg_count + 1))
    done
    assert_equal "1" "$msg_count" "One message in queue"

    # Verify message content
    msg_file=""
    for f in "$msg_dir/queue"/*; do
        [ -f "$f" ] && msg_file="$f" && break
    done
    content=$(cat "$msg_file")
    assert_equal "Hello world" "$content" "Message content matches"

    # Test empty parameters
    send_message "" "message" 2>/dev/null && result=0 || result=1
    assert_failure "$result" "send_message fails with empty target"

    send_message "branch" "" 2>/dev/null && result=0 || result=1
    assert_failure "$result" "send_message fails with empty message"

    cleanup_test_env
}

# A sender that was killed while it held a head's message lock must not block
# every later send to that head: the lock then names a dead process on this
# host, and the next sender takes it over. A lock whose owner is alive, is on
# another host, or is not recorded stays held.
test_send_message_lock_owner() {
    echo "Testing send_message with a message lock left behind..."
    setup_test_env
    lock_load_host_name
    lock_path="$HYDRA_HOME/locks/$(get_message_lock target-branch).lock"
    msg_dir="$(get_message_dir target-branch)"
    # Usage: plant_message_lock <pid|''> <host|''>
    plant_message_lock() {
        mkdir -p "$lock_path"
        : > "$lock_path/.claim"
        [ -z "$1" ] || printf '%s\n' "$1" > "$lock_path/pid"
        [ -z "$2" ] || printf '%s\n' "$2" > "$lock_path/host"
        printf 'message append\n' > "$lock_path/operation"
    }
    queued_messages() {
        _qm_count=0
        for _qm_file in "$msg_dir/queue"/*; do
            [ ! -f "$_qm_file" ] || _qm_count=$((_qm_count + 1))
        done
        printf '%s\n' "$_qm_count"
    }

    # No process can have PID 99999999: it is above every system's limit, so
    # this owner is dead whatever else runs on the machine.
    plant_message_lock 99999999 "$_LOCK_HOST_NAME"
    message_id="$(send_message target-branch "after a dead sender" sender-branch 2>/dev/null)" && result=0 || result=1
    assert_success "$result" "send_message takes over the lock of a sender that died on this host"
    assert_equal "after a dead sender" "$(cat "$msg_dir/queue/$message_id" 2>/dev/null || true)" "the message is queued"
    [ ! -e "$lock_path" ] && result=0 || result=1
    assert_success "$result" "the lock taken over is released"
    leftovers=""
    for entry in "$lock_path".*; do
        [ ! -e "$entry" ] || leftovers="$leftovers ${entry##*/}"
    done
    assert_equal "" "$leftovers" "taking the lock over leaves nothing beside it"

    # Read by acquire_lock: two tries are enough to see a lock stay held.
    # shellcheck disable=SC2034
    HYDRA_LOCK_RETRIES=2
    plant_message_lock "$$" "$_LOCK_HOST_NAME"
    send_message target-branch "while a sender is alive" sender-branch >/dev/null 2>&1 && result=0 || result=1
    assert_failure "$result" "send_message does not break the lock of a live process"
    assert_equal "$$" "$(sed -n '1p' "$lock_path/pid" 2>/dev/null || true)" "the live owner's lock is untouched"
    rm -rf "$lock_path"

    plant_message_lock 99999999 "another-host.invalid"
    send_message target-branch "while another host sends" sender-branch >/dev/null 2>&1 && result=0 || result=1
    assert_failure "$result" "send_message does not break a lock owned on another host"
    assert_equal "another-host.invalid" "$(sed -n '1p' "$lock_path/host" 2>/dev/null || true)" "the other host's lock is untouched"
    rm -rf "$lock_path"

    plant_message_lock "" ""
    send_message target-branch "while the owner is unknown" sender-branch >/dev/null 2>&1 && result=0 || result=1
    assert_failure "$result" "send_message does not break a lock without an owner record"
    [ -d "$lock_path" ] && result=0 || result=1
    assert_success "$result" "the lock without an owner record is untouched"
    rm -rf "$lock_path"
    unset HYDRA_LOCK_RETRIES
    assert_equal 1 "$(queued_messages)" "only the send that held the lock queued a message"

    cleanup_test_env
}

test_recv_messages() {
    echo "Testing recv_messages..."
    setup_test_env

    # Setup: create test messages
    ensure_message_dir "recv-test"
    msg_dir="$(get_message_dir "recv-test")"
    echo "Message 1" > "$msg_dir/queue/1735344000_sender1_123"
    echo "Message 2" > "$msg_dir/queue/1735344001_sender2_456"

    # Test receiving messages
    output=$(recv_messages "recv-test")
    result=$?
    assert_success "$result" "recv_messages succeeds"
    assert_contains "$output" "FROM sender1: Message 1" "First message received"
    assert_contains "$output" "FROM sender2: Message 2" "Second message received"

    ensure_message_dir "sender-name-test"
    msg_dir="$(get_message_dir "sender-name-test")"
    echo "Underscore sender" > "$msg_dir/queue/1735344002_sender_with_under_789"
    output=$(recv_messages "sender-name-test")
    assert_contains "$output" "FROM sender_with_under: Underscore sender" "Sender underscores are preserved"

    # Messages should be removed (not peek mode)
    msg_count=0
    for f in "$msg_dir/queue"/*; do
        [ -f "$f" ] && msg_count=$((msg_count + 1))
    done
    assert_equal "0" "$msg_count" "Messages removed after recv"

    # Test peek mode
    ensure_message_dir "peek-test"
    msg_dir="$(get_message_dir "peek-test")"
    echo "Peek message" > "$msg_dir/queue/1735344000_sender_789"

    recv_messages "peek-test" --peek >/dev/null
    msg_count=0
    for f in "$msg_dir/queue"/*; do
        [ -f "$f" ] && msg_count=$((msg_count + 1))
    done
    assert_equal "1" "$msg_count" "Messages remain in peek mode"

    cleanup_test_env
}

test_typed_message_receipts() {
    echo "Testing typed safe-point messages and receipts..."
    setup_test_env

    message_id="$(send_message target "Pause after the current edit" sender steer safe-point)"
    assert_success $? "typed safe-point message queues"
    msg_dir="$(get_message_dir target)"
    assert_contains "$(cat "$msg_dir/metadata/$message_id")" "type=steer" "message metadata records type"
    assert_contains "$(cat "$msg_dir/metadata/$message_id")" "delivery=safe-point" "message metadata records safe-point delivery"
    assert_contains "$(cat "$msg_dir/receipts/$message_id")" "status=queued" "queued receipt is durable"

    output="$(recv_messages target)"
    assert_contains "$output" "[steer/safe-point]" "safe-point message is delivered only through inbox receive"
    assert_contains "$(cat "$msg_dir/receipts/$message_id")" "status=delivered" "receive writes a delivery receipt"

    cleanup_test_env
}

test_recv_json() {
    echo "Testing recv --json..."
    setup_test_env
    # shellcheck disable=SC1091
    . "$SCRIPT_DIR/../lib/cmd_messages.sh"
    # shellcheck disable=SC2317,SC2329
    get_current_session() { echo target; }

    first="$(send_message target 'Say "hi"' sender steer safe-point)"
    msg_dir="$(get_message_dir target)"
    printf 'Plain note\n' > "$msg_dir/queue/9999999998_old_sender_1"
    # Written for an instance that has since been replaced.
    printf 'Too late\n' > "$msg_dir/queue/9999999999_sender_2"
    printf 'type=note\ndelivery=inbox\ntarget_instance=instance_gone\n' > "$msg_dir/metadata/9999999999_sender_2"
    instance="$(message_current_instance target)"
    expected="$(printf '{"schema_version":1,"ok":true,"command":"recv","data":{"branch":"target","messages":[{"message_id":"%s","from": "sender", "timestamp": %s, "type":"steer","delivery":"safe-point","target_instance":"%s","message": "Say \\"hi\\""},{"message_id":"9999999998_old_sender_1","from": "old_sender", "timestamp": 9999999998, "type":"note","delivery":"inbox","target_instance":null,"message": "Plain note"}]}}' \
        "$first" "${first%%_*}" "$instance")"

    output="$(cmd_recv --peek --json)"
    assert_equal "$expected" "$output" "recv --peek --json prints every current message"
    assert_test "peeking keeps the message for a replaced instance queued" -f "$msg_dir/queue/9999999999_sender_2"

    output="$(cmd_recv --json)"
    assert_equal "$expected" "$output" "recv --json prints the same messages"
    assert_equal "" "$(ls "$msg_dir/queue")" "recv --json empties the queue"
    assert_contains "$(cat "$msg_dir/receipts/$first")" "status=delivered" "recv --json writes a delivery receipt"
    assert_contains "$(cat "$msg_dir/receipts/9999999999_sender_2")" "status=stale" "recv --json marks a message for a replaced instance stale"
    assert_test "a stale message is archived" -f "$msg_dir/archive/9999999999_sender_2"
    assert_equal '{"schema_version":1,"ok":true,"command":"recv","data":{"branch":"target","messages":[]}}' \
        "$(cmd_recv --json)" "recv --json prints an empty list for an empty queue"

    cleanup_test_env
}

# =============================================================================
# Group Workflow Tests (CLI validation only - no tmux required)
# =============================================================================

test_group_create_validation() {
    echo "Testing group create validation..."
    HYDRA_BIN="$(cd "$(dirname "$0")" && pwd)/../bin/hydra"

    # Test missing arguments
    status=0; output="$("$HYDRA_BIN" group create 2>&1)" || status=$?
    assert_failure "$status" "group create fails without arguments with a failing status"
    assert_contains "$output" "Error" "group create fails without arguments"

    # Test invalid group name
    status=0; output="$("$HYDRA_BIN" group create 'bad@name!' branch1 2>&1)" || status=$?
    assert_failure "$status" "group create rejects invalid name with a failing status"
    assert_contains "$output" "Invalid group name" "group create rejects invalid name"
}

test_group_wait_validation() {
    echo "Testing group wait validation..."
    HYDRA_BIN="$(cd "$(dirname "$0")" && pwd)/../bin/hydra"

    # Test missing arguments
    status=0; output="$("$HYDRA_BIN" group wait 2>&1)" || status=$?
    assert_failure "$status" "group wait fails without arguments with a failing status"
    assert_contains "$output" "Error" "group wait fails without arguments"

    # Test empty group (should succeed immediately)
    setup_test_env
    output="$(HYDRA_HOME="$HYDRA_HOME" "$HYDRA_BIN" group wait nonexistent 2>&1)"
    assert_contains "$output" "No sessions" "group wait handles empty group"
    cleanup_test_env
}

test_group_status_validation() {
    echo "Testing group status validation..."
    HYDRA_BIN="$(cd "$(dirname "$0")" && pwd)/../bin/hydra"

    # Test missing arguments
    status=0; output="$("$HYDRA_BIN" group status 2>&1)" || status=$?
    assert_failure "$status" "group status fails without arguments with a failing status"
    assert_contains "$output" "Error" "group status fails without arguments"

    # Test empty group
    setup_test_env
    output="$(HYDRA_HOME="$HYDRA_HOME" "$HYDRA_BIN" group status nonexistent 2>&1)"
    assert_contains "$output" "No sessions" "group status handles empty group"

    # Test empty group JSON output
    output="$(HYDRA_HOME="$HYDRA_HOME" "$HYDRA_BIN" group status nonexistent --json 2>&1)"
    assert_contains "$output" '"sessions":[]' "group status --json handles empty group"
    cleanup_test_env
}

test_send_recv_validation() {
    echo "Testing send/recv command validation..."
    HYDRA_BIN="$(cd "$(dirname "$0")" && pwd)/../bin/hydra"

    # Test send missing arguments
    status=0; output="$("$HYDRA_BIN" send 2>&1)" || status=$?
    assert_failure "$status" "send fails without arguments with a failing status"
    assert_contains "$output" "Error" "send fails without arguments"

    status=0; output="$("$HYDRA_BIN" send branch-only 2>&1)" || status=$?
    assert_failure "$status" "send fails without message with a failing status"
    assert_contains "$output" "Error" "send fails without message"

    # Test recv outside tmux
    status=0; output="$("$HYDRA_BIN" recv 2>&1)" || status=$?
    assert_failure "$status" "recv fails outside tmux session with a failing status"
    assert_contains "$output" "Error" "recv fails outside tmux session"
}

# =============================================================================
# Run Tests
# =============================================================================

echo "Running enhanced group workflows and messaging tests..."
echo "========================================================"
echo ""

echo "--- Message Queue Unit Tests ---"
test_get_message_dir
test_ensure_message_dir
test_send_message
test_send_message_lock_owner
test_recv_messages
test_typed_message_receipts
test_recv_json

echo ""
echo "--- Group Workflow Validation Tests ---"
test_group_create_validation
test_group_wait_validation
test_group_status_validation

echo ""
echo "--- Send/Recv Validation Tests ---"
test_send_recv_validation

test_summary

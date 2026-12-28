#!/bin/sh
# hydra snapshot and hydra-core: one snapshot, byte for byte, and one verdict on
# every damaged store.

set -u

test_root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
repo_root="$(cd "$(dirname "$0")/.." && pwd)"
HYDRA_BIN="$repo_root/bin/hydra"
HYDRA_HOME="$test_root/home"
HYDRA_STATE_V2_ROOT="$HYDRA_HOME/state/v2"
core="${HYDRA_CORE:?HYDRA_CORE is required: run via make test-parity or make test-one T=core}"
export HYDRA_HOME HYDRA_STATE_V2_ROOT

# shellcheck source=helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

cleanup() {
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

write_scalar() {
    printf '%s\n' "$2" > "$1"
}

make_head() {
    _mh_project="$1"
    _mh_head="$2"
    _mh_instance="$3"
    _mh_branch="$4"
    _mh_dir="$HYDRA_STATE_V2_ROOT/projects/$_mh_project/heads/$_mh_head"
    _mh_instance_dir="$_mh_dir/instances/$_mh_instance"
    mkdir -p "$_mh_instance_dir" "$_mh_dir/events/archive"
    write_scalar "$_mh_dir/head-id" "$_mh_head"
    write_scalar "$_mh_dir/branch" "$_mh_branch"
    write_scalar "$_mh_dir/session" "session-$_mh_head"
    write_scalar "$_mh_dir/profile" -
    write_scalar "$_mh_dir/group" -
    write_scalar "$_mh_dir/created-at" 100
    write_scalar "$_mh_dir/dependencies" -
    write_scalar "$_mh_dir/pr" -
    write_scalar "$_mh_dir/current-instance" "$_mh_instance"
    write_scalar "$_mh_dir/desired-state" running
    write_scalar "$_mh_dir/completion-policy" declared-done
    write_scalar "$_mh_dir/worktree" "/tmp/$_mh_head"
    write_scalar "$_mh_dir/task" ""
    write_scalar "$_mh_dir/scopes" ""
    write_scalar "$_mh_dir/base-ref" main
    write_scalar "$_mh_instance_dir/instance-id" "$_mh_instance"
    write_scalar "$_mh_instance_dir/session" "session-$_mh_head"
    write_scalar "$_mh_instance_dir/started-at" 100
    write_scalar "$_mh_instance_dir/observed-status" starting
    write_scalar "$_mh_instance_dir/observed-source" hydra
    write_scalar "$_mh_instance_dir/observed-confidence" exact
    write_scalar "$_mh_instance_dir/observed-at" 100
    write_scalar "$_mh_instance_dir/observed-exit-code" ""
    write_scalar "$_mh_instance_dir/provider-session-id" ""
    : > "$_mh_dir/events/events.jsonl"
}

make_project() {
    _mp_project="$1"
    mkdir -p "$HYDRA_STATE_V2_ROOT/projects/$_mp_project/heads"
    write_scalar "$HYDRA_STATE_V2_ROOT/projects/$_mp_project/project-id" "$_mp_project"
    write_scalar "$HYDRA_STATE_V2_ROOT/projects/$_mp_project/repo-root" "/tmp/$_mp_project"
}

mkdir -p "$HYDRA_STATE_V2_ROOT/projects"
write_scalar "$HYDRA_STATE_V2_ROOT/schema-version" 2
project_a=project_aaaaaaaaaaaaaaaa
project_b=project_bbbbbbbbbbbbbbbb
make_project "$project_b"
make_project "$project_a"
make_head "$project_b" head_eeeeeeeeeeeeeeee instance_ffffffffffffffff later
make_head "$project_a" head_dddddddddddddddd instance_eeeeeeeeeeeeeeee 'feature/"quoted"\path'
make_head "$project_a" head_cccccccccccccccc instance_dddddddddddddddd first
mkdir -p "$HYDRA_STATE_V2_ROOT/projects/ignored-directory"
write_scalar "$HYDRA_STATE_V2_ROOT/projects/README" ignored

echo "Running native core tests..."
echo "============================"

"$core" snapshot "$HYDRA_STATE_V2_ROOT" > "$test_root/validation.out"
assert_success $? "native core accepts state v2"
make_head "$project_a" head_bbbbbbbbbbbbbbbb instance_cccccccccccccccc first
"$core" snapshot "$HYDRA_STATE_V2_ROOT" > "$test_root/validation.out" 2> /dev/null
assert_failure $? "native core rejects duplicate branch identity like hydra state verify"
assert_equal "" "$(cat "$test_root/validation.out")" "native core prints nothing for a state it rejects"
rm -rf "$HYDRA_STATE_V2_ROOT/projects/$project_a/heads/head_bbbbbbbbbbbbbbbb"

events="$test_root/events.jsonl"
printf '%s\n' \
    '{"schema_version":1,"event_id":"evt_aaaaaaaaaaaaaaaa","sequence":7,"project_id":"project_aaaaaaaaaaaaaaaa","head_id":"head_cccccccccccccccc","instance_id":"instance_dddddddddddddddd"}' \
    '{"schema_version":1,"event_id":"evt_bbbbbbbbbbbbbbbb","sequence":8,"project_id":"project_aaaaaaaaaaaaaaaa","head_id":"head_cccccccccccccccc","instance_id":"instance_dddddddddddddddd"}' > "$events"
"$core" validate-events "$events" > "$test_root/events.out"
assert_success $? "native core validates sequential events v1"
printf '%s\n' \
    '{"schema_version":1,"event_id":"evt_aaaaaaaaaaaaaaaa","sequence":1,"project_id":"project_aaaaaaaaaaaaaaaa","head_id":"head_cccccccccccccccc","instance_id":"instance_dddddddddddddddd"}' \
    '{"schema_version":1,"event_id":"evt_bbbbbbbbbbbbbbbb","sequence":3,"project_id":"project_aaaaaaaaaaaaaaaa","head_id":"head_cccccccccccccccc","instance_id":"instance_dddddddddddddddd"}' > "$events"
"$core" validate-events "$events" > /dev/null 2>&1
assert_failure $? "native core rejects broken event sequence"

canonical='{"schema_version":1,"ok":true,"command":"snapshot","data":{"state_schema":2,"projects":2,"heads":[{"project_id":"project_aaaaaaaaaaaaaaaa","head_id":"head_cccccccccccccccc","branch":"first","desired_state":"running","current_instance":"instance_dddddddddddddddd"},{"project_id":"project_aaaaaaaaaaaaaaaa","head_id":"head_dddddddddddddddd","branch":"feature/\"quoted\"\\path","desired_state":"running","current_instance":"instance_eeeeeeeeeeeeeeee"},{"project_id":"project_bbbbbbbbbbbbbbbb","head_id":"head_eeeeeeeeeeeeeeee","branch":"later","desired_state":"running","current_instance":"instance_ffffffffffffffff"}]}}'
assert_equal "$canonical" "$("$core" snapshot "$HYDRA_STATE_V2_ROOT")" "the core prints the canonical document"
# --native and --shell chose between two programs once.
for option in "" --json --native --shell; do
    # shellcheck disable=SC2086 # no option is no word
    "$HYDRA_BIN" snapshot $option > "$test_root/snapshot.out" 2> "$test_root/snapshot.err"
    assert_success $? "hydra snapshot $option succeeds"
    assert_equal "$canonical" "$(cat "$test_root/snapshot.out")" "hydra snapshot $option prints the same document"
    assert_equal "" "$(cat "$test_root/snapshot.err")" "hydra snapshot $option has no diagnostic"
done
"$HYDRA_BIN" snapshot --fast > "$test_root/refused.out" 2>/dev/null
assert_failure $? "an unknown snapshot option is refused"
assert_equal "" "$(cat "$test_root/refused.out")" "a refused option prints no snapshot"

if [ -c /dev/full ]; then
    "$HYDRA_BIN" snapshot > /dev/full 2> /dev/null
    assert_failure $? "a snapshot that cannot be written fails"
else
    echo "SKIP: output errors: no /dev/full"
fi

# One verdict on every store. Each case makes one change to the valid store above.
pristine="$test_root/pristine"
cp -R "$HYDRA_STATE_V2_ROOT" "$pristine"
head_c="projects/$project_a/heads/head_cccccccccccccccc"
instance_c="$head_c/instances/instance_dddddddddddddddd"

restore_state() {
    rm -rf "$HYDRA_STATE_V2_ROOT"
    cp -R "$pristine" "$HYDRA_STATE_V2_ROOT"
}

# Usage: record <path in the store> <printf format>
record() {
    # shellcheck disable=SC2059 # The format is the record's bytes, escapes included.
    printf "$2" > "$HYDRA_STATE_V2_ROOT/$1"
}

record_line() {
    printf '%s\n' "$2" > "$HYDRA_STATE_V2_ROOT/$1"
}

remove_record() {
    rm -f "$HYDRA_STATE_V2_ROOT/$1"
}

carriage_return() {
    _cr_value="$(sed -n '1p' "$HYDRA_STATE_V2_ROOT/$1")"
    printf '%s\r\n' "$_cr_value" > "$HYDRA_STATE_V2_ROOT/$1"
}

make_headless() {
    record_line "$head_c/terminal-mode" headless
    record_line "$instance_c/terminal-mode" headless
    record_line "$head_c/session" -
    record_line "$instance_c/session" -
    record_line "$head_c/desired-state" headless
}

make_half_headless() {
    record_line "$head_c/terminal-mode" headless
    record_line "$head_c/session" -
}

make_bare_project() {
    mkdir "$HYDRA_STATE_V2_ROOT/projects/project_cccccccccccccccc"
    record_line projects/project_cccccccccccccccc/project-id project_cccccccccccccccc
    record_line projects/project_cccccccccccccccc/repo-root /tmp/bare
}

make_misnamed_project() {
    mkdir "$HYDRA_STATE_V2_ROOT/projects/project_nothex"
    record_line projects/project_nothex/project-id project_nothex
    record_line projects/project_nothex/repo-root /tmp/nothex
}

rename_instance() {
    mv "$HYDRA_STATE_V2_ROOT/$instance_c" "$HYDRA_STATE_V2_ROOT/$head_c/instances/run_0123456789abcdef"
    record_line "$head_c/instances/run_0123456789abcdef/instance-id" run_0123456789abcdef
    record_line "$head_c/current-instance" run_0123456789abcdef
}

# Usage: assert_same_verdict <label> <accepted|rejected|unread> <change...>
# "unread" is a fault in what a snapshot does not read.
assert_same_verdict() {
    _asv_label="$1"
    _asv_expected="$2"
    shift 2
    "$@"
    "$core" snapshot "$HYDRA_STATE_V2_ROOT" > "$test_root/core.out" 2> /dev/null; _asv_core=$?
    "$HYDRA_BIN" snapshot > "$test_root/verdict.out" 2> "$test_root/verdict.err"; _asv_snapshot=$?
    "$HYDRA_BIN" state verify > /dev/null 2> "$test_root/verify.err"; _asv_verify=$?
    assert_equal "$_asv_core:$(cat "$test_root/core.out")" "$_asv_snapshot:$(cat "$test_root/verdict.out")" "$_asv_label: the core and hydra snapshot agree"
    case "$_asv_expected" in
        accepted) assert_equal "0 0 " "$_asv_snapshot $_asv_verify $(cat "$test_root/verdict.err")" "$_asv_label: accepted" ;;
        unread) assert_equal "0 1 " "$_asv_snapshot $_asv_verify $(cat "$test_root/verdict.err")" "$_asv_label: found by hydra state verify alone" ;;
        rejected)
            assert_equal "1 1 " "$_asv_snapshot $_asv_verify $(cat "$test_root/verdict.out")" "$_asv_label: rejected"
            assert_equal "$(cat "$test_root/verify.err")" "$(cat "$test_root/verdict.err")" "$_asv_label: hydra snapshot says what hydra state verify says"
            assert_test "$_asv_label: and something is said" -s "$test_root/verdict.err"
            ;;
    esac
    restore_state
}

# Usage: assert_core_refuses <label> <change...>
assert_core_refuses() {
    _acr_label="$1"
    shift
    "$@"
    "$core" snapshot "$HYDRA_STATE_V2_ROOT" > "$test_root/refused.out" 2> /dev/null
    _acr_status=$?
    [ "$_acr_status" -ne 0 ] && [ ! -s "$test_root/refused.out" ]
    assert_success $? "$_acr_label: the core refuses and prints nothing"
    restore_state
}

assert_same_verdict "record without its final newline" accepted record "$head_c/branch" 'first'
assert_same_verdict "headless head" accepted make_headless
assert_same_verdict "file among the heads" accepted record "projects/$project_a/heads/head_ffffffffffffffff" 'not a head\n'
assert_same_verdict "project without heads" accepted make_bare_project
assert_same_verdict "current instance named by another kind of ID" rejected rename_instance
assert_same_verdict "event log that is not events" unread record "$head_c/events/events.jsonl" 'not an event\n'
assert_same_verdict "missing schema-version" rejected remove_record schema-version
assert_same_verdict "another schema version" rejected record_line schema-version 3
assert_same_verdict "project-id naming another project" rejected record_line "projects/$project_a/project-id" "$project_b"
assert_same_verdict "empty repo-root" rejected record_line "projects/$project_a/repo-root" ""
assert_same_verdict "project directory that is not an ID" rejected make_misnamed_project
assert_same_verdict "head-id naming another head" rejected record_line "$head_c/head-id" head_dddddddddddddddd
assert_same_verdict "two heads on one branch" rejected record_line "$head_c/branch" 'feature/"quoted"\path'
assert_same_verdict "empty branch" rejected record_line "$head_c/branch" ""
assert_same_verdict "branch of two lines" rejected record "$head_c/branch" 'first\nsecond\n'
assert_same_verdict "branch with a carriage return" rejected carriage_return "$head_c/branch"
assert_same_verdict "interactive head without a session" rejected record_line "$head_c/session" -
assert_same_verdict "unknown desired state" rejected record_line "$head_c/desired-state" paused
assert_same_verdict "unknown completion policy" rejected record_line "$head_c/completion-policy" never
assert_same_verdict "unknown terminal mode" rejected record_line "$head_c/terminal-mode" windowed
assert_same_verdict "headless head with an interactive instance" rejected make_half_headless
assert_same_verdict "current instance without its directory" rejected record_line "$head_c/current-instance" instance_0000000000000000
assert_same_verdict "instance-id naming another instance" rejected record_line "$instance_c/instance-id" instance_eeeeeeeeeeeeeeee
assert_same_verdict "empty instance record file" rejected record "$instance_c/observed-exit-code" ''

# Every record the verifier requires, by name: absent, then with a carriage
# return. The core alone is asked, which is quick.
"$core" snapshot "$HYDRA_STATE_V2_ROOT" > /dev/null 2>&1
assert_success $? "the core accepts the restored store"
for record_name in head-id branch session profile group created-at dependencies pr current-instance \
    desired-state completion-policy worktree base-ref; do
    assert_core_refuses "head without $record_name" remove_record "$head_c/$record_name"
    assert_core_refuses "head $record_name with a carriage return" carriage_return "$head_c/$record_name"
done
for record_name in task scopes; do
    assert_core_refuses "head without $record_name" remove_record "$head_c/$record_name"
done
for record_name in instance-id session started-at observed-status observed-source observed-confidence \
    observed-at observed-exit-code provider-session-id; do
    assert_core_refuses "instance without $record_name" remove_record "$instance_c/$record_name"
    assert_core_refuses "instance $record_name with a carriage return" carriage_return "$instance_c/$record_name"
done

test_summary

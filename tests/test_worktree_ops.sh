#!/bin/sh
# Hydra 1.7 disk usage, GC policy, and worktree doctor tests.

HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
test_root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
repo="$test_root/repo"
export HYDRA_HOME="$test_root/home"
export HYDRA_NONINTERACTIVE=1
export HYDRA_SKIP_AI=1
export HYDRA_NO_SWITCH=1

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

cleanup() {
    tmux kill-session -t storage-head 2>/dev/null || true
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

echo "Running Hydra 1.7 worktree operations tests..."
echo "============================================"

"$HYDRA_BIN" init --no-agent --trust --write-shared-config >/dev/null
assert_success $? "project initializes"
git add .hydra/config.yml
git commit -qm hydra-config
"$HYDRA_BIN" spawn storage-head --no-agent >/dev/null
assert_success $? "storage head spawns"
worktree="$("$HYDRA_BIN" path storage-head)"

du_json="$("$HYDRA_BIN" du --json)"
case "$du_json" in *'"command":"du"'*'"branch":"storage-head"'*'"worktree_kib":'*) assert_success 0 "du reports worktree and state usage" ;; *) assert_success 1 "du reports worktree and state usage" ;; esac

# The sizes are those of du -sk for each path by itself: a file that two
# worktrees share counts for both, one with two names in a worktree once, and
# nothing behind a symbolic link.
heads_dir="$(find "$HYDRA_HOME/state/v2/projects" -maxdepth 2 -name heads)"
head_id="$(ls "$heads_dir")"
mkdir -p "$test_root/shared" "$worktree/deep/er"
dd if=/dev/zero of="$test_root/shared/big" bs=1024 count=300 2>/dev/null
ln "$test_root/shared/big" "$worktree/deep/er/big"
ln "$test_root/shared/big" "$worktree/deep/again"
ln -s "$HYDRA_HOME" "$worktree/deep/away"
cp -R "$heads_dir/$head_id" "$heads_dir/head_aa"
echo "$test_root/shared" > "$heads_dir/head_aa/worktree"; echo 'odd "name"' > "$heads_dir/head_aa/branch"
size_of() { du -sk "$1" | awk '{ print $1 }'; }
test_log_programs "$test_root/programs" du awk sed git grep
du_text="$(PATH="$test_root/programs:$PATH" "$HYDRA_BIN" du)"
few="$(wc -l < "$test_root/programs/calls")"
assert_equal "head_aa	odd \"name\"	$(size_of "$test_root/shared")	$(size_of "$heads_dir/head_aa")	$test_root/shared	head" \
    "$(printf '%s\n' "$du_text" | sed -n '/^head_aa/p')" "du counts a shared file for one worktree"
assert_contains "$du_text" "$head_id	storage-head	$(size_of "$worktree")	$(size_of "$heads_dir/$head_id")	$worktree	head" "and for the other"
assert_contains "$("$HYDRA_BIN" du --json)" "{\"head_id\":\"head_aa\",\"branch\":\"odd \\\"name\\\"\",\"worktree_kib\":$(size_of "$test_root/shared")," "also in JSON"
number=10
while [ "$number" -lt 40 ]; do cp -R "$heads_dir/head_aa" "$heads_dir/head_aa$number"; number=$((number + 1)); done
: > "$test_root/programs/calls"
assert_equal 33 "$(PATH="$test_root/programs:$PATH" "$HYDRA_BIN" du | wc -l | tr -d ' ')" "du lists 30 more heads"
assert_equal "$few" "$(wc -l < "$test_root/programs/calls")" "and starts no more processes"
rm -rf "$heads_dir"/head_aa* "$worktree/deep"

"$HYDRA_BIN" worktree doctor lock storage-head --reason maintenance >/dev/null
assert_success $? "doctor locks a linked worktree"
doctor_status="$("$HYDRA_BIN" worktree doctor status)"
assert_contains "$doctor_status" 'locked maintenance' "doctor status exposes the lock reason"
"$HYDRA_BIN" worktree doctor unlock storage-head >/dev/null
assert_success $? "doctor unlocks a linked worktree"

pack_output="$("$HYDRA_BIN" context create storage-head --note 'temporary archive')"
pack_path="$(printf '%s\n' "$pack_output" | sed -n 's/^  path: //p')"
printf '1\n' > "$pack_path/created-at"
archive_dry="$("$HYDRA_BIN" gc --policy archives --older-than 1)"
assert_contains "$archive_dry" 'would-remove-archive' "archive GC is dry-run by default"
if [ -d "$pack_path" ]; then assert_success 0 "archive dry-run preserves data"; else assert_success 1 "archive dry-run preserves data"; fi
"$HYDRA_BIN" gc --policy archives --older-than 1 --apply >/dev/null
assert_success $? "archive GC applies only with explicit policy"
if [ ! -d "$pack_path" ]; then assert_success 0 "applied archive GC removes only the selected archive"; else assert_success 1 "applied archive GC removes only the selected archive"; fi

# The scan takes no lock; a deletion takes both locks of the head and looks
# again. gc-a and gc-b have a pack that expired, and this test holds a lock of
# gc-b. Once the pack of gc-a is gone the scan is over; then the pack of gc-b
# is made new again before gc gets the lock.
# shellcheck source=state_fixture.sh
# shellcheck disable=SC1091
. "$(dirname "$HYDRA_BIN")/../tests/state_fixture.sh"
for letter in a b; do
    mkdir -p "$heads_dir/head_gc$letter/context-packs/pack_old" "$heads_dir/head_gc$letter/archives/kind/old"
    echo 1 | tee "$heads_dir/head_gc$letter/context-packs/pack_old/created-at" > "$heads_dir/head_gc$letter/archives/kind/old/created-at"
done
mkdir "$heads_dir/head_gcb/context-packs/pack_new" "$heads_dir/head_gcb/context-packs/pack_odd"
date +%s > "$heads_dir/head_gcb/context-packs/pack_new/created-at"
for name in context_head_gcb integration_head_gcb; do
    acquire_lock "$name" test
    HYDRA_LOCK_RETRIES=1 "$HYDRA_BIN" gc --policy archives --older-than 1 --apply > "$test_root/gc.out"
    assert_failure $? "archive GC fails while $name is held"
    if [ -d "$heads_dir/head_gcb/context-packs/pack_old" ]; then assert_success 0 "and deletes nothing of that head"; else assert_success 1 "and deletes nothing of that head"; fi
    assert_equal 2 "$(HYDRA_LOCK_RETRIES=1 "$HYDRA_BIN" gc --policy archives --older-than 1 | grep -c head_gcb)" "a dry run needs no lock"
    release_lock "$name"
done
mkdir -p "$heads_dir/head_gca/context-packs/pack_old"
echo 1 > "$heads_dir/head_gca/context-packs/pack_old/created-at"
acquire_lock context_head_gcb test
HYDRA_LOCK_RETRIES=2000 "$HYDRA_BIN" gc --policy archives --older-than 1 --apply > "$test_root/gc.out" &
gc_pid=$!
wait_for 'the pack of gc-a to go' test ! -d "$heads_dir/head_gca/context-packs/pack_old"
date +%s > "$heads_dir/head_gcb/context-packs/pack_old/created-at"
release_lock context_head_gcb
wait "$gc_pid"
assert_success $? "archive GC goes on once the lock is free"
if [ -d "$heads_dir/head_gcb/context-packs/pack_old" ]; then assert_success 0 "a pack that is new again is kept"; else assert_success 1 "a pack that is new again is kept"; fi
if [ ! -d "$heads_dir/head_gcb/archives/kind/old" ]; then assert_success 0 "and the archive that is still old goes"; else assert_success 1 "and the archive that is still old goes"; fi

# The same for the stopped policy: gc waits for the lock of a stopped head and
# leaves the worktree alone when the head runs again. A stopped head without a
# worktree needs no lock.
worktree="$("$HYDRA_BIN" path storage-head)"
head_dir="$(dirname "$(dirname "$pack_path")")"
cp "$head_dir/desired-state" "$test_root/desired"
echo stopped > "$head_dir/desired-state"
echo stopped > "$heads_dir/head_gca/desired-state"; echo "$test_root/gone" > "$heads_dir/head_gca/worktree"
acquire_lock head_head_gca test
assert_equal "would-remove-stopped	$worktree" "$(HYDRA_LOCK_RETRIES=1 "$HYDRA_BIN" gc --policy stopped)" "only a head with a worktree is locked"
release_lock head_head_gca
acquire_lock "head_$head_id" test
HYDRA_LOCK_RETRIES=2000 "$HYDRA_BIN" gc --policy stopped --apply > "$test_root/gc.out" &
gc_pid=$!
sleep 0.5
cp "$test_root/desired" "$head_dir/desired-state"
release_lock "head_$head_id"
wait "$gc_pid"
assert_success $? "stopped GC goes on once the lock is free"
if [ -d "$worktree" ] && [ ! -s "$test_root/gc.out" ]; then assert_success 0 "a head that came back keeps its worktree"; else assert_success 1 "a head that came back keeps its worktree"; fi
rm -rf "$heads_dir/head_gca" "$heads_dir/head_gcb"

worktree_root="$(sed -n '1p' .git/hydra/worktree-root)"
orphan_path="$worktree_root/head_0123456789abcdef0123"
mkdir -p "$worktree_root"
git worktree add -q -b orphan-worktree "$orphan_path"
printf 'untracked\n' > "$orphan_path/untracked.txt"
orphan_preserved="$("$HYDRA_BIN" gc --policy orphaned --apply)"
case "$orphan_preserved" in *'preserved-dirty'*"$orphan_path"*) assert_success 0 "GC preserves dirty orphaned worktrees by default" ;; *) assert_success 1 "GC preserves dirty orphaned worktrees by default" ;; esac
if [ -d "$orphan_path" ]; then assert_success 0 "dirty orphan remains attached"; else assert_success 1 "dirty orphan remains attached"; fi
rm -f "$orphan_path/untracked.txt"
project_id="$(sed -n '1p' .git/hydra/project-id)"
mkdir -p "$HYDRA_HOME/locks/worktree_project_${project_id}.lock"
HYDRA_LOCK_RETRIES=1 "$HYDRA_BIN" gc --policy orphaned --apply >/dev/null 2>&1
assert_failure $? "orphan GC refuses a concurrent project worktree operation"
if [ -d "$orphan_path" ]; then assert_success 0 "contended GC leaves the orphan untouched"; else assert_success 1 "contended GC leaves the orphan untouched"; fi
rmdir "$HYDRA_HOME/locks/worktree_project_${project_id}.lock"
orphan_removed="$("$HYDRA_BIN" gc --policy orphaned --apply)"
case "$orphan_removed" in *'removed-orphan'*"$orphan_path"*) assert_success 0 "GC removes a clean orphan under explicit policy" ;; *) assert_success 1 "GC removes a clean orphan under explicit policy" ;; esac
if [ ! -d "$orphan_path" ]; then assert_success 0 "clean orphan worktree is removed"; else assert_success 1 "clean orphan worktree is removed"; fi

tmux kill-session -t storage-head
move_target="$worktree_root/moved-storage-head"
"$HYDRA_BIN" worktree doctor move storage-head "$move_target" --dry-run >/dev/null 2>&1
assert_failure $? "doctor refuses a missing-session head still marked running"
if [ -d "$worktree" ] && [ ! -e "$move_target" ]; then assert_success 0 "rejected move leaves paths unchanged"; else assert_success 1 "rejected move leaves paths unchanged"; fi
head_dir="$(find "$HYDRA_HOME/state/v2/projects/$project_id/heads" -mindepth 1 -maxdepth 1 -type d -name 'head_*' | head -1)"
printf 'stopped\n' > "$head_dir/desired-state"
move_dry="$("$HYDRA_BIN" worktree doctor move storage-head "$move_target" --dry-run)"
case "$move_dry" in *'would-move'*"$worktree"*"$move_target"*) assert_success 0 "worktree move has a non-mutating dry-run" ;; *) assert_success 1 "worktree move has a non-mutating dry-run" ;; esac
if [ -d "$worktree" ] && [ ! -e "$move_target" ]; then assert_success 0 "move dry-run leaves paths unchanged"; else assert_success 1 "move dry-run leaves paths unchanged"; fi
"$HYDRA_BIN" worktree doctor move storage-head "$move_target" >/dev/null
assert_success $? "doctor moves a stopped clean worktree"
assert_equal "$move_target" "$("$HYDRA_BIN" path storage-head)" "move updates authoritative stored path"

mkdir "$repo/subdir"
cd "$repo/subdir" || exit 1
"$HYDRA_BIN" worktree doctor move storage-head relative-move >/dev/null
assert_success $? "doctor resolves relative destinations from the caller's subdirectory"
move_target="$(pwd -P)/relative-move"
assert_equal "$move_target" "$(sed -n '1p' "$head_dir/worktree")" "relative move persists an absolute path"
cd "$repo" || exit 1
assert_equal "$move_target" "$("$HYDRA_BIN" path storage-head)" "moved head resolves from a different directory"
"$HYDRA_BIN" review storage-head --json >/dev/null
assert_success $? "review uses the moved worktree from the repository root"
# Simulate a record written by the earlier git -C based relative move.
printf 'subdir/relative-move\n' > "$head_dir/worktree"
cd "$repo/subdir" || exit 1
"$HYDRA_BIN" worktree doctor repair --dry-run >/dev/null
assert_equal subdir/relative-move "$(sed -n '1p' "$head_dir/worktree")" "repair dry-run preserves the legacy record"
"$HYDRA_BIN" worktree doctor repair --apply >/dev/null
assert_success $? "explicit repair normalizes a legacy relative record from any directory"
assert_equal "$move_target" "$(sed -n '1p' "$head_dir/worktree")" "repair persists the recovered absolute path"
cd "$repo" || exit 1

repair_dry="$("$HYDRA_BIN" worktree doctor repair)"
case "$repair_dry" in *'would-repair'*"$move_target"*) assert_success 0 "repair defaults to a bounded dry-run" ;; *) assert_success 1 "repair defaults to a bounded dry-run" ;; esac
"$HYDRA_BIN" worktree doctor repair --apply >/dev/null
assert_success $? "explicit repair applies to recorded head paths"
"$HYDRA_BIN" worktree doctor prune >/dev/null
assert_success $? "prune is dry-run unless --apply is passed"

"$HYDRA_BIN" kill storage-head >/dev/null
assert_success $? "moved stopped head tears down through its stored path"
[ ! -d "$move_target" ]
assert_success $? "teardown removes the moved worktree"

test_summary

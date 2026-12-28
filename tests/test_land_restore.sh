#!/bin/sh
# The bundle that land and sync save before a merge gives the old commit back:
# after the branches are gone and Git has collected garbage, from its commits
# alone, and where only a bundle of the whole history is safe.

root_dir="$(cd "$(dirname "$0")/.." && pwd)"
HYDRA_BIN="$root_dir/bin/hydra"
test_root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
repo="$test_root/repo"
export HYDRA_HOME="$test_root/home"
export HYDRA_NONINTERACTIVE=1
export HYDRA_SKIP_AI=1
export HYDRA_NO_SWITCH=1

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"
# shellcheck disable=SC1091
. "$(dirname "$0")/fixture-tools.sh"
export HYDRA_TEST_ROOT="$root_dir"

cleanup() {
    for tlr_session in work stale foreign; do
        tmux kill-session -t "$tlr_session" 2>/dev/null || true
    done
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

commit() { # DIR FILE TEXT
    printf '%s\n' "$3" > "$1/$2"
    git -C "$1" add "$2"
    git -C "$1" commit -qm "$2"
}
approve() {
    "$HYDRA_BIN" gate run "$1" --name ready -- true >/dev/null &&
        "$HYDRA_BIN" gate approve "$1" --name ready --by reviewer >/dev/null
}
archive_of() { # KIND PRE-HEAD
    for tlr_pre in "$HYDRA_HOME"/state/v2/projects/*/heads/*/archives/"$1"/*/pre-head; do
        [ "$(sed -n '1p' "$tlr_pre")" != "$2" ] || dirname "$tlr_pre"
    done
}
# How many commits a bundle builds on: 0 for one that holds the whole history.
# Its header is text; the commits follow an empty line.
prerequisites() { LC_ALL=C sed -n -e '/^$/q' -e '/^-/p' "$1" | grep -c . || true; }
has() { git -C "$1" cat-file -e "$2^{commit}" 2>/dev/null; }
collect() {
    git -C "$1" reflog expire --expire=now --expire-unreachable=now --all
    git -C "$1" gc -q --prune=now
}
restore() { # REPOSITORY BUNDLE BRANCH, the command of docs/workflows.md
    git -C "$1" fetch -q "$2" "HEAD:refs/heads/$3" 2>/dev/null
}

mkdir -p "$repo"
cd "$repo" || exit 1
test_git_repo .
git branch -M main
# Text that does not compress, so that sizes tell what a bundle holds.
awk 'BEGIN { srand(7); for (i = 0; i < 20000; i++) printf "%d%s", int(rand() * 1000000000), (i % 8 ? " " : "\n") }' > history.txt
git add history.txt
git commit -qm history
"$HYDRA_BIN" init --no-agent --trust --write-shared-config >/dev/null
git add .hydra/config.yml
git commit -qm config

echo "Running land restore tests..."

for tlr_head in work stale; do "$HYDRA_BIN" spawn "$tlr_head" --no-agent >/dev/null; done
work="$("$HYDRA_BIN" path work)"
commit "$work" work.txt work
commit "$repo" mine.txt 'only on main'
work_pre="$(git -C "$work" rev-parse HEAD)"
approve work
"$HYDRA_BIN" sync work --from main --gate ready >/dev/null
assert_success $? "sync merges main into the head"
sync_archive="$(archive_of sync "$work_pre")"
assert_equal 1 "$(prerequisites "$sync_archive/pre-operation.bundle")" "the bundle of a sync builds on the shared commit"

commit "$repo" second.txt 'also only on main'
land_pre="$(git rev-parse HEAD)"
git bundle create -q "$test_root/old-full.bundle" HEAD
approve work
"$HYDRA_BIN" land work --into main --gate ready >/dev/null
assert_success $? "land merges the head"
land_archive="$(archive_of land "$land_pre")"
land_bundle="$land_archive/pre-operation.bundle"
land_ref="refs/hydra/archive/$(basename "$land_archive")"
full_size="$(wc -c < "$test_root/old-full.bundle" | tr -d ' ')"
land_size="$(wc -c < "$land_bundle" | tr -d ' ')"
assert_test "the bundle of a land leaves the history out ($land_size of $full_size bytes)" $((land_size * 20)) -lt "$full_size"
git bundle verify "$land_bundle" >/dev/null 2>&1
assert_success $? "it verifies in the repository it came from"
assert_equal "$land_pre" "$(git rev-parse "$land_ref")" "a ref keeps what it builds on"
assert_equal '' "$(find "$land_bundle" ! -perm 600)" "the bundle is private"

# A head with nothing new: the target is the shared commit, so one commit, a
# merge with two parents, is all there is to save.
stale="$("$HYDRA_BIN" path stale)"
git -C "$stale" merge -q --no-edit main
commit "$stale" stale.txt stale
merge_pre="$(git rev-parse HEAD)"
approve stale
"$HYDRA_BIN" land stale --into main --gate ready >/dev/null
assert_success $? "land merges a head that starts at the target"
merge_bundle="$(archive_of land "$merge_pre")/pre-operation.bundle"
assert_equal 2 "$(prerequisites "$merge_bundle")" "with nothing new the bundle holds the last commit"

# No shared commit: git refuses the merge, and the bundle is a full one.
"$HYDRA_BIN" spawn foreign --no-agent >/dev/null
foreign="$("$HYDRA_BIN" path foreign)"
git -C "$foreign" checkout -q --orphan rootless
git -C "$foreign" commit -qm rootless
git -C "$foreign" branch -f foreign rootless
git -C "$foreign" checkout -q foreign
foreign_pre="$(git rev-parse HEAD)"
approve foreign
"$HYDRA_BIN" land foreign --into main --gate ready >/dev/null 2>&1
assert_failure $? "unrelated histories do not land"
foreign_archive="$(archive_of land "$foreign_pre")"
assert_equal 0 "$(prerequisites "$foreign_archive/pre-operation.bundle")" "without a shared commit the bundle holds the whole history"
git show-ref -q --verify "refs/hydra/archive/$(basename "$foreign_archive")"
assert_failure $? "a full bundle needs no ref"
"$HYDRA_BIN" kill foreign --force >/dev/null 2>&1

# The commits in the bundle are complete: with the ref gone and only the shared
# commit left, everything since then comes out of the file.
copy="$test_root/copy"
git clone -q --bare "$repo" "$copy"
shared="$(sed -n '1p' "$sync_archive/source")"
git -C "$copy" for-each-ref --format='delete %(refname)' | git -C "$copy" update-ref --stdin
git -C "$copy" update-ref refs/heads/main "$shared"
collect "$copy"
if has "$copy" "$land_pre"; then assert_success 1 "the target is gone from the copy"; else assert_success 0 "the target is gone from the copy"; fi
restore "$copy" "$land_bundle" back
assert_success $? "the bundle restores the target on top of the shared commit"
assert_equal 'also only on main' "$(git -C "$copy" show back:second.txt)" "restored files have their content"
git -C "$copy" fsck --full >/dev/null 2>&1
assert_success $? "the repository is complete after the restore"

# Everything rewritten, no branch and no reflog left, garbage collected.
git checkout -q --orphan rewritten
git commit -qm rewritten
for tlr_branch in $(git for-each-ref --format='%(refname:short)' refs/heads); do
    [ "$tlr_branch" = rewritten ] || git branch -qD "$tlr_branch"
done
collect "$repo"
restore "$repo" "$land_bundle" before-land
assert_success $? "a land restores after its branches were rewritten and collected"
assert_equal "$land_pre" "$(git rev-parse before-land)" "the restored branch is the target before the land"
restore "$repo" "$sync_archive/pre-operation.bundle" before-sync
assert_success $? "a sync restores after its branches were rewritten and collected"
assert_equal "$work_pre" "$(git rev-parse before-sync)" "the restored branch is the head before the sync"
restore "$repo" "$merge_bundle" before-merge
assert_success $? "a bundle of one merge commit restores"
git fsck --full >/dev/null 2>&1
assert_success $? "the repository is complete after the restores"

# The named difference: elsewhere, only a full bundle restores.
git init -q --bare "$test_root/empty"
restore "$test_root/empty" "$land_bundle" back
assert_failure $? "a small bundle does not restore into an empty repository"
restore "$test_root/empty" "$foreign_archive/pre-operation.bundle" foreign
assert_success $? "a full bundle restores into an empty repository"
restore "$test_root/empty" "$test_root/old-full.bundle" old
assert_success $? "a bundle of an earlier Hydra restores into an empty repository"
restore "$repo" "$test_root/old-full.bundle" old
assert_success $? "a bundle of an earlier Hydra restores where it came from"

# Repositories in which history can go missing keep the full bundle.
# Usage: saved_in DIR WHAT PREREQUISITES
saved_in() {
    tlr_commit="$(git -C "$1" rev-parse HEAD)"
    rm -f "$test_root/case.bundle"
    fixture_bundle "$1" "$tlr_commit" "$(git -C "$1" rev-parse HEAD~1)" "$test_root/case.bundle" refs/hydra/archive/case
    assert_success $? "$2: a bundle is saved"
    assert_equal "$3" "$(prerequisites "$test_root/case.bundle")" "$2: commits it builds on"
    assert_equal "$3" "$(git -C "$1" for-each-ref refs/hydra | grep -c . || true)" "$2: refs that keep them"
}
origin="$test_root/origin"
git init -q "$origin"
test_git_repo "$origin"
for tlr_file in one two three; do commit "$origin" "$tlr_file" "$tlr_file"; done
git -C "$origin" config uploadpack.allowFilter true
git clone -q "file://$origin" "$test_root/plain"
git clone -q --depth 2 "file://$origin" "$test_root/shallow"
git clone -q --filter=blob:none "file://$origin" "$test_root/partial"
git clone -q --shared "$origin" "$test_root/borrowing"
saved_in "$test_root/plain" 'ordinary clone' 1
saved_in "$test_root/shallow" 'shallow clone' 0
# A shorter fetch cuts what a small bundle would build on, whatever refs there are.
git -C "$test_root/shallow" fetch -q --depth 1
collect "$test_root/shallow"
git -C "$test_root/shallow" bundle verify "$test_root/case.bundle" >/dev/null 2>&1 &&
    restore "$test_root/shallow" "$test_root/case.bundle" back
assert_success $? "the bundle of a shallow clone restores after a shorter fetch"
saved_in "$test_root/partial" 'partial clone' 0
saved_in "$test_root/borrowing" 'clone with alternates' 0
restore "$test_root/empty" "$test_root/case.bundle" borrowed
assert_success $? "the bundle of a clone with alternates stands alone"
git clone -q "file://$origin" "$test_root/refusing"
printf '#!/bin/sh\n! grep -q refs/hydra/archive/\n' > "$test_root/refusing/.git/hooks/reference-transaction"
chmod +x "$test_root/refusing/.git/hooks/reference-transaction"
saved_in "$test_root/refusing" 'ref cannot be written' 0
git clone -q "file://$origin" "$test_root/mirroring"
git -C "$test_root/mirroring" config --add remote.origin.fetch '+refs/*:refs/*'
saved_in "$test_root/mirroring" 'fetched as a mirror, which prunes refs' 0

# A bundle that cannot be written or does not verify stops the operation.
fixture_bundle "$test_root/plain" "$(git -C "$test_root/plain" rev-parse HEAD)" HEAD~1 "$test_root/absent/case.bundle" refs/hydra/archive/bad
assert_failure $? "a bundle that cannot be written is an error"
fixture_bundle "$test_root/plain" "$(git -C "$test_root/plain" rev-parse HEAD~1)" HEAD~2 "$test_root/case.bundle" refs/hydra/archive/bad
assert_failure $? "a bundle of another commit than the recorded one is an error"
git -C "$test_root/plain" show-ref -q --verify refs/hydra/archive/bad
assert_failure $? "a failed save leaves no ref"

# Removing an archive lets go of what its bundle builds on, and of nothing else.
printf '1\n' > "$land_archive/created-at"
"$HYDRA_BIN" gc --policy archives --older-than 1 >/dev/null
git show-ref -q --verify "$land_ref"
assert_success $? "a preview of archive GC keeps the ref"
git pack-refs --all
touch "$repo/.git/packed-refs.lock"
"$HYDRA_BIN" gc --policy archives --older-than 1 --apply >/dev/null 2>&1
assert_failure $? "archive GC fails when Git cannot delete the ref"
tlr_kept=0; [ -d "$land_archive" ] || tlr_kept=1
assert_success "$tlr_kept" "archive GC keeps an archive whose ref it cannot delete"
rm -f "$repo/.git/packed-refs.lock"
"$HYDRA_BIN" gc --policy archives --older-than 1 --apply >/dev/null
if [ -d "$land_archive" ] || git show-ref -q --verify "$land_ref"; then assert_success 1 "archive GC removes the bundle with its ref"
else assert_success 0 "archive GC removes the bundle with its ref"; fi
git show-ref -q --verify "refs/hydra/archive/$(basename "$sync_archive")"
assert_success $? "archive GC keeps the refs of other archives"

test_summary

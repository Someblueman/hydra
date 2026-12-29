#!/bin/sh
# Which branch names and worktree directories Hydra takes.
root="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck disable=SC1091
. "$root/tests/helpers.sh"
fixture="$(test_mktemp_dir)"
trap 'rm -rf "$fixture"' EXIT
test_exit_on_signals
export HYDRA_HOME="$fixture/home"
mkdir "$fixture/repo" && cd "$fixture/repo" || exit 1
git init -q && git -c user.name=Test -c user.email=test@example.invalid -c commit.gpgSign=false commit -q --allow-empty -m base
hydra() { "$root/bin/hydra" "$@" > "$fixture/out" 2>&1; }

hydra init --no-agent --worktree-root "$fixture/trees+plus"
assert_success $? "worktrees can go into a directory with a + in its name"
for wrong in / /etc/trees ../trees; do
    hydra init --no-agent --worktree-root "$wrong"
    assert_failure $? "but not into $wrong"
done
grep -q '^Next: ' "$fixture/out"
assert_success $? "and the refusal says what to do"
hydra spawn feature+plus --no-agent --dry-run
assert_failure $? "a branch name with a + is refused"
test_with HYDRA_ALLOW_ADVANCED_REFS=1 hydra spawn feature+plus --no-agent --dry-run
assert_success $? "unless HYDRA_ALLOW_ADVANCED_REFS=1 allows it"
test_with HYDRA_ALLOW_ADVANCED_REFS=1 hydra spawn "feature bad" --no-agent --dry-run
assert_failure $? "which still refuses a space"
cd "$root" || exit 1
test_summary

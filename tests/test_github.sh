#!/bin/sh
# Heads from GitHub issues and pull requests, and opening pull requests, with a
# stand-in for gh.

# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"
PATH="$(cd "$(dirname "$0")/.." && pwd)/bin:$PATH"
root="$(test_mktemp_dir)"
export HYDRA_HOME="$root/home" HYDRA_NONINTERACTIVE=1 HYDRA_SKIP_AI=1 HYDRA_NO_SWITCH=1
unset TMUX TMUX_PANE
cleanup() {
    tmux kill-session -t '=topic:' 2>/dev/null || :
    rm -rf "$root"
}
trap cleanup EXIT
test_exit_on_signals

mkdir "$root/bin" "$root/repo"
export PATH="$root/bin:$PATH" GH_SAYS="$root/says"
mkdir "$GH_SAYS"
cat > "$root/bin/gh" <<'EOF'
#!/bin/sh
case "$1 $2" in
    'auth status') [ ! -e "$GH_SAYS/signed-out" ] ;;
    'issue view') case "$*" in *title,state*) file=issue ;; *) file=body ;; esac; cat "$GH_SAYS/$file" 2>/dev/null ;;
    'pr view') cat "$GH_SAYS/pull" 2>/dev/null ;;
    'pr create') echo "$*" > "$GH_SAYS/created"; echo https://github.com/acme/app/pull/42 ;;
esac
EOF
chmod +x "$root/bin/gh"

cd "$root/repo" || exit 1
git init -q --bare "$root/origin.git"
test_git_repo .
git commit -q --allow-empty -m base
git remote add origin "$root/origin.git"
base="$(git rev-parse HEAD)"
hydra init --no-agent --trust >/dev/null 2>&1

echo "Testing heads from issues..."
# issue TITLE [STATE]: the branch a head for issue 123 would get.
issue() {
    printf '%s\n%s\n' "${2:-OPEN}" "$1" > "$GH_SAYS/issue"
    hydra spawn --issue 123 --dry-run </dev/null 2>"$root/error" | sed -n 's/^  branch: //p'
}
assert_equal issue-123-fix-bug-in-parser "$(issue 'Fix bug in parser')" "the branch is named after the title"
assert_equal issue-123-bug-cant-handle-symbols "$(issue "[BUG] Can't handle & symbols")" "without its special characters"
assert_equal issue-123-fix-multiple-spaces "$(issue '  Fix -- Multiple   Spaces ')" "and with single hyphens"
long="$(issue 'This is a very long issue title that exceeds the maximum allowed length for branch names')"
assert_test "a long title is cut (${#long} characters)" "${#long}" -le 60 -a "${#long}" -gt 40
assert_equal '' "$(issue 'Old one' CLOSED)" "a closed issue needs a yes"
rm "$GH_SAYS/issue"
hydra spawn --issue 123 --dry-run >/dev/null 2>&1
assert_failure $? "an issue GitHub does not show is refused"
for number in '' 0 -1 abc 12.3; do
    hydra spawn --issue "$number" --dry-run >/dev/null 2>&1
    assert_failure $? "'$number' is no issue"
done
printf 'OPEN\nWith a body\n' > "$GH_SAYS/issue"
# shellcheck disable=SC2016 # not to be expanded
printf 'Do "this"\nand $(that)\n' > "$GH_SAYS/body"
hydra spawn --issue 123 --issue-body --headless >/dev/null 2>&1
head="$(dirname "$(grep -lFx issue-123-with-a-body "$HYDRA_HOME"/state/v2/projects/*/heads/*/branch)")"
assert_equal "$(cat "$GH_SAYS/body")" "$(cat "$head/task")" "the body becomes the task, as it is"
touch "$GH_SAYS/signed-out"
assert_equal '' "$(issue 'Fix bug')" "nothing is made while gh is signed out"
assert_contains "$(cat "$root/error")" 'gh auth login' "and the way in is named"
rm "$GH_SAYS/signed-out"

echo "Testing heads from pull requests..."
git checkout -q --detach
git commit -q --allow-empty -m 'pull request work'
commit="$(git rev-parse HEAD)"
git push -q origin "$commit:refs/pull/12/head" "$commit:refs/heads/feature-x"
git checkout -q -
# pull BRANCH COMMIT FORK [option]: a head for pull request 12, which is gone
# again when the branch has been looked at.
pull() {
    printf '%s\n%s\n%s\n' "$1" "$2" "$3" > "$GH_SAYS/pull"
    shift 3
    hydra spawn --pr 12 --headless "$@" > "$root/out" 2>&1
}
pull feature-x "$commit" false --dry-run
assert_contains "$(cat "$root/out")" 'branch: feature-x' "a dry run names the branch"
git show-ref --verify --quiet refs/heads/feature-x
assert_failure $? "and creates nothing"
git branch -q feature-x "$base"
pull feature-x "$commit" false
assert_success $? "a head starts on the pull request's branch"
assert_equal "$commit" "$(git -C "$(hydra path feature-x)" rev-parse HEAD)" "a local branch that is behind moves forward"
head="$(dirname "$(grep -lFx feature-x "$HYDRA_HOME"/state/v2/projects/*/heads/*/branch)")"
assert_equal 12 "$(cat "$head/pr")" "the head knows its pull request"

git push -q origin "$commit:refs/heads/feature-y"
pull feature-y "$commit" false
assert_equal "$commit" "$(git rev-parse refs/heads/feature-y)" "a branch that was never fetched holds its commits"
mine="$(git commit-tree -p "$base" -m mine "$base^{tree}")"
git branch -q feature-z "$mine"
pull feature-z "$commit" false
assert_failure $? "a local branch with other commits is refused"
assert_equal "$mine" "$(git rev-parse refs/heads/feature-z)" "and stays as it was"
pull feature-z "$commit" true
assert_success $? "a fork's branch of a name in use"
assert_equal "$commit" "$(git rev-parse refs/heads/pr-12-feature-z)" "gets a name of its own"
pull other "$base" false
assert_failure $? "commits other than GitHub names are refused"
assert_equal '' "$(git for-each-ref refs/hydra)" "no helper reference is left"

echo "Testing hydra pr..."
hydra spawn topic --no-agent >/dev/null 2>&1
assert_equal '42' "$(hydra pr topic 2>/dev/null | sed -n 's/^Created PR #//p')" "a pull request is opened for a head"
assert_equal "$base" "$(git --git-dir="$root/origin.git" rev-parse refs/heads/topic)" "after its branch is pushed"
assert_equal 'pr create --head topic --fill' "$(cat "$GH_SAYS/created")" "as an ordinary one"
head="$(dirname "$(grep -lFx topic "$HYDRA_HOME"/state/v2/projects/*/heads/*/branch)")"
assert_equal 42 "$(cat "$head/pr")" "and the head knows it"
# origin has the branch, but not its newest commit.
newer="$(git commit-tree -p "$base" -m newer "$base^{tree}")"
git -C "$(hydra path topic)" reset -q --hard "$newer"
echo - > "$head/pr"
hydra pr topic >/dev/null 2>&1
assert_equal "$newer" "$(git --git-dir="$root/origin.git" rev-parse refs/heads/topic)" "newer commits are pushed first"
git -C "$(hydra path topic)" reset -q --hard "$mine"
echo - > "$head/pr"
hydra pr topic >/dev/null 2>&1
assert_failure $? "none is opened when origin has other commits"
hydra spawn draft --headless --pr-new >/dev/null 2>&1
assert_contains "$(cat "$GH_SAYS/created")" '--head draft' "a new head can bring its pull request"
assert_contains "$(cat "$GH_SAYS/created")" '--draft' "which is a draft"

test_summary

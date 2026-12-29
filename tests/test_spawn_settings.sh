#!/bin/sh
# What hydra spawn takes from .hydra: setup commands, hooks, startup commands,
# whose they are, and whether they are trusted. And what --after accepts.

# shellcheck source=./helpers.sh
# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"
PATH="$(cd "$(dirname "$0")/.." && pwd)/bin:$PATH"
root="$(test_mktemp_dir)"
export PATH HYDRA_HOME="$root/home" HYDRA_NONINTERACTIVE=1 HYDRA_SKIP_AI=1 HYDRA_NO_SWITCH=1
unset TMUX TMUX_PANE
cleanup() {
    tmux kill-session -t '=started:' 2>/dev/null || :
    tmux kill-session -t '=arranged:' 2>/dev/null || :
    rm -rf "$root"
}
trap cleanup EXIT
test_exit_on_signals

mkdir "$root/repo"
cd "$root/repo" || exit 1
test_git_repo .
git commit -q --allow-empty -m init
trust() { hydra init --no-agent --trust >/dev/null 2>&1; }
# Starts a head and sets status, output and tree.
start() {
    output="$(hydra spawn "$@" 2>&1)"
    status=$?
    tree="$(hydra path "$1" 2>/dev/null)" || tree="$root/none"
}
trust

echo "Testing setup commands..."
start bare --headless
assert_success "$status" "a repository without settings needs none"
assert_not_contains "$output" '[setup]' "and nothing is said about setup"

mkdir .hydra
printf 'windows:\n  - name: main\n    panes:\n      - cmd: echo x\n' > .hydra/config.yml
trust
start nosetup --headless
assert_not_contains "$output" '[setup]' "a config without setup runs nothing"
printf 'setup:\n\nwindows:\n  - name: main\n' > .hydra/config.yml
trust
start emptysetup --headless
assert_equal "0" "$status$(printf '%s' "$output" | grep -F '[setup]')" "nor does an empty setup"

cat > .hydra/config.yml <<'EOF'
setup:
  - touch first
  # a comment
  - touch 'with space'
  - pwd > where

windows:
  - name: main
EOF
trust
start setup --headless
assert_success "$status" "a head starts after its setup"
assert_contains "$output" '(3/3) pwd > where' "each command is counted and shown"
assert_test "the commands ran" -f "$tree/first" -a -f "$tree/with space"
assert_equal "$tree" "$(cat "$tree/where")" "in the head's worktree"
test_with HYDRA_SKIP_SETUP=1 hydra spawn skipped --headless >/dev/null 2>&1
assert_test "HYDRA_SKIP_SETUP leaves them out" ! -e "$(hydra path skipped)/first"

printf 'setup:\n  - touch before\n  - exit 3\n  - touch after\n' > .hydra/config.yml
trust
start broken --headless
assert_failure "$status" "a failed command ends the spawn"
assert_contains "$output" 'exit code 3' "and is named"
hydra list --json | grep -q '"branch": "broken"'
assert_failure $? "no head is left"
git show-ref --verify --quiet refs/heads/broken
assert_failure $? "nor the branch it made"
export HYDRA_SETUP_CONTINUE=1
start continued --headless
unset HYDRA_SETUP_CONTINUE
assert_success "$status" "HYDRA_SETUP_CONTINUE starts the head anyway"
assert_test "and runs the rest" -f "$tree/before" -a -f "$tree/after"

printf 'setup:\n  - touch changed\n' > .hydra/config.yml
start untrusted --headless
assert_test "commands nobody trusted do not run" ! -e "$tree/changed"

echo "Testing whose settings count..."
printf 'setup:\n  - touch from-repository\n' > .hydra/config.yml
mkdir "$HYDRA_HOME/hooks"
printf 'setup:\n  - touch from-home\n' > "$HYDRA_HOME/config.yml"
# shellcheck disable=SC2016 # expanded by the hook
printf 'touch "$HYDRA_WORKTREE/home-hook"\n' > "$HYDRA_HOME/hooks/post-spawn"
trust
start repository --headless
assert_test "the repository's come before the user's" -e "$tree/from-repository" -a ! -e "$tree/from-home" -a ! -e "$tree/home-hook"
rm -r .hydra
start user --headless
assert_test "which are for a repository without" -e "$tree/from-home" -a -e "$tree/home-hook"
git checkout -q -b own
mkdir .hydra
printf 'setup:\n  - touch from-branch\n' > .hydra/config.yml
git add .hydra
git commit -qm settings
trust
git checkout -q -
git branch committed own
start committed --headless
assert_test "a branch that has its own uses those" -e "$tree/from-branch" -a ! -e "$tree/from-home"
rm -rf .hydra "$HYDRA_HOME/config.yml" "$HYDRA_HOME/hooks"

echo "Testing hooks..."
mkdir -p .hydra/hooks
# shellcheck disable=SC2016 # expanded by the hook
printf 'echo "$HYDRA_SESSION $HYDRA_BRANCH $HYDRA_WORKTREE" > "%s/post"\nexit 1\n' "$root" > .hydra/hooks/post-spawn
# shellcheck disable=SC2016
printf 'touch "$HYDRA_WORKTREE/arranged"\n' > .hydra/hooks/layout
printf 'touch typed\n' > .hydra/startup
trust
start started --no-agent -l dev
assert_success "$status" "a hook that fails does not stop the head"
assert_equal "started started $tree" "$(cat "$root/post")" "it knows the session, the branch and the worktree"
assert_test "a layout hook ran" -e "$tree/arranged"
assert_equal 1 "$(tmux list-panes -t '=started:' | wc -l | tr -d ' ')" "instead of the built-in layout"
wait_for "the startup command" test -e "$tree/typed"
assert_success $? "startup commands are typed into the terminal"
echo '# changed' >> .hydra/startup
rm "$root/post"
start arranged --no-agent -l dev
assert_success "$status" "a head starts beside settings nobody trusted"
assert_contains "$output" 'skipped untrusted' "which are named"
assert_test "and are not run" ! -e "$root/post" -a ! -e "$tree/arranged"
assert_equal 2 "$(tmux list-panes -t '=arranged:' | wc -l | tr -d ' ')" "the built-in layout is used"
sleep 0.5
assert_test "nor typed" ! -e "$tree/typed"
rm -r .hydra

echo "Testing --after..."
after() { output="$(hydra spawn "$1" --dry-run --after "$2" 2>&1)"; }
after new bare
assert_success $? "a head can wait for another"
assert_contains "$output" 'dependencies: bare' "and the plan says so"
after new bare,setup:outcome=done,skipped:liveness=stopped
assert_success $? "or for several, each with its condition"
after new nobody
assert_equal "0 Warning: Dependency 'nobody' has no durable head state" "$? $(printf '%s\n' "$output" | grep Warning)" "a head that does not exist is warned about"
for wrong in '' 'a,,b' 'a;b' 'a|b' 'a b' "a\`b\`" 'a:maybe' new new:outcome=done; do
    after new "$wrong"
    assert_failure $? "'$wrong' is refused"
done
hydra spawn middle --headless --after user:liveness=stopped >/dev/null 2>&1 &
waiting=$!
sleep 1.2
kill -0 "$waiting" 2>/dev/null
assert_success $? "a head waits until it holds"
hydra kill user >/dev/null 2>&1
wait_for "the waiting head" hydra path middle
assert_success $? "and then starts"
wait "$waiting"
after user middle
assert_failure $? "a circle through another head is found"
hydra kill middle >/dev/null 2>&1
hydra spawn shared --headless --after middle:liveness=stopped >/dev/null 2>&1
after last middle,shared
assert_success $? "one that two others wait for is no circle"

test_summary

#!/bin/sh
# Commands at their edges: bad option values, input that has ended, partial
# failures, a small window, and configuration that is easy to lose.
# shellcheck disable=SC2317,SC2329

set -u
root="$(cd "$(dirname "$0")/.." && pwd)"
HYDRA_BIN="$root/bin/hydra"
# shellcheck disable=SC1091
. "$root/tests/helpers.sh"

base="$(test_mktemp_dir)"
base="$(cd "$base" && pwd -P)"
repo="$base/repo"
export HYDRA_HOME="$base/home" TMUX_TMPDIR="$base" TMPDIR="$base/tmp"
export HYDRA_NONINTERACTIVE=1 HYDRA_SKIP_AI=1 HYDRA_NO_SWITCH=1
unset TMUX
mkdir -p "$repo" "$base/bin" "$TMPDIR"
cleanup() {
    tmux kill-server 2>/dev/null
    rm -rf "$base"
}
trap cleanup EXIT
test_exit_on_signals

# Runs hydra; sets out (both streams) and status.
hydra() {
    status=0
    out="$("$HYDRA_BIN" "$@" 2>&1 </dev/null)" || status=$?
}

refused() {
    refused_message="$1"
    shift
    hydra "$@"
    assert_equal 1 "$status" "$refused_message: refused"
    assert_contains "$out" "Error: " "$refused_message: says why"
}

pane_count() {
    tmux list-panes -s -t "=$1:" 2>/dev/null | wc -l | tr -d ' '
}

cd "$repo" || exit 1
test_git_repo .
printf 'base\n' > file
git add file
git commit -qm base
git branch -M main
hydra init --no-agent --trust

echo "Testing refused arguments..."
refused "a group wait timeout that is no number" group wait g -t abc
refused "an idle threshold that is no number" wait-idle -s abc
refused "an unknown cleanup option" cleanup --dry-run
refused "an unknown doctor option" doctor --fix-permission
refused "a schedule option without a value" schedule add x --every
refused "a worktree doctor lock without a head" worktree doctor lock
refused "an unknown du option" du --bogus
refused "cancelling a run that does not exist" workflow cancel run_00000000000000000000
refused "events of a branch without a head" events
refused "a bulk spawn with --pr-new" spawn bulk -n 2 --pr-new
hydra group status g --bogus --json
assert_contains "$out" '"ok":false,"command":"group status"' "group status reports a bad option as JSON"

echo "Testing HOME..."
out="$(HOME="$base/none" "$HYDRA_BIN" version 2>&1)"
assert_success $? "a missing HOME does not matter when HYDRA_HOME is set"

echo "Testing JSON escaping..."
# shellcheck disable=SC1091
. "$root/lib/output.sh"
tab="$(printf '\t')"
assert_equal 'a\"b\\c\td\ne\u0001é' "$(json_escape "a\"b\\c${tab}d
e$(printf '\001')é")" "quotes, backslashes, control characters and UTF-8"
assert_equal 'end\n\n' "$(json_escape 'end

')" "trailing newlines are kept"

echo "Testing dependency cycles..."
# shellcheck disable=SC1091
. "$root/lib/deps.sh"
get_deps_for_branch() {
    case "$1" in
        shared-a) echo shared-c ;;
        back-b) echo back-x:observed=exited ;;
        *) echo - ;;
    esac
}
check_circular_deps shared-x shared-c,shared-a 2>/dev/null
assert_success $? "a dependency two others share is no cycle"
check_circular_deps back-x shared-a,back-b 2>/dev/null
assert_failure $? "a cycle through a later dependency is found"

echo "Testing bulk spawn failures..."
hydra spawn bulk-2 --headless
hydra spawn bulk -n 3
assert_equal 1 "$status" "bulk spawn fails when a head failed"
assert_contains "$out" "Rolling back" "the end of input answers the failure question with no"
assert_not_contains "$(git worktree list)" "[bulk-1]" "the head created before the failure is rolled back"
hydra spawn bulk -n 2
assert_equal 1 "$status" "bulk spawn fails when only the last head failed"

echo "Testing a group kill with a refused head..."
hydra spawn dirty --group g --headless
hydra spawn clean --group g --headless
printf 'work\n' >> "$("$HYDRA_BIN" path dirty)/file"
hydra kill --group g
assert_equal 1 "$status" "kill --group fails when a head is refused"
assert_not_contains "$out" "Done" "and does not say Done"
assert_not_contains "$(git worktree list)" "[clean]" "the other head is killed"

echo "Testing scope and gate evidence..."
work="$("$HYDRA_BIN" path dirty)"
hydra gate run dirty --name check -- true
printf 'more\n' >> "$work/file"
hydra gate approve dirty --name check --by tester
assert_failure "$status" "a gate cannot be approved after a dirty file changed again"
hydra gate run dirty --name check -- true
printf 'new\n' > "$work/untracked"
hydra gate run dirty --name check -- true
hydra gate approve dirty --name check --by tester
assert_success "$status" "an unchanged dirty worktree can be approved"
printf 'other\n' > "$work/untracked"
hydra gate approve dirty --name check --by tester
assert_failure "$status" "nor after an untracked file changed"
git init -q "$base/library"
printf 'one\n' > "$base/library/code"
git -C "$base/library" add code
git -C "$base/library" -c user.name=t -c user.email=t@example.invalid commit -q -m library
git -C "$work" -c protocol.file.allow=always submodule --quiet add "$base/library" library
hydra gate run dirty --name check -- true
hydra gate approve dirty --name check --by tester
assert_success "$status" "a worktree with an unchanged submodule can be approved"
printf 'two\n' > "$work/library/code"
hydra gate approve dirty --name check --by tester
assert_failure "$status" "nor after a file in a submodule changed"
git -C "$work" submodule --quiet deinit -f library
git -C "$work" rm -q -f --cached library .gitmodules
rm -rf "$work/library" "$work/.gitmodules"
hydra gate run dirty --name lines -- sh -c "touch '$base/ran'
true"
assert_failure "$status" "a gate argument with a newline is refused"
assert_test "before the command runs" ! -e "$base/ran"
hydra scope set dirty --write 'file'
hydra scope check dirty
assert_failure "$status" "the untracked file is out of scope"
printf 'refs/heads/none\n' > "$(find "$HYDRA_HOME" -name base-ref -path '*heads*' -exec grep -l . {} + | while read -r f; do
    [ "$(cat "$(dirname "$f")/branch" 2>/dev/null)" != dirty ] || echo "$f"; done | sed -n 1p)"
hydra scope check dirty
assert_failure "$status" "a scope check whose git diff fails does not pass"
assert_not_contains "$out" "No changed" "and does not report an unchanged worktree"
for name in .npmrc .netrc id_ed25519 store.jks; do
    printf 'x\n' > "$work/$name"
    refused "a context pack with $name" context create dirty --file "$name"
done

echo "Testing messages..."
# recv works inside a head's own session: here a stand-in tmux names one, and
# the headless head is recorded with it.
dirty="$(dirname "$(grep -lx dirty "$HYDRA_HOME"/state/v2/projects/*/heads/*/branch)")"
echo dirty-session > "$dirty/session"
mkdir "$base/session"
printf '#!/bin/sh\necho dirty-session\n' > "$base/session/tmux"
chmod +x "$base/session/tmux"
recv() {
    status=0
    out="$(PATH="$base/session:$PATH" TMUX=test "$HYDRA_BIN" recv 2>&1)" || status=$?
}
hydra send dirty "hello"
lock="$HYDRA_HOME/locks/messages_$(basename "$(dirname "$(dirname "$dirty")")")_$(basename "$dirty").lock"
mkdir -p "$lock"
echo $$ > "$lock/pid"
hostname > "$lock/host"
HYDRA_LOCK_RETRIES=1 recv
assert_equal 1 "$status" "recv fails while the queue is locked"
assert_contains "$out" "in use" "and says why"
rm "$lock/pid" "$lock/host"
rmdir "$lock"
recv
assert_contains "$out" "hello" "the message is still there"
recv
assert_equal "0 No messages" "$status $out" "an empty queue is no failure"
echo - > "$dirty/session"

echo "Testing a setup command that reads its input..."
mkdir .hydra
cat > .hydra/config.yml <<'YAML'
setup:
  - cat >/dev/null
  - touch second
YAML
hydra init --no-agent --trust
hydra spawn setup-in --headless
assert_test "the command after it still runs" -e "$("$HYDRA_BIN" path setup-in)/second"

cat > .hydra/config.yml <<'YAML'
setup:
  - touch junk; exit 3
YAML
hydra init --no-agent --trust
hydra spawn setup-bad --headless
assert_failure "$status" "a failing setup command fails the spawn"
assert_not_contains "$(git worktree list)" "setup-bad" "its worktree is removed with the files it left"

echo "Testing YAML windows..."
cat > .hydra/config.yml <<YAML
windows:
  - name: only
    dir: sub
    panes:
      - cmd: printf '%s %s\\n' "\$PANE_ENV" "\$PWD" > '$base/first'
        env:
          PANE_ENV: one
      - cmd: printf '%s\\n' "\$PWD" > '$base/second';
        dir: other
startup:
  - pwd > '$base/startup'
YAML
mkdir -p sub other
touch sub/k other/k
git add sub other
git commit -qm dirs
hydra init --no-agent --trust
hydra spawn windows
work="$("$HYDRA_BIN" path windows)"
wait_for "a pane to answer" test -s "$base/startup"
wait_for "a pane to answer" test -s "$base/second"
assert_equal "one $work/sub" "$(cat "$base/first" 2>/dev/null)" "the first pane has its environment and the window's directory"
assert_equal "$work/other" "$(cat "$base/second" 2>/dev/null)" "a pane without split: keeps its directory"
assert_equal "$work/sub" "$(cat "$base/startup" 2>/dev/null)" "startup runs in the only window"
rm -r .hydra

echo "Testing layouts..."
hydra spawn split --layout full
assert_equal 3 "$(pane_count split)" "the full layout splits a session nobody is attached to"
mkdir -p "$HYDRA_HOME/templates"
printf 'layout: dev\n' > "$HYDRA_HOME/templates/two.yml"
hydra spawn templated --template two
assert_equal 2 "$(pane_count templated)" "a template's layout is applied"
hydra spawn plain --template two --layout default
assert_equal 1 "$(pane_count plain)" "--layout wins over the template"

echo "Testing output that cannot be written..."
if [ -c /dev/full ] && [ -x "${HYDRA_CORE:-}" ]; then
    status=0
    "$HYDRA_CORE" --version > /dev/full 2>&1 || status=$?
    assert_equal 1 "$status" "hydra-core reports a full disk"
fi

echo "Testing the dashboard..."
for head in d1 d2 d3 d4 d5 d6; do
    hydra spawn "$head"
    tmux split-window -d -t "=$head:"
done
export HYDRA_DASHBOARD_NO_ATTACH=1
hydra dashboard
assert_success "$status" "the dashboard opens"
assert_not_contains "$out" "Failed to collect" "every head fits in 80x24"
panes="$(pane_count hydra-dashboard)"
assert_test "the dashboard stays open after the command ends" "$panes" -ge 9
hydra dashboard
assert_failure "$status" "a second dashboard is refused"
assert_equal "$panes" "$(pane_count hydra-dashboard)" "and leaves the first one alone"
hydra dashboard-exit
assert_equal 0 "$(pane_count hydra-dashboard)" "dashboard-exit closes it"
assert_equal 2 "$(pane_count d6)" "and restores the panes"

test_summary

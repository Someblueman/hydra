#!/bin/sh
# What Hydra records about heads stays right when something goes wrong or is
# unusual: failed setups, old branches, lost terminals, interrupted commands.

test_root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
test_root="$(cd "$test_root" && pwd -P)"
repo="$test_root/repo"
HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
HYDRA_HOME="$test_root/home"
TMUX_TMPDIR="$test_root/tmux"
mkdir -p "$TMUX_TMPDIR" "$test_root/bin" "$test_root/user"
unset TMUX TMUX_PANE HYDRA_TMUX_SOCKET HYDRA_TMUX_SOCKET_NAME HYDRA_HEAD_ID HYDRA_INSTANCE_ID
export HYDRA_HOME TMUX_TMPDIR HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1
export HOME="$test_root/user" SHELL=/bin/sh ENV=/dev/null

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

cleanup() {
    tmux kill-server 2>/dev/null || true
    cd / 2>/dev/null || true
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals
hydra() { "$HYDRA_BIN" "$@"; }

mkdir -p "$repo/.hydra"
test_git_repo "$repo"
cd "$repo" || exit 1
printf 'setup:\n  - sh ./setup.sh\n' > .hydra/config.yml
echo 'exit 1' > setup.sh
git add . && git commit -qm init

echo "Running head record tests..."
echo "============================"

# Two first commands in a new repository agree on its identity.
mkdir "$test_root/new"
test_git_repo "$test_root/new"
round=0 different=0
while [ "$round" -lt 5 ]; do
    round=$((round + 1))
    rm -rf "$test_root/new/.git/hydra"
    for library in output paths locks identity; do
        # shellcheck source=/dev/null
        . "$(dirname "$HYDRA_BIN")/../lib/$library.sh"
    done
    (cd "$test_root/new" && hydra_ensure_project_id > "$test_root/id-1") &
    first=$!
    (cd "$test_root/new" && hydra_ensure_project_id > "$test_root/id-2") &
    wait "$first" "$!"
    cmp -s "$test_root/id-1" "$test_root/id-2" && cmp -s "$test_root/id-1" "$test_root/new/.git/hydra/project-id" || different=1
done
assert_success "$different" "two first commands at once use one project identity"

hydra init --no-agent --trust >/dev/null 2>&1

# A setup that is fixed after a failed spawn is used by the next one.
hydra spawn again --headless --no-agent >/dev/null 2>&1
assert_failure $? "a failing setup command stops the spawn"
if git show-ref --verify --quiet refs/heads/again; then assert_success 1 "and leaves no branch"; else assert_success 0 "and leaves no branch"; fi
echo 'exit 0' > setup.sh
git commit -qam 'fix setup'
hydra spawn again --headless --no-agent >/dev/null 2>&1
assert_success $? "the same branch can be spawned once the setup is fixed"
echo 'exit 1' > setup.sh
git commit -qam 'break setup'
git branch mine
hydra spawn mine --headless --no-agent >/dev/null 2>&1
git show-ref --verify --quiet refs/heads/mine
assert_success $? "a branch that was there before is kept"
echo 'exit 0' > setup.sh
git commit -qam 'fix setup again'

# A head on an older branch: what others added since is not its change.
git branch old
echo later > later
git add later && git commit -qm later
hydra spawn old --headless --no-agent >/dev/null 2>&1
assert_equal '' "$(hydra diff old --name-only)" "an untouched head on an older branch has no changes"

# File names outside ASCII are in the scope they match.
hydra scope set old --write 'docs/*' >/dev/null
mkdir "$(hydra path old)/docs"
echo x > "$(hydra path old)/docs/café.txt"
hydra scope check old > "$test_root/scope" 2>&1
assert_success $? "a file name outside ASCII is matched against the scope"

# Repair passes over heads that were removed, and mends the others.
hydra spawn removed --headless --no-agent >/dev/null 2>&1
hydra kill removed >/dev/null 2>&1
echo 'gitdir: /nowhere' > "$(hydra path old)/.git"
hydra worktree doctor repair --apply > "$test_root/repair" 2>&1
assert_success $? "worktree repair works after a head was removed"
git -C "$(hydra path old)" rev-parse HEAD >/dev/null 2>&1
assert_success $? "and mends a broken worktree"

# Text goes to the shell as typed.
hydra spawn typed --no-agent >/dev/null 2>&1
hydra broadcast "echo one > '$test_root/semicolon';" >/dev/null 2>&1
assert_success $? "a line that ends in a semicolon is sent"
wait_for 'the command to run' test -s "$test_root/semicolon"
assert_success $? "and entered"
printf '#!/bin/sh\n: > "%s/key-name"\n' "$test_root" > "$test_root/bin/Space"
chmod +x "$test_root/bin/Space"
hydra broadcast "PATH='$test_root/bin:$PATH'" >/dev/null 2>&1
hydra broadcast Space >/dev/null 2>&1
wait_for 'the command named like a key' test -e "$test_root/key-name"
assert_success $? "a command with the name of a key is typed, not pressed"

# Messages of one second arrive as they were sent, whoever sent them.
for text in one two three four five; do
    hydra send typed "$text" >/dev/null
done
hydra broadcast "'$HYDRA_BIN' recv --json > '$test_root/received'; : > '$test_root/received-all'" >/dev/null 2>&1
wait_for 'the messages to arrive' test -e "$test_root/received-all"
assert_equal "one two three four five " "$(sed 's/{"message_id"/\
&/g' "$test_root/received" | sed -n 's/.*"timestamp": [0-9]*,.*"message": "\([^"]*\)".*/\1/p' | tr '\n' ' ')" "messages are received in the order they were sent"

# A lock whose holder was killed while it took it.
project="$(sed -n '1p' .git/hydra/project-id)"
mkdir "$HYDRA_HOME/locks/state_$project.lock"
touch -t 202001010000 "$HYDRA_HOME/locks/state_$project.lock"
hydra doctor > "$test_root/doctor" 2>&1
grep -Fq "$HYDRA_HOME/locks/state_$project.lock" "$test_root/doctor"
assert_success $? "doctor names a lock without an owner"
if grep -q 'All checks passed' "$test_root/doctor"; then assert_success 1 "and does not say that all is well"; else assert_success 0 "and does not say that all is well"; fi
rmdir "$HYDRA_HOME/locks/state_$project.lock"

# An interrupt while a lock is taken leaves one that names its holder.
# shellcheck disable=SC2329 # lock_take calls it.
hydra_exclusive_mkdir() { mkdir "$1" && kill -TERM "$taker" && sleep 0.2; }
(
    lock_load_self_pid
    taker="$_LOCK_SELF_PID"
    lock_take interrupted test "$taker"
    sleep 5
) 2>/dev/null
wait_for 'the owner to be written' test -s "$HYDRA_HOME/locks/interrupted.lock/operation"
assert_success $? "a lock taken during an interrupt names its owner"
lock_dir_is_stale "$HYDRA_HOME/locks/interrupted.lock"
assert_success $? "so the next command can take it over"

# Heads that lost their terminal give their places in the host's limit back.
cat > "$test_root/bin/claude" <<'EOF'
#!/bin/sh
case "$1" in --version) echo '2.1.0 (Claude Code)' ;; --help) echo '--session-id --resume --settings' ;; *) exec sleep 600 ;; esac
EOF
chmod +x "$test_root/bin/claude"
PATH="$test_root/bin:$PATH"
export PATH HYDRA_ADMISSION_QUEUE_SECONDS=5
held() { hydra admission status --summary | sed 's/.*"reserved":\([0-9]*\).*/\1/'; }
hydra admission configure 1 1 0 8 - >/dev/null
hydra spawn limited --profile claude >/dev/null 2>&1
assert_equal 1 "$(held)" "a running agent holds a place, and the spawns whose setup failed hold none"
tmux kill-server
hydra resume limited >/dev/null 2>&1
assert_success $? "it can be started again after tmux ended"
assert_equal 1 "$(held)" "in its own place"
tmux kill-server
hydra cleanup >/dev/null 2>&1
assert_equal 0 "$(held)" "cleaning up gives the place back"

test_summary

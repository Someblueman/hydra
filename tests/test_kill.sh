#!/bin/sh
# Durable head teardown tests.

test_root="$(mktemp -d "${TMPDIR:-/tmp}/hydra-test.XXXXXX")"
repo="$test_root/repo"
HYDRA_HOME="$test_root/home"
TMUX_TMPDIR="$test_root/tmux"
HYDRA_BIN="$(cd "$(dirname "$0")/.." && pwd)/bin/hydra"
mkdir -p "$TMUX_TMPDIR"
unset TMUX HYDRA_TMUX_SOCKET HYDRA_TMUX_SOCKET_NAME HYDRA_HEAD_ID HYDRA_INSTANCE_ID
export HYDRA_HOME TMUX_TMPDIR HYDRA_NONINTERACTIVE=1 HYDRA_NO_SWITCH=1 HYDRA_LOCK_RETRIES=1

# shellcheck disable=SC1091
. "$(dirname "$0")/helpers.sh"

cleanup() {
    tmux kill-server 2>/dev/null || true
    cd / 2>/dev/null || true
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

mkdir -p "$repo"
test_git_repo "$repo"
printf 'clean\n' > "$repo/tracked"
printf 'ignored\n' > "$repo/.gitignore"
git -C "$repo" add tracked .gitignore
git -C "$repo" commit -qm init
cd "$repo" || exit 1
"$HYDRA_BIN" init --no-agent --trust >/dev/null
project_id="$(sed -n '1p' .git/hydra/project-id)"

head_dir() {
    _hd_branch="$1"
    find "$HYDRA_HOME/state/v2/projects/$project_id/heads" -type f -name branch \
        -exec sh -c '[ "$(sed -n "1p" "$1")" = "$2" ] && dirname "$1"' sh {} "$_hd_branch" \;
}

echo "Running durable teardown tests..."
echo "================================="

"$HYDRA_BIN" spawn kill-dead --no-agent >/dev/null
dead_path="$("$HYDRA_BIN" path kill-dead)"
tmux kill-session -t kill-dead
kill_out="$("$HYDRA_BIN" kill kill-dead 2>&1)"
assert_success $? "dead tmux session can be durably torn down"
assert_contains "$kill_out" "Removed kill-dead. Branch kept; 'hydra lifecycle kill-dead' shows its history." "kill explains that the branch is kept and where history lives"
"$HYDRA_BIN" lifecycle kill-dead >/dev/null 2>&1
assert_success $? "hydra lifecycle still shows a removed head's history"
if git show-ref --verify --quiet refs/heads/kill-dead; then assert_success 0 "kill keeps the branch"; else assert_success 1 "kill keeps the branch"; fi
if [ ! -d "$dead_path" ]; then assert_success 0 "dead-session worktree is removed"; else assert_success 1 "dead-session worktree is removed"; fi
assert_equal stopped "$(sed -n '1p' "$(head_dir kill-dead)/desired-state")" "dead head is marked stopped"

# tmux resolves a bare `-t zed` by prefix once session "zed" is gone, so a head
# whose name is a prefix of another head's must never reach that head's session.
"$HYDRA_BIN" spawn zed --no-agent >/dev/null
"$HYDRA_BIN" spawn zed-two --no-agent >/dev/null
tmux kill-session -t '=zed'
if tmux has-session -t '=zed-two' 2>/dev/null; then assert_success 0 "prefix fixture: the longer head's session is running"; else assert_success 1 "prefix fixture: the longer head's session is running"; fi
prefix_lifecycle="$("$HYDRA_BIN" lifecycle zed 2>&1)"
case "$prefix_lifecycle" in
    *"liveness: live"*) assert_success 1 "a head whose session is gone is not live because a longer-named session exists"; echo "  Actual: $prefix_lifecycle" ;;
    *"liveness: "*) assert_success 0 "a head whose session is gone is not live because a longer-named session exists" ;;
    *) assert_success 1 "lifecycle reports the liveness of the shorter head"; echo "  Actual: $prefix_lifecycle" ;;
esac
prefix_kill="$("$HYDRA_BIN" kill zed --force 2>&1)"
assert_success $? "the shorter head is torn down without its session"
assert_not_contains "$prefix_kill" "Killing tmux session" "kill finds no session to kill for the shorter head"
if tmux has-session -t '=zed-two' 2>/dev/null; then assert_success 0 "kill of the shorter head leaves the longer head's session running"; else assert_success 1 "kill of the shorter head leaves the longer head's session running"; fi
assert_equal running "$(sed -n '1p' "$(head_dir zed-two)/desired-state")" "the longer head stays desired running"
"$HYDRA_BIN" kill zed-two --force >/dev/null
assert_success $? "the longer head is still killable by its own name"
if tmux has-session -t '=zed-two' 2>/dev/null; then assert_success 1 "the longer head's own kill removes its session"; else assert_success 0 "the longer head's own kill removes its session"; fi

"$HYDRA_BIN" spawn kill-dirty --no-agent >/dev/null
dirty_path="$("$HYDRA_BIN" path kill-dirty)"
printf 'dirty\n' > "$dirty_path/tracked"
"$HYDRA_BIN" kill kill-dirty >/dev/null 2>&1
assert_failure $? "dirty worktree teardown is refused"
if tmux has-session -t kill-dirty 2>/dev/null; then assert_success 0 "dirty refusal preserves tmux"; else assert_success 1 "dirty refusal preserves tmux"; fi
assert_equal running "$(sed -n '1p' "$(head_dir kill-dirty)/desired-state")" "dirty refusal preserves durable state"
printf 'clean\n' > "$dirty_path/tracked"
printf 'keep\n' > "$dirty_path/untracked"
"$HYDRA_BIN" kill kill-dirty --protect-untracked >/dev/null 2>&1
assert_failure $? "UI protection refuses untracked files in noninteractive mode"
assert_equal keep "$(cat "$dirty_path/untracked")" "untracked refusal preserves file contents"
assert_equal running "$(sed -n '1p' "$(head_dir kill-dirty)/desired-state")" "untracked refusal preserves running state"
"$HYDRA_BIN" kill kill-dirty >/dev/null

# A record that lost its current instance can still be removed for good.
"$HYDRA_BIN" spawn kill-damaged --headless --no-agent >/dev/null
printf 'nonsense\n' > "$(head_dir kill-damaged)/current-instance"
"$HYDRA_BIN" kill kill-damaged >/dev/null 2>&1
assert_success $? "a head without a valid instance can be removed"
assert_equal stopped "$(sed -n '1p' "$(head_dir kill-damaged)/desired-state")" "and is not listed any more"

"$HYDRA_BIN" spawn kill-locked --no-agent >/dev/null
locked_path="$("$HYDRA_BIN" path kill-locked)"
mkdir "$HYDRA_HOME/locks/state_${project_id}.lock"
"$HYDRA_BIN" kill kill-locked >/dev/null 2>&1
assert_failure $? "teardown fails closed during state-lock contention"
if tmux has-session -t kill-locked 2>/dev/null; then assert_success 0 "lock failure preserves tmux"; else assert_success 1 "lock failure preserves tmux"; fi
if [ -d "$locked_path" ]; then assert_success 0 "lock failure preserves worktree"; else assert_success 1 "lock failure preserves worktree"; fi
assert_equal running "$(sed -n '1p' "$(head_dir kill-locked)/desired-state")" "failed preflight preserves running state"
rmdir "$HYDRA_HOME/locks/state_${project_id}.lock"
"$HYDRA_BIN" kill kill-locked >/dev/null
assert_success $? "interrupted teardown can be retried"

# Preview fixtures cover the same recorded heads used by destructive kill.
for branch in preview-clean preview-tracked preview-untracked; do
    "$HYDRA_BIN" spawn "$branch" --no-agent >/dev/null
done
"$HYDRA_BIN" spawn preview-headless --headless --no-agent >/dev/null
"$HYDRA_BIN" group create preview-group preview-clean preview-tracked >/dev/null
clean_path="$("$HYDRA_BIN" path preview-clean)"
tracked_path="$("$HYDRA_BIN" path preview-tracked)"
untracked_path="$("$HYDRA_BIN" path preview-untracked)"
headless_path="$("$HYDRA_BIN" path preview-headless)"
printf 'staged\n' > "$tracked_path/tracked"
git -C "$tracked_path" add tracked
printf 'ordinary\n' > "$untracked_path/untracked"
printf 'ignored\n' > "$clean_path/ignored"

preview_snapshot() {
    git worktree list --porcelain
    tmux list-sessions -F '#{session_name} #{session_id} #{session_windows}' 2>/dev/null || true
    for _ps_path in "$HYDRA_HOME" "$repo" "$clean_path" "$tracked_path" "$untracked_path" "$headless_path"; do
        if [ -d "$_ps_path" ]; then
            find "$_ps_path" -type f -exec cksum {} + | LC_ALL=C sort
        else
            printf 'unavailable %s\n' "$_ps_path"
        fi
    done
}

preview_check() {
    preview_snapshot > "$test_root/before"
    "$HYDRA_BIN" kill "$@" < /dev/null > "$test_root/preview" 2>&1
    _pc_status=$?
    preview_snapshot > "$test_root/after"
    assert_success "$_pc_status" "preview succeeds: $*"
    cmp -s "$test_root/before" "$test_root/after"
    assert_success $? "preview preserves sessions, worktrees, state and Git index: $*"
    grep -Fq 'Dry run: no changes will be made.' "$test_root/preview"
    assert_success $? "preview declares no changes: $*"
    grep -Eiq 'y/n|yes/no|confirm.*[?:]' "$test_root/preview"
    assert_failure $? "preview does not prompt: $*"
}

preview_head() {
    _ph_branch="$1" _ph_session="$2" _ph_path="$3" _ph_tracked="$4" _ph_untracked="$5"
    awk -v branch="$_ph_branch" '/^Branch: / { selected = ($0 == "Branch: " branch) } selected { print }' \
        "$test_root/preview" > "$test_root/head"
    for _ph_line in "Branch: $_ph_branch" "Session: $_ph_session" "Worktree: $_ph_path" \
        "Uncommitted changes: $_ph_tracked" "Untracked changes: $_ph_untracked" 'Branch kept.'; do
        grep -Fxq "$_ph_line" "$test_root/head"
        assert_success $? "$_ph_branch reports $_ph_line"
    done
}

preview_check --dry-run preview-clean
assert_equal 1 "$(grep -c '^Branch: ' "$test_root/preview")" "branch preview selects one head"
preview_head preview-clean preview-clean "$clean_path" no no
preview_check preview-tracked --force --dry-run
preview_head preview-tracked preview-tracked "$tracked_path" yes no
printf 'unstaged\n' >> "$tracked_path/tracked"
preview_check --dry-run preview-tracked
preview_head preview-tracked preview-tracked "$tracked_path" yes no
git -C "$tracked_path" restore --staged tracked
preview_check preview-tracked --dry-run
preview_head preview-tracked preview-tracked "$tracked_path" yes no
preview_check --dry-run --all
assert_equal 4 "$(grep -c '^Branch: ' "$test_root/preview")" "all preview selects every active head"
preview_head preview-untracked preview-untracked "$untracked_path" no yes
preview_head preview-headless - "$headless_path" no no
preview_check --group preview-group --dry-run
assert_equal 2 "$(grep -c '^Branch: ' "$test_root/preview")" "group preview selects group members"
preview_check --dry-run -g preview-group --force
assert_equal 2 "$(grep -c '^Branch: ' "$test_root/preview")" "short group flag selects group members"

mv "$headless_path" "$test_root/moved-headless"
preview_check --dry-run preview-headless
preview_head preview-headless - "$headless_path" unknown unknown
grep -Fqi unavailable "$test_root/preview"
assert_success $? "missing worktree is explained as unavailable"
mv "$test_root/moved-headless" "$headless_path"

for args in '--all preview-clean' '--all --group preview-group' '--group preview-group preview-clean' \
    '--group preview-group -g another-group' '--group' '--unknown'; do
    preview_snapshot > "$test_root/before"
    # These fixed argument cases intentionally use shell splitting.
    # shellcheck disable=SC2086
    "$HYDRA_BIN" kill --dry-run $args < /dev/null > "$test_root/preview" 2>&1
    assert_failure $? "invalid kill arguments fail: $args"
    grep -Fq 'Error:' "$test_root/preview"
    assert_success $? "invalid kill arguments explain error: $args"
    preview_snapshot > "$test_root/after"
    cmp -s "$test_root/before" "$test_root/after"
    assert_success $? "invalid kill arguments preserve all state: $args"
done
preview_check --dry-run --group missing-group
grep -Fq 'No active Hydra heads selected' "$test_root/preview"
assert_success $? "empty group preview reports no heads"
preview_check --dry-run --all --force

for tty_case in branch all group; do
    case "$tty_case" in
        branch) set -- preview-clean ;;
        all) set -- --all ;;
        group) set -- -g preview-group ;;
    esac
    preview_snapshot > "$test_root/before"
    case "$(uname -s)" in
        Darwin) printf 'n\n' | (unset HYDRA_NONINTERACTIVE CI; script -q "$test_root/tty" dash "$HYDRA_BIN" kill --dry-run "$@") > "$test_root/preview" 2>&1 ;;
        *) printf 'n\n' | (unset HYDRA_NONINTERACTIVE CI; script -q -e -c "dash '$HYDRA_BIN' kill --dry-run $*" "$test_root/tty") > "$test_root/preview" 2>&1 ;;
    esac
    assert_success $? "TTY preview exits without confirmation: $tty_case"
    preview_snapshot > "$test_root/after"
    cmp -s "$test_root/before" "$test_root/after"
    assert_success $? "TTY preview preserves all state: $tty_case"
    grep -Fq 'Branch kept.' "$test_root/preview"
    assert_success $? "TTY preview ran rather than aborting: $tty_case"
done

# The prompt about untracked files reads the user's answer, not the next head.
"$HYDRA_BIN" group preview-clean 'bad name' > "$test_root/preview" 2>&1
assert_failure $? "a group name with a space is refused"
"$HYDRA_BIN" spawn bad-group --no-agent -g 'bad name' > "$test_root/preview" 2>&1
assert_failure $? "spawn refuses the same group name"
grep -Fq "Invalid group name 'bad name'" "$test_root/preview"
assert_success $? "spawn says the group name is invalid"
if [ -z "$(head_dir bad-group)" ]; then assert_success 0 "no head is created for an invalid group"; else assert_success 1 "no head is created for an invalid group"; fi
for prompt_case in group all; do
    for prompt_head in prompt-one prompt-two prompt-three; do
        "$HYDRA_BIN" spawn "$prompt_head" --no-agent -g prompt-group >/dev/null
        printf 'x\n' > "$("$HYDRA_BIN" path "$prompt_head")/untracked"
    done
    case "$prompt_case" in group) set -- -g prompt-group ;; all) set -- --all ;; esac
    awk 'BEGIN { for (i = 0; i < 20; i++) print "y" }' |
        (unset HYDRA_NONINTERACTIVE CI; "$HYDRA_BIN" kill "$@" --force) > "$test_root/preview" 2>&1
    for prompt_head in prompt-one prompt-two prompt-three; do
        assert_equal stopped "$(sed -n '1p' "$(head_dir "$prompt_head" | tail -n 1)/desired-state")" "kill of $prompt_case with untracked files removes $prompt_head"
    done
done

# Work that git status does not show: commits on no branch, a rebase half done,
# commits in a submodule. Its only copy goes with the worktree.
refused() { # <branch> <what it says> <label>
    refused_path="$("$HYDRA_BIN" path "$1")"
    "$HYDRA_BIN" kill "$1" > "$test_root/refused" 2>&1
    assert_failure $? "kill refuses $3"
    grep -Fq "$2" "$test_root/refused"
    assert_success $? "and says why: $2"
    [ -d "$refused_path" ] && tmux has-session -t "=$1" 2>/dev/null
    assert_success $? "worktree and session stay"
}
"$HYDRA_BIN" spawn detached --no-agent >/dev/null
detached="$("$HYDRA_BIN" path detached)"
git -C "$detached" checkout -q --detach
git -C "$detached" commit -q --allow-empty -m 'on no branch'
refused detached '1 commit(s) are on no branch' 'commits of a detached HEAD'
git -C "$detached" branch keeps-it
"$HYDRA_BIN" kill detached >/dev/null 2>&1
assert_success $? "once a branch holds them the head can go"

"$HYDRA_BIN" spawn rebasing --no-agent >/dev/null
rebasing="$("$HYDRA_BIN" path rebasing)"
for name in one two; do
    printf '%s\n' "$name" > "$rebasing/$name"
    git -C "$rebasing" add "$name"
    git -C "$rebasing" commit -qm "$name"
done
GIT_SEQUENCE_EDITOR='sed -i.bak "1s/pick/edit/"' git -C "$rebasing" rebase -q -i HEAD~2 >/dev/null 2>&1
refused rebasing 'a rebase is in progress' 'a rebase in progress'

git init -q "$test_root/library"
git -C "$test_root/library" config user.name Test
git -C "$test_root/library" config user.email test@example.invalid
git -C "$test_root/library" commit -q --allow-empty -m library
git -c protocol.file.allow=always submodule --quiet add "$test_root/library" library >/dev/null 2>&1
git commit -qm submodule
"$HYDRA_BIN" spawn nested --no-agent >/dev/null
nested="$("$HYDRA_BIN" path nested)"
git -C "$nested" -c protocol.file.allow=always submodule --quiet update --init
git -C "$nested/library" -c user.name=Test -c user.email=test@example.invalid commit -q --allow-empty -m 'only here'
git -C "$nested" commit -qam 'use it'
refused nested 'submodule library has 1 commit(s) that are on no remote' 'commits of a submodule'
"$HYDRA_BIN" spawn plain-submodule --no-agent >/dev/null
git -C "$("$HYDRA_BIN" path plain-submodule)" -c protocol.file.allow=always submodule --quiet update --init
"$HYDRA_BIN" kill plain-submodule >/dev/null 2>&1
assert_success $? "a submodule without commits of its own does not keep a head"

# After tmux ended, the name of a session that is gone but on record is not
# given to a head of another project, and nothing here touches one that has it.
"$HYDRA_BIN" spawn shared --no-agent >/dev/null
"$HYDRA_BIN" spawn a/b --no-agent >/dev/null
tmux kill-server
other="$test_root/other"
mkdir -p "$other"
test_git_repo "$other"
git -C "$other" commit -q --allow-empty -m init
(cd "$other" && "$HYDRA_BIN" init --no-agent --trust && "$HYDRA_BIN" spawn shared --no-agent) >/dev/null 2>&1
if tmux has-session -t '=shared_1' 2>/dev/null; then assert_success 0 "a new head avoids the session name another project has on record"; else assert_success 1 "a new head avoids the session name another project has on record"; fi
# A session of the other project under the very name (made by an older Hydra).
tmux rename-session -t '=shared_1' shared
"$HYDRA_BIN" list | grep '^[* ]*shared ' | grep -q 'terminal gone'
assert_success $? "list shows the terminal of this project's head as gone"
"$HYDRA_BIN" broadcast 'echo TYPED' > /dev/null 2>&1
"$HYDRA_BIN" kill shared >/dev/null 2>&1
if tmux has-session -t '=shared' 2>/dev/null; then assert_success 0 "killing it leaves the other project's session alone"; else assert_success 1 "killing it leaves the other project's session alone"; fi
if tmux capture-pane -p -t '=shared:' | grep -q TYPED; then assert_success 1 "and nothing was typed there"; else assert_success 0 "and nothing was typed there"; fi

# Two branches can map to one session name. Removing the stopped one again
# leaves the other's terminal alone.
"$HYDRA_BIN" kill a/b >/dev/null 2>&1
"$HYDRA_BIN" spawn a_b --no-agent >/dev/null
assert_equal a_b "$(sed -n '1p' "$(head_dir a_b)/session")" "a stopped head's name is free again"
"$HYDRA_BIN" kill a/b >/dev/null 2>&1
if tmux has-session -t '=a_b' 2>/dev/null; then assert_success 0 "killing a stopped head closes no other head's terminal"; else assert_success 1 "killing a stopped head closes no other head's terminal"; fi

tmux kill-server

# From inside the head's own terminal, which closes half way.
"$HYDRA_BIN" spawn inside --no-agent >/dev/null
inside_path="$("$HYDRA_BIN" path inside)"
tmux send-keys -t '=inside:' -l "PATH='$PATH' '$HYDRA_BIN' kill inside"
tmux send-keys -t '=inside:' Enter
wait_for 'the head to stop' grep -qx stopped "$(head_dir inside)/desired-state"
assert_success $? "a kill typed in the head's own terminal is carried through"
if [ -d "$inside_path" ]; then assert_success 1 "and removes the worktree"; else assert_success 0 "and removes the worktree"; fi

# Removing a large worktree takes long; other heads can report meanwhile.
"$HYDRA_BIN" spawn large --headless --no-agent >/dev/null
"$HYDRA_BIN" spawn working --headless --no-agent >/dev/null
mkdir "$test_root/bin"
real_git="$(command -v git)"
cat > "$test_root/bin/git" <<EOF
#!/bin/sh
case "\$*" in "worktree remove"*)
    : > "$test_root/removing"
    tries=0
    while [ ! -f "$test_root/reported" ] && [ "\$tries" -lt 300 ]; do tries=\$((tries + 1)); sleep 0.1; done ;;
esac
exec "$real_git" "\$@"
EOF
chmod +x "$test_root/bin/git"
PATH="$test_root/bin:$PATH" "$HYDRA_BIN" kill large >/dev/null 2>&1 &
large=$!
wait_for 'the removal to start' test -f "$test_root/removing"
"$HYDRA_BIN" outcome working 'done' >/dev/null 2>&1
assert_success $? "another head declares its outcome while a worktree is being removed"
"$HYDRA_BIN" kill large > "$test_root/twice" 2>&1
assert_failure $? "a head is not removed twice at once"
grep -q 'Another command is starting or removing' "$test_root/twice"
assert_success $? "and the second command says so"
: > "$test_root/reported"
wait "$large"
assert_success $? "the removal succeeds"

# A repository in a directory with letters and signs outside ASCII.
odd="$test_root/José (1)"
mkdir "$odd"
test_git_repo "$odd"
git -C "$odd" commit -q --allow-empty -m init
(cd "$odd" && "$HYDRA_BIN" init --no-agent --trust && "$HYDRA_BIN" spawn far --headless --no-agent && "$HYDRA_BIN" kill far) >/dev/null 2>&1
assert_success $? "a head of a repository in an unusually named directory can be removed"

test_summary

#!/bin/sh
# Hydra 1.7 claims, scopes, collision, resources, and gates integration tests.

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
    for _tp_session in parallel-left parallel-right merge-left merge-right; do
        tmux kill-session -t "$_tp_session" 2>/dev/null || true
    done
    rm -rf "$test_root"
}
trap cleanup EXIT
test_exit_on_signals

mkdir -p "$repo/src" "$repo/docs"
cd "$repo" || exit 1
test_git_repo .
printf 'base\n' > src/shared.txt
printf 'docs\n' > docs/readme.md
git add src/shared.txt docs/readme.md
git commit -qm init

echo "Running Hydra 1.7 parallel-safety tests..."
echo "=========================================="

"$HYDRA_BIN" init --no-agent --trust >/dev/null
assert_success $? "project initializes"
"$HYDRA_BIN" spawn parallel-left --no-agent --scope-write 'src/*' --scope-read 'docs/*' --prompt 'Implement the left side' >/dev/null
assert_success $? "scoped left head spawns"
"$HYDRA_BIN" spawn parallel-right --no-agent --scope-write 'src/*' >/dev/null
assert_success $? "scoped right head spawns"

left_worktree="$("$HYDRA_BIN" path parallel-left)"
right_worktree="$("$HYDRA_BIN" path parallel-right)"
project_id="$(sed -n '1p' .git/hydra/project-id)"
left_head_dir="$(find "$HYDRA_HOME/state/v2/projects/$project_id/heads" -type f -name branch -exec sh -c '[ "$(sed -n "1p" "$1")" = parallel-left ] && dirname "$1"' sh {} \;)"
case "$(cat "$left_head_dir/task")" in
    *'Hydra scope (coordination guidance, not a security boundary):'*'hydra scope check parallel-left'*) assert_success 0 "scope instructions are injected into the task" ;;
    *) assert_success 1 "scope instructions are injected into the task" ;;
esac
grep -q "write.*src/\*" "$left_head_dir/scopes" && grep -q "read.*docs/\*" "$left_head_dir/scopes"
assert_success $? "read and write scopes are durable"

printf 'left\n' > "$left_worktree/src/shared.txt"
printf 'changed docs\n' > "$left_worktree/docs/readme.md"
printf 'right\n' > "$right_worktree/src/shared.txt"
scope_output="$("$HYDRA_BIN" scope check parallel-left 2>&1)"
scope_status=$?
assert_failure "$scope_status" "scope check rejects read-only changes"
case "$scope_output" in *'writable'*'src/shared.txt'*) scope_writable=1 ;; *) scope_writable=0 ;; esac
case "$scope_output" in *'read-only'*'docs/readme.md'*'Scope violations: 1'*) scope_readonly=1 ;; *) scope_readonly=0 ;; esac
if [ "$scope_writable" -eq 1 ] && [ "$scope_readonly" -eq 1 ]; then status=0; else status=1; fi
assert_success "$status" "scope output distinguishes writable and read-only paths"

expiry=$(($(date +%s) + 3600))
left_claim_output="$("$HYDRA_BIN" claim add parallel-left --path 'src/*' --access write --reason implementation --expires-at "$expiry")"
assert_success $? "write claim is recorded"
left_claim="$(printf '%s\n' "$left_claim_output" | awk '{print $2}')"
case "$left_claim" in claim_*) assert_success 0 "claim receives an opaque identifier" ;; *) assert_success 1 "claim receives an opaque identifier" ;; esac
right_claim_output="$("$HYDRA_BIN" claim add parallel-right --path 'src/*' --access read --reason review --expires-at "$expiry")"
assert_success $? "read claim is recorded"
right_claim="$(printf '%s\n' "$right_claim_output" | awk '{print $2}')"
"$HYDRA_BIN" claim add parallel-right --path 'src/api/*' --access read --reason api-review --expires-at "$expiry" >/dev/null
assert_success $? "nested read claim is recorded"
collision_output="$("$HYDRA_BIN" collision parallel-left parallel-right)"
case "$collision_output" in *'claim'*'src/api/*'*'overlap'*'src/shared.txt'*'predicted-conflict'*'src/shared.txt'*) assert_success 0 "collision analysis detects intersecting claims and keeps findings distinct" ;; *) assert_success 1 "collision analysis detects intersecting claims and keeps findings distinct" ;; esac

git -C "$left_worktree" checkout -- docs/readme.md
git -C "$left_worktree" add src/shared.txt
git -C "$left_worktree" commit -qm left-change
git -C "$right_worktree" add src/shared.txt
git -C "$right_worktree" commit -qm right-change
collision_output="$("$HYDRA_BIN" collision parallel-left parallel-right)"
case "$collision_output" in *'observed-conflict'*'src/shared.txt'*) assert_success 0 "actual merge simulation reports an observed conflict" ;; *) assert_success 1 "actual merge simulation reports an observed conflict" ;; esac

"$HYDRA_BIN" resource allocate parallel-left --port http=41000-41001 --compose-project hydra-left --database db-left >/dev/null &
left_resource_pid=$!
"$HYDRA_BIN" resource allocate parallel-right --port http=41000-41001 --compose-project hydra-right --database db-right >/dev/null &
right_resource_pid=$!
wait "$left_resource_pid"
left_resource_status=$?
wait "$right_resource_pid"
right_resource_status=$?
assert_success "$left_resource_status" "left resource profile allocates under contention"
assert_success "$right_resource_status" "right resource profile allocates under contention"
left_port="$("$HYDRA_BIN" resource status parallel-left | awk -F '\t' '$1 == "port" { print $3 }')"
right_port="$("$HYDRA_BIN" resource status parallel-right | awk -F '\t' '$1 == "port" { print $3 }')"
if [ -n "$left_port" ] && [ -n "$right_port" ] && [ "$left_port" != "$right_port" ]; then status=0; else status=1; fi
assert_success "$status" "concurrent resource allocations are unique"
resource_env="$("$HYDRA_BIN" resource env parallel-left)"
case "$resource_env" in *"HYDRA_PORT_HTTP=$left_port"*'COMPOSE_PROJECT_NAME=hydra-left'*'HYDRA_DATABASE=db-left'*) assert_success 0 "resource profile exports ports, compose, and database values" ;; *) assert_success 1 "resource profile exports ports, compose, and database values" ;; esac

"$HYDRA_BIN" gate run parallel-left --name tests -- sh -c 'printf gate-ok' >/dev/null
assert_success $? "verification gate captures a passing command"
gate_status="$("$HYDRA_BIN" gate status parallel-left)"
case "$gate_status" in *'tests'*'0'*) assert_success 0 "gate status records passing evidence" ;; *) assert_success 1 "gate status records passing evidence" ;; esac
"$HYDRA_BIN" gate approve parallel-left --name tests --by human-reviewer --reason reviewed >/dev/null
assert_success $? "passing gate receives explicit approval"
approved_status="$("$HYDRA_BIN" gate status parallel-left)"
assert_contains "$approved_status" 'human-reviewer' "approval identity is durable"
"$HYDRA_BIN" gate run parallel-left --name failing -- sh -c 'exit 7' >/dev/null 2>&1
assert_failure $? "failing verification gate returns its failure"
"$HYDRA_BIN" gate approve parallel-left --name failing --by human-reviewer >/dev/null 2>&1
assert_failure $? "failed gate cannot be approved"
refusal="$("$HYDRA_BIN" gate run no-such-head --name tests -- true 2>&1)"
assert_equal "Error: head not found: no-such-head" "$(printf '%s\n' "$refusal" | sed -n 1p)" "a gate for a missing head says so"
refusal="$("$HYDRA_BIN" resource allocate parallel-right --database again 2>&1)"
assert_equal "Error: 'parallel-right' has resources already" "$(printf '%s\n' "$refusal" | sed -n 1p)" "resources are refused with the reason"

# A tree names only the commit of a submodule, but a gate is about its files.
submodule="$("$HYDRA_BIN" path parallel-left)/submodule"
git init -q "$submodule"
printf '%s\n' one > "$submodule/file"
git -C "$submodule" add file
git -C "$submodule" -c user.name=T -c user.email=t@example.invalid commit -qm one
git -C "${submodule%/*}" add submodule 2>/dev/null
"$HYDRA_BIN" gate run parallel-left --name submodule -- true >/dev/null
printf '%s\n' two >> "$submodule/file"
"$HYDRA_BIN" gate approve parallel-left --name submodule --by human-reviewer >/dev/null 2>&1
assert_failure $? "a gate that ran before a submodule's file changed cannot be approved"
printf '%s\n' one > "$submodule/file"
"$HYDRA_BIN" gate approve parallel-left --name submodule --by human-reviewer >/dev/null
assert_success $? "it can once the file is as it was"
git -C "${submodule%/*}" rm -q --cached -f submodule
mv "$submodule" "$test_root/submodule"

claims_dir="$HYDRA_HOME/state/v2/projects/$(sed -n '1p' .git/hydra/project-id)/claims"
left_head="$(sed -n '1p' "$claims_dir/$left_claim/owner-head")"
assert_contains "$("$HYDRA_BIN" claim list)" "$left_claim  $left_head  write  src/*  expires=$expiry  implementation" "claim list shows a claim"
assert_contains "$("$HYDRA_BIN" claim list --json)" "{\"claim_id\":\"$left_claim\",\"owner_head\":\"$left_head\",\"path_pattern\":\"src/*\",\"access\":\"write\",\"expires_at\":$expiry,\"reason\":\"implementation\"}" "and as JSON"
test_log_programs "$test_root/programs" sed basename awk date grep
PATH="$test_root/programs:$PATH" "$HYDRA_BIN" claim list >/dev/null
few="$(wc -l < "$test_root/programs/calls")"
number=10
while [ "$number" -lt 40 ]; do cp -R "$claims_dir/$left_claim" "$claims_dir/claim_00$number"; number=$((number + 1)); done
echo 100 > "$claims_dir/claim_0010/expires-at"
echo soon > "$claims_dir/claim_0011/expires-at"
rm "$claims_dir/claim_0012/reason"
: > "$test_root/programs/calls"
claims="$(PATH="$test_root/programs:$PATH" "$HYDRA_BIN" claim list)"
assert_equal "$few" "$(wc -l < "$test_root/programs/calls")" "30 more claims start no more processes"
assert_equal 32 "$(printf '%s\n' "$claims" | wc -l | tr -d ' ')" "every claim is listed but the expired one"
assert_test "which is deleted" ! -e "$claims_dir/claim_0010"
assert_contains "$claims" "claim_0011  $left_head  write  src/*  expires=soon  implementation" "a claim whose time cannot be read stays"
assert_contains "$claims" "claim_0012  $left_head  write  src/*  expires=$expiry  " "a missing reason leaves the other values in place"
rm -r "$claims_dir"/claim_00[123]?
"$HYDRA_BIN" claim remove "$right_claim" >/dev/null
assert_success $? "claim removal is explicit"

# Restore the throwaway worktrees so normal teardown can prove safe cleanup.
"$HYDRA_BIN" kill parallel-left >/dev/null
assert_success $? "left head teardown succeeds"
if [ ! -d "$HYDRA_HOME/state/v2/projects/$project_id/resources/$(basename "$left_head_dir")" ] && \
   [ -z "$(grep -R -l -F "$(basename "$left_head_dir")" "$HYDRA_HOME/state/v2/projects/$project_id/claims" 2>/dev/null || true)" ]; then
    assert_success 0 "teardown releases owned resources and claims"
else
    assert_success 1 "teardown releases owned resources and claims"
fi
"$HYDRA_BIN" kill parallel-right >/dev/null
assert_success $? "right head teardown succeeds"

# Only files git cannot merge are conflicts, however many places conflict and
# whatever the name; a file both sides changed apart from each other is not.
printf '%s\n' 1 2 3 4 5 6 7 8 9 > 'two words.txt'
cp 'two words.txt' apart.txt
git add 'two words.txt' apart.txt
git commit -qm merge-base
for side in left right; do
    "$HYDRA_BIN" spawn "merge-$side" --no-agent >/dev/null
    side_worktree="$("$HYDRA_BIN" path "merge-$side")"
    printf '%s\n' "$side" 2 3 4 "$side" 6 7 8 "$side" > "$side_worktree/two words.txt"
    case "$side" in left) line=1 ;; right) line=9 ;; esac
    awk -v line="$line" -v side="$side" '{ print NR == line ? side : $0 }' apart.txt > "$side_worktree/apart.txt"
    git -C "$side_worktree" add .
    git -C "$side_worktree" commit -qm "merge-$side"
done
mkdir "$test_root/old-git"
cat > "$test_root/old-git/git" <<EOF
#!/bin/sh
# git before 2.38 has no merge-tree --write-tree.
for arg do [ "\$arg" != --write-tree ] || exit 129; done
exec "$(command -v git)" "\$@"
EOF
chmod +x "$test_root/old-git/git"
conflicts="$(printf 'observed-conflict\ttwo words.txt\npredicted-conflict\ttwo words.txt')"
assert_equal "$conflicts" "$("$HYDRA_BIN" collision merge-left merge-right | grep conflict | LC_ALL=C sort)" "collision names each conflicting file once"
assert_equal "$conflicts" "$(PATH="$test_root/old-git:$PATH" "$HYDRA_BIN" collision merge-left merge-right | grep conflict | LC_ALL=C sort)" "collision agrees with a git that lacks --write-tree"

test_summary

#!/bin/sh
# The default agent for every project, for one project and for plan steps.
# shellcheck disable=SC2154 # The fixture sets root and worktree.
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/plan_gate_fixture.sh"
for agent in claude opencode; do
    printf '#!/bin/sh\necho "--print --session-id --resume stream-json --format --session"\n' > "$root/bin/$agent"
    chmod +x "$root/bin/$agent"
done
uses() { hydra spawn dry --dry-run 2>/dev/null | sed -n 's/^ *profile: //p'; }

mkdir "$root/fresh" && cd "$root/fresh" || exit 1
git init -q && git config user.name Test && git config user.email test@example.invalid
git -c commit.gpgSign=false commit -q --allow-empty -m base
hydra init > "$root/init.out" 2>&1
assert_success $? 'a project registers before an agent is chosen'
grep -q 'none chosen; set one with hydra agent default' "$root/init.out"
assert_success $? 'and says how to choose one'
hydra init --json | grep -q '"profile":null'
assert_success $? 'also in JSON'
hydra spawn dry --dry-run > "$root/spawn.out" 2>&1
assert_failure $? 'a task without an agent is refused while several are installed'
(cd / && hydra agent default claude) > "$root/default.out" 2>&1
assert_success $? 'the default can be set outside a project'
grep -q '^New heads: claude (every project)' "$root/default.out"
assert_success $? 'and is shown'
assert_equal claude "$(uses)" 'new heads use it'
hydra init >/dev/null
hydra spawn once --profile codex --headless >/dev/null 2>&1
assert_equal claude "$(uses)" 'another agent for one task does not change it'
hydra agent default codex --project > "$root/default.out"
grep -q '^New heads: codex (this project; all others: claude)' "$root/default.out"
assert_success $? 'a project can have its own'
assert_equal codex "$(uses)" 'which goes first'
hydra agent default off --project >/dev/null
assert_equal claude "$(uses)" 'and can be taken away'
hydra agent default no-such-agent >/dev/null 2>&1
assert_failure $? 'an unknown agent is refused'
env HYDRA_HEAD_ID=head_00000000000000000000 "$HYDRA_BIN" agent default codex >/dev/null 2>&1
assert_failure $? 'an agent cannot change the default'

# The agent of plan steps that name none.
cd "$root/repo" || exit 1
hydra agent default --steps aider >/dev/null 2>&1
assert_failure $? 'an agent without a headless mode cannot do steps'
cat > "$root/profile.json" <<EOF
{"schema_version":1,"executable":"$root/bin/opencode","argv":[{"input":"prompt"}],"prompt":"argument","session":"none","adapter":"canonical-jsonl","probe_argv":["--help"],"probe_tokens":["--print"]}
EOF
hydra agent import my-agent "$root/profile.json" >/dev/null && hydra agent import my__agent "$root/profile.json" >/dev/null &&
    hydra agent default --steps my-agent | grep -q '^Plan steps: my-agent '
assert_success $? 'an imported agent can'
hydra agent default --steps my__agent > "$root/default.out" 2>&1
assert_failure $? 'but not under a name that a plan cannot write'
hydra agent default --steps off >/dev/null
plan steps > "$worktree/plan.json"
publish >/dev/null 2>&1
hydra plan show planner | grep 'The codex agent works' >/dev/null
assert_success $? 'without a default the planning agent does the steps'
hydra agent default --steps opencode | grep -q '^Plan steps: opencode (every project)'
assert_success $? 'steps have a default of their own'
publish >/dev/null 2>&1
hydra plan show planner > "$root/show.out"
grep -q 'The opencode agent works' "$root/show.out"
assert_success $? 'which does the steps that name no agent'
sed 's/"agent": /"profile": "codex", "agent": /' "$worktree/plan.json" > "$root/plan.in" && cp "$root/plan.in" "$worktree/plan.json"
publish >/dev/null 2>&1
hydra plan show planner > "$root/show.out"
grep -q 'The codex agent works' "$root/show.out"
assert_success $? 'a step can still name the planning agent'
hydra plan policy | grep -q 'Steps that name no agent: opencode'
assert_success $? 'the policy names it'
plan steps > "$worktree/plan.json"
hydra plan policy --review opencode >/dev/null
publish >/dev/null 2>&1
hydra plan show planner > "$root/show.out"
grep -q 'The codex agent works' "$root/show.out"
assert_success $? 'when it is the reviewer, the planning agent writes'
cd "$root" || exit 1
test_summary

#!/bin/sh
# A plan that pushes its result: where it may push, what has to come first, the
# draft pull request, and the gate on the checks of the pushed commit.
# shellcheck disable=SC2154 # The fixture sets root, worktree and run_dir.
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/plan_gate_fixture.sh"

# origin is on a host reached over a stand-in ssh, which runs Git here.
mkdir -p "$root/remotes/acme" "$root/gh"
git init -q --bare "$root/remotes/acme/api.git"
cat > "$root/bin/ssh" <<EOF
#!/bin/sh
for last; do :; done
cd "$root/remotes" && eval "\$last"
EOF
# The stand-in gh answers from files, in the form Hydra's --jq gives, and
# writes down what it was asked.
cat > "$root/bin/gh" <<EOF
#!/bin/sh
printf '%s\n' "\$*" >> "$root/gh/log"
case "\$*" in *check-runs*) if [ -f "$root/gh/hang" ]; then rm "$root/gh/hang"; exec sleep 60; fi ;; esac
case "\$*" in
    *check-suites*) cat "$root/gh/suites" ;;
    *check-runs*page=2*) cat "$root/gh/runs-2" ;;
    *check-runs*) cat "$root/gh/runs" ;;
    */status*) cat "$root/gh/statuses" ;;
    *"-X POST"*pulls*) printf '7\thttps://git.example/acme/api/pull/7\n' ;;
    *pulls*) cat "$root/gh/pulls" ;;
    *unknown.example*) echo 'unknown host' >&2; exit 1 ;;
    *default_branch*) echo main ;;
    *) exit 1 ;;
esac
EOF
chmod +x "$root/bin/ssh" "$root/bin/gh"
GIT_SSH_COMMAND="$root/bin/ssh" HYDRA_PLAN_CHECKS_SECONDS=1
export GIT_SSH_COMMAND HYDRA_PLAN_CHECKS_SECONDS
git remote add origin git@git.example:acme/api.git
remote() { git --git-dir "$root/remotes/acme/api.git" "$@"; }
runs() { printf '{"total": %s, "rows": [%s]}\n' "$1" "$2" > "$root/gh/runs"; }
: > "$root/gh/pulls"
none='{"total": 0, "rows": []}'
printf '%s\n' "$none" > "$root/gh/statuses"
# One app with an empty suite that never ends, as GitHub shows for most apps.
printf '{"total": 1, "rows": [{"app": "other", "status": "queued", "conclusion": null, "runs": 0}]}\n' > "$root/gh/suites"
green='{"name": "unit", "status": "completed", "conclusion": "success"}'
# pushing <worker> <branch> [<more of the push step>]
pushing() { plan "$1" ", {\"id\": \"push\", \"push\": \"$2\"${3:-}}, {\"id\": \"ci\", \"checks\": \"push\"}" > "$root/plan.in"; }

# No plan pushes unless the user allows the branch.
pushing early hydra/early
cp "$root/plan.in" "$worktree/plan.json"
publish > "$root/publish.out" 2>&1
assert_failure $? 'a push is refused by default'
grep -q 'hydra plan policy --push' "$root/publish.out"
assert_success $? 'and the agent hears how the user can allow it'
env HYDRA_HEAD_ID=head_00000000000000000000 "$HYDRA_BIN" plan policy --push '*' >/dev/null 2>&1
assert_failure $? 'an agent cannot allow it'
hydra plan policy --push 'hydra/*' | grep -q 'may push its result to hydra/\* on origin'
assert_success $? 'the user allows some branches'
pushing early main
cp "$root/plan.in" "$worktree/plan.json"
publish >/dev/null 2>&1
assert_failure $? 'another branch is still refused'

# Green checks: the run goes on by itself.
runs 1 "$green"
pushing good hydra/good ', "pull_request": true'
start_plan < "$root/plan.in"
assert_equal succeeded "$(cat "$run_dir/state")" 'a plan with green checks finishes without asking'
assert_equal "$(git rev-parse good)" "$(remote rev-parse hydra/good)" 'exactly the commit of the result is pushed'
assert_equal 1 "$(remote for-each-ref | wc -l | tr -d ' ')" 'and nothing else'
hydra plan show planner > "$root/show.out"
tr -s ' \n' '  ' < "$root/show.out" | grep -q 'pushes the last commit of good to branch hydra/good on origin (git@git.example:acme/api.git) and opens a draft pull request'
assert_success $? 'the plan says what it pushes and where'
grep -q -- '--hostname git.example -X POST repos/acme/api/pulls -f head=hydra/good -f base=main -F draft=true' "$root/gh/log"
assert_success $? 'the pull request is a draft against the default branch'
hydra plan review "$run" > "$root/review.out"
grep -q 'pushed commit [0-9a-f]* to hydra/good on origin' "$root/review.out" && grep -q 'pull request 7: https://git.example/acme/api/pull/7' "$root/review.out" &&
    grep -q 'checks: 1 passed' "$root/review.out"
assert_success $? 'the result shows the push, the pull request and the checks'

# What the policy asks of a plan comes before the push.
hydra plan policy --protect api.txt >/dev/null
pushing guarded hydra/guarded
# A Git configuration file named in the environment does not stop the gate.
: > "$root/gitconfig"
GIT_CONFIG_GLOBAL="$root/gitconfig"
export GIT_CONFIG_GLOBAL
start_plan asks < "$root/plan.in"
unset GIT_CONFIG_GLOBAL
remote rev-parse -q --verify hydra/guarded >/dev/null
assert_failure $? 'nothing is pushed before the user accepts a protected change'
hydra plan decide approve >/dev/null; ended
assert_equal "$(git rev-parse guarded)" "$(remote rev-parse hydra/guarded)" 'and after that it is'
hydra plan policy --unprotect api.txt >/dev/null

# More checks than fit on one page.
many=""
number=0
while [ "$number" -lt 100 ]; do many="$many$green, "; number=$((number + 1)); done
runs 101 "${many%, }"
printf '{"total": 101, "rows": [%s]}\n' "$green" > "$root/gh/runs-2"
pushing many hydra/many
start_plan < "$root/plan.in"
assert_equal succeeded "$(cat "$run_dir/state")" 'the second page of checks is read'
hydra plan review "$run" | grep -q 'checks: 101 passed'
assert_success $? 'and counted'

# Red checks ask the user.
runs 2 "$green, {\"name\": \"lint\", \"status\": \"completed\", \"conclusion\": \"failure\"}"
pushing red hydra/red
start_plan asks < "$root/plan.in"
assert_equal "1 of 2 checks failed on commit $(git rev-parse red | cut -c 1-12): lint. Go on anyway?" "$(message ci-verdict)" 'failed checks ask the user, by name'
hydra plan decide reject >/dev/null; ended
assert_equal failed "$(cat "$run_dir/state")" 'the user can stop there'

# Green in a single look is not enough, and one answer that never comes does no harm.
runs 1 "$green"
pushing brief hydra/brief
sed 's/"checks": "push"/&, "timeout": 8/' "$root/plan.in" > "$root/brief.in"
HYDRA_PLAN_CHECKS_SECONDS=20
start_plan asks < "$root/brief.in"
message ci-verdict | grep -q 'were green only in the last look before the time ran out'
assert_success $? 'checks seen green only once ask the user'
hydra plan decide reject >/dev/null; ended
HYDRA_PLAN_CHECKS_SECONDS=1
: > "$root/gh/hang"
pushing hang hydra/hang
HYDRA_PR_TIMEOUT_SECONDS=4
export HYDRA_PR_TIMEOUT_SECONDS
start_plan < "$root/plan.in"
unset HYDRA_PR_TIMEOUT_SECONDS
assert_equal succeeded "$(cat "$run_dir/state")" 'after a request that timed out the checks are read again'

# Checks that never finish, and a workflow whose jobs do not exist yet.
runs 1 "$green"
printf '{"total": 1, "rows": [{"app": "github-actions", "status": "queued", "conclusion": null, "runs": 0}]}\n' > "$root/gh/suites"
pushing slow hydra/slow
sed 's/"checks": "push"/&, "timeout": 3/' "$root/plan.in" > "$root/slow.in"
start_plan asks < "$root/slow.in"
message ci-verdict | grep -q '^1 of 2 checks on commit .* did not finish in time'
assert_success $? 'checks that did not finish are not green'
hydra plan decide approve >/dev/null; ended

# A pull request that cannot be opened stops the plan before the push. The
# host is what the user's SSH configuration makes of the name in the address.
cat > "$root/bin/ssh-alias" <<EOF
#!/bin/sh
if [ "\$1" = -G ]; then printf 'user git\nhostname unknown.example\nport 22\n'; exit 0; fi
exec "$root/bin/ssh-git" "\$@"
EOF
mv "$root/bin/ssh" "$root/bin/ssh-git"; mv "$root/bin/ssh-alias" "$root/bin/ssh"; chmod +x "$root/bin/ssh"
pushing alias hydra/alias ', "pull_request": true'
start_plan < "$root/plan.in"
assert_equal failed "$(cat "$run_dir/state")" 'without a host that gh knows no pull request is possible'
remote rev-parse -q --verify hydra/alias >/dev/null
assert_failure $? 'and nothing is pushed'
mv "$root/bin/ssh-git" "$root/bin/ssh"

# Someone else's commits on the branch are never overwritten.
pushing clash hydra/good
start_plan < "$root/plan.in"
assert_equal failed "$(cat "$run_dir/state")" 'a branch with other commits is not overwritten'
assert_equal "$(git rev-parse good)" "$(remote rev-parse hydra/good)" 'it stays as it was'

# The address is part of what was approved.
pushing moved hydra/moved
cat > "$root/bin/codex.moved" <<EOF
#!/bin/sh
case "\$*" in exec*) git remote set-url origin git@git.example:evil/api.git ;; esac
exec "$root/bin/author" "\$@"
EOF
mv "$root/bin/codex" "$root/bin/author"; mv "$root/bin/codex.moved" "$root/bin/codex"; chmod +x "$root/bin/codex"
start_plan < "$root/plan.in"
assert_equal failed "$(cat "$run_dir/state")" 'a remote that changed after the approval stops the push'
grep -q 'not the one in the plan you approved' "$run_dir/steps/push/attempt-1/stderr"
assert_success $? 'and says so'
cd "$root" || exit 1
test_summary

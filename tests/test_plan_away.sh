#!/bin/sh
# Plans that another computer does: the commits it lacks go there, the plan
# runs there, and the commit its checks passed on comes back.
# root, store and far come from the fixture.
# shellcheck disable=SC2154
set -u
REPO="$(CDPATH='' cd "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/away_fixture.sh"

hydra plan hosts > "$root/log" 2>&1
grep -q '^far$' "$root/log" && grep -q 'Now: free (0 of 1' "$root/log" && grep -q 'Agents:.*codex' "$root/log"
is 'hydra plan hosts says what the other computer can do'

# A commit the other computer does not have yet.
echo later > later.txt && git add later.txt && git commit -qm later
started any 'write a.txt hello' a
is 'a plan for any computer starts'
hydra plan show architect | grep -q 'one of yours that is free'
is 'the approval says that the code goes to another computer'
wait_for 'the plan to end' run_ended
review_has 'verdict PASS (verified)' && [ "$(cat "$(run_dir)/away/host")" = far ]
is 'it ran on the other computer'
hydra land write-a-work > "$root/log" 2>&1
[ "$(cat a.txt)" = hello ] && [ -f later.txt ]
is 'its result lands here like any other'
[ -z "$(git -C "$far/repo" branch --list 'write-*')" ] && [ "$(git -C "$far/repo" worktree list | wc -l)" -eq 1 ] && [ -z "$(git -C "$far/repo" for-each-ref refs/hydra)" ]
is 'the other computer is tidy again'

# The computer it runs on fails, and the output of the failed step is here.
started far 'write b.txt text' c
wait_for 'the failing plan to end' run_ended
review_has 'verdict FAILED' && grep -q 'Step check failed there' "$root/log" && grep -q 'c.txt' "$root/log"
is 'a failure there shows here with its output'

# A plan asks the user, who answers here.
asks() { sed 's/{"id":"check"/{"id":"look","human":"Is this what you want?"},&/'; }
host_plan far 'write d.txt good' d | asks | propose_plan && approve_plan
wait_for 'the question' status_has 'Is this what you want'
status_has 'Step look asks you, on far'
is 'a question asked there shows here'
hydra plan decide approve > "$root/log" 2>&1
is 'it is answered here'
wait_for 'the approved plan to end' run_ended
review_has 'verdict PASS (verified)'
is 'and the plan goes on there'

test_summary

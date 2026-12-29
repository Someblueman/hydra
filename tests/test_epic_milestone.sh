#!/bin/sh
# A milestone of an epic: when the parts it needs are done, an agent reviews
# whether the epic is on course. Its verdict lets the parts that need the
# milestone start, or holds them for the user.
# root, store and worktree come from the fixture.
# shellcheck disable=SC2154
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/epic_fixture.sh"

# The stand-in agent of the fixture, which keeps what it was told each time.
cat > "$root/bin/codex" <<AGENT
#!/bin/sh
case "\$*" in *--help*) printf 'Usage: codex exec [--json] resume\n'; exit 0 ;; esac
case "\${1:-}" in --version|-V) printf 'codex-cli 0.0.0-fixture\n'; exit 0 ;; esac
[ "\${1:-}" = exec ] || exec sleep 600
prompt="\$(cat)"
file="\$(printf '%s\n' "\$prompt" | sed -n 's/^write \([^ ]*\) .*/\1/p')"
mkdir -p "$root/told"
printf '%s\n' "\$prompt" > "$root/told/\$file"
printf '%s\n' "\$prompt" | sed -n 's/^write [^ ]* //p' > "\$file"
printf '{"type":"thread.started","thread_id":"stub"}\n{"type":"turn.started"}\n'
printf '{"type":"item.completed","item":{"type":"agent_message","text":"wrote %s"}}\n' "\$file"
printf '{"type":"turn.completed","usage":{"input_tokens":1,"output_tokens":1,"cached_input_tokens":0}}\n'
AGENT
hint() { hydra epic status "$1" | grep "^  $2 "; }

cat <<JSON | propose > "$root/out" 2>&1
{"epic":"epic-1","id":"bad","goal":"An app","parts":[{"id":"look","milestone":"Is it good?"}]}
JSON
assert_failure $? 'a milestone that needs no part is refused'
cat <<JSON | propose > "$root/out" 2>&1
{"epic":"epic-1","id":"app","goal":"An app","parts":[
{"id":"store","plan":$(plan 'write store.txt notes' store)},
{"id":"half","needs":["store"],"milestone":"Does the store hold what the screen will need?"},
{"id":"screen","needs":["half"],"plan":$(plan 'write screen.txt list' screen)},
{"id":"side","plan":$(plan 'write side.txt aside' side)}]}
JSON
assert_success $? 'an epic with a milestone is published' || cat "$root/out"
hydra epic show app > "$root/out" 2>&1
grep -q 'Milestone: Does the store hold what the screen will need?' "$root/out" && grep -q 'A milestone: an agent reviews here whether the epic is on course' "$root/out"
assert_success $? 'show says what the milestone asks and what happens there' || cat "$root/out"
accept app > "$root/out" 2>&1
assert_success $? 'and approved' || cat "$root/out"
wait_part app half planning
wait_part app side 'done'
assert_equal waiting "$(state app screen)" 'the part that needs the milestone waits, the one that does not goes on'
hint app half | grep -q 'an agent reviews whether the epic is on course: hydra switch app-half-review'
assert_success $? 'status says that an agent reviews the epic' || hydra epic status app
grep -q notes "$(hydra path app-half-review)/store.txt"
assert_success $? 'the review starts from what the epic has so far'
test_with HYDRA_TEST_ROOT="$REPO" fixture_epic review "$store" app "$(hydra path app-epic)" half > "$root/prompt"
grep -q 'What this milestone asks: Does the store hold what the screen will need?' "$root/prompt" && grep -q 'store (done, and in this worktree)' "$root/prompt" &&
    grep -q 'hydra epic steer half --off-course' "$root/prompt" && grep -q 'wrote store.txt' "$root/prompt"
assert_success $? 'the reviewer hears the question, the parts, what the needed part left and how to give its verdict' || cat "$root/prompt"

test_with HYDRA_HEAD_ID=head_other hydra epic steer half --on-course 'fine' > "$root/out" 2>&1
assert_failure $? 'an agent that does not review the milestone gives no verdict'
hydra epic steer store --on-course 'fine' > "$root/out" 2>&1
assert_failure $? 'a part with a plan takes no verdict'
test_with HYDRA_HEAD_ID="$(cat "$store/epics/app/parts/half/head")" hydra epic steer half --off-course 'The store keeps no dates, which the screen sorts by.' > "$root/out" 2>&1
assert_success $? 'the reviewing agent finds the epic off course' || cat "$root/out"
assert_equal failed "$(state app half)" 'which stops at the milestone'
hint app half | grep -q 'found the epic off course: The store keeps no dates, which the screen sorts by.; then hydra epic done half'
assert_success $? 'and status says why and what the user can do' || hydra epic status app
assert_equal waiting "$(state app screen)" 'the part that needs it stays where it is'
test_with HYDRA_HEAD_ID="$(cat "$store/epics/app/parts/half/head")" hydra epic steer half --on-course 'On second thought it is fine.' > "$root/out" 2>&1
assert_failure $? 'after that the reviewing agent cannot pass the milestone itself'
hydra epic replan half > "$root/out" 2>&1
assert_failure $? 'a milestone has no plan to make anew'
assert_equal failed "$(state app half)" 'and it stays stopped'

# The user changes what follows the milestone and publishes the epic again.
cat <<JSON | propose > "$root/out" 2>&1
{"epic":"epic-1","id":"app","goal":"An app","parts":[
{"id":"store","plan":$(plan 'write store.txt notes' store)},
{"id":"half","needs":["store"],"milestone":"Does the store hold what the screen will need?"},
{"id":"screen","needs":["half"],"plan":$(plan 'write screen.txt list' screen)},
{"id":"side","plan":$(plan 'write side.txt aside' side)},
{"id":"dates","needs":["half"],"plan":$(plan 'write dates.txt days' dates)}]}
JSON
assert_success $? 'an epic with a milestone can be published again once parts started' || cat "$root/out"
accept app > "$root/out" 2>&1
assert_success $? 'and approved again' || cat "$root/out"
assert_equal failed "$(state app half)" 'which leaves the verdict as it is'

hydra epic retry half > "$root/out" 2>&1
assert_success $? 'the user has it reviewed again' || cat "$root/out"
wait_part app half planning
hydra epic steer half --on-course 'The store holds titles and dates. DECISION is not needed; sort by date.' > "$root/out" 2>&1
assert_success $? 'the second review finds it on course' || cat "$root/out"
wait_part app screen 'done'
wait_part app dates 'done'
assert_equal 'done' "$(state app half)" 'the milestone is passed'
grep -q 'The review at the milestone half found the epic on course:' "$root/told/screen.txt" && grep -q 'The store holds titles and dates' "$root/told/screen.txt"
assert_success $? 'and the part that needs it hears what the review said' || cat "$root/told/screen.txt"
hydra epic notes app | grep -q 'The store holds titles and dates'
assert_success $? 'notes shows it too'
hydra epic steer half --on-course 'again' > "$root/out" 2>&1
assert_failure $? 'a milestone that is passed takes no further verdict'

test_summary

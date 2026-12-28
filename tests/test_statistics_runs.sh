#!/bin/sh
# The R, S, U and X rows of `hydra workflow statistics-data`: read from the
# run records by one hydra-fleet process however many runs there are, within
# the limits of the sample, and with every damaged, linked, oversized or
# unreadable field unknown on its own. The records are written here; no
# workflow runs.

root="$(cd "$(dirname "$0")/.." && pwd)"
# shellcheck disable=SC1091
. "$root/tests/helpers.sh"
base="$(test_mktemp_dir)"
trap 'chmod -R u+rwX "$base"; rm -rf "$base"' EXIT
test_exit_on_signals
export HYDRA_HOME="$base/home" HYDRA_NONINTERACTIVE=1 HYDRA_SKIP_AI=1
fleet="${HYDRA_FLEET_BIN:?HYDRA_FLEET_BIN is required: run via make test or make test-one T=statistics_runs}"
tab="$(printf '\t')"

echo "Testing the runs in the statistics feed..."

mkdir "$base/repo" "$base/bin"
cd "$base/repo" || exit 1
test_git_repo .
git commit -q --allow-empty -m base
"$root/bin/hydra" init --no-agent --trust >/dev/null 2>&1
assert_success $? "a project"
project="$(find "$HYDRA_HOME/state/v2/projects" -name 'project_*' -type d | sed -n 1p)"
runs="$project/workflows/runs"

# Every start of hydra-fleet and of dd is a line of $base/starts.
real_dd="$(command -v dd)"
printf '#!/bin/sh\necho "fleet $*" >> "%s/starts"\nexec "%s" "$@"\n' "$base" "$fleet" > "$base/bin/fleet"
printf '#!/bin/sh\necho dd >> "%s/starts"\nexec "%s" "$@"\n' "$base" "$real_dd" > "$base/bin/dd"
chmod +x "$base/bin/fleet" "$base/bin/dd"
feed() { PATH="$base/bin:$PATH" HYDRA_FLEET_BIN="$base/bin/fleet" "$root/bin/hydra" workflow statistics-data; }
# The rows after the header, tabs as spaces.
rows() { feed 2>/dev/null | sed 1d | tr '\t' ' '; }
put() { printf '%s\n' "$2" > "$1"; }

# Usage: run <id> [step...] : a run that succeeded, with its steps
run() {
    dir="$runs/$1"; id="$1"; shift
    mkdir -p "$dir/steps"
    put "$dir/run-id" "$id"; put "$dir/state" succeeded; put "$dir/workflow-id" flow; put "$dir/project-id" p
    put "$dir/created-at" 2026-12-26T10:00:00Z; put "$dir/started-at" 100; put "$dir/completed-at" 200; put "$dir/recovery-count" 0
    printf '{"schema_version":1,"sequence":1,"occurred_at":"t","run_id":"%s","step_id":null,"type":"run.created","detail":""}\n' "$id" > "$dir/events.jsonl"
    chmod 0600 "$dir/events.jsonl" "$dir/run-id"
    chmod 0700 "$dir"
    printf 'workflow\tflow\t1\n' > "$dir/graph.tsv"
    for step in "$@"; do
        printf 'step\t%s\texec\t-\t0\n' "$step" >> "$dir/graph.tsv"
        mkdir -p "$dir/steps/$step/attempt-1"
        put "$dir/steps/$step/attempts" 1; put "$dir/steps/$step/state" succeeded; put "$dir/steps/$step/started-at" 110
        put "$dir/steps/$step/initial-ready-at" 105; put "$dir/steps/$step/initial-started-at" 110
        put "$dir/steps/$step/attempt-1/completed-at" 150
    done
}
clear_runs() { chmod -R u+rwX "$runs" 2>/dev/null; rm -rf "$runs"; }

# ---- one process, however many runs ----
run run_01 build check
assert_equal "R run_01 flow succeeded p 2026-12-26T10:00:00Z complete 100 200 - 0 0 - 0 -
S run_01 build exec succeeded 1 110 150 105 110
S run_01 check exec succeeded 1 110 150 105 110
Z 1 2 0" "$(rows)" "a run and its steps"
i=10
while [ "$i" -lt 30 ]; do run "run_$i" build check; i=$((i + 1)); done
: > "$base/starts"
assert_equal "Z 21 42 0" "$(rows | tail -n 1)" "21 runs of two steps"
assert_equal 1 "$(grep -c '^fleet' "$base/starts")" "are read by one hydra-fleet process"
assert_equal 0 "$(grep -c '^dd' "$base/starts")" "and none per field"

# ---- each field on its own ----
clear_runs
run run_01 build
long="$(printf '%0255d' 0)"
put "$runs/run_01/workflow-id" "$long"
printf '%0256d' 0 > "$runs/run_01/project-id"
printf 'two\nlines\twith a tab\n' > "$runs/run_01/created-at"
printf 'a\tb\n' > "$runs/run_01/started-at"
printf 'a\r\n' > "$runs/run_01/completed-at"
: > "$runs/run_01/steps/build/state"
printf '\n1\n' > "$runs/run_01/steps/build/started-at"
rm "$runs/run_01/steps/build/initial-ready-at"
mv "$runs/run_01/steps/build/initial-started-at" "$runs/run_01/kept"
ln -s "$runs/run_01/kept" "$runs/run_01/steps/build/initial-started-at"
rm "$runs/run_01/steps/build/attempt-1/completed-at"
mkdir "$runs/run_01/steps/build/attempt-1/completed-at"
assert_equal "R run_01 $long succeeded - two complete - - - 0 0 - 0 -
S run_01 build exec - 1 - - - -
Z 1 1 0" "$(rows)" "too long, more lines, control characters, empty, missing, linked and a directory"
if [ "$(id -u)" -ne 0 ]; then
    clear_runs
    run run_01 build; run run_02 build
    chmod 0 "$runs/run_01/started-at" "$runs/run_01/steps/build/state" "$runs/run_02/graph.tsv"
    assert_equal "R run_01 flow succeeded p 2026-12-26T10:00:00Z complete - 200 - 0 0 - 0 -
S run_01 build exec - 1 110 150 105 110
R run_02 flow succeeded p 2026-12-26T10:00:00Z complete 100 200 - 0 0 - 0 -
X Recorded steps unavailable
Z 2 1 0" "$(rows)" "an unreadable field is unknown, and the rest is still there"
fi

# ---- which runs and steps are shown ----
clear_runs
run run_01 linked early
mv "$runs/run_01/steps/linked" "$runs/run_01/elsewhere"; ln -s ../elsewhere "$runs/run_01/steps/linked"
mv "$runs/run_01/steps/early/attempt-1" "$runs/run_01/steps/early/kept"; ln -s kept "$runs/run_01/steps/early/attempt-1"
printf 'step\tNot_one\texec\nstep\t\tearly\t\tapproval\t\nstep\tlast\texec' >> "$runs/run_01/graph.tsv"
run run_02 build; mv "$runs/run_02/steps" "$runs/run_02/kept"; ln -s kept "$runs/run_02/steps"
run run_03 build; rm "$runs/run_03/graph.tsv"
run run_04 build; mv "$runs/run_04" "$runs/other"; ln -s other "$runs/run_04"
run run_0z
ln -s nowhere "$runs/run_05"
: > "$runs/run_06"
assert_equal "R run_01 flow succeeded p 2026-12-26T10:00:00Z complete 100 200 - 0 0 - 0 -
X Skipped symlinked step
S run_01 early exec succeeded 1 110 - 105 110
X Skipped invalid step ID
S run_01 early approval succeeded 1 110 - 105 110
R run_02 flow succeeded p 2026-12-26T10:00:00Z complete 100 200 - 0 0 - 0 -
X Recorded steps unavailable
R run_03 flow succeeded p 2026-12-26T10:00:00Z partial 100 200 - 0 0 - 0 -
X Recorded steps unavailable
X Skipped symlinked run
X Skipped invalid run ID
Z 3 2 0" "$(rows)" "links are not followed, and names that are none of Hydra's are skipped"

# ---- a run that goes on, and what was verified ----
clear_runs
sleep 300 &
owner=$!
trap 'kill "$owner" 2>/dev/null; chmod -R u+rwX "$base"; rm -rf "$base"' EXIT
for id in run_01 run_02 run_03 run_04; do
    run "$id"
    put "$runs/$id/state" running; put "$runs/$id/owner-pid" "$owner"; put "$runs/$id/heartbeat-at" "$(date +%s)"
done
put "$runs/run_02/heartbeat-at" "$(($(date +%s) - 60))"
put "$runs/run_03/owner-start" "$owner long ago"
put "$runs/run_04/owner-pid" 99999999
assert_equal "running stale stale stale" "$(rows | sed -n 's/^R run_0. flow \([a-z]*\) .*/\1/p' | tr '\n' ' ' | sed 's/ $//')" \
    "a run is running while the process that drives it lives, is the same one and has reported lately"
digest=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
clear_runs
for id in run_01 run_02 run_03; do
    run "$id"
    put "$runs/$id/compiled.json" '{}'; put "$runs/$id/plan-accepted" "$digest"; put "$runs/$id/verified-at" 190
    put "$runs/$id/verification-plan-sha256" "$digest"
done
put "$runs/run_02/verification-plan-sha256" "b${digest#a}"
put "$runs/run_03/state" failed
assert_equal "190 - - " "$(rows | sed -n 's/^R .* complete 100 200 \([0-9-]*\) 0 1 .*/\1/p' | tr '\n' ' ')" \
    "a plan counts as verified when it succeeded and what was verified is what was accepted"

# ---- what the agents of the steps used ----
clear_runs
run run_01 ask silent
put "$runs/run_01/steps/ask/attempt-1/stdout" '{"run_id":"run_ab"}'
mkdir -p "$project/exec/run_ab/head_1"
printf '{"profile":"claude","probe":{"executable_version":"2.1"},"usage":{"input_tokens":12,"cached_input_tokens":3,"output_tokens":4,"cost_usd":0.25}}\n' > "$project/exec/run_ab/head_1/agent.json"
assert_equal "U run_01 ask claude 2.1 - - 12 3 4 250000" "$(rows | grep '^U')" "a step with an exec receipt has a usage row"

# ---- the size of the sample ----
clear_runs
i=0
while [ "$i" -lt 130 ]; do mkdir -p "$runs/run_$(printf '%03d' "$i")"; i=$((i + 1)); done
assert_equal "R run_127 - - - - partial - - - - 0 - - -
X Recorded steps unavailable
X More than 128 runs; partial sample in ID order
Z 128 0 0" "$(rows | tail -n 4)" "at most 128 runs are read"
clear_runs
for id in run_01 run_02 run_03 run_04 run_05 run_06 run_07 run_08 run_09; do
    mkdir -p "$runs/$id"
    awk 'BEGIN { for (i = 0; i < 130; i++) printf "step\ts%d\texec\n", i }' > "$runs/$id/graph.tsv"
done
rows > "$base/many"
assert_equal "128 128 128 128 128 128 128 128" "$(grep '^S' "$base/many" | cut -d ' ' -f 2 | uniq -c | awk '{ print $1 }' | tr '\n' ' ' | sed 's/ $//')" "at most 128 steps of a run and 1024 in all"
assert_equal 9 "$(grep -c '^X Step limit reached; partial sample$' "$base/many")" "and the feed says so"
assert_equal "Z 9 1024 0" "$(tail -n 1 "$base/many")" "with the number of steps it read"

# ---- without a helper that can read them ----
HYDRA_FLEET_BIN="$base/none" "$root/bin/hydra" workflow statistics-data > "$base/none.tsv" 2>/dev/null
assert_success $? "without hydra-fleet the feed is still whole"
assert_equal "X${tab}Recorded runs need hydra-fleet, which is not installed Z${tab}0${tab}0${tab}0" "$(sed 1d "$base/none.tsv" | tr '\n' ' ' | sed 's/ $//')" "and says what is missing"
printf '#!/bin/sh\nexit 3\n' > "$base/bin/broken"; chmod +x "$base/bin/broken"
HYDRA_FLEET_BIN="$base/bin/broken" "$root/bin/hydra" workflow statistics-data > "$base/broken.tsv" 2>/dev/null
assert_failure $? "a read that fails is a failure"
assert_equal 0 "$(grep -c "^Z$tab" "$base/broken.tsv")" "and does not pass for a whole feed"

test_summary

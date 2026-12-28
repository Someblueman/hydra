#!/bin/sh
# What a key acts on is what the screen shows: d on the Run page opens the
# changes of the selected run's own step, and the list of runs keeps the runs
# that matter when there are more than it can show.
set -u
REPO="$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd)"
# shellcheck source=/dev/null
. "$REPO/tests/helpers.sh"
root="$(test_mktemp_dir)"
trap 'rm -rf "$root"' EXIT
test_exit_on_signals
fixtures="$REPO/tests/fixtures/tui"
tab="$(printf '\t')"

# The recorded run and its heads, and a second run with a worker of its own.
awk '{ print }
    /^H\tkill-dry-run-worker\t/ {
        gsub(/kill-dry-run-worker/, "second-run-worker"); gsub(/bbbbbbbbbbbbbbbb/, "dddddddddddddddd"); gsub(/head_worker/, "head_second")
        print
    }' "$fixtures/native-runs.tsv" > "$root/heads.tsv"
{
    cat "$fixtures/workflow-runs.tsv"
    printf 'W\trun_bbbbbbbbbbbbbbbbbbbb\tsecond-run\trunning\tplan\tadd-kill\thead_aaaaaaaaaaaaaaaa\t2026-09-26T11:21:03Z\t-\t60c5133478a6\n'
    printf 'N\trun_bbbbbbbbbbbbbbbbbbbb\tspawn-worker\tspawn\tsucceeded\t1\t-\twork\tsecond-run-worker\t-\t1790416870\t1790416875\n'
    printf 'N\trun_bbbbbbbbbbbbbbbbbbbb\timplement\texec\trunning\t1\tspawn-worker\tcompose\tsecond-run-worker\tcodex\t1790416876\t-\n'
    printf 'R\trun_bbbbbbbbbbbbbbbbbbbb\tsecond-run-worker\tspawn-worker\tworker\t-\t-\n'
    printf 'X\t32 of 41 runs shown: unfinished, then newest\n'
} > "$root/runs.tsv"
show() { # <keys>
    LC_ALL=C.UTF-8 "$HYDRA_TUI_BIN" --no-color --headless-fixture "$root/heads.tsv" --workflow-fixture "$root/runs.tsv" \
        --view overview --task add-kill --keys "$1" --size 140x40 --frames 1
}
screen="$(show "j$tab")"
assert_contains "$screen" 'second-run-worker' 'the Run page shows the second run'
assert_contains "$screen" '32 of 41 runs shown' 'and says that runs were left out'
assert_contains "$(show "j${tab}d")" 'Reading the changes of second-run-worker' 'd opens the changes of its own worker'

# 40 finished runs whose IDs sort first, one that still runs and one that failed last.
repo="$root/repo" HYDRA_HOME="$root/home" HYDRA_NONINTERACTIVE=1
export HYDRA_HOME HYDRA_NONINTERACTIVE
mkdir "$repo"
test_git_repo "$repo"
git -C "$repo" commit --allow-empty -qm fixture
cd "$repo" || exit 1
"$REPO/bin/hydra" init --no-agent > /dev/null || exit 1
runs="$(echo "$HYDRA_HOME"/state/v2/projects/project_*)/workflows/runs"
run() { # <id> <state> <created-at>
    mkdir -p "$runs/run_$1"
    printf '%s\n' "$2" > "$runs/run_$1/state"
    printf '%s\n' "$3" > "$runs/run_$1/created-at"
}
n=10
while [ "$n" -lt 50 ]; do run "00000000000000000$n" succeeded "2026-12-20T10:00:${n}Z"; n=$((n + 1)); done
run ffffffffffffffffffe1 waiting-approval 2026-12-01T10:00:00Z
run ffffffffffffffffffe2 failed 2026-12-26T10:00:00Z
listed="$("$REPO/bin/hydra" workflow tui-data)"
assert_equal 'run_ffffffffffffffffffe1 run_ffffffffffffffffffe2 run_0000000000000000049 ' \
    "$(printf '%s\n' "$listed" | awk -F '\t' '$1 == "W" { print $2 }' | sed -n '1,3p' | tr '\n' ' ')" 'a run that has not ended comes first, then the newest'
assert_equal "32 X${tab}32 of 42 runs shown: unfinished, then newest" \
    "$(printf '%s\n' "$listed" | grep -c "^W$tab") $(printf '%s\n' "$listed" | tail -n 1)" 'the rest is counted'
test_summary
